// SPDX-License-Identifier: GPL-2.0
/*
 * IDRs, hardware address list syncing, dev_queue_xmit and network namespace
 * slots (lkpi/extra.h, net/net_namespace.h).
 */
#include <lkpi/lkpi.h>

/* ---- IDR ------------------------------------------------------------------------- */
static int idr_grow(struct idr* idr, unsigned int need, gfp_t gfp) {
    if (need <= idr->size) return 0;
    unsigned int size = idr->size ? idr->size : 16;
    while (size < need) size *= 2;
    void** p = (void**)krealloc(idr->ptrs, size * sizeof(void*), gfp);
    if (!p) return -ENOMEM;
    memset(p + idr->size, 0, (size - idr->size) * sizeof(void*));
    idr->ptrs = p;
    idr->size = size;
    return 0;
}

static int idr_alloc_from(struct idr* idr, void* ptr, int start, int end, int from, gfp_t gfp) {
    if (start < 0) return -EINVAL;
    if (start < (int)idr->base) start = idr->base;
    unsigned int limit = end <= 0 ? 0x7fffffffu : (unsigned int)end;
    for (int pass = 0; pass < 2; ++pass) {
        unsigned int first = pass == 0 ? (unsigned int)(from > start ? from : start) : (unsigned int)start;
        for (unsigned int id = first; id < limit; ++id) {
            unsigned int slot = id - idr->base;
            if (slot >= idr->size) {
                if (idr_grow(idr, slot + 1, gfp)) return -ENOMEM;
            }
            if (!idr->ptrs[slot]) {
                /* NULL entries are allowed in Linux; keep a marker so the id stays used. */
                idr->ptrs[slot] = ptr ? ptr : (void*)1;
                idr->next = id + 1;
                return id;
            }
        }
        if (from <= start) break;
    }
    return -ENOSPC;
}

int idr_alloc(struct idr* idr, void* ptr, int start, int end, gfp_t gfp) {
    return idr_alloc_from(idr, ptr, start, end, start, gfp);
}

int idr_alloc_cyclic(struct idr* idr, void* ptr, int start, int end, gfp_t gfp) {
    return idr_alloc_from(idr, ptr, start, end, idr->next, gfp);
}

static void* idr_value(void* p) { return p == (void*)1 ? NULL : p; }

void* idr_find(const struct idr* idr, unsigned long id) {
    if (id < idr->base || id - idr->base >= idr->size) return NULL;
    return idr_value(idr->ptrs[id - idr->base]);
}

void* idr_remove(struct idr* idr, unsigned long id) {
    if (id < idr->base || id - idr->base >= idr->size) return NULL;
    void* p = idr->ptrs[id - idr->base];
    idr->ptrs[id - idr->base] = NULL;
    return idr_value(p);
}

void* idr_replace(struct idr* idr, void* ptr, unsigned long id) {
    if (id < idr->base || id - idr->base >= idr->size || !idr->ptrs[id - idr->base]) return ERR_PTR(-ENOENT);
    void* old = idr->ptrs[id - idr->base];
    idr->ptrs[id - idr->base] = ptr ? ptr : (void*)1;
    return idr_value(old);
}

void* idr_get_next(struct idr* idr, int* nextid) {
    unsigned int id = *nextid < (int)idr->base ? idr->base : (unsigned int)*nextid;
    for (; id - idr->base < idr->size; ++id) {
        void* p = idr->ptrs[id - idr->base];
        if (p && p != (void*)1) {
            *nextid = id;
            return p;
        }
    }
    return NULL;
}

int idr_for_each(const struct idr* idr, int (*fn)(int id, void* p, void* data), void* data) {
    for (unsigned int i = 0; i < idr->size; ++i) {
        void* p = idr->ptrs[i];
        if (!p || p == (void*)1) continue;
        int r = fn(i + idr->base, p, data);
        if (r) return r;
    }
    return 0;
}

void idr_destroy(struct idr* idr) {
    kfree(idr->ptrs);
    idr->ptrs = NULL;
    idr->size = 0;
}

/* ---- hardware address lists ------------------------------------------------------- */
void __hw_addr_init(struct netdev_hw_addr_list* list) {
    INIT_LIST_HEAD(&list->list);
    list->count = 0;
}

static struct netdev_hw_addr* hw_addr_find(struct netdev_hw_addr_list* list, const unsigned char* addr, int len) {
    struct netdev_hw_addr* ha;
    list_for_each_entry(ha, &list->list, list) {
        if (!memcmp(ha->addr, addr, len)) return ha;
    }
    return NULL;
}

/* Adds what from has and to lacks (counting references), as Linux's sync. */
int __hw_addr_sync(struct netdev_hw_addr_list* to, struct netdev_hw_addr_list* from, int addr_len) {
    struct netdev_hw_addr* ha;
    if (!to->list.next) __hw_addr_init(to);
    if (!from->list.next) return 0;
    list_for_each_entry(ha, &from->list, list) {
        if (ha->sync_cnt) continue;
        struct netdev_hw_addr* t = hw_addr_find(to, ha->addr, addr_len);
        if (t) {
            t->refcount++;
        } else {
            t = (struct netdev_hw_addr*)kzalloc(sizeof(*t), GFP_ATOMIC);
            if (!t) return -ENOMEM;
            memcpy(t->addr, ha->addr, addr_len);
            t->type = ha->type;
            t->refcount = 1;
            list_add_tail(&t->list, &to->list);
            to->count++;
        }
        ha->sync_cnt++;
    }
    return 0;
}

void __hw_addr_unsync(struct netdev_hw_addr_list* to, struct netdev_hw_addr_list* from, int addr_len) {
    struct netdev_hw_addr *ha, *tmp;
    if (!from->list.next || !to->list.next) return;
    list_for_each_entry(ha, &from->list, list) {
        if (!ha->sync_cnt) continue;
        struct netdev_hw_addr* t = hw_addr_find(to, ha->addr, addr_len);
        ha->sync_cnt--;
        if (t && --t->refcount <= 0) {
            list_del(&t->list);
            to->count--;
            kfree(t);
        }
    }
    (void)tmp;
}

void __hw_addr_flush(struct netdev_hw_addr_list* list) {
    struct netdev_hw_addr *ha, *tmp;
    if (!list->list.next) return;
    list_for_each_entry_safe(ha, tmp, &list->list, list) {
        list_del(&ha->list);
        kfree(ha);
    }
    list->count = 0;
}

/* ---- transmit through a device's own ops (mac80211's AP bridging) ---------------- */
int dev_queue_xmit(struct sk_buff* skb) {
    struct net_device* dev = skb->dev;
    if (!dev || !netif_running(dev) || !dev->netdev_ops || !dev->netdev_ops->ndo_start_xmit) {
        kfree_skb(skb);
        return NET_XMIT_DROP;
    }
    if (dev->netdev_ops->ndo_select_queue)
        skb_set_queue_mapping(skb, dev->netdev_ops->ndo_select_queue(dev, skb, NULL));
    netdev_tx_t r = dev->netdev_ops->ndo_start_xmit(skb, dev);
    if (r != NETDEV_TX_OK) {
        kfree_skb(skb);
        return NET_XMIT_DROP;
    }
    return NET_XMIT_SUCCESS;
}

/* ---- network namespaces: init_net and its slots ---------------------------------- */
struct net init_net = {
    .rtnl = (struct sock*)(uintptr_t)0x6e6c0000,
    .genl_sock = (struct sock*)(uintptr_t)0x6e6c0010,
};
static unsigned int lkpi_pernet_ids = 1;

int register_pernet_subsys(struct pernet_operations* ops) {
    if (ops->id) {
        if (!*ops->id) {
            if (lkpi_pernet_ids >= ARRAY_SIZE(init_net.gen)) return -ENOSPC;
            *ops->id = lkpi_pernet_ids++;
        }
        if (ops->size && !init_net.gen[*ops->id]) {
            init_net.gen[*ops->id] = kzalloc(ops->size, GFP_KERNEL);
            if (!init_net.gen[*ops->id]) return -ENOMEM;
        }
    }
    return ops->init ? ops->init(&init_net) : 0;
}

void unregister_pernet_subsys(struct pernet_operations* ops) {
    if (ops->exit) ops->exit(&init_net);
}

/* ---- classes and their devices -------------------------------------------------- */
struct class* class_create(const char* name) {
    struct class* c = (struct class*)kzalloc(sizeof(*c), GFP_KERNEL);
    if (!c) return (struct class*)ERR_PTR(-ENOMEM);
    c->name = name;
    return c;
}

void class_destroy(const struct class* cls) {
    if (!IS_ERR_OR_NULL(cls)) kfree((void*)cls);
}

static void device_create_release(struct device* dev) { kfree(dev); }

struct device* device_create(const struct class* cls, struct device* parent, dev_t devt, void* drvdata,
                             const char* fmt, ...) {
    (void)devt;
    struct device* dev = (struct device*)kzalloc(sizeof(*dev), GFP_KERNEL);
    if (!dev) return (struct device*)ERR_PTR(-ENOMEM);
    device_initialize(dev);
    dev->class = (struct class*)cls;
    dev->parent = parent;
    dev->release = device_create_release;
    dev_set_drvdata(dev, drvdata);
    va_list a;
    va_start(a, fmt);
    vsnprintf(dev->name, sizeof(dev->name), fmt, a);
    va_end(a);
    return dev;
}

void device_destroy(const struct class* cls, dev_t devt) { (void)cls; (void)devt; }
