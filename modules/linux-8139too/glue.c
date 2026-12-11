// SPDX-License-Identifier: GPL-2.0
/* Linux's 8139too (drivers/net/ethernet/realtek/8139too.c, unchanged) as a Zandex module. */
#include <lkpi/glue.h>

/* Its pci_device_id table, for the loader to skip the module when no card is there. */
static const IdrvPciMatch matches[] = {
    { 0x10ec, 0x8139, 0, 0 }, { 0x10ec, 0x8138, 0, 0 }, { 0x1113, 0x1211, 0, 0 }, { 0x1500, 0x1360, 0, 0 },
    { 0x4033, 0x1360, 0, 0 }, { 0x1186, 0x1300, 0, 0 }, { 0x1186, 0x1340, 0, 0 }, { 0x13d1, 0xab06, 0, 0 },
    { 0x1259, 0xa117, 0, 0 }, { 0x1259, 0xa11e, 0, 0 }, { 0x14ea, 0xab06, 0, 0 }, { 0x14ea, 0xab07, 0, 0 },
    { 0x11db, 0x1234, 0, 0 }, { 0x1432, 0x9130, 0, 0 }, { 0x02ac, 0x1012, 0, 0 }, { 0x018a, 0x0106, 0, 0 },
    { 0x126c, 0x1211, 0, 0 }, { 0x1743, 0x8139, 0, 0 }, { 0x021b, 0x8139, 0, 0 }, { 0x16ec, 0xab06, 0, 0 },
};

LKPI_IDRV_MODULE("linux-8139too", "Realtek RTL8139 (Linux 6.12 8139too)", matches);
