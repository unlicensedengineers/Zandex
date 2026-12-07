/*
 * Zandex browser: drawing the chrome (anti-aliased rounded rectangles,
 * shadows, tinted icons) straight into the nsfb surface, within its clip,
 * and the theme's colours (light or dark and the accent, from the user's
 * ~/.config/theme.json, as the desktop reads them).
 *
 * Colours are NetSurf colours (0xBBGGRR).
 */

#ifndef ZX_DRAW_H
#define ZX_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "netsurf/types.h"
#include "framebuffer/zx_icons.h"

struct nsfb_s;

/* #rrggbb as written in Figma and theme_zandex.inc, to a NetSurf colour */
#define ZX_HEX(h) ((((h) & 0xff) << 16) | ((h) & 0xff00) | (((h) >> 16) & 0xff))

struct zx_theme {
	bool dark;
	colour canvas, surface, subtle, chrome, selected;
	colour border, quiet, control;
	colour overlay, overlay_border;
	colour text, strong, secondary, disabled;
	colour accent, accent_hover, accent_pressed, accent_soft, accent_soft_text, on_accent;
	colour success, success_bg, warning, warning_bg, danger, danger_bg;
	colour violet_soft;
	colour app_green, app_orange, app_violet, app_blue, app_teal;
	colour shadow;
};

/** The theme, read once (zx_theme_reload() reads it again). */
const struct zx_theme *zx_theme(void);
void zx_theme_reload(void);

/** Rectangle, at alpha 0..255. */
void zx_fill(struct nsfb_s *nsfb, int x, int y, int w, int h, colour c, int alpha);

/** Rounded rectangle; radii top-left, top-right, bottom-right, bottom-left. */
void zx_rrect4(struct nsfb_s *nsfb, int x, int y, int w, int h,
		float tl, float tr, float br, float bl, colour c, int alpha);
void zx_rrect(struct nsfb_s *nsfb, int x, int y, int w, int h, float r, colour c, int alpha);

/** A 1 px line inside the edge of a rounded rectangle. */
void zx_rrect_stroke(struct nsfb_s *nsfb, int x, int y, int w, int h, float r, colour c, int alpha);

/** A soft shadow around a rounded rectangle (outside it only). */
void zx_shadow(struct nsfb_s *nsfb, int x, int y, int w, int h, float r,
		int blur, int dy, int alpha);

/** A filled triangle (anti-aliased by 4x4 samples). */
void zx_triangle(struct nsfb_s *nsfb, float x0, float y0, float x1, float y1,
		float x2, float y2, colour c);

/** An arc of a ring (radius r to the stroke's middle, width w), angles in turns. */
void zx_arc(struct nsfb_s *nsfb, float cx, float cy, float r, float w,
		float start, float sweep, colour c);

/** An icon mask tinted with c, top-left at x, y. */
void zx_icon(struct nsfb_s *nsfb, const struct zx_icon *icon, int x, int y, colour c);

/** An icon centred in a box. */
void zx_icon_in(struct nsfb_s *nsfb, const struct zx_icon *icon, int x, int y, int w, int h, colour c);

/**
 * An XBGR8888 picture (a NetSurf bitmap's buffer) copied in with rounded
 * corners of radius r.
 */
void zx_picture(struct nsfb_s *nsfb, const uint8_t *pixels, int stride, int pw, int ph,
		int x, int y, float r);

/** Paints c outside the rounded corners of a rectangle (rounds what is in it). */
void zx_round_corners(struct nsfb_s *nsfb, int x, int y, int w, int h, float r, colour c);

/** a over b at alpha (0..255) */
colour zx_mix(colour a, colour b, int alpha);

#endif
