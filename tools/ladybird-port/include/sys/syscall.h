/* Linux's syscall numbers for x86-64 that the ports name. syscall() is in libc
 * (mlibc's InstantOS sysdeps): futex, getrandom, gettid and getpid work, the
 * rest fails with ENOSYS, from which callers fall back. */
#ifndef _INSTANTOS_SYS_SYSCALL_H
#define _INSTANTOS_SYS_SYSCALL_H
/* INSTANTOS_FULL_LINUX_SYSCALLS (Chromium): every number, generated from the
   kernel's <asm/unistd_64.h> by tools/chromium-port/build.sh. */
#ifdef INSTANTOS_FULL_LINUX_SYSCALLS
#include <instantos-linux-syscalls.h>
#else
#define SYS_read 0
#define SYS_write 1
#define SYS_close 3
#define SYS_mmap 9
#define SYS_munmap 11
#define SYS_rt_sigprocmask 14
#define SYS_mremap 25
#define SYS_madvise 28
#define SYS_capget 125
#define SYS_capset 126
#define SYS_gettid 186
#define SYS_tkill 200
#define SYS_futex 202
#define SYS_tgkill 234
#define SYS_mbind 237
#define SYS_set_mempolicy 238
#define SYS_get_mempolicy 239
#define SYS_prlimit64 302
#define SYS_sched_getcpu 309
#define SYS_getrandom 318
#define SYS_memfd_create 319
#define SYS_membarrier 324
#define SYS_mlock2 325
#define SYS_copy_file_range 326
#define SYS_statx 332
#define SYS_rseq 334
#define SYS_pidfd_open 434
#define SYS_clone3 435
#define SYS_close_range 436
#define SYS_openat2 437
#define __NR_mremap SYS_mremap
#define __NR_madvise SYS_madvise
#define __NR_gettid SYS_gettid
#define __NR_tgkill SYS_tgkill
#define __NR_futex SYS_futex
#define __NR_getrandom SYS_getrandom
#define __NR_memfd_create SYS_memfd_create
#define __NR_membarrier SYS_membarrier
#define __NR_mlock2 SYS_mlock2
#define __NR_statx SYS_statx
#define __NR_rseq SYS_rseq
#define __NR_set_mempolicy SYS_set_mempolicy
#define __NR_get_mempolicy SYS_get_mempolicy
#define __NR_mbind SYS_mbind
#endif
#ifdef __cplusplus
extern "C" {
#endif
long syscall(long __number, ...);
#ifdef __cplusplus
}
#endif
#endif
