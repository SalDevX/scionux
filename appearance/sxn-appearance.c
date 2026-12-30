/* sxn-appearance: the theme settings panel, a card in the middle of the
 * screen.
 *
 *   sxn-appearance      (session/sxn-appearance opens and closes it)
 *
 * The look changes the icons and the window frame together: new (icons in
 * the theme's colours, colours moving round the focused window) or classic
 * (silhouettes, a plain border). Under it each on its own, and the colours:
 * from the wallpaper, the theme used before it, or the picker. Every choice
 * is made by session/sxn-appearance, which the menus use too; the panel
 * reads the files that leaves behind, and follows them. Escape or a click
 * outside closes it. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scionux.h"

static const char *font = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */
static const int cardwidth = 420;

enum { RowLook, RowApps, RowColours, RowIcons, RowBlur, RowAmount, RowFrame, RowRain, RowUnder, RowPattern, NROWS };
#define MAXCHOICES 3

/* Each row: its word for session/sxn-appearance, its choices' words, labels
 * and glyphs, the current one (-1: none of them) and the buttons as drawn. */
static struct {
	const char *word, *title, *names[MAXCHOICES], *labels[MAXCHOICES], *glyphs[MAXCHOICES], *notes[MAXCHOICES];
	int n, current;
	DvRect box[MAXCHOICES];
} rows[NROWS] = {
	[RowLook] = { "look", "LOOK", { "new", "classic" }, { "New", "Classic" }, { "\U000f0e0c", "\U000f0301" },
		{ "Coloured icons and moving window colours.", "Silhouette icons and plain window borders." }, 2, -1, {{ 0 }} },
	[RowApps] = { "apps", "APPS AND BROWSER", { "dark", "light", "more" }, { "Dark", "Light", "More\u2026" }, { "\U000f0594", "\U000f0599", "\U000f03d8" },
		{ NULL }, 3, -1, {{ 0 }} },
	[RowColours] = { "colours", "COLOURS", { "wallpaper", "before", "more" }, { "Wallpaper", "Theme", "More\u2026" },
		{ "\U000f02e9", "\U000f03d8", "\U000f0dd8" }, { NULL }, 3, -1, {{ 0 }} },
	[RowIcons] = { "icons", "ICONS", { "mono", "theme", "colour" }, { "Silhouette", "Theme", "Own" },
		{ "\U000f0301", "\U000f02e9", "\U000f03d8" }, { NULL }, 3, -1, {{ 0 }} },
	[RowBlur] = { "blur", "WINDOW BLUR", { "off", "soft", "deep" }, { "Off", "Soft", "Deep" },
		{ "\U000f0131", "\U000f00b5", "\U000f00b8" },
		{ "Terminals are solid.", "Terminals like frosted glass over the wallpaper.",
		  "Clearer glass, more of the wallpaper's colour." }, 3, -1, {{ 0 }} },
	[RowAmount] = { .word = "amount", .title = "BLUR AMOUNT", .current = -1 },   /* a slider */
	[RowFrame] = { "frame", "WINDOW FRAME", { "moving", "still", "off" }, { "Moving", "Still", "Plain" },
		{ "\U000f040a", "\U000f03e4", "\U000f0131" },
		{ "Colours turn slowly round the window. Uses more power.", "The same colours, standing still.",
		  "One colour, the theme's accent." }, 3, -1, {{ 0 }} },
	[RowRain] = { "rain", "DIGITAL RAIN", { "off", "theme", "green" }, { "Off", "Theme", "Green" },
		{ "\U000f0e0a", "\U000f02e9", "\U000f0597" },
		{ "The wallpaper as it is.", "Falls over the wallpaper. Uses more power.",
		  "Falls over the wallpaper. Uses more power." }, 3, -1, {{ 0 }} },
	[RowUnder] = { "under", "RAIN BEHIND TERMINALS", { "off", "on" }, { "Off", "On" },
		{ "\U000f0e0a", "\U000f0597" },
		{ "Only the wallpaper shows through them.", "Falls behind blurred ones too. Uses more power." }, 2, -1, {{ 0 }} },
	[RowPattern] = { "pattern", "LIVING WALLPAPER", { "alive", "still" }, { "Alive", "Still" },
		{ "\U000f024a", "\U000f03e4" },
		{ "Light moves in wallpapers made for it. Uses more power.", "Every wallpaper stands still." }, 2, -1, {{ 0 }} },
};
static int amount = 8, sliding;      /* the blur's, 1 to MAXAMOUNT, as picom's strength */
#define MAXAMOUNT 20
static guint amountid;               /* a new one, not kept yet */
static DvRect sliderbox, sliderhit;
static int nonotes;                  /* the screen is too low for the lines under the rows */
static int nrows = NROWS;            /* dwl has none of ours from the frame on */
static char before[24];              /* the theme used before the wallpaper's, as shown */

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, grabbed;
static double ox, oy, cw;
static guint redrawid, rereadid;
static Atom themeatom;
static DvWl *wl;
static DvWsurface *wsurf;
static int cursoron, row, item, hotrow = -1, hotitem = -1;

static void redraw(void);

/* ------------------------------------------------------------ the choices */

static char *
script(void)
{
	static char path[PATH_MAX];
	char *p;
	ssize_t n;

	if (!*path && (n = readlink("/proc/self/exe", path, sizeof path - 40)) > 0) {
		path[n] = '\0';
		for (int i = 0; i < 2; i++)
			if ((p = strrchr(path, '/')))
				*p = '\0';
		strcat(path, "/session/sxn-appearance");
	}
	return path;
}

/* What is chosen now, as `sxn-appearance state` prints it: a line a row, its
 * word and the choice's, and the theme before the wallpaper's. */
static void
readstate(void)
{
	char *argv[] = { script(), "state", NULL }, *out = NULL, **lines;

	if (!g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL, NULL) || !out)
		return;
	lines = g_strsplit(out, "\n", -1);
	for (int l = 0; lines[l]; l++) {
		char *v = strchr(lines[l], ' ');

		if (!v)
			continue;
		*v++ = '\0';
		if (!strcmp(lines[l], "before")) {
			int up = 1;

			/* its name, as the picker writes it, short enough for a button */
			g_strlcpy(before, v, sizeof before);
			for (char *c = before; *c; c++) {
				if (*c == '-' || *c == '_')
					*c = ' ';
				if (up)
					*c = g_ascii_toupper(*c);
				up = *c == ' ';
			}
			if (strlen(before) > 11)
				strcpy(before + 10, "\u2026");
			rows[RowColours].labels[1] = before;
		}
		if (!strcmp(lines[l], "amount") && !sliding && !amountid)
			amount = CLAMP(atoi(v), 1, MAXAMOUNT);
		for (int r = 0; r < NROWS; r++) {
			if (strcmp(lines[l], rows[r].word))
				continue;
			rows[r].current = -1;
			for (int i = 0; i < rows[r].n; i++)
				if (!strcmp(v, rows[r].names[i]))
					rows[r].current = i;
		}
	}
	g_strfreev(lines);
	g_free(out);
	rows[RowRain].labels[1] = rows[RowIcons].labels[1] = rows[RowColours].current == 0 ? "Wallpaper" : "Theme";
}

static gboolean
reread(gpointer data)
{
	rereadid = 0;
	readstate();
	dv_themeload(&theme);
	redraw();
	return G_SOURCE_REMOVE;
}

/* A burst of changes (a look is two, a theme several) is read once. */
static void
changed(void)
{
	if (!rereadid)
		rereadid = g_timeout_add(60, reread, NULL);
}

static void
filechanged(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent e, gpointer data)
{
	changed();
}

static void
follow(const char *dir)
{
	GFile *f = g_file_new_for_path(dir);
	GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);

	if (m)
		g_signal_connect(m, "changed", G_CALLBACK(filechanged), NULL);
	g_object_unref(f);
}

static void quit(void);

static void
choose(int r, int i)
{
	char *argv[] = { script(), (char *)rows[r].word, NULL, NULL };

	if (i < 0 || i >= rows[r].n || i == rows[r].current)
		return;
	argv[2] = (char *)rows[r].names[i];
	g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
	if ((r == RowColours || r == RowApps) && i == 2)
		quit();   /* the picker takes the keyboard */
	rows[r].current = i;   /* at once; the files say the same soon */
	redraw();
}

static gboolean
keepamount(gpointer data)
{
	char num[8], *argv[] = { script(), "amount", num, NULL };

	amountid = 0;
	snprintf(num, sizeof num, "%d", amount);
	g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
	return G_SOURCE_REMOVE;
}

/* The blur follows once the slider rests: picom sets itself up anew for it. */
static void
setamount(int n)
{
	n = CLAMP(n, 1, MAXAMOUNT);
	if (n == amount)
		return;
	amount = n;
	if (amountid)
		g_source_remove(amountid);
	amountid = g_timeout_add(120, keepamount, NULL);
	redraw();
}

/* ------------------------------------------------------------------ drawing */

/* Metric hinting off, as the other panels. */
static cairo_t *
context(cairo_surface_t *s)
{
	cairo_t *cr = cairo_create(s);
	cairo_font_options_t *fo = cairo_font_options_create();

	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
	cairo_set_font_options(cr, fo);
	cairo_font_options_destroy(fo);
	return cr;
}

/* How wide the blur is: dimmed while it's off, and moving it turns it on. */
static double
amountrow(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0) + 10;
	char label[8];

	if (!draw)
		return headh + DV_SLIDERH;
	if (rows[RowBlur].current < 1)
		cairo_push_group(cr);
	dv_header(cr, &theme, font, rows[RowAmount].title, ox, y);
	snprintf(label, sizeof label, "%d", amount);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, label, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + cw, y, 0, DV_RIGHT);
	sliderbox = (DvRect){ ox, y + headh, cw, DV_SLIDERH };
	sliderhit = (DvRect){ ox - 6, y + headh - 6, cw + 12, DV_SLIDERH + 12 };
	dv_slider(cr, &theme, sliderbox, (amount - 1) / (MAXAMOUNT - 1.0),
		sliding || (cursoron && row == RowAmount) || hotrow == RowAmount);
	if (rows[RowBlur].current < 1) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
	return headh + DV_SLIDERH;
}

static double
drawrow(cairo_t *cr, double y, int draw, int r)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0) + 10;
	double bh = dv_glyphbuttonheight(cr, font, DV_TITLE, DV_BODYSMALL, DV_PADY + 2);
	double noteh = rows[r].notes[0] && !nonotes ? 8 + dv_textheight(cr, font, DV_CAPTION) : 0;
	double cell = (cw - 6 * (rows[r].n - 1)) / MAX(1, rows[r].n);

	/* it needs both the rain and the glass to see it through */
	int idle = r == RowUnder && (rows[RowRain].current < 1 || rows[RowBlur].current < 1);

	if (r == RowAmount)
		return amountrow(cr, y, draw);
	if (!draw)
		return headh + bh + noteh;
	if (idle)
		cairo_push_group(cr);
	dv_header(cr, &theme, font, rows[r].title, ox, y);
	for (int i = 0; i < rows[r].n; i++) {
		int state = DV_BORDERED;

		rows[r].box[i] = (DvRect){ ox + i * (cell + 6), y + headh, cell, bh };
		if (i == rows[r].current)
			state |= DV_ACTIVE;
		if ((cursoron && row == r && i == item) || (hotrow == r && hotitem == i))
			state |= DV_HOT;
		dv_glyphbutton(cr, &theme, font, rows[r].box[i], rows[r].glyphs[i], DV_TITLE, rows[r].labels[i],
			DV_BODYSMALL, state);
	}
	if (noteh) {
		dv_rgba(cr, theme.fg, 0.6);
		dv_label(cr, font, rows[r].current >= 0 ? rows[r].notes[rows[r].current] : "Your own mix.", DV_CAPTION,
			PANGO_WEIGHT_NORMAL, ox, y + headh + bh + 8, cw, DV_LEFT);
	}
	if (idle) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
	return headh + bh + noteh;
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy;

	for (int r = 0; r < nrows; r++) {
		if (r)
			y += 14;
		y += drawrow(cr, y, draw, r);
		if (r == RowLook) {
			y += 14;
			if (draw)
				dv_separator(cr, &theme, ox, y, cw);
			y += 1;
		}
	}
	return y - oy;
}

static int
measure(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	return h;
}

/* The card's height on a screen h high, without the notes where it's too low. */
static int
fit(int h)
{
	int full = measure();

	nonotes = full > h - 16;
	return nonotes ? measure() : full;
}

static gboolean
draw(gpointer data)
{
	int w = cardwidth;
	cairo_t *cr;

	redrawid = 0;
	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, w, winh))) {
		redrawid = g_timeout_add(8, draw, NULL); /* both buffers on screen: soon */
		return G_SOURCE_REMOVE;
	}
	cr = context(surface);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	dv_roundrect(cr, 0, 0, w, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, 1, 1, w - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);
	layout(cr, 1);
	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	if (wl)
		dv_wpresent(wsurf);
	else
		XFlush(dpy);
	return G_SOURCE_REMOVE;
}

static void
redraw(void)
{
	if (!redrawid)
		redrawid = g_idle_add(draw, NULL);
}

/* ------------------------------------------------------------- the panel */

static void
quit(void)
{
	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
	} else {
		XUngrabKeyboard(dpy, CurrentTime);
		XUngrabPointer(dpy, CurrentTime);
		XFlush(dpy);
	}
	if (amountid) {   /* moved a moment ago */
		g_source_remove(amountid);
		keepamount(NULL);
	}
	exit(0);
}

/* The arrows (or h j k l) walk the buttons, Enter or Space picks. */
static void
keyact(KeySym sym)
{
	int dx = 0, dy = 0;

	switch (sym) {
	case XK_Escape: case XK_q:
		quit();
		return;
	case XK_Right: case XK_l:
		dx = 1;
		break;
	case XK_Left: case XK_h:
		dx = -1;
		break;
	case XK_Down: case XK_j: case XK_Tab:
		dy = 1;
		break;
	case XK_Up: case XK_k: case XK_ISO_Left_Tab:
		dy = -1;
		break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (cursoron)
			choose(row, item);
		break;
	default:
		return;
	}
	if (!cursoron) {
		cursoron = 1;
		item = MAX(0, rows[row].current);
	} else if (dy) {
		row = (row + dy + nrows) % nrows;
		item = MAX(0, rows[row].current);
	} else if (row == RowAmount) {
		setamount(amount + dx);
	} else {
		item = CLAMP(item + dx, 0, rows[row].n - 1);
	}
	redraw();
}

static void
motion(double x, double y)
{
	int r = -1, at = -1;

	if (sliding) {
		setamount(1 + (int)lround(dv_sliderat(sliderbox, x) * (MAXAMOUNT - 1)));
		return;
	}
	for (int j = 0; j < nrows; j++)
		for (int i = 0; i < rows[j].n; i++)
			if (dv_in(rows[j].box[i], x, y))
				r = j, at = i;
	if (dv_in(sliderhit, x, y))
		r = RowAmount;
	if (r != hotrow || at != hotitem) {
		hotrow = r, hotitem = at;
		if (r >= 0)
			cursoron = 0; /* the pointer leads now */
		redraw();
	}
}

static void
press(int x, int y, unsigned int button)
{
	if (x < 0 || y < 0 || x >= cardwidth || y >= winh) {
		quit();
		return;
	}
	if ((button == Button4 || button == Button5) && dv_in(sliderhit, x, y))   /* the wheel */
		setamount(amount + (button == Button4 ? 1 : -1));
	if (button != Button1)
		return;
	if (dv_in(sliderhit, x, y)) {
		sliding = 1;
		motion(x, y);
		redraw();
		return;
	}
	for (int j = 0; j < nrows; j++)
		for (int i = 0; i < rows[j].n; i++)
			if (dv_in(rows[j].box[i], x, y))
				choose(j, i);
}

static void
release(unsigned int button)
{
	if (button == Button1 && sliding) {
		sliding = 0;
		redraw();
	}
}

static void
leave(void)
{
	if (hotrow >= 0) {
		hotrow = hotitem = -1;
		redraw();
	}
}

static void
xevent(XEvent *ev, void *data)
{
	if (ev->type == PropertyNotify) {
		if (ev->xproperty.atom == themeatom)
			changed();
		return;
	}
	dv_xunits(ev, xk);
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			redraw();
		break;
	case KeyPress:
		if (!dv_xlevelkey(&ev->xkey))
			keyact(XLookupKeysym(&ev->xkey, 0));
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button);
		break;
	case ButtonRelease:
		release(ev->xbutton.button);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		leave();
		break;
	}
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h)
		quit(); /* its output went away */
	winx = (w - cardwidth) / 2;
	winy = (h - winh) / 2;
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button);
		break;
	case DV_WRELEASE:
		release(e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		leave();
		break;
	default:
		break;
	}
}

int
main(void)
{
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME");
	char dir[PATH_MAX];
	int mx, my, mw, mh;

	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = cardwidth - 2 * ox;
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	readstate();
	snprintf(dir, sizeof dir, "%s/.local/state/scionux", home ? home : "");
	follow(dir);
	if (cfg && *cfg)
		snprintf(dir, sizeof dir, "%s/scionux/dock", cfg);
	else
		snprintf(dir, sizeof dir, "%s/.config/scionux/dock", home ? home : "");
	follow(dir);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);

	if (getenv("WAYLAND_DISPLAY")) {
		nrows = RowFrame;
		rows[RowLook].notes[0] = "Icons in the theme's colours.";
		rows[RowLook].notes[1] = "Silhouette icons.";
		if (!(wl = dv_wopen())) {
			fputs("sxn-appearance: can't open the Wayland display\n", stderr);
			return 1;
		}
		winh = measure();
		dv_winput(wl, winput, NULL);
		dv_wwatch(wl);
		wsurf = dv_wpanel(wl, "sxn-appearance", wconfigure, NULL);
		g_main_loop_run(g_main_loop_new(NULL, FALSE));
		return 0;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-appearance: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	xk = dv_xscale(dpy);
	themeatom = XInternAtom(dpy, "_SXN_THEME", False);
	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	winh = fit(mh);
	winx = mx + (mw - cardwidth) / 2;
	winy = my + (mh - winh) / 2;
	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, cardwidth, winh, xk, "sxn-appearance", "POPUP_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask);
	XSelectInput(dpy, root, PropertyChangeMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = dv_xsurface(dpy, win, vis.visual, cardwidth, winh, xk);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-appearance: can't take the keyboard\n", stderr);
		return 1;
	}
	dv_xwatch(dpy, xevent, NULL);
	redraw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
