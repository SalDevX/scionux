/* devos: dwm on X11, with Omarchy's hotkeys and layouts.
 * Everything devos adds lives in this file; dwm.c is upstream's, untouched. */

#include <limits.h>
#include <X11/XF86keysym.h>

/* appearance */
static const unsigned int borderpx  = 2;        /* border pixel of windows */
static const unsigned int snap      = 32;       /* snap pixel */
static const int showbar            = 1;        /* 0 means no bar */
static const int topbar             = 1;        /* 0 means bottom bar */
static int barheight                = 26;       /* bar/devos-bar's height, which dwm keeps free; at text size 12, scaled at start as the bar does (dv_px) */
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

/* Zones: a layout drawn in Mission Control's Layout mode (devos-mission).
 * Each tag has its own set of zones, boxes in ten-thousandths of the area
 * inside the gaps, which Mission Control writes to the root as _DEVOS_ZONES
 * (CARDINALs: for each of the nine tags, a count and then x, y, width and
 * height per zone) and saves for the next login. A window's _DEVOS_ZONE
 * (CARDINAL) says which zone it goes in. Windows without one fill the empty
 * zones in order, then share the largest; windows sharing a zone split it
 * along its longer side. A tag nobody drew uses a main area and two stacked. */
#define MAXZONES 16
static long zonetab[LENGTH(tags)][1 + 4 * MAXZONES];
static int zonesread;
static Atom zonesatom, zoneatom;

static void
zoneatoms(void)
{
	if (zonesatom)
		return;
	zonesatom = XInternAtom(dpy, "_DEVOS_ZONES", False);
	zoneatom = XInternAtom(dpy, "_DEVOS_ZONE", False);
}

static void
readzones(void)
{
	Atom real;
	int format, t, k;
	unsigned long n = 0, extra, i = 0;
	long *v = NULL, cnt;

	zoneatoms();
	memset(zonetab, 0, sizeof zonetab);
	if (XGetWindowProperty(dpy, root, zonesatom, 0L, LENGTH(tags) * (1 + 4 * MAXZONES), False,
		XA_CARDINAL, &real, &format, &n, &extra, (unsigned char **)&v) == Success && v) {
		for (t = 0; t < (int)LENGTH(tags) && i < n; t++) {
			cnt = v[i++];
			if (cnt < 0 || cnt > MAXZONES || i + 4 * cnt > n)
				break;
			zonetab[t][0] = cnt;
			for (k = 0; k < 4 * cnt; k++, i++)   /* MAX and MIN read twice */
				zonetab[t][1 + k] = MAX(0, MIN(10000, v[i]));
		}
		XFree(v);
	}
	zonesread = 1;
}

static long
clientzone(Client *c)
{
	Atom real;
	int format;
	unsigned long n = 0, extra;
	long *v = NULL, z = -1;

	zoneatoms();
	if (XGetWindowProperty(dpy, c->win, zoneatom, 0L, 1L, False, XA_CARDINAL, &real, &format,
		&n, &extra, (unsigned char **)&v) == Success && v) {
		if (n == 1)
			z = (long)(int)(unsigned int)*v;
		XFree(v);
	}
	return z;
}

static void
zones(Monitor *m)
{
	static const long fallback[] = { 3, 0, 0, 6000, 10000, 6000, 0, 4000, 5000, 6000, 5000, 4000, 5000 };
	int g = gaps ? gappx : 0, n = 0, nz, i, z, big = 0, cnt[MAXZONES] = { 0 }, at[MAXZONES] = { 0 };
	int ax = m->wx + g, ay = m->wy + g, aw = m->ww - 2 * g, ah = m->wh - 2 * g;
	int x0, y0, x1, y1, w, h, pw, ph;
	int want[256];
	unsigned int tag = 0, ts = m->tagset[m->seltags];
	const long *tab, *r;
	Client *c;

	if (!zonesread)
		readzones();
	while (tag < LENGTH(tags) - 1 && !(ts & 1u << tag))
		tag++;
	tab = zonetab[tag][0] ? zonetab[tag] : fallback;
	nz = (int)tab[0];
	for (z = 1; z < nz; z++)
		if (tab[1 + 4 * z + 2] * tab[1 + 4 * z + 3] > tab[1 + 4 * big + 2] * tab[1 + 4 * big + 3])
			big = z;
	for (c = nexttiled(m->clients); c && n < (int)LENGTH(want); c = nexttiled(c->next), n++) {
		z = (int)clientzone(c);
		want[n] = z >= 0 && z < nz ? z : -1;
		if (want[n] >= 0)
			cnt[want[n]]++;
	}
	for (i = 0; i < n; i++)
		if (want[i] < 0) {
			for (z = 0; z < nz && cnt[z]; z++);
			want[i] = z < nz ? z : big;
			cnt[want[i]]++;
		}
	for (c = nexttiled(m->clients), i = 0; c && i < n; c = nexttiled(c->next), i++) {
		z = want[i];
		r = &tab[1 + 4 * z];
		x0 = ax + (int)((long long)aw * r[0] / 10000);
		x1 = ax + (int)((long long)aw * (r[0] + r[2]) / 10000);
		y0 = ay + (int)((long long)ah * r[1] / 10000);
		y1 = ay + (int)((long long)ah * (r[1] + r[3]) / 10000);
		if (r[0] > 0)
			x0 += (g + 1) / 2;
		if (r[0] + r[2] < 10000)
			x1 -= g / 2;
		if (r[1] > 0)
			y0 += (g + 1) / 2;
		if (r[1] + r[3] < 10000)
			y1 -= g / 2;
		w = MAX(1, x1 - x0);
		h = MAX(1, y1 - y0);
		/* sharing: side by side in a wide zone, stacked in a tall one */
		if (w >= h) {
			pw = (w - g * (cnt[z] - 1)) / cnt[z];
			place(c, x0 + at[z] * (pw + g), y0, at[z] == cnt[z] - 1 ? x0 + w - (x0 + at[z] * (pw + g)) : pw, h);
		} else {
			ph = (h - g * (cnt[z] - 1)) / cnt[z];
			place(c, x0, y0 + at[z] * (ph + g), w, at[z] == cnt[z] - 1 ? y0 + h - (y0 + at[z] * (ph + g)) : ph);
		}
		at[z]++;
	}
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
	{ "[#]",      zones },       /* drawn in Mission Control's Layout mode */
	{ "><>",      NULL },        /* no layout function means floating behavior */
};

/* Each tag keeps its own layout, as Omarchy's workspaces do; dwm alone has
 * one a monitor. A tag starts in the first, dwindle. The tag a layout belongs
 * to is the lowest in view. viewtag() puts the next tag's layout in place
 * before view() arranges, so windows move once; synctaglayout(), after every
 * event, keeps the layout of the tag in view and catches the other ways a tag
 * comes into view. They are kept in ~/.local/state/devos/layouts, a symbol a
 * tag, for the next login. */
static const Layout *taglt[LENGTH(tags)];
static int ltag = -1;

static int
lowesttag(unsigned int ts)
{
	int i = 0;

	while (i < (int)LENGTH(tags) - 1 && !(ts & 1u << i))
		i++;
	return i;
}

static const Layout *
layoutfor(int t)
{
	return taglt[t] ? taglt[t] : &layouts[0];
}

static char *
taglayoutfile(void)
{
	static char path[4096];
	const char *s = getenv("XDG_STATE_HOME"), *h = getenv("HOME");

	if (s && *s)
		snprintf(path, sizeof path, "%s/devos/layouts", s);
	else
		snprintf(path, sizeof path, "%s/.local/state/devos/layouts", h ? h : ".");
	return path;
}

static void
loadtaglayouts(void)
{
	FILE *f = fopen(taglayoutfile(), "r");
	char sym[16];
	unsigned int t, i;

	for (t = 0; f && t < LENGTH(tags) && fscanf(f, "%15s", sym) == 1; t++)
		for (i = 0; i < LENGTH(layouts); i++)
			if (!strcmp(sym, layouts[i].symbol))
				taglt[t] = &layouts[i];
	if (f)
		fclose(f);
}

static void
savetaglayouts(void)
{
	FILE *f = fopen(taglayoutfile(), "w");
	unsigned int t;

	if (!f)
		return;
	for (t = 0; t < LENGTH(tags); t++)
		fprintf(f, "%s%c", layoutfor(t)->symbol, t + 1 < LENGTH(tags) ? ' ' : '\n');
	fclose(f);
}

/* The layout tag t keeps, made the monitor's without arranging. */
static void
puttaglayout(int t)
{
	const Layout *l = layoutfor(t);

	if (l != selmon->lt[selmon->sellt]) {
		selmon->sellt ^= 1;
		selmon->lt[selmon->sellt] = (Layout *)l;
	}
	ltag = t;
}

static void
synctaglayout(void)
{
	int t = lowesttag(selmon->tagset[selmon->seltags]);
	const Layout *l = selmon->lt[selmon->sellt];
	Arg a;

	if (ltag < 0) {   /* the first event: the layouts kept from last time */
		loadtaglayouts();
		ltag = t;
		if (layoutfor(t) != l) {
			a.v = layoutfor(t);
			setlayout(&a);
		}
		return;
	}
	if (t != ltag) {   /* in view some other way than viewtag() */
		ltag = t;
		if (layoutfor(t) != l) {
			a.v = layoutfor(t);
			setlayout(&a);
		}
		return;
	}
	if (layoutfor(t) != l) {
		taglt[t] = l;
		savetaglayouts();
	}
}

/* view(), with the tag's own layout. */
static void
viewtag(const Arg *arg)
{
	unsigned int ts = arg->ui & TAGMASK ? arg->ui & TAGMASK : selmon->tagset[selmon->seltags ^ 1];

	if (ts != selmon->tagset[selmon->seltags])
		puttaglayout(lowesttag(ts));
	view(arg);
}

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

/* The display panel's text size: the bar is that much taller (lib/draw.c's
 * dv_px, which dwm doesn't link). At start from DEVOS_TEXTSIZE, which
 * devos-dwm-session exports; then live from the root's _DEVOS_TEXTSIZE,
 * which the panel sets as its slider moves: the room kept for the bar
 * changes at once, and programs started after get the new size. */
static Atom textsizeatom;

static void
scalebar(int t)
{
	char v[8];

	if (t < 9 || t > 20)
		t = 12;
	barheight = (26 * t + 6) / 12;
	snprintf(v, sizeof v, "%d", t);
	setenv("DEVOS_TEXTSIZE", v, 1);
}

static void
textsizechanged(void)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = NULL;
	Monitor *m;
	Client *c;
	int t = 0;

	if (XGetWindowProperty(dpy, root, textsizeatom, 0, 1, False, XA_CARDINAL,
		&type, &format, &n, &after, &data) == Success && data) {
		if (n == 1 && format == 32)
			t = (int)*(long *)data;
		XFree(data);
	}
	if (t < 9 || t > 20)
		return;
	scalebar(t);
	if (bh == barheight)
		return;
	bh = barheight;
	for (m = mons; m; m = m->next) {
		updatebarpos(m);
		/* a floating window's top stays out from under the taller bar */
		for (c = m->clients; c; c = c->next)
			if ((c->isfloating || !m->lt[m->sellt]->arrange) && ISVISIBLE(c)
				&& !c->isfullscreen && c->y < m->wy)
				resize(c, c->x, m->wy, c->w, c->h, 0);
	}
	arrange(NULL);
}

static void
themepropertynotify(XEvent *e)
{
	XPropertyEvent *ev = &e->xproperty;

	if (!themeatom)
		themeatom = XInternAtom(dpy, "_DEVOS_THEME", False);
	if (!textsizeatom)
		textsizeatom = XInternAtom(dpy, "_DEVOS_TEXTSIZE", False);
	if (ev->window == root && ev->atom == themeatom) {
		reloadtheme();
		return;
	}
	if (ev->window == root && ev->atom == textsizeatom) {
		textsizechanged();
		return;
	}
	zoneatoms();
	if (ev->window == root && ev->atom == zonesatom) {
		readzones();
		arrange(NULL);
		return;
	}
	if (ev->atom == zoneatom) {
		Client *c = wintoclient(ev->window);

		if (c && c->mon->lt[c->mon->sellt]->arrange == zones)
			arrange(c->mon);
		return;
	}
	propertynotify(e);
}

/* Resizing from any edge or corner. dwm's own resizemouse() only moves the
 * bottom right corner, warping the pointer there. Here:
 *   - Super + right drag takes the edge or corner nearest the pointer (the
 *     window in thirds; from the middle, the nearest corner), as Omarchy's
 *     Super + right drag does, without moving the pointer.
 *   - A plain left drag within bordergrab px outside a window's edge, in the
 *     gap (which is the root window), is Omarchy's resize_on_border with its
 *     extend_border_grab_area of 8. On a floating window (or in the floating
 *     layout) it takes that edge, near a corner the corner; on the edge
 *     between dwindle's or tile's main window and the rest it moves that
 *     split (mfact). Other tiled edges do nothing: they belong to the layout.
 *     The pointer turns into the matching arrow over a place that resizes.
 * The opposite edges stay where they are, size hints included. */
static const int bordergrab = 8;    /* px outside a window's edge that take it */
static const int cornergrab = 24;   /* px along an edge from a corner that make it the corner */

enum { EdgeL = 1, EdgeR = 2, EdgeT = 4, EdgeB = 8, EdgeSplit = 16 };

static Cursor
edgecursor(int edges)
{
	static Cursor cur[17];
	static const unsigned int shape[17] = {
		[EdgeL] = XC_left_side, [EdgeR] = XC_right_side,
		[EdgeT] = XC_top_side, [EdgeB] = XC_bottom_side,
		[EdgeL|EdgeT] = XC_top_left_corner, [EdgeR|EdgeT] = XC_top_right_corner,
		[EdgeL|EdgeB] = XC_bottom_left_corner, [EdgeR|EdgeB] = XC_bottom_right_corner,
		[EdgeSplit] = XC_sb_h_double_arrow,
	};

	if (edges <= 0 || edges > 16 || !shape[edges])
		return cursor[CurNormal]->cursor;
	if (!cur[edges])
		cur[edges] = XCreateFontCursor(dpy, shape[edges]);
	return cur[edges];
}

static int
floatlike(Client *c)
{
	return c->isfloating || !c->mon->lt[c->mon->sellt]->arrange;
}

/* The split between the main window and the rest, in dwindle and tile:
 * whether c's edge on that side is it. */
static int
ismainsplit(Client *c, int edges)
{
	Monitor *m = c->mon;
	Client *main = nexttiled(m->clients);
	void (*arr)(Monitor *) = m->lt[m->sellt]->arrange;
	int g = gaps ? gappx : 0;

	if (floatlike(c) || (arr != dwindle && arr != tilegaps) || !main || tiledcount(m) < 2 || !m->nmaster)
		return 0;
	if (c == main)
		return edges == EdgeR;
	return edges == EdgeL && abs(c->x - (main->x + WIDTH(main) + g)) <= 2;
}

/* What a press at (x, y) on the root, in a gap, would resize: the main
 * split, from the windows either side of it. Floating windows have their
 * own handles (below), since another window, not a gap, is usually under
 * their edges. */
static Client *
edgeat(int x, int y, int *edges)
{
	Client *c;
	int e, l, r, t, b;

	*edges = 0;
	for (c = selmon->clients; c; c = c->next) {
		if (!ISVISIBLE(c) || c->isfullscreen || floatlike(c))
			continue;
		l = c->x;
		t = c->y;
		r = c->x + WIDTH(c);
		b = c->y + HEIGHT(c);
		if (y < t || y >= b)
			continue;
		e = x < l && x >= l - bordergrab ? EdgeL : x >= r && x < r + bordergrab ? EdgeR : 0;
		if (e && ismainsplit(c, e)) {
			*edges = EdgeSplit;
			return c;
		}
	}
	return NULL;
}

/* Handles: around each floating window on screen, twelve input-only windows
 * bordergrab px wide just outside its edges (each edge's middle, and each
 * corner as two pieces cornergrab px along its edges), stacked right above
 * it, each with its arrow. They take a press beside a window that has
 * another window under it, and draw nothing. synchandles() keeps them in
 * place after every event dwm handles. */
#define NHANDLE 12
#define MAXHANDLED 64
static struct {
	Window client, h[NHANDLE];
	int x, y, w, hgt, shown;
} handled[MAXHANDLED];
static int nhandled;
static const int handleedge[NHANDLE] = {
	EdgeT, EdgeB, EdgeL, EdgeR,
	EdgeT|EdgeL, EdgeT|EdgeL, EdgeT|EdgeR, EdgeT|EdgeR,
	EdgeB|EdgeL, EdgeB|EdgeL, EdgeB|EdgeR, EdgeB|EdgeR,
};

static int
handleof(Window w, Client **c)
{
	int i, k;

	for (i = 0; i < nhandled; i++)
		for (k = 0; k < NHANDLE; k++)
			if (handled[i].h[k] == w) {
				*c = wintoclient(handled[i].client);
				return handleedge[k];
			}
	return 0;
}

static void
handlebox(int k, int X, int Y, int W, int H, int *x, int *y, int *w, int *h)
{
	int g = bordergrab, kw = MIN(cornergrab, W / 2), kh = MIN(cornergrab, H / 2);

	switch (k) {
	case 0: *x = X + kw; *y = Y - g; *w = W - 2 * kw; *h = g; break;       /* top */
	case 1: *x = X + kw; *y = Y + H; *w = W - 2 * kw; *h = g; break;       /* bottom */
	case 2: *x = X - g; *y = Y + kh; *w = g; *h = H - 2 * kh; break;       /* left */
	case 3: *x = X + W; *y = Y + kh; *w = g; *h = H - 2 * kh; break;       /* right */
	case 4: *x = X - g; *y = Y - g; *w = g + kw; *h = g; break;            /* top left, along the top */
	case 5: *x = X - g; *y = Y; *w = g; *h = kh; break;                    /* and along the left */
	case 6: *x = X + W - kw; *y = Y - g; *w = kw + g; *h = g; break;       /* top right */
	case 7: *x = X + W; *y = Y; *w = g; *h = kh; break;
	case 8: *x = X - g; *y = Y + H; *w = g + kw; *h = g; break;            /* bottom left */
	case 9: *x = X - g; *y = Y + H - kh; *w = g; *h = kh; break;
	case 10: *x = X + W - kw; *y = Y + H; *w = kw + g; *h = g; break;      /* bottom right */
	case 11: *x = X + W; *y = Y + H - kh; *w = g; *h = kh; break;
	}
}

static void
hidehandles(int i)
{
	int k;

	if (!handled[i].shown)
		return;
	for (k = 0; k < NHANDLE; k++)
		XUnmapWindow(dpy, handled[i].h[k]);
	handled[i].shown = 0;
}

/* restack: put them above their windows again, after anything that may have
 * changed the stacking order */
static void
synchandles(int restack_)
{
	XSetWindowAttributes wa = { .override_redirect = True, .event_mask = ButtonPressMask };
	XWindowChanges wc;
	Monitor *m;
	Client *c;
	int i, k, x, y, w, h, want, moved;

	for (i = 0; i < nhandled; i++)   /* windows gone */
		if (!wintoclient(handled[i].client)) {
			for (k = 0; k < NHANDLE; k++)
				XDestroyWindow(dpy, handled[i].h[k]);
			handled[i--] = handled[--nhandled];
		}
	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next) {
			want = ISVISIBLE(c) && floatlike(c) && !c->isfullscreen;
			for (i = 0; i < nhandled && handled[i].client != c->win; i++);
			if (i == nhandled) {
				if (!want || nhandled == MAXHANDLED)
					continue;
				handled[nhandled].client = c->win;
				handled[nhandled].shown = 0;
				handled[nhandled].w = -1;
				for (k = 0; k < NHANDLE; k++) {
					wa.cursor = edgecursor(handleedge[k]);
					handled[nhandled].h[k] = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, 0, InputOnly,
						CopyFromParent, CWOverrideRedirect|CWEventMask|CWCursor, &wa);
				}
				nhandled++;
			}
			if (!want) {
				hidehandles(i);
				continue;
			}
			moved = handled[i].x != c->x || handled[i].y != c->y ||
			        handled[i].w != WIDTH(c) || handled[i].hgt != HEIGHT(c);
			if (!moved && !restack_ && handled[i].shown)
				continue;
			handled[i].x = c->x;
			handled[i].y = c->y;
			handled[i].w = WIDTH(c);
			handled[i].hgt = HEIGHT(c);
			wc.sibling = c->win;
			wc.stack_mode = Above;
			for (k = 0; k < NHANDLE; k++) {
				handlebox(k, c->x, c->y, WIDTH(c), HEIGHT(c), &x, &y, &w, &h);
				if (w <= 0 || h <= 0) {
					XUnmapWindow(dpy, handled[i].h[k]);
					continue;
				}
				wc.x = x;
				wc.y = y;
				wc.width = w;
				wc.height = h;
				XConfigureWindow(dpy, handled[i].h[k], CWX|CWY|CWWidth|CWHeight|CWSibling|CWStackMode, &wc);
				XMapWindow(dpy, handled[i].h[k]);
			}
			handled[i].shown = 1;
		}
}

/* Drags the main split to follow the pointer, as dwindle and tile use mfact. */
static void
dragsplit(Monitor *m)
{
	int g = gaps ? gappx : 0, x0 = m->wx + g, w = m->ww - 2 * g;
	Time lasttime = 0;
	XEvent ev;
	float f;

	if (XGrabPointer(dpy, root, False, MOUSEMASK, GrabModeAsync, GrabModeAsync,
		None, edgecursor(EdgeSplit), CurrentTime) != GrabSuccess)
		return;
	do {
		XMaskEvent(dpy, MOUSEMASK|ExposureMask|SubstructureRedirectMask, &ev);
		switch (ev.type) {
		case ConfigureRequest:
		case Expose:
		case MapRequest:
			handler[ev.type](&ev);
			break;
		case MotionNotify:
		case ButtonRelease:   /* where it ends, though motion was skipped */
			if (ev.type == MotionNotify && (ev.xmotion.time - lasttime) <= (1000 / refreshrate))
				continue;
			lasttime = ev.xmotion.time;
			f = (float)(ev.xmotion.x_root - x0 - g / 2) / MAX(1, w - g);
			m->mfact = MAX(0.05, MIN(0.95, f));   /* setmfact()'s range */
			arrange(m);
			break;
		}
	} while (ev.type != ButtonRelease);
	XUngrabPointer(dpy, CurrentTime);
	while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
}

/* Drags c's given edges, the opposite ones staying put. A tiled window
 * becomes floating once pulled past snap, as with dwm's resizemouse(). */
static void
dragedges(Client *c, int edges)
{
	int ox = c->x, oy = c->y, ow = c->w, oh = c->h, px, py, x, y, w, h;
	Time lasttime = 0;
	Monitor *m;
	XEvent ev;

	if (!getrootptr(&px, &py))
		return;
	if (XGrabPointer(dpy, root, False, MOUSEMASK, GrabModeAsync, GrabModeAsync,
		None, edgecursor(edges), CurrentTime) != GrabSuccess)
		return;
	do {
		XMaskEvent(dpy, MOUSEMASK|ExposureMask|SubstructureRedirectMask, &ev);
		switch (ev.type) {
		case ConfigureRequest:
		case Expose:
		case MapRequest:
			handler[ev.type](&ev);
			break;
		case MotionNotify:
		case ButtonRelease:   /* where it ends, though motion was skipped */
			if (ev.type == MotionNotify && (ev.xmotion.time - lasttime) <= (1000 / refreshrate))
				continue;
			lasttime = ev.xmotion.time;
			w = ow + (edges & EdgeR ? ev.xmotion.x_root - px : edges & EdgeL ? px - ev.xmotion.x_root : 0);
			h = oh + (edges & EdgeB ? ev.xmotion.y_root - py : edges & EdgeT ? py - ev.xmotion.y_root : 0);
			w = MAX(w, 1);
			h = MAX(h, 1);
			if (!floatlike(c)) {
				if (abs(w - ow) <= (int)snap && abs(h - oh) <= (int)snap)
					break;
				togglefloating(NULL);   /* c is selmon->sel: focused below */
				ox = c->x;
				oy = c->y;
			}
			x = ox;
			y = oy;
			applysizehints(c, &x, &y, &w, &h, 1);
			x = edges & EdgeL ? ox + ow - w : ox;
			y = edges & EdgeT ? oy + oh - h : oy;
			if (x != c->x || y != c->y || w != c->w || h != c->h) {
				resizeclient(c, x, y, w, h);
				synchandles(0);
			}
			break;
		}
	} while (ev.type != ButtonRelease);
	XUngrabPointer(dpy, CurrentTime);
	while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
	if ((m = recttomon(c->x, c->y, c->w, c->h)) != selmon) {
		sendmon(c, m);
		selmon = m;
		focus(NULL);
	}
}

/* Super + right drag: the edge or corner nearest the pointer. */
static void
resizeedge(const Arg *arg)
{
	Client *c = selmon->sel;
	int px, py, e = 0, fx, fy;

	if (!c || c->isfullscreen || !getrootptr(&px, &py))
		return;
	restack(selmon);
	fx = 3 * (px - c->x) / MAX(1, WIDTH(c));   /* 0, 1 or 2: which third */
	fy = 3 * (py - c->y) / MAX(1, HEIGHT(c));
	e |= fx <= 0 ? EdgeL : fx >= 2 ? EdgeR : 0;
	e |= fy <= 0 ? EdgeT : fy >= 2 ? EdgeB : 0;
	if (!e)   /* the middle: the nearest corner */
		e = (px < c->x + WIDTH(c) / 2 ? EdgeL : EdgeR) | (py < c->y + HEIGHT(c) / 2 ? EdgeT : EdgeB);
	dragedges(c, e);
}

/* A left press in the gap next to an edge resizes from it. */
static void
edgebuttonpress(XEvent *e)
{
	XButtonPressedEvent *ev = &e->xbutton;
	Client *c;
	int edges;

	if (ev->button == Button1 && !CLEANMASK(ev->state) &&
	    ((edges = handleof(ev->window, &c)) ? c != NULL :
	     ev->window == root && (c = edgeat(ev->x_root, ev->y_root, &edges)))) {
		if (edges == EdgeSplit) {
			dragsplit(c->mon);
		} else {
			if (c->mon != selmon) {
				unfocus(selmon->sel, 1);
				selmon = c->mon;
			}
			focus(c);
			restack(selmon);
			dragedges(c, edges);
		}
		return;
	}
	buttonpress(e);
}

/* Over the gaps, the pointer shows what a press would resize. */
static void
edgemotion(XEvent *e)
{
	static Cursor shown;
	XMotionEvent *ev = &e->xmotion;
	Cursor cur;
	int edges = 0;

	motionnotify(e);
	if (ev->window != root)
		return;
	edgeat(ev->x_root, ev->y_root, &edges);
	cur = edgecursor(edges);
	if (cur != shown) {
		XDefineCursor(dpy, root, cur);
		shown = cur;
	}
}

static void consolemaprequest(XEvent *e);
static void overviewconfigurerequest(XEvent *e);
static void dockclientmessage(XEvent *e);
static void ewmhevent(XEvent *e);
static void (*ewmhnext[LASTEvent])(XEvent *);

__attribute__((constructor)) static void
setuphooks(void)
{
	/* the display panel's text size, which devos-dwm-session exports: the
	 * bar is that much taller (lib/draw.c's dv_px, which dwm doesn't link) */
	const char *ts = getenv("DEVOS_TEXTSIZE");

	scalebar(ts ? atoi(ts) : 0);
	loadtheme();
	handler[PropertyNotify] = themepropertynotify;
	handler[MapRequest] = consolemaprequest;
	handler[ConfigureRequest] = overviewconfigurerequest;
	handler[ClientMessage] = dockclientmessage;
	handler[ButtonPress] = edgebuttonpress;
	handler[MotionNotify] = edgemotion;
	/* Every event that can add, drop or move a window, or change the tags in
	 * view, is followed by ewmhevent()'s update; see below. Property changes
	 * mark windows urgent, the first Expose is dwm's bar appearing at start,
	 * and ConfigureNotify brings new bars when monitors change. */
	static const int changes[] = { KeyPress, ButtonPress, MapRequest, UnmapNotify,
		DestroyNotify, ClientMessage, PropertyNotify, Expose, ConfigureNotify, ConfigureRequest };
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
	{ MODKEY,                KEY, viewtag,    {.ui = 1 << TAG} }, \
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
	viewtag(arg);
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
	viewtag(&next);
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

/* Two windows trade places: their turns in the tiling order (dwindle, tile,
 * monocle and a zone's share all follow it) and their zones. Mission Control
 * sends _DEVOS_SWAP to the root with the two windows, when one is dropped on
 * the other. */
static void
swapzoneprop(Client *a, Client *b)
{
	long za, zb;

	zoneatoms();
	za = clientzone(a);
	zb = clientzone(b);
	if (zb >= 0)
		XChangeProperty(dpy, a->win, zoneatom, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&zb, 1);
	else
		XDeleteProperty(dpy, a->win, zoneatom);
	if (za >= 0)
		XChangeProperty(dpy, b->win, zoneatom, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&za, 1);
	else
		XDeleteProperty(dpy, b->win, zoneatom);
}

static void
swapclients(Client *a, Client *b)
{
	Client **pa, **pb, *t;

	if (!a || !b || a == b || a->mon != b->mon)
		return;
	for (pa = &a->mon->clients; *pa && *pa != a; pa = &(*pa)->next);
	for (pb = &a->mon->clients; *pb && *pb != b; pb = &(*pb)->next);
	if (!*pa || !*pb)
		return;
	/* what points at each now points at the other, then they trade what
	 * follows; this holds when they're next to each other too */
	t = *pa;
	*pa = *pb;
	*pb = t;
	t = a->next;
	a->next = b->next;
	b->next = t;
	swapzoneprop(a, b);
	arrange(a->mon);
}

/* Clicking a running app in the dock asks for its window. dwm only marks a
 * window urgent when asked, so apps can't steal focus; a request from a
 * taskbar (source 2) goes to the window's tag and focuses it instead. */
static void
dockclientmessage(XEvent *e)
{
	static Atom cycle, desktop, setlt, swap;
	XClientMessageEvent *cme = &e->xclient;
	Client *c = wintoclient(cme->window);
	Arg go;

	/* The top bar: a tag to view, or the next layout. Mission Control: a
	 * layout by its place in layouts[]. */
	if (!cycle) {
		cycle = XInternAtom(dpy, "_DEVOS_CYCLE_LAYOUT", False);
		desktop = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
		setlt = XInternAtom(dpy, "_DEVOS_SET_LAYOUT", False);
		swap = XInternAtom(dpy, "_DEVOS_SWAP", False);
	}
	if (cme->window == root && cme->message_type == swap) {
		swapclients(wintoclient((Window)cme->data.l[0]), wintoclient((Window)cme->data.l[1]));
		return;
	}
	if (cme->window == root && cme->message_type == cycle) {
		go.i = cme->data.l[0] < 0 ? -1 : +1;
		cyclelayout(&go);
		return;
	}
	if (cme->window == root && cme->message_type == setlt) {
		if (cme->data.l[0] >= 0 && cme->data.l[0] < (long)LENGTH(layouts)) {
			go.v = &layouts[cme->data.l[0]];
			setlayout(&go);
		}
		return;
	}
	if (cme->window == root && cme->message_type == desktop) {
		if (cme->data.l[0] >= 0 && cme->data.l[0] < (long)LENGTH(tags)) {
			go.ui = 1u << cme->data.l[0];
			viewtag(&go);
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
		viewtag(&go);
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
	Client *hc;

	if (ewmhnext[e->type])
		ewmhnext[e->type](e);
	synctaglayout();
	syncewmh();
	syncbar();
	/* the handles' own moves come back as ConfigureNotify: not again */
	if (e->type == ConfigureNotify && handleof(e->xconfigure.window, &hc))
		return;
	synchandles(e->type != PropertyNotify && e->type != Expose);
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
static const char *appscmd[]    = { "devos-dock", "apps", NULL };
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
	{ MODKEY|CTRL,               XK_Tab,                   viewtag,          {0} }, /* former tag */
	{ MODKEY,                    XK_0,                     viewtag,          {.ui = ~0} }, /* every tag */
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
	{ ClkClientWin,         MODKEY,         Button3,        resizeedge,     {0} }, /* the nearest edge or corner */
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
