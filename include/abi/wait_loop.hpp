#pragma once

// The native calls' shared wait loop (src/abi/*.cpp only).
#include <abi/wait.hpp>
#include <cpu/process/handles.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/syscall.hpp>
#include <time/tsc_timer.hpp>

namespace Abi {

// The signals of `handle` now and the channel a change of them is woken on
// (nullptr: any event). False when the object has no signals.
bool signalsOf(Process* current, uint64_t handle, uint32_t* signals, const void** channel);

// Calls `check(naming)` until it returns non-zero (1 done, or a negative
// error), the deadline passes or the thread is to be killed or interrupted.
// With `naming` the check names its wait channels before it looks.
template <typename Check>
int64_t waitUntil(Process* current, uint64_t deadline, Check&& check) {
  for (;;) {
    const bool naming = deadline != 0;
    if (naming) current->beginWaitChannels();
    const int64_t done = check(naming);
    if (done != 0) {
      if (naming) current->endWaitChannels();
      return done > 0 ? 0 : done;
    }
    if (!naming) return -static_cast<int64_t>(SysErrTimedOut);
    if (deadline != kDeadlineInfinite) {
      if (time_get_uptime_ns() >= deadline) {
        current->endWaitChannels();
        return -static_cast<int64_t>(SysErrTimedOut);
      }
      current->sleepUntil((deadline + 999999) / 1000000, true);
    }
    if (Scheduler::get().blockForChannels(current)) {
      Scheduler::get().scheduleFromSyscall();
    }
    current->clearSleep();
    current->endWaitChannels();
    if (current->killPending() || current->hasDeliverableSignal()) {
      return -static_cast<int64_t>(SysErrInterrupted);
    }
  }
}

// Keeps a native object (event, port, channel) alive across a wait on it.
struct Hold {
  void* object = nullptr;
  HandleReleaseFn release = nullptr;
  explicit Hold(HandleEntry* entry) {
    if (entry && entry->retain && (entry->type == HandleType::Event || entry->type == HandleType::Port ||
                                   entry->type == HandleType::Channel || entry->type == HandleType::Process)) {
      entry->retain(entry->object);
      object = entry->object;
      release = entry->release;
    }
  }
  ~Hold() {
    if (object && release) release(object);
  }
  Hold(const Hold&) = delete;
  Hold& operator=(const Hold&) = delete;
};

// Channels (src/abi/channel.cpp): an endpoint's signals and wait channel.
void channelSignals(void* endpoint, uint32_t* signals, const void** channel);
uint64_t channelObjectId(const void* endpoint);
// A channel whose one end the kernel keeps (exception channels): the other is
// installed in `owner` (*userHandle). Kernel writes go to the user's end.
void* channelPairForKernel(Process* owner, uint64_t* userHandle);
void channelKernelWrite(void* kernelEnd, const void* bytes, uint32_t count);
bool channelKernelPeerOpen(void* kernelEnd);
void channelKernelRelease(void* kernelEnd);

// Tasks (src/abi/task.cpp): a Process handle's signals and ids.
bool taskSignals(void* task, uint32_t* signals, const void** channel);
uint64_t taskObjectId(HandleType type, const void* object);

} // namespace Abi
