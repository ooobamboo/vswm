/* mouse.c: button grabs, drag/resize gestures and wheel bind dispatch. */
#include <stdlib.h>

#include <X11/Xlib.h>

#include "client.h"
#include "float.h"
#include "focus.h"
#include "imove.h"
#include "keybind.h"
#include "layout.h"
#include "main.h"
#include "mouse.h"
#include "state.h"
#include "util.h"
#include "vswm.h"
#include "workspace.h"

void
vswm_mouse_cooldowns_reset(struct vswm *wm)
{
	free(wm->button_last);
	wm->button_last = NULL;
	wm->nbutton_last = wm->nbuttonbinds;
	if (wm->nbutton_last && !(wm->button_last
			= calloc(wm->nbutton_last, sizeof *wm->button_last))) {
		vswm_die(wm, "out of memory");
	}
}

static int edge_at(int pos, int start, int len);
static void drag_start(struct vswm *wm, struct client *c,
	XButtonEvent *e);
static void drag_update(struct vswm *wm, int rx, int ry);

void
vswm_grab_client_buttons(const struct vswm *wm, Window w)
{
	/* Click buttons focus and replay the press. Wheel buttons (4-7) do
	 * not change focus, matching niri's pointer axis handling. */
	static const unsigned int btns[] = {
		Button1, Button2, Button3, BUTTON_8, BUTTON_9,
	};
	unsigned int mods[4];
	size_t i, j;

	vswm_fill_lock_mods(wm, mods);
	for (i = 0; i < sizeof mods / sizeof mods[0]; i++) {
		for (j = 0; j < sizeof btns / sizeof btns[0]; j++) {
			XGrabButton(wm->dpy, btns[j], mods[i], w, False,
				ButtonPressMask | ButtonReleaseMask,
				GrabModeSync, GrabModeAsync, None, None);
		}
	}
}

static int
edge_at(int pos, int start, int len)
{
	int rel = pos - start;

	/* niri resize_edges_under: first/last third of the tile. */
	if (rel * 3 < len) {
		return -1;
	}
	if (rel * 3 > 2 * len) {
		return 1;
	}
	return 0;
}

static void
drag_start(struct vswm *wm, struct client *c, XButtonEvent *e)
{
	struct monitor *m = c->mon;
	struct workspace *ws = NULL;
	struct column *col = NULL;

	if (!m) {
		return;
	}
	if (e->button == wm->cfg.mouse_float) {
		vswm_focus_client(wm, c, false);
		vswm_set_float_state(wm, c, true);
		return;
	}
	if (wm->mouse.active || wm->mouse.client) {
		return;
	}
	wm->mouse.moving = (e->button == wm->cfg.mouse_move);
	/* niri (input/mod.rs): Mod+LMB move and Mod+RMB resize both activate
	 * (focus) the window under the cursor on button press before starting
	 * the gesture. */
	if (c != wm->sel) {
		vswm_focus_client(wm, c, true);
	}
	if (wm->mouse.moving && !c->floating) {
		vswm_im_start(wm, c, e);
		return;
	}
	if (!c->floating) {
		ws = &m->ws[m->curws];
		if (c->fullscreen || !ws->n) {
			return;
		}
		col = &ws->col[ws->sel];
		/* niri interactive_resize_begin refuses non-normal sizing
		 * modes (fullscreen / maximized-to-edges). */
		if (col->maximized) {
			return;
		}
	}
	wm->mouse.startx = e->x_root;
	wm->mouse.starty = e->y_root;
	wm->mouse.edgedx = edge_at(e->x_root, c->cx,
		vswm_border_outset(c->cw, c->bw));
	wm->mouse.edgedy = edge_at(e->y_root, c->cy,
		vswm_border_outset(c->ch, c->bw));
	if (!wm->mouse.moving && !wm->mouse.edgedx && !wm->mouse.edgedy) {
		/* niri starts no interactive resize when the pointer is in
		 * the middle third of both axes. */
		return;
	}
	wm->mouse.client = c;

	if (c->floating) {
		wm->mouse.floatx = c->fx;
		wm->mouse.floaty = c->fy;
		wm->mouse.floatw = c->fw;
		wm->mouse.floath = c->fh;
	} else {
		wm->mouse.colw = vswm_col_width(wm, ws, ws->sel, m);
		if (!c->fixedh) {
			vswm_autos_only(wm, col);
			c->fixedh = vswm_border_outset(c->ch,
				wm->cfg.border);
		}
		wm->mouse.winh = c->fixedh;
		/* Top edge resize is disabled for the first tile. */
		if (wm->mouse.edgedy < 0 && col->c == c) {
			wm->mouse.edgedy = 0;
		}
	}
	/* niri MoveGrab uses the drag_start_px threshold for floating moves
	 * too; keep the press pending until the pointer moves far enough. */
	wm->mouse.active = !(wm->mouse.moving && c->floating);
}

static void
drag_update(struct vswm *wm, int rx, int ry)
{
	struct monitor *m;
	int dx, dy;

	if (!wm->mouse.active) {
		long ddx, ddy, th;

		if (!wm->mouse.moving || !wm->mouse.client) {
			return;
		}
		ddx = rx - wm->mouse.startx;
		ddy = ry - wm->mouse.starty;
		th = wm->cfg.drag_start_px;
		if (ddx * ddx + ddy * ddy < th * th) {
			return;
		}
		wm->mouse.active = true;
	}
	m = wm->mouse.client->mon;
	dx = rx - wm->mouse.startx;
	dy = ry - wm->mouse.starty;

	if (wm->mouse.moving) {
		if (!wm->mouse.client->floating) {
			wm->mouse.active = false;
			return;
		}
		wm->mouse.client->fx = wm->mouse.floatx + dx;
		wm->mouse.client->fy = wm->mouse.floaty + dy;
		vswm_float_save_pos(wm->mouse.client,
			wm->mouse.client->mon, wm->mouse.client->fx,
			wm->mouse.client->fy);
	} else if (wm->mouse.client->floating) {
		wm->mouse.client->fw = wm->mouse.floatw
			+ wm->mouse.edgedx * dx;
		wm->mouse.client->fh = wm->mouse.floath
			+ wm->mouse.edgedy * dy;
		vswm_fit_float_hints(wm, wm->mouse.client);
		if (wm->mouse.edgedx < 0) {
			wm->mouse.client->fx = wm->mouse.floatx
				+ wm->mouse.floatw - wm->mouse.client->fw;
		}
		if (wm->mouse.edgedy < 0) {
			wm->mouse.client->fy = wm->mouse.floaty
				+ wm->mouse.floath - wm->mouse.client->fh;
		}
		vswm_float_save_pos(wm->mouse.client,
			wm->mouse.client->mon, wm->mouse.client->fx,
			wm->mouse.client->fy);
	} else {
		struct workspace *ws;
		struct column *col;
		int wsi, colidx = 0;
		bool isfloat = false;

		wsi = vswm_ws_find(m, wm->mouse.client, &colidx, NULL,
			&isfloat);
		if (wsi < 0 || wsi != m->curws || isfloat
				|| colidx >= m->ws[wsi].n) {
			wm->mouse.active = false;
			return;
		}
		ws = &m->ws[wsi];
		col = &ws->col[colidx];
		if (wm->mouse.edgedx) {
			int oldw = vswm_col_width(wm, ws, colidx, m);
			int neww, ddx = dx;

			/* niri doubles the horizontal delta when the focused
			 * column is centered, since the view offset shifts
			 * with the column. */
			if (wm->cfg.center_focused_column == CENTER_ALWAYS) {
				ddx *= 2;
			}
			vswm_set_col_width(wm, col, m, wm->mouse.colw
				+ wm->mouse.edgedx * ddx);
			neww = vswm_col_width(wm, ws, colidx, m);
			if (wm->mouse.edgedx < 0) {
				ws->scroll += neww - oldw;
			}
		}
		if (wm->mouse.edgedy) {
			vswm_set_win_height(wm, m, col, wm->mouse.client,
				wm->mouse.winh + wm->mouse.edgedy * dy);
		}
	}
	if (!wm->mouse.moving) {
		vswm_ensure_visible(wm, m);
	}
	vswm_arrange(wm, m);
}

void
vswm_mouse_event(struct vswm *wm, XEvent *e)
{
	struct client *c;
	uint64_t now;
	size_t bi;

	switch (e->type) {
	case ButtonPress:
		wm->lastinput = e->xbutton.time;
		if (vswm_im_active(wm)) {
			vswm_im_button_press(wm, e->xbutton.button);
			break;
		}
		if (wm->mouse.active || wm->mouse.client) {
			break;
		}
		/* Configured mouse button / wheel binds (niri WheelScroll /
		 * side buttons). Root passive grabs are GrabModeAsync;
		 * handled binds consume the press. */
		for (bi = 0; bi < wm->nbuttonbinds; bi++) {
			if (wm->buttonbinds[bi].button
					!= e->xbutton.button
					|| vswm_clean_mask(wm,
						wm->buttonbinds[bi].mod)
					!= vswm_clean_mask(wm,
						e->xbutton.state)) {
				continue;
			}
			now = vswm_now_ms();
			if (!wm->buttonbinds[bi].cooldown_ms
					|| !wm->button_last[bi]
					|| (now - wm->button_last[bi])
					>= wm->buttonbinds[bi].cooldown_ms) {
				wm->button_last[bi] = now;
				wm->buttonbinds[bi].func(wm,
					&wm->buttonbinds[bi].arg);
				vswm_dump_state(wm);
			}
			return;
		}
		c = vswm_client_find(wm, e->xbutton.window);
		if (!c) {
			c = vswm_client_find(wm, e->xbutton.subwindow);
		}
		if (!c) {
			break;
		}
		if (vswm_clean_mask(wm, e->xbutton.state)
				& wm->cfg.modkey) {
			drag_start(wm, c, &e->xbutton);
		} else {
			vswm_focus_client(wm, c, true);
		}
		if (e->xbutton.window != wm->root) {
			XAllowEvents(wm->dpy, ReplayPointer,
				CurrentTime);
			XSync(wm->dpy, False);
		}
		break;
	case MotionNotify:
		if (vswm_im_active(wm) || wm->mouse.active
				|| (wm->mouse.client && wm->mouse.moving)) {
			XEvent next;
			int rx = e->xmotion.x_root;
			int ry = e->xmotion.y_root;

			/* Coalesce queued motion events to one update per
			 * frame. */
			while (XCheckTypedEvent(wm->dpy, MotionNotify,
					&next)) {
				rx = next.xmotion.x_root;
				ry = next.xmotion.y_root;
			}
			if (vswm_im_active(wm)) {
				vswm_im_motion(wm, rx, ry);
			} else {
				drag_update(wm, rx, ry);
			}
		}
		break;
	case ButtonRelease:
		if (vswm_im_active(wm)) {
			vswm_im_button_release(wm, e->xbutton.x_root,
				e->xbutton.y_root, e->xbutton.button);
			break;
		}
		if (wm->mouse.client
				&& (e->xbutton.button
					== wm->cfg.mouse_resize
				|| e->xbutton.button == wm->cfg.mouse_move)) {
			wm->mouse.active = false;
			wm->mouse.client = NULL;
		}
		break;
	}
}
