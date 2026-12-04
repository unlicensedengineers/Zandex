// Host check of the disks-suite runner (tools/disks-suite/host-check.sh): the
// InstantOS syscalls the runner makes, done with Linux's, every absolute path
// under $DISKS_ROOT. Linux's read-only mounts are the reference the kernel's
// are measured against, so a runner that passes here encodes Linux's errors.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

struct KStat { uint64_t dev, ino; uint32_t mode, nlink, uid, gid; uint64_t rdev, size, blksize, blocks, atime, mtime, ctime; };
struct KDirEntry { char name[256]; uint64_t inode; int32_t type; };
struct KMmapFileArgs { uint64_t addr, length, prot, flags, fd, offset; };

static const char* g_root;
static int g_ended;
static char g_p1[8192], g_p2[8192];

static const char* P(char* out, long p) {
    const char* s = (const char*)p;
    if (s[0] == '/') snprintf(out, 8192, "%s%s", g_root, s); else snprintf(out, 8192, "%s", s);
    return out;
}
static long R(long x) { return x < 0 ? -(long)errno : x; }
static long fill(long rc, const struct stat* s, long out) {
    if (rc < 0) return -(long)errno;
    struct KStat* k = (struct KStat*)out; memset(k, 0, sizeof *k);
    k->dev = s->st_dev; k->ino = s->st_ino; k->mode = s->st_mode; k->nlink = s->st_nlink;
    k->uid = s->st_uid; k->gid = s->st_gid; k->rdev = s->st_rdev; k->size = s->st_size;
    k->blksize = s->st_blksize; k->blocks = s->st_blocks;
    k->atime = s->st_atime; k->mtime = s->st_mtime; k->ctime = s->st_ctime;
    return 0;
}

long host_sc(long n, long a, long b, long c, long d, long e) {
    struct stat st;
    switch (n) {
    case 88: fwrite((const char*)a, 1, b, stdout); fflush(stdout);
             if (memmem((const char*)a, b, "[disks] END", 11)) g_ended = 1; return b;
    case 15: if (g_ended) exit(0); usleep(a * 1000); return 0;
    case 14: return 0;
    case 16: { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
    case 20: signal(SIGPIPE, SIG_IGN); return 0;
    case 5:  return R(open(P(g_p1, a), (int)b, (mode_t)c));
    case 6:  return R(close((int)a));
    case 3:  return R(write((int)a, (const void*)b, c));
    case 4:  return R(read((int)a, (void*)b, c));
    case 77: return R(lseek((int)a, b, (int)c));
    case 35: return fill(stat(P(g_p1, a), &st), &st, b);
    case 100: return fill(lstat(P(g_p1, a), &st), &st, b);
    case 96: return fill(fstat((int)a, &st), &st, b);
    case 42: {
        DIR* dir = opendir(P(g_p1, a)); if (!dir) return -(long)errno;
        struct KDirEntry* out = (struct KDirEntry*)b; long cnt = 0; struct dirent* de;
        while ((de = readdir(dir)) && cnt < c) {
            memset(&out[cnt], 0, sizeof out[cnt]);
            snprintf(out[cnt].name, 256, "%s", de->d_name); out[cnt].inode = de->d_ino; out[cnt].type = de->d_type; cnt++;
        }
        closedir(dir); return cnt;
    }
    case 32: return R(mkdir(P(g_p1, a), (mode_t)b));
    case 33: return R(rmdir(P(g_p1, a)));
    case 34: return R(unlink(P(g_p1, a)));
    case 93: return R(rename(P(g_p1, a), P(g_p2, b)));
    case 97: return R(link(P(g_p1, a), P(g_p2, b)));
    case 98: return R(symlink((const char*)a, P(g_p2, b)));
    case 99: return R(readlink(P(g_p1, a), (char*)b, c));
    case 92: return c ? R(ftruncate((int)a, b)) : R(truncate(P(g_p1, a), b));
    case 94: return c ? R(fchmod((int)a, (mode_t)b)) : R(chmod(P(g_p1, a), (mode_t)b));
    case 95: {
        struct timespec ts[2] = { { b, 0 }, { c, 0 } };
        return d ? R(futimens((int)a, ts)) : R(utimensat(AT_FDCWD, P(g_p1, a), ts, 0));
    }
    case 122: return b ? R(fchown((int)a, (uid_t)c, (gid_t)d))
                       : (e & 0x100) ? R(lchown(P(g_p1, a), (uid_t)c, (gid_t)d)) : R(chown(P(g_p1, a), (uid_t)c, (gid_t)d));
    case 123: return R(mknod(P(g_p1, a), (mode_t)b, (dev_t)c));
    case 120: return R(access(P(g_p1, a), (int)b));
    case 130: return R(fsync((int)a));
    case 12: { void* m = mmap(0, b, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
               return m == MAP_FAILED ? -(long)errno : (long)m; }
    case 13: return R(munmap((void*)a, b));
    case 131: { struct KMmapFileArgs* m = (struct KMmapFileArgs*)a;
                void* r = mmap((void*)m->addr, m->length, (int)m->prot, (int)m->flags, (int)m->fd, (off_t)m->offset);
                return r == MAP_FAILED ? -(long)errno : (long)r; }
    }
    fprintf(stderr, "host_shim: unhandled syscall %ld\n", n);
    return -38;
}

void disks_main(void);
int main(void) {
    g_root = getenv("DISKS_ROOT");
    if (!g_root) { fprintf(stderr, "DISKS_ROOT not set\n"); return 2; }
    disks_main();
    return 0;
}
