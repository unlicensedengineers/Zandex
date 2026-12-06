// Host-side tests of the Intel Gen12 (Xe-LP) driver's pure logic
// (include/graphics/intel_gen12_logic.hpp). Every expected value is written
// out by hand from Linux's i915 (the file and function are named at each
// check), not computed with the code under test.

#include <graphics/intel_gen12_logic.hpp>

#include <cstdio>
#include <cstring>

using namespace intel_gen9;

bool lookupGen9Absent();

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const char* what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("FAIL: %s\n", what);
    }
}

void checkEq(uint64_t got, uint64_t want, const char* what) {
    if (got != want) {
        std::printf("FAIL: %s: got 0x%llx, want 0x%llx\n", what, static_cast<unsigned long long>(got),
                    static_cast<unsigned long long>(want));
        ++g_fail;
    } else {
        ++g_pass;
    }
}

// pciids.h, i915_pci.c, intel_uc.c uc_expand_default_options.
void testDevices() {
    checkEq(sizeof(kGen12Devices) / sizeof(kGen12Devices[0]), 3 + 8 + 6 + 8 + 8 + 18 + 5 + 5 + 5,
            "every TGL/RKL/ADL-S/RPL-S/ADL-P/ADL-N/RPL-U/RPL-P id");
    const Gen12DeviceInfo* d = lookupGen12Device(0x8086, 0x9A49);
    check(d && d->platform == Gen12Platform::TigerLake && d->sub == Gen12Sub::TigerLakeUY, "9A49 is TGL UY");
    d = lookupGen12Device(0x8086, 0x9A60);
    check(d && d->platform == Gen12Platform::TigerLake && d->sub == Gen12Sub::None, "9A60 is TGL GT1");
    d = lookupGen12Device(0x8086, 0x4C8A);
    check(d && d->platform == Gen12Platform::RocketLake, "4C8A is RKL");
    d = lookupGen12Device(0x8086, 0x4680);
    check(d && d->platform == Gen12Platform::AlderLakeS && !gen12LinuxDefaultsToGuc(*d), "4680 ADL-S, execlists in Linux");
    d = lookupGen12Device(0x8086, 0xA780);
    check(d && d->platform == Gen12Platform::AlderLakeS && d->sub == Gen12Sub::RaptorLakeS && gen12LinuxDefaultsToGuc(*d),
          "A780 RPL-S uses adl_s_info, GuC by default");
    d = lookupGen12Device(0x8086, 0x46A6);
    check(d && d->platform == Gen12Platform::AlderLakeP && gen12LinuxDefaultsToGuc(*d), "46A6 ADL-P, GuC by default");
    d = lookupGen12Device(0x8086, 0x46D1);
    check(d && d->platform == Gen12Platform::AlderLakeP && d->sub == Gen12Sub::AlderLakeN, "46D1 ADL-N on adl_p_info");
    d = lookupGen12Device(0x8086, 0xA7A0);
    check(d && d->platform == Gen12Platform::AlderLakeP && d->sub == Gen12Sub::RaptorLakeP, "A7A0 RPL-P");
    d = lookupGen12Device(0x8086, 0xA721);
    check(d && d->sub == Gen12Sub::RaptorLakeU, "A721 RPL-U");
    check(!gen12LinuxDefaultsToGuc(*lookupGen12Device(0x8086, 0x9A40)), "TGL: execlists in Linux");
    check(!gen12LinuxDefaultsToGuc(*lookupGen12Device(0x8086, 0x4C80)), "RKL: execlists in Linux");
    check(lookupGen12Device(0x8086, 0x1912) == nullptr, "HD 530 is not Gen12");
    check(lookupGen12Device(0x10DE, 0x9A49) == nullptr, "another vendor");
    check(lookupGen9Absent(), "no Gen12 id is in the Gen9 table");
    // tgl_info/adl_s_info/adl_p_info: RCS0|BCS0|VECS0|VCS0|VCS2; rkl_info without VCS2.
    checkEq(gen12EngineMask(Gen12Platform::TigerLake), 0x1f, "TGL engines");
    checkEq(gen12EngineMask(Gen12Platform::RocketLake), 0x17, "RKL engines (no VCS2)");
    checkEq(gen12DisplayVersion(Gen12Platform::AlderLakeP), 13, "ADL-P is display 13");
    checkEq(gen12DisplayVersion(Gen12Platform::AlderLakeS), 12, "ADL-S is display 12");
}

}  // namespace

bool lookupGen9Absent() {
    for (const Gen12DeviceInfo& d : kGen12Devices) {
        if (lookupDevice(0x8086, d.deviceId) != nullptr) {
            return false;
        }
    }
    return true;
}

namespace {

// intel_uncore.c (__gen12_fw_ranges, intel_uncore_fw_domains_init) and
// intel_gt_regs.h (FORCEWAKE_*).
void testForcewake() {
    checkEq(kGen12FwDomains[0].set, 0xa188, "FORCEWAKE_GT_GEN9");
    checkEq(kGen12FwDomains[0].ack, 0x130044, "FORCEWAKE_ACK_GT_GEN9");
    checkEq(kGen12FwDomains[1].set, 0xa278, "FORCEWAKE_RENDER_GEN9");
    checkEq(kGen12FwDomains[1].ack, 0x0d84, "FORCEWAKE_ACK_RENDER_GEN9");
    checkEq(kGen12FwDomains[2].set, 0xa540, "FORCEWAKE_MEDIA_VDBOX_GEN11(0)");
    checkEq(kGen12FwDomains[2].ack, 0x0d50, "FORCEWAKE_ACK_MEDIA_VDBOX_GEN11(0)");
    checkEq(kGen12FwDomains[3].set, 0xa548, "FORCEWAKE_MEDIA_VDBOX_GEN11(2)");
    checkEq(kGen12FwDomains[3].ack, 0x0d58, "FORCEWAKE_ACK_MEDIA_VDBOX_GEN11(2)");
    checkEq(kGen12FwDomains[4].set, 0xa560, "FORCEWAKE_MEDIA_VEBOX_GEN11(0)");
    checkEq(kGen12FwDomains[4].ack, 0x0d70, "FORCEWAKE_ACK_MEDIA_VEBOX_GEN11(0)");
    checkEq(GEN12_FW_RESET_BITS, 0xefff, "fw_domains_reset on Gen12");
    bool contiguous = kGen12FwRanges[0].start == 0;
    for (size_t i = 1; i < sizeof(kGen12FwRanges) / sizeof(kGen12FwRanges[0]); ++i) {
        contiguous = contiguous && kGen12FwRanges[i].start == kGen12FwRanges[i - 1].end + 1;
    }
    check(contiguous, "the ranges are sorted and leave no gap");
    checkEq(gen12FwDomainsFor(0x2034), FW_RENDER, "RCS ring head: render");
    checkEq(gen12FwDomainsFor(0x22034), FW_GT, "BCS ring head: GT");
    checkEq(gen12FwDomainsFor(0x1c0034), FW_VDBOX0, "VCS0 ring head: VDBOX0");
    checkEq(gen12FwDomainsFor(0x1d0034), FW_VDBOX2, "VCS2: VDBOX2");
    checkEq(gen12FwDomainsFor(0x1ca01c), FW_VEBOX0, "VECS0's SFC lock: VEBOX0");
    checkEq(gen12FwDomainsFor(0x9140), FW_GT, "the media fuse: GT");
    checkEq(gen12FwDomainsFor(0x9550), FW_RENDER, "DFR chicken: render");
    checkEq(gen12FwDomainsFor(0x4000), FW_GT, "global MOCS: GT");
    checkEq(gen12FwDomainsFor(0xb020), FW_RENDER, "L3CC: render");
    checkEq(gen12FwDomainsFor(0xe4f4), FW_RENDER, "ROW_CHICKEN2: render");
    checkEq(gen12FwDomainsFor(0x190010), 0, "the master interrupt needs none");
    checkEq(gen12FwDomainsFor(0xfdc), 0, "MCR selector: none");
    checkEq(gen12FwDomainsFor(0x4208), FW_GT, "CCS AUX_INV: GT");
    checkEq(gen12VdboxEnabled(0x00000002), 0xfd, "VDBOX disable bit 1 -> VCS1 off");
    checkEq(gen12VeboxEnabled(0x00000000), 0xf, "no VEBOX fused off");
}

// intel_gt_regs.h, intel_gt_irq.c.
void testInterrupts() {
    checkEq(GEN11_GFX_MSTR_IRQ, 0x190010, "GEN11_GFX_MSTR_IRQ");
    checkEq(gen11GtIntrDw(1), 0x19001c, "GEN11_GT_INTR_DW(1)");
    checkEq(gen11IirRegSelector(0), 0x190070, "GEN11_IIR_REG_SELECTOR(0)");
    checkEq(gen11IntrIdentityReg(1), 0x190064, "GEN11_INTR_IDENTITY_REG(1)");
    const uint32_t identity = 0x80000000u | (1u << 16) | (0u << 20) | 0x0101u;   // VCS0, user + ctx switch
    checkEq(gen11IntrEngineClass(identity), VIDEO_DECODE_CLASS, "identity class");
    checkEq(gen11IntrEngineInstance(0x80000000u | (3u << 16) | (2u << 20)), 2, "identity instance");
    checkEq(gen11IntrEngineIntr(identity), 0x0101, "identity bits");
    RegWrite w[16];
    const uint32_t n = gen11IrqPostinstall(w);
    checkEq(n, 9, "postinstall writes");
    checkEq(w[0].reg, 0x190030, "RENDER_COPY_INTR_ENABLE first");
    checkEq(w[0].value, 0x09090909, "dmask: user|cs error|ctx switch|semaphore, both halves");
    checkEq(w[2].reg, 0x190090, "RCS0_RSVD_INTR_MASK");
    checkEq(w[2].value, 0xF6F6FFFF, "~smask");
    checkEq(w[4].reg, 0x1900a8, "VCS0_VCS1_INTR_MASK");
    checkEq(w[4].value, 0xF6F6F6F6, "~dmask");
    checkEq(w[5].reg, 0x1900ac, "VCS2_VCS3_INTR_MASK");
    checkEq(w[6].reg, 0x1900d0, "VECS0_VECS1_INTR_MASK");
    checkEq(w[8].reg, 0x1900ec, "GPM_WGBOXPERF_INTR_MASK last");
    checkEq(gen11IrqReset(w), 13, "reset writes");
    checkEq(w[12].reg, 0x1900f0, "CRYPTO_RSVD_INTR_MASK last");
    checkEq(kGen11RingImrUnmasked, 0xFFFFF6F6, "RING_IMR: ~(enable | keep), no shift");
}

// intel_gt_regs.h (GEN11_GRDOM_*), intel_engine_regs.h (SFC), intel_reset.c.
void testReset() {
    checkEq(GEN11_GRDOM_RENDER, 0x2, "GEN11_GRDOM_RENDER");
    checkEq(GEN11_GRDOM_BLT, 0x4, "GEN11_GRDOM_BLT (bit 3 on Gen6-9)");
    checkEq(GEN11_GRDOM_MEDIA, 0x20, "GEN11_GRDOM_MEDIA");
    checkEq(GEN11_GRDOM_MEDIA3, 0x80, "GEN11_GRDOM_MEDIA3");
    checkEq(GEN11_GRDOM_VECS, 0x2000, "GEN11_GRDOM_VECS");
    checkEq(gen11VcsSfcResetBit(0), 0x20000, "GEN11_VCS_SFC_RESET_BIT(0)");
    checkEq(gen11VcsSfcResetBit(2), 0x40000, "GEN11_VCS_SFC_RESET_BIT(2)");
    checkEq(gen11VecsSfcResetBit(0), 0x20000, "GEN11_VECS_SFC_RESET_BIT(0)");
    checkEq(gen11VcsSfcForcedLock(0x1c0000), 0x1c088c, "GEN11_VCS_SFC_FORCED_LOCK(VCS0)");
    checkEq(gen11VcsSfcLockStatus(0x1c0000), 0x1c0890, "GEN11_VCS_SFC_LOCK_STATUS(VCS0)");
    checkEq(gen11VecsSfcForcedLock(0x1c8000), 0x1ca01c, "GEN11_VECS_SFC_FORCED_LOCK(VECS0)");
    checkEq(gen11VecsSfcLockAck(0x1c8000), 0x1ca018, "GEN11_VECS_SFC_LOCK_ACK(VECS0)");
    checkEq(gen11VecsSfcUsage(0x1c8000), 0x1ca014, "GEN11_VECS_SFC_USAGE(VECS0)");
    checkEq(gen12HcpSfcLockStatus(0x1c0000), 0x1c2914, "GEN12_HCP_SFC_LOCK_STATUS(VCS0)");
    checkEq(gen12MsgIdleReg(0x22000), 0x800C, "MSG_IDLE_BCS");
    checkEq(RING_FORCE_TO_NONPRIV_MASK_VALID, 0x70000003u, "RING_FORCE_TO_NONPRIV_MASK_VALID");
    checkEq(RING_FORCE_TO_NONPRIV_READBACK, 0x73FFFFFFu, "NONPRIV readback mask");
    checkEq(gen12MsgIdleReg(0x1d0000), 0x80C0, "MSG_IDLE_VCS2");
    checkEq(gen12PendingMiForceWakes(0x06000600), 0x3, "pending forcewakes: masked bits 10:9");
    checkEq(gen12PendingMiForceWakes(0x00000600), 0, "unmasked bits are not pending");
}

// intel_engine_regs.h, intel_execlists_submission.c, intel_lrc.c.
void testExeclists() {
    checkEq(elsqLo(0x2000, 0), 0x2510, "RING_EXECLIST_SQ_CONTENTS port 0 lo");
    checkEq(elsqHi(0x2000, 0), 0x2514, "port 0 hi");
    checkEq(elsqLo(0x22000, 1), 0x22518, "BCS port 1 lo");
    checkEq(0x1c0000 + RING_EXECLIST_CONTROL, 0x1c0550, "RING_EXECLIST_CONTROL(VCS0)");
    checkEq(gen11CsbPtrReset(), 0xffff0b0b, "reset_csb_pointers on 12 entries");
    checkEq(gen11CsbMmioLo(0x2000, 0), 0x2370, "CSB entry 0 in MMIO");
    checkEq(gen11CsbMmioLo(0x2000, 7), 0x23c8, "CSB entry 7 in the high block");
    const uint32_t idle = 0x7FFu << 15;
    const uint32_t ctx5 = 5u << 15;
    check(gen12CsbPromote(ctx5 | 1, idle), "idle -> context, new queue: a promotion");
    check(!gen12CsbToIdle(ctx5 | 1, idle), "... not a switch to idle");
    check(!gen12CsbPromote(idle, ctx5), "context -> idle: a completion");
    check(gen12CsbToIdle(idle, ctx5), "... leaving the engine idle");
    check(!gen12CsbToIdle(ctx5, ctx5), "a lite restore is not idle");
    // lrc_descriptor | CTX_DESC_FORCE_RESTORE, ccid (1 + tag) << 5 | instance << 16 | class << 29.
    checkEq(gen12ContextDescriptor(0x123000, 0, RENDER_CLASS, 0, true, true), 0x000000200012311Dull,
            "render, 64-bit, forced restore");
    checkEq(gen12ContextDescriptor(0x456000, 4, VIDEO_DECODE_CLASS, 0, true, false), 0x200000A000456119ull,
            "VCS0 with tag 4");
    checkEq(gen12ContextDescriptor(0x789000, 62, COPY_ENGINE_CLASS, 0, true, false) >> 32, 0x600007E0,
            "BCS, the last tag");
}

// intel_lrc.c gen12_xcs_offsets / gen12_rcs_offsets through set_offsets,
// __lrc_init_regs, lrc_update_regs.
void testContextImage() {
    static uint32_t regs[LRC_STATE_DWORDS];
    Gen12ContextSetup s = {};
    s.layout = kGen12XcsOffsets;
    s.engineBase = 0x22000;
    s.render = false;
    s.ringGgtt = 0x10000;
    s.ringBytes = 16384;
    s.head = 0;
    s.tail = 0x40;
    s.pml4 = 0x12345000;
    buildGen12ContextState(regs, s, false);
    checkEq(regs[0], 0, "NOP(1)");
    checkEq(regs[1], 0x11081019, "LRI(13) posted, CS_MMIO");
    checkEq(regs[2], 0x22244, "CONTEXT_CONTROL");
    checkEq(regs[3], 0x00090009, "restore inhibited, SAVE_INHIBIT untouched on Gen11+");
    checkEq(regs[4], 0x22034, "RING_HEAD");
    checkEq(regs[9], 0x10000, "RING_START value");
    checkEq(regs[0xb], 0x3001, "RING_CTL: 16 KiB, valid");
    checkEq(regs[0x12], 0x221c0, "BB_PER_CTX_PTR at 0x12");
    checkEq(regs[0x14], 0x221c4, "INDIRECT_CTX at 0x14");
    checkEq(regs[0x16], 0x221c8, "INDIRECT_CTX_OFFSET at 0x16");
    checkEq(regs[0x18], 0x22180, "CCID");
    checkEq(regs[0x1a], 0x222b4, "SEMAPHORE_TOKEN");
    checkEq(regs[0x21], 0x11081011, "LRI(9) posted, CS_MMIO");
    checkEq(regs[0x22], 0x223a8, "CTX_TIMESTAMP at 0x22");
    checkEq(regs[0x32], 0x22270, "PDP0_LDW");
    checkEq(regs[0x33], 0x12345000, "PML4 in PDP0");
    checkEq(regs[0x34], 0x05000001, "closed with MI_BATCH_BUFFER_END | 1");
    checkEq(regs[0x61], 0x01000000, "STOP_RING cleared through the mask (MI_MODE at 0x60)");

    s.layout = kGen12RcsOffsets;
    s.engineBase = 0x2000;
    s.render = true;
    s.rpcs = 0x80041000;
    buildGen12ContextState(regs, s, false);
    checkEq(regs[0x34], 0x11081005, "rcs: LRI(3)");
    checkEq(regs[0x35], 0x21b0, "rcs: 0x1b0");
    checkEq(regs[0x37], 0x25a8, "rcs: 0x5a8");
    checkEq(regs[0x41], 0x11080001, "rcs: LRI(1), not posted");
    checkEq(regs[0x42], 0x20c8, "R_PWR_CLK_STATE");
    checkEq(regs[0x43], 0x80041000, "its value (CTX_R_PWR_CLK_STATE)");
    checkEq(regs[0x51], 0x11081065, "rcs: LRI(51)");
    checkEq(regs[0x52], 0x2588, "rcs: 0x588");
    checkEq(regs[0x60], 0x209c, "MI_MODE at 0x60 (lrc_ring_mi_mode)");
    checkEq(regs[0x70], 0x2158, "RING_BB_OFFSET at 0x70 (lrc_ring_bb_offset)");
    checkEq(regs[0x74], 0x2600, "GPR0 at 0x74 (lrc_ring_gpr0)");
    checkEq(regs[0xb4], 0x2068, "0x068");
    checkEq(regs[0xb6], 0x2084, "CMD_BUF_CCTL at 0xb6 (lrc_ring_cmd_buf_cctl)");
    checkEq(regs[0xb8], 0, "NOP(1) after 0x084");
    checkEq(regs[0xb9], 0x05000001, "closed after NOP(1)");

    buildGen12ContextState(regs, s, true);
    checkEq(regs[3], 0x00090008, "from the default: restore allowed");
    setGen12WaBbRegs(regs, 0x40000, 128);
    checkEq(regs[0x15], 0x40002, "INDIRECT_CTX: address | cache lines");
    checkEq(regs[0x17], 0xD << 6, "GEN12_CTX_RCS_INDIRECT_CTX_OFFSET_DEFAULT << 6");
    checkEq(regs[0x13], 0x41005, "PER_CTX_BB: next page | FORCE | VALID");
    prepareGen12ContextResubmit(regs, 0x40, 0x80);
    checkEq(regs[3], 0x00090008, "resubmit: CONTEXT_CONTROL");
    checkEq(regs[5], 0x40, "resubmit: head");
    checkEq(regs[7], 0x80, "resubmit: tail");
}

// gen8_engine_cs.c gen12_emit_flush_rcs/_xcs, gen12_emit_fini_breadcrumb_*,
// gen12_emit_aux_table_inv; intel_gpu_commands.h.
void testCommands() {
    uint32_t cs[64];
    uint32_t* end = emitGen12FlushRcs(cs, false, true);
    const uint32_t flushRcs[] = {
        0x7A000204, 0x103070A1, 0x34 * 4, 0, 0, 0,         // HDC flush + caches, scratch post-sync
        0x02800101,                                         // pre-parser off
        0x7A000004, 0x20344C1C, 0x34 * 4, 0, 0, 0,         // invalidate
        0x11020001, 0x4208, 1, 0x0E01C003, 0, 0x4208, 0, 0, // AUX_INV and its wait
        0x02800100,                                         // pre-parser on
    };
    check(end - cs == sizeof(flushRcs) / 4 && memcmp(cs, flushRcs, sizeof(flushRcs)) == 0,
          "gen12_emit_flush_rcs(EMIT_INVALIDATE) with the aux invalidation");
    end = emitGen12FlushRcs(cs, true, false);
    checkEq(end - cs, 6, "a flush alone is one PIPE_CONTROL");
    checkEq(cs[1], 0x183070A1, "... with FLUSH_L3");

    end = emitGen12FlushXcs(cs, 0x1c0000, VIDEO_DECODE_CLASS, true);
    const uint32_t flushVcs[] = {
        0x02800101, 0x13244082, 0x34 * 4, 0, 0,
        0x11020001, 0x4218, 1, 0x0E01C003, 0, 0x4218, 0, 0, 0x02800100,
    };
    check(end - cs == sizeof(flushVcs) / 4 && memcmp(cs, flushVcs, sizeof(flushVcs)) == 0,
          "gen12_emit_flush_xcs on VCS0 (TLB + BSD invalidation)");
    end = emitGen12FlushXcs(cs, 0x22000, COPY_ENGINE_CLASS, true);
    checkEq(cs[1], 0x13254002, "copy engine: MI_FLUSH_DW_CCS too");
    checkEq(cs[6], 0x4248, "GEN12_BCS0_AUX_INV");

    end = emitGen12Breadcrumb(cs, false, 7, 0x1040);
    const uint32_t xcs[] = {0x13000002, 0, 0, 0, 0x13004002, 0x1044, 0, 7, 0x01000000, 0x04000001, 0x02800000, 0};
    check(end - cs == sizeof(xcs) / 4 && memcmp(cs, xcs, sizeof(xcs)) == 0, "gen12_emit_fini_breadcrumb_xcs");
    end = emitGen12Breadcrumb(cs, true, 9, 0x1040);
    const uint32_t rcs[] = {
        0x7A000204, 0x181430A1, 0, 0, 0, 0,
        0x7A000004, 0x01104080, 0x1040, 0, 9, 0,
        0x01000000, 0x04000001, 0x02800000, 0,
    };
    check(end - cs == sizeof(rcs) / 4 && memcmp(cs, rcs, sizeof(rcs)) == 0, "gen12_emit_fini_breadcrumb_rcs");

    uint32_t wa[64] = {};
    end = emitGen12IndirectCtx(wa, 0x101000, 0x2000, true);
    const uint32_t indirectRcs[] = {
        0x14C80002, 0x600, 0x10108C, 0,
        0x150C0001, 0x600, 0x3a8,
        0x150C0001, 0x600, 0x3a8,
        0x14C80002, 0x600, 0x1012DC, 0,
        0x150C0001, 0x600, 0x84,
        0x14C80002, 0x600, 0x1011D4, 0,
        0x11020001, 0x4208, 1, 0x0E01C003, 0, 0x4208, 0, 0,
        0x11000001, 0x20d8, 0x00400040,
    };
    check(end - wa == sizeof(indirectRcs) / 4 && memcmp(wa, indirectRcs, sizeof(indirectRcs)) == 0,
          "gen12_emit_indirect_ctx_rcs (timestamp, cmd_buf, scratch, aux, Wa_18022495364)");
    end = emitGen12IndirectCtx(wa, 0x201000, 0x1c0000, false);
    checkEq(end - wa, 32, "xcs: 22 dwords padded to two cache lines");
    checkEq(wa[10], 0x14C80002, "xcs: restore_scratch after the timestamp");
    checkEq(wa[15], 0x4218, "xcs: GEN12_VD0_AUX_INV");
    checkEq(wa[22], 0, "padding is MI_NOOP");
    end = emitGen12PredicateDisableWa(wa);
    checkEq(end - wa, 7, "setup_predicate_disable_wa");
}

// intel_mocs.c.
void testMocs() {
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 2), 0x37, "2: LE_3_WB | LE_TC_1_LLC | LE_LRUM(3)");
    checkEq(gen12MocsL3(Gen12Platform::TigerLake, 2), 0x30, "2: L3_3_WB");
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 3), 0x5, "3: LE_1_UC | LE_TC_1_LLC");
    checkEq(gen12MocsL3(Gen12Platform::TigerLake, 3), 0x10, "3: L3_1_UC");
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 1), 0, "TGL 1: LE_0_PAGETABLE");
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 0), 0, "TGL unused -> I915_MOCS_PTE");
    checkEq(gen12MocsL3(Gen12Platform::TigerLake, 30), 0x10, "TGL unused L3 -> L3_1_UC");
    checkEq(gen12MocsControl(Gen12Platform::AlderLakeS, 0), 0x37, "ADL unused -> entry 2");
    checkEq(gen12MocsControl(Gen12Platform::AlderLakeP, 1), 0x37, "ADL entry 1 is unused too");
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 16), 0x4005, "16: UC | SCF(1)");
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 18), 0x60037, "18: SSE(3)");
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 22), 0x3B7, "22: RSC(1) | SCC(3)");
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 23), 0x7B7, "23: RSC(1) | SCC(7)");
    checkEq(gen12MocsControl(Gen12Platform::TigerLake, 11), 0x77, "11: AOM(1)");
    checkEq(gen12MocsL3(Gen12Platform::TigerLake, 49), 0x30, "49: UC, L3 WB");
    checkEq(gen12MocsL3Register(Gen12Platform::TigerLake, 0), 0x00100010, "TGL LNCFCMOCS0");
    checkEq(gen12MocsL3Register(Gen12Platform::AlderLakeP, 0), 0x00300030, "ADL LNCFCMOCS0");
    checkEq(gen12MocsL3Register(Gen12Platform::TigerLake, 1), 0x00100030, "LNCFCMOCS1: entries 2, 3");
    checkEq(gen12MocsL3Register(Gen12Platform::TigerLake, 31), 0x00100010, "LNCFCMOCS31: 62, 63");
}

const Workaround* findWa(const Workaround* list, uint32_t n, uint32_t reg) {
    for (uint32_t i = 0; i < n; ++i) {
        if (list[i].reg == reg) {
            return &list[i];
        }
    }
    return nullptr;
}

// intel_workarounds.c.
void testWorkarounds() {
    Workaround w[kGen12MaxWorkarounds];
    uint32_t unverified = 0;
    uint32_t n = gen12GtWorkarounds(w, 0x3c, 0x5, &unverified);
    checkEq(n, 5, "GT list: MCR, MISCCPCTL, DFR, two VDBOX clock gates");
    checkEq(w[0].reg, 0xfdc, "sorted: GEN8_MCR_SELECTOR first");
    checkEq(w[0].clear, 0x7f000000, "GEN11_MCR_SLICE_MASK | GEN11_MCR_SUBSLICE_MASK");
    checkEq(w[0].set, 0x02000000, "steered to slice 0, DSS 2 (the lowest of 0x3c)");
    checkEq(w[1].reg, 0x9424, "GEN7_MISCCPCTL");
    checkEq(w[1].clear, 0x2, "GEN12_DOP_CLOCK_GATE_RENDER_ENABLE cleared");
    checkEq(unverified, 0x9424, "... and not checked");
    checkEq(w[2].reg, 0x9550, "GEN10_DFR_RATIO_EN_AND_CHICKEN");
    checkEq(w[2].set, 0x200, "DFR_DISABLE");
    checkEq(w[3].reg, 0x1c3f10, "VDBOX_CGCTL3F10(VCS0)");
    checkEq(w[3].set, 0x400000, "IECPUNIT_CLKGATE_DIS");
    checkEq(w[4].reg, 0x1d3f10, "VDBOX_CGCTL3F10(VCS2)");
    checkEq(gen12GtWorkarounds(w, 0x1, 0x1, nullptr), 4, "RKL: VCS0 only");

    n = gen12EngineWorkarounds(w, Gen12Platform::TigerLake, 0x2000, true);
    checkEq(n, 9, "TGL render engine list");
    const uint32_t order[] = {0x2050, 0x20a0, 0x20c4, 0x20e0, 0x20ec, 0xb004, 0xe18c, 0xe48c, 0xe4f4};
    bool sorted = true;
    for (uint32_t i = 0; i < 9; ++i) {
        sorted = sorted && w[i].reg == order[i];
    }
    check(sorted, "render list sorted by register");
    checkEq(findWa(w, n, 0x2050)->set, 0x10801080, "RING_PSMI_CTL masked enable bits 7, 12");
    checkEq(findWa(w, n, 0x20a0)->set, 0x80000, "GEN12_FF_TESSELATION_DOP_GATE_DISABLE");
    checkEq(findWa(w, n, 0x20c4)->set, 0x3fff0306, "RING_CMD_CCTL: MOCS 3 for reads and writes");
    checkEq(findWa(w, n, 0x20e0)->set, 0x40004000, "GEN9_FFSC_PERCTX_PREEMPT_CTRL");
    checkEq(findWa(w, n, 0x20ec)->set, 0x00020002, "FF_DOP_CLOCK_GATE_DISABLE");
    checkEq(findWa(w, n, 0xb004)->clear, 0x80, "GEN12_BUS_HASH_CTL_BIT_EXC cleared");
    checkEq(findWa(w, n, 0xe18c)->set, 0x80018001, "SAMPLER_MODE merged: bits 0 and 15");
    checkEq(findWa(w, n, 0xe48c)->set, 0x02000200, "GEN12_DISABLE_TDL_PUSH");
    checkEq(findWa(w, n, 0xe4f4)->set, 0x41004100, "ROW_CHICKEN2 merged: bits 8 and 14");
    checkEq(gen12EngineWorkarounds(w, Gen12Platform::AlderLakeS, 0x2000, true), 8, "ADL-S: no PSMI entry");
    n = gen12EngineWorkarounds(w, Gen12Platform::TigerLake, 0x1c0000, false);
    checkEq(n, 1, "VCS0: RING_CMD_CCTL only");
    checkEq(w[0].reg, 0x1c00c4, "RING_CMD_CCTL(VCS0)");

    n = gen12ContextWorkarounds(w, RENDER_CLASS, 0x2000);
    checkEq(n, 6, "render context list");
    checkEq(w[0].reg, 0x2580, "GEN8_CS_CHICKEN1 first");
    checkEq(w[0].set, 0x00060002, "thread-group preemption");
    checkEq(w[1].reg, 0x5584, "GEN8_WM_CHICKEN2");
    checkEq(w[1].set, 0x20, "WAIT_ON_DEPTH_STALL_DONE_DISABLE");
    checkEq(w[2].reg, 0x6604, "GEN12_FF_MODE2");
    checkEq(w[2].set, 0xE0040000, "TDS timer 128, GS timer 224");
    check(gen12WaUnverified(w[2]), "FF_MODE2 is not read back");
    checkEq(gen12ContextWaValue(w[2], 0x12345678), 0xE0040000, "written whole");
    checkEq(gen12ContextWaValue(w[1], 0x1), 0x21, "WM_CHICKEN2 read-modify-write");
    checkEq(w[3].set, 0x20002000, "HZ_DEPTH_TEST_LE_GE_OPT_DISABLE");
    checkEq(w[4].set, 0x00400040, "DISABLE_TDC_LOAD_BALANCING_CALC");
    checkEq(w[5].reg, 0x7304, "GEN11_COMMON_SLICE_CHICKEN3");
    checkEq(w[5].set, 0x02000200, "GEN12_DISABLE_CPS_AWARE_COLOR_PIPE");
    n = gen12ContextWorkarounds(w, COPY_ENGINE_CLASS, 0x22000);
    checkEq(n, 1, "copy engine context list");
    checkEq(w[0].reg, 0x22204, "BLIT_CCTL");
    checkEq(w[0].clear, 0x7f7f, "BLIT_CCTL_MASK");
    checkEq(w[0].set, 0x0606, "BLIT_CCTL_MOCS(3, 3)");
    checkEq(gen12ContextWorkarounds(w, VIDEO_DECODE_CLASS, 0x1c0000), 0, "video: none");

    uint32_t list[12];
    checkEq(gen12Whitelist(list, 0x2000, true), 4, "render whitelist");
    checkEq(list[0], 0x7010, "GEN7_COMMON_SLICE_CHICKEN1");
    checkEq(list[1], 0x7018, "HIZ_CHICKEN");
    checkEq(list[2], 0x7304, "GEN11_COMMON_SLICE_CHICKEN3");
    checkEq(list[3], 0x10002349, "PS_INVOCATION_COUNT, read, range 4 (sorted last)");
    checkEq(gen12Whitelist(list, 0x22000, false), 1, "copy whitelist");
    checkEq(list[0], 0x100223a8, "RING_CTX_TIMESTAMP(BCS) read-only");
}

// intel_sseu.c, i915_query.c, intel_gt_clock_utils.c, intel_rps.c, intel_gtt.c.
void testFusesClockPat() {
    Gen12Sseu s = decodeGen12Sseu(0x1, 0x3f, 0x00);
    checkEq(s.euMask, 0xffff, "no EU pair fused off");
    checkEq(s.euTotal, 96, "TGL GT2: 6 DSS x 16 EUs");
    s = decodeGen12Sseu(0x1, 0x03, 0x0f);
    checkEq(s.euMask, 0xff00, "pairs 0-3 fused off");
    checkEq(s.euTotal, 16, "2 DSS x 8 EUs");
    checkEq(gen12Rpcs(s), 0x80041000, "RPCS: enable, slice count enable, 1 slice");
    uint8_t topo[64];
    checkEq(encodeGen12Topology(s, topo, sizeof(topo)), 30, "topology: 16 + 1 + 1 + 12 bytes");
    const uint8_t header[16] = {0, 0, 1, 0, 6, 0, 16, 0, 1, 0, 1, 0, 2, 0, 2, 0};
    check(memcmp(topo, header, 16) == 0, "header: 1 slice, 6 subslices, 16 EUs, strides 1 and 2");
    checkEq(topo[16], 1, "slice mask");
    checkEq(topo[17], 0x03, "subslice mask");
    checkEq(topo[18] | topo[19] << 8, 0xff00, "DSS 0's EUs, low byte first");
    checkEq(topo[22], 0, "DSS 2 absent");

    checkEq(gen11ClockFrequency(0, 0x0, 0), 3000000, "24 MHz crystal, shift 0");
    checkEq(gen11ClockFrequency(0, (2 << 3) | (3 << 1), 0), 38400000, "38.4 MHz, shift 3");
    checkEq(gen11ClockFrequency(0, (1 << 3) | (2 << 1), 0), 9600000, "19.2 MHz, shift 2");
    checkEq(gen11ClockFrequency(1, 0, 0x18), 26000000, "TIMESTAMP_OVERRIDE: 25 MHz + 1 MHz");
    checkEq(gen12Cagf(0x7f << 11), 0x7f, "GEN12_CAGF_MASK bits 19:11");
    checkEq(gen12RpeUnits(0x1200), 54, "RPe x GEN9_FREQ_SCALER");

    checkEq(gen12PatIndex(0), 0x4800, "GEN12_PAT_INDEX(0)");
    checkEq(gen12PatIndex(7), 0x481c, "GEN12_PAT_INDEX(7)");
    const uint32_t pat[8] = {3, 1, 2, 0, 3, 3, 3, 3};   // WB WC WT UC WB WB WB WB
    check(memcmp(kGen12PrivatePat, pat, sizeof(pat)) == 0, "tgl_setup_private_ppat");
    checkEq(kGen12PrivatePat[(ppgttPte(0x1000, true) >> 7 & 1) << 2], 3, "a cached PTE selects WB");
    checkEq(kGen12PrivatePat[(ppgttPte(0x1000, false) >> 3) & 3], 0, "an uncached PTE selects UC");
    checkEq(decodeBdsm64(0x7C000001, 0x1), 0x17C000000ull, "gen11_stolen_base");

    const DisplayMode wide = interpretPlane(0x84000000, 0x500, (2559u << 16) | 1439u, 0, 2560, 1440, 0,
                                            GEN12_PLANE_STRIDE_MASK);
    checkEq(wide.stride, 0x500 * 64, "a stride above 1023 units on display 12");
    const DisplayMode gen9 = interpretPlane(0x84000000, 0x500, (2559u << 16) | 1439u, 0, 2560, 1440, 0);
    checkEq(gen9.stride, 0x100 * 64, "Gen9 keeps its 10-bit field (0x500 & 0x3FF)");
}

} // namespace

int main() {
    testDevices();
    testForcewake();
    testInterrupts();
    testReset();
    testExeclists();
    testContextImage();
    testCommands();
    testMocs();
    testWorkarounds();
    testFusesClockPat();
    std::printf("[i915-gen12-fixtures] SCORE pass=%d total=%d fail=%d\n", g_pass, g_pass + g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}
