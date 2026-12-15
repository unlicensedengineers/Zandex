// SPDX-License-Identifier: GPL-2.0
/* Linux's asix (asix_devices.c, asix_common.c, ax88172a.c) on usbnet and
 * phylink, with the ASIX PHY driver (ax88796b.c), all unchanged: ASIX
 * AX88172/772/178 USB Ethernet. */
#include <lkpi/glue.h>

int lkpi_libinit_usbnet(void);
int lkpi_libinit_ax88796b(void);
int lkpi_libinit_phylink(void);

LKPI_IDRV_USB_MODULE("linux-asix", "ASIX AX88x72/178 USB Ethernet (Linux 6.12 asix, usbnet)", lkpi_initcall_subsys,
                     lkpi_libinit_phylink, lkpi_libinit_usbnet,
                     lkpi_libinit_ax88796b, lkpi_module_init_fn);
