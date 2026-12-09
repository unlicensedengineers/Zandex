/*
 * Zandex: NetSurf's text in Zandex's fonts through stb_truetype.
 *
 * The same rules as the desktop's text (the UI library's src/ui/font.cpp):
 * - glyphs are rasterised once, with stb_truetype's exact-area anti-aliasing,
 *   at one of four quarter-pixel phases, and kept;
 * - pen positions are in 1/64 px with the font's own advances, and pairs are
 *   kerned (kern/GPOS), so spacing is even; the monospaced face keeps
 *   whole-pixel advances and no kerning;
 * - a character the face lacks is looked up in the Noto fallbacks in order;
 *   what no font has is drawn as the face's missing-glyph box.
 * Sizes are em sizes (as in CSS and Figma): px = pt * dpi / 72.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "framebuffer/stb_truetype.h"

#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "utils/utf8.h"
#include "utils/log.h"
#include "netsurf/utf8.h"
#include "netsurf/layout.h"
#include "netsurf/browser.h"
#include "netsurf/plot_style.h"

#include "framebuffer/gui.h"
#include "framebuffer/font.h"

#define FONT_DIR "/System/Assets/fonts/"

struct zx_font {
	const char *file;
	bool tried;
	bool ok;
	unsigned char *data;
	stbtt_fontinfo info;
	int ascent, descent;	/* font units */
};

static struct zx_font faces[ZX_FACE_COUNT] = {
	{ "Inter-Regular.ttf" },
	{ "Inter-Medium.ttf" },
	{ "Inter-SemiBold.ttf" },
	{ "JetBrainsMono-Regular.ttf" },
	{ "JetBrainsMono-Medium.ttf" },
};

/* The desktop's fallback order (src/ui/font.cpp); missing files are skipped. */
static struct zx_font fallbacks[] = {
	{ "NotoSans-Regular.ttf" },
	{ "NotoSansSymbols2-Regular.ttf" },
	{ "NotoSansSymbols-Regular.ttf" },
	{ "NotoSansMath-Regular.ttf" },
	{ "NotoSansArmenian-Regular.ttf" },
	{ "NotoSansGeorgian-Regular.ttf" },
	{ "NotoSansThai-Regular.ttf" },
	{ "NotoSansCJK-Regular.ttc" },
	{ "NotoEmoji-Regular.ttf" },
};
#define FALLBACK_COUNT (sizeof(fallbacks) / sizeof(fallbacks[0]))

static struct zx_font *font_load(struct zx_font *f)
{
	if (!f->tried) {
		char path[256];
		FILE *fp;
		long size;

		f->tried = true;
		snprintf(path, sizeof(path), FONT_DIR "%s", f->file);
		fp = fopen(path, "rb");
		if (fp == NULL) {
			NSLOG(netsurf, INFO, "font %s: not there", path);
			return NULL;
		}
		fseek(fp, 0, SEEK_END);
		size = ftell(fp);
		fseek(fp, 0, SEEK_SET);
		f->data = size > 0 ? malloc(size) : NULL;
		if (f->data != NULL && fread(f->data, 1, size, fp) == (size_t)size) {
			int offset = stbtt_GetFontOffsetForIndex(f->data, 0);
			if (offset >= 0 && stbtt_InitFont(&f->info, f->data, offset)) {
				int gap;
				stbtt_GetFontVMetrics(&f->info, &f->ascent, &f->descent, &gap);
				f->ok = true;
			}
		}
		fclose(fp);
		if (!f->ok) {
			free(f->data);
			f->data = NULL;
			NSLOG(netsurf, WARNING, "font %s: unreadable", path);
		}
	}
	return f->ok ? f : NULL;
}

/* ---- the glyph cache ------------------------------------------------------ */

struct zx_glyph {
	uint64_t key;		/* 0: empty */
	struct zx_font *font;
	int index;		/* in font */
	int advance64;
	bool rendered;
	short x0, y0;		/* bitmap's offset from the pen, y up is negative */
	unsigned short w, h;
	uint8_t *bitmap;
};

#define CACHE_SIZE 8192		/* a power of two */
static struct zx_glyph cache[CACHE_SIZE];
static int cache_used;

static void cache_flush(void)
{
	for (int i = 0; i < CACHE_SIZE; i++) {
		free(cache[i].bitmap);
	}
	memset(cache, 0, sizeof(cache));
	cache_used = 0;
}

static uint64_t glyph_key(enum zx_face face, int quarter_px, uint32_t cp, int phase)
{
	return ((uint64_t)(face + 1) << 56) | ((uint64_t)(quarter_px & 0xffff) << 40) |
		((uint64_t)(phase & 7) << 32) | cp;
}

static float face_scale(struct zx_font *f, float px)
{
	return stbtt_ScaleForMappingEmToPixels(&f->info, px);
}

static struct zx_glyph *glyph_get(enum zx_face face, float px, uint32_t cp, int phase, bool render)
{
	int quarter = (int)(px * 4.0f + 0.5f);
	uint64_t key = glyph_key(face, quarter, cp, phase);
	uint64_t h = key * 0x9E3779B97F4A7C15ull;
	unsigned slot = (unsigned)(h >> 51) & (CACHE_SIZE - 1);
	struct zx_glyph *g;

	for (;;) {
		g = &cache[slot];
		if (g->key == key || g->key == 0) {
			break;
		}
		slot = (slot + 1) & (CACHE_SIZE - 1);
	}

	if (g->key == 0) {
		struct zx_font *f;
		int index = 0;
		int advance, lsb;
		float size = quarter / 4.0f;

		if (cache_used > CACHE_SIZE * 3 / 4) {
			cache_flush();
			return glyph_get(face, px, cp, phase, render);
		}
		cache_used++;

		f = font_load(&faces[face]);
		if (f == NULL) {
			f = font_load(&faces[ZX_SANS]);
		}
		if (f != NULL) {
			index = stbtt_FindGlyphIndex(&f->info, (int)cp);
		}
		if (index == 0 && cp >= 0x20) {
			for (size_t i = 0; i < FALLBACK_COUNT; i++) {
				struct zx_font *fb = font_load(&fallbacks[i]);
				int fi = fb ? stbtt_FindGlyphIndex(&fb->info, (int)cp) : 0;
				if (fi != 0) {
					f = fb;
					index = fi;
					break;
				}
			}
		}
		g->key = key;
		g->font = f;
		g->index = index;
		if (f == NULL || cp < 0x20 || (cp >= 0x200b && cp <= 0x200f)) {
			g->advance64 = 0;
			g->rendered = true;	/* nothing to draw */
		} else {
			stbtt_GetGlyphHMetrics(&f->info, index, &advance, &lsb);
			g->advance64 = (int)lroundf(advance * face_scale(f, size) * 64.0f);
			if (face == ZX_MONO || face == ZX_MONO_MEDIUM) {
				g->advance64 = (g->advance64 + 32) & ~63;
			}
		}
	}

	if (render && !g->rendered) {
		int x0, y0, x1, y1;
		float size = quarter / 4.0f;
		float scale = face_scale(g->font, size);
		float shift = phase / 4.0f;

		g->rendered = true;
		stbtt_GetGlyphBitmapBoxSubpixel(&g->font->info, g->index, scale, scale, shift, 0.0f,
				&x0, &y0, &x1, &y1);
		if (x1 > x0 && y1 > y0) {
			g->w = x1 - x0;
			g->h = y1 - y0;
			g->x0 = x0;
			g->y0 = y0;
			g->bitmap = malloc((size_t)g->w * g->h);
			if (g->bitmap != NULL) {
				stbtt_MakeGlyphBitmapSubpixel(&g->font->info, g->bitmap, g->w, g->h, g->w,
						scale, scale, shift, 0.0f, g->index);
			}
		}
	}
	return g;
}

/* Kerning between two glyphs of one font, in 1/64 px (cached). */
struct zx_kern {
	const struct zx_font *font;
	int left, right;
	short value;		/* font units */
};
static struct zx_kern kerns[4096];

static int kern64(enum zx_face face, float px, const struct zx_glyph *a, const struct zx_glyph *b)
{
	struct zx_kern *k;
	unsigned slot;

	if (a == NULL || b == NULL || a->font != b->font || a->font == NULL ||
			face == ZX_MONO || face == ZX_MONO_MEDIUM) {
		return 0;
	}
	if (a->font->info.kern == 0 && a->font->info.gpos == 0) {
		return 0;
	}
	slot = ((unsigned)a->index * 31u + (unsigned)b->index * 1009u +
			(unsigned)(uintptr_t)a->font) & 4095u;
	k = &kerns[slot];
	if (k->font != a->font || k->left != a->index || k->right != b->index) {
		k->font = a->font;
		k->left = a->index;
		k->right = b->index;
		k->value = (short)stbtt_GetGlyphKernAdvance(&a->font->info, a->index, b->index);
	}
	if (k->value == 0) {
		return 0;
	}
	return (int)lroundf(k->value * face_scale(a->font, (int)(px * 4.0f + 0.5f) / 4.0f) * 64.0f);
}

/* ---- for the chrome -------------------------------------------------------- */

void zx_text_metrics(enum zx_face face, float px, int *ascent, int *descent)
{
	struct zx_font *f = font_load(&faces[face]);
	if (f == NULL) {
		*ascent = (int)(px * 0.97f);
		*descent = (int)(px * 0.24f);
		return;
	}
	float scale = face_scale(f, px);
	*ascent = (int)ceilf(f->ascent * scale);
	*descent = (int)ceilf(-f->descent * scale);
}

/* Pen advance in 1/64 px over text[0..length). */
static int pen_width64(enum zx_face face, float px, const char *text, size_t length)
{
	size_t at = 0;
	int pen = 0;
	struct zx_glyph prev, *last = NULL;

	while (at < length) {
		uint32_t cp = utf8_to_ucs4(text + at, length - at);
		struct zx_glyph *g = glyph_get(face, px, cp, 0, false);
		pen += kern64(face, px, last, g) + g->advance64;
		prev = *g;
		last = &prev;
		at = utf8_next(text, length, at);
	}
	return pen;
}

int zx_text_width(enum zx_face face, float px, const char *text, size_t length)
{
	return (pen_width64(face, px, text, length) + 32) >> 6;
}

int zx_text_draw(struct nsfb_s *nsfb, enum zx_face face, float px, int x, int y,
		const char *text, size_t length, colour c)
{
	size_t at = 0;
	int pen = x * 64;
	struct zx_glyph prev, *last = NULL;

	while (at < length) {
		uint32_t cp = utf8_to_ucs4(text + at, length - at);
		struct zx_glyph *metric = glyph_get(face, px, cp, 0, false);
		int phase, base;
		struct zx_glyph *g;

		pen += kern64(face, px, last, metric);
		base = pen >> 6;
		phase = ((pen & 63) + 8) >> 4;
		if (phase == 4) {
			base++;
			phase = 0;
		}
		g = glyph_get(face, px, cp, phase, true);
		if (g->bitmap != NULL) {
			nsfb_bbox_t loc;
			loc.x0 = base + g->x0;
			loc.y0 = y + g->y0;
			loc.x1 = loc.x0 + g->w;
			loc.y1 = loc.y0 + g->h;
			nsfb_plot_glyph8(nsfb, &loc, g->bitmap, g->w, c);
		}
		pen += g->advance64;
		prev = *g;
		last = &prev;
		at = utf8_next(text, length, at);
	}
	return (pen + 32) >> 6;
}

size_t zx_text_fit(enum zx_face face, float px, const char *text, size_t length,
		int width, int *used)
{
	size_t at = 0, fit = 0;
	int pen = 0, fit_pen = 0;
	struct zx_glyph prev, *last = NULL;

	while (at < length) {
		uint32_t cp = utf8_to_ucs4(text + at, length - at);
		struct zx_glyph *g = glyph_get(face, px, cp, 0, false);
		pen += kern64(face, px, last, g) + g->advance64;
		if (((pen + 32) >> 6) > width) {
			break;
		}
		prev = *g;
		last = &prev;
		at = utf8_next(text, length, at);
		fit = at;
		fit_pen = pen;
	}
	if (used != NULL) {
		*used = (fit_pen + 32) >> 6;
	}
	return fit;
}

void zx_text_draw_clipped(struct nsfb_s *nsfb, enum zx_face face, float px,
		int x, int y, int width, const char *text, colour c)
{
	static const char ellipsis[] = "\xe2\x80\xa6";
	size_t length = strlen(text);
	int used;

	if (zx_text_width(face, px, text, length) <= width) {
		zx_text_draw(nsfb, face, px, x, y, text, length, c);
		return;
	}
	int dots = zx_text_width(face, px, ellipsis, 3);
	size_t fit = zx_text_fit(face, px, text, length, width - dots, &used);
	while (fit > 0 && text[fit - 1] == ' ') {
		fit--;
	}
	int end = zx_text_draw(nsfb, face, px, x, y, text, fit, c);
	zx_text_draw(nsfb, face, px, end, y, ellipsis, 3, c);
}

enum zx_face zx_face_for(const plot_font_style_t *fstyle, float *px)
{
	*px = (float)fstyle->size * (float)browser_get_dpi() / (72.0f * PLOT_STYLE_SCALE);
	if (*px < 1.0f) {
		*px = 1.0f;
	}
	if (fstyle->family == PLOT_FONT_FAMILY_MONOSPACE) {
		return fstyle->weight >= 500 ? ZX_MONO_MEDIUM : ZX_MONO;
	}
	if (fstyle->weight >= 600) {
		return ZX_SANS_SEMIBOLD;
	}
	return fstyle->weight >= 500 ? ZX_SANS_MEDIUM : ZX_SANS;
}

/* ---- NetSurf's interface -------------------------------------------------- */

bool fb_font_init(void)
{
	return font_load(&faces[ZX_SANS]) != NULL;
}

bool fb_font_finalise(void)
{
	cache_flush();
	return true;
}

nserror fb_font_width(const plot_font_style_t *fstyle, const char *string, size_t length,
		int *width)
{
	float px;
	enum zx_face face = zx_face_for(fstyle, &px);
	*width = zx_text_width(face, px, string, length);
	return NSERROR_OK;
}

nserror fb_font_position(const plot_font_style_t *fstyle, const char *string, size_t length,
		int x, size_t *char_offset, int *actual_x)
{
	float px;
	enum zx_face face = zx_face_for(fstyle, &px);
	size_t at = 0;
	int pen = 0;
	struct zx_glyph prev, *last = NULL;

	while (at < length) {
		uint32_t cp = utf8_to_ucs4(string + at, length - at);
		struct zx_glyph *g = glyph_get(face, px, cp, 0, false);
		int next = pen + kern64(face, px, last, g) + g->advance64;
		int left = (pen + 32) >> 6, right = (next + 32) >> 6;
		if (right > x) {
			/* the nearer edge of this character */
			if (x - left > right - x) {
				*char_offset = utf8_next(string, length, at);
				*actual_x = right;
			} else {
				*char_offset = at;
				*actual_x = left;
			}
			return NSERROR_OK;
		}
		pen = next;
		prev = *g;
		last = &prev;
		at = utf8_next(string, length, at);
	}
	*char_offset = length;
	*actual_x = (pen + 32) >> 6;
	return NSERROR_OK;
}

/*
 * Where to split text to fit x: at the last space before it overflows (the
 * same contract as the FreeType backend); length when there is no space.
 */
static nserror fb_font_split(const plot_font_style_t *fstyle, const char *string, size_t length,
		int x, size_t *char_offset, int *actual_x)
{
	float px;
	enum zx_face face = zx_face_for(fstyle, &px);
	size_t at = 0, last_space = 0;
	int pen = 0, space_x = 0;
	struct zx_glyph prev, *last = NULL;

	while (at < length) {
		uint32_t cp = utf8_to_ucs4(string + at, length - at);
		struct zx_glyph *g = glyph_get(face, px, cp, 0, false);

		if (cp == 0x20) {
			space_x = (pen + 32) >> 6;
			last_space = at;
		}
		pen += kern64(face, px, last, g) + g->advance64;
		if (((pen + 32) >> 6) > x && last_space != 0) {
			*actual_x = space_x;
			*char_offset = last_space;
			return NSERROR_OK;
		}
		prev = *g;
		last = &prev;
		at = utf8_next(string, length, at);
	}
	*char_offset = length;
	*actual_x = (pen + 32) >> 6;
	return NSERROR_OK;
}

static struct gui_layout_table layout_table = {
	.width = fb_font_width,
	.position = fb_font_position,
	.split = fb_font_split,
};

struct gui_layout_table *framebuffer_layout_table = &layout_table;
struct gui_utf8_table *framebuffer_utf8_table = NULL;
