// Host-side HID report-descriptor fixture tests.
//
// Drives the pure parsers the USB driver uses for Consumer Control interfaces
// and report-protocol mice (include/drivers/hid/hid_report.hpp): where a
// mouse's buttons, X/Y, wheel and pan are (the PC's Logitech c077, QEMU's
// usb-mouse, a Unifying receiver, 16-bit gaming mice, a Microsoft tilt
// wheel) and how its reports decode; where Mute, Volume Up and Volume Down
// sit in a device's reports (bitfields, arrays of 16-bit usages, explicit
// usage lists, report IDs, Push/Pop, 32-bit usages), how a report decodes
// against that, and that malformed descriptors are rejected without reading
// out of bounds (random and mutated ones included; build with the sanitizers,
// as tools/run-hid-fixtures.sh does).
//
// Build/run with tools/run-hid-fixtures.sh.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include <drivers/hid/hid_report.hpp>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::printf("  FAIL: %s (line %d)\n", #cond, __LINE__);            \
        }                                                                      \
    } while (0)

#define CHECK_EQ(a, b)                                                         \
    do {                                                                       \
        ++g_checks;                                                            \
        auto _va = (a);                                                        \
        auto _vb = (b);                                                        \
        if (!(_va == _vb)) {                                                   \
            ++g_failures;                                                      \
            std::printf("  FAIL: %s == %s (line %d): got 0x%llx vs 0x%llx\n",  \
                        #a, #b, __LINE__,                                      \
                        (unsigned long long)_va, (unsigned long long)_vb);     \
        }                                                                      \
    } while (0)

using Bytes = std::vector<uint8_t>;

static hid::ParseResult parse(const Bytes& d, hid::ConsumerLayout& layout) {
    // A copy of exactly its size on the heap, so the sanitizer catches a
    // read one byte past the end.
    uint8_t* copy = new uint8_t[d.empty() ? 1 : d.size()];
    if (!d.empty()) std::memcpy(copy, d.data(), d.size());
    const hid::ParseResult r = hid::parseConsumerControl(d.empty() ? nullptr : copy, (uint32_t)d.size(), layout);
    delete[] copy;
    return r;
}

static hid::ConsumerPressed decodeRaw(const hid::ConsumerLayout& layout, const Bytes& report) {
    uint8_t* copy = new uint8_t[report.empty() ? 1 : report.size()];
    if (!report.empty()) std::memcpy(copy, report.data(), report.size());
    const hid::ConsumerPressed p =
        hid::decodeConsumerControl(layout, report.empty() ? nullptr : copy, (uint32_t)report.size());
    delete[] copy;
    return p;
}

constexpr uint8_t M = 1, U = 2, D = 4, ALL = M | U | D;

// The three keys as masks: `spoken` has those the layout can report when the
// report speaks for its ID, `down` those it holds; `others` counts the
// other consumer usages held.
struct Keys {
    uint8_t spoken;
    uint8_t down;
    uint8_t others;
};

static uint8_t keyBit(uint16_t usage) {
    switch (usage) {
    case hid::kUsageMute: return M;
    case hid::kUsageVolumeIncrement: return U;
    case hid::kUsageVolumeDecrement: return D;
    default: return 0;
    }
}

static Keys decode(const hid::ConsumerLayout& layout, const Bytes& report) {
    const hid::ConsumerPressed p = decodeRaw(layout, report);
    Keys k = {};
    if (p.spoken) {
        for (uint16_t u : {hid::kUsageMute, hid::kUsageVolumeIncrement, hid::kUsageVolumeDecrement}) {
            if (hid::hasUsage(layout, u)) k.spoken |= keyBit(u);
        }
    }
    for (uint8_t i = 0; i < p.count; ++i) {
        if (keyBit(p.usages[i])) k.down |= keyBit(p.usages[i]);
        else ++k.others;
    }
    return k;
}

static bool holds(const hid::ConsumerLayout& layout, const Bytes& report, uint16_t usage) {
    const hid::ConsumerPressed p = decodeRaw(layout, report);
    for (uint8_t i = 0; i < p.count; ++i) {
        if (p.usages[i] == usage) return true;
    }
    return false;
}

// The variable element that reports `usage` first, or nullptr.
static const hid::ConsumerBit* bitFor(const hid::ConsumerLayout& l, uint16_t usage) {
    for (uint8_t i = 0; i < l.bitCount; ++i) {
        if (l.bits[i].usage == usage) return &l.bits[i];
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Real-world descriptors
// ---------------------------------------------------------------------------

// A keyboard's second interface as most keyboards with media keys have it
// (Dell KB216, Logitech K200/K270, Microsoft Wired 600 are all of this
// shape): System Control under report ID 1, then Consumer Control under ID 2
// as one bit per key, with a 16-bit usage among them (AC Home, 0x0A).
static const Bytes kBitfield = {
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01,       // Generic Desktop, System Control, Collection
    0x85, 0x01,                               //   Report ID 1
    0x19, 0x81, 0x29, 0x83,                   //   Usage Min Power Down, Max Wake Up
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03,
    0x81, 0x02,                               //   Input (Data, Var, Abs): 3 bits
    0x95, 0x05, 0x81, 0x01,                   //   Input (Const): padding
    0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01,       // Consumer, Consumer Control, Collection
    0x85, 0x02,                               //   Report ID 2
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08,
    0x09, 0xB5, 0x09, 0xB6, 0x09, 0xB7, 0x09, 0xCD,   // next, previous, stop, play/pause
    0x09, 0xE2, 0x09, 0xE9, 0x09, 0xEA,       //   mute (bit 4), volume up (5), down (6)
    0x0A, 0x23, 0x02,                         //   AC Home (bit 7)
    0x81, 0x02,
    0x95, 0x08, 0x0A, 0x83, 0x01, 0x0A, 0x8A, 0x01, 0x0A, 0x92, 0x01, 0x0A, 0x94, 0x01,
    0x0A, 0x21, 0x02, 0x0A, 0x24, 0x02, 0x0A, 0x25, 0x02, 0x0A, 0x2A, 0x02,
    0x81, 0x02,                               //   a second byte of app keys
    0xC0,
};

// The array form of 16-bit usages, as in Linux's
// Documentation/usb/gadget_hid and many generic 2.4 GHz receivers: one
// element over Usage Minimum 0 .. Usage Maximum 0x29C.
static const Bytes kArray16 = {
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01,
    0x85, 0x03,                               // Report ID 3
    0x15, 0x00, 0x26, 0x9C, 0x02,             // Logical 0 .. 0x29C
    0x19, 0x00, 0x2A, 0x9C, 0x02,             // Usage 0 .. 0x29C
    0x75, 0x10, 0x95, 0x02,                   // two 16-bit elements
    0x81, 0x00,                               // Input (Data, Array, Abs)
    0xC0,
};

// An explicit usage list in an array, no report IDs (a consumer-only
// interface, as small media remotes have): 1 up, 2 down, 3 mute, 0 none.
static const Bytes kArrayList = {
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01,
    0x15, 0x01, 0x25, 0x03, 0x75, 0x02, 0x95, 0x01,
    0x09, 0xE9, 0x09, 0xEA, 0x09, 0xE2,
    0x81, 0x00,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,       // padding to the byte
    0xC0,
};

// A USB headset's buttons: volume up and down as bits, mute on the
// Telephony page (Phone Mute, not ours), behind a Push/Pop.
static const Bytes kHeadset = {
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01,
    0x15, 0x00, 0x25, 0x01, 0x09, 0xE9, 0x09, 0xEA, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0xA4,                                     // Push
    0x05, 0x0B, 0x09, 0x2F, 0x95, 0x01, 0x81, 0x06,   // Telephony: Phone Mute (relative)
    0xB4,                                     // Pop: Consumer, count 2 again
    0x95, 0x05, 0x81, 0x03,                   // padding
    0xC0,
};

// QEMU's usb-kbd (hw/usb/dev-hid.c): a boot keyboard, nothing consumer.
static const Bytes kQemuKeyboard = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x75, 0x01, 0x95, 0x08, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0xFF, 0x05, 0x07, 0x19, 0x00, 0x29, 0xFF, 0x81, 0x00, 0xC0,
};

// A keyboard interface without a boot subclass that carries both: the
// keyboard under ID 1 and an 8-bit consumer array under ID 2 whose Logical
// Maximum is written 0xFF in one byte (reads as -1: taken unsigned).
static const Bytes kCombined = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0xFF, 0x19, 0x00, 0x29, 0xFF, 0x81, 0x00,
    0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02,
    0x15, 0x00, 0x25, 0xFF, 0x19, 0x00, 0x29, 0xFF, 0x75, 0x08, 0x95, 0x01, 0x81, 0x00,
    0xC0,
};

// 32-bit usages naming their own page, under another usage page, and
// Usage Minimum/Maximum as a range of consumer bits.
static const Bytes kExtended = {
    0x05, 0x01, 0x09, 0x00, 0xA1, 0x01,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02,
    0x0B, 0xEA, 0x00, 0x0C, 0x00,             // Usage (Consumer: Volume Decrement), 32-bit
    0x0B, 0xE2, 0x00, 0x0C, 0x00,             // Usage (Consumer: Mute)
    0x81, 0x02,
    0x05, 0x0C, 0x19, 0xE8, 0x29, 0xEA, 0x95, 0x03, 0x81, 0x02,   // 0xE8..0xEA: up is bit 3
    0x95, 0x03, 0x81, 0x03,
    0xC0,
};

// A keyboard whose Fn row sends 16-bit usages through an array with report
// IDs, over Usage/Logical Maximum 0x3FF (the shape of many laptop-style and
// compact keyboards' Fn+key media keys), behind a System Control report.
static const Bytes kArray3ff = {
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, 0x04,
    0x19, 0x81, 0x29, 0x83, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02,
    0x95, 0x05, 0x81, 0x01, 0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x05,
    0x19, 0x00, 0x2A, 0xFF, 0x03, 0x15, 0x00, 0x26, 0xFF, 0x03,   // 0 .. 0x3FF
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
    0xC0,
};

static void testRealWorld() {
    std::printf("-- real-world descriptors\n");
    hid::ConsumerLayout l = {};

    CHECK(parse(kBitfield, l) == hid::ParseResult::Ok);
    CHECK(l.usesReportIds);
    CHECK_EQ(l.bitCount, 16);
    CHECK_EQ(l.arrayCount, 0);
    for (uint16_t u : {hid::kUsageMute, hid::kUsageVolumeIncrement, hid::kUsageVolumeDecrement}) {
        const hid::ConsumerBit* b = bitFor(l, u);
        CHECK(b != nullptr);
        if (b) {
            CHECK_EQ(b->reportId, 2);
            CHECK_EQ(b->bitSize, 1);
        }
    }
    CHECK_EQ(bitFor(l, hid::kUsageMute)->bitOffset, 4);
    CHECK_EQ(bitFor(l, hid::kUsageVolumeIncrement)->bitOffset, 5);
    CHECK_EQ(bitFor(l, hid::kUsageVolumeDecrement)->bitOffset, 6);
    CHECK_EQ(bitFor(l, 0x0223)->bitOffset, 7);    // AC Home, a 16-bit usage
    CHECK_EQ(bitFor(l, 0x022A)->bitOffset, 15);
    CHECK(bitFor(l, 0x0081) == nullptr);           // System Control is another page
    CHECK_EQ(decode(l, {0x02, 0x00, 0x00}).spoken, ALL);
    CHECK_EQ(decode(l, {0x02, 0x00, 0x00}).down, 0);
    CHECK_EQ(decode(l, {0x02, 0x10, 0x00}).down, M);
    CHECK_EQ(decode(l, {0x02, 0x20, 0x00}).down, U);
    CHECK_EQ(decode(l, {0x02, 0x40, 0x00}).down, D);
    CHECK_EQ(decode(l, {0x02, 0x8F, 0xFF}).down, 0);     // the other keys ...
    CHECK_EQ(decode(l, {0x02, 0x8F, 0xFF}).others, 13);  // ... each listed once
    CHECK(holds(l, {0x02, 0x08, 0x00}, 0x00CD));         // play/pause
    CHECK(holds(l, {0x02, 0x00, 0x01}, 0x0183));
    CHECK_EQ(decode(l, {0x02, 0x70}).down, ALL);         // a short report is zero-filled
    CHECK_EQ(decode(l, {0x01, 0x07}).spoken, 0);         // System Control says nothing of them
    CHECK_EQ(decode(l, {0x02}).spoken, 0);               // an ID with nothing after it
    CHECK_EQ(decode(l, {}).spoken, 0);

    l = {};
    CHECK(parse(kArray16, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.bitCount, 0);
    CHECK_EQ(l.arrayCount, 1);
    CHECK_EQ(l.arrays[0].reportId, 3);
    CHECK_EQ(l.arrays[0].bitOffset, 0);
    CHECK_EQ(l.arrays[0].size, 16);
    CHECK_EQ(l.arrays[0].count, 2);
    CHECK_EQ(l.arrays[0].logicalMaximum, 0x29C);
    CHECK_EQ(decode(l, {0x03, 0x00, 0x00, 0x00, 0x00}).spoken, ALL);
    CHECK_EQ(decode(l, {0x03, 0x00, 0x00, 0x00, 0x00}).down, 0);
    CHECK_EQ(decode(l, {0x03, 0x00, 0x00, 0x00, 0x00}).others, 0);   // 0 is "nothing"
    CHECK_EQ(decode(l, {0x03, 0xE9, 0x00, 0x00, 0x00}).down, U);
    CHECK_EQ(decode(l, {0x03, 0xCD, 0x00, 0xEA, 0x00}).down, D);      // second element
    CHECK(holds(l, {0x03, 0xCD, 0x00, 0xEA, 0x00}, 0x00CD));
    CHECK_EQ(decode(l, {0x03, 0xE2, 0x00, 0xE9, 0x00}).down, M | U);
    CHECK_EQ(decode(l, {0x03, 0xE9, 0x01, 0x00, 0x00}).down, 0);      // 0x1E9 is another usage
    CHECK(holds(l, {0x03, 0xE9, 0x01, 0x00, 0x00}, 0x01E9));
    CHECK_EQ(decode(l, {0x03, 0x9D, 0x02, 0x00, 0x00}).others, 0);    // past Logical Maximum
    CHECK_EQ(decode(l, {0x03, 0xE9, 0x00, 0xE9, 0x00}).others, 0);    // held twice, listed once
    CHECK_EQ(decodeRaw(l, {0x03, 0xE9, 0x00, 0xE9, 0x00}).count, 1);
    CHECK_EQ(decode(l, {0x03, 0xE9, 0x00}).down, U);                  // cut short: zero-filled
    CHECK_EQ(decode(l, {0x02, 0xE9, 0x00, 0x00, 0x00}).spoken, 0);

    l = {};
    CHECK(parse(kArray3ff, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.arrayCount, 1);
    CHECK_EQ(l.arrays[0].reportId, 5);
    CHECK_EQ(l.arrays[0].logicalMaximum, 0x3FF);
    CHECK_EQ(decode(l, {0x05, 0xEA, 0x00}).down, D);
    CHECK(holds(l, {0x05, 0xFF, 0x03}, 0x03FF));
    CHECK(holds(l, {0x05, 0x6F, 0x00}, 0x006F));   // Display Brightness Increment
    CHECK_EQ(decode(l, {0x04, 0xEA, 0x00}).spoken, 0);

    l = {};
    CHECK(parse(kArrayList, l) == hid::ParseResult::Ok);
    CHECK(!l.usesReportIds);
    CHECK_EQ(l.arrays[0].logicalMinimum, 1);
    CHECK_EQ(l.arrays[0].logicalMaximum, 3);
    CHECK_EQ(decode(l, {0x00}).spoken, ALL);
    CHECK_EQ(decode(l, {0x00}).down, 0);
    CHECK_EQ(decode(l, {0x01}).down, U);
    CHECK_EQ(decode(l, {0x02}).down, D);
    CHECK_EQ(decode(l, {0x03}).down, M);
    CHECK_EQ(decode(l, {0xFC}).down, 0);   // padding bits are not the element
    CHECK_EQ(decode(l, {0xFC}).others, 0);

    l = {};
    CHECK(parse(kHeadset, l) == hid::ParseResult::Ok);
    CHECK(!hid::hasUsage(l, hid::kUsageMute));
    CHECK(hid::hasUsage(l, hid::kUsageVolumeIncrement) && hid::hasUsage(l, hid::kUsageVolumeDecrement));
    CHECK_EQ(l.bitCount, 2);
    CHECK_EQ(bitFor(l, hid::kUsageVolumeIncrement)->bitOffset, 0);
    CHECK_EQ(bitFor(l, hid::kUsageVolumeDecrement)->bitOffset, 1);
    CHECK_EQ(decode(l, {0x01}).spoken, U | D);
    CHECK_EQ(decode(l, {0x01}).down, U);
    CHECK_EQ(decode(l, {0x06}).down, D);   // bit 2 is Phone Mute
    CHECK_EQ(decode(l, {0x06}).others, 0);

    l = {};
    CHECK(parse(kQemuKeyboard, l) == hid::ParseResult::NoConsumerKeys);

    l = {};
    CHECK(parse(kCombined, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.arrayCount, 1);
    CHECK_EQ(l.arrays[0].reportId, 2);
    CHECK_EQ(l.arrays[0].logicalMaximum, 0xFF);   // 0x25 0xFF taken unsigned
    CHECK_EQ(l.arrays[0].bitOffset, 0);           // report 2's own offset space
    CHECK_EQ(decode(l, {0x02, 0xEA}).down, D);
    CHECK_EQ(decode(l, {0x01, 0x00, 0xE2, 0xE9, 0xEA, 0, 0, 0}).spoken, 0);   // a keyboard report

    l = {};
    CHECK(parse(kExtended, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.bitCount, 5);
    CHECK_EQ(bitFor(l, hid::kUsageVolumeDecrement)->bitOffset, 0);
    CHECK_EQ(bitFor(l, hid::kUsageMute)->bitOffset, 1);
    CHECK_EQ(bitFor(l, hid::kUsageVolumeIncrement)->bitOffset, 3);
    CHECK_EQ(decode(l, {0x01}).down, D);
    CHECK_EQ(decode(l, {0x02}).down, M);
    CHECK_EQ(decode(l, {0x08}).down, U);
    CHECK(holds(l, {0x04}, 0x00E8));
    CHECK_EQ(decode(l, {0x30}).down, D);   // bit 4 is the range's 0xEA too; bit 5 padding
}

// ---------------------------------------------------------------------------
// Edge cases the parser must get right
// ---------------------------------------------------------------------------

static void testEdges() {
    std::printf("-- edge cases\n");
    hid::ConsumerLayout l = {};

    // A variable field with more elements than usages: the last usage
    // covers the rest (HID 1.11 6.2.2.8).
    CHECK(parse({0x05, 0x0C, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x04, 0x09, 0xB5, 0x09, 0xE9, 0x81, 0x02},
                l) == hid::ParseResult::Ok);
    CHECK_EQ(l.bitCount, 4);
    CHECK_EQ(bitFor(l, hid::kUsageVolumeIncrement)->bitOffset, 1);
    CHECK_EQ(decode(l, {0x08}).down, U);

    // A field that is constant (padding) or relative is not a key.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x75, 0x01, 0x95, 0x01, 0x09, 0xE9, 0x81, 0x03}, l) == hid::ParseResult::NoConsumerKeys);
    CHECK(parse({0x05, 0x0C, 0x75, 0x01, 0x95, 0x01, 0x09, 0xE9, 0x81, 0x06}, l) == hid::ParseResult::NoConsumerKeys);

    // Output and Feature fields do not move Input offsets.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x75, 0x08, 0x95, 0x01, 0x09, 0x01, 0x91, 0x02, 0x09, 0x01, 0xB1, 0x02,
                 0x75, 0x01, 0x09, 0xE2, 0x81, 0x02}, l) == hid::ParseResult::Ok);
    CHECK_EQ(bitFor(l, hid::kUsageMute)->bitOffset, 0);

    // Fields before the first Report ID when the device uses IDs cannot be
    // read: dropped, not mistaken for report 1's.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x75, 0x01, 0x95, 0x01, 0x09, 0xE2, 0x81, 0x02, 0x85, 0x01, 0x09, 0xE9, 0x81, 0x02},
                l) == hid::ParseResult::Ok);
    CHECK(bitFor(l, hid::kUsageMute) == nullptr);
    CHECK(bitFor(l, hid::kUsageVolumeIncrement) != nullptr);
    CHECK_EQ(bitFor(l, hid::kUsageVolumeIncrement)->reportId, 1);

    // An array whose Logical Maximum, or element size, stops short of a
    // usage cannot report it.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x15, 0x00, 0x25, 0x10, 0x19, 0x00, 0x29, 0xFF, 0x75, 0x08, 0x95, 0x01, 0x81, 0x00},
                l) == hid::ParseResult::Ok);
    CHECK(!hid::hasUsage(l, hid::kUsageMute));
    CHECK(hid::hasUsage(l, 0x0010));
    CHECK_EQ(decode(l, {0xE2}).down, 0);
    CHECK_EQ(decode(l, {0xE2}).others, 0);
    l = {};
    CHECK(parse({0x05, 0x0C, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x19, 0x00, 0x29, 0xFF, 0x75, 0x04, 0x95, 0x01, 0x81, 0x00},
                l) == hid::ParseResult::Ok);
    CHECK_EQ(l.arrays[0].logicalMaximum, 15);
    CHECK(!hid::hasUsage(l, hid::kUsageMute));
    // ... and one whose list starts at 0xE0 has Volume Up at 0xE9 - 0xE0 + min.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x15, 0x01, 0x25, 0x0B, 0x19, 0xE0, 0x29, 0xEA, 0x75, 0x04, 0x95, 0x02, 0x81, 0x00},
                l) == hid::ParseResult::Ok);
    CHECK_EQ(decode(l, {0xA0}).down, U);   // second element: 0x0A
    CHECK_EQ(decode(l, {0x03}).down, M);
    CHECK(holds(l, {0x01}, 0x00E0));
    CHECK_EQ(decode(l, {0x0C}).others, 0);  // 12: past Logical Maximum

    // A signed array range: -1 .. 1 over three usages.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x15, 0xFF, 0x25, 0x01, 0x09, 0xE9, 0x09, 0xE2, 0x09, 0xEA, 0x75, 0x02, 0x95, 0x01,
                 0x81, 0x00}, l) == hid::ParseResult::Ok);
    CHECK_EQ(decode(l, {0x03}).down, U);   // raw 3 is -1
    CHECK_EQ(decode(l, {0x00}).down, M);
    CHECK_EQ(decode(l, {0x01}).down, D);
    CHECK_EQ(decode(l, {0x02}).down, 0);   // -2: out of range

    // Usage Maximum without Minimum starts at 0; backwards names nothing.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x29, 0xEA, 0x75, 0x08, 0x95, 0x01, 0x81, 0x00},
                l) == hid::ParseResult::Ok);
    CHECK_EQ(decode(l, {0xEA}).down, D);
    CHECK(parse({0x05, 0x0C, 0x19, 0xEA, 0x29, 0xE2, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02}, l) ==
          hid::ParseResult::NoConsumerKeys);

    // Local state ends at every main item.
    CHECK(parse({0x05, 0x0C, 0x09, 0xE2, 0xA1, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0xC0}, l) ==
          hid::ParseResult::NoConsumerKeys);

    // Fields beyond kMaxReportBits are not recorded.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x75, 0x08, 0x96, 0x00, 0x01, 0x81, 0x03,   // 256 bytes of padding
                 0x75, 0x01, 0x95, 0x01, 0x09, 0xE2, 0x81, 0x02}, l) == hid::ParseResult::NoConsumerKeys);

    // More variable elements than are kept: the first kMaxConsumerBits.
    l = {};
    CHECK(parse({0x05, 0x0C, 0x19, 0x01, 0x2A, 0xFF, 0x00, 0x75, 0x01, 0x95, 0xFF, 0x81, 0x02}, l) ==
          hid::ParseResult::Ok);
    CHECK_EQ(l.bitCount, hid::kMaxConsumerBits);
    // A report holding more usages than kMaxPressed lists kMaxPressed.
    CHECK_EQ(decodeRaw(l, Bytes(32, 0xFF)).count, hid::kMaxPressed);
}

// ---------------------------------------------------------------------------
// Malformed descriptors
// ---------------------------------------------------------------------------

static void testMalformed() {
    std::printf("-- malformed descriptors\n");
    hid::ConsumerLayout l = {};
    const Bytes bad[] = {
        {},                                                     // empty
        {0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85},             // Report ID's data cut off
        {0x05, 0x0C, 0x0B, 0xE9, 0x00},                         // 32-bit usage cut off
        {0xC0},                                                 // End Collection first
        {0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x75, 0x01, 0x95, 0x01, 0x09, 0xE2, 0x81, 0x02},   // never closed
        {0x05, 0x0C, 0x85, 0x00, 0x75, 0x01, 0x95, 0x01, 0x09, 0xE2, 0x81, 0x02},   // Report ID 0
        {0x05, 0x0C, 0x86, 0x00, 0x01, 0x75, 0x01, 0x95, 0x01, 0x09, 0xE2, 0x81, 0x02},   // Report ID 256
        {0x05, 0x0C, 0x76, 0x2C, 0x01, 0x95, 0x01, 0x09, 0xE2, 0x81, 0x02},   // Report Size 300
        {0x05, 0x0C, 0x75, 0x01, 0x96, 0xFF, 0xFF, 0x09, 0xE2, 0x81, 0x02},   // Report Count 65535
        {0xB4, 0x05, 0x0C},                                     // Pop without Push
        {0xA4, 0xA4, 0xA4, 0xA4, 0xA4},                         // Push past the stack
        {0xFE, 0x10, 0x00, 0x01, 0x02},                         // long item cut off
        {0xFE},                                                 // long item without its header
    };
    for (const Bytes& d : bad) {
        l = {};
        CHECK(parse(d, l) == hid::ParseResult::Malformed);
    }
    // A long item that fits is skipped.
    CHECK(parse({0xFE, 0x02, 0x10, 0xAA, 0xBB, 0x05, 0x0C, 0x75, 0x01, 0x95, 0x01, 0x09, 0xE2, 0x81, 0x02}, l) ==
          hid::ParseResult::Ok);
    // Every prefix of a good descriptor short of the whole is either
    // rejected or understood without reading past its end.
    for (size_t n = 0; n < kBitfield.size(); ++n) {
        l = {};
        const hid::ParseResult r = parse(Bytes(kBitfield.begin(), kBitfield.begin() + (long)n), l);
        CHECK(r == hid::ParseResult::Malformed || r == hid::ParseResult::NoConsumerKeys || r == hid::ParseResult::Ok);
        // The collections are open until the last byte, so no prefix passes.
        CHECK(r != hid::ParseResult::Ok);
    }
}

// ---------------------------------------------------------------------------
// Fuzzing: random and mutated descriptors
// ---------------------------------------------------------------------------

// What every accepted layout must satisfy, so decoding it cannot read out
// of bounds or loop on nonsense.
static bool sane(const hid::ConsumerLayout& l) {
    if (l.arrayCount > hid::kMaxConsumerArrays || l.bitCount > hid::kMaxConsumerBits) return false;
    for (uint8_t i = 0; i < l.bitCount; ++i) {
        const hid::ConsumerBit& b = l.bits[i];
        if (l.usesReportIds && b.reportId == 0) return false;
        if (b.bitSize < 1 || b.bitSize > 32 || b.usage == 0) return false;
        if ((uint32_t)b.bitOffset + b.bitSize > hid::kMaxReportBits) return false;
    }
    for (uint8_t i = 0; i < l.arrayCount; ++i) {
        const hid::ConsumerArray& a = l.arrays[i];
        if (l.usesReportIds && a.reportId == 0) return false;
        if (a.size < 1 || a.size > 32 || a.count == 0 || a.spanCount > hid::kMaxArraySpans) return false;
        if (a.logicalMinimum > a.logicalMaximum) return false;
        if ((uint32_t)a.bitOffset + (uint32_t)a.size * a.count > hid::kMaxReportBits) return false;
    }
    return true;
}

static void testFuzz() {
    std::printf("-- fuzz\n");
    std::mt19937 rng(12345);
    const Bytes* seeds[] = {&kBitfield, &kArray16, &kArrayList, &kHeadset, &kCombined, &kExtended, &kArray3ff};
    int accepted = 0;
    int insane = 0;
    for (int i = 0; i < 200000; ++i) {
        Bytes d;
        if (i % 2 == 0) {
            d.resize(rng() % 96);
            for (auto& b : d) b = (uint8_t)rng();
        } else {
            d = *seeds[rng() % 7];
            const int edits = 1 + (int)(rng() % 4);
            for (int e = 0; e < edits && !d.empty(); ++e) {
                const size_t at = rng() % d.size();
                switch (rng() % 3) {
                case 0: d[at] = (uint8_t)rng(); break;
                case 1: d.erase(d.begin() + (long)at); break;
                default: d.insert(d.begin() + (long)at, (uint8_t)rng()); break;
                }
            }
        }
        hid::ConsumerLayout l = {};
        if (parse(d, l) == hid::ParseResult::Ok) {
            ++accepted;
            if (!sane(l)) ++insane;
            uint8_t report[300];
            for (auto& b : report) b = (uint8_t)rng();
            const size_t len = rng() % sizeof(report);
            const hid::ConsumerPressed p = decodeRaw(l, Bytes(report, report + len));
            if (p.count > hid::kMaxPressed) ++insane;
        }
    }
    std::printf("   %d of 200000 accepted\n", accepted);
    CHECK_EQ(insane, 0);
    CHECK(accepted > 0);
}

// ---------------------------------------------------------------------------
// Mice (report protocol): hid::parseMouse / hid::decodeMouse
// ---------------------------------------------------------------------------

static hid::ParseResult parseM(const Bytes& d, hid::MouseLayout& layout) {
    uint8_t* copy = new uint8_t[d.empty() ? 1 : d.size()];
    if (!d.empty()) std::memcpy(copy, d.data(), d.size());
    const hid::ParseResult r = hid::parseMouse(d.empty() ? nullptr : copy, (uint32_t)d.size(), layout);
    delete[] copy;
    return r;
}

static hid::MouseReport decodeM(const hid::MouseLayout& layout, const Bytes& report) {
    uint8_t* copy = new uint8_t[report.empty() ? 1 : report.size()];
    if (!report.empty()) std::memcpy(copy, report.data(), report.size());
    const hid::MouseReport r = hid::decodeMouse(layout, report.empty() ? nullptr : copy, (uint32_t)report.size());
    delete[] copy;
    return r;
}

// Logitech's c077 (M105 / M-U0026 / B100 optical mice, low speed, 4-byte
// reports): three buttons and five bits of padding, then X, Y and the wheel
// as signed bytes in one Input item. In boot protocol it leaves the wheel
// byte at 0, which is what this parser is for.
static const Bytes kLogitechC077 = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,       // Generic Desktop, Mouse, Collection (Application)
    0x09, 0x01, 0xA1, 0x00,                   //   Pointer, Collection (Physical)
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03,       //     Buttons 1-3
    0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x03,       //     padding
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,   // X, Y, Wheel
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03,
    0x81, 0x06,                               //     Input (Data, Var, Rel)
    0xC0, 0xC0,
};

// The other common shape of the same report (Usage Maximum 3 over eight
// 1-bit elements): bits 3-7 repeat Button 3, which only its first element
// stands for here.
static const Bytes kButtons3Count8 = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x08, 0x75, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0,
};

// QEMU's usb-mouse (hw/usb/dev-hid.c, qemu_mouse_hid_report_descriptor):
// five buttons, then X, Y, Wheel bytes.
static const Bytes kQemuMouse = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0,
};

// QEMU's usb-tablet: absolute 16-bit X/Y, relative wheel. Not a relative
// mouse: parseMouse says NoMouse (the driver does not take it).
static const Bytes kQemuTablet = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xFF, 0x7F, 0x35, 0x00, 0x46, 0xFF, 0x7F,
    0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x35, 0x00, 0x45, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
    0xC0, 0xC0,
};

// A Logitech Unifying receiver's mouse interface (c52b, interface 1):
// report 2 the mouse (16 buttons, 12-bit X/Y, wheel, AC Pan), report 3 the
// paired keyboard's consumer keys (two 16-bit array elements), report 4
// System Control, report 8 vendor.
static const Bytes kUnifying = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x95, 0x10, 0x75, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x16, 0x01, 0xF8, 0x26, 0xFF, 0x07, 0x75, 0x0C, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06,
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x09, 0x38, 0x81, 0x06,
    0x05, 0x0C, 0x0A, 0x38, 0x02, 0x95, 0x01, 0x81, 0x06,
    0xC0, 0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x03, 0x75, 0x10, 0x95, 0x02, 0x15, 0x01, 0x26, 0xFF, 0x02,
    0x19, 0x01, 0x2A, 0xFF, 0x02, 0x81, 0x00, 0xC0,
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, 0x04, 0x75, 0x02, 0x95, 0x01, 0x15, 0x01, 0x25, 0x03,
    0x09, 0x82, 0x09, 0x81, 0x09, 0x83, 0x81, 0x60, 0x75, 0x06, 0x81, 0x03, 0xC0,
    0x06, 0xBC, 0xFF, 0x09, 0x88, 0xA1, 0x01, 0x85, 0x08, 0x19, 0x01, 0x29, 0xFF, 0x15, 0x01, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x00, 0xC0,
};

// A gaming mouse's interface 0 (Logitech G-series wired: no report IDs, 16
// buttons, 16-bit X/Y, wheel and AC Pan).
static const Bytes kGaming16 = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x95, 0x10, 0x75, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06,
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x09, 0x38, 0x81, 0x06,
    0x05, 0x0C, 0x0A, 0x38, 0x02, 0x95, 0x01, 0x81, 0x06,
    0xC0, 0xC0,
};

// A 2.4 GHz gaming receiver's single interface (Razer-style): the mouse
// under report ID 1 (8 buttons, 16-bit X/Y, wheel), a keyboard under ID 2
// and consumer keys under ID 3 (a 16-bit array), Push/Pop around the
// axes' range.
static const Bytes kReceiver16 = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x01, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x08, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x05, 0x01, 0xA4,                         //     Push
    0x16, 0x00, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06,
    0xB4,                                     //     Pop: Logical 0..1, size 1
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
    0xC0, 0xC0,
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x02,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x19, 0x00, 0x2A, 0xFF, 0x00, 0x81, 0x00,
    0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x03, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0,
};

// A Microsoft mouse with a tilt wheel (Comfort/IntelliMouse shape): report
// 0x1A inside logical collections, 16-bit X/Y, the wheel and AC Pan each
// beside a Resolution Multiplier Feature (report 0x12).
static const Bytes kMicrosoftPan = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x05, 0x01, 0x09, 0x02, 0xA1, 0x02, 0x85, 0x1A, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x95, 0x05, 0x75, 0x01, 0x15, 0x00, 0x25, 0x01, 0x81, 0x02,
    0x75, 0x03, 0x95, 0x01, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x95, 0x02, 0x75, 0x10, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x81, 0x06,
    0xA1, 0x02, 0x85, 0x12, 0x09, 0x48, 0x95, 0x01, 0x75, 0x02, 0x15, 0x00, 0x25, 0x01, 0x35, 0x01, 0x45, 0x04,
    0xB1, 0x02, 0x35, 0x00, 0x45, 0x00, 0x75, 0x06, 0xB1, 0x01,
    0x85, 0x1A, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xC0,
    0xA1, 0x02, 0x85, 0x12, 0x09, 0x48, 0x75, 0x02, 0x15, 0x00, 0x25, 0x01, 0x35, 0x01, 0x45, 0x04,
    0xB1, 0x02, 0x35, 0x00, 0x45, 0x00, 0x75, 0x04, 0xB1, 0x01,
    0x85, 0x1A, 0x05, 0x0C, 0x95, 0x01, 0x75, 0x08, 0x15, 0x81, 0x25, 0x7F, 0x0A, 0x38, 0x02, 0x81, 0x06, 0xC0,
    0xC0, 0xC0, 0xC0,
};

// A trackball under an Application Pointer collection (no Mouse usage),
// with unsigned 8-bit motion as its descriptor says (Logical 0..255).
static const Bytes kPointerApp = {
    0x05, 0x01, 0x09, 0x01, 0xA1, 0x01,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01, 0x95, 0x02, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x06, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06,
    0xC0,
};

static void checkField(const hid::MouseField& f, uint16_t offset, uint8_t size, bool isSigned, int line) {
    ++g_checks;
    if (f.bitOffset != offset || f.bitSize != size || f.isSigned != isSigned) {
        ++g_failures;
        std::printf("  FAIL: field (line %d): got %u bits at %u%s, want %u at %u%s\n", line, f.bitSize, f.bitOffset,
                    f.isSigned ? " signed" : "", size, offset, isSigned ? " signed" : "");
    }
}
#define FIELD(f, offset, size, isSigned) checkField((f), (offset), (size), (isSigned), __LINE__)

static void testMice() {
    std::printf("-- mice\n");
    hid::MouseLayout l = {};
    hid::ConsumerLayout c = {};

    // Logitech c077: the PC's mouse.
    CHECK(parseM(kLogitechC077, l) == hid::ParseResult::Ok);
    CHECK(!l.usesReportIds);
    CHECK_EQ(l.reportId, 0);
    CHECK_EQ(l.buttonCount, 3);
    FIELD(l.buttons[0], 0, 1, false);
    FIELD(l.buttons[1], 1, 1, false);
    FIELD(l.buttons[2], 2, 1, false);
    CHECK_EQ(l.buttons[3].bitSize, 0);
    FIELD(l.x, 8, 8, true);
    FIELD(l.y, 16, 8, true);
    FIELD(l.wheel, 24, 8, true);
    CHECK_EQ(l.pan.bitSize, 0);
    CHECK_EQ(l.reportBits, 32);
    CHECK(parse(kLogitechC077, c) == hid::ParseResult::NoConsumerKeys);
    {
        hid::MouseReport r = decodeM(l, {0x01, 0x05, 0xFB, 0x01});
        CHECK(r.spoken);
        CHECK_EQ(r.buttons, 1);
        CHECK_EQ(r.x, 5);
        CHECK_EQ(r.y, -5);
        CHECK_EQ(r.wheel, 1);   // a notch away from the user
        r = decodeM(l, {0x00, 0x00, 0x00, 0xFF});
        CHECK_EQ(r.wheel, -1);
        CHECK_EQ(r.x, 0);
        r = decodeM(l, {0xFE, 0x80, 0x7F, 0x81});   // padding bits set: ignored
        CHECK_EQ(r.buttons, 6);
        CHECK_EQ(r.x, -128);
        CHECK_EQ(r.y, 127);
        CHECK_EQ(r.wheel, -127);
        r = decodeM(l, {0x04, 0x01, 0x02});   // a short report: the wheel reads 0
        CHECK_EQ(r.buttons, 4);
        CHECK_EQ(r.y, 2);
        CHECK_EQ(r.wheel, 0);
    }

    // Usage Maximum 3 over 8 elements: the same layout and decoding.
    CHECK(parseM(kButtons3Count8, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.buttonCount, 3);
    FIELD(l.buttons[2], 2, 1, false);
    FIELD(l.x, 8, 8, true);
    FIELD(l.wheel, 24, 8, true);
    CHECK_EQ(decodeM(l, {0xF8, 0, 0, 0x02}).buttons, 0);
    CHECK_EQ(decodeM(l, {0xF8, 0, 0, 0x02}).wheel, 2);

    // QEMU's usb-mouse: what the QEMU checks run.
    CHECK(parseM(kQemuMouse, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.buttonCount, 5);
    FIELD(l.buttons[4], 4, 1, false);
    FIELD(l.x, 8, 8, true);
    FIELD(l.y, 16, 8, true);
    FIELD(l.wheel, 24, 8, true);
    {
        const hid::MouseReport r = decodeM(l, {0x1F, 0x81, 0x7F, 0x02});
        CHECK_EQ(r.buttons, 0x1F);
        CHECK_EQ(r.x, -127);
        CHECK_EQ(r.y, 127);
        CHECK_EQ(r.wheel, 2);
    }

    // QEMU's usb-tablet is absolute: not a mouse here.
    CHECK(parseM(kQemuTablet, l) == hid::ParseResult::NoMouse);

    // Unifying receiver: report 2, 12-bit X/Y, wheel, pan; report 3 holds
    // consumer keys the driver reads from the same interface.
    CHECK(parseM(kUnifying, l) == hid::ParseResult::Ok);
    CHECK(l.usesReportIds);
    CHECK_EQ(l.reportId, 2);
    CHECK_EQ(l.buttonCount, 5);
    FIELD(l.buttons[0], 0, 1, false);
    FIELD(l.buttons[4], 4, 1, false);
    FIELD(l.x, 16, 12, true);
    FIELD(l.y, 28, 12, true);
    FIELD(l.wheel, 40, 8, true);
    FIELD(l.pan, 48, 8, true);
    CHECK_EQ(l.reportBits, 56);
    {
        hid::MouseReport r = decodeM(l, {0x02, 0x03, 0x00, 0xFF, 0x2F, 0x00, 0xFF, 0x01});
        CHECK(r.spoken);
        CHECK_EQ(r.buttons, 3);
        CHECK_EQ(r.x, -1);
        CHECK_EQ(r.y, 2);
        CHECK_EQ(r.wheel, -1);
        CHECK_EQ(r.pan, 1);
        r = decodeM(l, {0x02, 0x10, 0x80, 0x00, 0xF8, 0x7F, 0x00, 0x00});   // button 5 and 16, extremes
        CHECK_EQ(r.buttons, 0x10);   // button 16 is past the five kept
        CHECK_EQ(r.x, -2048);
        CHECK_EQ(r.y, 2047);
        // The other reports are not the mouse's.
        CHECK(!decodeM(l, {0x03, 0xE9, 0x00, 0x00, 0x00}).spoken);
        CHECK(!decodeM(l, {0x04, 0x01}).spoken);
        CHECK(!decodeM(l, {0x02}).spoken);   // an ID with nothing after it
    }
    CHECK(parse(kUnifying, c) == hid::ParseResult::Ok);
    CHECK(hasUsage(c, hid::kUsageVolumeIncrement));
    CHECK(holds(c, {0x03, 0xE9, 0x00, 0x00, 0x00}, hid::kUsageVolumeIncrement));
    CHECK(!decode(c, {0x02, 0x03, 0x00, 0xFF, 0x2F, 0x00, 0xFF, 0x01}).spoken);   // the mouse report

    // Gaming mouse with 16-bit X/Y, no report IDs.
    CHECK(parseM(kGaming16, l) == hid::ParseResult::Ok);
    CHECK(!l.usesReportIds);
    FIELD(l.x, 16, 16, true);
    FIELD(l.y, 32, 16, true);
    FIELD(l.wheel, 48, 8, true);
    FIELD(l.pan, 56, 8, true);
    {
        const hid::MouseReport r = decodeM(l, {0x01, 0x00, 0xD4, 0xFE, 0xE8, 0x03, 0x01, 0xFF});
        CHECK_EQ(r.buttons, 1);
        CHECK_EQ(r.x, -300);
        CHECK_EQ(r.y, 1000);
        CHECK_EQ(r.wheel, 1);
        CHECK_EQ(r.pan, -1);
    }
    CHECK(parse(kGaming16, c) == hid::ParseResult::NoConsumerKeys);   // AC Pan is relative: no key

    // Receiver with the mouse under ID 1, a keyboard and consumer keys too.
    CHECK(parseM(kReceiver16, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.reportId, 1);
    CHECK_EQ(l.buttonCount, 5);
    FIELD(l.x, 8, 16, true);
    FIELD(l.y, 24, 16, true);
    FIELD(l.wheel, 40, 8, true);
    CHECK_EQ(l.reportBits, 48);
    {
        const hid::MouseReport r = decodeM(l, {0x01, 0x02, 0x00, 0x80, 0xFF, 0x7F, 0xFE});
        CHECK(r.spoken);
        CHECK_EQ(r.buttons, 2);
        CHECK_EQ(r.x, -32768);
        CHECK_EQ(r.y, 32767);
        CHECK_EQ(r.wheel, -2);
        CHECK(!decodeM(l, {0x02, 0x00, 0x00, 0x04, 0, 0, 0, 0, 0}).spoken);   // the keyboard's
    }
    CHECK(parse(kReceiver16, c) == hid::ParseResult::Ok);
    CHECK(holds(c, {0x03, 0xE2, 0x00}, hid::kUsageMute));

    // Microsoft with AC Pan in a logical collection.
    CHECK(parseM(kMicrosoftPan, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.reportId, 0x1A);
    CHECK_EQ(l.buttonCount, 5);
    FIELD(l.x, 8, 16, true);
    FIELD(l.y, 24, 16, true);
    FIELD(l.wheel, 40, 8, true);
    FIELD(l.pan, 48, 8, true);
    CHECK_EQ(l.reportBits, 56);
    {
        const hid::MouseReport r = decodeM(l, {0x1A, 0x01, 0x0A, 0x00, 0xF6, 0xFF, 0x03, 0xFD});
        CHECK_EQ(r.buttons, 1);
        CHECK_EQ(r.x, 10);
        CHECK_EQ(r.y, -10);
        CHECK_EQ(r.wheel, 3);
        CHECK_EQ(r.pan, -3);
    }
    CHECK(parse(kMicrosoftPan, c) == hid::ParseResult::NoConsumerKeys);

    // Application Pointer, unsigned motion as written.
    CHECK(parseM(kPointerApp, l) == hid::ParseResult::Ok);
    CHECK_EQ(l.buttonCount, 2);
    FIELD(l.x, 8, 8, false);
    FIELD(l.y, 16, 8, false);
    CHECK_EQ(l.wheel.bitSize, 0);
    CHECK_EQ(decodeM(l, {0x00, 0xFF, 0x01}).x, 255);

    // Not mice: keyboards, consumer interfaces.
    for (const Bytes* d : {&kQemuKeyboard, &kBitfield, &kArray16, &kCombined, &kHeadset}) {
        CHECK(parseM(*d, l) == hid::ParseResult::NoMouse);
    }

    // The boot layout decodes every boot report as the driver always did:
    // buttons byte, X, Y and the wheel as signed bytes.
    {
        const hid::MouseLayout boot = hid::bootMouseLayout();
        std::mt19937 rng(77);
        int wrong = 0;
        for (int i = 0; i < 20000; ++i) {
            Bytes r(3 + rng() % 6);
            for (auto& b : r) b = (uint8_t)rng();
            const hid::MouseReport m = decodeM(boot, r);
            if (!m.spoken || m.buttons != (r[0] & 7) || m.x != (int8_t)r[1] || m.y != (int8_t)r[2] ||
                m.wheel != (r.size() >= 4 ? (int8_t)r[3] : 0) || m.pan != 0) {
                ++wrong;
            }
        }
        CHECK_EQ(wrong, 0);
    }
}

static void testMouseEdges() {
    std::printf("-- mouse edge cases\n");
    hid::MouseLayout l = {};
    // X before the first Report ID item cannot be read once IDs are used.
    CHECK(parseM({0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F,
                  0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0x85, 0x05, 0x09, 0x38, 0x95, 0x01, 0x81, 0x06, 0xC0},
                 l) == hid::ParseResult::NoMouse);
    // Y in another report than X: not usable.
    CHECK(parseM({0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x01, 0x09, 0x30, 0x15, 0x81, 0x25, 0x7F,
                  0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0x85, 0x02, 0x09, 0x31, 0x81, 0x06, 0xC0},
                 l) == hid::ParseResult::NoMouse);
    // X/Y outside a Mouse or Pointer application (a joystick's): no mouse.
    CHECK(parseM({0x05, 0x01, 0x09, 0x04, 0xA1, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F,
                  0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xC0},
                 l) == hid::ParseResult::NoMouse);
    // A mouse application after a vendor one, in the same report (no IDs):
    // the vendor bytes come first.
    CHECK(parseM({0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02, 0xC0,
                  0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F,
                  0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xC0},
                 l) == hid::ParseResult::Ok);
    CHECK_EQ(l.x.bitOffset, 16);   // after the vendor collection's two bytes (same report)
    CHECK_EQ(l.reportBits, 32);
    // 32-bit signed fields; Usage with an explicit 32-bit page.
    CHECK(parseM({0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x17, 0x00, 0x00, 0x00, 0x80, 0x27, 0xFF, 0xFF, 0xFF, 0x7F,
                  0x75, 0x20, 0x95, 0x02, 0x0B, 0x30, 0x00, 0x01, 0x00, 0x0B, 0x31, 0x00, 0x01, 0x00, 0x81, 0x06, 0xC0},
                 l) == hid::ParseResult::Ok);
    FIELD(l.x, 0, 32, true);
    FIELD(l.y, 32, 32, true);
    {
        const hid::MouseReport r = decodeM(l, {0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x80});
        CHECK_EQ(r.x, -1);
        CHECK_EQ(r.y, (int32_t)0x80000000);
    }
    // Usages beyond the five buttons, and Button 0, are not buttons.
    CHECK(parseM({0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x05, 0x09, 0x19, 0x00, 0x29, 0x07, 0x15, 0x00, 0x25, 0x01,
                  0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F,
                  0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xC0},
                 l) == hid::ParseResult::Ok);
    CHECK_EQ(l.buttonCount, 5);
    FIELD(l.buttons[0], 1, 1, false);   // element 0 is Button 0 ("no button")
    FIELD(l.buttons[4], 5, 1, false);
    CHECK_EQ(decodeM(l, {0xC1, 0, 0}).buttons, 0);   // button 0, 6, 7 bits
    // An absolute wheel is no scroll wheel; buttons as an array are skipped.
    CHECK(parseM({0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x03,
                  0x75, 0x08, 0x95, 0x01, 0x81, 0x00, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
                  0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0x95, 0x01, 0x09, 0x38, 0x81, 0x02, 0xC0},
                 l) == hid::ParseResult::Ok);
    CHECK_EQ(l.buttonCount, 0);
    CHECK_EQ(l.wheel.bitSize, 0);
    // Empty and null input.
    CHECK(parseM({}, l) == hid::ParseResult::Malformed);
    CHECK(!decodeM(hid::bootMouseLayout(), {}).spoken);
}

static void testMouseMalformed() {
    std::printf("-- malformed mouse descriptors\n");
    hid::MouseLayout l = {};
    const Bytes bad[] = {
        {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F,
         0x75, 0x08, 0x95, 0x02, 0x81, 0x06},                                   // never closed
        {0xC0, 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0xC0},                       // End Collection first
        {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x00, 0x09, 0x30, 0x09, 0x31, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xC0},   // Report ID 0
        {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x76, 0x01, 0x02, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06, 0xC0},   // Report Size 513
        {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x75, 0x08, 0x96, 0x01, 0x40, 0x09, 0x30, 0x81, 0x06, 0xC0},   // Report Count 16385
        {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x16, 0x01},                       // Logical Minimum cut off
        {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0xB4, 0xC0},                       // Pop without Push
    };
    for (const Bytes& d : bad) {
        l = {};
        CHECK(parseM(d, l) == hid::ParseResult::Malformed);
    }
    // No prefix of a one-collection descriptor short of the whole passes
    // (its collections close at the end), and none reads past its end.
    for (const Bytes* d : {&kLogitechC077, &kQemuMouse, &kGaming16, &kMicrosoftPan}) {
        for (size_t n = 0; n < d->size(); ++n) {
            CHECK(parseM(Bytes(d->begin(), d->begin() + (long)n), l) != hid::ParseResult::Ok);
        }
    }
}

// What every accepted mouse layout must satisfy, so decoding it cannot read
// out of bounds.
static bool saneMouse(const hid::MouseLayout& l) {
    if (l.usesReportIds != (l.reportId != 0)) return false;
    if (l.buttonCount > hid::kMaxMouseButtons || l.reportBits > hid::kMaxReportBits) return false;
    if (!l.x.bitSize || !l.y.bitSize) return false;
    const hid::MouseField* fields[] = {&l.buttons[0], &l.buttons[1], &l.buttons[2], &l.buttons[3], &l.buttons[4],
                                       &l.x, &l.y, &l.wheel, &l.pan};
    for (const hid::MouseField* f : fields) {
        if (f->bitSize > 32) return false;
        if (f->bitSize && (uint32_t)f->bitOffset + f->bitSize > l.reportBits) return false;
    }
    return true;
}

static void testMouseFuzz() {
    std::printf("-- mouse fuzz\n");
    std::mt19937 rng(4242);
    const Bytes* seeds[] = {&kLogitechC077, &kQemuMouse, &kUnifying, &kGaming16, &kReceiver16, &kMicrosoftPan,
                            &kPointerApp, &kQemuTablet};
    int accepted = 0;
    int insane = 0;
    for (int i = 0; i < 200000; ++i) {
        Bytes d;
        if (i % 4 == 0) {
            d.resize(rng() % 96);
            for (auto& b : d) b = (uint8_t)rng();
        } else {
            d = *seeds[rng() % 8];
            const int edits = 1 + (int)(rng() % 4);
            for (int e = 0; e < edits && !d.empty(); ++e) {
                const size_t at = rng() % d.size();
                switch (rng() % 3) {
                case 0: d[at] = (uint8_t)rng(); break;
                case 1: d.erase(d.begin() + (long)at); break;
                default: d.insert(d.begin() + (long)at, (uint8_t)rng()); break;
                }
            }
        }
        hid::MouseLayout l = {};
        if (parseM(d, l) == hid::ParseResult::Ok) {
            ++accepted;
            if (!saneMouse(l)) ++insane;
            uint8_t report[300];
            for (auto& b : report) b = (uint8_t)rng();
            if (l.usesReportIds && rng() % 2) report[0] = l.reportId;
            const size_t len = rng() % sizeof(report);
            const hid::MouseReport r = decodeM(l, Bytes(report, report + len));
            if (r.buttons >> hid::kMaxMouseButtons) ++insane;
        }
        // The consumer parser on the same bytes (the driver runs both on a
        // mouse interface).
        hid::ConsumerLayout c = {};
        parse(d, c);
    }
    std::printf("   %d of 200000 accepted\n", accepted);
    CHECK_EQ(insane, 0);
    CHECK(accepted > 0);
}

static void testKeyCodes() {
    std::printf("-- key codes\n");
    CHECK_EQ(hid::consumerKeyCode(0xE2), (uint16_t)KeyMute);
    CHECK_EQ(hid::consumerKeyCode(0xE9), (uint16_t)KeyVolumeUp);
    CHECK_EQ(hid::consumerKeyCode(0xEA), (uint16_t)KeyVolumeDown);
    for (uint16_t u : {0x00, 0xCD, 0xB5, 0xE0, 0x6F, 0x223}) {
        CHECK_EQ(hid::consumerKeyCode(u), (uint16_t)KeyNone);
    }
    CHECK_EQ((int)KeyMute, 0x7F);
    CHECK_EQ((int)KeyVolumeUp, 0x80);
    CHECK_EQ((int)KeyVolumeDown, 0x81);
}

int main() {
    std::printf("== HID report descriptor fixture tests ==\n");
    testRealWorld();
    testEdges();
    testMalformed();
    testFuzz();
    testKeyCodes();
    testMice();
    testMouseEdges();
    testMouseMalformed();
    testMouseFuzz();

    std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("HID FIXTURE TESTS PASSED\n");
        return 0;
    }
    std::printf("HID FIXTURE TESTS FAILED\n");
    return 1;
}
