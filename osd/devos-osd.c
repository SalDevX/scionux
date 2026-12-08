/*
 * devos-osd: the dwm session's on-screen display, Omarchy's
 * (shell/plugins/osd/Osd.qml): a card near the bottom of the screen with a
 * glyph, a bar and the percentage, or a glyph and a message, gone after a
 * moment. The volume, brightness and microphone keys show it.
 *
 *   devos-osd daemon
 *   devos-osd [-i icon] [-m message] [-p 0-100] [-d ms]
 *
 * The daemon runs all session long and sleeps until the second form writes
 * the root window's _DEVOS_OSD property: icon, message, progress and duration,
 * a line each. Only one daemon runs a display; it holds the _DEVOS_OSD_S<n>
 * selection. The card takes no input, so clicks go through to what's below.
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
#include <X11/extensions/Xinerama.h>
#include <X11/extensions/shape.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>

#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

static Display *dpy;
static int screen;
static Window root, win;
static Visual *visual;
static int depth;
static Atom osdatom, utf8;
static cairo_surface_t *surface;
static int shown, winw, winh;

static double bg[3] = { 0x1a / 255.0, 0x1b / 255.0, 0x26 / 255.0 };
static double fg[3] = { 0xe0 / 255.0, 0xe0 / 255.0, 0xe0 / 255.0 };
static double accent[3] = { 0x33 / 255.0, 0xcc / 255.0, 0xff / 255.0 };

/* What's on the card. */
static char glyph[64], message[256];
static int hasprogress, media;
static double value, from, target;     /* the bar, 0 to 1, and its animation */
static int animating;
static struct timespec animstart, hideat;
static int hiding;                     /* hideat is set */

/* The card's columns, measured for what it shows. */
static int iconw, iconink, iconinkx, valuew, messagew, cardw, cardh;

/* ------------------------------------------------------------------- times */

static double
since(const struct timespec *t)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - t->tv_sec) * 1e3 + (now.tv_nsec - t->tv_nsec) / 1e6;
}

static void
later(struct timespec *t, int ms)
{
	clock_gettime(CLOCK_MONOTONIC, t);
	t->tv_sec += ms / 1000;
	t->tv_nsec += (long)(ms % 1000) * 1000000;
	if (t->tv_nsec >= 1000000000) {
		t->tv_sec++;
		t->tv_nsec -= 1000000000;
	}
}

/* ---------------------------------------------------------------- the theme */

static void
parsehex(const char *s, double rgb[3])
{
	unsigned int r, g, b;

	if (s[0] == '#' && sscanf(s + 1, "%2x%2x%2x", &r, &g, &b) == 3) {
		rgb[0] = r / 255.0;
		rgb[1] = g / 255.0;
		rgb[2] = b / 255.0;
	}
}

/* The theme's colors.toml, read each time the card shows, so a new theme
 * shows at once: popups' text is the foreground, their border the accent. */
static void
loadcolors(void)
{
	char path[4096], line[256], key[64], val[16];
	const char *home = getenv("HOME");
	FILE *f;

	snprintf(path, sizeof path, "%s/.local/state/omarchy/current/theme/colors.toml", home ? home : "");
	if (!(f = fopen(path, "r")))
		return;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, " %63[A-Za-z0-9_-] = \"%15[#0-9A-Fa-f]\"", key, val) != 2)
			continue;
		if (!strcmp(key, "background") || !strcmp(key, "color0"))
			parsehex(val, bg);
		else if (!strcmp(key, "foreground") || !strcmp(key, "color7"))
			parsehex(val, fg);
		else if (!strcmp(key, "accent") || !strcmp(key, "color4"))
			parsehex(val, accent);
	}
	fclose(f);
}

/* ------------------------------------------------------------------- text */

static PangoLayout *
layout(cairo_t *cr, const char *s, int px, int bold)
{
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font);

	pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
	if (bold)
		pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
	pango_layout_set_font_description(l, fd);
	pango_font_description_free(fd);
	pango_layout_set_text(l, s, -1);
	return l;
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

/* Measures the card for what it now shows, as Osd.qml's columns do. */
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
roundrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static void
draw(void)
{
	cairo_t *cr = cairo_create(surface);
	PangoLayout *l;
	double x = border + pad, y = border + pad, p;
	int tw, th;

	if (animating) {
		p = since(&animstart) / animation;
		if (p >= 1) {
			p = 1;
			animating = 0;
		}
		p = 1 - pow(1 - p, 3);    /* OutCubic */
		value = from + (target - from) * p;
	}

	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	roundrect(cr, 0, 0, cardw, cardh, radius);
	cairo_set_source_rgba(cr, bg[0], bg[1], bg[2], bgalpha);
	cairo_fill(cr);
	roundrect(cr, border / 2.0, border / 2.0, cardw - border, cardh - border, radius - border / 2.0);
	cairo_set_line_width(cr, border);
	cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
	cairo_stroke(cr);

	/* The glyph, its ink centred in its column. */
	if (*glyph) {
		l = layout(cr, glyph, iconsize, 0);
		pango_layout_get_pixel_size(l, &tw, &th);
		cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
		cairo_move_to(cr, round(x + (iconw - iconink) / 2.0 - iconinkx), y + (iconsize - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		x += iconw + (hasprogress ? gap : messagegap);
	}

	if (hasprogress) {
		double by = round(y + (iconsize - barheight) / 2.0);

		cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], trackalpha);
		cairo_rectangle(cr, x, by, barwidth, barheight);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
		cairo_rectangle(cr, x, by, round(barwidth * value), barheight);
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
		cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
		cairo_move_to(cr, x, y + (iconsize - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}

	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	XFlush(dpy);
}

/* ------------------------------------------------------------ the request */

/* The monitor the pointer is on, as Omarchy shows it on the focused one. */
static void
monitor(int *mx, int *my, int *mw, int *mh)
{
	XineramaScreenInfo *info;
	Window w;
	int px = 0, py = 0, i, n, wx, wy;
	unsigned int mask;

	*mx = *my = 0;
	*mw = DisplayWidth(dpy, screen);
	*mh = DisplayHeight(dpy, screen);
	XQueryPointer(dpy, root, &w, &w, &px, &py, &wx, &wy, &mask);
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

/* Shows a request: icon, message, progress and duration, a line each. */
static void
show(char *request)
{
	char *field[4] = { "", "", "", "" }, *line;
	int i = 0, percent = -1, ms = duration, mx, my, mw, mh;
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

	loadcolors();
	measure();
	monitor(&mx, &my, &mw, &mh);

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

	if (cardw != winw || cardh != winh) {
		winw = cardw;
		winh = cardh;
		cairo_xlib_surface_set_size(surface, winw, winh);
	}
	XMoveResizeWindow(dpy, win, mx + (mw - cardw) / 2, my + mh - bottommargin - cardh, cardw, cardh);
	if (!shown) {
		XMapRaised(dpy, win);
		shown = 1;
	} else {
		XRaiseWindow(dpy, win);
	}
	hiding = ms > 0;
	if (hiding)
		later(&hideat, ms);
	draw();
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

static int
daemonmain(void)
{
	XSetWindowAttributes wa = { 0 };
	XVisualInfo vi;
	struct pollfd pfd;
	XEvent ev;
	char name[32];
	Atom sel, type, notification;
	Colormap cmap;
	int timeout;

	snprintf(name, sizeof name, "_DEVOS_OSD_S%d", screen);
	sel = XInternAtom(dpy, name, False);
	if (XGetSelectionOwner(dpy, sel) != None) {
		fputs("devos-osd: already running\n", stderr);
		return 0;
	}

	if (XMatchVisualInfo(dpy, screen, 32, TrueColor, &vi)) {
		visual = vi.visual;
		depth = vi.depth;
		cmap = XCreateColormap(dpy, root, visual, AllocNone);
	} else {
		visual = DefaultVisual(dpy, screen);
		depth = DefaultDepth(dpy, screen);
		cmap = DefaultColormap(dpy, screen);
	}
	wa.override_redirect = True;
	wa.background_pixel = 0;
	wa.border_pixel = 0;
	wa.colormap = cmap;
	winw = winh = 1;
	win = XCreateWindow(dpy, root, 0, 0, winw, winh, 0, depth, InputOutput, visual,
	                    CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap, &wa);
	XStoreName(dpy, win, "devos-osd");
	XSetClassHint(dpy, win, &(XClassHint){ "devos-osd", "devos-osd" });
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	notification = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NOTIFICATION", False);
	XChangeProperty(dpy, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&notification, 1);
	/* No input: clicks go to what's below. */
	XShapeCombineRectangles(dpy, win, ShapeInput, 0, 0, NULL, 0, ShapeSet, Unsorted);
	surface = cairo_xlib_surface_create(dpy, win, visual, winw, winh);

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
			else if (ev.type == SelectionClear)
				return 0;    /* another daemon took over */
		}

		if (shown && hiding && since(&hideat) >= 0) {
			XUnmapWindow(dpy, win);
			XFlush(dpy);
			shown = hiding = animating = 0;
		}
		if (shown && animating)
			draw();

		timeout = -1;
		if (shown && animating)
			timeout = 16;
		else if (shown && hiding)
			timeout = (int)ceil(-since(&hideat));
		if (timeout == 0)
			timeout = 1;
		if (poll(&pfd, 1, timeout) < 0 && errno != EINTR)
			return 1;
	}
}

/* --------------------------------------------------------------- the client */

static int
usage(void)
{
	fputs("usage: devos-osd daemon\n"
	      "       devos-osd [-i icon] [-m message] [-p 0-100] [-d ms]\n", stderr);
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

	setlocale(LC_CTYPE, "");
	if (argc == 2 && !strcmp(argv[1], "daemon")) {
		if (!(dpy = XOpenDisplay(NULL)))
			return 1;
		screen = DefaultScreen(dpy);
		root = RootWindow(dpy, screen);
		osdatom = XInternAtom(dpy, "_DEVOS_OSD", False);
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

	if (!(dpy = XOpenDisplay(NULL)))
		return 1;
	root = DefaultRootWindow(dpy);
	osdatom = XInternAtom(dpy, "_DEVOS_OSD", False);
	utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	snprintf(request, sizeof request, "%s\n%s\n%s\n%s", icon, msg, progress, ms);
	/* Every write is a PropertyNotify, even of the same request again. */
	XChangeProperty(dpy, root, osdatom, utf8, 8, PropModeReplace, (unsigned char *)request, strlen(request));
	XCloseDisplay(dpy);
	return 0;
}
