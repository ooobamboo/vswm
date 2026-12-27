/* util.h: helpers that need no window-manager state. */
#ifndef VSWM_SRC_UTIL_H
#define VSWM_SRC_UTIL_H

#include <stdint.h>

struct vswm;

void vswm_warn(const struct vswm *wm, const char *fmt, ...);
void vswm_die(const struct vswm *wm, const char *fmt, ...);
uint64_t vswm_now_us(void);
uint64_t vswm_now_ms(void);
void vswm_spawn_prog(const struct vswm *wm, const char *const *av);
int vswm_border_inset(int outer, int bw);
int vswm_border_outset(int inner, int bw);
int vswm_onscreen_min(int size);
int vswm_min_int(int a, int b);
int vswm_max_int(int a, int b);
int vswm_clamp_int(int v, int lo, int hi);
long vswm_min_long(long a, long b);
long vswm_max_long(long a, long b);
long vswm_clamp_long(long v, long lo, long hi);
double vswm_clamp_double(double v, double lo, double hi);

#endif
