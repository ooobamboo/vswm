/* state.c: floating/fullscreen/maximized transitions and view restoration. */
#include "float.h"
#include "focus.h"
#include "layout.h"
#include "state.h"
#include "util.h"
#include "vswm.h"
#include "workspace.h"
#include "x11.h"

/* Focus/view state captured around a fullscreen or maximized transition. */
struct sizing_ctx {
	struct monitor *m, *oldselmon;
	struct workspace *ws;
	struct client *oldfocus, *oldff, *selmark;
	int wsi, colidx, oldlayer;
	bool cwsact;
};

static void save_fs_view(struct client *c, struct monitor *m);
static void restore_fs_view(struct client *c, struct monitor *m);
static void fs_expel(const struct vswm *wm, struct client *c,
	struct monitor *m);
static bool sizing_snapshot(struct vswm *wm, struct sizing_ctx *s,
	struct client *c);
static bool sizing_enter(struct vswm *wm, struct sizing_ctx *s,
	struct client *c, bool *restorefloat, bool *wasnormal);
static void sizing_refresh(struct vswm *wm, struct sizing_ctx *s,
	struct client *c);

void
vswm_client_tile(struct client *c)
{
	c->fixedh = 0;
	c->heightweight = 1.0;
}

static struct column *
client_column(const struct client *c)
{
	struct monitor *m = c->mon;
	int wsi, colidx = 0;
	bool isfloat = false;

	if (!m || (wsi = vswm_ws_find(m, c, &colidx, NULL, &isfloat)) < 0
			|| isfloat) {
		return NULL;
	}
	return &m->ws[wsi].col[colidx];
}

bool
vswm_client_is_maximized(const struct client *c)
{
	struct column *col = client_column(c);

	return col && col->maximized;
}

void
vswm_sync_client_state(const struct vswm *wm, struct client *c)
{
	struct column *col = client_column(c);

	vswm_update_state(wm, c, col && col->maximized && !c->fullscreen,
		c->fullscreen);
}

static void
save_fs_view(struct client *c, struct monitor *m)
{
	struct workspace *ws;
	int wsi, colidx = 0;
	bool isfloat = false;

	if (!m || (wsi = vswm_ws_find(m, c, &colidx, NULL, &isfloat)) < 0
			|| wsi != m->curws || c != vswm_focused(m)) {
		return;
	}
	ws = &m->ws[wsi];
	if (!isfloat && ws->col[colidx].maximized) {
		return;
	}
	vswm_save_view(&ws->view, c, ws->scroll, 0);
}

static void
restore_fs_view(struct client *c, struct monitor *m)
{
	struct workspace *ws;
	int wsi, scroll;

	if (!m || (wsi = vswm_ws_find(m, c, NULL, NULL, NULL)) < 0
			|| wsi != m->curws || c != vswm_focused(m)) {
		return;
	}
	ws = &m->ws[wsi];
	if (!ws->view.valid || ws->view.win != c) {
		return;
	}
	scroll = ws->view.scroll;
	vswm_clear_view(&ws->view);
	ws->scroll = scroll;
}

static void
clear_fs(const struct vswm *wm, struct client *c)
{
	struct monitor *m = c->mon;

	c->fullscreen = false;
	vswm_sync_client_state(wm, c);
	/* niri takes view_offset_to_restore only on a transition to Normal,
	 * not when going from fullscreen to still-maximized. */
	if (!vswm_client_is_maximized(c)) {
		restore_fs_view(c, m);
	}
}

void
vswm_set_float_state(struct vswm *wm, struct client *c, bool dorefresh)
{
	struct monitor *m = c->mon;
	struct workspace *ws;
	int wsi, colidx = 0, winidx = 0;
	bool isfloat = false;

	if (!m || (wsi = vswm_ws_find(m, c, &colidx, &winidx, &isfloat)) < 0) {
		return;
	}
	ws = &m->ws[wsi];
	if (!isfloat) {
		bool active = (vswm_ws_focus(ws) == c);
		bool wasfs = c->fullscreen;
		bool wasmax = ws->col[colidx].maximized;
		int prevselwin = 0, prevscroll = 0;
		bool restoreprev = vswm_ws_prev_view(ws, colidx, c,
			&prevselwin, &prevscroll);

		if (c->fullscreen) {
			clear_fs(wm, c);
		}
		if (wasmax) {
			ws->col[colidx].maximized = false;
		}
		if (ws->view.win == c) {
			vswm_clear_view(&ws->view);
		}
		/* niri toggle_window_floating / stored_or_default_tile_pos: a
		 * first float uses a pos rule if present, otherwise render_pos
		 * + (50, 50), clamped to the work area. A previously floating
		 * window reuses its stored position fraction and floating
		 * size. */
		if (!c->fw) {
			if (c->cw > 0 && c->ch > 0) {
				c->fw = vswm_border_outset(c->cw, c->bw);
				c->fh = vswm_border_outset(c->ch, c->bw);
			}
			if (wasfs || wasmax) {
				/* niri requests (0, 0) for a fullscreen or
				 * maximized tile without a saved floating size,
				 * letting the client restore its last normal
				 * size. */
				if (c->reqw > 0) {
					c->fw = c->reqw;
				}
				if (c->reqh > 0) {
					c->fh = c->reqh;
				}
				vswm_fit_float_hints(wm, c);
			}
			if (c->hasfloatpos) {
				vswm_apply_float_pos(wm, c, m);
			} else {
				c->fx = c->cx + 50;
				c->fy = c->cy + 50;
				vswm_clamp_float_box(c, m, c->fw, c->fh);
			}
		} else {
			int w = vswm_float_dimension(wm, c->fw, c->minw,
				c->maxw, m->w);
			int h = vswm_float_dimension(wm, c->fh, c->minh,
				c->maxh, m->h);

			vswm_float_recompute(c, w, h);
		}
		vswm_ws_unlink(ws, colidx, c);
		if (restoreprev) {
			vswm_ws_restore_prev(ws, colidx, prevselwin,
				prevscroll);
		}
		vswm_float_attach(ws, c, active);
	} else {
		bool active = (vswm_ws_focus(ws) == c);
		int fw = vswm_float_dimension(wm, c->fw, c->minw,
			c->maxw, m->w);
		int at = vswm_insert_after(ws);

		vswm_float_detach(ws, c);
		c->floating = false;
		if (active && ws->n) {
			vswm_save_view(&ws->temp, c, ws->scroll,
				ws->selwin);
		} else if (active) {
			vswm_clear_view(&ws->temp);
		}
		if (active) {
			/* niri activate_column clears view_offset_to_restore. */
			vswm_clear_view(&ws->view);
			vswm_col_add(wm, ws, c, at);
		} else {
			vswm_col_insert(wm, ws, c, at);
		}
		/* niri FloatingSpace::remove_tile: the new column is fixed to
		 * the floating window's outer width and starts at automatic
		 * height. */
		if (fw > 0) {
			ws->col[at].fixedw = fw;
		}
		vswm_client_tile(c);
	}
	if (dorefresh) {
		vswm_refresh(wm, m);
	}
}

static void
fs_expel(const struct vswm *wm, struct client *c, struct monitor *m)
{
	struct workspace *ws;
	struct column *col;
	double prop;
	int fixedw;
	bool fullwidth;
	int wsi, colidx = 0;
	bool isfloat = false;

	if ((wsi = vswm_ws_find(m, c, &colidx, NULL, &isfloat)) < 0
			|| isfloat) {
		return;
	}
	ws = &m->ws[wsi];
	col = &ws->col[colidx];
	if (vswm_col_count(col) < 2) {
		return;
	}
	prop = col->prop;
	fixedw = col->fixedw;
	fullwidth = col->fullwidth;
	vswm_col_unlink(col, c);
	vswm_client_tile(c);
	/* niri consume_or_expel_window_right: RemovedTile.width and
	 * is_full_width carry into the new column; maximized/fullscreen are
	 * not carried. */
	vswm_col_add(wm, ws, c, colidx + 1);
	vswm_col_set_sizing(wm, &ws->col[colidx + 1], prop, fixedw,
		fullwidth, false);
}

static void
sizing_update(struct vswm *wm, struct sizing_ctx *s, struct client *c)
{
	if (s->m == s->oldselmon && s->wsi == s->m->curws) {
		vswm_refresh(wm, s->m);
		return;
	}
	if (s->wsi == s->m->curws) {
		vswm_rearrange(wm, s->m);
	} else {
		vswm_fit_scroll(wm, s->ws, s->m);
	}
	vswm_set_border(wm, c);
	if (!s->cwsact && wm->sel) {
		vswm_set_border(wm, wm->sel);
	}
}

static void
sizing_refresh(struct vswm *wm, struct sizing_ctx *s, struct client *c)
{
	struct client *x;
	int ci, winidx = 0;
	bool isfl, ffok = false, isfloat = false;

	if (s->cwsact) {
		/* c keeps being its workspace's active window. */
		if (vswm_ws_find(s->m, c, &ci, &winidx, &isfloat)
				== s->wsi) {
			vswm_ws_focus_set(s->ws, c, isfloat, ci, winidx);
		}
		sizing_update(wm, s, c);
		return;
	}

	/* Unfocused window changed fullscreen/maximized state: keep the exact
	 * previously focused window active. */
	if (s->selmark && vswm_ws_find(s->m, s->selmark, &ci, NULL,
			&isfl) == s->wsi && !isfl) {
		vswm_sel_column(s->ws, ci);
	} else {
		s->ws->sel = vswm_clamp_int(s->ws->sel, 0,
			vswm_max_int(0, s->ws->n - 1));
		vswm_ws_clamp_sel(s->ws);
	}
	if (s->oldff) {
		for (x = s->ws->floats; x; x = x->next) {
			if (x == s->oldff) {
				ffok = true;
				break;
			}
		}
		if (ffok) {
			s->ws->ffocus = s->oldff;
		}
	}
	s->ws->layer = (s->oldlayer && s->ws->ffocus) ? 1 : 0;
	if (s->oldfocus && vswm_ws_find(s->m, s->oldfocus, &ci, &winidx,
			&isfl) == s->wsi) {
		vswm_ws_focus_set(s->ws, s->oldfocus, isfl, ci, winidx);
	}
	sizing_update(wm, s, c);
}

/* Locate c and snapshot the workspace's focus state before a sizing
 * change. */
static bool
sizing_snapshot(struct vswm *wm, struct sizing_ctx *s, struct client *c)
{
	bool isfloat = false;
	int oldsel;

	if (!s->m || (s->wsi = vswm_ws_find(s->m, c, &s->colidx, NULL,
			&isfloat)) < 0) {
		return false;
	}
	s->ws = &s->m->ws[s->wsi];
	s->oldselmon = wm->selmon;
	oldsel = s->ws->sel;
	s->oldfocus = vswm_ws_focus(s->ws);
	s->cwsact = (c == s->oldfocus);
	s->oldff = s->ws->ffocus;
	s->oldlayer = s->ws->layer;
	s->selmark = NULL;
	if (oldsel >= 0 && oldsel < s->ws->n) {
		s->selmark = vswm_col_at(&s->ws->col[oldsel],
			s->ws->col[oldsel].selwin);
		if (s->selmark == c) {
			s->selmark = s->selmark->next;
		}
	}
	return true;
}

/* Turn a floating window into a tile on m. Returns false if the move
 * failed. */
static bool
tile_float(struct vswm *wm, struct client *c, struct monitor *m,
	int *colidx)
{
	bool isfloat = false;

	if (vswm_ws_find(m, c, colidx, NULL, &isfloat) < 0) {
		return false;
	}
	if (!isfloat) {
		return true;
	}
	vswm_set_float_state(wm, c, false);
	return vswm_ws_find(m, c, colidx, NULL, &isfloat) >= 0
		&& !isfloat;
}

/* Prepare c for entering fullscreen/maximized: lift a float into a tile,
 * remember whether to restore floating, save the view and expel c from a
 * multi-window column like niri. */
static bool
sizing_enter(struct vswm *wm, struct sizing_ctx *s, struct client *c,
	bool *restorefloat, bool *wasnormal)
{
	int wsi;
	bool isfloat = false;

	*restorefloat = false;
	if ((wsi = vswm_ws_find(s->m, c, &s->colidx, NULL, &isfloat)) < 0) {
		return false;
	}
	*wasnormal = !c->fullscreen && !vswm_client_is_maximized(c);
	if (!isfloat && *wasnormal && c->cw > 0 && c->ch > 0) {
		/* Remember the last normal tile size; a later toggle to
		 * floating from fullscreen/maximized restores it like a
		 * Wayland client answering a (0, 0) configure. */
		c->reqw = vswm_border_outset(c->cw, c->bw);
		c->reqh = vswm_border_outset(c->ch, c->bw);
	}
	if (isfloat) {
		*restorefloat = true;
		if (!tile_float(wm, c, s->m, &s->colidx)) {
			return false;
		}
	}
	s->wsi = wsi;
	s->ws = &s->m->ws[wsi];
	/* niri saves view_offset_to_restore only on a normal -> non-normal
	 * transition; maximized -> fullscreen and fullscreen -> maximized
	 * keep the earlier saved offset. */
	if (*wasnormal) {
		save_fs_view(c, s->m);
	}
	fs_expel(wm, c, s->m);
	return true;
}

void
vswm_set_fullscreen(struct vswm *wm, struct client *c, bool on)
{
	struct sizing_ctx s = { .m = c->mon };
	bool restorefloat = false, wasnormal;

	if (!s.m || on == c->fullscreen) {
		return;
	}
	if (!sizing_snapshot(wm, &s, c)) {
		return;
	}
	if (on) {
		if (!sizing_enter(wm, &s, c, &restorefloat, &wasnormal)) {
			return;
		}
		s.ws = &s.m->ws[s.wsi];
		c->fullscreen = true;
		if (wasnormal) {
			c->restoretofloat = restorefloat;
		}
		vswm_sync_client_state(wm, c);
	} else if (c->fullscreen && !s.ws->col[s.colidx].maximized
			&& c->restoretofloat) {
		/* Unfullscreen and float in one call (also for normal-height
		 * share). */
		vswm_set_float_state(wm, c, false);
	} else {
		clear_fs(wm, c);
	}
	sizing_refresh(wm, &s, c);
}

void
vswm_set_maximized(struct vswm *wm, struct client *c, bool on)
{
	struct sizing_ctx s = { .m = c->mon };
	bool restorefloat = false, wasnormal, wasmax, isfloat = false;

	if (!s.m) {
		return;
	}
	wasmax = vswm_client_is_maximized(c);
	if (on == wasmax) {
		return;
	}
	if (!sizing_snapshot(wm, &s, c)) {
		return;
	}
	if (on) {
		if (!sizing_enter(wm, &s, c, &restorefloat, &wasnormal)) {
			return;
		}
		if (vswm_ws_find(s.m, c, &s.colidx, NULL, &isfloat) < 0
				|| isfloat) {
			return;
		}
		s.ws = &s.m->ws[s.wsi];
		s.ws->col[s.colidx].maximized = true;
		if (wasnormal) {
			c->restoretofloat = restorefloat;
		}
	} else if (!c->fullscreen && c->restoretofloat) {
		/* Unmaximize and float in one call (also for normal-height
		 * share). */
		vswm_set_float_state(wm, c, false);
	} else {
		/* When c is fullscreen, pending_sizing_mode() is Fullscreen,
		 * not Maximized: only clear is_pending_maximized. */
		s.ws->col[s.colidx].maximized = false;
		if (!c->fullscreen) {
			restore_fs_view(c, s.m);
		}
	}
	vswm_sync_client_state(wm, c);
	sizing_refresh(wm, &s, c);
}

void
vswm_toggle_float(struct vswm *wm, const union arg *a)
{
	(void)a;
	if (wm->sel) {
		vswm_set_float_state(wm, wm->sel, true);
	}
}

void
vswm_toggle_fs(struct vswm *wm, const union arg *a)
{
	(void)a;
	if (wm->sel) {
		vswm_set_fullscreen(wm, wm->sel, !wm->sel->fullscreen);
	}
}

void
vswm_consume_expel(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon;
	struct workspace *ws;
	struct column *col;
	struct client *c;
	int dir = a->i, ci, dst, prevscroll = 0;
	bool restoreprev = false;

	if (!m) {
		return;
	}
	ws = &m->ws[m->curws];
	if ((ws->layer && ws->ffocus) || !ws->n) {
		return;
	}
	ws->layer = 0;
	ci = ws->sel;
	col = &ws->col[ci];
	if (!(c = vswm_col_at(col, ws->selwin))) {
		return;
	}
	if (vswm_col_count(col) > 1) {
		/* Multi-window column: expel the focused window into its own
		 * column with the source column's underlying width and
		 * is_full_width, like niri RemovedTile.width / is_full_width.
		 * The new column is never itself maximized or fullscreen. */
		double prop = col->prop;
		int fixedw = col->fixedw;
		bool fullwidth = col->fullwidth;

		dst = dir < 0 ? ci : ci + 1;
		vswm_clear_views(ws);
		if (dir > 0) {
			vswm_save_view(&ws->temp, c, ws->scroll,
				ws->selwin);
		}
		vswm_col_unlink(col, c);
		vswm_client_tile(c);
		vswm_col_insert(wm, ws, c, dst);
		vswm_col_set_sizing(wm, &ws->col[dst], prop, fixedw,
			fullwidth, false);
		ws->sel = dst;
		ws->selwin = 0;
	} else {
		/* Lone window: consume it at the bottom of the adjacent
		 * column. */
		dst = ci + dir;
		if (dst < 0 || dst >= ws->n) {
			return;
		}
		/* niri Column::add_tile_at clears fullscreen/maximized on a
		 * non-tabbed target column. */
		vswm_clear_col_sizing(wm, &ws->col[dst]);
		/* Moving a lone fullscreen tile into a normal target column
		 * unfullscreens it. */
		c->fullscreen = false;
		/* niri restores the previous column's view when the new
		 * right-hand column is consumed back to the left. */
		if (dir < 0 && ci > 0 && ws->temp.valid
				&& ws->temp.win == c) {
			restoreprev = true;
			prevscroll = ws->temp.scroll;
		}
		vswm_clear_views(ws);
		vswm_col_unlink(col, c);
		vswm_client_tile(c);
		vswm_col_link(&ws->col[dst], c,
			vswm_col_count(&ws->col[dst]));
		vswm_ws_del_col(ws, ci);
		vswm_sync_client_state(wm, c);
		ws->sel = dir < 0 ? ci - 1 : ci;
		ws->selwin = vswm_col_count(&ws->col[ws->sel]) - 1;
		vswm_ws_clamp_sel(ws);
	}
	if (restoreprev) {
		ws->scroll = prevscroll;
	}
	vswm_refresh(wm, m);
}

void
vswm_toggle_max(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon;
	struct workspace *ws;
	struct column *col;

	(void)a;
	if (!m || !(ws = &m->ws[m->curws])->n
			|| (ws->layer && ws->ffocus) || !wm->sel) {
		return;
	}
	if (wm->sel->floating) {
		return;
	}
	/* Mod+e is niri toggle_full_width (maximize-column): toggles
	 * is_full_width on the column and never expels a tile. If
	 * is_pending_maximized is set, it acts as unmaximize. */
	col = &ws->col[ws->sel];
	/* niri Column::toggle_full_width never touches
	 * view_offset_to_restore. */
	if (col->maximized) {
		col->maximized = false;
		col->fullwidth = false;
	} else {
		col->fullwidth = !col->fullwidth;
	}
	vswm_sync_client_state(wm, wm->sel);
	vswm_refresh(wm, m);
}
