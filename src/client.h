/* client.h: managed window lifecycle and hints. */
#ifndef VSWM_SRC_CLIENT_H
#define VSWM_SRC_CLIENT_H

#include <stdbool.h>

#include <X11/Xlib.h>

struct client;
struct vswm;
union arg;

void vswm_read_hints(const struct vswm *wm, struct client *c);
struct client *vswm_client_find(const struct vswm *wm, Window w);
void vswm_client_create(struct vswm *wm, Window w,
	const XWindowAttributes *attrs, int wtype);
void vswm_client_destroy(struct vswm *wm, struct client *c, bool destroyed);
void vswm_close_window(const struct vswm *wm, Window w);
void vswm_kill_client(struct vswm *wm, const union arg *a);

#endif
