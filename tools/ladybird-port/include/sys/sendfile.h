#ifndef _INSTANTOS_SYS_SENDFILE_H
#define _INSTANTOS_SYS_SENDFILE_H
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
ssize_t sendfile(int __out, int __in, off_t *__offset, size_t __count);
#ifdef __cplusplus
}
#endif
#endif
