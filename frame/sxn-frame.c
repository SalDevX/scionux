#define _GNU_SOURCE
/* sxn-frame: the theme's colours moving slowly round the focused window.
 *
 * dwm's borders are one colour, and picom paints a rounded window's whole
 * border in one it reads off its side, so the colours are a window of our
 * own: a ring, clear inside and letting the pointer through, right above the
 * focused window and exactly over its border (or, on a floating window with
 * a title bar, over the outline of dwm's frame). It follows
 * _NET_ACTIVE_WINDOW and the windows' moves; without a compositor, or round
 * a window without a border (fullscreen), there is none and nothing runs.
 *
 * Only the ring's own pixels are computed and sent, about 30 thousand on a
 * Retina screen. The colours are the theme's frame_colors when it has them
 * (the wallpaper theme does), else its accent, magenta, blue and cyan.
 *
 * sxn-frame --still draws the same ring without moving it: no timer at all.
 *
 * SIGUSR1 stops it while the screen is locked, SIGUSR2 goes on. */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xfixes.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "scionux.h"
#include "config.h"

#define LUT       1024
#define MAXSTOPS  8
#define PARTS     8       /* four corners, four edges */
#define AWAY      -32000  /* hidden is off the screen: picom would fade an unmap */

typedef struct {
	int x, y, w, h;
	XImage *img;
	unsigned short *at;     /* each pixel's place round the ring, in LUT steps */
	unsigned char *cover;   /* how much of it is ring */
} Part;

static Display *dpy;
static int screen;
static Window root, ring, active;
static DvVisual vis;
static GC gc;
static Atom activeatom, themeatom, scaleatom, cmatom;
static double xk = 1;
static unsigned int lut[LUT][3];
static Part parts[PARTS];
static int rx, ry, rw, rh, rt;    /* the ring, in pixels; rt its thickness */
static int shown, composited, still;
static int wakefd[2];
static volatile sig_atomic_t paused, ending;

static void
onsignal(int sig)
{
	int e = errno;

	if (sig == SIGUSR1)
		paused = 1;
	else if (sig == SIGUSR2)
		paused = 0;
	else
		ending = 1;
	if (write(wakefd[1], "", 1) < 0) { /* full: it wakes anyway */ }
	errno = e;
}

/* Windows close while we ask about them. */
static int
xerror(Display *d, XErrorEvent *e)
{
	(void)d;
	(void)e;
	return 0;
}

/* ---- colours */

/* The loop: each stop blended into the next, the last into the first, in
 * linear light so the blends don't darken. */
static void
loadcolors(void)
{
	static const char *const names[] = { "accent", "magenta", "blue", "cyan" };
	double named[4][3], stops[MAXSTOPS][3];
	int have[4] = { 0 }, n = 0;
	char path[PATH_MAX + 16], line[256], key[64], val[160];
	FILE *f;

	snprintf(path, sizeof path, "%s/colors.toml", dv_themedir());
	if ((f = fopen(path, "r"))) {
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, " %63[a-z_] = \"%159[^\"]\"", key, val) != 2)
				continue;
			for (int i = 0; i < 4; i++)
				if (!strcmp(key, names[i]))
					have[i] = dv_parsehex(val, named[i]);
			if (!strcmp(key, "frame_colors"))
				for (char *p = strtok(val, " "); p && n < MAXSTOPS; p = strtok(NULL, " "))
					n += dv_parsehex(p, stops[n]);
		}
		fclose(f);
	}
	if (n < 2)
		for (int i = n = 0; i < 4; i++)
			if (have[i])
				memcpy(stops[n++], named[i], sizeof stops[0]);
	if (!n) {
		DvTheme t;

		dv_themedefaults(&t);
		memcpy(stops[n++], t.accent, sizeof stops[0]);
	}
	for (int i = 0; i < LUT; i++) {
		double p = (double)i * n / LUT, k = p - floor(p);
		const double *a = stops[(int)p % n], *b = stops[((int)p + 1) % n];

		k = k * k * (3 - 2 * k);   /* rests on each colour a little */
		for (int c = 0; c < 3; c++)
			lut[i][c] = lround(255 * dv_fromlinear(dv_tolinear(a[c]) * (1 - k) + dv_tolinear(b[c]) * k));
	}
}

/* ---- the ring */

static void
freeparts(void)
{
	for (int i = 0; i < PARTS; i++) {
		if (parts[i].img)
			XDestroyImage(parts[i].img);   /* its data too */
		free(parts[i].at);
		free(parts[i].cover);
		memset(&parts[i], 0, sizeof parts[i]);
	}
}

/* Where each pixel is along the ring's middle line, clockwise from the end
 * of the top left corner, and how much of it the ring covers. */
static void
makeparts(void)
{
	double r = fmin(dv_pixels(radius, xk), fmin(rw, rh) / 2.0);
	int c = (int)ceil(r);
	double arc = M_PI / 2 * (r - rt / 2.0), across = rw - 2 * r, down = rh - 2 * r;
	double whole = 2 * (across + down) + 4 * arc;
	const struct { int x, y, w, h; } box[PARTS] = {
		{ c, 0, rw - 2 * c, rt }, { rw - c, 0, c, c },
		{ rw - rt, c, rt, rh - 2 * c }, { rw - c, rh - c, c, c },
		{ c, rh - rt, rw - 2 * c, rt }, { 0, rh - c, c, c },
		{ 0, c, rt, rh - 2 * c }, { 0, 0, c, c },
	};
	/* how far along each part starts */
	const double from[PARTS] = {
		0, across, across + arc, across + arc + down, across + 2 * arc + down,
		2 * across + 2 * arc + down, 2 * across + 3 * arc + down, 2 * across + 3 * arc + 2 * down,
	};

	freeparts();
	for (int i = 0; i < PARTS; i++) {
		Part *p = &parts[i];

		if (box[i].w <= 0 || box[i].h <= 0)
			continue;
		p->x = box[i].x, p->y = box[i].y, p->w = box[i].w, p->h = box[i].h;
		p->at = malloc(sizeof *p->at * p->w * p->h);
		p->cover = malloc((size_t)p->w * p->h);
		p->img = XCreateImage(dpy, vis.visual, vis.depth, ZPixmap, 0, malloc(4 * (size_t)p->w * p->h),
			p->w, p->h, 32, 4 * p->w);
		if (!p->at || !p->cover || !p->img || !p->img->data) {
			fprintf(stderr, "sxn-frame: out of memory\n");
			exit(1);
		}
		for (int y = 0; y < p->h; y++)
			for (int x = 0; x < p->w; x++) {
				double px = p->x + x + 0.5, py = p->y + y + 0.5, s, cover = 1;

				if (i % 2) {   /* a corner: the angle round its middle */
					double dx = px - (i == 1 || i == 3 ? rw - r : r);
					double dy = py - (i == 3 || i == 5 ? rh - r : r);
					double d = hypot(dx, dy);
					double a = atan2(dy, dx) + (i == 1 ? M_PI / 2 : i == 3 ? 0 : i == 5 ? -M_PI / 2 : M_PI);

					a = remainder(a, 2 * M_PI);
					s = from[i] + fmin(1, fmax(0, a / (M_PI / 2))) * arc;
					cover = fmin(fmin(1, fmax(0, r - d + 0.5)), fmin(1, fmax(0, d - (r - rt) + 0.5)));
				} else {
					s = from[i] + (i == 0 ? px - r : i == 2 ? py - r : i == 4 ? rw - r - px : rh - r - py);
				}
				p->at[y * p->w + x] = (int)(s / whole * LUT + LUT) % LUT;
				p->cover[y * p->w + x] = lround(cover * 255);
			}
	}
}

static double
now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void
drawring(void)
{
	int phase = still ? 0 : LUT - 1 - (int)(fmod(now() / turnsecs, 1) * LUT) % LUT;

	for (int i = 0; i < PARTS; i++) {
		Part *p = &parts[i];
		unsigned int *out;

		if (!p->img)
			continue;
		out = (unsigned int *)(void *)p->img->data;
		for (int n = p->w * p->h, j = 0; j < n; j++) {
			const unsigned int *c = lut[(p->at[j] + phase) % LUT];
			unsigned int a = p->cover[j];

			out[j] = a == 255 ? 0xff000000u | c[0] << 16 | c[1] << 8 | c[2]
				: a << 24 | (c[0] * a / 255) << 16 | (c[1] * a / 255) << 8 | c[2] * a / 255;
		}
		XPutImage(dpy, ring, gc, p->img, 0, 0, p->x, p->y, p->w, p->h);
	}
	XFlush(dpy);
}

static void
hide(void)
{
	if (shown)
		XMoveWindow(dpy, ring, AWAY, AWAY);
	shown = 0;
}

static int
hasclass(Window w, const char *class)
{
	XClassHint h = { 0 };
	int is;

	if (!XGetClassHint(dpy, w, &h))
		return 0;
	is = h.res_class && !strcmp(h.res_class, class);
	XFree(h.res_name);
	XFree(h.res_class);
	return is;
}

/* Puts the ring round the focused window as it is now. */
static void
place(void)
{
	Window r, parent, *all = NULL;
	XWindowAttributes wa, fa, at;
	unsigned int n = 0;
	int i, self = -1, mine = -1, x, y, w, h, t, between = 0;

	if (!active || !composited || paused || !XGetWindowAttributes(dpy, active, &wa)
	    || wa.map_state != IsViewable || !XQueryTree(dpy, root, &r, &parent, &all, &n)) {
		hide();
		return;
	}
	for (i = 0; i < (int)n; i++) {
		if (all[i] == active)
			self = i;
		if (all[i] == ring)
			mine = i;
	}
	x = wa.x, y = wa.y, w = wa.width + 2 * wa.border_width, h = wa.height + 2 * wa.border_width;
	t = wa.border_width;
	/* a title bar's frame, right below its window */
	if (self > 0 && !t && hasclass(all[self - 1], "sxn-titlebar") && XGetWindowAttributes(dpy, all[self - 1], &fa)
	    && fa.x <= x && fa.y <= y && fa.x + fa.width + 2 * fa.border_width >= x + w) {
		x = fa.x, y = fa.y;
		w = fa.width + 2 * fa.border_width, h = fa.height + 2 * fa.border_width;
		t = fa.border_width;
	}
	if (self < 0 || t < 1 || w < 8 || h < 8) {   /* gone, or fullscreen */
		XFree(all);
		hide();
		return;
	}
	t = MAX(t, dv_pixels(border, xk));
	/* Right above its window, but for dwm's handles (InputOnly), which it
	 * keeps there itself. */
	for (i = self + 1; i < mine && !between; i++)
		between = !XGetWindowAttributes(dpy, all[i], &at) || at.class != InputOnly;
	XFree(all);
	if (!shown || mine < self || between || x != rx || y != ry || w != rw || h != rh) {
		XWindowChanges wc = { .x = x, .y = y, .width = w, .height = h, .sibling = active, .stack_mode = Above };
		unsigned int mask = CWX | CWY | CWWidth | CWHeight;

		if (mine < self || between)
			mask |= CWSibling | CWStackMode;
		XConfigureWindow(dpy, ring, mask, &wc);
	}
	rx = x, ry = y;
	if (w != rw || h != rh || t != rt || !parts[0].img) {
		rw = w, rh = h, rt = t;
		makeparts();
	}
	shown = 1;
	drawring();
}

static void
readactive(void)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = NULL;

	active = None;
	if (XGetWindowProperty(dpy, root, activeatom, 0, 1, False, XA_WINDOW, &type, &format, &n, &after, &data)
	    == Success && data) {
		if (format == 32 && n == 1)
			active = *(Window *)(void *)data;
		XFree(data);
	}
}

/* What an event changes: 1 when the ring has to be placed again. */
static int
handle(XEvent *ev, int fixes)
{
	switch (ev->type) {
	case PropertyNotify:
		if (ev->xproperty.atom == activeatom) {
			readactive();
			return 1;
		}
		if (ev->xproperty.atom == themeatom) {
			loadcolors();
			return 1;
		}
		if (ev->xproperty.atom == scaleatom) {
			xk = dv_xscale(dpy);
			rw = 0;
			return 1;
		}
		return 0;
	case ConfigureNotify:
		return ev->xconfigure.window != ring;
	case MapNotify:
	case UnmapNotify:
	case DestroyNotify:
	case CirculateNotify:
	case ReparentNotify:
		return ev->xany.window == root;
	case Expose:
		return ev->xexpose.window == ring && !ev->xexpose.count;
	}
	if (ev->type == fixes + XFixesSelectionNotify) {
		composited = ((XFixesSelectionNotifyEvent *)(void *)ev)->owner != None;
		return 1;
	}
	return 0;
}

int
main(int argc, char *argv[])
{
	XSetWindowAttributes wa = { .override_redirect = True, .event_mask = ExposureMask };
	XClassHint hint = { "sxn-frame", "sxn-frame" };
	struct sigaction sa = { .sa_handler = onsignal };
	char name[32], junk[64];
	int fixes = 0, error;
	double next = 0;

	still = argc == 2 && !strcmp(argv[1], "--still");
	if (argc > 1 && !still) {
		fprintf(stderr, "usage: sxn-frame [--still]\n");
		return 2;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "sxn-frame: can't open the display\n");
		return 1;
	}
	XSetErrorHandler(xerror);
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	if (dv_xowned(dpy, dv_xselection(dpy, screen, "_SXN_FRAME")))
		return 0;   /* one a display */
	dv_xvisual(dpy, screen, &vis);
	if (vis.depth != 32 || !XFixesQueryExtension(dpy, &fixes, &error)) {
		fprintf(stderr, "sxn-frame: this display can't show it\n");
		return 1;
	}
	if (pipe2(wakefd, O_NONBLOCK | O_CLOEXEC) < 0)
		return 1;
	sigaction(SIGUSR1, &sa, NULL);
	sigaction(SIGUSR2, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	wa.colormap = vis.cmap;
	ring = XCreateWindow(dpy, root, AWAY, AWAY, 1, 1, 0, vis.depth, InputOutput, vis.visual,
		CWOverrideRedirect | CWEventMask | CWColormap | CWBackPixel | CWBorderPixel, &wa);
	XSetClassHint(dpy, ring, &hint);
	XStoreName(dpy, ring, "sxn-frame");
	dv_xpassthrough(dpy, ring);
	XSetSelectionOwner(dpy, dv_xselection(dpy, screen, "_SXN_FRAME"), ring, CurrentTime);
	gc = XCreateGC(dpy, ring, 0, NULL);
	XSetGraphicsExposures(dpy, gc, False);

	activeatom = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
	themeatom = XInternAtom(dpy, "_SXN_THEME", False);
	scaleatom = XInternAtom(dpy, "_SXN_SCALE", False);
	snprintf(name, sizeof name, "_NET_WM_CM_S%d", screen);
	cmatom = XInternAtom(dpy, name, False);
	XSelectInput(dpy, root, PropertyChangeMask | SubstructureNotifyMask);
	XFixesSelectSelectionInput(dpy, root, cmatom, XFixesSetSelectionOwnerNotifyMask
		| XFixesSelectionWindowDestroyNotifyMask | XFixesSelectionClientCloseNotifyMask);
	composited = XGetSelectionOwner(dpy, cmatom) != None;
	xk = dv_xscale(dpy);
	loadcolors();
	readactive();
	XMapWindow(dpy, ring);
	place();

	while (!ending) {
		struct pollfd fds[2] = { { ConnectionNumber(dpy), POLLIN, 0 }, { wakefd[0], POLLIN, 0 } };
		int again = 0;
		double left;

		XFlush(dpy);
		left = shown && !still ? fmax(0, next - now()) : -1;
		if (!XEventsQueued(dpy, QueuedAlready) && poll(fds, 2, left < 0 ? -1 : (int)ceil(left * 1000)) < 0
		    && errno != EINTR)
			break;
		if (read(wakefd[0], junk, sizeof junk) > 0)
			again = 1;
		while (XPending(dpy)) {
			XEvent ev;

			XNextEvent(dpy, &ev);
			again |= handle(&ev, fixes);
		}
		if (again)
			place();
		else if (shown && !still && now() >= next)
			drawring();
		else
			continue;
		next = now() + 1.0 / fps;
	}
	XCloseDisplay(dpy);
	return 0;
}
