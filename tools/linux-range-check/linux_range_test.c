// Linux code ranges in a posix (mlibc) process (plans/widevine.md step 2):
// a hand-written range of raw Linux syscalls, registered with the kernel,
// must get Linux's numbers and structures while the rest of the program keeps
// Zandex's. Prints "[lxrange] SCORE pass=N fail=M".

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zandex/linux_range.h>

// The range: lx_call(n, a1..a6) with Linux's registers, and a signal
// restorer that makes Linux's rt_sigreturn (15).
long lx_call(long n, long a1, long a2, long a3, long a4, long a5, long a6);
void lx_restorer(void);
extern char lx_begin[], lx_end[];
__asm__(
    ".section .text.lxrange,\"ax\",@progbits\n"
    ".globl lx_begin\n"
    "lx_begin:\n"
    ".globl lx_call\n"
    "lx_call:\n"
    "  mov %rdi, %rax\n"
    "  mov %rsi, %rdi\n"
    "  mov %rdx, %rsi\n"
    "  mov %rcx, %rdx\n"
    "  mov %r8, %r10\n"
    "  mov %r9, %r8\n"
    "  mov 8(%rsp), %r9\n"
    "  syscall\n"
    "  ret\n"
    ".globl lx_restorer\n"
    "lx_restorer:\n"
    "  mov $15, %eax\n"
    "  syscall\n"
    "  hlt\n"
    ".globl lx_end\n"
    "lx_end:\n"
    ".text\n");

static int passed, failed;

static void check(int ok, const char* what, long got) {
    if (ok) {
        ++passed;
        printf("[lxrange] ok   %s\n", what);
    } else {
        ++failed;
        printf("[lxrange] FAIL %s (got %ld)\n", what, got);
    }
    fflush(stdout);
}

#define LX0(n) lx_call((n), 0, 0, 0, 0, 0, 0)
#define LX1(n, a) lx_call((n), (long)(a), 0, 0, 0, 0, 0)
#define LX2(n, a, b) lx_call((n), (long)(a), (long)(b), 0, 0, 0, 0)
#define LX3(n, a, b, c) lx_call((n), (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define LX4(n, a, b, c, d) lx_call((n), (long)(a), (long)(b), (long)(c), (long)(d), 0, 0)
#define LX6(n, a, b, c, d, e, f) lx_call((n), (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))

static volatile int gotSignal;
static volatile int gotSignalNumber;

static void onSignal(int sig, siginfo_t* info, void* ctx) {
    (void)info;
    (void)ctx;
    gotSignal = 1;
    gotSignalNumber = sig;
}

static void* threadMain(void* arg) {
    (void)arg;
    long pid = LX0(39);   // getpid: the process's
    long tid = LX0(186);  // gettid: this thread's
    return (void*)(intptr_t)(pid == getpid() && tid > 0 && tid != pid ? 1 : 0);
}

int main(void) {
    const uint64_t length = (uint64_t)(lx_end - lx_begin);
    printf("[lxrange] range %p, %lu bytes\n", (void*)lx_begin, (unsigned long)length);

    check(zdex_linux_range_count() == 0, "no ranges at start", zdex_linux_range_count());
    long r = zdex_linux_range_add(lx_begin, length);
    check(r == 0, "add the range", r);
    check(zdex_linux_range_count() == 1, "one range", zdex_linux_range_count());
    r = zdex_linux_range_add(lx_begin + 4, 8);
    check(r == -EEXIST, "an overlapping range is refused", r);
    r = zdex_linux_range_add(0, 8);
    check(r == -EINVAL, "a range at 0 is refused", r);

    // Identity.
    r = LX0(39);
    check(r == getpid(), "getpid (39)", r);
    r = LX0(186);
    check(r > 0, "gettid (186)", r);
    struct { char sysname[65], nodename[65], release[65], version[65], machine[65], domain[65]; } u;
    r = LX1(63, &u);
    check(r == 0 && strcmp(u.sysname, "Linux") == 0 && strcmp(u.machine, "x86_64") == 0, "uname (63) says Linux", r);

    // Files: the range's own descriptors, the system's paths as they are.
    r = LX3(2, "/tmp/lxrange.txt", 0x241 /* O_WRONLY|O_CREAT|O_TRUNC */, 0644);
    check(r >= 3, "open (2) for writing", r);
    long fd = r;
    r = LX3(1, fd, "written by Linux\n", 17);
    check(r == 17, "write (1)", r);
    unsigned char st[144];
    memset(st, 0, sizeof(st));
    r = LX2(5, fd, st);
    long size = (long)*(uint64_t*)(st + 48);   // glibc's struct stat: st_size at 48
    check(r == 0 && size == 17, "fstat (5) in glibc's layout", size);
    r = LX1(3, fd);
    check(r == 0, "close (3)", r);
    FILE* f = fopen("/tmp/lxrange.txt", "r");
    char line[64] = {0};
    if (f) {
        fgets(line, sizeof(line), f);
        fclose(f);
    }
    check(strcmp(line, "written by Linux\n") == 0, "mlibc reads what the range wrote", 0);

    f = fopen("/tmp/lxrange2.txt", "w");
    if (f) {
        fputs("written by mlibc\n", f);
        fclose(f);
    }
    r = LX4(257, -100 /* AT_FDCWD */, "/tmp/lxrange2.txt", 0, 0);   // openat
    check(r >= 0, "openat (257)", r);
    fd = r;
    memset(line, 0, sizeof(line));
    r = LX3(0, fd, line, sizeof(line) - 1);
    check(r == 17 && strcmp(line, "written by mlibc\n") == 0, "read (0) what mlibc wrote", r);
    LX1(3, fd);

    char cwd[256] = {0}, mine[256] = {0};
    r = LX2(79, cwd, sizeof(cwd));
    getcwd(mine, sizeof(mine));
    check(r > 0 && strcmp(cwd, mine) == 0, "getcwd (79) is the system's path", r);

    char exe[256] = {0};
    r = LX3(89, "/proc/self/exe", exe, sizeof(exe) - 1);
    check(r > 0 && strcmp(exe, "/t/linux-range-test") == 0, "readlink (89) of /proc/self/exe as it is", r);

    r = LX4(257, -100, "/proc/self/status", 0, 0);
    fd = r;
    char status[1024] = {0};
    long n = r >= 0 ? LX3(0, fd, status, sizeof(status) - 1) : r;
    if (r >= 0) LX1(3, fd);
    check(n > 0 && strstr(status, "Pid:") != NULL, "/proc/self/status through the range", n);

    // Memory.
    long addr = LX6(9, 0, 65536, 3 /* PROT_READ|WRITE */, 0x22 /* MAP_PRIVATE|ANONYMOUS */, -1, 0);
    check(addr > 0 && (addr & 4095) == 0, "mmap (9) anonymous", addr);
    if (addr > 0) {
        memset((void*)addr, 0x5a, 65536);
        r = LX3(10, addr, 4096, 1 /* PROT_READ */);
        check(r == 0, "mprotect (10)", r);
        r = LX2(11, addr, 65536);
        check(r == 0, "munmap (11)", r);
    }

    // Time and randomness.
    struct timespec ts = {0, 0};
    r = LX2(228, 1 /* CLOCK_MONOTONIC */, &ts);
    check(r == 0 && (ts.tv_sec > 0 || ts.tv_nsec > 0), "clock_gettime (228)", r);
    unsigned char rnd[32] = {0};
    r = LX3(318, rnd, sizeof(rnd), 0);
    check(r == 32, "getrandom (318)", r);
    int word = 0;
    r = LX6(202, &word, 1 /* FUTEX_WAKE */, 1, 0, 0, 0);
    check(r == 0, "futex wake (202) with no waiter", r);

    // Signals: Linux's masks (signal N at bit N-1) and a handler installed
    // through rt_sigaction with the range's restorer.
    uint64_t set = 1ull << (SIGUSR1 - 1), old = 0;
    r = LX4(14, 0 /* SIG_BLOCK */, &set, &old, 8);
    sigset_t cur;
    sigemptyset(&cur);
    sigprocmask(SIG_BLOCK, NULL, &cur);
    check(r == 0 && sigismember(&cur, SIGUSR1) == 1, "rt_sigprocmask (14) blocks what mlibc sees blocked", r);
    LX4(14, 1 /* SIG_UNBLOCK */, &set, NULL, 8);
    sigprocmask(SIG_BLOCK, NULL, &cur);
    check(sigismember(&cur, SIGUSR1) == 0, "and unblocks it", 0);

    struct { uint64_t handler, flags, restorer, mask; } act = {
        (uint64_t)(uintptr_t)onSignal, 0x04000004 /* SA_SIGINFO|SA_RESTORER */,
        (uint64_t)(uintptr_t)lx_restorer, 0};
    r = LX4(13, SIGUSR2, &act, NULL, 8);
    check(r == 0, "rt_sigaction (13)", r);
    r = LX3(234, getpid(), LX0(186), SIGUSR2);   // tgkill
    check(r == 0 && gotSignal && gotSignalNumber == SIGUSR2, "tgkill (234) runs the handler, rt_sigreturn (15) returns", r);
    check(getpid() == (pid_t)LX0(39), "the program goes on after the handler", 0);

    // Threads share the ranges.
    pthread_t t;
    void* res = NULL;
    r = pthread_create(&t, NULL, threadMain, NULL);
    if (r == 0) pthread_join(t, &res);
    check(r == 0 && res == (void*)1, "another thread's calls from the range", r);

    // mlibc's own calls (outside the range) still work.
    struct stat sb;
    r = stat("/tmp/lxrange.txt", &sb);
    check(r == 0 && sb.st_size == 17, "mlibc's stat outside the range", r);

    // Removing it.
    r = zdex_linux_range_remove(lx_begin + 1);
    check(r == -ENOENT, "remove needs the start", r);
    r = zdex_linux_range_remove(lx_begin);
    check(r == 0 && zdex_linux_range_count() == 0, "remove", r);
    for (int i = 0; i < 8; ++i) zdex_linux_range_add(lx_begin + i * 16, 8);
    r = zdex_linux_range_add(lx_begin + 200, 8);
    check(r == -ENOSPC, "at most 8 ranges", r);
    zdex_linux_range_clear();
    check(zdex_linux_range_count() == 0, "clear", zdex_linux_range_count());

    printf("[lxrange] SCORE pass=%d fail=%d\n", passed, failed);
    return failed ? 1 : 0;
}
