// epoll and eventfd in the OS (the kernel's src/cpu/syscall/epoll.cpp through
// mlibc): build with tools/ladybird-port/instantos-cc, run as a program of
// tools/v8-port/run-suite.sh. Exit 0 and "EPOLL_OK" when every check holds.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int failed;
#define CHECK(what, ok) do { if (ok) printf("ok %s\n", what); else { printf("FAIL %s (errno %d)\n", what, errno); failed++; } } while (0)

static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int gEvent, gEpoll, gPipe[2];

static void* writer(void* arg) {
    usleep(60000);
    eventfd_write(gEvent, (uint64_t)(long)arg);
    return NULL;
}

static void* adder(void* arg) {
    (void)arg;
    usleep(60000);
    struct epoll_event e = { .events = EPOLLIN, .data.u64 = 77 };
    epoll_ctl(gEpoll, EPOLL_CTL_ADD, gPipe[0], &e);   // already readable
    return NULL;
}

int main(void) {
    struct epoll_event e, got[8];
    uint64_t v = 0;
    char buf[64];

    // eventfd
    int ev = eventfd(3, EFD_NONBLOCK | EFD_CLOEXEC);
    CHECK("eventfd", ev >= 0);
    CHECK("eventfd read gives the count", eventfd_read(ev, &v) == 0 && v == 3);
    errno = 0;
    CHECK("eventfd empty: EAGAIN", read(ev, &v, 8) == -1 && errno == EAGAIN);
    eventfd_write(ev, 5); eventfd_write(ev, 6);
    CHECK("eventfd adds up", eventfd_read(ev, &v) == 0 && v == 11);
    int sem = eventfd(2, EFD_SEMAPHORE | EFD_NONBLOCK);
    CHECK("eventfd semaphore", eventfd_read(sem, &v) == 0 && v == 1 && eventfd_read(sem, &v) == 0 && v == 1 &&
                               eventfd_read(sem, &v) == -1);
    CHECK("FD_CLOEXEC", (fcntl(ev, F_GETFD) & FD_CLOEXEC) != 0);

    // epoll, level-triggered, on a pipe
    int ep = epoll_create1(EPOLL_CLOEXEC);
    CHECK("epoll_create1", ep >= 0);
    int p[2];
    pipe(p);
    e.events = EPOLLIN; e.data.u64 = 0x1122334455667788ull;
    CHECK("ctl add", epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &e) == 0);
    errno = 0;
    CHECK("ctl add twice: EEXIST", epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &e) == -1 && errno == EEXIST);
    errno = 0;
    CHECK("ctl mod unknown: ENOENT", epoll_ctl(ep, EPOLL_CTL_MOD, p[1], &e) == -1 && errno == ENOENT);
    errno = 0;
    CHECK("ctl bad fd: EBADF", epoll_ctl(ep, EPOLL_CTL_ADD, 999, &e) == -1 && errno == EBADF);
    int file = open("/readme.txt", O_RDONLY);
    errno = 0;
    CHECK("ctl regular file: EPERM", file >= 0 && epoll_ctl(ep, EPOLL_CTL_ADD, file, &e) == -1 && errno == EPERM);
    CHECK("nothing ready", epoll_wait(ep, got, 8, 0) == 0);
    long t0 = now_ms();
    int n = epoll_wait(ep, got, 8, 120);
    long took = now_ms() - t0;
    if (!(n == 0 && took >= 110 && took < 400)) printf("timeout: n=%d took=%ld ms\n", n, took);
    CHECK("timeout", n == 0 && took >= 110 && took < 400);
    write(p[1], "abc", 3);
    n = epoll_wait(ep, got, 8, 1000);
    CHECK("readable, with its data", n == 1 && (got[0].events & EPOLLIN) && got[0].data.u64 == 0x1122334455667788ull);
    CHECK("level: reported again", epoll_wait(ep, got, 8, 0) == 1);
    read(p[0], buf, sizeof(buf));
    CHECK("drained: quiet", epoll_wait(ep, got, 8, 0) == 0);

    // writable, and both ends
    e.events = EPOLLOUT; e.data.u64 = 2;
    epoll_ctl(ep, EPOLL_CTL_ADD, p[1], &e);
    n = epoll_wait(ep, got, 8, 0);
    CHECK("writable", n == 1 && (got[0].events & EPOLLOUT) && got[0].data.u64 == 2);
    CHECK("ctl del", epoll_ctl(ep, EPOLL_CTL_DEL, p[1], NULL) == 0 && epoll_wait(ep, got, 8, 0) == 0);

    // one-shot
    e.events = EPOLLIN | EPOLLONESHOT; e.data.u64 = 3;
    epoll_ctl(ep, EPOLL_CTL_MOD, p[0], &e);
    write(p[1], "x", 1);
    CHECK("one-shot: once", epoll_wait(ep, got, 8, 0) == 1 && epoll_wait(ep, got, 8, 0) == 0);
    epoll_ctl(ep, EPOLL_CTL_MOD, p[0], &e);
    CHECK("one-shot: armed again", epoll_wait(ep, got, 8, 0) == 1);
    read(p[0], buf, sizeof(buf));

    // edge-triggered
    e.events = EPOLLIN | EPOLLET; e.data.u64 = 4;
    epoll_ctl(ep, EPOLL_CTL_MOD, p[0], &e);
    write(p[1], "x", 1);
    CHECK("edge: once", epoll_wait(ep, got, 8, 0) == 1 && epoll_wait(ep, got, 8, 0) == 0);
    write(p[1], "y", 1);
    CHECK("edge: again after more data", epoll_wait(ep, got, 8, 0) == 1);
    read(p[0], buf, sizeof(buf));
    write(p[1], "z", 1);
    CHECK("edge: after a drain and new data", epoll_wait(ep, got, 8, 0) == 1);
    read(p[0], buf, sizeof(buf));

    // hang-up, and a closed descriptor leaves by itself
    e.events = EPOLLIN; e.data.u64 = 5;
    epoll_ctl(ep, EPOLL_CTL_MOD, p[0], &e);
    close(p[1]);
    n = epoll_wait(ep, got, 8, 0);
    CHECK("hang-up", n == 1 && (got[0].events & EPOLLHUP));
    close(p[0]);
    CHECK("closed: gone", epoll_wait(ep, got, 8, 0) == 0);

    // a thread wakes a waiter through an eventfd
    gEvent = eventfd(0, EFD_NONBLOCK);
    e.events = EPOLLIN; e.data.fd = gEvent;
    epoll_ctl(ep, EPOLL_CTL_ADD, gEvent, &e);
    pthread_t th;
    pthread_create(&th, NULL, writer, (void*)9);
    t0 = now_ms();
    n = epoll_wait(ep, got, 8, -1);
    took = now_ms() - t0;
    CHECK("woken by another thread", n == 1 && got[0].data.fd == gEvent && took >= 40 && took < 1000);
    pthread_join(th, NULL);
    CHECK("its value", eventfd_read(gEvent, &v) == 0 && v == 9);

    // epoll_ctl from another thread reaches a waiter
    gEpoll = ep;
    pipe(gPipe);
    write(gPipe[1], "q", 1);
    pthread_create(&th, NULL, adder, NULL);
    n = epoll_wait(ep, got, 8, 2000);
    CHECK("an interest added while waiting", n == 1 && got[0].data.u64 == 77);
    pthread_join(th, NULL);
    epoll_ctl(ep, EPOLL_CTL_DEL, gPipe[0], NULL);

    // sockets
    int sp[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sp);
    e.events = EPOLLIN | EPOLLRDHUP; e.data.u64 = 6;
    epoll_ctl(ep, EPOLL_CTL_ADD, sp[0], &e);
    CHECK("socket: quiet", epoll_wait(ep, got, 8, 0) == 0);
    write(sp[1], "hi", 2);
    n = epoll_wait(ep, got, 8, 1000);
    CHECK("socket: readable", n == 1 && got[0].data.u64 == 6 && (got[0].events & EPOLLIN));
    read(sp[0], buf, sizeof(buf));
    close(sp[1]);
    n = epoll_wait(ep, got, 8, 1000);
    CHECK("socket: peer closed", n == 1 && (got[0].events & (EPOLLHUP | EPOLLRDHUP | EPOLLIN)));
    epoll_ctl(ep, EPOLL_CTL_DEL, sp[0], NULL);

    // an epoll inside an epoll, and poll on an eventfd
    int outer = epoll_create1(0);
    e.events = EPOLLIN; e.data.u64 = 8;
    CHECK("nested: add", epoll_ctl(outer, EPOLL_CTL_ADD, ep, &e) == 0);
    CHECK("nested: quiet", epoll_wait(outer, got, 8, 0) == 0);
    eventfd_write(gEvent, 1);
    CHECK("nested: readable", epoll_wait(outer, got, 8, 500) == 1 && got[0].data.u64 == 8);
    errno = 0;
    CHECK("an epoll in itself: EINVAL", epoll_ctl(ep, EPOLL_CTL_ADD, ep, &e) == -1 && errno == EINVAL);

    // many events, a small buffer
    int many[20];
    for (int i = 0; i < 20; i++) {
        many[i] = eventfd(1, EFD_NONBLOCK);
        e.events = EPOLLIN; e.data.u64 = 100 + i;
        epoll_ctl(outer, EPOLL_CTL_ADD, many[i], &e);
    }
    CHECK("maxevents respected", epoll_wait(outer, got, 8, 0) == 8);
    for (int i = 0; i < 20; i++) close(many[i]);
    close(outer);
    close(ep);
    errno = 0;
    CHECK("closed epoll: EBADF", epoll_wait(ep, got, 8, 0) == -1 && errno == EBADF);

    if (failed) { printf("EPOLL_FAILED %d\n", failed); return 1; }
    printf("EPOLL_OK\n");
    return 0;
}
