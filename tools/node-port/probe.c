// What libuv does around a child process and a large socket write, step by
// step with each result, to find the call InstantOS answers differently.
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#define STEP(what, expr) do { errno = 0; long r_ = (long)(expr); printf("%s -> %ld errno %d (%s)\n", what, r_, errno, errno ? strerror(errno) : "ok"); } while (0)

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1) { printf("child ran\n"); return 5; }
    int sp[2], pp[2];
    STEP("socketpair", socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, sp));
    STEP("pipe2 O_CLOEXEC", pipe2(pp, O_CLOEXEC));
    for (int n = 1; n < 32; n++) {
        if (n == SIGKILL || n == SIGSTOP) continue;
        errno = 0;
        if (signal(n, SIG_DFL) == SIG_ERR) printf("signal(%d, SIG_DFL) failed errno %d\n", n, errno);
    }
    int d;
    STEP("fcntl F_DUPFD_CLOEXEC >= 3", d = fcntl(sp[1], F_DUPFD_CLOEXEC, 3));
    STEP("fcntl F_DUPFD >= 3", fcntl(sp[1], F_DUPFD, 3));
    STEP("fcntl F_GETFD", fcntl(d, F_GETFD));
    STEP("fcntl F_SETFD 0", fcntl(d, F_SETFD, 0));
    STEP("ioctl FIOCLEX", ioctl(d, FIOCLEX));
    STEP("ioctl FIONCLEX", ioctl(d, FIONCLEX));
    int on = 1;
    STEP("ioctl FIONBIO", ioctl(d, FIONBIO, &on));
    STEP("fcntl F_GETFL", fcntl(d, F_GETFL));
    STEP("fcntl F_SETFL", fcntl(d, F_SETFL, 0));
    STEP("open /dev/null", open("/dev/null", O_RDWR));
    fflush(stdout);
    pid_t pid = fork();
    dprintf(2, "fork -> %d\n", (int)pid);
    if (pid == 0) {
        int e = 0;
        if (dup2(sp[1], 0) < 0) e = errno * 100 + 1;
        else if (fcntl(0, F_GETFL) < 0) e = errno * 100 + 2;
        else if (fcntl(0, F_SETFL, fcntl(0, F_GETFL) & ~O_NONBLOCK) < 0) e = errno * 100 + 3;
        else if (dup2(sp[1], 1) < 0) e = errno * 100 + 4;
        sigset_t set; sigemptyset(&set);
        if (!e && sigprocmask(SIG_SETMASK, &set, NULL) < 0) e = errno * 100 + 5;
        dprintf(2, "child: steps done, e=%d\n", e);
        if (e) { write(pp[1], &e, sizeof(e)); _exit(127); }
        execl("/usr/bin/probe", "probe", "child", (char*)NULL);
        e = errno * 100 + 6;
        write(pp[1], &e, sizeof(e));
        _exit(127);
    }
    close(pp[1]);
    dprintf(2, "parent: reading the error pipe\n");
    int e = 0;
    long n = read(pp[0], &e, sizeof(e));
    printf("child error pipe: read %ld, code %d\n", n, e);
    int status = 0;
    waitpid(pid, &status, 0);
    printf("waited, status %x\n", status);
    char buf[64] = {0};
    fcntl(sp[0], F_SETFL, 0);
    close(sp[1]);
    n = read(sp[0], buf, sizeof(buf) - 1);
    printf("child said %ld bytes: %s, exit %d\n", n, buf, WEXITSTATUS(status));

    // a large write to a non-blocking TCP socket on the loopback
    int ls = socket(AF_INET, SOCK_STREAM, 0), cs = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t al = sizeof(a);
    bind(ls, (struct sockaddr*)&a, sizeof(a)); listen(ls, 8); getsockname(ls, (struct sockaddr*)&a, &al);
    STEP("connect (non-blocking)", connect(cs, (struct sockaddr*)&a, sizeof(a)));
    int as = accept(ls, NULL, NULL);
    usleep(100000);
    int err = -1; socklen_t el = sizeof(err);
    STEP("getsockopt SO_ERROR", getsockopt(cs, SOL_SOCKET, SO_ERROR, &err, &el));
    printf("so_error %d, accepted %d\n", err, as);
    static char big[200000];
    STEP("write 200000", write(cs, big, sizeof(big)));
    STEP("write 1000", write(cs, big, 1000));
    struct iovec iov[2] = { { big, 5000 }, { big, 5000 } };
    STEP("writev 2x5000", writev(cs, iov, 2));
    struct msghdr m = { .msg_iov = iov, .msg_iovlen = 2 };
    STEP("sendmsg 2x5000", sendmsg(cs, &m, 0));
    STEP("shutdown WR", shutdown(cs, SHUT_WR));
    STEP("write after shutdown", write(cs, big, 10));
    STEP("write to the listening socket", write(ls, big, 10));
    return 0;
}
