// SPDX-License-Identifier: GPL-2.0
/* Linux's e1000 (drivers/net/ethernet/intel/e1000, unchanged): Intel's
 * 8254x PCI/PCI-X gigabit parts, which is what QEMU's e1000 is. The native
 * e1000 module keeps these devices on the system image; this one is a test of
 * the layer (plans/linux-ethernet.md step 1). */
#include <lkpi/glue.h>

/* Any Intel Ethernet controller; the driver's own pci_device_id table decides. */
static const IdrvPciMatch matches[] = {
    { 0x8086, IDRV_PCI_ANY, 0xffff00, 0x020000 },
};

LKPI_IDRV_MODULE("linux-e1000", "Intel PRO/1000 8254x (Linux 6.12 e1000)", matches);
