// deps-smoke: Ladybird's dependencies at work in InstantOS (the libraries that
// tools/ladybird-port builds through vcpkg). Prints "[deps] ok/FAIL" lines and
// exits 0 only if everything passed.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <brotli/decode.h>
#include <brotli/encode.h>
#include <curl/curl.h>
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb.h>
#include <jpeglib.h>
#include <mimalloc.h>
#include <nghttp2/nghttp2.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <png.h>
#include <simdjson.h>
#include <simdutf.h>
#include <sqlite3.h>
#include <unicode/brkiter.h>
#include <unicode/locid.h>
#include <unicode/numfmt.h>
#include <unicode/uloc.h>
#include <unicode/unistr.h>
#include <webp/decode.h>
#include <webp/encode.h>
#include <zlib.h>
#include <avif/avif.h>
#include <include/core/SkBitmap.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkImage.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPath.h>
#include <include/core/SkPathBuilder.h>
#include <include/core/SkSurface.h>

static int total, failed;
static void check(bool ok, const char* what) {
    total++;
    if (!ok) failed++;
    std::printf("[deps] %s: %s\n", ok ? "ok" : "FAIL", what);
    std::fflush(stdout);
}

static const char* text = "The quick brown fox jumps over the lazy dog. The quick brown fox jumps over the lazy dog. ";

static void compression() {
    std::string data;
    for (int i = 0; i < 200; i++) data += text;
    uLongf size = compressBound(data.size());
    std::vector<unsigned char> z(size);
    check(compress2(z.data(), &size, (const Bytef*)data.data(), data.size(), 6) == Z_OK && size < data.size() / 10, "zlib compresses");
    std::vector<unsigned char> back(data.size());
    uLongf n = back.size();
    check(uncompress(back.data(), &n, z.data(), size) == Z_OK && !memcmp(back.data(), data.data(), data.size()), "zlib round trip");
    size_t bn = BrotliEncoderMaxCompressedSize(data.size());
    std::vector<uint8_t> b(bn);
    check(BrotliEncoderCompress(5, 22, BROTLI_MODE_TEXT, data.size(), (const uint8_t*)data.data(), &bn, b.data()) && bn < data.size() / 10, "brotli compresses");
    size_t dn = back.size();
    check(BrotliDecoderDecompress(bn, b.data(), &dn, back.data()) == BROTLI_DECODER_RESULT_SUCCESS && dn == data.size(), "brotli round trip");
}

static void images() {
    const int w = 64, h = 48;
    std::vector<uint8_t> rgba(w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t* p = &rgba[(y * w + x) * 4];
            p[0] = x * 4; p[1] = y * 5; p[2] = 128; p[3] = 255;
        }
    uint8_t* out = nullptr;
    size_t size = WebPEncodeRGBA(rgba.data(), w, h, w * 4, 80, &out);
    check(size > 0, "webp encodes");
    int ww = 0, hh = 0;
    uint8_t* dec = WebPDecodeRGBA(out, size, &ww, &hh);
    check(dec && ww == w && hh == h, "webp decodes");
    WebPFree(dec);
    WebPFree(out);

    // libpng through its simplified API, in memory
    png_image image;
    memset(&image, 0, sizeof image);
    image.version = PNG_IMAGE_VERSION;
    image.width = w;
    image.height = h;
    image.format = PNG_FORMAT_RGBA;
    png_alloc_size_t need = 0;
    check(png_image_write_to_memory(&image, nullptr, &need, 0, rgba.data(), 0, nullptr) && need > 0, "libpng sizes a file");
    std::vector<uint8_t> png(need);
    check(png_image_write_to_memory(&image, png.data(), &need, 0, rgba.data(), 0, nullptr), "libpng writes");
    png_image in;
    memset(&in, 0, sizeof in);
    in.version = PNG_IMAGE_VERSION;
    check(png_image_begin_read_from_memory(&in, png.data(), need) && in.width == (unsigned)w, "libpng reads the header");
    in.format = PNG_FORMAT_RGBA;
    std::vector<uint8_t> got(PNG_IMAGE_SIZE(in));
    check(png_image_finish_read(&in, nullptr, got.data(), 0, nullptr) && got == rgba, "libpng round trip is exact");
    png_image_free(&in);

    check(avifVersion() != nullptr, "libavif loads");
    // libjpeg-turbo
    jpeg_error_mgr err;
    jpeg_compress_struct c;
    c.err = jpeg_std_error(&err);
    jpeg_create_compress(&c);
    unsigned char* jpg = nullptr;
    unsigned long jpgSize = 0;
    jpeg_mem_dest(&c, &jpg, &jpgSize);
    c.image_width = w; c.image_height = h; c.input_components = 3; c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_start_compress(&c, TRUE);
    std::vector<uint8_t> row(w * 3);
    while (c.next_scanline < c.image_height) {
        for (int x = 0; x < w; x++) memcpy(&row[x * 3], &rgba[(c.next_scanline * w + x) * 4], 3);
        JSAMPROW r = row.data();
        jpeg_write_scanlines(&c, &r, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    check(jpgSize > 0 && jpg[0] == 0xFF && jpg[1] == 0xD8, "libjpeg-turbo writes");
    jpeg_decompress_struct d;
    d.err = jpeg_std_error(&err);
    jpeg_create_decompress(&d);
    jpeg_mem_src(&d, jpg, jpgSize);
    jpeg_read_header(&d, TRUE);
    jpeg_start_decompress(&d);
    int lines = 0;
    while (d.output_scanline < d.output_height) {
        JSAMPROW r = row.data();
        lines += jpeg_read_scanlines(&d, &r, 1);
    }
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d);
    check(lines == h, "libjpeg-turbo reads");
    free(jpg);
}

static void textStack(const char* fontPath) {
    FT_Library ft;
    check(FT_Init_FreeType(&ft) == 0, "FreeType starts");
    FT_Face face = nullptr;
    bool opened = FT_New_Face(ft, fontPath, 0, &face) == 0 && face->num_glyphs > 100;
    check(opened, "FreeType opens the system font");
    if (opened) {
        FT_Set_Pixel_Sizes(face, 0, 32);
        check(FT_Load_Char(face, 'A', FT_LOAD_RENDER) == 0 && face->glyph->bitmap.width > 0, "FreeType renders a glyph");
        hb_font_t* font = hb_ft_font_create_referenced(face);
        hb_buffer_t* buf = hb_buffer_create();
        hb_buffer_add_utf8(buf, "Hello, World", -1, 0, -1);
        hb_buffer_guess_segment_properties(buf);
        hb_shape(font, buf, nullptr, 0);
        unsigned n = 0;
        hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
        long width = 0;
        for (unsigned i = 0; i < n; i++) width += pos[i].x_advance;
        check(n == 12 && width > 0, "HarfBuzz shapes a string");
        hb_buffer_destroy(buf);
        hb_font_destroy(font);
        FT_Done_Face(face);
    }
    FT_Done_FreeType(ft);
    FcConfig* config = FcInitLoadConfig();
    check(config != nullptr, "fontconfig loads its configuration");
    if (config) FcConfigDestroy(config);
}

static void unicodeAndText() {
    UErrorCode status = U_ZERO_ERROR;
    icu::Locale us("en_US");
    std::unique_ptr<icu::NumberFormat> nf(icu::NumberFormat::createInstance(us, status));
    icu::UnicodeString s;
    if (U_SUCCESS(status) && nf) nf->format(1234567.5, s);
    std::string utf8;
    s.toUTF8String(utf8);
    check(U_SUCCESS(status) && utf8 == "1,234,567.5", "ICU formats a number (its data loads)");
    status = U_ZERO_ERROR;
    std::unique_ptr<icu::BreakIterator> words(icu::BreakIterator::createWordInstance(us, status));
    int boundaries = 0;
    if (words) {
        icu::UnicodeString t("one two three");
        words->setText(t);
        while (words->next() != icu::BreakIterator::DONE) boundaries++;
    }
    check(U_SUCCESS(status) && boundaries == 5, "ICU breaks words");
    icu::UnicodeString up = icu::UnicodeString::fromUTF8("stra\xC3\x9F" "e").toUpper();
    utf8.clear();
    up.toUTF8String(utf8);
    check(utf8 == "STRASSE", "ICU upper-cases");
    const char* euro = "\xE2\x82\xAC 5";
    std::vector<char16_t> u16(16);
    check(simdutf::validate_utf8(euro, 5) && simdutf::convert_utf8_to_utf16le(euro, 5, u16.data()) == 3 && u16[0] == 0x20AC, "simdutf");
    simdjson::ondemand::parser parser;
    auto json = simdjson::padded_string(std::string("{\"a\": [1, 2, 3], \"b\": \"text\"}"));
    auto doc = parser.iterate(json);
    int64_t sum = 0;
    for (auto v : doc["a"]) sum += (int64_t)v;
    check(sum == 6, "simdjson");
}

static void databases() {
    sqlite3* db = nullptr;
    remove("/tmp/deps-smoke.db");
    check(sqlite3_open("/tmp/deps-smoke.db", &db) == SQLITE_OK, "sqlite opens a file");
    char* message = nullptr;
    int r = sqlite3_exec(db, "PRAGMA journal_mode=WAL; CREATE TABLE t(a INTEGER, b TEXT); BEGIN; INSERT INTO t VALUES(1,'x'),(2,'y'),(3,'z'); COMMIT;", nullptr, nullptr, &message);
    if (r != SQLITE_OK) std::printf("  sqlite: %d (%s), extended %d\n", r, message ? message : "", sqlite3_extended_errcode(db));
    check(r == SQLITE_OK, "sqlite writes in WAL mode");
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db, "SELECT sum(a), group_concat(b, '') FROM t", -1, &st, nullptr);
    bool row = sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 6 && !strcmp((const char*)sqlite3_column_text(st, 1), "xyz");
    check(row, "sqlite queries");
    sqlite3_finalize(st);
    sqlite3_close(db);
}

static void network() {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int n = 0;
    check(EVP_Digest("abc", 3, md, &n, EVP_sha256(), nullptr) == 1 && n == 32 && md[0] == 0xba && md[1] == 0x78, "OpenSSL SHA-256");
    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    check(ctx != nullptr, "OpenSSL makes a TLS context");
    SSL_CTX_free(ctx);
    curl_version_info_data* v = curl_version_info(CURLVERSION_NOW);
    check(v && (v->features & CURL_VERSION_HTTP2) && (v->features & CURL_VERSION_SSL) && (v->features & CURL_VERSION_BROTLI), "curl: HTTP/2, TLS, brotli");
    check(nghttp2_version(0) != nullptr, "nghttp2 loads");
    CURL* easy = curl_easy_init();
    check(easy != nullptr, "curl starts");
    if (easy) {
        curl_easy_setopt(easy, CURLOPT_URL, "http://127.0.0.1:1/");
        curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 3L);
        check(curl_easy_perform(easy) == CURLE_COULDNT_CONNECT, "curl reports a refused connection");
        curl_easy_cleanup(easy);
    }
}

static void memory() {
    void* p[1000];
    bool ok = true;
    for (int i = 0; i < 1000; i++) {
        p[i] = mi_malloc(16 + i * 37);
        ok = ok && p[i];
        if (p[i]) memset(p[i], i, 16 + i * 37);
    }
    for (int i = 0; i < 1000; i++) {
        ok = ok && ((unsigned char*)p[i])[15] == (unsigned char)i;
        mi_free(p[i]);
    }
    mi_collect(true);
    check(ok, "mimalloc allocates, frees and gives memory back");
}

static void drawing() {
    SkImageInfo info = SkImageInfo::MakeN32Premul(200, 100);
    sk_sp<SkSurface> surface = SkSurfaces::Raster(info);
    check(surface != nullptr, "Skia makes a raster surface");
    if (!surface) return;
    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorWHITE);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(SkColorSetRGB(0x39, 0x8d, 0xd0));
    canvas->drawRoundRect(SkRect::MakeXYWH(20, 20, 60, 60), 10, 10, paint);
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(4);
    paint.setColor(SK_ColorRED);
    SkPathBuilder path;
    path.moveTo(100, 20).quadTo(150, 100, 190, 20);
    canvas->drawPath(path.detach(), paint);
    sk_sp<SkImage> image = surface->makeImageSnapshot();
    SkBitmap bitmap;
    bitmap.allocPixels(info);
    check(image && image->readPixels(nullptr, bitmap.info(), bitmap.getPixels(), bitmap.rowBytes(), 0, 0), "Skia draws");
    check(bitmap.getColor(50, 50) == SkColorSetRGB(0x39, 0x8d, 0xd0) && bitmap.getColor(5, 5) == SK_ColorWHITE, "Skia's pixels are what was drawn");
}

int main(int argc, char** argv) {
    compression();
    images();
    textStack(argc > 1 ? argv[1] : "/System/Assets/fonts/StackSansText-Regular.ttf");
    unicodeAndText();
    databases();
    network();
    memory();
    drawing();
    std::printf("deps-smoke: %d of %d passed\n", total - failed, total);
    return failed ? 1 : 0;
}
