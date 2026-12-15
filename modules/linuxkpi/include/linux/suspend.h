/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_SUSPEND_H
#define _LKPI_WRAP_SUSPEND_H
#include <lkpi/lkpi.h>
/* nothing suspends: notifiers are kept by no one and never called */
#define PM_HIBERNATION_PREPARE 0x0001
#define PM_POST_HIBERNATION 0x0002
#define PM_SUSPEND_PREPARE 0x0003
#define PM_POST_SUSPEND 0x0004
#define PM_RESTORE_PREPARE 0x0005
#define PM_POST_RESTORE 0x0006
#define register_pm_notifier(nb) ((void)(nb), 0)
#define unregister_pm_notifier(nb) ((void)(nb), 0)
#endif
