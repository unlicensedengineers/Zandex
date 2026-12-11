/* SPDX-License-Identifier: GPL-2.0 */
/* Everything the Linux driver layer offers; every <linux/...> header of ours includes it. */
#ifndef _LKPI_LKPI_H
#define _LKPI_LKPI_H
#include <lkpi/base.h>
#include <lkpi/kernel.h>
#include <lkpi/device.h>
#include <lkpi/net.h>
#include <lkpi/cleanup.h>
#include <net/net_namespace.h>
#include <lkpi/crypto.h>
#include <lkpi/extra.h>
#define _LKPI_COMPLETE
#ifdef _LKPI_WRAP_NETLINK_H
#include <linux/netlink.h>
#endif

#endif
