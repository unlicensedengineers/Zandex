/* SPDX-License-Identifier: GPL-2.0 */
/* Traffic-control classifier offload: there is no tc, so no request ever
 * reaches a driver's ndo_setup_tc. The types (after include/net/pkt_cls.h and
 * flow_offload.h) only let drivers that support it compile. */
#ifndef _LKPI_WRAP_NET_PKT_CLS_H
#define _LKPI_WRAP_NET_PKT_CLS_H
#include <lkpi/lkpi.h>
#include <net/sch_generic.h>
#include <linux/pkt_cls.h>
struct tc_action { int dummy; };
struct tcf_exts { int nr_actions; struct tc_action** actions; };
struct tcf_result;
#define tcf_exts_has_actions(exts) ((exts)->nr_actions > 0)
#define tcf_exts_for_each_action(i, a, exts) \
    for (i = 0; i < (exts)->nr_actions && ((a) = (exts)->actions[i]); i++)
struct flow_cls_common_offload {
    u32 chain_index;
    __be16 protocol;
    u32 prio;
    struct netlink_ext_ack* extack;
};
struct tc_cls_u32_knode {
    struct tcf_exts* exts;
    struct tcf_result* res;
    struct tc_u32_sel* sel;
    u32 handle;
    u32 val;
    u32 mask;
    u32 link_handle;
    u8 fshift;
};
struct tc_cls_u32_hnode { u32 handle; u32 prio; unsigned int divisor; };
enum tc_clsu32_command {
    TC_CLSU32_NEW_KNODE, TC_CLSU32_REPLACE_KNODE, TC_CLSU32_DELETE_KNODE,
    TC_CLSU32_NEW_HNODE, TC_CLSU32_REPLACE_HNODE, TC_CLSU32_DELETE_HNODE,
};
struct tc_cls_u32_offload {
    struct flow_cls_common_offload common;
    enum tc_clsu32_command command;
    union { struct tc_cls_u32_knode knode; struct tc_cls_u32_hnode hnode; };
};
#define tc_cls_can_offload_and_chain0(dev, common) ((void)(dev), (void)(common), false)
#define tc_can_offload(dev) false
/* blocks: never bound */
#define flow_block_cb_setup_simple(f, list, cb, cb_ident, cb_priv, ingress_only) \
    ((void)(f), (void)(list), (void)(cb), -EOPNOTSUPP)
#endif
