#include <cpu/profiler.hpp>

#include <cpu/apic/lapic.hpp>
#include <cpu/idt/interrupt.hpp>
#include <cpu/percpu.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/klock.hpp>
#include <cpu/smp.hpp>
#include <cpu/syscall/syscall.hpp>
#include <common/string.hpp>
#include <memory/pmm.hpp>
#include <memory/vmm.hpp>

extern "C" char __ImageBase;

namespace Profiler {
namespace {

enum Mode : uint8_t { User = 0, Kernel = 1, Idle = 2 };

struct Sample {
    uint64_t rip;
    uint32_t pid;       // the process's (its main thread's)
    uint16_t syscall;   // 0xFFFF: none
    uint8_t cpu;
    uint8_t mode;
    uint16_t lockSite;  // kernel: the big kernel lock's owner's entry site
    uint8_t lockOwned;  // ... and whether this CPU is that owner
    uint8_t pad[5];
};

constexpr uint32_t kNmiDelivery = 4;
constexpr uint64_t kDefaultSamples = 262144;
constexpr uint32_t kMaxCpus = 64;

Sample* s_samples = nullptr;
uint64_t s_phys = 0;
uint64_t s_capacity = 0;
uint64_t s_pages = 0;
volatile uint64_t s_count = 0;     // taken (may pass the capacity: those are lost)
volatile uint32_t s_running = 0;
uint64_t s_readCursor = 0;
volatile uint32_t s_nmiPending[kMaxCpus];   // an NMI of ours is on its way to this CPU

// "m PID SAMPLE START END OFFSET FILE" lines: what a program had mapped when its
// address space went, and how many samples had been taken by then.
char* s_maps = nullptr;
uint64_t s_mapsPhys = 0;
constexpr uint64_t kMapsPages = 4096;   // 16 MiB
uint64_t s_mapsUsed = 0;
uint64_t s_mapsRead = 0;

constexpr uint32_t kSyscalls = 256;
volatile uint64_t s_syscallCount[kSyscalls];
volatile uint64_t s_syscallCycles[kSyscalls];
bool s_syscallsRead = false;

// This CPU's data, found without GS (an NMI may land where the user's GS base is
// live: between syscall and swapgs, or swapgs and sysret).
PerCPUData* thisCpu() {
    const uint32_t id = LAPIC::get().getId();
    for (uint32_t i = 0; i < kMaxCpus; ++i) {
        PerCPUData* c = SMP::cpu(i);
        if (!c) {
            break;
        }
        if (c->lapicId == id) {
            return c;
        }
    }
    return nullptr;
}

void take(PerCPUData* cpu, const InterruptFrame* frame) {
    if (!cpu || !s_samples) {
        return;
    }
    const uint64_t index = __atomic_fetch_add(&s_count, 1, __ATOMIC_RELAXED);
    if (index >= s_capacity) {
        return;
    }
    // volatile: one store per field, never through a vector register (an NMI
    // must not touch the interrupted code's xmm registers).
    volatile Sample& s = s_samples[index];
    Process* p = cpu->currentProcess;
    const bool user = (frame->cs & 3) == 3;
    s.rip = frame->rip;
    s.cpu = static_cast<uint8_t>(cpu->cpuIndex);
    s.pid = p ? p->getGroupPID() : 0;
    const uint32_t owner = KernelLock::debugOwner();
    s.lockSite = static_cast<uint16_t>(KernelLock::debugOwnerSite());
    s.lockOwned = owner == cpu->cpuIndex + 1;
    const uint64_t sc = cpu->currentSyscall;
    s.syscall = !user && sc != ~0ULL ? static_cast<uint16_t>(sc) : 0xFFFF;
    s.mode = user ? User : (p && p == cpu->idleProcess ? Idle : Kernel);
}

// Appends text; false when it does not fit.
struct Out {
    char* at;
    char* end;
    bool put(const char* s) {
        const size_t n = strlen(s);
        if (static_cast<size_t>(end - at) < n) {
            return false;
        }
        memcpy(at, s, n);
        at += n;
        return true;
    }
    bool hex(uint64_t v) {
        char b[19] = "0x";
        int n = 0;
        char d[16];
        do {
            d[n++] = "0123456789abcdef"[v & 15];
            v >>= 4;
        } while (v);
        for (int i = 0; i < n; ++i) {
            b[2 + i] = d[n - 1 - i];
        }
        b[2 + n] = 0;
        return put(b);
    }
    bool dec(uint64_t v) {
        char d[21];
        int n = 0;
        do {
            d[n++] = static_cast<char>('0' + v % 10);
            v /= 10;
        } while (v);
        char b[21];
        for (int i = 0; i < n; ++i) {
            b[i] = d[n - 1 - i];
        }
        b[n] = 0;
        return put(b);
    }
};

// One sample as a line: "u PID CPU FILE OFFSET", "k PID CPU SYSCALL RIP", "i CPU".
bool format(const Sample& s, Out& out) {
    char line[384];
    Out o { line, line + sizeof(line) };
    if (s.mode == Idle) {
        o.put("i ");
        o.dec(s.cpu);
    } else if (s.mode == Kernel) {
        o.put("k ");
        o.dec(s.pid);
        o.put(" ");
        o.dec(s.cpu);
        o.put(" ");
        o.dec(s.syscall == 0xFFFF ? 9999 : s.syscall);
        o.put(" ");
        // As in kernel.map (linked at 0x140000000; the firmware loads it elsewhere).
        const uint64_t base = reinterpret_cast<uint64_t>(&__ImageBase);
        o.hex(s.rip >= base ? s.rip - base + 0x140000000ULL : s.rip);
        o.put(" ");
        o.dec(s.lockSite);
        o.put(s.lockOwned ? " own" : " wait");
    } else {
        o.put("u ");
        o.dec(s.pid);
        o.put(" ");
        o.dec(s.cpu);
        o.put(" ");
        const char* file = "?";
        uint64_t offset = s.rip;
        if (Process* p = Scheduler::get().getProcessByPID(s.pid)) {
            p->describeAddress(s.rip, &file, &offset);
        }
        o.put(file[0] ? file : "?");
        o.put(" ");
        o.hex(offset);
    }
    o.put("\n");
    *o.at = 0;
    return out.put(line);
}

void freeBuffer() {
    if (s_maps) {
        PMM::FreeFrames(s_mapsPhys, kMapsPages);
    }
    s_maps = nullptr;
    s_mapsUsed = 0;
    s_mapsRead = 0;
    if (s_samples) {
        PMM::FreeFrames(s_phys, s_pages);
    }
    s_samples = nullptr;
    s_capacity = 0;
    s_pages = 0;
}

}  // namespace

void onTimer(const InterruptFrame* frame) {
    if (!s_running) {
        return;
    }
    // CPU 1 samples the others (the boot CPU's tick may be late: it polls disks).
    PerCPUData* self = thisCpu();
    if (!self || self->cpuIndex != (SMP::onlineCount() > 1 ? 1u : 0u)) {
        return;
    }
    take(self, frame);
    for (uint32_t i = 0; i < kMaxCpus; ++i) {
        PerCPUData* c = SMP::cpu(i);
        if (!c) {
            break;
        }
        if (c == self || __atomic_load_n(&s_nmiPending[i], __ATOMIC_ACQUIRE)) {
            continue;
        }
        __atomic_store_n(&s_nmiPending[i], 1u, __ATOMIC_RELEASE);
        LAPIC::get().sendIPI(c->lapicId, 0, kNmiDelivery, 1, 0);
    }
}

bool onNmi(const InterruptFrame* frame) {
    PerCPUData* self = thisCpu();
    if (!self || self->cpuIndex >= kMaxCpus ||
        !__atomic_exchange_n(&s_nmiPending[self->cpuIndex], 0u, __ATOMIC_ACQ_REL)) {
        return false;
    }
    if (s_running) {
        take(self, frame);
    }
    return true;
}

bool active() {
    return s_running && s_maps;
}

void noteSyscall(uint64_t number, uint64_t spent) {
    if (number < kSyscalls) {
        __atomic_fetch_add(&s_syscallCount[number], 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s_syscallCycles[number], spent, __ATOMIC_RELAXED);
    }
}

void addEvent(const char* what, uint64_t spent, int64_t result, const char* text) {
    if (!active()) {
        return;
    }
    char line[300];
    Out o { line, line + sizeof(line) - 1 };
    o.put("e ");
    o.put(what);
    o.put(" ");
    o.dec(spent);
    o.put(result < 0 ? " -" : " ");
    o.dec(static_cast<uint64_t>(result < 0 ? -result : result));
    o.put(" ");
    o.put(text && text[0] ? text : "?");
    *o.at++ = 10;
    const uint64_t n = static_cast<uint64_t>(o.at - line);
    if (s_mapsUsed + n <= kMapsPages * PAGE_SIZE) {
        memcpy(s_maps + s_mapsUsed, line, n);
        s_mapsUsed += n;
    }
}

void addMap(uint32_t pid, uint64_t start, uint64_t end, uint64_t offset, const char* path) {
    if (!active()) {
        return;
    }
    char line[400];
    Out o { line, line + sizeof(line) - 1 };
    o.put("m ");
    o.dec(pid);
    o.put(" ");
    o.dec(s_count);
    o.put(" ");
    o.hex(start);
    o.put(" ");
    o.hex(end);
    o.put(" ");
    o.hex(offset);
    o.put(" ");
    o.put(path && path[0] ? path : "?");
    o.put("\n");
    const uint64_t n = static_cast<uint64_t>(o.at - line);
    if (s_mapsUsed + n <= kMapsPages * PAGE_SIZE) {
        memcpy(s_maps + s_mapsUsed, line, n);
        s_mapsUsed += n;
    }
}

uint64_t syscall(uint64_t op, uint64_t arg1, uint64_t arg2) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || !current->isPrivileged()) {
        return syscall_error(SysErrPermission);
    }
    switch (op) {
        case Start: {
            __atomic_store_n(&s_running, 0u, __ATOMIC_RELEASE);
            freeBuffer();
            uint64_t samples = arg1 ? arg1 : kDefaultSamples;
            if (samples > 16 * kDefaultSamples) {
                samples = 16 * kDefaultSamples;
            }
            const uint64_t pages = (samples * sizeof(Sample) + PAGE_SIZE - 1) / PAGE_SIZE;
            const uint64_t phys = PMM::AllocFrames(pages);
            if (!phys) {
                return syscall_error(SysErrNoMemory);
            }
            s_samples = reinterpret_cast<Sample*>(VMM::PhysToVirt(phys));
            s_phys = phys;
            s_mapsPhys = PMM::AllocFrames(kMapsPages);
            s_maps = s_mapsPhys ? reinterpret_cast<char*>(VMM::PhysToVirt(s_mapsPhys)) : nullptr;
            s_pages = pages;
            s_capacity = pages * PAGE_SIZE / sizeof(Sample);
            s_count = 0;
            s_readCursor = 0;
            for (uint32_t i = 0; i < kSyscalls; ++i) {
                s_syscallCount[i] = 0;
                s_syscallCycles[i] = 0;
            }
            s_syscallsRead = false;
            __atomic_store_n(&s_running, 1u, __ATOMIC_RELEASE);
            return 0;
        }
        case Stop:
            __atomic_store_n(&s_running, 0u, __ATOMIC_RELEASE);
            SMP::delayUs(2000);   // NMIs on their way land first
            return s_count < s_capacity ? s_count : s_capacity;
        case Read: {
            if (s_running || !s_samples) {
                return syscall_error(SysErrInvalid);
            }
            if (arg2 == 0 || !Syscall::isValidUserPointer(arg1, static_cast<size_t>(arg2))) {
                return syscall_error(SysErrInvalid);
            }
            const uint64_t taken = s_count < s_capacity ? s_count : s_capacity;
            static char chunk[16384];
            uint64_t written = 0;
            // The syscall counts come first, then the maps of programs that are gone.
            if (!s_syscallsRead) {
                s_syscallsRead = true;
                Out out { chunk, chunk + sizeof(chunk) };
                for (uint32_t i = 0; i < kSyscalls; ++i) {
                    if (!s_syscallCount[i]) {
                        continue;
                    }
                    out.put("s ");
                    out.dec(i);
                    out.put(" ");
                    out.dec(s_syscallCount[i]);
                    out.put(" ");
                    out.dec(s_syscallCycles[i]);
                    out.put("\n");
                }
                const uint64_t n = static_cast<uint64_t>(out.at - chunk);
                if (n <= arg2 && n > 0) {
                    if (!Syscall::copyToUser(arg1, chunk, n)) {
                        return syscall_error(SysErrInvalid);
                    }
                    return n;
                }
            }
            // The maps of programs that are gone.
            if (s_maps && s_mapsRead < s_mapsUsed) {
                uint64_t n = s_mapsUsed - s_mapsRead < arg2 ? s_mapsUsed - s_mapsRead : arg2;
                if (n < s_mapsUsed - s_mapsRead) {
                    while (n > 0 && s_maps[s_mapsRead + n - 1] != '\n') {
                        --n;
                    }
                }
                if (!Syscall::copyToUser(arg1, s_maps + s_mapsRead, n)) {
                    return syscall_error(SysErrInvalid);
                }
                s_mapsRead += n;
                return n;
            }
            while (s_readCursor < taken) {
                const uint64_t room = arg2 - written < sizeof(chunk) ? arg2 - written : sizeof(chunk);
                Out out { chunk, chunk + room };
                while (s_readCursor < taken && format(s_samples[s_readCursor], out)) {
                    ++s_readCursor;   // a line that does not fit is read next time
                }
                const uint64_t n = static_cast<uint64_t>(out.at - chunk);
                if (n == 0) {
                    break;
                }
                if (!Syscall::copyToUser(arg1 + written, chunk, n)) {
                    return syscall_error(SysErrInvalid);
                }
                written += n;
            }
            if (s_readCursor >= taken && written == 0) {
                freeBuffer();
            }
            return written;
        }
        default:
            return syscall_error(SysErrInvalid);
    }
}

}  // namespace Profiler
