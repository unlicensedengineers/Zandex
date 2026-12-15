/* SPDX-License-Identifier: GPL-2.0 */
/* Checksums: the layer's (csum_partial, csum_fold, ...) in lkpi/net.h. The
 * kernel's stack offloads nothing to a NIC, so the TCP/UDP pseudo-header
 * helpers drivers use for offload set-up are never reached with real work. */
#ifndef _LKPI_NET_CHECKSUM_H
#define _LKPI_NET_CHECKSUM_H
#include <lkpi/lkpi.h>
#endif
