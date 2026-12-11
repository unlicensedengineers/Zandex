/* Force-included into LWJGL's native sources on Zandex (tools/build-lwjgl.sh):
 * what mlibc lacks that LWJGL's generated bindings call. Nothing Minecraft
 * uses; they fail as a kernel without them would. */
#ifndef ZANDEX_LWJGL_H
#define ZANDEX_LWJGL_H
#if !defined(__ASSEMBLER__) && !defined(__cplusplus)
#include <errno.h>
#include <sys/types.h>
#include <sys/uio.h>

static inline ssize_t process_vm_readv(pid_t pid, const struct iovec* local, unsigned long liovcnt,
                                       const struct iovec* remote, unsigned long riovcnt, unsigned long flags) {
    (void)pid; (void)local; (void)liovcnt; (void)remote; (void)riovcnt; (void)flags;
    errno = ENOSYS;
    return -1;
}

static inline ssize_t process_vm_writev(pid_t pid, const struct iovec* local, unsigned long liovcnt,
                                        const struct iovec* remote, unsigned long riovcnt, unsigned long flags) {
    (void)pid; (void)local; (void)liovcnt; (void)remote; (void)riovcnt; (void)flags;
    errno = ENOSYS;
    return -1;
}
#endif
#endif
