/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What the Wi-Fi stack (cfg80211, mac80211) needs beyond the drivers: IDRs,
 * per-CPU data on one CPU, static keys, hardware address lists, forward
 * paths, and the skb corners it reaches. After the rest of the layer, so
 * every type is known.
 */
#ifndef _LKPI_EXTRA_H
#define _LKPI_EXTRA_H

#define _THIS_IP_ 0UL
#define _RET_IP_ ((unsigned long)__builtin_return_address(0))
#define ENOTUNIQ 76
#ifndef NET_XMIT_SUCCESS
#define NET_XMIT_SUCCESS 0x00
#define NET_XMIT_DROP 0x01
#define NET_XMIT_CN 0x02
#endif
#define SINGLE_DEPTH_NESTING 1
#define lockdep_init_map(...) do { } while (0)
#define lock_acquire_exclusive(...) do { } while (0)
#define lock_acquire_shared(...) do { } while (0)
#define bitmap_zalloc(nbits, gfp) ((unsigned long*)kcalloc(BITS_TO_LONGS(nbits), sizeof(unsigned long), gfp))
#define bitmap_alloc(nbits, gfp) ((unsigned long*)kmalloc_array(BITS_TO_LONGS(nbits), sizeof(unsigned long), gfp))
#define bitmap_free(p) kfree(p)
#define kernel_param_lock(mod) do { } while (0)
#define kernel_param_unlock(mod) do { } while (0)
#define gfpflags_allow_blocking(gfp) (!((gfp) & GFP_ATOMIC))
#define kvmalloc_node_noprof(s, f, n) kvmalloc(s, f)
#define alloc_hooks_tag(tag, x) (x)
#define alloc_tag_record(p) do { } while (0)
#define softirq_count() 0
static inline unsigned long __ffs64(u64 word) { return __builtin_ctzll(word); }
#define sk_pacing_shift_update(sk, val) do { } while (0)
struct vlan_ethhdr {
    union {
        struct { unsigned char h_dest[ETH_ALEN]; unsigned char h_source[ETH_ALEN]; };
        struct { unsigned char h_dest[ETH_ALEN]; unsigned char h_source[ETH_ALEN]; } addrs;
    };
    __be16 h_vlan_proto;
    __be16 h_vlan_TCI;
    __be16 h_vlan_encapsulated_proto;
};
struct vlan_hdr { __be16 h_vlan_TCI; __be16 h_vlan_encapsulated_proto; };
#define skb_vlan_eth_hdr(skb) ((struct vlan_ethhdr*)(skb)->data)
/* the transport protocol after an IPv6 header's extension headers; *offset
 * is where it starts (only the fixed header is walked: hop-by-hop, routing,
 * destination options) */
static inline int ipv6_find_hdr(const struct sk_buff* skb, unsigned int* offset, int target,
                                unsigned short* fragoff, int* flags) {
    (void)target; (void)flags;
    if (fragoff) *fragoff = 0;
    unsigned int off = skb_network_offset(skb);
    if (skb->len < off + 40) return -ENOENT;
    const u8* p = skb->data + off;
    u8 next = p[6];
    off += 40;
    while ((next == 0 || next == 43 || next == 60) && skb->len >= off + 8) {
        const u8* h = skb->data + off;
        next = h[0];
        off += (h[1] + 1) * 8;
    }
    *offset = off;
    return next;
}
#define __roundup_pow_of_two(n) roundup_pow_of_two(n)
static inline u16 ror16(u16 word, unsigned int shift) { return (u16)((word >> (shift & 15)) | (word << ((-shift) & 15))); }

/* kcov is not built. */
#define skb_get_kcov_handle(skb) 0ULL
#define kcov_remote_start_common(id) do { } while (0)
#define kcov_remote_stop() do { } while (0)

static inline struct net* sock_net(const struct sock* sk) { (void)sk; return &init_net; }
#define FIELD_PREP_CONST(mask, val) (((val) << __bf_shf(mask)) & (mask))
#define alloc_page(gfp) ((struct page*)__get_free_page(gfp))
#define alloc_pages(gfp, order) ((struct page*)__get_free_pages(gfp, order))
#define __free_page(p) free_page((unsigned long)(p))
#define __free_pages(p, order) free_pages((unsigned long)(p), order)

/* Devices of a class (hwsim's radios): made and freed here. */
struct class* class_create(const char* name);
void class_destroy(const struct class* cls);
__printf(5, 6) struct device* device_create(const struct class* cls, struct device* parent, dev_t devt, void* drvdata,
                                            const char* fmt, ...);
void device_destroy(const struct class* cls, dev_t devt);
static inline int device_bind_driver(struct device* dev) { (void)dev; return 0; }
void device_release_driver(struct device* dev);

/* ---- static keys: plain flags ---------------------------------------------- */
struct static_key { int enabled; };
struct static_key_false { struct static_key key; };
struct static_key_true { struct static_key key; };
#define DECLARE_STATIC_KEY_FALSE(name) extern struct static_key_false name
#define DECLARE_STATIC_KEY_TRUE(name) extern struct static_key_true name
#define DEFINE_STATIC_KEY_FALSE(name) struct static_key_false name = { { 0 } }
#define DEFINE_STATIC_KEY_TRUE(name) struct static_key_true name = { { 1 } }
#define static_branch_unlikely(x) ((x)->key.enabled != 0)
#define static_branch_likely(x) ((x)->key.enabled != 0)
#define static_branch_enable(x) ((x)->key.enabled = 1)
#define static_branch_disable(x) ((x)->key.enabled = 0)
#define static_branch_inc(x) ((x)->key.enabled++)
#define static_branch_dec(x) ((x)->key.enabled--)
#define static_key_enabled(x) ((x)->key.enabled != 0)

/* ---- per-CPU data: one copy ---------------------------------------------- */
#define alloc_percpu(type) ((type*)kzalloc(sizeof(type), GFP_KERNEL))
#define alloc_percpu_gfp(type, gfp) ((type*)kzalloc(sizeof(type), gfp))
#define __alloc_percpu(size, align) kzalloc(size, GFP_KERNEL)
#define __alloc_percpu_gfp(size, align, gfp) kzalloc(size, gfp)
#define free_percpu(p) kfree(p)
#define per_cpu_ptr(p, cpu) ((void)(cpu), (p))
#define this_cpu_ptr(p) (p)
#define raw_cpu_ptr(p) (p)
#define get_cpu_ptr(p) (p)
#define put_cpu_ptr(p) do { } while (0)
#define this_cpu_read(v) (v)
#define this_cpu_write(v, x) ((v) = (x))
#define this_cpu_add(v, x) ((v) += (x))
#define this_cpu_inc(v) ((v)++)
#define this_cpu_dec(v) ((v)--)
#define __this_cpu_add(v, x) ((v) += (x))
#define __this_cpu_inc(v) ((v)++)

/* ---- IDR: ids for pointers ------------------------------------------------- */
struct idr { void** ptrs; unsigned int size; unsigned int base; unsigned int next; };
#define IDR_INIT(name) { NULL, 0, 0, 0 }
#define DEFINE_IDR(name) struct idr name = IDR_INIT(name)
static inline void idr_init(struct idr* idr) { memset(idr, 0, sizeof(*idr)); }
static inline void idr_init_base(struct idr* idr, int base) { idr_init(idr); idr->base = base; }
int idr_alloc(struct idr* idr, void* ptr, int start, int end, gfp_t gfp);
int idr_alloc_cyclic(struct idr* idr, void* ptr, int start, int end, gfp_t gfp);
void* idr_find(const struct idr* idr, unsigned long id);
void* idr_remove(struct idr* idr, unsigned long id);
void* idr_replace(struct idr* idr, void* ptr, unsigned long id);
void* idr_get_next(struct idr* idr, int* nextid);
int idr_for_each(const struct idr* idr, int (*fn)(int id, void* p, void* data), void* data);
void idr_destroy(struct idr* idr);
static inline bool idr_is_empty(const struct idr* idr) { int id = 0; return idr_get_next((struct idr*)idr, &id) == NULL; }
#define idr_for_each_entry(idr, entry, id) \
    for (id = 0; ((entry) = idr_get_next(idr, &(id))) != NULL; id += 1U)
#define idr_preload(gfp) do { } while (0)
#define idr_preload_end() do { } while (0)

/* ---- IDA: ids alone ------------------------------------------------------- */
struct ida { struct idr idr; };
#define DEFINE_IDA(name) struct ida name = { IDR_INIT(name) }
static inline void ida_init(struct ida* ida) { idr_init(&ida->idr); }
static inline int ida_alloc_range(struct ida* ida, unsigned int min, unsigned int max, gfp_t gfp) {
    return idr_alloc(&ida->idr, (void*)1, min, max == ~0U ? 0 : (int)(max + 1), gfp); }
static inline int ida_alloc(struct ida* ida, gfp_t gfp) { return ida_alloc_range(ida, 0, ~0U, gfp); }
static inline int ida_alloc_min(struct ida* ida, unsigned int min, gfp_t gfp) { return ida_alloc_range(ida, min, ~0U, gfp); }
static inline int ida_alloc_max(struct ida* ida, unsigned int max, gfp_t gfp) { return ida_alloc_range(ida, 0, max, gfp); }
static inline void ida_free(struct ida* ida, unsigned int id) { idr_remove(&ida->idr, id); }
static inline void ida_destroy(struct ida* ida) { idr_destroy(&ida->idr); }
#define ida_simple_get(ida, start, end, gfp) ida_alloc_range(ida, start, (end) ? (end) - 1 : ~0U, gfp)
#define ida_simple_remove(ida, id) ida_free(ida, id)

/* ---- file operations: debugfs is not built, so nothing ever calls these ---- */
struct inode;
struct file;
struct poll_table_struct;
struct vm_area_struct;
struct file_operations {
    struct module* owner;
    loff_t (*llseek)(struct file*, loff_t, int);
    ssize_t (*read)(struct file*, char __user*, size_t, loff_t*);
    ssize_t (*write)(struct file*, const char __user*, size_t, loff_t*);
    unsigned int (*poll)(struct file*, struct poll_table_struct*);
    long (*unlocked_ioctl)(struct file*, unsigned int, unsigned long);
    int (*mmap)(struct file*, struct vm_area_struct*);
    int (*open)(struct inode*, struct file*);
    int (*release)(struct inode*, struct file*);
};
static inline __printf(1, 2) void __simple_attr_check_format(const char* fmt, ...) { (void)fmt; }
static inline int simple_attr_open(struct inode* inode, struct file* file, int (*get)(void*, u64*),
                                   int (*set)(void*, u64), const char* fmt) {
    (void)inode; (void)file; (void)get; (void)set; (void)fmt; return -ENODEV; }
static inline int simple_attr_release(struct inode* inode, struct file* file) { (void)inode; (void)file; return 0; }
static inline int simple_open(struct inode* inode, struct file* file) { (void)inode; (void)file; return 0; }
static inline loff_t default_llseek(struct file* f, loff_t o, int w) { (void)f; (void)o; (void)w; return -ESPIPE; }
#define generic_file_llseek default_llseek
#define noop_llseek default_llseek

/* ---- hardware address lists ------------------------------------------------ */
void __hw_addr_init(struct netdev_hw_addr_list* list);
int __hw_addr_sync(struct netdev_hw_addr_list* to, struct netdev_hw_addr_list* from, int addr_len);
void __hw_addr_unsync(struct netdev_hw_addr_list* to, struct netdev_hw_addr_list* from, int addr_len);
void __hw_addr_flush(struct netdev_hw_addr_list* list);

/* ---- forward paths (offload; no driver here fills them) -------------------- */
enum net_device_path_type {
    DEV_PATH_ETHERNET = 0, DEV_PATH_VLAN, DEV_PATH_BRIDGE, DEV_PATH_PPPOE, DEV_PATH_DSA, DEV_PATH_MTK_WDMA,
};
struct net_device_path {
    enum net_device_path_type type;
    const struct net_device* dev;
    union {
        struct { u16 id; __be16 proto; u8 h_dest[ETH_ALEN]; } encap;
        struct { int vlan_mode; u16 vlan_id; __be16 vlan_proto; } bridge;
        struct { int port; u16 proto; } dsa;
        struct { u8 wdma_idx; u8 queue; u16 wcid; u8 bss; u8 amsdu; } mtk_wdma;
    };
};
struct net_device_path_ctx {
    const struct net_device* dev;
    u8 daddr[ETH_ALEN];
    int num_vlans;
    struct { u16 id; __be16 proto; } vlan[2];
};

/* ---- skb corners ------------------------------------------------------------ */
static inline struct skb_shared_hwtstamps* skb_hwtstamps(struct sk_buff* skb) { return &skb_shinfo(skb)->hwtstamps; }
static inline struct sk_buff* skb_queue_next(const struct sk_buff_head* list, const struct sk_buff* skb) {
    (void)list; return skb->next; }
static inline struct sk_buff* __skb_peek(const struct sk_buff_head* list) { return list->next; }
static inline struct sk_buff* skb_clone_sk(struct sk_buff* skb) { (void)skb; return NULL; }
static inline bool sk_requests_wifi_status(struct sock* sk) { (void)sk; return false; }
static inline void skb_complete_wifi_ack(struct sk_buff* skb, bool acked) { (void)acked; kfree_skb(skb); }
static inline void skb_set_inner_transport_header(struct sk_buff* skb, int offset) { (void)skb; (void)offset; }
static inline int skb_checksum_start_offset(const struct sk_buff* skb) { (void)skb; return 0; }
static inline bool skb_needs_linearize(struct sk_buff* skb, netdev_features_t features) { (void)skb; (void)features; return false; }
static inline int __skb_linearize(struct sk_buff* skb) { (void)skb; return 0; }
static inline void skb_copy_queue_mapping(struct sk_buff* to, const struct sk_buff* from) { to->queue_mapping = from->queue_mapping; }
static inline int skb_clone_writable(const struct sk_buff* skb, unsigned int len) { (void)skb; (void)len; return 1; }
int dev_queue_xmit(struct sk_buff* skb);
/* The DS field of an IPv4 or IPv6 frame, or -1. */
static inline int skb_get_dsfield(struct sk_buff* skb) {
    if (skb->protocol == htons(ETH_P_IP) &&
        skb->len >= skb_network_offset(skb) + 2)
        return ip_hdr(skb)->tos;
    if (skb->protocol == htons(ETH_P_IPV6) && skb->len >= skb_network_offset(skb) + 2)
        return (get_unaligned_be16(skb_network_header(skb)) >> 4) & 0xff;
    return -1;
}

#endif
