/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_LINUX_PTP_CLASSIFY_H
#define _LKPI_WRAP_LINUX_PTP_CLASSIFY_H
#include <lkpi/lkpi.h>
#define PTP_CLASS_NONE 0x00
#define PTP_CLASS_V1 0x01
#define PTP_CLASS_V2 0x02
#define PTP_CLASS_VMASK 0x0f
#define PTP_CLASS_IPV4 0x10
#define PTP_CLASS_IPV6 0x20
#define PTP_CLASS_L2 0x40
#define PTP_CLASS_PMASK 0x70
#define PTP_EV_PORT 319
#define ptp_classify_raw(skb) PTP_CLASS_NONE
#endif
