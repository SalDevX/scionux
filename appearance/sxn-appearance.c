/* sxn-appearance: Appearance, one window for how the session looks.
 *
 *   sxn-appearance [theme|wallpaper|windows|dock|bar]
 *                       (session/sxn-appearance opens and closes it)
 *
 * The sections are down the left; right of them a small desktop shows what is
 * chosen (preview.c), and under it are the section's settings. The dock's and
 * the bar's are written to their own files as they are chosen (parts.h);
 * every other choice is made at once by session/sxn-appearance, which the
 * menus use too. The window reads the files all of it leaves behind, and
 * follows them. Escape or a click outside closes it. */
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
#include <sys/stat.h>

#include "scionux.h"
#include "parts.h"
#include "preview.h"

static const char *font = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */
static const int cardwidth = 980, cardheight = 760;     /* as the screen has room */
static const int navwidth = 150, navrow = 40;
static const int previewh = 293, previewleast = 110;
static const int optionsh = 400;                        /* what the settings want under it */

enum { SecTheme, SecWallpaper, SecWindows, SecDock, SecBar, NSECS };
static const struct { const char *word, *label, *glyph; } secs[NSECS] = {
	{ "theme", "Theme", "\U000f03d8" }, { "wallpaper", "Wallpaper", "\U000f02e9" },
	{ "windows", "Windows", "\U000f05b2" }, { "dock", "Dock", "\U000f10a9" }, { "bar", "Bar", "\U000f1513" },
};
static int sec;

enum { RowLook, RowApps, RowRain, RowUnder, RowPattern, RowFrame, RowTitles, RowBlur, RowAmount, NROWS };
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
	[RowTitles] = { "titles", "TITLE BARS", { "on", "off" }, { "On", "Off" }, { "\U000f05b2", "\U000f0131" },
		{ "On floating windows. Super + D does the same.", "Floating windows have a plain border." }, 2, -1, {{ 0 }} },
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

/* The themes there are, the wallpaper's own first, and the wallpapers. */
static struct { char name[64], label[64]; DvTheme t; } themes[96];
static struct { char *path; cairo_surface_t *thumb; int asked; } walls[512];
static int nthemes, nwalls;
static char themenow[64], wallnow[PATH_MAX];
static GThreadPool *pool;

/* The section's cards, which scroll. */
static DvRect grid;
static double scrolled, gridh;       /* how far, and how high they all are */

/* The dock's page, the sliders of the dock's and the bar's settings as drawn,
 * and the one held (-1: none). A part is its index in dockparts, or past them
 * in barparts. */
static int page;
static DvRect knobs[NDOCK + NBAR];
static int held = -1;

/* The wallpaper to pick the icons' colour from, the swatches found in it, and
 * where the pointer is on it. */
#define MAXSWATCHES 7
static const int pickw = 208, pickh = 130;
static cairo_surface_t *picture;
static double swatches[MAXSWATCHES][3];
static int nswatches, pickasked, picking, overpicture;
static DvRect picturebox;
static double overx, overy, over[3];

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, cardw, winh, grabbed, picdirty = 1;
static Preview now;
static double ox, oy;
static guint redrawid, rereadid, partsid;
static Atom themeatom;
static DvWl *wl;
static DvWsurface *wsurf;

/* What can be chosen, as last drawn: a section, a row's button, the slider, a
 * theme or a wallpaper; of the dock's and the bar's, a page, a part's button
 * or slider, a swatch, the reset. The cursor and the pointer are each on one. */
enum { OnNothing, OnSection, OnRow, OnSlider, OnTheme, OnWall, OnPage, OnPart, OnKnob, OnSwatch, OnReset };
typedef struct { int kind, a, b; } On;
static struct { On on; DvRect box; } stops[768];
static int nstops, cursoron;
static On cursor, hot;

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

/* What `session/sxn-appearance <word>` prints, by line. */
static char **
ask(const char *word)
{
	char *argv[] = { script(), (char *)word, NULL }, *out = NULL, **lines;

	if (!g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL, NULL) || !out)
		return NULL;
	lines = g_strsplit(out, "\n", -1);
	g_free(out);
	return lines;
}

/* A theme's name as the picker writes it: "rose-pine" is "Rose Pine". */
static void
title(const char *name, char *out, size_t size)
{
	int up = 1;

	g_strlcpy(out, name, size);
	for (char *c = out; *c; c++) {
		if (*c == '-' || *c == '_')
			*c = ' ';
		if (up)
			*c = g_ascii_toupper(*c);
		up = *c == ' ';
	}
}

static void
readthemes(void)
{
	char **lines = ask("themes");

	nthemes = 0;
	for (int l = 0; lines && lines[l] && nthemes < (int)G_N_ELEMENTS(themes); l++) {
		char **f = g_strsplit(lines[l], "\t", -1);

		if (g_strv_length(f) == 5) {
			DvTheme *t = &themes[nthemes].t;

			dv_themedefaults(t);
			dv_parsehex(f[1], t->bg);
			dv_parsehex(f[2], t->fg);
			dv_parsehex(f[3], t->accent);
			dv_parsehex(f[4], t->mark);
			g_strlcpy(themes[nthemes].name, f[0], sizeof themes->name);
			if (!strcmp(f[0], "wallpaper"))
				strcpy(themes[nthemes].label, "From wallpaper");
			else
				title(f[0], themes[nthemes].label, sizeof themes->label);
			nthemes++;
		}
		g_strfreev(f);
	}
	g_strfreev(lines);
}

static void
readwalls(void)
{
	char **lines = ask("wallpapers");

	for (int l = 0; lines && lines[l] && nwalls < (int)G_N_ELEMENTS(walls); l++)
		if (*lines[l])
			walls[nwalls++].path = g_strdup(lines[l]);
	g_strfreev(lines);
}

/* What is chosen now, as `sxn-appearance state` prints it: a line a row, its
 * word and the choice's, and the few things that aren't rows. */
static void
readstate(void)
{
	char **lines = ask("state");

	for (int l = 0; lines && lines[l]; l++) {
		char *v = strchr(lines[l], ' ');

		if (!v)
			continue;
		*v++ = '\0';
		if (!strcmp(lines[l], "theme"))
			g_strlcpy(themenow, v, sizeof themenow);
		if (!strcmp(lines[l], "picture"))
			g_strlcpy(wallnow, v, sizeof wallnow);
		if (!strcmp(lines[l], "alpha"))
			now.glass = g_ascii_strtod(v, NULL);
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
	picdirty = 1;
	rows[RowRain].labels[1] = strcmp(themenow, "wallpaper") ? "Theme" : "Wallpaper";
	dockparts[DockIcons].labels[1] = rows[RowRain].labels[1];
	dockread();
	barread();
}

/* ------------------------------------------------------------ the pictures */

/* wall -1 is the small desktop's, -2 the one to pick colours from */
typedef struct { int wall, w, h; char *path; cairo_surface_t *s; double swatches[MAXSWATCHES][3]; int n; } Job;

/* The picker's copy of a wallpaper, when it has made one (it does at login). */
static cairo_surface_t *
pickers(const char *path)
{
	struct stat st;
	cairo_surface_t *s = NULL;

	if (!stat(path, &st)) {
		char *key = g_strdup_printf("%s\t%lld:%lld", path, (long long)st.st_size, (long long)st.st_mtime);
		char *sum = g_compute_checksum_for_string(G_CHECKSUM_MD5, key, -1);
		char *file = g_strdup_printf("%s/scionux/picker/%s.png", g_get_user_cache_dir(), sum);

		s = cairo_image_surface_create_from_png(file);
		if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(s);
			s = NULL;
		}
		g_free(key), g_free(sum), g_free(file);
	}
	return s;
}

static gboolean
loaded(gpointer data)
{
	Job *j = data;

	if (j->wall >= 0) {
		walls[j->wall].thumb = j->s;
	} else if (j->wall == -2 && !strcmp(j->path, wallnow)) {
		if (picture)
			cairo_surface_destroy(picture);
		picture = j->s;
		nswatches = j->n;
		memcpy(swatches, j->swatches, sizeof swatches);
	} else if (!strcmp(j->path, wallnow) && j->s) {
		if (now.wall)
			cairo_surface_destroy(now.wall);
		now.wall = j->s;
		now.wallno++;
		picdirty = 1;
	} else if (j->s) {
		cairo_surface_destroy(j->s);    /* another has been picked since */
	}
	g_free(j->path);
	g_free(j);
	redraw();
	return G_SOURCE_REMOVE;
}

/* On a thread: the picture filling w by h pixels. */
static void
load(gpointer data, gpointer unused)
{
	Job *j = data;
	cairo_surface_t *src = pickers(j->path);

	if (src || (src = dv_image(j->path, j->w, j->h))) {
		int w = cairo_image_surface_get_width(src), h = cairo_image_surface_get_height(src);
		double k = MAX((double)j->w / w, (double)j->h / h);
		cairo_t *cr;

		j->s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, j->w, j->h);
		cr = cairo_create(j->s);
		cairo_translate(cr, (j->w - w * k) / 2, (j->h - h * k) / 2);
		cairo_scale(cr, k, k);
		cairo_set_source_surface(cr, src, 0, 0);
		cairo_paint(cr);
		cairo_destroy(cr);
		cairo_surface_destroy(src);
		cairo_surface_flush(j->s);
		if (j->wall == -2)
			j->n = dv_swatches(j->s, j->swatches, MAXSWATCHES);
		for (int i = 0; i < j->n; i++)
			for (int c = 0; c < 3; c++)     /* as the file will have it */
				j->swatches[i][c] = lround(j->swatches[i][c] * 255) / 255.0;
	}
	g_idle_add(loaded, j);
}

static void
want(int wall, const char *path, double w, double h)
{
	Job *j = g_new0(Job, 1);

	j->wall = wall;
	j->path = g_strdup(path);
	j->w = dv_pixels(w, xk);
	j->h = dv_pixels(h, xk);
	g_thread_pool_push(pool, j, NULL);
}

static gboolean
reread(gpointer data)
{
	rereadid = 0;
	readstate();
	readthemes();   /* the wallpaper's own may be new */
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

static gboolean
rereadparts(gpointer data)
{
	partsid = 0;
	dockread();
	barread();
	picdirty = 1;
	redraw();
	return G_SOURCE_REMOVE;
}

/* The dock's and the bar's: read here, without the script, since a slider
 * writes one at every step. The icons are part of the look, which it says. */
static void
partchanged(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent e, gpointer data)
{
	char *a = g_file_get_basename(f), *b = o ? g_file_get_basename(o) : NULL;

	if (!strcmp(a, "icons") || (b && !strcmp(b, "icons")))
		changed();
	else if (!partsid)
		partsid = g_timeout_add(60, rereadparts, NULL);
	g_free(a), g_free(b);
}

static void
follow(const char *dir, void (*then)(GFileMonitor *, GFile *, GFile *, GFileMonitorEvent, gpointer))
{
	GFile *f = g_file_new_for_path(dir);
	GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);

	if (m)
		g_signal_connect(m, "changed", G_CALLBACK(then), NULL);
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
	if (r == RowApps && i == 2)
		quit();   /* the picker takes the keyboard */
	rows[r].current = i;   /* at once; the files say the same soon */
	picdirty = 1;
	redraw();
}

/* A word of the script's with its choice, run by itself. */
static void
run(const char *word, const char *choice)
{
	char *argv[] = { script(), (char *)word, (char *)choice, NULL };

	g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

static Part *
partof(int a)
{
	return a < NDOCK ? &dockparts[a] : &barparts[a - NDOCK];
}

static void
setpart(int a, int v)
{
	if (a < NDOCK)
		dockset(a, v);
	else
		barset(a - NDOCK, v);
	picdirty = 1;
	redraw();
}

static void
act(On on)
{
	switch (on.kind) {
	case OnSection:
		if (sec != on.a)
			sec = on.a, scrolled = -1, picdirty = 1;
		break;
	case OnRow:
		choose(on.a, on.b);
		break;
	case OnTheme:
		if (strcmp(themenow, themes[on.a].name)) {
			run("theme", themes[on.a].name);
			g_strlcpy(themenow, themes[on.a].name, sizeof themenow);
		}
		break;
	case OnWall:
		if (strcmp(wallnow, walls[on.a].path)) {
			run("wallpaper", walls[on.a].path);
			g_strlcpy(wallnow, walls[on.a].path, sizeof wallnow);
			now.asked = pickasked = 0;
		}
		break;
	case OnPage:
		page = on.a;
		picdirty = 1;
		break;
	case OnPart:
		setpart(on.a, on.b);
		break;
	case OnSwatch:
		docktint(on.a ? swatches[on.a - 1] : NULL);
		picdirty = 1;
		break;
	case OnReset:
		dockreset(page);
		picdirty = 1;
		break;
	}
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
	picdirty = 1;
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

static int
same(On a, On b)
{
	return a.kind == b.kind && a.a == b.a && a.b == b.b;
}

/* Notes where something can be chosen, and says how to draw it. */
static int
place(int kind, int a, int b, DvRect box)
{
	On on = { kind, a, b };

	if (nstops < (int)G_N_ELEMENTS(stops)) {
		stops[nstops].on = on;
		stops[nstops++].box = box;
	}
	return (cursoron && same(cursor, on)) || same(hot, on) ? DV_HOT : 0;
}

/* How wide the blur is: dimmed while it's off, and moving it turns it on. */
static void
amountrow(cairo_t *cr, double x, double y, double w)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0) + 10;
	char label[8];

	if (rows[RowBlur].current < 1)
		cairo_push_group(cr);
	dv_header(cr, &theme, font, rows[RowAmount].title, x, y);
	snprintf(label, sizeof label, "%d", amount);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, label, DV_CAPTION, PANGO_WEIGHT_NORMAL, x + w, y, 0, DV_RIGHT);
	sliderbox = (DvRect){ x, y + headh, w, DV_SLIDERH };
	sliderhit = (DvRect){ x - 6, y + headh - 6, w + 12, DV_SLIDERH + 12 };
	dv_slider(cr, &theme, sliderbox, (amount - 1) / (MAXAMOUNT - 1.0), place(OnSlider, 0, 0, sliderhit) || sliding);
	if (rows[RowBlur].current < 1) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
}

/* One row in its place, w wide; returns its height. With draw 0 it only
 * measures. */
static double
drawrow(cairo_t *cr, double x, double y, double w, int r, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0) + 10;
	double bh = dv_glyphbuttonheight(cr, font, DV_TITLE, DV_BODYSMALL, DV_PADY + 2);
	double full = headh + bh + 8 + dv_textheight(cr, font, DV_CAPTION);
	double cell = (w - 6 * (rows[r].n - 1)) / MAX(1, rows[r].n);
	const char *note = r == RowLook && rows[r].current < 0 ? "Your own mix."
		: rows[r].current >= 0 ? rows[r].notes[rows[r].current] : NULL;
	/* it needs both the rain and the glass to see it through */
	int idle = r == RowUnder && (rows[RowRain].current < 1 || rows[RowBlur].current < 1);

	if (!draw)
		return full;
	if (r == RowAmount) {
		amountrow(cr, x, y, w);
		return full;
	}
	if (idle)
		cairo_push_group(cr);
	dv_header(cr, &theme, font, rows[r].title, x, y);
	for (int i = 0; i < rows[r].n; i++) {
		int state = DV_BORDERED;

		rows[r].box[i] = (DvRect){ x + i * (cell + 6), y + headh, cell, bh };
		if (i == rows[r].current)
			state |= DV_ACTIVE;
		state |= place(OnRow, r, i, rows[r].box[i]);
		dv_glyphbutton(cr, &theme, font, rows[r].box[i], rows[r].glyphs[i], DV_TITLE, rows[r].labels[i],
			DV_BODYSMALL, state);
	}
	if (note) {
		dv_rgba(cr, theme.fg, 0.6);
		dv_label(cr, font, note, DV_CAPTION, PANGO_WEIGHT_NORMAL, x, y + headh + bh + 8, w, DV_LEFT);
	}
	if (idle) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
	return full;
}

/* Rows two by two from y; -1 is an empty place. Returns the height. */
static double
pairs(cairo_t *cr, double x, double y, double w, const int *list, int n, int draw)
{
	double half = (w - 22) / 2, h = 0;

	for (int i = 0; i < n; i++) {
		double one = list[i] < 0 ? 0 : drawrow(cr, x + i % 2 * (half + 22), y + h, half, list[i], draw);

		if (i % 2 || i == n - 1)
			h += (one > 0 ? one : drawrow(cr, 0, 0, half, RowLook, 0)) + (i < n - 1 ? 14 : 0);
	}
	return h;
}

/* A button of the dock's or the bar's own rows. */
static void
button(cairo_t *cr, DvRect b, const char *glyph, const char *label, On on, int chosen)
{
	int state = DV_BORDERED | (chosen ? DV_ACTIVE : 0) | place(on.kind, on.a, on.b, b);

	dv_glyphbutton(cr, &theme, font, b, glyph, DV_TITLE, label, DV_BODYSMALL, state);
}

/* One of the dock's or the bar's settings, w wide; returns its height. */
static double
partrow(cairo_t *cr, double x, double y, double w, int a)
{
	const Part *p = partof(a);
	double headh = dv_header(cr, &theme, font, NULL, 0, 0) + 10, h = headh + DV_SLIDERH;
	int idle = a < NDOCK ? dockidle(a) : baridle(a - NDOCK);
	char text[24];

	if (idle)
		cairo_push_group(cr);
	dv_header(cr, &theme, font, p->title, x, y);
	if (p->n) {
		double cell = (w - 6 * (p->n - 1)) / p->n;

		h = headh + dv_glyphbuttonheight(cr, font, DV_TITLE, DV_BODYSMALL, DV_PADY + 2);
		for (int i = 0; i < p->n; i++)
			button(cr, (DvRect){ x + i * (cell + 6), y + headh, cell, h - headh }, p->glyphs[i], p->labels[i],
				(On){ OnPart, a, i }, i == *p->value);
		if (p->notes) {
			dv_rgba(cr, theme.fg, 0.6);
			dv_label(cr, font, p->notes[*p->value], DV_CAPTION, PANGO_WEIGHT_NORMAL, x, y + h + 8, w, DV_LEFT);
			h += 8 + dv_textheight(cr, font, DV_CAPTION);
		}
	} else {
		double at = (double)(*p->value - p->lo) / (p->hi - p->lo);
		int hold;

		snprintf(text, sizeof text, "%d%s", *p->value, p->unit);
		dv_rgba(cr, theme.fg, 0.6);
		dv_label(cr, font, text, DV_CAPTION, PANGO_WEIGHT_NORMAL, x + w, y, 0, DV_RIGHT);
		knobs[a] = (DvRect){ x, y + headh, w, DV_SLIDERH };
		hold = place(OnKnob, a, 0, (DvRect){ x - 6, y + headh - 6, w + 12, DV_SLIDERH + 12 }) || held == a;
		if (p->ticks)
			dv_sliderticks(cr, &theme, knobs[a], at, hold, (p->hi - p->lo) / p->step + 1);
		else
			dv_slider(cr, &theme, knobs[a], at, hold);
	}
	if (idle) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
	return h;
}

/* Two by two from y, as pairs(); returns where the next begins. */
static double
partpairs(cairo_t *cr, double x, double y, double w, const int *list, int n)
{
	double half = (w - 22) / 2, h = 0;

	for (int i = 0; i < n; i++) {
		double one = list[i] < 0 ? 0 : partrow(cr, x + i % 2 * (half + 22), y, half, list[i]);

		h = MAX(h, one);
		if (i % 2)
			y += h + 14, h = 0;
	}
	return y;
}

/* Which swatch is the colour set: 0 the theme's, then the wallpaper's; -1
 * one picked from the picture, or from another wallpaper. */
static int
swatchset(void)
{
	if (!dock.tinted)
		return 0;
	for (int i = 0; i < nswatches; i++) {
		int same = 1;

		for (int c = 0; c < 3; c++)
			same &= lround(swatches[i][c] * 255) == lround(dock.tint[c] * 255);
		if (same)
			return i + 1;
	}
	return -1;
}

/* The silhouettes' or the theme icons' colour: the wallpaper to pick from,
 * beside it the theme's own and the wallpaper's as swatches, and the colour
 * set (or under the pointer). */
static void
tintrow(cairo_t *cr, double x, double y, double w)
{
	const double side = 30, gap = 10;
	const double *own = dock.icons ? theme.accent : theme.fg;
	int set = swatchset(), idle = dock.icons == 2;
	double headh = dv_header(cr, &theme, font, NULL, 0, 0) + 10, c[3];
	char text[16];

	if (!pickasked) {
		pickasked = 1;
		want(-2, wallnow, pickw, pickh);
	}
	if (idle)       /* icons in their own colours take none */
		cairo_push_group(cr);
	dv_header(cr, &theme, font, "ICON COLOUR", x, y);
	y += headh;
	picturebox = idle ? (DvRect){ 0 } : (DvRect){ x, y, pickw, pickh };
	cairo_save(cr);
	dv_roundrect(cr, x, y, pickw, pickh, 6);
	cairo_clip(cr);
	dv_rgba(cr, theme.fg, 0.08);
	cairo_paint(cr);
	if (picture) {
		cairo_translate(cr, x, y);
		cairo_scale(cr, (double)pickw / cairo_image_surface_get_width(picture),
			(double)pickh / cairo_image_surface_get_height(picture));
		cairo_set_source_surface(cr, picture, 0, 0);
		cairo_paint(cr);
	}
	cairo_restore(cr);
	if (overpicture && picture) {   /* the point, in the colour under it */
		cairo_new_path(cr);
		cairo_arc(cr, overx, overy, 7, 0, 2 * M_PI);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
		cairo_set_line_width(cr, 4);
		cairo_stroke_preserve(cr);
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_set_line_width(cr, 2);
		cairo_stroke(cr);
	}
	x += pickw + 18;
	for (int i = 0; i <= nswatches; i++) {
		DvRect b = { x + i * (side + gap), y, side, side };
		int lit = idle ? 0 : place(OnSwatch, i, 0, b);

		dv_roundrect(cr, b.x + 4, b.y + 4, side - 8, side - 8, 5);
		dv_rgba(cr, i ? swatches[i - 1] : own, 1);
		cairo_fill_preserve(cr);
		dv_rgba(cr, theme.fg, 0.25);    /* a colour like the window's still shows */
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		if (i == set || lit) {
			dv_roundrect(cr, b.x + 1, b.y + 1, side - 2, side - 2, 8);
			dv_rgba(cr, i == set ? theme.accent : theme.fg, i == set ? 1 : 0.5);
			cairo_set_line_width(cr, 2);
			cairo_stroke(cr);
		}
		if (!i) {       /* the theme's own */
			dv_readable(own, own, 7, c);
			dv_rgba(cr, c, 1);
			dv_label(cr, font, "A", DV_BODYSMALL, PANGO_WEIGHT_BOLD, b.x + side / 2,
				b.y + (side - dv_textheight(cr, font, DV_BODYSMALL)) / 2, 0, DV_CENTER);
		}
	}
	y += side + 16;
	memcpy(c, overpicture && picture ? over : dock.tinted ? dock.tint : own, sizeof c);
	dv_roundrect(cr, x + 4.5, y + 0.5, 72, 48, 6);
	dv_rgba(cr, c, 1);
	cairo_fill_preserve(cr);
	dv_rgba(cr, theme.fg, 0.25);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	snprintf(text, sizeof text, "#%02x%02x%02x", (int)lround(c[0] * 255), (int)lround(c[1] * 255), (int)lround(c[2] * 255));
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, text, DV_BODY, PANGO_WEIGHT_NORMAL, x + 90, y + 5, 0, DV_LEFT);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, idle ? "Icons have their own colours." : overpicture && picture ? "Click to set it."
		: set > 0 ? "From the wallpaper." : set ? "Picked from a wallpaper." : "The theme's. Click a swatch or the picture for another.",
		DV_CAPTION, PANGO_WEIGHT_NORMAL, x + 90, y + 27, w - pickw - 108, DV_LEFT);
	if (idle) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
}

static void
dockpane(cairo_t *cr, double x, double y, double w)
{
	static const char *labels[] = { "Layout", "Style", "Icons" }, *glyphs[] = { "\U000f056e", "\U000f03d8", "\U000f003b" };
	static const char *resets[] = { "Reset sizes", "Reset style" };
	static const int shapes[] = { DockPosition, DockShape, DockSize, DockPadding, DockSpacing, DockGap },
		styles[] = { DockStyle, DockOutline, DockOpacity, DockWidth, DockBlur, DockStrength, DockCorners, -1 },
		icons[] = { DockIcons, DockMagnify };
	double bh = dv_glyphbuttonheight(cr, font, DV_TITLE, DV_BODYSMALL, DV_PADY + 2), cell = 118;

	for (int i = 0; i < NPAGES; i++)
		button(cr, (DvRect){ x + i * (cell + 6), y, cell, bh }, glyphs[i], labels[i], (On){ OnPage, i, 0 }, i == page);
	if (page != PageIcons)
		button(cr, (DvRect){ x + w - 150, y, 150, bh }, "\U000f099b", resets[page], (On){ OnReset, page, 0 }, 0);
	y += bh + 14;
	dv_separator(cr, &theme, x, y - 7, w);
	y += 7;
	switch (page) {
	case PageLayout:
		y = partpairs(cr, x, y, w, shapes, 6);
		partrow(cr, x, y, w, DockShow);
		break;
	case PageStyle:
		partpairs(cr, x, y, w, styles, 8);
		break;
	case PageIcons:
		tintrow(cr, x, partpairs(cr, x, y, w, icons, 2), w);
		break;
	}
}

static void
barpane(cairo_t *cr, double x, double y, double w)
{
	static const int others[] = { NDOCK + BarCorners, NDOCK + BarText, NDOCK + BarOpacity, NDOCK + BarBlur };

	y += partrow(cr, x, y, w, NDOCK + BarStyle) + 14;
	partpairs(cr, x, y, w, others, 4);
}

/* A theme as a card in its own colours, or a wallpaper. */
static void
themecard(cairo_t *cr, DvRect b, int i)
{
	const DvTheme *t = &themes[i].t;
	const double *dots[] = { t->fg, t->accent, t->mark };

	dv_roundrect(cr, b.x, b.y, b.w, b.h, 8);
	dv_rgba(cr, t->bg, 1);
	cairo_fill(cr);
	for (int d = 0; d < 3; d++) {
		cairo_arc(cr, b.x + 16 + d * 17, b.y + 16, 5.5, 0, 2 * M_PI);
		dv_rgba(cr, dots[d], 1);
		cairo_fill(cr);
	}
	dv_rgba(cr, t->fg, 1);
	dv_label(cr, font, themes[i].label, DV_CAPTION, PANGO_WEIGHT_NORMAL, b.x + 10, b.y + b.h - 19, b.w - 16, DV_LEFT);
}

static void
wallcard(cairo_t *cr, DvRect b, int i)
{
	if (!walls[i].asked) {
		walls[i].asked = 1;
		want(i, walls[i].path, b.w, b.h);
	}
	dv_roundrect(cr, b.x, b.y, b.w, b.h, 8);
	if (walls[i].thumb) {
		cairo_save(cr);
		cairo_clip(cr);
		cairo_translate(cr, b.x, b.y);
		cairo_scale(cr, 1 / xk, 1 / xk);
		cairo_set_source_surface(cr, walls[i].thumb, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	} else {
		dv_rgba(cr, theme.fg, DV_FILLIDLE);
		cairo_fill(cr);
	}
}

/* The section's cards in what is left of the window, those in view drawn. */
static void
cards(cairo_t *cr, double x, double y, double w, double h)
{
	int wall = sec == SecWallpaper, n = wall ? nwalls : nthemes, across = MAX(2, (int)(w / (wall ? 150 : 110)));
	double gap = 8, cell = (w - 10 - gap * (across - 1)) / across, ch = wall ? round(cell * 0.6) : 48;
	int chosen = -1;

	for (int i = 0; i < n; i++)
		if (!strcmp(wall ? walls[i].path : themes[i].name, wall ? wallnow : themenow))
			chosen = i;
	grid = (DvRect){ x - 3, y - 3, w + 6, h + 6 };
	gridh = (n + across - 1) / across * (ch + gap) - gap;
	if (scrolled < 0)       /* just come here: the one in use in view */
		scrolled = MAX(0, chosen / across * (ch + gap) - (h - ch) / 2);
	scrolled = CLAMP(scrolled, 0, MAX(0, gridh - h));
	cairo_save(cr);
	cairo_rectangle(cr, grid.x, grid.y, grid.w, grid.h);
	cairo_clip(cr);
	for (int i = 0; i < n; i++) {
		DvRect b = { x + i % across * (cell + gap), y + i / across * (ch + gap) - scrolled, cell, ch };
		int lit = place(wall ? OnWall : OnTheme, i, 0, b);

		if (b.y + ch < y - 3 || b.y > y + h + 3)
			continue;
		if (wall)
			wallcard(cr, b, i);
		else
			themecard(cr, b, i);
		dv_roundrect(cr, b.x, b.y, b.w, b.h, 8);
		dv_rgba(cr, i == chosen ? theme.accent : theme.fg, i == chosen ? 1 : lit ? 0.8 : 0.2);
		cairo_set_line_width(cr, i == chosen || lit ? 2 : 1);
		cairo_stroke(cr);
	}
	cairo_restore(cr);
	if (gridh > h) {
		double bar = MAX(24, h * h / gridh);

		dv_roundrect(cr, x + w - 4, y + (h - bar) * scrolled / (gridh - h), 4, bar, 2);
		dv_rgba(cr, theme.fg, 0.3);
		cairo_fill(cr);
	}
}

/* The small desktop, made again only when what it shows has changed. */
static void
desktop(cairo_t *cr, double x, double y, double w, double h)
{
	static cairo_surface_t *pic;
	static double pw, ph, pk;

	if (!now.asked) {
		now.asked = 1;
		want(-1, wallnow, w, h);
	}
	if (picdirty || !pic || pw != w || ph != h || pk != xk) {
		if (pic)
			cairo_surface_destroy(pic);
		pic = dv_scaledimage(CAIRO_FORMAT_ARGB32, (int)w, (int)h, xk);
		pw = w, ph = h, pk = xk;
		now.theme = &theme;
		now.font = font;
		now.wayland = wl != NULL;
		now.light = rows[RowApps].current != 0;
		now.rain = rows[RowRain].current;
		now.under = rows[RowUnder].current == 1;
		now.frame = rows[RowFrame].current;
		now.titles = rows[RowTitles].current == 0;
		now.blur = rows[RowBlur].current > 0 ? amount : 0;
		now.growing = sec == SecDock && page == PageIcons;
		drawdesk(pic, &now, w, h, xk);
		picdirty = 0;
	}
	cairo_save(cr);
	dv_roundrect(cr, x, y, w, h, 8);
	cairo_clip(cr);
	cairo_set_source_surface(cr, pic, x, y);
	cairo_paint(cr);
	cairo_restore(cr);
}

static void
layout(cairo_t *cr)
{
	static const int themerows[] = { RowLook, RowApps }, wallrows[] = { RowRain, RowUnder, RowPattern, -1 },
		winrows[] = { RowFrame, RowTitles, RowBlur, RowAmount };
	double x = ox + navwidth + 15, w = cardw - x - ox, bottom = winh - oy;
	double ph = CLAMP(bottom - oy - 14 - optionsh, previewleast, previewh), y = oy + ph + 14;
	double headh = dv_header(cr, &theme, font, NULL, 0, 0) + 10, h;

	nstops = 0;
	grid = sliderhit = picturebox = (DvRect){ 0 };
	for (int i = 0; i < NSECS; i++) {
		DvRect b = { ox, oy + i * (navrow + 4), navwidth, navrow };
		int state = place(OnSection, i, 0, b) | (i == sec ? DV_CHOSEN : 0);

		dv_surface(cr, b, theme.fg, state);
		dv_rgba(cr, theme.fg, 1);
		dv_label(cr, font, secs[i].glyph, DV_HEADING, PANGO_WEIGHT_NORMAL, b.x + 22,
			b.y + (navrow - dv_textheight(cr, font, DV_HEADING)) / 2, 0, DV_CENTER);
		dv_label(cr, font, secs[i].label, DV_BODY, i == sec ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, b.x + 40,
			b.y + (navrow - dv_textheight(cr, font, DV_BODY)) / 2, navwidth - 44, DV_LEFT);
	}
	dv_rgba(cr, theme.fg, 0.15);
	cairo_rectangle(cr, ox + navwidth + 7, oy, 1, bottom - oy);
	cairo_fill(cr);
	desktop(cr, x, oy, w, ph);
	switch (sec) {
	case SecTheme:
		y += pairs(cr, x, y, w, themerows, 2, 1) + 14;
		dv_header(cr, &theme, font, "COLOURS", x, y);
		cards(cr, x, y + headh, w, bottom - y - headh);
		break;
	case SecWallpaper:
		h = wl ? 0 : pairs(cr, x, y, w, wallrows, 4, 0) + 14;
		dv_header(cr, &theme, font, "PICTURES", x, y);
		cards(cr, x, y + headh, w, bottom - h - y - headh);
		if (h > 0)
			pairs(cr, x, bottom - h + 14, w, wallrows, 4, 1);
		break;
	case SecWindows:
		if (wl)
			pairs(cr, x, y, w, winrows + 2, 2, 1);
		else
			pairs(cr, x, y, w, winrows, 4, 1);
		break;
	case SecDock:
		dockpane(cr, x, y, w);
		break;
	case SecBar:
		barpane(cr, x, y, w);
		break;
	}
}

static gboolean
draw(gpointer data)
{
	int w = cardw;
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
	layout(cr);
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

/* Where the cursor is among what was drawn, or -1. */
static int
at(On on)
{
	for (int i = 0; i < nstops; i++)
		if (same(stops[i].on, on))
			return i;
	return -1;
}

/* A card out of view scrolls into it. */
static void
reveal(int i)
{
	if (stops[i].on.kind != OnTheme && stops[i].on.kind != OnWall)
		return;
	if (stops[i].box.y < grid.y + 3)
		scrolled -= grid.y + 3 - stops[i].box.y;
	if (stops[i].box.y + stops[i].box.h > grid.y + grid.h - 3)
		scrolled += stops[i].box.y + stops[i].box.h - (grid.y + grid.h - 3);
	scrolled = MAX(0, scrolled);
}

/* The nearest one that way: what lies straight ahead before what's aside. */
static void
walk(int dx, int dy)
{
	int from = at(cursor), best = -1;
	double least = 1e9;
	DvRect a;

	if (from < 0)
		return;
	a = stops[from].box;
	for (int i = 0; i < nstops; i++) {
		DvRect b = stops[i].box;
		double ahead = dx > 0 ? b.x - (a.x + a.w) : dx < 0 ? a.x - (b.x + b.w)
			: dy > 0 ? b.y - (a.y + a.h) : a.y - (b.y + b.h);
		double aside = dx ? MAX(b.y - (a.y + a.h), a.y - (b.y + b.h)) : MAX(b.x - (a.x + a.w), a.x - (b.x + b.w));
		double off = dx ? fabs(b.y + b.h / 2 - a.y - a.h / 2) : fabs(b.x + b.w / 2 - a.x - a.w / 2);
		double cost = ahead + MAX(0, aside) * 4 + off * 0.1;

		/* up and down stay in the sections, or out of them */
		if (i == from || ahead < -13 || (dy && (stops[i].on.kind == OnSection) != (cursor.kind == OnSection)))
			continue;
		if (cost < least)
			least = cost, best = i;
	}
	if (best < 0)
		return;
	cursor = stops[best].on;
	/* into the sections: the one shown */
	if (cursor.kind == OnSection && dx)
		cursor.a = sec;
	reveal(best);
	if (cursor.kind == OnSection && dy)
		act(cursor);
}

/* The arrows (or h j k l) walk what can be chosen, Tab in the order drawn,
 * Enter or Space picks, and 1 to 5 are the sections. */
static void
keyact(KeySym sym, int shift)
{
	int dx = 0, dy = 0, i;

	hot.kind = OnNothing;
	switch (sym) {
	case XK_Escape: case XK_q:
		quit();
		return;
	case XK_1: case XK_2: case XK_3: case XK_4: case XK_5:
		cursoron = 1;
		cursor = (On){ OnSection, (int)(sym - XK_1), 0 };
		act(cursor);
		return;
	case XK_Tab: case XK_ISO_Left_Tab:
		if (nstops && cursoron) {
			i = (MAX(0, at(cursor)) + (shift || sym == XK_ISO_Left_Tab ? nstops - 1 : 1)) % nstops;
			cursor = stops[i].on;
			reveal(i);
			redraw();
			return;
		}
		break;
	case XK_Right: case XK_l:
		dx = 1;
		break;
	case XK_Left: case XK_h:
		dx = -1;
		break;
	case XK_Down: case XK_j:
		dy = 1;
		break;
	case XK_Up: case XK_k:
		dy = -1;
		break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (cursoron)
			act(cursor);
		return;
	default:
		return;
	}
	if (!cursoron || at(cursor) < 0) {
		cursoron = 1;
		cursor = (On){ OnSection, sec, 0 };
	} else if (dx && cursor.kind == OnSlider) {
		if (amount + dx >= 1 && amount + dx <= MAXAMOUNT)
			setamount(amount + dx);
		else if (dx < 0)
			walk(dx, 0);
	} else if (dx && cursor.kind == OnKnob) {
		const Part *p = partof(cursor.a);

		if (dx < 0 && *p->value <= p->lo)
			walk(dx, 0);
		else
			setpart(cursor.a, *p->value + dx * p->step);
	} else {
		walk(dx, dy);
	}
	redraw();
}

/* What is under the pointer; a card only where the cards show. */
static On
under(double x, double y)
{
	for (int i = 0; i < nstops; i++)
		if (dv_in(stops[i].box, x, y)
		    && ((stops[i].on.kind != OnTheme && stops[i].on.kind != OnWall) || dv_in(grid, x, y)))
			return stops[i].on;
	return (On){ 0 };
}

/* The picture's colour at x, y of the window, over a few pixels. */
static void
colourat(double x, double y, double rgb[3])
{
	int w = cairo_image_surface_get_width(picture), h = cairo_image_surface_get_height(picture), n = 0;
	int stride = cairo_image_surface_get_stride(picture), sum[3] = { 0, 0, 0 };
	int px = CLAMP((int)((x - picturebox.x) / picturebox.w * w), 0, w - 1);
	int py = CLAMP((int)((y - picturebox.y) / picturebox.h * h), 0, h - 1);

	for (int j = MAX(0, py - 1); j <= MIN(h - 1, py + 1); j++)
		for (int i = MAX(0, px - 1); i <= MIN(w - 1, px + 1); i++, n++) {
			const unsigned char *p = cairo_image_surface_get_data(picture) + j * stride + 4 * i;

			for (int c = 0; c < 3; c++)
				sum[c] += p[2 - c];
		}
	for (int c = 0; c < 3; c++)
		rgb[c] = lround((double)sum[c] / n) / 255.0;    /* as the file will have it */
}

static void
motion(double x, double y)
{
	On on;

	if (sliding) {
		setamount(1 + (int)lround(dv_sliderat(sliderbox, x) * (MAXAMOUNT - 1)));
		return;
	}
	if (held >= 0) {
		const Part *p = partof(held);

		setpart(held, p->lo + (int)lround(dv_sliderat(knobs[held], x) * (p->hi - p->lo)));
		return;
	}
	if (picture && (picking || dv_in(picturebox, x, y))) {
		overpicture = 1;
		overx = CLAMP(x, picturebox.x, picturebox.x + picturebox.w - 1);
		overy = CLAMP(y, picturebox.y, picturebox.y + picturebox.h - 1);
		colourat(overx, overy, over);
		if (picking) {
			docktint(over);
			picdirty = 1;
		}
		hot.kind = OnNothing;
		cursoron = 0;
		redraw();
		return;
	}
	if (overpicture) {
		overpicture = 0;
		redraw();
	}
	on = under(x, y);
	if (!same(on, hot)) {
		hot = on;
		if (on.kind)
			cursoron = 0; /* the pointer leads now */
		redraw();
	}
}

static void
press(int x, int y, unsigned int button)
{
	On on;

	if (x < 0 || y < 0 || x >= cardw || y >= winh) {
		quit();
		return;
	}
	if (button == Button4 || button == Button5) {     /* the wheel */
		if (dv_in(sliderhit, x, y)) {
			setamount(amount + (button == Button4 ? 1 : -1));
		} else if (dv_in(grid, x, y)) {
			scrolled = MAX(0, scrolled + (button == Button4 ? -40 : 40));
			hot.kind = OnNothing;
			redraw();
		} else if ((on = under(x, y)).kind == OnKnob) {
			const Part *p = partof(on.a);

			setpart(on.a, *p->value + (button == Button4 ? 1 : -1) * p->step);
		}
	}
	if (button != Button1)
		return;
	on = under(x, y);
	if (on.kind == OnKnob || (picture && dv_in(picturebox, x, y))) {
		if (on.kind == OnKnob)
			held = on.a;
		else
			picking = 1;
		motion(x, y);
		redraw();
		return;
	}
	if (dv_in(sliderhit, x, y)) {
		sliding = 1;
		motion(x, y);
		redraw();
		return;
	}
	act(on);
}

static void
release(unsigned int button)
{
	if (button == Button1 && (sliding || held >= 0 || picking)) {
		sliding = picking = 0;
		held = -1;
		redraw();
	}
}

static void
leave(void)
{
	if (picking)
		return;
	if (hot.kind || overpicture) {
		overpicture = 0;
		hot.kind = OnNothing;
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
			keyact(XLookupKeysym(&ev->xkey, 0), ev->xkey.state & ShiftMask);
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
	cardw = MIN(cardwidth, w - 16);
	winh = MIN(cardheight, h - 16);
	winx = (w - cardw) / 2;
	winy = (h - winh) / 2;
	if (dv_wscale(s) != xk)
		xk = dv_wscale(s), now.asked = 0;
	picdirty = 1;
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym, e->sym == XK_ISO_Left_Tab);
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
main(int argc, char *argv[])
{
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME");
	char dir[PATH_MAX];
	int mx, my, mw, mh;

	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	for (int i = 0; argc > 1 && i < NSECS; i++)
		if (!strcmp(argv[1], secs[i].word))
			sec = i;
	pool = g_thread_pool_new(load, NULL, 2, FALSE, NULL);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	readstate();
	readthemes();
	readwalls();
	snprintf(dir, sizeof dir, "%s/.local/state/scionux", home ? home : "");
	follow(dir, filechanged);
	if (cfg && *cfg)
		snprintf(dir, sizeof dir, "%s/scionux/dock", cfg);
	else
		snprintf(dir, sizeof dir, "%s/.config/scionux/dock", home ? home : "");
	follow(dir, partchanged);
	strcpy(strrchr(dir, '/'), "/bar");
	follow(dir, partchanged);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);

	if (getenv("WAYLAND_DISPLAY")) {
		rows[RowLook].notes[0] = "Icons in the theme's colours.";
		rows[RowLook].notes[1] = "Silhouette icons.";
		if (!(wl = dv_wopen())) {
			fputs("sxn-appearance: can't open the Wayland display\n", stderr);
			return 1;
		}
		dv_winput(wl, winput, NULL);
		dv_wwatch(wl);
		wsurf = dv_wpanel(wl, "sxn-appearance", wconfigure, NULL);
		dv_dockhold();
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
	cardw = MIN(cardwidth, mw - 16);
	winh = MIN(cardheight, mh - 16);
	winx = mx + (mw - cardw) / 2;
	winy = my + (mh - winh) / 2;
	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, cardw, winh, xk, "sxn-appearance", "POPUP_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask);
	XSelectInput(dpy, root, PropertyChangeMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = dv_xsurface(dpy, win, vis.visual, cardw, winh, xk);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-appearance: can't take the keyboard\n", stderr);
		return 1;
	}
	dv_dockhold();  /* what it is about stays in view */
	dv_xwatch(dpy, xevent, NULL);
	redraw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
