/* SPDX-License-Identifier: GPL-2.0 */
/* No bridges: the uapi constants (BRIDGE_MODE_*) a driver's bridge-link
 * ops use, nothing more. */
#ifndef _LKPI_WRAP_IF_BRIDGE_H
#define _LKPI_WRAP_IF_BRIDGE_H
#include <lkpi/lkpi.h>
#include_next <linux/if_bridge.h>
#include <linux/rtnetlink.h>
#include <net/netlink.h>
#define ndo_dflt_bridge_getlink(skb, pid, seq, dev, mode, flags, mask, nlflags, filter_mask, fill) \
    ((void)(skb), (void)(dev), -EOPNOTSUPP)
#endif
