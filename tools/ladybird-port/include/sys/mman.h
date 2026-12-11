/* mlibc's, and mremap(): declared as on Linux, it always fails with ENOSYS (the
 * callers have a fallback: there is no way to move a mapping here). */
#ifndef _INSTANTOS_SYS_MMAN_H
#define _INSTANTOS_SYS_MMAN_H
#include_next <sys/mman.h>
#ifndef MADV_NORMAL
#define MADV_NORMAL 0
#define MADV_RANDOM 1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED 3
#define MADV_DONTNEED 4
#define MADV_FREE 8
#define MADV_REMOVE 9
#define MADV_DONTFORK 10
#define MADV_DOFORK 11
#define MADV_HUGEPAGE 14
#define MADV_NOHUGEPAGE 15
#define MADV_DONTDUMP 16
#define MADV_DODUMP 17
#define MADV_COLLAPSE 25
#endif
#ifndef MREMAP_MAYMOVE
#define MREMAP_MAYMOVE 1
#define MREMAP_FIXED 2
#endif
#ifdef __cplusplus
extern "C" {
#endif
int madvise(void *__addr, size_t __length, int __advice);
void *mremap(void *__old, size_t __old_size, size_t __new_size, int __flags, ...);
int mincore(void *__addr, size_t __length, unsigned char *__vec);
#ifdef __cplusplus
}
#endif
#endif
