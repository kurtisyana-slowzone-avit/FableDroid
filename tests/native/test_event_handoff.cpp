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
#include <memory>
#include <thread>
#include <vector>

#include <pthread.h>
#include <signal.h>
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

// Long enough for a started thread to be asleep in its wait.
void LetWaitersBlock() { std::this_thread::sleep_for(100ms); }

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
    std::atomic<bool> woke{false};
    std::thread waiter([&] {
      CHECK(WaitFor(event.get(), 5000ms) == WaitResult::kSuccess);
      woke = true;
    });
    std::this_thread::sleep_for(20ms);
    event->Set();
    CHECK(WaitFor(event.get(), 0ms) == WaitResult::kTimeout);
    waiter.join();
    CHECK(woke);
  }
}

void EachSignalWakesOneWaiterInOrder() {
  auto event = Event::CreateAutoResetEvent(false);
  std::atomic<int> woken{0};
  int order[3] = {-1, -1, -1};
  std::vector<std::thread> waiters;
  for (int i = 0; i < 3; ++i) {
    waiters.emplace_back([&, i] {
      CHECK(WaitFor(event.get(), 5000ms) == WaitResult::kSuccess);
      order[woken++] = i;
    });
    LetWaitersBlock();
  }
  for (int i = 0; i < 3; ++i) {
    event->Set();
    LetWaitersBlock();
    CHECK(woken == i + 1);
  }
  for (auto& waiter : waiters) {
    waiter.join();
  }
  CHECK(order[0] == 0 && order[1] == 1 && order[2] == 2);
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
  std::thread waiter([&] { CHECK(WaitFor(event.get(), 5000ms) == WaitResult::kSuccess); });
  LetWaitersBlock();
  event->Set();
  event->Reset();
  waiter.join();
}

void ManualResetWakesEveryWaiter() {
  auto event = Event::CreateManualResetEvent(false);
  std::vector<std::thread> waiters;
  for (int i = 0; i < 3; ++i) {
    waiters.emplace_back([&] { CHECK(WaitFor(event.get(), 5000ms) == WaitResult::kSuccess); });
  }
  LetWaitersBlock();
  event->Set();
  for (auto& waiter : waiters) {
    waiter.join();
  }
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kSuccess);
  event->Reset();
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kTimeout);
}

void WaitAnyStillSeesTheSignal() {
  auto first = Event::CreateAutoResetEvent(false);
  auto second = Event::CreateAutoResetEvent(false);
  rex::thread::WaitHandle* handles[] = {first.get(), second.get()};
  std::thread waiter([&] {
    auto result = rex::thread::WaitMultiple(handles, 2, false, false, 5000ms);
    CHECK(result.first == WaitResult::kSuccess && result.second == 1);
  });
  LetWaitersBlock();
  second->Set();
  waiter.join();
}

#if defined(__ANDROID__)
// Android terminates a thread with pthread_exit() in a signal handler, which
// runs no destructors, so the dead thread cannot remove itself from the queue.
void DeadWaiterDoesNotSwallowTheSignal() {
  auto event = Event::CreateAutoResetEvent(false);
  struct sigaction action = {};
  struct sigaction previous = {};
  action.sa_handler = [](int) { pthread_exit(nullptr); };
  sigaction(SIGUSR2, &action, &previous);
  pthread_t dead;
  CHECK(pthread_create(
            &dead, nullptr,
            [](void* target) -> void* {
              WaitFor(static_cast<Event*>(target), 5000ms);
              return nullptr;
            },
            event.get()) == 0);
  LetWaitersBlock();
  pthread_kill(dead, SIGUSR2);
  pthread_join(dead, nullptr);
  sigaction(SIGUSR2, &previous, nullptr);

  event->Set();
  CHECK(WaitFor(event.get(), 0ms) == WaitResult::kSuccess);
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
  std::thread renderer([&] {
    while (!stop) {
      lock.Enter();
      std::this_thread::sleep_for(10ms);
      lock.Leave();
    }
  });
  std::this_thread::sleep_for(30ms);
  for (int i = 0; i < 20; ++i) {
    auto start = std::chrono::steady_clock::now();
    lock.Enter();
    auto waited = std::chrono::steady_clock::now() - start;
    lock.Leave();
    CHECK(waited < 500ms);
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
#if defined(__ANDROID__)
  DeadWaiterDoesNotSwallowTheSignal();
#endif
  std::puts("basic event behaviour ok");
  ResetDoesNotRevokeAHandedOverSignal();
  SignallerCannotTakeBackItsSignal();
  EachSignalWakesOneWaiterInOrder();
  FrameLongHoldsDoNotStarveOtherThreads();
  std::puts("event handoff tests passed");
  return 0;
}
