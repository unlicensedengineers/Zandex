// SPDX-License-Identifier: GPL-2.0
/* Linux's cdc_ether (drivers/net/usb/cdc_ether.c) on usbnet (usbnet.c), both
 * unchanged, as a Zandex module: USB Ethernet adapters with CDC ECM. */
#include <lkpi/glue.h>

int lkpi_libinit_usbnet(void);
int lkpi_libinit_cdc_ether(void);   /* a LIBRARY file: linux-cdc-ncm uses its helpers */

LKPI_IDRV_USB_MODULE("linux-cdc-ether", "CDC Ethernet (Linux 6.12 cdc_ether, usbnet)",
                     lkpi_libinit_usbnet, lkpi_libinit_cdc_ether);
