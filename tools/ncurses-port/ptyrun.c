// ptyrun: run a program on a pseudo-terminal and play a script at it, as a
// person at a terminal would (tools/run-ncurses-check.sh; mlibc).
//
//   ptyrun [-s ROWSxCOLS] OUTPUT SCRIPT PROGRAM [ARGS...]
//
// Everything the program writes to the terminal goes to OUTPUT. SCRIPT lines:
//   expect TEXT     wait (8 s at most) until TEXT has come since the last expect
//   send TEXT       type TEXT
//   wait MS         let MS milliseconds pass, reading on
//   resize ROWS COLS  change the terminal's size (the program gets SIGWINCH)
// TEXT takes \n \r \t \e \\ and \xHH. Exit status: the program's, 98 when it
// had to be killed, 99 when an expect timed out (the line is on stderr).
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef TIOCGPTN
#define TIOCGPTN 0x80045430
#endif

static char seen[1 << 20];
static size_t seen_len, mark;
static int master, out;

static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void pump(int ms) {
    long end = now_ms() + ms;
    for (;;) {
        long left = end - now_ms();
        if (left < 0) left = 0;
        struct pollfd p = { master, POLLIN, 0 };
        if (poll(&p, 1, (int)(left > 50 ? 50 : left)) > 0 && (p.revents & (POLLIN | POLLHUP))) {
            char buf[4096];
            ssize_t n = read(master, buf, sizeof(buf));
            if (n > 0) {
                write(out, buf, (size_t)n);
                if (seen_len + (size_t)n < sizeof(seen)) { memcpy(seen + seen_len, buf, (size_t)n); seen_len += (size_t)n; }
            } else if (left == 0) return;
        }
        if (now_ms() >= end) return;
    }
}

static size_t unescape(const char* in, char* to) {
    size_t n = 0;
    for (; *in; ++in) {
        if (*in != '\\') { to[n++] = *in; continue; }
        ++in;
        switch (*in) {
            case 'n': to[n++] = '\n'; break;
            case 'r': to[n++] = '\r'; break;
            case 't': to[n++] = '\t'; break;
            case 'e': to[n++] = 27; break;
            case 'x': { char h[3] = { in[1], in[2], 0 }; to[n++] = (char)strtol(h, 0, 16); in += 2; break; }
            case 0: return n;
            default: to[n++] = *in; break;
        }
    }
    return n;
}

static int expect(const char* text, size_t len) {
    long end = now_ms() + 8000;
    for (;;) {
        if (seen_len - mark >= len) {
            for (size_t i = mark; i + len <= seen_len; ++i) {
                if (memcmp(seen + i, text, len) == 0) { mark = i + len; return 1; }
            }
        }
        if (now_ms() >= end) return 0;
        pump(20);
    }
}

int main(int argc, char** argv) {
    struct winsize ws = { 24, 80, 0, 0 };
    int a = 1;
    if (a + 1 < argc && strcmp(argv[a], "-s") == 0) {
        int r, c;
        if (sscanf(argv[a + 1], "%dx%d", &r, &c) == 2) { ws.ws_row = (unsigned short)r; ws.ws_col = (unsigned short)c; }
        a += 2;
    }
    if (argc - a < 3) { fprintf(stderr, "usage: ptyrun [-s ROWSxCOLS] OUTPUT SCRIPT PROGRAM [ARGS...]\n"); return 2; }
    out = open(argv[a], O_WRONLY | O_CREAT | O_TRUNC, 0644);
    FILE* script = fopen(argv[a + 1], "r");
    if (out < 0 || !script) { perror("ptyrun"); return 2; }
    // (mlibc's ptsname has no InstantOS sysdep yet: the number by ioctl, as the Terminal does.)
    master = open("/dev/ptmx", O_RDWR);
    unsigned number = 0;
    if (master < 0 || ioctl(master, TIOCGPTN, &number) < 0) { perror("ptyrun: /dev/ptmx"); return 2; }
    ioctl(master, TIOCSWINSZ, &ws);
    char path[32];
    snprintf(path, sizeof(path), "/dev/pts/%u", number);
    int slave = open(path, O_RDWR);
    if (slave < 0) { perror(path); return 2; }
    pid_t child = fork();
    if (child < 0) { perror("fork"); return 2; }
    if (child == 0) {
        dup2(slave, 0); dup2(slave, 1); dup2(slave, 2);
        close(slave); close(master); close(out);
        execvp(argv[a + 2], argv + a + 2);
        perror(argv[a + 2]);
        _exit(127);
    }
    close(slave);
    int group = child;
    ioctl(master, TIOCSPGRP, &group);

    int failed = 0;
    char line[4096], text[4096];
    while (!failed && fgets(line, sizeof(line), script)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n || line[0] == '#') continue;
        if (strncmp(line, "expect ", 7) == 0) {
            size_t len = unescape(line + 7, text);
            if (!expect(text, len)) { fprintf(stderr, "ptyrun: timed out: %s\n", line); failed = 1; }
        } else if (strncmp(line, "send ", 5) == 0) {
            size_t len = unescape(line + 5, text);
            write(master, text, len);
            pump(30);
        } else if (strncmp(line, "wait ", 5) == 0) {
            pump(atoi(line + 5));
        } else if (strncmp(line, "resize ", 7) == 0) {
            int r, c;
            if (sscanf(line + 7, "%d %d", &r, &c) == 2) {
                ws.ws_row = (unsigned short)r; ws.ws_col = (unsigned short)c;
                ioctl(master, TIOCSWINSZ, &ws);
            }
            pump(30);
        } else {
            fprintf(stderr, "ptyrun: bad script line: %s\n", line);
            failed = 1;
        }
    }
    // The program should be done by itself; give it 5 s, then kill it.
    int status = 0, done = 0;
    long end = now_ms() + 5000;
    while (now_ms() < end) {
        pump(50);
        if (waitpid(child, &status, WNOHANG) == child) { done = 1; break; }
    }
    if (!done) { kill(child, SIGKILL); waitpid(child, &status, 0); fprintf(stderr, "ptyrun: the program did not end\n"); }
    pump(100);
    if (failed) return 99;
    if (!done) return 98;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
