// lock-suite: advisory file locks (fcntl record locks, open-file-description
// locks, flock) between processes and descriptors, on RamFS and the ext4 root;
// madvise(MADV_DONTNEED); connect to a local port nobody listens on.
// Run by tools/run-thread-suite.sh; exits 0 only if everything passed.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef F_OFD_SETLK
#define F_OFD_GETLK 36
#define F_OFD_SETLK 37
#define F_OFD_SETLKW 38
#endif
#ifndef MADV_DONTNEED
#define MADV_DONTNEED 4
#endif
int madvise(void* addr, size_t length, int advice);

static int g_total, g_failed;
static void checkv(int ok, const char* what, long got) {
    g_total++;
    if (!ok) {
        g_failed++;
        printf("  FAIL: %s (got %ld, errno %d %s)\n", what, got, errno, strerror(errno));
    }
    fflush(stdout);
}
static void section(const char* name) {
    printf("== %s\n", name);
    fflush(stdout);
}
static long ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int lk(int fd, int cmd, int type, off_t start, off_t len) {
    struct flock l;
    memset(&l, 0, sizeof(l));
    l.l_type = (short)type;
    l.l_whence = SEEK_SET;
    l.l_start = start;
    l.l_len = len;
    return fcntl(fd, cmd, &l);
}
// 0 free, 1 someone's read lock is in the way, 2 a write lock's; *who the holder.
static int blocked(int fd, int type, off_t start, off_t len, struct flock* out) {
    struct flock l;
    memset(&l, 0, sizeof(l));
    l.l_type = (short)type;
    l.l_whence = SEEK_SET;
    l.l_start = start;
    l.l_len = len;
    if (fcntl(fd, F_GETLK, &l) != 0) return -1;
    if (out) *out = l;
    return l.l_type == F_UNLCK ? 0 : l.l_type == F_RDLCK ? 1 : 2;
}

// Runs `what` in a child on its own descriptor of the file; its exit code.
static char g_path[64];
static int child(int (*what)(int fd)) {
    fflush(stdout);
    pid_t p = fork();
    if (p == 0) {
        int fd = open(g_path, O_RDWR);
        _exit(fd < 0 ? 99 : what(fd));
    }
    int st = 0;
    waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static int c_write0_10(int fd) { return lk(fd, F_SETLK, F_WRLCK, 0, 10) == 0 ? 0 : errno; }
static int c_read0_10(int fd) { return lk(fd, F_SETLK, F_RDLCK, 0, 10) == 0 ? 0 : errno; }
static int c_write10(int fd) { return lk(fd, F_SETLK, F_WRLCK, 10, 0) == 0 ? 0 : errno; }
static int c_write4(int fd) { return lk(fd, F_SETLK, F_WRLCK, 4, 2) == 0 ? 0 : errno; }
static int c_holder(int fd) {
    struct flock l;
    int b = blocked(fd, F_WRLCK, 0, 0, &l);
    return b == 2 && l.l_pid == getppid() && l.l_start == 0 && l.l_len == 10 ? 0 : 50 + b;
}
static int c_flock_nb(int fd) { return flock(fd, LOCK_EX | LOCK_NB) == 0 ? 0 : errno; }
static int c_flock_sh(int fd) { return flock(fd, LOCK_SH | LOCK_NB) == 0 ? 0 : errno; }

static void records(void) {
    int fd = open(g_path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    checkv(fd >= 0, "the file opens", fd);
    if (fd < 0) return;
    checkv(lk(fd, F_SETLK, F_WRLCK, 0, 10) == 0, "a write lock on a free range", 0);
    checkv(lk(fd, F_SETLK, F_WRLCK, 0, 10) == 0, "again by the same process", 0);
    checkv(child(c_write0_10) == EAGAIN, "another process cannot take it", 0);
    checkv(child(c_read0_10) == EAGAIN, "nor read-lock it", 0);
    checkv(child(c_write10) == 0, "but the bytes after it", 0);
    checkv(child(c_holder) == 0, "F_GETLK names the holder and range", 0);
    checkv(lk(fd, F_SETLK, F_RDLCK, 0, 10) == 0, "it turns into a read lock", 0);
    checkv(child(c_read0_10) == 0, "which others share", 0);
    checkv(child(c_write0_10) == EAGAIN, "and cannot write-lock", 0);
    checkv(lk(fd, F_SETLK, F_UNLCK, 4, 2) == 0 && child(c_write4) == 0, "unlocking the middle frees it", 0);
    checkv(child(c_write0_10) == EAGAIN, "and leaves both ends", 0);
    checkv(lk(fd, F_SETLK, F_RDLCK, 4, 2) == 0, "locking the middle joins them", 0);
    struct flock l;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    int ofd = open(g_path, O_RDWR);
    checkv(fcntl(ofd, F_OFD_GETLK, &l) == 0 && l.l_type == F_RDLCK && l.l_start == 0 && l.l_len == 10, "one range again", l.l_len);
    int again = open(g_path, O_RDONLY);
    close(again);   // POSIX: closing any descriptor of the file gives the locks up
    checkv(child(c_write0_10) == 0, "closing another descriptor of the file drops them", 0);
    again = open(g_path, O_RDONLY);
    checkv(lk(again, F_SETLK, F_WRLCK, 0, 1) == -1 && errno == EBADF, "no write lock through a read-only descriptor", 0);
    close(again);
    checkv(child(c_write0_10) == 0 && child(c_write0_10) == 0, "a process's locks end with it", 0);

    // The child inherits the descriptor but not the locks.
    lk(fd, F_SETLK, F_WRLCK, 0, 10);
    fflush(stdout);
    pid_t p = fork();
    if (p == 0) _exit(lk(fd, F_SETLK, F_WRLCK, 0, 10) == -1 && errno == EAGAIN ? 0 : 1);
    int st;
    waitpid(p, &st, 0);
    checkv(WIFEXITED(st) && WEXITSTATUS(st) == 0, "fork does not inherit record locks", st);

    // Waiting: the child holds the lock for a while.
    lk(fd, F_SETLK, F_UNLCK, 0, 0);
    int pipes[2];
    if (pipe(pipes) != 0) return;
    p = fork();
    if (p == 0) {
        int own = open(g_path, O_RDWR);
        lk(own, F_SETLK, F_WRLCK, 0, 10);
        write(pipes[1], "x", 1);
        usleep(200000);
        _exit(0);   // the lock goes with the process
    }
    char c;
    read(pipes[0], &c, 1);
    long t = ms();
    int r = lk(fd, F_SETLKW, F_WRLCK, 0, 10);
    long took = ms() - t;
    checkv(r == 0 && took >= 100 && took < 2000, "F_SETLKW waits for the holder to exit", took);
    waitpid(p, &st, 0);

    // Open-file-description locks: between descriptors, also in one process.
    lk(fd, F_SETLK, F_UNLCK, 0, 0);
    checkv(lk(fd, F_OFD_SETLK, F_WRLCK, 0, 10) == 0, "a descriptor's lock", 0);
    checkv(lk(ofd, F_OFD_SETLK, F_WRLCK, 0, 10) == -1 && errno == EAGAIN, "another descriptor of the same process cannot", 0);
    int dupfd = dup(fd);
    checkv(lk(dupfd, F_OFD_SETLK, F_WRLCK, 0, 10) == 0, "a dup is the same descriptor", 0);
    close(dupfd);
    checkv(child(c_write0_10) == EAGAIN, "record locks respect it, also after a dup's close", 0);
    close(fd);
    checkv(lk(ofd, F_OFD_SETLK, F_WRLCK, 0, 10) == 0, "the last close gives it up", 0);
    close(ofd);
    close(pipes[0]);
    close(pipes[1]);
}

static void on_alarm(int sig) { (void)sig; }

static void flocks(void) {
    int fd = open(g_path, O_RDWR);
    checkv(flock(fd, LOCK_EX) == 0, "flock takes the file", 0);
    checkv(child(c_flock_nb) == EAGAIN, "another process's LOCK_NB is refused", 0);
    checkv(child(c_write0_10) == 0, "record locks do not see it", 0);
    checkv(flock(fd, LOCK_SH) == 0 && child(c_flock_sh) == 0, "shared with other readers", 0);
    checkv(child(c_flock_nb) == EAGAIN, "not with a writer", 0);
    int other = open(g_path, O_RDWR);
    flock(fd, LOCK_EX);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_alarm;
    sigaction(SIGALRM, &sa, NULL);
    alarm(1);
    checkv(flock(other, LOCK_EX) == -1 && errno == EINTR, "a waiting flock is interrupted by a signal", 0);
    checkv(flock(fd, LOCK_UN) == 0 && flock(other, LOCK_EX | LOCK_NB) == 0, "unlocked: the other descriptor gets it", 0);
    close(other);
    close(fd);
}

static void advice(void) {
    const size_t size = 64 * 4096;
    unsigned char* p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    checkv(p != MAP_FAILED, "mmap", 0);
    memset(p, 0x5a, size);
    checkv(madvise(p + 4096, 8 * 4096, MADV_DONTNEED) == 0, "MADV_DONTNEED", 0);
    int zero = 1;
    for (size_t i = 4096; i < 9 * 4096; i++)
        if (p[i] != 0) zero = 0;
    checkv(zero, "its pages read as zeros", 0);
    checkv(p[0] == 0x5a && p[4095] == 0x5a && p[9 * 4096] == 0x5a, "the neighbours keep theirs", 0);
    p[5000] = 7;
    checkv(p[5000] == 7, "and can be written again", 0);
    checkv(madvise(p + 1, 4096, MADV_DONTNEED) == -1 && errno == EINVAL, "an unaligned address is EINVAL", 0);
    // Memory really comes back: far more than there is, touched and given back.
    const size_t big = 64u << 20;
    unsigned char* q = mmap(NULL, big, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int rounds = 0;
    for (; rounds < 64 && q != MAP_FAILED; rounds++) {
        for (size_t i = 0; i < big; i += 4096) q[i] = 1;
        if (madvise(q, big, MADV_DONTNEED) != 0) break;
    }
    checkv(rounds == 64, "4 GiB touched and given back in turns", rounds);
    munmap(q, big);
    munmap(p, size);
}

static void refused(void) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(1);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    long t = ms();
    int r = connect(s, (struct sockaddr*)&a, sizeof(a));
    checkv(r == -1 && errno == ECONNREFUSED && ms() - t < 500, "connect to a closed local port is refused at once", r);
    close(s);
}

int main(void) {
    static const char* const places[] = {"/tmp/lock-suite.dat", "/lock-suite.dat"};
    for (int i = 0; i < 2; i++) {
        strcpy(g_path, places[i]);
        int probe = open(g_path, O_RDWR | O_CREAT, 0644);
        if (probe < 0) {
            printf("  (no %s)\n", g_path);
            continue;
        }
        close(probe);
        section(g_path);
        records();
        flocks();
        unlink(g_path);
    }
    section("madvise");
    advice();
    section("connect");
    refused();
    section("fstat, memfd_create");
    int pair[2];
    struct stat sst;
    checkv(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0 && fstat(pair[0], &sst) == 0 && S_ISSOCK(sst.st_mode), "fstat of a socket says so", 0);
    int mfd = memfd_create("", 0);
    checkv(mfd >= 0 && fstat(mfd, &sst) == 0 && S_ISREG(sst.st_mode), "memfd_create with an empty name", mfd);
    section("pipe2");
    int p2[2];
    char byte;
    checkv(pipe2(p2, O_NONBLOCK | O_CLOEXEC) == 0, "pipe2", 0);
    alarm(5);   // a blocking read would hang here
    checkv(read(p2[0], &byte, 1) == -1 && errno == EAGAIN, "an empty O_NONBLOCK pipe is EAGAIN", errno);
    alarm(0);
    checkv(fcntl(p2[0], F_GETFD) == FD_CLOEXEC && fcntl(p2[1], F_GETFD) == FD_CLOEXEC, "O_CLOEXEC on both ends", 0);
    printf("[lock] SCORE pass=%d fail=%d total=%d\n", g_total - g_failed, g_failed, g_total);
    return g_failed ? 1 : 0;
}
