// SPDX-License-Identifier: GPL-2.0
/* Linux's ixgbe (drivers/net/ethernet/intel/ixgbe, unchanged): Intel's 10G
 * parts, 82598, 82599, X540, X550 and the X552/X553 in Atom C3000 SoCs. Its
 * own table's ids, so the module stays out of machines with only Intel's
 * gigabit NICs. DCB, FCoE, IPsec offload and SR-IOV are left out, as in a
 * kernel built without them. */
#include <lkpi/glue.h>

static const IdrvPciMatch matches[] = {
    { 0x8086, 0x10b6, 0, 0 },
    { 0x8086, 0x10c6, 0, 0 },
    { 0x8086, 0x10c7, 0, 0 },
    { 0x8086, 0x10c8, 0, 0 },
    { 0x8086, 0x10db, 0, 0 },
    { 0x8086, 0x10dd, 0, 0 },
    { 0x8086, 0x10e1, 0, 0 },
    { 0x8086, 0x10ec, 0, 0 },
    { 0x8086, 0x10f1, 0, 0 },
    { 0x8086, 0x10f4, 0, 0 },
    { 0x8086, 0x10f7, 0, 0 },
    { 0x8086, 0x10f8, 0, 0 },
    { 0x8086, 0x10f9, 0, 0 },
    { 0x8086, 0x10fb, 0, 0 },
    { 0x8086, 0x10fc, 0, 0 },
    { 0x8086, 0x1507, 0, 0 },
    { 0x8086, 0x1508, 0, 0 },
    { 0x8086, 0x150b, 0, 0 },
    { 0x8086, 0x1514, 0, 0 },
    { 0x8086, 0x1517, 0, 0 },
    { 0x8086, 0x151c, 0, 0 },
    { 0x8086, 0x1528, 0, 0 },
    { 0x8086, 0x1529, 0, 0 },
    { 0x8086, 0x152a, 0, 0 },
    { 0x8086, 0x154a, 0, 0 },
    { 0x8086, 0x154d, 0, 0 },
    { 0x8086, 0x154f, 0, 0 },
    { 0x8086, 0x1557, 0, 0 },
    { 0x8086, 0x1558, 0, 0 },
    { 0x8086, 0x1560, 0, 0 },
    { 0x8086, 0x1563, 0, 0 },
    { 0x8086, 0x15aa, 0, 0 },
    { 0x8086, 0x15ab, 0, 0 },
    { 0x8086, 0x15ac, 0, 0 },
    { 0x8086, 0x15ad, 0, 0 },
    { 0x8086, 0x15ae, 0, 0 },
    { 0x8086, 0x15b0, 0, 0 },
    { 0x8086, 0x15c2, 0, 0 },
    { 0x8086, 0x15c3, 0, 0 },
    { 0x8086, 0x15c4, 0, 0 },
    { 0x8086, 0x15c6, 0, 0 },
    { 0x8086, 0x15c7, 0, 0 },
    { 0x8086, 0x15c8, 0, 0 },
    { 0x8086, 0x15ce, 0, 0 },
    { 0x8086, 0x15d1, 0, 0 },
    { 0x8086, 0x15e4, 0, 0 },
    { 0x8086, 0x15e5, 0, 0 },
};

LKPI_IDRV_MODULE_INITCALLS("linux-ixgbe", "Intel 10 Gigabit (Linux 6.12 ixgbe)", matches,
                           lkpi_initcall_subsys, lkpi_module_init_fn);
