/* libdevos: the X11 half. The only part that knows about X. */
#include <stdio.h>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xinerama.h>
#include <X11/extensions/shape.h>

#include "devos.h"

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
dv_xpopup(Display *dpy, int screen, const DvVisual *v, int x, int y, int w, int h,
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
	win = XCreateWindow(dpy, RootWindow(dpy, screen), x, y, w, h, 0, v->depth, InputOutput, v->visual,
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
dv_xmonitor(Display *dpy, int screen, int *mx, int *my, int *mw, int *mh)
{
	XineramaScreenInfo *info;
	Window w;
	int px = 0, py = 0, i, n, wx, wy;
	unsigned int mask;

	*mx = *my = 0;
	*mw = DisplayWidth(dpy, screen);
	*mh = DisplayHeight(dpy, screen);
	XQueryPointer(dpy, RootWindow(dpy, screen), &w, &w, &px, &py, &wx, &wy, &mask);
	if (!XineramaIsActive(dpy) || !(info = XineramaQueryScreens(dpy, &n)))
		return;
	for (i = 0; i < n; i++)
		if (px >= info[i].x_org && px < info[i].x_org + info[i].width &&
		    py >= info[i].y_org && py < info[i].y_org + info[i].height) {
			*mx = info[i].x_org;
			*my = info[i].y_org;
			*mw = info[i].width;
			*mh = info[i].height;
			break;
		}
	XFree(info);
}

int
dv_xgrab(Display *dpy, Window win, unsigned int pointermask, Cursor cursor)
{
	int i, keyboard = 0, pointer = !pointermask;

	for (i = 0; i < 100 && !(keyboard && pointer); i++) {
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

	if (XGetWindowProperty(dpy, root, XInternAtom(dpy, "_DEVOS_MEDIA", False), 0, 1 << 20, False,
	                       AnyPropertyType, &type, &format, &len, &after, &data) != Success || !data || format != 8) {
		if (data)
			XFree(data);
		return dv_mediaparse(NULL, m);
	}
	n = dv_mediaparse((char *)data, m);
	XFree(data);
	return n;
}
