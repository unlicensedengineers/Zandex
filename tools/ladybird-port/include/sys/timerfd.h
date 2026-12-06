/* Linux's timer descriptors. InstantOS has none yet: timerfd_create fails
   with ENOSYS (libc), from which callers fall back or report. */
#ifndef _SYS_TIMERFD_H
#define _SYS_TIMERFD_H
#include <time.h>
#define TFD_NONBLOCK 04000
#define TFD_CLOEXEC 02000000
#define TFD_TIMER_ABSTIME 1
#define TFD_TIMER_CANCEL_ON_SET 2
#ifdef __cplusplus
extern "C" {
#endif
int timerfd_create(int __clockid, int __flags);
int timerfd_settime(int __fd, int __flags, const struct itimerspec *__new, struct itimerspec *__old);
int timerfd_gettime(int __fd, struct itimerspec *__value);
#ifdef __cplusplus
}
#endif
#endif
