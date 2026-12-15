/* SPDX-License-Identifier: GPL-2.0 */
/* Reset controllers: none; optional resets are absent. */
#ifndef _LKPI_WRAP_RESET_H
#define _LKPI_WRAP_RESET_H
#include <lkpi/lkpi.h>
struct reset_control;
#define devm_reset_control_get_optional_exclusive(dev, id) ((struct reset_control*)NULL)
#define devm_reset_control_get_optional_shared(dev, id) ((struct reset_control*)NULL)
#define reset_control_get_optional_exclusive(dev, id) ((struct reset_control*)NULL)
#define reset_control_assert(r) 0
#define reset_control_deassert(r) 0
#define reset_control_reset(r) 0
#define reset_control_put(r) do { (void)(r); } while (0)
#endif
