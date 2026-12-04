#pragma once

#include <stdint.h>

struct PageTable;

// The clock as a page every program can read (Linux's vDSO data, without the
// code): mlibc's clock_gettime computes the time from it with rdtsc instead of
// a syscall, and gets exactly what GetTimeNs/GetUnixTimeNs would answer. One
// frame, mapped read-only at kUserAddress into every address space by exec
// (announced as auxv kAuxTimePage), shared across fork, never freed.
namespace TimePage {

constexpr uint64_t kUserAddress = 0x00004FFFFFFFF000ULL;   // just below ld.so
constexpr uint64_t kAuxTimePage = 0x7001;                  // an auxv type of our own
constexpr uint32_t kMagic = 0x54494D45;                    // "TIME"

// The layout user space reads (mirrored in mlibc's instantos sysdeps).
struct Data {
    uint32_t magic;
    volatile uint32_t sequence;   // odd while it is being changed
    uint64_t bootTsc;             // uptime ns = f(rdtsc - bootTsc, cyclesPerMs) as time_get_uptime_ns
    uint64_t cyclesPerMs;         // 0: no TSC clock, ask the kernel
    uint64_t wallOffsetNs;        // Unix time ns = this + uptime ns
};

// Writes the current parameters (at boot once the TSC keeps time, and when
// the wall clock is set).
void publish();

// Maps the page into `pageTable` (exec); false if it could not.
bool mapInto(PageTable* pageTable);

}  // namespace TimePage
