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
 * output's slider and the devices to play through, the input's slider with
 * its live level and the devices to record from, and a slider for each app
 * playing. Keys: j/k between rows, h/l the slider the cursor is
 * on, Enter or Space acts (mutes on a slider, picks a device), m mutes. */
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
static const char *devglyphs[] = { "\U000f04c3", GL_HEADPHONES, "\U000f00af", "\U000f0379", "\U000f036c",
                                   "\U000f0100" };

Audio au;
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

/* Wayland: a surface over the output, the card drawn in its rectangle at
 * winx, winy, so that a click outside it is seen and closes it */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset;

/* what can be pointed at, as drawn last */
enum { H_SWITCH, H_OUTSLIDER, H_SINK, H_INSLIDER, H_SOURCE, H_STREAM, H_STREAMMUTE, H_STREAMSLIDER };
typedef struct {
	DvRect r;
	int kind, index;
	const char *tip;
} Hit;
static Hit hits[3 * MAXSTREAMS + 2 * MAXDEVS + 8];
static int nhits;

/* the cursor: a section, and -1 for its slider or a row */
enum { S_HEADER, S_OUTPUT, S_INPUT, S_STREAMS };
static int cursoron, section = S_OUTPUT, selected = -1;
static DvRect cursorbox;              /* where the cursor was drawn, to keep in view */

/* a slider being dragged: its hit kind and index, and the value it shows */
static int dragkind = -1, dragindex;
static double dragvalue;
static double drawnpeak = -1;

static int tiphit = -1;
static guint tipid;

/* ------------------------------------------------------------------ model */

static int
hasout(void)
{
	return au.ready && au.sink >= 0;
}

static int
hasin(void)
{
	return au.ready && au.source >= 0;
}

static int
anyaudible(void)
{
	return (hasout() && !au.outmuted) || (hasin() && !au.inmuted);
}

static double
outvol(void)
{
	return dragkind == H_OUTSLIDER ? dragvalue : au.outvol;
}

static double
invol(void)
{
	return dragkind == H_INSLIDER ? dragvalue : au.invol;
}

static double
streamvol(int i)
{
	return dragkind == H_STREAMSLIDER && dragindex == i ? dragvalue : au.streams[i].volume;
}

/* The level's name: bands wide enough that small tweaks don't
 * rename the room you're in */
static const char *
volumename(double v, int muted)
{
	int p = (int)round(v * 100);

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
	double v = outvol();

	if (!hasout())
		return GL_MUTED;
	if (au.sinks[au.sink].kind == DEV_HEADPHONES)
		return GL_HEADPHONES;
	if (au.outmuted)
		return GL_MUTED;
	return v >= 0.67 ? GL_VOLHIGH : v >= 0.34 ? GL_VOLMID : v > 0 ? GL_VOLLOW : GL_MUTED;
}

static int
sectionvisible(int s)
{
	return s == S_OUTPUT || (s == S_INPUT && (au.nsources > 0 || hasin())) || (s == S_STREAMS && au.nstreams > 0);
}

static int
sectionhasslider(int s)
{
	return s == S_OUTPUT || (s == S_INPUT && hasin());
}

static int
sectioncount(int s)
{
	return s == S_OUTPUT ? au.nsinks : s == S_INPUT ? au.nsources : s == S_STREAMS ? au.nstreams : 0;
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
	if (nhits < (int)LENGTH(hits))
		hits[nhits++] = (Hit){ r, kind, index, tip };
}

static int
hascursor(int s, int i)
{
	return cursoron && section == s && selected == i;
}

static void
markcursor(int s, int i, DvRect r)
{
	if (hascursor(s, i))
		cursorbox = r;
}

static double
hero(cairo_t *cr, double y, int draw)
{
	double sw, sh, h;

	dv_switchsize(22, 6, &sw, &sh);
	h = dv_hero(cr, &theme, font, ox, y, cw, outputglyph(), theme.fg, au.outmuted ? 0.5 : 1, "Audio",
	            volumename(outvol(), au.outmuted), NULL, 1, sw, sh, draw);
	if (draw) {
		DvRect r = { ox + cw - sw, y + (h - sh) / 2, sw, sh };

		dv_switch(cr, &theme, r.x, r.y, 22, 6, anyaudible(), cursoron && section == S_HEADER ? DV_HOT : 0);
		addhit(r, H_SWITCH, 0, anyaudible() ? "Mute" : "Unmute");
		markcursor(S_HEADER, selected, r);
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

/* A device: its glyph in a 22px column, its name, bold when in use. */
static double
devrow(cairo_t *cr, double y, const Dev *d, int current, int s, int i, int kind, int draw)
{
	double gh = dv_textheight(cr, font, DV_TITLE), lh = dv_textheight(cr, font, DV_BODY), inner = fmax(gh, lh);
	double h = inner + 10;
	DvRect r = { ox, y, cw, h };

	if (!draw)
		return h;
	dv_surface(cr, r, theme.fg, (hascursor(s, i) ? DV_HOT : 0) | (current ? DV_CHOSEN : 0));
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, devglyphs[d->kind], DV_TITLE, PANGO_WEIGHT_NORMAL, ox + 6 + 11, y + (h - gh) / 2, 0,
	         DV_CENTER);
	dv_label(cr, font, d->label, DV_BODY, current ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, ox + 6 + 22 + 8,
	         y + (h - lh) / 2, cw - 12 - 30, DV_LEFT);
	addhit(r, kind, i, NULL);
	markcursor(s, i, r);
	return h;
}

static double
output(cairo_t *cr, double y, int draw)
{
	char level[16];
	double y0 = y, rowh = DV_SLIDERH + DV_GAP;
	int i;

	snprintf(level, sizeof level, "%d%%", (int)round(outvol() * 100));
	y += sectionhead(cr, y, "OUTPUT", level, au.outmuted, draw) + 6;
	if (draw) {
		DvRect row = { ox, y, cw, rowh }, s = { ox + 6, y + (rowh - DV_SLIDERH) / 2, cw - 12, DV_SLIDERH };
		int hot = dragkind == H_OUTSLIDER || dv_in(s, px, py);

		dv_surface(cr, row, theme.fg, hascursor(S_OUTPUT, -1) ? DV_HOT : 0);
		if (au.outmuted)
			cairo_push_group(cr);
		dv_slider(cr, &theme, s, outvol(), hot);
		if (au.outmuted) {
			cairo_pop_group_to_source(cr);
			cairo_paint_with_alpha(cr, 0.5);
		}
		addhit(row, H_OUTSLIDER, 0, NULL);
		markcursor(S_OUTPUT, -1, row);
	}
	y += rowh;
	for (i = 0; i < au.nsinks; i++)
		y += 6 + devrow(cr, y + 6, &au.sinks[i], i == au.sink, S_OUTPUT, i, H_SINK, draw);
	return y - y0;
}

static double
input(cairo_t *cr, double y, int draw)
{
	char level[16];
	double y0 = y, meter = au.peak >= 0, rowh = DV_SLIDERH + (meter ? 5 + 5 : 0) + DV_GAP;
	int i;

	if (hasin())
		snprintf(level, sizeof level, "%d%%", (int)round(invol() * 100));
	else
		snprintf(level, sizeof level, "–");
	y += sectionhead(cr, y, "INPUT", level, au.inmuted, draw);
	if (hasin()) {
		y += 6;
		if (draw) {
			DvRect row = { ox, y, cw, rowh };
			DvRect s = { ox + 6, y + (meter ? 0 : DV_GAP / 2), cw - 12, DV_SLIDERH };
			int hot = dragkind == H_INSLIDER || dv_in(s, px, py);

			dv_surface(cr, row, theme.fg, hascursor(S_INPUT, -1) ? DV_HOT : 0);
			if (au.inmuted)
				cairo_push_group(cr);
			dv_slider(cr, &theme, s, invol(), hot);
			if (au.inmuted) {
				cairo_pop_group_to_source(cr);
				cairo_paint_with_alpha(cr, 0.5);
			}
			/* the level, inset like the track, under the slider */
			if (meter) {
				double mx = s.x + 7, mw = s.w - 14, my = s.y + DV_SLIDERH + 5;

				cairo_rectangle(cr, mx, my, mw, 5);
				dv_rgba(cr, theme.fg, 0.18 * (au.inmuted ? 0.35 : 1));
				cairo_fill(cr);
				cairo_rectangle(cr, mx, my, round(mw * fmax(0, fmin(1, au.peak))), 5);
				dv_rgba(cr, theme.fg, au.inmuted ? 0.35 : 1);
				cairo_fill(cr);
				drawnpeak = round(mw * fmax(0, fmin(1, au.peak)));
			}
			addhit(row, H_INSLIDER, 0, NULL);
			markcursor(S_INPUT, -1, row);
		}
		y += rowh;
	}
	for (i = 0; i < au.nsources; i++)
		y += 6 + devrow(cr, y + 6, &au.sources[i], i == au.source, S_INPUT, i, H_SOURCE, draw);
	return y - y0;
}

/* An app: its mute glyph, its name, its level, and its slider (to 150%). */
/* the players, from sxn-media's daemon: whose app a stream is, and which
 * one is active (the bar's) */
static DvMedia media;
static Atom mediaatom;

static double
streamrow(cairo_t *cr, double y, int i, int draw)
{
	Stream *st = &au.streams[i];
	char label[128];
	int current = streamactive(i, &media);
	double gh = dv_textheight(cr, font, DV_TITLE), lh = dv_textheight(cr, font, DV_BODY);
	double line = fmax(gh, lh), h = line + 2 + DV_SLIDERH + 10, ty = y + 5;
	char pct[16];
	DvRect r = { ox, y, cw, h }, mute = { ox + 6, ty, 22, line }, s = { ox + 6, ty + line + 2, cw - 12, DV_SLIDERH };

	if (!draw)
		return h;
	streamlabel(i, &media, label, sizeof label);
	dv_surface(cr, r, theme.fg, (hascursor(S_STREAMS, i) ? DV_HOT : 0) | (current ? DV_CHOSEN : 0));
	dv_rgba(cr, theme.fg, st->muted ? 0.5 : 1);
	dv_label(cr, font, st->muted ? GL_STREAMOFF : GL_STREAMON, DV_TITLE, PANGO_WEIGHT_NORMAL, mute.x + 11,
	         ty + (line - gh) / 2, 0, DV_CENTER);
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, label, DV_BODY, current ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, ox + 6 + 22 + 8,
	         ty + (line - lh) / 2, cw - 12 - 22 - 36 - 16, DV_LEFT);
	snprintf(pct, sizeof pct, "%d%%", (int)round(streamvol(i) * 100));
	dv_darker(cr, theme.fg, 1.5, st->muted ? 0.5 : 1);
	dv_label(cr, font, pct, DV_CAPTION, PANGO_WEIGHT_BOLD, ox + cw - 6, ty + (line - dv_textheight(cr, font, DV_CAPTION)) / 2,
	         0, DV_RIGHT);
	if (st->muted)
		cairo_push_group(cr);
	dv_slider(cr, &theme, s, streamvol(i) / 1.5, (dragkind == H_STREAMSLIDER && dragindex == i) || dv_in(s, px, py));
	if (st->muted) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.5);
	}
	addhit(r, H_STREAM, i, NULL);
	addhit(mute, H_STREAMMUTE, i, st->muted ? "Unmute" : "Mute");
	addhit(s, H_STREAMSLIDER, i, NULL);
	markcursor(S_STREAMS, i, r);
	return h;
}

static double
streams(cairo_t *cr, double y, int draw)
{
	double y0 = y;
	int i;

	if (draw)
		dv_header(cr, &theme, font, "SOURCES", ox, y);
	y += dv_header(cr, &theme, font, NULL, 0, 0);
	for (i = 0; i < au.nstreams; i++)
		y += 10 + streamrow(cr, y + 10, i, draw);
	return y - y0;
}

/* The whole column, top to bottom, from y: returns its height. */
static double
layout(cairo_t *cr, double y, int draw)
{
	double y0 = y, h;
	int first = 1;

#define NEXT(x) do { if (!first) y += 14; first = 0; h = (x); y += h; } while (0)
	if (draw) {
		nhits = 0;
		cursorbox = (DvRect){ 0 };
	}
	NEXT(hero(cr, y, draw));
	NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
	NEXT(output(cr, y, draw));
	if (sectionvisible(S_INPUT)) {
		NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
		NEXT(input(cr, y, draw));
	}
	if (sectionvisible(S_STREAMS)) {
		NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
		NEXT(streams(cr, y, draw));
	}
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
	for (pass = 0; pass < 2; pass++) {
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

		/* the cursor moved out of view: scroll to it and draw again */
		if (pass == 0 && cursoron && cursorbox.h > 0 &&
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

static void
setoutvol(double v)
{
	backend->setoutvol(fmax(0, fmin(1, v)));
}

static void
setinvol(double v)
{
	backend->setinvol(fmax(0, fmin(1, v)));
}

/* The hero's switch is the whole panel's on and off: it reads on while
 * anything is audible, and mutes or unmutes both. */
static void
toggleall(void)
{
	int mute = anyaudible();

	if (hasout())
		backend->setoutmute(mute);
	if (hasin())
		backend->setinmute(mute);
}

static void
adjust(double delta)
{
	if (section == S_OUTPUT && selected == -1)
		setoutvol(au.outvol + delta);
	else if (section == S_INPUT && selected == -1 && hasin())
		setinvol(au.invol + delta);
	else if (section == S_STREAMS && selected >= 0 && selected < au.nstreams)
		backend->setstreamvol(selected, au.streams[selected].volume + delta);
}

static void
activate(void)
{
	if (section == S_HEADER)
		toggleall();
	else if (section == S_OUTPUT)
		selected == -1 ? backend->setoutmute(!au.outmuted) : backend->setsink(selected);
	else if (section == S_INPUT)
		selected == -1 ? backend->setinmute(!au.inmuted) : backend->setsource(selected);
	else if (section == S_STREAMS && selected >= 0 && selected < au.nstreams)
		backend->setstreammute(selected, !au.streams[selected].muted);
}

static void
mute(void)
{
	if (section == S_STREAMS && selected >= 0 && selected < au.nstreams)
		backend->setstreammute(selected, !au.streams[selected].muted);
	else if (section == S_INPUT)
		backend->setinmute(!au.inmuted);
	else
		backend->setoutmute(!au.outmuted);
}

/* Moving the cursor: down the rows of a section, then into the next;
 * up past the first, to the hero's switch. */
static void
move(int delta)
{
	int order[3], n = 0, si = -1, i, floor, max;

	for (i = S_OUTPUT; i <= S_STREAMS; i++)
		if (sectionvisible(i))
			order[n++] = i;
	if (!n)
		return;
	if (section == S_HEADER) {
		if (delta > 0)
			section = order[0], selected = sectionhasslider(order[0]) ? -1 : 0;
		return;
	}
	for (i = 0; i < n; i++)
		if (order[i] == section)
			si = i;
	if (si < 0) {
		section = order[0], selected = sectionhasslider(section) ? -1 : 0;
		return;
	}
	max = sectioncount(section) - 1;
	floor = sectionhasslider(section) ? -1 : 0;
	if (delta > 0) {
		if (selected < max)
			selected++;
		else if (si < n - 1)
			section = order[si + 1], selected = sectionhasslider(section) ? -1 : 0;
	} else {
		if (selected > floor)
			selected--;
		else if (si > 0) {
			section = order[si - 1];
			max = sectioncount(section) - 1;
			selected = max >= 0 ? max : sectionhasslider(section) ? -1 : 0;
		} else {
			section = S_HEADER, selected = -1;
		}
	}
}

/* the lists changed under the cursor: keep it on something there */
static void
clampcursor(void)
{
	int floor, max;

	if (section == S_HEADER)
		return;
	if (!sectionvisible(section)) {
		section = S_OUTPUT, selected = -1;
		return;
	}
	floor = sectionhasslider(section) ? -1 : 0;
	max = sectioncount(section) - 1;
	if (selected > max)
		selected = max >= floor ? max : floor;
	if (selected < floor)
		selected = floor;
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
	clampcursor();
	redraw();
}

/* The level redraws only when its bar would move a pixel. */
void
peakchanged(void)
{
	double mw = cw - 12 - 14;

	if (round(mw * fmax(0, fmin(1, au.peak))) != drawnpeak)
		redraw();
}

static void
keyact(KeySym sym)
{
	int dx = 0, dy = 0;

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
			activate();
		break;
	case XK_m: case XK_M:
		if (cursoron)
			mute();
		break;
	}
	/* the first move only shows the cursor */
	if (dx || dy) {
		if (!cursoron)
			cursoron = 1;
		else if (dy)
			move(dy);
		else
			adjust(dx * step);
	}
	redraw();
}

static void
keypress(XKeyEvent *e)
{
	if (dv_xlevelkey(e))
		return;
	keyact(XLookupKeysym(e, 0));
}

static gboolean
showtip(gpointer data)
{
	tipid = 0;
	redraw();
	return G_SOURCE_REMOVE;
}

static int
hitat(double x, double y, int kind)
{
	int i;

	for (i = nhits - 1; i >= 0; i--)
		if ((kind < 0 || hits[i].kind == kind) && dv_in(hits[i].r, x, y) && y >= oy && y < oy + viewh())
			return i;
	return -1;
}

static void
dragto(double x)
{
	DvRect r;
	int i;

	for (i = 0; i < nhits; i++)
		if (hits[i].kind == dragkind && hits[i].index == dragindex)
			break;
	if (i == nhits)
		return;
	r = hits[i].r;
	if (dragkind != H_STREAMSLIDER)
		r = (DvRect){ r.x + 6, r.y, r.w - 12, r.h };
	dragvalue = dv_sliderat(r, x) * (dragkind == H_STREAMSLIDER ? 1.5 : 1);
	dragvalue = round(dragvalue * 100) / 100;
	if (dragkind == H_OUTSLIDER)
		setoutvol(dragvalue);
	else if (dragkind == H_INSLIDER)
		setinvol(dragvalue);
	else
		backend->setstreamvol(dragindex, dragvalue);
	redraw();
}

/* The pointer moves the cursor onto what it's over. */
static void
motion(double x, double y)
{
	int i = hitat(x, y, -1), tip = i;

	px = x, py = y;
	if (dragkind >= 0) {
		dragto(x);
		return;
	}
	/* a stream's mute and slider sit in its row: the row takes the cursor */
	if (i >= 0 && hits[i].tip == NULL && hits[i].kind == H_STREAMSLIDER)
		tip = -1;
	if (tip != tiphit) {
		tiphit = tip;
		if (tipid)
			g_source_remove(tipid);
		tipid = tip >= 0 && hits[tip].tip ? g_timeout_add(tooltipms, showtip, NULL) : 0;
	}
	if (i >= 0) {
		switch (hits[i].kind) {
		case H_SWITCH: cursoron = 1, section = S_HEADER, selected = -1; break;
		case H_OUTSLIDER: cursoron = 1, section = S_OUTPUT, selected = -1; break;
		case H_SINK: cursoron = 1, section = S_OUTPUT, selected = hits[i].index; break;
		case H_INSLIDER: cursoron = 1, section = S_INPUT, selected = -1; break;
		case H_SOURCE: cursoron = 1, section = S_INPUT, selected = hits[i].index; break;
		default: cursoron = 1, section = S_STREAMS, selected = hits[i].index; break;
		}
	}
	redraw();
}

static void
press(int x, int y, unsigned int button)
{
	int i, slider;

	if (x < 0 || y < 0 || x >= width || y >= winh) {
		quit();
		return;
	}
	slider = hitat(x, y, H_STREAMSLIDER);
	if (slider < 0)
		slider = hitat(x, y, H_OUTSLIDER);
	if (slider < 0)
		slider = hitat(x, y, H_INSLIDER);
	i = hitat(x, y, -1);

	/* the wheel: a slider under it moves a step, anywhere else scrolls */
	if (button == Button4 || button == Button5) {
		double d = button == Button4 ? step : -step;

		if (slider >= 0 && hits[slider].kind == H_OUTSLIDER)
			setoutvol(au.outvol + d);
		else if (slider >= 0 && hits[slider].kind == H_INSLIDER)
			setinvol(au.invol + d);
		else if (slider >= 0)
			backend->setstreamvol(hits[slider].index, au.streams[hits[slider].index].volume + d);
		else
			scroll = fmax(0, fmin(scroll + (button == Button4 ? -40 : 40), contenth - viewh()));
		redraw();
		return;
	}
	/* the right button mutes what the slider controls */
	if (button == Button3 && slider >= 0) {
		if (hits[slider].kind == H_OUTSLIDER)
			backend->setoutmute(!au.outmuted);
		else if (hits[slider].kind == H_INSLIDER)
			backend->setinmute(!au.inmuted);
		else
			backend->setstreammute(hits[slider].index, !au.streams[hits[slider].index].muted);
		return;
	}
	if (button != Button1 || i < 0)
		return;
	if (slider >= 0) {
		dragkind = hits[slider].kind, dragindex = hits[slider].index;
		dragto(x);
		return;
	}
	switch (hits[i].kind) {
	case H_SWITCH: toggleall(); break;
	case H_SINK: backend->setsink(hits[i].index); break;
	case H_SOURCE: backend->setsource(hits[i].index); break;
	case H_STREAMMUTE: backend->setstreammute(hits[i].index, !au.streams[hits[i].index].muted); break;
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
		keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button);
		break;
	case ButtonRelease:
		if (ev->xbutton.button == Button1 && dragkind >= 0) {
			dragkind = -1;
			redraw();
		}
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
stop(gpointer data)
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
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button);
		break;
	case DV_WRELEASE:
		if (e->button == Button1 && dragkind >= 0) {
			dragkind = -1;
			redraw();
		}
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
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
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
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
