/* client.c: client lifecycle, rules application and WM state sync.
 *
 * New tiled windows are inserted to the right of the focused column.
 * Transients and fixed-height windows float instead.
 * Clients setting XUrgencyHint get the urgent border colour until focused.
 */
#include <stdlib.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include "client.h"
#include "dock.h"
#include "float.h"
#include "focus.h"
#include "imove.h"
#include "layout.h"
#include "mouse.h"
#include "rules.h"
#include "state.h"
#include "util.h"
#include "vswm.h"
#include "workspace.h"
#include "x11.h"

static void resolve_target(struct vswm *wm, struct client *c,
	const struct resolved_rules *rr, struct monitor **mp, int *wsip,
	struct client **parentp, bool *nexttop, int *pcolidxp,
	bool *pisfloatp);
static void read_wm_state(const struct vswm *wm, Window w,
	bool *fs, bool *max);

/* Read _NET_WM_STATE once for both fullscreen and maximized bits. */
static void
read_wm_state(const struct vswm *wm, Window w, bool *fs, bool *max)
{
	unsigned char *data = NULL;
	unsigned long n = 0, i;

	*fs = false;
	*max = false;
	if (vswm_get_prop(wm, w, wm->netatoms[NET_WM_STATE], XA_ATOM, 64,
			&data, &n) == 32) {
		for (i = 0; i < n; i++) {
			Atom a = ((Atom *)data)[i];

			if (a == wm->netatoms[NET_WM_STATE_FULLSCREEN]) {
				*fs = true;
			} else if (a == wm->netatoms[
					NET_WM_STATE_MAXIMIZED_VERT]
					|| a == wm->netatoms[
					NET_WM_STATE_MAXIMIZED_HORZ]) {
				*max = true;
			}
		}
	}
	if (data) {
		XFree(data);
	}
}

void
vswm_read_hints(const struct vswm *wm, struct client *c)
{
	XSizeHints h;
	long sup = 0;

	c->minw = 0;
	c->minh = 0;
	c->maxw = 0;
	c->maxh = 0;
	if (!XGetWMNormalHints(wm->dpy, c->win, &h, &sup)) {
		return;
	}
	if (sup & PMinSize) {
		c->minw = h.min_width;
		c->minh = h.min_height;
	}
	if (sup & PMaxSize) {
		c->maxw = h.max_width;
		c->maxh = h.max_height;
	}
}

struct client *
vswm_client_find(const struct vswm *wm, Window w)
{
	struct client *c;

	for (c = wm->clients; c; c = c->allnext) {
		if (c->win == w || c->frame == w) {
			return c;
		}
	}
	return NULL;
}

static void
resolve_target(struct vswm *wm, struct client *c,
	const struct resolved_rules *rr, struct monitor **mp, int *wsip,
	struct client **parentp, bool *nexttop, int *pcolidxp,
	bool *pisfloatp)
{
	struct monitor *m = wm->selmon ? wm->selmon : &wm->mons[0];
	struct client *parent = NULL;
	Window trans = None;
	int wsi = -1, pws = -1, pcolidx = 0;
	bool pisfloat = false, nextto = false, explicitmon = false;

	if (!XGetTransientForHint(wm->dpy, c->win, &trans)
			|| trans == None || trans == c->win) {
		trans = None;
	}
	c->trans = trans;
	if (trans != None) {
		parent = vswm_client_find(wm, trans);
	}
	if (parent && parent->mon) {
		pws = vswm_ws_find(parent->mon, parent, &pcolidx, NULL,
			&pisfloat);
	}

	/* niri send_initial_configure: an explicit open-on-output rule
	 * chooses the output; otherwise a transient follows its parent. An
	 * open-on-workspace rule alone does not detach a dialog from its
	 * parent's monitor/workspace because AddWindowTarget::NextTo wins
	 * when the configured output is None or matches the parent. */
	if (rr->openmon >= 1 && rr->openmon <= wm->nmons) {
		m = &wm->mons[rr->openmon - 1];
		explicitmon = true;
	}
	if (rr->openws >= 1 && rr->openws <= m->nws) {
		wsi = rr->openws - 1;
	} else {
		wsi = m->curws;
	}
	if (parent && parent->mon && pws >= 0) {
		if (!explicitmon) {
			m = parent->mon;
			wsi = pws;
		} else if (parent->mon == m) {
			/* niri only drops the parent when the configured output
			 * differs; on the same output NextTo wins. */
			wsi = pws;
		}
	}
	if (parent && parent->mon == m && pws == wsi) {
		nextto = true;
	}
	*mp = m;
	*wsip = wsi;
	*parentp = parent;
	*nexttop = nextto;
	if (pcolidxp) {
		*pcolidxp = pcolidx;
	}
	if (pisfloatp) {
		*pisfloatp = pisfloat;
	}
}

void
vswm_client_create(struct vswm *wm, Window w,
	const XWindowAttributes *attrs)
{
	struct monitor *m = wm->selmon ? wm->selmon : &wm->mons[0];
	struct workspace *ws;
	struct column *col;
	struct resolved_rules rr;
	XSetWindowAttributes frameattr = {
		.background_pixmap = None,
		.event_mask = SubstructureRedirectMask
			| SubstructureNotifyMask,
	};
	/* The border is part of the client window itself, so the frame adds
	 * no extents beyond it. */
	long extents[4] = { 0, 0, 0, 0 }, wmstate[2] = { 1, None };
	struct client *c, **tail, *parent = NULL, *oldwact;
	int wsi = -1, at, oldsel, oldwin, oldlayer, oldn;
	int pcolidx = 0;
	bool focus, wasactive, isfloat, hasfs, hasmax, wantmax;
	bool pisfloat = false, nextto = false;

	if (!(c = calloc(1, sizeof *c))) {
		vswm_die(wm, "out of memory");
	}
	c->win = w;
	c->mon = m;
	c->reqw = vswm_border_outset(attrs->width, wm->cfg.border);
	c->reqh = vswm_border_outset(attrs->height, wm->cfg.border);
	c->desktop = -1;
	c->bordercol = (unsigned long)-1;
	c->hidden = true;
	c->cx = -1;
	c->cy = -1;
	c->cw = -1;
	c->ch = -1;
	c->bw = -1;
	for (tail = &wm->clients; *tail; tail = &(*tail)->allnext) {
	}
	*tail = c;

	/* Reparent into a borderless frame to clip overflow at monitor
	 * seams. */
	c->frame = XCreateWindow(wm->dpy, wm->root, 0, 0, 1, 1, 0,
		CopyFromParent, InputOutput, CopyFromParent,
		CWBackPixmap | CWEventMask, &frameattr);
	XReparentWindow(wm->dpy, w, c->frame, 0, 0);
	XMapWindow(wm->dpy, w);
	vswm_grab_client_buttons(wm, w);

	XSelectInput(wm->dpy, w, PropertyChangeMask);
	c->takefocus = vswm_has_atom(wm, w, wm->wmatoms[WM_PROTOCOLS],
		wm->wmatoms[WM_TAKE_FOCUS]);
	vswm_read_input_hint(wm, c);
	vswm_resolve_client_rules(wm, w, &rr);
	c->hasfloatpos = rr.hasfloatpos;
	c->floatrel = rr.floatrel;
	c->floatx = rr.floatx;
	c->floaty = rr.floaty;
	vswm_read_hints(wm, c);
	read_wm_state(wm, w, &hasfs, &hasmax);
	c->fullscreen = hasfs;
	if (rr.openfullscreen != RULE_UNSET) {
		c->fullscreen = (rr.openfullscreen == RULE_ON);
	}
	wantmax = rr.openmaximized_to_edges == RULE_ON
		|| (hasmax && rr.openmaximized_to_edges != RULE_OFF);

	/* Target workspace: a transient follows its parent when no rule output
	 * differs, like niri's AddWindowTarget::NextTo. */
	resolve_target(wm, c, &rr, &m, &wsi, &parent, &nextto, &pcolidx,
		&pisfloat);

	ws = &m->ws[wsi];
	c->mon = m;
	oldn = ws->n;
	oldsel = ws->sel;
	oldwin = ws->selwin;
	oldlayer = ws->layer;
	oldwact = vswm_ws_focus(ws);
	wasactive = (m == wm->selmon && wsi == m->curws);

	/* Workspace-local activation (niri ActivateWindow). Only RULE_ON also
	 * switches monitor, active workspace and global focus. */
	if (rr.openfocused == RULE_ON) {
		focus = true;
	} else if (rr.openfocused == RULE_OFF) {
		focus = false;
	} else if (nextto) {
		focus = (oldwact == parent);
	} else {
		/* niri maps new windows with an activation token as
		 * ActivateWindow::Yes, so focus moves to the new window even
		 * when a fullscreen window is focused. */
		focus = true;
	}
	/* niri Workspace::add_tile: tile.restore_to_floating = is_floating
	 * before pending fullscreen/maximized forces the scrolling layout. */
	if (rr.openfloating != RULE_UNSET) {
		isfloat = (rr.openfloating == RULE_ON);
	} else {
		isfloat = vswm_should_float(c);
	}
	c->restoretofloat = isfloat;
	if (c->fullscreen || wantmax) {
		isfloat = false;
	}

	if (isfloat) {
		c->heightweight = 1.0;
		c->fw = vswm_rule_size_dim(wm, rr.defaultcolw, m->w,
			c->reqw);
		c->fh = vswm_rule_size_dim(wm, rr.defaultwinh, m->h,
			c->reqh);
		vswm_place_opened_float(wm, c, m, ws, parent, nextto,
			pisfloat, focus);
	} else {
		/* niri add_column(None): after target's active column; NextTo
		 * with a tiled parent: immediately right of the parent's
		 * column. */
		if (nextto && parent && !pisfloat) {
			at = vswm_clamp_int(pcolidx + 1, 0, ws->n);
		} else {
			at = vswm_insert_after(ws);
		}
		if (focus) {
			vswm_clear_view(&ws->view);
			/* niri prev_offset for
			 * activate_prev_column_on_removal */
			if (oldn > 0 && at == oldsel + 1) {
				vswm_save_view(&ws->temp, c, ws->scroll,
					oldwin);
			} else {
				vswm_clear_view(&ws->temp);
			}
		}
		col = vswm_col_insert(wm, ws, c, at);
		if (focus) {
			ws->sel = vswm_clamp_int(at, 0, ws->n - 1);
			ws->selwin = 0;
			ws->layer = 0;
			vswm_ws_clamp_sel(ws);
		} else {
			ws->sel = vswm_clamp_int(at <= oldsel
				? oldsel + 1 : oldsel, 0, ws->n - 1);
			ws->selwin = oldwin;
			ws->layer = oldlayer;
			vswm_ws_clamp_sel(ws);
		}
		vswm_apply_tiled_rules(wm, m, col, c, &rr, wantmax);
		/* niri compositor.rs re-applies set_maximized after add_window
		 * when a fullscreen window also requested maximized-to-edges
		 * (the initial configure can only carry one state). */
		if (c->fullscreen && wantmax) {
			col->maximized = true;
		}
	}
	/* On a background workspace arrange() will not run to publish
	 * maximized. */
	vswm_sync_client_state(wm, c);

	XChangeProperty(wm->dpy, w, wm->netatoms[NET_FRAME_EXTENTS],
		XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)extents, 4);
	XChangeProperty(wm->dpy, w, wm->wmatoms[WM_STATE],
		wm->wmatoms[WM_STATE], 32, PropModeReplace,
		(unsigned char *)wmstate, 2);
	vswm_ws_tail(m);
	if (rr.openfocused == RULE_ON) {
		/* ActivateWindow::Yes: activate monitor, workspace and
		 * window. */
		if (wsi != m->curws) {
			vswm_set_cur_ws(wm, m, wsi, false);
		} else {
			vswm_relayout(wm, m);
		}
	} else if (wasactive && vswm_ws_focus(ws) != oldwact) {
		/* niri update_keyboard_focus follows the workspace's active
		 * window. ActivateWindow::No still changes it when the
		 * workspace was empty. */
		vswm_relayout(wm, m);
	} else {
		if (!wasactive) {
			/* Background target workspace keeps its own active
			 * state and view. */
			if (!oldn) {
				ws->scroll = 0;
			}
			if (focus || !oldn) {
				vswm_fit_scroll(wm, ws, m);
			}
		}
		vswm_set_border(wm, c);
		if (wsi == m->curws) {
			vswm_rearrange(wm, m);
		}
		vswm_publish_desktops(wm);
	}
	vswm_publish_clients(wm);
}

void
vswm_client_destroy(struct vswm *wm, struct client *c, bool destroyed)
{
	struct monitor *m = c->mon;
	struct workspace *ws;
	struct client **link, *x;
	int wsi, colidx = 0, winidx = 0;
	bool isfloat = false, wassel = (c == wm->sel);

	vswm_im_client_gone(wm, c);
	if (!m) {
		return;
	}
	if (wm->mouse.client == c) {
		wm->mouse.active = false;
		wm->mouse.client = NULL;
	}
	for (link = &wm->clients; *link && *link != c;
			link = &(*link)->allnext) {
	}
	if (*link) {
		*link = c->allnext;
	}
	/* XIDs can be reused: forget transient links to the dying window. */
	for (x = wm->clients; x; x = x->allnext) {
		if (x->trans == c->win) {
			x->trans = None;
		}
	}
	if (wassel) {
		wm->sel = NULL;
	}

	if (!destroyed) {
		long wmstate[2] = { 0, None };

		XSelectInput(wm->dpy, c->win, NoEventMask);
		XUngrabButton(wm->dpy, AnyButton, AnyModifier, c->win);
		XSetWindowBorderWidth(wm->dpy, c->win, 0);
		XReparentWindow(wm->dpy, c->win, wm->root, c->cx,
			c->cy);
		XChangeProperty(wm->dpy, c->win, wm->wmatoms[WM_STATE],
			wm->wmatoms[WM_STATE], 32, PropModeReplace,
			(unsigned char *)wmstate, 2);
		XDeleteProperty(wm->dpy, c->win,
			wm->netatoms[NET_WM_DESKTOP]);
	}
	XDestroyWindow(wm->dpy, c->frame);
	if (vswm_dock_update(wm, c->win, true)) {
		vswm_apply_struts(wm);
	}

	if ((wsi = vswm_ws_find(m, c, &colidx, &winidx, &isfloat)) >= 0) {
		ws = &m->ws[wsi];
		if (isfloat) {
			if (ws->view.win == c) {
				vswm_clear_view(&ws->view);
			}
			if (ws->temp.win == c) {
				vswm_clear_view(&ws->temp);
			}
			vswm_float_detach(ws, c);
		} else {
			int colgone = vswm_col_count(
				&ws->col[colidx]) == 1;
			int restoretemp = colgone && colidx > 0
				&& ws->temp.valid && ws->temp.win == c
				&& colidx == ws->sel;
			int tempselwin = ws->temp.selwin;
			int tempscroll = ws->temp.scroll;
			int removedw = (colgone && colidx < ws->sel)
				? vswm_col_width(wm, ws, colidx, m)
					+ wm->cfg.gap : 0;

			if (ws->view.win == c) {
				vswm_clear_view(&ws->view);
			}
			if (!restoretemp && (ws->temp.win == c
					|| colidx < ws->sel)) {
				vswm_clear_view(&ws->temp);
			}
			vswm_ws_unlink(ws, colidx, c);
			if (restoretemp) {
				/* niri activate_prev_column_on_removal: back
				 * to the previous column and view offset. */
				vswm_clear_view(&ws->temp);
				if (ws->n) {
					int nwin;

					ws->sel = colidx - 1;
					nwin = vswm_col_count(
						&ws->col[ws->sel]);
					ws->selwin = vswm_clamp_int(
						tempselwin, 0,
						vswm_max_int(0, nwin - 1));
					vswm_ws_clamp_sel(ws);
				}
				ws->scroll = tempscroll;
			} else if (removedw) {
				/* Left column closed: shift the view left
				 * with the strip so remaining windows keep
				 * their exact screen positions. */
				ws->scroll -= removedw;
			}
			/* niri: tiling empty but floats remain -> focus
			 * stays on floating. */
			if (!ws->n && ws->floats) {
				ws->layer = 1;
			}
		}
		/* niri remove_window: prune emptied non-current, non-tail
		 * workspaces even when the window closes on a background
		 * workspace. */
		vswm_ws_prune(m, wsi);
	}
	free(c);
	if (wm->shuttingdown) {
		return;
	}
	vswm_publish_clients(wm);
	if (m == wm->selmon || wassel) {
		vswm_relayout(wm, m);
	} else {
		vswm_rearrange(wm, m);
		if (wsi >= 0) {
			vswm_publish_desktops(wm);
		}
	}
}

void
vswm_close_window(const struct vswm *wm, Window w)
{
	if (vswm_has_atom(wm, w, wm->wmatoms[WM_PROTOCOLS],
			wm->wmatoms[WM_DELETE_WINDOW])) {
		vswm_send_proto(wm, w, wm->wmatoms[WM_DELETE_WINDOW]);
	} else {
		XKillClient(wm->dpy, w);
	}
}

void
vswm_kill_client(struct vswm *wm, const union arg *a)
{
	(void)a;
	if (wm->sel) {
		vswm_close_window(wm, wm->sel->win);
	}
}
