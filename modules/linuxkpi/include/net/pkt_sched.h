/* SPDX-License-Identifier: GPL-2.0 */
/* No queueing disciplines: frames go straight to the driver. */
#ifndef _LKPI_NET_PKT_SCHED_H
#define _LKPI_NET_PKT_SCHED_H
#include <lkpi/lkpi.h>
#include <linux/pkt_sched.h>
/* mqprio's offload request: built only by tc, which there is none of */
#define TC_MQPRIO_F_MODE (1U << 0)
#define TC_MQPRIO_F_SHAPER (1U << 1)
#define TC_MQPRIO_F_MIN_RATE (1U << 2)
#define TC_MQPRIO_F_MAX_RATE (1U << 3)
struct tc_mqprio_qopt_offload {
    struct tc_mqprio_qopt qopt;
    struct netlink_ext_ack* extack;
    u16 mode;
    u16 shaper;
    u32 flags;
    u64 min_rate[TC_QOPT_MAX_QUEUE];
    u64 max_rate[TC_QOPT_MAX_QUEUE];
    unsigned long preemptible_tcs;
};
#endif
