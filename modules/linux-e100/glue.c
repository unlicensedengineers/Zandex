// SPDX-License-Identifier: GPL-2.0
/* Linux's e100 (drivers/net/ethernet/intel/e100.c, unchanged): Intel's
 * 8255x PRO/100 family, QEMU's i82557b/i82559er/... (plans/linux-ethernet.md
 * step 1). Its firmware (e100/*.bin) is only for microcode the driver can do
 * without. */
#include <lkpi/glue.h>

/* Any Intel Ethernet controller; the driver's own pci_device_id table decides. */
static const IdrvPciMatch matches[] = {
    { 0x8086, IDRV_PCI_ANY, 0xffff00, 0x020000 },
};

LKPI_IDRV_MODULE("linux-e100", "Intel PRO/100 8255x (Linux 6.12 e100)", matches);
