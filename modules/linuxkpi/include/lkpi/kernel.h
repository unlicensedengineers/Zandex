/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Errors, printk, strings, memory, atomics, locks, time, timers, work,
 * completions and wait queues.
 *
 * Execution model: every entry into a Linux driver (probe, its interrupt, the
 * stack's send and receive, the tick that runs timers, work and NAPI) happens
 * in the Zandex kernel under the big kernel lock with interrupts off, so one
 * driver call runs at a time. Spinlocks therefore only count, mutexes never
 * sleep, and the waits (msleep, wait_for_completion, flush_work) spin while
 * running the layer's pending timers and work themselves.
 */
#ifndef _LKPI_KERNEL_H
#define _LKPI_KERNEL_H

#include <lkpi/base.h>

/* ---- errors -------------------------------------------------------------- */
#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EINTR 4
#define EIO 5
#define ENXIO 6
#define E2BIG 7
#define ENOEXEC 8
#define EBADF 9
#define ECHILD 10
#define EAGAIN 11
#define EWOULDBLOCK EAGAIN
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define EXDEV 18
#define ENODEV 19
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENFILE 23
#define EMFILE 24
#define ENOTTY 25
#define EFBIG 27
#define ENOSPC 28
#define ESPIPE 29
#define EROFS 30
#define EMLINK 31
#define EPIPE 32
#define EDOM 33
#define ERANGE 34
#define EDEADLK 35
#define ENAMETOOLONG 36
#define ENOLCK 37
#define ENOSYS 38
#define ENOTEMPTY 39
#define ELOOP 40
#define ENOMSG 42
#define EIDRM 43
#define ENODATA 61
#define ETIME 62
#define ENOLINK 67
#define EPROTO 71
#define EBADMSG 74
#define EOVERFLOW 75
#define EILSEQ 84
#define EUSERS 87
#define ENOTSOCK 88
#define EDESTADDRREQ 89
#define EMSGSIZE 90
#define EPROTOTYPE 91
#define ENOPROTOOPT 92
#define EPROTONOSUPPORT 93
#define ESOCKTNOSUPPORT 94
#define EOPNOTSUPP 95
#define ENOTSUPP 524
#define EPFNOSUPPORT 96
#define EAFNOSUPPORT 97
#define EADDRINUSE 98
#define EADDRNOTAVAIL 99
#define ENETDOWN 100
#define ENETUNREACH 101
#define ENETRESET 102
#define ECONNABORTED 103
#define ECONNRESET 104
#define ENOBUFS 105
#define EISCONN 106
#define ENOTCONN 107
#define ESHUTDOWN 108
#define ETIMEDOUT 110
#define ECONNREFUSED 111
#define EHOSTDOWN 112
#define EHOSTUNREACH 113
#define EALREADY 114
#define EINPROGRESS 115
#define ESTALE 116
#define EREMOTEIO 121
#define EDQUOT 122
#define ECANCELED 125
#define ENOKEY 126
#define EKEYEXPIRED 127
#define EKEYREJECTED 129
#define ERFKILL 132
#define EHWPOISON 133
#define ERESTARTSYS 512
#define EPROBE_DEFER 517
#define MAX_ERRNO 4095
#define IS_ERR_VALUE(x) unlikely((unsigned long)(void*)(x) >= (unsigned long)-MAX_ERRNO)
static inline void* ERR_PTR(long error) { return (void*)error; }
static inline long PTR_ERR(const void* ptr) { return (long)ptr; }
static inline bool IS_ERR(const void* ptr) { return IS_ERR_VALUE((unsigned long)ptr); }
static inline bool IS_ERR_OR_NULL(const void* ptr) { return !ptr || IS_ERR(ptr); }
static inline void* ERR_CAST(const void* ptr) { return (void*)ptr; }
static inline int PTR_ERR_OR_ZERO(const void* ptr) { return IS_ERR(ptr) ? (int)PTR_ERR(ptr) : 0; }
#define ERR_PTR_PCI_ERR(x) ERR_PTR(x)

/* ---- the kernel's table (set by the glue before anything runs) ---------- */
struct IdrvKernelApi;
extern const struct IdrvKernelApi* lkpi_api;

/* ---- printk --------------------------------------------------------------- */
#define KERN_SOH "\001"
#define KERN_EMERG KERN_SOH "0"
#define KERN_ALERT KERN_SOH "1"
#define KERN_CRIT KERN_SOH "2"
#define KERN_ERR KERN_SOH "3"
#define KERN_WARNING KERN_SOH "4"
#define KERN_NOTICE KERN_SOH "5"
#define KERN_INFO KERN_SOH "6"
#define KERN_DEBUG KERN_SOH "7"
#define KERN_DEFAULT ""
#define KERN_CONT KERN_SOH "c"
#define LOGLEVEL_DEBUG 7
#ifndef pr_fmt
#define pr_fmt(fmt) fmt
#endif
__printf(1, 2) int printk(const char* fmt, ...);
int vprintk(const char* fmt, va_list args);
__printf(3, 4) int snprintf(char* buf, size_t size, const char* fmt, ...);
__printf(3, 4) int scnprintf(char* buf, size_t size, const char* fmt, ...);
__printf(2, 3) int sprintf(char* buf, const char* fmt, ...);
int vsnprintf(char* buf, size_t size, const char* fmt, va_list args);
int sscanf(const char* buf, const char* fmt, ...);
int vsscanf(const char* buf, const char* fmt, va_list args);
int vscnprintf(char* buf, size_t size, const char* fmt, va_list args);
__printf(2, 3) char* kasprintf(gfp_t gfp, const char* fmt, ...);
char* kvasprintf(gfp_t gfp, const char* fmt, va_list args);
#define no_printk(fmt, ...) ({ if (0) printk(fmt, ##__VA_ARGS__); 0; })
#define pr_emerg(fmt, ...) printk(KERN_EMERG pr_fmt(fmt), ##__VA_ARGS__)
#define pr_alert(fmt, ...) printk(KERN_ALERT pr_fmt(fmt), ##__VA_ARGS__)
#define pr_crit(fmt, ...) printk(KERN_CRIT pr_fmt(fmt), ##__VA_ARGS__)
#define pr_err(fmt, ...) printk(KERN_ERR pr_fmt(fmt), ##__VA_ARGS__)
#define pr_warn(fmt, ...) printk(KERN_WARNING pr_fmt(fmt), ##__VA_ARGS__)
#define pr_warning pr_warn
#define pr_notice(fmt, ...) printk(KERN_NOTICE pr_fmt(fmt), ##__VA_ARGS__)
#define pr_info(fmt, ...) printk(KERN_INFO pr_fmt(fmt), ##__VA_ARGS__)
#define pr_cont(fmt, ...) printk(KERN_CONT fmt, ##__VA_ARGS__)
#define pr_debug(fmt, ...) no_printk(KERN_DEBUG pr_fmt(fmt), ##__VA_ARGS__)
#define pr_devel(fmt, ...) no_printk(KERN_DEBUG pr_fmt(fmt), ##__VA_ARGS__)
#define pr_err_once pr_err
#define pr_warn_once pr_warn
#define pr_info_once pr_info
#define pr_debug_once pr_debug
#define pr_err_ratelimited pr_err
#define pr_warn_ratelimited pr_warn
#define pr_info_ratelimited pr_info
#define pr_debug_ratelimited pr_debug
#define printk_once printk
#define printk_ratelimited printk
#define printk_ratelimit() 1
#define net_ratelimit() 1
#define net_err_ratelimited pr_err
#define net_warn_ratelimited pr_warn
#define net_info_ratelimited pr_info
#define net_dbg_ratelimited pr_debug
#define DUMP_PREFIX_NONE 0
#define DUMP_PREFIX_ADDRESS 1
#define DUMP_PREFIX_OFFSET 2
void print_hex_dump(const char* level, const char* prefix, int type, int rowsize, int groupsize,
                    const void* buf, size_t len, bool ascii);
#define print_hex_dump_bytes(p, t, b, l) print_hex_dump(KERN_DEBUG, p, t, 16, 1, b, l, true)
#define print_hex_dump_debug(...) do { } while (0)
int hex_dump_to_buffer(const void* buf, size_t len, int rowsize, int groupsize, char* linebuf, size_t linebuflen, bool ascii);
extern const char hex_asc[];
#define hex_asc_lo(x) hex_asc[((x) & 0x0f)]
#define hex_asc_hi(x) hex_asc[((x) & 0xf0) >> 4]
static inline char* hex_byte_pack(char* buf, u8 byte) { *buf++ = hex_asc_hi(byte); *buf++ = hex_asc_lo(byte); return buf; }
int hex_to_bin(unsigned char ch);
int hex2bin(u8* dst, const char* src, size_t count);
char* bin2hex(char* dst, const void* src, size_t count);

void lkpi_warn(const char* file, int line, const char* cond);
__noreturn void lkpi_bug(const char* file, int line);
#define WARN_ON(c) ({ int __c = !!(c); if (unlikely(__c)) lkpi_warn(__FILE__, __LINE__, #c); unlikely(__c); })
#define WARN_ON_ONCE(c) WARN_ON(c)
#define WARN(c, fmt, ...) ({ int __c = !!(c); if (unlikely(__c)) { printk(KERN_WARNING fmt, ##__VA_ARGS__); lkpi_warn(__FILE__, __LINE__, #c); } unlikely(__c); })
#define WARN_ONCE(c, fmt, ...) WARN(c, fmt, ##__VA_ARGS__)
#define WARN_RATELIMIT(c, fmt, ...) WARN(c, fmt, ##__VA_ARGS__)
#define BUG() lkpi_bug(__FILE__, __LINE__)
#define BUG_ON(c) do { if (unlikely(c)) BUG(); } while (0)
#define VM_BUG_ON(c) do { } while (0)
#define might_sleep() do { } while (0)
#define might_sleep_if(c) do { } while (0)
#define might_lock(l) do { } while (0)
#define lockdep_assert_held(l) do { (void)(l); } while (0)
#define lockdep_assert_held_once(l) do { (void)(l); } while (0)
#define lockdep_assert_not_held(l) do { (void)(l); } while (0)
#define lockdep_assert_wiphy(w) do { (void)(w); } while (0)
#define lockdep_assert_irqs_disabled() do { } while (0)
#define lockdep_is_held(l) 1
#define lockdep_set_class(l, k) do { } while (0)
#define lockdep_register_key(k) do { } while (0)
#define lockdep_unregister_key(k) do { } while (0)
#define lockdep_rtnl_is_held() 1
#define lock_map_acquire(m) do { } while (0)
#define lock_map_release(m) do { } while (0)
struct lock_class_key { int unused; };
struct lockdep_map { int unused; };
#define STATIC_LOCKDEP_MAP_INIT(n, k) { 0 }
#define dump_stack() do { } while (0)
#define panic(fmt, ...) ({ printk(KERN_EMERG fmt, ##__VA_ARGS__); BUG(); })

/* ---- strings ------------------------------------------------------------- */
void* memcpy(void* dst, const void* src, size_t n);
void* memset(void* dst, int value, size_t n);
void* memmove(void* dst, const void* src, size_t n);
int memcmp(const void* a, const void* b, size_t n);
void* memchr(const void* s, int c, size_t n);
void* memchr_inv(const void* s, int c, size_t n);
size_t strlen(const char* s);
size_t strnlen(const char* s, size_t n);
int strcmp(const char* a, const char* b);
int strncmp(const char* a, const char* b, size_t n);
int strcasecmp(const char* a, const char* b);
int strncasecmp(const char* a, const char* b, size_t n);
char* strcpy(char* dst, const char* src);
char* strncpy(char* dst, const char* src, size_t n);
char* strcat(char* dst, const char* src);
size_t strlcpy(char* dst, const char* src, size_t size);
size_t strlcat(char* dst, const char* src, size_t size);
char* strncat(char* dst, const char* src, size_t n);
ssize_t lkpi_strscpy(char* dst, const char* src, size_t size);
#define __strscpy2(d, s) lkpi_strscpy(d, s, sizeof(d))
#define __strscpy3(d, s, n) lkpi_strscpy(d, s, n)
#define __strscpy_pick(_1, _2, _3, NAME, ...) NAME
#define strscpy(...) __strscpy_pick(__VA_ARGS__, __strscpy3, __strscpy2)(__VA_ARGS__)
#define strscpy_pad strscpy
#define sized_strscpy lkpi_strscpy
char* strchr(const char* s, int c);
char* strrchr(const char* s, int c);
char* strnchr(const char* s, size_t n, int c);
char* strstr(const char* h, const char* n);
char* strsep(char** s, const char* ct);
size_t strspn(const char* s, const char* accept);
size_t strcspn(const char* s, const char* reject);
char* strim(char* s);
char* skip_spaces(const char* s);
char* kstrdup(const char* s, gfp_t gfp);
char* kstrndup(const char* s, size_t max, gfp_t gfp);
const char* kstrdup_const(const char* s, gfp_t gfp);
void kfree_const(const void* x);
void* kmemdup(const void* src, size_t len, gfp_t gfp);
static inline void memzero_explicit(void* s, size_t count) { memset(s, 0, count); __asm__ __volatile__("" : : "r"(s) : "memory"); }
#define kmemdup_noprof kmemdup
#define kmalloc_noprof kmalloc
#define kzalloc_noprof kzalloc
#define kmalloc_array_noprof kmalloc_array
#define kvmalloc_noprof kvmalloc
#define kmalloc_node_noprof(s, f, n) kmalloc(s, f)
void* kmemdup_array(const void* src, size_t n, size_t size, gfp_t gfp);
char* kmemdup_nul(const char* s, size_t len, gfp_t gfp);
void* memdup_user(const void* src, size_t len);
unsigned long simple_strtoul(const char* cp, char** endp, unsigned int base);
long simple_strtol(const char* cp, char** endp, unsigned int base);
int kstrtoul(const char* s, unsigned int base, unsigned long* res);
int kstrtol(const char* s, unsigned int base, long* res);
int kstrtouint(const char* s, unsigned int base, unsigned int* res);
int kstrtoint(const char* s, unsigned int base, int* res);
int kstrtou8(const char* s, unsigned int base, u8* res);
int kstrtou16(const char* s, unsigned int base, u16* res);
int kstrtou32(const char* s, unsigned int base, u32* res);
int kstrtos32(const char* s, unsigned int base, s32* res);
int kstrtoull(const char* s, unsigned int base, unsigned long long* res);
int kstrtobool(const char* s, bool* res);
static inline bool str_has_prefix_b(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }
static inline size_t str_has_prefix(const char* str, const char* prefix) {
    size_t len = strlen(prefix); return strncmp(str, prefix, len) == 0 ? len : 0;
}
static inline const char* str_on_off(bool v) { return v ? "on" : "off"; }
static inline const char* str_yes_no(bool v) { return v ? "yes" : "no"; }
static inline const char* str_enabled_disabled(bool v) { return v ? "enabled" : "disabled"; }
static inline const char* str_enable_disable(bool v) { return v ? "enable" : "disable"; }
static inline const char* str_true_false(bool v) { return v ? "true" : "false"; }
static inline const char* str_up_down(bool v) { return v ? "up" : "down"; }
static inline const char* str_read_write(bool v) { return v ? "read" : "write"; }
static inline int isdigit(int c) { return c >= '0' && c <= '9'; }
static inline int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static inline int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static inline int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static inline int isalnum(int c) { return isalpha(c) || isdigit(c); }
static inline int isprint(int c) { return c >= 0x20 && c < 0x7f; }
static inline int isupper(int c) { return c >= 'A' && c <= 'Z'; }
static inline int islower(int c) { return c >= 'a' && c <= 'z'; }
static inline int isascii(int c) { return (unsigned)c < 128; }
static inline int tolower(int c) { return isupper(c) ? c + 32 : c; }
static inline int toupper(int c) { return islower(c) ? c - 32 : c; }
#define memcpy_and_pad(dst, dlen, src, slen, pad) do { size_t __n = min_t(size_t, dlen, slen); \
    memcpy(dst, src, __n); if ((dlen) > __n) memset((char*)(dst) + __n, pad, (dlen) - __n); } while (0)
#define unsafe_memcpy(dst, src, n, why) memcpy(dst, src, n)
#define memset_after(obj, v, member) memset((char*)(obj) + offsetofend(__typeof__(*(obj)), member), v, \
    sizeof(*(obj)) - offsetofend(__typeof__(*(obj)), member))
#define memset_startat(obj, v, member) memset((char*)(obj) + offsetof(__typeof__(*(obj)), member), v, \
    sizeof(*(obj)) - offsetof(__typeof__(*(obj)), member))
static inline bool mem_is_zero(const void* s, size_t n) { return memchr_inv(s, 0, n) == NULL; }
#define kmemdup_flex(...) kmemdup(__VA_ARGS__)

/* ---- memory --------------------------------------------------------------- */
#define ___GFP_DMA 0x01u
#define ___GFP_DMA32 0x04u
#define GFP_KERNEL 0x400u
#define GFP_ATOMIC 0x800u
#define GFP_NOWAIT 0x1000u
#define GFP_NOIO 0x2000u
#define GFP_NOFS 0x4000u
#define GFP_USER GFP_KERNEL
#define GFP_DMA ___GFP_DMA
#define GFP_DMA32 ___GFP_DMA32
#define __GFP_ZERO 0x10000u
#define __GFP_NOWARN 0x20000u
#define __GFP_COMP 0x40000u
#define __GFP_RETRY_MAYFAIL 0x80000u
#define __GFP_NORETRY 0x100000u
#define __GFP_NOFAIL 0x200000u
#define __GFP_HIGHMEM 0
#define __GFP_DMA ___GFP_DMA
#define __GFP_DMA32 ___GFP_DMA32
#define __GFP_ACCOUNT 0
#define __GFP_RECLAIM 0
#define __GFP_DIRECT_RECLAIM 0
#define __GFP_MEMALLOC 0
#define GFP_KERNEL_ACCOUNT GFP_KERNEL
#define PAGE_SHIFT 12
#define PAGE_SIZE (1UL << PAGE_SHIFT)
#define PAGE_MASK (~(PAGE_SIZE - 1))
#define PAGE_ALIGN(addr) ALIGN(addr, PAGE_SIZE)
#define PAGE_ALIGNED(addr) IS_ALIGNED((unsigned long)(addr), PAGE_SIZE)
#define offset_in_page(p) ((unsigned long)(p) & ~PAGE_MASK)
#define SMP_CACHE_BYTES 64
#define L1_CACHE_BYTES 64
#define L1_CACHE_ALIGN(x) ALIGN(x, L1_CACHE_BYTES)
/* kmalloc gives exactly what is asked: a power of two from 16 is generous */
static inline size_t kmalloc_size_roundup(size_t size) {
    size_t s = 16;
    while (s < size) s <<= 1;
    return s;
}
#define L1_CACHE_SHIFT 6
#define ARCH_KMALLOC_MINALIGN 16
#define ARCH_DMA_MINALIGN 64
#define ZERO_SIZE_PTR ((void*)16)
#define ZERO_OR_NULL_PTR(x) ((unsigned long)(x) <= (unsigned long)ZERO_SIZE_PTR)
void* kmalloc(size_t size, gfp_t flags);
void* kzalloc(size_t size, gfp_t flags);
void* krealloc(const void* p, size_t size, gfp_t flags);
void kfree(const void* p);
void kfree_sensitive(const void* p);
void kvfree(const void* p);
size_t ksize(const void* p);
#define kmalloc_array(n, size, flags) kmalloc(array_size(n, size), flags)
#define kcalloc(n, size, flags) kzalloc(array_size(n, size), (flags))
#define krealloc_array(p, n, size, flags) krealloc(p, array_size(n, size), flags)
#define kmalloc_node(size, flags, node) kmalloc(size, flags)
#define kzalloc_node(size, flags, node) kzalloc(size, flags)
#define kcalloc_node(n, size, flags, node) kcalloc(n, size, flags)
#define kvmalloc(size, flags) kmalloc(size, flags)
#define kvzalloc(size, flags) kzalloc(size, flags)
#define kvcalloc(n, size, flags) kcalloc(n, size, flags)
#define kvmalloc_array(n, size, flags) kmalloc_array(n, size, flags)
#define vmalloc(size) kmalloc(size, GFP_KERNEL)
#define vmalloc_node(size, node) vmalloc(size)
#define vzalloc_node(size, node) kzalloc(size, GFP_KERNEL)
#define set_dev_node(dev, node) do { (void)(dev); (void)(node); } while (0)
#define vzalloc(size) kzalloc(size, GFP_KERNEL)
#define vmalloc_array(n, size) kmalloc_array(n, size, GFP_KERNEL)
#define vcalloc(n, size) kcalloc(n, size, GFP_KERNEL)
#define vfree(p) kfree(p)
/* kfree_rcu: the object goes in the RCU queue by its rcu_head. */
#define kfree_rcu(p, field) lkpi_kfree_rcu((p) ? &(p)->field : NULL, offsetof(__typeof__(*(p)), field))
#define kfree_rcu_mightsleep(p) do { lkpi_rcu_run(); kfree(p); } while (0)
#define kvfree_rcu(p, ...) kfree_rcu_mightsleep(p)
#define kmalloc_obj(p, flags) kmalloc(sizeof(*(p)), flags)
#define is_vmalloc_addr(p) false
unsigned long __get_free_pages(gfp_t flags, unsigned int order);
unsigned long get_zeroed_page(gfp_t flags);
#define __get_free_page(flags) __get_free_pages(flags, 0)
void free_pages(unsigned long addr, unsigned int order);
#define free_page(addr) free_pages(addr, 0)
static inline int get_order(unsigned long size) {
    int order = 0; size = (size - 1) >> PAGE_SHIFT; while (size) { ++order; size >>= 1; } return order;
}
struct kmem_cache;
struct kmem_cache* kmem_cache_create(const char* name, unsigned int size, unsigned int align, slab_flags_t flags,
                                     void (*ctor)(void*));
void kmem_cache_destroy(struct kmem_cache* c);
void* kmem_cache_alloc(struct kmem_cache* c, gfp_t flags);
void* kmem_cache_zalloc(struct kmem_cache* c, gfp_t flags);
void kmem_cache_free(struct kmem_cache* c, void* p);
#define SLAB_HWCACHE_ALIGN 0x2000u
#define SLAB_PANIC 0x40000u
#define SLAB_ACCOUNT 0
#define KMEM_CACHE(s, flags) kmem_cache_create(#s, sizeof(struct s), __alignof__(struct s), (flags), NULL)
/* devm_*: freed with the device, which Zandex never removes yet. */
struct device;
void* devm_kmalloc(struct device* dev, size_t size, gfp_t gfp);
void* devm_kzalloc(struct device* dev, size_t size, gfp_t gfp);
void devm_kfree(struct device* dev, const void* p);
#define devm_kcalloc(dev, n, size, gfp) devm_kzalloc(dev, array_size(n, size), gfp)
#define devm_kmalloc_array(dev, n, size, gfp) devm_kmalloc(dev, array_size(n, size), gfp)
char* devm_kstrdup(struct device* dev, const char* s, gfp_t gfp);
void* devm_kmemdup(struct device* dev, const void* src, size_t len, gfp_t gfp);

/* The scope-based cleanup helpers (linux/cleanup.h) drivers use. */
#define __cleanup(func) __attribute__((__cleanup__(func)))
#define DEFINE_FREE(_name, _type, _free) \
    static inline void __free_##_name(void* p) { _type _T = *(_type*)p; _free; }
#define __free(_name) __cleanup(__free_##_name)
#define no_free_ptr(p) ({ __typeof__(p) __ptr = (p); (p) = NULL; __ptr; })
#define return_ptr(p) return no_free_ptr(p)
#define retain_and_null_ptr(p) ((void)no_free_ptr(p))
DEFINE_FREE(kfree, void*, if (!IS_ERR_OR_NULL(_T)) kfree(_T))
DEFINE_FREE(kvfree, void*, if (!IS_ERR_OR_NULL(_T)) kvfree(_T))

/* ---- atomics -------------------------------------------------------------- */
#define ATOMIC_INIT(i) { (i) }
#define ATOMIC64_INIT(i) { (i) }
#define ATOMIC_LONG_INIT(i) { (i) }
static inline int atomic_read(const atomic_t* v) { return READ_ONCE(v->counter); }
static inline void atomic_set(atomic_t* v, int i) { WRITE_ONCE(v->counter, i); }
static inline int atomic_add_return(int i, atomic_t* v) { return __atomic_add_fetch(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline int atomic_sub_return(int i, atomic_t* v) { return __atomic_sub_fetch(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline int atomic_fetch_add(int i, atomic_t* v) { return __atomic_fetch_add(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline int atomic_fetch_sub(int i, atomic_t* v) { return __atomic_fetch_sub(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline int atomic_fetch_or(int i, atomic_t* v) { return __atomic_fetch_or(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline int atomic_fetch_and(int i, atomic_t* v) { return __atomic_fetch_and(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline void atomic_or(int i, atomic_t* v) { __atomic_fetch_or(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline void atomic_and(int i, atomic_t* v) { __atomic_fetch_and(&v->counter, i, __ATOMIC_SEQ_CST); }
#define atomic_add(i, v) ((void)atomic_add_return(i, v))
#define atomic_sub(i, v) ((void)atomic_sub_return(i, v))
#define atomic_inc(v) atomic_add(1, v)
#define atomic_dec(v) atomic_sub(1, v)
#define atomic_inc_return(v) atomic_add_return(1, v)
#define atomic_dec_return(v) atomic_sub_return(1, v)
#define atomic_fetch_inc(v) atomic_fetch_add(1, v)
#define atomic_fetch_dec(v) atomic_fetch_sub(1, v)
#define atomic_inc_and_test(v) (atomic_inc_return(v) == 0)
#define atomic_dec_and_test(v) (atomic_dec_return(v) == 0)
#define atomic_sub_and_test(i, v) (atomic_sub_return(i, v) == 0)
#define atomic_read_acquire atomic_read
#define atomic_set_release atomic_set
static inline int atomic_xchg(atomic_t* v, int n) { return __atomic_exchange_n(&v->counter, n, __ATOMIC_SEQ_CST); }
static inline int atomic_cmpxchg(atomic_t* v, int o, int n) {
    __atomic_compare_exchange_n(&v->counter, &o, n, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return o;
}
static inline bool atomic_try_cmpxchg(atomic_t* v, int* o, int n) {
    return __atomic_compare_exchange_n(&v->counter, o, n, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
static inline int atomic_add_unless(atomic_t* v, int a, int u) {
    int c = atomic_read(v);
    while (c != u && !atomic_try_cmpxchg(v, &c, c + a)) { }
    return c != u;
}
#define atomic_inc_not_zero(v) atomic_add_unless((v), 1, 0)
static inline bool atomic_dec_if_positive_b(atomic_t* v) { int c = atomic_read(v); return c > 0 && atomic_try_cmpxchg(v, &c, c - 1); }
static inline s64 atomic64_read(const atomic64_t* v) { return READ_ONCE(v->counter); }
static inline void atomic64_set(atomic64_t* v, s64 i) { WRITE_ONCE(v->counter, i); }
static inline s64 atomic64_add_return(s64 i, atomic64_t* v) { return __atomic_add_fetch(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline s64 atomic64_sub_return(s64 i, atomic64_t* v) { return __atomic_sub_fetch(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline s64 atomic64_fetch_add(s64 i, atomic64_t* v) { return __atomic_fetch_add(&v->counter, i, __ATOMIC_SEQ_CST); }
static inline s64 atomic64_xchg(atomic64_t* v, s64 n) { return __atomic_exchange_n(&v->counter, n, __ATOMIC_SEQ_CST); }
#define atomic64_add(i, v) ((void)atomic64_add_return(i, v))
#define atomic64_sub(i, v) ((void)atomic64_sub_return(i, v))
#define atomic64_inc(v) atomic64_add(1, v)
#define atomic64_dec(v) atomic64_sub(1, v)
#define atomic64_inc_return(v) atomic64_add_return(1, v)
#define atomic64_dec_return(v) atomic64_sub_return(1, v)
#define atomic_long_read atomic64_read
#define atomic_long_set atomic64_set
#define atomic_long_add atomic64_add
#define atomic_long_sub atomic64_sub
#define atomic_long_inc atomic64_inc
#define atomic_long_dec atomic64_dec
#define atomic_long_inc_return atomic64_inc_return
#define atomic_long_add_return atomic64_add_return
#define atomic_long_xchg atomic64_xchg
#define xchg(ptr, v) __atomic_exchange_n((ptr), (v), __ATOMIC_SEQ_CST)
#define cmpxchg(ptr, o, n) ({ __typeof__(*(ptr)) __o = (o); \
    __atomic_compare_exchange_n((ptr), &__o, (n), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); __o; })
#define try_cmpxchg(ptr, po, n) __atomic_compare_exchange_n((ptr), (po), (n), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)

typedef struct refcount_struct { atomic_t refs; } refcount_t;
#define REFCOUNT_INIT(n) { .refs = ATOMIC_INIT(n) }
static inline void refcount_set(refcount_t* r, int n) { atomic_set(&r->refs, n); }
static inline unsigned int refcount_read(const refcount_t* r) { return atomic_read(&r->refs); }
static inline void refcount_inc(refcount_t* r) { atomic_inc(&r->refs); }
static inline bool refcount_inc_not_zero(refcount_t* r) { return atomic_inc_not_zero(&r->refs); }
static inline void refcount_add(int i, refcount_t* r) { atomic_add(i, &r->refs); }
static inline bool refcount_dec_and_test(refcount_t* r) { return atomic_dec_and_test(&r->refs); }
#define refcount_dec_and_mutex_lock(r, m) (refcount_dec_and_test(r) ? (mutex_lock(m), true) : false)
static inline bool refcount_sub_and_test(int i, refcount_t* r) { return atomic_sub_and_test(i, &r->refs); }
static inline void refcount_dec(refcount_t* r) { atomic_dec(&r->refs); }
struct kref { refcount_t refcount; };
#define KREF_INIT(n) { .refcount = REFCOUNT_INIT(n) }
static inline void kref_init(struct kref* k) { refcount_set(&k->refcount, 1); }
static inline void kref_get(struct kref* k) { refcount_inc(&k->refcount); }
static inline unsigned int kref_read(const struct kref* k) { return refcount_read(&k->refcount); }
static inline int kref_put(struct kref* k, void (*release)(struct kref* kref)) {
    if (refcount_dec_and_test(&k->refcount)) { release(k); return 1; } return 0;
}
static inline int kref_get_unless_zero(struct kref* k) { return refcount_inc_not_zero(&k->refcount); }

/* ---- locks ------------------------------------------------------------------ */
typedef struct spinlock { int held; } spinlock_t;
typedef struct raw_spinlock { int held; } raw_spinlock_t;
typedef struct rwlock { int held; } rwlock_t;
#define __SPIN_LOCK_UNLOCKED(name) { 0 }
#define DEFINE_SPINLOCK(name) spinlock_t name = { 0 }
#define DEFINE_RAW_SPINLOCK(name) raw_spinlock_t name = { 0 }
#define DEFINE_RWLOCK(name) rwlock_t name = { 0 }
#define __RW_LOCK_UNLOCKED(name) { 0 }
#define spin_lock_init(l) ((l)->held = 0)
#define raw_spin_lock_init(l) ((l)->held = 0)
#define rwlock_init(l) ((l)->held = 0)
#define spin_lock(l) ((void)((l)->held++))
#define spin_unlock(l) ((void)((l)->held--))
#define spin_trylock(l) ((l)->held++, 1)
#define spin_lock_bh spin_lock
#define spin_unlock_bh spin_unlock
#define spin_trylock_bh spin_trylock
#define spin_lock_irq spin_lock
#define spin_unlock_irq spin_unlock
#define spin_lock_irqsave(l, f) do { (f) = 0; spin_lock(l); } while (0)
#define spin_unlock_irqrestore(l, f) do { (void)(f); spin_unlock(l); } while (0)
#define spin_lock_nested(l, s) spin_lock(l)
#define spin_lock_irqsave_nested(l, f, s) spin_lock_irqsave(l, f)
#define spin_is_locked(l) ((l)->held != 0)
#define assert_spin_locked(l) do { } while (0)
#define raw_spin_lock spin_lock
#define raw_spin_unlock spin_unlock
#define raw_spin_lock_irqsave spin_lock_irqsave
#define raw_spin_unlock_irqrestore spin_unlock_irqrestore
#define raw_spin_lock_irq spin_lock_irq
#define raw_spin_unlock_irq spin_unlock_irq
#define read_lock spin_lock
#define read_unlock spin_unlock
#define write_lock spin_lock
#define write_unlock spin_unlock
#define read_lock_bh spin_lock
#define read_unlock_bh spin_unlock
#define write_lock_bh spin_lock
#define write_unlock_bh spin_unlock
#define read_lock_irqsave spin_lock_irqsave
#define read_unlock_irqrestore spin_unlock_irqrestore
#define write_lock_irqsave spin_lock_irqsave
#define write_unlock_irqrestore spin_unlock_irqrestore
#define write_lock_irq spin_lock
#define write_unlock_irq spin_unlock
#define local_irq_save(f) ((f) = 0)
#define local_irq_restore(f) ((void)(f))
#define local_irq_disable() do { } while (0)
#define local_irq_enable() do { } while (0)
#define local_bh_disable() do { } while (0)
#define local_bh_enable() do { } while (0)
#define preempt_disable() do { } while (0)
#define preempt_enable() do { } while (0)
#define migrate_disable() do { } while (0)
#define migrate_enable() do { } while (0)
#define in_interrupt() (lkpi_in_irq != 0)
#define in_irq() (lkpi_in_irq != 0)
#define in_hardirq() (lkpi_in_irq != 0)
#define in_softirq() 0
#define in_serving_softirq() 0
#define in_task() (lkpi_in_irq == 0)
#define in_atomic() 1
#define irqs_disabled() 1
#define smp_processor_id() 0
#define raw_smp_processor_id() 0
#define get_cpu() 0
#define put_cpu() do { } while (0)
#define num_online_cpus() 1
#define num_possible_cpus() 1
#define nr_cpu_ids 1
#define for_each_possible_cpu(cpu) for ((cpu) = 0; (cpu) < 1; ++(cpu))
#define for_each_online_cpu(cpu) for ((cpu) = 0; (cpu) < 1; ++(cpu))
#define cpu_online(c) ((c) == 0)
#define NUMA_NO_NODE (-1)
#define dev_to_node(d) NUMA_NO_NODE
#define cpu_to_node(c) 0
/* "User" buffers reach the layer as kernel copies (the ioctl paths copy them
 * in and out), so these are plain copies that never fault. */
static inline unsigned long copy_from_user(void* to, const void __user* from, unsigned long n) {
    memcpy(to, (const void*)from, n); return 0;
}
static inline unsigned long copy_to_user(void __user* to, const void* from, unsigned long n) {
    memcpy((void*)to, from, n); return 0;
}
/* CPU masks: one CPU (the layer runs on whichever CPU the kernel calls it on) */
typedef struct cpumask { unsigned long bits[1]; } cpumask_t;
#define cpumask_bits(m) ((m)->bits)
static inline void cpumask_set_cpu(unsigned int c, struct cpumask* m) { m->bits[0] |= 1UL << (c & 63); }
static inline void cpumask_clear_cpu(unsigned int c, struct cpumask* m) { m->bits[0] &= ~(1UL << (c & 63)); }
static inline bool cpumask_test_cpu(int c, const struct cpumask* m) { return (m->bits[0] >> (c & 63)) & 1; }
static inline void cpumask_clear(struct cpumask* m) { m->bits[0] = 0; }
static inline void cpumask_copy(struct cpumask* d, const struct cpumask* s) { *d = *s; }
static inline bool cpumask_empty(const struct cpumask* m) { return m->bits[0] == 0; }
static inline unsigned int cpumask_weight(const struct cpumask* m) { return (unsigned int)__builtin_popcountl(m->bits[0]); }
static inline unsigned int cpumask_first(const struct cpumask* m) { return m->bits[0] ? (unsigned int)__builtin_ctzl(m->bits[0]) : 1; }
#define cpumask_local_spread(i, node) 0U
extern int lkpi_in_irq;
struct mutex { int held; };
#define DEFINE_MUTEX(name) struct mutex name = { 0 }
#define __MUTEX_INITIALIZER(name) { 0 }
#define mutex_init(m) ((m)->held = 0)
#define mutex_destroy(m) do { } while (0)
#define mutex_lock(m) ((void)((m)->held++))
#define mutex_lock_nested(m, s) mutex_lock(m)
#define mutex_lock_interruptible(m) (mutex_lock(m), 0)
#define mutex_lock_killable(m) (mutex_lock(m), 0)
#define mutex_trylock(m) ((m)->held++, 1)
#define mutex_unlock(m) ((void)((m)->held--))
#define mutex_is_locked(m) ((m)->held != 0)
#define devm_mutex_init(dev, m) (mutex_init(m), 0)
struct rw_semaphore { int held; };
#define DECLARE_RWSEM(name) struct rw_semaphore name = { 0 }
#define init_rwsem(s) ((s)->held = 0)
#define down_read(s) ((void)(s))
#define up_read(s) ((void)(s))
#define down_write(s) ((void)(s))
#define up_write(s) ((void)(s))
struct semaphore { int count; };
#define sema_init(s, n) ((s)->count = (n))
/* functions, not macros: r8152 has an ops member named up */
static inline void down(struct semaphore* s) { s->count--; }
static inline void up(struct semaphore* s) { s->count++; }
#define down_interruptible(s) (down(s), 0)
#define down_trylock(s) (down(s), 0)
typedef struct seqcount { unsigned sequence; } seqcount_t;
typedef struct { unsigned sequence; spinlock_t lock; } seqlock_t;
#define seqcount_init(s) ((s)->sequence = 0)
#define seqlock_init(s) ((s)->sequence = 0)
#define read_seqbegin(s) ((s)->sequence)
#define read_seqretry(s, start) 0
#define write_seqlock(s) ((s)->sequence++)
#define write_sequnlock(s) ((s)->sequence++)
#define write_seqlock_bh write_seqlock
#define write_sequnlock_bh write_sequnlock
#define write_seqcount_begin(s) ((s)->sequence++)
#define write_seqcount_end(s) ((s)->sequence++)
#define read_seqcount_begin(s) ((s)->sequence)
#define read_seqcount_retry(s, start) 0
struct u64_stats_sync { int unused; };
#define u64_stats_init(s) do { } while (0)
#define u64_stats_update_begin(s) do { (void)(s); } while (0)
#define u64_stats_update_end(s) do { (void)(s); } while (0)
#define u64_stats_update_begin_irqsave(s) ({ (void)(s); 0UL; })
#define u64_stats_update_end_irqrestore(s, f) do { (void)(s); (void)(f); } while (0)
#define u64_stats_fetch_begin(s) ({ (void)(s); 0U; })
#define u64_stats_fetch_retry(s, start) ({ (void)(s); (void)(start); 0; })
typedef struct { u64 v; } u64_stats_t;
#define u64_stats_read(p) ((p)->v)
#define u64_stats_set(p, val) ((p)->v = (val))
#define u64_stats_add(p, val) ((p)->v += (val))
#define u64_stats_inc(p) ((p)->v++)

/* RCU: readers never race a writer here. */
#define rcu_read_lock() do { } while (0)
#define rcu_read_unlock() do { } while (0)
#define rcu_read_lock_bh() do { } while (0)
#define rcu_read_unlock_bh() do { } while (0)
#define rcu_read_lock_held() 1
#define rcu_dereference(p) (p)
#define rcu_dereference_bh(p) (p)
#define rcu_dereference_raw(p) (p)
#define rcu_dereference_check(p, c) (p)
#define rcu_dereference_protected(p, c) (p)
#define rcu_dereference_rtnl(p) (p)
#define rtnl_dereference(p) (p)
#define rcu_access_pointer(p) (p)
#define rcu_assign_pointer(p, v) ((p) = (v))
#define RCU_INIT_POINTER(p, v) ((p) = (v))
#define rcu_replace_pointer(p, v, c) ({ __typeof__(p) __o = (p); (p) = (v); __o; })
#define rcu_replace_pointer_rtnl(p, v) rcu_replace_pointer(p, v, 1)
/* Callbacks wait for the layer's next pump at its outer level (or a
 * synchronize_rcu), so a reader up the same call chain never sees its object
 * freed under it. */
void call_rcu(struct callback_head* head, void (*func)(struct callback_head*));
void lkpi_rcu_run(void);
#define synchronize_rcu() lkpi_rcu_run()
#define synchronize_rcu_expedited() lkpi_rcu_run()
#define synchronize_net() lkpi_rcu_run()
#define synchronize_irq(irq) do { } while (0)
#define rcu_barrier() lkpi_rcu_run()
#define rcu_head_init(h) ((h)->func = (void (*)(struct callback_head*))~0UL)
#define rcu_head_after_call_rcu(h, f) ((h)->func == (f))
void lkpi_kfree_rcu(struct callback_head* head, unsigned long offset);

/* ---- time ------------------------------------------------------------------- */
#define HZ 1000
#define USER_HZ 100
#define NSEC_PER_USEC 1000L
#define NSEC_PER_MSEC 1000000L
#define NSEC_PER_SEC 1000000000L
#define USEC_PER_MSEC 1000L
#define USEC_PER_SEC 1000000L
#define MSEC_PER_SEC 1000L
#define MAX_JIFFY_OFFSET ((LONG_MAX >> 1) - 1)
/* jiffies is a variable, as Linux code names fields after it too: refreshed
 * by lkpi_jiffies() at every entry into the layer (its tick, netlink, the
 * NetDevice ops), every delay and cpu_relax(), so polling loops still see it
 * move. One jiffy is a millisecond (HZ 1000). */
extern volatile unsigned long jiffies;

/* Linux's system state: always running here (drivers test it in shutdown). */
enum system_states {
    SYSTEM_BOOTING, SYSTEM_SCHEDULING, SYSTEM_FREEING_INITMEM, SYSTEM_RUNNING,
    SYSTEM_HALT, SYSTEM_POWER_OFF, SYSTEM_RESTART, SYSTEM_SUSPEND,
};
#define system_state SYSTEM_RUNNING
unsigned long lkpi_jiffies(void);
#define jiffies_64 ((u64)jiffies)
#define get_jiffies_64() ((u64)lkpi_jiffies())
#define INITIAL_JIFFIES 0
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define time_before(a, b) time_after(b, a)
#define time_after_eq(a, b) ((long)((a) - (b)) >= 0)
#define time_before_eq(a, b) time_after_eq(b, a)
#define time_in_range(a, b, c) (time_after_eq(a, b) && time_before_eq(a, c))
#define time_is_before_jiffies(a) time_after(jiffies, a)
#define time_is_after_jiffies(a) time_before(jiffies, a)
#define time_is_before_eq_jiffies(a) time_after_eq(jiffies, a)
#define time_is_after_eq_jiffies(a) time_before_eq(jiffies, a)
#define time_after64 time_after
#define time_before64 time_before
static inline unsigned long msecs_to_jiffies(unsigned int m) { return m; }
static inline unsigned long usecs_to_jiffies(unsigned int u) { return (u + 999) / 1000; }
static inline unsigned long nsecs_to_jiffies(u64 n) { return (unsigned long)((n + 999999) / 1000000); }
static inline unsigned int jiffies_to_msecs(unsigned long j) { return (unsigned int)j; }
static inline unsigned int jiffies_to_usecs(unsigned long j) { return (unsigned int)(j * 1000); }
static inline u64 jiffies_to_nsecs(unsigned long j) { return (u64)j * 1000000; }
static inline unsigned long round_jiffies(unsigned long j) { return j; }
static inline unsigned long round_jiffies_relative(unsigned long j) { return j; }
static inline unsigned long round_jiffies_up(unsigned long j) { return j; }
static inline unsigned long round_jiffies_up_relative(unsigned long j) { return j; }
#define secs_to_jiffies(s) ((unsigned long)(s) * HZ)
u64 ktime_get_ns(void);
#define ktime_get() ((ktime_t)ktime_get_ns())
#define ktime_get_raw() ktime_get()
#define ktime_get_boottime() ktime_get()
#define ktime_get_boottime_ns() ktime_get_ns()
#define ktime_get_real() ktime_get()
#define ktime_get_real_ns() ktime_get_ns()
#define ktime_get_mono_fast_ns() ktime_get_ns()
#define ktime_get_boot_fast_ns() ktime_get_ns()
#define ktime_get_seconds() ((time64_t)(ktime_get_ns() / NSEC_PER_SEC))
#define ktime_get_real_seconds() ktime_get_seconds()
#define ktime_get_boottime_seconds() ktime_get_seconds()
#define local_clock() ktime_get_ns()
#define sched_clock() ktime_get_ns()
#define ktime_to_ns(t) ((s64)(t))
#define ktime_to_us(t) ((s64)(t) / 1000)
#define ktime_to_ms(t) ((s64)(t) / 1000000)
#define ns_to_ktime(n) ((ktime_t)(n))
#define ms_to_ktime(m) ((ktime_t)(m) * NSEC_PER_MSEC)
#define us_to_ktime(u) ((ktime_t)(u) * NSEC_PER_USEC)
#define ktime_add(a, b) ((a) + (b))
#define ktime_sub(a, b) ((a) - (b))
#define ktime_add_ns(a, n) ((a) + (n))
#define ktime_add_us(a, u) ((a) + (ktime_t)(u) * 1000)
#define ktime_add_ms(a, m) ((a) + (ktime_t)(m) * 1000000)
#define ktime_us_delta(a, b) (((a) - (b)) / 1000)
#define ktime_ms_delta(a, b) (((a) - (b)) / 1000000)
#define ktime_compare(a, b) ((a) < (b) ? -1 : (a) > (b) ? 1 : 0)
#define ktime_after(a, b) ((a) > (b))
#define ktime_before(a, b) ((a) < (b))
#define ktime_set(s, ns) ((ktime_t)(s) * NSEC_PER_SEC + (ns))
#define ktime_divns(k, d) ((s64)(k) / (d))
#define KTIME_MAX ((s64)~((u64)1 << 63))
struct timespec64 { time64_t tv_sec; long tv_nsec; };
static inline struct timespec64 ns_to_timespec64(s64 n) { struct timespec64 t = { n / NSEC_PER_SEC, n % NSEC_PER_SEC }; return t; }
#define ktime_to_timespec64(k) ns_to_timespec64(k)
#define ktime_get_ts64(ts) (*(ts) = ns_to_timespec64(ktime_get_ns()))
#define ktime_get_real_ts64(ts) ktime_get_ts64(ts)
static inline s64 timespec64_to_ns(const struct timespec64* ts) { return (s64)ts->tv_sec * NSEC_PER_SEC + ts->tv_nsec; }
typedef int clockid_t;

void udelay(unsigned long usecs);
void ndelay(unsigned long nsecs);
void mdelay(unsigned long msecs);
void msleep(unsigned int msecs);
unsigned long msleep_interruptible(unsigned int msecs);
void usleep_range(unsigned long min, unsigned long max);
#define usleep_range_state(min, max, s) usleep_range(min, max)
#define fsleep(us) usleep_range(us, us)
#define ssleep(s) msleep((s) * 1000)
long schedule_timeout(long timeout);
#define schedule_timeout_interruptible schedule_timeout
#define schedule_timeout_uninterruptible schedule_timeout
#define schedule_timeout_killable schedule_timeout
#define schedule_timeout_idle schedule_timeout
#define schedule() schedule_timeout(1)
#define cond_resched() do { } while (0)
#define need_resched() false
#define yield() do { } while (0)
#define signal_pending(t) 0
#define fatal_signal_pending(t) 0
#define set_current_state(s) do { } while (0)
#define __set_current_state(s) do { } while (0)
#define TASK_RUNNING 0
#define TASK_INTERRUPTIBLE 1
#define TASK_UNINTERRUPTIBLE 2
#define TASK_IDLE 0x402
#define TASK_COMM_LEN 16
struct task_struct { int pid; char comm[TASK_COMM_LEN]; };
extern struct task_struct lkpi_current_task;
#define current (&lkpi_current_task)
#define read_poll_timeout(op, val, cond, sleep_us, timeout_us, sleep_before_read, args...) ({ \
    u64 __timeout_us = (timeout_us); u64 __end = ktime_get_ns() + __timeout_us * 1000; \
    if (sleep_before_read && (sleep_us)) udelay(sleep_us); \
    for (;;) { (val) = op(args); if (cond) break; \
        if (__timeout_us && ktime_get_ns() > __end) { (val) = op(args); break; } \
        if (sleep_us) udelay(sleep_us); else cpu_relax(); } \
    (cond) ? 0 : -ETIMEDOUT; })
#define read_poll_timeout_atomic(op, val, cond, delay_us, timeout_us, delay_before_read, args...) \
    read_poll_timeout(op, val, cond, delay_us, timeout_us, delay_before_read, args)
#define readx_poll_timeout(op, addr, val, cond, sleep_us, timeout_us) \
    read_poll_timeout(op, val, cond, sleep_us, timeout_us, false, addr)
#define readx_poll_timeout_atomic readx_poll_timeout
#define readl_poll_timeout(addr, val, cond, delay_us, timeout_us) \
    read_poll_timeout(readl, val, cond, delay_us, timeout_us, false, addr)
#define readl_poll_timeout_atomic readl_poll_timeout

/* ---- timers --------------------------------------------------------------- */
struct timer_list {
    struct list_head entry;
    unsigned long expires;
    void (*function)(struct timer_list*);
    u32 flags;
    bool pending;
};
#define TIMER_IRQSAFE 0x00200000
#define TIMER_DEFERRABLE 0x00080000
void timer_setup(struct timer_list* timer, void (*fn)(struct timer_list*), unsigned int flags);
#define timer_setup_on_stack timer_setup
#define destroy_timer_on_stack(t) do { } while (0)
#define DEFINE_TIMER(name, fn) struct timer_list name = { .function = (fn) }
int mod_timer(struct timer_list* timer, unsigned long expires);
#define mod_timer_pending(t, e) (timer_pending(t) ? mod_timer(t, e) : 0)
void add_timer(struct timer_list* timer);
int del_timer(struct timer_list* timer);
#define del_timer_sync del_timer
#define timer_delete del_timer
#define timer_delete_sync del_timer
#define timer_shutdown_sync del_timer
#define timer_shutdown del_timer
#define try_to_del_timer_sync del_timer
static inline int timer_pending(const struct timer_list* t) { return t->pending; }
#define from_timer(var, callback_timer, timer_fieldname) \
    container_of(callback_timer, __typeof__(*var), timer_fieldname)
#define timer_container_of from_timer

struct hrtimer;
enum hrtimer_restart { HRTIMER_NORESTART, HRTIMER_RESTART };
enum hrtimer_mode { HRTIMER_MODE_ABS = 0, HRTIMER_MODE_REL = 1, HRTIMER_MODE_PINNED = 2, HRTIMER_MODE_SOFT = 4,
    HRTIMER_MODE_HARD = 8, HRTIMER_MODE_REL_SOFT = 5, HRTIMER_MODE_ABS_SOFT = 4, HRTIMER_MODE_REL_HARD = 9,
    HRTIMER_MODE_ABS_HARD = 8 };
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_BOOTTIME 7
struct hrtimer {
    struct list_head entry;
    ktime_t expires;
    enum hrtimer_restart (*function)(struct hrtimer*);
    bool pending;
};
void hrtimer_init(struct hrtimer* t, int clock, enum hrtimer_mode mode);
void hrtimer_setup(struct hrtimer* t, enum hrtimer_restart (*fn)(struct hrtimer*), int clock, enum hrtimer_mode mode);
void hrtimer_start(struct hrtimer* t, ktime_t time, enum hrtimer_mode mode);
int hrtimer_cancel(struct hrtimer* t);
#define hrtimer_try_to_cancel hrtimer_cancel
static inline bool hrtimer_active(const struct hrtimer* t) { return t->pending; }
static inline bool hrtimer_is_queued(const struct hrtimer* t) { return t->pending; }
u64 hrtimer_forward_now(struct hrtimer* t, ktime_t interval);
u64 hrtimer_forward(struct hrtimer* t, ktime_t now, ktime_t interval);
#define hrtimer_get_expires(t) ((t)->expires)
#define hrtimer_set_expires(t, e) ((t)->expires = (e))
#define hrtimer_start_range_ns(t, tim, delta, mode) hrtimer_start(t, tim, mode)
#define hrtimer_cb_get_time(t) ktime_get()

/* ---- work ------------------------------------------------------------------- */
struct work_struct;
typedef void (*work_func_t)(struct work_struct* work);
struct work_struct {
    struct list_head entry;
    work_func_t func;
    unsigned long data;
    bool pending;
    bool running;
};
struct delayed_work {
    struct work_struct work;
    struct timer_list timer;
    struct workqueue_struct* wq;
};
struct rcu_work { struct work_struct work; struct workqueue_struct* wq; };
struct workqueue_struct { char name[32]; int flags; };
extern struct workqueue_struct* system_wq;
extern struct workqueue_struct* system_highpri_wq;
extern struct workqueue_struct* system_long_wq;
extern struct workqueue_struct* system_unbound_wq;
extern struct workqueue_struct* system_freezable_wq;
extern struct workqueue_struct* system_power_efficient_wq;
extern struct workqueue_struct* system_freezable_power_efficient_wq;
extern struct workqueue_struct* system_bh_wq;
#define WQ_UNBOUND 0x2
#define WQ_FREEZABLE 0x4
#define WQ_MEM_RECLAIM 0x8
#define WQ_HIGHPRI 0x10
#define WQ_CPU_INTENSIVE 0x20
#define WQ_SYSFS 0x40
#define WQ_POWER_EFFICIENT 0x80
#define WQ_BH 0x1
#define __WQ_ORDERED 0x10000
#define WQ_MAX_ACTIVE 512
void lkpi_init_work(struct work_struct* w, work_func_t fn);
void lkpi_init_delayed_work(struct delayed_work* w, work_func_t fn);
#define INIT_WORK(w, fn) lkpi_init_work((w), (fn))
#define INIT_WORK_ONSTACK INIT_WORK
#define INIT_DELAYED_WORK(w, fn) lkpi_init_delayed_work((w), (fn))
#define INIT_DEFERRABLE_WORK INIT_DELAYED_WORK
#define INIT_DELAYED_WORK_ONSTACK INIT_DELAYED_WORK
#define INIT_RCU_WORK(w, fn) lkpi_init_work(&(w)->work, (fn))
#define DECLARE_WORK(n, f) struct work_struct n = { .entry = LIST_HEAD_INIT(n.entry), .func = (f) }
#define DECLARE_DELAYED_WORK(n, f) struct delayed_work n = { .work = { .entry = LIST_HEAD_INIT(n.work.entry), .func = (f) } }
#define destroy_work_on_stack(w) do { } while (0)
#define destroy_delayed_work_on_stack(w) do { } while (0)
struct workqueue_struct* alloc_workqueue(const char* fmt, unsigned int flags, int max_active, ...);
#define alloc_ordered_workqueue(fmt, flags, args...) alloc_workqueue(fmt, (flags) | __WQ_ORDERED, 1, ##args)
#define create_singlethread_workqueue(name) alloc_workqueue("%s", __WQ_ORDERED, 1, name)
#define create_workqueue(name) alloc_workqueue("%s", 0, 1, name)
#define create_freezable_workqueue(name) alloc_workqueue("%s", 0, 1, name)
void destroy_workqueue(struct workqueue_struct* wq);
void flush_workqueue(struct workqueue_struct* wq);
#define drain_workqueue flush_workqueue
bool queue_work(struct workqueue_struct* wq, struct work_struct* work);
#define queue_work_on(cpu, wq, w) queue_work(wq, w)
bool queue_delayed_work(struct workqueue_struct* wq, struct delayed_work* dwork, unsigned long delay);
#define queue_delayed_work_on(cpu, wq, w, d) queue_delayed_work(wq, w, d)
bool mod_delayed_work(struct workqueue_struct* wq, struct delayed_work* dwork, unsigned long delay);
#define queue_rcu_work(wq, w) queue_work(wq, &(w)->work)
#define schedule_work(w) queue_work(system_wq, w)
#define schedule_delayed_work(w, d) queue_delayed_work(system_wq, w, d)
#define schedule_work_on(cpu, w) queue_work(system_wq, w)
bool cancel_work_sync(struct work_struct* work);
bool cancel_work(struct work_struct* work);
bool cancel_delayed_work(struct delayed_work* dwork);
bool cancel_delayed_work_sync(struct delayed_work* dwork);
#define disable_work_sync cancel_work_sync
#define disable_delayed_work_sync cancel_delayed_work_sync
#define cancel_rcu_work(w) cancel_work_sync(&(w)->work)
bool flush_work(struct work_struct* work);
bool flush_delayed_work(struct delayed_work* dwork);
#define flush_rcu_work(w) flush_work(&(w)->work)
#define flush_scheduled_work() flush_workqueue(system_wq)
static inline bool work_pending(const struct work_struct* w) { return w->pending; }
static inline bool delayed_work_pending(const struct delayed_work* w) { return w->work.pending || w->timer.pending; }
#define WORK_BUSY_PENDING (1U << 0)
#define WORK_BUSY_RUNNING (1U << 1)
#define work_busy(w) (((w)->pending ? WORK_BUSY_PENDING : 0U) | ((w)->running ? WORK_BUSY_RUNNING : 0U))
static inline struct delayed_work* to_delayed_work(struct work_struct* work) {
    return container_of(work, struct delayed_work, work);
}
#define to_rcu_work(w) container_of(w, struct rcu_work, work)
#define current_work() ((struct work_struct*)0)

struct tasklet_struct {
    struct tasklet_struct* next;
    unsigned long state;
    atomic_t count;
    bool use_callback;
    union { void (*func)(unsigned long data); void (*callback)(struct tasklet_struct* t); };
    unsigned long data;
    struct work_struct work;
};
void tasklet_init(struct tasklet_struct* t, void (*func)(unsigned long), unsigned long data);
void tasklet_setup(struct tasklet_struct* t, void (*callback)(struct tasklet_struct*));
void tasklet_schedule(struct tasklet_struct* t);
#define tasklet_hi_schedule tasklet_schedule
void tasklet_kill(struct tasklet_struct* t);
#define tasklet_disable(t) atomic_inc(&(t)->count)
#define tasklet_enable(t) atomic_dec(&(t)->count)
#define tasklet_disable_nosync tasklet_disable
#define from_tasklet(var, callback_tasklet, tasklet_fieldname) \
    container_of(callback_tasklet, __typeof__(*var), tasklet_fieldname)

/* ---- completions and wait queues --------------------------------------------- */
struct completion { unsigned int done; };
#define COMPLETION_INITIALIZER(work) { 0 }
#define DECLARE_COMPLETION(work) struct completion work = { 0 }
#define DECLARE_COMPLETION_ONSTACK(work) DECLARE_COMPLETION(work)
static inline void init_completion(struct completion* x) { x->done = 0; }
static inline void reinit_completion(struct completion* x) { x->done = 0; }
void complete(struct completion* x);
void complete_all(struct completion* x);
void wait_for_completion(struct completion* x);
unsigned long wait_for_completion_timeout(struct completion* x, unsigned long timeout);
#define wait_for_completion_interruptible(x) (wait_for_completion(x), 0)
#define wait_for_completion_killable(x) (wait_for_completion(x), 0)
#define wait_for_completion_interruptible_timeout(x, t) ((long)wait_for_completion_timeout(x, t))
#define wait_for_completion_killable_timeout(x, t) ((long)wait_for_completion_timeout(x, t))
#define wait_for_completion_io_timeout wait_for_completion_timeout
static inline bool completion_done(struct completion* x) { return x->done != 0; }
static inline bool try_wait_for_completion(struct completion* x) { if (!x->done) return false; x->done--; return true; }

struct wait_queue_head { int waiters; };
typedef struct wait_queue_head wait_queue_head_t;
#define DECLARE_WAIT_QUEUE_HEAD(name) wait_queue_head_t name = { 0 }
#define __WAIT_QUEUE_HEAD_INITIALIZER(name) { 0 }
#define init_waitqueue_head(wq) ((wq)->waiters = 0)
#define wake_up(wq) do { (void)(wq); } while (0)
#define wake_up_all(wq) wake_up(wq)
#define wake_up_interruptible(wq) wake_up(wq)
#define wake_up_interruptible_all(wq) wake_up(wq)
#define waitqueue_active(wq) 0
#define wq_has_sleeper(wq) 0
/* Spins, running the layer's pending timers, work and NAPI. */
bool lkpi_wait_until(bool (*cond)(void* arg), void* arg, unsigned long timeout_jiffies);
void lkpi_pump(void);
#define wait_event_timeout(wq, condition, timeout) ({ \
    unsigned long __end = jiffies + (timeout); long __ret = 1; \
    while (!(condition)) { if (time_after(jiffies, __end)) { __ret = 0; break; } lkpi_pump(); udelay(50); } \
    if (__ret) { long __left = (long)(__end - jiffies); __ret = __left > 0 ? __left : 1; } __ret; })
#define wait_event(wq, condition) do { while (!(condition)) { lkpi_pump(); udelay(50); } } while (0)
#define wait_event_interruptible(wq, condition) ({ wait_event(wq, condition); 0; })
#define wait_event_killable(wq, condition) ({ wait_event(wq, condition); 0; })
#define wait_event_interruptible_timeout wait_event_timeout
#define wait_event_killable_timeout wait_event_timeout
#define wait_event_idle(wq, condition) wait_event(wq, condition)
#define wait_var_event(var, condition) wait_event(0, condition)
#define wake_up_var(var) do { } while (0)
/* Waiters spin (above), so a wait-queue entry is only a name. */
struct wait_queue_entry { int unused; };
typedef struct wait_queue_entry wait_queue_entry_t;
#define DECLARE_WAITQUEUE(name, tsk) struct wait_queue_entry name = { 0 }
#define add_wait_queue(wq, entry) do { (void)(wq); (void)(entry); } while (0)
#define remove_wait_queue(wq, entry) do { (void)(wq); (void)(entry); } while (0)
#define wait_on_bit(word, bit, mode) ({ while (test_bit(bit, word)) { lkpi_pump(); udelay(50); } 0; })
#define wake_up_bit(word, bit) do { } while (0)

/* ---- misc ------------------------------------------------------------------- */
u32 get_random_u32(void);
u16 get_random_u16(void);
u8 get_random_u8(void);
u64 get_random_u64(void);
void get_random_bytes(void* buf, size_t len);
#define get_random_long() ((unsigned long)get_random_u64())
#define prandom_u32() get_random_u32()
#define get_random_u32_below(c) (get_random_u32() % (c))
#define get_random_u32_inclusive(lo, hi) ((lo) + get_random_u32() % ((hi) - (lo) + 1))
#define prandom_u32_max(c) get_random_u32_below(c)
#define prandom_bytes(b, l) get_random_bytes(b, l)
static inline void eth_random_addr(u8* addr) { get_random_bytes(addr, 6); addr[0] &= 0xfe; addr[0] |= 0x02; }
u32 crc32_le(u32 crc, const unsigned char* p, size_t len);
u32 crc32_be(u32 crc, const unsigned char* p, size_t len);
#define crc32(seed, data, length) crc32_le(seed, (const unsigned char*)(data), length)
u16 crc_ccitt(u16 crc, const u8* buffer, size_t len);
u8 crc8(const u8* table, const u8* pdata, size_t nbytes, u8 crc);
void sort(void* base, size_t num, size_t size, int (*cmp)(const void*, const void*), void (*swap)(void*, void*, int));
void* bsearch(const void* key, const void* base, size_t num, size_t size, int (*cmp)(const void*, const void*));

struct kernel_param;
#define NETLINK_URELEASE 0x0001   /* netlink_register_notifier: a socket closed */
/* No speculation to bound: the index, or 0 when it is out of range. */
#define array_index_nospec(index, size) ((typeof(index))((index) < (size) ? (index) : 0))
#define array_index_mask_nospec(index, size) ((unsigned long)((index) < (size) ? ~0UL : 0UL))

struct notifier_block {
    int (*notifier_call)(struct notifier_block* nb, unsigned long action, void* data);
    struct notifier_block* next;
    int priority;
};
#define NOTIFY_DONE 0x0000
#define NOTIFY_OK 0x0001
#define NOTIFY_STOP_MASK 0x8000
#define NOTIFY_BAD (NOTIFY_STOP_MASK | 0x0002)
#define NOTIFY_STOP (NOTIFY_OK | NOTIFY_STOP_MASK)
static inline int notifier_from_errno(int err) { return err ? (NOTIFY_STOP_MASK | (NOTIFY_OK - err)) : NOTIFY_OK; }
static inline int notifier_to_errno(int ret) { ret &= ~NOTIFY_STOP_MASK; return ret > NOTIFY_OK ? NOTIFY_OK - ret : 0; }

#define IS_BUILTIN_LKPI 1
/* debugfs is not built: its directories are never made, but code reads them. */
struct dentry { struct dentry* d_parent; void* d_inode; };
/* uname: what Linux code reports as the kernel's release. */
#include <linux/utsname.h>
struct new_utsname* init_utsname(void);
#define utsname init_utsname
#define capable(cap) 1
#define ns_capable(ns, cap) 1
#define CAP_NET_ADMIN 12
#define CAP_NET_RAW 13
#define CAP_SYS_ADMIN 21

#endif
