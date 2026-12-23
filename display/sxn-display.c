/* sxn-display: the display panel,
 * dropping from the bar under its button.
 *
 *   sxn-display [--demo] [--list] [x]
 *   sxn-display --restore | --keep      (Wayland)
 *
 * x is where along the bar to open (sxn-bar passes SXN_BAR_X); without
 * either, under the pointer. --demo shows invented displays (demo.c,
 * SXN_DISPDEMO picks a start) and touches nothing real. Escape or a click
 * outside closes it. --list prints what it would show and exits. --restore
 * puts the displays back as they were last set and exits; --keep runs all
 * session and does so whenever one is plugged in or out (wlr.c; on X
 * sxn-dwm-session does it, at login).
 *
 * The display shown (a picker beside it when there are several), its
 * brightness, the night light, the text size, its resolution and refresh rate, and the
 * layout: mirror or extend, the displays drawn to scale, dragged to arrange
 * them, right-clicked or r to rotate one. Keys: j/k between
 * sections, h/l within one (a slider moves by 5), Enter picks, ctrl with
 * h/j/k/l moves the display shown to that side of the others.
 *
 * On X there's no scale, since X11 can't scale one display sharply: picking
 * a lower resolution is how that session makes things larger, and the text
 * size makes text larger in the apps that read Xft.dpi. Under Wayland each
 * display has its own scale, which does both, in place of the text size, and
 * there's no mirroring, which dwl doesn't do. There it is a layer surface
 * over the output with the card drawn in it. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XF86keysym.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <glib.h>
#include <glib-unix.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scionux.h"
#include "disp.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

/* the glyphs */
#define GL_LAPTOP  "\U000f0322"
#define GL_MONITOR "\U000f0379"
#define GL_CHECK   "\U000f012c"

Displays ds;
static const Backend *backend;

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, anchor;
static DvWl *wl;                    /* under Wayland, with its surface */
static DvWsurface *wsurf;
static int anchorset, fromright;    /* the anchor given; from the right edge */
static Atom scaleatom;
static double ox, oy, cw;
static double px = -1, py = -1;
static guint redrawid;
static Cursor arrow, hand, grabbing;

/* the display shown */
static char selname[32];

/* the cursor: a section, and where in it */
enum { S_DISPLAYS, S_BRIGHTNESS, S_NIGHT, S_TEXT, S_SCALE, S_RESOLUTION, S_REFRESH, S_MIRROR, S_LAYOUT, S_COUNT };
static int cursoron, section = -1, selected;

/* changes under way */
static int busy;                    /* an action hasn't ended */
static int pendingmirror = -1;      /* 0 or 1 while a mirror change runs */
static Rect pendingrects[MAXDISP];  /* the layout asked for, shown until it's done */
static int npending;
static int textpreview = -1;        /* the text size's stop asked for */
static int brightwant = -1;         /* a brightness waiting to be set */
static guint brightid;
static int nightwant = -1;          /* 0 or 1 until the night light is so */
static guint nightid;

/* dragging */
enum { D_NONE, D_BRIGHT, D_TEXT, D_MAP };
static int dragging, dragrect = -1;
static double pressx, pressy, dragdx, dragdy, dragtext = -1;

/* the rotate menu */
static char rotname[32];
static int rotidx;
static double rotx, roty;

/* what can be pointed at */
enum { H_PICK, H_BRIGHT, H_NIGHT, H_TEXT, H_SCALE, H_RES, H_REFRESH, H_MIRROR, H_MAPRECT, H_MAP, H_ROT, H_MENU };
typedef struct {
	DvRect r;
	int kind, index;
	char tip[160];
} Hit;
static Hit hits[64];
static int nhits;
static int tiphit = -1;
static guint tipid;

/* the layout map's scale, as last drawn */
static double mapox, mapoy, mapratio, mapbx, mapby;
static Rect maprects[MAXDISP];
static int nmaprects;
static DvRect brightrow, textrow, mapbox;

/* ------------------------------------------------------------------ model */

static Disp *
current(void)
{
	Disp *fallback = NULL;
	int i;

	for (i = 0; i < ds.n; i++) {
		Disp *d = &ds.d[i];

		if (!d->enabled || d->w <= 0)
			continue;
		if (!strcmp(d->name, selname))
			return d;
		if ((d->primary && (!fallback || !fallback->primary)) || !fallback)
			fallback = d;
	}
	return fallback;
}

static int
segments(Disp **out)
{
	int i, n = 0;

	for (i = 0; i < ds.n; i++)
		if (ds.d[i].enabled && ds.d[i].w > 0)
			out[n++] = &ds.d[i];
	return n;
}

static Disp *
builtin(void)
{
	int i;

	for (i = 0; i < ds.n; i++)
		if (ds.d[i].builtin)
			return &ds.d[i];
	return NULL;
}

static int
mirrorednow(void)
{
	int i;

	for (i = 0; i < ds.n; i++)
		if (ds.d[i].enabled && *ds.d[i].mirrorof)
			return 1;
	return 0;
}

static int
mirrorenabled(void)
{
	return pendingmirror >= 0 ? pendingmirror : mirrorednow();
}

static int
mirroravailable(void)
{
	Disp *b = builtin();

	return b && b->enabled && ds.n > 1 && !ds.nomirror;
}

/* the rects the layout shows: those asked for while a change runs, and with
 * the outside ones folded onto the built-in one while mirroring starts */
static int
shownrects(Rect *out)
{
	int i, n = 0;
	Disp *b = builtin();

	if (npending) {
		memcpy(out, pendingrects, npending * sizeof *out);
		return npending;
	}
	for (i = 0; i < ds.n; i++) {
		Disp *d = &ds.d[i];

		if (!d->enabled || d->w <= 0 || *d->mirrorof)
			continue;
		if (pendingmirror == 1 && b && d != b)
			continue;
		out[n++] = logicalrect(d);
	}
	return n;
}

static int
mirrorsof(const char *name, const char **out)
{
	int i, n = 0;
	Disp *b = builtin();

	for (i = 0; i < ds.n; i++) {
		Disp *d = &ds.d[i];

		if (!d->enabled)
			continue;
		if (!strcmp(d->mirrorof, name) || (pendingmirror == 1 && b && d != b && !strcmp(name, b->name)))
			out[n++] = d->name;
	}
	return n;
}

static int
layoutmovable(void)
{
	Rect r[MAXDISP];

	return shownrects(r) > 1;
}

static int
counts(int s)
{
	Disp *d = current(), *seg[MAXDISP];
	Size sz[MAXOPTS];
	Refresh rf[MAXOPTS];
	double sc[MAXOPTS];

	switch (s) {
	case S_DISPLAYS: return segments(seg) > 1 ? segments(seg) : 0;
	case S_BRIGHTNESS: return d && d->brightness >= 0;
	case S_NIGHT: return ds.night != NIGHT_NONE;
	case S_TEXT: return ds.textpx > 0;
	case S_SCALE: return d ? scales(d, sc) : 0;
	case S_RESOLUTION: return d && !(ds.onescale && d->scale > 0) ? resolutions(d, sz) : 0;
	case S_REFRESH: return d ? refreshes(d, rf) : 0;
	case S_MIRROR: return mirroravailable() ? 2 : 0;
	case S_LAYOUT: return layoutmovable();
	}
	return 0;
}

static int
visible(int s)
{
	return counts(s) > 0;
}

static void redraw(void);

static int
isslider(int s)
{
	return s == S_BRIGHTNESS || s == S_TEXT;
}

static int
firstindex(int s)
{
	Disp *d = current(), *seg[MAXDISP];
	int i, n;

	if (isslider(s))
		return -1;
	if (s == S_DISPLAYS)
		for (i = 0, n = segments(seg); i < n; i++)
			if (seg[i] == d)
				return i;
	if (s == S_MIRROR)
		return mirrorenabled() ? 0 : 1;
	return 0;
}

static void
clampcursor(void)
{
	int s;

	if (section < 0 || !visible(section)) {
		for (s = 0; s < S_COUNT && !visible(s); s++)
			;
		section = s < S_COUNT ? s : -1;
		selected = firstindex(section);
		return;
	}
	if (isslider(section))
		selected = -1;
	else if (selected < 0 || selected >= counts(section))
		selected = 0;
}

static int
hascursor(int s, int i)
{
	return cursoron && section == s && selected == i && !*rotname;
}

static void
pointat(int s, int i)
{
	cursoron = 1;
	section = s, selected = i;
}

/* ---------------------------------------------------------------- actions */

static gboolean
brightnow(gpointer data)
{
	Disp *d = current();

	brightid = 0;
	if (d && brightwant >= 0)
		backend->setbrightness(d->name, brightwant);
	brightwant = -1;
	return G_SOURCE_REMOVE;
}

/* the slider moves at once; the backlight follows ms later, so a drag or a
 * held key sets it once it rests */
static void
setbright(int percent, int ms)
{
	Disp *d = current();

	if (!d || d->brightness < 0)
		return;
	percent = percent < 1 ? 1 : percent > 100 ? 100 : percent;
	d->brightness = percent;
	brightwant = percent;
	if (brightid)
		g_source_remove(brightid);
	brightid = g_timeout_add(ms, brightnow, NULL);
}

static int
nighton(void)
{
	return nightwant >= 0 ? nightwant : ds.night > NIGHT_OFF;
}

static gboolean
nightover(gpointer data)
{
	nightid = 0;
	nightwant = -1;
	redraw();
	return G_SOURCE_REMOVE;
}

/* the switch moves at once, and back if the night light doesn't follow */
static void
switchnight(int on)
{
	if (on == nighton())
		return;
	nightwant = on;
	if (nightid)
		g_source_remove(nightid);
	nightid = g_timeout_add(nightms, nightover, NULL);
	backend->setnight(on);
}

static int
textindex(void)
{
	int i, best = 0;

	if (textpreview >= 0)
		return textpreview;
	for (i = 0; i < (int)LENGTH(textstops); i++)
		if (abs(textstops[i] - ds.textpx) < abs(textstops[best] - ds.textpx))
			best = i;
	return best;
}

static void
settext(int index)
{
	index = index < 0 ? 0 : index >= (int)LENGTH(textstops) ? (int)LENGTH(textstops) - 1 : index;
	if (textstops[index] == ds.textpx && textpreview < 0)
		return;
	textpreview = index;
	busy = 1;
	backend->settextsize(textstops[index]);
}

static void
setresolution(int i)
{
	Disp *d = current();
	Size sz[MAXOPTS];
	unsigned long m;

	if (!d || i < 0 || i >= resolutions(d, sz) || (sz[i].w == d->w && sz[i].h == d->h))
		return;
	if ((m = modefor(d, sz[i].w, sz[i].h, 0))) {
		busy = 1;
		backend->setmode(d->name, m);
	}
}

static void
setscale(int i)
{
	Disp *d = current();
	double sc[MAXOPTS];

	if (!d || !backend->setscale || i < 0 || i >= scales(d, sc) || fabs(sc[i] - d->scale) < 0.005)
		return;
	busy = 1;
	backend->setscale(d->name, sc[i]);
}

static void
setrefresh(int i)
{
	Disp *d = current();
	Refresh rf[MAXOPTS];
	unsigned long m;

	if (!d || i < 0 || i >= refreshes(d, rf) || (int)round(d->rate) == rf[i].whole)
		return;
	if ((m = modefor(d, d->w, d->h, rf[i].rate))) {
		busy = 1;
		backend->setmode(d->name, m);
	}
}

static void
setmirror(int on)
{
	if (on == mirrorenabled())
		return;
	pendingmirror = on;
	busy = 1;
	backend->setmirror(on);
}

static void
applylayout(Rect *rects, int n)
{
	Rect now[MAXDISP];
	int m = layoutrects(now), i, minx = 1 << 30, miny = 1 << 30;

	for (i = 0; i < m; i++)
		minx = now[i].x < minx ? now[i].x : minx, miny = now[i].y < miny ? now[i].y : miny;
	for (i = 0; i < m; i++)
		now[i].x -= minx, now[i].y -= miny;
	if (m == n && sameplaces(rects, now, n))
		return;
	memcpy(pendingrects, rects, n * sizeof *rects);
	npending = n;
	busy = 1;
	backend->setlayout(rects, n);
}

static void
placeshown(char side)
{
	Disp *d = current();
	Rect r[MAXDISP];
	int n;

	if (!d || !layoutmovable() || busy)
		return;
	n = layoutrects(r);
	if (placedisplay(r, n, d->name, side))
		applylayout(r, n);
}

static void
openrotate(const char *name, double x, double y)
{
	int i;

	snprintf(rotname, sizeof rotname, "%s", name);
	rotx = x, roty = y;
	rotidx = 0;
	for (i = 0; i < ds.n; i++)
		if (!strcmp(ds.d[i].name, name))
			rotidx = ds.d[i].rotation;
}

static void
applyrotate(void)
{
	busy = 1;
	backend->setrotation(rotname, rotidx);
	*rotname = '\0';
}

static void
activate(void)
{
	Disp *seg[MAXDISP];

	switch (section) {
	case S_DISPLAYS:
		if (selected >= 0 && selected < segments(seg))
			snprintf(selname, sizeof selname, "%s", seg[selected]->name);
		break;
	case S_NIGHT: switchnight(!nighton()); break;
	case S_SCALE: setscale(selected); break;
	case S_RESOLUTION: setresolution(selected); break;
	case S_REFRESH: setrefresh(selected); break;
	case S_MIRROR: setmirror(selected == 0); break;
	}
}

static void
movecursor(int delta)
{
	int s = section;

	do
		s += delta;
	while (s >= 0 && s < S_COUNT && !visible(s));
	if (s < 0 || s >= S_COUNT)
		return;
	section = s;
	selected = firstindex(s);
}

static void
movecursorh(int delta)
{
	Disp *seg[MAXDISP];
	int n;

	switch (section) {
	case S_BRIGHTNESS:
		if (current())
			setbright(current()->brightness + delta * 5, 60);
		break;
	case S_NIGHT:
		switchnight(delta > 0);
		break;
	case S_TEXT:
		settext(textindex() + delta);
		break;
	case S_DISPLAYS:
		n = segments(seg);
		selected = selected + delta < 0 ? 0 : selected + delta >= n ? n - 1 : selected + delta;
		snprintf(selname, sizeof selname, "%s", seg[selected]->name);
		break;
	case S_SCALE: case S_RESOLUTION: case S_REFRESH: case S_MIRROR:
		n = counts(section);
		selected = selected + delta < 0 ? 0 : selected + delta >= n ? n - 1 : selected + delta;
		break;
	}
}

/* ----------------------------------------------------------------- layout */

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

static void
addhit(DvRect r, int kind, int index, const char *tip)
{
	if (nhits < (int)LENGTH(hits)) {
		hits[nhits] = (Hit){ r, kind, index, "" };
		if (tip)
			snprintf(hits[nhits].tip, sizeof hits[nhits].tip, "%s", tip);
		nhits++;
	}
}

static const char *
glyphof(const Disp *d)
{
	return d && d->builtin ? GL_LAPTOP : GL_MONITOR;
}

/* The hero: the display's glyph, its name and specs, the picker. */
static double
hero(cairo_t *cr, double y, int draw)
{
	Disp *d = current(), *seg[MAXDISP];
	int n = segments(seg), i;
	char title[96] = "Display", specs[96] = "";
	double gw = 0, gh = dv_textheight(cr, font, DV_HEADING), h, x;

	if (d) {
		displaytitle(d, title, sizeof title);
		displayspecs(d, specs, sizeof specs);
	}
	for (i = 0; n > 1 && i < n; i++)
		gw += (i ? 14 : 0) + dv_textwidth(cr, font, glyphof(seg[i]), DV_HEADING, PANGO_WEIGHT_NORMAL);
	h = dv_hero(cr, &theme, font, ox, y, cw, glyphof(d), theme.fg, 1, title, specs, NULL, 1, gw, n > 1 ? gh : 0,
	            draw);
	if (!draw || n < 2)
		return h;
	x = ox + cw - gw;
	for (i = 0; i < n; i++) {
		double w = dv_textwidth(cr, font, glyphof(seg[i]), DV_HEADING, PANGO_WEIGHT_NORMAL);
		DvRect r = { x, y + (h - gh) / 2, w, gh };
		char tip[160], t[96];
		int hot = dv_in(r, px, py) || hascursor(S_DISPLAYS, i);

		if (seg[i] == d)
			dv_rgba(cr, theme.accent, 1);
		else if (hot)
			dv_rgba(cr, theme.fg, 1);
		else
			dv_darker(cr, theme.fg, 1.55, 1);
		dv_label(cr, font, glyphof(seg[i]), DV_HEADING, PANGO_WEIGHT_NORMAL, x, r.y, 0, DV_LEFT);
		displaytitle(seg[i], t, sizeof t);
		snprintf(tip, sizeof tip, "%s · %s", t, seg[i]->name);
		addhit(r, H_PICK, i, tip);
		x += w + 14;
	}
	return h;
}

/* A section's header, with its value on the right. */
static double
sectionhead(cairo_t *cr, double y, const char *title, const char *value, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), lh = dv_textheight(cr, font, DV_CAPTION);
	double h = fmax(headh, lh);

	if (draw) {
		dv_header(cr, &theme, font, title, ox, y + (h - headh) / 2);
		if (value && *value) {
			dv_darker(cr, theme.fg, 1.4, 1);
			dv_label(cr, font, value, DV_CAPTION, PANGO_WEIGHT_BOLD, ox + cw - 6, y + (h - lh) / 2, 0, DV_RIGHT);
		}
	}
	return h;
}

/* A slider in its row, as the audio panel's. */
static double
sliderrow(cairo_t *cr, double y, const char *title, const char *value, int s, int kind, double progress, int ticks,
          DvRect *row, int draw)
{
	double h = sectionhead(cr, y, title, value, draw) + 6, rowh = DV_SLIDERH + DV_GAP;

	if (draw) {
		DvRect r = { ox, y + h, cw, rowh }, sl = { ox + 6, y + h + DV_GAP / 2, cw - 12, DV_SLIDERH };
		int hot = dragging == (kind == H_BRIGHT ? D_BRIGHT : D_TEXT) || dv_in(sl, px, py);

		dv_surface(cr, r, theme.fg, hascursor(s, -1) ? DV_HOT : 0);
		dv_sliderticks(cr, &theme, sl, progress, hot, ticks);
		addhit(r, kind, -1, NULL);
		*row = sl;
	}
	return h + rowh;
}

static double
brightness(cairo_t *cr, double y, int draw)
{
	Disp *d = current();
	char v[16];

	snprintf(v, sizeof v, "%d%%", d ? d->brightness : 0);
	return sliderrow(cr, y, "BRIGHTNESS", v, S_BRIGHTNESS, H_BRIGHT, d ? (d->brightness - 1) / 99.0 : 0, 0,
	                 &brightrow, draw);
}

/* The night light: what it's doing, and its switch. The whole row is clicked. */
static double
night(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), lh = dv_textheight(cr, font, DV_CAPTION);
	double sw, sh, h, trackh = round(DV_CAPTION * 1.2);
	int on = nighton();
	const char *state = !on ? "Off" : ds.night == NIGHT_WARM ? "Warm now"
	                  : ds.night == NIGHT_DAY ? "On, warms at sunset" : "On";

	dv_switchsize(trackh, 3, &sw, &sh);
	h = fmax(fmax(headh, lh), sh) + DV_GAP;
	if (draw) {
		DvRect r = { ox - 8, y, cw + 10, h }; /* 8 past the title and the switch */

		dv_surface(cr, r, theme.fg, dv_in(r, px, py) || hascursor(S_NIGHT, 0) ? DV_HOT : 0);
		dv_header(cr, &theme, font, "NIGHT LIGHT", ox, y + (h - headh) / 2);
		dv_darker(cr, theme.fg, 1.4, 1);
		dv_label(cr, font, state, DV_CAPTION, PANGO_WEIGHT_BOLD, ox + cw - 6 - sw - 6, y + (h - lh) / 2, 0, DV_RIGHT);
		dv_switch(cr, &theme, ox + cw - 6 - sw + 3, y + (h - sh) / 2, trackh, 3, on, 0);
		addhit(r, H_NIGHT, 0, NULL);
	}
	return h;
}

static double
textsize(cairo_t *cr, double y, int draw)
{
	int n = LENGTH(textstops), i = dragtext >= 0 ? (int)round(dragtext) : textindex();
	char v[16];

	snprintf(v, sizeof v, "%dpx", textstops[i]);
	return sliderrow(cr, y, "TEXT SIZE", v, S_TEXT, H_TEXT, dragtext >= 0 ? dragtext / (n - 1) : (double)i / (n - 1),
	                 n, &textrow, draw);
}

/* A row of pills, as wide as the panel between them. */
static double
pills(cairo_t *cr, double y, const char *title, const char *value, int s, int kind, char labels[][16], int n,
      int active, int draw)
{
	double h = sectionhead(cr, y, title, value, draw) + 6 + 4, ph = dv_buttonheight(cr, font, DV_CAPTION, 4);
	double w = (cw - DV_SM * (n - 1)) / n;
	int i;

	for (i = 0; draw && i < n; i++) {
		DvRect r = { ox + i * (w + DV_SM), y + h, w, ph };
		int st = DV_BORDERED | (i == active ? DV_ACTIVE : 0) | (dv_in(r, px, py) || hascursor(s, i) ? DV_HOT : 0);

		dv_button(cr, &theme, font, r, labels[i], DV_CAPTION, st);
		addhit(r, kind, i, NULL);
	}
	return h + ph + 4;
}

/* A display's scale, and the room it leaves: "1.5×", "looks like 1920×1200". */
static double
scaling(cairo_t *cr, double y, int draw)
{
	Disp *d = current();
	double sc[MAXOPTS];
	char labels[MAXOPTS][16], v[48];
	int n = scales(d, sc), i, active = -1;
	Size sz = lookslike(d);

	for (i = 0; i < n; i++) {
		snprintf(labels[i], sizeof labels[i], "%.3g×", sc[i]);
		if (fabs(sc[i] - d->scale) < 0.005)
			active = i;
	}
	snprintf(v, sizeof v, "looks like %d×%d", sz.w, sz.h);
	return pills(cr, y, "SCALE", v, S_SCALE, H_SCALE, labels, n, active, draw);
}

static double
resolution(cairo_t *cr, double y, int draw)
{
	Disp *d = current();
	Size sz[MAXOPTS];
	char labels[MAXOPTS][16], v[32];
	int n = resolutions(d, sz), i, active = -1;

	for (i = 0; i < n; i++) {
		resolutionlabel(sz[i].w, sz[i].h, labels[i], sizeof labels[i]);
		if (sz[i].w == d->w && sz[i].h == d->h)
			active = i;
	}
	snprintf(v, sizeof v, "%d×%d", d->w, d->h);
	return pills(cr, y, "RESOLUTION", v, S_RESOLUTION, H_RES, labels, n, active, draw);
}

static double
refresh(cairo_t *cr, double y, int draw)
{
	Disp *d = current();
	Refresh rf[MAXOPTS];
	char labels[MAXOPTS][16], v[32];
	int n = refreshes(d, rf), i, active = -1;

	for (i = 0; i < n; i++) {
		snprintf(labels[i], sizeof labels[i], "%d", rf[i].whole);
		if ((int)round(d->rate) == rf[i].whole)
			active = i;
	}
	snprintf(v, sizeof v, "%d Hz", (int)round(d->rate));
	return pills(cr, y, "REFRESH RATE", v, S_REFRESH, H_REFRESH, labels, n, active, draw);
}

/* LayoutMap: the displays to scale, the one shown in the accent, copies
 * stacked behind what they mirror. */
static double
map(cairo_t *cr, double y, double w, int draw)
{
	Rect r[MAXDISP];
	const char *mirrors[MAXDISP];
	int n = shownrects(r), i, depth = 0, movable = n > 1;
	double bx = 1e9, by = 1e9, right = -1e9, bottom = -1e9, bw, bh, ratio, h, offx, offy, step = 6;
	Disp *d = current();

	for (i = 0; i < n; i++) {
		int m = mirrorsof(r[i].name, mirrors);

		depth = m > depth ? m : depth;
		bx = fmin(bx, r[i].x), by = fmin(by, r[i].y);
		right = fmax(right, r[i].x + r[i].w), bottom = fmax(bottom, r[i].y + r[i].h);
	}
	bw = n ? fmax(1, right - bx) : 1, bh = n ? fmax(1, bottom - by) : 1;
	ratio = fmin(w * 0.8 / bw, 100 / bh);
	h = bh * ratio + depth * step;
	if (!draw)
		return h;
	offx = ox + 6 + (w - bw * ratio - depth * step) / 2;
	offy = y + (h - bh * ratio + depth * step) / 2;
	mapox = offx, mapoy = offy, mapratio = ratio, mapbx = bx, mapby = by;
	memcpy(maprects, r, n * sizeof *r);
	nmaprects = n;
	/* the one dragged last, so it's on top */
	for (int pass = 0; pass < 2; pass++)
		for (i = 0; i < n; i++) {
			int cur = movable && d && !strcmp(d->name, r[i].name), m = mirrorsof(r[i].name, mirrors), j;
			int isdrag = dragging == D_MAP && dragrect == i;
			DvRect b = { offx + (r[i].x - bx) * ratio + (isdrag ? dragdx : 0),
			             offy + (r[i].y - by) * ratio + (isdrag ? dragdy : 0), fmax(4, r[i].w * ratio - 2),
			             fmax(4, r[i].h * ratio - 2) };
			char label[160];
			double lh = dv_textheight(cr, font, DV_CAPTION);

			if (isdrag != pass)
				continue;
			for (j = m - 1; j >= 0; j--) {
				DvRect s = { b.x + (j + 1) * step, b.y - (j + 1) * step, b.w, b.h };

				dv_roundrect(cr, s.x, s.y, s.w, s.h, 3);
				dv_rgba(cr, theme.bg, 1);
				cairo_fill(cr);
				dv_roundrect(cr, s.x + 0.5, s.y + 0.5, s.w - 1, s.h - 1, 3);
				dv_rgba(cr, theme.fg, DV_FILLHOT);
				cairo_fill_preserve(cr);
				dv_darker(cr, theme.fg, 1.6, 1);
				cairo_set_line_width(cr, 1);
				cairo_stroke(cr);
			}
			dv_roundrect(cr, b.x, b.y, b.w, b.h, 3);
			dv_rgba(cr, theme.bg, 1);
			cairo_fill(cr);
			{
				double lw = cur && cursoron && section == S_LAYOUT && !*rotname ? 2 : 1;

				dv_roundrect(cr, b.x + lw / 2, b.y + lw / 2, b.w - lw, b.h - lw, 3);
				dv_rgba(cr, theme.fg, cur ? DV_FILLCHOSEN : DV_FILLHOT);
				cairo_fill_preserve(cr);
				if (cur)
					dv_rgba(cr, theme.accent, 1);
				else
					dv_darker(cr, theme.fg, 1.6, 1);
				cairo_set_line_width(cr, lw);
				cairo_stroke(cr);
			}
			g_strlcpy(label, r[i].name, sizeof label);
			for (j = 0; j < m; j++)
				g_strlcat(label, " + ", sizeof label), g_strlcat(label, mirrors[j], sizeof label);
			dv_rgba(cr, theme.fg, 1);
			dv_label(cr, font, label, DV_CAPTION, cur ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, b.x + b.w / 2,
			         b.y + (b.h - lh) / 2, b.w - 4, DV_CENTER);
			addhit(b, H_MAPRECT, i, NULL);
		}
	return h;
}

static double
layoutsection(cairo_t *cr, double y, int draw)
{
	double y0 = y, h = sectionhead(cr, y, "LAYOUT", NULL, draw), mh, lh = dv_textheight(cr, font, DV_CAPTION);
	int movable = layoutmovable(), shown;
	const char *hint = movable ? "ctrl+arrows or drag to arrange · r to rotate" : "r or right-click to rotate";

	/* Mirror and Extend, on the header's line */
	if (draw && mirroravailable()) {
		static const char *modes[] = { "Mirror", "Extend" };
		double x = ox + cw - 6;
		int i;

		for (i = 1; i >= 0; i--) {
			int cur = mirrorenabled() == (i == 0), picked = hascursor(S_MIRROR, i), hot, wt;
			double w;
			DvRect r;

			wt = PANGO_WEIGHT_BOLD;
			w = dv_textwidth(cr, font, modes[i], DV_CAPTION, wt);
			r = (DvRect){ x - w, y + (h - lh) / 2, w, lh };
			hot = dv_in(r, px, py) || picked;
			wt = cur || hot ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL;
			if (cur)
				dv_rgba(cr, theme.accent, 1);
			else if (hot)
				dv_rgba(cr, theme.fg, 1);
			else
				dv_darker(cr, theme.fg, 1.55, 1);
			dv_label(cr, font, modes[i], DV_CAPTION, wt, x, r.y, 0, DV_RIGHT);
			if (cur && picked) {
				cairo_rectangle(cr, r.x, r.y + lh - 1, w, 1);
				cairo_fill(cr);
			}
			addhit(r, H_MIRROR, i, NULL);
			x -= w + 14;
		}
	}
	y += h + 6;
	mh = map(cr, y + 4, cw - 12, 0);
	if (draw) {
		mapbox = (DvRect){ ox, y, cw, mh + 8 };
		addhit(mapbox, H_MAP, -1, NULL);
		map(cr, y + 4, cw - 12, 1);
	}
	y += mh + 8 + 6;
	shown = dv_in(mapbox, px, py) || (cursoron && (section == S_LAYOUT || (!movable && section == S_MIRROR)));
	if (draw && shown) {
		dv_darker(cr, theme.fg, 1.55, 1);
		dv_label(cr, font, hint, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + cw / 2, y, cw, DV_CENTER);
	}
	return y + lh - y0;
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy, h;
	int first = 1;

#define NEXT(x) do { if (!first) y += 14; first = 0; h = (x); y += h; } while (0)
#define SEP() NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1))
	if (draw) {
		nhits = 0;
		brightrow = textrow = mapbox = (DvRect){ 0 };
		nmaprects = 0;
	}
	NEXT(hero(cr, y, draw));
	if (visible(S_BRIGHTNESS)) {
		SEP();
		NEXT(brightness(cr, y, draw));
	}
	if (visible(S_NIGHT)) {
		SEP();
		NEXT(night(cr, y, draw));
	}
	if (visible(S_TEXT)) {
		SEP();
		NEXT(textsize(cr, y, draw));
	}
	if (visible(S_SCALE)) {
		SEP();
		NEXT(scaling(cr, y, draw));
	}
	if (visible(S_RESOLUTION)) {
		SEP();
		NEXT(resolution(cr, y, draw));
	}
	if (visible(S_REFRESH)) {
		SEP();
		NEXT(refresh(cr, y, draw));
	}
	if (layoutmovable() || mirroravailable()) {
		SEP();
		NEXT(layoutsection(cr, y, draw));
	}
#undef SEP
#undef NEXT
	return y - oy;
}

/* ------------------------------------------------------------------ drawing */

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	h = h > maxheight ? maxheight : h;
	if (h != winh) {
		winh = h;
		if (!wl) {
			XResizeWindow(dpy, win, dv_pixels(width, xk), dv_pixels(winh, xk));
			dv_xresize(surface, width, winh);
		}
	}
}

/* The rotate menu: four turns, the current one checked. */
static void
rotatemenu(cairo_t *cr)
{
	static const char *turns[] = { "Normal", "90°", "180°", "270°" };
	double rowh = 28, w = 140, h = 4 * rowh + 2 * DV_SM, x, y, lh = dv_textheight(cr, font, DV_BODY);
	int i, rot = 0;

	if (!*rotname)
		return;
	for (i = 0; i < ds.n; i++)
		if (!strcmp(ds.d[i].name, rotname))
			rot = ds.d[i].rotation;
	x = fmax(DV_POPUPBORDER, fmin(rotx, width - w - DV_POPUPBORDER));
	y = fmax(DV_POPUPBORDER, fmin(roty, winh - h - DV_POPUPBORDER));
	addhit((DvRect){ 0, 0, width, winh }, H_MENU, -1, NULL);
	dv_roundrect(cr, x, y, w, h, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, x + 0.5, y + 0.5, w - 1, h - 1, DV_RADIUS);
	dv_rgba(cr, theme.fg, DV_LINEIDLE);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	for (i = 0; i < 4; i++) {
		DvRect r = { x + DV_SM, y + DV_SM + i * rowh, w - 2 * DV_SM, rowh };

		if (i == rotidx)
			dv_box(cr, r, DV_RADIUS - DV_SM, theme.fg, DV_FILLHOT, 0);
		if (i == rotidx)
			dv_rgba(cr, theme.accent, 1);
		else
			dv_rgba(cr, theme.fg, 1);
		dv_label(cr, font, turns[i], DV_BODY, PANGO_WEIGHT_NORMAL, r.x + DV_PADX, r.y + (rowh - lh) / 2, 0, DV_LEFT);
		if (i == rot)
			dv_label(cr, font, GL_CHECK, DV_BODY, PANGO_WEIGHT_NORMAL, r.x + r.w - DV_PADX, r.y + (rowh - lh) / 2, 0,
			         DV_RIGHT);
		addhit(r, H_ROT, i, NULL);
	}
}

static void
tooltip(cairo_t *cr)
{
	Hit *h;
	double y;

	if (tiphit < 0 || tiphit >= nhits || !*hits[tiphit].tip || tipid || !dv_in(hits[tiphit].r, px, py) || dragging)
		return;
	h = &hits[tiphit];
	y = h->r.y + h->r.h + 4;
	dv_tooltip(cr, &theme, font, h->tip, h->r.x + h->r.w / 2, y, 4, width - 4);
}

static gboolean redrawnow(gpointer data);

static void
draw(void)
{
	cairo_t *cr;

	resize();
	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, width, winh))) {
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
	dv_roundrect(cr, 0, 0, width, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, 1, 1, width - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);
	layout(cr, 1);
	rotatemenu(cr);
	tooltip(cr);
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

static void
redraw(void)
{
	if (!redrawid)
		redrawid = g_idle_add(redrawnow, NULL);
}

void
dschanged(void)
{
	if (nightwant >= 0 && nightwant == (ds.night > NIGHT_OFF)) {
		nightwant = -1;
		g_source_remove(nightid);
		nightid = 0;
	}
	clampcursor();
	redraw();
}

void
dsdone(const char *error)
{
	if (error)
		fprintf(stderr, "sxn-display: %s\n", error);
	busy = 0;
	npending = 0;
	pendingmirror = -1;
	if (textpreview >= 0 && textstops[textpreview] == ds.textpx)
		textpreview = -1;
	else if (error)
		textpreview = -1;
	dschanged();
}

/* ------------------------------------------------------------- the panel */

static void
quit(void)
{
	if (brightid) {
		g_source_remove(brightid);
		brightnow(NULL);
	}
	if (wl) {
		/* the roundtrip also lets a change just asked for end, so it's kept */
		dv_wdestroy(wsurf);
		wsurf = NULL;
		dv_wroundtrip(wl);
		exit(0);
	}
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XFlush(dpy);
	/* a brightness or text size just asked for finishes on its own */
	exit(0);
}

static void
keyact(KeySym sym, int ctrl)
{
	int dx = 0, dy = 0;
	Disp *d = current();

	if (*rotname) {
		switch (sym) {
		case XK_Escape: *rotname = '\0'; break;
		case XK_Down: case XK_j: rotidx = rotidx < 3 ? rotidx + 1 : 3; break;
		case XK_Up: case XK_k: rotidx = rotidx > 0 ? rotidx - 1 : 0; break;
		case XK_Return: case XK_KP_Enter: case XK_space: applyrotate(); break;
		}
		redraw();
		return;
	}
	switch (sym) {
	case XK_Escape: quit(); return;
	case XK_Down: case XK_j: dy = 1; break;
	case XK_Up: case XK_k: dy = -1; break;
	case XK_Right: case XK_l: dx = 1; break;
	case XK_Left: case XK_h: dx = -1; break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (cursoron)
			activate();
		break;
	case XK_r: case XK_R:
		if (d) {
			if (mapbox.h > 0)
				openrotate(d->name, mapbox.x + mapbox.w / 2 - 70, mapbox.y + mapbox.h / 2 - 60);
			else
				openrotate(d->name, width / 2.0 - 70, 60);
		}
		break;
	case XF86XK_MonBrightnessUp:
		setbright(d ? d->brightness + 5 : 0, 60);
		break;
	case XF86XK_MonBrightnessDown:
		setbright(d ? d->brightness - 5 : 0, 60);
		break;
	}
	if (ctrl && (dx || dy)) {
		if (cursoron && section == S_LAYOUT)
			placeshown(dx < 0 ? 'l' : dx > 0 ? 'r' : dy < 0 ? 'a' : 'b');
	} else if (dx || dy) {
		/* the first move only shows the cursor */
		if (!cursoron)
			cursoron = 1;
		else if (dy)
			movecursor(dy);
		else
			movecursorh(dx);
	}
	redraw();
}

static void
keypress(XKeyEvent *e)
{
	KeySym sym = XLookupKeysym(e, 0);

	if (!((sym == XF86XK_MonBrightnessUp || sym == XF86XK_MonBrightnessDown)
	      && !(e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask)))
	    && dv_xlevelkey(e))
		return;
	keyact(sym, e->state & ControlMask);
}

static gboolean
showtip(gpointer data)
{
	tipid = 0;
	redraw();
	return G_SOURCE_REMOVE;
}

static int
hitat(double x, double y)
{
	int i;

	for (i = nhits - 1; i >= 0; i--)
		if (dv_in(hits[i].r, x, y))
			return i;
	return -1;
}

static void
setcursor(int i)
{
	int c = DV_WCURSORDEFAULT;

	if (dragging == D_MAP)
		c = DV_WCURSORMOVE;
	else if (i >= 0 && hits[i].kind == H_MAPRECT && layoutmovable() && !npending)
		c = DV_WCURSORHAND;
	else if (i >= 0 && hits[i].kind != H_MAP && hits[i].kind != H_MENU)
		c = DV_WCURSORHAND;
	if (wl)
		dv_wcursor(wsurf, c);
	else
		XDefineCursor(dpy, win, c == DV_WCURSORMOVE ? grabbing : c == DV_WCURSORHAND ? hand : arrow);
}

static void
motion(double x, double y)
{
	int i;

	px = x, py = y;
	if (dragging == D_BRIGHT) {
		setbright((int)round(1 + 99 * dv_sliderat(brightrow, x)), brightnessms);
	} else if (dragging == D_TEXT) {
		dragtext = dv_sliderat(textrow, x) * (LENGTH(textstops) - 1);
	} else if (dragging == D_MAP) {
		dragdx = x - pressx, dragdy = y - pressy;
	}
	i = hitat(x, y);
	if (i != tiphit) {
		tiphit = i;
		if (tipid)
			g_source_remove(tipid);
		tipid = i >= 0 && *hits[i].tip ? g_timeout_add(tooltipms, showtip, NULL) : 0;
	}
	/* the pointer moves the cursor */
	if (i >= 0 && !dragging && !*rotname) {
		switch (hits[i].kind) {
		case H_PICK: pointat(S_DISPLAYS, hits[i].index); break;
		case H_BRIGHT: pointat(S_BRIGHTNESS, -1); break;
		case H_NIGHT: pointat(S_NIGHT, 0); break;
		case H_TEXT: pointat(S_TEXT, -1); break;
		case H_SCALE: pointat(S_SCALE, hits[i].index); break;
		case H_RES: pointat(S_RESOLUTION, hits[i].index); break;
		case H_REFRESH: pointat(S_REFRESH, hits[i].index); break;
		case H_MIRROR: pointat(S_MIRROR, hits[i].index); break;
		case H_MAPRECT: case H_MAP:
			if (layoutmovable())
				pointat(S_LAYOUT, 0);
			break;
		}
	}
	if (i >= 0 && hits[i].kind == H_ROT)
		rotidx = hits[i].index;
	setcursor(i);
	redraw();
}

static void
press(int x, int y, int button)
{
	int i;
	Disp *seg[MAXDISP];

	if (x < 0 || y < 0 || x >= width || y >= winh) {
		quit();
		return;
	}
	i = hitat(x, y);
	if (*rotname) {
		if (i >= 0 && hits[i].kind == H_ROT && button == Button1) {
			rotidx = hits[i].index;
			applyrotate();
		} else {
			*rotname = '\0';
		}
		redraw();
		return;
	}
	if (i < 0)
		return;
	if (button == Button4 || button == Button5) {
		int delta = button == Button4 ? 1 : -1;

		if (hits[i].kind == H_BRIGHT && current())
			setbright(current()->brightness + delta * 5, brightnessms);
		else if (hits[i].kind == H_TEXT)
			settext(textindex() + delta);
		redraw();
		return;
	}
	switch (hits[i].kind) {
	case H_PICK:
		if (button == Button1 && hits[i].index < segments(seg))
			snprintf(selname, sizeof selname, "%s", seg[hits[i].index]->name);
		break;
	case H_BRIGHT:
		if (button == Button1) {
			dragging = D_BRIGHT;
			setbright((int)round(1 + 99 * dv_sliderat(brightrow, x)), brightnessms);
		}
		break;
	case H_TEXT:
		if (button == Button1) {
			dragging = D_TEXT;
			dragtext = dv_sliderat(textrow, x) * (LENGTH(textstops) - 1);
		}
		break;
	case H_NIGHT: if (button == Button1) switchnight(!nighton()); break;
	case H_SCALE: if (button == Button1) setscale(hits[i].index); break;
	case H_RES: if (button == Button1) setresolution(hits[i].index); break;
	case H_REFRESH: if (button == Button1) setrefresh(hits[i].index); break;
	case H_MIRROR: if (button == Button1) setmirror(hits[i].index == 0); break;
	case H_MAPRECT:
		if (button == Button3) {
			openrotate(maprects[hits[i].index].name, x, y);
		} else if (button == Button1) {
			dragging = D_MAP;
			dragrect = hits[i].index;
			pressx = x, pressy = y;
			dragdx = dragdy = 0;
		}
		break;
	}
	redraw();
}

static void
release(int x, int y)
{
	if (dragging == D_TEXT) {
		settext((int)round(dragtext));
		dragtext = -1;
	} else if (dragging == D_MAP && dragrect >= 0 && dragrect < nmaprects) {
		Rect r[MAXDISP];
		const char *name = maprects[dragrect].name;
		int n;

		if (fabs(dragdx) + fabs(dragdy) > 3 && layoutmovable() && !busy) {
			double tox = mapbx + ((mapox + (maprects[dragrect].x - mapbx) * mapratio + dragdx) - mapox) / mapratio;
			double toy = mapby + ((mapoy + (maprects[dragrect].y - mapby) * mapratio + dragdy) - mapoy) / mapratio;

			n = layoutrects(r);
			if (dropdisplay(r, n, name, tox, toy, 8 / mapratio))
				applylayout(r, n);
		} else {
			snprintf(selname, sizeof selname, "%s", name);
		}
	}
	dragging = D_NONE;
	dragrect = -1;
	dragdx = dragdy = 0;
	setcursor(hitat(x, y));
	redraw();
}

/* On X: under the bar's button, inside the monitor's edges. */
static void
xplace(int rescaled)
{
	int mx, my, mw, mh;

	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	if (rescaled)   /* the button is as far from the right as it was */
		anchor = mx + mw - fromright;
	fromright = mx + mw - anchor;
	winx = anchor - width / 2;
	if (winx > mx + mw - width - edge)
		winx = mx + mw - width - edge;
	if (winx < mx + edge)
		winx = mx + edge;
	winy = my + barheight + bargap;
}

/* The session's scale changed, from here most likely: the panel too. */
static void
rescale(void)
{
	double k = dv_xscale(dpy);

	if (k == xk)
		return;
	xk = k;
	dv_iconscale(xk);
	cairo_surface_set_device_scale(surface, xk, xk);
	xplace(1);
	dv_xplace(dpy, win, winx, winy, width, winh, xk);
	dv_xresize(surface, width, winh);
	px = py = -1;
	redraw();
}

static void
xevent(XEvent *ev, void *data)
{
	if (ev->type == PropertyNotify && ev->xproperty.window == root && ev->xproperty.atom == scaleatom)
		rescale();
	dv_xunits(ev, xk);
	backend->event(ev);
	if (ev->xany.window != win && ev->type != KeyPress && ev->type != ButtonPress && ev->type != ButtonRelease &&
	    ev->type != MotionNotify)
		return;
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			redraw();
		break;
	case KeyPress:
		keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button);
		break;
	case ButtonRelease:
		release(ev->xbutton.x, ev->xbutton.y);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		if (!dragging) {
			px = py = -1;
			redraw();
		}
		break;
	}
}

/* --list: what the panel would show, one display a paragraph */
static int
list(void)
{
	int i, j, n;

	for (i = 0; i < ds.n; i++) {
		Disp *d = &ds.d[i];
		Size sz[MAXOPTS];
		Refresh rf[MAXOPTS];
		double sc[MAXOPTS];
		char title[96], specs[96], label[16];

		displaytitle(d, title, sizeof title);
		displayspecs(d, specs, sizeof specs);
		printf("%s%s\t%s\t%s\n", i ? "\n" : "", d->name, title, d->enabled ? specs : "off");
		if (d->enabled)
			printf("  at %d,%d, turned %d°%s%s%s\n", d->x, d->y, d->rotation * 90, d->primary ? ", primary" : "",
			       *d->mirrorof ? ", mirroring " : "", d->mirrorof);
		if (d->brightness >= 0)
			printf("  brightness %d%%\n", d->brightness);
		if (d->enabled && d->scale > 0) {
			Size u = lookslike(d);

			printf("  scale %.4g, looks like %dx%d; of", d->scale, u.w, u.h);
			if (!(n = scales(d, sc)))
				printf(" no others");
			for (j = 0; j < n; j++)
				printf(" %.4g", sc[j]);
			printf("\n");
		}
		if (!(ds.onescale && d->scale > 0) && (n = resolutions(d, sz))) {
			printf("  resolutions");
			for (j = 0; j < n; j++) {
				resolutionlabel(sz[j].w, sz[j].h, label, sizeof label);
				printf(" %s (%dx%d)", label, sz[j].w, sz[j].h);
			}
			printf("\n");
		}
		if ((n = refreshes(d, rf))) {
			printf("  refresh rates");
			for (j = 0; j < n; j++)
				printf(" %d", rf[j].whole);
			printf("\n");
		}
	}
	if (ds.night != NIGHT_NONE)
		printf("%snight light %s\n", ds.n ? "\n" : "", ds.night == NIGHT_OFF ? "off"
		       : ds.night == NIGHT_WARM ? "on, warming the screen" : "on");
	if (ds.textpx > 0)
		printf("%stext size %dpx\n", ds.n && ds.night == NIGHT_NONE ? "\n" : "", ds.textpx);
	return 0;
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ Wayland */

/* Over the whole output, again whenever its size in units changes: at another
 * scale the card stays under the button that opened it, which keeps its
 * distance from the right of the bar. */
static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h)
		quit(); /* its output went away */
	if (!anchorset) {
		anchorset = 1;
		anchor = w / 2;
	}
	if (fromright < 0)
		fromright = anchor > w / 2 ? w - anchor : 0;
	if (fromright)
		anchor = w - fromright;
	winx = anchor - width / 2;
	if (winx > w - width - edge)
		winx = w - width - edge;
	if (winx < edge)
		winx = edge;
	winy = barheight + bargap;
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	if (!wsurf)
		return;
	switch (e->type) {
	case DV_WKEY:
		/* the key's own symbol, as XLookupKeysym(e, 0): h and H alike */
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym, e->mods & DV_WCTRL);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button);
		break;
	case DV_WRELEASE:
		release((int)floor(e->x) - winx, (int)floor(e->y) - winy);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		if (!dragging) {
			px = py = -1;
			redraw();
		}
		break;
	}
}

static int
wmain(void)
{
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;
	section = visible(S_BRIGHTNESS) ? S_BRIGHTNESS : -1;
	clampcursor();
	fromright = -1;
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-display", wconfigure, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
	const char *wallfile = NULL;
	int i, xarg = -1, listing = 0, keeping = 0, rx, ry, wx, wy, grabbed;
	unsigned int mask;
	Window dummy;

	backend = &xrr;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--demo"))
			backend = &demo;
		else if (!strcmp(argv[i], "--list"))
			listing = 1;
		else if (!strcmp(argv[i], "--restore"))
			keeping = 1;
		else if (!strcmp(argv[i], "--keep"))
			keeping = 2;
		else if (!strcmp(argv[i], "--wallpaper") && i + 1 < argc)
			wallfile = argv[++i];
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: sxn-display [--demo] [--list] [x] | --restore | --keep | --wallpaper <picture>\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-display: can't open the Wayland display\n", stderr);
			return 1;
		}
		if (keeping)
			return keeping == 1 ? restoredisplays(wl) : keepdisplays(wl);
		if (backend == &xrr)
			backend = &wlr;
		if (wallfile)
			return backend->start(wl) ? wallpapers(wallfile) : 1;
		dv_themedefaults(&theme);
		dv_themeload(&theme);
		if (!backend->start(wl))
			fputs("sxn-display: the compositor doesn't let displays be set\n", stderr);
		if (backend != &demo)
			nightstart();
		if (listing)
			return list();
		anchorset = xarg >= 0 || barx;
		anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : 0;
		return wmain();
	}
	if (keeping) {
		fputs("sxn-display: only under Wayland; sxn-dwm-session does it on X\n", stderr);
		return 1;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-display: can't open the display\n", stderr);
		return 1;
	}
	if (wallfile)
		return backend->start(dpy) ? wallpapers(wallfile) : 1;
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	if (!backend->start(dpy))
		fputs("sxn-display: no RandR on this display\n", stderr);
	if (backend != &demo)
		nightstart();
	if (listing)
		return list();

	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	anchor = (int)((xarg >= 0 ? xarg : barx ? atoi(barx) : rx) / xk); /* on the root: pixels */
	xplace(0);
	scaleatom = XInternAtom(dpy, "_SXN_SCALE", False);
	XSelectInput(dpy, root, PropertyChangeMask);
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;

	/* landing on brightness, else the first section */
	section = visible(S_BRIGHTNESS) ? S_BRIGHTNESS : -1;
	clampcursor();

	dv_xvisual(dpy, screen, &vis);
	winh = 100;
	win = dv_xpopup(dpy, screen, &vis, winx, winy, width, winh, xk, "sxn-display", "DROPDOWN_MENU");
	surface = dv_xsurface(dpy, win, vis.visual, width, winh, xk);
	resize();
	arrow = XCreateFontCursor(dpy, XC_left_ptr);
	hand = XCreateFontCursor(dpy, XC_hand2);
	grabbing = XCreateFontCursor(dpy, XC_fleur);
	XSelectInput(dpy, win,
	             ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, arrow);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-display: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_xwatch(dpy, xevent, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
