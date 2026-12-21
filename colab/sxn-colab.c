/* sxn-colab: the Colab panel, the models on a Colab GPU. The agents panel
 * opens it from its Colab line and its add screen.
 *
 *   sxn-colab [--demo] [x]
 *
 * x is where along the bar to open (sxn-bar passes SXN_BAR_X); without
 * either, under the pointer. --demo shows an invented account and machine
 * (demo.c, SXN_COLABDEMO picks its state) and changes nothing. Escape or a
 * click outside closes it.
 *
 * The hero (what the machine is doing, the compute units left), what runs
 * and for how long, then the choice: the GPU (those the plan doesn't offer
 * dimmed, each one's rate once it has run), the text model (Colab's and
 * this machine's, or none for Whisper alone), Whisper beside it, and how
 * long it may go unused before it's released; and Start, Apply or Stop.
 * The choice is sxn-models' settings, written as it's made: a machine
 * running goes on with what it has until Apply. */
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
#include <time.h>

#include "scionux.h"
#include "colab.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

#define GL_HERO "\U000f08ae"   /* an expansion card: a GPU */

static const Backend *backend;

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, anchor, grabbed;
static double ox, oy, cw;             /* the content's corner and width */
static double px = -1, py = -1;       /* the pointer, in the window */
static guint redrawid, tickid, tipid;

/* Wayland: a surface over the output, the card drawn in its rectangle */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset;

/* What can be pointed at or reached with the keys, as drawn last, in
 * drawing order. The cursor is one: the pointer's, or the keys' (bykey). */
enum { H_GPU, H_MODEL, H_WHISPER, H_IDLE, H_START, H_APPLY, H_STOP, H_SIGNIN };
typedef struct {
	DvRect r;
	int kind, index, off;            /* off: shown, but does nothing */
	char tip[200];
} Hit;
static Hit hits[48];
static int nhits, cursor = -1, bykey, tipshown;
static int curkind = -1, curindex;   /* the cursor's hit, kept while the hits are drawn again */

/* What was clicked, shown until the runtime folder says something new. */
static char pend[16], pendfrom[16];
static gint64 pendat;

/* ------------------------------------------------------------------ model */

static int
findmodel(const char *name)
{
	int i;

	for (i = 0; i < co.nmodels; i++)
		if (!strcmp(co.models[i].name, name))
			return i;
	return -1;
}

static int
alone(void)
{
	return !strcmp(co.text, "none");
}

static int
needof(const char *name)
{
	int i = findmodel(name);

	return i >= 0 ? co.models[i].need : GPU_T4;
}

/* The GPU a start asks for: the one chosen, unless the model needs more. */
static int
effgpu(void)
{
	int need = needof(co.text);

	return co.gpu < 0 || co.gpu < need ? need : co.gpu;
}

static int
whisperon(void)
{
	return co.whisper || alone();
}

static const char *
shown(void)
{
	return *pend ? pend : co.phase;
}

static int
isphase(const char *ph)
{
	return !strcmp(shown(), ph);
}

/* A machine, or one on its way. */
static int
up(void)
{
	return isphase("asking") || isphase("setup") || isphase("running") || isphase("reconnecting") ||
	       isphase("starting");
}

/* What runs isn't what's chosen. */
static int
differs(void)
{
	return strcmp(co.model, co.text) || co.mgpu != effgpu() || co.mwhisper != whisperon();
}

static const char *
modeltitle(const char *name)
{
	int i = findmodel(name);

	return !strcmp(name, "none") ? "Whisper alone" : i >= 0 ? co.models[i].title : name;
}

/* A duration, as "1 h 12 min". */
static void
duration(long seconds, char *out, size_t size)
{
	long m = seconds / 60;

	if (m < 1)
		snprintf(out, size, "less than a minute");
	else if (m < 60)
		snprintf(out, size, "%ld min", m);
	else if (m % 60 == 0)
		snprintf(out, size, "%ld h", m / 60);
	else
		snprintf(out, size, "%ld h %ld min", m / 60, m % 60);
}

/* ----------------------------------------------------------------- layout */

/* Metric hinting off, as the other panels: their sizes are measured with
 * fractional advances. */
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
addhit(DvRect r, int kind, int index, int off, const char *tip)
{
	Hit *h;

	if (nhits >= (int)LENGTH(hits))
		return;
	h = &hits[nhits++];
	h->r = r, h->kind = kind, h->index = index, h->off = off;
	snprintf(h->tip, sizeof h->tip, "%s", tip ? tip : "");
}

/* Under the pointer, or the keys' cursor. */
static int
lit(int kind, int index, DvRect r)
{
	if (bykey)
		return curkind == kind && curindex == index;
	return dv_in(r, px, py);
}

/* Text wrapped to w; its height. */
static double
wrapped(cairo_t *cr, const char *text, int px_, int weight, double x, double y, double w, int draw)
{
	PangoLayout *l = dv_text(cr, font, text, px_, weight);
	PangoRectangle ink, log;

	pango_layout_set_width(l, (int)(w * PANGO_SCALE));
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	pango_layout_get_extents(l, &ink, &log);
	if (draw) {
		cairo_move_to(cr, x, y);
		pango_cairo_show_layout(cr, l);
	}
	g_object_unref(l);
	return ceil(log.height / (double)PANGO_SCALE);
}

static const char *
meta(void)
{
	static char text[64];

	if (isphase("asking") || isphase("starting"))
		return "ASKING COLAB";
	if (isphase("setup"))
		return "SETTING UP";
	if (isphase("running")) {
		snprintf(text, sizeof text, "RUNNING ON %s %s", co.mgpu < 0 || !article(co.mgpu)[1] ? "A" : "AN",
		         co.mgpu >= 0 ? gpunames[co.mgpu] : "GPU");
		return text;
	}
	if (isphase("reconnecting"))
		return "RECONNECTING";
	if (isphase("releasing") || isphase("stopping"))
		return "RELEASING";
	if (isphase("failed"))
		return "IT FAILED";
	return "OFF";
}

/* The glyph, "Colab GPU" and what it's doing; the units left at the
 * right. */
static double
hero(cairo_t *cr, double y, int draw)
{
	char units[32];
	const char *under = "units left";
	double tw = 0, th = 0, uh = dv_textheight(cr, font, DV_HEADING), ch = dv_textheight(cr, font, DV_CAPTION), h;
	const double *metac = isphase("running") ? theme.accent : isphase("failed") ? theme.urgent : NULL;

	*units = '\0';
	if (co.cli && co.account == ACCOUNT_OK)
		snprintf(units, sizeof units, "%.1f", co.balance);
	else if (co.cli && co.account == ACCOUNT_CHECKING)
		snprintf(units, sizeof units, "\u2026");
	if (*units) {
		tw = fmax(dv_textwidth(cr, font, units, DV_HEADING, PANGO_WEIGHT_BOLD),
		          dv_textwidth(cr, font, under, DV_CAPTION, PANGO_WEIGHT_NORMAL));
		th = uh + ch;
	}
	h = dv_hero(cr, &theme, font, ox, y, cw, GL_HERO, theme.fg, 1, "Colab GPU", meta(), metac, 1, tw, th, draw);
	if (draw && *units) {
		dv_rgba(cr, theme.fg, 1);
		dv_label(cr, font, units, DV_HEADING, PANGO_WEIGHT_BOLD, ox + cw, y + (h - th) / 2, 0, DV_RIGHT);
		dv_darker(cr, theme.fg, 1.55, 1);
		dv_label(cr, font, under, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + cw, y + (h - th) / 2 + uh, 0, DV_RIGHT);
	}
	return h;
}

/* What runs and for how long, or why nothing does. */
static double
status(cairo_t *cr, double y0, int draw)
{
	char a[256], b[160], c[160], t[64], at[16];
	double y = y0;
	time_t now = time(NULL);
	const double *firstc = theme.fg;

	*a = *b = *c = '\0';
	if (!co.cli) {
		snprintf(a, sizeof a, "The Colab CLI isn't installed.");
		snprintf(b, sizeof b, "In a terminal: uv tool install google-colab-cli");
	} else if (isphase("asking") || isphase("starting")) {
		/* what sxn-models says once it has started; until then, not what came before */
		snprintf(a, sizeof a, "%s", !strcmp(co.phase, "asking") && *co.detail ? co.detail : "Asking Colab for a machine");
		snprintf(b, sizeof b, "Then it fetches the models, a few minutes.");
	} else if (isphase("setup")) {
		snprintf(a, sizeof a, "%s", co.detail);
		snprintf(b, sizeof b, "Setting up takes a few minutes; it goes on if this closes.");
	} else if (isphase("running") || isphase("reconnecting")) {
		if (co.mgpu >= 0)
			snprintf(t, sizeof t, " on %s %s", article(co.mgpu), gpunames[co.mgpu]);
		else
			*t = '\0';
		if (!strcmp(co.model, "none"))
			snprintf(a, sizeof a, "Whisper alone%s", t);
		else
			snprintf(a, sizeof a, "%s%s%s", modeltitle(co.model), co.mwhisper ? " and Whisper" : "", t);
		if (isphase("reconnecting")) {
			snprintf(b, sizeof b, "The connection dropped; making it again.");
		} else if (co.since > 0) {
			duration(now - co.since, t, sizeof t);
			if (co.rate * (now - co.since) / 3600.0 >= 0.05)
				snprintf(b, sizeof b, "Running %s \u00b7 about %.1f units so far", t,
				         co.rate * (now - co.since) / 3600.0);
			else
				snprintf(b, sizeof b, "Running %s", t);
		}
		if (co.idle > 0 && co.used > 0) {
			time_t when = co.used + co.idle * 60;

			if (when <= now + 60) {
				snprintf(c, sizeof c, "Released within a minute unless it's used");
			} else {
				strftime(at, sizeof at, "%H:%M", localtime(&when));
				snprintf(c, sizeof c, "Released at %s unless it's used", at);
			}
		} else if (co.idle == 0) {
			snprintf(c, sizeof c, "Runs until you stop it");
		}
	} else if (isphase("releasing") || isphase("stopping")) {
		snprintf(a, sizeof a, "Giving the machine back to Colab");
	} else {
		if (isphase("failed")) {
			snprintf(a, sizeof a, "%s", *co.detail ? co.detail : "It failed");
			firstc = theme.urgent;
		} else {
			snprintf(a, sizeof a, "Nothing runs, so nothing is spent.");
		}
		if (co.account == ACCOUNT_SIGNIN) {
			snprintf(b, sizeof b, "Sign in to Colab to see your units and start a machine.");
		} else if (isphase("failed") &&
		           (!strncmp(co.detail, "Colab has no ", 13) || !strncmp(co.detail, "Colab didn't ", 13))) {
			/* sxn-models' words when Colab had no machine free */
			snprintf(b, sizeof b, "Try again in a while, or another GPU.");
		} else if (co.account == ACCOUNT_NOANSWER) {
			snprintf(b, sizeof b, "Colab doesn't answer; your units show when it does.");
		} else if (co.account == ACCOUNT_OK) {
			int g = effgpu();
			double hours = co.rates[g] > 0 ? co.balance / co.rates[g] : -1;

			if (hours >= 2)
				snprintf(b, sizeof b, "Your units last about %.0f hours on %s %s.", hours, article(g), gpunames[g]);
			else if (hours >= 0)
				snprintf(b, sizeof b, "Your units last less than two hours on %s %s.", article(g), gpunames[g]);
			else
				snprintf(b, sizeof b, "%s %s's rate shows once one has run.", article(g)[1] ? "An" : "A",
				         gpunames[g]);
		}
	}
	if (draw)
		cairo_set_source_rgba(cr, firstc[0], firstc[1], firstc[2], 1);
	y += wrapped(cr, a, DV_BODY, PANGO_WEIGHT_NORMAL, ox, y, cw, draw);
	if (draw)
		dv_darker(cr, theme.fg, 1.55, 1);
	if (*b)
		y += 2 + wrapped(cr, b, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y + 2, cw, draw);
	if (*c)
		y += 2 + wrapped(cr, c, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y + 2, cw, draw);
	return y - y0;
}

/* The GPUs, a tile each: its name, memory and rate. */
static double
gpus(cairo_t *cr, double y0, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), nameh = dv_textheight(cr, font, DV_BODY);
	double capth = dv_textheight(cr, font, DV_CAPTION), tileh = 6 + nameh + 1 + capth + 1 + capth + 6, cell, cx;
	char mem[16], rate[24], tip[200];
	int g, state, off;

	if (!draw)
		return headh + 8 + tileh;
	dv_header(cr, &theme, font, "GPU", ox, y0);
	cell = (cw - 6 * (NGPUS - 1)) / NGPUS;
	for (g = 0; g < NGPUS; g++) {
		DvRect r = { ox + g * (cell + 6), y0 + headh + 8, cell, tileh };

		off = co.offered[g] == 0;
		snprintf(mem, sizeof mem, "%d GB", gpumemory[g]);
		/* five tiles leave room for about nine letters; the tooltip says it whole */
		if (off)
			snprintf(rate, sizeof rate, "off plan");
		else if (co.rates[g] > 0)
			snprintf(rate, sizeof rate, "%.2f/h", co.rates[g]);
		else
			snprintf(rate, sizeof rate, "rate ?");
		state = DV_BORDERED;
		if (g == effgpu())
			state |= DV_CHOSEN;
		if (!off && lit(H_GPU, g, r))
			state |= DV_HOT;
		cairo_push_group(cr);
		dv_surface(cr, r, theme.fg, state);
		cx = r.x + r.w / 2;
		dv_rgba(cr, state & DV_HOT ? theme.accent : theme.fg, 1);
		dv_label(cr, font, gpunames[g], DV_BODY, PANGO_WEIGHT_BOLD, cx, r.y + 6, r.w - 8, DV_CENTER);
		dv_darker(cr, theme.fg, 1.55, 1);
		dv_label(cr, font, mem, DV_CAPTION, PANGO_WEIGHT_NORMAL, cx, r.y + 6 + nameh + 1, r.w - 8, DV_CENTER);
		dv_label(cr, font, rate, DV_CAPTION, PANGO_WEIGHT_NORMAL, cx, r.y + 6 + nameh + 1 + capth + 1, r.w - 8,
		         DV_CENTER);
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, off ? 0.45 : 1);
		if (off)
			snprintf(tip, sizeof tip, "Colab doesn't offer %s %s on your plan", article(g), gpunames[g]);
		else if (co.rates[g] > 0)
			snprintf(tip, sizeof tip, "%d GB of memory, %.2f compute units an hour", gpumemory[g], co.rates[g]);
		else
			snprintf(tip, sizeof tip, "%d GB of memory; its rate shows once one has run", gpumemory[g]);
		addhit(r, H_GPU, g, off, tip);
	}
	return headh + 8 + tileh;
}

/* A row of the model list: its title and what it's for, and at the right
 * its size over the GPU it needs, or Running. */
static void
modelrow(cairo_t *cr, DvRect r, int index, const char *title, const char *about, double gib, int need)
{
	double nameh = dv_textheight(cr, font, DV_BODY), capth = dv_textheight(cr, font, DV_CAPTION), rw;
	char top[32], under[32], tip[200];
	const char *name = index < co.nmodels ? co.models[index].name : "none";
	int chosen = !strcmp(co.text, name), runs = up() && !strcmp(co.model, name), state = 0;

	if (runs)
		snprintf(top, sizeof top, "Running");
	else
		snprintf(top, sizeof top, "%.1f GB", gib * 1.073741824);
	if (need > GPU_T4)
		snprintf(under, sizeof under, "%s and up", gpunames[need]);
	else
		*under = '\0';
	if (chosen)
		state |= DV_CHOSEN;
	if (lit(H_MODEL, index, r))
		state |= DV_HOT;
	dv_surface(cr, r, theme.fg, state);
	rw = fmax(dv_textwidth(cr, font, top, DV_CAPTION, PANGO_WEIGHT_NORMAL),
	          dv_textwidth(cr, font, under, DV_CAPTION, PANGO_WEIGHT_NORMAL));
	dv_rgba(cr, state & DV_HOT ? theme.accent : theme.fg, 1);
	dv_label(cr, font, title, DV_BODY, chosen ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, r.x + 10, r.y + 5,
	         r.w - 20 - rw - 12, DV_LEFT);
	dv_darker(cr, theme.fg, 1.55, 1);
	dv_label(cr, font, about, DV_CAPTION, PANGO_WEIGHT_NORMAL, r.x + 10, r.y + 5 + nameh + 1, r.w - 20 - rw - 12,
	         DV_LEFT);
	if (runs)
		dv_rgba(cr, theme.accent, 1);
	dv_label(cr, font, top, DV_CAPTION, PANGO_WEIGHT_NORMAL, r.x + r.w - 10, r.y + 5 + (nameh - capth) / 2, 0,
	         DV_RIGHT);
	dv_darker(cr, theme.fg, 1.55, 1);
	dv_label(cr, font, under, DV_CAPTION, PANGO_WEIGHT_NORMAL, r.x + r.w - 10, r.y + 5 + nameh + 1, 0, DV_RIGHT);
	if (index >= co.nmodels)
		snprintf(tip, sizeof tip, "Only Whisper, for dictation: a T4 is enough");
	else if (need > effgpu())
		snprintf(tip, sizeof tip, "It needs %s %s or larger: choosing it chooses one", article(need), gpunames[need]);
	else
		snprintf(tip, sizeof tip, "%.1f GB, fetched by the machine itself", gib * 1.073741824);
	addhit(r, H_MODEL, index, 0, tip);
}

static double
modelsection(cairo_t *cr, double y0, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), nameh = dv_textheight(cr, font, DV_BODY);
	double rowh = 5 + nameh + 1 + dv_textheight(cr, font, DV_CAPTION) + 5, y = y0 + headh + 6;
	int i;

	if (draw)
		dv_header(cr, &theme, font, "MODEL", ox, y0);
	for (i = 0; i <= co.nmodels; i++) {
		DvRect r = { ox, y, cw, rowh };

		if (draw) {
			if (i < co.nmodels)
				modelrow(cr, r, i, co.models[i].title, co.models[i].about, co.models[i].gib, co.models[i].need);
			else
				modelrow(cr, r, i, "Whisper alone", "Dictation only, with no text model", co.speechgib, GPU_T4);
		}
		y += rowh;
	}
	return y - y0;
}

/* Whisper beside the text model: a switch. */
static double
whisperrow(cairo_t *cr, double y0, int draw)
{
	double nameh = dv_textheight(cr, font, DV_BODY), capth = dv_textheight(cr, font, DV_CAPTION), sw, sh;
	double h = fmax(nameh + 1 + capth, 0);
	char about[96];
	DvRect r;
	int state = 0;

	dv_switchsize(22, 3, &sw, &sh);
	h = fmax(h, sh);
	if (!draw)
		return h;
	r = (DvRect){ ox + cw - sw, y0 + (h - sh) / 2, sw, sh };
	if (alone())
		state |= DV_DISABLED;
	else if (lit(H_WHISPER, 0, (DvRect){ ox, y0, cw, h }))
		state |= DV_HOT;
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, "Dictation on the GPU", DV_BODY, PANGO_WEIGHT_NORMAL, ox, y0 + (h - nameh - 1 - capth) / 2,
	         cw - sw - 12, DV_LEFT);
	snprintf(about, sizeof about, "%s, %.1f GB", *co.speech ? co.speech : "Whisper", co.speechgib * 1.073741824);
	dv_darker(cr, theme.fg, 1.55, 1);
	dv_label(cr, font, about, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y0 + (h - nameh - 1 - capth) / 2 + nameh + 1,
	         cw - sw - 12, DV_LEFT);
	cairo_push_group(cr);
	dv_switch(cr, &theme, r.x, r.y, 22, 3, whisperon(), state);
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, alone() ? 0.45 : 1);
	addhit((DvRect){ ox, y0, cw, h }, H_WHISPER, 0, alone(),
	       alone() ? "Whisper alone is Whisper on" : "Whisper beside the text model, for dictation");
	return h;
}

/* How long it may go unused before it's released. */
static double
idlesection(cairo_t *cr, double y0, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), bh = dv_buttonheight(cr, font, DV_BODYSMALL, DV_PADY);
	double cell;
	int i, state;

	if (!draw)
		return headh + 8 + bh;
	dv_header(cr, &theme, font, "RELEASE IT WHEN UNUSED FOR", ox, y0);
	cell = (cw - 6 * ((int)LENGTH(idles) - 1)) / LENGTH(idles);
	for (i = 0; i < (int)LENGTH(idles); i++) {
		DvRect r = { ox + i * (cell + 6), y0 + headh + 8, cell, bh };

		state = DV_BORDERED;
		if (co.idle == idles[i])
			state |= DV_CHOSEN;
		if (lit(H_IDLE, i, r))
			state |= DV_HOT;
		dv_button(cr, &theme, font, r, idlelabels[i], DV_BODYSMALL, state);
		addhit(r, H_IDLE, i, 0,
		       idles[i] ? "Released once neither model has been used this long" : "Runs until you stop it");
	}
	return headh + 8 + bh;
}

/* Start, Apply or Stop, or Sign in. */
static double
buttons(cairo_t *cr, double y0, int draw)
{
	double bh = dv_buttonheight(cr, font, DV_BODY, DV_PADY + 2), half = (cw - 8) / 2;
	char label[64], tip[200];
	int g = effgpu(), state;

	if (!co.cli)
		return 0;
	if (!draw)
		return bh;
	if (co.account == ACCOUNT_SIGNIN && !up()) {
		DvRect r = { ox, y0, cw, bh };

		dv_button(cr, &theme, font, r, "Sign in to Colab", DV_BODY, DV_BORDERED | (lit(H_SIGNIN, 0, r) ? DV_HOT : 0));
		addhit(r, H_SIGNIN, 0, 0, "Sign in with your Google account, in a terminal");
	} else if (isphase("releasing") || isphase("stopping")) {
		DvRect r = { ox, y0, cw, bh };

		dv_button(cr, &theme, font, r, "Releasing\u2026", DV_BODY, DV_BORDERED | DV_DISABLED);
	} else if (up() && isphase("running") && differs()) {
		DvRect a = { ox, y0, half, bh }, s = { ox + half + 8, y0, half, bh };

		dv_button(cr, &theme, font, a, "Apply changes", DV_BODY, DV_BORDERED | (lit(H_APPLY, 0, a) ? DV_HOT : 0));
		if (co.mgpu != g)
			snprintf(tip, sizeof tip, "Release this machine for %s %s with the models chosen", article(g),
			         gpunames[g]);
		else
			snprintf(tip, sizeof tip, "Set the machine up again with the models chosen");
		addhit(a, H_APPLY, 0, 0, tip);
		dv_button(cr, &theme, font, s, "Stop", DV_BODY, DV_BORDERED | (lit(H_STOP, 0, s) ? DV_HOT : 0));
		addhit(s, H_STOP, 0, 0, "Release the machine; nothing more is spent");
	} else if (up()) {
		DvRect r = { ox, y0, cw, bh };

		dv_button(cr, &theme, font, r, "Stop and release", DV_BODY, DV_BORDERED | (lit(H_STOP, 0, r) ? DV_HOT : 0));
		addhit(r, H_STOP, 0, 0, "Release the machine; nothing more is spent");
	} else {
		DvRect r = { ox, y0, cw, bh };
		int off = co.offered[g] == 0 || (alone() && !whisperon());

		snprintf(label, sizeof label, "Start on %s %s", article(g), gpunames[g]);
		state = DV_BORDERED | (off ? DV_DISABLED : 0) | (!off && lit(H_START, 0, r) ? DV_HOT : 0);
		dv_button(cr, &theme, font, r, label, DV_BODY, state);
		if (co.offered[g] == 0)
			snprintf(tip, sizeof tip, "Colab doesn't offer %s %s on your plan", article(g), gpunames[g]);
		else if (co.rates[g] > 0)
			snprintf(tip, sizeof tip, "It spends %.2f compute units an hour until it's released", co.rates[g]);
		else
			snprintf(tip, sizeof tip, "It spends compute units until it's released");
		addhit(r, H_START, 0, off, tip);
	}
	return bh;
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy, h;
	int first = 1;

#define NEXT(x) do { if (!first) y += 12; first = 0; h = (x); y += h; } while (0)
	if (draw)
		nhits = 0;
	NEXT(hero(cr, y, draw));
	NEXT(status(cr, y, draw));
	if (co.cli) {
		NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
		NEXT(gpus(cr, y, draw));
		NEXT(modelsection(cr, y, draw));
		NEXT(whisperrow(cr, y, draw));
		NEXT(idlesection(cr, y, draw));
		NEXT(buttons(cr, y, draw));
		if (draw)
			dv_darker(cr, theme.fg, 1.55, 1);
		NEXT(wrapped(cr, "A machine spends units for as long as it runs, used or not; logging out releases it too.",
		             DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y, cw, draw));
	}
#undef NEXT
	return y - oy;
}

/* The tooltip of what's under the pointer, once it has rested there. */
static void
tooltip(cairo_t *cr)
{
	Hit *h;
	double th, ty;

	if (!tipshown || bykey || cursor < 0 || cursor >= nhits || !*hits[cursor].tip)
		return;
	h = &hits[cursor];
	th = dv_tooltipheight(cr, font, h->tip);
	ty = h->r.y + h->r.h + 4;
	if (ty + th > winh - DV_POPUPBORDER)
		ty = h->r.y - th - 4;
	dv_tooltip(cr, &theme, font, h->tip, h->r.x + h->r.w / 2, ty, DV_POPUPBORDER + 4, width - DV_POPUPBORDER - 4);
}

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	if (h != winh) {
		winh = h;
		if (!wl) {
			XResizeWindow(dpy, win, dv_pixels(width, xk), dv_pixels(winh, xk));
			dv_xresize(surface, width, winh);
		}
	}
}

static gboolean redrawnow(gpointer data);

/* The hits are drawn again each frame: the cursor follows its own. */
static void
findcursor(void)
{
	int i;

	cursor = -1;
	for (i = 0; i < nhits; i++)
		if (bykey ? hits[i].kind == curkind && hits[i].index == curindex : dv_in(hits[i].r, px, py))
			cursor = i;
}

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

	/* the card: the theme's background, a 2px border in the accent */
	dv_roundrect(cr, 0, 0, width, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, 1, 1, width - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);

	cairo_save(cr);
	dv_roundrect(cr, DV_POPUPBORDER, DV_POPUPBORDER, width - 2 * DV_POPUPBORDER, winh - 2 * DV_POPUPBORDER,
	             DV_RADIUS - DV_POPUPBORDER);
	cairo_clip(cr);
	layout(cr, 1);
	findcursor();
	tooltip(cr);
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

static void
redraw(void)
{
	if (!redrawid)
		redrawid = g_idle_add(redrawnow, NULL);
}

/* The time running and the release time move while a machine runs. */
static gboolean
tick(gpointer data)
{
	if (*pend && g_get_monotonic_time() - pendat > 10 * G_USEC_PER_SEC)
		*pend = '\0';
	redraw();
	return G_SOURCE_CONTINUE;
}

void
colabchanged(void)
{
	if (*pend && strcmp(co.phase, pendfrom))
		*pend = '\0';
	redraw();
}

/* ---------------------------------------------------------------- actions */

static void
setpend(const char *what)
{
	snprintf(pend, sizeof pend, "%s", what);
	snprintf(pendfrom, sizeof pendfrom, "%s", co.phase);
	pendat = g_get_monotonic_time();
}

/* A GPU chosen: a model too large for it gives way to the largest of
 * Colab's that fits. */
static void
pickgpu(int g)
{
	int i, best = -1;

	if (g < 0 || g >= NGPUS || co.offered[g] == 0)
		return;
	co.gpu = g;
	if (needof(co.text) > g) {
		for (i = 0; i < co.nmodels; i++)
			if (!co.models[i].here && co.models[i].need <= g && (best < 0 || co.models[i].need > co.models[best].need))
				best = i;
		if (best >= 0)
			snprintf(co.text, sizeof co.text, "%s", co.models[best].name);
	}
	backend->save();
}

/* A model chosen: the GPU chosen goes up to one it fits on (effgpu()
 * already counts the new model, so it can't tell), and stays there when a
 * smaller model is chosen next. Auto stays auto. */
static void
pickmodel(int i)
{
	int need;

	if (i < 0 || i > co.nmodels)
		return;
	snprintf(co.text, sizeof co.text, "%s", i < co.nmodels ? co.models[i].name : "none");
	need = needof(co.text);
	if (co.gpu >= 0 && co.gpu < need)
		co.gpu = need;
	backend->save();
}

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

static void
activate(int i)
{
	Hit *h;

	if (i < 0 || i >= nhits || hits[i].off)
		return;
	h = &hits[i];
	switch (h->kind) {
	case H_GPU:
		pickgpu(h->index);
		break;
	case H_MODEL:
		pickmodel(h->index);
		break;
	case H_WHISPER:
		co.whisper = !co.whisper;
		backend->save();
		break;
	case H_IDLE:
		co.idle = idles[h->index];
		backend->save();
		break;
	case H_START:
	case H_APPLY:
		backend->run();
		setpend("starting");
		break;
	case H_STOP:
		backend->stop();
		setpend("stopping");
		break;
	case H_SIGNIN:
		/* the terminal needs the keyboard this holds */
		backend->signin();
		quit();
		return;
	}
	redraw();
}

static gboolean
showtip(gpointer data)
{
	tipid = 0;
	tipshown = 1;
	redraw();
	return G_SOURCE_REMOVE;
}

/* The next hit that does something, from the cursor: dir 1 or -1. */
static void
movecursor(int dir)
{
	int i = bykey && cursor >= 0 ? cursor : dir > 0 ? -1 : nhits, n;

	for (n = 0; n < nhits; n++) {
		i = (i + dir + nhits) % nhits;
		if (!hits[i].off) {
			bykey = 1, tipshown = 0;
			cursor = i, curkind = hits[i].kind, curindex = hits[i].index;
			redraw();
			return;
		}
	}
}

static void
keyact(KeySym sym)
{
	switch (sym) {
	case XK_Escape:
		quit();
		return;
	case XK_Down: case XK_j: case XK_Right: case XK_l: case XK_Tab:
		movecursor(1);
		break;
	case XK_Up: case XK_k: case XK_Left: case XK_h: case XK_ISO_Left_Tab:
		movecursor(-1);
		break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (bykey && cursor >= 0)
			activate(cursor);
		break;
	}
}

static void
keypress(XKeyEvent *e)
{
	KeySym sym = XLookupKeysym(e, 0);

	if (dv_xlevelkey(e))
		return;
	if (sym == XK_Tab && (e->state & ShiftMask))
		sym = XK_ISO_Left_Tab;
	keyact(sym);
}

static void
motion(double x, double y)
{
	int i, at = -1;

	px = x, py = y;
	for (i = 0; i < nhits; i++)
		if (dv_in(hits[i].r, x, y))
			at = i;
	if (bykey || at != cursor) {
		bykey = 0, tipshown = 0;
		cursor = at;
		if (at >= 0)
			curkind = hits[at].kind, curindex = hits[at].index;
		if (tipid)
			g_source_remove(tipid);
		tipid = at >= 0 && *hits[at].tip ? g_timeout_add(tooltipms, showtip, NULL) : 0;
		redraw();
	}
}

static void
leave(void)
{
	px = py = -1;
	if (!bykey && cursor >= 0) {
		cursor = -1, tipshown = 0;
		redraw();
	}
}

static void
press(int x, int y, unsigned int button)
{
	int i;

	if (x < 0 || y < 0 || x >= width || y >= winh) {
		quit();
		return;
	}
	if (button != Button1)
		return;
	for (i = 0; i < nhits; i++)
		if (dv_in(hits[i].r, x, y)) {
			bykey = 0;
			activate(i);
			return;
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
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button);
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
		if (e->sym == XK_Tab && (e->mods & ShiftMask))
			keyact(XK_ISO_Left_Tab);
		else /* the key's own symbol, as XLookupKeysym(e, 0): h and H alike */
			keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		leave();
		break;
	}
}

static int
wmain(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr;

	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;
	cr = context(tmp);
	winh = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-colab", wconfigure, NULL);
	grabbed = 1;
	tickid = g_timeout_add(tickms, tick, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
	int i, xarg = -1, rx, ry, wx, wy;
	unsigned int mask;
	Window dummy;
	cairo_t *cr;
	cairo_surface_t *tmp;

	backend = &models;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--demo"))
			backend = &demo;
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: sxn-colab [--demo] [x]\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-colab: can't open the Wayland display\n", stderr);
			return 1;
		}
		dv_themedefaults(&theme);
		dv_themeload(&theme);
		if (!backend->start()) {
			fputs("sxn-colab: can't find the models' catalogs\n", stderr);
			return 1;
		}
		anchorset = xarg >= 0 || barx;
		anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : 0;
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-colab: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	if (!backend->start()) {
		fputs("sxn-colab: can't find the models' catalogs\n", stderr);
		return 1;
	}

	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	anchor = (int)((xarg >= 0 ? xarg : barx ? atoi(barx) : rx) / xk); /* on the root: pixels */
	place();
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;

	dv_xvisual(dpy, screen, &vis);
	tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cr = context(tmp);
	winh = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, width, winh, xk, "sxn-colab", "DROPDOWN_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = dv_xsurface(dpy, win, vis.visual, width, winh, xk);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-colab: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_xwatch(dpy, xevent, NULL);
	tickid = g_timeout_add(tickms, tick, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
