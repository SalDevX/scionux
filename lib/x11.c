/* libscionux: the X11 half. The only part that knows about X. */
#include <math.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include <X11/XF86keysym.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xinerama.h>
#include <X11/extensions/shape.h>
#include <cairo/cairo-xlib.h>

#include "scionux.h"

double
dv_xscale(Display *dpy)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = NULL;
	double k = 1;

	if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), XInternAtom(dpy, "_SXN_SCALE", False), 0, 1, False,
	                       XA_CARDINAL, &type, &format, &n, &after, &data) == Success && data) {
		if (format == 32 && n == 1 && *(long *)data >= 100 && *(long *)data <= 400)
			k = *(long *)data / 100.0;
		XFree(data);
	}
	return k;
}

void
dv_xpointersize(double was, double now)
{
	const char *size = getenv("XCURSOR_SIZE");
	char v[16];

	if (!size || atoi(size) <= 0)
		return;
	snprintf(v, sizeof v, "%d", (int)round(atoi(size) * now / was));
	setenv("XCURSOR_SIZE", v, 1);
}

cairo_surface_t *
dv_xsurface(Display *dpy, Drawable d, Visual *visual, int w, int h, double k)
{
	cairo_surface_t *s = cairo_xlib_surface_create(dpy, d, visual, dv_pixels(w, k), dv_pixels(h, k));

	if (k != 1)
		cairo_surface_set_device_scale(s, k, k);
	return s;
}

void
dv_xresize(cairo_surface_t *s, int w, int h)
{
	double k, ky;

	cairo_surface_get_device_scale(s, &k, &ky);
	cairo_xlib_surface_set_size(s, dv_pixels(w, k), dv_pixels(h, k));
}

void
dv_xvisual(Display *dpy, int screen, DvVisual *v)
{
	XVisualInfo vi;

	if (XMatchVisualInfo(dpy, screen, 32, TrueColor, &vi)) {
		v->visual = vi.visual;
		v->depth = vi.depth;
		v->cmap = XCreateColormap(dpy, RootWindow(dpy, screen), v->visual, AllocNone);
	} else {
		v->visual = DefaultVisual(dpy, screen);
		v->depth = DefaultDepth(dpy, screen);
		v->cmap = DefaultColormap(dpy, screen);
	}
}

Window
dv_xpopup(Display *dpy, int screen, const DvVisual *v, int x, int y, int w, int h, double k,
          const char *name, const char *type)
{
	XSetWindowAttributes wa = { 0 };
	char typename[96];
	Atom prop, value;
	Window win;

	wa.override_redirect = True;
	wa.background_pixel = 0;
	wa.border_pixel = 0;
	wa.colormap = v->cmap;
	win = XCreateWindow(dpy, RootWindow(dpy, screen), (int)round(x * k), (int)round(y * k), dv_pixels(w, k),
	                    dv_pixels(h, k), 0, v->depth, InputOutput, v->visual,
	                    CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap, &wa);
	XStoreName(dpy, win, name);
	XSetClassHint(dpy, win, &(XClassHint){ (char *)name, (char *)name });
	if (type) {
		snprintf(typename, sizeof typename, "_NET_WM_WINDOW_TYPE_%s", type);
		prop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
		value = XInternAtom(dpy, typename, False);
		XChangeProperty(dpy, win, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *)&value, 1);
	}
	return win;
}

void
dv_xplace(Display *dpy, Window win, int x, int y, int w, int h, double k)
{
	XMoveResizeWindow(dpy, win, (int)round(x * k), (int)round(y * k), dv_pixels(w, k), dv_pixels(h, k));
}

void
dv_xunits(XEvent *ev, double k)
{
	if (k == 1)
		return;
	switch (ev->type) {
	case ButtonPress:
	case ButtonRelease:
		ev->xbutton.x = (int)floor(ev->xbutton.x / k);
		ev->xbutton.y = (int)floor(ev->xbutton.y / k);
		ev->xbutton.x_root = (int)floor(ev->xbutton.x_root / k);
		ev->xbutton.y_root = (int)floor(ev->xbutton.y_root / k);
		break;
	case MotionNotify:
		ev->xmotion.x = (int)floor(ev->xmotion.x / k);
		ev->xmotion.y = (int)floor(ev->xmotion.y / k);
		ev->xmotion.x_root = (int)floor(ev->xmotion.x_root / k);
		ev->xmotion.y_root = (int)floor(ev->xmotion.y_root / k);
		break;
	case EnterNotify:
	case LeaveNotify:
		ev->xcrossing.x = (int)floor(ev->xcrossing.x / k);
		ev->xcrossing.y = (int)floor(ev->xcrossing.y / k);
		ev->xcrossing.x_root = (int)floor(ev->xcrossing.x_root / k);
		ev->xcrossing.y_root = (int)floor(ev->xcrossing.y_root / k);
		break;
	}
}

void
dv_xpassthrough(Display *dpy, Window win)
{
	XShapeCombineRectangles(dpy, win, ShapeInput, 0, 0, NULL, 0, ShapeSet, Unsorted);
}

Atom
dv_xselection(Display *dpy, int screen, const char *prefix)
{
	char name[96];

	snprintf(name, sizeof name, "%s_S%d", prefix, screen);
	return XInternAtom(dpy, name, False);
}

int
dv_xowned(Display *dpy, Atom sel)
{
	return XGetSelectionOwner(dpy, sel) != None;
}

void
dv_xmonitor(Display *dpy, int screen, double k, int *mx, int *my, int *mw, int *mh)
{
	XineramaScreenInfo *info;
	Window w;
	int px = 0, py = 0, i, n, wx, wy;
	unsigned int mask;

	*mx = *my = 0;
	*mw = DisplayWidth(dpy, screen);
	*mh = DisplayHeight(dpy, screen);
	XQueryPointer(dpy, RootWindow(dpy, screen), &w, &w, &px, &py, &wx, &wy, &mask);
	info = XineramaIsActive(dpy) ? XineramaQueryScreens(dpy, &n) : NULL;
	for (i = 0; info && i < n; i++)
		if (px >= info[i].x_org && px < info[i].x_org + info[i].width &&
		    py >= info[i].y_org && py < info[i].y_org + info[i].height) {
			*mx = info[i].x_org;
			*my = info[i].y_org;
			*mw = info[i].width;
			*mh = info[i].height;
			break;
		}
	if (info)
		XFree(info);
	*mx = (int)round(*mx / k);
	*my = (int)round(*my / k);
	*mw = dv_pixels(*mw, 1 / k);
	*mh = dv_pixels(*mh, 1 / k);
}

static int
keyheld(Display *dpy)
{
	char keys[32];
	size_t i;

	XQueryKeymap(dpy, keys);
	for (i = 0; i < sizeof keys && !keys[i]; i++);
	return i < sizeof keys;
}

int
dv_xgrab(Display *dpy, Window win, unsigned int pointermask, Cursor cursor)
{
	int i, keyboard = 0, pointer = !pointermask;

	/* the shortcut that ran this keeps the keyboard until its key is up:
	 * a second, and up to ten while one is still held */
	for (i = 0; !(keyboard && pointer) && (i < 100 || (i < 1000 && keyheld(dpy))); i++) {
		if (!pointer)
			pointer = XGrabPointer(dpy, win, False, pointermask, GrabModeAsync, GrabModeAsync,
			                       None, cursor, CurrentTime) == GrabSuccess;
		if (!keyboard)
			keyboard = XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
		if (!(keyboard && pointer))
			usleep(10000);
	}
	return (keyboard ? DV_GRABKEYBOARD : 0) | (pointer && pointermask ? DV_GRABPOINTER : 0);
}

/* A GLib source for the X connection, as GDK's: before each wait it flushes
 * and checks Xlib's own queue, since a reply can bring events into it while
 * the descriptor stays quiet. */
typedef struct {
	GSource source;
	GPollFD fd;
	Display *dpy;
	void (*fn)(XEvent *, void *);
	void *data;
} Watch;

static gboolean
xprepare(GSource *s, gint *timeout)
{
	Watch *w = (Watch *)s;

	XFlush(w->dpy);
	*timeout = -1;
	return XPending(w->dpy) > 0;
}

static gboolean
xcheck(GSource *s)
{
	Watch *w = (Watch *)s;

	return (w->fd.revents & G_IO_IN) || XPending(w->dpy) > 0;
}

static gboolean
xdispatch(GSource *s, GSourceFunc cb, gpointer p)
{
	Watch *w = (Watch *)s;
	XEvent ev;

	while (XPending(w->dpy)) {
		XNextEvent(w->dpy, &ev);
		w->fn(&ev, w->data);
	}
	return G_SOURCE_CONTINUE;
}

static GSourceFuncs xfuncs = { xprepare, xcheck, xdispatch, NULL, NULL, NULL };

unsigned int
dv_xwatch(Display *dpy, void (*fn)(XEvent *, void *), void *data)
{
	Watch *w = (Watch *)g_source_new(&xfuncs, sizeof(Watch));
	unsigned int id;

	w->dpy = dpy;
	w->fn = fn;
	w->data = data;
	w->fd.fd = ConnectionNumber(dpy);
	w->fd.events = G_IO_IN;
	g_source_add_poll(&w->source, &w->fd);
	id = g_source_attach(&w->source, NULL);
	g_source_unref(&w->source);
	return id;
}

int
dv_xmedia(Display *dpy, Window root, DvMedia *m)
{
	Atom type;
	int format, n;
	unsigned long len, after;
	unsigned char *data = NULL;

	if (XGetWindowProperty(dpy, root, XInternAtom(dpy, "_SXN_MEDIA", False), 0, 1 << 20, False,
	                       AnyPropertyType, &type, &format, &len, &after, &data) != Success || !data || format != 8) {
		if (data)
			XFree(data);
		return dv_mediaparse(NULL, m);
	}
	n = dv_mediaparse((char *)data, m);
	XFree(data);
	return n;
}

/* dwm's table for these keys (dwm/config.h): Shift goes to the end of the
 * range, Alt takes a smaller step, Ctrl with the screen keys is the keyboard
 * light. Keep the two in step. */
static const struct {
	unsigned int mods;
	KeySym sym;
	const char *argv[4];
} levelkeys[] = {
	{ 0,           XF86XK_AudioRaiseVolume,  { "sxn-volume", "+5" } },
	{ 0,           XF86XK_AudioLowerVolume,  { "sxn-volume", "-5" } },
	{ Mod1Mask,    XF86XK_AudioRaiseVolume,  { "sxn-volume", "+1" } },
	{ Mod1Mask,    XF86XK_AudioLowerVolume,  { "sxn-volume", "-1" } },
	{ 0,           XF86XK_AudioMute,         { "sxn-volume", "mute-toggle" } },
	{ 0,           XF86XK_AudioMicMute,      { "sxn-mic-mute" } },
	{ 0,           XF86XK_MonBrightnessUp,   { "sxn-brightness", "display", "5%+" } },
	{ 0,           XF86XK_MonBrightnessDown, { "sxn-brightness", "display", "5%-" } },
	{ ShiftMask,   XF86XK_MonBrightnessUp,   { "sxn-brightness", "display", "100%" } },
	{ ShiftMask,   XF86XK_MonBrightnessDown, { "sxn-brightness", "display", "1%" } },
	{ Mod1Mask,    XF86XK_MonBrightnessUp,   { "sxn-brightness", "display", "1%+" } },
	{ Mod1Mask,    XF86XK_MonBrightnessDown, { "sxn-brightness", "display", "1%-" } },
	{ 0,           XF86XK_KbdBrightnessUp,   { "sxn-brightness", "keyboard", "10%+" } },
	{ 0,           XF86XK_KbdBrightnessDown, { "sxn-brightness", "keyboard", "10%-" } },
	{ ControlMask, XF86XK_MonBrightnessUp,   { "sxn-brightness", "keyboard", "10%+" } },
	{ ControlMask, XF86XK_MonBrightnessDown, { "sxn-brightness", "keyboard", "10%-" } },
};

int
dv_xlevelkey(XKeyEvent *e)
{
	KeySym sym = XLookupKeysym(e, 0);
	unsigned int mods = e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
	size_t i;
	pid_t pid;

	for (i = 0; i < sizeof levelkeys / sizeof *levelkeys; i++)
		if (levelkeys[i].sym == sym && levelkeys[i].mods == mods)
			break;
	if (i == sizeof levelkeys / sizeof *levelkeys)
		return 0;
	/* twice, so the command is nobody's child to reap and outlives us */
	if ((pid = fork()) == 0) {
		close(ConnectionNumber(e->display));
		setsid();
		if (fork() == 0) {
			execvp(levelkeys[i].argv[0], (char **)levelkeys[i].argv);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
	return 1;
}
