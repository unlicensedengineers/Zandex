#pragma once

#include <stdint.h>
#include <cpu/percpu.hpp>
#include <cpu/tlb.hpp>

// The lock of one address space's mappings: its region list and the entries
// of its page tables. A user page fault on anonymous memory (or a
// copy-on-write break) is served under this lock alone, without the big
// kernel lock (Process::tryFaultWithoutBkl); everything else that changes a
// live address space's regions or page-table entries holds the big kernel lock
// and this one. Recursive on one CPU (a syscall that holds it may fault on user
// memory), taken with interrupts off, and held only for short stretches that
// never sleep: a contender spins (answering TLB shootdowns meanwhile, since the
// holder may be waiting for one). The fault path only tries it and goes the
// locked way when it is taken, so it never waits for a holder.
class MmLock {
public:
    void lock() {
        const uint64_t flags = saveAndDisable();
        const uint32_t me = currentCpuIndex() + 1;
        if (__atomic_load_n(&owner, __ATOMIC_RELAXED) == me) {
            ++depth;
            return;
        }
        uint32_t expected = 0;
        while (!__atomic_compare_exchange_n(&owner, &expected, me, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            expected = 0;
            TLB::pollPending();
            asm volatile("pause" ::: "memory");
        }
        depth = 1;
        savedFlags = flags;
    }

    bool tryLock() {
        const uint64_t flags = saveAndDisable();
        const uint32_t me = currentCpuIndex() + 1;
        if (__atomic_load_n(&owner, __ATOMIC_RELAXED) == me) {
            ++depth;
            return true;
        }
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&owner, &expected, me, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            depth = 1;
            savedFlags = flags;
            return true;
        }
        restore(flags);
        return false;
    }

    void unlock() {
        if (--depth != 0) {
            return;
        }
        const uint64_t flags = savedFlags;
        __atomic_store_n(&owner, 0, __ATOMIC_RELEASE);
        restore(flags);
    }

private:
    static uint64_t saveAndDisable() {
        uint64_t flags;
        asm volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
        return flags;
    }
    static void restore(uint64_t flags) {
        if (flags & 0x200) {
            asm volatile("sti" ::: "memory");
        }
    }

    uint32_t owner = 0;      // CPU index + 1, 0 when free
    uint32_t depth = 0;      // owner only
    uint64_t savedFlags = 0; // owner only: the flags of the outermost lock()
};

// Holds a process's MmLock (none: nothing) for a scope; drop()/take() let go
// of it around something that may sleep.
class MmLockGuard {
public:
    explicit MmLockGuard(MmLock* lock) : lock_(lock), held_(false) { take(); }
    ~MmLockGuard() { drop(); }
    void drop() {
        if (lock_ && held_) {
            lock_->unlock();
            held_ = false;
        }
    }
    void take() {
        if (lock_ && !held_) {
            lock_->lock();
            held_ = true;
        }
    }
    MmLockGuard(const MmLockGuard&) = delete;
    MmLockGuard& operator=(const MmLockGuard&) = delete;

private:
    MmLock* lock_;
    bool held_;
};
