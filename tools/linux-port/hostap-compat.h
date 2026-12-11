/* Forced into hostap and libnl-tiny builds: what the sysroot's linux/types.h
 * lacks of the uapi one (tools/linux-port/build-hostap.sh). */
#pragma once
#include <linux/types.h>
#ifndef __aligned_u64
#define __aligned_u64 __u64 __attribute__((aligned(8)))
#define __aligned_be64 __be64 __attribute__((aligned(8)))
#define __aligned_le64 __le64 __attribute__((aligned(8)))
#endif
#include <linux/sockios.h>   /* SIOCSIFHWADDR ..., which mlibc's sys/ioctl.h lacks */
