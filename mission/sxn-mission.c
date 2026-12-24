/* sxn-mission: Mission Control, for the dwm and dwl sessions.
 *
 *   sxn-mission            open it, or close it if it's open
 *   sxn-mission --restore  at login: the zones drawn for dwm's zones layout
 *
 * The windows on the workspace in view spread out side by side, live and
 * rounded as picom draws them, over the blurred, dimmed wallpaper; the
 * workspaces run along the top as small live pictures, with a "+" for the
 * next empty one; minimized windows wait, dimmed, along the bottom. It opens
 * by flying the windows from where they are to their places, and closes by
 * flying them back.
 *
 * Going somewhere: a click on a window goes to it, on a workspace goes there,
 * on nothing to the workspace shown. The pointer resting on a workspace shows
 * its windows in place of these, to click, drag or close; the desktop stays
 * as it is until something is picked, and Escape leaves it so.
 *
 * Arranging: a window dragged onto a workspace moves there, and onto another
 * window trades places with it (marked while it's held there). A workspace
 * dragged along the top takes another place there with all that's its own,
 * the window manager renumbering them. The middle button, or the ✕ on a
 * hovered window, closes it. "+" adds a workspace and the ✕ on the last one
 * added takes it away (its windows go to the one before; the first five
 * stay), as macOS's Mission Control does; the count is kept in the root's
 * _SXN_WORKSPACES, which the bar and the swipes follow, and in
 * ~/.local/state/scionux/workspaces.
 *
 * Keys: the arrows (or h j k l) and Tab pick a window out, with Shift the
 * arrows trade it, Enter goes; 1 to 9 go to a workspace; Ctrl and Left or
 * Right show the one beside, with Shift too they move the one shown; Delete
 * closes the window picked out; Escape or F3 closes.
 *
 * Everything it knows comes from dwm (dwm/config.h): _NET_CLIENT_LIST_STACKING,
 * _NET_CURRENT_DESKTOP, each window's _NET_WM_DESKTOP, _NET_WM_STATE (hidden
 * is minimized, skip-taskbar is left out), _SXN_TILED (the monitor whose
 * layout places it, so what it can trade with) and _SXN_CLIENT_GEOMETRY (where
 * dwm lays it out: windows on hidden tags are parked off the screen). It asks
 * dwm with _NET_ACTIVE_WINDOW (source 2), _NET_CURRENT_DESKTOP, _NET_WM_DESKTOP,
 * _SXN_SWAP, _SXN_MOVE_WORKSPACE (when _NET_SUPPORTED has it) and
 * _NET_CLOSE_WINDOW. The pictures are the windows' own composite pixmaps,
 * redrawn when X Damage says a window changed; nothing polls.
 *
 * Under dwl (WAYLAND_DISPLAY set) it is an overlay layer surface below the
 * bar holding the keyboard. The windows are dwl's snapshot, the runtime
 * folder's "windows", written when it sends "windows" on dwl's request FIFO
 * (asked again when the compositor's window list or dwl's state changes);
 * the pictures come from ext-image-copy-capture (dv_wcapture), the content
 * without dwl's border, and dwl's GPU puts them together (wdraw); the requests are view, cycle (going to a window),
 * send, swap, reorder and close. The wallpaper is sxn-background's file. A second run
 * asks this one to close through the folder's "mission-request" FIFO.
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

#include "scionux.h"
#include "config.h"

#define LENGTH(a) (sizeof (a) / sizeof (a)[0])
#define MAXWIN  128
#define MAXTAGS 32

typedef struct { double x, y, w, h; } Box;

enum { Off, Shown, Minimized };   /* where a window is in the overview */

#define HALVES 4

/* A picture halved, and halved again: what it's drawn from when it's small. */
typedef struct {
	cairo_surface_t *pic[HALVES];
	int n;                     /* how many are up to date */
} Halves;

/* Wayland: a part of the overview that dwl's GPU puts in its place. */
typedef struct {
	DvWsurface *s;
	char *key;                 /* what its picture was drawn from */
	double w, h;               /* its picture's size in pixels, the clear edge aside */
} Layer;

typedef struct {
	Window id;
	int desk;                  /* its workspace; -1 is every one */
	int hidden;                /* minimized */
	int tiled;                 /* the monitor whose layout places it, from 1; 0 floating; -1 not told */
	Box home;                  /* where dwm has it, in our window's coordinates */
	Pixmap pix;                /* its composite pixmap, border and all */
	cairo_surface_t *surf;
	double pw, ph;             /* the picture's size */
	Halves half;
	Damage damage;
	double bw;                 /* dwm's border, part of the picture */
	unsigned long masks[3];    /* the picture's red, green and blue */
	double bcolor[3];          /* the border's colour, read from the picture */
	int bknown;
	char *title;
	int area, wasarea;
	double vw, vh;             /* its size for the layout, evened out */
	Box from, to, now;         /* the move under way, and where it was last drawn */
	double vis0, vis;          /* coming into view: how far it had, and has */
	char tid[64];              /* Wayland: the compositor's identifier for it */
	DvWcapture *cap;           /* Wayland: its pictures, w->surf the last one */
	char *capkey;              /* the capture's way back to it: its identifier */
	int glass;                 /* a see-through terminal, blurred behind (sxn-blur) */
	int serial;                /* which of its pictures it is */
	Layer layer;
} Win;

typedef struct {
	Box b;                     /* its place */
	int tag, plus, removable;
	double fx, fy, tx;         /* it goes from here to tx (and b.y) */
	double nx, ny;             /* where it was last drawn */
} Tile;

static Display *dpy;
static int screen;
static Window root, win;
static Pixmap buf;
static cairo_surface_t *bufsurf, *wallsurf, *blursurf;
static cairo_surface_t *frost;     /* the wallpaper as it shows through the terminals, small */
static int frostw, frosth;
static double glassalpha;          /* how solid the terminals are (sxn-blur alpha) */
static Halves wallhalf;
static GC gc;
static int sw, sh, monx, mony, monw, monh, winw, winh;
static double winx, winy;          /* our window's place: its whole pixel, in units */
static double xk = 1;              /* on X: the session's scale (dv_xscale), pixels to a unit */
static int damagebase, damageerror;

static DvTheme theme;

/* Wayland: the surface, dwl's state, the fade on leaving (picom's opacity on
 * X), and the identifiers' stand-in X ids, so the rest works on ids alike */
static DvWl *wl;
static DvWsurface *wsurf;
static int runfd = -1, reqfd = -1, outw, outh;
static double fadealpha = 1;
static cairo_surface_t *blursmall; /* the blurred wallpaper, small: dwl's GPU scales it up */
static Layer lblur, lstrip, lring, lpill, lclose, ltile;
static DvWsurface *stack[MAXWIN + 8]; /* the layers as they were last stacked */
static int nstack, again;          /* again: one had no free buffer, so another frame */
static int held;                   /* an animation's clock isn't running yet */
static int redo;                   /* every layer again: our surface has another size or scale */
static int walled;                 /* our own surface has the wallpaper */
static struct { char tid[64]; Window id; } idmap[MAXWIN * 4];
static int nidmap;
static Window nextid = 1;

static Atom a_workspaces;
static int count_ = 5;             /* workspaces there are, as the bar shows them */
static int hovertileclose;
static Atom a_stacking, a_current, a_ndesk, a_desktop, a_state, a_hidden, a_skiptaskbar, a_active,
            a_close, a_name, a_utf8, a_geometry, a_barstate, a_rootpmap, a_mission, a_opacity,
            a_swap, a_tiled, a_movews;

static Win wins[MAXWIN];
static int nwins, cur, ndesk = 9;
static int ws;                     /* the workspace shown: the one in view, cur, or one picked out along the top */
static Tile tiles[MAXTAGS];
static int ntiles;
/* Each workspace's picture, drawn once and again only when one of its windows
 * changes, and the size they were made at. */
static cairo_surface_t *tilepics[MAXTAGS];
static double tilepicw, tilepich;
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
static int tiledrag = -1, tileto;  /* a workspace being dragged, and the place it would take */
static int canmove;                /* the window manager moves workspaces */
static long long peekat;           /* when the workspace the pointer rests on, peektag, is shown */
static int peektag;
static long long changedat, lastchange;   /* window properties changed: read once they've settled */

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

/* Whether dwm says it knows a message. */
static int
supported(Atom a)
{
	unsigned long n, i;
	long *v = cardinals(root, XInternAtom(dpy, "_NET_SUPPORTED", False), &n);
	int found = 0;

	for (i = 0; v && i < n; i++)
		found |= (Atom)v[i] == a;
	if (v)
		XFree(v);
	return found;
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

/* s, w by h, to be drawn at *f of its size: from its halves when that's under
 * a half, *f then what's left to scale. The server halves it, bilinear at
 * exactly a half being the mean of four pixels, and what's left is bilinear
 * too. cairo's good filter, under three quarters, fetches the whole picture
 * and shrinks it in memory: 30 ms and more a window on a Retina screen. */
static cairo_surface_t *
shrunk(cairo_surface_t *s, double w, double h, double *f, Halves *half)
{
	cairo_t *cr;
	int i;

	for (i = 0; i < HALVES && *f < 0.5; i++, *f *= 2, s = half->pic[i - 1]) {
		w /= 2, h /= 2;
		if (i < half->n)
			continue;
		if (!half->pic[i])
			half->pic[i] = cairo_surface_create_similar(s, cairo_surface_get_content(s), (int)w + 2, (int)h + 2);
		cr = cairo_create(half->pic[i]);
		cairo_scale(cr, 0.5, 0.5);
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
		cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); /* its edge goes on: no dark one */
		cairo_paint(cr);
		cairo_destroy(cr);
		half->n = i + 1;
	}
	return s;
}

static void
freehalves(Halves *half)
{
	int i;

	for (i = 0; i < HALVES; i++)
		if (half->pic[i])
			cairo_surface_destroy(half->pic[i]);
	memset(half, 0, sizeof *half);
}

/* The desktop's wallpaper is the root's pixmap (feh sets _XROOTPMAP_ID). A
 * small copy of it, blurred as the lock's is, lies behind the overview. */
static void blurwallpaper(void);
static void frostwallpaper(void);
static void drawwallpaper(cairo_t *cr, Box b, double alpha);

/* Under Wayland: sxn-background's file, filling the output as swaybg
 * -m fill does, then blurred as on X. */
static void
wloadwallpaper(void)
{
	char *path = NULL;
	cairo_surface_t *img;
	cairo_t *cr;
	GMappedFile *map;
	double k = dv_wscale(wsurf);
	int iw = (int)floor(monw * k + 0.5), ih = (int)floor(monh * k + 0.5);

	/* the copy dwl shows, which needs no reading (display/wallpaper.c) */
	path = g_strdup_printf("%s/scionux/wallpaper/%dx%d.xrgb", g_get_user_cache_dir(), iw, ih);
	map = g_mapped_file_new(path, FALSE, NULL);
	g_free(path);
	path = NULL;
	if (map && g_mapped_file_get_length(map) == (gsize)iw * ih * 4) {
		wallsurf = cairo_image_surface_create_for_data((unsigned char *)g_mapped_file_get_contents(map),
			CAIRO_FORMAT_RGB24, iw, ih, iw * 4);
		cairo_surface_set_device_scale(wallsurf, k, k);
		blurwallpaper();
		frostwallpaper();
		return;
	}
	if (map)
		g_mapped_file_unref(map);
	if (!g_spawn_command_line_sync("sxn-background current", &path, NULL, NULL, NULL) || !path)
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
	frostwallpaper();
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
	cairo_surface_set_device_scale(wallsurf, xk, xk);
	blurwallpaper();
	frostwallpaper();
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
	drawwallpaper(cr, (Box){ 0, 0, cw * 4, ch * 4 }, 1);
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
	if (wl) {
		blursmall = small;
		return;
	}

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

/* What picom (dwl, under Wayland) shows through the terminals, or their
 * pictures would lose it: the wallpaper as blurred as there. Kept small and
 * stretched back as it's drawn. sxn-blur keeps the choice and the amount. */
static void
frostwallpaper(void)
{
	const char *home = getenv("HOME");
	char path[4096], word[8] = "";
	int n = 0, i;
	double shrink;
	cairo_surface_t *mid, *small;
	cairo_t *cr;
	FILE *f;

	snprintf(path, sizeof path, "%s/.local/state/scionux/blur", home ? home : "");
	if (!(f = fopen(path, "r")))
		return;
	i = fscanf(f, "%7s %d", word, &n);
	fclose(f);
	if (i < 1 || (strcmp(word, "soft") && strcmp(word, "deep")))
		return;
	if (n < 1 || n > DV_MAXBLUR)
		n = strcmp(word, "deep") ? 8 : 14;
	glassalpha = strcmp(word, "deep") ? 0.84 : 0.72;
	/* three passes of radius 2 are 2.45 pixels of the small picture */
	shrink = MAX(2, dv_blurwidth(n) / (wl ? dv_wscale(wsurf) : xk) / 2.45);
	frostw = MAX(1, (int)ceil(monw / shrink)), frosth = MAX(1, (int)ceil(monh / shrink));
	mid = cairo_surface_create_similar(wallsurf, CAIRO_CONTENT_COLOR, frostw, frosth);
	cr = cairo_create(mid);
	drawwallpaper(cr, (Box){ 0, 0, frostw, frosth }, 1);
	cairo_destroy(cr);
	small = cairo_image_surface_create(CAIRO_FORMAT_RGB24, frostw, frosth);
	cr = cairo_create(small);
	cairo_set_source_surface(cr, mid, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(small);
	for (i = 0; i < 3; i++)
		dv_boxblur(cairo_image_surface_get_data(small), frostw, frosth, cairo_image_surface_get_stride(small), 2);
	cairo_surface_mark_dirty(small);
	cairo_surface_destroy(mid);
	if (wl) {
		frost = small;
		return;
	}
	frost = cairo_surface_create_similar(bufsurf, CAIRO_CONTENT_COLOR, frostw, frosth);
	cr = cairo_create(frost);
	cairo_set_source_surface(cr, small, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(small);
}

/* Behind window w drawn at b, inside the clip: the part of it that lies
 * behind the window where it stands, so it opens and closes with no change. */
static void
drawfrost(cairo_t *cr, Win *w, Box b, double alpha)
{
	if (!w->glass || !frost || w->home.w < 1 || w->home.h < 1)
		return;
	cairo_save(cr);
	cairo_rectangle(cr, b.x, b.y, b.w, b.h);
	cairo_clip(cr);
	cairo_translate(cr, b.x, b.y);
	cairo_scale(cr, b.w / w->home.w, b.h / w->home.h);
	cairo_translate(cr, monx - winx - w->home.x, mony - winy - w->home.y);
	cairo_scale(cr, (double)monw / frostw, (double)monh / frosth);
	cairo_set_source_surface(cr, frost, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_paint_with_alpha(cr, alpha);
	cairo_restore(cr);
}

/* dwl's pictures come without their see-through part, laid over black, so
 * what lay behind is added to them: 0, or how much of it. A terminal opened
 * before the blur was on is solid still, which its background tells, in the
 * padding at its last corner. */
static double
missing(Win *w)
{
	const unsigned char *px;
	int i, iw, ih;

	if (!wl || !w->glass || !frost || !w->surf || cairo_surface_get_type(w->surf) != CAIRO_SURFACE_TYPE_IMAGE)
		return 0;
	iw = cairo_image_surface_get_width(w->surf), ih = cairo_image_surface_get_height(w->surf);
	if (iw < 4 || ih < 4)
		return 0;
	px = cairo_image_surface_get_data(w->surf) + (ih - 2) * (size_t)cairo_image_surface_get_stride(w->surf)
		+ (iw - 2) * 4;
	for (i = 0; i < 3; i++)   /* blue first */
		if (fabs(px[i] - theme.bg[2 - i] * 255 * glassalpha) > 3)
			return 0;
	return 1 - glassalpha;
}

/* A terminal's class or app id, those sxn-blur blurs behind. */
static int
isglass(const char *id)
{
	static const char *const glass[] = { "Alacritty", "foot", "sxn-terminal", "sxn-agent", "sxn-calc",
		"sxn-console", "sxn-ask" };
	size_t i;

	for (i = 0; id && i < LENGTH(glass); i++)
		if (!strcmp(id, glass[i]))
			return 1;
	return 0;
}

/* ------------------------------------------------------------------ windows */

static void
freepix(Win *w)
{
	freehalves(&w->half);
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
	if (w->layer.s) {
		dv_wdestroy(w->layer.s);
		nstack = 0;
	}
	free(w->layer.key);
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
	int i = findtid(data);
	double k;

	if (i < 0)
		return;
	/* in the window's buffer pixels: at the output's scale, its size in
	 * the compositor's units is that much smaller */
	k = dv_wscale(wsurf);
	cairo_surface_set_device_scale(pic, k, k);
	freehalves(&wins[i].half);
	wins[i].surf = pic;
	wins[i].serial++;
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
	w->pw = (wa.width + 2 * wa.border_width) / xk;
	w->ph = (wa.height + 2 * wa.border_width) / xk;
	w->surf = cairo_xlib_surface_create(dpy, w->pix, wa.visual, wa.width + 2 * wa.border_width,
		wa.height + 2 * wa.border_width);
	cairo_surface_set_device_scale(w->surf, xk, xk);
	w->bw = wa.border_width / xk;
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
	if (!(im = XGetImage(dpy, w->pix, (int)(w->pw * xk) / 2, 0, 1, 1, AllPlanes, ZPixmap)))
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

/* Where dwm lays the window out (_SXN_CLIENT_GEOMETRY, which holds even for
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
	b = (Box){ b.x / xk - winx, b.y / xk - winy, b.w / xk, b.h / xk };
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
			XClassHint ch = { NULL, NULL };

			w->id = id;
			if (XGetClassHint(dpy, id, &ch))
				w->glass = isglass(ch.res_class);
			if (ch.res_name)
				XFree(ch.res_name);
			if (ch.res_class)
				XFree(ch.res_class);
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
		w->tiled = (int)cardinal(id, a_tiled, -1);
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
		if (!found) {
			const DvWtoplevel *tops;
			int ntops = dv_wtoplevellist(wl, &tops);

			for (j = 0; j < ntops; j++)
				if (!strcmp(tops[j].id, w->tid))
					w->glass = isglass(tops[j].appid);
		}
		free(w->title);
		w->title = strdup(f[5]);
		was = *w;
		w->desk = (tags & 0x1ff) == 0x1ff ? -1 : lowbit(tags);
		w->hidden = 0;
		if (sscanf(f[4], "%*d %*d %d", &w->tiled) != 1)
			w->tiled = -1;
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
	int was = cur;

	if (wl)
		wloadmodel();
	else
		loadmodel();
	if (cur != was)
		ws = cur;   /* gone to some other way: a swipe, a key */
	hover = h ? find(h) : -1;
	selected = s ? find(s) : -1;
	if (pressed >= 0 && (pressed = find(p)) < 0)
		dragging = 0, pressed = -1;
}

/* ------------------------------------------------------------------- zones */

/* dwm's zones layout ([#]) tiles into zones kept in
 * ~/.local/state/scionux/zones, a line per workspace: "<tag> <tree>", the tag
 * from 0. A tree is L, a zone, or a split and its two parts: H<n> side by
 * side or V<n> stacked, the first part n thousandths. Halves are
 * "H500 L L", a main area and two stacked "H600 L V500 L L". */
#define MAXZONE 16   /* dwm's MAXZONES */
#define DWMTAGS 9    /* dwm's tags, each with its zones in _SXN_ZONES */

/* The zones of the tree at *s, which divides b, added to out after its first
 * n; how many there are then, or -1 when it isn't a tree. */
static int
parsezones(const char **s, Box b, int depth, Box *out, int n)
{
	char tok[16];
	int len;
	double k;

	if (n < 0 || depth > 24 || sscanf(*s, "%15s%n", tok, &len) != 1)
		return -1;
	*s += len;
	if (!strcmp(tok, "L")) {
		if (n == MAXZONE)
			return -1;
		out[n] = b;
		return n + 1;
	}
	if ((tok[0] != 'H' && tok[0] != 'V') || tok[1] < '0' || tok[1] > '9')
		return -1;
	k = MAX(0.1, MIN(0.9, atoi(tok + 1) / 1000.0));
	if (tok[0] == 'H') {
		k *= b.w;
		n = parsezones(s, (Box){ b.x, b.y, k, b.h }, depth + 1, out, n);
		return parsezones(s, (Box){ b.x + k, b.y, b.w - k, b.h }, depth + 1, out, n);
	}
	k *= b.h;
	n = parsezones(s, (Box){ b.x, b.y, b.w, k }, depth + 1, out, n);
	return parsezones(s, (Box){ b.x, b.y + k, b.w, b.h - k }, depth + 1, out, n);
}

/* Every workspace's zones on the root, for dwm, as its readzones() takes
 * them: per tag a count, then x, y, width and height in ten-thousandths. */
static void
restorezones(void)
{
	char *path = g_build_filename(g_get_user_state_dir(), "scionux", "zones", NULL), *data = NULL, **lines;
	long v[DWMTAGS * (1 + 4 * MAXZONE)], x, y;
	Box zones[DWMTAGS][MAXZONE], b[MAXZONE];
	int cnt[DWMTAGS] = { 0 }, n = 0, i, t, z;
	const char *s;

	if (g_file_get_contents(path, &data, NULL, NULL)) {
		lines = g_strsplit(data, "\n", -1);
		for (i = 0; lines[i]; i++) {
			if (!(s = strchr(lines[i], ' ')) || sscanf(lines[i], "%d", &t) != 1 || t < 0 || t >= DWMTAGS)
				continue;
			if ((z = parsezones(&s, (Box){ 0, 0, 1, 1 }, 0, b, 0)) < 0 || s[strspn(s, " ")])
				continue;
			memcpy(zones[t], b, sizeof b);
			cnt[t] = z;
		}
		g_strfreev(lines);
		g_free(data);
	}
	g_free(path);
	for (t = 0; t < DWMTAGS; t++) {
		v[n++] = cnt[t];
		for (z = 0; z < cnt[t]; z++) {
			b[0] = zones[t][z];
			v[n++] = x = lround(b[0].x * 10000);
			v[n++] = y = lround(b[0].y * 10000);
			v[n++] = lround((b[0].x + b[0].w) * 10000) - x;
			v[n++] = lround((b[0].y + b[0].h) * 10000) - y;
		}
	}
	XChangeProperty(dpy, root, XInternAtom(dpy, "_SXN_ZONES", False), XA_CARDINAL, 32, PropModeReplace,
	                (unsigned char *)v, n);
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

/* The place along the top tile i goes to: its own, or beside it while the
 * one dragged takes a place between. */
static int
tileslot(int i)
{
	if (tiledrag < 0 || tiles[i].plus)
		return i;
	if (i == tiledrag)
		return tileto;
	if (tiledrag < i && i <= tileto)
		return i - 1;
	return tileto <= i && i < tiledrag ? i + 1 : i;
}

static void
aimtiles(void)
{
	int i;

	for (i = 0; i < ntiles; i++)
		tiles[i].tx = tiles[tileslot(i)].b.x;
}

/* Workspaces along the top, the ones the bar shows (bar/config.h's
 * mintags): the first five always, and any other with windows, in view or
 * urgent, as dwm's _SXN_BAR_STATE has them. Then a "+" for the first one
 * the bar doesn't show. */
static void
layoutstrip(void)
{
	unsigned long n, used = 0;
	long *state = wl ? NULL : cardinals(root, a_barstate, &n);
	int i, k, plus = -1, nold = ntiles;
	double total, x, room;
	Tile old[MAXTAGS];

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
		char *path = g_build_filename(g_get_user_state_dir(), "scionux", "workspaces", NULL), *t = NULL;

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
	memcpy(old, tiles, sizeof old);
	ntiles = 0;
	for (i = 0; i < ndesk && ntiles < MAXTAGS - 1; i++) {
		if (i < count_ || (used & (1ul << i)))
			tiles[ntiles++] = (Tile){ .tag = i, .removable = i == count_ - 1 && count_ > mintags };
		else if (plus < 0)
			plus = i;
	}
	if (plus >= 0)
		tiles[ntiles++] = (Tile){ .tag = plus, .plus = 1 };
	total = ntiles * tilew + (ntiles - 1) * tilegap;
	room = winw - 2 * margin;
	if (total > room) {   /* many in use: smaller, to fit */
		tilew = floor((room - (ntiles - 1) * tilegap) / (double)ntiles);
		tileh = round(tilew * monh / monw);
		total = ntiles * tilew + (ntiles - 1) * tilegap;
	}
	x = round((winw - total) / 2);
	for (i = 0; i < ntiles; i++, x += tilew + tilegap) {
		tiles[i].b = (Box){ x, stripmargin, tilew, tileh };
		tiles[i].fx = tiles[i].nx = x;
		tiles[i].fy = tiles[i].ny = stripmargin;
		for (k = 0; k < nold; k++)   /* from where it was */
			if (old[k].plus == tiles[i].plus && (tiles[i].plus || old[k].tag == tiles[i].tag)) {
				tiles[i].fx = tiles[i].nx = old[k].nx;
				tiles[i].fy = tiles[i].ny = old[k].ny;
			}
	}
	if (tiledrag >= ntiles || tileto >= ntiles || (tiledrag >= 0 && tiles[tiledrag].plus))
		tiledrag = -1;
	aimtiles();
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
		if (!wins[i].hidden && (wins[i].desk == ws || wins[i].desk == -1))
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
	held = wl ? 2 : 0;
	animating = 1;
	dirty = 1;
}

/* From where everything was last drawn; a window coming into view does so in
 * its place, growing a little. */
static void
depart(void)
{
	int i;

	for (i = 0; i < nwins; i++) {
		Win *w = &wins[i];
		Box b = w->to;

		if (w->area == Shown && w->wasarea == Shown) {
			w->from = w->now;
			w->vis0 = w->vis;
		} else if (w->area == Shown) {
			w->from = w->now = (Box){ b.x + b.w * (1 - growfrom) / 2, b.y + b.h * (1 - growfrom) / 2,
			                          b.w * growfrom, b.h * growfrom };
			w->vis0 = w->vis = 0;
		} else if (w->area != Off) {
			w->from = w->to;
		}
	}
}

/* Everything moves from where it was last drawn to its new place. */
static void
relayout(void)
{
	layout();
	depart();
	animate(movems, sto);
}

/* The workspaces move along the top, and what was moving goes on. */
static void
slidetiles(void)
{
	int i;

	aimtiles();
	for (i = 0; i < ntiles; i++) {
		tiles[i].fx = tiles[i].nx;
		tiles[i].fy = tiles[i].ny;
	}
	for (i = 0; i < nwins; i++)
		wins[i].wasarea = wins[i].area;
	depart();
	animate(movems, sto);
}

/* Another workspace's windows in place of those shown, without going there:
 * the desktop stays as it is until something is picked. */
static void
show(int tag)
{
	int i;

	peekat = 0;
	if (tag == ws)
		return;
	ws = tag;
	relayout();
	selected = -1;
	for (i = nwins - 1; i >= 0 && selected < 0; i--)
		if (wins[i].area == Shown)
			selected = i;
}

static void
beginclose(void)
{
	int i;

	if (closing)
		return;
	if (ws != cur) {   /* back to the one in view, where nothing has changed */
		ws = cur;
		layout();
		depart();
	}
	closing = 1;
	dragging = 0;
	pressed = -1;
	tiledrag = -1;
	for (i = 0; i < nwins; i++) {
		wins[i].from = wins[i].now;
		wins[i].vis0 = wins[i].vis;
		if (wins[i].area == Shown)
			wins[i].to = wins[i].home;
	}
	for (i = 0; i < ntiles; i++) {   /* a move of theirs is over, not to be made again */
		tiles[i].fx = tiles[i].nx;
		tiles[i].fy = tiles[i].ny;
	}
	animate(closems, 0);
}

/* ------------------------------------------------------------------ drawing */

static void
drawwin(cairo_t *cr, Win *w, Box b, double alpha)
{
	cairo_surface_t *pic;
	double r, lw, f, k;

	if (b.w < 1 || b.h < 1)
		return;
	ensurepix(w);
	r = radiusof(w, b);
	cairo_save(cr);
	dv_roundrect(cr, b.x, b.y, b.w, b.h, r);
	cairo_clip(cr);
	if (w->surf) {
		if (!wl)
			drawfrost(cr, w, b, alpha);
		k = f = b.w / w->pw;
		pic = shrunk(w->surf, w->pw, w->ph, &f, &w->half);
		cairo_translate(cr, b.x, b.y);
		cairo_scale(cr, f, b.h / w->ph * f / k);
		cairo_set_source_surface(cr, pic, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
		cairo_paint_with_alpha(cr, alpha);
		if (missing(w) > 0) {
			cairo_restore(cr);
			cairo_save(cr);
			dv_roundrect(cr, b.x, b.y, b.w, b.h, r);
			cairo_clip(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
			drawfrost(cr, w, b, alpha * missing(w));
		}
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
	cairo_surface_t *pic;
	double f, k;

	cairo_save(cr);
	if (wallsurf) {
		k = f = b.w / monw;
		pic = shrunk(wallsurf, sw, sh, &f, &wallhalf);
		cairo_translate(cr, b.x, b.y);
		cairo_scale(cr, f, b.h / monh * f / k);
		cairo_set_source_surface(cr, pic, -monx * k / f, -mony * k / f);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
		cairo_paint_with_alpha(cr, alpha);
	} else {
		dv_rgba(cr, theme.bg, alpha);
		cairo_rectangle(cr, b.x, b.y, b.w, b.h);
		cairo_fill(cr);
	}
	cairo_restore(cr);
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

	/* The size is kept, not read back from a picture: cairo drops a part of a
	 * pixel, so at a scale of 1.5 an odd one came back a unit short, and every
	 * frame drew every workspace again. */
	if (tilepicw != b.w || tilepich != b.h) {
		for (i = 0; i < MAXTAGS; i++)
			if (tilepics[i]) {
				cairo_surface_destroy(tilepics[i]);
				tilepics[i] = NULL;
			}
		tilepicw = b.w, tilepich = b.h;
	}
	if (*pic && !(tilestale & 1ul << t->tag))
		return *pic;
	if (!*pic)   /* a unit more than it shows, for that part of a pixel */
		*pic = cairo_surface_create_similar(bufsurf, CAIRO_CONTENT_COLOR, b.w + 1, b.h + 1);
	cr = cairo_create(*pic);
	drawwallpaper(cr, (Box){ 0, 0, b.w, b.h }, 1);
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

/* Tile i at b: ringed when it's the one shown (or what's dragged would go
 * there), its number in the accent when it's the one in view. */
static void
drawtile(cairo_t *cr, int i, Box b, int target)
{
	Tile *t = &tiles[i];
	PangoLayout *l;
	char num[16];
	int tw, th, on = t->tag == ws && !t->plus, here = t->tag == cur && !t->plus;
	int hot = hovertile == i && tiledrag < 0;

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
		dv_rgba(cr, here ? theme.accent : theme.fg, hot ? 0.5 : here ? 0.6 : edgealpha);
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
		snprintf(num, sizeof num, "%d", tiles[tileslot(i)].tag + 1);
		l = text(cr, num, labelsize, on || here ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, 0);
		pango_layout_get_pixel_size(l, &tw, &th);
		if (here)
			dv_rgba(cr, theme.accent, 1);
		else
			dv_rgba(cr, theme.fg, hot || on ? 0.9 : 0.55);
		cairo_move_to(cr, b.x + (b.w - tw) / 2, b.y + b.h + labelgap);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
}

/* The ring round a window at b. */
static void
drawring(cairo_t *cr, Win *w, Box b)
{
	dv_roundrect(cr, b.x - ringgap, b.y - ringgap, b.w + 2 * ringgap, b.h + 2 * ringgap, radiusof(w, b) + ringgap);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, border);
	cairo_stroke(cr);
}

/* A window's title, and where its pill goes: under it, or over its foot
 * where there's no room. */
static PangoLayout *
titleof(cairo_t *cr, Win *w, Box *pill)
{
	Box b = w->now;
	PangoLayout *l = text(cr, w->title, titlesize, PANGO_WEIGHT_NORMAL, pillmax - 2 * pillpad);
	int tw, th;

	pango_layout_get_pixel_size(l, &tw, &th);
	pill->w = tw + 2 * pillpad;
	pill->h = pillh;
	pill->x = round(b.x + (b.w - pill->w) / 2);
	pill->y = b.y + b.h + ringgap + pillgap;
	if (pill->y + pillh > winh - 4)
		pill->y = b.y + b.h - pillh - 10;
	pill->x = MAX(8, MIN(winw - pill->w - 8, pill->x));
	return l;
}

static void
drawpill(cairo_t *cr, Win *w)
{
	Box p;
	PangoLayout *l = titleof(cr, w, &p);
	int tw, th;

	pango_layout_get_pixel_size(l, &tw, &th);
	dv_roundrect(cr, p.x, p.y, p.w, p.h, p.h / 2);
	dv_rgba(cr, theme.bg, 0.94);
	cairo_fill_preserve(cr);
	dv_rgba(cr, theme.fg, 0.16);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	dv_rgba(cr, theme.fg, 1);
	cairo_move_to(cr, p.x + pillpad, p.y + (pillh - th) / 2.0);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	cairo_new_path(cr);   /* the title leaves its current point behind */
}

static void
drawclose(cairo_t *cr, Win *w)
{
	double cx = w->now.x + w->now.w - closesize / 2.0 - 8, cy = w->now.y + closesize / 2.0 + 8;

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

/* Whether two windows shown can trade places: both placed by the same
 * monitor's layout, and not one on the other, as monocle has them. (A window
 * manager that doesn't tell who places them can't do it out of view.) */
static int
tradable(int i, int k)
{
	Win *a = &wins[i], *b = &wins[k];

	return k != i && a->area == Shown && b->area == Shown && a->tiled && a->tiled == b->tiled &&
	       a->desk == b->desk && (a->tiled > 0 || ws == cur) &&
	       (a->home.x != b->home.x || a->home.y != b->home.y);
}

/* The window under (x, y) that i would trade places with, or -1. */
static int
tradeat(double x, double y, int i)
{
	int k;

	for (k = nwins - 1; k >= 0; k--)
		if (k != i && wins[k].area == Shown && inbox(wins[k].to, x, y))
			return tradable(i, k) ? k : -1;
	return -1;
}

/* How far the move under way has come, 0 to 1. Under Wayland its first frame
 * carries the pictures it needs, which takes dwl a moment: the clock starts
 * once that one is up, so the move itself runs whole. */
static double
progress(void)
{
	double t = 0;

	if (!animating)
		return 1;
	if (held == 1)
		animstart = now() - 16000;
	if (held)
		held--;
	if (!held)
		t = MIN(1.0, (now() - animstart) / (animms * 1000.0));
	if (t >= 1)
		animating = 0;
	return dv_easeout(t);
}

/* The workspaces on their way along the top. */
static void
movetiles(double e)
{
	int i;

	for (i = 0; i < ntiles; i++) {
		tiles[i].nx = tiles[i].fx + (tiles[i].tx - tiles[i].fx) * e;
		tiles[i].ny = tiles[i].fy + (tiles[i].b.y - tiles[i].fy) * e;
	}
}

static void wdraw(void);

static void
draw(void)
{
	cairo_t *cr;
	double e;
	int i, droptile = -1, deco;
	Win *w;

	if (wl) {
		wdraw();
		return;
	}
	cr = cairo_create(bufsurf);
	e = progress();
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
		movetiles(e);
		for (i = 0; i < ntiles; i++)
			if (i != tiledrag)
				drawtile(cr, i, (Box){ tiles[i].nx, tiles[i].ny, tiles[i].b.w, tiles[i].b.h },
				         i == droptile && (tiles[i].plus || tiles[i].tag != wins[pressed].desk));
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
		w->vis = w->vis0 + (1 - w->vis0) * e;
		if (i == front || (dragging && i == pressed))
			continue;
		drawwin(cr, w, w->now, w->vis);
	}
	if (front >= 0 && front < nwins && wins[front].area == Shown)
		drawwin(cr, &wins[front], wins[front].now, 1);

	if (!nshown && shown > 0.01) {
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
	if (!animating && !closing && !dragging && deco >= 0 && deco < nwins && wins[deco].area != Off) {
		w = &wins[deco];
		drawring(cr, w, w->now);
		if (w->title && *w->title)
			drawpill(cr, w);
		if (w->area == Shown && !keyboard_)
			drawclose(cr, w);
	}

	if (dragging && pressed >= 0 && pressed < nwins) {
		Box b = dragbox(&wins[pressed]);

		/* over one it would trade places with, it lets that one show through,
		 * and the mark is there instead */
		w = &wins[pressed];
		i = droptile < 0 ? tradeat(mousex, mousey, pressed) : -1;
		drawwin(cr, w, b, i < 0 ? 1 : dragalpha);
		if (i >= 0) {
			w = &wins[i];
			b = w->now;
			dv_roundrect(cr, b.x, b.y, b.w, b.h, radiusof(w, b));
			dv_rgba(cr, theme.accent, dropalpha);
			cairo_fill(cr);
		}
		drawring(cr, w, b);
	}

	/* a workspace being dragged, over everything, under the pointer */
	if (tiledrag >= 0) {
		tiles[tiledrag].nx = mousex - dragfx;
		tiles[tiledrag].ny = mousey - dragfy;
		drawtile(cr, tiledrag, (Box){ tiles[tiledrag].nx, tiles[tiledrag].ny, tilew, tileh }, 1);
	}

	cairo_destroy(cr);
	cairo_surface_flush(bufsurf);
	XCopyArea(dpy, buf, win, gc, 0, 0, dv_pixels(winw, xk), dv_pixels(winh, xk), 0, 0);
	XFlush(dpy);
	dirty = 0;
	lastdraw = now();
}

/* The same picture under Wayland, in layers. Our own surface is the wallpaper,
 * drawn once; over it lie the blur, the workspaces, each window, and the ring,
 * title and close button, each drawn again only when it changes. A frame says
 * where they go and how far they've faded in, and dwl's GPU does the rest:
 * drawing all of a Retina screen here took 50 ms a frame, and dwl had to take
 * 20 MB of it in. */

#define EDGE 16 /* px of nothing round a layer's picture: a place between whole
                   pixels, or one a little larger than it, shows some of it */

/* b on whole pixels: at a scale of 1.5 that's every other unit. */
static Box
whole(Box b)
{
	double k = dv_wscale(wsurf), x, y;
	int m = 1;

	while (m < 8 && fabs(m * k - round(m * k)) > 1e-6)
		m++;
	x = floor(b.x / m) * m, y = floor(b.y / m) * m;
	return (Box){ x, y, ceil((b.x + b.w) / m) * m - x, ceil((b.y + b.h) / m) * m - y };
}

/* Puts a layer's picture at b, which needn't be whole. */
static void
place(Layer *l, Box b, double alpha)
{
	Box o = whole(b);
	double kx = l->w / MAX(1, b.w), ky = l->h / MAX(1, b.h);
	double src[4] = { EDGE + (o.x - b.x) * kx, EDGE + (o.y - b.y) * ky, o.w * kx, o.h * ky };

	if (l->s)
		dv_wsubplace(l->s, (int)o.x, (int)o.y, (int)o.w, (int)o.h, src, alpha * fadealpha);
}

/* Out of sight, off every screen: dwl keeps its picture. */
static void
hide(Layer *l)
{
	if (l->s)
		dv_wsubplace(l->s, -30000, -30000, 1, 1, NULL, 1);
}

/* A new picture for a layer, w by h px, when key isn't what its last one was
 * drawn from; else NULL, and NULL until there's a buffer for it. */
static cairo_t *
redraw(Layer *l, double w, double h, const char *key)
{
	cairo_surface_t *out;
	cairo_t *cr;

	if (!l->s && !(l->s = dv_wsub(wsurf)))
		return NULL;
	if (l->key && !strcmp(l->key, key))
		return NULL;
	if (!(out = dv_wsubbuffer(l->s, (int)ceil(w - 1e-6) + 2 * EDGE, (int)ceil(h - 1e-6) + 2 * EDGE))) {
		again = 1;
		return NULL;
	}
	free(l->key);
	l->key = strdup(key);
	l->w = w, l->h = h;
	cr = cairo_create(out);
	cairo_translate(cr, EDGE, EDGE);
	return cr;
}

/* The same for b, in our units, to be drawn as it is on X. */
static cairo_t *
redrawbox(Layer *l, Box b, const char *key)
{
	double k = dv_wscale(wsurf);
	cairo_t *cr = redraw(l, b.w * k, b.h * k, key);

	if (cr) {
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		cairo_scale(cr, k, k);
		cairo_translate(cr, -b.x, -b.y);
	}
	return cr;
}

/* A window at b; widest is the width it'll have at most in the move under
 * way, so its picture is one for that, halved or whole, all the way. */
static void
placewin(Win *w, Box b, double widest, double alpha)
{
	double k = dv_wscale(wsurf), pw = w->surf ? w->pw : w->home.w, ph = w->surf ? w->ph : w->home.h, f, r;
	cairo_surface_t *pic;
	cairo_t *cr;
	char key[64];
	int n = 0;

	if (pw < 1 || ph < 1 || b.w < 1 || b.h < 1)
		return;
	while (n < HALVES && widest / pw * (1 << n) < 0.5)
		n++;
	f = k / (1 << n);
	snprintf(key, sizeof key, "%d %d %g %g", w->serial, n, pw * f, ph * f);
	if ((cr = redraw(&w->layer, pw * f, ph * f, key))) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_rectangle(cr, 0, 0, ceil(pw * f - 1e-6), ceil(ph * f - 1e-6));
		if (w->surf) {
			r = 0.75 / (1 << n);
			pic = shrunk(w->surf, w->pw, w->ph, &r, &w->half);
			cairo_scale(cr, k, k);
			cairo_set_source_surface(cr, pic, 0, 0);
			cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST); /* pixel for pixel */
			cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
			cairo_fill(cr);
			cairo_scale(cr, 1 / k, 1 / k);
			if (missing(w) > 0) {
				cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
				drawfrost(cr, w, (Box){ 0, 0, ceil(pw * f - 1e-6), ceil(ph * f - 1e-6) }, missing(w));
			}
		} else {
			dv_rgba(cr, theme.bg, 1);
			cairo_fill(cr);
		}
		/* what's outside its rounded shape goes */
		cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
		cairo_rectangle(cr, -EDGE, -EDGE, ceil(pw * f) + 2 * EDGE, ceil(ph * f) + 2 * EDGE);
		dv_roundrect(cr, 0, 0, pw * f, ph * f, radius * f);
		cairo_set_source_rgba(cr, 0, 0, 0, 1);
		cairo_fill(cr);
		cairo_destroy(cr);
	}
	place(&w->layer, b, alpha);
}

/* The blur with the scrim on it: a few pixels, which fill our surface. dwl
 * isn't told that it covers all: it would leave our own surface out then, and
 * send no word of its frames. */
static void
drawblur(void)
{
	int w = blursmall ? cairo_image_surface_get_width(blursmall) : 4;
	int h = blursmall ? cairo_image_surface_get_height(blursmall) : 4;
	double src[4] = { 0, (winy - mony) / monh * h, (double)w * winw / monw, (double)h * winh / monh };
	cairo_surface_t *out;
	cairo_t *cr;

	if (!lblur.s && !(lblur.s = dv_wsub(wsurf))) {
		fputs("sxn-mission: the compositor can't put layers together\n", stderr);
		exit(1);
	}
	if (!lblur.key && (out = dv_wsubbuffer(lblur.s, w, h))) {
		cr = cairo_create(out);
		if (blursmall) {
			cairo_set_source_surface(cr, blursmall, 0, 0);
			cairo_paint(cr);
		}
		dv_rgba(cr, theme.bg, blursmall ? scrimalpha : 1);
		cairo_paint(cr);
		cairo_destroy(cr);
		lblur.key = strdup("");
	}
	dv_wsubplace(lblur.s, 0, 0, winw, winh, src, shown * fadealpha);
}

/* The workspaces, drawn again when one looks or stands otherwise; a new
 * picture on one waits for the end of a move. */
static void
drawstrip(int droptile)
{
	Box b = whole((Box){ 0, 0, winw, stripbottom + 8 });
	GString *key = g_string_new(NULL);
	unsigned long stale = 0;
	cairo_t *cr;
	int i, target;

	g_string_printf(key, "%g %d", b.h, tiledrag);
	for (i = 0; i < ntiles; i++) {
		target = i == droptile && (tiles[i].plus || tiles[i].tag != wins[pressed].desk);
		g_string_append_printf(key, " %d,%d,%g,%g,%g,%g,%d%d%d%d%d", tiles[i].tag, tiles[tileslot(i)].tag,
			tiles[i].nx, tiles[i].ny, tiles[i].b.w, tiles[i].b.h, tiles[i].plus, target,
			hovertile == i && tiledrag < 0, tiles[i].removable && hovertile == i && !dragging, hovertileclose);
		if (!tiles[i].plus)
			stale |= tilestale & 1ul << tiles[i].tag;
	}
	g_string_append_printf(key, " %d %d", ws, cur);
	if (stale && !animating) {
		free(lstrip.key);
		lstrip.key = NULL;
	}
	if ((cr = redrawbox(&lstrip, b, key->str))) {
		for (i = 0; i < ntiles; i++)
			if (i != tiledrag)
				drawtile(cr, i, (Box){ tiles[i].nx, tiles[i].ny, tiles[i].b.w, tiles[i].b.h },
				         i == droptile && (tiles[i].plus || tiles[i].tag != wins[pressed].desk));
		cairo_destroy(cr);
	}
	g_string_free(key, TRUE);
	b.y -= (1 - shown) * stripbottom;
	place(&lstrip, b, shown);
}

/* The ring round w at b, filled in as well when it's to trade places. */
static void
placering(Win *w, Box b, int fill)
{
	Box o = { b.x - ringgap - border, b.y - ringgap - border, b.w + 2 * (ringgap + border), b.h + 2 * (ringgap + border) };
	char key[96];
	cairo_t *cr;

	snprintf(key, sizeof key, "%g %g %g %d", b.w, b.h, radiusof(w, b), fill);
	if (!dragging)
		o = whole(o);   /* still: as sharp as it can be */
	if (!dragging)
		snprintf(key + strlen(key), sizeof key - strlen(key), " %g %g", b.x, b.y);
	if ((cr = redrawbox(&lring, o, key))) {
		if (fill) {
			dv_roundrect(cr, b.x, b.y, b.w, b.h, radiusof(w, b));
			dv_rgba(cr, theme.accent, dropalpha);
			cairo_fill(cr);
		}
		drawring(cr, w, b);
		cairo_destroy(cr);
	}
	place(&lring, o, 1);
}

/* The layers one over another, told only when that changes. */
static void
restack(void)
{
	DvWsurface *want[LENGTH(stack)];
	Layer *over[] = { &lring, &lpill, &lclose, &ltile };
	int n = 0, i, top = dragging && pressed >= 0 ? pressed : front;

	want[n++] = lblur.s;
	want[n++] = lstrip.s;
	for (i = 0; i < nwins; i++)
		if (i != top && wins[i].layer.s)
			want[n++] = wins[i].layer.s;
	if (top >= 0 && top < nwins && wins[top].layer.s)
		want[n++] = wins[top].layer.s;
	for (i = 0; i < (int)LENGTH(over); i++)
		if (over[i]->s)
			want[n++] = over[i]->s;
	if (n == nstack && !memcmp(want, stack, n * sizeof *want))
		return;
	for (i = 0; i < n; i++)
		if (want[i])
			dv_wsubabove(want[i], i ? want[i - 1] : wsurf);
	memcpy(stack, want, n * sizeof *want);
	nstack = n;
}

/* Our own surface, shown at the next frame: the wallpaper where it is on the
 * screen. */
static void
drawwall(void)
{
	cairo_surface_t *out;
	cairo_t *cr;

	if (walled)
		return;
	if (!(out = dv_wbuffer(wsurf))) {
		again = 1;
		return;
	}
	cr = cairo_create(out);
	drawwallpaper(cr, (Box){ monx - winx, mony - winy, monw, monh }, 1);
	cairo_destroy(cr);
	dv_wopaque(wsurf);
	walled = 1;
}

static void
wdraw(void)
{
	Layer *all[] = { &lblur, &lstrip, &lring, &lpill, &lclose, &ltile };
	double e = progress();
	int i, droptile = -1, trade = -1, deco, ring = 0, pill = 0, shut = 0;
	char key[640];
	cairo_t *cr;
	Box b;
	Win *w;

	shown = sfrom + (sto - sfrom) * e;
	again = 0;
	if (redo) {
		for (i = 0; i < (int)LENGTH(all) + nwins; i++) {
			Layer *l = i < (int)LENGTH(all) ? all[i] : &wins[i - LENGTH(all)].layer;

			free(l->key);
			l->key = NULL;
		}
		redo = walled = 0;
	}
	dv_wcapturehold(wl, animating || closing);
	if (dragging && pressed >= 0)
		droptile = tileat(mousex, mousey);
	drawblur();
	movetiles(e);
	drawstrip(droptile);

	for (i = 0; i < nwins; i++) {
		w = &wins[i];
		if (w->area != Shown) {
			hide(&w->layer);
			continue;
		}
		w->now = lerp(w->from, w->to, e);
		w->vis = w->vis0 + (1 - w->vis0) * e;
		if (!dragging || i != pressed)
			placewin(w, w->now, animating ? MAX(w->from.w, w->to.w) : w->now.w, i == front ? 1 : w->vis);
	}

	if (!nshown) {
		b = whole((Box){ area_.x + area_.w / 2 - 200, area_.y + area_.h / 2 - 20, 400, 40 });
		snprintf(key, sizeof key, "none %g %g", b.x, b.y);
		if ((cr = redrawbox(&lpill, b, key))) {
			PangoLayout *l = text(cr, "No windows on this workspace", textsize, PANGO_WEIGHT_NORMAL, 0);
			int tw, th;

			pango_layout_get_pixel_size(l, &tw, &th);
			dv_rgba(cr, theme.fg, 0.55);
			cairo_move_to(cr, area_.x + (area_.w - tw) / 2, area_.y + (area_.h - th) / 2);
			pango_cairo_show_layout(cr, l);
			g_object_unref(l);
			cairo_destroy(cr);
		}
		place(&lpill, b, shown);
		pill = 1;
	}

	deco = keyboard_ ? selected : hover;
	if (!animating && !closing && !dragging && deco >= 0 && deco < nwins && wins[deco].area == Shown) {
		w = &wins[deco];
		placering(w, w->now, 0);
		ring = 1;
		if (w->title && *w->title) {
			cr = cairo_create(bufsurf);
			g_object_unref(titleof(cr, w, &b));
			cairo_destroy(cr);
			b = whole((Box){ b.x - 1, b.y - 1, b.w + 2, b.h + 2 });
			snprintf(key, sizeof key, "%g %g %g %.500s", b.x, b.y, b.w, w->title);
			if ((cr = redrawbox(&lpill, b, key))) {
				drawpill(cr, w);
				cairo_destroy(cr);
			}
			place(&lpill, b, 1);
			pill = 1;
		}
		if (!keyboard_) {
			b = whole(closebox(w));
			snprintf(key, sizeof key, "%g %g %d", b.x, b.y, hoverclose);
			if ((cr = redrawbox(&lclose, b, key))) {
				drawclose(cr, w);
				cairo_destroy(cr);
			}
			place(&lclose, b, 1);
			shut = 1;
		}
	}

	if (dragging && pressed >= 0 && pressed < nwins) {
		w = &wins[pressed];
		b = dragbox(w);
		trade = droptile < 0 ? tradeat(mousex, mousey, pressed) : -1;
		placewin(w, b, w->to.w, trade < 0 ? 1 : dragalpha);
		if (trade >= 0)
			placering(&wins[trade], wins[trade].now, 1);
		else
			placering(w, b, 0);
		ring = 1;
	}
	if (!ring)
		hide(&lring);
	if (!pill)
		hide(&lpill);
	if (!shut)
		hide(&lclose);

	if (tiledrag >= 0) {
		tiles[tiledrag].nx = mousex - dragfx;
		tiles[tiledrag].ny = mousey - dragfy;
		b = (Box){ tiles[tiledrag].nx - 4, tiles[tiledrag].ny - 4, tilew + 8, tileh + labelgap + labelsize + 16 };
		snprintf(key, sizeof key, "%d %d %d %g", tiles[tiledrag].tag, tileslot(tiledrag), cur, tilew);
		if ((cr = redrawbox(&ltile, b, key))) {
			drawtile(cr, tiledrag, (Box){ tiles[tiledrag].nx, tiles[tiledrag].ny, tilew, tileh }, 1);
			cairo_destroy(cr);
		}
		place(&ltile, b, 1);
	} else {
		hide(&ltile);
	}

	restack();
	if (leaving)
		dv_walpha(wsurf, 0);   /* the blur covers it, and fades off the workspace */
	drawwall();
	dv_wframe(wsurf);
	dirty = again;
	lastdraw = now();
}

/* dwl has drawn the last frame, so the next can go; or a tenth of a second
 * passed, since it doesn't tell while the screen is off. */
static int
framedue(void)
{
	return dv_wready(wsurf) || now() >= lastdraw + 100000;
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
	tiledrag = -1;
	leaving = now();
}

/* To a window: those of the workspace in view fly back to their places with
 * it on top; one on another is gone to as that workspace is. */
static void
go(int i)
{
	goto_ = wins[i].id;
	front = i;
	if (!wins[i].hidden && wins[i].desk >= 0 && wins[i].desk != cur)
		view(wins[i].desk);
	else
		beginclose();
}

/* Away without picking a window: to the workspace shown. */
static void
gotoshown(void)
{
	if (ws != cur)
		view(ws);
	else
		beginclose();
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
	dir = g_build_filename(g_get_user_state_dir(), "scionux", NULL);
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
	if (ws == tag)
		ws = tag - 1;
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

/* Two windows trade places; the overview follows when their new ones come
 * back. */
static void
swap(int i, int j)
{
	if (wl) {
		ask("swap %s %s", wins[i].tid, wins[j].tid);
		refresh();
	} else {
		message(root, a_swap, (long)wins[i].id, (long)wins[j].id, 0);
	}
}

/* Where tag t is once the workspace at from is taken out and put in at to, as
 * the window managers have it. */
static int
movedtag(int t, int from, int to)
{
	if (t == from)
		return to;
	if (from < t && t <= to)
		return t - 1;
	return to <= t && t < from ? t + 1 : t;
}

/* The zones' file, a line per workspace, with the workspaces' new numbers. */
static void
movezones(int from, int to)
{
	char *path = g_build_filename(g_get_user_state_dir(), "scionux", "zones", NULL), *data = NULL, **lines, *sp;
	GString *g = g_string_new(NULL);
	int i, t;

	if (g_file_get_contents(path, &data, NULL, NULL)) {
		lines = g_strsplit(data, "\n", -1);
		for (i = 0; lines[i]; i++) {
			if ((sp = strchr(lines[i], ' ')) && sscanf(lines[i], "%d", &t) == 1 && t >= 0 && t < DWMTAGS)
				g_string_append_printf(g, "%d%s\n", movedtag(t, from, to), sp);
			else if (*lines[i])
				g_string_append_printf(g, "%s\n", lines[i]);
		}
		g_file_set_contents(path, g->str, -1, NULL);
		g_strfreev(lines);
		g_free(data);
		restorezones();
	}
	g_string_free(g, TRUE);
	g_free(path);
}

/* A workspace to another place among them, its windows and all with it. It is
 * moved here at once, as the window manager will tell. */
static void
moveworkspace(int from, int to)
{
	cairo_surface_t *pics[MAXTAGS];
	unsigned long stale = 0;
	int i;

	if (wl) {
		ask("reorder %d %d", from, to);
		refresh();
	} else {
		message(root, a_movews, from, to, 0);
		movezones(from, to);
	}
	memcpy(pics, tilepics, sizeof pics);
	for (i = 0; i < MAXTAGS; i++) {
		tilepics[movedtag(i, from, to)] = pics[i];
		if (tilestale & 1ul << i)
			stale |= 1ul << movedtag(i, from, to);
	}
	tilestale = stale;
	for (i = 0; i < nwins; i++)
		if (wins[i].desk >= 0)
			wins[i].desk = movedtag(wins[i].desk, from, to);
	for (i = 0; i < ntiles; i++)
		if (!tiles[i].plus)
			tiles[i].tag = movedtag(tiles[i].tag, from, to);
	cur = movedtag(cur, from, to);
	ws = movedtag(ws, from, to);
	relayout();
}

/* ---------------------------------------------------------------- the input */

/* The place the workspace dragged would take: the nearest, or its own again
 * once it's pulled well below them. */
static void
dragtile(void)
{
	double x = mousex - dragfx, d, best = 1e18;
	int i, to = tiledrag;

	if (mousey - dragfy < stripbottom + tileh / 2)
		for (i = 0; i < ntiles; i++)
			if (!tiles[i].plus && (d = fabs(tiles[i].b.x - x)) < best) {
				best = d;
				to = i;
			}
	if (to != tileto) {
		tileto = to;
		slidetiles();
	}
	dirty = 1;
}

static void
droptile(void)
{
	int from = tiles[tiledrag].tag, to = tiles[tileto].tag;

	tiledrag = -1;
	if (from != to)
		moveworkspace(from, to);
	else
		slidetiles();
}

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
	t = -3 - pressed;
	if (pressed <= -3 && tiledrag < 0 && canmove && t < ntiles && !tiles[t].plus &&
	    hypot(x - pressx, y - pressy) >= dragstart &&
	    !(tiles[t].removable && inbox(tileclosebox(&tiles[t]), pressx, pressy))) {
		tiledrag = tileto = t;
		dragfx = pressx - tiles[t].b.x;
		dragfy = pressy - tiles[t].b.y;
		show(tiles[t].tag);
	}
	if (tiledrag >= 0) {
		dragtile();
		return;
	}
	h = winat(x, y);
	if (h >= 0 && wins[h].area == Shown && inbox(closebox(&wins[h]), x, y))
		c = 1;
	t = h < 0 ? tileat(x, y) : -1;
	tc = t >= 0 && tiles[t].removable && inbox(tileclosebox(&tiles[t]), x, y);
	/* resting on a workspace shows it; crossing one on the way doesn't */
	if (t < 0 || tiles[t].plus || tiles[t].tag == ws) {
		peekat = 0;
	} else if (!peekat || peektag != tiles[t].tag) {
		peekat = now() + peekms * 1000;
		peektag = tiles[t].tag;
	}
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
press(int x, int y, unsigned int button)
{
	int i = winat(x, y);

	if (closing)
		return;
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
	if (tiledrag >= 0) {
		mousex = x;
		mousey = y;
		dragtile();
		droptile();
		return;
	}
	if (dragging) {
		dragging = 0;
		t = tileat(x, y);
		if (t >= 0 && (tiles[t].plus || tiles[t].tag != wins[i].desk)) {
			if (tiles[t].plus)
				setcount(MAX(count_, tiles[t].tag + 1));   /* dropped on "+": a new one */
			move(i, tiles[t].tag);
		} else {
			Box b;
			int o = t < 0 ? tradeat(x, y, i) : -1;

			mousex = x;
			mousey = y;
			b = dragbox(&wins[i]);
			if (o >= 0)
				swap(i, o);
			relayout();
			wins[i].from = b;
		}
		hovertile = -1;
		return;
	}
	if (i >= 0) {
		if (winat(x, y) != i)
			return;
		if (wins[i].area == Shown && inbox(closebox(&wins[i]), x, y))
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
		} else {
			view(tiles[t].tag);
		}
	} else if (i == -2 && winat(x, y) < 0 && tileat(x, y) < 0) {
		gotoshown();
	}
}

/* The arrows: to the nearest window that way from the one selected, or with
 * trade, the one selected trades places with the nearest it can. */
static void
step(int dx, int dy, int trade)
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
		if (i == selected || wins[i].area != Shown || (trade && !tradable(selected, i)))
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
	if (best >= 0 && trade)
		swap(selected, best);
	else if (best >= 0)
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

/* Ctrl and Left or Right: the workspace beside the one shown, or with move,
 * the one shown to that one's place. */
static void
beside(int by, int move)
{
	int i, at = -1;

	for (i = 0; i < ntiles; i++)
		if (!tiles[i].plus && tiles[i].tag == ws)
			at = i;
	if (at < 0 || at + by < 0 || at + by >= ntiles || tiles[at + by].plus)
		return;
	if (!move)
		show(tiles[at + by].tag);
	else if (canmove)
		moveworkspace(ws, tiles[at + by].tag);
}

static void
keyact(KeySym ks, unsigned int state)
{
	if (closing)
		return;
	if (tiledrag >= 0) {   /* Escape puts it back; the rest waits */
		if (ks == XK_Escape) {
			tiledrag = -1;
			pressed = -1;
			slidetiles();
		}
		return;
	}
	if (ks == XF86XK_LaunchA || ks == XK_F3 || ks == XK_Escape) {
		beginclose();
		return;
	}
	if (ks >= XK_1 && ks <= XK_9) {
		if ((int)(ks - XK_1) < ndesk)
			view(ks - XK_1);
		return;
	}
	if (state & ControlMask) {
		if (ks == XK_Left || ks == XK_h || ks == XK_Right || ks == XK_l)
			beside(ks == XK_Left || ks == XK_h ? -1 : 1, state & ShiftMask);
		return;
	}
	keyboard_ = 1;
	switch (ks) {
	case XK_Left: case XK_h: step(-1, 0, state & ShiftMask); break;
	case XK_Right: case XK_l: step(1, 0, state & ShiftMask); break;
	case XK_Up: case XK_k: step(0, -1, state & ShiftMask); break;
	case XK_Down: case XK_j: step(0, 1, state & ShiftMask); break;
	case XK_Tab: cycle(state & ShiftMask ? -1 : 1); break;
	case XK_ISO_Left_Tab: cycle(-1); break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (selected >= 0 && wins[selected].area != Off)
			go(selected);
		else
			gotoshown();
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

	dv_xunits(ev, xk);
	if (ev->type == damagebase + XDamageNotify) {
		XDamageNotifyEvent *de = (XDamageNotifyEvent *)ev;

		XDamageSubtract(dpy, de->damage, None, None);
		if ((i = find(de->drawable)) >= 0) {
			wins[i].bknown = 0;   /* focus may have recoloured its border */
			wins[i].half.n = 0;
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
		    : (ev->xproperty.atom == a_desktop || ev->xproperty.atom == a_state || ev->xproperty.atom == a_geometry ||
		       ev->xproperty.atom == a_tiled)) {
			lastchange = now();   /* dwm writes several one after another */
			if (!changedat)
				changedat = lastchange;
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

/* What is due now, and the ms until the next thing is; -1 when there's none. */
static int
tick(void)
{
	long long t = now(), due, next = -1;

	if (leaving) {
		if (!wl || framedue())
			leave();
		return wl ? 100 : 16;
	}
	if (closing)
		peekat = changedat = 0;
	if (changedat) {
		due = MIN(lastchange + 8000, changedat + 50000);
		if (t >= due) {
			changedat = 0;
			reload();
			relayout();
		} else {
			next = due;
		}
	}
	if (peekat && t >= peekat)
		show(peektag);
	else if (peekat)
		next = next < 0 ? peekat : MIN(next, peekat);
	if (animating || dirty) {
		due = lastdraw + (wl ? 100000 : 16000);   /* Wayland: dwl's word that a frame is up comes first */
		if (wl ? framedue() : now() >= due) {
			draw();
			if (!animating && closing)
				finish();
			due = lastdraw + (wl ? 100000 : 16000);
		}
		if (animating || dirty)
			next = next < 0 ? due : MIN(next, due);
	}
	return next < 0 ? -1 : (int)MAX(0, (next - now() + 999) / 1000);
}

/* ------------------------------------------------------------------ Wayland */

static double bufk; /* bufsurf's scale; text is measured on it and workspaces' pictures made like it */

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
	bufsurf = dv_scaledimage(CAIRO_FORMAT_RGB24, 8, 8, bufk);
	redo = dirty = 1;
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
		pointer((int)e->x, (int)e->y);
		peekat = 0;   /* it opened under the pointer, which hasn't moved */
		break;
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

/* Whether a window shown has no picture yet. */
static int
lacking(void)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i].area == Shown && wins[i].cap && !wins[i].surf)
			return 1;
	return 0;
}

static int
wmain(void)
{
	static const char *const names[] = { "windows", "bar" };
	struct pollfd pfd[2];
	int i, n, timeout, ow[4], oh[4], lockfd;
	PangoLayout *l;
	cairo_t *cr;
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
		fputs("sxn-mission: the compositor lists no windows\n", stderr);
		return 1;
	}
	n = dv_woutputs(wl, ow, oh, 4);
	outw = n > 0 ? ow[0] : 1280, outh = n > 0 ? oh[0] : 720;
	sw = monw = outw, sh = monh = outh;
	monx = mony = 0;
	loadcolors();
	dv_winput(wl, winput, NULL);
	wsurf = dv_wlayer(wl, DV_WOVERLAY, DV_WANCHORTOP | DV_WANCHORBOTTOM | DV_WANCHORLEFT | DV_WANCHORRIGHT,
		0, 0, "sxn-mission", wconfigure, NULL);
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
	ws = cur;
	canmove = 1;
	layout();
	for (i = 0; i < nwins; i++) {
		wins[i].from = wins[i].area == Shown ? wins[i].home : wins[i].to;
		wins[i].now = wins[i].from;
		wins[i].vis0 = wins[i].vis = 1;
	}
	startcaptures();
	/* Its first frame is the screen as it is, so with the windows' pictures:
	 * they take dwl a frame or two, and meanwhile what else it needs is made
	 * (the first text is slow: it starts up the fonts). */
	dv_wpoll(wl, NULL, 0, 0);
	redo = 0;
	drawwall();
	drawblur();
	cr = cairo_create(bufsurf);
	l = text(cr, "1", labelsize, PANGO_WEIGHT_BOLD, 0);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	cairo_destroy(cr);
	for (i = 0; i < 15 && lacking(); i++)
		dv_wpoll(wl, NULL, 0, 10);
	/* the focused window, last in dwl's list, is the one selected */
	for (i = nwins - 1; i >= 0; i--)
		if (wins[i].area == Shown) {
			selected = i;
			break;
		}
	shown = 0;
	animate(openms, 1);

	for (;;) {
		timeout = tick();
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
	int n, i, composite, cerr;
	long *bar;
	unsigned long nbar;

	if (argc > 2 || (argc == 2 && strcmp(argv[1], "--restore"))) {
		fputs("usage: sxn-mission [--restore]\n", stderr);
		return 2;
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (argc == 2)
			return 0; /* dwl has no zones layout */
		if (!(wl = dv_wopen())) {
			fputs("sxn-mission: can't open the Wayland display\n", stderr);
			return 1;
		}
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-mission: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	/* At login, before dwm: the zones as they were left, for dwm to read. */
	if (argc == 2) {
		restorezones();
		XCloseDisplay(dpy);
		return 0;
	}
	a_mission = XInternAtom(dpy, "_SXN_MISSION", False);
	sel = dv_xselection(dpy, screen, "_SXN_MISSION");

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
		fputs("sxn-mission: needs the Composite and Damage extensions\n", stderr);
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
	a_geometry = XInternAtom(dpy, "_SXN_CLIENT_GEOMETRY", False);
	a_barstate = XInternAtom(dpy, "_SXN_BAR_STATE", False);
	a_rootpmap = XInternAtom(dpy, "_XROOTPMAP_ID", False);
	a_workspaces = XInternAtom(dpy, "_SXN_WORKSPACES", False);
	a_opacity = XInternAtom(dpy, "_NET_WM_WINDOW_OPACITY", False);
	a_swap = XInternAtom(dpy, "_SXN_SWAP", False);
	a_tiled = XInternAtom(dpy, "_SXN_TILED", False);
	a_movews = XInternAtom(dpy, "_SXN_MOVE_WORKSPACE", False);

	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	sw = dv_pixels(DisplayWidth(dpy, screen), 1 / xk);
	sh = dv_pixels(DisplayHeight(dpy, screen), 1 / xk);
	monx = mony = 0, monw = sw, monh = sh;
	if (XineramaIsActive(dpy) && (info = XineramaQueryScreens(dpy, &n))) {
		monx = (int)round(info[0].x_org / xk), mony = (int)round(info[0].y_org / xk);
		monw = dv_pixels(info[0].width, 1 / xk), monh = dv_pixels(info[0].height, 1 / xk);
		XFree(info);
	}
	/* Below the bar, which stays in view. */
	bar = cardinals(root, a_barstate, &nbar);
	winx = round(monx * xk) / xk;
	winy = (round(mony * xk) + (!bar || !nbar || bar[0] ? dv_pixels(barheight, xk) : 0)) / xk;
	if (bar)
		XFree(bar);
	winw = monw;
	winh = (int)ceil(monh - (winy - mony));
	loadcolors();

	/* Every window's picture is kept off screen while we're open, with or
	 * without a compositor. */
	XCompositeRedirectSubwindows(dpy, root, CompositeRedirectAutomatic);

	wa.override_redirect = True;
	wa.background_pixmap = None;
	wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
	win = XCreateWindow(dpy, root, (int)round(winx * xk), (int)round(winy * xk), dv_pixels(winw, xk),
	                    dv_pixels(winh, xk), 0, CopyFromParent, InputOutput, CopyFromParent,
	                    CWOverrideRedirect | CWBackPixmap | CWEventMask, &wa);
	XStoreName(dpy, win, "sxn-mission");
	XSetClassHint(dpy, win, &(XClassHint){ "sxn-mission", "sxn-mission" });
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	XChangeProperty(dpy, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&dialog, 1);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	XSetSelectionOwner(dpy, sel, win, CurrentTime);
	XSelectInput(dpy, root, PropertyChangeMask);

	buf = XCreatePixmap(dpy, win, dv_pixels(winw, xk), dv_pixels(winh, xk), DefaultDepth(dpy, screen));
	bufsurf = dv_xsurface(dpy, buf, DefaultVisual(dpy, screen), winw, winh, xk);
	gc = XCreateGC(dpy, buf, 0, NULL);
	loadwallpaper();
	loadmodel();
	ws = cur;
	canmove = supported(a_movews);
	layout();

	/* It opens from the screen as it is: each window where it stands. */
	for (i = 0; i < nwins; i++) {
		wins[i].from = wins[i].area == Shown ? wins[i].home : wins[i].to;
		wins[i].now = wins[i].from;
		wins[i].vis0 = wins[i].vis = 1;
		if (wins[i].id == (Window)cardinal(root, a_active, 0) && wins[i].area == Shown)
			selected = i;
	}
	shown = 0;
	animate(openms, 1);   /* so what's mapped is its start, not its end */
	draw();
	XMapRaised(dpy, win);
	if (!grab()) {
		fputs("sxn-mission: couldn't take the keyboard and pointer\n", stderr);
		return 1;
	}
	animstart = now();

	pfd.fd = ConnectionNumber(dpy);
	pfd.events = POLLIN;
	for (;;) {
		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			event(&ev);
		}
		poll(&pfd, 1, tick());
	}
}
