#ifndef _INSTANTOS_SYS_RANDOM_H
#define _INSTANTOS_SYS_RANDOM_H
#include <sys/types.h>
#define GRND_NONBLOCK 1
#define GRND_RANDOM 2
#define GRND_INSECURE 4
#ifdef __cplusplus
extern "C" {
#endif
ssize_t getrandom(void *__buffer, size_t __length, unsigned int __flags);
int getentropy(void *__buffer, size_t __length);
#ifdef __cplusplus
}
#endif
#endif
