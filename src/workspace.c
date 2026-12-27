/* workspace.c: workspace membership, lookup and transfers.
 *
 * A workspace always keeps an empty tail workspace at the bottom; workspace
 * number keys clamp to the last existing workspace rather than synthesizing
 * empty ones in between. Emptied source workspaces are pruned so workspaces
 * stay packed. Floating windows live in the floating layer, not in columns;
 * column moves over the floating layer carry the active floating window like
 * niri. */
#include <stdlib.h>
#include <string.h>

#include "float.h"
#include "focus.h"
#include "layout.h"
#include "monitor.h"
#include "state.h"
#include "util.h"
#include "vswm.h"
#include "workspace.h"

static bool transfer_col(struct workspace *srcws, struct monitor *dstmon,
	struct workspace *dstws);
static bool transfer_win(const struct vswm *wm, struct workspace *srcws,
	struct monitor *dstmon, struct workspace *dstws);
static void transfer_float(const struct vswm *wm, struct workspace *srcws,
	struct monitor *dstmon, struct workspace *dstws, struct client *c,
	bool focus, bool changed_mon);
static void move_mon(struct vswm *wm, int dx, int dy, bool window);
static void move_to_ws(struct vswm *wm, int target, bool window);
static void ws_restore_focus(struct monitor *m, int wsi,
	struct client *wf);

int
vswm_ws_find(const struct monitor *m, const struct client *c,
	int *colidx, int *winidx, bool *isfloat)
{
	struct client *x;
	int i, j, k, step, base;

	/* Search the current workspace first: most lookups target it. */
	base = (m->curws >= 0 && m->curws < m->nws) ? m->curws : 0;
	for (step = 0; step < m->nws; step++) {
		i = base + step;
		if (i >= m->nws) {
			i -= m->nws;
		}
		for (x = m->ws[i].floats; x; x = x->next) {
			if (x == c) {
				if (isfloat) {
					*isfloat = true;
				}
				return i;
			}
		}
		for (j = 0; j < m->ws[i].n; j++) {
			k = vswm_col_index(&m->ws[i].col[j], c);
			if (k >= 0) {
				if (colidx) {
					*colidx = j;
				}
				if (winidx) {
					*winidx = k;
				}
				if (isfloat) {
					*isfloat = false;
				}
				return i;
			}
		}
	}
	return -1;
}

void
vswm_ws_tail(struct monitor *m)
{
	struct workspace *ws;

	/* Every monitor keeps an empty workspace at the tail. */
	if (!m || m->nws < 1 || m->nws >= MAX_WS) {
		return;
	}
	ws = &m->ws[m->nws - 1];
	if (ws->n || ws->floats) {
		memset(&m->ws[m->nws++], 0, sizeof *ws);
	}
}

void
vswm_ws_prune(struct monitor *m, int at)
{
	if (at < 0 || at >= m->nws - 1 || at == m->curws
			|| m->ws[at].n || m->ws[at].floats) {
		return;
	}
	free(m->ws[at].col);
	memmove(&m->ws[at], &m->ws[at + 1],
		(size_t)(m->nws - at - 1) * sizeof *m->ws);
	memset(&m->ws[--m->nws], 0, sizeof m->ws[0]);
	if (m->curws > at) {
		m->curws--;
	}
}

void
vswm_set_cur_ws(struct vswm *wm, struct monitor *m, int idx, bool bottom)
{
	struct workspace *ws;
	int old, n;

	if (!m || idx < 0) {
		return;
	}
	if (idx >= m->nws) {
		idx = m->nws - 1;
	}
	old = m->curws;
	m->curws = idx;
	ws = &m->ws[idx];
	ws->sel = vswm_clamp_int(ws->sel, 0, vswm_max_int(0, ws->n - 1));
	ws->selwin = ws->n ? ws->col[ws->sel].selwin : 0;
	n = ws->n ? vswm_col_count(&ws->col[ws->sel]) : 0;
	if (ws->selwin >= n) {
		ws->selwin = (bottom && n) ? n - 1 : 0;
	}
	vswm_ws_clamp_sel(ws);
	vswm_ws_tail(m);
	vswm_ws_prune(m, old);
	vswm_relayout(wm, m);
}

static bool
transfer_col(struct workspace *srcws, struct monitor *dstmon,
	struct workspace *dstws)
{
	struct column col, *dstcol;
	struct client *c;
	int selwin, at, prevselwin = 0, prevscroll = 0;
	bool restoreprev;

	if (!srcws->n || (srcws->layer && srcws->ffocus)) {
		return false;
	}
	restoreprev = srcws->sel > 0 && srcws->temp.valid
		&& vswm_col_index(&srcws->col[srcws->sel],
			srcws->temp.win) >= 0;
	if (restoreprev) {
		prevselwin = srcws->temp.selwin;
		prevscroll = srcws->temp.scroll;
	}
	col = srcws->col[srcws->sel];
	selwin = srcws->selwin;
	at = srcws->sel;
	vswm_ws_del_col(srcws, srcws->sel);
	if (restoreprev) {
		vswm_ws_restore_prev(srcws, at, prevselwin, prevscroll);
	}
	if (!srcws->n && srcws->floats) {
		srcws->layer = 1;
	}
	vswm_clear_views(srcws);
	/* niri add_column(None, ...): insert right after target's active
	 * column. */
	at = vswm_insert_after(dstws);
	dstcol = vswm_ws_insert_col(dstws, at);
	*dstcol = col;
	for (c = dstcol->c; c; c = c->next) {
		c->mon = dstmon;
	}
	dstws->sel = at;
	dstws->selwin = selwin;
	vswm_ws_clamp_sel(dstws);
	dstws->layer = 0;
	vswm_clear_views(dstws);
	return true;
}

/* Move a tiled window into a new column on dstws, keeping the niri
 * RemovedTile.width / is_full_width / pending sizing semantics. */
static void
transfer_tile(const struct vswm *wm, struct workspace *srcws,
	struct monitor *dstmon, struct workspace *dstws, struct client *c,
	int colidx, struct column *col)
{
	double wprop = col->prop;
	int wfixed = col->fixedw;
	bool wasfs = c->fullscreen;
	bool wasmax = col->maximized;
	bool wasfw = col->fullwidth;

	{
		int prevselwin = 0, prevscroll = 0;
		bool restoreprev = vswm_ws_prev_view(srcws, colidx, c,
			&prevselwin, &prevscroll);

		vswm_ws_unlink(srcws, colidx, c);
		if (restoreprev) {
			vswm_ws_restore_prev(srcws, colidx, prevselwin,
				prevscroll);
		}
	}
	c->mon = dstmon;
	vswm_col_add(wm, dstws, c, vswm_insert_after(dstws));
	vswm_col_set_sizing(wm, &dstws->col[dstws->sel], wprop, wfixed,
		wasfw, wasfs ? false : wasmax);
	c->fullscreen = wasfs;
	c->restoretofloat = false;
	vswm_client_tile(c);
}

static void
transfer_float(const struct vswm *wm, struct workspace *srcws,
	struct monitor *dstmon, struct workspace *dstws, struct client *c,
	bool focus, bool changed_mon)
{
	vswm_float_detach(srcws, c);
	c->mon = dstmon;
	if (changed_mon) {
		/* niri keeps the floating position fraction of the work area,
		 * so a move to another output re-places it proportionally. */
		vswm_float_recompute(c,
			vswm_float_dimension(wm, c->fw, c->minw, c->maxw,
				dstmon->w),
			vswm_float_dimension(wm, c->fh, c->minh, c->maxh,
				dstmon->h));
	}
	vswm_float_attach(dstws, c, focus);
	c->restoretofloat = true;
}

static bool
transfer_win(const struct vswm *wm, struct workspace *srcws,
	struct monitor *dstmon, struct workspace *dstws)
{
	struct column *col;
	struct client *c;

	if (srcws->ffocus && (srcws->layer || !srcws->n)) {
		transfer_float(wm, srcws, dstmon, dstws, srcws->ffocus,
			true, true);
		vswm_clear_views(srcws);
		vswm_clear_views(dstws);
		return true;
	}
	if (!srcws->n) {
		return false;
	}
	col = &srcws->col[srcws->sel];
	if (!(c = vswm_col_at(col, srcws->selwin))) {
		return false;
	}
	/* niri Monitor::move_to_workspace: window move removes the tile and
	 * adds it as a new column on the target. */
	transfer_tile(wm, srcws, dstmon, dstws, c, srcws->sel, col);
	vswm_clear_views(srcws);
	vswm_clear_views(dstws);
	return true;
}

static void
move_mon(struct vswm *wm, int dx, int dy, bool window)
{
	struct monitor *m = wm->selmon, *target;
	struct workspace *srcws, *dstws;
	bool moved, iswin;

	if (!m || !(target = vswm_mon_dir(wm, m, dx, dy)) || target == m) {
		return;
	}
	srcws = &m->ws[m->curws];
	dstws = &target->ws[target->curws];
	/* niri move_column_to_output moves the active floating window. */
	iswin = window || (srcws->layer && srcws->ffocus);
	moved = iswin ? transfer_win(wm, srcws, target, dstws)
		: transfer_col(srcws, target, dstws);
	if (!moved) {
		return;
	}
	vswm_ws_tail(target);
	vswm_relayout(wm, m);
	vswm_relayout(wm, target);
}

static void
move_to_ws(struct vswm *wm, int target, bool window)
{
	struct monitor *m = wm->selmon;
	struct workspace *srcws, *dstws;
	int old;
	bool moved, iswin;

	if (!m || target < 0 || target >= MAX_WS) {
		return;
	}
	target = vswm_min_int(target, m->nws - 1);
	old = m->curws;
	if (target == old) {
		return;
	}
	srcws = &m->ws[old];
	dstws = &m->ws[target];
	/* niri move_column_to_workspace moves the active floating window. */
	iswin = window || (srcws->layer && srcws->ffocus);
	moved = iswin ? transfer_win(wm, srcws, m, dstws)
		: transfer_col(srcws, m, dstws);
	if (!moved) {
		return;
	}
	vswm_set_cur_ws(wm, m, target,
		iswin ? false : (target < old && !dstws->layer));
}

void
vswm_switch_ws(struct vswm *wm, const union arg *a)
{
	vswm_set_cur_ws(wm, wm->selmon, a->i, false);
}

void
vswm_move_col_to_ws(struct vswm *wm, const union arg *a)
{
	move_to_ws(wm, a->i, false);
}

void
vswm_step_col_to_ws(struct vswm *wm, const union arg *a)
{
	if (wm->selmon) {
		move_to_ws(wm, wm->selmon->curws + a->i, false);
	}
}

void
vswm_move_win_to_ws(struct vswm *wm, const union arg *a)
{
	move_to_ws(wm, a->i, true);
}

void
vswm_step_win_to_ws(struct vswm *wm, const union arg *a)
{
	if (wm->selmon) {
		move_to_ws(wm, wm->selmon->curws + a->i, true);
	}
}

void
vswm_send_col_mon(struct vswm *wm, const union arg *a)
{
	move_mon(wm, a->d.x, a->d.y, false);
}

void
vswm_send_win_mon(struct vswm *wm, const union arg *a)
{
	move_mon(wm, a->d.x, a->d.y, true);
}

void
vswm_move_col(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon;
	struct workspace *ws;
	struct column tmp;
	int dir = a->i;

	if (!m) {
		return;
	}
	if (wm->sel && wm->sel->floating) {
		wm->sel->fx += dir * wm->cfg.move_step;
		vswm_float_save_pos(wm->sel, wm->sel->mon, wm->sel->fx,
			wm->sel->fy);
		vswm_arrange(wm, m);
		return;
	}
	ws = &m->ws[m->curws];
	if (!ws->n) {
		return;
	}
	if (ws->sel + dir < 0 || ws->sel + dir >= ws->n) {
		if (wm->cfg.cross_edge) {
			move_mon(wm, dir, 0, false);
		}
		return;
	}
	tmp = ws->col[ws->sel];
	ws->col[ws->sel] = ws->col[ws->sel + dir];
	ws->col[ws->sel + dir] = tmp;
	ws->sel += dir;
	vswm_clear_views(ws);
	vswm_refresh(wm, m);
}

void
vswm_move_win(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon;
	struct workspace *ws;
	struct column *col;
	struct client *c;
	int dir = a->i, target;

	if (!m) {
		return;
	}
	if (wm->sel && wm->sel->floating) {
		wm->sel->fy += dir * wm->cfg.move_step;
		vswm_float_save_pos(wm->sel, wm->sel->mon, wm->sel->fx,
			wm->sel->fy);
		vswm_arrange(wm, wm->sel->mon);
		return;
	}
	ws = &m->ws[m->curws];
	if (!ws->n) {
		return;
	}
	col = &ws->col[ws->sel];
	if (!(c = vswm_col_at(col, ws->selwin))) {
		return;
	}
	if (ws->selwin + dir >= 0
			&& ws->selwin + dir < vswm_col_count(col)) {
		struct client **pp, *a, *b;

		if (c->fullscreen) {
			return;
		}
		/* Swap adjacent tiles in place like niri Column::move_down/
		 * move_up: unlinking would reset the remaining tile's auto
		 * height weight when the column had two windows. */
		pp = &col->c;
		if (dir > 0) {
			while (*pp && *pp != c) {
				pp = &(*pp)->next;
			}
			if (!*pp || !(*pp)->next) {
				return;
			}
			a = *pp;
			b = a->next;
		} else {
			while (*pp && (*pp)->next != c) {
				pp = &(*pp)->next;
			}
			if (!*pp) {
				return;
			}
			a = *pp;
			b = c;
		}
		a->next = b->next;
		b->next = a;
		*pp = b;
		ws->selwin += dir;
		vswm_ws_clamp_sel(ws);
		vswm_refresh(wm, m);
		return;
	}
	if (!wm->cfg.cross_edge || (target = m->curws + dir) < 0
			|| target >= m->nws) {
		return;
	}
	move_to_ws(wm, target, true);
}

void
vswm_step_ws(struct vswm *wm, const union arg *a)
{
	struct monitor *m = wm->selmon;

	if (m && m->curws + a->i >= 0 && m->curws + a->i < m->nws) {
		vswm_set_cur_ws(wm, m, m->curws + a->i, a->i < 0);
	}
}

void
vswm_ws_focus_set(struct workspace *ws, struct client *c, bool isfloat,
	int colidx, int winidx)
{
	if (isfloat) {
		ws->ffocus = c;
		ws->layer = 1;
	} else {
		if (colidx != ws->sel) {
			ws->prevsel = ws->sel;
		}
		ws->sel = colidx;
		ws->selwin = winidx;
		ws->layer = 0;
		vswm_ws_clamp_sel(ws);
	}
}

static void
ws_restore_focus(struct monitor *m, int wsi, struct client *wf)
{
	int ci = 0, wi = 0;
	bool isfl = false;

	if (!wf || wsi < 0 || wsi >= m->nws) {
		return;
	}
	if (vswm_ws_find(m, wf, &ci, &wi, &isfl) == wsi) {
		vswm_ws_focus_set(&m->ws[wsi], wf, isfl, ci, wi);
	}
}

void
vswm_move_client_to_ws(struct vswm *wm, struct client *c,
	struct monitor *tm, int lws)
{
	struct monitor *m = c->mon;
	struct workspace *srcws;
	struct client *srcfocus, *dstfocus;
	int wsi, colidx = 0, winidx = 0, lwsadj = lws;
	bool isfloat = false;

	if (!m || lws < 0 || lws >= tm->nws
			|| (wsi = vswm_ws_find(m, c, &colidx, &winidx,
				&isfloat)) < 0) {
		return;
	}
	if (m == tm && wsi == lws) {
		return;
	}
	srcws = &m->ws[wsi];
	srcfocus = vswm_ws_focus(srcws);
	dstfocus = vswm_ws_focus(&tm->ws[lws]);

	if (isfloat) {
		transfer_float(wm, srcws, tm, &tm->ws[lws], c, false,
			tm != m);
	} else {
		transfer_tile(wm, srcws, tm, &tm->ws[lws], c, colidx,
			&srcws->col[colidx]);
	}
	vswm_clear_views(srcws);
	vswm_clear_views(&tm->ws[lws]);

	/* Prune emptied non-current, non-tail source workspace. */
	if (wsi != m->curws && wsi < m->nws - 1
			&& m->ws[wsi].n == 0 && m->ws[wsi].floats == NULL) {
		vswm_ws_prune(m, wsi);
		if (m == tm && wsi < lws) {
			lwsadj--;
		}
	}
	if (srcfocus && srcfocus != c) {
		/* Find which workspace srcfocus now lives on (handles wsprune
		 * shifts). */
		int fwi_ws = vswm_ws_find(m, srcfocus, NULL, NULL, NULL);

		if (fwi_ws >= 0) {
			ws_restore_focus(m, fwi_ws, srcfocus);
		}
	}
	ws_restore_focus(tm, lwsadj, dstfocus);
	vswm_ws_clamp_sel(&tm->ws[lwsadj]);
	vswm_ws_tail(tm);
	vswm_sync_client_state(wm, c);
}
