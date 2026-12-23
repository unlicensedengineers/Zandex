/*
 * The CDM's imports (libwidevinecdm.so 4.10.3112.0 imports 184 symbols from
 * glibc, libgcc_s and ld.so). mlibc follows Linux's ABI for nearly all of
 * them (the same constants, struct stat, sigset_t, struct tm, jmp_buf fits),
 * so most bind to mlibc's own functions. What differs is translated here:
 *
 * - pthread_attr_t, pthread_mutexattr_t, pthread_condattr_t are 56, 4 and 4
 *   bytes in glibc and bigger in mlibc: the CDM's storage holds our own small
 *   record, turned into mlibc's attribute where it is used.
 * - pthread_key_t is 4 bytes in glibc (8 in mlibc).
 * - locale_t: glibc's C++ runtimes read __ctype_b and the case tables out of
 *   the locale object, so newlocale returns one in glibc's layout (the C
 *   locale; the CDM asks for nothing else) and the _l functions use mlibc's
 *   own, which are the C locale's.
 * - glibc-only names: __xstat64, the *64 aliases, the _chk functions,
 *   __isoc99_*, __ctype_*_loc, __register_atfork, __sched_cpucount,
 *   __libc_stack_end.
 * - syscall() and prctl() with Linux's numbers: raw (loader.c).
 * - __tls_get_addr: the loader's, for the CDM's TLS block.
 * - libgcc_s's unwinder: LLVM's libunwind, linked in.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "shim.h"

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <nl_types.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <unwind.h>
#include <wchar.h>

/* LLVM libunwind: one FDE at a time. */
extern void __register_frame(const void* fde);
/* Declared by no header. */
extern int __cxa_atexit(void (*fn)(void*), void* arg, void* dso);
extern void __cxa_finalize(void* dso);
extern void __stack_chk_fail(void);

/* --- Small glibc-only functions ------------------------------------------ */

static void* g_stack_end;   /* __libc_stack_end */

void shim_set_stack_end(void* end) {
    if (!g_stack_end) g_stack_end = end;
}

void shim_register_fde(const void* fde) {
    __register_frame(fde);
}

void shim_missing_import(void) {
    fprintf(stderr, "[cdm-shim] the CDM called an import the shim lacks (see the load's log)\n");
    abort();
}

static int g___xstat64(int ver, const char* path, struct stat* st) {
    (void)ver;
    return stat(path, st);
}

static int g___fxstat64(int ver, int fd, struct stat* st) {
    (void)ver;
    return fstat(fd, st);
}

static int g___register_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void), void* dso) {
    (void)dso;
    return pthread_atfork(prepare, parent, child);
}

static int g___sched_cpucount(size_t size, const unsigned long* set) {
    int n = 0;
    for (size_t i = 0; i < size / sizeof(unsigned long); ++i) n += __builtin_popcountl(set[i]);
    return n;
}

static void* g___memcpy_chk(void* d, const void* s, size_t n, size_t dn) {
    if (n > dn) {
        fprintf(stderr, "[cdm-shim] __memcpy_chk: buffer overflow\n");
        abort();
    }
    return memcpy(d, s, n);
}

static char* g___strncat_chk(char* d, const char* s, size_t n, size_t dn) {
    size_t dl = strlen(d), sl = strnlen(s, n);
    if (dl + sl + 1 > dn) {
        fprintf(stderr, "[cdm-shim] __strncat_chk: buffer overflow\n");
        abort();
    }
    return strncat(d, s, n);
}

static int g___vsnprintf_chk(char* s, size_t max, int flag, size_t slen, const char* fmt, va_list ap) {
    (void)flag;
    if (max > slen) {
        fprintf(stderr, "[cdm-shim] __vsnprintf_chk: buffer overflow\n");
        abort();
    }
    return vsnprintf(s, max, fmt, ap);
}

static int g___isoc99_vsscanf(const char* s, const char* fmt, va_list ap) {
    return vsscanf(s, fmt, ap);
}

static int g___isoc99_sscanf(const char* s, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsscanf(s, fmt, ap);
    va_end(ap);
    return r;
}

static size_t g___mbrlen(const char* s, size_t n, mbstate_t* ps) {
    return mbrlen(s, n, ps);
}

static size_t g___ctype_get_mb_cur_max(void) {
    return MB_CUR_MAX;
}

/* glibc's syscall(): Linux's numbers, -1 and errno on failure. */
static long g_syscall(long n, ...) {
    va_list ap;
    va_start(ap, n);
    long a[6];
    for (int i = 0; i < 6; ++i) a[i] = va_arg(ap, long);
    va_end(ap);
    long r = shim_raw_syscall(n, a[0], a[1], a[2], a[3], a[4], a[5]);
    if (r < 0 && r > -4096) {
        errno = (int)-r;
        return -1;
    }
    return r;
}

static int g_prctl(int option, ...) {
    va_list ap;
    va_start(ap, option);
    long a[4];
    for (int i = 0; i < 4; ++i) a[i] = va_arg(ap, long);
    va_end(ap);
    long r = shim_raw_syscall(157, option, a[0], a[1], a[2], a[3], 0);
    if (r < 0 && r > -4096) {
        errno = (int)-r;
        return -1;
    }
    return (int)r;
}

/* compiler-rt's / libgcc's 128-bit division, by shifting. */
static unsigned __int128 g___udivti3(unsigned __int128 n, unsigned __int128 d) {
    if (d == 0) __builtin_trap();
    if (d > n) return 0;
    unsigned __int128 q = 0, r = 0;
    for (int i = 127; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) {
            r -= d;
            q |= (unsigned __int128)1 << i;
        }
    }
    return q;
}

/* dlsym: logged, since what the CDM looks up says what it checks. The
   table's own names first. */
static void* g_dlsym(void* handle, const char* name) {
    int found = 0;
    void* p = shim_lookup(name, &found);
    shim_log("dlsym(%p, %s) -> %s", handle, name, found ? "the shim's" : "the process's");
    if (found) return p;
    return dlsym(handle, name);
}

/* --- pthread translations ------------------------------------------------ */

#define ATTR_MAGIC 0x5a415454u   /* "TTAZ" */

typedef struct {
    uint32_t magic;
    int detached;
    size_t stack_size;
} GlibcAttr;   /* in the CDM's 56-byte pthread_attr_t */

_Static_assert(sizeof(GlibcAttr) <= 56, "glibc's pthread_attr_t is 56 bytes");

static int g_pthread_attr_init(void* a) {
    memset(a, 0, 56);
    ((GlibcAttr*)a)->magic = ATTR_MAGIC;
    return 0;
}

static int g_pthread_attr_destroy(void* a) {
    memset(a, 0, 56);
    return 0;
}

static int g_pthread_attr_setdetachstate(void* a, int detached) {
    ((GlibcAttr*)a)->detached = detached == PTHREAD_CREATE_DETACHED;
    return 0;
}

static int g_pthread_attr_setstacksize(void* a, size_t size) {
    if (size < 16384) return EINVAL;
    ((GlibcAttr*)a)->stack_size = size;
    return 0;
}

static int g_pthread_create(pthread_t* t, const void* a, void* (*fn)(void*), void* arg) {
    const GlibcAttr* ga = a;
    if (!ga || ga->magic != ATTR_MAGIC) return pthread_create(t, NULL, fn, arg);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (ga->detached) pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (ga->stack_size) pthread_attr_setstacksize(&attr, ga->stack_size);
    int r = pthread_create(t, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    return r;
}

/* pthread_mutexattr_t: 4 bytes; the CDM never sets a type. */
static int g_pthread_mutexattr_init(uint32_t* a) {
    *a = 0;
    return 0;
}

static int g_pthread_mutexattr_destroy(uint32_t* a) {
    (void)a;
    return 0;
}

static int g_pthread_mutex_init(pthread_mutex_t* m, const uint32_t* a) {
    (void)a;
    return pthread_mutex_init(m, NULL);
}

/* pthread_condattr_t: 4 bytes holding the clock. */
static int g_pthread_condattr_init(uint32_t* a) {
    *a = CLOCK_REALTIME;
    return 0;
}

static int g_pthread_condattr_destroy(uint32_t* a) {
    (void)a;
    return 0;
}

static int g_pthread_condattr_setclock(uint32_t* a, clockid_t clock) {
    if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC) return EINVAL;
    *a = (uint32_t)clock;
    return 0;
}

static int g_pthread_cond_init(pthread_cond_t* c, const uint32_t* a) {
    if (!a || *a == CLOCK_REALTIME) return pthread_cond_init(c, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, (clockid_t)*a);
    int r = pthread_cond_init(c, &attr);
    pthread_condattr_destroy(&attr);
    return r;
}

/* pthread_key_t: 4 bytes, passed in a 32-bit register. */
static int g_pthread_key_create(uint32_t* key, void (*dtor)(void*)) {
    pthread_key_t k;
    int r = pthread_key_create(&k, dtor);
    if (r == 0) {
        if ((uint64_t)k > UINT32_MAX) {
            pthread_key_delete(k);
            return EAGAIN;
        }
        *key = (uint32_t)k;
    }
    return r;
}

static void* g_pthread_getspecific(uint32_t key) {
    return pthread_getspecific((pthread_key_t)key);
}

static int g_pthread_setspecific(uint32_t key, const void* value) {
    return pthread_setspecific((pthread_key_t)key, value);
}

/* --- Locales in glibc's layout --------------------------------------------- */

struct GlibcLocale {
    void* locales[13];
    const unsigned short* ctype_b;
    const int32_t* ctype_tolower;
    const int32_t* ctype_toupper;
    const char* names[13];
};

/* glibc's class bits on a little-endian machine (ctype.h's _ISbit). */
enum {
    kUpper = 0x100, kLower = 0x200, kAlpha = 0x400, kDigit = 0x800, kXdigit = 0x1000, kSpace = 0x2000,
    kPrint = 0x4000, kGraph = 0x8000, kBlank = 0x1, kCntrl = 0x2, kPunct = 0x4, kAlnum = 0x8,
};

static unsigned short gClass[384];
static int32_t gLower[384], gUpper[384];
static const unsigned short* gClassPtr = gClass + 128;
static const int32_t* gLowerPtr = gLower + 128;
static const int32_t* gUpperPtr = gUpper + 128;
static uint64_t gLocaleData[13][64];   /* never read in the C locale; not null */
static struct GlibcLocale gCLocale;
static __thread struct GlibcLocale* gThreadLocale;   /* null: the global one */

static void make_c_locale(void) {
    for (int c = -128; c < 256; ++c) {
        unsigned short m = 0;
        int32_t lo = c, up = c;
        if (c >= 0 && c < 128) {
            if (c >= 'A' && c <= 'Z') { m |= kUpper | kAlpha | kAlnum | kPrint | kGraph; lo = c + 32; }
            if (c >= 'a' && c <= 'z') { m |= kLower | kAlpha | kAlnum | kPrint | kGraph; up = c - 32; }
            if (c >= '0' && c <= '9') m |= kDigit | kXdigit | kAlnum | kPrint | kGraph;
            if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) m |= kXdigit;
            if (c == ' ' || (c >= '\t' && c <= '\r')) m |= kSpace;
            if (c == ' ' || c == '\t') m |= kBlank;
            if (c < 32 || c == 127) m |= kCntrl;
            if (c == ' ') m |= kPrint;
            if (c > 32 && c < 127 && !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
                m |= kPunct | kPrint | kGraph;
            }
        }
        gClass[c + 128] = m;
        gLower[c + 128] = lo;
        gUpper[c + 128] = up;
    }
    for (int i = 0; i < 13; ++i) {
        gCLocale.locales[i] = gLocaleData[i];
        gCLocale.names[i] = "C";
    }
    gCLocale.ctype_b = gClassPtr;
    gCLocale.ctype_tolower = gLowerPtr;
    gCLocale.ctype_toupper = gUpperPtr;
}

static void* g_newlocale(int mask, const char* name, void* base) {
    (void)mask;
    (void)base;
    shim_log("newlocale(%#x, \"%s\") -> C", mask, name ? name : "(null)");
    return &gCLocale;
}

static void g_freelocale(void* loc) {
    (void)loc;
}

static void* g_uselocale(void* loc) {
    void* old = gThreadLocale ? (void*)gThreadLocale : (void*)-1;   /* LC_GLOBAL_LOCALE */
    if (loc == (void*)-1) gThreadLocale = NULL;
    else if (loc) gThreadLocale = loc;
    return old;
}

static const unsigned short** g___ctype_b_loc(void) { return &gClassPtr; }
static const int32_t** g___ctype_tolower_loc(void) { return &gLowerPtr; }
static const int32_t** g___ctype_toupper_loc(void) { return &gUpperPtr; }

static double g_strtod_l(const char* s, char** e, void* l) { (void)l; return strtod(s, e); }
static float g_strtof_l(const char* s, char** e, void* l) { (void)l; return strtof(s, e); }
static long double g_strtold_l(const char* s, char** e, void* l) { (void)l; return strtold(s, e); }
static long long g_strtoll_l(const char* s, char** e, int b, void* l) { (void)l; return strtoll(s, e, b); }
static unsigned long long g_strtoull_l(const char* s, char** e, int b, void* l) { (void)l; return strtoull(s, e, b); }
static size_t g_strftime_l(char* s, size_t n, const char* f, const struct tm* t, void* l) {
    (void)l;
    return strftime(s, n, f, t);
}

/* --- The table ------------------------------------------------------------ */

typedef struct {
    const char* name;
    void* addr;
} Import;

#define SAME(f) { #f, (void*)&f }
#define AS(name, f) { name, (void*)&f }
#define OURS(f) { #f, (void*)&g_##f }

static Import gImports[] = {
    /* ld.so */
    AS("__tls_get_addr", shim_tls_get_addr),
    AS("__libc_stack_end", g_stack_end),
    /* libgcc_s */
    SAME(_Unwind_DeleteException), SAME(_Unwind_GetIP), SAME(_Unwind_GetLanguageSpecificData),
    SAME(_Unwind_GetRegionStart), SAME(_Unwind_RaiseException), SAME(_Unwind_Resume), SAME(_Unwind_SetGR),
    SAME(_Unwind_SetIP), OURS(__udivti3),
    /* glibc-only */
    OURS(__xstat64), OURS(__fxstat64), OURS(__register_atfork), OURS(__sched_cpucount), OURS(__memcpy_chk),
    OURS(__strncat_chk), OURS(__vsnprintf_chk), OURS(__isoc99_sscanf), OURS(__isoc99_vsscanf), OURS(__mbrlen),
    OURS(__ctype_get_mb_cur_max), OURS(__ctype_b_loc), OURS(__ctype_tolower_loc), OURS(__ctype_toupper_loc),
    AS("fopen64", fopen), AS("open64", open), AS("creat64", creat), AS("mmap64", mmap), AS("pread64", pread),
    AS("getrlimit64", getrlimit),
    OURS(syscall), OURS(prctl), OURS(dlsym),
    /* translated */
    OURS(pthread_attr_init), OURS(pthread_attr_destroy), OURS(pthread_attr_setdetachstate),
    OURS(pthread_attr_setstacksize), OURS(pthread_create), OURS(pthread_mutexattr_init),
    OURS(pthread_mutexattr_destroy), OURS(pthread_mutex_init), OURS(pthread_condattr_init),
    OURS(pthread_condattr_destroy), OURS(pthread_condattr_setclock), OURS(pthread_cond_init),
    OURS(pthread_key_create), OURS(pthread_getspecific), OURS(pthread_setspecific),
    OURS(newlocale), OURS(freelocale), OURS(uselocale), OURS(strtod_l), OURS(strtof_l), OURS(strtold_l),
    OURS(strtoll_l), OURS(strtoull_l), OURS(strftime_l),
    /* the same ABI */
    SAME(__cxa_atexit), SAME(__cxa_finalize), SAME(__errno_location), SAME(__stack_chk_fail), SAME(_exit),
    AS("_setjmp", _setjmp), SAME(longjmp), SAME(abort), SAME(bcmp), SAME(catclose), SAME(catgets), SAME(catopen),
    SAME(ceil), SAME(ceilf), SAME(clock_gettime), SAME(dlclose), SAME(exp), SAME(fclose), SAME(fcntl),
    SAME(fflush), SAME(fgets), SAME(floor), SAME(fprintf), SAME(fputc), SAME(fputwc), SAME(frexp), SAME(fwrite),
    SAME(getauxval), SAME(getc), SAME(getenv), SAME(geteuid), SAME(getpagesize), SAME(getpid), SAME(gettimeofday),
    SAME(getwc), SAME(gmtime_r), SAME(ldexp), SAME(localtime_r), SAME(log2), SAME(madvise), SAME(mbrtowc),
    SAME(mbsnrtowcs), SAME(mbsrtowcs), SAME(mbtowc), SAME(memchr), SAME(memcmp), SAME(memcpy), SAME(memmove),
    SAME(memset), SAME(mktime), SAME(mprotect), SAME(munmap), SAME(nanosleep), SAME(perror),
    SAME(pthread_cond_broadcast), SAME(pthread_cond_destroy), SAME(pthread_cond_signal),
    SAME(pthread_cond_timedwait), SAME(pthread_cond_wait), SAME(pthread_getaffinity_np),
    SAME(pthread_getname_np), SAME(pthread_getschedparam), SAME(pthread_join), SAME(pthread_mutex_destroy),
    SAME(pthread_mutex_lock), SAME(pthread_mutex_trylock), SAME(pthread_mutex_unlock), SAME(pthread_once),
    SAME(pthread_rwlock_destroy), SAME(pthread_rwlock_init), SAME(pthread_rwlock_rdlock),
    SAME(pthread_rwlock_unlock), SAME(pthread_rwlock_wrlock), SAME(pthread_self), SAME(pthread_setname_np),
    SAME(pthread_sigmask), SAME(qsort), SAME(rand), SAME(read), SAME(rint), SAME(round), SAME(sched_getaffinity),
    SAME(sched_setscheduler), SAME(sched_yield), SAME(sem_destroy), SAME(sem_init), SAME(sem_post),
    SAME(sem_trywait), SAME(sem_wait), SAME(setpriority), SAME(sigfillset), SAME(snprintf), SAME(strchr),
    SAME(strcmp), SAME(strerror), SAME(strerror_r), SAME(strlen), SAME(strncpy), SAME(strrchr), SAME(strtol),
    SAME(strtoul), SAME(strtoull), SAME(sysconf), SAME(timegm), SAME(uname), SAME(ungetc), SAME(ungetwc),
    SAME(usleep), SAME(vasprintf), SAME(vfprintf), SAME(vsnprintf), SAME(wcrtomb), SAME(wcslen),
    SAME(wcsnrtombs), SAME(wmemchr), SAME(write),
    /* data: the variables' addresses */
    AS("stdin", stdin), AS("stdout", stdout), AS("stderr", stderr),
};

void* shim_lookup(const char* name, int* found) {
    static int made;
    if (!made) {
        make_c_locale();
        made = 1;
    }
    for (size_t i = 0; i < sizeof(gImports) / sizeof(gImports[0]); ++i) {
        if (strcmp(gImports[i].name, name) == 0) {
            *found = 1;
            return gImports[i].addr;
        }
    }
    *found = 0;
    return NULL;
}
