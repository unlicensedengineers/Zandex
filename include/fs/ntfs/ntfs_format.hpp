#pragma once

// NTFS on-disk structures and the pure logic that reads them: the boot
// sector, update-sequence fixups, attribute records, data runs, LZNT1, file
// names (UTF-16, $UpCase collation) and reparse points. Nothing here touches
// a device, the heap or the kernel, so the host fixtures
// (tools/ntfs-fixtures) run exactly this code against images and fuzzed
// bytes. Every function bounds-checks what it reads: the volumes are other
// systems' disks and may be damaged.
//
// References: the Linux and ntfs-3g drivers' layout.h, and MS-FSCC for the
// reparse buffers and the LZNT1 format.

#include <stddef.h>
#include <stdint.h>

namespace ntfs {

inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
inline uint64_t rd64(const uint8_t* p) { return static_cast<uint64_t>(rd32(p)) | (static_cast<uint64_t>(rd32(p + 4)) << 32); }

// Attribute types.
constexpr uint32_t kAttrStandardInformation = 0x10;
constexpr uint32_t kAttrAttributeList = 0x20;
constexpr uint32_t kAttrFileName = 0x30;
constexpr uint32_t kAttrVolumeName = 0x60;
constexpr uint32_t kAttrVolumeInformation = 0x70;
constexpr uint32_t kAttrData = 0x80;
constexpr uint32_t kAttrIndexRoot = 0x90;
constexpr uint32_t kAttrIndexAllocation = 0xA0;
constexpr uint32_t kAttrBitmap = 0xB0;
constexpr uint32_t kAttrReparsePoint = 0xC0;
constexpr uint32_t kAttrEnd = 0xFFFFFFFFu;

// Attribute record flags.
constexpr uint16_t kAttrFlagCompressed = 0x0001;
constexpr uint16_t kAttrFlagEncrypted = 0x4000;
constexpr uint16_t kAttrFlagSparse = 0x8000;

// File attributes ($STANDARD_INFORMATION, $FILE_NAME).
constexpr uint32_t kFileReadOnly = 0x0001;
constexpr uint32_t kFileHidden = 0x0002;
constexpr uint32_t kFileSystem = 0x0004;
constexpr uint32_t kFileDirectory = 0x0010;
constexpr uint32_t kFileReparsePoint = 0x0400;
constexpr uint32_t kFileCompressed = 0x0800;
constexpr uint32_t kFileEncrypted = 0x4000;
constexpr uint32_t kFileNameIsDirectory = 0x10000000;   // $FILE_NAME's copy of "has $I30"

// $FILE_NAME namespaces.
constexpr uint8_t kNamePosix = 0;
constexpr uint8_t kNameWin32 = 1;
constexpr uint8_t kNameDos = 2;
constexpr uint8_t kNameWin32AndDos = 3;

// Reparse tags.
constexpr uint32_t kReparseMountPoint = 0xA0000003;   // junction
constexpr uint32_t kReparseSymlink = 0xA000000C;
constexpr uint32_t kReparseDedup = 0x80000013;
constexpr uint32_t kReparseWof = 0x80000017;          // CompactOS / compact.exe

// Not a real tag: a symlink made by ntfs-3g (and Services for Unix), an
// "Interix" file: SYSTEM-attributed, its data "IntxLNK\1" and the target in
// UTF-16LE.
constexpr uint32_t kInterixSymlink = 0x00000001;
constexpr uint32_t kInterixHeader = 8;
constexpr uint32_t kInterixMax = 8 + 2 * 1024;

inline bool isInterixSymlink(const uint8_t* data, uint64_t length) {
    static const uint8_t kMagic[8] = {'I', 'n', 't', 'x', 'L', 'N', 'K', 1};
    if (length <= kInterixHeader || length > kInterixMax || (length & 1)) return false;
    for (int i = 0; i < 8; ++i) {
        if (data[i] != kMagic[i]) return false;
    }
    return true;
}

// Well-known MFT records.
constexpr uint64_t kRecordMft = 0;
constexpr uint64_t kRecordVolume = 3;
constexpr uint64_t kRecordRoot = 5;
constexpr uint64_t kRecordBitmap = 6;
constexpr uint64_t kRecordUpCase = 10;
// Records below this are the metafiles ($MFT ... $Extend) and records kept
// for $MFT's own extensions: never shown, never looked up.
constexpr uint64_t kFirstUserRecord = 24;

constexpr uint64_t kRecordMask = 0x0000FFFFFFFFFFFFull;
inline uint64_t refRecord(uint64_t ref) { return ref & kRecordMask; }
inline uint16_t refSequence(uint64_t ref) { return static_cast<uint16_t>(ref >> 48); }

// 100 ns intervals since 1601 -> Unix seconds (0 before 1970).
inline uint64_t ntfsTimeToUnix(uint64_t t) {
    constexpr uint64_t kEpochDiff = 11644473600ull;
    const uint64_t s = t / 10000000ull;
    return s > kEpochDiff ? s - kEpochDiff : 0;
}

// ---------------------------------------------------------------------------
// Boot sector
// ---------------------------------------------------------------------------

struct BootInfo {
    uint32_t bytesPerSector;
    uint32_t clusterSize;
    uint64_t totalSectors;
    uint64_t totalClusters;
    uint64_t mftLcn;
    uint64_t mftMirrLcn;
    uint32_t mftRecordSize;
    uint32_t indexRecordSize;
    uint64_t serial;
};

// "clusters per record" bytes: positive is clusters, negative is 2^-n bytes.
inline uint64_t recordSizeFrom(int8_t v, uint32_t clusterSize) {
    if (v > 0) return static_cast<uint64_t>(v) * clusterSize;
    if (v < -31 || v == 0) return 0;
    return 1ull << static_cast<unsigned>(-v);
}

inline bool isPowerOfTwo(uint64_t v) { return v && (v & (v - 1)) == 0; }

// Validates an NTFS boot sector (512 bytes) and decodes its geometry.
inline bool parseBootSector(const uint8_t* s, uint64_t deviceBytes, BootInfo* out) {
    static const char kOem[8] = {'N', 'T', 'F', 'S', ' ', ' ', ' ', ' '};
    for (int i = 0; i < 8; ++i) {
        if (s[3 + i] != static_cast<uint8_t>(kOem[i])) return false;
    }
    if (s[510] != 0x55 || s[511] != 0xAA) return false;
    const uint32_t bps = rd16(s + 0x0B);
    if (bps < 256 || bps > 4096 || !isPowerOfTwo(bps)) return false;
    const uint8_t spcByte = s[0x0D];
    uint64_t spc = spcByte;
    if (spcByte > 0x80) {   // Windows 10 writes 2^(256-n) for clusters above 64 KiB
        const unsigned shift = 256u - spcByte;
        if (shift > 20) return false;
        spc = 1ull << shift;
    }
    if (!isPowerOfTwo(spc)) return false;
    const uint64_t cluster = spc * bps;
    if (cluster < 512 || cluster > (2u << 20)) return false;
    BootInfo b {};
    b.bytesPerSector = bps;
    b.clusterSize = static_cast<uint32_t>(cluster);
    b.totalSectors = rd64(s + 0x28);
    b.totalClusters = b.totalSectors / spc;
    b.mftLcn = rd64(s + 0x30);
    b.mftMirrLcn = rd64(s + 0x38);
    const uint64_t rec = recordSizeFrom(static_cast<int8_t>(s[0x40]), b.clusterSize);
    const uint64_t idx = recordSizeFrom(static_cast<int8_t>(s[0x44]), b.clusterSize);
    if (rec < 512 || rec > 65536 || !isPowerOfTwo(rec)) return false;
    if (idx < 512 || idx > 65536 || !isPowerOfTwo(idx)) return false;
    b.mftRecordSize = static_cast<uint32_t>(rec);
    b.indexRecordSize = static_cast<uint32_t>(idx);
    b.serial = rd64(s + 0x48);
    if (b.totalClusters == 0 || b.mftLcn >= b.totalClusters) return false;
    if (deviceBytes && b.totalSectors * bps > deviceBytes + bps) return false;   // larger than its partition
    *out = b;
    return true;
}

// ---------------------------------------------------------------------------
// Multi-sector records (FILE, INDX): update sequence fixups
// ---------------------------------------------------------------------------

// Every 512 bytes of a record end in the update sequence number; the real
// last two bytes are kept in the update sequence array. A sector whose end
// does not hold the number was written partly (a torn record): the record is
// refused. `magic` is "FILE" or "INDX".
inline bool applyFixups(uint8_t* rec, uint32_t size, const char* magic) {
    if (size < 512 || (size % 512) != 0) return false;
    for (int i = 0; i < 4; ++i) {
        if (rec[i] != static_cast<uint8_t>(magic[i])) return false;
    }
    const uint32_t usaOffset = rd16(rec + 4);
    const uint32_t usaCount = rd16(rec + 6);
    if (usaCount != size / 512 + 1) return false;
    if ((usaOffset & 1) || usaOffset < 8 || usaOffset + usaCount * 2 > 512) return false;
    const uint16_t usn = rd16(rec + usaOffset);
    for (uint32_t i = 1; i < usaCount; ++i) {
        uint8_t* end = rec + i * 512 - 2;
        if (rd16(end) != usn) return false;
        end[0] = rec[usaOffset + i * 2];
        end[1] = rec[usaOffset + i * 2 + 1];
    }
    return true;
}

// ---------------------------------------------------------------------------
// FILE records and their attributes
// ---------------------------------------------------------------------------

constexpr uint16_t kRecordInUse = 0x0001;
constexpr uint16_t kRecordIsDirectory = 0x0002;

struct RecordHeader {
    uint16_t sequence;
    uint16_t linkCount;
    uint16_t attrsOffset;
    uint16_t flags;
    uint32_t bytesInUse;
    uint64_t baseRecord;   // 0 for a base record, else the base's reference
};

inline bool parseRecordHeader(const uint8_t* rec, uint32_t size, RecordHeader* out) {
    RecordHeader h {};
    h.sequence = rd16(rec + 0x10);
    h.linkCount = rd16(rec + 0x12);
    h.attrsOffset = rd16(rec + 0x14);
    h.flags = rd16(rec + 0x16);
    h.bytesInUse = rd32(rec + 0x18);
    h.baseRecord = rd64(rec + 0x20);
    if (h.attrsOffset < 0x30 || h.attrsOffset >= size || h.bytesInUse > size || h.bytesInUse < h.attrsOffset) {
        return false;
    }
    *out = h;
    return true;
}

// One attribute record inside a FILE record (already bounds-checked).
struct Attr {
    const uint8_t* p;       // the attribute header
    uint32_t length;
    uint32_t type;
    bool nonResident;
    uint8_t nameLength;     // UTF-16 units
    const uint8_t* name;    // UTF-16LE, nameLength units
    uint16_t flags;
    uint16_t id;
    // Resident
    const uint8_t* value;
    uint32_t valueLength;
    // Non-resident
    uint64_t lowestVcn;
    uint64_t highestVcn;
    const uint8_t* runs;
    uint32_t runsLength;
    uint16_t compressionUnit;   // log2 of clusters per unit, 0 = none
    uint64_t allocatedSize;
    uint64_t dataSize;
    uint64_t initializedSize;
};

// Decodes the attribute at rec+off (length still unknown). False when it is
// the end marker or damaged; *end is set for the end marker.
inline bool parseAttr(const uint8_t* rec, uint32_t limit, uint32_t off, Attr* a, bool* end) {
    *end = false;
    if (off + 8 > limit) return false;
    const uint32_t type = rd32(rec + off);
    if (type == kAttrEnd) {
        *end = true;
        return false;
    }
    const uint32_t len = rd32(rec + off + 4);
    if (len < 0x18 || len > limit - off || (len & 7) != 0) return false;
    const uint8_t* p = rec + off;
    Attr r {};
    r.p = p;
    r.length = len;
    r.type = type;
    r.nonResident = p[8] != 0;
    r.nameLength = p[9];
    const uint32_t nameOff = rd16(p + 10);
    r.flags = rd16(p + 12);
    r.id = rd16(p + 14);
    if (r.nameLength) {
        if (nameOff + r.nameLength * 2u > len) return false;
        r.name = p + nameOff;
    }
    if (!r.nonResident) {
        r.valueLength = rd32(p + 0x10);
        const uint32_t valueOff = rd16(p + 0x14);
        if (valueOff > len || r.valueLength > len - valueOff) return false;
        r.value = p + valueOff;
    } else {
        if (len < 0x40) return false;
        r.lowestVcn = rd64(p + 0x10);
        r.highestVcn = rd64(p + 0x18);
        const uint32_t runsOff = rd16(p + 0x20);
        r.compressionUnit = rd16(p + 0x22);
        r.allocatedSize = rd64(p + 0x28);
        r.dataSize = rd64(p + 0x30);
        r.initializedSize = rd64(p + 0x38);
        if (runsOff < 0x40 || runsOff >= len) return false;
        r.runs = p + runsOff;
        r.runsLength = len - runsOff;
        if (r.compressionUnit > 16) return false;
        if (r.highestVcn + 1 < r.lowestVcn) return false;
        if (r.initializedSize > r.dataSize) r.initializedSize = r.dataSize;
    }
    *a = r;
    return true;
}

// Iterates a record's attributes: fn(const Attr&) returns false to stop.
// Returns false if the record was damaged before its end marker.
template <typename Fn>
inline bool forEachAttr(const uint8_t* rec, uint32_t size, Fn fn) {
    RecordHeader h;
    if (!parseRecordHeader(rec, size, &h)) return false;
    uint32_t off = h.attrsOffset;
    for (int guard = 0; guard < 1024; ++guard) {
        Attr a;
        bool end = false;
        if (!parseAttr(rec, h.bytesInUse, off, &a, &end)) return end;
        if (!fn(a)) return true;
        off += a.length;
    }
    return false;
}

// Whether an attribute's name is `name` (ASCII, e.g. "$I30"; "" = unnamed).
inline bool attrNameIs(const Attr& a, const char* name) {
    uint32_t n = 0;
    while (name[n]) n++;
    if (a.nameLength != n) return false;
    for (uint32_t i = 0; i < n; ++i) {
        if (rd16(a.name + i * 2) != static_cast<uint8_t>(name[i])) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Data runs
// ---------------------------------------------------------------------------

struct Run {
    uint64_t vcn;
    int64_t lcn;        // -1: sparse (reads as zeros)
    uint64_t length;    // clusters
};

constexpr int64_t kSparseLcn = -1;

// Decodes a mapping pairs array, starting at `startVcn`. fn(const Run&)
// returns false to stop (out of room). Returns the VCN after the last run,
// or 0 with *ok = false when the array is damaged (a length of 0, a field
// past the attribute, an LCN outside the volume).
template <typename Fn>
inline uint64_t decodeRuns(const uint8_t* p, uint32_t len, uint64_t startVcn, uint64_t totalClusters, bool* ok, Fn fn) {
    *ok = false;
    uint64_t vcn = startVcn;
    int64_t lcn = 0;
    uint32_t i = 0;
    while (i < len) {
        const uint8_t header = p[i++];
        if (header == 0) {
            *ok = true;
            return vcn;
        }
        const uint32_t lenBytes = header & 0x0F;
        const uint32_t offBytes = header >> 4;
        if (lenBytes == 0 || lenBytes > 8 || offBytes > 8 || i + lenBytes + offBytes > len) return 0;
        uint64_t length = 0;
        for (uint32_t b = 0; b < lenBytes; ++b) length |= static_cast<uint64_t>(p[i + b]) << (8 * b);
        i += lenBytes;
        if (length == 0 || length > (1ull << 48)) return 0;
        Run run {vcn, kSparseLcn, length};
        if (offBytes) {
            uint64_t delta = 0;
            for (uint32_t b = 0; b < offBytes; ++b) delta |= static_cast<uint64_t>(p[i + b]) << (8 * b);
            if (offBytes < 8 && (p[i + offBytes - 1] & 0x80)) delta |= ~0ull << (8 * offBytes);   // sign-extend
            i += offBytes;
            lcn += static_cast<int64_t>(delta);
            if (lcn < 0 || static_cast<uint64_t>(lcn) >= totalClusters ||
                length > totalClusters - static_cast<uint64_t>(lcn)) {
                return 0;
            }
            run.lcn = lcn;
        }
        if (!fn(run)) {
            *ok = true;
            return vcn + length;
        }
        vcn += length;
    }
    return 0;   // no terminator inside the attribute
}

// ---------------------------------------------------------------------------
// LZNT1 (compressed attributes: each compression unit holds 4 KiB chunks)
// ---------------------------------------------------------------------------

// Decompresses `in` into `out` (outLen bytes, normally one compression unit).
// Returns the bytes produced (the rest of out is zero-filled by the caller's
// choice: this fills each chunk up to 4096 bytes, as Windows does for a
// chunk that ended early). -1 when the data is damaged.
inline int64_t lznt1Decompress(const uint8_t* in, size_t inLen, uint8_t* out, size_t outLen) {
    size_t ip = 0;
    size_t op = 0;
    while (ip + 2 <= inLen && op < outLen) {
        const uint16_t header = rd16(in + ip);
        if (header == 0) break;   // the end of the compressed data
        const size_t chunkLen = (header & 0x0FFF) + 1u;
        ip += 2;
        if (chunkLen > inLen - ip) return -1;
        const size_t chunkEnd = ip + chunkLen;
        const size_t outStart = op;
        size_t outEnd = op + 4096;
        if (outEnd > outLen) outEnd = outLen;
        if ((header & 0x8000) == 0) {
            // Stored as is: 4096 bytes (fewer at the end of the data).
            size_t n = chunkLen;
            if (n > outEnd - op) n = outEnd - op;
            for (size_t k = 0; k < n; ++k) out[op + k] = in[ip + k];
            op += n;
        } else {
            while (ip < chunkEnd && op < outEnd) {
                const uint8_t flags = in[ip++];
                for (int bit = 0; bit < 8 && ip < chunkEnd && op < outEnd; ++bit) {
                    if ((flags & (1u << bit)) == 0) {
                        out[op++] = in[ip++];
                        continue;
                    }
                    if (ip + 2 > chunkEnd) return -1;
                    const uint16_t token = rd16(in + ip);
                    ip += 2;
                    // The split between offset and length bits grows with
                    // the position in the chunk: 12 bits of length at the
                    // start, down to 4 at its end.
                    const size_t pos = op - outStart;
                    if (pos == 0) return -1;
                    unsigned lg = 0;
                    for (size_t v = pos - 1; v >= 0x10; v >>= 1) lg++;
                    const size_t length = (token & (0x0FFFu >> lg)) + 3u;
                    const size_t back = (static_cast<size_t>(token) >> (12 - lg)) + 1u;
                    if (back > pos) return -1;
                    for (size_t k = 0; k < length && op < outEnd; ++k, ++op) out[op] = out[op - back];
                }
            }
        }
        // Each chunk stands for 4096 bytes; what it did not produce is
        // zeros (the next chunk starts at the next 4 KiB).
        while (op < outEnd) out[op++] = 0;
        ip = chunkEnd;
    }
    return static_cast<int64_t>(op);
}

// ---------------------------------------------------------------------------
// XPRESS Huffman (MS-XCA 2.2): WOF's XPRESS4K/8K/16K chunks
// ---------------------------------------------------------------------------

// Decompresses one chunk (at most 64 KiB of output, so one Huffman table:
// 512 4-bit code lengths, then a bit stream read 16 bits at a time). Fills
// exactly outLen bytes; -1 when the data is damaged or ends early.
inline int64_t xpressHuffmanDecompress(const uint8_t* in, size_t inLen, uint8_t* out, size_t outLen) {
    if (inLen < 256 + 4 || outLen > 65536) return -1;
    uint8_t lengths[512];
    uint16_t count[16] = {};
    for (int i = 0; i < 256; ++i) {
        lengths[i * 2] = in[i] & 0x0F;
        lengths[i * 2 + 1] = in[i] >> 4;
    }
    for (int s = 0; s < 512; ++s) count[lengths[s]]++;
    count[0] = 0;
    // Canonical codes: by length, then by symbol (as deflate's). An
    // over-subscribed set of lengths is damage.
    uint32_t first[16] = {};
    uint16_t offset[16] = {};
    uint16_t sorted[512];
    int64_t room = 1;
    uint32_t code = 0;
    uint16_t at = 0;
    for (int len = 1; len <= 15; ++len) {
        room = room * 2 - count[len];
        if (room < 0) return -1;
        code = (code + count[len - 1]) << 1;
        first[len] = code;
        offset[len] = at;
        at = static_cast<uint16_t>(at + count[len]);
    }
    {
        uint16_t fill[16];
        for (int len = 0; len < 16; ++len) fill[len] = offset[len];
        for (int s = 0; s < 512; ++s) {
            if (lengths[s]) sorted[fill[lengths[s]]++] = static_cast<uint16_t>(s);
        }
    }
    size_t ip = 256;
    uint32_t bits = (static_cast<uint32_t>(rd16(in + ip)) << 16) | rd16(in + ip + 2);
    ip += 4;
    int extra = 16;
    // Past the end the stream reads as zeros for a word or two (the
    // compressor's last bits sit in a word it may not have written); more
    // than that is a cut chunk.
    int overrun = 0;
    auto refill = [&]() -> bool {
        if (extra < 0) {
            if (ip + 2 <= inLen) {
                bits |= static_cast<uint32_t>(rd16(in + ip)) << (-extra);
                ip += 2;
            } else if (++overrun > 2) {
                return false;
            }
            extra += 16;
        }
        return true;
    };
    size_t op = 0;
    while (op < outLen) {
        // Decode one symbol from the top bits.
        int symbol = -1, len = 0;
        uint32_t c = 0;
        for (len = 1; len <= 15; ++len) {
            c = (c << 1) | ((bits >> (32 - len)) & 1);
            if (count[len] && c - first[len] < count[len]) {
                symbol = sorted[offset[len] + (c - first[len])];
                break;
            }
        }
        if (symbol < 0) return -1;
        bits <<= len;
        extra -= len;
        if (!refill()) return -1;
        if (symbol < 256) {
            out[op++] = static_cast<uint8_t>(symbol);
            continue;
        }
        size_t matchLength = symbol & 15;
        const unsigned offsetBits = (symbol >> 4) & 15;
        if (matchLength == 15) {
            if (ip >= inLen) return -1;
            matchLength = in[ip++];
            if (matchLength == 255) {
                if (ip + 2 > inLen) return -1;
                matchLength = rd16(in + ip);
                ip += 2;
                if (matchLength < 15) return -1;
                matchLength -= 15;
            }
            matchLength += 15;
        }
        matchLength += 3;
        size_t matchOffset = 1u << offsetBits;
        if (offsetBits) {
            matchOffset += bits >> (32 - offsetBits);
            bits <<= offsetBits;
            extra -= static_cast<int>(offsetBits);
            if (!refill()) return -1;
        }
        if (matchOffset > op) return -1;
        for (size_t k = 0; k < matchLength && op < outLen; ++k, ++op) out[op] = out[op - matchOffset];
    }
    return static_cast<int64_t>(op);
}

// WOF's reparse buffer: provider 2 (a file's own compressed stream) and the
// algorithm (0 XPRESS4K, 1 LZX, 2 XPRESS8K, 3 XPRESS16K). The chunk size, or
// 0 when this driver cannot read it (LZX, a WIM-backed file).
inline uint32_t wofChunkSize(const uint8_t* r, uint32_t len) {
    if (len < 8 + 16 || rd32(r) != kReparseWof) return 0;
    const uint8_t* d = r + 8;
    if (rd32(d) != 1 || rd32(d + 4) != 2 || rd32(d + 8) != 1) return 0;
    switch (rd32(d + 12)) {
    case 0: return 4096;
    case 2: return 8192;
    case 3: return 16384;
    default: return 0;
    }
}

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------

// UTF-16LE (n units) -> UTF-8, NUL-terminated. A lone surrogate becomes
// U+FFFD. False when it does not fit in `size` bytes (with the NUL).
inline bool utf16ToUtf8(const uint8_t* s, uint32_t n, char* out, size_t size) {
    size_t o = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t cp = rd16(s + i * 2);
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n) {
            const uint32_t lo = rd16(s + (i + 1) * 2);
            if (lo >= 0xDC00 && lo < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            } else {
                cp = 0xFFFD;
            }
        } else if (cp >= 0xD800 && cp < 0xE000) {
            cp = 0xFFFD;
        }
        uint8_t b[4];
        size_t k = 0;
        if (cp < 0x80) {
            b[k++] = static_cast<uint8_t>(cp);
        } else if (cp < 0x800) {
            b[k++] = static_cast<uint8_t>(0xC0 | (cp >> 6));
            b[k++] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            b[k++] = static_cast<uint8_t>(0xE0 | (cp >> 12));
            b[k++] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
            b[k++] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
        } else {
            b[k++] = static_cast<uint8_t>(0xF0 | (cp >> 18));
            b[k++] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F));
            b[k++] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
            b[k++] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
        }
        if (o + k + 1 > size) return false;
        for (size_t j = 0; j < k; ++j) out[o++] = static_cast<char>(b[j]);
    }
    if (o + 1 > size) return false;
    out[o] = '\0';
    return true;
}

// UTF-8 -> UTF-16 units (host order). Returns the count, or -1 for invalid
// UTF-8 (overlong forms, surrogates, past U+10FFFF) or more than `max` units.
inline int utf8ToUtf16(const char* s, uint16_t* out, int max) {
    int n = 0;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(s);
    while (*p) {
        uint32_t cp;
        int extra;
        if (*p < 0x80) { cp = *p; extra = 0; }
        else if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; extra = 1; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; extra = 2; }
        else if ((*p & 0xF8) == 0xF0) { cp = *p & 0x07; extra = 3; }
        else return -1;
        ++p;
        for (int k = 0; k < extra; ++k, ++p) {
            if ((*p & 0xC0) != 0x80) return -1;
            cp = (cp << 6) | (*p & 0x3F);
        }
        static const uint32_t kMin[4] = {0, 0x80, 0x800, 0x10000};
        if (cp < kMin[extra] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return -1;
        if (cp >= 0x10000) {
            if (n + 2 > max) return -1;
            cp -= 0x10000;
            out[n++] = static_cast<uint16_t>(0xD800 + (cp >> 10));
            out[n++] = static_cast<uint16_t>(0xDC00 + (cp & 0x3FF));
        } else {
            if (n + 1 > max) return -1;
            out[n++] = static_cast<uint16_t>(cp);
        }
    }
    return n;
}

// The order of a directory index (COLLATION_FILE_NAME): unit by unit after
// $UpCase, then the shorter name first. `upcase` has 65536 entries, or is
// null (ASCII only: a volume whose $UpCase could not be read).
inline uint16_t upcaseUnit(const uint16_t* upcase, uint16_t c) {
    if (upcase) return upcase[c];
    return (c >= 'a' && c <= 'z') ? static_cast<uint16_t>(c - 32) : c;
}

// a: host-order units; b: UTF-16LE bytes from the disk.
inline int collateNames(const uint16_t* upcase, const uint16_t* a, uint32_t an, const uint8_t* b, uint32_t bn) {
    const uint32_t n = an < bn ? an : bn;
    for (uint32_t i = 0; i < n; ++i) {
        const uint16_t x = upcaseUnit(upcase, a[i]);
        const uint16_t y = upcaseUnit(upcase, rd16(b + i * 2));
        if (x != y) return x < y ? -1 : 1;
    }
    if (an != bn) return an < bn ? -1 : 1;
    return 0;
}

inline bool namesEqualExact(const uint16_t* a, uint32_t an, const uint8_t* b, uint32_t bn) {
    if (an != bn) return false;
    for (uint32_t i = 0; i < an; ++i) {
        if (a[i] != rd16(b + i * 2)) return false;
    }
    return true;
}

// $FILE_NAME (an attribute value or an index key).
struct FileName {
    uint64_t parent;
    uint64_t ctime;
    uint64_t mtime;
    uint64_t atime;
    uint64_t dataSize;
    uint32_t flags;
    uint32_t reparseTag;    // when flags has kFileReparsePoint
    uint8_t length;         // UTF-16 units
    uint8_t nameSpace;
    const uint8_t* name;    // UTF-16LE
};

inline bool parseFileName(const uint8_t* v, uint32_t len, FileName* out) {
    if (len < 0x42) return false;
    FileName f {};
    f.parent = rd64(v);
    f.ctime = rd64(v + 0x08);
    f.mtime = rd64(v + 0x10);
    f.atime = rd64(v + 0x20);
    f.dataSize = rd64(v + 0x30);
    f.flags = rd32(v + 0x38);
    f.reparseTag = rd32(v + 0x3C);
    f.length = v[0x40];
    f.nameSpace = v[0x41];
    if (0x42u + f.length * 2u > len || f.length == 0) return false;
    f.name = v + 0x42;
    *out = f;
    return true;
}

// ---------------------------------------------------------------------------
// Directory index nodes ($INDEX_ROOT's node and INDX blocks)
// ---------------------------------------------------------------------------

constexpr uint16_t kEntrySubnode = 0x0001;
constexpr uint16_t kEntryLast = 0x0002;
constexpr uint8_t kNodeHasChildren = 0x01;

struct IndexEntry {
    uint64_t fileRef;
    uint16_t flags;
    const uint8_t* key;     // the $FILE_NAME value (not for the last entry)
    uint32_t keyLength;
    uint64_t subnodeVcn;    // when flags has kEntrySubnode
};

// Iterates the entries of the index node whose header (16 bytes: entries
// offset, index length, allocated size, flags) starts at node[0], with
// `avail` bytes from there. fn(const IndexEntry&) returns false to stop.
// Returns false when the node is damaged.
template <typename Fn>
inline bool forEachIndexEntry(const uint8_t* node, uint32_t avail, Fn fn) {
    if (avail < 16) return false;
    const uint32_t first = rd32(node);
    uint32_t end = rd32(node + 4);
    if (end > avail) return false;
    if (first < 16 || first >= end) return false;
    uint32_t off = first;
    for (uint32_t guard = 0; guard < 65536; ++guard) {
        if (off + 16 > end) return false;
        const uint8_t* e = node + off;
        IndexEntry entry {};
        entry.fileRef = rd64(e);
        const uint32_t length = rd16(e + 8);
        entry.keyLength = rd16(e + 10);
        entry.flags = rd16(e + 12);
        if (length < 16 || length > end - off || (length & 7) != 0) return false;
        if (entry.flags & kEntrySubnode) {
            if (length < 24) return false;
            entry.subnodeVcn = rd64(e + length - 8);
        }
        if (!(entry.flags & kEntryLast)) {
            const uint32_t keyRoom = length - 16 - ((entry.flags & kEntrySubnode) ? 8 : 0);
            if (entry.keyLength < 0x42 || entry.keyLength > keyRoom) return false;
            entry.key = e + 16;
        } else {
            entry.keyLength = 0;
        }
        if (!fn(entry)) return true;
        if (entry.flags & kEntryLast) return true;
        off += length;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Reparse points
// ---------------------------------------------------------------------------

// How a symlink or junction reads as a link target. Relative symlinks become
// a POSIX relative path ('\' -> '/'), followed within the volume. Absolute
// ones (C:\..., \??\..., UNC, volume GUIDs) name places this system cannot
// map, so their Windows path is shown as is: it never resolves (no name on
// the volume holds '\'), and nothing outside the volume is ever reached.
// Returns the length written, or -1 when the buffer is not a symlink or
// junction or is damaged.
inline int64_t reparseTarget(const uint8_t* r, uint32_t len, char* out, size_t size) {
    if (len < 8 || size == 0) return -1;
    const uint32_t tag = rd32(r);
    const uint32_t dataLength = rd16(r + 4);
    if (8u + dataLength > len) return -1;
    const uint8_t* d = r + 8;
    uint32_t substOff, substLen, printOff, printLen;
    bool relative = false;
    const uint8_t* path;
    uint32_t pathBytes;
    if (tag == kReparseSymlink) {
        if (dataLength < 12) return -1;
        substOff = rd16(d);
        substLen = rd16(d + 2);
        printOff = rd16(d + 4);
        printLen = rd16(d + 6);
        relative = (rd32(d + 8) & 1) != 0;
        path = d + 12;
        pathBytes = dataLength - 12;
    } else if (tag == kReparseMountPoint) {
        if (dataLength < 8) return -1;
        substOff = rd16(d);
        substLen = rd16(d + 2);
        printOff = rd16(d + 4);
        printLen = rd16(d + 6);
        path = d + 8;
        pathBytes = dataLength - 8;
    } else {
        return -1;
    }
    // The print name is what Windows shows; the substitute name when there
    // is none ("\??\" stripped).
    uint32_t off = printOff, bytes = printLen;
    if (bytes == 0) {
        off = substOff;
        bytes = substLen;
    }
    if ((off & 1) || (bytes & 1) || off > pathBytes || bytes > pathBytes - off || bytes == 0) return -1;
    const uint8_t* name = path + off;
    uint32_t units = bytes / 2;
    if (units >= 4 && rd16(name) == '\\' && rd16(name + 2) == '?' && rd16(name + 4) == '?' && rd16(name + 6) == '\\') {
        name += 8;
        units -= 4;
    }
    if (!utf16ToUtf8(name, units, out, size)) return -1;
    if (relative && out[0] != '\\') {
        for (size_t i = 0; out[i]; ++i) {
            if (out[i] == '\\') out[i] = '/';
        }
    }
    size_t n = 0;
    while (out[n]) n++;
    return n ? static_cast<int64_t>(n) : -1;
}

}  // namespace ntfs
