/* sxn-bar-settings: the top bar's settings panel.
 *
 *   sxn-bar-settings [x]
 *
 * A right click on an empty part of the bar opens it (sxn-bar-action, then
 * sxn-panel bar), the card dropping under the bar at x, which the bar
 * passes in SXN_BAR_X; without either, under the pointer (on X) or in the
 * middle. Escape or a click outside closes it.
 *
 * The bar's look: its style (Auto, Glass, Blur, Solid or Minimal), its
 * corners (Square or Round), the colour of its text (Auto, Light or Dark),
 * Glass's and Blur's opacity and how wide the blur is. Each choice is written at once to its file in
 * ~/.config/scionux/bar (style, corners, text, opacity, blur), which the bar
 * follows, so it changes above the card as it is
 * set. What Auto and the rest come to is the bar's to work out (see
 * sxn-bar.c). */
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
/* the bar's own settings, of which the panel uses the defaults and sizes */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "config.h"
#pragma GCC diagnostic pop

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

/* The choices, in the order the buttons show them, with the words the
 * bar's files use. */
static const char *stylenames[]  = { "auto", "glass", "blur", "solid", "minimal" };
static const char *stylelabels[] = { "Auto", "Glass", "Blur", "Solid", "Minimal" };
static const char *styleglyphs[] = { "\U000f0068", "\U000f01cb", "\U000f00b5", "\U000f14fb", "\U000f01d8" };
static const char *stylenotes[]  = {
	"Readable on any wallpaper: a backdrop only if needed.",
	"The theme's background, see-through.",
	"Glass over the wallpaper blurred. Drawn once: no extra power.",
	"The theme's background.",
	"No backdrop: the wallpaper as it is.",
};
static const char *cornernames[]  = { "square", "round" };
static const char *cornerlabels[] = { "Square", "Round" };
static const char *cornerglyphs[] = { "\U000f0763", "\U000f14fc" };
static const char *textnames[]   = { "auto", "light", "dark" };
static const char *textlabels[]  = { "Auto", "Light", "Dark" };
static const char *textglyphs[]  = { "\U000f00e1", "\U000f05a8", "\U000f0594" };
enum { RowStyle, RowCorners, RowText, RowOpacity, RowBlur, NROWS };
enum { Glass = 1, Blur };             /* of the styles */
#define MAXCHOICES 5
static const int minopacity = 10, opacitystep = 5;

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, grabbed, anchor = -1;
static double ox, oy, cw;            /* the content's corner and width */
static guint redrawid;

/* Wayland: a surface over the output, the card drawn at winx, winy */
static DvWl *wl;
static DvWsurface *wsurf;

static char confdir[PATH_MAX];
static int style, corners, text, opacity = glassopacity, blur = blurdefault;   /* style, corners and text index the arrays above */

/* each row of choices: its names (for its file), how many, the current one
 * and the buttons as drawn last */
static struct { const char *file, **names; int n, *current; DvRect box[MAXCHOICES]; } rows[NROWS] = {
	[RowStyle] = { "style", stylenames, 5, &style },
	[RowCorners] = { "corners", cornernames, 2, &corners },
	[RowText]  = { "text", textnames, 3, &text },
};
static DvRect sliderbox, sliderhit, blurbox, blurhit;
static int cursoron, row = RowStyle, hotrow = -1, hotitem = -1, sliding;   /* sliding: the slider's row */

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

/* Replaced whole, so the bar never reads half a file. */
static void
writefile(const char *name, const char *content)
{
	char path[PATH_MAX + 64], tmp[PATH_MAX + 128];
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fputs(content, f);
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
		snprintf(confdir, sizeof confdir, "%s/scionux/bar", cfg);
	else
		snprintf(confdir, sizeof confdir, "%s/.config/scionux/bar", home ? home : "");
	for (char *p = confdir + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(confdir, 0755);
			*p = '/';
		}
	mkdir(confdir, 0755);

	style = readchoice("style", stylenames, LENGTH(stylenames), 0);
	corners = readchoice("corners", cornernames, LENGTH(cornernames), 0);
	text = readchoice("text", textnames, LENGTH(textnames), 0);
	snprintf(path, sizeof path, "%s/blur", confdir);
	if ((f = fopen(path, "r"))) {
		if (fgets(line, sizeof line, f) && atoi(line) > 0)
			blur = MIN(atoi(line), DV_MAXBLUR);
		fclose(f);
	}
	snprintf(path, sizeof path, "%s/opacity", confdir);
	if ((f = fopen(path, "r"))) {
		if (fgets(line, sizeof line, f) && atoi(line) > 0)
			opacity = atoi(line);
		fclose(f);
	}
	opacity = opacity < minopacity ? minopacity : opacity > 100 ? 100 : opacity;
}

static void redraw(void);

/* Row r's choice i, written to its file. */
static void
choose(int r, int i)
{
	char line[32];

	if (!rows[r].names || i < 0 || i >= rows[r].n || i == *rows[r].current)
		return;
	*rows[r].current = i;
	snprintf(line, sizeof line, "%s\n", rows[r].names[i]);
	writefile(rows[r].file, line);
	redraw();
}

static void
setopacity(int pct)
{
	char line[16];

	pct = (int)lround((double)pct / opacitystep) * opacitystep;
	pct = pct < minopacity ? minopacity : pct > 100 ? 100 : pct;
	if (pct == opacity)
		return;
	opacity = pct;
	snprintf(line, sizeof line, "%d\n", pct);
	writefile("opacity", line);
	redraw();
}

static void
setblur(int n)
{
	char line[16];

	n = CLAMP(n, 1, DV_MAXBLUR);
	if (n == blur)
		return;
	blur = n;
	snprintf(line, sizeof line, "%d\n", n);
	writefile("blur", line);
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

/* A row of choices as glyph buttons, the current one lit. */
static double
choices(cairo_t *cr, double y, int draw, int r, const char *title, const char **glyphs, const char **labels)
{
	int n = rows[r].n, current = *rows[r].current;
	DvRect *boxes = rows[r].box;
	double headh = dv_header(cr, &theme, font, NULL, 0, 0);
	double bh = dv_glyphbuttonheight(cr, font, DV_TITLE, DV_BODYSMALL, DV_PADY + 2), cell;
	int i, state;

	if (!draw)
		return headh + 10 + bh;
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

/* The style's buttons and, under them, what the one chosen does. */
static double
stylerow(cairo_t *cr, double y, int draw)
{
	double h = choices(cr, y, draw, RowStyle, "STYLE", styleglyphs, stylelabels);
	double nh = dv_textheight(cr, font, DV_CAPTION);

	if (draw) {
		dv_rgba(cr, theme.fg, 0.6);
		dv_label(cr, font, stylenotes[style], DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y + h + 8, cw, DV_LEFT);
	}
	return h + 8 + nh;
}

/* Glass's and Blur's opacity: dimmed while another style is chosen, but still set. */
static double
opacityrow(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0);
	char label[16];

	if (!draw)
		return headh + 10 + DV_SLIDERH;
	if (style != Glass && style != Blur)
		cairo_push_group(cr);
	dv_header(cr, &theme, font, "OPACITY", ox, y);
	snprintf(label, sizeof label, "%d %%", opacity);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, label, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + cw, y, 0, DV_RIGHT);
	y += headh + 10;
	sliderbox = (DvRect){ ox, y, cw, DV_SLIDERH };
	sliderhit = (DvRect){ ox - 6, y - 6, cw + 12, DV_SLIDERH + 12 };
	dv_sliderticks(cr, &theme, sliderbox, (double)(opacity - minopacity) / (100 - minopacity),
	               sliding == RowOpacity || (cursoron && row == RowOpacity) || hotrow == RowOpacity,
	               (100 - minopacity) / 10 + 1);
	if (style != Glass && style != Blur) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
	return headh + 10 + DV_SLIDERH;
}

/* How wide Blur's blur is, dimmed like the opacity. */
static double
blurrow(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0);
	char label[16];

	if (!draw)
		return headh + 10 + DV_SLIDERH;
	if (style != Blur)
		cairo_push_group(cr);
	dv_header(cr, &theme, font, "BLUR AMOUNT", ox, y);
	snprintf(label, sizeof label, "%d", blur);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, label, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + cw, y, 0, DV_RIGHT);
	blurbox = (DvRect){ ox, y + headh + 10, cw, DV_SLIDERH };
	blurhit = (DvRect){ ox - 6, y + headh + 4, cw + 12, DV_SLIDERH + 12 };
	dv_slider(cr, &theme, blurbox, (blur - 1) / (DV_MAXBLUR - 1.0),
	          sliding == RowBlur || (cursoron && row == RowBlur) || hotrow == RowBlur);
	if (style != Blur) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
	return headh + 10 + DV_SLIDERH;
}

/* The whole card, top to bottom: returns its content's height. */
static double
layout(cairo_t *cr, int draw)
{
	double y = oy;

	y += stylerow(cr, y, draw);
	y += 14;
	y += choices(cr, y, draw, RowCorners, "CORNERS", cornerglyphs, cornerlabels);
	y += 14;
	if (draw)
		dv_separator(cr, &theme, ox, y, cw);
	y += 1 + 14;
	y += choices(cr, y, draw, RowText, "TEXT", textglyphs, textlabels);
	y += 14;
	if (draw)
		dv_separator(cr, &theme, ox, y, cw);
	y += 1 + 14;
	y += opacityrow(cr, y, draw);
	y += 14;
	y += blurrow(cr, y, draw);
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
	else if (row == RowOpacity)
		setopacity(opacity + dx * opacitystep);
	else if (row == RowBlur)
		setblur(blur + dx);
	else
		choose(row, *rows[row].current + dx);
	redraw();
}

static void
motion(double x, double y)
{
	int i, j, r = -1, item = -1;

	if (sliding == RowBlur) {
		setblur(1 + (int)lround(dv_sliderat(blurbox, x) * (DV_MAXBLUR - 1)));
		return;
	}
	if (sliding) {
		setopacity(minopacity + (int)lround(dv_sliderat(sliderbox, x) * (100 - minopacity)));
		return;
	}
	for (j = 0; j < NROWS; j++)
		for (i = 0; i < rows[j].n; i++)
			if (dv_in(rows[j].box[i], x, y))
				r = j, item = i;
	if (dv_in(sliderhit, x, y))
		r = RowOpacity;
	if (dv_in(blurhit, x, y))
		r = RowBlur;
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
			setopacity(opacity + (button == Button4 ? opacitystep : -opacitystep));
		else if (dv_in(blurhit, x, y))
			setblur(blur + (button == Button4 ? 1 : -1));
		return;
	}
	if (button != Button1)
		return;
	for (j = 0; j < NROWS; j++)
		for (i = 0; i < rows[j].n; i++)
			if (dv_in(rows[j].box[i], x, y))
				choose(j, i);
	if (dv_in(sliderhit, x, y) || dv_in(blurhit, x, y)) {
		sliding = dv_in(blurhit, x, y) ? RowBlur : RowOpacity;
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

/* Under the bar at the anchor (the middle without one), kept on the
 * monitor mx, my, mw. */
static void
place(int mx, int my, int mw)
{
	int w = settingswidth, x = (anchor >= 0 ? anchor : mx + mw / 2) - w / 2;

	if (x > mx + mw - w - settingsedge)
		x = mx + mw - w - settingsedge;
	if (x < mx + settingsedge)
		x = mx + settingsedge;
	winx = x;
	winy = my + dv_px(barheight) + settingsgap;
}

/* ------------------------------------------------------------------ Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h)
		quit(); /* its output went away */
	place(0, 0, w);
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
	wsurf = dv_wpanel(wl, "sxn-bar-settings", wconfigure, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
	int mx, my, mw, mh, rx, ry, wx, wy;
	unsigned int mask;
	Window dummy;

	if (argc == 2 && argv[1][0] >= '0' && argv[1][0] <= '9') {
		anchor = atoi(argv[1]);
	} else if (argc != 1) {
		fputs("usage: sxn-bar-settings [x]\n", stderr);
		return 2;
	}
	if (anchor < 0 && barx && *barx)
		anchor = atoi(barx);
	readsettings();
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = settingswidth - 2 * ox;

	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-bar-settings: can't open the Wayland display\n", stderr);
			return 1;
		}
		dv_themedefaults(&theme);
		dv_themeload(&theme);
		winh = measure();
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-bar-settings: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	winh = measure();
	if (anchor < 0 && XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask))
		anchor = rx;
	anchor = (int)(anchor / xk); /* on the root: pixels */
	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	place(mx, my, mw);

	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, settingswidth, winh, xk, "sxn-bar-settings", "DROPDOWN_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask
		| PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = dv_xsurface(dpy, win, vis.visual, settingswidth, winh, xk);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-bar-settings: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_xwatch(dpy, xevent, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
