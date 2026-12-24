/* sxn-elsewhen: Elsewhen, the world clock (by Jason Fried; MIT, see
 * LICENSE), dropping from the bar.
 *
 *   sxn-elsewhen [x]
 *
 * x is where along the bar to open (sxn-bar passes SXN_BAR_X); without
 * either, under the pointer. Escape or a click outside closes it.
 *
 * "World [globe] Clock" under an arched "It's 3:05 PM here in Lisbon", then a
 * row per city: its name, the weather, the people there, the date (or how
 * they'd greet you at that hour, while hovered), the time and its offset, and
 * the city's day as a strip, lit from its real sunrise to sunset, the sun or
 * tonight's moon at now. Drag along a strip, or press Left and Right, to move
 * every clock; drag a row to reorder; click it to turn the globe there. The
 * time switches 12 and 24 hours, the offset from here or from UTC, the
 * temperature C and F. "+ Add a city" searches the zones and Open-Meteo's
 * places; the caption asks where you are. Settings in
 * ~/.config/scionux/elsewhen.json.
 *
 * Space, or a click on the little globe, turns the list into a big globe and
 * back: your cities on it with their times, the night in shadow. Drag it any
 * way; Up and Down go from city to city, Left and Right still move the clocks. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "scionux.h"
#include "elsewhen.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define DEG (M_PI / 180)

#define GL_PEOPLE "\U000f0014" /* account-plus */
#define SEMIBOLD PANGO_WEIGHT_SEMIBOLD

/* spacing */
enum { XS = 3, SM = 4, MD = 6, XL = 10, PANELGAP = 14, ROWPADX = 12, ROWH = 28 };
/* a city's row */
enum { PAD = 15, STRIPGAP = 9, TRACKH = 3, STRIPH = 18, MARKER = 10 };
#define GLOBESIZE 31 /* DV_DISPLAY * 1.3 */

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winw, winh, anchor;
static double ox, oy;
static double px = -1, py = -1;
static guint redrawid, tickid, frameid;

/* Wayland: a surface over the output, the card drawn in its rectangle at
 * winx, winy, so that a click outside it is seen and closes it */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset;
static double dim[3], fainter[3];

/* the clock */
static gint64 nowms;
static double scrub;                  /* minutes the clocks are moved by */
static guint scrubid;

/* the cursor: a city (by its key), home (""), or "Add a city" */
static char focuskey[192];
static int addselected;

/* the searches: adding a city, or where you are */
enum { S_NONE, S_ADD, S_HERE };
static int searching, selected;
static char query[96];
static Match matches[MAXMATCHES];
static int nmatches;

/* who's here: the row being edited */
static int peopleedit = -1;
static char peoplebuf[512];

/* a row being dragged */
static int pressrow = -1, armed, dragrow = -1, dragtarget = -1;
static double pressy, dragoffset, dropfrom, dropto;
static struct timespec dropstart;
static int dropping;
static double shown[MAXCITIES], shownfrom[MAXCITIES], shownto[MAXCITIES];
static struct timespec shiftstart;
static double pitches[MAXCITIES];

/* scrubbing a strip */
static int scrubrow = -1;

/* sunrise and sunset, as a chip under the arrow clicked */
static int chiprow = -1, chipslot = -1;

/* the little globe's turn */
static double spin, spinfrom, spinto;
static int spinms, spinquart, spinpending;
static struct timespec spinstart;
static guint spinfallback;

/* the big globe in place of the list; the latitude it's seen from */
static int globeview, globedrag;
static double tilt, tiltfrom, tiltto, dragx, dragy;

/* scrolling */
static double scrolly, scrollfrom, scrollto, contenth, viewh;
static struct timespec scrollstart;
static int scrolling;

/* holding the keyboard: let go while the clock moves zones (polkit asks) */
static int moving;

/* what can be pointed at */
enum {
	H_CAPTION, H_GLOBE, H_ROW, H_STRIP, H_ARROW, H_TEMP, H_TIME, H_OFFSET, H_REMOVE, H_PEOPLE,
	H_ADD, H_FIELD, H_CLOSE, H_MATCH, H_PEOPLEFIELD, H_BIGGLOBE,
};
typedef struct {
	DvRect r;
	int kind, index, slot;
	const char *tip;
} Hit;
static Hit hits[256];
static int nhits;
static int tiphit = -1;
static guint tipid;

/* rows, laid out at the last draw */
static double rowy[MAXCITIES], rowh[MAXCITIES], stripx[MAXCITIES], stripw[MAXCITIES];
static double addy, addh;
static int hoverrow = -1;

static GHashTable *faces;

static void redraw(void);
static void quit(void);

/* --------------------------------------------------------------- helpers */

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

/* Opaque blend of the background towards the foreground (Model.mix). */
static void
mix(double t, double out[3])
{
	int i;

	for (i = 0; i < 3; i++)
		out[i] = theme.bg[i] + (theme.fg[i] - theme.bg[i]) * t;
}

static void
color(cairo_t *cr, const double c[3])
{
	dv_rgba(cr, c, 1);
}

static double
baseline(cairo_t *cr, int px, int weight)
{
	PangoLayout *l = dv_text(cr, font, "Ag", px, weight);
	double b = pango_layout_get_baseline(l) / (double)PANGO_SCALE;

	g_object_unref(l);
	return b;
}

static double
width(cairo_t *cr, const char *s, int px, int weight)
{
	return dv_textwidth(cr, font, s, px, weight);
}

/* Text whose baseline sits at by, elided past maxw. The width is given to
 * pango only when it must elide: inside one, a right-to-left greeting would
 * be pushed to its far end. */
static double
textat(cairo_t *cr, const char *s, int px, int weight, double x, double by, double maxw, int align)
{
	if (maxw > 0 && width(cr, s, px, weight) <= maxw)
		maxw = 0;
	return dv_label(cr, font, s, px, weight, x, by - baseline(cr, px, weight), maxw, align);
}

static void
addhit(DvRect r, int kind, int index, int slot, const char *tip)
{
	if (nhits < (int)LENGTH(hits) && r.y + r.h > oy && r.y < oy + viewh)
		hits[nhits++] = (Hit){ r, kind, index, slot, tip };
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

static double
outquart(double p)
{
	return 1 - pow(1 - p, 4);
}

static gint64
effective(void)
{
	return nowms + (gint64)llround(scrub * 60000);
}

static int
focusindex(void)
{
	char key[192];
	int i;

	if (!*focuskey)
		return -1;
	for (i = 0; i < set.ncities; i++) {
		factskey(&set.cities[i], key, sizeof key);
		if (!strcmp(key, focuskey))
			return i;
	}
	return -1;
}

/* The city the globe shows: the cursor's, else home. */
static int
focusplace(double *lat, double *lon)
{
	int i = focusindex();
	City here;
	const Facts *f;

	if (i >= 0)
		f = factsfor(&set.cities[i]);
	else if (heres(&here))
		f = factsfor(&here);
	else
		return 0;
	if (!f->haspos)
		return 0;
	*lat = f->lat, *lon = f->lon;
	return 1;
}

/* ---------------------------------------------------------- animations */

static int
animating(void)
{
	int i;

	if (spinms || scrolling || dropping)
		return 1;
	for (i = 0; i < set.ncities; i++)
		if (shown[i] != shownto[i])
			return 1;
	return 0;
}

static gboolean
frame(gpointer data)
{
	double p;
	int i;

	if (spinms) {
		p = fmin(1, dv_since(&spinstart) / spinms);
		spin = spinfrom + (spinto - spinfrom) * (spinquart ? outquart(p) : dv_outcubic(p));
		tilt = tiltfrom + (tiltto - tiltfrom) * dv_outcubic(p);
		if (p >= 1)
			spinms = 0;
	}
	if (scrolling) {
		p = fmin(1, dv_since(&scrollstart) / 160);
		scrolly = scrollfrom + (scrollto - scrollfrom) * dv_outcubic(p);
		if (p >= 1)
			scrolling = 0;
	}
	p = fmin(1, dv_since(&shiftstart) / 130);
	for (i = 0; i < set.ncities; i++)
		shown[i] = p >= 1 ? shownto[i] : shownfrom[i] + (shownto[i] - shownfrom[i]) * dv_outcubic(p);
	if (dropping) {
		p = fmin(1, dv_since(&dropstart) / 150);
		dragoffset = dropfrom + (dropto - dropfrom) * dv_outcubic(p);
		if (p >= 1) {
			dropping = 0;
			if (dragrow >= 0 && dragtarget >= 0 && dragtarget != dragrow)
				movecity(dragrow, dragtarget);
			dragrow = dragtarget = -1, dragoffset = 0;
			for (i = 0; i < set.ncities; i++)
				shown[i] = shownto[i] = shownfrom[i] = 0;
		}
	}
	redraw();
	if (animating())
		return G_SOURCE_CONTINUE;
	frameid = 0;
	return G_SOURCE_REMOVE;
}

static void
animate(void)
{
	if (!frameid)
		frameid = g_timeout_add(16, frame, NULL);
}

/* Three turns that land on lon (HeroTitle.spinOpening). */
static void
spinopening(double lon)
{
	spinfrom = lon - 1080, spinto = lon, spinms = 1250, spinquart = 1;
	tiltfrom = tiltto = tilt;
	clock_gettime(CLOCK_MONOTONIC, &spinstart);
	spin = spinfrom;
	animate();
}

static void
turnto(double lat, double lon)
{
	tiltfrom = tilt, tiltto = fmax(-60, fmin(60, lat * 0.8));   /* leaning toward it */
	spinfrom = spin, spinto = spin + shortestturn(spin, lon), spinms = 700, spinquart = 0;
	clock_gettime(CLOCK_MONOTONIC, &spinstart);
	animate();
}

static gboolean
spinanyway(gpointer data)
{
	spinfallback = 0;
	if (spinpending)
		spinpending = 0, spinopening(0);
	return G_SOURCE_REMOVE;
}

/* It lands on home's meridian, so it waits for home's place; without one
 * (no network, nothing cached), it spins anyway after 1.5 s. */
static void
startspin(void)
{
	double lat, lon;

	if (focusplace(&lat, &lon)) {
		spinpending = 0;
		spinopening(lon);
		return;
	}
	spinpending = 1;
	if (!spinfallback)
		spinfallback = g_timeout_add(1500, spinanyway, NULL);
}

static void
scrollto_(double y)
{
	scrollfrom = scrolly;
	scrollto = fmax(0, fmin(contenth - viewh, y));
	scrolling = 1;
	clock_gettime(CLOCK_MONOTONIC, &scrollstart);
	animate();
}

/* Into view, as Panel.scrollToItem. y is in content coordinates. */
static void
scrollinto(double y, double h)
{
	if (y < scrolly)
		scrollto_(y);
	else if (y + h > scrolly + viewh)
		scrollto_(y + h - viewh);
}

/* ------------------------------------------------------------ the hero */

/* A line laid along a shallow arc, each character turned with it. */
static double
arctext(cairo_t *cr, const char *text, double x, double w, double y, double rise, int draw, DvRect *box)
{
	double widths[256], total = 0, lineh = dv_textheight(cr, font, DV_CAPTION);
	const char *p, *starts[256];
	int n = 0, i, flat = 0;

	for (p = text; *p && n < 256; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);
		char ch[8] = { 0 };

		/* scripts that join, stack or run right to left are set flat */
		if ((c >= 0x300 && c <= 0x36f) || (c >= 0x590 && c <= 0xeff) || (c >= 0x1000 && c <= 0x109f)
		    || (c >= 0x1780 && c <= 0x17ff) || (c >= 0xfb1d && c <= 0xfeff))
			flat = 1;
		memcpy(ch, p, g_utf8_next_char(p) - p);
		starts[n] = p;
		widths[n] = width(cr, ch, DV_CAPTION, PANGO_WEIGHT_NORMAL);
		total += widths[n++];
	}
	if (flat || total <= 0 || rise <= 0) {
		if (draw)
			dv_label(cr, font, text, DV_CAPTION, PANGO_WEIGHT_NORMAL, x + w / 2, y, 0, DV_CENTER);
		*box = (DvRect){ x + (w - total) / 2, y, total, lineh };
		return lineh;
	}
	{
		double sag = fmin(rise, total / 4), radius = total * total / (8 * sag), half = total / (2 * radius);
		double maxdrop = radius * (1 - cos(half)), chord = 2 * radius * sin(half), left = 0, right = chord;
		double xs[256], ys[256], rots[256], travelled = 0, origin;

		for (i = 0; i < n; i++) {
			double a = (travelled + widths[i] / 2 - total / 2) / radius;

			xs[i] = chord / 2 + radius * sin(a) - widths[i] / 2;
			ys[i] = radius * (1 - cos(a));
			rots[i] = a;
			left = fmin(left, xs[i]);
			right = fmax(right, xs[i] + widths[i]);
			travelled += widths[i];
		}
		origin = x + (w - (right - left)) / 2 - left;
		*box = (DvRect){ origin + left, y, right - left, ceil(maxdrop + lineh) };
		for (i = 0; draw && i < n; i++) {
			char ch[8] = { 0 };

			memcpy(ch, starts[i], g_utf8_next_char(starts[i]) - starts[i]);
			cairo_save(cr);
			cairo_translate(cr, origin + xs[i] + widths[i] / 2, y + ys[i] + lineh / 2);
			cairo_rotate(cr, rots[i]);
			dv_label(cr, font, ch, DV_CAPTION, PANGO_WEIGHT_NORMAL, -widths[i] / 2, -lineh / 2, 0, DV_LEFT);
			cairo_restore(cr);
		}
		return ceil(maxdrop + lineh);
	}
}

/* The little globe, bold: an opaque ocean, the graticule under the land, the
 * marker where the picked city is, the rim on top; leaning with the earth. */
static void
miniglobe(cairo_t *cr, double cx, double cy, double size)
{
	double r = size / 2 - 1, c[3], lat, lon;
	Pt pts[1024];
	int i, j, k;

	cairo_save(cr);
	cairo_translate(cr, cx, cy);
	cairo_rotate(cr, AXIAL_TILT * DEG);
	cairo_arc(cr, 0, 0, r, 0, 2 * M_PI);
	mix(0.16, c);
	color(cr, c);
	cairo_fill(cr);
	cairo_save(cr);
	cairo_arc(cr, 0, 0, r, 0, 2 * M_PI);
	cairo_clip(cr);
	{
		double line[64][2];
		int runs[16], nr, n;

		for (lon = -90; lon < 90; lon += 90) {
			for (n = 0, lat = -90; lat <= 90; lat += 6)
				line[n][0] = lat, line[n++][1] = lon;
			nr = visiblesegment((const double (*)[2])line, n, spin, r, pts, runs, 16);
			for (i = 0, k = 0; i < nr; k += runs[i++]) {
				cairo_move_to(cr, pts[k].x, pts[k].y);
				for (j = 1; j < runs[i]; j++)
					cairo_line_to(cr, pts[k + j].x, pts[k + j].y);
			}
		}
		{
			double eq[61][2];

			for (n = 0, lon = -180; lon <= 180; lon += 6)
				eq[n][0] = 0, eq[n++][1] = lon;
			nr = visiblesegment((const double (*)[2])eq, n, spin, r, pts, runs, 16);
			for (i = 0, k = 0; i < nr; k += runs[i++]) {
				cairo_move_to(cr, pts[k].x, pts[k].y);
				for (j = 1; j < runs[i]; j++)
					cairo_line_to(cr, pts[k + j].x, pts[k + j].y);
			}
		}
		cairo_set_line_width(cr, fmax(1, r * 0.055));
		dv_rgba(cr, theme.fg, nland ? 0.42 : 0.85);
		cairo_stroke(cr);
	}
	for (i = 0; i < nland; i++) {
		int n = landn[i] < MAJORLAND ? 0 : clipring(land[i], landn[i], spin, r, pts, LENGTH(pts));

		if (n < 3)
			continue;
		cairo_move_to(cr, pts[0].x, pts[0].y);
		for (j = 1; j < n; j++)
			cairo_line_to(cr, pts[j].x, pts[j].y);
		cairo_close_path(cr);
	}
	dv_rgba(cr, theme.fg, 1);
	cairo_fill(cr);
	if (focusplace(&lat, &lon)) {
		Pt m;

		if (project(lat, lon, spin, r, &m)) {
			double mr = fmax(1.6, r * 0.13);

			cairo_arc(cr, m.x, m.y, mr, 0, 2 * M_PI);
			dv_rgba(cr, theme.accent, 1);
			cairo_fill_preserve(cr);
			cairo_set_line_width(cr, fmax(1, r * 0.04));
			dv_rgba(cr, theme.bg, 0.5);
			cairo_stroke(cr);
			cairo_arc(cr, m.x, m.y, mr * 1.9, 0, 2 * M_PI);
			cairo_set_line_width(cr, fmax(1, r * 0.045));
			dv_rgba(cr, theme.accent, 0.65);
			cairo_stroke(cr);
		}
	}
	cairo_restore(cr);
	cairo_arc(cr, 0, 0, r, 0, 2 * M_PI);
	cairo_set_line_width(cr, fmax(1, r * 0.095));
	dv_rgba(cr, theme.fg, 1);
	cairo_stroke(cr);
	cairo_restore(cr);
}

/* A line of the graticule: along a meridian, or round a parallel. */
static void
globeline(cairo_t *cr, double r, int meridian, double at)
{
	double line[73][2];
	Pt pts[160];
	int runs[16], n = 0, nr, i, j, k;
	double a;

	for (a = meridian ? -90 : -180; a <= (meridian ? 90 : 180); a += meridian ? 3 : 5) {
		line[n][0] = meridian ? a : at;
		line[n++][1] = meridian ? at : a;
	}
	nr = visiblesegment((const double (*)[2])line, n, spin, r, pts, runs, 16);
	for (i = 0, k = 0; i < nr; k += runs[i++]) {
		cairo_move_to(cr, pts[k].x, pts[k].y);
		for (j = 1; j < runs[i]; j++)
			cairo_line_to(cr, pts[k + j].x, pts[k + j].y);
	}
}

/* The half of the disc the sun isn't on, at the time the clocks show: the
 * edge between is a circle round the earth, so half an ellipse here. */
static void
nightpath(cairo_t *cr, double r)
{
	double lat, lon, lam, up, near, x, y, z, a;
	int i;

	subsolar(effective(), &lat, &lon);
	lam = (lon - spin) * DEG;
	up = sin(lat * DEG);
	near = cos(lat * DEG) * cos(lam);
	x = cos(lat * DEG) * sin(lam);
	y = -(up * cos(tilt * DEG) - near * sin(tilt * DEG));
	z = near * cos(tilt * DEG) + up * sin(tilt * DEG);
	cairo_save(cr);
	cairo_rotate(cr, atan2(y, x));   /* the sun to the right */
	cairo_arc(cr, 0, 0, r, M_PI / 2, 3 * M_PI / 2);
	for (i = 0; i <= 48; i++) {
		a = -M_PI / 2 + M_PI * i / 48;
		cairo_line_to(cr, -z * r * cos(a), r * sin(a));
	}
	cairo_close_path(cr);
	cairo_restore(cr);
}

/* A city's mark on the big globe and, where there's room, its name and time:
 * the focused one first, the rest where they don't cover one drawn. */
static void
globecity(cairo_t *cr, int i, double cx, double cy, double r, DvRect *taken, int *ntaken)
{
	const Facts *f = factsfor(&set.cities[i]);
	int focused = i == focusindex(), k;
	char text[160];
	DvRect box;
	Row row;
	Pt p;
	double h = dv_textheight(cr, font, DV_BODYSMALL) + 6;

	if (!f->haspos || !project(f->lat, f->lon, spin, r, &p))
		return;
	p.x += cx, p.y += cy;
	cairo_new_path(cr);   /* a text drawn before leaves its place */
	cairo_arc(cr, p.x, p.y, focused ? 5.5 : 4, 0, 2 * M_PI);
	dv_rgba(cr, theme.accent, 1);
	cairo_fill_preserve(cr);
	cairo_set_line_width(cr, 1.5);
	dv_rgba(cr, theme.bg, 1);
	cairo_stroke(cr);
	addhit((DvRect){ p.x - 9, p.y - 9, 18, 18 }, H_ROW, i, 1, NULL);
	rowfor(&set.cities[i], effective(), &row);
	if (!row.ready)
		return;
	snprintf(text, sizeof text, "%s  %s%s%s", set.cities[i].label, row.time, *row.meridiem ? " " : "", row.meridiem);
	box = (DvRect){ p.x + 9, p.y - h / 2, width(cr, text, DV_BODYSMALL, focused ? SEMIBOLD : PANGO_WEIGHT_NORMAL) + 12, h };
	if (box.x + box.w > ox + contentw)
		box.x = p.x - 9 - box.w;
	if (box.x < ox)
		box.x = ox;
	for (k = 0; k < *ntaken; k++)
		if (box.x < taken[k].x + taken[k].w + 2 && taken[k].x < box.x + box.w + 2
				&& box.y < taken[k].y + taken[k].h + 2 && taken[k].y < box.y + box.h + 2)
			return;
	taken[(*ntaken)++] = box;
	dv_rgba(cr, theme.bg, 0.88);
	dv_roundrect(cr, box.x, box.y, box.w, box.h, 5);
	cairo_fill(cr);
	dv_rgba(cr, focused ? theme.accent : theme.fg, 1);
	dv_label(cr, font, text, DV_BODYSMALL, focused ? SEMIBOLD : PANGO_WEIGHT_NORMAL, box.x + 6, box.y + 3, 0, DV_LEFT);
	addhit(box, H_ROW, i, 1, NULL);
}

/* The big globe, in the list's place; north is up, so it drags as it looks. */
static double
bigglobe(cairo_t *cr, double y, int drawit)
{
	double r = globesize / 2.0 - 2, cx = ox + contentw / 2.0, cy = y + globesize / 2.0, a, c[3];
	double hinth = dv_textheight(cr, font, DV_BODYSMALL);
	DvRect taken[MAXCITIES + 1];
	Pt pts[2048];
	int i, j, n, ntaken = 0, focus = focusindex();

	if (!drawit)
		return globesize + PANELGAP + hinth;
	addhit((DvRect){ cx - r, cy - r, 2 * r, 2 * r }, H_BIGGLOBE, 0, 0, NULL);
	globetilt = tilt;
	cairo_save(cr);
	cairo_translate(cr, cx, cy);
	cairo_arc(cr, 0, 0, r, 0, 2 * M_PI);
	mix(0.12, c);
	color(cr, c);
	cairo_fill_preserve(cr);
	cairo_clip(cr);
	cairo_new_path(cr);
	for (a = -180; a < 180; a += 30)
		globeline(cr, r, 1, a);
	for (a = -60; a <= 60; a += 30)
		globeline(cr, r, 0, a);
	cairo_set_line_width(cr, 1);
	dv_rgba(cr, theme.fg, 0.14);
	cairo_stroke(cr);
	for (i = 0; i < nland; i++) {
		if ((n = clipring(land[i], landn[i], spin, r, pts, LENGTH(pts))) < 3)
			continue;
		cairo_move_to(cr, pts[0].x, pts[0].y);
		for (j = 1; j < n; j++)
			cairo_line_to(cr, pts[j].x, pts[j].y);
		cairo_close_path(cr);
	}
	mix(0.62, c);
	color(cr, c);
	cairo_fill(cr);
	nightpath(cr, r);
	dv_rgba(cr, theme.bg, 0.55);
	cairo_fill(cr);
	cairo_restore(cr);
	cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
	cairo_set_line_width(cr, 2);
	dv_rgba(cr, theme.fg, 0.8);
	cairo_stroke(cr);
	if (focus >= 0)
		globecity(cr, focus, cx, cy, r, taken, &ntaken);
	for (i = 0; i < set.ncities; i++)
		if (i != focus)
			globecity(cr, i, cx, cy, r, taken, &ntaken);
	globetilt = 0;
	color(cr, fainter);
	dv_label(cr, font, "\u2191 \u2193 cities   \u2190 \u2192 hours   Space  list", DV_BODYSMALL, PANGO_WEIGHT_NORMAL,
	         cx, y + globesize + PANELGAP, 0, DV_CENTER);
	return globesize + PANELGAP + hinth;
}

static double
hero(cairo_t *cr, double y, int draw)
{
	char caption[192];
	DvRect box;
	double ch, th = dv_textheight(cr, font, DV_TITLE), rh = fmax(GLOBESIZE, th), ww, cw, x;

	herecaption(effective(), scrub, caption, sizeof caption);
	if (draw) {
		if (scrub != 0)
			dv_rgba(cr, theme.accent, 1);
		else
			color(cr, dim);
	}
	ch = arctext(cr, caption, ox, contentw, y, 6, draw, &box);
	if (draw && (focusindex() >= 0 || *localzone))
		addhit(box, H_CAPTION, 0, 0, NULL);
	y += ch + 2;
	if (draw) {
		ww = width(cr, "World", DV_TITLE, SEMIBOLD);
		cw = width(cr, "Clock", DV_TITLE, SEMIBOLD);
		x = ox + (contentw - (ww + 9 + GLOBESIZE + 9 + cw)) / 2;
		color(cr, theme.fg);
		dv_label(cr, font, "World", DV_TITLE, SEMIBOLD, x, y + (rh - th) / 2, 0, DV_LEFT);
		miniglobe(cr, x + ww + 9 + GLOBESIZE / 2.0, y + rh / 2, GLOBESIZE);
		addhit((DvRect){ x + ww + 9, y + (rh - GLOBESIZE) / 2, GLOBESIZE, GLOBESIZE }, H_GLOBE, 0, 0,
		       globeview ? "The list (Space)" : "The globe (Space)");
		color(cr, theme.fg);
		dv_label(cr, font, "Clock", DV_TITLE, SEMIBOLD, x + ww + 9 + GLOBESIZE + 9, y + (rh - th) / 2, 0, DV_LEFT);
	}
	return ch + 2 + rh;
}

/* ------------------------------------------------------------- searching */

static double
fieldh(cairo_t *cr)
{
	return dv_fieldheight(cr, font, 7);
}

/* A text field: the text at px, a caret after it, the placeholder dimmed. */
static void
editbox(cairo_t *cr, DvRect r, int px, double padl, double padr, const char *text, const char *placeholder)
{
	double th = dv_textheight(cr, font, px), x = r.x + 1 + padl, ty = r.y + (r.h - th) / 2, w = 0;

	dv_box(cr, r, DV_RADIUS, theme.fg, DV_FILLHOT, DV_LINEHOT);
	cairo_save(cr);
	cairo_rectangle(cr, x, r.y, r.w - 2 - padl - padr, r.h);
	cairo_clip(cr);
	if (!*text) {
		dv_darker(cr, theme.fg, 1.5, 1);
		dv_label(cr, font, placeholder, px, PANGO_WEIGHT_NORMAL, x, ty, r.w - 2 - padl - padr, DV_LEFT);
	} else {
		w = width(cr, text, px, PANGO_WEIGHT_NORMAL);
		if (w > r.w - 2 - padl - padr - 2)
			x -= w - (r.w - 2 - padl - padr - 2);
		color(cr, theme.fg);
		dv_label(cr, font, text, px, PANGO_WEIGHT_NORMAL, x, ty, 0, DV_LEFT);
	}
	cairo_rectangle(cr, round(x + w), ty, 1, th);
	color(cr, theme.fg);
	cairo_fill(cr);
	cairo_restore(cr);
}

static void
findmatches(void)
{
	Match places[MAXMATCHES];
	int ncat, np, skip = searching == S_ADD;
	const char **cat = catalogue(&ncat);

	nmatches = searchzones(query, cat, ncat, skip, matches, 6);
	np = placesfor(query, places, MAXMATCHES);
	nmatches = mergeplaces(matches, nmatches, places, np, skip, 10);
	if (selected >= nmatches)
		selected = 0;
}

static double
search(cairo_t *cr, double y, int which, int draw)
{
	double fh = fieldh(cr), h = fh, b = dv_iconbuttonsize(DV_BODYSMALL), lh = dv_textheight(cr, font, DV_CAPTION);
	int i, ncat;
	DvRect r = { ox, y, contentw, fh };

	if (searching != which) {
		/* the button, the same height as the field so opening doesn't shift */
		if (which == S_ADD && draw) {
			dv_button(cr, &theme, font, r, "+  Add a city", DV_BODYSMALL,
			          DV_BORDERED | ((addselected || dv_in(r, px, py)) ? DV_HOT : 0));
			addhit(r, H_ADD, 0, 0, NULL);
		}
		return which == S_ADD ? fh : 0;
	}
	if (draw) {
		DvRect cb = { r.x + r.w - 4 - b, r.y + (fh - b) / 2, b, b };

		editbox(cr, r, DV_BODY, DV_PADX, b + 8, query, which == S_HERE ? "Where are you?" : "Search cities…");
		addhit(r, H_FIELD, 0, 0, NULL);
		dv_iconbutton(cr, &theme, font, cb, "✕", DV_BODYSMALL, dv_in(cb, px, py) ? DV_HOT : 0);
		addhit(cb, H_CLOSE, 0, 0, "Cancel");
	}
	findmatches();
	y += fh + MD;
	h += MD;
	if (!nmatches) {
		if (draw) {
			const char *msg = !catalogue(&ncat) ? "Loading zones…" : placespending(query) ? "Searching places…"
			                : "No matches";

			color(cr, fainter);
			dv_label(cr, font, msg, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + contentw / 2.0, y + MD, 0, DV_CENTER);
		}
		return h + MD + lh;
	}
	for (i = 0; i < nmatches; i++, y += ROWH + 2) {
		Match *m = &matches[i];
		DvRect mr = { ox, y, contentw, ROWH };
		double right = ox + contentw - XL, nb = y + ROWH / 2.0 + baseline(cr, DV_BODYSMALL, PANGO_WEIGHT_NORMAL)
		             - dv_textheight(cr, font, DV_BODYSMALL) / 2, zw = 0, nw;
		char off[24] = "";
		int o;

		if (!draw)
			continue;
		dv_surface(cr, mr, theme.fg, i == selected ? DV_HOT : 0);
		addhit(mr, H_MATCH, i, 0, NULL);
		if ((o = zoneoffset(m->id, nowms, NULL, 0)) != G_MININT)
			utcoffsetlabel(o, off, sizeof off);
		color(cr, dim);
		zw = textat(cr, off, DV_CAPTION, PANGO_WEIGHT_NORMAL, right, nb, 0, DV_RIGHT);
		if (!*m->region) {
			color(cr, fainter);
			zw += MD + textat(cr, m->id, DV_CAPTION, PANGO_WEIGHT_NORMAL, right - zw - MD, nb, 0, DV_RIGHT);
		}
		color(cr, theme.fg);
		nw = textat(cr, m->label, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox + XL, nb,
		            fmax(1, right - zw - 8 - (ox + XL)), DV_LEFT);
		if (*m->region && right - zw - 8 - (ox + XL + nw + MD) > 8) {
			color(cr, fainter);
			textat(cr, m->region, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + XL + nw + MD, nb,
			       right - zw - 8 - (ox + XL + nw + MD), DV_LEFT);
		}
	}
	return h + nmatches * (ROWH + 2) - 2;
}

static void
startsearch(int which)
{
	if (which == S_HERE && !*localzone)
		return;
	peopleedit = -1;
	searching = which, selected = 0, *query = '\0';
	fetchcatalogue();
	redraw();
}

static void
stopsearch(void)
{
	searching = S_NONE, *query = '\0';
	scrollto_(0);
}

static void
notifysend(const char *title)
{
	char *argv[] = { "notify-send", (char *)title, NULL };

	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
	              NULL, NULL, NULL, NULL);
}

static void
grab(void)
{
	if (wl) {
		dv_wpanelhold(wsurf, 1);
		return;
	}
	if (!(dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None)
	      & DV_GRABKEYBOARD))
		quit();
}

/* The clock moved (or didn't): take the keyboard back, then say so. */
static void
moved(GObject *src, GAsyncResult *res, gpointer data)
{
	char *zone = data, msg[256];
	City here;

	moving = 0;
	grab();
	if (g_subprocess_wait_check_finish(G_SUBPROCESS(src), res, NULL)) {
		tzset(); /* localtime_r alone keeps the zone it first read */
		sethere(NULL);
		heres(&here);
		snprintf(msg, sizeof msg, "Now in %s, and the clock is on %s", here.label, zone);
		fetchfacts();
	} else {
		snprintf(msg, sizeof msg, "Couldn't move the clock to %s", zone);
	}
	notifysend(msg);
	g_free(zone);
	g_object_unref(src);
	redraw();
}

/* A place on another zone moves this machine's clock there (timedatectl,
 * which asks for the password through polkit; the panel lets go of the
 * keyboard and pointer meanwhile), and here only moves once it has. */
static void
pick(int i)
{
	Match m;
	char zone[64];
	int r;

	if (i < 0 || i >= nmatches)
		return;
	m = matches[i];
	if (searching == S_ADD) {
		stopsearch();
		if (addcity(m.id, m.label, &m))
			fetchfacts();
		return;
	}
	stopsearch();
	r = hereafterpick(&m, zone, sizeof zone);
	if (r == 0) {
		fetchfacts();
	} else if (r == 1 && !moving) {
		const char *argv[] = { "timedatectl", "set-timezone", zone, NULL };
		GSubprocess *p;

		if (wl) {
			dv_wpanelhold(wsurf, 0);
		} else {
			XUngrabKeyboard(dpy, CurrentTime);
			XUngrabPointer(dpy, CurrentTime);
			XFlush(dpy);
		}
		if ((p = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, NULL))) {
			moving = 1;
			g_subprocess_wait_check_async(p, NULL, moved, g_strdup(zone));
		} else {
			grab();
		}
	}
}

/* ------------------------------------------------------------- the rows */

/* A capital's line box has room above it; the row's top pad drops by it. */
static double
capgap(cairo_t *cr)
{
	PangoLayout *l = dv_text(cr, font, "M", DV_SUBTITLE, SEMIBOLD);
	PangoRectangle ink;

	pango_layout_get_pixel_extents(l, &ink, NULL);
	g_object_unref(l);
	return fmax(0, ink.y);
}

static double
peoplefieldh(cairo_t *cr)
{
	return dv_textheight(cr, font, DV_CAPTION) + 2 * 3 + 2;
}

static double
labelsheight(cairo_t *cr, int i)
{
	double h = dv_textheight(cr, font, DV_SUBTITLE) + 2 + dv_textheight(cr, font, DV_CAPTION);

	if (peopleedit == i)
		h += 2 + peoplefieldh(cr);
	else if (set.cities[i].npeople)
		h += 2 + fmax(15, dv_textheight(cr, font, DV_CAPTION));
	return h;
}

static double
rowheight(cairo_t *cr, int i)
{
	return PAD - capgap(cr) + labelsheight(cr, i) + STRIPGAP + TRACKH + PAD;
}

/* The widest a time gets, so every row's weather lines up on one column. */
static double
timecolumn(cairo_t *cr)
{
	const char *am = "AM", *pm = "PM";
	char t[16], mer[8];
	double w = width(cr, "00:00", DV_HEADING, SEMIBOLD);

	if (!use24()) {
		formattime(0, 0, 0, t, sizeof t, mer, sizeof mer);
		am = mer[0] ? mer : am;
		w += XS + fmax(width(cr, am, DV_CAPTION, PANGO_WEIGHT_NORMAL), width(cr, pm, DV_CAPTION, PANGO_WEIGHT_NORMAL));
	}
	return ceil(w);
}

static const char *
personname(const char *person)
{
	char handle[48];
	const Profile *p;

	if (!personhandle(person, handle, sizeof handle))
		return person;
	if ((p = profilefor(handle)))
		return *p->name ? p->name : p->login;
	return person + 1;
}

/* A face: the GitHub one, or the name's first letter on a disc; edged
 * in the row's own fill, so overlapping faces still read apart. */
static void
avatar(cairo_t *cr, const char *person, double x, double y, double size, const double ground[3])
{
	char handle[48], initial[8] = { 0 };
	const Profile *p = personhandle(person, handle, sizeof handle) ? profilefor(handle) : NULL;
	cairo_surface_t *s = NULL;
	double edge = fmax(1, round(size / 12)), c[3];
	const char *name = personname(person);
	int i;

	cairo_arc(cr, x + size / 2, y + size / 2, size / 2 + edge, 0, 2 * M_PI);
	color(cr, ground);
	cairo_fill(cr);
	if (p && *p->avatar) {
		if (!g_hash_table_lookup_extended(faces, p->avatar, NULL, (gpointer *)&s)) {
			s = dv_image(p->avatar, (int)ceil(size * 2), (int)ceil(size * 2));
			g_hash_table_insert(faces, g_strdup(p->avatar), s);
		}
	}
	if (s) {
		int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
		double scale = size / fmin(w, h);

		cairo_save(cr);
		cairo_arc(cr, x + size / 2, y + size / 2, size / 2, 0, 2 * M_PI);
		cairo_clip(cr);
		cairo_translate(cr, x + (size - w * scale) / 2, y + (size - h * scale) / 2);
		cairo_scale(cr, scale, scale);
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint(cr);
		cairo_restore(cr);
		return;
	}
	for (i = 0; i < 3; i++)
		c[i] = ground[i] + (theme.fg[i] - ground[i]) * 0.28;
	cairo_arc(cr, x + size / 2, y + size / 2, size / 2, 0, 2 * M_PI);
	color(cr, c);
	cairo_fill(cr);
	if (*name) {
		gunichar u = g_unichar_toupper(g_utf8_get_char(name));
		int px = (int)round(size * 0.55);

		g_unichar_to_utf8(u, initial);
		color(cr, theme.fg);
		dv_label(cr, font, initial, px, SEMIBOLD, x + size / 2, y + (size - dv_textheight(cr, font, px)) / 2, 0,
		         DV_CENTER);
	}
}

/* Model.arrowBox: a finger-sized box tucked towards the band it points at. */
static double
arrowbox(double fraction, double barw, double boxw, double tuck, int rising)
{
	double at = barw * fraction, pos = rising ? at - boxw + tuck : at - tuck;

	return round(fmax(0, fmin(barw - boxw, pos)));
}

/* The daylight strip: the city's 24 hours, its real daylight lit (the fixed
 * 6 to 18 band until its place is known), the sun or tonight's moon at now,
 * and while hovered the sunrise and sunset arrows. */
static void
strip(cairo_t *cr, int i, const Row *r, double x, double cy, double w, int hovered)
{
	const Facts *f = factsfor(&set.cities[i]);
	double spans[3][2], marks[2] = { -1, -1 }, mx;
	SunTimes s;
	int n, k, lit, hassun = f->haspos;

	if (!r->ready)
		return;
	if (hassun) {
		suntimes(f->lat, f->lon, localmidnight(effective(), r->offset) + 43200000, r->offset, &s);
		n = litspans(&s, spans);
		lit = litat(&s, r->progress * 1440);
		if (s.kind == SUN_NORMAL) {
			if (s.rise >= 0 && s.rise <= 1440)
				marks[0] = s.rise / 1440;
			if (s.set >= 0 && s.set <= 1440)
				marks[1] = s.set / 1440;
		}
	} else {
		spans[0][0] = 6 / 24.0, spans[0][1] = 18 / 24.0, n = 1;
		lit = r->lit;
	}
	dv_roundrect(cr, x, cy - TRACKH / 2.0, w, TRACKH, TRACKH / 2.0);
	dv_rgba(cr, theme.fg, 0.10);
	cairo_fill(cr);
	for (k = 0; k < n; k++) {
		dv_roundrect(cr, x + w * spans[k][0], cy - TRACKH / 2.0, fmax(1, w * (spans[k][1] - spans[k][0])), TRACKH,
		             TRACKH / 2.0);
		dv_rgba(cr, theme.fg, 0.28);
		cairo_fill(cr);
	}
	mx = x + round(w * r->progress - MARKER / 2.0) + MARKER / 2.0;
	if (lit) {
		cairo_arc(cr, mx, cy, MARKER / 2.0, 0, 2 * M_PI);
		dv_rgba(cr, daylightmarker, 1);
		cairo_fill(cr);
	} else {
		dv_moon(cr, mx, cy, MARKER / 2.0, dv_moonphase(effective()), theme.fg);
	}
	addhit((DvRect){ x, cy - STRIPH / 2.0, w, STRIPH }, H_STRIP, i, 0, NULL);
	stripx[i] = x, stripw[i] = w;
	if (!hovered)
		return;
	for (k = 0; k < 2; k++) {
		double bx, by;
		DvRect b;
		int on;

		if (marks[k] < 0)
			continue;
		bx = x + arrowbox(marks[k], w, 14, 3, k == 0);
		/* hidden while the now marker stands on it */
		if (fabs(mx - (bx + 7)) < MARKER / 2.0 + 4)
			continue;
		by = cy - 8 + (k == 0 ? -2 : 2);
		b = (DvRect){ bx, by, 14, 16 };
		on = (chiprow == i && chipslot == k) || dv_in(b, px, py);
		color(cr, on ? theme.fg : fainter);
		dv_label(cr, font, k == 0 ? "↑" : "↓", DV_CAPTION, PANGO_WEIGHT_NORMAL, bx + 7,
		         by + (16 - dv_textheight(cr, font, DV_CAPTION)) / 2, 0, DV_CENTER);
		addhit(b, H_ARROW, i, k, NULL);
	}
}

/* One city. */
static void
cityrow(cairo_t *cr, int i, double x, double y, double w, double timew)
{
	City *c = &set.cities[i];
	Row r;
	const Facts *f = factsfor(c);
	double fill[3], gap = capgap(cr), ly = y + PAD - gap, nb, right, tx, tempw = 0, glyphw = 0;
	double tby, lh = labelsheight(cr, i), sh = dv_textheight(cr, font, DV_SUBTITLE);
	double capb = baseline(cr, DV_CAPTION, PANGO_WEIGHT_NORMAL), caph = dv_textheight(cr, font, DV_CAPTION);
	int hovered = hoverrow == i && dragrow < 0, picked = focusindex() == i && !addselected;
	double phasefill;
	char temp[16] = "", off[24];
	const char *glyph = "";

	rowfor(c, effective(), &r);
	phasefill = !r.ready || r.phase == PH_DAY ? 0.10 : r.phase == PH_NIGHT ? 0.035 : 0.07;
	mix(picked ? 0.15 : hovered ? phasefill + 0.05 : phasefill, fill);
	dv_roundrect(cr, x, y, w, rowh[i], DV_RADIUS);
	color(cr, fill);
	cairo_fill(cr);
	addhit((DvRect){ x, y, w, rowh[i] - PAD - TRACKH / 2.0 - STRIPH / 2.0 }, H_ROW, i, 0, NULL);

	/* the time block, on the right, centred on the labels */
	right = x + w - ROWPADX;
	{
		double hh = dv_textheight(cr, font, DV_HEADING), bh = hh + 1 + caph, by = ly + (lh - bh) / 2, mw = 0, tw;
		double b1 = by + baseline(cr, DV_HEADING, SEMIBOLD), b2 = by + hh + 1 + capb, aw, ow;
		int linehot;

		if (*r.meridiem)
			mw = width(cr, r.meridiem, DV_CAPTION, PANGO_WEIGHT_NORMAL) + XS;
		tw = width(cr, r.ready ? r.time : "--:--", DV_HEADING, SEMIBOLD);
		linehot = dv_in((DvRect){ right - tw - mw, by, tw + mw, hh }, px, py);
		color(cr, theme.fg);
		textat(cr, r.ready ? r.time : "--:--", DV_HEADING, SEMIBOLD, right - mw, b1, 0, DV_RIGHT);
		if (*r.meridiem) {
			color(cr, linehot ? theme.fg : dim);
			textat(cr, r.meridiem, DV_CAPTION, PANGO_WEIGHT_NORMAL, right, b1, 0, DV_RIGHT);
		}
		addhit((DvRect){ right - tw - mw, by, tw + mw, hh }, H_TIME, i, 0, NULL);
		if (r.ready) {
			if (set.utc)
				utcoffsetlabel(r.offset, off, sizeof off);
			else
				snprintf(off, sizeof off, "%s", r.relative);
			ow = *off ? width(cr, off, DV_CAPTION, PANGO_WEIGHT_NORMAL) : 0;
			aw = width(cr, r.abbr, DV_CAPTION, PANGO_WEIGHT_NORMAL);
			linehot = dv_in((DvRect){ right - ow - (ow ? 5 : 0) - aw, by + hh + 1, aw + ow + 5, caph }, px, py);
			if (*off) {
				color(cr, linehot ? theme.fg : fainter);
				textat(cr, off, DV_CAPTION, PANGO_WEIGHT_NORMAL, right, b2, 0, DV_RIGHT);
			}
			color(cr, linehot ? dim : fainter);
			textat(cr, r.abbr, DV_CAPTION, PANGO_WEIGHT_NORMAL, right - ow - (ow ? 5 : 0), b2, 0, DV_RIGHT);
			addhit((DvRect){ right - ow - (ow ? 5 : 0) - aw, by + hh + 1, aw + ow + 5, caph }, H_OFFSET, i, 0, NULL);
		}
		tx = right - fmax(timew, tw + mw) - XL;
	}

	/* the name, and the weather against the time column */
	nb = ly + baseline(cr, DV_SUBTITLE, SEMIBOLD);
	if (f->hasweather) {
		formattemp(f->c, useunits(), temp, sizeof temp);
		glyph = weatherglyph(f->code);
	}
	if (*glyph) {
		color(cr, dim);
		glyphw = textat(cr, glyph, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, tx, nb, 0, DV_RIGHT) + 7;
	}
	if (*temp) {
		DvRect tr;

		tempw = width(cr, temp, DV_CAPTION, PANGO_WEIGHT_NORMAL);
		tr = (DvRect){ tx - glyphw - tempw, nb - capb, tempw, caph };
		color(cr, dv_in(tr, px, py) ? theme.fg : dim);
		textat(cr, temp, DV_CAPTION, PANGO_WEIGHT_NORMAL, tx - glyphw, nb, 0, DV_RIGHT);
		addhit(tr, H_TEMP, i, 0, NULL);
		tempw += 7;
	}
	color(cr, theme.fg);
	textat(cr, c->label, DV_SUBTITLE, SEMIBOLD, x + ROWPADX, nb, fmax(1, tx - glyphw - tempw - (x + ROWPADX)),
	       DV_LEFT);
	ly += sh + 2;

	/* who's here: faces, then names; or the field that edits them */
	if (peopleedit == i) {
		DvRect fr = { x + ROWPADX, ly, tx - (x + ROWPADX), peoplefieldh(cr) };

		editbox(cr, fr, DV_CAPTION, 6, 6, peoplebuf, "Names or @github handles, comma separated");
		addhit(fr, H_PEOPLEFIELD, i, 0, NULL);
		ly += fr.h + 2;
	} else if (c->npeople) {
		double ah = fmax(15, caph), ax = x + ROWPADX, names;
		GString *s = g_string_new(NULL);
		int k;

		for (k = 0; k < c->npeople && k < 4; k++, ax += 15 - 3)
			avatar(cr, c->people[k], ax, ly + (ah - 15) / 2, 15, fill);
		ax += 3 + MD;
		for (k = 0; k < c->npeople; k++)
			g_string_append_printf(s, "%s%s", k ? ", " : "", personname(c->people[k]));
		names = tx - ax;
		color(cr, dim);
		if (names > 4)
			dv_label(cr, font, s->str, DV_CAPTION, PANGO_WEIGHT_NORMAL, ax, ly + (ah - caph) / 2, names, DV_LEFT);
		g_string_free(s, TRUE);
		ly += ah + 2;
	}

	/* the date, or the greeting in its place while hovered */
	tby = ly + capb;
	if (r.ready && hovered) {
		const char *text, *roman;
		double gw;

		greeting(c->id, r.hour, &text, &roman);
		color(cr, theme.fg);
		gw = textat(cr, text, DV_CAPTION, PANGO_WEIGHT_NORMAL, x + ROWPADX, tby, tx - (x + ROWPADX), DV_LEFT);
		if (*roman && tx - (x + ROWPADX + gw + 5) > 8) {
			color(cr, fainter);
			textat(cr, roman, DV_CAPTION, PANGO_WEIGHT_NORMAL, x + ROWPADX + gw + 5, tby,
			       tx - (x + ROWPADX + gw + 5), DV_LEFT);
		}
	} else {
		double dx = x + ROWPADX;

		color(cr, r.ready && *r.daylabel ? dim : fainter);
		dx += textat(cr, r.ready ? r.date : "…", DV_CAPTION, PANGO_WEIGHT_NORMAL, dx, tby, 0, DV_LEFT) + SM;
		if (r.ready && *r.daylabel) {
			color(cr, fainter);
			dx += textat(cr, "·", DV_CAPTION, PANGO_WEIGHT_NORMAL, dx, tby, 0, DV_LEFT) + SM;
			color(cr, dim);
			textat(cr, r.daylabel, DV_CAPTION, PANGO_WEIGHT_NORMAL, dx, tby, 0, DV_LEFT);
		}
	}

	strip(cr, i, &r, x + ROWPADX, y + rowh[i] - PAD - TRACKH / 2.0, w - 2 * ROWPADX, hovered);

	/* × and who's here, straddling the top-right corner */
	{
		double size = DV_BODYSMALL + (22 - DV_BODYSMALL) * 0.85, cx = x + w - 22 * 5 / 24.0, k;
		int removable = set.ncities > 1;

		for (k = 0; k < 2; k++) {
			double bx = cx - (k == 1 && removable ? size + 5 : 0);
			DvRect b = { bx - size / 2, y - size / 2, size, size };
			int isremove = k == 0, on = dv_in(b, px, py), line;
			double c1[3], c2[3];

			if (isremove && !removable)
				continue;
			if (!isremove && peopleedit == i)
				continue;
			if (!hovered && !on)
				continue;
			mix(on ? 0.24 : 0.14, c1);
			mix(on ? 0.65 : 0.35, c2);
			cairo_arc(cr, bx, y, size / 2, 0, 2 * M_PI);
			color(cr, c1);
			cairo_fill(cr);
			cairo_arc(cr, bx, y, size / 2 - 0.5, 0, 2 * M_PI);
			color(cr, c2);
			cairo_set_line_width(cr, 1);
			cairo_stroke(cr);
			line = isremove ? DV_BODYSMALL : DV_CAPTION;
			color(cr, on ? theme.fg : dim);
			dv_label(cr, font, isremove ? "×" : GL_PEOPLE, line, PANGO_WEIGHT_NORMAL, bx,
			         y - dv_textheight(cr, font, line) / 2, 0, DV_CENTER);
			addhit(b, isremove ? H_REMOVE : H_PEOPLE, i, 0, isremove ? "Remove" : "Who's here");
		}
	}
}

/* --------------------------------------------------------------- layout */

/* Model.rowsPassed and dragTargetFor: rows aren't one height, so each is
 * measured by its own pitch; past 0.6 of a row the target moves. */
static double
rowspassed(int from, double offset)
{
	int step = offset < 0 ? -1 : 1, i, passed = 0;
	double left = fabs(offset);

	for (i = from + step; i >= 0 && i < set.ncities; i += step) {
		if (left < pitches[i])
			return step * (passed + left / pitches[i]);
		left -= pitches[i];
		passed++;
	}
	return step * (passed + left / pitches[from]);
}

static int
dragtargetfor(void)
{
	double raw = rowspassed(dragrow, dragoffset);
	int held = dragtarget < 0 ? 0 : dragtarget - dragrow;
	int next = fabs(raw - held) >= 0.6 ? (int)lround(raw) : held;

	return MAX(0, MIN(set.ncities - 1, dragrow + next));
}

/* The rows the dragged one has passed step aside by its pitch. */
static void
shiftrows(void)
{
	int i;

	for (i = 0; i < set.ncities; i++) {
		double target = 0;

		if (i == dragrow)
			continue;
		if (dragrow >= 0 && dragrow < dragtarget && i > dragrow && i <= dragtarget)
			target = -pitches[dragrow];
		else if (dragrow >= 0 && dragrow > dragtarget && i >= dragtarget && i < dragrow)
			target = pitches[dragrow];
		if (target != shownto[i]) {
			int k;

			for (k = 0; k < set.ncities; k++)
				shownfrom[k] = shown[k];
			shownto[i] = target;
			clock_gettime(CLOCK_MONOTONIC, &shiftstart);
			animate();
		}
	}
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy - scrolly, h, timew = timecolumn(cr);
	int i, order[MAXCITIES], n = 0;

	nhits = 0;
	y += hero(cr, y, draw) + PANELGAP;
	if (globeview) {
		hoverrow = -1;
		y += bigglobe(cr, y, draw);
		return y - (oy - scrolly);
	}
	if (searching == S_HERE)
		y += search(cr, y, S_HERE, draw) + PANELGAP;
	for (i = 0; i < set.ncities; i++) {
		rowh[i] = rowheight(cr, i);
		rowy[i] = y;
		pitches[i] = rowh[i] + MD;
		y += rowh[i] + MD;
	}
	if (set.ncities)
		y -= MD;
	y += PANELGAP;
	addy = y - (oy - scrolly);
	h = addh = search(cr, y, S_ADD, draw);
	if (draw) {
		/* the hovered row, from where the rows really are */
		hoverrow = -1;
		for (i = 0; i < set.ncities; i++) {
			double sy = rowy[i] + (i == dragrow ? dragoffset : shown[i]);

			if (px >= ox - 12 && px < ox + contentw + 12 && py >= sy - 12 && py < sy + rowh[i] && py >= oy
			    && py < oy + viewh)
				hoverrow = i;
		}
		/* the dragged row last, on top */
		for (i = 0; i < set.ncities; i++)
			if (i != dragrow)
				order[n++] = i;
		if (dragrow >= 0)
			order[n++] = dragrow;
		for (i = 0; i < n; i++) {
			int k = order[i];
			double sy = rowy[k] + (k == dragrow ? dragoffset : shown[k]);

			if (k == dragrow)
				cairo_push_group(cr);
			cityrow(cr, k, ox, sy, contentw, timew);
			if (k == dragrow) {
				cairo_pop_group_to_source(cr);
				cairo_paint_with_alpha(cr, 0.9);
			}
		}
	}
	return y + h - (oy - scrolly);
}

/* ------------------------------------------------------------------ drawing */

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h;

	double was = contenth;

	contenth = ceil(layout(cr, 0));
	viewh = fmin(contenth, maxcontenth);
	scrolly = fmax(0, fmin(scrolly, contenth - viewh));
	/* the results arrive over a while after the search opens: follow them */
	if (searching == S_ADD && contenth != was && contenth > viewh)
		scrollto_(contenth - viewh);
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	h = (int)viewh + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	if (h != winh) {
		winh = h;
		if (!wl) {
			XResizeWindow(dpy, win, dv_pixels(winw, xk), dv_pixels(winh, xk));
			dv_xresize(surface, winw, winh);
		}
	}
}

static void
tooltip(cairo_t *cr)
{
	Hit *h;
	double y;
	int i;

	/* a sunrise or sunset chip, shown until clicked again */
	for (i = 0; chiprow >= 0 && i < nhits; i++) {
		if (hits[i].kind == H_ARROW && hits[i].index == chiprow && hits[i].slot == chipslot) {
			Row r;
			const Facts *f = factsfor(&set.cities[chiprow]);
			SunTimes s;
			char t[16], mer[8], text[48];
			int m;

			rowfor(&set.cities[chiprow], effective(), &r);
			if (!f->haspos || !r.ready)
				break;
			suntimes(f->lat, f->lon, localmidnight(effective(), r.offset) + 43200000, r.offset, &s);
			m = (int)lround(chipslot ? s.set : s.rise);
			m = ((m % 1440) + 1440) % 1440;
			formattime(m / 60, m % 60, use24(), t, sizeof t, mer, sizeof mer);
			snprintf(text, sizeof text, "%s %s%s%s", chipslot ? "Sunset" : "Sunrise", t, *mer ? " " : "", mer);
			dv_tooltip(cr, &theme, font, text, hits[i].r.x + hits[i].r.w / 2, hits[i].r.y + hits[i].r.h + 4, 4,
			           winw - 4);
			break;
		}
	}
	if (tiphit < 0 || tiphit >= nhits || !hits[tiphit].tip || tipid || !dv_in(hits[tiphit].r, px, py))
		return;
	h = &hits[tiphit];
	y = h->r.y + h->r.h + 4;
	if (y + 28 > winh - 4)
		y = h->r.y - 4 - (dv_textheight(cr, font, DV_BODYSMALL) + 2 * DV_PADY + 2);
	dv_tooltip(cr, &theme, font, h->tip, h->r.x + h->r.w / 2, y, 4, winw - 4);
}

static gboolean redrawnow(gpointer data);

static void
draw(void)
{
	cairo_t *cr;

	resize();
	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, winw, winh))) {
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
	dv_roundrect(cr, 0, 0, winw, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	cairo_save(cr);
	cairo_rectangle(cr, DV_POPUPBORDER, oy, winw - 2 * DV_POPUPBORDER, viewh);
	cairo_clip(cr);
	layout(cr, 1);
	cairo_restore(cr);
	dv_roundrect(cr, 1, 1, winw - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);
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

/* What the fetcher found: places, weather, faces, the zone catalogue. */
static void
changed(void)
{
	if (spinpending)
		startspin();
	redraw();
}

/* ---------------------------------------------------------------- actions */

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

/* The minutes, at each one's start. */
static gboolean
tick(gpointer data)
{
	nowms = g_get_real_time() / 1000;
	tickid = g_timeout_add(60000 - nowms % 60000 + 20, tick, NULL);
	redraw();
	return G_SOURCE_REMOVE;
}

static gboolean
weatherdue(gpointer data)
{
	fetchfacts();
	return G_SOURCE_CONTINUE;
}

/* The big globe and back; it opens on the city the cursor's on. */
static void
showglobe(int on)
{
	double lat, lon;

	if (on == globeview)
		return;
	globeview = on;
	globedrag = addselected = 0;
	scrolly = scrolling = 0;
	chiprow = peopleedit = -1;
	if (on)
		stopsearch();
	if (on && focusplace(&lat, &lon))
		turnto(lat, lon);
}

static void
focuson(int i)
{
	double lat, lon;

	addselected = 0;
	if (i >= 0 && i < set.ncities)
		factskey(&set.cities[i], focuskey, sizeof focuskey);
	else
		*focuskey = '\0';
	if (focusplace(&lat, &lon))
		turnto(lat, lon);
}

/* Up and down walk home, each city, then "Add a city", wrapping round. */
static void
movefocus(int step)
{
	int n = set.ncities, at = addselected ? n : focusindex(), count = n + 2;
	int next = (((at + 1 + step) % count) + count) % count - 1;

	if (globeview) {   /* home and the cities; nothing to scroll, or add */
		count = n + 1;
		focuson((((at + 1 + step) % count) + count) % count - 1);
		return;
	}
	if (next == n) {
		addselected = 1;
		scrollinto(addy, addh);
		return;
	}
	focuson(next);
	if (next >= 0)
		scrollinto(rowy[next] - (oy - scrolly), rowh[next]);
	else
		scrollto_(0);
}

static gboolean
scrubdone(gpointer data)
{
	scrubid = 0;
	scrub = 0;
	redraw();
	return G_SOURCE_REMOVE;
}

/* Measured against the unscrubbed present, so a drag can't drift. */
static void
scrubto(int i, double x)
{
	Row r;

	rowfor(&set.cities[i], nowms, &r);
	if (r.ready && stripw[i] > 0)
		scrub = scrubdelta((x - stripx[i]) / stripw[i], r.hour * 60 + r.minute);
}

static void
startpeople(int i)
{
	if (i < 0 || i >= set.ncities)
		return;
	searching = S_NONE;
	peopleedit = i;
	peopletext(&set.cities[i], peoplebuf, sizeof peoplebuf);
}

static void
finishpeople(void)
{
	if (peopleedit < 0)
		return;
	setpeople(peopleedit, peoplebuf);
	peopleedit = -1;
	fetchprofiles();
}

/* The cursor's city goes, and the cursor lands on the one taking its place. */
static void
deletefocused(void)
{
	int at = focusindex();

	if (addselected || at < 0 || set.ncities < 2)
		return;
	removecityat(at);
	focuson(MIN(at, set.ncities - 1));
}

static void
removeat(int i)
{
	int at = focusindex();

	removecityat(i);
	if (at == i)
		*focuskey = '\0';
	if (chiprow == i)
		chiprow = -1;
}

/* Text typed into a field: UTF-8, from what XLookupString gives (Latin-1), or
 * as it comes under Wayland. */
static void
typed(char *buf, size_t size, const char *text, int len)
{
	char *u;

	if (len <= 0 || (unsigned char)text[0] < 0x20 || text[0] == 0x7f)
		return;
	u = wl ? g_utf8_make_valid(text, len) : g_convert(text, len, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
	if (u && strlen(buf) + strlen(u) < size)
		strcat(buf, u);
	g_free(u);
}

static void
backspace(char *buf)
{
	char *end = buf + strlen(buf);

	if (end > buf)
		*g_utf8_prev_char(end) = '\0';
}

static void
paste(char *buf, size_t size)
{
	char *out = NULL, *nl;

	if (!g_spawn_command_line_sync("xsel --clipboard --output", &out, NULL, NULL, NULL) || !out)
		return;
	if ((nl = strpbrk(out, "\r\n")))
		*nl = '\0';
	if (g_utf8_validate(out, -1, NULL) && strlen(buf) + strlen(out) < size)
		strcat(buf, out);
	g_free(out);
}

static void
fieldkey(char *buf, size_t size, KeySym sym, unsigned int state, const char *text, int len)
{
	if ((state & ControlMask) && (sym == XK_v || sym == XK_V))
		paste(buf, size);
	else if ((state & ControlMask) && (sym == XK_u || sym == XK_U))
		*buf = '\0';
	else if (sym == XK_BackSpace)
		backspace(buf);
	else if (!(state & ControlMask))
		typed(buf, size, text, len);
}

/* A key, with its text (len bytes, Latin-1 on X, UTF-8 under Wayland) and
 * the modifiers as X's mask. */
static void
keyact(KeySym sym, const char *text, int len, unsigned int state)
{
	if (peopleedit >= 0) {
		if (sym == XK_Escape)
			peopleedit = -1;
		else if (sym == XK_Return || sym == XK_KP_Enter)
			finishpeople();
		else
			fieldkey(peoplebuf, sizeof peoplebuf, sym, state, text, len);
		redraw();
		return;
	}
	if (searching) {
		findmatches();
		if (sym == XK_Escape)
			stopsearch();
		else if (sym == XK_Return || sym == XK_KP_Enter)
			pick(MIN(selected, nmatches - 1));
		else if (sym == XK_Up)
			selected = nmatches ? (selected + nmatches - 1) % nmatches : 0;
		else if (sym == XK_Down || sym == XK_Tab)
			selected = nmatches ? (selected + 1) % nmatches : 0;
		else {
			fieldkey(query, sizeof query, sym, state, text, len);
			selected = 0;
			fetchplaces(query);
		}
		redraw();
		return;
	}
	switch (sym) {
	case XK_Escape:
		if (scrub != 0) {
			if (scrubid)
				g_source_remove(scrubid), scrubid = 0;
			scrub = 0;
		} else if (globeview) {
			showglobe(0);
		} else {
			quit();
		}
		break;
	case XK_Down: case XK_j: movefocus(1); break;
	case XK_Up: case XK_k: movefocus(-1); break;
	/* left and right move the clocks an hour, held until Escape */
	case XK_Left: case XK_h: case XK_Right: case XK_l:
		if (scrubid)
			g_source_remove(scrubid), scrubid = 0;
		scrub = round(scrub) + (sym == XK_Left || sym == XK_h ? -60 : 60);
		break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (addselected)
			startsearch(S_ADD);
		else if (sym == XK_space)
			showglobe(!globeview);
		break;
	case XK_Tab: movefocus(1); break;
	case XK_ISO_Left_Tab: movefocus(-1); break;
	case XK_Delete: case XK_x: case XK_X: deletefocused(); break;
	case XK_r: case XK_R: fetchfacts(); break;
	case XK_t: case XK_T:
		if (state & Mod1Mask)
			set.units = useunits() == 'C' ? 'F' : 'C';
		else
			set.hour24 = !use24();
		settingswrite();
		break;
	case XK_plus: case XK_KP_Add: case XK_a: showglobe(0); startsearch(S_ADD); break;
	case XK_w: showglobe(0); startsearch(S_HERE); break;
	case XK_p:
		if (focusindex() >= 0)
			showglobe(0), startpeople(focusindex());
		break;
	}
	redraw();
}

static void
keypress(XKeyEvent *e)
{
	char text[16];
	KeySym sym;
	int len = XLookupString(e, text, sizeof text - 1, &sym, NULL);

	if (dv_xlevelkey(e))
		return;
	text[len > 0 ? len : 0] = '\0';
	keyact(sym, text, len > 0 ? len : 0, e->state);
}

static gboolean
showtip(gpointer data)
{
	tipid = 0;
	redraw();
	return G_SOURCE_REMOVE;
}

static void
motion(double x, double y)
{
	int i = hitat(x, y);

	px = x, py = y;
	if (globedrag) {   /* the point held stays under the pointer, near the middle */
		double turn = 180 / M_PI / (globesize / 2.0);

		spin -= (x - dragx) * turn;
		tilt = fmax(-maxtilt, fmin(maxtilt, tilt + (y - dragy) * turn));
		dragx = x, dragy = y;
	} else if (pressrow >= 0 && globeview) {
		;   /* a city on the globe: only clicked */
	} else if (pressrow >= 0) {
		double dy = y - pressy;

		if (!armed && fabs(dy) >= 4) {
			armed = 1;
			dragrow = dragtarget = pressrow;
			chiprow = -1;
		}
		if (armed) {
			dragoffset = dy;
			dragtarget = dragtargetfor();
			shiftrows();
		}
	} else if (scrubrow >= 0) {
		scrubto(scrubrow, x);
	} else if (i >= 0 && searching && hits[i].kind == H_MATCH) {
		selected = hits[i].index; /* only movement moves the selection */
	}
	if (i != tiphit) {
		tiphit = i;
		if (tipid)
			g_source_remove(tipid);
		tipid = i >= 0 && hits[i].tip ? g_timeout_add(tooltipms, showtip, NULL) : 0;
	}
	if (hoverrow >= 0 && chiprow >= 0 && chiprow != hoverrow)
		chiprow = -1;
	redraw();
}

/* A button at x, y on the card, at time ms. */
static void
press(int x, int y, unsigned int button, unsigned long time)
{
	int i, chipat = chiprow * 2 + chipslot;

	if (moving)
		return;
	if (x < 0 || y < 0 || x >= winw || y >= winh) {
		quit();
		return;
	}
	i = hitat(x, y);
	if (button == Button4 || button == Button5) {
		scrolling = 0;
		scrolly = fmax(0, fmin(contenth - viewh, scrolly + (button == Button4 ? -40 : 40)));
		redraw();
		return;
	}
	if (button != Button1)
		return;
	/* leaving the people field keeps what was typed, as Return does */
	if (peopleedit >= 0 && (i < 0 || hits[i].kind != H_PEOPLEFIELD))
		finishpeople();
	if (i < 0) {
		redraw();
		return;
	}
	switch (hits[i].kind) {
	case H_GLOBE:
		showglobe(!globeview);
		break;
	case H_BIGGLOBE:
		globedrag = 1, spinms = 0;
		dragx = x, dragy = y;
		break;
	case H_CAPTION:
		if (globeview && focusindex() < 0)
			showglobe(0);
		if (focusindex() >= 0)
			focuson(-1);
		else if (searching == S_HERE)
			stopsearch();
		else
			startsearch(S_HERE);
		break;
	case H_ROW:
		pressrow = hits[i].index, pressy = y, armed = 0;
		break;
	case H_STRIP:
		if (scrubid)
			g_source_remove(scrubid), scrubid = 0;
		scrubrow = hits[i].index;
		scrubto(scrubrow, x);
		break;
	case H_ARROW:
		chiprow = chipat == hits[i].index * 2 + hits[i].slot ? -1 : hits[i].index;
		chipslot = hits[i].slot;
		break;
	case H_TEMP:
		set.units = useunits() == 'C' ? 'F' : 'C';
		settingswrite();
		chiprow = -1;
		break;
	case H_TIME:
		set.hour24 = !use24();
		settingswrite();
		chiprow = -1;
		break;
	case H_OFFSET:
		set.utc = !set.utc;
		settingswrite();
		chiprow = -1;
		break;
	case H_REMOVE: removeat(hits[i].index); break;
	case H_PEOPLE: startpeople(hits[i].index); break;
	case H_ADD: startsearch(S_ADD); break;
	case H_CLOSE: stopsearch(); break;
	case H_MATCH: pick(hits[i].index); break;
	}
	if (hits[i].kind != H_ARROW && hits[i].kind != H_STRIP && chiprow * 2 + chipslot == chipat)
		chiprow = -1;
	redraw();
}

static void
release(unsigned int button)
{
	if (button != Button1)
		return;
	globedrag = 0;
	if (pressrow >= 0) {
		if (armed) {
			int k;
			double off = 0;

			/* glide into the slot, then commit */
			if (dragtarget < dragrow)
				for (k = dragrow - 1; k >= dragtarget; k--)
					off -= pitches[k];
			else
				for (k = dragrow + 1; k <= dragtarget; k++)
					off += pitches[k];
			dropfrom = dragoffset, dropto = off, dropping = 1;
			clock_gettime(CLOCK_MONOTONIC, &dropstart);
			animate();
		} else {
			focuson(pressrow);
		}
		pressrow = -1, armed = 0;
	}
	if (scrubrow >= 0) {
		scrubrow = -1;
		if (scrubid)
			g_source_remove(scrubid);
		scrubid = g_timeout_add(scrubhold, scrubdone, NULL);
	}
	redraw();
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
		if (!moving)
			keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button, ev->xbutton.time);
		break;
	case ButtonRelease:
		release(ev->xbutton.button);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		if (pressrow < 0 && scrubrow < 0 && !globedrag) {
			px = py = -1;
			hoverrow = -1;
			chiprow = -1;
			redraw();
		}
		break;
	}
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

static char *
landpath(const char *argv0)
{
	char *self = g_file_read_link("/proc/self/exe", NULL), *dir = g_path_get_dirname(self ? self : argv0);
	char *path = g_build_filename(dir, "world.json", NULL);

	g_free(dir);
	g_free(self);
	return path;
}

/* ------------------------------------------------------------------ Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	int x;

	if (!w || !h)
		quit(); /* its output went away */
	if (!anchorset)
		anchor = w / 2;
	x = anchor - winw / 2;
	if (x > w - winw - edge)
		x = w - winw - edge;
	if (x < edge)
		x = edge;
	winx = x;
	winy = barheight + bargap;
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		if (!moving)
			keyact(e->sym, e->text, strlen(e->text), e->mods);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button, g_get_monotonic_time() / 1000);
		break;
	case DV_WRELEASE:
		release(e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		if (pressrow < 0 && scrubrow < 0 && !globedrag) {
			px = py = -1;
			hoverrow = -1;
			chiprow = -1;
			redraw();
		}
		break;
	}
}

static int
wmain(void)
{
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	winw = contentw + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	winh = 100;
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-elsewhen", wconfigure, NULL);
	tick(NULL);
	g_timeout_add_seconds(weatherpoll, weatherdue, NULL);
	fetchfacts();
	fetchprofiles();
	startspin();
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
	int i, xarg = -1, rx, ry, wx, wy, mx, my, mw, mh;
	unsigned int mask;
	Window dummy;
	char *path;

	setlocale(LC_ALL, "");
	for (i = 1; i < argc; i++) {
		if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: sxn-elsewhen [x]\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-elsewhen: can't open the Wayland display\n", stderr);
			return 1;
		}
	} else if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-elsewhen: can't open the display\n", stderr);
		return 1;
	}
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	for (i = 0; i < 3; i++)
		dim[i] = theme.fg[i] / 1.55, fainter[i] = theme.fg[i] / 2.1;
	faces = g_hash_table_new(g_str_hash, g_str_equal);
	path = landpath(argv[0]);
	landload(path);
	g_free(path);

	readlocalzone();
	settingsread();
	seedfirstrun();
	nowms = g_get_real_time() / 1000;
	fetchinit(changed, weatherttl);
	if (wl) {
		anchorset = xarg >= 0 || barx;
		anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : 0;
		return wmain();
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	root = RootWindow(dpy, screen);

	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	anchor = (int)((xarg >= 0 ? xarg : barx ? atoi(barx) : rx) / xk); /* on the root: pixels */
	winw = contentw + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	winx = anchor - winw / 2;
	if (winx > mx + mw - winw - edge)
		winx = mx + mw - winw - edge;
	if (winx < mx + edge)
		winx = mx + edge;
	winy = my + barheight + bargap;
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	dv_xvisual(dpy, screen, &vis);
	winh = 100;
	win = dv_xpopup(dpy, screen, &vis, winx, winy, winw, winh, xk, "sxn-elsewhen", "DROPDOWN_MENU");
	surface = dv_xsurface(dpy, win, vis.visual, winw, winh, xk);
	resize();
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask
	             | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	XMapRaised(dpy, win);
	XFlush(dpy);
	if (!(dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None)
	      & DV_GRABKEYBOARD)) {
		fputs("sxn-elsewhen: can't take the keyboard\n", stderr);
		return 1;
	}
	dv_xwatch(dpy, xevent, NULL);
	tick(NULL);
	g_timeout_add_seconds(weatherpoll, weatherdue, NULL);
	fetchfacts();
	fetchprofiles();
	startspin();
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
