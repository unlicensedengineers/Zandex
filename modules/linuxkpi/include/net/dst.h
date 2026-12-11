/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_NET_DST_H
#define _LKPI_NET_DST_H
#include <lkpi/lkpi.h>
#ifndef skb_dst_drop
static inline void skb_dst_drop(struct sk_buff* skb) { skb->_skb_refdst = 0; }
#endif
#endif
