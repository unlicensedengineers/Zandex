// FutexWait / FutexWake: a thread sleeps until another wakes the 32-bit word it
// waits on, provided the word still holds the value it expects.
//
// Both run without the big kernel lock (syscall.cpp: runsWithoutBkl), under
// the futex lock alone. No wake-up can be lost: a waiter reads the word and is
// queued and marked Blocked under the lock, and whoever changes the word
// changes it before calling FutexWake, which takes the lock to look. A waker
// may find its waiter marked Blocked but still on its CPU, on the way into
// the scheduler: the scheduler never picks a process another CPU still runs
// (getNextProcess), so it is queued and runs once that CPU has left it.
//
// The word is read under the lock only once its page is present (looked up in
// the page tables): no page fault may happen there, since a fault takes the
// big kernel lock, which comes before this one. The page cannot go away
// between the look and the load: unmapping it waits for this CPU to answer
// its TLB shootdown, which it does only while spinning for a lock.
//
// A waiter is queued under a key: the address space and the address, or, for a
// page shared between processes (kSharedFrame: IPC shared memory, a dma-buf),
// the physical address. Private memory cannot use the physical address: a fork
// makes it copy-on-write, so a write between a wait and its wake may move it
// (private file mappings and borrowed snapshot pages too, though kSharedFrame).
#include <cpu/syscall/syscall.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/klock.hpp>
#include <common/spinlock.hpp>
#include <memory/vmm.hpp>
#include <time/tsc_timer.hpp>

namespace {
constexpr uint64_t kBuckets = 64;
Process* s_waiters[kBuckets];   // each in the order they came, linked by FutexWaiter::next
Spinlock s_lock("futex");

struct Key {
    uint64_t space;   // the address space's page table, 0 for a shared page
    uint64_t address;
};

bool isFutexAddress(uint64_t address) {
    return (address & 3) == 0;
}

bool present(uint64_t entry) {
    return (entry & Present) && (entry & UserSuper);
}

Key keyFor(Process* process, uint64_t address, uint64_t entry) {
    // A private mapping's page (kPrivateObject) and a borrowed one (a VMO
    // snapshot's page that is still its parent's) are private memory: the
    // frame moves on the first write, so a waiter keyed by it was never found.
    if (present(entry) && (entry & kSharedFrame) && !(entry & (kPrivateObject | kBorrowedFrame))) {
        return {0, (entry & ADDR_MASK) | (address & (PAGE_SIZE - 1))};
    }
    return {reinterpret_cast<uint64_t>(process->getPageTable()), address};
}

// With the big kernel lock: a shared page this process has not touched yet is
// made present first, since its frame is what the others wait under.
Key keyTouching(Process* process, uint64_t address) {
    KernelLock::enter(KernelLock::kSiteOther);
    uint64_t entry = VMM::LeafEntryIn(process->getPageTable(), address);
    if (!present(entry) && process->mmapTouchShared(address)) {
        entry = VMM::LeafEntryIn(process->getPageTable(), address);
    }
    const Key key = keyFor(process, address, entry);
    KernelLock::leave();
    return key;
}

Process*& bucketOf(const Key& key) {
    uint64_t h = (key.space >> 12) ^ (key.address >> 2);
    h *= 0x9E3779B97F4A7C15ULL;
    return s_waiters[h >> 58];
}

void enqueue(Process* process, const Key& key) {
    FutexWaiter& waiter = process->futex;
    waiter.space = key.space;
    waiter.address = key.address;
    waiter.next = nullptr;
    waiter.queued = true;
    Process** link = &bucketOf(key);
    while (*link) link = &(*link)->futex.next;
    *link = process;
}

void forgetLocked(Process* process) {
    FutexWaiter& waiter = process->futex;
    if (!waiter.queued) return;
    waiter.queued = false;
    for (Process** link = &bucketOf({waiter.space, waiter.address}); *link; link = &(*link)->futex.next) {
        if (*link == process) {
            *link = waiter.next;
            break;
        }
    }
    waiter.next = nullptr;
}

// Blocked, unless a signal came: a sender that saw this process not yet
// Blocked only set the signal pending (Process::sendSignal), so look after
// marking it. Under the futex lock.
bool blockUnlessSignalled(Process* current) {
    current->setState(ProcessState::Blocked);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (current->hasDeliverableSignal()) {
        current->setState(ProcessState::Running);
        return false;
    }
    return true;
}
}

// Takes a process off its queue if it is on one (it is being freed).
void futexForget(Process* process) {
    if (!process->futex.queued) return;
    s_lock.lock();
    forgetLocked(process);
    s_lock.unlock();
}

uint64_t Syscall::sys_futex_wait(uint64_t address, uint64_t expected, uint64_t timeoutNs) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || !isFutexAddress(address)) return syscall_error(SysErrInvalid);
    if (!isValidUserPointer(address, sizeof(uint32_t))) return syscall_error(SysErrFault);
    // Also keeps a process that is about to be killed off the queues: it would
    // die in the scheduler, still queued.
    if (current->hasDeliverableSignal()) return syscall_error(SysErrInterrupted);

    const bool timed = timeoutNs != kFutexNoTimeout;
    uint64_t deadlineNs = 0;
    if (timed) {
        if (timeoutNs == 0) return syscall_error(SysErrTimedOut);
        const uint64_t now = time_get_uptime_ns();
        deadlineNs = timeoutNs > UINT64_MAX - now ? UINT64_MAX : now + timeoutNs;
    }

    // Held to the end when the word's page cannot be looked up (below).
    struct BklHold {
        bool held = false;
        ~BklHold() { if (held) KernelLock::leave(); }
    } bkl;

    const uint32_t* word = reinterpret_cast<const uint32_t*>(address);
    for (;;) {
        // Outside the lock: may demand-fault the page in (with the big kernel
        // lock, in the page-fault handler).
        if (__atomic_load_n(word, __ATOMIC_SEQ_CST) != static_cast<uint32_t>(expected)) {
            return syscall_error(SysErrAgain);
        }
        s_lock.lock();
        const uint64_t entry = VMM::LeafEntryIn(current->getPageTable(), address);
        if (!present(entry) && !KernelLock::heldByThisCpu()) {
            // Not a 4 KiB user page the walk can see (the identity map's large
            // pages in the low half, or reclaimed since the load): with the big
            // kernel lock, as before, which keeps it mapped (unmapping needs it).
            s_lock.unlock();
            KernelLock::enter(KernelLock::kSiteOther);
            bkl.held = true;
            continue;
        }
        if (__atomic_load_n(word, __ATOMIC_SEQ_CST) != static_cast<uint32_t>(expected)) {
            s_lock.unlock();
            return syscall_error(SysErrAgain);
        }
        enqueue(current, keyFor(current, address, entry));
        break;
    }

    // Others may wake this process for reasons of their own (an IPC message);
    // it stays queued and goes back to sleep.
    while (true) {
        if (timed) current->sleepUntilNs(deadlineNs);
        if (!blockUnlessSignalled(current)) {
            forgetLocked(current);
            s_lock.unlock();
            current->clearSleep();
            return syscall_error(SysErrInterrupted);
        }
        s_lock.unlock();
        Scheduler::get().scheduleFromSyscall();
        current->clearSleep();

        s_lock.lock();
        // First: a wake that counted this waiter must not be reported as a
        // timeout or an interruption.
        if (!current->futex.queued) {
            s_lock.unlock();
            return 0;
        }
        if (current->hasDeliverableSignal()) {
            forgetLocked(current);
            s_lock.unlock();
            return syscall_error(SysErrInterrupted);
        }
        if (timed && time_get_uptime_ns() >= deadlineNs) {
            forgetLocked(current);
            s_lock.unlock();
            return syscall_error(SysErrTimedOut);
        }
    }
}

// Wakes up to `count` waiters, the longest waiting first; returns how many.
uint64_t Syscall::sys_futex_wake(uint64_t address, uint64_t count) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || !isFutexAddress(address)) return syscall_error(SysErrInvalid);
    // The memory may be gone by now (a mutex freed by the thread that just got
    // it), so it is only an address here.
    if (address == 0 || address >= 0x0000800000000000ULL) return syscall_error(SysErrFault);

    const uint64_t entry = VMM::LeafEntryIn(current->getPageTable(), address);
    const Key key = present(entry) ? keyFor(current, address, entry) : keyTouching(current, address);
    uint64_t woken = 0;
    s_lock.lock();
    Process** link = &bucketOf(key);
    while (*link && woken < count) {
        Process* process = *link;
        FutexWaiter& waiter = process->futex;
        if (waiter.space != key.space || waiter.address != key.address) {
            link = &waiter.next;
            continue;
        }
        *link = waiter.next;
        waiter.next = nullptr;
        waiter.queued = false;
        Scheduler::get().wakeProcess(process);
        woken++;
    }
    s_lock.unlock();
    return woken;
}
