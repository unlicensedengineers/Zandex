// SPDX-License-Identifier: GPL-2.0
/* Linux's alx (drivers/net/ethernet/atheros/alx, unchanged): Qualcomm
 * Atheros AR8161/8162/8171/8172 and the Killer E2200/E2400/E2500, in many
 * laptops and gaming boards. */
#include <lkpi/glue.h>

static const IdrvPciMatch matches[] = {
    { 0x1969, 0x1091, 0, 0 },   /* AR8161 */
    { 0x1969, 0x1090, 0, 0 },   /* AR8162 */
    { 0x1969, 0x10a1, 0, 0 },   /* AR8171 */
    { 0x1969, 0x10a0, 0, 0 },   /* AR8172 */
    { 0x1969, 0xe091, 0, 0 },   /* Killer E2200 */
    { 0x1969, 0xe0a1, 0, 0 },   /* Killer E2400 */
    { 0x1969, 0xe0b1, 0, 0 },   /* Killer E2500 */
};

LKPI_IDRV_MODULE("linux-alx", "Qualcomm Atheros AR816x/AR817x, Killer E2x00 (Linux 6.12 alx)", matches);
