// InstantOS disks suite (freestanding, raw syscalls; /bin/login of the suite
// ISO, tools/run-disks-suite.sh). The disk (tools/disks-suite/make-disk.sh) is
// a GPT disk whose InstantOS partition is the root; every other partition the
// kernel can read must be mounted read-only at /XTDrives/<label> (or /XTDrives/diskNpM),
// the rest skipped. /disks-manifest.txt on the root says what must be there:
//
//   M <tab> /XTDrives/NAME <tab> FSTYPE  a mount (stat, /XTDrives lists it, /etc/mtab "ro")
//   D <tab> PATH <tab> COUNT             a directory, COUNT entries without . and ..
//                                        (-1: not checked); every child the
//                                        manifest names must be listed
//   PATH <tab> SIZE <tab> SHA256         a file: read whole, sized and hashed
//   L <tab> PATH <tab> TARGET            a symlink: lstat and readlink
//   X <tab> PATH                         must not exist
//
// Then every write path on each mount must fail with EROFS (see test_erofs),
// the files read again must be unchanged, and the root must still be
// writable. The host checks afterwards that no byte outside the root partition
// changed. Output: "[disks] SCORE pass=N total=N fail=N pct=N", "[disks] END".
#include "../os-testsuite/ostest.h"
#include "sha256.h"

enum { N_MKNOD = 123 };
enum { E_PERM_ = 1, E_XDEV = 18, E_ROFS = 30 };
#define S_IFIFO 0010000

// ---------------------------------------------------------------- output
static int g_secFails = 0;
static void sec(const char* name) { section(name); g_secFails = 0; }

static void failhead(void) {
    if (g_secFails == 40) sw("  (further failures in this section are counted, not printed)\n");
}
// A check whose failure names the path and the value seen.
static void ckp(int cond, const char* what, const char* path, i64 got) {
    g_total++;
    if (cond) { g_pass++; return; }
    failhead();
    if (g_secFails++ >= 40) return;
    sw("  FAIL: "); sw(what);
    if (path) { sw(" "); sw(path); }
    sw(" got="); sdec(got); sw("\n");
}
static void info(const char* a, const char* b) { sw("[disks] "); sw(a); if (b) sw(b); sw("\n"); }

// ---------------------------------------------------------------- strings
static void scpy(char* d, const char* s) { while ((*d++ = *s++)) {} }
static void scat(char* d, const char* s) { while (*d) d++; scpy(d, s); }
static int sprefix(const char* s, const char* p) { while (*p) if (*s++ != *p++) return 0; return 1; }
static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int name_eq(const char* a, const char* b, int ci) {
    if (!ci) return sstreq(a, b);
    for (;; a++, b++) { if (lower((u8)*a) != lower((u8)*b)) return 0; if (!*a) return 1; }
}
static int scontains(const char* s, const char* n) { return contains(s, slen(s), n); }
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static i64 parse_i64(const char* s) {
    int negv = 0; i64 v = 0;
    if (*s == '-') { negv = 1; s++; }
    if (*s < '0' || *s > '9') return -999999;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return negv ? -v : v;
}

// ---------------------------------------------------------------- manifest
#define MAX_FILES 4096
#define MAX_DIRS 256
#define MAX_LINKS 64
#define MAX_MOUNTS 16
#define MAX_ABSENT 64
struct FileE { char* path; u64 size; u8 sha[32]; int m; };
struct DirE { char* path; i64 count; int m; };
struct LinkE { char* path; char* target; int m; };
struct MountE { char* dir; char* fs; int fat; };
static struct FileE g_files[MAX_FILES]; static int g_nf;
static struct DirE g_dirs[MAX_DIRS]; static int g_nd;
static struct LinkE g_links[MAX_LINKS]; static int g_nl;
static struct MountE g_mounts[MAX_MOUNTS]; static int g_nm;
static char* g_absent[MAX_ABSENT]; static int g_nx;
#define MAN_CAP (1u << 20)
static char* g_man;   // MAN_CAP bytes, mmap'd at start (keeps .bss small)
static int g_badLines;

static int mount_of(const char* p) {
    int best = -1; u64 bestLen = 0;
    for (int i = 0; i < g_nm; i++) {
        u64 n = slen(g_mounts[i].dir);
        if (sprefix(p, g_mounts[i].dir) && (p[n] == '/' || p[n] == 0) && n > bestLen) { best = i; bestLen = n; }
    }
    return best;
}

static int split_tabs(char* line, char** f, int max) {
    int n = 0; f[n++] = line;
    for (char* p = line; *p; p++) if (*p == '\t') { *p = 0; if (n < max) f[n++] = p + 1; }
    return n;
}

static i64 read_file(const char* path, void* buf, u64 cap) {
    i64 h = t_open(path, O_RDONLY, 0);
    if (h < 0) return h;
    u64 got = 0;
    for (;;) {
        if (got >= cap) break;
        i64 r = t_read(h, (u8*)buf + got, cap - got);
        if (r < 0) { t_close(h); return r; }
        if (r == 0) break;
        got += (u64)r;
    }
    t_close(h);
    return (i64)got;
}

static void parse_manifest(u64 len) {
    g_man[len] = 0;
    char* p = g_man;
    while (*p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        if (!line[0] || line[0] == '#') continue;
        char* f[6]; int n = split_tabs(line, f, 6);
        if (line[0] == '/' && n == 3 && slen(f[2]) == 64 && g_nf < MAX_FILES) {
            struct FileE* e = &g_files[g_nf];
            e->path = f[0]; e->size = (u64)parse_i64(f[1]);
            int okh = 1;
            for (int i = 0; i < 32; i++) {
                int a = hexval(f[2][2*i]), b = hexval(f[2][2*i+1]);
                if (a < 0 || b < 0) okh = 0;
                e->sha[i] = (u8)(a * 16 + b);
            }
            if (okh) g_nf++; else g_badLines++;
        } else if (sstreq(f[0], "M") && n == 3 && g_nm < MAX_MOUNTS) {
            g_mounts[g_nm].dir = f[1]; g_mounts[g_nm].fs = f[2];
            g_mounts[g_nm].fat = sstreq(f[2], "fat32"); g_nm++;
        } else if (sstreq(f[0], "D") && n == 3 && g_nd < MAX_DIRS) {
            g_dirs[g_nd].path = f[1]; g_dirs[g_nd].count = parse_i64(f[2]); g_nd++;
        } else if (sstreq(f[0], "L") && n == 3 && g_nl < MAX_LINKS) {
            g_links[g_nl].path = f[1]; g_links[g_nl].target = f[2]; g_nl++;
        } else if (sstreq(f[0], "X") && n == 2 && g_nx < MAX_ABSENT) {
            g_absent[g_nx++] = f[1];
        } else {
            g_badLines++;
        }
    }
    // Mount lines come first in each block, but resolve owners after all are known.
    for (int i = 0; i < g_nf; i++) g_files[i].m = mount_of(g_files[i].path);
    for (int i = 0; i < g_nd; i++) g_dirs[i].m = mount_of(g_dirs[i].path);
    for (int i = 0; i < g_nl; i++) g_links[i].m = mount_of(g_links[i].path);
}

// ---------------------------------------------------------------- helpers
static struct DirEntry g_ents[2048];
static int is_dot(const char* n) { return n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0)); }

// readdir PATH into g_ents; returns the entry count (without . and ..
// in *real) or -errno.
static i64 list_dir(const char* path, i64* real) {
    memset(g_ents, 0, sizeof g_ents);
    i64 n = SC3(N_READDIR, path, g_ents, 2048);
    if (n < 0) return n;
    i64 r = 0;
    for (i64 i = 0; i < n; i++) if (!is_dot(g_ents[i].name)) r++;
    *real = r;
    return n;
}
static int listed(i64 n, const char* name, int ci) {
    for (i64 i = 0; i < n; i++) if (name_eq(g_ents[i].name, name, ci)) return 1;
    return 0;
}
static const char* base_name(const char* p) { const char* b = p; for (; *p; p++) if (*p == '/') b = p + 1; return b; }
static int parent_is(const char* p, const char* dir) {
    u64 n = slen(dir);
    if (!sprefix(p, dir) || p[n] != '/') return 0;
    for (const char* q = p + n + 1; *q; q++) if (*q == '/') return 0;
    return p[n + 1] != 0;
}

static u8 g_chunk[65536];
#define DATA_CAP (4u << 20)
static u8* g_data;    // DATA_CAP bytes, mmap'd at start

// Hashes PATH reading CHUNK bytes at a time; *size gets fstat's size, *got the
// bytes read. Returns 0 or -errno.
static i64 hash_file(const char* path, u64 chunk, u8 out[32], u64* size, u64* got) {
    i64 h = t_open(path, O_RDONLY, 0);
    if (h < 0) return h;
    struct Stat st; memset(&st, 0, sizeof st);
    i64 fs = SC2(N_FSTAT, h, &st);
    *size = fs == 0 ? st.size : (u64)-1;
    Sha256 s; sha256_init(&s);
    u64 total = 0; i64 rc = 0;
    for (;;) {
        i64 r = t_read(h, g_chunk, chunk);
        if (r < 0) { rc = r; break; }
        if (r == 0) break;
        sha256_update(&s, g_chunk, (u64)r);
        total += (u64)r;
        if (total > (1ull << 32)) { rc = -E_INVAL; break; }   // runaway read
    }
    t_close(h);
    sha256_final(&s, out);
    *got = total;
    return rc;
}

static void sha_hex(const u8* d, char* out) {
    static const char* hx = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { out[2*i] = hx[d[i] >> 4]; out[2*i+1] = hx[d[i] & 15]; }
    out[64] = 0;
}

// The whole check of one manifest file: stat, fstat, bytes read, hash.
static int verify_file(const struct FileE* e, u64 chunk, const char* tag) {
    u8 sum[32]; u64 size = 0, got = 0;
    struct Stat st; memset(&st, 0, sizeof st);
    i64 sr = SC2(N_STAT, e->path, &st);
    ckp(sr == 0 && (st.mode & S_IFMT) == S_IFREG, tag, e->path, sr == 0 ? (i64)st.mode : sr);
    ckp(sr != 0 || st.size == e->size, "stat size", e->path, (i64)st.size);
    i64 r = hash_file(e->path, chunk, sum, &size, &got);
    ckp(r == 0, "open+read", e->path, r);
    if (r != 0) return 0;
    ckp(size == e->size, "fstat size", e->path, (i64)size);
    ckp(got == e->size, "bytes read", e->path, (i64)got);
    int same = smemcmp(sum, e->sha, 32) == 0;
    ckp(same, "sha256", e->path, (i64)got);
    if (!same && g_secFails <= 40) { char hx[65]; sha_hex(sum, hx); sw("        got sha256 "); sw(hx); sw("\n"); }
    return same && got == e->size;
}

static void wait_for_root(void) {
    struct Stat st;
    for (int i = 0; i < 60; i++) {
        if (SC2(N_STAT, "/disks-manifest.txt", &st) == 0) return;
        msleep(500);
    }
}

// ---------------------------------------------------------------- self-test
static void test_sha_selftest(void) {
    sec("sha256 self-test");
    static const u8 abc[32] = {0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
                               0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
    static const u8 empty[32] = {0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
                                 0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55};
    u8 d[32]; Sha256 s;
    sha256_init(&s); sha256_update(&s, "abc", 3); sha256_final(&s, d);
    check(smemcmp(d, abc, 32) == 0, "sha256(abc)");
    sha256_init(&s); sha256_final(&s, d);
    check(smemcmp(d, empty, 32) == 0, "sha256(empty)");
}

// ---------------------------------------------------------------- /XTDrives, mtab, absent names
static char g_mtab[16384];
static int mtab_has(const char* dir, const char* fs, int* ro) {
    *ro = 0;
    char* p = g_mtab;
    while (*p) {
        char* f[8]; int n = 0;
        char* line = p;
        while (*p && *p != '\n') p++;
        char saved = *p; *p = 0;
        // split on blanks into a copy
        static char tmp[512]; u64 L = slen(line); if (L >= sizeof tmp) L = sizeof tmp - 1;
        memcpy(tmp, line, L); tmp[L] = 0;
        *p = saved; if (*p) p++;
        char* q = tmp;
        while (*q && n < 8) {
            while (*q == ' ' || *q == '\t') *q++ = 0;
            if (!*q) break;
            f[n++] = q;
            while (*q && *q != ' ' && *q != '\t') q++;
        }
        if (n >= 4 && sstreq(f[1], dir)) {
            int typeOk = sstreq(f[2], fs);
            // options: comma-separated, one of them "ro"
            char* o = f[3];
            while (*o) {
                char* s = o; while (*o && *o != ',') o++;
                char c = *o; *o = 0;
                if (sstreq(s, "ro")) *ro = 1;
                *o = c; if (*o) o++;
            }
            return typeOk ? 1 : 2;
        }
    }
    return 0;
}

static void test_mounts(void) {
    sec("mounts under /XTDrives");
    struct Stat st; memset(&st, 0, sizeof st);
    i64 r = SC2(N_STAT, "/XTDrives", &st);
    ckp(r == 0 && (st.mode & S_IFMT) == S_IFDIR, "/XTDrives is a directory", 0, r == 0 ? (i64)st.mode : r);

    // The mounts are made at boot, before login; wait a little in case.
    i64 real = 0, n = 0;
    for (int tries = 0; tries < 30; tries++) {
        n = list_dir("/XTDrives", &real);
        if (n >= 0 && real >= g_nm) break;
        msleep(500);
    }
    ckp(n >= 0, "readdir /XTDrives", 0, n);
    ckp(real == g_nm, "/XTDrives lists exactly the expected mounts", 0, real);
    if (n > 0) {
        sw("[disks] /XTDrives:");
        for (i64 i = 0; i < n; i++) if (!is_dot(g_ents[i].name)) { sw(" "); sw(g_ents[i].name); }
        sw("\n");
    }
    for (int i = 0; i < g_nm; i++) {
        const char* name = g_mounts[i].dir + 10;   // past "/XTDrives/"
        ckp(listed(n, name, 0), "readdir /XTDrives lists", g_mounts[i].dir, n);
    }
    for (int i = 0; i < g_nm; i++) {
        memset(&st, 0, sizeof st);
        r = SC2(N_STAT, g_mounts[i].dir, &st);
        ckp(r == 0 && (st.mode & S_IFMT) == S_IFDIR, "mount point is a directory", g_mounts[i].dir, r == 0 ? (i64)st.mode : r);
        i64 sub = 0; i64 m = list_dir(g_mounts[i].dir, &sub);
        ckp(m >= 0 && sub > 0, "mount's root lists entries", g_mounts[i].dir, m < 0 ? m : sub);
    }

    sec("/etc/mtab");
    memset(g_mtab, 0, sizeof g_mtab);
    i64 ml = read_file("/etc/mtab", g_mtab, sizeof g_mtab - 1);
    ckp(ml > 0, "read /etc/mtab", 0, ml);
    if (ml > 0) { sw("[disks] /etc/mtab:\n"); swn(g_mtab, (u64)ml); if (g_mtab[ml - 1] != '\n') sw("\n"); }
    for (int i = 0; i < g_nm; i++) {
        int ro = 0; int k = mtab_has(g_mounts[i].dir, g_mounts[i].fs, &ro);
        ckp(k != 0, "mtab lists", g_mounts[i].dir, k);
        ckp(k == 1, "mtab type is", g_mounts[i].fs, k);
        ckp(ro, "mtab options say ro for", g_mounts[i].dir, ro);
    }

    sec("names that must not exist");
    for (int i = 0; i < g_nx; i++) {
        memset(&st, 0, sizeof st);
        r = SC2(N_STAT, g_absent[i], &st);
        ckp(r < 0, "must not exist:", g_absent[i], r);
    }
}

// ---------------------------------------------------------------- directories
static void test_dirs(void) {
    sec("directories");
    for (int d = 0; d < g_nd; d++) {
        const struct DirE* e = &g_dirs[d];
        int ci = e->m >= 0 && g_mounts[e->m].fat;
        struct Stat st; memset(&st, 0, sizeof st);
        i64 r = SC2(N_STAT, e->path, &st);
        ckp(r == 0 && (st.mode & S_IFMT) == S_IFDIR, "stat dir", e->path, r == 0 ? (i64)st.mode : r);
        i64 real = 0; i64 n = list_dir(e->path, &real);
        ckp(n >= 0, "readdir", e->path, n);
        if (n < 0) continue;
        if (e->count >= 0) ckp(real == e->count, "entry count of", e->path, real);
        int missing = 0;
        for (int i = 0; i < g_nf; i++)
            if (parent_is(g_files[i].path, e->path) && !listed(n, base_name(g_files[i].path), ci)) {
                missing++; ckp(0, "readdir does not list", g_files[i].path, n);
            }
        for (int i = 0; i < g_nd; i++)
            if (parent_is(g_dirs[i].path, e->path) && !listed(n, base_name(g_dirs[i].path), ci)) {
                missing++; ckp(0, "readdir does not list", g_dirs[i].path, n);
            }
        for (int i = 0; i < g_nl; i++)
            if (parent_is(g_links[i].path, e->path) && !listed(n, base_name(g_links[i].path), ci)) {
                missing++; ckp(0, "readdir does not list", g_links[i].path, n);
            }
        ckp(missing == 0, "readdir lists every child of", e->path, missing);
    }
}

// ---------------------------------------------------------------- files
static void test_files(void) {
    for (int m = 0; m < g_nm; m++) {
        static char titles[MAX_MOUNTS][300]; char* title = titles[m]; scpy(title, "files on "); scat(title, g_mounts[m].dir);
        sec(title);
        i64 t0 = SC0(N_GETTIME);
        u64 bytes = 0; int nfiles = 0, good = 0;
        for (int i = 0; i < g_nf; i++) {
            if (g_files[i].m != m) continue;
            nfiles++; bytes += g_files[i].size;
            good += verify_file(&g_files[i], 65536, "stat regular file");
        }
        i64 t1 = SC0(N_GETTIME);
        sw("[disks] "); sw(g_mounts[m].dir); sw(" ("); sw(g_mounts[m].fs); sw("): ");
        sdec(good); sw("/"); sdec(nfiles); sw(" files match, "); sdec((i64)(bytes >> 10));
        sw(" KiB in "); sdec(t1 - t0); sw(" ms\n");
    }
}

// Odd chunk sizes and seeks on a few files of each mount: the largest (up to
// 4 MiB), the compressed/sparse/odd-sized ones and a tiny one.
static int pick_for_seeks(int m, int* out, int max) {
    int n = 0, largest = -1, tiny = -1;
    for (int i = 0; i < g_nf; i++) {
        const struct FileE* e = &g_files[i];
        if (e->m != m || e->size > DATA_CAP) continue;
        if (largest < 0 || e->size > g_files[largest].size) largest = i;
        if (tiny < 0 && e->size > 0 && e->size < 1024) tiny = i;
    }
    if (largest >= 0) out[n++] = largest;
    if (tiny >= 0 && n < max) out[n++] = tiny;
    for (int i = 0; i < g_nf && n < max; i++) {
        const struct FileE* e = &g_files[i];
        if (e->m != m || i == largest || i == tiny || e->size > DATA_CAP || e->size == 0) continue;
        if (scontains(e->path, "/compressed/") || scontains(e->path, "sparse") || scontains(e->path, "odd") ||
            scontains(e->path, "Odd"))
            out[n++] = i;
    }
    return n;
}

static i64 read_full(i64 h, u8* buf, u64 n) {
    u64 got = 0;
    while (got < n) {
        i64 r = t_read(h, buf + got, n - got);
        if (r < 0) return r;
        if (r == 0) break;
        got += (u64)r;
    }
    return (i64)got;
}

static void test_chunks_and_seeks(void) {
    sec("odd read sizes and seeks");
    static u8 tmp[8192];
    for (int m = 0; m < g_nm; m++) {
        int pick[8]; int np = pick_for_seeks(m, pick, 8);
        for (int k = 0; k < np; k++) {
            const struct FileE* e = &g_files[pick[k]];
            // whole file in memory (also checks it against the manifest)
            i64 got = read_file(e->path, g_data, DATA_CAP);
            ckp(got == (i64)e->size, "read whole file", e->path, got);
            if (got != (i64)e->size) continue;
            u8 d[32]; Sha256 s; sha256_init(&s); sha256_update(&s, g_data, (u64)got); sha256_final(&s, d);
            ckp(smemcmp(d, e->sha, 32) == 0, "sha256 of whole read", e->path, got);
            // 4097-byte reads
            ckp(verify_file(e, 4097, "stat (4097-byte reads)"), "4097-byte reads hash the same", e->path, 0);
            // one byte at a time for small files
            if (e->size <= 4096) ckp(verify_file(e, 1, "stat (1-byte reads)"), "1-byte reads hash the same", e->path, 0);

            i64 h = t_open(e->path, O_RDONLY, 0);
            ckp(h >= 0, "open for seeks", e->path, h);
            if (h < 0) continue;
            u64 S = e->size;
            u64 offs[] = { 0, 1, 511, 512, 4095, 4096, 4097, 65535, 65536, 65537, 131071,
                           S / 2 + 3, S / 3, S > 4100 ? S - 4100 : 0, S > 0 ? S - 1 : 0, S };
            for (u64 j = 0; j < sizeof offs / sizeof offs[0]; j++) {
                u64 off = offs[j]; if (off > S) continue;
                i64 p = SC3(N_SEEK, h, off, SEEK_SET);
                ckp(p == (i64)off, "seek SEEK_SET", e->path, p);
                if (p != (i64)off) continue;
                u64 want = S - off < 3000 ? S - off : 3000;
                i64 n = read_full(h, tmp, 3000);
                ckp(n == (i64)want, "read after seek: length", e->path, n);
                if (n == (i64)want) ckp(smemcmp(tmp, g_data + off, want) == 0, "read after seek: bytes", e->path, (i64)off);
                i64 cur = SC3(N_SEEK, h, 0, SEEK_CUR);
                ckp(cur == (i64)(off + want), "SEEK_CUR after read", e->path, cur);
            }
            if (S >= 10) {
                i64 p = SC3(N_SEEK, h, (u64)(i64)-10, SEEK_END);
                ckp(p == (i64)(S - 10), "seek -10 from SEEK_END", e->path, p);
                i64 n = read_full(h, tmp, 10);
                ckp(n == 10 && smemcmp(tmp, g_data + S - 10, 10) == 0, "last 10 bytes", e->path, n);
                ckp(read_full(h, tmp, 10) == 0, "read at EOF returns 0", e->path, 0);
            }
            if (S > 8192) {   // backwards: SEEK_CUR with a negative offset
                SC3(N_SEEK, h, 8192, SEEK_SET);
                i64 p = SC3(N_SEEK, h, (u64)(i64)-5000, SEEK_CUR);
                ckp(p == 3192, "seek -5000 from SEEK_CUR", e->path, p);
                i64 n = read_full(h, tmp, 4097);
                ckp(n == 4097 && smemcmp(tmp, g_data + 3192, 4097) == 0, "read after backward seek", e->path, n);
            }
            t_close(h);
        }
    }
}

static void test_links(void) {
    sec("symbolic links");
    for (int i = 0; i < g_nl; i++) {
        struct Stat st; memset(&st, 0, sizeof st);
        i64 r = SC2(N_LSTAT, g_links[i].path, &st);
        ckp(r == 0 && (st.mode & S_IFMT) == S_IFLNK, "lstat is a symlink", g_links[i].path, r == 0 ? (i64)st.mode : r);
        static char buf[512]; memset(buf, 0, sizeof buf);
        r = SC3(N_READLINK, g_links[i].path, buf, sizeof buf - 1);
        u64 tl = slen(g_links[i].target);
        ckp(r == (i64)tl && smemcmp(buf, g_links[i].target, tl) == 0, "readlink", g_links[i].path, r);
    }
}

// ---------------------------------------------------------------- read-only battery
static void expect(i64 r, i64 e, const char* what, const char* path) { ckp(r == -e, what, path, r); }
static void expect2(i64 r, i64 e1, i64 e2, const char* what, const char* path) { ckp(r == -e1 || r == -e2, what, path, r); }
static i64 open_close(const char* p, i64 fl) { i64 h = t_open(p, fl, 0644); if (h >= 0) { t_close(h); return 0; } return h; }

static const char* XDEV_SRC = "/disks-xdev.txt";

struct Targets { const struct FileE* file; const char* dir; const char* empty; };

static struct Targets targets_of(int m) {
    struct Targets t = { 0, 0, 0 };
    for (int i = 0; i < g_nf && !t.file; i++) {
        if (g_files[i].m != m || g_files[i].size == 0) continue;
        int isLink = 0;
        for (int l = 0; l < g_nl; l++) if (sstreq(g_links[l].path, g_files[i].path)) isLink = 1;
        if (!isLink) t.file = &g_files[i];
    }
    for (int i = 0; i < g_nd; i++) {
        if (g_dirs[i].m != m || sstreq(g_dirs[i].path, g_mounts[m].dir)) continue;
        if (!t.dir && g_dirs[i].count > 0) t.dir = g_dirs[i].path;
        if (g_dirs[i].count == 0 && (!t.empty || (scontains(g_dirs[i].path, "empty") && !scontains(t.empty, "empty"))))
            t.empty = g_dirs[i].path;
    }
    if (!t.dir) t.dir = g_mounts[m].dir;
    return t;
}

static void test_erofs_mount(int m) {
    const char* mnt = g_mounts[m].dir;
    struct Targets t = targets_of(m);
    static char titles[MAX_MOUNTS][300]; char* title = titles[m]; scpy(title, "read-only: "); scat(title, mnt);
    sec(title);
    if (!t.file) { ckp(0, "no file to test on", mnt, 0); return; }
    const char* F = t.file->path; const char* D = t.dir;
    static char N[300], ND[300], R[300], SL[300];
    scpy(N, mnt); scat(N, "/__disks_new.txt");
    scpy(ND, D); scat(ND, "/__disks_new2");
    scpy(R, mnt); scat(R, "/__disks_renamed");
    scpy(SL, mnt); scat(SL, "/__disks_symlink");
    sw("[disks] "); sw(mnt); sw(": file "); sw(F); sw(", dir "); sw(D);
    if (t.empty) { sw(", empty dir "); sw(t.empty); }
    sw("\n");

    // open
    expect(open_close(F, O_WRONLY), E_ROFS, "open O_WRONLY", F);
    expect(open_close(F, O_RDWR), E_ROFS, "open O_RDWR", F);
    expect(open_close(F, O_WRONLY | O_TRUNC), E_ROFS, "open O_WRONLY|O_TRUNC", F);
    expect(open_close(F, O_RDONLY | O_TRUNC), E_ROFS, "open O_RDONLY|O_TRUNC", F);
    expect(open_close(F, O_WRONLY | O_APPEND), E_ROFS, "open O_WRONLY|O_APPEND", F);
    expect(open_close(F, O_RDWR | O_CREAT), E_ROFS, "open O_RDWR|O_CREAT (existing)", F);
    expect(open_close(N, O_WRONLY | O_CREAT), E_ROFS, "open O_CREAT|O_WRONLY (new)", N);
    expect(open_close(N, O_RDWR | O_CREAT | O_EXCL), E_ROFS, "open O_CREAT|O_EXCL|O_RDWR (new)", N);
    expect(open_close(N, O_RDONLY | O_CREAT), E_ROFS, "open O_CREAT|O_RDONLY (new)", N);
    expect(open_close(ND, O_WRONLY | O_CREAT), E_ROFS, "open O_CREAT (new, in a subdirectory)", ND);
    expect(open_close(F, O_RDONLY | O_CREAT), 0, "open O_CREAT|O_RDONLY of an existing file succeeds", F);
    expect2(open_close(F, O_RDONLY | O_CREAT | O_EXCL), E_EXIST, E_ROFS, "open O_CREAT|O_EXCL (existing): EEXIST or EROFS", F);
    expect2(open_close(D, O_WRONLY), E_ISDIR, E_ROFS, "open a directory O_WRONLY: EISDIR or EROFS", D);
    expect(open_close(F, O_RDONLY), 0, "open O_RDONLY still works", F);

    // directories
    expect(SC2(N_MKDIR, N, 0755), E_ROFS, "mkdir (new)", N);
    expect(SC2(N_MKDIR, ND, 0755), E_ROFS, "mkdir (new, in a subdirectory)", ND);
    expect2(SC2(N_MKDIR, D, 0755), E_EXIST, E_ROFS, "mkdir (existing): EEXIST or EROFS", D);
    if (t.empty) expect(SC1(N_RMDIR, t.empty), E_ROFS, "rmdir (empty dir)", t.empty);
    if (D != mnt) expect(SC1(N_RMDIR, D), E_ROFS, "rmdir (non-empty dir)", D);

    // names
    expect(t_unlink(F), E_ROFS, "unlink", F);
    expect2(t_unlink(N), E_ROFS, E_NOENT, "unlink (missing name): EROFS or ENOENT", N);
    expect(SC2(N_RENAME, F, R), E_ROFS, "rename file in the mount", F);
    expect(SC2(N_RENAME, F, ND), E_ROFS, "rename file into a subdirectory", F);
    if (D != mnt) expect(SC2(N_RENAME, D, R), E_ROFS, "rename dir in the mount", D);
    if (t.empty) expect(SC2(N_RENAME, t.empty, R), E_ROFS, "rename empty dir", t.empty);
    expect2(SC2(N_RENAME, XDEV_SRC, N), E_ROFS, E_XDEV, "rename from / into the mount: EROFS or EXDEV", N);
    expect2(SC2(N_RENAME, F, "/disks-stolen"), E_ROFS, E_XDEV, "rename from the mount to /: EROFS or EXDEV", F);
    expect(SC2(N_LINK, F, R), E_ROFS, "link in the mount", F);
    expect2(SC2(N_LINK, XDEV_SRC, N), E_ROFS, E_XDEV, "link from / into the mount: EROFS or EXDEV", N);
    expect2(SC2(N_LINK, F, "/disks-linkout"), E_ROFS, E_XDEV, "link from the mount to /: EROFS or EXDEV", F);
    expect(SC2(N_SYMLINK, "target", SL), E_ROFS, "symlink", SL);
    expect(SC2(N_SYMLINK, F, ND), E_ROFS, "symlink in a subdirectory", ND);
    expect(SC3(N_MKNOD, N, S_IFIFO | 0644, 0), E_ROFS, "mknod FIFO", N);
    expect(SC3(N_MKNOD, ND, S_IFIFO | 0644, 0), E_ROFS, "mknod FIFO in a subdirectory", ND);

    // metadata
    expect(SC3(N_TRUNCATE, F, 0, 0), E_ROFS, "truncate to 0", F);
    expect(SC3(N_TRUNCATE, F, t.file->size + 1, 0), E_ROFS, "truncate longer", F);
    expect(SC3(N_CHMOD, F, 0600, 0), E_ROFS, "chmod file", F);
    expect(SC3(N_CHMOD, D, 0700, 0), E_ROFS, "chmod dir", D);
    expect(SC5(N_CHOWN, F, 0, 1000, 1000, 0), E_ROFS, "chown file", F);
    expect(SC5(N_CHOWN, D, 0, 1000, 1000, 0), E_ROFS, "chown dir", D);
    expect(SC4(N_UTIME, F, 1000000, 2000000, 0), E_ROFS, "utime file", F);
    expect(SC4(N_UTIME, D, 1000000, 2000000, 0), E_ROFS, "utime dir", D);
    expect(SC2(N_ACCESS, F, W_OK), E_ROFS, "access W_OK file", F);
    expect(SC2(N_ACCESS, D, W_OK), E_ROFS, "access W_OK dir", D);
    expect(SC2(N_ACCESS, F, R_OK | W_OK), E_ROFS, "access R_OK|W_OK file", F);
    expect(SC2(N_ACCESS, F, R_OK), 0, "access R_OK works", F);
    expect(SC2(N_ACCESS, F, F_OK), 0, "access F_OK works", F);

    // through a read-only handle
    i64 h = t_open(F, O_RDONLY, 0);
    ckp(h >= 0, "open O_RDONLY for handle tests", F, h);
    if (h >= 0) {
        ckp(t_write(h, "x", 1) < 0, "write on an O_RDONLY handle fails", F, 0);
        ckp(SC3(N_TRUNCATE, h, 0, 1) < 0, "ftruncate on an O_RDONLY handle fails", F, 0);
        ckp(SC3(N_CHMOD, h, 0600, 1) < 0, "fchmod fails", F, 0);
        ckp(SC4(N_UTIME, h, 1000000, 2000000, 1) < 0, "futime fails", F, 0);
        ckp(SC5(N_CHOWN, h, 1, 1000, 1000, 0) < 0, "fchown fails", F, 0);
        i64 a = t_mmap_file(h, 4096, PROT_R | PROT_W, MAP_SHARED, 0);
        ckp(a < 0, "writable MAP_SHARED mapping of an O_RDONLY handle fails", F, a);
        if (a > 0) SC2(N_MUNMAP, a, 4096);
        struct Stat st; memset(&st, 0, sizeof st);
        i64 r = SC2(N_FSTAT, h, &st);
        ckp(r == 0 && st.size == t.file->size, "fstat size unchanged", F, r == 0 ? (i64)st.size : r);
        t_close(h);
    }

    // nothing appeared, nothing went
    struct Stat st;
    ckp(SC2(N_STAT, N, &st) < 0, "new name does not exist afterwards", N, 0);
    ckp(SC2(N_STAT, ND, &st) < 0, "new name does not exist afterwards", ND, 0);
    ckp(SC2(N_STAT, R, &st) < 0, "rename target does not exist", R, 0);
    ckp(SC2(N_LSTAT, SL, &st) < 0, "symlink does not exist", SL, 0);
    ckp(SC2(N_STAT, "/disks-stolen", &st) < 0, "nothing was renamed to /", "/disks-stolen", 0);
    ckp(SC2(N_STAT, "/disks-linkout", &st) < 0, "nothing was linked to /", "/disks-linkout", 0);
    memset(&st, 0, sizeof st);
    i64 r = SC2(N_STAT, F, &st);
    ckp(r == 0 && st.size == t.file->size, "file still there, same size", F, r == 0 ? (i64)st.size : r);
    if (t.empty) ckp(SC2(N_STAT, t.empty, &st) == 0, "empty dir still there", t.empty, 0);
    ckp(SC2(N_STAT, XDEV_SRC, &st) == 0, "/ file still there", XDEV_SRC, 0);
    if (SC2(N_STAT, "/disks-linkout", &st) == 0) t_unlink("/disks-linkout");
}

static void test_mount_points(void) {
    sec("mount points and /XTDrives");
    i64 before = 0; list_dir("/XTDrives", &before);
    for (int m = 0; m < g_nm; m++) {
        const char* d = g_mounts[m].dir;
        ckp(SC1(N_RMDIR, d) < 0, "rmdir of a mount point fails", d, 0);
        ckp(t_unlink(d) < 0, "unlink of a mount point fails", d, 0);
        ckp(SC2(N_RENAME, d, "/XTDrives/__disks_moved") < 0, "rename of a mount point fails", d, 0);
        ckp(SC2(N_RENAME, d, "/__disks_moved") < 0, "rename of a mount point to / fails", d, 0);
        ckp(SC3(N_CHMOD, d, 0700, 0) < 0, "chmod of a mount point fails", d, 0);
        struct Stat st; memset(&st, 0, sizeof st);
        i64 r = SC2(N_STAT, d, &st);
        ckp(r == 0 && (st.mode & S_IFMT) == S_IFDIR, "mount point still a directory", d, r);
    }
    ckp(SC2(N_MKDIR, "/XTDrives/__disks_new", 0755) < 0, "mkdir in /XTDrives fails", "/XTDrives/__disks_new", 0);
    ckp(open_close("/XTDrives/__disks_new.txt", O_WRONLY | O_CREAT) < 0, "create in /XTDrives fails", "/XTDrives/__disks_new.txt", 0);
    ckp(SC2(N_SYMLINK, "x", "/XTDrives/__disks_sym") < 0, "symlink in /XTDrives fails", "/XTDrives/__disks_sym", 0);
    ckp(SC3(N_MKNOD, "/XTDrives/__disks_fifo", S_IFIFO | 0644, 0) < 0, "mknod in /XTDrives fails", "/XTDrives/__disks_fifo", 0);
    ckp(SC2(N_RENAME, XDEV_SRC, "/XTDrives/__disks_moved") < 0, "rename into /XTDrives fails", XDEV_SRC, 0);
    ckp(SC1(N_RMDIR, "/XTDrives") < 0, "rmdir /XTDrives fails", "/XTDrives", 0);
    ckp(SC2(N_RENAME, "/XTDrives", "/__disks_mnt") < 0, "rename /XTDrives fails", "/XTDrives", 0);
    i64 after = 0; i64 n = list_dir("/XTDrives", &after);
    ckp(n >= 0 && after == before, "/XTDrives lists the same entries afterwards", "/XTDrives", after);
}

// /mnt is the old name of /XTDrives (a kernel alias for now: plans/layout.md).
static void test_old_name(void) {
    sec("/mnt, the old name of /XTDrives");
    struct Stat st; memset(&st, 0, sizeof st);
    i64 r = SC2(N_STAT, "/mnt", &st);
    ckp(r == 0 && (st.mode & S_IFMT) == S_IFDIR, "/mnt is a directory", 0, r == 0 ? (i64)st.mode : r);
    i64 a = 0, b = 0;
    list_dir("/XTDrives", &a);
    i64 n = list_dir("/mnt", &b);
    ckp(n >= 0 && a == b, "/mnt lists what /XTDrives does", 0, b);
    for (int i = 0; i < g_nf && i < 4; i++) {
        static char old[600];
        scpy(old, "/mnt"); scat(old, g_files[i].path + 9);   // past "/XTDrives"
        memset(&st, 0, sizeof st);
        r = SC2(N_STAT, old, &st);
        ckp(r == 0 && st.size == g_files[i].size, "a file by its /mnt name: same size", old, r == 0 ? (i64)st.size : r);
    }
}

// ---------------------------------------------------------------- unchanged, root
static void test_unchanged(void) {
    sec("files unchanged after the battery");
    for (int m = 0; m < g_nm; m++) {
        struct Targets t = targets_of(m);
        if (t.file) verify_file(t.file, 65536, "stat after battery");
        int pick[8]; int np = pick_for_seeks(m, pick, 8);
        for (int k = 0; k < np; k++) verify_file(&g_files[pick[k]], 65536, "stat after battery");
    }
    for (int d = 0; d < g_nd; d++) {
        i64 real = 0; i64 n = list_dir(g_dirs[d].path, &real);
        ckp(n >= 0, "readdir after battery", g_dirs[d].path, n);
        if (n >= 0 && g_dirs[d].count >= 0) ckp(real == g_dirs[d].count, "entry count after battery", g_dirs[d].path, real);
    }
}

static void test_root_writes(void) {
    sec("the root stays writable");
    static u8 pat[10000], back[10000];
    for (int i = 0; i < 10000; i++) pat[i] = (u8)(i * 7 + 3);
    i64 h = t_open("/disks-rw.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ckp(h >= 0, "create on /", "/disks-rw.txt", h);
    if (h >= 0) {
        i64 w = t_write(h, pat, sizeof pat);
        ckp(w == (i64)sizeof pat, "write on /", "/disks-rw.txt", w);
        ckp(SC1(N_FSYNC, h) == 0, "fsync on /", "/disks-rw.txt", 0);
        t_close(h);
    }
    memset(back, 0, sizeof back);
    i64 r = read_file("/disks-rw.txt", back, sizeof back);
    ckp(r == (i64)sizeof pat && smemcmp(back, pat, sizeof pat) == 0, "read back from /", "/disks-rw.txt", r);
    ok(t_unlink("/disks-rw.txt"), "unlink on /");
    struct Stat st;
    ckp(SC2(N_STAT, "/disks-rw.txt", &st) < 0, "gone after unlink", "/disks-rw.txt", 0);
    ok(SC2(N_MKDIR, "/disks-rw-dir", 0755), "mkdir on /");
    ok(SC1(N_RMDIR, "/disks-rw-dir"), "rmdir on /");
    ckp(put_file(XDEV_SRC, "cross-device test source\n", 25) == 0, "create the cross-device source", XDEV_SRC, 0);
}

__attribute__((force_align_arg_pointer))
void _start(void) {
    SC2(N_SIGNAL, SIG_PIPE, 1);
    sw("\n[disks] BEGIN InstantOS read-only mounts suite\n");
    i64 t0 = SC0(N_GETTIME);

    test_sha_selftest();
    sec("manifest");
    i64 a1 = SC3(N_MMAP, 0, MAN_CAP, PROT_R | PROT_W);
    i64 a2 = SC3(N_MMAP, 0, DATA_CAP, PROT_R | PROT_W);
    ckp(a1 > 0 && a2 > 0, "mmap the buffers", 0, a1 > 0 ? a2 : a1);
    if (a1 <= 0 || a2 <= 0) {
        sw("\n[disks] SCORE pass=0 total=1 fail=1 pct=0\n[disks] END\n");
        for (;;) SC1(N_SLEEP, 1000);
    }
    g_man = (char*)a1; g_data = (u8*)a2;
    wait_for_root();
    i64 ml = read_file("/disks-manifest.txt", g_man, MAN_CAP - 1);
    ckp(ml > 0, "read /disks-manifest.txt", 0, ml);
    ckp(ml < (i64)MAN_CAP - 1, "manifest fits the buffer", 0, ml);
    if (ml > 0) parse_manifest((u64)ml);
    ckp(g_badLines == 0, "manifest lines parse", 0, g_badLines);
    ckp(g_nm > 0 && g_nf > 0, "manifest names mounts and files", 0, g_nf);
    sw("[disks] manifest: "); sdec(g_nm); sw(" mounts, "); sdec(g_nd); sw(" dirs, "); sdec(g_nf);
    sw(" files, "); sdec(g_nl); sw(" links, "); sdec(g_nx); sw(" absent names\n");

    if (g_nm > 0) {
        test_mounts();
        test_dirs();
        test_files();
        test_chunks_and_seeks();
        test_links();
        test_root_writes();
        for (int m = 0; m < g_nm; m++) test_erofs_mount(m);
        test_mount_points();
        test_old_name();
        test_unchanged();
        t_unlink(XDEV_SRC);
    }

    section("");
    sw("[disks] elapsed "); sdec(SC0(N_GETTIME) - t0); sw(" ms\n");
    sw("\n[disks] SCORE pass="); sdec(g_pass); sw(" total="); sdec(g_total);
    sw(" fail="); sdec(g_total - g_pass);
    sw(" pct="); sdec(g_total ? (g_pass * 100) / g_total : 0); sw("\n");
    sw("[disks] END\n");
    for (;;) { SC1(N_SLEEP, 1000); }
}
