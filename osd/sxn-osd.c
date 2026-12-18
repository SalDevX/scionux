/*
 * sxn-osd: the on-screen display, for the dwm and dwl sessions: a card near the bottom of the screen with a
 * glyph, a bar and the percentage, or a glyph and a message, gone after a
 * moment. The volume, brightness and microphone keys show it.
 *
 *   sxn-osd daemon
 *   sxn-osd [-i icon] [-m message] [-p 0-100] [-d ms]
 *
 * The daemon runs all session long and sleeps until the second form writes
 * the request: icon, message, progress and duration, a line each. On X it's
 * the root window's _SXN_OSD property, and the one daemon a display holds
 * the _SXN_OSD_S<n> selection. On Wayland (WAYLAND_DISPLAY set) it's the
 * file osd in libscionux's runtime folder, the daemon holds osd.lock there,
 * and the card is a layer surface on the overlay layer. Either way the card
 * takes no input, so clicks go through to what's below.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>

#include "scionux.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static Atom osdatom, scaleatom, utf8;
static cairo_surface_t *surface;
static int shown, winw, winh;          /* the card's size in units */
static double scale = 1;               /* on X: dv_xscale's, pixels to a unit */

/* On Wayland: the compositor and the card's surface while it's up. */
static DvWl *wl;
static DvWsurface *wsurf;

static DvTheme theme;

/* What's on the card. */
static char glyph[64], message[256];
static int hasprogress, media;
static double value, from, target;     /* the bar, 0 to 1, and its animation */
static int animating;
static struct timespec animstart, hideat;
static int hiding;                     /* hideat is set */

/* The card's columns, measured for what it shows. */
static int iconw, iconink, iconinkx, valuew, messagew, cardw, cardh;

/* ------------------------------------------------------------------- text */

static PangoLayout *
layout(cairo_t *cr, const char *s, int px, int bold)
{
	return dv_text(cr, font, s, px, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
}

/* A glyph's ink: Nerd Font glyphs draw well outside their cell. */
static void
ink(cairo_t *cr, const char *s, int *x, int *w)
{
	PangoLayout *l = layout(cr, s, iconsize, 0);
	PangoRectangle r;

	pango_layout_get_pixel_extents(l, &r, NULL);
	*x = r.x;
	*w = r.width;
	g_object_unref(l);
}

static int
advance(cairo_t *cr, const char *s)
{
	PangoLayout *l = layout(cr, s, textsize, 1);
	int w;

	pango_layout_get_pixel_size(l, &w, NULL);
	g_object_unref(l);
	return w;
}

/* ------------------------------------------------------------------- state */

static const char *
iconfor(const char *name, int percent)
{
	size_t i;

	for (i = 0; i < LENGTH(icons); i++)
		if (!strcasecmp(name, icons[i].name))
			return icons[i].glyph;
	if (*name)
		return name;    /* a glyph given as it is */
	if (percent < 0)
		return "";
	return percent == 0 ? "\U0000eee8" : percent <= 33 ? "\U0000f026" : percent <= 66 ? "\U0000f027" : "\U0000f028";
}

/* Measures the card for what it now shows. */
static void
measure(void)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	int widex, widew, contentw;

	ink(cr, glyph, &iconinkx, &iconink);
	iconw = iconink;
	if (hasprogress) {
		ink(cr, widesticon, &widex, &widew);
		if (widew > iconw)
			iconw = widew;
	}
	messagew = advance(cr, message);
	valuew = advance(cr, "100%");
	if (messagew > valuew)
		valuew = messagew;
	if (messagew > (media ? maxmedia : maxmessage))
		messagew = media ? maxmedia : maxmessage;

	if (hasprogress)
		contentw = iconw + gap + barwidth + gap + valuew;
	else if (!*message)
		contentw = iconw;
	else
		contentw = iconw + (*glyph ? messagegap : 0) + messagew;
	cardw = 2 * (border + pad) + contentw;
	cardh = 2 * (border + pad) + iconsize;
	cairo_destroy(cr);
	cairo_surface_destroy(s);
}

/* --------------------------------------------------------------- drawing */

static void
paint(cairo_surface_t *out)
{
	cairo_t *cr = cairo_create(out);
	PangoLayout *l;
	double x = border + pad, y = border + pad, p;
	int tw, th;

	if (animating) {
		p = dv_since(&animstart) / animation;
		if (p >= 1) {
			p = 1;
			animating = 0;
		}
		p = dv_outcubic(p);
		value = from + (target - from) * p;
	}

	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	dv_roundrect(cr, 0, 0, cardw, cardh, radius);
	cairo_set_source_rgba(cr, theme.bg[0], theme.bg[1], theme.bg[2], bgalpha);
	cairo_fill(cr);
	dv_roundrect(cr, border / 2.0, border / 2.0, cardw - border, cardh - border, radius - border / 2.0);
	cairo_set_line_width(cr, border);
	cairo_set_source_rgb(cr, theme.accent[0], theme.accent[1], theme.accent[2]);
	cairo_stroke(cr);

	/* The glyph, its ink centred in its column. */
	if (*glyph) {
		double gx = x + (iconw - iconink) / 2.0 - iconinkx;

		l = layout(cr, glyph, iconsize, 0);
		pango_layout_get_pixel_size(l, &tw, &th);
		cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
		dv_snap(cr, &gx, NULL);
		cairo_move_to(cr, gx, y + (iconsize - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		x += iconw + (hasprogress ? gap : messagegap);
	}

	if (hasprogress) {
		/* its edges on whole pixels, whatever the scale */
		double bx = x, by = y + (iconsize - barheight) / 2.0, bx2 = x + barwidth, by2;
		double fx2 = x + barwidth * value;

		dv_snap(cr, &bx, &by);
		by2 = by + barheight;
		dv_snap(cr, &bx2, &by2);
		dv_snap(cr, &fx2, NULL);
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], trackalpha);
		cairo_rectangle(cr, bx, by, bx2 - bx, by2 - by);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, theme.accent[0], theme.accent[1], theme.accent[2]);
		cairo_rectangle(cr, bx, by, fx2 - bx, by2 - by);
		cairo_fill(cr);
		x += barwidth + gap;
	}

	/* The readout hugs the card's edge; a message follows the glyph. */
	if (*message) {
		l = layout(cr, message, textsize, 1);
		pango_layout_set_width(l, (hasprogress ? valuew : messagew) * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
		pango_layout_set_alignment(l, hasprogress ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
		pango_layout_get_pixel_size(l, &tw, &th);
		cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
		cairo_move_to(cr, x, y + (iconsize - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}

	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
}

static void
draw(void)
{
	cairo_surface_t *out;

	if (wl) {
		/* None free means both are on screen: the next frame comes soon. */
		if (wsurf && (out = dv_wbuffer(wsurf))) {
			paint(out);
			dv_wpresent(wsurf);
		}
		return;
	}
	paint(surface);
	cairo_surface_flush(surface);
	XFlush(dpy);
}

/* ---------------------------------------------------------------- Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w) {
		/* Its output went away: the next request makes another. */
		dv_wdestroy(wsurf);
		wsurf = NULL;
		shown = hiding = animating = 0;
		return;
	}
	draw();
}

/* The card at the bottom of the focused output, against its edge whatever
 * the bar keeps, as the X card is placed on the whole monitor. */
static void
wplace(void)
{
	if (!wsurf) {
		wsurf = dv_wlayer(wl, DV_WOVERLAY, DV_WANCHORBOTTOM, cardw, cardh, "sxn-osd", wconfigure, NULL);
		dv_wmargin(wsurf, 0, 0, bottommargin, 0);
		dv_wexclusive(wsurf, -1);
		dv_wpassthrough(wsurf);
		dv_wcommit(wsurf);
	} else if (cardw != winw || cardh != winh) {
		dv_wsize(wsurf, cardw, cardh);
		dv_wcommit(wsurf);
	} else {
		draw();
	}
	winw = cardw;
	winh = cardh;
}

static void
whide(void)
{
	dv_wdestroy(wsurf);
	wsurf = NULL;
}

/* ------------------------------------------------------------------- X11 */

/* The card at the bottom of the pointer's monitor, in pixels: its units at
 * the session's scale. */
static void
xplace(void)
{
	int mx, my, mw, mh, pw, ph;

	dv_xmonitor(dpy, screen, 1, &mx, &my, &mw, &mh);
	if (cardw != winw || cardh != winh) {
		winw = cardw;
		winh = cardh;
		dv_xresize(surface, winw, winh);
	}
	pw = dv_pixels(cardw, scale);
	ph = dv_pixels(cardh, scale);
	XMoveResizeWindow(dpy, win, mx + (mw - pw) / 2, my + mh - dv_pixels(bottommargin, scale) - ph, pw, ph);
	if (!shown) {
		XMapRaised(dpy, win);
		shown = 1;
	} else {
		XRaiseWindow(dpy, win);
	}
	draw();
}

/* The session's scale changed (the root's _SXN_SCALE): a card that's up is
 * placed again at the new one. */
static void
rescale(void)
{
	double k = dv_xscale(dpy);

	if (k == scale)
		return;
	scale = k;
	cairo_surface_set_device_scale(surface, k, k);
	winw = winh = 0;
	if (shown)
		xplace();
}

/* ------------------------------------------------------------ the request */

/* Shows a request: icon, message, progress and duration, a line each. */
static void
show(char *request)
{
	char *field[4] = { "", "", "", "" }, *line;
	int i = 0, percent = -1, ms = duration;
	char *end;

	for (line = request; i < 4 && line; i++) {
		field[i] = line;
		if ((line = strchr(line, '\n')))
			*line++ = '\0';
	}
	if (*field[2]) {
		long n = strtol(field[2], &end, 10);
		if (!*end)
			percent = n < 0 ? 0 : n > 100 ? 100 : (int)n;
	}
	if (*field[3]) {
		long n = strtol(field[3], &end, 10);
		if (!*end && n >= 0)
			ms = (int)n;
	}

	hasprogress = percent >= 0 && !*field[1];
	media = !strncasecmp(field[0], "media", 5) || !strncasecmp(field[0], "player", 6);
	snprintf(glyph, sizeof glyph, "%s", iconfor(field[0], hasprogress ? percent : -1));
	if (hasprogress)
		snprintf(message, sizeof message, "%d%%", percent);
	else
		snprintf(message, sizeof message, "%s", field[1]);
	if (!*glyph && !*message)
		return;

	dv_themeload(&theme);
	measure();

	/* A fresh card starts at its value; one still up slides the bar there. */
	if (hasprogress) {
		if (shown) {
			from = value;
			target = percent / 100.0;
			animating = 1;
			clock_gettime(CLOCK_MONOTONIC, &animstart);
		} else {
			value = target = percent / 100.0;
			animating = 0;
		}
	}

	hiding = ms > 0;
	if (hiding)
		dv_later(&hideat, ms);
	if (wl) {
		wplace();
		shown = 1;
		return;
	}

	xplace();
}

static void
readrequest(void)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = NULL;
	char request[1024];

	if (XGetWindowProperty(dpy, root, osdatom, 0, sizeof request / 4, False, AnyPropertyType,
	                       &type, &format, &n, &after, &data) != Success || !data)
		return;
	if (format == 8) {
		snprintf(request, sizeof request, "%.*s", (int)n, (char *)data);
		show(request);
	}
	XFree(data);
}

/* --------------------------------------------------------------- the daemon */

/* Until the next frame or the card goes; -1 for nothing to wait for. */
static int
nextwait(void)
{
	int timeout = -1;

	if (shown && animating)
		timeout = 16;
	else if (shown && hiding)
		timeout = (int)ceil(-dv_since(&hideat));
	return timeout == 0 ? 1 : timeout;
}

static int
wdaemonmain(void)
{
	struct pollfd pfd;
	char request[1024];

	if (dv_runlock("osd") < 0) {
		fputs("sxn-osd: already running\n", stderr);
		return 0;
	}
	if ((pfd.fd = dv_runwatch()) < 0)
		return 1;
	pfd.events = POLLIN;
	dv_themedefaults(&theme);

	for (;;) {
		if (dv_wpoll(wl, &pfd, 1, nextwait()) < 0)
			return 1;
		if (pfd.revents & POLLIN && dv_runchanged(pfd.fd, "osd") &&
		    dv_runread("osd", request, sizeof request) >= 0)
			show(request);

		if (shown && hiding && dv_since(&hideat) >= 0) {
			whide();
			shown = hiding = animating = 0;
		}
		if (shown && animating)
			draw();
	}
}

static int
daemonmain(void)
{
	struct pollfd pfd;
	XEvent ev;
	Atom sel;
	int timeout;

	sel = dv_xselection(dpy, screen, "_SXN_OSD");
	if (dv_xowned(dpy, sel)) {
		fputs("sxn-osd: already running\n", stderr);
		return 0;
	}

	dv_themedefaults(&theme);
	dv_xvisual(dpy, screen, &vis);
	scale = dv_xscale(dpy);
	winw = winh = 1;
	win = dv_xpopup(dpy, screen, &vis, 0, 0, winw, winh, scale, "sxn-osd", "NOTIFICATION");
	/* No input: clicks go to what's below. */
	dv_xpassthrough(dpy, win);
	surface = dv_xsurface(dpy, win, vis.visual, winw, winh, scale);

	XSetSelectionOwner(dpy, sel, win, CurrentTime);
	XSelectInput(dpy, root, PropertyChangeMask);
	XSync(dpy, False);

	pfd.fd = ConnectionNumber(dpy);
	pfd.events = POLLIN;
	for (;;) {
		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			if (ev.type == PropertyNotify && ev.xproperty.atom == osdatom && ev.xproperty.state == PropertyNewValue)
				readrequest();
			else if (ev.type == PropertyNotify && ev.xproperty.atom == scaleatom)
				rescale();
			else if (ev.type == SelectionClear)
				return 0;    /* another daemon took over */
		}

		if (shown && hiding && dv_since(&hideat) >= 0) {
			XUnmapWindow(dpy, win);
			XFlush(dpy);
			shown = hiding = animating = 0;
		}
		if (shown && animating)
			draw();

		timeout = nextwait();
		if (poll(&pfd, 1, timeout) < 0 && errno != EINTR)
			return 1;
	}
}

/* --------------------------------------------------------------- the client */

static int
usage(void)
{
	fputs("usage: sxn-osd daemon\n"
	      "       sxn-osd [-i icon] [-m message] [-p 0-100] [-d ms]\n", stderr);
	return 2;
}

/* Strips what would break the request's lines. */
static void
oneline(char *dst, size_t size, const char *src)
{
	size_t i;

	snprintf(dst, size, "%s", src ? src : "");
	for (i = 0; dst[i]; i++)
		if (dst[i] == '\n' || dst[i] == '\r')
			dst[i] = ' ';
}

int
main(int argc, char *argv[])
{
	char icon[64] = "", msg[256] = "", progress[16] = "", ms[16] = "", request[512];
	int i;

	const char *wayland = getenv("WAYLAND_DISPLAY");

	setlocale(LC_CTYPE, "");
	if (argc == 2 && !strcmp(argv[1], "daemon")) {
		if (wayland && *wayland)
			return (wl = dv_wopen()) ? wdaemonmain() : 1;
		if (!(dpy = XOpenDisplay(NULL)))
			return 1;
		screen = DefaultScreen(dpy);
		root = RootWindow(dpy, screen);
		osdatom = XInternAtom(dpy, "_SXN_OSD", False);
		scaleatom = XInternAtom(dpy, "_SXN_SCALE", False);
		utf8 = XInternAtom(dpy, "UTF8_STRING", False);
		return daemonmain();
	}

	for (i = 1; i < argc; i++) {
		if (i + 1 >= argc)
			return usage();
		if (!strcmp(argv[i], "-i") || !strcmp(argv[i], "--icon"))
			oneline(icon, sizeof icon, argv[++i]);
		else if (!strcmp(argv[i], "-m") || !strcmp(argv[i], "--message"))
			oneline(msg, sizeof msg, argv[++i]);
		else if (!strcmp(argv[i], "-p") || !strcmp(argv[i], "--progress"))
			oneline(progress, sizeof progress, argv[++i]);
		else if (!strcmp(argv[i], "-d") || !strcmp(argv[i], "--duration"))
			oneline(ms, sizeof ms, argv[++i]);
		else
			return usage();
	}
	if (!*icon && !*msg && !*progress)
		return usage();
	snprintf(request, sizeof request, "%s\n%s\n%s\n%s", icon, msg, progress, ms);
	if (wayland && *wayland)
		return dv_runwrite("osd", request, strlen(request)) < 0;

	if (!(dpy = XOpenDisplay(NULL)))
		return 1;
	root = DefaultRootWindow(dpy);
	osdatom = XInternAtom(dpy, "_SXN_OSD", False);
	utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	/* Every write is a PropertyNotify, even of the same request again. */
	XChangeProperty(dpy, root, osdatom, utf8, 8, PropModeReplace, (unsigned char *)request, strlen(request));
	XCloseDisplay(dpy);
	return 0;
}
