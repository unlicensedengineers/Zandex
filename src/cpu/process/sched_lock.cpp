#include <cpu/process/sched_lock.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/percpu.hpp>
#include <cpu/tlb.hpp>

namespace {

volatile uint32_t s_locked = 0;
volatile uint32_t s_owner = 0;   // owning CPU index + 1; 0 while free
uint32_t s_depth = 0;            // nesting depth; only the owner touches it

constexpr uint64_t kLongSpinIterations = 1ULL << 27;

uint32_t self() {
    return currentCpuIndex() + 1;
}

void report(const char* what) {
    char buf[64];
    int n = 0;
    auto put = [&](const char* t) { while (*t && n < 60) buf[n++] = *t++; };
    auto num = [&](uint64_t v) {
        char d[20];
        int k = 0;
        do { d[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v && k < 20);
        while (k && n < 60) buf[n++] = d[--k];
    };
    put("[schedlock] ");
    put(what);
    put(" cpu=");
    num(currentCpuIndex());
    put(" owner=");
    num(__atomic_load_n(&s_owner, __ATOMIC_RELAXED));
    buf[n++] = '\n';
    buf[n] = 0;
    Cereal::get().write(buf);
}

void release() {
    s_depth = 0;
    __atomic_store_n(&s_owner, 0, __ATOMIC_RELAXED);
    __atomic_clear(&s_locked, __ATOMIC_RELEASE);
}

} // namespace

namespace SchedLock {

void lock() {
    const uint32_t me = self();
    if (__atomic_load_n(&s_owner, __ATOMIC_RELAXED) == me) {
        ++s_depth;
        return;
    }
    uint64_t spins = 0;
    while (__atomic_test_and_set(&s_locked, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&s_locked, __ATOMIC_RELAXED)) {
            // The holder never waits for other CPUs, but whoever we interrupted
            // to get here might be flushing TLBs: answer them.
            TLB::pollPending();
            asm volatile("pause" ::: "memory");
            if (++spins == kLongSpinIterations) {
                report("long wait");
            }
        }
    }
    __atomic_store_n(&s_owner, me, __ATOMIC_RELAXED);
    s_depth = 1;
}

void unlock() {
    if (__atomic_load_n(&s_owner, __ATOMIC_RELAXED) != self()) {
        report("unlock without holding it");
        return;
    }
    if (--s_depth == 0) {
        release();
    }
}

void unlockAll() {
    if (__atomic_load_n(&s_owner, __ATOMIC_RELAXED) == self()) {
        release();
    }
}

bool heldByThisCpu() {
    return __atomic_load_n(&s_owner, __ATOMIC_RELAXED) == self();
}

uint32_t debugOwner() {
    return __atomic_load_n(&s_owner, __ATOMIC_RELAXED);
}

} // namespace SchedLock
