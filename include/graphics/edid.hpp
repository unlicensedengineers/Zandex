#pragma once

// EDID 1.3/1.4 decoding (VESA E-EDID): the monitor's name, its range limits
// and every mode it lists (detailed timings with their full timing, standard
// and established ones by size and refresh). Pure and freestanding, so the
// host fixtures (tools/i915-fixtures) test it with real monitors' EDIDs.

#include <stdint.h>

namespace edid {

constexpr uint32_t kBlockSize = 128;
constexpr uint32_t kMaxModes = 48;

enum class ModeSource : uint8_t { Detailed, Standard, Established };

struct Mode {
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t refresh = 0;            // Hz (rounded)
    ModeSource source = ModeSource::Standard;
    bool preferred = false;          // the first detailed timing
    // Full timing: detailed timings only (the others need DMT/CVT tables).
    uint32_t pixelClockKhz = 0;
    uint16_t hsyncStart = 0, hsyncEnd = 0, htotal = 0;
    uint16_t vsyncStart = 0, vsyncEnd = 0, vtotal = 0;
    bool hsyncPositive = false, vsyncPositive = false, interlaced = false;
};

struct Info {
    bool valid = false;              // header and checksum of block 0
    char vendor[4] = {};             // PNP id, "DEL"
    uint16_t product = 0;
    uint8_t version = 0, revision = 0;
    bool digital = false;
    char name[14] = {};              // the 0xFC descriptor, trimmed
    uint8_t extensions = 0;
    // Range limits (0xFD), 0 when absent.
    uint8_t minVHz = 0, maxVHz = 0, minHKhz = 0, maxHKhz = 0;
    uint16_t maxPixelClockMhz = 0;
    Mode modes[kMaxModes];
    uint32_t modeCount = 0;
};

inline bool checksumOk(const uint8_t* block) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < kBlockSize; ++i) sum = static_cast<uint8_t>(sum + block[i]);
    return sum == 0;
}

inline bool headerOk(const uint8_t* block) {
    static const uint8_t kHeader[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    for (int i = 0; i < 8; ++i) {
        if (block[i] != kHeader[i]) return false;
    }
    return true;
}

namespace detail {

inline bool addMode(Info& info, const Mode& mode) {
    if (mode.width == 0 || mode.height == 0) return false;
    for (uint32_t i = 0; i < info.modeCount; ++i) {
        const Mode& m = info.modes[i];
        if (m.width == mode.width && m.height == mode.height && m.refresh == mode.refresh &&
            m.interlaced == mode.interlaced) {
            return false;   // the first (most detailed) wins
        }
    }
    if (info.modeCount >= kMaxModes) return false;
    info.modes[info.modeCount++] = mode;
    return true;
}

// An 18-byte detailed timing descriptor (pixel clock != 0).
inline bool decodeDetailed(const uint8_t* d, Mode& m) {
    const uint32_t clock10k = static_cast<uint32_t>(d[0]) | static_cast<uint32_t>(d[1]) << 8;
    if (clock10k == 0) return false;
    const uint32_t hactive = d[2] | static_cast<uint32_t>(d[4] >> 4) << 8;
    const uint32_t hblank = d[3] | static_cast<uint32_t>(d[4] & 0xF) << 8;
    const uint32_t vactive = d[5] | static_cast<uint32_t>(d[7] >> 4) << 8;
    const uint32_t vblank = d[6] | static_cast<uint32_t>(d[7] & 0xF) << 8;
    const uint32_t hsyncOffset = d[8] | static_cast<uint32_t>((d[11] >> 6) & 3) << 8;
    const uint32_t hsyncWidth = d[9] | static_cast<uint32_t>((d[11] >> 4) & 3) << 8;
    const uint32_t vsyncOffset = (d[10] >> 4) | static_cast<uint32_t>((d[11] >> 2) & 3) << 4;
    const uint32_t vsyncWidth = (d[10] & 0xF) | static_cast<uint32_t>(d[11] & 3) << 4;
    if (hactive == 0 || vactive == 0) return false;
    m = Mode{};
    m.source = ModeSource::Detailed;
    m.pixelClockKhz = clock10k * 10;
    m.width = static_cast<uint16_t>(hactive);
    m.height = static_cast<uint16_t>(vactive);
    m.hsyncStart = static_cast<uint16_t>(hactive + hsyncOffset);
    m.hsyncEnd = static_cast<uint16_t>(hactive + hsyncOffset + hsyncWidth);
    m.htotal = static_cast<uint16_t>(hactive + hblank);
    m.vsyncStart = static_cast<uint16_t>(vactive + vsyncOffset);
    m.vsyncEnd = static_cast<uint16_t>(vactive + vsyncOffset + vsyncWidth);
    m.vtotal = static_cast<uint16_t>(vactive + vblank);
    m.interlaced = (d[17] & 0x80) != 0;
    // Digital separate sync (bits 4:3 = 11) gives both polarities; analog
    // and composite ones say only hsync (bit 1) and imply vsync negative.
    if ((d[17] & 0x18) == 0x18) {
        m.vsyncPositive = (d[17] & 0x04) != 0;
        m.hsyncPositive = (d[17] & 0x02) != 0;
    } else {
        m.hsyncPositive = (d[17] & 0x02) != 0;
    }
    if (m.interlaced) {
        m.height = static_cast<uint16_t>(m.height * 2);
    }
    const uint64_t total = static_cast<uint64_t>(m.htotal) * m.vtotal;
    m.refresh = total ? static_cast<uint16_t>((static_cast<uint64_t>(m.pixelClockKhz) * 1000 + total / 2) / total) : 0;
    return true;
}

// A two-byte standard timing; false for the unused 0x0101.
inline bool decodeStandard(uint8_t b0, uint8_t b1, uint8_t version, uint8_t revision, Mode& m) {
    if ((b0 == 0x01 && b1 == 0x01) || b0 == 0x00) return false;
    m = Mode{};
    m.source = ModeSource::Standard;
    m.width = static_cast<uint16_t>((b0 + 31) * 8);
    switch (b1 >> 6) {
        case 0:   // 16:10 from EDID 1.3 on, 1:1 before
            m.height = (version > 1 || revision >= 3) ? static_cast<uint16_t>(m.width * 10 / 16) : m.width;
            break;
        case 1: m.height = static_cast<uint16_t>(m.width * 3 / 4); break;
        case 2: m.height = static_cast<uint16_t>(m.width * 4 / 5); break;
        default: m.height = static_cast<uint16_t>(m.width * 9 / 16); break;
    }
    m.refresh = static_cast<uint16_t>((b1 & 0x3F) + 60);
    return true;
}

}  // namespace detail

// Decodes block 0 (and the mode lists of nothing else: CEA extensions are
// for TVs, not this VGA monitor). False when the header or checksum is bad.
inline bool decode(const uint8_t* block, Info& info) {
    info = Info{};
    if (!headerOk(block) || !checksumOk(block)) return false;
    info.valid = true;
    const uint16_t id = static_cast<uint16_t>(block[8] << 8 | block[9]);
    info.vendor[0] = static_cast<char>('A' - 1 + ((id >> 10) & 0x1F));
    info.vendor[1] = static_cast<char>('A' - 1 + ((id >> 5) & 0x1F));
    info.vendor[2] = static_cast<char>('A' - 1 + (id & 0x1F));
    info.product = static_cast<uint16_t>(block[10] | block[11] << 8);
    info.version = block[18];
    info.revision = block[19];
    info.digital = (block[20] & 0x80) != 0;
    info.extensions = block[126];

    bool first = true;
    for (int slot = 0; slot < 4; ++slot) {
        const uint8_t* d = block + 54 + slot * 18;
        Mode m;
        if (detail::decodeDetailed(d, m)) {
            m.preferred = first;
            first = false;
            detail::addMode(info, m);
            continue;
        }
        // A display descriptor: 00 00 00 TAG 00.
        if (d[0] != 0 || d[1] != 0) continue;
        if (d[3] == 0xFC) {
            int n = 0;
            for (int i = 5; i < 18 && d[i] != 0x0A && n < 13; ++i) info.name[n++] = static_cast<char>(d[i]);
            while (n > 0 && info.name[n - 1] == ' ') --n;
            info.name[n] = '\0';
        } else if (d[3] == 0xFD) {
            info.minVHz = d[5];
            info.maxVHz = d[6];
            info.minHKhz = d[7];
            info.maxHKhz = d[8];
            info.maxPixelClockMhz = static_cast<uint16_t>(d[9] * 10);
        } else if (d[3] == 0xFA) {   // six more standard timings
            for (int i = 0; i < 6; ++i) {
                if (detail::decodeStandard(d[5 + i * 2], d[6 + i * 2], info.version, info.revision, m)) {
                    detail::addMode(info, m);
                }
            }
        }
    }
    for (int i = 0; i < 8; ++i) {
        Mode m;
        if (detail::decodeStandard(block[38 + i * 2], block[39 + i * 2], info.version, info.revision, m)) {
            detail::addMode(info, m);
        }
    }
    // Established timings I, II and the manufacturer's byte (VESA order).
    struct Est { uint16_t w, h, hz; };
    static const Est kEstablished[17] = {
        {720, 400, 70}, {720, 400, 88}, {640, 480, 60}, {640, 480, 67},
        {640, 480, 72}, {640, 480, 75}, {800, 600, 56}, {800, 600, 60},
        {800, 600, 72}, {800, 600, 75}, {832, 624, 75}, {1024, 768, 87},
        {1024, 768, 60}, {1024, 768, 70}, {1024, 768, 75}, {1280, 1024, 75},
        {1152, 870, 75},
    };
    const uint32_t bits = static_cast<uint32_t>(block[35]) << 16 | static_cast<uint32_t>(block[36]) << 8 | block[37];
    for (int i = 0; i < 17; ++i) {
        if (!(bits & (1u << (23 - i)))) continue;
        Mode m;
        m.source = ModeSource::Established;
        m.width = kEstablished[i].w;
        m.height = kEstablished[i].h;
        m.refresh = kEstablished[i].hz;
        m.interlaced = i == 11;   // 1024x768 at 87 Hz is interlaced
        detail::addMode(info, m);
    }
    return true;
}

}  // namespace edid
