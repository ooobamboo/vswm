/* state.h: float, fullscreen, and maximize state. */
#ifndef VSWM_SRC_STATE_H
#define VSWM_SRC_STATE_H

#include <stdbool.h>

struct client;
struct vswm;
union arg;

void vswm_client_tile(struct client *c);
bool vswm_client_is_maximized(const struct client *c);
void vswm_sync_client_state(const struct vswm *wm, struct client *c);
void vswm_set_float_state(struct vswm *wm, struct client *c, bool dorefresh);
void vswm_set_fullscreen(struct vswm *wm, struct client *c, bool on);
void vswm_set_maximized(struct vswm *wm, struct client *c, bool on);
void vswm_toggle_float(struct vswm *wm, const union arg *a);
void vswm_toggle_fs(struct vswm *wm, const union arg *a);
void vswm_consume_expel(struct vswm *wm, const union arg *a);
void vswm_toggle_max(struct vswm *wm, const union arg *a);

#endif
