/* rules.c: window rule compilation and matching. */
#include <math.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include "layout.h"
#include "rules.h"
#include "util.h"
#include "vswm.h"
#include "x11.h"

static bool compile_regex(const struct vswm *wm, regex_t *re, bool *has,
	const char *pat, const char *kind);
static struct rule_size rule_size(double v);
static char *read_win_name(const struct vswm *wm, Window w);
static void read_win_id(const struct vswm *wm, Window w,
	struct win_id *id);
static void free_win_id(struct win_id *id);
static bool regex_match(const regex_t *re, const char *s);
static bool rule_match(const struct rule_regex *re,
	const struct win_id *id);
static void apply_rule_flag(int flags, int on, int off, int *dst);

static bool
compile_regex(const struct vswm *wm, regex_t *re, bool *has,
	const char *pat, const char *kind)
{
	if (!pat) {
		return true;
	}
	if (regcomp(re, pat, REG_EXTENDED | REG_NOSUB)) {
		vswm_warn(wm, "invalid %s regex: %s", kind, pat);
		return false;
	}
	*has = true;
	return true;
}

bool
vswm_parse_float_pos(const struct vswm *wm, const char *s,
	int *rel, int *x, int *y)
{
	char name[24], extra;
	size_t i;

	if (sscanf(s, "%23s %d %d %c", name, x, y, &extra) != 3) {
		return false;
	}
	for (i = 0; i < sizeof wm->float_anchors
			/ sizeof wm->float_anchors[0]; i++) {
		if (!strcmp(name, wm->float_anchors[i].name)) {
			*rel = (int)i;
			return true;
		}
	}
	return false;
}

static struct rule_size
rule_size(double v)
{
	struct rule_size s = { SIZE_UNSET, 0 };

	if (v < 0) {
		s.kind = SIZE_AUTO;
	} else if (v > 0 && v <= 1.0) {
		s.kind = SIZE_PROPORTION;
		s.value = v;
	} else if (v > 1.0) {
		s.kind = SIZE_FIXED;
		s.value = v;
	}
	return s;
}

void
vswm_rules_create(struct vswm *wm)
{
	size_t i;

	wm->rules_need_id = false;
	wm->ncompiled_rules = wm->nrules;
	if (!wm->ncompiled_rules) {
		return;
	}
	if (!(wm->compiled_rules = calloc(wm->ncompiled_rules,
			sizeof *wm->compiled_rules))) {
		vswm_die(wm, "out of memory");
	}
	for (i = 0; i < wm->ncompiled_rules; i++) {
		const struct rule *r = &wm->rules[i];
		struct compiled_rule *cr = &wm->compiled_rules[i];
		bool ok = compile_regex(wm, &cr->re.class,
			&cr->re.hasclass, r->class, "class");

		if (!compile_regex(wm, &cr->re.title, &cr->re.hastitle,
				r->title, "title")) {
			ok = false;
		}
		if (!ok) {
			cr->disabled = true;
			continue;
		}
		if (r->pos) {
			if (vswm_parse_float_pos(wm, r->pos,
					&cr->floatrel, &cr->floatx,
					&cr->floaty)) {
				cr->haspos = true;
			} else {
				vswm_warn(wm, "invalid float position: %s",
					r->pos);
				cr->disabled = true;
			}
		}
		if (!cr->disabled
				&& (cr->re.hasclass || cr->re.hastitle)) {
			wm->rules_need_id = true;
		}
	}
}

void
vswm_rules_destroy(struct vswm *wm)
{
	size_t i;

	for (i = 0; i < wm->ncompiled_rules; i++) {
		struct rule_regex *re = &wm->compiled_rules[i].re;

		if (re->hasclass) {
			regfree(&re->class);
		}
		if (re->hastitle) {
			regfree(&re->title);
		}
	}
	free(wm->compiled_rules);
	wm->compiled_rules = NULL;
	wm->ncompiled_rules = 0;
}

static char *
read_win_name(const struct vswm *wm, Window w)
{
	unsigned char *data = NULL;
	unsigned long n = 0;
	char *s = NULL, *name = NULL;

	if (vswm_get_prop(wm, w, wm->netatoms[NET_WM_NAME],
			wm->netatoms[NET_UTF8], 4096L, &data, &n) == 8
			&& data) {
		if (!(s = malloc((size_t)n + 1))) {
			vswm_die(wm, "out of memory");
		}
		memcpy(s, data, (size_t)n);
		s[n] = '\0';
	} else if (XFetchName(wm->dpy, w, &name) && name) {
		if (!(s = malloc(strlen(name) + 1))) {
			vswm_die(wm, "out of memory");
		}
		strcpy(s, name);
		XFree(name);
	}
	if (data) {
		XFree(data);
	}
	return s;
}

static void
read_win_id(const struct vswm *wm, Window w, struct win_id *id)
{
	XClassHint ch = {0};

	id->instance = NULL;
	id->class = NULL;
	id->title = NULL;
	if (XGetClassHint(wm->dpy, w, &ch)) {
		id->instance = ch.res_name;
		id->class = ch.res_class;
	}
	id->title = read_win_name(wm, w);
}

static void
free_win_id(struct win_id *id)
{
	if (id->instance) {
		XFree(id->instance);
	}
	if (id->class) {
		XFree(id->class);
	}
	free(id->title);
}

static bool
regex_match(const regex_t *re, const char *s)
{
	return re && s && regexec(re, s, 0, NULL, 0) == 0;
}

static bool
rule_match(const struct rule_regex *re, const struct win_id *id)
{
	if (re->hasclass
			&& !regex_match(&re->class, id->instance)
			&& !regex_match(&re->class, id->class)) {
		return false;
	}
	if (re->hastitle && !regex_match(&re->title, id->title)) {
		return false;
	}
	return true;
}

static void
apply_rule_flag(int flags, int on, int off, int *dst)
{
	if (flags & on) {
		*dst = RULE_ON;
	}
	if (flags & off) {
		*dst = RULE_OFF;
	}
}

void
vswm_resolve_client_rules(const struct vswm *wm, Window w,
	struct resolved_rules *rr)
{
	struct win_id id = {0};
	size_t i;
	bool have_id = false;

	memset(rr, 0, sizeof *rr);
	if (!wm->ncompiled_rules) {
		return;
	}
	if (wm->rules_need_id) {
		read_win_id(wm, w, &id);
		have_id = true;
	}
	for (i = 0; i < wm->ncompiled_rules; i++) {
		const struct rule *r = &wm->rules[i];
		const struct compiled_rule *cr = &wm->compiled_rules[i];

		if (cr->disabled || !rule_match(&cr->re, &id)) {
			continue;
		}
		apply_rule_flag(r->flags, RULE_FLOAT, RULE_TILED,
			&rr->openfloating);
		apply_rule_flag(r->flags, RULE_FULLSCREEN,
			RULE_NO_FULLSCREEN, &rr->openfullscreen);
		apply_rule_flag(r->flags, RULE_MAXIMIZED,
			RULE_NO_MAXIMIZED, &rr->openmaximized);
		apply_rule_flag(r->flags, RULE_MAXIMIZED_TO_EDGES,
			RULE_NO_MAXIMIZED_TO_EDGES,
			&rr->openmaximized_to_edges);
		apply_rule_flag(r->flags, RULE_FOCUS, RULE_NO_FOCUS,
			&rr->openfocused);
		if (r->workspace) {
			rr->openws = r->workspace;
		}
		if (r->monitor) {
			rr->openmon = r->monitor;
		}
		if (r->width) {
			rr->defaultcolw = rule_size(r->width);
		}
		if (r->height) {
			rr->defaultwinh = rule_size(r->height);
		}
		if (cr->haspos) {
			rr->hasfloatpos = true;
			rr->floatrel = cr->floatrel;
			rr->floatx = cr->floatx;
			rr->floaty = cr->floaty;
		}
	}
	if (have_id) {
		free_win_id(&id);
	}
}

bool
vswm_should_float(const struct client *c)
{
	if (c->trans != None) {
		return true;
	}
	/* Fixed-height windows float like niri; fixed width alone does not. */
	return c->minh > 0 && c->minh == c->maxh;
}

void
vswm_apply_tiled_rules(const struct vswm *wm, struct monitor *m,
	struct column *col, struct client *c,
	const struct resolved_rules *rr, bool maximized)
{
	c->heightweight = 1.0;
	c->fixedh = 0;
	col->fullwidth = (rr->openmaximized == RULE_ON);
	col->maximized = maximized;
	/* niri set_window_height clears is_pending_maximized, so apply the
	 * height rule after the initial pending maximized state. */
	if (rr->defaultwinh.kind == SIZE_FIXED) {
		int h = vswm_border_outset(vswm_max_int(1,
			vswm_roundi(rr->defaultwinh.value)),
			wm->cfg.border);

		vswm_set_win_height(wm, m, col, c, h);
	} else if (rr->defaultwinh.kind == SIZE_PROPORTION) {
		int full = m->h - wm->cfg.gap;

		if (full > 0) {
			int h = vswm_roundi((double)full
				* rr->defaultwinh.value - wm->cfg.gap);

			vswm_set_win_height(wm, m, col, c, h);
		}
	}

	if (rr->defaultcolw.kind == SIZE_FIXED) {
		col->fixedw = vswm_border_outset(vswm_max_int(1,
			vswm_roundi(rr->defaultcolw.value)),
			wm->cfg.border);
	} else if (rr->defaultcolw.kind == SIZE_PROPORTION) {
		col->fixedw = 0;
		col->prop = rr->defaultcolw.value > 0
			? rr->defaultcolw.value : wm->cfg.colw_prop;
	} else if (rr->defaultcolw.kind == SIZE_AUTO) {
		col->fixedw = c->reqw > 0 ? c->reqw : 0;
		col->prop = wm->cfg.colw_prop;
	}
}

/* Initial floating window size from a default-column-width/height rule.
 * niri PresetSize::Proportion is a fraction of the working area (tile
 * size); PresetSize::Fixed is a window (inner) size. */
int
vswm_rule_size_dim(const struct vswm *wm, struct rule_size s, int area,
	int fallback)
{
	int bw = wm->cfg.border;

	if (s.kind == SIZE_FIXED) {
		return vswm_border_outset(vswm_max_int(1,
			vswm_roundi(s.value)), bw);
	}
	if (s.kind == SIZE_PROPORTION) {
		int inner = (int)floor((double)area * s.value) - 2 * bw;

		return vswm_border_outset(vswm_max_int(1, inner), bw);
	}
	return fallback;
}
