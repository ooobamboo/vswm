/* float.h: floating-layer placement and stacking. */
#ifndef VSWM_SRC_FLOAT_H
#define VSWM_SRC_FLOAT_H

#include <stdbool.h>

struct client;
struct monitor;
struct vswm;
struct workspace;

void vswm_fit_float_hints(const struct vswm *wm, struct client *c);
void vswm_float_attach(struct workspace *ws, struct client *c, bool focus);
void vswm_float_detach(struct workspace *ws, struct client *c);
void vswm_float_move_to_head(struct workspace *ws, struct client *c);
void vswm_float_raise_descendants(const struct vswm *wm,
	struct workspace *ws, struct client *parent);
void vswm_raise_floats(struct vswm *wm, struct monitor *m);
int vswm_float_dimension(const struct vswm *wm, int size,
	int minhint, int maxhint, int avail);
void vswm_float_save_pos(struct client *c, const struct monitor *m,
	int x, int y);
void vswm_float_clamp(struct client *c, const struct monitor *m,
	int w, int h);
void vswm_float_recompute(struct client *c, int w, int h);
void vswm_center_float(const struct vswm *wm, struct client *c,
	const struct monitor *m);
void vswm_clamp_float_box(struct client *c, const struct monitor *m,
	int w, int h);
void vswm_apply_float_pos(const struct vswm *wm, struct client *c,
	const struct monitor *m);
void vswm_place_float_init(const struct vswm *wm, struct client *c,
	const struct monitor *m);
void vswm_place_opened_float(const struct vswm *wm, struct client *c,
	struct monitor *m, struct workspace *ws, struct client *parent,
	bool nextto, bool pisfloat, bool focus);

#endif
