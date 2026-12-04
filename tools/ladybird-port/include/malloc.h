/* What glibc's malloc.h declares and the ports use (libc). */
#ifndef _INSTANTOS_MALLOC_H
#define _INSTANTOS_MALLOC_H
#include <stdlib.h>
#ifdef __cplusplus
extern "C" {
#endif
size_t malloc_usable_size(void *__ptr);
void *memalign(size_t __alignment, size_t __size);
int malloc_trim(size_t __pad);
#ifdef __cplusplus
}
#endif
#endif
