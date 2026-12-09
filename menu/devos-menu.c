/*
 * devos-menu: the dwm session's menus, Omarchy's select menu
 * (shell/plugins/menu/Menu.qml, as omarchy-menu-select opens it): a card in
 * the middle of the screen, the screen dimmed behind it, with a search line
 * that says the prompt and the options under it. Typing narrows them, the
 * arrows move, Enter picks, Escape or a click outside cancels.
 *
 *   devos-menu [-p prompt] [--width px] [--plain] [--back] [--grid] [dmenu's other options] < options
 *
 * It reads and answers as dmenu does, so it stands in for it (devos-ui,
 * clipmenu): one option a line on stdin, the pick on stdout, exit 1 when
 * cancelled. Enter with nothing matching, or Shift + Enter, prints what was
 * typed; Tab copies the option under the cursor into the search line. With
 * nothing on stdin it only asks for a line of text.
 *
 * As in omarchy-menu-select, an option may lead with a glyph and trail a
 * subtext: "<glyph><TAB><label>" or "<glyph><TAB><label><TAB><subtext>". The
 * glyph is shown and never printed; a subtext is printed after the label and
 * a tab, so options with the same label stay apart. --plain takes every line
 * as it is, for lists whose lines may hold tabs of their own (the clipboard).
 * A fourth field, "menu", marks a row that opens a submenu: it ends in "›".
 *
 * With --grid it is Omarchy's emoji picker instead: a 400 by 500 card of
 * 44px cells. Each line is "<cell>\t<keywords>"; typing searches the
 * keywords, arrows move across and down, and the cell picked is printed.
 *
 * With --back it is one level of a nested menu (session/devos-dwm-menu):
 * Backspace or Left with nothing typed, a right click, or the "←" before the
 * search line exits 2, to go back up a level. Escape clears what's typed
 * first, and with nothing typed closes the menu, as Omarchy's does.
 *
 * Under dwl (WAYLAND_DISPLAY set) it is an overlay layer surface over the
 * whole output, the bar included, holding the keyboard (exclusive), drawn
 * exactly as the X window is. The level keys are dwl's own there.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/extensions/Xinerama.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>

#include "devos.h"
#include "config.h"

typedef struct {
	char *line;     /* as read */
	char *glyph;    /* or NULL */
	char *label;
	char *detail;   /* or NULL */
	char *flabel;   /* the label, case-folded, for searching */
	char *fdetail;  /* the subtext, case-folded, or "" */
	int submenu;    /* it opens a submenu */
	int score;
} Item;

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static XIC xic;
static cairo_surface_t *surface;
static int mx, my, mw, mh;          /* the monitor, and the window over it */

static DvTheme theme;

static Item *items;
static size_t nitems;
static size_t *matches;
static size_t nmatches;
static char text[1024];
static size_t textlen;
static const char *prompt = "";
static int width;
static int plain;
static int back;     /* a submenu: it can go back up a level */
static int grid;     /* Omarchy's emoji picker: cells, not rows */
static int backw;    /* the "←" and the gap after it */
static int sel;
static double scroll;

static int cardx, cardy, cardh, listh, maxlisth = -1;

/* Wayland: the connection, the surface over the output, a frame waiting for
 * a free buffer */
static DvWl *wl;
static DvWsurface *wsurf;
static int wdirty;
static int pointerarmed, pointerx0 = -1, pointery0 = -1;

/* ------------------------------------------------------------------ helpers */

static void *
ecalloc(size_t n, size_t size)
{
	void *p = calloc(n, size);

	if (!p) {
		perror("devos-menu");
		exit(1);
	}
	return p;
}



/* ------------------------------------------------------------------ options */

static size_t
utf8len(const char *s, size_t n)
{
	size_t i, c = 0;

	for (i = 0; i < n; i++)
		c += ((unsigned char)s[i] & 0xC0) != 0x80;
	return c;
}

/* An option is "<glyph>\t<label>[\t<subtext>]" when what's before its first
 * tab is a single character (or nothing); otherwise the whole line is the
 * label, tabs and all, and it's printed back as it came. */
static void
parseitem(Item *it, char *line)
{
	char *tab = strchr(line, '\t'), *tab2;

	it->line = line;
	it->label = line;
	if (grid) {
		/* "<cell>\t<keywords>": the cell is drawn and printed, the words
		 * only searched. */
		if (tab) {
			it->label = strndup(line, tab - line);
			it->detail = tab + 1;
		}
	} else if (!plain && tab && utf8len(line, tab - line) <= 1) {
		it->glyph = tab > line ? strndup(line, tab - line) : NULL;
		it->label = tab + 1;
		if ((tab2 = strchr(it->label, '\t'))) {
			it->label = strndup(it->label, tab2 - it->label);
			it->detail = tab2 + 1;
			if ((tab2 = strchr(it->detail, '\t'))) {
				it->submenu = !strcmp(tab2 + 1, "menu");
				it->detail = strndup(it->detail, tab2 - it->detail);
			}
			if (!*it->detail)
				it->detail = NULL;
		}
	}
	it->flabel = g_utf8_casefold(it->label, -1);
	it->fdetail = g_utf8_casefold(it->detail ? it->detail : "", -1);
}

/* What picking it prints: the label, and the subtext after a tab. */
static void
printitem(const Item *it)
{
	if (grid)
		puts(it->label);
	else if (it->label == it->line)
		puts(it->line);
	else if (it->detail)
		printf("%s\t%s\n", it->label, it->detail);
	else
		puts(it->label);
}

static void
readitems(void)
{
	char *line = NULL;
	size_t cap = 0, size = 0;
	ssize_t n;

	if (isatty(STDIN_FILENO))
		return;
	while ((n = getline(&line, &cap, stdin)) >= 0) {
		if (n > 0 && line[n - 1] == '\n')
			line[--n] = '\0';
		if (nitems == size) {
			size = size ? size * 2 : 64;
			if (!(items = realloc(items, size * sizeof *items))) {
				perror("devos-menu");
				exit(1);
			}
		}
		memset(&items[nitems], 0, sizeof *items);
		parseitem(&items[nitems++], strdup(line));
	}
	free(line);
	matches = ecalloc(nitems ? nitems : 1, sizeof *matches);
}

static int
wordprefix(const char *hay, const char *needle)
{
	const char *p = hay;
	size_t n = strlen(needle);

	for (; (p = strstr(p, needle)); p++)
		if (p == hay || p[-1] == ' ' || p[-1] == '-' || p[-1] == '_' || p[-1] == '/')
			return 1;
	return n == 0;
}

/* MenuModel.js's matching: every word typed must be in the label, or start a
 * word of the subtext, and the closest come first: the label itself, then a
 * label that starts with it, a word that starts with it, a label that holds
 * it, and its subtext last. */
static int
cmpmatch(const void *a, const void *b)
{
	const Item *x = &items[*(const size_t *)a], *y = &items[*(const size_t *)b];

	if (x->score != y->score)
		return x->score - y->score;
	return *(const size_t *)a < *(const size_t *)b ? -1 : 1;
}

static void
filter(void)
{
	char *query, *terms, *term, *save;
	size_t i;
	int ok;

	query = g_utf8_casefold(text, -1);
	g_strstrip(query);
	nmatches = 0;
	/* EmojiSearch.js: what's typed, whole, anywhere in the keywords; in
	 * the list's own order. */
	if (grid) {
		for (i = 0; i < nitems; i++)
			if (!*query || strstr(items[i].fdetail, query) || strstr(items[i].flabel, query))
				matches[nmatches++] = i;
		g_free(query);
		sel = 0;
		scroll = 0;
		return;
	}
	for (i = 0; i < nitems; i++) {
		Item *it = &items[i];

		terms = strdup(query);
		ok = 1;
		for (term = strtok_r(terms, " \t", &save); term; term = strtok_r(NULL, " \t", &save))
			if (!strstr(it->flabel, term) && !wordprefix(it->fdetail, term)) {
				ok = 0;
				break;
			}
		free(terms);
		if (!ok)
			continue;
		if (!*query || !strcmp(it->flabel, query))
			it->score = 0;
		else if (!strncmp(it->flabel, query, strlen(query)))
			it->score = 10;
		else if (wordprefix(it->flabel, query))
			it->score = 12;
		else if (strstr(it->flabel, query))
			it->score = 30;
		else
			it->score = 40;
		matches[nmatches++] = i;
	}
	g_free(query);
	if (*text)
		qsort(matches, nmatches, sizeof *matches, cmpmatch);
	sel = 0;
	scroll = 0;
}

/* ------------------------------------------------------------------- layout */

static int inset(void);

/* The grid's columns, as many cells as fit across. */
static int
columns(void)
{
	int n = (width - 2 * inset()) / cellsize;

	return n > 1 ? n : 1;
}

static int
heightof(size_t m)
{
	if (grid)
		return cellsize;
	return items[matches[m]].detail ? detailrowheight : rowheight;
}

/* Where row m starts in the list, and the list's whole height. */
static int
rowtop(size_t m)
{
	size_t i;
	int y = 0;

	if (grid)
		return (int)(m / columns()) * cellsize;
	for (i = 0; i < m; i++)
		y += heightof(i) + rowspacing;
	return y;
}

static int
contentheight(void)
{
	if (grid)
		return (int)((nmatches + columns() - 1) / columns()) * cellsize;
	return nmatches ? rowtop(nmatches - 1) + heightof(nmatches - 1) : 0;
}

/* Menu.qml's foldedListHeight: when the rows don't all fit, the card ends
 * mid-row, since a row cut short is what says there's more below. */
static int
foldedheight(int available)
{
	size_t full = 0;
	int total = contentheight(), p = (int)round(rowheight * peek);

	if (!nmatches)
		return rowheight;
	if (total <= available)
		return total;
	while (full < nmatches && rowtop(full) + heightof(full) <= available)
		full++;
	while (full > 1 && rowtop(full - 1) + heightof(full - 1) + rowspacing + p > available)
		full--;
	if (full < 1)
		return available > rowheight ? available : rowheight;
	return rowtop(full - 1) + heightof(full - 1) + rowspacing + p;
}

static int
inset(void)
{
	return border + padding;
}

/* The card opens centred; from then on its top stays where it is and it
 * grows and shrinks downward as the search narrows, as Omarchy's does, and
 * it grows no taller than it opened. */
static void
layout(void)
{
	int asking = !nitems, available, top = cardy ? cardy - my : gapsout;

	/* The emoji picker is a fixed card, 400 by 500. */
	if (grid) {
		cardh = gridheight < mh - 2 * gapsout ? gridheight : mh - 2 * gapsout;
		listh = cardh - 2 * inset() - headerheight - spacing;
		cardx = mx + (mw - width) / 2;
		cardy = my + (mh - cardh) / 2;
		return;
	}

	available = mh - top - gapsout - 2 * inset() - headerheight - spacing;
	if (available > (int)round(mh * maxlist))
		available = (int)round(mh * maxlist);
	if (maxlisth >= 0 && available > maxlisth)
		available = maxlisth;
	listh = asking ? 0 : foldedheight(available);
	cardh = 2 * inset() + headerheight + (asking ? 0 : spacing + listh);
	if (!cardy) {
		cardy = my + (mh - cardh) / 2 > my + gapsout ? my + (mh - cardh) / 2 : my + gapsout;
		maxlisth = listh;
	}
	cardx = mx + (mw - width) / 2;
}

static void
clampscroll(void)
{
	double most = contentheight() - listh;

	if (scroll > most)
		scroll = most;
	if (scroll < 0)
		scroll = 0;
}

/* Scrolls the row under the cursor into view. */
static void
showsel(void)
{
	int top, h;

	if (!nmatches)
		return;
	top = rowtop(sel);
	h = heightof(sel);
	if (top < scroll)
		scroll = top;
	else if (top + h > scroll + listh)
		scroll = top + h - listh;
	clampscroll();
}

/* ------------------------------------------------------------------ drawing */

static PangoLayout *
textlayout(cairo_t *cr, const char *s, int px, PangoWeight weight)
{
	PangoLayout *l = dv_text(cr, font, s, px, weight);

	pango_layout_set_single_paragraph_mode(l, TRUE);
	return l;
}


static void
drawheader(cairo_t *cr, double x, double y, double w)
{
	PangoLayout *l;
	char *placeholder;
	int tw, th;
	size_t n;

	/* Menu.qml's back button: "←" at 55%, then Style.spacing.sm. */
	if (back) {
		l = textlayout(cr, "←", textsize, PANGO_WEIGHT_NORMAL);
		pango_layout_get_pixel_size(l, &tw, &th);
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.55);
		cairo_move_to(cr, x, y + (headerheight - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		backw = tw + 4 + 3;    /* the cursor sits 3 before the text */
		x += backw;
		w -= backw;
	}

	if (textlen) {
		l = textlayout(cr, text, textsize, PANGO_WEIGHT_NORMAL);
		pango_layout_set_width(l, (int)((w - 3) * PANGO_SCALE));
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_START);
		pango_layout_get_pixel_size(l, &tw, &th);
		cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
	} else {
		/* The prompt, without the colon dmenu prompts end with, and "…". */
		n = strlen(prompt);
		while (n && (prompt[n - 1] == ':' || prompt[n - 1] == ' ' || prompt[n - 1] == '>'))
			n--;
		placeholder = g_strdup_printf("%.*s…", (int)n, n ? prompt : (nitems ? "Select" : "Type"));
		l = textlayout(cr, placeholder, textsize, PANGO_WEIGHT_NORMAL);
		g_free(placeholder);
		pango_layout_set_width(l, (int)((w - 3) * PANGO_SCALE));
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
		pango_layout_get_pixel_size(l, &tw, &th);
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], placeholderalpha);
	}
	cairo_move_to(cr, x, y + (headerheight - th) / 2.0);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);

	/* The cursor, after what's typed. */
	cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
	cairo_rectangle(cr, textlen ? x + tw + 1 : x - 3, y + (headerheight - th) / 2.0, 2, th);
	cairo_fill(cr);
}

static void
drawrow(cairo_t *cr, size_t m, double x, double y, double w)
{
	Item *it = &items[matches[m]];
	int h = heightof(m), lw, lh, dh = 0, tw, th;
	double *ink = (int)m == sel ? theme.accent : theme.fg, lx, ty;
	PangoLayout *l, *d = NULL;
	PangoRectangle r;

	if ((int)m == sel) {
		dv_roundrect(cr, x, y, w, h, radius);
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], selectedalpha);
		cairo_fill(cr);
	}

	lx = x + (it->glyph ? 8 + iconwidth + 6 : 18);
	lw = (int)(x + w - 8 - 14 - 6 - lx);
	l = textlayout(cr, it->label, textsize, PANGO_WEIGHT_MEDIUM);
	pango_layout_set_width(l, lw * PANGO_SCALE);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	pango_layout_get_pixel_size(l, &tw, &lh);
	if (it->detail) {
		d = textlayout(cr, it->detail, detailsize, PANGO_WEIGHT_NORMAL);
		pango_layout_set_width(d, lw * PANGO_SCALE);
		pango_layout_set_ellipsize(d, PANGO_ELLIPSIZE_END);
		pango_layout_get_pixel_size(d, &tw, &dh);
	}
	ty = y + (h - lh - (d ? 3 + dh : 0)) / 2.0;

	/* The glyph, its ink centred in its column, level with the label. */
	if (it->glyph) {
		PangoLayout *g = textlayout(cr, it->glyph, iconsize, PANGO_WEIGHT_NORMAL);

		pango_layout_get_pixel_extents(g, &r, NULL);
		pango_layout_get_pixel_size(g, &tw, &th);
		cairo_set_source_rgb(cr, ink[0], ink[1], ink[2]);
		cairo_move_to(cr, round(x + 8 + (iconwidth - r.width) / 2.0 - r.x), ty + (lh - th) / 2.0);
		pango_cairo_show_layout(cr, g);
		g_object_unref(g);
	}

	cairo_set_source_rgb(cr, ink[0], ink[1], ink[2]);
	cairo_move_to(cr, lx, ty);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);

	/* A submenu's "›" at the row's end, at 36%. */
	if (it->submenu) {
		PangoLayout *c = textlayout(cr, "›", textsize, PANGO_WEIGHT_NORMAL);

		pango_layout_get_pixel_size(c, &tw, &th);
		cairo_set_source_rgba(cr, ink[0], ink[1], ink[2], 0.36);
		cairo_move_to(cr, x + w - 8 - 14 + (14 - tw) / 2.0, ty + (lh - th) / 2.0);
		pango_cairo_show_layout(cr, c);
		g_object_unref(c);
	}
	if (d) {
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], detailalpha);
		cairo_move_to(cr, lx, ty + lh + 3);
		pango_cairo_show_layout(cr, d);
		g_object_unref(d);
	}
}

/* The list's edges fade into the card where there's more to scroll to. */
static void
drawfade(cairo_t *cr, double x, double y, double w, int top, double amount)
{
	double h = fadeheight < listh / 2 ? fadeheight : listh / 2;
	cairo_pattern_t *p;

	if (amount <= 0)
		return;
	if (amount > 1)
		amount = 1;
	p = cairo_pattern_create_linear(0, top ? y : y + listh, 0, top ? y + h : y + listh - h);
	cairo_pattern_add_color_stop_rgba(p, 0, theme.bg[0], theme.bg[1], theme.bg[2], amount);
	cairo_pattern_add_color_stop_rgba(p, 1, theme.bg[0], theme.bg[1], theme.bg[2], 0);
	cairo_rectangle(cr, x, top ? y : y + listh - h, w, h);
	cairo_set_source(cr, p);
	cairo_fill(cr);
	cairo_pattern_destroy(p);
}

/* The emoji picker's cells (Emojis.qml): each one large, the cursor's on a
 * tint; with nothing matching, a glyph and "No matches for ...". */
static void
drawgrid(cairo_t *cr, double x, double y, double w)
{
	int cols = columns(), tw, th;
	size_t m;
	double cx, cy;
	PangoLayout *l;
	char *msg;

	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, listh);
	cairo_clip(cr);
	for (m = 0; m < nmatches; m++) {
		cx = x + (int)(m % cols) * cellsize;
		cy = y + rowtop(m) - scroll;
		if (cy + cellsize < y)
			continue;
		if (cy > y + listh)
			break;
		if ((int)m == sel) {
			dv_roundrect(cr, cx, cy, cellsize, cellsize, radius);
			cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], selectedalpha);
			cairo_fill(cr);
		}
		l = textlayout(cr, items[matches[m]].label, cellglyphsize, PANGO_WEIGHT_NORMAL);
		pango_layout_get_pixel_size(l, &tw, &th);
		cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
		cairo_move_to(cr, cx + (cellsize - tw) / 2.0, cy + (cellsize - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
	cairo_restore(cr);
	if (nmatches || !nitems)
		return;

	l = textlayout(cr, "\U000f0209", 28, PANGO_WEIGHT_NORMAL);
	pango_layout_get_pixel_size(l, &tw, &th);
	cy = y + listh / 2.0 - (th + 8 + 18) / 2.0;
	cairo_set_source_rgba(cr, theme.accent[0], theme.accent[1], theme.accent[2], 0.8);
	cairo_move_to(cr, x + (w - tw) / 2, cy);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	msg = g_strdup_printf("No matches for \u201c%s\u201d", text);
	l = textlayout(cr, msg, 14, PANGO_WEIGHT_NORMAL);
	g_free(msg);
	pango_layout_set_width(l, (int)w * PANGO_SCALE);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
	cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.7);
	cairo_move_to(cr, x, cy + th + 8);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

static void
draw(void)
{
	cairo_t *cr;

	if (wl && !(surface = dv_wbuffer(wsurf))) {
		wdirty = 1; /* drawn when the compositor lets one go */
		return;
	}
	wdirty = 0;
	cr = cairo_create(surface);
	double x = cardx - mx, y = cardy - my, cx = x + inset(), cw = width - 2 * inset();
	double ly = y + inset() + headerheight + spacing, top, more;
	size_t m;

	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, theme.bg[0], theme.bg[1], theme.bg[2], scrimalpha);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	dv_roundrect(cr, x, y, width, cardh, radius);
	cairo_set_source_rgb(cr, theme.bg[0], theme.bg[1], theme.bg[2]);
	cairo_fill(cr);
	dv_roundrect(cr, x + border / 2.0, y + border / 2.0, width - border, cardh - border, radius - border / 2.0);
	cairo_set_line_width(cr, border);
	cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
	cairo_stroke(cr);

	drawheader(cr, cx, y + inset(), cw);

	if (grid) {
		drawgrid(cr, cx, ly, cw);
	} else if (nitems) {
		cairo_save(cr);
		cairo_rectangle(cr, cx, ly, cw, listh);
		cairo_clip(cr);
		for (m = 0, top = 0; m < nmatches; m++) {
			double h = heightof(m);

			if (top + h > scroll && top < scroll + listh)
				drawrow(cr, m, cx, ly + top - scroll, cw);
			if (top > scroll + listh)
				break;
			top += h + rowspacing;
		}
		more = contentheight() - listh - scroll;
		drawfade(cr, cx, ly, cw, 1, scroll / fadeheight);
		drawfade(cr, cx, ly, cw, 0, more / fadeheight);
		cairo_restore(cr);
	}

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

/* ------------------------------------------------------------------- events */

/* The window or surface gone, and the keyboard let go, before answering. */
static void
closewin(void)
{
	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
		dv_wclose(wl);
		return;
	}
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XDestroyWindow(dpy, win);
	XCloseDisplay(dpy);
}

static void
finish(int typed)
{
	closewin();
	if (!typed && nmatches)
		printitem(&items[matches[sel]]);
	else if (textlen)
		puts(text);
	else
		exit(1);
	fflush(stdout);
	exit(0);
}

/* Closes without a pick: 1 to cancel, 2 to go back up a level. */
static void
cancel(int code)
{
	closewin();
	exit(code);
}

static void
textchanged(void)
{
	filter();
	layout();
	if (!wl)
		XFlush(dpy);
}

static void
move(int by)
{
	if (!nmatches)
		return;
	sel += by;
	if (sel < 0)
		sel = 0;
	if (sel >= (int)nmatches)
		sel = nmatches - 1;
	showsel();
}

static void
deleteword(void)
{
	while (textlen && text[textlen - 1] == ' ')
		textlen--;
	while (textlen && text[textlen - 1] != ' ')
		textlen--;
	text[textlen] = '\0';
}

/* A key, with its text (n bytes in buf) and the modifiers as X's mask. */
static void
keyact(KeySym ks, const char *buf, int n, unsigned int state)
{
	int page = listh / rowheight > 1 ? listh / rowheight - 1 : 1;

	if (grid)
		page = (listh / cellsize > 1 ? listh / cellsize : 1) * columns();

	if (state & ControlMask) {
		switch (ks) {
		case XK_n: case XK_j: move(1); break;
		case XK_p: case XK_k: move(-1); break;
		case XK_u: textlen = 0; text[0] = '\0'; textchanged(); break;
		case XK_w: case XK_BackSpace: deleteword(); textchanged(); break;
		case XK_bracketleft: case XK_c: cancel(1); break;
		case XK_Return: case XK_KP_Enter: finish(0); break;
		}
		draw();
		return;
	}
	switch (ks) {
	case XK_Escape:
		if (!textlen)
			cancel(1);
		textlen = 0;
		text[0] = '\0';
		textchanged();
		break;
	case XK_Left:
	case XK_KP_Left:
		if (grid && nmatches) {
			sel = (sel - 1 + (int)nmatches) % (int)nmatches;
			showsel();
		} else if (back && !textlen) {
			cancel(2);
		}
		break;
	case XK_Right:
	case XK_KP_Right:
		if (grid && nmatches) {
			sel = (sel + 1) % (int)nmatches;
			showsel();
		}
		break;
	case XK_Return:
	case XK_KP_Enter:
		finish(state & ShiftMask);
		break;
	case XK_Down: case XK_KP_Down: move(grid ? columns() : 1); break;
	case XK_Up: case XK_KP_Up: move(grid ? -columns() : -1); break;
	case XK_Next: case XK_KP_Next: move(page); break;
	case XK_Prior: case XK_KP_Prior: move(-page); break;
	case XK_Home: case XK_KP_Home: move(-sel); break;
	case XK_End: case XK_KP_End: move(nmatches); break;
	case XK_ISO_Left_Tab: move(-1); break;
	case XK_Tab:
		if (nmatches && !grid) {
			snprintf(text, sizeof text, "%s", items[matches[sel]].label);
			textlen = strlen(text);
			textchanged();
		}
		break;
	case XK_BackSpace:
		if (back && !textlen)
			cancel(2);
		while (textlen > 0)
			if (((unsigned char)text[--textlen] & 0xC0) != 0x80)
				break;
		text[textlen] = '\0';
		textchanged();
		break;
	default:
		if (n > 0 && !iscntrl((unsigned char)buf[0]) && textlen + n < sizeof text - 1) {
			memcpy(text + textlen, buf, n);
			textlen += n;
			text[textlen] = '\0';
			textchanged();
		}
	}
	draw();
}

static void
keypress(XKeyEvent *e)
{
	char buf[64];
	KeySym ks = NoSymbol;
	Status status;
	int n;

	if (dv_xlevelkey(e))
		return;
	if (xic)
		n = Xutf8LookupString(xic, e, buf, sizeof buf - 1, &ks, &status);
	else
		n = XLookupString(e, buf, sizeof buf - 1, &ks, NULL);
	if (n < 0)
		n = 0;
	buf[n] = '\0';
	keyact(ks, buf, n, e->state);
}

/* The row under (x, y), in the window, or -1. */
static int
rowat(int x, int y)
{
	double cx = cardx - mx + inset(), ly = cardy - my + inset() + headerheight + spacing, top = 0;
	size_t m;

	if (x < cx || x >= cx + width - 2 * inset() || y < ly || y >= ly + listh)
		return -1;
	y = y - ly + scroll;
	if (grid) {
		int col = (int)(x - cx) / cellsize;
		size_t i = (size_t)(y / cellsize) * columns() + col;

		return col < columns() && i < nmatches ? (int)i : -1;
	}
	for (m = 0; m < nmatches; m++) {
		if (y >= top && y < top + heightof(m))
			return m;
		top += heightof(m) + rowspacing;
	}
	return -1;
}

static int
incard(int x, int y)
{
	return x >= cardx - mx && x < cardx - mx + width && y >= cardy - my && y < cardy - my + cardh;
}

static void
press(int x, int y, unsigned int button)
{
	int r;

	switch (button) {
	case Button1:
		if (!incard(x, y))
			cancel(1);
		/* The "←" before the search line. */
		if (back && x < cardx - mx + inset() + backw &&
		    y >= cardy - my + inset() && y < cardy - my + inset() + headerheight)
			cancel(2);
		if ((r = rowat(x, y)) >= 0) {
			sel = r;
			finish(0);
		}
		break;
	case Button3:
		if (back && incard(x, y))
			cancel(2);
		break;
	case Button4:
	case Button5:
		scroll += (button == Button4 ? -3 : 3) * (grid ? cellsize : rowheight);
		clampscroll();
		draw();
		break;
	}
}

/* The pointer picks a row once it moves, not because the card opened under
 * it (Menu.qml's disarmPointer). */
static void
motion(int x, int y)
{
	int r;

	if (!pointerarmed) {
		if (pointerx0 < 0) {
			pointerx0 = x;
			pointery0 = y;
			return;
		}
		if (abs(x - pointerx0) + abs(y - pointery0) < 4)
			return;
		pointerarmed = 1;
	}
	if ((r = rowat(x, y)) >= 0 && r != sel) {
		sel = r;
		draw();
	}
}

/* --------------------------------------------------------------------- main */


/* The key that opened the menu may hold the keyboard a moment longer. */
static int
grab(void)
{
	return dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, None) & DV_GRABKEYBOARD;
}

/* ------------------------------------------------------------------ Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	(void)s;
	(void)data;
	if (!w || !h)
		cancel(1); /* its output went away */
	if (w != mw || h != mh) {
		mw = w;
		mh = h;
		if (width > mw - 2 * gapsout)
			width = mw - 2 * gapsout;
		maxlisth = -1; /* laid out again for this size */
		cardy = 0;
		layout();
	}
	wdirty = 1;
}

static void
winput(const DvWinput *e, void *data)
{
	(void)data;
	switch (e->type) {
	case DV_WKEY:
		keyact(e->sym, e->text, strlen(e->text), e->mods);
		break;
	case DV_WPRESS:
		press((int)e->x, (int)e->y, e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion((int)e->x, (int)e->y);
		break;
	}
}

static int
wmain(void)
{
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	filter();
	dv_winput(wl, winput, NULL);
	wsurf = dv_wlayer(wl, DV_WOVERLAY, DV_WANCHORTOP | DV_WANCHORBOTTOM | DV_WANCHORLEFT | DV_WANCHORRIGHT,
		0, 0, "devos-menu", wconfigure, NULL);
	dv_wexclusive(wsurf, -1);
	dv_wkeyboard(wsurf, DV_WKEYEXCLUSIVE);
	dv_wcommit(wsurf);
	for (;;) {
		if (wdirty && dv_wconfigured(wsurf))
			draw();
		if (dv_wpoll(wl, NULL, 0, -1) < 0)
			return 1;
	}
}

static int
usage(void)
{
	fputs("usage: devos-menu [-p prompt] [--width px] [--plain] [--back] [--grid] [dmenu options] < options\n", stderr);
	return 1;
}

int
main(int argc, char *argv[])
{
	XEvent ev;
	XIM xim;
	int i;

	setlocale(LC_CTYPE, "");
	width = cardwidth;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-p") && i + 1 < argc)
			prompt = argv[++i];
		else if (!strcmp(argv[i], "--width") && i + 1 < argc)
			width = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--plain"))
			plain = 1;
		else if (!strcmp(argv[i], "--back"))
			back = 1;
		else if (!strcmp(argv[i], "--grid"))
			grid = 1, width = gridwidth;
		else if (!strcmp(argv[i], "-v")) {
			puts("devos-menu");
			return 0;
		}
		/* dmenu's options that don't apply here, so it can stand in. */
		else if (!strcmp(argv[i], "-b") || !strcmp(argv[i], "-f") || !strcmp(argv[i], "-i"))
			;
		else if ((!strcmp(argv[i], "-l") || !strcmp(argv[i], "-m") || !strcmp(argv[i], "-w") ||
		          !strcmp(argv[i], "-fn") || !strcmp(argv[i], "-nb") || !strcmp(argv[i], "-nf") ||
		          !strcmp(argv[i], "-sb") || !strcmp(argv[i], "-sf")) && i + 1 < argc)
			i++;
		else
			return usage();
	}

	readitems();
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("devos-menu: can't open the Wayland display\n", stderr);
			return 1;
		}
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-menu: can't open the display\n", stderr);
		return 1;
	}
	XSetLocaleModifiers("");
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	dv_xmonitor(dpy, screen, &mx, &my, &mw, &mh);
	if (width > mw - 2 * gapsout)
		width = mw - 2 * gapsout;
	filter();
	layout();

	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, mx, my, mw, mh, "devos-menu", "DIALOG");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	if ((xim = XOpenIM(dpy, NULL, NULL, NULL)))
		xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
		                XNClientWindow, win, XNFocusWindow, win, NULL);
	if (xic)
		XSetICFocus(xic);
	surface = cairo_xlib_surface_create(dpy, win, vis.visual, mw, mh);

	XMapRaised(dpy, win);
	if (!grab()) {
		fputs("devos-menu: couldn't take the keyboard\n", stderr);
		return 1;
	}
	draw();

	for (;;) {
		XNextEvent(dpy, &ev);
		if (XFilterEvent(&ev, None))
			continue;
		switch (ev.type) {
		case Expose:
			if (!ev.xexpose.count)
				draw();
			break;
		case KeyPress:
			keypress(&ev.xkey);
			break;
		case ButtonPress:
			press(ev.xbutton.x, ev.xbutton.y, ev.xbutton.button);
			break;
		case MotionNotify:
			motion(ev.xmotion.x, ev.xmotion.y);
			break;
		}
	}
}
