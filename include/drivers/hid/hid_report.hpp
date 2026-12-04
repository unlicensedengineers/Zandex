#pragma once

#include <stdint.h>
#include <cpu/syscall/syscall.hpp>

// Pure HID report-descriptor logic (no hardware, no state), shared by the USB
// driver and the host fixtures (tools/run-hid-fixtures.sh): where a device's
// Consumer Control reports carry their keys, and which keys a report holds;
// where a mouse's report-protocol report has its buttons, X/Y, wheel and pan
// (parseMouse/decodeMouse, further down).
//
// Keyboards report media keys (Mute, Volume Up/Down, play/pause, ..., and on
// laptops-style keyboards whatever Fn+key gives) on a HID interface of their
// own, or under a report ID of their keyboard interface, on the Consumer
// page (0x0C), in one of two shapes:
//   - variable fields: one bit per usage (Logitech, Microsoft and most
//     keyboards with a fixed set of media keys);
//   - arrays: each element holds the index of a pressed usage, often a 16-bit
//     element over Usage Minimum 0 .. Usage Maximum 0x29C or 0x3FF (Linux's
//     gadget example and many generic keyboards), or over an explicit list of
//     Usage items.
// parseConsumerControl walks the descriptor once and records every consumer
// usage of its Input reports; decodeConsumerControl lists the usages one
// report holds down. Mute, Volume Increment and Volume Decrement reach the
// system as keys (consumerKeyCode); the driver logs the others.
namespace hid {

constexpr uint16_t kPageConsumer = 0x0C;
constexpr uint16_t kUsageMute = 0xE2;
constexpr uint16_t kUsageVolumeIncrement = 0xE9;
constexpr uint16_t kUsageVolumeDecrement = 0xEA;

// The KeyCode a consumer usage reaches the system as (the keyboard page's
// own Mute/Volume Up/Volume Down, which boot keyboards and PS/2 give), or
// KeyNone for usages without one.
inline uint16_t consumerKeyCode(uint16_t usage) {
    switch (usage) {
    case kUsageMute: return KeyMute;
    case kUsageVolumeIncrement: return KeyVolumeUp;
    case kUsageVolumeDecrement: return KeyVolumeDown;
    default: return KeyNone;
    }
}

// Reports never grow beyond this here (a full-speed interrupt endpoint's
// 64-byte packet, with room); fields past it are not used.
constexpr uint32_t kMaxReportBits = 256 * 8;

constexpr uint8_t kMaxConsumerBits = 48;
constexpr uint8_t kMaxConsumerArrays = 4;
constexpr uint8_t kMaxArraySpans = 8;
constexpr uint8_t kMaxPressed = 16;

// A usage range: page << 16 | id at both ends, inclusive.
struct UsageSpan {
    uint32_t first;
    uint32_t last;
};

// One element of a variable field: down while nonzero (a button is 1 bit).
struct ConsumerBit {
    uint8_t reportId;
    uint8_t bitSize;      // 1-32
    uint16_t bitOffset;   // from the start of the payload (after the ID byte)
    uint16_t usage;       // on the Consumer page
};

// An array field: each element holds Logical Minimum + the index of a
// pressed usage in `spans` (all of the field's usages, any page, in order;
// an index past the spans kept, or onto another page, is no consumer key).
struct ConsumerArray {
    uint8_t reportId;
    uint8_t size;         // bits per element, 1-32
    uint8_t count;        // elements, 1-255
    uint8_t spanCount;
    uint16_t bitOffset;
    int32_t logicalMinimum;
    int32_t logicalMaximum;   // no more than an element can hold
    UsageSpan spans[kMaxArraySpans];
};

struct ConsumerLayout {
    bool usesReportIds;   // every report starts with its ID byte
    uint8_t bitCount;
    uint8_t arrayCount;
    ConsumerBit bits[kMaxConsumerBits];
    ConsumerArray arrays[kMaxConsumerArrays];
};

enum class ParseResult : uint8_t {
    Ok,                 // at least one consumer Input field (parseMouse: a mouse report)
    NoConsumerKeys,     // a well-formed descriptor without one
    Malformed,          // rejected: truncated, unbalanced, out of range
    NoMouse,            // parseMouse: a well-formed descriptor without a relative mouse report
};

namespace detail {

struct Globals {
    uint16_t usagePage;
    int32_t logicalMinimum;
    int32_t logicalMaximum;
    uint32_t logicalMaximumRaw;   // as written, for the unsigned reading below
    uint32_t reportSize;
    uint32_t reportCount;
    uint8_t reportId;
};

inline int32_t signExtend(uint32_t value, uint8_t bytes) {
    if (bytes == 1) return static_cast<int8_t>(value);
    if (bytes == 2) return static_cast<int16_t>(value);
    return static_cast<int32_t>(value);
}

// Per report ID, how many bits of its Input report the descriptor has laid
// out so far. Devices use a handful of IDs; one with more than fits here is
// not understood (its later IDs' fields are not recorded).
struct OffsetTable {
    uint8_t ids[16];
    uint32_t bits[16];
    uint8_t used;

    uint32_t* find(uint8_t id) {
        for (uint8_t i = 0; i < used; ++i) {
            if (ids[i] == id) return &bits[i];
        }
        if (used == 16) return nullptr;
        ids[used] = id;
        bits[used] = 0;
        return &bits[used++];
    }
};

// One Input main item, as walkInputItems hands it over: the global state in
// effect, the local usages (in order; 1- and 2-byte ones already on the
// usage page in effect), where the field starts in its report ID's payload,
// the item's data (bit 0 constant, bit 1 variable, bit 2 relative) and the
// usage of the innermost Application collection around it (page << 16 | id,
// 0 outside one; Linux's field->application).
struct InputItem {
    const Globals& globals;
    const UsageSpan* usages;
    uint8_t usageCount;
    bool usageOverflow;   // more usages than were kept
    uint32_t bitOffset;
    uint32_t flags;
    uint32_t application;
};

// Walks a report descriptor and calls onInput(const InputItem&) for each
// Input main item (except those of report IDs past the offset table's room).
// Follows HID 1.11 section 6.2.2: global items (with Push/Pop), local usages
// (16-bit ones take the usage page in effect, 32-bit ones carry their own),
// one bit-offset space per report ID for Input. What Linux's hid-core
// refuses rejects the whole descriptor here too (Malformed), rather than
// guessing where fields are: an item running past the end, End Collection
// without a Collection, collections left open, Push beyond the stack or Pop
// without Push, Report ID 0 or above 255, a Report Size above 256 or a
// Report Count above 12288. What it tolerates is tolerated (reserved items,
// unknown main items, Usage Maximum below Usage Minimum: no usages). Ok
// otherwise; `sawReportId` says whether a Report ID item came.
template <typename OnInput>
inline ParseResult walkInputItems(const uint8_t* descriptor, uint32_t length, bool& sawReportId, OnInput&& onInput) {
    Globals globals = {};
    Globals stack[4] = {};
    uint8_t stackDepth = 0;
    UsageSpan usages[32] = {};
    uint8_t usageCount = 0;
    bool usageOverflow = false;
    bool pendingMinimum = false;
    uint32_t usageMinimum = 0;
    uint32_t collectionDepth = 0;
    // The open Application collections (their depth and usage); one nested
    // deeper than fits here counts as its parent.
    uint32_t applicationDepth[8] = {};
    uint32_t applicationUsage[8] = {};
    uint8_t applicationCount = 0;
    OffsetTable offsets = {};
    sawReportId = false;

    if (!descriptor || length == 0) {
        return ParseResult::Malformed;
    }

    auto addUsages = [&](uint32_t first, uint32_t last) {
        if (usageCount < 32) {
            usages[usageCount++] = {first, last};
        } else {
            usageOverflow = true;   // later usages are not tracked
        }
    };
    auto extend = [&](uint32_t value, uint8_t bytes) -> uint32_t {
        // A 1- or 2-byte usage takes the current page; a 4-byte one names its own.
        return bytes == 4 ? value : (static_cast<uint32_t>(globals.usagePage) << 16) | (value & 0xFFFF);
    };

    uint32_t offset = 0;
    while (offset < length) {
        const uint8_t prefix = descriptor[offset++];
        if (prefix == 0xFE) {   // long item: bDataSize, bLongItemTag, data
            if (offset + 2 > length || offset + 2 + descriptor[offset] > length) {
                return ParseResult::Malformed;
            }
            offset += 2 + descriptor[offset];
            continue;
        }
        const uint8_t bytes = (prefix & 3) == 3 ? 4 : (prefix & 3);
        const uint8_t type = (prefix >> 2) & 3;
        const uint8_t tag = prefix >> 4;
        if (offset + bytes > length) {
            return ParseResult::Malformed;
        }
        uint32_t value = 0;
        for (uint8_t i = 0; i < bytes; ++i) {
            value |= static_cast<uint32_t>(descriptor[offset + i]) << (8 * i);
        }
        offset += bytes;

        if (type == 1) {   // global
            switch (tag) {
            case 0x0: globals.usagePage = static_cast<uint16_t>(value); break;
            case 0x1: globals.logicalMinimum = signExtend(value, bytes); break;
            case 0x2:
                globals.logicalMaximum = signExtend(value, bytes);
                globals.logicalMaximumRaw = value;
                break;
            case 0x7:
                if (value > 256) return ParseResult::Malformed;
                globals.reportSize = value;
                break;
            case 0x8:
                if (value == 0 || value > 0xFF) return ParseResult::Malformed;
                globals.reportId = static_cast<uint8_t>(value);
                sawReportId = true;
                break;
            case 0x9:
                if (value > 12288) return ParseResult::Malformed;
                globals.reportCount = value;
                break;
            case 0xA:
                if (stackDepth == 4) return ParseResult::Malformed;
                stack[stackDepth++] = globals;
                break;
            case 0xB:
                if (stackDepth == 0) return ParseResult::Malformed;
                globals = stack[--stackDepth];
                break;
            default: break;   // physical range, units, reserved
            }
            continue;
        }
        if (type == 2) {   // local
            if (tag == 0x0) {
                const uint32_t usage = extend(value, bytes);
                addUsages(usage, usage);
            } else if (tag == 0x1) {
                usageMinimum = extend(value, bytes);
                pendingMinimum = true;
            } else if (tag == 0x2) {
                // Without a Usage Minimum the range starts at 0 (the local
                // state's default); a range across pages or backwards names
                // nothing.
                const uint32_t usageMaximum = extend(value, bytes);
                const uint32_t first = pendingMinimum ? usageMinimum : (usageMaximum & 0xFFFF0000u);
                if ((usageMaximum >> 16) == (first >> 16) && usageMaximum >= first) {
                    addUsages(first, usageMaximum);
                }
                pendingMinimum = false;
            }
            continue;   // designators, strings, delimiters: not needed
        }
        if (type != 0) {
            continue;   // type 3 is reserved
        }

        // Main items: each ends the local state.
        if (tag == 0xA) {
            ++collectionDepth;
            // An Application collection (data 1) is named by the first usage
            // before it, as Linux takes it.
            if ((value & 0xFF) == 0x01 && applicationCount < 8) {
                applicationDepth[applicationCount] = collectionDepth;
                applicationUsage[applicationCount] = usageCount > 0 ? usages[0].first : 0;
                ++applicationCount;
            }
        } else if (tag == 0xC) {
            if (collectionDepth == 0) return ParseResult::Malformed;
            if (applicationCount > 0 && applicationDepth[applicationCount - 1] == collectionDepth) {
                --applicationCount;
            }
            --collectionDepth;
        } else if (tag == 0x8) {   // Input
            uint32_t* bits = offsets.find(globals.reportId);
            const uint32_t fieldBits = globals.reportSize * globals.reportCount;
            if (bits) {
                const InputItem item = {globals, usages, usageCount, usageOverflow, *bits, value,
                                        applicationCount > 0 ? applicationUsage[applicationCount - 1] : 0};
                onInput(item);
                // Past kMaxReportBits nothing is recorded, so the count only
                // has to stay there (a hostile descriptor could wrap it).
                *bits = *bits + fieldBits > kMaxReportBits ? kMaxReportBits + 1 : *bits + fieldBits;
            }
        }
        // Output and Feature reports have offset spaces of their own; other
        // main tags are reserved. Either way the local state ends here.
        usageCount = 0;
        usageOverflow = false;
        pendingMinimum = false;
    }

    if (collectionDepth != 0) {
        return ParseResult::Malformed;
    }
    return ParseResult::Ok;
}

// Calls f(usage, element) for each element of a variable Input item with the
// usage it reports: element i is the i-th usage, the last one standing for
// any elements beyond the list (HID 1.11 6.2.2.8).
template <typename F>
inline void forEachElementUsage(const InputItem& item, F&& f) {
    const uint32_t count = item.globals.reportCount;
    uint32_t element = 0;
    for (uint8_t u = 0; u < item.usageCount && element < count; ++u) {
        for (uint32_t usage = item.usages[u].first; element < count; ++usage) {
            const bool lastOfAll = u + 1 == item.usageCount && usage == item.usages[u].last && !item.usageOverflow;
            const uint32_t repeat = lastOfAll ? count - element : 1;
            for (uint32_t r = 0; r < repeat; ++r, ++element) {
                f(usage, element);
            }
            if (usage == item.usages[u].last) break;
        }
    }
}

}  // namespace detail

// Finds the consumer usages among the Input fields of a report descriptor
// (walkInputItems has the rules a descriptor must follow). `out` is written
// whatever the result; it means something only with Ok.
inline ParseResult parseConsumerControl(const uint8_t* descriptor, uint32_t length, ConsumerLayout& out) {
    using namespace detail;
    out = {};
    bool sawReportId = false;
    const ParseResult walked = walkInputItems(descriptor, length, sawReportId, [&out](const InputItem& item) {
        const Globals& globals = item.globals;
        const uint32_t fieldBits = globals.reportSize * globals.reportCount;
        const bool constant = (item.flags & 0x01) != 0;
        const bool variable = (item.flags & 0x02) != 0;
        const bool relative = (item.flags & 0x04) != 0;
        if (constant || relative || globals.reportSize < 1 || globals.reportSize > 32 || globals.reportCount == 0 ||
            item.bitOffset + fieldBits > kMaxReportBits) {
            return;
        }
        const uint8_t size = static_cast<uint8_t>(globals.reportSize);
        if (variable) {
            forEachElementUsage(item, [&](uint32_t usage, uint32_t element) {
                if ((usage >> 16) == kPageConsumer && (usage & 0xFFFF) != 0 && out.bitCount < kMaxConsumerBits) {
                    ConsumerBit& b = out.bits[out.bitCount++];
                    b.reportId = globals.reportId;
                    b.bitSize = size;
                    b.bitOffset = static_cast<uint16_t>(item.bitOffset + element * size);
                    b.usage = static_cast<uint16_t>(usage);
                }
            });
            return;
        }
        // A Logical Maximum written as an unsigned byte (0xFF: "255") reads
        // as -1; with a non-negative minimum it is taken unsigned, as Linux
        // does. The range is cut to what an element holds.
        const bool isSigned = globals.logicalMinimum < 0;
        int64_t minimum = globals.logicalMinimum;
        int64_t maximum = globals.logicalMaximum;
        if (!isSigned && maximum < 0) {
            maximum = globals.logicalMaximumRaw;
        }
        const int64_t top = isSigned ? (static_cast<int64_t>(1) << (size - 1)) - 1
                                     : (static_cast<int64_t>(1) << size) - 1;
        if (maximum > top) maximum = top;
        bool consumer = false;
        int64_t index = 0;
        for (uint8_t u = 0; u < item.usageCount && u < kMaxArraySpans; ++u) {
            // Only usages an element can name.
            if ((item.usages[u].first >> 16) == kPageConsumer && minimum + index <= maximum) {
                consumer = true;
            }
            index += static_cast<int64_t>(item.usages[u].last - item.usages[u].first) + 1;
        }
        if (consumer && minimum <= maximum && globals.reportCount <= 255 && out.arrayCount < kMaxConsumerArrays) {
            ConsumerArray& a = out.arrays[out.arrayCount++];
            a.reportId = globals.reportId;
            a.size = size;
            a.count = static_cast<uint8_t>(globals.reportCount);
            a.bitOffset = static_cast<uint16_t>(item.bitOffset);
            a.logicalMinimum = static_cast<int32_t>(minimum);
            a.logicalMaximum = static_cast<int32_t>(maximum);
            a.spanCount = item.usageCount < kMaxArraySpans ? item.usageCount : kMaxArraySpans;
            for (uint8_t u = 0; u < a.spanCount; ++u) {
                a.spans[u] = item.usages[u];
            }
        }
    });
    if (walked != ParseResult::Ok) {
        return walked;
    }
    // With report IDs every report starts with one, so a field laid out
    // before the first Report ID item (ID 0) can never be read: dropped.
    out.usesReportIds = sawReportId;
    if (sawReportId) {
        uint8_t kept = 0;
        for (uint8_t i = 0; i < out.bitCount; ++i) {
            if (out.bits[i].reportId != 0) out.bits[kept++] = out.bits[i];
        }
        out.bitCount = kept;
        kept = 0;
        for (uint8_t i = 0; i < out.arrayCount; ++i) {
            if (out.arrays[i].reportId != 0) out.arrays[kept++] = out.arrays[i];
        }
        out.arrayCount = kept;
    }
    return out.bitCount + out.arrayCount > 0 ? ParseResult::Ok : ParseResult::NoConsumerKeys;
}

// `bitSize` bits (1-32) from `bitOffset` of a little-endian report; bits past
// `lengthBytes` read as zero (a short report is zero-filled, as Linux does).
inline uint32_t readBits(const uint8_t* report, uint32_t lengthBytes, uint32_t bitOffset, uint8_t bitSize) {
    uint32_t value = 0;
    for (uint8_t bit = 0; bit < bitSize && bit < 32; ++bit) {
        const uint32_t source = bitOffset + bit;
        if (source / 8 >= lengthBytes) {
            break;
        }
        if (report[source / 8] & (1u << (source & 7))) {
            value |= 1u << bit;
        }
    }
    return value;
}

// The consumer usage an array element's raw value names, 0 if none.
inline uint16_t arrayUsage(const ConsumerArray& a, uint32_t raw) {
    int64_t v = raw;
    if (a.logicalMinimum < 0 && a.size < 32 && (raw & (1u << (a.size - 1)))) {
        v -= static_cast<int64_t>(1) << a.size;   // sign-extend
    } else if (a.logicalMinimum < 0 && a.size == 32) {
        v = static_cast<int32_t>(raw);
    }
    if (v < a.logicalMinimum || v > a.logicalMaximum) {
        return 0;   // out of range: no key in this element
    }
    int64_t index = v - a.logicalMinimum;
    for (uint8_t u = 0; u < a.spanCount; ++u) {
        const int64_t span = static_cast<int64_t>(a.spans[u].last - a.spans[u].first) + 1;
        if (index < span) {
            const uint32_t usage = a.spans[u].first + static_cast<uint32_t>(index);
            return (usage >> 16) == kPageConsumer ? static_cast<uint16_t>(usage) : 0;
        }
        index -= span;
    }
    return 0;
}

// What one report says: `spoken` when the report ID is one with consumer
// fields (only then may the keys of that report change: another report,
// such as a keyboard's or System Control's, says nothing about them), and
// the consumer usages it holds down, each once.
struct ConsumerPressed {
    bool spoken;
    uint8_t reportId;
    uint8_t count;
    uint16_t usages[kMaxPressed];
};

inline ConsumerPressed decodeConsumerControl(const ConsumerLayout& layout, const uint8_t* report,
                                             uint32_t lengthBytes) {
    ConsumerPressed pressed = {};
    if (!report || lengthBytes == 0) {
        return pressed;
    }
    uint32_t base = 0;
    if (layout.usesReportIds) {
        pressed.reportId = report[0];
        base = 8;
        if (lengthBytes < 2) {
            return pressed;   // an ID with nothing after it
        }
    }
    auto add = [&](uint16_t usage) {
        if (usage == 0) return;
        for (uint8_t i = 0; i < pressed.count; ++i) {
            if (pressed.usages[i] == usage) return;
        }
        if (pressed.count < kMaxPressed) pressed.usages[pressed.count++] = usage;
    };
    for (uint8_t i = 0; i < layout.bitCount; ++i) {
        const ConsumerBit& b = layout.bits[i];
        if (b.reportId != pressed.reportId) continue;
        pressed.spoken = true;
        if (readBits(report, lengthBytes, base + b.bitOffset, b.bitSize) != 0) add(b.usage);
    }
    for (uint8_t i = 0; i < layout.arrayCount; ++i) {
        const ConsumerArray& a = layout.arrays[i];
        if (a.reportId != pressed.reportId) continue;
        pressed.spoken = true;
        for (uint8_t e = 0; e < a.count; ++e) {
            add(arrayUsage(a, readBits(report, lengthBytes, base + a.bitOffset + static_cast<uint32_t>(e) * a.size, a.size)));
        }
    }
    return pressed;
}

// Whether some field of the layout can report `usage` (for the driver's log
// of what an interface has).
inline bool hasUsage(const ConsumerLayout& layout, uint16_t usage) {
    for (uint8_t i = 0; i < layout.bitCount; ++i) {
        if (layout.bits[i].usage == usage) return true;
    }
    const uint32_t want = (static_cast<uint32_t>(kPageConsumer) << 16) | usage;
    for (uint8_t i = 0; i < layout.arrayCount; ++i) {
        const ConsumerArray& a = layout.arrays[i];
        int64_t index = 0;
        for (uint8_t u = 0; u < a.spanCount; ++u) {
            if (want >= a.spans[u].first && want <= a.spans[u].last &&
                a.logicalMinimum + index + (want - a.spans[u].first) <= a.logicalMaximum) {
                return true;
            }
            index += static_cast<int64_t>(a.spans[u].last - a.spans[u].first) + 1;
        }
    }
    return false;
}


// ---------------------------------------------------------------------------
// Mice in report protocol
//
// A boot mouse only has to send buttons, X and Y in its boot-protocol
// reports; real ones (Logitech's c077) leave the wheel out there, which is
// why USB mice run in report protocol, as Linux's usbhid has them (it never
// switches a mouse to boot protocol). parseMouse finds the mouse report in
// the interface's report descriptor: the first relative X of a Generic
// Desktop Mouse or Pointer application collection picks the report (its
// report ID), and that report's Button 1-5, X, Y, Wheel (Generic Desktop
// 0x38) and AC Pan (Consumer 0x238) fields are recorded, each the first
// element that reports it, with its offset, size and sign (signed when
// Logical Minimum is negative, as Linux reads it). X, Y, wheel and pan must
// be relative (an absolute X/Y is a tablet: not a mouse here). Fields under
// other report IDs (a receiver's consumer or vendor reports) are not the
// mouse's; decodeMouse says whether a report is.
// ---------------------------------------------------------------------------

constexpr uint16_t kPageGenericDesktop = 0x01;
constexpr uint16_t kPageButton = 0x09;
constexpr uint32_t kUsagePointer = 0x00010001;
constexpr uint32_t kUsageMouse = 0x00010002;
constexpr uint32_t kUsageX = 0x00010030;
constexpr uint32_t kUsageY = 0x00010031;
constexpr uint32_t kUsageWheel = 0x00010038;
constexpr uint32_t kUsageAcPan = 0x000C0238;
constexpr uint8_t kMaxMouseButtons = 5;

struct MouseField {
    uint16_t bitOffset;   // from the start of the payload (after the ID byte)
    uint8_t bitSize;      // 0: the report has none; else 1-32
    bool isSigned;
};

struct MouseLayout {
    bool usesReportIds;   // every report starts with its ID byte
    uint8_t reportId;     // the mouse report's (0 without report IDs)
    uint8_t buttonCount;  // the highest button found, 0-5
    uint16_t reportBits;  // the mouse report's payload, every Input field of its ID counted
    MouseField buttons[kMaxMouseButtons];   // button n+1, bitSize 0 when absent
    MouseField x;
    MouseField y;
    MouseField wheel;
    MouseField pan;
};

// The boot protocol's report (HID 1.11 appendix B.2): three buttons, X and
// Y as signed bytes, and the wheel byte most boot mice add (a short report
// reads it as 0).
constexpr MouseLayout bootMouseLayout() {
    MouseLayout l = {};
    l.buttonCount = 3;
    l.reportBits = 32;
    for (uint8_t i = 0; i < 3; ++i) {
        l.buttons[i] = {i, 1, false};
    }
    l.x = {8, 8, true};
    l.y = {16, 8, true};
    l.wheel = {24, 8, true};
    return l;
}

// Ok with a mouse report (X and Y found), NoMouse for a well-formed
// descriptor without one, Malformed as walkInputItems rejects. `out` is
// written whatever the result; it means something only with Ok.
inline ParseResult parseMouse(const uint8_t* descriptor, uint32_t length, MouseLayout& out) {
    using namespace detail;
    out = {};
    auto usable = [](const InputItem& item, bool needRelative) {
        const Globals& g = item.globals;
        const bool constant = (item.flags & 0x01) != 0;
        const bool variable = (item.flags & 0x02) != 0;
        const bool relative = (item.flags & 0x04) != 0;
        return !constant && variable && (relative || !needRelative) &&
            (item.application == kUsageMouse || item.application == kUsagePointer) &&
            g.reportSize >= 1 && g.reportSize <= 32 && g.reportCount > 0 &&
            item.bitOffset + g.reportSize * g.reportCount <= kMaxReportBits;
    };

    // Which report: the first relative X, under ID 0 or under a real ID
    // (with report IDs a field before the first Report ID item is unreadable).
    bool sawReportId = false;
    bool xWithoutId = false;
    bool xWithId = false;
    uint8_t idOfX = 0;
    const ParseResult walked = walkInputItems(descriptor, length, sawReportId, [&](const InputItem& item) {
        if (!usable(item, true)) return;
        forEachElementUsage(item, [&](uint32_t usage, uint32_t) {
            if (usage != kUsageX) return;
            if (item.globals.reportId == 0) {
                xWithoutId = true;
            } else if (!xWithId) {
                xWithId = true;
                idOfX = item.globals.reportId;
            }
        });
    });
    if (walked != ParseResult::Ok) {
        return walked;
    }
    if (sawReportId ? !xWithId : !xWithoutId) {
        return ParseResult::NoMouse;
    }
    out.usesReportIds = sawReportId;
    out.reportId = sawReportId ? idOfX : 0;

    // That report's fields.
    uint32_t reportBits = 0;
    walkInputItems(descriptor, length, sawReportId, [&](const InputItem& item) {
        const Globals& g = item.globals;
        if (g.reportId != out.reportId) return;
        const uint32_t end = item.bitOffset + g.reportSize * g.reportCount;
        if (end > reportBits) reportBits = end > kMaxReportBits ? kMaxReportBits : end;
        if (!usable(item, false)) return;
        const bool relative = (item.flags & 0x04) != 0;
        const uint8_t size = static_cast<uint8_t>(g.reportSize);
        const bool isSigned = g.logicalMinimum < 0;
        forEachElementUsage(item, [&](uint32_t usage, uint32_t element) {
            const MouseField field = {static_cast<uint16_t>(item.bitOffset + element * size), size, isSigned};
            MouseField* slot = nullptr;
            if ((usage >> 16) == kPageButton && (usage & 0xFFFF) >= 1 && (usage & 0xFFFF) <= kMaxMouseButtons) {
                const uint8_t index = static_cast<uint8_t>((usage & 0xFFFF) - 1);
                slot = &out.buttons[index];
                if (slot->bitSize == 0 && index + 1 > out.buttonCount) out.buttonCount = static_cast<uint8_t>(index + 1);
            } else if (relative && usage == kUsageX) {
                slot = &out.x;
            } else if (relative && usage == kUsageY) {
                slot = &out.y;
            } else if (relative && usage == kUsageWheel) {
                slot = &out.wheel;
            } else if (relative && usage == kUsageAcPan) {
                slot = &out.pan;
            }
            if (slot && slot->bitSize == 0) {
                *slot = field;   // the first element that reports it
            }
        });
    });
    out.reportBits = static_cast<uint16_t>(reportBits);
    return out.x.bitSize && out.y.bitSize ? ParseResult::Ok : ParseResult::NoMouse;
}

// What one report says: `spoken` when it is the mouse report (its ID
// matches; another report says nothing about the mouse), the buttons held
// (bit n: button n+1) and the motion, the wheel (positive: away from the
// user, as HID and QEMU's usb-mouse have it) and the pan (positive: right).
struct MouseReport {
    bool spoken;
    uint8_t buttons;
    int32_t x;
    int32_t y;
    int32_t wheel;
    int32_t pan;
};

inline int32_t readMouseField(const MouseField& f, const uint8_t* report, uint32_t lengthBytes, uint32_t base) {
    if (f.bitSize == 0 || f.bitSize > 32) {
        return 0;
    }
    const uint32_t raw = readBits(report, lengthBytes, base + f.bitOffset, f.bitSize);
    if (!f.isSigned) {
        return raw > 0x7FFFFFFFu ? 0x7FFFFFFF : static_cast<int32_t>(raw);
    }
    if (f.bitSize < 32 && (raw & (1u << (f.bitSize - 1)))) {
        return static_cast<int32_t>(static_cast<int64_t>(raw) - (static_cast<int64_t>(1) << f.bitSize));
    }
    return static_cast<int32_t>(raw);
}

inline MouseReport decodeMouse(const MouseLayout& layout, const uint8_t* report, uint32_t lengthBytes) {
    MouseReport r = {};
    if (!report || lengthBytes == 0) {
        return r;
    }
    uint32_t base = 0;
    if (layout.usesReportIds) {
        if (report[0] != layout.reportId || lengthBytes < 2) {
            return r;   // another report, or an ID with nothing after it
        }
        base = 8;
    }
    r.spoken = true;
    for (uint8_t i = 0; i < kMaxMouseButtons; ++i) {
        const MouseField& b = layout.buttons[i];
        if (b.bitSize && readBits(report, lengthBytes, base + b.bitOffset, b.bitSize) != 0) {
            r.buttons = static_cast<uint8_t>(r.buttons | (1u << i));
        }
    }
    r.x = readMouseField(layout.x, report, lengthBytes, base);
    r.y = readMouseField(layout.y, report, lengthBytes, base);
    r.wheel = readMouseField(layout.wheel, report, lengthBytes, base);
    r.pan = readMouseField(layout.pan, report, lengthBytes, base);
    return r;
}

}  // namespace hid
