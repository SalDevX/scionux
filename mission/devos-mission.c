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
 * Layout mode (E, or Edit layout beside the workspaces) draws the workspace's
 * zones for dwm's zones layout ([#]): pick a preset (1 to 9) or one of dwm's
 * own layouts, split a zone side by side (S) or stacked (V), remove one (X),
 * drag the dividers between them, and drag windows into them (Shift + arrows
 * moves the one selected). Every change is dwm's at once: the zones go on the
 * root as _DEVOS_ZONES, each window's as _DEVOS_ZONE, the layout is set with
 * _DEVOS_SET_LAYOUT, and the trees are kept in ~/.local/state/devos/zones,
 * which --restore puts back on the root at login.
 *
 * Everything it knows comes from dwm (dwm/config.h): _NET_CLIENT_LIST_STACKING,
 * _NET_CURRENT_DESKTOP, each window's _NET_WM_DESKTOP, _NET_WM_STATE (hidden
 * is minimized, skip-taskbar is left out) and _DEVOS_CLIENT_GEOMETRY (where
 * dwm lays it out: windows on hidden tags are parked off the screen). It asks
 * dwm with _NET_ACTIVE_WINDOW (source 2), _NET_CURRENT_DESKTOP, _NET_WM_DESKTOP
 * and _NET_CLOSE_WINDOW. The pictures are the windows' own composite pixmaps,
 * redrawn when X Damage says a window changed; nothing polls.
 *
 * Under dwl (WAYLAND_DISPLAY set) it is an overlay layer surface below the
 * bar holding the keyboard. The windows are dwl's snapshot, the runtime
 * folder's "windows", written when it sends "windows" on dwl's request FIFO
 * (asked again when the compositor's window list or dwl's state changes);
 * the pictures come from ext-image-copy-capture (dv_wcapture), the content
 * without dwl's border; the requests are view, cycle (going to a window),
 * send and close. The wallpaper is devos-background's file. Layout mode is
 * dwm's alone (dwl has no zones layout), and a second run asks this one to
 * close through the folder's "mission-request" FIFO.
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
#include <sys/stat.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdarg.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "devos.h"
#include "config.h"

#define LENGTH(a) (sizeof (a) / sizeof (a)[0])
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
	char tid[64];              /* Wayland: the compositor's identifier for it */
	DvWcapture *cap;           /* Wayland: its pictures, w->surf the last one */
	char *capkey;              /* the capture's way back to it: its identifier */
	int znode;                 /* Layout mode: the zone it's in, a leaf of the tree; -1 not known */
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

static DvTheme theme;

/* Wayland: the surface, dwl's state, the fade on leaving (picom's opacity on
 * X), and the identifiers' stand-in X ids, so the rest works on ids alike */
static DvWl *wl;
static DvWsurface *wsurf;
static int runfd = -1, reqfd = -1, outw, outh;
static double fadealpha = 1;
static struct { char tid[64]; Window id; } idmap[MAXWIN * 4];
static int nidmap;
static Window nextid = 1;

static Atom a_workspaces;
static int count_ = 5;             /* workspaces there are, as the bar shows them */
static int hovertileclose;
static Atom a_stacking, a_current, a_ndesk, a_desktop, a_state, a_hidden, a_skiptaskbar, a_active,
            a_close, a_name, a_utf8, a_geometry, a_barstate, a_rootpmap, a_mission, a_opacity,
            a_zones, a_zone, a_setlayout, a_layout, a_swap;

static Win wins[MAXWIN];
static int nwins, cur, ndesk = 9;
static Tile tiles[MAXTAGS];
static int ntiles;
/* Each workspace's picture, drawn on the server once and again only when one
 * of its windows changes: shrinking a window this far with a good filter is
 * done in memory, too slow to do for every tile on every frame. */
static cairo_surface_t *tilepics[MAXTAGS];
static unsigned long tilestale = ~0ul;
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
static long long leaving;          /* when the fade off a workspace just picked began */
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
loadcolors(void)
{
	dv_themedefaults(&theme);
	dv_themeload(&theme);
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



static PangoLayout *
text(cairo_t *cr, const char *s, int px, PangoWeight weight, int maxw)
{
	PangoLayout *l = dv_text(cr, font, s, px, weight);

	if (maxw > 0) {
		pango_layout_set_width(l, maxw * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	}
	return l;
}

/* --------------------------------------------------------------- wallpaper */


/* The desktop's wallpaper is the root's pixmap (feh sets _XROOTPMAP_ID). A
 * small copy of it, blurred as the lock's is, lies behind the overview. */
static void blurwallpaper(void);

/* Under Wayland: devos-background's file, filling the output as swaybg
 * -m fill does, then blurred as on X. */
static void
wloadwallpaper(void)
{
	char *path = NULL;
	cairo_surface_t *img;
	cairo_t *cr;
	double k;
	int iw, ih;

	if (!g_spawn_command_line_sync("devos-background current", &path, NULL, NULL, NULL) || !path)
		return;
	g_strstrip(path);
	img = *path ? dv_image(path, monw * dv_wscale(wsurf), monh * dv_wscale(wsurf)) : NULL;
	g_free(path);
	if (!img)
		return;
	iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
	k = fmax((double)monw / iw, (double)monh / ih);
	wallsurf = dv_scaledimage(CAIRO_FORMAT_RGB24, monw, monh, dv_wscale(wsurf));
	cr = cairo_create(wallsurf);
	cairo_translate(cr, (monw - iw * k) / 2, (monh - ih * k) / 2);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, img, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(img);
	blurwallpaper();
}

static void
loadwallpaper(void)
{
	Pixmap pm = (Pixmap)cardinal(root, a_rootpmap, 0);
	Window r;
	int x, y;
	unsigned int w, h, b, d;

	if (!pm || !XGetGeometry(dpy, pm, &r, &x, &y, &w, &h, &b, &d) || (int)d != DefaultDepth(dpy, screen))
		return;
	wallsurf = cairo_xlib_surface_create(dpy, pm, DefaultVisual(dpy, screen), w, h);
	blurwallpaper();
}

/* The wallpaper, small, blurred and scaled up again once. */
static void
blurwallpaper(void)
{
	int cw = (monw + blurshrink - 1) / blurshrink, ch = (monh + blurshrink - 1) / blurshrink, i;
	cairo_surface_t *mid, *small;
	cairo_t *cr;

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
		dv_boxblur(cairo_image_surface_get_data(small), cw, ch, cairo_image_surface_get_stride(small), 2);
	cairo_surface_mark_dirty(small);

	/* Back on the server, scaled up there once: each frame only fades it in. */
	blursurf = cairo_surface_create_similar(bufsurf, CAIRO_CONTENT_COLOR, monw, monh);
	cr = cairo_create(blursurf);
	cairo_scale(cr, (double)monw / cw, (double)monh / ch);
	cairo_set_source_surface(cr, small, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); /* no dark edge */
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(small);
}

/* ------------------------------------------------------------------ windows */

static void
freepix(Win *w)
{
	if (wl) { /* the capture's own picture */
		w->surf = NULL;
		return;
	}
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
	if (w->cap)
		dv_wcapturestop(w->cap);
	free(w->capkey);
	if (w->damage)
		XDamageDestroy(dpy, w->damage);
	free(w->title);
	memset(w, 0, sizeof *w);
}

/* A workspace's picture is out of date: a window on it (desk, or -1 for
 * every one) changed. */
static void
staletile(int desk)
{
	tilestale |= desk >= 0 && desk < MAXTAGS ? 1ul << desk : ~0ul;
}

/* The window's picture: its composite pixmap, named again after a resize. */
static int findtid(const char *tid);

/* A new picture of a window, from its capture. */
static void
picready(cairo_surface_t *pic, void *data)
{
	int i = findtid(data), k;

	if (i < 0)
		return;
	/* in the window's buffer pixels: at the output's scale, its size in
	 * the compositor's units is that much smaller */
	k = dv_wscale(wsurf);
	cairo_surface_set_device_scale(pic, k, k);
	wins[i].surf = pic;
	wins[i].pw = cairo_image_surface_get_width(pic) / k;
	wins[i].ph = cairo_image_surface_get_height(pic) / k;
	staletile(wins[i].desk);
	dirty = 1;
}

static void
ensurepix(Win *w)
{
	XWindowAttributes wa;

	if (wl) {
		if (!w->cap && *w->tid) {
			w->capkey = strdup(w->tid);
			w->cap = dv_wcapture(wl, w->tid, picready, w->capkey);
		}
		return;
	}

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

/* The border's colour, as dwm painted it (the theme.accent on the focused window):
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
	Win old[MAXWIN], *w, was;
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
		was = *w;
		w->desk = (int)(unsigned int)cardinal(id, a_desktop, 0);
		if ((unsigned int)cardinal(id, a_desktop, 0) == 0xFFFFFFFFu)
			w->desk = -1;
		w->hidden = hasstate(id, a_hidden);
		w->home = homeof(id);
		/* the workspaces it left and came to are drawn again; the rest keep */
		if (!found || was.desk != w->desk || was.hidden != w->hidden ||
		    memcmp(&was.home, &w->home, sizeof w->home)) {
			staletile(was.desk);
			staletile(w->desk);
		}
	}
	if (list)
		XFree(list);
	for (j = 0; j < nold; j++)
		if (old[j].id) {
			staletile(old[j].desk);
			forget(&old[j]);
		}
	cur = (int)cardinal(root, a_current, 0);
	ndesk = MAX(1, MIN(MAXTAGS, (int)cardinal(root, a_ndesk, 9)));
	if (selected >= nwins)
		selected = -1;
}

/* The stand-in id for a compositor identifier, the same each time. */
static Window
idof(const char *tid)
{
	int i;

	for (i = 0; i < nidmap; i++)
		if (!strcmp(idmap[i].tid, tid))
			return idmap[i].id;
	if (nidmap == (int)LENGTH(idmap))
		nidmap = 0; /* reused from the start: long gone by then */
	snprintf(idmap[nidmap].tid, sizeof idmap[nidmap].tid, "%s", tid);
	idmap[nidmap].id = nextid++;
	return idmap[nidmap++].id;
}

static int
lowbit(unsigned long m)
{
	int i;

	for (i = 0; i < MAXTAGS; i++)
		if (m & 1ul << i)
			return i;
	return 0;
}

/* dwl's snapshot (the runtime folder's "windows"), bottom to top, keeping
 * what's known of those already seen. */
static void
wloadmodel(void)
{
	Win old[MAXWIN], *w, was;
	char *text = malloc(1 << 17), *line, *next, *f[6];
	unsigned long view = 1, tags;
	int nold = nwins, j, k, found, mx = 0, my = 0, mw2, mh2, x, y, ww, hh, bw;
	Window id;

	if (!text)
		return;
	if (dv_runread("windows", text, 1 << 17) < 0)
		*text = '\0';
	memcpy(old, wins, sizeof wins);
	memset(wins, 0, sizeof wins);
	nwins = 0;
	for (line = text; line && *line; line = next) {
		if ((next = strchr(line, '\n')))
			*next++ = '\0';
		if (sscanf(line, "view %lu", &view) == 1 || sscanf(line, "monitor %d %d %d %d", &mx, &my, &mw2, &mh2) == 4)
			continue;
		for (k = 0, f[0] = line; k < 5 && f[k]; k++)
			if ((f[k + 1] = strchr(f[k], '\t')))
				*f[k + 1]++ = '\0';
		if (k < 5 || !f[5] || nwins == MAXWIN || sscanf(f[2], "%d %d %d %d", &x, &y, &ww, &hh) != 4)
			continue;
		tags = strtoul(f[1], NULL, 10);
		bw = atoi(f[3]);
		id = idof(f[0]);
		w = &wins[nwins++];
		for (found = 0, j = 0; j < nold; j++)
			if (old[j].id == id) {
				*w = old[j];
				old[j].id = None;
				found = 1;
				break;
			}
		w->id = id;
		snprintf(w->tid, sizeof w->tid, "%s", f[0]);
		free(w->title);
		w->title = strdup(f[5]);
		was = *w;
		w->desk = (tags & 0x1ff) == 0x1ff ? -1 : lowbit(tags);
		w->hidden = 0;
		/* the picture is the content alone: dwl's border isn't in it */
		w->home = (Box){ x - mx + bw - winx, y - my + bw - winy, ww - 2 * bw, hh - 2 * bw };
		w->bw = 0;
		if (!found || was.desk != w->desk || memcmp(&was.home, &w->home, sizeof w->home)) {
			staletile(was.desk);
			staletile(w->desk);
		}
	}
	free(text);
	for (j = 0; j < nold; j++)
		if (old[j].id) {
			staletile(old[j].desk);
			forget(&old[j]);
		}
	cur = lowbit(view);
	ndesk = 9;
	if (selected >= nwins)
		selected = -1;
}

static int
findtid(const char *tid)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (!strcmp(wins[i].tid, tid))
			return i;
	return -1;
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

	if (wl)
		wloadmodel();
	else
		loadmodel();
	hover = h ? find(h) : -1;
	selected = s ? find(s) : -1;
	if (pressed >= 0 && (pressed = find(p)) < 0)
		dragging = 0, pressed = -1;
}

/* -------------------------------------------------------------- zone trees */

/* Layout mode edits a workspace's zones as a tree: a zone is a leaf, and a
 * split divides its box side by side (Across) or stacked (Down) at r. The
 * leaves in order are dwm's zones 0, 1, 2…; dwm gets their boxes in
 * _DEVOS_ZONES and each window its zone's number in _DEVOS_ZONE. Nodes keep
 * their place in the array while edited, so a window's znode stays good
 * through splits and removals. */
#define MAXNODE 64
#define MAXZONE 16   /* dwm's MAXZONES */
#define DWMTAGS 9    /* dwm's tags, each with its zones in _DEVOS_ZONES */

enum { Free, Leaf, Across, Down };

typedef struct { int kind, a, b, parent; double r; } Node;
typedef struct { Node n[MAXNODE]; int root; } Tree;

static char *trees[DWMTAGS];       /* each workspace's tree, as written */
static char ltsym[16];             /* dwm's layout, _DEVOS_LAYOUT */
static Tree edit_;                 /* the one in view, being edited */
static int edittag = -1;
static Box ebox[MAXNODE];          /* each node's box, 0 to 1 */

static int
newnode(Tree *t)
{
	int i;

	for (i = 0; i < MAXNODE; i++)
		if (t->n[i].kind == Free) {
			t->n[i] = (Node){ Leaf, -1, -1, -1, 0.5 };
			return i;
		}
	return -1;
}

static int
parsenode(Tree *t, const char **s, int parent, int depth)
{
	char tok[16];
	int i, len;

	while (**s == ' ')
		(*s)++;
	if (depth > 24 || sscanf(*s, "%15s%n", tok, &len) != 1)
		return -1;
	*s += len;
	if ((i = newnode(t)) < 0)
		return -1;
	t->n[i].parent = parent;
	if (!strcmp(tok, "L"))
		return i;
	if ((tok[0] != 'H' && tok[0] != 'V') || tok[1] < '0' || tok[1] > '9')
		return -1;
	t->n[i].kind = tok[0] == 'H' ? Across : Down;
	t->n[i].r = MAX(minratio, MIN(1 - minratio, atoi(tok + 1) / 1000.0));
	if ((t->n[i].a = parsenode(t, s, i, depth + 1)) < 0 || (t->n[i].b = parsenode(t, s, i, depth + 1)) < 0)
		return -1;
	return i;
}

static int
leaves(Tree *t, int i, int *out, int n)
{
	if (t->n[i].kind == Leaf) {
		if (out && n < MAXZONE)
			out[n] = i;
		return n + 1;
	}
	return leaves(t, t->n[i].b, out, leaves(t, t->n[i].a, out, n));
}

static int
parsetree(Tree *t, const char *s)
{
	memset(t, 0, sizeof *t);
	if (!s || (t->root = parsenode(t, &s, -1, 0)) < 0)
		return 0;
	while (*s == ' ' || *s == '\n')
		s++;
	return !*s && leaves(t, t->root, NULL, 0) <= MAXZONE;
}

static void
sernode(Tree *t, int i, GString *g)
{
	Node *n = &t->n[i];

	if (n->kind == Leaf) {
		g_string_append_c(g, 'L');
		return;
	}
	g_string_append_printf(g, "%c%ld ", n->kind == Across ? 'H' : 'V', lround(n->r * 1000));
	sernode(t, n->a, g);
	g_string_append_c(g, ' ');
	sernode(t, n->b, g);
}

static char *
treestring(Tree *t)
{
	GString *g = g_string_new(NULL);

	sernode(t, t->root, g);
	return g_string_free(g, FALSE);
}

static void
treeboxes(Tree *t, int i, Box b, Box *out)
{
	Node *n = &t->n[i];
	double k;

	out[i] = b;
	if (n->kind == Leaf)
		return;
	if (n->kind == Across) {
		k = b.w * n->r;
		treeboxes(t, n->a, (Box){ b.x, b.y, k, b.h }, out);
		treeboxes(t, n->b, (Box){ b.x + k, b.y, b.w - k, b.h }, out);
	} else {
		k = b.h * n->r;
		treeboxes(t, n->a, (Box){ b.x, b.y, b.w, k }, out);
		treeboxes(t, n->b, (Box){ b.x, b.y + k, b.w, b.h - k }, out);
	}
}

static int
firstleaf(Tree *t, int i)
{
	while (t->n[i].kind != Leaf)
		i = t->n[i].a;
	return i;
}

/* Every workspace's zones on the root, for dwm, as its readzones() takes
 * them: per tag a count, then x, y, width and height in ten-thousandths. */
static void
writezones(void)
{
	long v[DWMTAGS * (1 + 4 * MAXZONE)];
	int n = 0, t, k, z, lv[MAXZONE];
	Box bx[MAXNODE];
	Tree tr;

	for (t = 0; t < DWMTAGS; t++) {
		if (!trees[t] || !parsetree(&tr, trees[t])) {
			v[n++] = 0;
			continue;
		}
		z = leaves(&tr, tr.root, lv, 0);
		treeboxes(&tr, tr.root, (Box){ 0, 0, 1, 1 }, bx);
		v[n++] = z;
		for (k = 0; k < z; k++) {
			Box b = bx[lv[k]];
			long x0 = lround(b.x * 10000), y0 = lround(b.y * 10000);

			v[n++] = x0;
			v[n++] = y0;
			v[n++] = lround((b.x + b.w) * 10000) - x0;
			v[n++] = lround((b.y + b.h) * 10000) - y0;
		}
	}
	XChangeProperty(dpy, root, a_zones, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)v, n);
	XFlush(dpy);
}

static char *
zonesfile(void)
{
	return g_build_filename(g_get_user_state_dir(), "devos", "zones", NULL);
}

/* ~/.local/state/devos/zones: a line per workspace drawn, "<tag> <tree>". */
static void
loadtrees(void)
{
	char *path = zonesfile(), *data = NULL, **lines, *sp;
	int i, t;
	Tree tr;

	if (g_file_get_contents(path, &data, NULL, NULL)) {
		lines = g_strsplit(data, "\n", -1);
		for (i = 0; lines[i]; i++)
			if ((sp = strchr(lines[i], ' ')) && sscanf(lines[i], "%d", &t) == 1 && t >= 0 && t < DWMTAGS &&
			    parsetree(&tr, sp + 1)) {
				g_free(trees[t]);
				trees[t] = g_strdup(sp + 1);
			}
		g_strfreev(lines);
		g_free(data);
	}
	g_free(path);
}

static void
savetrees(void)
{
	char *path = zonesfile(), *dir = g_path_get_dirname(path);
	GString *g = g_string_new(NULL);
	int t;

	for (t = 0; t < DWMTAGS; t++)
		if (trees[t])
			g_string_append_printf(g, "%d %s\n", t, trees[t]);
	g_mkdir_with_parents(dir, 0755);
	g_file_set_contents(path, g->str, -1, NULL);
	g_string_free(g, TRUE);
	g_free(dir);
	g_free(path);
}

/* dwm's layout, by its symbol. */
static void
readlayout(void)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = NULL;

	ltsym[0] = 0;
	if (XGetWindowProperty(dpy, root, a_layout, 0, 4, False, a_utf8, &type, &format, &n, &after, &data) == Success &&
	    data)
		snprintf(ltsym, sizeof ltsym, "%s", (char *)data);
	if (data)
		XFree(data);
}

/* Layout mode's state. */
static int editing;
static Box editbtn, canvas, hintbox;
static double ck;                  /* the canvas's scale: canvas px per screen px */
typedef struct { Box b; int preset, builtin; } Chip;   /* -1 where it isn't one */
static Chip chips[32];
static int nchips;
static int hovereditbtn, hoverchip = -1, hoverzone = -1, hoverzbtn, hoverdiv = -1;
static int pressedchip = -1, pressedzone = -1, pressedzbtn, pressededit, divdrag = -1;
static Cursor arrowcursor, hcursor, vcursor;
static int edithover(int x, int y);
static Box dividerbox(int i, int grab);
static Box zonebtnbox(int z, int which);
static int zonebtns(int z);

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
	long *state = wl ? NULL : cardinals(root, a_barstate, &n);
	int i, plus = -1;
	double total, x, room;

	if (state && n >= 4)
		used = (unsigned long)state[1] | (unsigned long)state[2] | (unsigned long)state[3];
	if (state)
		XFree(state);
	if (wl) { /* dwl's state, as the bar reads it */
		char buf[256];
		unsigned long on, occ, urg, view;

		if (dv_runread("bar", buf, sizeof buf) >= 0 && sscanf(buf, "%lu %lu %lu %lu", &on, &occ, &urg, &view) == 4)
			used = occ | urg | view;
	}
	for (i = 0; i < nwins; i++)   /* as dwm counts them, should the state lag */
		if (!wins[i].hidden && wins[i].desk >= 0 && wins[i].desk < MAXTAGS)
			used |= 1ul << wins[i].desk;
	used |= 1ul << cur;
	if (wl) { /* the count as it was saved; dwl's bar doesn't follow it yet */
		char *path = g_build_filename(g_get_user_state_dir(), "devos", "workspaces", NULL), *t = NULL;

		count_ = mintags;
		if (g_file_get_contents(path, &t, NULL, NULL))
			count_ = MAX(mintags, MIN(ndesk, atoi(t)));
		g_free(t);
		g_free(path);
	} else {
		count_ = MAX(mintags, MIN(ndesk, (int)cardinal(root, a_workspaces, mintags)));
	}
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
	room = winw - 2 * margin - 2 * (editbtnw + tilegap);   /* the Edit layout button on the right */
	if (total > room) {   /* many in use: smaller, to fit */
		tilew = floor((room - (ntiles - 1) * tilegap) / (double)ntiles);
		tileh = round(tilew * monh / monw);
		total = ntiles * tilew + (ntiles - 1) * tilegap;
	}
	x = round((winw - total) / 2);
	for (i = 0; i < ntiles; i++, x += tilew + tilegap)
		tiles[i].b = (Box){ x, stripmargin, tilew, tileh };
	stripbottom = stripmargin + tileh + labelgap + labelsize + 4;
	editbtn = (Box){ winw - margin - editbtnw, stripmargin + round((tileh - pillh) / 2), editbtnw, pillh };
	if (wl)
		editbtn = (Box){ -1, -1, 0, 0 }; /* layout mode is dwm's */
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

/* A zone's box on the canvas: where dwm puts it, gaps and all, scaled. */
static Box
zonepx(Box z)
{
	double g = zonegap * ck, ax = canvas.x + g, ay = canvas.y + g, aw = canvas.w - 2 * g, ah = canvas.h - 2 * g;
	double x0 = ax + aw * z.x, x1 = ax + aw * (z.x + z.w), y0 = ay + ah * z.y, y1 = ay + ah * (z.y + z.h);

	if (z.x > 1e-6)
		x0 += g / 2;
	if (z.x + z.w < 1 - 1e-6)
		x1 -= g / 2;
	if (z.y > 1e-6)
		y0 += g / 2;
	if (z.y + z.h < 1 - 1e-6)
		y1 -= g / 2;
	return (Box){ x0, y0, MAX(1, x1 - x0), MAX(1, y1 - y0) };
}

static int
zoneat(double x, double y)
{
	int lv[MAXZONE], n = MIN(MAXZONE, leaves(&edit_, edit_.root, lv, 0)), k;

	for (k = 0; k < n; k++)
		if (inbox(zonepx(ebox[lv[k]]), x, y))
			return lv[k];
	return -1;
}

static int
onworkspace(Win *w)
{
	return !w->hidden && (w->desk == cur || w->desk == -1);
}

/* The zone a window is in now: the one under its middle, where dwm has it. */
static int
inferzone(Win *w)
{
	int lv[MAXZONE], n = MIN(MAXZONE, leaves(&edit_, edit_.root, lv, 0)), k;
	double cx = (w->home.x + w->home.w / 2) / winw, cy = (w->home.y + w->home.h / 2) / winh;

	for (k = 0; k < n; k++) {
		Box b = ebox[lv[k]];

		if (cx >= b.x && cx < b.x + b.w && cy >= b.y && cy < b.y + b.h)
			return lv[k];
	}
	return lv[0];
}

/* The workspace in view's tree, or the default for one never drawn. */
static void
loadedit(void)
{
	int i;

	if (cur < 0 || cur >= DWMTAGS || !parsetree(&edit_, trees[cur]))
		parsetree(&edit_, defaulttree);
	edittag = cur;
	treeboxes(&edit_, edit_.root, (Box){ 0, 0, 1, 1 }, ebox);
	for (i = 0; i < nwins; i++)
		wins[i].znode = -1;
}

/* Layout mode: the presets and dwm's layouts in a row under the workspaces,
 * then the screen's working area as a canvas with the zones on it, and each
 * window filling its zone (its share of it) as dwm will lay it out. */
static void
layoutedit(void)
{
	cairo_t *cr = cairo_create(bufsurf);
	int i, j, m, cnt[MAXNODE] = { 0 }, at[MAXNODE] = { 0 }, tw, th;
	double x, total = 0, top, bottom, aw, ah, s, g, p;
	PangoLayout *l;
	Box z;

	if (edittag != cur)
		loadedit();
	nchips = 0;
	for (i = 0; i < (int)LENGTH(presets) && nchips < 32; i++)
		chips[nchips++] = (Chip){ { 0, 0, chipw, chiph }, i, -1 };
	for (i = 0; i < (int)LENGTH(builtins) && nchips < 32; i++) {
		l = text(cr, builtins[i].name, titlesize, PANGO_WEIGHT_NORMAL, 0);
		pango_layout_get_pixel_size(l, &tw, &th);
		g_object_unref(l);
		chips[nchips++] = (Chip){ { 0, 0, tw + 2 * pillpad, chiph }, -1, i };
	}
	cairo_destroy(cr);
	for (i = 0; i < nchips; i++)
		total += chips[i].b.w + (i ? chipgap : 0);
	total += 2 * chipgap;   /* between the presets and dwm's own */
	x = round((winw - total) / 2);
	for (i = 0; i < nchips; i++) {
		if (i == (int)LENGTH(presets))
			x += 2 * chipgap;
		chips[i].b.x = x;
		chips[i].b.y = stripbottom + toolgap;
		x += chips[i].b.w + chipgap;
	}

	top = stripbottom + toolgap + chiph + 18;
	bottom = winh - margin / 2.0 - labelsize - 14;
	hintbox = (Box){ margin, bottom + 10, winw - 2 * margin, labelsize + 6 };
	aw = winw - 2 * margin;
	ah = bottom - top;
	s = MIN(aw / winw, ah / winh);
	canvas = (Box){ round((winw - winw * s) / 2), round(top + (ah - winh * s) / 2), round(winw * s), round(winh * s) };
	ck = s;
	treeboxes(&edit_, edit_.root, (Box){ 0, 0, 1, 1 }, ebox);

	nshown = 0;
	for (i = 0; i < nwins; i++) {
		Win *w = &wins[i];

		if (!onworkspace(w))
			continue;
		if (w->znode < 0 || w->znode >= MAXNODE || edit_.n[w->znode].kind != Leaf)
			w->znode = inferzone(w);
		cnt[w->znode]++;
		nshown++;
	}
	g = zonegap * ck;
	for (i = 0; i < nwins; i++) {
		Win *w = &wins[i];

		if (!onworkspace(w))
			continue;
		z = zonepx(ebox[w->znode]);
		m = cnt[w->znode];
		j = at[w->znode]++;
		/* sharing as dwm does: side by side in a wide zone, stacked in a tall one */
		if (z.w >= z.h) {
			p = (z.w - g * (m - 1)) / m;
			z = (Box){ z.x + j * (p + g), z.y, p, z.h };
		} else {
			p = (z.h - g * (m - 1)) / m;
			z = (Box){ z.x, z.y + j * (p + g), z.w, p };
		}
		w->area = Shown;
		w->to = (Box){ round(z.x), round(z.y), round(z.w), round(z.h) };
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
	if (editing) {
		layoutedit();
		return;
	}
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
	dv_roundrect(cr, b.x, b.y, b.w, b.h, r);
	cairo_clip(cr);
	if (w->surf) {
		cairo_translate(cr, b.x, b.y);
		cairo_scale(cr, b.w / w->pw, b.h / w->ph);
		cairo_set_source_surface(cr, w->surf, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint_with_alpha(cr, alpha);
	} else {
		dv_rgba(cr, theme.bg, alpha);
		cairo_paint(cr);
	}
	cairo_restore(cr);

	/* Cutting the corners cut the border off them: draw it back along the
	 * curve, as picom does on screen. */
	if (w->surf && w->bw > 0) {
		bordercolor(w);
		lw = w->bw * b.w / w->pw;
		dv_roundrect(cr, b.x + lw / 2, b.y + lw / 2, b.w - lw, b.h - lw, MAX(0.5, r - lw / 2));
		dv_rgba(cr, w->bcolor, alpha);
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
		dv_rgba(cr, theme.bg, alpha);
		cairo_rectangle(cr, b.x, b.y, b.w, b.h);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

/* A picture's size in the units drawn in: an image's pixels over its scale. */
static int
picw(cairo_surface_t *s)
{
	double k;

	if (cairo_surface_get_type(s) == CAIRO_SURFACE_TYPE_XLIB)
		return cairo_xlib_surface_get_width(s);
	cairo_surface_get_device_scale(s, &k, &k);
	return (int)(cairo_image_surface_get_width(s) / k);
}

static int
pich(cairo_surface_t *s)
{
	double k;

	if (cairo_surface_get_type(s) == CAIRO_SURFACE_TYPE_XLIB)
		return cairo_xlib_surface_get_height(s);
	cairo_surface_get_device_scale(s, &k, &k);
	return (int)(cairo_image_surface_get_height(s) / k);
}

/* The workspace's picture, the wallpaper and its windows, drawn again if a
 * window on it changed since. */
static cairo_surface_t *
tilepic(Tile *t)
{
	cairo_surface_t **pic = &tilepics[t->tag];
	Box b = t->b;
	double k = b.w / monw;
	cairo_t *cr;
	int i;

	if (*pic && (picw(*pic) != (int)b.w || pich(*pic) != (int)b.h)) {
		cairo_surface_destroy(*pic);
		*pic = NULL;
	}
	if (*pic && !(tilestale & 1ul << t->tag))
		return *pic;
	if (!*pic)
		*pic = cairo_surface_create_similar(bufsurf, CAIRO_CONTENT_COLOR, b.w, b.h);
	cr = cairo_create(*pic);
	drawwallpaper(cr, (Box){ -monx * k, -mony * k, sw * k, sh * k }, 1);
	for (i = 0; i < nwins; i++) {
		Win *w = &wins[i];
		Box h = w->home;

		if (w->hidden || (w->desk != t->tag && w->desk != -1))
			continue;
		h = (Box){ (h.x + winx - monx) * k, (h.y + winy - mony) * k, h.w * k, h.h * k };
		drawwin(cr, w, h, 1);
	}
	cairo_destroy(cr);
	tilestale &= ~(1ul << t->tag);
	return *pic;
}

static void
drawtile(cairo_t *cr, Tile *t, int target)
{
	Box b = t->b;
	PangoLayout *l;
	char num[16];
	int tw, th, on = t->tag == cur && !t->plus, hot = hovertile == t - tiles;

	cairo_save(cr);
	dv_roundrect(cr, b.x, b.y, b.w, b.h, tileradius);
	if (t->plus) {
		dv_rgba(cr, theme.fg, hot || target ? 0.12 : 0.05);
		cairo_fill(cr);
		dv_rgba(cr, theme.fg, hot || target ? 0.9 : 0.5);
		cairo_set_line_width(cr, 2);
		cairo_move_to(cr, b.x + b.w / 2 - b.h * 0.13, b.y + b.h / 2);
		cairo_line_to(cr, b.x + b.w / 2 + b.h * 0.13, b.y + b.h / 2);
		cairo_move_to(cr, b.x + b.w / 2, b.y + b.h / 2 - b.h * 0.13);
		cairo_line_to(cr, b.x + b.w / 2, b.y + b.h / 2 + b.h * 0.13);
		cairo_stroke(cr);
	} else {
		cairo_clip(cr);
		cairo_set_source_surface(cr, tilepic(t), b.x, b.y);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR); /* moved, not scaled */
		cairo_paint(cr);
		if (target) {
			dv_rgba(cr, theme.accent, 0.18);
			cairo_paint(cr);
		}
	}
	cairo_restore(cr);

	if (on || target) {
		dv_roundrect(cr, b.x - 2, b.y - 2, b.w + 4, b.h + 4, tileradius + 2);
		dv_rgba(cr, theme.accent, 1);
		cairo_set_line_width(cr, border);
	} else {
		dv_roundrect(cr, b.x - 0.5, b.y - 0.5, b.w + 1, b.h + 1, tileradius);
		dv_rgba(cr, theme.fg, hot ? 0.5 : edgealpha);
		cairo_set_line_width(cr, 1);
	}
	cairo_stroke(cr);

	if (t->removable && hot && !dragging) {
		double cx = b.x + b.w, cy = b.y, r = tileclose / 2.0;

		cairo_new_path(cr);
		cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
		dv_rgba(cr, theme.bg, 0.96);
		cairo_fill_preserve(cr);
		if (hovertileclose)
			dv_rgba(cr, theme.accent, 1), cairo_set_line_width(cr, border);
		else
			dv_rgba(cr, theme.fg, 0.3), cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		dv_rgba(cr, theme.fg, hovertileclose ? 1 : 0.8);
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
			dv_rgba(cr, theme.accent, 1);
		else
			dv_rgba(cr, theme.fg, hot ? 0.9 : 0.55);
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

	dv_roundrect(cr, b.x - ringgap, b.y - ringgap, b.w + 2 * ringgap, b.h + 2 * ringgap, radiusof(w, b) + ringgap);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, border);
	cairo_stroke(cr);

	if (w->title && *w->title) {
		l = text(cr, w->title, titlesize, PANGO_WEIGHT_NORMAL, pillmax - 2 * pillpad);
		pango_layout_get_pixel_size(l, &tw, &th);
		pw = tw + 2 * pillpad;
		px = round(b.x + (b.w - pw) / 2);
		py = b.y + b.h + ringgap + pillgap;
		if (py + pillh > winh - 4 || editing)   /* in Layout mode, inside: the hints are below */
			py = b.y + b.h - pillh - 10;
		px = MAX(8, MIN(winw - pw - 8, px));
		dv_roundrect(cr, px, py, pw, pillh, pillh / 2.0);
		dv_rgba(cr, theme.bg, 0.94);
		cairo_fill_preserve(cr);
		dv_rgba(cr, theme.fg, 0.16);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		dv_rgba(cr, theme.fg, 1);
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
	dv_rgba(cr, theme.bg, 0.94);
	cairo_fill_preserve(cr);
	if (hoverclose)
		dv_rgba(cr, theme.accent, 1), cairo_set_line_width(cr, border);
	else
		dv_rgba(cr, theme.fg, 0.25), cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	dv_rgba(cr, theme.fg, hoverclose ? 1 : 0.75);
	cairo_set_line_width(cr, 1.6);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_move_to(cr, cx - closesize * 0.17, cy - closesize * 0.17);
	cairo_line_to(cr, cx + closesize * 0.17, cy + closesize * 0.17);
	cairo_move_to(cr, cx + closesize * 0.17, cy - closesize * 0.17);
	cairo_line_to(cr, cx - closesize * 0.17, cy + closesize * 0.17);
	cairo_stroke(cr);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
}

/* A small layout icon: the frame and its splits, as on the presets. */
static void
drawminitree(cairo_t *cr, Tree *t, Box b, int filled)
{
	Box bx[MAXNODE];
	int lv[MAXZONE], n = MIN(MAXZONE, leaves(t, t->root, lv, 0)), k;
	double g = 2;

	treeboxes(t, t->root, (Box){ 0, 0, 1, 1 }, bx);
	for (k = 0; k < n; k++) {
		Box z = bx[lv[k]];
		double x0 = b.x + b.w * z.x + (z.x > 1e-6 ? g / 2 : 0), x1 = b.x + b.w * (z.x + z.w) - (z.x + z.w < 1 - 1e-6 ? g / 2 : 0);
		double y0 = b.y + b.h * z.y + (z.y > 1e-6 ? g / 2 : 0), y1 = b.y + b.h * (z.y + z.h) - (z.y + z.h < 1 - 1e-6 ? g / 2 : 0);

		dv_roundrect(cr, x0, y0, x1 - x0, y1 - y0, 2);
		if (filled) {
			cairo_fill(cr);
		} else {
			cairo_set_line_width(cr, 1);
			cairo_stroke(cr);
		}
	}
}

static void
drawpill(cairo_t *cr, Box b, int hot, int on)
{
	dv_roundrect(cr, b.x, b.y, b.w, b.h, MIN(b.h / 2.0, 10));
	dv_rgba(cr, theme.bg, 0.94);
	cairo_fill_preserve(cr);
	if (on)
		dv_rgba(cr, theme.accent, 0.16), cairo_fill_preserve(cr);
	else if (hot)
		dv_rgba(cr, theme.fg, hoveralpha), cairo_fill_preserve(cr);
	if (on || hot)
		dv_rgba(cr, theme.accent, on ? 1 : 0.7), cairo_set_line_width(cr, on ? border : 1);
	else
		dv_rgba(cr, theme.fg, edgealpha), cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
}

/* Edit layout beside the workspaces; Done while editing. */
static void
draweditbtn(cairo_t *cr)
{
	Box b = editbtn;

	if (wl)
		return; /* layout mode is dwm's */
	PangoLayout *l;
	Tree t;
	int tw, th;
	double ix;

	drawpill(cr, b, hovereditbtn, editing);
	parsetree(&t, "H600 L V500 L L");
	l = text(cr, editing ? "Done" : "Edit layout", titlesize, PANGO_WEIGHT_NORMAL, 0);
	pango_layout_get_pixel_size(l, &tw, &th);
	ix = b.x + (b.w - (18 + 8 + tw)) / 2;
	dv_rgba(cr, editing ? theme.accent : theme.fg, hovereditbtn || editing ? 1 : 0.8);
	drawminitree(cr, &t, (Box){ ix, b.y + (b.h - 12) / 2, 18, 12 }, 0);
	cairo_move_to(cr, ix + 26, b.y + (b.h - th) / 2.0);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

/* Layout mode under the windows: the presets, the canvas and its zones. */
static void
drawedit(cairo_t *cr, double alpha, int dropzone)
{
	int i, lv[MAXZONE], n, k, tw, th, has[MAXNODE] = { 0 };
	char *now = treestring(&edit_), num[8];
	PangoLayout *l;
	Tree t;

	cairo_push_group(cr);
	for (i = 0; i < nchips; i++) {
		Chip *c = &chips[i];
		int on, hot = hoverchip == i;

		if (c->preset >= 0) {
			on = !strcmp(ltsym, "[#]") && !strcmp(now, presets[c->preset].tree);
			drawpill(cr, c->b, hot, on);
			parsetree(&t, presets[c->preset].tree);
			dv_rgba(cr, on ? theme.accent : theme.fg, on ? 0.9 : hot ? 0.75 : 0.5);
			drawminitree(cr, &t, (Box){ c->b.x + 11, c->b.y + 8, c->b.w - 22, c->b.h - 16 }, 1);
		} else {
			on = !strcmp(ltsym, builtins[c->builtin].symbol);
			drawpill(cr, c->b, hot, on);
			l = text(cr, builtins[c->builtin].name, titlesize, on ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, 0);
			pango_layout_get_pixel_size(l, &tw, &th);
			dv_rgba(cr, on ? theme.accent : theme.fg, on || hot ? 1 : 0.75);
			cairo_move_to(cr, c->b.x + (c->b.w - tw) / 2, c->b.y + (c->b.h - th) / 2.0);
			pango_cairo_show_layout(cr, l);
			g_object_unref(l);
		}
	}
	g_free(now);

	/* the screen as it is, darkened */
	cairo_save(cr);
	dv_roundrect(cr, canvas.x, canvas.y, canvas.w, canvas.h, tileradius);
	cairo_clip(cr);
	drawwallpaper(cr, (Box){ canvas.x - (winx - monx) * ck, canvas.y - (winy - mony) * ck, monw * ck, monh * ck }, 1);
	dv_rgba(cr, theme.bg, 0.55);
	cairo_paint(cr);
	cairo_restore(cr);
	dv_roundrect(cr, canvas.x - 0.5, canvas.y - 0.5, canvas.w + 1, canvas.h + 1, tileradius);
	dv_rgba(cr, theme.fg, edgealpha);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);

	for (i = 0; i < nwins; i++)
		if (onworkspace(&wins[i]) && wins[i].znode >= 0)
			has[wins[i].znode] = 1;
	n = MIN(MAXZONE, leaves(&edit_, edit_.root, lv, 0));
	for (k = 0; k < n; k++) {
		Box b = zonepx(ebox[lv[k]]);
		int hot = hoverzone == lv[k], drop = dropzone == lv[k];

		dv_roundrect(cr, b.x, b.y, b.w, b.h, radius * 0.8);
		dv_rgba(cr, drop ? theme.accent : theme.fg, drop ? 0.22 : hot ? 0.10 : 0.05);
		cairo_fill_preserve(cr);
		if (drop || hot)
			dv_rgba(cr, theme.accent, drop ? 1 : 0.6), cairo_set_line_width(cr, drop ? border : 1);
		else
			dv_rgba(cr, theme.fg, 0.22), cairo_set_line_width(cr, 1);
		cairo_set_dash(cr, (double[]){ 6, 4 }, has[lv[k]] ? 0 : 2, 0);
		cairo_stroke(cr);
		cairo_set_dash(cr, NULL, 0, 0);
		if (!has[lv[k]]) {
			snprintf(num, sizeof num, "%d", k + 1);
			l = text(cr, num, MAX(14, MIN(40, (int)(MIN(b.w, b.h) / 3))), PANGO_WEIGHT_BOLD, 0);
			pango_layout_get_pixel_size(l, &tw, &th);
			dv_rgba(cr, theme.fg, 0.28);
			cairo_move_to(cr, b.x + (b.w - tw) / 2, b.y + (b.h - th) / 2.0);
			pango_cairo_show_layout(cr, l);
			g_object_unref(l);
		}
	}
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, alpha);
}

static void
drawround(cairo_t *cr, Box b, int hot)
{
	cairo_new_path(cr);
	cairo_arc(cr, b.x + b.w / 2, b.y + b.h / 2, b.w / 2, 0, 2 * M_PI);
	dv_rgba(cr, theme.bg, 0.94);
	cairo_fill_preserve(cr);
	if (hot)
		dv_rgba(cr, theme.accent, 1), cairo_set_line_width(cr, border);
	else
		dv_rgba(cr, theme.fg, 0.25), cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	dv_rgba(cr, theme.fg, hot ? 1 : 0.8);
	cairo_set_line_width(cr, 1.5);
}

/* Over the windows: the hovered zone's buttons, the divider under the
 * pointer, and the keys. */
static void
drawzoneui(cairo_t *cr, double alpha)
{
	PangoLayout *l;
	int tw, th, k, nb;
	Box b;

	cairo_push_group(cr);
	if (divdrag >= 0 || hoverdiv >= 0) {
		b = dividerbox(divdrag >= 0 ? divdrag : hoverdiv, 0);
		dv_roundrect(cr, b.x, b.y, b.w, b.h, 1.5);
		dv_rgba(cr, theme.accent, 1);
		cairo_fill(cr);
	}
	if (hoverzone >= 0 && !dragging && divdrag < 0 && (nb = zonebtns(hoverzone))) {
		for (k = 1; k <= nb; k++) {
			double s;

			b = zonebtnbox(hoverzone, k);
			drawround(cr, b, hoverzbtn == k);
			s = b.w * 0.2;
			cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
			if (k == 3) {   /* remove */
				cairo_move_to(cr, b.x + b.w / 2 - s * 0.8, b.y + b.h / 2 - s * 0.8);
				cairo_line_to(cr, b.x + b.w / 2 + s * 0.8, b.y + b.h / 2 + s * 0.8);
				cairo_move_to(cr, b.x + b.w / 2 + s * 0.8, b.y + b.h / 2 - s * 0.8);
				cairo_line_to(cr, b.x + b.w / 2 - s * 0.8, b.y + b.h / 2 + s * 0.8);
				cairo_stroke(cr);
			} else {   /* a box split side by side, or stacked */
				cairo_set_line_width(cr, 1.3);
				cairo_rectangle(cr, b.x + b.w / 2 - s * 1.3, b.y + b.h / 2 - s, s * 2.6, s * 2);
				if (k == 1) {
					cairo_move_to(cr, b.x + b.w / 2, b.y + b.h / 2 - s);
					cairo_line_to(cr, b.x + b.w / 2, b.y + b.h / 2 + s);
				} else {
					cairo_move_to(cr, b.x + b.w / 2 - s * 1.3, b.y + b.h / 2);
					cairo_line_to(cr, b.x + b.w / 2 + s * 1.3, b.y + b.h / 2);
				}
				cairo_stroke(cr);
			}
			cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
		}
	}
	l = text(cr, hoverchip >= 0 ? (chips[hoverchip].preset >= 0 ? presets[chips[hoverchip].preset].name
	                                                           : builtins[chips[hoverchip].builtin].about)
	                            : hoverzbtn == 1 ? "Split side by side  (S)"
	                            : hoverzbtn == 2 ? "Split stacked  (V)"
	                            : hoverzbtn == 3 ? "Remove this zone  (X)"
	                            : "Drag windows into zones, or onto another to swap  ·  drag a divider to resize  ·  S split  ·  V stack  "
	                              "·  X remove  ·  Shift + arrows move  ·  1–9 presets  ·  E done",
	         labelsize, PANGO_WEIGHT_NORMAL, hintbox.w);
	pango_layout_get_pixel_size(l, &tw, &th);
	dv_rgba(cr, theme.fg, hoverchip >= 0 || hoverzbtn ? 0.9 : 0.5);
	cairo_move_to(cr, hintbox.x + (hintbox.w - tw) / 2, hintbox.y);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, alpha);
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
		e = dv_easeout(t);
		if (t >= 1)
			animating = 0;
	}
	shown = sfrom + (sto - sfrom) * e;

	/* The desktop as it is, then the blur and the scrim coming over it. */
	drawwallpaper(cr, (Box){ monx - winx, mony - winy, monw, monh }, 1);
	if (blursurf) {
		cairo_set_source_surface(cr, blursurf, monx - winx, mony - winy);
		cairo_paint_with_alpha(cr, shown);
	}
	dv_rgba(cr, theme.bg, scrimalpha * shown);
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
		draweditbtn(cr);
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, shown);
		cairo_restore(cr);
	}

	if (editing && shown > 0.01)
		drawedit(cr, shown, dragging && pressed >= 0 && droptile < 0 ? zoneat(mousex, mousey) : -1);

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
			dv_roundrect(cr, w->now.x, w->now.y, w->now.w, w->now.h, radiusof(w, w->now));
			dv_rgba(cr, theme.bg, dimalpha * shown);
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

	if (editing && shown > 0.01)
		drawzoneui(cr, shown);

	if (!nshown && shown > 0.01 && !editing) {
		PangoLayout *l = text(cr, "No windows on this workspace", textsize, PANGO_WEIGHT_NORMAL, 0);
		int tw, th;

		pango_layout_get_pixel_size(l, &tw, &th);
		dv_rgba(cr, theme.fg, 0.55 * shown);
		cairo_move_to(cr, area_.x + (area_.w - tw) / 2, area_.y + (area_.h - th) / 2);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}

	/* The ring, title and close button, once everything has settled. */
	deco = keyboard_ ? selected : hover;
	if (!animating && !closing && !dragging && deco >= 0 && deco < nwins && wins[deco].area != Off)
		drawchrome(cr, &wins[deco], wins[deco].area == Shown && !keyboard_ && !editing);

	if (dragging && pressed >= 0 && pressed < nwins) {
		Box b = dragbox(&wins[pressed]);

		drawwin(cr, &wins[pressed], b, 1);
		dv_roundrect(cr, b.x - ringgap, b.y - ringgap, b.w + 2 * ringgap, b.h + 2 * ringgap,
		          radiusof(&wins[pressed], b) + ringgap);
		dv_rgba(cr, theme.accent, 1);
		cairo_set_line_width(cr, border);
		cairo_stroke(cr);
	}

	cairo_destroy(cr);
	cairo_surface_flush(bufsurf);
	if (wl) {
		cairo_surface_t *out = dv_wbuffer(wsurf);

		if (!out)
			return; /* still dirty: drawn when a buffer comes back */
		cr = cairo_create(out);
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_surface(cr, bufsurf, 0, 0);
		cairo_paint_with_alpha(cr, fadealpha);
		cairo_destroy(cr);
		dv_wpresent(wsurf);
	} else {
		XCopyArea(dpy, buf, win, gc, 0, 0, winw, winh, 0, 0);
		XFlush(dpy);
	}
	dirty = 0;
	lastdraw = now();
}

/* ------------------------------------------------------------------ actions */

/* A request to dwl, on its FIFO. */
static void
ask(const char *fmt, ...)
{
	char line[256];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof line - 1, fmt, ap);
	va_end(ap);
	strcat(line, "\n");
	dv_runsend("request", line);
}

/* Captures begun for windows that had none: once dwl has seen them (the
 * roundtrip), it is asked to arrange again, which lets a window on a hidden
 * workspace draw for its capture (it stops drawing ones it hides). */
static void
startcaptures(void)
{
	int i, started = 0;

	for (i = 0; i < nwins; i++)
		if (!wins[i].cap) {
			ensurepix(&wins[i]);
			started |= wins[i].cap != NULL;
		}
	if (started) {
		dv_wroundtrip(wl);
		ask("captured");
	}
}

/* dwl's snapshot again, after a change: read when the file comes. */
static void
refresh(void)
{
	ask("windows");
}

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
	int i;

	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
		if (goto_ && (i = find(goto_)) >= 0)
			ask("cycle %s", wins[i].tid); /* one window: dwl goes to it */
		exit(0);
	}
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
	if (wl)
		ask("view %d", tag);
	else
		message(root, a_current, tag, CurrentTime, 0);
	/* The overview fades off the workspace now in view: our own fade, picom
	 * draws us at _NET_WM_WINDOW_OPACITY (picom.conf leaves us out of its own,
	 * which would come in slowly over our opening as well). */
	closing = 1;
	dragging = 0;
	pressed = -1;
	leaving = now();
}

/* The fade's next step, and the end once it's done. */
static void
leave(void)
{
	double t = (now() - leaving) / (leavems * 1000.0);
	unsigned long opacity;

	if (t >= 1)
		finish();
	if (wl) {
		fadealpha = 1 - dv_easeout(t);
		dirty = 1;
		draw();
		return;
	}
	opacity = (unsigned long)((1 - dv_easeout(t)) * 0xffffffffu);
	XChangeProperty(dpy, win, a_opacity, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&opacity, 1);
	XFlush(dpy);
}

static void
closewindow(int i)
{
	if (wl)
		ask("close %s", wins[i].tid);
	else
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
	if (!wl) {
		XChangeProperty(dpy, root, a_workspaces, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&v, 1);
		XFlush(dpy);
	}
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
			if (wl)
				ask("send %s %d", wins[i].tid, tag - 1);
			else
				message(wins[i].id, a_desktop, tag - 1, 2, 0);
			wins[i].desk = tag - 1;
		}
	if (cur == tag) {
		if (wl)
			ask("view %d", tag - 1);
		else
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
	if (wl)
		ask("send %s %d", wins[i].tid, tag);
	else
		message(wins[i].id, a_desktop, tag, 2, 0);
	/* both workspaces' pictures: the snapshot that follows won't show it
	 * moved, as it's already moved here */
	staletile(wins[i].desk);
	staletile(tag);
	wins[i].desk = tag;
	relayout();
}

/* ------------------------------------------------------------- layout mode */

static int
zoneindex(int node)
{
	int lv[MAXZONE], n = MIN(MAXZONE, leaves(&edit_, edit_.root, lv, 0)), k;

	for (k = 0; k < n; k++)
		if (lv[k] == node)
			return k;
	return 0;
}

/* The tree as it is now becomes the workspace's: saved, given to dwm with
 * each window's zone, and dwm switched to its zones layout. */
static void
apply(void)
{
	long z;
	int i;

	if (cur < 0 || cur >= DWMTAGS)
		return;
	g_free(trees[cur]);
	trees[cur] = treestring(&edit_);
	savetrees();
	writezones();
	for (i = 0; i < nwins; i++)
		if (onworkspace(&wins[i]) && wins[i].znode >= 0) {
			z = zoneindex(wins[i].znode);
			XChangeProperty(dpy, wins[i].id, a_zone, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&z, 1);
		}
	if (strcmp(ltsym, "[#]"))
		message(root, a_setlayout, zoneslayout, 0, 0);
	XFlush(dpy);
}

/* Windows on screen, left to right and top to bottom, into the preset's
 * zones in order; any more share the largest, as dwm puts them. */
static void
pickpreset(int p)
{
	int order[MAXWIN], lv[MAXZONE], n = 0, z, k, i, big = 0;

	if (!parsetree(&edit_, presets[p].tree))
		return;
	treeboxes(&edit_, edit_.root, (Box){ 0, 0, 1, 1 }, ebox);
	z = MIN(MAXZONE, leaves(&edit_, edit_.root, lv, 0));
	for (k = 1; k < z; k++)
		if (ebox[lv[k]].w * ebox[lv[k]].h > ebox[lv[big]].w * ebox[lv[big]].h + 1e-9)
			big = k;
	for (i = 0; i < nwins; i++)
		if (onworkspace(&wins[i]))
			order[n++] = i;
	qsort(order, n, sizeof *order, byplace);
	for (i = 0; i < n; i++)
		wins[order[i]].znode = lv[i < z ? i : big];
	apply();
	relayout();
}

static void
pickbuiltin(int b)
{
	message(root, a_setlayout, builtins[b].index, 0, 0);
	editing = 0;
	relayout();
}

/* The zone the keys act on: under the pointer, else the selected window's. */
static int
keyzone(void)
{
	if (hoverzone >= 0)
		return hoverzone;
	if (selected >= 0 && selected < nwins && onworkspace(&wins[selected]))
		return wins[selected].znode;
	return -1;
}

/* A zone into two, side by side or stacked; its windows after the first go
 * to the new half. */
static void
splitzone(int z, int kind)
{
	int a, b, i, first = 1;

	if (z < 0 || edit_.n[z].kind != Leaf || leaves(&edit_, edit_.root, NULL, 0) >= MAXZONE)
		return;
	if ((a = newnode(&edit_)) < 0)
		return;
	if ((b = newnode(&edit_)) < 0) {
		edit_.n[a].kind = Free;
		return;
	}
	edit_.n[a].parent = edit_.n[b].parent = z;
	edit_.n[z].kind = kind;
	edit_.n[z].r = 0.5;
	edit_.n[z].a = a;
	edit_.n[z].b = b;
	for (i = 0; i < nwins; i++)
		if (onworkspace(&wins[i]) && wins[i].znode == z) {
			wins[i].znode = first ? a : b;
			first = 0;
		}
	apply();
	relayout();
	edithover(mousex, mousey);
}

/* A zone away: the other half of its split takes the space, and its
 * windows go there. */
static void
removezone(int z)
{
	int p, s, i, to;
	Node *pn;

	if (z < 0 || edit_.n[z].kind != Leaf || (p = edit_.n[z].parent) < 0)
		return;
	pn = &edit_.n[p];
	s = pn->a == z ? pn->b : pn->a;
	*pn = (Node){ edit_.n[s].kind, edit_.n[s].a, edit_.n[s].b, pn->parent, edit_.n[s].r };
	if (pn->kind != Leaf)
		edit_.n[pn->a].parent = edit_.n[pn->b].parent = p;
	edit_.n[s].kind = edit_.n[z].kind = Free;
	to = firstleaf(&edit_, p);
	for (i = 0; i < nwins; i++)
		if (wins[i].znode == s)   /* the other half was a zone: it's p now */
			wins[i].znode = p;
		else if (wins[i].znode == z)
			wins[i].znode = to;
	apply();
	relayout();
	edithover(mousex, mousey);
}

static void
movetozone(int i, int z)
{
	if (i < 0 || i >= nwins || z < 0 || wins[i].znode == z)
		return;
	wins[i].znode = z;
	apply();
	relayout();
}

/* Two windows trade zones. */
static void
swapzones(int i, int j)
{
	int z;

	if (i < 0 || j < 0 || i == j || wins[i].znode < 0 || wins[j].znode < 0)
		return;
	z = wins[i].znode;
	wins[i].znode = wins[j].znode;
	wins[j].znode = z;
	apply();
	relayout();
}

/* The first window in zone z other than i, or -1. */
static int
zonewin(int z, int i)
{
	int k;

	for (k = 0; k < nwins; k++)
		if (k != i && onworkspace(&wins[k]) && wins[k].znode == z)
			return k;
	return -1;
}

/* The window under (x, y) on the workspace other than i, or -1. */
static int
otherwinat(double x, double y, int i)
{
	int k;

	for (k = nwins - 1; k >= 0; k--)
		if (k != i && wins[k].area == Shown && inbox(wins[k].to, x, y))
			return k;
	return -1;
}

/* The nearest zone that way from a window's. */
static int
zonetoward(int from, int dx, int dy)
{
	int lv[MAXZONE], n = MIN(MAXZONE, leaves(&edit_, edit_.root, lv, 0)), k, best = -1;
	double cx = ebox[from].x + ebox[from].w / 2, cy = ebox[from].y + ebox[from].h / 2, x, y, d, bestd = 1e18;

	for (k = 0; k < n; k++) {
		if (lv[k] == from)
			continue;
		x = ebox[lv[k]].x + ebox[lv[k]].w / 2 - cx;
		y = ebox[lv[k]].y + ebox[lv[k]].h / 2 - cy;
		if ((dx && x * dx <= 1e-6) || (dy && y * dy <= 1e-6))
			continue;
		d = dx ? fabs(x) + 2 * fabs(y) : fabs(y) + 2 * fabs(x);
		if (d < bestd) {
			bestd = d;
			best = lv[k];
		}
	}
	return best;
}

/* The divider of split node i, on the canvas: its line and the box that
 * takes it. */
static Box
dividerbox(int i, int grab)
{
	Node *n = &edit_.n[i];
	Box a = zonepx(ebox[n->a]), c = zonepx(ebox[n->b]);
	double g = grab ? divgrab : 1.5;

	if (n->kind == Across) {
		double x = (a.x + a.w + c.x) / 2;

		return (Box){ x - g, MIN(a.y, c.y), 2 * g, MAX(a.y + a.h, c.y + c.h) - MIN(a.y, c.y) };
	} else {
		double y = (a.y + a.h + c.y) / 2;

		return (Box){ MIN(a.x, c.x), y - g, MAX(a.x + a.w, c.x + c.w) - MIN(a.x, c.x), 2 * g };
	}
}

static int
dividerat(double x, double y)
{
	int i;

	for (i = 0; i < MAXNODE; i++)
		if ((edit_.n[i].kind == Across || edit_.n[i].kind == Down) && inbox(dividerbox(i, 1), x, y))
			return i;
	return -1;
}

/* Dragging divider i to the pointer: its split's share, without animation. */
static void
dragdivider(int i, double x, double y)
{
	Node *n = &edit_.n[i];
	Box b = ebox[i];
	double g = zonegap * ck, aw = canvas.w - 2 * g, ah = canvas.h - 2 * g, r;
	int k;

	if (n->kind == Across)
		r = (x - (canvas.x + g + aw * b.x)) / (aw * b.w);
	else
		r = (y - (canvas.y + g + ah * b.y)) / (ah * b.h);
	n->r = MAX(minratio, MIN(1 - minratio, r));
	layout();
	for (k = 0; k < nwins; k++)
		if (wins[k].area == Shown)
			wins[k].from = wins[k].now = wins[k].to;
	dirty = 1;
}

/* The split, stack and remove buttons on a zone's top left corner. */
static Box
zonebtnbox(int z, int which)
{
	Box b = zonepx(ebox[z]);

	return (Box){ b.x + 10 + (which - 1) * (zonebtn + 6), b.y + 10, zonebtn, zonebtn };
}

static int
zonebtns(int z)
{
	Box b = zonepx(ebox[z]);

	if (b.w < 3 * zonebtn + 32 || b.h < zonebtn + 20)
		return 0;
	return edit_.n[z].parent >= 0 ? 3 : 2;   /* the only zone can't go */
}

static void
setediting(int on)
{
	editing = on;
	hoverzone = hoverdiv = hoverchip = -1;
	hoverzbtn = 0;
	divdrag = -1;
	if (on)
		edittag = -1;   /* read again: another workspace, or changed */
	XDefineCursor(dpy, win, arrowcursor);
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

static int
chipat(double x, double y)
{
	int i;

	for (i = 0; editing && i < nchips; i++)
		if (inbox(chips[i].b, x, y))
			return i;
	return -1;
}

static void
setcursor(Cursor c)
{
	static Cursor last;

	if (wl)
		return; /* only layout mode changes it, which is dwm's */
	if (c != last)
		XDefineCursor(dpy, win, c);
	last = c;
}

/* Layout mode's things under the pointer; whether any is. */
static int
edithover(int x, int y)
{
	int hc = -1, hz = -1, hb = 0, hd = -1, k;

	if (editing && !inbox(editbtn, x, y) && (hc = chipat(x, y)) < 0) {
		if ((hz = zoneat(x, y)) >= 0)
			for (k = 1; k <= zonebtns(hz); k++)
				if (inbox(zonebtnbox(hz, k), x, y))
					hb = k;
		if (!hb)
			hd = dividerat(x, y);
	}
	if (hc != hoverchip || hz != hoverzone || hb != hoverzbtn || hd != hoverdiv) {
		hoverchip = hc;
		hoverzone = hz;
		hoverzbtn = hb;
		hoverdiv = hd;
		dirty = 1;
	}
	setcursor(hd >= 0 ? (edit_.n[hd].kind == Across ? hcursor : vcursor) : arrowcursor);
	return hc >= 0 || hb || hd >= 0;
}

static void
pointer(int x, int y)
{
	int h, c = 0, t, tc, e, busy;

	mousex = x;
	mousey = y;
	if (divdrag >= 0) {
		dragdivider(divdrag, x, y);
		return;
	}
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
	e = inbox(editbtn, x, y);
	busy = edithover(x, y) || e;
	h = busy ? -1 : winat(x, y);
	if (h >= 0 && wins[h].area == Shown && !editing && inbox(closebox(&wins[h]), x, y))
		c = 1;
	t = h < 0 && !busy ? tileat(x, y) : -1;
	tc = t >= 0 && tiles[t].removable && inbox(tileclosebox(&tiles[t]), x, y);
	if (h != hover || c != hoverclose || t != hovertile || tc != hovertileclose || e != hovereditbtn || keyboard_) {
		hover = h;
		hoverclose = c;
		hovertile = t;
		hovertileclose = tc;
		hovereditbtn = e;
		keyboard_ = 0;
		dirty = 1;
	}
}

static void
press(int x, int y, unsigned int button)
{
	int i = winat(x, y), z, k;

	if (closing)
		return;
	if (button == Button1 && inbox(editbtn, x, y)) {
		pressed = -2;
		pressededit = 1;
		return;
	}
	if (button == Button1 && editing) {
		if ((pressedchip = chipat(x, y)) >= 0) {
			pressed = -2;
			return;
		}
		if ((z = zoneat(x, y)) >= 0)
			for (k = 1; k <= zonebtns(z); k++)
				if (inbox(zonebtnbox(z, k), x, y)) {
					pressedzone = z;
					pressedzbtn = k;
					pressed = -2;
					return;
				}
		if ((divdrag = dividerat(x, y)) >= 0) {
			pressed = -2;
			dirty = 1;
			return;
		}
	}
	if (button == Button1) {
		pressed = i;
		pressx = x;
		pressy = y;
		if (i < 0) {
			int t = tileat(x, y);

			pressed = t >= 0 ? -3 - t : -2;   /* -2: nothing; -3 - t: tile t */
		}
	} else if (button == Button2 && i >= 0) {
		closewindow(i);
	}
}

static void
release(int x, int y, unsigned int button)
{
	int i = pressed, t;

	if (button != Button1 || closing)
		return;
	pressed = -1;
	if (pressededit) {
		pressededit = 0;
		if (inbox(editbtn, x, y))
			setediting(!editing);
		return;
	}
	if (divdrag >= 0) {
		divdrag = -1;
		apply();
		edithover(x, y);
		dirty = 1;
		return;
	}
	if (pressedchip >= 0) {
		t = pressedchip;
		pressedchip = -1;
		if (chipat(x, y) == t) {
			if (chips[t].preset >= 0)
				pickpreset(chips[t].preset);
			else
				pickbuiltin(chips[t].builtin);
		}
		return;
	}
	if (pressedzbtn) {
		int z = pressedzone, b = pressedzbtn;

		pressedzbtn = 0;
		pressedzone = -1;
		if (zoneat(x, y) == z && inbox(zonebtnbox(z, b), x, y)) {
			if (b == 3)
				removezone(z);
			else
				splitzone(z, b == 1 ? Across : Down);
			edithover(x, y);
		}
		return;
	}
	if (dragging) {
		int z;

		dragging = 0;
		t = tileat(x, y);
		if (t >= 0 && (tiles[t].plus || tiles[t].tag != wins[i].desk)) {
			if (tiles[t].plus)
				setcount(MAX(count_, tiles[t].tag + 1));   /* dropped on "+": a new one */
			move(i, tiles[t].tag);
		} else if (editing && t < 0 && (z = zoneat(x, y)) >= 0) {
			Box b;
			int o = otherwinat(x, y, i);

			mousex = x;
			mousey = y;
			b = dragbox(&wins[i]);
			if (o >= 0 && wins[o].znode >= 0 && wins[i].znode >= 0 && wins[o].znode != wins[i].znode) {
				z = wins[o].znode;   /* onto a window: they trade places */
				wins[o].znode = wins[i].znode;
			}
			wins[i].znode = z;
			apply();
			relayout();
			wins[i].from = b;
			edithover(x, y);
		} else {
			Box b;
			int o = t < 0 ? otherwinat(x, y, i) : -1;

			mousex = x;
			mousey = y;
			b = dragbox(&wins[i]);
			/* onto another window here: dwm swaps them, and the overview
			 * follows when their places come back */
			if (o >= 0 && !editing && wins[o].desk == wins[i].desk && !wins[o].hidden && !wins[i].hidden)
				message(root, a_swap, (long)wins[i].id, (long)wins[o].id, 0);
			relayout();
			wins[i].from = b;
		}
		hovertile = -1;
		return;
	}
	if (i >= 0) {
		if (winat(x, y) != i)
			return;
		if (editing) {   /* picked for the keys; going there would end the editing */
			selected = i;
			keyboard_ = 0;
			dirty = 1;
		} else if (wins[i].area == Shown && inbox(closebox(&wins[i]), x, y))
			closewindow(i);
		else
			go(i);
	} else if (i <= -3) {
		t = -3 - i;
		if (t != tileat(x, y))
			return;
		if (tiles[t].removable && inbox(tileclosebox(&tiles[t]), x, y)) {
			removeworkspace(tiles[t].tag);
		} else if (tiles[t].plus) {
			/* "+" adds one and stays open, as macOS's does. */
			setcount(MAX(count_, tiles[t].tag + 1));
			relayout();
		} else if (editing) {   /* that workspace's zones, staying open */
			message(root, a_current, tiles[t].tag, CurrentTime, 0);
		} else {
			view(tiles[t].tag);
		}
	} else if (i == -2 && winat(x, y) < 0 && tileat(x, y) < 0) {
		if (!editing)
			beginclose();
		else if (!inbox(canvas, x, y))
			setediting(0);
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
keyact(KeySym ks, unsigned int state)
{
	if (closing)
		return;
	if (ks == XF86XK_LaunchA || ks == XK_F3 || (ks == XK_Escape && !editing)) {
		beginclose();
		return;
	}
	if (!editing && ks == XK_e && !wl) { /* layout mode is dwm's */
		setediting(1);
		return;
	}
	if (editing) {
		int dx = 0, dy = 0, z;

		switch (ks) {
		case XK_Escape: case XK_e: case XK_Return: case XK_KP_Enter:
			setediting(0);
			return;
		case XK_s: splitzone(keyzone(), Across); return;
		case XK_v: splitzone(keyzone(), Down); return;
		case XK_x: case XK_Delete: case XK_BackSpace: removezone(keyzone()); return;
		case XK_Left: case XK_h: dx = -1; break;
		case XK_Right: case XK_l: dx = 1; break;
		case XK_Up: case XK_k: dy = -1; break;
		case XK_Down: case XK_j: dy = 1; break;
		}
		if (ks >= XK_1 && ks <= XK_9) {
			if ((int)(ks - XK_1) < (int)LENGTH(presets))
				pickpreset(ks - XK_1);
			return;
		}
		if ((dx || dy) && (state & ShiftMask) && selected >= 0 && selected < nwins &&
		    onworkspace(&wins[selected]) && wins[selected].znode >= 0) {
			if ((z = zonetoward(wins[selected].znode, dx, dy)) >= 0) {
				int o = zonewin(z, selected);

				if (o >= 0)
					swapzones(selected, o);
				else
					movetozone(selected, z);
			}
			keyboard_ = 1;
			dirty = 1;
			return;
		}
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
	case XK_Tab: cycle(state & ShiftMask ? -1 : 1); break;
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

static void
key(XKeyEvent *e)
{
	if (dv_xlevelkey(e))
		return;
	keyact(XLookupKeysym(e, 0), e->state);
}

/* ---------------------------------------------------------------------- main */

static int
grab(void)
{
	return dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, None)
		== (DV_GRABKEYBOARD | DV_GRABPOINTER);
}

static void
event(XEvent *ev)
{
	int i;

	if (ev->type == damagebase + XDamageNotify) {
		XDamageNotifyEvent *de = (XDamageNotifyEvent *)ev;

		XDamageSubtract(dpy, de->damage, None, None);
		if ((i = find(de->drawable)) >= 0) {
			wins[i].bknown = 0;   /* focus may have recoloured its border */
			staletile(wins[i].desk);
		}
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
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button);
		break;
	case ButtonRelease:
		release(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button);
		break;
	case MotionNotify:
		pointer(ev->xmotion.x, ev->xmotion.y);
		break;
	case ConfigureNotify:
		if ((i = find(ev->xconfigure.window)) >= 0) {
			freepix(&wins[i]);   /* a new size is a new pixmap */
			staletile(wins[i].desk);
			dirty = 1;
		}
		break;
	case UnmapNotify:
	case DestroyNotify:
		if ((i = find(ev->xany.window)) >= 0) {
			freepix(&wins[i]);
			staletile(wins[i].desk);
		}
		break;
	case PropertyNotify:
		if (closing)
			break;
		if (ev->xproperty.window == root ? (ev->xproperty.atom == a_stacking || ev->xproperty.atom == a_current ||
		                                    ev->xproperty.atom == a_barstate || ev->xproperty.atom == a_workspaces)
		    : (ev->xproperty.atom == a_desktop || ev->xproperty.atom == a_state || ev->xproperty.atom == a_geometry)) {
			reload();
			relayout();
		} else if (ev->xproperty.window == root && ev->xproperty.atom == a_layout) {
			readlayout();
			dirty = 1;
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

/* ------------------------------------------------------------------ Wayland */

static int bufk; /* bufsurf's scale */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h)
		exit(0); /* its output went away */
	if (w == winw && h == winh && bufsurf && dv_wscale(s) == bufk)
		return;
	/* below the bar, as on X: the surface is the output less its zone */
	winx = 0, winy = outh > h ? outh - h : 0;
	winw = w, winh = h;
	if (bufsurf)
		cairo_surface_destroy(bufsurf);
	bufk = dv_wscale(s);
	bufsurf = dv_scaledimage(CAIRO_FORMAT_RGB24, winw, winh, bufk);
	dirty = 1;
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym, e->mods);
		break;
	case DV_WPRESS:
		press((int)e->x, (int)e->y, e->button);
		break;
	case DV_WRELEASE:
		release((int)e->x, (int)e->y, e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		pointer((int)e->x, (int)e->y);
		break;
	}
}

/* A window came, went or changed its title: dwl's snapshot again. */
static void
toplevelschanged(void *data)
{
	if (!closing)
		refresh();
}

static int
wmain(void)
{
	static const char *const names[] = { "windows", "bar" };
	struct pollfd pfd[2];
	int i, n, timeout, ow[4], oh[4], lockfd;
	unsigned hits;
	char buf[64];

	if ((lockfd = dv_runlock("mission")) < 0) {
		/* open already: this asks it to close */
		return dv_runsend("mission-request", "close\n") < 0;
	}
	(void)lockfd;
	reqfd = dv_runfifo("mission-request");
	runfd = dv_runwatch();
	if (!dv_wtoplevels(wl, toplevelschanged, NULL)) {
		fputs("devos-mission: the compositor lists no windows\n", stderr);
		return 1;
	}
	n = dv_woutputs(wl, ow, oh, 4);
	outw = n > 0 ? ow[0] : 1280, outh = n > 0 ? oh[0] : 720;
	sw = monw = outw, sh = monh = outh;
	monx = mony = 0;
	loadcolors();
	dv_winput(wl, winput, NULL);
	wsurf = dv_wlayer(wl, DV_WOVERLAY, DV_WANCHORTOP | DV_WANCHORBOTTOM | DV_WANCHORLEFT | DV_WANCHORRIGHT,
		0, 0, "devos-mission", wconfigure, NULL);
	dv_wkeyboard(wsurf, DV_WKEYEXCLUSIVE);
	dv_wcommit(wsurf);
	/* the size first, then dwl's snapshot: half a second at most for each */
	for (i = 0; i < 50 && !dv_wconfigured(wsurf); i++)
		dv_wpoll(wl, NULL, 0, 10);
	if (!dv_wconfigured(wsurf))
		return 1;
	wloadwallpaper();
	refresh();
	pfd[0] = (struct pollfd){ runfd, POLLIN, 0 };
	for (i = 0; i < 50; i++) {
		if (dv_wpoll(wl, pfd, 1, 10) > 0 && pfd[0].revents & POLLIN && dv_runchanged(runfd, "windows"))
			break;
	}
	wloadmodel();
	layout();
	for (i = 0; i < nwins; i++) {
		wins[i].from = wins[i].area == Shown ? wins[i].home : wins[i].to;
		wins[i].now = wins[i].from;
	}
	startcaptures();
	/* the focused window, last in dwl's list, is the one selected */
	for (i = nwins - 1; i >= 0; i--)
		if (wins[i].area == Shown) {
			selected = i;
			break;
		}
	shown = 0;
	draw();
	animate(openms, 1);

	for (;;) {
		timeout = -1;
		if (leaving) {
			leave();
			timeout = 16;
		} else if (animating || dirty) {
			long long since = (now() - lastdraw) / 1000;

			if (since >= 16) {
				draw();
				if (!animating && closing)
					finish();
				timeout = animating || dirty ? 16 : -1;
			} else {
				timeout = 16 - since;
			}
		}
		pfd[0] = (struct pollfd){ runfd, POLLIN, 0 };
		pfd[1] = (struct pollfd){ reqfd, POLLIN, 0 };
		if (dv_wpoll(wl, pfd, 2, timeout) < 0)
			return 1;
		if (runfd >= 0 && pfd[0].revents & POLLIN && !closing) {
			hits = dv_runchanges(runfd, names, 2);
			if (hits & 1) {
				reload();
				startcaptures();
				relayout();
			} else if (hits & 2) {
				refresh(); /* workspaces changed: where the windows are now */
			}
		}
		if (reqfd >= 0 && pfd[1].revents & POLLIN && read(reqfd, buf, sizeof buf) > 0 && !closing)
			beginclose(); /* opened again: the key, the gesture or the dock */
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
	int n, i, timeout, composite, cerr;
	long *bar;
	unsigned long nbar;

	if (argc > 2 || (argc == 2 && strcmp(argv[1], "--restore"))) {
		fputs("usage: devos-mission [--restore]\n", stderr);
		return 2;
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (argc == 2)
			return 0; /* the zones are dwm's */
		if (!(wl = dv_wopen())) {
			fputs("devos-mission: can't open the Wayland display\n", stderr);
			return 1;
		}
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-mission: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	a_zones = XInternAtom(dpy, "_DEVOS_ZONES", False);
	a_zone = XInternAtom(dpy, "_DEVOS_ZONE", False);
	a_setlayout = XInternAtom(dpy, "_DEVOS_SET_LAYOUT", False);
	a_swap = XInternAtom(dpy, "_DEVOS_SWAP", False);
	a_layout = XInternAtom(dpy, "_DEVOS_LAYOUT", False);
	a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	loadtrees();
	/* At login, before dwm: the zones as they were left, for dwm to read. */
	if (argc == 2) {
		writezones();
		XCloseDisplay(dpy);
		return 0;
	}
	a_mission = XInternAtom(dpy, "_DEVOS_MISSION", False);
	sel = dv_xselection(dpy, screen, "_DEVOS_MISSION");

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
	a_opacity = XInternAtom(dpy, "_NET_WM_WINDOW_OPACITY", False);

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
	arrowcursor = XCreateFontCursor(dpy, XC_left_ptr);
	hcursor = XCreateFontCursor(dpy, XC_sb_h_double_arrow);
	vcursor = XCreateFontCursor(dpy, XC_sb_v_double_arrow);
	XDefineCursor(dpy, win, arrowcursor);
	readlayout();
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
		if (leaving) {
			leave();
			timeout = 16;
		} else if (animating || dirty) {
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
