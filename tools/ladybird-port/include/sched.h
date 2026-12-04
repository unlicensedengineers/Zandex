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
/* <pthread.h> has these behind mlibc's Linux option. */
struct __mlibc_thread_data;
int pthread_getaffinity_np(struct __mlibc_thread_data *thread, size_t size, cpu_set_t *set);
int pthread_setaffinity_np(struct __mlibc_thread_data *thread, size_t size, const cpu_set_t *set);
#ifdef __cplusplus
}
#endif
#endif
