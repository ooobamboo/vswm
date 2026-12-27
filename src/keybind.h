/* keybind.h: key and button grabs and bindings. */
#ifndef VSWM_SRC_KEYBIND_H
#define VSWM_SRC_KEYBIND_H

#include <X11/Xlib.h>

struct vswm;
union arg;

unsigned int vswm_clean_mask(const struct vswm *wm, unsigned int m);
void vswm_fill_lock_mods(const struct vswm *wm, unsigned int mods[4]);
void vswm_spawn(struct vswm *wm, const union arg *a);
void vswm_quit(struct vswm *wm, const union arg *a);
void vswm_grab_binds(struct vswm *wm);
void vswm_grab_binds_sync(struct vswm *wm);
void vswm_update_numlock_mask(struct vswm *wm);
void vswm_mapping_notify(struct vswm *wm, XEvent *e);
void vswm_key_release(struct vswm *wm, XEvent *e);
void vswm_key_press(struct vswm *wm, XEvent *e);

#endif
