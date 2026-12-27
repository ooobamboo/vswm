/* mouse.h: mouse grabs and drag events. */
#ifndef VSWM_SRC_MOUSE_H
#define VSWM_SRC_MOUSE_H

#include <X11/Xlib.h>

struct vswm;

void vswm_mouse_cooldowns_reset(struct vswm *wm);
void vswm_grab_client_buttons(const struct vswm *wm, Window w);
void vswm_mouse_event(struct vswm *wm, XEvent *e);

#endif
