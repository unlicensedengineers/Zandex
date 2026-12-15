/* SPDX-License-Identifier: GPL-2.0 */
/* UDP tunnel offload (VXLAN, GENEVE ports a NIC parses): no tunnels exist, so
 * a driver's table stays empty. Types after include/net/udp_tunnel.h. */
#ifndef _LKPI_WRAP_NET_UDP_TUNNEL_H
#define _LKPI_WRAP_NET_UDP_TUNNEL_H
#include <lkpi/lkpi.h>
enum udp_parsable_tunnel_type {
    UDP_TUNNEL_TYPE_VXLAN = 1 << 0,
    UDP_TUNNEL_TYPE_GENEVE = 1 << 1,
    UDP_TUNNEL_TYPE_VXLAN_GPE = 1 << 2,
};
struct udp_tunnel_info { unsigned short type; sa_family_t sa_family; __be16 port; u8 hw_priv; };
enum udp_tunnel_nic_info_flags {
    UDP_TUNNEL_NIC_INFO_MAY_SLEEP = 1 << 0,
    UDP_TUNNEL_NIC_INFO_OPEN_ONLY = 1 << 1,
    UDP_TUNNEL_NIC_INFO_IPV4_ONLY = 1 << 2,
    UDP_TUNNEL_NIC_INFO_STATIC_IANA_VXLAN = 1 << 3,
};
#define UDP_TUNNEL_NIC_MAX_TABLES 4
struct udp_tunnel_nic_table_info { unsigned int n_entries; unsigned int tunnel_types; };
struct udp_tunnel_nic_shared;
struct udp_tunnel_nic_info {
    int (*set_port)(struct net_device* dev, unsigned int table, unsigned int entry, struct udp_tunnel_info* ti);
    int (*unset_port)(struct net_device* dev, unsigned int table, unsigned int entry, struct udp_tunnel_info* ti);
    int (*sync_table)(struct net_device* dev, unsigned int table);
    struct udp_tunnel_nic_shared* shared;
    unsigned int flags;
    struct udp_tunnel_nic_table_info tables[UDP_TUNNEL_NIC_MAX_TABLES];
};
static inline void udp_tunnel_nic_get_port(struct net_device* dev, unsigned int table, unsigned int idx,
                                           struct udp_tunnel_info* ti) {
    (void)dev; (void)table; (void)idx;
    memset(ti, 0, sizeof(*ti));
}
#define udp_tunnel_nic_reset_ntf(dev) do { (void)(dev); } while (0)
#define udp_tunnel_nic_set_port_priv(dev, table, idx, priv) do { (void)(dev); } while (0)
#define udp_tunnel_nic_sync_port_tables udp_tunnel_nic_reset_ntf
#endif
