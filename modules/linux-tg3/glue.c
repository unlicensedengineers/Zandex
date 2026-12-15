// SPDX-License-Identifier: GPL-2.0
/* Linux's tg3 (drivers/net/ethernet/broadcom/tg3.c, unchanged): Broadcom's
 * NetXtreme and NetLink gigabit parts (BCM57xx, 5761, 5764, 5784 ...), in
 * many Dell, HP and Lenovo desktops and in Apple's older Macs. Some chips
 * load firmware from /System/Firmware/tigon. phylib (with broadcom.c) is
 * built in for the chips tg3 drives through it. */
#include <lkpi/glue.h>

/* Ethernet controllers of the vendors in tg3's table; its pci_device_id
 * table decides. */
static const IdrvPciMatch matches[] = {
    { 0x14e4, IDRV_PCI_ANY, 0xffff00, 0x020000 },   /* Broadcom */
    { 0x173b, IDRV_PCI_ANY, 0xffff00, 0x020000 },   /* Altima */
    { 0x1148, IDRV_PCI_ANY, 0xffff00, 0x020000 },   /* SysKonnect */
    { 0x106b, IDRV_PCI_ANY, 0xffff00, 0x020000 },   /* Apple */
};

int lkpi_libinit_broadcom(void);   /* broadcom.c's PHY drivers */
LKPI_IDRV_MODULE_INITCALLS("linux-tg3", "Broadcom NetXtreme/NetLink (Linux 6.12 tg3)", matches,
                           lkpi_initcall_subsys, lkpi_libinit_broadcom, lkpi_module_init_fn);
