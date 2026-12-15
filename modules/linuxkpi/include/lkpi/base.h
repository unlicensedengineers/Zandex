/* SPDX-License-Identifier: GPL-2.0 */
/* Compiler attributes, kernel.h's helpers, byte order, bit operations, lists. */
#ifndef _LKPI_BASE_H
#define _LKPI_BASE_H

#include <linux/types.h>

/* ---- compiler ---------------------------------------------------------- */
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define __always_inline inline __attribute__((always_inline))
#define noinline __attribute__((noinline))
#define __noreturn __attribute__((noreturn))
#define __packed __attribute__((packed))
#define __aligned(x) __attribute__((aligned(x)))
#define __maybe_unused __attribute__((unused))
#define __always_unused __attribute__((unused))
#define __used __attribute__((used))
#define __unused __attribute__((unused))
#define __cold __attribute__((cold))
#define __hot
#define __pure __attribute__((pure))
#define __weak __attribute__((weak))
#define __printf(a, b) __attribute__((format(printf, a, b)))
#define __must_check __attribute__((warn_unused_result))
#define __section(s) __attribute__((section(s)))
#define __counted_by(x)
#define __counted_by_le(x)
#define __nonstring
#define __randomize_layout
#define __no_randomize_layout
#define __read_mostly
#define __ro_after_init
#define __cacheline_aligned __attribute__((aligned(64)))
#define __cacheline_aligned_in_smp __attribute__((aligned(64)))
#define ____cacheline_aligned __attribute__((aligned(64)))
#define ____cacheline_aligned_in_smp __attribute__((aligned(64)))
#define ____cacheline_internodealigned_in_smp __attribute__((aligned(64)))
#define __init
#define __exit
#define __initdata
#define __initconst
#define __exitdata
#define __devinit
#define __devexit
#define __devinitdata
#define __refdata
#define __ref
#define __visible
#define __rcu
#define __iomem
#define __force
#define __user
#define __cpuidle
#define notrace
#define asmlinkage
#define fallthrough __attribute__((__fallthrough__))
#define inline inline
#define __inline__ inline
#define __inline inline
#define __stringify_1(x...) #x
#define __stringify(x...) __stringify_1(x)
#define __MODULE_STRING(x) __stringify(x)
#define prefetch(x) __builtin_prefetch(x)
#define prefetchw(x) __builtin_prefetch(x, 1)
#define ___PASTE(a, b) a##b
#define __PASTE(a, b) ___PASTE(a, b)
#define __UNIQUE_ID(prefix) __PASTE(__PASTE(__UNIQUE_ID_, prefix), __COUNTER__)
#define barrier() __asm__ __volatile__("" ::: "memory")
#define barrier_data(p) __asm__ __volatile__("" : : "r"(p) : "memory")
#define mb() __asm__ __volatile__("mfence" ::: "memory")
#define rmb() __asm__ __volatile__("lfence" ::: "memory")
#define wmb() __asm__ __volatile__("sfence" ::: "memory")
#define smp_mb() mb()
#define smp_rmb() barrier()
#define smp_wmb() barrier()
#define dma_rmb() barrier()
#define dma_wmb() barrier()
#define dma_mb() mb()
#define smp_mb__before_atomic() barrier()
#define smp_mb__after_atomic() barrier()
#define smp_store_release(p, v) do { barrier(); WRITE_ONCE(*(p), (v)); } while (0)
#define smp_load_acquire(p) ({ __typeof__(*(p)) ___v = READ_ONCE(*(p)); barrier(); ___v; })
#define smp_store_mb(var, value) do { WRITE_ONCE(var, value); mb(); } while (0)
void lkpi_cpu_relax(void);
#define cpu_relax() lkpi_cpu_relax()
#define READ_ONCE(x) (*(const volatile __typeof__(x)*)&(x))
#define WRITE_ONCE(x, val) do { *(volatile __typeof__(x)*)&(x) = (val); } while (0)
#define ACCESS_ONCE(x) (*(volatile __typeof__(x)*)&(x))
#define OPTIMIZER_HIDE_VAR(var) __asm__("" : "=r"(var) : "0"(var))
#define __same_type(a, b) __builtin_types_compatible_p(__typeof__(a), __typeof__(b))
#define __must_be_array(a) 0
#define unreachable() __builtin_unreachable()
#define static_assert(expr, ...) _Static_assert(expr, #expr)
#define BUILD_BUG_ON(c) _Static_assert(!(c), "BUILD_BUG_ON: " #c)
#define BUILD_BUG_ON_MSG(c, m) _Static_assert(!(c), m)
#define BUILD_BUG_ON_ZERO(e) ((int)(sizeof(struct { int : (-!!(e)); })))
#define BUILD_BUG_ON_NOT_POWER_OF_2(n) BUILD_BUG_ON((n) == 0 || (((n) & ((n) - 1)) != 0))
#define BUILD_BUG() do { } while (0)
#define __is_constexpr(x) __builtin_constant_p(x)
#define is_signed_type(type) (((type)(-1)) < (type)1)
#define __scalar_type_to_expr_cases(type) unsigned type : (unsigned type)0, signed type : (signed type)0
#define typeof_member(T, m) __typeof__(((T*)0)->m)
#define sizeof_field(TYPE, MEMBER) sizeof((((TYPE*)0)->MEMBER))
#define offsetofend(TYPE, MEMBER) (offsetof(TYPE, MEMBER) + sizeof_field(TYPE, MEMBER))
#define container_of(ptr, type, member) ((type*)((char*)(ptr) - offsetof(type, member)))
#define container_of_const(ptr, type, member) container_of(ptr, type, member)
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#define struct_size(p, member, count) (sizeof(*(p)) + sizeof(*(p)->member) * (count))
#define struct_size_t(type, member, count) struct_size((type*)NULL, member, count)
#define flex_array_size(p, member, count) (sizeof(*(p)->member) * (count))
#define array_size(a, b) ((size_t)(a) * (size_t)(b))
#define array3_size(a, b, c) ((size_t)(a) * (size_t)(b) * (size_t)(c))
#define size_add(a, b) ((size_t)(a) + (size_t)(b))
#define size_mul(a, b) ((size_t)(a) * (size_t)(b))
#define check_add_overflow(a, b, d) __builtin_add_overflow(a, b, d)
#define check_sub_overflow(a, b, d) __builtin_sub_overflow(a, b, d)
#define check_mul_overflow(a, b, d) __builtin_mul_overflow(a, b, d)
#define DECLARE_FLEX_ARRAY(TYPE, NAME) struct { struct { } __empty_##NAME; TYPE NAME[]; }
#define __DECLARE_FLEX_ARRAY(TYPE, NAME) DECLARE_FLEX_ARRAY(TYPE, NAME)
#define struct_group(NAME, MEMBERS...) union { struct { MEMBERS }; struct { MEMBERS } NAME; }
#define struct_group_tagged(TAG, NAME, MEMBERS...) union { struct { MEMBERS }; struct TAG { MEMBERS } NAME; }
#define struct_group_attr(NAME, ATTRS, MEMBERS...) union { struct { MEMBERS } ATTRS; struct { MEMBERS } ATTRS NAME; }
#define __struct_group(TAG, NAME, ATTRS, MEMBERS...) union { struct { MEMBERS } ATTRS; struct TAG { MEMBERS } ATTRS NAME; }

#define EXPORT_SYMBOL(x)
#define EXPORT_SYMBOL_GPL(x)
#define EXPORT_SYMBOL_NS_GPL(x, ns)
#define EXPORT_SYMBOL_IF_KUNIT(x)
#define MODULE_LICENSE(x)
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_VERSION(x)
#define MODULE_ALIAS(x)
#define MODULE_ALIAS_GENL_FAMILY(x)
#define MODULE_ALIAS_NET_PF_PROTO_NAME(pf, proto, name)
#define MODULE_ALIAS_NET_PF_PROTO(pf, proto)
#define MODULE_ALIAS_RTNL_LINK(x)
#define MODULE_ALIAS_NETPROTO(x)
#define typecheck(type, x) ({ type __dummy; __typeof__(x) __dummy2; (void)(&__dummy == &__dummy2); 1; })
#define typecheck_fn(type, function) ({ __typeof__(type) __tmp = function; (void)__tmp; })
#ifndef __alias
#define __alias(symbol) __attribute__((__alias__(#symbol)))
#endif
#ifndef __attribute_const__
#define __attribute_const__ __attribute__((__const__))
#endif
#define MODULE_FIRMWARE(x)
#define MODULE_IMPORT_NS(x)
#define MODULE_DEVICE_TABLE(type, name)
#define MODULE_PARM_DESC(a, b)
#define module_param(name, type, perm)
#define module_param_named(name, value, type, perm)
#define module_param_array(name, type, nump, perm)
#define module_param_array_named(name, array, type, nump, perm)
#define module_param_string(name, string, len, perm)
#define module_param_cb(name, ops, arg, perm)
#define THIS_MODULE ((struct module*)0)
/* modules are never unloaded: references always succeed */
#define try_module_get(m) true
#define module_put(m) do { (void)(m); } while (0)
#define __module_get(m) do { (void)(m); } while (0)
#define request_module(fmt, ...) (-ENOENT)
#define request_module_nowait request_module
#define __malloc __attribute__((__malloc__))
#define KBUILD_BASENAME KBUILD_MODNAME
struct module;
/* The module's entry points, one name per initcall level, so several Linux
 * subsystems can share a module: the glue runs them in Linux's order
 * (subsys, fs, device = module_init, late; LKPI_IDRV_MODULE_INITCALLS).
 * Modules are never unloaded, so exit functions are kept but not called. */
#ifdef LKPI_LIBRARY_FILE
/* A library file of Linux's (8390.c, a PHY driver) has a module_init of its
 * own; the driver's file owns the module's entry, and the library's is
 * LKPI_LIBRARY_INIT (lkpi_libinit_<file>), run by the glue if it needs it. */
#define module_init(fn) int LKPI_LIBRARY_INIT(void) { return fn(); }
#else
#define module_init(fn) int lkpi_module_init_fn(void) { return fn(); }
#endif
#define device_initcall(fn) module_init(fn)
#define subsys_initcall(fn) int lkpi_initcall_subsys(void) { return fn(); }
#define fs_initcall(fn) int lkpi_initcall_fs(void) { return fn(); }
#define late_initcall(fn) int lkpi_initcall_late(void) { return fn(); }
#define module_exit(fn) static __attribute__((unused)) void (*const __PASTE(lkpi_exit_, __COUNTER__))(void) = fn;
#define __net_init
#define __net_exit
#define __net_initdata
#define __acquire(x) ((void)0)
#define __release(x) ((void)0)
#define __acquires(x)
#define alloc_hooks(x) (x)

/* ---- numbers ------------------------------------------------------------ */
#define U8_MAX ((u8)~0U)
#define S8_MAX ((s8)(U8_MAX >> 1))
#define S8_MIN ((s8)(-S8_MAX - 1))
#define U16_MAX ((u16)~0U)
#define S16_MAX ((s16)(U16_MAX >> 1))
#define S16_MIN ((s16)(-S16_MAX - 1))
#define U32_MAX ((u32)~0U)
#define S32_MAX ((s32)(U32_MAX >> 1))
#define S32_MIN ((s32)(-S32_MAX - 1))
#define U64_MAX ((u64)~0ULL)
#define S64_MAX ((s64)(U64_MAX >> 1))
#define S64_MIN ((s64)(-S64_MAX - 1))
#ifndef INT_MAX
#define INT_MAX ((int)(~0U >> 1))
#endif
#ifndef INT_MIN
#define INT_MIN (-INT_MAX - 1)
#endif
#ifndef UINT_MAX
#define UINT_MAX (~0U)
#endif
#ifndef LONG_MAX
#define LONG_MAX ((long)(~0UL >> 1))
#endif
#ifndef LONG_MIN
#define LONG_MIN (-LONG_MAX - 1)
#endif
#ifndef ULONG_MAX
#define ULONG_MAX (~0UL)
#endif
#ifndef LLONG_MAX
#define LLONG_MAX ((long long)(~0ULL >> 1))
#endif
#ifndef ULLONG_MAX
#define ULLONG_MAX (~0ULL)
#endif
#ifndef SIZE_MAX
#define SIZE_MAX (~(size_t)0)
#endif
#ifndef SHRT_MAX
#define SHRT_MAX ((short)(USHRT_MAX >> 1))
#endif
#ifndef USHRT_MAX
#define USHRT_MAX ((unsigned short)~0U)
#endif
#define BITS_PER_LONG 64
#define BITS_PER_LONG_LONG 64
#define BITS_PER_BYTE 8

#define BIT(nr) (1UL << (nr))
#define BIT_ULL(nr) (1ULL << (nr))
#define BIT_MASK(nr) (1UL << ((nr) % BITS_PER_LONG))
#define BIT_WORD(nr) ((nr) / BITS_PER_LONG)
#define BITS_TO_LONGS(nr) (((nr) + BITS_PER_LONG - 1) / BITS_PER_LONG)
#define BITS_TO_U32(nr) (((nr) + 31) / 32)
#define BITS_TO_BYTES(nr) (((nr) + 7) / 8)
#define GENMASK(h, l) (((~0UL) - (1UL << (l)) + 1) & (~0UL >> (BITS_PER_LONG - 1 - (h))))
#define GENMASK_ULL(h, l) (((~0ULL) - (1ULL << (l)) + 1) & (~0ULL >> (63 - (h))))
#define DECLARE_BITMAP(name, bits) unsigned long name[BITS_TO_LONGS(bits)]
#define __bf_shf(x) (__builtin_ffsll(x) - 1)
#define FIELD_PREP(mask, val) (((__typeof__(mask))(val) << __bf_shf(mask)) & (mask))
#define FIELD_GET(mask, reg) ((__typeof__(mask))(((reg) & (mask)) >> __bf_shf(mask)))
#define FIELD_MAX(mask) ((__typeof__(mask))((mask) >> __bf_shf(mask)))
#define FIELD_FIT(mask, val) (!((((__typeof__(mask))(val)) << __bf_shf(mask)) & ~(mask)))
#define u32_get_bits(v, field) FIELD_GET(field, v)
#define u32_encode_bits(v, field) FIELD_PREP(field, v)
#define u16_get_bits(v, field) FIELD_GET(field, v)
#define u16_encode_bits(v, field) FIELD_PREP(field, v)
#define u8_get_bits(v, field) FIELD_GET(field, v)
#define u8_encode_bits(v, field) FIELD_PREP(field, v)
#define le32_get_bits(v, field) FIELD_GET(field, v)
#define le16_get_bits(v, field) FIELD_GET(field, v)
#define le32_encode_bits(v, field) FIELD_PREP(field, v)
#define le16_encode_bits(v, field) FIELD_PREP(field, v)
#define u32_replace_bits(old, v, field) (((old) & ~(field)) | FIELD_PREP(field, v))
#define u16_replace_bits(old, v, field) (((old) & ~(field)) | FIELD_PREP(field, v))
#define u8_replace_bits(old, v, field) (((old) & ~(field)) | FIELD_PREP(field, v))

#define min(x, y) ({ __typeof__(x) _a = (x); __typeof__(y) _b = (y); _a < _b ? _a : _b; })
#define max(x, y) ({ __typeof__(x) _a = (x); __typeof__(y) _b = (y); _a > _b ? _a : _b; })
#define min3(x, y, z) min(min(x, y), z)
#define max3(x, y, z) max(max(x, y), z)
#define min_t(t, x, y) ({ t _a = (x); t _b = (y); _a < _b ? _a : _b; })
#define max_t(t, x, y) ({ t _a = (x); t _b = (y); _a > _b ? _a : _b; })
#define umin(x, y) min_t(unsigned long long, x, y)
#define umax(x, y) max_t(unsigned long long, x, y)
#define min_not_zero(x, y) ({ __typeof__(x) __x = (x); __typeof__(y) __y = (y); \
    __x == 0 ? __y : ((__y == 0) ? __x : min(__x, __y)); })
#define clamp(v, lo, hi) min(max(v, lo), hi)
#define clamp_t(t, v, lo, hi) min_t(t, max_t(t, v, lo), hi)
#define clamp_val(v, lo, hi) clamp_t(__typeof__(v), v, lo, hi)
#define swap(a, b) do { __typeof__(a) __t = (a); (a) = (b); (b) = __t; } while (0)
#define abs(x) ({ __typeof__(x) __v = (x); __v < 0 ? -__v : __v; })
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define DIV_ROUND_UP_ULL(n, d) DIV_ROUND_UP((unsigned long long)(n), (d))
#define DIV_ROUND_CLOSEST(x, d) (((x) + ((d) / 2)) / (d))
#define DIV_ROUND_CLOSEST_ULL(x, d) DIV_ROUND_CLOSEST((unsigned long long)(x), (d))
#define DIV_ROUND_DOWN_ULL(ll, d) ((unsigned long long)(ll) / (d))
#define roundup(x, y) ((((x) + ((y) - 1)) / (y)) * (y))
#define rounddown(x, y) ((x) - ((x) % (y)))
#define round_up(x, y) ((((x) - 1) | ((__typeof__(x))((y) - 1))) + 1)
#define round_down(x, y) ((x) & ~((__typeof__(x))((y) - 1)))
#define ALIGN(x, a) (((x) + ((__typeof__(x))(a) - 1)) & ~((__typeof__(x))(a) - 1))
#define ALIGN_DOWN(x, a) ((x) & ~((__typeof__(x))(a) - 1))
#define PTR_ALIGN(p, a) ((__typeof__(p))ALIGN((unsigned long)(p), (a)))
#define IS_ALIGNED(x, a) (((x) & ((__typeof__(x))(a) - 1)) == 0)
#define do_div(n, base) ({ u32 __base = (base); u32 __rem = (u32)((u64)(n) % __base); (n) = (u64)(n) / __base; __rem; })
#define upper_32_bits(n) ((u32)(((n) >> 16) >> 16))
#define lower_32_bits(n) ((u32)((n) & 0xffffffff))
#define upper_16_bits(n) ((u16)((n) >> 16))
#define lower_16_bits(n) ((u16)((n) & 0xffff))
#define is_power_of_2(n) ((n) != 0 && (((n) & ((n) - 1)) == 0))
#define __round_mask(x, y) ((__typeof__(x))((y) - 1))
static inline u64 div_u64(u64 a, u32 b) { return a / b; }
static inline s64 div_s64(s64 a, s32 b) { return a / b; }
static inline u64 div64_u64(u64 a, u64 b) { return a / b; }
static inline s64 div64_s64(s64 a, s64 b) { return a / b; }
static inline u64 div64_ul(u64 a, unsigned long b) { return a / b; }
static inline u64 div_u64_rem(u64 a, u32 b, u32* r) { *r = a % b; return a / b; }
static inline u64 mul_u32_u32(u32 a, u32 b) { return (u64)a * b; }
/* a * b / c with a 128-bit product (arch/x86's: mul, then div); the quotient
 * must fit in 64 bits, as Linux requires. Modules have no __udivti3. */
static inline u64 mul_u64_u64_div_u64(u64 a, u64 b, u64 c) {
    u64 q, hi, lo;
    __asm__("mulq %3" : "=a"(lo), "=d"(hi) : "a"(a), "rm"(b));
    __asm__("divq %4" : "=a"(q), "=d"(hi) : "a"(lo), "d"(hi), "rm"(c));
    return q;
}
static inline int fls(unsigned int x) { return x ? 32 - __builtin_clz(x) : 0; }
static inline int fls64(u64 x) { return x ? 64 - __builtin_clzll(x) : 0; }
static inline int ffs(int x) { return __builtin_ffs(x); }
static inline unsigned long __ffs(unsigned long x) { return __builtin_ctzl(x); }
static inline unsigned long __fls(unsigned long x) { return 63 - __builtin_clzl(x); }
static inline unsigned long ffz(unsigned long x) { return __builtin_ctzl(~x); }
static inline unsigned int hweight8(unsigned int w) { return __builtin_popcount(w & 0xff); }
static inline unsigned int hweight16(unsigned int w) { return __builtin_popcount(w & 0xffff); }
static inline unsigned int hweight32(unsigned int w) { return __builtin_popcount(w); }
static inline unsigned long hweight64(u64 w) { return __builtin_popcountll(w); }
static inline unsigned long hweight_long(unsigned long w) { return __builtin_popcountl(w); }
static inline int ilog2(u64 n) { return n ? 63 - __builtin_clzll(n) : -1; }
static inline unsigned long roundup_pow_of_two(unsigned long n) { return n <= 1 ? 1 : 1UL << fls64(n - 1); }
static inline unsigned long rounddown_pow_of_two(unsigned long n) { return 1UL << (fls64(n) - 1); }
static inline int order_base_2(unsigned long n) { return n > 1 ? ilog2(roundup_pow_of_two(n)) : 0; }
static inline u32 rol32(u32 w, unsigned s) { return (w << (s & 31)) | (w >> ((-s) & 31)); }
static inline u32 ror32(u32 w, unsigned s) { return (w >> (s & 31)) | (w << ((-s) & 31)); }
static inline u16 rol16(u16 w, unsigned s) { return (u16)((w << (s & 15)) | (w >> ((-s) & 15))); }
static inline u64 rol64(u64 w, unsigned s) { return (w << (s & 63)) | (w >> ((-s) & 63)); }
static inline u64 ror64(u64 w, unsigned s) { return (w >> (s & 63)) | (w << ((-s) & 63)); }
static inline s32 sign_extend32(u32 value, int index) { u8 shift = 31 - index; return (s32)(value << shift) >> shift; }
static inline u32 reciprocal_scale(u32 val, u32 ep_ro) { return (u32)(((u64)val * ep_ro) >> 32); }

/* ---- byte order (little-endian CPU) ------------------------------------- */
#define __LITTLE_ENDIAN 1234
#define __LITTLE_ENDIAN_BITFIELD 1
#define swab16(x) ((u16)__builtin_bswap16((u16)(x)))
#define swab32(x) ((u32)__builtin_bswap32((u32)(x)))
#define swab32s(p) ((void)(*(p) = swab32(*(p))))
#ifndef __ALIGN_MASK
#define __ALIGN_MASK(x, mask) (((x) + (mask)) & ~(mask))
#endif
#ifndef EBADRQC
#define EBADRQC 56
#endif
#ifndef EMEDIUMTYPE
#define EMEDIUMTYPE 124
#endif
#ifndef ENOSR
#define ENOSR 63
#endif
#define swab64(x) ((u64)__builtin_bswap64((u64)(x)))
#define __swab16 swab16
#define __swab32 swab32
#define __swab64 swab64
#define cpu_to_le16(x) ((__le16)(u16)(x))
#define cpu_to_le32(x) ((__le32)(u32)(x))
#define cpu_to_le64(x) ((__le64)(u64)(x))
#define le16_to_cpu(x) ((u16)(__le16)(x))
/* In place: nothing to swap on x86. */
#define le16_to_cpus(p) do { (void)(p); } while (0)
#define le32_to_cpus(p) do { (void)(p); } while (0)
#define cpu_to_le16s(p) do { (void)(p); } while (0)
#define cpu_to_le32s(p) do { (void)(p); } while (0)
#define le32_to_cpu(x) ((u32)(__le32)(x))
#define le64_to_cpu(x) ((u64)(__le64)(x))
#define cpu_to_be16(x) ((__be16)swab16(x))
#define cpu_to_be32(x) ((__be32)swab32(x))
#define cpu_to_be64(x) ((__be64)swab64(x))
#define be16_to_cpu(x) swab16((u16)(x))
#define be32_to_cpu(x) swab32((u32)(x))
#define be64_to_cpu(x) swab64((u64)(x))
#define __cpu_to_le16 cpu_to_le16
#define __cpu_to_le32 cpu_to_le32
#define __cpu_to_le64 cpu_to_le64
#define __le16_to_cpu le16_to_cpu
#define __le32_to_cpu le32_to_cpu
#define __le64_to_cpu le64_to_cpu
#define __cpu_to_be16 cpu_to_be16
#define __cpu_to_be32 cpu_to_be32
#define __cpu_to_be64 cpu_to_be64
#define __be16_to_cpu be16_to_cpu
#define __be32_to_cpu be32_to_cpu
#define __be64_to_cpu be64_to_cpu
#define htons(x) cpu_to_be16(x)
#define ntohs(x) be16_to_cpu(x)
#define htonl(x) cpu_to_be32(x)
#define ntohl(x) be32_to_cpu(x)
#define le16_to_cpup(p) le16_to_cpu(*(const __le16*)(p))
#define le32_to_cpup(p) le32_to_cpu(*(const __le32*)(p))
#define le64_to_cpup(p) le64_to_cpu(*(const __le64*)(p))
#define be16_to_cpup(p) be16_to_cpu(*(const __be16*)(p))
#define be32_to_cpup(p) be32_to_cpu(*(const __be32*)(p))
#define cpu_to_le16p(p) (*(p))
#define cpu_to_le32p(p) (*(p))
#define le16_add_cpu(p, v) (*(p) = cpu_to_le16(le16_to_cpu(*(p)) + (v)))
#define le32_add_cpu(p, v) (*(p) = cpu_to_le32(le32_to_cpu(*(p)) + (v)))
#define be16_add_cpu(p, v) (*(p) = cpu_to_be16(be16_to_cpu(*(p)) + (v)))
#define cpu_to_le32_array(p, n) do { } while (0)
#define le32_to_cpu_array(p, n) do { } while (0)

#define __get_unaligned_t(type, ptr) ({ type __v; __builtin_memcpy(&__v, (ptr), sizeof(__v)); __v; })
#define __put_unaligned_t(type, val, ptr) do { type __v = (val); __builtin_memcpy((ptr), &__v, sizeof(__v)); } while (0)
#define get_unaligned(ptr) __get_unaligned_t(__typeof__(*(ptr)), (ptr))
#define put_unaligned(val, ptr) __put_unaligned_t(__typeof__(*(ptr)), (val), (ptr))
static inline u16 get_unaligned_le16(const void* p) { return __get_unaligned_t(u16, p); }
static inline u32 get_unaligned_le32(const void* p) { return __get_unaligned_t(u32, p); }
static inline u64 get_unaligned_le64(const void* p) { return __get_unaligned_t(u64, p); }
static inline u16 get_unaligned_be16(const void* p) { return swab16(__get_unaligned_t(u16, p)); }
static inline u32 get_unaligned_be32(const void* p) { return swab32(__get_unaligned_t(u32, p)); }
static inline u64 get_unaligned_be64(const void* p) { return swab64(__get_unaligned_t(u64, p)); }
static inline void put_unaligned_le16(u16 v, void* p) { __put_unaligned_t(u16, v, p); }
static inline void put_unaligned_le32(u32 v, void* p) { __put_unaligned_t(u32, v, p); }
static inline void put_unaligned_le64(u64 v, void* p) { __put_unaligned_t(u64, v, p); }
static inline void put_unaligned_be16(u16 v, void* p) { __put_unaligned_t(u16, swab16(v), p); }
static inline void put_unaligned_be32(u32 v, void* p) { __put_unaligned_t(u32, swab32(v), p); }
static inline void put_unaligned_be64(u64 v, void* p) { __put_unaligned_t(u64, swab64(v), p); }
static inline u32 get_unaligned_le24(const void* p) { const u8* b = (const u8*)p; return b[0] | b[1] << 8 | b[2] << 16; }
static inline void put_unaligned_le24(u32 v, void* p) { u8* b = (u8*)p; b[0] = v; b[1] = v >> 8; b[2] = v >> 16; }

/* ---- bit operations (atomic ones as locked instructions) ---------------- */
static inline void set_bit(long nr, volatile unsigned long* addr) {
    __atomic_fetch_or(&addr[BIT_WORD(nr)], BIT_MASK(nr), __ATOMIC_SEQ_CST);
}
static inline void clear_bit(long nr, volatile unsigned long* addr) {
    __atomic_fetch_and(&addr[BIT_WORD(nr)], ~BIT_MASK(nr), __ATOMIC_SEQ_CST);
}
static inline void change_bit(long nr, volatile unsigned long* addr) {
    __atomic_fetch_xor(&addr[BIT_WORD(nr)], BIT_MASK(nr), __ATOMIC_SEQ_CST);
}
static inline bool test_bit(long nr, const volatile unsigned long* addr) {
    return (addr[BIT_WORD(nr)] >> (nr % BITS_PER_LONG)) & 1;
}
static inline bool test_and_set_bit(long nr, volatile unsigned long* addr) {
    return (__atomic_fetch_or(&addr[BIT_WORD(nr)], BIT_MASK(nr), __ATOMIC_SEQ_CST) & BIT_MASK(nr)) != 0;
}
static inline bool test_and_clear_bit(long nr, volatile unsigned long* addr) {
    return (__atomic_fetch_and(&addr[BIT_WORD(nr)], ~BIT_MASK(nr), __ATOMIC_SEQ_CST) & BIT_MASK(nr)) != 0;
}
static inline bool test_and_change_bit(long nr, volatile unsigned long* addr) {
    return (__atomic_fetch_xor(&addr[BIT_WORD(nr)], BIT_MASK(nr), __ATOMIC_SEQ_CST) & BIT_MASK(nr)) != 0;
}
#define __set_bit(nr, addr) ((addr)[BIT_WORD(nr)] |= BIT_MASK(nr))
/* Little-endian bit numbering is the native one on x86. */
#define set_bit_le(nr, addr) set_bit(nr, (volatile unsigned long*)(addr))
#define clear_bit_le(nr, addr) clear_bit(nr, (volatile unsigned long*)(addr))
#define __set_bit_le(nr, addr) __set_bit(nr, (unsigned long*)(addr))
#define __clear_bit_le(nr, addr) __clear_bit(nr, (unsigned long*)(addr))
#define test_bit_le(nr, addr) test_bit(nr, (const volatile unsigned long*)(addr))
#define __clear_bit(nr, addr) ((addr)[BIT_WORD(nr)] &= ~BIT_MASK(nr))
#define __change_bit(nr, addr) ((addr)[BIT_WORD(nr)] ^= BIT_MASK(nr))
#define __assign_bit(nr, addr, v) do { if (v) __set_bit(nr, addr); else __clear_bit(nr, addr); } while (0)
#define assign_bit(nr, addr, v) do { if (v) set_bit(nr, addr); else clear_bit(nr, addr); } while (0)
#define clear_bit_unlock clear_bit
#define test_and_set_bit_lock test_and_set_bit
#define set_bit_lock set_bit
static inline bool __test_and_set_bit(long nr, volatile unsigned long* addr) {
    bool old = test_bit(nr, addr); __set_bit(nr, addr); return old;
}
static inline bool __test_and_clear_bit(long nr, volatile unsigned long* addr) {
    bool old = test_bit(nr, addr); __clear_bit(nr, addr); return old;
}
unsigned long find_next_bit(const unsigned long* addr, unsigned long size, unsigned long offset);
unsigned long find_next_zero_bit(const unsigned long* addr, unsigned long size, unsigned long offset);
#define find_first_bit(addr, size) find_next_bit((addr), (size), 0)
#define find_first_zero_bit(addr, size) find_next_zero_bit((addr), (size), 0)
unsigned long find_last_bit(const unsigned long* addr, unsigned long size);
#define for_each_set_bit(bit, addr, size) \
    for ((bit) = find_first_bit((addr), (size)); (bit) < (size); (bit) = find_next_bit((addr), (size), (bit) + 1))
#define for_each_set_bit_from(bit, addr, size) \
    for ((bit) = find_next_bit((addr), (size), (bit)); (bit) < (size); (bit) = find_next_bit((addr), (size), (bit) + 1))
#define for_each_clear_bit(bit, addr, size) \
    for ((bit) = find_first_zero_bit((addr), (size)); (bit) < (size); (bit) = find_next_zero_bit((addr), (size), (bit) + 1))
static inline void bitmap_zero(unsigned long* dst, unsigned int nbits) {
    __builtin_memset(dst, 0, BITS_TO_LONGS(nbits) * sizeof(unsigned long));
}
static inline void bitmap_fill(unsigned long* dst, unsigned int nbits) {
    __builtin_memset(dst, 0xff, BITS_TO_LONGS(nbits) * sizeof(unsigned long));
}
static inline void bitmap_copy(unsigned long* dst, const unsigned long* src, unsigned int nbits) {
    __builtin_memcpy(dst, src, BITS_TO_LONGS(nbits) * sizeof(unsigned long));
}
static inline bool bitmap_empty(const unsigned long* src, unsigned int nbits) {
    return find_first_bit(src, nbits) >= nbits;
}
static inline bool bitmap_full(const unsigned long* src, unsigned int nbits) {
    return find_first_zero_bit(src, nbits) >= nbits;
}
static inline unsigned int bitmap_weight(const unsigned long* src, unsigned int nbits) {
    unsigned int w = 0;
    for (unsigned int i = 0; i < nbits; ++i) w += test_bit(i, src);
    return w;
}
static inline void bitmap_or(unsigned long* d, const unsigned long* a, const unsigned long* b, unsigned int n) {
    for (unsigned int i = 0; i < BITS_TO_LONGS(n); ++i) d[i] = a[i] | b[i];
}
static inline bool bitmap_and(unsigned long* d, const unsigned long* a, const unsigned long* b, unsigned int n) {
    unsigned long r = 0;
    for (unsigned int i = 0; i < BITS_TO_LONGS(n); ++i) r |= (d[i] = a[i] & b[i]);
    return r != 0;
}
static inline bool bitmap_andnot(unsigned long* d, const unsigned long* a, const unsigned long* b, unsigned int n) {
    unsigned long r = 0;
    for (unsigned int i = 0; i < BITS_TO_LONGS(n); ++i) r |= (d[i] = a[i] & ~b[i]);
    return r != 0;
}
static inline bool bitmap_intersects(const unsigned long* a, const unsigned long* b, unsigned int n) {
    for (unsigned int i = 0; i < n; ++i) if (test_bit(i, a) && test_bit(i, b)) return true;
    return false;
}
static inline bool bitmap_subset(const unsigned long* a, const unsigned long* b, unsigned int n) {
    for (unsigned int i = 0; i < n; ++i) if (test_bit(i, a) && !test_bit(i, b)) return false;
    return true;
}
static inline bool bitmap_equal(const unsigned long* a, const unsigned long* b, unsigned int n) {
    for (unsigned int i = 0; i < n; ++i) if (test_bit(i, a) != test_bit(i, b)) return false;
    return true;
}
static inline void bitmap_set(unsigned long* map, unsigned int start, unsigned int len) {
    for (unsigned int i = start; i < start + len; ++i) __set_bit(i, map);
}
static inline void bitmap_clear(unsigned long* map, unsigned int start, unsigned int len) {
    for (unsigned int i = start; i < start + len; ++i) __clear_bit(i, map);
}

/* ---- lists ---------------------------------------------------------------- */
#define LIST_HEAD_INIT(name) { &(name), &(name) }
#define LIST_HEAD(name) struct list_head name = LIST_HEAD_INIT(name)
static inline void INIT_LIST_HEAD(struct list_head* list) { list->next = list; list->prev = list; }
static inline void __list_add(struct list_head* n, struct list_head* prev, struct list_head* next) {
    next->prev = n; n->next = next; n->prev = prev; prev->next = n;
}
static inline void list_add(struct list_head* n, struct list_head* head) { __list_add(n, head, head->next); }
static inline void list_add_tail(struct list_head* n, struct list_head* head) { __list_add(n, head->prev, head); }
static inline void __list_del(struct list_head* prev, struct list_head* next) { next->prev = prev; prev->next = next; }
static inline void __list_del_entry(struct list_head* e) { __list_del(e->prev, e->next); }
static inline void list_del(struct list_head* e) {
    __list_del(e->prev, e->next); e->next = (struct list_head*)0x100; e->prev = (struct list_head*)0x122;
}
static inline void list_del_init(struct list_head* e) { __list_del(e->prev, e->next); INIT_LIST_HEAD(e); }
static inline void list_move(struct list_head* l, struct list_head* h) { __list_del_entry(l); list_add(l, h); }
static inline void list_move_tail(struct list_head* l, struct list_head* h) { __list_del_entry(l); list_add_tail(l, h); }
static inline void list_replace(struct list_head* o, struct list_head* n) {
    n->next = o->next; n->next->prev = n; n->prev = o->prev; n->prev->next = n;
}
static inline int list_empty(const struct list_head* head) { return READ_ONCE(head->next) == head; }
static inline int list_empty_careful(const struct list_head* head) { return list_empty(head); }
static inline int list_is_singular(const struct list_head* h) { return !list_empty(h) && (h->next == h->prev); }
static inline int list_is_last(const struct list_head* l, const struct list_head* h) { return l->next == h; }
static inline int list_is_first(const struct list_head* l, const struct list_head* h) { return l->prev == h; }
static inline int list_is_head(const struct list_head* l, const struct list_head* h) { return l == h; }
static inline void __list_splice(const struct list_head* list, struct list_head* prev, struct list_head* next) {
    struct list_head* first = list->next; struct list_head* last = list->prev;
    first->prev = prev; prev->next = first; last->next = next; next->prev = last;
}
static inline void list_splice(const struct list_head* l, struct list_head* h) { if (!list_empty(l)) __list_splice(l, h, h->next); }
static inline void list_splice_tail(struct list_head* l, struct list_head* h) { if (!list_empty(l)) __list_splice(l, h->prev, h); }
static inline void list_splice_init(struct list_head* l, struct list_head* h) {
    if (!list_empty(l)) { __list_splice(l, h, h->next); INIT_LIST_HEAD(l); }
}
static inline void list_splice_tail_init(struct list_head* l, struct list_head* h) {
    if (!list_empty(l)) { __list_splice(l, h->prev, h); INIT_LIST_HEAD(l); }
}
static inline size_t list_count_nodes(struct list_head* head) {
    size_t n = 0; for (struct list_head* p = head->next; p != head; p = p->next) ++n; return n;
}
#define list_entry(ptr, type, member) container_of(ptr, type, member)
#define list_first_entry(ptr, type, member) list_entry((ptr)->next, type, member)
#define list_last_entry(ptr, type, member) list_entry((ptr)->prev, type, member)
#define list_first_entry_or_null(ptr, type, member) \
    ({ struct list_head* __h = (ptr); struct list_head* __p = READ_ONCE(__h->next); __p != __h ? list_entry(__p, type, member) : NULL; })
#define list_last_entry_or_null(ptr, type, member) (list_empty(ptr) ? NULL : list_last_entry(ptr, type, member))
#define list_next_entry(pos, member) list_entry((pos)->member.next, __typeof__(*(pos)), member)
#define list_prev_entry(pos, member) list_entry((pos)->member.prev, __typeof__(*(pos)), member)
#define list_entry_is_head(pos, head, member) (&(pos)->member == (head))
#define list_for_each(pos, head) for (pos = (head)->next; pos != (head); pos = pos->next)
#define list_for_each_safe(pos, n, head) for (pos = (head)->next, n = pos->next; pos != (head); pos = n, n = pos->next)
#define list_for_each_entry(pos, head, member) \
    for (pos = list_first_entry(head, __typeof__(*pos), member); !list_entry_is_head(pos, head, member); \
         pos = list_next_entry(pos, member))
#define list_for_each_entry_reverse(pos, head, member) \
    for (pos = list_last_entry(head, __typeof__(*pos), member); !list_entry_is_head(pos, head, member); \
         pos = list_prev_entry(pos, member))
#define list_for_each_entry_safe(pos, n, head, member) \
    for (pos = list_first_entry(head, __typeof__(*pos), member), n = list_next_entry(pos, member); \
         !list_entry_is_head(pos, head, member); pos = n, n = list_next_entry(n, member))
#define list_for_each_entry_safe_reverse(pos, n, head, member) \
    for (pos = list_last_entry(head, __typeof__(*pos), member), n = list_prev_entry(pos, member); \
         !list_entry_is_head(pos, head, member); pos = n, n = list_prev_entry(n, member))
#define list_for_each_entry_continue(pos, head, member) \
    for (pos = list_next_entry(pos, member); !list_entry_is_head(pos, head, member); pos = list_next_entry(pos, member))
#define list_for_each_entry_from(pos, head, member) \
    for (; !list_entry_is_head(pos, head, member); pos = list_next_entry(pos, member))
#define list_for_each_entry_rcu(pos, head, member, ...) list_for_each_entry(pos, head, member)
#define list_for_each_entry_continue_rcu list_for_each_entry_continue
#define list_for_each_entry_continue_reverse(pos, head, member) \
    for (pos = list_prev_entry(pos, member); &pos->member != (head); pos = list_prev_entry(pos, member))
#define list_add_rcu list_add
#define list_add_tail_rcu list_add_tail
#define list_del_rcu list_del
#define list_first_or_null_rcu(ptr, type, member) list_first_entry_or_null(ptr, type, member)
#define list_entry_rcu list_entry
#define list_next_rcu(list) ((list)->next)
#define list_replace_rcu list_replace

#define HLIST_HEAD_INIT { .first = NULL }
#define HLIST_HEAD(name) struct hlist_head name = { .first = NULL }
#define INIT_HLIST_HEAD(ptr) ((ptr)->first = NULL)
static inline void INIT_HLIST_NODE(struct hlist_node* h) { h->next = NULL; h->pprev = NULL; }
static inline int hlist_unhashed(const struct hlist_node* h) { return !h->pprev; }
static inline int hlist_empty(const struct hlist_head* h) { return !READ_ONCE(h->first); }
static inline void __hlist_del(struct hlist_node* n) {
    struct hlist_node* next = n->next; struct hlist_node** pprev = n->pprev;
    *pprev = next; if (next) next->pprev = pprev;
}
static inline void hlist_del(struct hlist_node* n) { __hlist_del(n); n->next = NULL; n->pprev = NULL; }
static inline void hlist_del_init(struct hlist_node* n) { if (!hlist_unhashed(n)) { __hlist_del(n); INIT_HLIST_NODE(n); } }
static inline void hlist_add_head(struct hlist_node* n, struct hlist_head* h) {
    struct hlist_node* first = h->first; n->next = first; if (first) first->pprev = &n->next;
    h->first = n; n->pprev = &h->first;
}
static inline void hlist_add_behind(struct hlist_node* n, struct hlist_node* prev) {
    n->next = prev->next; prev->next = n; n->pprev = &prev->next;
    if (n->next) n->next->pprev = &n->next;
}
#define DECLARE_HASHTABLE(name, bits) struct hlist_head name[1 << (bits)]
#define DEFINE_HASHTABLE(name, bits) struct hlist_head name[1 << (bits)] = { }
#define hlist_entry(ptr, type, member) container_of(ptr, type, member)
#define hlist_entry_safe(ptr, type, member) ({ __typeof__(ptr) ____ptr = (ptr); ____ptr ? hlist_entry(____ptr, type, member) : NULL; })
#define hlist_for_each_entry(pos, head, member) \
    for (pos = hlist_entry_safe((head)->first, __typeof__(*(pos)), member); pos; \
         pos = hlist_entry_safe((pos)->member.next, __typeof__(*(pos)), member))
#define hlist_for_each_entry_safe(pos, n, head, member) \
    for (pos = hlist_entry_safe((head)->first, __typeof__(*pos), member); pos && ({ n = pos->member.next; 1; }); \
         pos = hlist_entry_safe(n, __typeof__(*pos), member))
#define hlist_for_each_entry_rcu(pos, head, member, ...) hlist_for_each_entry(pos, head, member)
#define hlist_add_head_rcu hlist_add_head
#define hlist_del_rcu hlist_del
#define hlist_del_init_rcu hlist_del_init

#endif
