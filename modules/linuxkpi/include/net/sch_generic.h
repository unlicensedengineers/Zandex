/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_NET_SCH_GENERIC_H
#define _LKPI_NET_SCH_GENERIC_H
#include <lkpi/lkpi.h>
static inline bool qdisc_all_tx_empty(const struct net_device* dev) { (void)dev; return true; }
#endif
