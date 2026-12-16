// POSIX timers: timer_create, timer_settime, timer_gettime, timer_getoverrun,
// timer_delete (the PosixTimer syscall, 198). A process has up to kMaxTimers,
// kept by its main thread (`Process::posixTimers`, made at the first create):
// a clock, how to notify (a signal to the process, to one of its threads, or
// nothing), a deadline in uptime nanoseconds and an interval. The boot CPU's
// tick fires them (Scheduler::wakeExpiredSleepers, beside the alarm, with
// the next deadline noted so the tick looks in time). The signal carries
// SI_TIMER, the timer's id, its sigev_value and the expirations missed; while
// it is still pending, further expirations only count as overruns, as on
// Linux. mlibc builds SIGEV_THREAD on SIGEV_THREAD_ID. Timers are deleted by
// exec and are not inherited by fork (a child is a new Process).
#include <cpu/syscall/posix_timer.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/process/sched_lock.hpp>
#include <memory/heap.hpp>
#include <common/string.hpp>
#include <time/time.hpp>
#include <time/tsc_timer.hpp>

Process* signalReceiverFor(Process* target, int sig);   // signal.cpp

namespace {
constexpr int kMaxTimers = 32;
constexpr int32_t kClockRealtime = 0, kClockMonotonic = 1, kClockBoottime = 7;
constexpr int32_t kNotifySignal = 0, kNotifyNone = 1, kNotifyThreadId = 4;
constexpr uint64_t kAbsTime = 1;   // TIMER_ABSTIME
constexpr int32_t kOverrunMax = 0x7fffffff;   // DELAYTIMER_MAX
constexpr uint64_t kNsPerSec = 1000000000ULL;

enum class Op : uint64_t {
    Create = 0,      // (clock, PosixSigEvent* or 0) -> id
    SetTime = 1,     // (id, flags, PosixItimerSpec* new, PosixItimerSpec* old or 0)
    GetTime = 2,     // (id, PosixItimerSpec*)
    GetOverrun = 3,  // (id) -> overruns
    Delete = 4,      // (id)
};

// Linux's struct sigevent's head (the rest of its 64 bytes is not read).
struct PosixSigEvent {
    uint64_t value;
    int32_t signo;
    int32_t notify;
    int32_t tid;     // SIGEV_THREAD_ID
};
struct PosixTimespec { int64_t sec; int64_t nsec; };
struct PosixItimerSpec { PosixTimespec interval; PosixTimespec value; };

struct PosixTimer {
    bool used;
    int32_t clock;
    int32_t notify;
    int32_t signo;
    int32_t tid;
    uint64_t value;
    uint64_t deadlineNs;   // uptime; 0 = disarmed
    uint64_t intervalNs;
    int32_t overrun;
};
}  // namespace

struct PosixTimerSet {
    PosixTimer timers[kMaxTimers];
};

namespace {
Process* mainThreadOf(Process* p) {
    Process* main = Scheduler::get().getProcessByPID(p->getGroupPID());
    return main ? main : p;
}

bool validSpec(const PosixTimespec& t) {
    return t.sec >= 0 && t.nsec >= 0 && t.nsec < static_cast<int64_t>(kNsPerSec);
}

uint64_t toNs(const PosixTimespec& t) {
    const uint64_t sec = static_cast<uint64_t>(t.sec);
    if (sec > (UINT64_MAX - kNsPerSec) / kNsPerSec) return UINT64_MAX / 2;
    return sec * kNsPerSec + static_cast<uint64_t>(t.nsec);
}

PosixTimespec fromNs(uint64_t ns) {
    return PosixTimespec{ static_cast<int64_t>(ns / kNsPerSec), static_cast<int64_t>(ns % kNsPerSec) };
}

void currentSpec(const PosixTimer& t, uint64_t nowNs, PosixItimerSpec* out) {
    uint64_t left = 0;
    if (t.deadlineNs) left = t.deadlineNs > nowNs ? t.deadlineNs - nowNs : 1;
    out->interval = fromNs(t.intervalNs);
    out->value = fromNs(left);
}

// One expiration (plus `missed` more the tick slept through) of timer `id`.
void deliver(Process* process, PosixTimer& t, int id, uint64_t missed) {
    if (t.notify == kNotifyNone) return;
    Process* target = nullptr;
    if (t.notify == kNotifyThreadId) {
        target = Scheduler::get().getProcessByPID(static_cast<uint32_t>(t.tid));
        if (!target || target->getGroupPID() != process->getPID() ||
            target->getState() == ProcessState::Terminated) {
            return;
        }
    } else {
        target = signalReceiverFor(process, t.signo);
    }
    const int32_t extra = missed > static_cast<uint64_t>(kOverrunMax) ? kOverrunMax : static_cast<int32_t>(missed);
    SignalHandler* sh = target->getSignalHandler();
    if (sh->pending & (1ULL << t.signo)) {
        SignalInfo& queued = sh->info[t.signo];
        if (queued.code == SI_TIMER && queued.timerid == id) {
            const int64_t sum = static_cast<int64_t>(t.overrun) + 1 + extra;
            t.overrun = sum > kOverrunMax ? kOverrunMax : static_cast<int32_t>(sum);
            queued.overrun = t.overrun;
        }
        return;
    }
    t.overrun = extra;
    SignalInfo info{SI_TIMER, 0, 0, 0, 0};
    info.value = t.value;
    info.timerid = id;
    info.overrun = extra;
    target->sendSignal(t.signo, &info);
}
}  // namespace

namespace PosixTimers {

uint64_t fire(Process* process, uint64_t nowNs) {
    PosixTimerSet* set = process->posixTimers;
    if (!set) return UINT64_MAX;
    uint64_t next = UINT64_MAX;
    for (int id = 0; id < kMaxTimers; id++) {
        PosixTimer& t = set->timers[id];
        if (!t.used || !t.deadlineNs) continue;
        if (nowNs >= t.deadlineNs) {
            uint64_t missed = 0;
            if (t.intervalNs) {
                missed = (nowNs - t.deadlineNs) / t.intervalNs;
                t.deadlineNs += (missed + 1) * t.intervalNs;
            } else {
                t.deadlineNs = 0;
            }
            deliver(process, t, id, missed);
        }
        if (t.deadlineNs && t.deadlineNs < next) next = t.deadlineNs;
    }
    return next;
}

void release(Process* process) {
    PosixTimerSet* set = nullptr;
    {
        SchedLock::Guard guard;
        set = process->posixTimers;
        process->posixTimers = nullptr;
    }
    if (set) kfree(set);
}

}  // namespace PosixTimers

uint64_t Syscall::sys_posix_timer(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    Process* main = mainThreadOf(current);
    const uint64_t nowNs = time_get_uptime_ns();

    if (static_cast<Op>(op) == Op::Create) {
        const int32_t clock = static_cast<int32_t>(a);
        if (clock != kClockRealtime && clock != kClockMonotonic && clock != kClockBoottime) {
            return syscall_error(SysErrInvalid);
        }
        PosixSigEvent ev{0, 14 /* SIGALRM */, kNotifySignal, 0};
        if (b && !copyFromUser(&ev, b, sizeof(ev))) return syscall_error(SysErrFault);
        if (ev.notify != kNotifySignal && ev.notify != kNotifyNone && ev.notify != kNotifyThreadId) {
            return syscall_error(SysErrInvalid);
        }
        if (ev.notify != kNotifyNone && (ev.signo <= 0 || ev.signo >= NSIG)) return syscall_error(SysErrInvalid);
        if (ev.notify == kNotifyThreadId) {
            Process* t = Scheduler::get().getProcessByPID(static_cast<uint32_t>(ev.tid));
            if (ev.tid <= 0 || !t || t->getGroupPID() != main->getPID()) return syscall_error(SysErrInvalid);
        }
        PosixTimerSet* fresh = nullptr;
        if (!main->posixTimers) {
            fresh = static_cast<PosixTimerSet*>(kmalloc(sizeof(PosixTimerSet)));
            if (!fresh) return syscall_error(SysErrNoMemory);
            memset(fresh, 0, sizeof(PosixTimerSet));
        }
        int id = -1;
        {
            SchedLock::Guard guard;
            if (!main->posixTimers) { main->posixTimers = fresh; fresh = nullptr; }
            for (int i = 0; i < kMaxTimers; i++) {
                if (!main->posixTimers->timers[i].used) { id = i; break; }
            }
            if (id >= 0) {
                PosixTimer& t = main->posixTimers->timers[id];
                memset(&t, 0, sizeof(t));
                t.used = true;
                t.clock = clock;
                t.notify = ev.notify;
                t.signo = ev.signo;
                t.tid = ev.tid;
                // Without a sigevent, si_value is the timer's id (POSIX).
                t.value = b ? ev.value : static_cast<uint64_t>(id);
            }
        }
        if (fresh) kfree(fresh);
        return id >= 0 ? static_cast<uint64_t>(id) : syscall_error(SysErrAgain);
    }

    if (a >= static_cast<uint64_t>(kMaxTimers)) return syscall_error(SysErrInvalid);
    const int id = static_cast<int>(a);

    switch (static_cast<Op>(op)) {
    case Op::SetTime: {
        PosixItimerSpec next{};
        if (!copyFromUser(&next, c, sizeof(next))) return syscall_error(SysErrFault);
        if (!validSpec(next.value) || !validSpec(next.interval)) return syscall_error(SysErrInvalid);
        if (d && !isValidUserPointer(d, sizeof(PosixItimerSpec))) return syscall_error(SysErrFault);
        const uint64_t unixNs = time_get_unix_ns();
        PosixItimerSpec old{};
        uint64_t deadline = 0;
        {
            SchedLock::Guard guard;
            if (!main->posixTimers || !main->posixTimers->timers[id].used) return syscall_error(SysErrInvalid);
            PosixTimer& t = main->posixTimers->timers[id];
            currentSpec(t, nowNs, &old);
            const uint64_t value = toNs(next.value);
            if (value == 0) {
                t.deadlineNs = 0;
            } else if (b & kAbsTime) {
                // An absolute time on the realtime clock is wall-clock time.
                uint64_t at = value;
                if (t.clock == kClockRealtime) {
                    const uint64_t offset = unixNs > nowNs ? unixNs - nowNs : 0;
                    at = value > offset ? value - offset : 0;
                }
                t.deadlineNs = at > nowNs ? at : nowNs | 1;   // past: fires at the next tick
            } else {
                t.deadlineNs = nowNs + value;
            }
            t.intervalNs = t.deadlineNs ? toNs(next.interval) : 0;
            t.overrun = 0;
            deadline = t.deadlineNs;
        }
        if (deadline) schedNoteDeadline(deadline);
        if (d && !copyToUser(d, &old, sizeof(old))) return syscall_error(SysErrFault);
        return 0;
    }
    case Op::GetTime: {
        PosixItimerSpec now{};
        {
            SchedLock::Guard guard;
            if (!main->posixTimers || !main->posixTimers->timers[id].used) return syscall_error(SysErrInvalid);
            currentSpec(main->posixTimers->timers[id], nowNs, &now);
        }
        return copyToUser(b, &now, sizeof(now)) ? 0 : syscall_error(SysErrFault);
    }
    case Op::GetOverrun: {
        SchedLock::Guard guard;
        if (!main->posixTimers || !main->posixTimers->timers[id].used) return syscall_error(SysErrInvalid);
        return static_cast<uint64_t>(main->posixTimers->timers[id].overrun);
    }
    case Op::Delete: {
        SchedLock::Guard guard;
        if (!main->posixTimers || !main->posixTimers->timers[id].used) return syscall_error(SysErrInvalid);
        main->posixTimers->timers[id].used = false;
        main->posixTimers->timers[id].deadlineNs = 0;
        return 0;
    }
    default:
        return syscall_error(SysErrInvalid);
    }
}
