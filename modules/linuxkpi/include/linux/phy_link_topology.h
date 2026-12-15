/* SPDX-License-Identifier: GPL-2.0 */
/* The link topology (the PHYs behind a net_device, for ethtool netlink):
 * not kept, as on a Linux without it. */
#ifndef _LKPI_WRAP_PHY_LINK_TOPOLOGY_H
#define _LKPI_WRAP_PHY_LINK_TOPOLOGY_H
#include <lkpi/lkpi.h>
struct phy_device;
struct sfp_bus;
struct phy_link_topology { u32 next_phy_index; };
static inline int phy_link_topo_add_phy(struct net_device* dev, struct phy_device* phy, int upt, void* upstream) {
    (void)dev; (void)phy; (void)upt; (void)upstream; return 0;
}
static inline void phy_link_topo_del_phy(struct net_device* dev, struct phy_device* phy) { (void)dev; (void)phy; }
static inline struct phy_device* phy_link_topo_get_phy(struct net_device* dev, u32 phyindex) {
    (void)dev; (void)phyindex; return NULL;
}
#endif
