/* SPDX-License-Identifier: GPL-2.0 */
/* ECN marks are not set: CoDel drops instead. */
#ifndef _LKPI_NET_INET_ECN_H
#define _LKPI_NET_INET_ECN_H
#include <lkpi/lkpi.h>
static inline int INET_ECN_set_ce(struct sk_buff* skb) { (void)skb; return 0; }
#endif
