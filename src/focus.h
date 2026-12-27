/* focus.h: focus, borders, mapping, and layout refresh. */
#ifndef VSWM_SRC_FOCUS_H
#define VSWM_SRC_FOCUS_H

#include <stdbool.h>

struct client;
struct monitor;
struct vswm;
struct workspace;
union arg;

void vswm_set_border(const struct vswm *wm, struct client *c);
void vswm_set_urgent(const struct vswm *wm, struct client *c,
	bool urgent);
void vswm_read_input_hint(const struct vswm *wm, struct client *c);
struct client *vswm_ws_focus(const struct workspace *ws);
struct client *vswm_focused(const struct monitor *m);
void vswm_apply_focus(struct vswm *wm, struct monitor *m);
void vswm_set_visible(struct vswm *wm, struct client *c, bool vis);
bool vswm_tiled_fullscreen(const struct client *c);
void vswm_sync_map(struct vswm *wm, struct monitor *m);
void vswm_rearrange(struct vswm *wm, struct monitor *m);
void vswm_refresh(struct vswm *wm, struct monitor *m);
void vswm_relayout(struct vswm *wm, struct monitor *m);
void vswm_focus_client(struct vswm *wm, struct client *c, bool dorefresh);
void vswm_focus_mon(struct vswm *wm, const union arg *a);
void vswm_focus_col(struct vswm *wm, const union arg *a);
void vswm_focus_win(struct vswm *wm, const union arg *a);
void vswm_toggle_layer(struct vswm *wm, const union arg *a);

#endif
