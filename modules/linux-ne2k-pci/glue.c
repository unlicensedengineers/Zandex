// SPDX-License-Identifier: GPL-2.0
/* Linux's ne2k-pci (drivers/net/ethernet/8390/ne2k-pci.c with 8390.c,
 * unchanged): NE2000-compatible PCI cards such as the RTL8029, which is QEMU's
 * ne2k_pci (plans/linux-ethernet.md step 1). */
#include <lkpi/glue.h>

/* The vendors in ne2k-pci.c's table, Ethernet class; the table decides. */
#define V(v) { v, IDRV_PCI_ANY, 0xffff00, 0x020000 }
static const IdrvPciMatch matches[] = {
    V(0x1050), V(0x10bd), V(0x10ec), V(0x1106), V(0x11f6), V(0x12c3), V(0x4a14),
    V(0x8c4a), V(0x8e2e),
};

LKPI_IDRV_MODULE("linux-ne2k-pci", "NE2000 PCI, RTL8029 (Linux 6.12 ne2k-pci)", matches);
