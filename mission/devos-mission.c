/* devos-mission: Mission Control for the dwm session, in Omarchy's style.
 *
 *   devos-mission     open it, or close it if it's open
 *
 * The windows on the workspace in view spread out side by side, live and
 * rounded as picom draws them, over the blurred, dimmed wallpaper; the
 * workspaces run along the top as small live pictures, with a "+" for the
 * next empty one; minimized windows wait, dimmed, along the bottom. A click
 * on a window goes to it, on a workspace goes there, on nothing closes; "+"
 * adds a workspace and the ✕ on the last one added takes it away (its windows
 * go to the one before; the first five stay), as macOS's Mission Control
 * does, and the count is kept in the root's _DEVOS_WORKSPACES, which the bar
 * and the swipes follow, and in ~/.local/state/devos/workspaces; a
 * window dragged onto a workspace moves there; the middle button, or the ✕ on
 * a hovered window, closes it. The arrows (or h j k l) and Tab move, Enter
 * goes, 1 to 9 pick a workspace, Delete closes the window selected, and
 * Escape or F3 closes. It opens by flying the windows from where they are to
 * their places, and closes by flying them back.
 *
 * Everything it knows comes from dwm (dwm/config.h): _NET_CLIENT_LIST_STACKING,
 * _NET_CURRENT_DESKTOP, each window's _NET_WM_DESKTOP, _NET_WM_STATE (hidden
 * is minimized, skip-taskbar is left out) and _DEVOS_CLIENT_GEOMETRY (where
 * dwm lays it out: windows on hidden tags are parked off the screen). It asks
 * dwm with _NET_ACTIVE_WINDOW (source 2), _NET_CURRENT_DESKTOP, _NET_WM_DESKTOP
 * and _NET_CLOSE_WINDOW. The pictures are the windows' own composite pixmaps,
 * redrawn when X Damage says a window changed; nothing polls.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/XF86keysym.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xinerama.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "config.h"

#define MAXWIN  128
#define MAXTAGS 32

typedef struct { double x, y, w, h; } Box;

enum { Off, Shown, Minimized };   /* where a window is in the overview */

typedef struct {
	Window id;
	int desk;                  /* its workspace; -1 is every one */
	int hidden;                /* minimized */
	Box home;                  /* where dwm has it, in our window's coordinates */
	Pixmap pix;                /* its composite pixmap, border and all */
	cairo_surface_t *surf;
	int pw, ph;
	Damage damage;
	int bw;                    /* dwm's border, part of the picture */
	unsigned long masks[3];    /* the picture's red, green and blue */
	double bcolor[3];          /* the border's colour, read from the picture */
	int bknown;
	char *title;
	int area, wasarea;
	double vw, vh;             /* its size for the layout, evened out */
	Box from, to, now;         /* the move under way, and where it was last drawn */
} Win;

typedef struct { Box b; int tag, plus, removable; } Tile;

static Display *dpy;
static int screen;
static Window root, win;
static Pixmap buf;
static cairo_surface_t *bufsurf, *wallsurf, *blursurf;
static GC gc;
static int sw, sh, monx, mony, monw, monh, winx, winy, winw, winh;
static int damagebase, damageerror;

static double bg[3] = { 0x1a / 255.0, 0x1b / 255.0, 0x26 / 255.0 };
static double fg[3] = { 0xe0 / 255.0, 0xe0 / 255.0, 0xe0 / 255.0 };
static double accent[3] = { 0x33 / 255.0, 0xcc / 255.0, 0xff / 255.0 };

static Atom a_workspaces;
static int count_ = 5;             /* workspaces there are, as the bar shows them */
static int hovertileclose;
static Atom a_stacking, a_current, a_ndesk, a_desktop, a_state, a_hidden, a_skiptaskbar, a_active,
            a_close, a_name, a_utf8, a_geometry, a_barstate, a_rootpmap, a_mission;

static Win wins[MAXWIN];
static int nwins, cur, ndesk = 9;
static Tile tiles[MAXTAGS];
static int ntiles;
static double tilew, tileh, stripbottom;
static Box area_;                  /* where the windows go */
static double minrowy, minrowh;
static int nshown;

/* the animation: windows from -> to, the rest of the overview shown from sfrom
 * to sto, on the ease-out curve */
static long long animstart;
static int animms;
static double sfrom, sto = 1, shown;
static int animating, closing, dirty = 1;
static long long lastdraw;

/* the pointer and keyboard */
static int hover = -1, hoverclose, hovertile = -1, selected = -1, keyboard_;
static int pressed = -1, pressx, pressy, dragging, mousex, mousey;
static double dragfx, dragfy;
static Window goto_ = None;        /* to activate once closed */
static int front = -1;             /* drawn above the rest while closing */

/* ------------------------------------------------------------------ helpers */

static long long
now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

static int
ignore(Display *d, XErrorEvent *e)
{
	return 0;   /* windows come and go under us */
}

static void
parsehex(const char *s, double rgb[3])
{
	unsigned int r, g, b;

	if (s[0] == '#' && sscanf(s + 1, "%2x%2x%2x", &r, &g, &b) == 3) {
		rgb[0] = r / 255.0;
		rgb[1] = g / 255.0;
		rgb[2] = b / 255.0;
	}
}

static void
loadcolors(void)
{
	char path[4096], line[256], key[64], val[16];
	const char *home = getenv("HOME");
	FILE *f;

	snprintf(path, sizeof path, "%s/.local/state/omarchy/current/theme/colors.toml", home ? home : "");
	if (!(f = fopen(path, "r")))
		return;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, " %63[A-Za-z0-9_-] = \"%15[#0-9A-Fa-f]\"", key, val) != 2)
			continue;
		if (!strcmp(key, "background"))
			parsehex(val, bg);
		else if (!strcmp(key, "foreground"))
			parsehex(val, fg);
		else if (!strcmp(key, "accent"))
			parsehex(val, accent);
	}
	fclose(f);
}

static long *
cardinals(Window w, Atom a, unsigned long *n)
{
	Atom type;
	int format;
	unsigned long after;
	unsigned char *data = NULL;

	*n = 0;
	if (XGetWindowProperty(dpy, w, a, 0, 4096, False, AnyPropertyType, &type, &format, n, &after, &data) != Success ||
	    !data || format != 32) {
		if (data)
			XFree(data);
		*n = 0;
		return NULL;
	}
	return (long *)data;
}

static long
cardinal(Window w, Atom a, long def)
{
	unsigned long n;
	long *v = cardinals(w, a, &n), r = def;

	if (v && n)
		r = v[0];
	if (v)
		XFree(v);
	return r;
}

static int
hasstate(Window w, Atom state)
{
	unsigned long n, i;
	long *v = cardinals(w, a_state, &n);
	int found = 0;

	for (i = 0; v && i < n; i++)
		found |= (Atom)v[i] == state;
	if (v)
		XFree(v);
	return found;
}

static char *
windowtitle(Window w)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = NULL;
	char *name = NULL, *s;

	if (XGetWindowProperty(dpy, w, a_name, 0, 1024, False, a_utf8, &type, &format, &n, &after, &data) == Success &&
	    data && n) {
		s = strdup((char *)data);
		XFree(data);
		return s;
	}
	if (data)
		XFree(data);
	if (XFetchName(dpy, w, &name) && name) {
		s = strdup(name);
		XFree(name);
		return s;
	}
	return strdup("");
}

static double
ease(double x)
{
	/* Style.easeOut, the cubic bezier (0.23, 1, 0.32, 1) */
	double lo = 0, hi = 1, s = x, bx;
	int i;

	for (i = 0; i < 30; i++) {
		s = (lo + hi) / 2;
		bx = 3 * 0.23 * (1 - s) * (1 - s) * s + 3 * 0.32 * (1 - s) * s * s + s * s * s;
		if (bx < x)
			lo = s;
		else
			hi = s;
	}
	return 3 * (1 - s) * (1 - s) * s + 3 * (1 - s) * s * s + s * s * s;
}

static Box
lerp(Box a, Box b, double e)
{
	return (Box){ a.x + (b.x - a.x) * e, a.y + (b.y - a.y) * e, a.w + (b.w - a.w) * e, a.h + (b.h - a.h) * e };
}

static int
inbox(Box b, double x, double y)
{
	return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

static void
roundrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	r = MIN(r, MIN(w, h) / 2);
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static void
rgba(cairo_t *cr, const double c[3], double a)
{
	cairo_set_source_rgba(cr, c[0], c[1], c[2], a);
}

static PangoLayout *
text(cairo_t *cr, const char *s, int px, PangoWeight weight, int maxw)
{
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_new();

	pango_font_description_set_family(fd, font);
	pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
	pango_font_description_set_weight(fd, weight);
	pango_layout_set_font_description(l, fd);
	pango_font_description_free(fd);
	pango_layout_set_text(l, s, -1);
	if (maxw > 0) {
		pango_layout_set_width(l, maxw * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	}
	return l;
}

/* --------------------------------------------------------------- wallpaper */

static void
boxblur(unsigned char *data, int w, int h, int stride, int r)
{
	unsigned char *tmp = malloc((size_t)stride * h);
	int x, y, i, c, n, sum[4];

	if (!tmp)
		return;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			sum[0] = sum[1] = sum[2] = sum[3] = n = 0;
			for (i = x - r; i <= x + r; i++, n++)
				for (c = 0; c < 4; c++)
					sum[c] += data[y * stride + (i < 0 ? 0 : i >= w ? w - 1 : i) * 4 + c];
			for (c = 0; c < 4; c++)
				tmp[y * stride + x * 4 + c] = sum[c] / n;
		}
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			sum[0] = sum[1] = sum[2] = sum[3] = n = 0;
			for (i = y - r; i <= y + r; i++, n++)
				for (c = 0; c < 4; c++)
					sum[c] += tmp[(i < 0 ? 0 : i >= h ? h - 1 : i) * stride + x * 4 + c];
			for (c = 0; c < 4; c++)
				data[y * stride + x * 4 + c] = sum[c] / n;
		}
	free(tmp);
}

/* The desktop's wallpaper is the root's pixmap (feh sets _XROOTPMAP_ID). A
 * small copy of it, blurred as the lock's is, lies behind the overview. */
static void
loadwallpaper(void)
{
	Pixmap pm = (Pixmap)cardinal(root, a_rootpmap, 0);
	Window r;
	int x, y, i;
	unsigned int w, h, b, d;
	int cw = (monw + blurshrink - 1) / blurshrink, ch = (monh + blurshrink - 1) / blurshrink;
	cairo_surface_t *mid, *small;
	cairo_t *cr;

	if (!pm || !XGetGeometry(dpy, pm, &r, &x, &y, &w, &h, &b, &d) || (int)d != DefaultDepth(dpy, screen))
		return;
	wallsurf = cairo_xlib_surface_create(dpy, pm, DefaultVisual(dpy, screen), w, h);

	/* Shrunk on the server first, so only a small picture crosses over. */
	mid = cairo_surface_create_similar(wallsurf, CAIRO_CONTENT_COLOR, cw * 4, ch * 4);
	cr = cairo_create(mid);
	cairo_scale(cr, 4.0 * cw / monw, 4.0 * ch / monh);
	cairo_set_source_surface(cr, wallsurf, -monx, -mony);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	small = cairo_image_surface_create(CAIRO_FORMAT_RGB24, cw, ch);
	cr = cairo_create(small);
	cairo_scale(cr, 0.25, 0.25);
	cairo_set_source_surface(cr, mid, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(mid);
	cairo_surface_flush(small);
	for (i = 0; i < blurpasses; i++)
		boxblur(cairo_image_surface_get_data(small), cw, ch, cairo_image_surface_get_stride(small), 2);
	cairo_surface_mark_dirty(small);

	/* Back on the server, to be scaled up there every frame. */
	blursurf = cairo_surface_create_similar(bufsurf, CAIRO_CONTENT_COLOR, cw, ch);
	cr = cairo_create(blursurf);
	cairo_set_source_surface(cr, small, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(small);
}

/* ------------------------------------------------------------------ windows */

static void
freepix(Win *w)
{
	if (w->surf)
		cairo_surface_destroy(w->surf);
	if (w->pix)
		XFreePixmap(dpy, w->pix);
	w->surf = NULL;
	w->pix = None;
}

static void
forget(Win *w)
{
	freepix(w);
	if (w->damage)
		XDamageDestroy(dpy, w->damage);
	free(w->title);
	memset(w, 0, sizeof *w);
}

/* The window's picture: its composite pixmap, named again after a resize. */
static void
ensurepix(Win *w)
{
	XWindowAttributes wa;

	if (w->surf || !XGetWindowAttributes(dpy, w->id, &wa) || wa.map_state != IsViewable)
		return;
	w->pix = XCompositeNameWindowPixmap(dpy, w->id);
	w->pw = wa.width + 2 * wa.border_width;
	w->ph = wa.height + 2 * wa.border_width;
	w->surf = cairo_xlib_surface_create(dpy, w->pix, wa.visual, w->pw, w->ph);
	w->bw = wa.border_width;
	w->masks[0] = wa.visual->red_mask;
	w->masks[1] = wa.visual->green_mask;
	w->masks[2] = wa.visual->blue_mask;
	w->bknown = 0;
}

static double
channel(unsigned long px, unsigned long mask)
{
	int shift = 0;

	if (!mask)
		return 0;
	while (!(mask & 1))
		mask >>= 1, shift++;
	return (double)((px >> shift) & mask) / mask;
}

/* The border's colour, as dwm painted it (the accent on the focused window):
 * one pixel from the middle of its top edge, read again after a change. */
static void
bordercolor(Win *w)
{
	XImage *im;
	unsigned long px;
	int i;

	if (w->bknown || !w->pix || w->bw <= 0)
		return;
	if (!(im = XGetImage(dpy, w->pix, w->pw / 2, 0, 1, 1, AllPlanes, ZPixmap)))
		return;
	px = XGetPixel(im, 0, 0);
	XDestroyImage(im);
	for (i = 0; i < 3; i++)
		w->bcolor[i] = channel(px, w->masks[i]);
	w->bknown = 1;
}

/* picom rounds a window at its own size; a preview is the same window
 * smaller, so its corners are as much smaller. */
static double
radiusof(Win *w, Box b)
{
	return w->pw > 0 ? MAX(2.0, radius * b.w / w->pw) : radius;
}

/* Where dwm lays the window out (_DEVOS_CLIENT_GEOMETRY, which holds even for
 * a window parked off the screen), as a box with its border. */
static Box
homeof(Window id)
{
	XWindowAttributes wa;
	unsigned long n;
	long *g = cardinals(id, a_geometry, &n);
	Box b = { 0, 0, 1, 1 };

	if (!XGetWindowAttributes(dpy, id, &wa)) {
		if (g)
			XFree(g);
		return b;
	}
	/* The size is always the window's own, which its picture has: dwm's box
	 * for a minimized window is from before. */
	b = (Box){ wa.x, wa.y, wa.width + 2 * wa.border_width, wa.height + 2 * wa.border_width };
	if (g && n == 4)
		b.x = (int)g[0], b.y = (int)g[1];
	if (g)
		XFree(g);
	b.x -= winx;
	b.y -= winy;
	return b;
}

/* dwm's windows, bottom to top, keeping what's known of those already seen. */
static void
loadmodel(void)
{
	Win old[MAXWIN], *w;
	unsigned long n, i;
	long *list = cardinals(root, a_stacking, &n);
	int nold = nwins, j, found;

	memcpy(old, wins, sizeof wins);
	memset(wins, 0, sizeof wins);
	nwins = 0;
	for (i = 0; list && i < n && nwins < MAXWIN; i++) {
		Window id = list[i];

		if (hasstate(id, a_skiptaskbar))
			continue;
		w = &wins[nwins++];
		for (found = 0, j = 0; j < nold; j++)
			if (old[j].id == id) {
				*w = old[j];
				old[j].id = None;
				found = 1;
				break;
			}
		if (!found) {
			w->id = id;
			XSelectInput(dpy, id, StructureNotifyMask | PropertyChangeMask);
			w->damage = XDamageCreate(dpy, id, XDamageReportNonEmpty);
		}
		free(w->title);
		w->title = windowtitle(id);
		w->desk = (int)(unsigned int)cardinal(id, a_desktop, 0);
		if ((unsigned int)cardinal(id, a_desktop, 0) == 0xFFFFFFFFu)
			w->desk = -1;
		w->hidden = hasstate(id, a_hidden);
		w->home = homeof(id);
	}
	if (list)
		XFree(list);
	for (j = 0; j < nold; j++)
		if (old[j].id)
			forget(&old[j]);
	cur = (int)cardinal(root, a_current, 0);
	ndesk = MAX(1, MIN(MAXTAGS, (int)cardinal(root, a_ndesk, 9)));
	if (selected >= nwins)
		selected = -1;
}

static int
find(Window id)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i].id == id)
			return i;
	return -1;
}

/* Reloads, keeping the pointer's, the keyboard's and the drag's windows. */
static void
reload(void)
{
	Window h = hover >= 0 && hover < nwins ? wins[hover].id : None;
	Window s = selected >= 0 && selected < nwins ? wins[selected].id : None;
	Window p = pressed >= 0 && pressed < nwins ? wins[pressed].id : None;

	loadmodel();
	hover = h ? find(h) : -1;
	selected = s ? find(s) : -1;
	if (pressed >= 0 && (pressed = find(p)) < 0)
		dragging = 0, pressed = -1;
}

/* ------------------------------------------------------------------- layout */

static int
byplace(const void *a, const void *b)
{
	const Win *p = &wins[*(const int *)a], *q = &wins[*(const int *)b];
	int bp = (int)((p->home.y + p->home.h / 2) / (monh / 2.0)), bq = (int)((q->home.y + q->home.h / 2) / (monh / 2.0));

	if (bp != bq)
		return bp - bq;
	return (p->home.x + p->home.w / 2) < (q->home.x + q->home.w / 2) ? -1 : 1;
}

/* Workspaces along the top, the ones the bar shows (bar/config.h's
 * mintags): the first five always, and any other with windows, in view or
 * urgent, as dwm's _DEVOS_BAR_STATE has them. Then a "+" for the first one
 * the bar doesn't show. */
static void
layoutstrip(void)
{
	unsigned long n, used = 0;
	long *state = cardinals(root, a_barstate, &n);
	int i, plus = -1;
	double total, x;

	if (state && n >= 4)
		used = (unsigned long)state[1] | (unsigned long)state[2] | (unsigned long)state[3];
	if (state)
		XFree(state);
	for (i = 0; i < nwins; i++)   /* as dwm counts them, should the state lag */
		if (!wins[i].hidden && wins[i].desk >= 0 && wins[i].desk < MAXTAGS)
			used |= 1ul << wins[i].desk;
	used |= 1ul << cur;
	count_ = MAX(mintags, MIN(ndesk, (int)cardinal(root, a_workspaces, mintags)));
	tileh = round(monh * tilefrac);
	tilew = round(tileh * monw / monh);
	ntiles = 0;
	for (i = 0; i < ndesk && ntiles < MAXTAGS - 1; i++) {
		if (i < count_ || (used & (1ul << i)))
			tiles[ntiles++] = (Tile){ { 0 }, i, 0, i == count_ - 1 && count_ > mintags };
		else if (plus < 0)
			plus = i;
	}
	if (plus >= 0)
		tiles[ntiles++] = (Tile){ { 0 }, plus, 1, 0 };
	total = ntiles * tilew + (ntiles - 1) * tilegap;
	if (total > winw - 2 * margin) {   /* many in use: smaller, to fit */
		tilew = floor((winw - 2 * margin - (ntiles - 1) * tilegap) / (double)ntiles);
		tileh = round(tilew * monh / monw);
		total = ntiles * tilew + (ntiles - 1) * tilegap;
	}
	x = round((winw - total) / 2);
	for (i = 0; i < ntiles; i++, x += tilew + tilegap)
		tiles[i].b = (Box){ x, stripmargin, tilew, tileh };
	stripbottom = stripmargin + tileh + labelgap + labelsize + 4;
}

/* Minimized windows in a row along the bottom. */
static int
layoutminimized(void)
{
	int idx[MAXWIN], n = 0, i;
	double total = 0, k = 1, x, w;

	for (i = 0; i < nwins; i++)
		if (wins[i].hidden)
			idx[n++] = i;
	if (!n)
		return 0;
	minrowh = round(monh * minfrac);
	for (i = 0; i < n; i++)
		total += MIN(minrowh * 2.2, wins[idx[i]].home.w * minrowh / wins[idx[i]].home.h);
	total += (n - 1) * wingap / 2.0;
	if (total > winw - 2 * margin)
		k = (winw - 2 * margin) / total;
	minrowy = winh - margin / 2.0 - minrowh * k;
	x = (winw - total * k) / 2;
	for (i = 0; i < n; i++) {
		Win *v = &wins[idx[i]];

		w = MIN(minrowh * 2.2, v->home.w * minrowh / v->home.h) * k;
		v->area = Minimized;
		v->to = (Box){ x, minrowy, w, minrowh * k };
		x += w + wingap / 2.0 * k;
	}
	return 1;
}

/* The windows in view side by side, in as many rows as shows them largest,
 * keeping their order on the screen. */
static void
layoutwindows(void)
{
	int idx[MAXWIN], n = 0, i, r, best = 1, row, k, start, count;
	double bests = 0, s, rowh, sumh, sumw, y, x, aw, ah;

	for (i = 0; i < nwins; i++)
		if (!wins[i].hidden && (wins[i].desk == cur || wins[i].desk == -1))
			idx[n++] = i;
	nshown = n;
	if (!n)
		return;
	qsort(idx, n, sizeof *idx, byplace);
	/* dwm's stack makes thin strips beside a large master: the smaller a
	 * window, the more it grows, so each is big enough to know and click
	 * (up to evening, times), keeping their order of size. */
	{
		double big = 0, f;

		for (k = 0; k < n; k++)
			big = MAX(big, wins[idx[k]].home.w * wins[idx[k]].home.h);
		for (k = 0; k < n; k++) {
			Win *v = &wins[idx[k]];

			f = MIN(evening, pow(big / MAX(1, v->home.w * v->home.h), 0.5 * evenpower));
			v->vw = v->home.w * f;
			v->vh = v->home.h * f;
		}
	}
	aw = area_.w;
	ah = area_.h;
	for (r = 1; r <= n; r++) {
		s = maxscale;
		sumh = 0;
		for (row = 0, start = 0; row < r; row++, start += count) {
			count = n / r + (row < n % r);
			sumw = rowh = 0;
			for (k = start; k < start + count; k++) {
				sumw += wins[idx[k]].vw;
				rowh = MAX(rowh, wins[idx[k]].vh);
			}
			s = MIN(s, (aw - (count - 1) * wingap) / sumw);
			sumh += rowh;
		}
		s = MIN(s, (ah - (r - 1) * wingap) / sumh);
		if (s > bests + 1e-6) {
			bests = s;
			best = r;
		}
	}
	s = bests;
	sumh = 0;
	for (row = 0, start = 0; row < best; row++, start += count) {
		count = n / best + (row < n % best);
		for (rowh = 0, k = start; k < start + count; k++)
			rowh = MAX(rowh, wins[idx[k]].vh * s);
		sumh += rowh;
	}
	y = area_.y + (ah - sumh - (best - 1) * wingap) / 2;
	for (row = 0, start = 0; row < best; row++, start += count) {
		count = n / best + (row < n % best);
		sumw = rowh = 0;
		for (k = start; k < start + count; k++) {
			sumw += wins[idx[k]].vw * s;
			rowh = MAX(rowh, wins[idx[k]].vh * s);
		}
		x = area_.x + (aw - sumw - (count - 1) * wingap) / 2;
		for (k = start; k < start + count; k++) {
			Win *v = &wins[idx[k]];

			v->area = Shown;
			v->to = (Box){ round(x), round(y + (rowh - v->vh * s) / 2), round(v->vw * s), round(v->vh * s) };
			x += v->vw * s + wingap;
		}
		y += rowh + wingap;
	}
}

static void
layout(void)
{
	int i, mins;

	for (i = 0; i < nwins; i++) {
		wins[i].wasarea = wins[i].area;
		wins[i].area = Off;
	}
	layoutstrip();
	mins = layoutminimized();
	area_.x = margin;
	area_.y = stripbottom + margin / 2.0;
	area_.w = winw - 2 * margin;
	area_.h = (mins ? minrowy - margin / 2.0 : winh - margin) - area_.y;
	layoutwindows();
}

/* ---------------------------------------------------------------- animation */

static void
animate(int ms, double target)
{
	sfrom = shown;
	sto = target;
	animms = ms;
	animstart = now();
	animating = 1;
	dirty = 1;
}

/* Everything moves from where it was last drawn to its new place. */
static void
relayout(void)
{
	int i;

	layout();
	for (i = 0; i < nwins; i++) {
		Win *w = &wins[i];

		if (w->area == Shown && w->wasarea == Shown)
			w->from = w->now;
		else if (w->area != Off)
			w->from = w->to;
	}
	animate(movems, sto);
}

static void
beginclose(void)
{
	int i;

	if (closing)
		return;
	closing = 1;
	dragging = 0;
	pressed = -1;
	for (i = 0; i < nwins; i++) {
		wins[i].from = wins[i].now;
		if (wins[i].area == Shown)
			wins[i].to = wins[i].home;
	}
	animate(closems, 0);
}

/* ------------------------------------------------------------------ drawing */

static void
drawwin(cairo_t *cr, Win *w, Box b, double alpha)
{
	double r, lw;

	if (b.w < 1 || b.h < 1)
		return;
	ensurepix(w);
	r = radiusof(w, b);
	cairo_save(cr);
	roundrect(cr, b.x, b.y, b.w, b.h, r);
	cairo_clip(cr);
	if (w->surf) {
		cairo_translate(cr, b.x, b.y);
		cairo_scale(cr, b.w / w->pw, b.h / w->ph);
		cairo_set_source_surface(cr, w->surf, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint_with_alpha(cr, alpha);
	} else {
		rgba(cr, bg, alpha);
		cairo_paint(cr);
	}
	cairo_restore(cr);

	/* Cutting the corners cut the border off them: draw it back along the
	 * curve, as picom does on screen. */
	if (w->surf && w->bw > 0) {
		bordercolor(w);
		lw = w->bw * b.w / w->pw;
		roundrect(cr, b.x + lw / 2, b.y + lw / 2, b.w - lw, b.h - lw, MAX(0.5, r - lw / 2));
		rgba(cr, w->bcolor, alpha);
		cairo_set_line_width(cr, lw);
		cairo_stroke(cr);
	}
}

static void
drawwallpaper(cairo_t *cr, Box b, double alpha)
{
	cairo_save(cr);
	if (wallsurf) {
		cairo_translate(cr, b.x, b.y);
		cairo_scale(cr, b.w / monw, b.h / monh);
		cairo_set_source_surface(cr, wallsurf, -monx, -mony);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint_with_alpha(cr, alpha);
	} else {
		rgba(cr, bg, alpha);
		cairo_rectangle(cr, b.x, b.y, b.w, b.h);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

static void
drawtile(cairo_t *cr, Tile *t, int target)
{
	Box b = t->b;
	double k = b.w / monw;
	PangoLayout *l;
	char num[16];
	int i, tw, th, on = t->tag == cur && !t->plus, hot = hovertile == t - tiles;

	cairo_save(cr);
	roundrect(cr, b.x, b.y, b.w, b.h, tileradius);
	if (t->plus) {
		rgba(cr, fg, hot || target ? 0.12 : 0.05);
		cairo_fill(cr);
		rgba(cr, fg, hot || target ? 0.9 : 0.5);
		cairo_set_line_width(cr, 2);
		cairo_move_to(cr, b.x + b.w / 2 - b.h * 0.13, b.y + b.h / 2);
		cairo_line_to(cr, b.x + b.w / 2 + b.h * 0.13, b.y + b.h / 2);
		cairo_move_to(cr, b.x + b.w / 2, b.y + b.h / 2 - b.h * 0.13);
		cairo_line_to(cr, b.x + b.w / 2, b.y + b.h / 2 + b.h * 0.13);
		cairo_stroke(cr);
	} else {
		cairo_clip(cr);
		drawwallpaper(cr, (Box){ b.x - monx * k, b.y - mony * k, sw * k, sh * k }, 1);
		for (i = 0; i < nwins; i++) {
			Win *w = &wins[i];
			Box h = w->home;

			if (w->hidden || (w->desk != t->tag && w->desk != -1))
				continue;
			h = (Box){ b.x + (h.x + winx - monx) * k, b.y + (h.y + winy - mony) * k, h.w * k, h.h * k };
			drawwin(cr, w, h, 1);
		}
		if (target) {
			rgba(cr, accent, 0.18);
			cairo_paint(cr);
		}
	}
	cairo_restore(cr);

	if (on || target) {
		roundrect(cr, b.x - 2, b.y - 2, b.w + 4, b.h + 4, tileradius + 2);
		rgba(cr, accent, 1);
		cairo_set_line_width(cr, border);
	} else {
		roundrect(cr, b.x - 0.5, b.y - 0.5, b.w + 1, b.h + 1, tileradius);
		rgba(cr, fg, hot ? 0.5 : edgealpha);
		cairo_set_line_width(cr, 1);
	}
	cairo_stroke(cr);

	if (t->removable && hot && !dragging) {
		double cx = b.x + b.w, cy = b.y, r = tileclose / 2.0;

		cairo_new_path(cr);
		cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
		rgba(cr, bg, 0.96);
		cairo_fill_preserve(cr);
		if (hovertileclose)
			rgba(cr, accent, 1), cairo_set_line_width(cr, border);
		else
			rgba(cr, fg, 0.3), cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		rgba(cr, fg, hovertileclose ? 1 : 0.8);
		cairo_set_line_width(cr, 1.5);
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		cairo_move_to(cr, cx - r * 0.36, cy - r * 0.36);
		cairo_line_to(cr, cx + r * 0.36, cy + r * 0.36);
		cairo_move_to(cr, cx + r * 0.36, cy - r * 0.36);
		cairo_line_to(cr, cx - r * 0.36, cy + r * 0.36);
		cairo_stroke(cr);
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
	}
	if (!t->plus) {
		snprintf(num, sizeof num, "%d", t->tag + 1);
		l = text(cr, num, labelsize, on ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, 0);
		pango_layout_get_pixel_size(l, &tw, &th);
		if (on)
			rgba(cr, accent, 1);
		else
			rgba(cr, fg, hot ? 0.9 : 0.55);
		cairo_move_to(cr, b.x + (b.w - tw) / 2, b.y + b.h + labelgap);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
}

/* The hovered (or selected) window's ring, title and close button. */
static void
drawchrome(cairo_t *cr, Win *w, int withclose)
{
	Box b = w->now;
	PangoLayout *l;
	double px, py, pw, cx, cy;
	int tw, th;

	roundrect(cr, b.x - ringgap, b.y - ringgap, b.w + 2 * ringgap, b.h + 2 * ringgap, radiusof(w, b) + ringgap);
	rgba(cr, accent, 1);
	cairo_set_line_width(cr, border);
	cairo_stroke(cr);

	if (w->title && *w->title) {
		l = text(cr, w->title, titlesize, PANGO_WEIGHT_NORMAL, pillmax - 2 * pillpad);
		pango_layout_get_pixel_size(l, &tw, &th);
		pw = tw + 2 * pillpad;
		px = round(b.x + (b.w - pw) / 2);
		py = b.y + b.h + ringgap + pillgap;
		if (py + pillh > winh - 4)
			py = b.y + b.h - pillh - 10;
		px = MAX(8, MIN(winw - pw - 8, px));
		roundrect(cr, px, py, pw, pillh, pillh / 2.0);
		rgba(cr, bg, 0.94);
		cairo_fill_preserve(cr);
		rgba(cr, fg, 0.16);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		rgba(cr, fg, 1);
		cairo_move_to(cr, px + pillpad, py + (pillh - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}

	if (!withclose)
		return;
	cx = b.x + b.w - closesize / 2.0 - 8;
	cy = b.y + closesize / 2.0 + 8;
	cairo_new_path(cr);   /* the title left its current point behind */
	cairo_arc(cr, cx, cy, closesize / 2.0, 0, 2 * M_PI);
	rgba(cr, bg, 0.94);
	cairo_fill_preserve(cr);
	if (hoverclose)
		rgba(cr, accent, 1), cairo_set_line_width(cr, border);
	else
		rgba(cr, fg, 0.25), cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	rgba(cr, fg, hoverclose ? 1 : 0.75);
	cairo_set_line_width(cr, 1.6);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_move_to(cr, cx - closesize * 0.17, cy - closesize * 0.17);
	cairo_line_to(cr, cx + closesize * 0.17, cy + closesize * 0.17);
	cairo_move_to(cr, cx + closesize * 0.17, cy - closesize * 0.17);
	cairo_line_to(cr, cx - closesize * 0.17, cy + closesize * 0.17);
	cairo_stroke(cr);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
}

static Box
closebox(Win *w)
{
	return (Box){ w->to.x + w->to.w - closesize - 8 - 4, w->to.y + 4, closesize + 8, closesize + 8 };
}

/* Where a dragged window is drawn: under the pointer where it was picked up,
 * shrinking as it nears the workspaces. */
static Box
dragbox(Win *w)
{
	double k = 1, near = stripbottom + 60;

	if (mousey < near)
		k = MAX(tilew * 1.2 / w->to.w, 1 - (near - mousey) / near);
	k = MIN(1, k);
	return (Box){ mousex - dragfx * w->to.w * k, mousey - dragfy * w->to.h * k, w->to.w * k, w->to.h * k };
}

/* The ✕ on a removable workspace: on its top-right corner, as macOS's. */
static Box
tileclosebox(Tile *t)
{
	return (Box){ t->b.x + t->b.w - tileclose / 2.0 - 4, t->b.y - tileclose / 2.0 - 4, tileclose + 8, tileclose + 8 };
}

static int
tileat(double x, double y)
{
	int i;

	for (i = 0; i < ntiles; i++)
		if (inbox((Box){ tiles[i].b.x - tilegap / 2.0, tiles[i].b.y - tileclose / 2.0 - 4, tiles[i].b.w + tilegap,
		                 tiles[i].b.h + labelgap + labelsize + 10 + tileclose / 2.0 }, x, y))
			return i;
	return -1;
}

static void
draw(void)
{
	cairo_t *cr = cairo_create(bufsurf);
	double e = 1, t;
	int i, droptile = -1, deco;
	Win *w;

	if (animating) {
		t = MIN(1.0, (now() - animstart) / (animms * 1000.0));
		e = ease(t);
		if (t >= 1)
			animating = 0;
	}
	shown = sfrom + (sto - sfrom) * e;

	/* The desktop as it is, then the blur and the scrim coming over it. */
	drawwallpaper(cr, (Box){ monx - winx, mony - winy, monw, monh }, 1);
	if (blursurf) {
		cairo_save(cr);
		cairo_translate(cr, monx - winx, mony - winy);
		cairo_scale(cr, (double)monw / cairo_xlib_surface_get_width(blursurf),
		            (double)monh / cairo_xlib_surface_get_height(blursurf));
		cairo_set_source_surface(cr, blursurf, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
		cairo_paint_with_alpha(cr, shown);
		cairo_restore(cr);
	}
	rgba(cr, bg, scrimalpha * shown);
	cairo_paint(cr);

	/* The workspaces come down from the top. */
	if (dragging && pressed >= 0)
		droptile = tileat(mousex, mousey);
	if (shown > 0.01) {
		cairo_save(cr);
		cairo_translate(cr, 0, -(1 - shown) * stripbottom);
		cairo_push_group(cr);
		for (i = 0; i < ntiles; i++)
			drawtile(cr, &tiles[i], i == droptile && (tiles[i].plus || tiles[i].tag != wins[pressed].desk));
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, shown);
		cairo_restore(cr);
	}

	/* Minimized windows come up from the bottom, dimmed. */
	for (i = 0; i < nwins; i++) {
		w = &wins[i];
		if (w->area != Minimized || shown < 0.01)
			continue;
		w->now = w->to;
		w->now.y += (1 - shown) * (winh - w->to.y);
		drawwin(cr, w, w->now, shown);
		if (hover != i) {
			cairo_save(cr);
			roundrect(cr, w->now.x, w->now.y, w->now.w, w->now.h, radiusof(w, w->now));
			rgba(cr, bg, dimalpha * shown);
			cairo_fill(cr);
			cairo_restore(cr);
		}
	}

	/* The windows in view, bottom to top, the one closing toward last. */
	for (i = 0; i < nwins; i++) {
		w = &wins[i];
		if (w->area != Shown)
			continue;
		w->now = lerp(w->from, w->to, e);
		if (i == front || (dragging && i == pressed))
			continue;
		drawwin(cr, w, w->now, 1);
	}
	if (front >= 0 && front < nwins && wins[front].area == Shown)
		drawwin(cr, &wins[front], wins[front].now, 1);

	if (!nshown && shown > 0.01) {
		PangoLayout *l = text(cr, "No windows on this workspace", textsize, PANGO_WEIGHT_NORMAL, 0);
		int tw, th;

		pango_layout_get_pixel_size(l, &tw, &th);
		rgba(cr, fg, 0.55 * shown);
		cairo_move_to(cr, area_.x + (area_.w - tw) / 2, area_.y + (area_.h - th) / 2);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}

	/* The ring, title and close button, once everything has settled. */
	deco = keyboard_ ? selected : hover;
	if (!animating && !closing && !dragging && deco >= 0 && deco < nwins && wins[deco].area != Off)
		drawchrome(cr, &wins[deco], wins[deco].area == Shown && !keyboard_);

	if (dragging && pressed >= 0 && pressed < nwins) {
		Box b = dragbox(&wins[pressed]);

		drawwin(cr, &wins[pressed], b, 1);
		roundrect(cr, b.x - ringgap, b.y - ringgap, b.w + 2 * ringgap, b.h + 2 * ringgap,
		          radiusof(&wins[pressed], b) + ringgap);
		rgba(cr, accent, 1);
		cairo_set_line_width(cr, border);
		cairo_stroke(cr);
	}

	cairo_destroy(cr);
	cairo_surface_flush(bufsurf);
	XCopyArea(dpy, buf, win, gc, 0, 0, winw, winh, 0, 0);
	XFlush(dpy);
	dirty = 0;
	lastdraw = now();
}

/* ------------------------------------------------------------------ actions */

static void
message(Window w, Atom type, long a, long b, long c)
{
	XEvent ev = { 0 };

	ev.xclient.type = ClientMessage;
	ev.xclient.window = w;
	ev.xclient.message_type = type;
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = a;
	ev.xclient.data.l[1] = b;
	ev.xclient.data.l[2] = c;
	XSendEvent(dpy, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
	XFlush(dpy);
}

static void
finish(void)
{
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XDestroyWindow(dpy, win);
	XSync(dpy, False);
	if (goto_)
		message(goto_, a_active, 2, CurrentTime, 0);   /* source 2: go to its tag */
	XSync(dpy, False);
	XCloseDisplay(dpy);
	exit(0);
}

static void
go(int i)
{
	goto_ = wins[i].id;
	front = i;
	beginclose();
}

static void
view(int tag)
{
	message(root, a_current, tag, CurrentTime, 0);
	finish();   /* picom fades the overview off the workspace now in view */
}

static void
closewindow(int i)
{
	message(wins[i].id, a_close, CurrentTime, 2, 0);
}

/* The number of workspaces, for the bar and the swipes, and for next time. */
static void
setcount(int n)
{
	char *dir, *path, text[16];
	long v;

	n = MAX(mintags, MIN(ndesk, n));
	v = n;
	XChangeProperty(dpy, root, a_workspaces, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&v, 1);
	XFlush(dpy);
	dir = g_build_filename(g_get_user_state_dir(), "devos", NULL);
	path = g_build_filename(dir, "workspaces", NULL);
	g_mkdir_with_parents(dir, 0755);
	snprintf(text, sizeof text, "%d\n", n);
	g_file_set_contents(path, text, -1, NULL);
	g_free(path);
	g_free(dir);
	count_ = n;
}

/* The ✕ on the last workspace added: its windows go to the one before, and
 * so does the view if it's there. */
static void
removeworkspace(int tag)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i].desk == tag) {
			message(wins[i].id, a_desktop, tag - 1, 2, 0);
			wins[i].desk = tag - 1;
		}
	if (cur == tag) {
		message(root, a_current, tag - 1, CurrentTime, 0);
		cur = tag - 1;
	}
	hovertile = -1;
	hovertileclose = 0;
	setcount(tag);
	relayout();
}

static void
move(int i, int tag)
{
	message(wins[i].id, a_desktop, tag, 2, 0);
	wins[i].desk = tag;
	relayout();
}

/* ---------------------------------------------------------------- the input */

static int
winat(double x, double y)
{
	int i;

	for (i = nwins - 1; i >= 0; i--)
		if (wins[i].area != Off && inbox(wins[i].to, x, y))
			return i;
	return -1;
}

static void
pointer(int x, int y)
{
	int h, c = 0, t, tc;

	mousex = x;
	mousey = y;
	if (pressed >= 0 && !dragging && wins[pressed].area == Shown &&
	    hypot(x - pressx, y - pressy) >= dragstart) {
		dragging = 1;
		dragfx = (pressx - wins[pressed].to.x) / wins[pressed].to.w;
		dragfy = (pressy - wins[pressed].to.y) / wins[pressed].to.h;
	}
	if (dragging) {
		hovertile = tileat(x, y);
		dirty = 1;
		return;
	}
	h = winat(x, y);
	if (h >= 0 && wins[h].area == Shown && inbox(closebox(&wins[h]), x, y))
		c = 1;
	t = h < 0 ? tileat(x, y) : -1;
	tc = t >= 0 && tiles[t].removable && inbox(tileclosebox(&tiles[t]), x, y);
	if (h != hover || c != hoverclose || t != hovertile || tc != hovertileclose || keyboard_) {
		hover = h;
		hoverclose = c;
		hovertile = t;
		hovertileclose = tc;
		keyboard_ = 0;
		dirty = 1;
	}
}

static void
press(XButtonEvent *e)
{
	int i = winat(e->x, e->y);

	if (closing)
		return;
	if (e->button == Button1) {
		pressed = i;
		pressx = e->x;
		pressy = e->y;
		if (i < 0) {
			int t = tileat(e->x, e->y);

			pressed = t >= 0 ? -3 - t : -2;   /* -2: nothing; -3 - t: tile t */
		}
	} else if (e->button == Button2 && i >= 0) {
		closewindow(i);
	}
}

static void
release(XButtonEvent *e)
{
	int i = pressed, t;

	if (e->button != Button1 || closing)
		return;
	pressed = -1;
	if (dragging) {
		dragging = 0;
		t = tileat(e->x, e->y);
		if (t >= 0 && (tiles[t].plus || tiles[t].tag != wins[i].desk)) {
			if (tiles[t].plus)
				setcount(MAX(count_, tiles[t].tag + 1));   /* dropped on "+": a new one */
			move(i, tiles[t].tag);
		} else {
			Box b;

			mousex = e->x;
			mousey = e->y;
			b = dragbox(&wins[i]);
			relayout();
			wins[i].from = b;
		}
		hovertile = -1;
		return;
	}
	if (i >= 0) {
		if (winat(e->x, e->y) != i)
			return;
		if (wins[i].area == Shown && inbox(closebox(&wins[i]), e->x, e->y))
			closewindow(i);
		else
			go(i);
	} else if (i <= -3) {
		t = -3 - i;
		if (t != tileat(e->x, e->y))
			return;
		if (tiles[t].removable && inbox(tileclosebox(&tiles[t]), e->x, e->y)) {
			removeworkspace(tiles[t].tag);
		} else if (tiles[t].plus) {
			/* "+" adds one and stays open, as macOS's does. */
			setcount(MAX(count_, tiles[t].tag + 1));
			relayout();
		} else {
			view(tiles[t].tag);
		}
	} else if (i == -2 && winat(e->x, e->y) < 0 && tileat(e->x, e->y) < 0) {
		beginclose();
	}
}

/* The nearest window that way from the one selected. */
static void
step(int dx, int dy)
{
	int i, best = -1;
	double cx, cy, d, bestd = 1e18, x, y;
	Win *s;

	if (selected < 0 || selected >= nwins || wins[selected].area != Shown) {
		for (i = nwins - 1; i >= 0 && best < 0; i--)
			if (wins[i].area == Shown)
				best = i;
		selected = best;
		return;
	}
	s = &wins[selected];
	cx = s->to.x + s->to.w / 2;
	cy = s->to.y + s->to.h / 2;
	for (i = 0; i < nwins; i++) {
		if (i == selected || wins[i].area != Shown)
			continue;
		x = wins[i].to.x + wins[i].to.w / 2 - cx;
		y = wins[i].to.y + wins[i].to.h / 2 - cy;
		if ((dx && x * dx <= 0) || (dy && y * dy <= 0))
			continue;
		d = dx ? fabs(x) + 2 * fabs(y) : fabs(y) + 2 * fabs(x);
		if (d < bestd) {
			bestd = d;
			best = i;
		}
	}
	if (best >= 0)
		selected = best;
}

static void
cycle(int by)
{
	int order[MAXWIN], n = 0, i, at = 0;

	for (i = 0; i < nwins; i++)
		if (wins[i].area == Shown)
			order[n++] = i;
	if (!n)
		return;
	qsort(order, n, sizeof *order, byplace);
	for (i = 0; i < n; i++)
		if (order[i] == selected)
			at = i;
	selected = order[(at + by + n) % n];
}

static void
key(XKeyEvent *e)
{
	KeySym ks = XLookupKeysym(e, 0);

	if (closing)
		return;
	if (ks == XK_Escape || ks == XF86XK_LaunchA || ks == XK_F3) {
		beginclose();
		return;
	}
	if (ks >= XK_1 && ks <= XK_9) {
		if ((int)(ks - XK_1) < ndesk)
			view(ks - XK_1);
		return;
	}
	keyboard_ = 1;
	switch (ks) {
	case XK_Left: case XK_h: step(-1, 0); break;
	case XK_Right: case XK_l: step(1, 0); break;
	case XK_Up: case XK_k: step(0, -1); break;
	case XK_Down: case XK_j: step(0, 1); break;
	case XK_Tab: cycle(e->state & ShiftMask ? -1 : 1); break;
	case XK_ISO_Left_Tab: cycle(-1); break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (selected >= 0 && wins[selected].area != Off)
			go(selected);
		else
			beginclose();
		return;
	case XK_Delete: case XK_BackSpace:
		if (selected >= 0 && wins[selected].area == Shown)
			closewindow(selected);
		break;
	}
	dirty = 1;
}

/* ---------------------------------------------------------------------- main */

static int
grab(void)
{
	int i, keyboard = 0, ptr = 0;

	for (i = 0; i < 100 && !(keyboard && ptr); i++) {
		if (!keyboard)
			keyboard = XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
		if (!ptr)
			ptr = XGrabPointer(dpy, win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
			                   GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess;
		if (!(keyboard && ptr))
			usleep(10000);
	}
	return keyboard && ptr;
}

static void
event(XEvent *ev)
{
	int i;

	if (ev->type == damagebase + XDamageNotify) {
		XDamageNotifyEvent *de = (XDamageNotifyEvent *)ev;

		XDamageSubtract(dpy, de->damage, None, None);
		if ((i = find(de->drawable)) >= 0)
			wins[i].bknown = 0;   /* focus may have recoloured its border */
		dirty = 1;
		return;
	}
	switch (ev->type) {
	case Expose:
		dirty = 1;
		break;
	case KeyPress:
		key(&ev->xkey);
		break;
	case ButtonPress:
		press(&ev->xbutton);
		break;
	case ButtonRelease:
		release(&ev->xbutton);
		break;
	case MotionNotify:
		pointer(ev->xmotion.x, ev->xmotion.y);
		break;
	case ConfigureNotify:
		if ((i = find(ev->xconfigure.window)) >= 0) {
			freepix(&wins[i]);   /* a new size is a new pixmap */
			dirty = 1;
		}
		break;
	case UnmapNotify:
	case DestroyNotify:
		if ((i = find(ev->xany.window)) >= 0)
			freepix(&wins[i]);
		break;
	case PropertyNotify:
		if (closing)
			break;
		if (ev->xproperty.window == root ? (ev->xproperty.atom == a_stacking || ev->xproperty.atom == a_current ||
		                                    ev->xproperty.atom == a_barstate || ev->xproperty.atom == a_workspaces)
		    : (ev->xproperty.atom == a_desktop || ev->xproperty.atom == a_state || ev->xproperty.atom == a_geometry)) {
			reload();
			relayout();
		} else if (ev->xproperty.atom == a_name || ev->xproperty.atom == XA_WM_NAME) {
			if ((i = find(ev->xproperty.window)) >= 0) {
				free(wins[i].title);
				wins[i].title = windowtitle(wins[i].id);
				dirty = 1;
			}
		}
		break;
	case ClientMessage:
		if (ev->xclient.message_type == a_mission)
			beginclose();   /* opened again: the key, the gesture or the dock */
		break;
	}
}

int
main(int argc, char *argv[])
{
	XSetWindowAttributes wa = { 0 };
	XineramaScreenInfo *info;
	XEvent ev;
	Atom sel, type, dialog;
	Window owner;
	struct pollfd pfd;
	char name[64];
	int n, i, timeout, composite, cerr;
	long *bar;
	unsigned long nbar;

	if (argc > 1) {
		fputs("usage: devos-mission\n", stderr);
		return 2;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-mission: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	a_mission = XInternAtom(dpy, "_DEVOS_MISSION", False);
	snprintf(name, sizeof name, "_DEVOS_MISSION_S%d", screen);
	sel = XInternAtom(dpy, name, False);

	/* Open already: this asks it to close. */
	if ((owner = XGetSelectionOwner(dpy, sel)) != None) {
		ev.xclient = (XClientMessageEvent){ .type = ClientMessage, .window = owner,
		                                    .message_type = a_mission, .format = 32 };
		XSendEvent(dpy, owner, False, NoEventMask, &ev);
		XCloseDisplay(dpy);
		return 0;
	}
	if (!XCompositeQueryExtension(dpy, &composite, &cerr) ||
	    !XDamageQueryExtension(dpy, &damagebase, &damageerror)) {
		fputs("devos-mission: needs the Composite and Damage extensions\n", stderr);
		return 1;
	}
	XSetErrorHandler(ignore);
	a_stacking = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
	a_current = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
	a_ndesk = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
	a_desktop = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
	a_state = XInternAtom(dpy, "_NET_WM_STATE", False);
	a_hidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
	a_skiptaskbar = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
	a_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
	a_close = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
	a_name = XInternAtom(dpy, "_NET_WM_NAME", False);
	a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	a_geometry = XInternAtom(dpy, "_DEVOS_CLIENT_GEOMETRY", False);
	a_barstate = XInternAtom(dpy, "_DEVOS_BAR_STATE", False);
	a_rootpmap = XInternAtom(dpy, "_XROOTPMAP_ID", False);
	a_workspaces = XInternAtom(dpy, "_DEVOS_WORKSPACES", False);

	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	monx = mony = 0, monw = sw, monh = sh;
	if (XineramaIsActive(dpy) && (info = XineramaQueryScreens(dpy, &n))) {
		monx = info[0].x_org, mony = info[0].y_org, monw = info[0].width, monh = info[0].height;
		XFree(info);
	}
	/* Below the bar, which stays in view. */
	bar = cardinals(root, a_barstate, &nbar);
	winx = monx;
	winy = mony + (!bar || !nbar || bar[0] ? barheight : 0);
	if (bar)
		XFree(bar);
	winw = monw;
	winh = monh - (winy - mony);
	loadcolors();

	/* Every window's picture is kept off screen while we're open, with or
	 * without a compositor. */
	XCompositeRedirectSubwindows(dpy, root, CompositeRedirectAutomatic);

	wa.override_redirect = True;
	wa.background_pixmap = None;
	wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
	win = XCreateWindow(dpy, root, winx, winy, winw, winh, 0, CopyFromParent, InputOutput, CopyFromParent,
	                    CWOverrideRedirect | CWBackPixmap | CWEventMask, &wa);
	XStoreName(dpy, win, "devos-mission");
	XSetClassHint(dpy, win, &(XClassHint){ "devos-mission", "devos-mission" });
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	XChangeProperty(dpy, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&dialog, 1);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	XSetSelectionOwner(dpy, sel, win, CurrentTime);
	XSelectInput(dpy, root, PropertyChangeMask);

	buf = XCreatePixmap(dpy, win, winw, winh, DefaultDepth(dpy, screen));
	bufsurf = cairo_xlib_surface_create(dpy, buf, DefaultVisual(dpy, screen), winw, winh);
	gc = XCreateGC(dpy, buf, 0, NULL);
	loadwallpaper();
	loadmodel();
	layout();

	/* It opens from the screen as it is: each window where it stands. */
	for (i = 0; i < nwins; i++) {
		wins[i].from = wins[i].area == Shown ? wins[i].home : wins[i].to;
		wins[i].now = wins[i].from;
		if (wins[i].id == (Window)cardinal(root, a_active, 0) && wins[i].area == Shown)
			selected = i;
	}
	shown = 0;
	draw();
	XMapRaised(dpy, win);
	if (!grab()) {
		fputs("devos-mission: couldn't take the keyboard and pointer\n", stderr);
		return 1;
	}
	animate(openms, 1);

	pfd.fd = ConnectionNumber(dpy);
	pfd.events = POLLIN;
	for (;;) {
		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			event(&ev);
		}
		timeout = -1;
		if (animating || dirty) {
			long long since = (now() - lastdraw) / 1000;

			if (since >= 16) {
				draw();
				if (!animating && closing)
					finish();
				timeout = animating ? 16 : -1;
			} else {
				timeout = 16 - since;
			}
		}
		poll(&pfd, 1, timeout);
	}
}
