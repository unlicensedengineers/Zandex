// SPDX-License-Identifier: GPL-2.0
/*
 * The Linux driver layer's runtime: printk and vsnprintf, strings, the heap,
 * random numbers, CRCs and bit helpers, on the Zandex kernel's IdrvKernelApi.
 */
#include <lkpi/lkpi.h>
#include <idrv/idrv.h>

const struct IdrvKernelApi* lkpi_api;
int lkpi_in_irq;
struct task_struct lkpi_current_task = { .pid = 0, .comm = "kworker" };
const char hex_asc[] = "0123456789abcdef";

/* ---- the heap ------------------------------------------------------------- */
/* A 16-byte header holds the size, for ksize and krealloc. */
struct lkpi_alloc_header { size_t size; size_t magic; };
#define LKPI_ALLOC_MAGIC 0x6c6b7069616c6c63ULL

void* kmalloc(size_t size, gfp_t flags) {
    if (size == 0) {
        return ZERO_SIZE_PTR;
    }
    struct lkpi_alloc_header* h = (struct lkpi_alloc_header*)lkpi_api->alloc(size + sizeof(*h));
    if (!h) {
        return NULL;
    }
    h->size = size;
    h->magic = LKPI_ALLOC_MAGIC;
    if (flags & __GFP_ZERO) {
        memset(h + 1, 0, size);
    }
    return h + 1;
}

void* kzalloc(size_t size, gfp_t flags) {
    return kmalloc(size, flags | __GFP_ZERO);
}

size_t ksize(const void* p) {
    if (ZERO_OR_NULL_PTR(p)) {
        return 0;
    }
    return ((const struct lkpi_alloc_header*)p - 1)->size;
}

void kfree(const void* p) {
    if (ZERO_OR_NULL_PTR(p)) {
        return;
    }
    struct lkpi_alloc_header* h = (struct lkpi_alloc_header*)p - 1;
    if (h->magic != LKPI_ALLOC_MAGIC) {
        printk(KERN_ERR "lkpi: kfree of a block it did not allocate (%p)\n", p);
        return;
    }
    h->magic = 0;
    lkpi_api->free(h);
}

void kfree_sensitive(const void* p) {
    if (!ZERO_OR_NULL_PTR(p)) {
        memset((void*)p, 0, ksize(p));
    }
    kfree(p);
}

void kvfree(const void* p) {
    kfree(p);
}

void* krealloc(const void* p, size_t size, gfp_t flags) {
    if (size == 0) {
        kfree(p);
        return ZERO_SIZE_PTR;
    }
    size_t old = ksize(p);
    if (old >= size) {
        return (void*)p;
    }
    void* n = kmalloc(size, flags);
    if (n && old) {
        memcpy(n, p, old);
    }
    if (n) {
        kfree(p);
    }
    return n;
}

/* Blocks of more than one page, with their order, for frees that do not say
 * it (__page_frag_cache_drain). */
#define LKPI_BIG_PAGES 256
static struct { unsigned long addr; unsigned int order; } lkpi_big_pages[LKPI_BIG_PAGES];

unsigned int lkpi_page_order(const void* addr) {
    for (int i = 0; i < LKPI_BIG_PAGES; ++i)
        if (lkpi_big_pages[i].addr == (unsigned long)addr) return lkpi_big_pages[i].order;
    return 0;
}

unsigned long __get_free_pages(gfp_t flags, unsigned int order) {
    void* virt = NULL;
    u64 phys = lkpi_api->dmaAlloc(1ULL << order, (flags & GFP_DMA32) ? (1ULL << 32) : 0, &virt);
    if (!phys) return 0;
    if (order) {
        for (int i = 0; i < LKPI_BIG_PAGES; ++i)
            if (!lkpi_big_pages[i].addr) {
                lkpi_big_pages[i].addr = (unsigned long)virt;
                lkpi_big_pages[i].order = order;
                break;
            }
    }
    return (unsigned long)virt;
}

unsigned long get_zeroed_page(gfp_t flags) {
    return __get_free_pages(flags, 0);   /* dmaAlloc zeroes */
}

void free_pages(unsigned long addr, unsigned int order) {
    if (addr) {
        if (order)
            for (int i = 0; i < LKPI_BIG_PAGES; ++i)
                if (lkpi_big_pages[i].addr == addr) lkpi_big_pages[i].addr = 0;
        lkpi_api->dmaFree(lkpi_api->virtToPhys((void*)addr), 1ULL << order);
    }
}

struct kmem_cache { unsigned int size; unsigned int align; void (*ctor)(void*); };

struct kmem_cache* kmem_cache_create(const char* name, unsigned int size, unsigned int align, slab_flags_t flags,
                                     void (*ctor)(void*)) {
    (void)name; (void)flags;
    struct kmem_cache* c = (struct kmem_cache*)kzalloc(sizeof(*c), GFP_KERNEL);
    if (c) {
        c->size = size;
        c->align = align;
        c->ctor = ctor;
    }
    return c;
}

void kmem_cache_destroy(struct kmem_cache* c) {
    kfree(c);
}

void* kmem_cache_alloc(struct kmem_cache* c, gfp_t flags) {
    void* p = kmalloc(c->size, flags);
    if (p && c->ctor) {
        c->ctor(p);
    }
    return p;
}

void* kmem_cache_zalloc(struct kmem_cache* c, gfp_t flags) {
    return kmem_cache_alloc(c, flags | __GFP_ZERO);
}

void kmem_cache_free(struct kmem_cache* c, void* p) {
    (void)c;
    kfree(p);
}

void* devm_kmalloc(struct device* dev, size_t size, gfp_t gfp) { (void)dev; return kmalloc(size, gfp); }
void* devm_kzalloc(struct device* dev, size_t size, gfp_t gfp) { (void)dev; return kzalloc(size, gfp); }
void devm_kfree(struct device* dev, const void* p) { (void)dev; kfree(p); }
char* devm_kstrdup(struct device* dev, const char* s, gfp_t gfp) { (void)dev; return kstrdup(s, gfp); }
void* devm_kmemdup(struct device* dev, const void* src, size_t len, gfp_t gfp) { (void)dev; return kmemdup(src, len, gfp); }

/* ---- strings --------------------------------------------------------------- */
void* memchr(const void* s, int c, size_t n) {
    const u8* p = (const u8*)s;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] == (u8)c) return (void*)(p + i);
    }
    return NULL;
}

void* memchr_inv(const void* s, int c, size_t n) {
    const u8* p = (const u8*)s;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != (u8)c) return (void*)(p + i);
    }
    return NULL;
}

size_t strlen(const char* s) { size_t n = 0; while (s[n]) ++n; return n; }
size_t strnlen(const char* s, size_t max) { size_t n = 0; while (n < max && s[n]) ++n; return n; }

int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (u8)*a - (u8)*b;
}

int strncmp(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i] || !a[i]) return (u8)a[i] - (u8)b[i];
    }
    return 0;
}

int strcasecmp(const char* a, const char* b) {
    while (*a && tolower(*a) == tolower(*b)) { ++a; ++b; }
    return tolower((u8)*a) - tolower((u8)*b);
}

int strncasecmp(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        int x = tolower((u8)a[i]), y = tolower((u8)b[i]);
        if (x != y || !x) return x - y;
    }
    return 0;
}

char* strcpy(char* dst, const char* src) { char* d = dst; while ((*d++ = *src++)) { } return dst; }

char* strncpy(char* dst, const char* src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; ++i) dst[i] = src[i];
    for (; i < n; ++i) dst[i] = 0;
    return dst;
}

char* strcat(char* dst, const char* src) { strcpy(dst + strlen(dst), src); return dst; }

size_t strlcpy(char* dst, const char* src, size_t size) {
    size_t len = strlen(src);
    if (size) {
        size_t n = len >= size ? size - 1 : len;
        memcpy(dst, src, n);
        dst[n] = 0;
    }
    return len;
}

char* strncat(char* dst, const char* src, size_t n) {
    char* d = dst + strlen(dst);
    while (n-- && *src) *d++ = *src++;
    *d = 0;
    return dst;
}

size_t strlcat(char* dst, const char* src, size_t size) {
    size_t d = strnlen(dst, size);
    if (d == size) return size + strlen(src);
    return d + strlcpy(dst + d, src, size - d);
}

ssize_t lkpi_strscpy(char* dst, const char* src, size_t size) {
    if (size == 0) return -E2BIG;
    size_t len = strnlen(src, size);
    if (len == size) {
        memcpy(dst, src, size - 1);
        dst[size - 1] = 0;
        return -E2BIG;
    }
    memcpy(dst, src, len + 1);
    return (ssize_t)len;
}

char* strchr(const char* s, int c) {
    for (;; ++s) {
        if (*s == (char)c) return (char*)s;
        if (!*s) return NULL;
    }
}

char* strrchr(const char* s, int c) {
    const char* last = NULL;
    for (;; ++s) {
        if (*s == (char)c) last = s;
        if (!*s) return (char*)last;
    }
}

char* strnchr(const char* s, size_t n, int c) {
    for (; n-- && *s; ++s) {
        if (*s == (char)c) return (char*)s;
    }
    return NULL;
}

char* strstr(const char* h, const char* n) {
    size_t ln = strlen(n);
    if (!ln) return (char*)h;
    for (; *h; ++h) {
        if (!strncmp(h, n, ln)) return (char*)h;
    }
    return NULL;
}

size_t strspn(const char* s, const char* accept) {
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) ++n;
    return n;
}

size_t strcspn(const char* s, const char* reject) {
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) ++n;
    return n;
}

char* strsep(char** s, const char* ct) {
    char* begin = *s;
    if (!begin) return NULL;
    char* end = begin + strcspn(begin, ct);
    if (*end) { *end++ = 0; *s = end; } else { *s = NULL; }
    return begin;
}

char* skip_spaces(const char* s) { while (isspace(*s)) ++s; return (char*)s; }

char* strim(char* s) {
    size_t size = strlen(s);
    if (!size) return s;
    char* end = s + size - 1;
    while (end >= s && isspace(*end)) end--;
    end[1] = 0;
    return skip_spaces(s);
}

char* kstrdup(const char* s, gfp_t gfp) {
    if (!s) return NULL;
    size_t len = strlen(s) + 1;
    char* d = (char*)kmalloc(len, gfp);
    if (d) memcpy(d, s, len);
    return d;
}

char* kstrndup(const char* s, size_t max, gfp_t gfp) {
    if (!s) return NULL;
    size_t len = strnlen(s, max);
    char* d = (char*)kmalloc(len + 1, gfp);
    if (d) { memcpy(d, s, len); d[len] = 0; }
    return d;
}

const char* kstrdup_const(const char* s, gfp_t gfp) { return kstrdup(s, gfp); }
void kfree_const(const void* x) { kfree(x); }

void* kmemdup(const void* src, size_t len, gfp_t gfp) {
    void* p = kmalloc(len, gfp);
    if (p) memcpy(p, src, len);
    return p;
}

void* kmemdup_array(const void* src, size_t n, size_t size, gfp_t gfp) { return kmemdup(src, n * size, gfp); }

char* kmemdup_nul(const char* s, size_t len, gfp_t gfp) {
    char* d = (char*)kmalloc(len + 1, gfp);
    if (d) { memcpy(d, s, len); d[len] = 0; }
    return d;
}

void* memdup_user(const void* src, size_t len) {
    void* p = kmemdup(src, len, GFP_KERNEL);
    return p ? p : ERR_PTR(-ENOMEM);
}

unsigned long simple_strtoul(const char* cp, char** endp, unsigned int base) {
    unsigned long result = 0;
    if (!base) {
        base = 10;
        if (cp[0] == '0') {
            base = 8;
            if (tolower(cp[1]) == 'x' && isxdigit(cp[2])) { base = 16; cp += 2; }
        }
    } else if (base == 16 && cp[0] == '0' && tolower(cp[1]) == 'x') {
        cp += 2;
    }
    for (;; ++cp) {
        int v;
        if (isdigit(*cp)) v = *cp - '0';
        else if (isxdigit(*cp)) v = tolower(*cp) - 'a' + 10;
        else break;
        if ((unsigned)v >= base) break;
        result = result * base + v;
    }
    if (endp) *endp = (char*)cp;
    return result;
}

long simple_strtol(const char* cp, char** endp, unsigned int base) {
    if (*cp == '-') return -(long)simple_strtoul(cp + 1, endp, base);
    return (long)simple_strtoul(cp, endp, base);
}

int kstrtoull(const char* s, unsigned int base, unsigned long long* res) {
    char* end;
    if (*s == '+') ++s;
    if (!*s) return -EINVAL;
    unsigned long long v = simple_strtoul(s, &end, base);
    if (*end == '\n') ++end;
    if (*end || end == s) return -EINVAL;
    *res = v;
    return 0;
}

int kstrtoul(const char* s, unsigned int base, unsigned long* res) {
    unsigned long long v; int r = kstrtoull(s, base, &v); if (!r) *res = v; return r;
}

int kstrtol(const char* s, unsigned int base, long* res) {
    unsigned long long v;
    int neg = *s == '-';
    int r = kstrtoull(s + neg, base, &v);
    if (!r) *res = neg ? -(long)v : (long)v;
    return r;
}

#define LKPI_KSTRTO(name, type, max)                                         \
    int name(const char* s, unsigned int base, type* res) {                 \
        unsigned long long v; int r = kstrtoull(s, base, &v);               \
        if (r) return r; if (v > (max)) return -ERANGE; *res = (type)v; return 0; }
LKPI_KSTRTO(kstrtouint, unsigned int, UINT_MAX)
LKPI_KSTRTO(kstrtou8, u8, U8_MAX)
LKPI_KSTRTO(kstrtou16, u16, U16_MAX)
LKPI_KSTRTO(kstrtou32, u32, U32_MAX)

int kstrtoint(const char* s, unsigned int base, int* res) {
    long v; int r = kstrtol(s, base, &v); if (!r) *res = (int)v; return r;
}

int kstrtos32(const char* s, unsigned int base, s32* res) { return kstrtoint(s, base, res); }

int kstrtobool(const char* s, bool* res) {
    if (!s) return -EINVAL;
    switch (s[0]) {
    case 'y': case 'Y': case '1': *res = true; return 0;
    case 'n': case 'N': case '0': *res = false; return 0;
    case 'o': case 'O':
        if (s[1] == 'n' || s[1] == 'N') { *res = true; return 0; }
        if (s[1] == 'f' || s[1] == 'F') { *res = false; return 0; }
        break;
    }
    return -EINVAL;
}

int hex_to_bin(unsigned char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    ch = tolower(ch);
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

int hex2bin(u8* dst, const char* src, size_t count) {
    while (count--) {
        int hi = hex_to_bin(*src++), lo = hex_to_bin(*src++);
        if (hi < 0 || lo < 0) return -EINVAL;
        *dst++ = (u8)(hi << 4 | lo);
    }
    return 0;
}

char* bin2hex(char* dst, const void* src, size_t count) {
    const u8* s = (const u8*)src;
    while (count--) dst = hex_byte_pack(dst, *s++);
    return dst;
}

/* ---- vsnprintf --------------------------------------------------------------- */
struct lkpi_out { char* buf; size_t size; size_t pos; };

static void out_char(struct lkpi_out* o, char c) {
    if (o->pos + 1 < o->size) o->buf[o->pos] = c;
    o->pos++;
}

static void out_str(struct lkpi_out* o, const char* s, int width, int precision, bool left) {
    if (!s) s = "(null)";
    int len = (int)strnlen(s, precision >= 0 ? (size_t)precision : (size_t)-1);
    if (!left) for (int i = len; i < width; ++i) out_char(o, ' ');
    for (int i = 0; i < len; ++i) out_char(o, s[i]);
    if (left) for (int i = len; i < width; ++i) out_char(o, ' ');
}

static void out_num(struct lkpi_out* o, unsigned long long v, bool neg, unsigned base, bool upper, int width,
                    int precision, bool left, bool zero, bool plus, bool space, bool alt) {
    char tmp[72];
    int n = 0;
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0 && precision != 0) tmp[n++] = '0';
    while (v) { tmp[n++] = digits[v % base]; v /= base; }
    while (n < precision) tmp[n++] = '0';
    char sign = neg ? '-' : plus ? '+' : space ? ' ' : 0;
    int prefix = (alt && base == 16) ? 2 : (alt && base == 8 && tmp[n - 1] != '0') ? 1 : 0;
    int total = n + (sign ? 1 : 0) + prefix;
    if (!left && !zero) for (int i = total; i < width; ++i) out_char(o, ' ');
    if (sign) out_char(o, sign);
    if (prefix) { out_char(o, '0'); if (base == 16) out_char(o, upper ? 'X' : 'x'); }
    if (!left && zero) for (int i = total; i < width; ++i) out_char(o, '0');
    while (n) out_char(o, tmp[--n]);
    if (left) for (int i = total; i < width; ++i) out_char(o, ' ');
}

static const char* lkpi_errname(int err) {
    switch (err < 0 ? -err : err) {
    case EPERM: return "EPERM"; case ENOENT: return "ENOENT"; case EIO: return "EIO";
    case ENOMEM: return "ENOMEM"; case EBUSY: return "EBUSY"; case EEXIST: return "EEXIST";
    case ENODEV: return "ENODEV"; case EINVAL: return "EINVAL"; case ENOSPC: return "ENOSPC";
    case EOPNOTSUPP: return "EOPNOTSUPP"; case ETIMEDOUT: return "ETIMEDOUT"; case EAGAIN: return "EAGAIN";
    case ENOBUFS: return "ENOBUFS"; case ENOTSUPP: return "ENOTSUPP"; case EPROBE_DEFER: return "EPROBE_DEFER";
    case EALREADY: return "EALREADY"; case EINPROGRESS: return "EINPROGRESS"; case ENOLINK: return "ENOLINK";
    }
    return NULL;
}

/* %p extensions; returns the characters of fmt it used after 'p'. */
static int out_pointer(struct lkpi_out* o, const char* fmt, void* p, int width, int precision, bool left) {
    char tmp[64];
    switch (fmt[0]) {
    case 'M': case 'm': {
        const u8* a = (const u8*)p;
        bool colon = fmt[0] == 'M';
        int k = 0;
        for (int i = 0; i < 6; ++i) {
            if (i && colon) tmp[k++] = ':';
            tmp[k++] = hex_asc_hi(a[i]);
            tmp[k++] = hex_asc_lo(a[i]);
        }
        tmp[k] = 0;
        out_str(o, tmp, width, -1, left);
        int used = 1;
        if (fmt[1] == 'F' || fmt[1] == 'R') used = 2;
        return used;
    }
    case 'I': case 'i': {
        if (fmt[1] == '4') {
            const u8* a = (const u8*)p;
            snprintf(tmp, sizeof(tmp), "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
            out_str(o, tmp, width, -1, left);
            return 2;
        }
        if (fmt[1] == '6') {
            const u8* a = (const u8*)p;
            int k = 0;
            for (int i = 0; i < 16; i += 2) {
                k += snprintf(tmp + k, sizeof(tmp) - k, "%s%x", i ? ":" : "", a[i] << 8 | a[i + 1]);
            }
            out_str(o, tmp, width, -1, left);
            return fmt[2] == 'c' ? 3 : 2;
        }
        if (fmt[1] == 'S') return 2;
        return 1;
    }
    case 'h': {
        const u8* a = (const u8*)p;
        char sep = fmt[1] == 'C' ? ':' : fmt[1] == 'D' ? '-' : fmt[1] == 'N' ? 0 : ' ';
        int n = width > 0 ? width : 1;
        if (n > 64) n = 64;
        for (int i = 0; i < n; ++i) {
            if (i && sep) out_char(o, sep);
            out_char(o, hex_asc_hi(a[i]));
            out_char(o, hex_asc_lo(a[i]));
        }
        return (fmt[1] == 'C' || fmt[1] == 'D' || fmt[1] == 'N') ? 2 : 1;
    }
    case 'E': {
        const char* s = (const char*)p;
        out_str(o, s, width, precision, left);
        int used = 1;
        while (isalpha(fmt[used])) used++;
        return used;
    }
    case 'e': {
        long err = (long)p;
        const char* name = lkpi_errname((int)err);
        if (name) {
            if (err < 0) out_char(o, '-');
            out_str(o, name, 0, -1, false);
        } else {
            out_num(o, err < 0 ? -err : err, err < 0, 10, false, 0, -1, false, false, false, false, false);
        }
        return 1;
    }
    case 'V': {
        struct va_format { const char* fmt; va_list* va; } const* vf = (const void*)p;
        va_list copy;
        va_copy(copy, *vf->va);
        int n = vsnprintf(o->pos < o->size ? o->buf + o->pos : NULL, o->pos < o->size ? o->size - o->pos : 0,
                          vf->fmt, copy);
        va_end(copy);
        o->pos += n;
        return 1;
    }
    case 'S': case 's': case 'B': case 'F': case 'f': case 'K': case 'x': case 'a': case 'd': case 'D':
    case 'U': case 'g': case 'G': case 'R': case 'r': case 'b': case 'n': {
        int used = 1;
        while (isalnum(fmt[used])) used++;
        if (fmt[0] == 'a' && fmt[1] == 'd') {
            out_num(o, *(const u64*)p, false, 16, false, 18, -1, false, true, false, false, true);
            return used;
        }
        out_num(o, (unsigned long)p, false, 16, false, 0, -1, false, false, false, false, true);
        return used;
    }
    default:
        /* plain %p: hex digits without 0x, as Linux prints them (unhashed) */
        out_num(o, (unsigned long)p, false, 16, false, width, -1, left, false, false, false, false);
        return 0;
    }
}

int vsnprintf(char* buf, size_t size, const char* fmt, va_list args) {
    struct lkpi_out o = { buf, size, 0 };
    for (; *fmt; ++fmt) {
        if (*fmt != '%') { out_char(&o, *fmt); continue; }
        ++fmt;
        bool left = false, zero = false, plus = false, space = false, alt = false;
        for (;; ++fmt) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') zero = true;
            else if (*fmt == '+') plus = true;
            else if (*fmt == ' ') space = true;
            else if (*fmt == '#') alt = true;
            else break;
        }
        int width = -1, precision = -1;
        if (*fmt == '*') { width = va_arg(args, int); if (width < 0) { left = true; width = -width; } ++fmt; }
        else { while (isdigit(*fmt)) { width = (width < 0 ? 0 : width) * 10 + (*fmt++ - '0'); } }
        if (*fmt == '.') {
            ++fmt;
            precision = 0;
            if (*fmt == '*') { precision = va_arg(args, int); ++fmt; }
            else { while (isdigit(*fmt)) precision = precision * 10 + (*fmt++ - '0'); }
        }
        int lng = 0;   /* 0 int, 1 long, 2 long long, -1 short, -2 char, 3 size_t */
        for (;; ++fmt) {
            if (*fmt == 'l') lng = lng == 1 ? 2 : 1;
            else if (*fmt == 'h') lng = lng == -1 ? -2 : -1;
            else if (*fmt == 'z' || *fmt == 'Z' || *fmt == 't' || *fmt == 'j') lng = 3;
            else if (*fmt == 'L' || *fmt == 'q') lng = 2;
            else break;
        }
        char c = *fmt;
        if (!c) break;
        switch (c) {
        case '%': out_char(&o, '%'); break;
        case 'c': {
            char ch = (char)va_arg(args, int);
            if (!left) for (int i = 1; i < width; ++i) out_char(&o, ' ');
            out_char(&o, ch);
            if (left) for (int i = 1; i < width; ++i) out_char(&o, ' ');
            break;
        }
        case 's': out_str(&o, va_arg(args, const char*), width, precision, left); break;
        case 'p': fmt += out_pointer(&o, fmt + 1, va_arg(args, void*), width, precision, left); break;
        case 'd': case 'i': {
            long long v;
            if (lng == 2) v = va_arg(args, long long);
            else if (lng == 1 || lng == 3) v = va_arg(args, long);
            else v = va_arg(args, int);
            if (lng == -1) v = (short)v;
            if (lng == -2) v = (signed char)v;
            out_num(&o, v < 0 ? -(unsigned long long)v : (unsigned long long)v, v < 0, 10, false, width, precision,
                    left, zero, plus, space, false);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            unsigned long long v;
            if (lng == 2) v = va_arg(args, unsigned long long);
            else if (lng == 1 || lng == 3) v = va_arg(args, unsigned long);
            else v = va_arg(args, unsigned int);
            if (lng == -1) v = (unsigned short)v;
            if (lng == -2) v = (unsigned char)v;
            unsigned base = c == 'o' ? 8 : c == 'u' ? 10 : 16;
            out_num(&o, v, false, base, c == 'X', width, precision, left, zero, false, false, alt);
            break;
        }
        default: out_char(&o, '%'); out_char(&o, c); break;
        }
    }
    if (size) buf[o.pos < size ? o.pos : size - 1] = 0;
    return (int)o.pos;
}

int vscnprintf(char* buf, size_t size, const char* fmt, va_list args) {
    int n = vsnprintf(buf, size, fmt, args);
    if (size == 0) return 0;
    return n < (int)size ? n : (int)size - 1;
}

int snprintf(char* buf, size_t size, const char* fmt, ...) {
    va_list a; va_start(a, fmt); int n = vsnprintf(buf, size, fmt, a); va_end(a); return n;
}

int scnprintf(char* buf, size_t size, const char* fmt, ...) {
    va_list a; va_start(a, fmt); int n = vscnprintf(buf, size, fmt, a); va_end(a); return n;
}

int sprintf(char* buf, const char* fmt, ...) {
    va_list a; va_start(a, fmt); int n = vsnprintf(buf, 4096, fmt, a); va_end(a); return n;
}

/* The kernel's sscanf as drivers use it: %d %i %u %x %o with h/hh/l/ll, %s,
 * %c, %n, %%, whitespace and literal characters. */
int vsscanf(const char* buf, const char* fmt, va_list args) {
    const char* s = buf;
    int done = 0;
    while (*fmt) {
        if (*fmt == ' ' || *fmt == '\t' || *fmt == '\n') {
            while (*fmt == ' ' || *fmt == '\t' || *fmt == '\n') fmt++;
            while (*s == ' ' || *s == '\t' || *s == '\n') s++;
            continue;
        }
        if (*fmt != '%' || fmt[1] == '%') {
            if (*fmt == '%') fmt++;
            if (*s != *fmt) break;
            s++, fmt++;
            continue;
        }
        fmt++;
        bool skip = false;
        if (*fmt == '*') { skip = true; fmt++; }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        int size = 0; /* -2 hh, -1 h, 0 int, 1 l, 2 ll */
        while (*fmt == 'h' || *fmt == 'l' || *fmt == 'z' || *fmt == 'L') {
            size += *fmt == 'h' ? -1 : 1;
            fmt++;
        }
        char conv = *fmt++;
        if (conv == 'n') {
            if (!skip) *va_arg(args, int*) = (int)(s - buf);
            continue;
        }
        if (!*s) break;
        if (conv == 'c') {
            int n = width ? width : 1;
            char* out = skip ? NULL : va_arg(args, char*);
            for (int i = 0; i < n && *s; i++, s++) if (out) out[i] = *s;
            if (!skip) done++;
            continue;
        }
        while (*s == ' ' || *s == '\t' || *s == '\n') s++;
        if (conv == 's') {
            char* out = skip ? NULL : va_arg(args, char*);
            int n = 0;
            while (*s && *s != ' ' && *s != '\t' && *s != '\n' && (!width || n < width)) {
                if (out) out[n] = *s;
                n++, s++;
            }
            if (out) out[n] = 0;
            if (!skip) done++;
            continue;
        }
        unsigned int base = conv == 'x' || conv == 'X' ? 16 : conv == 'o' ? 8 : conv == 'i' ? 0 : 10;
        if (conv != 'd' && conv != 'i' && conv != 'u' && base == 10) break;
        char digits[32];
        int n = 0, max = width && width < 31 ? width : 31;
        if (*s == '-' || *s == '+') digits[n++] = *s++;
        while (*s && n < max) {
            char c = *s;
            bool ok = (c >= '0' && c <= '9') || ((base == 16 || base == 0) && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == 'x' || c == 'X'));
            if (!ok) break;
            digits[n++] = *s++;
        }
        digits[n] = 0;
        if (n == 0 || (n == 1 && (digits[0] == '-' || digits[0] == '+'))) break;
        char* end;
        long long v = digits[0] == '-' ? simple_strtol(digits, &end, base) : (long long)simple_strtoul(digits, &end, base);
        if (end == digits) break;
        if (!skip) {
            void* p = va_arg(args, void*);
            if (size <= -2) *(u8*)p = (u8)v;
            else if (size == -1) *(u16*)p = (u16)v;
            else if (size == 0) *(int*)p = (int)v;
            else *(long long*)p = v;
            done++;
        }
    }
    return done;
}

int sscanf(const char* buf, const char* fmt, ...) {
    va_list a; va_start(a, fmt); int n = vsscanf(buf, fmt, a); va_end(a); return n;
}

char* kvasprintf(gfp_t gfp, const char* fmt, va_list args) {
    va_list copy;
    va_copy(copy, args);
    int len = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    char* p = (char*)kmalloc(len + 1, gfp);
    if (p) vsnprintf(p, len + 1, fmt, args);
    return p;
}

char* kasprintf(gfp_t gfp, const char* fmt, ...) {
    va_list a; va_start(a, fmt); char* p = kvasprintf(gfp, fmt, a); va_end(a); return p;
}

/* ---- printk ---------------------------------------------------------------------- */
int vprintk(const char* fmt, va_list args) {
    char line[512];
    int level = 6;
    bool cont = false;
    while (fmt[0] == KERN_SOH[0] && fmt[1]) {
        if (fmt[1] == 'c') cont = true;
        else if (fmt[1] >= '0' && fmt[1] <= '7') level = fmt[1] - '0';
        fmt += 2;
    }
    if (level > 6) return 0;   /* KERN_DEBUG */
    int k = 0;
    if (!cont) k = snprintf(line, sizeof(line), "[linux] ");
    int n = vsnprintf(line + k, sizeof(line) - k - 1, fmt, args);
    size_t len = strnlen(line, sizeof(line) - 1);
    if (!cont && (len == 0 || line[len - 1] != '\n') && len < sizeof(line) - 1) {
        /* printk always ends a line unless KERN_CONT follows; keep the log readable */
        line[len++] = '\n';
        line[len] = 0;
    }
    lkpi_api->log(line);
    return n;
}

int printk(const char* fmt, ...) {
    va_list a; va_start(a, fmt); int n = vprintk(fmt, a); va_end(a); return n;
}

void print_hex_dump(const char* level, const char* prefix, int type, int rowsize, int groupsize, const void* buf,
                    size_t len, bool ascii) {
    (void)groupsize; (void)ascii;
    const u8* p = (const u8*)buf;
    if (rowsize <= 0 || rowsize > 32) rowsize = 16;
    for (size_t i = 0; i < len; i += rowsize) {
        char line[128];
        int k = 0;
        if (type == DUMP_PREFIX_OFFSET) k += snprintf(line + k, sizeof(line) - k, "%08zx: ", i);
        for (size_t j = i; j < len && j < i + rowsize; ++j) k += snprintf(line + k, sizeof(line) - k, "%02x ", p[j]);
        printk("%s%s%s\n", level, prefix, line);
    }
}

int hex_dump_to_buffer(const void* buf, size_t len, int rowsize, int groupsize, char* linebuf, size_t linebuflen,
                       bool ascii) {
    (void)rowsize; (void)groupsize; (void)ascii;
    const u8* p = (const u8*)buf;
    int k = 0;
    for (size_t i = 0; i < len && (size_t)k + 3 < linebuflen; ++i) k += snprintf(linebuf + k, linebuflen - k, "%02x ", p[i]);
    return k;
}

void lkpi_warn(const char* file, int line, const char* cond) {
    printk(KERN_WARNING "WARNING at %s:%d: %s\n", file, line, cond);
}

void lkpi_bug(const char* file, int line) {
    printk(KERN_EMERG "BUG at %s:%d; the driver stops here\n", file, line);
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

/* ---- random numbers, CRCs, bits ---------------------------------------------------- */
void get_random_bytes(void* buf, size_t len) { lkpi_api->random(buf, len); }
u32 get_random_u32(void) { u32 v; get_random_bytes(&v, sizeof(v)); return v; }
u16 get_random_u16(void) { u16 v; get_random_bytes(&v, sizeof(v)); return v; }
u8 get_random_u8(void) { u8 v; get_random_bytes(&v, sizeof(v)); return v; }
u64 get_random_u64(void) { u64 v; get_random_bytes(&v, sizeof(v)); return v; }

u32 crc32_le(u32 crc, const unsigned char* p, size_t len) {
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
    return crc;
}

u32 crc32_be(u32 crc, const unsigned char* p, size_t len) {
    while (len--) {
        crc ^= (u32)*p++ << 24;
        for (int i = 0; i < 8; i++) crc = (crc << 1) ^ ((crc & 0x80000000) ? 0x04c11db7 : 0);
    }
    return crc;
}

u16 crc_ccitt(u16 crc, const u8* buffer, size_t len) {
    while (len--) {
        crc ^= *buffer++;
        for (int i = 0; i < 8; i++) crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
    }
    return crc;
}

u8 crc8(const u8* table, const u8* pdata, size_t nbytes, u8 crc) {
    while (nbytes--) crc = table[(crc ^ *pdata++) & 0xff];
    return crc;
}

u8 bitrev8(u8 x) {
    x = (u8)((x >> 4) | (x << 4));
    x = (u8)(((x & 0xcc) >> 2) | ((x & 0x33) << 2));
    return (u8)(((x & 0xaa) >> 1) | ((x & 0x55) << 1));
}
u16 bitrev16(u16 x) { return (u16)(bitrev8(x & 0xff) << 8 | bitrev8(x >> 8)); }
u32 bitrev32(u32 x) { return (u32)bitrev16(x & 0xffff) << 16 | bitrev16(x >> 16); }

unsigned long find_next_bit(const unsigned long* addr, unsigned long size, unsigned long offset) {
    for (unsigned long i = offset; i < size; ++i) {
        if (!(i % BITS_PER_LONG) && !addr[i / BITS_PER_LONG]) { i += BITS_PER_LONG - 1; continue; }
        if (test_bit(i, addr)) return i;
    }
    return size;
}

unsigned long find_next_zero_bit(const unsigned long* addr, unsigned long size, unsigned long offset) {
    for (unsigned long i = offset; i < size; ++i) {
        if (!test_bit(i, addr)) return i;
    }
    return size;
}

unsigned long find_last_bit(const unsigned long* addr, unsigned long size) {
    for (unsigned long i = size; i-- > 0;) {
        if (test_bit(i, addr)) return i;
    }
    return size;
}

void sort(void* base, size_t num, size_t size, int (*cmp)(const void*, const void*), void (*swp)(void*, void*, int)) {
    u8* b = (u8*)base;
    for (size_t i = 1; i < num; ++i) {
        for (size_t j = i; j > 0 && cmp(b + (j - 1) * size, b + j * size) > 0; --j) {
            if (swp) {
                swp(b + (j - 1) * size, b + j * size, (int)size);
            } else {
                for (size_t k = 0; k < size; ++k) {
                    u8 t = b[(j - 1) * size + k]; b[(j - 1) * size + k] = b[j * size + k]; b[j * size + k] = t;
                }
            }
        }
    }
}

void* bsearch(const void* key, const void* base, size_t num, size_t size, int (*cmp)(const void*, const void*)) {
    const u8* b = (const u8*)base;
    size_t lo = 0, hi = num;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int r = cmp(key, b + mid * size);
        if (r == 0) return (void*)(b + mid * size);
        if (r < 0) hi = mid; else lo = mid + 1;
    }
    return NULL;
}

__wsum csum_partial(const void* buff, int len, __wsum sum) {
    const u8* p = (const u8*)buff;
    u64 s = sum;
    for (int i = 0; i + 1 < len; i += 2) s += (u32)(p[i] | p[i + 1] << 8);
    if (len & 1) s += p[len - 1];
    while (s >> 32) s = (s & 0xffffffff) + (s >> 32);
    return (__wsum)s;
}

__sum16 ip_compute_csum(const void* buff, int len) {
    return csum_fold(csum_partial(buff, len, 0));
}
