/*
 * Zandex browser: the Figma "Apps · 10 Browser" design on NetSurf's
 * framebuffer frontend.
 *
 * Each tab is a gui_window (a full-size fbtk window); the active one is
 * mapped, the others are not. Every window draws the same tab strip (the
 * tab list is shared) above its own toolbar:
 *
 *   tab strip 38 px | toolbar 43 px | the page (or the new tab page)
 *
 * zx_chrome.c: tabs, toolbar, popups (the menu, the downloads panel),
 *              shortcuts
 * zx_newtab.c: the new tab page, its shortcuts and recent pages
 * zx_downloads.c: NetSurf's download table, into ~/Downloads
 */

#ifndef ZX_CHROME_H
#define ZX_CHROME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <libnsfb.h>
#include <libnsfb_event.h>

struct gui_window;
struct browser_window;
struct fbtk_widget_s;

#define ZX_TABSTRIP_H 38
#define ZX_TOOLBAR_H 43
#define ZX_CHROME_H (ZX_TABSTRIP_H + ZX_TOOLBAR_H)
#define ZX_SCROLL_W 10		/* the page's scroll bars */

/* ---- zx_chrome.c ----------------------------------------------------------- */

/* Makes the chrome widget (gw->toolbar) and the address field (gw->url). */
void zx_chrome_create(struct gui_window *gw);
void zx_chrome_resize(struct gui_window *gw);

/* Redraws the chrome of the active tab (tabs, buttons, the address). */
void zx_chrome_changed(struct gui_window *gw);

/* The tab list. */
void zx_tabs_add(struct gui_window *gw, bool activate);
void zx_tabs_remove(struct gui_window *gw);
void zx_tabs_activate(struct gui_window *gw);
struct gui_window *zx_tabs_active(void);
int zx_tabs_count(void);
bool zx_tabs_full(void);	/* no room for another tab (gui.c refuses it) */

/* Opens a tab: url NULL for the new tab page. */
void zx_tab_open(const char *url, bool foreground);

/* Goes to text typed in the address bar or a search field (a search when
 * it is not an address). */
void zx_navigate_text(struct gui_window *gw, const char *text);

/* Key shortcuts; true when the key was one (and is used up). */
bool zx_shortcut(struct gui_window *gw, nsfb_event_t *event);

/* Popups over the page. */
enum zx_popup { ZX_POPUP_NONE, ZX_POPUP_MENU, ZX_POPUP_DOWNLOADS };
void zx_popup_open(struct gui_window *gw, enum zx_popup which);
void zx_popup_close(void);
void zx_popup_changed(void);		/* its contents changed */
enum zx_popup zx_popup_shown(void);

/* The page or the chrome under a popup was drawn again. */
void zx_popup_over_redrawn(struct gui_window *gw);

/* Starts a program (fork and exec), not waiting for it. */
void zx_spawn(const char *path, const char *arg);

/* ---- gui.c --------------------------------------------------------------------- */

/* How the next gui_window is made (zx_tab_open sets these). */
extern bool zx_next_window_newtab;
extern bool zx_next_window_foreground;

/* Redraws what is at x0, y0 .. x1, y1 of a tab's window (page and chrome). */
void zx_page_invalidate(struct gui_window *gw, int x0, int y0, int x1, int y1);

/* The toolkit's root widget (gui.c). */
extern struct fbtk_widget_s *fbtk;

/* The theme changed: a tab's widgets in its colours. */
void zx_window_restyle(struct gui_window *gw);

/* Lays out the page and its scroll bars again (none on the new tab page,
 * a horizontal one only when the page is wider than the window). */
void zx_page_layout(struct gui_window *gw);

/* Ends the browser when its event loop comes round. */
void fb_request_quit(void);

/* ---- zx_newtab.c ----------------------------------------------------------- */

void zx_newtab_create(struct gui_window *gw);	/* the search field */
void zx_newtab_show(struct gui_window *gw, bool shown);
void zx_newtab_layout(struct gui_window *gw);
/* Draws the page into the browser widget's area (absolute x, y, size). */
void zx_newtab_redraw(struct gui_window *gw, nsfb_t *nsfb, int x, int y, int w, int h);
/* A click (released) or a pointer move at x, y in the browser widget. */
bool zx_newtab_click(struct gui_window *gw, int x, int y);
void zx_newtab_hover(struct gui_window *gw, int x, int y);
void zx_newtab_focus_search(struct gui_window *gw);

/* Leaving the new tab page for an address (back to it if that is a download). */
void zx_newtab_leave(struct gui_window *gw);
/* A download started from a tab: one that has not shown a page yet goes back
 * to the new tab page. */
void zx_newtab_download_started(struct gui_window *gw);

/* A page finished loading: remembered for "Pick up where you left off". */
void zx_recent_visit(struct gui_window *gw);

/* ---- zx_downloads.c -------------------------------------------------------- */

extern struct gui_download_table *zx_download_table;

/* Whether a download is running (the toolbar's button shows it). */
bool zx_downloads_active(void);
int zx_downloads_panel_height(void);
void zx_downloads_draw(nsfb_t *nsfb, int x, int y, int w);
void zx_downloads_hover(int x, int y);	/* relative to the panel */
bool zx_downloads_click(int x, int y);	/* relative to the panel; true: used */

#endif
