/* devos: dwm on X11, with Omarchy's hotkeys and layouts.
 * Everything devos adds lives in this file; dwm.c is upstream's, untouched. */

#include <limits.h>
#include <X11/XF86keysym.h>

/* appearance */
static const unsigned int borderpx  = 2;        /* border pixel of windows */
static const unsigned int snap      = 32;       /* snap pixel */
static const int showbar            = 1;        /* 0 means no bar */
static const int topbar             = 1;        /* 0 means bottom bar */
static const int barheight          = 26;       /* bar/devos-bar's height, which dwm keeps free */
static const char *fonts[]          = { "JetBrainsMono Nerd Font:size=10" };

/* Colours until the theme says otherwise; see loadtheme() below. The theme
 * rewrites these buffers, so they are not const. */
static char normfg[8]     = "#a9b1d6";
static char normbg[8]     = "#1a1b26";
static char normborder[8] = "#595959";
static char selfg[8]      = "#1a1b26";
static char selbg[8]      = "#33ccff";
static char selborder[8]  = "#33ccff";
static const char *colors[][3] = {
	/*               fg      bg      border   */
	[SchemeNorm] = { normfg, normbg, normborder },
	[SchemeSel]  = { selfg,  selbg,  selborder  },
};

/* tagging */
static const char *tags[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9" };

static const Rule rules[] = {
	/* xprop(1):
	 *	WM_CLASS(STRING) = instance, class
	 *	WM_NAME(STRING) = title
	 */
	/* class      instance          title       tags mask     isfloating   monitor */
	{ NULL,       "devos-console",  NULL,       0,            1,           -1 }, /* the drop-down agent console floats */
	{ NULL,       "devos-ask",      NULL,       0,            1,           -1 }, /* and so do quick answers */
	{ "flameshot", NULL,            NULL,       0,            1,           -1 },
	{ "Yad",      NULL,             NULL,       0,            1,           -1 },
	/* what the top bar's buttons open (session/devos-bar-action) */
	{ "Pavucontrol", NULL,          NULL,       0,            1,           -1 },
	{ ".blueman-manager-wrapped", NULL, NULL,   0,            1,           -1 },
	{ "Blueman-manager", NULL,      NULL,       0,            1,           -1 },
};

/* layout(s) */
static const float mfact     = 0.5;  /* factor of master area size [0.05..0.95] */
static const int nmaster     = 1;    /* number of clients in master area */
static const int resizehints = 0;    /* 0: tiled terminals fill their space exactly, as in Omarchy */
static const int lockfullscreen = 1; /* 1 will force focus on the fullscreen window */
static const int refreshrate = 60;   /* refresh rate (per second) for client move/resize */

/* Gaps, as in Omarchy: 10px around the screen edge and between windows.
 * Super + Shift + Backspace turns them off and on. */
static const int gappx = 10;
static int gaps = 1;

static int
tiledcount(Monitor *m)
{
	Client *c;
	int n = 0;

	for (c = nexttiled(m->clients); c; c = nexttiled(c->next))
		n++;
	return n;
}

/* Places a window in a box, the border inside it. */
static void
place(Client *c, int x, int y, int w, int h)
{
	resize(c, x, y, w - 2 * c->bw, h - 2 * c->bw, 0);
}

/* Omarchy's default tiling (Hyprland's dwindle): each new window takes half
 * of the space the last one had, turning between side by side and stacked.
 * Super + minus / equal sets the first split. */
static void
dwindle(Monitor *m)
{
	int g = gaps ? gappx : 0, n = tiledcount(m), i = 0;
	int x = m->wx + g, y = m->wy + g, w = m->ww - 2 * g, h = m->wh - 2 * g, bw, bh2;
	Client *c;

	for (c = nexttiled(m->clients); c; c = nexttiled(c->next), i++) {
		if (i == n - 1) {
			place(c, x, y, w, h);
			break;
		}
		if (i % 2 == 0) {
			bw = i == 0 ? (int)((w - g) * m->mfact) : (w - g) / 2;
			place(c, x, y, bw, h);
			x += bw + g;
			w -= bw + g;
		} else {
			bh2 = (h - g) / 2;
			place(c, x, y, w, bh2);
			y += bh2 + g;
			h -= bh2 + g;
		}
	}
}

/* dwm's tiling: the main windows on the left, the rest stacked on the right. */
static void
tilegaps(Monitor *m)
{
	int g = gaps ? gappx : 0, n = tiledcount(m), i = 0, mn, mw, my = 0, ty = 0, h;
	int ax = m->wx + g, ay = m->wy + g, aw = m->ww - 2 * g, ah = m->wh - 2 * g;
	Client *c;

	if (n == 0)
		return;
	mn = MIN(n, m->nmaster);
	if (n > m->nmaster)
		mw = m->nmaster ? (int)((aw - g) * m->mfact) : 0;
	else
		mw = aw;
	for (c = nexttiled(m->clients); c; c = nexttiled(c->next), i++) {
		if (i < m->nmaster) {
			h = (ah - my - g * (mn - i - 1)) / (mn - i);
			place(c, ax, ay + my, mw, h);
			my += h + g;
		} else {
			h = (ah - ty - g * (n - i - 1)) / (n - i);
			place(c, ax + (mw ? mw + g : 0), ay + ty, aw - (mw ? mw + g : 0), h);
			ty += h + g;
		}
	}
}

/* One window at a time, filling the screen within the gaps. */
static void
monoclegaps(Monitor *m)
{
	int g = gaps ? gappx : 0, n = tiledcount(m);
	Client *c;

	if (n > 0)
		snprintf(m->ltsymbol, sizeof m->ltsymbol, "[%d]", n);
	for (c = nexttiled(m->clients); c; c = nexttiled(c->next))
		place(c, m->wx + g, m->wy + g, m->ww - 2 * g, m->wh - 2 * g);
}

static void
togglegaps(const Arg *arg)
{
	gaps = !gaps;
	arrange(selmon);
}

/* layout(s): Super + L cycles through them in this order */
static const Layout layouts[] = {
	/* symbol     arrange function */
	{ "[@]",      dwindle },     /* Omarchy's tiling */
	{ "[]=",      tilegaps },    /* dwm's main-and-stack */
	{ "[M]",      monoclegaps },
	{ "><>",      NULL },        /* no layout function means floating behavior */
};

/* Theme. devos-theme renders the theme's colours to
 * ~/.local/state/devos/theme/dwm-colors, one "<name> #rrggbb" a line, then
 * sets the _DEVOS_THEME property on the root window. dwm already listens to
 * the root window's properties (that is how the bar's status text arrives), so
 * a wrapper around its property handler reloads the colours.
 *
 * The wrapper is put in place by a constructor, which runs before main(), so
 * dwm.c needs no change: handler[] is filled in at compile time, and the
 * colours are read before setup() turns them into schemes. */
static Atom themeatom;

static void
loadtheme(void)
{
	static const struct { const char *name; char *value; } slots[] = {
		{ "normfg", normfg }, { "normbg", normbg }, { "normborder", normborder },
		{ "selfg", selfg }, { "selbg", selbg }, { "selborder", selborder },
	};
	const char *home = getenv("HOME");
	char path[PATH_MAX], name[16], value[16];
	unsigned int i;
	FILE *f;

	if (!home)
		return;
	snprintf(path, sizeof(path), "%s/.local/state/devos/theme/dwm-colors", home);
	if (!(f = fopen(path, "r")))
		return;
	while (fscanf(f, "%15s %15s", name, value) == 2) {
		if (value[0] != '#' || strlen(value) != 7)
			continue;
		for (i = 0; i < LENGTH(slots); i++)
			if (!strcmp(name, slots[i].name))
				memcpy(slots[i].value, value, 8);
	}
	fclose(f);
}

static void
reloadtheme(void)
{
	Monitor *m;
	Client *c;
	unsigned int i;

	loadtheme();
	for (i = 0; i < LENGTH(colors); i++) {
		drw_scm_free(drw, scheme[i], 3);
		scheme[i] = drw_scm_create(drw, colors[i], 3);
	}
	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next)
			XSetWindowBorder(dpy, c->win,
				scheme[c == selmon->sel ? SchemeSel : SchemeNorm][ColBorder].pixel);
	drawbars();
}

static void
themepropertynotify(XEvent *e)
{
	XPropertyEvent *ev = &e->xproperty;

	if (!themeatom)
		themeatom = XInternAtom(dpy, "_DEVOS_THEME", False);
	if (ev->window == root && ev->atom == themeatom) {
		reloadtheme();
		return;
	}
	propertynotify(e);
}

static void consolemaprequest(XEvent *e);
static void overviewconfigurerequest(XEvent *e);
static void dockclientmessage(XEvent *e);
static void ewmhevent(XEvent *e);
static void (*ewmhnext[LASTEvent])(XEvent *);

__attribute__((constructor)) static void
setuphooks(void)
{
	loadtheme();
	handler[PropertyNotify] = themepropertynotify;
	handler[MapRequest] = consolemaprequest;
	handler[ConfigureRequest] = overviewconfigurerequest;
	handler[ClientMessage] = dockclientmessage;
	/* Every event that can add, drop or move a window, or change the tags in
	 * view, is followed by ewmhevent()'s update; see below. Property changes
	 * mark windows urgent, the first Expose is dwm's bar appearing at start,
	 * and ConfigureNotify brings new bars when monitors change. */
	static const int changes[] = { KeyPress, ButtonPress, MapRequest, UnmapNotify,
		DestroyNotify, ClientMessage, PropertyNotify, Expose, ConfigureNotify };
	unsigned int i;
	for (i = 0; i < LENGTH(changes); i++) {
		ewmhnext[changes[i]] = handler[changes[i]];
		handler[changes[i]] = ewmhevent;
	}
}

/* Keybindings follow Omarchy's planes (manual/10-hotkeys.md in Omarchy):
 *   Super + key               the system: windows, tags, layouts, menus
 *   Super + Shift + key       apps
 *   Super + Ctrl + key        panels and system menus
 *   Super + Ctrl + Alt + key  quick actions
 * Adding Alt gives a variant of the same binding. Super is the Command key. */
#define MODKEY Mod4Mask
#define SHIFT  ShiftMask
#define CTRL   ControlMask
#define ALT    Mod1Mask

/* Omarchy's workspaces are dwm's tags. Super + Shift + number moves a window
 * and follows it, as in Omarchy; with Alt it moves without following. Ctrl
 * adds dwm's own tag tricks: show a second tag alongside, or put a window on
 * two tags. */
#define TAGKEYS(KEY,TAG) \
	{ MODKEY,                KEY, view,       {.ui = 1 << TAG} }, \
	{ MODKEY|SHIFT,          KEY, tagfollow,  {.ui = 1 << TAG} }, \
	{ MODKEY|SHIFT|ALT,      KEY, tag,        {.ui = 1 << TAG} }, \
	{ MODKEY|CTRL,           KEY, toggleview, {.ui = 1 << TAG} }, \
	{ MODKEY|CTRL|SHIFT,     KEY, toggletag,  {.ui = 1 << TAG} },

/* helper for spawning shell commands in the pre dwm-5.0 fashion */
#define SHCMD(cmd) { .v = (const char*[]){ "/bin/sh", "-c", cmd, NULL } }

/* Moves the focused window to a tag and goes there with it. */
static void
tagfollow(const Arg *arg)
{
	tag(arg);
	view(arg);
}

/* Goes to the next (+1) or previous (-1) tag, wrapping around. With several
 * tags in view, it moves from the lowest one. */
static void
shiftview(const Arg *arg)
{
	unsigned int shown = selmon->tagset[selmon->seltags] & TAGMASK, i = 0;
	int n = LENGTH(tags);
	Arg next;

	while (shown && !(shown & 1u << i))
		i++;
	next.ui = 1u << ((i + n + arg->i) % n);
	view(&next);
}

/* Steps through the layouts above, wrapping around, like Omarchy's Super + L. */
static void
cyclelayout(const Arg *arg)
{
	int n = (int)LENGTH(layouts), i;
	Arg next;

	for (i = 0; i < n && &layouts[i] != selmon->lt[selmon->sellt]; i++);
	next.v = &layouts[(i + n + arg->i) % n];
	setlayout(&next);
}

static void
togglefullscreen(const Arg *arg)
{
	if (selmon->sel)
		setfullscreen(selmon->sel, !selmon->sel->isfullscreen);
}

/* The drop-down console (Omarchy's Quake console): Super + ` brings it down
 * over the current tag with the default agent in it, starting it the first
 * time, and puts it away again. Put away, it waits on a tag no key shows. */
#define CONSOLE_CLASS "devos-console"
#define CONSOLE_HIDDEN (1u << LENGTH(tags))
static const char *consolecmd[] = { "devos-ui", "term", CONSOLE_CLASS, "devos-agent", "run", NULL };

static Client *
findconsole(void)
{
	XClassHint ch = { NULL, NULL };
	Monitor *m;
	Client *c, *found = NULL;

	for (m = mons; m && !found; m = m->next)
		for (c = m->clients; c && !found; c = c->next) {
			if (!XGetClassHint(dpy, c->win, &ch))
				continue;
			if (ch.res_name && !strcmp(ch.res_name, CONSOLE_CLASS))
				found = c;
			XFree(ch.res_class);
			XFree(ch.res_name);
			ch.res_class = ch.res_name = NULL;
		}
	return found;
}

/* Drops the console down over the current tag: top centre, 3/4 wide, half
 * high. */
static void
showconsole(Client *c)
{
	if (c->mon != selmon)
		sendmon(c, selmon);
	c->tags = selmon->tagset[selmon->seltags];
	c->isfloating = 1;
	resize(c, selmon->wx + selmon->ww / 8, selmon->wy,
		selmon->ww * 3 / 4 - 2 * c->bw, selmon->wh / 2 - 2 * c->bw, 0);
	focus(c);
	arrange(selmon);
}

static void
toggleconsole(const Arg *arg)
{
	Client *c = findconsole();
	Arg start = { .v = consolecmd };

	if (!c) {
		spawn(&start); /* consolemaprequest() shows it once it maps */
		return;
	}
	if (c->mon == selmon && ISVISIBLE(c) && c == selmon->sel) {
		c->tags = CONSOLE_HIDDEN;
		focus(NULL);
		arrange(selmon);
		return;
	}
	showconsole(c);
}

/* What a pager or overview asks of the window manager, which dwm leaves out:
 * the dashboard (xfdashboard, Super's Mission Control on F3 and a four-finger
 * swipe up) and the dock use these through libwnck.
 *   WM_CHANGE_STATE iconic   minimize: the window waits on a tag no key shows,
 *                            and comes back on its own tags when activated
 *   _NET_WM_STATE sticky     on every tag (the dashboard, so it stays up while
 *                            it switches tags under itself)
 *   _NET_WM_DESKTOP          move a window to a tag, or every tag
 *   _NET_CLOSE_WINDOW        close it, as Super + W does
 * Each window also carries _DEVOS_CLIENT_GEOMETRY, where dwm last laid it out
 * (x, y, width, height): dwm parks windows on hidden tags off the screen, so
 * an overview drawing a tag's windows asks where they go instead. */
#define MINIMIZED (1u << (LENGTH(tags) + 1))

static struct { Window win; unsigned int tags; } minimized[64];
static int nminimized;
static Atom wmchangestate, netwmdesktop, netclose, netsticky, nethidden, clientgeom;

static void
wmatoms(void)
{
	if (wmchangestate)
		return;
	wmchangestate = XInternAtom(dpy, "WM_CHANGE_STATE", False);
	netwmdesktop = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
	netclose = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
	netsticky = XInternAtom(dpy, "_NET_WM_STATE_STICKY", False);
	nethidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
	clientgeom = XInternAtom(dpy, "_DEVOS_CLIENT_GEOMETRY", False);
}

static int
findminimized(Window w)
{
	int i;

	for (i = 0; i < nminimized; i++)
		if (minimized[i].win == w)
			return i;
	return -1;
}

/* The tags a window belongs on: its own, or before it was minimized. */
static unsigned int
owntags(Client *c)
{
	int i = findminimized(c->win);

	return i >= 0 ? minimized[i].tags : c->tags;
}

/* Adds or takes away one state in the window's _NET_WM_STATE, keeping the
 * others (fullscreen, the ones the app set). */
static void
setnetstate(Client *c, Atom state, int on)
{
	Atom real, *old = NULL, list[32];
	int format, n = 0;
	unsigned long count = 0, extra, i;

	if (XGetWindowProperty(dpy, c->win, netatom[NetWMState], 0L, 32L, False, XA_ATOM,
		&real, &format, &count, &extra, (unsigned char **)&old) == Success && old) {
		for (i = 0; i < count && n < 31; i++)
			if (old[i] != state)
				list[n++] = old[i];
		XFree(old);
	}
	if (on)
		list[n++] = state;
	XChangeProperty(dpy, c->win, netatom[NetWMState], XA_ATOM, 32, PropModeReplace,
		(unsigned char *)list, n);
}

static int
hasnetstate(Window w, Atom state)
{
	Atom real, *list = NULL;
	int format, found = 0;
	unsigned long n = 0, extra, i;

	if (XGetWindowProperty(dpy, w, netatom[NetWMState], 0L, 32L, False, XA_ATOM,
		&real, &format, &n, &extra, (unsigned char **)&list) == Success && list) {
		for (i = 0; i < n; i++)
			found |= list[i] == state;
		XFree(list);
	}
	return found;
}

static void
minimize(Client *c)
{
	if (findminimized(c->win) >= 0 || nminimized == (int)LENGTH(minimized))
		return;
	minimized[nminimized].win = c->win;
	minimized[nminimized++].tags = c->tags;
	c->tags = MINIMIZED;
	setclientstate(c, IconicState);
	setnetstate(c, nethidden, 1);
	if (c == c->mon->sel)
		focus(NULL);
	arrange(c->mon);
}

/* Back on its own tags; the caller goes there and focuses it. */
static void
unminimize(Client *c)
{
	int i = findminimized(c->win);

	if (i < 0)
		return;
	c->tags = minimized[i].tags;
	minimized[i] = minimized[--nminimized];
	setclientstate(c, NormalState);
	setnetstate(c, nethidden, 0);
	arrange(c->mon); /* off the hidden tag and back where it goes */
}

static void
setsticky(Client *c, int on)
{
	int i = findminimized(c->win);
	unsigned int want = on ? TAGMASK : c->mon->tagset[c->mon->seltags];

	if (i >= 0)
		minimized[i].tags = want;
	else
		c->tags = want;
	setnetstate(c, netsticky, on);
	arrange(c->mon);
}

static void
closeclient(Client *c)
{
	if (!sendevent(c, wmatom[WMDelete])) {
		XGrabServer(dpy);
		XSetErrorHandler(xerrordummy);
		XSetCloseDownMode(dpy, DestroyAll);
		XKillClient(dpy, c->win);
		XSync(dpy, False);
		XSetErrorHandler(xerror);
		XUngrabServer(dpy);
	}
}

/* The dashboard (its window is titled "xfdashboard") asks to be fullscreen,
 * which would put it over the bar and the dock. It is kept in the space a
 * window gets instead, below the bar, as a floating window without a
 * border; the bar stays in view and the dock still comes up over it. */
static const char overviewtitle[] = "xfdashboard";

static int
isoverview(Client *c)
{
	return c && !strcmp(c->name, overviewtitle);
}

static void
fitoverview(Client *c)
{
	Monitor *m = c->mon;

	if (c->isfullscreen) {
		c->isfullscreen = 0;
		c->bw = c->oldbw;
	}
	setnetstate(c, netatom[NetWMFullscreen], 0);
	c->isfloating = 1;
	c->bw = 0;
	resizeclient(c, m->wx, m->wy, m->ww, m->wh);
	arrange(m);
}

/* The dashboard sizes its window to the screen; it gets the space below the
 * bar again, and is told so. */
static void
overviewconfigurerequest(XEvent *e)
{
	Client *c = wintoclient(e->xconfigurerequest.window);

	if (!isoverview(c)) {
		configurerequest(e);
		return;
	}
	if (c->x != c->mon->wx || c->y != c->mon->wy || c->w != c->mon->ww || c->h != c->mon->wh)
		fitoverview(c);
	else
		configure(c);
}

/* States dwm itself does nothing with, which it only has to write down for
 * others to read: the dashboard asks taskbars and pagers to leave it out,
 * and the dock looks for that on the window. */
static void
plainstates(XClientMessageEvent *cme, Client *c)
{
	static Atom plain[4];
	int i, j;

	if (!plain[0]) {
		plain[0] = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
		plain[1] = XInternAtom(dpy, "_NET_WM_STATE_SKIP_PAGER", False);
		plain[2] = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
		plain[3] = XInternAtom(dpy, "_NET_WM_STATE_BELOW", False);
	}
	for (i = 1; i <= 2; i++)
		for (j = 0; j < (int)LENGTH(plain); j++)
			if ((Atom)cme->data.l[i] == plain[j])
				/* 0 remove, 1 add, 2 toggle */
				setnetstate(c, plain[j], cme->data.l[0] == 1
					|| (cme->data.l[0] == 2 && !hasnetstate(c->win, plain[j])));
}

/* Handles the requests above; returns whether it was one of them. */
static int
wmclientmessage(XClientMessageEvent *cme, Client *c)
{
	long d = cme->data.l[0];
	int i;

	wmatoms();
	if (!c)
		return 0;
	if (cme->message_type == wmchangestate) {
		if (d == IconicState)
			minimize(c);
		return 1;
	}
	if (cme->message_type == netclose) {
		closeclient(c);
		return 1;
	}
	if (cme->message_type == netwmdesktop) {
		if (d == 0xFFFFFFFF || d == -1) {
			setsticky(c, 1);
		} else if (d >= 0 && d < (long)LENGTH(tags)) {
			if ((i = findminimized(c->win)) >= 0)
				minimized[i].tags = 1u << d;
			else
				c->tags = 1u << d;
			setnetstate(c, netsticky, 0);
			if (c == c->mon->sel && !ISVISIBLE(c))
				focus(NULL);
			arrange(c->mon);
		}
		return 1;
	}
	if (cme->message_type == netatom[NetWMState])
		plainstates(cme, c);
	if (cme->message_type == netatom[NetWMState] && isoverview(c)
		&& ((Atom)cme->data.l[1] == netatom[NetWMFullscreen] || (Atom)cme->data.l[2] == netatom[NetWMFullscreen])) {
		if ((Atom)cme->data.l[1] == netsticky || (Atom)cme->data.l[2] == netsticky)
			setsticky(c, d == 1 || (d == 2 && (owntags(c) & TAGMASK) != TAGMASK));
		fitoverview(c);
		return 1;
	}
	if (cme->message_type == netatom[NetWMState]
		&& ((Atom)cme->data.l[1] == netsticky || (Atom)cme->data.l[2] == netsticky)) {
		/* 0 remove, 1 add, 2 toggle */
		setsticky(c, d == 1 || (d == 2 && (owntags(c) & TAGMASK) != TAGMASK));
		/* fullscreen may come in the same message */
		if ((Atom)cme->data.l[1] == netatom[NetWMFullscreen] || (Atom)cme->data.l[2] == netatom[NetWMFullscreen])
			clientmessage((XEvent *)cme);
		return 1;
	}
	return 0;
}

/* Clicking a running app in the dock asks for its window. dwm only marks a
 * window urgent when asked, so apps can't steal focus; a request from a
 * taskbar (source 2) goes to the window's tag and focuses it instead. */
static void
dockclientmessage(XEvent *e)
{
	static Atom cycle, desktop;
	XClientMessageEvent *cme = &e->xclient;
	Client *c = wintoclient(cme->window);
	Arg go;

	/* The top bar: a tag to view, or the next layout. */
	if (!cycle) {
		cycle = XInternAtom(dpy, "_DEVOS_CYCLE_LAYOUT", False);
		desktop = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
	}
	if (cme->window == root && cme->message_type == cycle) {
		go.i = cme->data.l[0] < 0 ? -1 : +1;
		cyclelayout(&go);
		return;
	}
	if (cme->window == root && cme->message_type == desktop) {
		if (cme->data.l[0] >= 0 && cme->data.l[0] < (long)LENGTH(tags)) {
			go.ui = 1u << cme->data.l[0];
			view(&go);
		}
		return;
	}
	if (wmclientmessage(cme, c))
		return;
	if (!c || cme->message_type != netatom[NetActiveWindow] || cme->data.l[0] != 2) {
		clientmessage(e);
		return;
	}
	unminimize(c);
	if (c == findconsole()) {
		showconsole(c);
		return;
	}
	if (c->mon != selmon) {
		unfocus(selmon->sel, 0);
		selmon = c->mon;
	}
	if (!ISVISIBLE(c)) {
		go.ui = c->tags;
		view(&go);
	}
	focus(c);
	restack(selmon);
}

/* Tags as EWMH desktops, for the dock (dock/devos-dock), which hides once
 * the tag in view has a window and brings windows forward on other tags.
 * _NET_CLIENT_LIST_STACKING is kept too, for pagers and docks that need it.
 * They are kept up here after each event that can change them; a property
 * is only written when its value changes. */
static void
setcardinal(Window w, Atom a, long v)
{
	Atom real;
	int format;
	unsigned long n = 0, extra;
	long *old = NULL;
	int same = 0;

	if (XGetWindowProperty(dpy, w, a, 0L, 1L, False, XA_CARDINAL, &real, &format,
		&n, &extra, (unsigned char **)&old) == Success && old) {
		/* Xlib hands 32-bit values back sign-extended: 0xFFFFFFFF (every
		 * desktop) reads as -1, so compare them as 32 bits, or every write
		 * sets off another and dwm, the dock and the dashboard spin */
		same = n == 1 && (unsigned int)*old == (unsigned int)v;
		XFree(old);
	}
	if (!same)
		XChangeProperty(dpy, w, a, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&v, 1);
}

/* Where dwm last laid the window out, written only when it changes. */
static void
setgeometry(Client *c)
{
	Atom real;
	int format, same = 0, i;
	unsigned long n = 0, extra;
	long *old = NULL, v[4] = { c->x, c->y, c->w, c->h };

	if (XGetWindowProperty(dpy, c->win, clientgeom, 0L, 4L, False, XA_CARDINAL, &real, &format,
		&n, &extra, (unsigned char **)&old) == Success && old) {
		same = n == 4;
		for (i = 0; same && i < 4; i++)
			same = (unsigned int)old[i] == (unsigned int)v[i];
		XFree(old);
	}
	if (!same)
		XChangeProperty(dpy, c->win, clientgeom, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)v, 4);
}

/* The lowest tag a window is on, as the desktop it is on; a window on every
 * tag is on all desktops. */
static long
tagdesktop(unsigned int t)
{
	long i;

	if ((t & TAGMASK) == TAGMASK)
		return 0xFFFFFFFF;
	for (i = 0; i < 32; i++)
		if (t & 1u << i)
			return i;
	return 0;
}

static void
syncewmh(void)
{
	static Atom stacking, desktops, current, wmdesktop;
	static Window last[256];
	static int nlast = -1;
	Window list[256];
	int n = 0;
	Monitor *m;
	Client *c;

	if (!stacking) {
		Atom supported[8];

		wmatoms();
		stacking = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
		desktops = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
		current = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
		wmdesktop = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
		supported[0] = stacking;
		supported[1] = desktops;
		supported[2] = current;
		supported[3] = wmdesktop;
		supported[4] = netclose;
		supported[5] = netsticky;
		supported[6] = nethidden;
		supported[7] = clientgeom;
		XChangeProperty(dpy, root, netatom[NetSupported], XA_ATOM, 32,
			PropModeAppend, (unsigned char *)supported, LENGTH(supported));
		setcardinal(root, desktops, LENGTH(tags));
	}
	setcardinal(root, current, tagdesktop(selmon->tagset[selmon->seltags]));
	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next) {
			setcardinal(c->win, wmdesktop, tagdesktop(owntags(c)));
			setgeometry(c);
			if (n < (int)LENGTH(list))
				list[n++] = c->win;
		}
	if (n != nlast || memcmp(list, last, n * sizeof(Window))) {
		XChangeProperty(dpy, root, stacking, XA_WINDOW, 32, PropModeReplace,
			(unsigned char *)list, n);
		memcpy(last, list, n * sizeof(Window));
		nlast = n;
	}
}

/* The top bar is bar/devos-bar, Omarchy's, not dwm's own. dwm keeps its
 * bar's space (at the height of ours) and its bar window, hidden, and tells
 * devos-bar what to show on root window properties:
 *   _DEVOS_BAR_STATE  CARDINAL: the bar is on (Super + Ctrl + B), the tags
 *                     with windows, the urgent tags, the tags in view, and
 *                     whether a fullscreen window is in view
 *   _DEVOS_LAYOUT     the layout's symbol
 * dwm makes a bar window for each monitor when it starts and when monitors
 * change; each new one is hidden here. */
static void
syncbar(void)
{
	static Atom state, layout;
	static Window hidden[16];
	static int nhidden;
	static char lastlayout[16];
	static long last[5] = { -1 };
	long v[5] = { selmon->showbar, 0, 0, selmon->tagset[selmon->seltags], 0 };
	const char *sym = selmon->lt[selmon->sellt]->symbol;
	Monitor *m;
	Client *c;
	int i, fresh = 0;

	if (!state) {
		state = XInternAtom(dpy, "_DEVOS_BAR_STATE", False);
		layout = XInternAtom(dpy, "_DEVOS_LAYOUT", False);
	}
	for (m = mons; m; m = m->next) {
		for (i = 0; i < nhidden && hidden[i] != m->barwin; i++);
		if (i < nhidden)
			continue;
		XUnmapWindow(dpy, m->barwin);
		if (nhidden < (int)LENGTH(hidden))
			hidden[nhidden++] = m->barwin;
		fresh = 1;
	}
	if (fresh && bh != barheight) {
		bh = barheight;
		for (m = mons; m; m = m->next)
			updatebarpos(m);
		arrange(NULL);
	}
	for (c = selmon->clients; c; c = c->next) {
		/* a window on every tag, like the dashboard, occupies none of them;
		 * the hidden tags (the console's, the minimized) aren't shown */
		if ((c->tags & TAGMASK) == TAGMASK)
			continue;
		v[1] |= c->tags & TAGMASK;
		if (c->isurgent)
			v[2] |= c->tags & TAGMASK;
		if (ISVISIBLE(c) && c->isfullscreen)
			v[4] = 1;
	}
	if (memcmp(v, last, sizeof v)) {
		XChangeProperty(dpy, root, state, XA_CARDINAL, 32, PropModeReplace,
			(unsigned char *)v, LENGTH(v));
		memcpy(last, v, sizeof v);
	}
	if (strcmp(sym, lastlayout)) {
		XChangeProperty(dpy, root, layout, XInternAtom(dpy, "UTF8_STRING", False), 8,
			PropModeReplace, (unsigned char *)sym, strlen(sym));
		snprintf(lastlayout, sizeof lastlayout, "%s", sym);
	}
}

static void
ewmhevent(XEvent *e)
{
	if (ewmhnext[e->type])
		ewmhnext[e->type](e);
	syncewmh();
	syncbar();
}

/* Web apps (devos-webapp's --app windows, whose instance is the site, and
 * installed ones, crx_…) are drawn without a border, like a native app's
 * content edge to edge. The browser's own windows keep theirs: their instance
 * is the browser's name, the class's in lower case (followed by the profile's
 * folder when it runs with --user-data-dir). */
static const char *webappclasses[] = { "Brave-browser", "Chromium", "Google-chrome" };

static int
iswebapp(Client *c)
{
	XClassHint ch = { NULL, NULL };
	size_t i;
	int found = 0;

	if (!XGetClassHint(dpy, c->win, &ch))
		return 0;
	if (ch.res_class && ch.res_name)
		for (i = 0; i < LENGTH(webappclasses) && !found; i++)
			found = !strcmp(ch.res_class, webappclasses[i])
				&& strncasecmp(ch.res_name, ch.res_class, strlen(ch.res_class));
	XFree(ch.res_class);
	XFree(ch.res_name);
	return found;
}

static void
unframe(Client *c)
{
	c->bw = c->oldbw = 0;
	resizeclient(c, c->x, c->y, c->w, c->h);
	arrange(c->mon);
}

/* A console window that has just appeared drops down in place, instead of
 * floating wherever it asked to be. Wraps dwm's map handler, as setuphooks()
 * above wraps its property handler. */
static void
consolemaprequest(XEvent *e)
{
	Window w = e->xmaprequest.window;
	Client *c;

	maprequest(e);
	if ((c = wintoclient(w)) && c == findconsole())
		showconsole(c);
	else if (c) {
		wmatoms();
		if (hasnetstate(w, netsticky)) {
			c->tags = TAGMASK;
			arrange(c->mon);
		}
		if (isoverview(c))
			fitoverview(c);
		else if (iswebapp(c))
			unframe(c);
	}
}

/* commands. The launcher, terminal and menus go through devos-ui: the menus
 * and launcher are devos-menu (Omarchy's), the terminal Alacritty, themed. */
static char dmenumon[2] = "0"; /* component of dmenucmd, manipulated in spawn() */
static const char *dmenucmd[]   = { "devos-ui", "run", NULL };
static const char *appscmd[]    = { "devos-dwm-dock", "apps", NULL };
static const char *termcmd[]    = { "devos-ui", "term", NULL };
static const char *browsercmd[] = { "brave", NULL };
static const char *privatecmd[] = { "brave", "--incognito", NULL };
static const char *filescmd[]   = { "devos-files", NULL };
static const char *editorcmd[]  = { "devos-ui", "term", "", "nvim", NULL };
static const char *powercmd[]   = { "devos-dwm-menu", "system", NULL }; /* Omarchy's menu at System */
static const char *dashcmd[]    = { "devos-dashboard", NULL }; /* Mission Control */
static const char *calccmd[]    = { "devos-ui", "term", "devos-calc", "qalc", NULL };

/* wifi toggle – shows current network and toggles the connection */
static const char *wificmd[] = { "sh", "-c",
    "nmcli -t -f active,ssid dev wifi 2>/dev/null | head -n1 | "
    "awk -F' ' '{print $2}' | "
    "xargs -I{} sh -c 'nmcli dev wifi connect \"{}\" password $(xdotool getwindowname --classname \"Alacritty\" 2>/dev/null || echo \"off\")'",
    NULL };

/* volume up */
static const char *volupcmd[] = { "wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "5%+", NULL };

/* battery status (read-only query) */
static const char *batterycmd[] = { "cat", "/sys/class/power_supply/BAT0/capacity", NULL };

/* Each shows the new level on the OSD (osd/devos-osd), as Omarchy's do. */
#define KBD_LIGHT "devos-brightness keyboard "
#define SCREEN    "devos-brightness display "
#define VOLUME    "devos-volume "

static const Key keys[] = {
	/* modifier                  key                       function          argument */

	/* Menus: Super + Space runs any command, with Alt it opens the app grid */
	{ MODKEY,                    XK_space,                 spawn,            {.v = dmenucmd} },
	{ MODKEY|ALT,                XK_space,                 spawn,            {.v = appscmd} },
	{ MODKEY,                    XK_Escape,                spawn,            {.v = powercmd} },
	/* Mission Control: the dashboard, on the MacBook's F3 (without Fn) */
	{ 0,                         XF86XK_LaunchA,           spawn,            {.v = dashcmd} },

	/* Apps */
	{ MODKEY,                    XK_Return,                spawn,            {.v = termcmd} },
	{ MODKEY|SHIFT,              XK_Return,                spawn,            {.v = browsercmd} },
	{ MODKEY|SHIFT,              XK_b,                     spawn,            {.v = browsercmd} },
	{ MODKEY|SHIFT|ALT,          XK_b,                     spawn,            {.v = privatecmd} },
	{ MODKEY|SHIFT,              XK_f,                     spawn,            {.v = filescmd} },
	{ MODKEY|SHIFT,              XK_n,                     spawn,            {.v = editorcmd} },
	{ MODKEY|SHIFT,              XK_q,                     spawn,            {.v = calccmd} },

	/* AI: the default agent in a window, or dropped down as a console */
	{ MODKEY|SHIFT|CTRL,         XK_a,                     spawn,            SHCMD("devos-agent launch") },
	{ MODKEY,                    XK_grave,                 toggleconsole,    {0} },
	{ MODKEY|CTRL|ALT,           XK_a,                     spawn,            SHCMD("devos-ask") },
	{ ALT,                       XK_space,                 spawn,            SHCMD("devos-dictate toggle") },
	{ 0,                         XF86XK_Calculator,        spawn,            {.v = calccmd} },

	/* Universal clipboard on the Command key, and its history */
	{ MODKEY,                    XK_c,                     spawn,            SHCMD("devos-dwm-clipboard copy") },
	{ MODKEY,                    XK_v,                     spawn,            SHCMD("devos-dwm-clipboard paste") },
	{ MODKEY,                    XK_x,                     spawn,            SHCMD("devos-dwm-clipboard cut") },
	{ MODKEY,                    XK_a,                     spawn,            SHCMD("devos-dwm-clipboard all") },
	{ MODKEY|CTRL,               XK_v,                     spawn,            SHCMD("devos-dwm-clipboard history") },

	/* Panels and system menus */
	{ MODKEY|CTRL,               XK_c,                     spawn,            SHCMD("devos-dwm-capture menu") },
	{ MODKEY|CTRL,               XK_o,                     spawn,            SHCMD("devos-dwm-toggle menu") },
	{ MODKEY|CTRL,               XK_e,                     spawn,            SHCMD("devos-emoji") },      /* Omarchy's emoji picker */
	{ MODKEY|CTRL,               XK_d,                     spawn,            SHCMD("devos-panel display") }, /* Omarchy's display panel */
	{ MODKEY|CTRL,               XK_i,                     spawn,            SHCMD("devos-dwm-toggle idle") },
	{ MODKEY|CTRL,               XK_space,                 spawn,            SHCMD("devos-background menu") },
	{ MODKEY|CTRL,               XK_t,                     spawn,            SHCMD("devos-theme menu") },
	{ MODKEY|SHIFT|CTRL,         XK_space,                 spawn,            SHCMD("devos-theme menu") },
	{ MODKEY|CTRL,               XK_w,                     spawn,            SHCMD("devos-background menu") },
	{ MODKEY|CTRL,               XK_b,                     togglebar,        {0} },

	/* Capture: Print takes a region, Alt + Print records one (again to stop).
	 * The MacBook has no Print key, so Super + Ctrl + Alt + C does it too. */
	{ 0,                         XK_Print,                 spawn,            SHCMD("devos-dwm-capture screenshot") },
	{ MODKEY|CTRL|ALT,           XK_c,                     spawn,            SHCMD("devos-dwm-capture screenshot") },
	{ ALT,                       XK_Print,                 spawn,            SHCMD("devos-dwm-capture record") },
	{ MODKEY|SHIFT|CTRL|ALT,     XK_c,                     spawn,            SHCMD("devos-dwm-capture record-silent") },
	{ MODKEY,                    XK_Print,                 spawn,            SHCMD("devos-dwm-capture color") },
	{ MODKEY|CTRL,               XK_Print,                 spawn,            SHCMD("devos-dwm-capture text") },

	/* Notifications */
	{ MODKEY,                    XK_comma,                 spawn,            SHCMD("devos-notify invoke") },     /* its action, or its app */
	{ MODKEY|ALT,                XK_comma,                 spawn,            SHCMD("devos-notify dismiss") },
	{ MODKEY|SHIFT,              XK_comma,                 spawn,            SHCMD("devos-notify dismiss-all") },
	{ MODKEY|SHIFT|ALT,          XK_comma,                 spawn,            SHCMD("devos-notify history") },    /* the last few closed */
	{ MODKEY|CTRL,               XK_comma,                 spawn,            SHCMD("devos-notify keyboard") },   /* work the cards from the keys */
	{ MODKEY|CTRL|ALT,           XK_comma,                 spawn,            SHCMD("devos-dwm-toggle silence") },

	/* Windows */
	{ MODKEY,                    XK_w,                     killclient,       {0} },
	{ MODKEY,                    XK_q,                     killclient,       {0} },
	{ MODKEY,                    XK_t,                     togglefloating,   {0} },
	{ MODKEY,                    XK_f,                     togglefullscreen, {0} },
	{ MODKEY,                    XK_j,                     zoom,             {0} }, /* swap with the main window */
	{ MODKEY,                    XK_Left,                  focusstack,       {.i = -1} },
	{ MODKEY,                    XK_Up,                    focusstack,       {.i = -1} },
	{ MODKEY,                    XK_Right,                 focusstack,       {.i = +1} },
	{ MODKEY,                    XK_Down,                  focusstack,       {.i = +1} },
	{ ALT,                       XK_Tab,                   focusstack,       {.i = +1} },
	{ ALT|SHIFT,                 XK_Tab,                   focusstack,       {.i = -1} },

	/* Sizes: Super + minus / equal resize the main area, Shift changes how
	 * many windows share it. Alt makes the step smaller. */
	{ MODKEY,                    XK_minus,                 setmfact,         {.f = -0.05} },
	{ MODKEY,                    XK_equal,                 setmfact,         {.f = +0.05} },
	{ MODKEY|ALT,                XK_minus,                 setmfact,         {.f = -0.01} },
	{ MODKEY|ALT,                XK_equal,                 setmfact,         {.f = +0.01} },
	{ MODKEY|SHIFT,              XK_minus,                 incnmaster,       {.i = -1} },
	{ MODKEY|SHIFT,              XK_equal,                 incnmaster,       {.i = +1} },

	/* Layouts */
	{ MODKEY,                    XK_l,                     cyclelayout,      {.i = +1} },
	{ MODKEY|ALT,                XK_l,                     cyclelayout,      {.i = -1} },
	{ MODKEY|SHIFT,              XK_BackSpace,             togglegaps,       {0} },

	/* Tags */
	{ MODKEY,                    XK_Tab,                   shiftview,        {.i = +1} },
	{ MODKEY|SHIFT,              XK_Tab,                   shiftview,        {.i = -1} },
	{ MODKEY|CTRL,               XK_Tab,                   view,             {0} }, /* former tag */
	{ MODKEY,                    XK_0,                     view,             {.ui = ~0} }, /* every tag */
	{ MODKEY|SHIFT,              XK_0,                     tag,              {.ui = ~0} }, /* window on every tag */
	TAGKEYS(                     XK_1,                     0)
	TAGKEYS(                     XK_2,                     1)
	TAGKEYS(                     XK_3,                     2)
	TAGKEYS(                     XK_4,                     3)
	TAGKEYS(                     XK_5,                     4)
	TAGKEYS(                     XK_6,                     5)
	TAGKEYS(                     XK_7,                     6)
	TAGKEYS(                     XK_8,                     7)
	TAGKEYS(                     XK_9,                     8)

	/* Monitors */
	{ CTRL|ALT,                  XK_Tab,                   focusmon,         {.i = +1} },
	{ CTRL|ALT|SHIFT,            XK_Tab,                   focusmon,         {.i = -1} },
	{ MODKEY|SHIFT|CTRL,         XK_Left,                  tagmon,           {.i = -1} },
	{ MODKEY|SHIFT|CTRL,         XK_Right,                 tagmon,           {.i = +1} },

	/* Volume, brightness and keyboard backlight. Shift goes to the end of the
	 * range, Alt takes a smaller step, and Ctrl with the screen keys drives the
	 * keyboard backlight, as in Omarchy. */
	{ 0,                         XF86XK_AudioRaiseVolume,  spawn, SHCMD(VOLUME "+5") },
	{ 0,                         XF86XK_AudioLowerVolume,  spawn, SHCMD(VOLUME "-5") },
	{ ALT,                       XF86XK_AudioRaiseVolume,  spawn, SHCMD(VOLUME "+1") },
	{ ALT,                       XF86XK_AudioLowerVolume,  spawn, SHCMD(VOLUME "-1") },

	/* Status segments: Super+W toggles Wi‑Fi, Super+B shows battery level */
	{ MODKEY,                    XK_w,                     spawn,            {.v = wificmd} },
	{ MODKEY,                    XK_b,                     spawn,            {.v = batterycmd} },
	{ 0,                         XF86XK_AudioMute,         spawn, SHCMD(VOLUME "mute-toggle") },
	{ 0,                         XF86XK_AudioMicMute,      spawn, SHCMD("devos-mic-mute") },
	{ 0,                         XF86XK_MonBrightnessUp,   spawn, SHCMD(SCREEN "5%+") },
	{ 0,                         XF86XK_MonBrightnessDown, spawn, SHCMD(SCREEN "5%-") },
	{ SHIFT,                     XF86XK_MonBrightnessUp,   spawn, SHCMD(SCREEN "100%") },
	{ SHIFT,                     XF86XK_MonBrightnessDown, spawn, SHCMD(SCREEN "1%") },
	{ ALT,                       XF86XK_MonBrightnessUp,   spawn, SHCMD(SCREEN "1%+") },
	{ ALT,                       XF86XK_MonBrightnessDown, spawn, SHCMD(SCREEN "1%-") },
	{ 0,                         XF86XK_KbdBrightnessUp,   spawn, SHCMD(KBD_LIGHT "10%+") },
	{ 0,                         XF86XK_KbdBrightnessDown, spawn, SHCMD(KBD_LIGHT "10%-") },
	{ CTRL,                      XF86XK_MonBrightnessUp,   spawn, SHCMD(KBD_LIGHT "10%+") },
	{ CTRL,                      XF86XK_MonBrightnessDown, spawn, SHCMD(KBD_LIGHT "10%-") },

	/* Media */
	{ 0,                         XF86XK_AudioPlay,         spawn, SHCMD("devos-media play-pause") },
	{ 0,                         XF86XK_AudioPause,        spawn, SHCMD("devos-media play-pause") },
	{ 0,                         XF86XK_AudioNext,         spawn, SHCMD("devos-media next") },
	{ 0,                         XF86XK_AudioPrev,         spawn, SHCMD("devos-media previous") },
	{ 0,                         XF86XK_Eject,             spawn, SHCMD("eject") },

	/* Leaving: Ctrl + Alt + Backspace quits dwm at once, as X used to.
	 * Ctrl + Alt + F1-F12 switch consoles; X itself handles those. */
	{ CTRL|ALT,                  XK_BackSpace,             quit,             {0} },
};

/*
 * Click on a status-text segment. devos-dwm-status builds the bar text as
 *   " <wifi>  ·  <volume>  ·  <battery>  ·  <date> "
 * segments separated by the middle dot. Map each segment to a command:
 *   wifi    -> wificmd   (toggle Wi‑Fi)
 *   volume  -> volupcmd  (raise volume)
 *   battery -> batterycmd (show level)
 *   date    -> powercmd  (open system menu / log out)
 */
static void
statusclick(const Arg *arg)
{
    Window root_ret, child_ret;
    int rx, ry, wx, wy;
    unsigned int mask;
    char buf[256];
    int start, off, len, i, w, idx, section = 0;

    if (!selmon || !stext[0])
        return;
    if (!XQueryPointer(dpy, selmon->barwin, &root_ret, &child_ret,
                       &rx, &ry, &wx, &wy, &mask))
        return;

    /* The status text starts at the bar's right edge minus its rendered width. */
    start = selmon->ww - (int)TEXTW(stext);
    off = wx - start;
    if (off < 0)
        return;

    snprintf(buf, sizeof buf, "%s", stext);
    len = strlen(buf);

    /* Find the first character whose rendered prefix width exceeds off. */
    for (i = 0; i < len; i++) {
        char save = buf[i];
        buf[i] = '\0';
        w = (int)TEXTW(buf);
        buf[i] = save;
        if (off < w)
            break;
    }
    idx = i;

    /* Count middle-dot separators before idx to find which segment was hit. */
    for (i = 0; i + 1 < len && i < idx; i++)
        if ((unsigned char)buf[i] == 0xc2 && (unsigned char)buf[i + 1] == 0xb7)
            section++;

    switch (section) {
    case 0:
        spawn(&(Arg){ .v = wificmd });
        break;
    case 1:
        spawn(&(Arg){ .v = volupcmd });
        break;
    case 2:
        spawn(&(Arg){ .v = batterycmd });
        break;
    default:
        spawn(&(Arg){ .v = powercmd });
        break;
    }
}

/* button definitions */
/* click can be ClkTagBar, ClkLtSymbol, ClkStatusText, ClkWinTitle, ClkClientWin, or ClkRootWin */
static const Button buttons[] = {
	/* click                event mask      button          function        argument */
	{ ClkLtSymbol,          0,              Button1,        cyclelayout,    {.i = +1} },
	{ ClkLtSymbol,          0,              Button3,        cyclelayout,    {.i = -1} },
	{ ClkWinTitle,          0,              Button2,        zoom,           {0} },
	{ ClkStatusText,        0,              Button1,        statusclick,    {0} },
	{ ClkClientWin,         MODKEY,         Button1,        movemouse,      {0} },
	{ ClkClientWin,         MODKEY,         Button2,        togglefloating, {0} },
	{ ClkClientWin,         MODKEY,         Button3,        resizemouse,    {0} },
	{ ClkTagBar,            0,              Button1,        view,           {0} },
	{ ClkTagBar,            0,              Button3,        toggleview,     {0} },
	{ ClkTagBar,            MODKEY,         Button1,        tag,            {0} },
	{ ClkTagBar,            MODKEY,         Button3,        toggletag,      {0} },
	/* Scrolling with Super held, or over the tags, steps through the tags */
	{ ClkClientWin,         MODKEY,         Button4,        shiftview,      {.i = -1} },
	{ ClkClientWin,         MODKEY,         Button5,        shiftview,      {.i = +1} },
	{ ClkRootWin,           MODKEY,         Button4,        shiftview,      {.i = -1} },
	{ ClkRootWin,           MODKEY,         Button5,        shiftview,      {.i = +1} },
	{ ClkTagBar,            0,              Button4,        shiftview,      {.i = -1} },
	{ ClkTagBar,            0,              Button5,        shiftview,      {.i = +1} },
};
