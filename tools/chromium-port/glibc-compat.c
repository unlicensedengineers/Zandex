/* glibc names that Chromium's Rust standard library (built for
   x86_64-unknown-linux-gnu) links against and mlibc does not export.
   tools/chromium-port/build.sh compiles this into libcr-glibc.a, which the
   target's compiler wrapper adds to every link. Files are 64-bit already, so
   each *64 name is the plain call; glibc's struct stat64 on x86-64 is the
   kernel's struct stat, which mlibc's is too. */
#include <fcntl.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

_Static_assert(sizeof(struct stat) == 144, "struct stat is not glibc's stat64");
_Static_assert(sizeof(off_t) == 8, "off_t is not 64-bit");

int open64(const char *path, int flags, ...) {
  mode_t mode = 0;
  if (flags & (O_CREAT | O_TMPFILE)) {
    va_list ap;
    va_start(ap, flags);
    mode = va_arg(ap, mode_t);
    va_end(ap);
  }
  return open(path, flags, mode);
}

off_t lseek64(int fd, off_t offset, int whence) { return lseek(fd, offset, whence); }

void *mmap64(void *address, size_t length, int prot, int flags, int fd, off_t offset) {
  return mmap(address, length, prot, flags, fd, offset);
}

int fstat64(int fd, struct stat *st) { return fstat(fd, st); }
