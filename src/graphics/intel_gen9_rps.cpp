// The GPU's clock (i915's intel_rps.c for Gen9, without its interrupts): the
// PCU runs the GT at whatever frequency software requests in RPNSWREQ, and the
// firmware leaves it at the lowest. This driver asks for the highest while it
// has requests and for the lowest once it has been idle a while (i915's
// "waitboost" and idle drop, without the busyness-driven steps in between).
#include <graphics/intel_gen9.hpp>
#include <cpu/cereal/cereal.hpp>
#include <time/tsc_timer.hpp>

namespace intel_gen9 {

namespace {

constexpr uint32_t GEN6_RPNSWREQ = 0xA008;
constexpr uint32_t GEN6_RC_VIDEO_FREQ = 0xA00C;
constexpr uint32_t GEN6_RP_INTERRUPT_LIMITS = 0xA014;
constexpr uint32_t GEN6_RPSTAT1 = 0xA01C;
constexpr uint32_t GEN6_RP_CONTROL = 0xA024;
constexpr uint32_t GEN6_RP_STATE_CAP = 0x145998;   // the MCHBAR mirror in BAR0
constexpr uint32_t kGen9FreqScaler = 3;            // RP_STATE_CAP counts 50 MHz, requests 16.67 MHz
constexpr uint64_t kIdleDropNs = 250ull * 1000000;   // idle this long: back to the lowest clock

uint32_t gen9Frequency(uint32_t units) {
    return units << 23;
}

uint32_t megahertz(uint32_t units) {
    return (units * 50 + 1) / kGen9FreqScaler;
}

void log(const char* text) {
    Cereal::get().write(text);
}

void logDec(uint64_t value) {
    char buf[21];
    int pos = 20;
    buf[pos] = '\0';
    do {
        buf[--pos] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0 && pos > 0);
    log(&buf[pos]);
}

}  // namespace

// Under forcewake, at engine set-up time.
void IntelGen9Driver::initializeClock() {
    const uint32_t cap = readReg(GEN6_RP_STATE_CAP);
    rpsMax = (cap & 0xFF) * kGen9FreqScaler;
    rpsEfficient = ((cap >> 8) & 0xFF) * kGen9FreqScaler;
    rpsMin = ((cap >> 16) & 0xFF) * kGen9FreqScaler;
    if (rpsMax == 0 || rpsMin == 0 || rpsMin > rpsMax) {
        log("[i915] GPU clock: RP_STATE_CAP reads nothing usable; the clock is left alone\n");
        rpsMax = 0;
        return;
    }
    // Gen12: the actual frequency is GEN12_RPSTAT1's CAGF field
    // (intel_rps_read_rpstat, intel_rps_get_cagf).
    const uint32_t current = isGen12() ? gen12Cagf(readReg(GEN12_RPSTAT1)) : readReg(GEN6_RPSTAT1) >> 23;
    log("[i915] GPU clock: ");
    logDec(megahertz(rpsMin));
    log("-");
    logDec(megahertz(rpsMax));
    log(" MHz (efficient ");
    logDec(megahertz(rpsEfficient));
    log("), ");
    logDec(megahertz(current));
    log(" MHz now; raised while there is work\n");
    if (isGen12()) {
        // RPe as intel_rps_get_rpe_frequency reads it on Gen11+; Gen12 has
        // no RC_VIDEO_FREQ (gen6_rps_enable writes it on Gen9 only).
        log("[i915] GPU clock: RPe ");
        logDec(megahertz(gen12RpeUnits(readReg(GEN10_FREQ_INFO_REC))));
        log(" MHz (FREQ_INFO_REC)\n");
    } else {
        writeReg(GEN6_RC_VIDEO_FREQ, gen9Frequency(rpsEfficient));
    }
    writeReg(GEN6_RP_INTERRUPT_LIMITS, rpsMax << 23 | rpsMin << 14);
    rpsRequested = 0;
    setClock(rpsMin);
}

// Under forcewake.
void IntelGen9Driver::setClock(uint32_t units) {
    if (rpsMax == 0 || units == rpsRequested) {
        return;
    }
    writeReg(GEN6_RPNSWREQ, gen9Frequency(units));
    rpsRequested = units;
    ++rpsChanges;
}

// A request is going to the GPU (forcewake held).
void IntelGen9Driver::clockBusy() {
    rpsLastBusyNs = time_get_uptime_ns();
    setClock(rpsMode == ClockMode::Min ? rpsMin : rpsMax);
}

// From the boot CPU's tick: drop the clock after a quiet spell.
void IntelGen9Driver::clockTick() {
    if (rpsMax == 0 || rpsMode != ClockMode::Auto || rpsRequested == rpsMin || queuedCount != 0) {
        return;
    }
    if (time_get_uptime_ns() - rpsLastBusyNs < kIdleDropNs || !forcewakeGet()) {
        return;
    }
    setClock(rpsMin);
    forcewakePut();
}

void IntelGen9Driver::setClockMode(ClockMode mode) {
    rpsMode = mode;
    if (rpsMax == 0 || !forcewakeGet()) {
        return;
    }
    setClock(mode == ClockMode::Max ? rpsMax : rpsMin);
    forcewakePut();
}

void IntelGen9Driver::logClock() {
    if (rpsMax == 0) {
        log("[drm] GPU clock: not controlled\n");
        return;
    }
    if (!forcewakeGet()) {
        return;
    }
    const uint32_t actual = isGen12() ? gen12Cagf(readReg(GEN12_RPSTAT1)) : readReg(GEN6_RPSTAT1) >> 23;
    const uint32_t control = readReg(GEN6_RP_CONTROL);
    forcewakePut();
    log("[drm] GPU clock: ");
    logDec(megahertz(actual));
    log(" MHz now, ");
    logDec(megahertz(rpsRequested));
    log(" requested (");
    logDec(megahertz(rpsMin));
    log("-");
    logDec(megahertz(rpsMax));
    log("), mode ");
    log(rpsMode == ClockMode::Auto ? "auto" : rpsMode == ClockMode::Max ? "max" : "min");
    log(", ");
    logDec(rpsChanges);
    log(" changes, RP_CONTROL ");
    char hex[11] = "0x";
    for (int i = 0; i < 8; ++i) {
        const uint32_t digit = (control >> (28 - 4 * i)) & 0xF;
        hex[2 + i] = static_cast<char>(digit < 10 ? '0' + digit : 'a' + digit - 10);
    }
    hex[10] = 0;
    log(hex);
    log("\n");
}

}  // namespace intel_gen9
