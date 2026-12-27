/* imove.h: interactive drag-and-drop window movement. */
#ifndef VSWM_SRC_IMOVE_H
#define VSWM_SRC_IMOVE_H

#include <stdbool.h>

#include <X11/Xlib.h>

struct client;
struct vswm;

int vswm_im_start(struct vswm *wm, struct client *c, XButtonEvent *e);
void vswm_im_motion(struct vswm *wm, int rx, int ry);
void vswm_im_button_press(struct vswm *wm, unsigned int button);
void vswm_im_button_release(struct vswm *wm, int rx, int ry,
	unsigned int button);
bool vswm_im_active(const struct vswm *wm);
long vswm_im_timeout_us(const struct vswm *wm);
void vswm_im_timer(struct vswm *wm);
void vswm_im_client_gone(struct vswm *wm, struct client *c);
void vswm_im_stack_dirty(struct vswm *wm);
void vswm_im_finish(struct vswm *wm);
void vswm_im_style_reset(struct vswm *wm);

#endif
