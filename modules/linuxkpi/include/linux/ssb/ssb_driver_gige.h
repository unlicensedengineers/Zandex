/* SPDX-License-Identifier: GPL-2.0 */
/* The gigabit core of Broadcom's Silicon Sonics Backplane (BCM47xx routers),
 * which tg3 also drives: there is none on a PC. */
#ifndef _LKPI_WRAP_SSB_DRIVER_GIGE_H
#define _LKPI_WRAP_SSB_DRIVER_GIGE_H
#include <lkpi/lkpi.h>
#define pdev_is_ssb_gige_core(pdev) false
#define ssb_gige_must_flush_posted_writes(pdev) false
#define ssb_gige_one_dma_at_once(pdev) false
#define ssb_gige_have_roboswitch(pdev) false
#define ssb_gige_is_rgmii(pdev) false
#define ssb_gige_get_macaddr(pdev, mac) (-ENODEV)
#define ssb_gige_get_phyaddr(pdev) (-ENODEV)
#endif
