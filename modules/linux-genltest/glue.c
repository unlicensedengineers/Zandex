// SPDX-License-Identifier: GPL-2.0
/* The generic netlink test family (genltest.c). It has no device: it matches
 * every one (and takes none), only so that the loader loads it. */
#include <lkpi/glue.h>

static const IdrvPciMatch matches[] = {
    { IDRV_PCI_ANY, IDRV_PCI_ANY, 0, 0 },
};

LKPI_IDRV_MODULE("linux-genltest", "Linux generic netlink test family", matches);
