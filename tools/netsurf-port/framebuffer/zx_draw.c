/*
 * Zandex browser: drawing the chrome into the nsfb surface, and the theme.
 * See zx_draw.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "framebuffer/zx_draw.h"

/* ---- the theme ------------------------------------------------------------- */

static struct zx_theme theme;
static bool theme_read;

/* The accents of theme_zandex.inc: primary, hover, pressed, soft (light, dark). */
struct accent {
	const char *id;
	uint32_t primary, hover, pressed, soft_light, soft_dark;
	uint32_t dark_primary, dark_hover, dark_pressed;
};
static const struct accent accents[] = {
	{ "blue", 0x2559e0, 0x2250cc, 0x1c44ad, 0xe3eafc, 0x11284d, 0x2559e0, 0x2250cc, 0x1c44ad },
	{ "violet", 0x6a55c9, 0x5c48b5, 0x4e3c9e, 0xeeedfd, 0x1d1940, 0x6a55c9, 0x5c48b5, 0x4e3c9e },
	{ "teal", 0x0f767c, 0x0c6469, 0x0a5357, 0xddf3f3, 0x0d2d2f, 0x0f767c, 0x0c6469, 0x0a5357 },
	{ "green", 0x237a47, 0x1d683c, 0x175631, 0xe3f5ec, 0x0a1d16, 0x237a47, 0x1d683c, 0x175631 },
	{ "orange", 0xa5561a, 0x8f4a16, 0x7a3f13, 0xfdeee6, 0x2b1208, 0xa5561a, 0x8f4a16, 0x7a3f13 },
	{ "coral", 0xb53d33, 0x9e352c, 0x882d26, 0xfde8e6, 0x2e100e, 0xb53d33, 0x9e352c, 0x882d26 },
	{ "graphite", 0x3c4454, 0x323947, 0x282e3a, 0xeceff4, 0x1c2230, 0x5b6474, 0x4f5766, 0x434a58 },
};

/* The string value of "key" in a small JSON text, or false. */
static bool json_string(const char *text, const char *key, char *out, size_t size)
{
	char pattern[32];
	const char *at;

	snprintf(pattern, sizeof(pattern), "\"%s\"", key);
	at = strstr(text, pattern);
	if (at == NULL)
		return false;
	at += strlen(pattern);
	while (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == ':')
		at++;
	if (*at != '"')
		return false;
	at++;
	size_t n = 0;
	while (*at && *at != '"' && n + 1 < size)
		out[n++] = *at++;
	out[n] = 0;
	return true;
}

void zx_theme_reload(void)
{
	char path[512], text[4096], mode[16] = "light", accent[24] = "blue";
	const char *home = getenv("HOME");
	FILE *fp;
	const struct accent *a = &accents[0];
	bool dark;

	snprintf(path, sizeof(path), "%s/.config/theme.json", home && *home ? home : "/root");
	fp = fopen(path, "rb");
	if (fp != NULL) {
		size_t n = fread(text, 1, sizeof(text) - 1, fp);
		text[n] = 0;
		fclose(fp);
		json_string(text, "mode", mode, sizeof(mode));
		json_string(text, "accent", accent, sizeof(accent));
	}
	for (size_t i = 0; i < sizeof(accents) / sizeof(accents[0]); i++) {
		if (strcmp(accents[i].id, accent) == 0)
			a = &accents[i];
	}
	dark = strcmp(mode, "dark") == 0;

	memset(&theme, 0, sizeof(theme));
	theme.dark = dark;
	if (!dark) {
		theme.canvas = ZX_HEX(0xf3f5f9);
		theme.surface = ZX_HEX(0xffffff);
		theme.subtle = ZX_HEX(0xeceff4);
		theme.chrome = ZX_HEX(0xf5f7fa);
		theme.selected = ZX_HEX(0xe3eafc);
		theme.border = ZX_HEX(0xd4d9e2);
		theme.quiet = ZX_HEX(0xe6e9ef);
		theme.control = ZX_HEX(0x8a93a3);
		theme.overlay = ZX_HEX(0xffffff);
		theme.overlay_border = ZX_HEX(0xdde1e8);
		theme.text = ZX_HEX(0x0b0f17);
		theme.strong = ZX_HEX(0x3c4454);
		theme.secondary = ZX_HEX(0x5b6474);
		theme.disabled = ZX_HEX(0xa7aebb);
		theme.accent_soft_text = ZX_HEX(0x1c44ad);
		theme.success = ZX_HEX(0x12805a);
		theme.success_bg = ZX_HEX(0xe3f5ec);
		theme.warning = ZX_HEX(0x8f6200);
		theme.warning_bg = ZX_HEX(0xfbf3dc);
		theme.danger = ZX_HEX(0xb4481a);
		theme.danger_bg = ZX_HEX(0xfdeee6);
		theme.violet_soft = ZX_HEX(0xeeedfd);
		theme.app_green = ZX_HEX(0x2f8a52);
		theme.app_orange = ZX_HEX(0xb0621c);
		theme.app_violet = ZX_HEX(0x6a55c9);
		theme.app_blue = ZX_HEX(0x2f6fc0);
		theme.app_teal = ZX_HEX(0x13848a);
		theme.shadow = ZX_HEX(0x0b0f17);
		theme.accent = ZX_HEX(a->primary);
		theme.accent_hover = ZX_HEX(a->hover);
		theme.accent_pressed = ZX_HEX(a->pressed);
		theme.accent_soft = ZX_HEX(a->soft_light);
	} else {
		theme.canvas = ZX_HEX(0x070a11);
		theme.surface = ZX_HEX(0x0b0f17);
		theme.subtle = ZX_HEX(0x141a25);
		theme.chrome = ZX_HEX(0x080b13);
		theme.selected = ZX_HEX(0x13213f);
		theme.border = ZX_HEX(0x262d3c);
		theme.quiet = ZX_HEX(0x1b2130);
		theme.control = ZX_HEX(0x6a7488);
		theme.overlay = ZX_HEX(0x1c2230);
		theme.overlay_border = ZX_HEX(0x2c3344);
		theme.text = ZX_HEX(0xecf0f7);
		theme.strong = ZX_HEX(0xb7bfcd);
		theme.secondary = ZX_HEX(0x9ea7b7);
		theme.disabled = ZX_HEX(0x545c6b);
		theme.accent_soft_text = ZX_HEX(0x9cbdff);
		theme.success = ZX_HEX(0x3fd08f);
		theme.success_bg = ZX_HEX(0x0a1d16);
		theme.warning = ZX_HEX(0xffc24a);
		theme.warning_bg = ZX_HEX(0x211a08);
		theme.danger = ZX_HEX(0xff7d3b);
		theme.danger_bg = ZX_HEX(0x2b1208);
		theme.violet_soft = ZX_HEX(0x1d1940);
		theme.app_green = ZX_HEX(0x6dbe8a);
		theme.app_orange = ZX_HEX(0xde9a55);
		theme.app_violet = ZX_HEX(0xa794ea);
		theme.app_blue = ZX_HEX(0x6aa6f0);
		theme.app_teal = ZX_HEX(0x46bcc2);
		theme.shadow = ZX_HEX(0x000000);
		theme.accent = ZX_HEX(a->dark_primary);
		theme.accent_hover = ZX_HEX(a->dark_hover);
		theme.accent_pressed = ZX_HEX(a->dark_pressed);
		theme.accent_soft = ZX_HEX(a->soft_dark);
	}
	theme.on_accent = ZX_HEX(0xf7f9ff);
	theme_read = true;
}

const struct zx_theme *zx_theme(void)
{
	if (!theme_read)
		zx_theme_reload();
	return &theme;
}

colour zx_mix(colour a, colour b, int alpha)
{
	int r = (a & 0xff) * alpha + (b & 0xff) * (255 - alpha);
	int g = ((a >> 8) & 0xff) * alpha + ((b >> 8) & 0xff) * (255 - alpha);
	int bl = ((a >> 16) & 0xff) * alpha + ((b >> 16) & 0xff) * (255 - alpha);
	return ((r + 127) / 255) | (((g + 127) / 255) << 8) | (((bl + 127) / 255) << 16);
}

/* ---- pixels ---------------------------------------------------------------- */

struct target {
	uint8_t *base;
	int stride;
	int ri, gi, bi, ai;	/* byte of each channel; ai < 0: none */
	int x0, y0, x1, y1;	/* the clip */
};

static bool target_of(struct nsfb_s *nsfb, struct target *t)
{
	int w, h;
	enum nsfb_format_e format;
	nsfb_bbox_t clip;

	if (nsfb_get_geometry(nsfb, &w, &h, &format) != 0)
		return false;
	if (nsfb_get_buffer(nsfb, &t->base, &t->stride) != 0 || t->base == NULL)
		return false;
	switch (format) {
	case NSFB_FMT_ARGB8888:
		t->bi = 0; t->gi = 1; t->ri = 2; t->ai = 3;
		break;
	case NSFB_FMT_XRGB8888:
		t->bi = 0; t->gi = 1; t->ri = 2; t->ai = -1;
		break;
	case NSFB_FMT_ABGR8888:
		t->ri = 0; t->gi = 1; t->bi = 2; t->ai = 3;
		break;
	case NSFB_FMT_XBGR8888:
		t->ri = 0; t->gi = 1; t->bi = 2; t->ai = -1;
		break;
	default:
		return false;
	}
	t->x0 = 0; t->y0 = 0; t->x1 = w; t->y1 = h;
	if (nsfb_plot_get_clip(nsfb, &clip)) {
		if (clip.x0 > t->x0) t->x0 = clip.x0;
		if (clip.y0 > t->y0) t->y0 = clip.y0;
		if (clip.x1 < t->x1) t->x1 = clip.x1;
		if (clip.y1 < t->y1) t->y1 = clip.y1;
	}
	return t->x0 < t->x1 && t->y0 < t->y1;
}

static inline void blend(const struct target *t, int x, int y, int r, int g, int b, int a)
{
	uint8_t *p = t->base + (size_t)y * t->stride + (size_t)x * 4;
	if (a >= 255) {
		p[t->ri] = r; p[t->gi] = g; p[t->bi] = b;
	} else if (a > 0) {
		p[t->ri] = p[t->ri] + (((r - p[t->ri]) * a + 127) / 255);
		p[t->gi] = p[t->gi] + (((g - p[t->gi]) * a + 127) / 255);
		p[t->bi] = p[t->bi] + (((b - p[t->bi]) * a + 127) / 255);
	} else {
		return;
	}
	if (t->ai >= 0)
		p[t->ai] = 0xff;
}

#define R(c) ((int)((c) & 0xff))
#define G(c) ((int)(((c) >> 8) & 0xff))
#define B(c) ((int)(((c) >> 16) & 0xff))

void zx_fill(struct nsfb_s *nsfb, int x, int y, int w, int h, colour c, int alpha)
{
	struct target t;
	if (w <= 0 || h <= 0 || alpha <= 0 || !target_of(nsfb, &t))
		return;
	int xa = x > t.x0 ? x : t.x0, xb = x + w < t.x1 ? x + w : t.x1;
	int ya = y > t.y0 ? y : t.y0, yb = y + h < t.y1 ? y + h : t.y1;
	for (int py = ya; py < yb; py++)
		for (int px = xa; px < xb; px++)
			blend(&t, px, py, R(c), G(c), B(c), alpha);
}

/*
 * Signed distance from a pixel centre to a rounded rectangle (negative
 * inside), the corner's radius by quadrant.
 */
static float rrect_distance(float px, float py, float x, float y, float w, float h,
		float tl, float tr, float br, float bl)
{
	float cx = x + w * 0.5f, cy = y + h * 0.5f;
	float r = px < cx ? (py < cy ? tl : bl) : (py < cy ? tr : br);
	float qx = fabsf(px - cx) - w * 0.5f + r;
	float qy = fabsf(py - cy) - h * 0.5f + r;
	float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
	float inside = qx > qy ? qx : qy;
	if (inside > 0)
		inside = 0;
	return inside + sqrtf(ox * ox + oy * oy) - r;
}

static inline int coverage(float d)
{
	float c = 0.5f - d;
	if (c <= 0)
		return 0;
	if (c >= 1)
		return 255;
	return (int)(c * 255.0f + 0.5f);
}

void zx_rrect4(struct nsfb_s *nsfb, int x, int y, int w, int h,
		float tl, float tr, float br, float bl, colour c, int alpha)
{
	struct target t;
	float rmax = tl;
	if (w <= 0 || h <= 0 || alpha <= 0 || !target_of(nsfb, &t))
		return;
	if (tr > rmax) rmax = tr;
	if (br > rmax) rmax = br;
	if (bl > rmax) rmax = bl;
	int band = (int)ceilf(rmax);
	int xa = x > t.x0 ? x : t.x0, xb = x + w < t.x1 ? x + w : t.x1;
	int ya = y > t.y0 ? y : t.y0, yb = y + h < t.y1 ? y + h : t.y1;
	for (int py = ya; py < yb; py++) {
		bool straight = py >= y + band && py < y + h - band;
		for (int px = xa; px < xb; px++) {
			int a = alpha;
			if (!straight && (px < x + band || px >= x + w - band)) {
				a = coverage(rrect_distance(px + 0.5f, py + 0.5f, x, y, w, h, tl, tr, br, bl)) *
					alpha / 255;
			}
			blend(&t, px, py, R(c), G(c), B(c), a);
		}
	}
}

void zx_rrect(struct nsfb_s *nsfb, int x, int y, int w, int h, float r, colour c, int alpha)
{
	zx_rrect4(nsfb, x, y, w, h, r, r, r, r, c, alpha);
}

void zx_rrect_stroke(struct nsfb_s *nsfb, int x, int y, int w, int h, float r, colour c, int alpha)
{
	struct target t;
	float ri = r > 1 ? r - 1 : 0;
	if (w <= 1 || h <= 1 || alpha <= 0 || !target_of(nsfb, &t))
		return;
	int band = (int)ceilf(r) + 1;
	int xa = x > t.x0 ? x : t.x0, xb = x + w < t.x1 ? x + w : t.x1;
	int ya = y > t.y0 ? y : t.y0, yb = y + h < t.y1 ? y + h : t.y1;
	for (int py = ya; py < yb; py++) {
		bool edge_row = py < y + band || py >= y + h - band;
		for (int px = xa; px < xb; px++) {
			bool edge = edge_row || px < x + band || px >= x + w - band;
			if (!edge)
				continue;
			float cx = px + 0.5f, cy = py + 0.5f;
			int outer = coverage(rrect_distance(cx, cy, x, y, w, h, r, r, r, r));
			int inner = coverage(rrect_distance(cx, cy, x + 1, y + 1, w - 2, h - 2, ri, ri, ri, ri));
			int a = (outer - inner) * alpha / 255;
			if (a > 0)
				blend(&t, px, py, R(c), G(c), B(c), a);
		}
	}
}

void zx_shadow(struct nsfb_s *nsfb, int x, int y, int w, int h, float r,
		int blur, int dy, int alpha)
{
	struct target t;
	colour c = zx_theme()->shadow;
	if (blur <= 0 || !target_of(nsfb, &t))
		return;
	int sx = x, sy = y + dy;
	int xa = sx - blur, xb = sx + w + blur, ya = sy - blur, yb = sy + h + blur;
	if (xa < t.x0) xa = t.x0;
	if (ya < t.y0) ya = t.y0;
	if (xb > t.x1) xb = t.x1;
	if (yb > t.y1) yb = t.y1;
	for (int py = ya; py < yb; py++) {
		for (int px = xa; px < xb; px++) {
			float cx = px + 0.5f, cy = py + 0.5f;
			/* only outside the rectangle itself */
			if (rrect_distance(cx, cy, x, y, w, h, r, r, r, r) < 0)
				continue;
			float d = rrect_distance(cx, cy, sx, sy, w, h, r, r, r, r);
			if (d >= blur)
				continue;
			float k = d <= 0 ? 1.0f : 1.0f - d / blur;
			int a = (int)(alpha * k * k + 0.5f);
			blend(&t, px, py, R(c), G(c), B(c), a);
		}
	}
}

static inline float edge_fn(float ax, float ay, float bx, float by, float px, float py)
{
	return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

void zx_triangle(struct nsfb_s *nsfb, float x0, float y0, float x1, float y1,
		float x2, float y2, colour c)
{
	struct target t;
	if (!target_of(nsfb, &t))
		return;
	float area = edge_fn(x0, y0, x1, y1, x2, y2);
	if (area == 0)
		return;
	if (area < 0) {
		float tx = x1, ty = y1;
		x1 = x2; y1 = y2; x2 = tx; y2 = ty;
	}
	int xa = (int)floorf(fminf(x0, fminf(x1, x2))), xb = (int)ceilf(fmaxf(x0, fmaxf(x1, x2)));
	int ya = (int)floorf(fminf(y0, fminf(y1, y2))), yb = (int)ceilf(fmaxf(y0, fmaxf(y1, y2)));
	if (xa < t.x0) xa = t.x0;
	if (ya < t.y0) ya = t.y0;
	if (xb > t.x1) xb = t.x1;
	if (yb > t.y1) yb = t.y1;
	for (int py = ya; py < yb; py++) {
		for (int px = xa; px < xb; px++) {
			int hits = 0;
			for (int sy = 0; sy < 4; sy++) {
				for (int sx = 0; sx < 4; sx++) {
					float qx = px + (sx + 0.5f) / 4.0f, qy = py + (sy + 0.5f) / 4.0f;
					if (edge_fn(x0, y0, x1, y1, qx, qy) >= 0 &&
							edge_fn(x1, y1, x2, y2, qx, qy) >= 0 &&
							edge_fn(x2, y2, x0, y0, qx, qy) >= 0)
						hits++;
				}
			}
			if (hits)
				blend(&t, px, py, R(c), G(c), B(c), hits * 255 / 16);
		}
	}
}

void zx_arc(struct nsfb_s *nsfb, float cx, float cy, float r, float w,
		float start, float sweep, colour c)
{
	struct target t;
	if (!target_of(nsfb, &t))
		return;
	int xa = (int)floorf(cx - r - w), xb = (int)ceilf(cx + r + w);
	int ya = (int)floorf(cy - r - w), yb = (int)ceilf(cy + r + w);
	if (xa < t.x0) xa = t.x0;
	if (ya < t.y0) ya = t.y0;
	if (xb > t.x1) xb = t.x1;
	if (yb > t.y1) yb = t.y1;
	start -= floorf(start);
	for (int py = ya; py < yb; py++) {
		for (int px = xa; px < xb; px++) {
			float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
			float d = fabsf(sqrtf(dx * dx + dy * dy) - r) - w * 0.5f;
			int a = coverage(d);
			if (a == 0)
				continue;
			/* turns clockwise from 12 o'clock */
			float turn = atan2f(dx, -dy) / 6.2831853f;
			if (turn < 0)
				turn += 1.0f;
			float along = turn - start;
			if (along < 0)
				along += 1.0f;
			if (along > sweep)
				continue;
			blend(&t, px, py, R(c), G(c), B(c), a);
		}
	}
}

void zx_round_corners(struct nsfb_s *nsfb, int x, int y, int w, int h, float r, colour c)
{
	struct target t;
	int band = (int)ceilf(r);
	if (!target_of(nsfb, &t))
		return;
	for (int corner = 0; corner < 4; corner++) {
		int cx = corner & 1 ? x + w - band : x, cy = corner & 2 ? y + h - band : y;
		for (int py = cy; py < cy + band; py++) {
			if (py < t.y0 || py >= t.y1)
				continue;
			for (int px = cx; px < cx + band; px++) {
				if (px < t.x0 || px >= t.x1)
					continue;
				int in = coverage(rrect_distance(px + 0.5f, py + 0.5f, x, y, w, h, r, r, r, r));
				blend(&t, px, py, R(c), G(c), B(c), 255 - in);
			}
		}
	}
}

void zx_icon(struct nsfb_s *nsfb, const struct zx_icon *icon, int x, int y, colour c)
{
	nsfb_bbox_t loc = { x, y, x + icon->width, y + icon->height };
	nsfb_plot_glyph8(nsfb, &loc, icon->alpha, icon->width, c);
}

void zx_icon_in(struct nsfb_s *nsfb, const struct zx_icon *icon, int x, int y, int w, int h, colour c)
{
	zx_icon(nsfb, icon, x + (w - icon->width) / 2, y + (h - icon->height) / 2, c);
}

void zx_picture(struct nsfb_s *nsfb, const uint8_t *pixels, int stride, int pw, int ph,
		int x, int y, float r)
{
	struct target t;
	if (pixels == NULL || !target_of(nsfb, &t))
		return;
	int band = (int)ceilf(r);
	int xa = x > t.x0 ? x : t.x0, xb = x + pw < t.x1 ? x + pw : t.x1;
	int ya = y > t.y0 ? y : t.y0, yb = y + ph < t.y1 ? y + ph : t.y1;
	for (int py = ya; py < yb; py++) {
		const uint8_t *row = pixels + (size_t)(py - y) * stride;
		bool straight = py >= y + band && py < y + ph - band;
		for (int px = xa; px < xb; px++) {
			const uint8_t *s = row + (size_t)(px - x) * 4;
			int a = 255;
			if (!straight && (px < x + band || px >= x + pw - band))
				a = coverage(rrect_distance(px + 0.5f, py + 0.5f, x, y, pw, ph, r, r, r, r));
			blend(&t, px, py, s[0], s[1], s[2], a);
		}
	}
}
