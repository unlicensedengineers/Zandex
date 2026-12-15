// SPDX-License-Identifier: GPL-2.0
/* Linux's cdc_ncm on usbnet, both unchanged: USB Ethernet adapters and
 * phones with CDC NCM. cdc_ether.c is there for usbnet_cdc_update_filter;
 * its driver is not registered (CDC-ECM stays with the kernel's). */
#include <lkpi/glue.h>

int lkpi_libinit_usbnet(void);

LKPI_IDRV_USB_MODULE("linux-cdc-ncm", "CDC NCM (Linux 6.12 cdc_ncm, usbnet)", lkpi_libinit_usbnet,
                     lkpi_module_init_fn);
