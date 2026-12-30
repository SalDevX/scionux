/*
 * sxn-shortcuts: every shortcut of the session, by category, in large text,
 * to find and run (Super + K, session/sxn-keys search).
 *
 *   sxn-shortcuts <list>    a list tools/hotkeys-pdf writes: a line a shortcut,
 *                           "<name>\t<keys>\t<request>\t<category>\t<what it
 *                           does>", then for one of a numbered set the set's
 *                           name and keys. Prints the request of the one
 *                           picked; exit 1 when cancelled
 *
 * The categories are down the left, the shortcuts under their headings on the
 * right, each with its keys drawn as keycaps. Up and Down choose, Left, Right
 * and Tab change category, typing narrows all of them, Enter runs, Escape
 * clears what's typed and then closes. Shortcuts that do the same share a row,
 * and a numbered set (workspaces 1 to 9) is one row that Enter opens. Under
 * them is what the one chosen does, in a sentence or two.
 *
 * Ctrl and + or - (or the buttons at the top) make everything larger or
 * smaller, kept in ~/.local/state/scionux/shortcuts-size (a percentage).
 * Colours are the theme's, moved where they'd be hard to read (config.h).
 *
 * On X a window over the monitor holding the keyboard and pointer; under dwl
 * (WAYLAND_DISPLAY set) an overlay layer surface over the output. Super + K
 * closes it again on both.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/extensions/Xinerama.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>

#include "scionux.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof *(a))
#define MAXCOMBOS 4

typedef struct {
	char *label, *flabel;           /* and case-folded */
	char *keys[MAXCOMBOS];          /* "Super + K", each way to do it */
	char *req;                      /* the first one's request */
	char *about;                    /* what it does, "" when the list doesn't say */
	GString *words;                 /* what else finds it: its keys and category */
	int ncombos, cat, set, score;   /* set: the numbered set it's in, or -1 */
} Row;

typedef struct {
	char *label, *keys, *about;
	int cat, open;
} Set;

/* A line on the right: a category's heading, a shortcut or a numbered set. */
enum { Heading, Shortcut, Numbered };
typedef struct {
	int kind, i, stacked;
	double y, h;
} Line;

static Row *rows;
static Set *sets;
static char **cats;
static int nrows, nsets, ncats;
static int *count;                      /* found in each category */
static int total;
static Line *lines;
static int nlines;

static char typed[256];
static size_t ntyped;
static int cat = -1;                    /* the category shown, -1 all of them */
static int sel = -1;                    /* the line chosen */
static double scroll, catscroll, contenth;
static int zoom;

static Display *dpy;
static Window win;
static XIC xic;
static cairo_surface_t *surface;
static cairo_t *measure;
static double xk = 1;
static int mw, mh;                      /* the monitor or output, in units */
static double cardx, cardy, cardw, cardh, z;   /* the card, and what multiplies its contents */
static double vw, vh, barw;             /* the card in its contents' own units; the sidebar */
static double abouth;                   /* the explanation's section, 0 for none */
static int aboutlines, abouttitle;      /* its lines of text, and whether the name fits above */
static int sized;
static DvWl *wl;
static DvWsurface *wsurf;
static int dirty = 1;
static int armed, armx = -1, army;
static DvRect smaller, larger, closebox;

static DvTheme theme;
static double dim[3], heading[3], line[3], chosen[3], onchosen[3], cap[3], capline[3], oncap[3], side[3], fg[3],
	onside[3], abouthead[3];

/* ----------------------------------------------------------------- colours */

static double
luminance(const double c[3])
{
	return 0.2126 * dv_tolinear(c[0]) + 0.7152 * dv_tolinear(c[1]) + 0.0722 * dv_tolinear(c[2]);
}

static double
contrast(const double a[3], const double b[3])
{
	double x = luminance(a) + 0.05, y = luminance(b) + 0.05;

	return x > y ? x / y : y / x;
}

static void
blend(const double a[3], const double b[3], double t, double out[3])
{
	int i;

	for (i = 0; i < 3; i++)
		out[i] = a[i] + (b[i] - a[i]) * t;
}

/* Colour c, moved toward white or black, whichever shows better on ground,
 * no further than it takes to stand out by ratio. */
static void
readable(const double c[3], const double ground[3], double ratio, double out[3])
{
	static const double white[3] = { 1, 1, 1 }, black[3] = { 0, 0, 0 };
	const double *end = contrast(white, ground) > contrast(black, ground) ? white : black;
	double t, was[3] = { c[0], c[1], c[2] };

	for (t = 0; t <= 1; t += 0.02) {
		blend(was, end, t, out);
		if (contrast(out, ground) >= ratio)
			return;
	}
	blend(was, end, 1, out);
}

static void
colours(void)
{
	double mid[3];

	dv_themedefaults(&theme);
	dv_themeload(&theme);
	readable(theme.fg, theme.bg, textcontrast, fg);
	blend(theme.bg, fg, 0.6, mid);
	readable(mid, theme.bg, dimcontrast, dim);
	blend(theme.bg, fg, 0.05, side);
	readable(dim, side, dimcontrast, dim);
	readable(fg, side, textcontrast, onside);
	readable(theme.accent, side, dimcontrast, abouthead);
	readable(theme.accent, theme.bg, dimcontrast, heading);
	readable(theme.accent, theme.bg, linecontrast, line);
	blend(theme.bg, theme.accent, 0.22, chosen);
	readable(fg, chosen, textcontrast, onchosen);
	blend(theme.bg, fg, 0.14, cap);
	blend(theme.bg, fg, 0.5, mid);
	readable(mid, theme.bg, linecontrast, capline);
	readable(fg, cap, textcontrast, oncap);
}

/* ---------------------------------------------------------------- the list */

static void *
need(void *p)
{
	if (!p) {
		perror("sxn-shortcuts");
		exit(1);
	}
	return p;
}

static int
category(const char *name)
{
	int i;

	for (i = 0; i < ncats; i++)
		if (!strcmp(cats[i], name))
			return i;
	cats = need(realloc(cats, (ncats + 1) * sizeof *cats));
	cats[ncats] = need(strdup(name));
	return ncats++;
}

static void
findable(Row *r, const char *keys)
{
	char **names = g_strsplit(keys, " + ", -1);
	size_t k;
	int i;

	for (i = 0; names[i]; i++) {
		for (k = 0; k < LENGTH(caps) && strcmp(caps[k].name, names[i]); k++);
		if (k < LENGTH(caps)) {
			g_string_append_printf(r->words, " %s", caps[k].words);
		} else {
			char *f = g_utf8_casefold(names[i], -1);

			g_string_append_printf(r->words, " %s", f);
			g_free(f);
		}
	}
	g_strfreev(names);
}

static int
readlist(const char *path)
{
	FILE *f = fopen(path, "r");
	char *buf = NULL;
	size_t size = 0;
	int i;

	if (!f)
		return 0;
	while (getline(&buf, &size, f) > 0) {
		char **p;
		Row *r = NULL;
		int c, set = -1;

		buf[strcspn(buf, "\n")] = '\0';
		p = g_strsplit(buf, "\t", 7);
		if (g_strv_length(p) < 3) {
			g_strfreev(p);
			continue;
		}
		c = category(p[3] && *p[3] ? p[3] : "Shortcuts");
		if (g_strv_length(p) == 7) {
			for (set = 0; set < nsets && strcmp(sets[set].label, p[5]); set++);
			if (set == nsets) {
				sets = need(realloc(sets, (nsets + 1) * sizeof *sets));
				sets[nsets++] = (Set){ need(strdup(p[5])), need(strdup(p[6])), need(strdup(p[4])), c, 0 };
			}
		}
		/* the same thing by other keys */
		for (i = 0; i < nrows; i++)
			if (rows[i].cat == c && !strcmp(rows[i].label, p[0]) && rows[i].ncombos < MAXCOMBOS)
				r = &rows[i];
		if (!r) {
			char *fc = g_utf8_casefold(cats[c], -1);

			rows = need(realloc(rows, (nrows + 1) * sizeof *rows));
			r = &rows[nrows++];
			memset(r, 0, sizeof *r);
			r->label = need(strdup(p[0]));
			r->flabel = g_utf8_casefold(p[0], -1);
			r->req = need(strdup(p[2]));
			r->about = need(strdup(p[3] && p[4] ? p[4] : ""));
			r->words = g_string_new(fc);
			r->cat = c;
			r->set = set;
			g_free(fc);
		}
		r->keys[r->ncombos++] = need(strdup(p[1]));
		findable(r, p[1]);
		g_strfreev(p);
	}
	free(buf);
	fclose(f);
	count = need(calloc(ncats + 1, sizeof *count));
	return nrows;
}

static int
wordstart(const char *hay, const char *needle)
{
	const char *p;

	for (p = hay; (p = strstr(p, needle)); p++)
		if (p == hay || !isalnum((unsigned char)p[-1]))
			return 1;
	return 0;
}

/* How well what's typed (terms, and whole) finds a row: 0 is best, -1 not at
 * all. Every word must be in the label or start one of its other words. */
static int
scored(const Row *r, char **terms, const char *whole)
{
	int i;

	for (i = 0; terms[i]; i++)
		if (*terms[i] && strcmp(terms[i], "+") && !strstr(r->flabel, terms[i]) && !wordstart(r->words->str, terms[i]))
			return -1;
	if (!*whole)
		return 0;
	return !strcmp(r->flabel, whole) ? 0 : g_str_has_prefix(r->flabel, whole) ? 1 : wordstart(r->flabel, whole) ? 2
		: strstr(r->flabel, whole) ? 3 : 4;
}

static int
byscore(const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b;

	return rows[x].score != rows[y].score ? rows[x].score - rows[y].score : x - y;
}

/* ------------------------------------------------------------------ layout */

static double
capwidth(const char *text)
{
	return fmax(capminw, ceil(dv_textwidth(measure, font, text, capsize, PANGO_WEIGHT_BOLD)) + 2 * cappad);
}

static const char *
captext(const char *name)
{
	size_t i;

	for (i = 0; i < LENGTH(caps); i++)
		if (!strcmp(caps[i].name, name))
			return caps[i].cap;
	return name;
}

/* The width of one way's keycaps; with cr, draws them from x, their top at y. */
static double
combo(cairo_t *cr, const char *keys, double x, double y)
{
	char **names = g_strsplit(keys, " + ", -1);
	double w = 0;
	int i;

	for (i = 0; names[i]; i++) {
		const char *t = captext(names[i]);
		double cw = capwidth(t), th;

		if (i)
			w += capgap;
		if (cr) {
			dv_roundrect(cr, x + w, y, cw, caph, 7);
			dv_rgba(cr, capline, 1);
			cairo_fill(cr);
			dv_roundrect(cr, x + w + 1.5, y + 1.5, cw - 3, caph - 5, 5.5);   /* thicker below, as a key is */
			dv_rgba(cr, cap, 1);
			cairo_fill(cr);
			th = dv_textheight(cr, font, capsize);
			dv_rgba(cr, oncap, 1);
			dv_label(cr, font, t, capsize, PANGO_WEIGHT_BOLD, x + w + cw / 2, y - 1 + (caph - th) / 2, 0, DV_CENTER);
		}
		w += cw;
	}
	g_strfreev(names);
	return w;
}

static double
orwidth(void)
{
	return ceil(dv_textwidth(measure, font, "or", hintsize, PANGO_WEIGHT_NORMAL)) + 20;
}

static int
combosof(const Line *l, char *const **keys)
{
	if (l->kind == Numbered) {
		*keys = &sets[l->i].keys;
		return 1;
	}
	*keys = rows[l->i].keys;
	return rows[l->i].ncombos;
}

static double
listw(void)
{
	return vw - barw - 2 * pad;
}

/* All of a line's ways: on one row (returns its width), or with wrap broken
 * into rows w wide (returns their height). */
static double
combos(cairo_t *cr, const Line *l, double x, double y, double w, int wrap)
{
	char *const *keys;
	int i, n = combosof(l, &keys);
	double at = 0, top = 0;

	for (i = 0; i < n; i++) {
		double cw = combo(NULL, keys[i], 0, 0), sep = i ? orwidth() : 0;

		if (wrap && i && at + sep + cw > w) {
			at = sep = 0;
			top += caph + 8;
		}
		if (sep && cr) {
			dv_rgba(cr, sel >= 0 && &lines[sel] == l ? onchosen : dim, 1);
			dv_label(cr, font, "or", hintsize, PANGO_WEIGHT_NORMAL, x + at + sep / 2,
				y + top + (caph - dv_textheight(cr, font, hintsize)) / 2, 0, DV_CENTER);
		}
		if (cr)
			combo(cr, keys[i], x + at + sep, y + top);
		at += sep + cw;
	}
	return wrap ? top + caph : at;
}

static const char *
labelof(const Line *l)
{
	return l->kind == Heading ? cats[l->i] : l->kind == Numbered ? sets[l->i].label : rows[l->i].label;
}

static const char *
aboutof(const Line *l)
{
	return l->kind == Numbered ? sets[l->i].about : l->kind == Shortcut ? rows[l->i].about : "";
}

static double
bodyh(void)
{
	return vh - headerh - footerh;
}

/* The shortcuts' part of it, over what's said of the one chosen. */
static double
listh(void)
{
	return bodyh() - abouth;
}

static PangoLayout *
abouttext(cairo_t *cr, const char *text)
{
	PangoLayout *l = dv_text(cr, font, text, aboutsize, PANGO_WEIGHT_NORMAL);

	pango_layout_set_width(l, (int)((listw() - 2 * 14) * PANGO_SCALE));
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	return l;
}

/* The section is as high as the longest text needs, so the list stays put as
 * the choice moves. Where that takes too much of a small card (at a large text
 * size) the name, which the list has too, goes first, and then lines do. */
static void
sizeabout(void)
{
	double lineh = dv_textheight(measure, font, aboutsize), titleh = dv_textheight(measure, font, labelsize) + 4;
	double room = bodyh() * aboutmost - 2 * aboutpad;
	int i, most = 0;

	for (i = 0; i < nrows; i++) {
		PangoLayout *l;

		if (!*rows[i].about)
			continue;
		l = abouttext(measure, rows[i].about);
		if (pango_layout_get_line_count(l) > most)
			most = pango_layout_get_line_count(l);
		g_object_unref(l);
	}
	abouttitle = room >= titleh + most * lineh;
	aboutlines = (int)fmin(most, floor((room - (abouttitle ? titleh : 0)) / lineh));
	if (aboutlines < 1)
		aboutlines = abouttitle = 0;
	abouth = aboutlines ? ceil(2 * aboutpad + (abouttitle ? titleh : 0) + aboutlines * lineh) : 0;
}

static void
clamp(void)
{
	double most = fmax(0, contenth - listh()), all = (ncats + 1) * cath + 16;

	scroll = fmin(fmax(scroll, 0), most);
	catscroll = fmin(fmax(catscroll, 0), fmax(0, all - bodyh()));
}

static void
push(int kind, int i)
{
	Line *l = &lines[nlines++];
	double w = listw() - 2 * 14;

	*l = (Line){ .kind = kind, .i = i, .y = contenth };
	if (kind == Heading) {
		l->h = headh;
	} else {
		double lw = dv_textwidth(measure, font, labelof(l), labelsize, PANGO_WEIGHT_MEDIUM);

		if (kind == Numbered || rows[i].set >= 0)
			w -= 30;   /* the arrow, or how far in its rows are */
		l->stacked = lw + labelgap + combos(NULL, l, 0, 0, 0, 0) > w;
		l->h = l->stacked ? 14 + dv_textheight(measure, font, labelsize) + 8 + combos(NULL, l, 0, 0, w, 1) + 14 : rowh;
	}
	contenth += l->h + (kind == Heading ? 0 : 4);
}

/* The lines, from what's typed, the category and the sets that are open. */
static void
build(void)
{
	char *whole = g_utf8_casefold(typed, -1), **terms;
	int *order = need(malloc((nrows + 1) * sizeof *order)), *catorder = need(malloc((ncats + 1) * sizeof *catorder));
	int *best = need(malloc((ncats + 1) * sizeof *best));
	int i, j, k, digit = strpbrk(typed, "0123456789") != NULL;

	g_strstrip(whole);
	terms = g_strsplit_set(whole, " \t", -1);
	free(lines);
	lines = need(malloc((nrows + nsets + ncats + 1) * sizeof *lines));
	nlines = 0;
	contenth = 0;
	total = 0;
	for (i = 0; i <= ncats; i++) {
		if (i < ncats)
			count[i] = 0;
		best[i] = 99;
		catorder[i] = i;
	}
	for (i = 0; i < nrows; i++) {
		order[i] = i;
		if ((rows[i].score = scored(&rows[i], terms, whole)) < 0)
			continue;
		count[rows[i].cat]++;
		total++;
		if (rows[i].score < best[rows[i].cat])
			best[rows[i].cat] = rows[i].score;
	}
	if (*whole) {
		/* what fits best first, the categories too */
		qsort(order, nrows, sizeof *order, byscore);
		for (i = 1; i < ncats; i++)
			for (j = i; j && best[catorder[j]] < best[catorder[j - 1]]; j--) {
				k = catorder[j];
				catorder[j] = catorder[j - 1];
				catorder[j - 1] = k;
			}
	}
	for (k = 0; k < ncats; k++) {
		int c = catorder[k];

		if (!count[c] || (cat >= 0 && c != cat))
			continue;
		push(Heading, c);
		for (i = 0; i < nrows; i++) {
			Row *r = &rows[order[i]];

			if (r->cat != c || r->score < 0)
				continue;
			if (r->set >= 0 && !digit) {
				for (j = 0; j < nlines && !(lines[j].kind == Numbered && lines[j].i == r->set); j++);
				if (j == nlines)
					push(Numbered, r->set);
				if (!sets[r->set].open)
					continue;
			}
			push(Shortcut, order[i]);
		}
	}
	contenth += 12;
	g_strfreev(terms);
	g_free(whole);
	free(order);
	free(catorder);
	free(best);
	for (sel = 0; sel < nlines && lines[sel].kind == Heading; sel++);
	if (sel == nlines)
		sel = -1;
	scroll = 0;
	clamp();
	dirty = 1;
}

static void
show(void)
{
	double top, bottom;

	if (sel >= 0) {
		top = lines[sel].y;
		bottom = top + lines[sel].h + 8;
		if (sel && lines[sel - 1].kind == Heading)
			top = lines[sel - 1].y;
		if (bottom > scroll + listh())
			scroll = bottom - listh();
		if (top < scroll)
			scroll = top;
	}
	top = (cat + 1) * cath;
	if (top < catscroll)
		catscroll = top;
	if (top + cath + 16 > catscroll + bodyh())
		catscroll = top + cath + 16 - bodyh();
	clamp();
	dirty = 1;
}

static void
resize(void)
{
	z = base * zooms[zoom];
	cardw = fmin(mw - 2 * screengap, cardwidth * z);
	cardh = fmin(mh - 2 * screengap, cardheight * z);
	cardx = round((mw - cardw) / 2);
	cardy = round((mh - cardh) / 2);
	vw = cardw / z;
	vh = cardh / z;
	barw = vw < narrow ? narrowbarw : sidebarw;
	sizeabout();
	sized = 1;
}

/* ---------------------------------------------------------------- the size */

static char *
sizefile(void)
{
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");

	if (state && *state)
		return g_strdup_printf("%s/scionux/shortcuts-size", state);
	return g_strdup_printf("%s/.local/state/scionux/shortcuts-size", home ? home : "");
}

static void
readsize(void)
{
	char *path = sizefile();
	FILE *f = fopen(path, "r");
	int percent = 100;
	size_t i;

	if (f) {
		if (fscanf(f, "%d", &percent) != 1)
			percent = 100;
		fclose(f);
	}
	for (i = 0; i < LENGTH(zooms); i++)
		if (percent >= (int)lround(zooms[i] * 100))
			zoom = i;
	g_free(path);
}

static void
setzoom(int to)
{
	int kind = sel >= 0 ? lines[sel].kind : -1, i = sel >= 0 ? lines[sel].i : -1, l;
	char *path, *tmp, *dir;
	FILE *f;

	to = to < 0 ? 0 : to >= (int)LENGTH(zooms) ? (int)LENGTH(zooms) - 1 : to;
	if (to == zoom)
		return;
	zoom = to;
	resize();
	build();
	for (l = 0; l < nlines; l++)
		if (lines[l].kind == kind && lines[l].i == i)
			sel = l;
	show();
	path = sizefile();
	tmp = g_strdup_printf("%s.new", path);
	dir = g_path_get_dirname(path);
	g_mkdir_with_parents(dir, 0755);
	if ((f = fopen(tmp, "w"))) {
		fprintf(f, "%ld\n", lround(zooms[zoom] * 100));
		if (fclose(f) || rename(tmp, path))
			unlink(tmp);
	}
	g_free(dir);
	g_free(tmp);
	g_free(path);
}

/* ----------------------------------------------------------------- drawing */

static void
label(cairo_t *cr, const char *text, int px, int weight, const double c[3], double x, double mid, double maxw, int align)
{
	dv_rgba(cr, c, 1);
	dv_label(cr, font, text, px, weight, x, mid - dv_textheight(cr, font, px) / 2, maxw, align);
}

static void
sizebutton(cairo_t *cr, DvRect r, const char *text, int px, int off)
{
	dv_roundrect(cr, r.x + 0.75, r.y + 0.75, r.w - 1.5, r.h - 1.5, 8);
	dv_rgba(cr, off ? cap : capline, 1);
	cairo_set_line_width(cr, 1.5);
	cairo_stroke(cr);
	label(cr, text, px, PANGO_WEIGHT_BOLD, off ? dim : fg, r.x + r.w / 2, r.y + r.h / 2, 0, DV_CENTER);
}

static void
drawheader(cairo_t *cr)
{
	double x = pad, mid = headerh / 2.0, right = vw - pad, w, th;
	char text[32];

	closebox = (DvRect){ right - 44, mid - 22, 44, 44 };
	larger = (DvRect){ closebox.x - 12 - 48, mid - 22, 48, 44 };
	w = 62;
	smaller = (DvRect){ larger.x - w - 48, mid - 22, 48, 44 };
	sizebutton(cr, smaller, "A", 16, zoom == 0);
	sizebutton(cr, larger, "A", 26, zoom == (int)LENGTH(zooms) - 1);
	snprintf(text, sizeof text, "%ld%%", lround(zooms[zoom] * 100));
	label(cr, text, hintsize, PANGO_WEIGHT_NORMAL, dim, larger.x - w / 2, mid, 0, DV_CENTER);
	label(cr, "✕", 22, PANGO_WEIGHT_BOLD, fg, closebox.x + 22, mid, 0, DV_CENTER);

	label(cr, "\U000f0349", 28, PANGO_WEIGHT_NORMAL, heading, x, mid, 0, DV_LEFT);
	x += 44;
	th = dv_textheight(cr, font, searchsize);
	w = smaller.x - 20 - x;
	if (ntyped) {
		PangoLayout *l = dv_text(cr, font, typed, searchsize, PANGO_WEIGHT_NORMAL);
		int tw;

		pango_layout_get_pixel_size(l, &tw, NULL);
		if (tw > w - 4) {
			pango_layout_set_width(l, (int)((w - 4) * PANGO_SCALE));
			pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_START);
			tw = (int)w - 4;
		}
		dv_rgba(cr, fg, 1);
		cairo_move_to(cr, x, mid - th / 2);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		x += tw + 2;
	} else {
		label(cr, "Type what you want to do", searchsize, PANGO_WEIGHT_NORMAL, dim, x + 8, mid, w - 8, DV_LEFT);
	}
	cairo_rectangle(cr, x, mid - th / 2, 3, th);
	dv_rgba(cr, line, 1);
	cairo_fill(cr);
}

static void
drawcats(cairo_t *cr)
{
	int i;
	size_t k;

	cairo_save(cr);
	cairo_rectangle(cr, 0, headerh, barw, bodyh());
	cairo_clip(cr);
	dv_rgba(cr, side, 1);
	cairo_paint(cr);
	for (i = -1; i < ncats; i++) {
		const char *name = i < 0 ? "All" : cats[i], *glyph = "\U000f0572";
		double y = headerh + 8 + (i + 1) * cath - catscroll, mid = y + cath / 2.0, x = 10, w = barw - 20;
		int n = i < 0 ? total : count[i], on = i == cat;
		const double *c = on ? onchosen : n ? fg : dim;
		char num[16];

		for (k = 0; k < LENGTH(glyphs); k++)
			if (!strcmp(glyphs[k].name, name))
				glyph = glyphs[k].glyph;
		if (on) {
			dv_roundrect(cr, x, y + 2, w, cath - 4, 8);
			dv_rgba(cr, chosen, 1);
			cairo_fill(cr);
			dv_roundrect(cr, x, y + 10, 4, cath - 20, 2);
			dv_rgba(cr, line, 1);
			cairo_fill(cr);
		}
		snprintf(num, sizeof num, "%d", n);
		label(cr, glyph, 23, PANGO_WEIGHT_NORMAL, on ? onchosen : n ? heading : dim, x + 28, mid, 0, DV_CENTER);
		label(cr, name, catsize, on ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, c, x + 50, mid,
			w - 50 - (ntyped && n ? 36 : 6), DV_LEFT);
		if (ntyped && n)
			label(cr, num, hintsize, PANGO_WEIGHT_NORMAL, on ? onchosen : dim, x + w - 10, mid, 0, DV_RIGHT);
	}
	cairo_restore(cr);
}

static void
drawline(cairo_t *cr, const Line *l, double x, double y, double w, int on)
{
	const double *c = on ? onchosen : fg;
	double mid = y + rowh / 2.0, lx = x + 14, right = x + w - 14;

	if (l->kind == Heading) {
		label(cr, labelof(l), headsize, PANGO_WEIGHT_BOLD, heading, x + 14, y + headh / 2.0 + 4, w, DV_LEFT);
		return;
	}
	if (on) {
		dv_roundrect(cr, x + 1, y + 1, w - 2, l->h - 2, 9);
		dv_rgba(cr, chosen, 1);
		cairo_fill_preserve(cr);
		dv_rgba(cr, line, 1);
		cairo_set_line_width(cr, 2);
		cairo_stroke(cr);
	}
	if (l->kind == Shortcut && rows[l->i].set >= 0 && sets[rows[l->i].set].open)
		lx += 30;
	if (l->stacked) {
		double th = dv_textheight(cr, font, labelsize);

		mid = y + 14 + th / 2;
		combos(cr, l, lx + (l->kind == Numbered ? 30 : 0), y + 14 + th + 8, right - lx - 30, 1);
	} else {
		combos(cr, l, right - combos(NULL, l, 0, 0, 0, 0), y + (rowh - caph) / 2.0, 0, 0);
	}
	if (l->kind == Numbered) {
		label(cr, sets[l->i].open ? "\U000f0140" : "\U000f0142", 24, PANGO_WEIGHT_NORMAL, on ? onchosen : heading,
			lx + 8, mid, 0, DV_CENTER);
		lx += 30;
	}
	label(cr, labelof(l), labelsize, PANGO_WEIGHT_MEDIUM, c, lx, mid, right - lx, DV_LEFT);
}

static void
drawlist(cairo_t *cr)
{
	double x = barw + pad - 6, w = listw() + 6, h = listh();
	int i;

	cairo_save(cr);
	cairo_rectangle(cr, barw, headerh, vw - barw, h);
	cairo_clip(cr);
	for (i = 0; i < nlines; i++)
		if (lines[i].y + lines[i].h > scroll && lines[i].y < scroll + h)
			drawline(cr, &lines[i], x, headerh + lines[i].y - scroll, w, i == sel);
	if (!nlines) {
		label(cr, "No shortcut found", labelsize, PANGO_WEIGHT_BOLD, fg, barw + (vw - barw) / 2, headerh + h / 2 - 20, 0, DV_CENTER);
		label(cr, "Esc clears what you typed", catsize, PANGO_WEIGHT_NORMAL, dim, barw + (vw - barw) / 2,
			headerh + h / 2 + 18, 0, DV_CENTER);
	}
	if (contenth > h) {   /* where in the list this is */
		double bar = fmax(48, h * h / contenth), at = (h - bar - 8) * scroll / (contenth - h);

		dv_roundrect(cr, vw - 12, headerh + 4 + at, 6, bar, 3);
		dv_rgba(cr, capline, 1);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

/* What the shortcut chosen does, under the list. */
static void
drawabout(cairo_t *cr)
{
	double x = barw + pad + 8, y = vh - footerh - abouth;
	const Line *l = sel >= 0 ? &lines[sel] : NULL;
	PangoLayout *t;

	if (!abouth)
		return;
	dv_rgba(cr, side, 1);
	cairo_rectangle(cr, barw, y, vw - barw, abouth);
	cairo_fill(cr);
	dv_rgba(cr, cap, 1);
	cairo_rectangle(cr, barw, y, vw - barw, 1);
	cairo_fill(cr);
	if (!l || !*aboutof(l))
		return;
	y += aboutpad;
	if (abouttitle) {
		dv_rgba(cr, abouthead, 1);
		dv_label(cr, font, labelof(l), labelsize, PANGO_WEIGHT_BOLD, x, y, listw() - 2 * 14, DV_LEFT);
		y += dv_textheight(cr, font, labelsize) + 4;
	}
	t = abouttext(cr, aboutof(l));
	pango_layout_set_height(t, -aboutlines);
	pango_layout_set_ellipsize(t, PANGO_ELLIPSIZE_END);
	dv_rgba(cr, onside, 1);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, t);
	g_object_unref(t);
}

static void
drawfooter(cairo_t *cr)
{
	static const char *const hints[][2] = {
		{ "Enter", NULL }, { "↑ ↓", "Choose" }, { "← →", "Category" }, { "Ctrl + −", "Text size" }, { "Esc", "Close" } };
	double x = pad, mid = vh - footerh / 2.0;
	size_t i;

	for (i = 0; i < LENGTH(hints); i++) {
		const char *what = hints[i][1];
		double w;

		if (!i)
			what = sel >= 0 && lines[sel].kind == Numbered ? sets[lines[sel].i].open ? "Close the set" : "Show all nine" : "Run";
		if (!i && sel >= 0 && lines[sel].kind == Numbered && !sets[lines[sel].i].open && strstr(sets[lines[sel].i].label, "12"))
			what = "Show all twelve";
		if (i == LENGTH(hints) - 1 && ntyped)
			what = "Clear";
		w = dv_textwidth(cr, font, hints[i][0], hintsize, PANGO_WEIGHT_BOLD);
		if (x + w + 8 + dv_textwidth(cr, font, what, hintsize, PANGO_WEIGHT_NORMAL) > vw - pad)
			break;
		label(cr, hints[i][0], hintsize, PANGO_WEIGHT_BOLD, fg, x, mid, 0, DV_LEFT);
		x += w + 8;
		dv_rgba(cr, dim, 1);
		x += dv_label(cr, font, what, hintsize, PANGO_WEIGHT_NORMAL, x, mid - dv_textheight(cr, font, hintsize) / 2, 0, DV_LEFT) + 28;
	}
}

static cairo_t *
context(cairo_surface_t *s)
{
	cairo_t *cr = cairo_create(s);
	cairo_font_options_t *fo = cairo_font_options_create();

	/* measured at one size and drawn at another: widths that don't jump */
	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
	cairo_set_font_options(cr, fo);
	cairo_font_options_destroy(fo);
	return cr;
}

static void
draw(void)
{
	cairo_t *cr;

	if (!dirty || !sized)
		return;
	if (wl && !(surface = dv_wbuffer(wsurf)))
		return;   /* drawn when the compositor lets one go */
	dirty = 0;
	cr = context(surface);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	dv_rgba(cr, theme.bg, scrimalpha);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	dv_roundrect(cr, cardx, cardy, cardw, cardh, radius);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill_preserve(cr);
	cairo_save(cr);
	cairo_clip(cr);
	cairo_translate(cr, cardx, cardy);
	cairo_scale(cr, z, z);
	drawcats(cr);
	drawlist(cr);
	drawabout(cr);
	drawheader(cr);
	drawfooter(cr);
	dv_rgba(cr, cap, 1);
	cairo_rectangle(cr, 0, headerh - 1, vw, 1);
	cairo_rectangle(cr, 0, vh - footerh, vw, 1);
	cairo_fill(cr);
	cairo_restore(cr);
	dv_roundrect(cr, cardx + border / 2.0, cardy + border / 2.0, cardw - border, cardh - border, radius - border / 2.0);
	cairo_set_line_width(cr, border);
	dv_rgba(cr, line, 1);
	cairo_stroke(cr);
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

/* ------------------------------------------------------------------ events */

/* Gone, and the keyboard let go, before answering. */
static void
finish(const char *req)
{
	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
		dv_wclose(wl);
	} else {
		XUngrabKeyboard(dpy, CurrentTime);
		XUngrabPointer(dpy, CurrentTime);
		XDestroyWindow(dpy, win);
		XCloseDisplay(dpy);
	}
	if (!req)
		exit(1);
	puts(req);
	exit(fflush(stdout) ? 1 : 0);
}

static void
choose(int l)
{
	int i, set;

	if (l < 0 || l >= nlines || lines[l].kind == Heading)
		return;
	if (lines[l].kind == Shortcut)
		finish(rows[lines[l].i].req);
	set = lines[l].i;
	sets[set].open = !sets[set].open;
	{
		double was = scroll;

		build();
		scroll = was;
	}
	for (i = 0; i < nlines; i++)
		if (lines[i].kind == Numbered && lines[i].i == set)
			sel = i;
	/* its rows in view, as many as fit under it */
	if (sets[set].open) {
		int last = sel;

		for (i = sel; i < nlines && (i == sel || (lines[i].kind == Shortcut && rows[lines[i].i].set == set)); i++)
			if (lines[i].y + lines[i].h - lines[sel].y < listh())
				last = i;
		scroll = fmax(scroll, lines[last].y + lines[last].h + 8 - listh());
	}
	show();
}

static void
step(int by, int times)
{
	int at = sel;

	if (sel < 0)
		return;
	while (times--) {
		int next = at + by;

		while (next >= 0 && next < nlines && lines[next].kind == Heading)
			next += by;
		if (next < 0 || next >= nlines)
			break;
		at = next;
	}
	sel = at;
	show();
}

/* The next category that has something, round to All again. */
static void
turn(int by)
{
	int i, c = cat + 1;

	for (i = 0; i <= ncats; i++) {
		c = (c + by + ncats + 1) % (ncats + 1);
		if (!c || count[c - 1])
			break;
	}
	cat = c - 1;
	build();
	show();
}

static void
retyped(void)
{
	typed[ntyped] = '\0';
	cat = -1;   /* what's typed is looked for everywhere */
	build();
	show();
}

static void
keyact(KeySym ks, const char *buf, int n, unsigned int state)
{
	int page = (int)(listh() / (rowh + 4)) - 1;

	if (page < 1)
		page = 1;
	if (state & ControlMask) {
		switch (ks) {
		case XK_plus: case XK_equal: case XK_KP_Add: setzoom(zoom + 1); break;
		case XK_minus: case XK_underscore: case XK_KP_Subtract: setzoom(zoom - 1); break;
		case XK_0: case XK_KP_0: setzoom(1); break;
		case XK_n: case XK_j: step(1, 1); break;
		case XK_p: case XK_k: step(-1, 1); break;
		case XK_u: ntyped = 0; retyped(); break;
		case XK_w: case XK_BackSpace:
			while (ntyped && typed[ntyped - 1] == ' ')
				ntyped--;
			while (ntyped && typed[ntyped - 1] != ' ')
				ntyped--;
			retyped();
			break;
		case XK_c: case XK_bracketleft: finish(NULL); break;
		}
		return;
	}
	if (state & (Mod1Mask | Mod4Mask)) {
		if (ks == XK_k)   /* the key that opened it closes it */
			finish(NULL);
		return;
	}
	switch (ks) {
	case XK_Escape:
		if (!ntyped)
			finish(NULL);
		ntyped = 0;
		retyped();
		break;
	case XK_Return: case XK_KP_Enter: choose(sel); break;
	case XK_Down: case XK_KP_Down: step(1, 1); break;
	case XK_Up: case XK_KP_Up: step(-1, 1); break;
	case XK_Next: case XK_KP_Next: step(1, page); break;
	case XK_Prior: case XK_KP_Prior: step(-1, page); break;
	case XK_Home: case XK_KP_Home: step(-1, nlines); break;
	case XK_End: case XK_KP_End: step(1, nlines); break;
	case XK_Left: case XK_KP_Left: case XK_ISO_Left_Tab: turn(-1); break;
	case XK_Right: case XK_KP_Right: turn(1); break;
	case XK_Tab: turn(state & ShiftMask ? -1 : 1); break;
	case XK_BackSpace:
		if (!ntyped)
			break;
		while (ntyped && ((unsigned char)typed[--ntyped] & 0xC0) == 0x80);
		retyped();
		break;
	default:
		if (n > 0 && !iscntrl((unsigned char)buf[0]) && ntyped + n < sizeof typed - 1 && (ntyped || buf[0] != ' ')) {
			memcpy(typed + ntyped, buf, n);
			ntyped += n;
			retyped();
		}
	}
}

/* The line under a point of the card, or -1. */
static int
lineat(double x, double y)
{
	int i;

	if (x < barw || x >= vw - 14 || y < headerh || y >= vh - footerh - abouth)
		return -1;
	y += scroll - headerh;
	for (i = 0; i < nlines; i++)
		if (y >= lines[i].y && y < lines[i].y + lines[i].h)
			return lines[i].kind == Heading ? -1 : i;
	return -1;
}

static void
press(double x, double y, unsigned int button)
{
	double vx = (x - cardx) / z, vy = (y - cardy) / z;
	int c, inbody = vy >= headerh && vy < vh - footerh;

	if (button == Button4 || button == Button5) {
		double by = (button == Button4 ? -1 : 1) * 2.0 * (rowh + 4);

		if (vx < barw)
			catscroll += by;
		else
			scroll += by;
		clamp();
		dirty = 1;
		return;
	}
	if (button != Button1)
		return;
	if (vx < 0 || vy < 0 || vx >= vw || vy >= vh || dv_in(closebox, vx, vy))
		finish(NULL);
	if (dv_in(smaller, vx, vy)) {
		setzoom(zoom - 1);
	} else if (dv_in(larger, vx, vy)) {
		setzoom(zoom + 1);
	} else if (inbody && vx < barw) {
		c = (int)floor((vy - headerh - 8 + catscroll) / cath) - 1;
		if (c >= -1 && c < ncats && (c < 0 || count[c])) {
			cat = c;
			build();
			show();
		}
	} else {
		choose(lineat(vx, vy));
	}
}

/* The pointer chooses once it moves, not because the card opened under it. */
static void
motion(double x, double y)
{
	int l;

	if (!armed) {
		if (armx < 0) {
			armx = (int)x;
			army = (int)y;
			return;
		}
		if (fabs(x - armx) + fabs(y - army) < 4)
			return;
		armed = 1;
	}
	if ((l = lineat((x - cardx) / z, (y - cardy) / z)) >= 0 && l != sel) {
		sel = l;
		dirty = 1;
	}
}

/* ----------------------------------------------------------------- Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h)
		finish(NULL);   /* its output went away */
	if (w != mw || h != mh) {
		mw = w;
		mh = h;
		resize();
		build();
	}
	dirty = 1;
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY: keyact(e->sym, e->text, strlen(e->text), e->mods); break;
	case DV_WPRESS: press(e->x, e->y, e->button); break;
	case DV_WENTER:
	case DV_WMOTION: motion(e->x, e->y); break;
	}
}

static int
wmain(void)
{
	struct pollfd again = { .events = POLLIN };

	/* dwl keeps its own keys from a surface that holds the keyboard, so
	 * Super + K on an open list comes as a second copy: it closes the first */
	if (!dv_runsend("shortcuts-request", "close\n"))
		return 1;
	again.fd = dv_runfifo("shortcuts-request");
	if (!(wl = dv_wopen())) {
		fputs("sxn-shortcuts: can't open the Wayland display\n", stderr);
		return 2;
	}
	dv_winput(wl, winput, NULL);
	wsurf = dv_wlayer(wl, DV_WOVERLAY, DV_WANCHORTOP | DV_WANCHORBOTTOM | DV_WANCHORLEFT | DV_WANCHORRIGHT,
		0, 0, "sxn-shortcuts", wconfigure, NULL);
	dv_wexclusive(wsurf, -1);
	dv_wkeyboard(wsurf, DV_WKEYEXCLUSIVE);
	dv_wcommit(wsurf);
	for (;;) {
		if (dirty && dv_wconfigured(wsurf))
			draw();
		if (dv_wpoll(wl, &again, again.fd >= 0, -1) < 0)
			return 2;
		if (again.revents & POLLIN)
			finish(NULL);
	}
}

/* ----------------------------------------------------------------------- X */

static void
xkey(XKeyEvent *e)
{
	char buf[64];
	KeySym ks = NoSymbol;
	Status status;
	int n;

	if (dv_xlevelkey(e))
		return;
	n = xic ? Xutf8LookupString(xic, e, buf, sizeof buf - 1, &ks, &status) : XLookupString(e, buf, sizeof buf - 1, &ks, NULL);
	if (n < 0)
		n = 0;
	buf[n] = '\0';
	keyact(ks, buf, n, e->state);
}

static int
xmain(void)
{
	XEvent ev;
	XIM xim;
	DvVisual vis;
	int screen, mx, my;

	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-shortcuts: can't open the display\n", stderr);
		return 2;
	}
	XSetLocaleModifiers("");
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	resize();
	build();
	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, mx, my, mw, mh, xk, "sxn-shortcuts", "POPUP_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	if ((xim = XOpenIM(dpy, NULL, NULL, NULL)))
		xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
			XNClientWindow, win, XNFocusWindow, win, NULL);
	if (xic)
		XSetICFocus(xic);
	surface = dv_xsurface(dpy, win, vis.visual, mw, mh, xk);
	XMapRaised(dpy, win);
	if (!(dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, None) & DV_GRABKEYBOARD)) {
		fputs("sxn-shortcuts: couldn't take the keyboard\n", stderr);
		return 2;
	}
	for (;;) {
		if (!XPending(dpy))   /* what has come first, then one picture of it */
			draw();
		XNextEvent(dpy, &ev);
		if (XFilterEvent(&ev, None))
			continue;
		dv_xunits(&ev, xk);
		switch (ev.type) {
		case Expose: dirty = 1; break;
		case KeyPress: xkey(&ev.xkey); break;
		case ButtonPress: press(ev.xbutton.x, ev.xbutton.y, ev.xbutton.button); break;
		case MotionNotify: motion(ev.xmotion.x, ev.xmotion.y); break;
		}
	}
}

int
main(int argc, char *argv[])
{
	setlocale(LC_CTYPE, "");
	if (argc != 2 || argv[1][0] == '-') {
		fputs("usage: sxn-shortcuts <list>\n", stderr);
		return 2;
	}
	if (!readlist(argv[1])) {
		fprintf(stderr, "sxn-shortcuts: no shortcuts in %s\n", argv[1]);
		return 2;
	}
	measure = context(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1));
	colours();
	readsize();
	return getenv("WAYLAND_DISPLAY") ? wmain() : xmain();
}
