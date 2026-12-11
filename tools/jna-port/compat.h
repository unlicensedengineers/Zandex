/* Force-included into JNA's native code (tools/build-jna.sh). mlibc's
 * strerror_r is GNU's (returns char *) under _GNU_SOURCE; JNA wants POSIX's. */
#include <stddef.h>
#include <string.h>
int __xpg_strerror_r(int, char *, size_t);
#define strerror_r __xpg_strerror_r
