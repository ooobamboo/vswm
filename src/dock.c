/* dock.c: dock/desktop windows and strut work areas.
 *
 * _NET_WM_STRUT_PARTIAL ranges are intersected with monitor edges, so
 * separate bars can reserve space on separate monitors; legacy
 * _NET_WM_STRUT applies across the corresponding root-screen edge. Struts
 * can only reserve root-screen edges, not internal monitor edges. Up to
 * N_STRUT dock windows are tracked.
 */
#include <string.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>

#include "dock.h"
#include "float.h"
#include "focus.h"
#include "layout.h"
#include "util.h"
#include "vswm.h"
#include "x11.h"

static bool dock_drop(struct vswm *wm, Window w);
static bool range_overlap(int start, int len, int first, int last);

static bool
dock_drop(struct vswm *wm, Window w)
{
	size_t i;

	for (i = 0; i < wm->ndocks; i++) {
		if (wm->docks[i].w == w) {
			wm->docks[i] = wm->docks[--wm->ndocks];
			return true;
		}
	}
	return false;
}

bool
vswm_dock_update(struct vswm *wm, Window w, bool forget)
{
	unsigned char *prop = NULL;
	unsigned long count = 0;
	int i, strut[12] = {0};
	bool valid = false, partial = false;

	if (forget) {
		return dock_drop(wm, w);
	}
	if (vswm_get_prop(wm, w, wm->netatoms[NET_WM_STRUT_PARTIAL],
			XA_CARDINAL, 12, &prop, &count) == 32 && count >= 12) {
		valid = true;
		partial = true;
	} else {
		if (prop) {
			XFree(prop);
		}
		prop = NULL;
		if (vswm_get_prop(wm, w, wm->netatoms[NET_WM_STRUT],
				XA_CARDINAL, 4, &prop, &count) == 32
				&& count >= 4) {
			valid = true;
		}
	}
	if (valid) {
		for (i = 0; i < (partial ? 12 : 4); i++) {
			strut[i] = (int)((long *)prop)[i];
		}
	}
	if (prop) {
		XFree(prop);
	}
	if (!valid) {
		return dock_drop(wm, w);
	}
	for (i = 0; i < (int)wm->ndocks && wm->docks[i].w != w; i++) {
	}
	if (i == (int)wm->ndocks) {
		if (wm->ndocks >= N_STRUT) {
			return false;
		}
		i = (int)wm->ndocks++;
		wm->docks[i].w = w;
	}
	memcpy(wm->docks[i].strut, strut, sizeof strut);
	wm->docks[i].partial = partial;
	return true;
}

static bool
range_overlap(int start, int len, int first, int last)
{
	return len > 0 && first <= last && start <= last
		&& start + len - 1 >= first;
}

void
vswm_apply_struts(struct vswm *wm)
{
	struct monitor *m;
	struct workspace *ws;
	struct client *c;
	int i, j, k, e, edge[4], w, h;
	int sw = DisplayWidth(wm->dpy, wm->screen);
	int sh = DisplayHeight(wm->dpy, wm->screen);

	for (i = 0; i < wm->nmons; i++) {
		int onedge[4], spanpos[4], spanlen[4];

		m = &wm->mons[i];
		memcpy(edge, wm->cfg.strut, sizeof edge);
		onedge[0] = (m->headx == 0);
		onedge[1] = (m->headx + m->headw == sw);
		onedge[2] = (m->heady == 0);
		onedge[3] = (m->heady + m->headh == sh);
		spanpos[0] = m->heady;
		spanpos[1] = m->heady;
		spanlen[0] = m->headh;
		spanlen[1] = m->headh;
		spanpos[2] = m->headx;
		spanpos[3] = m->headx;
		spanlen[2] = m->headw;
		spanlen[3] = m->headw;
		for (k = 0; k < (int)wm->ndocks; k++) {
			const int *s = wm->docks[k].strut;

			for (e = 0; e < 4; e++) {
				int r = 4 + 2 * e;

				if (onedge[e] && s[e] > 0
						&& (!wm->docks[k].partial
						|| range_overlap(spanpos[e],
							spanlen[e], s[r],
							s[r + 1]))) {
					edge[e] = vswm_max_int(edge[e],
						s[e]);
				}
			}
		}
		m->x = m->headx + edge[0];
		m->y = m->heady + edge[2];
		m->w = vswm_max_int(1, m->headw - edge[0] - edge[1]);
		m->h = vswm_max_int(1, m->headh - edge[2] - edge[3]);
	}
	/* Struts or monitor heads changed: rescale float positions from their
	 * work-area fractions (also covers recheckmons). */
	for (i = 0; i < wm->nmons; i++) {
		m = &wm->mons[i];
		for (j = 0; j < m->nws; j++) {
			ws = &m->ws[j];
			for (c = ws->floats; c; c = c->next) {
				w = vswm_float_dimension(wm, c->fw, c->minw,
					c->maxw, m->w);
				h = vswm_float_dimension(wm, c->fh, c->minh,
					c->maxh, m->h);
				vswm_float_recompute(c, w, h);
			}
		}
	}
}

void
vswm_update_struts(struct vswm *wm, Window w, bool forget)
{
	int i;

	if (!vswm_dock_update(wm, w, forget)) {
		return;
	}
	vswm_apply_struts(wm);
	vswm_publish_workarea(wm);
	for (i = 0; i < wm->nmons; i++) {
		vswm_ensure_visible(wm, &wm->mons[i]);
		vswm_arrange(wm, &wm->mons[i]);
	}
}

int
vswm_window_type(const struct vswm *wm, Window w)
{
	unsigned char *data = NULL;
	unsigned long n = 0, i;
	int type = 0;

	if (vswm_get_prop(wm, w, wm->netatoms[NET_WM_WINDOW_TYPE],
			XA_ATOM, 32, &data, &n) == 32) {
		for (i = 0; i < n; i++) {
			Atom a = ((Atom *)data)[i];

			if (a == wm->netatoms[NET_WM_WINDOW_TYPE_DESKTOP]) {
				type |= DESKTOP_TYPE;
			} else if (a == wm->netatoms[
					NET_WM_WINDOW_TYPE_DOCK]) {
				type |= DOCK_TYPE;
			} else if (a == wm->netatoms[
					NET_WM_WINDOW_TYPE_DIALOG]) {
				type |= DIALOG_TYPE;
			} else if (a == wm->netatoms[
					NET_WM_WINDOW_TYPE_UTILITY]) {
				type |= UTILITY_TYPE;
			}
		}
	}
	if (data) {
		XFree(data);
	}
	return type;
}

static int
dock_win_idx(const struct vswm *wm, Window w)
{
	size_t i;

	for (i = 0; i < wm->ndockwins; i++) {
		if (wm->dockwins[i].w == w) {
			return (int)i;
		}
	}
	return -1;
}

struct dock_win *
vswm_dock_win_find(struct vswm *wm, Window w)
{
	int i = dock_win_idx(wm, w);

	return i >= 0 ? &wm->dockwins[i] : NULL;
}

void
vswm_dock_win_drop(struct vswm *wm, Window w)
{
	int i = dock_win_idx(wm, w);

	if (i >= 0) {
		wm->dockwins[i] = wm->dockwins[--wm->ndockwins];
	}
}

void
vswm_map_dock(struct vswm *wm, Window w, int type)
{
	XWindowAttributes attrs;

	XSelectInput(wm->dpy, w, PropertyChangeMask);
	if (type == DOCK_TYPE && !vswm_dock_win_find(wm, w)
			&& wm->ndockwins < N_STRUT) {
		struct dock_win *d = &wm->dockwins[wm->ndockwins++];

		if (!XGetWindowAttributes(wm->dpy, w, &attrs)) {
			attrs.x = 0;
			attrs.y = 0;
			attrs.width = DisplayWidth(wm->dpy, wm->screen);
			attrs.height = DisplayHeight(wm->dpy, wm->screen);
		}
		d->w = w;
		d->x = attrs.x;
		d->y = attrs.y;
		d->width = attrs.width;
		d->height = attrs.height;
		d->hidden = false;
		d->pending = false;
	}
	XMapWindow(wm->dpy, w);
	if (type == DESKTOP_TYPE) {
		XLowerWindow(wm->dpy, w);
	}
	vswm_sync_docks(wm);
}

void
vswm_sync_docks(struct vswm *wm)
{
	bool full[MAX_MON] = { false };
	int i;
	size_t k;

	if (!wm->ndockwins) {
		return;
	}
	for (i = 0; i < wm->nmons; i++) {
		full[i] = vswm_tiled_fullscreen(
			vswm_focused(&wm->mons[i]));
	}
	for (k = 0; k < wm->ndockwins; k++) {
		struct dock_win *d = &wm->dockwins[k];
		bool hide = false;

		for (i = 0; i < wm->nmons; i++) {
			struct monitor *m = &wm->mons[i];

			if (full[i] && d->x < m->headx + m->headw
					&& d->x + d->width > m->headx
					&& d->y < m->heady + m->headh
					&& d->y + d->height > m->heady) {
				hide = true;
				break;
			}
		}
		if (hide && !d->hidden) {
			d->hidden = true;
			d->pending = true;
			XUnmapWindow(wm->dpy, d->w);
		} else if (!hide && d->hidden) {
			d->hidden = false;
			XMapWindow(wm->dpy, d->w);
		}
	}
}
