/* devos-dock: Omarchy's dock for the dwm session.
 *
 * An apps button, then the pinned apps, then whatever else is running, on a
 * see-through shelf that floats just off the bottom edge. It stays out on an
 * empty tag; once the tag has a window it slides away until the pointer
 * reaches the bottom edge, and a fullscreen window hides it altogether.
 * Clicking an app brings its window forward (again: the next one), or opens
 * it; the middle button opens another window; the right button offers to keep
 * it in the dock, take it out, or quit it. Dragging an app along the dock
 * moves it there and keeps it in the dock in that place.
 *
 * The apps button opens the app grid, Omarchy's (shell/plugins/dock/AppGrid.qml):
 * every app on a card in the middle of the screen, to search, open, keep in
 * the dock, or drag down onto it. `devos-dock apps` opens and closes it from
 * outside (dwm's Super + Alt + Space); `devos-dock apps close` only closes it,
 * which the lock asks before it takes the keyboard.
 *
 * It reads the windows from dwm's EWMH properties (dwm's config.h publishes
 * tags as desktops) and asks dwm for a window with _NET_ACTIVE_WINDOW. It
 * draws with cairo on an ARGB window, so picom can blur behind the shelf.
 * Nothing is polled: it sleeps until X, its config folder, the app folders or
 * a menu has something to say, and runs a frame clock only while animating. */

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
#include <cairo-xlib.h>
#include <cairo.h>
#include <librsvg/rsvg.h>
#include <pango/pangocairo.h>

#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define MAXITEMS  128
#define MAXWINS   64
#define MAXDIRS   16

enum { VisAlways, VisAuto, VisHidden };
static const char *visnames[]  = { "always", "first-app", "hidden" };
static const char *vislabels[] = { "Show Dock", "Hide Dock on App", "Hide Dock" };

enum { NetClientList, NetCurrentDesktop, NetActiveWindow, NetWMDesktop, NetWMState,
	NetWMStateFullscreen, NetWMStateSkipTaskbar, NetWMIcon, NetWMWindowType, NetWMWindowTypeDock,
	DevosTheme, WMProtocols, WMDelete, ComptonShadow, DevosDockWindow, DevosDockApps, AtomLast };
static const char *atomnames[AtomLast] = {
	"_NET_CLIENT_LIST", "_NET_CURRENT_DESKTOP", "_NET_ACTIVE_WINDOW", "_NET_WM_DESKTOP",
	"_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_SKIP_TASKBAR", "_NET_WM_ICON", "_NET_WM_WINDOW_TYPE",
	"_NET_WM_WINDOW_TYPE_DOCK", "_DEVOS_THEME", "WM_PROTOCOLS", "WM_DELETE_WINDOW",
	"_COMPTON_SHADOW", "_DEVOS_DOCK_WINDOW", "_DEVOS_DOCK_APPS",
};

typedef struct Entry Entry;
struct Entry {
	char *id, *path, *name, *exec, *icon, *wmclass;
	char *generic, *comment, *keywords;
	char *lname, *lid, *search, *acronym; /* what the app grid's search looks at */
	int usable;   /* an application that isn't hidden and can be run */
	int listed;   /* and one for app menus: the app grid shows it */
	int terminal; /* Terminal=true: it runs in a terminal */
	int clicknew; /* X-Devos-Dock-Click=new: a click always opens another window */
	Entry *next;
};

typedef struct {
	Window win;
	char *class, *instance;
	long desktop;
	int fullscreen;
	int skip;     /* asks to stay off taskbars, like the dashboard: not an app */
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

typedef struct { char *path; int size, min, max, type; } IconDir; /* type: 0 fixed, 1 scalable, 2 threshold */
typedef struct { char *name; char *bases[MAXDIRS]; int nbases; IconDir *dirs; int ndirs; } Theme;

static Display *dpy;
static int screen, sw, sh, depth, composited;
static Window root, dockwin, zonewin;
static Visual *visual;
static Colormap colormap;
static Atom atom[AtomLast];

static Entry *entries;
static char *appdirs[MAXDIRS];
static int nappdirs;
static Theme themes[8];
static int nthemes;
static char owndir[PATH_MAX]; /* the dock's icons/, ahead of the theme */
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

static long curdesk, placeddesk = -1;
static Window active;
static double bg[3] = { 0.10, 0.11, 0.15 }, fg[3] = { 0.88, 0.88, 0.88 }, accent[3] = { 0.2, 0.8, 1.0 };

/* What is on screen */
static int occupied, fullscreen, autohide, revealed, shown;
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
static double hidedeadline, lasttick;
static int needrebuild, needupdate, needdraw, needrescan, needconfig;

static struct { pid_t pid; int fd; int apps; char *key; char buf[512]; size_t len; } menu = { .fd = -1 };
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

static int slot(void) { return iconsize + 2 * iconinset; }
static int nslots(void) { return nitems + FIXED; }
/* The apps in the dock, less one being dragged down from the app grid. */
static int kept(void) { return nitems - (griddrag && finditem(griddrag)); }
/* Slots on show: with an app on its way from the app grid, a gap for it. */
static int dockslots(void) { return griddrag ? FIXED + kept() + (incoming >= 0) : nslots(); }
static int dockw(void) { return dockslots() * slot() + 2 * shelfpast; }
static int dockh(void) { return slot() + edgegap; }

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
		perror("devos-dock");
		exit(1);
	}
	return p;
}

static char *
xstrdup(const char *s)
{
	char *p = strdup(s ? s : "");

	if (!p) {
		perror("devos-dock");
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

/* dwm's colours, which devos-theme renders from the theme: its background
 * and foreground are the theme's, and the selected background its accent. */
static void
loadcolors(void)
{
	char path[PATH_MAX], name[32], value[32];
	const char *home = getenv("HOME");
	FILE *f;

	snprintf(path, sizeof path, "%s/.local/state/devos/theme/dwm-colors", home ? home : "");
	if (!(f = fopen(path, "r")))
		return;
	while (fscanf(f, "%31s %31s", name, value) == 2) {
		if (!strcmp(name, "normbg"))
			parsehex(value, bg);
		else if (!strcmp(name, "normfg"))
			parsehex(value, fg);
		else if (!strcmp(name, "selbg"))
			parsehex(value, accent);
	}
	fclose(f);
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

/* What the app grid's search looks at (Omarchy's AppSearch.js): the name,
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
		else if (!strcmp(k, "X-Devos-Dock-Click"))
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

/* The desktop file a window belongs to: the one naming its class, then the
 * one named after it (whole, or the last part of a reverse-DNS id), then the
 * one running a program of that name. */
static Entry *
matchentry(const char *class, const char *instance)
{
	char base[256], *dot, *sp, *slash;
	Entry *e;

	for (e = entries; e; e = e->next)
		if (e->usable && (same(e->wmclass, class) || same(e->wmclass, instance)))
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

static int
distance(IconDir *d, int want)
{
	switch (d->type) {
	case 1:
		return want < d->min ? d->min - want : want > d->max ? want - d->max : 0;
	case 2:
		return want < d->min ? d->min - want : want > d->max ? want - d->max : 0;
	default:
		return abs(d->size - want);
	}
}

/* Reads a theme's index.theme: its folders, and the themes it inherits from,
 * which are added after it. */
static void
addtheme(const char *name, char **bases, int nbases)
{
	char path[PATH_MAX], line[8192], section[512] = "", inherits[1024] = "", *eq, *k, *v, *tok, *save;
	char **dirnames = NULL;
	int ndirnames = 0, i, j, threshold = 2;
	struct stat st;
	Theme *t;
	FILE *f = NULL;

	for (i = 0; i < nthemes; i++)
		if (!strcmp(themes[i].name, name))
			return;
	if (nthemes == (int)LENGTH(themes))
		return;
	t = &themes[nthemes];
	memset(t, 0, sizeof *t);
	for (i = 0; i < nbases; i++) {
		snprintf(path, sizeof path, "%s/%s", bases[i], name);
		if (stat(path, &st) || !S_ISDIR(st.st_mode))
			continue;
		t->bases[t->nbases++] = xstrdup(path);
		if (!f) {
			snprintf(path, sizeof path, "%s/%s/index.theme", bases[i], name);
			f = fopen(path, "r");
		}
	}
	if (!t->nbases)
		return;
	t->name = xstrdup(name);
	nthemes++;
	if (!f)
		return;

	while (fgets(line, sizeof line, f)) {
		k = trim(line);
		if (*k == '[') {
			snprintf(section, sizeof section, "%.*s", (int)strcspn(k + 1, "]"), k + 1);
			for (i = 0, j = -1; i < ndirnames && j < 0; i++)
				if (!strcmp(dirnames[i], section))
					j = i;
			if (j >= 0) {
				t->dirs = realloc(t->dirs, (t->ndirs + 1) * sizeof *t->dirs);
				memset(&t->dirs[t->ndirs], 0, sizeof *t->dirs);
				t->dirs[t->ndirs].path = xstrdup(section);
				t->dirs[t->ndirs].min = t->dirs[t->ndirs].max = -1;
				t->ndirs++;
				threshold = 2;
			}
			continue;
		}
		if (!(eq = strchr(k, '=')))
			continue;
		*eq = '\0';
		k = trim(k);
		v = trim(eq + 1);
		if (!strcmp(section, "Icon Theme")) {
			if (!strcmp(k, "Directories")) {
				for (tok = strtok_r(v, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
					dirnames = realloc(dirnames, (ndirnames + 1) * sizeof *dirnames);
					dirnames[ndirnames++] = xstrdup(trim(tok));
				}
			} else if (!strcmp(k, "Inherits")) {
				snprintf(inherits, sizeof inherits, "%s", v);
			}
			continue;
		}
		if (!t->ndirs || strcmp(t->dirs[t->ndirs - 1].path, section))
			continue;
		IconDir *d = &t->dirs[t->ndirs - 1];
		if (!strcmp(k, "Size"))
			d->size = atoi(v);
		else if (!strcmp(k, "MinSize"))
			d->min = atoi(v);
		else if (!strcmp(k, "MaxSize"))
			d->max = atoi(v);
		else if (!strcmp(k, "Threshold"))
			threshold = atoi(v);
		else if (!strcmp(k, "Scale") && atoi(v) > 1)
			d->size = -1000; /* for scaled screens; never the closest */
		else if (!strcmp(k, "Type"))
			d->type = !strcmp(v, "Scalable") ? 1 : !strcmp(v, "Threshold") ? 2 : 0;
		if (d->type == 2) {
			d->min = d->size - threshold;
			d->max = d->size + threshold;
		}
	}
	fclose(f);
	for (i = 0; i < t->ndirs; i++) {
		if (t->dirs[i].min < 0)
			t->dirs[i].min = t->dirs[i].size;
		if (t->dirs[i].max < 0)
			t->dirs[i].max = t->dirs[i].size;
	}
	for (i = 0; i < ndirnames; i++)
		free(dirnames[i]);
	free(dirnames);
	for (tok = strtok_r(inherits, ",", &save); tok; tok = strtok_r(NULL, ",", &save))
		addtheme(trim(tok), bases, nbases);
}

/* The icon theme GTK apps use: GTK's own settings, then Xfce's. */
static void
icontheme(char *out, size_t n)
{
	char path[PATH_MAX], line[1024], *p, *q;
	const char *home = getenv("HOME");
	const char *files[] = { ".config/gtk-3.0/settings.ini", ".gtkrc-2.0",
		".config/xfce4/xfconf/xfce-perchannel-xml/xsettings.xml" };
	unsigned int i;
	FILE *f;

	*out = '\0';
	for (i = 0; i < LENGTH(files) && !*out; i++) {
		snprintf(path, sizeof path, "%s/%s", home ? home : "", files[i]);
		if (!(f = fopen(path, "r")))
			continue;
		while (fgets(line, sizeof line, f) && !*out) {
			if ((p = strstr(line, "gtk-icon-theme-name")) && (p = strchr(p, '='))) {
				p = trim(p + 1);
				p += *p == '"';
				p[strcspn(p, "\"\n")] = '\0';
				snprintf(out, n, "%s", p);
			} else if (strstr(line, "\"IconThemeName\"") && (p = strstr(line, "value=\""))) {
				p += 7;
				if ((q = strchr(p, '"')))
					*q = '\0';
				snprintf(out, n, "%s", p);
			}
		}
		fclose(f);
	}
}

static void
setupicons(void)
{
	char *bases[MAXDIRS], path[PATH_MAX], name[256], *dirs, *tok, *save, *p;
	const char *home = getenv("HOME"), *datahome = getenv("XDG_DATA_HOME"), *datadirs = getenv("XDG_DATA_DIRS");
	int n = 0;
	ssize_t n2;

	snprintf(path, sizeof path, "%s/.icons", home ? home : "");
	bases[n++] = xstrdup(path);
	if (datahome && *datahome)
		snprintf(path, sizeof path, "%s/icons", datahome);
	else
		snprintf(path, sizeof path, "%s/.local/share/icons", home ? home : "");
	bases[n++] = xstrdup(path);
	dirs = xstrdup(datadirs && *datadirs ? datadirs : "/usr/local/share:/usr/share");
	for (tok = strtok_r(dirs, ":", &save); tok && n < MAXDIRS; tok = strtok_r(NULL, ":", &save)) {
		snprintf(path, sizeof path, "%s/icons", tok);
		bases[n++] = xstrdup(path);
	}
	free(dirs);

	if ((n2 = readlink("/proc/self/exe", path, sizeof path - 1)) > 0) {
		path[n2] = '\0';
		if ((p = strrchr(path, '/')))
			*p = '\0';
		snprintf(owndir, sizeof owndir, "%s/icons", path);
	}

	icontheme(name, sizeof name);
	if (*name)
		addtheme(name, bases, n);
	addtheme("hicolor", bases, n);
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

/* An icon file drawn into a px-square surface. */
static cairo_surface_t *
loadfile(const char *path, int px)
{
	cairo_surface_t *s, *png;
	cairo_t *cr;
	RsvgHandle *h;
	RsvgRectangle vp = { 0, 0, px, px };
	GError *err = NULL;
	int ok = 0, w, hh;
	double scale;

	s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	cr = cairo_create(s);
	if (endswith(path, ".svg")) {
		if ((h = rsvg_handle_new_from_file(path, &err))) {
			ok = rsvg_handle_render_document(h, cr, &vp, &err);
			g_object_unref(h);
		}
		if (err)
			g_error_free(err);
	} else if (endswith(path, ".png")) {
		png = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(png) == CAIRO_STATUS_SUCCESS) {
			w = cairo_image_surface_get_width(png);
			hh = cairo_image_surface_get_height(png);
			scale = (double)px / (w > hh ? w : hh);
			cairo_translate(cr, (px - w * scale) / 2, (px - hh * scale) / 2);
			cairo_scale(cr, scale, scale);
			cairo_set_source_surface(cr, png, 0, 0);
			cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
			cairo_paint(cr);
			ok = 1;
		}
		cairo_surface_destroy(png);
	}
	cairo_destroy(cr);
	if (!ok) {
		cairo_surface_destroy(s);
		return NULL;
	}
	return s;
}

/* An icon by name, from the icon theme's set closest to the size want,
 * drawn px square. A picture smaller than px only scales up well as an SVG;
 * a small PNG gives way to the theme's larger icon. */
static cairo_surface_t *
lookupicon(const char *name, int want, int px)
{
	static const char *exts[] = { "svg", "png" };
	char path[PATH_MAX], best[PATH_MAX];
	int i, j, b, e, d, bestd, bestsize = 0;
	struct stat st;
	cairo_surface_t *large;

	if (!name || !*name)
		return NULL;
	if (name[0] == '/')
		return loadfile(name, px);
	/* Our own drawing of an app the theme has no silhouette for, by its icon
	 * name: kept here, as the app's own install would undo a desktop file's. */
	if (*owndir) {
		snprintf(path, sizeof path, "%s/%s.svg", owndir, name);
		if (!stat(path, &st))
			return loadfile(path, px);
	}
	for (i = 0; i < nthemes; i++) {
		bestd = INT_MAX;
		for (j = 0; j < themes[i].ndirs; j++) {
			d = distance(&themes[i].dirs[j], want);
			if (d >= bestd)
				continue;
			for (b = 0; b < themes[i].nbases; b++)
				for (e = 0; e < (int)LENGTH(exts); e++) {
					snprintf(path, sizeof path, "%s/%s/%s.%s", themes[i].bases[b],
						themes[i].dirs[j].path, name, exts[e]);
					if (d < bestd && !stat(path, &st)) {
						bestd = d;
						bestsize = themes[i].dirs[j].type == 1 ? px : themes[i].dirs[j].size;
						snprintf(best, sizeof best, "%s", path);
					}
				}
		}
		if (bestd == INT_MAX)
			continue;
		if (want < px && bestsize < px && endswith(best, ".png") && (large = lookupicon(name, px, px)))
			return large;
		return loadfile(best, px);
	}
	for (e = 0; e < (int)LENGTH(exts); e++) {
		snprintf(path, sizeof path, "/usr/share/pixmaps/%s.%s", name, exts[e]);
		if (!stat(path, &st))
			return loadfile(path, px);
	}
	return NULL;
}

/* Whether an icon is all one colour, like Gruvbox's silhouettes, so it can
 * be drawn in the theme's own. */
static int
monochrome(cairo_surface_t *s)
{
	unsigned char *pix = cairo_image_surface_get_data(s);
	int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
	int stride = cairo_image_surface_get_stride(s), x, y, c, n = 0;
	int lo[3] = { 255, 255, 255 }, hi[3] = { 0, 0, 0 };
	uint32_t v;
	unsigned int a, ch;

	cairo_surface_flush(s);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			v = *(uint32_t *)(pix + y * stride + x * 4);
			a = v >> 24;
			if (a < 160)
				continue; /* edges blend into the background */
			n++;
			for (c = 0; c < 3; c++) {
				ch = (v >> (16 - 8 * c) & 0xff) * 255 / a;
				lo[c] = (int)ch < lo[c] ? (int)ch : lo[c];
				hi[c] = (int)ch > hi[c] ? (int)ch : hi[c];
			}
		}
	return n > 0 && hi[0] - lo[0] <= 40 && hi[1] - lo[1] <= 40 && hi[2] - lo[2] <= 40;
}

/* The icon a window carries itself, for apps without a desktop file. */
static cairo_surface_t *
windowicon(Window w, int px)
{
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
	return s;
}

static int
iconpx(void)
{
	return (int)ceil(iconsize * hoverscale);
}

static Icon *
geticon(Item *it)
{
	cairo_surface_t *s = NULL;
	int themed = 0;
	Icon *ic;

	for (ic = icons; ic; ic = ic->next)
		if (!strcmp(ic->key, it->key))
			return ic;
	if (it->entry)
		themed = !!(s = lookupicon(it->entry->icon, iconlookup, iconpx()));
	if (!s && it->nwins)
		s = windowicon(it->wins[0]->win, iconpx());
	if (!s && it->entry)
		themed = !!(s = lookupicon("application-x-executable", iconlookup, iconpx()));
	if (!s)
		return NULL; /* tried again next time: a window may set its icon late */
	ic = ecalloc(1, sizeof *ic);
	ic->key = xstrdup(it->key);
	ic->surface = s;
	ic->mono = tinticons && themed && monochrome(s);
	ic->next = icons;
	icons = ic;
	return ic;
}

static void
forgeticons(void)
{
	Icon *ic, *next;

	for (ic = icons; ic; ic = next) {
		next = ic->next;
		cairo_surface_destroy(ic->surface);
		free(ic->key);
		free(ic);
	}
	icons = NULL;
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
		/* in a devos terminal, its class the terminal's own */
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

/* Omarchy's choice: a window on the tag in front of you first, then the
 * others; clicking again while one of them is focused moves to the next. */
static void
activate(Item *it)
{
	int order[MAXWINS], n = 0, i, pick;
	XEvent ev = { 0 };

	if (!it->nwins || (it->entry && it->entry->clicknew)) {
		launch(it);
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

/* -------------------------------------------------------------------- menus */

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
	if (!it) {
		for (i = 0; i < LENGTH(vislabels); i++)
			len += snprintf(opts + len, sizeof opts - len, "%s%s\n", vislabels[i],
				(int)i == visibility ? " ✓" : "");
		snprintf(prompt, sizeof prompt, "Dock:");
	} else {
		if (it->entry)
			len += snprintf(opts + len, sizeof opts - len, "%s\n",
				it->pinned ? "Remove from Dock" : "Keep in Dock");
		if (it->entry)
			len += snprintf(opts + len, sizeof opts - len, "New Window\n");
		if (it->nwins)
			len += snprintf(opts + len, sizeof opts - len, "Quit\n");
		snprintf(prompt, sizeof prompt, "%s:", it->entry ? it->entry->name : it->key + 3);
	}
	if (!len || pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC))
		return;
	for (i = 0; menucmd[i]; i++)
		argv[i] = menucmd[i];
	argv[i++] = prompt;
	argv[i] = NULL;

	if ((menu.pid = fork()) == 0) {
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
	menu.apps = !it;
	free(menu.key);
	menu.key = it ? xstrdup(it->key) : NULL;
	menu.len = 0;
	needupdate = 1;
}

static void
menuchose(char *choice)
{
	char *mark;
	unsigned int i;
	int j;
	Item *it;

	if ((mark = strstr(choice, " ✓")))
		*mark = '\0';
	if (menu.apps) {
		for (i = 0; i < LENGTH(vislabels); i++)
			if (!strcmp(choice, vislabels[i])) {
				char text[32];
				snprintf(text, sizeof text, "%s\n", visnames[i]);
				writefile("visibility", text);
				visibility = i;
				needupdate = 1;
			}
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
			closewindow(it->wins[j]->win);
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

/* ---------------------------------------------------- placing and drawing */

static void
roundrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* Omarchy's apps button: nine rounded squares in the bar's text colour. */
static void
drawgrid(cairo_t *cr)
{
	double sq = round(iconsize * 0.185), gap = round(iconsize * 0.09);
	double r = fmax(1, round(sq * 0.2)), start = (iconsize - (3 * sq + 2 * gap)) / 2;
	int i, j;

	cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
	for (i = 0; i < 3; i++)
		for (j = 0; j < 3; j++)
			roundrect(cr, start + j * (sq + gap), start + i * (sq + gap), sq, sq, r);
	cairo_fill(cr);
}

/* Mission Control, as on the MacBook's F3 key: two windows side by side
 * over a wide one, outlined in the bar's text colour. */
static void
drawmission(cairo_t *cr)
{
	double lw = fmax(1.5, round(iconsize * 0.075)), gap = round(iconsize * 0.1);
	double w = round(iconsize * 0.74), x = (iconsize - w) / 2;
	double top = round(iconsize * 0.24), bottom = round(iconsize * 0.34);
	double y = (iconsize - (top + gap + bottom)) / 2, half = (w - gap) / 2;
	double r = fmax(1, round(iconsize * 0.05));

	cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
	cairo_set_line_width(cr, lw);
	roundrect(cr, x + lw / 2, y + lw / 2, half - lw, top - lw, r);
	cairo_stroke(cr);
	roundrect(cr, x + half + gap + lw / 2, y + lw / 2, half - lw, top - lw, r);
	cairo_stroke(cr);
	roundrect(cr, x + lw / 2, y + top + gap + lw / 2, w - lw, bottom - lw, r);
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
		return shelfpast + i * slot() + iconinset + (int)round(i >= FIXED ? shifts[i - FIXED] : 0);
	if (!strcmp(items[i - FIXED].key, griddrag))
		return -1;
	for (j = 0; j < i - FIXED; j++)
		d += !!strcmp(items[j].key, griddrag);
	return shelfpast + (FIXED + d + (incoming >= 0 && d >= incoming)) * slot() + iconinset;
}

static void
draw(void)
{
	int w = dockw(), h = dockh(), i, x;
	double s, alpha, t = now();
	cairo_surface_t *img, *win;
	Icon *icon;
	cairo_t *cr;
	Item *it;

	if (!dockmapped)
		return;
	img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cr = cairo_create(img);
	if (!composited) {
		cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
		cairo_paint(cr);
	}
	roundrect(cr, 0, shelfinset, w, slot() - 2 * shelfinset, round(slot() * 0.2));
	cairo_set_source_rgba(cr, bg[0], bg[1], bg[2], composited ? shelfalpha : 1);
	cairo_fill(cr);

	for (int pass = 0; pass < 2; pass++)
	for (i = 0; i < nslots(); i++) {
		/* the dragged app goes over the others, so it is drawn last */
		if ((i >= FIXED && i - FIXED == dragslot && dragkey) != pass)
			continue;
		if ((x = slotx(i)) < 0)
			continue;
		s = hoverscales[i];
		cairo_save(cr);
		/* grows from the bottom of the icon, away from the screen edge */
		cairo_translate(cr, x + iconsize / 2.0, iconinset + iconsize);
		cairo_scale(cr, s, s);
		cairo_translate(cr, -iconsize / 2.0, -iconsize);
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
					cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], alpha);
					cairo_mask_surface(cr, icon->surface, 0, 0);
				} else {
					cairo_set_source_surface(cr, icon->surface, 0, 0);
					cairo_paint_with_alpha(cr, alpha);
				}
			} else {
				roundrect(cr, 2, 2, iconsize - 4, iconsize - 4, iconsize * 0.2);
				cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], 0.35 * alpha);
				cairo_fill(cr);
			}
		}
		cairo_restore(cr);
	}
	cairo_destroy(cr);

	win = cairo_xlib_surface_create(dpy, dockwin, visual, w, h);
	cr = cairo_create(win);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_surface(cr, img, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(win);
	cairo_surface_destroy(win);
	cairo_surface_destroy(img);
	needdraw = 0;
}

static void
raisedock(void)
{
	if (zonemapped)
		XRaiseWindow(dpy, zonewin);
	if (dockmapped)
		XRaiseWindow(dpy, dockwin);
	if (gridopen)
		XRaiseWindow(dpy, gridwin); /* over everything, the dock too */
}

static void
placedock(void)
{
	int w = dockw(), h = dockh(), y = sh - h + (int)round(tuck);

	if (tuck >= h - 0.5) {
		if (dockmapped) {
			XUnmapWindow(dpy, dockwin);
			dockmapped = 0;
		}
		return;
	}
	XMoveResizeWindow(dpy, dockwin, (sw - w) / 2, y, w, h);
	if (!dockmapped) {
		XMapRaised(dpy, dockwin);
		dockmapped = 1;
		needdraw = 1;
	}
}

/* The pointer's way in. Away, it is a strip along the bottom edge, running
 * past both ends of the dock; out, it reaches around the dock by half a slot,
 * so a pointer straying just off the icons does not send it away. */
static void
zonerect(int big, int *x, int *y, int *w, int *h)
{
	int margin = (slot() + edgegap + 1) / 2;

	*w = dockslots() * slot() + 2 * margin;
	*h = big ? edgegap + slot() + margin : (edgegap + 2) * 2;
	*x = (sw - *w) / 2;
	*y = sh - *h;
}

static void
placezone(void)
{
	int x, y, w, h;

	if (!autohide) {
		if (zonemapped) {
			XUnmapWindow(dpy, zonewin);
			zonemapped = 0;
		}
		return;
	}
	zonebig = shown;
	zonerect(zonebig, &x, &y, &w, &h);
	XMoveResizeWindow(dpy, zonewin, x, y, w, h);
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

	if (!XQueryPointer(dpy, root, &r, &c, &rx, &ry, &wx, &wy, &mask))
		return 0;
	zonerect(1, &x, &y, &w, &h);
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

/* Works out whether the dock is out, from the windows on the tag in view. */
static void
update(void)
{
	int i, animate;

	composited = XGetSelectionOwner(dpy, XInternAtom(dpy, "_NET_WM_CM_S0", False)) != None;
	occupied = fullscreen = 0;
	for (i = 0; i < nclients; i++)
		/* only a window on this tag: one on every tag, like the dashboard,
		 * occupies none of them, as in the bar */
		if (!clients[i].skip && clients[i].desktop == curdesk) {
			occupied = 1;
			fullscreen |= clients[i].fullscreen;
		}
	autohide = !fullscreen && (visibility == VisHidden || (visibility == VisAuto && occupied));
	if (!autohide)
		revealed = 0;
	shown = griddrag || (!fullscreen && (!autohide || revealed || menu.pid || dragkey));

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

/* Omarchy's spacing tokens (shell/Commons/Style.qml), in pixels. */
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

/* Omarchy's ranking: the name's start, the id's start, inside the name,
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
 * focus (Omarchy's omarchy-launch-versions): pacman -Qo on the desktop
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
	if (!(s = lookupicon(e->icon, gridicon, gridicon)))
		s = lookupicon("application-x-executable", gridicon, gridicon);
	ic = ecalloc(1, sizeof *ic);
	ic->key = xstrdup(e->id);
	ic->surface = s; /* none is remembered too, so it isn't looked for again */
	ic->mono = tinticons && s && monochrome(s);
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
		cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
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
		roundrect(cr, x + (g.cellw - pw) / 2.0, ny - GXS, pw, ph, 6);
		cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], 0.08);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
	} else {
		cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
	}
	cairo_move_to(cr, x + GGUTTER + GMD, ny);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);

	if (sel && *(ver = versionof(e->id))) {
		l = textlayout(cr, ver, 10, textw, 1);
		pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
		cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], 0.58);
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

	roundrect(cr, menux + 0.5, menuy + 0.5, menuw - 1, menuh - 1, GRADIUS);
	cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], 0.4);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	for (i = 0; i < 2; i++) {
		if (i == menuhover) {
			roundrect(cr, menux + pad, menuy + pad + i * GROWH, menuw - 2 * pad, GROWH, 6);
			cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], 0.08);
			cairo_fill(cr);
		}
		l = textlayout(cr, menulabel(i), 12, 0, 1);
		pango_layout_get_pixel_size(l, NULL, &w);
		cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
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

	img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
	cr = cairo_create(img);

	if (griddrag) {
		/* The grid steps aside so the dock shows, and the app's icon follows
		 * the pointer down to it. */
		if ((e = findentry(griddrag)))
			painticon(cr, e, gdragx - gridicon / 2.0, gdragy - gridicon / 2.0);
		goto show;
	}

	cairo_set_source_rgba(cr, bg[0], bg[1], bg[2], composited ? scrimalpha : 1);
	cairo_paint(cr);

	roundrect(cr, g.cardx + GBORDER / 2.0, g.cardy + GBORDER / 2.0, g.cardw - GBORDER, g.cardh - GBORDER, GRADIUS);
	cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
	cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
	cairo_set_line_width(cr, GBORDER);
	cairo_stroke(cr);

	/* the search, or what to do */
	roundrect(cr, hx, hy, hw, GHEADER, 6);
	cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], 0.06);
	cairo_fill(cr);
	l = textlayout(cr, *gridfilter ? gridfilter : "Search apps…", 16, hw - 20, 1);
	pango_layout_get_pixel_size(l, NULL, &h);
	cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], *gridfilter ? 1 : 0.58);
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
		cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], 0.7);
		cairo_move_to(cr, g.viewx + 10, g.viewy + (g.viewh - h) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
	if (gridmenu)
		paintmenu(cr);

show:
	cairo_destroy(cr);
	win = cairo_xlib_surface_create(dpy, gridwin, visual, sw, sh);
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
	int n = kept(), base = (FIXED + n) * slot() + 2 * shelfpast, left = (sw - base) / 2, to = -1;

	if (y >= sh - dockh() - slot() / 2 && x >= left - slot() && x < left + base + slot()) {
		to = (int)floor((x - left - shelfpast - FIXED * slot()) / slot() + 0.5);
		to = to < 0 ? 0 : to > n ? n : to;
	}
	if (to != incoming) {
		incoming = to;
		needupdate = needdraw = 1;
	}
}

static void
gridkey(XKeyEvent *ke)
{
	char buf[32];
	KeySym ks;
	int n = XLookupString(ke, buf, sizeof buf, &ks, NULL), i;
	unsigned int mods = ke->state & (ControlMask | Mod1Mask | Mod4Mask);
	size_t len = strlen(gridfilter);
	unsigned char c;

	/* The grid holds the keyboard, so dwm never sees its keys while it's
	 * open: Super + Alt + Space, which opened it, closes it, and Super + Space
	 * goes on to the launcher, as it would without the grid. */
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
		if (c < 0x80) {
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
gridpress(XButtonEvent *be)
{
	if (be->button == Button4 || be->button == Button5) {
		scrollby(be->button == Button4 ? -g.cellh / 2 : g.cellh / 2);
		return;
	}
	gridbutton = be->button;
	gpressx = be->x_root;
	gpressy = be->y_root;
	gridpressed = gridmenu ? -1 : cellat(gpressx, gpressy);
	gridpressmenu = menurowat(gpressx, gpressy);
}

static void
gridmotion(XMotionEvent *me)
{
	int c;

	if (griddrag) {
		gdragx = me->x_root;
		gdragy = me->y_root;
		dockincoming(gdragx, gdragy);
		needgrid = 1;
		return;
	}
	/* A press that wanders is a drag in the making, not a click. */
	if (gridpressed >= 0 && gridbutton == Button1 && (me->state & Button1Mask)
		&& hypot(me->x_root - gpressx, me->y_root - gpressy) > 4) {
		griddrag = xstrdup(gridapps[gridpressed].e->id);
		gdragx = me->x_root;
		gdragy = me->y_root;
		incoming = -1;
		dockincoming(gdragx, gdragy);
		needupdate = needgrid = 1; /* the dock comes out to take it */
		return;
	}
	if (gridmenu) {
		if ((c = menurowat(me->x_root, me->y_root)) != menuhover) {
			menuhover = c;
			needgrid = 1;
		}
		return;
	}
	if ((c = cellat(me->x_root, me->y_root)) != gridhover) {
		gridhover = c;
		if (c >= 0) {
			gridsel = c;
			needgrid = 1;
		}
	}
}

static void
gridrelease(XButtonEvent *be)
{
	double x = be->x_root, y = be->y_root;
	int c, row;

	if (be->button != gridbutton)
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
		if (be->button == Button3) {
			gridmenu = xstrdup(gridapps[c].e->id);
			menux = (int)x;
			menuy = (int)y;
			menuhover = -1;
			needgrid = 1;
		} else if (be->button == Button1) {
			gridlaunch(gridapps[c].e);
		}
		return;
	}
	if (!incard(x, y) && !incard(gpressx, gpressy))
		hidegrid();
}

static int
gridgrab(void)
{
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
	XMoveResizeWindow(dpy, gridwin, 0, 0, sw, sh);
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
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XUnmapWindow(dpy, gridwin);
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
		gridkey(&ev->xkey);
		break;
	case ButtonPress:
		gridpress(&ev->xbutton);
		break;
	case ButtonRelease:
		gridrelease(&ev->xbutton);
		break;
	case MotionNotify:
		gridmotion(&ev->xmotion);
		break;
	}
}

/* `devos-dock apps`: asks the running dock to open its app grid, or close it. */
/* Asks the running dock to open or close the app grid, or only to close it
 * (data.l[0] 1), which is what the lock asks before it takes the keyboard. */
static int
sendapps(int close)
{
	XWindowAttributes wa;
	XEvent ev = { 0 };
	unsigned long n;
	Window *w;

	root = DefaultRootWindow(dpy);
	atom[DevosDockWindow] = XInternAtom(dpy, atomnames[DevosDockWindow], False);
	if (!(w = (Window *)getprop(root, atom[DevosDockWindow], XA_WINDOW, &n)) || !n
		|| !XGetWindowAttributes(dpy, w[0], &wa)) {
		fprintf(stderr, "devos-dock: no dock is running\n");
		return 1;
	}
	ev.xclient.type = ClientMessage;
	ev.xclient.window = w[0];
	ev.xclient.message_type = XInternAtom(dpy, atomnames[DevosDockApps], False);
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

	if (x < shelfpast || x >= dockw() - shelfpast || y < 0 || y >= dockh())
		return -1;
	i = (x - shelfpast) / slot();
	return i < nslots() ? i : -1;
}

static void
click(int s, unsigned int button)
{
	Item *it;

	if (s == MissionSlot) {
		if (button == Button1)
			spawn(missioncmd);
		else if (button == Button3)
			openmenu(s);
		return;
	}
	if (s == AppsSlot) {
		if (button == Button1)
			showgrid();
		else if (button == Button3)
			openmenu(s);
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

static void
handle(XEvent *ev)
{
	int i;

	if (ev->xany.window == gridwin && ev->type != PropertyNotify) {
		gridhandle(ev);
		return;
	}
	switch (ev->type) {
	case ClientMessage:
		if (ev->xclient.window == dockwin && ev->xclient.message_type == atom[DevosDockApps]) {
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
		if (ev->xcrossing.window == dockwin)
			sethover(slotat(ev->xcrossing.x, ev->xcrossing.y));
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
		if (drag(ev->xmotion.x, ev->xmotion.y, ev->xmotion.state))
			break;
		sethover(slotat(ev->xmotion.x, ev->xmotion.y));
		break;
	case ButtonPress:
		pressed = slotat(ev->xbutton.x, ev->xbutton.y);
		pressbutton = ev->xbutton.button;
		pressx = ev->xbutton.x;
		pressy = ev->xbutton.y;
		dragged = 0;
		break;
	case ButtonRelease:
		if (dragkey)
			drop();
		else if (!dragged && pressed >= 0 && pressed == slotat(ev->xbutton.x, ev->xbutton.y))
			click(pressed, ev->xbutton.button);
		pressed = -1;
		break;
	case ConfigureNotify:
		if (ev->xconfigure.window == root) {
			sw = ev->xconfigure.width;
			sh = ev->xconfigure.height;
			needupdate = 1;
			if (gridopen) {
				gridlayout();
				scrollby(0);
				XMoveResizeWindow(dpy, gridwin, 0, 0, sw, sh);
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
			} else if (ev->xproperty.atom == atom[DevosTheme]) {
				loadcolors();
				needdraw = needgrid = 1;
			}
			break;
		}
		for (i = 0; i < nclients; i++) {
			if (clients[i].win != ev->xproperty.window)
				continue;
			if (ev->xproperty.atom == atom[NetWMDesktop] || ev->xproperty.atom == atom[NetWMState]) {
				readclient(&clients[i]);
				needupdate = needrebuild = 1; /* skip-taskbar may have changed */
			} else if (ev->xproperty.atom == XA_WM_CLASS) {
				matchclient(&clients[i]);
				needrebuild = 1;
			} else if (ev->xproperty.atom == atom[NetWMIcon] && !clients[i].entry) {
				forgeticons();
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
		target = i == hover || (dragkey && i - FIXED == dragslot) ? hoverscale : 1;
		if (hoverscales[i] != target) {
			hoverscales[i] += (target - hoverscales[i]) * k;
			if (fabs(hoverscales[i] - target) < 0.002)
				hoverscales[i] = target;
			needdraw = moving = 1;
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
	if (gridopen && !gridgrabbed) {
		if (!gridgrab() && t > grabuntil)
			hidegrid(); /* someone else has the keyboard: no grid without it */
		moving = 1;
	}
	if (hidedeadline && t >= hidedeadline) {
		hidedeadline = 0;
		if (revealed && !menu.pid && !dragkey && !pointerinzone()) {
			revealed = 0;
			needupdate = 1;
		}
	}
	return moving;
}

/* --------------------------------------------------------------------- main */

static void
setup(void)
{
	XSetWindowAttributes wa = { 0 };
	XVisualInfo vi;
	XClassHint ch = { "devos-dock", "devos-dock" };
	long noshadow = 0;
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME");
	int i;

	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	for (i = 0; i < AtomLast; i++)
		atom[i] = XInternAtom(dpy, atomnames[i], False);
	XSetErrorHandler(xerror);
	fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC);

	if (XMatchVisualInfo(dpy, screen, 32, TrueColor, &vi)) {
		visual = vi.visual;
		depth = 32;
		colormap = XCreateColormap(dpy, root, visual, AllocNone);
	} else {
		visual = DefaultVisual(dpy, screen);
		depth = DefaultDepth(dpy, screen);
		colormap = DefaultColormap(dpy, screen);
	}
	wa.override_redirect = True;
	wa.background_pixel = 0;
	wa.border_pixel = 0;
	wa.colormap = colormap;
	wa.cursor = XCreateFontCursor(dpy, XC_hand2);
	wa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask
		| EnterWindowMask | LeaveWindowMask;
	dockwin = XCreateWindow(dpy, root, 0, sh, 1, 1, 0, depth, InputOutput, visual,
		CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap | CWCursor | CWEventMask, &wa);
	XSetClassHint(dpy, dockwin, &ch);
	XStoreName(dpy, dockwin, "devos-dock");
	XChangeProperty(dpy, dockwin, atom[NetWMWindowType], XA_ATOM, 32, PropModeReplace,
		(unsigned char *)&atom[NetWMWindowTypeDock], 1);
	XChangeProperty(dpy, dockwin, atom[ComptonShadow], XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&noshadow, 1);

	/* The app grid: the whole screen, over everything while it's open. */
	wa.cursor = XCreateFontCursor(dpy, XC_left_ptr);
	wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
	gridwin = XCreateWindow(dpy, root, 0, 0, sw, sh, 0, depth, InputOutput, visual,
		CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap | CWCursor | CWEventMask, &wa);
	XSetClassHint(dpy, gridwin, &(XClassHint){ "devos-apps", "devos-dock" });
	XStoreName(dpy, gridwin, "devos-apps");
	XChangeProperty(dpy, gridwin, atom[ComptonShadow], XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&noshadow, 1);
	/* where `devos-dock apps` finds the dock */
	XChangeProperty(dpy, root, atom[DevosDockWindow], XA_WINDOW, 32, PropModeReplace,
		(unsigned char *)&dockwin, 1);

	wa.event_mask = EnterWindowMask | LeaveWindowMask;
	zonewin = XCreateWindow(dpy, root, 0, sh, 1, 1, 0, 0, InputOnly, CopyFromParent,
		CWOverrideRedirect | CWEventMask, &wa);
	XSetClassHint(dpy, zonewin, &ch);

	XSelectInput(dpy, root, PropertyChangeMask | StructureNotifyMask);

	if (cfg && *cfg)
		snprintf(confdir, sizeof confdir, "%s/devos/dock", cfg);
	else
		snprintf(confdir, sizeof confdir, "%s/.config/devos/dock", home ? home : "");
	for (char *p = confdir + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(confdir, 0755);
			*p = '/';
		}
	mkdir(confdir, 0755);

	for (i = 0; i <= MAXITEMS; i++)
		hoverscales[i] = 1;
	tuck = tuckto = dockh();
	loadcolors();
	setupappdirs();
	setupicons();
	scanentries();
	loadconfig();
	/* The defaults go out to the file, so the app grid can keep an app in
	 * the dock or take one out by editing it. */
	if (nopinsfile)
		savepins();
	curdesk = getcardinal(root, atom[NetCurrentDesktop], 0);
	updateclients();
	rebuild();
}

int
main(int argc, char *argv[])
{
	struct timeval tv;
	fd_set fds;
	char buf[4096];
	int xfd, ino, confwd, maxfd, i, moving = 0;
	double wake;
	XEvent ev;

	if (argc > 3 || (argc >= 2 && strcmp(argv[1], "apps")) || (argc == 3 && strcmp(argv[2], "close"))) {
		fprintf(stderr, "usage: devos-dock [apps [close]]\n");
		return 1;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "devos-dock: cannot open display\n");
		return 1;
	}
	if (argc >= 2)
		return sendapps(argc == 3);
	signal(SIGCHLD, SIG_IGN); /* launched apps and menus reap themselves */
	setup();
	xfd = ConnectionNumber(dpy);

	/* Pins and the visibility change when the files in the config folder do;
	 * the app list when an app folder does. */
	ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	confwd = inotify_add_watch(ino, confdir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
	for (i = 0; i < nappdirs; i++)
		inotify_add_watch(ino, appdirs[i], IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE | IN_CREATE);

	for (;;) {
		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			handle(&ev);
		}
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
			rebuild();
			needrebuild = 0;
		}
		moving = tick();
		if (needupdate)
			update();
		if (needdraw)
			draw();
		if (needgrid && gridopen)
			paintgrid();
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
		wake = -1;
		if (moving || tuckdur)
			wake = 16;
		if (hidedeadline) {
			double left = fmax(0, hidedeadline - now());
			wake = wake < 0 ? left : fmin(wake, left);
		}
		if (wake < 0) {
			lasttick = 0;
		} else {
			tv.tv_sec = (long)wake / 1000;
			tv.tv_usec = ((long)wake % 1000) * 1000;
		}
		if (select(maxfd + 1, &fds, NULL, NULL, wake < 0 ? NULL : &tv) < 0)
			continue;
		if (FD_ISSET(ino, &fds)) {
			ssize_t n;
			struct inotify_event *ie;
			while ((n = read(ino, buf, sizeof buf)) > 0)
				for (char *p = buf; p < buf + n; p += sizeof *ie + ie->len) {
					ie = (struct inotify_event *)p;
					if (ie->wd == confwd)
						needconfig = 1;
					else if (ie->len && endswith(ie->name, ".desktop"))
						needrescan = 1;
				}
		}
		if (menu.fd >= 0 && FD_ISSET(menu.fd, &fds))
			readmenu();
		if (vscan.fd >= 0 && FD_ISSET(vscan.fd, &fds))
			readversions();
	}
}
