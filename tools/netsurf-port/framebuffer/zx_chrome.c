/*
 * Zandex browser: the tab strip, the toolbar, the popups (the menu and the
 * downloads panel) and the key shortcuts. See zx_chrome.h.
 *
 * Measurements are Figma's ("Apps · 10 Browser"), in the chrome widget:
 *   tab strip: bg/chrome, 38 high; tabs 32 high at y 6, 190 wide (fewer
 *     when many), 4 apart from x 8, top corners 8; the active one
 *     bg/surface; globe 14, title Inter Medium 12, close x 12; "+" 28x28 r 8
 *   toolbar: bg/surface, 43 high, a border/quiet line under it; buttons
 *     30x30 r 8 at x 8, 42, 76; the address pill from x 110 to 76 from the
 *     right, 30 high, r 15, bg/subtle, search icon 12, Inter 13; downloads
 *     and menu buttons at 72 and 38 from the right
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_event.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/browser_window.h"
#include "desktop/browser_history.h"
#include "desktop/searchweb.h"

#include "framebuffer/gui.h"
#include "framebuffer/fbtk.h"
#include "framebuffer/font.h"
#include "framebuffer/framebuffer.h"
#include "framebuffer/schedule.h"
#include "framebuffer/image_data.h"
#include "framebuffer/zx_draw.h"
#include "framebuffer/zx_chrome.h"

#define OPAQUE(c) (0xFF000000 | (c))

/* ---- the tab list ------------------------------------------------------------ */

#define MAX_TABS 48
static struct gui_window *tabs[MAX_TABS];
static int tab_count;
static struct gui_window *active;
static float spin;		/* the loading spinner's turn */
static bool spinning;

static void redraw_chrome(struct gui_window *gw)
{
	if (gw != NULL && gw->toolbar != NULL)
		fbtk_request_redraw(gw->toolbar);
}

int zx_tabs_count(void)
{
	return tab_count;
}

bool zx_tabs_full(void)
{
	return tab_count >= MAX_TABS;
}

struct gui_window *zx_tabs_active(void)
{
	return active;
}

static void focus_tab(struct gui_window *gw)
{
	if (gw->newtab && gw->search != NULL)
		fbtk_set_focus(gw->search);
	else
		fbtk_set_focus(gw->browser);
}

void zx_tabs_activate(struct gui_window *gw)
{
	if (gw == NULL)
		return;
	zx_popup_close();
	if (active != NULL && active != gw)
		fbtk_set_mapping(active->window, false);
	active = gw;
	fbtk_set_mapping(gw->window, true);
	fbtk_request_redraw(gw->window);
	focus_tab(gw);
}

void zx_tabs_add(struct gui_window *gw, bool activate)
{
	int at = tab_count;

	/* gui_window_create refuses a window when there is no room, so every
	 * window is a tab and the active one is always among them */
	if (tab_count >= MAX_TABS)
		return;
	/* after the active tab, as links opened in a new tab are */
	for (int i = 0; i < tab_count; i++) {
		if (tabs[i] == active && !gw->newtab)
			at = i + 1;
	}
	memmove(&tabs[at + 1], &tabs[at], (tab_count - at) * sizeof(tabs[0]));
	tabs[at] = gw;
	tab_count++;
	if (activate || active == NULL) {
		zx_tabs_activate(gw);
	} else {
		fbtk_set_mapping(gw->window, false);
		redraw_chrome(active);
	}
}

void zx_tabs_remove(struct gui_window *gw)
{
	int at = -1;

	for (int i = 0; i < tab_count; i++) {
		if (tabs[i] == gw)
			at = i;
	}
	if (at < 0) {
		/* not a tab: still never leave a pointer to it behind */
		if (gw == active)
			active = tab_count > 0 ? tabs[0] : NULL;
		return;
	}
	if (zx_popup_shown() != ZX_POPUP_NONE)
		zx_popup_close();
	memmove(&tabs[at], &tabs[at + 1], (tab_count - at - 1) * sizeof(tabs[0]));
	tab_count--;
	if (gw == active) {
		active = NULL;
		if (tab_count > 0)
			zx_tabs_activate(tabs[at < tab_count ? at : tab_count - 1]);
	} else {
		redraw_chrome(active);
	}
	if (tab_count == 0)
		fb_request_quit();
}

/*
 * Closing happens after the event that asked for it: the tab's widgets are
 * freed, and fbtk is still in one of them while it delivers the event.
 */
static void close_later(void *p)
{
	for (int i = 0; i < tab_count; i++) {
		if (tabs[i] == p) {
			browser_window_destroy(tabs[i]->bw);	/* calls gui_window_destroy */
			return;
		}
	}
}

static void close_tab(struct gui_window *gw)
{
	framebuffer_schedule(0, close_later, gw);
}

static void destroy_later(void *p)
{
	fbtk_destroy_widget(p);
}

void zx_tab_open(const char *url, bool foreground)
{
	nsurl *u = NULL;
	struct browser_window *bw;

	if (url != NULL && nsurl_create(url, &u) != NSERROR_OK)
		u = NULL;
	zx_next_window_newtab = (u == NULL);
	zx_next_window_foreground = foreground;
	browser_window_create(BW_CREATE_HISTORY | BW_CREATE_TAB | (foreground ? BW_CREATE_FOREGROUND : 0),
			u, NULL, NULL, &bw);
	zx_next_window_newtab = false;
	zx_next_window_foreground = true;
	if (u != NULL)
		nsurl_unref(u);
}

void zx_navigate_text(struct gui_window *gw, const char *text)
{
	nsurl *url;

	while (*text == ' ')
		text++;
	if (*text == 0)
		return;
	if (search_web_omni(text, SEARCH_WEB_OMNI_NONE, &url) != NSERROR_OK)
		return;
	gw->url_editing = false;
	if (gw->newtab)
		zx_newtab_leave(gw);
	browser_window_navigate(gw->bw, url, NULL, BW_NAVIGATE_HISTORY, NULL, NULL, NULL);
	nsurl_unref(url);
	fbtk_set_focus(gw->browser);
	zx_chrome_changed(gw);
}

/* ---- layout ---------------------------------------------------------------------- */

enum {
	HIT_NONE = 0,
	HIT_PLUS, HIT_BACK, HIT_FORWARD, HIT_RELOAD, HIT_URL, HIT_DOWNLOADS, HIT_MENU,
	HIT_TAB = 100,		/* + index */
	HIT_CLOSE = 200,	/* + index */
};

struct zrect {
	int x, y, w, h;
};

static bool inside(struct zrect r, int x, int y)
{
	return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static int tab_width(int width)
{
	int n = tab_count > 0 ? tab_count : 1;
	int room = width - 8 - 4 - 28 - 8;
	int w = (room - 4 * (n - 1)) / n;
	if (w > 190)
		w = 190;
	if (w < 36)
		w = 36;
	return w;
}

static struct zrect tab_rect(int width, int i)
{
	int w = tab_width(width);
	return (struct zrect){ 8 + i * (w + 4), 6, w, 32 };
}

static struct zrect close_rect(struct zrect tab)
{
	return (struct zrect){ tab.x + tab.w - 25, tab.y + 7, 18, 18 };
}

static struct zrect plus_rect(int width)
{
	struct zrect last = tab_rect(width, tab_count > 0 ? tab_count - 1 : 0);
	int x = tab_count > 0 ? last.x + last.w + 4 : 8;
	if (x > width - 36)
		x = width - 36;
	return (struct zrect){ x, 10, 28, 28 };
}

static struct zrect button_rect(int which, int width)
{
	switch (which) {
	case HIT_BACK: return (struct zrect){ 8, ZX_TABSTRIP_H + 6, 30, 30 };
	case HIT_FORWARD: return (struct zrect){ 42, ZX_TABSTRIP_H + 6, 30, 30 };
	case HIT_RELOAD: return (struct zrect){ 76, ZX_TABSTRIP_H + 6, 30, 30 };
	case HIT_URL: return (struct zrect){ 110, ZX_TABSTRIP_H + 6, width - 110 - 76, 30 };
	case HIT_DOWNLOADS: return (struct zrect){ width - 72, ZX_TABSTRIP_H + 6, 30, 30 };
	case HIT_MENU: return (struct zrect){ width - 38, ZX_TABSTRIP_H + 6, 30, 30 };
	}
	return (struct zrect){ 0, 0, 0, 0 };
}

static int hit_test(int width, int x, int y)
{
	if (y < ZX_TABSTRIP_H) {
		for (int i = 0; i < tab_count; i++) {
			struct zrect t = tab_rect(width, i);
			if (inside(t, x, y)) {
				if (t.w >= 64 && inside(close_rect(t), x, y))
					return HIT_CLOSE + i;
				return HIT_TAB + i;
			}
		}
		if (inside(plus_rect(width), x, y))
			return HIT_PLUS;
		return HIT_NONE;
	}
	static const int buttons[] = { HIT_BACK, HIT_FORWARD, HIT_RELOAD, HIT_DOWNLOADS, HIT_MENU, HIT_URL };
	for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
		if (inside(button_rect(buttons[i], width), x, y))
			return buttons[i];
	}
	return HIT_NONE;
}

/* ---- drawing --------------------------------------------------------------------- */

static const char *tab_title(struct gui_window *gw)
{
	if (gw->newtab)
		return "New tab";
	if (gw->title != NULL && gw->title[0])
		return gw->title;
	if (gw->url_text != NULL && gw->url_text[0])
		return gw->url_text;
	return "Untitled";
}

/* Text centred vertically in a box of h px, starting at x. */
static void text_mid(nsfb_t *nsfb, enum zx_face face, float px, int x, int y, int h, int width,
		const char *text, colour c)
{
	int ascent, descent;
	zx_text_metrics(face, px, &ascent, &descent);
	zx_text_draw_clipped(nsfb, face, px, x, y + (h - ascent - descent + 1) / 2 + ascent, width, text, c);
}

static void draw_tab(nsfb_t *nsfb, int ox, int oy, struct zrect r, struct gui_window *gw, bool hovered,
		int hover_close)
{
	const struct zx_theme *t = zx_theme();
	bool current = gw == active;
	int x = ox + r.x, y = oy + r.y;

	if (current) {
		zx_rrect4(nsfb, x, y, r.w, r.h, 8, 8, 0, 0, t->surface, 255);
	} else if (hovered) {
		zx_rrect4(nsfb, x, y, r.w, r.h, 8, 8, 0, 0, t->subtle, 255);
	}
	if (gw->loading) {
		zx_arc(nsfb, x + 17, y + 16, 5.5f, 1.6f, spin, 0.7f, t->accent);
	} else {
		/* the browser's colour (app/teal) on the tab in front */
		zx_icon(nsfb, &zx_icon_globe14, x + 10, y + 9, current ? t->app_teal : t->secondary);
	}
	int title_w = r.w - 32 - (r.w >= 64 ? 28 : 6);
	if (title_w > 8) {
		text_mid(nsfb, ZX_SANS_MEDIUM, 12, x + 32, y + 8, 16, title_w, tab_title(gw),
				current ? t->text : t->secondary);
	}
	if (r.w >= 64) {
		struct zrect c = close_rect(r);
		if (hover_close)
			zx_rrect(nsfb, ox + c.x, oy + c.y, c.w, c.h, 4, current ? t->subtle : t->border, 255);
		zx_icon_in(nsfb, &zx_icon_x12, ox + c.x, oy + c.y, c.w, c.h,
				hover_close ? t->strong : t->secondary);
	}
}

static void draw_button(nsfb_t *nsfb, int ox, int oy, struct zrect r, const struct zx_icon *icon,
		bool enabled, bool hovered, bool soft)
{
	const struct zx_theme *t = zx_theme();
	colour ink = enabled ? t->strong : t->disabled;

	if (soft) {
		zx_rrect(nsfb, ox + r.x, oy + r.y, r.w, r.h, 8, t->accent_soft, 255);
		ink = t->accent_soft_text;
	} else if (hovered && enabled) {
		zx_rrect(nsfb, ox + r.x, oy + r.y, r.w, r.h, 8, t->subtle, 255);
	}
	zx_icon_in(nsfb, icon, ox + r.x, oy + r.y, r.w, r.h, ink);
}

static int chrome_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	const struct zx_theme *t = zx_theme();
	nsfb_t *nsfb = fbtk_get_nsfb(widget);
	nsfb_bbox_t bbox;
	int width = fbtk_get_width(widget);

	fbtk_get_bbox(widget, &bbox);
	nsfb_claim(nsfb, &bbox);
	int ox = bbox.x0, oy = bbox.y0;

	/* tab strip */
	zx_fill(nsfb, ox, oy, width, ZX_TABSTRIP_H, t->chrome, 255);
	for (int i = 0; i < tab_count; i++) {
		struct zrect r = tab_rect(width, i);
		draw_tab(nsfb, ox, oy, r, tabs[i], gw->hover == HIT_TAB + i || gw->hover == HIT_CLOSE + i,
				gw->hover == HIT_CLOSE + i);
	}
	struct zrect plus = plus_rect(width);
	if (gw->hover == HIT_PLUS)
		zx_rrect(nsfb, ox + plus.x, oy + plus.y, plus.w, plus.h, 8, t->subtle, 255);
	zx_icon_in(nsfb, &zx_icon_plus16, ox + plus.x, oy + plus.y, plus.w, plus.h, t->strong);

	/* toolbar */
	zx_fill(nsfb, ox, oy + ZX_TABSTRIP_H, width, ZX_TOOLBAR_H - 1, t->surface, 255);
	zx_fill(nsfb, ox, oy + ZX_CHROME_H - 1, width, 1, t->quiet, 255);
	bool back = gw->bw != NULL && browser_window_back_available(gw->bw);
	bool forward = gw->bw != NULL && browser_window_forward_available(gw->bw);
	draw_button(nsfb, ox, oy, button_rect(HIT_BACK, width), &zx_icon_back16, back,
			gw->hover == HIT_BACK, false);
	draw_button(nsfb, ox, oy, button_rect(HIT_FORWARD, width), &zx_icon_forward16, forward,
			gw->hover == HIT_FORWARD, false);
	draw_button(nsfb, ox, oy, button_rect(HIT_RELOAD, width),
			gw->loading ? &zx_icon_stop16 : &zx_icon_reload16, !gw->newtab,
			gw->hover == HIT_RELOAD, false);

	struct zrect url = button_rect(HIT_URL, width);
	zx_rrect(nsfb, ox + url.x, oy + url.y, url.w, url.h, 15, t->subtle, 255);
	zx_icon(nsfb, &zx_icon_search12, ox + url.x + 12, oy + url.y + 9, t->secondary);

	bool panel = zx_popup_shown() == ZX_POPUP_DOWNLOADS;
	draw_button(nsfb, ox, oy, button_rect(HIT_DOWNLOADS, width), &zx_icon_download16, true,
			gw->hover == HIT_DOWNLOADS, panel || zx_downloads_active());
	draw_button(nsfb, ox, oy, button_rect(HIT_MENU, width), &zx_icon_more16, true,
			gw->hover == HIT_MENU || zx_popup_shown() == ZX_POPUP_MENU, false);

	nsfb_update(nsfb, &bbox);
	/* the address field sits on the pill just drawn: draw it again too */
	fbtk_request_redraw(gw->url);
	zx_popup_over_redrawn(gw);
	return 0;
}

static void spin_tick(void *p)
{
	bool any = false;
	spin += 0.06f;
	if (spin >= 1.0f)
		spin -= 1.0f;
	for (int i = 0; i < tab_count; i++) {
		if (tabs[i]->loading)
			any = true;
	}
	spinning = any;
	if (any) {
		redraw_chrome(active);
		framebuffer_schedule(60, spin_tick, NULL);
	}
}

void zx_chrome_changed(struct gui_window *gw)
{
	bool any = false;
	for (int i = 0; i < tab_count; i++) {
		if (tabs[i]->loading)
			any = true;
	}
	if (any && !spinning) {
		spinning = true;
		framebuffer_schedule(60, spin_tick, NULL);
	}
	/* the tab strip is every tab's; only the active one is shown */
	redraw_chrome(active);
	if (gw != active)
		redraw_chrome(gw);
}

/* ---- input ------------------------------------------------------------------------ */

static void set_hover(struct gui_window *gw, int hover)
{
	if (gw->hover != hover) {
		gw->hover = hover;
		redraw_chrome(gw);
	}
}

static int chrome_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	set_hover(gw, hit_test(fbtk_get_width(widget), cbi->x, cbi->y));
	framebuffer_set_cursor(&pointer_image);
	return 0;
}

static int chrome_leave(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	set_hover(cbi->context, HIT_NONE);
	return 0;
}

static int chrome_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	int hit = hit_test(fbtk_get_width(widget), cbi->x, cbi->y);
	int button = cbi->event->value.keycode;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	if (button == NSFB_KEY_MOUSE_2 && hit >= HIT_TAB) {
		/* the middle button closes a tab */
		int i = hit >= HIT_CLOSE ? hit - HIT_CLOSE : hit - HIT_TAB;
		close_tab(tabs[i]);
		return 1;
	}
	if (button != NSFB_KEY_MOUSE_1)
		return 0;

	if (hit >= HIT_CLOSE) {
		close_tab(tabs[hit - HIT_CLOSE]);
	} else if (hit >= HIT_TAB) {
		zx_tabs_activate(tabs[hit - HIT_TAB]);
	} else switch (hit) {
	case HIT_PLUS:
		zx_tab_open(NULL, true);
		break;
	case HIT_BACK:
		if (browser_window_back_available(gw->bw))
			browser_window_history_back(gw->bw, false);
		break;
	case HIT_FORWARD:
		if (browser_window_forward_available(gw->bw))
			browser_window_history_forward(gw->bw, false);
		break;
	case HIT_RELOAD:
		if (gw->loading)
			browser_window_stop(gw->bw);
		else if (!gw->newtab)
			browser_window_reload(gw->bw, true);
		break;
	case HIT_URL:
		fbtk_set_focus(gw->url);
		break;
	case HIT_DOWNLOADS:
		if (zx_popup_shown() == ZX_POPUP_DOWNLOADS)
			zx_popup_close();
		else
			zx_popup_open(gw, ZX_POPUP_DOWNLOADS);
		break;
	case HIT_MENU:
		if (zx_popup_shown() == ZX_POPUP_MENU)
			zx_popup_close();
		else
			zx_popup_open(gw, ZX_POPUP_MENU);
		break;
	}
	return 1;
}

static int url_enter(void *pw, char *text)
{
	zx_navigate_text(pw, text);
	return 0;
}

/* The address field's keys: shortcuts first, then the field's own. */
static fbtk_callback url_input_default;

static int url_input(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	if (cbi->event != NULL && zx_shortcut(gw, cbi->event))
		return 0;
	if (cbi->event != NULL && cbi->event->type == NSFB_EVENT_KEY_DOWN)
		gw->url_editing = true;
	return url_input_default(widget, cbi);
}

static int url_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	framebuffer_set_cursor(&caret_image);
	return 0;
}

/* The theme: Settings writes ~/.config/theme.json; follow it as the
 * desktop does (read every 1.5 s, compared with what was read before). */
static char theme_text[4096];

static bool theme_file_changed(void)
{
	char path[512], text[sizeof(theme_text)];
	const char *home = getenv("HOME");
	FILE *fp;
	size_t n = 0;

	snprintf(path, sizeof(path), "%s/.config/theme.json", home && *home ? home : "/root");
	fp = fopen(path, "rb");
	if (fp != NULL) {
		n = fread(text, 1, sizeof(text) - 1, fp);
		fclose(fp);
	}
	text[n] = 0;
	if (strcmp(text, theme_text) == 0)
		return false;
	memcpy(theme_text, text, n + 1);
	return true;
}

static void theme_watch(void *p)
{
	if (theme_file_changed()) {
		zx_theme_reload();
		for (int i = 0; i < tab_count; i++)
			zx_window_restyle(tabs[i]);
		if (zx_popup_shown() != ZX_POPUP_NONE)
			zx_popup_close();
	}
	framebuffer_schedule(1500, theme_watch, NULL);
}

void zx_chrome_create(struct gui_window *gw)
{
	static bool watching;
	if (!watching) {
		watching = true;
		theme_file_changed();	/* what the theme was read from */
		framebuffer_schedule(1500, theme_watch, NULL);
	}
	const struct zx_theme *t = zx_theme();
	int width = fbtk_get_width(gw->window);
	struct zrect url = button_rect(HIT_URL, width);

	gw->toolbar = fbtk_create_user(gw->window, 0, 0, 0, ZX_CHROME_H, gw);
	fbtk_set_handler(gw->toolbar, FBTK_CBT_REDRAW, chrome_redraw, gw);
	fbtk_set_handler(gw->toolbar, FBTK_CBT_CLICK, chrome_click, gw);
	fbtk_set_handler(gw->toolbar, FBTK_CBT_POINTERMOVE, chrome_move, gw);
	fbtk_set_handler(gw->toolbar, FBTK_CBT_POINTERLEAVE, chrome_leave, gw);

	gw->url = fbtk_create_writable_text(gw->window, url.x + 32, url.y + 5, url.w - 44, 20,
			OPAQUE(t->subtle), OPAQUE(t->text), false, url_enter, gw);
	fbtk_set_text_style(gw->url, 13, "Search or type an address", OPAQUE(t->secondary),
			OPAQUE(t->accent));
	url_input_default = fbtk_get_handler(gw->url, FBTK_CBT_INPUT);
	fbtk_set_handler(gw->url, FBTK_CBT_INPUT, url_input, gw);
	fbtk_set_handler(gw->url, FBTK_CBT_POINTERMOVE, url_move, gw);
}

void zx_chrome_resize(struct gui_window *gw)
{
	int width = fbtk_get_width(gw->window);
	struct zrect url = button_rect(HIT_URL, width);

	fbtk_set_pos_and_size(gw->toolbar, 0, 0, 0, ZX_CHROME_H);
	fbtk_set_pos_and_size(gw->url, url.x + 32, url.y + 5, url.w - 44, 20);
	redraw_chrome(gw);
}

/* ---- shortcuts --------------------------------------------------------------------- */

static bool ctrl_down, shift_down, alt_down;

static void zoom(struct gui_window *gw, float by, bool absolute)
{
	if (gw->bw != NULL && !gw->newtab)
		browser_window_set_scale(gw->bw, by, absolute);
}

bool zx_shortcut(struct gui_window *gw, nsfb_event_t *event)
{
	int key = event->value.keycode;
	bool down = event->type == NSFB_EVENT_KEY_DOWN;

	if (event->type != NSFB_EVENT_KEY_DOWN && event->type != NSFB_EVENT_KEY_UP)
		return false;
	switch (key) {
	case NSFB_KEY_LCTRL: case NSFB_KEY_RCTRL:
		ctrl_down = down;
		return false;
	case NSFB_KEY_LSHIFT: case NSFB_KEY_RSHIFT:
		shift_down = down;
		return false;
	case NSFB_KEY_LALT: case NSFB_KEY_RALT:
		alt_down = down;
		return false;
	default:
		break;
	}
	if (!down)
		return false;

	if (key == NSFB_KEY_ESCAPE && zx_popup_shown() != ZX_POPUP_NONE) {
		zx_popup_close();
		return true;
	}
	if (key == NSFB_KEY_F5) {
		if (!gw->newtab)
			browser_window_reload(gw->bw, true);
		return true;
	}
	if (alt_down && !ctrl_down) {
		if (key == NSFB_KEY_LEFT && browser_window_back_available(gw->bw)) {
			browser_window_history_back(gw->bw, false);
			return true;
		}
		if (key == NSFB_KEY_RIGHT && browser_window_forward_available(gw->bw)) {
			browser_window_history_forward(gw->bw, false);
			return true;
		}
		return false;
	}
	if (!ctrl_down)
		return false;

	switch (key) {
	case NSFB_KEY_t:
		zx_tab_open(NULL, true);
		return true;
	case NSFB_KEY_w:
		close_tab(gw);
		return true;
	case NSFB_KEY_l:
		if (gw->newtab)
			zx_newtab_focus_search(gw);
		else
			fbtk_set_focus(gw->url);
		return true;
	case NSFB_KEY_r:
		if (!gw->newtab)
			browser_window_reload(gw->bw, true);
		return true;
	case NSFB_KEY_j:
		if (zx_popup_shown() == ZX_POPUP_DOWNLOADS)
			zx_popup_close();
		else
			zx_popup_open(gw, ZX_POPUP_DOWNLOADS);
		return true;
	case NSFB_KEY_TAB:
		for (int i = 0; i < tab_count; i++) {
			if (tabs[i] == gw) {
				int next = (i + (shift_down ? tab_count - 1 : 1)) % tab_count;
				zx_tabs_activate(tabs[next]);
				break;
			}
		}
		return true;
	case NSFB_KEY_EQUALS: case NSFB_KEY_PLUS:
		zoom(gw, 0.1f, false);
		return true;
	case NSFB_KEY_MINUS:
		zoom(gw, -0.1f, false);
		return true;
	case NSFB_KEY_0:
		zoom(gw, 1.0f, true);
		return true;
	default:
		if (key >= NSFB_KEY_1 && key <= NSFB_KEY_8) {
			int i = key - NSFB_KEY_1;
			if (i < tab_count)
				zx_tabs_activate(tabs[i]);
			return true;
		}
		if (key == NSFB_KEY_9 && tab_count > 0) {
			zx_tabs_activate(tabs[tab_count - 1]);
			return true;
		}
		break;
	}
	return false;
}

/* ---- popups ------------------------------------------------------------------------ */

#define POP_SIDE 24
#define POP_TOP 8
#define POP_BOTTOM 32

static struct {
	enum zx_popup which;
	struct gui_window *gw;
	fbtk_widget_t *win;
	fbtk_widget_t *user;
	int x, y, w, h;		/* the panel, in the window */
	int wx, wy, ww, wh;	/* the popup's area (with its shadow) */
	uint8_t *under;		/* what was there, wx/wy/ww/wh, 4 bytes a pixel */
	int hover;
} pop;

enum { M_NEWTAB = 1, M_DOWNLOADS, M_ZOOMIN, M_ZOOMOUT, M_ZOOM0, M_CLOSE };
static const struct {
	const char *label, *keys;
	int action;
} menu[] = {
	{ "New tab", "Ctrl T", M_NEWTAB },
	{ "Downloads", "Ctrl J", M_DOWNLOADS },
	{ NULL, NULL, 0 },
	{ "Zoom in", "Ctrl +", M_ZOOMIN },
	{ "Zoom out", "Ctrl -", M_ZOOMOUT },
	{ "Actual size", "Ctrl 0", M_ZOOM0 },
	{ NULL, NULL, 0 },
	{ "Close tab", "Ctrl W", M_CLOSE },
};
#define MENU_COUNT (int)(sizeof(menu) / sizeof(menu[0]))
#define MENU_W 232
#define MENU_ITEM 32
#define MENU_GAP 9

static int menu_height(void)
{
	int h = 12;
	for (int i = 0; i < MENU_COUNT; i++)
		h += menu[i].label ? MENU_ITEM : MENU_GAP;
	return h;
}

/* The menu item at y in the panel, or -1. */
static int menu_at(int y)
{
	int at = 6;
	for (int i = 0; i < MENU_COUNT; i++) {
		int h = menu[i].label ? MENU_ITEM : MENU_GAP;
		if (y >= at && y < at + h)
			return menu[i].label ? i : -1;
		at += h;
	}
	return -1;
}

static void menu_draw(nsfb_t *nsfb, int x, int y)
{
	const struct zx_theme *t = zx_theme();
	int at = y + 6;
	for (int i = 0; i < MENU_COUNT; i++) {
		if (menu[i].label == NULL) {
			zx_fill(nsfb, x + 12, at + 4, MENU_W - 24, 1, t->quiet, 255);
			at += MENU_GAP;
			continue;
		}
		if (pop.hover == i)
			zx_rrect(nsfb, x + 6, at, MENU_W - 12, MENU_ITEM, 6, t->subtle, 255);
		text_mid(nsfb, ZX_SANS, 13, x + 18, at, MENU_ITEM, MENU_W - 110, menu[i].label, t->text);
		int kw = zx_text_width(ZX_MONO, 11, menu[i].keys, strlen(menu[i].keys));
		text_mid(nsfb, ZX_MONO, 11, x + MENU_W - 18 - kw, at, MENU_ITEM, kw + 2, menu[i].keys, t->secondary);
		at += MENU_ITEM;
	}
}

static int panel_height(void)
{
	return pop.which == ZX_POPUP_MENU ? menu_height() : zx_downloads_panel_height();
}

static void pop_redraw_request(void)
{
	if (pop.user != NULL)
		fbtk_request_redraw(pop.user);
}

static int pop_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	const struct zx_theme *t = zx_theme();
	nsfb_t *nsfb = fbtk_get_nsfb(widget);
	nsfb_bbox_t bbox;
	uint8_t *fb;
	int stride;

	fbtk_get_bbox(widget, &bbox);
	nsfb_claim(nsfb, &bbox);

	/* what was under the popup, then the shadow and the panel on it */
	if (pop.under != NULL && nsfb_get_buffer(nsfb, &fb, &stride) == 0) {
		nsfb_bbox_t clip;
		nsfb_plot_get_clip(nsfb, &clip);
		for (int row = 0; row < pop.wh; row++) {
			int y = pop.wy + row;
			if (y < clip.y0 || y >= clip.y1)
				continue;
			int x0 = pop.wx > clip.x0 ? pop.wx : clip.x0;
			int x1 = pop.wx + pop.ww < clip.x1 ? pop.wx + pop.ww : clip.x1;
			if (x1 > x0)
				memcpy(fb + (size_t)y * stride + (size_t)x0 * 4,
						pop.under + ((size_t)row * pop.ww + (x0 - pop.wx)) * 4,
						(size_t)(x1 - x0) * 4);
		}
	}
	pop.h = panel_height();
	zx_shadow(nsfb, pop.x, pop.y, pop.w, pop.h, 12, 24, 8, t->dark ? 110 : 34);
	zx_shadow(nsfb, pop.x, pop.y, pop.w, pop.h, 12, 3, 1, t->dark ? 60 : 22);
	zx_rrect(nsfb, pop.x, pop.y, pop.w, pop.h, 12, t->overlay, 255);
	zx_rrect_stroke(nsfb, pop.x, pop.y, pop.w, pop.h, 12, t->overlay_border, 255);
	if (pop.which == ZX_POPUP_MENU)
		menu_draw(nsfb, pop.x, pop.y);
	else
		zx_downloads_draw(nsfb, pop.x, pop.y, pop.w);

	nsfb_update(nsfb, &bbox);
	return 0;
}

static void menu_do(int action)
{
	struct gui_window *gw = pop.gw;
	zx_popup_close();
	switch (action) {
	case M_NEWTAB: zx_tab_open(NULL, true); break;
	case M_DOWNLOADS: zx_popup_open(gw, ZX_POPUP_DOWNLOADS); break;
	case M_ZOOMIN: zoom(gw, 0.1f, false); break;
	case M_ZOOMOUT: zoom(gw, -0.1f, false); break;
	case M_ZOOM0: zoom(gw, 1.0f, true); break;
	case M_CLOSE: close_tab(gw); break;
	}
}

static int pop_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int x = cbi->x + pop.wx - pop.x, y = cbi->y + pop.wy - pop.y;

	if (cbi->event->type != NSFB_EVENT_KEY_UP || cbi->event->value.keycode != NSFB_KEY_MOUSE_1)
		return 1;
	if (x < 0 || y < 0 || x >= pop.w || y >= pop.h) {
		zx_popup_close();	/* a click beside it */
		return 1;
	}
	if (pop.which == ZX_POPUP_MENU) {
		int i = menu_at(y);
		if (i >= 0)
			menu_do(menu[i].action);
	} else if (zx_downloads_click(x, y)) {
		pop_redraw_request();
	}
	return 1;
}

static int pop_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int x = cbi->x + pop.wx - pop.x, y = cbi->y + pop.wy - pop.y;
	bool in = x >= 0 && y >= 0 && x < pop.w && y < pop.h;

	framebuffer_set_cursor(&pointer_image);
	if (pop.which == ZX_POPUP_MENU) {
		int hover = in ? menu_at(y) : -1;
		if (hover != pop.hover) {
			pop.hover = hover;
			pop_redraw_request();
		}
	} else {
		zx_downloads_hover(in ? x : -1, in ? y : -1);
	}
	return 0;
}

static int pop_leave(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (pop.which == ZX_POPUP_MENU) {
		pop.hover = -1;
		pop_redraw_request();
	} else {
		zx_downloads_hover(-1, -1);
	}
	return 0;
}

void zx_popup_open(struct gui_window *gw, enum zx_popup which)
{
	int width = fbtk_get_width(gw->window), height = fbtk_get_height(gw->window);
	nsfb_t *nsfb = fbtk_get_nsfb(gw->window);
	uint8_t *fb;
	int stride, max_h;

	zx_popup_close();
	pop.which = which;
	pop.gw = gw;
	pop.hover = -1;
	if (which == ZX_POPUP_MENU) {
		pop.w = MENU_W;
		pop.x = width - 8 - MENU_W;
		max_h = menu_height();
	} else {
		pop.w = 360;
		pop.x = width - 47 - 360;
		max_h = 51 + 5 * 66 + 9;
	}
	pop.y = ZX_CHROME_H;
	pop.h = which == ZX_POPUP_MENU ? max_h : zx_downloads_panel_height();
	if (pop.x < 8)
		pop.x = 8;

	pop.wx = pop.x - POP_SIDE;
	pop.wy = pop.y - POP_TOP;
	pop.ww = pop.w + 2 * POP_SIDE;
	pop.wh = max_h + POP_TOP + POP_BOTTOM;
	if (pop.wx + pop.ww > width)
		pop.ww = width - pop.wx;
	if (pop.wy + pop.wh > height)
		pop.wh = height - pop.wy;

	/* keep what is under it: its shadow is drawn on that */
	free(pop.under);
	pop.under = malloc((size_t)pop.ww * pop.wh * 4);
	if (pop.under != NULL && nsfb_get_buffer(nsfb, &fb, &stride) == 0) {
		for (int row = 0; row < pop.wh; row++)
			memcpy(pop.under + (size_t)row * pop.ww * 4,
					fb + (size_t)(pop.wy + row) * stride + (size_t)pop.wx * 4,
					(size_t)pop.ww * 4);
	}

	pop.win = fbtk_create_window(fbtk, pop.wx, pop.wy, pop.ww, pop.wh, 0);
	pop.user = fbtk_create_user(pop.win, 0, 0, 0, 0, NULL);
	fbtk_set_handler(pop.user, FBTK_CBT_REDRAW, pop_redraw, NULL);
	fbtk_set_handler(pop.user, FBTK_CBT_CLICK, pop_click, NULL);
	fbtk_set_handler(pop.user, FBTK_CBT_POINTERMOVE, pop_move, NULL);
	fbtk_set_handler(pop.user, FBTK_CBT_POINTERLEAVE, pop_leave, NULL);
	fbtk_set_mapping(pop.win, true);
	redraw_chrome(gw);
}

void zx_popup_close(void)
{
	struct gui_window *gw = pop.gw;

	if (pop.which == ZX_POPUP_NONE)
		return;
	pop.which = ZX_POPUP_NONE;
	if (pop.win != NULL) {
		/* not now: this may be the popup's own click */
		fbtk_set_mapping(pop.win, false);
		framebuffer_schedule(0, destroy_later, pop.win);
	}
	pop.win = NULL;
	pop.user = NULL;
	free(pop.under);
	pop.under = NULL;
	pop.gw = NULL;
	if (gw != NULL) {
		/* what it covered */
		zx_page_invalidate(gw, pop.wx, pop.wy, pop.wx + pop.ww, pop.wy + pop.wh);
		redraw_chrome(gw);
	}
}

void zx_popup_changed(void)
{
	if (pop.which != ZX_POPUP_NONE) {
		/* a panel that grew past what was kept: open it again */
		int h = panel_height();
		if (h + POP_TOP + POP_BOTTOM > pop.wh && pop.which == ZX_POPUP_DOWNLOADS) {
			zx_popup_open(pop.gw, pop.which);
			return;
		}
		pop_redraw_request();
	}
	redraw_chrome(active);
}

enum zx_popup zx_popup_shown(void)
{
	return pop.which;
}

/* The page or the chrome under a popup was drawn: draw the popup again. */
void zx_popup_over_redrawn(struct gui_window *gw)
{
	if (pop.which != ZX_POPUP_NONE && pop.gw == gw)
		pop_redraw_request();
}

/* ---- programs ---------------------------------------------------------------------- */

void zx_spawn(const char *path, const char *arg)
{
	pid_t pid;

	/* reap the ones started before */
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
	pid = fork();
	if (pid == 0) {
		execl(path, path, arg, (char *)NULL);
		_exit(127);
	}
}
