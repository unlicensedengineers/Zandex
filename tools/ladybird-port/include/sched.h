/* mlibc's, and what Linux adds to it (libc). */
#ifndef _INSTANTOS_SCHED_H
#define _INSTANTOS_SCHED_H
#include_next <sched.h>
#ifdef __cplusplus
extern "C" {
#endif
int sched_getcpu(void);
#ifdef __cplusplus
}
#endif
#endif
