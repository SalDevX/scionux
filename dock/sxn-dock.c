/* sxn-dock: the dock, for the dwm and dwl sessions.
 *
 * An apps button, then the pinned apps, then whatever else is running, on a
 * see-through shelf that floats just off the bottom edge (or the left or
 * right one: ~/.config/scionux/dock/position). It stays out on an empty tag;
 * once the tag has a window it slides away until the pointer reaches its
 * edge, and a fullscreen window hides it altogether. Clicking an app brings
 * its window forward (again: the next one), or opens it; the middle button
 * opens another window; the right button offers to keep it in the dock, take
 * it out, or quit it, and every right-button menu ends with Dock Settings…,
 * the settings (Appearance's Dock section: the edge, the icons' size, when
 * it shows, its style). On the dock's own buttons it is the only row. Dragging
 * an app along the dock moves it there and keeps it in the dock in that
 * place.
 *
 * The apps button opens the app grid:
 * every app on a card in the middle of the screen, to search, open, keep in
 * the dock, or drag down onto it. `sxn-dock apps` opens and closes it from
 * outside (dwm's F4 and Super + Alt + Space); `sxn-dock apps close` only closes it,
 * which the lock asks before it takes the keyboard.
 *
 * It reads the windows from dwm's EWMH properties (dwm's config.h publishes
 * tags as desktops) and asks dwm for a window with _NET_ACTIVE_WINDOW. It
 * draws with cairo on an ARGB window. The Frosted style's blur is the
 * dock's own on X: it puts together what is behind it, the wallpaper and the
 * windows, and blurs that ("Behind the dock"), so its amount is its own; picom
 * has one for everything. Without a compositor it blurs the wallpaper alone.
 * Nothing is polled: it sleeps until X, its config folder, the app folders or
 * a menu has something to say, and runs a frame clock only while animating.
 *
 * Under dwl (WAYLAND_DISPLAY set) the dock is a layer surface along the
 * bottom, the size of the way in (the zone), with the dock drawn inside it
 * at its slide; the zone and the dock's visible part are its input region.
 * The windows come from the compositor's list (ext-foreign-toplevel-list,
 * matched to desktop files by app id), whether the workspace in view has one
 * or a fullscreen window from dwl's state in the runtime folder's "bar",
 * and a click asks dwl through its "request" FIFO (cycle, close). The app
 * grid is an overlay over the output holding the keyboard, and `sxn-dock
 * apps` asks through the folder's "dock-request" FIFO. */

#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <ctype.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrender.h>
#include <X11/XF86keysym.h>
#include <cairo-xlib.h>
#include <cairo.h>
#include <librsvg/rsvg.h>
#include <pango/pangocairo.h>

#include "scionux.h"
#include "config.h"
#include "look.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define MAXITEMS  128
#define MAXUNDER  32    /* windows behind the dock its blur shows */
#define ROOTEVENTS (PropertyChangeMask | StructureNotifyMask)
#define MAXWINS   64
#define MAXDIRS   16

enum { VisAlways, VisAuto, VisHidden };
static const char *visnames[]  = { "always", "first-app", "hidden" };
/* The screen edge it sits on, from ~/.config/scionux/dock/position. */
enum { PosBottom, PosLeft, PosRight };
static const char *posnames[]  = { "bottom", "left", "right" };
/* Its look, from ~/.config/scionux/dock/style and icons. */
static const char *iconnames[]  = { "mono", "theme", "colour" };

enum { NetClientList, NetCurrentDesktop, NetActiveWindow, NetWMDesktop, NetWMState,
	NetWMStateFullscreen, NetWMStateSkipTaskbar, NetWMIcon, NetWMWindowType, NetWMWindowTypeDock,
	SxnTheme, WMProtocols, WMDelete, ComptonShadow, SxnDockWindow, SxnDockApps, SxnPlaying, SxnIcon, SxnScale,
	XRootPmapId, AtomLast };
static const char *atomnames[AtomLast] = {
	"_NET_CLIENT_LIST", "_NET_CURRENT_DESKTOP", "_NET_ACTIVE_WINDOW", "_NET_WM_DESKTOP",
	"_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_SKIP_TASKBAR", "_NET_WM_ICON", "_NET_WM_WINDOW_TYPE",
	"_NET_WM_WINDOW_TYPE_DOCK", "_SXN_THEME", "WM_PROTOCOLS", "WM_DELETE_WINDOW",
	"_COMPTON_SHADOW", "_SXN_DOCK_WINDOW", "_SXN_DOCK_APPS", "_SXN_PLAYING", "_SXN_ICON",
	"_SXN_SCALE", "_XROOTPMAP_ID",
};

typedef struct Entry Entry;
struct Entry {
	char *id, *path, *name, *exec, *icon, *wmclass;
	char *generic, *comment, *keywords;
	char *lname, *lid, *search, *acronym; /* what the app grid's search looks at */
	int usable;   /* an application that isn't hidden and can be run */
	int listed;   /* and one for app menus: the app grid shows it */
	int terminal; /* Terminal=true: it runs in a terminal */
	int clicknew; /* X-Sxn-Dock-Click=new: a click always opens another window */
	Entry *next;
};

typedef struct {
	Window win;
	char *id;     /* under Wayland: the compositor's identifier for it */
	char *class, *instance;
	long desktop;
	int fullscreen;
	int skip;     /* asks to stay off taskbars, like the dashboard: not an app */
	int playing;  /* _SXN_PLAYING is 1: it is playing something (a ring turns on its icon) */
	unsigned icongen; /* the icons' generation its _SXN_ICON was put on it for */
	Entry *entry;
} Client;

typedef struct {
	char *key; /* the desktop file's id, or "wm:" and the window's class */
	Entry *entry;
	int pinned;
	Client *wins[MAXWINS];
	int nwins;
} Item;

typedef struct Icon Icon;
struct Icon { char *key; cairo_surface_t *surface; int mono; Icon *next; };

typedef struct Launch Launch;
struct Launch { char *key; double until; int nwins; Launch *next; };


static Display *dpy;
static int screen, sw, sh, composited;
static Window root, dockwin, zonewin;
static int fixesevent = -1;  /* XFixes' first event: a compositor came or went */
static double compgone;      /* when to believe it went: picom does for a moment to reread its settings */
static DvVisual vis;
static double xk = 1;       /* on X: the session's scale (dv_xscale), pixels to a unit */
static Atom atom[AtomLast];

/* Wayland: the dock's surface and its size, the grid's while it's open, the
 * pointer over the dock's surface (-1 away) and the buttons held (as X's
 * state mask), and dwl's state */
static DvWl *wl;
static DvWsurface *dsurf, *gsurf;
static int dsw, dsh, wantw, wanth, wregionset[8], wnregion = -1;
static int wpx = -1, wpy = -1, wbuttons;
static int woccupied, wfullscreen, needpresent;
static int runfd = -1, reqfd = -1, themewd = -1, wallwd = -1;
static char reqbuf[256];
static size_t reqlen;

static Entry *entries;
static char *appdirs[MAXDIRS];
static int nappdirs;
static Icon *icons;
static Launch *launches;

static Client *clients;
static int nclients;
static Item items[MAXITEMS];
static int nitems;
static char **pins;
static int npins;
static int nopinsfile; /* the pins are the defaults, not yet in the file */
static int visibility = VisAuto;
static int position = PosBottom;
static int style = StyleGlass;
/* The icons' style: silhouettes in the text's colour (and what has none in
 * its own colours), every icon repainted in the theme's colours, or each in
 * its own. */
enum { IconsMono, IconsTheme, IconsColour };
static int iconstyle;
static int opacity = shelfopacity, blur = blurdefault; /* the files opacity and blur */
/* and those of the same names; below 0 is the style's own */
static int shape, padding = shelfpadding, spacing = iconspacing, gap = shelfgap, magnify = iconmagnify;
static int corners = -1, outline = -1, outlinewidth = 1, outlinestrength = -1;
/* The colour picked for the icons (the file tint, "#rrggbb"): silhouettes
 * are drawn in it and the theme's colours made round it, not the accent.
 * ink is what the dock draws silhouettes in: the tint or, on Frosted, the
 * text's colour, made to read on what is behind the dock. */
static double tint[3], ink[3];
static int tinted;
static int wantsize = defaulticon; /* ~/.config/scionux/dock/size */
static int iconsize = defaulticon; /* that, or less when the dock wouldn't fit along its edge */

static long curdesk, placeddesk = -1;
static Window active;
static DvTheme theme;

/* What is on screen */
static int occupied, fullscreen, autohide, revealed, shown;
static int holdfd = -1, held;    /* Appearance or the settings are open: it stays out */
static int dockmapped, zonemapped, zonebig;
static int hover = -1, pressed = -1;
static char **order; /* the dock's order for the session: an app keeps its slot while it stays */
static int norder;
static char *dragkey;           /* the app being dragged */
static int dragslot = -1, dropslot = -1, dragged;
static double dragoffset, pressx, pressy;
static unsigned int pressbutton;
static double shifts[MAXITEMS]; /* how far each app is drawn from its slot */
/* The dock's own buttons come first: Mission Control (the dashboard, as the
 * MacBook's F3 key), then the apps button. The apps follow, app i in slot
 * FIXED + i. */
enum { MissionSlot, AppsSlot, FIXED };
static double hoverscales[MAXITEMS + FIXED];
static double tuck, tuckfrom, tuckto, tuckstart, tuckdur;
static double hidedeadline, lasttick, lastring;
static int ringing; /* an app on the dock is playing: its ring turns */
static int needring; /* only the rings moved: drawrings(), not draw() */
static double part[4];             /* the part being drawn, in units; no width: all of it */
static cairo_surface_t *dockimg; /* the dock as draw() last drew it, rings aside */
static cairo_surface_t *docksurf; /* the dock's window, kept: making one asks the server */
static int needslots;                       /* icons changed size and nothing else did: those in stale[] */
static char stale[MAXITEMS + FIXED];
static int needrebuild, needupdate, needdraw, needrescan, needconfig;

static struct { pid_t pid; int fd; char *key; char buf[512]; size_t len; } menu = { .fd = -1 };
static struct { pid_t pid; int fd; } settings = { 0, -1 }; /* the settings panel, while open */
static char confdir[PATH_MAX];

/* The app grid */
typedef struct { Entry *e; int score; } Match;
static Window gridwin;
static int gridopen, gridgrabbed, needgrid;
static double grabuntil;
static Match *gridapps;          /* what's on show, in order */
static int ngridapps, gridsel, gridhover = -1, gridscroll;
static char gridfilter[256];
static char *gridmenu;           /* the app whose menu is open */
static int menux, menuy, menuw, menuh, menuhover = -1;
static int gridpressed = -1, gridpressmenu = -1;
static unsigned int gridbutton;
static double gpressx, gpressy;
static char *griddrag;           /* the app being dragged down to the dock */
static double gdragx, gdragy;
static int incoming = -1;        /* where in the dock it would land */
static Icon *gicons;
static char **versions;          /* desktop id, version, ... */
static int nversions;
static struct { pid_t pid; int fd; char *buf; size_t len, cap; } vscan = { .fd = -1 };
static struct { int cellw, cellh, columns, line, vline, cardx, cardy, cardw, cardh, viewx, viewy, vieww, viewh; } g;

static int pinned(const char *key);
static Item *finditem(const char *key);
static void wpresent(void);
static void closeclient(Client *c);

/* A slot along the dock: an icon and the space between two. Across it, the
 * shelf is as thick as an icon and its padding, shelfinset clear on both
 * sides; headroom is what a grown icon needs over that. */
static int slot(void) { return iconsize + spacing; }
static double hoverscale(void) { return 1 + magnify / 100.0; }
static int across(void) { return iconsize + 2 * (padding + shelfinset); }
static int thick(void) { return iconsize + 2 * padding; }
static int headroom(void) { return MAX(0, (int)ceil(iconsize * (hoverscale() - 1) - 1e-9) - padding - shelfinset); }
/* From the slots to the screen edge: the shelf is against it unless an island. */
static int edgegap(void) { return (shape == ShapeIsland ? gap : 0) - shelfinset; }
static double shelfround(void) { return shape == ShapeFull ? 0 : cornerradius(corners, style, thick()); }
static int nslots(void) { return nitems + FIXED; }
/* The apps in the dock, less one being dragged down from the app grid. */
static int kept(void) { return nitems - (griddrag && finditem(griddrag)); }
/* Slots on show: with an app on its way from the app grid, a gap for it. */
static int dockslots(void) { return griddrag ? FIXED + kept() + (incoming >= 0) : nslots(); }
/* From the shelf's end to its first slot: an icon is as far from the end as
 * from the sides, and a bit, further in rounder corners. */
static int
endpad(int size)
{
	int round_ = corners < 0 ? 0 : (int)lround(0.3 * (shelfround() - cornerradius(-1, style, thick())));
	int pad = padding + 4 + MAX(0, round_) - spacing / 2, grown = (int)ceil(size * magnify / 200.0) - spacing / 2;

	return MAX(2, MAX(pad, grown));
}
static int vertical(void) { return position != PosBottom; }
/* On a side the full shape keeps clear of the bar. */
static int fulllength(void) { return vertical() ? sh - dv_px(26) : sw; }
static int dockw(void) { return shape == ShapeFull ? fulllength() : dockslots() * slot() + 2 * endpad(iconsize); }
static int firstslot(void) { return (dockw() - dockslots() * slot()) / 2; }
static int dockh(void) { return headroom() + across() + edgegap(); }

/* A strip along the dock's edge of a screen scrw by scrh, centred on it:
 * along long, across deep, and off further out past the edge (the slide). */
static void
edgerect(int along, int across, int off, int scrw, int scrh, int *x, int *y, int *w, int *h)
{
	switch (position) {
	case PosLeft:
		*x = -off, *y = shape == ShapeFull ? scrh - along : (scrh - along) / 2, *w = across, *h = along;
		break;
	case PosRight:
		*x = scrw - across + off, *y = shape == ShapeFull ? scrh - along : (scrh - along) / 2, *w = across, *h = along;
		break;
	default:
		*x = (scrw - along) / 2, *y = scrh - across + off, *w = along, *h = across;
	}
}

/* The dock is laid out as a strip, whichever edge it is on: u along it from
 * its first slot, v across it with the screen edge at v = dockh(). These
 * turn the strip into the picture's x and y, and back. */
static void
tophys(double u, double v, double *x, double *y)
{
	switch (position) {
	case PosLeft:  *x = dockh() - v, *y = u; break;
	case PosRight: *x = v, *y = u; break;
	default:       *x = u, *y = v;
	}
}

static void
tostrip(int x, int y, int *u, int *v)
{
	switch (position) {
	case PosLeft:  *u = y, *v = dockh() - x; break;
	case PosRight: *u = y, *v = x; break;
	default:       *u = x, *v = y;
	}
}

/* A rectangle of the strip, in the picture. */
static void
physrect(double u, double v, double w, double h, double *x, double *y, double *pw, double *ph)
{
	double x0, y0, x1, y1;

	tophys(u, v, &x0, &y0);
	tophys(u + w, v + h, &x1, &y1);
	*x = fmin(x0, x1), *y = fmin(y0, y1), *pw = fabs(x1 - x0), *ph = fabs(y1 - y0);
}

/* The dock's picture: the strip, standing up on the left or right. */
static int imgw(void) { return vertical() ? dockh() : dockw(); }
static int imgh(void) { return vertical() ? dockw() : dockh(); }

static double
now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void *
ecalloc(size_t n, size_t size)
{
	void *p = calloc(n, size);

	if (!p) {
		perror("sxn-dock");
		exit(1);
	}
	return p;
}

static char *
xstrdup(const char *s)
{
	char *p = strdup(s ? s : "");

	if (!p) {
		perror("sxn-dock");
		exit(1);
	}
	return p;
}

static char *
trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r'))
		*--e = '\0';
	return s;
}

static int
endswith(const char *s, const char *suffix)
{
	size_t n = strlen(s), m = strlen(suffix);

	return n >= m && !strcmp(s + n - m, suffix);
}

static int
xerror(Display *d, XErrorEvent *e)
{
	(void)d;
	(void)e;
	return 0; /* windows go away under us all the time */
}

/* ------------------------------------------------------------ X properties */

static unsigned char *
getprop(Window w, Atom a, Atom type, unsigned long *n)
{
	Atom real;
	int format;
	unsigned long extra;
	unsigned char *data = NULL;

	*n = 0;
	if (XGetWindowProperty(dpy, w, a, 0L, 1L << 24, False, type, &real, &format,
		n, &extra, &data) != Success || !data) {
		*n = 0;
		return NULL;
	}
	if (real != type) {
		XFree(data);
		*n = 0;
		return NULL;
	}
	return data;
}

static long
getcardinal(Window w, Atom a, long def)
{
	unsigned long n;
	long *v = (long *)getprop(w, a, XA_CARDINAL, &n), r = def;

	if (v) {
		if (n)
			r = v[0];
		XFree(v);
	}
	return r;
}

/* --------------------------------------------------------------- the theme */


static cairo_surface_t *ringimg; /* the playing ring, drawn once a theme, turned each frame */

static void
loadcolors(void)
{
	dv_themeload(&theme);
	if (ringimg) {
		cairo_surface_destroy(ringimg);
		ringimg = NULL;
	}
}

/* ------------------------------------------------------------ desktop files */

static void
freeentries(void)
{
	Entry *e, *next;

	for (e = entries; e; e = next) {
		next = e->next;
		free(e->id);
		free(e->path);
		free(e->name);
		free(e->exec);
		free(e->icon);
		free(e->wmclass);
		free(e->generic);
		free(e->comment);
		free(e->keywords);
		free(e->lname);
		free(e->lid);
		free(e->search);
		free(e->acronym);
		free(e);
	}
	entries = NULL;
}

static Entry *
findentry(const char *id)
{
	Entry *e;

	for (e = entries; e; e = e->next)
		if (!strcmp(e->id, id))
			return e->usable ? e : NULL;
	return NULL;
}

static int
known(const char *id)
{
	Entry *e;

	for (e = entries; e; e = e->next)
		if (!strcmp(e->id, id))
			return 1;
	return 0;
}

static char *
lowered(const char *s)
{
	char *l = xstrdup(s), *p;

	for (p = l; *p; p++)
		*p = tolower((unsigned char)*p);
	return l;
}

/* Whether a ;-separated list of desktops names the session's. */
static int
fordesktop(const char *list)
{
	char desks[256], *d, *save, want[512], *w, *wsave;
	const char *cur = getenv("XDG_CURRENT_DESKTOP");

	snprintf(desks, sizeof desks, "%s", cur ? cur : "");
	for (d = strtok_r(desks, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		snprintf(want, sizeof want, "%s", list);
		for (w = strtok_r(want, ";", &wsave); w; w = strtok_r(NULL, ";", &wsave))
			if (!strcasecmp(trim(w), d))
				return 1;
	}
	return 0;
}

/* TryExec: whether the program is there to run. */
static int
runnable(const char *prog)
{
	char path[PATH_MAX], *dirs, *d, *save;
	const char *env = getenv("PATH");
	int found = 0;

	if (strchr(prog, '/'))
		return !access(prog, X_OK);
	dirs = xstrdup(env ? env : "/usr/local/bin:/usr/bin");
	for (d = strtok_r(dirs, ":", &save); d && !found; d = strtok_r(NULL, ":", &save)) {
		snprintf(path, sizeof path, "%s/%s", d, prog);
		found = !access(path, X_OK);
	}
	free(dirs);
	return found;
}

/* What the app grid's search looks at: the name,
 * generic name, comment, keywords and id, and the first letter of each word
 * in them, camelCase split. */
static void
searchable(Entry *e)
{
	char all[4096], acro[256], prev = 0, c;
	const char *s;
	size_t n = 0;
	int inword = 0, alnum;

	e->lname = lowered(e->name);
	snprintf(all, sizeof all, "%s", e->id);
	if (endswith(all, ".desktop"))
		all[strlen(all) - 8] = '\0';
	e->lid = lowered(all);
	snprintf(all, sizeof all, "%s %s %s %s %s", e->name, e->generic ? e->generic : "",
		e->comment ? e->comment : "", e->keywords ? e->keywords : "", e->lid);
	e->search = lowered(all);
	snprintf(all, sizeof all, "%s %s %s %s", e->name, e->generic ? e->generic : "",
		e->keywords ? e->keywords : "", e->lid);
	for (s = all; *s && n < sizeof acro - 1; s++) {
		c = *s;
		alnum = !(c & 0x80) && isalnum((unsigned char)c);
		if (alnum && (!inword || ((islower((unsigned char)prev) || isdigit((unsigned char)prev)) && isupper((unsigned char)c))))
			acro[n++] = tolower((unsigned char)c);
		inword = alnum;
		prev = c;
	}
	acro[n] = '\0';
	e->acronym = xstrdup(acro);
}

static void
parseentry(const char *path, const char *id)
{
	char line[4096], *eq, *k, *v;
	int inmain = 0, app = 0, hidden = 0, nodisplay = 0, shows = 1;
	Entry *e = ecalloc(1, sizeof *e);
	FILE *f;

	e->id = xstrdup(id);
	e->path = xstrdup(path);
	e->next = entries;
	entries = e; /* even an unusable one hides the same id further down */
	if (!(f = fopen(path, "r")))
		return;
	while (fgets(line, sizeof line, f)) {
		k = trim(line);
		if (*k == '[') {
			inmain = !strcmp(k, "[Desktop Entry]");
			continue;
		}
		if (!inmain || *k == '#' || !(eq = strchr(k, '=')))
			continue;
		*eq = '\0';
		k = trim(k);
		v = trim(eq + 1);
		if (!strcmp(k, "Type"))
			app = !strcmp(v, "Application");
		else if (!strcmp(k, "Name") && !e->name)
			e->name = xstrdup(v);
		else if (!strcmp(k, "Exec") && !e->exec)
			e->exec = xstrdup(v);
		else if (!strcmp(k, "Icon") && !e->icon)
			e->icon = xstrdup(v);
		else if (!strcmp(k, "StartupWMClass") && !e->wmclass)
			e->wmclass = xstrdup(v);
		else if (!strcmp(k, "Hidden"))
			hidden = !strcmp(v, "true");
		else if (!strcmp(k, "X-Sxn-Dock-Click"))
			e->clicknew = !strcmp(v, "new");
		else if (!strcmp(k, "NoDisplay"))
			nodisplay = !strcmp(v, "true");
		else if (!strcmp(k, "Terminal"))
			e->terminal = !strcmp(v, "true");
		else if (!strcmp(k, "GenericName") && !e->generic)
			e->generic = xstrdup(v);
		else if (!strcmp(k, "Comment") && !e->comment)
			e->comment = xstrdup(v);
		else if (!strcmp(k, "Keywords") && !e->keywords)
			e->keywords = xstrdup(v);
		else if (!strcmp(k, "OnlyShowIn"))
			shows = shows && fordesktop(v);
		else if (!strcmp(k, "NotShowIn"))
			shows = shows && !fordesktop(v);
		else if (!strcmp(k, "TryExec"))
			shows = shows && runnable(v);
	}
	fclose(f);
	e->usable = app && !hidden && e->exec;
	e->listed = e->usable && !nodisplay && shows && e->name;
	if (!e->name)
		e->name = xstrdup(id);
	if (e->keywords)
		for (v = e->keywords; *v; v++)
			*v = *v == ';' ? ' ' : *v;
	searchable(e);
}

static void
scanentries(void)
{
	char path[PATH_MAX];
	struct dirent *d;
	DIR *dir;
	int i;

	freeentries();
	for (i = 0; i < nappdirs; i++) {
		if (!(dir = opendir(appdirs[i])))
			continue;
		while ((d = readdir(dir))) {
			if (!endswith(d->d_name, ".desktop") || known(d->d_name))
				continue;
			snprintf(path, sizeof path, "%s/%s", appdirs[i], d->d_name);
			parseentry(path, d->d_name);
		}
		closedir(dir);
	}
}

static int
same(const char *a, const char *b)
{
	return a && b && *a && !strcasecmp(a, b);
}

/* The desktop file a window belongs to: the one naming its instance, then
 * its class (an instance is the more particular: `mpv --x11-name=x` is class
 * mpv, instance x, and belongs to x's entry, not mpv's), then the one named
 * after it (whole, or the last part of a reverse-DNS id), then the one
 * running a program of that name. */
static Entry *
matchentry(const char *class, const char *instance)
{
	char base[256], *dot, *sp, *slash;
	Entry *e;

	for (e = entries; e; e = e->next)
		if (e->usable && same(e->wmclass, instance))
			return e;
	for (e = entries; e; e = e->next)
		if (e->usable && same(e->wmclass, class))
			return e;
	for (e = entries; e; e = e->next) {
		if (!e->usable)
			continue;
		snprintf(base, sizeof base, "%s", e->id);
		base[strlen(base) - strlen(".desktop")] = '\0';
		if (same(base, class) || same(base, instance))
			return e;
		if ((dot = strrchr(base, '.')) && (same(dot + 1, class) || same(dot + 1, instance)))
			return e;
	}
	for (e = entries; e; e = e->next) {
		if (!e->usable)
			continue;
		snprintf(base, sizeof base, "%s", e->exec);
		if ((sp = strchr(base, ' ')))
			*sp = '\0';
		slash = strrchr(base, '/');
		if (same(slash ? slash + 1 : base, instance) || same(slash ? slash + 1 : base, class))
			return e;
	}
	return NULL;
}

/* -------------------------------------------------------------------- icons */




/* The theme icons are repainted in on a ground: its own, or with the picked
 * colour, made to read there, as its accent. */
static DvTheme
icontheme(const double ground[3])
{
	DvTheme t = theme;

	if (tinted)
		dv_readable(tint, ground, iconcontrast, t.accent);
	return t;
}

/* Our own drawing of an app the theme has no silhouette for, by its icon
 * name, in icons/ beside the binary: kept here, as the app's own install
 * would undo a desktop file's. */
static void
setupicons(void)
{
	char path[PATH_MAX], *p;
	ssize_t n;

	if ((n = readlink("/proc/self/exe", path, sizeof path - 7)) > 0) {
		path[n] = '\0';
		if ((p = strrchr(path, '/'))) {
			strcpy(p, "/icons");
			dv_iconsetup(path);
			return;
		}
	}
	dv_iconsetup(NULL);
}

static void
setupappdirs(void)
{
	char path[PATH_MAX], *dirs, *tok, *save;
	const char *home = getenv("HOME"), *datahome = getenv("XDG_DATA_HOME"), *datadirs = getenv("XDG_DATA_DIRS");

	if (datahome && *datahome)
		snprintf(path, sizeof path, "%s/applications", datahome);
	else
		snprintf(path, sizeof path, "%s/.local/share/applications", home ? home : "");
	appdirs[nappdirs++] = xstrdup(path);
	dirs = xstrdup(datadirs && *datadirs ? datadirs : "/usr/local/share:/usr/share");
	for (tok = strtok_r(dirs, ":", &save); tok && nappdirs < MAXDIRS; tok = strtok_r(NULL, ":", &save)) {
		snprintf(path, sizeof path, "%s/applications", tok);
		appdirs[nappdirs++] = xstrdup(path);
	}
	free(dirs);
}




/* The icon a window carries itself, for apps without a desktop file, size
 * units square. */
static cairo_surface_t *
windowicon(Window w, int size)
{
	int px = dv_pixels(size, xk);
	unsigned long n, i, best = 0, bw = 0, bh = 0, iw, ih, k;
	long *d = (long *)getprop(w, atom[NetWMIcon], XA_CARDINAL, &n);
	cairo_surface_t *src, *s;
	unsigned char *pix;
	unsigned long a, r, g, b, v;
	int stride;
	cairo_t *cr;

	if (!d)
		return NULL;
	for (i = 0; i + 2 < n; i += 2 + iw * ih) {
		iw = d[i];
		ih = d[i + 1];
		if (!iw || !ih || i + 2 + iw * ih > n)
			break;
		/* the smallest one at least px wide, else the largest */
		if (!bw || (bw < (unsigned long)px ? iw > bw : (iw >= (unsigned long)px && iw < bw))) {
			best = i;
			bw = iw;
			bh = ih;
		}
	}
	if (!bw) {
		XFree(d);
		return NULL;
	}
	src = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
	pix = cairo_image_surface_get_data(src);
	stride = cairo_image_surface_get_stride(src);
	for (k = 0; k < bw * bh; k++) {
		v = d[best + 2 + k];
		a = v >> 24 & 0xff;
		r = (v >> 16 & 0xff) * a / 255;
		g = (v >> 8 & 0xff) * a / 255;
		b = (v & 0xff) * a / 255;
		*(uint32_t *)(pix + (k / bw) * stride + (k % bw) * 4) = a << 24 | r << 16 | g << 8 | b;
	}
	cairo_surface_mark_dirty(src);
	XFree(d);

	s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	cr = cairo_create(s);
	cairo_scale(cr, (double)px / bw, (double)px / bh);
	cairo_set_source_surface(cr, src, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(src);
	cairo_surface_set_device_scale(s, (double)px / size, (double)px / size);
	return s;
}

static int
iconpx(void)
{
	return (int)ceil(iconsize * hoverscale());
}

static Icon *
geticon(Item *it)
{
	cairo_surface_t *s = NULL;
	int themed = 0;
	Icon *ic;

	for (ic = icons; ic; ic = ic->next)
		if (!strcmp(ic->key, it->key))
			return ic->surface ? ic : NULL;
	/* silhouettes come from the theme's small set; colour from the set
	 * for the size drawn (Gruvbox's 48px set is in colour) */
	int lookup = iconstyle != IconsMono ? (iconpx() > 48 ? iconpx() : 48) : iconlookup;

	if (it->entry)
		themed = !!(s = dv_icon(it->entry->icon, lookup, iconpx()));
	if (!s && it->nwins && !wl)
		s = windowicon(it->wins[0]->win, iconpx());
	if (!s && it->nwins && wl) /* no window icons there: the theme's by app id */
		themed = !!(s = dv_icon(it->wins[0]->class, lookup, iconpx()));
	if (!s && it->entry)
		themed = !!(s = dv_icon("application-x-executable", lookup, iconpx()));
	ic = ecalloc(1, sizeof *ic);
	ic->key = xstrdup(it->key);
	ic->next = icons;
	icons = ic;
	if (!s)
		return NULL; /* kept too: looking through the icon theme takes 10 ms, too long for each frame */
	ic->surface = s;
	ic->mono = iconstyle == IconsMono && tinticons && themed && dv_iconmono(s);
	if (iconstyle == IconsTheme) {
		DvTheme t = theme;

		if (tinted)
			memcpy(t.accent, ink, sizeof t.accent);
		dv_icontheme(s, &t);
	}
	return ic;
}

/* Bumped when the icons are forgotten (their style or size changed), so
 * each window's _SXN_ICON is put on it again. */
static unsigned icongen = 1;

static void
forgeticons(void)
{
	Icon *ic, *next;

	icongen++;
	for (ic = icons; ic; ic = next) {
		next = ic->next;
		if (ic->surface)
			cairo_surface_destroy(ic->surface);
		free(ic->key);
		free(ic);
	}
	icons = NULL;
}

/* The icons that weren't found are looked for again: a window may set its own
 * late, and a new one may have what the last hadn't. */
static void
retryicons(void)
{
	Icon **at = &icons, *ic;

	while ((ic = *at)) {
		if (ic->surface) {
			at = &ic->next;
			continue;
		}
		*at = ic->next;
		free(ic->key);
		free(ic);
	}
}

/* dwm's title bars show each window's icon as the dock does: the dock puts
 * it on the window as _SXN_ICON, a CARDINAL (1 for a silhouette, which the
 * dock tints in the text colour and the bar does too) and then a picture as
 * _NET_WM_ICON's (width, height, ARGB not premultiplied), 32 units. Only for
 * windows matched to a desktop file: a window's own icon is its
 * _NET_WM_ICON already. Once per window, again when the icons' style
 * changes. X only. */
static void
publishicons(void)
{
	static const int px = 32;
	int i, j, lookup = iconstyle != IconsMono ? 48 : iconlookup, w = 0, h = 0, x, y, stride;
	cairo_surface_t *s;
	unsigned long *data, a, v;
	unsigned char *row;
	Client *c;

	for (i = 0; i < nitems; i++) {
		if (!items[i].entry || !items[i].entry->icon)
			continue;
		s = NULL;
		data = NULL;
		for (j = 0; j < items[i].nwins; j++) {
			c = items[i].wins[j];
			if (c->icongen == icongen)
				continue;
			c->icongen = icongen;
			if (!data) {
				if (!(s = dv_icon(items[i].entry->icon, lookup, px)))
					break;
				if (cairo_image_surface_get_format(s) != CAIRO_FORMAT_ARGB32) {
					cairo_surface_destroy(s);
					break;
				}
				if (iconstyle == IconsTheme) {
					DvTheme t = icontheme(theme.bg);
					dv_icontheme(s, &t);
				}
				cairo_surface_flush(s);
				w = cairo_image_surface_get_width(s);
				h = cairo_image_surface_get_height(s);
				stride = cairo_image_surface_get_stride(s);
				data = ecalloc(3 + w * h, sizeof *data);
				data[0] = iconstyle == IconsMono && tinticons && dv_iconmono(s);
				data[1] = w;
				data[2] = h;
				for (y = 0; y < h; y++) {
					row = cairo_image_surface_get_data(s) + y * stride;
					for (x = 0; x < w; x++) {
						v = ((uint32_t *)row)[x];
						a = v >> 24;   /* cairo's are premultiplied */
						data[3 + y * w + x] = !a ? 0 : a << 24 |
							MIN(255, (v >> 16 & 0xff) * 255 / a) << 16 |
							MIN(255, (v >> 8 & 0xff) * 255 / a) << 8 | MIN(255, (v & 0xff) * 255 / a);
					}
				}
				cairo_surface_destroy(s);
			}
			XChangeProperty(dpy, c->win, atom[SxnIcon], XA_CARDINAL, 32, PropModeReplace,
				(unsigned char *)data, 3 + w * h);
		}
		free(data);
	}
}

/* ---------------------------------------------------------- pins and modes */

static void
freepins(void)
{
	int i;

	for (i = 0; i < npins; i++)
		free(pins[i]);
	free(pins);
	pins = NULL;
	npins = 0;
}

static void
addpin(const char *id)
{
	pins = realloc(pins, (npins + 1) * sizeof *pins);
	pins[npins++] = xstrdup(id);
}

static void forgetgridicons(void);

/* The number in the config folder's file name, from lo to hi, or def. */
static int
readnumber(const char *name, int def, int lo, int hi)
{
	char path[PATH_MAX + 64], line[64], *end;
	int n = def;
	long v;
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	if (!(f = fopen(path, "r")))
		return def;
	if (fgets(line, sizeof line, f)) {
		v = strtol(line, &end, 10);
		if (end != line)
			n = v < lo ? lo : v > hi ? hi : (int)v;
	}
	fclose(f);
	return n;
}

/* Which of the n names the file has, or def. */
static int
readword(const char *name, const char **names, int n, int def)
{
	char path[PATH_MAX + 64], line[64];
	int i, got = def;
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	if (!(f = fopen(path, "r")))
		return def;
	if (fgets(line, sizeof line, f))
		for (i = 0; i < n; i++)
			if (!strcmp(trim(line), names[i]))
				got = i;
	fclose(f);
	return got;
}

static void
loadconfig(void)
{
	char path[PATH_MAX + 64], line[512], *l;
	unsigned int i;
	FILE *f;

	freepins();
	snprintf(path, sizeof path, "%s/pins", confdir);
	if ((f = fopen(path, "r"))) {
		while (fgets(line, sizeof line, f))
			if (*(l = trim(line)) && *l != '#')
				addpin(l);
		fclose(f);
	} else {
		for (i = 0; i < LENGTH(defaultpins); i++)
			addpin(defaultpins[i]);
		nopinsfile = 1;
	}

	/* Pins set from outside the dock, like an edit to the file, can disagree
	 * with the order on screen; then the pins' order wins. */
	{
		int j, k = 0, keeps = 1;

		for (i = 0; i < (unsigned int)norder && keeps; i++)
			if (pinned(order[i])) {
				while (k < npins) {
					for (j = 0; j < norder && strcmp(order[j], pins[k]); j++);
					if (j < norder)
						break;
					k++; /* a pin not on show doesn't count */
				}
				keeps = k < npins && !strcmp(order[i], pins[k]);
				k++;
			}
		if (!keeps) {
			for (j = 0; j < norder; j++)
				free(order[j]);
			norder = 0;
		}
	}

	{
		int pos = PosBottom, size = defaulticon;

		snprintf(path, sizeof path, "%s/position", confdir);
		if ((f = fopen(path, "r"))) {
			if (fgets(line, sizeof line, f))
				for (i = 0; i < LENGTH(posnames); i++)
					if (!strcmp(trim(line), posnames[i]))
						pos = i;
			fclose(f);
		}
		snprintf(path, sizeof path, "%s/size", confdir);
		if ((f = fopen(path, "r"))) {
			if (fgets(line, sizeof line, f) && atoi(line) > 0)
				size = atoi(line);
			fclose(f);
		}
		wantsize = size < minicon ? minicon : size > maxicon ? maxicon : size;

		opacity = readnumber("opacity", shelfopacity, minopacity, 100);
		blur = readnumber("blur", blurdefault, 1, DV_MAXBLUR);
		shape = readword("shape", shapenames, LENGTH(shapenames), ShapeIsland);
		padding = readnumber("padding", shelfpadding, 0, 20);
		spacing = readnumber("spacing", iconspacing, 0, 32) / 2 * 2;
		gap = readnumber("gap", shelfgap, 0, 40);
		corners = readnumber("corners", -1, 0, 100);
		outline = readword("outline", edgenames, LENGTH(edgenames), -1);
		outlinewidth = readnumber("outline-width", 1, 1, 6);
		outlinestrength = readnumber("outline-strength", -1, 5, 100);
		i = magnify;
		if ((magnify = readnumber("magnify", iconmagnify, 0, 40)) != (int)i)
			forgeticons();
		style = StyleGlass;
		snprintf(path, sizeof path, "%s/style", confdir);
		if ((f = fopen(path, "r"))) {
			if (fgets(line, sizeof line, f))
				for (i = 0; i < LENGTH(stylenames); i++)
					if (!strcmp(trim(line), stylenames[i]))
						style = i;
			fclose(f);
		}
		{
			int want = IconsMono;
			snprintf(path, sizeof path, "%s/icons", confdir);
			if ((f = fopen(path, "r"))) {
				if (fgets(line, sizeof line, f))
					for (i = 0; i < LENGTH(iconnames); i++)
						if (!strcmp(trim(line), iconnames[i]))
							want = i;
				fclose(f);
			}
			double c[3];
			int on = 0;

			snprintf(path, sizeof path, "%s/tint", confdir);
			if ((f = fopen(path, "r"))) {
				if (fgets(line, sizeof line, f))
					on = dv_parsehex(trim(line), c);
				fclose(f);
			}
			if (want != iconstyle || on != tinted || (on && memcmp(c, tint, sizeof c))) {
				iconstyle = want;
				if ((tinted = on))
					memcpy(tint, c, sizeof tint);
				forgeticons();
				forgetgridicons();
				needgrid = 1;
			}
		}
		if (pos != position) {
			position = pos;
			hover = -1;
			/* under Wayland the surface is anchored to its edge: a new one */
			if (wl && dsurf) {
				dv_wdestroy(dsurf);
				dsurf = NULL;
			}
		}
		needupdate = needdraw = 1;
	}

	visibility = VisAuto;
	snprintf(path, sizeof path, "%s/visibility", confdir);
	if ((f = fopen(path, "r"))) {
		if (fgets(line, sizeof line, f))
			for (i = 0; i < LENGTH(visnames); i++)
				if (!strcmp(trim(line), visnames[i]))
					visibility = i;
		fclose(f);
	}
}

static void
writefile(const char *name, const char *text)
{
	char path[PATH_MAX + 64], tmp[PATH_MAX + 128];
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fputs(text, f);
	fclose(f);
	rename(tmp, path);
}

static void
savepins(void)
{
	char text[8192] = "";
	size_t len = 0;
	int i;

	for (i = 0; i < npins; i++)
		len += snprintf(text + len, len < sizeof text ? sizeof text - len : 0, "%s\n", pins[i]);
	writefile("pins", text);
}

/* ------------------------------------------------------------------ windows */

static void
readclient(Client *c)
{
	unsigned long n, i;
	Atom *state;

	c->desktop = getcardinal(c->win, atom[NetWMDesktop], -2);
	c->playing = getcardinal(c->win, atom[SxnPlaying], 0) == 1;
	c->fullscreen = c->skip = 0;
	if ((state = (Atom *)getprop(c->win, atom[NetWMState], XA_ATOM, &n))) {
		for (i = 0; i < n; i++) {
			if (state[i] == atom[NetWMStateFullscreen])
				c->fullscreen = 1;
			else if (state[i] == atom[NetWMStateSkipTaskbar])
				c->skip = 1;
		}
		XFree(state);
	}
}

static void
matchclient(Client *c)
{
	XClassHint ch = { NULL, NULL };

	if (wl) { /* the app id is both, read when the window came */
		c->entry = matchentry(c->class, c->instance);
		return;
	}

	free(c->class);
	free(c->instance);
	XGetClassHint(dpy, c->win, &ch);
	c->class = xstrdup(ch.res_class);
	c->instance = xstrdup(ch.res_name);
	if (ch.res_class)
		XFree(ch.res_class);
	if (ch.res_name)
		XFree(ch.res_name);
	c->entry = matchentry(c->class, c->instance);
}

static void
updateclients(void)
{
	unsigned long n, i;
	int j;
	Window *list = (Window *)getprop(root, atom[NetClientList], XA_WINDOW, &n);
	Client *next = ecalloc(n ? n : 1, sizeof *next);

	for (i = 0; i < n; i++) {
		for (j = 0; j < nclients && clients[j].win != list[i]; j++);
		if (j < nclients) {
			next[i] = clients[j];
			clients[j].win = None; /* moved, not freed */
			continue;
		}
		next[i].win = list[i];
		XSelectInput(dpy, list[i], PropertyChangeMask);
		matchclient(&next[i]);
		readclient(&next[i]);
	}
	for (j = 0; j < nclients; j++)
		if (clients[j].win) {
			free(clients[j].class);
			free(clients[j].instance);
		}
	free(clients);
	clients = next;
	nclients = n;
	if (list)
		XFree(list);
}

/* Under Wayland: the compositor's windows, matched by app id. Which
 * workspace each is on stays dwl's (a click asks it to cycle). */
static void
wupdateclients(void)
{
	const DvWtoplevel *t;
	int n = dv_wtoplevellist(wl, &t), i, j;
	Client *next = ecalloc(n ? n : 1, sizeof *next);

	for (i = 0; i < n; i++) {
		for (j = 0; j < nclients && (!clients[j].id || strcmp(clients[j].id, t[i].id)); j++);
		if (j < nclients && !strcmp(clients[j].class, t[i].appid)) {
			next[i] = clients[j];
			clients[j].id = NULL; /* moved, not freed */
			continue;
		}
		next[i].id = xstrdup(t[i].id);
		next[i].class = xstrdup(t[i].appid);
		next[i].instance = xstrdup(t[i].appid);
		next[i].desktop = -1;
		next[i].entry = matchentry(next[i].class, next[i].instance);
	}
	for (j = 0; j < nclients; j++)
		if (clients[j].id) {
			free(clients[j].id);
			free(clients[j].class);
			free(clients[j].instance);
		}
	free(clients);
	clients = next;
	nclients = n;
}

static void
toplevelschanged(void *data)
{
	wupdateclients();
	needrebuild = 1;
}

static int
oncurrent(Client *c)
{
	return c->desktop == curdesk || c->desktop == 0xFFFFFFFF || c->desktop == -1 || c->desktop == -2;
}

/* -------------------------------------------------------------------- items */

static Item *
finditem(const char *key)
{
	int i;

	for (i = 0; i < nitems; i++)
		if (!strcmp(items[i].key, key))
			return &items[i];
	return NULL;
}

static void
rebuild(void)
{
	char key[300];
	Launch **l, *gone;
	Entry *e;
	Item *it;
	int i;

	for (i = 0; i < nitems; i++)
		free(items[i].key);
	nitems = 0;
	for (i = 0; i < npins && nitems < MAXITEMS; i++) {
		if (!(e = findentry(pins[i])) || finditem(e->id))
			continue;
		items[nitems] = (Item){ .key = xstrdup(e->id), .entry = e, .pinned = 1 };
		nitems++;
	}
	for (i = 0; i < nclients; i++) {
		if (clients[i].skip)
			continue;
		if (clients[i].entry)
			snprintf(key, sizeof key, "%s", clients[i].entry->id);
		else
			snprintf(key, sizeof key, "wm:%s", *clients[i].class ? clients[i].class : clients[i].instance);
		if (!(it = finditem(key))) {
			if (nitems == MAXITEMS)
				continue;
			it = &items[nitems++];
			*it = (Item){ .key = xstrdup(key), .entry = clients[i].entry };
		}
		if (it->nwins < MAXWINS)
			it->wins[it->nwins++] = &clients[i];
	}

	/* An app has started once it has another window, or has had its time. */
	for (l = &launches; *l;) {
		it = finditem((*l)->key);
		if ((it && it->nwins > (*l)->nwins) || now() > (*l)->until) {
			gone = *l;
			*l = gone->next;
			free(gone->key);
			free(gone);
		} else {
			l = &(*l)->next;
		}
	}
	/* The session's order first, then apps it does not know yet, at the end. */
	{
		Item sorted[MAXITEMS];
		int n = 0, j, placed[MAXITEMS] = { 0 };

		for (i = 0; i < norder; i++)
			for (j = 0; j < nitems; j++)
				if (!placed[j] && !strcmp(items[j].key, order[i])) {
					sorted[n++] = items[j];
					placed[j] = 1;
				}
		for (j = 0; j < nitems; j++)
			if (!placed[j])
				sorted[n++] = items[j];
		memcpy(items, sorted, n * sizeof *items);
		for (i = 0; i < norder; i++)
			free(order[i]);
		order = realloc(order, (size_t)(nitems > 0 ? nitems : 1) * sizeof *order);
		for (i = 0; i < nitems; i++)
			order[i] = xstrdup(items[i].key);
		norder = nitems;
	}

	/* A drag carries on across a window coming or going, from the app's new slot. */
	if (dragkey) {
		dragslot = -1;
		for (i = 0; i < nitems; i++)
			if (!strcmp(items[i].key, dragkey))
				dragslot = i;
		if (dragslot < 0) {
			free(dragkey);
			dragkey = NULL;
		} else {
			dropslot = dropslot < 0 ? dragslot : dropslot >= nitems ? nitems - 1 : dropslot;
		}
	}
	if (hover >= nslots())
		hover = -1;
	needupdate = needdraw = 1;
}

static int
pinned(const char *key)
{
	int i;

	for (i = 0; i < npins; i++)
		if (!strcmp(pins[i], key))
			return 1;
	return 0;
}

/* Moves an app to a slot, counted once it has left its own, and keeps it in
 * the dock there: the pins are saved in the dock's new order, followed by
 * pins the dock is not showing, because their app is not installed. */
static void
placeat(const char *key, int index)
{
	char **keys = ecalloc(nitems + 1, sizeof *keys), **next;
	int n = 0, i, j, k = 0, shown;

	for (i = 0; i < nitems; i++)
		if (strcmp(items[i].key, key))
			keys[n++] = xstrdup(items[i].key);
	index = index < 0 ? 0 : index > n ? n : index;
	memmove(&keys[index + 1], &keys[index], (n - index) * sizeof *keys);
	keys[index] = xstrdup(key);
	n++;

	next = ecalloc(n + npins + 1, sizeof *next);
	for (i = 0; i < n; i++)
		if ((!strcmp(keys[i], key) && findentry(key)) || pinned(keys[i]))
			next[k++] = xstrdup(keys[i]);
	for (i = 0; i < npins; i++) {
		for (j = 0, shown = 0; j < n && !shown; j++)
			shown = !strcmp(keys[j], pins[i]);
		if (!shown)
			next[k++] = xstrdup(pins[i]);
	}
	freepins();
	pins = next;
	npins = k;
	savepins();

	for (i = 0; i < norder; i++)
		free(order[i]);
	free(order);
	order = keys;
	norder = n;
	needrebuild = 1;
}

static int
launching(const char *key)
{
	Launch *l;

	for (l = launches; l; l = l->next)
		if (!strcmp(l->key, key))
			return 1;
	return 0;
}

/* ------------------------------------------------------------------ actions */

static void
spawn(const char *cmd)
{
	if (fork() == 0) {
		setsid();
		signal(SIGCHLD, SIG_DFL); /* else apps inherit it and can't wait for theirs */
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

/* Opens an app; the dock pulses it until its window comes, if it's there. */
static void
launchentry(Entry *e)
{
	char cmd[4096], term[4200];
	const char *s;
	size_t n = 0;
	Launch *l;
	Item *it;

	/* The Exec line, without its field codes: nothing is being opened. */
	for (s = e->exec; *s && n < sizeof cmd - 1; s++) {
		if (*s == '%') {
			if (s[1] == '%')
				cmd[n++] = '%';
			if (s[1])
				s++;
			continue;
		}
		cmd[n++] = *s;
	}
	cmd[n] = '\0';
	if (e->terminal) {
		/* in a Scionux terminal, its class the terminal's own */
		snprintf(term, sizeof term, "%s %s", termcmd, cmd);
		spawn(term);
	} else {
		spawn(cmd);
	}

	it = finditem(e->id);
	l = ecalloc(1, sizeof *l);
	l->key = xstrdup(e->id);
	l->until = now() + launchtime;
	l->nwins = it ? it->nwins : 0;
	l->next = launches;
	launches = l;
	needdraw = 1;
}

static void
launch(Item *it)
{
	if (it->entry)
		launchentry(it->entry);
}

static void
unpin(const char *key)
{
	int j;

	for (j = 0; j < npins; j++)
		if (!strcmp(pins[j], key)) {
			free(pins[j]);
			memmove(&pins[j], &pins[j + 1], (npins - j - 1) * sizeof *pins);
			npins--;
			j--;
		}
	savepins();
	needrebuild = 1;
}

/* A window on the tag in front of you first, then the
 * others; clicking again while one of them is focused moves to the next. */
static void
activate(Item *it)
{
	int order[MAXWINS] = { 0 }, n = 0, i, pick;
	XEvent ev = { 0 };

	if (!it->nwins || (it->entry && it->entry->clicknew)) {
		launch(it);
		return;
	}
	if (wl) {
		/* dwl knows which is in view and focused: it picks */
		char line[4096];
		size_t len = snprintf(line, sizeof line, "cycle");

		for (i = 0; i < it->nwins && len + 66 < sizeof line; i++)
			len += snprintf(line + len, sizeof line - len, " %s", it->wins[i]->id);
		snprintf(line + len, sizeof line - len, "\n");
		dv_runsend("request", line);
		return;
	}
	for (i = 0; i < it->nwins; i++)
		if (oncurrent(it->wins[i]))
			order[n++] = i;
	for (i = 0; i < it->nwins; i++)
		if (!oncurrent(it->wins[i]))
			order[n++] = i;
	pick = order[0];
	for (i = 0; i < n; i++)
		if (it->wins[order[i]]->win == active)
			pick = order[(i + 1) % n];

	ev.xclient.type = ClientMessage;
	ev.xclient.window = it->wins[pick]->win;
	ev.xclient.message_type = atom[NetActiveWindow];
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = 2; /* from a taskbar: dwm goes to it */
	ev.xclient.data.l[1] = CurrentTime;
	XSendEvent(dpy, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
}

static void
closewindow(Window w)
{
	Atom *protos;
	int n, i, polite = 0;
	XEvent ev = { 0 };

	if (XGetWMProtocols(dpy, w, &protos, &n)) {
		for (i = 0; i < n; i++)
			polite |= protos[i] == atom[WMDelete];
		XFree(protos);
	}
	if (!polite) {
		XKillClient(dpy, w);
		return;
	}
	ev.xclient.type = ClientMessage;
	ev.xclient.window = w;
	ev.xclient.message_type = atom[WMProtocols];
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = atom[WMDelete];
	ev.xclient.data.l[1] = CurrentTime;
	XSendEvent(dpy, w, False, NoEventMask, &ev);
}

static void
closeclient(Client *c)
{
	char line[128];

	if (wl) {
		snprintf(line, sizeof line, "close %s\n", c->id);
		dv_runsend("request", line);
	} else {
		closewindow(c->win);
	}
}

/* -------------------------------------------------------------------- menus */

#define SETTINGSROW "Dock Settings…"

static void opensettings(void);

/* The right button's menu at slot slotno (an app's: keep, new window, quit),
 * or on the dock's own buttons and the shelf's ends (-1) only the settings,
 * which every menu ends with. */
static void
openmenu(int slotno)
{
	char opts[1024] = "", prompt[256];
	const char *argv[LENGTH(menucmd) + 1];
	int in[2], out[2];
	size_t len = 0;
	unsigned int i;
	Item *it = slotno >= FIXED ? &items[slotno - FIXED] : NULL;

	if (menu.pid)
		return;
	if (it && it->entry)
		len += snprintf(opts + len, sizeof opts - len, "%s\n",
			it->pinned ? "Remove from Dock" : "Keep in Dock");
	if (it && it->entry)
		len += snprintf(opts + len, sizeof opts - len, "New Window\n");
	if (it && it->nwins)
		len += snprintf(opts + len, sizeof opts - len, "Quit\n");
	len += snprintf(opts + len, sizeof opts - len, "%s\n", SETTINGSROW);
	if (it)
		snprintf(prompt, sizeof prompt, "%s:", it->entry ? it->entry->name : it->key + 3);
	else
		snprintf(prompt, sizeof prompt, "Dock:");
	if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC))
		return;
	for (i = 0; menucmd[i]; i++)
		argv[i] = menucmd[i];
	argv[i++] = prompt;
	argv[i] = NULL;

	if ((menu.pid = fork()) == 0) {
		signal(SIGCHLD, SIG_DFL);
		dup2(in[0], 0);
		dup2(out[1], 1);
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}
	close(in[0]);
	close(out[1]);
	if (write(in[1], opts, len) < 0) {}
	close(in[1]);
	menu.fd = out[0];
	free(menu.key);
	menu.key = it ? xstrdup(it->key) : NULL;
	menu.len = 0;
	needupdate = 1;
}

static void
menuchose(char *choice)
{
	int j;
	Item *it;

	if (!strcmp(choice, SETTINGSROW)) {
		opensettings();
		return;
	}
	if (!menu.key || !(it = finditem(menu.key)))
		return;
	if (!strcmp(choice, "Keep in Dock") && it->entry) {
		placeat(it->key, nitems);
	} else if (!strcmp(choice, "Remove from Dock")) {
		unpin(it->key);
	} else if (!strcmp(choice, "New Window")) {
		launch(it);
	} else if (!strcmp(choice, "Quit")) {
		for (j = 0; j < it->nwins; j++)
			closeclient(it->wins[j]);
	}
}

static void
readmenu(void)
{
	ssize_t n = read(menu.fd, menu.buf + menu.len, sizeof menu.buf - 1 - menu.len);

	if (n > 0) {
		menu.len += n;
		if (menu.len < sizeof menu.buf - 1)
			return;
	}
	close(menu.fd);
	menu.fd = -1;
	menu.pid = 0;
	menu.buf[menu.len] = '\0';
	menu.buf[strcspn(menu.buf, "\n")] = '\0';
	if (*menu.buf)
		menuchose(menu.buf);
	needupdate = 1;
	if (autohide && revealed)
		hidedeadline = now() + hidedelay;
}

/* The settings: Appearance at its Dock section, opened from the right
 * button's menu. The dock stays out while it's open: the window holds a
 * pipe's end, which closes with it. (It says so by dv_dockhold too, but only
 * once it is up, and the dock would slide away and back meanwhile.) */
static void
opensettings(void)
{
	char path[PATH_MAX], *slash;
	int p[2];
	ssize_t n;

	if (settings.fd >= 0) {
		kill(settings.pid, SIGTERM);
		return;
	}
	if ((n = readlink("/proc/self/exe", path, sizeof path - 32)) <= 0)
		return;
	path[n] = '\0';
	if (!(slash = strrchr(path, '/')))
		return;
	*slash = '\0';
	if (!(slash = strrchr(path, '/')))
		return;
	strcpy(slash, "/session/sxn-appearance");
	if (pipe2(p, O_CLOEXEC))
		return;
	if ((settings.pid = fork()) == 0) {
		signal(SIGCHLD, SIG_DFL);
		if (p[1] == 3)
			fcntl(3, F_SETFD, 0);
		else
			dup2(p[1], 3);
		execl(path, path, "panel", "dock", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	if (settings.pid < 0) {
		close(p[0]);
		settings.pid = 0;
		return;
	}
	settings.fd = p[0];
	needupdate = 1;
}

static void
readsettings(void)
{
	char buf[64];

	if (read(settings.fd, buf, sizeof buf) > 0)
		return;
	close(settings.fd);
	settings.fd = -1;
	settings.pid = 0;
	needupdate = 1;
	if (autohide && revealed)
		hidedeadline = now() + hidedelay;
}

static void
readhold(void)
{
	int was = held;

	held = dv_dockheld(&holdfd);
	if (held != was)
		needupdate = 1;
}

/* ---------------------------------------------------- placing and drawing */


/* The apps button: nine rounded squares in the icons' colour. */
static void
drawgrid(cairo_t *cr)
{
	double sq = round(iconsize * 0.185), gap = round(iconsize * 0.09);
	double r = fmax(1, round(sq * 0.2)), start = (iconsize - (3 * sq + 2 * gap)) / 2;
	int i, j;

	cairo_set_source_rgb(cr, ink[0], ink[1], ink[2]);
	for (i = 0; i < 3; i++)
		for (j = 0; j < 3; j++)
			dv_roundrect(cr, start + j * (sq + gap), start + i * (sq + gap), sq, sq, r);
	cairo_fill(cr);
}

/* Mission Control, as on the MacBook's F3 key: two windows side by side
 * over a wide one, outlined in the icons' colour. */
static void
drawmission(cairo_t *cr)
{
	double lw = fmax(1.5, round(iconsize * 0.075)), gap = round(iconsize * 0.1);
	double w = round(iconsize * 0.74), x = (iconsize - w) / 2;
	double top = round(iconsize * 0.24), bottom = round(iconsize * 0.34);
	double y = (iconsize - (top + gap + bottom)) / 2, half = (w - gap) / 2;
	double r = fmax(1, round(iconsize * 0.05));

	cairo_set_source_rgb(cr, ink[0], ink[1], ink[2]);
	cairo_set_line_width(cr, lw);
	dv_roundrect(cr, x + lw / 2, y + lw / 2, half - lw, top - lw, r);
	cairo_stroke(cr);
	dv_roundrect(cr, x + half + gap + lw / 2, y + lw / 2, half - lw, top - lw, r);
	cairo_stroke(cr);
	dv_roundrect(cr, x + lw / 2, y + top + gap + lw / 2, w - lw, bottom - lw, r);
	cairo_stroke(cr);
}

/* Where slot i (the dock's buttons, then the apps) is drawn, or -1 for none.
 * An app on its way from the app grid takes a gap of its own, and leaves its
 * old place, if it had one. */
static int
slotx(int i)
{
	int d = 0, j;

	if (!griddrag || i < FIXED)
		return firstslot() + i * slot() + spacing / 2 + (int)round(i >= FIXED ? shifts[i - FIXED] : 0);
	if (!strcmp(items[i - FIXED].key, griddrag))
		return -1;
	for (j = 0; j < i - FIXED; j++)
		d += !!strcmp(items[j].key, griddrag);
	return firstslot() + (FIXED + d + (incoming >= 0 && d >= incoming)) * slot() + spacing / 2;
}

static void present(int only);

/* Sets cr up to draw an icon iconsize square at 0,0 in the slot drawn at x
 * along the strip, scaled by s from its side nearest the screen edge, so it
 * grows away from it: upright, whichever edge the dock is on. */
static void
iconat(cairo_t *cr, double x, double s)
{
	double ax, ay;

	tophys(x + iconsize / 2.0, headroom() + shelfinset + padding + iconsize, &ax, &ay);
	cairo_translate(cr, ax, ay);
	cairo_scale(cr, s, s);
	switch (position) {
	case PosLeft:  cairo_translate(cr, 0, -iconsize / 2.0); break;
	case PosRight: cairo_translate(cr, -iconsize, -iconsize / 2.0); break;
	default:       cairo_translate(cr, -iconsize / 2.0, -iconsize);
	}
}

/* Whether any of an app's windows says it is playing. */
static int
playing(Item *it)
{
	int j;

	for (j = 0; j < it->nwins; j++)
		if (it->wins[j]->playing)
			return 1;
	return 0;
}

/* A playing app's ring, inside its icon's edge: a faint track all round and
 * an arc in the accent, its tail fading out behind. Drawn once, at twice the
 * size for a sharp turn, with the arc's head at the top. */
static cairo_surface_t *
makering(void)
{
	const int segs = 14, px = 2 * iconsize;
	double lw = fmax(3, px * 0.06), r = px / 2.0 - lw / 2, c = px / 2.0;
	double head = -M_PI / 2, len = 0.38 * 2 * M_PI;
	cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	cairo_t *cr = cairo_create(img);
	int k;

	cairo_set_line_width(cr, lw);
	cairo_arc(cr, c, c, r, 0, 2 * M_PI);
	cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.18);
	cairo_stroke(cr);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	for (k = 0; k < segs; k++) {
		cairo_new_path(cr);
		cairo_arc(cr, c, c, r, head - len + len * k / segs, head - len + len * (k + 1) / segs);
		cairo_set_source_rgba(cr, theme.accent[0], theme.accent[1], theme.accent[2],
			pow((k + 1.0) / segs, 1.6));
		cairo_stroke(cr);
	}
	cairo_destroy(cr);
	return img;
}

/* The ring at time t, over an icon drawn at 0,0 iconsize square. */
static void
drawring(cairo_t *cr, double t)
{
	double c = iconsize / 2.0;

	if (!ringimg)
		ringimg = makering();
	cairo_save(cr);
	cairo_translate(cr, c, c);
	cairo_rotate(cr, fmod(t, ringperiod) / ringperiod * 2 * M_PI);
	cairo_scale(cr, 0.5, 0.5);
	cairo_translate(cr, -iconsize, -iconsize);
	cairo_set_source_surface(cr, ringimg, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
	cairo_paint(cr);
	cairo_restore(cr);
}

/* The wallpaper behind the dock, for the Frosted style and for a picked icon
 * colour, which has to read on it: a strip along the whole edge, so the dock
 * can grow, and as deep as the widest blur reaches, at half its pixels. On X
 * it is the root's picture (_XROOTPMAP_ID, which feh sets), under dwl the
 * copy dwl shows. */
static cairo_surface_t *wallcrop, *soft, *frost;
static int needwall = 1;                 /* a new wallpaper */
static double cropx, cropy, softshrink;  /* the crop's corner on the screen, in pixels; soft's pixels to one of it */
static int frostx, frosty;               /* the frost's corner on the screen, in units */

static void
dropwall(void)
{
	cairo_surface_t **all[] = { &wallcrop, &soft, &frost };

	for (unsigned int i = 0; i < LENGTH(all); i++) {
		if (*all[i])
			cairo_surface_destroy(*all[i]);
		*all[i] = NULL;
	}
}

static double wallscale(void) { return wl ? dsurf ? dv_wscale(dsurf) : 1 : xk; }

static void
readwall(void)
{
	double k = wallscale();
	int w = (int)floor(sw * k + 0.5), h = (int)floor(sh * k + 0.5), x, y, cw, ch, depth;
	cairo_surface_t *wall = NULL;
	cairo_t *cr;

	dropwall();
	if (wl) {
		wall = dv_wallcopy(w, h, NULL);
	} else {
		unsigned long n;
		unsigned char *d = getprop(root, atom[XRootPmapId], XA_PIXMAP, &n);
		Pixmap pm = d && n ? (Pixmap)*(unsigned long *)d : None;
		unsigned int pw, ph, bw, pd;
		Window r;

		if (d)
			XFree(d);
		if (pm && XGetGeometry(dpy, pm, &r, &x, &y, &pw, &ph, &bw, &pd)
			&& (int)pd == DefaultDepth(dpy, screen))
			wall = cairo_xlib_surface_create(dpy, pm, DefaultVisual(dpy, screen), pw, ph);
	}
	if (!wall)
		return;
	depth = dv_pixels(dockh(), k) + (int)ceil(3 * dv_blurwidth(DV_MAXBLUR));
	cw = vertical() ? MIN(depth, w) : w;
	ch = vertical() ? h : MIN(depth, h);
	cropx = position == PosRight ? w - cw : 0;
	cropy = vertical() ? 0 : h - ch;
	wallcrop = cairo_image_surface_create(CAIRO_FORMAT_RGB24, MAX(1, cw / 2), MAX(1, ch / 2));
	cr = cairo_create(wallcrop);
	cairo_scale(cr, 0.5, 0.5);
	cairo_set_source_surface(cr, wall, -cropx, -cropy);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(wall);
}

/* A picture blurred to the amount set, small, its colours made vivid times
 * as strong. share is how many of the screen's pixels one of its is, shrink becomes how
 * many of its pixels one of the result is. */
static cairo_surface_t *
soften(cairo_surface_t *from, double share, double vivid, double *shrink)
{
	double sigma = dv_blurwidth(blur) / share;
	cairo_surface_t *to;
	int w, h, x, y, i, stride, lum, c, much = (int)lround(256 * vivid); /* in 256ths */
	unsigned char *p, *data;
	cairo_t *cr;

	/* three passes of radius 2 are 2.45 pixels wide, of radius 1 1.41 */
	*shrink = fmax(1, sigma / 2.45);
	w = MAX(1, (int)ceil(cairo_image_surface_get_width(from) / *shrink));
	h = MAX(1, (int)ceil(cairo_image_surface_get_height(from) / *shrink));
	to = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cr = cairo_create(to);
	cairo_scale(cr, 1 / *shrink, 1 / *shrink);
	cairo_set_source_surface(cr, from, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(to);
	stride = cairo_image_surface_get_stride(to);
	data = cairo_image_surface_get_data(to);
	for (i = 0; i < 3; i++)
		dv_boxblur(data, w, h, stride, sigma < 2 ? 1 : 2);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			p = data + y * stride + 4 * x;
			lum = (19 * p[0] + 183 * p[1] + 54 * p[2]) * (256 - much);
			for (i = 0; i < 3; i++) {
				c = (lum + 256 * much * p[i] + (1 << 15)) >> 16;
				p[i] = c < 0 ? 0 : c > 255 ? 255 : c;
			}
		}
	cairo_surface_mark_dirty(to);
	return to;
}

/* The softened picture stretched back: the part of the screen at x, y (units)
 * w by h. px, py is its corner on the screen and each its pixels' size there,
 * both in pixels. */
static cairo_surface_t *
spread(cairo_surface_t *from, double px, double py, double each, int x, int y, int w, int h)
{
	double k = wallscale();
	cairo_surface_t *to = dv_scaledimage(CAIRO_FORMAT_RGB24, w, h, k);
	cairo_t *cr = cairo_create(to);

	cairo_translate(cr, px / k - x, py / k - y);
	cairo_scale(cr, each / k, each / k);
	cairo_set_source_surface(cr, from, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_paint(cr);
	cairo_destroy(cr);
	return to;
}

/* The wallpaper's crop blurred (soft), and over the dock's edge (frost). */
static void
makefrost(void)
{
	int fw = vertical() ? dockh() : sw, fh = vertical() ? sh : dockh();

	soft = soften(wallcrop, 2, frostvivid, &softshrink);
	frostx = position == PosRight ? sw - fw : 0;
	frosty = vertical() ? 0 : sh - fh;
	frost = spread(soft, cropx, cropy, 2 * softshrink, frostx, frosty, fw, fh);
}

/* What is behind the dock, brought up to date: only while something needs it. */
static void
syncwall(void)
{
	static double seen[6];
	double is[6] = { position, dockh(), sw, sh, wallscale(), 0 };
	int picked = tinted && iconstyle != IconsColour && style != StyleSolid;

	if (style != StyleFrosted && !picked) {
		dropwall();
		needwall = 1;
		return;
	}
	if (needwall || memcmp(seen, is, 5 * sizeof *is)) {
		needwall = 0;
		readwall();
	} else if (seen[5] != blur) {
		if (soft)
			cairo_surface_destroy(soft);
		if (frost)
			cairo_surface_destroy(frost);
		soft = frost = NULL;
	}
	is[5] = blur;
	memcpy(seen, is, sizeof seen);
	if (wallcrop && !soft)
		makefrost();
}

/* Whether the windows behind the Frosted shelf show in its blur: on X while a
 * compositor keeps each one's picture (Behind the dock), under dwl always,
 * which blurs behind the dock's picture itself (its config.h). */
static int liveblur(void) { return style == StyleFrosted && (wl || composited); }

/* ---------------------------------------------------------- behind the dock */

/* On X the frosted dock puts together what lies under it: the wallpaper, then
 * every window below it, from the pictures the compositor has the server keep
 * (Composite), halved by the server until it is small, read, blurred here and
 * drawn under the shelf. Damage says when a window there draws, and the
 * root's events when one comes, goes or moves; nothing runs while they don't,
 * nor while the dock is away. */
typedef struct {
	Window win;
	Pixmap pix;
	Picture pic;
	Damage damage;
	int x, y, w, h;   /* with its border, on the screen */
	int over;         /* see-through: laid over what is below */
	int slow;         /* ornaments that never rest: looked at seldom */
	int seen;         /* its damage is to be taken off */
} Under;

static Under under[MAXUNDER];
static int nunder, watching, damageevent = -1;
static int needunder, needshot, needslow;   /* the windows, a picture, one for an ornament alone */
static double lastshot = -1e9;
static Window dockabove;                    /* what the dock lies right on */
static int needshelf;                       /* what is behind changed: the shelf again, not the icons */
static cairo_surface_t *behindsoft, *behind;
static cairo_surface_t *iconlayer;          /* the icons alone, kept while the shelf changes under them */
static int behindx, behindy;                /* behind's corner on the screen, in units */
static Pixmap steps[5];                     /* what is behind, and each half of the one before */
static Picture steppics[5];
static int stepw, steph;

static void
dropunder(void)
{
	for (int i = 0; i < nunder; i++) {
		XDamageDestroy(dpy, under[i].damage);
		XRenderFreePicture(dpy, under[i].pic);
		XFreePixmap(dpy, under[i].pix);
	}
	nunder = 0;
}

static void
dropsteps(void)
{
	for (unsigned int i = 0; i < LENGTH(steps); i++)
		if (steps[i]) {
			XRenderFreePicture(dpy, steppics[i]);
			XFreePixmap(dpy, steps[i]);
			steps[i] = None;
		}
	stepw = steph = 0;
}

static void
dropbehind(void)
{
	if (behindsoft)
		cairo_surface_destroy(behindsoft);
	if (behind)
		cairo_surface_destroy(behind);
	behindsoft = behind = NULL;
}

/* The windows below the dock that reach into the box, bottom to top. */
static void
listunder(int x, int y, int w, int h)
{
	Window r, p, *kids = NULL;
	unsigned int n = 0, i;
	XWindowAttributes wa;
	XRenderPictFormat *f;
	XClassHint ch;
	Under *u;

	dropunder();
	if (!XQueryTree(dpy, root, &r, &p, &kids, &n))
		return;
	for (i = 0; i < n && kids[i] != dockwin; i++) {
		if (kids[i] == zonewin || !XGetWindowAttributes(dpy, kids[i], &wa) || wa.class == InputOnly
		|| wa.map_state != IsViewable)
			continue;
		wa.width += 2 * wa.border_width, wa.height += 2 * wa.border_width;
		if (wa.x >= x + w || wa.y >= y + h || wa.x + wa.width <= x || wa.y + wa.height <= y
		|| !(f = XRenderFindVisualFormat(dpy, wa.visual)))
			continue;
		if (nunder == MAXUNDER) { /* the lowest matters least */
			XDamageDestroy(dpy, under[0].damage);
			XRenderFreePicture(dpy, under[0].pic);
			XFreePixmap(dpy, under[0].pix);
			memmove(under, under + 1, --nunder * sizeof *under);
		}
		u = &under[nunder++];
		*u = (Under){ .win = kids[i], .x = wa.x, .y = wa.y, .w = wa.width, .h = wa.height };
		u->over = f->type == PictTypeDirect && f->direct.alphaMask;
		if (XGetClassHint(dpy, u->win, &ch)) {
			u->slow = ch.res_class && (!strcmp(ch.res_class, "sxn-frame") || !strcmp(ch.res_class, "sxn-rain"));
			XFree(ch.res_name);
			XFree(ch.res_class);
		}
		u->pix = XCompositeNameWindowPixmap(dpy, u->win);
		u->pic = XRenderCreatePicture(dpy, u->pix, f, 0, NULL);
		u->damage = XDamageCreate(dpy, u->win, XDamageReportBoundingBox);
	}
	if (kids)
		XFree(kids);
}

/* What is in the box now, a 1/2^n of its size, which the box's divides by. */
static cairo_surface_t *
shoot(int x, int y, int w, int h, int n)
{
	static const XTransform half = { { { 2 << 16, 0, 0 }, { 0, 2 << 16, 0 }, { 0, 0, 1 << 16 } } };
	XRenderPictFormat *f = XRenderFindVisualFormat(dpy, DefaultVisual(dpy, screen));
	cairo_surface_t *from, *to;
	unsigned long nitems;
	unsigned char *d;
	int i, first = 0;
	cairo_t *cr;
	GC gc;

	if (w != stepw || h != steph) {
		dropsteps();
		stepw = w, steph = h;
	}
	for (i = 0; i <= n; i++) {
		if (steps[i])
			continue;
		steps[i] = XCreatePixmap(dpy, root, MAX(1, w >> i), MAX(1, h >> i), DefaultDepth(dpy, screen));
		steppics[i] = XRenderCreatePicture(dpy, steps[i], f, 0, NULL);
		XRenderSetPictureTransform(dpy, steppics[i], (XTransform *)&half);
		XRenderSetPictureFilter(dpy, steppics[i], FilterBilinear, NULL, 0);
	}
	for (i = 0; i < nunder; i++) /* the highest that hides all below it */
		if (!under[i].over && under[i].x <= x && under[i].y <= y && under[i].x + under[i].w >= x + w
		&& under[i].y + under[i].h >= y + h)
			first = i;
	gc = XCreateGC(dpy, steps[0], 0, NULL);
	XFillRectangle(dpy, steps[0], gc, 0, 0, w, h);
	if ((d = getprop(root, atom[XRootPmapId], XA_PIXMAP, &nitems))) {
		if (nitems)
			XCopyArea(dpy, (Pixmap)*(unsigned long *)d, steps[0], gc, x, y, w, h, 0, 0);
		XFree(d);
	}
	XFreeGC(dpy, gc);
	for (i = first; i < nunder; i++)
		XRenderComposite(dpy, under[i].over ? PictOpOver : PictOpSrc, under[i].pic, None, steppics[0],
			0, 0, 0, 0, under[i].x - x, under[i].y - y, under[i].w, under[i].h);
	for (i = 1; i <= n; i++)
		XRenderComposite(dpy, PictOpSrc, steppics[i - 1], None, steppics[i], 0, 0, 0, 0, 0, 0, w >> i, h >> i);
	from = cairo_xlib_surface_create(dpy, steps[n], DefaultVisual(dpy, screen), w >> n, h >> n);
	to = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w >> n, h >> n);
	cr = cairo_create(to);
	cairo_set_source_surface(cr, from, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(from);
	return to;
}

/* Whether two blurred pictures look the same. */
static int
alike(cairo_surface_t *a, cairo_surface_t *b)
{
	int w = cairo_image_surface_get_width(a), h = cairo_image_surface_get_height(a), x, y;
	int stride = cairo_image_surface_get_stride(a);
	const unsigned char *p = cairo_image_surface_get_data(a), *q = cairo_image_surface_get_data(b);

	if (w != cairo_image_surface_get_width(b) || h != cairo_image_surface_get_height(b))
		return 0;
	for (y = 0; y < h; y++)
		for (x = 0; x < 4 * w; x++)
			if (x % 4 != 3 && abs(p[y * stride + x] - q[y * stride + x]) > 2)
				return 0;
	return 1;
}

/* What is behind the dock, brought up to date when it is due. Returns the ms
 * until it is, or -1. */
static double
lookbehind(void)
{
	static int last[6];
	int box[6], x, y, w, h, x2, y2, reach, n = 0, i;
	double sigma = dv_blurwidth(blur), due, shrink;
	cairo_surface_t *shot, *new;

	if (wl)
		return -1;
	if (!liveblur() || !dockmapped || damageevent < 0) {
		if (watching) {
			watching = 0;
			XSelectInput(dpy, root, ROOTEVENTS);
			dropunder();
			dropsteps();
			dropbehind();
			needdraw = 1;
		}
		return -1;
	}
	if (!watching) {
		watching = needunder = 1;
		XSelectInput(dpy, root, ROOTEVENTS | SubstructureNotifyMask);
		lastshot = -1e9;
	}
	if (compgone)
		return -1; /* no pictures of the windows until it is back */
	edgerect(dockw(), dockh(), 0, sw, sh, &box[0], &box[1], &box[2], &box[3]);
	box[4] = blur, box[5] = (int)lround(xk * 100);
	if (memcmp(box, last, sizeof box)) {
		memcpy(last, box, sizeof last);
		needunder = 1;
		lastshot = -1e9;
	}
	if (!needunder && !needshot && !needslow)
		return -1;
	due = lastshot + (needunder || needshot ? liveframe : slowframe) - now();
	if (due > 0)
		return due;
	lastshot = now();

	/* halved, by the server, while the blur is still a pixel and a half of the
	 * small picture's wide: what is left to do here is little */
	while (n < (int)LENGTH(steps) - 1 && sigma / (2 << n) >= 1.5)
		n++;
	reach = (int)ceil(1.5 * sigma);
	x = MAX(0, (int)floor(box[0] * xk) - reach), y = MAX(0, (int)floor(box[1] * xk) - reach);
	x2 = MIN(DisplayWidth(dpy, screen), (int)ceil((box[0] + box[2]) * xk) + reach);
	y2 = MIN(DisplayHeight(dpy, screen), (int)ceil((box[1] + box[3]) * xk) + reach);
	w = MAX(1 << n, (x2 - x) >> n << n), h = MAX(1 << n, (y2 - y) >> n << n);
	if (needunder)
		listunder(x, y, w, h);
	for (i = 0; i < nunder; i++)
		if (under[i].seen) {
			XDamageSubtract(dpy, under[i].damage, None, None);
			under[i].seen = 0;
		}
	needunder = needshot = needslow = 0;
	shot = shoot(x, y, w, h, n);
	new = soften(shot, 1 << n, behindvivid, &shrink);
	cairo_surface_destroy(shot);
	if (behind && behindx == box[0] && behindy == box[1] && alike(new, behindsoft)) {
		cairo_surface_destroy(new);
		return -1;
	}
	dropbehind();
	behindsoft = new;
	behindx = box[0], behindy = box[1];
	behind = spread(new, x, y, (1 << n) * shrink, box[0], box[1], box[2], box[3]);
	needshelf = 1;
	return -1;
}

/* A window drew, or the windows changed: 1 when the event was only for this. */
static int
underevent(XEvent *ev)
{
	if (damageevent >= 0 && ev->type == damageevent + XDamageNotify) {
		XDamageNotifyEvent *de = (XDamageNotifyEvent *)ev;

		for (int i = 0; i < nunder; i++)
			if (under[i].damage == de->damage) {
				under[i].seen = 1;
				*(under[i].slow ? &needslow : &needshot) = 1;
			}
		return 1;
	}
	if (ev->xany.window != root)
		return 0;
	switch (ev->type) {
	case ConfigureNotify:
		if (ev->xconfigure.window == root)
			return 0;
		if (ev->xconfigure.window == dockwin) { /* raised over others, not only slid */
			needunder |= ev->xconfigure.above != dockabove;
			dockabove = ev->xconfigure.above;
		} else if (ev->xconfigure.window != zonewin) {
			needunder = 1;
		}
		return 1;
	case MapNotify:
	case UnmapNotify:
	case CirculateNotify:
		needunder = 1;
		return 1;
	case CreateNotify:
	case DestroyNotify:
	case ReparentNotify:
	case GravityNotify:
		return 1;
	}
	return 0;
}

/* How much of the theme's background the shelf has over what is behind it. */
static double
shelfalpha(void)
{
	return style == StyleSolid ? 1 : style == StyleMinimal ? 0
		: opacity / 100.0 * (style == StyleFrosted && (frost || liveblur()) ? frosttint : 1);
}

/* The colour behind the icons, on average: the shelf over the wallpaper in
 * the middle half of the dock's edge (not under the dock alone, or each app
 * opened would move it). */
static void
backdrop(double out[3])
{
	double a = shelfalpha(), sum[3] = { 0, 0, 0 };
	double k = wallscale(), len = vertical() ? sh : sw, u, v, px, py;
	const int across = 4, along = 48;
	const unsigned char *p;
	int i, j, c, w, h, x, y;

	memcpy(out, theme.bg, 3 * sizeof *out);
	if (!soft || a >= 1)
		return;
	w = cairo_image_surface_get_width(soft), h = cairo_image_surface_get_height(soft);
	for (i = 0; i < along; i++)
		for (j = 0; j < across; j++) {
			u = len * (0.25 + 0.5 * (i + 0.5) / along);
			v = dockh() * (j + 0.5) / across;
			px = position == PosBottom ? u : position == PosLeft ? v : sw - v;
			py = position == PosBottom ? sh - v : u;
			x = (int)((px * k - cropx) / 2 / softshrink);
			y = (int)((py * k - cropy) / 2 / softshrink);
			x = MIN(MAX(x, 0), w - 1), y = MIN(MAX(y, 0), h - 1);
			p = cairo_image_surface_get_data(soft) + y * cairo_image_surface_get_stride(soft) + 4 * x;
			for (c = 0; c < 3; c++)
				sum[c] += p[2 - c] / 255.0;
		}
	for (c = 0; c < 3; c++)
		out[c] = a * theme.bg[c] + (1 - a) * sum[c] / (along * across);
}

/* The icons' colour, and the repainted ones forgotten when it moves. */
static void
decideink(void)
{
	double old[3], behind[3];

	memcpy(old, ink, sizeof old);
	memcpy(ink, theme.fg, sizeof ink);
	if (tinted && iconstyle != IconsColour) {
		backdrop(behind);
		dv_readable(tint, behind, iconcontrast, ink);
	} else if (style == StyleFrosted) { /* the text's colour isn't chosen for a wallpaper */
		backdrop(behind);
		dv_readable(theme.fg, behind, iconcontrast, ink);
	}
	if (tinted && iconstyle == IconsTheme && memcmp(old, ink, sizeof ink))
		forgeticons();
}

/* A stroke or fill of white from a at the top to b at the bottom: the light
 * comes from above, whichever edge the dock is on. */
static void
whitefade(cairo_t *cr, double y, double h, double a, double b)
{
	cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + h);

	cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, a);
	cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, b);
	cairo_set_source(cr, p);
	cairo_pattern_destroy(p);
}

/* The shelf's outline in from its edge by in. Against the screen's edge it
 * runs on past it, so that side is square and has no line. */
static void
shelfpath(cairo_t *cr, double in)
{
	double r = shelfround(), past = shape == ShapeIsland ? 0 : r + outlinewidth + 1, ends = shape == ShapeFull ? past : 0;
	double x, y, w, h;

	physrect(-ends, headroom() + shelfinset, dockw() + 2 * ends, thick() + past, &x, &y, &w, &h);
	dv_roundrect(cr, x + in, y + in, w - 2 * in, h - 2 * in, fmax(0, r - in));
}

/* The shelf: see-through (glass), what is behind it blurred under a sheen
 * (frosted), opaque (solid), or none (minimal); then its outline. */
static void
drawshelf(cairo_t *cr)
{
	double rx, ry, rw, rh, a;
	int see = style == StyleGlass || style == StyleFrosted, dx, dy, dw, dh;
	int light = theme.bg[0] + theme.bg[1] + theme.bg[2] > theme.fg[0] + theme.fg[1] + theme.fg[2];
	int kind = edgekind(outline, style);

	physrect(0, headroom() + shelfinset, dockw(), thick(), &rx, &ry, &rw, &rh);
	if (style != StyleMinimal) {
		shelfpath(cr, 0);
		if (style == StyleFrosted && !wl && (behind || frost)) { /* as it lies when the dock is out */
			edgerect(dockw(), dockh(), 0, sw, sh, &dx, &dy, &dw, &dh);
			if (behind)
				cairo_set_source_surface(cr, behind, behindx - dx, behindy - dy);
			else
				cairo_set_source_surface(cr, frost, frostx - dx, frosty - dy);
			cairo_fill_preserve(cr);
		}
		cairo_set_source_rgba(cr, theme.bg[0], theme.bg[1], theme.bg[2],
			see && (composited || (style == StyleFrosted && frost)) ? shelfalpha() : 1);
		cairo_fill_preserve(cr);
		if (style == StyleFrosted) {
			whitefade(cr, ry, rh, light ? 0.35 : 0.14, 0.02);
			cairo_fill(cr);
		}
		cairo_new_path(cr);
	}
	if (kind == EdgeOff)
		return;
	a = edgestrength(outlinestrength, kind, outline) / 100.0;
	shelfpath(cr, outlinewidth / 2.0);
	if (kind == EdgeLight)
		whitefade(cr, ry, rh, fmin(1, 2 * a * (light ? 0.85 : 0.45)), fmin(1, 2 * a * (light ? 0.35 : 0.12)));
	else
		dv_rgba(cr, kind == EdgeAccent ? theme.accent : theme.fg, a);
	cairo_set_line_width(cr, outlinewidth);
	cairo_stroke(cr);
}

/* How far the largest icon under the pointer reaches past its place, each way. */
static double
grown(void)
{
	return iconsize * (hoverscale() - 1) / 2 + 1;
}

/* Those that reach between from and to along the strip. */
/* The icons, over whatever is there. */
static void
drawicons(cairo_t *cr, double from, double to)
{
	int i, x;
	double s, alpha, t = now();
	Icon *icon;
	Item *it;

	for (int pass = 0; pass < 2; pass++)
	for (i = 0; i < nslots(); i++) {
		/* the dragged app goes over the others, so it is drawn last */
		if ((i >= FIXED && i - FIXED == dragslot && dragkey) != pass)
			continue;
		if ((x = slotx(i)) < 0 || x - grown() >= to || x + iconsize + grown() <= from)
			continue;
		s = hoverscales[i];
		cairo_save(cr);
		iconat(cr, x, s);
		if (i == MissionSlot) {
			drawmission(cr);
		} else if (i == AppsSlot) {
			drawgrid(cr);
		} else {
			it = &items[i - FIXED];
			alpha = 1;
			if (launching(it->key))
				alpha = pulsealpha + (1 - pulsealpha) * (0.5 + 0.5 * cos(t * M_PI / 500));
			if ((icon = geticon(it))) {
				cairo_scale(cr, (double)iconsize / iconpx(), (double)iconsize / iconpx());
				if (icon->mono) {
					cairo_set_source_rgba(cr, ink[0], ink[1], ink[2], alpha);
					cairo_mask_surface(cr, icon->surface, 0, 0);
				} else {
					cairo_set_source_surface(cr, icon->surface, 0, 0);
					cairo_paint_with_alpha(cr, alpha);
				}
			} else {
				dv_roundrect(cr, 2, 2, iconsize - 4, iconsize - 4, iconsize * 0.2);
				cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.35 * alpha);
				cairo_fill(cr);
			}
		}
		cairo_restore(cr);
	}
}

/* The part of the dock between from and to along the strip drawn again in
 * place, and sent: its edges are whole pixels, so what's round it stays. */
static void
drawpart(double from, double to)
{
	double k, ky, x, y, w, h, x2, y2;
	cairo_t *cr, *own;

	cairo_surface_get_device_scale(dockimg, &k, &ky);
	physrect(from, 0, to - from, dockh(), &x, &y, &w, &h);
	x2 = ceil((x + w) * k) / k, y2 = ceil((y + h) * k) / k;
	x = fmax(0, floor(x * k) / k), y = fmax(0, floor(y * k) / k);
	part[0] = x, part[1] = y, part[2] = x2 - x, part[3] = y2 - y;

	cr = cairo_create(dockimg);
	cairo_rectangle(cr, part[0], part[1], part[2], part[3]);
	cairo_clip(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, composited ? 0 : theme.bg[0], composited ? 0 : theme.bg[1],
		composited ? 0 : theme.bg[2], !composited);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	drawshelf(cr);
	if (behind) {
		own = cairo_create(iconlayer);
		cairo_rectangle(own, part[0], part[1], part[2], part[3]);
		cairo_clip(own);
		cairo_set_operator(own, CAIRO_OPERATOR_CLEAR);
		cairo_paint(own);
		cairo_set_operator(own, CAIRO_OPERATOR_OVER);
		drawicons(own, from, to);
		cairo_destroy(own);
		cairo_set_source_surface(cr, iconlayer, 0, 0);
		cairo_paint(cr);
	} else {
		drawicons(cr, from, to);
	}
	cairo_destroy(cr);
	if (!wl)
		present(0);
	part[2] = 0;
}

/* The icons that changed size, neighbours together; 0 when it takes all of the dock. */
static int
drawslots(double k)
{
	double from = 0, to = -1, a, b;
	int i, x;

	if (!dockmapped || needdraw || needshelf || !dockimg || (behind && !iconlayer)
	|| cairo_image_surface_get_width(dockimg) != dv_pixels(imgw(), k)
	|| cairo_image_surface_get_height(dockimg) != dv_pixels(imgh(), k))
		return 0;
	for (i = 0; i < nslots(); i++) {
		if (!stale[i] || (x = slotx(i)) < 0)
			continue;
		a = x - grown(), b = x + iconsize + grown();
		if (to >= from && a > to) {
			drawpart(from, to);
			to = from - 1;
		}
		if (to < from)
			from = a;
		to = b;
	}
	if (to >= from)
		drawpart(from, to);
	if (wl)
		wpresent();
	return 1;
}

static void
draw(void)
{
	double k = wl ? dsurf ? dv_wscale(dsurf) : 1 : xk;
	cairo_surface_t *img;
	cairo_t *cr;

	if (drawslots(k)) {
		memset(stale, 0, sizeof stale);
		needslots = 0;
		return;
	}
	if (needslots)
		needdraw = 1;
	syncwall();
	decideink();
	if (!wl)
		publishicons();
	if (!dockmapped)
		return;
	/* at the surface's scale, so it copies pixel for pixel */
	img = dv_scaledimage(CAIRO_FORMAT_ARGB32, imgw(), imgh(), k);
	cr = cairo_create(img);
	if (!composited) {
		cairo_set_source_rgb(cr, theme.bg[0], theme.bg[1], theme.bg[2]);
		cairo_paint(cr);
	}
	drawshelf(cr);
	if (iconlayer && (needdraw || !behind)) {
		cairo_surface_destroy(iconlayer);
		iconlayer = NULL;
	}
	if (behind) {
		if (!iconlayer) {
			cairo_t *own;

			iconlayer = dv_scaledimage(CAIRO_FORMAT_ARGB32, imgw(), imgh(), k);
			own = cairo_create(iconlayer);
			drawicons(own, -1e9, 1e9);
			cairo_destroy(own);
		}
		cairo_set_source_surface(cr, iconlayer, 0, 0);
		cairo_paint(cr);
	} else {
		drawicons(cr, -1e9, 1e9);
	}
	cairo_destroy(cr);
	if (dockimg)
		cairo_surface_destroy(dockimg);
	dockimg = img;
	present(0);
	needdraw = needshelf = needslots = 0;
	memset(stale, 0, sizeof stale);
}

/* Puts the dock on screen with the playing apps' rings over it: all of it,
 * or with only, just the playing apps' slots (a ring's frame redraws its own
 * square, not every icon). */
static void
present(int only)
{
	int w = imgw(), h = imgh(), i, x;
	double t = now(), rx, ry, rw, rh;
	cairo_surface_t *win, *sq;
	cairo_t *cr, *sc;

	if (!part[2])
		needring = 0;
	if (wl) {
		wpresent();
		return;
	}
	if (!dockmapped || !dockimg)
		return;
	if (!docksurf)
		docksurf = dv_xsurface(dpy, dockwin, vis.visual, w, h, xk);
	else
		dv_xresize(docksurf, w, h);
	win = docksurf;
	cr = cairo_create(win);
	if (part[2]) {
		cairo_rectangle(cr, part[0], part[1], part[2], part[3]);
		cairo_clip(cr);
	}
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	if (!only) {
		cairo_set_source_surface(cr, dockimg, 0, 0);
		cairo_paint(cr);
	}
	for (i = FIXED; i < nslots(); i++) {
		if (!playing(&items[i - FIXED]) || (x = slotx(i)) < 0)
			continue;
		/* drawn in memory, the slot and the room a hovered icon grows into,
		 * then sent as one square */
		physrect(x - spacing / 2, 0, slot(), dockh(), &rx, &ry, &rw, &rh);
		dv_snap(cr, &rx, &ry);
		sq = dv_scaledimage(CAIRO_FORMAT_ARGB32, (int)rw, (int)rh, xk);
		sc = cairo_create(sq);
		cairo_set_operator(sc, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_surface(sc, dockimg, -rx, -ry);
		cairo_paint(sc);
		cairo_set_operator(sc, CAIRO_OPERATOR_OVER);
		cairo_translate(sc, -rx, -ry);
		iconat(sc, x, hoverscales[i]);
		drawring(sc, t);
		cairo_destroy(sc);
		cairo_set_source_surface(cr, sq, rx, ry);
		cairo_rectangle(cr, rx, ry, rw, rh);
		cairo_fill(cr);
		cairo_surface_destroy(sq);
	}
	cairo_destroy(cr);
	cairo_surface_flush(win);
}

static void
raisedock(void)
{
	if (wl)
		return; /* layers keep their order */
	if (zonemapped)
		XRaiseWindow(dpy, zonewin);
	if (dockmapped)
		XRaiseWindow(dpy, dockwin);
	if (gridopen)
		XRaiseWindow(dpy, gridwin); /* over everything, the dock too */
}

static void wplace(void);

static void
placedock(void)
{
	int h = dockh(), x, y, pw, ph;

	if (wl) {
		if ((tuck < h - 0.5) != dockmapped) {
			dockmapped = tuck < h - 0.5;
			needdraw = 1;
		}
		wplace();
		return;
	}
	if (tuck >= h - 0.5) {
		if (dockmapped) {
			XUnmapWindow(dpy, dockwin);
			dockmapped = 0;
		}
		return;
	}
	edgerect(dockw(), h, (int)round(tuck), sw, sh, &x, &y, &pw, &ph);
	dv_xplace(dpy, dockwin, x, y, pw, ph, xk);
	if (!dockmapped) {
		XMapRaised(dpy, dockwin);
		dockmapped = 1;
		needdraw = 1;
	}
}

/* The pointer's way in, on a screen scrw by scrh. Away, it is a strip along
 * the dock's edge, running past both ends of the dock; out, it reaches
 * around the dock by half a slot, so a pointer straying just off the icons
 * does not send it away. */
static void
zonerect(int big, int scrw, int scrh, int *x, int *y, int *w, int *h)
{
	int margin = (slot() + edgegap() + 1) / 2;

	edgerect(shape == ShapeFull ? dockw() : dockslots() * slot() + 2 * margin, big ? dockh() + margin : zonestrip, 0,
		scrw, scrh, x, y, w, h);
}

static void
placezone(void)
{
	int x, y, w, h;

	if (wl) {
		zonebig = shown;
		wplace();
		return;
	}
	if (!autohide) {
		if (zonemapped) {
			XUnmapWindow(dpy, zonewin);
			zonemapped = 0;
		}
		return;
	}
	zonebig = shown;
	zonerect(zonebig, sw, sh, &x, &y, &w, &h);
	dv_xplace(dpy, zonewin, x, y, w, h, xk);
	if (!zonemapped) {
		XMapWindow(dpy, zonewin);
		zonemapped = 1;
	}
	raisedock();
}

static int
pointerinzone(void)
{
	Window r, c;
	int rx, ry, wx, wy, x, y, w, h;
	unsigned int mask;

	if (wl) /* the surface is the zone, out or away */
		return wpx >= 0;
	if (!XQueryPointer(dpy, root, &r, &c, &rx, &ry, &wx, &wy, &mask))
		return 0;
	rx = (int)(rx / xk), ry = (int)(ry / xk);
	zonerect(1, sw, sh, &x, &y, &w, &h);
	return rx >= x && rx < x + w && ry >= y && ry < y + h;
}

static void
settuck(double to, int animate)
{
	if (to == tuckto && (tuckdur || tuck == to))
		return;
	tuckto = to;
	if (!animate) {
		tuck = to;
		tuckdur = 0;
		placedock();
		return;
	}
	tuckfrom = tuck;
	tuckstart = now();
	tuckdur = to > tuck ? hidetime : showtime;
}

/* The icons at the size asked for, or as large as lets every slot fit
 * along the dock's edge (clear of the bar on the left and right). */
static void
fiticons(void)
{
	int len = vertical() ? sh - 2 * (dv_px(26) + edgegap()) : sw - 2 * edgegap();
	int n = nslots() + (griddrag != NULL), size = wantsize;

	if (sw > 0 && sh > 0)
		while (size > 16 && n * (size + spacing) + 2 * endpad(size) > len)
			size--;
	if (size == iconsize)
		return;
	iconsize = size;
	forgeticons();
	if (ringimg) {
		cairo_surface_destroy(ringimg);
		ringimg = NULL;
	}
	needdraw = 1;
}

/* Works out whether the dock is out, from the windows on the tag in view. */
static void
update(void)
{
	int i, animate;

	fiticons();

	if (wl) {
		composited = 1; /* the compositor blends it */
		occupied = woccupied;
		fullscreen = wfullscreen;
	} else {
		if (XGetSelectionOwner(dpy, XInternAtom(dpy, "_NET_WM_CM_S0", False)) != None)
			compgone = 0, composited = 1;
		else
			composited = compgone > 0;
		occupied = fullscreen = 0;
	}
	for (i = 0; i < nclients && !wl; i++)
		/* only a window on this tag: one on every tag, like the dashboard,
		 * occupies none of them, as in the bar */
		if (!clients[i].skip && clients[i].desktop == curdesk) {
			occupied = 1;
			fullscreen |= clients[i].fullscreen;
		}
	autohide = !fullscreen && (visibility == VisHidden || (visibility == VisAuto && occupied));
	if (!autohide)
		revealed = 0;
	shown = griddrag || (!fullscreen && (!autohide || revealed || menu.pid || settings.fd >= 0 || held || dragkey));

	/* It slides only on the tag it was already on: one arriving with a switch
	 * of tag is where it belongs at once. */
	animate = curdesk == placeddesk;
	placeddesk = curdesk;
	settuck(shown ? 0 : dockh(), animate);
	placedock();
	placezone();
	if (shown)
		raisedock();
	needupdate = 0;
	needdraw = 1;
}

/* ---------------------------------------------------------------- app grid */

/* The panels' spacing steps, in pixels. */
#define GPAD       8   /* lg: above and below a cell's contents */
#define GGUTTER    4   /* sm */
#define GMD        6   /* md */
#define GXS        3   /* xs */
#define GBORDER    2
#define GMARGIN    18  /* panelPadding */
#define GHEADER    36
#define GHEADERGAP 10  /* xl */
#define GSCREEN    40  /* the card keeps this far from the screen's edges */
#define GRADIUS    10
#define GROWH      28  /* popupRowHeight: a menu row */

static void showgrid(void);
static void hidegrid(void);

static PangoFontDescription *
gridfontpx(int px)
{
	static PangoFontDescription *cache[33];

	px = px < 1 ? 1 : px > 32 ? 32 : px;
	if (!cache[px]) {
		cache[px] = pango_font_description_from_string(gridfont);
		pango_font_description_set_absolute_size(cache[px], px * PANGO_SCALE);
	}
	return cache[px];
}

/* Text in a font size, ellipsized to width (0: as wide as it is), wrapped
 * onto at most lines lines. */
static PangoLayout *
textlayout(cairo_t *cr, const char *text, int px, int width, int lines)
{
	PangoLayout *l = pango_cairo_create_layout(cr);

	pango_layout_set_font_description(l, gridfontpx(px));
	pango_layout_set_text(l, text, -1);
	if (width > 0) {
		pango_layout_set_width(l, width * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	}
	if (lines > 1) {
		pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
		pango_layout_set_height(l, -lines);
	}
	return l;
}

/* The card fits whole columns, up to gridcolumns, and the grid sits centered
 * in it; it shows gridrows rows and scrolls for the rest. */
static void
gridlayout(void)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	PangoLayout *l;
	int inset = GMARGIN + GBORDER;

	l = textlayout(cr, "Ag", 12, 0, 1);
	pango_layout_get_pixel_size(l, NULL, &g.line);
	g_object_unref(l);
	l = textlayout(cr, "Ag", 10, 0, 1);
	pango_layout_get_pixel_size(l, NULL, &g.vline);
	g_object_unref(l);
	cairo_destroy(cr);
	cairo_surface_destroy(s);

	g.cellw = (int)lround(gridicon * 2.2);
	g.cellh = GPAD * 2 + gridicon + GMD + g.line * 2 + GXS + g.vline;
	g.cardw = gridcolumns * g.cellw + inset * 2;
	if (g.cardw > sw - GSCREEN * 2)
		g.cardw = sw - GSCREEN * 2;
	g.columns = (g.cardw - inset * 2) / g.cellw;
	g.columns = g.columns < 1 ? 1 : g.columns;
	g.vieww = g.columns * g.cellw;
	g.cardh = inset * 2 + GHEADER + GHEADERGAP + gridrows * g.cellh;
	if (g.cardh > sh - GSCREEN * 2)
		g.cardh = sh - GSCREEN * 2;
	g.viewh = g.cardh - inset * 2 - GHEADER - GHEADERGAP;
	g.cardx = (sw - g.cardw) / 2;
	g.cardy = (sh - g.cardh) / 2;
	g.viewx = g.cardx + (g.cardw - g.vieww) / 2;
	g.viewy = g.cardy + inset + GHEADER + GHEADERGAP;
}

static int
maxscroll(void)
{
	int rows = (ngridapps + g.columns - 1) / g.columns;

	return rows * g.cellh > g.viewh ? rows * g.cellh - g.viewh : 0;
}

static void
scrollby(int dy)
{
	gridscroll += dy;
	gridscroll = gridscroll < 0 ? 0 : gridscroll > maxscroll() ? maxscroll() : gridscroll;
	needgrid = 1;
}

/* ------------------------------------------------- the grid: finding apps */

/* The ranking: the name's start, the id's start, inside the name,
 * inside the id, anywhere, then the initials; -1 is no match. Every word
 * typed has to be found somewhere. */
static int
score(Entry *e, const char *q)
{
	char terms[256], *t, *save;
	const char *p;
	int lq = strlen(q);

	if (!*q)
		return 0;
	snprintf(terms, sizeof terms, "%s", q);
	for (t = strtok_r(terms, " ", &save); t; t = strtok_r(NULL, " ", &save))
		if (!strstr(e->search, t) && !(strlen(t) <= 5 && strstr(e->acronym, t)))
			return -1;
	if (!strncmp(e->lname, q, lq))
		return 10000 - strlen(e->lname);
	if (!strncmp(e->lid, q, lq))
		return 9500 - strlen(e->lid);
	if ((p = strstr(e->lname, q)))
		return 8000 - (p - e->lname) * 10 - strlen(e->lname);
	if ((p = strstr(e->lid, q)))
		return 7600 - (p - e->lid) * 10 - strlen(e->lid);
	if ((p = strstr(e->search, q)))
		return 6000 - (p - e->search);
	if ((p = strstr(e->acronym, q)))
		return p == e->acronym ? 5000 - (int)strlen(e->acronym)
			: 4600 - (p - e->acronym) * 10 - (int)strlen(e->acronym);
	return 4000 - strlen(e->lname);
}

static int gridquery;

static int
bymatch(const void *a, const void *b)
{
	const Match *x = a, *y = b;
	int r;

	if (gridquery && x->score != y->score)
		return y->score - x->score;
	if ((r = strcmp(x->e->lname, y->e->lname)))
		return r;
	return strcmp(x->e->name, y->e->name);
}

/* The apps matching what's typed. keep: an app to stay on, where the list
 * changed under it (apps installed or removed while open); otherwise the
 * first app is selected and the grid goes back to the top. */
static void
gridrefilter(const char *keep)
{
	char q[256], *p;
	Entry *e;
	int n = 0, i;

	snprintf(q, sizeof q, "%s", gridfilter);
	for (p = q; *p; p++)
		*p = tolower((unsigned char)*p);
	p = trim(q);
	gridquery = !!*p;
	for (e = entries; e; e = e->next)
		n += e->listed;
	free(gridapps);
	gridapps = ecalloc(n ? n : 1, sizeof *gridapps);
	ngridapps = 0;
	for (e = entries; e; e = e->next) {
		int sc;
		if (!e->listed || (sc = score(e, p)) < 0)
			continue;
		gridapps[ngridapps++] = (Match){ e, sc };
	}
	qsort(gridapps, ngridapps, sizeof *gridapps, bymatch);

	gridsel = 0;
	gridhover = -1;
	if (keep) {
		for (i = 0; i < ngridapps; i++)
			if (!strcmp(gridapps[i].e->id, keep))
				gridsel = i;
		scrollby(0);
	} else {
		gridscroll = 0;
	}
	if (gridmenu && !findentry(gridmenu)) {
		free(gridmenu);
		gridmenu = NULL;
	}
	needgrid = 1;
}

static void
setfilter(const char *text)
{
	snprintf(gridfilter, sizeof gridfilter, "%s", text);
	gridrefilter(NULL);
}

/* ------------------------------------------- the grid: package versions */

/* The version of the package each app comes from, shown under the app in
 * focus: pacman -Qo on the desktop
 * files, asked again each time the grid opens, since upgrades leave them be. */
static void
startversions(void)
{
	const char **argv;
	int out[2], n = 0, devnull;
	Entry *e;

	if (vscan.pid)
		return;
	for (e = entries; e; e = e->next)
		n += e->listed;
	argv = ecalloc(n + 3, sizeof *argv);
	n = 0;
	argv[n++] = "pacman";
	argv[n++] = "-Qo";
	for (e = entries; e; e = e->next)
		if (e->listed)
			argv[n++] = e->path;
	if (n == 2 || pipe2(out, O_CLOEXEC)) {
		free(argv);
		return;
	}
	if ((vscan.pid = fork()) == 0) {
		signal(SIGCHLD, SIG_DFL);
		dup2(out[1], 1);
		if ((devnull = open("/dev/null", O_WRONLY)) >= 0)
			dup2(devnull, 2); /* a file no package owns is no news */
		setenv("LC_ALL", "C", 1);
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}
	free(argv);
	close(out[1]);
	if (vscan.pid < 0) {
		vscan.pid = 0;
		close(out[0]);
		return;
	}
	vscan.fd = out[0];
	vscan.len = 0;
}

static const char *
versionof(const char *id)
{
	int i;

	for (i = 0; i + 1 < nversions; i += 2)
		if (!strcmp(versions[i], id))
			return versions[i + 1];
	return "";
}

/* "<file> is owned by <package> <epoch:version-release>" lines; the version
 * shown leaves out the epoch and release. */
static void
readversions(void)
{
	char *line, *next, *own, *ver, *p;
	ssize_t n;
	Entry *e;
	int i;

	if (vscan.cap - vscan.len < 4096) {
		vscan.cap = vscan.cap ? vscan.cap * 2 : 16384;
		vscan.buf = realloc(vscan.buf, vscan.cap);
	}
	if ((n = read(vscan.fd, vscan.buf + vscan.len, vscan.cap - vscan.len - 1)) > 0) {
		vscan.len += n;
		return;
	}
	close(vscan.fd);
	vscan.fd = -1;
	vscan.pid = 0;
	vscan.buf[vscan.len] = '\0';

	for (i = 0; i < nversions; i++)
		free(versions[i]);
	free(versions);
	versions = NULL;
	nversions = 0;
	for (line = vscan.buf; line && *line; line = next) {
		if ((next = strchr(line, '\n')))
			*next++ = '\0';
		if (!(own = strstr(line, " is owned by ")) || !(ver = strchr(own + 13, ' ')))
			continue;
		*own = '\0';
		ver++;
		if ((p = strchr(ver, ':')))
			ver = p + 1;
		if ((p = strrchr(ver, '-')))
			*p = '\0';
		for (e = entries; e; e = e->next)
			if (e->listed && !strcmp(e->path, line))
				break;
		if (!e || *versionof(e->id))
			continue;
		versions = realloc(versions, (nversions + 2) * sizeof *versions);
		versions[nversions++] = xstrdup(e->id);
		versions[nversions++] = xstrdup(ver);
	}
	needgrid = 1;
}

/* ------------------------------------------------ the grid: drawing */

static Icon *
gridiconof(Entry *e)
{
	cairo_surface_t *s;
	Icon *ic;

	for (ic = gicons; ic; ic = ic->next)
		if (!strcmp(ic->key, e->id))
			return ic;
	if (!(s = dv_icon(e->icon, gridicon, gridicon)))
		s = dv_icon("application-x-executable", gridicon, gridicon);
	ic = ecalloc(1, sizeof *ic);
	ic->key = xstrdup(e->id);
	ic->surface = s; /* none is remembered too, so it isn't looked for again */
	ic->mono = iconstyle != IconsTheme && tinticons && s && dv_iconmono(s);
	if (iconstyle == IconsTheme && s) {
		DvTheme t = icontheme(theme.bg);
		dv_icontheme(s, &t);
	}
	ic->next = gicons;
	gicons = ic;
	return ic;
}

static void
forgetgridicons(void)
{
	Icon *ic, *next;

	for (ic = gicons; ic; ic = next) {
		next = ic->next;
		if (ic->surface)
			cairo_surface_destroy(ic->surface);
		free(ic->key);
		free(ic);
	}
	gicons = NULL;
}

static void
painticon(cairo_t *cr, Entry *e, double x, double y)
{
	Icon *ic = gridiconof(e);

	if (!ic->surface)
		return;
	if (ic->mono) {
		double c[3];

		memcpy(c, theme.fg, sizeof c);
		if (tinted && iconstyle == IconsMono)
			dv_readable(tint, theme.bg, iconcontrast, c);
		cairo_set_source_rgb(cr, c[0], c[1], c[2]);
		cairo_mask_surface(cr, ic->surface, x, y);
	} else {
		cairo_set_source_surface(cr, ic->surface, x, y);
		cairo_paint(cr);
	}
}

/* An app: its icon, its name under it, and for the one in focus, the name
 * marked and the version beneath. */
static void
paintcell(cairo_t *cr, int i, int x, int y)
{
	Entry *e = gridapps[i].e;
	int sel = i == gridsel, textw = g.cellw - 2 * (GGUTTER + GMD), ny = y + GPAD + gridicon + GMD, pw, ph;
	const char *ver;
	PangoLayout *l;
	PangoRectangle log;

	painticon(cr, e, x + (g.cellw - gridicon) / 2, y + GPAD);

	l = textlayout(cr, e->name, 12, textw, 2);
	pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
	pango_layout_get_pixel_extents(l, NULL, &log);
	if (sel) {
		pw = log.width + 2 * GMD;
		pw = pw > g.cellw - 2 * GGUTTER ? g.cellw - 2 * GGUTTER : pw;
		ph = log.height + 2 * GXS;
		dv_roundrect(cr, x + (g.cellw - pw) / 2.0, ny - GXS, pw, ph, 6);
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.08);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, theme.accent[0], theme.accent[1], theme.accent[2]);
	} else {
		cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
	}
	cairo_move_to(cr, x + GGUTTER + GMD, ny);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);

	if (sel && *(ver = versionof(e->id))) {
		l = textlayout(cr, ver, 10, textw, 1);
		pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.58);
		cairo_move_to(cr, x + GGUTTER + GMD, ny + log.height + 2 * GXS);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
}

static const char *
menulabel(int row)
{
	return row == 0 ? "Open" : pinned(gridmenu) ? "Remove from Dock" : "Keep in Dock";
}

/* The right button's menu: opens along from the pointer, inside the screen. */
static void
paintmenu(cairo_t *cr)
{
	PangoLayout *l;
	int i, w, widest = 0, pad = GGUTTER;

	for (i = 0; i < 2; i++) {
		l = textlayout(cr, menulabel(i), 12, 0, 1);
		pango_layout_get_pixel_size(l, &w, NULL);
		widest = w > widest ? w : widest;
		g_object_unref(l);
	}
	menuw = (widest + 20 > 160 ? widest + 20 : 160) + pad * 2;
	menuh = 2 * GROWH + pad * 2;
	menux = menux > sw - menuw - 8 ? sw - menuw - 8 : menux;
	menuy = menuy > sh - menuh - 8 ? sh - menuh - 8 : menuy;

	dv_roundrect(cr, menux + 0.5, menuy + 0.5, menuw - 1, menuh - 1, GRADIUS);
	cairo_set_source_rgb(cr, theme.bg[0], theme.bg[1], theme.bg[2]);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.4);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	for (i = 0; i < 2; i++) {
		if (i == menuhover) {
			dv_roundrect(cr, menux + pad, menuy + pad + i * GROWH, menuw - 2 * pad, GROWH, 6);
			cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.08);
			cairo_fill(cr);
		}
		l = textlayout(cr, menulabel(i), 12, 0, 1);
		pango_layout_get_pixel_size(l, NULL, &w);
		cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
		cairo_move_to(cr, menux + pad + 10, menuy + pad + i * GROWH + (GROWH - w) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
}

static void
paintgrid(void)
{
	int inset = GMARGIN + GBORDER, hx = g.viewx + GGUTTER, hy = g.cardy + inset, hw = g.vieww - 2 * GGUTTER;
	int i, first, last, h;
	char msg[320];
	cairo_surface_t *img, *win;
	PangoLayout *l;
	cairo_t *cr;
	Entry *e;

	img = dv_scaledimage(CAIRO_FORMAT_ARGB32, sw, sh, wl ? gsurf ? dv_wscale(gsurf) : 1 : xk);
	cr = cairo_create(img);

	if (griddrag) {
		/* The grid steps aside so the dock shows, and the app's icon follows
		 * the pointer down to it. */
		if ((e = findentry(griddrag)))
			painticon(cr, e, gdragx - gridicon / 2.0, gdragy - gridicon / 2.0);
		goto show;
	}

	cairo_set_source_rgba(cr, theme.bg[0], theme.bg[1], theme.bg[2], composited ? scrimalpha : 1);
	cairo_paint(cr);

	dv_roundrect(cr, g.cardx + GBORDER / 2.0, g.cardy + GBORDER / 2.0, g.cardw - GBORDER, g.cardh - GBORDER, GRADIUS);
	cairo_set_source_rgb(cr, theme.bg[0], theme.bg[1], theme.bg[2]);
	cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
	cairo_set_line_width(cr, GBORDER);
	cairo_stroke(cr);

	/* the search, or what to do */
	dv_roundrect(cr, hx, hy, hw, GHEADER, 6);
	cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.06);
	cairo_fill(cr);
	l = textlayout(cr, *gridfilter ? gridfilter : "Search apps…", 16, hw - 20, 1);
	pango_layout_get_pixel_size(l, NULL, &h);
	cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], *gridfilter ? 1 : 0.58);
	cairo_move_to(cr, hx + 10, hy + (GHEADER - h) / 2.0);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);

	cairo_save(cr);
	cairo_rectangle(cr, g.viewx, g.viewy, g.vieww, g.viewh);
	cairo_clip(cr);
	first = gridscroll / g.cellh * g.columns;
	last = ((gridscroll + g.viewh) / g.cellh + 1) * g.columns;
	for (i = first; i < ngridapps && i < last; i++)
		paintcell(cr, i, g.viewx + i % g.columns * g.cellw, g.viewy + i / g.columns * g.cellh - gridscroll);
	cairo_restore(cr);

	if (!ngridapps) {
		snprintf(msg, sizeof msg, "No apps match “%s”", gridfilter);
		l = textlayout(cr, msg, 14, g.vieww - 20, 1);
		pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
		pango_layout_get_pixel_size(l, NULL, &h);
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], 0.7);
		cairo_move_to(cr, g.viewx + 10, g.viewy + (g.viewh - h) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
	if (gridmenu)
		paintmenu(cr);

show:
	cairo_destroy(cr);
	if (wl) {
		/* tried again on the next pass when no buffer is free */
		if (gsurf && (win = dv_wbuffer(gsurf))) {
			cr = cairo_create(win);
			cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
			cairo_set_source_surface(cr, img, 0, 0);
			cairo_paint(cr);
			cairo_destroy(cr);
			dv_wpresent(gsurf);
			needgrid = 0;
		}
		cairo_surface_destroy(img);
		return;
	}
	win = dv_xsurface(dpy, gridwin, vis.visual, sw, sh, xk);
	cr = cairo_create(win);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_surface(cr, img, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(win);
	cairo_surface_destroy(win);
	cairo_surface_destroy(img);
	needgrid = 0;
}

/* ------------------------------------------------ the grid: doing things */

static int
incard(double x, double y)
{
	return x >= g.cardx && x < g.cardx + g.cardw && y >= g.cardy && y < g.cardy + g.cardh;
}

static int
cellat(double x, double y)
{
	int col, row, i;

	if (x < g.viewx || x >= g.viewx + g.vieww || y < g.viewy || y >= g.viewy + g.viewh)
		return -1;
	col = (int)(x - g.viewx) / g.cellw;
	row = (int)(y - g.viewy + gridscroll) / g.cellh;
	i = row * g.columns + col;
	return col < g.columns && i < ngridapps ? i : -1;
}

static int
menurowat(double x, double y)
{
	int pad = GGUTTER;

	if (!gridmenu || x < menux + pad || x >= menux + menuw - pad || y < menuy + pad || y >= menuy + menuh - pad)
		return -1;
	return (int)(y - menuy - pad) / GROWH;
}

static void
closemenu(void)
{
	free(gridmenu);
	gridmenu = NULL;
	menuhover = -1;
	needgrid = 1;
}

/* Keeps the app in focus in view. */
static void
step(int delta)
{
	int top;

	if (!ngridapps)
		return;
	gridsel += delta;
	gridsel = gridsel < 0 ? 0 : gridsel >= ngridapps ? ngridapps - 1 : gridsel;
	top = gridsel / g.columns * g.cellh;
	if (top < gridscroll)
		gridscroll = top;
	else if (top + g.cellh > gridscroll + g.viewh)
		gridscroll = top + g.cellh - g.viewh;
	needgrid = 1;
}

static void
gridlaunch(Entry *e)
{
	hidegrid();
	if (e)
		launchentry(e);
}

static void
menuact(int row)
{
	char *id = gridmenu;

	gridmenu = NULL;
	menuhover = -1;
	if (row == 0)
		gridlaunch(findentry(id));
	else if (pinned(id))
		unpin(id);
	else if (findentry(id))
		placeat(id, nitems);
	free(id);
	needgrid = 1;
}

/* Where in the dock an app dragged down from the grid would land: between
 * the two apps nearest the pointer, once it is near the dock. */
static void
dockincoming(double x, double y)
{
	int n = kept(), base = (FIXED + n) * slot(), pad = endpad(iconsize) + slot(), to = -1;
	int left = shape == ShapeFull && vertical() ? sh - (fulllength() + base) / 2 : ((vertical() ? sh : sw) - base) / 2;
	double a = vertical() ? y : x; /* along the dock's edge, and how far from it */
	double off = position == PosLeft ? x : position == PosRight ? sw - x : sh - y;

	if (off <= dockh() + slot() / 2 && a >= left - pad && a < left + base + pad) {
		to = (int)floor((a - left - FIXED * slot()) / slot() + 0.5);
		to = to < 0 ? 0 : to > n ? n : to;
	}
	if (to != incoming) {
		incoming = to;
		needupdate = needdraw = 1;
	}
}

/* A key, with its text (n bytes: Latin-1 from X, UTF-8 under Wayland) and
 * the modifiers as X's mask. */
static void
gridkey(KeySym ks, const char *buf, int n, unsigned int state, int utf8)
{
	unsigned int mods = state & (ControlMask | Mod1Mask | Mod4Mask);
	size_t len = strlen(gridfilter);
	unsigned char c;
	int i;

	/* The grid holds the keyboard, so dwm never sees its keys while it's
	 * open: F4 or Super + Alt + Space, which opened it, closes it, and Super +
	 * Space goes on to the launcher, as it would without the grid. */
	if (ks == XF86XK_LaunchB || ks == XK_F4) { /* a Mac's F4 sends the first, with Fn the second */
		hidegrid();
		return;
	}
	if (ks == XK_space && (mods & Mod4Mask)) {
		hidegrid();
		if (!(mods & Mod1Mask))
			spawn(launchercmd);
		return;
	}
	if (ks == XK_Escape) {
		if (gridmenu)
			closemenu();
		else if (len)
			setfilter("");
		else
			hidegrid();
		return;
	}
	if (gridmenu || griddrag)
		return;
	switch (ks) {
	case XK_BackSpace:
		if (!len || (mods & (Mod1Mask | Mod4Mask)))
			return;
		if (mods & ControlMask) { /* a word */
			while (len && gridfilter[len - 1] == ' ')
				len--;
			while (len && gridfilter[len - 1] != ' ')
				len--;
		} else { /* a character */
			do
				len--;
			while (len && (gridfilter[len] & 0xC0) == 0x80);
		}
		gridfilter[len] = '\0';
		gridrefilter(NULL);
		return;
	case XK_Left: case XK_KP_Left:   step(-1); return;
	case XK_Right: case XK_KP_Right: step(1); return;
	case XK_Up: case XK_KP_Up:       step(-g.columns); return;
	case XK_Down: case XK_KP_Down:   step(g.columns); return;
	case XK_Return: case XK_KP_Enter:
		if (ngridapps)
			gridlaunch(gridapps[gridsel].e);
		return;
	}
	if (ks == XK_u && mods == ControlMask) {
		setfilter("");
		return;
	}
	if (n <= 0 || (mods & (ControlMask | Mod1Mask | Mod4Mask)))
		return;
	/* XLookupString gives Latin-1; the filter is UTF-8 */
	for (i = 0; i < n && len + 2 < sizeof gridfilter; i++) {
		c = buf[i];
		if (c < 32 || c == 127)
			continue;
		if (c < 0x80 || utf8) {
			gridfilter[len++] = c;
		} else {
			gridfilter[len++] = 0xC0 | c >> 6;
			gridfilter[len++] = 0x80 | (c & 0x3F);
		}
	}
	gridfilter[len] = '\0';
	gridrefilter(NULL);
}

static void
gridxkey(XKeyEvent *ke)
{
	char buf[32];
	KeySym ks;
	int n = XLookupString(ke, buf, sizeof buf, &ks, NULL);

	if (dv_xlevelkey(ke))
		return;
	gridkey(ks, buf, n, ke->state, 0);
}

/* A button at x, y on the screen. */
static void
gridpress(double x, double y, unsigned int button)
{
	if (button == Button4 || button == Button5) {
		scrollby(button == Button4 ? -g.cellh / 2 : g.cellh / 2);
		return;
	}
	gridbutton = button;
	gpressx = x;
	gpressy = y;
	gridpressed = gridmenu ? -1 : cellat(gpressx, gpressy);
	gridpressmenu = menurowat(gpressx, gpressy);
}

static void
gridmotion(double x, double y, unsigned int state)
{
	int c;

	if (griddrag) {
		gdragx = x;
		gdragy = y;
		dockincoming(gdragx, gdragy);
		needgrid = 1;
		return;
	}
	/* A press that wanders is a drag in the making, not a click. */
	if (gridpressed >= 0 && gridbutton == Button1 && (state & Button1Mask)
		&& hypot(x - gpressx, y - gpressy) > 4) {
		griddrag = xstrdup(gridapps[gridpressed].e->id);
		gdragx = x;
		gdragy = y;
		incoming = -1;
		dockincoming(gdragx, gdragy);
		needupdate = needgrid = 1; /* the dock comes out to take it */
		return;
	}
	if (gridmenu) {
		if ((c = menurowat(x, y)) != menuhover) {
			menuhover = c;
			needgrid = 1;
		}
		return;
	}
	if ((c = cellat(x, y)) != gridhover) {
		gridhover = c;
		if (c >= 0) {
			gridsel = c;
			needgrid = 1;
		}
	}
}

static void
gridrelease(double x, double y, unsigned int button)
{
	int c, row;

	if (button != gridbutton)
		return;
	gridbutton = 0;
	if (griddrag) {
		if (incoming >= 0 && findentry(griddrag))
			placeat(griddrag, incoming);
		hidegrid();
		return;
	}
	if (gridmenu) {
		/* a click on a row does it; one anywhere else just closes the menu */
		if ((row = menurowat(x, y)) >= 0 && row == gridpressmenu)
			menuact(row);
		else if (gridpressmenu < 0)
			closemenu();
		return;
	}
	if ((c = cellat(x, y)) >= 0 && c == gridpressed) {
		gridsel = c;
		if (button == Button3) {
			gridmenu = xstrdup(gridapps[c].e->id);
			menux = (int)x;
			menuy = (int)y;
			menuhover = -1;
			needgrid = 1;
		} else if (button == Button1) {
			gridlaunch(gridapps[c].e);
		}
		return;
	}
	if (!incard(x, y) && !incard(gpressx, gpressy))
		hidegrid();
}

static void wgridconfigure(DvWsurface *s, int w, int h, void *data);

static int
gridgrab(void)
{
	if (wl) /* the overlay holds the keyboard */
		return gridgrabbed = 1;
	if (XGrabKeyboard(dpy, gridwin, True, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess)
		return 0;
	if (XGrabPointer(dpy, gridwin, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
		GrabModeAsync, GrabModeAsync, None, None, CurrentTime) != GrabSuccess) {
		XUngrabKeyboard(dpy, CurrentTime);
		return 0;
	}
	return gridgrabbed = 1;
}

static void
showgrid(void)
{
	if (gridopen)
		return;
	gridopen = 1;
	gridfilter[0] = '\0';
	gridlayout();
	gridrefilter(NULL);
	if (wl) {
		/* sized at its configure, which lays the grid out again */
		gsurf = dv_wpanel(wl, "sxn-apps", wgridconfigure, NULL);
		gridgrab();
		startversions();
		needgrid = 1;
		return;
	}
	dv_xplace(dpy, gridwin, 0, 0, sw, sh, xk);
	XMapRaised(dpy, gridwin);
	/* the key or click that opened it may hold the keyboard a moment longer */
	gridgrabbed = 0;
	grabuntil = now() + 1000;
	gridgrab();
	startversions();
	needgrid = 1;
}

static void
hidegrid(void)
{
	if (!gridopen)
		return;
	if (wl) {
		dv_wdestroy(gsurf);
		gsurf = NULL;
	} else {
		XUngrabKeyboard(dpy, CurrentTime);
		XUngrabPointer(dpy, CurrentTime);
		XUnmapWindow(dpy, gridwin);
	}
	gridopen = gridgrabbed = 0;
	free(gridmenu);
	gridmenu = NULL;
	free(griddrag);
	griddrag = NULL;
	incoming = -1;
	gridpressed = gridpressmenu = -1;
	gridbutton = 0;
	free(gridapps);
	gridapps = NULL;
	ngridapps = 0;
	needupdate = needdraw = 1;
	if (autohide && revealed && !pointerinzone())
		hidedeadline = now() + hidedelay;
}

static void
gridhandle(XEvent *ev)
{
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			needgrid = 1;
		break;
	case KeyPress:
		gridxkey(&ev->xkey);
		break;
	case ButtonPress:
		gridpress(ev->xbutton.x_root, ev->xbutton.y_root, ev->xbutton.button);
		break;
	case ButtonRelease:
		gridrelease(ev->xbutton.x_root, ev->xbutton.y_root, ev->xbutton.button);
		break;
	case MotionNotify:
		gridmotion(ev->xmotion.x_root, ev->xmotion.y_root, ev->xmotion.state);
		break;
	}
}

/* `sxn-dock apps`: asks the running dock to open its app grid, or close it. */
/* Asks the running dock to open or close the app grid, or only to close it
 * (data.l[0] 1), which is what the lock asks before it takes the keyboard. */
static int
sendapps(int close)
{
	XWindowAttributes wa;
	XEvent ev = { 0 };
	unsigned long n;
	Window *w;

	if (wl) {
		if (dv_runsend("dock-request", close ? "apps close\n" : "apps\n") < 0) {
			fprintf(stderr, "sxn-dock: no dock is running\n");
			return 1;
		}
		return 0;
	}
	root = DefaultRootWindow(dpy);
	atom[SxnDockWindow] = XInternAtom(dpy, atomnames[SxnDockWindow], False);
	if (!(w = (Window *)getprop(root, atom[SxnDockWindow], XA_WINDOW, &n)) || !n
		|| !XGetWindowAttributes(dpy, w[0], &wa)) {
		fprintf(stderr, "sxn-dock: no dock is running\n");
		return 1;
	}
	ev.xclient.type = ClientMessage;
	ev.xclient.window = w[0];
	ev.xclient.message_type = XInternAtom(dpy, atomnames[SxnDockApps], False);
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = close;
	XSendEvent(dpy, w[0], False, NoEventMask, &ev);
	XFree(w);
	XSync(dpy, False);
	return 0;
}

/* ------------------------------------------------------------------ events */

static int
slotat(int x, int y)
{
	int i;

	if (x < firstslot() || y < 0 || y >= dockh())
		return -1;
	i = (x - firstslot()) / slot();
	return i < nslots() ? i : -1;
}

static void
click(int s, unsigned int button)
{
	Item *it;

	if (s == MissionSlot || s == AppsSlot) {
		if (button == Button1 && s == MissionSlot)
			spawn(missioncmd);
		else if (button == Button1)
			showgrid();
		else if (button == Button3)
			openmenu(-1);
		return;
	}
	it = &items[s - FIXED];
	if (button == Button1)
		activate(it);
	else if (button == Button2)
		launch(it);
	else if (button == Button3)
		openmenu(s);
}

static void
sethover(int s)
{
	if (s != hover) {
		hover = s;
		needdraw = 1;
	}
}

/* Dragging an app with the left button: once the pointer has gone 6 pixels
 * along the dock, the app follows it and the apps it passes step aside. A
 * press that wanders 4 pixels is no longer a click. The press itself grabs
 * the pointer, so the dock hears the drag wherever it goes. */
static int
drag(int x, int y, unsigned int state)
{
	double dx = x - pressx;
	int to;

	if (pressed < FIXED || pressbutton != Button1 || !(state & Button1Mask))
		return 0;
	if (hypot(dx, y - pressy) > 4)
		dragged = 1;
	if (!dragkey) {
		if (fabs(dx) < 6)
			return 0;
		dragkey = xstrdup(items[pressed - FIXED].key);
		dragslot = dropslot = pressed - FIXED;
		hover = -1;
		needupdate = 1;
	}
	dragoffset = dx;
	to = dragslot + (int)lround(dx / slot());
	dropslot = to < 0 ? 0 : to >= nitems ? nitems - 1 : to;
	needdraw = 1;
	return 1;
}

static void
drop(void)
{
	char *key = dragkey;
	int i;

	dragkey = NULL;
	if (dropslot != dragslot)
		placeat(key, dropslot);
	free(key);
	dragslot = dropslot = -1;
	dragoffset = 0;
	/* the new order puts every app where it was shown */
	for (i = 0; i < MAXITEMS; i++)
		shifts[i] = 0;
	needupdate = needdraw = 1;
	if (autohide && revealed && !pointerinzone())
		hidedeadline = now() + hidedelay;
}

/* The button coming up at u, v along the strip: a click on a slot, the
 * dock's menu from the right button on the shelf's ends, or a drop. */
static void
release(int u, int v, unsigned int button)
{
	if (dragkey)
		drop();
	else if (!dragged && pressed >= 0 && pressed == slotat(u, v))
		click(pressed, button);
	else if (!dragged && pressed < 0 && button == Button3 && pressbutton == Button3
		&& pressx >= 0 && pressx < dockw() && pressy >= 0 && pressy < dockh())
		openmenu(-1); /* the shelf's ends: the dock's own menu */
	pressed = -1;
}

/* The session's scale changed (the root's _SXN_SCALE): the dock starts
 * again at it. Its windows go with the old connection. */
static char **selfargv;

static void
startagain(void)
{
	char path[PATH_MAX];
	ssize_t len;

	XCloseDisplay(dpy);
	/* by its real path: /proc/self/exe would rename the process "exe" */
	if ((len = readlink("/proc/self/exe", path, sizeof path - 1)) > 0) {
		path[len] = '\0';
		execv(path, selfargv);
	}
	execvp(selfargv[0], selfargv);
	perror("sxn-dock: execv");
	_exit(1);
}

static void
handle(XEvent *ev)
{
	int i, u, v;

	if (fixesevent >= 0 && ev->type == fixesevent + XFixesSelectionNotify) {
		if (((XFixesSelectionNotifyEvent *)ev)->owner == None && composited)
			compgone = now() + compwait;
		else
			needupdate = needunder = 1; /* the windows' pictures are new ones */
		return;
	}
	if (underevent(ev))
		return;
	dv_xunits(ev, xk);
	if (ev->xany.window == gridwin && ev->type != PropertyNotify) {
		gridhandle(ev);
		return;
	}
	switch (ev->type) {
	case ClientMessage:
		if (ev->xclient.window == dockwin && ev->xclient.message_type == atom[SxnDockApps]) {
			if (gridopen)
				hidegrid();
			else if (!ev->xclient.data.l[0])
				showgrid();
		}
		break;
	case Expose:
		if (ev->xexpose.window == dockwin && !ev->xexpose.count)
			needdraw = 1;
		break;
	case EnterNotify:
		hidedeadline = 0;
		if (autohide && !revealed) {
			revealed = 1;
			needupdate = 1;
		}
		if (ev->xcrossing.window == dockwin) {
			tostrip(ev->xcrossing.x, ev->xcrossing.y, &u, &v);
			sethover(slotat(u, v));
		}
		break;
	case LeaveNotify:
		if (dragkey)
			break; /* the pointer is still ours until the button comes up */
		if (ev->xcrossing.window == dockwin)
			sethover(-1);
		if (autohide && revealed)
			hidedeadline = now() + hidedelay;
		break;
	case MotionNotify:
		tostrip(ev->xmotion.x, ev->xmotion.y, &u, &v);
		if (drag(u, v, ev->xmotion.state))
			break;
		sethover(slotat(u, v));
		break;
	case ButtonPress:
		tostrip(ev->xbutton.x, ev->xbutton.y, &u, &v);
		pressed = slotat(u, v);
		pressbutton = ev->xbutton.button;
		pressx = u;
		pressy = v;
		dragged = 0;
		break;
	case ButtonRelease:
		tostrip(ev->xbutton.x, ev->xbutton.y, &u, &v);
		release(u, v, ev->xbutton.button);
		break;
	case ConfigureNotify:
		if (ev->xconfigure.window == root) {
			sw = dv_pixels(ev->xconfigure.width, 1 / xk);
			sh = dv_pixels(ev->xconfigure.height, 1 / xk);
			needupdate = 1;
			if (gridopen) {
				gridlayout();
				scrollby(0);
				dv_xplace(dpy, gridwin, 0, 0, sw, sh, xk);
			}
		}
		break;
	case PropertyNotify:
		if (ev->xproperty.window == root) {
			if (ev->xproperty.atom == atom[NetClientList]) {
				updateclients();
				needrebuild = 1;
			} else if (ev->xproperty.atom == atom[NetCurrentDesktop]) {
				curdesk = getcardinal(root, atom[NetCurrentDesktop], 0);
				needupdate = 1;
			} else if (ev->xproperty.atom == atom[NetActiveWindow]) {
				Window *w;
				unsigned long n;
				if ((w = (Window *)getprop(root, atom[NetActiveWindow], XA_WINDOW, &n))) {
					active = n ? w[0] : None;
					XFree(w);
				}
				if (shown)
					raisedock();
			} else if (ev->xproperty.atom == atom[XRootPmapId]) {
				needwall = needdraw = needshot = 1; /* a new wallpaper */
			} else if (ev->xproperty.atom == atom[SxnScale]) {
				if (dv_xscale(dpy) != xk) {
					dv_xpointersize(xk, dv_xscale(dpy));
					startagain();
				}
			} else if (ev->xproperty.atom == atom[SxnTheme]) {
				loadcolors();
				if (iconstyle == IconsTheme) {   /* painted in the old one's */
					forgeticons();
					forgetgridicons();
					needupdate = 1;   /* the title bars' too */
				}
				needdraw = needgrid = 1;
			}
			break;
		}
		for (i = 0; i < nclients; i++) {
			if (clients[i].win != ev->xproperty.window)
				continue;
			if (ev->xproperty.atom == atom[SxnPlaying]) {
				readclient(&clients[i]);
				needdraw = 1;
			} else if (ev->xproperty.atom == atom[NetWMDesktop] || ev->xproperty.atom == atom[NetWMState]) {
				readclient(&clients[i]);
				needupdate = needrebuild = 1; /* skip-taskbar may have changed */
			} else if (ev->xproperty.atom == XA_WM_CLASS) {
				matchclient(&clients[i]);
				needrebuild = 1;
			} else if (ev->xproperty.atom == atom[NetWMIcon] && !clients[i].entry) {
				forgeticons();
				needdraw = 1;
			} else if (ev->xproperty.atom == atom[NetWMIcon]) {
				retryicons(); /* its app's icon may have been missing */
				needdraw = 1;
			}
		}
		break;
	}
}

/* One frame of whatever is moving; returns whether anything still is. */
static int
tick(void)
{
	double t = now(), dt = lasttick ? t - lasttick : 16, target, p, k;
	int moving = 0, i;

	lasttick = t;
	if (tuckdur) {
		p = fmin(1, (t - tuckstart) / tuckdur);
		tuck = tuckfrom + (tuckto - tuckfrom) * (1 - pow(1 - p, 3));
		if (p >= 1)
			tuckdur = 0;
		placedock();
		moving = 1;
	}
	k = 1 - exp(-dt / 40.0); /* settles in about 120 ms */
	for (i = 0; i < nitems; i++) {
		if (!dragkey)
			target = 0;
		else if (i == dragslot)
			target = dragoffset;
		else if (dragslot < i && i <= dropslot)
			target = -slot();
		else if (dropslot <= i && i < dragslot)
			target = slot();
		else
			target = 0;
		if (i == dragslot && dragkey) {
			shifts[i] = target; /* the dragged one follows the pointer */
		} else if (shifts[i] != target) {
			shifts[i] += (target - shifts[i]) * (1 - exp(-dt / 50.0)); /* about 150 ms */
			if (fabs(shifts[i] - target) < 0.5)
				shifts[i] = target;
			needdraw = moving = 1;
		}
	}
	for (i = 0; i < nslots(); i++) {
		target = i == hover || (dragkey && i - FIXED == dragslot) ? hoverscale() : 1;
		if (hoverscales[i] != target) {
			hoverscales[i] += (target - hoverscales[i]) * k;
			if (fabs(hoverscales[i] - target) < 0.002)
				hoverscales[i] = target;
			if (dragkey || griddrag)
				needdraw = 1;
			stale[i] = needslots = moving = 1;
		}
	}
	for (i = nslots(); i < MAXITEMS + FIXED; i++)
		hoverscales[i] = 1;
	if (launches) {
		needdraw = moving = 1;
		for (Launch *l = launches; l; l = l->next)
			if (t > l->until)
				needrebuild = 1;
	}
	/* the ring turns only while the dock is out where it can be seen */
	ringing = 0;
	if (dockmapped && tuck < dockh())
		for (i = 0; i < nitems && !ringing; i++)
			ringing = playing(&items[i]);
	if (ringing && t - lastring >= ringframe - 2) {
		lastring = t;
		needring = 1;
	}
	if (gridopen && !gridgrabbed) {
		if (!gridgrab() && t > grabuntil)
			hidegrid(); /* someone else has the keyboard: no grid without it */
		moving = 1;
	}
	if (hidedeadline && t >= hidedeadline) {
		hidedeadline = 0;
		if (revealed && !menu.pid && settings.fd < 0 && !held && !dragkey && !pointerinzone()) {
			revealed = 0;
			needupdate = 1;
		}
	}
	return moving;
}

/* --------------------------------------------------------------------- main */

static void commonsetup(void);

static void
setup(void)
{
	XSetWindowAttributes wa = { 0 };
	XClassHint ch = { "sxn-dock", "sxn-dock" };
	long noshadow = 0;
	int i;

	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	sw = dv_pixels(DisplayWidth(dpy, screen), 1 / xk);
	sh = dv_pixels(DisplayHeight(dpy, screen), 1 / xk);
	for (i = 0; i < AtomLast; i++)
		atom[i] = XInternAtom(dpy, atomnames[i], False);
	XSetErrorHandler(xerror);
	fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC);

	dv_xvisual(dpy, screen, &vis);
	wa.override_redirect = True;
	wa.background_pixel = 0;
	wa.border_pixel = 0;
	wa.colormap = vis.cmap;
	wa.cursor = XCreateFontCursor(dpy, XC_hand2);
	wa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask
		| EnterWindowMask | LeaveWindowMask;
	dockwin = XCreateWindow(dpy, root, 0, DisplayHeight(dpy, screen), 1, 1, 0, vis.depth, InputOutput, vis.visual,
		CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap | CWCursor | CWEventMask, &wa);
	XSetClassHint(dpy, dockwin, &ch);
	XStoreName(dpy, dockwin, "sxn-dock");
	XChangeProperty(dpy, dockwin, atom[NetWMWindowType], XA_ATOM, 32, PropModeReplace,
		(unsigned char *)&atom[NetWMWindowTypeDock], 1);
	XChangeProperty(dpy, dockwin, atom[ComptonShadow], XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&noshadow, 1);

	/* The app grid: the whole screen, over everything while it's open. */
	wa.cursor = XCreateFontCursor(dpy, XC_left_ptr);
	wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
	gridwin = XCreateWindow(dpy, root, 0, 0, dv_pixels(sw, xk), dv_pixels(sh, xk), 0, vis.depth, InputOutput, vis.visual,
		CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap | CWCursor | CWEventMask, &wa);
	XSetClassHint(dpy, gridwin, &(XClassHint){ "sxn-apps", "sxn-dock" });
	XStoreName(dpy, gridwin, "sxn-apps");
	XChangeProperty(dpy, gridwin, atom[ComptonShadow], XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&noshadow, 1);
	/* where `sxn-dock apps` finds the dock */
	XChangeProperty(dpy, root, atom[SxnDockWindow], XA_WINDOW, 32, PropModeReplace,
		(unsigned char *)&dockwin, 1);

	wa.event_mask = EnterWindowMask | LeaveWindowMask;
	zonewin = XCreateWindow(dpy, root, 0, DisplayHeight(dpy, screen), 1, 1, 0, 0, InputOnly, CopyFromParent,
		CWOverrideRedirect | CWEventMask, &wa);
	XSetClassHint(dpy, zonewin, &ch);

	if (!XDamageQueryExtension(dpy, &damageevent, &i) || !XCompositeQueryExtension(dpy, &i, &i))
		damageevent = -1;
	XSelectInput(dpy, root, ROOTEVENTS);

	commonsetup();
	curdesk = getcardinal(root, atom[NetCurrentDesktop], 0);
	updateclients();
	rebuild();
}

/* The folder and those it is in. */
static void
makedirs(char *path)
{
	for (char *p = path + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(path, 0755);
			*p = '/';
		}
	mkdir(path, 0755);
}

/* What both sessions start with: the config folder, the theme, the apps and
 * the pins. */
static void
commonsetup(void)
{
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME");
	int i;

	if (cfg && *cfg)
		snprintf(confdir, sizeof confdir, "%s/scionux/dock", cfg);
	else
		snprintf(confdir, sizeof confdir, "%s/.config/scionux/dock", home ? home : "");
	makedirs(confdir);

	for (i = 0; i <= MAXITEMS; i++)
		hoverscales[i] = 1;
	dv_themedefaults(&theme);
	loadcolors();
	setupappdirs();
	setupicons();
	scanentries();
	loadconfig();
	tuck = tuckto = dockh();
	/* The defaults go out to the file, so the app grid can keep an app in
	 * the dock or take one out by editing it. */
	if (nopinsfile)
		savepins();
}

/* ---------------------------------------------------------------- Wayland */

/* Where the dock is drawn in its surface: against its edge, centred, out
 * past it by its slide. */
static void
wdockrect(int *x, int *y, int *w, int *h)
{
	edgerect(dockw(), dockh(), (int)round(tuck), dsw, dsh, x, y, w, h);
}
static int wdockx(void) { int x, y, w, h; wdockrect(&x, &y, &w, &h); return x; }
static int wdocky(void) { int x, y, w, h; wdockrect(&x, &y, &w, &h); return y; }
static int wanchor(void)
{
	return position == PosLeft ? DV_WANCHORLEFT : position == PosRight ? DV_WANCHORRIGHT : DV_WANCHORBOTTOM;
}

/* The surface's size (the big zone's, which holds the dock) and its input
 * region: the dock while it shows, and the zone, big while the dock is out
 * and a strip along the bottom while it's away; nothing at all when the
 * dock is out of the way for good (a fullscreen window). */
static void
wplace(void)
{
	int x, y, w, h, rect[8], n = 0, zx, zy, zw, zh;

	if (!dsurf)
		return;
	zonerect(1, sw, sh, &x, &y, &w, &h);
	if (w != wantw || h != wanth) {
		wantw = w, wanth = h;
		dv_wsize(dsurf, w, h);
		wnregion = -1;
	}
	if (dsw && dockmapped) { /* the part of it on the surface */
		int x0, y0, x1, y1;
		wdockrect(&zx, &zy, &zw, &zh);
		x0 = zx < 0 ? 0 : zx, y0 = zy < 0 ? 0 : zy;
		x1 = zx + zw > dsw ? dsw : zx + zw, y1 = zy + zh > dsh ? dsh : zy + zh;
		rect[n++] = x0, rect[n++] = y0, rect[n++] = x1 - x0, rect[n++] = y1 - y0;
	}
	if (dsw && autohide) {
		zonerect(zonebig, dsw, dsh, &zx, &zy, &zw, &zh);
		rect[n++] = zx, rect[n++] = zy, rect[n++] = zw, rect[n++] = zh;
	}
	if (n / 4 != wnregion || memcmp(rect, wregionset, n * sizeof *rect)) {
		memcpy(wregionset, rect, n * sizeof *rect);
		wnregion = n / 4;
		dv_wregion(dsurf, rect, n / 4);
		dv_wcommit(dsurf);
	}
	needpresent = 1;
}

/* The dock's picture into a free buffer, at its slide: the rest clear. */
static void
wpresent(void)
{
	cairo_surface_t *buf;
	cairo_t *cr;

	if (!dsurf || !dv_wconfigured(dsurf) || !(buf = dv_wbuffer(dsurf))) {
		needpresent = 1; /* when the compositor lets one go */
		return;
	}
	cr = cairo_create(buf);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	if (dockmapped && dockimg) {
		cairo_set_source_surface(cr, dockimg, wdockx(), wdocky());
		cairo_paint(cr);
	}
	cairo_destroy(cr);
	dv_wpresent(dsurf);
	needpresent = 0;
}

static void
wdockconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h) { /* its output went away: made again on the next */
		dv_wdestroy(dsurf);
		dsurf = NULL;
		return;
	}
	dsw = w, dsh = h;
	wnregion = -1;
	wplace();
	needdraw = 1;
}

static void
wgridconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h) {
		hidegrid();
		return;
	}
	sw = w, sh = h;
	gridlayout();
	scrollby(0);
	needgrid = 1;
}

/* dwl's state, as the bar reads it: whether the workspace in view has a
 * window, and whether one is fullscreen there. */
static void
wreadstate(void)
{
	char buf[256];
	long on, occ, urg, view, fs;

	if (dv_runread("bar", buf, sizeof buf) < 0 || sscanf(buf, "%ld %ld %ld %ld %ld", &on, &occ, &urg, &view, &fs) != 5)
		return;
	woccupied = (occ & view) != 0;
	wfullscreen = fs != 0;
	curdesk = view;
	needupdate = 1;
}

/* `sxn-dock apps [close]`, through the folder's FIFO. */
static void
wreadrequests(void)
{
	ssize_t n;
	char *nl;

	while ((n = read(reqfd, reqbuf + reqlen, sizeof reqbuf - 1 - reqlen)) > 0) {
		reqlen += n;
		reqbuf[reqlen] = '\0';
		while ((nl = strchr(reqbuf, '\n'))) {
			*nl = '\0';
			if (gridopen && !strncmp(reqbuf, "apps", 4))
				hidegrid();
			else if (!strcmp(reqbuf, "apps"))
				showgrid();
			reqlen -= nl + 1 - reqbuf;
			memmove(reqbuf, nl + 1, reqlen + 1);
		}
		if (reqlen == sizeof reqbuf - 1)
			reqlen = 0;
	}
}

static void
winput(const DvWinput *e, void *data)
{
	int x, y;
	unsigned int mask = e->button >= 1 && e->button <= 5 ? Button1Mask << (e->button - 1) : 0;

	if (gsurf && (e->type == DV_WKEY || e->surface == gsurf)) {
		switch (e->type) {
		case DV_WKEY:
			gridkey(e->sym, e->text, strlen(e->text), e->mods, 1);
			break;
		case DV_WPRESS:
			wbuttons |= mask;
			gridpress(e->x, e->y, e->button);
			break;
		case DV_WRELEASE:
			wbuttons &= ~mask;
			gridrelease(e->x, e->y, e->button);
			break;
		case DV_WENTER:
		case DV_WMOTION:
			gridmotion(e->x, e->y, wbuttons);
			break;
		}
		return;
	}
	if (!dsurf || e->surface != dsurf)
		return;
	tostrip((int)floor(e->x) - wdockx(), (int)floor(e->y) - wdocky(), &x, &y);
	switch (e->type) {
	case DV_WENTER:
		wpx = (int)e->x, wpy = (int)e->y;
		hidedeadline = 0;
		if (autohide && !revealed) {
			revealed = 1;
			needupdate = 1;
		}
		sethover(slotat(x, y));
		break;
	case DV_WLEAVE:
		wpx = wpy = -1;
		if (dragkey)
			break; /* the pointer is still ours until the button comes up */
		sethover(-1);
		if (autohide && revealed)
			hidedeadline = now() + hidedelay;
		break;
	case DV_WMOTION:
		wpx = (int)e->x, wpy = (int)e->y;
		/* only the zone takes input, so any motion here is in it; and when
		 * the region shrinks under a still pointer dwl sends no new enter
		 * (X maps the zone under it, and does) */
		hidedeadline = 0;
		if (autohide && !revealed && !dragkey) {
			revealed = 1;
			needupdate = 1;
		}
		if (drag(x, y, wbuttons))
			break;
		sethover(slotat(x, y));
		break;
	case DV_WPRESS:
		if (e->button > Button3)
			break; /* the wheel: nothing in the dock */
		wbuttons |= mask;
		pressed = slotat(x, y);
		pressbutton = e->button;
		pressx = x;
		pressy = y;
		dragged = 0;
		break;
	case DV_WRELEASE:
		wbuttons &= ~mask;
		release(x, y, e->button);
		break;
	}
}

/* The work of one pass, shared by both loops: what changed, then a frame of
 * whatever moves. Returns how long it may sleep (-1: until something
 * happens). */
static double
frame(void)
{
	static double lastdraw = -1e9;
	int i, moving, drew = 0;
	double wake, look, wait = 0;

	if (needrescan) {
		/* the app grid stays on the app in focus, if it's still there */
		char *keep = gridopen && ngridapps ? xstrdup(gridapps[gridsel].e->id) : NULL;
		scanentries();
		for (i = 0; i < nclients; i++)
			matchclient(&clients[i]);
		forgeticons();
		forgetgridicons();
		if (gridopen)
			gridrefilter(keep);
		free(keep);
		needrescan = 0;
		needrebuild = 1;
	}
	if (needconfig) {
		loadconfig();
		needconfig = 0;
		needrebuild = 1;
	}
	if (needrebuild) {
		retryicons();
		rebuild();
		needrebuild = 0;
	}
	moving = tick();
	if (compgone && now() >= compgone) {
		compgone = 0;
		needupdate = 1;
	}
	if (needupdate)
		update();
	look = lookbehind();
	/* one drawing a frame, however many times the pointer moves in it */
	if (needdraw || needshelf || needslots) {
		if (dockmapped)
			wait = lastdraw + framems - now();
		if (wait <= 0) {
			lastdraw = now();
			draw();
			drew = 1;
		}
	}
	if (needring && !needdraw && !needshelf)
		present(1);
	if (wl && needpresent)
		wpresent();
	if (needgrid && gridopen)
		paintgrid();

	wake = -1;
	if (moving || tuckdur)
		wake = drew ? fmax(1, lastdraw + framems - now()) : framems;
	else if (ringing)
		wake = fmax(1, ringframe - (now() - lastring));
	if (wait > 0)
		wake = wake < 0 ? wait : fmin(wake, wait);
	if (hidedeadline) {
		double left = fmax(0, hidedeadline - now());
		wake = wake < 0 ? left : fmin(wake, left);
	}
	if (look >= 0)
		wake = wake < 0 ? look : fmin(wake, look);
	if (compgone) {
		double left = fmax(0, compgone - now());
		wake = wake < 0 ? left : fmin(wake, left);
	}
	return wake;
}

/* The config folder, the app folders, a menu's answer, the versions, and
 * under Wayland the theme. */
static void
readfds(int ino, int confwd, int inoready, int menuready, int vscanready, int settingsready)
{
	char buf[4096];

	if (inoready) {
		ssize_t n;
		struct inotify_event *ie;
		while ((n = read(ino, buf, sizeof buf)) > 0)
			for (char *p = buf; p < buf + n; p += sizeof *ie + ie->len) {
				ie = (struct inotify_event *)p;
				if (ie->wd == confwd)
					needconfig = 1;
				else if (ie->wd == themewd) {
					if (ie->len && !strcmp(ie->name, "theme.name")) {
						loadcolors();
						forgeticons();
						forgetgridicons();
						needdraw = needgrid = 1;
					}
				} else if (ie->wd == wallwd) {
					if (ie->len && endswith(ie->name, ".xrgb"))
						needwall = needdraw = 1;
				} else if (ie->len && endswith(ie->name, ".desktop"))
					needrescan = 1;
			}
	}
	if (menuready)
		readmenu();
	if (vscanready)
		readversions();
	if (settingsready)
		readsettings();
}

static int
wmain(int argc)
{
	const char *home = getenv("HOME");
	char path[PATH_MAX];
	int ino, confwd, i, lockfd, ow[4], oh[4];
	struct pollfd pfd[7];
	double wake;

	if (argc >= 2)
		return sendapps(argc == 3);
	if ((lockfd = dv_runlock("dock")) < 0) {
		fputs("sxn-dock: already running on this display\n", stderr);
		return 1;
	}
	(void)lockfd; /* held while the dock runs */
	if (!dv_wtoplevels(wl, toplevelschanged, NULL)) {
		fputs("sxn-dock: the compositor lists no windows\n", stderr);
		return 1;
	}
	signal(SIGCHLD, SIG_IGN); /* launched apps and menus reap themselves */
	if (dv_woutputs(wl, ow, oh, 4) > 0)
		sw = ow[0], sh = oh[0];
	commonsetup();
	rebuild();
	dv_winput(wl, winput, NULL);
	reqfd = dv_runfifo("dock-request");
	runfd = dv_runwatch();
	wreadstate();
	dsurf = dv_wlayer(wl, DV_WTOP, wanchor(), 1, 1, "sxn-dock", wdockconfigure, NULL);
	dv_wcursor(dsurf, DV_WCURSORHAND);
	wplace();
	dv_wcommit(dsurf);

	ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	confwd = inotify_add_watch(ino, confdir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
	for (i = 0; i < nappdirs; i++)
		inotify_add_watch(ino, appdirs[i], IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE | IN_CREATE);
	/* the theme, as dwl and the bar follow it */
	snprintf(path, sizeof path, "%s/.local/state/scionux", home ? home : "");
	themewd = inotify_add_watch(ino, path, IN_MOVED_TO | IN_CLOSE_WRITE);
	/* and the wallpaper's copies, as dwl does */
	snprintf(path, sizeof path, "%s", dv_walldir());
	makedirs(path);
	wallwd = inotify_add_watch(ino, path, IN_MOVED_TO);

	holdfd = dv_dockfifo();
	readhold();
	for (;;) {
		if (!dsurf && !gridopen) { /* after its output went away */
			dsurf = dv_wlayer(wl, DV_WTOP, wanchor(), 1, 1, "sxn-dock", wdockconfigure, NULL);
			dv_wcursor(dsurf, DV_WCURSORHAND);
			wantw = wanth = 0;
			wplace();
			dv_wcommit(dsurf);
		}
		wake = frame();
		if (wake < 0)
			lasttick = 0;
		pfd[0] = (struct pollfd){ ino, POLLIN, 0 };
		pfd[1] = (struct pollfd){ menu.fd, POLLIN, 0 };
		pfd[2] = (struct pollfd){ vscan.fd, POLLIN, 0 };
		pfd[3] = (struct pollfd){ runfd, POLLIN, 0 };
		pfd[4] = (struct pollfd){ reqfd, POLLIN, 0 };
		pfd[5] = (struct pollfd){ settings.fd, POLLIN, 0 };
		pfd[6] = (struct pollfd){ holdfd, POLLIN, 0 };
		if (dv_wpoll(wl, pfd, 7, wake < 0 ? -1 : (int)ceil(wake)) < 0)
			return 1; /* the compositor is gone */
		/* a pipe's end comes as POLLHUP, which select counts as readable */
		readfds(ino, confwd, pfd[0].revents & POLLIN, menu.fd >= 0 && pfd[1].revents & (POLLIN | POLLHUP | POLLERR),
			vscan.fd >= 0 && pfd[2].revents & (POLLIN | POLLHUP | POLLERR),
			settings.fd >= 0 && pfd[5].revents & (POLLIN | POLLHUP | POLLERR));
		if (holdfd >= 0 && pfd[6].revents & (POLLIN | POLLHUP | POLLERR))
			readhold();
		if (runfd >= 0 && pfd[3].revents & POLLIN && dv_runchanged(runfd, "bar"))
			wreadstate();
		if (reqfd >= 0 && pfd[4].revents & POLLIN)
			wreadrequests();
	}
}

int
main(int argc, char *argv[])
{
	struct timeval tv;
	fd_set fds;
	int xfd, ino, confwd, maxfd, i;
	double wake;
	XEvent ev;

	if (argc > 3 || (argc >= 2 && strcmp(argv[1], "apps")) || (argc == 3 && strcmp(argv[2], "close"))) {
		fprintf(stderr, "usage: sxn-dock [apps [close]]\n");
		return 1;
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fprintf(stderr, "sxn-dock: cannot open the Wayland display\n");
			return 1;
		}
		return wmain(argc);
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "sxn-dock: cannot open display\n");
		return 1;
	}
	if (argc >= 2)
		return sendapps(argc == 3);
	signal(SIGCHLD, SIG_IGN); /* launched apps and menus reap themselves */
	selfargv = argv;
	setup();
	xfd = ConnectionNumber(dpy);

	/* Pins and the visibility change when the files in the config folder do;
	 * the app list when an app folder does. */
	ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	confwd = inotify_add_watch(ino, confdir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
	for (i = 0; i < nappdirs; i++)
		inotify_add_watch(ino, appdirs[i], IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE | IN_CREATE);

	holdfd = dv_dockfifo();
	readhold();
	for (;;) {
		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			handle(&ev);
		}
		wake = frame();
		XFlush(dpy);

		FD_ZERO(&fds);
		FD_SET(xfd, &fds);
		FD_SET(ino, &fds);
		maxfd = xfd > ino ? xfd : ino;
		if (menu.fd >= 0) {
			FD_SET(menu.fd, &fds);
			maxfd = maxfd > menu.fd ? maxfd : menu.fd;
		}
		if (vscan.fd >= 0) {
			FD_SET(vscan.fd, &fds);
			maxfd = maxfd > vscan.fd ? maxfd : vscan.fd;
		}
		if (settings.fd >= 0) {
			FD_SET(settings.fd, &fds);
			maxfd = maxfd > settings.fd ? maxfd : settings.fd;
		}
		if (holdfd >= 0) {
			FD_SET(holdfd, &fds);
			maxfd = maxfd > holdfd ? maxfd : holdfd;
		}
		/* Drawing reads replies, and with them any events that came first:
		 * those wait in Xlib's queue, not on the socket, and select would
		 * sleep past them (a screen resize then landed a change late). */
		if (QLength(dpy))
			wake = 0;
		if (wake < 0) {
			lasttick = 0;
		} else {
			wake = ceil(wake); /* rounded down it would wake early, and again */
			tv.tv_sec = (long)wake / 1000;
			tv.tv_usec = ((long)wake % 1000) * 1000;
		}
		if (select(maxfd + 1, &fds, NULL, NULL, wake < 0 ? NULL : &tv) < 0)
			continue;
		readfds(ino, confwd, FD_ISSET(ino, &fds), menu.fd >= 0 && FD_ISSET(menu.fd, &fds),
			vscan.fd >= 0 && FD_ISSET(vscan.fd, &fds),
			settings.fd >= 0 && FD_ISSET(settings.fd, &fds));
		if (holdfd >= 0 && FD_ISSET(holdfd, &fds))
			readhold();
	}
}
