/* InstantOS is not a Linux kernel: code that asks for one gets 0. */
#ifndef _INSTANTOS_LINUX_VERSION_H
#define _INSTANTOS_LINUX_VERSION_H
#define LINUX_VERSION_CODE 0
#define KERNEL_VERSION(a, b, c) (((a) << 16) + ((b) << 8) + (c))
#endif
