/*
 * Zandex: text through stb_truetype in Zandex's own fonts (Inter, JetBrains
 * Mono, the Noto fallbacks in /System/Assets/fonts), drawn the way the
 * desktop draws its text (src/ui/font.cpp in the UI library): pen positions
 * in 1/64 px, glyphs at quarter-pixel phases, kerned pairs, whole-pixel
 * advances for the monospaced face.
 *
 * Pages get it through NetSurf's layout table and plotters; the browser's
 * own chrome calls zx_text_* with a face and a size in pixels.
 */

#ifndef NETSURF_FB_FONT_STB_H
#define NETSURF_FB_FONT_STB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "netsurf/plot_style.h"

struct nsfb_s;

enum zx_face {
	ZX_SANS,		/* Inter Regular */
	ZX_SANS_MEDIUM,		/* Inter Medium */
	ZX_SANS_SEMIBOLD,	/* Inter Semi Bold (also stands for bold) */
	ZX_MONO,		/* JetBrains Mono Regular */
	ZX_MONO_MEDIUM,		/* JetBrains Mono Medium */
	ZX_FACE_COUNT
};

/** Width of text in px (rounded). */
int zx_text_width(enum zx_face face, float px, const char *text, size_t length);

/** Draws text with its baseline at y; returns the pen's end x. */
int zx_text_draw(struct nsfb_s *nsfb, enum zx_face face, float px, int x, int y,
		const char *text, size_t length, colour c);

/** Ascent and descent (positive, below the baseline) of a face at px. */
void zx_text_metrics(enum zx_face face, float px, int *ascent, int *descent);

/** Bytes of text that fit in width px; *used gets their width. */
size_t zx_text_fit(enum zx_face face, float px, const char *text, size_t length,
		int width, int *used);

/**
 * Draws text in a box of width px, ending it with "…" when it does not fit;
 * the baseline is at y.
 */
void zx_text_draw_clipped(struct nsfb_s *nsfb, enum zx_face face, float px,
		int x, int y, int width, const char *text, colour c);

/** The face and pixel size a NetSurf font style stands for. */
enum zx_face zx_face_for(const plot_font_style_t *fstyle, float *px);

#endif
