/*
 * @NAME@: @DISPLAY@.
 *
 * One window, one job, driven from the keyboard, in the DevOS theme and
 * following it when it changes. Started from the devos-make-app skill's
 * scaffold, which makes a counter: change it into the app a piece at a time.
 *
 * Three parts, kept apart:
 *   - the state and what each key does (State, press): no X, no drawing, so
 *     `@NAME@ --check` tests them without a display;
 *   - draw(): the whole window from the state, onto any cairo context;
 *   - X: a window, its events, and the theme. It waits on X and nothing
 *     else: no timers.
 * With DEVOS_LOOK_SCREENSHOT set it never opens the display: it presses the
 * keys in DEVOS_LOOK_KEYS, draws into that PNG and exits, which is how
 * `devos-agent look app` shows it to an agent.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <cairo.h>
#include <pango/pangocairo.h>

#include "devos.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

static const char *font = "JetBrainsMono Nerd Font"; /* the bar's and the panels' */
enum { WIDTH = 420, HEIGHT = 300, PAD = 18, MAXCOUNT = 9999 };

/* Every key, for the ? overlay and the README's table. */
static const struct { const char *key, *what; } shortcuts[] = {
	{ "Space", "Count one" },
	{ "-",     "Take one away" },
	{ "0",     "Start again" },
	{ "?",     "These shortcuts" },
	{ "Q",     "Quit" },
};

/* ------------------------------------------------------------------ state */

typedef struct {
	int count;
	int help;   /* the shortcuts overlay is open */
	int quit;
} State;

static void
step(State *s, int by)
{
	s->count += by;
	if (s->count < 0)
		s->count = 0;
	if (s->count > MAXCOUNT)
		s->count = MAXCOUNT;
}

/* What a key does. The overlay takes the keys while it's open: ?, Escape
 * or Q close it, and nothing else acts behind it. */
static void
press(State *s, KeySym k)
{
	KeySym lower, upper;

	XConvertCase(k, &lower, &upper);
	if (s->help) {
		if (lower == XK_question || lower == XK_Escape || lower == XK_q)
			s->help = 0;
		return;
	}
	switch (lower) {
	case XK_space: case XK_plus: case XK_equal: case XK_Up:
		step(s, +1);
		break;
	case XK_minus: case XK_BackSpace: case XK_Down:
		step(s, -1);
		break;
	case XK_0:
		s->count = 0;
		break;
	case XK_question:
		s->help = 1;
		break;
	case XK_q: case XK_Escape:
		s->quit = 1;
		break;
	}
}

/* `@NAME@ --check`: the state's behaviour, one line each. Add a case for
 * every behaviour the app gains. */
static int
check(void)
{
	State s = { 0 };
	int failed = 0;

#define EXPECT(what, cond) do { \
	if (!(cond)) { printf("FAIL %s\n", what); failed++; } else printf("ok   %s\n", what); \
} while (0)
	press(&s, XK_space);
	press(&s, XK_space);
	EXPECT("space counts", s.count == 2);
	press(&s, XK_minus);
	EXPECT("minus takes one away", s.count == 1);
	press(&s, XK_0);
	press(&s, XK_minus);
	EXPECT("never below zero", s.count == 0);
	press(&s, XK_question);
	press(&s, XK_space);
	EXPECT("the overlay takes the keys", s.help && s.count == 0 && !s.quit);
	press(&s, XK_Escape);
	EXPECT("escape closes the overlay, not the app", !s.help && !s.quit);
	press(&s, XK_Q);
	EXPECT("shift+q quits too", s.quit);
	s.count = MAXCOUNT;
	step(&s, +1);
	EXPECT("stops at the top", s.count == MAXCOUNT);
#undef EXPECT
	return failed ? 1 : 0;
}

/* ---------------------------------------------------------------- drawing */

static void
drawhelp(cairo_t *cr, const DvTheme *t, int w, int h)
{
	double rowh = dv_textheight(cr, font, DV_BODY) + DV_PADY * 2;
	double bw = 260, bh = DV_POPUPPAD * 2 + rowh * LENGTH(shortcuts);
	DvRect box = { (w - bw) / 2, (h - bh) / 2, bw, bh };
	unsigned int i;

	dv_rgba(cr, t->bg, 0.85);
	cairo_paint(cr);
	dv_box(cr, box, DV_RADIUS, t->bg, 1, 0);
	dv_box(cr, box, DV_RADIUS, t->accent, 0, 1);
	for (i = 0; i < LENGTH(shortcuts); i++) {
		double y = box.y + DV_POPUPPAD + i * rowh + DV_PADY;
		dv_rgba(cr, t->accent, 1);
		dv_label(cr, font, shortcuts[i].key, DV_BODY, PANGO_WEIGHT_BOLD, box.x + DV_POPUPPAD, y, 70, DV_LEFT);
		dv_rgba(cr, t->fg, 1);
		dv_label(cr, font, shortcuts[i].what, DV_BODY, PANGO_WEIGHT_NORMAL, box.x + DV_POPUPPAD + 80, y,
			bw - DV_POPUPPAD * 2 - 80, DV_LEFT);
	}
}

/* The whole window, from the state. */
static void
draw(cairo_t *cr, const DvTheme *t, const State *s, int w, int h)
{
	char number[16];
	double nh;

	dv_rgba(cr, t->bg, 1);
	cairo_paint(cr);

	dv_header(cr, t, font, "@DISPLAY@", PAD, PAD);

	snprintf(number, sizeof number, "%d", s->count);
	nh = dv_textheight(cr, font, 96);
	dv_rgba(cr, s->count ? t->accent : t->fg, 1);
	dv_label(cr, font, number, 96, PANGO_WEIGHT_BOLD, w / 2.0, (h - nh) / 2, w - PAD * 2, DV_CENTER);

	dv_rgba(cr, t->muted, 1);
	dv_label(cr, font, "Space to count  ·  ? for shortcuts", DV_BODYSMALL, PANGO_WEIGHT_NORMAL,
		w / 2.0, h - PAD - dv_textheight(cr, font, DV_BODYSMALL), w - PAD * 2, DV_CENTER);

	if (s->help)
		drawhelp(cr, t, w, h);
}

/* ------------------------------------------------------------------- look */

/* DEVOS_LOOK_SCREENSHOT: the keys pressed, the window drawn into a PNG, no
 * display opened. A key is an X keysym name (space, Return, question) or a
 * single character. */
static int
look(const char *out)
{
	const char *keys = getenv("DEVOS_LOOK_KEYS"), *size = getenv("DEVOS_LOOK_SIZE");
	char *copy, *tok, *save;
	int w = WIDTH, h = HEIGHT;
	State s = { 0 };
	DvTheme t;
	cairo_surface_t *surface;
	cairo_t *cr;
	KeySym k;

	dv_themedefaults(&t);
	dv_themeload(&t);
	if (size && sscanf(size, "%dx%d", &w, &h) != 2)
		w = WIDTH, h = HEIGHT;
	copy = strdup(keys ? keys : "");
	for (tok = strtok_r(copy, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
		k = strlen(tok) == 1 ? (KeySym)(unsigned char)tok[0] : XStringToKeysym(tok);
		if (k == NoSymbol) {
			fprintf(stderr, "@NAME@: no key called %s\n", tok);
			continue;
		}
		press(&s, k);
	}
	free(copy);
	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cr = cairo_create(surface);
	draw(cr, &t, &s, w, h);
	cairo_destroy(cr);
	if (cairo_surface_write_to_png(surface, out) != CAIRO_STATUS_SUCCESS) {
		fprintf(stderr, "@NAME@: can't write %s\n", out);
		return 1;
	}
	cairo_surface_destroy(surface);
	printf("count %d%s%s\n", s.count, s.help ? ", shortcuts open" : "", s.quit ? ", quit" : "");
	return 0;
}

/* ---------------------------------------------------------------------- X */

int
main(int argc, char *argv[])
{
	Display *dpy;
	Window root, win;
	XSetWindowAttributes wa = { 0 };
	XClassHint ch = { "@NAME@", "@NAME@" };
	XSizeHints *hints;
	Atom wmdelete, devostheme, netwmname, utf8;
	DvVisual vis;
	DvTheme t;
	State s = { 0 };
	cairo_surface_t *surface;
	cairo_t *cr;
	XEvent ev;
	KeySym k;
	char buf[8];
	int screen, w = WIDTH, h = HEIGHT;
	const char *shot = getenv("DEVOS_LOOK_SCREENSHOT");

	if (argc == 2 && !strcmp(argv[1], "--check"))
		return check();
	if (argc > 1) {
		fprintf(stderr, "usage: @NAME@ [--check]\n");
		return 2;
	}
	if (shot && *shot)
		return look(shot);
	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "@NAME@: cannot open display\n");
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	wmdelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	devostheme = XInternAtom(dpy, "_DEVOS_THEME", False);
	netwmname = XInternAtom(dpy, "_NET_WM_NAME", False);
	utf8 = XInternAtom(dpy, "UTF8_STRING", False);

	/* A 32-bit visual where there is one, as the session's own windows. */
	dv_xvisual(dpy, screen, &vis);
	wa.colormap = vis.cmap;
	wa.event_mask = ExposureMask | KeyPressMask | StructureNotifyMask;
	win = XCreateWindow(dpy, root, 0, 0, w, h, 0, vis.depth, InputOutput, vis.visual,
		CWColormap | CWBorderPixel | CWBackPixel | CWEventMask, &wa);
	XSetClassHint(dpy, win, &ch);  /* the dock tells it apart by this */
	XStoreName(dpy, win, "@DISPLAY@");
	XChangeProperty(dpy, win, netwmname, utf8, 8, PropModeReplace,
		(unsigned char *)"@DISPLAY@", strlen("@DISPLAY@"));
	XSetWMProtocols(dpy, win, &wmdelete, 1);
	if ((hints = XAllocSizeHints())) {
		hints->flags = PMinSize;
		hints->min_width = 240;
		hints->min_height = 180;
		XSetWMNormalHints(dpy, win, hints);
		XFree(hints);
	}

	/* devos-theme sets _DEVOS_THEME on the root when the theme changes. */
	XSelectInput(dpy, root, PropertyChangeMask);
	dv_themedefaults(&t);
	dv_themeload(&t);

	surface = cairo_xlib_surface_create(dpy, win, vis.visual, w, h);
	XMapWindow(dpy, win);

	while (!s.quit) {
		XNextEvent(dpy, &ev);
		switch (ev.type) {
		case Expose:
			if (ev.xexpose.count)
				continue;
			break;
		case ConfigureNotify:
			if (ev.xconfigure.window != win || (ev.xconfigure.width == w && ev.xconfigure.height == h))
				continue;
			w = ev.xconfigure.width;
			h = ev.xconfigure.height;
			cairo_xlib_surface_set_size(surface, w, h);
			break;
		case KeyPress:
			XLookupString(&ev.xkey, buf, sizeof buf, &k, NULL);
			press(&s, k);
			break;
		case PropertyNotify:
			if (ev.xproperty.atom != devostheme)
				continue;
			dv_themeload(&t);
			break;
		case ClientMessage:
			if ((Atom)ev.xclient.data.l[0] == wmdelete)
				s.quit = 1;
			continue;
		default:
			continue;
		}
		cr = cairo_create(surface);
		draw(cr, &t, &s, w, h);
		cairo_destroy(cr);
		cairo_surface_flush(surface);
		XFlush(dpy);
	}
	cairo_surface_destroy(surface);
	XDestroyWindow(dpy, win);
	XCloseDisplay(dpy);
	return 0;
}
