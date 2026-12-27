/* config.h: runtime configuration loading and reloading. */
#ifndef VSWM_SRC_CONFIG_H
#define VSWM_SRC_CONFIG_H

struct vswm;

void vswm_config_init(struct vswm *wm, const char *override_path);
void vswm_config_set_ready(struct vswm *wm);
void vswm_config_reload(struct vswm *wm);
int vswm_config_timeout_ms(struct vswm *wm);
void vswm_config_timer(struct vswm *wm);
void vswm_config_finish(struct vswm *wm);

#endif
