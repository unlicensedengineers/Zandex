// What drives the screen (display modes, step 1: plans/display-modes.md): which
// transcoder feeds pipe A, through which DDI port, in which mode (DP, HDMI,
// DVI), with which PLL, timings and scaler; for DisplayPort also the sink's
// capabilities (DPCD), which for the PC's VGA output are those of a DP-to-VGA
// converter on the board, and the monitor's EDID read through it (I2C over
// AUX). Only reads: the AUX channel's requests read the sink and change
// nothing on the screen. All of it goes to the kernel log as [i915] out lines.

#include <graphics/intel_gen9.hpp>
#include <graphics/edid.hpp>

#include <graphics/console.hpp>
#include <cpu/smp.hpp>

namespace intel_gen9 {

namespace {

// Skylake display registers (Linux's i915_reg.h).
constexpr uint32_t kTransDdiFuncCtl[4] = { 0x60400, 0x61400, 0x62400, 0x6F400 };   // A, B, C, eDP
constexpr uint32_t kTransTimings[4] = { 0x60000, 0x61000, 0x62000, 0x6F000 };
constexpr uint32_t kTransConf[4] = { 0x70008, 0x71008, 0x72008, 0x7F008 };
constexpr const char* kTransName[4] = { "A", "B", "C", "EDP" };
constexpr uint32_t REG_DDI_BUF_CTL = 0x64000;     // + 0x100 * port
constexpr uint32_t REG_DP_TP_CTL = 0x64040;
constexpr uint32_t REG_DP_TP_STATUS = 0x64044;
constexpr uint32_t kAuxCtl[4] = { 0x64010, 0x64110, 0x64210, 0x64310 };   // AUX A-D
constexpr uint32_t REG_DPLL_CTRL1 = 0x6C058;
constexpr uint32_t REG_DPLL_CTRL2 = 0x6C05C;
constexpr uint32_t REG_DPLL_STATUS = 0x6C060;
constexpr uint32_t kDpllCfgcr[3][2] = { {0x6C040, 0x6C044}, {0x6C048, 0x6C04C}, {0x6C050, 0x6C054} };
constexpr uint32_t kDpllEnable[4] = { 0x46010, 0x46014, 0x46040, 0x46060 };  // LCPLL1/2, WRPLL1/2
constexpr uint32_t REG_CDCLK_CTL = 0x46000;
constexpr uint32_t REG_PWR_WELL_CTL2 = 0x45404;
constexpr uint32_t REG_SFUSE_STRAP = 0xC2014;
constexpr uint32_t REG_SDEISR = 0xC4008;
constexpr uint32_t REG_DBUF_CTL = 0x45008;
constexpr uint32_t REG_PS_CTRL_A1 = 0x68180;      // pipe A's first scaler
constexpr uint32_t REG_PS_WIN_POS_A1 = 0x68170;
constexpr uint32_t REG_PS_WIN_SZ_A1 = 0x68174;
constexpr uint32_t REG_PS_CTRL_A2 = 0x68280;
constexpr uint32_t REG_PLANE_POS_A = 0x7018C;
constexpr uint32_t REG_PLANE_BUF_CFG_A = 0x7027C;
constexpr uint32_t REG_PLANE_WM_A = 0x70240;      // levels 0-7, + 4 each
constexpr uint32_t REG_PLANE_WM_TRANS_A = 0x70268;
constexpr uint32_t REG_CUR_BUF_CFG_A = 0x7017C;

// DDI_AUX_CTL bits (Skylake).
constexpr uint32_t AUX_SEND_BUSY = 1u << 31;
constexpr uint32_t AUX_DONE = 1u << 30;
constexpr uint32_t AUX_TIME_OUT_ERROR = 1u << 28;
constexpr uint32_t AUX_TIME_OUT_1600US = 3u << 26;
constexpr uint32_t AUX_RECEIVE_ERROR = 1u << 25;
constexpr uint32_t AUX_SYNC_PULSES = (31u << 5) | 31u;   // fast-wake and sync, 32 each

void text(const char* t) { Console::get().drawText(t); }
void hex(uint64_t v) { Console::get().drawHex(v); }
void dec(uint64_t v) { Console::get().drawNumber(static_cast<int64_t>(v)); }
void reg(const char* name, uint32_t value) {
    text(" ");
    text(name);
    text("=");
    hex(value);
}

void hexBytes(const uint8_t* bytes, uint32_t count) {
    static const char kDigits[] = "0123456789abcdef";
    char line[3 * 16 + 1];
    for (uint32_t i = 0; i < count; i += 16) {
        uint32_t n = 0;
        for (uint32_t j = i; j < count && j < i + 16; ++j) {
            line[n++] = kDigits[bytes[j] >> 4];
            line[n++] = kDigits[bytes[j] & 0xF];
            line[n++] = ' ';
        }
        line[n] = '\0';
        text("[i915] out   ");
        text(line);
        text("\n");
    }
}

}  // namespace

// One AUX transaction: `send` out, the reply into `reply`; the reply's
// length, or -1 when the sink never answered.
int IntelGen9Driver::auxTransfer(uint32_t ctl, const uint8_t* send, uint32_t sendLen,
                                 uint8_t* reply, uint32_t replyCap) {
    if (sendLen == 0 || sendLen > 20) return -1;
    for (int attempt = 0; attempt < 3; ++attempt) {
        for (int wait = 0; (readReg(ctl) & AUX_SEND_BUSY) && wait < 1000; ++wait) SMP::delayUs(10);
        if (readReg(ctl) & AUX_SEND_BUSY) return -1;
        for (uint32_t i = 0; i < sendLen; i += 4) {
            uint32_t word = 0;
            for (uint32_t j = 0; j < 4; ++j) {
                word |= static_cast<uint32_t>(i + j < sendLen ? send[i + j] : 0) << (24 - 8 * j);
            }
            writeReg(ctl + 4 + i, word);
        }
        writeReg(ctl, AUX_SEND_BUSY | AUX_DONE | AUX_TIME_OUT_ERROR | AUX_TIME_OUT_1600US |
                          AUX_RECEIVE_ERROR | (sendLen << 20) | AUX_SYNC_PULSES);
        uint32_t status = 0;
        for (int wait = 0; wait < 1000; ++wait) {
            status = readReg(ctl);
            if (!(status & AUX_SEND_BUSY)) break;
            SMP::delayUs(10);
        }
        writeReg(ctl, status | AUX_DONE | AUX_TIME_OUT_ERROR | AUX_RECEIVE_ERROR);
        if (status & AUX_SEND_BUSY) return -1;
        if (status & (AUX_TIME_OUT_ERROR | AUX_RECEIVE_ERROR)) {
            SMP::delayUs(400);
            continue;
        }
        if (!(status & AUX_DONE)) continue;
        uint32_t size = (status >> 20) & 0x1F;
        if (size == 0 || size > 20) continue;
        for (uint32_t i = 0; i < size && i < replyCap; ++i) {
            const uint32_t word = readReg(ctl + 4 + (i & ~3u));
            reply[i] = static_cast<uint8_t>(word >> (24 - 8 * (i & 3)));
        }
        return static_cast<int>(size);
    }
    return -1;
}

// DPCD bytes [address, address + length), length <= 16.
bool IntelGen9Driver::dpcdRead(uint32_t ctl, uint32_t address, uint8_t* out, uint32_t length) {
    const uint8_t request[4] = { static_cast<uint8_t>(0x90 | ((address >> 16) & 0xF)),
                                 static_cast<uint8_t>(address >> 8), static_cast<uint8_t>(address),
                                 static_cast<uint8_t>(length - 1) };
    for (int tries = 0; tries < 8; ++tries) {
        uint8_t reply[20];
        const int n = auxTransfer(ctl, request, 4, reply, sizeof(reply));
        if (n < 1) return false;
        const uint8_t native = reply[0] & 0x30;
        if (native == 0x20) {   // DEFER
            SMP::delayUs(500);
            continue;
        }
        if (native != 0 || static_cast<uint32_t>(n - 1) < length) return false;
        for (uint32_t i = 0; i < length; ++i) out[i] = reply[1 + i];
        return true;
    }
    return false;
}

// One I2C-over-AUX request to the EDID's address (0x50); the data bytes it
// returned, or -1.
int IntelGen9Driver::auxI2c(uint32_t ctl, uint8_t command, const uint8_t* data, uint32_t length,
                            uint8_t* out, uint32_t outCap) {
    uint8_t request[20] = { static_cast<uint8_t>(command << 4), 0, 0x50 };
    uint32_t sendLen = 3;   // address only
    const bool read = (command & 3) == 1;
    if (length) {
        request[3] = static_cast<uint8_t>(length - 1);
        sendLen = 4;
        if (!read) {
            for (uint32_t i = 0; i < length && sendLen < 20; ++i) request[sendLen++] = data[i];
        }
    }
    for (int tries = 0; tries < 16; ++tries) {
        uint8_t reply[20];
        const int n = auxTransfer(ctl, request, sendLen, reply, sizeof(reply));
        if (n < 1) return -1;
        const uint8_t native = reply[0] & 0x30;
        const uint8_t i2c = reply[0] & 0xC0;
        if (native == 0x20 || i2c == 0x80) {   // DEFER
            SMP::delayUs(500);
            continue;
        }
        if (native != 0 || i2c != 0) return -1;   // NACK
        const int got = n - 1;
        for (int i = 0; i < got && static_cast<uint32_t>(i) < outCap; ++i) out[i] = reply[1 + i];
        return got;
    }
    return -1;
}

bool IntelGen9Driver::auxReadEdid(uint32_t ctl, uint8_t* out, uint32_t blocks) {
    const uint32_t total = blocks * edid::kBlockSize;
    const uint8_t offset = 0;
    bool ok = auxI2c(ctl, 0x4, &offset, 1, nullptr, 0) >= 0;   // write, MOT: the offset
    uint32_t have = 0;
    while (ok && have < total) {
        const uint32_t want = total - have < 16 ? total - have : 16;
        const int got = auxI2c(ctl, 0x5, nullptr, want, out + have, want);   // read, MOT
        if (got <= 0) ok = false;
        else have += static_cast<uint32_t>(got);
    }
    auxI2c(ctl, 0x1, nullptr, 0, nullptr, 0);   // stop: address-only read without MOT
    return ok && have == total;
}

void IntelGen9Driver::probeOutputs() {
    text("[i915] out");
    reg("CDCLK_CTL", readReg(REG_CDCLK_CTL));
    reg("PWR_WELL_CTL2", readReg(REG_PWR_WELL_CTL2));
    reg("SFUSE_STRAP", readReg(REG_SFUSE_STRAP));
    reg("SDEISR", readReg(REG_SDEISR));
    reg("DBUF_CTL", readReg(REG_DBUF_CTL));
    text("\n[i915] out");
    reg("DPLL_CTRL1", readReg(REG_DPLL_CTRL1));
    reg("DPLL_CTRL2", readReg(REG_DPLL_CTRL2));
    reg("DPLL_STATUS", readReg(REG_DPLL_STATUS));
    for (int i = 0; i < 4; ++i) {
        text(" PLL");
        dec(static_cast<uint64_t>(i));
        text("=");
        hex(readReg(kDpllEnable[i]));
    }
    for (int i = 0; i < 3; ++i) {
        text(" CFGCR");
        dec(static_cast<uint64_t>(i + 1));
        text("=");
        hex(readReg(kDpllCfgcr[i][0]));
        text("/");
        hex(readReg(kDpllCfgcr[i][1]));
    }
    text("\n");
    for (uint32_t port = 0; port < 5; ++port) {
        const uint32_t buf = readReg(REG_DDI_BUF_CTL + 0x100 * port);
        text("[i915] out port ");
        char name[2] = { static_cast<char>('A' + port), 0 };
        text(name);
        reg("DDI_BUF_CTL", buf);
        reg("DP_TP_CTL", readReg(REG_DP_TP_CTL + 0x100 * port));
        reg("DP_TP_STATUS", readReg(REG_DP_TP_STATUS + 0x100 * port));
        text("\n");
    }

    // The transcoder feeding pipe A: eDP's when enabled with pipe A as input,
    // else transcoder A.
    int trans = -1;
    for (int t = 0; t < 4; ++t) {
        const uint32_t func = readReg(kTransDdiFuncCtl[t]);
        const uint32_t base = kTransTimings[t];
        text("[i915] out trans ");
        text(kTransName[t]);
        reg("DDI_FUNC", func);
        reg("CONF", readReg(kTransConf[t]));
        reg("H", readReg(base + 0x0));
        reg("HB", readReg(base + 0x4));
        reg("HS", readReg(base + 0x8));
        reg("V", readReg(base + 0xC));
        reg("VB", readReg(base + 0x10));
        reg("VS", readReg(base + 0x14));
        reg("DATA_M", readReg(base + 0x30));
        reg("DATA_N", readReg(base + 0x34));
        reg("LINK_M", readReg(base + 0x40));
        reg("LINK_N", readReg(base + 0x44));
        text("\n");
        if (!(func & (1u << 31))) continue;
        if (t == 3) {
            const uint32_t input = (func >> 12) & 7;
            if (input == 0 || input == 4) trans = 3;
        } else if (t == 0 && trans < 0) {
            trans = 0;
        }
    }
    text("[i915] out pipe A");
    reg("PIPESRC", readReg(0x6001C));
    reg("PS1_CTRL", readReg(REG_PS_CTRL_A1));
    reg("PS1_POS", readReg(REG_PS_WIN_POS_A1));
    reg("PS1_SZ", readReg(REG_PS_WIN_SZ_A1));
    reg("PS2_CTRL", readReg(REG_PS_CTRL_A2));
    reg("PLANE_POS", readReg(REG_PLANE_POS_A));
    reg("PLANE_SIZE", readReg(REG_PLANE_SIZE_A));
    reg("PLANE_BUF_CFG", readReg(REG_PLANE_BUF_CFG_A));
    reg("CUR_BUF_CFG", readReg(REG_CUR_BUF_CFG_A));
    reg("WM_TRANS", readReg(REG_PLANE_WM_TRANS_A));
    text("\n[i915] out pipe A WM");
    for (int level = 0; level < 8; ++level) {
        text(" ");
        hex(readReg(REG_PLANE_WM_A + 4 * static_cast<uint32_t>(level)));
    }
    text("\n");
    if (trans < 0) {
        text("[i915] out: no transcoder drives pipe A\n");
        return;
    }

    // Decoded: port, mode, lanes, timings, the clock.
    const uint32_t func = readReg(kTransDdiFuncCtl[trans]);
    const uint32_t port = trans == 3 ? 0 : (func >> 28) & 7;
    const uint32_t mode = (func >> 24) & 7;
    static const char* const kModes[8] = { "HDMI", "DVI", "DP", "DP-MST", "FDI", "?", "?", "?" };
    static const uint32_t kBpc[4] = { 8, 10, 6, 12 };
    const uint32_t lanes = ((func >> 1) & 7) + 1;
    const uint32_t base = kTransTimings[trans];
    const uint32_t h = readReg(base), hs = readReg(base + 8), v = readReg(base + 0xC), vs = readReg(base + 0x14);
    const uint32_t hactive = (h & 0x1FFF) + 1, htotal = ((h >> 16) & 0x1FFF) + 1;
    const uint32_t vactive = (v & 0x1FFF) + 1, vtotal = ((v >> 16) & 0x1FFF) + 1;
    text("[i915] out: transcoder ");
    text(kTransName[trans]);
    text(" on DDI ");
    char portName[2] = { static_cast<char>('A' + port), 0 };
    text(portName);
    text(", ");
    text(kModes[mode]);
    if (mode == 2 || mode == 3) {
        text(" x");
        dec(lanes);
    }
    text(", ");
    dec(kBpc[(func >> 20) & 3]);
    text(" bpc, ");
    dec(hactive);
    text("x");
    dec(vactive);
    text(" (total ");
    dec(htotal);
    text("x");
    dec(vtotal);
    text(", hsync ");
    dec((hs & 0x1FFF) + 1);
    text("-");
    dec(((hs >> 16) & 0x1FFF) + 1);
    text(", vsync ");
    dec((vs & 0x1FFF) + 1);
    text("-");
    dec(((vs >> 16) & 0x1FFF) + 1);
    text(")");
    // The DDI's PLL, and for DP the pixel clock from the link M/N.
    const uint32_t ctrl2 = readReg(REG_DPLL_CTRL2);
    const uint32_t pll = (ctrl2 >> (port * 3 + 1)) & 3;
    text(", PLL ");
    dec(pll);
    if (!(ctrl2 & (1u << (port * 3)))) text(" (not overridden)");
    if (mode == 2 || mode == 3) {
        static const uint32_t kLinkKhz[8] = { 540000, 270000, 162000, 324000, 216000, 432000, 0, 0 };
        const uint32_t ctrl1 = readReg(REG_DPLL_CTRL1);
        const uint32_t linkKhz = kLinkKhz[(ctrl1 >> (pll * 6 + 1)) & 7];
        const uint32_t linkM = readReg(base + 0x40), linkN = readReg(base + 0x44);
        text(", link ");
        dec(linkKhz);
        text(" kHz");
        if (linkN) {
            const uint64_t pixelKhz = static_cast<uint64_t>(linkKhz) * (linkM & 0xFFFFFF) / (linkN & 0xFFFFFF);
            text(", pixel clock ");
            dec(pixelKhz);
            text(" kHz, ");
            const uint64_t total = static_cast<uint64_t>(htotal) * vtotal;
            dec(total ? (pixelKhz * 1000 + total / 2) / total : 0);
            text(" Hz");
        }
    }
    text("\n");
    if (mode != 2 && mode != 3) {
        text("[i915] out: not DisplayPort, no AUX channel (an HDMI/DVI port's EDID is on GMBUS)\n");
        return;
    }

    // The sink: DPCD and the monitor's EDID. Port E has no AUX channel of its
    // own; boards wire it to AUX A (the VBT says so; not read yet).
    const uint32_t ctl = kAuxCtl[port < 4 ? port : 0];
    text("[i915] out: AUX ");
    char auxName[2] = { static_cast<char>('A' + (port < 4 ? port : 0)), 0 };
    text(auxName);
    reg("CTL", readReg(ctl));
    text("\n");
    uint8_t dpcd[16];
    if (!dpcdRead(ctl, 0x000, dpcd, 16)) {
        text("[i915] out: the sink does not answer on AUX\n");
        return;
    }
    static const uint32_t kRanges[] = { 0x000, 0x010, 0x080, 0x100, 0x200, 0x500, 0x600 };
    for (uint32_t address : kRanges) {
        text("[i915] out DPCD ");
        hex(address);
        if (!dpcdRead(ctl, address, dpcd, 16)) {
            text(": no answer\n");
            continue;
        }
        text(":\n");
        hexBytes(dpcd, 16);
    }
    if (dpcdRead(ctl, 0x000, dpcd, 16)) {
        static const char* const kPortTypes[4] = { "DP", "VGA (analog)", "DVI/HDMI", "other" };
        text("[i915] out: sink DPCD ");
        dec(dpcd[0] >> 4);
        text(".");
        dec(dpcd[0] & 0xF);
        text(", max link ");
        dec(dpcd[1] * 27000u);
        text(" kHz x");
        dec(dpcd[2] & 0x1F);
        text((dpcd[5] & 1) ? ", a branch device, downstream " : ", no downstream port");
        if (dpcd[5] & 1) text(kPortTypes[(dpcd[5] >> 1) & 3]);
        uint8_t branch[16];
        if (dpcdRead(ctl, 0x500, branch, 12)) {
            text(", branch OUI ");
            hex(static_cast<uint32_t>(branch[0]) << 16 | branch[1] << 8 | branch[2]);
            char id[7] = {};
            for (int i = 0; i < 6; ++i) id[i] = (branch[3 + i] >= 0x20 && branch[3 + i] < 0x7F) ? static_cast<char>(branch[3 + i]) : 0;
            text(" id \"");
            text(id);
            text("\" hw ");
            hex(branch[9]);
            text(" fw ");
            dec(branch[10]);
            text(".");
            dec(branch[11]);
        }
        text("\n");
    }

    static uint8_t edidBytes[2 * edid::kBlockSize];
    if (!auxReadEdid(ctl, edidBytes, 1)) {
        text("[i915] out: no EDID over AUX\n");
        return;
    }
    if (edidBytes[126] > 0 && !auxReadEdid(ctl, edidBytes, 2)) {
        text("[i915] out: EDID extension unreadable\n");
    }
    text("[i915] out EDID:\n");
    hexBytes(edidBytes, edidBytes[126] > 0 ? 2 * edid::kBlockSize : edid::kBlockSize);
    edid::Info info;
    if (!edid::decode(edidBytes, info)) {
        text("[i915] out: EDID header or checksum bad\n");
        return;
    }
    text("[i915] out: monitor ");
    text(info.vendor);
    text(" ");
    hex(info.product);
    text(" \"");
    text(info.name);
    text("\" EDID ");
    dec(info.version);
    text(".");
    dec(info.revision);
    text(info.digital ? " digital" : " analog");
    if (info.maxVHz) {
        text(", range ");
        dec(info.minVHz);
        text("-");
        dec(info.maxVHz);
        text(" Hz, ");
        dec(info.minHKhz);
        text("-");
        dec(info.maxHKhz);
        text(" kHz, up to ");
        dec(info.maxPixelClockMhz);
        text(" MHz");
    }
    text("\n");
    static const char* const kSources[3] = { "detailed", "standard", "established" };
    for (uint32_t i = 0; i < info.modeCount; ++i) {
        const edid::Mode& m = info.modes[i];
        text("[i915] out mode ");
        dec(m.width);
        text("x");
        dec(m.height);
        text("@");
        dec(m.refresh);
        text(" ");
        text(kSources[static_cast<int>(m.source)]);
        if (m.preferred) text(" preferred");
        if (m.interlaced) text(" interlaced");
        if (m.pixelClockKhz) {
            text(" clock ");
            dec(m.pixelClockKhz);
            text(" h ");
            dec(m.hsyncStart);
            text(" ");
            dec(m.hsyncEnd);
            text(" ");
            dec(m.htotal);
            text(" v ");
            dec(m.vsyncStart);
            text(" ");
            dec(m.vsyncEnd);
            text(" ");
            dec(m.vtotal);
            text(m.hsyncPositive ? " +h" : " -h");
            text(m.vsyncPositive ? " +v" : " -v");
        }
        text("\n");
    }
}

}  // namespace intel_gen9
