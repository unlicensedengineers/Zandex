// SPDX-License-Identifier: GPL-2.0
/* Linux's bnx2 (drivers/net/ethernet/broadcom/bnx2.c, unchanged): Broadcom
 * NetXtreme II (BCM5706/5708/5709/5716), the servers' gigabit NICs. Its
 * firmware comes from /System/Firmware/bnx2. */
#include <lkpi/glue.h>

static const IdrvPciMatch matches[] = {
    { 0x14e4, 0x164a, 0, 0 }, { 0x14e4, 0x16aa, 0, 0 },   /* 5706, 5706S */
    { 0x14e4, 0x164c, 0, 0 }, { 0x14e4, 0x16ac, 0, 0 },   /* 5708, 5708S */
    { 0x14e4, 0x1639, 0, 0 }, { 0x14e4, 0x163a, 0, 0 },   /* 5709, 5709S */
    { 0x14e4, 0x163b, 0, 0 }, { 0x14e4, 0x163c, 0, 0 },   /* 5716, 5716S */
};

LKPI_IDRV_MODULE("linux-bnx2", "Broadcom NetXtreme II (Linux 6.12 bnx2)", matches);
