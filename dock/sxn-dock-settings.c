/* sxn-dock-settings: the dock's settings panel.
 *
 *   sxn-dock-settings [x y]
 *
 * The dock opens it from Dock Settings… in its right-button menu, in the
 * middle of the screen where that menu was. x y, when given, is a point on
 * the dock's inner side to open against instead. Escape or a click
 * outside closes it.
 *
 * Where the dock sits (the left, bottom or right edge), how large its icons
 * are, when it shows, and its style: the shelf (glass, solid or none) and
 * the icons (silhouettes, the theme's colours or their own). Each choice is written at once to its
 * file in ~/.config/scionux/dock (position, size, visibility, style, icons),
 * which the dock follows, so the dock changes under the card as it is set. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <glib.h>
#include <glib-unix.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "scionux.h"
/* the dock's own settings, of which the panel uses its sizes */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "config.h"
#pragma GCC diagnostic pop

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

static const char *font = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */

/* The choices, in the order the buttons show them, with the words the
 * dock's files use. */
static const char *posnames[]   = { "left", "bottom", "right" };
static const char *poslabels[]  = { "Left", "Bottom", "Right" };
static const char *posglyphs[]  = { "\U000f10aa", "\U000f10a9", "\U000f10ab" };
static const char *visnames[]   = { "always", "first-app", "hidden" };
static const char *vislabels[]  = { "Always", "Auto", "Hidden" };
static const char *visglyphs[]  = { "\U000f0208", "\U000f10ad", "\U000f0209" };
static const char *visnotes[]   = {
	"Always out, over the windows.",
	"Out on an empty workspace, away once a window opens.",
	"Away until the pointer reaches its edge.",
};
static const char *stylenames[] = { "glass", "solid", "minimal" };
static const char *stylelabels[]= { "Glass", "Solid", "Minimal" };
static const char *styleglyphs[]= { "\U000f00b5", "\U000f14fb", "\U000f01d8" };
static const char *iconnames[]  = { "mono", "theme", "colour" };
/* The middle one says Wallpaper when the theme is made from it. */
static const char *iconlabels[] = { "Silhouette", "Theme", "Colour" };
static const char *iconglyphs[] = { "\U000f0301", "\U000f02e9", "\U000f03d8" };
enum { RowPosition, RowSize, RowShow, RowStyle, RowIcons, NROWS };
#define MAXCHOICES 3

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, grabbed;
static int anchorx = -1, anchory = -1;
static double ox, oy, cw;            /* the content's corner and width */
static guint redrawid;

/* Wayland: a surface over the output, the card drawn at winx, winy */
static DvWl *wl;
static DvWsurface *wsurf;

static char confdir[PATH_MAX];
static int position = 1, size = defaulticon, visibility = 1, style = 0, icons = 0; /* indexes into the arrays above */
static int openedat = -1;           /* the position the card was placed for */

/* what can be pointed at, as drawn last */
/* each row of choices: its names (for its file), how many, the current one
 * and the buttons as drawn last */
static struct { const char *file, **names; int n, *current; DvRect box[MAXCHOICES]; } rows[NROWS] = {
	[RowPosition] = { "position", posnames, 3, &position },
	[RowShow]     = { "visibility", visnames, 3, &visibility },
	[RowStyle]    = { "style", stylenames, 3, &style },
	[RowIcons]    = { "icons", iconnames, 3, &icons },
};
static DvRect sliderbox, sliderhit;
static int cursoron, row = RowPosition, hotrow = -1, hotitem = -1, sliding;

/* ------------------------------------------------------------ the files */

static char *
trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == '\n' || e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
		*--e = '\0';
	return s;
}

static int
readchoice(const char *name, const char **names, int n, int def)
{
	char path[PATH_MAX + 64], line[64];
	FILE *f;
	int i, got = def;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	if (!(f = fopen(path, "r")))
		return def;
	if (fgets(line, sizeof line, f))
		for (i = 0; i < n; i++)
			if (!strcmp(trim(line), names[i]))
				got = i;
	fclose(f);
	return got;
}

/* Replaced whole, so the dock never reads half a file. */
static void
writefile(const char *name, const char *text)
{
	char path[PATH_MAX + 64], tmp[PATH_MAX + 128];
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fputs(text, f);
	if (fclose(f) == 0)
		rename(tmp, path);
	else
		unlink(tmp);
}

static void
readsettings(void)
{
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME");
	char path[PATH_MAX + 64], line[64];
	FILE *f;

	if (cfg && *cfg)
		snprintf(confdir, sizeof confdir, "%s/scionux/dock", cfg);
	else
		snprintf(confdir, sizeof confdir, "%s/.config/scionux/dock", home ? home : "");
	for (char *p = confdir + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(confdir, 0755);
			*p = '/';
		}
	mkdir(confdir, 0755);

	position = readchoice("position", posnames, LENGTH(posnames), 1);
	visibility = readchoice("visibility", visnames, LENGTH(visnames), 1);
	style = readchoice("style", stylenames, LENGTH(stylenames), 0);
	{
		char real[PATH_MAX], *base = realpath(dv_themedir(), real) ? strrchr(real, '/') : NULL;

		if (base && !strcmp(base, "/wallpaper"))
			iconlabels[1] = "Wallpaper";
	}
	icons = readchoice("icons", iconnames, LENGTH(iconnames), 0);
	snprintf(path, sizeof path, "%s/size", confdir);
	if ((f = fopen(path, "r"))) {
		if (fgets(line, sizeof line, f) && atoi(line) > 0)
			size = atoi(line);
		fclose(f);
	}
	size = size < minicon ? minicon : size > maxicon ? maxicon : size;
}

static void redraw(void);

/* Row r's choice i, written to its file. */
static void
choose(int r, int i)
{
	char text[32];

	if (!rows[r].names || i < 0 || i >= rows[r].n || i == *rows[r].current)
		return;
	*rows[r].current = i;
	snprintf(text, sizeof text, "%s\n", rows[r].names[i]);
	writefile(rows[r].file, text);
	redraw();
}

static void
setsize(int px)
{
	char text[16];

	px = minicon + (int)lround((double)(px - minicon) / sizestep) * sizestep;
	px = px < minicon ? minicon : px > maxicon ? maxicon : px;
	if (px == size)
		return;
	size = px;
	snprintf(text, sizeof text, "%d\n", px);
	writefile("size", text);
	redraw();
}

/* ------------------------------------------------------------------ layout */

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

/* A row of choices as glyph buttons, the current one lit; title NULL
 * leaves out its header. */
static double
choices(cairo_t *cr, double y, int draw, int r, const char *title, const char **glyphs, const char **labels)
{
	int n = rows[r].n, current = *rows[r].current;
	DvRect *boxes = rows[r].box;
	double headh = dv_header(cr, &theme, font, NULL, 0, 0);
	double bh = dv_glyphbuttonheight(cr, font, DV_TITLE, DV_BODYSMALL, DV_PADY + 2), cell;
	int i, state;

	if (!title)
		headh = -10;
	if (!draw)
		return headh + 10 + bh;
	if (title)
		dv_header(cr, &theme, font, title, ox, y);
	y += headh + 10;
	cell = (cw - 6 * (n - 1)) / n;
	for (i = 0; i < n; i++) {
		boxes[i] = (DvRect){ ox + i * (cell + 6), y, cell, bh };
		state = DV_BORDERED;
		if (i == current)
			state |= DV_ACTIVE;
		if ((cursoron && row == r && i == current) || (hotrow == r && hotitem == i))
			state |= DV_HOT;
		dv_glyphbutton(cr, &theme, font, boxes[i], glyphs[i], DV_TITLE, labels[i], DV_BODYSMALL, state);
	}
	return headh + 10 + bh;
}

static double
sizerow(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0);
	char text[16];

	if (!draw)
		return headh + 10 + DV_SLIDERH;
	dv_header(cr, &theme, font, "SIZE", ox, y);
	snprintf(text, sizeof text, "%d px", size);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, text, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + cw, y, 0, DV_RIGHT);
	y += headh + 10;
	sliderbox = (DvRect){ ox, y, cw, DV_SLIDERH };
	sliderhit = (DvRect){ ox - 6, y - 6, cw + 12, DV_SLIDERH + 12 };
	dv_sliderticks(cr, &theme, sliderbox, (double)(size - minicon) / (maxicon - minicon),
	               sliding || (cursoron && row == RowSize) || hotrow == RowSize,
	               (maxicon - minicon) / sizestep + 1);
	return headh + 10 + DV_SLIDERH;
}

static double
showrow(cairo_t *cr, double y, int draw)
{
	double h = choices(cr, y, draw, RowShow, "SHOW", visglyphs, vislabels);
	double nh = dv_textheight(cr, font, DV_CAPTION);

	if (draw) {
		dv_rgba(cr, theme.fg, 0.6);
		dv_label(cr, font, visnotes[visibility], DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y + h + 8, cw, DV_LEFT);
	}
	return h + 8 + nh;
}

/* The whole card, top to bottom: returns its content's height. */
static double
layout(cairo_t *cr, int draw)
{
	double y = oy;

	y += choices(cr, y, draw, RowPosition, "POSITION", posglyphs, poslabels);
	y += 14;
	y += sizerow(cr, y, draw);
	y += 14;
	if (draw)
		dv_separator(cr, &theme, ox, y, cw);
	y += 1 + 14;
	y += showrow(cr, y, draw);
	y += 14;
	if (draw)
		dv_separator(cr, &theme, ox, y, cw);
	y += 1 + 14;
	y += choices(cr, y, draw, RowStyle, "STYLE", styleglyphs, stylelabels);
	y += 6;
	y += choices(cr, y, draw, RowIcons, NULL, iconglyphs, iconlabels);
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

/* ------------------------------------------------------------------ drawing */

static gboolean redrawnow(gpointer data);

static void
draw(void)
{
	int w = settingswidth;
	cairo_t *cr;

	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, w, winh))) {
		if (!redrawid) /* both buffers on screen: soon */
			redrawid = g_timeout_add(8, redrawnow, NULL);
		return;
	}
	cr = context(surface);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* the card: the theme's background, a 2px border in the accent */
	dv_roundrect(cr, 0, 0, w, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, 1, 1, w - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);

	cairo_save(cr);
	dv_roundrect(cr, DV_POPUPBORDER, DV_POPUPBORDER, w - 2 * DV_POPUPBORDER, winh - 2 * DV_POPUPBORDER,
	             DV_RADIUS - DV_POPUPBORDER);
	cairo_clip(cr);
	layout(cr, 1);
	cairo_restore(cr);

	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	if (wl)
		dv_wpresent(wsurf);
	else
		XFlush(dpy);
}

static gboolean
redrawnow(gpointer data)
{
	redrawid = 0;
	draw();
	return G_SOURCE_REMOVE;
}

/* Draws once the loop is idle, so several changes make one frame. */
static void
redraw(void)
{
	if (!redrawid)
		redrawid = g_idle_add(redrawnow, NULL);
}

/* ------------------------------------------------------------- the panel */

static void
quit(void)
{
	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
		exit(0);
	}
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XFlush(dpy);
	exit(0);
}

/* Left and right change the row's choice; the first key only shows the
 * cursor. */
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
	default:
		return;
	}
	if (!cursoron) {
		cursoron = 1;
		redraw();
		return;
	}
	if (dy)
		row = (row + dy + NROWS) % NROWS;
	else if (row == RowSize)
		setsize(size + dx * sizestep);
	else
		choose(row, *rows[row].current + dx);
	redraw();
}

static void
motion(double x, double y)
{
	int i, j, r = -1, item = -1;

	if (sliding) {
		setsize(minicon + (int)lround(dv_sliderat(sliderbox, x) * (maxicon - minicon)));
		return;
	}
	for (j = 0; j < NROWS; j++)
		for (i = 0; i < rows[j].n; i++)
			if (dv_in(rows[j].box[i], x, y))
				r = j, item = i;
	if (dv_in(sliderhit, x, y))
		r = RowSize;
	if (r != hotrow || item != hotitem) {
		hotrow = r, hotitem = item;
		if (r >= 0)
			cursoron = 0; /* the pointer leads now */
		redraw();
	}
}

static void
press(int x, int y, unsigned int button)
{
	int i, j;

	if (x < 0 || y < 0 || x >= settingswidth || y >= winh) {
		quit();
		return;
	}
	if (button == Button4 || button == Button5) { /* the wheel over the slider */
		if (dv_in(sliderhit, x, y))
			setsize(size + (button == Button4 ? sizestep : -sizestep));
		return;
	}
	if (button != Button1)
		return;
	for (j = 0; j < NROWS; j++)
		for (i = 0; i < rows[j].n; i++)
			if (dv_in(rows[j].box[i], x, y))
				choose(j, i);
	if (dv_in(sliderhit, x, y)) {
		sliding = 1;
		motion(x, y);
	}
	redraw();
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
xevent(XEvent *ev, void *data)
{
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
		if (hotrow >= 0 && !sliding)
			hotrow = hotitem = -1, redraw();
		break;
	}
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ placing */

/* Against the dock's inner side at the anchor, on the side the dock was on
 * when it opened, kept on the monitor mx, my, mw, mh and below the bar;
 * without an anchor, in the middle. */
static void
place(int mx, int my, int mw, int mh)
{
	int w = settingswidth, top = my + settingsbar + settingsedge, x, y;

	if (anchorx < 0 || anchory < 0) {
		x = mx + (mw - w) / 2;
		y = my + (mh - winh) / 2;
	} else if (openedat == 0) { /* the left edge */
		x = anchorx + settingsgap;
		y = anchory - winh / 2;
	} else if (openedat == 2) { /* the right */
		x = anchorx - settingsgap - w;
		y = anchory - winh / 2;
	} else {
		x = anchorx - w / 2;
		y = anchory - settingsgap - winh;
	}
	if (x > mx + mw - w - settingsedge)
		x = mx + mw - w - settingsedge;
	if (x < mx + settingsedge)
		x = mx + settingsedge;
	if (y > my + mh - winh - settingsedge)
		y = my + mh - winh - settingsedge;
	if (y < top)
		y = top;
	winx = x, winy = y;
}

/* ------------------------------------------------------------------ Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h)
		quit(); /* its output went away */
	place(0, 0, w, h);
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		/* the key's own symbol, as XLookupKeysym(e, 0): h and H alike */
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
		if (hotrow >= 0 && !sliding)
			hotrow = hotitem = -1, redraw();
		break;
	}
}

static int
wmain(void)
{
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-dock-settings", wconfigure, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	int mx, my, mw, mh;

	if (argc == 3) {
		anchorx = atoi(argv[1]);
		anchory = atoi(argv[2]);
	} else if (argc != 1) {
		fputs("usage: sxn-dock-settings [x y]\n", stderr);
		return 2;
	}
	readsettings();
	openedat = position;
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = settingswidth - 2 * ox;

	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-dock-settings: can't open the Wayland display\n", stderr);
			return 1;
		}
		dv_themedefaults(&theme);
		dv_themeload(&theme);
		winh = measure();
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-dock-settings: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	if (anchorx >= 0 && anchory >= 0) /* on the root: pixels */
		anchorx = (int)(anchorx / xk), anchory = (int)(anchory / xk);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	winh = measure();
	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	place(mx, my, mw, mh);

	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, settingswidth, winh, xk, "sxn-dock-settings", "POPUP_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask
		| PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = dv_xsurface(dpy, win, vis.visual, settingswidth, winh, xk);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-dock-settings: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_xwatch(dpy, xevent, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
