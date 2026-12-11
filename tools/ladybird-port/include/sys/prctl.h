/* prctl(2) (libc): the requests that only name or mark a process succeed and
 * change nothing, the others fail with EINVAL. */
#ifndef _INSTANTOS_SYS_PRCTL_H
#define _INSTANTOS_SYS_PRCTL_H
#define PR_SET_PDEATHSIG 1
#define PR_GET_DUMPABLE 3
#define PR_SET_DUMPABLE 4
#define PR_SET_NAME 15
#define PR_GET_NAME 16
#define PR_SET_TIMERSLACK 29
#define PR_GET_TIMERSLACK 30
#define PR_SET_NO_NEW_PRIVS 38
#define PR_SET_THP_DISABLE 41
#define PR_GET_THP_DISABLE 42
#define PR_SET_VMA 0x53564d41
#define PR_SET_VMA_ANON_NAME 0
#ifdef __cplusplus
extern "C" {
#endif
int prctl(int __option, ...);
#ifdef __cplusplus
}
#endif
#endif
