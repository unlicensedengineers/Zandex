#pragma once

// What the Task Manager shows (the SysStats syscall, 184): CPU time per
// process and per CPU, memory, network and disk traffic.
//
// CPU time is the TSC: each CPU charges the cycles since it last did to
// whatever ran meanwhile (its idle process counts as idle), at every timer
// tick (also the ticks taken without the big kernel lock) and when the
// scheduler switches processes. A process's cycles go to its address space,
// so a process is the sum of its threads, also of the ones that ended.

#include <stdint.h>

namespace Stats {

// Traffic counters, bumped where the bytes move (net.cpp, ahci.cpp).
inline uint64_t netRxBytes = 0;
inline uint64_t netTxBytes = 0;
inline uint64_t netRxPackets = 0;
inline uint64_t netTxPackets = 0;
inline uint64_t diskReadBytes = 0;
inline uint64_t diskWriteBytes = 0;
inline uint64_t diskReads = 0;
inline uint64_t diskWrites = 0;

inline void add(uint64_t& counter, uint64_t value) {
    __atomic_add_fetch(&counter, value, __ATOMIC_RELAXED);
}

// Charges the executing CPU's cycles since its last charge to the process
// running on it (or to idle). Interrupts off, any lock state.
void account();

// The SysStats syscall: op 0 fills a SysStatsInfo, op 1 up to `capacity`
// ProcStatsEntry records (one per process, threads folded in) and returns
// how many; the total goes to *total when given.
uint64_t syscall(uint64_t op, uint64_t arg1, uint64_t arg2, uint64_t arg3);

}  // namespace Stats
