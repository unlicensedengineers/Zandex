/* Linux's <sys/xattr.h>. Zandex's file systems keep no extended attributes:
 * every call fails with ENOTSUP, as on a Linux file system without them. */
#ifndef _INSTANTOS_SYS_XATTR_H
#define _INSTANTOS_SYS_XATTR_H
#include <errno.h>
#include <sys/types.h>

#define XATTR_CREATE 1
#define XATTR_REPLACE 2

#define _INSTANTOS_XATTR_NONE { errno = ENOTSUP; return -1; }
static inline ssize_t getxattr(const char *p, const char *n, void *v, size_t s) { (void)p; (void)n; (void)v; (void)s; _INSTANTOS_XATTR_NONE }
static inline ssize_t lgetxattr(const char *p, const char *n, void *v, size_t s) { (void)p; (void)n; (void)v; (void)s; _INSTANTOS_XATTR_NONE }
static inline ssize_t fgetxattr(int f, const char *n, void *v, size_t s) { (void)f; (void)n; (void)v; (void)s; _INSTANTOS_XATTR_NONE }
static inline int setxattr(const char *p, const char *n, const void *v, size_t s, int fl) { (void)p; (void)n; (void)v; (void)s; (void)fl; _INSTANTOS_XATTR_NONE }
static inline int lsetxattr(const char *p, const char *n, const void *v, size_t s, int fl) { (void)p; (void)n; (void)v; (void)s; (void)fl; _INSTANTOS_XATTR_NONE }
static inline int fsetxattr(int f, const char *n, const void *v, size_t s, int fl) { (void)f; (void)n; (void)v; (void)s; (void)fl; _INSTANTOS_XATTR_NONE }
static inline ssize_t listxattr(const char *p, char *l, size_t s) { (void)p; (void)l; (void)s; _INSTANTOS_XATTR_NONE }
static inline ssize_t llistxattr(const char *p, char *l, size_t s) { (void)p; (void)l; (void)s; _INSTANTOS_XATTR_NONE }
static inline ssize_t flistxattr(int f, char *l, size_t s) { (void)f; (void)l; (void)s; _INSTANTOS_XATTR_NONE }
static inline int removexattr(const char *p, const char *n) { (void)p; (void)n; _INSTANTOS_XATTR_NONE }
static inline int lremovexattr(const char *p, const char *n) { (void)p; (void)n; _INSTANTOS_XATTR_NONE }
static inline int fremovexattr(int f, const char *n) { (void)f; (void)n; _INSTANTOS_XATTR_NONE }
#undef _INSTANTOS_XATTR_NONE
#endif
