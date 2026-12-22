/* Helpers that need no window-manager state: errors, children, geometry. */

#ifndef VSWM_UTIL_H
#define VSWM_UTIL_H

#include <X11/Xlib.h>

extern Display *dpy;
extern const char *argv0;

void warn(const char *fmt, ...);
void die(const char *fmt, ...);
int handle_x_error(Display *d, XErrorEvent *e);
int handle_startup_x_error(Display *d, XErrorEvent *e);
void handle_sigchld(int sig);
void spawn_program(const char *const *av);

/* Outer box = client box + 2 * border. */
static inline int border_inset(int o, int bw) { return o - 2 * bw; }
static inline int border_outset(int i, int bw) { return i + 2 * bw; }
/* Minimum visible portion of a float: clamp(size / 4, 10, 75) pixels. */
static inline int
on_screen_minimum(int s)
{
	int n = s / 4;

	return n < 10 ? 10 : (n > 75 ? 75 : n);
}

#endif
