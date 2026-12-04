#pragma once

#include <stdint.h>

struct InterruptFrame;

// A sampling profiler for the whole system (the root-only Profile syscall,
// /bin/kprof). While it runs, CPU 1's timer tick sends every other CPU an NMI,
// so each CPU records where it was about once a millisecond: in a program
// (address), in the kernel (address and the syscall it serves) or idle. An NMI
// gets through where an ordinary interrupt cannot: kernel code runs with
// interrupts off. Nothing takes a lock; the samples are resolved to the files
// mapped at those addresses when they are read (tools/kprof/report.py names
// the functions).
namespace Profiler {

// Profile syscall operations.
enum Op : uint64_t {
    Start = 0,   // (samples): room for that many (0: 262144); clears earlier ones
    Stop = 1,    // keeps the samples for reading; returns how many
    Read = 2,    // (buffer, size): the next samples as text lines; bytes, 0 at the end
};

// On CPU 1's timer interrupt (any CPU's when only one is up).
void onTimer(const InterruptFrame* frame);
// On every NMI: true if it was the profiler's (the sample is taken).
bool onNmi(const InterruptFrame* frame);

uint64_t syscall(uint64_t op, uint64_t arg1, uint64_t arg2);

// While it runs: a program's address space is going away (exit, exec), so its
// samples are named from these lines later. Under the big kernel lock.
bool active();
void addMap(uint32_t pid, uint64_t start, uint64_t end, uint64_t offset, const char* path);

// Syscalls made while it runs: how many and how long each took (blocked time
// included), as "s NUMBER COUNT CYCLES" lines.
void noteSyscall(uint64_t number, uint64_t cycles);
// "e WHAT CYCLES RESULT TEXT" lines (opens and their paths).
void addEvent(const char* what, uint64_t cycles, int64_t result, const char* text);
inline uint64_t cycles() {
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

}  // namespace Profiler
