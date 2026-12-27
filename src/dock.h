/* dock.h: dock window tracking and struts. */
#ifndef VSWM_SRC_DOCK_H
#define VSWM_SRC_DOCK_H

#include <stdbool.h>

#include <X11/Xlib.h>

struct dock_win;
struct vswm;

bool vswm_dock_update(struct vswm *wm, Window w, bool forget);
void vswm_apply_struts(struct vswm *wm);
void vswm_update_struts(struct vswm *wm, Window w, bool forget);
int vswm_window_type(const struct vswm *wm, Window w);
struct dock_win *vswm_dock_win_find(struct vswm *wm, Window w);
void vswm_dock_win_drop(struct vswm *wm, Window w);
void vswm_map_dock(struct vswm *wm, Window w, int type);
void vswm_sync_docks(struct vswm *wm);

#endif
