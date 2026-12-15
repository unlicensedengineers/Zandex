// SPDX-License-Identifier: GPL-2.0
/* SIOCETHTOOL's read commands for the kernel (IdrvNetOps.ethtool), answered
 * from a net_device's ethtool_ops as Linux's net/ethtool/ioctl.c does: the
 * command is in buf (its input copied in by the kernel, Linux's uapi layout),
 * the answer goes over it; returns its length or -errno. */
#include <lkpi/lkpi.h>
#include <linux/ethtool.h>
#include <linux/netdevice.h>
#include <lkpi/glue.h>

#define NU32 ((__ETHTOOL_LINK_MODE_MASK_NBITS + 31) / 32)

static int ethtool_drvinfo(struct net_device* dev, const struct ethtool_ops* ops, u8* buf, size_t cap) {
    struct ethtool_drvinfo info;
    if (cap < sizeof(info)) return -EINVAL;
    memset(&info, 0, sizeof(info));
    info.cmd = ETHTOOL_GDRVINFO;
    struct device* parent = dev->dev.parent;
    if (ops && ops->get_drvinfo) {
        ops->get_drvinfo(dev, &info);
    }
    if (!info.driver[0]) strscpy(info.driver, lkpi_module_name, sizeof(info.driver));
    if (!info.bus_info[0] && parent) strscpy(info.bus_info, dev_name(parent), sizeof(info.bus_info));
    if (ops && ops->get_sset_count) {
        int n = ops->get_sset_count(dev, ETH_SS_PRIV_FLAGS);
        if (n >= 0) info.n_priv_flags = n;
        n = ops->get_sset_count(dev, ETH_SS_STATS);
        if (n >= 0) info.n_stats = n;
        n = ops->get_sset_count(dev, ETH_SS_TEST);
        if (n >= 0) info.testinfo_len = n;
    }
    if (ops && ops->get_eeprom_len) info.eedump_len = ops->get_eeprom_len(dev);
    if (ops && ops->get_regs_len) {
        int n = ops->get_regs_len(dev);
        if (n > 0) info.regdump_len = n;
    }
    memcpy(buf, &info, sizeof(info));
    return sizeof(info);
}

static int ethtool_ksettings(struct net_device* dev, const struct ethtool_ops* ops,
                             struct ethtool_link_ksettings* ks) {
    memset(ks, 0, sizeof(*ks));
    if (!ops || !ops->get_link_ksettings) return -EOPNOTSUPP;
    return ops->get_link_ksettings(dev, ks);
}

static int ethtool_glinksettings(struct net_device* dev, const struct ethtool_ops* ops, u8* buf, size_t cap) {
    struct ethtool_link_settings base;
    if (!ops || !ops->get_link_ksettings) return -EOPNOTSUPP;   /* before the handshake, as Linux */
    if (cap < sizeof(base) + 3 * 4 * NU32) return -EINVAL;
    memcpy(&base, buf, sizeof(base));
    if (base.link_mode_masks_nwords != NU32) {
        /* the handshake: tell the caller how many words the masks take */
        memset(&base, 0, sizeof(base));
        base.cmd = ETHTOOL_GLINKSETTINGS;
        base.link_mode_masks_nwords = -(s8)NU32;
        memcpy(buf, &base, sizeof(base));
        return sizeof(base);
    }
    struct ethtool_link_ksettings ks;
    int r = ethtool_ksettings(dev, ops, &ks);
    if (r < 0) return r;
    ks.base.cmd = ETHTOOL_GLINKSETTINGS;
    ks.base.link_mode_masks_nwords = NU32;
    memcpy(buf, &ks.base, sizeof(ks.base));
    /* the bitmaps' bytes are the u32 words, little-endian */
    u8* p = buf + sizeof(ks.base);
    memcpy(p, ks.link_modes.supported, 4 * NU32);
    memcpy(p + 4 * NU32, ks.link_modes.advertising, 4 * NU32);
    memcpy(p + 8 * NU32, ks.link_modes.lp_advertising, 4 * NU32);
    return sizeof(ks.base) + 12 * NU32;
}

static int ethtool_gset(struct net_device* dev, const struct ethtool_ops* ops, u8* buf, size_t cap) {
    struct ethtool_cmd c;
    struct ethtool_link_ksettings ks;
    if (cap < sizeof(c)) return -EINVAL;
    int r = ethtool_ksettings(dev, ops, &ks);
    if (r < 0) return r;
    memset(&c, 0, sizeof(c));
    c.cmd = ETHTOOL_GSET;
    ethtool_convert_link_mode_to_legacy_u32(&c.supported, ks.link_modes.supported);
    ethtool_convert_link_mode_to_legacy_u32(&c.advertising, ks.link_modes.advertising);
    ethtool_convert_link_mode_to_legacy_u32(&c.lp_advertising, ks.link_modes.lp_advertising);
    ethtool_cmd_speed_set(&c, ks.base.speed);
    c.duplex = ks.base.duplex;
    c.port = ks.base.port;
    c.phy_address = ks.base.phy_address;
    c.autoneg = ks.base.autoneg;
    c.mdio_support = ks.base.mdio_support;
    c.eth_tp_mdix = ks.base.eth_tp_mdix;
    c.eth_tp_mdix_ctrl = ks.base.eth_tp_mdix_ctrl;
    memcpy(buf, &c, sizeof(c));
    return sizeof(c);
}

static int ethtool_sset_info(struct net_device* dev, const struct ethtool_ops* ops, u8* buf, size_t cap) {
    struct ethtool_sset_info info;
    memcpy(&info, buf, sizeof(info));
    u64 asked = info.sset_mask, got = 0;
    u32* counts = (u32*)(buf + sizeof(info));
    int n = 0;
    for (int i = 0; i < 64; ++i) {
        if (!(asked & (1ULL << i)) || !ops || !ops->get_sset_count) continue;
        int c = ops->get_sset_count(dev, i);
        if (c < 0) continue;
        if (sizeof(info) + (n + 1) * 4 > cap) return -EINVAL;
        got |= 1ULL << i;
        counts[n++] = c;
    }
    info.cmd = ETHTOOL_GSSET_INFO;
    info.sset_mask = got;
    memcpy(buf, &info, sizeof(info));
    return sizeof(info) + n * 4;
}

static int ethtool_gstrings(struct net_device* dev, const struct ethtool_ops* ops, u8* buf, size_t cap) {
    struct ethtool_gstrings g;
    memcpy(&g, buf, sizeof(g));
    if (!ops || !ops->get_sset_count || !ops->get_strings) return -EOPNOTSUPP;
    int n = ops->get_sset_count(dev, g.string_set);
    if (n < 0) return n;
    if (sizeof(g) + (size_t)n * ETH_GSTRING_LEN > cap) return -ENOMEM;
    g.len = n;
    memset(buf + sizeof(g), 0, (size_t)n * ETH_GSTRING_LEN);
    if (n) ops->get_strings(dev, g.string_set, buf + sizeof(g));
    memcpy(buf, &g, sizeof(g));
    return sizeof(g) + n * ETH_GSTRING_LEN;
}

static int ethtool_gstats(struct net_device* dev, const struct ethtool_ops* ops, u8* buf, size_t cap) {
    struct ethtool_stats st;
    if (!ops || !ops->get_sset_count || !ops->get_ethtool_stats) return -EOPNOTSUPP;
    int n = ops->get_sset_count(dev, ETH_SS_STATS);
    if (n < 0) return n;
    if (sizeof(st) + (size_t)n * 8 > cap) return -ENOMEM;
    st.cmd = ETHTOOL_GSTATS;
    st.n_stats = n;
    memset(buf + sizeof(st), 0, (size_t)n * 8);
    if (n) ops->get_ethtool_stats(dev, &st, (u64*)(buf + sizeof(st)));
    memcpy(buf, &st, sizeof(st));
    return sizeof(st) + n * 8;
}

static int ethtool_geeprom(struct net_device* dev, const struct ethtool_ops* ops, u8* buf, size_t cap) {
    struct ethtool_eeprom e;
    memcpy(&e, buf, sizeof(e));
    if (!ops || !ops->get_eeprom || !ops->get_eeprom_len) return -EOPNOTSUPP;
    int total = ops->get_eeprom_len(dev);
    if (total <= 0) return -EOPNOTSUPP;
    if (e.len == 0 || e.offset >= (u32)total || e.len > (u32)total - e.offset) return -EINVAL;
    if (sizeof(e) + e.len > cap) return -ENOMEM;
    memset(buf + sizeof(e), 0, e.len);
    int r = ops->get_eeprom(dev, &e, buf + sizeof(e));
    if (r < 0) return r;
    memcpy(buf, &e, sizeof(e));
    return sizeof(e) + e.len;
}

static int ethtool_command(struct net_device* dev, u8* buf, size_t cap) {
    const struct ethtool_ops* ops = dev->ethtool_ops;
    u32 cmd;
    memcpy(&cmd, buf, 4);
    switch (cmd) {
    case ETHTOOL_GDRVINFO: return ethtool_drvinfo(dev, ops, buf, cap);
    case ETHTOOL_GLINKSETTINGS: return ethtool_glinksettings(dev, ops, buf, cap);
    case ETHTOOL_GSET: return ethtool_gset(dev, ops, buf, cap);
    case ETHTOOL_GLINK: {
        struct ethtool_value v = { .cmd = ETHTOOL_GLINK };
        v.data = netif_running(dev) && (ops && ops->get_link ? ops->get_link(dev) : netif_carrier_ok(dev));
        memcpy(buf, &v, sizeof(v));
        return sizeof(v);
    }
    case ETHTOOL_GSSET_INFO: return ethtool_sset_info(dev, ops, buf, cap);
    case ETHTOOL_GSTRINGS: return ethtool_gstrings(dev, ops, buf, cap);
    case ETHTOOL_GSTATS: return ethtool_gstats(dev, ops, buf, cap);
    case ETHTOOL_GEEPROM: return ethtool_geeprom(dev, ops, buf, cap);
    case ETHTOOL_GPERMADDR: {
        struct ethtool_perm_addr pa;
        memcpy(&pa, buf, sizeof(pa));
        unsigned int len = dev->addr_len ? dev->addr_len : ETH_ALEN;
        if (pa.size < len) return -E2BIG;
        if (sizeof(pa) + len > cap) return -EINVAL;
        pa.size = len;
        memcpy(buf, &pa, sizeof(pa));
        memcpy(buf + sizeof(pa), dev->perm_addr, len);
        return sizeof(pa) + len;
    }
    case ETHTOOL_GRINGPARAM: {
        struct ethtool_ringparam rp = { .cmd = ETHTOOL_GRINGPARAM };
        struct kernel_ethtool_ringparam krp = { 0 };
        if (!ops || !ops->get_ringparam) return -EOPNOTSUPP;
        ops->get_ringparam(dev, &rp, &krp, NULL);
        memcpy(buf, &rp, sizeof(rp));
        return sizeof(rp);
    }
    case ETHTOOL_GPAUSEPARAM: {
        struct ethtool_pauseparam pp = { .cmd = ETHTOOL_GPAUSEPARAM };
        if (!ops || !ops->get_pauseparam) return -EOPNOTSUPP;
        ops->get_pauseparam(dev, &pp);
        memcpy(buf, &pp, sizeof(pp));
        return sizeof(pp);
    }
    case ETHTOOL_GWOL: {
        struct ethtool_wolinfo w = { .cmd = ETHTOOL_GWOL };
        if (!ops || !ops->get_wol) return -EOPNOTSUPP;
        ops->get_wol(dev, &w);
        memcpy(buf, &w, sizeof(w));
        return sizeof(w);
    }
    case ETHTOOL_GMSGLVL: {
        struct ethtool_value v = { .cmd = ETHTOOL_GMSGLVL };
        if (!ops || !ops->get_msglevel) return -EOPNOTSUPP;
        v.data = ops->get_msglevel(dev);
        memcpy(buf, &v, sizeof(v));
        return sizeof(v);
    }
    case ETHTOOL_GCOALESCE: {
        struct ethtool_coalesce c = { .cmd = ETHTOOL_GCOALESCE };
        struct kernel_ethtool_coalesce kc = { 0 };
        if (!ops || !ops->get_coalesce) return -EOPNOTSUPP;
        int r = ops->get_coalesce(dev, &c, &kc, NULL);
        if (r < 0) return r;
        memcpy(buf, &c, sizeof(c));
        return sizeof(c);
    }
    case ETHTOOL_GCHANNELS: {
        struct ethtool_channels ch = { .cmd = ETHTOOL_GCHANNELS };
        if (!ops || !ops->get_channels) return -EOPNOTSUPP;
        ops->get_channels(dev, &ch);
        memcpy(buf, &ch, sizeof(ch));
        return sizeof(ch);
    }
    default:
        return -EOPNOTSUPP;
    }
}

int lkpi_ethtool(struct net_device* dev, void* buf, size_t cap) {
    if (!dev || cap < 8) return -EINVAL;
    lkpi_jiffies();
    const struct ethtool_ops* ops = dev->ethtool_ops;
    if (ops && ops->begin) {
        int r = ops->begin(dev);
        if (r < 0) return r;
    }
    int r = ethtool_command(dev, (u8*)buf, cap);
    if (ops && ops->complete) ops->complete(dev);
    return r;
}
