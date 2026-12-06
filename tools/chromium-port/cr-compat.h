/* Included before every C and C++ file of Chromium's build for InstantOS
   (tools/chromium-port/build.sh): glibc names mlibc lacks. Functions declared
   here that the system does not have are in libc as stubs failing with ENOSYS. */
#ifndef INSTANTOS_CR_COMPAT_H
#define INSTANTOS_CR_COMPAT_H
#if !defined(__ASSEMBLER__)
#include <stddef.h>
#include <sys/types.h>
/* Files are 64-bit already: the LFS names are the plain ones. */
#define ftruncate64 ftruncate
#define lseek64 lseek
#define pread64 pread
#define pwrite64 pwrite
#define open64 open
#define fstat64 fstat
#define stat64 stat
#define lstat64 lstat
#define mmap64 mmap
#define off64_t off_t
#define fopen64 fopen
#define fseeko64 fseeko
#define ftello64 ftello
/* Linux mprotect flags (V8's memory protection keys, unused here). */
#ifndef PROT_GROWSDOWN
#define PROT_GROWSDOWN 0x01000000
#define PROT_GROWSUP 0x02000000
#endif
/* prctl and wait options the kernel does not have (crashpad). */
#ifndef PR_SET_PTRACER
#define PR_SET_PTRACER 0x59616d61
#define PR_SET_PTRACER_ANY (-1UL)
#endif
#ifndef __WALL
#define __WALL 0x40000000
#define __WCLONE 0x80000000
#define __WNOTHREAD 0x20000000
#endif
/* Linux socket options mlibc's headers lack (the kernel refuses unknown ones). */
#ifndef IP_RECVTOS
#define IP_RECVTOS 13
#endif
#ifndef IP_DEFAULT_MULTICAST_TTL
#define IP_DEFAULT_MULTICAST_TTL 1
#define IP_DEFAULT_MULTICAST_LOOP 1
#endif
#ifndef TCP_USER_TIMEOUT
#define TCP_USER_TIMEOUT 18
#endif
/* Linux names the sandbox's policies and crashpad's ELF reader use. */
#ifndef TCGETS
#define TCGETS 0x5401
#endif
#ifndef MAP_DENYWRITE
#define MAP_DENYWRITE 0x0800
#endif
#ifndef MAP_LOCKED
#define MAP_LOCKED 0x2000
#endif
#ifndef RUSAGE_THREAD
#define RUSAGE_THREAD 1
#endif
#ifndef STT_COMMON
#define STT_COMMON 5
#endif
#ifndef ELF64_ST_VISIBILITY
#define ELF32_ST_VISIBILITY(o) ((o) & 0x03)
#define ELF64_ST_VISIBILITY(o) ((o) & 0x03)
#endif
#ifdef __cplusplus
extern "C" {
#endif
int fallocate(int __fd, int __mode, off_t __offset, off_t __length);
int mincore(void *__address, size_t __length, unsigned char *__vector);
long syscall(long __number, ...);
#ifdef __cplusplus
}
#endif
#endif
#endif
