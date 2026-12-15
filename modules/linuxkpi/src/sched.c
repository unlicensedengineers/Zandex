// SPDX-License-Identifier: GPL-2.0
/*
 * Time and deferred execution: jiffies, delays, timers, hrtimers, work queues,
 * tasklets, completions and NAPI polling, all run by lkpi_pump(): from the
 * kernel's tick (IdrvKernelApi.tickRegister, about once a millisecond, under
 * the big kernel lock) and from every wait a driver makes (msleep,
 * wait_for_completion, flush_work), since nothing here may block.
 */
#include <lkpi/lkpi.h>
#include <idrv/idrv.h>

volatile unsigned long jiffies;

unsigned long lkpi_jiffies(void) {
    return jiffies = (unsigned long)(lkpi_api->uptimeNs() / 1000000);
}

u64 ktime_get_ns(void) {
    u64 now = lkpi_api->uptimeNs();
    jiffies = (unsigned long)(now / 1000000);
    return now;
}

void lkpi_cpu_relax(void) {
    __asm__ __volatile__("pause" ::: "memory");
    lkpi_jiffies();
}

void udelay(unsigned long usecs) { lkpi_api->delayUs(usecs); lkpi_jiffies(); }
void ndelay(unsigned long nsecs) { lkpi_api->delayUs((nsecs + 999) / 1000); lkpi_jiffies(); }
void mdelay(unsigned long msecs) { lkpi_api->delayUs(msecs * 1000); lkpi_jiffies(); }

/* A wait that lets the layer's own deferred work make progress. */
static void lkpi_sleep_us(u64 usecs) {
    u64 end = ktime_get_ns() + usecs * 1000;
    while (ktime_get_ns() < end) {
        lkpi_pump();
        u64 now = ktime_get_ns();
        u64 left = now < end ? (end - now) / 1000 : 0;
        udelay(left > 200 ? 200 : left);
    }
}

void msleep(unsigned int msecs) { lkpi_sleep_us((u64)msecs * 1000); }
unsigned long msleep_interruptible(unsigned int msecs) { msleep(msecs); return 0; }
void usleep_range(unsigned long min, unsigned long max) { (void)max; lkpi_sleep_us(min); }

long schedule_timeout(long timeout) {
    if (timeout > 0 && timeout < MAX_JIFFY_OFFSET) lkpi_sleep_us((u64)timeout * 1000);
    else lkpi_pump();
    return 0;
}

/* ---- timers ------------------------------------------------------------------- */
static LIST_HEAD(lkpi_timers);
static LIST_HEAD(lkpi_hrtimers);

void timer_setup(struct timer_list* timer, void (*fn)(struct timer_list*), unsigned int flags) {
    INIT_LIST_HEAD(&timer->entry);
    timer->function = fn;
    timer->flags = flags;
    timer->pending = false;
    timer->expires = 0;
}

int mod_timer(struct timer_list* timer, unsigned long expires) {
    int was = timer->pending;
    if (was) list_del(&timer->entry);
    timer->expires = expires;
    timer->pending = true;
    list_add_tail(&timer->entry, &lkpi_timers);
    return was;
}

void add_timer(struct timer_list* timer) { mod_timer(timer, timer->expires); }

int del_timer(struct timer_list* timer) {
    if (!timer->pending) return 0;
    list_del(&timer->entry);
    INIT_LIST_HEAD(&timer->entry);
    timer->pending = false;
    return 1;
}

static bool run_timers(void) {
    bool ran = false;
    unsigned long now = jiffies;
    struct timer_list *t, *n;
restart:
    list_for_each_entry_safe(t, n, &lkpi_timers, entry) {
        if (time_after_eq(now, t->expires)) {
            list_del(&t->entry);
            INIT_LIST_HEAD(&t->entry);
            t->pending = false;
            t->function(t);
            ran = true;
            goto restart;   /* the callback may have changed the list */
        }
    }
    return ran;
}

void hrtimer_init(struct hrtimer* t, int clock, enum hrtimer_mode mode) {
    (void)clock; (void)mode;
    INIT_LIST_HEAD(&t->entry);
    t->pending = false;
    t->function = NULL;
}

void hrtimer_setup(struct hrtimer* t, enum hrtimer_restart (*fn)(struct hrtimer*), int clock, enum hrtimer_mode mode) {
    hrtimer_init(t, clock, mode);
    t->function = fn;
}

void hrtimer_start(struct hrtimer* t, ktime_t time, enum hrtimer_mode mode) {
    if (t->pending) list_del(&t->entry);
    t->expires = (mode & HRTIMER_MODE_REL) ? ktime_get() + time : time;
    t->pending = true;
    list_add_tail(&t->entry, &lkpi_hrtimers);
}

int hrtimer_cancel(struct hrtimer* t) {
    if (!t->pending) return 0;
    list_del(&t->entry);
    INIT_LIST_HEAD(&t->entry);
    t->pending = false;
    return 1;
}

u64 hrtimer_forward(struct hrtimer* t, ktime_t now, ktime_t interval) {
    u64 overruns = 0;
    if (interval <= 0) return 0;
    while (t->expires <= now) { t->expires += interval; overruns++; }
    return overruns;
}

u64 hrtimer_forward_now(struct hrtimer* t, ktime_t interval) { return hrtimer_forward(t, ktime_get(), interval); }

static bool run_hrtimers(void) {
    bool ran = false;
    struct hrtimer *t, *n;
restart:
    list_for_each_entry_safe(t, n, &lkpi_hrtimers, entry) {
        if (ktime_get() >= t->expires) {
            list_del(&t->entry);
            INIT_LIST_HEAD(&t->entry);
            t->pending = false;
            if (t->function && t->function(t) == HRTIMER_RESTART && !t->pending) {
                t->pending = true;
                list_add_tail(&t->entry, &lkpi_hrtimers);
            }
            ran = true;
            goto restart;
        }
    }
    return ran;
}

/* ---- work ----------------------------------------------------------------------- */
static LIST_HEAD(lkpi_work);
static struct workqueue_struct lkpi_system_wq = { "events", 0 };
struct workqueue_struct* system_wq = &lkpi_system_wq;
struct workqueue_struct* system_highpri_wq = &lkpi_system_wq;
struct workqueue_struct* system_long_wq = &lkpi_system_wq;
struct workqueue_struct* system_unbound_wq = &lkpi_system_wq;
struct workqueue_struct* system_freezable_wq = &lkpi_system_wq;
struct workqueue_struct* system_power_efficient_wq = &lkpi_system_wq;
struct workqueue_struct* system_freezable_power_efficient_wq = &lkpi_system_wq;
struct workqueue_struct* system_bh_wq = &lkpi_system_wq;

void lkpi_init_work(struct work_struct* w, work_func_t fn) {
    INIT_LIST_HEAD(&w->entry);
    w->func = fn;
    w->pending = false;
    w->running = false;
    w->data = 0;
}

static void delayed_work_timer(struct timer_list* t) {
    struct delayed_work* dw = container_of(t, struct delayed_work, timer);
    queue_work(dw->wq ? dw->wq : system_wq, &dw->work);
}

void lkpi_init_delayed_work(struct delayed_work* w, work_func_t fn) {
    lkpi_init_work(&w->work, fn);
    timer_setup(&w->timer, delayed_work_timer, 0);
    w->wq = NULL;
}

struct workqueue_struct* alloc_workqueue(const char* fmt, unsigned int flags, int max_active, ...) {
    (void)max_active;
    struct workqueue_struct* wq = (struct workqueue_struct*)kzalloc(sizeof(*wq), GFP_KERNEL);
    if (wq) {
        va_list a;
        va_start(a, max_active);
        vsnprintf(wq->name, sizeof(wq->name), fmt, a);
        va_end(a);
        wq->flags = (int)flags;
    }
    return wq;
}

void destroy_workqueue(struct workqueue_struct* wq) {
    flush_workqueue(wq);
    if (wq != &lkpi_system_wq) kfree(wq);
}

bool queue_work(struct workqueue_struct* wq, struct work_struct* work) {
    (void)wq;
    if (work->pending) return false;
    work->pending = true;
    list_add_tail(&work->entry, &lkpi_work);
    return true;
}

bool queue_delayed_work(struct workqueue_struct* wq, struct delayed_work* dwork, unsigned long delay) {
    if (dwork->work.pending || dwork->timer.pending) return false;
    /* DECLARE_DELAYED_WORK fills in only the work: give its timer the
     * callback here (cfg80211's reg_check_chans fired through a null one). */
    dwork->timer.function = delayed_work_timer;
    dwork->wq = wq;
    if (delay == 0) return queue_work(wq, &dwork->work);
    mod_timer(&dwork->timer, jiffies + delay);
    return true;
}

bool mod_delayed_work(struct workqueue_struct* wq, struct delayed_work* dwork, unsigned long delay) {
    bool was = cancel_delayed_work(dwork);
    dwork->timer.function = delayed_work_timer;
    dwork->wq = wq;
    if (delay == 0) queue_work(wq, &dwork->work);
    else mod_timer(&dwork->timer, jiffies + delay);
    return was;
}

bool cancel_work(struct work_struct* work) {
    if (!work->pending) return false;
    list_del(&work->entry);
    INIT_LIST_HEAD(&work->entry);
    work->pending = false;
    return true;
}

/* A running item cannot be waited for (nothing runs concurrently with the
 * caller but the caller itself), so "sync" only cancels. */
bool cancel_work_sync(struct work_struct* work) { return cancel_work(work); }

bool cancel_delayed_work(struct delayed_work* dwork) {
    bool t = del_timer(&dwork->timer);
    bool w = cancel_work(&dwork->work);
    return t || w;
}

bool cancel_delayed_work_sync(struct delayed_work* dwork) { return cancel_delayed_work(dwork); }

/* Items being run now (nested when one sleeps): never started twice at once. */
static struct work_struct* lkpi_running[8];
static int lkpi_nrunning;

static bool work_is_running(const struct work_struct* w) {
    for (int i = 0; i < lkpi_nrunning; ++i) {
        if (lkpi_running[i] == w) return true;
    }
    return false;
}

static void run_one_work(struct work_struct* w) {
    list_del(&w->entry);
    INIT_LIST_HEAD(&w->entry);
    w->pending = false;
    lkpi_running[lkpi_nrunning++] = w;
    w->func(w);   /* may free w */
    lkpi_nrunning--;
}

static bool run_work(void) {
    bool ran = false;
    while (lkpi_nrunning < (int)ARRAY_SIZE(lkpi_running)) {
        struct work_struct *w = NULL, *it;
        list_for_each_entry(it, &lkpi_work, entry) {
            if (!work_is_running(it)) { w = it; break; }
        }
        if (!w) break;
        run_one_work(w);
        ran = true;
    }
    return ran;
}

bool flush_work(struct work_struct* work) {
    bool was = work->pending;
    if (work->pending && !work_is_running(work) && lkpi_nrunning < (int)ARRAY_SIZE(lkpi_running)) {
        run_one_work(work);
    }
    return was;
}

bool flush_delayed_work(struct delayed_work* dwork) {
    if (del_timer(&dwork->timer)) queue_work(dwork->wq ? dwork->wq : system_wq, &dwork->work);
    return flush_work(&dwork->work);
}

void flush_workqueue(struct workqueue_struct* wq) {
    (void)wq;
    run_work();
}

/* ---- tasklets --------------------------------------------------------------------- */
static void tasklet_work(struct work_struct* w) {
    struct tasklet_struct* t = container_of(w, struct tasklet_struct, work);
    if (atomic_read(&t->count)) {
        queue_work(system_wq, w);   /* disabled: try again later */
        return;
    }
    if (t->use_callback) t->callback(t);
    else t->func(t->data);
}

void tasklet_init(struct tasklet_struct* t, void (*func)(unsigned long), unsigned long data) {
    memset(t, 0, sizeof(*t));
    t->func = func;
    t->data = data;
    lkpi_init_work(&t->work, tasklet_work);
}

void tasklet_setup(struct tasklet_struct* t, void (*callback)(struct tasklet_struct*)) {
    memset(t, 0, sizeof(*t));
    t->use_callback = true;
    t->callback = callback;
    lkpi_init_work(&t->work, tasklet_work);
}

void tasklet_schedule(struct tasklet_struct* t) { queue_work(system_wq, &t->work); }
void tasklet_kill(struct tasklet_struct* t) { cancel_work(&t->work); }

/* ---- completions ---------------------------------------------------------------------- */
void complete(struct completion* x) { x->done++; }
void complete_all(struct completion* x) { x->done = UINT_MAX / 2; }

void wait_for_completion(struct completion* x) {
    while (!x->done) {
        lkpi_pump();
        udelay(50);
    }
    if (x->done < UINT_MAX / 2) x->done--;
}

unsigned long wait_for_completion_timeout(struct completion* x, unsigned long timeout) {
    unsigned long end = jiffies + timeout;
    while (!x->done) {
        if (time_after(jiffies, end)) return 0;
        lkpi_pump();
        udelay(50);
    }
    if (x->done < UINT_MAX / 2) x->done--;
    long left = (long)(end - jiffies);
    return left > 0 ? (unsigned long)left : 1;
}

bool lkpi_wait_until(bool (*cond)(void* arg), void* arg, unsigned long timeout_jiffies) {
    unsigned long end = jiffies + timeout_jiffies;
    while (!cond(arg)) {
        if (time_after(jiffies, end)) return false;
        lkpi_pump();
        udelay(50);
    }
    return true;
}

/* ---- the pump --------------------------------------------------------------------------- */
bool lkpi_run_napi(void);   /* net.c */
bool lkpi_run_tx_backlog(void);
static int lkpi_pump_depth;
/* The USB core's completions (src/usb/core.c), in modules that have it. */
bool (*lkpi_usb_poll_hook)(void);

void lkpi_pump(void) {
    lkpi_jiffies();
    /* Nested pumps (a work item that sleeps) run timers and other work, but a
     * deep nest means a driver waits on itself: stop there. */
    if (lkpi_pump_depth >= 4) return;
    lkpi_pump_depth++;
    for (int round = 0; round < 8; ++round) {
        bool ran = run_hrtimers();
        ran |= run_timers();
        ran |= run_work();
        ran |= lkpi_run_napi();
        ran |= lkpi_run_tx_backlog();
        if (lkpi_usb_poll_hook) ran |= lkpi_usb_poll_hook();
        if (!ran) break;
    }
    lkpi_pump_depth--;
}

/* ---- RCU ------------------------------------------------------------------------------ */
static struct callback_head* lkpi_rcu_head;
static struct callback_head** lkpi_rcu_tail = &lkpi_rcu_head;

void call_rcu(struct callback_head* head, void (*func)(struct callback_head*)) {
    head->func = func;
    head->next = NULL;
    *lkpi_rcu_tail = head;
    lkpi_rcu_tail = &head->next;
}

/* kfree_rcu's entries carry the head's offset in the object, tagged odd. */
void lkpi_kfree_rcu(struct callback_head* head, unsigned long offset) {
    if (!head) return;
    call_rcu(head, (void (*)(struct callback_head*))((offset << 1) | 1));
}

void lkpi_rcu_run(void) {
    /* Callbacks queued while these run wait for the next round. */
    while (lkpi_rcu_head) {
        struct callback_head* list = lkpi_rcu_head;
        lkpi_rcu_head = NULL;
        lkpi_rcu_tail = &lkpi_rcu_head;
        while (list) {
            struct callback_head* next = list->next;
            unsigned long f = (unsigned long)list->func;
            if (f & 1) kfree((char*)list - (f >> 1));
            else list->func(list);
            list = next;
        }
    }
}

void lkpi_tick(void* context) {
    (void)context;
    if (lkpi_in_irq) return;
    lkpi_rcu_run();
    lkpi_pump();
    lkpi_rcu_run();
}

void rtnl_lock(void) { }
void rtnl_unlock(void) { }
