// /bin/login of the Chromium desktop test (run-desktop.sh): starts the desktop,
// then the program given as -DPROGRAM_ARGV (content_shell on the InstantOS
// Ozone platform), whose output goes to the serial log.
#include "../os-testsuite/ostest.h"

#ifndef PROGRAM_ARGV
#define PROGRAM_ARGV "/usr/lib/chromium/content_shell", "--ozone-platform=instantos", \
    "--in-process-gpu", "--disable-gpu", "--no-sandbox", "--no-zygote", "/cr/hello.html"
#endif

// -DEXTRA_ENV='"NAME=value"' adds one variable (INSTANTOS_OZONE_LOG=1: the
// platform's event log).
static const char* ev[] = {"HOME=/root", "PATH=/bin:/usr/bin",
                           "FONTCONFIG_FILE=/usr/lib/chromium/etc/fonts/fonts.conf",
#ifdef EXTRA_ENV
                           EXTRA_ENV,
#endif
                           0};

__attribute__((force_align_arg_pointer)) void _start(void) {
    const char* cv[] = {"/bin/graphics-compositor", 0};
    i64 pid = SC3(N_SPAWN, cv[0], cv, ev);
    sw(pid > 0 ? "[crtest] compositor started\n" : "[crtest] FAIL compositor\n");
    msleep(5000);

#ifdef PROFILE_SECONDS
    // -DPROFILE_SECONDS=N: the whole system profiled (/bin/kprof) for the
    // program's first N seconds, the samples in /prof.txt on the root disk.
    const char* kstart[] = {"/bin/kprof", "start", 0};
    i64 kp = SC3(N_SPAWN, kstart[0], kstart, ev);
    int kst = 0;
    if (kp > 0) SC3(N_WAIT, kp, &kst, 0);
    if (SC0(N_FORK) == 0) {
        msleep(PROFILE_SECONDS * 1000);
        const char* kstop[] = {"/bin/kprof", "stop", "/prof.txt", 0};
        i64 sp = SC3(N_SPAWN, kstop[0], kstop, ev);
        if (sp > 0) SC3(N_WAIT, sp, &kst, 0);
        sw("[crtest] profile saved\n");
        for (;;) msleep(1000);
    }
#endif

    const char* av[] = {PROGRAM_ARGV, 0};
    u64 fds[2];
    SC1(N_PIPE, fds);
    i64 child = SC0(N_FORK);
    if (child == 0) {
        SC2(N_DUP2, fds[1], 1);
        SC2(N_DUP2, fds[1], 2);
        SC3(N_EXEC, av[0], av, ev);
        SC1(N_EXIT, 99);
        for (;;) {}
    }
    sw("[crtest] shell started\n");
#ifdef KILL_AFTER_SECONDS
    // -DKILL_AFTER_SECONDS=N: SIGKILL to the program after N seconds, so the
    // kernel logs where each of its threads waits ([hang] ... is being killed).
    if (SC0(N_FORK) == 0) {
        msleep(KILL_AFTER_SECONDS * 1000);
        sw("[crtest] killing the shell\n");
        SC2(N_KILL, child, 9);
        for (;;) msleep(1000);
    }
#endif
    SC1(N_CLOSE, fds[1]);
    static char buf[512];
    for (;;) {
        i64 n = t_read(fds[0], buf, sizeof buf);
        if (n <= 0) break;
        swn(buf, (u64)n);
    }
    int st = 0;
    SC3(N_WAIT, child, &st, 0);
    /* One write: two let another process's log line in between. */
    {
        static char line[64] = "[crtest] shell ended ";
        int v = (st & 0x7f) ? 1000 + (st & 0x7f) : (st >> 8) & 0xff;
        char d[12];
        int k = 0, at = 21;
        do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k) line[at++] = d[--k];
        line[at++] = '\n';
        swn(line, (u64)at);
    }
    for (;;) msleep(1000);
}
