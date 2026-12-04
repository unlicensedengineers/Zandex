/* mlibc's, with Linux's request encoding (_IO, _IOR, _IOW) and the pty requests ports name. */
#ifndef _INSTANTOS_SYS_IOCTL_H
#define _INSTANTOS_SYS_IOCTL_H
#include_next <sys/ioctl.h>
#include <asm/ioctl.h>
#ifndef TIOCGPTN
#define TIOCGPTN 0x80045430
#endif
#ifndef TIOCSPTLCK
#define TIOCSPTLCK 0x40045431
#endif
#endif
