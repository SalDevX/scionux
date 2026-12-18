/*
 * sxn-intro: the animated welcome at a user's first login.
 *
 *   sxn-intro [--first] xfce    the logo is drawn, its wedge set, a greeting;
 *                               Return goes on to Xfce's tour (tour.c), and
 *                               any other key, or a while, opens the wedge
 *                               onto the desktop
 *   sxn-intro [--first] dwm     the same logo, then the screen splits into
 *                               tiles as dwm's dwindle does, each with a key
 *                               to try; Return goes on to the tour
 *   sxn-intro tour [xfce] [<chapter>]   a tour alone, dwm's unless named
 *   --first                     once a user (a stamp in ~/.local/state/scionux),
 *                               and never in the live session; the boot splash
 *                               has just played the logo's opening, so it
 *                               starts from the finished logo (run by hand, it
 *                               plays the whole opening)
 *   sxn-intro --frame xfce|dwm|[xfce:]<chapter>[.<row>] <ms> <w>x<h> <out.png> [<ms the exit began>]
 *                               one frame, without a display; a chapter's ms
 *                               count from when its row began
 *   sxn-intro --splash <dir> [<fps>]   the boot splash's pictures: the logo's
 *                               opening as frames, at 1x and 2x, and their
 *                               numbers for the Plymouth theme's script
 *
 * Before its greeting any key or click skips the Xfce one. A frame is drawn from the time alone,
 * in units of a 1280x800 stage scaled to the monitor, into an image of which
 * only the part that moves is drawn again and sent to the window.
 */
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pwd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cairo/cairo-xlib.h>

#include "stage.h"
#include "mark.h"


enum { XFCE, DWM };

/* When things happen, in seconds. */
typedef struct {
	double trace, fill, drop, land;   /* the logo: traced, filled, the wedge let go, set */
	double word, tag, greet, end;     /* the name, the line under it, the greeting, the way out */
} Times;
static const Times fulltimes[] = {
	[XFCE] = { 0.45, 1.95, 2.75, 3.20, 3.75, 4.75, 6.60, 26.0 },     /* it waits a while for the tour */
	[DWM]  = { 0.60, 1.60, 2.15, 2.55, 0, 0, 4.60, 1e9 },
};
/* A first login's: the boot splash has just played the logo's opening, so the
 * logo is there finished (drawn at its own time SET, long after its opening
 * ends), fading in, and the rest follows with the same gaps, sooner. */
static const Times firsttimes[] = {
	[XFCE] = { -2.40, -0.90, -0.10, 0.35, 0.90, 1.90, 3.75, 23.15 },
	[DWM]  = { -1.25, -0.25, 0.30, 0.70, 0, 0, 2.75, 1e9 },
};
static const Times *times = fulltimes;
static int set;                    /* the logo starts finished: times is firsttimes */
#define SET 60.0
#define TILES    6
#define SPLIT    0.26      /* between one tile and the next */
#define OPENFOR  1.25      /* the way out */

/* The keys taught, a tile each after the logo's. */
enum { MTERMINAL, MFIND, MSPACES, MNONE };
static const struct {
	int super;
	KeySym sym;
	const char *cap, *title, *about;
	int motif;
} lessons[TILES - 1] = {
	{ 1, XK_Return, "⏎",  "Open a terminal", "The next window makes room for itself.", MTERMINAL },
	{ 1, XK_space,  "Space",   "Find an app",     "Type a few letters.",                    MFIND },
	{ 1, XK_1,      "1 – 9", "Workspaces",   NULL,                                     MSPACES },
	{ 0, XK_F3,     "F3",      "See it all",      NULL,                                     MNONE },
	{ 1, XK_q,      "Q",       "Close",           NULL,                                     MNONE },
};

/* The boot splash's: the mark alone, sooner (see splash()). */
static const Times splashtimes = { 0.15, 1.15, 1.70, 2.10, 0, 0, 0, 3.90 };
static int nolight;                /* the light behind the mark left out: the splash draws it */

static int which;
static char name[64];
static double tried[TILES - 1];    /* when each key was tried, 0 not yet */
static int superdown, keydown = -1;
static int resting;               /* a chapter's row has come to rest */
static int openmap;               /* Super + / in the tour: the key map after it */

/* --------------------------------------------------------------- pieces */

static void
outline(cairo_t *cr, const Outline *o)
{
	int i;

	cairo_move_to(cr, o->p[0][0], o->p[0][1]);
	for (i = 1; i < o->n; i++)
		cairo_line_to(cr, o->p[i][0], o->p[i][1]);
	cairo_close_path(cr);
}

/* An outline drawn as far as p of its length, with the light at its tip. */
static void
trace(cairo_t *cr, const Outline *o, double p, double alpha)
{
	double total = 0, left, x = o->p[0][0], y = o->p[0][1];
	int i;

	if (p <= 0 || alpha <= 0)
		return;
	for (i = 0; i < o->n; i++)
		total += hypot(o->p[(i + 1) % o->n][0] - o->p[i][0], o->p[(i + 1) % o->n][1] - o->p[i][1]);
	left = total * p;
	cairo_move_to(cr, x, y);
	for (i = 0; i < o->n && left > 0; i++) {
		const double *a = o->p[i], *b = o->p[(i + 1) % o->n];
		double len = hypot(b[0] - a[0], b[1] - a[1]), q = MIN(1, left / len);

		x = lerp(a[0], b[0], q);
		y = lerp(a[1], b[1], q);
		cairo_line_to(cr, x, y);
		left -= len;
	}
	if (p >= 1)
		cairo_close_path(cr);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	dv_rgba(cr, blue, 0.10 * alpha);
	cairo_set_line_width(cr, 6);
	cairo_stroke_preserve(cr);
	dv_rgba(cr, blue, 0.22 * alpha);
	cairo_set_line_width(cr, 2.6);
	cairo_stroke_preserve(cr);
	dv_rgba(cr, pale, 0.95 * alpha);
	cairo_set_line_width(cr, 0.75);
	cairo_stroke(cr);
	if (p < 1) {
		double fade = MIN(1, MIN(p, 1 - p) * 12);

		shine(cr, x, y, 26, 0.75 * alpha * fade);
		shine(cr, x, y, 7, alpha * fade);
	}
}

/* The wedge's shape round its own middle, r from there to each side. */
static void
triangle(cairo_t *cr, double r)
{
	cairo_move_to(cr, -r * (1 + M_SQRT2), -r);
	cairo_line_to(cr, r * (1 + M_SQRT2), -r);
	cairo_line_to(cr, 0, r * M_SQRT2);
	cairo_close_path(cr);
}
#define WEDGER (28 / (1 + M_SQRT2))      /* the wedge's own r */
#define WEDGEX 138.0                     /* and its middle, in the mark */
#define WEDGEY WEDGER

/* The mark at time t of its timeline, in the mark's own units; letters is the
 * letters' alpha, and the wedge is left out once it is the way out. */
static void
drawmark(cairo_t *cr, double t, const Times *k, double letters, int withwedge)
{
	static const struct { double at, len; } pen[] = { { 0, 1.55 }, { 0.75, 0.75 }, { 0.3, 1.45 } };
	double speed = (k->fill - k->trace) / 1.5;
	double fill = part(t, k->fill, 0.95), drop = part(t, k->drop, k->land - k->drop), after = t - k->land;
	double lit, y, a;
	cairo_pattern_t *p;
	int i;

	/* the light behind it: faint while it's traced, a burst when the wedge is set */
	if (!nolight)
		shine(cr, MARKW / 2.0, 50, 270, 0.13 * part(t, k->trace, 1.2) * letters);
	if (after > 0 && !nolight)
		shine(cr, WEDGEX, WEDGEY, lerp(60, 330, dv_outcubic(clamp(after / 0.9))),
		      0.75 * pow(1 - clamp(after / 1.5), 2) * letters);

	for (i = 0; i < LEN(mark); i++)
		trace(cr, &mark[i], inout(part(t, k->trace + pen[i].at * speed, pen[i].len * speed)),
		      letters * (1 - part(t, k->fill + 0.25, 0.8)));

	/* the letters fill in behind an edge that crosses them at 45 degrees */
	if (fill > 0 && letters > 0) {
		double edge = lerp(-60, MARKW + 100 + 60, inout(fill));

		cairo_new_path(cr);
		for (i = 0; i < LEN(mark); i++)
			outline(cr, &mark[i]);
		if (fill < 1) {
			p = cairo_pattern_create_linear((edge - 60) / 2, (edge - 60) / 2, edge / 2, edge / 2);
			cairo_pattern_add_color_stop_rgba(p, 0, light[0], light[1], light[2], letters);
			cairo_pattern_add_color_stop_rgba(p, 0.75, pale[0], pale[1], pale[2], 0.7 * letters);
			cairo_pattern_add_color_stop_rgba(p, 1, pale[0], pale[1], pale[2], 0);
			cairo_set_source(cr, p);
			cairo_pattern_destroy(p);
		} else
			dv_rgba(cr, light, letters);
		cairo_fill_preserve(cr);
		/* the wedge lights the strokes round it as it lands */
		lit = after > 0 ? pow(1 - clamp(after / 1.8), 2) : 0;
		if (lit > 0.01) {
			p = cairo_pattern_create_radial(WEDGEX, WEDGEY, 8, WEDGEX, WEDGEY, lerp(40, 190, dv_outcubic(clamp(after / 0.6))));
			cairo_pattern_add_color_stop_rgba(p, 0, blue[0], blue[1], blue[2], 0.95 * lit * letters);
			cairo_pattern_add_color_stop_rgba(p, 1, blue[0], blue[1], blue[2], 0);
			cairo_set_source(cr, p);
			cairo_pattern_destroy(p);
			cairo_fill_preserve(cr);
		}
		cairo_new_path(cr);
	}

	if (after > 0 && after < 1.3) {
		/* rings of its own shape, and sparks */
		for (i = 0; i < 2; i++) {
			a = part(after, i * 0.16, 0.95);
			if (a <= 0 || a >= 1)
				continue;
			cairo_save(cr);
			cairo_translate(cr, WEDGEX, WEDGEY);
			triangle(cr, lerp(WEDGER, 105 - 30 * i, dv_outcubic(a)));
			cairo_restore(cr);
			dv_rgba(cr, pale, 0.55 * pow(1 - a, 2) * letters);
			cairo_set_line_width(cr, 0.8);
			cairo_stroke(cr);
		}
		for (i = 0; i < 34; i++) {
			double dir = 2 * M_PI * noise(i * 3 + 1), far = lerp(45, 190, noise(i * 3 + 2));
			double life = lerp(0.55, 1.25, noise(i * 3 + 3)), q = clamp(after / life), e = dv_outcubic(q);

			if (q >= 1)
				continue;
			cairo_save(cr);
			cairo_translate(cr, WEDGEX + cos(dir) * far * e, WEDGEY + sin(dir) * far * e * 0.75 + 26 * q * q);
			cairo_rotate(cr, dir + 3 * q);
			triangle(cr, lerp(0.7, 2.3, noise(i + 900)) * (1 - 0.6 * q));
			cairo_restore(cr);
			dv_rgba(cr, i % 3 ? blue : pale, 0.9 * (1 - q) * letters);
			cairo_fill(cr);
		}
	}

	/* the wedge: let go above, set in the cleft */
	if (drop > 0 && withwedge) {
		y = drop < 1 ? -190 * (1 - drop * drop * drop) : 1.6 * exp(-after * 11) * sin(after * 42);
		if (drop < 1) {
			/* streaks off its top edge, longest in the middle */
			for (i = 0; i < 13; i++) {
				double sx = 112 + i * 52 / 12.0, len = (30 + 95 * noise(i + 40)) * (1 - abs(i - 6) / 9.0) * drop;

				p = cairo_pattern_create_linear(0, y - len, 0, y);
				cairo_pattern_add_color_stop_rgba(p, 0, pale[0], pale[1], pale[2], 0);
				cairo_pattern_add_color_stop_rgba(p, 1, pale[0], pale[1], pale[2], 0.65 * drop);
				cairo_set_source(cr, p);
				cairo_set_line_width(cr, 0.5 + 0.6 * noise(i + 70));
				cairo_move_to(cr, sx, y - len);
				cairo_line_to(cr, sx, y);
				cairo_stroke(cr);
				cairo_pattern_destroy(p);
			}
			shine(cr, WEDGEX, y + 8, 70, 0.45 * drop);
		}
		cairo_save(cr);
		cairo_translate(cr, 0, y);
		outline(cr, &wedge);
		cairo_restore(cr);
		dv_rgba(cr, blue, part(drop, 0, 0.25) * letters);
		cairo_fill_preserve(cr);
		dv_rgba(cr, pale, (after > 0 ? 0.9 * pow(1 - clamp(after / 0.7), 2) : 0.35) * letters);
		cairo_fill(cr);
	}
}

/* The logo at the welcome's t: its own time, and how much of it shows (a
 * first login's is finished, and fades in from the time given). */
static double
marktime(double t)
{
	return set ? t + SET : t;
}

static double
markshows(double t, double from)
{
	return set ? dv_easeout(part(t, from, 0.6)) : 1;
}

/* ----------------------------------------------------------------- Xfce */

#define MARKAT 1.55            /* units of the stage to one of the mark */

/* where the mark stands: its top left, on the stage */
static void
markplace(double *x, double *y)
{
	*x = -MARKW * MARKAT / 2;
	*y = -145;
}

static void
drawxfce(cairo_t *cr, double t, double out)
{
	const Times *k = &times[XFCE];
	double x, y, a, letters = 1 - part(out, 0, 0.35);
	int i;

	markplace(&x, &y);
	cairo_save(cr);
	cairo_translate(cr, x, y);
	cairo_scale(cr, MARKAT, MARKAT);
	drawmark(cr, marktime(t), k, letters * markshows(t, 0.05), out <= 0);
	cairo_restore(cr);

	/* SCIONUX, each letter up out of a line */
	a = (1 - part(t, k->greet - 0.35, 0.35)) * letters;
	if (t > k->word && a > 0) {
		double s = 0.26, gone = 1 - a;

		cairo_save(cr);
		cairo_translate(cr, -WORDW * s / 2, 78 - 10 * gone);
		cairo_scale(cr, s, s);
		for (i = 0; i < WORDLETTERS; i++) {
			double p = dv_easeout(part(t, k->word + i * 0.075, 0.75));
			int j;

			if (p <= 0)
				continue;
			cairo_save(cr);
			cairo_rectangle(cr, 0, -8, WORDW, 116);
			cairo_clip(cr);
			cairo_translate(cr, 0, 112 * (1 - p));
			for (j = 0; j < LEN(word); j++)
				if (word[j].letter == i)
					outline(cr, &word[j]);
			cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
			dv_rgba(cr, light, a);
			cairo_fill(cr);
			cairo_restore(cr);
		}
		cairo_restore(cr);
	}
	/* the line under it, typed; its last mark is the cursor */
	if (t > k->tag - 0.3 && a > 0) {
		static const char line[] = "LESS IS MORE.";
		char typed[sizeof line + 1];
		int n = MAX(0, MIN((int)sizeof line - 1, (int)((t - k->tag) / 0.062)));
		double w = 14 * 14 * (0.6 + 0.28);

		memcpy(typed, line, n);
		typed[n] = '\0';
		x = -w / 2 + text(cr, mono, typed, 14, PANGO_WEIGHT_NORMAL, 0.28, -w / 2, 130 - 10 * (1 - a), 0, 0, light, 0.62 * a);
		if (n < (int)sizeof line - 1 || fmod(t - k->tag, 0.9) < 0.55)
			text(cr, mono, "_", 14, PANGO_WEIGHT_BOLD, 0, x, 130 - 10 * (1 - a), 0, 0, blue, a);
	}
	a = dv_easeout(part(t, k->greet, 1.1)) * letters;
	if (a > 0) {
		char hello[96];

		snprintf(hello, sizeof hello, name[0] ? "Welcome, %s" : "Welcome", name);
		text(cr, sans, hello, 46, PANGO_WEIGHT_LIGHT, 0.005, 0, 72 + 18 * (1 - a), 0, 1, light, a);
	}
	/* what next: a tour, or the desktop */
	a = dv_easeout(part(t, k->greet + 1.3, 0.9)) * letters;
	if (a > 0) {
		static const char *const caps[] = { "⏎", "Esc" }, *const says[] = { "A short tour", "The desktop" };
		double w = 0, ty = 166 + 10 * (1 - a);
		int tw;

		for (i = 0; i < 2; i++) {
			PangoLayout *l = dv_text(cr, sans, says[i], 64, PANGO_WEIGHT_NORMAL);

			pango_layout_get_pixel_size(l, &tw, NULL);
			g_object_unref(l);
			w += keycap(cr, caps[i], 0, 0, 13, 0, 0, 1, 0) + 10 + tw * 16 / 64.0 + (i ? 0 : 44);
		}
		for (i = 0, x = -w / 2; i < 2; i++) {
			x += keycap(cr, caps[i], x, ty, 13, 0, !i, a, 1) + 10;
			x += text(cr, sans, says[i], 16, PANGO_WEIGHT_NORMAL, 0, x, ty + 4, 0, 0, light, (i ? 0.5 : 0.8) * a) + 44;
		}
	}
}

/* The way out: the wedge grows past the screen's edges with the desktop in it.
 * Its middle's place on the stage, and how far it must reach. */
static void
aperture(double *x, double *y, double *reach)
{
	double left, right, top, bottom;

	markplace(x, y);
	*x += WEDGEX * MARKAT;
	*y += WEDGEY * MARKAT;
	left = *x + W / S / 2;
	right = W / S / 2 - *x;
	top = *y + H / S / 2;
	bottom = H / S / 2 - *y;
	*reach = MAX(top, (MAX(left, right) + bottom) / M_SQRT2) + 30;
}

static void
drawaperture(cairo_t *cr, double out)
{
	double x, y, reach, p = part(out, 0.1, OPENFOR - 0.1), r, rim;

	aperture(&x, &y, &reach);
	/* it gathers itself, then goes */
	r = WEDGER * MARKAT * (1 + 0.10 * sin(M_PI * part(out, 0, 0.45))) + (reach - WEDGER * MARKAT) * pow(p, 3.2);
	rim = MIN(r, lerp(WEDGER * MARKAT, 7, part(out, 0.12, 0.5)));
	cairo_save(cr);
	cairo_translate(cr, x, y);
	shine(cr, 0, 0, MIN(r * 3.4, 700), 0.30 * (1 - p));
	triangle(cr, r);
	dv_rgba(cr, blue, 1);
	cairo_fill(cr);
	if (r > rim) {
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		triangle(cr, r - rim);
		cairo_fill(cr);
		/* the glass takes a moment to clear */
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		triangle(cr, r - rim);
		dv_rgba(cr, blue, 0.55 * pow(1 - part(out, 0.15, 0.6), 2));
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

/* ------------------------------------------------------------------ dwm */

/* dwindle's tile i of n on the whole stage, as wm/dwm/config.h splits it */
static DvRect
dwindle(int i, int n)
{
	double x = -W / S / 2 + GAP, y = -H / S / 2 + GAP, w = W / S - 2 * GAP, h = H / S - 2 * GAP;
	int j;

	for (j = 0; j < i; j++) {
		if (j % 2 == 0) {
			w = (w - GAP) / 2;
			x += w + GAP;
		} else {
			h = (h - GAP) / 2;
			y += h + GAP;
		}
	}
	if (i < n - 1) {
		if (i % 2 == 0)
			w = (w - GAP) / 2;
		else
			h = (h - GAP) / 2;
	}
	return (DvRect){ x, y, w, h };
}

static double
splitat(int i)
{
	return i == 0 ? 0.15 : times[DWM].land + 0.10 + (i - 1) * SPLIT;
}

/* tile i at t: each new one takes half of the last one's room */
static DvRect
tileat(int i, double t)
{
	DvRect r = dwindle(i, i + 1), to;
	double p = settle(part(t, splitat(i), 0.55));
	int n;

	if (i == 0) {
		double c = dv_easeout(part(t, splitat(0), 0.7));

		r = (DvRect){ r.x + r.w * 0.03 * (1 - c), r.y + r.h * 0.03 * (1 - c), r.w * (1 - 0.06 * (1 - c)), r.h * (1 - 0.06 * (1 - c)) };
	} else if (i % 2 == 1) {          /* from the right edge, or the bottom one */
		r.x += r.w * (1 - p);
		r.w *= MAX(p, 0);
	} else {
		r.y += r.h * (1 - p);
		r.h *= MAX(p, 0);
	}
	for (n = i + 2; n <= TILES; n++) {
		p = settle(part(t, splitat(n - 1), 0.55));
		if (p <= 0)
			break;
		to = dwindle(i, n);
		r = (DvRect){ lerp(r.x, to.x, p), lerp(r.y, to.y, p), lerp(r.w, to.w, p), lerp(r.h, to.h, p) };
	}
	return r;
}

/* What the key does, acted out small in the tile's lower half. */
static void
motif(cairo_t *cr, int kind, DvRect r, double t, double alpha)
{
	double p, x, y, w;
	int i;

	if (kind == MTERMINAL) {
		static const char line[] = "echo \"less is more\"";
		char typed[sizeof line];
		int n = MAX(0, MIN((int)sizeof line - 1, (int)(fmod(t, 9) / 0.09) - 6));

		x = r.x + 34;
		y = r.y + r.h - 84;
		memcpy(typed, line, n);
		typed[n] = '\0';
		x += text(cr, mono, "❯ ", 17, PANGO_WEIGHT_BOLD, 0, x, y, 0, 0, blue, alpha);
		x += text(cr, mono, typed, 17, PANGO_WEIGHT_NORMAL, 0, x, y, 0, 0, light, 0.8 * alpha);
		if (fmod(t, 9) < 2.6 || fmod(t, 1.0) < 0.55) {
			cairo_rectangle(cr, x + 1, y + 2, 9, 20);
			dv_rgba(cr, light, 0.75 * alpha);
			cairo_fill(cr);
		}
		if (fmod(t, 9) > 2.9)
			text(cr, mono, "less is more", 17, PANGO_WEIGHT_NORMAL, 0, r.x + 34, y + 27, 0, 0, light, 0.5 * alpha);
	} else if (kind == MFIND) {
		static const double wide[] = { 0.62, 0.44, 0.53 };
		int on = (int)(t / 1.1) % 3;

		x = r.x + 28;
		y = r.y + r.h - 128;
		w = r.w - 56;
		for (i = 0; i < 3; i++) {
			if (i == on)
				dv_box(cr, (DvRect){ x - 10, y + i * 34 - 7, w + 20, 30 }, 7, blue, 0.22 * alpha, 0);
			dv_box(cr, (DvRect){ x, y + i * 34, 16, 16 }, 4, i == on ? pale : light, (i == on ? 0.85 : 0.22) * alpha, 0);
			dv_box(cr, (DvRect){ x + 28, y + i * 34 + 5, (w - 28) * wide[i], 6 }, 3, light, (i == on ? 0.75 : 0.18) * alpha, 0);
		}
	} else if (kind == MSPACES) {
		int on = (int)(t / 1.4) % 5;

		p = dv_easeout(part(fmod(t, 1.4), 0, 0.35));
		x = r.x + 28;
		y = r.y + r.h - 40;
		for (i = 0; i < 5; i++) {
			double grown = i == on ? p : i == (on + 4) % 5 ? 1 - p : 0;

			w = lerp(9, 30, grown);
			dv_roundrect(cr, x, y, w, 9, 4.5);
			dv_rgba(cr, grown > 0 ? blue : light, lerp(0.25, 1, grown) * alpha);
			cairo_fill(cr);
			x += w + 9;
		}
	}
}

static void
drawlesson(cairo_t *cr, int i, DvRect r, double t)
{
	double since = t - splitat(i + 1), a = dv_easeout(part(since, 0.30, 0.5));
	double lit = tried[i] ? 1 : 0, big = i == 0 ? 1.5 : i < 3 ? 1.12 : 0.86;
	double pad = i == 0 ? 34 : i < 3 ? 28 : 18, px = 17 * big, x = r.x + pad, y = r.y + pad - 6, w;
	const char *super = apple ? "\U000f0633" : "Super";

	if (a <= 0 || r.w < 60 || r.h < 60)
		return;
	y += 10 * (1 - a);
	if (lessons[i].super) {
		x += keycap(cr, super, x, y, px, superdown, lit, a, 1) + px * 0.55;
		keycap(cr, lessons[i].cap, x, y, px, keydown == i, lit, a, 1);
	} else
		keycap(cr, lessons[i].cap, x, y, px, keydown == i, lit, a, 1);
	x = r.x + pad;
	y += px * 2.1 + (i < 3 ? 20 : 14) * (i == 0 ? 1.2 : 1);
	w = text(cr, sans, lessons[i].title, i == 0 ? 30 : i < 3 ? 20 : 15, PANGO_WEIGHT_LIGHT, 0, x, y, 0, 0, light, a);
	if (tried[i])
		text(cr, mono, "\U000f012c", i == 0 ? 24 : i < 3 ? 17 : 13, PANGO_WEIGHT_NORMAL, 0, x + w + 10,
		     y + (i == 0 ? 3 : 1), 0, 0, pale, a * dv_easeout(part(t, tried[i], 0.4)));
	if (lessons[i].about)
		text(cr, sans, lessons[i].about, i == 0 ? 16 : 14, PANGO_WEIGHT_NORMAL, 0, x, y + (i == 0 ? 44 : 30), r.w - 2 * pad, 0, light, 0.55 * a);
	motif(cr, lessons[i].motif, r, since, a);
}

static void
drawdwm(cairo_t *cr, double t)
{
	const Times *k = &times[DWM];
	int i, j, focus = 0;
	double a, newest = 0;

	for (i = 0; i < TILES; i++)
		if (t >= splitat(i))
			focus = i;
	if (t > splitat(TILES - 1) + 0.7)
		focus = 0;
	for (i = 0; i < TILES - 1; i++)         /* the key tried last takes the focus, as a window would */
		if (tried[i] > newest) {
			newest = tried[i];
			focus = i + 1;
		}

	for (i = 0; i < TILES; i++) {
		DvRect r = tileat(i, t);
		double in = part(t, splitat(i), 0.25), flash;

		if (in <= 0 || r.w < 4 || r.h < 4)
			continue;
		cairo_save(cr);
		dv_roundrect(cr, r.x, r.y, r.w, r.h, 10);
		dv_rgba(cr, tile, in);
		cairo_fill_preserve(cr);
		cairo_save(cr);
		cairo_clip(cr);
		if (i == 0) {
			/* the logo, and the greeting once there's room to read */
			double s = MIN(MARKAT, r.w * 0.60 / MARKW), up = dv_easeout(part(t, k->land + 0.2, 1));
			double my = r.y + r.h / 2 - 50 * s - lerp(0, 92, up), cx = r.x + r.w / 2;
			char hello[96];

			cairo_save(cr);
			cairo_translate(cr, cx - MARKW * s / 2, my);
			cairo_scale(cr, s, s);
			drawmark(cr, marktime(t), k, markshows(t, 0.15), 1);
			cairo_restore(cr);
			a = dv_easeout(part(t, k->greet, 0.9));
			snprintf(hello, sizeof hello, name[0] ? "Welcome, %s" : "Welcome", name);
			text(cr, sans, hello, 40, PANGO_WEIGHT_LIGHT, 0, cx, my + 100 * s + 48 + 14 * (1 - a), r.w - 40, 1, light, a);
			a = dv_easeout(part(t, k->greet + 0.35, 0.9));
			text(cr, sans, "Here, windows arrange themselves\nand your hands stay on the keys.", 17, PANGO_WEIGHT_NORMAL, 0,
			     cx, my + 100 * s + 116 + 14 * (1 - a), r.w - 60, 1, light, 0.6 * a);
			a = dv_easeout(part(t, k->greet + 1.2, 0.9));
			for (j = 0; j < LEN(lessons) && tried[j]; j++)
				;
			text(cr, mono, j < LEN(lessons) ? "Try the keys, then Return for the tour" : "All of them! Press Return for the tour",
			     13, PANGO_WEIGHT_NORMAL, 0.02, cx, r.y + r.h - 52, r.w - 40, 1, light,
			     a * 0.6);
		} else
			drawlesson(cr, i - 1, r, t);
		flash = i > 0 && tried[i - 1] ? 1 - part(t, tried[i - 1], 0.7) : 0;
		if (flash > 0) {
			dv_rgba(cr, blue, 0.28 * flash * flash);
			cairo_paint(cr);
		}
		cairo_restore(cr);
		cairo_new_path(cr);
		dv_roundrect(cr, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 9);
		dv_rgba(cr, i == focus ? blue : light, (i == focus ? 0.95 : 0.09) * in);
		cairo_set_line_width(cr, 2);
		cairo_stroke(cr);
		cairo_restore(cr);
	}
}

/* The way out of dwm's: the tiles open one after another, last first, each
 * from corner to corner at 45 degrees, the desktop behind. */
static void
drawopening(cairo_t *cr, double out)
{
	DvRect tiles[TILES], r;
	int i, n = TILES;

	if (page)
		n = pagetiles(page, tiles);
	else
		for (i = 0; i < n; i++)
			tiles[i] = dwindle(i, n);
	for (i = 0; i < n; i++) {
		double gap = n == TILES ? 0.085 : 0.22, p = inout(part(out, (n - 1 - i) * gap, OPENFOR - (n - 1) * gap)), d;

		r = tiles[i];
		r = (DvRect){ r.x - GAP, r.y - GAP, r.w + 2 * GAP, r.h + 2 * GAP };
		d = (r.w + r.h) * p;
		if (p <= 0)
			continue;
		cairo_save(cr);
		cairo_rectangle(cr, r.x, r.y, r.w, r.h);
		cairo_clip(cr);
		cairo_move_to(cr, r.x, r.y);
		cairo_line_to(cr, r.x + d, r.y);
		cairo_line_to(cr, r.x, r.y + d);
		cairo_close_path(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_fill(cr);
		if (p < 1) {
			cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
			cairo_move_to(cr, r.x + d, r.y);
			cairo_line_to(cr, r.x, r.y + d);
			cairo_set_line_width(cr, 5);
			dv_rgba(cr, blue, 1);
			cairo_stroke(cr);
		}
		cairo_restore(cr);
	}
}

/* ---------------------------------------------------------------- frames */

/* What comes before the tour: Xfce's greeting or dwm's tiles. */
static void
drawfirst(cairo_t *cr, double t, double out)
{
	if (which == XFCE)
		drawxfce(cr, t, out);
	else
		drawdwm(cr, t);
}

/* The whole stage at t; out is how long ago the way out began, 0 before. */
static void
draw(cairo_t *cr, double t, double out)
{
	cairo_font_options_t *fo = cairo_font_options_create();
	double p;
	int from;

	cairo_save(cr);
	/* text is set large and scaled down: hinted, its edges were cut off */
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
	cairo_set_font_options(cr, fo);
	cairo_font_options_destroy(fo);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, ground[0], ground[1], ground[2], 1);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	cairo_translate(cr, W / 2.0, H / 2.0);
	cairo_scale(cr, S, S);
	/* a chapter slides in from its side, as a workspace does */
	if ((p = turning(t, &from)) < 1) {
		cairo_save(cr);
		cairo_translate(cr, (page > from ? -1 : 1) * W / S * p, 0);
		from ? drawpage(cr, from, t) : drawfirst(cr, t, out);
		cairo_restore(cr);
		cairo_translate(cr, (page > from ? 1 : -1) * W / S * (1 - p), 0);
	}
	page ? drawpage(cr, page, t) : drawfirst(cr, t, out);
	if (out > 0 && (page || which == DWM))
		drawopening(cr, out);
	else if (out > 0)
		drawaperture(cr, out);
	cairo_restore(cr);
}

/* The part of the stage that moves at t, in pixels. One rectangle: picom's
 * xrender backend, the one a VM gets, blanks what lies between several. */
static cairo_rectangle_int_t
moving(double t, double out)
{
	DvRect u, r;
	int i, x0, y0, x1, y1;

	if (out > 0 || (which == DWM && t < times[DWM].greet + 2.5) || superdown || keydown >= 0)
		return (cairo_rectangle_int_t){ 0, 0, W, H };
	if (turning(t, &i) < 1 || (touring() && !resting))
		return (cairo_rectangle_int_t){ 0, 0, W, H };
	for (i = 0; i < LEN(tried); i++)
		if (tried[i] && t - tried[i] < 1)
			return (cairo_rectangle_int_t){ 0, 0, W, H };
	if (touring())
		u = tourline();
	else if (which == XFCE)
		u = t < times[XFCE].land + 1.9 ? (DvRect){ -530, -400, 1060, 800 }   /* the light's reach */
		                               : (DvRect){ -420, 55, 840, 160 };     /* the words */
	else {
		/* what the first three tiles act out, from the prompt down */
		u = tileat(1, t);
		r = tileat(2, t);
		u.y += u.h - 95;
		u.h = r.y + r.h - u.y;
	}
	x0 = MAX(0, floor(W / 2.0 + u.x * S) - 2);
	y0 = MAX(0, floor(H / 2.0 + u.y * S) - 2);
	x1 = MIN(W, ceil(W / 2.0 + (u.x + u.w) * S) + 2);
	y1 = MIN(H, ceil(H / 2.0 + (u.y + u.h) * S) + 2);
	return (cairo_rectangle_int_t){ x0, y0, MAX(0, x1 - x0), MAX(0, y1 - y0) };
}

static void
setstage(int w, int h)
{
	W = w;
	H = h;
	S = MIN(w / 1280.0, h / 800.0);
}

static void
whoami(void)
{
	struct passwd *pw = getpwuid(getuid());
	char vendor[64] = "";
	FILE *f;

	if (getenv("SXN_INTRO_NAME"))
		snprintf(name, sizeof name, "%s", getenv("SXN_INTRO_NAME"));
	else if (pw) {
		/* the first word of the full name, else the login */
		snprintf(name, sizeof name, "%s", pw->pw_gecos ? pw->pw_gecos : "");
		name[strcspn(name, ", ")] = '\0';
		if (!name[0])
			snprintf(name, sizeof name, "%s", pw->pw_name);
	}
	if ((f = fopen("/sys/class/dmi/id/sys_vendor", "r"))) {
		if (fgets(vendor, sizeof vendor, f))
			apple = !strncmp(vendor, "Apple", 5);
		fclose(f);
	}
}

/* ------------------------------------------------------------ the window */

static Display *dpy;
static Window win, root;
static DvVisual vis;
static int screen, mx, my, grabbed;
static Cursor blank;
static cairo_surface_t *image, *onwin;

/* Past the screen's edges by this, so picom's rounded corners fall outside. */
#define OVER 24

static void
place(void)
{
	int sw = DisplayWidth(dpy, screen), sh = DisplayHeight(dpy, screen), mw, mh;
	XWindowAttributes wa;

	/* Xlib's own idea of the size is the one at connection */
	if (XGetWindowAttributes(dpy, root, &wa)) {
		sw = wa.width;
		sh = wa.height;
	}
	dv_xmonitor(dpy, screen, 1, &mx, &my, &mw, &mh);
	if (mx + mw > sw || my + mh > sh || !mw) {
		mx = my = 0;
		mw = sw;
		mh = sh;
	}
	setstage(mw, mh);
	XMoveResizeWindow(dpy, win, -OVER, -OVER, sw + 2 * OVER, sh + 2 * OVER);
	if (onwin)
		cairo_surface_destroy(onwin);
	if (image)
		cairo_surface_destroy(image);
	onwin = cairo_xlib_surface_create(dpy, win, vis.visual, sw + 2 * OVER, sh + 2 * OVER);
	image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
}

/* The other monitors, and all of it before the first frame. */
static void
blackout(double alpha)
{
	cairo_t *cr = cairo_create(onwin);

	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	if (image && W > 0) {
		cairo_rectangle(cr, 0, 0, cairo_xlib_surface_get_width(onwin), cairo_xlib_surface_get_height(onwin));
		cairo_rectangle(cr, mx + OVER, my + OVER, W, H);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
		cairo_clip(cr);
	}
	cairo_set_source_rgba(cr, ground[0], ground[1], ground[2], alpha);
	cairo_paint(cr);
	cairo_destroy(cr);
}

static void
show(double t, double out, int all)
{
	static cairo_rectangle_int_t last;
	cairo_rectangle_int_t r = moving(t, out);
	cairo_t *cr = cairo_create(image);

	/* when another part starts to move, the one before is left as it ends */
	if (all || memcmp(&r, &last, sizeof r)) {
		last = r;
		r = (cairo_rectangle_int_t){ 0, 0, W, H };
	}
	cairo_rectangle(cr, r.x, r.y, r.width, r.height);
	cairo_clip(cr);
	draw(cr, t, out);
	cairo_destroy(cr);
	cr = cairo_create(onwin);
	cairo_translate(cr, mx + OVER, my + OVER);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_surface(cr, image, 0, 0);
	cairo_rectangle(cr, r.x, r.y, r.width, r.height);
	cairo_fill(cr);
	cairo_destroy(cr);
	XFlush(dpy);
}

/* Keys and pointer, asked for again until they're ours: at login something
 * else may hold them for a moment. */
static void
grab(void)
{
	if (!(grabbed & DV_GRABKEYBOARD) &&
	    XGrabKeyboard(dpy, win, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess)
		grabbed |= DV_GRABKEYBOARD;
	if (!(grabbed & DV_GRABPOINTER) &&
	    XGrabPointer(dpy, win, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, blank, CurrentTime) == GrabSuccess)
		grabbed |= DV_GRABPOINTER;
}

/* A key at t: which lesson it is, or whether it ends the intro. */
static int
onkey(XKeyEvent *e, int press, double t)
{
	KeySym sym = XLookupKeysym(e, 0);
	int i, super = e->state & Mod4Mask;

	if (press && dv_xlevelkey(e))         /* the volume and the screen still listen */
		return STAY;
	if (which == XFCE && !touring()) {
		if (!press || IsModifierKey(sym))
			return STAY;
		if (t > times[XFCE].greet && (sym == XK_Return || sym == XK_KP_Enter || sym == XK_Right)) {
			turn(1, t);
			return STAY;
		}
		return LEAVE;
	}
	if (touring())
		return tourkey(e, sym, press, t);
	if (sym == XK_Super_L || sym == XK_Super_R) {
		superdown = press;
		return tourkey(e, sym, press, t);
	}
	if (!press) {
		keydown = -1;
		return tourkey(e, sym, press, t);
	}
	if (super || sym == XK_F3 || sym == XF86XK_LaunchA) {
		if (t < splitat(TILES - 1) + 0.6)
			return STAY;
		if (sym >= XK_1 && sym <= XK_9)
			sym = XK_1;
		if (sym == XF86XK_LaunchA)    /* what F3 sends on a Mac */
			sym = XK_F3;
		for (i = 0; i < LEN(lessons); i++)
			if (lessons[i].sym == sym && !!super == lessons[i].super) {
				keydown = i;
				tried[i] = t;
			}
		return STAY;
	}
	if (t < splitat(1) && !IsModifierKey(sym) && sym != XK_Escape)
		return STAY;
	return tourkey(e, sym, press, t);
}

/* Puts the window back on top if another came up over it: the panel, the bar
 * and the dock start behind the intro. The stacking is asked for, since under
 * a compositor no window is told it's covered. */
static void
ontop(void)
{
	Window r, parent, *kids = NULL;
	XWindowAttributes wa;
	unsigned n = 0;

	if (!XQueryTree(dpy, root, &r, &parent, &kids, &n))
		return;
	while (n-- > 0 && kids[n] != win)
		if (XGetWindowAttributes(dpy, kids[n], &wa) && wa.map_state == IsViewable && wa.class == InputOutput) {
			XRaiseWindow(dpy, win);
			break;
		}
	if (kids)
		XFree(kids);
}

static int
xerror(Display *d, XErrorEvent *e)
{
	return 0;       /* a window gone before we asked about it */
}

static void
run(int chapter)
{
	struct timespec start;
	double t = 0, out = 0, began = 0, raised = 0, drawn = 0, next, now, touched = 0;
	double cost, worst = 0, sum = 0, wait;
	int all = 1, done = 0, frames = 0, restacked = 1, leave, toured = 0;
	Pixmap none;
	XColor black = { 0 };
	XEvent ev;

	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "sxn-intro: no display\n");
		exit(1);
	}
	XSetErrorHandler(xerror);
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, 0, 0, 10, 10, 1, "sxn-intro", which == DWM ? "DND" : "SPLASH");
	none = XCreateBitmapFromData(dpy, root, "\0", 1, 1);
	blank = XCreatePixmapCursor(dpy, none, none, &black, &black, 0, 0);
	XDefineCursor(dpy, win, blank);
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask);
	XSelectInput(dpy, root, StructureNotifyMask | SubstructureNotifyMask);
	place();
	XMapRaised(dpy, win);
	blackout(1);
	makeglow();
	grab();
	clock_gettime(CLOCK_MONOTONIC, &start);
	if (chapter)
		turn(chapter, 0);
	/* the Xfce one ends by itself unless the tour is taken; the other waits for a key */
	if (which == XFCE && !chapter)
		alarm(40);

	while (!done) {
		struct pollfd fd = { ConnectionNumber(dpy), POLLIN, 0 };

		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			now = dv_since(&start) / 1000;
			if (ev.type == Expose)
				all = 1;
			else if (ev.type == ConfigureNotify && ev.xconfigure.window == root) {
				place();
				all = 1;
			} else if ((ev.type == MapNotify && ev.xmap.window != win) ||
			         (ev.type == ConfigureNotify && ev.xconfigure.window != win))
				restacked = 1;
			else if (ev.type == KeyRelease && XPending(dpy)) {
				XEvent peek;

				XPeekEvent(dpy, &peek);
				if (peek.type == KeyPress && peek.xkey.keycode == ev.xkey.keycode && peek.xkey.time == ev.xkey.time)
					XNextEvent(dpy, &peek);       /* a key held, repeating */
				else
					onkey(&ev.xkey, 0, now);
			} else if (ev.type == KeyRelease)
				onkey(&ev.xkey, 0, now);
			else if (ev.type == KeyPress || (ev.type == ButtonPress && ev.xbutton.button <= 3)) {
				touched = now;
				if (ev.type == KeyPress)
					leave = onkey(&ev.xkey, 1, now);
				else if (page < tourpages() && !began && (which == DWM || page || now > times[XFCE].greet)) {
					/* a click goes on too, the right button back */
					if (which == XFCE || now > splitat(TILES - 1))
						turn(page + (ev.xbutton.button == 3 ? -1 : 1), now);
					leave = STAY;
				} else
					leave = LEAVE;
				if (leave == LEAVEFORMAP)
					openmap = 1;
				if (leave == STAY)
					;
				else if (began)
					done = 1;                     /* a second one doesn't wait */
				else if (now > 0.4)
					began = now;
			}
		}
		now = dv_since(&start) / 1000;
		if (restacked && now - raised > 0.03) {
			ontop();
			raised = now;
			restacked = 0;
		}
		if (grabbed != (DV_GRABKEYBOARD | DV_GRABPOINTER) && !began)
			grab();
		if (touring() && !toured) {
			toured = 1;
			alarm(0);                        /* the tour is taken: it waits now */
		}
		if (!began && !toured && now >= times[which].end)
			began = now;
		/* Xfce's lock doesn't close it, as dwm's does, and can't take the
		 * keyboard from it: a tour left alone gives way to the desktop
		 * before the screensaver's five minutes */
		if (!began && toured && which == XFCE && now - touched > 240)
			began = now;
		t = began ? began : now;
		out = began ? now - began : 0;
		/* a chapter at rest: only a picture read ahead, or a short sleep */
		wait = !began && touring() ? stillfor(now) : 0;
		resting = wait > 0;
		if (resting && !all && now - drawn < (wait < 0.1 ? 0.05 : 1)) {
			tourahead();
			if (!XPending(dpy))
				poll(&fd, 1, 25);
			continue;
		}
		drawn = now;
		if (began && out >= OPENFOR)
			break;
		if (all)
			blackout(1);
		else if (began)
			blackout(1 - part(out, 0, OPENFOR * 0.8));
		cost = dv_since(&start);
		show(t, out, all);
		XSync(dpy, False);                       /* never ahead of the server */
		cost = dv_since(&start) - cost;
		sum += cost;
		worst = MAX(worst, cost);
		frames++;
		all = 0;
		/* every 16 ms while things move, half as often while it waits */
		next = now + (which == DWM && !began && now > times[DWM].greet + 2.5 && !superdown && keydown < 0 ? 0.033 : 0.0165);
		now = dv_since(&start) / 1000;
		if (next > now && !XPending(dpy))
			poll(&fd, 1, (int)((next - now) * 1000 + 0.5));
	}
	if (getenv("SXN_INTRO_STATS"))
		fprintf(stderr, "%d frames in %.1f s, %.1f ms each, %.1f at worst\n", frames,
		        dv_since(&start) / 1000, sum / MAX(frames, 1), worst);
	XUnmapWindow(dpy, win);
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XSync(dpy, False);
	XCloseDisplay(dpy);
}

/* ------------------------------------------------------------------ main */

/* Whether this user has yet to see it; from then on they have. */
static int
firsttime(void)
{
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	char path[4096], *p;
	FILE *f;

	if (!access("/run/archiso", F_OK) || !home)
		return 0;
	if (state && *state)
		snprintf(path, sizeof path, "%s/scionux/intro-%s", state, which == DWM ? "dwm" : "xfce");
	else
		snprintf(path, sizeof path, "%s/.local/state/scionux/intro-%s", home, which == DWM ? "dwm" : "xfce");
	if (!access(path, F_OK))
		return 0;
	for (p = path + 1; (p = strchr(p, '/')); p++) {
		*p = '\0';
		mkdir(path, 0755);
		*p = '/';
	}
	if (!(f = fopen(path, "w")))
		return 0;                /* it would come back at every login */
	fclose(f);
	return 1;
}

/* sxn-keys, beside us in session/: copies the key map or opens it. */
static void
keys(const char *what)
{
	char path[4200];
	ssize_t n = readlink("/proc/self/exe", path, sizeof path - 64);
	char *slash;

	path[n > 0 ? n : 0] = '\0';
	if (!(slash = strrchr(path, '/')))
		return;
	strcpy(slash, "/../session/sxn-keys");
	if (fork())
		return;
	setsid();
	if (!freopen("/dev/null", "w", stdout))
		_exit(127);
	execl(path, "sxn-keys", what, (char *)NULL);
	_exit(127);
}

static void
usage(void)
{
	fprintf(stderr, "usage: sxn-intro [--first] xfce|dwm\n"
	                "       sxn-intro tour [xfce] [<chapter>]\n"
	                "       sxn-intro --frame xfce|dwm|[xfce:]<chapter>[.<row>] <ms> <w>x<h> <out.png> [<exit ms>]\n"
	                "       sxn-intro --splash <dir> [<fps>]\n");
	exit(2);
}

/* ---------------------------------------------------------------- splash */

/* The mark at t into a surface, its origin at -x, -y pixels, k to a unit. */
static void
splashframe(cairo_surface_t *s, double t, double x, double y, double k)
{
	cairo_t *cr = cairo_create(s);

	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	cairo_translate(cr, -x, -y);
	cairo_scale(cr, k, k);
	drawmark(cr, t, &splashtimes, 1, 1);
	cairo_destroy(cr);
	cairo_surface_flush(s);
}

/* Writes a picture, saying so when it can't. */
static int
writepng(cairo_surface_t *s, const char *dir, const char *name)
{
	char path[4096 + 64];

	snprintf(path, sizeof path, "%s/%s", dir, name);
	if (cairo_surface_write_to_png(s, path) == CAIRO_STATUS_SUCCESS)
		return 0;
	fprintf(stderr, "sxn-intro: can't write %s\n", path);
	return 1;
}

/* The splash's mark is the size the welcome draws it on its 1280x800 stage:
 * SPLASHAT pixels to a unit of the mark at 1x, twice that at 2x. */
#define SPLASHAT MARKAT

/* One set of the splash's pictures, k pixels to a unit of the mark, into dir:
 * the frames, and the light. A frame is cut to what it draws, then widened to
 * have the mark's middle at its own, so the theme places it by its size. */
static int
splashset(const char *dir, double k, int fps, int n)
{
	/* room for all it draws, round the mark's own box, in its units */
	const double L = -150, T = -340, R = MARKW + 150, B = 220;
	/* the mark's middle, in pixels from its top left, on a pixel's corner in
	 * the room (cx, cy), so the frames' middle is the mark's at any k */
	double mx0 = MARKW / 2.0 * k, my0 = 50 * k;
	int cx = (int)ceil(mx0 - L * k), cy = (int)ceil(my0 - T * k);
	int w = cx + (int)ceil(R * k - mx0), h = cy + (int)ceil(B * k - my0);
	double ox = mx0 - cx, oy = my0 - cy;     /* the room's top left, from the mark's */
	int halo = (int)ceil(270 * k), i, x, y, mx, my, stride, bad = 0, b[4];
	cairo_surface_t *f, *c;
	char name[64];
	cairo_t *cr;

	if (mkdir(dir, 0755) && errno != EEXIST) {
		fprintf(stderr, "sxn-intro: can't make %s: %s\n", dir, strerror(errno));
		return 1;
	}
	f = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	stride = cairo_image_surface_get_stride(f);
	for (i = 0; i < n && !bad; i++) {
		cairo_surface_t *cut;
		unsigned char *d;

		splashframe(f, (double)i / fps, ox, oy, k);
		d = cairo_image_surface_get_data(f);
		b[0] = w, b[1] = h, b[2] = b[3] = -1;
		for (y = 0; y < h; y++)
			for (x = 0; x < w; x++)
				if (((uint32_t *)(void *)(d + y * stride))[x] >> 24) {
					b[0] = MIN(b[0], x), b[2] = MAX(b[2], x);
					b[1] = MIN(b[1], y), b[3] = MAX(b[3], y);
				}
		if (b[2] >= 0 && (!b[0] || !b[1] || b[2] == w - 1 || b[3] == h - 1)) {
			fprintf(stderr, "sxn-intro: the mark's frame %d doesn't fit its room\n", i);
			bad = 1;
		}
		/* nothing yet: two clear pixels each way */
		mx = b[2] < 0 ? 1 : MAX(cx - b[0], b[2] + 1 - cx);
		my = b[2] < 0 ? 1 : MAX(cy - b[1], b[3] + 1 - cy);
		cut = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 2 * mx, 2 * my);
		splashframe(cut, (double)i / fps, ox + cx - mx, oy + cy - my, k);
		snprintf(name, sizeof name, "frame-%03d.png", i);
		bad |= writepng(cut, dir, name);
		cairo_surface_destroy(cut);
	}
	cairo_surface_destroy(f);

	c = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 2 * halo, 2 * halo);
	cr = cairo_create(c);
	shine(cr, halo, halo, halo, 1);
	cairo_destroy(cr);
	bad |= writepng(c, dir, "halo.png");
	cairo_surface_destroy(c);
	return bad;
}

/* The boot splash's pictures, for Plymouth's script theme, which plays
 * pictures and can't draw: the mark's opening as transparent frames, each cut
 * to what it draws (Plymouth draws in software, and what it redraws is what
 * costs) and centred on the mark's middle, and the light behind the mark once,
 * at its size (halo.png), which the theme lays under the frames, faint, and
 * scales for the burst when the wedge is set. Two sets, 1x and 2x (SPLASHAT
 * pixels to a unit of the mark, and twice that), in folders of those names.
 * opening.script is the numbers the theme's script needs, in 1x's pixels from
 * the mark's top left (2x's are twice them), and seconds. */
static int
splash(const char *dir, int fps)
{
	const Times *s = &splashtimes;
	const double a = SPLASHAT;
	int n = (int)ceil(s->end * fps) + 1, k, bad = 0;
	char path[4096];
	FILE *out;

	makeglow();
	nolight = 1;
	for (k = 1; k <= 2 && !bad; k++) {
		snprintf(path, sizeof path, "%s/%dx", dir, k);
		bad = splashset(path, k * a, fps, n);
	}
	snprintf(path, sizeof path, "%s/opening.script", dir);
	if (bad || !(out = fopen(path, "w")))
		return 1;
	fprintf(out, "// The opening's numbers, from `sxn-intro --splash <dir> %d`: made, not\n"
	             "// written. Pixels at 1x (2x's are twice them), from the mark's top left; seconds.\n"
	             "OPENING_FPS = %d;\nOPENING_FRAMES = %d;\n"
	             "MARK_W = %g; MARK_H = %g;           // the frames' middle is the box's\n"
	             "HALO_X = %g; HALO_Y = %g; HALO_R = %g;    // the light behind: middle, radius\n"
	             "BURST_X = %g; BURST_Y = %g;          // the burst: round the wedge's middle,\n"
	             "BURST_R0 = %g; BURST_R1 = %g;            // growing from R0 to R1\n"
	             "TRACE = %g; LAND = %g; END = %g;          // the light starts; the wedge is set; all still\n",
	        fps, fps, n, MARKW * a, 100 * a, MARKW / 2.0 * a, 50 * a, 270 * a,
	        WEDGEX * a, WEDGEY * a, 60 * a, 330 * a, s->trace, s->land, s->end);
	return fclose(out) != 0;
}

int
main(int argc, char **argv)
{
	int first = argc > 1 && !strcmp(argv[1], "--first"), frame = argc > 1 && !strcmp(argv[1], "--frame"), w, h, chapter = 0;
	const char *kind = argc > 1 + (first || frame) ? argv[1 + (first || frame)] : "";

	if (argc > 2 && !strcmp(argv[1], "--splash"))
		return splash(argv[2], argc > 3 ? atoi(argv[3]) : 30);
	if (!strcmp(kind, "tour") && !frame && !first) {
		int x = argc > 2 && !strcmp(argv[2], "xfce");

		which = x ? XFCE : DWM;
		chapter = argc > 2 + x ? atoi(argv[2 + x]) : 1;
	} else if (frame && !strncmp(kind, "xfce:", 5)) {     /* a chapter of Xfce's */
		which = XFCE;
		if (*(kind += 5) < '1' || *kind > '9')
			usage();
	} else if (!strcmp(kind, "dwm") || (frame && *kind >= '1' && *kind <= '9'))
		which = DWM;
	else if (!strcmp(kind, "xfce"))
		which = XFCE;
	else
		usage();
	if (first || (frame && getenv("SXN_INTRO_FIRST"))) {
		set = 1;
		times = firsttimes;
	}
	tourbook(which == XFCE);
	whoami();
	if (frame) {
		cairo_surface_t *s;
		cairo_t *cr;
		double t, out = 0;
		const char *keys = getenv("SXN_INTRO_TRIED");   /* lessons done, as "0 3" */

		if (argc < 6 || sscanf(argv[4], "%dx%d", &w, &h) != 2 || w < 100 || h < 100)
			usage();
		for (; keys && *keys; keys++)
			if (*keys >= '0' && *keys < '0' + LEN(lessons))
				tried[*keys - '0'] = atof(argv[3]) / 1000 - 0.25;
		t = atof(argv[3]) / 1000;
		if (*kind >= '1' && *kind <= '9') {
			char row[64];

			snprintf(row, sizeof row, "%s@%f", kind, t);
			tourtry(row, 20);
			t = 20;
		}
		if (argc > 6) {
			out = MAX(0.001, t - atof(argv[6]) / 1000);
			t = atof(argv[6]) / 1000;
		}
		setstage(w, h);
		makeglow();
		s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
		cr = cairo_create(s);
		draw(cr, t, out);
		cairo_destroy(cr);
		return cairo_surface_write_to_png(s, argv[5]) != CAIRO_STATUS_SUCCESS;
	}
	if (first && !firsttime())
		return 0;
	if (which == DWM)
		keys("copy");
	run(chapter);
	if (openmap)
		keys(NULL);
	return 0;
}
