#pragma once

// The Intel Gen12 (Xe-LP: Tiger Lake, Rocket Lake, Alder Lake, Raptor Lake)
// integrated GPU's pure logic: no hardware access, so the host fixtures
// (tools/i915-fixtures) compile it as is. Everything is taken from Linux's
// i915 (MIT); each block names the file and function it follows. The driver
// (intel_gen9*.cpp, which branches on IntelGen9Driver::isGen12()) applies it.
//
// Gen12 differs from Gen9 in: the PCI ids; forcewake domains (one per media
// engine); the interrupt tree (GEN11 master, banks read through an identity
// register); engine reset bits; execlist submission through the ELSQ and a
// 12-entry context status buffer in the status page; the context image
// layout and its two workaround-batch pages; MI_LRI's CS_MMIO addressing;
// the flushes (AUX table invalidation, pre-parser control); global MOCS;
// the workaround lists; the DSS/EU fuses; the timestamp clock; RPSTAT1; the
// private PAT; and the 64-bit BDSM. Gen12 has no null render state
// (intel_renderstate.c's render_state_get_rodata stops at Gen9).

#include <stddef.h>
#include <stdint.h>
#include <graphics/intel_gen9_logic.hpp>
#include <graphics/intel_gen9_render_logic.hpp>

namespace intel_gen9 {

// Devices (include/drm/intel/pciids.h, i915_pci.c) ---------------------------

enum class Gen12Platform : uint8_t {
    TigerLake,
    RocketLake,
    AlderLakeS,     // also Raptor Lake-S (a subplatform of ADL-S in i915)
    AlderLakeP,     // also Alder Lake-N, Raptor Lake-P and -U (subplatforms of ADL-P)
};

enum class Gen12Sub : uint8_t { None, TigerLakeUY, RaptorLakeS, AlderLakeN, RaptorLakeP, RaptorLakeU };

struct Gen12DeviceInfo {
    uint16_t deviceId;
    Gen12Platform platform;
    Gen12Sub sub;
    const char* name;
};

inline constexpr Gen12DeviceInfo kGen12Devices[] = {
    // INTEL_TGL_GT1_IDS
    {0x9A60, Gen12Platform::TigerLake, Gen12Sub::None, "Tiger Lake GT1 (UHD Graphics)"},
    {0x9A68, Gen12Platform::TigerLake, Gen12Sub::None, "Tiger Lake GT1 (UHD Graphics)"},
    {0x9A70, Gen12Platform::TigerLake, Gen12Sub::None, "Tiger Lake GT1 (UHD Graphics)"},
    // INTEL_TGL_GT2_IDS (the UY subplatform)
    {0x9A40, Gen12Platform::TigerLake, Gen12Sub::TigerLakeUY, "Tiger Lake GT2 (Iris Xe)"},
    {0x9A49, Gen12Platform::TigerLake, Gen12Sub::TigerLakeUY, "Tiger Lake GT2 (Iris Xe)"},
    {0x9A59, Gen12Platform::TigerLake, Gen12Sub::TigerLakeUY, "Tiger Lake GT2 (Iris Xe)"},
    {0x9A78, Gen12Platform::TigerLake, Gen12Sub::TigerLakeUY, "Tiger Lake GT2 (UHD Graphics)"},
    {0x9AC0, Gen12Platform::TigerLake, Gen12Sub::TigerLakeUY, "Tiger Lake GT2 (UHD Graphics)"},
    {0x9AC9, Gen12Platform::TigerLake, Gen12Sub::TigerLakeUY, "Tiger Lake GT2 (UHD Graphics)"},
    {0x9AD9, Gen12Platform::TigerLake, Gen12Sub::TigerLakeUY, "Tiger Lake GT2 (UHD Graphics)"},
    {0x9AF8, Gen12Platform::TigerLake, Gen12Sub::TigerLakeUY, "Tiger Lake GT2 (UHD Graphics)"},
    // INTEL_RKL_IDS
    {0x4C80, Gen12Platform::RocketLake, Gen12Sub::None, "Rocket Lake (UHD Graphics 750)"},
    {0x4C8A, Gen12Platform::RocketLake, Gen12Sub::None, "Rocket Lake (UHD Graphics 750)"},
    {0x4C8B, Gen12Platform::RocketLake, Gen12Sub::None, "Rocket Lake (UHD Graphics 730)"},
    {0x4C8C, Gen12Platform::RocketLake, Gen12Sub::None, "Rocket Lake (UHD Graphics)"},
    {0x4C90, Gen12Platform::RocketLake, Gen12Sub::None, "Rocket Lake (UHD Graphics P750)"},
    {0x4C9A, Gen12Platform::RocketLake, Gen12Sub::None, "Rocket Lake (UHD Graphics)"},
    // INTEL_ADLS_IDS
    {0x4680, Gen12Platform::AlderLakeS, Gen12Sub::None, "Alder Lake-S (UHD Graphics 770)"},
    {0x4682, Gen12Platform::AlderLakeS, Gen12Sub::None, "Alder Lake-S (UHD Graphics)"},
    {0x4688, Gen12Platform::AlderLakeS, Gen12Sub::None, "Alder Lake-S (UHD Graphics)"},
    {0x468A, Gen12Platform::AlderLakeS, Gen12Sub::None, "Alder Lake-S (UHD Graphics)"},
    {0x468B, Gen12Platform::AlderLakeS, Gen12Sub::None, "Alder Lake-S (UHD Graphics)"},
    {0x4690, Gen12Platform::AlderLakeS, Gen12Sub::None, "Alder Lake-S (UHD Graphics 770)"},
    {0x4692, Gen12Platform::AlderLakeS, Gen12Sub::None, "Alder Lake-S (UHD Graphics 730)"},
    {0x4693, Gen12Platform::AlderLakeS, Gen12Sub::None, "Alder Lake-S (UHD Graphics 710)"},
    // INTEL_RPLS_IDS (adl_s_info)
    {0xA780, Gen12Platform::AlderLakeS, Gen12Sub::RaptorLakeS, "Raptor Lake-S (UHD Graphics 770)"},
    {0xA781, Gen12Platform::AlderLakeS, Gen12Sub::RaptorLakeS, "Raptor Lake-S (UHD Graphics)"},
    {0xA782, Gen12Platform::AlderLakeS, Gen12Sub::RaptorLakeS, "Raptor Lake-S (UHD Graphics)"},
    {0xA783, Gen12Platform::AlderLakeS, Gen12Sub::RaptorLakeS, "Raptor Lake-S (UHD Graphics)"},
    {0xA788, Gen12Platform::AlderLakeS, Gen12Sub::RaptorLakeS, "Raptor Lake-S (UHD Graphics)"},
    {0xA789, Gen12Platform::AlderLakeS, Gen12Sub::RaptorLakeS, "Raptor Lake-S (UHD Graphics)"},
    {0xA78A, Gen12Platform::AlderLakeS, Gen12Sub::RaptorLakeS, "Raptor Lake-S (UHD Graphics)"},
    {0xA78B, Gen12Platform::AlderLakeS, Gen12Sub::RaptorLakeS, "Raptor Lake-S (UHD Graphics)"},
    // INTEL_ADLP_IDS
    {0x46A0, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46A1, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46A2, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46A3, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (UHD Graphics)"},
    {0x46A6, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46A8, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46AA, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x462A, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x4626, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x4628, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (UHD Graphics)"},
    {0x46B0, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46B1, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46B2, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (UHD Graphics)"},
    {0x46B3, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (UHD Graphics)"},
    {0x46C0, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46C1, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (Iris Xe)"},
    {0x46C2, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (UHD Graphics)"},
    {0x46C3, Gen12Platform::AlderLakeP, Gen12Sub::None, "Alder Lake-P (UHD Graphics)"},
    // INTEL_ADLN_IDS (adl_p_info)
    {0x46D0, Gen12Platform::AlderLakeP, Gen12Sub::AlderLakeN, "Alder Lake-N (UHD Graphics)"},
    {0x46D1, Gen12Platform::AlderLakeP, Gen12Sub::AlderLakeN, "Alder Lake-N (UHD Graphics)"},
    {0x46D2, Gen12Platform::AlderLakeP, Gen12Sub::AlderLakeN, "Alder Lake-N (UHD Graphics)"},
    {0x46D3, Gen12Platform::AlderLakeP, Gen12Sub::AlderLakeN, "Alder Lake-N (UHD Graphics)"},
    {0x46D4, Gen12Platform::AlderLakeP, Gen12Sub::AlderLakeN, "Alder Lake-N (UHD Graphics)"},
    // INTEL_RPLU_IDS (adl_p_info)
    {0xA721, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeU, "Raptor Lake-U (Iris Xe)"},
    {0xA7A1, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeU, "Raptor Lake-U (Iris Xe)"},
    {0xA7A9, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeU, "Raptor Lake-U (Iris Xe)"},
    {0xA7AC, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeU, "Raptor Lake-U (UHD Graphics)"},
    {0xA7AD, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeU, "Raptor Lake-U (UHD Graphics)"},
    // INTEL_RPLP_IDS (adl_p_info)
    {0xA720, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeP, "Raptor Lake-P (Iris Xe)"},
    {0xA7A0, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeP, "Raptor Lake-P (Iris Xe)"},
    {0xA7A8, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeP, "Raptor Lake-P (UHD Graphics)"},
    {0xA7AA, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeP, "Raptor Lake-P (UHD Graphics)"},
    {0xA7AB, Gen12Platform::AlderLakeP, Gen12Sub::RaptorLakeP, "Raptor Lake-P (UHD Graphics)"},
};

inline const Gen12DeviceInfo* lookupGen12Device(uint16_t vendorId, uint16_t deviceId) {
    if (vendorId != INTEL_VENDOR_ID) {
        return nullptr;
    }
    for (const Gen12DeviceInfo& dev : kGen12Devices) {
        if (dev.deviceId == deviceId) {
            return &dev;
        }
    }
    return nullptr;
}

inline const char* gen12PlatformName(Gen12Platform p) {
    switch (p) {
    case Gen12Platform::TigerLake: return "Tiger Lake";
    case Gen12Platform::RocketLake: return "Rocket Lake";
    case Gen12Platform::AlderLakeS: return "Alder Lake-S";
    case Gen12Platform::AlderLakeP: return "Alder Lake-P";
    }
    return "?";
}

// Engines in the device info's platform_engine_mask (our own bit numbers).
constexpr uint32_t GEN12_HAS_RCS0 = 1u << 0;
constexpr uint32_t GEN12_HAS_BCS0 = 1u << 1;
constexpr uint32_t GEN12_HAS_VCS0 = 1u << 2;
constexpr uint32_t GEN12_HAS_VCS2 = 1u << 3;
constexpr uint32_t GEN12_HAS_VECS0 = 1u << 4;

// tgl_info, adl_s_info, adl_p_info: RCS0 BCS0 VECS0 VCS0 VCS2; rkl_info has no VCS2.
inline uint32_t gen12EngineMask(Gen12Platform p) {
    const uint32_t all = GEN12_HAS_RCS0 | GEN12_HAS_BCS0 | GEN12_HAS_VECS0 | GEN12_HAS_VCS0 | GEN12_HAS_VCS2;
    return p == Gen12Platform::RocketLake ? all & ~GEN12_HAS_VCS2 : all;
}

// adl_p_info is display version 13 (XE_LPD), the others 12.
inline uint32_t gen12DisplayVersion(Gen12Platform p) {
    return p == Gen12Platform::AlderLakeP ? 13 : 12;
}

// gt/uc/intel_uc.c uc_expand_default_options: Linux submits through the GuC
// by default except on TGL, RKL (execlists, no GuC) and ADL-S without RPL-S
// (HuC only). enable_guc=0 still gives execlists on every Gen12 part, and
// execlists are what this driver uses everywhere.
inline bool gen12LinuxDefaultsToGuc(const Gen12DeviceInfo& d) {
    if (d.platform == Gen12Platform::TigerLake || d.platform == Gen12Platform::RocketLake) {
        return false;
    }
    if (d.platform == Gen12Platform::AlderLakeS && d.sub != Gen12Sub::RaptorLakeS) {
        return false;
    }
    return true;
}

// Engine classes (intel_engine_types.h / i915_drm.h).
constexpr uint8_t RENDER_CLASS = 0;
constexpr uint8_t VIDEO_DECODE_CLASS = 1;
constexpr uint8_t VIDEO_ENHANCEMENT_CLASS = 2;
constexpr uint8_t COPY_ENGINE_CLASS = 3;
constexpr uint8_t OTHER_CLASS = 4;

// MMIO bases (intel_engine_cs.c intel_engines[]): GEN11_BSD_RING_BASE etc.
constexpr uint32_t GEN12_RENDER_RING_BASE = 0x02000;
constexpr uint32_t GEN12_BLT_RING_BASE = 0x22000;
constexpr uint32_t GEN11_BSD_RING_BASE = 0x1c0000;     // VCS0
constexpr uint32_t GEN11_BSD3_RING_BASE = 0x1d0000;    // VCS2
constexpr uint32_t GEN11_VEBOX_RING_BASE = 0x1c8000;   // VECS0

// Context sizes (intel_engine_cs.c): GEN11_LR_CONTEXT_RENDER_SIZE (14
// pages, Gen12 too) and GEN8_LR_CONTEXT_OTHER_SIZE (2), each including the
// per-process status page; __lrc_alloc_state adds two pages on Gen12 for
// the INDIRECT_CTX and PER_CTX_BB batches (ce->wa_bb_page).
constexpr uint32_t GEN12_RCS_CONTEXT_PAGES = 14;
constexpr uint32_t GEN12_XCS_CONTEXT_PAGES = 2;
constexpr uint32_t GEN12_WA_BB_PAGES = 2;

// Forcewake (intel_uncore.c, intel_gt_regs.h) --------------------------------

constexpr uint32_t FW_GT = 1u << 0;
constexpr uint32_t FW_RENDER = 1u << 1;
constexpr uint32_t FW_VDBOX0 = 1u << 2;
constexpr uint32_t FW_VDBOX2 = 1u << 3;
constexpr uint32_t FW_VEBOX0 = 1u << 4;

struct Gen12FwDomain {
    uint32_t bit;
    uint32_t set;   // FORCEWAKE_*_GEN9 / FORCEWAKE_MEDIA_VDBOX_GEN11(n) / _VEBOX_GEN11(n)
    uint32_t ack;
    const char* name;
};

// intel_uncore_fw_domains_init for GRAPHICS_VER >= 11.
inline constexpr Gen12FwDomain kGen12FwDomains[] = {
    {FW_GT, 0xa188, 0x130044, "gt"},
    {FW_RENDER, 0xa278, 0x0d84, "render"},
    {FW_VDBOX0, 0xa540 + 4 * 0, 0x0d50 + 4 * 0, "vdbox0"},
    {FW_VDBOX2, 0xa540 + 4 * 2, 0x0d50 + 4 * 2, "vdbox2"},
    {FW_VEBOX0, 0xa560 + 4 * 0, 0x0d70 + 4 * 0, "vebox0"},
};

// fw_domains_reset: Gen12 clears 0xefff, not 0xffff.
constexpr uint32_t GEN12_FW_RESET_BITS = 0xefff;

struct FwRange {
    uint32_t start;
    uint32_t end;   // inclusive
    uint32_t domains;
};

// __gen12_fw_ranges.
inline constexpr FwRange kGen12FwRanges[] = {
    {0x00000, 0x01fff, 0},
    {0x02000, 0x026ff, FW_RENDER},
    {0x02700, 0x027ff, FW_GT},
    {0x02800, 0x02aff, FW_RENDER},
    {0x02b00, 0x02fff, FW_GT},
    {0x03000, 0x03fff, FW_RENDER},
    {0x04000, 0x051ff, FW_GT},
    {0x05200, 0x07fff, FW_RENDER},
    {0x08000, 0x0813f, FW_GT},
    {0x08140, 0x0815f, FW_RENDER},
    {0x08160, 0x081ff, 0},
    {0x08200, 0x082ff, FW_GT},
    {0x08300, 0x084ff, FW_RENDER},
    {0x08500, 0x094cf, FW_GT},
    {0x094d0, 0x0955f, FW_RENDER},
    {0x09560, 0x097ff, 0},
    {0x09800, 0x0afff, FW_GT},
    {0x0b000, 0x0b3ff, FW_RENDER},
    {0x0b400, 0x0cfff, FW_GT},
    {0x0d000, 0x0d7ff, 0},
    {0x0d800, 0x0d8ff, FW_RENDER},
    {0x0d900, 0x0dbff, FW_GT},
    {0x0dc00, 0x0efff, FW_RENDER},
    {0x0f000, 0x147ff, FW_GT},
    {0x14800, 0x1ffff, FW_RENDER},
    {0x20000, 0x20fff, FW_VDBOX0},
    {0x21000, 0x21fff, FW_VDBOX2},
    {0x22000, 0x23fff, FW_GT},
    {0x24000, 0x2417f, 0},
    {0x24180, 0x249ff, FW_GT},
    {0x24a00, 0x251ff, FW_RENDER},
    {0x25200, 0x255ff, FW_GT},
    {0x25600, 0x2567f, FW_VDBOX0},
    {0x25680, 0x259ff, FW_VDBOX2},
    {0x25a00, 0x25a7f, FW_VDBOX0},
    {0x25a80, 0x2ffff, FW_VDBOX2},
    {0x30000, 0x3ffff, FW_GT},
    {0x40000, 0x1bffff, 0},
    {0x1c0000, 0x1c3fff, FW_VDBOX0},
    {0x1c4000, 0x1c7fff, 0},
    {0x1c8000, 0x1cbfff, FW_VEBOX0},
    {0x1cc000, 0x1cffff, FW_VDBOX0},
    {0x1d0000, 0x1d3fff, FW_VDBOX2},
};

// The domains a register needs (find_fw_domain); 0 for none or past the table.
inline uint32_t gen12FwDomainsFor(uint32_t offset) {
    for (const FwRange& r : kGen12FwRanges) {
        if (offset >= r.start && offset <= r.end) {
            return r.domains;
        }
    }
    return 0;
}

// The media fuse (GEN11_GT_VEBOX_VDBOX_DISABLE, intel_engine_cs.c
// init_engine_mask): disable bits below media 12.55, so inverted.
constexpr uint32_t GEN11_GT_VEBOX_VDBOX_DISABLE = 0x9140;
inline uint32_t gen12VdboxEnabled(uint32_t fuse) { return ~fuse & 0xFFu; }
inline uint32_t gen12VeboxEnabled(uint32_t fuse) { return (~fuse >> 16) & 0xFu; }

// Interrupts (intel_gt_regs.h, intel_gt_irq.c gen11_gt_irq_handler,
// gen11_gt_irq_postinstall, gen11_gt_irq_reset; i915_irq.c) ------------------

constexpr uint32_t GEN11_GFX_MSTR_IRQ = 0x190010;
constexpr uint32_t GEN11_MASTER_IRQ = 1u << 31;
constexpr uint32_t GEN11_PCU_IRQ = 1u << 30;
constexpr uint32_t GEN11_GU_MISC_IRQ = 1u << 29;
constexpr uint32_t GEN11_DISPLAY_IRQ = 1u << 16;
constexpr uint32_t gen11GtDwIrq(uint32_t bank) { return 1u << bank; }
constexpr uint32_t gen11GtIntrDw(uint32_t bank) { return 0x190018 + 4 * bank; }
constexpr uint32_t gen11IirRegSelector(uint32_t bank) { return 0x190070 + 4 * bank; }
constexpr uint32_t gen11IntrIdentityReg(uint32_t bank) { return 0x190060 + 4 * bank; }
constexpr uint32_t GEN11_INTR_DATA_VALID = 1u << 31;
constexpr uint32_t gen11IntrEngineClass(uint32_t identity) { return (identity >> 16) & 0x7; }
constexpr uint32_t gen11IntrEngineInstance(uint32_t identity) { return (identity >> 20) & 0x3f; }
constexpr uint32_t gen11IntrEngineIntr(uint32_t identity) { return identity & 0xffff; }

constexpr uint32_t GEN11_RENDER_COPY_INTR_ENABLE = 0x190030;
constexpr uint32_t GEN11_VCS_VECS_INTR_ENABLE = 0x190034;
constexpr uint32_t GEN11_GUC_SG_INTR_ENABLE = 0x190038;
constexpr uint32_t GEN11_GPM_WGBOXPERF_INTR_ENABLE = 0x19003c;
constexpr uint32_t GEN11_CRYPTO_RSVD_INTR_ENABLE = 0x190040;
constexpr uint32_t GEN11_RCS0_RSVD_INTR_MASK = 0x190090;
constexpr uint32_t GEN11_BCS_RSVD_INTR_MASK = 0x1900a0;
constexpr uint32_t GEN11_VCS0_VCS1_INTR_MASK = 0x1900a8;
constexpr uint32_t GEN11_VCS2_VCS3_INTR_MASK = 0x1900ac;
constexpr uint32_t GEN11_VECS0_VECS1_INTR_MASK = 0x1900d0;
constexpr uint32_t GEN11_GUC_SG_INTR_MASK = 0x1900e8;
constexpr uint32_t GEN11_GPM_WGBOXPERF_INTR_MASK = 0x1900ec;
constexpr uint32_t GEN11_CRYPTO_RSVD_INTR_MASK = 0x1900f0;
constexpr uint32_t GT_WAIT_SEMAPHORE_INTERRUPT = 1u << 11;

// The engine interrupts gen11_gt_irq_postinstall enables with execlists
// (USER, CS_MASTER_ERROR, CONTEXT_SWITCH, WAIT_SEMAPHORE), each in both
// halves of the RENDER_COPY / VCS_VECS enables ("dmask"), only the high one
// for RCS0 and BCS which share their mask registers with reserved units
// ("smask").
constexpr uint32_t kGen11EngineIrqs = GT_RENDER_USER_INTERRUPT | GT_CS_MASTER_ERROR_INTERRUPT |
                                      GT_CONTEXT_SWITCH_INTERRUPT | GT_WAIT_SEMAPHORE_INTERRUPT;

struct RegWrite {
    uint32_t reg;
    uint32_t value;
};

// gen11_gt_irq_postinstall's writes for an integrated Gen12 with execlists
// (no CCS, GSC, extra BCS/VCS/VECS or GuC interrupts), in its order.
inline uint32_t gen11IrqPostinstall(RegWrite* out) {
    const uint32_t irqs = kGen11EngineIrqs;
    const uint32_t dmask = irqs << 16 | irqs;
    const uint32_t smask = irqs << 16;
    uint32_t n = 0;
    out[n++] = {GEN11_RENDER_COPY_INTR_ENABLE, dmask};
    out[n++] = {GEN11_VCS_VECS_INTR_ENABLE, dmask};
    out[n++] = {GEN11_RCS0_RSVD_INTR_MASK, ~smask};
    out[n++] = {GEN11_BCS_RSVD_INTR_MASK, ~smask};
    out[n++] = {GEN11_VCS0_VCS1_INTR_MASK, ~dmask};
    out[n++] = {GEN11_VCS2_VCS3_INTR_MASK, ~dmask};
    out[n++] = {GEN11_VECS0_VECS1_INTR_MASK, ~dmask};
    out[n++] = {GEN11_GPM_WGBOXPERF_INTR_ENABLE, 0};
    out[n++] = {GEN11_GPM_WGBOXPERF_INTR_MASK, ~0u};
    return n;
}

// gen11_gt_irq_reset for the same parts (everything disabled and masked).
inline uint32_t gen11IrqReset(RegWrite* out) {
    uint32_t n = 0;
    out[n++] = {GEN11_RENDER_COPY_INTR_ENABLE, 0};
    out[n++] = {GEN11_VCS_VECS_INTR_ENABLE, 0};
    out[n++] = {GEN11_RCS0_RSVD_INTR_MASK, ~0u};
    out[n++] = {GEN11_BCS_RSVD_INTR_MASK, ~0u};
    out[n++] = {GEN11_VCS0_VCS1_INTR_MASK, ~0u};
    out[n++] = {GEN11_VCS2_VCS3_INTR_MASK, ~0u};
    out[n++] = {GEN11_VECS0_VECS1_INTR_MASK, ~0u};
    out[n++] = {GEN11_GPM_WGBOXPERF_INTR_ENABLE, 0};
    out[n++] = {GEN11_GPM_WGBOXPERF_INTR_MASK, ~0u};
    out[n++] = {GEN11_GUC_SG_INTR_ENABLE, 0};
    out[n++] = {GEN11_GUC_SG_INTR_MASK, ~0u};
    out[n++] = {GEN11_CRYPTO_RSVD_INTR_ENABLE, 0};
    out[n++] = {GEN11_CRYPTO_RSVD_INTR_MASK, ~0u};
    return n;
}

// RING_IMR on Gen11+: no shift (gen11 engines have their own bits), the
// enable mask USER, the keep mask CONTEXT_SWITCH | CS_MASTER_ERROR |
// WAIT_SEMAPHORE (intel_engine_cs.c / intel_execlists_submission.c
// logical_ring_default_irqs).
constexpr uint32_t kGen11RingImrUnmasked = ~kGen11EngineIrqs;

// Engine reset (intel_gt_regs.h, intel_reset.c __gen11_reset_engines) -------

constexpr uint32_t GEN11_GRDOM_FULL = 1u << 0;
constexpr uint32_t GEN11_GRDOM_RENDER = 1u << 1;
constexpr uint32_t GEN11_GRDOM_BLT = 1u << 2;
constexpr uint32_t GEN11_GRDOM_GUC = 1u << 3;
constexpr uint32_t GEN11_GRDOM_MEDIA = 1u << 5;    // VCS0
constexpr uint32_t GEN11_GRDOM_MEDIA2 = 1u << 6;   // VCS1
constexpr uint32_t GEN11_GRDOM_MEDIA3 = 1u << 7;   // VCS2
constexpr uint32_t GEN11_GRDOM_VECS = 1u << 13;
constexpr uint32_t GEN11_GRDOM_SFC0 = 1u << 17;
constexpr uint32_t gen11VcsSfcResetBit(uint32_t instance) { return GEN11_GRDOM_SFC0 << (instance >> 1); }
constexpr uint32_t gen11VecsSfcResetBit(uint32_t instance) { return GEN11_GRDOM_SFC0 << instance; }

// SFC forced lock (gen11_lock_sfc): a VCS with SFC access (VCS0 on every
// Gen12 part) whose SFC is in use is reset together with it. On Gen12 a VCS
// may use the SFC through its paired VECS (instance / 2), locked there.
constexpr uint32_t gen11VcsSfcForcedLock(uint32_t base) { return base + 0x88c; }
constexpr uint32_t GEN11_VCS_SFC_FORCED_LOCK_BIT = 1u << 0;
constexpr uint32_t gen11VcsSfcLockStatus(uint32_t base) { return base + 0x890; }
constexpr uint32_t GEN11_VCS_SFC_USAGE_BIT = 1u << 0;
constexpr uint32_t GEN11_VCS_SFC_LOCK_ACK_BIT = 1u << 1;
constexpr uint32_t gen11VecsSfcForcedLock(uint32_t base) { return base + 0x201c; }
constexpr uint32_t gen11VecsSfcLockAck(uint32_t base) { return base + 0x2018; }
constexpr uint32_t gen11VecsSfcUsage(uint32_t base) { return base + 0x2014; }
constexpr uint32_t GEN11_VECS_SFC_BIT = 1u << 0;   // lock, ack and usage bit alike
constexpr uint32_t gen12HcpSfcLockStatus(uint32_t base) { return base + 0x2914; }
constexpr uint32_t GEN12_HCP_SFC_USAGE_BIT = 1u << 0;

// Wa_22011802037 (intel_engine_cs.c __cs_pending_mi_force_wakes,
// __gpm_wait_for_fw_complete; needed from Gen11 to before 12.70): once the
// command streamer is stopped, the forcewakes its MI_FORCE_WAKEUPs asked for
// must have completed (GEN9_PWRGT_DOMAIN_STATUS) before the reset.
constexpr uint32_t MSG_IDLE_CS = 0x8000;
constexpr uint32_t MSG_IDLE_VCS0 = 0x8004;
constexpr uint32_t MSG_IDLE_BCS = 0x800C;
constexpr uint32_t MSG_IDLE_VECS0 = 0x8010;
constexpr uint32_t MSG_IDLE_VCS2 = 0x80C0;
constexpr uint32_t MSG_IDLE_FW_MASK = 0x1fu << 9;   // REG_GENMASK(13, 9)
constexpr uint32_t MSG_IDLE_FW_SHIFT = 9;
constexpr uint32_t GEN9_PWRGT_DOMAIN_STATUS = 0xa2a0;
inline uint32_t gen12MsgIdleReg(uint32_t engineBase) {
    switch (engineBase) {
    case GEN12_RENDER_RING_BASE: return MSG_IDLE_CS;
    case GEN12_BLT_RING_BASE: return MSG_IDLE_BCS;
    case GEN11_BSD_RING_BASE: return MSG_IDLE_VCS0;
    case GEN11_BSD3_RING_BASE: return MSG_IDLE_VCS2;
    case GEN11_VEBOX_RING_BASE: return MSG_IDLE_VECS0;
    default: return 0;
    }
}
// bits[29:25] & bits[13:9], shifted down: the pending forcewake domains.
constexpr uint32_t gen12PendingMiForceWakes(uint32_t msgIdle) {
    return (msgIdle & (msgIdle >> 16) & MSG_IDLE_FW_MASK) >> MSG_IDLE_FW_SHIFT;
}

// Execlists (intel_engine_regs.h, intel_execlists_submission.c,
// intel_lrc.h) ------------------------------------------------------------------

constexpr uint32_t RING_EXECLIST_SQ_CONTENTS = 0x510;   // lo/hi per port, two ports
constexpr uint32_t RING_EXECLIST_CONTROL = 0x550;
constexpr uint32_t EL_CTRL_LOAD = 1u << 0;
constexpr uint32_t GEN11_GFX_DISABLE_LEGACY_MODE = 1u << 3;   // RING_MODE_GEN7
constexpr uint32_t RING_EMR = 0xb4;
constexpr uint32_t I915_ERROR_INSTRUCTION = 1u << 0;
constexpr uint32_t GEN11_CSB_ENTRIES = 12;
constexpr uint32_t INTEL_HWS_CSB_BUF0_INDEX = 0x10;   // dwords into the status page
constexpr uint32_t INTEL_HWS_CSB_WRITE_INDEX_GEN11 = 0x2f;
constexpr uint32_t GEN11_CSB_MMIO_HI_START = 0x3c0;   // entries 6..11 (lo at +0)
constexpr uint32_t GEN11_CSB_WRITE_PTR_MASK = 0xf;

// The two ELSQ writes of a port: SQ_CONTENTS + port * 8 gets the low dword,
// + 4 the high one (execlists_submit_ports, write_desc), port 1 first.
constexpr uint32_t elsqLo(uint32_t base, uint32_t port) { return base + RING_EXECLIST_SQ_CONTENTS + port * 8; }
constexpr uint32_t elsqHi(uint32_t base, uint32_t port) { return elsqLo(base, port) + 4; }

// reset_csb_pointers: read and write pointer at the last entry.
constexpr uint32_t gen11CsbPtrReset() {
    return 0xffffu << 16 | (GEN11_CSB_ENTRIES - 1) << 8 | (GEN11_CSB_ENTRIES - 1);
}

// MMIO copy of CSB entry i (csb_read's fallback): 0x370 + 8i for the first
// six, 0x3c0 + 8(i - 6) for the rest.
constexpr uint32_t gen11CsbMmioLo(uint32_t base, uint32_t i) {
    return i < 6 ? base + 0x370 + 8 * i : base + GEN11_CSB_MMIO_HI_START + 8 * (i - 6);
}

// gen12_csb_parse: bits 25:15 of each half are a context id, 0x7FF (idle)
// meaning no context. The low half is the context switched to, the high
// half the one switched away from. An event is a promotion (the submitted
// context became active) when nothing valid was switched away from or the
// engine switched to a new queue; otherwise the context switched away from
// completed. An event whose low half is idle leaves the engine idle, so the
// context switched away from has been saved.
constexpr uint32_t GEN12_IDLE_CTX_ID = 0x7FF;
constexpr bool gen12CsbCtxValid(uint32_t dw) { return ((dw >> 15) & 0x7FF) != GEN12_IDLE_CTX_ID; }
constexpr uint32_t GEN12_CTX_STATUS_SWITCHED_TO_NEW_QUEUE = 1u << 0;
constexpr uint32_t gen12CtxSwitchDetail(uint32_t hi) { return hi & 0xF; }
inline bool gen12CsbPromote(uint32_t lo, uint32_t hi) {
    return !gen12CsbCtxValid(hi) || (lo & GEN12_CTX_STATUS_SWITCHED_TO_NEW_QUEUE) != 0;
}
inline bool gen12CsbToIdle(uint32_t lo, uint32_t hi) {
    return gen12CsbCtxValid(hi) && !gen12CsbCtxValid(lo);
}

// The descriptor (lrc_descriptor, __execlists_schedule_in): the context's
// GGTT address, a 64-bit (or legacy 32-bit) PPGTT, valid and privileged, and
// on Gen11+ in the upper half the CCID: a software id of (1 + tag) at bits
// 37 and up, the engine instance at 48 and the class at 61. Tags are 0..62
// (ccid_tags). FORCE_RESTORE (bit 2) on a context's first run after it was
// built (lrc_update_regs returns it).
constexpr uint64_t CTX_DESC_FORCE_RESTORE = 1ull << 2;
inline uint64_t gen12ContextDescriptor(uint32_t lrca, uint32_t tag, uint8_t engineClass, uint8_t instance,
                                       bool fourLevel, bool forceRestore) {
    uint64_t desc = (fourLevel ? INTEL_LEGACY_64B_CONTEXT : INTEL_LEGACY_32B_CONTEXT) << GEN8_CTX_ADDRESSING_MODE_SHIFT;
    desc |= GEN8_CTX_VALID | GEN8_CTX_PRIVILEGE;
    desc |= lrca & 0xFFFFF000u;
    const uint32_t ccid = (1u + tag % 63u) << 5 | static_cast<uint32_t>(instance) << 16 |
                          static_cast<uint32_t>(engineClass) << 29;
    desc |= static_cast<uint64_t>(ccid) << 32;
    if (forceRestore) {
        desc |= CTX_DESC_FORCE_RESTORE;
    }
    return desc;
}

// The context image (intel_lrc.c) ------------------------------------------------

constexpr uint32_t MI_LRI_LRM_CS_MMIO = 1u << 19;
constexpr uint32_t MI_LRR_SOURCE_CS_MMIO = 1u << 18;
constexpr uint32_t MI_LRI_MMIO_REMAP_EN = 1u << 17;
constexpr uint32_t MI_LOAD_REGISTER_REG = miInstr(0x2A, 1);

#define LRC_NOP(x) (0x80 | (x))
#define LRC_LRI(count, flags) ((flags) << 6 | (count))
#define LRC_POSTED 1
#define LRC_REG(x) ((x) >> 2)
#define LRC_REG16(x) (((x) >> 9) | 0x80), (((x) >> 2) & 0x7f)
// gen12_xcs_offsets.
inline constexpr uint8_t kGen12XcsOffsets[] = {
    LRC_NOP(1),
    LRC_LRI(13, LRC_POSTED),
    LRC_REG16(0x244), LRC_REG(0x034), LRC_REG(0x030), LRC_REG(0x038), LRC_REG(0x03c),
    LRC_REG(0x168), LRC_REG(0x140), LRC_REG(0x110), LRC_REG(0x1c0), LRC_REG(0x1c4),
    LRC_REG(0x1c8), LRC_REG(0x180), LRC_REG16(0x2b4),

    LRC_NOP(5),
    LRC_LRI(9, LRC_POSTED),
    LRC_REG16(0x3a8), LRC_REG16(0x28c), LRC_REG16(0x288), LRC_REG16(0x284), LRC_REG16(0x280),
    LRC_REG16(0x27c), LRC_REG16(0x278), LRC_REG16(0x274), LRC_REG16(0x270),

    0,
};

// gen12_rcs_offsets.
inline constexpr uint8_t kGen12RcsOffsets[] = {
    LRC_NOP(1),
    LRC_LRI(13, LRC_POSTED),
    LRC_REG16(0x244), LRC_REG(0x034), LRC_REG(0x030), LRC_REG(0x038), LRC_REG(0x03c),
    LRC_REG(0x168), LRC_REG(0x140), LRC_REG(0x110), LRC_REG(0x1c0), LRC_REG(0x1c4),
    LRC_REG(0x1c8), LRC_REG(0x180), LRC_REG16(0x2b4),

    LRC_NOP(5),
    LRC_LRI(9, LRC_POSTED),
    LRC_REG16(0x3a8), LRC_REG16(0x28c), LRC_REG16(0x288), LRC_REG16(0x284), LRC_REG16(0x280),
    LRC_REG16(0x27c), LRC_REG16(0x278), LRC_REG16(0x274), LRC_REG16(0x270),

    LRC_LRI(3, LRC_POSTED),
    LRC_REG(0x1b0), LRC_REG16(0x5a8), LRC_REG16(0x5ac),

    LRC_NOP(6),
    LRC_LRI(1, 0),
    LRC_REG(0x0c8),
    LRC_NOP(3 + 9 + 1),

    LRC_LRI(51, LRC_POSTED),
    LRC_REG16(0x588), LRC_REG16(0x588), LRC_REG16(0x588), LRC_REG16(0x588), LRC_REG16(0x588),
    LRC_REG16(0x588), LRC_REG(0x028), LRC_REG(0x09c), LRC_REG(0x0c0), LRC_REG(0x178),
    LRC_REG(0x17c), LRC_REG16(0x358), LRC_REG(0x170), LRC_REG(0x150), LRC_REG(0x154),
    LRC_REG(0x158), LRC_REG16(0x41c), LRC_REG16(0x600), LRC_REG16(0x604), LRC_REG16(0x608),
    LRC_REG16(0x60c), LRC_REG16(0x610), LRC_REG16(0x614), LRC_REG16(0x618), LRC_REG16(0x61c),
    LRC_REG16(0x620), LRC_REG16(0x624), LRC_REG16(0x628), LRC_REG16(0x62c), LRC_REG16(0x630),
    LRC_REG16(0x634), LRC_REG16(0x638), LRC_REG16(0x63c), LRC_REG16(0x640), LRC_REG16(0x644),
    LRC_REG16(0x648), LRC_REG16(0x64c), LRC_REG16(0x650), LRC_REG16(0x654), LRC_REG16(0x658),
    LRC_REG16(0x65c), LRC_REG16(0x660), LRC_REG16(0x664), LRC_REG16(0x668), LRC_REG16(0x66c),
    LRC_REG16(0x670), LRC_REG16(0x674), LRC_REG16(0x678), LRC_REG16(0x67c), LRC_REG(0x068),
    LRC_REG(0x084), LRC_NOP(1),

    0,
};
#undef LRC_NOP
#undef LRC_LRI
#undef LRC_POSTED
#undef LRC_REG
#undef LRC_REG16

// set_offsets on Gen11+: every LRI addresses the engine's own registers
// (MI_LRI_LRM_CS_MMIO), and the closing MI_BATCH_BUFFER_END has bit 0 set.
inline uint32_t* setGen12LrcOffsets(uint32_t* regs, const uint8_t* data, uint32_t base, bool close) {
    while (*data) {
        if (*data & 0x80) {
            regs += *data++ & 0x7f;
            continue;
        }
        uint32_t count = *data & 0x3f;
        const uint32_t flags = *data >> 6;
        ++data;
        *regs = miLoadRegisterImm(count);
        if (flags & 1) {
            *regs |= MI_LRI_FORCE_POSTED;
        }
        *regs |= MI_LRI_LRM_CS_MMIO;
        ++regs;
        do {
            uint32_t offset = 0;
            uint8_t v;
            do {
                v = *data++;
                offset <<= 7;
                offset |= v & 0x7f;
            } while (v & 0x80);
            regs[0] = base + (offset << 2);
            regs += 2;
        } while (--count);
    }
    if (close) {
        *regs = MI_BATCH_BUFFER_END | 1u;
    }
    return regs;
}

// Dword indexes in the Gen12 register state (lrc_ring_*). The ring, PDP and
// CONTEXT_CONTROL indexes (CTX_*) are Gen9's.
constexpr uint32_t GEN12_CTX_WA_BB_PER_CTX = 0x12;       // lrc_ring_wa_bb_per_ctx
constexpr uint32_t GEN12_CTX_INDIRECT_PTR = 0x14;        // lrc_ring_indirect_ptr
constexpr uint32_t GEN12_CTX_INDIRECT_OFFSET = 0x16;     // lrc_ring_indirect_offset
constexpr uint32_t GEN12_CTX_MI_MODE = 0x60;             // lrc_ring_mi_mode
constexpr uint32_t GEN12_CTX_BB_OFFSET = 0x70;           // lrc_ring_bb_offset
constexpr uint32_t GEN12_CTX_GPR0 = 0x74;                // lrc_ring_gpr0
constexpr uint32_t GEN12_CTX_CMD_BUF_CCTL = 0xb6;        // lrc_ring_cmd_buf_cctl (render)
constexpr uint32_t GEN12_CTX_RCS_INDIRECT_CTX_OFFSET_DEFAULT = 0xD;
constexpr uint32_t PER_CTX_BB_FORCE = 1u << 2;
constexpr uint32_t PER_CTX_BB_VALID = 1u << 0;
constexpr uint32_t DG2_PREDICATE_RESULT_BB = 2048;

struct Gen12ContextSetup {
    const uint8_t* layout;  // kGen12RcsOffsets or kGen12XcsOffsets
    uint32_t engineBase;
    bool render;
    uint32_t ringGgtt;
    uint32_t ringBytes;
    uint32_t head;
    uint32_t tail;
    uint64_t pml4;          // a 4-level PPGTT (Gen12 has no other)
    uint32_t rpcs;          // render: gen12Rpcs
    uint32_t waBbGgtt;      // the context's INDIRECT_CTX page; PER_CTX_BB is the next one
    uint32_t indirectBytes; // the INDIRECT_CTX batch's size (whole cache lines)
};

// __lrc_init_regs + lrc_update_regs (+ init_wa_bb_regs' gen12 path, which
// is lrc_update_regs' setup_indirect_ctx_bb / setup_per_ctx_bb). Without
// `fromDefault` the image is restore-inhibited and starts zeroed.
inline void buildGen12ContextState(uint32_t* regs, const Gen12ContextSetup& s, bool fromDefault) {
    if (!fromDefault) {
        for (uint32_t i = 0; i < LRC_STATE_DWORDS; ++i) {
            regs[i] = 0;
        }
    }
    setGen12LrcOffsets(regs, s.layout, s.engineBase, !fromDefault);

    // init_common_regs (Gen11+: no SAVE_INHIBIT / RS_CTX_ENABLE).
    uint32_t ctl = maskedEnable(CTX_CTRL_INHIBIT_SYN_CTX_SWITCH);
    ctl |= maskedDisable(CTX_CTRL_ENGINE_CTX_RESTORE_INHIBIT);
    if (!fromDefault) {
        ctl |= CTX_CTRL_ENGINE_CTX_RESTORE_INHIBIT;
    }
    regs[CTX_CONTEXT_CONTROL] = ctl;
    regs[CTX_TIMESTAMP] = 0;
    regs[GEN12_CTX_BB_OFFSET + 1] = 0;

    // init_ppgtt_regs for a 4-level PPGTT: the PML4 in PDP0.
    for (int n = 0; n < 4; ++n) {
        const uint32_t udw = CTX_PDP3_UDW + static_cast<uint32_t>(3 - n) * 4;
        const uint64_t value = n == 0 ? s.pml4 : 0;
        regs[udw] = static_cast<uint32_t>(value >> 32);
        regs[udw + 2] = static_cast<uint32_t>(value);
    }

    // __reset_stop_ring.
    regs[GEN12_CTX_MI_MODE + 1] &= ~STOP_RING;
    regs[GEN12_CTX_MI_MODE + 1] |= STOP_RING << 16;

    // lrc_update_regs.
    regs[CTX_RING_START] = s.ringGgtt;
    regs[CTX_RING_HEAD] = s.head;
    regs[CTX_RING_TAIL] = s.tail;
    regs[CTX_RING_CTL] = (s.ringBytes - static_cast<uint32_t>(GTT_PAGE_SIZE)) | RING_VALID;
    if (s.render) {
        regs[CTX_R_PWR_CLK_STATE] = s.rpcs;
    }
}

// lrc_setup_indirect_ctx / lrc_setup_bb_per_ctx.
inline void setGen12WaBbRegs(uint32_t* regs, uint32_t waBbGgtt, uint32_t indirectBytes) {
    regs[GEN12_CTX_INDIRECT_PTR + 1] = waBbGgtt | (indirectBytes / kCacheLineBytes);
    regs[GEN12_CTX_INDIRECT_OFFSET + 1] = GEN12_CTX_RCS_INDIRECT_CTX_OFFSET_DEFAULT << 6;
    regs[GEN12_CTX_WA_BB_PER_CTX + 1] = (waBbGgtt + static_cast<uint32_t>(GTT_PAGE_SIZE)) | PER_CTX_BB_FORCE |
                                        PER_CTX_BB_VALID;
}

// A run of later submissions: CONTEXT_CONTROL without restore-inhibit, the
// ring window (execlists_update_context / lrc_update_regs).
inline void prepareGen12ContextResubmit(uint32_t* regs, uint32_t head, uint32_t tail) {
    regs[CTX_CONTEXT_CONTROL] = maskedEnable(CTX_CTRL_INHIBIT_SYN_CTX_SWITCH) |
                                maskedDisable(CTX_CTRL_ENGINE_CTX_RESTORE_INHIBIT);
    regs[CTX_RING_HEAD] = head;
    regs[CTX_RING_TAIL] = tail;
}

// Commands (gen8_engine_cs.[ch], intel_gpu_commands.h) ----------------------------

constexpr uint32_t PIPE_CONTROL0_HDC_PIPELINE_FLUSH = 1u << 9;   // in dword 0
constexpr uint32_t PIPE_CONTROL_COMMAND_CACHE_INVALIDATE = 1u << 29;
constexpr uint32_t PIPE_CONTROL_TILE_CACHE_FLUSH = 1u << 28;
constexpr uint32_t PIPE_CONTROL_DEPTH_STALL = 1u << 13;
constexpr uint32_t MI_FLUSH_DW_CCS = 1u << 16;
constexpr uint32_t MI_SEMAPHORE_WAIT_TOKEN = miInstr(0x1c, 3);
constexpr uint32_t MI_SEMAPHORE_REGISTER_POLL = 1u << 16;
constexpr uint32_t MI_SEMAPHORE_SAD_EQ_SDD = 4u << 12;
constexpr uint32_t AUX_INV = 1u << 0;
constexpr uint32_t GEN12_CS_DEBUG_MODE2 = 0x20d8;
constexpr uint32_t INSTRUCTION_STATE_CACHE_INVALIDATE = 1u << 6;
constexpr uint32_t GEN8_RING_CS_GPR0 = 0x600;    // relative (CS_MMIO)
constexpr uint32_t RING_CTX_TIMESTAMP_REL = 0x3a8;
constexpr uint32_t RING_CMD_BUF_CCTL_REL = 0x84;

// gen12_get_aux_inv_reg: GEN12_CCS_AUX_INV (RCS0), GEN12_BCS0_AUX_INV,
// GEN12_VD0_AUX_INV, GEN12_VD2_AUX_INV, GEN12_VE0_AUX_INV; 0 = none.
inline uint32_t gen12AuxInvReg(uint32_t engineBase) {
    switch (engineBase) {
    case GEN12_RENDER_RING_BASE: return 0x4208;
    case GEN12_BLT_RING_BASE: return 0x4248;
    case GEN11_BSD_RING_BASE: return 0x4218;
    case GEN11_BSD3_RING_BASE: return 0x4298;
    case GEN11_VEBOX_RING_BASE: return 0x4238;
    default: return 0;
    }
}

// preparser_disable.
constexpr uint32_t preparserDisable(bool state) { return MI_ARB_CHECK | 1u << 8 | (state ? 1u : 0u); }

inline uint32_t* emitGen12PipeControl(uint32_t* cs, uint32_t group0, uint32_t group1, uint32_t offset) {
    cs[0] = gfxOpPipeControl(6) | group0;
    cs[1] = group1;
    cs[2] = offset;
    cs[3] = 0;
    cs[4] = 0;
    cs[5] = 0;
    return cs + 6;
}

// gen12_emit_aux_table_inv (every Gen12 integrated engine has an AUX table
// and no flat CCS, so gen12_needs_ccs_aux_inv holds; gsi_offset is 0).
inline uint32_t* emitGen12AuxTableInv(uint32_t* cs, uint32_t auxInvReg) {
    if (auxInvReg == 0) {
        return cs;
    }
    *cs++ = miLoadRegisterImm(1) | MI_LRI_MMIO_REMAP_EN;
    *cs++ = auxInvReg;
    *cs++ = AUX_INV;
    *cs++ = MI_SEMAPHORE_WAIT_TOKEN | MI_SEMAPHORE_REGISTER_POLL | MI_SEMAPHORE_POLL | MI_SEMAPHORE_SAD_EQ_SDD;
    *cs++ = 0;
    *cs++ = auxInvReg;
    *cs++ = 0;
    *cs++ = 0;
    return cs;
}

// gen12_emit_flush_rcs for an integrated Gen12 (IP 12.0: no CCS_FLUSH, no
// dummy PIPE_CONTROL, FLUSH_L3 on a flush). The flush part always runs: the
// AUX table's invalidation needs memory traffic quiesced first.
inline uint32_t* emitGen12FlushRcs(uint32_t* cs, bool flush, bool invalidate) {
    {
        uint32_t group1 = 0;
        if (flush) {
            group1 |= PIPE_CONTROL_FLUSH_L3;
        }
        group1 |= PIPE_CONTROL_TILE_CACHE_FLUSH | PIPE_CONTROL_RENDER_TARGET_CACHE_FLUSH |
                  PIPE_CONTROL_DEPTH_CACHE_FLUSH | PIPE_CONTROL_DEPTH_STALL | PIPE_CONTROL_DC_FLUSH_ENABLE |
                  PIPE_CONTROL_FLUSH_ENABLE | PIPE_CONTROL_STORE_DATA_INDEX | PIPE_CONTROL_QW_WRITE |
                  PIPE_CONTROL_CS_STALL;
        cs = emitGen12PipeControl(cs, PIPE_CONTROL0_HDC_PIPELINE_FLUSH, group1, LRC_PPHWSP_SCRATCH_ADDR);
    }
    if (invalidate) {
        const uint32_t flags = PIPE_CONTROL_COMMAND_CACHE_INVALIDATE | PIPE_CONTROL_TLB_INVALIDATE |
                               PIPE_CONTROL_INSTRUCTION_CACHE_INVALIDATE | PIPE_CONTROL_TEXTURE_CACHE_INVALIDATE |
                               PIPE_CONTROL_VF_CACHE_INVALIDATE | PIPE_CONTROL_CONST_CACHE_INVALIDATE |
                               PIPE_CONTROL_STATE_CACHE_INVALIDATE | PIPE_CONTROL_STORE_DATA_INDEX |
                               PIPE_CONTROL_QW_WRITE | PIPE_CONTROL_CS_STALL;
        *cs++ = preparserDisable(true);
        cs = emitGen12PipeControl(cs, 0, flags, LRC_PPHWSP_SCRATCH_ADDR);
        cs = emitGen12AuxTableInv(cs, gen12AuxInvReg(GEN12_RENDER_RING_BASE));
        *cs++ = preparserDisable(false);
    }
    return cs;
}

// gen12_emit_flush_xcs.
inline uint32_t* emitGen12FlushXcs(uint32_t* cs, uint32_t engineBase, uint8_t engineClass, bool invalidate) {
    const uint32_t aux = gen12AuxInvReg(engineBase);
    if (invalidate) {
        *cs++ = preparserDisable(true);
    }
    uint32_t cmd = (MI_FLUSH_DW + 1) | MI_FLUSH_DW_STORE_INDEX | MI_FLUSH_DW_OP_STOREDW;
    if (invalidate) {
        cmd |= MI_INVALIDATE_TLB;
        if (engineClass == VIDEO_DECODE_CLASS) {
            cmd |= MI_INVALIDATE_BSD;
        }
        if (aux != 0 && engineClass == COPY_ENGINE_CLASS) {
            cmd |= MI_FLUSH_DW_CCS;
        }
    }
    *cs++ = cmd;
    *cs++ = LRC_PPHWSP_SCRATCH_ADDR;
    *cs++ = 0;
    *cs++ = 0;
    cs = emitGen12AuxTableInv(cs, aux);
    if (invalidate) {
        *cs++ = preparserDisable(false);
    }
    return cs;
}

// gen12_emit_fini_breadcrumb_rcs/_xcs and gen12_emit_fini_breadcrumb_tail:
// the store of `seqno` to `ggtt` (qword aligned, bit 5 clear), the user
// interrupt, arbitration on, and gen8_emit_wa_tail's MI_ARB_CHECK. (The
// preemption busy-wait is left out: this driver never preempts.)
inline uint32_t* emitGen12Breadcrumb(uint32_t* cs, bool render, uint32_t seqno, uint32_t ggtt) {
    if (render) {
        const uint32_t flags = PIPE_CONTROL_CS_STALL | PIPE_CONTROL_TLB_INVALIDATE | PIPE_CONTROL_TILE_CACHE_FLUSH |
                               PIPE_CONTROL_RENDER_TARGET_CACHE_FLUSH | PIPE_CONTROL_DEPTH_CACHE_FLUSH |
                               PIPE_CONTROL_DC_FLUSH_ENABLE | PIPE_CONTROL_FLUSH_ENABLE | PIPE_CONTROL_FLUSH_L3 |
                               PIPE_CONTROL_DEPTH_STALL;   // Wa_1409600907
        cs = emitGen12PipeControl(cs, PIPE_CONTROL0_HDC_PIPELINE_FLUSH, flags, 0);
        // gen12_emit_ggtt_write_rcs.
        *cs++ = gfxOpPipeControl(6);
        *cs++ = PIPE_CONTROL_FLUSH_ENABLE | PIPE_CONTROL_CS_STALL | PIPE_CONTROL_GLOBAL_GTT_IVB | PIPE_CONTROL_QW_WRITE;
        *cs++ = ggtt;
        *cs++ = 0;
        *cs++ = seqno;
        *cs++ = 0;
    } else {
        // __gen8_emit_flush_dw(cs, 0, 0, 0), then gen8_emit_ggtt_write.
        *cs++ = MI_FLUSH_DW + 1;
        *cs++ = 0;
        *cs++ = 0;
        *cs++ = 0;
        *cs++ = (MI_FLUSH_DW + 1) | MI_FLUSH_DW_OP_STOREDW;
        *cs++ = ggtt | MI_FLUSH_DW_USE_GTT;
        *cs++ = 0;
        *cs++ = seqno;
    }
    *cs++ = MI_USER_INTERRUPT;
    *cs++ = MI_ARB_ON_OFF | MI_ARB_ENABLE;
    *cs++ = MI_ARB_CHECK;
    *cs++ = MI_NOOP;
    return cs;
}

// The workaround batches (intel_lrc.c gen12_emit_indirect_ctx_rcs/_xcs with
// gen12_emit_timestamp_wa, gen12_emit_cmd_buf_wa, gen12_emit_restore_scratch,
// gen12_invalidate_state_cache): they read values out of the context's own
// register state, so each context gets its own copy in its wa_bb page.
// `stateGgtt` is the GGTT address of the register state (image + 1 page).
inline uint32_t* emitGen12IndirectCtx(uint32_t* start, uint32_t stateGgtt, uint32_t engineBase, bool render) {
    uint32_t* cs = start;
    // gen12_emit_timestamp_wa
    *cs++ = MI_LOAD_REGISTER_MEM_GEN8 | MI_SRM_LRM_GLOBAL_GTT | MI_LRI_LRM_CS_MMIO;
    *cs++ = GEN8_RING_CS_GPR0;
    *cs++ = stateGgtt + CTX_TIMESTAMP * 4;
    *cs++ = 0;
    for (int i = 0; i < 2; ++i) {
        *cs++ = MI_LOAD_REGISTER_REG | MI_LRR_SOURCE_CS_MMIO | MI_LRI_LRM_CS_MMIO;
        *cs++ = GEN8_RING_CS_GPR0;
        *cs++ = RING_CTX_TIMESTAMP_REL;
    }
    if (render) {
        // gen12_emit_cmd_buf_wa
        *cs++ = MI_LOAD_REGISTER_MEM_GEN8 | MI_SRM_LRM_GLOBAL_GTT | MI_LRI_LRM_CS_MMIO;
        *cs++ = GEN8_RING_CS_GPR0;
        *cs++ = stateGgtt + (GEN12_CTX_CMD_BUF_CCTL + 1) * 4;
        *cs++ = 0;
        *cs++ = MI_LOAD_REGISTER_REG | MI_LRR_SOURCE_CS_MMIO | MI_LRI_LRM_CS_MMIO;
        *cs++ = GEN8_RING_CS_GPR0;
        *cs++ = RING_CMD_BUF_CCTL_REL;
    }
    // gen12_emit_restore_scratch
    *cs++ = MI_LOAD_REGISTER_MEM_GEN8 | MI_SRM_LRM_GLOBAL_GTT | MI_LRI_LRM_CS_MMIO;
    *cs++ = GEN8_RING_CS_GPR0;
    *cs++ = stateGgtt + (GEN12_CTX_GPR0 + 1) * 4;
    *cs++ = 0;
    cs = emitGen12AuxTableInv(cs, gen12AuxInvReg(engineBase));
    if (render) {
        // Wa_18022495364 (IP 12.0 - 12.10).
        *cs++ = miLoadRegisterImm(1);
        *cs++ = GEN12_CS_DEBUG_MODE2;
        *cs++ = maskedEnable(INSTRUCTION_STATE_CACHE_INVALIDATE);
    }
    while (((cs - start) * 4) % kCacheLineBytes != 0) {
        *cs++ = MI_NOOP;
    }
    return cs;
}

// setup_predicate_disable_wa, written at DG2_PREDICATE_RESULT_BB of the
// INDIRECT_CTX page as Linux does on every Gen12 (only DG2's batches run it).
inline uint32_t* emitGen12PredicateDisableWa(uint32_t* cs) {
    *cs++ = 0;
    for (int i = 0; i < 2; ++i) {
        *cs++ = MI_LOAD_REGISTER_REG | MI_LRR_SOURCE_CS_MMIO | MI_LRI_LRM_CS_MMIO;
        *cs++ = GEN8_RING_CS_GPR0;
        *cs++ = RING_CTX_TIMESTAMP_REL;
    }
    return cs;
}

// MOCS (intel_mocs.c: GEN11_MOCS_ENTRIES, tgl_mocs_table, gen12_mocs_table,
// get_mocs_settings, get_entry_control/l3cc, init_l3cc_table) -----------------

constexpr uint32_t GEN12_GLOBAL_MOCS_BASE = 0x4000;    // GEN12_GLOBAL_MOCS(0)
constexpr uint32_t GEN12_MOCS_ENTRIES = 64;            // GEN9_NUM_MOCS_ENTRIES
constexpr uint32_t GEN12_MOCS_UC_INDEX = 3;
constexpr uint32_t leCacheability(uint32_t v) { return v; }
constexpr uint32_t leTgtCache(uint32_t v) { return v << 2; }
constexpr uint32_t leLrum(uint32_t v) { return v << 4; }
constexpr uint32_t leAom(uint32_t v) { return v << 6; }
constexpr uint32_t leRsc(uint32_t v) { return v << 7; }
constexpr uint32_t leScc(uint32_t v) { return v << 8; }
constexpr uint32_t leScf(uint32_t v) { return v << 14; }
constexpr uint32_t leSse(uint32_t v) { return v << 17; }
constexpr uint32_t LE_1_UC = leCacheability(1);
constexpr uint32_t LE_3_WB = leCacheability(3);
constexpr uint32_t LE_TC_1_LLC = leTgtCache(1);
constexpr uint16_t L3_1_UC = 1u << 4;
constexpr uint16_t L3_3_WB = 3u << 4;

struct MocsEntry {
    uint32_t control;
    uint16_t l3cc;
    bool used;
};

// The table by index, as the MOCS_ENTRY designated initializers build it.
// tgl_mocs_table adds index 1 (I915_MOCS_PTE) and leaves unused entries to
// it; gen12_mocs_table (ADL-S, ADL-P) leaves them to index 2.
inline MocsEntry gen12MocsTableEntry(Gen12Platform p, uint32_t index) {
    const bool tgl = p == Gen12Platform::TigerLake || p == Gen12Platform::RocketLake;
    const uint32_t wb = LE_3_WB | LE_TC_1_LLC;
    const uint32_t uc = LE_1_UC | LE_TC_1_LLC;
    switch (index) {
    case 1: return tgl ? MocsEntry{0, L3_1_UC, true} : MocsEntry{0, 0, false};   // LE_0_PAGETABLE | LE_TC_0_PAGETABLE
    case 2: return {wb | leLrum(3), L3_3_WB, true};
    case 3: return {uc, L3_1_UC, true};
    case 4: return {uc, L3_3_WB, true};
    case 5: return {wb | leLrum(3), L3_1_UC, true};
    case 6: return {wb | leLrum(1), L3_1_UC, true};
    case 7: return {wb | leLrum(1), L3_3_WB, true};
    case 8: return {wb | leLrum(2), L3_1_UC, true};
    case 9: return {wb | leLrum(2), L3_3_WB, true};
    case 10: return {wb | leLrum(3) | leAom(1), L3_1_UC, true};
    case 11: return {wb | leLrum(3) | leAom(1), L3_3_WB, true};
    case 12: return {wb | leLrum(1) | leAom(1), L3_1_UC, true};
    case 13: return {wb | leLrum(1) | leAom(1), L3_3_WB, true};
    case 14: return {wb | leLrum(2) | leAom(1), L3_1_UC, true};
    case 15: return {wb | leLrum(2) | leAom(1), L3_3_WB, true};
    case 16: return {uc | leScf(1), L3_1_UC, true};
    case 17: return {uc | leScf(1), L3_3_WB, true};
    case 18: return {wb | leLrum(3) | leSse(3), L3_3_WB, true};
    case 19: return {wb | leLrum(3) | leScc(7), L3_3_WB, true};
    case 20: return {wb | leLrum(3) | leScc(3), L3_3_WB, true};
    case 21: return {wb | leLrum(3) | leScc(1), L3_3_WB, true};
    case 22: return {wb | leLrum(3) | leRsc(1) | leScc(3), L3_3_WB, true};
    case 23: return {wb | leLrum(3) | leRsc(1) | leScc(7), L3_3_WB, true};
    case 48: return {wb | leLrum(3), L3_3_WB, true};
    case 49: return {uc, L3_3_WB, true};
    case 50: return {wb | leLrum(3), L3_1_UC, true};
    case 51: return {uc, L3_1_UC, true};
    case 60: return {wb | leLrum(3), L3_1_UC, true};
    case 61: return {uc, L3_3_WB, true};
    case 62: return {wb | leLrum(3), L3_1_UC, true};
    case 63: return {wb | leLrum(3), L3_1_UC, true};
    default: return {0, 0, false};
    }
}

inline uint32_t gen12MocsUnusedIndex(Gen12Platform p) {
    return p == Gen12Platform::TigerLake || p == Gen12Platform::RocketLake ? 1 : 2;
}

inline uint32_t gen12MocsControl(Gen12Platform p, uint32_t index) {
    const MocsEntry e = gen12MocsTableEntry(p, index);
    return e.used ? e.control : gen12MocsTableEntry(p, gen12MocsUnusedIndex(p)).control;
}

inline uint16_t gen12MocsL3(Gen12Platform p, uint32_t index) {
    const MocsEntry e = gen12MocsTableEntry(p, index);
    return e.used ? e.l3cc : gen12MocsTableEntry(p, gen12MocsUnusedIndex(p)).l3cc;
}

// GEN9_LNCFCMOCS(pair): two L3 entries a register (l3cc_combine).
inline uint32_t gen12MocsL3Register(Gen12Platform p, uint32_t pair) {
    return gen12MocsL3(p, 2 * pair) | static_cast<uint32_t>(gen12MocsL3(p, 2 * pair + 1)) << 16;
}

// Workarounds (intel_workarounds.c) ------------------------------------------------
// Helpers as wa_masked_en, wa_masked_field_set, wa_write_or, wa_write_clr,
// wa_write_clr_set. An entry with `unverified` was added with a zero read
// mask (Linux skips its check).

inline Workaround waMaskedEn(uint32_t reg, uint32_t bits) { return {reg, 0, maskedEnable(bits), true}; }
inline Workaround waMaskedField(uint32_t reg, uint32_t mask, uint32_t value) {
    return {reg, 0, mask << 16 | value, true};
}
inline Workaround waWriteOr(uint32_t reg, uint32_t bits) { return {reg, bits, bits, false}; }
inline Workaround waWriteClr(uint32_t reg, uint32_t bits) { return {reg, bits, 0, false}; }
inline Workaround waWriteClrSet(uint32_t reg, uint32_t clr, uint32_t set) { return {reg, clr, set, false}; }

// _wa_add: sorted by register, entries of one register merged.
inline uint32_t waAdd(Workaround* list, uint32_t count, const Workaround& w) {
    for (uint32_t i = 0; i < count; ++i) {
        if (list[i].reg == w.reg) {
            list[i].clear |= w.clear;
            list[i].set |= w.set;
            return count;
        }
    }
    uint32_t at = count;
    while (at > 0 && list[at - 1].reg > w.reg) {
        list[at] = list[at - 1];
        --at;
    }
    list[at] = w;
    return count + 1;
}

constexpr uint32_t GEN11_MCR_SLICE_MASK = 0xfu << 27;
constexpr uint32_t GEN11_MCR_SUBSLICE_MASK = 0x7u << 24;
constexpr uint32_t GEN12_DOP_CLOCK_GATE_RENDER_ENABLE = 1u << 1;
constexpr uint32_t GEN10_DFR_RATIO_EN_AND_CHICKEN = 0x9550;
constexpr uint32_t DFR_DISABLE = 1u << 9;
constexpr uint32_t vdboxCgctl3f10(uint32_t base) { return base + 0x3f10; }
constexpr uint32_t IECPUNIT_CLKGATE_DIS = 1u << 22;

constexpr uint32_t kGen12MaxWorkarounds = 16;

// gen12_gt_workarounds_init: icl_wa_init_mcr (steering to slice 0 and the
// lowest enabled DSS), wa_14011060649 (each even VCS), DFR_DISABLE, and the
// DOP clock gating bit cleared without a check. `vcs` is the VCS instance
// mask present. Returns the count; *unverifiedReg names the one entry Linux
// does not check.
inline uint32_t gen12GtWorkarounds(Workaround* out, uint32_t dssMask, uint32_t vcs, uint32_t* unverifiedReg) {
    uint32_t n = 0;
    uint32_t subslice = 0;
    while (subslice < 6 && !(dssMask & (1u << subslice))) {
        ++subslice;
    }
    n = waAdd(out, n, waWriteClrSet(GEN8_MCR_SELECTOR, GEN11_MCR_SLICE_MASK | GEN11_MCR_SUBSLICE_MASK,
                                    (0u << 27) | ((subslice & 7) << 24)));
    if (vcs & 1u) {
        n = waAdd(out, n, waWriteOr(vdboxCgctl3f10(GEN11_BSD_RING_BASE), IECPUNIT_CLKGATE_DIS));
    }
    if (vcs & 4u) {
        n = waAdd(out, n, waWriteOr(vdboxCgctl3f10(GEN11_BSD3_RING_BASE), IECPUNIT_CLKGATE_DIS));
    }
    n = waAdd(out, n, waWriteOr(GEN10_DFR_RATIO_EN_AND_CHICKEN, DFR_DISABLE));
    n = waAdd(out, n, waWriteClr(GEN7_MISCCPCTL, GEN12_DOP_CLOCK_GATE_RENDER_ENABLE));
    if (unverifiedReg) {
        *unverifiedReg = GEN7_MISCCPCTL;
    }
    return n;
}

constexpr uint32_t ringCmdCctl(uint32_t base) { return base + 0xc4; }
constexpr uint32_t CMD_CCTL_MOCS_MASK = 0x3fff;   // REG_GENMASK(13, 7) | REG_GENMASK(6, 0)
constexpr uint32_t cmdCctlMocsOverride(uint32_t write, uint32_t read) { return (write << 1) << 7 | (read << 1); }
constexpr uint32_t blitCctl(uint32_t base) { return base + 0x204; }
constexpr uint32_t BLIT_CCTL_MASK = 0x7f00 | 0x7f;
constexpr uint32_t blitCctlMocs(uint32_t dst, uint32_t src) { return (dst << 1) << 8 | (src << 1); }
constexpr uint32_t ringPsmiCtl(uint32_t base) { return base + 0x50; }
constexpr uint32_t GEN12_WAIT_FOR_EVENT_POWER_DOWN_DISABLE = 1u << 7;
constexpr uint32_t GEN8_RC_SEMA_IDLE_MSG_DISABLE = 1u << 12;
constexpr uint32_t GEN7_FF_THREAD_MODE = 0x20a0;
constexpr uint32_t GEN12_FF_TESSELATION_DOP_GATE_DISABLE = 1u << 19;
constexpr uint32_t GEN9_FFSC_PERCTX_PREEMPT_CTRL = 1u << 14;
constexpr uint32_t GEN9_CS_DEBUG_MODE1 = 0x20ec;
constexpr uint32_t FF_DOP_CLOCK_GATE_DISABLE = 1u << 1;
constexpr uint32_t GEN12_BUS_HASH_CTL_BIT_EXC = 1u << 7;
constexpr uint32_t GEN10_SAMPLER_MODE = 0xe18c;
constexpr uint32_t GEN11_INDIRECT_STATE_BASE_ADDR_OVERRIDE = 1u << 0;
constexpr uint32_t ENABLE_SMALLPL = 1u << 15;
constexpr uint32_t GEN9_ROW_CHICKEN4 = 0xe48c;
constexpr uint32_t GEN12_DISABLE_TDL_PUSH = 1u << 9;
constexpr uint32_t GEN8_ROW_CHICKEN2 = 0xe4f4;
constexpr uint32_t GEN12_DISABLE_EARLY_READ = 1u << 14;
constexpr uint32_t GEN12_PUSH_CONST_DEREF_HOLD_DIS = 1u << 8;

// engine_init_workarounds for one engine (MMIO, applied after each reset):
// engine_fake_wa_init (RING_CMD_CCTL to the uncached MOCS index, every
// engine), and on the render engine general_render_compute_wa_init and
// rcs_engine_wa_init's Gen12 integrated entries. Video and copy engines have
// none of their own on Gen12 (xcs_engine_wa_init).
inline uint32_t gen12EngineWorkarounds(Workaround* out, Gen12Platform p, uint32_t base, bool render) {
    uint32_t n = 0;
    n = waAdd(out, n, waMaskedField(ringCmdCctl(base), CMD_CCTL_MOCS_MASK,
                                    cmdCctlMocsOverride(GEN12_MOCS_UC_INDEX, GEN12_MOCS_UC_INDEX)));
    if (!render) {
        return n;
    }
    // general_render_compute_wa_init.
    n = waAdd(out, n, waMaskedEn(GEN10_SAMPLER_MODE, GEN11_INDIRECT_STATE_BASE_ADDR_OVERRIDE));
    n = waAdd(out, n, waWriteClr(GEN8_GARBCNTL, GEN12_BUS_HASH_CTL_BIT_EXC));
    // rcs_engine_wa_init.
    n = waAdd(out, n, waMaskedEn(GEN9_CS_DEBUG_MODE1, FF_DOP_CLOCK_GATE_DISABLE));
    n = waAdd(out, n, waMaskedEn(GEN8_ROW_CHICKEN2, GEN12_DISABLE_EARLY_READ));
    n = waAdd(out, n, waWriteOr(GEN7_FF_THREAD_MODE, GEN12_FF_TESSELATION_DOP_GATE_DISABLE));
    n = waAdd(out, n, waMaskedEn(GEN10_SAMPLER_MODE, ENABLE_SMALLPL));
    n = waAdd(out, n, waMaskedEn(GEN8_ROW_CHICKEN2, GEN12_PUSH_CONST_DEREF_HOLD_DIS));
    n = waAdd(out, n, waMaskedEn(GEN9_ROW_CHICKEN4, GEN12_DISABLE_TDL_PUSH));
    if (p != Gen12Platform::AlderLakeS) {
        n = waAdd(out, n, waMaskedEn(ringPsmiCtl(GEN12_RENDER_RING_BASE),
                                     GEN12_WAIT_FOR_EVENT_POWER_DOWN_DISABLE | GEN8_RC_SEMA_IDLE_MSG_DISABLE));
    }
    n = waAdd(out, n, waMaskedEn(GEN7_FF_SLICE_CS_CHICKEN1, GEN9_FFSC_PERCTX_PREEMPT_CTRL));
    return n;
}

constexpr uint32_t GEN11_COMMON_SLICE_CHICKEN3 = 0x7304;
constexpr uint32_t GEN12_DISABLE_CPS_AWARE_COLOR_PIPE = 1u << 9;
constexpr uint32_t GEN9_PREEMPT_GPGPU_LEVEL_MASK = 0x6;
constexpr uint32_t GEN9_PREEMPT_GPGPU_THREAD_GROUP_LEVEL = 0x2;
constexpr uint32_t GEN12_FF_MODE2 = 0x6604;
constexpr uint32_t FF_MODE2_TDS_TIMER_128 = 4u << 16;
constexpr uint32_t FF_MODE2_GS_TIMER_224 = 224u << 24;
constexpr uint32_t HIZ_CHICKEN = 0x7018;
constexpr uint32_t HZ_DEPTH_TEST_LE_GE_OPT_DISABLE = 1u << 13;
constexpr uint32_t COMMON_SLICE_CHICKEN4 = 0x7300;
constexpr uint32_t DISABLE_TDC_LOAD_BALANCING_CALC = 1u << 6;
constexpr uint32_t GEN8_WM_CHICKEN2 = 0x5584;
constexpr uint32_t WAIT_ON_DEPTH_STALL_DONE_DISABLE = 1u << 5;

// __intel_engine_init_ctx_wa: gen12_ctx_gt_fake_wa_init (BLIT_CCTL on the
// copy engine) and, on the render engine, gen12_ctx_workarounds_init.
// GEN12_FF_MODE2 is written whole (clear ~0) and not checked (Wa_1608008084:
// it reads back wrong).
inline uint32_t gen12ContextWorkarounds(Workaround* out, uint8_t engineClass, uint32_t base) {
    uint32_t n = 0;
    if (engineClass == COPY_ENGINE_CLASS) {
        n = waAdd(out, n, waWriteClrSet(blitCctl(base), BLIT_CCTL_MASK,
                                        blitCctlMocs(GEN12_MOCS_UC_INDEX, GEN12_MOCS_UC_INDEX)));
    }
    if (engineClass != RENDER_CLASS) {
        return n;
    }
    n = waAdd(out, n, waMaskedEn(GEN11_COMMON_SLICE_CHICKEN3, GEN12_DISABLE_CPS_AWARE_COLOR_PIPE));
    n = waAdd(out, n, waMaskedField(GEN8_CS_CHICKEN1, GEN9_PREEMPT_GPGPU_LEVEL_MASK,
                                    GEN9_PREEMPT_GPGPU_THREAD_GROUP_LEVEL));
    n = waAdd(out, n, waWriteClrSet(GEN12_FF_MODE2, ~0u, FF_MODE2_TDS_TIMER_128 | FF_MODE2_GS_TIMER_224));
    n = waAdd(out, n, waMaskedEn(HIZ_CHICKEN, HZ_DEPTH_TEST_LE_GE_OPT_DISABLE));
    n = waAdd(out, n, waMaskedEn(COMMON_SLICE_CHICKEN4, DISABLE_TDC_LOAD_BALANCING_CALC));
    n = waAdd(out, n, waWriteOr(GEN8_WM_CHICKEN2, WAIT_ON_DEPTH_STALL_DONE_DISABLE));
    return n;
}

inline bool gen12WaUnverified(const Workaround& w) {
    return w.reg == GEN12_FF_MODE2 || w.reg == GEN7_MISCCPCTL;
}

// intel_engine_emit_ctx_wa's value for one entry: the set bits for a masked
// register or one written whole, else the register's current value (read
// by the caller) with the bits changed.
inline uint32_t gen12ContextWaValue(const Workaround& w, uint32_t current) {
    if (w.masked || (w.clear | w.set) == ~0u) {
        return w.set;
    }
    return (current & ~w.clear) | w.set;
}

// tgl_whitelist_build (with allow_read_ctx_timestamp), the entries sorted
// as _wa_add sorts them: by the value with its flags.
constexpr uint32_t RING_FORCE_TO_NONPRIV_ACCESS_RD = 1u << 28;
constexpr uint32_t RING_FORCE_TO_NONPRIV_RANGE_4 = 1u << 0;
constexpr uint32_t RING_FORCE_TO_NONPRIV_DENY = 1u << 30;
constexpr uint32_t RING_FORCE_TO_NONPRIV_ADDRESS_MASK = 0x03FFFFFCu;   // REG_GENMASK(25, 2)
// intel_engine_regs.h: RANGE_MASK | ACCESS_MASK | DENY.
constexpr uint32_t RING_FORCE_TO_NONPRIV_MASK_VALID = 0x3u | 0x3u << 28 | RING_FORCE_TO_NONPRIV_DENY;
// The bits a slot reads back: the register and its flags.
constexpr uint32_t RING_FORCE_TO_NONPRIV_READBACK = RING_FORCE_TO_NONPRIV_ADDRESS_MASK | RING_FORCE_TO_NONPRIV_MASK_VALID;
constexpr uint32_t PS_INVOCATION_COUNT = 0x2348;
constexpr uint32_t GEN7_COMMON_SLICE_CHICKEN1 = 0x7010;

inline uint32_t gen12Whitelist(uint32_t* out, uint32_t base, bool render) {
    if (!render) {
        out[0] = base + RING_CTX_TIMESTAMP_REL | RING_FORCE_TO_NONPRIV_ACCESS_RD;
        return 1;
    }
    out[0] = GEN7_COMMON_SLICE_CHICKEN1;
    out[1] = HIZ_CHICKEN;
    out[2] = GEN11_COMMON_SLICE_CHICKEN3;
    out[3] = PS_INVOCATION_COUNT | RING_FORCE_TO_NONPRIV_ACCESS_RD | RING_FORCE_TO_NONPRIV_RANGE_4;
    return 4;
}

// Fuses (intel_sseu.c gen12_sseu_info_init, gen11_compute_sseu_info;
// i915_query.c fill_topology_info) --------------------------------------------

constexpr uint32_t GEN11_EU_DISABLE = 0x9134;
constexpr uint32_t GEN11_GT_SLICE_ENABLE = 0x9138;
constexpr uint32_t GEN12_GT_GEOMETRY_DSS_ENABLE = 0x913c;
constexpr uint32_t kGen12MaxSlices = 1;
constexpr uint32_t kGen12MaxSubslices = 6;
constexpr uint32_t kGen12MaxEusPerSubslice = 16;

struct Gen12Sseu {
    uint8_t sliceEnable;    // GEN11_GT_SLICE_ENABLE as read (expected 1)
    uint8_t sliceMask;      // always 1
    uint8_t dssMask;        // subslices (DSS) of slice 0
    uint16_t euMask;        // the EUs of every DSS
    uint32_t euPerDss;
    uint32_t euTotal;
};

inline uint32_t popcount32(uint32_t v) {
    uint32_t n = 0;
    while (v) {
        v &= v - 1;
        ++n;
    }
    return n;
}

inline Gen12Sseu decodeGen12Sseu(uint32_t sliceEnable, uint32_t dssEnable, uint32_t euDisable) {
    Gen12Sseu s = {};
    s.sliceEnable = static_cast<uint8_t>(sliceEnable & 0xff);
    s.sliceMask = 1;
    s.dssMask = static_cast<uint8_t>(dssEnable & ((1u << kGen12MaxSubslices) - 1));
    const uint8_t euEnFuse = static_cast<uint8_t>(~(euDisable & 0xff));
    for (uint32_t eu = 0; eu < kGen12MaxEusPerSubslice / 2; ++eu) {
        if (euEnFuse & (1u << eu)) {
            s.euMask = static_cast<uint16_t>(s.euMask | (1u << (eu * 2)) | (1u << (eu * 2 + 1)));
        }
    }
    s.euPerDss = popcount32(s.euMask);
    s.euTotal = s.euPerDss * popcount32(s.dssMask);
    return s;
}

// intel_sseu_make_rpcs: Gen12 has slice power gating only, one slice.
constexpr uint32_t GEN11_RPCS_S_CNT_SHIFT = 12;
inline uint32_t gen12Rpcs(const Gen12Sseu& s) {
    return GEN8_RPCS_ENABLE | GEN8_RPCS_S_CNT_ENABLE | (popcount32(s.sliceMask) << GEN11_RPCS_S_CNT_SHIFT);
}

// DRM_I915_QUERY_TOPOLOGY_INFO: the header, the slice mask, one subslice
// byte per slice, two EU bytes (low first) per subslice.
constexpr uint32_t kGen12TopologyBytes = 16 + 1 + kGen12MaxSlices + kGen12MaxSlices * kGen12MaxSubslices * 2;

inline uint32_t encodeGen12Topology(const Gen12Sseu& s, uint8_t* out, uint32_t room) {
    if (!out || room < kGen12TopologyBytes) {
        return kGen12TopologyBytes;
    }
    for (uint32_t i = 0; i < kGen12TopologyBytes; ++i) {
        out[i] = 0;
    }
    const uint16_t header[8] = {
        0, kGen12MaxSlices, kGen12MaxSubslices, kGen12MaxEusPerSubslice,
        1,                                      // subslice_offset
        1,                                      // subslice_stride
        static_cast<uint16_t>(1 + kGen12MaxSlices),   // eu_offset
        2,                                      // eu_stride
    };
    for (uint32_t i = 0; i < 8; ++i) {
        out[i * 2] = static_cast<uint8_t>(header[i]);
        out[i * 2 + 1] = static_cast<uint8_t>(header[i] >> 8);
    }
    uint8_t* data = out + 16;
    data[0] = s.sliceMask;
    data[1] = s.dssMask;
    for (uint32_t ss = 0; ss < kGen12MaxSubslices; ++ss) {
        if (s.dssMask & (1u << ss)) {
            data[2 + ss * 2] = static_cast<uint8_t>(s.euMask);
            data[2 + ss * 2 + 1] = static_cast<uint8_t>(s.euMask >> 8);
        }
    }
    return kGen12TopologyBytes;
}

// The command streamer's timestamp clock (intel_gt_clock_utils.c
// gen11_read_clock_frequency, gen11_get_crystal_clock_freq,
// read_reference_ts_freq) --------------------------------------------------------

constexpr uint32_t CTC_MODE = 0xa26c;
constexpr uint32_t GEN9_TIMESTAMP_OVERRIDE = 0x44074;
constexpr uint32_t RPM_CONFIG0 = 0xd00;

inline uint32_t gen11ClockFrequency(uint32_t ctcMode, uint32_t rpmConfig0, uint32_t tsOverride) {
    if ((ctcMode & 1u) == 1u) {   // CTC_SOURCE_DIVIDE_LOGIC
        const uint32_t base = ((tsOverride & 0x3FFu) + 1) * 1000000u;
        const uint32_t frac = 1000000u / (((tsOverride >> 12) & 0xFu) + 1);
        return base + frac;
    }
    uint32_t f = 0;
    switch ((rpmConfig0 >> 3) & 0x7u) {
    case 0: f = 24000000u; break;
    case 1: f = 19200000u; break;
    case 2: f = 38400000u; break;
    case 3: f = 25000000u; break;
    default: return 0;
    }
    return f >> (3 - ((rpmConfig0 >> 1) & 0x3u));
}

// RPS (intel_rps.c gen6_rps_init / intel_rps_read_actual_frequency, Gen12
// without SLPC): RP0 and RPn from RP_STATE_CAP, RPe from
// GEN10_FREQ_INFO_REC, each times GEN9_FREQ_SCALER; the actual frequency in
// GEN12_RPSTAT1 bits 19:11 (GEN12_CAGF_MASK). No RC_VIDEO_FREQ (Gen9 only).
constexpr uint32_t GEN10_FREQ_INFO_REC = 0x145ef0;
constexpr uint32_t GEN12_RPSTAT1 = 0x1381b4;
inline uint32_t gen12RpeUnits(uint32_t freqInfoRec) { return ((freqInfoRec >> 8) & 0xff) * 3; }
inline uint32_t gen12Cagf(uint32_t rpstat1) { return (rpstat1 >> 11) & 0x1ff; }

// The private PAT (intel_gtt.c tgl_setup_private_ppat): GEN12_PAT_INDEX(i),
// 0 WB, 1 WC, 2 WT, 3 UC, 4-7 WB. A PPGTT entry selects index PAT0 | PAT1 <<
// 1 | PAT2 << 2 from bits 3, 4 and 7 (gen12_pte_encode), so ppgttPte's
// cached (bit 7: index 4) and uncached (bits 3|4: index 3) mean the same as
// on Gen9.
constexpr uint32_t gen12PatIndex(uint32_t i) { return 0x4800 + 4 * i; }
inline constexpr uint32_t kGen12PrivatePat[8] = {
    static_cast<uint32_t>(GEN8_PPAT_WB), static_cast<uint32_t>(GEN8_PPAT_WC), static_cast<uint32_t>(GEN8_PPAT_WT),
    static_cast<uint32_t>(GEN8_PPAT_UC), static_cast<uint32_t>(GEN8_PPAT_WB), static_cast<uint32_t>(GEN8_PPAT_WB),
    static_cast<uint32_t>(GEN8_PPAT_WB), static_cast<uint32_t>(GEN8_PPAT_WB),
};

// Stolen memory (early-quirks.c gen11_stolen_base): BDSM is 64 bits at
// PCI 0xC0/0xC4 on Gen11+; the size still comes from GGC (gen9_stolen_size).
constexpr uint16_t PCI_BDSM_GEN11_LO = 0xC0;
constexpr uint16_t PCI_BDSM_GEN11_HI = 0xC4;
inline uint64_t decodeBdsm64(uint32_t lo, uint32_t hi) {
    return (static_cast<uint64_t>(hi) << 32) | (lo & 0xFFF00000u);
}

// Display: PLANE_STRIDE's stride field is bits 11:0 from display version 11
// (PLANE_STRIDE__MASK in skl_universal_plane_regs.h), 9:0 before.
constexpr uint32_t GEN12_PLANE_STRIDE_MASK = 0xFFF;

} // namespace intel_gen9
