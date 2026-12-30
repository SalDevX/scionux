/* sxn-hold <command> [argument...]: runs a command that makes picom set
 * itself up anew, with the screen held as it looks until picom has drawn it
 * again. picom rereads its settings by ending and starting over, and for
 * that moment the screen flashes: bare windows, then nothing.
 *
 * The picture is on two windows. One is the last child of the root, for while
 * nothing composites; the other a child of the composite overlay window, over
 * whatever picom draws there. Neither takes input, so the pointer goes on.
 * Without a compositor the command simply runs. */
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xfixes.h>

#include "../lib/scionux.h"

enum {
	noticems = 600,   /* for picom to notice; it was not its settings if it hasn't */
	startms  = 3000,  /* and to be back */
	drawms   = 100,   /* to have its overlay up */
	lastms   = 300,   /* to have drawn the screen without our window */
};

static Display *dpy;
static Atom manager;
static int fixes;

static long long
now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* Until the compositor has gone (there 0) or come (1): whether it did in ms. */
static int
await(int there, int ms)
{
	long long end = now() + ms;
	struct pollfd p = { .fd = ConnectionNumber(dpy), .events = POLLIN };
	XEvent ev;

	for (;;) {
		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			if (ev.type == fixes + XFixesSelectionNotify
			&& (((XFixesSelectionNotifyEvent *)&ev)->owner != None) == there)
				return 1;
		}
		if (now() >= end)
			return 0;
		poll(&p, 1, (int)(end - now()));
	}
}

static Window
cover(Window parent, Pixmap picture, int w, int h)
{
	XSetWindowAttributes wa = { .override_redirect = True, .background_pixmap = picture };
	long bare = 0;
	Window win = XCreateWindow(dpy, parent, 0, 0, w, h, 0, CopyFromParent, InputOutput, CopyFromParent,
		CWOverrideRedirect | CWBackPixmap, &wa);
	Atom type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DND", False);

	XSetClassHint(dpy, win, &(XClassHint){ "sxn-hold", "sxn-hold" });
	XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace,
		(unsigned char *)&type, 1);
	XChangeProperty(dpy, win, XInternAtom(dpy, "_COMPTON_SHADOW", False), XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&bare, 1);
	dv_xpassthrough(dpy, win);
	XMapRaised(dpy, win);
	return win;
}

int
main(int argc, char *argv[])
{
	XGCValues gv = { .subwindow_mode = IncludeInferiors };
	int screen, w, h, i, status = 127;
	Window root, over, below;
	Pixmap picture;
	char name[32];
	pid_t pid;

	if (argc < 2) {
		fputs("usage: sxn-hold <command> [argument...]\n", stderr);
		return 2;
	}
	if ((dpy = XOpenDisplay(NULL))) {
		screen = DefaultScreen(dpy);
		root = RootWindow(dpy, screen);
		snprintf(name, sizeof name, "_NET_WM_CM_S%d", screen);
		manager = XInternAtom(dpy, name, False);
	}
	if (!dpy || XGetSelectionOwner(dpy, manager) == None || !XFixesQueryExtension(dpy, &fixes, &i)
	|| !XCompositeQueryExtension(dpy, &i, &i)) {
		execvp(argv[1], argv + 1);
		perror(argv[1]);
		return 127;
	}
	XFixesSelectSelectionInput(dpy, root, manager, XFixesSetSelectionOwnerNotifyMask
		| XFixesSelectionWindowDestroyNotifyMask | XFixesSelectionClientCloseNotifyMask);
	w = DisplayWidth(dpy, screen), h = DisplayHeight(dpy, screen);
	picture = XCreatePixmap(dpy, root, w, h, DefaultDepth(dpy, screen));
	XCopyArea(dpy, root, picture, XCreateGC(dpy, root, GCSubwindowMode, &gv), 0, 0, w, h, 0, 0);
	over = cover(XCompositeGetOverlayWindow(dpy, root), picture, w, h);
	XSync(dpy, False);
	below = cover(root, picture, w, h);
	XSync(dpy, False);

	if ((pid = fork()) == 0) {
		close(ConnectionNumber(dpy));
		execvp(argv[1], argv + 1);
		_exit(127);
	}
	if (pid > 0)
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
	if (await(0, noticems) && await(1, startms))
		usleep(drawms * 1000);
	XDestroyWindow(dpy, below);
	XSync(dpy, False);
	usleep(lastms * 1000);
	XDestroyWindow(dpy, over);
	XCloseDisplay(dpy);
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
