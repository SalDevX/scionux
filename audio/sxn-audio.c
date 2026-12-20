/* sxn-audio: the audio panel, dropping
 * from the bar under the speaker.
 *
 *   sxn-audio [--demo] [x]
 *
 * x is where along the bar to open (sxn-bar passes SXN_BAR_X); without
 * either, under the pointer. --demo shows invented devices (demo.c,
 * SXN_AUDIODEMO picks a start) and changes nothing real. Escape or a click
 * outside closes it.
 *
 * The hero (the speaker, the level's name, a switch muting everything), the
 * output's slider with its live level and the devices to play through, the
 * input's slider with its level and the devices to record from, the apps
 * playing, each with its slider (to 150%) and level, and the apps
 * recording. A device or an app opens its details (its chevron, a right
 * click, Tab): a device's own level and mute, its balance, its port, its
 * card's profile (a Bluetooth codec, or the headset's microphone) and its
 * format; an app's balance and the device it plays to or records from.
 *
 * Keys: j/k walk everything in order, h/l move the slider the cursor is on
 * (with Alt or Shift a fine step) and open or close a device, 0 to 9 set a
 * level in tens (0 is 100%), Enter or Space acts (picks a device or a
 * choice, mutes on a slider, centres a balance), m mutes, Tab opens or
 * closes the details. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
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
#include "audio.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

/* the glyphs */
#define GL_MUTED      "\U0000eee8"
#define GL_HEADPHONES "\U000f02cb"
#define GL_VOLHIGH    "\U0000f028"
#define GL_VOLMID     "\U0000f027"
#define GL_VOLLOW     "\U0000f026"
#define GL_STREAMON   "\U000f057e"
#define GL_STREAMOFF  "\U000f075f"
#define GL_MIC        "\U000f036c"
#define GL_MICOFF     "\U000f036d"
#define GL_BALANCE    "\U000f05d1"
#define GL_PICKED     "\U000f043e"
#define GL_UNPICKED   "\U000f043d"
#define GL_OPEN       "⌄"
#define GL_CLOSED     "›"
static const char *devglyphs[] = { "\U000f04c3", GL_HEADPHONES, "\U000f00af", "\U000f0379", "\U000f036c",
                                   "\U000f0100" };

Audio au;
int levels;
static const Backend *backend;

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, anchor;
static double ox, oy, cw;             /* the content's corner and width */
static double px = -1, py = -1;       /* the pointer, in the window */
static double scroll, contenth;       /* the column scrolls past maxheight */
static guint redrawid;

/* the label column: past a row's 22px glyph */
#define LX (ox + 6 + 22 + 8)

/* Wayland: a surface over the output, the card drawn in its rectangle at
 * winx, winy, so that a click outside it is seen and closes it */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset;

/* the players, from sxn-media's daemon: whose app a stream is, and which
 * one is active (the bar's) */
static DvMedia media;
static Atom mediaatom;

/* what can be pointed at or walked to, as drawn last */
enum {
	H_SWITCH,                              /* the hero's: mutes everything */
	H_VOL,                                 /* the default output's or input's slider */
	H_DEV, H_DEVOPEN,                      /* a device's row (picks it), its chevron */
	H_DEVVOL, H_DEVMUTE, H_DEVBAL,         /* in its details: its own level, its balance */
	H_PORT, H_PROFILE,                     /* and its choices */
	H_APP, H_APPMUTE, H_APPVOL, H_APPOPEN, /* an app's row, its mute, slider and chevron */
	H_APPBAL, H_APPDEV,                    /* in its details: its balance, the device it uses */
};

/* What a control is: its kind, its side (OUT or IN), the device's or app's
 * index on the server, and a choice (a port's or a profile's place, a
 * device's index on the server). The cursor is one, so it stays on its
 * control while the lists change. */
typedef struct {
	int kind, io;
	unsigned id;
	int sub;
} Key;

typedef struct {
	DvRect r, s;     /* where it takes the pointer; a slider's own track */
	Key k;           /* what it is */
	Key stop;        /* the cursor's place it belongs to */
	const char *tip;
} Hit;

#define MAXHITS 512
static Hit hits[MAXHITS];
static int nhits;

/* the cursor's places, top to bottom, as drawn last; the cursor, and its
 * place among them, for when its control goes away */
static Key stops[MAXHITS];
static int nstops, curpos, curfound, cursoron;
static Key cur = { H_VOL, OUT, 0, 0 };
static DvRect cursorbox;              /* where the cursor was drawn, to keep in view */

/* the details opened: "d0:<name>" a device's (by name, so it stays open
 * through a profile change, which makes the device anew), "a1:<index>" an
 * app's */
static char opened[64][264];
static int nopened;
/* the row whose details just opened, and where they were drawn, to scroll
 * them into view once */
static Key revealing = { -1, 0, 0, 0 };
static DvRect revealbox;

/* a slider being dragged, and the value it shows */
static int dragging;
static Key drag;
static double dragvalue;

/* each level's width and fill as drawn (the output's, the input's, then
 * the apps'), so it redraws only when its bar would move a pixel */
static struct { double w, px; } drawn[2 + MAXSTREAMS];

static int tiphit = -1;
static guint tipid;

/* ------------------------------------------------------------------ model */

static Key
key(int kind, int io, unsigned id, int sub)
{
	return (Key){ kind, io, id, sub };
}

static int
same(Key a, Key b)
{
	return a.kind == b.kind && a.io == b.io && a.id == b.id && a.sub == b.sub;
}

static double
clamp(double v, double lo, double hi)
{
	return fmax(lo, fmin(hi, v));
}

static int
pct(double v)
{
	return (int)round(v * 100);
}

static int
devat(int io, unsigned id)
{
	int i;

	for (i = 0; i < au.ndevs[io]; i++)
		if (au.devs[io][i].index == id)
			return i;
	return -1;
}

static int
appat(int io, unsigned id)
{
	int i;

	for (i = 0; i < au.napps[io]; i++)
		if (au.apps[io][i].index == id)
			return i;
	return -1;
}

static int
has(int io)
{
	return au.ready && au.def[io] >= 0;
}

static int
anyaudible(void)
{
	return (has(OUT) && !au.muted[OUT]) || (has(IN) && !au.muted[IN]);
}

/* what a slider shows: the value it's being dragged to, else the model's */
static double
shown(int kind, int io, unsigned id, double v)
{
	return dragging && drag.kind == kind && drag.io == io && drag.id == id ? dragvalue : v;
}

/* The level's name: bands wide enough that small tweaks don't
 * rename the room you're in */
static const char *
volumename(double v, int muted)
{
	int p = pct(v);

	if (muted)
		return "Muted";
	if (p == 0)
		return "Silenced";
	if (p >= 100)
		return "Concert hall";
	if (p >= 85)
		return "Party mode";
	if (p >= 70)
		return "Cranked up";
	if (p >= 50)
		return "Steady groove";
	if (p >= 30)
		return "Easy listening";
	if (p >= 15)
		return "Murmur";
	return "Whisper";
}

static const char *
outputglyph(void)
{
	double v = shown(H_VOL, OUT, 0, au.vol[OUT]);

	if (!has(OUT))
		return GL_MUTED;
	if (au.devs[OUT][au.def[OUT]].kind == DEV_HEADPHONES)
		return GL_HEADPHONES;
	if (au.muted[OUT])
		return GL_MUTED;
	return v >= 0.67 ? GL_VOLHIGH : v >= 0.34 ? GL_VOLMID : v > 0 ? GL_VOLLOW : GL_MUTED;
}

/* the row a control belongs to: a device's or an app's, or itself */
static Key
rowof(Key k)
{
	switch (k.kind) {
	case H_DEV: case H_DEVOPEN: case H_DEVVOL: case H_DEVMUTE: case H_DEVBAL: case H_PORT: case H_PROFILE:
		return key(H_DEV, k.io, k.id, 0);
	case H_APP: case H_APPMUTE: case H_APPVOL: case H_APPOPEN: case H_APPBAL: case H_APPDEV:
		return key(H_APP, k.io, k.id, 0);
	}
	return k;
}

static void
openname(char *out, size_t size, Key row)
{
	int i;

	if (row.kind == H_DEV && (i = devat(row.io, row.id)) >= 0)
		snprintf(out, size, "d%d:%s", row.io, au.devs[row.io][i].name);
	else
		snprintf(out, size, "a%d:%u", row.io, row.id);
}

static int
isopen(Key row)
{
	char name[264];
	int i;

	openname(name, sizeof name, row);
	for (i = 0; i < nopened; i++)
		if (!strcmp(opened[i], name))
			return 1;
	return 0;
}

static void
setopen(Key k, int open)
{
	Key row = rowof(k);
	char name[264];
	int i;

	if (row.kind != H_DEV && row.kind != H_APP)
		return;
	openname(name, sizeof name, row);
	for (i = 0; i < nopened; i++)
		if (!strcmp(opened[i], name)) {
			if (!open) {
				memmove(opened[i], opened[i + 1], (nopened - i - 1) * sizeof opened[0]);
				nopened--;
			}
			return;
		}
	if (open && nopened < (int)LENGTH(opened)) {
		snprintf(opened[nopened++], sizeof opened[0], "%s", name);
		revealing = row;
	}
}

static void
toggleopen(Key k)
{
	setopen(k, !isopen(rowof(k)));
}

/* sliders: the ones dragged, the ones a key or the wheel moves (an app's
 * row moves its slider), and the balances among them */
static int
isdrag(int kind)
{
	return kind == H_VOL || kind == H_DEVVOL || kind == H_APPVOL || kind == H_DEVBAL || kind == H_APPBAL;
}

static int
isslider(int kind)
{
	return isdrag(kind) || kind == H_APP;
}

static int
isbalance(int kind)
{
	return kind == H_DEVBAL || kind == H_APPBAL;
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
addhit(DvRect r, DvRect s, Key k, Key stop, const char *tip)
{
	if (nhits < MAXHITS)
		hits[nhits++] = (Hit){ r, s, k, stop, tip };
}

/* A place for the cursor, in order down the card: says whether the
 * cursor is on it. Only while drawing. */
static int
stop(Key k, DvRect r)
{
	if (nstops < MAXHITS)
		stops[nstops++] = k;
	if (!same(k, cur))
		return 0;
	curfound = 1;
	curpos = nstops - 1;
	if (!cursoron)
		return 0;
	cursorbox = r;
	return 1;
}

/* a slider, dimmed when muted */
static void
slider(cairo_t *cr, DvRect s, double progress, int ticks, int dim, int hot)
{
	if (dim)
		cairo_push_group(cr);
	dv_sliderticks(cr, &theme, s, progress, hot, ticks);
	if (dim) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.5);
	}
}

/* How full a level's bar is: the peak on PulseAudio's cube-root curve, as
 * a slider would set it, so quiet sound still shows. */
static double
fullness(double peak)
{
	return peak < 0 ? 0 : cbrt(clamp(peak, 0, 1));
}

/* A live level under a slider, inset like its track, in the urgent colour
 * at full scale (clipping). id says which, for peakchanged(). */
static void
meter(cairo_t *cr, DvRect s, double y, double peak, int dim, int id)
{
	double mx = s.x + 7, mw = s.w - 14, f = fullness(peak);

	if (dim)
		cairo_push_group(cr);
	dv_meter(cr, &theme, mx, y, mw, 4, f, peak >= 0.999);
	if (dim) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.35);
	}
	drawn[id].w = mw;
	drawn[id].px = round(mw * f);
}

/* a glyph to click: filled under the pointer, dimmed when off */
static void
glyphbutton(cairo_t *cr, DvRect r, const char *glyph, int dim)
{
	double gh = dv_textheight(cr, font, DV_TITLE);

	if (dv_in(r, px, py))
		dv_box(cr, r, DV_RADIUS, theme.fg, DV_FILLHOT, 0);
	dv_rgba(cr, theme.fg, dim ? 0.5 : 1);
	dv_label(cr, font, glyph, DV_TITLE, PANGO_WEIGHT_NORMAL, round(r.x + r.w / 2), round(r.y + (r.h - gh) / 2), 0,
	         DV_CENTER);
}

/* a row's chevron, opening its details: dimmed until it's pointed at or open */
static void
chevron(cairo_t *cr, DvRect r, int open)
{
	double gh = dv_textheight(cr, font, DV_TITLE);
	int hot = dv_in(r, px, py);

	if (hot)
		dv_box(cr, r, DV_RADIUS, theme.fg, DV_FILLHOT, 0);
	if (hot || open)
		dv_rgba(cr, theme.fg, 1);
	else
		dv_darker(cr, theme.fg, 1.5, 1);
	dv_label(cr, font, open ? GL_OPEN : GL_CLOSED, DV_TITLE, PANGO_WEIGHT_NORMAL, round(r.x + r.w / 2),
	         round(r.y + (r.h - gh) / 2), 0, DV_CENTER);
}

static double
hero(cairo_t *cr, double y, int draw)
{
	double sw, sh, h;

	dv_switchsize(22, 6, &sw, &sh);
	h = dv_hero(cr, &theme, font, ox, y, cw, outputglyph(), theme.fg, au.muted[OUT] ? 0.5 : 1, "Audio",
	            volumename(shown(H_VOL, OUT, 0, au.vol[OUT]), au.muted[OUT]), NULL, 1, sw, sh, draw);
	if (draw) {
		DvRect r = { ox + cw - sw, y + (h - sh) / 2, sw, sh };
		Key k = key(H_SWITCH, OUT, 0, 0);

		dv_switch(cr, &theme, r.x, r.y, 22, 6, anyaudible(), stop(k, r) ? DV_HOT : 0);
		addhit(r, r, k, k, anyaudible() ? "Mute" : "Unmute");
	}
	return h;
}

/* The section's header, with the level on the right. */
static double
sectionhead(cairo_t *cr, double y, const char *title, const char *level, int dim, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), lh = dv_textheight(cr, font, DV_CAPTION);
	double h = fmax(headh, lh);

	if (draw) {
		dv_header(cr, &theme, font, title, ox, y + (h - headh) / 2);
		dv_darker(cr, theme.fg, 1.4, dim ? 0.5 : 1);
		dv_label(cr, font, level, DV_CAPTION, PANGO_WEIGHT_BOLD, ox + cw - 6, y + (h - lh) / 2, 0, DV_RIGHT);
	}
	return h;
}

/* small caps over a group of choices in the details */
static double
subhead(cairo_t *cr, double y, const char *title, int draw)
{
	if (draw) {
		dv_darker(cr, theme.fg, 1.4, 1);
		dv_label(cr, font, title, DV_CAPTION, PANGO_WEIGHT_BOLD, LX, y, 0, DV_LEFT);
	}
	return dv_textheight(cr, font, DV_CAPTION) + 4;
}

/* A choice among a few: a radio glyph, its name (bold when picked), and a
 * note on the right ("unplugged"); dimmed when it isn't available. */
static double
choice(cairo_t *cr, double y, const char *label, const char *note, int picked, int available, Key k, int draw)
{
	double th = dv_textheight(cr, font, DV_BODYSMALL), gh = dv_textheight(cr, font, DV_BODY);
	double nh = dv_textheight(cr, font, DV_CAPTION), h = fmax(th, gh) + 6, nw = 0;
	DvRect r = { ox + 2, y, cw - 4, h };

	if (!draw)
		return h;
	dv_surface(cr, r, theme.fg, stop(k, r) ? DV_HOT : 0);
	dv_rgba(cr, theme.fg, available ? 1 : 0.5);
	dv_label(cr, font, picked ? GL_PICKED : GL_UNPICKED, DV_BODY, PANGO_WEIGHT_NORMAL, ox + 6 + 11, y + (h - gh) / 2,
	         0, DV_CENTER);
	if (note && *note) {
		dv_darker(cr, theme.fg, 1.5, 1);
		nw = dv_label(cr, font, note, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + cw - 10, y + (h - nh) / 2, 0, DV_RIGHT) +
		     8;
	}
	dv_rgba(cr, theme.fg, available ? 1 : 0.5);
	dv_label(cr, font, label, DV_BODYSMALL, picked ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, LX, y + (h - th) / 2,
	         ox + cw - 10 - nw - LX, DV_LEFT);
	addhit(r, r, k, k, NULL);
	return h;
}

/* A device's own level in its details: its mute, its slider, the
 * percentage. */
static double
levelline(cairo_t *cr, double y, int io, unsigned id, double v, int muted, int draw)
{
	double h = DV_SLIDERH + 4, ch = dv_textheight(cr, font, DV_CAPTION);
	DvRect line = { ox + 2, y, cw - 4, h }, mute = { ox + 6, y + 2, 22, DV_SLIDERH };
	DvRect s = { LX - 7, y + 2, ox + cw - 6 - 40 - (LX - 7), DV_SLIDERH };
	Key k = key(H_DEVVOL, io, id, 0);
	char p[16];

	if (!draw)
		return h;
	dv_surface(cr, line, theme.fg, stop(k, line) ? DV_HOT : 0);
	glyphbutton(cr, mute, io == OUT ? (muted ? GL_STREAMOFF : GL_STREAMON) : muted ? GL_MICOFF : GL_MIC, muted);
	slider(cr, s, v, 0, muted, (dragging && same(drag, k)) || dv_in(s, px, py));
	snprintf(p, sizeof p, "%d%%", pct(v));
	dv_darker(cr, theme.fg, 1.5, muted ? 0.5 : 1);
	dv_label(cr, font, p, DV_CAPTION, PANGO_WEIGHT_BOLD, ox + cw - 10, y + (h - ch) / 2, 0, DV_RIGHT);
	addhit(s, s, k, k, NULL);
	addhit(mute, mute, key(H_DEVMUTE, io, id, 0), k, muted ? "Unmute" : "Mute");
	return h;
}

/* A balance: its slider from left to right, notched in the middle, and
 * where it leans: "Centre", "L 20%", "R 35%". */
static double
balanceline(cairo_t *cr, double y, int kind, int io, unsigned id, double b, int dim, int draw)
{
	double h = DV_SLIDERH + 4, ch = dv_textheight(cr, font, DV_CAPTION), gh = dv_textheight(cr, font, DV_TITLE);
	DvRect line = { ox + 2, y, cw - 4, h }, s = { LX - 7, y + 2, ox + cw - 6 - 40 - (LX - 7), DV_SLIDERH };
	Key k = key(kind, io, id, 0);
	char where[16];

	if (!draw)
		return h;
	dv_surface(cr, line, theme.fg, stop(k, line) ? DV_HOT : 0);
	dv_rgba(cr, theme.fg, dim ? 0.5 : 1);
	dv_label(cr, font, GL_BALANCE, DV_TITLE, PANGO_WEIGHT_NORMAL, ox + 6 + 11, y + (h - gh) / 2, 0, DV_CENTER);
	slider(cr, s, (b + 1) / 2, 3, dim, (dragging && same(drag, k)) || dv_in(s, px, py));
	if (pct(b) == 0)
		snprintf(where, sizeof where, "Centre");
	else
		snprintf(where, sizeof where, "%s %d%%", b < 0 ? "L" : "R", abs(pct(b)));
	dv_darker(cr, theme.fg, 1.5, dim ? 0.5 : 1);
	dv_label(cr, font, where, DV_CAPTION, PANGO_WEIGHT_BOLD, ox + cw - 10, y + (h - ch) / 2, 0, DV_RIGHT);
	addhit(s, s, k, k, NULL);
	return h;
}

/* a profile worth offering on a device's side: an available one making a
 * device of that side, or the active one */
static int
profileshown(const Card *c, int j, int io)
{
	const Opt *o = &c->profiles[j];

	return j == c->profile || (o->available && (io == OUT ? o->sinks : o->sources) > 0);
}

/* A device's details: its own level and balance, its ports, its card's
 * profiles, and its format with the level in decibels (PulseAudio's
 * cubic curve: 60 log10 of the level). */
static double
devdetails(cairo_t *cr, double y, int io, int i, int draw)
{
	const Dev *d = &au.devs[io][i];
	const Card *c = d->card >= 0 && d->card < au.ncards ? &au.cards[d->card] : NULL;
	double y0 = y, v = shown(H_DEVVOL, io, d->index, d->volume), db;
	char info[160], level[24];
	int j, n = 0;

	y += 4;
	y += levelline(cr, y, io, d->index, v, d->muted, draw);
	if (d->stereo)
		y += 2 + balanceline(cr, y + 2, H_DEVBAL, io, d->index, shown(H_DEVBAL, io, d->index, d->balance), d->muted,
		                     draw);
	if (d->nports > 1) {
		y += 8 + subhead(cr, y + 8, "PORT", draw);
		for (j = 0; j < d->nports; j++)
			y += choice(cr, y, d->ports[j].label, d->ports[j].available ? NULL : "unplugged", j == d->port,
			            d->ports[j].available, key(H_PORT, io, d->index, j), draw);
	}
	for (j = 0; c && j < c->nprofiles; j++)
		n += profileshown(c, j, io);
	if (n > 1) {
		y += 8 + subhead(cr, y + 8, "PROFILE", draw);
		for (j = 0; j < c->nprofiles; j++)
			if (profileshown(c, j, io))
				y += choice(cr, y, c->profiles[j].label, c->profiles[j].available ? NULL : "unavailable",
				            j == c->profile, c->profiles[j].available, key(H_PROFILE, io, d->index, j), draw);
	}
	db = v > 0 ? 60 * log10(v) : -INFINITY;
	if (isinf(db))
		snprintf(level, sizeof level, "−∞ dB");
	else
		snprintf(level, sizeof level, "%s%.1f dB", db < -0.05 ? "−" : db > 0.05 ? "+" : "", fabs(db));
	snprintf(info, sizeof info, "%s%s%s", level, *d->info ? " · " : "", d->info);
	y += 8;
	if (draw) {
		dv_darker(cr, theme.fg, 1.5, 1);
		dv_label(cr, font, info, DV_CAPTION, PANGO_WEIGHT_NORMAL, LX, y, ox + cw - 10 - LX, DV_LEFT);
	}
	y += dv_textheight(cr, font, DV_CAPTION);
	return y + 8 - y0;
}

/* An app's details: its balance, and the devices it can use. */
static double
appdetails(cairo_t *cr, double y, int io, int i, int draw)
{
	const Stream *st = &au.apps[io][i];
	double y0 = y;
	int j;

	y += 4;
	if (st->stereo)
		y += balanceline(cr, y, H_APPBAL, io, st->index, shown(H_APPBAL, io, st->index, st->balance), st->muted,
		                 draw);
	y += 6 + subhead(cr, y + 6, io == OUT ? "PLAY ON" : "RECORD FROM", draw);
	for (j = 0; j < au.ndevs[io]; j++)
		y += choice(cr, y, au.devs[io][j].label, j == au.def[io] ? "default" : NULL, j == st->dev, 1,
		            key(H_APPDEV, io, st->index, (int)au.devs[io][j].index), draw);
	return y + 6 - y0;
}

/* details under their row, on a faint ground of their own */
static double
withdetails(cairo_t *cr, double y, int io, int i, int isdev, int draw)
{
	double h = isdev ? devdetails(cr, 0, io, i, 0) : appdetails(cr, 0, io, i, 0);
	Key row = isdev ? key(H_DEV, io, au.devs[io][i].index, 0) : key(H_APP, io, au.apps[io][i].index, 0);

	if (draw) {
		if (same(row, revealing))
			revealbox = (DvRect){ ox, y, cw, h };
		dv_box(cr, (DvRect){ ox, y, cw, h }, DV_RADIUS, theme.fg, DV_FILLIDLE, 0);
		if (isdev)
			devdetails(cr, y, io, i, 1);
		else
			appdetails(cr, y, io, i, 1);
	}
	return h;
}

/* A device: its glyph in a 22px column, its name, bold when in use, a note
 * when it's muted on its own, and the chevron opening its details. */
static double
devrow(cairo_t *cr, double y, int io, int i, int draw)
{
	const Dev *d = &au.devs[io][i];
	double gh = dv_textheight(cr, font, DV_TITLE), lh = dv_textheight(cr, font, DV_BODY);
	double ch = dv_textheight(cr, font, DV_CAPTION), h = fmax(gh, lh) + 10, fb = dv_iconbuttonsize(DV_BODY), right;
	int current = i == au.def[io];
	DvRect r = { ox, y, cw, h }, chev = { ox + cw - 4 - fb, y + (h - fb) / 2, fb, fb };
	Key k = key(H_DEV, io, d->index, 0);

	if (!draw)
		return h;
	dv_surface(cr, r, theme.fg, (stop(k, r) ? DV_HOT : 0) | (current ? DV_CHOSEN : 0));
	dv_rgba(cr, theme.fg, d->muted ? 0.5 : 1);
	dv_label(cr, font, devglyphs[d->kind], DV_TITLE, PANGO_WEIGHT_NORMAL, ox + 6 + 11, y + (h - gh) / 2, 0,
	         DV_CENTER);
	chevron(cr, chev, isopen(k));
	right = chev.x - 6;
	if (d->muted) {
		dv_darker(cr, theme.fg, 1.5, 1);
		right -= dv_label(cr, font, "muted", DV_CAPTION, PANGO_WEIGHT_NORMAL, right, y + (h - ch) / 2, 0, DV_RIGHT) +
		         8;
	}
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, d->label, DV_BODY, current ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, LX, y + (h - lh) / 2,
	         right - LX, DV_LEFT);
	addhit(r, r, k, k, NULL);
	addhit(chev, chev, key(H_DEVOPEN, io, d->index, 0), k, isopen(k) ? "Hide details" : "Details");
	return h;
}

/* OUTPUT or INPUT: the default's slider with its level, then the devices */
static double
master(cairo_t *cr, double y, int io, int draw)
{
	char level[16];
	double y0 = y, v = shown(H_VOL, io, 0, au.vol[io]), rowh = DV_SLIDERH + DV_GAP + (io == IN || meters ? 7 : 0);
	int i;

	if (has(io))
		snprintf(level, sizeof level, "%d%%", pct(v));
	else
		snprintf(level, sizeof level, "–");
	y += sectionhead(cr, y, io == OUT ? "OUTPUT" : "INPUT", level, au.muted[io], draw);
	if (has(io)) {
		y += 6;
		if (draw) {
			DvRect row = { ox, y, cw, rowh }, s = { ox + 6, y + DV_GAP / 2, cw - 12, DV_SLIDERH };
			Key k = key(H_VOL, io, 0, 0);

			dv_surface(cr, row, theme.fg, stop(k, row) ? DV_HOT : 0);
			slider(cr, s, v, 0, au.muted[io], (dragging && same(drag, k)) || dv_in(s, px, py));
			if (io == IN || meters)
				meter(cr, s, s.y + DV_SLIDERH + 3, au.peak[io], au.muted[io], io);
			addhit(row, s, k, k, NULL);
		}
		y += rowh;
	}
	for (i = 0; i < au.ndevs[io]; i++) {
		y += 6 + devrow(cr, y + 6, io, i, draw);
		if (isopen(key(H_DEV, io, au.devs[io][i].index, 0)))
			y += 4 + withdetails(cr, y + 4, io, i, 1, draw);
	}
	return y - y0;
}

/* An app: its mute glyph, its name (and the device, when not the
 * default), its level and chevron, then its slider (to 150%, notched at
 * every 50) and, playing, its live level. */
static double
approw(cairo_t *cr, double y, int io, int i, int draw)
{
	Stream *st = &au.apps[io][i];
	char label[128], where[160], p[16];
	int current = io == OUT && streamactive(i, &media), metered = io == OUT && meters;
	double gh = dv_textheight(cr, font, DV_TITLE), lh = dv_textheight(cr, font, DV_BODY);
	double ch = dv_textheight(cr, font, DV_CAPTION), line = fmax(gh, lh), fb = dv_iconbuttonsize(DV_BODY);
	double h = line + 2 + DV_SLIDERH + (metered ? 7 : 0) + 10, ty = y + 5, v, right, lw;
	DvRect r = { ox, y, cw, h }, mute = { ox + 6, ty, 22, line }, chev = { ox + cw - 4 - fb, ty + (line - fb) / 2, fb, fb };
	DvRect s = { ox + 6, ty + line + 2, cw - 12, DV_SLIDERH };
	Key k = key(H_APP, io, st->index, 0), sk = key(H_APPVOL, io, st->index, 0);

	if (!draw)
		return h;
	v = shown(H_APPVOL, io, st->index, st->volume);
	if (io == OUT)
		streamlabel(i, &media, label, sizeof label);
	else
		snprintf(label, sizeof label, "%s", st->label);
	*where = '\0';
	if (st->dev >= 0 && st->dev != au.def[io])
		snprintf(where, sizeof where, "%s %s", io == OUT ? "on" : "from", au.devs[io][st->dev].label);
	dv_surface(cr, r, theme.fg, (stop(k, r) ? DV_HOT : 0) | (current ? DV_CHOSEN : 0));
	dv_rgba(cr, theme.fg, st->muted ? 0.5 : 1);
	dv_label(cr, font, io == OUT ? (st->muted ? GL_STREAMOFF : GL_STREAMON) : st->muted ? GL_MICOFF : GL_MIC, DV_TITLE,
	         PANGO_WEIGHT_NORMAL, mute.x + 11, ty + (line - gh) / 2, 0, DV_CENTER);
	chevron(cr, chev, isopen(k));
	snprintf(p, sizeof p, "%d%%", pct(v));
	dv_darker(cr, theme.fg, 1.5, st->muted ? 0.5 : 1);
	right = chev.x - 4;
	right -= dv_label(cr, font, p, DV_CAPTION, PANGO_WEIGHT_BOLD, right, ty + (line - ch) / 2, 0, DV_RIGHT) + 10;
	dv_rgba(cr, theme.fg, 1);
	lw = dv_label(cr, font, label, DV_BODY, current ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, LX, ty + (line - lh) / 2,
	              right - LX, DV_LEFT);
	if (*where && LX + lw + 8 < right - 24) {
		dv_darker(cr, theme.fg, 1.5, 1);
		dv_label(cr, font, where, DV_CAPTION, PANGO_WEIGHT_NORMAL, LX + lw + 8, ty + (line - ch) / 2,
		         right - (LX + lw + 8), DV_LEFT);
	}
	slider(cr, s, v / 1.5, 4, st->muted, (dragging && same(drag, sk)) || dv_in(s, px, py));
	if (metered)
		meter(cr, s, s.y + DV_SLIDERH + 3, st->peak, st->muted, 2 + i);
	addhit(r, r, k, k, NULL);
	addhit(mute, mute, key(H_APPMUTE, io, st->index, 0), k, st->muted ? "Unmute" : "Mute");
	addhit(s, s, sk, k, NULL);
	addhit(chev, chev, key(H_APPOPEN, io, st->index, 0), k, isopen(k) ? "Hide details" : "Details");
	return h;
}

/* PLAYING or RECORDING: the apps, each with its details when open */
static double
apps(cairo_t *cr, double y, int io, int draw)
{
	double y0 = y;
	int i;

	if (draw)
		dv_header(cr, &theme, font, io == OUT ? "PLAYING" : "RECORDING", ox, y);
	y += dv_header(cr, &theme, font, NULL, 0, 0);
	for (i = 0; i < au.napps[io]; i++) {
		y += 10 + approw(cr, y + 10, io, i, draw);
		if (isopen(key(H_APP, io, au.apps[io][i].index, 0)))
			y += 4 + withdetails(cr, y + 4, io, i, 0, draw);
	}
	return y - y0;
}

/* The whole column, top to bottom, from y: returns its height. */
static double
layout(cairo_t *cr, double y, int draw)
{
	double y0 = y, h;
	int first = 1, i;

#define NEXT(x) do { if (!first) y += 14; first = 0; h = (x); y += h; } while (0)
#define SEPARATOR() NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1))
	if (draw) {
		nhits = nstops = curfound = 0;
		cursorbox = revealbox = (DvRect){ 0 };
		for (i = 0; i < (int)LENGTH(drawn); i++)
			drawn[i].w = 0;
	}
	NEXT(hero(cr, y, draw));
	SEPARATOR();
	NEXT(master(cr, y, OUT, draw));
	if (au.ndevs[IN] > 0 || has(IN)) {
		SEPARATOR();
		NEXT(master(cr, y, IN, draw));
	}
	if (au.napps[OUT] > 0) {
		SEPARATOR();
		NEXT(apps(cr, y, OUT, draw));
	}
	if (au.napps[IN] > 0) {
		SEPARATOR();
		NEXT(apps(cr, y, IN, draw));
	}
#undef SEPARATOR
#undef NEXT
	return y - y0;
}

/* ------------------------------------------------------------------ drawing */

static double
viewh(void)
{
	return fmin(contenth, maxheight);
}

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h;

	contenth = layout(cr, 0, 0);
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	scroll = fmax(0, fmin(scroll, contenth - viewh()));
	h = (int)ceil(viewh()) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	if (h != winh) {
		winh = h;
		if (!wl) {
			XResizeWindow(dpy, win, dv_pixels(width, xk), dv_pixels(winh, xk));
			dv_xresize(surface, width, winh);
		}
	}
}

static void
tooltip(cairo_t *cr)
{
	Hit *h;
	double y;

	if (tiphit < 0 || tiphit >= nhits || !hits[tiphit].tip || tipid || !dv_in(hits[tiphit].r, px, py))
		return;
	h = &hits[tiphit];
	y = h->r.y + h->r.h + 4;
	if (y + 28 > winh - 4)
		y = h->r.y - 4 - (dv_textheight(cr, font, DV_BODYSMALL) + 2 * DV_PADY + 2);
	dv_tooltip(cr, &theme, font, h->tip, h->r.x + h->r.w / 2, y, 4, width - 4);
}

static gboolean redrawnow(gpointer data);

static void
draw(void)
{
	cairo_t *cr;
	int pass;

	resize();
	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, width, winh))) {
		if (!redrawid) /* both buffers on screen: soon */
			redrawid = g_timeout_add(8, redrawnow, NULL);
		return;
	}
	for (pass = 0; pass < 3; pass++) {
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

		cairo_save(cr);
		cairo_rectangle(cr, 0, oy, width, viewh());
		cairo_clip(cr);
		layout(cr, oy - scroll, 1);
		cairo_restore(cr);
		tooltip(cr);

		/* the cursor's control went away: whatever is in its place now
		 * takes it, and the card is drawn again */
		if (pass < 2 && !curfound && nstops > 0) {
			cur = stops[curpos < nstops ? curpos : nstops - 1];
			cairo_pop_group_to_source(cr);
			cairo_destroy(cr);
			continue;
		}
		/* details just opened past the bottom: scroll them up into view,
		 * as far as their row (the cursor's) can go, and draw again */
		if (pass < 2 && revealbox.h > 0 && revealbox.y + revealbox.h > oy + viewh()) {
			double top = cursoron && cursorbox.h > 0 ? cursorbox.y : revealbox.y;

			scroll += fmax(0, fmin(revealbox.y + revealbox.h - oy - viewh(), top - oy));
			scroll = fmax(0, fmin(scroll, contenth - viewh()));
			revealing.kind = -1;
			cairo_pop_group_to_source(cr);
			cairo_destroy(cr);
			continue;
		}
		/* the cursor moved out of view: scroll to it and draw again */
		if (pass < 2 && cursoron && cursorbox.h > 0 &&
		    (cursorbox.y < oy || cursorbox.y + cursorbox.h > oy + viewh())) {
			scroll += cursorbox.y < oy ? cursorbox.y - oy : cursorbox.y + cursorbox.h - oy - viewh();
			scroll = fmax(0, fmin(scroll, contenth - viewh()));
			cairo_pop_group_to_source(cr);
			cairo_destroy(cr);
			continue;
		}
		cairo_pop_group_to_source(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_paint(cr);
		cairo_destroy(cr);
		revealing.kind = -1;
		break;
	}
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

/* ---------------------------------------------------------------- actions */

/* The hero's switch is the whole panel's on and off: it reads on while
 * anything is audible, and mutes or unmutes both. */
static void
toggleall(void)
{
	int mute = anyaudible();

	if (has(OUT))
		backend->setmute(OUT, mute);
	if (has(IN))
		backend->setmute(IN, mute);
}

/* a slider's value, and setting it, kept in its range */
static double
valueof(Key k)
{
	int i;

	switch (k.kind) {
	case H_VOL:
		return au.vol[k.io];
	case H_DEVVOL:
		return (i = devat(k.io, k.id)) >= 0 ? au.devs[k.io][i].volume : 0;
	case H_DEVBAL:
		return (i = devat(k.io, k.id)) >= 0 ? au.devs[k.io][i].balance : 0;
	case H_APP: case H_APPVOL:
		return (i = appat(k.io, k.id)) >= 0 ? au.apps[k.io][i].volume : 0;
	case H_APPBAL:
		return (i = appat(k.io, k.id)) >= 0 ? au.apps[k.io][i].balance : 0;
	}
	return 0;
}

static void
setvalue(Key k, double v)
{
	int i;

	v = round(v * 100) / 100;
	switch (k.kind) {
	case H_VOL:
		backend->setvol(k.io, clamp(v, 0, 1));
		break;
	case H_DEVVOL:
		if ((i = devat(k.io, k.id)) >= 0)
			backend->setdevvol(k.io, i, clamp(v, 0, 1));
		break;
	case H_DEVBAL:
		if ((i = devat(k.io, k.id)) >= 0)
			backend->setdevbalance(k.io, i, clamp(v, -1, 1));
		break;
	case H_APP: case H_APPVOL:
		if ((i = appat(k.io, k.id)) >= 0)
			backend->setappvol(k.io, i, clamp(v, 0, 1.5));
		break;
	case H_APPBAL:
		if ((i = appat(k.io, k.id)) >= 0)
			backend->setappbalance(k.io, i, clamp(v, -1, 1));
		break;
	}
}

/* Mutes or unmutes what a control belongs to: the output (the hero's
 * switch and the default's slider and row, its volume sink's), a device in
 * its details, an app. */
static void
togglemute(Key k)
{
	int i;

	switch (rowof(k).kind) {
	case H_SWITCH:
		backend->setmute(OUT, !au.muted[OUT]);
		break;
	case H_VOL:
		backend->setmute(k.io, !au.muted[k.io]);
		break;
	case H_DEV:
		if ((i = devat(k.io, k.id)) < 0)
			break;
		if (k.kind == H_DEV && i == au.def[k.io])
			backend->setmute(k.io, !au.muted[k.io]);
		else
			backend->setdevmute(k.io, i, !au.devs[k.io][i].muted);
		break;
	case H_APP:
		if ((i = appat(k.io, k.id)) >= 0)
			backend->setappmute(k.io, i, !au.apps[k.io][i].muted);
		break;
	}
}

/* What Enter, Space or a click does. */
static void
act(Key k)
{
	int i, j;

	switch (k.kind) {
	case H_SWITCH:
		toggleall();
		break;
	case H_DEV:
		if ((i = devat(k.io, k.id)) >= 0)
			backend->setdefault(k.io, i);
		break;
	case H_DEVOPEN: case H_APPOPEN:
		toggleopen(k);
		break;
	case H_DEVBAL: case H_APPBAL:
		setvalue(k, 0);
		break;
	case H_PORT:
		if ((i = devat(k.io, k.id)) >= 0)
			backend->setport(k.io, i, k.sub);
		break;
	case H_PROFILE:
		if ((i = devat(k.io, k.id)) >= 0 && au.devs[k.io][i].card >= 0)
			backend->setprofile(au.devs[k.io][i].card, k.sub);
		break;
	case H_APPDEV:
		if ((i = appat(k.io, k.id)) >= 0 && (j = devat(k.io, (unsigned)k.sub)) >= 0)
			backend->moveapp(k.io, i, j);
		break;
	default: /* a level, a mute */
		togglemute(k);
		break;
	}
}

/* h and l: a slider moves a step; a device's row opens or closes; h on a
 * choice goes up to its row */
static void
adjust(int dir, int fine)
{
	if (isslider(cur.kind)) {
		double st = isbalance(cur.kind) ? (fine ? finebal : balstep) : (fine ? finestep : step);

		setvalue(cur, valueof(cur) + dir * st);
	} else if (cur.kind == H_DEV) {
		setopen(cur, dir > 0);
	} else if (dir < 0 && (cur.kind == H_PORT || cur.kind == H_PROFILE || cur.kind == H_APPDEV)) {
		cur = rowof(cur);
	}
}

/* Tab: a row opens or closes; in its details, they close and the cursor
 * goes back to the row */
static void
tab(void)
{
	Key row = rowof(cur);

	if (row.kind != H_DEV && row.kind != H_APP)
		return;
	if (same(row, cur)) {
		toggleopen(row);
	} else {
		setopen(row, 0);
		cur = row;
	}
}

/* Moving the cursor: to the place before or after, top to bottom. */
static void
move(int delta)
{
	int p = -1, i;

	if (!nstops)
		return;
	for (i = 0; i < nstops; i++)
		if (same(stops[i], cur))
			p = i;
	if (p < 0)
		p = curpos;
	p = (int)clamp(p + delta, 0, nstops - 1);
	cur = stops[p];
	curpos = p;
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

void
audiochanged(void)
{
	redraw();
}

/* A level redraws only when its bar would move a pixel. */
static int
metermoved(int id, double peak)
{
	return drawn[id].w > 0 && round(drawn[id].w * fullness(peak)) != drawn[id].px;
}

void
peakchanged(void)
{
	int i, moved = metermoved(OUT, au.peak[OUT]) || metermoved(IN, au.peak[IN]);

	for (i = 0; !moved && i < au.napps[OUT] && i < MAXSTREAMS; i++)
		moved = metermoved(2 + i, au.apps[OUT][i].peak);
	if (moved)
		redraw();
}

static void
keyact(KeySym sym, unsigned int mods)
{
	int dx = 0, dy = 0, fine = (mods & (ShiftMask | Mod1Mask)) != 0;

	switch (sym) {
	case XK_Escape:
		quit();
		return;
	case XK_Down: case XK_j: dy = 1; break;
	case XK_Up: case XK_k: dy = -1; break;
	case XK_Right: case XK_l: dx = 1; break;
	case XK_Left: case XK_h: dx = -1; break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (cursoron)
			act(cur);
		break;
	case XK_m: case XK_M:
		if (cursoron)
			togglemute(cur);
		break;
	case XK_Tab: case XK_ISO_Left_Tab:
		if (cursoron)
			tab();
		cursoron = 1;
		break;
	default:
		/* a level in tens, 0 for 100% */
		if (cursoron && sym >= XK_0 && sym <= XK_9 &&
		    (cur.kind == H_VOL || cur.kind == H_DEVVOL || cur.kind == H_APP || cur.kind == H_APPVOL))
			setvalue(cur, sym == XK_0 ? 1 : (sym - XK_0) / 10.0);
		break;
	}
	/* the first move only shows the cursor */
	if (dx || dy) {
		if (!cursoron)
			cursoron = 1;
		else if (dy)
			move(dy);
		else
			adjust(dx, fine);
	}
	redraw();
}

static void
keypress(XKeyEvent *e)
{
	if (dv_xlevelkey(e))
		return;
	keyact(XLookupKeysym(e, 0), e->state);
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
		if (dv_in(hits[i].r, x, y) && y >= oy && y < oy + viewh())
			return i;
	return -1;
}

/* the slider under the pointer: a slider's own track, or a whole row
 * that is one (the default output's and input's) */
static int
sliderat(double x, double y)
{
	int i;

	for (i = nhits - 1; i >= 0; i--)
		if (isdrag(hits[i].k.kind) && dv_in(hits[i].r, x, y) && y >= oy && y < oy + viewh())
			return i;
	return -1;
}

/* A drag sets the value under the pointer; a balance near the middle, and
 * an app near 100%, stay there. */
static void
dragto(double x)
{
	double f, v;
	int i;

	for (i = 0; i < nhits && !same(hits[i].k, drag); i++)
		;
	if (i == nhits)
		return;
	f = dv_sliderat(hits[i].s, x);
	if (isbalance(drag.kind)) {
		v = f * 2 - 1;
		if (fabs(v) < detent)
			v = 0;
	} else if (drag.kind == H_APPVOL) {
		v = f * 1.5;
		if (fabs(v - 1) < detent)
			v = 1;
	} else {
		v = f;
	}
	dragvalue = round(v * 100) / 100;
	setvalue(drag, dragvalue);
	redraw();
}

/* The pointer moves the cursor onto what it's over. */
static void
motion(double x, double y)
{
	int i = hitat(x, y), tip;

	px = x, py = y;
	if (dragging) {
		dragto(x);
		return;
	}
	tip = i >= 0 && hits[i].tip ? i : -1;
	if (tip != tiphit) {
		tiphit = tip;
		if (tipid)
			g_source_remove(tipid);
		tipid = tip >= 0 ? g_timeout_add(tooltipms, showtip, NULL) : 0;
	}
	if (i >= 0) {
		cursoron = 1;
		cur = hits[i].stop;
	}
	redraw();
}

static void
press(int x, int y, unsigned int button, unsigned int mods)
{
	int i, sl, fine = (mods & (ShiftMask | Mod1Mask)) != 0;

	if (x < 0 || y < 0 || x >= width || y >= winh) {
		quit();
		return;
	}
	sl = sliderat(x, y);
	i = hitat(x, y);

	/* the wheel: a slider under it moves a step, anywhere else scrolls */
	if (button == Button4 || button == Button5) {
		int dir = button == Button4 ? 1 : -1;

		if (sl >= 0) {
			Key k = hits[sl].k;
			double st = isbalance(k.kind) ? (fine ? finebal : balstep) : (fine ? finestep : step);

			setvalue(k, valueof(k) + dir * st);
		} else {
			scroll = fmax(0, fmin(scroll - dir * 40, contenth - viewh()));
		}
		redraw();
		return;
	}
	/* the right button: on a slider mutes what it controls (centres a
	 * balance), on a device or an app opens its details */
	if (button == Button3) {
		if (sl >= 0 && isbalance(hits[sl].k.kind))
			setvalue(hits[sl].k, 0);
		else if (sl >= 0)
			togglemute(hits[sl].k);
		else if (i >= 0)
			toggleopen(hits[i].k);
		redraw();
		return;
	}
	if (button != Button1 || i < 0)
		return;
	if (sl >= 0) {
		dragging = 1;
		drag = hits[sl].k;
		dragto(x);
		return;
	}
	/* an app's row opens its details; anything else acts */
	if (hits[i].k.kind == H_APP)
		toggleopen(hits[i].k);
	else
		act(hits[i].k);
	redraw();
}

static void
release(unsigned int button)
{
	if (button == Button1 && dragging) {
		dragging = 0;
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
		keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button, ev->xbutton.state);
		break;
	case ButtonRelease:
		release(ev->xbutton.button);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		px = py = -1;
		redraw();
		break;
	case PropertyNotify:
		if (ev->xproperty.window == root && ev->xproperty.atom == mediaatom) {
			dv_xmedia(dpy, root, &media);
			redraw();
		}
		break;
	}
}

static gboolean
signalled(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------- main */

static void
place(void)
{
	int x, mx, my, mw, mh;

	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	x = anchor - width / 2;
	if (x > mx + mw - width - edge)
		x = mx + mw - width - edge;
	if (x < mx + edge)
		x = mx + edge;
	winx = x;
	winy = my + barheight + bargap;
}

static gboolean
waited(gpointer data)
{
	*(int *)data = 1;
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ Wayland */

/* the players, from the runtime folder's media */
static gboolean
runchanged(int fd, GIOCondition cond, gpointer data)
{
	if (dv_runchanged(fd, "media")) {
		dv_runmedia(&media);
		redraw();
	}
	return G_SOURCE_CONTINUE;
}

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	int x;

	if (!w || !h)
		quit(); /* its output went away */
	if (!anchorset)
		anchor = w / 2;
	x = anchor - width / 2;
	if (x > w - width - edge)
		x = w - width - edge;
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
		/* the key's own symbol, as XLookupKeysym(e, 0): m and M alike */
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym, e->mods);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button, e->mods);
		break;
	case DV_WRELEASE:
		release(e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		px = py = -1;
		redraw();
		break;
	}
}

static int
wmain(void)
{
	int fd;

	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;
	winh = 100;
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-audio", wconfigure, NULL);
	dv_runmedia(&media);
	if ((fd = dv_runwatch()) >= 0)
		g_unix_fd_add(fd, G_IO_IN, runchanged, NULL);
	g_unix_signal_add(SIGTERM, signalled, NULL);
	g_unix_signal_add(SIGINT, signalled, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
	int i, xarg = -1, rx, ry, wx, wy, grabbed;
	unsigned int mask;
	Window dummy;
	GMainContext *mc = g_main_context_default();
	guint timeout;
	int late = 0;

	backend = &pulse;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--demo"))
			backend = &demo;
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: sxn-audio [--demo] [x]\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-audio: can't open the Wayland display\n", stderr);
			return 1;
		}
	} else if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-audio: can't open the display\n", stderr);
		return 1;
	}
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	levels = meters;
	if (!backend->start()) {
		fputs("sxn-audio: no sound server\n", stderr);
		return 1;
	}
	/* the first reading, so the card opens at its size: half a second at
	 * most, then it opens empty and fills in */
	timeout = g_timeout_add(500, waited, &late);
	while (!au.ready && !late)
		g_main_context_iteration(mc, TRUE);
	if (!late)
		g_source_remove(timeout);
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
	place();
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;

	dv_xvisual(dpy, screen, &vis);
	winh = 100;
	win = dv_xpopup(dpy, screen, &vis, winx, winy, width, winh, xk, "sxn-audio", "DROPDOWN_MENU");
	surface = dv_xsurface(dpy, win, vis.visual, width, winh, xk);
	resize();
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
	                       LeaveWindowMask);
	mediaatom = XInternAtom(dpy, "_SXN_MEDIA", False);
	XSelectInput(dpy, root, PropertyChangeMask);
	dv_xmedia(dpy, root, &media);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-audio: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_xwatch(dpy, xevent, NULL);
	g_unix_signal_add(SIGTERM, signalled, NULL);
	g_unix_signal_add(SIGINT, signalled, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
