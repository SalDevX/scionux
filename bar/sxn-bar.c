/* sxn-bar: the top bar, for the dwm and dwl sessions.
 *
 * Left: the menu button, then the workspaces (dwm's tags): 1 to 5 always,
 * more once they have windows. The one in view shows the layout's glyph;
 * empty ones are dimmed, urgent ones take the accent colour. Clicking one
 * goes there, clicking the one in view changes the layout, and scrolling
 * steps through them. Middle: the toggles that are on (nightlight, silenced
 * notifications, staying awake), then the clock; its right button shows the
 * date, and after it the plugins that asked for the middle. Right: the tray,
 * behind a chevron until the pointer comes to it, then Bluetooth, audio,
 * network, display and battery.
 *
 * dwm's config.h hides dwm's own bar, keeps its space free, and publishes the
 * tags and layout on root window properties; this asks dwm to change them
 * with client messages. The modules come from sxn-bar-status, one
 * "<module>\t<glyph>\t<label>[\turgent]" a line, as things change (urgent
 * draws the glyph in the urgent colour);
 * clicking them runs
 * sxn-bar-action <module> <button>. Nothing is polled: it sleeps until X,
 * sxn-bar-status or the next minute has something to say.
 *
 * Under dwl (WAYLAND_DISPLAY set) it is a layer surface across the top,
 * keeping its height free as dwm's gap. dwl's state comes from the runtime
 * folder's "bar" (sxn-dwl-startup writes it from dwl's status lines: the
 * five numbers of _SXN_BAR_STATE, then the layout's symbol), requests go
 * to dwl as lines in the folder's "request" FIFO (wm/dwl/config.h), and the
 * theme is reread when ~/.local/state/scionux/theme.name changes. Its tray
 * is a StatusNotifierItem host (sni.c), drawn in the same drawer; it runs
 * on GLib's main loop for D-Bus. What's playing is the folder's "media",
 * which sxn-media's daemon writes there. A fullscreen window covers the
 * bar rather than hiding it, so the windows don't move. */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cairo-xlib.h>
#include <cairo.h>
#include <glib-unix.h>
#include <pango/pangocairo.h>

#include "scionux.h"
#include "mark.h"
#include "config.h"
#include "sni.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define MAXTAGS    32
#define MAXTRAY    32
#define MAXREGIONS 64
#define MAXPLUGINS 8

enum { NetCurrentDesktop, NetNumberOfDesktops, NetActiveWindow, NetWMWindowType,
	NetWMWindowTypeDock, SxnBarState, SxnLayout, SxnCycleLayout, SxnTheme,
	ComptonShadow, Utf8String, TraySelection, TrayOpcode, TrayOrientation, TrayVisual,
	Manager, XembedInfo, Xembed, SxnWorkspaces, SxnMedia, SxnTextSize, AtomLast };
static const char *atomnames[AtomLast] = {
	"_NET_CURRENT_DESKTOP", "_NET_NUMBER_OF_DESKTOPS", "_NET_ACTIVE_WINDOW",
	"_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DOCK", "_SXN_BAR_STATE", "_SXN_LAYOUT",
	"_SXN_CYCLE_LAYOUT", "_SXN_THEME", "_COMPTON_SHADOW", "UTF8_STRING",
	"_NET_SYSTEM_TRAY_S0", "_NET_SYSTEM_TRAY_OPCODE", "_NET_SYSTEM_TRAY_ORIENTATION",
	"_NET_SYSTEM_TRAY_VISUAL", "MANAGER", "_XEMBED_INFO", "_XEMBED", "_SXN_WORKSPACES",
	"_SXN_MEDIA", "_SXN_TEXTSIZE",
};

/* _SXN_BAR_STATE, as dwm's config.h writes it */
enum { BarOn, BarOccupied, BarUrgent, BarView, BarFullscreen, BarLast };
enum { RegMenu, RegTag, RegModule, RegClock, RegTray, RegMedia, RegTrayItem };

typedef struct { const char *name; char glyph[64]; char label[128]; int urgent; } Module;
typedef struct { int x0, x1, kind, arg; } Hit;
typedef struct { Window icon, wrap; int mapped; } TrayIcon;

static Display *dpy;
static int screen, sw;
static Window root, barwin, trayowner;
static DvVisual vis;
static Atom atom[AtomLast];
static cairo_surface_t *surface;
static PangoFontDescription *textfont, *glyphfont;

static DvTheme theme;
static long state[BarLast] = { 1, 0, 0, 1, 0 };
static int ntags = 9, mapped = -1, nshown = 5;
static char layout[16];
static int altclock;
static char clocktext[128];

static Module modules[LENGTH(centermodules) + LENGTH(rightmodules) + MAXPLUGINS];
static int nmodules;
/* The user's own modules, ~/.config/scionux/bar/plugins/<name>/, shown left of
 * the right-hand ones, or right of the clock when the folder holds a file
 * called center; sxn-bar-status runs each one's status, and
 * sxn-bar-action its click. SIGUSR1 (sxn-dwm-bar reload) reads them again. */
static char pluginnames[MAXPLUGINS][64];
static int plugincenter[MAXPLUGINS];
static int nplugins;
static volatile sig_atomic_t reloadwanted;
static Hit regions[MAXREGIONS];
static int nregions;

static TrayIcon tray[MAXTRAY];
static int ntray, trayopen;
static double trayclose;   /* when the drawer closes, once the pointer has left it */
static int trayx0, trayx1; /* the drawer's span: the chevron, or the icons */

/* what's playing: the active player's glyph and label, and where the label
 * was drawn, for its scroll */
static int mediaon, mediaplaying;
static char medialabel[600];
static int mediaclipx, mediaclipw, medialabelpx;
static double scrollstart;   /* when the scroll's pass began; 0 while still */
static cairo_surface_t *labelpic; /* the label drawn once, which a frame copies */
static int scrollat;         /* the label's offset last drawn */

/* Wayland: the bar's layer surface, the picture it's drawn into (surface,
 * copied to a buffer to show), and the descriptors followed */
static DvWl *wl;
static DvWsurface *wsurf;
static int wpending;          /* a frame waiting for a free buffer */
static double wremake;        /* when to ask for a surface again, its output gone */
static int runfd = -1, themefd = -1;
static guint widle, wtimer, wstatuswatch;
static int wstatusfd = -1;

static pid_t statuspid;
static int statusfd = -1;
static char statusbuf[4096];
static size_t statuslen;
static double statusrestart;
static int needdraw;

static double
now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int
xerror(Display *d, XErrorEvent *e)
{
	(void)d;
	(void)e;
	return 0; /* tray icons go away under us */
}

/* sxn-bar-status and its monitors go with the bar. */
static void
quit(int sig)
{
	if (statuspid > 0)
		kill(-statuspid, SIGTERM);
	_exit(sig ? 0 : 1);
}

static int
xioerror(Display *d)
{
	(void)d;
	quit(0); /* the X server has gone */
	return 0;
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
	if (XGetWindowProperty(dpy, w, a, 0L, 1024L, False, type, &real, &format,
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

/* dwl's state, from the runtime folder's "bar". */
static void
wreadstate(void)
{
	char buf[256], *nl;
	long v[BarLast];
	int i;

	if (dv_runread("bar", buf, sizeof buf) < 0)
		return;
	if (sscanf(buf, "%ld %ld %ld %ld %ld", &v[0], &v[1], &v[2], &v[3], &v[4]) == BarLast)
		for (i = 0; i < BarLast; i++)
			state[i] = v[i];
	if ((nl = strchr(buf, '\n')))
		snprintf(layout, sizeof layout, "%.*s", (int)strcspn(nl + 1, "\n"), nl + 1);
	needdraw = 1;
}

static void
readstate(void)
{
	unsigned long n, i;
	long *v;
	char *s;

	if (wl) {
		wreadstate();
		return;
	}
	if ((v = (long *)getprop(root, atom[SxnBarState], XA_CARDINAL, &n))) {
		for (i = 0; i < n && i < BarLast; i++)
			state[i] = v[i];
		XFree(v);
	}
	if ((v = (long *)getprop(root, atom[NetNumberOfDesktops], XA_CARDINAL, &n))) {
		if (n && v[0] > 0 && v[0] <= MAXTAGS)
			ntags = v[0];
		XFree(v);
	}
	/* How many workspaces there are: Mission Control's "+" adds them and its
	 * ✕ takes them away (_SXN_WORKSPACES on the root); mintags without. */
	nshown = mintags;
	if ((v = (long *)getprop(root, atom[SxnWorkspaces], XA_CARDINAL, &n))) {
		if (n && v[0] >= mintags)
			nshown = MIN(v[0], MAXTAGS);
		XFree(v);
	}
	if ((s = (char *)getprop(root, atom[SxnLayout], atom[Utf8String], &n))) {
		snprintf(layout, sizeof layout, "%.*s", (int)n, s);
		XFree(s);
	}
	needdraw = 1;
}

static void
sendroot(Atom type, long data)
{
	XEvent ev = { 0 };

	ev.xclient.type = ClientMessage;
	ev.xclient.window = root;
	ev.xclient.message_type = type;
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = data;
	ev.xclient.data.l[1] = CurrentTime;
	XSendEvent(dpy, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
}

/* Asks the window manager: dwm with a client message to the root, dwl with
 * a line in its request FIFO ("view <tag>", "layout <+1|-1>"). */
static void
askwm(const char *what, Atom type, long data)
{
	char path[PATH_MAX], line[64];
	const char *dir;
	int fd, n;

	if (!wl) {
		sendroot(type, data);
		return;
	}
	if (!(dir = dv_rundir()))
		return;
	snprintf(path, sizeof path, "%s/request", dir);
	n = snprintf(line, sizeof line, "%s %ld\n", what, data);
	/* Non-blocking: with no dwl reading, the open fails rather than waits. */
	if ((fd = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
		return;
	if (write(fd, line, n) < 0)
		perror("sxn-bar: request");
	close(fd);
}

/* The active player, from the root's _SXN_MEDIA (the runtime folder's
 * media under Wayland): shown once it has a
 * title or an artist; the label is the title, with the artist after it. */
static void
readmedia(void)
{
	DvMedia m;
	DvPlayer *p;
	char label[sizeof medialabel] = "";
	int on, playing;

	if (wl)
		dv_runmedia(&m);
	else
		dv_xmedia(dpy, root, &m);
	p = m.active >= 0 ? &m.p[m.active] : NULL;
	on = p && (*p->title || *p->artist);
	playing = on && p->flags & DV_MPLAYING;
	if (on && *p->title)
		snprintf(label, sizeof label, "%s%s%s", p->title, *p->artist ? "  \u00b7  " : "", p->artist);
	if (on != mediaon || playing != mediaplaying || strcmp(label, medialabel)) {
		if (strcmp(label, medialabel) || playing != mediaplaying)
			scrollstart = 0; /* stopped, it reads from its start again */
		mediaon = on;
		mediaplaying = playing;
		snprintf(medialabel, sizeof medialabel, "%s", label);
		needdraw = 1;
	}
}

/* --------------------------------------------------------------- the theme */

/* The theme's colours: the background, the foreground, and the accent dwm
 * marks the focused window with. */
static void
loadcolors(void)
{
	dv_themeload(&theme);
	needdraw = 1;
}

static unsigned long
bgpixel(void)
{
	return (unsigned long)(theme.bg[0] * 255) << 16 | (unsigned long)(theme.bg[1] * 255) << 8
		| (unsigned long)(theme.bg[2] * 255);
}

/* ---------------------------------------------------------------- modules */

static Module *
findmodule(const char *name)
{
	int i;

	for (i = 0; i < nmodules; i++)
		if (!strcmp(modules[i].name, name))
			return &modules[i];
	return NULL;
}

static void
statusline(char *line)
{
	char *glyph, *label, *flags = NULL;
	Module *m;

	if (!(glyph = strchr(line, '\t')))
		return;
	*glyph++ = '\0';
	if ((label = strchr(glyph, '\t')))
		*label++ = '\0';
	if (label && (flags = strchr(label, '\t')))
		*flags++ = '\0';
	if (!(m = findmodule(line)))
		return;
	snprintf(m->glyph, sizeof m->glyph, "%s", glyph);
	snprintf(m->label, sizeof m->label, "%s", label ? label : "");
	m->urgent = flags && !strcmp(flags, "urgent");
	needdraw = 1;
}

static int
cmpname(const void *a, const void *b)
{
	return strcmp(a, b);
}

/* The plugins: each folder with an executable status, by name, at most
 * MAXPLUGINS; a name the bar already uses, or one with odd characters, is
 * left out. */
static void
loadplugins(void)
{
	char dir[PATH_MAX], path[PATH_MAX + 80];
	const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	struct dirent *e;
	DIR *d;
	unsigned int i;
	int ok;

	nmodules = LENGTH(centermodules) + LENGTH(rightmodules);
	nplugins = 0;
	if (config && *config)
		snprintf(dir, sizeof dir, "%s/scionux/bar/plugins", config);
	else
		snprintf(dir, sizeof dir, "%s/.config/scionux/bar/plugins", home ? home : "");
	if (!(d = opendir(dir)))
		return;
	while ((e = readdir(d)) && nplugins < MAXPLUGINS) {
		ok = e->d_name[0] != '.' && strlen(e->d_name) < sizeof pluginnames[0];
		for (i = 0; ok && e->d_name[i]; i++)
			ok = isalnum((unsigned char)e->d_name[i]) || strchr("._-", e->d_name[i]);
		for (i = 0; ok && i < LENGTH(centermodules); i++)
			ok = strcmp(e->d_name, centermodules[i]) != 0;
		for (i = 0; ok && i < LENGTH(rightmodules); i++)
			ok = strcmp(e->d_name, rightmodules[i]) != 0;
		ok = ok && strcmp(e->d_name, "menu") && strcmp(e->d_name, "clock");
		snprintf(path, sizeof path, "%s/%s/status", dir, e->d_name);
		if (ok && access(path, X_OK) == 0)
			snprintf(pluginnames[nplugins++], sizeof pluginnames[0], "%s", e->d_name);
	}
	closedir(d);
	qsort(pluginnames, nplugins, sizeof pluginnames[0], cmpname);
	for (i = 0; i < (unsigned int)nplugins; i++) {
		snprintf(path, sizeof path, "%s/%s/center", dir, pluginnames[i]);
		plugincenter[i] = access(path, F_OK) == 0;
		memset(&modules[nmodules], 0, sizeof modules[0]);
		modules[nmodules++].name = pluginnames[i];
	}
}

static void
wantreload(int sig)
{
	(void)sig;
	reloadwanted = 1;
}

/* sxn-bar-status runs in a process group of its own, so its monitors all
 * go with it when the bar does. */
static void
startstatus(void)
{
	int fds[2];

	statusrestart = 0;
	if (pipe2(fds, O_CLOEXEC) < 0)
		return;
	if ((statuspid = fork()) == 0) {
		setpgid(0, 0);
		dup2(fds[1], STDOUT_FILENO);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		execlp(statuscmd, statuscmd, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	if (statuspid < 0) {
		statuspid = 0;
		close(fds[0]);
		statusrestart = now() + 3000;
		return;
	}
	setpgid(statuspid, statuspid);
	statusfd = fds[0];
	statuslen = 0;
}

static void
readstatus(void)
{
	ssize_t n = read(statusfd, statusbuf + statuslen, sizeof statusbuf - 1 - statuslen);
	char *line, *nl;

	if (n <= 0) {
		if (n < 0 && (errno == EINTR || errno == EAGAIN))
			return;
		/* It has stopped: start it again in a while. */
		close(statusfd);
		statusfd = -1;
		kill(-statuspid, SIGTERM);
		statuspid = 0;
		statusrestart = now() + 3000;
		return;
	}
	statuslen += n;
	statusbuf[statuslen] = '\0';
	line = statusbuf;
	while ((nl = strchr(line, '\n'))) {
		*nl = '\0';
		statusline(line);
		line = nl + 1;
	}
	statuslen -= line - statusbuf;
	memmove(statusbuf, line, statuslen);
	if (statuslen == sizeof statusbuf - 1)
		statuslen = 0; /* a line too long to be one of ours */
}

/* Runs sxn-bar-action; SXN_BAR_X says where along the bar the button
 * is, so a panel can open under it. */
static void
action(const char *module, unsigned int button, int x)
{
	char b[8], at[16];

	snprintf(b, sizeof b, "%u", button);
	snprintf(at, sizeof at, "%d", x);
	if (fork() == 0) {
		setsid();
		setenv("SXN_BAR_X", at, 1);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		execlp(actioncmd, actioncmd, module, b, (char *)NULL);
		_exit(127);
	}
}

/* ------------------------------------------------------------------- tray */

static TrayIcon *
findicon(Window w)
{
	int i;

	for (i = 0; i < ntray; i++)
		if (tray[i].icon == w)
			return &tray[i];
	return NULL;
}

static void
removeicon(TrayIcon *t)
{
	XDestroyWindow(dpy, t->wrap);
	*t = tray[--ntray];
	needdraw = 1;
}

/* Shows or hides an icon as its _XEMBED_INFO asks. */
static void
xembedinfo(TrayIcon *t)
{
	unsigned long n;
	long *v = (long *)getprop(t->icon, atom[XembedInfo], atom[XembedInfo], &n);
	int map = 1;

	if (v) {
		if (n >= 2)
			map = v[1] & 1; /* XEMBED_MAPPED */
		XFree(v);
	}
	if (map)
		XMapRaised(dpy, t->icon);
	else
		XUnmapWindow(dpy, t->icon);
}

/* An icon goes in a window of its own depth, painted clear or the bar's
 * colour, since one drawn on its parent's background can't be put straight
 * into the bar's ARGB window. */
static void
dock(Window w)
{
	XWindowAttributes a;
	XSetWindowAttributes wa = { 0 };
	XEvent ev = { 0 };
	TrayIcon *t;

	if (ntray >= MAXTRAY || findicon(w) || !XGetWindowAttributes(dpy, w, &a))
		return;
	t = &tray[ntray++];
	t->icon = w;
	t->mapped = a.map_state != IsUnmapped;
	if (a.visual == vis.visual)
		wa.colormap = vis.cmap;
	else if (a.depth == DefaultDepth(dpy, screen))
		wa.colormap = DefaultColormap(dpy, screen);
	else
		wa.colormap = XCreateColormap(dpy, root, a.visual, AllocNone);
	wa.background_pixel = a.depth == 32 ? 0 : bgpixel();
	t->wrap = XCreateWindow(dpy, barwin, 0, 0, trayicon, trayicon, 0, a.depth, InputOutput,
		a.visual, CWBackPixel | CWBorderPixel | CWColormap, &wa);
	XSelectInput(dpy, w, StructureNotifyMask | PropertyChangeMask);
	XAddToSaveSet(dpy, w); /* so the icon outlives the bar */
	XReparentWindow(dpy, w, t->wrap, 0, 0);
	XMoveResizeWindow(dpy, w, 0, 0, trayicon, trayicon);

	ev.xclient.type = ClientMessage;
	ev.xclient.window = w;
	ev.xclient.message_type = atom[Xembed];
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = CurrentTime;
	ev.xclient.data.l[1] = 0; /* XEMBED_EMBEDDED_NOTIFY */
	ev.xclient.data.l[3] = t->wrap;
	XSendEvent(dpy, w, False, NoEventMask, &ev);
	xembedinfo(t);
	needdraw = 1;
}

/* The tray, unless something else (Xfce's panel, say) already is one. */
static void
setuptray(void)
{
	char name[32];
	XEvent ev = { 0 };
	long orientation = 0;
	long vid = XVisualIDFromVisual(vis.visual);

	snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", screen);
	atom[TraySelection] = XInternAtom(dpy, name, False);
	if (XGetSelectionOwner(dpy, atom[TraySelection]) != None) {
		fprintf(stderr, "sxn-bar: another tray is running\n");
		return;
	}
	trayowner = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
	XChangeProperty(dpy, trayowner, atom[TrayOrientation], XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&orientation, 1);
	if (vis.depth == 32)
		XChangeProperty(dpy, trayowner, atom[TrayVisual], XA_VISUALID, 32, PropModeReplace,
			(unsigned char *)&vid, 1);
	XSetSelectionOwner(dpy, atom[TraySelection], trayowner, CurrentTime);
	if (XGetSelectionOwner(dpy, atom[TraySelection]) != trayowner) {
		XDestroyWindow(dpy, trayowner);
		trayowner = None;
		return;
	}
	ev.xclient.type = ClientMessage;
	ev.xclient.window = root;
	ev.xclient.message_type = atom[Manager];
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = CurrentTime;
	ev.xclient.data.l[1] = atom[TraySelection];
	ev.xclient.data.l[2] = trayowner;
	XSendEvent(dpy, root, False, StructureNotifyMask, &ev);
}

static int
trayshown(void)
{
	int i, n = 0;

	if (wl)
		return sni_count();
	for (i = 0; i < ntray; i++)
		n += tray[i].mapped;
	return n;
}

static void
settrayopen(int open)
{
	if (open)
		trayclose = 0;
	if (trayopen != open) {
		trayopen = open;
		needdraw = 1;
	}
}

/* --------------------------------------------------------------- drawing */

static PangoLayout *
textlayout(cairo_t *cr, const char *s, PangoFontDescription *f, int *w, int *h)
{
	PangoLayout *l = pango_cairo_create_layout(cr);

	pango_layout_set_font_description(l, f);
	pango_layout_set_text(l, s, -1);
	pango_layout_get_pixel_size(l, w, h);
	return l;
}

static int
measure(cairo_t *cr, const char *s, PangoFontDescription *f)
{
	int w, h;

	g_object_unref(textlayout(cr, s, f, &w, &h));
	return w;
}

/* Text centred in [x, x + w), or from x when w is 0. */
static void
text(cairo_t *cr, double x, int w, const char *s, PangoFontDescription *f,
	const double rgb[3], double alpha)
{
	int tw, th;
	PangoLayout *l = textlayout(cr, s, f, &tw, &th);

	cairo_set_source_rgba(cr, rgb[0], rgb[1], rgb[2], alpha);
	cairo_move_to(cr, w ? x + (w - tw) / 2.0 : x, (barheight - th) / 2.0);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

static void
addregion(int x0, int x1, int kind, int arg)
{
	if (nregions < MAXREGIONS)
		regions[nregions++] = (Hit){ x0, x1, kind, arg };
}

static int
tagshown(int i)
{
	return i < nshown || (state[BarOccupied] | state[BarView] | state[BarUrgent]) & 1L << i;
}

static const char *
layoutglyph(void)
{
	unsigned int i;

	for (i = 0; i < LENGTH(layoutglyphs); i++)
		if (!strcmp(layout, layoutglyphs[i].symbol))
			return layoutglyphs[i].glyph;
	return NULL;
}

static void
updateclock(void)
{
	time_t t = time(NULL);
	struct tm tm;

	localtime_r(&t, &tm);
	strftime(clocktext, sizeof clocktext, altclock ? clockaltformat : clockformat, &tm);
}

/* The label's scroll: from the clip's right edge out past its left, a pass
 * taking medialabelms a pixel (a steady scroll), only while
 * it plays and the bar shows. */
static int
scrolls(void)
{
	return mediaon && mediaplaying && mapped > 0 && medialabelpx > mediaclipw;
}

static double
passms(void)
{
	return MAX(6000, medialabelpx * medialabelms);
}

static int
scrolloffset(void)
{
	double t;

	if (!scrollstart)
		return 0;
	t = fmod(now() - scrollstart, passms()) / passms();
	return (int)floor(mediaclipw - t * (mediaclipw + medialabelpx));
}

/* The label alone, at offset in its clip: a scroll's frame repaints only
 * this, copying the label from a picture made at the full draw. */
static void
drawlabel(cairo_t *cr, int offset)
{
	cairo_t *lc;

	if (!labelpic) {
		labelpic = wl ? dv_scaledimage(CAIRO_FORMAT_ARGB32, medialabelpx + 2, barheight, dv_wscale(wsurf))
		              : cairo_surface_create_similar_image(surface, CAIRO_FORMAT_ARGB32, medialabelpx + 2, barheight);
		lc = cairo_create(labelpic);
		text(lc, 0, 0, medialabel, textfont, theme.fg, 1);
		cairo_destroy(lc);
	}
	cairo_save(cr);
	cairo_rectangle(cr, mediaclipx, 0, mediaclipw, barheight);
	cairo_clip(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, theme.bg[0], theme.bg[1], theme.bg[2], bgalpha);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	cairo_set_source_surface(cr, labelpic, mediaclipx + offset, 0);
	cairo_paint(cr);
	cairo_restore(cr);
	scrollat = offset;
}

/* Wayland: the picture drawn, copied into a free buffer and shown. */
static void
wshow(void)
{
	cairo_surface_t *buf;
	cairo_t *cr;

	if (!wsurf || !(buf = dv_wbuffer(wsurf))) {
		wpending = 1; /* shown once the compositor lets a buffer go */
		return;
	}
	cr = cairo_create(buf);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_surface(cr, surface, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	dv_wpresent(wsurf);
	wpending = 0;
}

/* Moves the scroll on a pixel when it's due; the time to the next one, or
 * -1 while it's still. */
static double
tickscroll(void)
{
	cairo_t *cr;
	int at;

	if (!scrolls()) {
		if (scrollstart) {
			scrollstart = 0;
			needdraw = 1;
		}
		return -1;
	}
	if (!scrollstart) {
		scrollstart = now();
		needdraw = 1;
		return 0;
	}
	if ((at = scrolloffset()) != scrollat) {
		cr = cairo_create(surface);
		drawlabel(cr, at);
		cairo_destroy(cr);
		cairo_surface_flush(surface);
		if (wl)
			wshow();
	}
	return MAX(1.0, passms() / (mediaclipw + medialabelpx));
}

/* The menu button's width: the mark and room round it. */
static int
markslot(void)
{
	return (int)ceil(MARKW * markheight * dv_textsize() / 12 / 100) + dv_px(12);
}

/* Scionux's mark, its top left at x, y. */
static void
drawmark(cairo_t *cr, double x, double y)
{
	double k = markheight * dv_textsize() / 12 / 100;   /* the session's text size, as dv_px */
	int i, j;

	cairo_save(cr);
	cairo_translate(cr, x, y);
	cairo_scale(cr, k, k);
	for (i = 0; i < (int)LENGTH(mark); i++) {
		cairo_move_to(cr, mark[i].p[0][0], mark[i].p[0][1]);
		for (j = 1; j < mark[i].n; j++)
			cairo_line_to(cr, mark[i].p[j][0], mark[i].p[j][1]);
		cairo_close_path(cr);
	}
	cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
	cairo_fill(cr);
	cairo_move_to(cr, wedge.p[0][0], wedge.p[0][1]);
	for (j = 1; j < wedge.n; j++)
		cairo_line_to(cr, wedge.p[j][0], wedge.p[j][1]);
	cairo_close_path(cr);
	cairo_set_source_rgb(cr, markwedge[0], markwedge[1], markwedge[2]);
	cairo_fill(cr);
	cairo_restore(cr);
}

static void
draw(void)
{
	cairo_t *cr = cairo_create(surface);
	char num[16];
	const char *glyph;
	int x, w, i, n, cw;
	unsigned int j;
	Module *m;

	nregions = 0;
	updateclock();
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, theme.bg[0], theme.bg[1], theme.bg[2], bgalpha);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* Left: the menu button and the workspaces. */
	x = sidemargin;
	drawmark(cr, x + dv_px(4), (barheight - markheight * dv_textsize() / 12) / 2);
	addregion(0, x + markslot(), RegMenu, 0);
	x += markslot();
	for (i = 0; i < ntags; i++) {
		long bit = 1L << i;
		const double *rgb = state[BarUrgent] & bit ? theme.accent : theme.fg;
		double alpha = state[BarOccupied] & bit || state[BarView] & bit ? 1 : emptyalpha;

		if (!tagshown(i))
			continue;
		if (state[BarView] & bit && (glyph = layoutglyph())) {
			text(cr, x, tagslot, glyph, glyphfont, rgb, alpha);
		} else {
			snprintf(num, sizeof num, "%d", i + 1);
			text(cr, x, tagslot, num, textfont, rgb, alpha);
		}
		addregion(x, x + tagslot + tagspacing, RegTag, i);
		x += tagslot + tagspacing;
	}

	/* Middle: the clock in the centre, the toggles that are on before it. */
	cw = measure(cr, clocktext, textfont);
	x = (sw - cw) / 2;
	text(cr, x, 0, clocktext, textfont, theme.fg, 1);
	addregion(x - 4, x + cw + 4, RegClock, 0);

	/* After the clock, the plugins that asked for the middle, in name order. */
	w = x + cw + 4;
	for (j = 0; j < (unsigned int)nplugins; j++) {
		int pw;

		if (!plugincenter[j] || !(m = findmodule(pluginnames[j])) || !*m->glyph)
			continue;
		pw = iconslot + (*m->label ? measure(cr, m->label, textfont) + 4 : 0);
		text(cr, w, iconslot, m->glyph, glyphfont, m->urgent ? theme.urgent : theme.fg, 1);
		if (*m->label)
			text(cr, w + iconslot - 2, 0, m->label, textfont, theme.fg, 1);
		addregion(w, w + pw, RegModule, m - modules);
		w += pw;
	}
	x -= 4;
	for (j = LENGTH(centermodules); j-- > 0;) {
		if (!(m = findmodule(centermodules[j])) || !*m->glyph)
			continue;
		x -= iconslot;
		text(cr, x, iconslot, m->glyph, glyphfont, theme.fg, 1);
		addregion(x, x + iconslot, RegModule, m - modules);
	}

	/* Before them, what's playing: its glyph, dimmed while paused, and the
	 * label clipped to medialabelw, 7px in from either side. */
	if (mediaon) {
		const char *g = mediaplaying ? mediapause : mediaplay;
		double k = mediaplaying ? 1 : 1.5, dim[3] = { theme.fg[0] / k, theme.fg[1] / k, theme.fg[2] / k };
		int gw = measure(cr, g, textfont);

		medialabelpx = *medialabel ? measure(cr, medialabel, textfont) : 0;
		if (labelpic) { /* drawn again: the label or the theme may have changed */
			cairo_surface_destroy(labelpic);
			labelpic = NULL;
		}
		mediaclipw = MIN(medialabelw, medialabelpx);
		w = 7 + gw + (mediaclipw ? 6 + mediaclipw : 0) + 7;
		x -= w;
		text(cr, x + 7, 0, g, textfont, dim, 1);
		mediaclipx = x + 7 + gw + 6;
		if (mediaclipw)
			drawlabel(cr, scrolloffset());
		addregion(x, x + w, RegMedia, 0);
	}

	/* Right, from the edge in: the modules, then the tray. */
	x = sw - sidemargin;
	for (j = LENGTH(rightmodules); j-- > 0;) {
		if (!(m = findmodule(rightmodules[j])) || !*m->glyph)
			continue;
		w = iconslot + (*m->label ? measure(cr, m->label, textfont) + 4 : 0);
		x -= w;
		text(cr, x, iconslot, m->glyph, glyphfont, m->urgent ? theme.urgent : theme.fg, 1);
		if (*m->label)
			text(cr, x + iconslot - 2, 0, m->label, textfont, theme.fg, 1);
		addregion(x, j == LENGTH(rightmodules) - 1 ? sw : x + w, RegModule, m - modules);
	}
	for (j = nplugins; j-- > 0;) {
		if (plugincenter[j] || !(m = findmodule(pluginnames[j])) || !*m->glyph)
			continue;
		w = iconslot + (*m->label ? measure(cr, m->label, textfont) + 4 : 0);
		x -= w;
		text(cr, x, iconslot, m->glyph, glyphfont, m->urgent ? theme.urgent : theme.fg, 1);
		if (*m->label)
			text(cr, x + iconslot - 2, 0, m->label, textfont, theme.fg, 1);
		addregion(x, x + w, RegModule, m - modules);
	}
	trayx1 = x;
	n = trayshown();
	if (n && traydrawer && !trayopen) {
		x -= iconslot;
		text(cr, x, iconslot, trayglyph, glyphfont, theme.fg, emptyalpha);
	} else if (n) {
		x -= n * (trayicon + 8) + 4;
	}
	trayx0 = x;
	if (n && (!wl || (traydrawer && !trayopen)))
		addregion(trayx0, trayx1, RegTray, 0);
	/* Wayland's tray: the items' icons, each its own button */
	for (i = 0, x = trayx0 + 4; wl && (!traydrawer || trayopen) && i < n; i++, x += trayicon + 8) {
		cairo_surface_t *icon = sni_icon(i);

		if (icon) {
			cairo_set_source_surface(cr, icon, x + 4, (barheight - trayicon) / 2);
			cairo_paint(cr);
		}
		addregion(x, x + trayicon + 8, RegTrayItem, i);
	}
	for (i = 0, x = trayx0 + 4; !wl && i < ntray; i++) {
		if (!tray[i].mapped || (traydrawer && !trayopen)) {
			XUnmapWindow(dpy, tray[i].wrap);
			continue;
		}
		XMoveWindow(dpy, tray[i].wrap, x + 4, (barheight - trayicon) / 2);
		XMapRaised(dpy, tray[i].wrap);
		x += trayicon + 8;
	}

	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	needdraw = 0;
	if (wl)
		wshow();
}

/* Shown unless dwm's bar is off (Super + Ctrl + B) or a fullscreen window is
 * in view. */
static void
place(void)
{
	int show = state[BarOn] && !state[BarFullscreen];

	if (wl)
		return; /* shown once configured; dwl draws fullscreen over it */
	if (show != mapped) {
		mapped = show;
		if (show) {
			XMapRaised(dpy, barwin);
			needdraw = 1;
		} else {
			XUnmapWindow(dpy, barwin);
		}
	}
}

/* ---------------------------------------------------------------- events */

static Hit *
hitat(int x)
{
	int i;

	for (i = 0; i < nregions; i++)
		if (x >= regions[i].x0 && x < regions[i].x1)
			return &regions[i];
	return NULL;
}

/* The next workspace shown, either way, wrapping around. */
static void
steptag(int dir)
{
	int cur = 0, i, t;

	while (cur < ntags && !(state[BarView] & 1L << cur))
		cur++;
	for (i = 1; i <= ntags; i++) {
		t = ((cur + dir * i) % ntags + ntags) % ntags;
		if (tagshown(t)) {
			askwm("view", atom[NetCurrentDesktop], t);
			return;
		}
	}
}

static void
click(int x, unsigned int button)
{
	Hit *r = hitat(x);
	int only;

	if (!r)
		return;
	switch (r->kind) {
	case RegMenu:
		action("menu", button, (r->x0 + r->x1) / 2);
		break;
	case RegTag:
		only = state[BarView] == 1L << r->arg;
		if (button == 4 || button == 5)
			steptag(button == 4 ? -1 : +1);
		else if (only && (button == 1 || button == 3))
			askwm("layout", atom[SxnCycleLayout], button == 1 ? +1 : -1);
		else if (button == 1)
			askwm("view", atom[NetCurrentDesktop], r->arg);
		break;
	case RegClock:
		if (button == 3) {
			altclock = !altclock;
			needdraw = 1;
		} else if (button == 1 || button == 2) {
			action("clock", button, (r->x0 + r->x1) / 2);
		}
		break;
	case RegModule:
		action(modules[r->arg].name, button, (r->x0 + r->x1) / 2);
		break;
	case RegMedia:
		action("media", button, (r->x0 + r->x1) / 2);
		break;
	case RegTray:
		if (traydrawer)
			settrayopen(1);
		break;
	case RegTrayItem:
		sni_click(r->arg, button, (r->x0 + r->x1) / 2, barheight);
		break;
	}
}

/* The drawer opens while the pointer is on it, and closes a while after it
 * leaves. */
static void
pointer(int x, int inside)
{
	if (!traydrawer)
		return;
	if (inside && x >= trayx0 && x < trayx1 && trayshown())
		settrayopen(1);
	else if (trayopen && !trayclose)
		trayclose = now() + traydelay;
}

/* The display panel's text size changed (_SXN_TEXTSIZE on the root): the
 * bar starts again at it, every size scaled from config.h's afresh. Its
 * windows and the tray go with the old connection; tray icons dock again
 * when the new bar announces the tray. */
static char **selfargv;

static void
textsizechanged(void)
{
	unsigned long n;
	long *v;
	int t = 0;
	char s[8], path[4096];
	ssize_t len;

	if ((v = (long *)getprop(root, atom[SxnTextSize], XA_CARDINAL, &n))) {
		if (n)
			t = (int)v[0];
		XFree(v);
	}
	if (t < 9 || t > 20 || t == dv_textsize())
		return;
	snprintf(s, sizeof s, "%d", t);
	setenv("SXN_TEXTSIZE", s, 1);
	if (statuspid > 0)
		kill(-statuspid, SIGTERM);
	XCloseDisplay(dpy);
	/* by its real path: /proc/self/exe would rename the process "exe",
	 * and sxn-dwm-bar finds the bar by name */
	if ((len = readlink("/proc/self/exe", path, sizeof path - 1)) > 0) {
		path[len] = '\0';
		execv(path, selfargv);
	}
	execvp(selfargv[0], selfargv);
	perror("sxn-bar: execv");
	_exit(1);
}

static void
handle(XEvent *ev)
{
	TrayIcon *t;

	switch (ev->type) {
	case Expose:
		if (ev->xexpose.window == barwin && !ev->xexpose.count)
			needdraw = 1;
		break;
	case ButtonPress:
		if (ev->xbutton.window == barwin)
			click(ev->xbutton.x, ev->xbutton.button);
		break;
	case MotionNotify:
		pointer(ev->xmotion.x, 1);
		break;
	case EnterNotify:
		pointer(ev->xcrossing.x, 1);
		break;
	case LeaveNotify:
		/* Into a tray icon is still on the drawer. */
		if (ev->xcrossing.detail == NotifyInferior)
			settrayopen(1);
		else
			pointer(0, 0);
		break;
	case ConfigureNotify:
		if (ev->xconfigure.window == root) {
			if (ev->xconfigure.width != sw) {
				sw = ev->xconfigure.width;
				XResizeWindow(dpy, barwin, sw, barheight);
				cairo_xlib_surface_set_size(surface, sw, barheight);
				needdraw = 1;
			}
		} else if ((t = findicon(ev->xconfigure.window))
			&& (ev->xconfigure.width != trayicon || ev->xconfigure.height != trayicon)) {
			XMoveResizeWindow(dpy, t->icon, 0, 0, trayicon, trayicon);
		}
		break;
	case MapNotify:
		if ((t = findicon(ev->xmap.window))) {
			t->mapped = 1;
			needdraw = 1;
		}
		break;
	case UnmapNotify:
		if ((t = findicon(ev->xunmap.window))) {
			t->mapped = 0;
			needdraw = 1;
		}
		break;
	case DestroyNotify:
		if ((t = findicon(ev->xdestroywindow.window)))
			removeicon(t);
		break;
	case ReparentNotify:
		if ((t = findicon(ev->xreparent.window)) && ev->xreparent.parent != t->wrap)
			removeicon(t);
		break;
	case ClientMessage:
		if (trayowner && ev->xclient.window == trayowner
			&& ev->xclient.message_type == atom[TrayOpcode]
			&& ev->xclient.data.l[1] == 0) /* SYSTEM_TRAY_REQUEST_DOCK */
			dock(ev->xclient.data.l[2]);
		break;
	case SelectionClear:
		if (ev->xselectionclear.window == trayowner)
			trayowner = None;
		break;
	case PropertyNotify:
		if (ev->xproperty.window == root) {
			if (ev->xproperty.atom == atom[SxnBarState] || ev->xproperty.atom == atom[SxnLayout]
				|| ev->xproperty.atom == atom[NetNumberOfDesktops] || ev->xproperty.atom == atom[SxnWorkspaces]) {
				readstate();
				place();
			} else if (ev->xproperty.atom == atom[NetActiveWindow] && mapped > 0) {
				XRaiseWindow(dpy, barwin); /* above a floating window that came forward */
			} else if (ev->xproperty.atom == atom[SxnTheme]) {
				loadcolors();
			} else if (ev->xproperty.atom == atom[SxnMedia]) {
				readmedia();
			} else if (ev->xproperty.atom == atom[SxnTextSize]) {
				textsizechanged();
			}
		} else if ((t = findicon(ev->xproperty.window)) && ev->xproperty.atom == atom[XembedInfo]) {
			xembedinfo(t);
		}
		break;
	}
}

/* --------------------------------------------------------------------- main */

/* What both sessions set up: signals, fonts, modules. */
static void
common(void)
{
	unsigned int i;
	struct sigaction sa = { 0 };

	sa.sa_handler = quit;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGCHLD, SIG_IGN); /* actions and sxn-bar-status reap themselves */
	signal(SIGPIPE, SIG_IGN);

	dv_themedefaults(&theme);
	textfont = pango_font_description_from_string(font);
	pango_font_description_set_absolute_size(textfont, textsize * PANGO_SCALE);
	glyphfont = pango_font_description_from_string(font);
	pango_font_description_set_absolute_size(glyphfont, glyphsize * PANGO_SCALE);

	for (i = 0; i < LENGTH(centermodules); i++)
		modules[nmodules++].name = centermodules[i];
	for (i = 0; i < LENGTH(rightmodules); i++)
		modules[nmodules++].name = rightmodules[i];
	loadplugins();
	sa.sa_handler = wantreload;
	sigaction(SIGUSR1, &sa, NULL);
}

static void
setup(void)
{
	long noshadow = 0;
	unsigned int i;

	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	sw = DisplayWidth(dpy, screen);
	for (i = 0; i < AtomLast; i++)
		atom[i] = XInternAtom(dpy, atomnames[i], False);
	XSetErrorHandler(xerror);
	XSetIOErrorHandler(xioerror);
	fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC);

	common();
	dv_xvisual(dpy, screen, &vis);
	barwin = dv_xpopup(dpy, screen, &vis, 0, 0, sw, barheight, "sxn-bar", "DOCK");
	XSelectInput(dpy, barwin, ExposureMask | ButtonPressMask | PointerMotionMask | EnterWindowMask
		| LeaveWindowMask);
	XChangeProperty(dpy, barwin, atom[ComptonShadow], XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&noshadow, 1);
	surface = cairo_xlib_surface_create(dpy, barwin, vis.visual, sw, barheight);

	XSelectInput(dpy, root, PropertyChangeMask | StructureNotifyMask);
	loadcolors();
	textsizechanged(); /* set while no bar ran: start again at it */
	readstate();
	readmedia();
	setuptray();
	place();
	startstatus();
}

/* What's due between waits, on either session: the drawer, a reload, the
 * status restarted, the minute, the scroll, a draw. The time to sleep, in ms. */
static double
step(void)
{
	static time_t minute;
	struct timespec ts;
	double wake, t, scrollwake;

	t = now();
	if (trayclose && t >= trayclose) {
		trayclose = 0;
		settrayopen(0);
	}
	if (reloadwanted) {
		/* new plugins: read them, and start the status (and theirs) again */
		reloadwanted = 0;
		loadplugins();
		if (statuspid) {
			kill(-statuspid, SIGTERM);
			statuspid = 0;
		}
		if (statusfd >= 0) {
			close(statusfd);
			statusfd = -1;
		}
		startstatus();
		needdraw = 1;
	}
	if (!statuspid && statusrestart && t >= statusrestart)
		startstatus();
	clock_gettime(CLOCK_REALTIME, &ts);
	if (ts.tv_sec / 60 != minute) {
		minute = ts.tv_sec / 60;
		needdraw = 1;
	}
	scrollwake = tickscroll();
	if (needdraw && mapped > 0) {
		draw();
		/* the draw measures the label: one that came where there was none
		 * may only now be known to need its scroll */
		if (scrollwake < 0 && scrolls())
			scrollwake = tickscroll();
	}

	/* Sleep until the next minute, or sooner for the drawer or a restart. */
	wake = (60 - ts.tv_sec % 60) * 1000.0 - ts.tv_nsec / 1e6 + 5;
	if (trayclose && trayclose - t < wake)
		wake = trayclose - t;
	if (!statuspid && statusrestart && statusrestart - t < wake)
		wake = statusrestart - t;
	if (scrollwake >= 0 && scrollwake < wake)
		wake = scrollwake;
return wake;
}

/* ------------------------------------------------------------------ Wayland */

static void wmake(void);
static void wkick(void);
static gboolean wstatusready(gint fd, GIOCondition cond, gpointer data);
static gboolean wtimeout(gpointer data);

/* The size to draw at; 0 by 0 when the output went away, and a surface is
 * asked for again a second later, on whichever output there is then. */
static int wh, wk;            /* the picture's height and scale */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	(void)data;
	if (!w || !h) {
		dv_wdestroy(wsurf);
		wsurf = NULL;
		mapped = 0;
		wremake = now() + 1000;
		return;
	}
	/* the picture at the surface's scale, made again when that changes */
	if (!surface || w != sw || h != wh || dv_wscale(s) != wk) {
		if (surface)
			cairo_surface_destroy(surface);
		surface = dv_scaledimage(CAIRO_FORMAT_ARGB32, w, h, dv_wscale(s));
		sw = w, wh = h, wk = dv_wscale(s);
	}
	mapped = 1;
	needdraw = 1;
	wkick();
}

static void
wmake(void)
{
	wremake = 0;
	wsurf = dv_wlayer(wl, DV_WTOP, DV_WANCHORTOP | DV_WANCHORLEFT | DV_WANCHORRIGHT, 0, barheight,
		"sxn-bar", wconfigure, NULL);
	dv_wexclusive(wsurf, barheight);
	dv_wcommit(wsurf);
}

static void
winput(const DvWinput *e, void *data)
{
	(void)data;
	switch (e->type) {
	case DV_WPRESS:
		click((int)e->x, e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		pointer((int)e->x, 1);
		break;
	case DV_WLEAVE:
		pointer(0, 0);
		break;
	}
	wkick();
}

/* The theme's name changing, in ~/.local/state/scionux (sxn-theme writes it
 * last, after the theme it names is in place, as dwl waits for it). */
static int
watchtheme(void)
{
	const char *home = getenv("HOME");
	char path[PATH_MAX];
	int fd;

	if (!home || (fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) < 0)
		return -1;
	snprintf(path, sizeof path, "%s/.local/state/scionux", home);
	if (inotify_add_watch(fd, path, IN_MOVED_TO | IN_CLOSE_WRITE) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* What's due, then a timer for the next: run after every event. */
static void
wrun(void)
{
	double wake;

	if (wremake && now() >= wremake)
		wmake();
	wake = step();
	if (wpending && !needdraw)
		wshow();
	if (wpending && wake > 16)
		wake = 16; /* for a buffer to come back */
	if (wremake && wremake - now() < wake)
		wake = MAX(0, wremake - now());
	if (statusfd != wstatusfd) {
		if (wstatuswatch)
			g_source_remove(wstatuswatch);
		wstatuswatch = 0;
		if (statusfd >= 0)
			wstatuswatch = g_unix_fd_add(statusfd, G_IO_IN | G_IO_HUP | G_IO_ERR, wstatusready, NULL);
		wstatusfd = statusfd;
	}
	if (wtimer)
		g_source_remove(wtimer);
	wtimer = g_timeout_add(wake < 0 ? 0 : (guint)ceil(wake), wtimeout, NULL);
}

static gboolean
widlerun(gpointer data)
{
	(void)data;
	widle = 0;
	wrun();
	return G_SOURCE_REMOVE;
}

static gboolean
wtimeout(gpointer data)
{
	(void)data;
	wtimer = 0;
	wrun();
	return G_SOURCE_REMOVE;
}

static void
wkick(void)
{
	if (!widle)
		widle = g_idle_add(widlerun, NULL);
}

static gboolean
wstatusready(gint fd, GIOCondition cond, gpointer data)
{
	(void)cond;
	(void)data;
	readstatus();
	wkick();
	if (statusfd != fd) { /* it stopped, and its descriptor is closed */
		wstatuswatch = 0;
		wstatusfd = -1;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static gboolean
wfdready(gint fd, GIOCondition cond, gpointer data)
{
	(void)cond;
	(void)data;
	if (fd == runfd) {
		static const char *const names[] = { "bar", "media" };
		unsigned hits = dv_runchanges(runfd, names, 2);

		if (hits & 1)
			wreadstate();
		if (hits & 2)
			readmedia();
	} else if (dv_runchanged(themefd, "theme.name")) {
		loadcolors();
	}
	wkick();
	return G_SOURCE_CONTINUE;
}

static gboolean
wreload(gpointer data)
{
	(void)data;
	reloadwanted = 1;
	wkick();
	return G_SOURCE_CONTINUE;
}

/* An item came, went or changed. */
static void
traychanged(void)
{
	needdraw = 1;
	wkick();
}

/* The compositor gone ends the program from the library: the status goes
 * with it. */
static void
wexit(void)
{
	if (statuspid > 0)
		kill(-statuspid, SIGTERM);
}

static int
wmain(void)
{
	int lockfd;

	if ((lockfd = dv_runlock("bar")) < 0) {
		fputs("sxn-bar: already running\n", stderr);
		return 0;
	}
	(void)lockfd; /* held while the bar runs */
	common();
	atexit(wexit);
	g_unix_signal_add(SIGUSR1, wreload, NULL);
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	if ((runfd = dv_runwatch()) >= 0)
		g_unix_fd_add(runfd, G_IO_IN, wfdready, NULL);
	if ((themefd = watchtheme()) >= 0)
		g_unix_fd_add(themefd, G_IO_IN, wfdready, NULL);
	sni_start(trayicon, traychanged);
	loadcolors();
	wreadstate();
	readmedia();
	wmake();
	startstatus();
	wkick();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

/* config.h's sizes at the session's text size */
static void
scalesizes(void)
{
	int *px[] = { &barheight, &sidemargin, &textsize, &glyphsize, &iconslot,
		&tagslot, &tagspacing, &medialabelw, &trayicon };
	unsigned int i;

	for (i = 0; i < sizeof px / sizeof *px; i++)
		*px[i] = dv_px(*px[i]);
}

int
main(int argc, char *argv[])
{
	struct timeval tv;
	fd_set fds;
	int xfd, maxfd;
	double wake;
	XEvent ev;

	if (argc > 1) {
		fprintf(stderr, "usage: sxn-bar\n");
		return 1;
	}
	selfargv = argv;
	scalesizes();
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fprintf(stderr, "sxn-bar: cannot open the Wayland display\n");
			return 1;
		}
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "sxn-bar: cannot open display\n");
		return 1;
	}
	setup();
	xfd = ConnectionNumber(dpy);

	for (;;) {
		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			handle(&ev);
		}
		wake = step();
		XFlush(dpy);
		/* events already read into Xlib's queue don't wake select */
		if (wake < 0 || QLength(dpy))
			wake = 0;
		tv.tv_sec = (long)wake / 1000;
		tv.tv_usec = ((long)wake % 1000) * 1000;
		FD_ZERO(&fds);
		FD_SET(xfd, &fds);
		maxfd = xfd;
		if (statusfd >= 0) {
			FD_SET(statusfd, &fds);
			if (statusfd > maxfd)
				maxfd = statusfd;
		}
		if (select(maxfd + 1, &fds, NULL, NULL, &tv) > 0 && statusfd >= 0
			&& FD_ISSET(statusfd, &fds))
			readstatus();
	}
}
