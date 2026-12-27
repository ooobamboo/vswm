/* x11.c: EWMH property publishing, atoms, colours and event sending.
 *
 * EWMH desktops are global and flattened in monitor order: each monitor's
 * workspaces appear as consecutive desktops whose _NET_DESKTOP_VIEWPORT
 * entry is that monitor's head origin, names restart at 1 per monitor, and
 * _NET_CURRENT_DESKTOP is the selected monitor's current workspace.
 * _NET_WORKAREA is a single rectangle for the selected monitor.
 * Of _NET_WM_STATE, only fullscreen and maximized are added or removed;
 * other atoms set by clients are preserved.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>

#include "util.h"
#include "vswm.h"
#include "x11.h"

static void
publish_client_desktop(struct vswm *wm, struct client *c, long desktop)
{
	if (c->desktop == desktop) {
		return;
	}
	XChangeProperty(wm->dpy, c->win, wm->netatoms[NET_WM_DESKTOP],
		XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&desktop,
		1);
	c->desktop = desktop;
}

int
vswm_get_prop(const struct vswm *wm, Window w, Atom atom, Atom req,
	long len, unsigned char **data, unsigned long *n)
{
	Atom type;
	int fmt;
	unsigned long left;

	*data = NULL;
	*n = 0;
	if (XGetWindowProperty(wm->dpy, w, atom, 0, len, False, req,
			&type, &fmt, n, &left, data) != Success || !*data) {
		return 0;
	}
	if (type == req) {
		return fmt;
	}
	XFree(*data);
	*data = NULL;
	*n = 0;
	return 0;
}

bool
vswm_has_atom(const struct vswm *wm, Window w, Atom atom, Atom val)
{
	unsigned char *data = NULL;
	unsigned long n = 0;
	size_t i;
	bool hit = false;

	if (vswm_get_prop(wm, w, atom, XA_ATOM, 32, &data, &n) == 32) {
		for (i = 0; i < n && !hit; i++) {
			hit = (((Atom *)data)[i] == val);
		}
	}
	if (data) {
		XFree(data);
	}
	return hit;
}

void
vswm_send_proto(const struct vswm *wm, Window w, Atom proto)
{
	XEvent ev = { .xclient = {
		.type = ClientMessage,
		.window = w,
		.message_type = wm->wmatoms[WM_PROTOCOLS],
		.format = 32,
		.data.l = { (long)proto, (long)CurrentTime },
	} };

	XSendEvent(wm->dpy, w, False, NoEventMask, &ev);
}

int
vswm_roundi(double v)
{
	return (int)(v < 0 ? v - 0.5 : v + 0.5);
}

void
vswm_publish_clients(const struct vswm *wm)
{
	struct client *c;
	Window buf[128] = {0}, *w = buf;
	int n = 0, i = 0;

	for (c = wm->clients; c; c = c->allnext) {
		n++;
	}
	if (n > (int)(sizeof buf / sizeof buf[0])
			&& !(w = malloc((size_t)n * sizeof *w))) {
		return;
	}
	for (c = wm->clients; c; c = c->allnext) {
		w[i++] = c->win;
	}
	XChangeProperty(wm->dpy, wm->root, wm->netatoms[NET_CLIENT_LIST],
		XA_WINDOW, 32, PropModeReplace, (unsigned char *)w, i);
	if (w != buf) {
		free(w);
	}
}

void
vswm_publish_workarea(struct vswm *wm)
{
	long wa[4];

	if (!wm->selmon) {
		return;
	}
	wa[0] = wm->selmon->x;
	wa[1] = wm->selmon->y;
	wa[2] = wm->selmon->w;
	wa[3] = wm->selmon->h;
	if (memcmp(wa, wm->last_wa, sizeof wa) == 0) {
		return;
	}
	XChangeProperty(wm->dpy, wm->root, wm->netatoms[NET_WORKAREA],
		XA_CARDINAL, 32, PropModeReplace, (unsigned char *)wa, 4);
	memcpy(wm->last_wa, wa, sizeof wa);
}

bool
vswm_desktop_find(struct vswm *wm, long idx,
	struct monitor **mp, int *wsp)
{
	long base = 0;
	int i;

	if (idx < 0) {
		return false;
	}
	for (i = 0; i < wm->nmons; i++) {
		if (idx < base + wm->mons[i].nws) {
			*mp = &wm->mons[i];
			*wsp = (int)(idx - base);
			return true;
		}
		base += wm->mons[i].nws;
	}
	return false;
}

void
vswm_publish_desktops(struct vswm *wm)
{
	struct monitor *sm = wm->selmon ? wm->selmon : &wm->mons[0];
	long cur = 0, num, vp[MAX_DESK * 2];
	char names[MAX_DESK * 4];
	struct client *c;
	size_t off = 0;
	int i, j, k, n = 0, len;

	for (i = 0; i < wm->nmons; i++) {
		struct monitor *m = &wm->mons[i];

		for (j = 0; j < m->nws && n < MAX_DESK; j++, n++) {
			struct workspace *ws = &m->ws[j];

			if (m == sm && j == m->curws) {
				cur = n;
			}
			len = snprintf(&names[off], sizeof names - off,
				"%d", j + 1);
			if (len < 0 || (size_t)len >= sizeof names - off) {
				break;
			}
			off += (size_t)len + 1;
			vp[2 * n] = m->headx;
			vp[2 * n + 1] = m->heady;
			for (k = 0; k < ws->n; k++) {
				for (c = ws->col[k].c; c; c = c->next) {
					publish_client_desktop(wm, c, n);
				}
			}
			for (c = ws->floats; c; c = c->next) {
				publish_client_desktop(wm, c, n);
			}
		}
	}
	if (!n) {
		return;
	}
	num = n;
	if (n != wm->last_desk_n
			|| memcmp(names, wm->last_desk_names, off) != 0
			|| memcmp(vp, wm->last_desk_vp,
				(size_t)n * 2 * sizeof vp[0]) != 0) {
		XChangeProperty(wm->dpy, wm->root,
			wm->netatoms[NET_NUMBER_OF_DESKTOPS], XA_CARDINAL,
			32, PropModeReplace, (unsigned char *)&num, 1);
		XChangeProperty(wm->dpy, wm->root,
			wm->netatoms[NET_DESKTOP_NAMES],
			wm->netatoms[NET_UTF8], 8, PropModeReplace,
			(unsigned char *)names, (int)off);
		XChangeProperty(wm->dpy, wm->root,
			wm->netatoms[NET_DESKTOP_VIEWPORT], XA_CARDINAL, 32,
			PropModeReplace, (unsigned char *)vp, 2 * n);
		wm->last_desk_n = n;
		memcpy(wm->last_desk_names, names, off);
		memcpy(wm->last_desk_vp, vp,
			(size_t)n * 2 * sizeof vp[0]);
	}
	if (cur != wm->last_desk_cur) {
		XChangeProperty(wm->dpy, wm->root,
			wm->netatoms[NET_CURRENT_DESKTOP], XA_CARDINAL, 32,
			PropModeReplace, (unsigned char *)&cur, 1);
		wm->last_desk_cur = (int)cur;
	}
}

void
vswm_update_state(const struct vswm *wm, struct client *c,
	bool wantmax, bool wantfull)
{
	Atom afull = wm->netatoms[NET_WM_STATE_FULLSCREEN];
	Atom avmax = wm->netatoms[NET_WM_STATE_MAXIMIZED_VERT];
	Atom ahmax = wm->netatoms[NET_WM_STATE_MAXIMIZED_HORZ];
	Atom outbuf[68], *out = outbuf, *old;
	unsigned char *data = NULL;
	unsigned long len = 0, outlen = 0, i;
	bool foundfull = false, foundv = false, foundh = false;

	/* Avoid a synchronous XGetWindowProperty round-trip per window on
	 * every arrange; propertynotify invalidates this cache on external
	 * writes. */
	if (c->statevalid && c->statemax == wantmax
			&& c->statefull == wantfull) {
		return;
	}
	if (vswm_get_prop(wm, c->win, wm->netatoms[NET_WM_STATE],
			XA_ATOM, 64, &data, &len) != 32) {
		if (data) {
			XFree(data);
		}
		data = NULL;
		len = 0;
	}
	old = (Atom *)data;
	for (i = 0; i < len; i++) {
		if (old[i] == afull) {
			foundfull = true;
		} else if (old[i] == avmax) {
			foundv = true;
		} else if (old[i] == ahmax) {
			foundh = true;
		}
	}
	if (foundfull == wantfull
			&& ((wantmax && foundv && foundh)
				|| (!wantmax && !foundv && !foundh))) {
		goto done;
	}
	if (len + 3 > sizeof outbuf / sizeof outbuf[0]
			&& !(out = malloc((len + 3) * sizeof *out))) {
		vswm_die(wm, "out of memory");
	}
	for (i = 0; i < len; i++) {
		if (old[i] != afull && old[i] != avmax
				&& old[i] != ahmax) {
			out[outlen++] = old[i];
		}
	}
	if (wantfull) {
		out[outlen++] = afull;
	}
	if (wantmax) {
		out[outlen++] = avmax;
		out[outlen++] = ahmax;
	}
	if (outlen) {
		XChangeProperty(wm->dpy, c->win, wm->netatoms[NET_WM_STATE],
			XA_ATOM, 32, PropModeReplace,
			(unsigned char *)out, (int)outlen);
	} else {
		XDeleteProperty(wm->dpy, c->win,
			wm->netatoms[NET_WM_STATE]);
	}
	if (out != outbuf) {
		free(out);
	}
done:
	if (data) {
		XFree(data);
	}
	c->statevalid = true;
	c->statemax = wantmax;
	c->statefull = wantfull;
}

void
vswm_send_configure(const struct vswm *wm, struct client *c)
{
	XConfigureEvent ce = {
		.type = ConfigureNotify,
		.display = wm->dpy,
		.event = c->win,
		.window = c->win,
		.x = c->cx + c->bw,
		.y = c->cy + c->bw,
		.width = c->cw,
		.height = c->ch,
		.border_width = c->bw,
		.above = None,
	};

	XSendEvent(wm->dpy, c->win, False, StructureNotifyMask,
		(XEvent *)&ce);
}

unsigned long
vswm_alloc_color(const struct vswm *wm, const char *name)
{
	XColor c, exact;

	if (!XAllocNamedColor(wm->dpy, wm->cmap, name, &c, &exact)) {
		vswm_die(wm, "cannot allocate colour %s", name);
	}
	return c.pixel;
}

void
vswm_init_atoms(struct vswm *wm)
{
	static const char *const netnames[NET_COUNT] = {
		[NET_SUPPORTED] = "_NET_SUPPORTED",
		[NET_CLIENT_LIST] = "_NET_CLIENT_LIST",
		[NET_ACTIVE_WINDOW] = "_NET_ACTIVE_WINDOW",
		[NET_WM_STATE] = "_NET_WM_STATE",
		[NET_WM_STATE_FULLSCREEN] = "_NET_WM_STATE_FULLSCREEN",
		[NET_WM_STATE_MAXIMIZED_VERT]
			= "_NET_WM_STATE_MAXIMIZED_VERT",
		[NET_WM_STATE_MAXIMIZED_HORZ]
			= "_NET_WM_STATE_MAXIMIZED_HORZ",
		[NET_WM_WINDOW_TYPE] = "_NET_WM_WINDOW_TYPE",
		[NET_WM_WINDOW_TYPE_DOCK] = "_NET_WM_WINDOW_TYPE_DOCK",
		[NET_WM_WINDOW_TYPE_DESKTOP]
			= "_NET_WM_WINDOW_TYPE_DESKTOP",
		[NET_WM_WINDOW_TYPE_DIALOG]
			= "_NET_WM_WINDOW_TYPE_DIALOG",
		[NET_WM_WINDOW_TYPE_UTILITY]
			= "_NET_WM_WINDOW_TYPE_UTILITY",
		[NET_SUPPORTING_WM_CHECK] = "_NET_SUPPORTING_WM_CHECK",
		[NET_WM_NAME] = "_NET_WM_NAME",
		[NET_UTF8] = "UTF8_STRING",
		[NET_WORKAREA] = "_NET_WORKAREA",
		[NET_FRAME_EXTENTS] = "_NET_FRAME_EXTENTS",
		[NET_WM_STRUT] = "_NET_WM_STRUT",
		[NET_WM_STRUT_PARTIAL] = "_NET_WM_STRUT_PARTIAL",
		[NET_NUMBER_OF_DESKTOPS] = "_NET_NUMBER_OF_DESKTOPS",
		[NET_CURRENT_DESKTOP] = "_NET_CURRENT_DESKTOP",
		[NET_DESKTOP_NAMES] = "_NET_DESKTOP_NAMES",
		[NET_DESKTOP_VIEWPORT] = "_NET_DESKTOP_VIEWPORT",
		[NET_WM_DESKTOP] = "_NET_WM_DESKTOP",
		[NET_CLOSE_WINDOW] = "_NET_CLOSE_WINDOW",
	};
	static const char *const wmnames[WM_COUNT] = {
		[WM_PROTOCOLS] = "WM_PROTOCOLS",
		[WM_DELETE_WINDOW] = "WM_DELETE_WINDOW",
		[WM_TAKE_FOCUS] = "WM_TAKE_FOCUS",
		[WM_STATE] = "WM_STATE",
	};
	int i;

	for (i = 0; i < NET_COUNT; i++) {
		if (netnames[i]) {
			wm->netatoms[i] = XInternAtom(wm->dpy, netnames[i],
				False);
		}
	}
	for (i = 0; i < WM_COUNT; i++) {
		if (wmnames[i]) {
			wm->wmatoms[i] = XInternAtom(wm->dpy, wmnames[i],
				False);
		}
	}
}

long
vswm_get_state(const struct vswm *wm, Window w)
{
	unsigned char *prop = NULL;
	unsigned long count = 0;
	long state = -1;

	if (vswm_get_prop(wm, w, wm->wmatoms[WM_STATE],
			wm->wmatoms[WM_STATE], 2L, &prop, &count) == 32
			&& count > 0) {
		state = *(long *)prop;
	}
	if (prop) {
		XFree(prop);
	}
	return state;
}
