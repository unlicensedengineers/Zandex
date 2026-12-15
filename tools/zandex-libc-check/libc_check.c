// The native C library in the OS (plans/native-toolchain.md step 1). Built
// against build/zandex-root, so the program is native: the kernel refuses it
// the posix-only calls, and every POSIX function here must work without them.
// Prints "[zlibc] SCORE pass=N fail=M".
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <math.h>
#include <locale.h>
#include <wchar.h>

extern char** environ;
static int pass, fail;
static const char* self;

#define CHECK(cond, ...)                                    \
    do {                                                    \
        if (cond) {                                         \
            ++pass;                                         \
        } else {                                            \
            ++fail;                                         \
            printf("FAIL %s:%d: ", __func__, __LINE__);     \
            printf(__VA_ARGS__);                            \
            printf(" (errno %d %s)\n", errno, strerror(errno)); \
        }                                                   \
    } while (0)

static void test_stdio(void) {
    char buf[128];
    snprintf(buf, sizeof buf, "%d %5.2f %s %x %lld", 42, 3.14159, "str", 255, -9000000000LL);
    CHECK(!strcmp(buf, "42  3.14 str ff -9000000000"), "snprintf gave '%s'", buf);
    CHECK(strtod("2.5e3", NULL) == 2500.0, "strtod");
    CHECK(fabs(sqrt(2.0) - 1.41421356) < 1e-6 && fabs(sin(0.5) - 0.47942554) < 1e-6, "libm");
    void* p = malloc(1 << 20);
    CHECK(p != NULL, "malloc 1 MiB");
    memset(p, 7, 1 << 20);
    p = realloc(p, 8 << 20);
    CHECK(p && ((char*)p)[12345] == 7, "realloc");
    free(p);
    CHECK(setlocale(LC_ALL, "C.UTF-8") != NULL, "setlocale C.UTF-8");
    wchar_t w[8];
    CHECK(mbstowcs(w, "h\xc3\xa9", 8) == 2 && w[1] == 0xe9, "mbstowcs");
}

static void test_files(void) {
    CHECK(mkdir("/Users/t/work", 0755) == 0 || errno == EEXIST, "mkdir");
    CHECK(chdir("/Users/t/work") == 0, "chdir");
    char cwd[256];
    CHECK(getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/Users/t/work"), "getcwd '%s'", cwd);
    FILE* f = fopen("rel.txt", "w");
    CHECK(f != NULL, "fopen relative");
    if (f) {
        fprintf(f, "hello native\n");
        fclose(f);
    }
    struct stat st;
    CHECK(stat("/Users/t/work/rel.txt", &st) == 0 && st.st_size == 13, "stat absolute of relative file");
    CHECK(mkdir("sub", 0755) == 0 || errno == EEXIST, "mkdir relative");
    CHECK(chdir("sub") == 0 && getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/Users/t/work/sub"), "chdir relative '%s'", cwd);
    CHECK(chdir("..") == 0 && getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/Users/t/work"), "chdir .. '%s'", cwd);
    CHECK(rename("rel.txt", "moved.txt") == 0 && access("moved.txt", R_OK) == 0, "rename/access");
    CHECK(symlink("moved.txt", "link") == 0 || errno == EEXIST, "symlink");
    char target[64] = {0};
    CHECK(readlink("link", target, sizeof target - 1) == 9 && !strcmp(target, "moved.txt"), "readlink");
    int dfd = open(".", O_RDONLY | O_DIRECTORY);
    CHECK(dfd >= 0, "open dir");
    int fd = openat(dfd, "moved.txt", O_RDONLY);
    char data[32] = {0};
    CHECK(fd >= 0 && read(fd, data, sizeof data) == 13 && !strncmp(data, "hello native", 12), "openat/read");
    close(fd);
    close(dfd);
    DIR* d = opendir(".");
    int seen = 0;
    for (struct dirent* e; d && (e = readdir(d));) seen += !strcmp(e->d_name, "moved.txt") || !strcmp(e->d_name, "sub");
    if (d) closedir(d);
    CHECK(seen == 2, "readdir saw %d", seen);
    fd = open("map.bin", O_RDWR | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0 && ftruncate(fd, 8192) == 0, "ftruncate");
    char* m = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(m != MAP_FAILED, "mmap file");
    if (m != MAP_FAILED) munmap(m, 8192);
    close(fd);
    CHECK(unlink("link") == 0 && unlink("moved.txt") == 0 && unlink("map.bin") == 0 && rmdir("sub") == 0, "unlink/rmdir");
}

static void test_fds(void) {
    int p[2];
    CHECK(pipe(p) == 0, "pipe");
    int d = dup(p[1]);
    CHECK(d > 2 && write(d, "ab", 2) == 2, "dup + write");
    char b[4] = {0};
    CHECK(read(p[0], b, 2) == 2 && !strcmp(b, "ab"), "read through dup");
    CHECK(dup2(p[1], 40) == 40 && write(40, "c", 1) == 1 && read(p[0], b, 1) == 1 && b[0] == 'c', "dup2 to 40");
    int fl = fcntl(p[0], F_GETFL);
    CHECK(fl >= 0 && fcntl(p[0], F_SETFL, fl | O_NONBLOCK) == 0, "fcntl O_NONBLOCK");
    CHECK(read(p[0], b, 1) == -1 && errno == EAGAIN, "nonblocking read EAGAIN");
    CHECK(fcntl(p[1], F_SETFD, FD_CLOEXEC) == 0 && (fcntl(p[1], F_GETFD) & FD_CLOEXEC), "FD_CLOEXEC");
    int hi = fcntl(p[0], F_DUPFD, 20);
    CHECK(hi >= 20, "F_DUPFD from 20 gave %d", hi);
    close(hi); close(40); close(d); close(p[0]); close(p[1]);
    CHECK(!isatty(p[0]), "pipe is not a tty");
}

static atomic_int counter;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static int ready;
static __thread int tls_value;

static void* worker(void* arg) {
    tls_value = (int)(long)arg;
    for (int i = 0; i < 10000; ++i) atomic_fetch_add(&counter, 1);
    pthread_mutex_lock(&mutex);
    ++ready;
    pthread_cond_signal(&cond);
    pthread_mutex_unlock(&mutex);
    return (void*)(long)(tls_value * 2);
}

static void test_threads(void) {
    pthread_t t[4];
    for (long i = 0; i < 4; ++i) CHECK(pthread_create(&t[i], NULL, worker, (void*)(i + 1)) == 0, "pthread_create");
    pthread_mutex_lock(&mutex);
    while (ready < 4) pthread_cond_wait(&cond, &mutex);
    pthread_mutex_unlock(&mutex);
    long sum = 0;
    for (int i = 0; i < 4; ++i) {
        void* r;
        pthread_join(t[i], &r);
        sum += (long)r;
    }
    CHECK(sum == 20 && atomic_load(&counter) == 40000, "join results %ld counter %d", sum, atomic_load(&counter));
    struct timespec a, z, nap = {0, 20 * 1000 * 1000};
    clock_gettime(CLOCK_MONOTONIC, &a);
    nanosleep(&nap, NULL);
    clock_gettime(CLOCK_MONOTONIC, &z);
    long ms = (z.tv_sec - a.tv_sec) * 1000 + (z.tv_nsec - a.tv_nsec) / 1000000;
    CHECK(ms >= 19 && ms < 500, "nanosleep 20 ms took %ld", ms);
    CHECK(time(NULL) > 1700000000, "wall clock");
}

static void test_spawn(void) {
    int out[2];
    pipe(out);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_addclose(&fa, out[0]);
    char* args[] = {(char*)self, "child-echo", "word", NULL};
    pid_t pid;
    CHECK(posix_spawn(&pid, self, &fa, NULL, args, environ) == 0, "posix_spawn");
    close(out[1]);
    char buf[64] = {0};
    int n = 0;
    for (int r; (r = read(out[0], buf + n, sizeof buf - 1 - n)) > 0;) n += r;
    close(out[0]);
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid, "waitpid");
    CHECK(!strcmp(buf, "child says word in /Users/t/work\n"), "child output '%s'", buf);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7, "child status %x", status);

    char* args2[] = {(char*)self, "child-exec", NULL};
    CHECK(posix_spawn(&pid, self, NULL, NULL, args2, environ) == 0 && waitpid(pid, &status, 0) == pid, "spawn exec child");
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7, "exec emulation status %x", status);

    char* args3[] = {(char*)self, "child-abort", NULL};
    CHECK(posix_spawn(&pid, self, NULL, NULL, args3, environ) == 0 && waitpid(pid, &status, 0) == pid, "spawn abort child");
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 134, "abort status %x", status);

    char* args4[] = {(char*)self, "child-sleep", NULL};
    CHECK(posix_spawn(&pid, self, NULL, NULL, args4, environ) == 0, "spawn sleeper");
    CHECK(kill(pid, 0) == 0 && kill(pid, SIGTERM) == 0 && waitpid(pid, &status, 0) == pid, "kill another process");

    errno = 0;
    CHECK(fork() == -1 && errno == ENOSYS, "fork is ENOSYS");
    CHECK(getppid() == 0, "getppid");
}

static volatile int got;
static void on_usr1(int sig) { got = sig; }

static void test_signals(void) {
    struct sigaction sa = {0};
    sa.sa_handler = on_usr1;
    CHECK(sigaction(SIGUSR1, &sa, NULL) == 0, "sigaction");
    CHECK(raise(SIGUSR1) == 0 && got == SIGUSR1, "raise runs the handler");
    signal(SIGUSR2, SIG_IGN);
    CHECK(kill(getpid(), SIGUSR2) == 0, "ignored signal to self");
    sigset_t set, old;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    CHECK(sigprocmask(SIG_BLOCK, &set, &old) == 0 && sigprocmask(SIG_SETMASK, &old, NULL) == 0, "sigprocmask");
}

static void test_sockets(void) {
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0 && write(sv[0], "xy", 2) == 2, "socketpair");
    char b[4] = {0};
    CHECK(read(sv[1], b, 2) == 2 && !strcmp(b, "xy"), "socketpair read");
    close(sv[0]); close(sv[1]);
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = 0, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    CHECK(s >= 0 && bind(s, (struct sockaddr*)&a, sizeof a) == 0, "udp bind");
    close(s);
}

int main(int argc, char** argv) {
    self = argv[0];
    if (argc > 1 && !strcmp(argv[1], "child-echo")) {
        char cwd[256];
        printf("child says %s in %s\n", argv[2], getcwd(cwd, sizeof cwd));
        return 7;
    }
    if (argc > 1 && !strcmp(argv[1], "child-exec")) {
        char* a[] = {(char*)self, "child-echo", "exec", NULL};
        execv(self, a);
        return 99;
    }
    if (argc > 1 && !strcmp(argv[1], "child-abort")) abort();
    if (argc > 1 && !strcmp(argv[1], "child-sleep")) {
        sleep(30);
        return 0;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[zlibc] start pid %d\n", getpid());
    // The kernel must run this program as native (AbiInfo: version, personality 1).
    unsigned info[2] = {0, 99};
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(1024L), "b"(info) : "rcx", "r11", "memory");
    CHECK(r == 0 && info[1] == 1, "native personality (AbiInfo %ld, kind %u)", r, info[1]);
    test_stdio();
    test_files();
    test_fds();
    test_threads();
    test_spawn();
    test_signals();
    test_sockets();
    printf("[zlibc] SCORE pass=%d fail=%d\n", pass, fail);
    return fail ? 1 : 0;
}
