/* sxn-xsettings: the GTK theme, told to the X apps of the dwm session.
 *
 *   sxn-xsettings <file>     the file holds the theme's name
 *
 * GTK on X takes its theme from an XSETTINGS manager, which in Xfce is
 * xfsettingsd and in dwm was nobody, so apps had GTK's own light one. This is
 * one with a single setting, Net/ThemeName: whatever else a GTK program looks
 * for it finds where it did before. The file is followed, so open apps change
 * with it. It never takes the place of another manager, and ends when one
 * takes its own. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <libgen.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

#define NAME "Net/ThemeName"

static Display *dpy;
static Window win;
static Atom settings;
static uint32_t serial;
static char theme[256];

/* The file's first line; 1 when it is a new name. */
static int
readtheme(const char *path)
{
	char line[sizeof theme] = "";
	FILE *f = fopen(path, "r");

	if (!f)
		return 0;
	if (!fgets(line, sizeof line, f))
		line[0] = '\0';
	fclose(f);
	line[strcspn(line, "\n")] = '\0';
	if (!line[0] || !strcmp(line, theme))
		return 0;
	strcpy(theme, line);
	return 1;
}

static unsigned char *
put(unsigned char *p, const void *from, size_t n)
{
	memcpy(p, from, n);
	return p + (n + 3) / 4 * 4;     /* everything is padded to 4 bytes */
}

static void
publish(void)
{
	unsigned char buf[sizeof theme + 64] = { 0 }, *p = buf;
	uint32_t one = 1, len = strlen(theme);
	uint16_t namelen = strlen(NAME);

	buf[0] = *(unsigned char *)&one ? LSBFirst : MSBFirst;
	p += 4;
	p = put(p, &serial, 4);
	p = put(p, &one, 4);            /* how many settings */
	p[0] = 1;                       /* a string */
	memcpy(p + 2, &namelen, 2);
	p = put(p + 4, NAME, namelen);
	p = put(p, &serial, 4);         /* when it last changed */
	p = put(p, &len, 4);
	p = put(p, theme, len);
	XChangeProperty(dpy, win, settings, settings, 8, PropModeReplace, buf, p - buf);
	serial++;
}

int
main(int argc, char *argv[])
{
	char sel[32], *dir, *base;
	Atom selection;
	XEvent ev;
	int in;

	if (argc != 2) {
		fprintf(stderr, "usage: sxn-xsettings <file>\n");
		return 2;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "sxn-xsettings: no display\n");
		return 1;
	}
	snprintf(sel, sizeof sel, "_XSETTINGS_S%d", DefaultScreen(dpy));
	selection = XInternAtom(dpy, sel, False);
	settings = XInternAtom(dpy, "_XSETTINGS_SETTINGS", False);

	/* The folder is watched, not the file, which is replaced whole; and
	 * before the first read, so no change is missed. */
	dir = dirname(strdup(argv[1]));
	base = basename(strdup(argv[1]));
	in = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (in < 0 || inotify_add_watch(in, dir, IN_MOVED_TO | IN_CLOSE_WRITE) < 0) {
		perror("sxn-xsettings: inotify");
		return 1;
	}
	if (!readtheme(argv[1])) {
		fprintf(stderr, "sxn-xsettings: no theme in %s\n", argv[1]);
		return 1;
	}

	win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), -10, -10, 1, 1, 0, 0, 0);
	publish();
	XGrabServer(dpy);
	if (XGetSelectionOwner(dpy, selection) != None)
		return 0;               /* there is a manager already */
	XSetSelectionOwner(dpy, selection, win, CurrentTime);
	XUngrabServer(dpy);

	/* Apps open already learn that there is a manager now. */
	memset(&ev, 0, sizeof ev);
	ev.xclient.type = ClientMessage;
	ev.xclient.window = DefaultRootWindow(dpy);
	ev.xclient.message_type = XInternAtom(dpy, "MANAGER", False);
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = CurrentTime;
	ev.xclient.data.l[1] = selection;
	ev.xclient.data.l[2] = win;
	XSendEvent(dpy, DefaultRootWindow(dpy), False, StructureNotifyMask, &ev);

	for (;;) {
		struct pollfd fds[] = { { ConnectionNumber(dpy), POLLIN, 0 }, { in, POLLIN, 0 } };
		char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
		ssize_t n;
		int ours = 0;

		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			if (ev.type == SelectionClear)
				return 0;
		}
		if (poll(fds, 2, -1) < 0)
			continue;
		while ((n = read(in, buf, sizeof buf)) > 0)
			for (char *p = buf; p < buf + n;) {
				struct inotify_event *e = (struct inotify_event *)(void *)p;

				ours |= e->len && !strcmp(e->name, base);
				p += sizeof *e + e->len;
			}
		if (ours && readtheme(argv[1]))
			publish();
	}
}
