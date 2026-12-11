/* SPDX-License-Identifier: GPL-2.0 */
/* Wireless extensions are not built (no CONFIG_CFG80211_WEXT). */
#ifndef _LKPI_NET_IW_HANDLER_H
#define _LKPI_NET_IW_HANDLER_H
#include <lkpi/lkpi.h>
#include <linux/wireless.h>
struct iw_request_info { __u16 cmd; __u16 flags; };
#endif
