/* SPDX-License-Identifier: GPL-2.0 */
/* Linux's own include/linux/netlink.h (fetched as include/real/), once the
 * layer is complete; a uapi header reaching this while lkpi.h is still being
 * read gets the uapi part only, and lkpi.h adds the rest at its end. */
#ifndef _LKPI_WRAP_NETLINK_H
#define _LKPI_WRAP_NETLINK_H
#include <lkpi/lkpi.h>
#include_next <linux/netlink.h>
#endif
#if defined(_LKPI_COMPLETE) && !defined(_LKPI_REAL_NETLINK_DONE)
#define _LKPI_REAL_NETLINK_DONE
#include <real/linux/netlink.h>
#endif
