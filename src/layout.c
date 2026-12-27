/* layout.c: column geometry, scrolling strip layout and view fitting. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xlib.h>

#include "float.h"
#include "focus.h"
#include "layout.h"
#include "state.h"
#include "util.h"
#include "vswm.h"
#include "x11.h"

static void place(const struct vswm *wm, struct client *c, int x, int y,
	int w, int h, int bw);
static int view_height(const struct vswm *wm, const struct monitor *m);
static int col_full(const struct vswm *wm, const struct monitor *m);
static int col_x(const struct vswm *wm, struct workspace *ws, int i,
	struct monitor *m);
static int client_min_h(const struct vswm *wm, const struct client *c);
static void arrange_col(const struct vswm *wm, struct workspace *ws,
	int ci, struct monitor *m, int x, int cw, int areay,
	int areaheight, struct client *focusedtile);

int
vswm_col_count(const struct column *col)
{
	struct client *c;
	int n = 0;

	for (c = col->c; c; c = c->next) {
		n++;
	}
	return n;
}

struct client *
vswm_col_at(const struct column *col, int i)
{
	struct client *c = col->c;

	while (c && i-- > 0) {
		c = c->next;
	}
	return c;
}

int
vswm_col_index(const struct column *col, const struct client *t)
{
	struct client *c;
	int i = 0;

	for (c = col->c; c; c = c->next, i++) {
		if (c == t) {
			return i;
		}
	}
	return -1;
}

void
vswm_col_link(struct column *col, struct client *c, int at)
{
	struct client **p;
	int i = 0;

	for (p = &col->c; *p && i < at; p = &(*p)->next, i++) {
	}
	if (col->c && i <= col->selwin) {
		col->selwin++;
	}
	c->next = *p;
	*p = c;
}

void
vswm_col_unlink(struct column *col, struct client *c)
{
	struct client **p;
	int was = -1, n = 0;

	for (p = &col->c; *p;) {
		if (*p == c) {
			was = n;
			*p = c->next;
			c->next = NULL;
		} else {
			p = &(*p)->next;
			n++;
		}
	}
	if (was < 0 || !n) {
		col->selwin = 0;
	} else if (was < col->selwin) {
		col->selwin--;
	} else if (col->selwin >= n) {
		col->selwin = n - 1;
	}
	/* niri remove_tile_by_idx: when one tile is left, reset its Auto
	 * weight. */
	if (was >= 0 && n == 1 && col->c && !col->c->fixedh) {
		col->c->heightweight = 1.0;
	}
}

struct column *
vswm_ws_insert_col(struct workspace *ws, int at)
{
	if (ws->n == ws->cap) {
		int cap = ws->cap ? ws->cap * 2 : 4;
		struct column *col = realloc(ws->col,
			(size_t)cap * sizeof *col);

		if (!col) {
			vswm_die(NULL, "out of memory");
		}
		ws->col = col;
		ws->cap = cap;
	}
	at = vswm_clamp_int(at, 0, ws->n);
	memmove(&ws->col[at + 1], &ws->col[at],
		(size_t)(ws->n - at) * sizeof *ws->col);
	memset(&ws->col[at], 0, sizeof ws->col[at]);
	ws->n++;
	return &ws->col[at];
}

void
vswm_ws_clamp_sel(struct workspace *ws)
{
	int n;

	if (!ws->n) {
		ws->sel = 0;
		ws->selwin = 0;
		return;
	}
	ws->sel = vswm_clamp_int(ws->sel, 0, ws->n - 1);
	n = vswm_col_count(&ws->col[ws->sel]);
	if (ws->selwin < 0) {
		ws->selwin = 0;
	}
	if (ws->selwin >= n) {
		ws->selwin = n ? n - 1 : 0;
	}
	ws->col[ws->sel].selwin = ws->selwin;
}

void
vswm_sel_column(struct workspace *ws, int idx)
{
	int old = ws->sel;

	ws->sel = vswm_clamp_int(idx, 0, vswm_max_int(0, ws->n - 1));
	if (ws->sel != old && old >= 0) {
		ws->prevsel = old;
	}
	ws->selwin = ws->n ? ws->col[ws->sel].selwin : 0;
	vswm_ws_clamp_sel(ws);
}

void
vswm_ws_del_col(struct workspace *ws, int at)
{
	bool wasactive;

	if (at < 0 || at >= ws->n) {
		return;
	}
	wasactive = (at == ws->sel);
	memmove(&ws->col[at], &ws->col[at + 1],
		(size_t)(ws->n - at - 1) * sizeof *ws->col);
	memset(&ws->col[--ws->n], 0, sizeof ws->col[0]);
	if (at < ws->sel) {
		ws->sel--;
	}
	ws->sel = vswm_clamp_int(ws->sel, 0, vswm_max_int(0, ws->n - 1));
	if (wasactive) {
		ws->selwin = ws->n ? ws->col[ws->sel].selwin : 0;
	}
	vswm_ws_clamp_sel(ws);
}

struct column *
vswm_col_insert(const struct vswm *wm, struct workspace *ws,
	struct client *c, int at)
{
	struct column *col;

	at = vswm_clamp_int(at, 0, ws->n);
	col = vswm_ws_insert_col(ws, at);
	col->prop = wm->cfg.colw_prop;
	col->fixedw = 0;
	col->c = c;
	c->next = NULL;
	return col;
}

void
vswm_col_add(const struct vswm *wm, struct workspace *ws,
	struct client *c, int at)
{
	vswm_col_insert(wm, ws, c, at);
	ws->sel = vswm_clamp_int(at, 0, ws->n - 1);
	ws->selwin = 0;
	ws->layer = 0;
}

int
vswm_insert_after(const struct workspace *ws)
{
	return ws->n ? vswm_clamp_int(ws->sel, 0, ws->n - 1) + 1 : 0;
}

/* niri remove_column_by_idx: the active column that was opened right
 * after the previous one is removed, so restore the previous column and
 * its saved view offset. */
bool
vswm_ws_prev_view(const struct workspace *ws, int ci,
	const struct client *c, int *selwin, int *scroll)
{
	if (ci <= 0 || ci != ws->sel || !ws->temp.valid
			|| ws->temp.win != c
			|| vswm_col_count(&ws->col[ci]) != 1) {
		return false;
	}
	*selwin = ws->temp.selwin;
	*scroll = ws->temp.scroll;
	return true;
}

void
vswm_ws_restore_prev(struct workspace *ws, int ci, int selwin,
	int scroll)
{
	int nwin;

	if (!ws->n) {
		return;
	}
	ws->sel = vswm_clamp_int(ci - 1, 0, ws->n - 1);
	nwin = vswm_col_count(&ws->col[ws->sel]);
	ws->selwin = vswm_clamp_int(selwin, 0,
		vswm_max_int(0, nwin - 1));
	vswm_ws_clamp_sel(ws);
	ws->scroll = scroll;
	vswm_clear_view(&ws->temp);
}

void
vswm_ws_unlink(struct workspace *ws, int ci, struct client *c)
{
	vswm_col_unlink(&ws->col[ci], c);
	if (!ws->col[ci].c) {
		vswm_ws_del_col(ws, ci);
	} else if (ci == ws->sel) {
		ws->selwin = ws->col[ci].selwin;
		vswm_ws_clamp_sel(ws);
	}
	/* niri update_focus_floating_tiling_after_removing: tiling empty
	 * while floats remain -> focus the floating layer. */
	if (!ws->n && ws->floats) {
		ws->layer = 1;
	}
}

static void
place(const struct vswm *wm, struct client *c, int x, int y, int w, int h,
	int bw)
{
	struct monitor *m = c->mon;
	int gx = x, gy = y, gw = w, gh = h;
	int innerx, innery, innerw, innerh;
	int prevx = c->cx - c->gx, prevy = c->cy - c->gy;
	XWindowChanges framechg = {0}, clientchg = {0};
	unsigned int framemask = 0, clientmask = 0;
	bool moved = false;
	int grew;

	/* clip frame to monitor work area (or the full head for fullscreen) */
	if (m) {
		int cx = c->fullscreen ? m->headx : m->x;
		int cy = c->fullscreen ? m->heady : m->y;
		int cw = c->fullscreen ? m->headw : m->w;
		int ch = c->fullscreen ? m->headh : m->h;

		gx = vswm_max_int(x, cx);
		gy = vswm_max_int(y, cy);
		gw = vswm_min_int(x + w, cx + cw) - gx;
		gh = vswm_min_int(y + h, cy + ch) - gy;
		if (gw < 1 || gh < 1) {
			/* Park off-screen so a frame scrolled past its monitor
			 * does not show up on an adjacent monitor. */
			gx = -1;
			gy = -1;
			gw = 1;
			gh = 1;
		}
	}
	if (c->gx != gx || c->gy != gy || c->gw != gw
			|| c->gh != gh) {
		framechg.x = gx;
		framechg.y = gy;
		framechg.width = gw;
		framechg.height = gh;
		framemask = CWX | CWY | CWWidth | CWHeight;
		moved = true;
	}
	innerw = vswm_max_int(1, vswm_border_inset(w, bw));
	innerh = vswm_max_int(1, vswm_border_inset(h, bw));
	innerx = x - gx;
	innery = y - gy;
	clientchg.x = innerx;
	clientchg.y = innery;
	clientchg.width = innerw;
	clientchg.height = innerh;
	clientchg.border_width = bw;
	clientmask = (c->bw != bw ? CWBorderWidth : 0)
		| (prevx != innerx ? CWX : 0)
		| (prevy != innery ? CWY : 0)
		| (c->cw != innerw ? CWWidth : 0)
		| (c->ch != innerh ? CWHeight : 0);
	if (clientmask) {
		moved = true;
	}

	/* grow client before expanding frame, shrink frame before shrinking
	 * client */
	grew = innerw > c->cw || innerh > c->ch;
	if (grew && clientmask) {
		XConfigureWindow(wm->dpy, c->win, clientmask, &clientchg);
		clientmask = 0;
	}
	if (framemask) {
		XConfigureWindow(wm->dpy, c->frame, framemask, &framechg);
		c->gx = gx;
		c->gy = gy;
		c->gw = gw;
		c->gh = gh;
	}
	if (clientmask) {
		XConfigureWindow(wm->dpy, c->win, clientmask, &clientchg);
	}
	c->cx = x;
	c->cy = y;
	c->cw = innerw;
	c->ch = innerh;
	c->bw = bw;
	if (moved) {
		vswm_send_configure(wm, c);
	}
}

int
vswm_view_width(const struct vswm *wm, const struct monitor *m)
{
	return m->w - 2 * wm->cfg.gap;
}

static int
view_height(const struct vswm *wm, const struct monitor *m)
{
	return m->h - 2 * wm->cfg.gap;
}

static int
col_full(const struct vswm *wm, const struct monitor *m)
{
	return vswm_max_int(1, m->w - wm->cfg.gap);
}

int
vswm_col_width(const struct vswm *wm, struct workspace *ws, int i,
	struct monitor *m)
{
	struct column *col = &ws->col[i];
	struct client *c;
	int full = col_full(wm, m), w, cmin = 0, cmax = 0;

	/* niri pending_sizing_mode gives fullscreen priority over maximized.
	 * request_maximized sizes to parent_area (the work area) without
	 * client min/max hints; is_full_width uses Proportion(1.) and does
	 * clamp to window hints. */
	for (c = col->c; c; c = c->next) {
		if (c->fullscreen) {
			return vswm_max_int(1, m->headw);
		}
		if (c->minw) {
			cmin = vswm_max_int(cmin,
				vswm_border_outset(c->minw,
					wm->cfg.border));
		}
		if (c->maxw) {
			int cm = vswm_border_outset(c->maxw,
				wm->cfg.border);

			cmax = cmax ? vswm_min_int(cmax, cm) : cm;
		}
	}
	if (col->maximized) {
		return vswm_max_int(1, m->w);
	}
	if (col->fullwidth) {
		w = vswm_view_width(wm, m);
	} else if (col->fixedw > 0) {
		w = col->fixedw;
	} else {
		/* niri request_tile_size floors proportional widths so columns
		 * that add up to the working area fit exactly. */
		w = (int)floor((double)full * col->prop - wm->cfg.gap);
	}
	if (cmin) {
		w = vswm_max_int(w, cmin);
	}
	if (cmax) {
		w = vswm_min_int(w, vswm_max_int(cmax, cmin));
	}
	return vswm_max_int(vswm_border_outset(1, wm->cfg.border), w);
}

void
vswm_set_col_width(const struct vswm *wm, struct column *col,
	struct monitor *m, int w)
{
	(void)m;
	/* niri interactive resize uses SetFixed: the column gets a fixed
	 * pixel width, not a proportion. */
	col->fixedw = vswm_max_int(
		vswm_border_outset(1, wm->cfg.border), w);
	col->maximized = false;
	col->fullwidth = false;
}

void
vswm_col_set_sizing(const struct vswm *wm, struct column *col,
	double prop, int fixedw, bool fullwidth, bool maximized)
{
	col->prop = prop > 0 ? prop : wm->cfg.colw_prop;
	col->fixedw = fixedw;
	col->fullwidth = fullwidth;
	col->maximized = maximized;
}

void
vswm_clear_col_sizing(const struct vswm *wm, struct column *col)
{
	struct client *x;
	bool any = col->maximized;

	for (x = col->c; x; x = x->next) {
		if (x->fullscreen) {
			any = true;
		}
	}
	if (!any) {
		return;
	}
	col->maximized = false;
	for (x = col->c; x; x = x->next) {
		x->fullscreen = false;
		vswm_sync_client_state(wm, x);
	}
}

static int
col_x(const struct vswm *wm, struct workspace *ws, int i,
	struct monitor *m)
{
	int j, x = 0;

	for (j = 0; j < i; j++) {
		x += vswm_col_width(wm, ws, j, m) + wm->cfg.gap;
	}
	return x;
}

void
vswm_save_view(struct saved_view *v, struct client *c,
	int scroll, int selwin)
{
	v->win = c;
	v->scroll = scroll;
	v->selwin = selwin;
	v->valid = true;
}

void
vswm_clear_view(struct saved_view *v)
{
	v->win = NULL;
	v->valid = false;
}

void
vswm_clear_views(struct workspace *ws)
{
	vswm_clear_view(&ws->view);
	vswm_clear_view(&ws->temp);
}

void
vswm_fit_scroll(const struct vswm *wm, struct workspace *ws,
	struct monitor *m)
{
	int gap = wm->cfg.gap, x, w, pad, left, right;

	if (!ws->n || ws->sel < 0 || ws->sel >= ws->n) {
		ws->scroll = 0;
		return;
	}
	x = col_x(wm, ws, ws->sel, m);
	w = vswm_col_width(wm, ws, ws->sel, m);
	/* niri compute_new_view_offset: columns wider than the working
	 * area are left-aligned without padding; otherwise padding is
	 * clamped to half the free space. */
	if (w >= m->w) {
		ws->scroll = x + gap;
		return;
	}
	pad = (m->w - w) / 2;
	if (pad > gap) {
		pad = gap;
	}
	left = x + gap - pad;
	right = x + gap + w + pad - m->w;
	if (ws->scroll <= left && right <= ws->scroll) {
		return;
	}
	if (abs(ws->scroll - left) <= abs(ws->scroll - right)) {
		ws->scroll = left;
	} else {
		ws->scroll = right;
	}
}

static void
center_view(const struct vswm *wm, struct workspace *ws,
	struct monitor *m, int x, int w)
{
	int view = vswm_view_width(wm, m);

	/* niri compute_new_view_offset_centered: columns wider than the
	 * working area fall back to fit (left-aligned without padding). */
	if (w >= m->w) {
		ws->scroll = x + wm->cfg.gap;
	} else {
		ws->scroll = x + (w - view) / 2;
	}
}

void
vswm_ensure_visible(const struct vswm *wm, struct monitor *m)
{
	struct workspace *ws = &m->ws[m->curws];

	/* Saved offsets are only valid while their window stays in the
	 * focused column. */
	if (ws->n && ws->sel >= 0 && ws->sel < ws->n) {
		if (ws->view.valid && vswm_col_index(&ws->col[ws->sel],
				ws->view.win) < 0) {
			vswm_clear_view(&ws->view);
		}
		if (ws->temp.valid && vswm_col_index(&ws->col[ws->sel],
				ws->temp.win) < 0) {
			vswm_clear_view(&ws->temp);
		}
	}
	vswm_fit_scroll(wm, ws, m);
	if (wm->cfg.center_focused_column != CENTER_NEVER && ws->n
			&& ws->sel >= 0 && ws->sel < ws->n) {
		int x = col_x(wm, ws, ws->sel, m);
		int w = vswm_col_width(wm, ws, ws->sel, m);
		bool center = (wm->cfg.center_focused_column
			== CENTER_ALWAYS);

		if (!center && ws->prevsel >= 0 && ws->prevsel < ws->n
				&& ws->prevsel != ws->sel) {
			/* niri OnOverflow: center if the target and its
			 * adjacent previously focused column do not fit
			 * side by side. */
			int prev = ws->prevsel;
			int src = prev > ws->sel
				? vswm_min_int(ws->sel + 1, ws->n - 1)
				: vswm_max_int(ws->sel - 1, 0);
			int sx = col_x(wm, ws, src, m);
			int sw = vswm_col_width(wm, ws, src, m);
			int tw = w;
			int total = (sx < x ? x - sx + tw
				: sx - x + sw) + 2 * wm->cfg.gap;

			center = total > m->w;
		}
		if (center) {
			center_view(wm, ws, m, x, w);
		}
	}
}

static int
client_min_h(const struct vswm *wm, const struct client *c)
{
	return vswm_border_outset(vswm_max_int(1, c->minh),
		wm->cfg.border);
}

static void
arrange_col(const struct vswm *wm, struct workspace *ws, int ci,
	struct monitor *m, int x, int cw, int areay, int areaheight,
	struct client *focusedtile)
{
	struct column *col = &ws->col[ci];
	struct fit_entry {
		int minh, atmin, pinnedh;
	} fitbuf[64], *fit = fitbuf;
	struct client *c;
	int n = vswm_col_count(col);
	int k, avail, y, h, pinned = 0, autosminh = 0;
	int pinnum = 1, pinden = 1;
	long pinrem, pindenrem;
	int freespace, minreserve, remaining, autocount, autoi;
	double weightsum, wrem;
	bool changed;

	if (!n) {
		return;
	}
	if (n > (int)(sizeof fitbuf / sizeof fitbuf[0])
			&& !(fit = calloc((size_t)n, sizeof *fit))) {
		vswm_die(wm, "out of memory");
	}

	avail = areaheight - (n - 1) * wm->cfg.gap;
	for (c = col->c, k = 0; c; c = c->next, k++) {
		fit[k].atmin = 0;
		fit[k].minh = client_min_h(wm, c);
		/* niri update_tile_sizes forces a fixed height for exact
		 * min-height == max-height constraints (overriding stored
		 * fixed heights). */
		fit[k].pinnedh = (c->minh > 0 && c->minh == c->maxh)
			? fit[k].minh : c->fixedh;
		if (fit[k].pinnedh) {
			if (c->maxh) {
				fit[k].pinnedh = vswm_min_int(
					fit[k].pinnedh,
					vswm_border_outset(c->maxh,
						wm->cfg.border));
			}
			if (c->minh) {
				fit[k].pinnedh = vswm_max_int(
					fit[k].pinnedh,
					vswm_border_outset(c->minh,
						wm->cfg.border));
			}
			pinned += fit[k].pinnedh;
		} else {
			autosminh += fit[k].minh;
			if (n == 1 || c->heightweight <= 0) {
				c->heightweight = 1.0;
			}
		}
	}
	if (pinned > 0 && pinned > avail - autosminh) {
		pinnum = vswm_max_int(0, avail - autosminh);
		pinden = pinned;
		pinned = pinnum;
	}
	freespace = avail - pinned;

	for (minreserve = 0;;) {
		weightsum = 0;
		autocount = 0;
		changed = false;
		for (c = col->c, k = 0; c; c = c->next, k++) {
			if (!fit[k].pinnedh && !fit[k].atmin) {
				weightsum += c->heightweight;
				autocount++;
			}
		}
		if (weightsum <= 0) {
			break;
		}
		for (c = col->c, k = 0; c; c = c->next, k++) {
			if (!fit[k].pinnedh && !fit[k].atmin
					&& vswm_roundi((freespace
						- minreserve) * c->heightweight
						/ weightsum) < fit[k].minh) {
				fit[k].atmin = 1;
				minreserve += fit[k].minh;
				changed = true;
			}
		}
		if (!changed) {
			break;
		}
	}

	remaining = freespace - minreserve;
	wrem = weightsum;
	pinrem = pinnum;
	pindenrem = pinden;
	autoi = autocount;
	y = areay;
	for (c = col->c, k = 0; c; c = c->next, k++) {
		if (fit[k].pinnedh) {
			if (pinnum == pinden) {
				h = fit[k].pinnedh;
			} else {
				/* distribute scaling remainder evenly across
				 * pinned windows */
				h = (int)(((long)fit[k].pinnedh * pinrem
					+ pindenrem / 2) / pindenrem);
				pinrem -= h;
				pindenrem -= fit[k].pinnedh;
			}
		} else if (fit[k].atmin) {
			h = fit[k].minh;
		} else if (--autoi == 0) {
			h = remaining;
		} else {
			/* divide by remaining weight so shares stay
			 * proportional after rounding */
			h = vswm_roundi((double)remaining
				* c->heightweight / wrem);
			remaining -= h;
			wrem -= c->heightweight;
		}
		h = vswm_clamp_int(h, 1,
			vswm_max_int(1, areaheight - (y - areay)));
		vswm_update_state(wm, c,
			col->maximized && !c->fullscreen, c->fullscreen);
		if (c->fullscreen) {
			place(wm, c, c == focusedtile ? m->headx : x,
				m->heady, m->headw, m->headh,
				wm->cfg.fs_border);
		} else if (col->maximized) {
			/* niri request_maximized(parent_area.size): fill
			 * the work area without border or client max-size
			 * hint clamping/centering. Non-active maximized
			 * columns stay at their strip X. */
			int px = c == focusedtile ? m->x : x;

			place(wm, c, px, m->y, m->w, m->h, 0);
		} else {
			place(wm, c, x, y, cw, h, wm->cfg.border);
		}
		y += h + wm->cfg.gap;
	}
	if (fit != fitbuf) {
		free(fit);
	}
}

void
vswm_arrange(const struct vswm *wm, struct monitor *m)
{
	struct workspace *ws;
	struct client *focusedtile, *c;
	int x, areay, areaheight, i, w, h;

	if (!m) {
		return;
	}
	ws = &m->ws[m->curws];
	focusedtile = (ws->n && ws->sel >= 0 && ws->sel < ws->n)
		? vswm_col_at(&ws->col[ws->sel], ws->selwin) : NULL;
	x = m->x + wm->cfg.gap - ws->scroll;
	areay = m->y + wm->cfg.gap;
	areaheight = view_height(wm, m);

	for (i = 0; i < ws->n; i++) {
		int cw = vswm_col_width(wm, ws, i, m);

		arrange_col(wm, ws, i, m, x, cw, areay, areaheight,
			focusedtile);
		x += cw + wm->cfg.gap;
	}
	for (c = ws->floats; c; c = c->next) {
		vswm_update_state(wm, c, false, c->fullscreen);
		if (c->fullscreen) {
			place(wm, c, m->headx, m->heady, m->headw,
				m->headh, wm->cfg.fs_border);
			continue;
		}
		if (!c->fw) {
			c->fw = c->reqw > 0 ? c->reqw : 1;
			c->fh = c->reqh > 0 ? c->reqh : 1;
			vswm_place_float_init(wm, c, m);
		}
		w = vswm_float_dimension(wm, c->fw, c->minw, c->maxw,
			m->w);
		h = vswm_float_dimension(wm, c->fh, c->minh, c->maxh,
			m->h);
		vswm_float_clamp(c, m, w, h);
		place(wm, c, c->fx, c->fy, w, h, wm->cfg.border);
	}
}

void
vswm_autos_only(const struct vswm *wm, struct column *col)
{
	struct client *x;

	/* Only the ratios of the weights matter, so use the current outer
	 * heights. */
	for (x = col->c; x; x = x->next) {
		x->heightweight = vswm_max_int(1,
			vswm_border_outset(x->ch, wm->cfg.border));
		x->fixedh = 0;
	}
}

void
vswm_set_win_height(const struct vswm *wm, struct monitor *m,
	struct column *col, struct client *c, int h)
{
	struct client *x;
	int n = vswm_col_count(col);
	int avail = view_height(wm, m)
		- (vswm_max_int(1, n) - 1) * wm->cfg.gap;
	int others = 0;

	/* niri Column::set_window_height: converting an auto height to fixed
	 * first converts all heights to auto weights, so other windows only
	 * reserve their minimum height, not their current fixed height. */
	if (!c->fixedh) {
		vswm_autos_only(wm, col);
	}
	for (x = col->c; x; x = x->next) {
		if (x != c) {
			others += client_min_h(wm, x);
		}
	}
	h = vswm_min_int(h, avail - others);
	/* niri set_window_height clamps against the window's height hints. */
	if (c->maxh) {
		h = vswm_min_int(h,
			vswm_border_outset(c->maxh, wm->cfg.border));
	}
	if (c->minh) {
		h = vswm_max_int(h,
			vswm_border_outset(c->minh, wm->cfg.border));
	}
	/* niri set_window_height clears is_pending_maximized (but keeps
	 * is_full_width) and updates tile sizes immediately. */
	h = vswm_max_int(h, vswm_border_outset(1, wm->cfg.border));
	col->maximized = false;
	c->fixedh = h;
}

void
vswm_resize(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon;
	struct workspace *ws;
	struct column *col;
	struct client *c;
	int dw = a->d.x, dh = a->d.y;

	if (!m || !(c = wm->sel)) {
		return;
	}
	if (c->floating) {
		int w, h;

		c->fw = vswm_roundi((double)c->fw
			+ dw * (double)m->w * wm->cfg.resize_prop);
		c->fh = vswm_roundi((double)c->fh
			+ dh * (double)m->h * wm->cfg.resize_prop);
		vswm_fit_float_hints(wm, c);
		/* niri FloatingSpace::Data::update recomputes the logical
		 * position from the stored fraction when the size changes. */
		w = vswm_float_dimension(wm, c->fw, c->minw, c->maxw,
			m->w);
		h = vswm_float_dimension(wm, c->fh, c->minh, c->maxh,
			m->h);
		vswm_float_recompute(c, w, h);
		vswm_arrange(wm, m);
		return;
	}
	ws = &m->ws[m->curws];
	if (!ws->n) {
		return;
	}
	col = &ws->col[ws->sel];
	if (dw) {
		/* niri set_column_width works while fullscreen: current is
		 * Proportion(1.) when is_full_width or maximized, else the
		 * underlying ColumnWidth (untouched by fullscreen). Resizing
		 * clears full-width and maximized, and takes effect after
		 * unfullscreen. */
		double full = (double)col_full(wm, m);
		double cur, prop;

		if (col->fullwidth || col->maximized) {
			cur = 1.0;
		} else if (col->fixedw > 0) {
			cur = ((double)col->fixedw + wm->cfg.gap) / full;
		} else {
			cur = col->prop;
		}
		col->fixedw = 0;
		col->maximized = false;
		col->fullwidth = false;
		prop = cur + dw * wm->cfg.resize_prop;
		col->prop = vswm_clamp_double(prop, 0.0, 100.0);
	}
	if (dh) {
		int full = m->h - wm->cfg.gap;
		int cur = c->fixedh ? c->fixedh
			: vswm_border_outset(c->ch, c->bw);

		if (full > 0) {
			vswm_set_win_height(wm, m, col, c,
				vswm_roundi((double)cur
					+ dh * wm->cfg.resize_prop
					* full));
		}
	}
	vswm_refresh(wm, m);
}

void
vswm_center_col(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon;
	struct workspace *ws;
	struct client *c;

	(void)a;
	if (!m) {
		return;
	}
	ws = &m->ws[m->curws];
	if (ws->layer && (c = ws->ffocus)) {
		vswm_center_float(wm, c, m);
		vswm_arrange(wm, m);
		return;
	}
	if (!ws->n) {
		return;
	}
	center_view(wm, ws, m, col_x(wm, ws, ws->sel, m),
		vswm_col_width(wm, ws, ws->sel, m));
	vswm_refresh(wm, m);
}
