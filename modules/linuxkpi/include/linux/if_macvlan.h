/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_LINUX_IF_MACVLAN_H
#define _LKPI_WRAP_LINUX_IF_MACVLAN_H
#include <lkpi/lkpi.h>
/* no macvlan devices: nothing to offload to a NIC's L2 forwarding */
struct macvlan_dev { struct net_device* dev; struct net_device* lowerdev; };
#define macvlan_dev_real_dev(d) ((struct net_device*)NULL)
#define macvlan_release_l2fw_offload(d) 0
#endif
