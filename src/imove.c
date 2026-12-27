/* imove.c: niri-style interactive tiling window move.
 *
 * Adapted from niri's MoveGrab / Layout interactive_move, ScrollingSpace
 * insert_position() and insert_hint_area(), plus dnd_edge_view_scroll:
 *
 * - Pointer threshold before lifting (niri move_grab.rs 8px radius): below it
 *   the window stays in its column and only click-focus happens on release.
 * - Once lifted, the tile is removed from its workspace (like niri
 *   remove_window); remaining columns reflow without snapping the view back,
 *   and its frame follows the pointer 1:1 at a fixed pointer-ratio offset (no
 *   delta drift).
 * - Insert hint is niri's InsertHintElement: a filled translucent face
 *   (FocusRing with width = 0, is_border = false), default
 *   rgba(127, 200, 255, 128), drawn above workspaces and below the dragged
 *   window. It is never raised above the dragged frame (not even transiently)
 *   so compositors cannot sample an intermediate stacking order; the dragged
 *   frame fades to niri's INTERACTIVE_MOVE_ALPHA (0.75) via
 *   _NET_WM_WINDOW_OPACITY so the hint below shows through. Uses a 32-bit ARGB
 *   visual when a compositor is present, and a pre-blended opaque face
 *   otherwise.
 * - Edge auto-scroll uses niri dnd_edge_view_scroll defaults: trigger_width
 *   30px linear ramp, delay_ms 100 dwell before starting, max_speed 1500 px/s,
 *   and niri's DnD bounds: view left edge from -view_width (a full screen of
 *   blank space to the left of column 0) up to the last column's right edge.
 * - On release the view snaps directly to the fitted target, matching niri with
 *   animations off (no animation, no spring, no bounce even after overscrolled
 *   blank-space scrolling).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include "float.h"
#include "focus.h"
#include "imove.h"
#include "layout.h"
#include "state.h"
#include "util.h"
#include "vswm.h"
#include "workspace.h"
#include "x11.h"

static void im_clear_drag(struct imove_state *im);
static void im_opacity(struct vswm *wm, struct client *c, bool translucent);
static void hint_rgb(const struct vswm *wm, unsigned char *r,
	unsigned char *g, unsigned char *b);
static void hint_create(struct vswm *wm);
static void hint_hide(struct vswm *wm);
static void hint_show(struct vswm *wm, int x, int y, int w, int h);
static void place_dragged_frame(struct vswm *wm);
static struct monitor *mon_at_point(struct vswm *wm, int px, int py);
static void compute_insert_position(struct vswm *wm, struct workspace *ws,
	struct monitor *m);
static void im_render_frame(struct vswm *wm);
static double scroll_zone_norm(const struct vswm *wm,
	const struct monitor *m);
static void im_autoscroll_update(struct vswm *wm, int apply_now);
static void im_lift(struct vswm *wm);
static void im_reset(struct vswm *wm);
static int fitted_scroll(const struct vswm *wm, struct workspace *ws,
	struct monitor *m);

/* Reset the transient drag state while keeping the cached hint window. */
static void
im_clear_drag(struct imove_state *im)
{
	im->state = IM_IDLE;
	im->c = NULL;
	im->button = 0;
	im->srcmon = NULL;
	im->srcwsi = 0;
	im->startx = 0;
	im->starty = 0;
	im->curx = 0;
	im->cury = 0;
	im->rx = 0;
	im->ry = 0;
	im->ow = 0;
	im->oh = 0;
	im->prop = 0;
	im->fixedw = 0;
	im->fullwidth = false;
	im->tmon = NULL;
	im->poskind = 0;
	im->p1 = 0;
	im->p2 = 0;
	im->hx = 0;
	im->hy = 0;
	im->hw = 0;
	im->hh = 0;
	im->hinton = false;
	im->inzone = false;
	im->scroll_f = 0;
	im->zone_since = 0;
	im->lasttick = 0;
	im->due = 0;
	im->tick_us = 0;
	im->stack_dirty = false;
	im->dropfloat = false;
}

/* niri INTERACTIVE_MOVE_ALPHA = 0.75: fade the dragged tile while lifted so
 * the insert hint stacked underneath shows through it. The frame window belongs
 * to the WM, so setting _NET_WM_WINDOW_OPACITY on it never touches a client's
 * own opacity property; compositors without EWMH opacity simply ignore it. */
static void
im_opacity(struct vswm *wm, struct client *c, bool translucent)
{
	unsigned long op = 0xC0000000UL;	/* 0.75 * 0xffffffff */

	if (!c || !c->frame) {
		return;
	}
	if (!wm->imove.opacityatom) {
		wm->imove.opacityatom = XInternAtom(wm->dpy,
			"_NET_WM_WINDOW_OPACITY", False);
	}
	if (translucent) {
		XChangeProperty(wm->dpy, c->frame,
			wm->imove.opacityatom, XA_CARDINAL, 32,
			PropModeReplace, (unsigned char *)&op, 1);
	} else {
		XDeleteProperty(wm->dpy, c->frame,
			wm->imove.opacityatom);
	}
}

static void
hint_rgb(const struct vswm *wm, unsigned char *r, unsigned char *g,
	unsigned char *b)
{
	XColor xc;
	unsigned short red = 127 * 257, green = 200 * 257, blue = 255 * 257;

	if (XParseColor(wm->dpy, wm->cmap, wm->cfg.hint_color, &xc)) {
		red = xc.red;
		green = xc.green;
		blue = xc.blue;
	}
	*r = (unsigned char)(red >> 8);
	*g = (unsigned char)(green >> 8);
	*b = (unsigned char)(blue >> 8);
}

static void
hint_create(struct vswm *wm)
{
	struct imove_state *im = &wm->imove;
	XSetWindowAttributes wa;
	unsigned char r, g, b;
	int a = vswm_clamp_int(wm->cfg.hint_alpha, 0, 255);
	char cmname[32], hex[8];
	XVisualInfo vi;
	XColor bg;
	Atom cm;
	double al;

	if (im->hintcreated) {
		return;
	}
	im->hintgeomvalid = false;
	hint_rgb(wm, &r, &g, &b);

	/* With a compositor running, use a 32-bit ARGB visual and premultiplied
	 * alpha so the hint blends exactly like niri's rgba(127,200,255,128).
	 */
	snprintf(cmname, sizeof cmname, "_NET_WM_CM_S%d", wm->screen);
	cm = XInternAtom(wm->dpy, cmname, False);
	if (XGetSelectionOwner(wm->dpy, cm) != None
			&& XMatchVisualInfo(wm->dpy, wm->screen, 32, TrueColor,
				&vi)) {
		im->hintcmap = XCreateColormap(wm->dpy, wm->root,
			vi.visual, AllocNone);
		wa.colormap = im->hintcmap;
		wa.border_pixel = 0;
		wa.background_pixel = ((unsigned long)a << 24)
			| ((unsigned long)((r * a + 127) / 255) << 16)
			| ((unsigned long)((g * a + 127) / 255) << 8)
			| (unsigned long)((b * a + 127) / 255);
		wa.override_redirect = True;
		wa.event_mask = 0;
		im->hintwin = XCreateWindow(wm->dpy, wm->root, -100, -100,
			1, 1, 0, 32, InputOutput, vi.visual,
			CWColormap | CWBorderPixel | CWBackPixel
			| CWOverrideRedirect | CWEventMask, &wa);
		im->hintcreated = true;
		return;
	}

	/* Bare X11 has no server-side alpha compositing: draw one filled face
	 * pre-blended with the root background colour so it still reads as a
	 * soft face rather than a solid saturated block. */
	/* niri default backdrop-color is 0.15 grey (#262626). */
	bg.red = 0x2626;
	bg.green = 0x2626;
	bg.blue = 0x2626;
	al = a / 255.0;
	snprintf(hex, sizeof hex, "#%02x%02x%02x",
		(int)(r * al + (bg.red >> 8) * (1.0 - al)),
		(int)(g * al + (bg.green >> 8) * (1.0 - al)),
		(int)(b * al + (bg.blue >> 8) * (1.0 - al)));
	memset(&wa, 0, sizeof wa);
	wa.override_redirect = True;
	wa.background_pixel = vswm_alloc_color(wm, hex);
	wa.event_mask = 0;
	im->hintwin = XCreateWindow(wm->dpy, wm->root, -100, -100, 1, 1,
		0, CopyFromParent, InputOutput, CopyFromParent,
		CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
	im->hintcreated = true;
}

static void
hint_hide(struct vswm *wm)
{
	struct imove_state *im = &wm->imove;

	if (!im->hintcreated || !im->hintmapped) {
		return;
	}
	XUnmapWindow(wm->dpy, im->hintwin);
	im->hintmapped = false;
	im->hintgeomvalid = false;
}

/* Move/resize the hint face. Mapping and stacking are handled by
 * im_render_frame(): the hint is mapped without restacking and placed directly
 * below the dragged frame, so it is never above it even for one frame. */
static void
hint_show(struct vswm *wm, int x, int y, int w, int h)
{
	struct imove_state *im = &wm->imove;

	if (!im->hinton) {
		hint_hide(wm);
		return;
	}
	hint_create(wm);
	w = vswm_max_int(1, w);
	h = vswm_max_int(1, h);
	/* Only touch the hint window when its rectangle actually changes; a
	 * redundant resize re-fills the whole translucent face on every frame.
	 */
	if (!im->hintgeomvalid || x != im->hlastx || y != im->hlasty
			|| w != im->hlasthw || h != im->hlasthh) {
		XMoveResizeWindow(wm->dpy, im->hintwin, x, y, w, h);
		im->hlastx = x;
		im->hlasty = y;
		im->hlasthw = w;
		im->hlasthh = h;
		im->hintgeomvalid = true;
	}
}

/* Pin the dragged frame to the pointer using the original pointer ratio. */
static void
place_dragged_frame(struct vswm *wm)
{
	struct imove_state *im = &wm->imove;
	struct client *c = im->c;
	int wx, wy, bw, innerw, innerh;
	XWindowChanges fchg = {0}, cchg = {0};
	unsigned int fmask = 0, cmask = 0;

	if (!c) {
		return;
	}
	wx = im->curx - vswm_roundi(im->rx * im->ow);
	wy = im->cury - vswm_roundi(im->ry * im->oh);
	if (c->hidden) {
		vswm_set_visible(wm, c, true);
	}
	/* Keep the dragged tile at its full unclipped size (niri renders the
	 * interactively moved tile uncropped), not the clipped frame size
	 * that may have been used while it sat at the screen edge. */
	if (c->gx != wx || c->gy != wy || c->gw != im->ow
			|| c->gh != im->oh) {
		fchg.x = wx;
		fchg.y = wy;
		fchg.width = im->ow;
		fchg.height = im->oh;
		fmask = CWX | CWY | CWWidth | CWHeight;
		XConfigureWindow(wm->dpy, c->frame, fmask, &fchg);
		c->gx = wx;
		c->gy = wy;
		c->gw = im->ow;
		c->gh = im->oh;
	}
	bw = c->bw >= 0 ? c->bw : wm->cfg.border;
	innerw = vswm_max_int(1, vswm_border_inset(im->ow, bw));
	innerh = vswm_max_int(1, vswm_border_inset(im->oh, bw));
	if (c->cx != wx || c->cy != wy || c->cw != innerw
			|| c->ch != innerh || c->bw != bw) {
		cchg.x = 0;
		cchg.y = 0;
		cchg.width = innerw;
		cchg.height = innerh;
		cchg.border_width = bw;
		cmask = CWX | CWY | CWWidth | CWHeight | CWBorderWidth;
		XConfigureWindow(wm->dpy, c->win, cmask, &cchg);
		c->cx = wx;
		c->cy = wy;
		c->cw = innerw;
		c->ch = innerh;
		c->bw = bw;
	}
}

static struct monitor *
mon_at_point(struct vswm *wm, int px, int py)
{
	struct monitor *m;
	int i;

	for (i = 0; i < wm->nmons; i++) {
		m = &wm->mons[i];
		if (px >= m->headx && px < m->headx + m->headw
				&& py >= m->heady
				&& py < m->heady + m->headh) {
			return m;
		}
	}
	return NULL;
}

/* niri ScrollingSpace::insert_position + insert_hint_area on workspace ws. */
static void
compute_insert_position(struct vswm *wm, struct workspace *ws,
	struct monitor *m)
{
	struct imove_state *im = &wm->imove;
	int n = ws->n, i;
	double colxs_buf[64];
	double *colxs = colxs_buf;
	double x, y, xa, ya;
	int pk = IM_NEWCOL, pp1 = 0, pp2 = 0;
	int sx0, ay0, hx = 0, hy = 0, hw = 0, hh = 0;

	/* niri column_xs chains a dummy 0-width entry: n + 1 positions. */
	if (n + 1 > (int)(sizeof colxs_buf / sizeof colxs_buf[0])
			&& !(colxs = malloc((size_t)(n + 1)
				* sizeof *colxs))) {
		vswm_die(wm, "out of memory");
	}
	sx0 = m->x + wm->cfg.gap - ws->scroll;
	ay0 = m->y + wm->cfg.gap;
	colxs[0] = 0;
	for (i = 0; i < n; i++) {
		colxs[i + 1] = colxs[i]
			+ vswm_col_width(wm, ws, i, m) + wm->cfg.gap;
	}

	x = (double)(im->curx - sx0);
	y = (double)(im->cury - ay0);
	xa = x + wm->cfg.gap / 2.0;
	ya = y + wm->cfg.gap / 2.0;

	if (n == 0 || xa < 0.0) {
		pk = IM_NEWCOL;
		pp1 = 0;
	} else {
		double best_xd = 1e30;
		int closest_col = 0, ci = 0;

		/* closest boundary and containing column in one pass (first min
		 * wins) */
		for (i = 0; i <= n; i++) {
			double d = fabs(colxs[i] - xa);

			if (d < best_xd) {
				best_xd = d;
				closest_col = i;
			}
			if (colxs[i] <= xa) {
				ci = i;
			}
		}
		if (ci == n) {
			pk = IM_NEWCOL;
			pp1 = closest_col;
		} else {
			struct column *col = &ws->col[ci];
			struct client *c, *last = NULL;
			double best_td = 1e30;
			int best_ti = 0, cnt = 0;

			/* Single pass over tile tops (niri tile_offsets Y
			 * values). */
			for (c = col->c; c; c = c->next) {
				double ty = (double)(c->cy - ay0);
				double d = fabs(ty - ya);

				if (d < best_td) {
					best_td = d;
					best_ti = cnt;
				}
				last = c;
				cnt++;
			}
			/* Sentinel one-past-last tile offset (outer bottom +
			 * cfg.gap, matching niri dummy-chain
			 * tile_offsets().nth(len)). */
			{
				double ty_sent = last
					? (double)(last->cy - ay0)
						+ vswm_border_outset(last->ch,
							last->bw)
						+ wm->cfg.gap : 0.0;
				double ds = fabs(ty_sent - ya);

				if (ds < best_td) {
					best_td = ds;
					best_ti = cnt;
				}
			}
			if (fabs(colxs[closest_col] - xa) <= best_td) {
				pk = IM_NEWCOL;
				pp1 = closest_col;
			} else {
				pk = IM_INCOL;
				pp1 = ci;
				pp2 = best_ti;
			}
		}
	}

	/* Hint area geometry (niri insert_hint_area). */
	im->hinton = true;
	if (pk == IM_NEWCOL) {
		int hwid = 300, p = vswm_clamp_int(pp1, 0, n);

		hw = hwid;
		hh = vswm_max_int(1, m->h - 2 * wm->cfg.gap);
		hy = m->y + wm->cfg.gap;
		if (ws->n == 0) {
			hx = m->x + wm->cfg.gap;
		} else if (p == 0) {
			hx = sx0 + vswm_roundi(colxs[0]) - hwid
				- wm->cfg.gap;
		} else if (p < ws->n) {
			hx = sx0 + vswm_roundi(colxs[p]) - hwid / 2
				- wm->cfg.gap / 2;
		} else {
			hx = sx0 + vswm_roundi(colxs[p]);
		}
		hx = vswm_clamp_int(hx, m->headx - hwid / 2,
			m->headx + m->headw - hwid / 2);
	} else {
		int ci = vswm_clamp_int(pp1, 0, ws->n - 1);
		struct column *col = &ws->col[ci];
		int cnt = vswm_col_count(col);
		int t = vswm_clamp_int(pp2, 0, cnt);

		hw = (int)(colxs[ci + 1] - colxs[ci] - wm->cfg.gap);
		hx = sx0 + vswm_roundi(colxs[ci]);
		if (t == 0) {
			/* top of column: find first tile outer top */
			struct client *f = col->c;

			hy = f ? f->cy : ay0;
			hh = 150;
		} else if (t >= cnt) {
			struct client *last = cnt
				? vswm_col_at(col, cnt - 1) : NULL;

			hy = last ? last->cy
				+ vswm_border_outset(last->ch, last->bw)
				- 150 : hy;
			hh = 150;
		} else {
			struct client *c = vswm_col_at(col, t);

			hy = (c ? c->cy : ay0) - wm->cfg.gap / 2 - 150;
			hh = 300;
		}
		if (hy < m->heady) {
			hh -= m->heady - hy;
			hy = m->heady;
		}
		if (hy + hh > m->heady + m->headh) {
			hh = vswm_max_int(1, m->heady + m->headh - hy);
		}
	}
	im->poskind = pk;
	im->p1 = pp1;
	im->p2 = pk == IM_INCOL ? pp2 : 0;
	im->hx = hx;
	im->hy = hy;
	im->hw = hw;
	im->hh = hh;
	if (colxs != colxs_buf) {
		free(colxs);
	}
}

/* Shared per-frame update: reflow target workspace, pin window, draw hint. */
static void
im_render_frame(struct vswm *wm)
{
	struct imove_state *im = &wm->imove;
	struct monitor *tm = mon_at_point(wm, im->curx, im->cury);

	if (!tm) {
		tm = im->tmon ? im->tmon : (im->c ? im->c->mon : NULL);
	}
	im->tmon = tm;
	if (!tm || !im->c) {
		return;
	}
	/* arrange() without ensurevisible(): auto-scroll must not snap back to
	 * the focused column while dragging. */
	vswm_arrange(wm, tm);
	if (im->dropfloat) {
		im->hinton = false;
	} else {
		compute_insert_position(wm, &tm->ws[tm->curws], tm);
	}
	place_dragged_frame(wm);
	if (im->hinton) {
		hint_show(wm, im->hx, im->hy, im->hw, im->hh);
		if (im->hintcreated
				&& (!im->hintmapped || im->stack_dirty)) {
			/* Raise the dragged frame first, then stack the hint
			 * directly below it in one ConfigureWindow request.
			 * Hint never gets raised above the frame (niri renders
			 * the hint under the dragged tile; a compositor
			 * sampling the stack can otherwise catch a transient
			 * "hint on top" state and flicker). Only do this when
			 * the stack actually needs fixing (first show, or
			 * another window was raised meanwhile): restacking
			 * every frame makes compositors recomposite for
			 * nothing. */
			XWindowChanges wc = {0};

			wc.sibling = im->c->frame;
			wc.stack_mode = Below;
			XRaiseWindow(wm->dpy, im->c->frame);
			XConfigureWindow(wm->dpy, im->hintwin,
				CWSibling | CWStackMode, &wc);
			if (!im->hintmapped) {
				/* XMapWindow maps in place without
				 * restacking. */
				XMapWindow(wm->dpy, im->hintwin);
				im->hintmapped = true;
			}
			im->stack_dirty = false;
		}
	} else {
		hint_hide(wm);
		if (im->stack_dirty) {
			XRaiseWindow(wm->dpy, im->c->frame);
			im->stack_dirty = false;
		}
	}
}

/* niri dnd_edge_view_scroll: linear ramp inside trigger_width at edges. */
static double
scroll_zone_norm(const struct vswm *wm, const struct monitor *m)
{
	double tw, w, x, delta;

	if (!m) {
		return 0.0;
	}
	w = m->w;
	tw = vswm_clamp_double((double)wm->cfg.drag_scroll_trigger, 0.0,
		w / 2.0);
	x = (double)vswm_clamp_int(wm->imove.curx - m->x, 0, (int)w);
	if (tw < 0.01) {
		return 0.0;
	}
	if (x < tw) {
		delta = -(tw - x);
	} else if (w - x < tw) {
		delta = tw - (w - x);
	} else {
		delta = 0.0;
	}
	return delta / tw;
}

static void
im_autoscroll_update(struct vswm *wm, int apply_now)
{
	struct imove_state *im = &wm->imove;
	struct monitor *tm = im->tmon;
	struct workspace *ws;
	double norm, dt;
	uint64_t now = vswm_now_us(), start_at;
	long min_s, max_s, totalw = 0, vieww;
	int i;

	if (!tm || im->state != IM_MOVING) {
		return;
	}
	if (im->dropfloat) {
		im->inzone = false;
		im->zone_since = 0;
		im->due = 0;
		return;
	}
	ws = &tm->ws[tm->curws];
	norm = scroll_zone_norm(wm, tm);
	if (norm == 0.0) {
		im->inzone = false;
		im->zone_since = 0;
		im->scroll_f = ws->scroll;
		im->due = 0;
		return;
	}
	if (!im->inzone || im->zone_since == 0) {
		im->inzone = true;
		im->zone_since = now;
		im->lasttick = now;
		im->scroll_f = ws->scroll;
		im->due = im->zone_since
			+ (uint64_t)wm->cfg.drag_scroll_delay * 1000u;
		return;
	}

	/* Wait delay_ms before starting (niri: avoid accidental scroll on
	 * pass-by). */
	start_at = im->zone_since
		+ (uint64_t)wm->cfg.drag_scroll_delay * 1000u;
	if (now < start_at) {
		im->due = start_at;
		return;
	}
	if (!apply_now) {
		return;
	}

	/* Begin cadence at the end of the dwell instead of catching up the
	 * whole dwell time in the first frame (which made the view jump ~100
	 * px once before settling into normal steps). */
	if (im->lasttick < start_at) {
		im->lasttick = start_at;
	}
	now = vswm_now_us();
	dt = (double)(now - im->lasttick) / 1000000.0;
	im->lasttick = now;
	if (dt > 0.05) {
		dt = 0.05;	/* bound catch-up after stalls */
	}
	if (dt <= 0.0) {
		dt = 0.000001;
	}
	if (fabs(im->scroll_f - ws->scroll) > 2.0) {
		im->scroll_f = ws->scroll;	/* external scroll resync */
	}
	im->scroll_f += norm * dt * (double)wm->cfg.drag_scroll_speed;

	/* niri dnd_scroll_gesture_scroll bounds in view_pos (= ws->scroll)
	 * terms: view left edge ranges from -view_width (a full screen of
	 * blank space left of column 0) up to the last column's right edge. */
	for (i = 0; i < ws->n; i++) {
		totalw += vswm_col_width(wm, ws, i, tm) + wm->cfg.gap;
	}
	vieww = vswm_max_long(1, vswm_view_width(wm, tm));
	if (ws->n > 0) {
		min_s = -vieww;
		max_s = vswm_max_long(0L, totalw - wm->cfg.gap);
	} else {
		min_s = 0;
		max_s = 0;
	}
	im->scroll_f = vswm_clamp_double(im->scroll_f, (double)min_s,
		(double)max_s);
	ws->scroll = (int)vswm_roundi(im->scroll_f);
	im->due += im->tick_us;	/* steady auto-scroll cadence */
	if (im->due <= now) {
		im->due = now + im->tick_us;
	}
	im_render_frame(wm);
}

int
vswm_im_start(struct vswm *wm, struct client *c, XButtonEvent *e)
{
	struct imove_state *im = &wm->imove;
	struct monitor *m;
	int wsi, fps, bw, ow, oh;

	if (im->state != IM_IDLE || !c || c->floating) {
		return 0;
	}
	m = c->mon;
	if (!m || (wsi = vswm_ws_find(m, c, NULL, NULL, NULL))
			!= m->curws) {
		return 0;
	}
	bw = c->bw >= 0 ? c->bw : wm->cfg.border;
	ow = vswm_border_outset(c->cw, bw);
	oh = vswm_border_outset(c->ch, bw);
	if (c->cw < 1 || c->ch < 1 || ow < 1 || oh < 1) {
		return 0;
	}

	im_clear_drag(im);
	im->state = IM_STARTING;
	im->c = c;
	im->button = e->button;
	im->srcmon = m;
	im->srcwsi = wsi;
	im->startx = im->curx = e->x_root;
	im->starty = im->cury = e->y_root;
	im->ow = ow;
	im->oh = oh;
	im->rx = vswm_clamp_double(
		(e->x_root - c->cx) / (double)ow, 0.0, 1.0);
	im->ry = vswm_clamp_double(
		(e->y_root - c->cy) / (double)oh, 0.0, 1.0);
	fps = vswm_clamp_int(wm->cfg.drag_scroll_fps, 1, 1000);
	im->tick_us = 1000000u / (uint64_t)fps;
	if (im->tick_us < 1000u) {
		im->tick_us = 1000u;
	}
	return 1;
}

bool
vswm_im_active(const struct vswm *wm)
{
	return wm->imove.state != IM_IDLE;
}

static void
im_lift(struct vswm *wm)
{
	struct imove_state *im = &wm->imove;
	struct client *c = im->c;
	struct monitor *m = c->mon;
	struct workspace *ws;
	int colidx = 0, winidx = 0, wsi;
	bool isfloat = false;

	if (!m || (wsi = vswm_ws_find(m, c, &colidx, &winidx,
			&isfloat)) < 0) {
		return;
	}
	ws = &m->ws[wsi];

	/* niri interactive_move_update: unset fullscreen and maximized before
	 * removing the tile, restoring its normal size and floating state. */
	vswm_set_fullscreen(wm, c, false);
	vswm_set_maximized(wm, c, false);
	wsi = vswm_ws_find(m, c, &colidx, &winidx, &isfloat);
	if (wsi < 0) {
		return;
	}
	ws = &m->ws[wsi];

	if (!isfloat) {
		struct column *col = &ws->col[colidx];

		im->prop = col->prop;
		im->fixedw = col->fixedw;
		im->fullwidth = col->fullwidth;
	}
	im->srcmon = m;
	im->srcwsi = wsi;
	/* A window that unfullscreened/unmaximized into floating (niri
	 * restore_to_floating) is dragged as a floating window and dropped
	 * floating at the pointer. */
	im->dropfloat = isfloat;
	{
		int bw = c->bw >= 0 ? c->bw : wm->cfg.border;

		im->ow = vswm_max_int(1, vswm_border_outset(c->cw, bw));
		im->oh = vswm_max_int(1, vswm_border_outset(c->ch, bw));
	}
	if (isfloat) {
		vswm_float_detach(ws, c);
	} else {
		vswm_ws_unlink(ws, colidx, c);
	}
	vswm_clear_views(ws);
	wm->sel = c;
	c->floating = false;
	c->fullscreen = false;
	c->restoretofloat = false;
	c->mon = m;
	im->state = IM_MOVING;
	im->stack_dirty = true;
	im_opacity(wm, c, !im->dropfloat);

	/* Keep scroll where it is (locked view during drag, like niri's
	 * dnd_scroll_gesture_begin); update focus/borders without fitscroll. */
	vswm_arrange(wm, m);
	vswm_sync_map(wm, m);
	vswm_apply_focus(wm, m);
	im_render_frame(wm);
}

void
vswm_im_button_press(struct vswm *wm, unsigned int button)
{
	struct imove_state *im = &wm->imove;
	unsigned int other;

	if (im->state != IM_MOVING || !im->c) {
		return;
	}
	/* niri MoveGrab: the opposite mouse button toggles floating while
	 * dragging (left <-> right). */
	other = im->button == wm->cfg.mouse_move
		? wm->cfg.mouse_resize : wm->cfg.mouse_move;
	if (!other || button != other || button == im->button) {
		return;
	}
	im->dropfloat = !im->dropfloat;
	if (im->dropfloat) {
		struct monitor *m = im->tmon ? im->tmon : im->c->mon;

		/* Restore the saved floating size when toggling to floating
		 * (niri request_size_once(floating_window_size)). */
		if (im->c->fw && m) {
			vswm_fit_float_hints(wm, im->c);
			im->ow = vswm_max_int(1, vswm_float_dimension(wm,
				im->c->fw, im->c->minw, im->c->maxw, m->w));
			im->oh = vswm_max_int(1, vswm_float_dimension(wm,
				im->c->fh, im->c->minh, im->c->maxh, m->h));
		}
		im->hinton = false;
		im->inzone = false;
		im->zone_since = 0;
		im->due = 0;
		hint_hide(wm);
		im_opacity(wm, im->c, false);
	} else {
		im_opacity(wm, im->c, true);
		im->stack_dirty = true;
	}
	im_render_frame(wm);
}

void
vswm_im_motion(struct vswm *wm, int rx, int ry)
{
	struct imove_state *im = &wm->imove;
	int dx, dy;

	if (im->state == IM_IDLE) {
		return;
	}
	if (im->state == IM_STARTING) {
		dx = rx - im->startx;
		dy = ry - im->starty;
		if ((double)dx * dx + (double)dy * dy
				< (double)wm->cfg.drag_start_px
				* wm->cfg.drag_start_px) {
			return;
		}
		im_lift(wm);
		if (im->state != IM_MOVING) {
			return;
		}
	}
	im->curx = rx;
	im->cury = ry;
	im_render_frame(wm);
	im_autoscroll_update(wm, 0);
}

static void
im_reset(struct vswm *wm)
{
	im_opacity(wm, wm->imove.c, false);
	im_clear_drag(&wm->imove);
	hint_hide(wm);
}

/* Fit the view from a normal in-strip baseline so dropping after blank-space
 * overscroll returns into strip alignment. */
static int
fitted_scroll(const struct vswm *wm, struct workspace *ws,
	struct monitor *m)
{
	struct workspace tmp = *ws;
	long totalw = 0, vieww = vswm_max_long(1, vswm_view_width(wm, m));
	long maxn;
	int k;

	for (k = 0; k < ws->n; k++) {
		totalw += vswm_col_width(wm, ws, k, m) + wm->cfg.gap;
	}
	maxn = vswm_max_long(0L, totalw - vieww
		- (ws->n ? wm->cfg.gap : 0));
	tmp.scroll = (int)vswm_clamp_long((long)ws->scroll, 0L, maxn);
	vswm_fit_scroll(wm, &tmp, m);
	return tmp.scroll;
}

void
vswm_im_button_release(struct vswm *wm, int rx, int ry,
	unsigned int button)
{
	struct imove_state *im = &wm->imove;
	struct client *c;
	struct monitor *tm, *sm;
	struct workspace *dstws, *srcws;
	int lws;

	if (im->state == IM_IDLE || button != im->button) {
		return;
	}
	if (im->state == IM_STARTING) {
		c = im->c;
		im_reset(wm);
		if (c) {
			/* sub-threshold click just focuses */
			vswm_focus_client(wm, c, true);
		}
		return;
	}

	im->curx = rx;
	im->cury = ry;
	im_render_frame(wm);

	c = im->c;
	tm = im->tmon ? im->tmon : c->mon;
	sm = im->srcmon;
	lws = tm ? tm->curws : 0;
	if (!tm || lws < 0 || lws >= tm->nws) {
		im_reset(wm);
		return;
	}

	/* Prune emptied non-current, non-tail source workspace like
	 * remove_tile. */
	if (sm && im->srcwsi >= 0 && im->srcwsi < sm->nws - 1
			&& im->srcwsi != sm->curws) {
		srcws = &sm->ws[im->srcwsi];
		if (!srcws->n && !srcws->floats) {
			vswm_ws_prune(sm, im->srcwsi);
			if (sm == tm && im->srcwsi < lws) {
				lws--;
			}
		}
	}
	lws = vswm_clamp_int(lws, 0, vswm_max_int(0, tm->nws - 1));
	dstws = &tm->ws[lws];

	if (im->dropfloat) {
		int w, h, wx, wy;

		if (!c->fw) {
			c->fw = vswm_max_int(1, im->ow);
		}
		if (!c->fh) {
			c->fh = vswm_max_int(1, im->oh);
		}
		vswm_fit_float_hints(wm, c);
		w = vswm_float_dimension(wm, c->fw, c->minw, c->maxw,
			tm->w);
		h = vswm_float_dimension(wm, c->fh, c->minh, c->maxh,
			tm->h);
		wx = im->curx - vswm_roundi(im->rx * w);
		wy = im->cury - vswm_roundi(im->ry * h);
		c->mon = tm;
		c->floating = true;
		c->fullscreen = false;
		c->restoretofloat = true;
		vswm_client_tile(c);
		c->fx = wx;
		c->fy = wy;
		vswm_float_save_pos(c, tm, wx, wy);
		vswm_float_recompute(c, w, h);
		vswm_float_attach(dstws, c, true);
		dstws->layer = 1;
		im_reset(wm);
		if (sm && sm != tm) {
			vswm_rearrange(wm, sm);
		}
		wm->selmon = tm;
		vswm_refresh(wm, tm);
		vswm_publish_desktops(wm);
		return;
	}

	if (im->poskind == IM_INCOL && dstws->n > 0) {
		struct column *col;
		int ci = vswm_clamp_int(im->p1, 0, dstws->n - 1);

		col = &dstws->col[ci];
		dstws->selwin = vswm_clamp_int(im->p2, 0,
			vswm_col_count(col));
		vswm_col_link(col, c, dstws->selwin);
		vswm_clear_col_sizing(wm, col);
		dstws->sel = ci;
	} else {
		int k = vswm_clamp_int(im->p1, 0, dstws->n);

		vswm_col_insert(wm, dstws, c, k);
		vswm_col_set_sizing(wm, &dstws->col[k], im->prop,
			im->fixedw, im->fullwidth, false);
		dstws->sel = k;
		dstws->selwin = 0;
	}
	c->mon = tm;
	c->floating = false;
	c->fullscreen = false;
	c->restoretofloat = false;
	vswm_client_tile(c);
	vswm_ws_clamp_sel(dstws);
	dstws->layer = 0;

	{
		int target_scroll = fitted_scroll(wm, dstws, tm);

		im_reset(wm);
		if (sm && sm != tm) {
			vswm_rearrange(wm, sm);
		}
		wm->selmon = tm;
		/* No drop animation (niri with animations off): jump straight
		 * to the fitted target in the same frame, including snapping
		 * back from an overscrolled far-left or far-right drop, with
		 * no spring or bounce. */
		dstws->scroll = target_scroll;
		/* focuses dropped window and computes fitted view */
		vswm_refresh(wm, tm);
	}
	vswm_publish_desktops(wm);
}

long
vswm_im_timeout_us(const struct vswm *wm)
{
	const struct imove_state *im = &wm->imove;
	uint64_t now, diff;

	if (im->state == IM_MOVING && !im->dropfloat && im->inzone
			&& im->due) {
		now = vswm_now_us();
		if (im->due <= now) {
			return 0;
		}
		diff = im->due - now;
		return vswm_min_long((long)diff, 100000L);
	}
	return -1;
}

void
vswm_im_timer(struct vswm *wm)
{
	struct imove_state *im = &wm->imove;

	if (im->state != IM_MOVING || !im->inzone) {
		return;
	}
	if (im->due && vswm_now_us() < im->due) {
		return;
	}
	im_autoscroll_update(wm, 1);
}

/* Another window was raised/mapped (or focus changed): the dragged frame may
 * no longer be above the hint, so re-stack on the next rendered frame. */
void
vswm_im_stack_dirty(struct vswm *wm)
{
	wm->imove.stack_dirty = true;
}

void
vswm_im_client_gone(struct vswm *wm, struct client *c)
{
	if (wm->imove.c != c) {
		return;
	}
	im_reset(wm);
}

/* Destroy the cached hint window so the next show rebuilds it with the
 * current cfg.hint_color / cfg.hint_alpha (and compositor state). */
void
vswm_im_style_reset(struct vswm *wm)
{
	struct imove_state *im = &wm->imove;

	hint_hide(wm);
	im->hintgeomvalid = false;
	if (im->hintcreated) {
		XDestroyWindow(wm->dpy, im->hintwin);
		if (im->hintcmap) {
			XFreeColormap(wm->dpy, im->hintcmap);
		}
		im->hintcreated = false;
		im->hintwin = None;
		im->hintcmap = None;
	}
}

void
vswm_im_finish(struct vswm *wm)
{
	im_reset(wm);
	vswm_im_style_reset(wm);
}
