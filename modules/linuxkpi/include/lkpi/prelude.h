/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Forced into every Linux source (-include): the configuration Zandex builds
 * Linux drivers with, and kconfig.h's IS_ENABLED machinery.
 */
#ifndef _LKPI_PRELUDE_H
#define _LKPI_PRELUDE_H

#define __KERNEL__ 1
#define MODULE 1
#define __LINUX_LKPI__ 1

#define CONFIG_X86 1
#define CONFIG_X86_64 1
#define CONFIG_64BIT 1
#define CONFIG_PCI 1
#define CONFIG_PCI_MSI 1
#define CONFIG_NET 1
#ifndef LKPI_NO_INET
#define CONFIG_INET 1
#endif
#define CONFIG_HZ 1000
#define CONFIG_NR_CPUS 64
#define CONFIG_PM 1
#define CONFIG_PM_SLEEP 1

/* include/linux/kconfig.h */
#define __ARG_PLACEHOLDER_1 0,
#define __take_second_arg(__ignored, val, ...) val
#define __is_defined(x) ___is_defined(x)
#define ___is_defined(val) ____is_defined(__ARG_PLACEHOLDER_##val)
#define ____is_defined(arg1_or_junk) __take_second_arg(arg1_or_junk 1, 0)
#define __or(x, y) ___or(x, y)
#define ___or(x, y) ____or(__ARG_PLACEHOLDER_##x, y)
#define ____or(arg1_or_junk, y) __take_second_arg(arg1_or_junk 1, y)
#define IS_BUILTIN(option) __is_defined(option)
#define IS_MODULE(option) __is_defined(option##_MODULE)
#define IS_REACHABLE(option) __or(IS_BUILTIN(option), IS_MODULE(option))
#define IS_ENABLED(option) __or(IS_BUILTIN(option), IS_MODULE(option))

/* Byte order of constants, usable in enums and initializers (uapi headers
 * use these before any other header is read). */
#define ___constant_swab16(x) ((unsigned short)__builtin_bswap16((unsigned short)(x)))
#define ___constant_swab32(x) ((unsigned int)__builtin_bswap32((unsigned int)(x)))
#define ___constant_swab64(x) ((unsigned long long)__builtin_bswap64((unsigned long long)(x)))
#define __constant_htonl(x) ___constant_swab32(x)
#define __constant_ntohl(x) ___constant_swab32(x)
#define __constant_htons(x) ___constant_swab16(x)
#define __constant_ntohs(x) ___constant_swab16(x)
#define __constant_cpu_to_be16(x) ___constant_swab16(x)
#define __constant_cpu_to_be32(x) ___constant_swab32(x)
#define __constant_cpu_to_be64(x) ___constant_swab64(x)
#define __constant_be16_to_cpu(x) ___constant_swab16(x)
#define __constant_be32_to_cpu(x) ___constant_swab32(x)
#define __constant_be64_to_cpu(x) ___constant_swab64(x)
#define __constant_cpu_to_le16(x) ((unsigned short)(x))
#define __constant_cpu_to_le32(x) ((unsigned int)(x))
#define __constant_cpu_to_le64(x) ((unsigned long long)(x))
#define __constant_le16_to_cpu(x) ((unsigned short)(x))
#define __constant_le32_to_cpu(x) ((unsigned int)(x))
#define __constant_le64_to_cpu(x) ((unsigned long long)(x))

/* The whole layer before the first line of a Linux file, so its headers are
 * read in one order whatever the file includes first (a uapi header reaching a
 * wrapper half-way through used to see half the layer). A file's own pr_fmt
 * then redefines ours (-Wno-macro-redefined). */
#ifndef __ASSEMBLER__
#include <lkpi/lkpi.h>
#endif

#endif
