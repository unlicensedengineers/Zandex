// SPDX-License-Identifier: GPL-2.0
/* Linux's 8139cp (drivers/net/ethernet/realtek/8139cp.c, unchanged): the
 * RTL8139C+ in C+ mode, which is what QEMU's rtl8139 is. */
#include <lkpi/glue.h>

static const IdrvPciMatch matches[] = {
    { 0x10ec, 0x8139, 0, 0 },
    { 0x0357, 0x000a, 0, 0 },   /* TTTech MC322 */
};

LKPI_IDRV_MODULE("linux-8139cp", "Realtek RTL8139C+ (Linux 6.12 8139cp)", matches);
