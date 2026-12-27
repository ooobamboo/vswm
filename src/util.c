/* util.c: error reporting, clocks, child spawning and small helpers. */
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "util.h"
#include "vswm.h"

static void
vwarn(const struct vswm *wm, const char *fmt, va_list ap)
{
	fprintf(stderr, "%s: ", wm && wm->argv0 ? wm->argv0 : "vswm");
	vfprintf(stderr, fmt, ap);
	if (fmt[0] && fmt[strlen(fmt) - 1] == ':') {
		fputc(' ', stderr);
		perror(NULL);
	} else {
		fputc('\n', stderr);
	}
}

void
vswm_warn(const struct vswm *wm, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vwarn(wm, fmt, ap);
	va_end(ap);
}

void
vswm_die(const struct vswm *wm, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vwarn(wm, fmt, ap);
	va_end(ap);
	exit(EXIT_FAILURE);
}

uint64_t
vswm_now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u
		+ (uint64_t)ts.tv_nsec / 1000u;
}

uint64_t
vswm_now_ms(void)
{
	return vswm_now_us() / 1000u;
}

void
vswm_spawn_prog(const struct vswm *wm, const char *const *av)
{
	pid_t pid = fork();

	if (pid < 0) {
		fprintf(stderr, "%s: fork: %s\n",
			wm->argv0 ? wm->argv0 : "vswm", strerror(errno));
		return;
	}
	if (pid == 0) {
		sigset_t empty;

		if (wm->dpy) {
			close(ConnectionNumber(wm->dpy));
		}
		setsid();
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		signal(SIGCHLD, SIG_DFL);
		execvp(av[0], (char *const *)av);
		fprintf(stderr, "%s: execvp %s: %s\n",
			wm->argv0 ? wm->argv0 : "vswm", av[0],
			strerror(errno));
		_exit(127);
	}
}

/* Outer box = client box + 2 * border. */
int
vswm_border_inset(int outer, int bw)
{
	return outer - 2 * bw;
}

int
vswm_border_outset(int inner, int bw)
{
	return inner + 2 * bw;
}

/* Minimum visible portion of a float: clamp(size / 4, 10, 75) pixels. */
int
vswm_onscreen_min(int size)
{
	int n = size / 4;

	if (n < 10) {
		return 10;
	}
	if (n > 75) {
		return 75;
	}
	return n;
}

int
vswm_min_int(int a, int b)
{
	return a < b ? a : b;
}

int
vswm_max_int(int a, int b)
{
	return a > b ? a : b;
}

int
vswm_clamp_int(int v, int lo, int hi)
{
	if (v < lo) {
		return lo;
	}
	if (v > hi) {
		return hi;
	}
	return v;
}

long
vswm_min_long(long a, long b)
{
	return a < b ? a : b;
}

long
vswm_max_long(long a, long b)
{
	return a > b ? a : b;
}

long
vswm_clamp_long(long v, long lo, long hi)
{
	if (v < lo) {
		return lo;
	}
	if (v > hi) {
		return hi;
	}
	return v;
}

double
vswm_clamp_double(double v, double lo, double hi)
{
	if (v < lo) {
		return lo;
	}
	if (v > hi) {
		return hi;
	}
	return v;
}
