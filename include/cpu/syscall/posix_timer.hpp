#pragma once
#include <stdint.h>

class Process;

// POSIX per-process timers (timer_create and friends; the PosixTimer
// syscall, src/cpu/syscall/posix_timer.cpp). The main thread keeps them for
// the whole process; the boot CPU's tick fires them with the alarm.
namespace PosixTimers {
// Fires `process`'s expired timers (process is a main thread with timers),
// under the scheduler's lock. Returns its earliest deadline left in uptime
// ns, UINT64_MAX for none.
uint64_t fire(Process* process, uint64_t nowNs);
// Deletes every timer of `process` (exec, teardown).
void release(Process* process);
}
