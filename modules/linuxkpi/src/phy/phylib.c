// SPDX-License-Identifier: GPL-2.0
/* What phylib (drivers/net/phy) takes from the rest of Linux's network core,
 * for modules built with PHYLIB. */
#include <lkpi/lkpi.h>
#include <linux/phy.h>
#include <linux/phylib_stubs.h>

/* net/core's pointer to phylib's hardware time stamping and ethtool helpers,
 * which phy_init fills in (phylib_register_stubs). */
const struct phylib_stubs* phylib_stubs;
