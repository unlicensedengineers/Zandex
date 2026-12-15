/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_CLOCKSOURCE_H
#define _LKPI_WRAP_CLOCKSOURCE_H
#include <lkpi/lkpi.h>
#define CLOCKSOURCE_MASK(bits) GENMASK_ULL((bits) - 1, 0)
#endif
