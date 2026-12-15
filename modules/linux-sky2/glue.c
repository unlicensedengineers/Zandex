// SPDX-License-Identifier: GPL-2.0
/* Linux's sky2 (drivers/net/ethernet/marvell/sky2.c, unchanged): Marvell
 * Yukon-2 gigabit (88E8053 ... 88E8080), in many laptops and boards of the
 * 2006-2012 years. */
#include <lkpi/glue.h>

static const IdrvPciMatch matches[] = {
    { 0x11ab, IDRV_PCI_ANY, 0xffff00, 0x020000 },   /* Marvell */
    { 0x1148, IDRV_PCI_ANY, 0xffff00, 0x020000 },   /* SysKonnect */
    { 0x1186, IDRV_PCI_ANY, 0xffff00, 0x020000 },   /* D-Link */
};

LKPI_IDRV_MODULE("linux-sky2", "Marvell Yukon-2 (Linux 6.12 sky2)", matches);
