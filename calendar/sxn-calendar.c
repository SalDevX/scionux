/* sxn-calendar: the clock panel,
 * dropping from the bar under the clock.
 *
 *   sxn-calendar [--today YYYY-MM-DD] [x]
 *
 * x is where along the bar to open (sxn-bar passes SXN_BAR_X); without
 * either, under the pointer. --today pretends it's that day, for trying it.
 * Escape or a click outside closes it.
 *
 * Today written out large, the year's progress (and a life's, once a birth
 * year is set: double-click the year), the moon (its phase, how much of it
 * is lit and the next of its four phases), and the month as a grid with ISO
 * week numbers, today ringed and the days of the moon's phases marked with
 * it (lib/moon.c: their true times, to a minute; a tooltip gives the time). h/l or [ ] step a month, j/k or { } a year, the
 * wheel a month; t, Enter or a click on the date come back to today; w or a
 * click on W starts weeks on the other day. Settings are kept in
 * ~/.config/scionux/calendar. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <glib.h>
#include <glib-unix.h>
#include <langinfo.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "scionux.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

#define GL_CALENDAR "\U000f00ed"
#define GL_PREV     "\U000f0141"
#define GL_NEXT     "\U000f0142"

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winw, winh, anchor;
static double ox, oy, cw;
static double px = -1, py = -1;
static guint redrawid;

/* Wayland: a surface over the output, the card drawn in its rectangle at
 * winx, winy, so that a click outside it is seen and closes it */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset;

/* today, and the month in view */
static int tyear, tmonth, tday;       /* month 0 to 11 */
static int vyear, vmonth;
static const char *fixedtoday;

/* settings: the week's first day (0 Sunday), a birth year, a lifespan */
static int weekstart = 1, birthyear, lifespan = 90;

/* the life editor, opened by a double click on the year */
static int editing, editfield;
static char born[8], liveto[8];
static Time lastclick;

/* what can be pointed at */
enum { H_HERO, H_WEEKSTART, H_PREV, H_NEXT, H_YEAR, H_LIFE, H_MOON, H_GRID, H_MOONDAY, H_BORN, H_LIVETO };
typedef struct {
	DvRect r;
	int kind;
	const char *tip;
} Hit;
static Hit hits[24];
static int nhits;
static char weektip[64], moontip[96], daytips[8][48];
static long long markms[8]; /* the phase each day's mark is for */
static int tiphit = -1;
static guint tipid;

/* ------------------------------------------------------------------ dates */

static int
isleap(int y)
{
	return (y % 4 == 0 && y % 100) || y % 400 == 0;
}

/* days since 1970-01-01, proleptic Gregorian */
static long
daynum(int y, int m, int d)
{
	long a;

	m += 1;
	if (m <= 2)
		y--, m += 12;
	a = 365L * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 1;
	return a - 719468L;
}

static int
weekday(int y, int m, int d)
{
	return (int)(((daynum(y, m, d) % 7) + 11) % 7); /* 1970-01-01 was a Thursday */
}

static void
fromdaynum(long n, int *y, int *m, int *d)
{
	struct tm tm;
	time_t t = (time_t)n * 86400;

	gmtime_r(&t, &tm);
	*y = tm.tm_year + 1900, *m = tm.tm_mon, *d = tm.tm_mday;
}

/* The ISO week: the week of the Thursday in it */
static int
isoweek(int y, int m, int d)
{
	long n = daynum(y, m, d);
	int wd = weekday(y, m, d), ty, tm, td;

	wd = wd ? wd : 7;
	n += 4 - wd;
	fromdaynum(n, &ty, &tm, &td);
	return (int)((n - daynum(ty, 0, 1)) / 7) + 1;
}

static void
stepmonth(int delta)
{
	int n = vyear * 12 + vmonth + delta;

	vyear = n / 12, vmonth = n % 12;
}

static void
readtoday(void)
{
	time_t t = time(NULL);
	struct tm tm;

	if (fixedtoday && sscanf(fixedtoday, "%d-%d-%d", &tyear, &tmonth, &tday) == 3) {
		tmonth--;
		return;
	}
	localtime_r(&t, &tm);
	tyear = tm.tm_year + 1900, tmonth = tm.tm_mon, tday = tm.tm_mday;
}

static void
gototoday(void)
{
	vyear = tyear, vmonth = tmonth;
}

static double
yearprogress(void)
{
	int total = isleap(tyear) ? 366 : 365;

	return (double)(daynum(tyear, tmonth, tday) - daynum(tyear, 0, 1)) / total;
}

static int
age(void)
{
	return birthyear > 0 ? tyear - birthyear : 0;
}

/* names in the locale, as Qt's dayName and standaloneMonthName */
static void
datestr(char *out, size_t size, const char *fmt, int y, int m, int d)
{
	struct tm tm = { .tm_year = y - 1900, .tm_mon = m, .tm_mday = d, .tm_hour = 12 };

	tm.tm_wday = weekday(y, m, d);
	strftime(out, size, fmt, &tm);
}

static void
upper(char *s)
{
	char *u = g_utf8_strup(s, -1);

	strcpy(s, u);
	g_free(u);
}

/* ------------------------------------------------------------------- moon */

static const char *quarternames[] = { "New moon", "First quarter", "Full moon", "Last quarter" };
static const char *nextnames[] = { "new moon", "first quarter", "full moon", "last quarter" };
static const char *between[] = { "Waxing crescent", "Waxing gibbous", "Waning gibbous", "Waning crescent" };

/* The moment the moon is shown for: now, or noon of --today's day. */
static long long
momentms(void)
{
	struct tm tm = { .tm_year = tyear - 1900, .tm_mon = tmonth, .tm_mday = tday, .tm_hour = 12, .tm_isdst = -1 };

	if (!fixedtoday)
		return g_get_real_time() / 1000;
	return (long long)mktime(&tm) * 1000;
}

/* The day an instant falls on here, as daynum counts. */
static long
localday(long long ms)
{
	time_t t = ms / 1000;
	struct tm tm;

	localtime_r(&t, &tm);
	return daynum(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday);
}

static void
clockstr(char *out, size_t size, long long ms)
{
	time_t t = ms / 1000;
	struct tm tm;

	localtime_r(&t, &tm);
	strftime(out, size, "%H:%M", &tm);
}

/* -------------------------------------------------------------- settings */

static char *
settingspath(void)
{
	return g_build_filename(g_get_user_config_dir(), "scionux", "calendar", NULL);
}

static void
readsettings(void)
{
	char *path = settingspath(), line[128], key[32], value[64];
	FILE *f = fopen(path, "r");

	/* the locale's first weekday, as Qt's firstDayOfWeek */
	weekstart = (nl_langinfo(_NL_TIME_FIRST_WEEKDAY)[0] + 6) % 7;
	while (f && fgets(line, sizeof line, f)) {
		if (sscanf(line, "%31s %63s", key, value) != 2)
			continue;
		if (!strcmp(key, "weekstart"))
			weekstart = !strcmp(value, "sunday") ? 0 : 1;
		else if (!strcmp(key, "birthyear"))
			birthyear = atoi(value);
		else if (!strcmp(key, "lifeexpectancy"))
			lifespan = atoi(value);
	}
	if (f)
		fclose(f);
	g_free(path);
	if (birthyear > tyear || birthyear < tyear - 120)
		birthyear = 0;
	if (lifespan <= 0 || lifespan > 150)
		lifespan = 90;
}

static void
writesettings(void)
{
	char *path = settingspath(), *dir = g_path_get_dirname(path);
	FILE *f;

	g_mkdir_with_parents(dir, 0755);
	if ((f = fopen(path, "w"))) {
		fprintf(f, "weekstart %s\nbirthyear %d\nlifeexpectancy %d\n", weekstart ? "monday" : "sunday", birthyear,
		        lifespan);
		fclose(f);
	}
	g_free(dir);
	g_free(path);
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
addhit(DvRect r, int kind, const char *tip)
{
	if (nhits < (int)LENGTH(hits))
		hits[nhits++] = (Hit){ r, kind, tip };
}

/* a line with Qt's letterSpacing 1, aligned on x; returns its width */
static double
spaced(cairo_t *cr, const char *text, int px, int weight, double x, double y, int align, int draw)
{
	PangoLayout *l = dv_text(cr, font, text, px, weight);
	PangoAttrList *a = pango_attr_list_new();
	int w, h;

	pango_attr_list_insert(a, pango_attr_letter_spacing_new(PANGO_SCALE));
	pango_layout_set_attributes(l, a);
	pango_attr_list_unref(a);
	pango_layout_get_pixel_size(l, &w, &h);
	if (draw) {
		cairo_move_to(cr, align == DV_CENTER ? x - w / 2.0 : align == DV_RIGHT ? x - w : x, y);
		pango_cairo_show_layout(cr, l);
	}
	g_object_unref(l);
	return w;
}

static double
gridwidth(void)
{
	return weekw + cellgap + gutter + cellgap + 7 * cellw + 6 * cellgap;
}

static int
viewingtoday(void)
{
	return vyear == tyear && vmonth == tmonth;
}

/* The hero: the calendar glyph and today, "December 9", centred. */
static double
hero(cairo_t *cr, double y, int draw)
{
	char date[64];
	double gw, dw, gh = dv_textheight(cr, font, 48), dh = dv_textheight(cr, font, 52), h = fmax(gh, dh), x;
	DvRect r;

	datestr(date, sizeof date, "%B %-d", tyear, tmonth, tday);
	if (!draw)
		return h;
	gw = dv_textwidth(cr, font, GL_CALENDAR, 48, PANGO_WEIGHT_NORMAL);
	dw = dv_textwidth(cr, font, date, 52, PANGO_WEIGHT_BOLD);
	x = ox + (cw - gw - 22 - dw) / 2;
	r = (DvRect){ x, y, gw + 22 + dw, h };
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, GL_CALENDAR, 48, PANGO_WEIGHT_NORMAL, x, y + (h - gh) / 2, 0, DV_LEFT);
	dv_label(cr, font, date, 52, PANGO_WEIGHT_BOLD, x + gw + 22, y + (h - dh) / 2, 0, DV_LEFT);
	if (!viewingtoday())
		addhit(r, H_HERO, "Back to today");
	return h;
}

/* A progress line: its label, a 6px track filling in the foreground, the
 * percentage. */
static void
progress(cairo_t *cr, double x, double y, double w, double h, const char *label, double value)
{
	char pct[16];
	double lh = dv_textheight(cr, font, DV_BODYSMALL), lw, pw, tx, tw;

	snprintf(pct, sizeof pct, "%d%%", (int)round(value * 100));
	dv_darker(cr, theme.fg, 1.5, 1);
	lw = spaced(cr, label, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y + (h - lh) / 2, DV_LEFT, 1);
	dv_rgba(cr, theme.fg, 1);
	pw = dv_textwidth(cr, font, pct, DV_BODYSMALL, PANGO_WEIGHT_NORMAL);
	dv_label(cr, font, pct, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x + w, y + (h - lh) / 2, 0, DV_RIGHT);
	tx = x + lw + 12, tw = w - lw - 12 - pw - 12;
	dv_roundrect(cr, tx, y + h / 2 - 3, tw, 6, 3);
	dv_rgba(cr, theme.fg, 0.12);
	cairo_fill(cr);
	if (round(tw * value) > 0) {
		dv_roundrect(cr, tx, y + h / 2 - 3, round(tw * fmax(0, fmin(1, value))), 6, 3);
		dv_rgba(cr, theme.fg, 1);
		cairo_fill(cr);
	}
}

static double
yearblock(cairo_t *cr, double y, int draw)
{
	double gw = gridwidth(), x = ox + (cw - gw) / 2, lh = dv_textheight(cr, font, DV_BODYSMALL);
	double fh = dv_fieldheight(cr, font, DV_PADY), h = fmax(lh, 10);
	char year[16];

	if (editing)
		h = fmax(h, fh);
	if (!draw)
		return 6 + h;
	y += 6;
	if (editing) {
		/* BORN [year]  LIVE TO [90] */
		double bw, lw2, total, ex;

		dv_darker(cr, theme.fg, 1.5, 1);
		bw = spaced(cr, "BORN", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, 0, 0, DV_LEFT, 0);
		lw2 = spaced(cr, "LIVE TO", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, 0, 0, DV_LEFT, 0);
		total = bw + 10 + 70 + 10 + 6 + lw2 + 10 + 60;
		ex = ox + (cw - total) / 2;
		spaced(cr, "BORN", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ex, y + (h - lh) / 2, DV_LEFT, 1);
		ex += bw + 10;
		{
			DvRect r = { ex, y + (h - fh) / 2, 70, fh };

			dv_field(cr, &theme, font, r, DV_PADX, born, "year", 0, editfield == 0 ? DV_FOCUS : 0);
			addhit(r, H_BORN, NULL);
		}
		ex += 70 + 10 + 6;
		dv_darker(cr, theme.fg, 1.5, 1);
		spaced(cr, "LIVE TO", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ex, y + (h - lh) / 2, DV_LEFT, 1);
		ex += lw2 + 10;
		{
			DvRect r = { ex, y + (h - fh) / 2, 60, fh };

			dv_field(cr, &theme, font, r, DV_PADX, liveto, "90", 0, editfield == 1 ? DV_FOCUS : 0);
			addhit(r, H_LIVETO, NULL);
		}
		return 6 + h;
	}
	snprintf(year, sizeof year, "%d", tyear);
	progress(cr, x, y, gw, h, year, yearprogress());
	addhit((DvRect){ x, y, gw, h }, H_YEAR, NULL);
	return 6 + h;
}

static double
lifeblock(cairo_t *cr, double y, int draw)
{
	double gw = gridwidth(), x = ox + (cw - gw) / 2, h = fmax(dv_textheight(cr, font, DV_BODYSMALL), 10);

	if (draw) {
		progress(cr, x, y, gw, h, "LIFE", fmin(1, (double)age() / lifespan));
		addhit((DvRect){ x, y, gw, h }, H_LIFE, "Memento Mori");
	}
	return h;
}

/* The moon now: its picture, the phase it's in (or the one it reaches
 * today) and the next, and how much of it is lit, where the years' rows
 * have their percentages. The phase is the true quarters' (dv_moonquarter),
 * between them as time goes, so that it agrees with the grid's marks. */
static double
moonblock(cairo_t *cr, double y, int draw)
{
	double gw = gridwidth(), x = ox + (cw - gw) / 2, lh = dv_textheight(cr, font, DV_BODYSMALL), h = fmax(lh, 10);
	double r = 6, lw, pw, tx, phase, lit;
	long long now, t0, t1, te = 0;
	long today;
	int q0, q1, qe = -1;
	char name[48], next[64], pct[16], when[16], day[48];

	if (!draw)
		return h;
	now = momentms();
	today = daynum(tyear, tmonth, tday);
	/* the phases either side of now: one is never more than nine days off */
	t1 = dv_moonquarter(now - 9 * 86400000LL, &q1);
	do {
		t0 = t1, q0 = q1;
		t1 = dv_moonquarter(t0 + 1, &q1);
	} while (t1 <= now);
	phase = (q0 + (double)(now - t0) / (t1 - t0)) / 4;
	lit = (1 - cos(2 * M_PI * phase)) / 2;
	if (localday(t0) == today)
		qe = q0, te = t0;
	else if (localday(t1) == today)
		qe = q1, te = t1;
	if (qe >= 0) {
		clockstr(when, sizeof when, te);
		snprintf(name, sizeof name, "%s today, %s", quarternames[qe], when);
		*next = '\0';
	} else {
		time_t s1 = t1 / 1000;
		struct tm tm;

		localtime_r(&s1, &tm);
		snprintf(name, sizeof name, "%s", between[q0]);
		datestr(day, sizeof day, "%a %-d", tm.tm_year + 1900, tm.tm_mon, tm.tm_mday);
		snprintf(next, sizeof next, " · %s %s", nextnames[q1], day);
	}
	{
		time_t s1 = (qe >= 0 && te > now ? te : t1) / 1000;
		struct tm tm;
		int nq = qe >= 0 && te > now ? qe : q1;

		localtime_r(&s1, &tm);
		datestr(day, sizeof day, "%A, %B %-d", tm.tm_year + 1900, tm.tm_mon, tm.tm_mday);
		clockstr(when, sizeof when, s1 * 1000LL);
		snprintf(moontip, sizeof moontip, "%s on %s, at %s\nClick to open Moon", quarternames[nq], day, when);
	}
	snprintf(pct, sizeof pct, "%d%%", (int)round(lit * 100));

	dv_darker(cr, theme.fg, 1.5, 1);
	lw = spaced(cr, "MOON", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y + (h - lh) / 2, DV_LEFT, 1);
	dv_moon(cr, x + lw + 12 + r, y + h / 2, r, phase, theme.fg);
	tx = x + lw + 12 + 2 * r + 10;
	pw = dv_textwidth(cr, font, pct, DV_BODYSMALL, PANGO_WEIGHT_NORMAL);
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, pct, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x + gw, y + (h - lh) / 2, 0, DV_RIGHT);
	dv_label(cr, font, name, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, tx, y + (h - lh) / 2, x + gw - pw - 12 - tx, DV_LEFT);
	if (*next) {
		double nw = dv_textwidth(cr, font, name, DV_BODYSMALL, PANGO_WEIGHT_NORMAL);

		dv_darker(cr, theme.fg, 1.5, 1);
		dv_label(cr, font, next, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, tx + nw, y + (h - lh) / 2,
		         x + gw - pw - 12 - tx - nw, DV_LEFT);
	}
	addhit((DvRect){ x, y, gw, h }, H_MOON, moontip);
	return h;
}

typedef struct {
	long day;          /* daynum's */
	int quarter;       /* 0 new to 3 last quarter */
	long long ms;
} Phase;

static double
grid(cairo_t *cr, double y, int draw)
{
	double gw = gridwidth(), x0 = ox + (cw - gw) / 2, top = y + 18, hh = 16, ry, cx;
	int lead, w, d, i, n, nphases = 0, nmarks = 0;
	long first;
	char label[32];
	Phase phases[8];
	DvRect marks[8];

	if (!draw)
		return 18 + hh + 6 * (rowgap + cellh);
	y = top;
	/* the header: W (the week start's switch), then the weekdays */
	{
		DvRect r = { x0, y, weekw, hh };
		int hot = dv_in(r, px, py);

		if (hot)
			dv_box(cr, r, DV_RADIUS, theme.fg, DV_FILLHOT, 0);
		if (hot)
			dv_rgba(cr, theme.fg, 1);
		else
			dv_darker(cr, theme.fg, 1.9, 1);
		spaced(cr, "W", DV_CAPTION, PANGO_WEIGHT_BOLD, x0 + weekw / 2.0,
		       y + (hh - dv_textheight(cr, font, DV_CAPTION)) / 2, DV_CENTER, 1);
		datestr(label, sizeof label, "%A", 2026, 0, weekstart ? 4 : 5); /* a Sunday, or a Monday */
		snprintf(weektip, sizeof weektip, "Start weeks on %s", label);
		addhit(r, H_WEEKSTART, weektip);
	}
	cx = x0 + weekw + cellgap + gutter + cellgap;
	for (i = 0; i < 7; i++) {
		int wd = (weekstart + i) % 7;

		datestr(label, sizeof label, "%a", 2026, 0, 4 + wd); /* 2026-01-04 was a Sunday */
		upper(label);
		dv_darker(cr, theme.fg, 1.5, 1);
		spaced(cr, label, DV_CAPTION, PANGO_WEIGHT_BOLD, cx + i * (cellw + cellgap) + cellw / 2.0,
		       y + (hh - dv_textheight(cr, font, DV_CAPTION)) / 2, DV_CENTER, 1);
	}
	ry = y + hh + rowgap;

	/* the gutter's hairline */
	cairo_rectangle(cr, x0 + weekw + cellgap + round((gutter - 1) / 2.0), ry, 1, 6 * cellh + 5 * rowgap);
	dv_rgba(cr, theme.fg, 0.1);
	cairo_fill(cr);

	lead = (weekday(vyear, vmonth, 1) - weekstart + 7) % 7;
	first = daynum(vyear, vmonth, 1) - lead;
	/* the moon's phases on the six weeks in view, from the day before the
	 * first in universal time, since a day here can start before it */
	{
		long long t = (long long)(first - 1) * 86400000LL;
		long d;
		int q;

		for (nphases = 0; nphases < (int)LENGTH(phases);) {
			t = dv_moonquarter(t, &q);
			if ((d = localday(t)) > first + 41)
				break;
			if (d >= first)
				phases[nphases++] = (Phase){ d, q, t };
			t += 1000;
		}
	}
	for (w = 0; w < 6; w++, ry += cellh + rowgap) {
		int thy, thm, thd, found = 0;

		for (d = 0; d < 7; d++) {
			int yy, mm, dd;

			fromdaynum(first + w * 7 + d, &yy, &mm, &dd);
			if (weekday(yy, mm, dd) == 4)
				thy = yy, thm = mm, thd = dd, found = 1;
		}
		if (!found)
			fromdaynum(first + w * 7, &thy, &thm, &thd);
		snprintf(label, sizeof label, "%d", isoweek(thy, thm, thd));
		dv_darker(cr, theme.fg, 1.9, 1);
		dv_label(cr, font, label, DV_CAPTION, PANGO_WEIGHT_NORMAL, x0 + weekw / 2.0,
		         ry + (cellh - dv_textheight(cr, font, DV_CAPTION)) / 2, 0, DV_CENTER);
		for (d = 0; d < 7; d++) {
			int yy, mm, dd, wd, today, inmonth;
			double cxx = cx + d * (cellw + cellgap);

			fromdaynum(first + w * 7 + d, &yy, &mm, &dd);
			wd = weekday(yy, mm, dd);
			today = yy == tyear && mm == tmonth && dd == tday;
			inmonth = yy == vyear && mm == vmonth;
			if (today)
				dv_box(cr, (DvRect){ cxx, ry, cellw, cellh }, DV_RADIUS, theme.fg, 0, DV_LINEIDLE);
			if (!inmonth)
				dv_darker(cr, theme.fg, 2.2, 1);
			else if (wd == 0 || wd == 6)
				dv_darker(cr, theme.fg, 1.45, 1);
			else
				dv_rgba(cr, theme.fg, 1);
			snprintf(label, sizeof label, "%d", dd);
			n = today ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL;
			dv_label(cr, font, label, DV_BODY, n, cxx + cellw / 2.0, ry + (cellh - dv_textheight(cr, font, DV_BODY)) / 2,
			         0, DV_CENTER);
			/* a phase of the moon that day, raised beside the number */
			for (i = 0; i < nphases; i++) {
				double nw = dv_textwidth(cr, font, label, DV_BODY, n), th = dv_textheight(cr, font, DV_BODY);
				char when[16];

				if (phases[i].day != first + w * 7 + d || nmarks >= (int)LENGTH(marks))
					continue;
				cairo_push_group(cr);
				dv_moon(cr, cxx + cellw / 2.0 + nw / 2 + 3 + moonmark, ry + (cellh - th) / 2 + 3 + moonmark, moonmark,
				        phases[i].quarter / 4.0, theme.fg);
				cairo_pop_group_to_source(cr);
				cairo_paint_with_alpha(cr, inmonth ? 1 : 0.4);
				clockstr(when, sizeof when, phases[i].ms);
				snprintf(daytips[nmarks], sizeof daytips[nmarks], "%s, %s\nClick to open Moon",
				         quarternames[phases[i].quarter], when);
				markms[nmarks] = phases[i].ms;
				marks[nmarks++] = (DvRect){ cxx, ry, cellw, cellh };
			}
		}
	}
	addhit((DvRect){ x0, top, gw, hh + 6 * (rowgap + cellh) }, H_GRID, NULL);
	for (i = 0; i < nmarks; i++) /* after the grid's, so they're found first */
		addhit(marks[i], H_MOONDAY, daytips[i]);
	return 18 + hh + 6 * (rowgap + cellh);
}

/* The month's name between the arrows. */
static double
monthnav(cairo_t *cr, double y, int draw)
{
	double gw = gridwidth(), x0 = ox + (cw - gw) / 2, lh = dv_textheight(cr, font, DV_BODY), h = lh + 10;
	double b = dv_iconbuttonsize(DV_SUBTITLE);
	char label[64], month[48];

	if (!draw)
		return h;
	datestr(month, sizeof month, "%B", vyear, vmonth, 1);
	snprintf(label, sizeof label, "%s %d", month, vyear);
	upper(label);
	dv_darker(cr, theme.fg, 1.4, 1);
	spaced(cr, label, DV_BODY, PANGO_WEIGHT_NORMAL, ox + cw / 2, y + (h - lh) / 2, DV_CENTER, 1);
	{
		DvRect p = { x0 - 8, y + (h - b) / 2, b, b }, n = { x0 + gw + 8 - b, y + (h - b) / 2, b, b };

		dv_iconbutton(cr, &theme, font, p, GL_PREV, DV_SUBTITLE, dv_in(p, px, py) ? DV_HOT : 0);
		dv_iconbutton(cr, &theme, font, n, GL_NEXT, DV_SUBTITLE, dv_in(n, px, py) ? DV_HOT : 0);
		addhit(p, H_PREV, "Previous month");
		addhit(n, H_NEXT, "Next month");
	}
	return h;
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy, h;
	int first = 1;

#define NEXT(x) do { if (!first) y += 8; first = 0; h = (x); y += h; } while (0)
	if (draw)
		nhits = 0;
	NEXT(hero(cr, y, draw));
	NEXT(yearblock(cr, y, draw));
	if (birthyear > 0 && !editing)
		NEXT(lifeblock(cr, y, draw));
	NEXT(moonblock(cr, y, draw));
	NEXT(grid(cr, y, draw));
	NEXT(monthnav(cr, y, draw));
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
	dv_roundrect(cr, 1, 1, winw - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);
	layout(cr, 1);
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

static void
toggleweekstart(void)
{
	weekstart = weekstart == 1 ? 0 : 1;
	writesettings();
}

static void
startediting(void)
{
	editing = 1, editfield = 0;
	if (birthyear > 0)
		snprintf(born, sizeof born, "%d", birthyear % 10000);
	else
		*born = '\0';
	snprintf(liveto, sizeof liveto, "%d", lifespan % 1000);
}

static void
commit(void)
{
	int b = atoi(born), l = atoi(liveto);

	birthyear = strlen(born) == 4 && b <= tyear && b >= tyear - 120 ? b : 0;
	lifespan = l > 0 && l <= 150 ? l : 90;
	writesettings();
	editing = 0;
}

/* Midnight: a new today; the view follows it if it was on today's month. */
static gboolean
midnight(gpointer data)
{
	int follow = viewingtoday();
	time_t t = time(NULL);
	struct tm tm;

	readtoday();
	if (follow)
		gototoday();
	redraw();
	localtime_r(&t, &tm);
	g_timeout_add_seconds(86400 - (tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec) + 1, midnight, NULL);
	return G_SOURCE_REMOVE;
}

static void
editkey(KeySym sym, const char *text)
{
	char *f = editfield ? liveto : born;
	size_t n = strlen(f), max = editfield ? 3 : 4;

	switch (sym) {
	case XK_Escape:
		editing = 0;
		break;
	case XK_Return: case XK_KP_Enter:
		commit();
		break;
	case XK_Tab: case XK_ISO_Left_Tab:
		editfield = !editfield;
		break;
	case XK_BackSpace:
		if (n)
			f[n - 1] = '\0';
		break;
	default:
		if (text[0] >= '0' && text[0] <= '9' && !text[1] && n < max)
			f[n] = text[0], f[n + 1] = '\0';
	}
}

static void
keyact(KeySym sym, const char *text)
{
	if (editing) {
		editkey(sym, text);
		redraw();
		return;
	}
	switch (sym) {
	case XK_Escape: quit(); return;
	case XK_Left: case XK_h: case XK_bracketleft: stepmonth(-1); break;
	case XK_Right: case XK_l: case XK_bracketright: stepmonth(1); break;
	case XK_Up: case XK_k: case XK_braceleft: stepmonth(-12); break;
	case XK_Down: case XK_j: case XK_braceright: stepmonth(12); break;
	case XK_Return: case XK_KP_Enter: case XK_space: case XK_t: case XK_T: gototoday(); break;
	case XK_w: case XK_W: toggleweekstart(); break;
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
	keyact(sym, text);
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
motion(double x, double y)
{
	int i = hitat(x, y);

	px = x, py = y;
	if (i != tiphit) {
		tiphit = i;
		if (tipid)
			g_source_remove(tipid);
		tipid = i >= 0 && hits[i].tip ? g_timeout_add(tooltipms, showtip, NULL) : 0;
	}
	redraw();
}

static void
detach(gpointer data)
{
	setsid();
}

/* Moon (moon/sxn-moon), the Moon as it looks from here: at ms, or the day
 * shown when 0 (now, or --today's evening), in a session of its own, since
 * this card closes. */
static void
openmoon(long long ms)
{
	char at[32] = "";
	char *argv[] = { "sxn-moon", "--view", "tonight", "--at", at, NULL };
	time_t t = ms / 1000;
	struct tm tm;

	if (ms) {
		localtime_r(&t, &tm);
		strftime(at, sizeof at, "%Y-%m-%d %H:%M", &tm);
	} else if (fixedtoday) {
		snprintf(at, sizeof at, "%04d-%02d-%02d", tyear, tmonth + 1, tday);
	} else {
		argv[3] = NULL;
	}
	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, detach, NULL, NULL, NULL);
	quit();
}

/* A button at x, y on the card, at time ms. */
static void
press(int x, int y, unsigned int button, unsigned long time)
{
	int i, dbl;

	if (x < 0 || y < 0 || x >= winw || y >= winh) {
		if (editing)
			editing = 0;
		quit();
		return;
	}
	i = hitat(x, y);
	if (button == Button4 || button == Button5) {
		if (i >= 0 && (hits[i].kind == H_GRID || hits[i].kind == H_MOONDAY))
			stepmonth(button == Button4 ? -1 : 1);
		redraw();
		return;
	}
	if (button != Button1)
		return;
	dbl = time - lastclick < 400;
	lastclick = time;
	if (editing && (i < 0 || (hits[i].kind != H_BORN && hits[i].kind != H_LIVETO))) {
		editing = 0;
	} else if (i >= 0) {
		switch (hits[i].kind) {
		case H_HERO: gototoday(); break;
		case H_WEEKSTART: toggleweekstart(); break;
		case H_PREV: stepmonth(-1); break;
		case H_NEXT: stepmonth(1); break;
		case H_YEAR: if (dbl) startediting(); break;
		case H_LIFE: if (dbl) birthyear = 0, writesettings(); break;
		case H_MOON: openmoon(0); break;
		case H_MOONDAY:
			for (int j = 0; j < (int)LENGTH(daytips); j++)
				if (hits[i].tip == daytips[j])
					openmoon(markms[j]);
			break;
		case H_BORN: editfield = 0; break;
		case H_LIVETO: editfield = 1; break;
		}
	}
	if (dbl)
		lastclick = 0;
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
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button, ev->xbutton.time);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		px = py = -1;
		redraw();
		break;
	}
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ Wayland */

/* Under the bar's button (or the middle), kept on the output. */
static void
place(int mx, int my, int mw, int mh)
{
	(void)mh;
	winw = contentw + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	winx = anchor - winw / 2;
	if (winx > mx + mw - winw - edge)
		winx = mx + mw - winw - edge;
	if (winx < mx + edge)
		winx = mx + edge;
	winy = my + barheight + bargap;
}

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h)
		quit(); /* its output went away */
	if (!anchorset)
		anchor = w / 2;
	place(0, 0, w, h);
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		keyact(e->sym, e->text);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button, g_get_monotonic_time() / 1000);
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
	winh = 100;
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = contentw;
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-calendar", wconfigure, NULL);
	if (!fixedtoday)
		midnight(NULL), gototoday();
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
	int i, xarg = -1, rx, ry, wx, wy, grabbed, mx, my, mw, mh;
	unsigned int mask;
	Window dummy;

	setlocale(LC_ALL, "");
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--today") && i + 1 < argc)
			fixedtoday = argv[++i];
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: sxn-calendar [--today YYYY-MM-DD] [x]\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-calendar: can't open the Wayland display\n", stderr);
			return 1;
		}
		dv_themedefaults(&theme);
		dv_themeload(&theme);
		readtoday();
		readsettings();
		gototoday();
		anchorset = xarg >= 0 || barx;
		anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : 0;
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-calendar: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	readtoday();
	readsettings();
	gototoday();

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
	cw = contentw;

	dv_xvisual(dpy, screen, &vis);
	winh = 100;
	win = dv_xpopup(dpy, screen, &vis, winx, winy, winw, winh, xk, "sxn-calendar", "DROPDOWN_MENU");
	surface = dv_xsurface(dpy, win, vis.visual, winw, winh, xk);
	resize();
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-calendar: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_xwatch(dpy, xevent, NULL);
	if (!fixedtoday)
		midnight(NULL), gototoday();
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
