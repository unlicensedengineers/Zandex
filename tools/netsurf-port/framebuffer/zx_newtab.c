/*
 * Zandex browser: the new tab page (Figma "Apps · 10 Browser"): the mark,
 * "Search the web", the shortcuts and "Pick up where you left off".
 *
 * Kept in ~/.netsurf:
 *   zandex-shortcuts   a shortcut a line: title<TAB>address
 *   zandex-recent      a page a line, newest first: address<TAB>title<TAB>thumbnail
 *   thumbs/NAME        a page's picture, 206x96 pixels, 4 bytes each (R G B x)
 *
 * Measurements, in the page (its width w, cx = w / 2):
 *   mark 48 at y 72; the field 560x48 r 24 at y 148 with search icon 16 at
 *   13,16, Inter Medium 13 at 37 and the "Ctrl L" key 54x20 at 493,14;
 *   shortcuts 96 wide, 112 apart, at y 224: tile 56x56 r 14 at 20,0, letter
 *   Inter Semi Bold 18, name Inter Medium 12 at y 64; "Pick up where you left
 *   off" Inter Semi Bold 14 at cx - 360, y 332; cards 232 wide, 244 apart, at
 *   y 364: picture 206x96 r 8 at 13,13, title Inter Semi Bold 13 (two lines
 *   of 20 at most) at 13,119, site Inter 12 under it.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/bitmap.h"
#include "netsurf/browser_window.h"
#include "netsurf/content.h"

#include "framebuffer/gui.h"
#include "framebuffer/fbtk.h"
#include "framebuffer/font.h"
#include "framebuffer/bitmap.h"
#include "framebuffer/framebuffer.h"
#include "framebuffer/image_data.h"
#include "framebuffer/zx_draw.h"
#include "framebuffer/zx_chrome.h"

#define OPAQUE(c) (0xFF000000 | (c))
#define THUMB_W 206
#define THUMB_H 96

/* ---- what is kept --------------------------------------------------------------- */

struct shortcut {
	char title[64];
	char url[512];
};

struct recent {
	char url[512];
	char title[160];
	char thumb[64];		/* file in thumbs/, "" when none */
	uint8_t *pixels;	/* loaded when first drawn */
	bool tried;
};

#define MAX_SHORTCUTS 7
#define MAX_RECENT 12
static struct shortcut shortcuts[MAX_SHORTCUTS];
static int shortcut_count = -1;		/* -1: not read yet */
static struct recent recents[MAX_RECENT];
static int recent_count = -1;

static const char *dir_path(const char *name, char *out, size_t n)
{
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.netsurf%s%s", home && *home ? home : "/root", name ? "/" : "", name ? name : "");
	return out;
}

static void ensure_dirs(void)
{
	char path[512];
	mkdir(dir_path(NULL, path, sizeof(path)), 0755);
	mkdir(dir_path("thumbs", path, sizeof(path)), 0755);
}

/* Splits a line at tabs into up to n fields (in place). */
static int fields(char *line, char **out, int n)
{
	int count = 0;
	line[strcspn(line, "\r\n")] = 0;
	while (count < n) {
		out[count++] = line;
		char *tab = strchr(line, '\t');
		if (tab == NULL)
			break;
		*tab = 0;
		line = tab + 1;
	}
	return count;
}

static void save_shortcuts(void)
{
	char path[512];
	FILE *fp;
	ensure_dirs();
	fp = fopen(dir_path("zandex-shortcuts", path, sizeof(path)), "w");
	if (fp == NULL)
		return;
	for (int i = 0; i < shortcut_count; i++)
		fprintf(fp, "%s\t%s\n", shortcuts[i].title, shortcuts[i].url);
	fclose(fp);
}

static void load_shortcuts(void)
{
	static const struct shortcut defaults[] = {
		{ "zandex.org", "https://zandex.org/" },
		{ "pkg.zandex.org", "https://pkg.zandex.org/" },
		{ "Wikipedia", "https://en.m.wikipedia.org/" },
		{ "DuckDuckGo", "https://lite.duckduckgo.com/lite/" },
		{ "News", "https://lite.cnn.com/" },
	};
	char path[512], line[700];
	FILE *fp;

	if (shortcut_count >= 0)
		return;
	shortcut_count = 0;
	fp = fopen(dir_path("zandex-shortcuts", path, sizeof(path)), "r");
	if (fp == NULL) {
		memcpy(shortcuts, defaults, sizeof(defaults));
		shortcut_count = sizeof(defaults) / sizeof(defaults[0]);
		return;
	}
	while (shortcut_count < MAX_SHORTCUTS && fgets(line, sizeof(line), fp)) {
		char *f[2];
		if (fields(line, f, 2) == 2 && f[1][0]) {
			snprintf(shortcuts[shortcut_count].title, sizeof(shortcuts[0].title), "%s", f[0]);
			snprintf(shortcuts[shortcut_count].url, sizeof(shortcuts[0].url), "%s", f[1]);
			shortcut_count++;
		}
	}
	fclose(fp);
}

static void save_recent(void)
{
	char path[512];
	FILE *fp;
	ensure_dirs();
	fp = fopen(dir_path("zandex-recent", path, sizeof(path)), "w");
	if (fp == NULL)
		return;
	for (int i = 0; i < recent_count; i++)
		fprintf(fp, "%s\t%s\t%s\n", recents[i].url, recents[i].title, recents[i].thumb);
	fclose(fp);
}

static void load_recent(void)
{
	char path[512], line[1024];
	FILE *fp;

	if (recent_count >= 0)
		return;
	recent_count = 0;
	fp = fopen(dir_path("zandex-recent", path, sizeof(path)), "r");
	if (fp == NULL)
		return;
	while (recent_count < MAX_RECENT && fgets(line, sizeof(line), fp)) {
		char *f[3];
		int n = fields(line, f, 3);
		if (n >= 2 && f[0][0]) {
			struct recent *r = &recents[recent_count++];
			memset(r, 0, sizeof(*r));
			snprintf(r->url, sizeof(r->url), "%s", f[0]);
			snprintf(r->title, sizeof(r->title), "%s", f[1]);
			if (n == 3)
				snprintf(r->thumb, sizeof(r->thumb), "%s", f[2]);
		}
	}
	fclose(fp);
}

/* "https://www.example.org/a" -> "example.org" */
static void host_of(const char *url, char *out, size_t n)
{
	const char *at = strstr(url, "://");
	at = at ? at + 3 : url;
	if (strncmp(at, "www.", 4) == 0)
		at += 4;
	size_t len = strcspn(at, "/:?#");
	if (len >= n)
		len = n - 1;
	memcpy(out, at, len);
	out[len] = 0;
}

static uint32_t hash_of(const char *s)
{
	uint32_t h = 2166136261u;
	while (*s)
		h = (h ^ (uint8_t)*s++) * 16777619u;
	return h;
}

/* ---- remembering pages -------------------------------------------------------------- */

static void make_thumb(struct gui_window *gw, struct recent *r)
{
	struct hlcache_handle *content = browser_window_get_content(gw->bw);
	struct gui_bitmap_table *bt = framebuffer_bitmap_table;
	char path[512];
	void *bitmap;

	if (content == NULL)
		return;
	bitmap = bt->create(THUMB_W, THUMB_H, BITMAP_OPAQUE | BITMAP_CLEAR);
	if (bitmap == NULL)
		return;
	if (bt->render(bitmap, content) == NSERROR_OK) {
		uint8_t *pixels = bt->get_buffer(bitmap);
		size_t stride = bt->get_rowstride(bitmap);
		snprintf(r->thumb, sizeof(r->thumb), "%08x", hash_of(r->url));
		ensure_dirs();
		snprintf(path, sizeof(path), "%s/%s", dir_path("thumbs", path, sizeof(path)), r->thumb);
		FILE *fp = fopen(path, "wb");
		if (fp != NULL && pixels != NULL) {
			for (int y = 0; y < THUMB_H; y++)
				fwrite(pixels + y * stride, 1, THUMB_W * 4, fp);
		}
		if (fp != NULL)
			fclose(fp);
		free(r->pixels);
		r->pixels = NULL;
		r->tried = false;
	}
	bt->destroy(bitmap);
}

void zx_recent_visit(struct gui_window *gw)
{
	nsurl *url;
	struct recent entry;
	const char *u;

	if (gw->newtab || gw->bw == NULL || browser_window_get_url(gw->bw, false, &url) != NSERROR_OK)
		return;
	u = nsurl_access(url);
	if (strncmp(u, "http://", 7) != 0 && strncmp(u, "https://", 8) != 0) {
		nsurl_unref(url);
		return;
	}
	load_recent();
	memset(&entry, 0, sizeof(entry));
	snprintf(entry.url, sizeof(entry.url), "%s", u);
	nsurl_unref(url);
	snprintf(entry.title, sizeof(entry.title), "%s", gw->title && gw->title[0] ? gw->title : entry.url);
	for (char *c = entry.title; *c; c++) {
		if (*c == '\t' || *c == '\n' || *c == '\r')
			*c = ' ';
	}

	/* to the front, once */
	int at = recent_count < MAX_RECENT ? recent_count : MAX_RECENT - 1;
	for (int i = 0; i < recent_count; i++) {
		if (strcmp(recents[i].url, entry.url) == 0) {
			at = i;
			break;
		}
	}
	free(recents[at].pixels);
	memmove(&recents[1], &recents[0], at * sizeof(recents[0]));
	if (at >= recent_count)
		recent_count++;
	recents[0] = entry;
	make_thumb(gw, &recents[0]);
	save_recent();
}

/* ---- layout --------------------------------------------------------------------------- */

enum { NT_NONE = 0, NT_FIELD, NT_TILE = 100, NT_REMOVE = 200, NT_ADD = 300, NT_CARD = 400 };

struct box {
	int x, y, w, h;
};

static bool in_box(struct box b, int x, int y)
{
	return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h;
}

static int columns(void)
{
	load_shortcuts();
	return shortcut_count + (shortcut_count < MAX_SHORTCUTS ? 1 : 0);
}

static struct box column_box(int width, int i)
{
	int n = columns();
	int row = n * 96 + (n - 1) * 16;
	return (struct box){ width / 2 - row / 2 + i * 112, 224, 96, 80 };
}

static struct box tile_box(int width, int i)
{
	struct box c = column_box(width, i);
	return (struct box){ c.x + 20, c.y, 56, 56 };
}

static struct box remove_box(int width, int i)
{
	struct box t = tile_box(width, i);
	return (struct box){ t.x + t.w - 13, t.y - 5, 18, 18 };
}

/* A card's title broken into at most two lines that fit 200 px. */
static int title_lines(const char *title, size_t *first)
{
	size_t len = strlen(title);
	int used;
	size_t fit = zx_text_fit(ZX_SANS_SEMIBOLD, 13, title, len, 200, &used);
	if (fit >= len) {
		*first = len;
		return 1;
	}
	size_t brk = fit;
	while (brk > 0 && title[brk] != ' ')
		brk--;
	*first = brk > 0 ? brk : fit;
	return 2;
}

static int shown_recent(void)
{
	load_recent();
	return recent_count < 3 ? recent_count : 3;
}

static struct box card_box(int width, int i)
{
	size_t first;
	int lines = title_lines(recents[i].title, &first);
	return (struct box){ width / 2 - 360 + i * 244, 364, 232, 158 + 20 * lines };
}

static int hit(struct gui_window *gw, int x, int y)
{
	int width = fbtk_get_width(gw->browser);
	int n = columns();

	if (in_box((struct box){ width / 2 - 280, 148, 560, 48 }, x, y))
		return NT_FIELD;
	for (int i = 0; i < n; i++) {
		if (i < shortcut_count && gw->newtab_hover / 100 * 100 != NT_NONE &&
				(gw->newtab_hover == NT_TILE + i || gw->newtab_hover == NT_REMOVE + i) &&
				in_box(remove_box(width, i), x, y))
			return NT_REMOVE + i;
		if (in_box(column_box(width, i), x, y))
			return i < shortcut_count ? NT_TILE + i : NT_ADD;
	}
	for (int i = 0; i < shown_recent(); i++) {
		if (in_box(card_box(width, i), x, y))
			return NT_CARD + i;
	}
	return NT_NONE;
}

/* ---- drawing ---------------------------------------------------------------------------- */

static void text_box(nsfb_t *nsfb, enum zx_face face, float px, int x, int y, int h, int w,
		const char *text, colour c)
{
	int ascent, descent;
	zx_text_metrics(face, px, &ascent, &descent);
	zx_text_draw_clipped(nsfb, face, px, x, y + (h - ascent - descent + 1) / 2 + ascent, w, text, c);
}

static void text_centred(nsfb_t *nsfb, enum zx_face face, float px, int x, int y, int h, int w,
		const char *text, colour c)
{
	int tw = zx_text_width(face, px, text, strlen(text));
	if (tw > w)
		tw = w;
	text_box(nsfb, face, px, x + (w - tw) / 2, y, h, w, text, c);
}

static colour tile_tint(const struct zx_theme *t, int i)
{
	const colour tints[] = { t->accent_soft, t->success_bg, t->accent_soft, t->warning_bg, t->violet_soft };
	return tints[i % 5];
}

static void load_thumb(struct recent *r)
{
	char path[512], dir[512];
	FILE *fp;

	if (r->tried || r->thumb[0] == 0)
		return;
	r->tried = true;
	snprintf(path, sizeof(path), "%s/%s", dir_path("thumbs", dir, sizeof(dir)), r->thumb);
	fp = fopen(path, "rb");
	if (fp == NULL)
		return;
	r->pixels = malloc(THUMB_W * THUMB_H * 4);
	if (r->pixels != NULL && fread(r->pixels, 1, THUMB_W * THUMB_H * 4, fp) != THUMB_W * THUMB_H * 4) {
		free(r->pixels);
		r->pixels = NULL;
	}
	fclose(fp);
}

/* A picture for a page with none: the design's placeholder, hills and a sun. */
static void placeholder(nsfb_t *nsfb, int x, int y, int i, colour card)
{
	const struct zx_theme *t = zx_theme();
	const colour bg[] = { t->success_bg, t->warning_bg, t->violet_soft };
	const colour hill[] = { t->app_green, t->app_orange, t->app_violet };
	const colour sun[] = { t->warning, t->secondary, t->warning };
	nsfb_bbox_t clip, old;

	zx_rrect(nsfb, x, y, THUMB_W, THUMB_H, 8, bg[i % 3], 255);
	nsfb_plot_get_clip(nsfb, &old);
	clip = (nsfb_bbox_t){ x, y, x + THUMB_W, y + THUMB_H };
	if (clip.x0 < old.x0) clip.x0 = old.x0;
	if (clip.y0 < old.y0) clip.y0 = old.y0;
	if (clip.x1 > old.x1) clip.x1 = old.x1;
	if (clip.y1 > old.y1) clip.y1 = old.y1;
	nsfb_plot_set_clip(nsfb, &clip);
	int sx = i % 3 == 1 ? 162 : 146;
	zx_rrect(nsfb, x + sx, y + 15, 21, 21, 10.5f, sun[i % 3], 255);
	zx_triangle(nsfb, x - 10, y + 110, x + 84, y + 43, x + 177, y + 110, hill[i % 3]);
	zx_triangle(nsfb, x + 83, y + 110, x + 166, y + 58, x + 249, y + 110, hill[i % 3]);
	zx_round_corners(nsfb, x, y, THUMB_W, THUMB_H, 8, card);
	nsfb_plot_set_clip(nsfb, &old);
}

void zx_newtab_redraw(struct gui_window *gw, nsfb_t *nsfb, int x, int y, int w, int h)
{
	const struct zx_theme *t = zx_theme();
	int cx = x + w / 2;

	zx_fill(nsfb, x, y, w, h, t->surface, 255);
	zx_icon(nsfb, &zx_icon_mark48, cx - 24, y + 72, t->text);

	/* the search field */
	int fx = cx - 280, fy = y + 148;
	zx_rrect(nsfb, fx, fy, 560, 48, 24, t->surface, 255);
	zx_rrect_stroke(nsfb, fx, fy, 560, 48, 24,
			gw->newtab_hover == NT_FIELD ? t->control : t->border, 255);
	zx_icon(nsfb, &zx_icon_search16, fx + 13, fy + 16, t->secondary);
	zx_rrect(nsfb, fx + 493, fy + 14, 54, 20, 4, t->subtle, 255);
	zx_rrect_stroke(nsfb, fx + 493, fy + 14, 54, 20, 4, t->border, 255);
	text_centred(nsfb, ZX_MONO, 11, fx + 493, fy + 14, 20, 54, "Ctrl L", t->strong);

	/* the shortcuts */
	int n = columns();
	for (int i = 0; i < n; i++) {
		struct box c = column_box(w, i), tile = tile_box(w, i);
		bool add = i >= shortcut_count;
		bool hot = gw->newtab_hover == (add ? NT_ADD : NT_TILE + i) || gw->newtab_hover == NT_REMOVE + i;

		zx_rrect(nsfb, x + tile.x, y + tile.y, 56, 56, 14, add ? t->subtle : tile_tint(t, i), 255);
		zx_rrect_stroke(nsfb, x + tile.x, y + tile.y, 56, 56, 14, hot ? t->control : t->quiet, 255);
		if (add) {
			zx_icon_in(nsfb, &zx_icon_plus20, x + tile.x, y + tile.y, 56, 56, t->strong);
			text_centred(nsfb, ZX_SANS_MEDIUM, 12, x + c.x, y + c.y + 64, 16, 96, "Add", t->strong);
			continue;
		}
		char letter[2] = { '?', 0 };
		for (const char *s = shortcuts[i].title; *s; s++) {
			if (isalnum((unsigned char)*s)) {
				letter[0] = (char)toupper((unsigned char)*s);
				break;
			}
		}
		text_centred(nsfb, ZX_SANS_SEMIBOLD, 18, x + tile.x, y + tile.y + 16, 24, 56, letter, t->text);
		text_centred(nsfb, ZX_SANS_MEDIUM, 12, x + c.x, y + c.y + 64, 16, 96, shortcuts[i].title, t->strong);
		if (hot) {
			struct box r = remove_box(w, i);
			zx_rrect(nsfb, x + r.x, y + r.y, r.w, r.h, 9, t->surface, 255);
			zx_rrect_stroke(nsfb, x + r.x, y + r.y, r.w, r.h, 9,
					gw->newtab_hover == NT_REMOVE + i ? t->control : t->border, 255);
			zx_icon_in(nsfb, &zx_icon_x12, x + r.x, y + r.y, r.w, r.h, t->strong);
		}
	}

	/* pick up where you left off */
	int cards = shown_recent();
	if (cards == 0)
		return;
	text_box(nsfb, ZX_SANS_SEMIBOLD, 14, cx - 360, y + 332, 20, 400, "Pick up where you left off", t->text);
	for (int i = 0; i < cards; i++) {
		struct recent *r = &recents[i];
		struct box b = card_box(w, i);
		int bx = x + b.x, by = y + b.y;
		size_t first;
		int lines = title_lines(r->title, &first);
		char host[128];

		zx_rrect(nsfb, bx, by, b.w, b.h, 12, t->surface, 255);
		zx_rrect_stroke(nsfb, bx, by, b.w, b.h, 12,
				gw->newtab_hover == NT_CARD + i ? t->control : t->border, 255);
		load_thumb(r);
		if (r->pixels != NULL)
			zx_picture(nsfb, r->pixels, THUMB_W * 4, THUMB_W, THUMB_H, bx + 13, by + 13, 8);
		else
			placeholder(nsfb, bx + 13, by + 13, i, t->surface);

		if (lines == 1) {
			text_box(nsfb, ZX_SANS_SEMIBOLD, 13, bx + 13, by + 119, 20, 206, r->title, t->text);
		} else {
			char line[160];
			snprintf(line, sizeof(line), "%.*s", (int)first, r->title);
			text_box(nsfb, ZX_SANS_SEMIBOLD, 13, bx + 13, by + 119, 20, 206, line, t->text);
			const char *rest = r->title + first;
			while (*rest == ' ')
				rest++;
			text_box(nsfb, ZX_SANS_SEMIBOLD, 13, bx + 13, by + 139, 20, 206, rest, t->text);
		}
		host_of(r->url, host, sizeof(host));
		text_box(nsfb, ZX_SANS, 12, bx + 13, by + 119 + lines * 20 + 10, 16, 206, host, t->secondary);
	}
}

/* ---- the search field ---------------------------------------------------------------------- */

static fbtk_callback search_input_default;

static void set_adding(struct gui_window *gw, bool adding)
{
	const struct zx_theme *t = zx_theme();
	gw->adding_shortcut = adding;
	fbtk_set_text(gw->search, "");
	fbtk_set_text_style(gw->search, 13,
			adding ? "Type the address of the shortcut, then press Enter" : "Search the web",
			OPAQUE(t->secondary), OPAQUE(t->accent));
}

static int search_enter(void *pw, char *text)
{
	struct gui_window *gw = pw;

	if (gw->adding_shortcut) {
		char url[512], title[64];
		while (*text == ' ')
			text++;
		if (*text && shortcut_count < MAX_SHORTCUTS) {
			if (strstr(text, "://") == NULL)
				snprintf(url, sizeof(url), "https://%s", text);
			else
				snprintf(url, sizeof(url), "%s", text);
			host_of(url, title, sizeof(title));
			snprintf(shortcuts[shortcut_count].title, sizeof(shortcuts[0].title), "%s", title);
			snprintf(shortcuts[shortcut_count].url, sizeof(shortcuts[0].url), "%s", url);
			shortcut_count++;
			save_shortcuts();
		}
		set_adding(gw, false);
		zx_newtab_layout(gw);
		fbtk_request_redraw(gw->browser);
		return 0;
	}
	zx_navigate_text(gw, text);
	return 0;
}

static int search_input(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	if (cbi->event != NULL && cbi->event->type == NSFB_EVENT_KEY_DOWN &&
			cbi->event->value.keycode == NSFB_KEY_ESCAPE && gw->adding_shortcut) {
		set_adding(gw, false);
		return 0;
	}
	if (cbi->event != NULL && zx_shortcut(gw, cbi->event))
		return 0;
	return search_input_default(widget, cbi);
}

static int search_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	framebuffer_set_cursor(&caret_image);
	return 0;
}

void zx_newtab_create(struct gui_window *gw)
{
	const struct zx_theme *t = zx_theme();

	gw->search = fbtk_create_writable_text(gw->window, 0, 0, 1, 20,
			OPAQUE(t->surface), OPAQUE(t->text), false, search_enter, gw);
	fbtk_set_text_style(gw->search, 13, "Search the web", OPAQUE(t->secondary), OPAQUE(t->accent));
	search_input_default = fbtk_get_handler(gw->search, FBTK_CBT_INPUT);
	fbtk_set_handler(gw->search, FBTK_CBT_INPUT, search_input, gw);
	fbtk_set_handler(gw->search, FBTK_CBT_POINTERMOVE, search_move, gw);
	zx_newtab_layout(gw);
	fbtk_set_mapping(gw->search, gw->newtab);
}

void zx_newtab_layout(struct gui_window *gw)
{
	int width = fbtk_get_width(gw->browser);
	if (gw->search != NULL)
		fbtk_set_pos_and_size(gw->search, width / 2 - 280 + 37, ZX_CHROME_H + 148 + 14, 560 - 37 - 80, 20);
}

void zx_newtab_show(struct gui_window *gw, bool shown)
{
	if (gw->search == NULL)
		return;
	if (!shown && gw->adding_shortcut)
		set_adding(gw, false);
	fbtk_set_mapping(gw->search, shown);
	gw->newtab_hover = NT_NONE;
	zx_page_layout(gw);
	fbtk_request_redraw(gw->browser);
}

void zx_newtab_focus_search(struct gui_window *gw)
{
	if (gw->search != NULL)
		fbtk_set_focus(gw->search);
}

/* ---- input ------------------------------------------------------------------------------------ */

void zx_newtab_hover(struct gui_window *gw, int x, int y)
{
	int h = hit(gw, x, y);
	framebuffer_set_cursor(h == NT_FIELD ? &caret_image : &pointer_image);
	if (h != gw->newtab_hover) {
		gw->newtab_hover = h;
		fbtk_request_redraw(gw->browser);
	}
}

void zx_newtab_leave(struct gui_window *gw)
{
	gw->newtab = false;
	gw->was_newtab = true;
	zx_newtab_show(gw, false);
}

void zx_newtab_download_started(struct gui_window *gw)
{
	if (gw == NULL || !gw->was_newtab || browser_window_has_content(gw->bw))
		return;
	gw->was_newtab = false;
	gw->newtab = true;
	gw->url_editing = false;
	fbtk_set_text(gw->url, "");
	zx_newtab_show(gw, true);
	zx_chrome_changed(gw);
}

static void go(struct gui_window *gw, const char *address)
{
	nsurl *url;
	if (nsurl_create(address, &url) != NSERROR_OK)
		return;
	zx_newtab_leave(gw);
	browser_window_navigate(gw->bw, url, NULL, BW_NAVIGATE_HISTORY, NULL, NULL, NULL);
	nsurl_unref(url);
	fbtk_set_focus(gw->browser);
	zx_chrome_changed(gw);
}

bool zx_newtab_click(struct gui_window *gw, int x, int y)
{
	int h = hit(gw, x, y);

	if (h == NT_FIELD) {
		zx_newtab_focus_search(gw);
	} else if (h == NT_ADD) {
		set_adding(gw, true);
		zx_newtab_focus_search(gw);
	} else if (h >= NT_CARD) {
		go(gw, recents[h - NT_CARD].url);
	} else if (h >= NT_REMOVE && h < NT_ADD) {
		int i = h - NT_REMOVE;
		memmove(&shortcuts[i], &shortcuts[i + 1], (shortcut_count - i - 1) * sizeof(shortcuts[0]));
		shortcut_count--;
		save_shortcuts();
		gw->newtab_hover = NT_NONE;
		zx_newtab_layout(gw);
		fbtk_request_redraw(gw->browser);
	} else if (h >= NT_TILE) {
		go(gw, shortcuts[h - NT_TILE].url);
	} else {
		return false;
	}
	return true;
}
