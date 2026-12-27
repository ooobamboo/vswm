/* focus.c: focus, borders, urgency, mapping visibility and layout refresh. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include "dock.h"
#include "float.h"
#include "focus.h"
#include "imove.h"
#include "layout.h"
#include "monitor.h"
#include "vswm.h"
#include "workspace.h"
#include "x11.h"

static void paint_border(const struct vswm *wm, struct client *c,
	bool isfocus);
static void update_urgency(const struct vswm *wm, struct client *c,
	XWMHints *h, bool urgent);
static bool focus_float(struct vswm *wm, int dx, int dy);

static void
paint_border(const struct vswm *wm, struct client *c, bool isfocus)
{
	unsigned long col;

	if (isfocus) {
		col = c->mon == wm->selmon ? wm->colfocus
			: wm->colinactive;
	} else {
		col = c->urgent ? wm->colurgent : wm->colnormal;
	}

	if (c->bordercol == col) {
		return;
	}
	c->bordercol = col;
	XSetWindowBorder(wm->dpy, c->win, col);
}

void
vswm_set_border(const struct vswm *wm, struct client *c)
{
	paint_border(wm, c, c == wm->sel);
}

static void
update_urgency(const struct vswm *wm, struct client *c, XWMHints *h,
	bool urgent)
{
	urgent = urgent && c != wm->sel;
	if (c->urgent != urgent) {
		c->urgent = urgent;
		vswm_set_border(wm, c);
	}
	if (!h) {
		return;
	}
	if (!!(h->flags & XUrgencyHint) != urgent) {
		if (urgent) {
			h->flags |= XUrgencyHint;
		} else {
			h->flags &= ~XUrgencyHint;
		}
		XSetWMHints(wm->dpy, c->win, h);
	}
}

void
vswm_set_urgent(const struct vswm *wm, struct client *c, bool urgent)
{
	XWMHints *h = XGetWMHints(wm->dpy, c->win);

	update_urgency(wm, c, h, urgent);
	if (h) {
		XFree(h);
	}
}

void
vswm_read_input_hint(const struct vswm *wm, struct client *c)
{
	XWMHints *h = XGetWMHints(wm->dpy, c->win);

	c->takeinput = h ? (!(h->flags & InputHint) || h->input) : true;
	update_urgency(wm, c, h, h && (h->flags & XUrgencyHint) != 0);
	if (h) {
		XFree(h);
	}
}

struct client *
vswm_ws_focus(const struct workspace *ws)
{
	if (ws->layer && ws->ffocus) {
		return ws->ffocus;
	}
	return ws->n ? vswm_col_at(&ws->col[ws->sel], ws->selwin)
		: ws->ffocus;
}

struct client *
vswm_focused(const struct monitor *m)
{
	return m ? vswm_ws_focus(&m->ws[m->curws]) : NULL;
}

void
vswm_apply_focus(struct vswm *wm, struct monitor *m)
{
	struct client *c, *old = wm->sel;

	if (!m) {
		return;
	}
	wm->selmon = m;
	vswm_publish_workarea(wm);
	c = vswm_focused(m);
	if (!c) {
		wm->sel = NULL;
		if (old) {
			vswm_set_border(wm, old);
			XSetInputFocus(wm->dpy, wm->root,
				RevertToPointerRoot, CurrentTime);
		}
		if (wm->active_prop_set) {
			XDeleteProperty(wm->dpy, wm->root,
				wm->netatoms[NET_ACTIVE_WINDOW]);
			wm->active_prop_set = false;
		}
		return;
	}
	wm->sel = c;
	if (old && old != c) {
		paint_border(wm, old,
			old == vswm_focused(old->mon));
	}
	if (c->urgent) {
		vswm_set_urgent(wm, c, false);
	}
	if (!c->hidden) {
		if (c->takefocus && old != c) {
			vswm_send_proto(wm, c->win,
				wm->wmatoms[WM_TAKE_FOCUS]);
		}
		if (old != c) {
			if (c->takeinput) {
				XSetInputFocus(wm->dpy, c->win,
					RevertToPointerRoot, CurrentTime);
			}
			XChangeProperty(wm->dpy, wm->root,
				wm->netatoms[NET_ACTIVE_WINDOW], XA_WINDOW,
				32, PropModeReplace,
				(unsigned char *)&c->win, 1);
			wm->active_prop_set = true;
		}
	}
	vswm_set_border(wm, c);
	if (wm->cfg.warp_mouse_to_focus && old != c && !c->hidden
			&& !vswm_im_active(wm) && !wm->mouse.active
			&& !wm->mouse.client) {
		Window rw, cw;
		int rx, ry, wx, wy, nx, ny, x0, y0, x1, y1;
		unsigned int mask;

		if (XQueryPointer(wm->dpy, wm->root, &rw, &cw,
				&rx, &ry, &wx, &wy, &mask)) {
			x0 = c->cx;
			y0 = c->cy;
			x1 = x0 + c->cw + 2 * c->bw;
			y1 = y0 + c->ch + 2 * c->bw;
			nx = (rx < x0 || rx > x1) ? (x0 + x1) / 2 : rx;
			ny = (ry < y0 || ry > y1) ? (y0 + y1) / 2 : ry;
			/* niri move_cursor_to_rect(..., Separately): warp
			 * only the axes where the pointer is outside the
			 * focused tile. */
			if (nx != rx || ny != ry) {
				XWarpPointer(wm->dpy, None, wm->root,
					0, 0, 0, 0, nx, ny);
			}
		}
	}
	if (old != c && c->fullscreen) {
		XRaiseWindow(wm->dpy, c->frame);
		vswm_im_stack_dirty(wm);
	}
}

void
vswm_set_visible(struct vswm *wm, struct client *c, bool vis)
{
	if (vis == !c->hidden) {
		return;
	}
	if (vis) {
		XMapWindow(wm->dpy, c->frame);
		vswm_im_stack_dirty(wm);
	} else {
		XUnmapWindow(wm->dpy, c->frame);
	}
	c->hidden = !vis;
}

bool
vswm_tiled_fullscreen(const struct client *c)
{
	return c && c->fullscreen && !c->floating;
}

void
vswm_sync_map(struct vswm *wm, struct monitor *m)
{
	struct client *c, *f = vswm_focused(m);
	bool hidefloats = vswm_tiled_fullscreen(f);
	int i, j;

	for (i = 0; i < m->nws; i++) {
		bool vis = (m->curws == i);
		struct workspace *ws = &m->ws[i];

		for (j = 0; j < ws->n; j++) {
			for (c = ws->col[j].c; c; c = c->next) {
				vswm_set_visible(wm, c, vis);
			}
		}
		for (c = ws->floats; c; c = c->next) {
			vswm_set_visible(wm, c, vis && !hidefloats);
		}
	}
	vswm_sync_docks(wm);
}

void
vswm_rearrange(struct vswm *wm, struct monitor *m)
{
	vswm_ensure_visible(wm, m);
	vswm_arrange(wm, m);
	vswm_sync_map(wm, m);
	vswm_raise_floats(wm, m);
}

void
vswm_refresh(struct vswm *wm, struct monitor *m)
{
	struct client *old, *next;

	if (m) {
		old = wm->sel;
		next = vswm_focused(m);
		/* Paint target borders while frames are at old geometry. */
		if (old && old != next) {
			paint_border(wm, old, false);
		}
		if (next) {
			if (next->urgent) {
				vswm_set_urgent(wm, next, false);
			}
			paint_border(wm, next, true);
		}
	}
	vswm_rearrange(wm, m);
	vswm_apply_focus(wm, m);
}

void
vswm_relayout(struct vswm *wm, struct monitor *m)
{
	vswm_refresh(wm, m);
	vswm_publish_desktops(wm);
}

void
vswm_focus_client(struct vswm *wm, struct client *c, bool dorefresh)
{
	struct monitor *m;
	struct workspace *ws;
	int wsi, colidx = 0, winidx = 0;
	bool isfloat = false;

	if (!c || !(m = c->mon)
			|| (wsi = vswm_ws_find(m, c, &colidx, &winidx,
				&isfloat)) < 0) {
		return;
	}
	ws = &m->ws[wsi];
	if (isfloat) {
		vswm_ws_focus_set(ws, c, true, colidx, winidx);
		vswm_float_move_to_head(ws, c);
		vswm_float_raise_descendants(wm, ws, c);
	} else {
		if (ws->sel != colidx) {
			vswm_clear_views(ws);
		}
		vswm_ws_focus_set(ws, c, false, colidx, winidx);
	}
	if (wsi != m->curws) {
		vswm_set_cur_ws(wm, m, wsi, false);
	} else if (dorefresh) {
		vswm_relayout(wm, m);
	}
}

static bool
focus_float(struct vswm *wm, int dx, int dy)
{
	struct monitor *m = wm->selmon;
	struct workspace *ws;
	struct client *f, *best = NULL;
	long along, bestalong = 0;
	int curx, cury, w, h;

	if (!m || !(ws = &m->ws[m->curws])->layer || !ws->ffocus) {
		return false;
	}
	w = vswm_float_dimension(wm, ws->ffocus->fw, ws->ffocus->minw,
		ws->ffocus->maxw, m->w);
	h = vswm_float_dimension(wm, ws->ffocus->fh, ws->ffocus->minh,
		ws->ffocus->maxh, m->h);
	curx = ws->ffocus->fx + w / 2;
	cury = ws->ffocus->fy + h / 2;
	for (f = ws->floats; f; f = f->next) {
		int midx, midy;

		if (f == ws->ffocus) {
			continue;
		}
		w = vswm_float_dimension(wm, f->fw, f->minw, f->maxw,
			m->w);
		h = vswm_float_dimension(wm, f->fh, f->minh, f->maxh,
			m->h);
		midx = f->fx + w / 2;
		midy = f->fy + h / 2;
		/* niri focus_directional: minimum axial distance > 0. */
		along = dx ? (long)(midx - curx) * dx
			: (long)(midy - cury) * dy;
		if (along <= 0) {
			continue;
		}
		if (!best || along < bestalong) {
			best = f;
			bestalong = along;
		}
	}
	if (!best) {
		return false;
	}
	ws->ffocus = best;
	vswm_float_move_to_head(ws, best);
	vswm_float_raise_descendants(wm, ws, best);
	vswm_apply_focus(wm, m);
	vswm_raise_floats(wm, m);
	return true;
}

void
vswm_focus_mon(struct vswm *wm, const union arg *a)
{
	struct monitor *t = wm->selmon
		? vswm_mon_dir(wm, wm->selmon, a->d.x, a->d.y) : NULL;

	if (t) {
		vswm_relayout(wm, t);
	}
}

void
vswm_focus_col(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon, *t;
	struct workspace *ws;
	int dir = a->i;

	if (!m) {
		return;
	}
	ws = &m->ws[m->curws];
	if (ws->layer && ws->ffocus) {
		if (focus_float(wm, dir, 0)) {
			return;
		}
	} else if (ws->n && ws->sel + dir >= 0
			&& ws->sel + dir < ws->n) {
		ws->layer = 0;
		vswm_sel_column(ws, ws->sel + dir);
		vswm_clear_views(ws);
		vswm_refresh(wm, m);
		return;
	}
	if (wm->cfg.cross_edge && (t = vswm_mon_dir(wm, m, dir, 0))) {
		vswm_relayout(wm, t);
	}
}

void
vswm_focus_win(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon;
	struct workspace *ws;
	int dir = a->i, n;

	if (!m) {
		return;
	}
	ws = &m->ws[m->curws];
	if (ws->layer && ws->ffocus) {
		if (focus_float(wm, 0, dir) || !wm->cfg.cross_edge) {
			return;
		}
		if (m->curws + dir >= 0 && m->curws + dir < m->nws) {
			vswm_set_cur_ws(wm, m, m->curws + dir,
				dir < 0);
		}
		return;
	}
	n = ws->n ? vswm_col_count(&ws->col[ws->sel]) : 0;
	if (ws->n && ws->selwin + dir >= 0
			&& ws->selwin + dir < n) {
		if (wm->sel && wm->sel->fullscreen) {
			return;
		}
		ws->selwin += dir;
		ws->layer = 0;
		vswm_ws_clamp_sel(ws);
		vswm_refresh(wm, m);
		return;
	}
	if (wm->cfg.cross_edge && m->curws + dir >= 0
			&& m->curws + dir < m->nws) {
		vswm_set_cur_ws(wm, m, m->curws + dir, dir < 0);
	}
}

void
vswm_toggle_layer(struct vswm *wm, const union arg *a)
{
	struct workspace *ws;

	(void)a;
	/* niri switch_focus_floating_tiling: require both layers non-empty. */
	if (!wm->selmon
			|| !(ws = &wm->selmon->ws[wm->selmon->curws])->ffocus
			|| !ws->n) {
		return;
	}
	ws->layer = !ws->layer;
	vswm_sync_map(wm, wm->selmon);
	vswm_apply_focus(wm, wm->selmon);
	vswm_raise_floats(wm, wm->selmon);
}
