/* SPDX-License-Identifier: GPL-2.0 */
/* Power over Ethernet controllers: none. */
#ifndef _LKPI_WRAP_PSE_H
#define _LKPI_WRAP_PSE_H
#include <lkpi/lkpi.h>
struct pse_control;
static inline void pse_control_put(struct pse_control* psec) { (void)psec; }
#endif
