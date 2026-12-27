/* float.c: floating-layer stacking, placement and geometry. */
#include <stdlib.h>
#include <string.h>

#include <X11/Xlib.h>

#include "float.h"
#include "imove.h"
#include "util.h"
#include "vswm.h"
#include "x11.h"

static int fit_dim(const struct vswm *wm, int v, int minh, int maxh);
static struct client **float_find(struct workspace *ws, struct client *c);
static void float_insert(struct workspace *ws, struct client *c,
	struct client *before, bool focus);
static int float_position(int pos, int size, int areapos, int areasize);
static int align_pos(int base, int area, int size, int off, int align);
static void center_float_over(const struct vswm *wm, struct client *c,
	const struct monitor *m, struct client *parent);

static int
fit_dim(const struct vswm *wm, int v, int minh, int maxh)
{
	v = vswm_max_int(v, vswm_border_outset(1, wm->cfg.border));
	if (maxh) {
		v = vswm_min_int(v,
			vswm_border_outset(maxh, wm->cfg.border));
	}
	if (minh) {
		v = vswm_max_int(v,
			vswm_border_outset(minh, wm->cfg.border));
	}
	return v;
}

void
vswm_fit_float_hints(const struct vswm *wm, struct client *c)
{
	c->fw = fit_dim(wm, c->fw, c->minw, c->maxw);
	c->fh = fit_dim(wm, c->fh, c->minh, c->maxh);
}

static struct client **
float_find(struct workspace *ws, struct client *c)
{
	struct client **p;

	for (p = &ws->floats; *p && *p != c; p = &(*p)->next) {
	}
	return *p ? p : NULL;
}

static void
float_insert(struct workspace *ws, struct client *c, struct client *before,
	bool focus)
{
	struct client **p;

	c->floating = true;
	for (p = &ws->floats; *p && *p != before; p = &(*p)->next) {
	}
	c->next = *p;
	*p = c;
	if (focus) {
		ws->ffocus = c;
		ws->layer = 1;
	} else if (!ws->ffocus) {
		ws->ffocus = c;
		if (!ws->n) {
			ws->layer = 1;
		}
	}
}

void
vswm_float_attach(struct workspace *ws, struct client *c, bool focus)
{
	float_insert(ws, c, ws->floats, focus);
}

void
vswm_float_detach(struct workspace *ws, struct client *c)
{
	struct client **p = float_find(ws, c);

	if (!p) {
		return;
	}
	*p = c->next;
	c->next = NULL;
	if (ws->ffocus == c) {
		ws->ffocus = ws->floats;
	}
	/* niri update_focus_floating_tiling_after_removing: keep the current
	 * layer while floats remain; drop to tiling when floating becomes
	 * empty. */
	if (!ws->floats) {
		ws->layer = 0;
	}
}

void
vswm_float_move_to_head(struct workspace *ws, struct client *c)
{
	struct client **p = float_find(ws, c);

	if (!p || p == &ws->floats) {
		return;
	}
	*p = c->next;
	c->next = ws->floats;
	ws->floats = c;
}

void
vswm_float_raise_descendants(const struct vswm *wm,
	struct workspace *ws, struct client *parent)
{
	struct client *listbuf[64], *descbuf[64];
	struct client **list = listbuf, **desc = descbuf;
	bool flagbuf[64], *flag = flagbuf;
	struct client *c, **p;
	int i, j, n = 0, nd = 0, pidx = -1;
	bool changed;

	if (!parent) {
		return;
	}
	for (c = ws->floats; c; c = c->next) {
		n++;
	}
	if (n < 2) {
		return;
	}
	if (n > (int)(sizeof listbuf / sizeof listbuf[0])) {
		if (!(list = malloc((size_t)n * sizeof *list))) {
			vswm_die(wm, "out of memory");
		}
		if (!(desc = malloc((size_t)n * sizeof *desc))
				|| !(flag = malloc((size_t)n * sizeof *flag))) {
			vswm_die(wm, "out of memory");
		}
	}
	for (c = ws->floats, i = 0; c; c = c->next, i++) {
		list[i] = c;
		if (c == parent) {
			pidx = i;
		}
	}
	if (pidx < 0) {
		goto done;
	}
	/* Mark every descendant anywhere in the stack: an intermediate child
	 * may already be above parent while its own child is still below. */
	memset(flag, 0, (size_t)n * sizeof *flag);
	do {
		changed = false;
		for (i = 0; i < n; i++) {
			struct client *d = list[i];

			if (flag[i] || d == parent || d->trans == None) {
				continue;
			}
			if (d->trans == parent->win) {
				flag[i] = true;
				changed = true;
				continue;
			}
			for (j = 0; j < n; j++) {
				if (flag[j] && d->trans == list[j]->win) {
					flag[i] = true;
					changed = true;
					break;
				}
			}
		}
	} while (changed);
	/* Collect the descendants still below parent, back-to-front. */
	for (i = n - 1; i > pidx; i--) {
		if (flag[i]) {
			desc[nd++] = list[i];
		}
	}
	if (!nd) {
		goto done;
	}
	for (j = nd - 1; j >= 0; j--) {
		p = float_find(ws, desc[j]);
		if (p) {
			*p = desc[j]->next;
			desc[j]->next = NULL;
		}
	}
	/* Insert them just above parent, preserving front-to-back order.
	 * Advance the insertion slot as we go instead of re-scanning the list
	 * for parent on every step (O(n + nd) rather than O(n * nd)). */
	p = float_find(ws, parent);
	if (p) {
		for (j = nd - 1; j >= 0; j--) {
			desc[j]->next = *p;
			*p = desc[j];
			p = &desc[j]->next;
		}
	}
done:
	if (list != listbuf) {
		free(list);
	}
	if (desc != descbuf) {
		free(desc);
	}
	if (flag != flagbuf) {
		free(flag);
	}
}

void
vswm_raise_floats(struct vswm *wm, struct monitor *m)
{
	struct workspace *ws;
	struct client *c;
	Window buf[128], *stack = buf;
	int i, k, n = 0;

	if (!m) {
		return;
	}
	ws = &m->ws[m->curws];
	for (c = ws->floats; c; c = c->next) {
		n++;
	}
	if (n > (int)(sizeof buf / sizeof buf[0])
			&& !(stack = malloc((size_t)n * sizeof *stack))) {
		vswm_die(wm, "out of memory");
	}
	for (c = ws->floats, i = 0; c; c = c->next, i++) {
		stack[i] = c->frame;
	}
	/* ws->floats is top-to-bottom; XRestackWindows takes the same order,
	 * but only restacks floats relative to each other (and does nothing
	 * for n == 1). Raise the topmost float first so the whole group stays
	 * above tiling windows mapped later on this monitor. */
	if (n) {
		XRaiseWindow(wm->dpy, stack[0]);
		if (n > 1) {
			XRestackWindows(wm->dpy, stack, n);
		}
		vswm_im_stack_dirty(wm);
	}
	if (stack != buf) {
		free(stack);
	}
	/* EWMH docks act like niri's top layer-shell: keep them above the
	 * normal (tiling and floating) window layer; fullscreen still covers
	 * them (sync_map unmaps overlapping docks first). */
	for (k = 0; k < (int)wm->ndockwins; k++) {
		if (!wm->dockwins[k].hidden) {
			XRaiseWindow(wm->dpy, wm->dockwins[k].w);
		}
	}
	if (wm->sel && wm->sel->mon == m && wm->sel->fullscreen) {
		XRaiseWindow(wm->dpy, wm->sel->frame);
	}
}

int
vswm_float_dimension(const struct vswm *wm, int size, int minhint,
	int maxhint, int avail)
{
	int dim = vswm_min_int(size, avail);

	if (maxhint) {
		dim = vswm_min_int(dim,
			vswm_border_outset(maxhint, wm->cfg.border));
	}
	if (minhint) {
		dim = vswm_max_int(dim,
			vswm_border_outset(minhint, wm->cfg.border));
	}
	return vswm_min_int(dim, avail);
}

static int
float_position(int pos, int size, int areapos, int areasize)
{
	int keep = vswm_min_int(vswm_onscreen_min(size), size);

	/* niri recompute_logical_pos: windows larger than the work area can
	 * still be moved as long as the minimum visible part stays on screen.
	 */
	return vswm_clamp_int(pos, areapos + keep - size,
		areapos + areasize - keep);
}

static int
align_pos(int base, int area, int size, int off, int align)
{
	if (align < 0) {
		return base + off;
	}
	if (align > 0) {
		return base + area - size - off;
	}
	return base + (area - size) / 2 + off;
}

void
vswm_float_save_pos(struct client *c, const struct monitor *m, int x, int y)
{
	if (!m || m->w <= 0 || m->h <= 0) {
		return;
	}
	c->fposx = (double)(x - m->x) / m->w;
	c->fposy = (double)(y - m->y) / m->h;
}

void
vswm_float_clamp(struct client *c, const struct monitor *m, int w, int h)
{
	if (!m || m->w <= 0 || m->h <= 0) {
		return;
	}
	c->fx = float_position(c->fx, w, m->x, m->w);
	c->fy = float_position(c->fy, h, m->y, m->h);
}

void
vswm_float_recompute(struct client *c, int w, int h)
{
	struct monitor *m = c->mon;

	if (!m || m->w <= 0 || m->h <= 0) {
		return;
	}
	c->fx = m->x + vswm_roundi(c->fposx * m->w);
	c->fy = m->y + vswm_roundi(c->fposy * m->h);
	vswm_float_clamp(c, m, w, h);
}

void
vswm_center_float(const struct vswm *wm, struct client *c,
	const struct monitor *m)
{
	int w = vswm_float_dimension(wm, c->fw, c->minw, c->maxw, m->w);
	int h = vswm_float_dimension(wm, c->fh, c->minh, c->maxh, m->h);

	/* niri center_preferring_top_left_in_area: an oversized float is
	 * left-aligned at the work area's top-left instead of hanging off it.
	 */
	c->fx = m->x + vswm_max_int(0, (m->w - w) / 2);
	c->fy = m->y + vswm_max_int(0, (m->h - h) / 2);
	vswm_float_save_pos(c, m, c->fx, c->fy);
}

void
vswm_clamp_float_box(struct client *c, const struct monitor *m, int w, int h)
{
	c->fx = vswm_max_int(vswm_min_int(c->fx, m->x + m->w - w), m->x);
	c->fy = vswm_max_int(vswm_min_int(c->fy, m->y + m->h - h), m->y);
	vswm_float_save_pos(c, m, c->fx, c->fy);
}

static void
center_float_over(const struct vswm *wm, struct client *c,
	const struct monitor *m, struct client *parent)
{
	int pw, ph, w, h;

	if (!parent || parent->cw <= 0 || parent->ch <= 0) {
		vswm_center_float(wm, c, m);
		return;
	}
	pw = vswm_border_outset(parent->cw, parent->bw);
	ph = vswm_border_outset(parent->ch, parent->bw);
	w = vswm_float_dimension(wm, c->fw, c->minw, c->maxw, m->w);
	h = vswm_float_dimension(wm, c->fh, c->minh, c->maxh, m->h);
	c->fx = parent->cx + (pw - w) / 2;
	c->fy = parent->cy + (ph - h) / 2;
	vswm_clamp_float_box(c, m, w, h);
}

void
vswm_apply_float_pos(const struct vswm *wm, struct client *c,
	const struct monitor *m)
{
	int n = (int)(sizeof wm->float_anchors
		/ sizeof wm->float_anchors[0]);
	int rel = (c->floatrel >= 0 && c->floatrel < n)
		? c->floatrel : 0;
	int w = vswm_float_dimension(wm, c->fw, c->minw, c->maxw, m->w);
	int h = vswm_float_dimension(wm, c->fh, c->minh, c->maxh, m->h);
	int x = align_pos(m->x, m->w, w, c->floatx,
		wm->float_anchors[rel].hx);
	int y = align_pos(m->y, m->h, h, c->floaty,
		wm->float_anchors[rel].hy);

	vswm_float_save_pos(c, m, x, y);
	vswm_float_recompute(c, w, h);
}

void
vswm_place_float_init(const struct vswm *wm, struct client *c,
	const struct monitor *m)
{
	vswm_fit_float_hints(wm, c);
	if (c->hasfloatpos) {
		vswm_apply_float_pos(wm, c, m);
	} else {
		vswm_center_float(wm, c, m);
	}
}

void
vswm_place_opened_float(const struct vswm *wm, struct client *c,
	struct monitor *m, struct workspace *ws, struct client *parent,
	bool nextto, bool pisfloat, bool focus)
{
	if (nextto && parent && pisfloat) {
		float_insert(ws, c, parent, focus);
	} else {
		vswm_float_attach(ws, c, focus);
	}
	if (focus || !ws->n) {
		ws->layer = 1;
	}
	if (nextto && parent) {
		/* niri NextTo sets tile.floating_pos to the parent-centered
		 * position before add_tile, so a default_floating_position
		 * rule is not used for dialogs/children. */
		vswm_fit_float_hints(wm, c);
		center_float_over(wm, c, m, parent);
	} else {
		vswm_place_float_init(wm, c, m);
	}
	/* niri add_tile_at: raise any already-existing children of the new
	 * tile. */
	vswm_float_raise_descendants(wm, ws, c);
}
