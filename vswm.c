/* vswm: a vertical-workspace scrolling window manager for X11.
 * config.h is the only config.
 */
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xinerama.h>
#include <X11/keysym.h>

#include "util.h"

/* macros */
#define MAXWS            16              /* workspaces per monitor */
#define LEN(x)           (sizeof(x) / sizeof((x)[0]))
#define MIN(a, b)        ((a) < (b) ? (a) : (b))
#define MAX(a, b)        ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
#define CLEANMASK(m)     ((m) & ~(LockMask | numlockmask))
#define ROOTMASK         (SubstructureRedirectMask | SubstructureNotifyMask | \
                          StructureNotifyMask | KeyPressMask | KeyReleaseMask)
#define MAXMON           8
#define MAXDESK          (MAXMON * MAXWS)
#define NSTRUT           8

typedef union {
	int i;
	struct { int x, y; } d;
	const char *const *v;
} Arg;

typedef struct {
	unsigned int mod;
	KeySym ks;
	void (*func)(const Arg *);
	const Arg arg;
	int norepeat;
} Bind;

/* window rules */
enum { RuleUnset = 0, RuleOff, RuleOn };
enum { SizeUnset = 0, SizeAuto, SizeProportion, SizeFixed };
enum {
	RULE_FLOAT = 1 << 0,
	RULE_TILED = 1 << 1,
	RULE_FULLSCREEN = 1 << 2,
	RULE_NO_FULLSCREEN = 1 << 3,
	RULE_MAXIMIZED = 1 << 4,
	RULE_NO_MAXIMIZED = 1 << 5,
	RULE_FOCUS = 1 << 6,
	RULE_NO_FOCUS = 1 << 7
};

typedef struct {
	int kind;
	double value;
} RuleSize;

/* opening rule row: { class, title, flags, workspace, monitor, width, height, pos } */
typedef struct {
	const char *class;  /* POSIX ERE; NULL matches any */
	const char *title;
	int flags;          /* RULE_FLOAT, RULE_TILED, RULE_FULLSCREEN, ... */
	int workspace;      /* 0 = current; else 1-based */
	int monitor;        /* 0 = current; else 1-based */
	double width;       /* 0 = default; -1 = auto; <=1 = share; >1 = pixels */
	double height;
	const char *pos;    /* "anchor x y" or NULL */
} Rule;

typedef struct {
	int open_floating, open_fullscreen, open_maximized, open_focused;
	int open_workspace, open_monitor;
	RuleSize default_col_width, default_win_height;
	int has_float_pos, float_rel;
	int float_x, float_y;
} ResolvedRules;

/* enums */
enum { WM_PROTOCOLS, WM_DELETE_WINDOW, WM_TAKE_FOCUS, WM_STATE, WMCOUNT };
enum { DockType = 1, DesktopType };
enum {
	NET_SUPPORTED, NET_CLIENT_LIST, NET_ACTIVE_WINDOW, NET_WM_STATE,
	NET_WM_STATE_FULLSCREEN, NET_WM_WINDOW_TYPE, NET_WM_WINDOW_TYPE_DOCK,
	NET_WM_WINDOW_TYPE_DESKTOP, NET_WM_WINDOW_TYPE_DIALOG,
	NET_WM_WINDOW_TYPE_UTILITY, NET_SUPPORTING_WM_CHECK, NET_WM_NAME,
	NET_UTF8, NET_WORKAREA, NET_FRAME_EXTENTS, NET_WM_STRUT,
	NET_WM_STRUT_PARTIAL, NET_NUMBER_OF_DESKTOPS, NET_CURRENT_DESKTOP,
	NET_DESKTOP_NAMES, NET_DESKTOP_VIEWPORT, NET_WM_DESKTOP, NET_CLOSE_WINDOW,
	NETCOUNT
};

/* structs */
typedef struct Client {
	Window win, frame;
	struct Client *next;	/* next client in column or floating list */
	struct Client *allnext;	/* next client in global mapping-order list */
	struct Monitor *mon;
	int floating, fullscreen, hidden, takefocus, takeinput, urgent;
	int fsmaximized;	/* fullscreen maximized the column itself */
	int fswasfloat;		/* entered fullscreen from the floating layer */
	int fsfromcol, fsfromwin;	/* original column and slot for fullscreen restore */
	int fsexpelled;		/* moved out of a shared column by fullscreen */
	Window fsanchorwin;	/* a window in the column fullscreen was expelled from */
	int fx, fy, fw, fh;	/* logical float box (outer, may hang off monitor) */
	int minw, minh, maxw, maxh;
	int has_float_pos, float_rel, float_x, float_y;
	/* placed client geometry (root-relative outer) */
	int cx, cy, cw, ch, bw;
	int gx, gy, gw, gh;	/* placed frame geometry (clipped to monitor) */
	int fixedh;		/* hand-set outer height (0 = automatic) */
	double heightweight;	/* automatic height weight */
	double colprop;		/* column width remembered while this client was alone */
	int colfixedw;		/* fixed column width remembered while alone */
	long desktop;		/* last published _NET_WM_DESKTOP index */
} Client;

typedef struct Column {
	Client *c;
	double prop, saved;
	int fixedw, savedfixed;
	int maximized;
} Column;

typedef struct {
	Client *win;
	int scroll, selwin, valid;
} SavedView;

typedef struct {
	Client *win;
	int x, w;
} FocusAnchor;

typedef struct Workspace {
	Column *col;		/* columns in left-to-right order */
	Client *floats;		/* floating-layer stack */
	Client *ffocus;		/* floating window that receives focus on the float layer */
	FocusAnchor focus;	/* focused window whose screen position is kept stable */
	SavedView view;		/* saved offset for fullscreen/unfullscreen */
	SavedView temp;		/* newly opened column view */
	int n, sel, selwin;	/* column count, focused column, focused window in it */
	int scroll, layer;	/* horizontal view offset, 0 = tiling, 1 = floats */
} Workspace;

typedef struct Monitor {
	int x, y, w, h;		/* work area (head box minus struts) */
	int headx, heady, headw, headh;	/* raw head box from Xinerama */
	Workspace ws[MAXWS];
	int nws, curws;
} Monitor;

static struct {
	Client *client;
	int active, moving;
	int startx, starty, edgedx, edgedy;
	int floatx, floaty, floatw, floath;
	int colw, winh;
} mouse;

static struct {
	Window w;
	int strut[12], partial;
} docks[NSTRUT];
static int ndocks;

typedef struct {
	Window w;
	int hidden, pending;
} DockWin;
static DockWin dockwins[NSTRUT];
static int ndockwins;

/* function declarations */
static void centercol(const Arg *a);
static void consume_or_expel_window(const Arg *a);
#ifdef VSWM_CHECK
static void dumpstate(void);
#endif
static void ensurevisible(Monitor *m);
static void focuscol(const Arg *a);
static void focusmon(const Arg *a);
static void focuswin(const Arg *a);
static void focusws(const Arg *a);
static void killclient(const Arg *a);
static void movecol(const Arg *a);
static void movecoltows(const Arg *a);
static void movewin(const Arg *a);
static void movewintows(const Arg *a);
static void quit(const Arg *a);
static void resize(const Arg *a);
static void sendcolmon(const Arg *a);
static void sendwinmon(const Arg *a);
static void spawn(const Arg *a);
static void stepcoltows(const Arg *a);
static void stepwintows(const Arg *a);
static void sync_docks(void);
static void switchws(const Arg *a);
static void togglefloat(const Arg *a);
static void togglefs(const Arg *a);
static void togglelayer(const Arg *a);
static void togglemax(const Arg *a);
static unsigned long alloccolor(const char *name);

/* ---- configuration ---------------------------------------------------- */

#include "config.h"

/* ---- global state ----------------------------------------------------- */

Display *dpy;
const char *argv0;
static Window root, checkwin;
static int screen, shutting_down, nmons;
static volatile sig_atomic_t running = 1;
static Colormap cmap;
static Monitor mons[MAXMON], *selmon;
static Client *clients, *sel;
static Bool autorep, keydown[256];
static Cursor resize_cursor, move_cursor;
static unsigned int numlockmask;
static unsigned long colfocus, colnormal, colurgent;
static Time lastinput;
static Atom wmatoms[WMCOUNT], netatoms[NETCOUNT];

typedef struct {
	int has_class, has_title;
	regex_t class, title;
} RuleRegex;

typedef struct {
	RuleRegex re;
	int disabled;
	int has_pos, float_rel, float_x, float_y;
} CompiledRule;

static CompiledRule *crules;
static int ncrules;

/* ---- X11 & EWMH helpers ------------------------------------------------ */

static int
getprop(Window w, Atom prop, Atom req, long len,
        unsigned char **data, unsigned long *n)
{
	Atom type;
	int fmt;
	unsigned long left;

	*data = NULL;
	*n = 0;
	if (XGetWindowProperty(dpy, w, prop, 0, len, False, req, &type, &fmt,
	                       n, &left, data) != Success || !*data)
		return 0;
	if (type == req)
		return fmt;
	XFree(*data);
	*data = NULL;
	*n = 0;
	return 0;
}

static int
hasatom(Window w, Atom prop, Atom val)
{
	unsigned char *data = NULL;
	unsigned long n = 0, i;
	int hit = 0;

	if (getprop(w, prop, XA_ATOM, 32, &data, &n) == 32)
		for (i = 0; i < n && !hit; i++)
			hit = (((Atom *)data)[i] == val);
	if (data)
		XFree(data);
	return hit;
}

static void
sendproto(Window w, Atom proto)
{
	XEvent ev = { .xclient = {
		.type = ClientMessage, .window = w,
		.message_type = wmatoms[WM_PROTOCOLS], .format = 32,
		.data.l = { (long)proto, (long)CurrentTime }
	} };
	XSendEvent(dpy, w, False, NoEventMask, &ev);
}

/* ---- window rule compilation, matching & dynamic fields -------------- */

static const struct {
	const char *name;
	signed char hx, hy; /* -1 = start, 0 = center, 1 = end */
} floatanchors[] = {
	{ "top-left",     -1, -1 },
	{ "top-right",     1, -1 },
	{ "bottom-left",  -1,  1 },
	{ "bottom-right",  1,  1 },
	{ "top",           0, -1 },
	{ "bottom",        0,  1 },
	{ "left",         -1,  0 },
	{ "right",         1,  0 },
};

static inline int
roundi(double v)
{
	return (int)(v < 0 ? v - 0.5 : v + 0.5);
}

static int
compileregex(regex_t *re, int *has, const char *pat, const char *kind)
{
	if (!pat)
		return 1;
	if (regcomp(re, pat, REG_EXTENDED | REG_NOSUB)) {
		warn("invalid %s regex: %s", kind, pat);
		return 0;
	}
	*has = 1;
	return 1;
}

static int
parsefloatpos(const char *s, int *rel, int *x, int *y)
{
	char name[24], extra;
	size_t i;

	if (sscanf(s, "%23s %d %d %c", name, x, y, &extra) != 3)
		return 0;
	for (i = 0; i < LEN(floatanchors); i++) {
		if (!strcmp(name, floatanchors[i].name)) {
			*rel = (int)i;
			return 1;
		}
	}
	return 0;
}

static RuleSize
rulesize(double v)
{
	RuleSize s = { SizeUnset, 0 };

	if (v < 0)
		s.kind = SizeAuto;
	else if (v > 0 && v <= 1.0) {
		s.kind = SizeProportion;
		s.value = v;
	} else if (v > 1.0) {
		s.kind = SizeFixed;
		s.value = v;
	}
	return s;
}

static void
initrules(void)
{
	int i;

	ncrules = (int)LEN(rules);
	if (ncrules <= 0)
		return;
	if (!(crules = calloc((size_t)ncrules, sizeof *crules)))
		die("out of memory");
	for (i = 0; i < ncrules; i++) {
		const Rule *r = &rules[i];
		CompiledRule *cr = &crules[i];
		int ok = compileregex(&cr->re.class, &cr->re.has_class, r->class, "class");

		ok &= compileregex(&cr->re.title, &cr->re.has_title, r->title, "title");
		if (!ok) {
			cr->disabled = 1;
			continue;
		}
		if (r->pos) {
			if (parsefloatpos(r->pos, &cr->float_rel, &cr->float_x,
			                  &cr->float_y)) {
				cr->has_pos = 1;
			} else {
				warn("invalid float position: %s", r->pos);
				cr->disabled = 1;
			}
		}
	}
}

static void
freerules(void)
{
	int i;

	for (i = 0; i < ncrules; i++) {
		RuleRegex *re = &crules[i].re;

		if (re->has_class)
			regfree(&re->class);
		if (re->has_title)
			regfree(&re->title);
	}
	free(crules);
	crules = NULL;
	ncrules = 0;
}

typedef struct {
	char *instance, *class, *title;
} WinId;

static char *
readwinname(Window w)
{
	unsigned char *data = NULL;
	unsigned long n = 0;
	char *s = NULL, *name = NULL;

	if (getprop(w, netatoms[NET_WM_NAME], netatoms[NET_UTF8], 4096L,
	            &data, &n) == 8 && data) {
		if (!(s = malloc((size_t)n + 1)))
			die("out of memory");
		memcpy(s, data, (size_t)n);
		s[n] = '\0';
	} else if (XFetchName(dpy, w, &name) && name) {
		if (!(s = malloc(strlen(name) + 1)))
			die("out of memory");
		strcpy(s, name);
		XFree(name);
	}
	if (data)
		XFree(data);
	return s;
}

static void
readwinid(Window w, WinId *id)
{
	XClassHint ch = {0};

	id->instance = id->class = id->title = NULL;
	if (XGetClassHint(dpy, w, &ch)) {
		id->instance = ch.res_name;
		id->class = ch.res_class;
	}
	id->title = readwinname(w);
}

static void
freewinid(WinId *id)
{
	if (id->instance)
		XFree(id->instance);
	if (id->class)
		XFree(id->class);
	free(id->title);
}

static int
regexmatch(const regex_t *re, const char *s)
{
	return re && s && regexec(re, s, 0, NULL, 0) == 0;
}

static int
rulematch(const RuleRegex *re, const WinId *id)
{
	if (re->has_class &&
	    !regexmatch(&re->class, id->instance) &&
	    !regexmatch(&re->class, id->class))
		return 0;
	if (re->has_title && !regexmatch(&re->title, id->title))
		return 0;
	return 1;
}

static void
applyruleflag(int flags, int on, int off, int *dst)
{
	if (flags & on)
		*dst = RuleOn;
	if (flags & off)
		*dst = RuleOff;
}

static void
resolveclientrules(Window w, ResolvedRules *rr)
{
	WinId id;
	int i;

	memset(rr, 0, sizeof *rr);
	readwinid(w, &id);
	for (i = 0; i < ncrules; i++) {
		const Rule *r = &rules[i];
		const CompiledRule *cr = &crules[i];

		if (cr->disabled || !rulematch(&cr->re, &id))
			continue;
		applyruleflag(r->flags, RULE_FLOAT, RULE_TILED, &rr->open_floating);
		applyruleflag(r->flags, RULE_FULLSCREEN, RULE_NO_FULLSCREEN, &rr->open_fullscreen);
		applyruleflag(r->flags, RULE_MAXIMIZED, RULE_NO_MAXIMIZED, &rr->open_maximized);
		applyruleflag(r->flags, RULE_FOCUS, RULE_NO_FOCUS, &rr->open_focused);
		if (r->workspace)
			rr->open_workspace = r->workspace;
		if (r->monitor)
			rr->open_monitor = r->monitor;
		if (r->width)
			rr->default_col_width = rulesize(r->width);
		if (r->height)
			rr->default_win_height = rulesize(r->height);
		if (cr->has_pos) {
			rr->has_float_pos = 1;
			rr->float_rel = cr->float_rel;
			rr->float_x = cr->float_x;
			rr->float_y = cr->float_y;
		}
	}
	freewinid(&id);
}

static void
setborder(Client *c)
{
	XSetWindowBorder(dpy, c->win,
	                 c == sel ? colfocus : c->urgent ? colurgent : colnormal);
}

static void
seturgent(Client *c, int urgent)
{
	XWMHints *h;

	urgent = urgent && c != sel;
	if (c->urgent != urgent) {
		c->urgent = urgent;
		setborder(c);
	}
	if (!(h = XGetWMHints(dpy, c->win)))
		return;
	if (!!(h->flags & XUrgencyHint) != urgent) {
		if (urgent)
			h->flags |= XUrgencyHint;
		else
			h->flags &= ~XUrgencyHint;
		XSetWMHints(dpy, c->win, h);
	}
	XFree(h);
}

static void
publishclients(void)
{
	Client *c;
	Window *w;
	int n = 0, i = 0;

	for (c = clients; c; c = c->allnext)
		n++;
	if (!(w = malloc((size_t)MAX(1, n) * sizeof *w)))
		return;
	for (c = clients; c; c = c->allnext)
		w[i++] = c->win;
	XChangeProperty(dpy, root, netatoms[NET_CLIENT_LIST], XA_WINDOW, 32,
	                PropModeReplace, (unsigned char *)w, i);
	free(w);
}

static void
publishworkarea(void)
{
	long wa[4];

	if (!selmon)
		return;
	wa[0] = selmon->x;
	wa[1] = selmon->y;
	wa[2] = selmon->w;
	wa[3] = selmon->h;
	XChangeProperty(dpy, root, netatoms[NET_WORKAREA], XA_CARDINAL, 32,
	                PropModeReplace, (unsigned char *)wa, 4);
}

static int
desktopfind(long idx, Monitor **mp, int *wsp)
{
	int i;
	long base = 0;

	if (idx < 0)
		return 0;
	for (i = 0; i < nmons; i++) {
		if (idx < base + mons[i].nws) {
			*mp = &mons[i];
			*wsp = (int)(idx - base);
			return 1;
		}
		base += mons[i].nws;
	}
	return 0;
}

static void
publishclientdesktop(Client *c, long desktop)
{
	if (c->desktop == desktop)
		return;
	XChangeProperty(dpy, c->win, netatoms[NET_WM_DESKTOP], XA_CARDINAL, 32,
	                PropModeReplace, (unsigned char *)&desktop, 1);
	c->desktop = desktop;
}

static void
publishdesktops(void)
{
	static int last_n = -1, last_cur = -1;
	static char last_names[MAXDESK * 4];
	static long last_vp[MAXDESK * 2];
	Monitor *sm = selmon ? selmon : &mons[0];
	long cur = 0, num, vp[MAXDESK * 2];
	char names[MAXDESK * 4];
	Client *c;
	int i, j, k, n = 0, off = 0, len;

	for (i = 0; i < nmons; i++) {
		Monitor *m = &mons[i];
		for (j = 0; j < m->nws && n < MAXDESK; j++, n++) {
			Workspace *ws = &m->ws[j];
			if (m == sm && j == m->curws)
				cur = n;
			len = snprintf(names + off, sizeof names - off, "%d", j + 1);
			if (len < 0 || (size_t)len >= sizeof names - off)
				break;
			off += len + 1;
			vp[2 * n] = m->headx;
			vp[2 * n + 1] = m->heady;
			for (k = 0; k < ws->n; k++)
				for (c = ws->col[k].c; c; c = c->next)
					publishclientdesktop(c, n);
			for (c = ws->floats; c; c = c->next)
				publishclientdesktop(c, n);
		}
	}
	if (!n)
		return;
	num = n;
	if (n != last_n || memcmp(names, last_names, (size_t)off) != 0 ||
	    memcmp(vp, last_vp, (size_t)n * 2 * sizeof vp[0]) != 0) {
		XChangeProperty(dpy, root, netatoms[NET_NUMBER_OF_DESKTOPS], XA_CARDINAL, 32,
		                PropModeReplace, (unsigned char *)&num, 1);
		XChangeProperty(dpy, root, netatoms[NET_DESKTOP_NAMES], netatoms[NET_UTF8], 8,
		                PropModeReplace, (unsigned char *)names, off);
		XChangeProperty(dpy, root, netatoms[NET_DESKTOP_VIEWPORT], XA_CARDINAL, 32,
		                PropModeReplace, (unsigned char *)vp, 2 * n);
		last_n = n;
		memcpy(last_names, names, (size_t)off);
		memcpy(last_vp, vp, (size_t)n * 2 * sizeof vp[0]);
	}
	if (cur != last_cur) {
		XChangeProperty(dpy, root, netatoms[NET_CURRENT_DESKTOP], XA_CARDINAL, 32,
		                PropModeReplace, (unsigned char *)&cur, 1);
		last_cur = (int)cur;
	}
}

static void
publishfs(Client *c)
{
	unsigned char *data = NULL;
	unsigned long len = 0, outlen = 0;
	Atom full = netatoms[NET_WM_STATE_FULLSCREEN], *old, *out;
	int i, found = 0;

	if (getprop(c->win, netatoms[NET_WM_STATE], XA_ATOM, 64, &data, &len) != 32) {
		if (data) XFree(data);
		data = NULL;
		len = 0;
	}
	old = (Atom *)data;
	if (!(out = malloc((len + 1) * sizeof *out)))
		die("out of memory");
	for (i = 0; i < (int)len; i++) {
		if (old[i] == full) {
			found = 1;
			continue;
		}
		out[outlen++] = old[i];
	}
	if (c->fullscreen && !found)
		out[outlen++] = full;
	if (outlen)
		XChangeProperty(dpy, c->win, netatoms[NET_WM_STATE], XA_ATOM, 32,
		                PropModeReplace, (unsigned char *)out, (int)outlen);
	else
		XDeleteProperty(dpy, c->win, netatoms[NET_WM_STATE]);
	free(out);
	if (data)
		XFree(data);
}

static void
readhints(Client *c)
{
	XSizeHints h;
	long sup = 0;

	c->minw = c->minh = c->maxw = c->maxh = 0;
	if (!XGetWMNormalHints(dpy, c->win, &h, &sup))
		return;
	if (sup & PMinSize) {
		c->minw = h.min_width;
		c->minh = h.min_height;
	}
	if (sup & PMaxSize) {
		c->maxw = h.max_width;
		c->maxh = h.max_height;
	}
}

static void
readinputhint(Client *c)
{
	XWMHints *h = XGetWMHints(dpy, c->win);

	c->takeinput = h ? (!(h->flags & InputHint) || h->input) : 1;
	seturgent(c, h && (h->flags & XUrgencyHint));
	if (h)
		XFree(h);
}

static void
fitfloathints(Client *c)
{
	if (c->minw) c->fw = MAX(c->fw, border_outset(c->minw, BORDER));
	if (c->minh) c->fh = MAX(c->fh, border_outset(c->minh, BORDER));
	c->fw = MAX(c->fw, MINFLOAT);
	c->fh = MAX(c->fh, MINFLOAT);
	if (c->maxw) c->fw = MIN(c->fw, border_outset(c->maxw, BORDER));
	if (c->maxh) c->fh = MIN(c->fh, border_outset(c->maxh, BORDER));
}

/* ---- containers: columns, workspaces, floats -------------------------- */

static Client *
wintoclient(Window w)
{
	Client *c;

	for (c = clients; c; c = c->allnext)
		if (c->win == w || c->frame == w)
			return c;
	return NULL;
}

static int
colcount(Column *col)
{
	Client *c;
	int n = 0;

	for (c = col->c; c; c = c->next)
		n++;
	return n;
}

static Client *
colat(Column *col, int i)
{
	Client *c = col->c;

	while (c && i-- > 0)
		c = c->next;
	return c;
}

static int
colindex(Column *col, Client *t)
{
	Client *c;
	int i = 0;

	for (c = col->c; c; c = c->next, i++)
		if (c == t)
			return i;
	return -1;
}

static void
collink(Column *col, Client *c, int at)
{
	Client *x;
	int i = 0;

	if (at <= 0 || !col->c) {
		c->next = col->c;
		col->c = c;
		return;
	}
	for (x = col->c; x->next && i < at - 1; x = x->next, i++)
		;
	c->next = x->next;
	x->next = c;
}

static void
colunlink(Column *col, Client *c)
{
	Client **p;

	for (p = &col->c; *p && *p != c; p = &(*p)->next)
		;
	if (*p) {
		*p = c->next;
		c->next = NULL;
	}
}

static void
floatattach_ex(Workspace *ws, Client *c, int focus)
{
	c->floating = 1;
	c->next = ws->floats;
	ws->floats = c;
	if (focus) {
		ws->ffocus = c;
		ws->layer = 1;
	} else if (!ws->ffocus) {
		ws->ffocus = c;
	}
}

static void
floatattach(Workspace *ws, Client *c)
{
	floatattach_ex(ws, c, 1);
}

static void
floatdetach(Workspace *ws, Client *c)
{
	Client **p;

	for (p = &ws->floats; *p && *p != c; p = &(*p)->next)
		;
	if (!*p)
		return;
	*p = c->next;
	c->next = NULL;
	if (ws->ffocus == c) {
		ws->ffocus = ws->floats;
		ws->layer = ws->ffocus ? 1 : 0;
	}
}

static Column *
wsinscol(Workspace *ws, int at)
{
	if (!(ws->col = realloc(ws->col, (size_t)(ws->n + 1) * sizeof *ws->col)))
		die("out of memory");
	at = CLAMP(at, 0, ws->n);
	memmove(&ws->col[at + 1], &ws->col[at], (size_t)(ws->n - at) * sizeof *ws->col);
	memset(&ws->col[at], 0, sizeof ws->col[at]);
	ws->n++;
	return &ws->col[at];
}

static void
wsclampsel(Workspace *ws)
{
	int n = ws->n ? colcount(&ws->col[ws->sel]) : 0;

	if (ws->selwin >= n)
		ws->selwin = n ? n - 1 : 0;
}

static void
wsdelcol(Workspace *ws, int at)
{
	if (at < 0 || at >= ws->n)
		return;
	ws->col[at].c = NULL;
	memmove(&ws->col[at], &ws->col[at + 1],
	        (size_t)(ws->n - at - 1) * sizeof *ws->col);
	memset(&ws->col[--ws->n], 0, sizeof ws->col[0]);
	if (at < ws->sel)
		ws->sel--;
	ws->sel = CLAMP(ws->sel, 0, MAX(0, ws->n - 1));
	wsclampsel(ws);
}

static Column *
colinsert(Workspace *ws, Client *c, int at, double prop)
{
	Column *col;

	at = CLAMP(at, 0, ws->n);
	col = wsinscol(ws, at);
	col->prop = prop > 0 ? prop : c->colprop > 0 ? c->colprop : COLW_PROP;
	col->fixedw = prop > 0 ? 0 : c->colfixedw;
	col->c = c;
	c->next = NULL;
	return col;
}

static void
coladd(Workspace *ws, Client *c, int at)
{
	colinsert(ws, c, at, 0);
	ws->sel = CLAMP(at, 0, ws->n - 1);
	ws->selwin = 0;
	ws->layer = 0;
}

static void
colrem(Column *col, Client *c)
{
	if (!col->maximized && colcount(col) == 1) {
		c->colprop = col->prop;
		c->colfixedw = col->fixedw;
	}
	colunlink(col, c);
}

/* remove a window from workspace column ci, pruning the column if empty */
static void
wsunlink(Workspace *ws, int ci, Client *c)
{
	int was = colindex(&ws->col[ci], c);

	colrem(&ws->col[ci], c);
	if (!ws->col[ci].c)
		wsdelcol(ws, ci);
	else {
		if (ci == ws->sel && was >= 0 && was < ws->selwin)
			ws->selwin--;
		wsclampsel(ws);
	}
}

static int
wsfind(Monitor *m, Client *c, int *ci, int *wi, int *flt)
{
	int i, j, k;
	Client *x;

	for (i = 0; i < m->nws; i++) {
		for (x = m->ws[i].floats; x; x = x->next)
			if (x == c) {
				if (flt) *flt = 1;
				return i;
			}
		for (j = 0; j < m->ws[i].n; j++)
			if ((k = colindex(&m->ws[i].col[j], c)) >= 0) {
				if (ci) *ci = j;
				if (wi) *wi = k;
				if (flt) *flt = 0;
				return i;
			}
	}
	return -1;
}

/* ---- geometry, frame clipping, scrolling & layout --------------------- */

static void
sendconfigure(Client *c)
{
	XConfigureEvent ce;

	memset(&ce, 0, sizeof ce);
	ce.type = ConfigureNotify;
	ce.display = dpy;
	ce.event = ce.window = c->win;
	ce.x = c->cx + c->bw;
	ce.y = c->cy + c->bw;
	ce.width = c->cw;
	ce.height = c->ch;
	ce.border_width = c->bw;
	ce.above = None;
	XSendEvent(dpy, c->win, False, StructureNotifyMask, (XEvent *)&ce);
}

static void
place(Client *c, int x, int y, int w, int h, int bw)
{
	Monitor *m = c->mon;
	int gx = x, gy = y, gw = w, gh = h;
	int innerx, innery, innerw, innerh;
	int prevx = c->cx - c->gx, prevy = c->cy - c->gy;
	XWindowChanges framechg, clientchg;
	unsigned frame_mask = 0, client_mask = 0;
	int moved = 0, grew;

	/* clip frame to monitor work area (or the full head for fullscreen) */
	if (m) {
		int cx = c->fullscreen ? m->headx : m->x;
		int cy = c->fullscreen ? m->heady : m->y;
		int cw = c->fullscreen ? m->headw : m->w;
		int ch = c->fullscreen ? m->headh : m->h;

		gx = MAX(x, cx);
		gy = MAX(y, cy);
		gw = MIN(x + w, cx + cw) - gx;
		gh = MIN(y + h, cy + ch) - gy;
		if (gw < 1 || gh < 1) { gx = gy = -1; gw = gh = 1; }
	}
	if (c->gx != gx || c->gy != gy || c->gw != gw || c->gh != gh) {
		framechg = (XWindowChanges){ .x = gx, .y = gy, .width = gw, .height = gh };
		frame_mask = CWX | CWY | CWWidth | CWHeight;
		moved = 1;
	}
	innerw = MAX(1, border_inset(w, bw));
	innerh = MAX(1, border_inset(h, bw));
	innerx = x - gx;
	innery = y - gy;
	clientchg = (XWindowChanges){
		.x = innerx, .y = innery, .width = innerw, .height = innerh, .border_width = bw
	};
	if (c->bw != bw) client_mask |= CWBorderWidth;
	if (prevx != innerx) client_mask |= CWX;
	if (prevy != innery) client_mask |= CWY;
	if (c->cw != innerw) client_mask |= CWWidth;
	if (c->ch != innerh) client_mask |= CWHeight;
	if (client_mask) moved = 1;

	/* grow client before expanding frame, shrink frame before shrinking client */
	grew = innerw > c->cw || innerh > c->ch;
	if (grew && client_mask) {
		XConfigureWindow(dpy, c->win, client_mask, &clientchg);
		client_mask = 0;
	}
	if (frame_mask) {
		XConfigureWindow(dpy, c->frame, frame_mask, &framechg);
		c->gx = gx; c->gy = gy; c->gw = gw; c->gh = gh;
	}
	if (client_mask)
		XConfigureWindow(dpy, c->win, client_mask, &clientchg);
	c->cx = x; c->cy = y; c->cw = innerw; c->ch = innerh; c->bw = bw;
	if (moved)
		sendconfigure(c);
}

static inline int
viewwidth(Monitor *m)
{
	return m->w - 2 * GAP;
}

static inline int
viewheight(Monitor *m)
{
	return m->h - 2 * GAP;
}

static inline int
colfull(Monitor *m)
{
	return MAX(1, m->w - GAP);
}

static int
colwidth(Workspace *ws, int i, Monitor *m)
{
	Column *col = &ws->col[i];
	Client *c;
	int view = MAX(1, viewwidth(m)), minw = MIN(MINCOLW, view);
	int full = colfull(m), w;

	for (c = col->c; c; c = c->next)
		if (c->fullscreen)
			return m->w;
	if (col->fixedw > 0)
		w = col->fixedw;
	else
		w = roundi((double)full * col->prop - GAP);
	return CLAMP(w, minw, view);
}

static void
setcolwidth(Column *col, Monitor *m, int w)
{
	int view = MAX(1, viewwidth(m)), minw = MIN(MINCOLW, view);
	int full = colfull(m);

	w = CLAMP(w, minw, view);
	col->fixedw = 0;
	col->savedfixed = 0;
	col->prop = ((double)w + GAP) / full;
}

static void
setcolmax(Column *col, int on)
{
	if (on) {
		if (!col->maximized) {
			col->saved = col->prop;
			col->savedfixed = col->fixedw;
			col->maximized = 1;
		}
		col->prop = 1.0;
		col->fixedw = 0;
	} else if (col->maximized) {
		col->prop = col->saved > 0 ? col->saved : COLW_PROP;
		col->fixedw = col->savedfixed;
		col->savedfixed = 0;
		col->maximized = 0;
	}
}

static int
colx(Workspace *ws, int i, Monitor *m)
{
	int j, x = 0;

	for (j = 0; j < i; j++)
		x += colwidth(ws, j, m) + GAP;
	return x;
}

static void
setfocusanchor(Workspace *ws, Client *c, int x, int w)
{
	ws->focus.win = c;
	ws->focus.x = x;
	ws->focus.w = w;
}

static void
syncfocuspos(Workspace *ws, Monitor *m)
{
	if (ws->n)
		setfocusanchor(ws, colat(&ws->col[ws->sel], ws->selwin),
		               colx(ws, ws->sel, m), colwidth(ws, ws->sel, m));
	else
		setfocusanchor(ws, NULL, 0, 0);
}

static void
saveview(SavedView *v, Client *c, int scroll, int selwin)
{
	v->win = c;
	v->scroll = scroll;
	v->selwin = selwin;
	v->valid = 1;
}

static void
clearview(SavedView *v)
{
	v->win = NULL;
	v->valid = 0;
}

static void
clearviews(Workspace *ws)
{
	clearview(&ws->view);
	clearview(&ws->temp);
	setfocusanchor(ws, NULL, -1, 0);
}

static void
ensurevisible(Monitor *m)
{
	Workspace *ws = &m->ws[m->curws];
	Client *focused;
	int view = viewwidth(m), x, w, total;

	if (!ws->n || ws->sel < 0 || ws->sel >= ws->n) {
		ws->scroll = 0;
		clearviews(ws);
		return;
	}
	/* Saved offsets are only valid while their window stays in the focused column. */
	if (ws->view.valid && colindex(&ws->col[ws->sel], ws->view.win) < 0)
		clearview(&ws->view);
	if (ws->temp.valid && colindex(&ws->col[ws->sel], ws->temp.win) < 0)
		clearview(&ws->temp);

	focused = colat(&ws->col[ws->sel], ws->selwin);
	total = colx(ws, ws->n, m) - GAP;
	x = colx(ws, ws->sel, m);
	w = colwidth(ws, ws->sel, m);

	/* Keep the focused window stationary on screen while the same column is
	 * focused: columns to its left opening, closing or resizing only shift x,
	 * which is compensated in scroll. The normal bounds clamping is skipped
	 * so the compensation is not undone. */
	if (ws->focus.x >= 0 && ws->focus.w == w &&
	    (ws->focus.win == focused || ws->focus.x == x)) {
		ws->scroll += x - ws->focus.x;
		setfocusanchor(ws, focused, x, w);
		return;
	}
	setfocusanchor(ws, focused, x, w);

	if (w >= view) {
		ws->scroll = x;
		return;
	}
	ws->scroll = CLAMP(ws->scroll, x + w - view, x);

	int first = colwidth(ws, 0, m);
	int last = colwidth(ws, ws->n - 1, m);
	int mins = first < view ? -(view - first) / 2 : 0;
	int maxs = MAX(0, total - view) + (last < view ? (view - last) / 2 : 0);
	ws->scroll = CLAMP(ws->scroll, mins, maxs);
}

static int
clientminh(Client *c)
{
	return c->minh ? border_outset(c->minh, BORDER) : 1;
}

static void
arrangecol(Workspace *ws, int ci, Monitor *m, int x, int areay,
           int areaheight, Client *focused_tile)
{
	Column *col = &ws->col[ci];
	int n = colcount(col), cw = colwidth(ws, ci, m);
	struct { int minh, atmin; } fitbuf[64], *fit = fitbuf;
	Client *c;
	int k, avail, y, h, pinned = 0, autos_minh = 0, pin_num = 1, pin_den = 1;
	long pin_rem, pin_den_rem;
	int free_space, min_reserve, remaining, changed, auto_count, auto_i;
	double weightsum, wrem;

	if (!n)
		return;
	if (n > (int)LEN(fitbuf) && !(fit = calloc((size_t)n, sizeof *fit)))
		die("out of memory");

	avail = areaheight - (n - 1) * GAP;
	for (c = col->c, k = 0; c; c = c->next, k++) {
		fit[k].atmin = 0;
		fit[k].minh = clientminh(c);
		if (c->fixedh) {
			pinned += c->fixedh;
		} else {
			autos_minh += fit[k].minh;
			if (n == 1 || c->heightweight <= 0)
				c->heightweight = 1.0;
		}
	}
	if (pinned > 0 && pinned > avail - autos_minh) {
		pin_num = MAX(0, avail - autos_minh);
		pin_den = pinned;
		pinned = pin_num;
	}
	free_space = avail - pinned;

	for (min_reserve = 0;;) {
		weightsum = 0;
		auto_count = 0;
		changed = 0;
		for (c = col->c, k = 0; c; c = c->next, k++)
			if (!c->fixedh && !fit[k].atmin) {
				weightsum += c->heightweight;
				auto_count++;
			}
		if (weightsum <= 0)
			break;
		for (c = col->c, k = 0; c; c = c->next, k++)
			if (!c->fixedh && !fit[k].atmin &&
			    roundi((free_space - min_reserve) * c->heightweight / weightsum) < fit[k].minh) {
				fit[k].atmin = 1;
				min_reserve += fit[k].minh;
				changed = 1;
			}
		if (!changed)
			break;
	}

	remaining = free_space - min_reserve;
	wrem = weightsum;
	pin_rem = pin_num;
	pin_den_rem = pin_den;
	auto_i = auto_count;
	y = areay;
	for (c = col->c, k = 0; c; c = c->next, k++) {
		if (c->fixedh) {
			if (pin_num == pin_den) {
				h = c->fixedh;
			} else {
				/* distribute scaling remainder evenly across pinned windows */
				h = (int)(((long)c->fixedh * pin_rem + pin_den_rem / 2) / pin_den_rem);
				pin_rem -= h;
				pin_den_rem -= c->fixedh;
			}
		} else if (fit[k].atmin) {
			h = fit[k].minh;
		} else if (--auto_i == 0) {
			h = remaining;
		} else {
			/* divide by remaining weight so shares stay proportional after rounding */
			h = roundi((double)remaining * c->heightweight / wrem);
			remaining -= h;
			wrem -= c->heightweight;
		}
		h = CLAMP(h, 1, MAX(1, areaheight - (y - areay)));
		if (c->fullscreen)
			place(c, c == focused_tile ? m->headx : x, m->heady,
			      m->headw, m->headh, FS_BORDER);
		else
			place(c, x, y, cw, h, BORDER);
		y += h + GAP;
	}
	if (fit != fitbuf)
		free(fit);
}

static void
raisefloats(Monitor *m)
{
	Workspace *ws;
	Client *c;

	if (!m)
		return;
	ws = &m->ws[m->curws];
	for (c = ws->floats; c; c = c->next)
		XRaiseWindow(dpy, c->frame);
	if (ws->ffocus)
		XRaiseWindow(dpy, ws->ffocus->frame);
	if (sel && sel->mon == m && sel->fullscreen)
		XRaiseWindow(dpy, sel->frame);
}

static int
floatdimension(int size, int minhint, int maxhint, int avail)
{
	int dim = MIN(size, avail);

	if (minhint && dim < border_outset(minhint, BORDER))
		dim = MIN(border_outset(minhint, BORDER), avail);
	if (maxhint)
		dim = MIN(dim, border_outset(maxhint, BORDER));
	return dim;
}

static int
floatposition(int pos, int size, int area_pos, int area_size)
{
	int keep;

	if (size >= area_size)
		return area_pos;
	keep = on_screen_minimum(size);
	return CLAMP(pos, area_pos + keep - size, area_pos + area_size - keep);
}

static int
alignpos(int base, int area, int size, int off, int align)
{
	if (align < 0)
		return base + off;
	if (align > 0)
		return base + area - size - off;
	return base + (area - size) / 2 + off;
}

static void
centerfloat(Client *c, Monitor *m)
{
	c->fx = m->x + (m->w - c->fw) / 2;
	c->fy = m->y + (m->h - c->fh) / 2;
}

static void
applyfloatpos(Client *c, Monitor *m)
{
	int rel = (c->float_rel >= 0 && c->float_rel < (int)LEN(floatanchors))
		? c->float_rel : 0;
	int x = alignpos(m->x, m->w, c->fw, c->float_x, floatanchors[rel].hx);
	int y = alignpos(m->y, m->h, c->fh, c->float_y, floatanchors[rel].hy);

	c->fx = floatposition(x, c->fw, m->x, m->w);
	c->fy = floatposition(y, c->fh, m->y, m->h);
}

static void
placefloatinit(Client *c, Monitor *m)
{
	fitfloathints(c);
	if (c->has_float_pos)
		applyfloatpos(c, m);
	else
		centerfloat(c, m);
}

static void
arrange(Monitor *m)
{
	Workspace *ws;
	Client *focused_tile, *c;
	int x, areay, areaheight, i, w, h;

	if (!m)
		return;
	ws = &m->ws[m->curws];
	focused_tile = (ws->n && ws->sel >= 0 && ws->sel < ws->n)
	               ? colat(&ws->col[ws->sel], ws->selwin) : NULL;
	x = m->x + GAP - ws->scroll;
	areay = m->y + GAP;
	areaheight = viewheight(m);

	for (i = 0; i < ws->n; i++) {
		arrangecol(ws, i, m, x, areay, areaheight, focused_tile);
		x += colwidth(ws, i, m) + GAP;
	}
	for (c = ws->floats; c; c = c->next) {
		if (c->fullscreen) {
			place(c, m->headx, m->heady, m->headw, m->headh, FS_BORDER);
			continue;
		}
		if (!c->fw) {
			c->fw = (int)(m->w * FLOATW_PROP);
			c->fh = (int)(m->h * FLOATH_PROP);
			placefloatinit(c, m);
		}
		w = floatdimension(c->fw, c->minw, c->maxw, m->w);
		h = floatdimension(c->fh, c->minh, c->maxh, m->h);
		c->fx = floatposition(c->fx, w, m->x, m->w);
		c->fy = floatposition(c->fy, h, m->y, m->h);
		place(c, c->fx, c->fy, w, h, BORDER);
	}
	raisefloats(m);
	XFlush(dpy);
}

/* ---- debug state dump (make DEBUG=1, VSWM_DUMP=1) ---------------------- */

#ifdef VSWM_CHECK
static void
dumpstate(void)
{
	Monitor *m;
	Workspace *ws;
	Column *col;
	Client *c;
	char *name;
	int i, j, k;

	if (!getenv("VSWM_DUMP")) return;
	for (i = 0; i < nmons; i++) {
		m = &mons[i]; ws = &m->ws[m->curws];
		printf("mon%d work=%d,%d %dx%d box=%d,%d %dx%d curws=%d nws=%d%s\n", i,
		       m->x, m->y, m->w, m->h, m->headx, m->heady, m->headw, m->headh,
		       m->curws, m->nws, m == selmon ? " SELMON" : "");
		printf("  ws%d n=%d sel=%d selwin=%d layer=%d scroll=%d%s\n",
		       m->curws, ws->n, ws->sel, ws->selwin, ws->layer, ws->scroll,
		       ws->ffocus ? " ffocus=yes" : "");
		for (j = 0; j < ws->n; j++) {
			col = &ws->col[j];
			printf("  col%d prop=%.4f w=%d max=%d%s\n", j, col->prop,
			       colwidth(ws, j, m), col->maximized, j == ws->sel ? " SEL" : "");
			for (c = col->c, k = 0; c; c = c->next, k++) {
				int x0 = c->cx, y0 = c->cy;
				int x1 = x0 + c->cw + 2 * c->bw, y1 = y0 + c->ch + 2 * c->bw;
				const char *clip = "inside";
				if (x0 < m->x || y0 < m->y || x1 > m->x + m->w || y1 > m->y + m->h)
					clip = (x1 <= m->x || x0 >= m->x + m->w ||
					        y1 <= m->y || y0 >= m->y + m->h) ? "away" : "clipped";
				name = NULL; XFetchName(dpy, c->win, &name);
				printf("    %-5s %-16s box=%d,%d %dx%d bw=%d mh=%d clip=%s%s%s\n",
				       (j == ws->sel && k == ws->selwin) ? "win*" : "win",
				       name ? name : "-", x0, y0, x1 - x0, y1 - y0, c->bw, c->fixedh,
				       clip, c == sel ? " SEL" : "", c->fullscreen ? " FS" : "");
				if (name) XFree(name);
			}
		}
		for (c = ws->floats; c; c = c->next) {
			name = NULL; XFetchName(dpy, c->win, &name);
			printf("    float %-16s at=%d,%d %dx%d mh=%d%s\n", name ? name : "-",
			       c->fx, c->fy, c->fw, c->fh, c->fixedh, c == ws->ffocus ? " FFOCUS" : "");
			if (name) XFree(name);
		}
	}
	fflush(stdout);
}
#else
#define dumpstate() ((void)0)
#endif

/* ---- monitors & EWMH struts ------------------------------------------- */

static XineramaScreenInfo *
querymons(int *n)
{
	XineramaScreenInfo *out;

	if (XineramaIsActive(dpy))
		return XineramaQueryScreens(dpy, n);
	if (!(out = malloc(sizeof *out)))
		return NULL;
	*out = (XineramaScreenInfo){
		.width = (short)DisplayWidth(dpy, screen),
		.height = (short)DisplayHeight(dpy, screen),
	};
	*n = 1;
	return out;
}

static int
uniquemons(XineramaScreenInfo *info, int n)
{
	int i, j, k = 0;

	for (i = 0; i < n; i++) {
		for (j = 0; j < k; j++)
			if (info[j].x_org == info[i].x_org && info[j].y_org == info[i].y_org &&
			    info[j].width == info[i].width && info[j].height == info[i].height)
				break;
		if (j == k)
			info[k++] = info[i];
	}
	return k;
}

static void
initmon(Monitor *m, int x, int y, int w, int h)
{
	memset(m, 0, sizeof *m);
	m->headx = x;
	m->heady = y;
	m->headw = w;
	m->headh = h;
	m->nws = 1;
}

static int
dockdrop(Window w)
{
	int i;

	for (i = 0; i < ndocks; i++)
		if (docks[i].w == w) {
			docks[i] = docks[--ndocks];
			return 1;
		}
	return 0;
}

static int
dockupdate(Window w, int forget)
{
	unsigned char *prop = NULL;
	unsigned long count = 0;
	int i, valid = 0, partial = 0, strut[12] = {0};

	if (forget)
		return dockdrop(w);
	if (getprop(w, netatoms[NET_WM_STRUT_PARTIAL], XA_CARDINAL, 12, &prop, &count) == 32
	    && count >= 12) {
		valid = partial = 1;
	} else {
		if (prop) XFree(prop);
		prop = NULL;
		if (getprop(w, netatoms[NET_WM_STRUT], XA_CARDINAL, 4, &prop, &count) == 32
		    && count >= 4)
			valid = 1;
	}
	if (valid)
		for (i = 0; i < (partial ? 12 : 4); i++)
			strut[i] = (int)((long *)prop)[i];
	if (prop)
		XFree(prop);
	if (!valid)
		return dockdrop(w);
	for (i = 0; i < ndocks && docks[i].w != w; i++)
		;
	if (i == ndocks) {
		if (ndocks >= NSTRUT)
			return 0;
		i = ndocks++;
		docks[i].w = w;
	}
	memcpy(docks[i].strut, strut, sizeof strut);
	docks[i].partial = partial;
	return 1;
}

static int
rangeoverlap(int start, int len, int first, int last)
{
	return len > 0 && first <= last && start <= last && start + len - 1 >= first;
}

static void
applystruts(void)
{
	Monitor *m;
	int i, k, e, edge[4];
	int sw = DisplayWidth(dpy, screen), sh = DisplayHeight(dpy, screen);

	for (i = 0; i < nmons; i++) {
		int on_edge[4], span_pos[4], span_len[4];

		m = &mons[i];
		memset(edge, 0, sizeof edge);
		on_edge[0] = (m->headx == 0);
		on_edge[1] = (m->headx + m->headw == sw);
		on_edge[2] = (m->heady == 0);
		on_edge[3] = (m->heady + m->headh == sh);
		span_pos[0] = span_pos[1] = m->heady;
		span_len[0] = span_len[1] = m->headh;
		span_pos[2] = span_pos[3] = m->headx;
		span_len[2] = span_len[3] = m->headw;
		for (k = 0; k < ndocks; k++) {
			const int *s = docks[k].strut;
			for (e = 0; e < 4; e++) {
				int r = 4 + 2 * e;
				if (on_edge[e] && s[e] > 0 &&
				    (!docks[k].partial ||
				     rangeoverlap(span_pos[e], span_len[e], s[r], s[r + 1])))
					edge[e] = MAX(edge[e], s[e]);
			}
		}
		m->x = m->headx + edge[0];
		m->y = m->heady + edge[2];
		m->w = MAX(1, m->headw - edge[0] - edge[1]);
		m->h = MAX(1, m->headh - edge[2] - edge[3]);
	}
}

static void
updatestruts(Window w, int forget)
{
	int i;

	if (!dockupdate(w, forget))
		return;
	applystruts();
	publishworkarea();
	for (i = 0; i < nmons; i++) {
		ensurevisible(&mons[i]);
		arrange(&mons[i]);
	}
}

static int
docktype(Window w)
{
	if (hasatom(w, netatoms[NET_WM_WINDOW_TYPE],
	            netatoms[NET_WM_WINDOW_TYPE_DESKTOP]))
		return DesktopType;
	if (hasatom(w, netatoms[NET_WM_WINDOW_TYPE],
	            netatoms[NET_WM_WINDOW_TYPE_DOCK]))
		return DockType;
	return 0;
}

static DockWin *
dockwinfind(Window w)
{
	int i;

	for (i = 0; i < ndockwins; i++)
		if (dockwins[i].w == w)
			return &dockwins[i];
	return NULL;
}

static void
dockwindrop(Window w)
{
	int i;

	for (i = 0; i < ndockwins; i++)
		if (dockwins[i].w == w) {
			dockwins[i] = dockwins[--ndockwins];
			return;
		}
}

static void
mapdock(Window w, int type)
{
	XSelectInput(dpy, w, PropertyChangeMask);
	if (type == DockType && !dockwinfind(w) && ndockwins < NSTRUT) {
		dockwins[ndockwins].w = w;
		dockwins[ndockwins].hidden = 0;
		dockwins[ndockwins].pending = 0;
		ndockwins++;
	}
	XMapWindow(dpy, w);
	if (type == DesktopType)
		XLowerWindow(dpy, w);
	sync_docks();
}

static void
setupmons(void)
{
	int i, n = 0;
	XineramaScreenInfo *info = querymons(&n);

	n = info ? uniquemons(info, n) : 0;
	nmons = MIN(n, MAXMON);
	for (i = 0; i < nmons; i++)
		initmon(&mons[i], info[i].x_org, info[i].y_org,
		        info[i].width, info[i].height);
	if (info)
		XFree(info);
	if (!nmons) {
		initmon(&mons[0], 0, 0, DisplayWidth(dpy, screen),
		        DisplayHeight(dpy, screen));
		nmons = 1;
	}
	selmon = &mons[0];
	applystruts();
}

static void
wstail(Monitor *m)
{
	Workspace *ws;

	/* every monitor keeps an empty workspace at the tail */
	if (!m || m->nws < 1 || m->nws >= MAXWS)
		return;
	ws = &m->ws[m->nws - 1];
	if (ws->n || ws->floats)
		memset(&m->ws[m->nws++], 0, sizeof *ws);
}

static void
migratemon(Monitor *from, Monitor *to)
{
	Workspace *tw = &to->ws[to->curws], *ws;
	Column *nc;
	Client *c;
	int j;

	for (j = 0; j < from->nws; j++) {
		ws = &from->ws[j];
		while (ws->n) {
			nc = wsinscol(tw, tw->n);
			*nc = ws->col[0];
			for (c = nc->c; c; c = c->next)
				c->mon = to;
			wsdelcol(ws, 0);
		}
		while ((c = ws->floats)) {
			ws->floats = c->next;
			c->mon = to;
			floatattach(tw, c);
		}
		free(ws->col);
		memset(ws, 0, sizeof *ws);
		clearviews(ws);
	}
	wstail(to);
	from->curws = 0;
}

static int
matchhead(Monitor *m, XineramaScreenInfo *heads, int count, int pass, int *used)
{
	int i;

	for (i = 0; i < count; i++) {
		if (used[i])
			continue;
		if (pass == 0 && (m->headx != heads[i].x_org || m->heady != heads[i].y_org ||
		                  m->headw != heads[i].width || m->headh != heads[i].height))
			continue;
		if (pass == 1 && (m->headw != heads[i].width || m->headh != heads[i].height))
			continue;
		if (pass == 2 && (m->headx != heads[i].x_org || m->heady != heads[i].y_org))
			continue;
		used[i] = 1;
		return i;
	}
	return -1;
}

static int
sethead(Monitor *m, XineramaScreenInfo *h)
{
	int changed = m->headx != h->x_org || m->heady != h->y_org ||
	              m->headw != h->width || m->headh != h->height;

	m->headx = h->x_org;
	m->heady = h->y_org;
	m->headw = h->width;
	m->headh = h->height;
	return changed;
}

static void
resetmonitor(Monitor *m)
{
	int j, k;
	Client *c;

	for (j = 0; j < m->nws; j++) {
		Workspace *ws = &m->ws[j];
		for (c = ws->floats; c; c = c->next)
			c->mon = m;
		for (k = 0; k < ws->n; k++)
			for (c = ws->col[k].c; c; c = c->next)
				c->mon = m;
		clearviews(ws);
		ws->scroll = 0;
	}
	if (m->curws >= m->nws)
		m->curws = 0;
}

static int
recheckmons(void)
{
	int i, j, n = 0, pass, headcount, fallback = -1, changed = 0;
	int matched[MAXMON], used[MAXMON], oldselidx = 0, newselidx = -1;
	int newfallback = -1;
	Monitor kept[MAXMON];
	XineramaScreenInfo *heads = querymons(&n);

	n = heads ? uniquemons(heads, n) : 0;
	if (!heads || n <= 0) {
		if (heads) XFree(heads);
		return 0;
	}
	headcount = MIN(n, MAXMON);
	if (selmon >= mons && selmon < mons + nmons)
		oldselidx = (int)(selmon - mons);
	for (j = 0; j < nmons; j++) matched[j] = -1;
	for (i = 0; i < headcount; i++)  used[i] = 0;

	for (pass = 0; pass < 3; pass++)
		for (j = 0; j < nmons; j++)
			if (matched[j] < 0 && (i = matchhead(&mons[j], heads, headcount, pass, used)) >= 0)
				matched[j] = i;

	for (j = 0; j < nmons; j++) {
		if (matched[j] < 0)
			continue;
		if (fallback < 0)
			fallback = j;
		changed |= sethead(&mons[j], &heads[matched[j]]);
	}
	if (fallback < 0)
		fallback = 0;
	for (j = 0; j < nmons; j++)
		if (matched[j] < 0 && j != fallback) {
			migratemon(&mons[j], &mons[fallback]);
			changed = 1;
		}
	for (j = 0, i = 0; i < nmons; i++)
		if (matched[i] >= 0) {
			kept[j] = mons[i];
			if (i == oldselidx)
				newselidx = j;
			if (i == fallback)
				newfallback = j;
			j++;
		}
	if (j == 0) {
		kept[j] = mons[0];
		changed |= sethead(&kept[j], &heads[0]);
		used[0] = 1;
		changed = 1;
		if (oldselidx == 0)
			newselidx = 0;
		if (fallback == 0)
			newfallback = 0;
		j++;
	}
	memcpy(mons, kept, (size_t)j * sizeof kept[0]);
	nmons = j;

	for (i = 0; i < headcount; i++)
		if (!used[i] && nmons < MAXMON) {
			initmon(&mons[nmons++], heads[i].x_org, heads[i].y_org,
			        heads[i].width, heads[i].height);
			changed = 1;
		}
	XFree(heads);
	if (!changed)
		return 0;

	for (i = 0; i < nmons; i++)
		resetmonitor(&mons[i]);
	selmon = &mons[newselidx >= 0 ? newselidx : (newfallback >= 0 ? newfallback : 0)];
	applystruts();
	return 1;
}

static Monitor *
mondir(Monitor *m, int dx, int dy)
{
	Monitor *best = NULL;
	int i, e, bestedge = 0;

	for (i = 0; i < nmons; i++) {
		Monitor *o = &mons[i];
		if (o == m)
			continue;
		if (dx) {
			e = dx > 0 ? o->x - (m->x + m->w) : m->x - (o->x + o->w);
			if (e < 0 || o->y >= m->y + m->h || o->y + o->h <= m->y)
				continue;
		} else {
			e = dy > 0 ? o->y - (m->y + m->h) : m->y - (o->y + o->h);
			if (e < 0 || o->x >= m->x + m->w || o->x + o->w <= m->x)
				continue;
		}
		if (!best || e < bestedge) {
			best = o;
			bestedge = e;
		}
	}
	return best;
}

/* ---- focus, workspace switching & client lifecycle -------------------- */

static Client *
focused(Monitor *m)
{
	Workspace *ws;

	if (!m)
		return NULL;
	ws = &m->ws[m->curws];
	if (ws->layer && ws->ffocus)
		return ws->ffocus;
	return ws->n ? colat(&ws->col[ws->sel], ws->selwin) : ws->ffocus;
}

static void
applyfocus(Monitor *m)
{
	Client *c, *old = sel;

	if (!m)
		return;
	selmon = m;
	publishworkarea();
	c = focused(m);
	if (!c) {
		sel = NULL;
		if (old)
			setborder(old);
		XSetInputFocus(dpy, root, RevertToPointerRoot, CurrentTime);
		XDeleteProperty(dpy, root, netatoms[NET_ACTIVE_WINDOW]);
		return;
	}
	sel = c;
	if (old && old != c)
		setborder(old);
	if (c->urgent)
		seturgent(c, 0);
	if (!c->hidden) {
		if (c->takefocus && old != c)
			sendproto(c->win, wmatoms[WM_TAKE_FOCUS]);
		if (c->takeinput)
			XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
		XChangeProperty(dpy, root, netatoms[NET_ACTIVE_WINDOW], XA_WINDOW, 32,
		                PropModeReplace, (unsigned char *)&c->win, 1);
	}
	setborder(c);
	if (c->fullscreen || c->floating)
		XRaiseWindow(dpy, c->frame);
}

static void
setvisible(Client *c, int vis)
{
	if (vis == !c->hidden)
		return;
	if (vis) XMapWindow(dpy, c->frame);
	else     XUnmapWindow(dpy, c->frame);
	c->hidden = !vis;
}

static int
tiledfullscreen(Client *c)
{
	return c && c->fullscreen && !c->floating;
}

/* Hide dock/panel windows while a focused window is fullscreen. */
static void
sync_docks(void)
{
	int i, hide = 0;

	for (i = 0; i < nmons; i++) {
		if (tiledfullscreen(focused(&mons[i]))) {
			hide = 1;
			break;
		}
	}
	for (i = 0; i < ndockwins; i++) {
		DockWin *d = &dockwins[i];
		if (hide && !d->hidden) {
			d->hidden = 1;
			d->pending = 1;
			XUnmapWindow(dpy, d->w);
		} else if (!hide && d->hidden) {
			d->hidden = 0;
			XMapWindow(dpy, d->w);
		}
	}
}

static void
syncmap(Monitor *m)
{
	int i, j, hidefloats;
	Client *c, *f = focused(m);

	hidefloats = tiledfullscreen(f);
	for (i = 0; i < m->nws; i++) {
		int vis = (m->curws == i);
		Workspace *ws = &m->ws[i];
		for (j = 0; j < ws->n; j++)
			for (c = ws->col[j].c; c; c = c->next)
				setvisible(c, vis);
		for (c = ws->floats; c; c = c->next)
			setvisible(c, vis && !hidefloats);
	}
	sync_docks();
}

static void
rearrange(Monitor *m)
{
	ensurevisible(m);
	arrange(m);
	syncmap(m);
	raisefloats(m);
}

static void
refresh(Monitor *m)
{
	rearrange(m);
	applyfocus(m);
}

static void
relayout(Monitor *m)
{
	refresh(m);
	publishdesktops();
}

static void
wsprune(Monitor *m, int at)
{
	if (at < 0 || at >= m->nws - 1 || at == m->curws ||
	    m->ws[at].n || m->ws[at].floats)
		return;
	free(m->ws[at].col);
	memmove(&m->ws[at], &m->ws[at + 1],
	        (size_t)(m->nws - at - 1) * sizeof *m->ws);
	memset(&m->ws[--m->nws], 0, sizeof m->ws[0]);
	if (m->curws > at)
		m->curws--;
}

static void
switch_workspace(Monitor *m, int idx, int bottom)
{
	Workspace *ws;
	int old, n;

	if (!m || idx < 0)
		return;
	if (idx >= m->nws)
		idx = m->nws - 1;
	old = m->curws;
	clearviews(&m->ws[old]);
	clearviews(&m->ws[idx]);
	m->curws = idx;
	ws = &m->ws[idx];
	if (ws->sel >= ws->n)
		ws->sel = ws->n ? ws->n - 1 : 0;
	n = ws->n ? colcount(&ws->col[ws->sel]) : 0;
	if (ws->selwin >= n)
		ws->selwin = (bottom && n) ? n - 1 : 0;
	wstail(m);
	wsprune(m, old);
	relayout(m);
}

static void
focusclient(Client *c)
{
	Monitor *m;
	Workspace *ws;
	int wsi, ci = 0, wi = 0, fl = 0;

	if (!c || !(m = c->mon) || (wsi = wsfind(m, c, &ci, &wi, &fl)) < 0)
		return;
	ws = &m->ws[wsi];
	if (fl) {
		if (ws->layer != 1 || ws->ffocus != c)
			clearviews(ws);
		ws->ffocus = c;
		ws->layer = 1;
	} else {
		if (ws->layer != 0 || ws->sel != ci || ws->selwin != wi)
			clearviews(ws);
		ws->sel = ci;
		ws->selwin = wi;
		ws->layer = 0;
	}
	if (wsi != m->curws)
		switch_workspace(m, wsi, 0);
	else
		relayout(m);
}

static int
shouldfloat(Window w, Workspace *ws, int fullscreen)
{
	static const int types[] = {
		NET_WM_WINDOW_TYPE_DIALOG, NET_WM_WINDOW_TYPE_UTILITY
	};
	Window trans = None;
	XSizeHints h;
	long r;
	size_t i;

	if (fullscreen)
		return 0;
	if (XGetTransientForHint(dpy, w, &trans) && trans != None &&
	    (ws->n || ws->floats))
		return 1;
	for (i = 0; i < LEN(types); i++)
		if (hasatom(w, netatoms[NET_WM_WINDOW_TYPE], netatoms[types[i]]))
			return 1;
	if (!XGetWMNormalHints(dpy, w, &h, &r) || !(h.flags & PMaxSize) ||
	    h.max_width <= 0 || h.max_height <= 0)
		return 0;
	if (h.max_width < AUTOFLOAT_MAXW && h.max_height < AUTOFLOAT_MAXH)
		return 1;
	return (h.flags & PMinSize) && h.min_width == h.max_width &&
	       h.min_height == h.max_height;
}

static void
fullscreenwidth(Client *c, int on)
{
	Monitor *m = c->mon;
	Column *col;
	int colidx, wsidx, isfloat = 0;

	if (!m || (wsidx = wsfind(m, c, &colidx, NULL, &isfloat)) < 0 || isfloat)
		return;
	col = &m->ws[wsidx].col[colidx];
	if (on) {
		if (!col->maximized)
			c->fsmaximized = 1;
		setcolmax(col, 1);
	} else if (c->fsmaximized) {
		c->fsmaximized = 0;
		setcolmax(col, 0);
	}
}

static void
filllockmods(unsigned int mods[4])
{
	mods[0] = 0;
	mods[1] = LockMask;
	mods[2] = numlockmask;
	mods[3] = numlockmask | LockMask;
}

static void
grabclientbuttons(Window w)
{
	/* dwm semantics: any button focuses (wheel included); replay press. */
	static const unsigned int btns[] = {
		Button1, Button2, Button3, Button4, Button5
	};
	unsigned int mods[4];
	size_t i, j;

	filllockmods(mods);
	for (i = 0; i < LEN(mods); i++)
		for (j = 0; j < LEN(btns); j++)
			XGrabButton(dpy, btns[j], mods[i], w, False,
			            ButtonPressMask | ButtonReleaseMask,
			            GrabModeSync, GrabModeAsync, None, None);
}

static void
applytiledrules(Column *col, Client *c, const ResolvedRules *rr)
{
	c->heightweight = 1.0;
	if (rr->default_win_height.kind == SizeFixed)
		c->fixedh = MAX(1, roundi(rr->default_win_height.value));
	else if (rr->default_win_height.kind == SizeProportion)
		c->heightweight = rr->default_win_height.value > 0 ?
		                  rr->default_win_height.value : 1.0;
	else if (rr->default_win_height.kind == SizeAuto)
		c->fixedh = 0;

	if (rr->default_col_width.kind == SizeFixed) {
		col->fixedw = MAX(1, roundi(rr->default_col_width.value));
	} else if (rr->default_col_width.kind == SizeProportion) {
		col->fixedw = 0;
		col->prop = rr->default_col_width.value > 0 ?
		            rr->default_col_width.value : COLW_PROP;
	} else if (rr->default_col_width.kind == SizeAuto) {
		col->fixedw = 0;
		col->prop = COLW_PROP;
	}
	if (rr->open_maximized == RuleOn)
		setcolmax(col, 1);
}

static int
rulesizedim(RuleSize s, int area, int fallback)
{
	if (s.kind == SizeFixed)
		return MAX(1, roundi(s.value));
	if (s.kind == SizeProportion)
		return MAX(1, roundi(area * s.value));
	return fallback;
}

static void
manage(Window w, XWindowAttributes *attrs)
{
	Monitor *m = selmon ? selmon : &mons[0];
	Workspace *ws;
	Column *col;
	ResolvedRules rr;
	XSetWindowAttributes frameattr = { .background_pixmap = None,
		.event_mask = SubstructureRedirectMask | SubstructureNotifyMask };
	/* The border is part of the client window itself, so the frame adds no
	 * extents beyond it; tools like slop add border_width and extents separately. */
	long extents[4] = { 0, 0, 0, 0 }, wmstate[2] = { 1, None };
	Client *c, **tail;
	int wsi, focus, wasactive, isfloat, at, oldsel, oldwin, oldlayer;

	if (!(c = calloc(1, sizeof *c)))
		die("out of memory");
	c->win = w;
	c->mon = m;
	c->desktop = -1;
	c->hidden = 1;
	c->cx = c->cy = c->cw = c->ch = c->bw = -1;
	for (tail = &clients; *tail; tail = &(*tail)->allnext)
		;
	*tail = c;

	/* reparent into a borderless frame to clip overflow at monitor seams */
	c->frame = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, CopyFromParent, InputOutput,
	                         CopyFromParent, CWBackPixmap | CWEventMask, &frameattr);
	XReparentWindow(dpy, w, c->frame, 0, 0);
	XMapWindow(dpy, w);
	grabclientbuttons(w);

	XSelectInput(dpy, w, PropertyChangeMask);
	c->takefocus = hasatom(w, wmatoms[WM_PROTOCOLS], wmatoms[WM_TAKE_FOCUS]);
	readinputhint(c);
	resolveclientrules(w, &rr);
	c->has_float_pos = rr.has_float_pos;
	c->float_rel = rr.float_rel;
	c->float_x = rr.float_x;
	c->float_y = rr.float_y;
	readhints(c);
	c->fullscreen = hasatom(w, netatoms[NET_WM_STATE],
	                        netatoms[NET_WM_STATE_FULLSCREEN]);
	if (rr.open_fullscreen != RuleUnset)
		c->fullscreen = (rr.open_fullscreen == RuleOn);
	publishfs(c);

	/* pick target monitor/workspace from the rules */
	if (rr.open_monitor >= 1 && rr.open_monitor <= nmons)
		m = &mons[rr.open_monitor - 1];
	wsi = (rr.open_workspace >= 1 && rr.open_workspace <= m->nws)
		? rr.open_workspace - 1 : m->curws;
	ws = &m->ws[wsi];
	c->mon = m;
	wasactive = (m == selmon && wsi == m->curws);
	focus = rr.open_focused == RuleOn ||
	        (rr.open_focused == RuleUnset && wasactive);
	isfloat = rr.open_floating != RuleUnset
		? (rr.open_floating == RuleOn) : shouldfloat(w, ws, c->fullscreen);

	if (isfloat) {
		floatattach_ex(ws, c, focus);
		c->heightweight = 1.0;
		c->fw = rulesizedim(rr.default_col_width, m->w, border_outset(attrs->width, BORDER));
		c->fh = rulesizedim(rr.default_win_height, m->h, border_outset(attrs->height, BORDER));
		placefloatinit(c, m);
	} else {
		at = ws->n ? CLAMP(ws->sel + 1, 0, ws->n) : 0;
		oldsel = ws->sel;
		oldwin = ws->selwin;
		oldlayer = ws->layer;
		if (focus) {
			if (ws->n && !ws->layer)
				saveview(&ws->temp, c, ws->scroll, ws->selwin);
			else
				clearview(&ws->temp);
		}
		col = colinsert(ws, c, at, 0);
		if (focus) {
			ws->sel = CLAMP(at, 0, ws->n - 1);
			ws->selwin = 0;
			ws->layer = 0;
		} else {
			ws->sel = oldsel;
			ws->selwin = oldwin;
			ws->layer = oldlayer;
		}
		applytiledrules(col, c, &rr);
	}
	if (c->fullscreen)
		fullscreenwidth(c, 1);

	setborder(c);
	XChangeProperty(dpy, w, netatoms[NET_FRAME_EXTENTS], XA_CARDINAL, 32,
	                PropModeReplace, (unsigned char *)extents, 4);
	XChangeProperty(dpy, w, wmatoms[WM_STATE], wmatoms[WM_STATE], 32,
	                PropModeReplace, (unsigned char *)wmstate, 2);
	wstail(m);
	if (wasactive || rr.open_focused == RuleOn) {
		if (selmon && selmon != m)
			clearviews(&selmon->ws[selmon->curws]);
		if (wsi != m->curws)
			switch_workspace(m, wsi, 0);
		else
			relayout(m);
	} else {
		rearrange(m);
		publishdesktops();
	}
	publishclients();
}

static void
unmanage(Client *c, int destroyed)
{
	Monitor *m = c->mon;
	Workspace *ws;
	Client **link;
	int wsidx, colidx = 0, winidx = 0, isfloat = 0, wassel = (c == sel);

	if (!m)
		return;
	if (mouse.client == c) {
		mouse.active = 0;
		mouse.client = NULL;
	}
	for (link = &clients; *link && *link != c; link = &(*link)->allnext)
		;
	if (*link)
		*link = c->allnext;
	if (wassel)
		sel = NULL;

	if (!destroyed) {
		long wmstate[2] = { 0, None };
		XSelectInput(dpy, c->win, NoEventMask);
		XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
		XSetWindowBorderWidth(dpy, c->win, 0);
		XReparentWindow(dpy, c->win, root, c->cx, c->cy);
		XChangeProperty(dpy, c->win, wmatoms[WM_STATE], wmatoms[WM_STATE], 32,
		                PropModeReplace, (unsigned char *)wmstate, 2);
		XDeleteProperty(dpy, c->win, netatoms[NET_WM_DESKTOP]);
	}
	XDestroyWindow(dpy, c->frame);
	if (dockupdate(c->win, 1))
		applystruts();

	if ((wsidx = wsfind(m, c, &colidx, &winidx, &isfloat)) >= 0) {
		ws = &m->ws[wsidx];
		if (isfloat) {
			if (ws->temp.win == c)
				clearview(&ws->temp);
			floatdetach(ws, c);
		} else {
			int restoretemp = ws->temp.valid && ws->temp.win == c &&
			                  wassel && colidx == ws->sel &&
			                  colcount(&ws->col[colidx]) == 1;
			int tempselwin = ws->temp.selwin, tempscroll = ws->temp.scroll;
			if (ws->focus.win == c)
				ws->focus.win = NULL;
			if (ws->view.win == c)
				clearview(&ws->view);
			if (!restoretemp && (ws->temp.win == c || colidx < ws->sel))
				clearview(&ws->temp);
			wsunlink(ws, colidx, c);
			if (restoretemp) {
				clearview(&ws->temp);
				if (colidx > 0 && ws->n) {
					ws->sel = colidx - 1;
					ws->selwin = CLAMP(tempselwin, 0,
					    MAX(0, colcount(&ws->col[ws->sel]) - 1));
				}
				ws->layer = 0;
				ws->scroll = tempscroll;
				syncfocuspos(ws, m);
			}
		}
	}
	free(c);
	if (shutting_down)
		return;
	publishclients();
	if (m == selmon || wassel)
		relayout(m);
	else
		rearrange(m);
}

static void
savefsview(Client *c, Monitor *m)
{
	Workspace *ws;
	int wsidx, ci = 0, isfloat = 0;

	if (!m || (wsidx = wsfind(m, c, &ci, NULL, &isfloat)) < 0 ||
	    wsidx != m->curws || c != focused(m))
		return;
	ws = &m->ws[wsidx];
	if (!isfloat && ws->col[ci].maximized)
		return;
	saveview(&ws->view, c, ws->scroll, 0);
}

static void
restorefsview(Client *c, Monitor *m)
{
	Workspace *ws;
	int wsidx, scroll;

	if (!m || (wsidx = wsfind(m, c, NULL, NULL, NULL)) < 0)
		return;
	ws = &m->ws[wsidx];
	if (!ws->view.valid)
		return;
	scroll = ws->view.scroll;
	clearview(&ws->view);
	if (wsidx != m->curws)
		return;
	ws->scroll = scroll;
	syncfocuspos(ws, m);
}

static void fsexpel(Client *c, Monitor *m);
static void fsrestore(Client *c, Monitor *m);

static void
clearfs(Client *c, int restore_col)
{
	Monitor *m = c->mon;
	int wasnormal = c->fsmaximized;

	fullscreenwidth(c, 0);
	if (restore_col && c->fsexpelled)
		fsrestore(c, m);
	c->fullscreen = c->fswasfloat = c->fsexpelled = 0;
	c->fsanchorwin = None;
	publishfs(c);
	if (wasnormal)
		restorefsview(c, m);
}

static void
setfloatstate(Client *c, int do_refresh)
{
	Monitor *m = c->mon;
	Workspace *ws;
	int wsidx, colidx = 0, winidx = 0, isfloat = 0;

	if (!m || (wsidx = wsfind(m, c, &colidx, &winidx, &isfloat)) < 0)
		return;
	ws = &m->ws[wsidx];
	if (!isfloat) {
		if (c->fullscreen)
			clearfs(c, 0);
		wsunlink(ws, colidx, c);
		floatattach(ws, c);
	} else {
		floatdetach(ws, c);
		c->floating = 0;
		if (ws->n)
			saveview(&ws->temp, c, ws->scroll, ws->selwin);
		else
			clearview(&ws->temp);
		coladd(ws, c, ws->n ? ws->sel + 1 : 0);
	}
	if (do_refresh)
		refresh(m);
}

static void
togglefloating(Client *c)
{
	setfloatstate(c, 1);
}

/* niri keeps multi-tile fullscreen only in tabbed mode: give such a window its own column */
static void
fsexpel(Client *c, Monitor *m)
{
	Workspace *ws;
	Column *col;
	Client *sibling;
	int wsidx, colidx = 0, winidx = 0, isfloat = 0;

	if ((wsidx = wsfind(m, c, &colidx, &winidx, &isfloat)) < 0 || isfloat)
		return;
	ws = &m->ws[wsidx];
	col = &ws->col[colidx];
	if (colcount(col) < 2)
		return;
	c->fsfromcol = colidx;
	c->fsfromwin = winidx;
	c->fsexpelled = 1;
	sibling = col->c == c ? c->next : col->c;
	c->fsanchorwin = sibling ? sibling->win : None;
	colunlink(col, c);
	coladd(ws, c, ws->n);
	if (ws->focus.win == c)
		setfocusanchor(ws, NULL, -1, 0);
}

/* put the window back into the column it came from when it stops being fullscreen */
static void
fsrestore(Client *c, Monitor *m)
{
	Workspace *ws;
	Column *col;
	Client *anchorclient;
	int anchorws, floorws, colidx = 0, winidx = 0, isfloat = 0;
	int anchorcol = 0, anchorfloat = 0;
	Window anchorwin = c->fsanchorwin;

	c->fsexpelled = 0;
	c->fsanchorwin = None;
	if ((floorws = wsfind(m, c, &colidx, &winidx, &isfloat)) < 0 || isfloat)
		return;
	ws = &m->ws[floorws];
	col = &ws->col[colidx];
	colunlink(col, c);
	if (!col->c) {
		wsdelcol(ws, colidx);
		if (c->fsfromcol > colidx)
			c->fsfromcol--;
	}
	if (anchorwin && (anchorclient = wintoclient(anchorwin))) {
		anchorws = wsfind(m, anchorclient, &anchorcol, NULL, &anchorfloat);
		if (anchorws == floorws && !anchorfloat)
			c->fsfromcol = anchorcol;
	}
	if (!ws->n) {
		colinsert(ws, c, 0, 0);
		ws->sel = ws->selwin = 0;
		return;
	}
	c->fsfromcol = CLAMP(c->fsfromcol, 0, ws->n - 1);
	col = &ws->col[c->fsfromcol];
	c->fsfromwin = CLAMP(c->fsfromwin, 0, colcount(col));
	collink(col, c, c->fsfromwin);
	ws->sel = c->fsfromcol;
	ws->selwin = c->fsfromwin;
}

static void
setfullscreen(Client *c, int on)
{
	Monitor *m = c->mon;

	if (!m || on == c->fullscreen)
		return;
	if (on) {
		savefsview(c, m);
		if (c->floating) {
			c->fswasfloat = 1;
			setfloatstate(c, 0);
		}
		fsexpel(c, m);
		fullscreenwidth(c, 1);
		c->fullscreen = 1;
		publishfs(c);
		refresh(m);
	} else if (c->fswasfloat) {
		clearfs(c, 0);
		setfloatstate(c, 1);
	} else {
		clearfs(c, 1);
		refresh(m);
	}
}

/* ---- height calculation & actions ------------------------------------ */

static void
autosonly(Column *col)
{
	Client *x;

	/* Only the ratios of the weights matter, so use the current outer heights. */
	for (x = col->c; x; x = x->next) {
		x->heightweight = MAX(1, border_outset(x->ch, BORDER));
		x->fixedh = 0;
	}
}

static void
setwinheight(Monitor *m, Column *col, Client *c, int h)
{
	Client *x;
	int n = colcount(col);
	int avail = viewheight(m) - (MAX(1, n) - 1) * GAP, others = 0;

	for (x = col->c; x; x = x->next)
		if (x != c)
			others += x->fixedh ? x->fixedh : clientminh(x);
	if (!c->fixedh)
		autosonly(col);
	c->fixedh = MAX(MINWIN, MIN(h, avail - others));
}

static int
focusfloat(int dx, int dy)
{
	Monitor *m = selmon;
	Workspace *ws;
	Client *f, *best = NULL;
	long along, across, score, best_score = 0;
	int curx, cury;

	if (!m || !(ws = &m->ws[m->curws])->layer || !ws->ffocus)
		return 0;
	curx = ws->ffocus->fx + ws->ffocus->fw / 2;
	cury = ws->ffocus->fy + ws->ffocus->fh / 2;
	for (f = ws->floats; f; f = f->next) {
		int midx = f->fx + f->fw / 2, midy = f->fy + f->fh / 2;
		if (f == ws->ffocus)
			continue;
		along = dx ? (long)(midx - curx) * dx : (long)(midy - cury) * dy;
		if (along <= 0)
			continue;
		across = labs(dx ? (long)midy - cury : (long)midx - curx);
		score = along + 2 * across;
		if (!best || score < best_score) {
			best = f;
			best_score = score;
		}
	}
	if (!best)
		return 0;
	ws->ffocus = best;
	clearviews(ws);
	applyfocus(m);
	return 1;
}

/* move the focused tiled column; a floating window is a window, not a column */
static int
transfer_col(Workspace *srcws, Monitor *dstmon, Workspace *dstws)
{
	Column col, *dstcol;
	Client *c;
	int selwin;

	if (!srcws->n || (srcws->layer && srcws->ffocus))
		return 0;
	col = srcws->col[srcws->sel];
	selwin = srcws->selwin;
	wsdelcol(srcws, srcws->sel);
	dstcol = wsinscol(dstws, dstws->n);
	*dstcol = col;
	for (c = dstcol->c; c; c = c->next) {
		c->mon = dstmon;
		if (c->fsexpelled) {
			c->fsexpelled = 0;
			c->fsanchorwin = None;
		}
	}
	dstws->sel = dstws->n - 1;
	dstws->selwin = CLAMP(selwin, 0, MAX(0, colcount(&dstws->col[dstws->sel]) - 1));
	dstws->layer = 0;
	return 1;
}

/* move the focused window (a floating window counts as a window) */
static int
transfer_win(Workspace *srcws, Monitor *dstmon, Workspace *dstws)
{
	Column *col;
	Client *c;

	if (srcws->ffocus && (srcws->layer || !srcws->n)) {
		c = srcws->ffocus;
		floatdetach(srcws, c);
		if (c->mon && c->mon != dstmon) {
			c->fx += dstmon->x - c->mon->x;
			c->fy += dstmon->y - c->mon->y;
		}
		c->mon = dstmon;
		floatattach(dstws, c);
		return 1;
	}
	if (!srcws->n)
		return 0;
	col = &srcws->col[srcws->sel];
	if (!(c = colat(col, srcws->selwin)))
		return 0;
	if (c->fullscreen)
		return transfer_col(srcws, dstmon, dstws);
	wsunlink(srcws, srcws->sel, c);
	c->mon = dstmon;
	coladd(dstws, c, dstws->n);
	return 1;
}

static void
move_to_mon(int dx, int dy, int window)
{
	Monitor *m = selmon, *target;
	Workspace *srcws, *dstws;
	int moved;

	if (!m || !(target = mondir(m, dx, dy)) || target == m)
		return;
	srcws = &m->ws[m->curws];
	dstws = &target->ws[target->curws];
	moved = window ? transfer_win(srcws, target, dstws)
	               : transfer_col(srcws, target, dstws);
	if (!moved)
		return;
	wstail(target);
	relayout(m);
	relayout(target);
}

static void
move_to_ws(int target, int window)
{
	Monitor *m = selmon;
	Workspace *srcws, *dstws;
	int old, moved;

	if (!m || target < 0 || target >= MAXWS)
		return;
	target = MIN(target, m->nws - 1);
	old = m->curws;
	if (target == old)
		return;
	srcws = &m->ws[old];
	dstws = &m->ws[target];
	moved = window ? transfer_win(srcws, m, dstws)
	               : transfer_col(srcws, m, dstws);
	if (!moved)
		return;
	switch_workspace(m, target, window ? 0 : (target < old && !dstws->layer));
}

static void
closewin(Window w)
{
	if (hasatom(w, wmatoms[WM_PROTOCOLS], wmatoms[WM_DELETE_WINDOW]))
		sendproto(w, wmatoms[WM_DELETE_WINDOW]);
	else
		XKillClient(dpy, w);
}

static void
spawn(const Arg *a)
{
	if (a->v && a->v[0])
		spawn_program(a->v);
}

static void
killclient(const Arg *a)
{
	if (sel)
		closewin(sel->win);
}

static void
quit(const Arg *a)
{
	running = 0;
}

static void
switchws(const Arg *a)
{
	switch_workspace(selmon, a->i, 0);
}

static void
movecoltows(const Arg *a)
{
	move_to_ws(a->i, 0);
}

static void
stepcoltows(const Arg *a)
{
	if (selmon)
		move_to_ws(selmon->curws + a->i, 0);
}

static void
movewintows(const Arg *a)
{
	move_to_ws(a->i, 1);
}

static void
stepwintows(const Arg *a)
{
	if (selmon)
		move_to_ws(selmon->curws + a->i, 1);
}

static void
focusmon(const Arg *a)
{
	Monitor *t = selmon ? mondir(selmon, a->d.x, a->d.y) : NULL;

	if (t) {
		if (selmon && selmon != t)
			clearviews(&selmon->ws[selmon->curws]);
		clearviews(&t->ws[t->curws]);
		relayout(t);
	}
}

static void
sendcolmon(const Arg *a)
{
	move_to_mon(a->d.x, a->d.y, 0);
}

static void
sendwinmon(const Arg *a)
{
	move_to_mon(a->d.x, a->d.y, 1);
}

static void
togglefloat(const Arg *a)
{
	if (sel)
		togglefloating(sel);
}

static void
togglefs(const Arg *a)
{
	if (sel)
		setfullscreen(sel, !sel->fullscreen);
}

static void
focuscol(const Arg *a)
{
	Monitor *m = selmon, *t;
	Workspace *ws;
	int dir = a->i;

	if (!m)
		return;
	ws = &m->ws[m->curws];
	if (ws->layer && ws->ffocus) {
		if (focusfloat(dir, 0))
			return;
	} else if (ws->n && ws->sel + dir >= 0 && ws->sel + dir < ws->n) {
		ws->layer = 0;
		ws->sel += dir;
		ws->selwin = 0;
		clearviews(ws);
		refresh(m);
		return;
	}
	if (CROSS_EDGE && (t = mondir(m, dir, 0))) {
		clearviews(ws);
		clearviews(&t->ws[t->curws]);
		relayout(t);
	}
}

static void
focuswin(const Arg *a)
{
	Monitor *m = selmon;
	Workspace *ws;
	int dir = a->i, n;

	if (!m)
		return;
	ws = &m->ws[m->curws];
	if (ws->layer && ws->ffocus) {
		focusfloat(0, dir);
		return;
	}
	n = ws->n ? colcount(&ws->col[ws->sel]) : 0;
	if (ws->n && ws->selwin + dir >= 0 && ws->selwin + dir < n) {
		if (sel && sel->fullscreen)
			return;
		ws->selwin += dir;
		ws->layer = 0;
		clearviews(ws);
		arrange(m);
		applyfocus(m);
		return;
	}
	if (CROSS_EDGE && m->curws + dir >= 0 && m->curws + dir < m->nws)
		switch_workspace(m, m->curws + dir, dir < 0);
}

static void
movecol(const Arg *a)
{
	Monitor *m = selmon;
	Workspace *ws;
	Column tmp;
	int dir = a->i;

	if (!m)
		return;
	if (sel && sel->floating) {
		sel->fx += dir * MOVE_STEP;
		arrange(m);
		return;
	}
	ws = &m->ws[m->curws];
	if (!ws->n)
		return;
	if (ws->sel + dir < 0 || ws->sel + dir >= ws->n) {
		if (CROSS_EDGE)
			move_to_mon(dir, 0, 0);
		return;
	}
	tmp = ws->col[ws->sel];
	ws->col[ws->sel] = ws->col[ws->sel + dir];
	ws->col[ws->sel + dir] = tmp;
	ws->sel += dir;
	clearviews(ws);
	refresh(m);
}

static void
movewin(const Arg *a)
{
	Monitor *m = selmon;
	Workspace *ws;
	Column *col;
	Client *c;
	int dir = a->i, target;

	if (!m)
		return;
	if (sel && sel->floating) {
		sel->fy += dir * MOVE_STEP;
		arrange(sel->mon);
		return;
	}
	ws = &m->ws[m->curws];
	if (!ws->n || !(c = colat((col = &ws->col[ws->sel]), ws->selwin)))
		return;
	if (ws->selwin + dir >= 0 && ws->selwin + dir < colcount(col)) {
		if (c->fullscreen)
			return;
		colunlink(col, c);
		collink(col, c, ws->selwin + dir);
		ws->selwin += dir;
		clearviews(ws);
		arrange(m);
		applyfocus(m);
		return;
	}
	if (!CROSS_EDGE || (target = m->curws + dir) < 0 || target >= m->nws)
		return;
	move_to_ws(target, 1);
}

static void
focusws(const Arg *a)
{
	Monitor *m = selmon;

	if (m && m->curws + a->i >= 0 && m->curws + a->i < m->nws)
		switch_workspace(m, m->curws + a->i, a->i < 0);
}

static void
consume_or_expel_window(const Arg *a)
{
	Monitor *m = selmon;
	Workspace *ws;
	Column *col;
	Client *c, *x;
	int dir = a->i, ci, dst, restoreprev = 0, prevscroll = 0;

	if (!m)
		return;
	ws = &m->ws[m->curws];
	if ((ws->layer && ws->ffocus) || !ws->n)
		return;
	ws->layer = 0;
	ci = ws->sel;
	col = &ws->col[ci];
	if (!(c = colat(col, ws->selwin)) || c->fullscreen)
		return;
	if (colcount(col) > 1) {
		/* multi-window column: expel the focused window into its own column */
		double prop = col->prop;
		dst = dir < 0 ? ci : ci + 1;
		clearviews(ws);
		if (dir > 0)
			saveview(&ws->temp, c, ws->scroll, ws->selwin);
		colrem(col, c);
		c->fixedh = 0;
		c->heightweight = 1.0;
		colinsert(ws, c, dst, prop);
		ws->sel = dst;
		ws->selwin = 0;
	} else {
		/* lone window: consume it at the bottom of the adjacent column */
		dst = ci + dir;
		if (dst < 0 || dst >= ws->n)
			return;
		for (x = ws->col[dst].c; x; x = x->next)
			if (x->fullscreen)
				return;
		/* niri restores the previous column's view when the new right-hand
		 * column (just opened) is consumed back to the left. */
		if (dir < 0 && ci > 0 && ws->temp.valid && ws->temp.win == c) {
			restoreprev = 1;
			prevscroll = ws->temp.scroll;
		}
		clearviews(ws);
		colrem(col, c);
		c->fixedh = 0;
		c->heightweight = 1.0;
		collink(&ws->col[dst], c, colcount(&ws->col[dst]));
		wsdelcol(ws, ci);
		ws->sel = dir < 0 ? ci - 1 : ci;
		ws->selwin = colcount(&ws->col[ws->sel]) - 1;
	}
	if (restoreprev)
		ws->scroll = prevscroll;
	refresh(m);
}

static void
resize(const Arg *a)
{
	Monitor *m = selmon;
	Workspace *ws;
	Column *col;
	Client *c;
	int dw = a->d.x, dh = a->d.y;

	if (!m || !(c = sel))
		return;
	if (c->floating) {
		c->fw += dw * (int)(m->w * RESIZE_PROP);
		c->fh += dh * (int)(m->h * RESIZE_PROP);
		fitfloathints(c);
		arrange(m);
		return;
	}
	ws = &m->ws[m->curws];
	if (!ws->n)
		return;
	col = &ws->col[ws->sel];
	if (dw) {
		/* snap shares to the RESIZE_PROP grid so 50% remains reachable */
		double full = (double)colfull(m);
		double cur = col->fixedw > 0
			? ((double)colwidth(ws, ws->sel, m) + GAP) / full : col->prop;
		double minprop = ((double)MINCOLW + GAP) / full;
		col->fixedw = 0;
		col->savedfixed = 0;
		col->maximized = 0;
		col->prop = CLAMP(
			(double)roundi((cur + dw * RESIZE_PROP) / RESIZE_PROP) * RESIZE_PROP,
			minprop, 1.0);
	}
	if (dh) {
		int avail = viewheight(m);
		int cur = c->fixedh ? c->fixedh : border_outset(c->ch, BORDER);
		if (avail > 0)
			setwinheight(m, col, c,
			             roundi(avail * ((double)cur / avail + dh * RESIZE_PROP)));
	}
	refresh(m);
}

static void
togglelayer(const Arg *a)
{
	Workspace *ws;

	if (!selmon || !(ws = &selmon->ws[selmon->curws])->ffocus)
		return;
	ws->layer = !ws->layer;
	clearviews(ws);
	syncmap(selmon);
	applyfocus(selmon);
	raisefloats(selmon);
}

static void
togglemax(const Arg *a)
{
	Monitor *m = selmon;
	Workspace *ws;
	Column *col;

	if (!m || !(ws = &m->ws[m->curws])->n || (ws->layer && ws->ffocus) ||
	    !sel || sel->fullscreen)
		return;
	col = &ws->col[ws->sel];
	if (!col->maximized) {
		savefsview(sel, m);
		setcolmax(col, 1);
	} else {
		setcolmax(col, 0);
		restorefsview(sel, m);
	}
	refresh(m);
}

static void
centercol(const Arg *a)
{
	Monitor *m = selmon;
	Workspace *ws;
	Client *c;

	if (!m)
		return;
	ws = &m->ws[m->curws];
	if (ws->layer && (c = ws->ffocus)) {
		centerfloat(c, m);
		arrange(m);
		return;
	}
	if (!ws->n)
		return;
	ws->scroll = colx(ws, ws->sel, m) +
	             (colwidth(ws, ws->sel, m) - viewwidth(m)) / 2;
	refresh(m);
}

/* ---- mouse drag, input & X event handlers ----------------------------- */

static int
edgeat(int pos, int start, int len)
{
	return (pos - start < len / 3) ? -1 : (pos - start > len - len / 3) ? 1 : 0;
}

static void
dragstart(Client *c, XButtonEvent *e)
{
	XWindowAttributes frameattr;
	Monitor *m = c->mon;
	Workspace *ws = NULL;
	Column *col = NULL;
	Client *prev;

	if (!m)
		return;
	if (e->button == MOUSE_FLOAT) {
		focusclient(c);
		togglefloating(c);
		return;
	}
	if (mouse.active)
		return;
	mouse.moving = (e->button == MOUSE_MOVE);
	if (mouse.moving && !c->floating)
		return;
	if (c != sel) {
		if (!mouse.moving)
			return;
		focusclient(c);
	}
	if (!XGetWindowAttributes(dpy, c->frame, &frameattr))
		return;
	if (!c->floating) {
		ws = &m->ws[m->curws];
		if (c->fullscreen || !ws->n)
			return;
		col = &ws->col[ws->sel];
	}
	mouse.client = c;
	mouse.startx = e->x_root;
	mouse.starty = e->y_root;
	mouse.edgedx = edgeat(e->x_root, frameattr.x, frameattr.width);
	mouse.edgedy = edgeat(e->y_root, frameattr.y, frameattr.height);
	if (!mouse.moving && !mouse.edgedx && !mouse.edgedy)
		mouse.edgedx = mouse.edgedy = 1;

	if (c->floating) {
		mouse.floatx = c->fx;
		mouse.floaty = c->fy;
		mouse.floatw = c->fw;
		mouse.floath = c->fh;
	} else {
		mouse.colw = colwidth(ws, ws->sel, m);
		if (!c->fixedh) {
			autosonly(col);
			c->fixedh = border_outset(c->ch, BORDER);
		}
		mouse.winh = c->fixedh;
		if (mouse.edgedy < 0) {
			for (prev = col->c; prev && prev->next != c; prev = prev->next)
				;
			if (!prev)
				mouse.edgedy = 0;
		}
	}
	mouse.active = 1;
}

static void
dragupdate(int rx, int ry)
{
	Monitor *m;
	int dx, dy;

	if (!mouse.active)
		return;
	m = mouse.client->mon;
	dx = rx - mouse.startx;
	dy = ry - mouse.starty;

	if (mouse.moving) {
		if (!mouse.client->floating) {
			mouse.active = 0;
			return;
		}
		mouse.client->fx = mouse.floatx + dx;
		mouse.client->fy = mouse.floaty + dy;
	} else if (mouse.client->floating) {
		mouse.client->fw = mouse.floatw + mouse.edgedx * dx;
		mouse.client->fh = mouse.floath + mouse.edgedy * dy;
		fitfloathints(mouse.client);
		if (mouse.edgedx < 0) mouse.client->fx = mouse.floatx + mouse.floatw - mouse.client->fw;
		if (mouse.edgedy < 0) mouse.client->fy = mouse.floaty + mouse.floath - mouse.client->fh;
	} else {
		Workspace *ws;
		Column *col;
		int wsidx, colidx = 0, isfloat = 0;

		wsidx = wsfind(m, mouse.client, &colidx, NULL, &isfloat);
		if (wsidx < 0 || wsidx != m->curws || isfloat ||
		    colidx >= m->ws[wsidx].n) {
			mouse.active = 0;
			return;
		}
		ws = &m->ws[wsidx];
		col = &ws->col[colidx];
		if (mouse.edgedx) {
			int oldw = colwidth(ws, colidx, m), neww;
			setcolwidth(col, m, mouse.colw + mouse.edgedx * dx);
			neww = colwidth(ws, colidx, m);
			if (mouse.edgedx < 0)
				ws->scroll += neww - oldw;
			col->maximized = 0;
		}
		if (mouse.edgedy)
			setwinheight(m, col, mouse.client, mouse.winh + mouse.edgedy * dy);
	}
	m->ws[m->curws].focus.x = -1;
	if (!mouse.moving)
		ensurevisible(m);
	arrange(m);
}

static void
mouseevent(XEvent *e)
{
	Client *c;

	switch (e->type) {
	case ButtonPress:
		c = wintoclient(e->xbutton.window);
		if (!c)
			c = wintoclient(e->xbutton.subwindow);
		if (!c)
			break;
		lastinput = e->xbutton.time;
		if (CLEANMASK(e->xbutton.state) & MODKEY)
			dragstart(c, &e->xbutton);
		else
			focusclient(c);
		if (e->xbutton.window != root) {
			XAllowEvents(dpy, ReplayPointer, CurrentTime);
			XSync(dpy, False);
		}
		break;
	case MotionNotify:
		if (mouse.active)
			dragupdate(e->xmotion.x_root, e->xmotion.y_root);
		break;
	case ButtonRelease:
		if (mouse.active && (e->xbutton.button == MOUSE_RESIZE ||
		              e->xbutton.button == MOUSE_MOVE)) {
			mouse.active = 0;
			mouse.client = NULL;
		}
		if (e->xbutton.window != root) {
			XAllowEvents(dpy, ReplayPointer, CurrentTime);
			XSync(dpy, False);
		}
		break;
	}
}

static void
grabbinds(void)
{
	unsigned int mods[4];
	size_t i, j;
	KeyCode code;

	filllockmods(mods);

	XUngrabKey(dpy, AnyKey, AnyModifier, root);
	for (i = 0; i < LEN(keys); i++)
		if ((code = XKeysymToKeycode(dpy, keys[i].ks)))
			for (j = 0; j < LEN(mods); j++)
				XGrabKey(dpy, code, keys[i].mod | mods[j], root, True,
				         GrabModeAsync, GrabModeAsync);
	for (j = 0; j < LEN(mods); j++) {
		if (MOUSE_FLOAT)
			XGrabButton(dpy, MOUSE_FLOAT, MODKEY | mods[j], root, True,
			            ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None);
		if (MOUSE_MOVE)
			XGrabButton(dpy, MOUSE_MOVE, MODKEY | mods[j], root, True,
			            PointerMotionMask | ButtonReleaseMask,
			            GrabModeAsync, GrabModeAsync, None, move_cursor);
		if (MOUSE_RESIZE)
			XGrabButton(dpy, MOUSE_RESIZE, MODKEY | mods[j], root, True,
			            PointerMotionMask | ButtonReleaseMask,
			            GrabModeAsync, GrabModeAsync, None, resize_cursor);
	}
}

static void
configurerequest(XEvent *e)
{
	XConfigureRequestEvent *ev = &e->xconfigurerequest;
	Client *c = wintoclient(ev->window);

	if (c && c->fullscreen) {
		sendconfigure(c);
		return;
	}
	if (c && !c->floating) {
		arrange(c->mon);
		sendconfigure(c);
		return;
	}
	if (!c) {
		XWindowChanges changes = {
			.x = ev->x, .y = ev->y, .width = ev->width, .height = ev->height,
			.border_width = ev->border_width,
			.sibling = ev->above,
			.stack_mode = ev->detail
		};
		XConfigureWindow(dpy, ev->window, (unsigned)ev->value_mask, &changes);
		return;
	}
	if (ev->value_mask & CWWidth)  c->fw = border_outset(ev->width, BORDER);
	if (ev->value_mask & CWHeight) c->fh = border_outset(ev->height, BORDER);
	if (ev->value_mask & CWX)      c->fx = c->gx + ev->x;
	if (ev->value_mask & CWY)      c->fy = c->gy + ev->y;
	fitfloathints(c);
	arrange(c->mon);
	sendconfigure(c);
}

static void
configurenotify(XEvent *e)
{
	Monitor *keep;
	int i;

	if (e->xconfigure.window != root || e->xconfigure.width <= 0 ||
	    e->xconfigure.height <= 0)
		return;
	if (!recheckmons())
		return;
	keep = selmon;
	for (i = 0; i < nmons; i++)
		relayout(&mons[i]);
	if (keep)
		applyfocus(keep);
}

static void
propertynotify(XEvent *e)
{
	Window w = e->xproperty.window;
	Atom atom = e->xproperty.atom;
	Client *c;

	if (atom == netatoms[NET_WM_STRUT] || atom == netatoms[NET_WM_STRUT_PARTIAL]) {
		updatestruts(w, 0);
		return;
	}
	if (!(c = wintoclient(w)))
		return;
	if (atom == XA_WM_HINTS) {
		readinputhint(c);
	} else if (atom == XA_WM_NORMAL_HINTS) {
		readhints(c);
		if (c->floating)
			fitfloathints(c);
		arrange(c->mon);
	}
}

static void
maprequest(XEvent *e)
{
	XWindowAttributes attrs;
	Window w = e->xmaprequest.window;
	int type;

	if (wintoclient(w) || !XGetWindowAttributes(dpy, w, &attrs) ||
	    attrs.override_redirect)
		return;
	updatestruts(w, 0);
	if ((type = docktype(w))) {
		mapdock(w, type);
		return;
	}
	manage(w, &attrs);
}

static void
unmapnotify(XEvent *e)
{
	Window w = e->xunmap.window;
	Client *c = wintoclient(w);
	DockWin *d;

	if (c && (!c->hidden || e->xunmap.send_event))
		unmanage(c, 0);
	else if (!c) {
		if ((d = dockwinfind(w))) {
			if (d->pending) {
				d->pending = 0;
				return;
			}
			dockwindrop(w);
		}
		updatestruts(w, 1);
	}
}

static void
destroynotify(XEvent *e)
{
	Window w = e->xdestroywindow.window;
	Client *c;

	dockwindrop(w);
	updatestruts(w, 1);
	if ((c = wintoclient(w)))
		unmanage(c, 1);
}

static void
clientmessage(XEvent *e)
{
	XClientMessageEvent *ev = &e->xclient;
	Client *c = wintoclient(ev->window);

	if (ev->message_type == netatoms[NET_CURRENT_DESKTOP]) {
		Monitor *target;
		int local;

		if (desktopfind(ev->data.l[0], &target, &local)) {
			if (selmon && selmon != target)
				clearviews(&selmon->ws[selmon->curws]);
			switch_workspace(target, local, 0);
		}
		return;
	}
	if (!c)
		return;
	if (ev->message_type == netatoms[NET_CLOSE_WINDOW]) {
		closewin(c->win);
	} else if (ev->message_type == netatoms[NET_WM_STATE] &&
	           ((Atom)ev->data.l[1] == netatoms[NET_WM_STATE_FULLSCREEN] ||
	            (Atom)ev->data.l[2] == netatoms[NET_WM_STATE_FULLSCREEN])) {
		setfullscreen(c, ev->data.l[0] == 1 ? 1 :
		              ev->data.l[0] == 0 ? 0 : !c->fullscreen);
	} else if (ev->message_type == netatoms[NET_ACTIVE_WINDOW] &&
	           (ev->data.l[0] == 2 ||
	            (ev->data.l[1] && (Time)ev->data.l[1] >= lastinput))) {
		focusclient(c);
	} else if (ev->message_type == netatoms[NET_ACTIVE_WINDOW]) {
		seturgent(c, 1);
	}
}

static void
updatenumlockmask(void)
{
	XModifierKeymap *modmap;
	KeyCode nl;
	int k, j;

	numlockmask = 0;
	if (!(modmap = XGetModifierMapping(dpy)))
		return;
	nl = XKeysymToKeycode(dpy, XK_Num_Lock);
	if (nl)
		for (k = 0; k < 8; k++)
			for (j = 0; j < modmap->max_keypermod; j++)
				if (modmap->modifiermap[modmap->max_keypermod * k + j] == nl)
					numlockmask = (unsigned)(1 << k);
	XFreeModifiermap(modmap);
}

static void
mappingnotify(XEvent *e)
{
	XRefreshKeyboardMapping(&e->xmapping);
	updatenumlockmask();
	grabbinds();
}

static void
keyrelease(XEvent *e)
{
	XEvent next;
	unsigned int keycode = e->xkey.keycode;

	if (keycode >= LEN(keydown))
		return;
	/* When detectable autorepeat is unavailable, the server emits a fake
	 * KeyRelease immediately before the repeated KeyPress with the same time. */
	if (autorep || !XEventsQueued(dpy, QueuedAfterReading)) {
		keydown[keycode] = False;
		return;
	}
	XPeekEvent(dpy, &next);
	if (next.type == KeyPress && next.xkey.time == e->xkey.time &&
	    next.xkey.keycode == keycode)
		return;
	keydown[keycode] = False;
}

static void
keypress(XEvent *e)
{
	unsigned int keycode = e->xkey.keycode, mask = CLEANMASK(e->xkey.state);
	KeySym keysym = XkbKeycodeToKeysym(dpy, (KeyCode)keycode, 0, 0);
	int repeated = keycode < LEN(keydown) ? keydown[keycode] : 0;
	size_t i;

	lastinput = e->xkey.time;
	if (keycode < LEN(keydown))
		keydown[keycode] = True;
	for (i = 0; i < LEN(keys); i++) {
		if (keys[i].ks != keysym || CLEANMASK(keys[i].mod) != mask)
			continue;
		if (repeated && keys[i].norepeat)
			continue;
		keys[i].func(&(keys[i].arg));
		dumpstate();
		return;
	}
}

static void (*handler[LASTEvent])(XEvent *) = {
	[MapRequest]       = maprequest,
	[ConfigureRequest] = configurerequest,
	[ConfigureNotify]  = configurenotify,
	[UnmapNotify]      = unmapnotify,
	[DestroyNotify]    = destroynotify,
	[ClientMessage]    = clientmessage,
	[KeyPress]         = keypress,
	[KeyRelease]       = keyrelease,
	[MappingNotify]    = mappingnotify,
	[PropertyNotify]   = propertynotify,
	[ButtonPress]      = mouseevent,
	[MotionNotify]     = mouseevent,
	[ButtonRelease]    = mouseevent,
};

static unsigned long
alloccolor(const char *name)
{
	XColor c, exact;

	if (!XAllocNamedColor(dpy, cmap, name, &c, &exact))
		die("cannot allocate colour %s", name);
	return c.pixel;
}

static void
initatoms(void)
{
	static const char *const netnames[NETCOUNT] = {
		[NET_SUPPORTED]              = "_NET_SUPPORTED",
		[NET_CLIENT_LIST]            = "_NET_CLIENT_LIST",
		[NET_ACTIVE_WINDOW]          = "_NET_ACTIVE_WINDOW",
		[NET_WM_STATE]               = "_NET_WM_STATE",
		[NET_WM_STATE_FULLSCREEN]    = "_NET_WM_STATE_FULLSCREEN",
		[NET_WM_WINDOW_TYPE]         = "_NET_WM_WINDOW_TYPE",
		[NET_WM_WINDOW_TYPE_DOCK]    = "_NET_WM_WINDOW_TYPE_DOCK",
		[NET_WM_WINDOW_TYPE_DESKTOP] = "_NET_WM_WINDOW_TYPE_DESKTOP",
		[NET_WM_WINDOW_TYPE_DIALOG]  = "_NET_WM_WINDOW_TYPE_DIALOG",
		[NET_WM_WINDOW_TYPE_UTILITY] = "_NET_WM_WINDOW_TYPE_UTILITY",
		[NET_SUPPORTING_WM_CHECK]    = "_NET_SUPPORTING_WM_CHECK",
		[NET_WM_NAME]                = "_NET_WM_NAME",
		[NET_UTF8]                   = "UTF8_STRING",
		[NET_WORKAREA]               = "_NET_WORKAREA",
		[NET_FRAME_EXTENTS]          = "_NET_FRAME_EXTENTS",
		[NET_WM_STRUT]               = "_NET_WM_STRUT",
		[NET_WM_STRUT_PARTIAL]       = "_NET_WM_STRUT_PARTIAL",
		[NET_NUMBER_OF_DESKTOPS]     = "_NET_NUMBER_OF_DESKTOPS",
		[NET_CURRENT_DESKTOP]        = "_NET_CURRENT_DESKTOP",
		[NET_DESKTOP_NAMES]          = "_NET_DESKTOP_NAMES",
		[NET_DESKTOP_VIEWPORT]       = "_NET_DESKTOP_VIEWPORT",
		[NET_WM_DESKTOP]             = "_NET_WM_DESKTOP",
		[NET_CLOSE_WINDOW]           = "_NET_CLOSE_WINDOW",
	};
	static const char *const wmnames[WMCOUNT] = {
		[WM_PROTOCOLS]     = "WM_PROTOCOLS",
		[WM_DELETE_WINDOW] = "WM_DELETE_WINDOW",
		[WM_TAKE_FOCUS]    = "WM_TAKE_FOCUS",
		[WM_STATE]         = "WM_STATE",
	};
	size_t i;

	for (i = 0; i < NETCOUNT; i++)
		if (netnames[i])
			netatoms[i] = XInternAtom(dpy, netnames[i], False);
	for (i = 0; i < WMCOUNT; i++)
		if (wmnames[i])
			wmatoms[i] = XInternAtom(dpy, wmnames[i], False);
}

static long
getstate(Window w)
{
	unsigned char *prop = NULL;
	unsigned long count = 0;
	long state = -1;

	if (getprop(w, wmatoms[WM_STATE], wmatoms[WM_STATE], 2L, &prop, &count) == 32 &&
	    count > 0)
		state = *(long *)prop;
	if (prop)
		XFree(prop);
	return state;
}

static void
scan(void)
{
	unsigned int i, count;
	Window dummyroot, parent, trans, *children = NULL;
	XWindowAttributes attrs;
	int type;

	if (!XQueryTree(dpy, root, &dummyroot, &parent, &children, &count))
		return;
	for (i = 0; i < count; i++) {
		if (!XGetWindowAttributes(dpy, children[i], &attrs) ||
		    attrs.override_redirect ||
		    (attrs.map_state != IsViewable && getstate(children[i]) != IconicState))
			continue;
		updatestruts(children[i], 0);
		if ((type = docktype(children[i]))) {
			mapdock(children[i], type);
			continue;
		}
		if (XGetTransientForHint(dpy, children[i], &trans))
			continue;
		manage(children[i], &attrs);
	}
	for (i = 0; i < count; i++) {
		if (!XGetWindowAttributes(dpy, children[i], &attrs) ||
		    attrs.override_redirect || docktype(children[i]))
			continue;
		if (XGetTransientForHint(dpy, children[i], &trans) &&
		    (attrs.map_state == IsViewable ||
		     getstate(children[i]) == IconicState))
			manage(children[i], &attrs);
	}
	if (children)
		XFree(children);
}

static void
sighandler(int sig)
{
	(void)sig;
	running = 0;
}

static void
setup(void)
{
	XSetWindowAttributes rootattr;
	struct sigaction sigact, termact;
	int i;

	sigemptyset(&sigact.sa_mask);
	sigact.sa_flags = SA_RESTART | SA_NOCLDSTOP;
	sigact.sa_handler = handle_sigchld;
	sigaction(SIGCHLD, &sigact, NULL);
	sigemptyset(&termact.sa_mask);
	termact.sa_flags = 0;
	termact.sa_handler = sighandler;
	sigaction(SIGINT, &termact, NULL);
	sigaction(SIGTERM, &termact, NULL);
	sigaction(SIGHUP, &termact, NULL);
	XSetErrorHandler(handle_startup_x_error);
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	cmap = DefaultColormap(dpy, screen);
	colfocus = alloccolor(colors[ColFocus]);
	colnormal = alloccolor(colors[ColNormal]);
	colurgent = alloccolor(colors[ColUrgent]);
	initrules();
	XkbSetDetectableAutoRepeat(dpy, True, &autorep);

	updatenumlockmask();
	initatoms();
	resize_cursor = XCreateFontCursor(dpy, XC_sizing);
	move_cursor = XCreateFontCursor(dpy, XC_fleur);
	rootattr.cursor = XCreateFontCursor(dpy, XC_left_ptr);
	rootattr.event_mask = ROOTMASK;
	XChangeWindowAttributes(dpy, root, CWEventMask | CWCursor, &rootattr);
	grabbinds();
	XSync(dpy, False);
	XSetErrorHandler(handle_x_error);

	setupmons();
	publishdesktops();
	publishclients();
	publishworkarea();

	checkwin = XCreateSimpleWindow(dpy, root, 0, 0, 1, 1, 0, 0, 0);
	XChangeProperty(dpy, root, netatoms[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32,
	                PropModeReplace, (unsigned char *)&checkwin, 1);
	XChangeProperty(dpy, checkwin, netatoms[NET_SUPPORTING_WM_CHECK],
	                XA_WINDOW, 32, PropModeReplace,
	                (unsigned char *)&checkwin, 1);
	XChangeProperty(dpy, checkwin, netatoms[NET_WM_NAME], netatoms[NET_UTF8], 8,
	                PropModeReplace, (const unsigned char *)"vswm", 4);
	{
		Atom sup[NETCOUNT];
		int nsup = 0;
		for (i = 0; i < NETCOUNT; i++)
			if (i != NET_UTF8)
				sup[nsup++] = netatoms[i];
		XChangeProperty(dpy, root, netatoms[NET_SUPPORTED], XA_ATOM, 32,
		                PropModeReplace, (unsigned char *)sup, nsup);
	}
	scan();
	dumpstate();
}

static void
cleanup(void)
{
	int i, j;

	shutting_down = 1;
	while (clients)
		unmanage(clients, 0);
	for (i = 0; i < ndockwins; i++)
		if (dockwins[i].hidden) {
			dockwins[i].hidden = 0;
			XMapWindow(dpy, dockwins[i].w);
		}
	for (i = 0; i < nmons; i++)
		for (j = 0; j < mons[i].nws; j++)
			free(mons[i].ws[j].col);
	freerules();
	XUngrabKey(dpy, AnyKey, AnyModifier, root);
	XFreeCursor(dpy, resize_cursor);
	XFreeCursor(dpy, move_cursor);
	XDestroyWindow(dpy, checkwin);
	XSetInputFocus(dpy, PointerRoot, RevertToPointerRoot, CurrentTime);
	XSync(dpy, False);
	XCloseDisplay(dpy);
}

int
main(int argc, char *argv[])
{
	XEvent ev;

	(void)argc;
	argv0 = argv[0];
	if (!(dpy = XOpenDisplay(NULL)))
		die("cannot open display");
	setup();
	XSync(dpy, False);
	while (running) {
		while (running && XPending(dpy)) {
			XNextEvent(dpy, &ev);
			if (handler[ev.type])
				handler[ev.type](&ev);
		}
		if (running) {
			struct pollfd pfd = { .fd = ConnectionNumber(dpy), .events = POLLIN };
			poll(&pfd, 1, 1000);
		}
	}
	cleanup();
	return 0;
}
