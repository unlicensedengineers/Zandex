// SPDX-License-Identifier: GPL-2.0
/* Linux's tulip (drivers/net/ethernet/dec/tulip, unchanged): DEC 21x4x and
 * its clones, QEMU's tulip being a 21143 (plans/linux-ethernet.md step 1). */
#include <lkpi/glue.h>

/* The vendors in tulip_core.c's table, Ethernet class; the table decides. */
#define V(v) { v, IDRV_PCI_ANY, 0xffff00, 0x020000 }
static const IdrvPciMatch matches[] = {
    V(0x1011), V(0x104a), V(0x10b7), V(0x10d9), V(0x1113), V(0x1186), V(0x11ad),
    V(0x11f6), V(0x1259), V(0x125b), V(0x1282), V(0x1317), V(0x13d1), V(0x1414),
    V(0x14ea), V(0x14f1), V(0x1626), V(0x1737), V(0x17b3), V(0x8086),
};

LKPI_IDRV_MODULE("linux-tulip", "DEC 21x4x Tulip (Linux 6.12 tulip)", matches);
