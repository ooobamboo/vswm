/* vswm: a vertical-workspace scrolling window manager for X11.
 * config.h is the only config.
 */
#include <errno.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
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
	int openfloating, openfullscreen, openmaximized, openfocused;
	int openws, openmon;
	RuleSize defaultcolw, defaultwinh;
	int hasfloatpos, floatrel;
	int floatx, floaty;
} ResolvedRules;

/* enums */
enum { WM_PROTOCOLS, WM_DELETE_WINDOW, WM_TAKE_FOCUS, WM_STATE, WMCOUNT };
enum { DockType = 1, DesktopType };
enum {
	NET_SUPPORTED, NET_CLIENT_LIST, NET_ACTIVE_WINDOW, NET_WM_STATE,
	NET_WM_STATE_FULLSCREEN, NET_WM_STATE_MAXIMIZED_VER,
	NET_WM_STATE_MAXIMIZED_HOR, NET_WM_WINDOW_TYPE, NET_WM_WINDOW_TYPE_DOCK,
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
	Window trans;		/* WM_TRANSIENT_FOR parent, None if unset */
	struct Client *next;	/* next client in column or floating list */
	struct Client *allnext;	/* next client in global mapping-order list */
	struct Monitor *mon;
	int floating, fullscreen, hidden, takefocus, takeinput, urgent;
	int restoretofloat;	/* niri tile.restore_to_floating */
	int fx, fy, fw, fh;	/* logical float box (outer, may hang off monitor) */
	double fposx, fposy;	/* float position as a fraction of the work area */
	int minw, minh, maxw, maxh;
	int hasfloatpos, floatrel, floatx, floaty;
	/* placed client geometry (root-relative outer) */
	int cx, cy, cw, ch, bw;
	int gx, gy, gw, gh;	/* placed frame geometry (clipped to monitor) */
	int fixedh;		/* hand-set outer height (0 = automatic) */
	double heightweight;	/* automatic height weight */
	long desktop;		/* last published _NET_WM_DESKTOP index */
	unsigned long bordercol;	/* cached border pixel, ~0UL = unset */
} Client;

typedef struct Column {
	Client *c;
	double prop;		/* underlying ColumnWidth proportion (never overridden) */
	int fixedw;		/* underlying fixed column width (0 = use prop) */
	int fullwidth;		/* niri is_full_width: column full width, window normal */
	int maximized;		/* niri is_pending_maximized: EWMH window maximize */
	int selwin;		/* remembered focused window in this column */
} Column;

typedef struct {
	Client *win;
	int scroll, selwin, valid;
} SavedView;

typedef struct Workspace {
	Column *col;		/* columns in left-to-right order */
	Client *floats;		/* floating-layer stack */
	Client *ffocus;		/* floating window that receives focus on the float layer */
	SavedView view;		/* saved offset for fullscreen/unfullscreen */
	SavedView temp;		/* newly opened column view */
	int n, sel, selwin;	/* column count, focused column, focused window in it */
	int scroll, layer;	/* horizontal view offset, 0 = tiling, 1 = floats */
	int cap;		/* allocated column slots */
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
static void consumeexpel(const Arg *a);
#ifdef VSWM_CHECK
static void dumpstate(void);
#endif
static void ensurevisible(Monitor *m);
static void focuscol(const Arg *a);
static void focusmon(const Arg *a);
static void focuswin(const Arg *a);
static void stepws(const Arg *a);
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
static void syncdocks(void);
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
static int screen, shuttingdown, nmons;
static volatile sig_atomic_t running = 1;
static sigset_t termsig, termoldmask;
static Colormap cmap;
static Monitor mons[MAXMON], *selmon;
static Client *clients, *sel;
static Bool autorep, keydown[256];
static Cursor resizecursor, movecursor;
static unsigned int numlockmask;
static unsigned long colfocus, colnormal, colurgent;
static Time lastinput;
static Atom wmatoms[WMCOUNT], netatoms[NETCOUNT];

typedef struct {
	int hasclass, hastitle;
	regex_t class, title;
} RuleRegex;

typedef struct {
	RuleRegex re;
	int disabled;
	int haspos, floatrel, floatx, floaty;
} CompiledRule;

static CompiledRule *crules;
static int ncrules, rulesneedid;

/* ---- X11 & EWMH helpers ------------------------------------------------ */

static int
getprop(Window w, Atom atom, Atom req, long len,
        unsigned char **data, unsigned long *n)
{
	Atom type;
	int fmt;
	unsigned long left;

	*data = NULL;
	*n = 0;
	if (XGetWindowProperty(dpy, w, atom, 0, len, False, req, &type, &fmt,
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
hasatom(Window w, Atom atom, Atom val)
{
	unsigned char *data = NULL;
	unsigned long n = 0, i;
	int hit = 0;

	if (getprop(w, atom, XA_ATOM, 32, &data, &n) == 32)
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
		int ok = compileregex(&cr->re.class, &cr->re.hasclass, r->class, "class");

		ok &= compileregex(&cr->re.title, &cr->re.hastitle, r->title, "title");
		if (!ok) {
			cr->disabled = 1;
			continue;
		}
		if (r->pos) {
			if (parsefloatpos(r->pos, &cr->floatrel, &cr->floatx,
			                  &cr->floaty)) {
				cr->haspos = 1;
			} else {
				warn("invalid float position: %s", r->pos);
				cr->disabled = 1;
			}
		}
		if (!cr->disabled && (cr->re.hasclass || cr->re.hastitle))
			rulesneedid = 1;
	}
}

static void
freerules(void)
{
	int i;

	for (i = 0; i < ncrules; i++) {
		RuleRegex *re = &crules[i].re;

		if (re->hasclass)
			regfree(&re->class);
		if (re->hastitle)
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
	if (re->hasclass &&
	    !regexmatch(&re->class, id->instance) &&
	    !regexmatch(&re->class, id->class))
		return 0;
	if (re->hastitle && !regexmatch(&re->title, id->title))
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
	if (!rulesneedid)
		return;
	readwinid(w, &id);
	for (i = 0; i < ncrules; i++) {
		const Rule *r = &rules[i];
		const CompiledRule *cr = &crules[i];

		if (cr->disabled || !rulematch(&cr->re, &id))
			continue;
		applyruleflag(r->flags, RULE_FLOAT, RULE_TILED, &rr->openfloating);
		applyruleflag(r->flags, RULE_FULLSCREEN, RULE_NO_FULLSCREEN, &rr->openfullscreen);
		applyruleflag(r->flags, RULE_MAXIMIZED, RULE_NO_MAXIMIZED, &rr->openmaximized);
		applyruleflag(r->flags, RULE_FOCUS, RULE_NO_FOCUS, &rr->openfocused);
		if (r->workspace)
			rr->openws = r->workspace;
		if (r->monitor)
			rr->openmon = r->monitor;
		if (r->width)
			rr->defaultcolw = rulesize(r->width);
		if (r->height)
			rr->defaultwinh = rulesize(r->height);
		if (cr->haspos) {
			rr->hasfloatpos = 1;
			rr->floatrel = cr->floatrel;
			rr->floatx = cr->floatx;
			rr->floaty = cr->floaty;
		}
	}
	freewinid(&id);
}

static void
paintborder(Client *c, int isfocus)
{
	unsigned long col = isfocus ? colfocus : c->urgent ? colurgent : colnormal;

	if (c->bordercol == col)
		return;
	c->bordercol = col;
	XSetWindowBorder(dpy, c->win, col);
}

static void
setborder(Client *c)
{
	paintborder(c, c == sel);
}

static void
updateurgency(Client *c, XWMHints *h, int urgent)
{
	urgent = urgent && c != sel;
	if (c->urgent != urgent) {
		c->urgent = urgent;
		setborder(c);
	}
	if (!h)
		return;
	if (!!(h->flags & XUrgencyHint) != urgent) {
		if (urgent)
			h->flags |= XUrgencyHint;
		else
			h->flags &= ~XUrgencyHint;
		XSetWMHints(dpy, c->win, h);
	}
}

static void
seturgent(Client *c, int urgent)
{
	XWMHints *h = XGetWMHints(dpy, c->win);

	updateurgency(c, h, urgent);
	if (h)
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
	static long lastwa[4] = { -1, -1, -1, -1 };
	long wa[4];

	if (!selmon)
		return;
	wa[0] = selmon->x;
	wa[1] = selmon->y;
	wa[2] = selmon->w;
	wa[3] = selmon->h;
	if (memcmp(wa, lastwa, sizeof wa) == 0)
		return;
	XChangeProperty(dpy, root, netatoms[NET_WORKAREA], XA_CARDINAL, 32,
	                PropModeReplace, (unsigned char *)wa, 4);
	memcpy(lastwa, wa, sizeof wa);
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
	static int lastn = -1, lastcur = -1;
	static char lastnames[MAXDESK * 4];
	static long lastvp[MAXDESK * 2];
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
	if (n != lastn || memcmp(names, lastnames, (size_t)off) != 0 ||
	    memcmp(vp, lastvp, (size_t)n * 2 * sizeof vp[0]) != 0) {
		XChangeProperty(dpy, root, netatoms[NET_NUMBER_OF_DESKTOPS], XA_CARDINAL, 32,
		                PropModeReplace, (unsigned char *)&num, 1);
		XChangeProperty(dpy, root, netatoms[NET_DESKTOP_NAMES], netatoms[NET_UTF8], 8,
		                PropModeReplace, (unsigned char *)names, off);
		XChangeProperty(dpy, root, netatoms[NET_DESKTOP_VIEWPORT], XA_CARDINAL, 32,
		                PropModeReplace, (unsigned char *)vp, 2 * n);
		lastn = n;
		memcpy(lastnames, names, (size_t)off);
		memcpy(lastvp, vp, (size_t)n * 2 * sizeof vp[0]);
	}
	if (cur != lastcur) {
		XChangeProperty(dpy, root, netatoms[NET_CURRENT_DESKTOP], XA_CARDINAL, 32,
		                PropModeReplace, (unsigned char *)&cur, 1);
		lastcur = (int)cur;
	}
}

/* Keep the client's _NET_WM_STATE in sync with its sizing mode. Other atoms
 * set by clients are preserved; fullscreen and maximized are managed by vswm. */
static void
updatestate(Client *c, int wantmax, int wantfull)
{
	Atom afull = netatoms[NET_WM_STATE_FULLSCREEN],
	     avmax = netatoms[NET_WM_STATE_MAXIMIZED_VER],
	     ahmax = netatoms[NET_WM_STATE_MAXIMIZED_HOR], *old, *out;
	unsigned char *data = NULL;
	unsigned long len = 0, outlen = 0;
	int i, foundfull = 0, foundmax = 0;

	if (getprop(c->win, netatoms[NET_WM_STATE], XA_ATOM, 64, &data, &len) != 32) {
		if (data) {
			XFree(data);
		}
		data = NULL;
		len = 0;
	}
	old = (Atom *)data;
	for (i = 0; i < (int)len; i++) {
		if (old[i] == afull)
			foundfull = 1;
		else if (old[i] == avmax || old[i] == ahmax)
			foundmax = 1;
	}
	if (foundfull == !!wantfull && foundmax == !!wantmax) {
		if (data)
			XFree(data);
		return;
	}
	if (!(out = malloc((len + 3) * sizeof *out)))
		die("out of memory");
	for (i = 0; i < (int)len; i++)
		if (old[i] != afull && old[i] != avmax && old[i] != ahmax)
			out[outlen++] = old[i];
	if (wantfull)
		out[outlen++] = afull;
	if (wantmax) {
		out[outlen++] = avmax;
		out[outlen++] = ahmax;
	}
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
	updateurgency(c, h, h && (h->flags & XUrgencyHint));
	if (h)
		XFree(h);
}

static void
fitfloathints(Client *c)
{
	if (c->minw) {
		c->fw = MAX(c->fw, borderoutset(c->minw, BORDER));
	}
	if (c->minh) {
		c->fh = MAX(c->fh, borderoutset(c->minh, BORDER));
	}
	c->fw = MAX(c->fw, MINFLOAT);
	c->fh = MAX(c->fh, MINFLOAT);
	if (c->maxw) {
		c->fw = MIN(c->fw, borderoutset(c->maxw, BORDER));
	}
	if (c->maxh) {
		c->fh = MIN(c->fh, borderoutset(c->maxh, BORDER));
	}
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
	Client **p;
	int i = 0;

	for (p = &col->c; *p && i < at; p = &(*p)->next, i++)
		;
	if (col->c && i <= col->selwin)
		col->selwin++;
	c->next = *p;
	*p = c;
}

static void
colunlink(Column *col, Client *c)
{
	Client **p;
	int was = -1, n = 0;

	for (p = &col->c; *p; ) {
		if (*p == c) {
			was = n;
			*p = c->next;
			c->next = NULL;
		} else {
			p = &(*p)->next;
			n++;
		}
	}
	if (was < 0 || !n)
		col->selwin = 0;
	else if (was < col->selwin)
		col->selwin--;
	else if (col->selwin >= n)
		col->selwin = n - 1;
	/* niri remove_tile_by_idx: when one tile is left, reset its Auto weight. */
	if (was >= 0 && n == 1 && col->c && !col->c->fixedh)
		col->c->heightweight = 1.0;
}

static void
floatattach(Workspace *ws, Client *c, int focus)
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
floatdetach(Workspace *ws, Client *c)
{
	Client **p;

	for (p = &ws->floats; *p && *p != c; p = &(*p)->next)
		;
	if (!*p)
		return;
	*p = c->next;
	c->next = NULL;
	if (ws->ffocus == c)
		ws->ffocus = ws->floats;
	/* niri update_focus_floating_tiling_after_removing: keep the current layer
	 * while floats remain; drop to tiling when floating becomes empty. */
	if (!ws->floats)
		ws->layer = 0;
}

/* ws->floats is front-to-back stacking order (head = topmost, like niri tiles). */
static void
floatmovetohead(Workspace *ws, Client *c)
{
	Client **p;

	for (p = &ws->floats; *p && *p != c; p = &(*p)->next)
		;
	if (!*p || p == &ws->floats)
		return;
	*p = c->next;
	c->next = ws->floats;
	ws->floats = c;
}

/* niri FloatingSpace::bring_up_descendants_of: transient children stay above
 * their parent whenever the parent is raised. */
static void
floatraisedescendants(Workspace *ws, Client *parent)
{
	Client *listbuf[64], *descbuf[64], **list = listbuf, **desc = descbuf;
	char flagbuf[64], *flag = flagbuf;
	Client *c, **p;
	int i, j, n = 0, nd = 0, pidx = -1, changed;

	if (!parent)
		return;
	for (c = ws->floats; c; c = c->next)
		n++;
	if (n < 2)
		return;
	if (n > (int)LEN(listbuf)) {
		if (!(list = malloc((size_t)n * sizeof *list)))
			die("out of memory");
		if (!(desc = malloc((size_t)n * sizeof *desc)) ||
		    !(flag = malloc((size_t)n)))
			die("out of memory");
	}
	for (c = ws->floats, i = 0; c; c = c->next, i++) {
		list[i] = c;
		if (c == parent)
			pidx = i;
	}
	if (pidx < 0)
		goto done;
	/* Mark every descendant anywhere in the stack: an intermediate child may
	 * already be above parent while its own child is still below. */
	memset(flag, 0, (size_t)n);
	do {
		changed = 0;
		for (i = 0; i < n; i++) {
			Client *d = list[i];

			if (flag[i] || d == parent || d->trans == None)
				continue;
			if (d->trans == parent->win) {
				flag[i] = 1;
				changed = 1;
				continue;
			}
			for (j = 0; j < n; j++)
				if (flag[j] && d->trans == list[j]->win) {
					flag[i] = 1;
					changed = 1;
					break;
				}
		}
	} while (changed);
	/* Collect the descendants still below parent, back-to-front. */
	for (i = n - 1; i > pidx; i--)
		if (flag[i])
			desc[nd++] = list[i];
	if (!nd)
		goto done;
	for (j = nd - 1; j >= 0; j--) {
		for (p = &ws->floats; *p && *p != desc[j]; p = &(*p)->next)
			;
		if (*p) {
			*p = desc[j]->next;
			desc[j]->next = NULL;
		}
	}
	/* Insert them just above parent, preserving front-to-back order. */
	for (j = nd - 1; j >= 0; j--) {
		for (p = &ws->floats; *p && *p != parent; p = &(*p)->next)
			;
		if (*p) {
			desc[j]->next = *p;
			*p = desc[j];
		}
	}
done:
	if (list != listbuf)
		free(list);
	if (desc != descbuf)
		free(desc);
	if (flag != flagbuf)
		free(flag);
}

/* Insert a floating tile directly above its floating parent in stacking. */
static void
floatabove(Workspace *ws, Client *c, Client *parent, int focus)
{
	Client **p;

	c->floating = 1;
	for (p = &ws->floats; *p && *p != parent; p = &(*p)->next)
		;
	c->next = *p;
	*p = c;
	if (focus || !ws->ffocus)
		ws->ffocus = c;
}

static Column *
wsinscol(Workspace *ws, int at)
{
	if (ws->n == ws->cap) {
		int cap = ws->cap ? ws->cap * 2 : 4;
		Column *col = realloc(ws->col, (size_t)cap * sizeof *col);

		if (!col)
			die("out of memory");
		ws->col = col;
		ws->cap = cap;
	}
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

	if (ws->selwin < 0)
		ws->selwin = 0;
	if (ws->selwin >= n)
		ws->selwin = n ? n - 1 : 0;
	if (ws->n && ws->sel >= 0 && ws->sel < ws->n)
		ws->col[ws->sel].selwin = ws->selwin;
}

static void
selcolumn(Workspace *ws, int idx)
{
	ws->sel = CLAMP(idx, 0, MAX(0, ws->n - 1));
	ws->selwin = ws->n ? ws->col[ws->sel].selwin : 0;
	wsclampsel(ws);
}

static void
wsdelcol(Workspace *ws, int at)
{
	int wasactive;

	if (at < 0 || at >= ws->n)
		return;
	wasactive = (at == ws->sel);
	ws->col[at].c = NULL;
	memmove(&ws->col[at], &ws->col[at + 1],
	        (size_t)(ws->n - at - 1) * sizeof *ws->col);
	memset(&ws->col[--ws->n], 0, sizeof ws->col[0]);
	if (at < ws->sel)
		ws->sel--;
	ws->sel = CLAMP(ws->sel, 0, MAX(0, ws->n - 1));
	if (wasactive)
		ws->selwin = ws->n ? ws->col[ws->sel].selwin : 0;
	wsclampsel(ws);
}

static Column *
colinsert(Workspace *ws, Client *c, int at)
{
	Column *col;

	at = CLAMP(at, 0, ws->n);
	col = wsinscol(ws, at);
	col->prop = COLW_PROP;
	col->fixedw = 0;
	col->c = c;
	c->next = NULL;
	return col;
}

static void
coladd(Workspace *ws, Client *c, int at)
{
	colinsert(ws, c, at);
	ws->sel = CLAMP(at, 0, ws->n - 1);
	ws->selwin = 0;
	ws->layer = 0;
}

static int
insertafter(Workspace *ws)
{
	return ws->n ? CLAMP(ws->sel, 0, ws->n - 1) + 1 : 0;
}

/* remove a window from workspace column ci, pruning the column if empty */
static void
wsunlink(Workspace *ws, int ci, Client *c)
{
	colunlink(&ws->col[ci], c);
	if (!ws->col[ci].c)
		wsdelcol(ws, ci);
	else if (ci == ws->sel) {
		ws->selwin = ws->col[ci].selwin;
		wsclampsel(ws);
	}
}

static int
wsfind(Monitor *m, Client *c, int *colidx, int *winidx, int *isfloat)
{
	int i, j, k;
	Client *x;

	for (i = 0; i < m->nws; i++) {
		for (x = m->ws[i].floats; x; x = x->next)
			if (x == c) {
				if (isfloat)
					*isfloat = 1;
				return i;
			}
		for (j = 0; j < m->ws[i].n; j++)
			if ((k = colindex(&m->ws[i].col[j], c)) >= 0) {
				if (colidx)
					*colidx = j;
				if (winidx)
					*winidx = k;
				if (isfloat)
					*isfloat = 0;
				return i;
			}
	}
	return -1;
}

static int
clientismaximized(Client *c)
{
	Monitor *m = c->mon;
	int wsi, colidx = 0, isfloat = 0;

	if (!m || (wsi = wsfind(m, c, &colidx, NULL, &isfloat)) < 0 || isfloat)
		return 0;
	return m->ws[wsi].col[colidx].maximized;
}

static void
syncclientstate(Client *c)
{
	Monitor *m = c->mon;
	int wsi, colidx = 0, isfloat = 0, max = 0;

	if (m && (wsi = wsfind(m, c, &colidx, NULL, &isfloat)) >= 0 && !isfloat)
		max = m->ws[wsi].col[colidx].maximized && !c->fullscreen;
	updatestate(c, max, c->fullscreen);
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
	unsigned framemask = 0, clientmask = 0;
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
		if (gw < 1 || gh < 1) {
			gx = x;
			gy = y;
			gw = MAX(1, w);
			gh = MAX(1, h);
		}
	}
	if (c->gx != gx || c->gy != gy || c->gw != gw || c->gh != gh) {
		framechg = (XWindowChanges){ .x = gx, .y = gy, .width = gw, .height = gh };
		framemask = CWX | CWY | CWWidth | CWHeight;
		moved = 1;
	}
	innerw = MAX(1, borderinset(w, bw));
	innerh = MAX(1, borderinset(h, bw));
	innerx = x - gx;
	innery = y - gy;
	clientchg = (XWindowChanges){
		.x = innerx, .y = innery, .width = innerw, .height = innerh, .border_width = bw
	};
	if (c->bw != bw) {
		clientmask |= CWBorderWidth;
	}
	if (prevx != innerx) {
		clientmask |= CWX;
	}
	if (prevy != innery) {
		clientmask |= CWY;
	}
	if (c->cw != innerw) {
		clientmask |= CWWidth;
	}
	if (c->ch != innerh) {
		clientmask |= CWHeight;
	}
	if (clientmask) {
		moved = 1;
	}

	/* grow client before expanding frame, shrink frame before shrinking client */
	grew = innerw > c->cw || innerh > c->ch;
	if (grew && clientmask) {
		XConfigureWindow(dpy, c->win, clientmask, &clientchg);
		clientmask = 0;
	}
	if (framemask) {
		XConfigureWindow(dpy, c->frame, framemask, &framechg);
		c->gx = gx; c->gy = gy; c->gw = gw; c->gh = gh;
	}
	if (clientmask)
		XConfigureWindow(dpy, c->win, clientmask, &clientchg);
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
	int full = colfull(m), w, cmin = 0, cmax = 0;

	for (c = col->c; c; c = c->next)
		if (c->fullscreen)
			return m->w;
	/* niri update_tile_sizes: maximized expands to monitor edges; is_full_width
	 * uses Proportion(1.); otherwise use the underlying ColumnWidth. */
	if (col->maximized)
		w = m->headw;
	else if (col->fullwidth)
		w = viewwidth(m);
	else if (col->fixedw > 0)
		w = col->fixedw;
	else
		w = roundi((double)full * col->prop - GAP);
	/* niri update_tile_sizes: clamp the column to the tiles' width hints. */
	for (c = col->c; c; c = c->next) {
		if (c->minw)
			cmin = MAX(cmin, borderoutset(c->minw, BORDER));
		if (c->maxw) {
			int cm = borderoutset(c->maxw, BORDER);

			cmax = cmax ? MIN(cmax, cm) : cm;
		}
	}
	if (cmin)
		w = MAX(w, cmin);
	if (cmax)
		w = MIN(w, MAX(cmax, cmin));
	if (col->maximized)
		return CLAMP(w, minw, MAX(1, m->headw));
	return CLAMP(w, minw, view);
}

static void
setcolwidth(Column *col, Monitor *m, int w)
{
	int view = MAX(1, viewwidth(m)), minw = MIN(MINCOLW, view);
	int full = colfull(m);

	w = CLAMP(w, minw, view);
	col->fixedw = 0;
	col->prop = ((double)w + GAP) / full;
	col->maximized = 0;
	col->fullwidth = 0;
}

/* niri Column::add_tile_at: a non-tabbed column that gains a tile drops its
 * pending fullscreen/maximized state, but keeps is_full_width. */
static void
clearcolsizing(Column *col)
{
	Client *x;
	int any = col->maximized;

	for (x = col->c; x; x = x->next)
		if (x->fullscreen)
			any = 1;
	if (!any)
		return;
	col->maximized = 0;
	for (x = col->c; x; x = x->next) {
		x->fullscreen = 0;
		syncclientstate(x);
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
}

/* niri compute_new_view_offset with center_focused_column = Never: keep the
 * current view offset when the focused column is already fully visible, else
 * align it left or right with the smaller movement. No strip-end clamping. */
static void
fitscroll(Workspace *ws, Monitor *m)
{
	int view = viewwidth(m), x, w;

	if (!ws->n || ws->sel < 0 || ws->sel >= ws->n) {
		ws->scroll = 0;
		return;
	}
	x = colx(ws, ws->sel, m);
	w = colwidth(ws, ws->sel, m);
	if (w >= view) {
		ws->scroll = x;
		return;
	}
	if (ws->scroll <= x && x + w <= ws->scroll + view)
		return;
	if (abs(ws->scroll - x) <= abs(ws->scroll + view - (x + w)))
		ws->scroll = x;
	else
		ws->scroll = x + w - view;
}

static void
ensurevisible(Monitor *m)
{
	Workspace *ws = &m->ws[m->curws];

	/* Saved offsets are only valid while their window stays in the focused column. */
	if (ws->n && ws->sel >= 0 && ws->sel < ws->n) {
		if (ws->view.valid && colindex(&ws->col[ws->sel], ws->view.win) < 0)
			clearview(&ws->view);
		if (ws->temp.valid && colindex(&ws->col[ws->sel], ws->temp.win) < 0)
			clearview(&ws->temp);
	}
	fitscroll(ws, m);
}

static int
clientminh(Client *c)
{
	return c->minh ? borderoutset(c->minh, BORDER) : 1;
}

static void
arrangecol(Workspace *ws, int ci, Monitor *m, int x, int areay,
           int areaheight, Client *focusedtile)
{
	Column *col = &ws->col[ci];
	int n = colcount(col), cw = colwidth(ws, ci, m);
	struct { int minh, atmin; } fitbuf[64], *fit = fitbuf;
	Client *c;
	int k, avail, y, h, pinned = 0, autosminh = 0, pinnum = 1, pinden = 1;
	long pinrem, pindenrem;
	int freespace, minreserve, remaining, changed, autocount, autoi;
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
			autosminh += fit[k].minh;
			if (n == 1 || c->heightweight <= 0)
				c->heightweight = 1.0;
		}
	}
	if (pinned > 0 && pinned > avail - autosminh) {
		pinnum = MAX(0, avail - autosminh);
		pinden = pinned;
		pinned = pinnum;
	}
	freespace = avail - pinned;

	for (minreserve = 0;;) {
		weightsum = 0;
		autocount = 0;
		changed = 0;
		for (c = col->c, k = 0; c; c = c->next, k++)
			if (!c->fixedh && !fit[k].atmin) {
				weightsum += c->heightweight;
				autocount++;
			}
		if (weightsum <= 0)
			break;
		for (c = col->c, k = 0; c; c = c->next, k++)
			if (!c->fixedh && !fit[k].atmin &&
			    roundi((freespace - minreserve) * c->heightweight / weightsum) < fit[k].minh) {
				fit[k].atmin = 1;
				minreserve += fit[k].minh;
				changed = 1;
			}
		if (!changed)
			break;
	}

	remaining = freespace - minreserve;
	wrem = weightsum;
	pinrem = pinnum;
	pindenrem = pinden;
	autoi = autocount;
	y = areay;
	for (c = col->c, k = 0; c; c = c->next, k++) {
		if (c->fixedh) {
			if (pinnum == pinden) {
				h = c->fixedh;
			} else {
				/* distribute scaling remainder evenly across pinned windows */
				h = (int)(((long)c->fixedh * pinrem + pindenrem / 2) / pindenrem);
				pinrem -= h;
				pindenrem -= c->fixedh;
			}
		} else if (fit[k].atmin) {
			h = fit[k].minh;
		} else if (--autoi == 0) {
			h = remaining;
		} else {
			/* divide by remaining weight so shares stay proportional after rounding */
			h = roundi((double)remaining * c->heightweight / wrem);
			remaining -= h;
			wrem -= c->heightweight;
		}
		h = CLAMP(h, 1, MAX(1, areaheight - (y - areay)));
		updatestate(c, col->maximized && !c->fullscreen, c->fullscreen);
		if (c->fullscreen)
			place(c, c == focusedtile ? m->headx : x, m->heady,
			      m->headw, m->headh, FS_BORDER);
		else if (col->maximized) {
			/* niri request_maximized(parent_area.size): fill monitor edges
			 * without border; center smaller windows within the area. */
			int ch = m->headh, px;

			if (c->maxh > 0 && c->maxh < ch)
				ch = MAX(1, c->maxh);
			/* Non-active maximized columns stay at their strip X and
			 * scroll off-screen; only the active one uses parent_area.x. */
			px = c == focusedtile ? m->headx : x;
			place(c, px + (m->headw - cw) / 2,
			      m->heady + (m->headh - ch) / 2, cw, ch, 0);
		} else {
			place(c, x, y, cw, h, BORDER);
		}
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
	Window buf[128], *stack = buf;
	int i, n = 0;

	if (!m)
		return;
	ws = &m->ws[m->curws];
	for (c = ws->floats; c; c = c->next)
		n++;
	if (n > (int)LEN(buf) && !(stack = malloc((size_t)n * sizeof *stack)))
		die("out of memory");
	for (c = ws->floats, i = 0; c; c = c->next, i++)
		stack[i] = c->frame;
	/* ws->floats is top-to-bottom; XRestackWindows takes the same order, but
	 * only restacks floats relative to each other (and does nothing for n == 1).
	 * Raise the topmost float first so the whole group stays above tiling
	 * windows mapped later on this monitor. */
	if (n) {
		XRaiseWindow(dpy, stack[0]);
		XRestackWindows(dpy, stack, n);
	}
	if (stack != buf)
		free(stack);
	if (sel && sel->mon == m && sel->fullscreen)
		XRaiseWindow(dpy, sel->frame);
}

static int
floatdimension(int size, int minhint, int maxhint, int avail)
{
	int dim = MIN(size, avail);

	if (minhint && dim < borderoutset(minhint, BORDER))
		dim = MIN(borderoutset(minhint, BORDER), avail);
	if (maxhint)
		dim = MIN(dim, borderoutset(maxhint, BORDER));
	return dim;
}

static int
floatposition(int pos, int size, int areapos, int areasize)
{
	int keep = onscreenmin(size);

	/* niri recompute_logical_pos: windows larger than the work area can still
	 * be moved as long as the minimum visible part stays on screen. */
	return CLAMP(pos, areapos + keep - size, areapos + areasize - keep);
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

/* niri stores floating positions as a fraction of the work area. */
static void
floatsavepos(Client *c, Monitor *m, int x, int y)
{
	if (!m || m->w <= 0 || m->h <= 0)
		return;
	c->fposx = (double)(x - m->x) / m->w;
	c->fposy = (double)(y - m->y) / m->h;
}

static void
floatclamp(Client *c, Monitor *m, int w, int h)
{
	if (!m || m->w <= 0 || m->h <= 0)
		return;
	c->fx = floatposition(c->fx, w, m->x, m->w);
	c->fy = floatposition(c->fy, h, m->y, m->h);
}

/* Recompute the logical position from the work-area fraction when the monitor
 * or its work area changes, keeping the minimum visible part on screen. */
static void
floatrecompute(Client *c, int w, int h)
{
	Monitor *m = c->mon;

	if (!m || m->w <= 0 || m->h <= 0)
		return;
	c->fx = m->x + roundi(c->fposx * m->w);
	c->fy = m->y + roundi(c->fposy * m->h);
	floatclamp(c, m, w, h);
}

static void
centerfloat(Client *c, Monitor *m)
{
	/* niri center_preferring_top_left_in_area: an oversized float is
	 * left-aligned at the work area's top-left instead of hanging off it. */
	c->fx = m->x + MAX(0, (m->w - c->fw) / 2);
	c->fy = m->y + MAX(0, (m->h - c->fh) / 2);
	floatsavepos(c, m, c->fx, c->fy);
}

static void
clampfloatbox(Client *c, Monitor *m, int w, int h)
{
	c->fx = MAX(MIN(c->fx, m->x + m->w - w), m->x);
	c->fy = MAX(MIN(c->fy, m->y + m->h - h), m->y);
	floatsavepos(c, m, c->fx, c->fy);
}

/* Center a floating window over its transient parent, clamped to the work area
 * like niri's NextTo float placement. */
static void
centerfloatover(Client *c, Monitor *m, Client *parent)
{
	int pw, ph, w, h;

	if (!parent || parent->cw <= 0 || parent->ch <= 0) {
		centerfloat(c, m);
		return;
	}
	pw = borderoutset(parent->cw, parent->bw);
	ph = borderoutset(parent->ch, parent->bw);
	w = floatdimension(c->fw, c->minw, c->maxw, m->w);
	h = floatdimension(c->fh, c->minh, c->maxh, m->h);
	c->fx = parent->cx + (pw - w) / 2;
	c->fy = parent->cy + (ph - h) / 2;
	clampfloatbox(c, m, w, h);
}

static void
applyfloatpos(Client *c, Monitor *m)
{
	int rel = (c->floatrel >= 0 && c->floatrel < (int)LEN(floatanchors))
		? c->floatrel : 0;
	int x = alignpos(m->x, m->w, c->fw, c->floatx, floatanchors[rel].hx);
	int y = alignpos(m->y, m->h, c->fh, c->floaty, floatanchors[rel].hy);

	floatsavepos(c, m, x, y);
	floatrecompute(c, c->fw, c->fh);
}

static void
placefloatinit(Client *c, Monitor *m)
{
	fitfloathints(c);
	if (c->hasfloatpos)
		applyfloatpos(c, m);
	else
		centerfloat(c, m);
}

static void
arrange(Monitor *m)
{
	Workspace *ws;
	Client *focusedtile, *c;
	int x, areay, areaheight, i, w, h;

	if (!m)
		return;
	ws = &m->ws[m->curws];
	focusedtile = (ws->n && ws->sel >= 0 && ws->sel < ws->n)
	               ? colat(&ws->col[ws->sel], ws->selwin) : NULL;
	x = m->x + GAP - ws->scroll;
	areay = m->y + GAP;
	areaheight = viewheight(m);

	for (i = 0; i < ws->n; i++) {
		arrangecol(ws, i, m, x, areay, areaheight, focusedtile);
		x += colwidth(ws, i, m) + GAP;
	}
	for (c = ws->floats; c; c = c->next) {
		updatestate(c, 0, c->fullscreen);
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
		floatclamp(c, m, w, h);
		place(c, c->fx, c->fy, w, h, BORDER);
	}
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

	if (!getenv("VSWM_DUMP")) {
		return;
	}
	for (i = 0; i < nmons; i++) {
		m = &mons[i]; ws = &m->ws[m->curws];
		printf("mon%d work=%d,%d %dx%d box=%d,%d %dx%d curws=%d nws=%d%s\n", i,
		       m->x, m->y, m->w, m->h, m->headx, m->heady, m->headw, m->headh,
		       m->curws, m->nws, m == selmon ? " SELMON" : "");
		printf("  ws%d n=%d sel=%d selwin=%d layer=%d scroll=%d%s\n",
		       m->curws, ws->n, ws->sel, ws->selwin, ws->layer, ws->scroll,
		       ws->ffocus ? " ffocus=yes" : "");
		for (j = 0; j < ws->n; j++) {
			Client *x;
			int full;

			col = &ws->col[j];
			full = col->maximized || col->fullwidth;
			for (x = col->c; x; x = x->next)
				if (x->fullscreen)
					full = 1;
			printf("  col%d prop=%.4f w=%d max=%d%s fw=%d\n", j, col->prop,
			       colwidth(ws, j, m), full,
			       j == ws->sel ? " SEL" : "",
			       col->maximized || col->fullwidth);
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
				if (name) {
					XFree(name);
				}
			}
		}
		for (c = ws->floats; c; c = c->next) {
			name = NULL; XFetchName(dpy, c->win, &name);
			printf("    float %-16s at=%d,%d %dx%d mh=%d%s\n", name ? name : "-",
			       c->fx, c->fy, c->fw, c->fh, c->fixedh, c == ws->ffocus ? " FFOCUS" : "");
			if (name) {
				XFree(name);
			}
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
		if (prop) {
			XFree(prop);
		}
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
	Workspace *ws;
	Client *c;
	int i, j, k, e, edge[4], w, h;
	int sw = DisplayWidth(dpy, screen), sh = DisplayHeight(dpy, screen);

	for (i = 0; i < nmons; i++) {
		int onedge[4], spanpos[4], spanlen[4];

		m = &mons[i];
		memset(edge, 0, sizeof edge);
		onedge[0] = (m->headx == 0);
		onedge[1] = (m->headx + m->headw == sw);
		onedge[2] = (m->heady == 0);
		onedge[3] = (m->heady + m->headh == sh);
		spanpos[0] = spanpos[1] = m->heady;
		spanlen[0] = spanlen[1] = m->headh;
		spanpos[2] = spanpos[3] = m->headx;
		spanlen[2] = spanlen[3] = m->headw;
		for (k = 0; k < ndocks; k++) {
			const int *s = docks[k].strut;
			for (e = 0; e < 4; e++) {
				int r = 4 + 2 * e;
				if (onedge[e] && s[e] > 0 &&
				    (!docks[k].partial ||
				     rangeoverlap(spanpos[e], spanlen[e], s[r], s[r + 1])))
					edge[e] = MAX(edge[e], s[e]);
			}
		}
		m->x = m->headx + edge[0];
		m->y = m->heady + edge[2];
		m->w = MAX(1, m->headw - edge[0] - edge[1]);
		m->h = MAX(1, m->headh - edge[2] - edge[3]);
	}
	/* Struts or monitor heads changed: rescale float positions from their
	 * work-area fractions (also covers recheckmons via its applystruts call). */
	for (i = 0; i < nmons; i++) {
		m = &mons[i];
		for (j = 0; j < m->nws; j++) {
			ws = &m->ws[j];
			for (c = ws->floats; c; c = c->next) {
				w = floatdimension(c->fw, c->minw, c->maxw, m->w);
				h = floatdimension(c->fh, c->minh, c->maxh, m->h);
				floatrecompute(c, w, h);
			}
		}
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
	unsigned char *data = NULL;
	unsigned long n = 0, i;
	int type = 0;

	if (getprop(w, netatoms[NET_WM_WINDOW_TYPE], XA_ATOM, 32, &data, &n) == 32)
		for (i = 0; i < n; i++) {
			if (((Atom *)data)[i] == netatoms[NET_WM_WINDOW_TYPE_DESKTOP]) {
				type = DesktopType;
				break;
			}
			if (((Atom *)data)[i] == netatoms[NET_WM_WINDOW_TYPE_DOCK])
				type = DockType;
		}
	if (data)
		XFree(data);
	return type;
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
	syncdocks();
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
			floatattach(tw, c, 1);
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
		if (heads) {
			XFree(heads);
		}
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
wsfocus(Workspace *ws)
{
	if (ws->layer && ws->ffocus)
		return ws->ffocus;
	return ws->n ? colat(&ws->col[ws->sel], ws->selwin) : ws->ffocus;
}

static Client *
focused(Monitor *m)
{
	return m ? wsfocus(&m->ws[m->curws]) : NULL;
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
		if (old) {
			setborder(old);
			XSetInputFocus(dpy, root, RevertToPointerRoot, CurrentTime);
		}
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
		if (old != c) {
			if (c->takeinput)
				XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
			XChangeProperty(dpy, root, netatoms[NET_ACTIVE_WINDOW], XA_WINDOW, 32,
			                PropModeReplace, (unsigned char *)&c->win, 1);
		}
	}
	setborder(c);
	if (old != c && c->fullscreen)
		XRaiseWindow(dpy, c->frame);
}

static void
setvisible(Client *c, int vis)
{
	if (vis == !c->hidden)
		return;
	if (vis) {
		XMapWindow(dpy, c->frame);
	} else {
		XUnmapWindow(dpy, c->frame);
	}
	c->hidden = !vis;
}

static int
tiledfullscreen(Client *c)
{
	return c && c->fullscreen && !c->floating;
}

/* Hide dock/panel windows while a focused window is fullscreen. */
static void
syncdocks(void)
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
	syncdocks();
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
	Client *old, *next;

	if (m) {
		old = sel;
		next = focused(m);
		/* Paint target borders while frames are still at old geometry. */
		if (old && old != next)
			paintborder(old, 0);
		if (next) {
			if (next->urgent)
				seturgent(next, 0);
			paintborder(next, 1);
		}
	}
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
setcurws(Monitor *m, int idx, int bottom)
{
	Workspace *ws;
	int old, n;

	if (!m || idx < 0)
		return;
	if (idx >= m->nws)
		idx = m->nws - 1;
	old = m->curws;
	m->curws = idx;
	ws = &m->ws[idx];
	ws->sel = CLAMP(ws->sel, 0, MAX(0, ws->n - 1));
	ws->selwin = ws->n ? ws->col[ws->sel].selwin : 0;
	n = ws->n ? colcount(&ws->col[ws->sel]) : 0;
	if (ws->selwin >= n)
		ws->selwin = (bottom && n) ? n - 1 : 0;
	wsclampsel(ws);
	wstail(m);
	wsprune(m, old);
	relayout(m);
}

static void
focusclient(Client *c, int dorefresh)
{
	Monitor *m;
	Workspace *ws;
	int wsi, colidx = 0, winidx = 0, isfloat = 0;

	if (!c || !(m = c->mon) || (wsi = wsfind(m, c, &colidx, &winidx, &isfloat)) < 0)
		return;
	ws = &m->ws[wsi];
	if (isfloat) {
		if (ws->layer != 1 || ws->ffocus != c)
			clearviews(ws);
		ws->ffocus = c;
		ws->layer = 1;
		floatmovetohead(ws, c);
		floatraisedescendants(ws, c);
	} else {
		if (ws->layer != 0 || ws->sel != colidx)
			clearviews(ws);
		ws->sel = colidx;
		ws->selwin = winidx;
		ws->layer = 0;
		wsclampsel(ws);
	}
	if (wsi != m->curws)
		setcurws(m, wsi, 0);
	else if (dorefresh)
		relayout(m);
}

static int
shouldfloat(Client *c, Workspace *ws, int fullscreen)
{
	Window w = c->win;
	unsigned char *data = NULL;
	unsigned long n = 0, i;
	int istype = 0;

	(void)ws;
	if (fullscreen)
		return 0;
	if (c->trans != None)
		return 1;
	if (getprop(w, netatoms[NET_WM_WINDOW_TYPE], XA_ATOM, 32, &data, &n) == 32)
		for (i = 0; i < n && !istype; i++)
			istype = (((Atom *)data)[i] == netatoms[NET_WM_WINDOW_TYPE_DIALOG] ||
			          ((Atom *)data)[i] == netatoms[NET_WM_WINDOW_TYPE_UTILITY]);
	if (data)
		XFree(data);
	if (istype)
		return 1;
	/* Reuse readhints() results; max > 0 also makes min == max imply has_min. */
	if (c->maxw <= 0 || c->maxh <= 0)
		return 0;
	if (c->maxw < AUTOFLOAT_MAXW && c->maxh < AUTOFLOAT_MAXH)
		return 1;
	/* Fixed-height windows float like niri; fixed width alone does not. */
	return c->minh == c->maxh;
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
	if (rr->defaultwinh.kind == SizeFixed) {
		c->fixedh = MAX(1, roundi(rr->defaultwinh.value));
	} else if (rr->defaultwinh.kind == SizeProportion) {
		c->heightweight = rr->defaultwinh.value > 0 ?
		                  rr->defaultwinh.value : 1.0;
	} else if (rr->defaultwinh.kind == SizeAuto) {
		c->fixedh = 0;
	}

	if (rr->defaultcolw.kind == SizeFixed) {
		col->fixedw = MAX(1, roundi(rr->defaultcolw.value));
	} else if (rr->defaultcolw.kind == SizeProportion) {
		col->fixedw = 0;
		col->prop = rr->defaultcolw.value > 0 ?
		            rr->defaultcolw.value : COLW_PROP;
	} else if (rr->defaultcolw.kind == SizeAuto) {
		col->fixedw = 0;
		col->prop = COLW_PROP;
	}
	if (rr->openmaximized == RuleOn)
		col->maximized = 1;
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
resolvetarget(Client *c, ResolvedRules *rr, Monitor **mp, int *wsip,
              Client **parentp, int *nexttop, int *pcolidxp, int *pisfloatp)
{
	Monitor *m = selmon ? selmon : &mons[0];
	Client *parent = NULL;
	Window trans = None;
	int wsi = -1, pws = -1, pcolidx = 0, pisfloat = 0, nextto = 0;
	int explicit = 0;

	if (!XGetTransientForHint(dpy, c->win, &trans) || trans == None || trans == c->win)
		trans = None;
	c->trans = trans;
	if (trans != None)
		parent = wintoclient(trans);
	if (parent && parent->mon)
		pws = wsfind(parent->mon, parent, &pcolidx, NULL, &pisfloat);

	/* niri send_initial_configure: an explicit open-on-workspace/output rule
	 * chooses the output; otherwise a transient follows its parent. */
	if (rr->openmon >= 1 && rr->openmon <= nmons) {
		m = &mons[rr->openmon - 1];
		explicit = 1;
	}
	if (rr->openws >= 1 && rr->openws <= m->nws) {
		wsi = rr->openws - 1;
		explicit = 1;
	} else {
		wsi = m->curws;
	}
	if (parent && parent->mon && pws >= 0) {
		if (!explicit) {
			m = parent->mon;
			wsi = pws;
		} else if (parent->mon == m) {
			/* niri only drops the parent when the configured output differs;
			 * on the same output AddWindowTarget::NextTo wins over the rule. */
			wsi = pws;
		}
	}
	if (parent && parent->mon == m && pws == wsi)
		nextto = 1;
	*mp = m;
	*wsip = wsi;
	*parentp = parent;
	*nexttop = nextto;
	if (pcolidxp)
		*pcolidxp = pcolidx;
	if (pisfloatp)
		*pisfloatp = pisfloat;
}

static void
placeopenedfloat(Client *c, Monitor *m, Workspace *ws, Client *parent,
                 int nextto, int pisfloat, int focus)
{
	if (nextto && parent && pisfloat)
		floatabove(ws, c, parent, focus);
	else
		floatattach(ws, c, focus);
	if (focus || !ws->n)
		ws->layer = 1;
	if (nextto && parent) {
		fitfloathints(c);
		if (c->hasfloatpos)
			applyfloatpos(c, m);
		else
			centerfloatover(c, m, parent);
	} else {
		placefloatinit(c, m);
	}
	/* niri add_tile_at: raise any already-existing children of the new tile. */
	floatraisedescendants(ws, c);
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
	Client *c, **tail, *parent = NULL, *oldwact;
	int wsi = -1, focus, wasactive, isfloat, at, oldsel, oldwin, oldlayer, oldn, hasfs, hasmax;
	int pcolidx = 0, pisfloat = 0, nextto = 0;

	if (!(c = calloc(1, sizeof *c)))
		die("out of memory");
	c->win = w;
	c->mon = m;
	c->desktop = -1;
	c->bordercol = (unsigned long)-1;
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
	c->hasfloatpos = rr.hasfloatpos;
	c->floatrel = rr.floatrel;
	c->floatx = rr.floatx;
	c->floaty = rr.floaty;
	readhints(c);
	hasfs = hasatom(w, netatoms[NET_WM_STATE],
	               netatoms[NET_WM_STATE_FULLSCREEN]);
	hasmax = hasatom(w, netatoms[NET_WM_STATE],
	                 netatoms[NET_WM_STATE_MAXIMIZED_VER]) ||
	         hasatom(w, netatoms[NET_WM_STATE],
	                 netatoms[NET_WM_STATE_MAXIMIZED_HOR]);
	c->fullscreen = hasfs;
	if (rr.openfullscreen != RuleUnset)
		c->fullscreen = (rr.openfullscreen == RuleOn);
	updatestate(c, hasmax && !c->fullscreen, c->fullscreen);

	/* Target workspace: a transient follows its parent when no rule output
	 * differs, like niri's AddWindowTarget::NextTo. */
	resolvetarget(c, &rr, &m, &wsi, &parent, &nextto, &pcolidx, &pisfloat);

	ws = &m->ws[wsi];
	c->mon = m;
	oldn = ws->n;
	oldsel = ws->sel;
	oldwin = ws->selwin;
	oldlayer = ws->layer;
	oldwact = wsfocus(ws);
	wasactive = (m == selmon && wsi == m->curws);

	/* Workspace-local activation (niri ActivateWindow). Only RuleOn
	 * (ActivateWindow::Yes) also switches monitor, active workspace and global focus. */
	if (rr.openfocused == RuleOn)
		focus = 1;
	else if (rr.openfocused == RuleOff)
		focus = 0;
	else if (nextto)
		focus = (oldwact == parent);
	else {
		Client *ac = (ws->n && ws->sel >= 0 && ws->sel < ws->n)
			? colat(&ws->col[ws->sel], ws->selwin) : NULL;

		/* Smart: don't steal focus from a fullscreen active column. */
		focus = !(ac && ac->fullscreen);
	}
	/* niri Workspace::add_tile only opens a window floating when its pending
	 * sizing mode is normal; a fullscreen request (or open-fullscreen rule)
	 * wins over open-floating and goes into the scrolling layout. */
	isfloat = !c->fullscreen && !(hasmax || rr.openmaximized == RuleOn) &&
	          (rr.openfloating != RuleUnset
		? (rr.openfloating == RuleOn) : shouldfloat(c, ws, c->fullscreen));
	/* niri Workspace::add_tile: tile.restore_to_floating = is_floating. */
	c->restoretofloat = isfloat;

	if (isfloat) {
		c->heightweight = 1.0;
		c->fw = rulesizedim(rr.defaultcolw, m->w, borderoutset(attrs->width, BORDER));
		c->fh = rulesizedim(rr.defaultwinh, m->h, borderoutset(attrs->height, BORDER));
		placeopenedfloat(c, m, ws, parent, nextto, pisfloat, focus);
	} else {
		/* niri add_column(None): after target's active column; NextTo with a
		 * tiled parent: immediately right of the parent's column. */
		if (nextto && parent && !pisfloat)
			at = CLAMP(pcolidx + 1, 0, ws->n);
		else
			at = insertafter(ws);
		if (focus) {
			clearview(&ws->view);
			/* niri prev_offset for activate_prev_column_on_removal */
			if (oldn > 0 && at == oldsel + 1)
				saveview(&ws->temp, c, ws->scroll, oldwin);
			else
				clearview(&ws->temp);
		}
		col = colinsert(ws, c, at);
		if (focus) {
			ws->sel = CLAMP(at, 0, ws->n - 1);
			ws->selwin = 0;
			ws->layer = 0;
			wsclampsel(ws);
		} else {
			ws->sel = CLAMP(at <= oldsel ? oldsel + 1 : oldsel, 0, ws->n - 1);
			ws->selwin = oldwin;
			ws->layer = oldlayer;
			wsclampsel(ws);
		}
		applytiledrules(col, c, &rr);
		if (hasmax && !c->fullscreen)
			col->maximized = 1;
	}
	/* On a background workspace arrange() will not run to publish maximized. */
	syncclientstate(c);

	XChangeProperty(dpy, w, netatoms[NET_FRAME_EXTENTS], XA_CARDINAL, 32,
	                PropModeReplace, (unsigned char *)extents, 4);
	XChangeProperty(dpy, w, wmatoms[WM_STATE], wmatoms[WM_STATE], 32,
	                PropModeReplace, (unsigned char *)wmstate, 2);
	wstail(m);
	if (rr.openfocused == RuleOn) {
		/* ActivateWindow::Yes: activate monitor, workspace and window. */
		if (wsi != m->curws)
			setcurws(m, wsi, 0);
		else
			relayout(m);
	} else if (wasactive && wsfocus(ws) != oldwact) {
		/* niri update_keyboard_focus follows the workspace's active window.
		 * ActivateWindow::No still changes it when the workspace was empty. */
		relayout(m);
	} else {
		if (!wasactive) {
			/* Background target workspace keeps its own active state and view;
			 * global selmon, m->curws and keyboard focus stay put. */
			if (!oldn)
				ws->scroll = 0;
			if (focus || !oldn)
				fitscroll(ws, m);
		}
		setborder(c);
		if (wsi == m->curws)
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
	Client **link, *x;
	int wsi, colidx = 0, winidx = 0, isfloat = 0, wassel = (c == sel);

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
	/* XIDs can be reused: forget transient links to the dying window. */
	for (x = clients; x; x = x->allnext)
		if (x->trans == c->win)
			x->trans = None;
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

	if ((wsi = wsfind(m, c, &colidx, &winidx, &isfloat)) >= 0) {
		ws = &m->ws[wsi];
		if (isfloat) {
			if (ws->temp.win == c)
				clearview(&ws->temp);
			floatdetach(ws, c);
		} else {
			int colgone = colcount(&ws->col[colidx]) == 1;
			int restoretemp = colgone && colidx > 0 && ws->temp.valid &&
			                  ws->temp.win == c && wassel && colidx == ws->sel;
			int tempselwin = ws->temp.selwin, tempscroll = ws->temp.scroll;
			int removedw = (colgone && colidx < ws->sel) ? colwidth(ws, colidx, m) + GAP : 0;
			if (ws->view.win == c)
				clearview(&ws->view);
			if (!restoretemp && (ws->temp.win == c || colidx < ws->sel))
				clearview(&ws->temp);
			wsunlink(ws, colidx, c);
			if (restoretemp) {
				/* niri activate_prev_column_on_removal: back to the previous
				 * column and view offset, then fit if needed. */
				clearview(&ws->temp);
				if (ws->n) {
					ws->sel = colidx - 1;
					ws->selwin = CLAMP(tempselwin, 0,
					    MAX(0, colcount(&ws->col[ws->sel]) - 1));
					wsclampsel(ws);
				}
				ws->layer = 0;
				ws->scroll = tempscroll;
			} else if (removedw) {
				/* Left column closed: shift the view left with the strip so
				 * remaining windows keep their exact screen positions. */
				ws->scroll -= removedw;
			}
			/* niri: tiling empty but floats remain -> focus stays on floating. */
			if (!ws->n && ws->floats)
				ws->layer = 1;
		}
		/* niri remove_window: prune emptied non-current, non-tail workspaces
		 * even when the window closes on a background workspace. */
		wsprune(m, wsi);
	}
	free(c);
	if (shuttingdown)
		return;
	publishclients();
	if (m == selmon || wassel)
		relayout(m);
	else {
		rearrange(m);
		if (wsi >= 0)
			publishdesktops();
	}
}

static void
savefsview(Client *c, Monitor *m)
{
	Workspace *ws;
	int wsi, colidx = 0, isfloat = 0;

	if (!m || (wsi = wsfind(m, c, &colidx, NULL, &isfloat)) < 0 ||
	    wsi != m->curws || c != focused(m))
		return;
	ws = &m->ws[wsi];
	if (!isfloat && ws->col[colidx].maximized)
		return;
	saveview(&ws->view, c, ws->scroll, 0);
}

static void
restorefsview(Client *c, Monitor *m)
{
	Workspace *ws;
	int wsi, scroll;

	if (!m || (wsi = wsfind(m, c, NULL, NULL, NULL)) < 0)
		return;
	ws = &m->ws[wsi];
	if (!ws->view.valid)
		return;
	scroll = ws->view.scroll;
	clearview(&ws->view);
	ws->scroll = scroll;
}

static void fsexpel(Client *c, Monitor *m);

static void
clearfs(Client *c)
{
	Monitor *m = c->mon;

	c->fullscreen = 0;
	syncclientstate(c);
	restorefsview(c, m);
}

static void
setfloatstate(Client *c, int dorefresh)
{
	Monitor *m = c->mon;
	Workspace *ws;
	int wsi, colidx = 0, winidx = 0, isfloat = 0;

	if (!m || (wsi = wsfind(m, c, &colidx, &winidx, &isfloat)) < 0)
		return;
	ws = &m->ws[wsi];
	if (!isfloat) {
		int wasfs = c->fullscreen;

		if (c->fullscreen)
			clearfs(c);
		/* niri toggle_window_floating / stored_or_default_tile_pos: a first
		 * float uses a pos rule if present, otherwise render_pos + (50, 50),
		 * clamped to the work area with top-left precedence. */
		if (!c->fw && c->cw > 0 && c->ch > 0) {
			c->fw = borderoutset(c->cw, c->bw);
			c->fh = borderoutset(c->ch, c->bw);
			if (c->hasfloatpos) {
				applyfloatpos(c, m);
			} else if (wasfs) {
				/* A fullscreen tile's size fills the work area, so clamping
				 * render_pos + (50, 50) lands at the work area's top-left;
				 * the float then takes the default floating size. */
				c->fx = c->cx + 50;
				c->fy = c->cy + 50;
				clampfloatbox(c, m, c->fw, c->fh);
				c->fw = (int)(m->w * FLOATW_PROP);
				c->fh = (int)(m->h * FLOATH_PROP);
				fitfloathints(c);
			} else {
				c->fx = c->cx + 50;
				c->fy = c->cy + 50;
				clampfloatbox(c, m, c->fw, c->fh);
			}
		}
		wsunlink(ws, colidx, c);
		floatattach(ws, c, 1);
	} else {
		int fw = floatdimension(c->fw, c->minw, c->maxw, m->w);
		floatdetach(ws, c);
		c->floating = 0;
		if (ws->n)
			saveview(&ws->temp, c, ws->scroll, ws->selwin);
		else
			clearview(&ws->temp);
		coladd(ws, c, insertafter(ws));
		/* niri FloatingSpace::remove_tile: the new column is fixed to the
		 * floating window's outer width and starts at automatic height. */
		if (fw > 0)
			ws->col[ws->sel].fixedw = fw;
		c->fixedh = 0;
		c->heightweight = 1.0;
	}
	if (dorefresh)
		refresh(m);
}

/* niri keeps multi-tile fullscreen only in tabbed mode: give such a window its
 * own column and never remember where it came from (no restore on unfullscreen). */
static void
fsexpel(Client *c, Monitor *m)
{
	Workspace *ws;
	Column *col, *ncol;
	double prop;
	int fixedw, fullwidth;
	int wsi, colidx = 0, isfloat = 0;

	if ((wsi = wsfind(m, c, &colidx, NULL, &isfloat)) < 0 || isfloat)
		return;
	ws = &m->ws[wsi];
	col = &ws->col[colidx];
	if (colcount(col) < 2)
		return;
	prop = col->prop;
	fixedw = col->fixedw;
	fullwidth = col->fullwidth;
	colunlink(col, c);
	c->fixedh = 0;
	c->heightweight = 1.0;
	/* niri consume_or_expel_window_right: RemovedTile.width and
	 * is_full_width carry the source's underlying width and full-width
	 * flag into the new column; maximized/fullscreen are not carried. */
	coladd(ws, c, colidx + 1);
	ncol = &ws->col[colidx + 1];
	ncol->prop = prop > 0 ? prop : COLW_PROP;
	ncol->fixedw = fixedw;
	ncol->fullwidth = fullwidth;
	ncol->maximized = 0;
}

/* Shared post-state focus/view restoration for fullscreen and maximize
 * changes: neither niri set_fullscreen nor set_maximized activates windows. */
static void
sizingrefresh(Client *c, Monitor *m, Monitor *oldselmon, Workspace *ws, int wsi,
              int cwsact, Client *oldfocus, Client *oldff, Client *selmark,
              int oldlayer)
{
	Client *x;
	int ci, isfl, ffok, winidx = 0, isfloat = 0;

	if (cwsact) {
		/* c keeps being its workspace's active window. */
		if (wsfind(m, c, &ci, &winidx, &isfloat) == wsi) {
			if (isfloat) {
				ws->ffocus = c;
				ws->layer = 1;
			} else {
				ws->sel = ci;
				ws->selwin = winidx;
				ws->layer = 0;
				wsclampsel(ws);
			}
		}
		if (m == oldselmon && wsi == m->curws)
			refresh(m);
		else {
			if (wsi == m->curws)
				rearrange(m);
			else
				fitscroll(ws, m);
			setborder(c);
		}
		return;
	}

	/* Unfocused window changed fullscreen/maximized state: keep the exact
	 * previously focused window active. In particular, when the workspace had
	 * only floats (layer 0 with no columns) and the unfocused float unfullscreened
	 * into a new column, the floating focus must stay on its float. */
	if (selmark && wsfind(m, selmark, &ci, NULL, &isfl) == wsi && !isfl)
		selcolumn(ws, ci);
	else {
		ws->sel = CLAMP(ws->sel, 0, MAX(0, ws->n - 1));
		wsclampsel(ws);
	}
	if (oldff) {
		ffok = 0;
		for (x = ws->floats; x; x = x->next)
			if (x == oldff) {
				ffok = 1;
				break;
			}
		if (ffok)
			ws->ffocus = oldff;
	}
	ws->layer = (oldlayer && ws->ffocus) ? 1 : 0;
	if (oldfocus && wsfind(m, oldfocus, &ci, &winidx, &isfl) == wsi) {
		if (isfl) {
			ws->ffocus = oldfocus;
			ws->layer = 1;
		} else {
			ws->sel = ci;
			ws->selwin = winidx;
			ws->layer = 0;
			wsclampsel(ws);
		}
	}
	if (m == oldselmon && wsi == m->curws)
		refresh(m);
	else if (wsi == m->curws)
		rearrange(m);
	else
		fitscroll(ws, m);
	if (!(m == oldselmon && wsi == m->curws)) {
		setborder(c);
		if (sel)
			setborder(sel);
	}
}

/* Snapshot workspace-local active state before a sizing-mode change. */
static void
sizingsnapshot(Workspace *ws, Client *c, Client **oldfocus, Client **oldff,
               Client **selmark, int *oldlayer, int *cwsact)
{
	int oldsel = ws->sel;

	*oldfocus = wsfocus(ws);
	*cwsact = (c == *oldfocus);
	*oldff = ws->ffocus;
	*oldlayer = ws->layer;
	*selmark = NULL;
	if (oldsel >= 0 && oldsel < ws->n) {
		*selmark = colat(&ws->col[oldsel], ws->col[oldsel].selwin);
		if (*selmark == c)
			*selmark = (*selmark)->next;
	}
}

/* niri workspace.rs set_fullscreen: restore_to_floating is a single per-tile
 * flag set when a Normal window transitions to Fullscreen (true if it was
 * floating before the transition, false otherwise). Unfullscreening floats
 * the window only when neither fullscreen nor maximized would remain. */
static void
setfullscreen(Client *c, int on)
{
	Monitor *m = c->mon, *oldselmon = selmon;
	Workspace *ws;
	Client *oldfocus, *oldff, *selmark = NULL;
	int wsi, colidx = 0, isfloat = 0, oldlayer, cwsact;
	int restorefloat = 0, wasnormal;

	if (!m || on == c->fullscreen)
		return;
	if ((wsi = wsfind(m, c, &colidx, NULL, &isfloat)) < 0)
		return;
	ws = &m->ws[wsi];
	sizingsnapshot(ws, c, &oldfocus, &oldff, &selmark, &oldlayer, &cwsact);

	if (on) {
		if (isfloat) {
			restorefloat = 1;
			setfloatstate(c, 0);
			if (wsfind(m, c, &colidx, NULL, &isfloat) < 0 || isfloat)
				return;
			ws = &m->ws[wsi];
		}
		wasnormal = !c->fullscreen && !clientismaximized(c);
		savefsview(c, m);
		fsexpel(c, m);
		ws = &m->ws[wsi];
		c->fullscreen = 1;
		if (wasnormal)
			c->restoretofloat = restorefloat;
		syncclientstate(c);
	} else if (c->fullscreen && !ws->col[colidx].maximized &&
	           c->restoretofloat) {
		/* Unfullscreen and float in one call (also for normal-height share). */
		clearfs(c);
		setfloatstate(c, 0);
	} else {
		clearfs(c);
	}

	sizingrefresh(c, m, oldselmon, ws, wsi, cwsact, oldfocus, oldff, selmark, oldlayer);
}

/* niri workspace.rs set_maximized: a Normal window maximizing from floating
 * gets restore_to_floating = true; unmaximizing floats it only when its
 * pending sizing mode is Maximized (i.e. not fullscreen) and the flag holds. */
static void
setmaximized(Client *c, int on)
{
	Monitor *m = c->mon, *oldselmon = selmon;
	Workspace *ws;
	Client *oldfocus, *oldff, *selmark = NULL;
	Column *col;
	int wsi, colidx = 0, isfloat = 0, oldlayer, cwsact;
	int wasmax, wasnormal, restorefloat = 0;

	if (!m || (wsi = wsfind(m, c, &colidx, NULL, &isfloat)) < 0)
		return;
	wasmax = clientismaximized(c);
	if (on == wasmax)
		return;
	ws = &m->ws[wsi];
	sizingsnapshot(ws, c, &oldfocus, &oldff, &selmark, &oldlayer, &cwsact);

	if (on) {
		if (isfloat) {
			restorefloat = 1;
			setfloatstate(c, 0);
			if (wsfind(m, c, &colidx, NULL, &isfloat) < 0 || isfloat)
				return;
			ws = &m->ws[wsi];
		}
		wasnormal = !c->fullscreen && !clientismaximized(c);
		savefsview(c, m);
		fsexpel(c, m);
		if (wsfind(m, c, &colidx, NULL, &isfloat) < 0 || isfloat)
			return;
		ws = &m->ws[wsi];
		col = &ws->col[colidx];
		col->maximized = 1;
		if (wasnormal)
			c->restoretofloat = restorefloat;
	} else if (c->fullscreen) {
		/* pending_sizing_mode() is Fullscreen, not Maximized: only clear
		 * is_pending_maximized; restoretofloat applies on unfullscreen. */
		ws->col[colidx].maximized = 0;
	} else {
		/* pending_sizing_mode() is Maximized here. */
		if (c->restoretofloat) {
			ws->col[colidx].maximized = 0;
			clearfs(c);
			setfloatstate(c, 0);
		} else {
			ws->col[colidx].maximized = 0;
			restorefsview(c, m);
		}
	}
	syncclientstate(c);
	sizingrefresh(c, m, oldselmon, ws, wsi, cwsact, oldfocus, oldff, selmark, oldlayer);
}

/* ---- height calculation & actions ------------------------------------ */

static void
autosonly(Column *col)
{
	Client *x;

	/* Only the ratios of the weights matter, so use the current outer heights. */
	for (x = col->c; x; x = x->next) {
		x->heightweight = MAX(1, borderoutset(x->ch, BORDER));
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
	h = MIN(h, avail - others);
	/* niri set_window_height clamps against the window's height hints. */
	if (c->maxh)
		h = MIN(h, borderoutset(c->maxh, BORDER));
	if (c->minh)
		h = MAX(h, borderoutset(c->minh, BORDER));
	c->fixedh = MAX(MINWIN, h);
}

static int
focusfloat(int dx, int dy)
{
	Monitor *m = selmon;
	Workspace *ws;
	Client *f, *best = NULL;
	long along, bestalong = 0;
	int curx, cury;

	if (!m || !(ws = &m->ws[m->curws])->layer || !ws->ffocus)
		return 0;
	curx = ws->ffocus->fx + ws->ffocus->fw / 2;
	cury = ws->ffocus->fy + ws->ffocus->fh / 2;
	for (f = ws->floats; f; f = f->next) {
		int midx = f->fx + f->fw / 2, midy = f->fy + f->fh / 2;
		if (f == ws->ffocus)
			continue;
		/* niri focus_directional: minimum axial distance > 0 along direction. */
		along = dx ? (long)(midx - curx) * dx : (long)(midy - cury) * dy;
		if (along <= 0)
			continue;
		if (!best || along < bestalong) {
			best = f;
			bestalong = along;
		}
	}
	if (!best)
		return 0;
	ws->ffocus = best;
	floatmovetohead(ws, best);
	floatraisedescendants(ws, best);
	clearviews(ws);
	applyfocus(m);
	raisefloats(m);
	return 1;
}

/* move the focused tiled column; a floating window is a window, not a column */
static int
transfercol(Workspace *srcws, Monitor *dstmon, Workspace *dstws)
{
	Column col, *dstcol;
	Client *c;
	int selwin, at;

	if (!srcws->n || (srcws->layer && srcws->ffocus))
		return 0;
	col = srcws->col[srcws->sel];
	selwin = srcws->selwin;
	wsdelcol(srcws, srcws->sel);
	clearviews(srcws);
	/* niri add_column(None, ...): insert right after target's active column */
	at = insertafter(dstws);
	dstcol = wsinscol(dstws, at);
	*dstcol = col;
	for (c = dstcol->c; c; c = c->next)
		c->mon = dstmon;
	dstws->sel = at;
	dstws->selwin = selwin;
	wsclampsel(dstws);
	dstws->layer = 0;
	clearviews(dstws);
	return 1;
}

/* move the focused window (a floating window counts as a window) */
static int
transferwin(Workspace *srcws, Monitor *dstmon, Workspace *dstws)
{
	Column *col;
	Client *c;
	int at;

	if (srcws->ffocus && (srcws->layer || !srcws->n)) {
		c = srcws->ffocus;
		floatdetach(srcws, c);
		c->mon = dstmon;
		/* niri keeps the floating position fraction of the work area, so a
		 * move to another output re-places it proportionally. */
		floatrecompute(c, floatdimension(c->fw, c->minw, c->maxw, dstmon->w),
		               floatdimension(c->fh, c->minh, c->maxh, dstmon->h));
		floatattach(dstws, c, 1);
		clearviews(dstws);
		return 1;
	}
	if (!srcws->n)
		return 0;
	col = &srcws->col[srcws->sel];
	if (!(c = colat(col, srcws->selwin)))
		return 0;
	if (c->fullscreen)
		return transfercol(srcws, dstmon, dstws);
	{
		/* niri move_to_workspace: the new column inherits RemovedTile.width
		 * and is_full_width (and window maximized state), while its height
		 * starts automatic. */
		double wprop = col->prop;
		int wfixed = col->fixedw;
		int wasmax = col->maximized, wasfw = col->fullwidth;
		Column *ncol;

		wsunlink(srcws, srcws->sel, c);
		clearviews(srcws);
		c->mon = dstmon;
		at = insertafter(dstws);
		coladd(dstws, c, at);
		ncol = &dstws->col[dstws->sel];
		ncol->prop = wprop > 0 ? wprop : COLW_PROP;
		ncol->fixedw = wfixed;
		ncol->maximized = wasmax;
		ncol->fullwidth = wasfw;
		c->fixedh = 0;
		c->heightweight = 1.0;
	}
	clearviews(dstws);
	return 1;
}

static void
movemon(int dx, int dy, int window)
{
	Monitor *m = selmon, *target;
	Workspace *srcws, *dstws;
	int moved;

	if (!m || !(target = mondir(m, dx, dy)) || target == m)
		return;
	srcws = &m->ws[m->curws];
	dstws = &target->ws[target->curws];
	moved = window ? transferwin(srcws, target, dstws)
	               : transfercol(srcws, target, dstws);
	if (!moved)
		return;
	wstail(target);
	relayout(m);
	relayout(target);
}

static void
movetows(int target, int window)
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
	moved = window ? transferwin(srcws, m, dstws)
	               : transfercol(srcws, m, dstws);
	if (!moved)
		return;
	setcurws(m, target, window ? 0 : (target < old && !dstws->layer));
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
		spawnprog(a->v);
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
	setcurws(selmon, a->i, 0);
}

static void
movecoltows(const Arg *a)
{
	movetows(a->i, 0);
}

static void
stepcoltows(const Arg *a)
{
	if (selmon)
		movetows(selmon->curws + a->i, 0);
}

static void
movewintows(const Arg *a)
{
	movetows(a->i, 1);
}

static void
stepwintows(const Arg *a)
{
	if (selmon)
		movetows(selmon->curws + a->i, 1);
}

static void
focusmon(const Arg *a)
{
	Monitor *t = selmon ? mondir(selmon, a->d.x, a->d.y) : NULL;

	if (t)
		relayout(t);
}

static void
sendcolmon(const Arg *a)
{
	movemon(a->d.x, a->d.y, 0);
}

static void
sendwinmon(const Arg *a)
{
	movemon(a->d.x, a->d.y, 1);
}

static void
togglefloat(const Arg *a)
{
	if (sel)
		setfloatstate(sel, 1);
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
		selcolumn(ws, ws->sel + dir);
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
		wsclampsel(ws);
		refresh(m);
		return;
	}
	if (CROSS_EDGE && m->curws + dir >= 0 && m->curws + dir < m->nws)
		setcurws(m, m->curws + dir, dir < 0);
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
		floatsavepos(sel, sel->mon, sel->fx, sel->fy);
		arrange(m);
		return;
	}
	ws = &m->ws[m->curws];
	if (!ws->n)
		return;
	if (ws->sel + dir < 0 || ws->sel + dir >= ws->n) {
		if (CROSS_EDGE)
			movemon(dir, 0, 0);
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
		floatsavepos(sel, sel->mon, sel->fx, sel->fy);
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
		wsclampsel(ws);
		refresh(m);
		return;
	}
	if (!CROSS_EDGE || (target = m->curws + dir) < 0 || target >= m->nws)
		return;
	movetows(target, 1);
}

static void
stepws(const Arg *a)
{
	Monitor *m = selmon;

	if (m && m->curws + a->i >= 0 && m->curws + a->i < m->nws)
		setcurws(m, m->curws + a->i, a->i < 0);
}

static void
consumeexpel(const Arg *a)
{
	Monitor *m = selmon;
	Workspace *ws;
	Column *col;
	Client *c;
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
		/* multi-window column: expel the focused window into its own column
		 * with the source column's underlying width and is_full_width, like
		 * niri RemovedTile.width / is_full_width. The new column is never
		 * itself maximized or fullscreen. */
		Column src = *col, *ncol;
		double prop = src.prop;
		int fixedw = src.fixedw, fullwidth = src.fullwidth;

		dst = dir < 0 ? ci : ci + 1;
		clearviews(ws);
		if (dir > 0)
			saveview(&ws->temp, c, ws->scroll, ws->selwin);
		colunlink(col, c);
		c->fixedh = 0;
		c->heightweight = 1.0;
		colinsert(ws, c, dst);
		ncol = &ws->col[dst];
		ncol->prop = prop > 0 ? prop : COLW_PROP;
		ncol->fixedw = fixedw;
		ncol->fullwidth = fullwidth;
		ws->sel = dst;
		ws->selwin = 0;
	} else {
		/* lone window: consume it at the bottom of the adjacent column */
		dst = ci + dir;
		if (dst < 0 || dst >= ws->n)
			return;
		/* niri Column::add_tile_at clears fullscreen/maximized on a
		 * non-tabbed target column instead of refusing the merge. */
		clearcolsizing(&ws->col[dst]);
		/* niri restores the previous column's view when the new right-hand
		 * column (just opened) is consumed back to the left. */
		if (dir < 0 && ci > 0 && ws->temp.valid && ws->temp.win == c) {
			restoreprev = 1;
			prevscroll = ws->temp.scroll;
		}
		clearviews(ws);
		colunlink(col, c);
		c->fixedh = 0;
		c->heightweight = 1.0;
		collink(&ws->col[dst], c, colcount(&ws->col[dst]));
		wsdelcol(ws, ci);
		ws->sel = dir < 0 ? ci - 1 : ci;
		ws->selwin = colcount(&ws->col[ws->sel]) - 1;
		wsclampsel(ws);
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
		/* niri set_column_width works while fullscreen: current is
		 * Proportion(1.) when is_full_width or maximized, else the underlying
		 * ColumnWidth (untouched by fullscreen). Resizing clears full-width
		 * and maximized, and takes effect after unfullscreen. */
		double full = (double)colfull(m);
		double cur, minprop = ((double)MINCOLW + GAP) / full;

		if (col->fullwidth || col->maximized)
			cur = 1.0;
		else if (col->fixedw > 0)
			cur = ((double)col->fixedw + GAP) / full;
		else
			cur = col->prop;
		col->fixedw = 0;
		col->maximized = 0;
		col->fullwidth = 0;
		col->prop = CLAMP(
			(double)roundi((cur + dw * RESIZE_PROP) / RESIZE_PROP) * RESIZE_PROP,
			minprop, 1.0);
	}
	if (dh) {
		int avail = viewheight(m);
		int cur = c->fixedh ? c->fixedh : borderoutset(c->ch, c->bw);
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

	/* niri switch_focus_floating_tiling: require both layers non-empty. */
	if (!selmon || !(ws = &selmon->ws[selmon->curws])->ffocus || !ws->n)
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

	if (!m || !(ws = &m->ws[m->curws])->n || (ws->layer && ws->ffocus) || !sel)
		return;
	if (sel->floating)
		return;
	/* Mod+e is niri toggle_full_width (maximize-column): toggles is_full_width
	 * on the column and never expels a tile. If is_pending_maximized is set,
	 * it acts as unmaximize (Column::toggle_full_width), bypassing
	 * set_maximized so restore_to_floating is neither applied nor cleared. */
	col = &ws->col[ws->sel];
	if (col->maximized) {
		col->maximized = 0;
		col->fullwidth = 0;
		restorefsview(sel, m);
	} else if (col->fullwidth) {
		col->fullwidth = 0;
		restorefsview(sel, m);
	} else {
		savefsview(sel, m);
		col->fullwidth = 1;
	}
	syncclientstate(sel);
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
	Monitor *m = c->mon;
	Workspace *ws = NULL;
	Column *col = NULL;
	Client *prev;

	if (!m)
		return;
	if (e->button == MOUSE_FLOAT) {
		focusclient(c, 0);
		setfloatstate(c, 1);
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
		focusclient(c, 1);
	}
	if (!c->floating) {
		ws = &m->ws[m->curws];
		if (c->fullscreen || !ws->n)
			return;
		col = &ws->col[ws->sel];
	}
	mouse.client = c;
	mouse.startx = e->x_root;
	mouse.starty = e->y_root;
	mouse.edgedx = edgeat(e->x_root, c->gx, c->gw);
	mouse.edgedy = edgeat(e->y_root, c->gy, c->gh);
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
			c->fixedh = borderoutset(c->ch, BORDER);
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
		floatsavepos(mouse.client, mouse.client->mon,
		             mouse.client->fx, mouse.client->fy);
	} else if (mouse.client->floating) {
		mouse.client->fw = mouse.floatw + mouse.edgedx * dx;
		mouse.client->fh = mouse.floath + mouse.edgedy * dy;
		fitfloathints(mouse.client);
		if (mouse.edgedx < 0) {
			mouse.client->fx = mouse.floatx + mouse.floatw - mouse.client->fw;
		}
		if (mouse.edgedy < 0) {
			mouse.client->fy = mouse.floaty + mouse.floath - mouse.client->fh;
		}
		floatsavepos(mouse.client, mouse.client->mon,
		             mouse.client->fx, mouse.client->fy);
	} else {
		Workspace *ws;
		Column *col;
		int wsi, colidx = 0, isfloat = 0;

		wsi = wsfind(m, mouse.client, &colidx, NULL, &isfloat);
		if (wsi < 0 || wsi != m->curws || isfloat ||
		    colidx >= m->ws[wsi].n) {
			mouse.active = 0;
			return;
		}
		ws = &m->ws[wsi];
		col = &ws->col[colidx];
		if (mouse.edgedx) {
			int oldw = colwidth(ws, colidx, m), neww;
			setcolwidth(col, m, mouse.colw + mouse.edgedx * dx);
			neww = colwidth(ws, colidx, m);
			if (mouse.edgedx < 0)
				ws->scroll += neww - oldw;
		}
		if (mouse.edgedy)
			setwinheight(m, col, mouse.client, mouse.winh + mouse.edgedy * dy);
	}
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
			focusclient(c, 1);
		if (e->xbutton.window != root) {
			XAllowEvents(dpy, ReplayPointer, CurrentTime);
			XSync(dpy, False);
		}
		break;
	case MotionNotify:
		if (mouse.active) {
			XEvent next;
			int rx = e->xmotion.x_root, ry = e->xmotion.y_root;

			/* Coalesce queued motion events so one dragupdate runs per frame. */
			while (XCheckTypedEvent(dpy, MotionNotify, &next)) {
				rx = next.xmotion.x_root;
				ry = next.xmotion.y_root;
			}
			dragupdate(rx, ry);
		}
		break;
	case ButtonRelease:
		if (mouse.active && (e->xbutton.button == MOUSE_RESIZE ||
		              e->xbutton.button == MOUSE_MOVE)) {
			mouse.active = 0;
			mouse.client = NULL;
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
			            GrabModeAsync, GrabModeAsync, None, movecursor);
		if (MOUSE_RESIZE)
			XGrabButton(dpy, MOUSE_RESIZE, MODKEY | mods[j], root, True,
			            PointerMotionMask | ButtonReleaseMask,
			            GrabModeAsync, GrabModeAsync, None, resizecursor);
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
		rearrange(c->mon);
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
	if (ev->value_mask & CWWidth) {
		c->fw = borderoutset(ev->width, BORDER);
	}
	if (ev->value_mask & CWHeight) {
		c->fh = borderoutset(ev->height, BORDER);
	}
	if (ev->value_mask & CWX) {
		c->fx = c->gx + ev->x;
	}
	if (ev->value_mask & CWY) {
		c->fy = c->gy + ev->y;
	}
	if (ev->value_mask & (CWX | CWY))
		floatsavepos(c, c->mon, c->fx, c->fy);
	fitfloathints(c);
	rearrange(c->mon);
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
		rearrange(c->mon);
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

		if (desktopfind(ev->data.l[0], &target, &local))
			setcurws(target, local, 0);
		return;
	}
	if (!c)
		return;
	if (ev->message_type == netatoms[NET_CLOSE_WINDOW]) {
		closewin(c->win);
	} else if (ev->message_type == netatoms[NET_WM_STATE]) {
		Atom a1 = (Atom)ev->data.l[1], a2 = (Atom)ev->data.l[2];
		int act = (int)ev->data.l[0];
		int wantmax = a1 == netatoms[NET_WM_STATE_MAXIMIZED_VER] ||
		              a2 == netatoms[NET_WM_STATE_MAXIMIZED_VER] ||
		              a1 == netatoms[NET_WM_STATE_MAXIMIZED_HOR] ||
		              a2 == netatoms[NET_WM_STATE_MAXIMIZED_HOR];
		int wantfull = a1 == netatoms[NET_WM_STATE_FULLSCREEN] ||
		               a2 == netatoms[NET_WM_STATE_FULLSCREEN];

		if (wantmax || wantfull) {
			int max = act == 1 ? 1 : act == 0 ? 0 : !clientismaximized(c);
			int full = act == 1 ? 1 : act == 0 ? 0 : !c->fullscreen;
			/* Adding: maximize first, then fullscreen; removing: reverse. */
			if (act == 0) {
				if (wantfull)
					setfullscreen(c, full);
				if (wantmax)
					setmaximized(c, max);
			} else {
				if (wantmax)
					setmaximized(c, max);
				if (wantfull)
					setfullscreen(c, full);
			}
		}
	} else if (ev->message_type == netatoms[NET_ACTIVE_WINDOW] &&
	           (ev->data.l[0] == 2 ||
	            (ev->data.l[1] && (Time)ev->data.l[1] >= lastinput))) {
		focusclient(c, 1);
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
		[NET_WM_STATE_MAXIMIZED_VER] = "_NET_WM_STATE_MAXIMIZED_VER",
		[NET_WM_STATE_MAXIMIZED_HOR] = "_NET_WM_STATE_MAXIMIZED_HOR",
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
	typedef struct {
		XWindowAttributes attrs;
		int valid, type, istrans, viewable;
	} ScanWin;
	unsigned int i, count;
	Window dummyroot, parent, trans, *children = NULL;
	ScanWin *wins = NULL;

	if (!XQueryTree(dpy, root, &dummyroot, &parent, &children, &count))
		return;
	if (count && !(wins = calloc(count, sizeof *wins)))
		die("out of memory");

	/* Query attributes, window type and transient hint once per window. */
	for (i = 0; i < count; i++) {
		ScanWin *s = &wins[i];

		s->valid = XGetWindowAttributes(dpy, children[i], &s->attrs) &&
		           !s->attrs.override_redirect;
		if (!s->valid)
			continue;
		s->viewable = (s->attrs.map_state == IsViewable ||
		               getstate(children[i]) == IconicState);
		if (!s->viewable)
			continue;
		s->type = docktype(children[i]);
		s->istrans = XGetTransientForHint(dpy, children[i], &trans) ? 1 : 0;
		updatestruts(children[i], 0);
		if (s->type) {
			mapdock(children[i], s->type);
			continue;
		}
		if (!s->istrans)
			manage(children[i], &s->attrs);
	}
	for (i = 0; i < count; i++) {
		ScanWin *s = &wins[i];

		if (s->valid && s->viewable && !s->type && s->istrans)
			manage(children[i], &s->attrs);
	}
	free(wins);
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
	sigact.sa_handler = sigchld;
	sigaction(SIGCHLD, &sigact, NULL);
	sigemptyset(&termact.sa_mask);
	termact.sa_flags = 0;
	termact.sa_handler = sighandler;
	sigaction(SIGINT, &termact, NULL);
	sigaction(SIGTERM, &termact, NULL);
	sigaction(SIGHUP, &termact, NULL);
	/* Hold termination signals outside pselect so a signal arriving between
	 * checking running and waiting cannot be missed (poll(..., -1) race). */
	sigemptyset(&termsig);
	sigaddset(&termsig, SIGINT);
	sigaddset(&termsig, SIGTERM);
	sigaddset(&termsig, SIGHUP);
	sigprocmask(SIG_BLOCK, &termsig, &termoldmask);
	XSetErrorHandler(xerrorstart);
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
	resizecursor = XCreateFontCursor(dpy, XC_sizing);
	movecursor = XCreateFontCursor(dpy, XC_fleur);
	rootattr.cursor = XCreateFontCursor(dpy, XC_left_ptr);
	rootattr.event_mask = ROOTMASK;
	XChangeWindowAttributes(dpy, root, CWEventMask | CWCursor, &rootattr);
	grabbinds();
	XSync(dpy, False);
	XSetErrorHandler(xerror);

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

	shuttingdown = 1;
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
	XFreeCursor(dpy, resizecursor);
	XFreeCursor(dpy, movecursor);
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
		XFlush(dpy);
		if (running) {
			fd_set rfds;
			int xfd = ConnectionNumber(dpy);

			FD_ZERO(&rfds);
			FD_SET(xfd, &rfds);
			if (pselect(xfd + 1, &rfds, NULL, NULL, NULL, &termoldmask) < 0 &&
			    errno != EINTR)
				break;
		}
	}
	sigprocmask(SIG_SETMASK, &termoldmask, NULL);
	cleanup();
	return 0;
}
