/* Linux's large-file (LFS64) names for OpenJDK on mlibc, force-included by
 * tools/build-jdk.sh. off_t is 64 bits here, so each *64 call is the plain one;
 * mlibc declares them only with its Linux option, which this build lacks.
 * (JDK 22 stopped using them: JDK-8318696.) */
#if !defined(ZANDEX_JDK_LFS64_H) && !defined(__ASSEMBLER__)
#define ZANDEX_JDK_LFS64_H

#include <sys/types.h>
#include <sys/statvfs.h>

#define lseek64 lseek
#define open64 open
#define openat64 openat
#define creat64 creat
#define pread64 pread
#define pwrite64 pwrite
#define ftruncate64 ftruncate
#define truncate64 truncate
#define fstat64 fstat
#define lstat64 lstat
#define fstatat64 fstatat
#define mmap64 mmap
#define readdir64 readdir
#define readdir64_r readdir_r
#define dirent64 dirent
#define fopen64 fopen
#define fseeko64 fseeko
#define ftello64 ftello
#define posix_fallocate64 posix_fallocate
#define fallocate64 fallocate
#define lockf64 lockf
#define getrlimit64 getrlimit
#define setrlimit64 setrlimit
#define rlimit64 rlimit
#define sendfile64 sendfile
#define flock64 flock
#define posix_fadvise64 posix_fadvise
#define mkstemp64 mkstemp
#define tmpfile64 tmpfile
#define fgetpos64 fgetpos
#define fsetpos64 fsetpos
#define fpos64_t fpos_t
#define nftw64 nftw
#define ftw64 ftw
#define glob64 glob
#define globfree64 globfree
#define glob64_t glob_t
#define scandir64 scandir
#define alphasort64 alphasort
#ifndef stat64
#define stat64 stat
#endif

/* mlibc's struct statvfs64 is behind the same option: the plain one. */
#define statvfs64 statvfs
#define fstatvfs64 fstatvfs

#endif
