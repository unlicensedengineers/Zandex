/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_NET_TC_ACT_TC_MIRRED_H
#define _LKPI_WRAP_NET_TC_ACT_TC_MIRRED_H
#include <net/pkt_cls.h>
#define is_tcf_mirred_egress_redirect(a) ((void)(a), false)
#define tcf_mirred_dev(a) ((void)(a), (struct net_device*)NULL)
#endif
