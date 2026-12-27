/* monitor.c: Xinerama monitor discovery, matching and migration. */
#include <stdlib.h>
#include <string.h>

#include <X11/extensions/Xinerama.h>
#include <X11/Xlib.h>

#include "dock.h"
#include "float.h"
#include "layout.h"
#include "monitor.h"
#include "util.h"
#include "vswm.h"
#include "workspace.h"

static XineramaScreenInfo *query_mons(const struct vswm *wm, int *n);
static int unique_mons(XineramaScreenInfo *info, int n);
static void init_mon(struct monitor *m, int x, int y, int w, int h);
static void migrate_mon(struct monitor *from, struct monitor *to);
static int match_head(struct monitor *m, XineramaScreenInfo *heads,
	int count, int pass, int *used);
static bool set_head(struct monitor *m, XineramaScreenInfo *h);
static void reset_monitor(struct monitor *m);

static XineramaScreenInfo *
query_mons(const struct vswm *wm, int *n)
{
	XineramaScreenInfo *out;

	if (XineramaIsActive(wm->dpy)) {
		return XineramaQueryScreens(wm->dpy, n);
	}
	if (!(out = malloc(sizeof *out))) {
		return NULL;
	}
	*out = (XineramaScreenInfo){
		.width = (short)DisplayWidth(wm->dpy, wm->screen),
		.height = (short)DisplayHeight(wm->dpy, wm->screen),
	};
	*n = 1;
	return out;
}

static int
unique_mons(XineramaScreenInfo *info, int n)
{
	int i, j, k = 0;

	for (i = 0; i < n; i++) {
		for (j = 0; j < k; j++) {
			if (info[j].x_org == info[i].x_org
					&& info[j].y_org == info[i].y_org
					&& info[j].width == info[i].width
					&& info[j].height == info[i].height) {
				break;
			}
		}
		if (j == k) {
			info[k++] = info[i];
		}
	}
	return k;
}

static void
init_mon(struct monitor *m, int x, int y, int w, int h)
{
	memset(m, 0, sizeof *m);
	m->headx = x;
	m->heady = y;
	m->headw = w;
	m->headh = h;
	m->nws = 1;
}

void
vswm_setup_mons(struct vswm *wm)
{
	int i, n = 0;
	XineramaScreenInfo *info = query_mons(wm, &n);

	n = info ? unique_mons(info, n) : 0;
	wm->nmons = vswm_min_int(n, MAX_MON);
	for (i = 0; i < wm->nmons; i++) {
		init_mon(&wm->mons[i], info[i].x_org, info[i].y_org,
			info[i].width, info[i].height);
	}
	if (info) {
		XFree(info);
	}
	if (!wm->nmons) {
		init_mon(&wm->mons[0], 0, 0,
			DisplayWidth(wm->dpy, wm->screen),
			DisplayHeight(wm->dpy, wm->screen));
		wm->nmons = 1;
	}
	wm->selmon = &wm->mons[0];
	vswm_apply_struts(wm);
}

static void
migrate_mon(struct monitor *from, struct monitor *to)
{
	struct workspace *tw = &to->ws[to->curws], *ws;
	struct column *nc;
	struct client *c;
	int j;

	for (j = 0; j < from->nws; j++) {
		ws = &from->ws[j];
		while (ws->n) {
			nc = vswm_ws_insert_col(tw, tw->n);
			*nc = ws->col[0];
			for (c = nc->c; c; c = c->next) {
				c->mon = to;
			}
			vswm_ws_del_col(ws, 0);
		}
		while ((c = ws->floats)) {
			ws->floats = c->next;
			c->mon = to;
			vswm_float_attach(tw, c, true);
		}
		free(ws->col);
		memset(ws, 0, sizeof *ws);
		vswm_clear_views(ws);
	}
	vswm_ws_tail(to);
	from->curws = 0;
}

static int
match_head(struct monitor *m, XineramaScreenInfo *heads, int count,
	int pass, int *used)
{
	int i;

	for (i = 0; i < count; i++) {
		if (used[i]) {
			continue;
		}
		if (pass == 0 && (m->headx != heads[i].x_org
				|| m->heady != heads[i].y_org
				|| m->headw != heads[i].width
				|| m->headh != heads[i].height)) {
			continue;
		}
		if (pass == 1 && (m->headw != heads[i].width
				|| m->headh != heads[i].height)) {
			continue;
		}
		if (pass == 2 && (m->headx != heads[i].x_org
				|| m->heady != heads[i].y_org)) {
			continue;
		}
		used[i] = 1;
		return i;
	}
	return -1;
}

static bool
set_head(struct monitor *m, XineramaScreenInfo *h)
{
	bool changed = m->headx != h->x_org || m->heady != h->y_org
		|| m->headw != h->width || m->headh != h->height;

	m->headx = h->x_org;
	m->heady = h->y_org;
	m->headw = h->width;
	m->headh = h->height;
	return changed;
}

static void
reset_monitor(struct monitor *m)
{
	struct client *c;
	int j, k;

	for (j = 0; j < m->nws; j++) {
		struct workspace *ws = &m->ws[j];

		for (c = ws->floats; c; c = c->next) {
			c->mon = m;
		}
		for (k = 0; k < ws->n; k++) {
			for (c = ws->col[k].c; c; c = c->next) {
				c->mon = m;
			}
		}
		vswm_clear_views(ws);
		ws->scroll = 0;
	}
	if (m->curws >= m->nws) {
		m->curws = 0;
	}
}

int
vswm_recheck_mons(struct vswm *wm)
{
	int i, j, n = 0, pass, headcount, fallback = -1;
	int matched[MAX_MON], used[MAX_MON], oldselidx = 0, newselidx = -1;
	int newfallback = -1;
	struct monitor kept[MAX_MON];
	XineramaScreenInfo *heads = query_mons(wm, &n);
	bool changed = false;

	n = heads ? unique_mons(heads, n) : 0;
	if (!heads || n <= 0) {
		if (heads) {
			XFree(heads);
		}
		return 0;
	}
	headcount = vswm_min_int(n, MAX_MON);
	for (j = 0; j < wm->nmons; j++) {
		if (wm->selmon == &wm->mons[j]) {
			oldselidx = j;
			break;
		}
	}
	for (j = 0; j < wm->nmons; j++) {
		matched[j] = -1;
	}
	for (i = 0; i < headcount; i++) {
		used[i] = 0;
	}

	for (pass = 0; pass < 3; pass++) {
		for (j = 0; j < wm->nmons; j++) {
			if (matched[j] < 0
					&& (i = match_head(&wm->mons[j], heads,
						headcount, pass, used)) >= 0) {
				matched[j] = i;
			}
		}
	}

	for (j = 0; j < wm->nmons; j++) {
		if (matched[j] < 0) {
			continue;
		}
		if (fallback < 0) {
			fallback = j;
		}
		if (set_head(&wm->mons[j], &heads[matched[j]])) {
			changed = true;
		}
	}
	if (fallback < 0) {
		fallback = 0;
	}
	for (j = 0; j < wm->nmons; j++) {
		if (matched[j] < 0 && j != fallback) {
			migrate_mon(&wm->mons[j], &wm->mons[fallback]);
			changed = true;
		}
	}
	for (j = 0, i = 0; i < wm->nmons; i++) {
		if (matched[i] >= 0) {
			kept[j] = wm->mons[i];
			if (i == oldselidx) {
				newselidx = j;
			}
			if (i == fallback) {
				newfallback = j;
			}
			j++;
		}
	}
	if (j == 0) {
		kept[j] = wm->mons[0];
		if (set_head(&kept[j], &heads[0])) {
			changed = true;
		}
		used[0] = 1;
		changed = true;
		if (oldselidx == 0) {
			newselidx = 0;
		}
		if (fallback == 0) {
			newfallback = 0;
		}
		j++;
	}
	memcpy(wm->mons, kept, (size_t)j * sizeof kept[0]);
	wm->nmons = j;

	for (i = 0; i < headcount; i++) {
		if (!used[i] && wm->nmons < MAX_MON) {
			init_mon(&wm->mons[wm->nmons++], heads[i].x_org,
				heads[i].y_org, heads[i].width,
				heads[i].height);
			changed = true;
		}
	}
	XFree(heads);
	if (!changed) {
		return 0;
	}

	for (i = 0; i < wm->nmons; i++) {
		reset_monitor(&wm->mons[i]);
	}
	wm->selmon = &wm->mons[newselidx >= 0 ? newselidx
		: (newfallback >= 0 ? newfallback : 0)];
	vswm_apply_struts(wm);
	return 1;
}

struct monitor *
vswm_mon_dir(struct vswm *wm, const struct monitor *m, int dx, int dy)
{
	struct monitor *best = NULL;
	int i, e, bestedge = 0;
	int ccx = 2 * m->headx + m->headw;
	int ccy = 2 * m->heady + m->headh;

	for (i = 0; i < wm->nmons; i++) {
		struct monitor *o = &wm->mons[i];
		int ocx = 2 * o->headx + o->headw;
		int ocy = 2 * o->heady + o->headh;

		if (o == m) {
			continue;
		}
		/* niri output_left/right/up/down_of: outputs whose center is
		 * in the direction and whose perpendicular span overlaps,
		 * nearest center distance first. */
		if (dx) {
			if (dx > 0 ? ocx <= ccx : ocx >= ccx) {
				continue;
			}
			if (o->heady >= m->heady + m->headh
					|| o->heady + o->headh <= m->heady) {
				continue;
			}
			e = abs(ocx - ccx);
		} else {
			if (dy > 0 ? ocy <= ccy : ocy >= ccy) {
				continue;
			}
			if (o->headx >= m->headx + m->headw
					|| o->headx + o->headw <= m->headx) {
				continue;
			}
			e = abs(ocy - ccy);
		}
		if (!best || e < bestedge) {
			best = o;
			bestedge = e;
		}
	}
	return best;
}
