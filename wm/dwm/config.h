/* Scionux: dwm on X11, with Scionux's hotkeys and layouts.
 * Everything Scionux adds lives in this file; dwm.c is upstream's, untouched. */

#include <limits.h>
#include <poll.h>
#include <time.h>
#include <X11/XF86keysym.h>
#include <X11/XKBlib.h>

/* appearance */
/* Sizes in px, as they are at scale 1 and text size 12: setsizes() makes them
 * what the session's scale and text size ask for. */
static unsigned int borderpx        = 2;        /* border pixel of windows */
static unsigned int snap            = 32;       /* snap pixel */
static const int showbar            = 1;        /* 0 means no bar */
static const int topbar             = 1;        /* 0 means bottom bar */
static int barheight                = 26;       /* bar/sxn-bar's height, which dwm keeps free */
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
	{ NULL,       "sxn-console",  NULL,       0,            1,           -1 }, /* the drop-down agent console floats */
	{ NULL,       "sxn-ask",      NULL,       0,            1,           -1 }, /* and so do quick answers */
	{ "flameshot", NULL,            NULL,       0,            1,           -1 },
	{ "Yad",      NULL,             NULL,       0,            1,           -1 },
	/* what the top bar's buttons open (session/sxn-bar-action) */
	{ "Pavucontrol", NULL,          NULL,       0,            1,           -1 },
	{ ".blueman-manager-wrapped", NULL, NULL,   0,            1,           -1 },
	{ "Blueman-manager", NULL,      NULL,       0,            1,           -1 },
};

/* layout(s) */
static const float mfact     = 0.5;  /* factor of master area size [0.05..0.95] */
static const int nmaster     = 1;    /* number of clients in master area */
static const int resizehints = 0;    /* 0: tiled terminals fill their space exactly */
static const int lockfullscreen = 1; /* 1 will force focus on the fullscreen window */
static const int refreshrate = 60;   /* refresh rate (per second) for client move/resize */

/* Gaps: 10px around the screen edge and between windows.
 * Super + Shift + Backspace turns them off and on. */
static int gappx = 10;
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

/* The default tiling, dwindle: each new window takes half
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

/* Zones: each tag has its own set of zones, boxes in ten-thousandths of the
 * area inside the gaps, read from the root's _SXN_ZONES (CARDINALs: for each
 * of the nine tags, a count and then x, y, width and height per zone), which
 * sxn-mission --restore writes at login from ~/.local/state/scionux/zones. A
 * window's _SXN_ZONE (CARDINAL, set by "Rearranging" below) says which zone
 * it goes in. Windows without one fill the empty zones in order, then share
 * the largest; windows sharing a zone split it along its longer side. A tag
 * with none of its own uses a main area and two stacked. */
#define MAXZONES 16
#define MAXZONED 256   /* windows given a zone */
static long zonetab[LENGTH(tags)][1 + 4 * MAXZONES];
static int zonesread;
static Atom zonesatom, zoneatom;

static void
zoneatoms(void)
{
	if (zonesatom)
		return;
	zonesatom = XInternAtom(dpy, "_SXN_ZONES", False);
	zoneatom = XInternAtom(dpy, "_SXN_ZONE", False);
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

/* The zones of the workspace in view (a count, then x, y, width and height
 * each), the one each tiled window goes in, in the list's order (want[], *n
 * of them), and how many share each (cnt[]). */
static const long *
zoneplan(Monitor *m, int want[MAXZONED], int *n, int cnt[MAXZONES])
{
	static const long fallback[] = { 3, 0, 0, 6000, 10000, 6000, 0, 4000, 5000, 6000, 5000, 4000, 5000 };
	int nz, i, z, big = 0;
	unsigned int tag = 0, ts = m->tagset[m->seltags];
	const long *tab;
	Client *c;

	if (!zonesread)
		readzones();
	while (tag < LENGTH(tags) - 1 && !(ts & 1u << tag))
		tag++;
	tab = zonetab[tag][0] ? zonetab[tag] : fallback;
	nz = (int)tab[0];
	memset(cnt, 0, MAXZONES * sizeof cnt[0]);
	for (z = 1; z < nz; z++)
		if (tab[1 + 4 * z + 2] * tab[1 + 4 * z + 3] > tab[1 + 4 * big + 2] * tab[1 + 4 * big + 3])
			big = z;
	for (c = nexttiled(m->clients), *n = 0; c && *n < MAXZONED; c = nexttiled(c->next), (*n)++) {
		z = (int)clientzone(c);
		want[*n] = z >= 0 && z < nz ? z : -1;
		if (want[*n] >= 0)
			cnt[want[*n]]++;
	}
	for (i = 0; i < *n; i++)
		if (want[i] < 0) {
			for (z = 0; z < nz && cnt[z]; z++);
			want[i] = z < nz ? z : big;
			cnt[want[i]]++;
		}
	return tab;
}

/* Zone z of tab on m's screen, half a gap off each side it shares. */
static void
zonebox(Monitor *m, const long *tab, int z, int b[4])
{
	const long *r = &tab[1 + 4 * z];
	int g = gaps ? gappx : 0, ax = m->wx + g, ay = m->wy + g, aw = m->ww - 2 * g, ah = m->wh - 2 * g;
	int x0, y0, x1, y1;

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
	b[0] = x0;
	b[1] = y0;
	b[2] = MAX(1, x1 - x0);
	b[3] = MAX(1, y1 - y0);
}

static void
zones(Monitor *m)
{
	int g = gaps ? gappx : 0, n, i, z, cnt[MAXZONES], at[MAXZONES] = { 0 }, want[MAXZONED], b[4], pw, ph;
	const long *tab = zoneplan(m, want, &n, cnt);
	Client *c;

	for (c = nexttiled(m->clients), i = 0; c && i < n; c = nexttiled(c->next), i++) {
		z = want[i];
		zonebox(m, tab, z, b);
		/* sharing: side by side in a wide zone, stacked in a tall one */
		if (b[2] >= b[3]) {
			pw = (b[2] - g * (cnt[z] - 1)) / cnt[z];
			place(c, b[0] + at[z] * (pw + g), b[1], at[z] == cnt[z] - 1 ? b[2] - at[z] * (pw + g) : pw, b[3]);
		} else {
			ph = (b[3] - g * (cnt[z] - 1)) / cnt[z];
			place(c, b[0], b[1] + at[z] * (ph + g), b[2], at[z] == cnt[z] - 1 ? b[3] - at[z] * (ph + g) : ph);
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

/* Scrolling: windows stand in columns on a strip that runs on past the
 * screen's edges, like a roll of film, and the screen scrolls along it
 * instead of squeezing every window into view. A new window opens in a
 * column of its own right of the focused one, half the screen wide; a
 * column can hold several windows, stacked, sharing its height.
 *
 * Each workspace (the lowest tag in view, as with zones) has a strip of its
 * own on each monitor: its columns left to right, each its windows top to
 * bottom and a width as a share of the area inside the gaps (a half is
 * half of it less a gap, so two fill it), and how far it is scrolled. A
 * window keeps its place while it floats or is fullscreen; only tiled
 * windows are laid out, and a column without one takes no room, but a
 * fullscreen window's keeps its width, so nothing moves under it. dwm's
 * own list of windows is kept in the strip's order, so Alt + Tab walks it.
 *
 * Whenever focus moves (the keys, a click, the dock, a window opening or
 * closing) the view moves by the least that shows the focused column
 * whole; while everything fits, the strip is centred. Focus that follows
 * the pointer moves nothing: a column at the edge is focused where it is,
 * and a click on it brings it in. Moves glide (scrollms, eased out), a
 * window changing size taking its new one first; a key or click meanwhile
 * ends the glide.
 * A column past the screen's edges waits just beyond them, or where dwm
 * hides windows if that would put it on another monitor.
 *
 * Keys in this layout: Super + Left / Right the column beside, Up / Down
 * the window above or below in its column, Home / End the first and last
 * column; with Shift they move the column or the window instead. Super + [
 * and ] take the window into the column beside, or out of a shared column
 * into one of its own. Super + R steps the width through colwidths[] (Alt
 * back), Super + Alt + F fills the screen's width and gives it back, Super +
 * minus / equal narrow and widen it (Alt by less). Super + Shift + wheel,
 * or Super and a sideways scroll, step along the columns. A drag in the gap
 * right of a column, or Super + right drag on a window, sets the width. */
#define MAXCOLS   64
#define MAXROWS   8
#define MAXSTRIPS 4   /* monitors with strips of their own; more share the last one's */

typedef struct {
	Window win[MAXROWS];   /* top to bottom */
	int n;
	float w;               /* share of the area's width */
	float wasw;            /* its width before it filled the screen; 0 when it doesn't */
} Column;

typedef struct {
	Column col[MAXCOLS];   /* left to right */
	int ncol;
	int off;               /* px of the strip scrolled past the area's left edge */
} Strip;

static Strip strips[MAXSTRIPS][LENGTH(tags)];
static const float colwidths[] = { 1.0f / 3, 0.5f, 2.0f / 3 };   /* Super + R */
static const float newcolw = 0.5f;   /* a new column's */
static const int scrollms = 180;     /* a glide */
static Window shown[MAXSTRIPS];   /* each monitor's focused window the view last moved to show, or that the pointer focused */
#define revealed(m) shown[MIN((m)->num, MAXSTRIPS - 1)]
static int scrollhold;    /* a drag holds the view: SizeHold while it sets a width (it stays where the drag puts it, and nothing glides), MoveHold while it carries a window (it only goes on at the screen's edges, see stripstep()) */
enum { SizeHold = 1, MoveHold };
static Window fresh[16];  /* windows just put on the strip: they appear where they go */
static int nfresh;
static struct { Window win; int x, y, w, h, rx, whole; } homes[128];   /* each window's box on the strip, off the screen or not; rx is x from the area's edge, whole that its column was whole in view */
static int nhomes;

static int lowesttag(unsigned int ts);
static const Layout *layoutfor(int t);
static void scrolling(Monitor *m);
static int clientindex(Client *c);
static void hidetitle(int i);
static void hidehandles(int i);

static int
isscroll(Monitor *m)
{
	return m && m->lt[m->sellt]->arrange == scrolling;
}

static Strip *
stripof(Monitor *m)
{
	return &strips[MIN(m->num, MAXSTRIPS - 1)][lowesttag(m->tagset[m->seltags])];
}

/* The column w is in, and its row; -1 when it isn't on the strip. */
static int
stripfind(Strip *s, Window w, int *row)
{
	int i, k;

	for (i = 0; i < s->ncol; i++)
		for (k = 0; k < s->col[i].n; k++)
			if (s->col[i].win[k] == w) {
				if (row)
					*row = k;
				return i;
			}
	return -1;
}

/* w's client if it takes room on m's strip: tiled and in view, or
 * fullscreen from tiled. */
static Client *
stripclient(Monitor *m, Window w)
{
	Client *c = wintoclient(w);

	if (!c || c->mon != m || !ISVISIBLE(c))
		return NULL;
	return !c->isfloating || (c->isfullscreen && !c->oldstate) ? c : NULL;
}

/* A window of the column there is room for. */
static int
coltiled(Monitor *m, Column *col)
{
	int k, n = 0;

	for (k = 0; k < col->n; k++)
		n += stripclient(m, col->win[k]) != NULL;
	return n;
}

static void
stripremove(Strip *s, int i, int k)
{
	Column *col = &s->col[i];

	memmove(&col->win[k], &col->win[k + 1], (col->n - k - 1) * sizeof col->win[0]);
	if (--col->n == 0) {
		memmove(&s->col[i], &s->col[i + 1], (s->ncol - i - 1) * sizeof s->col[0]);
		s->ncol--;
	}
}

static int
stripinsert(Strip *s, int i, Window w, float width)
{
	if (s->ncol == MAXCOLS)
		return 0;
	memmove(&s->col[i + 1], &s->col[i], (s->ncol - i) * sizeof s->col[0]);
	s->ncol++;
	memset(&s->col[i], 0, sizeof s->col[i]);
	s->col[i].win[0] = w;
	s->col[i].n = 1;
	s->col[i].w = width;
	return 1;
}

/* The strip made to match the windows: those gone or out of view leave
 * it, tiled ones not on it yet get a column each right of the column
 * focused last (in the list's order when the strip was empty, as when the
 * layout is picked), and dwm's list follows the strip's order. */
static void
stripsync(Monitor *m, Strip *s)
{
	Client *c, *all[256], *order[256];
	int i, k, at = -1, n = 0, np = 0, no = 0, slot[256];

	nfresh = 0;
	for (i = s->ncol - 1; i >= 0; i--)
		for (k = s->col[i].n - 1; k >= 0; k--)
			if (!(c = wintoclient(s->col[i].win[k])) || c->mon != m || !ISVISIBLE(c))
				stripremove(s, i, k);
	for (c = m->stack; c && s->ncol && at < 0; c = c->snext)
		at = stripfind(s, c->win, NULL);
	for (c = nexttiled(m->clients); c; c = nexttiled(c->next)) {
		if (stripfind(s, c->win, NULL) >= 0)
			continue;
		if (at < 0)
			at = s->ncol - 1;
		if (stripinsert(s, at + 1, c->win, newcolw))
			at++;
		else if (s->col[MAXCOLS - 1].n < MAXROWS)   /* the strip is full: the last column takes it */
			s->col[MAXCOLS - 1].win[s->col[MAXCOLS - 1].n++] = c->win;
		if (nfresh < (int)LENGTH(fresh))
			fresh[nfresh++] = c->win;
	}
	for (c = m->clients; c && n < (int)LENGTH(all); c = c->next) {
		if (stripfind(s, c->win, NULL) >= 0)
			slot[np++] = n;
		all[n++] = c;
	}
	if (c || !n)   /* too many to sort */
		return;
	for (i = 0; i < s->ncol; i++)
		for (k = 0; k < s->col[i].n; k++)
			if ((c = wintoclient(s->col[i].win[k])))
				order[no++] = c;
	if (no != np)
		return;
	for (i = 0; i < np; i++)
		all[slot[i]] = order[i];
	m->clients = all[0];
	for (i = 0; i < n; i++)
		all[i]->next = i + 1 < n ? all[i + 1] : NULL;
}

/* A column's px from its share: two halves and a gap fill the area. */
static int
colpx(float w, int aw, int g)
{
	return MAX(1, MIN(aw, (int)(w * (aw + g) + 0.5f) - g));
}

/* Where a box of the strip at x goes: there, unless it lies wholly past
 * m's edges, where it waits just beyond them, so a column scrolling in
 * slides in from the edge; or where dwm hides windows, if it would be on
 * another monitor. */
static int
stripx(Monitor *m, int x, int y, int W, int H)
{
	Monitor *o;

	if (x >= m->mx + m->mw)
		x = m->mx + m->mw;
	else if (x + W <= m->mx)
		x = m->mx - W;
	for (o = mons; o; o = o->next)
		if (o != m && x < o->mx + o->mw && x + W > o->mx && y < o->my + o->mh && y + H > o->my)
			return -2 * W;
	return x;
}

static void
sethome(Window w, int x, int y, int wd, int ht, int rx, int whole)
{
	int i;

	for (i = 0; i < nhomes && homes[i].win != w; i++);
	if (i == nhomes) {
		if (nhomes == (int)LENGTH(homes))
			return;
		nhomes++;
	}
	homes[i].win = w;
	homes[i].x = x;
	homes[i].y = y;
	homes[i].w = wd;
	homes[i].h = ht;
	homes[i].rx = rx;
	homes[i].whole = whole;
}

/* The layout c's workspace has, in view or not. */
static const Layout *
layoutof(Client *c)
{
	return ISVISIBLE(c) ? c->mon->lt[c->mon->sellt] : layoutfor(lowesttag(c->tags));
}

/* For _SXN_CLIENT_GEOMETRY: where the strip puts c, past the screen's
 * edges too, so an overview keeps the columns' order; out of view, where it
 * had it, while nothing else has moved it. */
static void
striphome(Client *c, long v[4])
{
	int i;

	if (layoutof(c)->arrange != scrolling || c->isfloating)
		return;
	for (i = 0; i < nhomes; i++)
		if (homes[i].win == c->win && (ISVISIBLE(c) || (homes[i].w == c->w && homes[i].h == c->h && homes[i].y == c->y
		    && stripx(c->mon, homes[i].x, homes[i].y, WIDTH(c), HEIGHT(c)) == c->x))) {
			v[0] = homes[i].x;
			v[1] = homes[i].y;
			v[2] = homes[i].w;
			v[3] = homes[i].h;
			return;
		}
}

static long
msnow(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

static Bool
ispress(Display *d, XEvent *e, XPointer seen)
{
	if (e->type == KeyPress || e->type == ButtonPress)
		*(int *)seen = 1;
	return False;   /* only looking */
}

/* Puts each window cs[i] where the strip has it, to[i] (x, y, width,
 * height, before stripx()), gliding those on m before or after from where
 * the strip had them, from[i]; one changing size takes its new size first.
 * The strip glides as one: each frame takes every window's place on it,
 * then stripx(). A window that was hidden, or has just appeared, is put
 * in its place. */
static void
stripapply(Monitor *m, Client **cs, int (*from)[2], int (*to)[4], int n, int glide)
{
	int i, k, x, y, W, H, seen = 0, moving = 0, on[MAXCOLS * MAXROWS], at[MAXCOLS * MAXROWS][2];
	long t0, t;
	double e;
	XEvent ev;
	Client *c;
	struct timespec frame = { 0, 1000000000L / refreshrate };

	for (i = 0; i < n; i++) {
		c = cs[i];
		W = to[i][2] + 2 * c->bw;
		H = to[i][3] + 2 * c->bw;
		on[i] = glide && (from[i][0] != to[i][0] || from[i][1] != to[i][1])
			&& from[i][0] != -2 * WIDTH(c)
			&& ((from[i][0] < m->mx + m->mw && from[i][0] + WIDTH(c) > m->mx)
			    || (to[i][0] < m->mx + m->mw && to[i][0] + W > m->mx));
		for (k = 0; on[i] && k < nfresh; k++)
			on[i] = fresh[k] != c->win;
		x = stripx(m, to[i][0], to[i][1], W, H);
		if (on[i]) {
			moving = 1;
			if (c->w != to[i][2] || c->h != to[i][3])
				resizeclient(c, stripx(m, from[i][0], from[i][1], W, H), from[i][1], to[i][2], to[i][3]);
		} else if (c->x != x || c->y != to[i][1] || c->w != to[i][2] || c->h != to[i][3]) {
			resizeclient(c, x, to[i][1], to[i][2], to[i][3]);
		}
		at[i][0] = c->x;
		at[i][1] = c->y;
	}
	if (!moving)
		return;
	for (i = 0; i < n; i++)   /* a frame from floating doesn't follow a glide: it goes now */
		if ((k = clientindex(cs[i])) >= 0) {
			hidetitle(k);
			hidehandles(k);
		}
	for (t0 = msnow(); (t = msnow() - t0) < scrollms; nanosleep(&frame, NULL)) {
		XCheckIfEvent(dpy, &ev, ispress, (XPointer)&seen);
		if (seen)
			break;
		e = 1.0 - (double)t / scrollms;
		e = 1.0 - e * e * e;
		for (i = 0; i < n; i++) {
			if (!on[i])
				continue;
			y = from[i][1] + (int)((to[i][1] - from[i][1]) * e);
			x = stripx(m, from[i][0] + (int)((to[i][0] - from[i][0]) * e), y, WIDTH(cs[i]), HEIGHT(cs[i]));
			if (x != at[i][0] || y != at[i][1])
				XMoveWindow(dpy, cs[i]->win, x, y);
			at[i][0] = x;
			at[i][1] = y;
		}
		XSync(dpy, False);
	}
	for (i = 0; i < n; i++)
		if (on[i])
			resizeclient(cs[i], stripx(m, to[i][0], to[i][1], WIDTH(cs[i]), HEIGHT(cs[i])),
				to[i][1], to[i][2], to[i][3]);
	/* the windows moved under the pointer: that isn't the pointer moving */
	while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
}

static void
scrolling(Monitor *m)
{
	Strip *s = stripof(m);
	Client *c, *cs[MAXCOLS * MAXROWS], *sel = m->sel;
	int g = gaps ? gappx : 0, ax = m->wx + g, ay = m->wy + g, aw = m->ww - 2 * g, ah = m->wh - 2 * g;
	int cx[MAXCOLS], cw[MAXCOLS], to[MAXCOLS * MAXROWS][4], from[MAXCOLS * MAXROWS][2];
	int i, k, j, l, n = 0, nt, pos = 0, total, fi, x, y, h, whole = 0;

	stripsync(m, s);
	for (i = 0; i < s->ncol; i++) {
		cw[i] = coltiled(m, &s->col[i]) ? colpx(s->col[i].w, aw, g) : 0;
		cx[i] = pos;
		if (cw[i])
			pos += cw[i] + g;
	}
	total = pos ? pos - g : 0;
	for (i = 0; i < nhomes; i++)   /* forget windows that are gone */
		if (!wintoclient(homes[i].win))
			homes[i--] = homes[--nhomes];
	/* The focused column stays where it was in the area, as sizes change
	 * (the gaps, the bar, the screen) and columns come and go beside it;
	 * one that was whole in view stays whole. */
	if (!scrollhold && sel && !sel->isfloating && ISVISIBLE(sel) && (fi = stripfind(s, sel->win, NULL)) >= 0) {
		for (l = 0; l < nhomes && homes[l].win != sel->win; l++);
		if (l < nhomes) {
			s->off = cx[fi] - homes[l].rx;
			whole = homes[l].whole;
		}
	}
	if (!scrollhold && sel && !sel->isfloating && ISVISIBLE(sel)) {
		if ((fi = stripfind(s, sel->win, NULL)) >= 0
		    && (sel->win != revealed(m) || whole || cx[fi] + cw[fi] <= s->off || cx[fi] >= s->off + aw)) {
			if (cx[fi] < s->off)
				s->off = cx[fi];
			else if (cx[fi] + cw[fi] > s->off + aw)
				s->off = cx[fi] + cw[fi] - aw;
		}
		revealed(m) = sel->win;
	}
	if (scrollhold != SizeHold)
		s->off = total <= aw ? -(aw - total) / 2 : MAX(0, MIN(s->off, total - aw));
	for (i = 0; i < s->ncol; i++) {
		if (!cw[i])
			continue;
		for (k = nt = 0; k < s->col[i].n; k++)
			if ((c = stripclient(m, s->col[i].win[k])) && !c->isfloating)
				nt++;
		x = ax + cx[i] - s->off;
		for (k = j = 0, y = ay; k < s->col[i].n && nt; k++) {
			if (!(c = stripclient(m, s->col[i].win[k])) || c->isfloating)
				continue;
			h = j == nt - 1 ? ay + ah - y : (ah - g * (nt - 1)) / nt;
			cs[n] = c;
			to[n][0] = x;
			to[n][1] = y;
			to[n][2] = MAX(1, cw[i] - 2 * c->bw);
			to[n][3] = MAX(1, h - 2 * c->bw);
			/* where it is on the strip: where the strip put it last, if
			 * that's where it is, else where it is */
			from[n][0] = c->x;
			from[n][1] = c->y;
			for (l = 0; l < nhomes && homes[l].win != c->win; l++);
			if (l < nhomes && homes[l].w == c->w && homes[l].h == c->h && homes[l].y == c->y
			    && stripx(m, homes[l].x, homes[l].y, WIDTH(c), HEIGHT(c)) == c->x)
				from[n][0] = homes[l].x;
			sethome(c->win, to[n][0], to[n][1], to[n][2], to[n][3], cx[i] - s->off,
				cx[i] >= s->off && cx[i] + cw[i] <= s->off + aw);
			n++;
			j++;
			y += h + g;
		}
	}
	stripapply(m, cs, from, to, n, scrollhold != SizeHold);
}

/* Mission Control's _SXN_SWAP: two windows trade places on the strip too. */
static void
stripswap(Client *a, Client *b)
{
	Strip *s = ISVISIBLE(a) ? stripof(a->mon) : &strips[MIN(a->mon->num, MAXSTRIPS - 1)][lowesttag(a->tags)];
	int i, j, k, l;

	if ((i = stripfind(s, a->win, &k)) < 0 || (j = stripfind(s, b->win, &l)) < 0)
		return;
	s->col[i].win[k] = b->win;
	s->col[j].win[l] = a->win;
}

/* Two windows of a workspace out of view trade boxes at once: arrange() lays
 * out only what's in view, and Mission Control shows the others too. It puts
 * them back off the screen after. */
static void
swapboxes(Client *a, Client *b)
{
	int x = a->x, y = a->y, w = WIDTH(a), h = HEIGHT(a), i, j;
	Window t;

	resizeclient(a, b->x, b->y, WIDTH(b) - 2 * a->bw, HEIGHT(b) - 2 * a->bw);
	resizeclient(b, x, y, w - 2 * b->bw, h - 2 * b->bw);
	for (i = 0; i < nhomes && homes[i].win != a->win; i++);
	for (j = 0; j < nhomes && homes[j].win != b->win; j++);
	if (i < nhomes && j < nhomes) {
		t = homes[i].win;
		homes[i].win = homes[j].win;
		homes[j].win = t;
	}
}

/* After a change on the strip: the view shows the focused column again. */
static void
stripchanged(Monitor *m)
{
	revealed(m) = 0;
	arrange(m);
}

/* layout(s): Super + L cycles through them in this order */
static const Layout layouts[] = {
	/* symbol     arrange function */
	{ "[@]",      dwindle },     /* the default */
	{ "[]=",      tilegaps },    /* dwm's main-and-stack */
	{ "[M]",      monoclegaps },
	{ "[#]",      zones },       /* the ones in ~/.local/state/scionux/zones */
	{ "[S]",      scrolling },   /* columns on a strip the screen scrolls along */
	{ "><>",      NULL },        /* no layout function means floating behavior */
};

/* Each tag keeps its own layout; dwm alone has
 * one a monitor. A tag starts in the first, dwindle. The tag a layout belongs
 * to is the lowest in view. viewtag() puts the next tag's layout in place
 * before view() arranges, so windows move once; synctaglayout(), after every
 * event, keeps the layout of the tag in view and catches the other ways a tag
 * comes into view. They are kept in ~/.local/state/scionux/layouts, a symbol a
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
		snprintf(path, sizeof path, "%s/scionux/layouts", s);
	else
		snprintf(path, sizeof path, "%s/.local/state/scionux/layouts", h ? h : ".");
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

/* A window popped out (Super + O, see "Pop-out windows" below) is on every
 * tag, so it could be the one focused on each: the tag's own comes first. */
static int poppedindex(Window w);

static void
pastpopped(void)
{
	Client *c;

	if (!selmon->sel || poppedindex(selmon->sel->win) < 0)
		return;
	for (c = selmon->stack; c && (!ISVISIBLE(c) || poppedindex(c->win) >= 0); c = c->snext);
	if (c) {
		focus(c);
		restack(selmon);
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
	pastpopped();
}

/* Theme. sxn-theme renders the theme's colours to
 * ~/.local/state/scionux/theme/dwm-colors, one "<name> #rrggbb" a line, then
 * sets the _SXN_THEME property on the root window. dwm already listens to
 * the root window's properties (that is how the bar's status text arrives), so
 * a wrapper around its property handler reloads the colours.
 *
 * The wrapper is put in place by a constructor, which runs before main(), so
 * dwm.c needs no change: handler[] is filled in at compile time, and the
 * colours are read before setup() turns them into schemes. */
static Atom themeatom;

/* The title bars' parts that the theme, the text size and property changes
 * call; see "Title bars" below. */
static Atom motifatom, neticonatom, sxniconatom;
static void staletitles(void);
static void scaletitles(int t);
static void lentborders(int from, int to);
static void titleproperty(Window w, Atom a);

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
	snprintf(path, sizeof(path), "%s/.local/state/scionux/theme/dwm-colors", home);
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
	staletitles();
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

/* The session's sizes: the display panel's text size makes the bars taller
 * (lib/draw.c's dv_px, which dwm doesn't link), and the session's scale
 * makes everything larger (lib/x11.c's dv_xscale). The scale is the root's
 * _SXN_SCALE, in hundredths, 1 when unset: read before dwm starts, since it
 * takes on the windows already open before its first event, and followed
 * from then on. The text size comes from SXN_TEXTSIZE at start, which
 * sxn-dwm-session exports, then live from the root's _SXN_TEXTSIZE, which
 * the panel sets as its slider moves; programs started after get the new
 * one. */
static Atom textsizeatom, scaleatom;
static int sessiontext = 12;
static double sessionscale = 1;
static int bordergrab = 8;    /* px outside a window's edge that take it */
static int cornergrab = 24;   /* px along an edge from a corner that make it the corner */
static int edgescroll = 24;   /* px at the screen's sides where a held window moves the strip on */

static int
scaled(double units)
{
	return (int)(units * sessionscale + 0.5);
}

static void
setsizes(void)
{
	int t = sessiontext;
	char v[8];

	borderpx = MAX(1, scaled(2));
	snap = scaled(32);
	gappx = scaled(10);
	bordergrab = scaled(8);
	cornergrab = scaled(24);
	edgescroll = scaled(24);
	/* rounded up, as the bar's window is (dv_pixels) */
	barheight = (int)((26 * t + 6) / 12 * sessionscale + 1 - 1e-6);
	scaletitles(t);
	snprintf(v, sizeof v, "%d", t);
	setenv("SXN_TEXTSIZE", v, 1);
}

static void
settextsize(int t)
{
	sessiontext = t < 9 || t > 20 ? 12 : t;
	setsizes();
}

/* One CARDINAL of the root's, or 0. */
static long
rootnumber(Display *d, Atom a)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = NULL;
	long v = 0;

	if (XGetWindowProperty(d, DefaultRootWindow(d), a, 0, 1, False, XA_CARDINAL,
		&type, &format, &n, &after, &data) == Success && data) {
		if (n == 1 && format == 32)
			v = *(long *)data;
		XFree(data);
	}
	return v;
}

static void
readscale(Display *d)
{
	long v = rootnumber(d, XInternAtom(d, "_SXN_SCALE", False));

	sessionscale = v >= 100 && v <= 400 ? v / 100.0 : 1;
}

/* The windows take the sizes just set: the room kept for the bar, and the
 * borders, which were `border` px. */
static void
applysizes(int border)
{
	Monitor *m;
	Client *c;

	bh = barheight;
	lentborders(border, borderpx);
	for (m = mons; m; m = m->next) {
		updatebarpos(m);
		for (c = m->clients; c; c = c->next) {
			if (c->oldbw == border)
				c->oldbw = borderpx;
			if (c->bw == border && border != (int)borderpx) {
				c->bw = borderpx;
				XSetWindowBorderWidth(dpy, c->win, c->bw);
			}
			/* a floating window's top stays out from under a taller bar */
			if ((c->isfloating || !m->lt[m->sellt]->arrange) && ISVISIBLE(c)
				&& !c->isfullscreen && c->y < m->wy)
				resize(c, c->x, m->wy, c->w, c->h, 0);
		}
	}
	arrange(NULL);
}

static void
textsizechanged(void)
{
	int t = (int)rootnumber(dpy, textsizeatom);

	if (t < 9 || t > 20)
		return;
	settextsize(t);
	if (bh != barheight)
		applysizes(borderpx);
}

static void
scalechanged(void)
{
	double was = sessionscale;
	int border = borderpx;
	const char *pointer = getenv("XCURSOR_SIZE");
	char v[16];

	readscale(dpy);
	if (sessionscale == was)
		return;
	/* programs started after this have the pointer at the new size */
	if (pointer && atoi(pointer) > 0) {
		snprintf(v, sizeof v, "%d", (int)(atoi(pointer) * sessionscale / was + 0.5));
		setenv("XCURSOR_SIZE", v, 1);
	}
	setsizes();
	applysizes(border);
}

static void runkey(Atom a);   /* below the keys */
static void keydown(XEvent *e);
static void keyup(XEvent *e);
static void sendkeys(const Arg *arg);

static void
themepropertynotify(XEvent *e)
{
	XPropertyEvent *ev = &e->xproperty;
	static Atom keyatom;

	if (!themeatom)
		themeatom = XInternAtom(dpy, "_SXN_THEME", False);
	if (!textsizeatom)
		textsizeatom = XInternAtom(dpy, "_SXN_TEXTSIZE", False);
	if (!scaleatom)
		scaleatom = XInternAtom(dpy, "_SXN_SCALE", False);
	if (ev->window == root && ev->atom == scaleatom) {
		scalechanged();
		return;
	}
	if (ev->window == root && ev->atom == themeatom) {
		reloadtheme();
		return;
	}
	if (ev->window == root && ev->atom == textsizeatom) {
		textsizechanged();
		return;
	}
	if (!keyatom)
		keyatom = XInternAtom(dpy, "_SXN_KEY", False);
	if (ev->window == root && ev->atom == keyatom) {
		if (ev->state == PropertyNewValue)
			runkey(keyatom);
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
	if (ev->atom && (ev->atom == neticonatom || ev->atom == sxniconatom || ev->atom == motifatom))
		titleproperty(ev->window, ev->atom);
	propertynotify(e);
}

/* Resizing from any edge or corner. dwm's own resizemouse() only moves the
 * bottom right corner, warping the pointer there. Here:
 *   - Super + right drag takes the edge or corner nearest the pointer (the
 *     window in thirds; from the middle, the nearest corner), without
 *     moving the pointer.
 *   - A plain left drag within bordergrab px outside a window's edge, in the
 *     gap (which is the root window), resizes: bordergrab is 8. On a floating window (or in the floating
 *     layout) it takes that edge, near a corner the corner; on the edge
 *     between dwindle's or tile's main window and the rest it moves that
 *     split (mfact). Other tiled edges do nothing: they belong to the layout.
 *     The pointer turns into the matching arrow over a place that resizes.
 * The opposite edges stay where they are, size hints included. */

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
		if (e && (ismainsplit(c, e) || (e == EdgeR && isscroll(c->mon)))) {
			*edges = EdgeSplit;   /* in scrolling, the column's width */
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
	/* its title bar (below), made the first time it has one */
	Window title;
	Pixmap pix;
	int pw, ph, bw, titled, tshown, focused, hot, pressed, nodecor, dirty;
	int bwtaken;            /* the window's border width, lent while it has a bar */
	unsigned long outline;  /* the frame's border and background pixel as last set */
	int tx, ty, tw, tth, tbw;   /* where the bar was last put */
	unsigned int *icon;     /* titleiconpx square, ARGB premultiplied; NULL for none */
	int iconmono;           /* a silhouette, drawn in the text colour as the dock does */
	int iconpx;             /* the size icon was read at; 0 to read it again */
	int maxed, mx, my, mw, mh, rx, ry, rw, rh;   /* maximized to m*, back to r* */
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

/* Title bars: a floating window on screen gets a bar above it: its icon on
 * the left, then minimize, maximize (restore once maximized), tile (back into
 * the layout; not in the floating layout, which has none) and close on the
 * right. A drag on the rest moves the window, a double click maximizes it or
 * puts it back. None for windows that draw their own (they ask for no
 * decorations through _MOTIF_WM_HINTS, as GTK's header bars and the browsers'
 * own frames do; terminals ask it too but never draw one on X11, so they get
 * a bar), the drop-down console, quick answers, the dashboard, and windows
 * covering their whole monitor.
 *
 * The look: the bar a shade lighter than the window, a thin outline round
 * both in a grey from the theme, no line between them, thin glyphs. The bar
 * is a frame: an override-redirect window stacked right below its window,
 * the bar its top and the rest behind the window, its border the outline.
 * The window lends its own border while it has a bar (handled[i].bwtaken),
 * so dwm's focus colours never show on it. The frame's colour behind the
 * window is the outline's, but the bar's reaches titleunder px under the
 * window's top: picom rounds every window's corners, and the window's
 * rounded corners then show the bar at the top and the outline at the bottom,
 * so the two read as one. The frame is hidden by moving it off the screen, as
 * dwm hides windows, so picom doesn't fade it out over a tag being left.
 * Drawn with Xft and Xlib, which dwm already links.
 *
 * Super + D turns them all off and on; the choice is kept in
 * ~/.local/state/scionux/titlebars. */
static int titlebars = 1;
static int titleh = 30;           /* the bar, above the window */
static int titleedge = 1;         /* the outline round bar and window */
static int titleglyphpx = 16;     /* the buttons' glyphs: their 1px lines are sharp at 16 */
static int titleiconpx = 14;
static int titlepad = 6;    /* between the bar's ends and the first and last cells */
static int titleunder = 12; /* the bar's colour under the window: more than picom's corner radius */
static const char *untitled[] = { "sxn-console", "sxn-ask" };   /* instances */
static const char *terminals[] = { "sxn-terminal", "sxn-agent", "sxn-calc", "Alacritty",
	"kitty", "XTerm", "URxvt", "st-256color", "org.wezfurlong.wezterm", "foot" };   /* classes or instances */
enum { TitleMin, TitleMax, TitleTile, TitleClose };
static const char *titleglyph[] = {   /* thin ones, the window controls' */
	[TitleMin] = "\U0000eaba", [TitleMax] = "\U0000eab9",
	[TitleTile] = "\U0000ebeb", [TitleClose] = "\U0000eab8",
};
static const char titlerestore[] = "\U0000eabb";
static XftFont *titlefont;
static int titlefontpx;

static int isoverview(Client *c);
static void minimize(Client *c);
static void closeclient(Client *c);

/* setsizes()'s part: the sizes at text size t, then each bar placed, drawn
 * and fitted again */
static void
scaletitles(int t)
{
	int i;

	static const int sharp[] = { 12, 16, 24, 32, 48, 64 };
	double glyph = (t < 11 ? 12 : t < 19 ? 16 : 24) * sessionscale;

	titleh = scaled((30 * t + 6) / 12);
	titleedge = MAX(1, scaled(MAX(1, t / 8)));
	titleiconpx = scaled((14 * t + 6) / 12);
	titlepad = scaled(6);
	titleunder = scaled(12);
	titleglyphpx = sharp[0];   /* the nearest of the sizes whose lines are sharp */
	for (i = 1; i < (int)LENGTH(sharp); i++)
		if (2 * glyph > sharp[i - 1] + sharp[i])
			titleglyphpx = sharp[i];
	for (i = 0; i < nhandled; i++) {
		handled[i].w = -1;
		handled[i].titled = 0;
		handled[i].iconpx = 0;
	}
}

/* reloadtheme()'s part */
static void
staletitles(void)
{
	int i;

	for (i = 0; i < nhandled; i++) {
		handled[i].dirty = 1;
		handled[i].focused = -1;
	}
}

static int
titleindex(Window w)
{
	int i;

	for (i = 0; w && i < nhandled; i++)
		if (handled[i].title == w)
			return i;
	return -1;
}

static int
clientindex(Client *c)
{
	int i;

	for (i = 0; c && i < nhandled; i++)
		if (handled[i].client == c->win)
			return i;
	return -1;
}

/* What c's frame adds above it (the bar and the outline) and at its other
 * sides (the outline): 0 without one. */
static int
titleof(Client *c)
{
	int i = clientindex(c);

	return i >= 0 && handled[i].titled ? titleh + titleedge : 0;
}

static int
edgeof(Client *c)
{
	int i = clientindex(c);

	return i >= 0 && handled[i].titled ? titleedge : 0;
}

/* 1 when the window asks for no title through _MOTIF_WM_HINTS (the flags'
 * decorations bit set, and neither all nor the title among them), 2 when it
 * is one of untitled[]; terminals' ask is ignored. */
static int
nodecor(Window w)
{
	XClassHint ch = { NULL, NULL };
	Atom real;
	int format, no = 0;
	unsigned long n, extra, k;
	long *p = NULL;

	if (XGetWindowProperty(dpy, w, motifatom, 0, 5, False, AnyPropertyType,
		&real, &format, &n, &extra, (unsigned char **)&p) == Success && p) {
		no = n >= 3 && format == 32 && (p[0] & 2) && !(p[2] & (1 | 8));
		XFree(p);
	}
	if (XGetClassHint(dpy, w, &ch)) {
		for (k = 0; k < LENGTH(untitled); k++)
			if (ch.res_name && !strcmp(ch.res_name, untitled[k]))
				no = 2;
		for (k = 0; no == 1 && k < LENGTH(terminals); k++)
			if ((ch.res_class && !strcmp(ch.res_class, terminals[k])) ||
			    (ch.res_name && !strcmp(ch.res_name, terminals[k])))
				no = 0;
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	return no;
}

static Window sentconsole;   /* the window sent to the console; see there */

static int
wantstitle(Client *c, int i)
{
	return titlebars && c->win != sentconsole && !handled[i].nodecor && !isoverview(c) &&
	       !(WIDTH(c) >= c->mon->mw && HEIGHT(c) >= c->mon->mh);
}

/* The window's icon at titleiconpx, premultiplied: the dock's (_SXN_ICON,
 * which the dock puts on each window it knows by its desktop file: a
 * CARDINAL, 1 for a silhouette, then a picture as _NET_WM_ICON's), so the
 * bar shows the icon the dock does, in its style; else the window's own
 * _NET_WM_ICON, the smallest picture at least that size (else the
 * largest). Fitted into the square, each pixel the average of those it
 * covers. */
static void
readicon(int i)
{
	Atom real;
	int format, px = titleiconpx, fw, fh, ox, oy, x, y, sx, sy, sx0, sx1, sy0, sy1, dock = 0;
	unsigned long n, extra, *d = NULL, *p, *best = NULL, iw, ih, bw = 0, bh2 = 0, v, a, s[4], cnt;
	unsigned int *out;

	free(handled[i].icon);
	handled[i].icon = NULL;
	handled[i].iconpx = px;
	handled[i].iconmono = 0;
	if (XGetWindowProperty(dpy, handled[i].client, sxniconatom, 0, 3 + 256 * 256, False, XA_CARDINAL,
		&real, &format, &n, &extra, (unsigned char **)&d) == Success && d) {
		if (format == 32 && n >= 3 && d[0] <= 1 && d[1] && d[2] && d[1] <= 256 && d[2] <= 256 &&
		    n >= 3 + d[1] * d[2]) {
			handled[i].iconmono = d[0];
			dock = 1;
			best = d + 3;
			bw = d[1];
			bh2 = d[2];
		} else {
			XFree(d);
			d = NULL;
		}
	}
	if (!d && (XGetWindowProperty(dpy, handled[i].client, neticonatom, 0, 1L << 20, False, XA_CARDINAL,
		&real, &format, &n, &extra, (unsigned char **)&d) != Success || !d))
		return;
	for (p = d; !dock && format == 32 && p + 2 <= d + n; p += 2 + iw * ih) {
		iw = p[0];
		ih = p[1];
		if (!iw || !ih || iw > 4096 || ih > 4096 || iw * ih > (unsigned long)(d + n - p - 2))
			break;
		if (!best || (MIN(iw, ih) >= (unsigned long)px ?
		    MIN(bw, bh2) < (unsigned long)px || iw * ih < bw * bh2 :
		    MIN(bw, bh2) < (unsigned long)px && iw * ih > bw * bh2)) {
			best = p + 2;
			bw = iw;
			bh2 = ih;
		}
	}
	if (best) {
		fw = bw >= bh2 ? px : MAX(1, (int)(bw * px / bh2));
		fh = bh2 >= bw ? px : MAX(1, (int)(bh2 * px / bw));
		ox = (px - fw) / 2;
		oy = (px - fh) / 2;
		out = ecalloc(px * px, sizeof *out);
		for (y = 0; y < fh; y++)
			for (x = 0; x < fw; x++) {
				sx0 = x * bw / fw;
				sx1 = MAX(sx0 + 1, (int)((x + 1) * bw / fw));
				sy0 = y * bh2 / fh;
				sy1 = MAX(sy0 + 1, (int)((y + 1) * bh2 / fh));
				s[0] = s[1] = s[2] = s[3] = cnt = 0;
				for (sy = sy0; sy < sy1; sy++)
					for (sx = sx0; sx < sx1; sx++, cnt++) {
						v = best[sy * bw + sx] & 0xffffffff;
						a = v >> 24;
						s[0] += a;
						s[1] += (v >> 16 & 0xff) * a / 255;
						s[2] += (v >> 8 & 0xff) * a / 255;
						s[3] += (v & 0xff) * a / 255;
					}
				out[(oy + y) * px + ox + x] = (unsigned int)(s[0] / cnt << 24 |
					s[1] / cnt << 16 | s[2] / cnt << 8 | s[3] / cnt);
			}
		handled[i].icon = out;
	}
	XFree(d);
}

static void
hexrgb(const char *s, double c[3])
{
	unsigned int v = 0;

	sscanf(s + 1, "%6x", &v);
	c[0] = (v >> 16 & 0xff) / 255.0;
	c[1] = (v >> 8 & 0xff) / 255.0;
	c[2] = (v & 0xff) / 255.0;
}

/* a, t of the way to b */
static void
titlecolor(XftColor *x, const double a[3], const double b[3], double t)
{
	XRenderColor r = {
		(unsigned short)((a[0] + (b[0] - a[0]) * t) * 0xffff),
		(unsigned short)((a[1] + (b[1] - a[1]) * t) * 0xffff),
		(unsigned short)((a[2] + (b[2] - a[2]) * t) * 0xffff), 0xffff,
	};

	XftColorAllocValue(dpy, DefaultVisual(dpy, screen), DefaultColormap(dpy, screen), &r, x);
}

/* The buttons c's bar shows, left to right, the first's cell at *x0, each
 * cell wide: those that fit, the close button last to go. */
static int
titlebuttons(Client *c, int *kinds, int *x0, int *cell)
{
	int all[4], n = 0, fit, vh = titleh;

	all[n++] = TitleMin;
	if (!c->isfixed)
		all[n++] = TitleMax;
	if (c->mon->lt[c->mon->sellt]->arrange)
		all[n++] = TitleTile;
	all[n++] = TitleClose;
	*cell = MAX(1, vh);
	fit = MAX(0, (c->w - 2 * titlepad) / *cell);
	if (n > fit) {
		memmove(all, all + n - fit, fit * sizeof *all);
		n = fit;
	}
	memcpy(kinds, all, n * sizeof *all);
	*x0 = c->w - titlepad - n * *cell;
	return n;
}

/* The button at x, y in the bar of handled[i], or -1. */
static int
titlebuttonat(int i, int x, int y)
{
	Client *c = wintoclient(handled[i].client);
	int kinds[4], n, x0, cell;

	if (!c || y < 0 || y >= titleh)
		return -1;
	n = titlebuttons(c, kinds, &x0, &cell);
	return x >= x0 && x < x0 + n * cell ? kinds[(x - x0) / cell] : -1;
}

static void
mixrgb(double out[3], const double a[3], const double b[3], double t)
{
	int k;

	for (k = 0; k < 3; k++)
		out[k] = a[k] + (b[k] - a[k]) * t;
}

/* The bar: its colour a shade lighter than the theme's background, toward
 * its muted grey; the icon in the first cell; the buttons' thin glyphs, a
 * soft square behind the one under the pointer. The outline (the frame's
 * border, and its colour behind the window) is a lighter grey. */
static void
drawtitle(int i)
{
	Client *c = wintoclient(handled[i].client);
	Visual *vis = DefaultVisual(dpy, screen);
	Colormap cmap = DefaultColormap(dpy, screen);
	double bg[3], fg[3], mu[3], bar[3];
	XftColor back, line, idle, hot, hover, press, tint, *col;
	XftDraw *d;
	XGlyphInfo gi;
	XImage *img;
	char name[64];
	const char *g;
	unsigned int v, a;
	int kinds[4], n, x0, cell, k, x, y, w, h, vh = titleh, px = titleiconpx, box, bx, by;

	handled[i].dirty = 0;
	if (!c || !handled[i].title)
		return;
	w = WIDTH(c);
	h = titleh + titleunder;
	if (w <= 0)
		return;
	if (handled[i].pix && (handled[i].pw != w || handled[i].ph != h)) {
		XFreePixmap(dpy, handled[i].pix);
		handled[i].pix = 0;
	}
	if (!handled[i].pix) {
		handled[i].pix = XCreatePixmap(dpy, root, w, h, DefaultDepth(dpy, screen));
		handled[i].pw = w;
		handled[i].ph = h;
	}
	if (titlefontpx != titleglyphpx) {
		if (titlefont)
			XftFontClose(dpy, titlefont);
		snprintf(name, sizeof name, "JetBrainsMono Nerd Font:pixelsize=%d", titleglyphpx);
		titlefont = XftFontOpenName(dpy, screen, name);
		titlefontpx = titleglyphpx;
	}
	if (handled[i].iconpx != titleiconpx)
		readicon(i);
	hexrgb(normbg, bg);
	hexrgb(normfg, fg);
	hexrgb(normborder, mu);
	mixrgb(bar, bg, mu, handled[i].focused > 0 ? 0.3 : 0.18);
	titlecolor(&back, bar, bar, 0);
	titlecolor(&line, bg, mu, 0.62);
	titlecolor(&idle, bar, fg, handled[i].focused > 0 ? 0.5 : 0.28);
	titlecolor(&hot, bar, fg, 0.92);
	titlecolor(&hover, bar, fg, 0.09);
	titlecolor(&press, bar, fg, 0.17);
	titlecolor(&tint, bar, fg, handled[i].focused > 0 ? 1 : 0.5);
	if (handled[i].outline != line.pixel) {
		handled[i].outline = line.pixel;
		XSetWindowBorder(dpy, handled[i].title, line.pixel);
		XSetWindowBackground(dpy, handled[i].title, line.pixel);
		XClearArea(dpy, handled[i].title, 0, h, 0, 0, False);
	}
	XSetForeground(dpy, drw->gc, back.pixel);
	XFillRectangle(dpy, handled[i].pix, drw->gc, 0, 0, w, h);
	n = titlebuttons(c, kinds, &x0, &cell);
	/* the icon, in the first cell, over the bar's colour; only where the
	 * visual is the usual 24-bit one */
	if (handled[i].icon && x0 >= titlepad + cell && vis->red_mask == 0xff0000 &&
	    vis->green_mask == 0xff00 && vis->blue_mask == 0xff &&
	    (img = XCreateImage(dpy, vis, DefaultDepth(dpy, screen), ZPixmap, 0, NULL, px, px, 32, 0))) {
		img->data = ecalloc(img->bytes_per_line, px);
		for (y = 0; y < px; y++)
			for (x = 0; x < px; x++) {
				v = handled[i].icon[y * px + x];
				a = v >> 24;
				if (handled[i].iconmono)   /* its alpha, in the tint */
					v = a << 24 | (tint.color.red >> 8) * a / 255 << 16 |
					    (tint.color.green >> 8) * a / 255 << 8 | (tint.color.blue >> 8) * a / 255;
				XPutPixel(img, x, y,
					((v >> 16 & 0xff) + (back.color.red >> 8) * (255 - a) / 255) << 16 |
					((v >> 8 & 0xff) + (back.color.green >> 8) * (255 - a) / 255) << 8 |
					((v & 0xff) + (back.color.blue >> 8) * (255 - a) / 255));
			}
		XPutImage(dpy, handled[i].pix, drw->gc, img, 0, 0,
			titlepad + (cell - px) / 2, (vh - px) / 2, px, px);
		XDestroyImage(img);
	}
	/* the square under the pointer, its corners cut */
	box = MAX(1, cell - 2 * (cell / 5));
	for (k = 0; k < n; k++) {
		if (kinds[k] != handled[i].hot && kinds[k] != handled[i].pressed)
			continue;
		bx = x0 + k * cell + (cell - box) / 2;
		by = (vh - box) / 2;
		XSetForeground(dpy, drw->gc, (kinds[k] == handled[i].pressed ? press : hover).pixel);
		XFillRectangle(dpy, handled[i].pix, drw->gc, bx + 1, by, box - 2, box);
		XFillRectangle(dpy, handled[i].pix, drw->gc, bx, by + 1, box, box - 2);
	}
	if (titlefont && (d = XftDrawCreate(dpy, handled[i].pix, vis, cmap))) {
		for (k = 0; k < n; k++) {
			g = kinds[k] == TitleMax && handled[i].maxed ? titlerestore : titleglyph[kinds[k]];
			col = kinds[k] == handled[i].hot || kinds[k] == handled[i].pressed ? &hot : &idle;
			XftTextExtentsUtf8(dpy, titlefont, (const FcChar8 *)g, strlen(g), &gi);
			XftDrawStringUtf8(d, col, titlefont,
				x0 + k * cell + (cell - gi.width) / 2 + gi.x,
				(vh - gi.height) / 2 + gi.y, (const FcChar8 *)g, strlen(g));
		}
		XftDrawDestroy(d);
	}
	XftColorFree(dpy, vis, cmap, &back);
	XftColorFree(dpy, vis, cmap, &line);
	XftColorFree(dpy, vis, cmap, &idle);
	XftColorFree(dpy, vis, cmap, &hot);
	XftColorFree(dpy, vis, cmap, &hover);
	XftColorFree(dpy, vis, cmap, &press);
	XftColorFree(dpy, vis, cmap, &tint);
	XCopyArea(dpy, handled[i].pix, handled[i].title, drw->gc, 0, 0, w, h, 0, 0);
}

/* What the server lost of a bar comes back from its picture. */
static void
titleexpose(XEvent *e)
{
	int i = titleindex(e->xexpose.window);

	if (i < 0) {
		expose(e);
		return;
	}
	/* the bar's part; the server has painted the rest in the outline's colour */
	if (handled[i].pix && e->xexpose.y < handled[i].ph)
		XCopyArea(dpy, handled[i].pix, handled[i].title, drw->gc, e->xexpose.x, e->xexpose.y,
			e->xexpose.width, MIN(e->xexpose.height, handled[i].ph - e->xexpose.y),
			e->xexpose.x, e->xexpose.y);
}

/* The bar's border and glyphs follow the focus. */
static void
titlefocusone(int i, Client *c)
{
	int f = c == selmon->sel;

	if (f == handled[i].focused)
		return;
	handled[i].focused = f;
	handled[i].dirty = 1;
}

static void
titlefocus(void)
{
	Client *c;
	int i;

	for (i = 0; i < nhandled; i++)
		if (handled[i].tshown && (c = wintoclient(handled[i].client))) {
			titlefocusone(i, c);
			if (handled[i].dirty)
				drawtitle(i);
		}
}

/* Puts the bar in place, sending only what changed: restack, again right
 * below its window. */
static void
placetitle(int i, Client *c, int restack_)
{
	XSetWindowAttributes wa = {
		.override_redirect = True,
		/* the release too: a quick click's can come before the grab */
		.event_mask = ButtonPressMask|ButtonReleaseMask|EnterWindowMask|LeaveWindowMask|
		              PointerMotionMask|ExposureMask,
		.cursor = cursor[CurNormal]->cursor,
	};
	XClassHint ch = { "sxn-titlebar", "sxn-titlebar" };
	XWindowChanges wc = {   /* the outline's outer corner, the bar and the window inside */
		.x = c->x - titleedge, .y = c->y - titleh - titleedge,
		.width = WIDTH(c), .height = titleh + HEIGHT(c), .border_width = titleedge,
		.sibling = c->win, .stack_mode = Below,
	};
	unsigned int mask = 0;

	if (!handled[i].title) {
		handled[i].title = XCreateWindow(dpy, root, -1, -1, 1, 1, 0, DefaultDepth(dpy, screen),
			InputOutput, DefaultVisual(dpy, screen), CWOverrideRedirect|CWEventMask|CWCursor, &wa);
		XSetClassHint(dpy, handled[i].title, &ch);
		handled[i].focused = -1;
		handled[i].tx = handled[i].ty = -1;
		handled[i].tw = handled[i].tth = 1;
		handled[i].tbw = 0;
		handled[i].outline = ~0UL;
	}
	if (wc.x != handled[i].tx || wc.y != handled[i].ty)
		mask |= CWX|CWY;
	if (wc.width != handled[i].tw || wc.height != handled[i].tth)
		mask |= CWWidth|CWHeight;
	if (wc.border_width != handled[i].tbw)
		mask |= CWBorderWidth;
	if (restack_ || !handled[i].tshown)
		mask |= CWSibling|CWStackMode;
	if (mask)
		XConfigureWindow(dpy, handled[i].title, mask, &wc);
	handled[i].tx = wc.x;
	handled[i].ty = wc.y;
	handled[i].tw = wc.width;
	handled[i].tth = wc.height;
	handled[i].tbw = wc.border_width;
	titlefocusone(i, c);
	if (handled[i].dirty || handled[i].pw != wc.width || handled[i].ph != titleh + titleunder)
		drawtitle(i);
	if (!handled[i].tshown)
		XMapWindow(dpy, handled[i].title);
	handled[i].tshown = 1;
}

static void
hidetitle(int i)
{
	if (!handled[i].tshown)
		return;
	handled[i].tx = -2 * (handled[i].tw + 2 * handled[i].tbw) - 1;
	handled[i].ty = 0;
	XMoveWindow(dpy, handled[i].title, handled[i].tx, handled[i].ty);
	handled[i].tshown = 0;
	handled[i].hot = handled[i].pressed = -1;
}

/* A window getting a bar moves down so the bar is below dwm's: new floating
 * windows start at the top of the window area. One too tall gets shorter. */
static void
fittitle(Client *c)
{
	Monitor *m = c->mon;
	int top = m->wy + titleh + titleedge, bottom = m->wy + m->wh - titleedge, h = c->h;

	if (c->y >= top)
		return;
	if (top + h + 2 * c->bw > bottom)
		h = MAX(1, bottom - top - 2 * c->bw);
	resize(c, c->x, top, c->w, h, 0);
}

/* The window lends its border to its frame while it has a bar: no border of
 * its own, so dwm's focus colours never show on it, the content staying where
 * it was. Back when it has none, tiled or undecorated (not while fullscreen,
 * or hidden on another tag or minimized: it comes back with its bar). */
static void
takeborder(Client *c, int i)
{
	int bw = c->bw;

	handled[i].bwtaken = bw;
	c->bw = 0;
	resizeclient(c, c->x + bw, c->y + bw, c->w, c->h);
}

static void
giveborder(Client *c, int i)
{
	int bw = handled[i].bwtaken;

	handled[i].bwtaken = 0;
	c->bw = bw;
	if (ISVISIBLE(c)) {
		resizeclient(c, c->x - bw, c->y - bw, c->w, c->h);
	} else {   /* dwm keeps a hidden window's place in c->x, c->y */
		c->x -= bw;
		c->y -= bw;
		XSetWindowBorderWidth(dpy, c->win, bw);
	}
	XSetWindowBorder(dpy, c->win, scheme[c == selmon->sel ? SchemeSel : SchemeNorm][ColBorder].pixel);
}

/* The windows' borders went from a width to another: those lent, too. */
static void
lentborders(int from, int to)
{
	int i;

	for (i = 0; i < nhandled; i++)
		if (handled[i].bwtaken == from)
			handled[i].bwtaken = to;
}

/* The icon or the decorations ask changed. */
static void
titleproperty(Window w, Atom a)
{
	int i;

	for (i = 0; i < nhandled && handled[i].client != w; i++);
	if (i == nhandled)
		return;
	if (a == neticonatom || a == sxniconatom) {
		handled[i].iconpx = 0;
		handled[i].dirty = 1;
	} else {
		handled[i].nodecor = nodecor(w);
	}
}

/* restack: put them above their windows again, after anything that may have
 * changed the stacking order. Their title bars go right below, every time. */
static void
synchandles(int restack_)
{
	XSetWindowAttributes wa = { .override_redirect = True, .event_mask = ButtonPressMask };
	XWindowChanges wc;
	Monitor *m;
	Client *c;
	int i, k, x, y, w, h, want, titled, top, e, moved, rearrange = 0;

	if (!motifatom) {
		motifatom = XInternAtom(dpy, "_MOTIF_WM_HINTS", False);
		neticonatom = XInternAtom(dpy, "_NET_WM_ICON", False);
		sxniconatom = XInternAtom(dpy, "_SXN_ICON", False);
	}
	for (i = 0; i < nhandled; i++)   /* windows gone */
		if (!wintoclient(handled[i].client)) {
			for (k = 0; k < NHANDLE; k++)
				XDestroyWindow(dpy, handled[i].h[k]);
			if (handled[i].title)
				XDestroyWindow(dpy, handled[i].title);
			if (handled[i].pix)
				XFreePixmap(dpy, handled[i].pix);
			free(handled[i].icon);
			handled[i--] = handled[--nhandled];
		}
	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next) {
			want = ISVISIBLE(c) && floatlike(c) && !c->isfullscreen;
			for (i = 0; i < nhandled && handled[i].client != c->win; i++);
			if (i == nhandled) {
				if (!want || nhandled == MAXHANDLED)
					continue;
				memset(&handled[nhandled], 0, sizeof handled[nhandled]);
				handled[nhandled].client = c->win;
				handled[nhandled].w = -1;
				handled[nhandled].hot = handled[nhandled].pressed = -1;
				handled[nhandled].nodecor = nodecor(c->win);
				for (k = 0; k < NHANDLE; k++) {
					wa.cursor = edgecursor(handleedge[k]);
					handled[nhandled].h[k] = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, 0, InputOnly,
						CopyFromParent, CWOverrideRedirect|CWEventMask|CWCursor, &wa);
				}
				nhandled++;
			}
			if (handled[i].bwtaken && !c->isfullscreen && !(floatlike(c) && wantstitle(c, i))) {
				giveborder(c, i);
				rearrange |= !floatlike(c) && ISVISIBLE(c);
			}
			titled = want && wantstitle(c, i);
			if (titled && !handled[i].bwtaken && c->bw > 0)
				takeborder(c, i);
			if (titled && !handled[i].titled)
				fittitle(c);
			if (!titled)
				hidetitle(i);
			if (titled != handled[i].titled)
				handled[i].w = -1;
			handled[i].titled = titled;
			if (!want) {
				hidehandles(i);
				continue;
			}
			moved = handled[i].x != c->x || handled[i].y != c->y ||
			        handled[i].w != WIDTH(c) || handled[i].hgt != HEIGHT(c) ||
			        handled[i].bw != c->bw;
			if (!moved && !restack_ && handled[i].shown && !handled[i].dirty)
				continue;
			if (handled[i].maxed && (c->x != handled[i].mx || c->y != handled[i].my ||
			    c->w != handled[i].mw || c->h != handled[i].mh)) {
				handled[i].maxed = 0;   /* moved or resized since: maximize again */
				handled[i].dirty = 1;
			}
			handled[i].x = c->x;
			handled[i].y = c->y;
			handled[i].w = WIDTH(c);
			handled[i].hgt = HEIGHT(c);
			handled[i].bw = c->bw;
			if (titled)
				placetitle(i, c, restack_);
			top = titled ? titleh + titleedge : 0;   /* round the frame */
			e = titled ? titleedge : 0;
			wc.sibling = c->win;
			wc.stack_mode = Above;
			for (k = 0; k < NHANDLE; k++) {
				handlebox(k, c->x - e, c->y - top, WIDTH(c) + 2 * e, HEIGHT(c) + top + e, &x, &y, &w, &h);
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
	titlefocus();
	if (rearrange) {   /* a window tiled again with its border back */
		arrange(NULL);
		synchandles(1);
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

/* The scrolling layout's widths by the pointer: c's column's right edge
 * moves as it does, or with fromleft its left edge, the right one staying
 * put. The view holds still meanwhile, and moves to show the column when
 * it's let go. */
static void
dragcolumn(Client *c, int fromleft)
{
	Monitor *m = c->mon;
	Strip *s = stripof(m);
	int g = gaps ? gappx : 0, aw = m->ww - 2 * g, w0 = WIDTH(c), x0, y0, i, pw, old;
	Time lasttime = 0;
	XEvent ev;

	if (stripfind(s, c->win, NULL) < 0 || !getrootptr(&x0, &y0) || XGrabPointer(dpy, root, False, MOUSEMASK, GrabModeAsync,
		GrabModeAsync, None, edgecursor(EdgeSplit), CurrentTime) != GrabSuccess)
		return;
	if (c != selmon->sel) {
		focus(c);
		restack(m);
	}
	revealed(m) = c->win;
	scrollhold = SizeHold;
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
			if ((i = stripfind(s, c->win, NULL)) < 0)
				break;
			pw = w0 + (fromleft ? x0 - ev.xmotion.x_root : ev.xmotion.x_root - x0);
			old = colpx(s->col[i].w, aw, g);
			s->col[i].w = MAX(0.1f, MIN(1.0f, (float)(pw + g) / (aw + g)));
			s->col[i].wasw = 0;
			if (fromleft)
				s->off += colpx(s->col[i].w, aw, g) - old;
			arrange(m);
			break;
		}
	} while (ev.type != ButtonRelease);
	XUngrabPointer(dpy, CurrentTime);
	scrollhold = 0;
	stripchanged(m);
	while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
}

/* Drags c's given edges, the opposite ones staying put. A tiled window
 * becomes floating once pulled past snap, as with dwm's resizemouse(). */
static void
dragedges(Client *c, int edges)
{
	int ox = c->x, oy = c->y, ow = c->w, oh = c->h, px, py, x, y, w, h, t;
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
			if (edges & EdgeT && (t = titleof(c)))   /* its bar stays below dwm's */
				h = MAX(1, MIN(h, oy + oh - (c->mon->wy + t)));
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

/* Moves c with the pointer pressed at px, py, as dwm's movemouse() does
 * (snapping to the window area's edges, a tiled window floating once pulled
 * past snap), but its bar and handles follow each step, the bar's top snaps
 * and stays below dwm's bar, and a press that moves less than 3px is a
 * click. Returns whether it moved, the button's release time in *up. */
static int
dragmove(Client *c, int px, int py, Time *up)
{
	int ocx = c->x, ocy = c->y, nx, ny, t, e, moved = 0;
	Time lasttime = 0;
	Monitor *m;
	XEvent ev;

	if (XGrabPointer(dpy, root, False, MOUSEMASK, GrabModeAsync, GrabModeAsync,
		None, cursor[CurMove]->cursor, CurrentTime) != GrabSuccess)
		return 0;
	do {
		XMaskEvent(dpy, MOUSEMASK|ExposureMask|SubstructureRedirectMask, &ev);
		switch (ev.type) {
		case ConfigureRequest:
		case Expose:
		case MapRequest:
			handler[ev.type](&ev);
			break;
		case MotionNotify:
			if ((ev.xmotion.time - lasttime) <= (1000 / refreshrate))
				continue;
			lasttime = ev.xmotion.time;
			if (!moved && abs(ev.xmotion.x_root - px) < 3 && abs(ev.xmotion.y_root - py) < 3)
				continue;
			moved = 1;
			t = titleof(c);   /* the frame's edges snap, not the window's */
			e = edgeof(c);
			m = selmon;
			nx = ocx + ev.xmotion.x_root - px;
			ny = ocy + ev.xmotion.y_root - py;
			if (abs(m->wx - (nx - e)) < (int)snap)
				nx = m->wx + e;
			else if (abs((m->wx + m->ww) - (nx + WIDTH(c) + e)) < (int)snap)
				nx = m->wx + m->ww - WIDTH(c) - e;
			if (abs(m->wy - (ny - t)) < (int)snap)
				ny = m->wy + t;
			else if (abs((m->wy + m->wh) - (ny + HEIGHT(c) + e)) < (int)snap)
				ny = m->wy + m->wh - HEIGHT(c) - e;
			m = recttomon(ev.xmotion.x_root, ev.xmotion.y_root, 1, 1);
			if (t && ny - t < m->wy)
				ny = m->wy + t;
			if (!c->isfloating && selmon->lt[selmon->sellt]->arrange
			&& (abs(nx - c->x) > (int)snap || abs(ny - c->y) > (int)snap))
				togglefloating(NULL);
			if (floatlike(c)) {
				resize(c, nx, ny, c->w, c->h, 1);
				synchandles(0);
			}
			break;
		}
	} while (ev.type != ButtonRelease);
	*up = ev.xbutton.time;
	XUngrabPointer(dpy, CurrentTime);
	while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
	if ((m = recttomon(c->x, c->y, c->w, c->h)) != selmon) {
		sendmon(c, m);
		selmon = m;
		focus(NULL);
	}
	return moved;
}

static void dragtiled(Client *c, int px, int py);

/* Super + left drag, in place of movemouse(): a floating window moves, its
 * bar with it, and a tiled one goes to another place in the layout
 * ("Rearranging" below). With Alt a tiled one is lifted out to float. */
static void
movewindow(const Arg *arg)
{
	Client *c = selmon->sel;
	Time up;
	int px, py;

	if (!c || c->isfullscreen || !getrootptr(&px, &py))
		return;
	if (!floatlike(c) && !arg->i) {
		dragtiled(c, px, py);
		return;
	}
	restack(selmon);
	dragmove(c, px, py, &up);
}

/* Maximized: the window area inside the gaps, its bar included; again,
 * back where it was. */
static void
togglemax(Client *c)
{
	Monitor *m = c->mon;
	int i = clientindex(c), g = gaps ? gappx : 0, t = titleof(c), e = edgeof(c);

	if (i < 0 || c->isfixed || c->isfullscreen)
		return;
	if (handled[i].maxed) {
		handled[i].maxed = 0;
		resize(c, handled[i].rx, handled[i].ry, handled[i].rw, handled[i].rh, 0);
	} else {
		handled[i].rx = c->x;
		handled[i].ry = c->y;
		handled[i].rw = c->w;
		handled[i].rh = c->h;
		resize(c, m->wx + g + e, m->wy + g + t, m->ww - 2 * g - 2 * e - 2 * c->bw,
			m->wh - 2 * g - t - e - 2 * c->bw, 0);
		handled[i].maxed = 1;
		handled[i].mx = c->x;
		handled[i].my = c->y;
		handled[i].mw = c->w;
		handled[i].mh = c->h;
	}
	handled[i].dirty = 1;
	synchandles(0);
}

/* A press on a button: it acts if the button comes up on it. */
static void
titleclick(Client *c, Window w, int b)
{
	XEvent ev;
	int i = titleindex(w), in = 1, now;

	if (i < 0)
		return;
	handled[i].pressed = handled[i].hot = b;
	drawtitle(i);
	if (XGrabPointer(dpy, w, False, MOUSEMASK, GrabModeAsync, GrabModeAsync,
		None, None, CurrentTime) != GrabSuccess) {
		handled[i].pressed = -1;
		drawtitle(i);
		return;
	}
	do {
		XMaskEvent(dpy, MOUSEMASK|ExposureMask|SubstructureRedirectMask, &ev);
		switch (ev.type) {
		case ConfigureRequest:
		case Expose:
		case MapRequest:
			handler[ev.type](&ev);
			break;
		case MotionNotify:
		case ButtonRelease:
			if ((i = titleindex(w)) < 0)
				break;
			now = titlebuttonat(i, ev.xbutton.x, ev.xbutton.y) == b;
			if (now != in || ev.type == ButtonRelease) {
				in = now;
				handled[i].pressed = in && ev.type == MotionNotify ? b : -1;
				handled[i].hot = in ? b : -1;
				drawtitle(i);
			}
			break;
		}
	} while (ev.type != ButtonRelease);
	XUngrabPointer(dpy, CurrentTime);
	if (!in || titleindex(w) < 0)
		return;
	switch (b) {
	case TitleMin:
		minimize(c);
		break;
	case TitleMax:
		togglemax(c);
		break;
	case TitleTile:
		togglefloating(NULL);   /* c is selmon->sel: focused by the press */
		break;
	case TitleClose:
		closeclient(c);
		break;
	}
}

/* A press on a bar focuses and raises its window; with the left button, a
 * button acts, a drag moves it and a double click maximizes it. */
static void
titlepress(XButtonPressedEvent *ev, int i)
{
	static Window lastwin;
	static Time lastup;
	Client *c = wintoclient(handled[i].client);
	Window w = handled[i].title;
	Time up = 0;
	int b;

	if (!c)
		return;
	if (c->mon != selmon) {
		unfocus(selmon->sel, 1);
		selmon = c->mon;
	}
	focus(c);
	restack(selmon);
	synchandles(1);
	if (ev->button != Button1 || (i = titleindex(w)) < 0)
		return;
	if ((b = titlebuttonat(i, ev->x, ev->y)) >= 0) {
		lastwin = None;
		titleclick(c, w, b);
	} else if (w == lastwin && ev->time - lastup < 400) {
		lastwin = None;
		togglemax(c);
	} else if (dragmove(c, ev->x_root, ev->y_root, &up)) {
		lastwin = None;
	} else {
		lastwin = w;
		lastup = up;
	}
}

/* The pointer over a bar: its button under the pointer lights up. Returns
 * whether e was a bar's. */
static int
titlehover(XEvent *e)
{
	Window w = e->type == MotionNotify ? e->xmotion.window : e->xcrossing.window;
	int i = titleindex(w), hot = -1;

	if (i < 0)
		return 0;
	if (e->type == MotionNotify)
		hot = titlebuttonat(i, e->xmotion.x, e->xmotion.y);
	else if (e->type == EnterNotify)
		hot = titlebuttonat(i, e->xcrossing.x, e->xcrossing.y);
	if (hot != handled[i].hot) {
		handled[i].hot = hot;
		drawtitle(i);
	}
	return 1;
}

/* dwm focuses the window the pointer enters; a bar's counts as its window's. */
static void
titleenter(XEvent *e)
{
	XCrossingEvent *ev = &e->xcrossing;
	Client *c, *was = selmon->sel;
	int i;

	if (titlehover(e)) {
		i = titleindex(ev->window);
		if (ev->mode == NotifyNormal && ev->detail != NotifyInferior &&
		    (c = wintoclient(handled[i].client)) && c != selmon->sel) {
			if (c->mon != selmon) {
				unfocus(selmon->sel, 1);
				selmon = c->mon;
			}
			focus(c);
		}
	} else {
		enternotify(e);
	}
	titlefocus();
	/* The scrolling layout: focus the pointer moved leaves the view where
	 * it is. While the window isn't whole in view a click on it is dwm's
	 * to see first, as an unfocused window's is, and brings it in
	 * (ewmhevent()). */
	if ((c = selmon->sel) && c != was && isscroll(c->mon) && !c->isfloating) {
		revealed(c->mon) = c->win;
		if (c->x < c->mon->wx || c->x + WIDTH(c) > c->mon->wx + c->mon->ww)
			grabbuttons(c, 0);
	}
}

/* The pointer's shape over the root, which every window without one of its own
 * shows too. */
static void
rootcursor(Cursor cur)
{
	static Cursor shown;

	if (cur != shown) {
		XDefineCursor(dpy, root, cur);
		shown = cur;
	}
}

static void
titleleave(XEvent *e)
{
	titlehover(e);
	/* off the gap onto a window: the arrow that resizes must not go along */
	if (e->xcrossing.window == root)
		rootcursor(cursor[CurNormal]->cursor);
}

/* The choice of title bars or none, kept for the next login. */
static void
titlestate(int save)
{
	const char *home = getenv("HOME");
	char path[PATH_MAX], word[8] = "";
	FILE *f;

	if (!home)
		return;
	snprintf(path, sizeof path, "%s/.local/state/scionux/titlebars", home);
	if (!save) {
		if ((f = fopen(path, "r"))) {
			if (fscanf(f, "%7s", word) == 1)
				titlebars = strcmp(word, "off") != 0;
			fclose(f);
		}
	} else if ((f = fopen(path, "w"))) {
		fprintf(f, "%s\n", titlebars ? "on" : "off");
		fclose(f);
	}
}

/* Super + D: the floating windows' title bars off, or on again. */
static void
toggletitles(const Arg *arg)
{
	titlebars = !titlebars;
	titlestate(1);
	synchandles(1);
}

/* Super + right drag: the edge or corner nearest the pointer. */
static void
resizeedge(const Arg *arg)
{
	Client *c = selmon->sel;
	int px, py, e = 0, fx, fy;

	if (!c || c->isfullscreen || !getrootptr(&px, &py))
		return;
	if (isscroll(c->mon) && !floatlike(c)) {   /* a column: its width, from the nearer side */
		dragcolumn(c, px < c->x + WIDTH(c) / 2);
		return;
	}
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
	int edges, i;

	if ((i = titleindex(ev->window)) >= 0) {
		titlepress(ev, i);
		return;
	}
	if (ev->button == Button1 && !CLEANMASK(ev->state) &&
	    ((edges = handleof(ev->window, &c)) ? c != NULL :
	     ev->window == root && (c = edgeat(ev->x_root, ev->y_root, &edges)))) {
		if (edges == EdgeSplit && isscroll(c->mon)) {
			dragcolumn(c, 0);
		} else if (edges == EdgeSplit) {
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
	XMotionEvent *ev = &e->xmotion;
	int edges = 0;

	if (titlehover(e))
		return;
	motionnotify(e);
	if (ev->window != root)
		return;
	edgeat(ev->x_root, ev->y_root, &edges);
	rootcursor(edgecursor(edges));
}

static void consolemaprequest(XEvent *e);
static void overviewconfigurerequest(XEvent *e);
static void dockclientmessage(XEvent *e);
static void ewmhevent(XEvent *e);
static void (*ewmhnext[LASTEvent])(XEvent *);

__attribute__((constructor)) static void
setuphooks(void)
{
	const char *ts = getenv("SXN_TEXTSIZE");
	Display *d = XOpenDisplay(NULL);   /* dwm opens its own after this */

	if (d) {
		readscale(d);
		XCloseDisplay(d);
	}
	settextsize(ts ? atoi(ts) : 0);
	loadtheme();
	titlestate(0);
	handler[PropertyNotify] = themepropertynotify;
	handler[KeyPress] = keydown;
	handler[KeyRelease] = keyup;
	handler[MapRequest] = consolemaprequest;
	handler[ConfigureRequest] = overviewconfigurerequest;
	handler[ClientMessage] = dockclientmessage;
	handler[ButtonPress] = edgebuttonpress;
	handler[MotionNotify] = edgemotion;
	handler[EnterNotify] = titleenter;
	handler[Expose] = titleexpose;
	handler[LeaveNotify] = titleleave;
	/* Every event goes through ewmhevent(), those dwm has no handler for too:
	 * its update waits for the last of a burst, whatever that one is. */
	int i;
	for (i = KeyPress; i < LASTEvent; i++) {
		ewmhnext[i] = handler[i];
		handler[i] = ewmhevent;
	}
}

/* Keybindings come in planes:
 *   Super + key               the system: windows, tags, layouts, menus
 *   Super + Shift + key       apps
 *   Super + Ctrl + key        panels and system menus
 *   Super + Ctrl + Alt + key  quick actions
 * Adding Alt gives a variant of the same binding. Super is the Command key. */
#define MODKEY Mod4Mask
#define SHIFT  ShiftMask
#define CTRL   ControlMask
#define ALT    Mod1Mask

/* Workspaces are dwm's tags. Super + Shift + number moves a window
 * and follows it; with Alt it moves without following. Ctrl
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

/* Steps through the layouts above, wrapping around (Super + L). */
static void
cyclelayout(const Arg *arg)
{
	int n = (int)LENGTH(layouts), i;
	Arg next;

	for (i = 0; i < n && &layouts[i] != selmon->lt[selmon->sellt]; i++);
	next.v = &layouts[(i + n + arg->i) % n];
	setlayout(&next);
}

/* The scrolling layout's keys (see "Scrolling" above). Outside it, Super +
 * the arrows walk the windows as before, with Shift they move the focused one
 * (see "Rearranging" below), and Super + minus / equal size the main area;
 * the others do nothing. */
static void movetiled(int dx, int dy);

/* The focused window's place on m's strip, or, with a floating window
 * focused, the place of the tiled one focused last. */
static Client *
stripfocus(Monitor *m, Strip *s, int *col, int *row)
{
	Client *c;

	for (c = m->stack; c; c = c->snext)
		if (stripclient(m, c->win) && !c->isfloating && (*col = stripfind(s, c->win, row)) >= 0)
			return c;
	return NULL;
}

/* The window of a column focused last. */
static Client *
colfocus(Monitor *m, Column *col)
{
	Client *c;
	int k;

	for (c = m->stack; c; c = c->snext)
		for (k = 0; k < col->n; k++)
			if (col->win[k] == c->win && stripclient(m, c->win) && !c->isfloating)
				return c;
	return NULL;
}

/* The next column from i in the direction d with a window laid out; -1 for none. */
static int
nextcol(Monitor *m, Strip *s, int i, int d)
{
	for (i += d; i >= 0 && i < s->ncol; i += d)
		if (colfocus(m, &s->col[i]))
			return i;
	return -1;
}

static int
stripready(Monitor *m, Strip **s, Client **c, int *col, int *row)
{
	if (!isscroll(m) || (m->sel && m->sel->isfullscreen && lockfullscreen))
		return 0;
	*s = stripof(m);
	return (*c = stripfocus(m, *s, col, row)) != NULL;
}

/* Super + Left / Right: the column beside. */
static void
scrollcolumn(const Arg *arg)
{
	Strip *s;
	Client *c;
	int i, r;

	if (!isscroll(selmon)) {
		focusstack(arg);
		return;
	}
	if (stripready(selmon, &s, &c, &i, &r) && (i = nextcol(selmon, s, i, arg->i)) >= 0) {
		focus(colfocus(selmon, &s->col[i]));
		stripchanged(selmon);
	}
}

/* Super + Up / Down: the window above or below in the column. */
static void
scrollrow(const Arg *arg)
{
	Strip *s;
	Client *c, *to;
	int i, r, k;

	if (!isscroll(selmon)) {
		focusstack(arg);
		return;
	}
	if (!stripready(selmon, &s, &c, &i, &r))
		return;
	for (k = r + arg->i; k >= 0 && k < s->col[i].n; k += arg->i)
		if ((to = stripclient(selmon, s->col[i].win[k])) && !to->isfloating) {
			focus(to);
			stripchanged(selmon);
			return;
		}
}

/* Super + Home / End: the first or last column. */
static void
scrollend(const Arg *arg)
{
	Strip *s;
	Client *c;
	int i, r;

	if (stripready(selmon, &s, &c, &i, &r) &&
	    (i = nextcol(selmon, s, arg->i < 0 ? -1 : s->ncol, arg->i < 0 ? 1 : -1)) >= 0) {
		focus(colfocus(selmon, &s->col[i]));
		stripchanged(selmon);
	}
}

/* Super + Shift + Left / Right: the column changes places with the one
 * beside it; in the other layouts the window does. */
static void
scrollmovecolumn(const Arg *arg)
{
	Strip *s;
	Client *c;
	Column t;
	int i, r, j;

	if (!isscroll(selmon)) {
		movetiled(arg->i, 0);
		return;
	}
	if (!stripready(selmon, &s, &c, &i, &r) || (j = nextcol(selmon, s, i, arg->i)) < 0)
		return;
	t = s->col[i];
	if (j > i)
		memmove(&s->col[i], &s->col[i + 1], (j - i) * sizeof t);
	else
		memmove(&s->col[j + 1], &s->col[j], (i - j) * sizeof t);
	s->col[j] = t;
	stripchanged(selmon);
}

/* Super + Shift + Up / Down: the window changes places with the one above
 * or below it, here in its column. */
static void
scrollmoverow(const Arg *arg)
{
	Strip *s;
	Client *c, *to;
	int i, r, k;

	if (!isscroll(selmon)) {
		movetiled(0, arg->i);
		return;
	}
	if (!stripready(selmon, &s, &c, &i, &r))
		return;
	for (k = r + arg->i; k >= 0 && k < s->col[i].n; k += arg->i)
		if ((to = stripclient(selmon, s->col[i].win[k])) && !to->isfloating) {
			s->col[i].win[k] = c->win;
			s->col[i].win[r] = to->win;
			stripchanged(selmon);
			return;
		}
}

/* Super + [ and ]: a window sharing its column leaves it for a column of
 * its own on that side; a window alone goes into the column on that side,
 * at its foot. */
static void
scrollconsume(const Arg *arg)
{
	Strip *s;
	Client *c;
	int i, r, j;
	float w;

	if (!stripready(selmon, &s, &c, &i, &r))
		return;
	if (coltiled(selmon, &s->col[i]) > 1) {
		w = s->col[i].w;
		stripremove(s, i, r);
		stripinsert(s, arg->i < 0 ? i : i + 1, c->win, w);
	} else {
		if ((j = nextcol(selmon, s, i, arg->i)) < 0 || s->col[j].n == MAXROWS)
			return;
		s->col[j].win[s->col[j].n++] = c->win;
		stripremove(s, i, r);
	}
	stripchanged(selmon);
}

static Column *
focuscolumn(void)
{
	Strip *s;
	Client *c;
	int i, r;

	return stripready(selmon, &s, &c, &i, &r) ? &s->col[i] : NULL;
}

/* Super + R: the next width of colwidths[]; with Alt the one before. */
static void
scrollwidth(const Arg *arg)
{
	Column *col = focuscolumn();
	int n = LENGTH(colwidths), i;

	if (!col)
		return;
	if (arg->i > 0) {
		for (i = 0; i < n && colwidths[i] <= col->w + 0.01f; i++);
		i %= n;
	} else {
		for (i = n - 1; i >= 0 && colwidths[i] >= col->w - 0.01f; i--);
		i = i < 0 ? n - 1 : i;
	}
	col->w = colwidths[i];
	col->wasw = 0;
	stripchanged(selmon);
}

/* Super + Alt + F: the column as wide as the screen, and back. */
static void
scrollfill(const Arg *arg)
{
	Column *col = focuscolumn();

	if (!col)
		return;
	if (col->wasw > 0) {
		col->w = col->wasw;
		col->wasw = 0;
	} else {
		col->wasw = col->w;
		col->w = 1;
	}
	stripchanged(selmon);
}

/* Super + minus / equal: here the column's width, elsewhere the main
 * area's. */
static void
sizemain(const Arg *arg)
{
	Column *col;

	if (!isscroll(selmon)) {
		setmfact(arg);
		return;
	}
	if (!(col = focuscolumn()))
		return;
	col->w = MAX(0.1f, MIN(1.0f, col->w + arg->f));
	col->wasw = 0;
	stripchanged(selmon);
}

/* Super + Shift + wheel, Super + a sideways scroll: a column a step, at
 * most one each wheelms, from the column in view (dwm has just focused the
 * window under the pointer, which isn't where a step starts from). */
static void
scrollwheel(const Arg *arg)
{
	static const long wheelms = 150;
	static long last;
	Client *from = wintoclient(revealed(selmon));
	long now = msnow();

	if (!isscroll(selmon))
		return;
	if (from && from != selmon->sel && stripclient(selmon, from->win) && !from->isfloating)
		focus(from);
	if (now - last < wheelms)
		return;
	last = now;
	scrollcolumn(arg);
}

/* Rearranging: tiled windows take another place in the layout, by the keys or
 * the pointer.
 *
 * Super + Shift + an arrow: the focused window trades places with the one
 * beside it on that side, the nearest, then the one sharing more of that
 * side, then the first; in zones an empty zone there takes it. (In scrolling
 * the arrows move the column, or the window in it.)
 *
 * Super + left drag: the window stays where it is while a mark shows the
 * place it would take, and letting go puts it there. Over another window
 * the two trade places; an empty zone takes it. In scrolling, where places
 * aren't fixed, it goes beside the window under the pointer: a column of its
 * own left or right of it from its outer quarters, else above or below it in
 * its column; held at the screen's left or right edge, the strip goes on. On
 * another monitor it joins the windows there, before the one under the
 * pointer. Over its own place nothing changes, which is how to call it off.
 * Every point belongs to the nearest place, so the gaps are no dead ground. */
static const int edgems = 400;      /* how long a window is held there for each column */

enum { DropNone, DropSwap, DropZone, DropBefore, DropLeft, DropRight, DropAbove, DropBelow, DropMon };
typedef struct {
	int how;
	Monitor *m;
	Client *c;      /* the window it goes by */
	int zone;
	int b[4];       /* the place, for the mark: x, y, width, height */
} Drop;

static void swapclients(Client *a, Client *b);

static void
clientbox(Client *c, int b[4])
{
	b[0] = c->x;
	b[1] = c->y;
	b[2] = WIDTH(c);
	b[3] = HEIGHT(c);
}

static void
setzone(Client *c, long z)
{
	zoneatoms();
	XChangeProperty(dpy, c->win, zoneatom, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&z, 1);
}

/* Every tiled window keeps the zone it's in now, so one moving to an empty
 * zone doesn't let the others move up into the one it leaves. */
static void
pinzones(Monitor *m)
{
	int want[MAXZONED], cnt[MAXZONES], n, i;
	Client *c;

	zoneplan(m, want, &n, cnt);
	for (c = nexttiled(m->clients), i = 0; c && i < n; c = nexttiled(c->next), i++)
		setzone(c, want[i]);
}

/* Whether b lies on that side of a, and is a better pick than best[] (how far,
 * how much of the side it shares, how far along it), which it then becomes.
 * A few px of difference are the layouts' rounding. */
static int
beside(const int a[4], const int b[4], int dx, int dy, int best[3])
{
	const int k = dx ? 0 : 1, o = 1 - k, near = 4;
	int gap, over;

	gap = dx + dy > 0 ? b[k] - (a[k] + a[k + 2]) : a[k] - (b[k] + b[k + 2]);
	over = MIN(a[o] + a[o + 2], b[o] + b[o + 2]) - MAX(a[o], b[o]);
	if (gap < -near || over <= near)
		return 0;
	if (best[1] && (gap > best[0] + near || (gap >= best[0] - near
	    && (over < best[1] - near || (over <= best[1] + near && b[o] >= best[2])))))
		return 0;
	best[0] = gap;
	best[1] = over;
	best[2] = b[o];
	return 1;
}

/* Super + Shift + the arrows, outside scrolling. */
static void
movetiled(int dx, int dy)
{
	Monitor *m = selmon;
	Client *c = m->sel, *t, *to = NULL;
	int a[4], b[4], best[3] = { 0 }, want[MAXZONED], cnt[MAXZONES], n, z, zone = -1;
	const long *tab;

	if (!c || floatlike(c) || c->isfullscreen)
		return;
	clientbox(c, a);
	for (t = nexttiled(m->clients); t; t = nexttiled(t->next)) {
		clientbox(t, b);
		if (t != c && beside(a, b, dx, dy, best))
			to = t;
	}
	if (m->lt[m->sellt]->arrange == zones) {
		tab = zoneplan(m, want, &n, cnt);
		for (z = 0; z < (int)tab[0]; z++) {
			zonebox(m, tab, z, b);
			if (!cnt[z] && beside(a, b, dx, dy, best))
				zone = z;
		}
	}
	if (zone >= 0) {
		pinzones(m);
		setzone(c, zone);
		arrange(m);
	} else if (to) {
		swapclients(c, to);
	}
}

/* How far (x, y) is from b, squared; 0 inside it. */
static int
boxdist(int x, int y, const int b[4])
{
	int dx = MAX(0, MAX(b[0] - x, x - (b[0] + b[2] - 1)));
	int dy = MAX(0, MAX(b[1] - y, y - (b[1] + b[3] - 1)));

	return dx * dx + dy * dy;
}

/* The scrolling layout's part of dropat(): where by d->c, the window the
 * pointer is on or nearest to. */
static void
dropstrip(Client *c, int x, int y, Drop *d)
{
	Monitor *m = d->m;
	Strip *s = stripof(m);
	Client *t = d->c;
	int g = gaps ? gappx : 0, i, j, r = 0, k = 0, alone, side, tb[4];

	clientbox(t, tb);
	side = x < tb[0] + tb[2] / 4 ? DropLeft : x >= tb[0] + tb[2] - tb[2] / 4 ? DropRight : 0;
	i = stripfind(s, c->win, &r);   /* -1 when it comes from another monitor */
	if ((j = stripfind(s, t->win, &k)) < 0)
		return;
	alone = i >= 0 && coltiled(m, &s->col[i]) < 2;
	if (t == c && (alone || !side))
		return;
	if (!side && i != j && s->col[j].n == MAXROWS)
		side = x < tb[0] + tb[2] / 2 ? DropLeft : DropRight;
	if (side) {   /* where it stands already? */
		if (alone && j == nextcol(m, s, i, side == DropLeft ? +1 : -1))
			return;
		d->how = side;
		d->b[0] = side == DropLeft ? tb[0] : tb[0] + tb[2] - tb[2] / 4;
		d->b[1] = m->wy + g;
		d->b[2] = tb[2] / 4;
		d->b[3] = m->wh - 2 * g;
	} else {
		side = y < tb[1] + tb[3] / 2 ? DropAbove : DropBelow;
		if (i == j && k == r + (side == DropAbove ? 1 : -1))
			return;
		d->how = side;
		d->b[0] = tb[0];
		d->b[1] = side == DropAbove ? tb[1] : tb[1] + tb[3] - tb[3] / 2;
		d->b[2] = tb[2];
		d->b[3] = tb[3] / 2;
	}
}

/* Where c would go, let go at (x, y). */
static void
dropat(Client *c, int x, int y, Drop *d)
{
	Monitor *m = recttomon(x, y, 1, 1);
	int g = gaps ? gappx : 0, best = INT_MAX, k, b[4], want[MAXZONED], cnt[MAXZONES], n, z;
	const long *tab;
	Client *t;

	memset(d, 0, sizeof *d);
	d->m = m;
	clientbox(c, d->b);
	if (!m->lt[m->sellt]->arrange) {   /* another monitor, floating: in its middle */
		d->how = DropMon;
		d->b[2] = MIN(d->b[2], m->ww - 2 * g);
		d->b[3] = MIN(d->b[3], m->wh - 2 * g);
		d->b[0] = m->wx + (m->ww - d->b[2]) / 2;
		d->b[1] = m->wy + (m->wh - d->b[3]) / 2;
		return;
	}
	if (m == c->mon && INTERSECT(c->x, c->y, WIDTH(c), HEIGHT(c), m) > 0) {   /* first: in monocle they all lie here */
		d->c = c;
		best = boxdist(x, y, d->b);
	}
	for (t = nexttiled(m->clients); t; t = nexttiled(t->next)) {
		clientbox(t, b);
		if (t != c && INTERSECT(b[0], b[1], b[2], b[3], m) > 0 && (k = boxdist(x, y, b)) < best) {
			best = k;
			d->c = t;
		}
	}
	if (m->lt[m->sellt]->arrange == zones) {
		tab = zoneplan(m, want, &n, cnt);
		for (z = 0; z < (int)tab[0]; z++) {
			zonebox(m, tab, z, b);
			if (!cnt[z] && (k = boxdist(x, y, b)) < best) {
				best = k;
				d->how = DropZone;
				d->zone = z;
				memcpy(d->b, b, sizeof b);
			}
		}
		if (d->how == DropZone)
			return;
	}
	if (!d->c) {   /* another monitor with nothing on it: all of it */
		d->how = m == c->mon ? DropNone : DropMon;
		d->b[0] = m->wx + g;
		d->b[1] = m->wy + g;
		d->b[2] = m->ww - 2 * g;
		d->b[3] = m->wh - 2 * g;
	} else if (isscroll(m)) {
		dropstrip(c, x, y, d);
	} else if (d->c != c) {
		d->how = m == c->mon ? DropSwap : DropBefore;
		clientbox(d->c, d->b);
	}
}

/* c to its place by t on the strip, t staying where it is in view. */
static void
stripput(Monitor *m, Client *c, Client *t, int how)
{
	Strip *s = stripof(m);
	Column was, *col;
	int g = gaps ? gappx : 0, aw = m->ww - 2 * g, i, j, r, k = 0, l, rx = 0;

	if ((i = stripfind(s, c->win, &r)) < 0 || stripfind(s, t->win, NULL) < 0)
		return;
	for (l = 0; l < nhomes; l++)
		if (homes[l].win == t->win)
			rx = homes[l].rx;
	was = s->col[i];
	stripremove(s, i, r);
	j = t == c ? i : stripfind(s, t->win, &k);   /* t is c only in a shared column, which stays */
	col = &s->col[j];
	if (how == DropLeft || how == DropRight) {
		if (t != c)
			rx += how == DropRight ? colpx(col->w, aw, g) + g : -colpx(was.w, aw, g) - g;
		j += how == DropRight;
		if (stripinsert(s, j, c->win, was.n > 1 && was.wasw > 0 ? was.wasw : was.w) && was.n == 1)
			s->col[j].wasw = was.wasw;
	} else {
		k += how == DropBelow;
		memmove(&col->win[k + 1], &col->win[k], (col->n - k) * sizeof col->win[0]);
		col->win[k] = c->win;
		col->n++;
	}
	for (l = 0; l < nhomes; l++)   /* what scrolling() holds the view by */
		if (homes[l].win == c->win) {
			homes[l].rx = rx;
			homes[l].whole = 0;
		}
}

static void
dropin(Client *c, Drop *d)
{
	Monitor *m = d->m;
	Client **p;
	int sends = m != c->mon;

	if (d->how == DropNone)
		return;
	if (m->lt[m->sellt]->arrange == zones && d->how != DropSwap)
		pinzones(m);
	if (sends) {
		sendmon(c, m);
		unfocus(selmon->sel, 0);
		selmon = m;
	}
	switch (d->how) {
	case DropSwap:
		swapclients(c, d->c);
		break;
	case DropBefore:
		detach(c);
		for (p = &m->clients; *p && *p != d->c; p = &(*p)->next);
		c->next = *p;
		*p = c;
		if (m->lt[m->sellt]->arrange == zones)   /* a share of its zone */
			setzone(c, clientzone(d->c));
		break;
	case DropZone:
		setzone(c, d->zone);
		break;
	case DropMon:
		if (floatlike(c))
			resize(c, d->b[0], d->b[1], d->b[2] - 2 * c->bw, d->b[3] - 2 * c->bw, 0);
		break;
	default:
		stripput(m, c, d->c, d->how);
		break;
	}
	focus(c);
	revealed(m) = 0;
	arrange(m);
}

/* The mark over the place: see-through in the accent while a compositor runs
 * (picom rounds it as it does the windows), else an outline of four strips.
 * NULL takes it away. */
static void
drophint(const Drop *d)
{
	static Window win[4];
	static int n;
	static Colormap cmap;
	static XVisualInfo vi;
	const int line = scaled(2), edge = scaled(4);
	XSetWindowAttributes wa = { .override_redirect = True };
	XClassHint ch = { "sxn-drophint", "sxn-drophint" };
	const int *b;
	char cm[32];
	double a[3];
	int i;

	if (!d) {
		while (n)
			XDestroyWindow(dpy, win[--n]);
		return;
	}
	b = d->b;
	if (!n) {
		snprintf(cm, sizeof cm, "_NET_WM_CM_S%d", screen);
		if (XGetSelectionOwner(dpy, XInternAtom(dpy, cm, False)) != None
		    && (cmap || XMatchVisualInfo(dpy, screen, 32, TrueColor, &vi))) {
			if (!cmap)
				cmap = XCreateColormap(dpy, root, vi.visual, AllocNone);
			hexrgb(selborder, a);
#define SEETHROUGH(o) ((unsigned long)((o) * 255) << 24 | (unsigned long)(a[0] * (o) * 255) << 16 \
                       | (unsigned long)(a[1] * (o) * 255) << 8 | (unsigned long)(a[2] * (o) * 255))
			wa.colormap = cmap;
			wa.background_pixel = SEETHROUGH(0.22);
			wa.border_pixel = SEETHROUGH(0.9);
#undef SEETHROUGH
			win[n++] = XCreateWindow(dpy, root, b[0], b[1], MAX(1, b[2] - 2 * line), MAX(1, b[3] - 2 * line), line,
				32, InputOutput, vi.visual, CWOverrideRedirect|CWBackPixel|CWBorderPixel|CWColormap, &wa);
		} else {
			wa.background_pixel = scheme[SchemeSel][ColBorder].pixel;
			while (n < 4)
				win[n++] = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, CopyFromParent, InputOutput,
					CopyFromParent, CWOverrideRedirect|CWBackPixel, &wa);
		}
		for (i = 0; i < n; i++)
			XSetClassHint(dpy, win[i], &ch);
	}
	if (n == 1) {
		XMoveResizeWindow(dpy, win[0], b[0], b[1], MAX(1, b[2] - 2 * line), MAX(1, b[3] - 2 * line));
	} else {
		XMoveResizeWindow(dpy, win[0], b[0], b[1], b[2], edge);
		XMoveResizeWindow(dpy, win[1], b[0], b[1] + b[3] - edge, b[2], edge);
		XMoveResizeWindow(dpy, win[2], b[0], b[1], edge, b[3]);
		XMoveResizeWindow(dpy, win[3], b[0] + b[2] - edge, b[1], edge, b[3]);
	}
	for (i = 0; i < n; i++)
		XMapRaised(dpy, win[i]);
}

/* The strip goes on by what shows the next column that way whole; 0 at its
 * end. */
static int
stripstep(Monitor *m, int dir)
{
	int g = gaps ? gappx : 0, i, past, by = 0;
	Client *c;

	for (i = 0; i < nhomes; i++) {
		if (!(c = stripclient(m, homes[i].win)) || c->isfloating || stripfind(stripof(m), c->win, NULL) < 0)
			continue;
		past = dir < 0 ? -homes[i].rx : homes[i].rx + homes[i].w + 2 * c->bw - (m->ww - 2 * g);
		if (past > 0 && (!by || past < by))
			by = past;
	}
	if (!by)
		return 0;
	stripof(m)->off += dir * by;
	arrange(m);
	return 1;
}

/* The next event of mask, waiting until due at most (msnow(); 0 for ever);
 * 0 when none came. */
static int
eventby(long mask, XEvent *ev, long due)
{
	struct pollfd p = { .fd = ConnectionNumber(dpy), .events = POLLIN };
	long left;

	if (!due) {
		XMaskEvent(dpy, mask, ev);
		return 1;
	}
	while (!XCheckMaskEvent(dpy, mask, ev)) {   /* it reads what has come, and sends what waits */
		if ((left = due - msnow()) <= 0)
			return 0;
		poll(&p, 1, (int)left);
	}
	return 1;
}

/* Super + left drag on a tiled window pressed at px, py. */
static void
dragtiled(Client *c, int px, int py)
{
	int x = px, y = py, moved = 0, side = 0, was, up = 0;
	long due = 0;
	Time lasttime = 0;
	XEvent ev;
	Drop d;

	if (XGrabPointer(dpy, root, False, MOUSEMASK, GrabModeAsync, GrabModeAsync,
		None, cursor[CurMove]->cursor, CurrentTime) != GrabSuccess)
		return;
	scrollhold = MoveHold;
	dropat(c, x, y, &d);
	while (!up) {
		if (eventby(MOUSEMASK|ExposureMask|SubstructureRedirectMask, &ev, due)) {
			if (ev.type == ConfigureRequest || ev.type == Expose || ev.type == MapRequest) {
				handler[ev.type](&ev);
				continue;
			}
			up = ev.type == ButtonRelease;   /* where it ends, though motion was skipped */
			if (!up && (ev.type != MotionNotify || (ev.xmotion.time - lasttime) <= (1000 / refreshrate)))
				continue;   /* NoExpose comes with ExposureMask too */
			lasttime = ev.xmotion.time;
			x = ev.xmotion.x_root;
			y = ev.xmotion.y_root;
			moved |= abs(x - px) >= 3 || abs(y - py) >= 3;
		} else {   /* held at the edge */
			due = stripstep(d.m, side) ? msnow() + edgems : 0;
		}
		if (!moved)
			continue;
		dropat(c, x, y, &d);
		was = side;
		side = !isscroll(d.m) ? 0 : x < d.m->mx + edgescroll ? -1 : x >= d.m->mx + d.m->mw - edgescroll ? +1 : 0;
		if (side != was)
			due = side ? msnow() + edgems : 0;
		if (!up)
			drophint(&d);
	}
	drophint(NULL);
	XUngrabPointer(dpy, CurrentTime);
	scrollhold = 0;
	if (moved) {
		dropin(c, &d);
		if (d.how == DropNone && isscroll(c->mon))   /* the view back to it */
			stripchanged(c->mon);
	}
	XSync(dpy, False);
	while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
}

static void
togglefullscreen(const Arg *arg)
{
	if (selmon->sel)
		setfullscreen(selmon->sel, !selmon->sel->isfullscreen);
}

/* The drop-down console: Super + ` brings it down
 * over the current tag, and puts it away again. Put away, it waits on a tag
 * no key shows. Super + Shift + ` sends it the focused window, a terminal
 * say, and the one that was there comes back among the others; on the
 * console itself it takes it out. With none sent, Super + ` starts the
 * default agent in a terminal of its own. */
#define CONSOLE_CLASS "sxn-console"
#define CONSOLE_HIDDEN (1u << LENGTH(tags))
static const char *consolecmd[] = { "sxn-ui", "term", CONSOLE_CLASS, "sxn-agent", "run", NULL };

static Client *
findconsole(void)
{
	XClassHint ch = { NULL, NULL };
	Monitor *m;
	Client *c, *found = NULL;

	if (sentconsole) {
		if ((c = wintoclient(sentconsole)) && c->win == sentconsole)
			return c;
		sentconsole = None;
	}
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

static void unpop(Client *c);

/* Super + Shift + `: the focused window becomes the console, put away. */
static void
sendconsole(const Arg *arg)
{
	static const char *said[] = { "sxn-osd", "-m", "In the console: Super + `", NULL };
	Client *c = selmon->sel, *old = findconsole();
	Arg say = { .v = said };

	if (!c || c->isfullscreen)
		return;
	unpop(c);
	if (old) {   /* back in line, on the tag in view */
		if (old->mon != selmon)
			sendmon(old, selmon);
		old->tags = selmon->tagset[selmon->seltags];
		old->isfloating = old->isfixed;
		sentconsole = None;
	}
	if (c != old) {
		sentconsole = c->win;
		c->isfloating = 1;
		c->tags = CONSOLE_HIDDEN;
		spawn(&say);
	}
	focus(NULL);
	arrange(selmon);
}

/* Pop-out windows: Super + O takes the focused window out of the layout, big
 * and in the middle, on every tag and over the other windows (not over a
 * fullscreen one), to watch while working on something else. Super + O again
 * puts it back in line, on the tag in view, or where it floated. */
static struct { Window win; int floated, x, y, w, h; } popped[16];
static int npopped;
#define POPSHARE 3 / 5   /* of the screen's width and height */

static int
poppedindex(Window w)
{
	int i;

	for (i = 0; i < npopped; i++)
		if (popped[i].win == w)
			return i;
	return -1;
}

/* No longer popped out: only its tags change back; the caller arranges. */
static void
unpop(Client *c)
{
	int i = poppedindex(c->win);

	if (i < 0)
		return;
	popped[i] = popped[--npopped];
	if (c->tags == TAGMASK)
		c->tags = c->mon->tagset[c->mon->seltags];
}

static void
popout(const Arg *arg)
{
	Client *c = selmon->sel;
	int i, w, h;

	if (!c || c->isfullscreen || c == findconsole())
		return;
	if ((i = poppedindex(c->win)) >= 0) {
		c->isfloating = popped[i].floated || c->isfixed;
		if (c->isfloating)
			resize(c, popped[i].x, popped[i].y, popped[i].w, popped[i].h, 0);
		unpop(c);
	} else {
		if (npopped == (int)LENGTH(popped))
			return;
		popped[npopped].win = c->win;
		popped[npopped].floated = c->isfloating;
		popped[npopped].x = c->x;
		popped[npopped].y = c->y;
		popped[npopped].w = c->w;
		popped[npopped++].h = c->h;
		w = c->isfixed ? c->w : selmon->ww * POPSHARE;
		h = c->isfixed ? c->h : selmon->wh * POPSHARE;
		c->isfloating = 1;
		c->tags = TAGMASK;
		resize(c, selmon->wx + (selmon->ww - w) / 2, selmon->wy + (selmon->wh - h) / 2, w, h, 0);
	}
	focus(c);
	arrange(selmon);
}

/* After every event ewmhevent() sees: forgets the popped windows gone, or
 * tiled by another key, and puts the rest above any other that has come over
 * them. It looks before it raises, so its own ConfigureNotify ends there. */
static void
raisepopped(void)
{
	Window d1, d2, *kids = NULL;
	unsigned int n = 0, i;
	int k, over = 0, tiled = 0;
	Client *c;
	XEvent ev;

	for (k = 0; k < npopped; k++) {
		if (!(c = wintoclient(popped[k].win)) || c->win != popped[k].win) {
			popped[k--] = popped[--npopped];
		} else if (!c->isfloating) {
			unpop(c);
			k--;
			tiled = 1;
		}
	}
	if (tiled)
		arrange(NULL);
	if (!npopped || !XQueryTree(dpy, root, &d1, &d2, &kids, &n))
		return;
	for (i = n; i-- > 0;) {   /* from the top */
		if (!(c = wintoclient(kids[i])) || c->win != kids[i] || !ISVISIBLE(c) || c->isfullscreen)
			continue;
		if (poppedindex(c->win) < 0)
			over = 1;
		else if (over)
			break;
	}
	if (over && i < n) {   /* one is under another window: all up, in their order */
		for (i = 0; i < n; i++)
			if (poppedindex(kids[i]) >= 0 && (c = wintoclient(kids[i])) && !c->isfullscreen)
				XRaiseWindow(dpy, kids[i]);
		for (i = 0; i < n; i++)   /* a fullscreen window stays over them */
			if ((c = wintoclient(kids[i])) && c->win == kids[i] && ISVISIBLE(c) && c->isfullscreen)
				XRaiseWindow(dpy, kids[i]);
		/* the pointer hasn't moved, so focus shouldn't, as in restack() */
		XSync(dpy, False);
		while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
	}
	if (kids)
		XFree(kids);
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
 * Each window also carries _SXN_CLIENT_GEOMETRY, where dwm last laid it out
 * (x, y, width, height): dwm parks windows on hidden tags off the screen, so
 * an overview drawing a tag's windows asks where they go instead. And
 * _SXN_TILED, the monitor whose layout places it, from 1, or 0 when none
 * does: Mission Control lets two of the same monitor's trade places. */
#define MINIMIZED (1u << (LENGTH(tags) + 1))

static struct { Window win; unsigned int tags; } minimized[64];
static int nminimized;
static Atom wmchangestate, netwmdesktop, netclose, netsticky, nethidden, clientgeom, clienttiled;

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
	clientgeom = XInternAtom(dpy, "_SXN_CLIENT_GEOMETRY", False);
	clienttiled = XInternAtom(dpy, "_SXN_TILED", False);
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
 * sends _SXN_SWAP to the root with the two windows, when one is dropped on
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
	stripswap(a, b);
	if (!ISVISIBLE(a) && !ISVISIBLE(b))
		swapboxes(a, b);
	arrange(a->mon);
}

/* Where tag t is once the workspace at from is taken out and put in at to. */
static int
movedtag(int t, int from, int to)
{
	if (t == from)
		return to;
	if (from < t && t <= to)
		return t - 1;
	return to <= t && t < from ? t + 1 : t;
}

static unsigned int
movedtags(unsigned int ts, int from, int to)
{
	unsigned int out = ts & ~TAGMASK;   /* minimized, the console */
	int t;

	for (t = 0; t < (int)LENGTH(tags); t++)
		if (ts & 1u << t)
			out |= 1u << movedtag(t, from, to);
	return out;
}

/* A workspace to another place among them, those between moving up: Mission
 * Control's _SXN_MOVE_WORKSPACE. All a tag has goes with it: its windows,
 * the minimized ones too, its layout, strips and zones, and the view, so
 * nothing on the screen changes. (Mission Control renumbers the zones' file
 * and sends _SXN_ZONES again.) */
static void
moveworkspace(int from, int to)
{
	static Strip oldstrips[LENGTH(tags)];
	static long oldzones[LENGTH(tags)][1 + 4 * MAXZONES];
	const Layout *oldlt[LENGTH(tags)];
	Monitor *m;
	Client *c;
	Arg a;
	int i, t, n = LENGTH(tags);

	if (from < 0 || to < 0 || from >= n || to >= n || from == to)
		return;
	for (m = mons; m; m = m->next) {
		for (c = m->clients; c; c = c->next)
			c->tags = movedtags(c->tags, from, to);
		m->tagset[0] = movedtags(m->tagset[0], from, to);
		m->tagset[1] = movedtags(m->tagset[1], from, to);
	}
	for (i = 0; i < nminimized; i++)
		minimized[i].tags = movedtags(minimized[i].tags, from, to);
	for (i = 0; i < MAXSTRIPS; i++) {
		memcpy(oldstrips, strips[i], sizeof oldstrips);
		for (t = 0; t < n; t++)
			strips[i][movedtag(t, from, to)] = oldstrips[t];
	}
	if (!zonesread)
		readzones();
	memcpy(oldzones, zonetab, sizeof oldzones);
	memcpy(oldlt, taglt, sizeof oldlt);
	for (t = 0; t < n; t++) {
		memcpy(zonetab[movedtag(t, from, to)], oldzones[t], sizeof oldzones[t]);
		taglt[movedtag(t, from, to)] = oldlt[t];
	}
	savetaglayouts();
	/* several tags in view go by the lowest's layout, which may be another now */
	ltag = lowesttag(selmon->tagset[selmon->seltags]);
	if (layoutfor(ltag) != selmon->lt[selmon->sellt]) {
		a.v = layoutfor(ltag);
		setlayout(&a);
	}
}

/* Clicking a running app in the dock asks for its window. dwm only marks a
 * window urgent when asked, so apps can't steal focus; a request from a
 * taskbar (source 2) goes to the window's tag and focuses it instead. */
static void
dockclientmessage(XEvent *e)
{
	static Atom cycle, desktop, swap, movews;
	XClientMessageEvent *cme = &e->xclient;
	Client *c = wintoclient(cme->window);
	Arg go;

	/* The top bar: a tag to view, or the next layout. Mission Control: two
	 * windows to trade places, or a workspace to another place. */
	if (!cycle) {
		cycle = XInternAtom(dpy, "_SXN_CYCLE_LAYOUT", False);
		desktop = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
		swap = XInternAtom(dpy, "_SXN_SWAP", False);
		movews = XInternAtom(dpy, "_SXN_MOVE_WORKSPACE", False);
	}
	if (cme->window == root && cme->message_type == movews) {
		moveworkspace(cme->data.l[0], cme->data.l[1]);
		return;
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

/* Tags as EWMH desktops, for the dock (dock/sxn-dock), which hides once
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

	striphome(c, v);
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
		Atom supported[11];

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
		supported[8] = XInternAtom(dpy, "_SXN_MOVE_WORKSPACE", False);   /* Mission Control asks whether it's here */
		supported[9] = XInternAtom(dpy, "_SXN_SCALE", False);            /* and the display panel */
		supported[10] = XInternAtom(dpy, "_SXN_KEY", False);             /* and the list of shortcuts */
		XChangeProperty(dpy, root, netatom[NetSupported], XA_ATOM, 32,
			PropModeAppend, (unsigned char *)supported, LENGTH(supported));
		setcardinal(root, desktops, LENGTH(tags));
	}
	setcardinal(root, current, tagdesktop(selmon->tagset[selmon->seltags]));
	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next) {
			setcardinal(c->win, wmdesktop, tagdesktop(owntags(c)));
			setgeometry(c);
			setcardinal(c->win, clienttiled,
				c->isfloating || c->isfullscreen || !layoutof(c)->arrange ? 0 : m->num + 1);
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

/* The top bar is bar/sxn-bar, not dwm's own. dwm keeps its
 * bar's space (at the height of ours) and its bar window, hidden, and tells
 * sxn-bar what to show on root window properties:
 *   _SXN_BAR_STATE  CARDINAL: the bar is on (Super + Ctrl + B), the tags
 *                     with windows, the urgent tags, the tags in view, and
 *                     whether a fullscreen window is in view
 *   _SXN_LAYOUT     the layout's symbol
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
		state = XInternAtom(dpy, "_SXN_BAR_STATE", False);
		layout = XInternAtom(dpy, "_SXN_LAYOUT", False);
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

/* The events that can add, drop or move a window, or change the tags in view.
 * Property changes mark windows urgent, the first Expose is dwm's bar
 * appearing at start, and ConfigureNotify brings new bars when monitors
 * change. */
static int
changesthings(int type)
{
	switch (type) {
	case KeyPress:
	case ButtonPress:
	case MapRequest:
	case UnmapNotify:
	case DestroyNotify:
	case ClientMessage:
	case PropertyNotify:
	case Expose:
	case ConfigureNotify:
	case ConfigureRequest:
		return 1;
	}
	return 0;
}

/* The update after them (the properties, the bar, the title bars and handles)
 * runs once a burst, when no event is left waiting. Laying out n windows
 * brings n events or more, the update reads every window's properties and
 * restacks each floating one's handles, and each of those moves is an event
 * too: run after every event, ten windows took 226,000 reads and four seconds
 * to change layout. */
static void
ewmhevent(XEvent *e)
{
	static int due, restackdue;
	Client *hc, *c;
	int type = e->type;
	/* the handles' and title bars' own moves, which the update made */
	int own = type == ConfigureNotify && (handleof(e->xconfigure.window, &hc) ||
	    titleindex(e->xconfigure.window) >= 0);

	if (ewmhnext[type])
		ewmhnext[type](e);
	if (changesthings(type) && !own) {
		synctaglayout();
		/* The scrolling layout: focus moved by anything but the pointer, or a
		 * click on a window not whole in view, brings its column in. */
		if (type == ButtonPress && e->xbutton.button <= Button3 && (c = wintoclient(e->xbutton.window))
		    && c == selmon->sel && isscroll(c->mon) && !c->isfloating
		    && (c->x < c->mon->wx || c->x + WIDTH(c) > c->mon->wx + c->mon->ww))
			revealed(c->mon) = 0;
		if (isscroll(selmon) && (c = selmon->sel) && !c->isfloating && ISVISIBLE(c) && c->win != revealed(selmon))
			arrange(selmon);
		due = 1;
		if (type != PropertyNotify && type != Expose)
			restackdue = 1;
	}
	if (!due || XEventsQueued(dpy, QueuedAfterReading))
		return;
	if (npopped && restackdue)
		raisepopped();
	syncewmh();
	syncbar();
	synchandles(restackdue);
	due = restackdue = 0;
}

/* Web apps (sxn-webapp's --app windows, whose instance is the site, and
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

/* commands. The launcher, terminal and menus go through sxn-ui: the menus
 * and launcher are sxn-menu, the terminal Alacritty, themed. */
static char dmenumon[2] = "0"; /* component of dmenucmd, manipulated in spawn() */
static const char *dmenucmd[]   = { "sxn-ui", "run", NULL };
static const char *appscmd[]    = { "sxn-dock", "apps", NULL };
static const char *termcmd[]    = { "sxn-ui", "term", NULL };
static const char *browsercmd[] = { "brave", NULL };
static const char *privatecmd[] = { "brave", "--incognito", NULL };
static const char *filescmd[]   = { "sxn-files", NULL };
static const char *editorcmd[]  = { "sxn-ui", "term", "", "nvim", NULL };
static const char *powercmd[]   = { "sxn-dwm-menu", "system", NULL }; /* the system menu at System */
static const char *dashcmd[]    = { "sxn-dashboard", NULL }; /* Mission Control */
static const char *calccmd[]    = { "sxn-ui", "term", "sxn-calc", "qalc", NULL };

/* dwm's own status text, when our bar isn't built: what a click on each part opens */
static const char *wificmd[] = { "sxn-panel", "network", NULL };

/* volume up */
static const char *volupcmd[] = { "wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "5%+", NULL };

static const char *batterycmd[] = { "sxn-panel", "power", NULL };

/* Each shows the new level on the OSD (osd/sxn-osd). */
#define KBD_LIGHT "sxn-brightness keyboard "
#define SCREEN    "sxn-brightness display "
#define VOLUME    "sxn-volume "

static const Key keys[] = {
	/* modifier                  key                       function          argument */

	/* Menus: Super + Space runs any command, with Alt it opens the app grid */
	{ MODKEY,                    XK_space,                 spawn,            {.v = dmenucmd} },
	{ MODKEY|ALT,                XK_space,                 spawn,            {.v = appscmd} },
	{ MODKEY,                    XK_Escape,                spawn,            {.v = powercmd} },
	/* Mission Control: the dashboard, on the MacBook's F3 (without Fn) */
	{ 0,                         XF86XK_LaunchA,           spawn,            {.v = dashcmd} },
	/* and the app grid on its F4 */
	{ 0,                         XF86XK_LaunchB,           spawn,            {.v = appscmd} },

	/* Apps */
	{ MODKEY,                    XK_Return,                spawn,            {.v = termcmd} },
	{ MODKEY|SHIFT,              XK_Return,                spawn,            {.v = browsercmd} },
	{ MODKEY|SHIFT,              XK_b,                     spawn,            {.v = browsercmd} },
	{ MODKEY|SHIFT|ALT,          XK_b,                     spawn,            {.v = privatecmd} },
	{ MODKEY|SHIFT,              XK_f,                     spawn,            {.v = filescmd} },
	{ MODKEY|SHIFT,              XK_n,                     spawn,            {.v = editorcmd} },
	{ MODKEY|SHIFT,              XK_q,                     spawn,            {.v = calccmd} },

	/* AI: the default agent in a window; the console, which has it until a
	 * terminal is sent there */
	{ MODKEY|SHIFT|CTRL,         XK_a,                     spawn,            SHCMD("sxn-agent launch") },
	{ MODKEY,                    XK_grave,                 toggleconsole,    {0} },
	{ MODKEY|SHIFT,              XK_grave,                 sendconsole,      {0} }, /* the focused window becomes the console */
	{ MODKEY|CTRL|ALT,           XK_a,                     spawn,            SHCMD("sxn-ask") },
	{ ALT,                       XK_space,                 spawn,            SHCMD("sxn-dictate toggle") },
	{ 0,                         XF86XK_Calculator,        spawn,            {.v = calccmd} },

	/* Universal clipboard on the Command key, sent as the key comes up, and
	 * its history */
	{ MODKEY,                    XK_c,                     sendkeys,         SHCMD("sxn-dwm-clipboard copy") },
	{ MODKEY,                    XK_v,                     sendkeys,         SHCMD("sxn-dwm-clipboard paste") },
	{ MODKEY,                    XK_x,                     sendkeys,         SHCMD("sxn-dwm-clipboard cut") },
	{ MODKEY,                    XK_a,                     sendkeys,         SHCMD("sxn-dwm-clipboard all") },
	{ MODKEY|CTRL,               XK_v,                     spawn,            SHCMD("sxn-dwm-clipboard history") },

	/* Panels and system menus */
	{ MODKEY|CTRL,               XK_c,                     spawn,            SHCMD("sxn-dwm-capture menu") },
	{ MODKEY|CTRL,               XK_o,                     spawn,            SHCMD("sxn-dwm-toggle menu") },
	{ MODKEY|CTRL,               XK_e,                     spawn,            SHCMD("sxn-emoji") },      /* the emoji picker */
	{ MODKEY|CTRL,               XK_d,                     spawn,            SHCMD("sxn-panel display") }, /* the display panel */
	{ MODKEY,                    XK_b,                     spawn,            {.v = batterycmd} },       /* the power panel */
	{ MODKEY,                    XK_slash,                 spawn,            SHCMD("sxn-keys") },       /* these keys, as a map */
	{ MODKEY,                    XK_k,                     spawn,            SHCMD("sxn-keys search") }, /* and as a list to search, that runs the one picked */
	{ MODKEY|CTRL|ALT,           XK_e,                     spawn,            SHCMD("sxn-panel elsewhen") }, /* the world clock */
	{ MODKEY|CTRL,               XK_r,                     spawn,            SHCMD("sxn-remind") },     /* a reminder in so many minutes */
	{ MODKEY|CTRL,               XK_period,                spawn,            SHCMD("sxn-convert") },    /* a picture or video to another kind, a GIF say */
	{ MODKEY|CTRL,               XK_i,                     spawn,            SHCMD("sxn-dwm-toggle idle") },
	{ MODKEY|CTRL,               XK_space,                 spawn,            SHCMD("sxn-background menu") },
	{ MODKEY|CTRL,               XK_t,                     spawn,            SHCMD("sxn-theme menu") },
	{ MODKEY|SHIFT|CTRL,         XK_space,                 spawn,            SHCMD("sxn-theme menu") },
	{ MODKEY|CTRL,               XK_w,                     spawn,            SHCMD("sxn-background menu") },
	{ MODKEY|CTRL,               XK_b,                     togglebar,        {0} },

	/* Capture: Print takes a region, Alt + Print records one (again to stop).
	 * The MacBook has no Print key, so Super + Ctrl + Alt + C does it too. */
	{ 0,                         XK_Print,                 spawn,            SHCMD("sxn-dwm-capture screenshot") },
	{ MODKEY|CTRL|ALT,           XK_c,                     spawn,            SHCMD("sxn-dwm-capture screenshot") },
	{ ALT,                       XK_Print,                 spawn,            SHCMD("sxn-dwm-capture record") },
	{ MODKEY|SHIFT|CTRL|ALT,     XK_c,                     spawn,            SHCMD("sxn-dwm-capture record-silent") },
	{ MODKEY,                    XK_Print,                 spawn,            SHCMD("sxn-dwm-capture color") },
	{ MODKEY|CTRL,               XK_Print,                 spawn,            SHCMD("sxn-dwm-capture text") },
	{ MODKEY|SHIFT,              XK_t,                     spawn,            SHCMD("sxn-dwm-capture text") }, /* the MacBook has no Print */

	/* Notifications */
	{ MODKEY,                    XK_comma,                 spawn,            SHCMD("sxn-notify invoke") },     /* its action, or its app */
	{ MODKEY|ALT,                XK_comma,                 spawn,            SHCMD("sxn-notify dismiss") },
	{ MODKEY|SHIFT,              XK_comma,                 spawn,            SHCMD("sxn-notify dismiss-all") },
	{ MODKEY|SHIFT|ALT,          XK_comma,                 spawn,            SHCMD("sxn-notify history") },    /* the last few closed */
	{ MODKEY|CTRL,               XK_comma,                 spawn,            SHCMD("sxn-notify keyboard") },   /* work the cards from the keys */
	{ MODKEY|CTRL|ALT,           XK_comma,                 spawn,            SHCMD("sxn-dwm-toggle silence") },

	/* Windows */
	{ MODKEY,                    XK_w,                     killclient,       {0} },
	{ MODKEY,                    XK_q,                     killclient,       {0} },
	{ MODKEY,                    XK_t,                     togglefloating,   {0} },
	{ MODKEY,                    XK_d,                     toggletitles,     {0} }, /* the floating windows' title bars */
	{ MODKEY,                    XK_o,                     popout,           {0} }, /* on every workspace, over the rest */
	{ MODKEY,                    XK_f,                     togglefullscreen, {0} },
	{ MODKEY,                    XK_j,                     zoom,             {0} }, /* swap with the main window */
	/* The arrows walk the windows; in the scrolling layout Left and Right
	 * go a column, Up and Down a window in it */
	{ MODKEY,                    XK_Left,                  scrollcolumn,     {.i = -1} },
	{ MODKEY,                    XK_Up,                    scrollrow,        {.i = -1} },
	{ MODKEY,                    XK_Right,                 scrollcolumn,     {.i = +1} },
	{ MODKEY,                    XK_Down,                  scrollrow,        {.i = +1} },
	{ ALT,                       XK_Tab,                   focusstack,       {.i = +1} },
	{ ALT|SHIFT,                 XK_Tab,                   focusstack,       {.i = -1} },

	/* Rearranging: the window trades places with the one on that side; in
	 * the scrolling layout, the column or the window in it */
	{ MODKEY|SHIFT,              XK_Left,                  scrollmovecolumn, {.i = -1} },
	{ MODKEY|SHIFT,              XK_Right,                 scrollmovecolumn, {.i = +1} },
	{ MODKEY|SHIFT,              XK_Up,                    scrollmoverow,    {.i = -1} },
	{ MODKEY|SHIFT,              XK_Down,                  scrollmoverow,    {.i = +1} },

	/* The scrolling layout: Home and End go to the ends, the brackets take a
	 * window into the column beside or out of its own, R steps the column's
	 * width and Alt + F fills the screen with it */
	{ MODKEY,                    XK_Home,                  scrollend,        {.i = -1} },
	{ MODKEY,                    XK_End,                   scrollend,        {.i = +1} },
	{ MODKEY,                    XK_bracketleft,           scrollconsume,    {.i = -1} },
	{ MODKEY,                    XK_bracketright,          scrollconsume,    {.i = +1} },
	{ MODKEY,                    XK_r,                     scrollwidth,      {.i = +1} },
	{ MODKEY|ALT,                XK_r,                     scrollwidth,      {.i = -1} },
	{ MODKEY|ALT,                XK_f,                     scrollfill,       {0} },

	/* Sizes: Super + minus / equal resize the main area (in the scrolling
	 * layout the column), Shift changes how many windows share it. Alt
	 * makes the step smaller. */
	{ MODKEY,                    XK_minus,                 sizemain,         {.f = -0.05} },
	{ MODKEY,                    XK_equal,                 sizemain,         {.f = +0.05} },
	{ MODKEY|ALT,                XK_minus,                 sizemain,         {.f = -0.01} },
	{ MODKEY|ALT,                XK_equal,                 sizemain,         {.f = +0.01} },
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
	 * keyboard backlight. */
	{ 0,                         XF86XK_AudioRaiseVolume,  spawn, SHCMD(VOLUME "+5") },
	{ 0,                         XF86XK_AudioLowerVolume,  spawn, SHCMD(VOLUME "-5") },
	{ ALT,                       XF86XK_AudioRaiseVolume,  spawn, SHCMD(VOLUME "+1") },
	{ ALT,                       XF86XK_AudioLowerVolume,  spawn, SHCMD(VOLUME "-1") },

	{ 0,                         XF86XK_AudioMute,         spawn, SHCMD(VOLUME "mute-toggle") },
	{ 0,                         XF86XK_AudioMicMute,      spawn, SHCMD("sxn-mic-mute") },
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
	{ 0,                         XF86XK_AudioPlay,         spawn, SHCMD("sxn-media play-pause") },
	{ 0,                         XF86XK_AudioPause,        spawn, SHCMD("sxn-media play-pause") },
	{ 0,                         XF86XK_AudioNext,         spawn, SHCMD("sxn-media next") },
	{ 0,                         XF86XK_AudioPrev,         spawn, SHCMD("sxn-media previous") },
	{ 0,                         XF86XK_Eject,             spawn, SHCMD("eject") },

	/* Leaving: Ctrl + Alt + Backspace quits dwm at once, as X used to.
	 * Ctrl + Alt + F1-F12 switch consoles; X itself handles those. */
	{ CTRL|ALT,                  XK_BackSpace,             quit,             {0} },
};

/* The list of shortcuts (sxn-keys search) asks for one by the root's
 * _SXN_KEY, "<modifiers> <key>", X's modifier mask and the keysym's name: it
 * does what pressing it does. Read once, and deleted. */
/* Held keys. From a shortcut's press until its key is up again, X gives dwm
 * every key, those a script sends for an app among them: copy, paste, cut
 * and select all wait for the release (sendkeys()). And a key held repeats:
 * what starts a program does it once, or a menu's key held a little long
 * opened it over and over, each copy failing to take the keyboard. The volume
 * and brightness keys (XF86's) go on repeating, as do moving and resizing. */
static unsigned int pressed;         /* the key being handled now, else 0 */
static unsigned int waitingkey;      /* the one whose release waiting is for */
static const Arg *waiting;

static void
sendkeys(const Arg *arg)
{
	if (pressed) {
		waitingkey = pressed;
		waiting = arg;
	} else {
		spawn(arg);   /* picked from the shortcuts' list: no key is down */
	}
}

static int
startsprogram(const XKeyEvent *ev)
{
	KeySym sym = XkbKeycodeToKeysym(dpy, ev->keycode, 0, 0);
	unsigned int i;

	for (i = 0; i < LENGTH(keys); i++)
		if (keys[i].keysym == sym && CLEANMASK(keys[i].mod) == CLEANMASK(ev->state))
			return keys[i].func == spawn && (sym & 0xffff0000) != 0x10080000;
	return 0;
}

static unsigned int downkey;         /* the last one pressed and not let go */
static Time downtime;

static void
keydown(XEvent *e)
{
	static int asked;
	XKeyEvent *ev = &e->xkey;
	int repeat;

	if (!asked) {   /* a held key then sends presses alone, no releases between */
		asked = 1;
		XkbSetDetectableAutoRepeat(dpy, True, NULL);
	}
	/* the time too, in case a release went elsewhere */
	repeat = ev->keycode == downkey && ev->time - downtime < 1000;
	downkey = ev->keycode;
	downtime = ev->time;
	if (repeat && startsprogram(ev))
		return;
	pressed = ev->keycode;
	keypress(e);
	pressed = 0;
}

static void
keyup(XEvent *e)
{
	const Arg *arg = waiting;

	if (e->xkey.keycode == downkey)
		downkey = 0;
	if (!arg || e->xkey.keycode != waitingkey)
		return;
	waiting = NULL;
	spawn(arg);
}

static void
runkey(Atom a)
{
	Atom real;
	int format;
	unsigned long n = 0, extra;
	unsigned char *p = NULL;
	unsigned int mods;
	char name[64];
	KeySym sym = NoSymbol;
	size_t i;

	if (XGetWindowProperty(dpy, root, a, 0L, 32L, True, XA_STRING, &real, &format,
		&n, &extra, &p) != Success || !p)
		return;
	if (real == XA_STRING && format == 8 && sscanf((char *)p, "%u %63s", &mods, name) == 2)
		sym = XStringToKeysym(name);
	XFree(p);
	for (i = 0; sym != NoSymbol && i < LENGTH(keys); i++)
		if (keys[i].keysym == sym && keys[i].mod == mods && keys[i].func) {
			keys[i].func(&keys[i].arg);
			return;
		}
}

/*
 * Click on a status-text segment. sxn-dwm-status builds the bar text as
 *   " <wifi>  ·  <volume>  ·  <battery>  ·  <date> "
 * segments separated by the middle dot. Map each segment to a command:
 *   wifi    -> wificmd   (the network panel)
 *   volume  -> volupcmd  (raise volume)
 *   battery -> batterycmd (the power panel)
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
	{ ClkClientWin,         MODKEY,         Button1,        movewindow,     {0} }, /* a floating window; a tiled one to another place */
	{ ClkClientWin,         MODKEY|ALT,     Button1,        movewindow,     {.i = 1} }, /* out of the layout, floating */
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
	/* In the scrolling layout, with Shift too, or sideways, along the columns */
	{ ClkClientWin,         MODKEY|SHIFT,   Button4,        scrollwheel,    {.i = -1} },
	{ ClkClientWin,         MODKEY|SHIFT,   Button5,        scrollwheel,    {.i = +1} },
	{ ClkRootWin,           MODKEY|SHIFT,   Button4,        scrollwheel,    {.i = -1} },
	{ ClkRootWin,           MODKEY|SHIFT,   Button5,        scrollwheel,    {.i = +1} },
	{ ClkClientWin,         MODKEY,         6,              scrollwheel,    {.i = -1} },
	{ ClkClientWin,         MODKEY,         7,              scrollwheel,    {.i = +1} },
	{ ClkRootWin,           MODKEY,         6,              scrollwheel,    {.i = -1} },
	{ ClkRootWin,           MODKEY,         7,              scrollwheel,    {.i = +1} },
};
