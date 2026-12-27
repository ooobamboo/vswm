/* layout.h: column layout and scrolling geometry. */
#ifndef VSWM_SRC_LAYOUT_H
#define VSWM_SRC_LAYOUT_H

#include <stdbool.h>

struct client;
struct column;
struct monitor;
struct saved_view;
struct vswm;
struct workspace;
union arg;

int vswm_col_count(const struct column *col);
struct client *vswm_col_at(const struct column *col, int i);
int vswm_col_index(const struct column *col, const struct client *t);
void vswm_col_link(struct column *col, struct client *c, int at);
void vswm_col_unlink(struct column *col, struct client *c);
struct column *vswm_ws_insert_col(struct workspace *ws, int at);
void vswm_ws_clamp_sel(struct workspace *ws);
void vswm_sel_column(struct workspace *ws, int idx);
void vswm_ws_del_col(struct workspace *ws, int at);
struct column *vswm_col_insert(const struct vswm *wm, struct workspace *ws,
	struct client *c, int at);
void vswm_col_add(const struct vswm *wm, struct workspace *ws,
	struct client *c, int at);
int vswm_insert_after(const struct workspace *ws);
void vswm_ws_unlink(struct workspace *ws, int ci, struct client *c);
bool vswm_ws_prev_view(const struct workspace *ws, int ci,
	const struct client *c, int *selwin, int *scroll);
void vswm_ws_restore_prev(struct workspace *ws, int ci, int selwin,
	int scroll);
int vswm_view_width(const struct vswm *wm, const struct monitor *m);
int vswm_col_width(const struct vswm *wm, struct workspace *ws,
	int i, struct monitor *m);
void vswm_set_col_width(const struct vswm *wm, struct column *col,
	struct monitor *m, int w);
void vswm_col_set_sizing(const struct vswm *wm, struct column *col,
	double prop, int fixedw, bool fullwidth, bool maximized);
void vswm_clear_col_sizing(const struct vswm *wm, struct column *col);
void vswm_save_view(struct saved_view *v, struct client *c,
	int scroll, int selwin);
void vswm_clear_view(struct saved_view *v);
void vswm_clear_views(struct workspace *ws);
void vswm_fit_scroll(const struct vswm *wm, struct workspace *ws,
	struct monitor *m);
void vswm_ensure_visible(const struct vswm *wm, struct monitor *m);
void vswm_arrange(const struct vswm *wm, struct monitor *m);
void vswm_autos_only(const struct vswm *wm, struct column *col);
void vswm_set_win_height(const struct vswm *wm, struct monitor *m,
	struct column *col, struct client *c, int h);
void vswm_resize(struct vswm *wm, const union arg *a);
void vswm_center_col(struct vswm *wm, const union arg *a);

#endif
