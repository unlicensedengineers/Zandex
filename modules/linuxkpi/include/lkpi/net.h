/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Socket buffers, network devices, NAPI, Ethernet helpers, ethtool and MII.
 * A registered net_device becomes a Zandex NetDevice (net_glue.c): frames the
 * driver passes up (netif_receive_skb, napi_gro_receive, netif_rx) wait in a
 * queue the kernel's stack drains through IdrvNetOps.receive, and the stack's
 * sends become ndo_start_xmit calls.
 */
#ifndef _LKPI_NET_H
#define _LKPI_NET_H

#include <lkpi/device.h>
#include <linux/if_ether.h>
#include <linux/if.h>
#include <linux/ethtool.h>
#include <linux/mii.h>
#include <linux/if_link.h>
#include <linux/sockios.h>
#include <linux/ip.h>
#include <linux/tcp.h>
#include <linux/udp.h>
#include <linux/ipv6.h>

/* sendmsg/recvmsg flags (linux/socket.h) */
#ifndef MSG_DONTWAIT
#define MSG_OOB 1
#define MSG_PEEK 2
#define MSG_DONTROUTE 4
#define MSG_TRUNC 0x20
#define MSG_DONTWAIT 0x40
#define MSG_EOR 0x80
#define MSG_WAITALL 0x100
#define MSG_NOSIGNAL 0x4000
#endif

#define MAX_ADDR_LEN 32
#define NET_SKB_PAD 64
#define NET_IP_ALIGN 2
#define ETH_FCS_LEN 4
#define VLAN_HLEN 4
#define VLAN_ETH_HLEN 18
#define VLAN_ETH_FRAME_LEN 1518
#define VLAN_N_VID 4096
#define VLAN_VID_MASK 0x0fff
#define VLAN_PRIO_SHIFT 13
#define VLAN_PRIO_MASK 0xe000
#define VLAN_CFI_MASK 0x1000
#define NETDEV_ALIGN 32
#define IFNAMSIZ_LKPI 16
#define HH_DATA_MOD 16
#define LL_MAX_HEADER 128
#define MAX_HEADER LL_MAX_HEADER
#define MAX_SKB_FRAGS 17
#define GSO_MAX_SIZE 65536
#define GRO_MAX_SIZE 65536
#define NETDEV_TX_OK_LKPI 0

struct net_device;
struct sock;
struct sk_buff;
struct netlink_ext_ack;
struct net;
struct ifreq;
struct page { int unused; };

/* ---- sk_buff ------------------------------------------------------------- */
#define CHECKSUM_NONE 0
#define CHECKSUM_UNNECESSARY 1
#define CHECKSUM_COMPLETE 2
#define CHECKSUM_PARTIAL 3
#define PACKET_HOST 0
#define PACKET_BROADCAST 1
#define PACKET_MULTICAST 2
#define PACKET_OTHERHOST 3
#define PACKET_OUTGOING 4
#define PACKET_LOOPBACK 5
typedef struct skb_frag { struct page* netmem; unsigned int len; unsigned int offset; } skb_frag_t;
struct skb_shared_hwtstamps { ktime_t hwtstamp; };
struct skb_shared_info {
    u8 flags;
    u8 meta_len;
    u8 nr_frags;
    u8 tx_flags;
    unsigned short gso_size;
    unsigned short gso_segs;
    unsigned int gso_type;
    struct sk_buff* frag_list;
    struct skb_shared_hwtstamps hwtstamps;
    u32 tskey;
    unsigned int xdp_frags_size;
    skb_frag_t frags[MAX_SKB_FRAGS];
};
/* GSO types (the stack never hands a driver a GSO frame: features say no) */
enum {
    SKB_GSO_TCPV4 = 1 << 0, SKB_GSO_DODGY = 1 << 1, SKB_GSO_TCP_ECN = 1 << 2, SKB_GSO_TCP_FIXEDID = 1 << 3,
    SKB_GSO_TCPV6 = 1 << 4, SKB_GSO_FCOE = 1 << 5, SKB_GSO_GRE = 1 << 6, SKB_GSO_GRE_CSUM = 1 << 7,
    SKB_GSO_IPXIP4 = 1 << 8, SKB_GSO_IPXIP6 = 1 << 9, SKB_GSO_UDP_TUNNEL = 1 << 10,
    SKB_GSO_UDP_TUNNEL_CSUM = 1 << 11, SKB_GSO_PARTIAL = 1 << 12, SKB_GSO_TUNNEL_REMCSUM = 1 << 13,
    SKB_GSO_SCTP = 1 << 14, SKB_GSO_ESP = 1 << 15, SKB_GSO_UDP = 1 << 16, SKB_GSO_UDP_L4 = 1 << 17,
    SKB_GSO_FRAGLIST = 1 << 18,
};
#define SKBTX_HW_TSTAMP (1 << 0)
#define SKBTX_IN_PROGRESS (1 << 2)
#define SKBTX_WIFI_STATUS (1 << 4)
struct sk_buff_head {
    struct sk_buff* next;
    struct sk_buff* prev;
    u32 qlen;
    spinlock_t lock;
};
struct sk_buff {
    union {
        struct { struct sk_buff* next; struct sk_buff* prev; };
        struct list_head list;
    };
    struct sock* sk;
    struct net_device* dev;
    ktime_t tstamp;
    char cb[48] __aligned(8);
    unsigned long _skb_refdst;
    void (*destructor)(struct sk_buff* skb);
    unsigned int len;
    unsigned int data_len;
    u16 mac_len;
    u16 hdr_len;
    u16 queue_mapping;
    u8 cloned : 1, nohdr : 1, fclone : 2, peeked : 1, head_frag : 1, pfmemalloc : 1, pp_recycle : 1;
    u8 pkt_type : 3, ignore_df : 1, dst_pending_confirm : 1, ip_summed : 2, ooo_okay : 1;
    u8 l4_hash : 1, sw_hash : 1, wifi_acked_valid : 1, wifi_acked : 1, no_fcs : 1, encapsulation : 1,
        encap_hdr_csum : 1, csum_valid : 1;
    u8 csum_not_inet : 1, inner_protocol_type : 1, remcsum_offload : 1, offload_fwd_mark : 1, csum_level : 2,
        decrypted : 1, slow_gro : 1;
    u16 tc_index;
    union { __wsum csum; struct { u16 csum_start; u16 csum_offset; }; };
    u32 priority;
    int skb_iif;
    u32 hash;
    union { u32 vlan_all; struct { __be16 vlan_proto; u16 vlan_tci; }; };
    unsigned int napi_id;
    u32 mark;
    __be16 inner_protocol;
    __be16 protocol;
    u16 transport_header;
    u16 network_header;
    u16 mac_header;
    u16 inner_transport_header;
    u16 inner_network_header;
    u16 inner_mac_header;
    unsigned char* tail;
    unsigned char* end;
    unsigned char* head;
    unsigned char* data;
    unsigned int truesize;
    refcount_t users;
    struct skb_shared_info lkpi_shinfo;
};
#define skb_shinfo(skb) (&(skb)->lkpi_shinfo)
#define SKB_DATA_ALIGN(x) ALIGN((x), SMP_CACHE_BYTES)
#define SKB_TRUESIZE(x) ((x) + SKB_DATA_ALIGN(sizeof(struct sk_buff)))
#define SKB_WITH_OVERHEAD(x) (x)
#define SKB_MAX_ALLOC 16384
struct sk_buff* alloc_skb(unsigned int size, gfp_t gfp);
#define __alloc_skb(size, gfp, flags, node) alloc_skb(size, gfp)
#define alloc_skb_fclone(size, gfp) alloc_skb(size, gfp)
struct sk_buff* __netdev_alloc_skb(struct net_device* dev, unsigned int length, gfp_t gfp);
#define netdev_alloc_skb(dev, len) __netdev_alloc_skb(dev, len, GFP_ATOMIC)
#define dev_alloc_skb(len) __netdev_alloc_skb(NULL, len, GFP_ATOMIC)
struct napi_struct;
#define napi_alloc_skb(napi, len) netdev_alloc_skb_ip_align(NULL, len)
#define __napi_alloc_skb(napi, len, gfp) netdev_alloc_skb_ip_align(NULL, len)
void kfree_skb(struct sk_buff* skb);
#define kfree_skb_reason(skb, r) kfree_skb(skb)
#define kfree_skb_list(skb) do { struct sk_buff* __s = (skb); while (__s) { struct sk_buff* __n = __s->next; kfree_skb(__s); __s = __n; } } while (0)
void consume_skb(struct sk_buff* skb);
#define dev_kfree_skb(skb) consume_skb(skb)
#define dev_kfree_skb_any(skb) consume_skb(skb)
#define dev_kfree_skb_irq(skb) consume_skb(skb)
#define dev_consume_skb_any(skb) consume_skb(skb)
#define dev_consume_skb_irq(skb) consume_skb(skb)
#define napi_consume_skb(skb, budget) consume_skb(skb)
#define dev_kfree_skb_any_reason(skb, r) kfree_skb(skb)
struct sk_buff* skb_clone(struct sk_buff* skb, gfp_t gfp);
struct sk_buff* skb_copy(const struct sk_buff* skb, gfp_t gfp);
struct sk_buff* skb_copy_expand(const struct sk_buff* skb, int newheadroom, int newtailroom, gfp_t gfp);
struct sk_buff* skb_realloc_headroom(struct sk_buff* skb, unsigned int headroom);
int pskb_expand_head(struct sk_buff* skb, int nhead, int ntail, gfp_t gfp);
struct sk_buff* skb_get(struct sk_buff* skb);
static inline unsigned int skb_headroom(const struct sk_buff* skb) { return skb->data - skb->head; }
static inline int skb_tailroom(const struct sk_buff* skb) { return skb->end - skb->tail; }
static inline unsigned int skb_headlen(const struct sk_buff* skb) { return skb->len - skb->data_len; }
static inline bool skb_is_nonlinear(const struct sk_buff* skb) { return skb->data_len != 0; }
static inline unsigned char* skb_tail_pointer(const struct sk_buff* skb) { return skb->tail; }
static inline unsigned char* skb_end_pointer(const struct sk_buff* skb) { return skb->end; }
static inline unsigned int skb_end_offset(const struct sk_buff* skb) { return skb->end - skb->head; }
static inline void skb_reset_tail_pointer(struct sk_buff* skb) { skb->tail = skb->data; }
static inline void skb_set_tail_pointer(struct sk_buff* skb, int offset) { skb->tail = skb->data + offset; }
void* skb_put(struct sk_buff* skb, unsigned int len);
#define __skb_put skb_put
static inline void* skb_put_zero(struct sk_buff* skb, unsigned int len) { void* p = skb_put(skb, len); memset(p, 0, len); return p; }
#define __skb_put_zero skb_put_zero
static inline void* skb_put_data(struct sk_buff* skb, const void* data, unsigned int len) { void* p = skb_put(skb, len); memcpy(p, data, len); return p; }
#define __skb_put_data skb_put_data
static inline void skb_put_u8(struct sk_buff* skb, u8 v) { *(u8*)skb_put(skb, 1) = v; }
#define __skb_put_u8 skb_put_u8
void* skb_push(struct sk_buff* skb, unsigned int len);
#define __skb_push skb_push
void* skb_pull(struct sk_buff* skb, unsigned int len);
#define __skb_pull skb_pull
static inline void* skb_pull_data(struct sk_buff* skb, size_t len) {
    void* data = skb->data; if (skb->len < len) return NULL; skb_pull(skb, len); return data;
}
static inline void* pskb_pull(struct sk_buff* skb, unsigned int len) { return len > skb->len ? NULL : skb_pull(skb, len); }
static inline bool pskb_may_pull(struct sk_buff* skb, unsigned int len) { return len <= skb->len; }
#define skb_header_cloned(skb) 0
static inline void skb_reserve(struct sk_buff* skb, int len) { skb->data += len; skb->tail += len; }
static inline struct sk_buff* __netdev_alloc_skb_ip_align(struct net_device* dev, unsigned int length, gfp_t gfp) {
    struct sk_buff* skb = __netdev_alloc_skb(dev, length + NET_IP_ALIGN, gfp);
    if (skb) skb_reserve(skb, NET_IP_ALIGN);
    return skb;
}
static inline struct sk_buff* netdev_alloc_skb_ip_align(struct net_device* dev, unsigned int length) {
    struct sk_buff* skb = __netdev_alloc_skb(dev, length + NET_IP_ALIGN, GFP_ATOMIC);
    if (skb) skb_reserve(skb, NET_IP_ALIGN);
    return skb;
}
void skb_trim(struct sk_buff* skb, unsigned int len);
#define __skb_trim skb_trim
static inline int pskb_trim(struct sk_buff* skb, unsigned int len) { skb_trim(skb, len); return 0; }
static inline int __pskb_trim(struct sk_buff* skb, unsigned int len) { skb_trim(skb, len); return 0; }
int skb_pad(struct sk_buff* skb, int pad);
static inline int skb_padto(struct sk_buff* skb, unsigned int len) {
    unsigned int size = skb->len; return size >= len ? 0 : skb_pad(skb, len - size);
}
static inline int __skb_put_padto(struct sk_buff* skb, unsigned int len, bool free_on_error) {
    unsigned int size = skb->len;
    if (size < len) { len -= size; if (skb_pad(skb, len)) return -ENOMEM; skb_put(skb, len); }
    (void)free_on_error; return 0;
}
#define skb_put_padto(skb, len) __skb_put_padto(skb, len, true)
#define eth_skb_pad(skb) skb_put_padto(skb, ETH_ZLEN)
static inline int skb_cow(struct sk_buff* skb, unsigned int headroom) {
    int delta = (int)headroom - (int)skb_headroom(skb); return delta > 0 ? pskb_expand_head(skb, ALIGN(delta, NET_SKB_PAD), 0, GFP_ATOMIC) : 0;
}
#define skb_cow_head skb_cow
#define skb_unshare(skb, gfp) (skb)
#define skb_share_check(skb, gfp) (skb)
#define skb_cloned(skb) 0
#define skb_shared(skb) (refcount_read(&(skb)->users) != 1)
#define skb_orphan(skb) do { (skb)->sk = NULL; (skb)->destructor = NULL; } while (0)
#define skb_linearize(skb) 0
#define skb_linearize_cow(skb) 0
#define skb_ensure_writable(skb, len) 0
static inline void skb_copy_from_linear_data(const struct sk_buff* skb, void* to, unsigned int len) { memcpy(to, skb->data, len); }
static inline void skb_copy_from_linear_data_offset(const struct sk_buff* skb, int off, void* to, unsigned int len) { memcpy(to, skb->data + off, len); }
static inline void skb_copy_to_linear_data(struct sk_buff* skb, const void* from, unsigned int len) { memcpy(skb->data, from, len); }
static inline void skb_copy_to_linear_data_offset(struct sk_buff* skb, int off, const void* from, unsigned int len) { memcpy(skb->data + off, from, len); }
int skb_copy_bits(const struct sk_buff* skb, int offset, void* to, int len);
int skb_store_bits(struct sk_buff* skb, int offset, const void* from, int len);
void skb_copy_and_csum_dev(const struct sk_buff* skb, u8* to);
static inline void* skb_header_pointer(const struct sk_buff* skb, int offset, int len, void* buffer) {
    (void)buffer; return offset + len <= (int)skb->len ? skb->data + offset : NULL;
}
static inline unsigned char* skb_mac_header(const struct sk_buff* skb) { return skb->head + skb->mac_header; }
static inline unsigned char* skb_network_header(const struct sk_buff* skb) { return skb->head + skb->network_header; }
static inline unsigned char* skb_transport_header(const struct sk_buff* skb) { return skb->head + skb->transport_header; }
static inline void skb_reset_mac_header(struct sk_buff* skb) { skb->mac_header = skb->data - skb->head; }
static inline void skb_reset_network_header(struct sk_buff* skb) { skb->network_header = skb->data - skb->head; }
static inline void skb_reset_transport_header(struct sk_buff* skb) { skb->transport_header = skb->data - skb->head; }
static inline void skb_set_mac_header(struct sk_buff* skb, int off) { skb_reset_mac_header(skb); skb->mac_header += off; }
static inline void skb_set_network_header(struct sk_buff* skb, int off) { skb_reset_network_header(skb); skb->network_header += off; }
static inline void skb_set_transport_header(struct sk_buff* skb, int off) { skb_reset_transport_header(skb); skb->transport_header += off; }
static inline int skb_mac_offset(const struct sk_buff* skb) { return skb_mac_header(skb) - skb->data; }
static inline int skb_network_offset(const struct sk_buff* skb) { return skb_network_header(skb) - skb->data; }
static inline int skb_transport_offset(const struct sk_buff* skb) { return skb_transport_header(skb) - skb->data; }
static inline u32 skb_network_header_len(const struct sk_buff* skb) { return skb->transport_header - skb->network_header; }
static inline struct iphdr* ip_hdr(const struct sk_buff* skb) { return (struct iphdr*)skb_network_header(skb); }
static inline struct ipv6hdr* ipv6_hdr(const struct sk_buff* skb) { return (struct ipv6hdr*)skb_network_header(skb); }
static inline struct tcphdr* tcp_hdr(const struct sk_buff* skb) { return (struct tcphdr*)(skb->head + skb->transport_header); }
static inline struct udphdr* udp_hdr(const struct sk_buff* skb) { return (struct udphdr*)(skb->head + skb->transport_header); }
static inline unsigned int ip_hdrlen(const struct sk_buff* skb) { return ip_hdr(skb)->ihl * 4; }
static inline unsigned int tcp_hdrlen(const struct sk_buff* skb) { return tcp_hdr(skb)->doff * 4; }
static inline unsigned int tcp_optlen(const struct sk_buff* skb) { return (tcp_hdr(skb)->doff - 5) * 4; }
static inline bool skb_mac_header_was_set(const struct sk_buff* skb) { return skb->mac_header != (u16)~0U; }
static inline void skb_reset_mac_len(struct sk_buff* skb) { skb->mac_len = skb->network_header - skb->mac_header; }
#define skb_probe_transport_header(skb) do { } while (0)
#define skb_checksum_none_assert(skb) do { } while (0)
#define skb_checksum_help(skb) 0
#define skb_csum_hwoffload_help(skb, f) 0
#define skb_tx_timestamp(skb) do { } while (0)
#define skb_defer_rx_timestamp(skb) false

/* Fragments for receive buffers (e1000's): kernel heap blocks, whole in
 * physical memory (dma_map_single bounces any that are not), and skbs built
 * on them. The layer keeps skb_shared_info in the sk_buff, so a fragment holds
 * only data and kfree_skb gives it back with kfree. */
void* netdev_alloc_frag(unsigned int fragsz);
#define napi_alloc_frag(fragsz) netdev_alloc_frag(fragsz)
#define napi_alloc_frag_align(fragsz, align) netdev_alloc_frag(fragsz)
#define netdev_alloc_frag_align(fragsz, align) netdev_alloc_frag(fragsz)
void skb_free_frag(void* data);
struct sk_buff* build_skb(void* data, unsigned int frag_size);
#define napi_build_skb(data, frag_size) build_skb(data, frag_size)
#define slab_build_skb(data) build_skb(data, (unsigned int)ksize(data))   /* a kmalloc buffer, as Linux sizes it */
/* transmit timestamps go nowhere: no socket asks for them */
#define skb_tstamp_tx(skb, hwtstamps) do { (void)(skb); (void)(hwtstamps); } while (0)
static inline void skb_fill_page_desc(struct sk_buff* skb, int i, struct page* page, int off, int size) {
    skb_frag_t* f = &skb_shinfo(skb)->frags[i];
    f->netmem = page; f->offset = off; f->len = size;
    skb_shinfo(skb)->nr_frags = i + 1;
}
#define __skb_fill_page_desc skb_fill_page_desc
/* Frames from the kernel's stack are linear: nothing to pull. */
static inline void* __pskb_pull_tail(struct sk_buff* skb, int delta) {
    (void)delta;
    return skb->data_len ? NULL : skb->tail;
}
#define netdev_xmit_more() false
#define vlan_get_protocol(skb) ((skb)->protocol)
static inline int skb_tcp_all_headers(const struct sk_buff* skb) { return skb_transport_offset(skb) + tcp_hdrlen(skb); }
#define tcp_v6_gso_csum_prep(skb) do { (void)(skb); } while (0)
#define skb_record_rx_queue(skb, q) do { } while (0)
#define skb_get_queue_mapping(skb) ((skb)->queue_mapping)
#define skb_set_queue_mapping(skb, q) ((skb)->queue_mapping = (q))
#define skb_get_hash(skb) ((skb)->hash)
#define skb_set_hash(skb, h, t) ((skb)->hash = (h))
#define skb_mark_for_recycle(skb) do { } while (0)
#define skb_dst(skb) NULL
#define skb_dst_drop(skb) do { } while (0)
#define skb_ext_reset(skb) do { } while (0)
#define nf_reset_ct(skb) do { } while (0)
#define skb_scrub_packet(skb, x) do { } while (0)
#define skb_is_gso(skb) (skb_shinfo(skb)->gso_size != 0)
#define skb_is_gso_v6(skb) false
#define skb_vlan_tag_present(skb) ((skb)->vlan_all != 0 && (skb)->vlan_tci)
#define skb_vlan_tag_get(skb) ((skb)->vlan_tci)
#define skb_vlan_tag_get_id(skb) ((skb)->vlan_tci & VLAN_VID_MASK)
#define __vlan_hwaccel_put_tag(skb, proto, tci) do { (skb)->vlan_proto = (proto); (skb)->vlan_tci = (tci); } while (0)
#define __vlan_hwaccel_clear_tag(skb) ((skb)->vlan_all = 0)
#define skb_frag_dma_map(dev, f, off, size, dir) DMA_MAPPING_ERROR
#define skb_walk_frags(skb, iter) for (iter = skb_shinfo(skb)->frag_list; iter; iter = iter->next)
#define skb_queue_walk(queue, skb) for (skb = (queue)->next; skb != (struct sk_buff*)(queue); skb = skb->next)
#define skb_queue_walk_safe(queue, skb, tmp) \
    for (skb = (queue)->next, tmp = skb->next; skb != (struct sk_buff*)(queue); skb = tmp, tmp = skb->next)
#define skb_queue_reverse_walk(queue, skb) for (skb = (queue)->prev; skb != (struct sk_buff*)(queue); skb = skb->prev)
#define skb_list_walk_safe(first, skb, next_skb) \
    for ((skb) = (first), (next_skb) = (skb) ? (skb)->next : NULL; (skb); (skb) = (next_skb), (next_skb) = (skb) ? (skb)->next : NULL)
static inline void skb_mark_not_on_list(struct sk_buff* skb) { skb->next = NULL; }
static inline void __skb_queue_head_init(struct sk_buff_head* l) { l->prev = l->next = (struct sk_buff*)l; l->qlen = 0; }
static inline void skb_queue_head_init(struct sk_buff_head* l) { spin_lock_init(&l->lock); __skb_queue_head_init(l); }
#define skb_queue_head_init_class(l, k) skb_queue_head_init(l)
static inline u32 skb_queue_len(const struct sk_buff_head* l) { return l->qlen; }
#define skb_queue_len_lockless skb_queue_len
static inline int skb_queue_empty(const struct sk_buff_head* l) { return l->next == (const struct sk_buff*)l; }
#define skb_queue_empty_lockless skb_queue_empty
static inline struct sk_buff* skb_peek(const struct sk_buff_head* l) { struct sk_buff* s = l->next; return s == (struct sk_buff*)l ? NULL : s; }
static inline struct sk_buff* skb_peek_tail(const struct sk_buff_head* l) { struct sk_buff* s = l->prev; return s == (struct sk_buff*)l ? NULL : s; }
static inline struct sk_buff* skb_peek_next(struct sk_buff* skb, const struct sk_buff_head* l) { struct sk_buff* n = skb->next; return n == (struct sk_buff*)l ? NULL : n; }
static inline bool skb_queue_is_last(const struct sk_buff_head* l, const struct sk_buff* skb) { return skb->next == (const struct sk_buff*)l; }
static inline bool skb_queue_is_first(const struct sk_buff_head* l, const struct sk_buff* skb) { return skb->prev == (const struct sk_buff*)l; }
static inline void __skb_insert(struct sk_buff* n, struct sk_buff* prev, struct sk_buff* next, struct sk_buff_head* l) {
    n->next = next; n->prev = prev; next->prev = n; prev->next = n; l->qlen++;
}
static inline void __skb_queue_tail(struct sk_buff_head* l, struct sk_buff* n) { __skb_insert(n, l->prev, (struct sk_buff*)l, l); }
static inline void __skb_queue_head(struct sk_buff_head* l, struct sk_buff* n) { __skb_insert(n, (struct sk_buff*)l, l->next, l); }
static inline void __skb_queue_after(struct sk_buff_head* l, struct sk_buff* prev, struct sk_buff* n) { __skb_insert(n, prev, prev->next, l); }
static inline void __skb_queue_before(struct sk_buff_head* l, struct sk_buff* next, struct sk_buff* n) { __skb_insert(n, next->prev, next, l); }
#define skb_queue_tail __skb_queue_tail
#define skb_queue_head __skb_queue_head
static inline void __skb_unlink(struct sk_buff* skb, struct sk_buff_head* l) {
    struct sk_buff* next = skb->next; struct sk_buff* prev = skb->prev; l->qlen--;
    skb->next = skb->prev = NULL; next->prev = prev; prev->next = next;
}
#define skb_unlink __skb_unlink
static inline struct sk_buff* __skb_dequeue(struct sk_buff_head* l) { struct sk_buff* s = skb_peek(l); if (s) __skb_unlink(s, l); return s; }
static inline struct sk_buff* __skb_dequeue_tail(struct sk_buff_head* l) { struct sk_buff* s = skb_peek_tail(l); if (s) __skb_unlink(s, l); return s; }
#define skb_dequeue __skb_dequeue
#define skb_dequeue_tail __skb_dequeue_tail
static inline void __skb_queue_purge(struct sk_buff_head* l) { struct sk_buff* s; while ((s = __skb_dequeue(l))) kfree_skb(s); }
#define skb_queue_purge __skb_queue_purge
#define skb_queue_purge_reason(l, r) __skb_queue_purge(l)
static inline void skb_queue_splice_init(struct sk_buff_head* list, struct sk_buff_head* head) {
    struct sk_buff* s; while ((s = __skb_dequeue_tail(list))) __skb_queue_head(head, s);
}
static inline void skb_queue_splice_tail_init(struct sk_buff_head* list, struct sk_buff_head* head) {
    struct sk_buff* s; while ((s = __skb_dequeue(list))) __skb_queue_tail(head, s);
}
#define skb_queue_splice_tail skb_queue_splice_tail_init
#define skb_queue_splice skb_queue_splice_init
#define __skb_queue_splice_tail_init skb_queue_splice_tail_init
static inline void skb_queue_splice_tail_noinit_lkpi(struct sk_buff_head* a, struct sk_buff_head* b) { skb_queue_splice_tail_init(a, b); }
#define skb_list_del_init(skb) do { __list_del_entry(&(skb)->list); (skb)->next = NULL; } while (0)
static inline u32 skb_get_hash_raw(const struct sk_buff* skb) { return skb->hash; }
__wsum csum_partial(const void* buff, int len, __wsum sum);
__sum16 ip_compute_csum(const void* buff, int len);
static inline __sum16 csum_fold(__wsum csum) { u32 sum = (u32)csum; sum = (sum & 0xffff) + (sum >> 16); sum = (sum & 0xffff) + (sum >> 16); return (__sum16)~sum; }
static inline __sum16 csum_tcpudp_magic(__be32 saddr, __be32 daddr, u32 len, u8 proto, __wsum sum) {
    u64 s = (u64)(u32)sum + (u32)saddr + (u32)daddr + ((u32)__builtin_bswap16((u16)len) << 0) +
            ((u32)proto << 8);
    s = (s & 0xffffffffu) + (s >> 32);
    s = (s & 0xffffffffu) + (s >> 32);
    return csum_fold((__wsum)(u32)s);
}
static inline __wsum csum_tcpudp_nofold(__be32 saddr, __be32 daddr, u32 len, u8 proto, __wsum sum) {
    u64 s = (u64)(u32)sum + (u32)saddr + (u32)daddr + __builtin_bswap16((u16)len) + ((u32)proto << 8);
    s = (s & 0xffffffffu) + (s >> 32);
    s = (s & 0xffffffffu) + (s >> 32);
    return (__wsum)(u32)s;
}

static inline __wsum lkpi_csum_add(__wsum a, __wsum b) {
    u32 r = (u32)a + (u32)b;
    return (__wsum)(r + (r < (u32)a));
}
#define lkpi_csum_unfold(s) ((__wsum)(u32)(u16)(s))
static inline void csum_replace_by_diff(__sum16* sum, __wsum diff) {
    *sum = csum_fold(lkpi_csum_add(diff, (__wsum)~(u32)lkpi_csum_unfold(*sum)));
}
#define skb_checksum_start(skb) ((skb)->head + (skb)->csum_start)
#define skb_csum_is_sctp(skb) ((skb)->csum_not_inet)
/* the stack sends no encapsulated frames: the inner headers are the outer ones */
#define skb_inner_network_header(skb) skb_network_header(skb)
#define eth_p_mpls(type) ((type) == htons(0x8847) || (type) == htons(0x8848))

/* ---- net_device ---------------------------------------------------------- */
typedef u64 netdev_features_t;
#define NETIF_F_SG ((netdev_features_t)1 << 0)
#define NETIF_F_IP_CSUM ((netdev_features_t)1 << 1)
#define NETIF_F_HW_CSUM ((netdev_features_t)1 << 3)
#define NETIF_F_IPV6_CSUM ((netdev_features_t)1 << 4)
#define NETIF_F_HIGHDMA ((netdev_features_t)1 << 5)
#define NETIF_F_FRAGLIST ((netdev_features_t)1 << 6)
#define NETIF_F_HW_VLAN_CTAG_TX ((netdev_features_t)1 << 7)
#define NETIF_F_HW_VLAN_CTAG_RX ((netdev_features_t)1 << 8)
#define NETIF_F_HW_VLAN_CTAG_FILTER ((netdev_features_t)1 << 9)
#define NETIF_F_VLAN_CHALLENGED ((netdev_features_t)1 << 10)
#define NETIF_F_GSO ((netdev_features_t)1 << 11)
#define NETIF_F_LLTX ((netdev_features_t)1 << 12)
#define NETIF_F_GRO ((netdev_features_t)1 << 14)
#define NETIF_F_LRO ((netdev_features_t)1 << 15)
#define NETIF_F_TSO ((netdev_features_t)1 << 16)
#define NETIF_F_TSO6 ((netdev_features_t)1 << 20)
#define NETIF_F_RXCSUM ((netdev_features_t)1 << 32)
#define NETIF_F_NOCACHE_COPY ((netdev_features_t)1 << 33)
#define NETIF_F_LOOPBACK ((netdev_features_t)1 << 34)
#define NETIF_F_RXFCS ((netdev_features_t)1 << 35)
#define NETIF_F_RXALL ((netdev_features_t)1 << 36)
#define NETIF_F_HW_VLAN_STAG_TX ((netdev_features_t)1 << 37)
#define NETIF_F_HW_VLAN_STAG_RX ((netdev_features_t)1 << 38)
#define NETIF_F_RXHASH ((netdev_features_t)1 << 39)
#define NETIF_F_ALL_TSO (NETIF_F_TSO | NETIF_F_TSO6)
#define NETIF_F_CSUM_MASK (NETIF_F_IP_CSUM | NETIF_F_IPV6_CSUM | NETIF_F_HW_CSUM)
#define NETIF_F_GSO_SOFTWARE NETIF_F_ALL_TSO
#define NETIF_F_GSO_MASK (NETIF_F_ALL_TSO | NETIF_F_GSO)
#define NETIF_F_TSO_ECN 0
#define NETIF_F_TSO_MANGLEID 0
#define NETIF_F_GSO_UDP_L4 0
#define NETIF_F_HW_TC 0
#define NETIF_F_NETNS_LOCAL 0
#define NETIF_F_GRO_HW 0
#define NETIF_F_NTUPLE ((netdev_features_t)1 << 40)
#define NETIF_F_GSO_PARTIAL 0
#define NETIF_F_HW_L2FW_DOFFLOAD 0
#define NETIF_F_GSO_UDP_TUNNEL 0
#define NETIF_F_GSO_UDP_TUNNEL_CSUM 0
#define NETIF_F_GSO_GRE 0
#define NETIF_F_GSO_GRE_CSUM 0
#define NETIF_F_GSO_IPXIP4 0
#define NETIF_F_GSO_IPXIP6 0
#define NETIF_F_SCTP_CRC 0
#define NETIF_F_FSO 0
#define NETIF_F_FCOE_CRC 0
#define NETIF_F_FCOE_MTU 0
#define NETIF_F_HW_ESP 0
#define NETIF_F_HW_ESP_TX_CSUM 0
#define NETIF_F_GSO_ESP 0
#define IFF_TX_SKB_SHARING (1 << 16)
#define IFF_LIVE_ADDR_CHANGE (1 << 20)
#define IFF_UNICAST_FLT (1 << 9)
#define IFF_NO_QUEUE (1 << 21)
#define IFF_DONT_BRIDGE (1 << 0)
#define IFF_SUPP_NOFCS (1 << 19)
enum netdev_tx { __NETDEV_TX_MIN = INT_MIN, NETDEV_TX_OK = 0x00, NETDEV_TX_BUSY = 0x10 };
typedef enum netdev_tx netdev_tx_t;
enum { __LINK_STATE_START, __LINK_STATE_PRESENT, __LINK_STATE_NOCARRIER, __LINK_STATE_LINKWATCH_PENDING,
       __LINK_STATE_DORMANT, __LINK_STATE_TESTING };
enum netdev_state_t_lkpi { __QUEUE_STATE_DRV_XOFF = 0 };
enum netdev_reg_state { NETREG_UNINITIALIZED = 0, NETREG_REGISTERED, NETREG_UNREGISTERING, NETREG_UNREGISTERED,
                        NETREG_RELEASED, NETREG_DUMMY };
#define NET_NAME_UNKNOWN 0
#define NET_NAME_ENUM 1
#define NET_NAME_PREDICTABLE 2
#define NET_NAME_USER 3
#define NET_NAME_RENAMED 4
struct net_device_stats {
    unsigned long rx_packets, tx_packets, rx_bytes, tx_bytes, rx_errors, tx_errors, rx_dropped, tx_dropped,
        multicast, collisions, rx_length_errors, rx_over_errors, rx_crc_errors, rx_frame_errors, rx_fifo_errors,
        rx_missed_errors, tx_aborted_errors, tx_carrier_errors, tx_fifo_errors, tx_heartbeat_errors,
        tx_window_errors, rx_compressed, tx_compressed;
};
struct pcpu_sw_netstats { u64_stats_t rx_packets, rx_bytes, tx_packets, tx_bytes; struct u64_stats_sync syncp; };
struct pcpu_lstats { u64_stats_t packets, bytes; struct u64_stats_sync syncp; };
struct netdev_hw_addr {
    struct list_head list;
    unsigned char addr[MAX_ADDR_LEN];
    unsigned char type;
    bool global_use;
    int sync_cnt;
    int refcount;
};
struct netdev_hw_addr_list { struct list_head list; int count; };
#define netdev_hw_addr_list_count(l) ((l)->count)
#define netdev_hw_addr_list_empty(l) ((l)->count == 0)
#define netdev_hw_addr_list_for_each(ha, l) list_for_each_entry(ha, &(l)->list, list)
#define netdev_mc_count(dev) netdev_hw_addr_list_count(&(dev)->mc)
#define netdev_mc_empty(dev) netdev_hw_addr_list_empty(&(dev)->mc)
#define netdev_for_each_mc_addr(ha, dev) netdev_hw_addr_list_for_each(ha, &(dev)->mc)
#define netdev_uc_count(dev) netdev_hw_addr_list_count(&(dev)->uc)
#define netdev_uc_empty(dev) netdev_hw_addr_list_empty(&(dev)->uc)
#define netdev_for_each_uc_addr(ha, dev) netdev_hw_addr_list_for_each(ha, &(dev)->uc)
#define netif_addr_lock_bh(d) do { } while (0)
#define netif_addr_unlock_bh(d) do { } while (0)
#define netif_addr_lock(d) do { } while (0)
#define netif_addr_unlock(d) do { } while (0)

struct napi_struct {
    struct list_head poll_list;
    unsigned long state;
    int weight;
    int (*poll)(struct napi_struct* napi, int budget);
    struct net_device* dev;
    struct list_head dev_list;
    bool scheduled;
    bool enabled;
    unsigned int napi_id;
};
#define NAPI_POLL_WEIGHT 64
#define NAPI_STATE_SCHED 0
#define NAPI_STATE_DISABLE 2
enum gro_result { GRO_MERGED, GRO_MERGED_FREE, GRO_HELD, GRO_NORMAL, GRO_CONSUMED };
typedef enum gro_result gro_result_t;

struct netdev_queue { struct net_device* dev; unsigned long state; unsigned long trans_start; };
struct header_ops;
struct ethtool_ops;
struct net_device_ops;
struct wireless_dev;
struct net_device_path_ctx;
struct net_device_path;
struct ndmsg;
struct nlattr;
struct nlmsghdr;
struct ifla_vf_stats {
    u64 rx_packets;
    u64 tx_packets;
    u64 rx_bytes;
    u64 tx_bytes;
    u64 broadcast;
    u64 multicast;
    u64 rx_dropped;
    u64 tx_dropped;
};
struct ifla_vf_info {
    u32 vf;
    u8 mac[32];
    u32 vlan;
    u32 qos;
    u32 spoofchk;
    u32 linkstate;
    u32 min_tx_rate;
    u32 max_tx_rate;
    u32 rss_query_en;
    u32 trusted;
    __be16 vlan_proto;
};
struct netdev_bpf;
struct xdp_frame;
struct neigh_parms;
struct rtnl_link_ops;
struct device_type;
struct net_device {
    char name[IFNAMSIZ];
    struct phy_device* phydev;   /* phylib */
    struct sfp_bus* sfp_bus;
    struct phy_link_topology* link_topo;
    struct ethtool_netdev_state* ethtool;   /* allocated with the device */
    bool netns_immutable;
    struct netdev_hw_addr_list uc;
    struct netdev_hw_addr_list mc;
    struct netdev_hw_addr_list dev_addrs;
    unsigned long mem_end, mem_start, base_addr;
    unsigned long state;
    struct list_head dev_list;
    struct list_head napi_list;
    netdev_features_t features, hw_features, wanted_features, vlan_features, hw_enc_features, mpls_features,
        gso_partial_features;
    int ifindex;
    struct net_device_stats stats;
    atomic_long_t rx_dropped, tx_dropped;
    const struct net_device_ops* netdev_ops;
    const struct ethtool_ops* ethtool_ops;
    const struct header_ops* header_ops;
    const struct rtnl_link_ops* rtnl_link_ops;
    unsigned int flags;
    unsigned long long priv_flags;
    unsigned short gflags;
    unsigned short padded;
    unsigned char operstate;
    unsigned char link_mode;
    unsigned char if_port;
    unsigned char dma;
    unsigned int mtu, min_mtu, max_mtu;
    unsigned short type;
    unsigned short hard_header_len;
    unsigned char min_header_len;
    unsigned char name_assign_type;
    unsigned short needed_headroom, needed_tailroom;
    unsigned char perm_addr[MAX_ADDR_LEN];
    unsigned char addr_assign_type;
    unsigned char addr_len;
    unsigned short dev_id, dev_port;
    int irq;
    const unsigned char* dev_addr;
    unsigned char broadcast[MAX_ADDR_LEN];
    struct wireless_dev* ieee80211_ptr;
    void* ml_priv;
    struct netdev_queue* _tx;
    unsigned int num_tx_queues, real_num_tx_queues, num_rx_queues, real_num_rx_queues;
    unsigned int tx_queue_len;
    int watchdog_timeo;
    struct timer_list watchdog_timer;
    unsigned int gso_max_size, gso_max_segs, tso_max_size, tso_max_segs;
    u8 reg_state;
    bool dismantle;
    bool needs_free_netdev;
    bool lltx;
    void (*priv_destructor)(struct net_device* dev);
    struct pcpu_sw_netstats* tstats;
    struct pcpu_lstats* lstats;
    struct device dev;
    const struct device_type* lkpi_devtype;
    struct net* nd_net;
    int group;
    unsigned int pcpu_stat_type;
    /* the glue's */
    const struct attribute_group* sysfs_groups[4];
    const struct udp_tunnel_nic_info* udp_tunnel_nic_info;   /* kept; no tunnels are offered */
    u32 xdp_features;   /* xdp_features_t: what a driver could do with XDP; nothing asks */   /* no sysfs: kept, never shown */
    struct sk_buff_head lkpi_rxq;
    struct sk_buff_head lkpi_txq;   /* frames waiting while the driver's queue is stopped (Linux's qdisc) */
    unsigned long lkpi_tx_stopped;
    bool lkpi_registered;
    bool lkpi_open_deferred;   /* registered during a probe: opened once it returns */
    void* lkpi_glue;
    unsigned char lkpi_dev_addr[MAX_ADDR_LEN];
    size_t lkpi_priv_size;
    u8 lkpi_priv[] __aligned(NETDEV_ALIGN);
};
#define NETDEV_PCPU_STAT_NONE 0
#define NETDEV_PCPU_STAT_LSTATS 1
#define NETDEV_PCPU_STAT_TSTATS 2
#define NETDEV_PCPU_STAT_DSTATS 3
#define to_net_dev(d) container_of(d, struct net_device, dev)
#define SET_NETDEV_DEV(net, pdev) ((net)->dev.parent = (pdev))
#define SET_NETDEV_DEVTYPE(net, devtype) ((net)->lkpi_devtype = (devtype))
#define dev_net(d) ((struct net*)NULL)
#define dev_net_set(d, n) do { } while (0)
#define netdev_name(d) ((d)->name)
static inline void* netdev_priv(const struct net_device* dev) { return (void*)dev->lkpi_priv; }
struct net_device* alloc_netdev_mqs(int sizeof_priv, const char* name, unsigned char name_assign_type,
                                    void (*setup)(struct net_device*), unsigned int txqs, unsigned int rxqs);
#define alloc_netdev(sizeof_priv, name, name_assign_type, setup) \
    alloc_netdev_mqs(sizeof_priv, name, name_assign_type, setup, 1, 1)
#define alloc_netdev_mq(sizeof_priv, name, name_assign_type, setup, count) \
    alloc_netdev_mqs(sizeof_priv, name, name_assign_type, setup, count, count)
struct net_device* alloc_etherdev_mqs(int sizeof_priv, unsigned int txqs, unsigned int rxqs);
#define alloc_etherdev(sizeof_priv) alloc_etherdev_mqs(sizeof_priv, 1, 1)
#define alloc_etherdev_mq(sizeof_priv, count) alloc_etherdev_mqs(sizeof_priv, count, count)
#define devm_alloc_etherdev(dev, sizeof_priv) alloc_etherdev(sizeof_priv)
#define devm_alloc_etherdev_mqs(dev, sizeof_priv, t, r) alloc_etherdev_mqs(sizeof_priv, t, r)
void ether_setup(struct net_device* dev);
void free_netdev(struct net_device* dev);
int register_netdev(struct net_device* dev);
/* Probes in progress: an Ethernet device registered meanwhile is opened only
 * when the probe returns (lkpi_open_deferred_netdevs), since drivers finish
 * setting up after register_netdev (e100 makes its DMA pool then). */
extern int lkpi_probe_depth;
void lkpi_open_deferred_netdevs(void);
int register_netdevice(struct net_device* dev);
#define devm_register_netdev(d, n) register_netdev(n)
void unregister_netdev(struct net_device* dev);
void unregister_netdevice_queue(struct net_device* dev, struct list_head* head);
#define unregister_netdevice(dev) unregister_netdevice_queue(dev, NULL)
#define unregister_netdevice_many(h) do { } while (0)
int dev_open(struct net_device* dev, struct netlink_ext_ack* extack);
/* The layer's own: give a device to the kernel's IPv4 stack (once; Ethernet at
 * registration, Wi-Fi at its first open), and the module's say on which. */
int lkpi_kernel_register(struct net_device* dev);
/* src/netif.c: interface ioctls and rtnetlink for the module's devices. */
void lkpi_netif_register(void);
void lkpi_rtnl_event(unsigned long event, struct net_device* dev);
extern bool (*lkpi_kernel_stack_filter)(struct net_device* dev);
void dev_close(struct net_device* dev);

/* ---- netdevice notifiers --------------------------------------------------- */
enum netdev_cmd {
    NETDEV_UP = 1, NETDEV_DOWN, NETDEV_REBOOT, NETDEV_CHANGE, NETDEV_REGISTER, NETDEV_UNREGISTER,
    NETDEV_CHANGEMTU, NETDEV_CHANGEADDR, NETDEV_PRE_CHANGEADDR, NETDEV_GOING_DOWN, NETDEV_CHANGENAME,
    NETDEV_FEAT_CHANGE, NETDEV_BONDING_FAILOVER, NETDEV_PRE_UP, NETDEV_PRE_TYPE_CHANGE,
    NETDEV_POST_TYPE_CHANGE, NETDEV_POST_INIT, NETDEV_PRE_UNINIT, NETDEV_RELEASE, NETDEV_NOTIFY_PEERS,
    NETDEV_JOIN, NETDEV_CHANGEUPPER, NETDEV_RESEND_IGMP, NETDEV_PRECHANGEMTU, NETDEV_CHANGEINFODATA,
    NETDEV_BONDING_INFO, NETDEV_PRECHANGEUPPER, NETDEV_CHANGELOWERSTATE, NETDEV_UDP_TUNNEL_PUSH_INFO,
    NETDEV_UDP_TUNNEL_DROP_INFO, NETDEV_CHANGE_TX_QUEUE_LEN, NETDEV_CVLAN_FILTER_PUSH_INFO,
    NETDEV_CVLAN_FILTER_DROP_INFO, NETDEV_SVLAN_FILTER_PUSH_INFO, NETDEV_SVLAN_FILTER_DROP_INFO,
    NETDEV_OFFLOAD_XSTATS_ENABLE, NETDEV_OFFLOAD_XSTATS_DISABLE, NETDEV_OFFLOAD_XSTATS_REPORT_USED,
    NETDEV_OFFLOAD_XSTATS_REPORT_DELTA, NETDEV_XDP_FEAT_CHANGE,
};
struct netdev_notifier_info { struct net_device* dev; struct netlink_ext_ack* extack; };
struct netdev_notifier_change_info { struct netdev_notifier_info info; unsigned int flags_changed; };
static inline struct net_device* netdev_notifier_info_to_dev(const struct netdev_notifier_info* info) { return info->dev; }
static inline struct netlink_ext_ack* netdev_notifier_info_to_extack(const struct netdev_notifier_info* info) { return info->extack; }
int register_netdevice_notifier(struct notifier_block* nb);
int unregister_netdevice_notifier(struct notifier_block* nb);
#define register_netdevice_notifier_net(net, nb) register_netdevice_notifier(nb)
#define unregister_netdevice_notifier_net(net, nb) unregister_netdevice_notifier(nb)
int call_netdevice_notifiers(unsigned long val, struct net_device* dev);
int dev_change_flags(struct net_device* dev, unsigned int flags, struct netlink_ext_ack* extack);
static inline bool netif_is_bridge_port(const struct net_device* dev) { (void)dev; return false; }
static inline bool netif_is_bridge_master(const struct net_device* dev) { (void)dev; return false; }
static inline bool netif_is_macvlan(const struct net_device* dev) { (void)dev; return false; }
static inline void wireless_nlevent_flush(void) { }

/* ---- pages: a struct page* is the page's own address ------------------------ */
#define page_address(p) ((void*)(p))
#define virt_to_page(v) ((struct page*)(((unsigned long)(v)) & ~(PAGE_SIZE - 1)))
#define virt_to_head_page(v) ((struct page*)(v))
#define get_page(p) ((void)(p))
#define put_page(p) ((void)(p))
#define page_ref_count(p) 1
/* 1 is the truth here: a frame whose skb holds page fragments is copied out
 * when the driver passes it up (deliver in net.c), so its pages are free
 * again before the driver asks (r8152 reuses its receive buffer then) */
#define page_count(p) 1
#define page_ref_inc(p) ((void)(p))
#define dev_page_is_reusable(p) true
/* a page a driver kept a reference bias on: freed (its order from the layer's record) */
unsigned int lkpi_page_order(const void* addr);
#define __page_frag_cache_drain(p, count) free_pages((unsigned long)page_address(p), lkpi_page_order(page_address(p)))
#define macvlan_count_rx(vlan, len, success, multicast) do { (void)(vlan); } while (0)
#define macvlan_accel_priv(dev) ((void*)NULL)
#define macvlan_supports_dest_filter(dev) ((void)(dev), false)
#define ndo_dflt_fdb_add(ndm, tb, dev, addr, vid, flags) ((void)(dev), -EOPNOTSUPP)
#define netif_is_multiqueue(dev) ((dev)->num_tx_queues > 1)
/* upper devices (bonds, bridges, macvlans): none */
struct netdev_nested_priv { unsigned char flags; void* data; };
#define netdev_walk_all_upper_dev_rcu(dev, fn, priv) ((void)(dev), 0)
/* subordinate channels (macvlan offload): never bound */
#define netdev_bind_sb_channel_queue(dev, sb, tc, count, offset) ((void)(dev), 0)
#define netdev_unbind_sb_channel(dev, sb) do { (void)(dev); } while (0)
#define netdev_set_sb_channel(dev, channel) ((void)(dev), 0)
/* secondary unicast addresses: never any (no macvlan, no bridge) */
#define __dev_uc_sync(dev, sync, unsync) ((void)(dev), 0)
#define __dev_uc_unsync(dev, unsync) do { (void)(dev); } while (0)
#define page_ref_add(p, n) ((void)(p), (void)(n))
#define page_ref_sub(p, n) ((void)(p), (void)(n))
#define page_to_virt(p) page_address(p)
#define page_is_pfmemalloc(p) false
#define dev_alloc_pages(order) alloc_pages(GFP_ATOMIC, order)
#define dev_alloc_page() dev_alloc_pages(0)
static inline void skb_frag_fill_page_desc(skb_frag_t* f, struct page* page, int off, int size) {
    f->netmem = page; f->offset = off; f->len = size;
}
#define net_prefetch(p) do { (void)(p); } while (0)
#define net_prefetchw(p) do { (void)(p); } while (0)
#define skb_metadata_set(skb, len) do { (void)(skb); (void)(len); } while (0)
#define __skb_incr_checksum_unnecessary(skb) ((skb)->ip_summed = CHECKSUM_UNNECESSARY)
/* the length of the headers to copy into the head of a paged frame: the
 * Ethernet header and, for IPv4/IPv6, the network and TCP/UDP headers */
static inline u32 eth_get_headlen(const struct net_device* dev, const void* data, u32 len) {
    (void)dev;
    const u8* p = (const u8*)data;
    if (len < ETH_HLEN) return len;
    u16 proto = (u16)(p[12] << 8 | p[13]);
    u32 off = ETH_HLEN;
    if (proto == 0x8100 && len >= off + 4) { proto = (u16)(p[16] << 8 | p[17]); off += 4; }
    u8 l4 = 0;
    if (proto == 0x0800 && len >= off + 20) {
        l4 = p[off + 9];
        off += (p[off] & 15) * 4;
    } else if (proto == 0x86dd && len >= off + 40) {
        l4 = p[off + 6];
        off += 40;
    } else {
        return min_t(u32, off, len);
    }
    if (l4 == 6 && len >= off + 20) off += (p[off + 12] >> 4) * 4;
    else if (l4 == 17) off += 8;
    return min_t(u32, off, len);
}
/* traffic classes (mqprio): none are configured */
#define netdev_set_num_tc(dev, n) ((void)(dev), (void)(n), 0)
#define netdev_set_tc_queue(dev, tc, count, offset) ((void)(dev), 0)
#define netdev_reset_tc(dev) do { (void)(dev); } while (0)
#define netdev_get_prio_tc_map(dev, prio) ((void)(dev), (void)(prio), 0)
#define netdev_get_num_tc(dev) ((void)(dev), 0)
#define netdev_set_prio_tc_map(dev, prio, tc) ((void)(dev), 0)
#define skb_frag_page(f) ((f)->netmem)
#define skb_frag_size(f) ((f)->len)
#define skb_frag_off(f) ((f)->offset)
#define skb_frag_address(f) ((void*)((char*)page_address(skb_frag_page(f)) + skb_frag_off(f)))
#define skb_frag_size_sub(f, d) ((f)->len -= (d))
#define skb_frag_size_set(f, s) ((f)->len = (s))
#define __skb_frag_unref(f, recycle) put_page(skb_frag_page(f))
#define skb_clear_hash(skb) ((skb)->hash = 0)
#define skb_copy_hash(to, from) ((to)->hash = (from)->hash)
#define __vlan_hwaccel_copy_tag(to, from) \
    do { (to)->vlan_proto = (from)->vlan_proto; (to)->vlan_tci = (from)->vlan_tci; } while (0)
#define skb_frag_off_add(f, d) ((f)->offset += (d))
#define skb_has_frag_list(skb) (skb_shinfo(skb)->frag_list != NULL)
static inline void skb_add_rx_frag(struct sk_buff* skb, int i, struct page* page, int off, int size, unsigned int truesize) {
    skb_frag_t* f = &skb_shinfo(skb)->frags[i];
    f->netmem = page; f->offset = off; f->len = size;
    skb_shinfo(skb)->nr_frags = i + 1;
    skb->len += size; skb->data_len += size; skb->truesize += truesize;
}
static inline void skb_postpull_rcsum(struct sk_buff* skb, const void* start, unsigned int len) { (void)skb; (void)start; (void)len; }
int dev_alloc_name(struct net_device* dev, const char* name);
#define dev_set_mtu(d, m) 0
#define dev_hold(d) do { } while (0)
#define dev_put(d) do { } while (0)
#define netdev_hold(d, t, g) do { } while (0)
#define netdev_put(d, t) do { } while (0)
struct net_device* __dev_get_by_index(struct net* net, int ifindex);
struct net_device* __dev_get_by_name(struct net* net, const char* name);
#define dev_get_by_index(n, i) __dev_get_by_index(n, i)
#define dev_get_by_name(n, s) __dev_get_by_name(n, s)
#define dev_get_by_index_rcu(n, i) __dev_get_by_index(n, i)
#define dev_get_by_name_rcu(n, s) __dev_get_by_name(n, s)
static inline int dev_change_net_namespace(struct net_device* dev, struct net* net, const char* pat) {
    (void)dev; (void)net; (void)pat; return -EOPNOTSUPP; }
struct socket;
static inline void sock_release(struct socket* sock) { (void)sock; }
#define netdev_set_default_ethtool_ops(d, o) do { if (!(d)->ethtool_ops) (d)->ethtool_ops = (o); } while (0)
#define netif_set_tso_max_size(d, s) ((d)->tso_max_size = (s))
#define netif_set_tso_max_segs(d, s) ((d)->tso_max_segs = (s))
#define netif_set_gso_max_size(d, s) ((d)->gso_max_size = (s))
#define netif_set_real_num_tx_queues(d, n) ((d)->real_num_tx_queues = (n), 0)
#define netif_set_real_num_rx_queues(d, n) ((d)->real_num_rx_queues = (n), 0)
#define netif_inherit_tso_max(t, f) do { } while (0)
#define netdev_update_features(d) do { } while (0)
#define netdev_change_features(d) do { } while (0)
#define netdev_features_change(d) do { } while (0)
#define netdev_state_change(d) do { } while (0)
#define netif_keep_dst(d) do { } while (0)
#define netif_set_xps_queue(d, m, i) 0
#define netif_get_num_default_rss_queues() 1
#define netdev_rss_key_fill(k, l) get_random_bytes(k, l)
#define netdev_lockdep_set_classes(d) do { } while (0)
#define netdev_txq_bql_enqueue_prefetchw(q) do { } while (0)
#define netdev_tx_sent_queue(q, b) do { } while (0)
/* whether to ring the doorbell now: always unless more frames follow */
#define __netdev_tx_sent_queue(q, b, more) ((void)(q), !(more))
#define dev_set_threaded(dev, on) 0
#define netdev_tx_completed_queue(q, p, b) do { } while (0)
#define netdev_tx_reset_queue(q) do { } while (0)
#define netdev_sent_queue(d, b) do { } while (0)
#define netdev_completed_queue(d, p, b) do { } while (0)
#define netdev_reset_queue(d) do { } while (0)
/* When the last frame went out, per queue (the tx watchdog's and tulip's). */
#define netif_trans_update(d) (netdev_get_tx_queue((d), 0)->trans_start = jiffies)
#define txq_trans_cond_update(q) ((q)->trans_start = jiffies)
#define txq_trans_update(q) ((q)->trans_start = jiffies)
#define netif_tx_lock(d) do { } while (0)
#define netif_tx_unlock(d) do { } while (0)
#define netif_tx_lock_bh(d) do { } while (0)
#define netif_tx_unlock_bh(d) do { } while (0)
#define __netif_tx_lock(q, c) do { } while (0)
#define __netif_tx_unlock(q) do { } while (0)
#define __netif_tx_lock_bh(q) do { } while (0)
#define __netif_tx_unlock_bh(q) do { } while (0)
#define netif_tx_disable(d) netif_tx_stop_all_queues(d)
#define netif_device_present(d) true
#define netif_device_detach(d) netif_tx_stop_all_queues(d)
#define netif_device_attach(d) netif_tx_wake_all_queues(d)
#define netif_is_rxfh_configured(d) false
#define netif_msg_init(debug, def) ((debug) < 0 || (debug) >= 32 ? (def) : (1 << (debug)) - 1)
#define netif_napi_set_irq(n, i) do { } while (0)
#define netif_queue_set_napi(d, i, t, n) do { } while (0)
#define dev_addr_mod(d, off, a, l) memcpy((void*)((d)->dev_addr + (off)), a, l)
#define dev_addr_set(d, a) memcpy((void*)(d)->dev_addr, a, (d)->addr_len)
#define __dev_addr_set(d, a, l) memcpy((void*)(d)->dev_addr, a, l)
#define dev_addr_add(d, a, t) 0
#define dev_addr_del(d, a, t) 0
static inline bool netif_running(const struct net_device* dev) { return test_bit(__LINK_STATE_START, &dev->state); }
static inline bool netif_carrier_ok(const struct net_device* dev) { return !test_bit(__LINK_STATE_NOCARRIER, &dev->state); }
void netif_carrier_on(struct net_device* dev);
void netif_carrier_off(struct net_device* dev);
#define netif_carrier_event(d) do { } while (0)
#define netif_dormant_on(d) set_bit(__LINK_STATE_DORMANT, &(d)->state)
#define netif_dormant_off(d) clear_bit(__LINK_STATE_DORMANT, &(d)->state)
#define netif_dormant(d) test_bit(__LINK_STATE_DORMANT, &(d)->state)
#define netif_testing_on(d) set_bit(__LINK_STATE_TESTING, &(d)->state)
#define netif_testing_off(d) clear_bit(__LINK_STATE_TESTING, &(d)->state)
#define netif_testing(d) test_bit(__LINK_STATE_TESTING, &(d)->state)
/* hardware time stamping (phylib's SIOCSHWTSTAMP path) */
enum hwtstamp_source { HWTSTAMP_SOURCE_NETDEV, HWTSTAMP_SOURCE_PHYLIB };
struct kernel_hwtstamp_config {
    int flags;
    int tx_type;
    int rx_filter;
    struct ifreq* ifr;
    bool copied_to_user;
    enum hwtstamp_source source;
};
struct hwtstamp_config;
#define hwtstamp_config_to_kernel(k, c) do { (k)->flags = (c)->flags; (k)->tx_type = (c)->tx_type; (k)->rx_filter = (c)->rx_filter; } while (0)
#define hwtstamp_config_from_kernel(c, k) do { (c)->flags = (k)->flags; (c)->tx_type = (k)->tx_type; (c)->rx_filter = (k)->rx_filter; } while (0)
#define netif_oper_up(d) (netif_running(d) && netif_carrier_ok(d))
static inline void netif_start_queue(struct net_device* dev) { dev->lkpi_tx_stopped = 0; }
static inline void netif_stop_queue(struct net_device* dev) { dev->lkpi_tx_stopped = ~0UL; }
void netif_wake_queue(struct net_device* dev);
static inline bool netif_queue_stopped(const struct net_device* dev) { return dev->lkpi_tx_stopped & 1; }
#define netif_tx_start_all_queues netif_start_queue
#define netif_tx_stop_all_queues netif_stop_queue
#define netif_tx_wake_all_queues netif_wake_queue
#define netif_tx_schedule_all(d) do { } while (0)
static inline struct netdev_queue* netdev_get_tx_queue(const struct net_device* dev, unsigned int index) {
    return &dev->_tx[index < dev->num_tx_queues ? index : 0];
}
static inline unsigned long dev_trans_start(struct net_device* dev) {
    unsigned long last = 0;
    for (unsigned i = 0; i < (dev->num_tx_queues ? dev->num_tx_queues : 1); i++) {
        unsigned long t = netdev_get_tx_queue(dev, i)->trans_start;
        if (t && (!last || (long)(t - last) > 0)) last = t;
    }
    return last;
}
#define skb_get_tx_queue(dev, skb) netdev_get_tx_queue(dev, skb_get_queue_mapping(skb))
static inline void netif_tx_stop_queue(struct netdev_queue* q) { set_bit(__QUEUE_STATE_DRV_XOFF, &q->state); q->dev->lkpi_tx_stopped |= 1; }
static inline void netif_tx_start_queue(struct netdev_queue* q) { clear_bit(__QUEUE_STATE_DRV_XOFF, &q->state); q->dev->lkpi_tx_stopped = 0; }
static inline void netif_tx_wake_queue(struct netdev_queue* q) { netif_tx_start_queue(q); netif_wake_queue(q->dev); }
static inline bool netif_tx_queue_stopped(const struct netdev_queue* q) { return test_bit(__QUEUE_STATE_DRV_XOFF, &q->state); }
#define netif_xmit_stopped netif_tx_queue_stopped
#define netif_stop_subqueue(d, i) netif_tx_stop_queue(netdev_get_tx_queue(d, i))
#define netif_start_subqueue(d, i) netif_tx_start_queue(netdev_get_tx_queue(d, i))
#define netif_wake_subqueue(d, i) netif_tx_wake_queue(netdev_get_tx_queue(d, i))
#define __netif_subqueue_stopped(d, i) netif_tx_queue_stopped(netdev_get_tx_queue(d, i))
#define netif_subqueue_stopped(d, skb) __netif_subqueue_stopped(d, skb_get_queue_mapping(skb))
#define netif_txq_try_stop(txq, get_desc, start_thrs) ({ netif_tx_stop_queue(txq); 0; })
#define netif_txq_maybe_stop(txq, get_desc, stop_thrs, start_thrs) ((get_desc) >= (stop_thrs) ? -1 : 0)
#define netif_subqueue_maybe_stop(dev, idx, get_desc, stop_thrs, start_thrs) ((get_desc) >= (stop_thrs) ? -1 : (netif_stop_subqueue(dev, idx), 0))
#define netif_subqueue_completed_wake(dev, idx, pkts, bytes, get_desc, start_thrs) \
    ({ if ((get_desc) >= (start_thrs)) netif_wake_subqueue(dev, idx); 1; })
/* stop the queue; start it again at once if the ring has room meanwhile */
#define netif_subqueue_try_stop(dev, idx, get_desc, start_thrs) \
    ({ netif_stop_subqueue(dev, idx); (get_desc) >= (start_thrs) ? (netif_start_subqueue(dev, idx), -1) : 0; })
#define __netif_txq_completed_wake(txq, pkts, bytes, get_desc, start_thrs, down_cond) \
    ({ if ((get_desc) >= (start_thrs) && !(down_cond)) netif_tx_wake_queue(txq); 1; })
#define netif_txq_completed_wake(txq, pkts, bytes, get_desc, start_thrs, down_cond) \
    ({ if ((get_desc) >= (start_thrs)) netif_tx_wake_queue(txq); 1; })
int netif_rx(struct sk_buff* skb);
#define NET_RX_SUCCESS 0
#define NET_RX_DROP 1
#define netif_rx_ni netif_rx
#define netif_rx_any_context netif_rx
#define __netif_rx netif_rx
int netif_receive_skb(struct sk_buff* skb);
#define netif_receive_skb_core netif_receive_skb
static inline void netif_receive_skb_list(struct list_head* head) {
    struct sk_buff *skb, *next;
    list_for_each_entry_safe(skb, next, head, list) { skb_list_del_init(skb); netif_receive_skb(skb); }
}
gro_result_t napi_gro_receive(struct napi_struct* napi, struct sk_buff* skb);
#define napi_gro_flush(n, f) do { } while (0)
#define gro_normal_list(n) do { } while (0)
void netif_napi_add_weight(struct net_device* dev, struct napi_struct* napi, int (*poll)(struct napi_struct*, int), int weight);
#define netif_napi_add(dev, napi, poll) netif_napi_add_weight(dev, napi, poll, NAPI_POLL_WEIGHT)
#define netif_napi_add_tx(dev, napi, poll) netif_napi_add_weight(dev, napi, poll, NAPI_POLL_WEIGHT)
#define netif_napi_add_tx_weight netif_napi_add_weight
#define netif_napi_add_config(dev, napi, poll, idx) netif_napi_add_weight(dev, napi, poll, NAPI_POLL_WEIGHT)
void netif_napi_del(struct napi_struct* napi);
#define __netif_napi_del netif_napi_del
void napi_enable(struct napi_struct* n);
void napi_disable(struct napi_struct* n);
#define napi_synchronize(n) do { } while (0)
bool napi_schedule_prep(struct napi_struct* n);
void __napi_schedule(struct napi_struct* n);
#define __napi_schedule_irqoff __napi_schedule
static inline bool napi_schedule(struct napi_struct* n) { if (napi_schedule_prep(n)) { __napi_schedule(n); return true; } return false; }
#define napi_schedule_irqoff napi_schedule
bool napi_complete_done(struct napi_struct* n, int work_done);
static inline bool napi_complete(struct napi_struct* n) { return napi_complete_done(n, 0); }
#define napi_if_scheduled_mark_missed(n) false
#define napi_is_scheduled(n) ((n)->scheduled)
#define napi_get_frags(n) NULL
/* GRO over page fragments (e1000's jumbo frames): napi_get_frags never gives
 * an skb, so the drivers never get here with one. */
#define napi_gro_frags(n) GRO_CONSUMED
#define napi_free_frags(n) do { } while (0)
/* usbnet's per-CPU counters are dev->stats here (dev_sw_netstats_*_add) */
void dev_get_tstats64(struct net_device* dev, struct rtnl_link_stats64* s);
int dev_set_mac_address(struct net_device* dev, struct sockaddr* sa, struct netlink_ext_ack* extack);
#define dev_fetch_sw_netstats(s, t) do { } while (0)
#define dev_sw_netstats_rx_add(d, len) do { (d)->stats.rx_packets++; (d)->stats.rx_bytes += (len); } while (0)
#define dev_sw_netstats_tx_add(d, p, len) do { (d)->stats.tx_packets += (p); (d)->stats.tx_bytes += (len); } while (0)
#define dev_lstats_add(d, len) dev_sw_netstats_tx_add(d, 1, len)
#define dev_core_stats_rx_dropped_inc(d) ((d)->stats.rx_dropped++)
#define dev_core_stats_tx_dropped_inc(d) ((d)->stats.tx_dropped++)
#define netdev_alloc_pcpu_stats(type) ((type*)kzalloc(sizeof(type), GFP_KERNEL))
#define netdev_stats_to_stats64(s64, s) lkpi_netdev_stats_to_stats64(s64, s)
void lkpi_netdev_stats_to_stats64(struct rtnl_link_stats64* stats64, const struct net_device_stats* netdev_stats);
#define dev_get_stats(d, s) (s)
#define netdev_printk(level, dev, fmt, ...) printk(level "%s: " fmt, (dev)->name, ##__VA_ARGS__)
#define netdev_emerg(dev, fmt, ...) netdev_printk(KERN_EMERG, dev, fmt, ##__VA_ARGS__)
#define netdev_alert(dev, fmt, ...) netdev_printk(KERN_ALERT, dev, fmt, ##__VA_ARGS__)
#define netdev_crit(dev, fmt, ...) netdev_printk(KERN_CRIT, dev, fmt, ##__VA_ARGS__)
#define netdev_err(dev, fmt, ...) netdev_printk(KERN_ERR, dev, fmt, ##__VA_ARGS__)
#define netdev_warn(dev, fmt, ...) netdev_printk(KERN_WARNING, dev, fmt, ##__VA_ARGS__)
#define netdev_notice(dev, fmt, ...) netdev_printk(KERN_NOTICE, dev, fmt, ##__VA_ARGS__)
#define netdev_info(dev, fmt, ...) netdev_printk(KERN_INFO, dev, fmt, ##__VA_ARGS__)
#define netdev_dbg(dev, fmt, ...) ({ if (0) netdev_printk(KERN_DEBUG, dev, fmt, ##__VA_ARGS__); })
#define netdev_vdbg netdev_dbg
#define netdev_err_once netdev_err
#define netdev_warn_once netdev_warn
#define netdev_info_once netdev_info
#define netdev_WARN(dev, fmt, ...) WARN(1, fmt, ##__VA_ARGS__)
#define netdev_WARN_ONCE(dev, fmt, ...) WARN(1, fmt, ##__VA_ARGS__)
#define net_info_ratelimited_lkpi pr_info
#define NETIF_MSG_DRV 0x0001
#define NETIF_MSG_PROBE 0x0002
#define NETIF_MSG_LINK 0x0004
#define NETIF_MSG_TIMER 0x0008
#define NETIF_MSG_IFDOWN 0x0010
#define NETIF_MSG_IFUP 0x0020
#define NETIF_MSG_RX_ERR 0x0040
#define NETIF_MSG_TX_ERR 0x0080
#define NETIF_MSG_TX_QUEUED 0x0100
#define NETIF_MSG_INTR 0x0200
#define NETIF_MSG_TX_DONE 0x0400
#define NETIF_MSG_RX_STATUS 0x0800
#define NETIF_MSG_PKTDATA 0x1000
#define NETIF_MSG_HW 0x2000
#define NETIF_MSG_WOL 0x4000
#define netif_msg_drv(p) ((p)->msg_enable & NETIF_MSG_DRV)
#define netif_msg_probe(p) ((p)->msg_enable & NETIF_MSG_PROBE)
#define netif_msg_link(p) ((p)->msg_enable & NETIF_MSG_LINK)
#define netif_msg_timer(p) ((p)->msg_enable & NETIF_MSG_TIMER)
#define netif_msg_ifdown(p) ((p)->msg_enable & NETIF_MSG_IFDOWN)
#define netif_msg_ifup(p) ((p)->msg_enable & NETIF_MSG_IFUP)
#define netif_msg_rx_err(p) ((p)->msg_enable & NETIF_MSG_RX_ERR)
#define netif_msg_tx_err(p) ((p)->msg_enable & NETIF_MSG_TX_ERR)
#define netif_msg_tx_queued(p) ((p)->msg_enable & NETIF_MSG_TX_QUEUED)
#define netif_msg_intr(p) ((p)->msg_enable & NETIF_MSG_INTR)
#define netif_msg_tx_done(p) ((p)->msg_enable & NETIF_MSG_TX_DONE)
#define netif_msg_rx_status(p) ((p)->msg_enable & NETIF_MSG_RX_STATUS)
#define netif_msg_pktdata(p) ((p)->msg_enable & NETIF_MSG_PKTDATA)
#define netif_msg_hw(p) ((p)->msg_enable & NETIF_MSG_HW)
#define netif_msg_wol(p) ((p)->msg_enable & NETIF_MSG_WOL)
#define netif_level(level, priv, type, dev, fmt, args...) \
    do { if (netif_msg_##type(priv)) netdev_##level(dev, fmt, ##args); } while (0)
#define netif_emerg(priv, type, dev, fmt, args...) netif_level(emerg, priv, type, dev, fmt, ##args)
#define netif_err(priv, type, dev, fmt, args...) netif_level(err, priv, type, dev, fmt, ##args)
#define netif_crit(priv, type, dev, fmt, args...) netif_level(crit, priv, type, dev, fmt, ##args)
#define netif_alert(priv, type, dev, fmt, args...) netif_level(alert, priv, type, dev, fmt, ##args)
#define netif_emerg(priv, type, dev, fmt, args...) netif_level(emerg, priv, type, dev, fmt, ##args)
#define netif_warn(priv, type, dev, fmt, args...) netif_level(warn, priv, type, dev, fmt, ##args)
#define netif_notice(priv, type, dev, fmt, args...) netif_level(notice, priv, type, dev, fmt, ##args)
#define netif_info(priv, type, dev, fmt, args...) netif_level(info, priv, type, dev, fmt, ##args)
#define netif_dbg(priv, type, dev, fmt, args...) do { if (0) netif_level(info, priv, type, dev, fmt, ##args); } while (0)
#define netif_printk(priv, type, level, dev, fmt, args...) \
    do { if (netif_msg_##type(priv)) netdev_printk(level, dev, fmt, ##args); } while (0)
#define netif_vdbg netif_dbg
void rtnl_lock(void);
void rtnl_unlock(void);
#define rtnl_trylock() (rtnl_lock(), 1)
#define rtnl_is_locked() 1
#define ASSERT_RTNL() do { } while (0)
#define rtnl_lock_killable() (rtnl_lock(), 0)
#define __rtnl_unlock rtnl_unlock

struct ifmap;
enum tc_setup_type {
    TC_QUERY_CAPS, TC_SETUP_QDISC_MQPRIO, TC_SETUP_CLSU32, TC_SETUP_CLSFLOWER, TC_SETUP_CLSMATCHALL,
    TC_SETUP_CLSBPF, TC_SETUP_BLOCK, TC_SETUP_QDISC_CBS, TC_SETUP_QDISC_RED, TC_SETUP_QDISC_PRIO,
    TC_SETUP_QDISC_MQ, TC_SETUP_QDISC_ETF, TC_SETUP_ROOT_QDISC, TC_SETUP_QDISC_GRED, TC_SETUP_QDISC_TAPRIO,
    TC_SETUP_FT, TC_SETUP_QDISC_ETS, TC_SETUP_QDISC_TBF, TC_SETUP_QDISC_FIFO, TC_SETUP_QDISC_HTB,
    TC_SETUP_ACT,
};
struct net_device_ops {
    int (*ndo_init)(struct net_device* dev);
    void (*ndo_uninit)(struct net_device* dev);
    int (*ndo_open)(struct net_device* dev);
    int (*ndo_stop)(struct net_device* dev);
    netdev_tx_t (*ndo_start_xmit)(struct sk_buff* skb, struct net_device* dev);
    netdev_features_t (*ndo_features_check)(struct sk_buff* skb, struct net_device* dev, netdev_features_t features);
    u16 (*ndo_select_queue)(struct net_device* dev, struct sk_buff* skb, struct net_device* sb_dev);
    void (*ndo_change_rx_flags)(struct net_device* dev, int flags);
    void (*ndo_set_rx_mode)(struct net_device* dev);
    int (*ndo_set_mac_address)(struct net_device* dev, void* addr);
    int (*ndo_validate_addr)(struct net_device* dev);
    int (*ndo_do_ioctl)(struct net_device* dev, struct ifreq* ifr, int cmd);
    int (*ndo_eth_ioctl)(struct net_device* dev, struct ifreq* ifr, int cmd);
    int (*ndo_siocbond)(struct net_device* dev, struct ifreq* ifr, int cmd);
    int (*ndo_siocwandev)(struct net_device* dev, void* ifs);
    int (*ndo_siocdevprivate)(struct net_device* dev, struct ifreq* ifr, void __user* data, int cmd);
    int (*ndo_set_config)(struct net_device* dev, struct ifmap* map);
    int (*ndo_change_mtu)(struct net_device* dev, int new_mtu);
    int (*ndo_neigh_setup)(struct net_device* dev, struct neigh_parms*);
    void (*ndo_tx_timeout)(struct net_device* dev, unsigned int txqueue);
    void (*ndo_get_stats64)(struct net_device* dev, struct rtnl_link_stats64* storage);
    bool (*ndo_has_offload_stats)(const struct net_device* dev, int attr_id);
    int (*ndo_get_offload_stats)(int attr_id, const struct net_device* dev, void* attr_data);
    struct net_device_stats* (*ndo_get_stats)(struct net_device* dev);
    int (*ndo_vlan_rx_add_vid)(struct net_device* dev, __be16 proto, u16 vid);
    int (*ndo_vlan_rx_kill_vid)(struct net_device* dev, __be16 proto, u16 vid);
    void (*ndo_poll_controller)(struct net_device* dev);
    int (*ndo_set_vf_mac)(struct net_device* dev, int queue, u8* mac);
    int (*ndo_set_vf_vlan)(struct net_device* dev, int queue, u16 vlan, u8 qos, __be16 proto);
    int (*ndo_set_vf_rate)(struct net_device* dev, int vf, int min_tx_rate, int max_tx_rate);
    int (*ndo_set_vf_spoofchk)(struct net_device* dev, int vf, bool setting);
    int (*ndo_get_vf_config)(struct net_device* dev, int vf, struct ifla_vf_info* ivf);
    int (*ndo_set_vf_link_state)(struct net_device* dev, int vf, int link_state);
    int (*ndo_set_vf_rss_query_en)(struct net_device* dev, int vf, bool setting);
    int (*ndo_set_vf_trust)(struct net_device* dev, int vf, bool setting);
    int (*ndo_get_vf_stats)(struct net_device* dev, int vf, struct ifla_vf_stats* vf_stats);
    /* bridges and macvlan offload: never called (there are none) */
    int (*ndo_fdb_add)(struct ndmsg* ndm, struct nlattr* tb[], struct net_device* dev, const unsigned char* addr,
                       u16 vid, u16 flags, struct netlink_ext_ack* extack);
    int (*ndo_bridge_setlink)(struct net_device* dev, struct nlmsghdr* nlh, u16 flags, struct netlink_ext_ack* extack);
    int (*ndo_bridge_getlink)(struct sk_buff* skb, u32 pid, u32 seq, struct net_device* dev, u32 filter_mask,
                              int nlflags);
    void* (*ndo_dfwd_add_station)(struct net_device* pdev, struct net_device* dev);
    void (*ndo_dfwd_del_station)(struct net_device* pdev, void* priv);
    int (*ndo_setup_tc)(struct net_device* dev, enum tc_setup_type type, void* type_data);
    netdev_features_t (*ndo_fix_features)(struct net_device* dev, netdev_features_t features);
    int (*ndo_set_features)(struct net_device* dev, netdev_features_t features);
    int (*ndo_get_iflink)(const struct net_device* dev);
    int (*ndo_change_carrier)(struct net_device* dev, bool new_carrier);
    int (*ndo_get_phys_port_id)(struct net_device* dev, void* ppid);
    int (*ndo_get_port_parent_id)(struct net_device* dev, void* ppid);
    int (*ndo_get_phys_port_name)(struct net_device* dev, char* name, size_t len);
    int (*ndo_set_tx_maxrate)(struct net_device* dev, int queue_index, u32 maxrate);
    int (*ndo_bpf)(struct net_device* dev, struct netdev_bpf* bpf);
    int (*ndo_xdp_xmit)(struct net_device* dev, int n, struct xdp_frame** xdp, u32 flags);
    int (*ndo_xsk_wakeup)(struct net_device* dev, u32 queue_id, u32 flags);
    int (*ndo_fill_forward_path)(struct net_device_path_ctx* ctx, struct net_device_path* path);
    int (*ndo_hwtstamp_get)(struct net_device* dev, void* config);
    int (*ndo_hwtstamp_set)(struct net_device* dev, void* config, struct netlink_ext_ack* extack);
};
int eth_validate_addr(struct net_device* dev);
int eth_mac_addr(struct net_device* dev, void* p);
int eth_change_mtu(struct net_device* dev, int new_mtu);
__be16 eth_type_trans(struct sk_buff* skb, struct net_device* dev);
int eth_header(struct sk_buff* skb, struct net_device* dev, unsigned short type, const void* daddr, const void* saddr, unsigned int len);
extern const struct header_ops eth_header_ops;
static inline struct ethhdr* eth_hdr(const struct sk_buff* skb) { return (struct ethhdr*)skb_mac_header(skb); }
static inline struct ethhdr* skb_eth_hdr(const struct sk_buff* skb) { return (struct ethhdr*)skb->data; }
static const u8 eth_reserved_addr_base[ETH_ALEN] __aligned(2) __maybe_unused = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x00 };
static inline bool is_link_local_ether_addr(const u8* addr) { return memcmp(addr, eth_reserved_addr_base, 5) == 0 && (addr[5] & 0xf0) == 0; }
static inline bool is_zero_ether_addr(const u8* addr) { return (addr[0] | addr[1] | addr[2] | addr[3] | addr[4] | addr[5]) == 0; }
static inline bool is_multicast_ether_addr(const u8* addr) { return addr[0] & 0x01; }
static inline bool is_multicast_ether_addr_64bits(const u8* addr) { return is_multicast_ether_addr(addr); }
static inline bool is_local_ether_addr(const u8* addr) { return addr[0] & 0x02; }
static inline bool is_broadcast_ether_addr(const u8* addr) { return (addr[0] & addr[1] & addr[2] & addr[3] & addr[4] & addr[5]) == 0xff; }
static inline bool is_unicast_ether_addr(const u8* addr) { return !is_multicast_ether_addr(addr); }
static inline bool is_valid_ether_addr(const u8* addr) { return !is_multicast_ether_addr(addr) && !is_zero_ether_addr(addr); }
static inline bool eth_proto_is_802_3(__be16 proto) { return be16_to_cpu(proto) >= ETH_P_802_3_MIN; }
static inline void eth_broadcast_addr(u8* addr) { memset(addr, 0xff, ETH_ALEN); }
static inline void eth_zero_addr(u8* addr) { memset(addr, 0, ETH_ALEN); }
static inline void ether_addr_copy(u8* dst, const u8* src) { memcpy(dst, src, ETH_ALEN); }
static inline bool ether_addr_equal(const u8* a, const u8* b) { return memcmp(a, b, ETH_ALEN) == 0; }
#define ether_addr_equal_64bits ether_addr_equal
#define ether_addr_equal_unaligned ether_addr_equal
static inline bool ether_addr_equal_masked(const u8* a, const u8* b, const u8* mask) {
    for (int i = 0; i < ETH_ALEN; i++) if ((a[i] ^ b[i]) & mask[i]) return false; return true;
}
static inline u64 ether_addr_to_u64(const u8* addr) { u64 u = 0; for (int i = 0; i < ETH_ALEN; i++) u = u << 8 | addr[i]; return u; }
static inline void u64_to_ether_addr(u64 u, u8* addr) { for (int i = ETH_ALEN - 1; i >= 0; i--) { addr[i] = u & 0xff; u >>= 8; } }
static inline void eth_hw_addr_set(struct net_device* dev, const u8* addr) { memcpy((void*)dev->dev_addr, addr, ETH_ALEN); }
static inline void eth_hw_addr_random(struct net_device* dev) { u8 a[ETH_ALEN]; eth_random_addr(a); eth_hw_addr_set(dev, a); dev->addr_assign_type = 1; }
#define eth_hw_addr_inherit(dst, src) eth_hw_addr_set(dst, (src)->dev_addr)
static inline void eth_hw_addr_gen(struct net_device* dev, const u8* base, unsigned int id) {
    u8 a[ETH_ALEN]; u64_to_ether_addr(ether_addr_to_u64(base) + id, a); eth_hw_addr_set(dev, a);
}
#define ether_crc(length, data) bitrev32(crc32_le(~0, data, length))
#define ether_crc_le(length, data) crc32_le(~0, data, length)
u32 bitrev32(u32 x);
u16 bitrev16(u16 x);
u8 bitrev8(u8 x);
#define platform_get_ethdev_address(d, n) (-ENODEV)
#define of_get_ethdev_address(n, d) (-ENODEV)

/* ---- ethtool (the kernel half) ------------------------------------------------ */
#define __ETHTOOL_DECLARE_LINK_MODE_MASK(name) DECLARE_BITMAP(name, __ETHTOOL_LINK_MODE_MASK_NBITS)
/* the net_device's ethtool state (Linux allocates it with the device) */
struct ethtool_netdev_state {
    unsigned wol_enabled : 1;
    unsigned module_fw_flash_in_progress : 1;
};
struct ethtool_link_ext_stats { u64 link_down_events; };
struct ethtool_eth_phy_stats {
    enum ethtool_mac_stats_src src;
    struct { u64 SymbolErrorDuringCarrier; } stats;
};
struct ethtool_phy_stats { u64 rx_packets, rx_bytes, rx_errors, tx_packets, tx_bytes, tx_errors; };
/* phylib's operations for ethtool (statistics, cable tests): kept, unused. */
struct phy_device;
struct phy_tdr_config;
struct phy_plca_cfg;
struct phy_plca_status;
struct ethtool_phy_ops {
    int (*get_sset_count)(struct phy_device* dev);
    int (*get_strings)(struct phy_device* dev, u8* data);
    int (*get_stats)(struct phy_device* dev, struct ethtool_stats* stats, u64* data);
    int (*get_plca_cfg)(struct phy_device* dev, struct phy_plca_cfg* plca_cfg);
    int (*set_plca_cfg)(struct phy_device* dev, const struct phy_plca_cfg* plca_cfg, struct netlink_ext_ack* extack);
    int (*get_plca_status)(struct phy_device* dev, struct phy_plca_status* plca_st);
    int (*start_cable_test)(struct phy_device* phydev, struct netlink_ext_ack* extack);
    int (*start_cable_test_tdr)(struct phy_device* phydev, struct netlink_ext_ack* extack,
                                const struct phy_tdr_config* config);
};
extern const struct ethtool_phy_ops* lkpi_ethtool_phy_ops;
static inline void ethtool_set_ethtool_phy_ops(const struct ethtool_phy_ops* ops) { lkpi_ethtool_phy_ops = ops; }
struct ethtool_keee {
    __ETHTOOL_DECLARE_LINK_MODE_MASK(supported);
    __ETHTOOL_DECLARE_LINK_MODE_MASK(advertised);
    __ETHTOOL_DECLARE_LINK_MODE_MASK(lp_advertised);
    u32 tx_lpi_timer;
    bool tx_lpi_enabled;
    bool eee_active;
    bool eee_enabled;
};
struct ethtool_link_ksettings {
    struct ethtool_link_settings base;
    struct {
        DECLARE_BITMAP(supported, __ETHTOOL_LINK_MODE_MASK_NBITS);
        DECLARE_BITMAP(advertising, __ETHTOOL_LINK_MODE_MASK_NBITS);
        DECLARE_BITMAP(lp_advertising, __ETHTOOL_LINK_MODE_MASK_NBITS);
    } link_modes;
    u32 lanes;
};
#define ethtool_link_ksettings_zero_link_mode(ptr, name) bitmap_zero((ptr)->link_modes.name, __ETHTOOL_LINK_MODE_MASK_NBITS)
#define ethtool_link_ksettings_add_link_mode(ptr, name, mode) __set_bit(ETHTOOL_LINK_MODE_##mode##_BIT, (ptr)->link_modes.name)
#define ethtool_link_ksettings_del_link_mode(ptr, name, mode) __clear_bit(ETHTOOL_LINK_MODE_##mode##_BIT, (ptr)->link_modes.name)
#define ethtool_link_ksettings_test_link_mode(ptr, name, mode) test_bit(ETHTOOL_LINK_MODE_##mode##_BIT, (ptr)->link_modes.name)
bool ethtool_convert_link_mode_to_legacy_u32(u32* legacy_u32, const unsigned long* src);
void ethtool_convert_legacy_u32_to_link_mode(unsigned long* dst, u32 legacy_u32);
#define ethtool_op_get_link lkpi_ethtool_op_get_link
u32 lkpi_ethtool_op_get_link(struct net_device* dev);
struct kernel_ethtool_ts_info;
int ethtool_op_get_ts_info(struct net_device* dev, struct kernel_ethtool_ts_info* info);
#define ethtool_sprintf(data, fmt, ...) do { snprintf((char*)*(data), ETH_GSTRING_LEN, fmt, ##__VA_ARGS__); *(data) += ETH_GSTRING_LEN; } while (0)
#define ethtool_puts(data, str) ethtool_sprintf(data, "%s", str)
/* include/linux/ethtool.h's supported_coalesce_params bits */
#define ETHTOOL_COALESCE_RX_USECS BIT(0)
#define ETHTOOL_COALESCE_RX_MAX_FRAMES BIT(1)
#define ETHTOOL_COALESCE_RX_USECS_IRQ BIT(2)
#define ETHTOOL_COALESCE_RX_MAX_FRAMES_IRQ BIT(3)
#define ETHTOOL_COALESCE_TX_USECS BIT(4)
#define ETHTOOL_COALESCE_TX_MAX_FRAMES BIT(5)
#define ETHTOOL_COALESCE_TX_USECS_IRQ BIT(6)
#define ETHTOOL_COALESCE_TX_MAX_FRAMES_IRQ BIT(7)
#define ETHTOOL_COALESCE_STATS_BLOCK_USECS BIT(8)
#define ETHTOOL_COALESCE_USE_ADAPTIVE_RX BIT(9)
#define ETHTOOL_COALESCE_USE_ADAPTIVE_TX BIT(10)
#define ETHTOOL_COALESCE_PKT_RATE_LOW BIT(11)
#define ETHTOOL_COALESCE_RX_USECS_LOW BIT(12)
#define ETHTOOL_COALESCE_RX_MAX_FRAMES_LOW BIT(13)
#define ETHTOOL_COALESCE_TX_USECS_LOW BIT(14)
#define ETHTOOL_COALESCE_TX_MAX_FRAMES_LOW BIT(15)
#define ETHTOOL_COALESCE_PKT_RATE_HIGH BIT(16)
#define ETHTOOL_COALESCE_RX_USECS_HIGH BIT(17)
#define ETHTOOL_COALESCE_RX_MAX_FRAMES_HIGH BIT(18)
#define ETHTOOL_COALESCE_TX_USECS_HIGH BIT(19)
#define ETHTOOL_COALESCE_TX_MAX_FRAMES_HIGH BIT(20)
#define ETHTOOL_COALESCE_RATE_SAMPLE_INTERVAL BIT(21)
#define ETHTOOL_COALESCE_USE_CQE_RX BIT(22)
#define ETHTOOL_COALESCE_USE_CQE_TX BIT(23)
#define ETHTOOL_COALESCE_USECS (ETHTOOL_COALESCE_RX_USECS | ETHTOOL_COALESCE_TX_USECS)
#define ETHTOOL_COALESCE_MAX_FRAMES (ETHTOOL_COALESCE_RX_MAX_FRAMES | ETHTOOL_COALESCE_TX_MAX_FRAMES)
#define ETHTOOL_COALESCE_USECS_IRQ (ETHTOOL_COALESCE_RX_USECS_IRQ | ETHTOOL_COALESCE_TX_USECS_IRQ)
#define ETHTOOL_COALESCE_MAX_FRAMES_IRQ (ETHTOOL_COALESCE_RX_MAX_FRAMES_IRQ | ETHTOOL_COALESCE_TX_MAX_FRAMES_IRQ)
#define ETHTOOL_COALESCE_USE_ADAPTIVE (ETHTOOL_COALESCE_USE_ADAPTIVE_RX | ETHTOOL_COALESCE_USE_ADAPTIVE_TX)
/* RSS hash functions (include/linux/ethtool.h) */
enum { ETH_RSS_HASH_TOP_BIT, ETH_RSS_HASH_XOR_BIT, ETH_RSS_HASH_CRC32_BIT, ETH_RSS_HASH_FUNCS_COUNT };
#define ETH_RSS_HASH_TOP BIT(ETH_RSS_HASH_TOP_BIT)
#define ETH_RSS_HASH_XOR BIT(ETH_RSS_HASH_XOR_BIT)
#define ETH_RSS_HASH_CRC32 BIT(ETH_RSS_HASH_CRC32_BIT)
#define ETH_RSS_HASH_UNKNOWN 0
#define ETH_RSS_HASH_NO_CHANGE 0
struct kernel_ethtool_ringparam { u32 rx_buf_len; u8 tcp_data_split; u8 tx_push; u8 rx_push; u32 cqe_size; u32 tx_push_buf_len; u32 tx_push_buf_max_len; };
struct kernel_ethtool_coalesce { u8 use_cqe_mode_tx; u8 use_cqe_mode_rx; u32 tx_aggr_max_bytes; u32 tx_aggr_max_frames; u32 tx_aggr_time_usecs; };
struct kernel_ethtool_ts_info { u32 cmd; u32 so_timestamping; int phc_index; u32 tx_types; u32 rx_filters; };
enum ethtool_phys_id_state { ETHTOOL_ID_INACTIVE, ETHTOOL_ID_ACTIVE, ETHTOOL_ID_ON, ETHTOOL_ID_OFF };
struct ethtool_rxfh_param {
    u8 hfunc;
    u32 indir_size;
    u32* indir;
    u32 key_size;
    u8* key;
    u32 rss_context;
    u8 rss_delete;
    u8 input_xfrm;
};
struct ethtool_pause_stats {
    enum ethtool_mac_stats_src src;
    struct_group(stats, u64 tx_pause_frames; u64 rx_pause_frames;);
};
struct ethtool_ops {
    u32 cap_link_lanes_supported : 1;
    u32 supported_coalesce_params;
    u32 supported_ring_params;
    void (*get_drvinfo)(struct net_device*, struct ethtool_drvinfo*);
    int (*get_regs_len)(struct net_device*);
    void (*get_regs)(struct net_device*, struct ethtool_regs*, void*);
    void (*get_wol)(struct net_device*, struct ethtool_wolinfo*);
    int (*set_wol)(struct net_device*, struct ethtool_wolinfo*);
    u32 (*get_msglevel)(struct net_device*);
    void (*set_msglevel)(struct net_device*, u32);
    int (*nway_reset)(struct net_device*);
    u32 (*get_link)(struct net_device*);
    int (*get_eeprom_len)(struct net_device*);
    int (*get_eeprom)(struct net_device*, struct ethtool_eeprom*, u8*);
    int (*set_eeprom)(struct net_device*, struct ethtool_eeprom*, u8*);
    int (*get_coalesce)(struct net_device*, struct ethtool_coalesce*, struct kernel_ethtool_coalesce*, struct netlink_ext_ack*);
    int (*set_coalesce)(struct net_device*, struct ethtool_coalesce*, struct kernel_ethtool_coalesce*, struct netlink_ext_ack*);
    void (*get_ringparam)(struct net_device*, struct ethtool_ringparam*, struct kernel_ethtool_ringparam*, struct netlink_ext_ack*);
    int (*set_ringparam)(struct net_device*, struct ethtool_ringparam*, struct kernel_ethtool_ringparam*, struct netlink_ext_ack*);
    void (*get_pauseparam)(struct net_device*, struct ethtool_pauseparam*);
    int (*set_pauseparam)(struct net_device*, struct ethtool_pauseparam*);
    void (*self_test)(struct net_device*, struct ethtool_test*, u64*);
    void (*get_strings)(struct net_device*, u32 stringset, u8*);
    int (*set_phys_id)(struct net_device*, enum ethtool_phys_id_state);
    void (*get_ethtool_stats)(struct net_device*, struct ethtool_stats*, u64*);
    int (*begin)(struct net_device*);
    void (*complete)(struct net_device*);
    u32 (*get_priv_flags)(struct net_device*);
    int (*set_priv_flags)(struct net_device*, u32);
    int (*get_sset_count)(struct net_device*, int);
    int (*get_rxnfc)(struct net_device*, struct ethtool_rxnfc*, u32* rule_locs);
    int (*set_rxnfc)(struct net_device*, struct ethtool_rxnfc*);
    int (*flash_device)(struct net_device*, struct ethtool_flash*);
    int (*reset)(struct net_device*, u32*);
    void (*get_channels)(struct net_device*, struct ethtool_channels*);
    int (*set_channels)(struct net_device*, struct ethtool_channels*);
    int (*get_dump_flag)(struct net_device*, struct ethtool_dump*);
    int (*get_dump_data)(struct net_device*, struct ethtool_dump*, void*);
    int (*set_dump)(struct net_device*, struct ethtool_dump*);
    int (*get_ts_info)(struct net_device*, struct kernel_ethtool_ts_info*);
    int (*get_module_info)(struct net_device*, struct ethtool_modinfo*);
    int (*get_module_eeprom)(struct net_device*, struct ethtool_eeprom*, u8*);
    int (*get_eee)(struct net_device*, struct ethtool_keee*);
    int (*set_eee)(struct net_device*, struct ethtool_keee*);
    int (*get_tunable)(struct net_device*, const struct ethtool_tunable*, void*);
    int (*set_tunable)(struct net_device*, const struct ethtool_tunable*, const void*);
    int (*get_phy_tunable)(struct net_device*, const struct ethtool_tunable*, void*);
    int (*set_phy_tunable)(struct net_device*, const struct ethtool_tunable*, const void*);
    void (*get_pause_stats)(struct net_device*, struct ethtool_pause_stats*);
    int (*get_link_ksettings)(struct net_device*, struct ethtool_link_ksettings*);
    int (*set_link_ksettings)(struct net_device*, const struct ethtool_link_ksettings*);
    int (*get_fecparam)(struct net_device*, struct ethtool_fecparam*);
    int (*set_fecparam)(struct net_device*, struct ethtool_fecparam*);
    void (*get_ethtool_phy_stats)(struct net_device*, struct ethtool_stats*, u64*);
    u32 (*get_rxfh_key_size)(struct net_device*);
    u32 (*get_rxfh_indir_size)(struct net_device*);
    int (*get_rxfh)(struct net_device*, struct ethtool_rxfh_param*);
    int (*set_rxfh)(struct net_device*, struct ethtool_rxfh_param*, struct netlink_ext_ack*);
};
static inline u32 ethtool_rxfh_indir_default(u32 index, u32 n_rx_rings) { return index % n_rx_rings; }

/* ---- MII: Linux's own kernel header (mii_if_info, the mii.c interface and
 * the MII <-> link-mode conversions phylib uses); mii.c is the layer's. */
#include <real/linux/mii.h>

/* a MAC from the firmware (device tree, platform data): none, the driver reads its own */
#define eth_platform_get_mac_address(dev, mac) ((void)(dev), (void)(mac), -ENODEV)

/* netdev_ioctl-style helpers some drivers call */
static inline int dev_eth_ioctl_lkpi(void) { return -EOPNOTSUPP; }

static inline netdev_features_t vlan_features_check(struct sk_buff* skb, netdev_features_t features) {
    (void)skb;
    return features;
}

#endif
