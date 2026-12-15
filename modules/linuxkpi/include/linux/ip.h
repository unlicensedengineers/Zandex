/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_IP_H
#define _LKPI_WRAP_IP_H
#include_next <linux/ip.h>
#include <linux/in.h>   /* IPPROTO_*, which Linux's headers bring along */
#include <lkpi/lkpi.h>
#endif
