/* Linux's <sys/swap.h>. Zandex has no swap: swapon/swapoff fail with ENOSYS. */
#ifndef _INSTANTOS_SYS_SWAP_H
#define _INSTANTOS_SYS_SWAP_H
#include <errno.h>

#define SWAP_FLAG_PREFER 0x8000
#define SWAP_FLAG_PRIO_MASK 0x7fff
#define SWAP_FLAG_PRIO_SHIFT 0
#define SWAP_FLAG_DISCARD 0x10000

static inline int swapon(const char *path, int flags) { (void)path; (void)flags; errno = ENOSYS; return -1; }
static inline int swapoff(const char *path) { (void)path; errno = ENOSYS; return -1; }
#endif
