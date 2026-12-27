/* monitor.h: Xinerama monitor discovery and matching. */
#ifndef VSWM_SRC_MONITOR_H
#define VSWM_SRC_MONITOR_H

struct monitor;
struct vswm;

void vswm_setup_mons(struct vswm *wm);
int vswm_recheck_mons(struct vswm *wm);
struct monitor *vswm_mon_dir(struct vswm *wm,
	const struct monitor *m, int dx, int dy);

#endif
