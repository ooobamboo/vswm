/* workspace.h: workspace and column movement actions. */
#ifndef VSWM_SRC_WORKSPACE_H
#define VSWM_SRC_WORKSPACE_H

#include <stdbool.h>

struct client;
struct monitor;
struct vswm;
struct workspace;
union arg;

int vswm_ws_find(const struct monitor *m, const struct client *c,
	int *colidx, int *winidx, bool *isfloat);
void vswm_ws_tail(struct monitor *m);
void vswm_ws_prune(struct monitor *m, int at);
void vswm_set_cur_ws(struct vswm *wm, struct monitor *m, int idx,
	bool bottom);
void vswm_switch_ws(struct vswm *wm, const union arg *a);
void vswm_move_col_to_ws(struct vswm *wm, const union arg *a);
void vswm_step_col_to_ws(struct vswm *wm, const union arg *a);
void vswm_move_win_to_ws(struct vswm *wm, const union arg *a);
void vswm_step_win_to_ws(struct vswm *wm, const union arg *a);
void vswm_send_col_mon(struct vswm *wm, const union arg *a);
void vswm_send_win_mon(struct vswm *wm, const union arg *a);
void vswm_move_col(struct vswm *wm, const union arg *a);
void vswm_move_win(struct vswm *wm, const union arg *a);
void vswm_step_ws(struct vswm *wm, const union arg *a);
void vswm_ws_focus_set(struct workspace *ws, struct client *c,
	bool isfloat, int colidx, int winidx);
void vswm_move_client_to_ws(struct vswm *wm, struct client *c,
	struct monitor *tm, int lws);

#endif
