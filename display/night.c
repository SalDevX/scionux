/* The night light for the display panel: sxn-nightlight runs it, and says
 * how it goes in this display's runtime file (gammastep's pid and the
 * period), replaced as that changes and gone when it's off. The file is
 * followed with inotify; the switch runs sxn-nightlight on or off. */
#include <glib.h>
#include <glib-unix.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

#include "disp.h"

static char name[80];           /* the runtime file's */
static char *path;
static int watch = -1;

static int
readnight(void)
{
	char *text = NULL, *comm = NULL, proc[64], period[16] = "";
	int pid = 0, now = NIGHT_OFF;

	if (g_file_get_contents(path, &text, NULL, NULL) && sscanf(text, "%d %15s", &pid, period) >= 1 && pid > 0) {
		/* a file left behind by one that was killed says nothing */
		snprintf(proc, sizeof proc, "/proc/%d/comm", pid);
		if (g_file_get_contents(proc, &comm, NULL, NULL) && !strcmp(g_strchomp(comm), "gammastep"))
			now = !strcmp(period, "night") || !strcmp(period, "transition") ? NIGHT_WARM
			    : !strcmp(period, "day") ? NIGHT_DAY : NIGHT_ON;
	}
	g_free(text);
	g_free(comm);
	return now;
}

static gboolean
changed(gint fd, GIOCondition condition, gpointer data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	const struct inotify_event *ev;
	int ours = 0;
	ssize_t len;
	char *p;

	while ((len = read(fd, buf, sizeof buf)) > 0)
		for (p = buf; p < buf + len; p += sizeof *ev + ev->len) {
			ev = (const struct inotify_event *)p;
			ours |= ev->len && !strcmp(ev->name, name);
		}
	if (ours) {
		ds.night = readnight();
		dschanged();
	}
	return G_SOURCE_CONTINUE;
}

void
nightstart(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY"), *slash;
	char *gammastep = g_find_program_in_path("gammastep"), *script = g_find_program_in_path("sxn-nightlight");

	if (run && *run && gammastep && script) {
		/* named as sxn-nightlight does */
		if (display && *display) {
			slash = strrchr(display, '/');
			snprintf(name, sizeof name, "sxn-nightlight-%s", slash ? slash + 1 : display);
		} else {
			display = getenv("DISPLAY");
			display = display ? display : "";
			snprintf(name, sizeof name, "sxn-nightlight-x%s", display + (*display == ':'));
		}
		path = g_build_filename(run, name, NULL);
		if ((watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) >= 0) {
			inotify_add_watch(watch, run, IN_MOVED_TO | IN_DELETE);
			g_unix_fd_add(watch, G_IO_IN, changed, NULL);
		}
		ds.night = readnight();
	}
	g_free(gammastep);
	g_free(script);
}

void
setnight(int on)
{
	char *argv[] = { "sxn-nightlight", on ? "on" : "off", NULL };

	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}
