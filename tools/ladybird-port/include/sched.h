/* mlibc's, and what Linux adds to it (libc). */
#ifndef _INSTANTOS_SCHED_H
#define _INSTANTOS_SCHED_H
#include_next <sched.h>
#include <stddef.h>
#include <string.h>
#include <sys/types.h>
#include <bits/cpu_set.h>
#ifdef __cplusplus
extern "C" {
#endif
int sched_getcpu(void);
int sched_getaffinity(pid_t pid, size_t size, cpu_set_t *set);
int sched_setaffinity(pid_t pid, size_t size, const cpu_set_t *set);
#ifndef CPU_SETSIZE
#define CPU_SETSIZE __CPU_SETSIZE
#define CPU_ZERO(set) memset((set), 0, sizeof(cpu_set_t))
#define CPU_SET(cpu, set) ((void)((set)->__bits[(cpu) / __NCPUBITS] |= 1UL << ((cpu) % __NCPUBITS)))
#define CPU_CLR(cpu, set) ((void)((set)->__bits[(cpu) / __NCPUBITS] &= ~(1UL << ((cpu) % __NCPUBITS))))
#define CPU_ISSET(cpu, set) (((set)->__bits[(cpu) / __NCPUBITS] >> ((cpu) % __NCPUBITS)) & 1)
static inline int __instantos_cpu_count(const cpu_set_t *set) {
	int n = 0;
	for (size_t i = 0; i < sizeof(set->__bits) / sizeof(set->__bits[0]); i++) n += __builtin_popcountl(set->__bits[i]);
	return n;
}
#define CPU_COUNT(set) __instantos_cpu_count(set)
#endif
#ifndef CPU_ALLOC
#include <stdlib.h>
#define CPU_ALLOC_SIZE(n) (sizeof(cpu_set_t))
#define CPU_ALLOC(n) ((cpu_set_t *)calloc(1, sizeof(cpu_set_t)))
#define CPU_FREE(set) free(set)
#define CPU_ZERO_S(size, set) memset((set), 0, (size))
#define CPU_SET_S(cpu, size, set) CPU_SET(cpu, set)
#define CPU_CLR_S(cpu, size, set) CPU_CLR(cpu, set)
#define CPU_ISSET_S(cpu, size, set) CPU_ISSET(cpu, set)
#define CPU_COUNT_S(size, set) CPU_COUNT(set)
#endif
/* Linux's clone: InstantOS has fork and pthreads; clone fails with ENOSYS (libc). */
#ifndef CLONE_VM
#define CSIGNAL 0x000000ff
#define CLONE_VM 0x00000100
#define CLONE_FS 0x00000200
#define CLONE_FILES 0x00000400
#define CLONE_SIGHAND 0x00000800
#define CLONE_PIDFD 0x00001000
#define CLONE_PTRACE 0x00002000
#define CLONE_VFORK 0x00004000
#define CLONE_PARENT 0x00008000
#define CLONE_THREAD 0x00010000
#define CLONE_NEWNS 0x00020000
#define CLONE_SYSVSEM 0x00040000
#define CLONE_SETTLS 0x00080000
#define CLONE_PARENT_SETTID 0x00100000
#define CLONE_CHILD_CLEARTID 0x00200000
#define CLONE_DETACHED 0x00400000
#define CLONE_UNTRACED 0x00800000
#define CLONE_CHILD_SETTID 0x01000000
#define CLONE_NEWCGROUP 0x02000000
#define CLONE_NEWUTS 0x04000000
#define CLONE_NEWIPC 0x08000000
#define CLONE_NEWUSER 0x10000000
#define CLONE_NEWPID 0x20000000
#define CLONE_NEWNET 0x40000000
#define CLONE_IO 0x80000000
#endif
int clone(int (*__fn)(void *), void *__stack, int __flags, void *__arg, ...);
int unshare(int __flags);
int setns(int __fd, int __nstype);
/* <pthread.h> has these behind mlibc's Linux option. */
struct __mlibc_thread_data;
int pthread_getaffinity_np(struct __mlibc_thread_data *thread, size_t size, cpu_set_t *set);
int pthread_setaffinity_np(struct __mlibc_thread_data *thread, size_t size, const cpu_set_t *set);
#ifdef __cplusplus
}
#endif
#endif
