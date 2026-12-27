/* events.h: X event dispatch. */
#ifndef VSWM_SRC_EVENTS_H
#define VSWM_SRC_EVENTS_H

#include <X11/Xlib.h>

struct vswm;

void vswm_property_notify(struct vswm *wm, XEvent *e);
void vswm_handle_xevent(struct vswm *wm, XEvent *ev);

#endif
