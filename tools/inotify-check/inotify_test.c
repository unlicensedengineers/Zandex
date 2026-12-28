// inotify in the OS (the kernel's src/fs/inotify.cpp through mlibc). The same
// program passes on Linux, where run.sh runs it first, so what it expects is
// what Linux does. inotify_test DIR: a directory to work in, on any file system.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef FIONREAD
#define FIONREAD 0x541B
#endif

static int passed, failed;
static void check(const char* what, int ok) {
    if (ok) { passed++; return; }
    failed++;
    printf("[inotify] FAIL %s (errno %d)\n", what, errno);
}

static int in;
static char got[8192];

// The events waiting, as "WD:EVENT[+dir][=NAME] ...", cookies checked apart.
static uint32_t from_cookie, to_cookie;
static const char* events(void) {
    static const struct { uint32_t bit; const char* name; } names[] = {
        {IN_ACCESS, "access"}, {IN_MODIFY, "modify"}, {IN_ATTRIB, "attrib"}, {IN_CLOSE_WRITE, "closew"},
        {IN_CLOSE_NOWRITE, "closer"}, {IN_OPEN, "open"}, {IN_MOVED_FROM, "from"}, {IN_MOVED_TO, "to"},
        {IN_CREATE, "create"}, {IN_DELETE, "delete"}, {IN_DELETE_SELF, "delself"}, {IN_MOVE_SELF, "moveself"},
        {IN_IGNORED, "ignored"}, {IN_Q_OVERFLOW, "overflow"}, {IN_UNMOUNT, "unmount"},
    };
    static char buf[4096] __attribute__((aligned(8)));
    got[0] = 0;
    ssize_t n;
    while ((n = read(in, buf, sizeof buf)) > 0) {
        for (char* p = buf; p < buf + n;) {
            struct inotify_event* e = (struct inotify_event*)p;
            char one[400];
            const char* name = "?";
            for (unsigned i = 0; i < sizeof names / sizeof *names; i++) if (e->mask & names[i].bit) name = names[i].name;
            if (e->mask & IN_MOVED_FROM) from_cookie = e->cookie;
            if (e->mask & IN_MOVED_TO) to_cookie = e->cookie;
            snprintf(one, sizeof one, "%s%d:%s%s%s%s", got[0] ? " " : "", e->wd, name, e->mask & IN_ISDIR ? "+dir" : "",
                     e->len ? "=" : "", e->len ? e->name : "");
            if (strlen(got) + strlen(one) < sizeof got) strcat(got, one);
            p += sizeof *e + e->len;
        }
    }
    return got;
}
static void expect(const char* what, const char* want) {
    const char* have = events();
    if (!strcmp(have, want)) { passed++; return; }
    failed++;
    printf("[inotify] FAIL %s\n[inotify]   want: %s\n[inotify]   got:  %s\n", what, want, have);
}

static void put(const char* path, const char* text, int flags) {
    int fd = open(path, O_WRONLY | O_CREAT | flags, 0644);
    if (*text && write(fd, text, strlen(text)) < 0) perror("write");
    close(fd);
}
static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static void* later(void* path) { usleep(150000); put(path, "x", 0); return NULL; }

int main(int argc, char** argv) {
    if (argc < 2 || chdir(argv[1])) return 2;
    char b[64];
    struct stat st;
    mkdir("d", 0755); mkdir("other", 0755);

    // descriptors
    in = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    check("init", in >= 0);
    errno = 0; check("nothing yet: EAGAIN", read(in, got, sizeof got) == -1 && errno == EAGAIN);
    check("F_GETFL says O_NONBLOCK", (fcntl(in, F_GETFL) & O_NONBLOCK) != 0);
    check("F_GETFD says FD_CLOEXEC", (fcntl(in, F_GETFD) & FD_CLOEXEC) != 0);
    errno = 0; check("init1 bad flags", inotify_init1(0x7) == -1 && errno == EINVAL);
    errno = 0; check("no such path", inotify_add_watch(in, "none", IN_CREATE) == -1 && errno == ENOENT);
    errno = 0; check("no events", inotify_add_watch(in, "d", 0) == -1 && errno == EINVAL);
    errno = 0; check("bad descriptor", inotify_add_watch(999, "d", IN_CREATE) == -1 && errno == EBADF);
    int plain = open("d", O_RDONLY);
    errno = 0; check("not an inotify", inotify_add_watch(plain, "d", IN_CREATE) == -1 && errno == EINVAL);
    close(plain);
    errno = 0; check("remove an unknown watch", inotify_rm_watch(in, 77) == -1 && errno == EINVAL);

    // a directory
    check("watch 1", inotify_add_watch(in, "d", IN_ALL_EVENTS & ~(IN_OPEN | IN_ACCESS | IN_CLOSE_NOWRITE)) == 1);
    put("d/a", "hello", 0);
    expect("create and write", "1:create=a 1:modify=a 1:closew=a");
    put("d/a", "more", O_APPEND);
    expect("append", "1:modify=a 1:closew=a");
    put("d/a", "", O_TRUNC);
    expect("O_TRUNC", "1:modify=a 1:closew=a");
    truncate("d/a", 100); expect("truncate", "1:modify=a");
    int fd = open("d/a", O_RDWR); ftruncate(fd, 7); close(fd);
    expect("ftruncate", "1:modify=a 1:closew=a");
    chmod("d/a", 0600); expect("chmod", "1:attrib=a");
    utimensat(AT_FDCWD, "d/a", NULL, 0); expect("utimensat", "1:attrib=a");
    fd = open("d/a", O_RDONLY); if (read(fd, b, 4) < 0) perror("read"); close(fd);
    expect("reading is not asked for", "");
    rename("d/a", "d/b");
    expect("rename", "1:from=a 1:to=b");
    check("rename's cookies", from_cookie && from_cookie == to_cookie);
    rename("d/b", "other/b"); expect("moved out", "1:from=b");
    rename("other/b", "d/c"); expect("moved in", "1:to=c");
    check("another cookie", to_cookie != from_cookie);
    symlink("c", "d/l"); expect("symlink", "1:create=l");
    link("d/c", "d/h"); expect("hard link", "1:create=h");
    mkfifo("d/p", 0600); expect("mkfifo", "1:create=p");
    unlink("d/p"); unlink("d/l"); unlink("d/h"); expect("unlink", "1:delete=p 1:delete=l 1:delete=h");
    mkdir("d/s", 0755); expect("mkdir", "1:create+dir=s");
    put("d/s/deep", "x", 0); expect("not below", "");
    rename("d/s", "d/t"); expect("directory renamed", "1:from+dir=s 1:to+dir=t");
    unlink("d/t/deep"); rmdir("d/t"); expect("rmdir", "1:delete+dir=t");
    symlink("../d/c", "other/link"); put("other/link", "via", 0);
    expect("written through a symlink", "1:modify=c 1:closew=c");
    char longname[181]; memset(longname, 'n', 180); longname[180] = 0;   // (a path is 255 bytes at most in the kernel)
    char path[300], want[600];
    snprintf(path, sizeof path, "d/%s", longname);
    snprintf(want, sizeof want, "1:create=%s 1:closew=%s", longname, longname);
    fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd >= 0) {
        close(fd); expect("a long name", want);
        unlink(path); events();
    }

    // one buffer too small, FIONREAD, merging
    put("d/c", "1", 0);
    int waiting = 0; ioctl(in, FIONREAD, &waiting);
    check("FIONREAD", waiting == 2 * (16 + 16));
    errno = 0; check("no room for an event: EINVAL", read(in, b, 20) == -1 && errno == EINVAL);
    check("one event at a time", read(in, b, 40) == 32 && read(in, b, 40) == 32);
    fd = open("d/c", O_WRONLY); for (int i = 0; i < 50; i++) if (write(fd, "x", 1) < 0) perror("write"); close(fd);
    expect("the same event is merged", "1:modify=c 1:closew=c");

    // the same inode again: the same watch, its events replaced
    check("mask replaced", inotify_add_watch(in, "d/.", IN_DELETE) == 1);
    put("d/x", "1", 0); unlink("d/x"); expect("only what is asked now", "1:delete=x");
    check("IN_MASK_ADD", inotify_add_watch(in, "d", IN_CREATE | IN_MASK_ADD) == 1);
    put("d/x", "1", 0); unlink("d/x"); expect("both", "1:create=x 1:delete=x");
    errno = 0; check("IN_MASK_CREATE", inotify_add_watch(in, "d", IN_CREATE | IN_MASK_CREATE) == -1 && errno == EEXIST);
    check("rm_watch", inotify_rm_watch(in, 1) == 0);
    expect("ignored", "1:ignored");
    put("d/x", "1", 0); unlink("d/x"); expect("silent after rm_watch", "");

    // a file itself
    put("d/f", "1", 0);
    int w = inotify_add_watch(in, "d/f", IN_ALL_EVENTS);
    check("numbers are not reused", w == 2);
    fd = open("d/f", O_RDONLY); if (read(fd, b, 1) < 0) perror("read"); close(fd);
    expect("read", "2:open 2:access 2:closer");
    rename("d/f", "d/g"); expect("its own move", "2:moveself");
    link("d/g", "d/g2"); expect("linked", "2:attrib");
    unlink("d/g2"); expect("one name less", "2:attrib");
    unlink("d/g"); expect("deleted", "2:attrib 2:delself 2:ignored");
    put("d/f", "1", 0); put("d/n", "2", 0);
    w = inotify_add_watch(in, "d/f", IN_DELETE_SELF | IN_ATTRIB);
    rename("d/n", "d/f"); expect("replaced by a rename", "3:attrib 3:delself 3:ignored");
    errno = 0; check("IN_ONLYDIR on a file", inotify_add_watch(in, "d/f", IN_MODIFY | IN_ONLYDIR) == -1 && errno == ENOTDIR);
    w = inotify_add_watch(in, "d/f", IN_MODIFY | IN_ONESHOT);
    put("d/f", "1", 0); put("d/f", "2", 0); expect("IN_ONESHOT", "4:modify 4:ignored");
    symlink("f", "d/sl");
    w = inotify_add_watch(in, "d/sl", IN_DELETE_SELF | IN_DONT_FOLLOW);
    unlink("d/sl"); expect("IN_DONT_FOLLOW", "5:delself 5:ignored");
    mkdir("d/sub", 0755);
    w = inotify_add_watch(in, "d/sub", IN_CREATE | IN_DELETE_SELF);
    rmdir("d/sub"); expect("a directory's end", "6:delself 6:ignored");

    // waiting: poll, epoll, a blocking read, another process
    inotify_add_watch(in, "d", IN_CREATE | IN_DELETE);
    struct pollfd pf = {in, POLLIN, 0};
    check("poll: not ready", poll(&pf, 1, 0) == 0);
    pthread_t t;
    pthread_create(&t, NULL, later, "d/w1");
    long at = ms();
    check("poll wakes", poll(&pf, 1, 5000) == 1 && (pf.revents & POLLIN) && ms() - at < 2000);
    pthread_join(t, NULL); expect("poll's event", "7:create=w1");
    int ep = epoll_create1(0);
    struct epoll_event ev = {.events = EPOLLIN | EPOLLET, .data.fd = in}, out[2];
    epoll_ctl(ep, EPOLL_CTL_ADD, in, &ev);
    pthread_create(&t, NULL, later, "d/w2");
    at = ms();
    check("epoll wakes (EPOLLET)", epoll_wait(ep, out, 2, 5000) == 1 && ms() - at < 2000);
    pthread_join(t, NULL); expect("epoll's event", "7:create=w2");
    fcntl(in, F_SETFL, 0);
    pid_t child = fork();
    if (!child) { usleep(150000); unlink("d/w1"); _exit(0); }
    at = ms();
    check("a blocking read wakes", read(in, got, sizeof got) == 32 && ms() - at >= 100);
    waitpid(child, NULL, 0);
    fcntl(in, F_SETFL, O_NONBLOCK);
    expect("nothing left", "");

    // two watchers, and a queue that runs over
    int second = inotify_init1(IN_NONBLOCK);
    check("its own numbers", inotify_add_watch(second, "d", IN_CREATE) == 1);
    unlink("d/w2"); put("d/w3", "", 0);
    expect("the first", "7:delete=w2 7:create=w3");
    check("the second", read(second, got, sizeof got) == 32);
    for (int i = 0; i < 8300; i++) { put("d/o", "", 0); unlink("d/o"); }
    static char big[16384 * 32 + 16];
    ssize_t total = 0, n; uint32_t last = 0;
    while ((n = read(in, big, sizeof big)) > 0) {
        total += n;
        for (char* p = big; p < big + n; p += 16 + ((struct inotify_event*)p)->len) last = ((struct inotify_event*)p)->mask;
    }
    check("overflow is told once", last == IN_Q_OVERFLOW && total == 16384 * 32 + 16);
    put("d/after", "", 0); expect("and it goes on", "7:create=after");
    close(second); close(in);
    unlink("d/after"); unlink("d/w3");
    in = inotify_init1(IN_NONBLOCK);
    check("a new one starts at 1", inotify_add_watch(in, "d", IN_CREATE) == 1);
    check("fstat", fstat(in, &st) == 0);
    close(in);
    printf("[inotify] SCORE %s pass=%d fail=%d\n", argv[1], passed, failed);
    return failed != 0;
}
