/*
 * Zandex browser: downloads, into ~/Downloads, and the downloads panel
 * (Figma "Apps · 10 Browser": 360 wide; a head with "Downloads" and "Open
 * folder"; rows of 64 px while running, with a meter and the amount, speed
 * and time left in JetBrains Mono 11, and of 56 px when done or failed).
 *
 * NetSurf cannot pause a fetch, so a running download has a cancel button
 * where the design shows pause. A cancelled or failed one can be retried.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/download.h"
#include "netsurf/browser_window.h"
#include "desktop/download.h"

#include "framebuffer/gui.h"
#include "framebuffer/font.h"
#include "framebuffer/schedule.h"
#include "framebuffer/zx_draw.h"
#include "framebuffer/zx_chrome.h"

enum state { RUNNING, DONE, FAILED, CANCELLED };

struct gui_download_window {
	struct gui_download_window *next;	/* newer first */
	download_context *ctx;
	enum state state;
	char name[256];
	char path[512];
	char *url;
	char reason[96];
	FILE *fp;
	unsigned long long total, got;
	double rate;			/* bytes a second, smoothed */
	unsigned long long sample_got;
	double sample_time;
};

static struct gui_download_window *list;
static bool refresh_queued;
static int hover_row = -1, hover_part;	/* 1 the row's button, 2 "Open folder" */

#define SHOWN 5
#define KEPT 20

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static const char *downloads_dir(void)
{
	static char dir[512];
	const char *home = getenv("HOME");
	snprintf(dir, sizeof(dir), "%s/Downloads", home && *home ? home : "/root");
	mkdir(dir, 0755);
	return dir;
}

static void refresh(void *p)
{
	refresh_queued = false;
	if (zx_popup_shown() == ZX_POPUP_DOWNLOADS)
		zx_popup_changed();
	else
		zx_chrome_changed(zx_tabs_active());
}

static void queue_refresh(void)
{
	if (!refresh_queued) {
		refresh_queued = true;
		framebuffer_schedule(250, refresh, NULL);
	}
}

static void forget(struct gui_download_window *dw)
{
	struct gui_download_window **at = &list;
	while (*at != NULL && *at != dw)
		at = &(*at)->next;
	if (*at == NULL)
		return;
	*at = dw->next;
	if (dw->fp != NULL)
		fclose(dw->fp);
	if (dw->ctx != NULL && dw->state != RUNNING)
		download_context_destroy(dw->ctx);
	free(dw->url);
	free(dw);
}

bool zx_downloads_active(void)
{
	for (struct gui_download_window *dw = list; dw != NULL; dw = dw->next) {
		if (dw->state == RUNNING)
			return true;
	}
	return false;
}

/* ---- NetSurf's table -------------------------------------------------------- */

static struct gui_download_window *dl_create(download_context *ctx, struct gui_window *parent)
{
	struct gui_download_window *dw = calloc(1, sizeof(*dw));
	const char *name = download_context_get_filename(ctx);
	const char *dir = downloads_dir();
	nsurl *url = download_context_get_url(ctx);
	char base[256], ext[64] = "";
	int count = 0;

	if (dw == NULL)
		return NULL;
	dw->ctx = ctx;
	dw->state = RUNNING;
	dw->total = download_context_get_total_length(ctx);
	dw->sample_time = now();
	dw->url = url ? strdup(nsurl_access(url)) : NULL;

	/* The server names the file: keep it a plain name in ~/Downloads. No
	 * path separators or control characters, not hidden (no leading dot),
	 * no leading '-' or space, at most 120 bytes. */
	{
		const char *from = name && *name ? name : "download";
		size_t n = 0;
		while (*from == '.' || *from == '-' || *from == ' ')
			from++;
		for (; *from && n < 120; from++) {
			unsigned char ch = (unsigned char)*from;
			base[n++] = (ch < 0x20 || ch == 0x7f || ch == '/' || ch == '\\' || ch == ':') ? '_' : (char)ch;
		}
		base[n] = 0;
		if (n == 0)
			snprintf(base, sizeof(base), "download");
	}
	char *dot = strrchr(base, '.');
	if (dot != NULL && dot != base && strlen(dot) < sizeof(ext)) {
		snprintf(ext, sizeof(ext), "%s", dot);
		*dot = 0;
	}
	/* name, name (2), name (3), ... whichever is free: made here and now
	 * (O_EXCL), never following a link that is already there */
	for (;;) {
		int fd;
		if (count == 0)
			snprintf(dw->name, sizeof(dw->name), "%s%s", base, ext);
		else
			snprintf(dw->name, sizeof(dw->name), "%s (%d)%s", base, count + 1, ext);
		snprintf(dw->path, sizeof(dw->path), "%s/%s", dir, dw->name);
		fd = open(dw->path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
		if (fd >= 0) {
			dw->fp = fdopen(fd, "wb");
			if (dw->fp == NULL)
				close(fd);
			break;
		}
		if (errno != EEXIST || ++count > 999)
			break;
	}
	if (dw->fp == NULL) {
		dw->state = FAILED;
		snprintf(dw->reason, sizeof(dw->reason), "cannot write to Downloads");
		download_context_abort(ctx);
	}

	dw->next = list;
	list = dw;
	/* keep the newest */
	int n = 0;
	for (struct gui_download_window *d = list, *next; d != NULL; d = next) {
		next = d->next;
		if (++n > KEPT && d->state != RUNNING)
			forget(d);
	}
	zx_newtab_download_started(parent);
	struct gui_window *gw = zx_tabs_active();
	if (gw != NULL)
		zx_popup_open(gw, ZX_POPUP_DOWNLOADS);
	return dw;
}

static nserror dl_data(struct gui_download_window *dw, const char *data, unsigned int size)
{
	if (dw->state != RUNNING || dw->fp == NULL)
		return NSERROR_OK;
	if (fwrite(data, 1, size, dw->fp) != size) {
		dw->state = FAILED;
		snprintf(dw->reason, sizeof(dw->reason), "the disk is full");
		fclose(dw->fp);
		dw->fp = NULL;
		unlink(dw->path);
		queue_refresh();
		return NSERROR_SAVE_FAILED;
	}
	dw->got += size;
	double t = now();
	if (t - dw->sample_time >= 0.5) {
		double rate = (dw->got - dw->sample_got) / (t - dw->sample_time);
		dw->rate = dw->rate > 0 ? dw->rate * 0.6 + rate * 0.4 : rate;
		dw->sample_got = dw->got;
		dw->sample_time = t;
	}
	queue_refresh();
	return NSERROR_OK;
}

static void dl_error(struct gui_download_window *dw, const char *error_msg)
{
	if (dw->state == RUNNING) {
		dw->state = FAILED;
		snprintf(dw->reason, sizeof(dw->reason), "%s",
				error_msg && *error_msg ? error_msg : "the connection broke off");
		/* "Failed · server closed the connection", in lower case */
		if (dw->reason[0] >= 'A' && dw->reason[0] <= 'Z' && dw->reason[1] >= 'a')
			dw->reason[0] += 'a' - 'A';
	}
	if (dw->fp != NULL) {
		fclose(dw->fp);
		dw->fp = NULL;
		unlink(dw->path);
	}
	queue_refresh();
}

static void dl_done(struct gui_download_window *dw)
{
	if (dw->fp != NULL) {
		fclose(dw->fp);
		dw->fp = NULL;
	}
	if (dw->state == RUNNING) {
		dw->state = DONE;
		if (dw->total == 0)
			dw->total = dw->got;
	}
	queue_refresh();
}

static struct gui_download_table table = {
	.create = dl_create,
	.data = dl_data,
	.error = dl_error,
	.done = dl_done,
};
struct gui_download_table *zx_download_table = &table;

/* ---- the panel ---------------------------------------------------------------- */

static void size_text(char *out, size_t n, unsigned long long bytes)
{
	double v = (double)bytes;
	if (bytes < 1024)
		snprintf(out, n, "%llu B", bytes);
	else if (bytes < 1024ull * 1024)
		snprintf(out, n, "%.0f KB", v / 1024);
	else if (bytes < 1024ull * 1024 * 1024)
		snprintf(out, n, v < 100.0 * 1024 * 1024 ? "%.1f MB" : "%.0f MB", v / (1024.0 * 1024));
	else
		snprintf(out, n, "%.1f GB", v / (1024.0 * 1024 * 1024));
}

/* "1.3 / 2.1 GB · 28 MB/s · 30 s" */
static void progress_text(const struct gui_download_window *dw, char *out, size_t n)
{
	char got[32], total[32], rate[32] = "", left[32] = "";

	size_text(got, sizeof(got), dw->got);
	if (dw->rate > 0) {
		size_text(rate, sizeof(rate), (unsigned long long)dw->rate);
		strncat(rate, "/s", sizeof(rate) - strlen(rate) - 1);
	}
	if (dw->total > 0) {
		size_text(total, sizeof(total), dw->total);
		const char *gu = strchr(got, ' '), *tu = strchr(total, ' ');
		if (gu != NULL && tu != NULL && strcmp(gu, tu) == 0)
			got[gu - got] = 0;	/* one unit for both */
		if (dw->rate > 0 && dw->total > dw->got) {
			double s = (dw->total - dw->got) / dw->rate;
			if (s < 60)
				snprintf(left, sizeof(left), "%.0f s", s < 1 ? 1 : s);
			else if (s < 3600)
				snprintf(left, sizeof(left), "%.0f min", s / 60);
			else
				snprintf(left, sizeof(left), "%d h %d min", (int)(s / 3600), (int)(s / 60) % 60);
		}
		snprintf(out, n, "%s / %s", got, total);
	} else {
		snprintf(out, n, "%s", got);
	}
	if (rate[0]) {
		strncat(out, " \xc2\xb7 ", n - strlen(out) - 1);
		strncat(out, rate, n - strlen(out) - 1);
	}
	if (left[0]) {
		strncat(out, " \xc2\xb7 ", n - strlen(out) - 1);
		strncat(out, left, n - strlen(out) - 1);
	}
}

static int row_height(const struct gui_download_window *dw)
{
	return dw->state == RUNNING ? 64 : 56;
}

int zx_downloads_panel_height(void)
{
	int h = 51, n = 0;
	for (struct gui_download_window *dw = list; dw != NULL && n < SHOWN; dw = dw->next, n++)
		h += row_height(dw) + (n > 0 ? 2 : 0);
	if (n == 0)
		h += 48;
	return h + 9;
}

static const struct zx_icon *kind_icon(const struct gui_download_window *dw)
{
	static const char *const packages[] = { ".iso", ".img", ".zip", ".tar", ".gz", ".xz", ".bz2", ".7z",
		".deb", ".rpm", ".pkg", ".zst", NULL };
	static const char *const pictures[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".svg", ".bmp", NULL };
	const char *ext = strrchr(dw->name, '.');

	if (dw->state == FAILED)
		return &zx_icon_alert16;
	if (ext != NULL) {
		for (int i = 0; packages[i]; i++) {
			if (strcasecmp(ext, packages[i]) == 0)
				return &zx_icon_package16;
		}
		for (int i = 0; pictures[i]; i++) {
			if (strcasecmp(ext, pictures[i]) == 0)
				return &zx_icon_image16;
		}
	}
	return &zx_icon_file16;
}

static void text_box(nsfb_t *nsfb, enum zx_face face, float px, int x, int y, int h, int w,
		const char *text, colour c)
{
	int ascent, descent;
	zx_text_metrics(face, px, &ascent, &descent);
	zx_text_draw_clipped(nsfb, face, px, x, y + (h - ascent - descent + 1) / 2 + ascent, w, text, c);
}

#define OPEN_FOLDER_W 74

void zx_downloads_draw(nsfb_t *nsfb, int x, int y, int w)
{
	const struct zx_theme *t = zx_theme();
	int ry = y + 51, n = 0;

	text_box(nsfb, ZX_SANS_SEMIBOLD, 14, x + 17, y + 19, 20, 220, "Downloads", t->text);
	int ow = zx_text_width(ZX_SANS_MEDIUM, 13, "Open folder", 11);
	text_box(nsfb, ZX_SANS_MEDIUM, 13, x + w - 17 - ow, y + 21, 16, ow + 2, "Open folder",
			hover_part == 2 ? t->accent : t->accent_soft_text);

	if (list == NULL) {
		int tw = zx_text_width(ZX_SANS, 13, "No downloads yet", 16);
		text_box(nsfb, ZX_SANS, 13, x + (w - tw) / 2, ry, 48, tw + 2, "No downloads yet", t->secondary);
		return;
	}
	for (struct gui_download_window *dw = list; dw != NULL && n < SHOWN; dw = dw->next, n++) {
		int h = row_height(dw), rx = x + 9, rw = w - 18;
		char meta[160];

		if (n > 0)
			ry += 2;
		if (hover_row == n)
			zx_rrect(nsfb, rx, ry, rw, h, 8, t->subtle, 255);
		zx_rrect(nsfb, rx + 8, ry + (h - 32) / 2, 32, 32, 8, hover_row == n ? t->border : t->subtle, 255);
		zx_icon_in(nsfb, kind_icon(dw), rx + 8, ry + (h - 32) / 2, 32, 32,
				dw->state == FAILED ? t->danger : t->strong);

		switch (dw->state) {
		case RUNNING: {
			text_box(nsfb, ZX_SANS, 13, rx + 50, ry + 8, 20, 246, dw->name, t->text);
			zx_rrect(nsfb, rx + 50, ry + 32, 246, 4, 2, hover_row == n ? t->border : t->subtle, 255);
			if (dw->total > 0) {
				int v = (int)(246.0 * dw->got / dw->total);
				if (v > 246) v = 246;
				if (v >= 4)
					zx_rrect(nsfb, rx + 50, ry + 32, v, 4, 2, t->accent, 255);
			}
			progress_text(dw, meta, sizeof(meta));
			text_box(nsfb, ZX_MONO, 11, rx + 50, ry + 40, 16, 246, meta, t->secondary);
			if (hover_row == n && hover_part == 1)
				zx_rrect(nsfb, rx + 306, ry + 18, 28, 28, 8, t->border, 255);
			zx_icon_in(nsfb, &zx_icon_x16, rx + 306, ry + 18, 28, 28, t->strong);
			break;
		}
		case DONE: {
			char size[32];
			size_text(size, sizeof(size), dw->total ? dw->total : dw->got);
			text_box(nsfb, ZX_SANS, 13, rx + 50, ry + 8, 20, rw - 58, dw->name, t->text);
			snprintf(meta, sizeof(meta), "Done \xc2\xb7 %s", size);
			text_box(nsfb, ZX_SANS, 12, rx + 50, ry + 32, 16, rw - 58, meta, t->secondary);
			break;
		}
		case FAILED:
		case CANCELLED:
			text_box(nsfb, ZX_SANS, 13, rx + 50, ry + 8, 20, 214, dw->name, t->text);
			if (dw->state == FAILED)
				snprintf(meta, sizeof(meta), "Failed \xc2\xb7 %s", dw->reason);
			else
				snprintf(meta, sizeof(meta), "Cancelled");
			text_box(nsfb, ZX_SANS, 12, rx + 50, ry + 32, 16, 214, meta, t->secondary);
			if (dw->url != NULL) {
				bool hot = hover_row == n && hover_part == 1;
				zx_rrect(nsfb, rx + 274, ry + 14, 60, 28, 8, hot ? t->border : t->subtle, 255);
				zx_rrect_stroke(nsfb, rx + 274, ry + 14, 60, 28, 8, t->border, 255);
				int tw = zx_text_width(ZX_SANS_MEDIUM, 13, "Retry", 5);
				text_box(nsfb, ZX_SANS_MEDIUM, 13, rx + 274 + (60 - tw) / 2, ry + 14, 28, tw + 2,
						"Retry", t->text);
			}
			break;
		}
		ry += h;
	}
}

/* Which row (and part) is at x, y in the panel. */
static int locate(int x, int y, int *part)
{
	int ry = 51, n = 0;

	*part = 0;
	if (y >= 13 && y < 45 && x >= 360 - 17 - OPEN_FOLDER_W - 6 && x < 360 - 11) {
		*part = 2;
		return -1;
	}
	for (struct gui_download_window *dw = list; dw != NULL && n < SHOWN; dw = dw->next, n++) {
		int h = row_height(dw);
		if (n > 0)
			ry += 2;
		if (x >= 9 && x < 351 && y >= ry && y < ry + h) {
			int bx = 9 + (dw->state == RUNNING ? 306 : 274), by = ry + (dw->state == RUNNING ? 18 : 14);
			int bw = dw->state == RUNNING ? 28 : 60;
			if (dw->state != DONE && x >= bx && x < bx + bw && y >= by && y < by + 28)
				*part = 1;
			return n;
		}
		ry += h;
	}
	return -1;
}

void zx_downloads_hover(int x, int y)
{
	int part, row = x < 0 ? -1 : locate(x, y, &part);
	if (x < 0)
		part = 0;
	if (row != hover_row || part != hover_part) {
		hover_row = row;
		hover_part = part;
		zx_popup_changed();
	}
}

static struct gui_download_window *nth(int n)
{
	struct gui_download_window *dw = list;
	while (dw != NULL && n-- > 0)
		dw = dw->next;
	return dw;
}

bool zx_downloads_click(int x, int y)
{
	int part, row = locate(x, y, &part);
	struct gui_download_window *dw = row >= 0 ? nth(row) : NULL;

	if (part == 2) {
		zx_spawn("/Apps/Files/files.app", downloads_dir());
		return true;
	}
	if (dw == NULL)
		return false;
	if (part == 1 && dw->state == RUNNING) {
		dw->state = CANCELLED;
		if (dw->fp != NULL) {
			fclose(dw->fp);
			dw->fp = NULL;
		}
		unlink(dw->path);
		download_context_abort(dw->ctx);
		zx_popup_changed();
		return true;
	}
	if (part == 1 && dw->url != NULL) {
		/* retry: the core makes a new download for it */
		struct gui_window *gw = zx_tabs_active();
		nsurl *url;
		if (gw != NULL && nsurl_create(dw->url, &url) == NSERROR_OK) {
			forget(dw);
			browser_window_navigate(gw->bw, url, NULL, BW_NAVIGATE_DOWNLOAD, NULL, NULL, NULL);
			nsurl_unref(url);
		}
		zx_popup_changed();
		return true;
	}
	if (dw->state == DONE) {
		/* Files, at the file */
		zx_spawn("/Apps/Files/files.app", dw->path);
		return true;
	}
	return false;
}
