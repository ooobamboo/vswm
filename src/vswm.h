/* vswm.h: shared types and window-manager state. */
#ifndef VSWM_SRC_VSWM_H
#define VSWM_SRC_VSWM_H

#include <regex.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <X11/Xlib.h>

enum { CENTER_NEVER = 0, CENTER_ALWAYS, CENTER_ON_OVERFLOW };

enum {
	MAX_WS = 16,
	MAX_MON = 8,
	MAX_DESK = MAX_MON * MAX_WS,
	N_STRUT = 8,
	KEYDOWN_SIZE = 256,
	BUTTON_6 = 6,
	BUTTON_7 = 7,
	BUTTON_8 = 8,
	BUTTON_9 = 9,
	POLL_INTERVAL_MS = 500,
	MAX_TOKEN = 64,
	ROOT_EVENT_MASK = SubstructureRedirectMask | SubstructureNotifyMask
		| StructureNotifyMask | KeyPressMask | KeyReleaseMask,
};

struct vswm;
union arg;

typedef void (*action_func)(struct vswm *wm, const union arg *a);
typedef void (*signal_handler)(int sig);

union arg {
	int i;
	struct {
		int x, y;
	} d;
	const char *const *v;
};

struct bind {
	unsigned int mod;
	KeySym ks;
	action_func func;
	union arg arg;
	bool norepeat;
};

struct button_bind {
	unsigned int mod;
	unsigned int button;
	action_func func;
	union arg arg;
	unsigned int cooldown_ms;	/* niri cooldown-ms for wheel/button */
};

/* Runtime-adjustable scalar and colour settings (defaults built in
 * config.c, overridable from the runtime config file). */
struct cfg {
	unsigned int modkey;
	int gap, border, fs_border;
	int strut[4];		/* niri layout.struts: left, right, top, bottom */
	int center_focused_column;	/* CENTER_* */
	double colw_prop;
	double resize_prop;
	bool cross_edge;
	bool warp_mouse_to_focus;
	int move_step;
	unsigned int mouse_float, mouse_move, mouse_resize;
	int drag_start_px;
	char hint_color[64];
	int hint_alpha;
	int drag_scroll_trigger, drag_scroll_delay, drag_scroll_fps;
	double drag_scroll_speed;
	char colorfocus[64], colorinactive[64], colornormal[64];
	char colorurgent[64];
	bool auto_reload;
};

/* Window rules. */
enum { RULE_UNSET = 0, RULE_OFF, RULE_ON };
enum { SIZE_UNSET = 0, SIZE_AUTO, SIZE_PROPORTION, SIZE_FIXED };
enum {
	DOCK_TYPE = 1,
	DESKTOP_TYPE = 2,
	DIALOG_TYPE = 4,
	UTILITY_TYPE = 8,
};
enum { WM_PROTOCOLS, WM_DELETE_WINDOW, WM_TAKE_FOCUS, WM_STATE, WM_COUNT };
enum {
	NET_SUPPORTED, NET_CLIENT_LIST, NET_ACTIVE_WINDOW, NET_WM_STATE,
	NET_WM_STATE_FULLSCREEN, NET_WM_STATE_MAXIMIZED_VERT,
	NET_WM_STATE_MAXIMIZED_HORZ, NET_WM_WINDOW_TYPE,
	NET_WM_WINDOW_TYPE_DOCK, NET_WM_WINDOW_TYPE_DESKTOP,
	NET_WM_WINDOW_TYPE_DIALOG, NET_WM_WINDOW_TYPE_UTILITY,
	NET_SUPPORTING_WM_CHECK, NET_WM_NAME, NET_UTF8, NET_WORKAREA,
	NET_FRAME_EXTENTS, NET_WM_STRUT, NET_WM_STRUT_PARTIAL,
	NET_NUMBER_OF_DESKTOPS, NET_CURRENT_DESKTOP, NET_DESKTOP_NAMES,
	NET_DESKTOP_VIEWPORT, NET_WM_DESKTOP, NET_CLOSE_WINDOW, NET_COUNT
};
enum {
	RULE_FLOAT = 1 << 0,
	RULE_TILED = 1 << 1,
	RULE_FULLSCREEN = 1 << 2,
	RULE_NO_FULLSCREEN = 1 << 3,
	RULE_MAXIMIZED = 1 << 4,
	RULE_NO_MAXIMIZED = 1 << 5,
	RULE_FOCUS = 1 << 6,
	RULE_NO_FOCUS = 1 << 7,
	RULE_MAXIMIZED_TO_EDGES = 1 << 8,
	RULE_NO_MAXIMIZED_TO_EDGES = 1 << 9,
};

struct rule_size {
	int kind;
	double value;
};

/* Opening rule row: class, title, flags, workspace, monitor, width,
 * height, pos. */
struct rule {
	const char *class;	/* POSIX ERE; NULL matches any */
	const char *title;
	int flags;		/* RULE_FLOAT, RULE_TILED, ... */
	int workspace;		/* 0 = current; else 1-based */
	int monitor;		/* 0 = current; else 1-based */
	double width;		/* 0 = default; -1 = auto; <=1 share */
	double height;		/* >1 = pixels */
	const char *pos;	/* "anchor x y" or NULL */
};

struct rule_regex {
	bool hasclass, hastitle;
	regex_t class, title;
};

struct compiled_rule {
	struct rule_regex re;
	bool disabled;
	bool haspos;
	int floatrel, floatx, floaty;
};

struct win_id {
	char *instance, *class, *title;
};

struct resolved_rules {
	/* Tri-state rules: RULE_UNSET / RULE_OFF / RULE_ON. */
	int openfloating, openfullscreen, openmaximized, openfocused;
	int openmaximized_to_edges;
	int openws, openmon;
	struct rule_size defaultcolw, defaultwinh;
	bool hasfloatpos;
	int floatrel;
	int floatx, floaty;
};

struct client {
	Window win, frame;
	Window trans;		/* WM_TRANSIENT_FOR parent, None if unset */
	struct client *next;	/* next client in column or floating list */
	struct client *allnext;	/* next client in global mapping-order list */
	struct monitor *mon;
	bool floating, fullscreen, hidden, takefocus, takeinput, urgent;
	bool restoretofloat;	/* niri tile.restore_to_floating */
	int fx, fy, fw, fh;	/* logical float box (outer) */
	int reqw, reqh;		/* preferred/last normal outer size */
	double fposx, fposy;	/* float position as fraction of work area */
	int minw, minh, maxw, maxh;
	bool hasfloatpos;
	int floatrel, floatx, floaty;
	/* Placed client geometry (root-relative outer). */
	int cx, cy, cw, ch, bw;
	int gx, gy, gw, gh;	/* placed frame geometry (clipped) */
	int fixedh;		/* hand-set outer height (0 = automatic) */
	double heightweight;	/* automatic height weight */
	long desktop;		/* last published _NET_WM_DESKTOP index */
	unsigned long bordercol;	/* cached border pixel, ~0UL = unset */
	/* Last synced managed WM_STATE flags. */
	bool statevalid, statemax, statefull;
};

struct column {
	struct client *c;
	double prop;		/* underlying ColumnWidth proportion */
	int fixedw;		/* underlying fixed width (0 = use prop) */
	bool fullwidth;		/* niri is_full_width */
	bool maximized;		/* niri is_pending_maximized */
	int selwin;		/* remembered focused window in this column */
};

struct saved_view {
	struct client *win;
	int scroll, selwin;
	bool valid;
};

struct workspace {
	struct column *col;	/* columns in left-to-right order */
	struct client *floats;	/* floating-layer stack */
	struct client *ffocus;	/* floating window receiving float focus */
	struct saved_view view;	/* saved offset for fullscreen/unfullscreen */
	struct saved_view temp;	/* newly opened column view */
	int n, sel, selwin;	/* column count, focused column/window */
	int scroll, layer;	/* horizontal offset, 0 = tiling, 1 = floats */
	int prevsel;		/* previously activated column */
	int cap;		/* allocated column slots */
};

struct monitor {
	int x, y, w, h;		/* work area (head box minus struts) */
	int headx, heady, headw, headh;	/* raw head box from Xinerama */
	struct workspace ws[MAX_WS];
	int nws, curws;
};

struct dock_win {
	Window w;
	int x, y, width, height;	/* root-relative geometry */
	bool hidden, pending;
};

struct dock_strut {
	Window w;
	int strut[12];
	bool partial;
};

struct mouse_state {
	struct client *client;
	bool active, moving;
	int startx, starty, edgedx, edgedy;
	int floatx, floaty, floatw, floath;
	int colw, winh;
};

struct float_anchor {
	const char *name;
	signed char hx, hy;	/* -1 = start, 0 = center, 1 = end */
};

enum { IM_IDLE = 0, IM_STARTING, IM_MOVING };
enum { IM_NEWCOL = 0, IM_INCOL };

struct imove_state {
	int state;
	struct client *c;
	unsigned int button;
	struct monitor *srcmon;
	int srcwsi;
	int startx, starty, curx, cury;
	double rx, ry;		/* pointer ratio inside window outer frame */
	int ow, oh;		/* dragged frame outer size */
	double prop;		/* original column width for NewColumn drop */
	int fixedw;
	bool fullwidth;
	struct monitor *tmon;	/* target monitor under pointer */
	int poskind, p1, p2;	/* NewColumn(p1) or InColumn(p1, p2) */
	int hx, hy, hw, hh;	/* hint outline rectangle */
	bool hinton;
	bool inzone;		/* pointer inside edge-scroll trigger zone */
	double scroll_f;	/* fractional view scroll accumulator */
	uint64_t zone_since;	/* monotonic us when non-zero zone entered */
	uint64_t lasttick, due;	/* last auto-scroll step and next due us */
	uint64_t tick_us;	/* auto-scroll frame period */
	bool stack_dirty;	/* re-raise frame / re-stack hint */
	bool dropfloat;		/* drop as floating (niri toggle in move) */
	Window hintwin;
	Colormap hintcmap;
	bool hintcreated, hintmapped;
	bool hintgeomvalid;
	int hlastx, hlasty, hlasthw, hlasthh;
	Atom opacityatom;
};

struct file_sig {
	bool exists;
	int64_t mtime_s;
	int64_t mtime_ns;
	int64_t size;
	uint64_t ino;
};

struct config_state {
	char *path;
	bool wm_ready;
	struct file_sig last_sig, pend_sig;
	bool pend_valid;
	uint64_t next_poll_ms;
};

/* All window-manager state lives here and is passed explicitly. */
struct vswm {
	Display *dpy;
	const char *argv0;
	Window root, checkwin;
	int screen;
	bool shuttingdown, running;
	bool autorep, keydown[KEYDOWN_SIZE];
	sigset_t termsig, termoldmask;
	Colormap cmap;
	int nmons;
	struct monitor mons[MAX_MON];
	struct monitor *selmon;
	struct client *clients, *sel;
	Cursor resizecursor, movecursor;
	unsigned int numlockmask;
	unsigned long colfocus, colinactive, colnormal, colurgent, colhint;
	Time lastinput;
	Atom wmatoms[WM_COUNT], netatoms[NET_COUNT];
	struct mouse_state mouse;
	struct dock_win dockwins[N_STRUT];
	size_t ndockwins;
	struct dock_strut docks[N_STRUT];
	size_t ndocks;
	struct cfg cfg;
	struct bind *keys;
	size_t nkeys;
	struct button_bind *buttonbinds;
	size_t nbuttonbinds;
	struct rule *rules;
	size_t nrules;
	struct float_anchor float_anchors[8];
	struct compiled_rule *compiled_rules;
	size_t ncompiled_rules;
	bool rules_need_id;
	struct config_state config;
	struct imove_state imove;
	bool active_prop_set;
	bool button_grabs_dirty;
	uint64_t *button_last;
	size_t nbutton_last;
	/* Cached published workarea and desktop properties. */
	long last_wa[4];
	int last_desk_n;
	int last_desk_cur;
	char last_desk_names[MAX_DESK * 4];
	long last_desk_vp[MAX_DESK * 2];
};


#endif
