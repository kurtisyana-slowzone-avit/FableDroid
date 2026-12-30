# Random pause around the boot logos

Investigated 2026-12-29 on a OnePlus 13 (`Adreno 830`, Qualcomm system driver, Auto profile).

## Symptom

A white or frozen screen before the Microsoft logo, or between it and the Lionhead logo. It lasted from nothing to over 40 seconds and changed from launch to launch.

## Root cause

A guest critical section leaves waiters asleep on an auto-reset event (`RtlEnterCriticalSection` and `RtlLeaveCriticalSection` in `xboxkrnl_rtl.cpp`). On the console and on Windows, setting that event releases a waiting thread directly. The POSIX event in `threading_posix.cpp` only set a flag that any thread could consume, including the one that set it.

1. The render thread (`sub_8236C360`) holds the movie player's lock for its whole frame. During boot a frame is a 33 ms wait for work, so the lock is held almost all the time.
2. At the end of the frame it leaves the lock, which sets the event, and enters again straight away.
3. It finds the flag set and consumes it before `GameThread` has woken up. `GameThread` goes back to sleep and gets the lock only when it happens to win that race.

`GameThread` needs this lock to set up each logo video (`sub_823781A8`, `sub_8236CB48`).

## Evidence

- While `GameThread` was blocked in `RtlEnterCriticalSection`, the lock's owner field named the render thread in nearly every 1 ms sample.
- The render thread's wait loop timed out after 33 ms as designed. Its refresh rate, interval and clock values were correct.
- `tests/native/test_event_handoff.cpp` reproduces the starvation without the game. Run on the phone, it fails on the old event code and passes on the new code.

## Fix

A signal on an auto-reset event now goes to the thread that has waited longest, whether it waits for that event alone or for any of several objects. The flag is set only if nobody is waiting. A wait for any of several objects can be claimed by only one of them, so it uses one signal and leaves the others alone. Each queued waiter is tied to its thread's lifetime, so a terminated thread is skipped even though it never unwinds its stack.

Times are from starting the app, sampled 10 times a second. Both versions ran on the same phone with the same settings, one after the other.

| Launch | `GameThread` waiting for a lock | First logo video | Title screen loop |
|---|---|---|---|
| Before 1 | 17.3 s | 23.3 s | 40.9 s |
| Before 2 | 42.2 s | 40.3 s | 66.2 s |
| Before 3 | 19.2 s | 25.2 s | 42.9 s |
| After 1 | 0.1 s | 6.6 s | 23.8 s |
| After 2 | 0.2 s | 6.6 s | 23.9 s |
| After 3 | 0.2 s | 6.6 s | 24.2 s |
| After 4 | 0.0 s | 6.6 s | 23.8 s |
| After 5 | 0.1 s | 6.5 s | 23.9 s |
| Final 1 | 0.1 s | 7.7 s | 24.9 s |
| Final 2 | 0.1 s | 7.8 s | 25.0 s |
| Final 3 | 0.1 s | 7.4 s | 24.8 s |

The "after" launches ran commit `a7a7703`, before waits on several objects joined the queue. The "final" launches ran `379f78b`, which includes that change, straight after a play session. They were about a second slower overall, all of it before `GameThread` starts, and the cause of that was not investigated. The change that limits each wait to one signal came later and has not been timed. The "before" build had the uncapped Adreno 8xx tessellation change but not this one.

## Ruled out

- Loading saved graphics pipelines: it finished before the pause, and still takes about the same time.
- The graphics driver: the pause happened on both the Qualcomm driver and Turnip.
- A guest thread stuck in a loop: the render thread is busy because it yields while it waits for work.

## Open questions

- Only start-up was measured. Gameplay with this change has not been tested or benchmarked.
- Not run on other phones.
- On Android, `Thread::Terminate()` kills a thread wherever it is. A thread now puts this off while it holds the locks of a wait on several objects, and ignores it once it is ending by itself. A thread killed within microseconds of waking from a wait on a single event can still leave that event locked. In a test that provokes this, 24 of 3,335 attempts hung, against 8 of 2,239 with the original code.
- A wait for all of several objects still polls and does not queue. Alertable waits run in short slices and lose their place between slices. POSIX semaphores and mutants still let the releasing thread win the race. Neither has been linked to a symptom.
- Some white-screen reports on Adreno 8xx (`T-022`, upstream issues #1 and #5) may be this pause. That is unproven.
