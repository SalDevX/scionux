/* sxn-bluetooth: the Bluetooth panel,
 * dropping from the bar under its button.
 *
 *   sxn-bluetooth [--demo] [x]
 *
 * x is where along the bar to open (sxn-bar passes SXN_BAR_X); without
 * either, under the pointer. --demo shows invented devices (demo.c,
 * SXN_BTDEMO picks a start) and touches nothing real. Escape or a click
 * outside closes it.
 *
 * The hero (Bluetooth's state, a rotating phrase, the power switch), the
 * devices connected, then a list of the paired ones and, while it scans, the
 * ones in reach (same-named ones folded into a group). A click connects,
 * pairs or disconnects; Forget shows on a paired row under the pointer or
 * the cursor. Keys: j/k between rows, l onto Forget and h off
 * it, Enter acts, Delete or x forgets, b turns Bluetooth on or off. */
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
#include <strings.h>

#include "scionux.h"
#include "bt.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

/* the glyphs */
#define GL_ON        "\U000f00af"
#define GL_OFF       "\U000f00b2"
#define GL_CONNECTED "\U000f00b1"
#define GL_FORGET    "\U000f0159"

Bt bt;
static const Backend *backend;

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, anchor;
static double ox, oy, cw;
static double px = -1, py = -1;
static guint redrawid;

/* Wayland: a surface over the output, the card drawn in its rectangle at
 * winx, winy, so that a click outside it is seen and closes it */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset;

/* the rows: connected, paired, then the ones found */
enum { S_HEADER, S_CONNECTED, S_KNOWN, S_DISCOVERED };
typedef struct {
	int dev;                 /* index into bt.devs, -1 for a group */
	char key[160], label[140];
	int section, count, expanded, showaddress;
} Row;
static Row rows[3 * MAXBT];
static int nrows;
static char expanded[MAXBT][140];     /* the groups opened */
static int nexpanded;

/* actions under way and their errors, by address */
typedef struct {
	char address[18], action[16], error[96];
	gint64 since;
} Pending;
static Pending pending[MAXBT];
static int npending;

/* the cursor: a section, a row in it (its key followed through changes),
 * and whether it's on the row's Forget */
static int cursoron, section = S_HEADER, selected;
static char selkey[160];
static int actionfocus;

/* what can be pointed at */
enum { H_SWITCH, H_ROW, H_FORGET, H_LIST };
typedef struct {
	DvRect r;
	int kind, row;
	const char *tip;
} Hit;
static Hit hits[3 * MAXBT + 8];
static int nhits;
static DvRect listbox;
static double listscroll, listfull;
static DvRect cursorbox;

static int phrase;
static double metaalpha = 1;
static struct timespec fadefrom;
static guint fadeid;
static gint64 lastdiscover;
static int tiphit = -1;
static guint tipid;

/* ------------------------------------------------------------------ model */

static int
isaddress(const char *s)
{
	int i;

	if (strlen(s) != 17)
		return 0;
	for (i = 0; i < 17; i++)
		if (i % 3 == 2 ? (s[i] != ':' && s[i] != '-') : !g_ascii_isxdigit(s[i]))
			return 0;
	return 1;
}

static int
isuuid(const char *s)
{
	size_t n = strlen(s), i;

	if (n == 36) {
		for (i = 0; i < n; i++)
			if ((i == 8 || i == 13 || i == 18 || i == 23) ? s[i] != '-' : !g_ascii_isxdigit(s[i]))
				return 0;
		return 1;
	}
	if (n == 32) {
		for (i = 0; i < n; i++)
			if (!g_ascii_isxdigit(s[i]))
				return 0;
		return 1;
	}
	return 0;
}

static int
humanname(const BtDev *d)
{
	return *d->name && !isaddress(d->name) && !isuuid(d->name);
}

static Pending *
pendingfor(const char *address)
{
	int i;

	for (i = 0; i < npending; i++)
		if (!strcasecmp(pending[i].address, address))
			return &pending[i];
	return NULL;
}

static const char *
actionof(const char *address)
{
	Pending *p = pendingfor(address);

	return p && *p->action ? p->action : "";
}

static void
setpending(const char *address, const char *action, const char *error)
{
	Pending *p = pendingfor(address);

	if (!p && npending < MAXBT)
		p = &pending[npending++];
	if (!p)
		return;
	snprintf(p->address, sizeof p->address, "%s", address);
	snprintf(p->action, sizeof p->action, "%s", action ? action : "");
	snprintf(p->error, sizeof p->error, "%s", error ? error : "");
	p->since = g_get_monotonic_time();
}

static int
bylabel(const void *a, const void *b)
{
	const Row *x = a, *y = b;
	int c = g_utf8_collate(x->label, y->label);

	return c ? c : strcasecmp(x->key, y->key);
}

static int
isexpanded(const char *label)
{
	int i;

	for (i = 0; i < nexpanded; i++)
		if (!strcmp(expanded[i], label))
			return 1;
	return 0;
}

static void
buildrows(void)
{
	Row conn[MAXBT], known[MAXBT], found[MAXBT];
	int nc = 0, nk = 0, nf = 0, i, j, k;

	for (i = 0; i < bt.ndevs; i++) {
		BtDev *d = &bt.devs[i];
		Row r = { .dev = i };

		if (!humanname(d))
			continue;
		g_strlcpy(r.label, d->name, sizeof r.label);
		snprintf(r.key, sizeof r.key, "%s", d->address);
		for (k = 0; r.key[k]; k++)
			r.key[k] = g_ascii_tolower(r.key[k]);
		if (d->connected)
			r.section = S_CONNECTED, conn[nc++] = r;
		else if (d->paired)
			r.section = S_KNOWN, known[nk++] = r;
		else if (bt.discovering)
			r.section = S_DISCOVERED, found[nf++] = r;
	}
	qsort(conn, nc, sizeof *conn, bylabel);
	qsort(known, nk, sizeof *known, bylabel);
	qsort(found, nf, sizeof *found, bylabel);
	nrows = 0;
	for (i = 0; i < nc; i++)
		rows[nrows++] = conn[i];
	for (i = 0; i < nk; i++)
		rows[nrows++] = known[i];
	/* the ones in reach: a name seen more than once is a group, opened by
	 * a click or while the cursor is on one of its members */
	for (i = 0; i < nf; i = j) {
		int open, sel = 0;

		for (j = i; j < nf && !strcmp(found[j].label, found[i].label); j++)
			if (section == S_DISCOVERED && !strcmp(found[j].key, selkey))
				sel = 1;
		if (j - i == 1 && !isexpanded(found[i].label)) {
			rows[nrows++] = found[i];
			continue;
		}
		open = isexpanded(found[i].label) || sel;
		rows[nrows] = (Row){ .dev = -1, .section = S_DISCOVERED, .count = j - i, .expanded = open };
		snprintf(rows[nrows].label, sizeof rows[nrows].label, "%s", found[i].label);
		snprintf(rows[nrows].key, sizeof rows[nrows].key, "group:%s", found[i].label);
		nrows++;
		if (open)
			for (k = i; k < j; k++) {
				rows[nrows] = found[k];
				rows[nrows++].showaddress = 1;
			}
	}
}

static int
sectionstart(int s)
{
	int i;

	for (i = 0; i < nrows; i++)
		if (rows[i].section == s)
			return i;
	return nrows;
}

static int
sectioncount(int s)
{
	int i, n = 0;

	for (i = 0; i < nrows; i++)
		n += rows[i].section == s;
	return n;
}

static Row *
rowat(int s, int i)
{
	int start = sectionstart(s);

	return i >= 0 && i < sectioncount(s) ? &rows[start + i] : NULL;
}

static void
selectcursor(int s, int i, int action)
{
	Row *r = rowat(s, i);

	section = s, selected = i;
	snprintf(selkey, sizeof selkey, "%s", r ? r->key : "");
	actionfocus = action;
}

/* The cursor follows its device through
 * a change; if it's gone, the nearest row in its section stays. */
static int
reselect(void)
{
	int i, s;

	if (section == S_HEADER)
		return 1;
	for (i = 0; i < nrows; i++)
		if (*selkey && !strcmp(rows[i].key, selkey)) {
			s = rows[i].section;
			selectcursor(s, i - sectionstart(s), s != S_DISCOVERED && actionfocus);
			return 1;
		}
	if (sectioncount(section))
		selectcursor(section, MIN(selected, sectioncount(section) - 1), 0);
	else
		selectcursor(nrows ? rows[0].section : S_HEADER, 0, 0);
	return 0;
}

static const char *
heroglyph(void)
{
	int i;

	if (!bt.adapter || !bt.powered)
		return GL_OFF;
	for (i = 0; i < nrows; i++)
		if (rows[i].section == S_CONNECTED)
			return GL_CONNECTED;
	return GL_ON;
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
addhit(DvRect r, int kind, int row, const char *tip)
{
	if (nhits < (int)LENGTH(hits))
		hits[nhits++] = (Hit){ r, kind, row, tip };
}

static double
hero(cairo_t *cr, double y, int draw)
{
	double sw = 0, sh = 0, h;
	const char *meta = !bt.adapter ? "No adapter" : !bt.powered ? "Turned Off" : phrases[phrase % LENGTH(phrases)];

	if (bt.adapter)
		dv_switchsize(22, 6, &sw, &sh);
	h = dv_hero(cr, &theme, font, ox, y, cw, heroglyph(), theme.fg, bt.powered ? 1 : 0.5, "Bluetooth", meta, NULL,
	            bt.powered ? metaalpha : 1, sw, sh, draw);
	if (draw && bt.adapter) {
		DvRect r = { ox + cw - sw, y + (h - sh) / 2, sw, sh };
		int hot = cursoron && section == S_HEADER;

		dv_switch(cr, &theme, r.x, r.y, 22, 6, bt.powered, hot ? DV_HOT : 0);
		addhit(r, H_SWITCH, -1, bt.powered ? "Turn Bluetooth off" : "Turn Bluetooth on");
		if (hot)
			cursorbox = r;
	}
	return h;
}

static void
status(const Row *r, char *out, size_t size, int *lit, int *urgent)
{
	const BtDev *d = r->dev >= 0 ? &bt.devs[r->dev] : NULL;
	const char *action = d ? actionof(d->address) : "";
	Pending *p = d ? pendingfor(d->address) : NULL;

	*out = '\0';
	*urgent = 0;
	*lit = d && (d->connected || *action);
	if (!d)
		return;
	if (p && *p->error) {
		snprintf(out, size, "%s", p->error);
		*urgent = 1;
	} else if (*d->passkey && strcmp(action, "")) {
		snprintf(out, size, "%s", d->passkey);
	} else if (r->showaddress && !*action) {
		snprintf(out, size, "%s", d->address);
	} else if (!strcmp(action, "forgetting")) {
		snprintf(out, size, "Forgetting…");
	} else if (!strcmp(action, "disconnecting")) {
		snprintf(out, size, "Disconnecting…");
	} else if (d->connected) {
		if (d->battery >= 0)
			snprintf(out, size, "%d%%", d->battery);
		else if (r->section != S_CONNECTED)
			snprintf(out, size, "Connected");
	} else if (!strcmp(action, "connecting")) {
		snprintf(out, size, "Connecting…");
	}
}

static double
rowheight(cairo_t *cr, const Row *r)
{
	char st[128];
	int lit, urgent;
	double info;

	status(r, st, sizeof st, &lit, &urgent);
	info = dv_textheight(cr, font, DV_BODY) + (*st ? 1 + dv_textheight(cr, font, DV_CAPTION) : 0);
	return fmax(fmax(dv_textheight(cr, font, DV_HEADING), info), dv_iconbuttonsize(DV_TITLE)) + DV_ROWPADX;
}

static int
rowselected(int ri)
{
	return cursoron && *selkey && !strcmp(rows[ri].key, selkey);
}

/* DeviceRow: its glyph, its name over its state, Forget on a paired one
 * under the pointer or the cursor. */
static void
drawrow(cairo_t *cr, int ri, double y, double h)
{
	Row *r = &rows[ri];
	const BtDev *d = r->dev >= 0 ? &bt.devs[r->dev] : NULL;
	DvRect box = { ox, y, cw, h };
	char st[128], name[160];
	int lit, urgent, sel = rowselected(ri), forgetable = d && r->section != S_DISCOVERED;
	int hovered = dv_in(box, px, py) && (dv_in(listbox, px, py) || r->section == S_CONNECTED);
	double ih = dv_textheight(cr, font, DV_HEADING), bh = dv_textheight(cr, font, DV_BODY);
	double chh = dv_textheight(cr, font, DV_CAPTION), info, x = ox + 10, right = ox + cw - 10, fb;
	const char *glyph = !d ? (r->expanded ? "⌄" : "›") : d->connected ? GL_CONNECTED : GL_ON;

	status(r, st, sizeof st, &lit, &urgent);
	dv_surface(cr, box, theme.fg, (sel && !actionfocus ? DV_HOT : 0) | (d && d->connected ? DV_CHOSEN : 0));
	addhit(box, H_ROW, ri, !d ? NULL : d->connected ? "Disconnect" : r->section == S_DISCOVERED ? "Pair" : "Connect");

	if (lit)
		dv_rgba(cr, theme.fg, 1);
	else
		dv_darker(cr, theme.fg, 1.5, 1);
	x += dv_label(cr, font, glyph, DV_HEADING, PANGO_WEIGHT_NORMAL, x, y + (h - ih) / 2, 0, DV_LEFT) + 10;

	fb = dv_iconbuttonsize(DV_TITLE);
	if (forgetable && (hovered || sel)) {
		DvRect f = { right - fb, y + (h - fb) / 2, fb, fb };

		dv_iconbutton(cr, &theme, font, f, GL_FORGET, DV_TITLE, (sel && actionfocus) || dv_in(f, px, py) ? DV_HOT : 0);
		addhit(f, H_FORGET, ri, "Forget");
		right -= fb + 8;
	}
	if (!d)
		snprintf(name, sizeof name, "%s (%d)", r->label, r->count);
	else
		snprintf(name, sizeof name, "%s", r->label);
	info = bh + (*st ? 1 + chh : 0);
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, name, DV_BODY, PANGO_WEIGHT_NORMAL, x, y + (h - info) / 2, right - x, DV_LEFT);
	if (*st) {
		if (urgent)
			dv_rgba(cr, theme.urgent, 1);
		else if (lit)
			dv_rgba(cr, theme.fg, 1);
		else
			dv_darker(cr, theme.fg, 1.5, 1);
		dv_label(cr, font, st, DV_CAPTION, PANGO_WEIGHT_NORMAL, x, y + (h - info) / 2 + bh + 1, right - x, DV_LEFT);
	}
	if (sel)
		cursorbox = box;
}

static double
connectedsection(cairo_t *cr, double y, int draw)
{
	double y0 = y, h;
	int i;

	if (draw)
		dv_header(cr, &theme, font, "CONNECTED", ox, y);
	y += dv_header(cr, &theme, font, NULL, 0, 0) + 6;
	for (i = 0; i < nrows; i++) {
		if (rows[i].section != S_CONNECTED)
			continue;
		y += 4;
		h = rowheight(cr, &rows[i]);
		if (draw)
			drawrow(cr, i, y, h);
		y += h;
	}
	return y - y0;
}

/* The paired and the available, under their headers, 400px and then
 * scrolling. */
static double
list(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), full = 0, ry, h, view;
	int i, prev = -1, first = 1;

	for (i = 0; i < nrows; i++) {
		if (rows[i].section == S_CONNECTED)
			continue;
		if (!first)
			full += 4;
		/* a section break: 6 more, a separator, then the header, 10 apart */
		if (rows[i].section != prev)
			full += (first ? 0 : 6 + 1 + 10) + headh + 10;
		first = 0;
		prev = rows[i].section;
		full += rowheight(cr, &rows[i]);
	}
	listfull = full;
	view = fmin(full, listmax);
	if (!draw)
		return view;
	listscroll = fmax(0, fmin(listscroll, full - view));
	listbox = (DvRect){ ox, y, cw, view };
	addhit(listbox, H_LIST, -1, NULL);
	cairo_save(cr);
	cairo_rectangle(cr, 0, y, width, view);
	cairo_clip(cr);
	ry = y - listscroll;
	prev = -1;
	first = 1;
	for (i = 0; i < nrows; i++) {
		if (rows[i].section == S_CONNECTED)
			continue;
		if (!first)
			ry += 4;
		if (rows[i].section != prev) {
			if (!first) {
				ry += 6;
				dv_separator(cr, &theme, ox, ry, cw);
				ry += 1 + 10;
			}
			dv_header(cr, &theme, font, rows[i].section == S_KNOWN ? "PAIRED" : "AVAILABLE", ox, ry);
			ry += headh + 10;
		}
		first = 0;
		prev = rows[i].section;
		h = rowheight(cr, &rows[i]);
		drawrow(cr, i, ry, h);
		ry += h;
	}
	cairo_restore(cr);
	return view;
}

static double
empty(cairo_t *cr, double y, int draw)
{
	const char *t = !bt.adapter ? "No Bluetooth adapter" : !bt.powered ? "Turn Bluetooth on to scan"
	                                                                   : "Scanning for devices…";

	if (draw) {
		dv_darker(cr, theme.fg, 1.5, 1);
		dv_label(cr, font, t, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, cw, DV_LEFT);
	}
	return dv_textheight(cr, font, DV_BODYSMALL);
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy, h;
	int first = 1, nc = sectioncount(S_CONNECTED), nl = nrows - nc;

#define NEXT(x) do { if (!first) y += 14; first = 0; h = (x); y += h; } while (0)
	if (draw) {
		nhits = 0;
		listbox = cursorbox = (DvRect){ 0 };
	}
	NEXT(hero(cr, y, draw));
	NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
	if (nc)
		NEXT(connectedsection(cr, y, draw));
	if (nc && nl)
		NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
	if (nl)
		NEXT(list(cr, y, draw));
	if (!nc && !nl)
		NEXT(empty(cr, y, draw));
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
	if (h->kind == H_ROW && actionfocus)
		return;
	y = h->r.y + h->r.h + 4;
	if (y + 28 > winh - 4)
		y = h->r.y - 4 - (dv_textheight(cr, font, DV_BODYSMALL) + 2 * DV_PADY + 2);
	dv_tooltip(cr, &theme, font, h->tip, h->kind == H_ROW ? px : h->r.x + h->r.w / 2, y, 4, width - 4);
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
		layout(cr, 1);
		tooltip(cr);

		/* the cursor's row out of the list's view: scroll to it, draw again */
		if (pass == 0 && cursoron && listbox.h > 0 && cursorbox.h > 0 && section != S_CONNECTED &&
		    section != S_HEADER && (cursorbox.y < listbox.y || cursorbox.y + cursorbox.h > listbox.y + listbox.h)) {
			listscroll += cursorbox.y < listbox.y ? cursorbox.y - listbox.y
			                                      : cursorbox.y + cursorbox.h - listbox.y - listbox.h;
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
connectrow(const Row *r)
{
	BtDev *d = r->dev >= 0 ? &bt.devs[r->dev] : NULL;

	if (!d || d->connected || *actionof(d->address))
		return;
	setpending(d->address, "connecting", NULL);
	backend->connect(d->address);
}

static void
disconnectrow(const Row *r)
{
	BtDev *d = r->dev >= 0 ? &bt.devs[r->dev] : NULL;

	if (!d || !d->connected)
		return;
	setpending(d->address, "disconnecting", NULL);
	backend->disconnect(d->address);
}

static void
forgetrow(const Row *r)
{
	BtDev *d = r->dev >= 0 ? &bt.devs[r->dev] : NULL;

	if (!d || r->section == S_DISCOVERED)
		return;
	setpending(d->address, "forgetting", NULL);
	backend->forget(d->address);
}

static void
togglegroup(const Row *r)
{
	int i;

	for (i = 0; i < nexpanded; i++)
		if (!strcmp(expanded[i], r->label)) {
			memmove(expanded[i], expanded[i + 1], (nexpanded - i - 1) * sizeof expanded[0]);
			nexpanded--;
			return;
		}
	if (nexpanded < MAXBT)
		snprintf(expanded[nexpanded++], sizeof expanded[0], "%s", r->label);
}

static void
togglepower(void)
{
	if (bt.adapter)
		backend->setpower(!bt.powered);
}

static void
rebuild(void)
{
	buildrows();
	reselect();
	buildrows();
}

static void
activate(void)
{
	Row *r;

	if (!reselect())
		return;
	if (section == S_HEADER) {
		togglepower();
		return;
	}
	if (!(r = rowat(section, selected)))
		return;
	if (actionfocus) {
		forgetrow(r);
	} else if (r->dev < 0) {
		togglegroup(r);
		rebuild();
	} else if (bt.devs[r->dev].connected) {
		disconnectrow(r);
	} else {
		connectrow(r);
	}
}

/* Moving the cursor: within a section, then into the next one */
static void
move(int delta)
{
	int order[4] = { S_HEADER }, n = 1, si = 0, i, index;

	reselect();
	for (i = S_CONNECTED; i <= S_DISCOVERED; i++)
		if (sectioncount(i))
			order[n++] = i;
	for (i = 0; i < n; i++)
		if (order[i] == section)
			si = i;
	index = selected + delta;
	if (section != S_HEADER && index >= 0 && index < sectioncount(section)) {
		selectcursor(section, index, 0);
		return;
	}
	if (si + delta >= 0 && si + delta < n) {
		int next = order[si + delta];

		selectcursor(next, delta < 0 ? MAX(0, sectioncount(next) - 1) : 0, 0);
	}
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

/* Pending actions: an action whose end shows in the state
 * is done; one that hasn't in 20 s is forgotten */
static void
syncpending(void)
{
	int i, j;
	gint64 now = g_get_monotonic_time();

	for (i = npending - 1; i >= 0; i--) {
		BtDev *d = NULL;
		int done;

		for (j = 0; j < bt.ndevs; j++)
			if (!strcasecmp(bt.devs[j].address, pending[i].address))
				d = &bt.devs[j];
		done = (!strcmp(pending[i].action, "connecting") && d && d->connected) ||
		       (!strcmp(pending[i].action, "disconnecting") && d && !d->connected) ||
		       (!strcmp(pending[i].action, "forgetting") && (!d || !d->paired)) ||
		       (!*pending[i].action && !*pending[i].error) || now - pending[i].since > pendingms * 1000LL;
		if (done)
			pending[i] = pending[--npending];
	}
}

void
btchanged(void)
{
	syncpending();
	rebuild();
	/* scan while open, asking again each second it isn't */
	if (bt.powered && !bt.discovering && g_get_monotonic_time() - lastdiscover > 1000000) {
		lastdiscover = g_get_monotonic_time();
		backend->discover();
	}
	redraw();
}

static gboolean
clearerror(gpointer data)
{
	Pending *p = pendingfor(data);

	if (p && *p->error)
		*p->error = '\0';
	g_free(data);
	btchanged();
	return G_SOURCE_REMOVE;
}

void
btdone(const char *address, const char *error)
{
	Pending *p = pendingfor(address);

	if (p) {
		*p->action = '\0';
		if (error) {
			snprintf(p->error, sizeof p->error, "%s", error);
			p->since = g_get_monotonic_time();
			g_timeout_add(4000, clearerror, g_strdup(address));
		}
	}
	btchanged();
}

static gboolean
tick(gpointer data)
{
	if (bt.powered && !bt.discovering)
		btchanged();
	else
		syncpending();
	return G_SOURCE_CONTINUE;
}

static gboolean
fade(gpointer data)
{
	double t = dv_since(&fadefrom);

	if (t < 150) {
		metaalpha = 1 - dv_outcubic(t / 150);
	} else if (t < 350) {
		metaalpha = dv_outcubic((t - 150) / 200);
	} else {
		metaalpha = 1;
		fadeid = 0;
		redraw();
		return G_SOURCE_REMOVE;
	}
	redraw();
	return G_SOURCE_CONTINUE;
}

static gboolean
swapphrase(gpointer data)
{
	phrase++;
	return G_SOURCE_REMOVE;
}

static gboolean
nextphrase(gpointer data)
{
	if (bt.powered && !fadeid) {
		dv_later(&fadefrom, 0);
		fadeid = g_timeout_add(33, fade, NULL);
		g_timeout_add(150, swapphrase, NULL);
	}
	return G_SOURCE_CONTINUE;
}

static void
keyact(KeySym sym)
{
	int dx = 0, dy = 0;
	Row *r;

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
	case XK_Delete: case XK_x:
		if (cursoron && reselect() && (r = rowat(section, selected)))
			forgetrow(r);
		break;
	case XK_b:
		togglepower();
		break;
	}
	/* the first move only shows the cursor */
	if (dx || dy) {
		if (!cursoron) {
			cursoron = 1;
		} else if (dy) {
			move(dy);
			rebuild();
		} else if (reselect() && (section == S_KNOWN || section == S_CONNECTED) && rowat(section, selected)) {
			actionfocus = dx > 0;
		}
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
hitat(double x, double y)
{
	int i;

	for (i = nhits - 1; i >= 0; i--)
		if (hits[i].kind != H_LIST && dv_in(hits[i].r, x, y)) {
			/* a row scrolled out of the list's view isn't there */
			if (hits[i].row >= 0 && rows[hits[i].row].section != S_CONNECTED && !dv_in(listbox, x, y))
				continue;
			return i;
		}
	return -1;
}

static void
motion(double x, double y)
{
	int i = hitat(x, y), moved = x != px || y != py;

	px = x, py = y;
	if (i != tiphit) {
		tiphit = i;
		if (tipid)
			g_source_remove(tipid);
		tipid = i >= 0 && hits[i].tip ? g_timeout_add(tooltipms, showtip, NULL) : 0;
	}
	if (i >= 0 && moved) {
		cursoron = 1;
		if (hits[i].kind == H_SWITCH) {
			selectcursor(S_HEADER, 0, 0);
		} else {
			Row *r = &rows[hits[i].row];

			selectcursor(r->section, hits[i].row - sectionstart(r->section), hits[i].kind == H_FORGET);
		}
	}
	redraw();
}

/* A button at x, y on the card, at time ms. */
static void
press(int x, int y, unsigned int button, unsigned long time)
{
	int i;
	Row *r;

	if (x < 0 || y < 0 || x >= width || y >= winh) {
		quit();
		return;
	}
	if (button == Button4 || button == Button5) {
		if (dv_in(listbox, x, y))
			listscroll = fmax(0, fmin(listscroll + (button == Button4 ? -40 : 40), listfull - listbox.h));
		redraw();
		return;
	}
	if ((i = hitat(x, y)) < 0)
		return;
	if (hits[i].kind == H_SWITCH) {
		if (button == Button1)
			togglepower();
		return;
	}
	r = &rows[hits[i].row];
	cursoron = 1;
	selectcursor(r->section, hits[i].row - sectionstart(r->section), hits[i].kind == H_FORGET);
	if (hits[i].kind == H_FORGET) {
		if (button == Button1)
			forgetrow(r);
	} else if (r->dev < 0) {
		if (button == Button1) {
			togglegroup(r);
			rebuild();
		}
	} else if (button == Button3) {
		if (bt.devs[r->dev].connected)
			disconnectrow(r);
		else if (r->section != S_DISCOVERED)
			forgetrow(r);
	} else if (button == Button1) {
		if (bt.devs[r->dev].connected)
			disconnectrow(r);
		else
			connectrow(r);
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

/* ------------------------------------------------------------------ Wayland */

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
		/* the key's own symbol, as XLookupKeysym(e, 0): x and X alike */
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym);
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
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;
	winh = 100;
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-bluetooth", wconfigure, NULL);
	rebuild();
	resize();
	selectcursor(nrows ? rows[0].section : S_HEADER, 0, 0);
	g_timeout_add(phrasems, nextphrase, NULL);
	g_timeout_add(1000, tick, NULL);
	btchanged();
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

	backend = &bluez;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--demo"))
			backend = &demo;
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: sxn-bluetooth [--demo] [x]\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-bluetooth: can't open the Wayland display\n", stderr);
			return 1;
		}
	} else if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-bluetooth: can't open the display\n", stderr);
		return 1;
	}
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	if (!backend->start())
		bt.adapter = 0; /* drawn as "No adapter" */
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
	win = dv_xpopup(dpy, screen, &vis, winx, winy, width, winh, xk, "sxn-bluetooth", "DROPDOWN_MENU");
	surface = dv_xsurface(dpy, win, vis.visual, width, winh, xk);
	rebuild();
	resize();
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-bluetooth: can't take the keyboard\n", stderr);
		return 1;
	}
	/* the cursor starts on the first row, hidden until a key */
	selectcursor(nrows ? rows[0].section : S_HEADER, 0, 0);

	dv_xwatch(dpy, xevent, NULL);
	g_timeout_add(phrasems, nextphrase, NULL);
	g_timeout_add(1000, tick, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	btchanged();
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
