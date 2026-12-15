// SPDX-License-Identifier: GPL-2.0
/* Linux's atlantic (drivers/net/ethernet/aquantia/atlantic, unchanged):
 * Aquantia/Marvell AQtion AQC100-113 5G and 10G NICs, on many gaming boards
 * and in Macs' 10G option. */
#include <lkpi/glue.h>

static const IdrvPciMatch matches[] = {
    { 0x1d6a, IDRV_PCI_ANY, 0, 0 },   /* Aquantia; aq_pci_tbl decides */
};

LKPI_IDRV_MODULE("linux-atlantic", "Aquantia AQtion 5G/10G (Linux 6.12 atlantic)", matches);
