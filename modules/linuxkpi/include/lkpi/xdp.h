/* SPDX-License-Identifier: GPL-2.0 */
/* XDP and AF_XDP as the drivers see them (Linux's net/xdp.h, linux/filter.h,
 * net/xdp_sock_drv.h), in a system with no BPF: nothing ever gives a driver a
 * program (ndo_bpf is never called) or a socket's buffer pool, so a driver's
 * XDP paths never run. They still compile and link: the types have Linux's
 * fields, the helpers do what Linux's do, and what would need BPF or AF_XDP
 * fails or does nothing. */
#ifndef _LKPI_XDP_H
#define _LKPI_XDP_H
#include <lkpi/lkpi.h>

struct bpf_prog_aux { bool xdp_has_frags; u32 id; };
struct bpf_prog { struct bpf_prog_aux* aux; };
struct xsk_buff_pool;
struct page_pool;

enum xdp_action { XDP_ABORTED = 0, XDP_DROP, XDP_PASS, XDP_TX, XDP_REDIRECT };
enum xdp_mem_type { MEM_TYPE_PAGE_SHARED = 0, MEM_TYPE_PAGE_ORDER0, MEM_TYPE_PAGE_POOL, MEM_TYPE_XSK_BUFF_POOL };
enum xdp_buff_flags { XDP_FLAGS_HAS_FRAGS = 1 << 0, XDP_FLAGS_FRAGS_PF_MEMALLOC = 1 << 1 };
#define XDP_PACKET_HEADROOM 256
#define XDP_XMIT_FLUSH (1U << 0)
#define XDP_XMIT_FLAGS_MASK XDP_XMIT_FLUSH
#define XDP_WAKEUP_RX (1 << 0)
#define XDP_WAKEUP_TX (1 << 1)

typedef u32 xdp_features_t;
#define NETDEV_XDP_ACT_BASIC (1U << 0)
#define NETDEV_XDP_ACT_REDIRECT (1U << 1)
#define NETDEV_XDP_ACT_NDO_XMIT (1U << 2)
#define NETDEV_XDP_ACT_XSK_ZEROCOPY (1U << 3)
#define NETDEV_XDP_ACT_HW_OFFLOAD (1U << 4)
#define NETDEV_XDP_ACT_RX_SG (1U << 5)
#define NETDEV_XDP_ACT_NDO_XMIT_SG (1U << 6)

struct xdp_mem_info { u32 type; u32 id; };
struct xdp_rxq_info {
    struct net_device* dev;
    u32 queue_index;
    u32 reg_state;
    struct xdp_mem_info mem;
    unsigned int napi_id;
    u32 frag_size;
};
struct xdp_txq_info { struct net_device* dev; };
struct xdp_buff {
    void* data;
    void* data_end;
    void* data_meta;
    void* data_hard_start;
    struct xdp_rxq_info* rxq;
    struct xdp_txq_info* txq;
    u32 frame_sz;
    u32 flags;
};
struct xdp_frame {
    void* data;
    u16 len;
    u16 headroom;
    u32 metasize;
    struct xdp_mem_info mem;
    struct net_device* dev_rx;
    u32 frame_sz;
    u32 flags;
};
struct xdp_desc { u64 addr; u32 len; u32 options; };

static inline int xdp_rxq_info_reg(struct xdp_rxq_info* rxq, struct net_device* dev, u32 queue_index,
                                   unsigned int napi_id) {
    memset(rxq, 0, sizeof(*rxq));
    rxq->dev = dev;
    rxq->queue_index = queue_index;
    rxq->napi_id = napi_id;
    rxq->reg_state = 1;
    return 0;
}
#define __xdp_rxq_info_reg(rxq, dev, q, napi, fs) xdp_rxq_info_reg(rxq, dev, q, napi)
static inline void xdp_rxq_info_unreg(struct xdp_rxq_info* rxq) { rxq->reg_state = 0; }
static inline bool xdp_rxq_info_is_reg(struct xdp_rxq_info* rxq) { return rxq->reg_state == 1; }
static inline int xdp_rxq_info_reg_mem_model(struct xdp_rxq_info* rxq, enum xdp_mem_type type, void* allocator) {
    (void)allocator;
    rxq->mem.type = type;
    return 0;
}
static inline void xdp_rxq_info_unreg_mem_model(struct xdp_rxq_info* rxq) { (void)rxq; }

static inline void xdp_init_buff(struct xdp_buff* xdp, u32 frame_sz, struct xdp_rxq_info* rxq) {
    xdp->frame_sz = frame_sz;
    xdp->rxq = rxq;
    xdp->flags = 0;
}
static inline void xdp_prepare_buff(struct xdp_buff* xdp, unsigned char* hard_start, int headroom, int data_len,
                                    const bool meta_valid) {
    unsigned char* data = hard_start + headroom;
    xdp->data_hard_start = hard_start;
    xdp->data = data;
    xdp->data_end = data + data_len;
    xdp->data_meta = meta_valid ? data : data + 1;
}
static inline bool xdp_buff_has_frags(const struct xdp_buff* xdp) { return xdp->flags & XDP_FLAGS_HAS_FRAGS; }
static inline void xdp_buff_set_frags_flag(struct xdp_buff* xdp) { xdp->flags |= XDP_FLAGS_HAS_FRAGS; }
static inline void xdp_buff_clear_frags_flag(struct xdp_buff* xdp) { xdp->flags &= ~XDP_FLAGS_HAS_FRAGS; }
static inline void xdp_buff_set_frag_pfmemalloc(struct xdp_buff* xdp) { xdp->flags |= XDP_FLAGS_FRAGS_PF_MEMALLOC; }
static inline bool xdp_frame_has_frags(const struct xdp_frame* f) { return f->flags & XDP_FLAGS_HAS_FRAGS; }
static inline struct skb_shared_info* xdp_get_shared_info_from_buff(const struct xdp_buff* xdp) {
    return (struct skb_shared_info*)((u8*)xdp->data_hard_start + xdp->frame_sz -
                                     SKB_DATA_ALIGN(sizeof(struct skb_shared_info)));
}
static inline struct skb_shared_info* xdp_get_shared_info_from_frame(const struct xdp_frame* f) {
    void* hard_start = (u8*)f->data - f->headroom - sizeof(*f);
    return (struct skb_shared_info*)((u8*)hard_start + f->frame_sz - SKB_DATA_ALIGN(sizeof(struct skb_shared_info)));
}
static inline unsigned int xdp_get_buff_len(const struct xdp_buff* xdp) {
    unsigned int len = (unsigned int)((u8*)xdp->data_end - (u8*)xdp->data);
    if (xdp_buff_has_frags(xdp)) {
        const struct skb_shared_info* si = xdp_get_shared_info_from_buff(xdp);
        for (int i = 0; i < si->nr_frags; i++) len += skb_frag_size(&si->frags[i]);
    }
    return len;
}
static inline unsigned int xdp_get_frame_len(const struct xdp_frame* f) {
    unsigned int len = f->len;
    if (xdp_frame_has_frags(f)) {
        const struct skb_shared_info* si = xdp_get_shared_info_from_frame(f);
        for (int i = 0; i < si->nr_frags; i++) len += skb_frag_size(&si->frags[i]);
    }
    return len;
}
/* Not used: no program ever returns XDP_TX or XDP_REDIRECT here. */
static inline struct xdp_frame* xdp_convert_buff_to_frame(struct xdp_buff* xdp) { (void)xdp; return NULL; }
static inline void xdp_return_frame(struct xdp_frame* f) { (void)f; }
static inline void xdp_return_frame_rx_napi(struct xdp_frame* f) { (void)f; }
static inline void xdp_return_buff(struct xdp_buff* xdp) { (void)xdp; }
static inline struct sk_buff* xdp_build_skb_from_frame(struct xdp_frame* f, struct net_device* dev) {
    (void)f; (void)dev;
    return NULL;
}
static inline int xdp_do_redirect(struct net_device* dev, struct xdp_buff* xdp, struct bpf_prog* prog) {
    (void)dev; (void)xdp; (void)prog;
    return -EOPNOTSUPP;
}
static inline void xdp_do_flush(void) { }
#define xdp_do_flush_map xdp_do_flush
#define xdp_features_set_redirect_target(dev, sg) do { (void)(dev); (void)(sg); } while (0)
#define xdp_features_clear_redirect_target(dev) do { (void)(dev); } while (0)

/* BPF: no programs */
static inline u32 bpf_prog_run_xdp(const struct bpf_prog* prog, struct xdp_buff* xdp) {
    (void)prog; (void)xdp;
    return XDP_PASS;
}
static inline void bpf_prog_put(struct bpf_prog* prog) { (void)prog; }
static inline struct bpf_prog* bpf_prog_inc(struct bpf_prog* prog) { return prog; }
#define bpf_prog_add(prog, n) do { (void)(prog); (void)(n); } while (0)
#define bpf_warn_invalid_xdp_action(dev, prog, act) \
    printk(KERN_WARNING "%s: invalid XDP action %u\n", (dev) ? (dev)->name : "?", (unsigned)(act))
#define trace_xdp_exception(dev, prog, act) do { } while (0)

enum bpf_netdev_command { XDP_SETUP_PROG, XDP_SETUP_PROG_HW, BPF_OFFLOAD_MAP_ALLOC, BPF_OFFLOAD_MAP_FREE,
                          XDP_SETUP_XSK_POOL };
struct netdev_bpf {
    enum bpf_netdev_command command;
    union {
        struct { u32 flags; struct bpf_prog* prog; struct netlink_ext_ack* extack; };
        struct { struct xsk_buff_pool* pool; u16 queue_id; } xsk;
    };
};

/* AF_XDP: no sockets, so no pool is ever found for a queue */
static inline struct xsk_buff_pool* xsk_get_pool_from_qid(struct net_device* dev, u16 queue_id) {
    (void)dev; (void)queue_id;
    return NULL;
}
static inline int xsk_pool_dma_map(struct xsk_buff_pool* pool, struct device* dev, unsigned long attrs) {
    (void)pool; (void)dev; (void)attrs;
    return -EOPNOTSUPP;
}
static inline void xsk_pool_dma_unmap(struct xsk_buff_pool* pool, unsigned long attrs) { (void)pool; (void)attrs; }
static inline u32 xsk_pool_get_rx_frame_size(struct xsk_buff_pool* pool) { (void)pool; return 0; }
static inline void xsk_pool_set_rxq_info(struct xsk_buff_pool* pool, struct xdp_rxq_info* rxq) { (void)pool; (void)rxq; }
static inline struct xdp_buff* xsk_buff_alloc(struct xsk_buff_pool* pool) { (void)pool; return NULL; }
static inline u32 xsk_buff_alloc_batch(struct xsk_buff_pool* pool, struct xdp_buff** xdp, u32 max) {
    (void)pool; (void)xdp; (void)max;
    return 0;
}
static inline void xsk_buff_free(struct xdp_buff* xdp) { (void)xdp; }
static inline dma_addr_t xsk_buff_xdp_get_dma(struct xdp_buff* xdp) { (void)xdp; return 0; }
static inline dma_addr_t xsk_buff_raw_get_dma(struct xsk_buff_pool* pool, u64 addr) { (void)pool; (void)addr; return 0; }
static inline void* xsk_buff_raw_get_data(struct xsk_buff_pool* pool, u64 addr) { (void)pool; (void)addr; return NULL; }
static inline void xsk_buff_dma_sync_for_cpu(struct xdp_buff* xdp) { (void)xdp; }
static inline void xsk_buff_raw_dma_sync_for_device(struct xsk_buff_pool* pool, dma_addr_t dma, size_t size) {
    (void)pool; (void)dma; (void)size;
}
static inline bool xsk_tx_peek_desc(struct xsk_buff_pool* pool, struct xdp_desc* desc) {
    (void)pool; (void)desc;
    return false;
}
static inline void xsk_tx_release(struct xsk_buff_pool* pool) { (void)pool; }
static inline void xsk_tx_completed(struct xsk_buff_pool* pool, u32 nb) { (void)pool; (void)nb; }
static inline bool xsk_uses_need_wakeup(struct xsk_buff_pool* pool) { (void)pool; return false; }
static inline void xsk_set_rx_need_wakeup(struct xsk_buff_pool* pool) { (void)pool; }
static inline void xsk_clear_rx_need_wakeup(struct xsk_buff_pool* pool) { (void)pool; }
static inline void xsk_set_tx_need_wakeup(struct xsk_buff_pool* pool) { (void)pool; }
static inline void xsk_clear_tx_need_wakeup(struct xsk_buff_pool* pool) { (void)pool; }
#endif
