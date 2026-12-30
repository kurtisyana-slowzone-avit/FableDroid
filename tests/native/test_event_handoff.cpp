// Auto-reset events must hand a signal to a thread that is already waiting.
//
// Guest critical sections are built on them: leaving one signals its event, and
// entering a contended one waits for that event. If the leaving thread can take
// back its own signal, a thread that holds a lock for whole frames starves every
// other thread. This links the SDK's real threading_posix.cpp.

#include <rex/thread.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include <pthread.h>
#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>

using namespace std::chrono_literals;
using rex::thread::Event;
using rex::thread::Wait;
using rex::thread::WaitResult;

namespace {

#define CHECK(condition)                                                    \
  do {                                                                      \
    if (!(condition)) {                                                     \
      std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, \
                   #condition);                                             \
      std::_Exit(1);                                                        \
    }                                                                       \
  } while (0)

WaitResult WaitFor(Event* event, std::chrono::milliseconds timeout) {
  return Wait(event, false, timeout);
}

// Polls instead of assuming how fast another thread gets somewhere.
void WaitUntil(const std::function<bool()>& condition) {
  auto deadline = std::chrono::steady_clock::now() + 20s;
  while (!condition()) {
    CHECK(std::chrono::steady_clock::now() < deadline);
    std::this_thread::sleep_for(1ms);
  }
}

// A thread that goes straight into a wait. WaitUntilQueued() returns once the
// kernel reports it asleep, which it only is after it has queued on its event.
class Waiter {
 public:
  explicit Waiter(std::function<void()> body)
      : thread_([this, body = std::move(body)] {
#if defined(__linux__)
          thread_id_ = static_cast<int>(syscall(SYS_gettid));
#endif
          body();
          done_ = true;
        }) {}
  ~Waiter() { thread_.join(); }

  bool done() const { return done_; }

  void WaitUntilQueued() {
#if defined(__linux__)
    WaitUntil([this] { return thread_id_ != 0; });
    int asleep = 0;
    WaitUntil([this, &asleep] {
      asleep = IsAsleep(thread_id_) ? asleep + 1 : 0;
      return asleep >= 5;
    });
#else
    std::this_thread::sleep_for(200ms);
#endif
  }

#if defined(__linux__)
  static bool IsAsleep(int thread_id) {
    char path[64];
    char stat[256] = {};
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/stat", thread_id);
    FILE* file = std::fopen(path, "r");
    if (!file) {
      return false;
    }
    size_t size = std::fread(stat, 1, sizeof(stat) - 1, file);
    std::fclose(file);
    const char* name_end = size ? std::strrchr(stat, ')') : nullptr;
    return name_end && name_end[1] == ' ' && name_end[2] == 'S';
  }
#endif

 private:
  std::atomic<int> thread_id_{0};
  std::atomic<bool> done_{false};
  std::thread thread_;
};

std::function<void()> ExpectSignal(Event* event) {
  return [event] { CHECK(WaitFor(event, 20000ms) == WaitResult::kSuccess); };
}

void SignalWithoutWaiterIsKept() {
  auto event = Event::CreateAutoResetEvent(false);
  event->Set();
  event->Set();
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kSuccess);
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kTimeout);
}

void SignallerCannotTakeBackItsSignal() {
  for (int i = 0; i < 20; ++i) {
    auto event = Event::CreateAutoResetEvent(false);
    Waiter waiter(ExpectSignal(event.get()));
    waiter.WaitUntilQueued();
    event->Set();
    CHECK(WaitFor(event.get(), 0ms) == WaitResult::kTimeout);
  }
}

void EachSignalWakesOneWaiterInOrder() {
  auto event = Event::CreateAutoResetEvent(false);
  std::vector<std::unique_ptr<Waiter>> waiters;
  for (int i = 0; i < 3; ++i) {
    waiters.push_back(std::make_unique<Waiter>(ExpectSignal(event.get())));
    waiters.back()->WaitUntilQueued();
  }
  for (int i = 0; i < 3; ++i) {
    event->Set();
    WaitUntil([&] { return waiters[i]->done(); });
    for (int later = i + 1; later < 3; ++later) {
      CHECK(!waiters[later]->done());
    }
  }
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kTimeout);
}

void TimedOutWaiterLeavesTheQueue() {
  auto event = Event::CreateAutoResetEvent(false);
  CHECK(WaitFor(event.get(), 10ms) == WaitResult::kTimeout);
  event->Set();
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kSuccess);
}

void ResetDoesNotRevokeAHandedOverSignal() {
  auto event = Event::CreateAutoResetEvent(false);
  Waiter waiter(ExpectSignal(event.get()));
  waiter.WaitUntilQueued();
  event->Set();
  event->Reset();
}

void ManualResetWakesEveryWaiter() {
  auto event = Event::CreateManualResetEvent(false);
  {
    Waiter first(ExpectSignal(event.get()));
    Waiter second(ExpectSignal(event.get()));
    first.WaitUntilQueued();
    second.WaitUntilQueued();
    event->Set();
  }
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kSuccess);
  event->Reset();
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kTimeout);
}

std::pair<WaitResult, size_t> WaitAny(Event* first, Event* second,
                                      std::chrono::milliseconds timeout) {
  rex::thread::WaitHandle* handles[] = {first, second};
  return rex::thread::WaitMultiple(handles, 2, false, false, timeout);
}

void WaitAnyStillSeesTheSignal() {
  auto first = Event::CreateAutoResetEvent(false);
  auto second = Event::CreateAutoResetEvent(false);
  Waiter waiter([&] {
    auto result = WaitAny(first.get(), second.get(), 20000ms);
    CHECK(result.first == WaitResult::kSuccess && result.second == 1);
  });
  waiter.WaitUntilQueued();
  second->Set();
}

void WaitAnyIsNotPassedOver() {
  auto event = Event::CreateAutoResetEvent(false);
  auto other = Event::CreateAutoResetEvent(false);
  Waiter any([&] {
    auto result = WaitAny(other.get(), event.get(), 20000ms);
    CHECK(result.first == WaitResult::kSuccess && result.second == 1);
  });
  any.WaitUntilQueued();
  Waiter single(ExpectSignal(event.get()));
  single.WaitUntilQueued();
  event->Set();
  WaitUntil([&] { return any.done(); });
  CHECK(!single.done());
  event->Set();
}

void WaitAnyUsesOnlyOneSignal() {
  for (int i = 0; i < 50; ++i) {
    auto first = Event::CreateAutoResetEvent(false);
    auto second = Event::CreateAutoResetEvent(false);
    const bool reset = i % 2;
    {
      Waiter any([&] {
        auto result = WaitAny(first.get(), second.get(), 20000ms);
        CHECK(result.first == WaitResult::kSuccess && result.second == 0);
      });
      any.WaitUntilQueued();
      first->Set();
      second->Set();
      if (reset) {
        second->Reset();
      }
    }
    CHECK(WaitFor(first.get(), 0ms) == WaitResult::kTimeout);
    // The wait must neither use up the second signal nor undo its reset.
    CHECK(WaitFor(second.get(), 0ms) == (reset ? WaitResult::kTimeout : WaitResult::kSuccess));
  }
}

void RepeatedSignalIsNotMergedIntoAWaitAny() {
  for (int i = 0; i < 50; ++i) {
    auto first = Event::CreateAutoResetEvent(false);
    auto second = Event::CreateAutoResetEvent(false);
    {
      Waiter any([&] {
        auto result = WaitAny(first.get(), second.get(), 20000ms);
        CHECK(result.first == WaitResult::kSuccess && result.second == 1);
      });
      any.WaitUntilQueued();
      second->Set();
      first->Set();
      second->Set();
    }
    CHECK(WaitFor(first.get(), 0ms) == WaitResult::kSuccess);
    CHECK(WaitFor(second.get(), 0ms) == WaitResult::kSuccess);
  }
}

// Every signal must reach exactly one of several competing waits.
void NoSignalIsLostOrDuplicated() {
  constexpr int kSignals = 300;
  std::unique_ptr<Event> events[] = {Event::CreateAutoResetEvent(false),
                                     Event::CreateAutoResetEvent(false)};
  std::atomic<int> received[2] = {};
  std::atomic<bool> stop{false};
  std::vector<std::thread> threads;
  for (int i = 0; i < 6; ++i) {
    threads.emplace_back([&, i] {
      while (!stop) {
        if (i < 4) {
          auto result = WaitAny(events[i % 2].get(), events[1 - i % 2].get(), 5ms);
          if (result.first == WaitResult::kSuccess) {
            ++received[(i + result.second) % 2];
          }
        } else if (WaitFor(events[i % 2].get(), 5ms) == WaitResult::kSuccess) {
          ++received[i % 2];
        }
      }
    });
  }
  std::vector<std::thread> signallers;
  for (int e = 0; e < 2; ++e) {
    signallers.emplace_back([&, e] {
      for (int sent = 1; sent <= kSignals; ++sent) {
        events[e]->Set();
        WaitUntil([&] { return received[e] >= sent; });
        CHECK(received[e] == sent);
      }
    });
  }
  for (auto& thread : signallers) {
    thread.join();
  }
  stop = true;
  for (auto& thread : threads) {
    thread.join();
  }
  CHECK(received[0] == kSignals && received[1] == kSignals);
}

void TimedOutWaitAnyLeavesTheQueue() {
  auto first = Event::CreateAutoResetEvent(false);
  auto second = Event::CreateAutoResetEvent(false);
  CHECK(WaitAny(first.get(), second.get(), 10ms).first == WaitResult::kTimeout);
  first->Set();
  CHECK(WaitFor(first.get(), 0ms) == WaitResult::kSuccess);
}

void WaitAllDoesNotHoldAPartialSignal() {
  auto first = Event::CreateAutoResetEvent(false);
  auto second = Event::CreateAutoResetEvent(false);
  Waiter all([&] {
    rex::thread::WaitHandle* handles[] = {first.get(), second.get()};
    auto result = rex::thread::WaitMultiple(handles, 2, true, false, 20000ms);
    CHECK(result.first == WaitResult::kSuccess);
  });
  all.WaitUntilQueued();
  first->Set();
  CHECK(WaitFor(first.get(), 1000ms) == WaitResult::kSuccess);
  first->Set();
  second->Set();
}

#if defined(__ANDROID__)
// Android terminates a thread with pthread_exit() in a signal handler, which
// does not unwind the stack, so the thread cannot leave the queue by itself.
// (glibc unwinds on pthread_cancel() and aborts in a noexcept wait.)
void DeadWaiterDoesNotSwallowTheSignal() {
  auto event = Event::CreateAutoResetEvent(false);
  struct sigaction action = {};
  struct sigaction previous = {};
  action.sa_handler = [](int) { pthread_exit(nullptr); };
  sigaction(SIGUSR2, &action, &previous);
  std::atomic<int> thread_id{0};
  std::pair<Event*, std::atomic<int>*> argument{event.get(), &thread_id};
  pthread_t dead;
  CHECK(pthread_create(
            &dead, nullptr,
            [](void* parameter) -> void* {
              auto [target, id] = *static_cast<decltype(argument)*>(parameter);
              *id = gettid();
              WaitFor(target, 20000ms);
              return nullptr;
            },
            &argument) == 0);
  WaitUntil([&] { return thread_id != 0; });
  int asleep = 0;
  WaitUntil([&] { return (asleep = Waiter::IsAsleep(thread_id) ? asleep + 1 : 0) >= 5; });
  pthread_kill(dead, SIGUSR2);
  pthread_join(dead, nullptr);
  sigaction(SIGUSR2, &previous, nullptr);

  event->Set();
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kSuccess);
}

// Thread::Terminate() returns before the thread is gone.
void TerminatedThreadIsNotHandedASignal() {
  for (int i = 0; i < 20; ++i) {
    auto event = Event::CreateAutoResetEvent(false);
    std::atomic<int> thread_id{0};
    auto thread = rex::thread::Thread::Create({}, [&] {
      thread_id = gettid();
      WaitFor(event.get(), 20000ms);
    });
    CHECK(thread);
    WaitUntil([&] { return thread_id != 0; });
    int asleep = 0;
    WaitUntil([&] { return (asleep = Waiter::IsAsleep(thread_id) ? asleep + 1 : 0) >= 5; });
    thread->Terminate(0);
    event->Set();
    CHECK(WaitFor(event.get(), 0ms) == WaitResult::kSuccess);
    // The dying thread still uses the event until the kernel removes it.
    WaitUntil([&] { return syscall(SYS_tgkill, getpid(), thread_id.load(), 0) != 0; });
  }
}

void TerminatedWaitAnyUsesAtMostOneSignal() {
  for (int i = 0; i < 20; ++i) {
    auto first = Event::CreateAutoResetEvent(false);
    auto second = Event::CreateAutoResetEvent(false);
    std::atomic<int> thread_id{0};
    auto thread = rex::thread::Thread::Create({}, [&] {
      thread_id = gettid();
      WaitAny(first.get(), second.get(), 20000ms);
    });
    CHECK(thread);
    WaitUntil([&] { return thread_id != 0; });
    int asleep = 0;
    WaitUntil([&] { return (asleep = Waiter::IsAsleep(thread_id) ? asleep + 1 : 0) >= 5; });
    first->Set();
    second->Set();
    thread->Terminate(0);
    WaitUntil([&] { return syscall(SYS_tgkill, getpid(), thread_id.load(), 0) != 0; });
    CHECK(WaitFor(second.get(), 0ms) == WaitResult::kSuccess);
  }
}
#endif

// The lock algorithm of RtlEnterCriticalSection / RtlLeaveCriticalSection.
class GuestStyleLock {
 public:
  void Enter() {
    if (++count_ != 0) {
      CHECK(Wait(event_.get(), false, 10000ms) == WaitResult::kSuccess);
    }
  }
  void Leave() {
    if (--count_ != -1) {
      event_->Set();
    }
  }

 private:
  std::atomic<int> count_{-1};
  std::unique_ptr<Event> event_ = Event::CreateAutoResetEvent(false);
};

void FrameLongHoldsDoNotStarveOtherThreads() {
  GuestStyleLock lock;
  std::atomic<bool> stop{false};
  std::atomic<int> turns{0};
  std::thread renderer([&] {
    while (!stop) {
      lock.Enter();
      ++turns;
      std::this_thread::sleep_for(10ms);
      lock.Leave();
    }
  });
  WaitUntil([&] { return turns > 0; });
  for (int i = 0; i < 20; ++i) {
    // Counting the renderer's turns keeps a slow machine from failing this.
    // One is normal; a few more are possible before this thread has queued.
    int before = turns;
    lock.Enter();
    int waited = turns - before;
    lock.Leave();
    CHECK(waited < 10);
    std::this_thread::sleep_for(2ms);
  }
  stop = true;
  renderer.join();
}

}  // namespace

int main() {
  SignalWithoutWaiterIsKept();
  TimedOutWaiterLeavesTheQueue();
  ManualResetWakesEveryWaiter();
  WaitAnyStillSeesTheSignal();
  WaitAnyUsesOnlyOneSignal();
  RepeatedSignalIsNotMergedIntoAWaitAny();
  TimedOutWaitAnyLeavesTheQueue();
  WaitAllDoesNotHoldAPartialSignal();
#if defined(__ANDROID__)
  DeadWaiterDoesNotSwallowTheSignal();
  TerminatedThreadIsNotHandedASignal();
  TerminatedWaitAnyUsesAtMostOneSignal();
#endif
  std::puts("basic event behaviour ok");
  ResetDoesNotRevokeAHandedOverSignal();
  SignallerCannotTakeBackItsSignal();
  EachSignalWakesOneWaiterInOrder();
  WaitAnyIsNotPassedOver();
  NoSignalIsLostOrDuplicated();
  FrameLongHoldsDoNotStarveOtherThreads();
  std::puts("event handoff tests passed");
  return 0;
}
