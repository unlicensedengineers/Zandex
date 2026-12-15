// SPDX-License-Identifier: GPL-2.0
/* Linux's ax88179_178a on usbnet, both unchanged: ASIX AX88179/178A gigabit
 * USB Ethernet. */
#include <lkpi/glue.h>

int lkpi_libinit_usbnet(void);

LKPI_IDRV_USB_MODULE("linux-ax88179", "ASIX AX88179/178A USB Ethernet (Linux 6.12 ax88179_178a, usbnet)",
                     lkpi_libinit_usbnet, lkpi_module_init_fn);
