// SPDX-License-Identifier: GPL-2.0
/* Linux's r8152 (drivers/net/usb/r8152.c), unchanged, as a Zandex module:
 * Realtek RTL8152/8153/8156 USB Ethernet, the common USB-C dongles. */
#include <lkpi/glue.h>

LKPI_IDRV_USB_MODULE("linux-r8152", "Realtek USB Ethernet (Linux 6.12 r8152)", lkpi_module_init_fn);
