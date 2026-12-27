/* main.c: startup, pselect main loop, signals, cleanup and debug dump.
 *
 * SIGHUP/SIGTERM perform a graceful shutdown by reparenting managed clients
 * back to the root window; SIGUSR1 reloads the config immediately.
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/wait.h>

#include <X11/cursorfont.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include "client.h"
#include "config.h"
#include "dock.h"
#include "events.h"
#include "imove.h"
#include "keybind.h"
#include "layout.h"
#include "main.h"
#include "monitor.h"
#include "util.h"
#include "vswm.h"
#include "x11.h"

/* Signal handlers cannot receive a context pointer, so they communicate
 * through these two flags; everything else lives in struct vswm. */
static volatile sig_atomic_t reload_req;
static volatile sig_atomic_t stop_req;

static void
sigchld(int sig)
{
	int savederrno = errno;

	(void)sig;
	while (waitpid(-1, NULL, WNOHANG) > 0) {
	}
	errno = savederrno;
}

static void
sighandler(int sig)
{
	(void)sig;
	stop_req = 1;
}

static void
reloadsighandler(int sig)
{
	(void)sig;
	reload_req = 1;
}

static int
xerror(Display *d, XErrorEvent *e)
{
	(void)d;
	if (e->error_code == BadWindow || e->error_code == BadMatch
			|| e->error_code == BadDrawable
			|| e->error_code == BadAccess) {
		/* Races and key grabs: ignore these. */
		return 0;
	}
	fprintf(stderr, "vswm: X error %d request %d\n",
		e->error_code, e->request_code);
	return 0;
}

static int
xerrorstart(Display *d, XErrorEvent *e)
{
	(void)d;
	(void)e;
	fprintf(stderr, "vswm: another window manager is already running\n");
	exit(EXIT_FAILURE);
	return 0;
}

#ifdef VSWM_CHECK
void
vswm_dump_state(struct vswm *wm)
{
	struct monitor *m;
	struct workspace *ws;
	struct column *col;
	struct client *c;
	char *name;
	int i, j, k;

	if (!getenv("VSWM_DUMP")) {
		return;
	}
	for (i = 0; i < wm->nmons; i++) {
		m = &wm->mons[i];
		ws = &m->ws[m->curws];
		printf("mon%d work=%d,%d %dx%d box=%d,%d %dx%d curws=%d "
			"nws=%d%s\n", i, m->x, m->y, m->w, m->h, m->headx,
			m->heady, m->headw, m->headh, m->curws, m->nws,
			m == wm->selmon ? " SELMON" : "");
		printf("  ws%d n=%d sel=%d selwin=%d layer=%d scroll=%d%s\n",
			m->curws, ws->n, ws->sel, ws->selwin, ws->layer,
			ws->scroll, ws->ffocus ? " ffocus=yes" : "");
		for (j = 0; j < ws->n; j++) {
			struct client *x;
			int full;

			col = &ws->col[j];
			full = col->maximized || col->fullwidth;
			for (x = col->c; x; x = x->next) {
				if (x->fullscreen) {
					full = 1;
				}
			}
			printf("  col%d prop=%.4f w=%d max=%d%s fw=%d\n", j,
				col->prop, vswm_col_width(wm, ws, j, m),
				full, j == ws->sel ? " SEL" : "",
				col->maximized || col->fullwidth);
			for (c = col->c, k = 0; c; c = c->next, k++) {
				int x0 = c->cx, y0 = c->cy;
				int x1 = x0 + c->cw + 2 * c->bw;
				int y1 = y0 + c->ch + 2 * c->bw;
				const char *clip = "inside";

				if (x0 < m->x || y0 < m->y || x1 > m->x + m->w
						|| y1 > m->y + m->h) {
					clip = (x1 <= m->x
						|| x0 >= m->x + m->w
						|| y1 <= m->y
						|| y0 >= m->y + m->h)
						? "away" : "clipped";
				}
				name = NULL;
				XFetchName(wm->dpy, c->win, &name);
				printf("    %-5s %-16s box=%d,%d %dx%d "
					"bw=%d mh=%d clip=%s%s%s\n",
					(j == ws->sel && k == ws->selwin)
						? "win*" : "win",
					name ? name : "-", x0, y0, x1 - x0,
					y1 - y0, c->bw, c->fixedh, clip,
					c == wm->sel ? " SEL" : "",
					c->fullscreen ? " FS" : "");
				if (name) {
					XFree(name);
				}
			}
		}
		for (c = ws->floats; c; c = c->next) {
			name = NULL;
			XFetchName(wm->dpy, c->win, &name);
			printf("    float %-16s at=%d,%d %dx%d mh=%d%s\n",
				name ? name : "-", c->fx, c->fy, c->fw, c->fh,
				c->fixedh,
				c == ws->ffocus ? " FFOCUS" : "");
			if (name) {
				XFree(name);
			}
		}
	}
	fflush(stdout);
}
#else
void
vswm_dump_state(struct vswm *wm)
{
	(void)wm;
}
#endif

static void
scan(struct vswm *wm)
{
	struct scan_win {
		XWindowAttributes attrs;
		bool valid, istrans, viewable;
		int type;
	};
	unsigned int i, count;
	Window dummyroot, parent, trans, *children = NULL;
	struct scan_win *wins = NULL;

	if (!XQueryTree(wm->dpy, wm->root, &dummyroot, &parent, &children,
			&count)) {
		return;
	}
	if (count && !(wins = calloc(count, sizeof *wins))) {
		vswm_die(wm, "out of memory");
	}

	/* Query attributes, window type and transient hint once per window. */
	for (i = 0; i < count; i++) {
		struct scan_win *s = &wins[i];

		s->valid = XGetWindowAttributes(wm->dpy, children[i],
			&s->attrs) && !s->attrs.override_redirect;
		if (!s->valid) {
			continue;
		}
		s->viewable = (s->attrs.map_state == IsViewable
			|| vswm_get_state(wm, children[i]) == IconicState);
		if (!s->viewable) {
			continue;
		}
		s->type = vswm_window_type(wm, children[i]);
		s->istrans = XGetTransientForHint(wm->dpy, children[i],
			&trans);
		if (s->type & (DOCK_TYPE | DESKTOP_TYPE)) {
			vswm_update_struts(wm, children[i], false);
			vswm_map_dock(wm, children[i],
				(s->type & DESKTOP_TYPE)
					? DESKTOP_TYPE : DOCK_TYPE);
			continue;
		}
		if (!s->istrans) {
			vswm_client_create(wm, children[i], &s->attrs,
				s->type);
		}
	}
	for (i = 0; i < count; i++) {
		struct scan_win *s = &wins[i];

		if (s->valid && s->viewable
				&& !(s->type & (DOCK_TYPE | DESKTOP_TYPE))
				&& s->istrans) {
			vswm_client_create(wm, children[i], &s->attrs,
				s->type);
		}
	}
	free(wins);
	if (children) {
		XFree(children);
	}
}

static void
setsig(int sig, signal_handler handler, int flags)
{
	struct sigaction sa;

	sigemptyset(&sa.sa_mask);
	sa.sa_flags = flags;
	sa.sa_handler = handler;
	sigaction(sig, &sa, NULL);
}

static void
setup(struct vswm *wm, const char *cfg_override)
{
	XSetWindowAttributes rootattr;
	Bool supported;
	Atom sup[NET_COUNT];
	int i, nsup = 0;

	setsig(SIGCHLD, sigchld, SA_RESTART | SA_NOCLDSTOP);
	setsig(SIGINT, sighandler, 0);
	setsig(SIGTERM, sighandler, 0);
	setsig(SIGHUP, sighandler, 0);
	setsig(SIGUSR1, reloadsighandler, 0);
	/* Hold termination signals outside pselect so a signal arriving
	 * between checking running and waiting cannot be missed. */
	sigemptyset(&wm->termsig);
	sigaddset(&wm->termsig, SIGINT);
	sigaddset(&wm->termsig, SIGTERM);
	sigaddset(&wm->termsig, SIGHUP);
	sigprocmask(SIG_BLOCK, &wm->termsig, &wm->termoldmask);
	XSetErrorHandler(xerrorstart);
	wm->screen = DefaultScreen(wm->dpy);
	wm->root = RootWindow(wm->dpy, wm->screen);
	wm->cmap = DefaultColormap(wm->dpy, wm->screen);
	vswm_config_init(wm, cfg_override);
	XkbSetDetectableAutoRepeat(wm->dpy, True, &supported);
	wm->autorep = supported;

	vswm_update_numlock_mask(wm);
	vswm_init_atoms(wm);
	wm->resizecursor = XCreateFontCursor(wm->dpy, XC_sizing);
	wm->movecursor = XCreateFontCursor(wm->dpy, XC_fleur);
	rootattr.cursor = XCreateFontCursor(wm->dpy, XC_left_ptr);
	rootattr.event_mask = ROOT_EVENT_MASK;
	XChangeWindowAttributes(wm->dpy, wm->root, CWEventMask | CWCursor,
		&rootattr);
	vswm_grab_binds(wm);
	XSync(wm->dpy, False);
	XSetErrorHandler(xerror);

	vswm_setup_mons(wm);
	vswm_publish_desktops(wm);
	vswm_publish_clients(wm);
	vswm_publish_workarea(wm);

	wm->checkwin = XCreateSimpleWindow(wm->dpy, wm->root, 0, 0, 1, 1,
		0, 0, 0);
	XChangeProperty(wm->dpy, wm->root,
		wm->netatoms[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32,
		PropModeReplace, (unsigned char *)&wm->checkwin, 1);
	XChangeProperty(wm->dpy, wm->checkwin,
		wm->netatoms[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32,
		PropModeReplace, (unsigned char *)&wm->checkwin, 1);
	XChangeProperty(wm->dpy, wm->checkwin, wm->netatoms[NET_WM_NAME],
		wm->netatoms[NET_UTF8], 8, PropModeReplace,
		(const unsigned char *)"vswm", 4);
	for (i = 0; i < NET_COUNT; i++) {
		if (i != NET_UTF8) {
			sup[nsup++] = wm->netatoms[i];
		}
	}
	XChangeProperty(wm->dpy, wm->root, wm->netatoms[NET_SUPPORTED],
		XA_ATOM, 32, PropModeReplace, (unsigned char *)sup, nsup);
	scan(wm);
	vswm_config_set_ready(wm);
	vswm_dump_state(wm);
}

static void
cleanup(struct vswm *wm)
{
	int i, j;

	wm->shuttingdown = true;
	vswm_im_finish(wm);
	while (wm->clients) {
		vswm_client_destroy(wm, wm->clients, false);
	}
	for (i = 0; i < (int)wm->ndockwins; i++) {
		if (wm->dockwins[i].hidden) {
			wm->dockwins[i].hidden = false;
			XMapWindow(wm->dpy, wm->dockwins[i].w);
		}
	}
	for (i = 0; i < wm->nmons; i++) {
		for (j = 0; j < wm->mons[i].nws; j++) {
			free(wm->mons[i].ws[j].col);
		}
	}
	vswm_config_finish(wm);
	XUngrabKey(wm->dpy, AnyKey, AnyModifier, wm->root);
	XFreeCursor(wm->dpy, wm->resizecursor);
	XFreeCursor(wm->dpy, wm->movecursor);
	XDestroyWindow(wm->dpy, wm->checkwin);
	XSetInputFocus(wm->dpy, PointerRoot, RevertToPointerRoot,
		CurrentTime);
	XSync(wm->dpy, False);
	XCloseDisplay(wm->dpy);
}

int
main(int argc, char *argv[])
{
	struct vswm wm = {0};
	const char *cfg_override = NULL;
	XEvent ev;
	int i;

	wm.argv0 = argv[0];
	wm.running = true;
	wm.last_wa[0] = -1;
	wm.last_wa[1] = -1;
	wm.last_wa[2] = -1;
	wm.last_wa[3] = -1;
	wm.last_desk_n = -1;
	wm.last_desk_cur = -1;
	wm.float_anchors[0] = (struct float_anchor){ "top-left", -1, -1 };
	wm.float_anchors[1] = (struct float_anchor){ "top-right", 1, -1 };
	wm.float_anchors[2] = (struct float_anchor){ "bottom-left", -1, 1 };
	wm.float_anchors[3] = (struct float_anchor){ "bottom-right", 1, 1 };
	wm.float_anchors[4] = (struct float_anchor){ "top", 0, -1 };
	wm.float_anchors[5] = (struct float_anchor){ "bottom", 0, 1 };
	wm.float_anchors[6] = (struct float_anchor){ "left", -1, 0 };
	wm.float_anchors[7] = (struct float_anchor){ "right", 1, 0 };
	for (i = 1; i < argc; i++) {
		if ((!strcmp(argv[i], "-c")
				|| !strcmp(argv[i], "--config"))
				&& i + 1 < argc) {
			cfg_override = argv[++i];
		} else if (!strncmp(argv[i], "--config=", 9)) {
			cfg_override = argv[i] + 9;
		}
	}
	if (!(wm.dpy = XOpenDisplay(NULL))) {
		vswm_die(&wm, "cannot open display");
	}
	setup(&wm, cfg_override);
	XSync(wm.dpy, False);
	while (wm.running && !stop_req) {
		while (wm.running && !stop_req && XPending(wm.dpy)) {
			XNextEvent(wm.dpy, &ev);
			vswm_handle_xevent(&wm, &ev);
		}
		if (reload_req) {
			reload_req = 0;
			vswm_config_reload(&wm);
		}
		vswm_grab_binds_sync(&wm);
		vswm_im_timer(&wm);
		vswm_config_timer(&wm);
		XFlush(wm.dpy);
		if (wm.running && !stop_req) {
			fd_set rfds;
			struct timespec tv, *tvp = NULL;
			long tmo = vswm_im_timeout_us(&wm);
			long ctmo = vswm_config_timeout_ms(&wm);
			long ctmo_us = ctmo >= 0 ? ctmo * 1000L : -1;
			int xfd = ConnectionNumber(wm.dpy);

			if (tmo < 0 || (ctmo_us >= 0 && ctmo_us < tmo)) {
				tmo = ctmo_us;
			}
			FD_ZERO(&rfds);
			FD_SET(xfd, &rfds);
			if (tmo >= 0) {
				tv.tv_sec = tmo / 1000000;
				tv.tv_nsec = (tmo % 1000000) * 1000L;
				tvp = &tv;
			}
			if (pselect(xfd + 1, &rfds, NULL, NULL, tvp,
					&wm.termoldmask) < 0
					&& errno != EINTR) {
				break;
			}
		}
	}
	sigprocmask(SIG_SETMASK, &wm.termoldmask, NULL);
	cleanup(&wm);
	return 0;
}
