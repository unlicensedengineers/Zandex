// SPDX-License-Identifier: GPL-2.0
/*
 * Socket buffers, net_device and NAPI, and the glue that makes a registered
 * net_device a Zandex NetDevice (IdrvNetOps): the stack's sends become
 * ndo_start_xmit, and frames the driver passes up wait in the device's queue
 * until the stack's receive takes them.
 */
#include <lkpi/lkpi.h>
#include <lkpi/glue.h>
#include <idrv/idrv.h>

/* ---- sk_buff ----------------------------------------------------------------- */
struct sk_buff* alloc_skb(unsigned int size, gfp_t gfp) {
    struct sk_buff* skb = (struct sk_buff*)kzalloc(sizeof(*skb), gfp);
    if (!skb) return NULL;
    size = SKB_DATA_ALIGN(size);
    u8* data = (u8*)kmalloc(size, gfp);
    if (!data) { kfree(skb); return NULL; }
    skb->head = skb->data = skb->tail = data;
    skb->end = data + size;
    skb->truesize = SKB_TRUESIZE(size);
    skb->mac_header = (u16)~0U;
    skb->network_header = (u16)~0U;
    skb->transport_header = (u16)~0U;
    refcount_set(&skb->users, 1);
    return skb;
}

struct sk_buff* __netdev_alloc_skb(struct net_device* dev, unsigned int length, gfp_t gfp) {
    struct sk_buff* skb = alloc_skb(length + NET_SKB_PAD, gfp);
    if (skb) {
        skb_reserve(skb, NET_SKB_PAD);
        skb->dev = dev;
    }
    return skb;
}

static void skb_free_now(struct sk_buff* skb) {
    if (skb->destructor) skb->destructor(skb);
    if (skb_shinfo(skb)->frag_list) kfree_skb_list(skb_shinfo(skb)->frag_list);
    kfree(skb->head);
    kfree(skb);
}

void kfree_skb(struct sk_buff* skb) {
    if (!skb) return;
    if (!refcount_dec_and_test(&skb->users)) return;
    skb_free_now(skb);
}

void consume_skb(struct sk_buff* skb) { kfree_skb(skb); }

void* netdev_alloc_frag(unsigned int fragsz) { return kmalloc(fragsz, GFP_ATOMIC); }
void skb_free_frag(void* data) { kfree(data); }

/* An skb on a buffer the driver allocated (a fragment): it owns the buffer
 * from now on and frees it with kfree, as it would its own head. */
struct sk_buff* build_skb(void* data, unsigned int frag_size) {
    struct sk_buff* skb = (struct sk_buff*)kzalloc(sizeof(*skb), GFP_ATOMIC);
    if (!skb) return NULL;
    skb->head = skb->data = skb->tail = (u8*)data;
    skb->end = (u8*)data + frag_size;
    skb->truesize = SKB_TRUESIZE(frag_size);
    skb->head_frag = 1;
    skb->mac_header = (u16)~0U;
    skb->network_header = (u16)~0U;
    skb->transport_header = (u16)~0U;
    refcount_set(&skb->users, 1);
    return skb;
}

struct sk_buff* skb_get(struct sk_buff* skb) { refcount_inc(&skb->users); return skb; }

void* skb_put(struct sk_buff* skb, unsigned int len) {
    u8* tmp = skb->tail;
    skb->tail += len;
    skb->len += len;
    if (unlikely(skb->tail > skb->end)) {
        printk(KERN_EMERG "skb_put: over by %ld bytes\n", (long)(skb->tail - skb->end));
        BUG();
    }
    return tmp;
}

void* skb_push(struct sk_buff* skb, unsigned int len) {
    skb->data -= len;
    skb->len += len;
    if (unlikely(skb->data < skb->head)) {
        printk(KERN_EMERG "skb_push: under by %ld bytes\n", (long)(skb->head - skb->data));
        BUG();
    }
    return skb->data;
}

void* skb_pull(struct sk_buff* skb, unsigned int len) {
    if (len > skb->len) return NULL;
    skb->len -= len;
    skb->data += len;
    return skb->data;
}

void skb_trim(struct sk_buff* skb, unsigned int len) {
    if (skb->len > len) {
        skb->len = len;
        skb->tail = skb->data + len;
    }
}

int pskb_expand_head(struct sk_buff* skb, int nhead, int ntail, gfp_t gfp) {
    unsigned int size = SKB_DATA_ALIGN((skb->end - skb->head) + nhead + ntail);
    u8* data = (u8*)kmalloc(size, gfp);
    if (!data) return -ENOMEM;
    long off = (skb->data - skb->head) + nhead;
    memcpy(data + nhead, skb->head, skb->tail - skb->head);
    long data_off = skb->data - skb->head;
    long tail_off = skb->tail - skb->head;
    kfree(skb->head);
    skb->head = data;
    skb->data = data + data_off + nhead;
    skb->tail = data + tail_off + nhead;
    skb->end = data + size;
    if (skb->mac_header != (u16)~0U) skb->mac_header += nhead;
    if (skb->network_header != (u16)~0U) skb->network_header += nhead;
    if (skb->transport_header != (u16)~0U) skb->transport_header += nhead;
    (void)off;
    return 0;
}

int skb_pad(struct sk_buff* skb, int pad) {
    if (skb_tailroom(skb) < pad && pskb_expand_head(skb, 0, pad - skb_tailroom(skb), GFP_ATOMIC)) {
        kfree_skb(skb);
        return -ENOMEM;
    }
    memset(skb->tail, 0, pad);
    return 0;
}

static struct sk_buff* skb_copy_with(const struct sk_buff* skb, int headroom, int tailroom, gfp_t gfp) {
    struct sk_buff* n = alloc_skb(headroom + skb->len + tailroom, gfp);
    if (!n) return NULL;
    skb_reserve(n, headroom);
    skb_put_data(n, skb->data, skb->len);
    memcpy(n->cb, skb->cb, sizeof(n->cb));
    n->dev = skb->dev;
    n->protocol = skb->protocol;
    n->priority = skb->priority;
    n->ip_summed = skb->ip_summed;
    n->queue_mapping = skb->queue_mapping;
    n->pkt_type = skb->pkt_type;
    n->vlan_all = skb->vlan_all;
    n->mark = skb->mark;
    n->tstamp = skb->tstamp;
    n->sk = skb->sk;
    long delta = n->data - skb->data;
    if (skb->mac_header != (u16)~0U) n->mac_header = (u16)((skb->head + skb->mac_header + delta) - n->head);
    if (skb->network_header != (u16)~0U) n->network_header = (u16)((skb->head + skb->network_header + delta) - n->head);
    if (skb->transport_header != (u16)~0U) n->transport_header = (u16)((skb->head + skb->transport_header + delta) - n->head);
    return n;
}

struct sk_buff* skb_copy(const struct sk_buff* skb, gfp_t gfp) { return skb_copy_with(skb, skb_headroom(skb), skb_tailroom(skb), gfp); }
struct sk_buff* skb_clone(struct sk_buff* skb, gfp_t gfp) { return skb_copy(skb, gfp); }
struct sk_buff* skb_copy_expand(const struct sk_buff* skb, int newheadroom, int newtailroom, gfp_t gfp) {
    return skb_copy_with(skb, newheadroom, newtailroom, gfp);
}
struct sk_buff* skb_realloc_headroom(struct sk_buff* skb, unsigned int headroom) {
    return skb_copy_with(skb, max_t(int, headroom, skb_headroom(skb)), skb_tailroom(skb), GFP_ATOMIC);
}

int skb_copy_bits(const struct sk_buff* skb, int offset, void* to, int len) {
    if (offset < 0 || offset + len > (int)skb->len) return -EFAULT;
    memcpy(to, skb->data + offset, len);
    return 0;
}

int skb_store_bits(struct sk_buff* skb, int offset, const void* from, int len) {
    if (offset < 0 || offset + len > (int)skb->len) return -EFAULT;
    memcpy(skb->data + offset, from, len);
    return 0;
}

void skb_copy_and_csum_dev(const struct sk_buff* skb, u8* to) {
    /* the stack never hands over CHECKSUM_PARTIAL frames */
    memcpy(to, skb->data, skb->len);
}

/* ---- net_device ------------------------------------------------------------------ */
static int lkpi_netdev_count;

struct net_device* alloc_netdev_mqs(int sizeof_priv, const char* name, unsigned char name_assign_type,
                                    void (*setup)(struct net_device*), unsigned int txqs, unsigned int rxqs) {
    struct net_device* dev = (struct net_device*)kzalloc(sizeof(*dev) + sizeof_priv, GFP_KERNEL);
    if (!dev) return NULL;
    if (txqs == 0) txqs = 1;
    dev->_tx = (struct netdev_queue*)kcalloc(txqs, sizeof(struct netdev_queue), GFP_KERNEL);
    if (!dev->_tx) { kfree(dev); return NULL; }
    for (unsigned int i = 0; i < txqs; ++i) dev->_tx[i].dev = dev;
    dev->num_tx_queues = dev->real_num_tx_queues = txqs;
    dev->num_rx_queues = dev->real_num_rx_queues = rxqs ? rxqs : 1;
    dev->lkpi_priv_size = sizeof_priv;
    dev->dev_addr = dev->lkpi_dev_addr;
    dev->name_assign_type = name_assign_type;
    strscpy(dev->name, name ? name : "eth%d", sizeof(dev->name));
    INIT_LIST_HEAD(&dev->uc.list);
    INIT_LIST_HEAD(&dev->mc.list);
    INIT_LIST_HEAD(&dev->dev_addrs.list);
    INIT_LIST_HEAD(&dev->napi_list);
    INIT_LIST_HEAD(&dev->dev_list);
    skb_queue_head_init(&dev->lkpi_rxq);
    skb_queue_head_init(&dev->lkpi_txq);
    dev->ethtool = (struct ethtool_netdev_state*)kzalloc(sizeof(*dev->ethtool), GFP_KERNEL);
    dev->gso_max_size = GSO_MAX_SIZE;
    dev->gso_max_segs = 65535;
    dev->tx_queue_len = 1000;
    dev->mtu = ETH_DATA_LEN;
    dev->min_mtu = ETH_MIN_MTU;
    dev->max_mtu = ETH_DATA_LEN;
    if (setup) setup(dev);
    return dev;
}

void ether_setup(struct net_device* dev) {
    dev->header_ops = &eth_header_ops;
    dev->type = 1;   /* ARPHRD_ETHER */
    dev->hard_header_len = ETH_HLEN;
    dev->min_header_len = ETH_HLEN;
    dev->mtu = ETH_DATA_LEN;
    dev->min_mtu = ETH_MIN_MTU;
    dev->max_mtu = ETH_DATA_LEN;
    dev->addr_len = ETH_ALEN;
    dev->tx_queue_len = 1000;
    dev->flags = IFF_BROADCAST | IFF_MULTICAST;
    dev->priv_flags |= IFF_TX_SKB_SHARING;
    eth_broadcast_addr(dev->broadcast);
}

struct net_device* alloc_etherdev_mqs(int sizeof_priv, unsigned int txqs, unsigned int rxqs) {
    return alloc_netdev_mqs(sizeof_priv, "eth%d", NET_NAME_ENUM, ether_setup, txqs, rxqs);
}

void free_netdev(struct net_device* dev) {
    if (!dev) return;
    if (dev->lkpi_registered) {
        /* the kernel keeps registered devices for good: never free one */
        return;
    }
    kfree(dev->_tx);
    kfree(dev);
}

/* "wlan%d": the lowest number no registered device of that pattern has. */
int dev_alloc_name(struct net_device* dev, const char* name) {
    char fmt[IFNAMSIZ], probe[IFNAMSIZ];
    strscpy(fmt, name, sizeof(fmt));
    if (!strchr(fmt, '%')) {
        strscpy(dev->name, fmt, sizeof(dev->name));
        return 0;
    }
    for (int n = 0; n < 1000; ++n) {
        snprintf(probe, sizeof(probe), fmt, n);
        if (!__dev_get_by_name(NULL, probe)) {
            strscpy(dev->name, probe, sizeof(dev->name));
            return n;
        }
    }
    return -ENFILE;
}

void netif_carrier_on(struct net_device* dev) {
    if (test_and_clear_bit(__LINK_STATE_NOCARRIER, &dev->state) && dev->lkpi_registered) {
        printk(KERN_INFO "%s: link up\n", dev->name);
        lkpi_rtnl_event(NETDEV_CHANGE, dev);
    }
}

void netif_carrier_off(struct net_device* dev) {
    if (!test_and_set_bit(__LINK_STATE_NOCARRIER, &dev->state) && dev->lkpi_registered) {
        printk(KERN_INFO "%s: link down\n", dev->name);
        lkpi_rtnl_event(NETDEV_CHANGE, dev);
    }
}

void netif_wake_queue(struct net_device* dev) {
    dev->lkpi_tx_stopped = 0;
    for (unsigned int i = 0; i < dev->num_tx_queues; ++i) clear_bit(__QUEUE_STATE_DRV_XOFF, &dev->_tx[i].state);
}

/* ---- netdevice notifiers ----------------------------------------------------------- */
static struct notifier_block* lkpi_netdev_chain;
static struct net_device* lkpi_netdevs_all(int i);

int call_netdevice_notifiers(unsigned long val, struct net_device* dev) {
    struct netdev_notifier_info info = { .dev = dev };
    for (struct notifier_block* nb = lkpi_netdev_chain; nb; nb = nb->next) {
        int r = nb->notifier_call(nb, val, &info);
        if (r & NOTIFY_STOP_MASK) return r;
    }
    lkpi_rtnl_event(val, dev);
    return NOTIFY_DONE;
}

int register_netdevice_notifier(struct notifier_block* nb) {
    struct notifier_block** p = &lkpi_netdev_chain;
    while (*p && (*p)->priority >= nb->priority) p = &(*p)->next;
    nb->next = *p;
    *p = nb;
    /* As Linux does: the new listener hears of every device there already is. */
    for (int i = 0; i < 64; ++i) {
        struct net_device* dev = lkpi_netdevs_all(i);
        if (!dev) continue;
        struct netdev_notifier_info info = { .dev = dev };
        nb->notifier_call(nb, NETDEV_REGISTER, &info);
        if (dev->flags & IFF_UP) nb->notifier_call(nb, NETDEV_UP, &info);
    }
    return 0;
}

int unregister_netdevice_notifier(struct notifier_block* nb) {
    for (struct notifier_block** p = &lkpi_netdev_chain; *p; p = &(*p)->next) {
        if (*p == nb) { *p = nb->next; return 0; }
    }
    return -ENOENT;
}

int dev_open(struct net_device* dev, struct netlink_ext_ack* extack) {
    (void)extack;
    if (netif_running(dev)) return 0;
    int veto = notifier_to_errno(call_netdevice_notifiers(NETDEV_PRE_UP, dev));
    if (veto) return veto;
    if (dev->netdev_ops && dev->netdev_ops->ndo_validate_addr) {
        int r = dev->netdev_ops->ndo_validate_addr(dev);
        if (r) return r;
    }
    set_bit(__LINK_STATE_START, &dev->state);
    if (dev->netdev_ops && dev->netdev_ops->ndo_open) {
        int r = dev->netdev_ops->ndo_open(dev);
        if (r) {
            clear_bit(__LINK_STATE_START, &dev->state);
            printk(KERN_ERR "%s: open failed (%d)\n", dev->name, r);
            return r;
        }
    }
    dev->flags |= IFF_UP;
    if (dev->netdev_ops && dev->netdev_ops->ndo_set_rx_mode) dev->netdev_ops->ndo_set_rx_mode(dev);
    call_netdevice_notifiers(NETDEV_UP, dev);
    if (dev->ieee80211_ptr && dev->lkpi_glue) lkpi_kernel_register(dev);
    return 0;
}

void dev_close(struct net_device* dev) {
    if (!netif_running(dev)) return;
    call_netdevice_notifiers(NETDEV_GOING_DOWN, dev);
    clear_bit(__LINK_STATE_START, &dev->state);
    if (dev->netdev_ops && dev->netdev_ops->ndo_stop) dev->netdev_ops->ndo_stop(dev);
    dev->flags &= ~IFF_UP;
    skb_queue_purge(&dev->lkpi_txq);
    call_netdevice_notifiers(NETDEV_DOWN, dev);
}

int dev_change_flags(struct net_device* dev, unsigned int flags, struct netlink_ext_ack* extack) {
    unsigned int old = dev->flags;
    int r = 0;
    if ((flags ^ old) & IFF_UP) {
        if (flags & IFF_UP) r = dev_open(dev, extack);
        else dev_close(dev);
    }
    const unsigned int keep = IFF_UP | IFF_RUNNING | IFF_LOWER_UP;
    dev->flags = (dev->flags & keep) | (flags & ~keep);
    if (((old ^ dev->flags) & (IFF_PROMISC | IFF_ALLMULTI)) && dev->netdev_ops && dev->netdev_ops->ndo_set_rx_mode)
        dev->netdev_ops->ndo_set_rx_mode(dev);
    if (old != dev->flags) call_netdevice_notifiers(NETDEV_CHANGE, dev);
    return r;
}

/* ---- the NetDevice glue -------------------------------------------------------------- */
struct lkpi_netglue {
    IdrvNetOps ops;
    struct net_device* dev;
    char name[40];
    u64 tx_frames, rx_frames, tx_busy;
    bool kernel_registered;
};
#define LKPI_MAX_NETDEVS 8
static struct net_device* lkpi_netdevs[LKPI_MAX_NETDEVS];

static void glue_mac(void* context, uint8_t mac[6]) {
    struct lkpi_netglue* g = (struct lkpi_netglue*)context;
    memcpy(mac, g->dev->dev_addr, 6);
}

void lkpi_poll_irqs(void);   /* pci.c */

/* Hands a frame to the driver: false (the frame kept) when it is busy. */
static bool xmit_one(struct net_device* dev, struct sk_buff* skb) {
    if (dev->netdev_ops->ndo_select_queue) {
        u16 q = dev->netdev_ops->ndo_select_queue(dev, skb, NULL);
        skb_set_queue_mapping(skb, q < dev->real_num_tx_queues ? q : 0);
    }
    return dev->netdev_ops->ndo_start_xmit(skb, dev) != NETDEV_TX_BUSY;
}

/* Frames that waited for a stopped queue go once the driver wakes it, from
 * the pump (Linux's net_tx_action), never from inside the driver's wake. */
bool lkpi_run_tx_backlog(void) {
    bool ran = false;
    for (int i = 0; i < LKPI_MAX_NETDEVS; ++i) {
        struct net_device* dev = lkpi_netdevs[i];
        if (!dev) continue;
        while (!skb_queue_empty(&dev->lkpi_txq) && !netif_queue_stopped(dev)) {
            struct sk_buff* skb = skb_dequeue(&dev->lkpi_txq);
            if (!netif_running(dev)) {
                kfree_skb(skb);
                continue;
            }
            if (!xmit_one(dev, skb)) {
                skb_queue_head(&dev->lkpi_txq, skb);
                break;
            }
            ran = true;
        }
    }
    return ran;
}

static int glue_send(void* context, const void* frame, size_t length) {
    lkpi_jiffies();
    struct lkpi_netglue* g = (struct lkpi_netglue*)context;
    struct net_device* dev = g->dev;
    if (!netif_running(dev) || length < ETH_HLEN) return 0;
    /* A full ring (tulip's 16 descriptors, ne2k's one or two buffers) frees
     * up from the completion interrupt, which cannot come while the kernel
     * sends: reap completions here (and run the pump: usbnet's queue wakes
     * from its work), for up to 2 ms. A frame that still finds the queue
     * stopped waits in the backlog (a 64 KiB UDP datagram is 45 back-to-back
     * fragments; a full-speed USB adapter sends one a millisecond). */
    for (int tries = 0; netif_queue_stopped(dev) && tries < 200; tries++) {
        lkpi_poll_irqs();
        if (!lkpi_in_irq) lkpi_pump();
        if (netif_queue_stopped(dev)) udelay(10);
    }
    if (!netif_queue_stopped(dev)) lkpi_run_tx_backlog();
    if ((netif_queue_stopped(dev) || !skb_queue_empty(&dev->lkpi_txq)) &&
        skb_queue_len(&dev->lkpi_txq) >= (dev->tx_queue_len ? dev->tx_queue_len : 1000)) {
        g->tx_busy++;
        return 0;
    }
    struct sk_buff* skb = __netdev_alloc_skb(dev, (unsigned int)length + dev->needed_tailroom + dev->needed_headroom +
                                                       32, GFP_ATOMIC);
    if (!skb) return 0;
    skb_reserve(skb, dev->needed_headroom);
    skb_put_data(skb, frame, (unsigned int)length);
    skb_reset_mac_header(skb);
    skb_set_network_header(skb, ETH_HLEN);
    skb->protocol = ((const struct ethhdr*)frame)->h_proto;
    skb->dev = dev;
    skb->ip_summed = CHECKSUM_NONE;
    g->tx_frames++;
    if (netif_queue_stopped(dev) || !skb_queue_empty(&dev->lkpi_txq) || !xmit_one(dev, skb))
        skb_queue_tail(&dev->lkpi_txq, skb);
    return 1;
}

bool lkpi_run_napi(void);

void dev_get_tstats64(struct net_device* dev, struct rtnl_link_stats64* s) {
    netdev_stats_to_stats64(s, &dev->stats);
}

int dev_set_mac_address(struct net_device* dev, struct sockaddr* sa, struct netlink_ext_ack* extack) {
    (void)extack;
    if (!dev->netdev_ops->ndo_set_mac_address) return -EOPNOTSUPP;
    if (sa->sa_family != dev->type) return -EINVAL;
    return dev->netdev_ops->ndo_set_mac_address(dev, sa);
}

static int glue_receive(void* context, void* buffer, size_t maxLength) {
    lkpi_jiffies();
    struct lkpi_netglue* g = (struct lkpi_netglue*)context;
    struct net_device* dev = g->dev;
    if (skb_queue_empty(&dev->lkpi_rxq) && !lkpi_in_irq) lkpi_run_napi();
    struct sk_buff* skb = skb_dequeue(&dev->lkpi_rxq);
    if (!skb) return -1;
    /* The head, then any page fragments (a driver that builds frames from
     * pages); the stack gets one linear frame. */
    size_t len = min_t(size_t, skb_headlen(skb), maxLength);
    memcpy(buffer, skb->data, len);
    for (int i = 0; i < skb_shinfo(skb)->nr_frags && len < maxLength; i++) {
        const skb_frag_t* f = &skb_shinfo(skb)->frags[i];
        size_t n = min_t(size_t, skb_frag_size(f), maxLength - len);
        memcpy((u8*)buffer + len, skb_frag_address(f), n);
        len += n;
    }
    kfree_skb(skb);
    g->rx_frames++;
    return len;
}

static int glue_link_up(void* context) {
    struct lkpi_netglue* g = (struct lkpi_netglue*)context;
    return netif_running(g->dev) && netif_carrier_ok(g->dev);
}

int lkpi_ethtool(struct net_device* dev, void* buf, size_t cap);   /* ethtool.c */
static int glue_ethtool(void* context, void* buffer, size_t capacity) {
    struct lkpi_netglue* g = (struct lkpi_netglue*)context;
    return lkpi_ethtool(g->dev, buffer, capacity);
}

static int glue_interrupt_driven(void* context) {
    (void)context;
    /* Polled by the stack every tick: NAPI runs from receive too, so a lost or
     * missing interrupt never strands frames. */
    return 0;
}

bool (*lkpi_kernel_stack_filter)(struct net_device* dev);

/* Gives the device to the kernel's IPv4 stack, once. */
int lkpi_kernel_register(struct net_device* dev) {
    struct lkpi_netglue* g = (struct lkpi_netglue*)dev->lkpi_glue;
    if (!g || g->kernel_registered) return 0;
    if (dev->type != 1 /* ARPHRD_ETHER */) return 0;   /* monitor and radiotap devices carry no IPv4 */
    if (lkpi_kernel_stack_filter && !lkpi_kernel_stack_filter(dev)) return 0;
    /* Wi-Fi interfaces keep their Linux names in the stack (wlan0); Ethernet
     * ones are named by the stack (eth0 ...), as its own NICs are. */
    const bool named = dev->ieee80211_ptr && IDRV_API_HAS(lkpi_api, netRegisterInterface);
    if ((named ? lkpi_api->netRegisterInterface(&g->ops, g, dev->name) : lkpi_api->netRegister(&g->ops, g)) != IDRV_OK) {
        printk(KERN_ERR "%s: the kernel has no network device slot left\n", dev->name);
        return -ENOSPC;
    }
    g->kernel_registered = true;
    printk(KERN_INFO "%s: given to the kernel's network stack\n", dev->name);
    return 0;
}

struct net_device* lkpi_netdev_at(int i) { return i >= 0 && i < LKPI_MAX_NETDEVS ? lkpi_netdevs[i] : NULL; }

static struct net_device* lkpi_netdevs_all(int i) { return i >= 0 && i < LKPI_MAX_NETDEVS ? lkpi_netdevs[i] : NULL; }

bool lkpi_any_rx_pending(void) {
    for (int i = 0; i < LKPI_MAX_NETDEVS; ++i) {
        if (lkpi_netdevs[i] && !skb_queue_empty(&lkpi_netdevs[i]->lkpi_rxq)) return true;
    }
    return false;
}

int register_netdevice(struct net_device* dev) {
    int slot = -1;
    for (int i = 0; i < LKPI_MAX_NETDEVS; ++i) {
        if (!lkpi_netdevs[i]) { slot = i; break; }
    }
    if (slot < 0) return -ENOSPC;
    if (strchr(dev->name, '%')) dev_alloc_name(dev, dev->name);
    dev->ifindex = 100 + lkpi_netdev_count++;
    if (dev->netdev_ops && dev->netdev_ops->ndo_init) {
        int r = dev->netdev_ops->ndo_init(dev);
        if (r) return r;
    }
    call_netdevice_notifiers(NETDEV_POST_INIT, dev);
    if (!dev->wanted_features) dev->wanted_features = dev->features;
    memcpy(dev->perm_addr, dev->dev_addr, dev->addr_len ? dev->addr_len : ETH_ALEN);
    dev->reg_state = NETREG_REGISTERED;
    dev->lkpi_registered = true;
    lkpi_netdevs[slot] = dev;

    struct lkpi_netglue* g = (struct lkpi_netglue*)kzalloc(sizeof(*g), GFP_KERNEL);
    if (!g) return -ENOMEM;
    g->dev = dev;
    dev->lkpi_glue = g;
    snprintf(g->name, sizeof(g->name), "%s", lkpi_module_name);
    g->ops.name = g->name;
    g->ops.probePriority = 50;
    g->ops.macAddress = glue_mac;
    g->ops.send = glue_send;
    g->ops.receive = glue_receive;
    g->ops.linkUp = glue_link_up;
    g->ops.interruptDriven = glue_interrupt_driven;
    g->ops.ethtool = glue_ethtool;
    g->ops.size = sizeof(g->ops);

    printk(KERN_INFO "%s: registered, MAC %pM\n", dev->name, dev->dev_addr);
    call_netdevice_notifiers(NETDEV_REGISTER, dev);
    /* A Wi-Fi interface waits for user space (hostapd, wpa_supplicant) to set
     * its type and bring it up; dev_open hands it to the kernel's stack then. */
    if (dev->ieee80211_ptr) return 0;
    /* Zandex has no "ip link set up": an Ethernet device is opened at once,
     * or when the probe that registers it has returned. */
    if (lkpi_probe_depth > 0) { dev->lkpi_open_deferred = true; return 0; }
    int r = dev_open(dev, NULL);
    if (r) return r;
    return lkpi_kernel_register(dev);
}

int lkpi_probe_depth;

void lkpi_open_deferred_netdevs(void) {
    for (int i = 0; i < LKPI_MAX_NETDEVS; ++i) {
        struct net_device* dev = lkpi_netdevs[i];
        if (!dev || !dev->lkpi_open_deferred) continue;
        dev->lkpi_open_deferred = false;
        if (dev->reg_state != NETREG_REGISTERED) continue;
        if (dev_open(dev, NULL) == 0) lkpi_kernel_register(dev);
    }
}

struct net_device* __dev_get_by_index(struct net* net, int ifindex) {
    (void)net;
    for (int i = 0; i < LKPI_MAX_NETDEVS; ++i) {
        if (lkpi_netdevs[i] && lkpi_netdevs[i]->ifindex == ifindex) return lkpi_netdevs[i];
    }
    return NULL;
}

struct net_device* __dev_get_by_name(struct net* net, const char* name) {
    (void)net;
    for (int i = 0; i < LKPI_MAX_NETDEVS; ++i) {
        if (lkpi_netdevs[i] && !strcmp(lkpi_netdevs[i]->name, name)) return lkpi_netdevs[i];
    }
    return NULL;
}

int register_netdev(struct net_device* dev) {
    rtnl_lock();
    int r = register_netdevice(dev);
    rtnl_unlock();
    return r;
}

void unregister_netdevice_queue(struct net_device* dev, struct list_head* head) {
    (void)head;
    /* The kernel cannot drop a NetDevice yet: close it, so it stops moving
     * frames, and leave it registered (its link reads down). */
    dev_close(dev);
    netif_carrier_off(dev);
    call_netdevice_notifiers(NETDEV_UNREGISTER, dev);
    dev->reg_state = NETREG_UNREGISTERED;
}

void unregister_netdev(struct net_device* dev) { unregister_netdevice_queue(dev, NULL); }

static void deliver(struct sk_buff* skb) {
    struct net_device* dev = skb->dev;
    if (!dev || !dev->lkpi_registered || !netif_running(dev)) { kfree_skb(skb); return; }
    /* eth_type_trans pulled the Ethernet header: the stack wants the frame */
    if (skb->mac_header != (u16)~0U) {
        u8* mac = skb_mac_header(skb);
        if (mac < skb->data && mac >= skb->head) skb_push(skb, (unsigned int)(skb->data - mac));
    }
    if (skb_queue_len(&dev->lkpi_rxq) >= 512) {
        dev->stats.rx_dropped++;
        kfree_skb(skb);
        return;
    }
    /* Page fragments are the driver's receive buffers (r8152's aggregation
     * pages), which it reuses as soon as it thinks no skb holds them: copy
     * the frame out now rather than when the stack reads it. */
    if (skb_shinfo(skb)->nr_frags) {
        struct sk_buff* flat = __netdev_alloc_skb(dev, skb->len, GFP_ATOMIC);
        if (!flat) {
            dev->stats.rx_dropped++;
            kfree_skb(skb);
            return;
        }
        u8* to = skb_put(flat, skb->len);
        unsigned int at = skb_headlen(skb);
        memcpy(to, skb->data, at);
        for (int i = 0; i < skb_shinfo(skb)->nr_frags; i++) {
            const skb_frag_t* f = &skb_shinfo(skb)->frags[i];
            memcpy(to + at, skb_frag_address(f), skb_frag_size(f));
            at += skb_frag_size(f);
        }
        flat->dev = dev;
        flat->protocol = skb->protocol;
        kfree_skb(skb);
        skb = flat;
    }
    skb_queue_tail(&dev->lkpi_rxq, skb);
}

int netif_rx(struct sk_buff* skb) { deliver(skb); return 0; }
int netif_receive_skb(struct sk_buff* skb) { deliver(skb); return 0; }
gro_result_t napi_gro_receive(struct napi_struct* napi, struct sk_buff* skb) { (void)napi; deliver(skb); return GRO_NORMAL; }

const struct ethtool_phy_ops* lkpi_ethtool_phy_ops;
/* netlink's extack tracepoint (NL_SET_ERR_MSG): no tracing */
void do_trace_netlink_extack(const char* msg) { (void)msg; }

void lkpi_netdev_stats_to_stats64(struct rtnl_link_stats64* s64, const struct net_device_stats* s) {
    const unsigned long* src = (const unsigned long*)s;
    u64* dst = (u64*)s64;
    size_t n = sizeof(*s) / sizeof(unsigned long);
    memset(s64, 0, sizeof(*s64));
    for (size_t i = 0; i < n && i < sizeof(*s64) / sizeof(u64); ++i) dst[i] = src[i];
}

/* ---- NAPI ---------------------------------------------------------------------------- */
static LIST_HEAD(lkpi_napi_all);

void netif_napi_add_weight(struct net_device* dev, struct napi_struct* napi, int (*poll)(struct napi_struct*, int),
                           int weight) {
    memset(napi, 0, sizeof(*napi));
    napi->dev = dev;
    napi->poll = poll;
    napi->weight = weight;
    INIT_LIST_HEAD(&napi->poll_list);
    list_add_tail(&napi->dev_list, &lkpi_napi_all);
    set_bit(NAPI_STATE_SCHED, &napi->state);   /* disabled until napi_enable, as Linux */
}

void netif_napi_del(struct napi_struct* napi) {
    if (napi->dev_list.next) list_del(&napi->dev_list);
    napi->dev_list.next = NULL;
}

void napi_enable(struct napi_struct* n) {
    n->enabled = true;
    n->scheduled = false;
    clear_bit(NAPI_STATE_SCHED, &n->state);
}

void napi_disable(struct napi_struct* n) {
    n->enabled = false;
    n->scheduled = false;
    set_bit(NAPI_STATE_SCHED, &n->state);
}

bool napi_schedule_prep(struct napi_struct* n) {
    if (!n->enabled) return false;
    return !test_and_set_bit(NAPI_STATE_SCHED, &n->state);
}

void __napi_schedule(struct napi_struct* n) { n->scheduled = true; }

bool napi_complete_done(struct napi_struct* n, int work_done) {
    (void)work_done;
    n->scheduled = false;
    clear_bit(NAPI_STATE_SCHED, &n->state);
    return true;
}

bool lkpi_run_napi(void) {
    static int depth;
    if (depth) return false;
    depth++;
    bool ran = false;
    struct napi_struct* n;
    list_for_each_entry(n, &lkpi_napi_all, dev_list) {
        for (int round = 0; round < 4 && n->scheduled && n->enabled; ++round) {
            int done = n->poll(n, n->weight);
            ran = true;
            if (done < n->weight) break;
        }
    }
    depth--;
    return ran;
}

/* ---- Ethernet ---------------------------------------------------------------------------- */
__be16 eth_type_trans(struct sk_buff* skb, struct net_device* dev) {
    skb->dev = dev;
    skb_reset_mac_header(skb);
    const struct ethhdr* eth = (const struct ethhdr*)skb->data;
    skb_pull(skb, ETH_HLEN);
    skb_reset_network_header(skb);
    if (is_multicast_ether_addr(eth->h_dest)) {
        skb->pkt_type = is_broadcast_ether_addr(eth->h_dest) ? PACKET_BROADCAST : PACKET_MULTICAST;
    } else if (!ether_addr_equal(eth->h_dest, dev->dev_addr)) {
        skb->pkt_type = PACKET_OTHERHOST;
    }
    if (eth_proto_is_802_3(eth->h_proto)) return eth->h_proto;
    return htons(ETH_P_802_2);
}

int eth_validate_addr(struct net_device* dev) {
    return is_valid_ether_addr(dev->dev_addr) ? 0 : -EADDRNOTAVAIL;
}

int eth_mac_addr(struct net_device* dev, void* p) {
    const struct sockaddr* addr = (const struct sockaddr*)p;
    if (!is_valid_ether_addr((const u8*)addr->sa_data)) return -EADDRNOTAVAIL;
    eth_hw_addr_set(dev, (const u8*)addr->sa_data);
    return 0;
}

int eth_change_mtu(struct net_device* dev, int new_mtu) { dev->mtu = new_mtu; return 0; }

int eth_header(struct sk_buff* skb, struct net_device* dev, unsigned short type, const void* daddr, const void* saddr,
               unsigned int len) {
    (void)len;
    struct ethhdr* eth = (struct ethhdr*)skb_push(skb, ETH_HLEN);
    eth->h_proto = htons(type);
    memcpy(eth->h_source, saddr ? saddr : dev->dev_addr, ETH_ALEN);
    if (daddr) memcpy(eth->h_dest, daddr, ETH_ALEN);
    else eth_zero_addr(eth->h_dest);
    return ETH_HLEN;
}

struct header_ops { int (*create)(struct sk_buff*, struct net_device*, unsigned short, const void*, const void*, unsigned int); };
const struct header_ops eth_header_ops = { eth_header };

u32 lkpi_ethtool_op_get_link(struct net_device* dev) { return netif_carrier_ok(dev) ? 1 : 0; }
/* As Linux's: software time stamps only, no PTP clock. */
int ethtool_op_get_ts_info(struct net_device* dev, struct kernel_ethtool_ts_info* info) {
    (void)dev;
    info->so_timestamping = (1 << 1) | (1 << 3) | (1 << 4);   /* TX_SOFTWARE, RX_SOFTWARE, SOFTWARE */
    info->phc_index = -1;
    return 0;
}

bool ethtool_convert_link_mode_to_legacy_u32(u32* legacy_u32, const unsigned long* src) {
    *legacy_u32 = (u32)src[0];
    return (src[0] >> 32) == 0;
}

void ethtool_convert_legacy_u32_to_link_mode(unsigned long* dst, u32 legacy_u32) {
    bitmap_zero(dst, __ETHTOOL_LINK_MODE_MASK_NBITS);
    dst[0] = legacy_u32;
}

/* ---- MII (after drivers/net/mii.c) ---------------------------------------------------------- */
int mii_link_ok(struct mii_if_info* mii) {
    /* first read latches the last link change */
    mii->mdio_read(mii->dev, mii->phy_id, MII_BMSR);
    return (mii->mdio_read(mii->dev, mii->phy_id, MII_BMSR) & BMSR_LSTATUS) ? 1 : 0;
}

int mii_nway_restart(struct mii_if_info* mii) {
    int bmcr = mii->mdio_read(mii->dev, mii->phy_id, MII_BMCR);
    if (bmcr & BMCR_ANENABLE) {
        mii->mdio_write(mii->dev, mii->phy_id, MII_BMCR, bmcr | BMCR_ANRESTART);
        return 0;
    }
    return -EINVAL;
}

void mii_check_link(struct mii_if_info* mii) {
    int cur = mii_link_ok(mii);
    int prev = netif_carrier_ok(mii->dev);
    if (cur && !prev) netif_carrier_on(mii->dev);
    else if (prev && !cur) netif_carrier_off(mii->dev);
}

unsigned int mii_check_media(struct mii_if_info* mii, unsigned int ok_to_print, unsigned int init_media) {
    if (mii->force_media) return 0;
    int old_carrier = netif_carrier_ok(mii->dev);
    int new_carrier = mii_link_ok(mii);
    if (!init_media && old_carrier == new_carrier) return 0;
    if (!new_carrier) {
        netif_carrier_off(mii->dev);
        if (ok_to_print) netdev_info(mii->dev, "link down\n");
        return 0;
    }
    netif_carrier_on(mii->dev);
    int advertise = mii->advertising;
    if (!advertise) {
        advertise = mii->mdio_read(mii->dev, mii->phy_id, MII_ADVERTISE);
        mii->advertising = advertise;
    }
    int lpa = mii->mdio_read(mii->dev, mii->phy_id, MII_LPA);
    int lpa2 = mii->supports_gmii ? mii->mdio_read(mii->dev, mii->phy_id, MII_STAT1000) : 0;
    int media = mii_nway_result(lpa & advertise);
    unsigned int duplex = (media & ADVERTISE_FULL) ? 1 : 0;
    if (lpa2 & LPA_1000FULL) duplex = 1;
    if (ok_to_print) {
        netdev_info(mii->dev, "link up, %uMbps, %s-duplex, lpa 0x%04X\n",
                    lpa2 & (LPA_1000FULL | LPA_1000HALF) ? 1000 : media & (ADVERTISE_100FULL | ADVERTISE_100HALF) ? 100 : 10,
                    duplex ? "full" : "half", lpa);
    }
    if (init_media || mii->full_duplex != duplex) {
        mii->full_duplex = duplex;
        return 1;
    }
    return 0;
}

void mii_ethtool_gset(struct mii_if_info* mii, struct ethtool_cmd* ecmd) {
    memset(ecmd, 0, sizeof(*ecmd));
    ecmd->supported = SUPPORTED_10baseT_Half | SUPPORTED_10baseT_Full | SUPPORTED_100baseT_Half |
                      SUPPORTED_100baseT_Full | SUPPORTED_Autoneg | SUPPORTED_TP | SUPPORTED_MII;
    ecmd->port = PORT_MII;
    ecmd->phy_address = (u8)mii->phy_id;
    ecmd->autoneg = AUTONEG_ENABLE;
    ethtool_cmd_speed_set(ecmd, SPEED_100);
    ecmd->duplex = mii->full_duplex ? DUPLEX_FULL : DUPLEX_HALF;
}

void mii_ethtool_get_link_ksettings(struct mii_if_info* mii, struct ethtool_link_ksettings* cmd) {
    memset(cmd, 0, sizeof(*cmd));
    cmd->base.port = PORT_MII;
    cmd->base.phy_address = (u8)mii->phy_id;
    cmd->base.autoneg = AUTONEG_ENABLE;
    cmd->base.speed = netif_carrier_ok(mii->dev) ? SPEED_100 : (u32)SPEED_UNKNOWN;
    cmd->base.duplex = netif_carrier_ok(mii->dev) ? (mii->full_duplex ? DUPLEX_FULL : DUPLEX_HALF) : DUPLEX_UNKNOWN;
}

int mii_ethtool_sset(struct mii_if_info* mii, struct ethtool_cmd* ecmd) { (void)mii; (void)ecmd; return -EOPNOTSUPP; }
int mii_ethtool_set_link_ksettings(struct mii_if_info* mii, const struct ethtool_link_ksettings* cmd) {
    (void)mii; (void)cmd; return -EOPNOTSUPP;
}

int mii_check_gmii_support(struct mii_if_info* mii) {
    int reg = mii->mdio_read(mii->dev, mii->phy_id, MII_BMSR);
    if (reg & BMSR_ESTATEN) {
        reg = mii->mdio_read(mii->dev, mii->phy_id, MII_ESTATUS);
        if (reg & (ESTATUS_1000_TFULL | ESTATUS_1000_THALF)) return 1;
    }
    return 0;
}

int generic_mii_ioctl(struct mii_if_info* mii_if, struct mii_ioctl_data* mii_data, int cmd, unsigned int* duplex_changed) {
    (void)mii_if; (void)mii_data; (void)cmd;
    if (duplex_changed) *duplex_changed = 0;
    return -EOPNOTSUPP;
}
