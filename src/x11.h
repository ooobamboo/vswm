/* x11.h: X11 properties, atoms, and desktop helpers. */
#ifndef VSWM_SRC_X11_H
#define VSWM_SRC_X11_H

#include <stdbool.h>

#include <X11/Xlib.h>

struct client;
struct monitor;
struct vswm;

int vswm_get_prop(const struct vswm *wm, Window w, Atom atom, Atom req,
	long len, unsigned char **data, unsigned long *n);
bool vswm_has_atom(const struct vswm *wm, Window w, Atom atom, Atom val);
void vswm_send_proto(const struct vswm *wm, Window w, Atom proto);
int vswm_roundi(double v);
void vswm_publish_clients(const struct vswm *wm);
void vswm_publish_workarea(struct vswm *wm);
bool vswm_desktop_find(struct vswm *wm, long idx,
	struct monitor **mp, int *wsp);
void vswm_publish_desktops(struct vswm *wm);
void vswm_update_state(const struct vswm *wm, struct client *c,
	bool wantmax, bool wantfull);
void vswm_send_configure(const struct vswm *wm, struct client *c);
unsigned long vswm_alloc_color(const struct vswm *wm, const char *name);
void vswm_init_atoms(struct vswm *wm);
long vswm_get_state(const struct vswm *wm, Window w);

#endif
