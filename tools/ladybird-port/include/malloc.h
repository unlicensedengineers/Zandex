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
/* Zeros: mlibc keeps no such statistics. */
struct mallinfo { int arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost; };
struct mallinfo2 { size_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost; };
struct mallinfo mallinfo(void);
struct mallinfo2 mallinfo2(void);
int mallopt(int __param, int __value);
#define M_ARENA_MAX -8
#ifdef __cplusplus
}
#endif
#endif
