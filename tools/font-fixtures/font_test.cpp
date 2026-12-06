// The UI library's font code (outside/iUserApps/outside/ilibcxx/src/ui/font.cpp)
// on the build machine, under ASan/UBSan: tools/run-font-fixtures.sh builds it
// with the shims of host/ against a folder of the image's fonts.
//
//   font_test check            every check below; "FONT SCORE pass=N fail=M"
//   font_test few              the same with only Inter and JetBrains Mono there
//   font_test hash CODEPOINT   a number that changes with the glyph's bitmap
//   font_test picture OUT.pgm  lines of mixed text, to look at
#include <instantos/paths.h>
#include <ui/graphics.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

int gPass = 0;
int gFail = 0;

void check(bool ok, const char* what) {
    if (ok) {
        ++gPass;
    } else {
        ++gFail;
        std::printf("FAIL: %s\n", what);
    }
}

void check_cp(bool ok, const char* what, std::uint32_t cp, const char* name) {
    if (ok) {
        ++gPass;
    } else {
        ++gFail;
        std::printf("FAIL: %s: U+%04X %s\n", what, static_cast<unsigned>(cp), name);
    }
}

int ink(const ui::Font::Glyph& glyph) {
    int total = 0;
    for (int i = 0; glyph.alpha && i < glyph.width * glyph.height; ++i) {
        total += glyph.alpha[i] > 96;
    }
    return total;
}

std::uint32_t hash_of(const ui::Font::Glyph& glyph) {
    std::uint32_t h = 2166136261u ^ static_cast<std::uint32_t>(glyph.width * 131 + glyph.height);
    for (int i = 0; glyph.alpha && i < glyph.width * glyph.height; ++i) {
        h = (h ^ glyph.alpha[i]) * 16777619u;
    }
    return h;
}

struct Sample {
    std::uint32_t cp;
    const char* name;
};

// Drawn by the two fonts of the UI themselves.
const Sample kOwn[] = {
    { 'A', "A" }, { 0xE9, "e acute" }, { 0x3A9, "Greek Omega" }, { 0x416, "Cyrillic Zhe" },
    { 0x2014, "em dash" }, { 0x2192, "arrow" }, { 0x20AC, "euro" },
};
// Drawn only with the fallback fonts.
const Sample kFallback[] = {
    { 0x2500, "box drawing" },      { 0x2588, "full block" },   { 0x2713, "check mark" },    { 0x2318, "command key" },
    { 0x2600, "sun" },              { 0x2665, "heart" },        { 0x283F, "braille" },       { 0x2200, "for all" },
    { 0x2211, "summation" },        { 0x211D, "double R" },     { 0x1D49C, "script A" },     { 0x4E2D, "CJK middle" },
    { 0x3042, "hiragana a" },       { 0x30AB, "katakana ka" },  { 0xD55C, "hangul han" },    { 0xFF21, "fullwidth A" },
    { 0x1F600, "grinning face" },   { 0x1F680, "rocket" },      { 0x1F4C1, "file folder" },  { 0x531, "Armenian Ayb" },
    { 0x10D0, "Georgian an" },      { 0xE01, "Thai ko kai" },   { 0x1E9E, "capital sharp s" }, { 0x25CF, "black circle" },
    { 0x2B50, "star" },             { 0x20BB7, "CJK extension B" },
};
// In no font of the image.
const Sample kNone[] = {
    { 0x378, "unassigned" }, { 0xF0000, "private use" }, { 0x10FFFF, "last code point" }, { 0x5D0, "Hebrew alef" },
};

void test(bool few) {
    ui::Font inter;
    check(inter.load_em(INSTANTOS_FONTS_DIR "Inter-Regular.ttf", 13.0f), "Inter loads");
    ui::Font mono;
    check(mono.load(INSTANTOS_FONTS_DIR "JetBrainsMono-Regular.ttf", 15), "JetBrains Mono loads");
    ui::Font none;
    check(!none.load_em(INSTANTOS_FONTS_DIR "NoSuchFont.ttf", 13.0f) && !none.valid(), "a missing file is no font");
    check(!none.load_em(INSTANTOS_FONTS_DIR "Noto-OFL.txt", 13.0f), "a text file is no font");
    if (!inter.valid() || !mono.valid()) {
        return;
    }

    check(inter.line_height() >= 14 && inter.line_height() <= 20 && inter.ascent() >= 10, "Inter 13: line metrics");
    check(inter.width("Hello") > 20 && inter.width("Hello") < 45, "width of Hello");
    std::printf("kerning in 1/64 px: AV %d, To %d, Ty %d, LT %d\n", inter.kern64('A', 'V'), inter.kern64('T', 'o'),
                inter.kern64('T', 'y'), inter.kern64('L', 'T'));
    check(inter.width("caf\xC3\xA9") > inter.width("caf") + 4, "UTF-8 is one character, with a width");
    // A second font from the same file shares it and agrees.
    ui::Font again;
    check(again.load_em(INSTANTOS_FONTS_DIR "Inter-Regular.ttf", 13.0f) && again.width("Hello") == inter.width("Hello"),
          "a second font of the same file agrees");

    for (const Sample& s : kOwn) {
        const ui::Font::Glyph& g = inter.glyph_of(s.cp);
        check_cp(inter.has(s.cp) && ink(g) > 3 && inter.advance64(s.cp) > 64, "Inter draws", s.cp, s.name);
    }
    for (const Sample& s : kFallback) {
        const ui::Font::Glyph& g = inter.glyph_of(s.cp);
        const ui::Font::Glyph& m = mono.glyph_of(s.cp);
        if (few) {
            // Without the Noto fonts: JetBrains Mono's glyph or a box, and
            // nothing breaks; nothing draws Chinese or emoji.
            check_cp(inter.has(s.cp) ? ink(g) > 3 : ink(g) > 8, "a glyph or a box without the Noto fonts", s.cp, s.name);
            if (s.cp >= 0x3000) {
                check_cp(!inter.has(s.cp), "no font for it without the Noto fonts", s.cp, s.name);
            }
            continue;
        }
        check_cp(inter.has(s.cp) && ink(g) > 3 && inter.advance64(s.cp) > 64, "a fallback font draws (Inter)", s.cp,
                 s.name);
        check_cp(mono.has(s.cp) && ink(m) > 3, "a fallback font draws (JetBrains Mono)", s.cp, s.name);
        check_cp(g.height <= 26 && g.width <= 26, "at the font's size", s.cp, s.name);
    }
    for (const Sample& s : kNone) {
        const ui::Font::Glyph& g = inter.glyph_of(s.cp);
        check_cp(!inter.has(s.cp) && g.alpha && g.width >= 5 && g.height >= 6 && ink(g) >= 2 * (g.width + g.height) - 4 &&
                     inter.advance64(s.cp) == (g.width + 2) * 64,
                 "a box for what no font has", s.cp, s.name);
    }
    for (std::uint32_t cp : { 0x200Bu, 0x200Du, 0xFE0Fu, 0xFEFFu, 0xADu }) {
        check_cp(inter.advance64(cp) == 0 && inter.glyph_of(cp).alpha == nullptr && !inter.has(cp),
                 "takes no room, draws nothing", cp, "");
    }
    for (std::uint32_t cp : { 0x07u, 0x1Bu, 0x7Fu, 0x85u }) {
        check_cp(inter.glyph_of(cp).alpha == nullptr && inter.advance64(cp) == 6 * 64, "a control character", cp, "");
    }

    // Monospace: every ASCII advance is the same whole number of pixels, and
    // a fallback glyph's is whole too.
    const int cell = mono.advance64('M');
    bool even = cell > 0 && cell % 64 == 0;
    for (std::uint32_t cp = 32; cp < 127; ++cp) {
        even = even && mono.advance64(cp) == cell;
    }
    check(even, "JetBrains Mono: one whole advance for ASCII");
    check(mono.width("abc") == 3 * (cell / 64), "mono width is cells");
    if (!few) {
        check(mono.advance64(0x4E2D) % 64 == 0 && mono.advance64(0x4E2D) > cell, "a CJK glyph is wider than a cell");
        check(inter.advance64(0x4E2D) >= 12 * 64 && inter.advance64(0x4E2D) <= 14 * 64, "a CJK glyph is one em wide");
    }

    // The phases of one glyph differ and are kept; the box has one.
    const ui::Font::Glyph* first = &inter.glyph_at('o', 0);
    check(first == &inter.glyph_at('o', 0) && first != &inter.glyph_at('o', 2), "glyphs are kept, one per phase");
    check(&inter.glyph_at(0x378, 0) == &inter.glyph_at(0x378, 3), "one box for every phase");

    // Many code points: the table grows, earlier answers stay.
    const std::uint32_t before = hash_of(inter.glyph_of(0x2713));
    int drawn = 0;
    int asked = 0;
    for (std::uint32_t cp = 0x100; cp < 0x30000; cp += (cp < 0x3000 ? 1 : 13)) {
        const ui::Font::Glyph& g = inter.glyph_of(cp);
        drawn += inter.has(cp) && g.alpha != nullptr;
        ++asked;
        if (g.alpha && (g.width <= 0 || g.height <= 0 || g.width > 64 || g.height > 64)) {
            check_cp(false, "a sane bitmap", cp, "");
        }
    }
    std::printf("asked %d code points, %d drawn by a font\n", asked, drawn);
    check(few ? drawn > 1500 : drawn > 8000, "most of what was asked has a glyph");
    check(hash_of(inter.glyph_of(0x2713)) == before, "an early glyph is unchanged after thousands more");
    char cut[32];
    const int fitted = inter.fit("\xE4\xB8\xAD\xE6\x96\x87\xE4\xB8\xAD\xE6\x96\x87\xE4\xB8\xAD\xE6\x96\x87", 40, cut, sizeof(cut));
    check(fitted > 0 && fitted <= 40 && std::strlen(cut) % 3 == 2, "fit cuts between characters");

    inter.reset();
    check(!inter.valid() && inter.width("x") == 0, "reset");
    check(inter.load_em(INSTANTOS_FONTS_DIR "Inter-Medium.ttf", 12.0f) && inter.has(0x4E2D) == !few, "loaded again");
}

// A greyscale picture of `lines`, drawn as Canvas::text does.
void picture(const char* path) {
    const char* lines[] = {
        "Inter 13: The quick brown fox \xE2\x80\x94 caf\xC3\xA9, na\xC3\xAFve, \xC5\x81\xC3\xB3\x64\xC5\xBA, \xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC, \xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9",
        "Symbols: \xE2\x9C\x93 \xE2\x9C\x97 \xE2\x86\x92 \xE2\x86\x90 \xE2\x87\x92 \xE2\x8C\x98 \xE2\x8C\xA5 \xE2\x98\x80 \xE2\x99\xA5 \xE2\x98\x85 \xE2\x97\x8F \xE2\x96\xB6 \xE2\xA0\xBF \xE2\x94\x8C\xE2\x94\x80\xE2\x94\x90 \xE2\x96\x88\xE2\x96\x93\xE2\x96\x92\xE2\x96\x91",
        "Maths: \xE2\x88\x80x \xE2\x88\x88 \xE2\x84\x9D, \xE2\x88\x91 x\xC2\xB2 \xE2\x89\xA5 0, \xE2\x88\xAB \xE2\x88\x82 \xE2\x88\x9A \xE2\x88\x9E \xE2\x89\xA0 \xE2\x89\x88 \xC3\x97 \xC3\xB7 \xF0\x9D\x92\x9C",
        "\xE4\xB8\xAD\xE6\x96\x87: \xE4\xBD\xA0\xE5\xA5\xBD\xEF\xBC\x8C\xE4\xB8\x96\xE7\x95\x8C  \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E: \xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF \xE3\x82\xAB\xE3\x82\xBF\xE3\x82\xAB\xE3\x83\x8A  \xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4: \xEC\x95\x88\xEB\x85\x95\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94",
        "Emoji: \xF0\x9F\x98\x80 \xF0\x9F\x9A\x80 \xF0\x9F\x93\x81 \xF0\x9F\x94\x92 \xF0\x9F\x8E\xB5 \xE2\x9D\xA4\xEF\xB8\x8F \xF0\x9F\x91\x8D  \xD4\xB1\xD5\xB5\xD5\xA2  \xE1\x83\xA5\xE1\x83\x90\xE1\x83\xA0\xE1\x83\x97\xE1\x83\xA3\xE1\x83\x9A\xE1\x83\x98  \xE0\xB8\xA0\xE0\xB8\xB2\xE0\xB8\xA9\xE0\xB8\xB2\xE0\xB9\x84\xE0\xB8\x97\xE0\xB8\xA2",
        "No font: \xCD\xB8 \xEE\x80\x80 \xD7\x90 (boxes)   zero width: a\xE2\x80\x8B" "b   e\xCC\x81 (combining)",
    };
    const int count = static_cast<int>(sizeof(lines) / sizeof(lines[0]));
    ui::Font inter;
    ui::Font mono;
    if (!inter.load_em(INSTANTOS_FONTS_DIR "Inter-Regular.ttf", 13.0f) ||
        !mono.load(INSTANTOS_FONTS_DIR "JetBrainsMono-Regular.ttf", 15)) {
        return;
    }
    const int width = 760;
    const int rowHeight = 26;
    const int height = rowHeight * count * 2 + 12;
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height, 255);
    for (int row = 0; row < count * 2; ++row) {
        const ui::Font& font = row < count ? inter : mono;
        const char* text = lines[row % count];
        const int baseline = 22 + row * rowHeight;
        int pen = 0;
        std::uint32_t previous = 0;
        for (std::size_t i = 0; text[i] != '\0';) {
            const std::uint32_t cp = ui::Font::next_codepoint(text, &i);
            pen += font.kern64(previous, cp);
            previous = cp;
            int pixel = 0;
            int phase = 0;
            ui::Font::pen_position(pen, &pixel, &phase);
            const ui::Font::Glyph& g = font.glyph_at(cp, phase);
            for (int y = 0; g.alpha && y < g.height; ++y) {
                for (int x = 0; x < g.width; ++x) {
                    const int px = 10 + pixel + g.xOffset + x;
                    const int py = baseline + g.yOffset + y;
                    if (px >= 0 && px < width && py >= 0 && py < height) {
                        unsigned char& out = pixels[static_cast<std::size_t>(py) * width + px];
                        const int dark = 255 - g.alpha[y * g.width + x] * 225 / 255;
                        out = static_cast<unsigned char>(dark < out ? dark : out);
                    }
                }
            }
            pen += font.advance64(cp);
        }
    }
    if (FILE* file = std::fopen(path, "wb")) {
        std::fprintf(file, "P5\n%d %d\n255\n", width, height);
        std::fwrite(pixels.data(), 1, pixels.size(), file);
        std::fclose(file);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const char* mode = argc > 1 ? argv[1] : "check";
    if (std::strcmp(mode, "hash") == 0 && argc > 2) {
        ui::Font font;
        if (!font.load_em(INSTANTOS_FONTS_DIR "Inter-Regular.ttf", 26.0f)) {
            return 2;
        }
        std::printf("%08x\n", hash_of(font.glyph_of(static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 16)))));
        return 0;
    }
    if (std::strcmp(mode, "picture") == 0 && argc > 2) {
        picture(argv[2]);
        return 0;
    }
    test(std::strcmp(mode, "few") == 0);
    std::printf("FONT SCORE pass=%d fail=%d\n", gPass, gFail);
    return gFail == 0 ? 0 : 1;
}
