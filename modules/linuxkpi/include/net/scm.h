/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_NET_SCM_H
#define _LKPI_NET_SCM_H
#include <lkpi/lkpi.h>
struct scm_creds {
    u32 pid;
    u32 uid;
    u32 gid;
};
#endif
