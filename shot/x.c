/*
 * sxn-shot on X. The screen is held still while the box is drawn: a picture
 * of it, and the same darkened, both kept by the X server, which a window over
 * everything shows; so it needs no compositor, and a menu that's open can be
 * taken. Once a long page's box is chosen that window goes, and four strips
 * round the box and the bar are windows of their own. The wheel is XTest's,
 * turned over the box with the pointer put back where it was.
 */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "shot.h"
#include "config.h"

static Display *dpy;
static int screen, sw, sh;
static double k;
static Window root, win, bar, strips[4];
static Pixmap bright, dim, back;
static cairo_surface_t *sbright, *sdim, *sback, *swin, *sbar;
static Box shown;        /* what the last box covered, its outline too */
static int hinted = -1;  /* the hint on screen: longpage's value */

static cairo_surface_t *
surfaceof(Drawable d, int w, int h)
{
	return cairo_xlib_surface_create(dpy, d, DefaultVisual(dpy, screen), w, h);
}

static uint32_t *
pixels(Drawable d, Box b, int *w, int *h)
{
	XImage *im;
	uint32_t *px;
	int x, y;

	if (b.x < 0)
		b.w += b.x, b.x = 0;
	if (b.y < 0)
		b.h += b.y, b.y = 0;
	if (b.x + b.w > sw)
		b.w = sw - b.x;
	if (b.y + b.h > sh)
		b.h = sh - b.y;
	if (b.w <= 0 || b.h <= 0 || !(im = XGetImage(dpy, d, b.x, b.y, b.w, b.h, AllPlanes, ZPixmap)))
		return NULL;
	if (im->bits_per_pixel != 32 || !(px = malloc(sizeof *px * b.w * b.h))) {
		XDestroyImage(im);
		return NULL;
	}
	for (y = 0; y < b.h; y++) {
		uint32_t *row = (uint32_t *)(im->data + (size_t)y * im->bytes_per_line);

		for (x = 0; x < b.w; x++)
			px[(size_t)y * b.w + x] = row[x] & 0xffffff;
	}
	XDestroyImage(im);
	*w = b.w;
	*h = b.h;
	return px;
}

static uint32_t *
xgrab(Box b, int *w, int *h)
{
	return pixels(phase == Choosing ? bright : root, b, w, h);
}

static Box
hintbox(void)
{
	int w, h;

	hintsize(&w, &h);
	w = (int)ceil(w * k);
	h = (int)ceil(h * k);
	return (Box){ area.x + (area.w - w) / 2, area.y + (int)(48 * k), w, h };
}

/* Draws b's part of the choosing window: in the back pixmap, then at once. */
static void
paint(Box b)
{
	cairo_t *cr = cairo_create(sback);
	Box hint = hintbox();
	int e = (int)ceil(edgew * k);
	GC gc = DefaultGC(dpy, screen);

	cairo_rectangle(cr, b.x, b.y, b.w, b.h);
	cairo_clip(cr);
	cairo_set_source_surface(cr, sdim, 0, 0);
	cairo_paint(cr);
	if (box.w) {
		dv_rgba(cr, theme.accent, 1);
		cairo_rectangle(cr, box.x - e, box.y - e, box.w + 2 * e, box.h + 2 * e);
		cairo_fill(cr);
		cairo_set_source_surface(cr, sbright, 0, 0);
		cairo_rectangle(cr, box.x, box.y, box.w, box.h);
		cairo_fill(cr);
	} else {
		cairo_translate(cr, hint.x, hint.y);
		cairo_scale(cr, k, k);
		drawhint(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(sback);
	XCopyArea(dpy, back, win, gc, b.x, b.y, b.w, b.h, b.x, b.y);
}

static void
xshow(void)
{
	int e = (int)ceil(edgew * k), x1, y1;
	Box now = { box.x - e, box.y - e, box.w + 2 * e, box.h + 2 * e }, u;
	cairo_t *cr;

	if (phase == Scrolling) {
		cr = cairo_create(sbar);
		dv_rgba(cr, theme.bg, 1);
		cairo_paint(cr);
		drawbar(cr);
		cairo_destroy(cr);
		cairo_surface_flush(sbar);
		XFlush(dpy);
		return;
	}
	if (!box.w || !shown.w || hinted != longpage) {   /* the hint comes or goes */
		hinted = longpage;
		paint((Box){ 0, 0, sw, sh });
	} else {
		x1 = fmax(shown.x + shown.w, now.x + now.w);
		y1 = fmax(shown.y + shown.h, now.y + now.h);
		u.x = fmin(shown.x, now.x);
		u.y = fmin(shown.y, now.y);
		u.w = x1 - u.x;
		u.h = y1 - u.y;
		paint(u);
	}
	shown = box.w ? now : (Box){ 0 };
	XFlush(dpy);
}

static void
name(Window w)
{
	XClassHint ch = { "sxn-shot", "sxn-shot" };
	Atom type;

	XStoreName(dpy, w, "sxn-shot");
	XSetClassHint(dpy, w, &ch);
	/* the compositor neither shades nor fades this kind, into the picture */
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DND", False);
	XChangeProperty(dpy, w, XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace,
		(unsigned char *)&type, 1);
}

static unsigned long
pixel(const double c[3])
{
	return (unsigned long)lround(c[0] * 255) << 16 | (unsigned long)lround(c[1] * 255) << 8 | lround(c[2] * 255);
}

static void
xscrolling(void)
{
	int e = (int)ceil(edgew * k), i;
	Box s[4] = { { box.x - e, box.y - e, box.w + 2 * e, e }, { box.x - e, box.y + box.h, box.w + 2 * e, e },
		{ box.x - e, box.y, e, box.h }, { box.x + box.w, box.y, e, box.h } };
	XSetWindowAttributes wa = { .override_redirect = True, .background_pixel = pixel(theme.accent) };

	XUngrabPointer(dpy, CurrentTime);
	XDestroyWindow(dpy, win);
	for (i = 0; i < 4; i++) {
		strips[i] = XCreateWindow(dpy, root, s[i].x, s[i].y, s[i].w, s[i].h, 0, CopyFromParent, InputOutput,
			CopyFromParent, CWOverrideRedirect | CWBackPixel, &wa);
		name(strips[i]);
		dv_xpassthrough(dpy, strips[i]);
		XMapRaised(dpy, strips[i]);
	}
	wa.background_pixel = pixel(theme.bg);
	bar = XCreateWindow(dpy, root, barbox.x, barbox.y, barbox.w, barbox.h, 0, CopyFromParent, InputOutput,
		CopyFromParent, CWOverrideRedirect | CWBackPixel, &wa);
	name(bar);
	XDefineCursor(dpy, bar, XCreateFontCursor(dpy, XC_left_ptr));
	XSelectInput(dpy, bar, ButtonPressMask | ExposureMask);
	sbar = surfaceof(bar, barbox.w, barbox.h);
	cairo_surface_set_device_scale(sbar, k, k);
	XMapRaised(dpy, bar);
	XSync(dpy, False);
	XGrabKeyboard(dpy, bar, True, GrabModeAsync, GrabModeAsync, CurrentTime);   /* it was the other window's */
}

static void
xwheel(int n)
{
	Window d;
	int x, y, i, wx, wy, button = n < 0 ? 4 : 5;
	unsigned int mask;

	XQueryPointer(dpy, root, &d, &d, &x, &y, &wx, &wy, &mask);
	XWarpPointer(dpy, None, root, 0, 0, 0, 0, box.x + box.w / 2, box.y + box.h / 2);
	for (i = 0; i < abs(n); i++) {
		XTestFakeButtonEvent(dpy, button, True, CurrentTime);
		XTestFakeButtonEvent(dpy, button, False, CurrentTime);
	}
	XSync(dpy, False);
	XWarpPointer(dpy, None, root, 0, 0, 0, 0, x, y);
	XFlush(dpy);
}

static void
event(XEvent *ev)
{
	switch (ev->type) {
	case Expose:
		if (ev->xexpose.window == win && phase == Choosing)
			paint((Box){ ev->xexpose.x, ev->xexpose.y, ev->xexpose.width, ev->xexpose.height });
		else if (phase == Scrolling)
			xshow();
		break;
	case ButtonPress:
		pressed(ev->xbutton.x_root, ev->xbutton.y_root, ev->xbutton.button);
		break;
	case ButtonRelease:
		if (ev->xbutton.button == 1)
			released(ev->xbutton.x_root, ev->xbutton.y_root);
		break;
	case MotionNotify:
		while (XCheckTypedEvent(dpy, MotionNotify, ev));
		dragged(ev->xmotion.x_root, ev->xmotion.y_root);
		break;
	case KeyPress:
		switch (XLookupKeysym(&ev->xkey, 0)) {
		case XK_Escape: case XK_q: key(KeyCancel); break;
		case XK_Return: case XK_KP_Enter: key(KeyDone); break;
		case XK_s: key(KeyLong); break;
		case XK_a: case XK_space: key(KeyAuto); break;
		}
		break;
	}
}

static int
xwait(int ms)
{
	struct pollfd p = { ConnectionNumber(dpy), POLLIN, 0 };
	XEvent ev;

	if (!XPending(dpy))
		poll(&p, 1, ms);
	if (p.revents & (POLLHUP | POLLERR))
		return -1;
	while (XPending(dpy)) {
		XNextEvent(dpy, &ev);
		event(&ev);
	}
	return 0;
}

static void
xclose(void)
{
	XCloseDisplay(dpy);   /* its windows and grabs go with it */
}

int
xopen(Host *s, int color)
{
	XGCValues gv = { .subwindow_mode = IncludeInferiors };
	XSetWindowAttributes wa = { .override_redirect = True };
	int depth;
	int mx, my, mw, mh;
	GC gc;
	cairo_t *cr;
	Cursor cursor;
	char owner[32];

	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-shot: can't open the display\n", stderr);
		return 0;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	depth = DefaultDepth(dpy, screen);
	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	k = dv_xscale(dpy);
	dv_iconscale(k);
	dv_xmonitor(dpy, screen, 1, &mx, &my, &mw, &mh);
	area = (Box){ mx, my, mw, mh };

	/* A menu that ran this is gone from the server at once, but on the
	 * screen only when the compositor has drawn it again, and it doesn't
	 * say when: without this the menu stayed in the picture held still. */
	snprintf(owner, sizeof owner, "_NET_WM_CM_S%d", screen);
	if (XGetSelectionOwner(dpy, XInternAtom(dpy, owner, False)) != None)
		usleep(repaintms * 1000);

	bright = XCreatePixmap(dpy, root, sw, sh, depth);
	dim = XCreatePixmap(dpy, root, sw, sh, depth);
	back = XCreatePixmap(dpy, root, sw, sh, depth);
	gc = XCreateGC(dpy, root, GCSubwindowMode, &gv);
	XCopyArea(dpy, root, bright, gc, 0, 0, sw, sh, 0, 0);
	XFreeGC(dpy, gc);
	sbright = surfaceof(bright, sw, sh);
	sdim = surfaceof(dim, sw, sh);
	sback = surfaceof(back, sw, sh);
	cr = cairo_create(sdim);
	cairo_set_source_surface(cr, sbright, 0, 0);
	cairo_paint(cr);
	if (!color) {
		cairo_set_source_rgba(cr, 0, 0, 0, dimness);
		cairo_paint(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(sdim);

	win = XCreateWindow(dpy, root, 0, 0, sw, sh, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect, &wa);
	name(win);
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask);
	swin = surfaceof(win, sw, sh);
	if (color) {
		Pixmap none = XCreateBitmapFromData(dpy, root, (char[]){ 0 }, 1, 1);
		XColor c = { 0 };

		cursor = XCreatePixmapCursor(dpy, none, none, &c, &c, 0, 0);
	} else {
		cursor = XCreateFontCursor(dpy, XC_crosshair);
	}
	XDefineCursor(dpy, win, cursor);
	XMapRaised(dpy, win);
	XSync(dpy, False);
	if (dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, cursor)
			!= (DV_GRABKEYBOARD | DV_GRABPOINTER)) {
		fputs("sxn-shot: another program holds the keyboard or pointer\n", stderr);
		XCloseDisplay(dpy);
		return 0;
	}
	*s = (Host){ .k = k, .beat = beat, .show = xshow, .scrolling = xscrolling, .grab = xgrab,
		.wheel = xwheel, .wait = xwait, .close = xclose };
	return 1;
}

/* ------------------------------------------------------------------ colour */

/* The magnifier round x, y with the code under it (over it at the bottom of
 * the screen), and where it is, to be cleared for the next. */
static Box
drawlens(int x, int y, const uint32_t *px, char *hex)
{
	int n = lenspx, c = (int)round(lenscell * k), r = n * c / 2, i, j, sx, sy, lw = (int)(108 * k), lh = (int)(30 * k);
	int gap = (int)(8 * k), ly = y + r + gap, lx = x - lw / 2;
	uint32_t p = px[(size_t)y * sw + x];
	double rgb[3], ink = 0;
	cairo_t *cr = cairo_create(sback);
	Box b;

	if (ly + lh > sh)
		ly = y - r - gap - lh;
	lx = lx < 0 ? 0 : lx + lw > sw ? sw - lw : lx;
	b = (Box){ x - r - 4, y - r - 4, 2 * r + 8, 2 * r + 8 };
	if (lx < b.x)
		b.w += b.x - lx, b.x = lx;
	if (lx + lw > b.x + b.w)
		b.w = lx + lw - b.x;
	if (ly < b.y)
		b.h += b.y - ly, b.y = ly;
	if (ly + lh > b.y + b.h)
		b.h = ly + lh - b.y;

	cairo_save(cr);
	cairo_arc(cr, x + 0.5, y + 0.5, r, 0, 2 * M_PI);
	cairo_clip(cr);
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
	for (j = 0; j < n; j++)
		for (i = 0; i < n; i++) {
			sx = x + i - n / 2;
			sy = y + j - n / 2;
			if (sx < 0 || sy < 0 || sx >= sw || sy >= sh) {
				cairo_set_source_rgb(cr, 0, 0, 0);
			} else {
				uint32_t q = px[(size_t)sy * sw + sx];

				cairo_set_source_rgb(cr, (q >> 16) / 255.0, (q >> 8 & 255) / 255.0, (q & 255) / 255.0);
			}
			cairo_rectangle(cr, x - n * c / 2 + i * c, y - n * c / 2 + j * c, c, c);
			cairo_fill(cr);
		}
	cairo_restore(cr);
	rgb[0] = (p >> 16) / 255.0;
	rgb[1] = (p >> 8 & 255) / 255.0;
	rgb[2] = (p & 255) / 255.0;
	ink = 0.3 * rgb[0] + 0.59 * rgb[1] + 0.11 * rgb[2] > 0.5 ? 0 : 1;
	cairo_set_source_rgb(cr, ink, ink, ink);   /* the pixel picked */
	cairo_set_line_width(cr, 1);
	cairo_rectangle(cr, x - n * c / 2 + n / 2 * c + 0.5, y - n * c / 2 + n / 2 * c + 0.5, c - 1, c - 1);
	cairo_stroke(cr);
	cairo_set_line_width(cr, 3);
	dv_rgba(cr, theme.fg, 1);
	cairo_arc(cr, x + 0.5, y + 0.5, r, 0, 2 * M_PI);
	cairo_stroke(cr);

	snprintf(hex, 8, "#%02x%02x%02x", p >> 16 & 255, p >> 8 & 255, p & 255);
	cairo_translate(cr, lx, ly);
	cairo_scale(cr, k, k);
	dv_rgba(cr, theme.bg, 1);
	dv_roundrect(cr, 0, 0, 108, 30, 8);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, rgb[0], rgb[1], rgb[2]);
	dv_roundrect(cr, 8, 8, 14, 14, 4);
	cairo_fill(cr);
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, hex, DV_SUBTITLE, 600, 30, (30 - dv_textheight(cr, font, DV_SUBTITLE)) / 2, 0, DV_LEFT);
	cairo_destroy(cr);
	return b;
}

int
xcolor(void)
{
	GC gc = DefaultGC(dpy, screen);
	Box last = { 0, 0, sw, sh }, now;
	int x, y, w, h, wx, wy, moved = 1;
	unsigned int mask;
	uint32_t *px = pixels(bright, (Box){ 0, 0, sw, sh }, &w, &h);
	Window d;
	char hex[8];
	XEvent ev;

	if (!px)
		return 1;
	XQueryPointer(dpy, root, &d, &d, &x, &y, &wx, &wy, &mask);
	for (;;) {
		if (moved) {
			/* the last one's place clean, then the new one, then both shown */
			XCopyArea(dpy, bright, back, gc, last.x, last.y, last.w, last.h, last.x, last.y);
			cairo_surface_mark_dirty(sback);
			now = drawlens(x, y, px, hex);
			cairo_surface_flush(sback);
			XCopyArea(dpy, back, win, gc, last.x, last.y, last.w, last.h, last.x, last.y);
			XCopyArea(dpy, back, win, gc, now.x, now.y, now.w, now.h, now.x, now.y);
			last = now;
			moved = 0;
		}
		XNextEvent(dpy, &ev);
		switch (ev.type) {
		case Expose:
			XCopyArea(dpy, bright, win, gc, 0, 0, sw, sh, 0, 0);
			moved = 1;
			break;
		case MotionNotify:
			while (XCheckTypedEvent(dpy, MotionNotify, &ev));
			x = ev.xmotion.x_root;
			y = ev.xmotion.y_root;
			moved = 1;
			break;
		case ButtonPress:
			if (ev.xbutton.button == 1)
				goto picked;
			if (ev.xbutton.button == 3)
				return 1;
			break;
		case KeyPress:
			wx = wy = 0;
			switch (XLookupKeysym(&ev.xkey, 0)) {
			case XK_Escape: case XK_q: return 1;
			case XK_Return: case XK_KP_Enter: goto picked;
			case XK_Left: case XK_h: wx = -1; break;
			case XK_Right: case XK_l: wx = 1; break;
			case XK_Up: case XK_k: wy = -1; break;
			case XK_Down: case XK_j: wy = 1; break;
			}
			if (wx || wy)   /* a pixel at a time; the motion comes back as an event */
				XWarpPointer(dpy, None, root, 0, 0, 0, 0, x + wx, y + wy);
			break;
		}
	}
picked:
	puts(hex);
	XCloseDisplay(dpy);
	return 0;
}
