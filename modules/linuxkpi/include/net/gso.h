/* SPDX-License-Identifier: GPL-2.0 */
/* No segmentation offload: nothing here is ever GSO (skb_is_gso is false). */
#ifndef _LKPI_NET_GSO_H
#define _LKPI_NET_GSO_H
#include <lkpi/lkpi.h>
static inline struct sk_buff* skb_gso_segment(struct sk_buff* skb, netdev_features_t features) {
    (void)skb; (void)features; return (struct sk_buff*)ERR_PTR(-EOPNOTSUPP); }
#endif
