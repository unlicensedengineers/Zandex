/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_CRASH_DUMP_H
#define _LKPI_WRAP_CRASH_DUMP_H
#include <lkpi/lkpi.h>
/* never a kdump kernel */
#define is_kdump_kernel() false
#endif
