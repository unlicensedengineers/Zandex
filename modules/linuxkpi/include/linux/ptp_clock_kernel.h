/* SPDX-License-Identifier: GPL-2.0 */
/* PTP hardware clocks (/dev/ptpN): Zandex has no PTP clock class, so this is
 * Linux's header as it is with CONFIG_PTP_1588_CLOCK off: drivers fill a
 * ptp_clock_info, ptp_clock_register gives NULL (no clock, not an error) and
 * the driver goes on without exposing its clock. The types follow
 * include/linux/ptp_clock_kernel.h. */
#ifndef _LKPI_WRAP_PTP_CLOCK_KERNEL_H
#define _LKPI_WRAP_PTP_CLOCK_KERNEL_H
#include <lkpi/lkpi.h>
#include <linux/ptp_clock.h>

struct ptp_clock_request {
    enum { PTP_CLK_REQ_EXTTS, PTP_CLK_REQ_PEROUT, PTP_CLK_REQ_PPS } type;
    union {
        struct ptp_extts_request extts;
        struct ptp_perout_request perout;
    };
};

/* events a clock reports (PPS, external timestamps): to no one */
enum ptp_clock_events { PTP_CLOCK_ALARM, PTP_CLOCK_EXTTS, PTP_CLOCK_EXTOFF, PTP_CLOCK_PPS, PTP_CLOCK_PPSUSR };
struct ptp_clock_event {
    int type;
    int index;
    union { u64 timestamp; s64 offset; struct pps_event_time* pps_times; };
};
struct ptp_clock;
#define ptp_clock_event(clock, event) do { (void)(clock); (void)(event); } while (0)
struct system_device_crosststamp;
struct ptp_system_timestamp {
    struct timespec64 pre_ts;
    struct timespec64 post_ts;
    clockid_t clockid;
};

struct ptp_clock_info {
    struct module* owner;
    char name[32];
    s32 max_adj;
    int n_alarm, n_ext_ts, n_per_out, n_pins, pps;
    struct ptp_pin_desc* pin_config;
    int (*adjfine)(struct ptp_clock_info* ptp, long scaled_ppm);
    int (*adjphase)(struct ptp_clock_info* ptp, s32 phase);
    s32 (*getmaxphase)(struct ptp_clock_info* ptp);
    int (*adjtime)(struct ptp_clock_info* ptp, s64 delta);
    int (*gettime64)(struct ptp_clock_info* ptp, struct timespec64* ts);
    int (*gettimex64)(struct ptp_clock_info* ptp, struct timespec64* ts, struct ptp_system_timestamp* sts);
    int (*getcrosststamp)(struct ptp_clock_info* ptp, struct system_device_crosststamp* cts);
    int (*settime64)(struct ptp_clock_info* p, const struct timespec64* ts);
    int (*getcycles64)(struct ptp_clock_info* ptp, struct timespec64* ts);
    int (*getcyclesx64)(struct ptp_clock_info* ptp, struct timespec64* ts, struct ptp_system_timestamp* sts);
    int (*getcrosscycles)(struct ptp_clock_info* ptp, struct system_device_crosststamp* cts);
    int (*enable)(struct ptp_clock_info* ptp, struct ptp_clock_request* request, int on);
    int (*verify)(struct ptp_clock_info* ptp, unsigned int pin, enum ptp_pin_function func, unsigned int chan);
    long (*do_aux_work)(struct ptp_clock_info* ptp);
};

struct ptp_clock;

static inline struct ptp_clock* ptp_clock_register(struct ptp_clock_info* info, struct device* parent) {
    (void)info; (void)parent; return NULL;
}
static inline int ptp_clock_unregister(struct ptp_clock* ptp) { (void)ptp; return 0; }
static inline int ptp_clock_index(struct ptp_clock* ptp) { (void)ptp; return -1; }
static inline int ptp_schedule_worker(struct ptp_clock* ptp, unsigned long delay) { (void)ptp; (void)delay; return -EOPNOTSUPP; }
static inline void ptp_cancel_worker_sync(struct ptp_clock* ptp) { (void)ptp; }
static inline int ptp_find_pin(struct ptp_clock* ptp, enum ptp_pin_function func, unsigned int chan) {
    (void)ptp; (void)func; (void)chan; return -1;
}

static inline long scaled_ppm_to_ppb(long ppm) {
    s64 ppb = 1 + ppm;
    ppb *= 125;
    ppb >>= 13;
    return (long)ppb;
}
static inline bool diff_by_scaled_ppm(u64 base, long scaled_ppm, u64* diff) {
    bool negative = false;
    if (scaled_ppm < 0) { negative = true; scaled_ppm = -scaled_ppm; }
    *diff = mul_u64_u64_div_u64(base, (u64)scaled_ppm, 1000000ULL << 16);
    return negative;
}
static inline u64 adjust_by_scaled_ppm(u64 base, long scaled_ppm) {
    bool negative = false;
    if (scaled_ppm < 0) { negative = true; scaled_ppm = -scaled_ppm; }
    u64 diff = mul_u64_u64_div_u64(base, (u64)scaled_ppm, 1000000ULL << 16);
    return negative ? base - diff : base + diff;
}
static inline s64 scaled_ppm_to_ppb_s64(long ppm) { return scaled_ppm_to_ppb(ppm); }

static inline void ptp_read_system_prets(struct ptp_system_timestamp* sts) {
    if (sts) ktime_get_real_ts64(&sts->pre_ts);
}
static inline void ptp_read_system_postts(struct ptp_system_timestamp* sts) {
    if (sts) ktime_get_real_ts64(&sts->post_ts);
}
#endif
