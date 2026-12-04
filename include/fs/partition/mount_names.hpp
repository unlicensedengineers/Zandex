#pragma once

// Names for the other partitions' mount points (fs/partition/other_mounts.hpp).
// Pure, so the fixtures can check them (tools/ntfs-fixtures).

#include <stddef.h>
#include <stdint.h>

namespace mountnames {

// /dev-style name of GPT entry `index` (from 1) on disk `disk` (AHCI order
// from 0): "disk1p2", as instant-install and /dev/diskNpM name it.
inline void partitionName(uint32_t disk, uint32_t index, char* out, size_t size) {
    char digits[2][12];
    uint32_t values[2] = {disk, index};
    int lengths[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        uint32_t v = values[k];
        char rev[12];
        int n = 0;
        do {
            rev[n++] = static_cast<char>('0' + v % 10);
            v /= 10;
        } while (v && n < 11);
        for (int i = 0; i < n; ++i) digits[k][i] = rev[n - 1 - i];
        lengths[k] = n;
    }
    size_t o = 0;
    auto put = [&](char c) {
        if (o + 1 < size) out[o++] = c;
    };
    for (const char* s = "disk"; *s; ++s) put(*s);
    for (int i = 0; i < lengths[0]; ++i) put(digits[0][i]);
    put('p');
    for (int i = 0; i < lengths[1]; ++i) put(digits[1][i]);
    if (size) out[o] = '\0';
}

// A volume label as a mount point name: spaces and '/' become '-', control
// characters, '\' and a trailing run of '-' go; UTF-8 is kept. Empty (to use
// the partition's name instead) when nothing is left or it is "." or "..".
inline size_t fromLabel(const char* label, char* out, size_t size) {
    if (!size) return 0;
    size_t o = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(label); *p && o + 1 < size; ++p) {
        unsigned char c = *p;
        if (c < 0x20 || c == 0x7F || c == '\\') continue;
        if (c == ' ' || c == '/') c = '-';
        out[o++] = static_cast<char>(c);
    }
    // Do not end inside a UTF-8 sequence cut by the size limit.
    if (o > 0) {
        size_t start = o - 1;
        while (start > 0 && (static_cast<unsigned char>(out[start]) & 0xC0) == 0x80) start--;
        const unsigned char lead = static_cast<unsigned char>(out[start]);
        const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (o - start < need) o = start;
    }
    while (o > 0 && out[o - 1] == '-') o--;
    out[o] = '\0';
    if ((o == 1 && out[0] == '.') || (o == 2 && out[0] == '.' && out[1] == '.')) {
        o = 0;
        out[0] = '\0';
    }
    return o;
}

// "463.8 GiB" (one decimal from KiB up), for the mount log line.
inline void formatSize(uint64_t bytes, char* out, size_t size) {
    static const char* const kUnits[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    int unit = 0;
    uint64_t div = 1;
    while (unit < 5 && bytes / div >= 1024) {
        div *= 1024;
        unit++;
    }
    // Rounded to the nearest tenth, as Windows shows sizes.
    const uint64_t x10 = unit ? (bytes / div) * 10 + ((bytes % div) * 10 + div / 2) / div : bytes * 10;
    const uint64_t whole = x10 / 10, tenths = x10 % 10;
    char text[40];
    int n = 0;
    char rev[24];
    int r = 0;
    uint64_t v = whole;
    do {
        rev[r++] = static_cast<char>('0' + v % 10);
        v /= 10;
    } while (v);
    while (r) text[n++] = rev[--r];
    if (unit) {
        text[n++] = '.';
        text[n++] = static_cast<char>('0' + tenths);
    }
    text[n++] = ' ';
    for (const char* u = kUnits[unit]; *u; ++u) text[n++] = *u;
    text[n] = '\0';
    size_t i = 0;
    for (; text[i] && i + 1 < size; ++i) out[i] = text[i];
    if (size) out[i] = '\0';
}

}  // namespace mountnames
