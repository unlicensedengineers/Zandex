/* lz4pack: compresses an INITRD for the boot image of the ISO.
 *
 *   lz4pack IN OUT
 *
 * The ISO's boot image holds the INITRD compressed (it is mostly shared
 * libraries, which LZ4 halves); iboot sees the header and unpacks it, which
 * takes well under a second. An installed system's INITRD stays as it is, so
 * a real boot never unpacks anything.
 *
 * The file: a 24-byte header, "IRDLZ4" 01 00, the unpacked size (u64), the
 * chunk size (u32) and 0 (u32), all little-endian; then for each chunk of
 * the input (the last may be shorter) a u32: the stored size, with bit 31 set
 * when the chunk is stored as it is (it would not shrink), then the bytes:
 * one LZ4 block (the LZ4 block format: tokens, literals, 16-bit offsets,
 * matches of 4 or more; the last 5 bytes are literals and no match starts in
 * the last 12). Chunks are independent, so a reader needs no state between
 * them.
 *
 * The compressor finds matches through hash chains over the 64 KiB window
 * with lazy matching (a better match one byte later wins), about what
 * lz4 -9 achieves. Plain C, for the build host. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK (4u << 20)
#define HASH_BITS 17
#define WINDOW 65535
#define MAX_CHAIN 128
#define MIN_MATCH 4
#define LAST_LITERALS 5
#define MATCH_GUARD 12

static uint32_t read32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t hash4(const uint8_t* p) {
    return (read32(p) * 2654435761u) >> (32 - HASH_BITS);
}

static int32_t head[1 << HASH_BITS];
static int32_t* chain;

/* The longest match for position `pos` (its length, 0 if under MIN_MATCH);
 * `*offset` its distance back. */
static int best_match(const uint8_t* src, int pos, int end, int* offset) {
    int best = 0;
    int candidate = head[hash4(src + pos)];
    for (int depth = 0; candidate >= 0 && depth < MAX_CHAIN; ++depth, candidate = chain[candidate]) {
        if (pos - candidate > WINDOW) {
            break;
        }
        if (src[candidate + best] != src[pos + best] || read32(src + candidate) != read32(src + pos)) {
            continue;
        }
        int length = 4;
        while (pos + length < end && src[candidate + length] == src[pos + length]) {
            ++length;
        }
        if (length > best) {
            best = length;
            *offset = pos - candidate;
            if (pos + length >= end) {
                break;
            }
        }
    }
    return best >= MIN_MATCH ? best : 0;
}

static void insert(const uint8_t* src, int pos) {
    const uint32_t h = hash4(src + pos);
    chain[pos] = head[h];
    head[h] = pos;
}

static uint8_t* put_length(uint8_t* out, int length) {
    while (length >= 255) {
        *out++ = 255;
        length -= 255;
    }
    *out++ = (uint8_t)length;
    return out;
}

static uint8_t* put_sequence(uint8_t* out, const uint8_t* literals, int literalCount, int offset, int matchLength) {
    const int matchCode = matchLength ? matchLength - MIN_MATCH : 0;
    uint8_t* token = out++;
    *token = (uint8_t)((literalCount >= 15 ? 15 : literalCount) << 4);
    if (literalCount >= 15) {
        out = put_length(out, literalCount - 15);
    }
    memcpy(out, literals, (size_t)literalCount);
    out += literalCount;
    if (matchLength) {
        *out++ = (uint8_t)(offset & 0xFF);
        *out++ = (uint8_t)(offset >> 8);
        *token |= (uint8_t)(matchCode >= 15 ? 15 : matchCode);
        if (matchCode >= 15) {
            out = put_length(out, matchCode - 15);
        }
    }
    return out;
}

/* One LZ4 block; returns its size. `out` holds at least n + n/255 + 16. */
static size_t compress_block(const uint8_t* src, int n, uint8_t* out) {
    uint8_t* start = out;
    for (int i = 0; i < (1 << HASH_BITS); ++i) {
        head[i] = -1;
    }
    const int matchLimit = n - MATCH_GUARD;   /* no match starts at or past it */
    const int matchEnd = n - LAST_LITERALS;   /* nor reaches past it */
    int anchor = 0;
    int pos = 0;
    while (pos < matchLimit) {
        int offset = 0;
        int length = best_match(src, pos, matchEnd, &offset);
        if (!length) {
            insert(src, pos);
            ++pos;
            continue;
        }
        /* Lazy: a longer match starting one byte later is worth a literal. */
        insert(src, pos);
        while (pos + 1 < matchLimit) {
            int offset2 = 0;
            const int length2 = best_match(src, pos + 1, matchEnd, &offset2);
            if (length2 <= length) {
                break;
            }
            ++pos;
            insert(src, pos);
            length = length2;
            offset = offset2;
        }
        out = put_sequence(out, src + anchor, pos - anchor, offset, length);
        for (int k = pos + 1; k < pos + length && k < matchLimit; ++k) {
            insert(src, k);
        }
        pos += length;
        anchor = pos;
    }
    out = put_sequence(out, src + anchor, n - anchor, 0, 0);
    return (size_t)(out - start);
}

static void put32(FILE* f, uint32_t v) {
    const uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    fwrite(b, 1, 4, f);
}

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: lz4pack IN OUT\n");
        return 2;
    }
    FILE* in = fopen(argv[1], "rb");
    if (!in) {
        perror(argv[1]);
        return 1;
    }
    fseek(in, 0, SEEK_END);
    const long size = ftell(in);
    fseek(in, 0, SEEK_SET);
    uint8_t* data = malloc((size_t)size + 16);
    if (!data || fread(data, 1, (size_t)size, in) != (size_t)size) {
        fprintf(stderr, "lz4pack: cannot read %s\n", argv[1]);
        return 1;
    }
    fclose(in);
    chain = malloc(sizeof(int32_t) * CHUNK);
    uint8_t* block = malloc(CHUNK + CHUNK / 255 + 64);
    FILE* out = fopen(argv[2], "wb");
    if (!chain || !block || !out) {
        fprintf(stderr, "lz4pack: cannot write %s\n", argv[2]);
        return 1;
    }
    fwrite("IRDLZ4\x01\x00", 1, 8, out);
    put32(out, (uint32_t)((uint64_t)size & 0xFFFFFFFFu));
    put32(out, (uint32_t)((uint64_t)size >> 32));
    put32(out, CHUNK);
    put32(out, 0);
    size_t total = 24;
    for (long at = 0; at < size; at += CHUNK) {
        const int n = (int)(size - at < (long)CHUNK ? size - at : (long)CHUNK);
        const size_t packed = n > MATCH_GUARD ? compress_block(data + at, n, block) : (size_t)-1;
        if (packed < (size_t)n) {
            put32(out, (uint32_t)packed);
            fwrite(block, 1, packed, out);
            total += 4 + packed;
        } else {
            put32(out, 0x80000000u | (uint32_t)n);
            fwrite(data + at, 1, (size_t)n, out);
            total += 4 + (size_t)n;
        }
    }
    if (fclose(out) != 0) {
        perror(argv[2]);
        return 1;
    }
    printf("lz4pack: %s %.1f MB -> %.1f MB (%.0f%%)\n", argv[1], size / 1e6, total / 1e6,
           size ? 100.0 * (double)total / (double)size : 0.0);
    return 0;
}
