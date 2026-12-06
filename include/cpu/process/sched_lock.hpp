#pragma once

#include <stdint.h>

// The scheduler's lock (sched_lock.cpp), apart from the big kernel lock.
//
// It covers what a context switch touches: the ready queues, the processes a
// CPU parked (PerCPUData::deferredProcess), each CPU's current process, the
// moves between Ready and Running, and the scheduler's lists of blocked
// processes (process.hpp: schedBlockedChanged). So a CPU can switch processes
// (its timer, a reschedule IPI, going idle) without the big kernel lock.
//
// Order: the big kernel lock first, then this one; nothing waits for the big
// kernel lock while holding it. Taken with interrupts off, recursive per CPU.
// Held across switchContext(): the context that resumes on this CPU releases
// it (Scheduler::switchTo, the user-entry trampolines, the idle loop), so no
// other CPU can pick a process while this one is still on its kernel stack.
// Never free memory or wait for other CPUs (a TLB shootdown) while holding it.
namespace SchedLock {

void lock();
void unlock();
// Drops every level this CPU holds: a context resumed by a switch.
void unlockAll();
bool heldByThisCpu();
// The owning CPU's index + 1 (0 while free), for the watchdog.
uint32_t debugOwner();

class Guard {
public:
    Guard() { lock(); }
    ~Guard() { unlock(); }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
};

} // namespace SchedLock
