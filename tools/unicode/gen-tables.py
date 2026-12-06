#!/usr/bin/env python3
"""The Unicode tables InstantOS keeps in three places, from Python's own copy
of the Unicode Character Database (unicodedata), so all three agree:

  --mlibc DIR   the mlibc source tree: the built-in locale's character classes
                and case maps (options/internal/generic/c-locale-defaults.cpp,
                the sizes in options/internal/include/mlibc/locale.hpp) cover
                every character instead of ASCII, and wcwidth's two tables
                (options/posix/generic/wchar.cpp) are brought up to date.
                tools/mlibc/instantos-unicode.patch is `git diff` of the three
                files afterwards.
  --width FILE  how many cells of a grid a character takes (0, 1 or 2), as a
                C++ fragment: the terminal's emulator (terminal/src/
                vt_width.inc) and the UI library (ilibcxx src/ui/
                unicode_width.inc) include it. May be given more than once.

The classes follow glibc's rules for a UTF-8 locale: upper and lower are the
characters with a case mapping, alpha the letters (with letter numbers, the
digits beyond ASCII and spacing vowel signs), digit and xdigit ASCII only,
space the separators that may break a line, print everything assigned that is
not a control, punct what is printed and neither a letter nor a digit. The
tables have glibc's three-level layout, which mlibc reads (charset.cpp), with
equal blocks kept once.
"""
import argparse
import re
import sys
import unicodedata

LAST = 0x10FFFF


def chars():
    for c in range(LAST + 1):
        if not 0xD800 <= c <= 0xDFFF:
            yield c


def to_upper(c):
    u = chr(c).upper()
    return ord(u) if len(u) == 1 else c


def to_lower(c):
    if c == 0x130:   # its full mapping is two characters; the simple one is i
        return 0x69
    low = chr(c).lower()
    return ord(low) if len(low) == 1 else c


def classes():
    """{name: set of code points} for the twelve classes."""
    sets = {name: set() for name in
            ("upper", "lower", "alpha", "digit", "xdigit", "space", "print", "graph", "blank", "cntrl", "punct", "alnum")}
    for c in chars():
        ch = chr(c)
        cat = unicodedata.category(ch)
        no_break = unicodedata.decomposition(ch).startswith("<noBreak>")
        upper = to_lower(c) != c
        lower = to_upper(c) != c or c == 0xDF
        digit = 0x30 <= c <= 0x39
        alpha = upper or lower or cat[0] == "L" or cat in ("Nl", "Mc") or (cat == "Nd" and not digit)
        space = c in (0x20, 0x09, 0x0A, 0x0B, 0x0C, 0x0D) or (cat[0] == "Z" and not no_break)
        printable = cat not in ("Cn", "Cc", "Cs", "Zl", "Zp")
        graph = printable and not space
        if upper:
            sets["upper"].add(c)
        if lower:
            sets["lower"].add(c)
        if alpha:
            sets["alpha"].add(c)
        if digit:
            sets["digit"].add(c)
        if digit or 0x41 <= c <= 0x46 or 0x61 <= c <= 0x66:
            sets["xdigit"].add(c)
        if space:
            sets["space"].add(c)
        if printable:
            sets["print"].add(c)
        if graph:
            sets["graph"].add(c)
        if c == 0x09 or (cat == "Zs" and not no_break):
            sets["blank"].add(c)
        if cat == "Cc" or cat in ("Zl", "Zp"):
            sets["cntrl"].add(c)
        if graph and not alpha and not digit:
            sets["punct"].add(c)
        if alpha or digit:
            sets["alnum"].add(c)
    return sets


def three_level(values, p, q, bits):
    """glibc's three-level table of `values` ({code point: word}; for a class,
    words of 32 bits each). Level 3 blocks hold 1 << p words, level 2 blocks
    1 << q offsets; an offset of 0 means all zero. Equal blocks are stored
    once."""
    shift2 = p + (5 if bits else 0)
    shift1 = shift2 + q
    top = max(values) if values else 0
    bound = (top >> shift1) + 1
    l3_blocks = {}   # tuple -> number
    l2_blocks = {}
    l3_list = []
    l2_list = []
    level1 = []
    words = {}
    if bits:
        for c in values:
            words[c >> 5] = words.get(c >> 5, 0) | 1 << (c & 31)
    else:
        words = dict(values)
    for i1 in range(bound):
        level2 = []
        for i2 in range(1 << q):
            base = ((i1 << q) | i2) << p
            block = tuple(words.get(base + k, 0) for k in range(1 << p))
            if not any(block):
                level2.append(None)
                continue
            if block not in l3_blocks:
                l3_blocks[block] = len(l3_list)
                l3_list.append(block)
            level2.append(l3_blocks[block])
        if all(v is None for v in level2):
            level1.append(None)
            continue
        key = tuple(level2)
        if key not in l2_blocks:
            l2_blocks[key] = len(l2_list)
            l2_list.append(key)
        level1.append(l2_blocks[key])
    header = 5
    l2_at = header + bound
    l3_at = l2_at + len(l2_list) * (1 << q)
    out = [shift1, bound, shift2, (1 << q) - 1, (1 << p) - 1]
    out += [0 if v is None else (l2_at + v * (1 << q)) * 4 for v in level1]
    for block in l2_list:
        out += [0 if v is None else (l3_at + v * (1 << p)) * 4 for v in block]
    for block in l3_list:
        out += [w & 0xFFFFFFFF for w in block]
    return out


def lookup_class(table, wc):
    """charset.cpp's wctype_table_lookup, to check what was made."""
    i1 = wc >> table[0]
    if i1 >= table[1]:
        return 0
    l1 = table[5 + i1]
    if not l1:
        return 0
    l2 = table[l1 // 4 + ((wc >> table[2]) & table[3])]
    if not l2:
        return 0
    return table[l2 // 4 + ((wc >> 5) & table[4])] >> (wc & 31) & 1


def lookup_map(table, wc):
    i1 = wc >> table[0]
    if i1 >= table[1]:
        return wc
    l1 = table[5 + i1]
    if not l1:
        return wc
    l2 = table[l1 // 4 + ((wc >> table[2]) & table[3])]
    if not l2:
        return wc
    return (wc + table[l2 // 4 + (wc & table[4])]) & 0xFFFFFFFF


def cpp_array(name, table):
    lines = ["frg::array<uint32_t, %d> %s = {" % (len(table), name)]
    for i in range(0, len(table), 8):
        lines.append("\t" + " ".join("0x%08x," % w for w in table[i:i + 8]))
    lines.append("};")
    return "\n".join(lines)


def intervals(members):
    out = []
    for c in sorted(members):
        if out and out[-1][1] == c - 1:
            out[-1][1] = c
        else:
            out.append([c, c])
    return out


def widths():
    """(zero, wide): the code points of no cell and of two."""
    zero = set()
    wide = set()
    for c in chars():
        ch = chr(c)
        cat = unicodedata.category(ch)
        if (cat in ("Mn", "Me", "Cf") and c != 0xAD) or 0x1160 <= c <= 0x11FF or 0xD7B0 <= c <= 0xD7FF or c in (0x2028, 0x2029):
            zero.add(c)
        elif unicodedata.east_asian_width(ch) in ("W", "F"):
            wide.add(c)
    # Not yet assigned, but wide by the standard's defaults.
    for first, last in ((0x3400, 0x4DBF), (0x4E00, 0x9FFF), (0xF900, 0xFAFF), (0x20000, 0x2FFFD), (0x30000, 0x3FFFD)):
        wide.update(c for c in range(first, last + 1) if c not in zero)
    return zero, wide


CLASS_NAMES = (("Upper", "upper"), ("Lower", "lower"), ("Alpha", "alpha"), ("Digit", "digit"), ("Xdigit", "xdigit"),
               ("Space", "space"), ("Print", "print"), ("Graph", "graph"), ("Blank", "blank"), ("Cntrl", "cntrl"),
               ("Punct", "punct"), ("Alnum", "alnum"))


def replace_between(text, start_pattern, end_pattern, new, what):
    start = re.search(start_pattern, text, re.M)
    if not start:
        sys.exit("cannot find the start of " + what)
    end = re.search(end_pattern, text[start.start():], re.M | re.S)
    if not end:
        sys.exit("cannot find the end of " + what)
    return text[:start.start()] + new + text[start.start() + end.end():]


def write_mlibc(root):
    version = unicodedata.unidata_version
    sets = classes()
    tables = {}
    for cpp, name in CLASS_NAMES:
        table = three_level(sets[name], 4, 7, True)
        for c in list(range(0, 0x3000)) + list(range(0x3000, LAST + 1, 97)):
            if not 0xD800 <= c <= 0xDFFF:
                assert lookup_class(table, c) == (c in sets[name]), (name, hex(c))
        tables["cLocaleClass" + cpp] = table
    for cpp, function in (("ToUpper", to_upper), ("ToLower", to_lower)):
        deltas = {c: (function(c) - c) & 0xFFFFFFFF for c in chars() if function(c) != c}
        table = three_level(deltas, 7, 9, False)
        for c in list(range(0, 0x3000)) + list(range(0x3000, LAST + 1, 97)):
            if not 0xD800 <= c <= 0xDFFF:
                assert lookup_map(table, c) == function(c), (cpp, hex(c))
        tables["cLocaleMap" + cpp] = table

    path = root + "/options/internal/generic/c-locale-defaults.cpp"
    text = open(path, encoding="utf-8", newline="").read().replace("\r\n", "\n")
    order = ["cLocaleClass" + cpp for cpp, _ in CLASS_NAMES] + ["cLocaleMapToUpper", "cLocaleMapToLower"]
    block = ("// The classes and case maps of every character, not of ASCII alone (InstantOS:\n"
             "// the built-in locale reads UTF-8, so iswalpha, iswprint, towupper ... answer\n"
             "// for all of Unicode without a locale file). Made by tools/unicode/gen-tables.py\n"
             "// from Unicode %s; glibc's three-level tables, equal blocks kept once.\n" % version)
    block += "\n\n".join(cpp_array(name, tables[name]) for name in order) + "\n"
    text = replace_between(text, r"^(// The classes and case maps of every character.*?\n)?(//.*\n)*frg::array<uint32_t, \d+> cLocaleClassUpper = \{",
                           r"frg::array<uint32_t, \d+> cLocaleMapToLower = \{.*?\n\};\n", block, "the class tables")
    open(path, "w", encoding="utf-8", newline="\n").write(text)

    path = root + "/options/internal/include/mlibc/locale.hpp"
    text = open(path, encoding="utf-8", newline="").read().replace("\r\n", "\n")
    for name in order:
        text, count = re.subn(r"extern frg::array<uint32_t, \d+> %s;" % name,
                              "extern frg::array<uint32_t, %d> %s;" % (len(tables[name]), name), text)
        if count != 1:
            sys.exit("cannot find the declaration of " + name)
    open(path, "w", encoding="utf-8", newline="\n").write(text)

    zero, wide = widths()
    path = root + "/options/posix/generic/wchar.cpp"
    text = open(path, encoding="utf-8", newline="").read().replace("\r\n", "\n")
    for array, members, title in (("ZERO_WIDTH", zero, "no width"), ("WIDE_EASTASIAN", wide, "two cells")):
        rows = "".join("\t{0x%05x, 0x%05x},\n" % (a, b) for a, b in intervals(members))
        new = ("// Characters of %s, by tools/unicode/gen-tables.py (InstantOS) from Unicode %s.\n"
               "struct width_interval %s[] = {\n%s};\n" % (title, version, array, rows))
        text = replace_between(text, r"^(//.*\n)+struct width_interval %s\[\] = \{" % array, r"\n\};\n", new, array)
    open(path, "w", encoding="utf-8", newline="\n").write(text)
    words = sum(len(t) for t in tables.values())
    print("mlibc: Unicode %s, %d words of class and case tables (%d KiB), %d + %d width ranges"
          % (version, words, words * 4 // 1024, len(intervals(zero)), len(intervals(wide))))


def write_width(path):
    zero, wide = widths()
    # What wcwidth answers 0 for by hand (mlibc's wchar.cpp), so the two agree.
    zero.update([0x034F, *range(0x200B, 0x2010), 0x2028, 0x2029, *range(0x202A, 0x202F), *range(0x2060, 0x2064)])
    wide -= zero
    out = ["// Made by tools/unicode/gen-tables.py from Unicode %s: do not edit.\n" % unicodedata.unidata_version,
           "// The code points that take no cell of a grid, and those that take two\n",
           "// (mlibc's wcwidth has the same tables, so a program and the screen agree).\n"]
    for name, members in (("kZeroWidth", zero), ("kWideWidth", wide)):
        ranges = intervals(members)
        out.append("static constexpr unsigned %s[%d][2] = {\n" % (name, len(ranges)))
        for i in range(0, len(ranges), 4):
            out.append("    " + " ".join("{ 0x%05X, 0x%05X }," % (a, b) for a, b in ranges[i:i + 4]) + "\n")
        out.append("};\n")
    open(path, "w", encoding="utf-8", newline="\n").write("".join(out))
    print("%s: %d + %d ranges" % (path, len(intervals(zero)), len(intervals(wide))))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--mlibc")
    parser.add_argument("--width", action="append", default=[])
    args = parser.parse_args()
    if not args.mlibc and not args.width:
        parser.error("nothing to make")
    if args.mlibc:
        write_mlibc(args.mlibc)
    for path in args.width:
        write_width(path)


if __name__ == "__main__":
    main()
