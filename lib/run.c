/*
 * libscionux: the session's runtime folder, what the root window's properties
 * are on X. A Wayland session has no root window, so its programs leave
 * each other small files in $XDG_RUNTIME_DIR/sxn-<WAYLAND_DISPLAY>/,
 * replaced whole (written aside, then renamed), and follow them with
 * inotify. Knows nothing of X or Wayland.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include "scionux.h"

const char *
dv_rundir(void)
{
	static char dir[PATH_MAX];  /* names stay under 64 */
	const char *run, *display, *slash;

	if (*dir)
		return dir;
	if (!(run = getenv("XDG_RUNTIME_DIR")) || !*run)
		return NULL;
	if (!(display = getenv("WAYLAND_DISPLAY")) || !*display)
		display = "wayland-0";
	/* WAYLAND_DISPLAY may be a path to the socket. */
	if ((slash = strrchr(display, '/')))
		display = slash + 1;
	snprintf(dir, sizeof dir, "%s/sxn-%s", run, display);
	if (mkdir(dir, 0700) < 0 && errno != EEXIST) {
		*dir = '\0';
		return NULL;
	}
	return dir;
}

int
dv_runwrite(const char *name, const char *data, size_t len)
{
	const char *dir = dv_rundir();
	char path[PATH_MAX + 64], tmp[PATH_MAX + 80];
	int fd, ok;

	if (!dir)
		return -1;
	snprintf(path, sizeof path, "%s/%s", dir, name);
	snprintf(tmp, sizeof tmp, "%s/.%s.%d", dir, name, (int)getpid());
	if ((fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)) < 0)
		return -1;
	ok = write(fd, data, len) == (ssize_t)len;
	ok = close(fd) == 0 && ok;
	if (!ok || rename(tmp, path) < 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

int
dv_runread(const char *name, char *buf, size_t size)
{
	const char *dir = dv_rundir();
	char path[PATH_MAX + 64];
	ssize_t n;
	int fd;

	if (!dir || !size)
		return -1;
	snprintf(path, sizeof path, "%s/%s", dir, name);
	if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		return -1;
	n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	return (int)n;
}

int
dv_runwatch(void)
{
	const char *dir = dv_rundir();
	int fd;

	if (!dir || (fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) < 0)
		return -1;
	/* A replaced file arrives by rename; IN_CLOSE_WRITE for anything that
	 * writes in place (echo from a shell). */
	if (inotify_add_watch(fd, dir, IN_MOVED_TO | IN_CLOSE_WRITE) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

unsigned
dv_runchanges(int fd, const char *const *names, int n)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	const struct inotify_event *ev;
	unsigned hits = 0;
	ssize_t len;
	char *p;
	int i;

	while ((len = read(fd, buf, sizeof buf)) > 0)
		for (p = buf; p < buf + len; p += sizeof *ev + ev->len) {
			ev = (const struct inotify_event *)p;
			for (i = 0; ev->len && i < n && i < 32; i++)
				if (!strcmp(ev->name, names[i]))
					hits |= 1u << i;
		}
	return hits;
}

int
dv_runchanged(int fd, const char *name)
{
	return dv_runchanges(fd, &name, 1) != 0;
}

int
dv_runlock(const char *name)
{
	const char *dir = dv_rundir();
	char path[PATH_MAX + 64];
	int fd;

	if (!dir)
		return -1;
	snprintf(path, sizeof path, "%s/%s.lock", dir, name);
	if ((fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600)) < 0)
		return -1;
	if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

int
dv_runfifo(const char *name)
{
	const char *dir = dv_rundir();
	char path[PATH_MAX + 64];

	if (!dir)
		return -1;
	snprintf(path, sizeof path, "%s/%s", dir, name);
	unlink(path);
	if (mkfifo(path, 0600) < 0)
		return -1;
	/* read and write: the FIFO never reads as ended when a writer closes */
	return open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
}

int
dv_runsend(const char *name, const char *line)
{
	const char *dir = dv_rundir();
	char path[PATH_MAX + 64];
	size_t len = strlen(line);
	ssize_t n;
	int fd;

	if (!dir)
		return -1;
	snprintf(path, sizeof path, "%s/%s", dir, name);
	/* ENXIO: nobody has it open for reading */
	if ((fd = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
		return -1;
	n = write(fd, line, len);   /* under PIPE_BUF: whole, never interleaved */
	close(fd);
	return n == (ssize_t)len ? 0 : -1;
}

/* The display's own, on X too, where there is no folder for it. */
static int
dockhold(int flags)
{
	const char *wayland = getenv("WAYLAND_DISPLAY"), *run = getenv("XDG_RUNTIME_DIR"), *x = getenv("DISPLAY");
	char path[PATH_MAX + 64];

	if (wayland && *wayland) {
		if (!dv_rundir())
			return -1;
		snprintf(path, sizeof path, "%s/dock-hold", dv_rundir());
	} else {
		char display[64];

		if (!run || !*run || !x)
			return -1;
		snprintf(display, sizeof display, "%s", x);
		display[strcspn(display, "./")] = '\0';    /* :0.0 is :0 */
		snprintf(path, sizeof path, "%s/sxn-dock-hold%s", run, display);
	}
	/* one left by an earlier dock is kept: a window may be holding it */
	if (flags == O_RDONLY && mkfifo(path, 0600) < 0 && errno != EEXIST)
		return -1;
	return open(path, flags | O_NONBLOCK | O_CLOEXEC);
}

void
dv_dockhold(void)
{
	static int fd = -1;

	/* the byte wakes the dock; the end of the file, as this closes, lets go */
	if (fd < 0 && (fd = dockhold(O_WRONLY)) >= 0 && write(fd, "\n", 1) < 0) {
		close(fd);
		fd = -1;
	}
}

int
dv_dockfifo(void)
{
	return dockhold(O_RDONLY);
}

int
dv_dockheld(int *fd)
{
	char buf[64];
	ssize_t n;

	if (*fd < 0)
		return 0;
	while ((n = read(*fd, buf, sizeof buf)) > 0)
		;
	if (n < 0)
		return errno == EAGAIN;     /* open somewhere, with nothing to say */
	/* ended: opened again, or it would read as ended for ever */
	close(*fd);
	*fd = dv_dockfifo();
	return 0;
}
