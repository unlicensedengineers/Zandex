/* POSIX timers checked in Zandex (tools/run-timer-check.sh): timer_create
 * with SIGEV_SIGNAL, SIGEV_NONE, SIGEV_THREAD_ID and SIGEV_THREAD, one-shot and
 * periodic, relative and absolute on both clocks, timer_gettime,
 * timer_getoverrun, sigwaitinfo's siginfo, the per-process limit, fork (not
 * inherited) and exec (deleted). Prints "TIMER ok|FAIL ..." lines and
 * "TIMER SCORE pass=N fail=M". */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__GLIBC__) && !defined(sigev_notify_thread_id)
#define sigev_notify_thread_id _sigev_un._tid   /* glibc on Linux, for the reference run */
#endif

static int pass, fail;
static void check(const char *name, int ok, const char *detail) {
	if (ok) { pass++; printf("TIMER ok %s\n", name); }
	else { fail++; printf("TIMER FAIL %s%s%s\n", name, detail ? ": " : "", detail ? detail : ""); }
	fflush(stdout);
}

static uint64_t now_ns(clockid_t c) {
	struct timespec ts; clock_gettime(c, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
/* Waits until cond or ms pass, signals or not. */
#define WAIT_FOR(cond, ms) do { uint64_t _end = now_ns(CLOCK_MONOTONIC) + (uint64_t)(ms) * 1000000ull; \
	while (!(cond) && now_ns(CLOCK_MONOTONIC) < _end) { struct timespec _t = {0, 1000000}; nanosleep(&_t, 0); } } while (0)
static void sleep_ms(int ms) {
	uint64_t end = now_ns(CLOCK_MONOTONIC) + (uint64_t)ms * 1000000ull;
	while (now_ns(CLOCK_MONOTONIC) < end) { struct timespec t = {0, 1000000}; nanosleep(&t, 0); }
}

static volatile int hits;
static volatile int last_code;
static volatile long last_value;
static void on_signal(int sig, siginfo_t *info, void *uc) {
	(void)sig; (void)uc;
	hits++;
	last_code = info->si_code;
	last_value = (long)info->si_value.sival_ptr;
}

static void arm(timer_t t, int flags, long value_ns, long interval_ns) {
	struct itimerspec its;
	memset(&its, 0, sizeof its);
	its.it_value.tv_sec = value_ns / 1000000000L; its.it_value.tv_nsec = value_ns % 1000000000L;
	its.it_interval.tv_sec = interval_ns / 1000000000L; its.it_interval.tv_nsec = interval_ns % 1000000000L;
	if (timer_settime(t, flags, &its, 0) != 0) printf("TIMER note settime: %s\n", strerror(errno));
}

static timer_t signal_timer(clockid_t clock, int sig, long value) {
	struct sigevent ev;
	memset(&ev, 0, sizeof ev);
	ev.sigev_notify = SIGEV_SIGNAL;
	ev.sigev_signo = sig;
	ev.sigev_value.sival_ptr = (void *)value;
	timer_t t = 0;
	if (timer_create(clock, &ev, &t) != 0) printf("TIMER note create: %s\n", strerror(errno));
	return t;
}

static volatile int thread_hits;
static volatile int thread_other;
static pthread_t main_thread;
static volatile long thread_value;
static void on_thread(union sigval v) {
	thread_hits++;
	thread_value = (long)v.sival_ptr;
	if (!pthread_equal(pthread_self(), main_thread)) thread_other = 1;
}
static timer_t self_deleting;
static volatile int self_deleted;
static void on_thread_delete(union sigval v) {
	(void)v;
	self_deleted = timer_delete(self_deleting) == 0 ? 1 : -1;
}

int main(int argc, char **argv) {
	char buf[160];
	if (argc == 3 && strcmp(argv[1], "after-exec") == 0) {
		struct itimerspec its;
		timer_t t = (timer_t)(uintptr_t)strtoul(argv[2], 0, 10);
		return timer_gettime(t, &its) == -1 && errno == EINVAL ? 0 : 1;
	}
	main_thread = pthread_self();
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_signal;
	sa.sa_flags = SA_SIGINFO | SA_RESTART;
	sigaction(SIGUSR1, &sa, 0);

	/* 1: one shot */
	hits = 0;
	timer_t t = signal_timer(CLOCK_MONOTONIC, SIGUSR1, 1234);
	uint64_t start = now_ns(CLOCK_MONOTONIC);
	arm(t, 0, 50000000L, 0);
	WAIT_FOR(hits > 0, 2000);
	uint64_t took = (now_ns(CLOCK_MONOTONIC) - start) / 1000000;
	snprintf(buf, sizeof buf, "hits %d after %llu ms, code %d, value %ld", hits, (unsigned long long)took, last_code, last_value);
	check("one-shot fires once with SI_TIMER and its value", hits == 1 && last_code == SI_TIMER && last_value == 1234 && took >= 49 && took < 500, buf);
	sleep_ms(100);
	check("one-shot does not fire again", hits == 1, 0);

	/* 2: gettime */
	struct itimerspec its;
	arm(t, 0, 2000000000L, 0);
	timer_gettime(t, &its);
	long left = its.it_value.tv_sec * 1000 + its.it_value.tv_nsec / 1000000;
	snprintf(buf, sizeof buf, "%ld ms left", left);
	check("gettime counts down", left > 1500 && left <= 2000, buf);
	struct itimerspec old;
	struct itimerspec zero;
	memset(&zero, 0, sizeof zero);
	timer_settime(t, 0, &zero, &old);
	timer_gettime(t, &its);
	check("settime 0 disarms and returns the old value", its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0 && old.it_value.tv_sec >= 1, 0);

	/* 3: periodic */
	hits = 0;
	arm(t, 0, 10000000L, 10000000L);
	sleep_ms(200);
	arm(t, 0, 0, 0);
	int periodic = hits;
	snprintf(buf, sizeof buf, "%d signals in 200 ms at 10 ms", periodic);
	check("periodic timer", periodic >= 12 && periodic <= 22, buf);
	arm(t, 0, 1000000000L, 250000000L);
	timer_gettime(t, &its);
	check("gettime reports the interval", its.it_interval.tv_sec == 0 && its.it_interval.tv_nsec == 250000000L, 0);
	arm(t, 0, 0, 0);

	/* 4: absolute, both clocks */
	hits = 0;
	uint64_t at = now_ns(CLOCK_MONOTONIC) + 40000000ull;
	{
		struct itimerspec a; memset(&a, 0, sizeof a);
		a.it_value.tv_sec = at / 1000000000ull; a.it_value.tv_nsec = at % 1000000000ull;
		timer_settime(t, TIMER_ABSTIME, &a, 0);
	}
	WAIT_FOR(hits > 0, 2000);
	uint64_t late = now_ns(CLOCK_MONOTONIC) - at;
	snprintf(buf, sizeof buf, "hits %d, %lld ms after the time", hits, (long long)late / 1000000);
	check("absolute time on CLOCK_MONOTONIC", hits == 1 && (int64_t)late >= 0 && late < 300000000ull, buf);
	timer_delete(t);

	hits = 0;
	t = signal_timer(CLOCK_REALTIME, SIGUSR1, 7);
	uint64_t wall = now_ns(CLOCK_REALTIME) + 60000000ull;
	{
		struct itimerspec a; memset(&a, 0, sizeof a);
		a.it_value.tv_sec = wall / 1000000000ull; a.it_value.tv_nsec = wall % 1000000000ull;
		timer_settime(t, TIMER_ABSTIME, &a, 0);
	}
	WAIT_FOR(hits > 0, 3000);
	snprintf(buf, sizeof buf, "hits %d, value %ld", hits, last_value);
	check("absolute time on CLOCK_REALTIME", hits == 1 && last_value == 7, buf);
	{
		hits = 0;
		struct itimerspec a; memset(&a, 0, sizeof a);
		a.it_value.tv_sec = 1;   /* long past */
		timer_settime(t, TIMER_ABSTIME, &a, 0);
		WAIT_FOR(hits > 0, 1000);
		check("an absolute time in the past fires at once", hits == 1, 0);
	}
	timer_delete(t);

	/* 5: SIGEV_NONE */
	{
		struct sigevent ev; memset(&ev, 0, sizeof ev); ev.sigev_notify = SIGEV_NONE;
		timer_t n; int r = timer_create(CLOCK_MONOTONIC, &ev, &n);
		arm(n, 0, 300000000L, 0);
		sleep_ms(100);
		timer_gettime(n, &its);
		long l = its.it_value.tv_nsec / 1000000 + its.it_value.tv_sec * 1000;
		snprintf(buf, sizeof buf, "%ld ms left", l);
		check("SIGEV_NONE counts down without a signal", r == 0 && l > 100 && l <= 205, buf);
		timer_delete(n);
	}

	/* 6: sigwaitinfo and overruns */
	{
		sigset_t set; sigemptyset(&set); sigaddset(&set, SIGUSR2);
		sigprocmask(SIG_BLOCK, &set, 0);
		timer_t o = signal_timer(CLOCK_MONOTONIC, SIGUSR2, 99);
		arm(o, 0, 5000000L, 5000000L);
		sleep_ms(120);
		siginfo_t info;
		int s = sigwaitinfo(&set, &info);
		int over = timer_getoverrun(o);
		arm(o, 0, 0, 0);
		snprintf(buf, sizeof buf, "sig %d code %d value %ld overrun %d", s, info.si_code, (long)info.si_value.sival_ptr, over);
		check("sigwaitinfo gets SI_TIMER and the value", s == SIGUSR2 && info.si_code == SI_TIMER && (long)info.si_value.sival_ptr == 99, buf);
		check("expirations while pending count as overruns", over >= 10 && over <= 30, buf);
		timer_delete(o);
		sigprocmask(SIG_UNBLOCK, &set, 0);
	}

	/* 7: SIGEV_THREAD */
	{
		struct sigevent ev; memset(&ev, 0, sizeof ev);
		ev.sigev_notify = SIGEV_THREAD;
		ev.sigev_notify_function = on_thread;
		ev.sigev_value.sival_ptr = (void *)55;
		timer_t th; int r = timer_create(CLOCK_MONOTONIC, &ev, &th);
		arm(th, 0, 10000000L, 10000000L);
		sleep_ms(150);
		arm(th, 0, 0, 0);
		int got = thread_hits;
		snprintf(buf, sizeof buf, "create %d, %d calls in 150 ms, value %ld, other thread %d", r, got, thread_value, thread_other);
		check("SIGEV_THREAD calls the function on another thread", r == 0 && got >= 8 && got <= 18 && thread_value == 55 && thread_other, buf);
		check("deleting a SIGEV_THREAD timer", timer_delete(th) == 0, 0);
		sleep_ms(50);
		int after = thread_hits;
		sleep_ms(50);
		check("no calls after timer_delete", thread_hits == after, 0);

		memset(&ev, 0, sizeof ev);
		ev.sigev_notify = SIGEV_THREAD;
		ev.sigev_notify_function = on_thread_delete;
		timer_create(CLOCK_MONOTONIC, &ev, &self_deleting);
		arm(self_deleting, 0, 20000000L, 0);
		WAIT_FOR(self_deleted != 0, 2000);
		check("a SIGEV_THREAD function deletes its own timer", self_deleted == 1, 0);
	}

	/* 8: SIGEV_THREAD_ID to this thread */
	{
		hits = 0;
		struct sigevent ev; memset(&ev, 0, sizeof ev);
		ev.sigev_notify = SIGEV_THREAD_ID;
		ev.sigev_signo = SIGUSR1;
		ev.sigev_notify_thread_id = gettid();
		ev.sigev_value.sival_ptr = (void *)77;
		timer_t ti; int r = timer_create(CLOCK_MONOTONIC, &ev, &ti);
		arm(ti, 0, 20000000L, 0);
		WAIT_FOR(hits > 0, 2000);
		snprintf(buf, sizeof buf, "create %d hits %d value %ld", r, hits, last_value);
		check("SIGEV_THREAD_ID", r == 0 && hits == 1 && last_value == 77, buf);
		timer_delete(ti);
	}

	/* 9: errors and the limit */
	{
		timer_t gone = signal_timer(CLOCK_MONOTONIC, SIGUSR1, 0);
		timer_delete(gone);
		struct itimerspec a; memset(&a, 0, sizeof a); a.it_value.tv_sec = 1;
		check("a deleted timer is EINVAL", timer_settime(gone, 0, &a, 0) == -1 && errno == EINVAL, 0);
		struct sigevent ev; memset(&ev, 0, sizeof ev); ev.sigev_notify = SIGEV_SIGNAL; ev.sigev_signo = 0;
		timer_t bad;
		check("a bad signal is EINVAL", timer_create(CLOCK_MONOTONIC, &ev, &bad) == -1 && errno == EINVAL, 0);
		check("a bad clock is EINVAL", timer_create((clockid_t)77, 0, &bad) == -1 && errno == EINVAL, 0);
		timer_t many[40]; int n = 0;
		while (n < 40 && timer_create(CLOCK_MONOTONIC, 0, &many[n]) == 0) n++;
		int e = errno;
		snprintf(buf, sizeof buf, "%d made, then errno %d", n, e);
#ifdef __GLIBC__
		check("32 timers, then EAGAIN", n == 40, buf);   /* Linux allows thousands */
#else
		check("32 timers, then EAGAIN", n == 32 && e == EAGAIN, buf);
#endif
		for (int i = 0; i < n; i++) timer_delete(many[i]);
	}

	/* 10: fork and exec */
	{
		timer_t mine = signal_timer(CLOCK_MONOTONIC, SIGUSR1, 0);
		pid_t pid = fork();
		if (pid == 0) {
			struct itimerspec x;
			_exit(timer_gettime(mine, &x) == -1 && errno == EINVAL ? 0 : 1);
		}
		int status = 0; waitpid(pid, &status, 0);
		check("a fork child has no timers", WIFEXITED(status) && WEXITSTATUS(status) == 0, 0);
		timer_delete(mine);

		pid = fork();
		if (pid == 0) {
			timer_t k = signal_timer(CLOCK_MONOTONIC, SIGUSR1, 0);
			arm(k, 0, 5000000000L, 0);
			char id[24]; snprintf(id, sizeof id, "%lu", (unsigned long)(uintptr_t)k);
			execl(argv[0], argv[0], "after-exec", id, (char *)0);
			_exit(2);
		}
		waitpid(pid, &status, 0);
		snprintf(buf, sizeof buf, "status %d", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
		check("exec deletes the timers", WIFEXITED(status) && WEXITSTATUS(status) == 0, buf);
	}

	printf("TIMER SCORE pass=%d fail=%d\n", pass, fail);
	return fail != 0;
}
