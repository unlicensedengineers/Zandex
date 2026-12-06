#pragma once

#include <stdint.h>

// Big kernel lock (BKL).
//
// On one CPU the kernel relied on "interrupts off => nothing else runs": every
// syscall, IRQ and exception runs with IF=0, so kernel code never overlapped.
// With several CPUs that no longer holds, so all kernel code (everything except
// the entry/exit stubs, user mode and an idle CPU's hlt) now runs holding this
// one lock. It is recursive per CPU (a page fault taken inside a syscall nests)
// and must be taken with interrupts disabled.
//
// Taken: syscall entry (saveSyscallState), irqHandler/exceptionHandler, the
//        boot CPU's idle polling, and the boot path before its first yield.
// Dropped: on the way back to user mode (syscall exit, IRQ exit, the user-entry
//        trampolines) and when a CPU goes idle (idleLoop).
// A context switch lets it go (Scheduler::switchTo): the switching context
// saves its nesting depth and takes the lock again once it is resumed, so a
// thread that blocks holds nothing while it waits. The switch itself is
// covered by the scheduler's lock (cpu/process/sched_lock.hpp).
namespace KernelLock {

// Entry-site tags for the optional contention profile (KLOCK_PROFILE in
// klock.cpp): a syscall number, or one of these bases plus a vector.
constexpr uint32_t kSiteIrq = 256;
constexpr uint32_t kSiteException = 512;
constexpr uint32_t kSiteIdlePoll = 768;
constexpr uint32_t kSiteOther = 769;
constexpr uint32_t kSiteResume = 770;
constexpr uint32_t kSiteCount = 771;

void enter(uint32_t site = kSiteOther);
// enter() if the lock is free or already held by this CPU; false otherwise.
// For periodic work that can just as well run on the next tick.
bool tryEnter(uint32_t site = kSiteOther);
void leave();

// Drops the lock entirely if this CPU holds it (entering user mode or idle).
void releaseAll();

// This CPU's nesting depth (0 when it does not hold the lock).
uint32_t depth();
// Restores the nesting depth of a context resumed by a context switch.
void setDepth(uint32_t depth);

bool heldByThisCpu();

// For the lock-up watchdog (read without the lock, so only a snapshot):
// the owning CPU's index + 1 (0 while free), and the entry site it took the
// lock from.
uint32_t debugOwner();
uint32_t debugOwnerSite();

// Drops the lock for a stretch of code that does not need it (storage I/O, see
// fs/storage/storage_lock.hpp) and returns the nesting depth to hand back to
// resume(). Returns 0, and does nothing, if this CPU does not hold the lock.
uint32_t suspend();
void resume(uint32_t depth);

// For the rest of a syscall's work on an object with a lock of its own (a
// pipe, an eventfd): drops the big kernel lock when `allow` and the syscall
// holds it at its own entry's depth while Running, takes it back at the end
// of the scope. What runs inside may block (the switch copes with a thread
// that holds nothing) and may take the lock itself for a moment.
class Released {
public:
    explicit Released(bool allow);
    ~Released();
    Released(const Released&) = delete;
    Released& operator=(const Released&) = delete;

private:
    uint32_t savedDepth = 0;
};

} // namespace KernelLock

// For the asm user-entry trampolines.
extern "C" void kernelLockExitToUser();
