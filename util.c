/* util.c: see util.h */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "util.h"

static void
vwarn(const char *fmt, va_list ap)
{
	fprintf(stderr, "%s: ", argv0 ? argv0 : "vswm");
	vfprintf(stderr, fmt, ap);
	if (fmt[0] && fmt[strlen(fmt) - 1] == ':') {
		fputc(' ', stderr);
		perror(NULL);
	} else {
		fputc('\n', stderr);
	}
}

void
warn(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vwarn(fmt, ap);
	va_end(ap);
}

void
die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vwarn(fmt, ap);
	va_end(ap);
	exit(EXIT_FAILURE);
}

int
xerror(Display *d, XErrorEvent *e)
{
	(void)d;
	if (e->error_code == BadWindow || e->error_code == BadMatch ||
	    e->error_code == BadDrawable || e->error_code == BadAccess)
		return 0;	/* races and key grabs: ignore these */
	fprintf(stderr, "%s: X error %d request %d\n", argv0,
	        e->error_code, e->request_code);
	return 0;
}

int
xerrorstart(Display *d, XErrorEvent *e)
{
	(void)d;
	(void)e;
	die("another window manager is already running");
	return 0;
}

void
sigchld(int sig)
{
	int savederrno = errno;

	(void)sig;
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
	errno = savederrno;
}

void
spawnprog(const char *const *av)
{
	pid_t pid = fork();

	if (pid < 0) {
		fprintf(stderr, "%s: fork: %s\n", argv0, strerror(errno));
		return;
	}
	if (pid == 0) {
		sigset_t empty;

		if (dpy)
			close(ConnectionNumber(dpy));
		setsid();
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		signal(SIGCHLD, SIG_DFL);
		execvp(av[0], (char *const *)av);
		fprintf(stderr, "%s: execvp %s: %s\n", argv0, av[0], strerror(errno));
		_exit(127);
	}
}
