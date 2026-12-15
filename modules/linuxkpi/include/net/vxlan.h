/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_NET_VXLAN_H
#define _LKPI_WRAP_NET_VXLAN_H
#include <lkpi/lkpi.h>
#define VXLAN_F_IPV6 0x20
/* outer IP, UDP and VXLAN headers and the inner Ethernet header */
#define vxlan_headroom(flags) ((((flags) & VXLAN_F_IPV6) ? 40 : 20) + 8 + 8 + 14)
#endif
