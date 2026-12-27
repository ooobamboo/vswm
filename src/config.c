/* config.c: built-in defaults, runtime configuration and safe hot reload.
 *
 * Built-in defaults (scalars, colours, default key and mouse tables) live in
 * C below -- there is no config.h / config.def.h header to edit. An optional
 * line-oriented config file (e.g. ~/.config/vswm/vswmrc, template in vswmrc)
 * overrides them and can be hot-reloaded without restarting.
 *
 * Error-safety guarantees:
 *  - The WM always starts: a missing or unreadable file means built-in
 *    defaults.
 *  - Each line is validated on its own; a bad line is warned about and
 *    skipped, never aborting startup and never killing the WM.
 *  - Reloads build a complete candidate first and swap it atomically, so a
 *    half-typed file never tears down live bindings. If a reload file cannot
 *    be read, the currently running configuration is kept unchanged.
 *  - Lockout guard: a configuration never leaves zero keyboard binds.
 *    Additionally Mod4+Shift+Escape is always grabbed as an emergency reload
 *    trigger (unless explicitly bound to another action).
 *  - Colors are validated with XAllocNamedColor before use (alloccolor()
 *    would die() on an unknown color name).
 *
 * Reload triggers: automatic on save (auto_reload, 500 ms poll debounced until
 * the file signature is stable), the reloadconfig bind action, and SIGUSR1.
 *
 * Comments: lines whose first non-whitespace character is '#' are ignored.
 * (Unquoted hex colours such as #7fc8ff therefore also work as values.)
 */
#include <errno.h>
#include <math.h>
#include <regex.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <X11/keysym.h>
#include <X11/Xlib.h>

#include "client.h"
#include "config.h"
#include "dock.h"
#include "focus.h"
#include "imove.h"
#include "keybind.h"
#include "layout.h"
#include "mouse.h"
#include "rules.h"
#include "state.h"
#include "util.h"
#include "vswm.h"
#include "workspace.h"
#include "x11.h"

enum { ARG_NONE = 0, ARG_INT = 1, ARG_DIR = 2, ARG_SPAWN = 3 };

struct func_ent {
	action_func func;
	const char *name;
	int argkind;
};

struct cand {
	struct cfg c;
	struct bind *keys;
	size_t nkeys, capkeys;
	struct button_bind *bb;
	size_t nbb, capbb;
	struct rule *rules;
	size_t nrules, caprules;
	int errors;
};

struct flag_ent {
	const char *name;
	int flag;
};

struct button_name {
	const char *name;
	unsigned int button;
};

static void reload_config(struct vswm *wm, const union arg *a);

static char *
dup_str(const struct vswm *wm, const char *s)
{
	char *p = strdup(s ? s : "");

	if (!p) {
		vswm_die(wm, "out of memory");
	}
	return p;
}

static void *
grow_alloc(const struct vswm *wm, void *ptr, size_t n)
{
	void *p = realloc(ptr, n);

	if (!p) {
		vswm_die(wm, "out of memory");
	}
	return p;
}

static void
free_arg(action_func func, union arg *a)
{
	if (func == vswm_spawn && a->v) {
		const char *const *v = a->v;
		size_t i;

		for (i = 0; v[i]; i++) {
			free((char *)v[i]);
		}
		free((void *)v);
	}
	memset(a, 0, sizeof *a);
}

static void
free_keys_arr(struct bind *arr, size_t n)
{
	size_t i;

	if (!arr) {
		return;
	}
	for (i = 0; i < n; i++) {
		free_arg(arr[i].func, &arr[i].arg);
	}
	free(arr);
}

static void
free_bb_arr(struct button_bind *arr, size_t n)
{
	size_t i;

	if (!arr) {
		return;
	}
	for (i = 0; i < n; i++) {
		free_arg(arr[i].func, &arr[i].arg);
	}
	free(arr);
}

static void
free_rules_arr(struct rule *arr, size_t n)
{
	size_t i;

	if (!arr) {
		return;
	}
	for (i = 0; i < n; i++) {
		free((char *)arr[i].class);
		free((char *)arr[i].title);
		free((char *)arr[i].pos);
	}
	free(arr);
}

static void
cand_free(struct cand *cd)
{
	free_keys_arr(cd->keys, cd->nkeys);
	free_bb_arr(cd->bb, cd->nbb);
	free_rules_arr(cd->rules, cd->nrules);
	memset(cd, 0, sizeof *cd);
}

static void
add_key(struct vswm *wm, struct cand *cd, unsigned int mod, KeySym ks,
	action_func func, union arg arg, bool norepeat)
{
	struct bind *b;

	if (cd->nkeys == cd->capkeys) {
		cd->capkeys = cd->capkeys ? cd->capkeys * 2 : 64;
		cd->keys = grow_alloc(wm, cd->keys,
			cd->capkeys * sizeof *cd->keys);
	}
	b = &cd->keys[cd->nkeys++];
	b->mod = mod;
	b->ks = ks;
	b->func = func;
	b->arg = arg;
	b->norepeat = norepeat;
}

static void
add_bb(struct vswm *wm, struct cand *cd, unsigned int mod,
	unsigned int btn, action_func func, union arg arg,
	unsigned int cooldown_ms)
{
	struct button_bind *b;

	if (cd->nbb == cd->capbb) {
		cd->capbb = cd->capbb ? cd->capbb * 2 : 32;
		cd->bb = grow_alloc(wm, cd->bb,
			cd->capbb * sizeof *cd->bb);
	}
	b = &cd->bb[cd->nbb++];
	b->mod = mod;
	b->button = btn;
	b->func = func;
	b->arg = arg;
	b->cooldown_ms = cooldown_ms;
}

static void
add_rule(struct vswm *wm, struct cand *cd, struct rule r)
{
	if (cd->nrules == cd->caprules) {
		cd->caprules = cd->caprules ? cd->caprules * 2 : 16;
		cd->rules = grow_alloc(wm, cd->rules,
			cd->caprules * sizeof *cd->rules);
	}
	cd->rules[cd->nrules++] = r;
}

static void
del_key(struct cand *cd, unsigned int mod, KeySym ks)
{
	size_t i, w = 0;

	for (i = 0; i < cd->nkeys; i++) {
		if (cd->keys[i].mod == mod && cd->keys[i].ks == ks) {
			free_arg(cd->keys[i].func, &cd->keys[i].arg);
			continue;
		}
		if (w != i) {
			cd->keys[w] = cd->keys[i];
		}
		w++;
	}
	cd->nkeys = w;
}

static void
del_bb(struct cand *cd, unsigned int mod, unsigned int btn)
{
	size_t i, w = 0;

	for (i = 0; i < cd->nbb; i++) {
		if (cd->bb[i].mod == mod && cd->bb[i].button == btn) {
			free_arg(cd->bb[i].func, &cd->bb[i].arg);
			continue;
		}
		if (w != i) {
			cd->bb[w] = cd->bb[i];
		}
		w++;
	}
	cd->nbb = w;
}

static const struct func_ent funcs[] = {
	{ vswm_spawn, "spawn", ARG_SPAWN },
	{ vswm_kill_client, "killclient", ARG_NONE },
	{ vswm_quit, "quit", ARG_NONE },
	{ vswm_switch_ws, "switchws", ARG_INT },
	{ vswm_move_col_to_ws, "movecoltows", ARG_INT },
	{ vswm_step_col_to_ws, "stepcoltows", ARG_INT },
	{ vswm_move_win_to_ws, "movewintows", ARG_INT },
	{ vswm_step_win_to_ws, "stepwintows", ARG_INT },
	{ vswm_focus_mon, "focusmon", ARG_DIR },
	{ vswm_send_col_mon, "sendcolmon", ARG_DIR },
	{ vswm_send_win_mon, "sendwinmon", ARG_DIR },
	{ vswm_toggle_float, "togglefloat", ARG_NONE },
	{ vswm_toggle_fs, "togglefs", ARG_NONE },
	{ vswm_focus_col, "focuscol", ARG_INT },
	{ vswm_focus_win, "focuswin", ARG_INT },
	{ vswm_move_col, "movecol", ARG_INT },
	{ vswm_move_win, "movewin", ARG_INT },
	{ vswm_step_ws, "stepws", ARG_INT },
	{ vswm_consume_expel, "consumeexpel", ARG_INT },
	{ vswm_resize, "resize", ARG_DIR },
	{ vswm_toggle_layer, "togglelayer", ARG_NONE },
	{ vswm_toggle_max, "togglemax", ARG_NONE },
	{ vswm_center_col, "centercol", ARG_NONE },
	{ reload_config, "reloadconfig", ARG_NONE },
};

static const struct func_ent *
find_func(const char *name)
{
	size_t i;

	for (i = 0; i < sizeof funcs / sizeof funcs[0]; i++) {
		if (!strcmp(funcs[i].name, name)) {
			return &funcs[i];
		}
	}
	return NULL;
}

static int
func_argkind(action_func func)
{
	size_t i;

	for (i = 0; i < sizeof funcs / sizeof funcs[0]; i++) {
		if (funcs[i].func == func) {
			return funcs[i].argkind;
		}
	}
	return ARG_NONE;
}

/* Copy a default Arg into a heap-owned Arg so cleanup is always uniform. */
static union arg
arg_dup_default(struct vswm *wm, const union arg *a, int kind)
{
	union arg r = { 0 };
	char **cp;
	size_t n, i;

	if (kind == ARG_SPAWN && a->v) {
		for (n = 0; a->v[n]; n++) {
		}
		cp = grow_alloc(wm, NULL, (n + 1) * sizeof *cp);
		for (i = 0; i < n; i++) {
			cp[i] = dup_str(wm, a->v[i]);
		}
		cp[n] = NULL;
		r.v = (const char *const *)cp;
	} else if (kind == ARG_DIR) {
		r.d = a->d;
	} else {
		r.i = a->i;
	}
	return r;
}

/* Built-in default key and mouse tables (formerly config.h / config.def.h).
 * Entries here are merged first; a config file can override, unbind or clear
 * them with bind/mousebind/unbind/clearbinds/clearmousebinds. Default rules
 * are intentionally empty. */
static const char *const def_term_argv[] = { "xterm", NULL };
static const char *const def_menu_argv[] = { "bemenu-run", NULL };

static const struct bind def_keys[] = {
	{ Mod4Mask | ShiftMask, XK_Return, vswm_spawn,
		{ .v = def_term_argv }, false },
	{ Mod4Mask, XK_d, vswm_spawn, { .v = def_menu_argv }, false },
	{ Mod4Mask | ShiftMask, XK_c, vswm_kill_client, { 0 }, true },
	{ Mod4Mask | ShiftMask, XK_q, vswm_quit, { 0 }, false },

	{ Mod4Mask, XK_h, vswm_focus_col, { .i = -1 }, false },
	{ Mod4Mask, XK_l, vswm_focus_col, { .i = 1 }, false },
	{ Mod4Mask, XK_j, vswm_focus_win, { .i = 1 }, false },
	{ Mod4Mask, XK_k, vswm_focus_win, { .i = -1 }, false },
	{ Mod4Mask | ShiftMask, XK_h, vswm_move_col, { .i = -1 }, false },
	{ Mod4Mask | ShiftMask, XK_l, vswm_move_col, { .i = 1 }, false },
	{ Mod4Mask | ShiftMask, XK_j, vswm_move_win, { .i = 1 }, false },
	{ Mod4Mask | ShiftMask, XK_k, vswm_move_win, { .i = -1 }, false },

	{ Mod4Mask | Mod1Mask, XK_h, vswm_focus_mon,
		{ .d = { -1, 0 } }, false },
	{ Mod4Mask | Mod1Mask, XK_l, vswm_focus_mon,
		{ .d = { 1, 0 } }, false },
	{ Mod4Mask | Mod1Mask, XK_j, vswm_focus_mon,
		{ .d = { 0, 1 } }, false },
	{ Mod4Mask | Mod1Mask, XK_k, vswm_focus_mon,
		{ .d = { 0, -1 } }, false },
	{ Mod4Mask | Mod1Mask | ControlMask, XK_h, vswm_send_col_mon,
		{ .d = { -1, 0 } }, false },
	{ Mod4Mask | Mod1Mask | ControlMask, XK_l, vswm_send_col_mon,
		{ .d = { 1, 0 } }, false },
	{ Mod4Mask | Mod1Mask | ControlMask, XK_j, vswm_send_col_mon,
		{ .d = { 0, 1 } }, false },
	{ Mod4Mask | Mod1Mask | ControlMask, XK_k, vswm_send_col_mon,
		{ .d = { 0, -1 } }, false },
	{ Mod4Mask | Mod1Mask | ShiftMask, XK_h, vswm_send_win_mon,
		{ .d = { -1, 0 } }, false },
	{ Mod4Mask | Mod1Mask | ShiftMask, XK_l, vswm_send_win_mon,
		{ .d = { 1, 0 } }, false },
	{ Mod4Mask | Mod1Mask | ShiftMask, XK_j, vswm_send_win_mon,
		{ .d = { 0, 1 } }, false },
	{ Mod4Mask | Mod1Mask | ShiftMask, XK_k, vswm_send_win_mon,
		{ .d = { 0, -1 } }, false },

	{ Mod4Mask, XK_n, vswm_step_ws, { .i = 1 }, false },
	{ Mod4Mask, XK_p, vswm_step_ws, { .i = -1 }, false },
	{ Mod4Mask | ControlMask, XK_n, vswm_step_col_to_ws,
		{ .i = 1 }, false },
	{ Mod4Mask | ControlMask, XK_p, vswm_step_col_to_ws,
		{ .i = -1 }, false },
	{ Mod4Mask | ShiftMask, XK_n, vswm_step_win_to_ws,
		{ .i = 1 }, false },
	{ Mod4Mask | ShiftMask, XK_p, vswm_step_win_to_ws,
		{ .i = -1 }, false },

	{ Mod4Mask, XK_1, vswm_switch_ws, { .i = 0 }, false },
	{ Mod4Mask | ControlMask, XK_1, vswm_move_col_to_ws,
		{ .i = 0 }, false },
	{ Mod4Mask | ShiftMask, XK_1, vswm_move_win_to_ws,
		{ .i = 0 }, false },
	{ Mod4Mask, XK_2, vswm_switch_ws, { .i = 1 }, false },
	{ Mod4Mask | ControlMask, XK_2, vswm_move_col_to_ws,
		{ .i = 1 }, false },
	{ Mod4Mask | ShiftMask, XK_2, vswm_move_win_to_ws,
		{ .i = 1 }, false },
	{ Mod4Mask, XK_3, vswm_switch_ws, { .i = 2 }, false },
	{ Mod4Mask | ControlMask, XK_3, vswm_move_col_to_ws,
		{ .i = 2 }, false },
	{ Mod4Mask | ShiftMask, XK_3, vswm_move_win_to_ws,
		{ .i = 2 }, false },
	{ Mod4Mask, XK_4, vswm_switch_ws, { .i = 3 }, false },
	{ Mod4Mask | ControlMask, XK_4, vswm_move_col_to_ws,
		{ .i = 3 }, false },
	{ Mod4Mask | ShiftMask, XK_4, vswm_move_win_to_ws,
		{ .i = 3 }, false },
	{ Mod4Mask, XK_5, vswm_switch_ws, { .i = 4 }, false },
	{ Mod4Mask | ControlMask, XK_5, vswm_move_col_to_ws,
		{ .i = 4 }, false },
	{ Mod4Mask | ShiftMask, XK_5, vswm_move_win_to_ws,
		{ .i = 4 }, false },
	{ Mod4Mask, XK_6, vswm_switch_ws, { .i = 5 }, false },
	{ Mod4Mask | ControlMask, XK_6, vswm_move_col_to_ws,
		{ .i = 5 }, false },
	{ Mod4Mask | ShiftMask, XK_6, vswm_move_win_to_ws,
		{ .i = 5 }, false },
	{ Mod4Mask, XK_7, vswm_switch_ws, { .i = 6 }, false },
	{ Mod4Mask | ControlMask, XK_7, vswm_move_col_to_ws,
		{ .i = 6 }, false },
	{ Mod4Mask | ShiftMask, XK_7, vswm_move_win_to_ws,
		{ .i = 6 }, false },
	{ Mod4Mask, XK_8, vswm_switch_ws, { .i = 7 }, false },
	{ Mod4Mask | ControlMask, XK_8, vswm_move_col_to_ws,
		{ .i = 7 }, false },
	{ Mod4Mask | ShiftMask, XK_8, vswm_move_win_to_ws,
		{ .i = 7 }, false },
	{ Mod4Mask, XK_9, vswm_switch_ws, { .i = 8 }, false },
	{ Mod4Mask | ControlMask, XK_9, vswm_move_col_to_ws,
		{ .i = 8 }, false },
	{ Mod4Mask | ShiftMask, XK_9, vswm_move_win_to_ws,
		{ .i = 8 }, false },

	{ Mod4Mask, XK_y, vswm_resize, { .d = { -1, 0 } }, false },
	{ Mod4Mask, XK_o, vswm_resize, { .d = { 1, 0 } }, false },
	{ Mod4Mask, XK_u, vswm_resize, { .d = { 0, -1 } }, false },
	{ Mod4Mask, XK_i, vswm_resize, { .d = { 0, 1 } }, false },

	{ Mod4Mask, XK_space, vswm_toggle_float, { 0 }, false },
	{ Mod4Mask | ShiftMask, XK_space, vswm_toggle_layer, { 0 }, false },
	{ Mod4Mask, XK_e, vswm_toggle_max, { 0 }, false },
	{ Mod4Mask, XK_f, vswm_toggle_fs, { 0 }, false },
	{ Mod4Mask, XK_Return, vswm_center_col, { 0 }, false },
	{ Mod4Mask, XK_comma, vswm_consume_expel, { .i = -1 }, false },
	{ Mod4Mask, XK_period, vswm_consume_expel, { .i = 1 }, false },
};

static const struct button_bind def_mouse[] = {
	{ Mod4Mask, BUTTON_7, vswm_focus_col, { .i = 1 }, 0 },
	{ Mod4Mask, BUTTON_6, vswm_focus_col, { .i = -1 }, 0 },
	{ Mod4Mask | ControlMask, BUTTON_7, vswm_move_col,
		{ .i = 1 }, 0 },
	{ Mod4Mask | ControlMask, BUTTON_6, vswm_move_col,
		{ .i = -1 }, 0 },
	{ Mod4Mask | ShiftMask, Button5, vswm_focus_col, { .i = 1 }, 0 },
	{ Mod4Mask | ShiftMask, Button4, vswm_focus_col, { .i = -1 }, 0 },
	{ Mod4Mask, Button4, vswm_step_ws, { .i = -1 }, 150 },
	{ Mod4Mask, Button5, vswm_step_ws, { .i = 1 }, 150 },
	{ Mod4Mask | ControlMask, Button4, vswm_step_col_to_ws,
		{ .i = -1 }, 150 },
	{ Mod4Mask | ControlMask, Button5, vswm_step_col_to_ws,
		{ .i = 1 }, 150 },
	{ Mod4Mask, BUTTON_8, vswm_step_ws, { .i = -1 }, 100 },
	{ Mod4Mask, BUTTON_9, vswm_step_ws, { .i = 1 }, 100 },
};

static void
append_default_keys(struct vswm *wm, struct cand *cd)
{
	size_t i;

	for (i = 0; i < sizeof def_keys / sizeof def_keys[0]; i++) {
		const struct bind *k = &def_keys[i];

		add_key(wm, cd, k->mod, k->ks, k->func,
			arg_dup_default(wm, &k->arg,
				func_argkind(k->func)),
			k->norepeat);
	}
}

static void
defaults_build(struct vswm *wm, struct cand *cd)
{
	static const struct cfg def = {
		.modkey = Mod4Mask,
		.gap = 0, .border = 2, .fs_border = 0,
		.strut = { 0 }, .center_focused_column = CENTER_NEVER,
		.colw_prop = 0.5, .resize_prop = 0.10, .cross_edge = true,
		.warp_mouse_to_focus = false,
		.move_step = 32, .mouse_float = Button2,
		.mouse_move = Button1, .mouse_resize = Button3,
		.drag_start_px = 8, .hint_color = "#7fc8ff",
		.hint_alpha = 128, .drag_scroll_trigger = 30,
		.drag_scroll_delay = 100, .drag_scroll_fps = 120,
		.drag_scroll_speed = 1500.0,
		.colorfocus = "#005577", .colorinactive = "#005577",
		.colornormal = "#444444", .colorurgent = "#ff5555",
		.auto_reload = true,
	};
	size_t i;

	memset(cd, 0, sizeof *cd);
	cd->c = def;

	append_default_keys(wm, cd);
	for (i = 0; i < sizeof def_mouse / sizeof def_mouse[0]; i++) {
		const struct button_bind *b = &def_mouse[i];

		add_bb(wm, cd, b->mod, b->button, b->func,
			arg_dup_default(wm, &b->arg,
				func_argkind(b->func)),
			b->cooldown_ms);
	}
	/* Default window rules: none. */
}

/* Tokenize one line in place. Supports '...' and "..." (with \" and \\
 * escapes). A '#' at the start of a line (after whitespace) is a full-line
 * comment, so unquoted hex colours like #7fc8ff also work as values. */
static int
tokenize(char *s, char **tok, int maxtok, bool *bad)
{
	char *r = s, *w = s;
	int nt = 0, q;

	*bad = false;
	for (;;) {
		while (*r == ' ' || *r == '\t' || *r == '\r' || *r == '\n') {
			r++;
		}
		if (!*r || (nt == 0 && *r == '#')) {
			break;
		}
		if (nt >= maxtok) {
			*bad = true;
			break;
		}
		tok[nt++] = w;
		while (*r && *r != ' ' && *r != '\t' && *r != '\r'
				&& *r != '\n') {
			if (*r == '"' || *r == '\'') {
				q = (unsigned char)*r++;
				while (*r && (unsigned char)*r != q) {
					if (q == '"' && *r == '\\'
							&& (r[1] == '"'
							|| r[1] == '\\')) {
						*w++ = r[1];
						r += 2;
					} else {
						*w++ = *r++;
					}
				}
				if (*r) {
					r++;
				} else {
					*bad = true;
				}
			} else {
				*w++ = *r++;
			}
		}
		/* Advance r past the delimiter BEFORE writing NUL: when w == r
		 * (token started at line start with no leading spaces), writing
		 * NUL first would clobber *r and truncate the rest of the line.
		 */
		if (*r) {
			r++;
		}
		*w++ = '\0';
	}
	return nt;
}

static bool
parse_int(const char *s, long lo, long hi, int *out)
{
	char *end;
	long v;

	if (!s || !*s) {
		return false;
	}
	errno = 0;
	v = strtol(s, &end, 10);
	if (errno || *end != '\0' || v < lo || v > hi) {
		return false;
	}
	*out = (int)v;
	return true;
}

static bool
parse_dbl(const char *s, double lo, double hi, double *out)
{
	char *end;
	double v;

	if (!s || !*s) {
		return false;
	}
	errno = 0;
	v = strtod(s, &end);
	if (errno || *end != '\0' || !isfinite(v) || v < lo || v > hi) {
		return false;
	}
	*out = v;
	return true;
}

static bool
parse_bool(const char *s, bool *out)
{
	if (!strcmp(s, "1") || !strcmp(s, "true") || !strcmp(s, "yes")
			|| !strcmp(s, "on")) {
		*out = true;
		return true;
	}
	if (!strcmp(s, "0") || !strcmp(s, "false") || !strcmp(s, "no")
			|| !strcmp(s, "off")) {
		*out = false;
		return true;
	}
	return false;
}

static bool
parse_int_field(const char *s, long lo, long hi, int *dst)
{
	int v;

	if (!parse_int(s, lo, hi, &v)) {
		return false;
	}
	*dst = v;
	return true;
}

static bool
parse_dbl_field(const char *s, double lo, double hi, double *dst)
{
	double v;

	if (!parse_dbl(s, lo, hi, &v)) {
		return false;
	}
	*dst = v;
	return true;
}

/* Validate colour and optionally return its pixel without ever calling die().
 */
static bool
color_px(const struct vswm *wm, const char *name, unsigned long *px)
{
	XColor c, exact;

	if (!name || !*name || !wm->dpy || !wm->cmap) {
		return false;
	}
	if (!XAllocNamedColor(wm->dpy, wm->cmap, name, &c, &exact)) {
		return false;
	}
	if (px) {
		*px = c.pixel;
	}
	return true;
}

/* Keep a valid colour, or fall back to the previous/default name. */
static void
color_fallback(const struct vswm *wm, char *dst, size_t n,
	const char *def, const char *cur, unsigned long *px,
	unsigned long oldpx)
{
	if (color_px(wm, dst, px)) {
		return;
	}
	snprintf(dst, n, "%s", cur[0] ? cur : def);
	if (!color_px(wm, dst, px)) {
		*px = oldpx;
	}
}

static unsigned int
mod_name_one(const char *s, unsigned int modkey, bool *ok)
{
	*ok = true;
	if (!strcmp(s, "Mod") || !strcmp(s, "Super")
			|| !strcmp(s, "Win")) {
		return modkey;
	}
	if (!strcmp(s, "Mod4")) {
		return Mod4Mask;
	}
	if (!strcmp(s, "Mod1") || !strcmp(s, "Alt")
			|| !strcmp(s, "Meta")) {
		return Mod1Mask;
	}
	if (!strcmp(s, "Ctrl") || !strcmp(s, "Control")) {
		return ControlMask;
	}
	if (!strcmp(s, "Shift")) {
		return ShiftMask;
	}
	if (!strcmp(s, "Mod3")) {
		return Mod3Mask;
	}
	if (!strcmp(s, "Mod5")) {
		return Mod5Mask;
	}
	if (!strcmp(s, "Lock") || !strcmp(s, "CapsLock")) {
		return LockMask;
	}
	*ok = false;
	return 0;
}

static bool
parse_mod_list(const char *s, unsigned int modkey, unsigned int *out)
{
	const char *p = s, *q;
	unsigned int m = 0;

	if (!s || !*s) {
		return false;
	}
	while (*p) {
		char seg[64];
		size_t n;
		bool ok;
		unsigned int bit;

		q = strchr(p, '+');
		n = q ? (size_t)(q - p) : strlen(p);
		if (n == 0 || n >= sizeof seg) {
			return false;
		}
		memcpy(seg, p, n);
		seg[n] = '\0';
		bit = mod_name_one(seg, modkey, &ok);
		if (!ok || !bit) {
			return false;
		}
		m |= bit;
		if (!q) {
			break;
		}
		p = q + 1;
	}
	*out = m;
	return m != 0;
}

static bool
parse_ks(const char *s, KeySym *out)
{
	KeySym k;
	char cap[128];

	k = XStringToKeysym(s);
	if (k == NoSymbol && s[0] >= 'a' && s[0] <= 'z'
			&& strlen(s) < sizeof cap) {
		strcpy(cap, s);
		cap[0] = (char)(cap[0] - 'a' + 'A');
		k = XStringToKeysym(cap);
	}
	if (k == NoSymbol) {
		return false;
	}
	*out = k;
	return true;
}

/* Split "mods+rest" at the last '+'. Returns 1 on success, 0 if there is
 * no '+', and -1 if the separator is present but malformed. */
static int
split_plus(const char *s, char *left, size_t leftsz, const char **right)
{
	const char *plus = strrchr(s, '+');
	size_t n;

	if (!plus) {
		return 0;
	}
	n = (size_t)(plus - s);
	if (!n || n >= leftsz || !plus[1]) {
		return -1;
	}
	memcpy(left, s, n);
	left[n] = '\0';
	*right = plus + 1;
	return 1;
}

static bool
parse_combo(const char *s, unsigned int modkey, unsigned int *mod,
	KeySym *ks)
{
	char left[128];
	const char *right;
	int r = split_plus(s, left, sizeof left, &right);

	if (r == 0) {
		if (!parse_ks(s, ks)) {
			return false;
		}
		*mod = 0;
		return true;
	}
	if (r < 0 || !parse_mod_list(left, modkey, mod)) {
		return false;
	}
	return parse_ks(right, ks);
}

static bool
parse_button(const char *s, unsigned int *btn)
{
	static const struct button_name names[] = {
		{ "left", 1 }, { "middle", 2 }, { "right", 3 },
		{ "wheelup", 4 }, { "wheeldown", 5 },
		{ "wheelleft", 6 }, { "wheelright", 7 },
		{ "back", 8 }, { "forward", 9 }, { "none", 0 },
	};
	size_t i;
	int v;

	if (!strncasecmp(s, "Button", 6)) {
		if (parse_int(s + 6, 1, 255, &v)) {
			*btn = (unsigned int)v;
			return true;
		}
		return false;
	}
	for (i = 0; i < sizeof names / sizeof names[0]; i++) {
		if (!strcasecmp(s, names[i].name)) {
			*btn = names[i].button;
			return true;
		}
	}
	if (parse_int(s, 0, 255, &v)) {
		*btn = (unsigned int)v;
		return true;
	}
	return false;
}

static bool
parse_mouse_head(char **tok, int nt, unsigned int modkey,
	unsigned int *mod, unsigned int *btn, int *argi)
{
	if (nt < 2) {
		return false;
	}
	{
		char left[128];
		const char *right;
		int r = split_plus(tok[1], left, sizeof left, &right);

		if (r != 0) {
			if (r < 0
					|| !parse_mod_list(left, modkey, mod)
					|| !parse_button(right, btn)) {
				return false;
			}
			*argi = 2;
			return true;
		}
	}
	if (parse_button(tok[1], btn)) {
		*mod = 0;
		*argi = 2;
		return true;
	}
	if (nt >= 3 && parse_mod_list(tok[1], modkey, mod)
			&& parse_button(tok[2], btn)) {
		*argi = 3;
		return true;
	}
	return false;
}

/* Bind head: "<combo> <func>", "<mods> <key> <func>" or "<key> <func>".
 * Unbind head (is_bind=false): same without function, must consume all
 * tokens. */
static bool
parse_key_head(char **tok, int nt, unsigned int modkey, unsigned int *mod,
	KeySym *ks, bool is_bind, int *argi)
{
	unsigned int m;

	if (nt < 2) {
		return false;
	}
	if (is_bind) {
		if (nt >= 3 && find_func(tok[2])
				&& parse_combo(tok[1], modkey, &m, ks)) {
			*mod = m;
			*argi = 2;
			return true;
		}
		if (nt >= 4 && parse_mod_list(tok[1], modkey, &m)
				&& parse_ks(tok[2], ks) && find_func(tok[3])) {
			*mod = m;
			*argi = 3;
			return true;
		}
		return false;
	}
	if (parse_combo(tok[1], modkey, &m, ks)
			&& (m || !strchr(tok[1], '+')) && nt == 2) {
		*mod = m;
		*argi = 2;
		return true;
	}
	if (nt == 3 && parse_mod_list(tok[1], modkey, &m)
			&& parse_ks(tok[2], ks)) {
		*mod = m;
		*argi = 3;
		return true;
	}
	return false;
}

static bool
parse_dirval(const char *s, int axis, int *out)
{
	int v;

	if (axis == 0) {
		if (!strcmp(s, "left")) {
			*out = -1;
			return true;
		}
		if (!strcmp(s, "right")) {
			*out = 1;
			return true;
		}
	} else {
		if (!strcmp(s, "up")) {
			*out = -1;
			return true;
		}
		if (!strcmp(s, "down")) {
			*out = 1;
			return true;
		}
	}
	if (parse_int(s, -100000, 100000, &v)) {
		*out = v;
		return true;
	}
	return false;
}

static bool
build_arg(struct vswm *wm, int kind, char **pos, int npos,
	union arg *out)
{
	memset(out, 0, sizeof *out);
	if (kind == ARG_SPAWN) {
		char **cp;
		int i;

		if (npos == 0) {
			/* bare `spawn`: NULL argv -> safe no-op */
			return true;
		}
		cp = grow_alloc(wm, NULL,
			(size_t)(npos + 1) * sizeof *cp);
		for (i = 0; i < npos; i++) {
			cp[i] = dup_str(wm, pos[i]);
		}
		cp[npos] = NULL;
		out->v = (const char *const *)cp;
		return true;
	}
	if (kind == ARG_INT) {
		int v;

		if (npos != 1
				|| !parse_int(pos[0], -1000000, 1000000,
					&v)) {
			return false;
		}
		out->i = v;
		return true;
	}
	if (kind == ARG_DIR) {
		int dx, dy;

		if (npos != 2 || !parse_dirval(pos[0], 0, &dx)
				|| !parse_dirval(pos[1], 1, &dy)) {
			return false;
		}
		out->d.x = dx;
		out->d.y = dy;
		return true;
	}
	return npos == 0;
}

static void
norm_key(char *s)
{
	for (; *s; s++) {
		if (*s == '-') {
			*s = '_';
		}
	}
}

static bool
parse_scalar(struct vswm *wm, struct cand *cd, const char *key_in,
	const char *val)
{
	char key[64];
	bool bv;

	snprintf(key, sizeof key, "%s", key_in);
	norm_key(key);
	if (!strcmp(key, "modkey")) {
		bool ok;
		unsigned int m = mod_name_one(val, Mod4Mask, &ok);

		if (!ok || !m) {
			return false;
		}
		cd->c.modkey = m;
		return true;
	}
	if (!strcmp(key, "gap")) {
		return parse_int_field(val, 0, 200, &cd->c.gap);
	}
	if (!strcmp(key, "border")) {
		return parse_int_field(val, 0, 100, &cd->c.border);
	}
	if (!strcmp(key, "fs_border")) {
		return parse_int_field(val, 0, 100, &cd->c.fs_border);
	}
	if (!strcmp(key, "strut_left")) {
		return parse_int_field(val, -65535, 65535,
			&cd->c.strut[0]);
	}
	if (!strcmp(key, "strut_right")) {
		return parse_int_field(val, -65535, 65535,
			&cd->c.strut[1]);
	}
	if (!strcmp(key, "strut_top")) {
		return parse_int_field(val, -65535, 65535,
			&cd->c.strut[2]);
	}
	if (!strcmp(key, "strut_bottom")) {
		return parse_int_field(val, -65535, 65535,
			&cd->c.strut[3]);
	}
	if (!strcmp(key, "center_focused_column")) {
		if (!strcmp(val, "never")) {
			cd->c.center_focused_column = CENTER_NEVER;
		} else if (!strcmp(val, "always")) {
			cd->c.center_focused_column = CENTER_ALWAYS;
		} else if (!strcmp(val, "on_overflow")) {
			cd->c.center_focused_column = CENTER_ON_OVERFLOW;
		} else {
			return false;
		}
		return true;
	}
	if (!strcmp(key, "colw_prop")) {
		return parse_dbl_field(val, 0.05, 1.0,
			&cd->c.colw_prop);
	}
	if (!strcmp(key, "resize_prop")) {
		return parse_dbl_field(val, 0.001, 1.0,
			&cd->c.resize_prop);
	}
	if (!strcmp(key, "move_step")) {
		return parse_int_field(val, 1, 10000,
			&cd->c.move_step);
	}
	if (!strcmp(key, "drag_start_px")) {
		return parse_int_field(val, 0, 200,
			&cd->c.drag_start_px);
	}
	if (!strcmp(key, "hint_alpha")) {
		return parse_int_field(val, 0, 255,
			&cd->c.hint_alpha);
	}
	if (!strcmp(key, "drag_scroll_trigger")) {
		return parse_int_field(val, 0, 500,
			&cd->c.drag_scroll_trigger);
	}
	if (!strcmp(key, "drag_scroll_delay")) {
		return parse_int_field(val, 0, 10000,
			&cd->c.drag_scroll_delay);
	}
	if (!strcmp(key, "drag_scroll_fps")) {
		return parse_int_field(val, 1, 1000,
			&cd->c.drag_scroll_fps);
	}
	if (!strcmp(key, "drag_scroll_speed")) {
		return parse_dbl_field(val, 0.0, 20000.0,
			&cd->c.drag_scroll_speed);
	}
	if (!strcmp(key, "cross_edge")) {
		if (!parse_bool(val, &bv)) {
			return false;
		}
		cd->c.cross_edge = bv;
		return true;
	}
	if (!strcmp(key, "warp_mouse_to_focus")) {
		if (!parse_bool(val, &bv)) {
			return false;
		}
		cd->c.warp_mouse_to_focus = bv;
		return true;
	}
	if (!strcmp(key, "auto_reload")) {
		if (!parse_bool(val, &bv)) {
			return false;
		}
		cd->c.auto_reload = bv;
		return true;
	}
	if (!strcmp(key, "mouse_float")) {
		unsigned int b;

		if (!parse_button(val, &b)) {
			return false;
		}
		cd->c.mouse_float = b;
		return true;
	}
	if (!strcmp(key, "mouse_move")) {
		unsigned int b;

		if (!parse_button(val, &b)) {
			return false;
		}
		cd->c.mouse_move = b;
		return true;
	}
	if (!strcmp(key, "mouse_resize")) {
		unsigned int b;

		if (!parse_button(val, &b)) {
			return false;
		}
		cd->c.mouse_resize = b;
		return true;
	}
	if (!strcmp(key, "hint_color")) {
		XColor xc;

		if (strlen(val) >= sizeof cd->c.hint_color) {
			return false;
		}
		if (wm->dpy && wm->cmap
				&& !XParseColor(wm->dpy, wm->cmap, val,
					&xc)) {
			return false;
		}
		strcpy(cd->c.hint_color, val);
		return true;
	}
	return false;
}

static bool
parse_color(const struct vswm *wm, struct cand *cd, char **tok, int nt)
{
	unsigned long px;
	char *dst = NULL;

	if (nt != 3) {
		return false;
	}
	if (!strcmp(tok[1], "focus")) {
		dst = cd->c.colorfocus;
	} else if (!strcmp(tok[1], "inactive")) {
		dst = cd->c.colorinactive;
	} else if (!strcmp(tok[1], "normal")) {
		dst = cd->c.colornormal;
	} else if (!strcmp(tok[1], "urgent")) {
		dst = cd->c.colorurgent;
	}
	if (!dst || strlen(tok[2]) >= 64
			|| !color_px(wm, tok[2], &px)) {
		return false;
	}
	strcpy(dst, tok[2]);
	return true;
}

static bool
parse_bind_line(struct vswm *wm, struct cand *cd, char **tok, int nt)
{
	unsigned int mod;
	KeySym ks;
	int argi, i, npos = 0;
	bool norepeat = false;
	char *pos[MAX_TOKEN];
	const struct func_ent *fe;
	union arg arg;

	if (!parse_key_head(tok, nt, cd->c.modkey, &mod, &ks, true,
			&argi)) {
		return false;
	}
	if (!(fe = find_func(tok[argi]))) {
		return false;
	}
	for (i = argi + 1; i < nt; i++) {
		if (!strcmp(tok[i], "norepeat")) {
			norepeat = true;
			continue;
		}
		pos[npos++] = tok[i];
	}
	if (!build_arg(wm, fe->argkind, pos, npos, &arg)) {
		return false;
	}
	/* A later bind on the same combo overrides earlier/default ones. */
	del_key(cd, mod, ks);
	add_key(wm, cd, mod, ks, fe->func, arg, norepeat);
	return true;
}

static bool
parse_mousebind_line(struct vswm *wm, struct cand *cd, char **tok, int nt)
{
	unsigned int mod, btn;
	int argi, i, npos = 0, cv = 0;
	char *pos[MAX_TOKEN];
	const struct func_ent *fe;
	union arg arg;

	if (!parse_mouse_head(tok, nt, cd->c.modkey, &mod, &btn,
			&argi) || argi >= nt) {
		return false;
	}
	if (!(fe = find_func(tok[argi]))) {
		return false;
	}
	for (i = argi + 1; i < nt; i++) {
		if (!strncmp(tok[i], "cooldown=", 9)) {
			if (!parse_int(tok[i] + 9, 0, 100000, &cv)) {
				return false;
			}
			continue;
		}
		pos[npos++] = tok[i];
	}
	if (!build_arg(wm, fe->argkind, pos, npos, &arg)) {
		return false;
	}
	del_bb(cd, mod, btn);
	add_bb(wm, cd, mod, btn, fe->func, arg, (unsigned int)cv);
	return true;
}

static bool
re_ok(const char *pat)
{
	regex_t re;

	if (!pat) {
		return true;
	}
	if (regcomp(&re, pat, REG_EXTENDED | REG_NOSUB)) {
		return false;
	}
	regfree(&re);
	return true;
}

static bool
parse_rule_line(struct vswm *wm, struct cand *cd, char **tok, int nt)
{
	static const struct flag_ent flags[] = {
		{ "float", RULE_FLOAT }, { "floating", RULE_FLOAT },
		{ "tiled", RULE_TILED },
		{ "fullscreen", RULE_FULLSCREEN },
		{ "no_fullscreen", RULE_NO_FULLSCREEN },
		{ "maximized", RULE_MAXIMIZED },
		{ "no_maximized", RULE_NO_MAXIMIZED },
		{ "maximized_to_edges", RULE_MAXIMIZED_TO_EDGES },
		{ "no_maximized_to_edges", RULE_NO_MAXIMIZED_TO_EDGES },
		{ "focus", RULE_FOCUS },
		{ "no_focus", RULE_NO_FOCUS },
	};
	struct rule r;
	size_t i, j;

	memset(&r, 0, sizeof r);
	if (nt < 2) {
		return false;
	}
	for (i = 1; i < (size_t)nt; i++) {
		char *t = tok[i];
		char *eq = strchr(t, '=');
		char keybuf[24];
		size_t klen;

		if (!eq) {
			for (j = 0; j < sizeof flags / sizeof flags[0];
					j++) {
				if (!strcmp(t, flags[j].name)) {
					break;
				}
			}
			if (j == sizeof flags / sizeof flags[0]) {
				goto bad;
			}
			r.flags |= flags[j].flag;
			continue;
		}
		klen = (size_t)(eq - t);
		if (klen == 0 || klen >= sizeof keybuf) {
			goto bad;
		}
		memcpy(keybuf, t, klen);
		keybuf[klen] = '\0';
		{
			const char *v = eq + 1;
			int iv;

			if (!strcmp(keybuf, "class")
					|| !strcmp(keybuf, "title")) {
				const char **dst = keybuf[0] == 'c'
					? &r.class : &r.title;

				free((char *)*dst);
				*dst = NULL;
				if (*v) {
					if (!re_ok(v)) {
						goto bad;
					}
					*dst = dup_str(wm, v);
				}
			} else if (!strcmp(keybuf, "pos")) {
				int rel, fx, fy;

				if (strcmp(v, "none")
						&& !vswm_parse_float_pos(wm,
							v, &rel, &fx,
							&fy)) {
					goto bad;
				}
				free((char *)r.pos);
				r.pos = strcmp(v, "none")
					? dup_str(wm, v) : NULL;
			} else if (!strcmp(keybuf, "ws")
					|| !strcmp(keybuf, "workspace")) {
				if (!parse_int(v, 0, MAX_WS, &iv)) {
					goto bad;
				}
				r.workspace = iv;
			} else if (!strcmp(keybuf, "mon")
					|| !strcmp(keybuf, "monitor")) {
				if (!parse_int(v, 0, MAX_MON, &iv)) {
					goto bad;
				}
				r.monitor = iv;
			} else if (!strcmp(keybuf, "width")) {
				if (!parse_dbl(v, -1.0, 100000.0,
						&r.width)) {
					goto bad;
				}
			} else if (!strcmp(keybuf, "height")) {
				if (!parse_dbl(v, -1.0, 100000.0,
						&r.height)) {
					goto bad;
				}
			} else {
				goto bad;
			}
		}
	}
	if (!r.class && !r.title && !r.flags && !r.workspace
			&& !r.monitor && !r.width && !r.height && !r.pos) {
		goto bad;
	}
	add_rule(wm, cd, r);
	return true;
bad:
	free((char *)r.class);
	free((char *)r.title);
	free((char *)r.pos);
	return false;
}

static void
line_err(struct vswm *wm, struct cand *cd, int lineno,
	const char *fmt, ...)
{
	char msg[512];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	vswm_warn(wm, "%s:%d: %s, line ignored", wm->config.path,
		lineno, msg);
	cd->errors++;
}

static void
parse_line(struct vswm *wm, struct cand *cd, char *line, int lineno)
{
	char *tok[MAX_TOKEN];
	int nt;
	bool bad;

	nt = tokenize(line, tok, MAX_TOKEN, &bad);
	if (nt == 0) {
		return;
	}
	if (bad) {
		line_err(wm, cd, lineno,
			"syntax error (unterminated quote or too many "
			"tokens)");
		return;
	}
	if (!strcmp(tok[0], "bind")) {
		if (!parse_bind_line(wm, cd, tok, nt)) {
			line_err(wm, cd, lineno, "invalid bind");
		}
	} else if (!strcmp(tok[0], "unbind")) {
		unsigned int mod;
		KeySym ks;
		int argi;

		if (!parse_key_head(tok, nt, cd->c.modkey, &mod, &ks,
				false, &argi) || argi != nt) {
			line_err(wm, cd, lineno, "invalid unbind");
		} else {
			del_key(cd, mod, ks);
		}
	} else if (!strcmp(tok[0], "clearbinds") && nt == 1) {
		free_keys_arr(cd->keys, cd->nkeys);
		cd->keys = NULL;
		cd->nkeys = cd->capkeys = 0;
	} else if (!strcmp(tok[0], "mousebind")) {
		if (!parse_mousebind_line(wm, cd, tok, nt)) {
			line_err(wm, cd, lineno, "invalid mousebind");
		}
	} else if (!strcmp(tok[0], "unbindmouse")) {
		unsigned int mod, btn;
		int argi;

		if (!parse_mouse_head(tok, nt, cd->c.modkey, &mod,
				&btn, &argi) || argi != nt) {
			line_err(wm, cd, lineno, "invalid unbindmouse");
		} else {
			del_bb(cd, mod, btn);
		}
	} else if (!strcmp(tok[0], "clearmousebinds") && nt == 1) {
		free_bb_arr(cd->bb, cd->nbb);
		cd->bb = NULL;
		cd->nbb = cd->capbb = 0;
	} else if (!strcmp(tok[0], "color")) {
		if (!parse_color(wm, cd, tok, nt)) {
			line_err(wm, cd, lineno,
				"invalid color (use focus|inactive|normal|urgent "
				"and a valid colour name or #rrggbb)");
		}
	} else if (!strcmp(tok[0], "rule")) {
		if (!parse_rule_line(wm, cd, tok, nt)) {
			line_err(wm, cd, lineno,
				"invalid rule (bad regex, position or "
				"field)");
		}
	} else if (nt != 2
			|| !parse_scalar(wm, cd, tok[0],
				nt == 2 ? tok[1] : "")) {
		line_err(wm, cd, lineno,
			"unknown setting or invalid value '%s' for '%s'",
			nt >= 2 ? tok[1] : "", tok[0]);
	}
}

static struct file_sig
file_sig(const char *path)
{
	struct file_sig s;
	struct stat st;

	memset(&s, 0, sizeof s);
	if (path && stat(path, &st) == 0) {
		s.exists = true;
		s.mtime_s = st.st_mtime;
		s.mtime_ns = st.st_mtim.tv_nsec;
		s.size = st.st_size;
		s.ino = st.st_ino;
	}
	return s;
}

static bool
sig_eq(const struct file_sig *a, const struct file_sig *b)
{
	return a->exists == b->exists && a->mtime_s == b->mtime_s
		&& a->mtime_ns == b->mtime_ns && a->size == b->size
		&& a->ino == b->ino;
}

/* Build a fresh candidate from defaults + config file and commit atomically.
 * Returns true if new config was applied, false if current state was left
 * untouched. */
static bool
load_candidate(struct vswm *wm, bool initial)
{
	struct cand cd;
	FILE *f;
	char *line = NULL;
	size_t cap = 0;
	ssize_t len;
	int lineno = 0;
	size_t old_nkeys = wm->nkeys, old_nrules = wm->nrules;
	size_t old_nbb = wm->nbuttonbinds;
	struct bind *old_keys = wm->keys;
	struct rule *old_rules = wm->rules;
	struct button_bind *old_bb = wm->buttonbinds;
	struct cfg old_cfg = wm->cfg;
	unsigned long pxf, pxi, pxn, pxu, pxh;

	defaults_build(wm, &cd);
	f = fopen(wm->config.path, "r");
	if (!f) {
		if (initial) {
			if (errno != ENOENT) {
				vswm_warn(wm,
					"cannot open config %s: %s "
					"(using built-in defaults)",
					wm->config.path,
					strerror(errno));
			}
			/* Commit built-in defaults below. */
		} else {
			vswm_warn(wm,
				"cannot open config %s: %s "
				"(keeping current config)",
				wm->config.path, strerror(errno));
			cand_free(&cd);
			return false;
		}
	} else {
		while ((len = getline(&line, &cap, f)) >= 0) {
			lineno++;
			while (len > 0 && (line[len - 1] == '\n'
					|| line[len - 1] == '\r')) {
				line[--len] = '\0';
			}
			parse_line(wm, &cd, line, lineno);
		}
		free(line);
		if (ferror(f) && !initial) {
			vswm_warn(wm,
				"error reading %s (keeping current config)",
				wm->config.path);
			fclose(f);
			cand_free(&cd);
			return false;
		}
		fclose(f);
	}

	/* Anti-lockout guard: never run with zero keybinds. */
	if (cd.nkeys == 0) {
		vswm_warn(wm,
			"%s: configuration yields 0 valid keybinds; "
			"restoring built-in keybinds to prevent lockout",
			wm->config.path);
		cd.errors++;
		append_default_keys(wm, &cd);
	}

	/* Defence in depth on colours: never hand an invalid name to
	 * alloccolor. */
	color_fallback(wm, cd.c.colorfocus, sizeof cd.c.colorfocus,
		"#005577", old_cfg.colorfocus, &pxf, wm->colfocus);
	color_fallback(wm, cd.c.colorinactive, sizeof cd.c.colorinactive,
		"#005577", old_cfg.colorinactive, &pxi, wm->colinactive);
	color_fallback(wm, cd.c.colornormal, sizeof cd.c.colornormal,
		"#444444", old_cfg.colornormal, &pxn, wm->colnormal);
	color_fallback(wm, cd.c.colorurgent, sizeof cd.c.colorurgent,
		"#ff5555", old_cfg.colorurgent, &pxu, wm->colurgent);
	color_fallback(wm, cd.c.hint_color, sizeof cd.c.hint_color,
		"#7fc8ff", old_cfg.hint_color, &pxh, wm->colhint);

	/* Commit atomically: everything below is infallible pointer
	 * assignment. */
	vswm_rules_destroy(wm);
	wm->cfg = cd.c;
	wm->keys = cd.keys;
	wm->nkeys = cd.nkeys;
	wm->buttonbinds = cd.bb;
	wm->nbuttonbinds = cd.nbb;
	wm->rules = cd.rules;
	wm->nrules = cd.nrules;
	cd.keys = NULL;
	cd.nkeys = 0;
	cd.bb = NULL;
	cd.nbb = 0;
	cd.rules = NULL;
	cd.nrules = 0;
	cand_free(&cd);

	free_keys_arr(old_keys, old_nkeys);
	free_bb_arr(old_bb, old_nbb);
	free_rules_arr(old_rules, old_nrules);

	wm->colfocus = pxf;
	wm->colinactive = pxi;
	wm->colnormal = pxn;
	wm->colurgent = pxu;
	wm->colhint = pxh;
	vswm_rules_create(wm);
	vswm_mouse_cooldowns_reset(wm);

	if (wm->config.wm_ready) {
		struct client *c;
		struct monitor *selmon = wm->selmon;
		int i, db;

		if (memcmp(wm->cfg.strut, old_cfg.strut,
				sizeof wm->cfg.strut) != 0) {
			vswm_apply_struts(wm);
		}
		vswm_grab_binds(wm);
		vswm_im_style_reset(wm);
		/* Stored float/fixed sizes are outer tile sizes; keep the
		 * client window size unchanged when border width changes, like
		 * niri window size + new border. */
		db = 2 * (wm->cfg.border - old_cfg.border);
		for (c = wm->clients; c; c = c->allnext) {
			if (db) {
				if (c->fw) {
					c->fw += db;
				}
				if (c->fh) {
					c->fh += db;
				}
				if (c->fixedh) {
					c->fixedh += db;
				}
				if (c->reqw) {
					c->reqw += db;
				}
				if (c->reqh) {
					c->reqh += db;
				}
			}
			c->bordercol = ~0UL;
			vswm_set_border(wm, c);
		}
		for (i = 0; i < wm->nmons; i++) {
			vswm_rearrange(wm, &wm->mons[i]);
		}
		vswm_publish_desktops(wm);
		if (selmon) {
			vswm_apply_focus(wm, selmon);
		}
		XSync(wm->dpy, False);
	}
	/* Success is deliberately silent on stderr: tests and session scripts
	 * treat unexpected stderr output as an error. Warnings above report
	 * any skipped bad lines. */
	(void)initial;
	return true;
}

static char *
resolve_path(const struct vswm *wm, const char *override)
{
	const char *env;
	char cand[1024];
	char *p1 = NULL, *p3 = NULL;
	struct stat st;

	if (override && *override) {
		return dup_str(wm, override);
	}
	if ((env = getenv("XDG_CONFIG_HOME")) && *env) {
		snprintf(cand, sizeof cand, "%s/vswm/vswmrc", env);
		p1 = dup_str(wm, cand);
	}
	if ((env = getenv("HOME")) && *env) {
		if (!p1) {
			snprintf(cand, sizeof cand,
				"%s/.config/vswm/vswmrc", env);
			p1 = dup_str(wm, cand);
		}
		snprintf(cand, sizeof cand, "%s/.vswmrc", env);
		p3 = dup_str(wm, cand);
	}
	if (p1 && stat(p1, &st) == 0) {
		free(p3);
		return p1;
	}
	if (p3 && stat(p3, &st) == 0) {
		free(p1);
		return p3;
	}
	free(p3);
	return p1 ? p1 : dup_str(wm, "/etc/vswm/vswmrc");
}

void
vswm_config_init(struct vswm *wm, const char *override_path)
{
	free(wm->config.path);
	wm->config.path = resolve_path(wm, override_path);
	wm->config.wm_ready = false;
	load_candidate(wm, true);
	wm->config.last_sig = file_sig(wm->config.path);
	wm->config.pend_valid = false;
	wm->config.next_poll_ms = vswm_now_ms() + POLL_INTERVAL_MS;
}

void
vswm_config_set_ready(struct vswm *wm)
{
	wm->config.wm_ready = true;
}

void
vswm_config_reload(struct vswm *wm)
{
	if (!wm->config.path) {
		return;
	}
	if (load_candidate(wm, false)) {
		wm->config.last_sig = file_sig(wm->config.path);
		wm->config.pend_valid = false;
		wm->config.next_poll_ms = vswm_now_ms()
			+ POLL_INTERVAL_MS;
	}
}

static void
reload_config(struct vswm *wm, const union arg *a)
{
	(void)a;
	vswm_config_reload(wm);
}

int
vswm_config_timeout_ms(struct vswm *wm)
{
	uint64_t now;
	long rem;

	if (!wm->config.wm_ready || !wm->cfg.auto_reload
			|| !wm->config.path) {
		return -1;
	}
	now = vswm_now_ms();
	if (now >= wm->config.next_poll_ms) {
		return 0;
	}
	rem = (long)(wm->config.next_poll_ms - now);
	return (int)(rem > POLL_INTERVAL_MS ? POLL_INTERVAL_MS : rem);
}

void
vswm_config_timer(struct vswm *wm)
{
	uint64_t now = vswm_now_ms();
	struct file_sig cur;

	if (!wm->config.wm_ready || !wm->cfg.auto_reload
			|| !wm->config.path) {
		return;
	}
	if (now < wm->config.next_poll_ms) {
		return;
	}
	wm->config.next_poll_ms = now + POLL_INTERVAL_MS;
	cur = file_sig(wm->config.path);
	if (sig_eq(&cur, &wm->config.last_sig)) {
		wm->config.pend_valid = false;
		return;
	}
	/* Debounce: reload only once the file signature stays unchanged across
	 * one polling interval, so half-saved files are never read. */
	if (wm->config.pend_valid && sig_eq(&cur, &wm->config.pend_sig)) {
		wm->config.pend_valid = false;
		wm->config.last_sig = cur;
		vswm_config_reload(wm);
	} else {
		wm->config.pend_sig = cur;
		wm->config.pend_valid = true;
	}
}

void
vswm_config_finish(struct vswm *wm)
{
	vswm_rules_destroy(wm);
	free_keys_arr(wm->keys, wm->nkeys);
	wm->keys = NULL;
	wm->nkeys = 0;
	free_bb_arr(wm->buttonbinds, wm->nbuttonbinds);
	wm->buttonbinds = NULL;
	wm->nbuttonbinds = 0;
	free(wm->button_last);
	wm->button_last = NULL;
	wm->nbutton_last = 0;
	free_rules_arr(wm->rules, wm->nrules);
	wm->rules = NULL;
	wm->nrules = 0;
	free(wm->config.path);
	wm->config.path = NULL;
}
