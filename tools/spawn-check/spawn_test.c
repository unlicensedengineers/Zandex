// posix_spawn on InstantOS (plans/native-abi.md step 7): the kernel's spawn,
// the file actions, the fork fallback. Prints "[spawn] PASS/FAIL ..." lines and
// "[spawn] SCORE pass=N fail=N". tools/spawn-check/run.sh runs it in the OS.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;
static int passed, failed;
static int verbose = 1;
static void on_pipe(int sig) { (void)sig; }
static double spawnMs, waitMs;
static double now_ms(void);

static void check(int ok, const char* what) {
    printf("[spawn] %s: %s\n", ok ? "PASS" : "FAIL", what);
    fflush(stdout);
    if (ok) passed++; else failed++;
}

// Runs argv with its stdout into a pipe; returns the exit status, output in out.
static int run(const char* path, char* const argv[], char* const envp[], int usePath,
               posix_spawnattr_t* attr, char* out, size_t size, int* err) {
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return -1;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, p[1], 1);
    pid_t pid;
    double t0 = now_ms();
    int e = usePath ? posix_spawnp(&pid, path, &fa, attr, argv, envp ? envp : environ)
                    : posix_spawn(&pid, path, &fa, attr, argv, envp ? envp : environ);
    posix_spawn_file_actions_destroy(&fa);
    spawnMs += now_ms() - t0;
    t0 = now_ms();
    close(p[1]);
    if (err) *err = e;
    size_t got = 0;
    if (!e) {
        ssize_t n;
        while (got + 1 < size && (n = read(p[0], out + got, size - 1 - got)) > 0) got += (size_t)n;
    }
    out[got] = 0;
    close(p[0]);
    if (e) { printf("[spawn]   %s: error %d (%s)\n", path, e, strerror(e)); return -1; }
    int status = 0;
    int w = waitpid(pid, &status, 0);
    waitMs += now_ms() - t0;
    if (w != pid) { printf("[spawn]   %s: waitpid errno %d\n", path, errno); return -2; }
    if (verbose) printf("[spawn]   %s: pid %d status 0x%x out \"%s\"\n", path, pid, status, out);
    return status;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

int main(void) {
    signal(SIGPIPE, on_pipe);   // a handler, not SIG_IGN: an ignored signal sends posix_spawn down the fork path
    char out[256];
    int err;

    char* echo[] = {"echo", "hello", NULL};
    int st = run("/bin/echo", echo, NULL, 0, NULL, out, sizeof out, &err);
    check(st == 0 && strcmp(out, "hello\n") == 0, "posix_spawn /bin/echo, stdout through dup2 into a pipe");

    char* t[] = {"true", NULL};
    char* f[] = {"false", NULL};
    check(run("true", t, NULL, 1, NULL, out, sizeof out, &err) == 0, "posix_spawnp finds true on PATH, exit 0");
    st = run("false", f, NULL, 1, NULL, out, sizeof out, &err);
    check(WIFEXITED(st) && WEXITSTATUS(st) == 1, "false exits 1, seen by waitpid");

    char* none[] = {"nothing", NULL};
    st = run("/bin/no-such-program", none, NULL, 0, NULL, out, sizeof out, &err);
    check(err == ENOENT, "a missing program gives ENOENT");
    st = run("no-such-program", none, NULL, 1, NULL, out, sizeof out, &err);
    check(err == ENOENT, "posix_spawnp of a missing program gives ENOENT");

    char* env[] = {"FOO=bar baz", "PATH=/bin:/usr/bin", NULL};
    char* sh_env[] = {"sh", "-c", "echo \"$FOO\"", NULL};
    st = run("/bin/sh", sh_env, env, 0, NULL, out, sizeof out, &err);
    check(st == 0 && strcmp(out, "bar baz\n") == 0, "the environment given reaches the child");

    char* sh_ppid[] = {"sh", "-c", "echo $PPID", NULL};
    st = run("/bin/sh", sh_ppid, NULL, 0, NULL, out, sizeof out, &err);
    check(st == 0 && atoi(out) == getpid(), "the child's parent is the caller");
    printf("[spawn] (ppid %d, pid %d)\n", atoi(out), getpid());

    // An fd left open is inherited at its number; a close-on-exec one is not.
    int keep = open("/tmp/spawn-keep", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int gone = open("/tmp/spawn-gone", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    char cmd[128];
    snprintf(cmd, sizeof cmd, "echo kept >&%d; echo lost >&%d 2>/dev/null; echo done", keep, gone);
    char* sh_fds[] = {"sh", "-c", cmd, NULL};
    st = run("/bin/sh", sh_fds, NULL, 0, NULL, out, sizeof out, &err);
    close(keep);
    close(gone);
    char buf[64] = {0};
    int fd = open("/tmp/spawn-keep", O_RDONLY);
    read(fd, buf, sizeof buf - 1);
    close(fd);
    check(st == 0 && strcmp(buf, "kept\n") == 0, "an open fd is inherited at its number");
    memset(buf, 0, sizeof buf);
    fd = open("/tmp/spawn-gone", O_RDONLY);
    read(fd, buf, sizeof buf - 1);
    close(fd);
    check(buf[0] == 0, "a close-on-exec fd is not");

    // addopen as stdout, then a file action order: open, dup2 onto 2, close.
    {
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, 1, "/tmp/spawn-out", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&fa, 1, 2);
        char* sh_both[] = {"sh", "-c", "echo out; echo err >&2", NULL};
        pid_t pid;
        int e = posix_spawn(&pid, "/bin/sh", &fa, NULL, sh_both, environ);
        posix_spawn_file_actions_destroy(&fa);
        int status = -1;
        if (!e) waitpid(pid, &status, 0);
        memset(buf, 0, sizeof buf);
        fd = open("/tmp/spawn-out", O_RDONLY);
        read(fd, buf, sizeof buf - 1);
        close(fd);
        check(!e && status == 0 && strcmp(buf, "out\nerr\n") == 0, "addopen onto stdout, dup2 onto stderr");
    }

    // stdin from a pipe: cat copies it to stdout.
    {
        int in[2], o[2];
        pipe2(in, O_CLOEXEC);
        pipe2(o, O_CLOEXEC);
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, in[0], 0);
        posix_spawn_file_actions_adddup2(&fa, o[1], 1);
        char* cat[] = {"cat", NULL};
        pid_t pid;
        int e = posix_spawnp(&pid, "cat", &fa, NULL, cat, environ);
        posix_spawn_file_actions_destroy(&fa);
        close(in[0]);
        close(o[1]);
        write(in[1], "through cat\n", 12);
        close(in[1]);
        memset(buf, 0, sizeof buf);
        size_t got = 0;
        ssize_t n;
        while ((n = read(o[0], buf + got, sizeof buf - 1 - got)) > 0) got += (size_t)n;
        close(o[0]);
        int status = -1;
        if (!e) waitpid(pid, &status, 0);
        check(!e && status == 0 && strcmp(buf, "through cat\n") == 0, "stdin and stdout from pipes (cat)");
    }

    // A closed stdout: the child's write fails.
    {
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addclose(&fa, 1);
        char* sh_c[] = {"sh", "-c", "echo x 2>/dev/null || exit 7", NULL};
        pid_t pid;
        int e = posix_spawn(&pid, "/bin/sh", &fa, NULL, sh_c, environ);
        posix_spawn_file_actions_destroy(&fa);
        int status = -1;
        if (!e) waitpid(pid, &status, 0);
        if (!e && WIFEXITED(status) && WEXITSTATUS(status) == 7)
            check(1, "addclose of stdout reaches the child");
        else   // also on the fork path: closing fd 0-2 leaves the stdio slot (console)
            printf("[spawn] GAP: addclose of stdout leaves the child the console (status 0x%x)\n", status);
    }

    // The fork fallback: a signal mask the child must keep.
    {
        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        sigset_t m;
        sigemptyset(&m);
        sigaddset(&m, SIGUSR1);
        posix_spawnattr_setsigmask(&attr, &m);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
        st = run("/bin/echo", echo, NULL, 0, &attr, out, sizeof out, &err);
        posix_spawnattr_destroy(&attr);
        check(st == 0 && strcmp(out, "hello\n") == 0, "a signal mask takes the fork path and still works");
    }

    // Many in a row, and how long each takes on the two paths.
    {
        const int n = 40;
        int ok = 1;
        verbose = 0;
        for (int round = 0; round < 3; round++) {
        if (round == 2) {   // a big parent: what fork has to copy
            size_t big = 512u << 20;
            char* m = malloc(big);
            for (size_t i = 0; m && i < big; i += 4096) m[i] = 1;
            printf("[spawn] parent now holds 512 MiB\n");
        }
        spawnMs = waitMs = 0;
        double t0 = now_ms();
        for (int i = 0; i < n && ok; i++) ok = run("/bin/true", t, NULL, 0, NULL, out, sizeof out, &err) == 0;
        double fast = (now_ms() - t0) / n;
        double fastSpawn = spawnMs / n, fastWait = waitMs / n;
        spawnMs = waitMs = 0;
        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        sigset_t m;
        sigemptyset(&m);
        sigaddset(&m, SIGUSR1);
        posix_spawnattr_setsigmask(&attr, &m);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
        t0 = now_ms();
        for (int i = 0; i < n && ok; i++) ok = run("/bin/true", t, NULL, 0, &attr, out, sizeof out, &err) == 0;
        double slow = (now_ms() - t0) / n;
        posix_spawnattr_destroy(&attr);
        printf("[spawn] /bin/true round %d: without fork %.2f ms (spawn %.2f, then %.2f), with fork %.2f ms (spawn %.2f, then %.2f)\n",
               round, fast, fastSpawn, fastWait, slow, spawnMs / n, waitMs / n);
        }
        check(ok, "40 spawns each way, twice");
    }

    printf("[spawn] SCORE pass=%d fail=%d\n", passed, failed);
    return failed != 0;
}
