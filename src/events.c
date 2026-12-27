/* events.c: X event handlers and dispatch. */
#include <string.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>

#include "client.h"
#include "dock.h"
#include "events.h"
#include "float.h"
#include "focus.h"
#include "keybind.h"
#include "monitor.h"
#include "mouse.h"
#include "state.h"
#include "util.h"
#include "vswm.h"
#include "workspace.h"
#include "x11.h"

static void
configure_request(struct vswm *wm, XEvent *e)
{
	XConfigureRequestEvent *ev = &e->xconfigurerequest;
	struct client *c = vswm_client_find(wm, ev->window);
	bool resized = false, moved = false;

	if (c && c->fullscreen) {
		vswm_send_configure(wm, c);
		return;
	}
	if (c && !c->floating) {
		vswm_rearrange(wm, c->mon);
		vswm_send_configure(wm, c);
		return;
	}
	if (!c) {
		XWindowChanges changes;

		changes.x = ev->x;
		changes.y = ev->y;
		changes.width = ev->width;
		changes.height = ev->height;
		changes.border_width = ev->border_width;
		changes.sibling = ev->above;
		changes.stack_mode = ev->detail;
		XConfigureWindow(wm->dpy, ev->window,
			(unsigned)ev->value_mask, &changes);
		return;
	}
	if (ev->value_mask & CWWidth) {
		c->fw = vswm_border_outset(ev->width, wm->cfg.border);
		resized = true;
	}
	if (ev->value_mask & CWHeight) {
		c->fh = vswm_border_outset(ev->height, wm->cfg.border);
		resized = true;
	}
	if (ev->value_mask & CWX) {
		c->fx = c->gx + ev->x;
		moved = true;
	}
	if (ev->value_mask & CWY) {
		c->fy = c->gy + ev->y;
		moved = true;
	}
	vswm_fit_float_hints(wm, c);
	if (moved) {
		vswm_float_save_pos(c, c->mon, c->fx, c->fy);
	} else if (resized && c->mon) {
		/* niri FloatingSpace::Data::update recomputes the logical
		 * position from the stored fraction on size change. */
		int w = vswm_float_dimension(wm, c->fw, c->minw, c->maxw,
			c->mon->w);
		int h = vswm_float_dimension(wm, c->fh, c->minh, c->maxh,
			c->mon->h);

		vswm_float_recompute(c, w, h);
	}
	vswm_rearrange(wm, c->mon);
	vswm_send_configure(wm, c);
}

static void
configure_notify(struct vswm *wm, XEvent *e)
{
	struct monitor *keep;
	int i;

	if (e->xconfigure.window != wm->root
			|| e->xconfigure.width <= 0
			|| e->xconfigure.height <= 0) {
		return;
	}
	if (!vswm_recheck_mons(wm)) {
		return;
	}
	keep = wm->selmon;
	for (i = 0; i < wm->nmons; i++) {
		vswm_relayout(wm, &wm->mons[i]);
	}
	if (keep) {
		vswm_apply_focus(wm, keep);
	}
}

void
vswm_property_notify(struct vswm *wm, XEvent *e)
{
	Window w = e->xproperty.window;
	Atom atom = e->xproperty.atom;
	struct client *c;

	if (atom == wm->netatoms[NET_WM_STRUT]
			|| atom == wm->netatoms[NET_WM_STRUT_PARTIAL]) {
		vswm_update_struts(wm, w, false);
		return;
	}
	if (!(c = vswm_client_find(wm, w))) {
		return;
	}
	if (atom == wm->netatoms[NET_WM_STATE]) {
		/* Client or pager wrote _NET_WM_STATE directly: drop cache and
		 * re-assert managed fullscreen/maximized atoms immediately. */
		c->statevalid = false;
		vswm_sync_client_state(wm, c);
		return;
	}
	if (atom == XA_WM_HINTS) {
		vswm_read_input_hint(wm, c);
	} else if (atom == XA_WM_TRANSIENT_FOR) {
		Window trans = None;
		struct client *p;

		if (!XGetTransientForHint(wm->dpy, c->win, &trans)
				|| trans == c->win) {
			trans = None;
		}
		c->trans = trans;
		/* niri parent_changed: raise existing descendants of the
		 * new parent. */
		if (trans != None
				&& (p = vswm_client_find(wm, trans))
				&& p->floating && p->mon) {
			int wsi = vswm_ws_find(p->mon, p, NULL, NULL,
				NULL);

			if (wsi >= 0) {
				vswm_float_raise_descendants(wm,
					&p->mon->ws[wsi], p);
				vswm_raise_floats(wm, p->mon);
			}
		}
	} else if (atom == XA_WM_NORMAL_HINTS) {
		vswm_read_hints(wm, c);
		if (c->floating && c->mon) {
			int w, h;

			vswm_fit_float_hints(wm, c);
			w = vswm_float_dimension(wm, c->fw, c->minw,
				c->maxw, c->mon->w);
			h = vswm_float_dimension(wm, c->fh, c->minh,
				c->maxh, c->mon->h);
			vswm_float_recompute(c, w, h);
		}
		vswm_rearrange(wm, c->mon);
	}
}

static void
map_request(struct vswm *wm, XEvent *e)
{
	XWindowAttributes attrs;
	Window w = e->xmaprequest.window;
	int type;

	if (vswm_client_find(wm, w)
			|| !XGetWindowAttributes(wm->dpy, w, &attrs)
			|| attrs.override_redirect) {
		return;
	}
	type = vswm_window_type(wm, w);
	if (type & (DOCK_TYPE | DESKTOP_TYPE)) {
		vswm_update_struts(wm, w, false);
		vswm_map_dock(wm, w,
			(type & DESKTOP_TYPE) ? DESKTOP_TYPE : DOCK_TYPE);
		return;
	}
	vswm_client_create(wm, w, &attrs);
}

static void
unmap_notify(struct vswm *wm, XEvent *e)
{
	Window w = e->xunmap.window;
	struct client *c = vswm_client_find(wm, w);
	struct dock_win *d;

	if (c && (w == c->win || !c->hidden || e->xunmap.send_event)) {
		vswm_client_destroy(wm, c, false);
	} else if (!c) {
		if ((d = vswm_dock_win_find(wm, w))) {
			if (d->pending) {
				d->pending = false;
				return;
			}
			vswm_dock_win_drop(wm, w);
		}
		vswm_update_struts(wm, w, true);
	}
}

static void
destroy_notify(struct vswm *wm, XEvent *e)
{
	Window w = e->xdestroywindow.window;
	struct client *c;

	vswm_dock_win_drop(wm, w);
	vswm_update_struts(wm, w, true);
	if ((c = vswm_client_find(wm, w))) {
		vswm_client_destroy(wm, c, true);
	}
}

static void
client_message(struct vswm *wm, XEvent *e)
{
	XClientMessageEvent *ev = &e->xclient;
	struct client *c;

	if (ev->message_type == wm->netatoms[NET_CURRENT_DESKTOP]) {
		struct monitor *target;
		int local;

		if (vswm_desktop_find(wm, ev->data.l[0], &target, &local)) {
			vswm_set_cur_ws(wm, target, local, false);
		}
		return;
	}
	c = vswm_client_find(wm, ev->window);
	if (ev->message_type == wm->netatoms[NET_WM_DESKTOP] && c) {
		struct monitor *tm = NULL, *msrc = c->mon;
		struct monitor *oldsmon = wm->selmon;
		int lws = -1;

		/* 0xFFFFFFFF requests sticky; vswm has no sticky windows. */
		if (ev->data.l[0] == 0xFFFFFFFFL
				|| !vswm_desktop_find(wm, ev->data.l[0], &tm,
					&lws)) {
			return;
		}
		vswm_move_client_to_ws(wm, c, tm, lws);
		vswm_publish_desktops(wm);
		if (msrc) {
			vswm_rearrange(wm, msrc);
		}
		if (tm && tm != msrc) {
			vswm_rearrange(wm, tm);
		}
		if (oldsmon) {
			/* preserves selmon and applies focus */
			vswm_refresh(wm, oldsmon);
		}
		vswm_set_border(wm, c);
		return;
	}
	if (!c) {
		return;
	}
	if (ev->message_type == wm->netatoms[NET_CLOSE_WINDOW]) {
		vswm_close_window(wm, c->win);
	} else if (ev->message_type == wm->netatoms[NET_WM_STATE]) {
		Atom a1 = (Atom)ev->data.l[1], a2 = (Atom)ev->data.l[2];
		int act = (int)ev->data.l[0];
		bool wantmax
			= a1 == wm->netatoms[NET_WM_STATE_MAXIMIZED_VERT]
			|| a2 == wm->netatoms[NET_WM_STATE_MAXIMIZED_VERT]
			|| a1 == wm->netatoms[NET_WM_STATE_MAXIMIZED_HORZ]
			|| a2 == wm->netatoms[NET_WM_STATE_MAXIMIZED_HORZ];
		bool wantfull
			= a1 == wm->netatoms[NET_WM_STATE_FULLSCREEN]
			|| a2 == wm->netatoms[NET_WM_STATE_FULLSCREEN];

		if (wantmax || wantfull) {
			bool max = act == 1 ? true
				: act == 0 ? false
				: !vswm_client_is_maximized(c);
			bool full = act == 1 ? true
				: act == 0 ? false : !c->fullscreen;

			/* Adding: maximize first, then fullscreen; removing:
			 * reverse. */
			if (act == 0) {
				if (wantfull) {
					vswm_set_fullscreen(wm, c, full);
				}
				if (wantmax) {
					vswm_set_maximized(wm, c, max);
				}
			} else {
				if (wantmax) {
					vswm_set_maximized(wm, c, max);
				}
				if (wantfull) {
					vswm_set_fullscreen(wm, c, full);
				}
			}
		}
	} else if (ev->message_type == wm->netatoms[NET_ACTIVE_WINDOW]
			&& (ev->data.l[0] == 2
			|| (ev->data.l[1]
				&& (Time)ev->data.l[1] >= wm->lastinput))) {
		vswm_focus_client(wm, c, true);
	} else if (ev->message_type == wm->netatoms[NET_ACTIVE_WINDOW]) {
		/* A denied activation request marks its client urgent. */
		vswm_set_urgent(wm, c, true);
	}
}

void
vswm_handle_xevent(struct vswm *wm, XEvent *ev)
{
	switch (ev->type) {
	case MapRequest:
		map_request(wm, ev);
		break;
	case ConfigureRequest:
		configure_request(wm, ev);
		break;
	case ConfigureNotify:
		configure_notify(wm, ev);
		break;
	case UnmapNotify:
		unmap_notify(wm, ev);
		break;
	case DestroyNotify:
		destroy_notify(wm, ev);
		break;
	case ClientMessage:
		client_message(wm, ev);
		break;
	case KeyPress:
		vswm_key_press(wm, ev);
		break;
	case KeyRelease:
		vswm_key_release(wm, ev);
		break;
	case MappingNotify:
		vswm_mapping_notify(wm, ev);
		break;
	case PropertyNotify:
		vswm_property_notify(wm, ev);
		break;
	case ButtonPress:
	case MotionNotify:
	case ButtonRelease:
		vswm_mouse_event(wm, ev);
		break;
	default:
		break;
	}
}
