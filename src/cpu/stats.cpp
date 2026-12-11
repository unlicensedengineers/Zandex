#include <cpu/stats.hpp>

#include <common/ports.hpp>
#include <cpu/percpu.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/smp.hpp>
#include <cpu/syscall/syscall.hpp>
#include <memory/file_cache.hpp>
#include <memory/heap.hpp>
#include <memory/pmm.hpp>
#include <time/tsc_timer.hpp>

namespace Stats {

void account() {
    PerCPUData* cpu = getPerCPU();
    const uint64_t now = rdtsc();
    const uint64_t last = cpu->statTsc;
    cpu->statTsc = now;
    if (last == 0 || now <= last) {
        return;
    }
    const uint64_t cycles = now - last;
    Process* running = cpu->currentProcess;
    if (!running || running == cpu->idleProcess) {
        cpu->statIdleCycles += cycles;
    } else {
        cpu->statBusyCycles += cycles;
        running->chargeCpu(cycles);
    }
}

namespace {

uint64_t cyclesToNs(uint64_t cycles, uint64_t cyclesPerMs) {
    if (cyclesPerMs == 0) {
        return 0;
    }
    // ns = cycles * 1e6 / cyclesPerMs, without overflowing for days of cycles.
    const uint64_t ms = cycles / cyclesPerMs;
    const uint64_t rest = cycles % cyclesPerMs;
    return ms * 1000000ULL + rest * 1000000ULL / cyclesPerMs;
}

void cpuBrand(char* out, size_t size) {
    uint32_t words[12] = {};
    uint32_t maxLeaf = 0;
    uint32_t b = 0, c = 0, d = 0;
    __asm__ volatile("cpuid" : "=a"(maxLeaf), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0));
    size_t n = 0;
    if (maxLeaf >= 0x80000004u) {
        for (uint32_t leaf = 0; leaf < 3; ++leaf) {
            __asm__ volatile("cpuid"
                             : "=a"(words[leaf * 4]), "=b"(words[leaf * 4 + 1]), "=c"(words[leaf * 4 + 2]),
                               "=d"(words[leaf * 4 + 3])
                             : "a"(0x80000002u + leaf), "c"(0));
        }
        const char* text = reinterpret_cast<const char*>(words);
        size_t start = 0;
        while (start < 48 && text[start] == ' ') {
            ++start;   // Intel pads the brand string on the left
        }
        for (size_t i = start; i < 48 && text[i] && n + 1 < size; ++i) {
            out[n++] = text[i];
        }
    }
    out[n] = 0;
}

uint64_t systemInfo(uint64_t userPtr) {
    if (!Syscall::isValidUserPointer(userPtr, sizeof(SysStatsInfo))) {
        return syscall_error(SysErrInvalid);
    }
    account();   // this CPU's figures up to now
    uint64_t bootTsc = 0;
    uint64_t cyclesPerMs = 0;
    time_tsc_parameters(&bootTsc, &cyclesPerMs);

    SysStatsInfo info = {};
    info.uptimeNs = time_get_uptime_ns();
    info.tscKhz = static_cast<uint32_t>(cyclesPerMs);
    for (uint32_t i = 0; i < SMP::kMaxCPUs && i < kSysStatsMaxCpus; ++i) {
        PerCPUData* cpu = SMP::cpu(i);
        if (!cpu) {
            break;
        }
        info.cpuBusyNs[info.cpuCount] = cyclesToNs(__atomic_load_n(&cpu->statBusyCycles, __ATOMIC_RELAXED), cyclesPerMs);
        info.cpuIdleNs[info.cpuCount] = cyclesToNs(__atomic_load_n(&cpu->statIdleCycles, __ATOMIC_RELAXED), cyclesPerMs);
        ++info.cpuCount;
    }
    info.memTotalBytes = PMM::UsableFrames() * PAGE_SIZE;
    info.memFreeBytes = PMM::FreeFrameCount() * PAGE_SIZE;
    info.memCachedBytes = FileCache::pages() * PAGE_SIZE;
    info.kernelHeapBytes = heap_size();
    info.netRxBytes = __atomic_load_n(&netRxBytes, __ATOMIC_RELAXED);
    info.netTxBytes = __atomic_load_n(&netTxBytes, __ATOMIC_RELAXED);
    info.netRxPackets = __atomic_load_n(&netRxPackets, __ATOMIC_RELAXED);
    info.netTxPackets = __atomic_load_n(&netTxPackets, __ATOMIC_RELAXED);
    info.diskReadBytes = __atomic_load_n(&diskReadBytes, __ATOMIC_RELAXED);
    info.diskWriteBytes = __atomic_load_n(&diskWriteBytes, __ATOMIC_RELAXED);
    info.diskReads = __atomic_load_n(&diskReads, __ATOMIC_RELAXED);
    info.diskWrites = __atomic_load_n(&diskWrites, __ATOMIC_RELAXED);
    for (Process* p = Scheduler::get().getAllProcessesHead(); p; p = p->allNext) {
        if (p->getState() == ProcessState::Terminated) {
            continue;
        }
        ++info.threadCount;
        if (!p->isThread()) {
            ++info.processCount;
        }
    }
    cpuBrand(info.cpuName, sizeof(info.cpuName));
    return Syscall::copyToUser(userPtr, &info, sizeof(info)) ? 0 : syscall_error(SysErrInvalid);
}

uint64_t processList(uint64_t entriesPtr, uint64_t capacity, uint64_t totalPtr) {
    if (capacity > 0 && !Syscall::isValidUserPointer(entriesPtr, capacity * sizeof(ProcStatsEntry))) {
        return syscall_error(SysErrInvalid);
    }
    if (totalPtr && !Syscall::isValidUserPointer(totalPtr, sizeof(uint64_t))) {
        return syscall_error(SysErrInvalid);
    }
    account();
    uint64_t bootTsc = 0;
    uint64_t cyclesPerMs = 0;
    time_tsc_parameters(&bootTsc, &cyclesPerMs);

    Scheduler& scheduler = Scheduler::get();
    uint64_t total = 0;
    uint64_t copied = 0;
    for (Process* p = scheduler.getAllProcessesHead(); p; p = p->allNext) {
        // One record per process: its main thread (which is not a thread
        // object), its other threads counted in.
        if (p->isThread() || p->getState() == ProcessState::Terminated) {
            continue;
        }
        ++total;
        if (copied >= capacity) {
            continue;
        }
        ProcStatsEntry entry = {};
        entry.pid = p->getPID();
        entry.parentPID = p->getParentPID();
        entry.uid = p->getUID();
        entry.state = static_cast<uint32_t>(p->getState());
        entry.priority = static_cast<uint32_t>(p->getPriority());
        entry.cpuNs = cyclesToNs(p->cpuCycles(), cyclesPerMs);
        entry.residentBytes = p->residentBytes();
        for (Process* t = scheduler.getAllProcessesHead(); t; t = t->allNext) {
            if (t->sharesStateWith(p) && t->getState() != ProcessState::Terminated) {
                ++entry.threads;
            }
        }
        const char* name = p->getName();
        for (size_t i = 0; name && name[i] && i + 1 < sizeof(entry.name); ++i) {
            entry.name[i] = name[i];
        }
        if (!Syscall::copyToUser(entriesPtr + copied * sizeof(ProcStatsEntry), &entry, sizeof(entry))) {
            return syscall_error(SysErrInvalid);
        }
        ++copied;
    }
    if (totalPtr && !Syscall::copyToUser(totalPtr, &total, sizeof(total))) {
        return syscall_error(SysErrInvalid);
    }
    return copied;
}

uint64_t cpuTime(uint64_t tid, uint64_t which) {
    if (which > 1) {
        return syscall_error(SysErrInvalid);
    }
    account();   // the caller's time up to now
    Process* self = Scheduler::get().getCurrentProcess();
    Process* target = self;
    if (tid != 0 && (!self || tid != self->getPID())) {
        target = nullptr;
        for (Process* p = Scheduler::get().getAllProcessesHead(); p; p = p->allNext) {
            if (p->getPID() == tid && p->getState() != ProcessState::Terminated) {
                target = p;
                break;
            }
        }
        if (!target) {
            return syscall_error(SysErrInvalid);
        }
        if (self && !target->sharesStateWith(self) && self->getUID() != 0 &&
            self->getUID() != target->getUID()) {
            return syscall_error(SysErrAccess);
        }
    }
    if (!target) {
        return syscall_error(SysErrInvalid);
    }
    uint64_t bootTsc = 0;
    uint64_t cyclesPerMs = 0;
    time_tsc_parameters(&bootTsc, &cyclesPerMs);
    const uint64_t cycles = which == 0 ? __atomic_load_n(&target->threadCycles, __ATOMIC_RELAXED)
                                       : target->cpuCycles();
    return cyclesToNs(cycles, cyclesPerMs);
}

}  // namespace

uint64_t syscall(uint64_t op, uint64_t arg1, uint64_t arg2, uint64_t arg3) {
    switch (op) {
    case SysStatsSystem:
        return systemInfo(arg1);
    case SysStatsProcesses:
        return processList(arg1, arg2, arg3);
    case SysStatsCpuTime:
        return cpuTime(arg1, arg2);
    default:
        return syscall_error(SysErrInvalid);
    }
}

}  // namespace Stats
