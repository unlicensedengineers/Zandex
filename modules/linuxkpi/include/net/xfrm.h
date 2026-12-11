/* SPDX-License-Identifier: GPL-2.0 */
/* No IPsec: an skb has no security path to reset. */
#ifndef _LKPI_NET_XFRM_H
#define _LKPI_NET_XFRM_H
#include <lkpi/lkpi.h>
static inline void secpath_reset(struct sk_buff* skb) { (void)skb; }
#endif
