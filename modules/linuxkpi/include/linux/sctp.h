/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_LINUX_SCTP_H
#define _LKPI_WRAP_LINUX_SCTP_H
#include <lkpi/lkpi.h>
/* the SCTP header (ixgbe offloads its CRC) */
struct sctphdr { __be16 source; __be16 dest; __be32 vtag; __le32 checksum; };
#endif
