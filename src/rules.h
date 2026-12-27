/* rules.h: window rule matching and application. */
#ifndef VSWM_SRC_RULES_H
#define VSWM_SRC_RULES_H

#include "vswm.h"

bool vswm_parse_float_pos(const struct vswm *wm, const char *s,
	int *rel, int *x, int *y);
void vswm_rules_create(struct vswm *wm);
void vswm_rules_destroy(struct vswm *wm);
void vswm_resolve_client_rules(const struct vswm *wm, Window w,
	struct resolved_rules *rr);
bool vswm_should_float(const struct client *c);
void vswm_apply_tiled_rules(const struct vswm *wm, struct monitor *m,
	struct column *col, struct client *c,
	const struct resolved_rules *rr, bool maximized);
int vswm_rule_size_dim(const struct vswm *wm, struct rule_size s,
	int area, int fallback);

#endif
