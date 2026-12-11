// SPDX-License-Identifier: GPL-2.0
/*
 * The module's net_devices as Linux programs see interfaces: SIOC* ioctls and
 * a small rtnetlink (RTM_GETLINK, RTM_SETLINK, link events), handed to the
 * kernel with IdrvKernelApi::netifRegister. hostapd and wpa_supplicant find
 * wlan0 and bring it up this way.
 */
#include <lkpi/glue.h>

#define LKPI_ENODEV 19
#define LKPI_EOPNOTSUPP 95

struct lkpi_ifreq {
    char name[16];
    union {
        struct { u16 family; u8 data[14]; } addr;
        short flags;
        int ifindex;
        int mtu;
        char newname[16];
    } u;
    u8 pad[8];
};

struct lkpi_nlmsghdr { u32 len; u16 type, flags; u32 seq, pid; };
struct lkpi_ifinfomsg { u8 family, pad; u16 type; int index; u32 flags, change; };
struct lkpi_rtattr { u16 len, type; };

enum {
    RTM_NEWLINK_ = 16, RTM_DELLINK_ = 17, RTM_GETLINK_ = 18, RTM_SETLINK_ = 19,
    IFLA_ADDRESS_ = 1, IFLA_BROADCAST_ = 2, IFLA_IFNAME_ = 3, IFLA_MTU_ = 4,
    IFLA_TXQLEN_ = 13, IFLA_OPERSTATE_ = 16, IFLA_LINKMODE_ = 17,
    NLM_F_MULTI_ = 2, NLM_F_DUMP_ = 0x300, RTNLGRP_LINK_ = 1, NETLINK_ROUTE_ = 0,
};

struct net_device* lkpi_netdev_at(int i);
#define LKPI_NETDEV_SLOTS 8

static unsigned int link_flags(struct net_device* dev) {
    unsigned int f = dev->flags;
    if ((f & IFF_UP) && netif_carrier_ok(dev)) f |= IFF_RUNNING | IFF_LOWER_UP;
    else f &= ~(IFF_RUNNING | IFF_LOWER_UP);
    return f;
}

static struct net_device* by_name(const char* name) {
    for (int i = 0; i < LKPI_NETDEV_SLOTS; ++i) {
        struct net_device* d = lkpi_netdev_at(i);
        if (d && !strncmp(d->name, name, IFNAMSIZ)) return d;
    }
    return NULL;
}

static struct net_device* by_index(int ifindex) {
    for (int i = 0; i < LKPI_NETDEV_SLOTS; ++i) {
        struct net_device* d = lkpi_netdev_at(i);
        if (d && d->ifindex == ifindex) return d;
    }
    return NULL;
}

static void after_change(void) {
    lkpi_jiffies();
    lkpi_rcu_run();
}

static int set_mac(struct net_device* dev, const u8* mac) {
    struct sockaddr sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_family = dev->type;
    memcpy(sa.sa_data, mac, ETH_ALEN);
    if (!dev->netdev_ops || !dev->netdev_ops->ndo_set_mac_address) return -EOPNOTSUPP;
    return dev->netdev_ops->ndo_set_mac_address(dev, &sa);
}

static int netif_ioctl(void* context, unsigned long request, void* arg) {
    (void)context;
    struct lkpi_ifreq* ifr = (struct lkpi_ifreq*)arg;
    lkpi_jiffies();
    if (request == 0x8910) { /* SIOCGIFNAME */
        struct net_device* dev = by_index(ifr->u.ifindex);
        if (!dev) return -LKPI_ENODEV;
        strscpy(ifr->name, dev->name, sizeof(ifr->name));
        return 0;
    }
    struct net_device* dev = by_name(ifr->name);
    if (!dev) return -LKPI_ENODEV;
    int r = 0;
    rtnl_lock();
    switch (request) {
    case 0x8933: ifr->u.ifindex = dev->ifindex; break;   /* SIOCGIFINDEX */
    case 0x8913: ifr->u.flags = (short)link_flags(dev); break;   /* SIOCGIFFLAGS */
    case 0x8914:   /* SIOCSIFFLAGS */
        r = dev_change_flags(dev, (dev->flags & ~0xffffu) | (u16)ifr->u.flags, NULL);
        break;
    case 0x8927:   /* SIOCGIFHWADDR */
        ifr->u.addr.family = dev->type;
        memset(ifr->u.addr.data, 0, sizeof(ifr->u.addr.data));
        memcpy(ifr->u.addr.data, dev->dev_addr, dev->addr_len > 14 ? 14 : dev->addr_len);
        break;
    case 0x8924: r = set_mac(dev, ifr->u.addr.data); break;   /* SIOCSIFHWADDR */
    case 0x8921: ifr->u.mtu = dev->mtu; break;   /* SIOCGIFMTU */
    case 0x8922:   /* SIOCSIFMTU */
        if (ifr->u.mtu < (int)dev->min_mtu || ifr->u.mtu > (int)dev->max_mtu) r = -EINVAL;
        else if (dev->netdev_ops && dev->netdev_ops->ndo_change_mtu) r = dev->netdev_ops->ndo_change_mtu(dev, ifr->u.mtu);
        else dev->mtu = ifr->u.mtu;
        break;
    case 0x8942: ifr->u.ifindex = dev->tx_queue_len; break;   /* SIOCGIFTXQLEN */
    default: r = -EOPNOTSUPP; break;
    }
    rtnl_unlock();
    after_change();
    return r;
}

/* ---- rtnetlink ------------------------------------------------------------------------ */
static void put_attr(u8* buf, u32* off, u16 type, const void* data, u16 len) {
    struct lkpi_rtattr* a = (struct lkpi_rtattr*)(buf + *off);
    a->len = sizeof(*a) + len;
    a->type = type;
    memcpy(a + 1, data, len);
    u32 total = (a->len + 3) & ~3u;
    memset(buf + *off + a->len, 0, total - a->len);
    *off += total;
}

static u32 link_message(u8* buf, struct net_device* dev, u16 type, u16 flags, u32 seq, u32 pid) {
    struct lkpi_nlmsghdr* h = (struct lkpi_nlmsghdr*)buf;
    struct lkpi_ifinfomsg* ifi = (struct lkpi_ifinfomsg*)(h + 1);
    memset(buf, 0, sizeof(*h) + sizeof(*ifi));
    ifi->family = 0;
    ifi->type = dev->type;
    ifi->index = dev->ifindex;
    ifi->flags = link_flags(dev);
    ifi->change = 0xffffffffu;
    u32 off = sizeof(*h) + sizeof(*ifi);
    put_attr(buf, &off, IFLA_IFNAME_, dev->name, strnlen(dev->name, IFNAMSIZ) + 1);
    put_attr(buf, &off, IFLA_ADDRESS_, dev->dev_addr, dev->addr_len);
    put_attr(buf, &off, IFLA_BROADCAST_, dev->broadcast, dev->addr_len);
    u32 mtu = dev->mtu, qlen = dev->tx_queue_len;
    put_attr(buf, &off, IFLA_MTU_, &mtu, 4);
    put_attr(buf, &off, IFLA_TXQLEN_, &qlen, 4);
    u8 oper = (ifi->flags & IFF_RUNNING) ? 6 /* IF_OPER_UP */ : 2 /* IF_OPER_DOWN */;
    u8 mode = 0;
    put_attr(buf, &off, IFLA_OPERSTATE_, &oper, 1);
    put_attr(buf, &off, IFLA_LINKMODE_, &mode, 1);
    h->len = off;
    h->type = type;
    h->flags = flags;
    h->seq = seq;
    h->pid = pid;
    return off;
}

static const struct lkpi_rtattr* find_attr(const struct lkpi_nlmsghdr* h, u16 type) {
    u32 off = sizeof(*h) + sizeof(struct lkpi_ifinfomsg);
    while (off + sizeof(struct lkpi_rtattr) <= h->len) {
        const struct lkpi_rtattr* a = (const struct lkpi_rtattr*)((const u8*)h + off);
        if (a->len < sizeof(*a) || off + a->len > h->len) break;
        if ((a->type & 0x3fff) == type) return a;
        off += (a->len + 3) & ~3u;
    }
    return NULL;
}

static int netif_rtnl(void* context, u32 portid, const void* message, size_t length) {
    (void)context;
    const struct lkpi_nlmsghdr* h = (const struct lkpi_nlmsghdr*)message;
    u8 buf[256];
    lkpi_jiffies();
    if (h->type != RTM_GETLINK_ && h->type != RTM_SETLINK_ && h->type != RTM_NEWLINK_) return -LKPI_EOPNOTSUPP;
    if (h->type == RTM_GETLINK_ && (h->flags & NLM_F_DUMP_) == NLM_F_DUMP_) {
        int sent = 0;
        for (int i = 0; i < LKPI_NETDEV_SLOTS; ++i) {
            struct net_device* d = lkpi_netdev_at(i);
            if (!d) continue;
            u32 n = link_message(buf, d, RTM_NEWLINK_, NLM_F_MULTI_, h->seq, portid);
            lkpi_api->netlinkUnicast(NETLINK_ROUTE_, portid, buf, n);
            sent++;
        }
        return sent ? 0 : -LKPI_ENODEV;
    }
    if (length < sizeof(*h) + sizeof(struct lkpi_ifinfomsg)) return -EINVAL;
    const struct lkpi_ifinfomsg* ifi = (const struct lkpi_ifinfomsg*)(h + 1);
    struct net_device* dev = ifi->index ? by_index(ifi->index) : NULL;
    if (!dev && !ifi->index) {
        const struct lkpi_rtattr* name = find_attr(h, IFLA_IFNAME_);
        if (name) dev = by_name((const char*)(name + 1));
    }
    if (!dev) return -LKPI_ENODEV;
    if (h->type == RTM_GETLINK_) {
        u32 n = link_message(buf, dev, RTM_NEWLINK_, 0, h->seq, portid);
        lkpi_api->netlinkUnicast(NETLINK_ROUTE_, portid, buf, n);
        return 0;
    }
    /* RTM_SETLINK, or RTM_NEWLINK on an interface that exists. */
    int r = 0;
    rtnl_lock();
    if (ifi->change) {
        unsigned int flags = (dev->flags & ~ifi->change) | (ifi->flags & ifi->change);
        r = dev_change_flags(dev, flags, NULL);
    }
    const struct lkpi_rtattr* mac = find_attr(h, IFLA_ADDRESS_);
    if (!r && mac && mac->len >= sizeof(*mac) + ETH_ALEN) r = set_mac(dev, (const u8*)(mac + 1));
    const struct lkpi_rtattr* mtu = find_attr(h, IFLA_MTU_);
    if (!r && mtu && mtu->len >= sizeof(*mtu) + 4) dev->mtu = *(const u32*)(mtu + 1);
    /* IFLA_OPERSTATE and IFLA_LINKMODE (hostapd's "dormant until associated")
     * are taken and ignored: the carrier says it. */
    rtnl_unlock();
    after_change();
    return r;
}

/* Link events for RTNLGRP_LINK, from the netdev notifier chain. */
void lkpi_rtnl_event(unsigned long event, struct net_device* dev) {
    if (!lkpi_api || !IDRV_API_HAS(lkpi_api, netifRegister) || !dev || !dev->ifindex) return;
    u16 type;
    switch (event) {
    case NETDEV_REGISTER: case NETDEV_UP: case NETDEV_DOWN: case NETDEV_CHANGE: type = RTM_NEWLINK_; break;
    case NETDEV_UNREGISTER: type = RTM_DELLINK_; break;
    default: return;
    }
    u8 buf[256];
    u32 n = link_message(buf, dev, type, 0, 0, 0);
    lkpi_api->netlinkMulticast(NETLINK_ROUTE_, RTNLGRP_LINK_, buf, n);
}

static const IdrvNetifOps lkpi_netif_ops = {
    sizeof(IdrvNetifOps), netif_ioctl, netif_rtnl, NULL,
};

void lkpi_netif_register(void) {
    if (IDRV_API_HAS(lkpi_api, netifRegister) && lkpi_api->netifRegister(&lkpi_netif_ops) != IDRV_OK) {
        printk(KERN_WARNING "the kernel has no interface slot left: no ioctls or rtnetlink for this module's devices\n");
    }
}
