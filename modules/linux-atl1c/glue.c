// SPDX-License-Identifier: GPL-2.0
/* Linux's atl1c (drivers/net/ethernet/atheros/atl1c, unchanged): Atheros
 * AR8131/8132 (L1C/L2C) and AR8151/8152 (L1D, L2C-B), in netbooks and
 * laptops of 2009-2013. */
#include <lkpi/glue.h>

static const IdrvPciMatch matches[] = {
    { 0x1969, 0x1063, 0, 0 },   /* L1C: AR8131 */
    { 0x1969, 0x1062, 0, 0 },   /* L2C: AR8132 */
    { 0x1969, 0x2060, 0, 0 },   /* L2C-B: AR8152 v1.1 */
    { 0x1969, 0x2062, 0, 0 },   /* L2C-B2: AR8152 v2.0 */
    { 0x1969, 0x1073, 0, 0 },   /* L1D: AR8151 v1.0 */
    { 0x1969, 0x1083, 0, 0 },   /* L1D 2.0: AR8151 v2.0 */
};

LKPI_IDRV_MODULE("linux-atl1c", "Atheros AR813x/AR815x (Linux 6.12 atl1c)", matches);
