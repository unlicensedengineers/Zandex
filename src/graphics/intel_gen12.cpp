// Gen12 (Xe-LP integrated: Tiger Lake, Rocket Lake, Alder Lake, Raptor Lake)
// in the Intel driver (see intel_gen9.hpp). The Gen9 code branches here on
// isGen12() where Gen12 differs; the tables and arithmetic are in
// intel_gen12_logic.hpp, tested on the build machine by
// tools/i915-fixtures/gen12_fixture_tests.cpp. Follows Linux's i915 (MIT):
// intel_uncore.c (forcewake), intel_engine_cs.c (engines, media fuses,
// Wa_22011802037), intel_reset.c (__gen11_reset_engines, gen11_lock_sfc),
// intel_execlists_submission.c (enable_execlists, reset_csb_pointers,
// process_csb, execlists_submit_ports), intel_lrc.c (gen12 context images and
// their workaround batches), intel_gt_irq.c (gen11_gt_irq_*), intel_mocs.c,
// intel_workarounds.c, intel_sseu.c, intel_gt_clock_utils.c, intel_gtt.c
// (tgl_setup_private_ppat).
//
// At boot a Gen12 part is only read (logGen12Diagnostics). The engines are
// driven by gpu-test's experiments, as on Gen9. What any program reaches
// without gpu-test (the DRM node, presentation) stays off unless the boot
// configuration has i915=gen12, until the experiments have been run on a
// Gen12 machine.

#include <graphics/intel_gen9.hpp>

#include <boot/boot_config.hpp>
#include <cpu/acpi/pci.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/percpu.hpp>
#include <cpu/smp.hpp>
#include <cpu/tlb.hpp>
#include <graphics/console.hpp>
#include <memory/vmm.hpp>
#include <common/string.hpp>
#include <time/tsc_timer.hpp>

namespace intel_gen9 {

namespace {

constexpr uint64_t kForcewakeAckMs = 50;   // FORCEWAKE_ACK_TIMEOUT_MS
constexpr uint64_t kMaxForeignInterrupts = 64;
constexpr uint32_t kWaCheckStride = 256;   // bytes of workaroundCheck per engine

void log(const char* text) {
    Cereal::get().write(text);
}

void logHex32(uint32_t value) {
    static const char kDigits[] = "0123456789abcdef";
    char text[11] = {'0', 'x'};
    for (int i = 0; i < 8; ++i) {
        text[2 + i] = kDigits[(value >> ((7 - i) * 4)) & 0xF];
    }
    text[10] = '\0';
    log(text);
}

void logDec(uint64_t value) {
    char digits[24];
    int n = 0;
    do {
        digits[n++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    char text[24];
    for (int i = 0; i < n; ++i) {
        text[i] = digits[n - 1 - i];
    }
    text[n] = '\0';
    log(text);
}

void logReg(const char* name, uint32_t value) {
    log(" ");
    log(name);
    log("=");
    logHex32(value);
}

void logValue(const char* name, uint64_t value) {
    Console::get().drawText(" ");
    Console::get().drawText(name);
    Console::get().drawText("=");
    Console::get().drawHex(value);
}

template <typename Done>
bool waitMs(uint64_t ms, Done done) {
    const uint64_t deadline = time_get_uptime_ms() + ms;
    while (true) {
        if (done()) {
            return true;
        }
        if (time_get_uptime_ms() >= deadline) {
            return done();
        }
        TLB::pollPending();
        asm volatile("pause");
    }
}

// Also bounded in spins, should the uptime stand still (interrupts off).
template <typename Done>
bool waitUs(uint64_t us, Done done) {
    const uint64_t deadline = time_get_uptime_ns() + us * 1000;
    for (uint64_t spins = 0;; ++spins) {
        if (done()) {
            return true;
        }
        if (time_get_uptime_ns() >= deadline || spins > us * 4000) {
            return done();
        }
        asm volatile("pause");
    }
}

uint32_t* pageWords(GpuBuffer* buffer, uint32_t page) {
    return reinterpret_cast<uint32_t*>(VMM::PhysToVirt(buffer->pages[page]));
}

void flushLines(const void* start, uint64_t bytes) {
    const auto* p = static_cast<const volatile uint8_t*>(start);
    for (uint64_t offset = 0; offset < bytes; offset += 64) {
        asm volatile("clflush (%0)" :: "r"(p + offset) : "memory");
    }
    asm volatile("mfence" ::: "memory");
}

void logMismatch(const char* what, const Workaround& w, uint32_t readBack) {
    log("[i915]   ");
    log(what);
    log(" ");
    logHex32(w.reg);
    log(" reads ");
    logHex32(readBack);
    log(w.masked ? ", masked write " : ", wants set ");
    logHex32(w.set);
    if (!w.masked) {
        log(" clear ");
        logHex32(w.clear);
    }
    log("\n");
}

const char* engineList(uint32_t mask) {
    static char text[48];
    text[0] = '\0';
    const struct {
        uint32_t bit;
        const char* name;
    } kNames[] = {{GEN12_HAS_RCS0, "rcs0"}, {GEN12_HAS_BCS0, "bcs0"}, {GEN12_HAS_VCS0, "vcs0"},
                  {GEN12_HAS_VCS2, "vcs2"}, {GEN12_HAS_VECS0, "vecs0"}};
    uint32_t at = 0;
    for (const auto& n : kNames) {
        if (!(mask & n.bit)) {
            continue;
        }
        if (at != 0) {
            text[at++] = ' ';
        }
        for (const char* c = n.name; *c && at + 1 < sizeof(text); ++c) {
            text[at++] = *c;
        }
    }
    text[at] = '\0';
    return text;
}

} // namespace

// Devices and engines ----------------------------------------------------------

// intel_engine_cs.c intel_engines[] and engine_context_size: the render
// engine's image is 14 pages, the others' 2, plus the two workaround batch
// pages __lrc_alloc_state adds on Gen12. Gen11+ engines take their
// interrupts through the identity registers, so irqShift/irqBank and the
// per-engine MOCS bases (Gen12 has one global table) are unused.
void IntelGen9Driver::configureGen12Engines() {
    gen12Engines = gen12EngineMask(gen12->platform);
    EngineState& rcs = engines[0];
    rcs.base = GEN12_RENDER_RING_BASE;
    rcs.resetDomain = GEN11_GRDOM_RENDER;
    rcs.layout = kGen12RcsOffsets;
    rcs.contextBytes = (GEN12_RCS_CONTEXT_PAGES + GEN12_WA_BB_PAGES) * GTT_PAGE_SIZE;
    rcs.engineClass = RENDER_CLASS;
    rcs.waBbPage = GEN12_RCS_CONTEXT_PAGES;
    EngineState& bcs = engines[1];
    bcs.base = GEN12_BLT_RING_BASE;
    bcs.resetDomain = GEN11_GRDOM_BLT;
    bcs.layout = kGen12XcsOffsets;
    bcs.contextBytes = (GEN12_XCS_CONTEXT_PAGES + GEN12_WA_BB_PAGES) * GTT_PAGE_SIZE;
    bcs.engineClass = COPY_ENGINE_CLASS;
    bcs.waBbPage = GEN12_XCS_CONTEXT_PAGES;
    EngineState& vcs = engines[2];
    vcs.base = GEN11_BSD_RING_BASE;
    vcs.resetDomain = GEN11_GRDOM_MEDIA;
    vcs.layout = kGen12XcsOffsets;
    vcs.contextBytes = (GEN12_XCS_CONTEXT_PAGES + GEN12_WA_BB_PAGES) * GTT_PAGE_SIZE;
    vcs.engineClass = VIDEO_DECODE_CLASS;
    vcs.waBbPage = GEN12_XCS_CONTEXT_PAGES;
    vcs.present = (gen12Engines & GEN12_HAS_VCS0) != 0;
    for (EngineState& e : engines) {
        e.irqShift = 0;
        e.irqBank = 0;
        e.mocsBase = 0;
        e.instance = 0;
    }
}

bool IntelGen9Driver::engineUsable(EngineId id) const {
    return engines[static_cast<int>(id)].present;
}

// The gate for what programs reach (the DRM node, presentation): iboot.cfg's
// (or the load options') i915=gen12.
bool IntelGen9Driver::gen12Allowed() {
    if (!isGen12()) {
        return true;
    }
    if (gen12Gate < 0) {
        char value[16] = {};
        gen12Gate = BootConfig::get("i915", value, sizeof(value)) && strcmp(value, "gen12") == 0 ? 1 : 0;
        log(gen12Gate ? "[i915] gen12: i915=gen12 is set: programs may use the GPU\n"
                      : "[i915] gen12: programs may not use the GPU yet (no i915=gen12 in the boot configuration)\n");
    }
    return gen12Gate == 1;
}

// Boot: read only, nothing written (no forcewake either: registers in a
// sleeping power well read 0).
void IntelGen9Driver::logGen12Diagnostics() {
    Console& c = Console::get();
    c.drawText("[i915] gen12: ");
    c.drawText(gen12PlatformName(gen12->platform));
    c.drawText(", display version ");
    c.drawNumber(static_cast<int64_t>(gen12DisplayVersion(gen12->platform)));
    c.drawText(", engines ");
    c.drawText(engineList(gen12Engines));
    c.drawText(" (before the media fuses)\n[i915] gen12: Linux submits through ");
    c.drawText(gen12LinuxDefaultsToGuc(*gen12) ? "the GuC" : "execlists");
    c.drawText(" here by default; this driver uses execlists (as Linux with enable_guc=0)\n");

    c.drawText("[i915] pci");
    logValue("GGC", readConfig16(PCI_GGC));
    logValue("BDSM", decodeBdsm64(readConfig32(PCI_BDSM_GEN11_LO), readConfig32(PCI_BDSM_GEN11_HI)));
    logValue("REV", readConfig32(0x08) & 0xFF);
    bool msi = false;
    uint8_t cap = static_cast<uint8_t>(readConfig16(0x34) & 0xFC);
    for (int guard = 0; cap != 0 && guard < 32; ++guard) {
        const uint16_t header = readConfig16(cap);
        if ((header & 0xFF) == 0x05) {
            msi = true;
        }
        cap = static_cast<uint8_t>((header >> 8) & 0xFC);
    }
    c.drawText(msi ? " msi=yes\n" : " msi=no\n");

    c.drawText("[i915] display");
    static const char* const kPipeNames[3] = {"PIPEACONF", "PIPEBCONF", "PIPECCONF"};
    for (uint32_t pipe = 0; pipe < 3; ++pipe) {
        logValue(kPipeNames[pipe], readReg(0x70008 + pipe * 0x1000));
    }
    logValue("PLANE_CTL_A", readReg(REG_PLANE_CTL_A));
    logValue("PLANE_STRIDE_A", readReg(REG_PLANE_STRIDE_A));
    logValue("PLANE_SURF_A", readReg(REG_PLANE_SURF_A));
    c.drawText("\n[i915] gt");
    logValue("GFX_MSTR_IRQ", readReg(GEN11_GFX_MSTR_IRQ));
    for (const Gen12FwDomain& d : kGen12FwDomains) {
        Console::get().drawText(" ack_");
        Console::get().drawText(d.name);
        Console::get().drawText("=");
        Console::get().drawHex(readReg(d.ack));
    }
    c.drawText("\n");
    for (int i = 0; i < kEngineCount; ++i) {
        const uint32_t base = engines[i].base;
        c.drawText("[i915] ");
        c.drawText(engines[i].name);
        logValue("HEAD", readReg(base + RING_HEAD));
        logValue("TAIL", readReg(base + RING_TAIL));
        logValue("START", readReg(base + RING_START));
        logValue("CTL", readReg(base + RING_CTL));
        logValue("MODE", readReg(base + RING_MODE_GEN7));
        c.drawText("\n");
    }
    c.drawText("[i915] gen12: boot only reads; gpu-test runs the engine experiments; programs and presentation "
               "need i915=gen12 in iboot.cfg\n");
}

// Forcewake (intel_uncore.c) ---------------------------------------------------

// fw_domains_reset once (Gen12 clears 0xefff), then fw_domains_get: every
// domain's ack clear, request, then every ack set. The render and GT wells
// are needed; the first wake also reads the media fuse (a GT register,
// engine_mask_apply_media_fuses), then VDBOX0's well is woken if VCS0 is
// there (a failure only takes the video engine away).
bool IntelGen9Driver::gen12ForcewakeWake() {
    if (!forcewakeReset) {
        const uint32_t platform = gen12Engines;
        for (const Gen12FwDomain& d : kGen12FwDomains) {
            const bool exists = d.bit == FW_GT || d.bit == FW_RENDER ||
                                (d.bit == FW_VDBOX0 && (platform & GEN12_HAS_VCS0)) ||
                                (d.bit == FW_VDBOX2 && (platform & GEN12_HAS_VCS2)) ||
                                (d.bit == FW_VEBOX0 && (platform & GEN12_HAS_VECS0));
            if (exists) {
                writeReg(d.set, maskedDisable(GEN12_FW_RESET_BITS));
            }
        }
        forcewakeReset = true;
    }
    auto wake = [&](uint32_t mask) -> uint32_t {
        for (const Gen12FwDomain& d : kGen12FwDomains) {
            if (!(mask & d.bit)) {
                continue;
            }
            if (!waitMs(kForcewakeAckMs, [&] { return (readReg(d.ack) & FORCEWAKE_KERNEL) == 0; })) {
                log("[i915] forcewake ");
                log(d.name);
                log(": ack still set ");
                logHex32(readReg(d.ack));
                log("\n");
            }
            writeReg(d.set, maskedEnable(FORCEWAKE_KERNEL));
        }
        uint32_t awake = 0;
        for (const Gen12FwDomain& d : kGen12FwDomains) {
            if (!(mask & d.bit)) {
                continue;
            }
            if (waitMs(kForcewakeAckMs, [&] { return (readReg(d.ack) & FORCEWAKE_KERNEL) != 0; }) &&
                readReg(d.ack) != 0xFFFFFFFFu) {
                awake |= d.bit;
            } else {
                log("[i915] forcewake ");
                log(d.name);
                log(": no ack ");
                logHex32(readReg(d.ack));
                log("\n");
            }
        }
        return awake;
    };
    gen12FwDomains = wake(FW_RENDER | FW_GT);
    if (gen12FwDomains != (FW_RENDER | FW_GT)) {
        gen12ForcewakeRelease();
        return false;
    }
    if (!gen12MediaFuseRead) {
        gen12MediaFuseRead = true;
        const uint32_t fuse = readReg(GEN11_GT_VEBOX_VDBOX_DISABLE);
        const uint32_t vdbox = gen12VdboxEnabled(fuse);
        const uint32_t vebox = gen12VeboxEnabled(fuse);
        if (!(vdbox & 1u)) {
            gen12Engines &= ~GEN12_HAS_VCS0;
        }
        if (!(vdbox & 4u)) {
            gen12Engines &= ~GEN12_HAS_VCS2;
        }
        if (!(vebox & 1u)) {
            gen12Engines &= ~GEN12_HAS_VECS0;
        }
        engines[2].present = (gen12Engines & GEN12_HAS_VCS0) != 0;
        log("[i915] gen12 media fuse ");
        logHex32(fuse);
        log(": vdbox enabled ");
        logHex32(vdbox);
        log(", vebox ");
        logHex32(vebox);
        log("; engines ");
        log(engineList(gen12Engines));
        log("\n");
    }
    if (engines[2].present) {
        const uint32_t media = wake(FW_VDBOX0);
        gen12FwDomains |= media;
        if (!media) {
            log("[i915] gen12: VDBOX0's power well did not wake; the video engine is not used\n");
            engines[2].present = false;
        }
    }
    return true;
}

void IntelGen9Driver::gen12ForcewakeRelease() {
    for (const Gen12FwDomain& d : kGen12FwDomains) {
        if (gen12FwDomains & d.bit) {
            writeReg(d.set, maskedDisable(FORCEWAKE_KERNEL));
        }
    }
    gen12FwDomains = 0;
}

// Engine reset (intel_reset.c) ---------------------------------------------------

// intel_engine_stop_cs, Wa_22011802037 (intel_engine_wait_for_pending_mi_fw),
// gen8_engine_reset_prepare, __gen11_reset_engines with gen11_lock_sfc
// (VCS0 has the SFC on every Gen12 part; Wa_14010733141 locks it through
// VECS0 when the HCP uses it), gen6_hw_domain_reset (GDRST twice, then
// 50 us), gen11_unlock_sfc, gen8_engine_reset_cancel.
bool IntelGen9Driver::gen12ResetEngine(EngineState& e) {
    e.userReady = false;
    e.workaroundsApplied = false;
    if (!e.present) {
        log("[i915] ");
        log(e.name);
        log(": not present on this part\n");
        return false;
    }
    const uint32_t base = e.base;
    writeReg(base + RING_MI_MODE, maskedEnable(STOP_RING));
    const bool idle = waitMs(100, [&] { return (readReg(base + RING_MI_MODE) & MODE_IDLE) != 0; });

    const uint32_t pending = gen12PendingMiForceWakes(readReg(gen12MsgIdleReg(base)));
    bool fwDone = true;
    if (pending) {
        SMP::delayUs(1);
        fwDone = waitUs(5000, [&] { return (readReg(GEN9_PWRGT_DOMAIN_STATUS) & pending) == pending; });
        SMP::delayUs(1);
    }

    const uint32_t control = readReg(base + RING_RESET_CTL);
    uint32_t request = 0;
    uint32_t mask = 0;
    uint32_t ack = 0;
    bool ready = true;
    if (control & RESET_CTL_CAT_ERROR) {
        request = RESET_CTL_CAT_ERROR;
        mask = RESET_CTL_CAT_ERROR;
        ack = 0;
    } else if (!(control & RESET_CTL_READY_TO_RESET)) {
        request = RESET_CTL_REQUEST_RESET;
        mask = RESET_CTL_READY_TO_RESET;
        ack = RESET_CTL_READY_TO_RESET;
    }
    if (request != 0) {
        writeReg(base + RING_RESET_CTL, maskedEnable(request));
        ready = waitMs(1, [&] { return (readReg(base + RING_RESET_CTL) & mask) == ack; });
    }

    uint32_t domains = e.resetDomain;
    uint32_t unlockReg = 0;
    uint32_t unlockBit = 0;
    const char* sfc = "unused";
    if (e.engineClass == VIDEO_DECODE_CLASS) {
        uint32_t lockReg = gen11VcsSfcForcedLock(base);
        uint32_t lockBit = GEN11_VCS_SFC_FORCED_LOCK_BIT;
        uint32_t ackReg = gen11VcsSfcLockStatus(base);
        uint32_t ackBit = GEN11_VCS_SFC_LOCK_ACK_BIT;
        uint32_t usageReg = gen11VcsSfcLockStatus(base);
        uint32_t usageBit = GEN11_VCS_SFC_USAGE_BIT;
        uint32_t resetBit = gen11VcsSfcResetBit(e.instance);
        bool toOther = false;
        bool lock = (readReg(usageReg) & usageBit) != 0;
        if (!lock && (readReg(gen12HcpSfcLockStatus(base)) & GEN12_HCP_SFC_USAGE_BIT)) {
            // The paired VECS (instance / 2: VECS0) holds the SFC's lock.
            const uint32_t vecs = GEN11_VEBOX_RING_BASE;
            lockReg = gen11VecsSfcForcedLock(vecs);
            lockBit = GEN11_VECS_SFC_BIT;
            ackReg = gen11VecsSfcLockAck(vecs);
            ackBit = GEN11_VECS_SFC_BIT;
            usageReg = gen11VecsSfcUsage(vecs);
            usageBit = GEN11_VECS_SFC_BIT;
            resetBit = gen11VecsSfcResetBit(0);
            toOther = true;
            lock = true;
        }
        if (lock) {
            unlockReg = lockReg;
            unlockBit = lockBit;
            writeReg(lockReg, readReg(lockReg) | lockBit);
            const bool acked = waitUs(1000, [&] { return (readReg(ackReg) & ackBit) != 0; });
            const bool obtained = (readReg(usageReg) & usageBit) != 0;
            if (obtained == toOther) {
                sfc = "released";
            } else if (!acked) {
                sfc = "lock not acknowledged";
            } else {
                domains |= resetBit;
                sfc = toOther ? "reset with it (locked through vecs0)" : "reset with it";
            }
        }
    }

    bool done = true;
    for (int loop = 0; loop < 2 && done; ++loop) {
        writeReg(REG_GDRST, domains);
        done = waitMs(2, [&] { return (readReg(REG_GDRST) & domains) == 0; });
    }
    SMP::delayUs(50);
    if (unlockReg != 0) {
        writeReg(unlockReg, readReg(unlockReg) & ~unlockBit);
    }
    writeReg(base + RING_RESET_CTL, maskedDisable(RESET_CTL_REQUEST_RESET));

    log("[i915] ");
    log(e.name);
    log(" reset: stopped=");
    log(idle ? "yes" : "no");
    log(" pending-forcewake=");
    logHex32(pending);
    log(fwDone ? "" : " (not completed)");
    log(" ready=");
    log(ready ? "yes" : "no");
    log(" done=");
    log(done ? "yes" : "no");
    if (e.engineClass == VIDEO_DECODE_CLASS) {
        log(" sfc=");
        log(sfc);
    }
    log(" GDRST=");
    logHex32(domains);
    log("\n");
    return done;
}

// Execlists (intel_execlists_submission.c) -------------------------------------

// enable_execlists, reset_csb_pointers (the Gen11+ CSB lives in the status
// page: 12 entries from dword 0x10, the write pointer at dword 0x2f) and
// enable_error_interrupt.
void IntelGen9Driver::gen12EnableExeclists(EngineState& e) {
    const uint32_t base = e.base;
    writeReg(base + RING_HWSTAM, 0xFFFFFFFFu);
    writeReg(base + RING_MODE_GEN7, maskedEnable(GEN11_GFX_DISABLE_LEGACY_MODE));
    writeReg(base + RING_MI_MODE, maskedDisable(STOP_RING));
    writeReg(base + RING_HWS_PGA, static_cast<uint32_t>(e.statusPage->gttOffset));
    (void)readReg(base + RING_HWS_PGA);

    const uint32_t last = GEN11_CSB_ENTRIES - 1;
    writeReg(base + RING_CONTEXT_STATUS_PTR, gen11CsbPtrReset());
    (void)readReg(base + RING_CONTEXT_STATUS_PTR);
    uint32_t* hwsp = pageWords(e.statusPage, 0);
    hwsp[INTEL_HWS_CSB_WRITE_INDEX_GEN11] = last;
    for (uint32_t i = 0; i < GEN11_CSB_ENTRIES * 2; ++i) {
        hwsp[INTEL_HWS_CSB_BUF0_INDEX + i] = 0xFFFFFFFFu;
    }
    flushLines(hwsp, GTT_PAGE_SIZE);
    writeReg(base + RING_CONTEXT_STATUS_PTR, gen11CsbPtrReset());
    (void)readReg(base + RING_CONTEXT_STATUS_PTR);
    e.csbRead = last;
    e.csbIdle = true;

    writeReg(base + RING_EMR, 0xFFFFFFFFu);
    writeReg(base + RING_EIR, 0xFFFFFFFFu);
    const uint32_t esr = readReg(base + RING_ESR);
    if (esr != 0) {
        log("[i915] ");
        log(e.name);
        log(": error status ");
        logHex32(esr);
        log(" after the reset\n");
    }
    writeReg(base + RING_EMR, ~I915_ERROR_INSTRUCTION);

    // The MOCS tables: Gen12's one global table (intel_mocs_init) and the L3
    // table (init_l3cc_table), 64 entries each.
    static bool mocsLogged = false;
    const Gen12Platform p = gen12->platform;
    for (uint32_t i = 0; i < GEN12_MOCS_ENTRIES; ++i) {
        writeReg(GEN12_GLOBAL_MOCS_BASE + i * 4, gen12MocsControl(p, i));
    }
    for (uint32_t i = 0; i < GEN12_MOCS_ENTRIES / 2; ++i) {
        writeReg(GEN9_LNCFCMOCS_BASE + i * 4, gen12MocsL3Register(p, i));
    }
    if (!mocsLogged) {
        mocsLogged = true;
        uint32_t hold = 0;
        for (uint32_t i = 0; i < GEN12_MOCS_ENTRIES; ++i) {
            hold += readReg(GEN12_GLOBAL_MOCS_BASE + i * 4) == gen12MocsControl(p, i);
        }
        uint32_t l3hold = 0;
        for (uint32_t i = 0; i < GEN12_MOCS_ENTRIES / 2; ++i) {
            l3hold += readReg(GEN9_LNCFCMOCS_BASE + i * 4) == gen12MocsL3Register(p, i);
        }
        log("[i915] gen12 MOCS: global table ");
        logDec(hold);
        log(" of 64 hold, L3 ");
        logDec(l3hold);
        log(" of 32\n");
    }
}

// execlists_submit_ports on Gen11+: the submit queue (port 1 empty, then
// port 0, low dword first), then EL_CTRL_LOAD.
void IntelGen9Driver::gen12WriteElsp(EngineState& e, uint64_t descriptor) {
    writeReg(elsqLo(e.base, 1), 0);
    writeReg(elsqHi(e.base, 1), 0);
    writeReg(elsqLo(e.base, 0), static_cast<uint32_t>(descriptor));
    writeReg(elsqHi(e.base, 0), static_cast<uint32_t>(descriptor >> 32));
    writeReg(e.base + RING_EXECLIST_CONTROL, EL_CTRL_LOAD);
}

// process_csb on Gen12: from the status page, each entry consumed (written
// back as -1, so a stale one is seen); an entry still -1 behind the write
// pointer is waited for 10 us and then read through MMIO (wa_csb_read). An
// event whose switched-to half is idle and switched-away half valid leaves
// the engine idle with the context saved.
uint32_t IntelGen9Driver::gen12DrainCsb(EngineState& e) {
    const uint32_t write = readBufferDword(e.statusPage, INTEL_HWS_CSB_WRITE_INDEX_GEN11 * 4);
    if (write >= GEN11_CSB_ENTRIES) {
        return 0;
    }
    uint32_t idles = 0;
    while (e.csbRead != write) {
        e.csbRead = (e.csbRead + 1) % GEN11_CSB_ENTRIES;
        const uint64_t offset = (INTEL_HWS_CSB_BUF0_INDEX + e.csbRead * 2) * 4;
        uint32_t lo = readBufferDword(e.statusPage, offset);
        uint32_t hi = readBufferDword(e.statusPage, offset + 4);
        if (lo == 0xFFFFFFFFu && hi == 0xFFFFFFFFu) {
            const bool came = waitUs(10, [&] {
                lo = readBufferDword(e.statusPage, offset);
                hi = readBufferDword(e.statusPage, offset + 4);
                return !(lo == 0xFFFFFFFFu && hi == 0xFFFFFFFFu);
            });
            if (!came) {
                lo = readReg(gen11CsbMmioLo(e.base, e.csbRead));
                hi = readReg(gen11CsbMmioLo(e.base, e.csbRead) + 4);
            }
        }
        writeBufferDword(e.statusPage, offset, 0xFFFFFFFFu);
        writeBufferDword(e.statusPage, offset + 4, 0xFFFFFFFFu);
        if (gen12CsbToIdle(lo, hi)) {
            e.csbIdle = true;
            ++idles;
        } else {
            e.csbIdle = !gen12CsbCtxValid(lo);
        }
    }
    return idles;
}

// Interrupts (intel_gt_irq.c, i915_irq.c gen11_irq_*) -----------------------------

// gen11_gt_irq_reset, gen11_gt_irq_postinstall, each engine's RING_IMR, the
// master (the MSI is registered by enableInterrupts).
bool IntelGen9Driver::gen12EnableInterrupts() {
    writeReg(GEN11_GFX_MSTR_IRQ, 0);
    RegWrite writes[16];
    uint32_t n = gen11IrqReset(writes);
    for (uint32_t i = 0; i < n; ++i) {
        writeReg(writes[i].reg, writes[i].value);
    }
    n = gen11IrqPostinstall(writes);
    for (uint32_t i = 0; i < n; ++i) {
        writeReg(writes[i].reg, writes[i].value);
    }
    for (EngineState& e : engines) {
        if (e.present) {
            writeReg(e.base + RING_IMR, kGen11RingImrUnmasked);
        }
    }
    foreignInterrupts = 0;
    log("[i915] gen12 interrupts: MSI vector ");
    logDec(msiVector);
    logReg("RENDER_COPY_INTR_ENABLE", readReg(GEN11_RENDER_COPY_INTR_ENABLE));
    logReg("VCS_VECS_INTR_ENABLE", readReg(GEN11_VCS_VECS_INTR_ENABLE));
    log("\n");
    writeReg(GEN11_GFX_MSTR_IRQ, GEN11_MASTER_IRQ);
    (void)readReg(GEN11_GFX_MSTR_IRQ);
    interruptsOn = true;
    return true;
}

void IntelGen9Driver::gen12DisableInterrupts() {
    interruptsOn = false;
    writeReg(GEN11_GFX_MSTR_IRQ, 0);
    RegWrite writes[16];
    const uint32_t n = gen11IrqReset(writes);
    for (uint32_t i = 0; i < n; ++i) {
        writeReg(writes[i].reg, writes[i].value);
    }
    for (EngineState& e : engines) {
        if (e.present) {
            writeReg(e.base + RING_IMR, 0xFFFFFFFFu);
        }
    }
}

// gen11_irq_handler / gen11_gt_irq_handler / gen11_gt_bank_handler: master
// off, per bank each set bit of GT_INTR_DW selected and its identity read
// (valid within 100 us) and acknowledged, the bank's bits cleared after
// they were served, master back on.
void IntelGen9Driver::gen12HandleInterrupt() {
    writeReg(GEN11_GFX_MSTR_IRQ, 0);
    const uint32_t master = readReg(GEN11_GFX_MSTR_IRQ);
    for (uint32_t bank = 0; bank < 2; ++bank) {
        if (!(master & gen11GtDwIrq(bank))) {
            continue;
        }
        const uint32_t dw = readReg(gen11GtIntrDw(bank));
        for (uint32_t bit = 0; bit < 32; ++bit) {
            if (!(dw & (1u << bit))) {
                continue;
            }
            writeReg(gen11IirRegSelector(bank), 1u << bit);
            uint32_t identity = 0;
            waitUs(100, [&] {
                identity = readReg(gen11IntrIdentityReg(bank));
                return (identity & GEN11_INTR_DATA_VALID) != 0;
            });
            if (!(identity & GEN11_INTR_DATA_VALID)) {
                continue;
            }
            writeReg(gen11IntrIdentityReg(bank), GEN11_INTR_DATA_VALID);
            const uint32_t engineClass = gen11IntrEngineClass(identity);
            const uint32_t instance = gen11IntrEngineInstance(identity);
            const uint32_t intr = gen11IntrEngineIntr(identity);
            for (int i = 0; i < kEngineCount; ++i) {
                if (engines[i].engineClass != engineClass || engines[i].instance != instance) {
                    continue;
                }
                lastIir = intr;
                if (intr & GT_RENDER_USER_INTERRUPT) {
                    userInterrupts[i] = userInterrupts[i] + 1;
                    lastInterruptMs[i] = time_get_uptime_ms();
                }
                if (intr & GT_CONTEXT_SWITCH_INTERRUPT) {
                    contextSwitches[i] = contextSwitches[i] + 1;
                }
            }
        }
        writeReg(gen11GtIntrDw(bank), dw);
    }
    interruptCount = interruptCount + 1;
    lastInterruptCpu = currentCpuIndex();
    if (master & ~(gen11GtDwIrq(0) | gen11GtDwIrq(1) | GEN11_MASTER_IRQ)) {
        foreignInterrupts = foreignInterrupts + 1;
    }
    if (foreignInterrupts < kMaxForeignInterrupts) {
        writeReg(GEN11_GFX_MSTR_IRQ, GEN11_MASTER_IRQ);
    }
}

// Contexts (intel_lrc.c) ------------------------------------------------------------

// lrc_init_state + __lrc_init_regs + lrc_update_regs: the per-process status
// page cleared, the register state (restore-inhibited without the default
// image), and the context's own workaround batches: INDIRECT_CTX
// (gen12_emit_indirect_ctx_rcs/_xcs, which read the context's own register
// state, so each context has its copy) with setup_predicate_disable_wa at
// 2048, and PER_CTX_BB (only MI_BATCH_BUFFER_END on Gen12) on the next page.
void IntelGen9Driver::gen12BuildContext(EngineState& e, GpuBuffer* image, GpuBuffer* ring, uint32_t ringBytes,
                                        uint32_t head, uint32_t tail, uint64_t pml4, bool fromDefault) {
    const int index = static_cast<int>(&e - engines);
    const bool render = e.engineClass == RENDER_CLASS;
    const uint32_t imageGgtt = static_cast<uint32_t>(image->gttOffset);
    const uint32_t waBbGgtt = imageGgtt + e.waBbPage * static_cast<uint32_t>(GTT_PAGE_SIZE);

    memset(pageWords(image, 0), 0, GTT_PAGE_SIZE);
    uint32_t* wa = pageWords(image, e.waBbPage);
    memset(wa, 0, GTT_PAGE_SIZE);
    const uint32_t* waEnd = emitGen12IndirectCtx(wa, imageGgtt + static_cast<uint32_t>(LRC_STATE_OFFSET), e.base, render);
    const uint32_t indirectBytes = static_cast<uint32_t>(waEnd - wa) * 4;
    emitGen12PredicateDisableWa(wa + DG2_PREDICATE_RESULT_BB / 4);
    uint32_t* perCtx = pageWords(image, e.waBbPage + 1);
    memset(perCtx, 0, GTT_PAGE_SIZE);
    perCtx[0] = MI_BATCH_BUFFER_END;
    gen12IndirectBytes[index] = indirectBytes;

    Gen12ContextSetup setup = {};
    setup.layout = e.layout;
    setup.engineBase = e.base;
    setup.render = render;
    setup.ringGgtt = static_cast<uint32_t>(ring->gttOffset);
    setup.ringBytes = ringBytes;
    setup.head = head;
    setup.tail = tail;
    setup.pml4 = pml4;
    setup.rpcs = render ? rpcs : 0;
    setup.waBbGgtt = waBbGgtt;
    setup.indirectBytes = indirectBytes;
    uint32_t* regs = pageWords(image, static_cast<uint32_t>(LRC_STATE_OFFSET / GTT_PAGE_SIZE));
    buildGen12ContextState(regs, setup, fromDefault);
    setGen12WaBbRegs(regs, waBbGgtt, indirectBytes);
    for (uint32_t page = 0; page < image->pageCount; ++page) {
        flushLines(pageWords(image, page), GTT_PAGE_SIZE);
    }
}

// An address space for the experiments that run without one: Gen12 contexts
// are always 4-level (no legacy 32-bit PPGTT), so theirs is an empty PPGTT
// (everything through the scratch tables).
const Ppgtt* IntelGen9Driver::gen12ScratchVm() {
    if (!gen12IdleVm) {
        gen12IdleVm = createPpgtt();
    }
    return gen12IdleVm;
}

// Rendering setup (intel_workarounds.c, intel_sseu.c, intel_gtt.c) ----------------

// tgl_setup_private_ppat: GEN12_PAT_INDEX(0..7) = WB, WC, WT, UC, WB x4.
void IntelGen9Driver::gen12ProgramPat() {
    uint32_t before[8];
    for (uint32_t i = 0; i < 8; ++i) {
        before[i] = readReg(gen12PatIndex(i));
        writeReg(gen12PatIndex(i), kGen12PrivatePat[i]);
    }
    uint32_t hold = 0;
    for (uint32_t i = 0; i < 8; ++i) {
        hold += readReg(gen12PatIndex(i)) == kGen12PrivatePat[i];
    }
    log("[i915] gen12 private PAT: firmware left");
    for (uint32_t i = 0; i < 8; ++i) {
        log(" ");
        logDec(before[i]);
    }
    log(", now ");
    logDec(hold);
    log(" of 8 as i915 has them (WB WC WT UC WB WB WB WB)\n");
    patProgrammed = hold == 8;
}

// gen12_sseu_info_init (needs forcewake: the fuses are GT registers).
const Gen12Sseu* IntelGen9Driver::topology12() {
    if (!isGen12()) {
        return nullptr;
    }
    if (gen12SseuRead) {
        return &gen12Sseu;
    }
    if (!initialized || !forcewakeGet()) {
        return nullptr;
    }
    gen12Sseu = decodeGen12Sseu(readReg(GEN11_GT_SLICE_ENABLE), readReg(GEN12_GT_GEOMETRY_DSS_ENABLE),
                                readReg(GEN11_EU_DISABLE));
    forcewakePut();
    gen12SseuRead = true;
    return &gen12Sseu;
}

void IntelGen9Driver::logGen12Fuses() {
    log("[i915] gen12 fuses: GT_SLICE_ENABLE ");
    logHex32(readReg(GEN11_GT_SLICE_ENABLE));
    log(", GEOMETRY_DSS_ENABLE ");
    logHex32(readReg(GEN12_GT_GEOMETRY_DSS_ENABLE));
    log(", EU_DISABLE ");
    logHex32(readReg(GEN11_EU_DISABLE));
    log(": DSS ");
    logHex32(gen12Sseu.dssMask);
    log(", ");
    logDec(gen12Sseu.euPerDss);
    log(" EUs each, ");
    logDec(gen12Sseu.euTotal);
    log(" in all; render contexts get R_PWR_CLK_STATE ");
    logHex32(rpcs);
    log("\n");
}

// intel_gt_init_hw's share for Gen12, forcewake held: the private PAT, the
// fuses, the GT workarounds (applied, read back; Linux does not check
// MISCCPCTL), the GPU clock, and the context workarounds' values (the
// read-modify-write ones from the registers now, as intel_engine_emit_ctx_wa
// does). No null-state batch exists for Gen12 (intel_renderstate.c has none
// past Gen9's) and no engine-global INDIRECT_CTX (lrc_init_wa_ctx returns
// early): each context carries its own (gen12BuildContext).
bool IntelGen9Driver::gen12PrepareRendering() {
    if (renderingPrepared) {
        return true;
    }
    if (!patProgrammed) {
        gen12ProgramPat();
    }
    gen12Sseu = decodeGen12Sseu(readReg(GEN11_GT_SLICE_ENABLE), readReg(GEN12_GT_GEOMETRY_DSS_ENABLE),
                                readReg(GEN11_EU_DISABLE));
    gen12SseuRead = true;
    rpcs = gen12Rpcs(gen12Sseu);
    logGen12Fuses();

    Workaround gt[kGen12MaxWorkarounds];
    uint32_t vcs = 0;
    if (gen12Engines & GEN12_HAS_VCS0) vcs |= 1u;
    if (gen12Engines & GEN12_HAS_VCS2) vcs |= 4u;
    uint32_t unverified = 0;
    const uint32_t count = gen12GtWorkarounds(gt, gen12Sseu.dssMask, vcs, &unverified);
    for (uint32_t i = 0; i < count; ++i) {
        writeReg(gt[i].reg, workaroundValue(gt[i], readReg(gt[i].reg)));
    }
    uint32_t holding = 0;
    uint32_t checked = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (gt[i].reg == unverified) {
            continue;
        }
        ++checked;
        const uint32_t readBack = readReg(gt[i].reg);
        if (workaroundHolds(gt[i], readBack)) {
            ++holding;
        } else {
            logMismatch("GT workaround", gt[i], readBack);
        }
    }
    log("[i915] GT workarounds: ");
    logDec(count);
    log(" set, ");
    logDec(holding);
    log(" of ");
    logDec(checked);
    log(" checked hold\n");
    initializeClock();

    for (int i = 0; i < kEngineCount; ++i) {
        EngineState& e = engines[i];
        gen12ContextWaCount[i] = e.present ? gen12ContextWorkarounds(gen12ContextWa[i], e.engineClass, e.base) : 0;
        for (uint32_t w = 0; w < gen12ContextWaCount[i]; ++w) {
            const Workaround& wa = gen12ContextWa[i][w];
            const bool whole = wa.masked || (wa.clear | wa.set) == 0xFFFFFFFFu;
            gen12ContextWaLoad[i][w] = gen12ContextWaValue(wa, whole ? 0 : readReg(wa.reg));
        }
    }
    workaroundCheck = createBuffer(GTT_PAGE_SIZE, GTT_PAGE_SIZE, false);
    if (!workaroundCheck) {
        log("[i915] rendering: could not create the workaround check page\n");
        return false;
    }
    log("[i915] gen12 context workarounds: render ");
    logDec(gen12ContextWaCount[0]);
    log(", copy ");
    logDec(gen12ContextWaCount[1]);
    log(", video ");
    logDec(gen12ContextWaCount[2]);
    log("; no null-state batch on Gen12\n");
    renderingPrepared = true;
    return true;
}

// engine_init_workarounds + intel_engine_apply_whitelist, after every reset.
void IntelGen9Driver::gen12ApplyEngineWorkarounds(EngineState& e) {
    static bool reported[kEngineCount] = {};
    const int index = static_cast<int>(&e - engines);
    const bool render = e.engineClass == RENDER_CLASS;
    Workaround list[kGen12MaxWorkarounds];
    const uint32_t count = gen12EngineWorkarounds(list, gen12->platform, e.base, render);
    for (uint32_t i = 0; i < count; ++i) {
        writeReg(list[i].reg, workaroundValue(list[i], readReg(list[i].reg)));
    }
    uint32_t whitelist[RING_MAX_NONPRIV_SLOTS];
    const uint32_t listedCount = gen12Whitelist(whitelist, e.base, render);
    for (uint32_t slot = 0; slot < RING_MAX_NONPRIV_SLOTS; ++slot) {
        writeReg(ringForceToNonpriv(e.base, slot), slot < listedCount ? whitelist[slot] : ringNopid(e.base));
    }

    uint32_t holding = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t readBack = readReg(list[i].reg);
        if (workaroundHolds(list[i], readBack)) {
            ++holding;
        } else {
            logMismatch("engine workaround", list[i], readBack);
        }
    }
    uint32_t listed = 0;
    for (uint32_t slot = 0; slot < listedCount; ++slot) {
        if ((readReg(ringForceToNonpriv(e.base, slot)) & RING_FORCE_TO_NONPRIV_READBACK) == whitelist[slot]) {
            ++listed;
        }
    }
    const bool ok = holding == count && listed == listedCount;
    if (!reported[index] || !ok) {
        reported[index] = true;
        log("[i915] ");
        log(e.name);
        log(" workarounds: ");
        logDec(count);
        log(" set, ");
        logDec(holding);
        log(" hold; whitelist: ");
        logDec(listed);
        log(" of ");
        logDec(listedCount);
        log(" registers open to user batches\n");
    }
    e.workaroundsApplied = true;
}

// What the default context's ring runs before its breadcrumb
// (__engines_record_defaults through intel_engine_emit_ctx_wa): a barrier
// flush, the context workarounds as one MI_LOAD_REGISTER_IMM, another flush,
// and each register stored to the check page.
uint32_t* IntelGen9Driver::gen12EmitDefaultContext(EngineState& e, uint32_t* cs) {
    const int index = static_cast<int>(&e - engines);
    const bool render = e.engineClass == RENDER_CLASS;
    auto flush = [&](uint32_t* at) {
        return render ? emitGen12FlushRcs(at, true, true) : emitGen12FlushXcs(at, e.base, e.engineClass, true);
    };
    const uint32_t count = gen12ContextWaCount[index];
    if (count == 0) {
        return flush(cs);
    }
    cs = flush(cs);
    *cs++ = miLoadRegisterImm(count);
    for (uint32_t i = 0; i < count; ++i) {
        *cs++ = gen12ContextWa[index][i].reg;
        *cs++ = gen12ContextWaLoad[index][i];
    }
    *cs++ = MI_NOOP;
    cs = flush(cs);
    for (uint32_t i = 0; i < count; ++i) {
        cs = emitStoreRegisterGgtt(cs, gen12ContextWa[index][i].reg,
                                   static_cast<uint32_t>(workaroundCheck->gttOffset + index * kWaCheckStride + i * 4));
    }
    return cs;
}

void IntelGen9Driver::gen12VerifyContextWorkarounds(EngineState& e) {
    const int index = static_cast<int>(&e - engines);
    const uint32_t count = gen12ContextWaCount[index];
    if (count == 0) {
        return;
    }
    auto* words = reinterpret_cast<volatile uint32_t*>(VMM::PhysToVirt(workaroundCheck->pages[0]) +
                                                         index * kWaCheckStride);
    flushLines(const_cast<uint32_t*>(words), count * 4);
    uint32_t holding = 0;
    uint32_t skipped = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const Workaround& w = gen12ContextWa[index][i];
        if (gen12WaUnverified(w)) {
            ++skipped;
        } else if (workaroundHolds(w, words[i])) {
            ++holding;
        } else {
            logMismatch("context workaround", w, words[i]);
        }
    }
    log("[i915] ");
    log(e.name);
    log(" context workarounds: ");
    logDec(count);
    log(" set in the default context, ");
    logDec(holding);
    log(" hold, ");
    logDec(skipped);
    log(" not checked (Linux does not)\n");
}

// gen11_read_clock_frequency.
uint32_t IntelGen9Driver::gen12TimestampFrequency() {
    if (timestampHz != 0) {
        return timestampHz;
    }
    if (!initialized || !forcewakeGet()) {
        return 0;
    }
    const uint32_t ctc = readReg(CTC_MODE);
    const uint32_t rpm = readReg(RPM_CONFIG0);
    const uint32_t override = readReg(GEN9_TIMESTAMP_OVERRIDE);
    forcewakePut();
    uint32_t hz = gen11ClockFrequency(ctc, rpm, override);
    log("[i915] command streamer timestamps: CTC_MODE ");
    logHex32(ctc);
    log(", RPM_CONFIG0 ");
    logHex32(rpm);
    log(", ");
    logDec(hz);
    log(" Hz\n");
    if (hz < 1000000u || hz > 100000000u) {
        log("[i915] command streamer timestamps: the registers make no sense; not reported\n");
        return 0;
    }
    timestampHz = hz;
    return hz;
}

} // namespace intel_gen9
