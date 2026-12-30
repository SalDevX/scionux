#include <fcntl.h>
#include <limits.h>
#include <drm_fourcc.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>

/* Taken from https://github.com/djpohly/dwl/issues/466 */
#define COLOR(hex)    { ((hex >> 24) & 0xFF) / 255.0f, \
                        ((hex >> 16) & 0xFF) / 255.0f, \
                        ((hex >> 8) & 0xFF) / 255.0f, \
                        (hex & 0xFF) / 255.0f }
/* appearance */
static const int sloppyfocus               = 1;  /* focus follows mouse */
static const int bypass_surface_visibility = 0;  /* 1 means idle inhibitors will disable idle tracking even if it's surface isn't visible  */
static const unsigned int borderpx         = 2;  /* border pixel of windows */
static const unsigned int snap             = 32; /* snap pixel */
/* Colours until the theme says otherwise; see loadtheme() below. */
static float rootcolor[]                   = COLOR(0x1a1b26ff);
static float bordercolor[]                 = COLOR(0x595959aa);
static float focuscolor[]                  = COLOR(0x33ccffee);
static float urgentcolor[]                 = COLOR(0xf7768eff);
/* This conforms to the xdg-protocol. Set the alpha to zero to restore the old behavior */
static const float fullscreen_bg[]         = {0.0f, 0.0f, 0.0f, 1.0f}; /* You can also use glsl colors */
/* Rounded corners, shadows and blur through scenefx, as picom does them in
 * the dwm session: corners of 10, no shadows, blur behind translucent windows. */
static const int corner_radius             = 10; /* radius of the corners of window contents, 0 disables them */
static const int corner_radius_only_floating = 0; /* 1 means only floating windows have rounded corners */
static const int shadow_sigma              = 0;  /* blur sigma and size of window shadows, 0 disables them */
static const float shadow_color[]          = COLOR(0x00000080);
/* blur behind translucent windows (dual Kawase); num_passes 0 is none. Off
 * unless sxn-blur says otherwise, see loadblur() */
static struct blur_data blur_data          = { .num_passes = 0, .radius = 5, .noise = 0.02f,
                                               .brightness = 1.0f, .contrast = 1.0f, .saturation = 1.1f };

/* tagging - TAGCOUNT must be no greater than 31 */
#define TAGCOUNT (9)

/* logging */
static int log_level = WLR_ERROR;

static const Rule rules[] = {
	/* app_id             title       tags mask     isfloating   monitor */
	{ "sxn-console",    NULL,       0,            1,           -1 }, /* the drop-down agent console floats */
	{ "sxn-ask",        NULL,       0,            1,           -1 }, /* and so do quick answers */
    /* default/example rule: can be changed but cannot be eliminated; at least one rule must exist */
};

/* Gaps: 10px around the screen edge and between windows.
 * Super + Shift + Backspace turns them off and on. */
static const int gappx = 10;
static int gaps = 1;

/* The area windows tile in: the window area less the outer gap. */
static struct wlr_box
gaparea(Monitor *m)
{
	int g = gaps ? gappx : 0;
	return (struct wlr_box){ .x = m->w.x + g, .y = m->w.y + g,
		.width = m->w.width - 2 * g, .height = m->w.height - 2 * g };
}

static int
tiledcount(Monitor *m)
{
	Client *c;
	int n = 0;

	wl_list_for_each(c, &clients, link)
		if (VISIBLEON(c, m) && !c->isfloating && !c->isfullscreen)
			n++;
	return n;
}

/* The default tiling, dwindle: each new window takes half
 * of the space the last one had, turning between side by side and stacked.
 * Super + minus / equal sets the first split. */
static void
dwindle(Monitor *m)
{
	struct wlr_box a = gaparea(m), b;
	int g = gaps ? gappx : 0, n = tiledcount(m), i = 0;
	Client *c;

	wl_list_for_each(c, &clients, link) {
		if (!VISIBLEON(c, m) || c->isfloating || c->isfullscreen)
			continue;
		b = a;
		if (i < n - 1) {
			if (i % 2 == 0) {
				b.width = i == 0 ? (int)roundf((a.width - g) * m->mfact) : (a.width - g) / 2;
				a.x += b.width + g;
				a.width -= b.width + g;
			} else {
				b.height = (a.height - g) / 2;
				a.y += b.height + g;
				a.height -= b.height + g;
			}
		}
		resize(c, b, 0);
		i++;
	}
}

/* dwm's tiling: the main windows on the left, the rest stacked on the right. */
static void
tilegaps(Monitor *m)
{
	struct wlr_box a = gaparea(m);
	int g = gaps ? gappx : 0, n = tiledcount(m), i = 0;
	int mn, mw, my = 0, ty = 0, h;
	Client *c;

	if (n == 0)
		return;
	mn = MIN(n, m->nmaster);
	if (n > m->nmaster)
		mw = m->nmaster ? (int)roundf((a.width - g) * m->mfact) : 0;
	else
		mw = a.width;
	wl_list_for_each(c, &clients, link) {
		if (!VISIBLEON(c, m) || c->isfloating || c->isfullscreen)
			continue;
		if (i < m->nmaster) {
			h = (a.height - my - g * (mn - i - 1)) / (mn - i);
			resize(c, (struct wlr_box){ .x = a.x, .y = a.y + my, .width = mw, .height = h }, 0);
			my += h + g;
		} else {
			h = (a.height - ty - g * (n - i - 1)) / (n - i);
			resize(c, (struct wlr_box){ .x = a.x + (mw ? mw + g : 0), .y = a.y + ty,
				.width = a.width - (mw ? mw + g : 0), .height = h }, 0);
			ty += h + g;
		}
		i++;
	}
}

/* One window at a time, filling the screen within the gaps. */
static void
monoclegaps(Monitor *m)
{
	Client *c;
	int n = 0;

	wl_list_for_each(c, &clients, link) {
		if (!VISIBLEON(c, m) || c->isfloating || c->isfullscreen)
			continue;
		resize(c, gaparea(m), 0);
		n++;
	}
	if (n)
		snprintf(m->ltsymbol, LENGTH(m->ltsymbol), "[%d]", n);
	if ((c = focustop(m)))
		wlr_scene_node_raise_to_top(&c->scene->node);
}

static void
togglegaps(const Arg *arg)
{
	gaps = !gaps;
	if (selmon)
		arrange(selmon);
}

/* Scrolling: windows stand in columns on a strip that runs on past the
 * screen's edges, like a roll of film, and the screen scrolls along it
 * instead of squeezing every window into view; dwm's "Scrolling"
 * (wm/dwm/config.h), which says how it behaves and what its keys do. The
 * rules are the same here; what differs is how dwl does it:
 *
 * A column past the screen's edges is hidden by switching its scene node
 * off, as dwl does a hidden tag's windows, since resize() pulls a window
 * that is wholly off its monitor back onto it (its geom is then wherever
 * that put it; its place on the strip is kept here). So is one that would
 * show on the monitor beside.
 *
 * A glide never blocks: a window's geom is at once where it's going, and
 * each frame of the monitor's output puts its scene node a bit nearer, just
 * before dwl draws it. A new target in mid-glide carries on from there.
 *
 * Focus that follows the pointer moves nothing: our own listeners stand
 * either side of dwl's for the pointer (setupfilms), so a focus change in
 * between them is the pointer's. Any other brings its column into view once
 * the event is dealt with. A click brings in the column it's on when the
 * button is let go, not pressed, so the window doesn't slide away under a
 * press and take it for a drag.
 *
 * dwl's list of windows isn't kept in the strip's order, as dwl walks it
 * while it arranges; Alt + Tab walks the strip instead, and the list takes
 * its order when the layout is left. */
#define MAXCOLS 64
#define MAXROWS 8

typedef struct {
	Client *win[MAXROWS];  /* top to bottom */
	int n;
	float w;               /* share of the area's width */
	float wasw;            /* its width before it filled the screen; 0 when it doesn't */
} Column;

typedef struct {
	Column col[MAXCOLS];   /* left to right */
	int ncol;
	int off;               /* how far the strip is scrolled past the area's left edge */
} Strip;

/* A monitor's strips, one a tag (the lowest in view), and its glide. */
typedef struct {
	struct wl_list link;
	Monitor *mon;
	Strip strip[TAGCOUNT];
	Client *shown;         /* the focused window the view last moved to show, or that the pointer focused */
	uint32_t view;         /* the tags in view when it was last laid out */
	long t0;               /* when the glide began; 0 when nothing moves */
	struct wl_listener frame, destroy;
} Film;

/* A window's place on a strip, off the screen or not. */
typedef struct {
	struct wl_list link;
	Client *c;
	int x, y, w, h;        /* where the strip has it */
	int fx, fy;            /* where the glide took it from */
	int cx, cy;            /* where it is now, while laying out */
	int rx;                /* x from the area's edge, what the view is anchored to */
	int whole;             /* its column was whole in view */
	int on;                /* laid out by the strip */
	int fresh;             /* just put on it: it appears where it goes */
	struct wlr_box geom;   /* what resize() made of it */
	struct wl_listener unmap;
} Place;

static const float colwidths[] = { 1.0f / 3, 0.5f, 2.0f / 3 };   /* Super + R */
static const float newcolw = 0.5f;   /* a new column's */
static const int scrollms = 180;     /* a glide */
static struct wl_list films = { &films, &films };
static struct wl_list places = { &places, &places };
static struct { Client *c; double x0; int w0, left; } coldrag;   /* a width being dragged: the view holds still and nothing glides */
/* A tiled window being dragged to another place ("Rearranging" below): the
 * view doesn't follow the focus meanwhile. */
static struct {
	Client *c;
	double x0, y0;
	int moved, side;                /* the pointer has moved; held at the screen's left or right edge */
	struct wl_event_source *timer;  /* the strip goes on while it's held there */
	struct wlr_scene_rect *fill, *rim;   /* the mark over the place it would take */
	struct wl_listener unmap;
} carried;
static Client *clicked;              /* the window a button went down on */
static int bypointer;                /* the pointer is being dealt with */
static struct wl_event_source *looking;   /* an idle callback waiting: lookagain */
static int layall;                    /* it lays out every strip, not only where focus has moved */

static void scrolling(Monitor *m);
static Film *filmof(Monitor *m);
static int laidout(Monitor *m, Client *c);
/* client.h's, which comes after this file */
static inline int client_is_x11(Client *c);
static inline struct wlr_surface *client_surface(Client *c);
static inline void client_get_size_hints(Client *c, struct wlr_box *max, struct wlr_box *min);

static int
isscroll(Monitor *m)
{
	return m && m->lt[m->sellt]->arrange == scrolling;
}

static long
msnow(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

/* Once dwl is done with the event: a strip whose focused column hasn't
 * been shown since focus went there is laid out, or every one. */
static void
lookedagain(void *data)
{
	Monitor *m;
	Client *c;
	int all = layall;

	looking = NULL;
	layall = 0;
	wl_list_for_each(m, &mons, link)
		if (isscroll(m) && (all || ((c = focustop(m)) && laidout(m, c) && c != filmof(m)->shown)))
			arrange(m);
}

static void
lookagain(int all)
{
	layall |= all;
	if (!looking)
		looking = wl_event_loop_add_idle(event_loop, lookedagain, NULL);
}

/* The column c is in, and its row; -1 when it isn't on the strip. */
static int
stripfind(Strip *s, Client *c, int *row)
{
	int i, k;

	for (i = 0; i < s->ncol; i++)
		for (k = 0; k < s->col[i].n; k++)
			if (s->col[i].win[k] == c) {
				if (row)
					*row = k;
				return i;
			}
	return -1;
}

static void
stripremove(Strip *s, int i, int k)
{
	Column *col = &s->col[i];

	memmove(&col->win[k], &col->win[k + 1], (col->n - k - 1) * sizeof(col->win[0]));
	if (--col->n == 0) {
		memmove(&s->col[i], &s->col[i + 1], (s->ncol - i - 1) * sizeof(s->col[0]));
		s->ncol--;
	}
}

static int
stripinsert(Strip *s, int i, Client *c, float width)
{
	if (s->ncol == MAXCOLS)
		return 0;
	memmove(&s->col[i + 1], &s->col[i], (s->ncol - i) * sizeof(s->col[0]));
	s->ncol++;
	memset(&s->col[i], 0, sizeof(s->col[i]));
	s->col[i].win[0] = c;
	s->col[i].n = 1;
	s->col[i].w = width;
	return 1;
}

/* A window closing leaves every strip, the hidden tags' too. dwl has taken
 * it off its own lists by now. */
static void
placegone(struct wl_listener *l, void *data)
{
	Place *p = wl_container_of(l, p, unmap);
	Film *f;
	int t, i, k;

	wl_list_for_each(f, &films, link) {
		if (f->shown == p->c)
			f->shown = NULL;
		for (t = 0; t < TAGCOUNT; t++)
			if ((i = stripfind(&f->strip[t], p->c, &k)) >= 0)
				stripremove(&f->strip[t], i, k);
	}
	if (coldrag.c == p->c)
		coldrag.c = NULL;
	if (clicked == p->c)
		clicked = NULL;
	wl_list_remove(&p->unmap.link);
	wl_list_remove(&p->link);
	free(p);
}

static Place *
placeof(Client *c)
{
	Place *p;

	wl_list_for_each(p, &places, link)
		if (p->c == c)
			return p;
	p = ecalloc(1, sizeof(*p));
	p->c = c;
	p->fresh = 1;
	wl_list_insert(&places, &p->link);
	LISTEN(&client_surface(c)->events.unmap, &p->unmap, placegone);
	return p;
}

/* Where p is at now, gliding or not. */
static void
placeat(Film *f, Place *p, long now, int *x, int *y)
{
	double e = f->t0 ? (double)(now - f->t0) / scrollms : 1.0;

	e = e >= 1.0 ? 0.0 : 1.0 - e;
	e = e * e * e;   /* what's left of the way, eased out */
	*x = p->x + (int)lround((p->fx - p->x) * e);
	*y = p->y + (int)lround((p->fy - p->y) * e);
}

/* Whether b would show on an output other than m's. */
static int
onother(Monitor *m, struct wlr_box *b)
{
	struct wlr_scene_output *so;
	struct wlr_box o, part;

	wl_list_for_each(so, &scene->outputs, link) {
		if (so->output == m->wlr_output || !so->output->enabled)
			continue;
		o.x = so->x;
		o.y = so->y;
		wlr_output_effective_resolution(so->output, &o.width, &o.height);
		if (wlr_box_intersection(&part, b, &o))
			return 1;
	}
	return 0;
}

/* An output is being unplugged: dwl has let go of it (cleanupmon), but the
 * scene still draws it, and the windows that have come onto it are taken
 * off it next. The scene only does that for windows that are on: one
 * switched off in between stays on the dead output, and wlroots ends the
 * session over it. */
static int
unplugging(void)
{
	struct wlr_scene_output *so;

	wl_list_for_each(so, &scene->outputs, link)
		if (!so->output->data)
			return 1;
	return 0;
}

/* Puts every window of the strip in view where it is at now; 0 once the
 * glide is over. One not in the window area, or that would show on another
 * monitor, is off. */
static int
filmput(Film *f, long now)
{
	Monitor *m = f->mon;
	struct wlr_box b, part;
	Place *p;
	int show;

	if (unplugging()) {   /* nothing is hidden now; again once it's gone, before anything is drawn */
		lookagain(1);
		return f->t0 != 0;
	}
	wl_list_for_each(p, &places, link) {
		if (!p->on || p->c->mon != m)
			continue;
		placeat(f, p, now, &b.x, &b.y);
		b.width = p->c->geom.width;
		b.height = p->c->geom.height;
		show = wlr_box_intersection(&part, &b, &m->w) && !onother(m, &b);
		wlr_scene_node_set_enabled(&p->c->scene->node, show);
		if (show)
			wlr_scene_node_set_position(&p->c->scene->node, b.x, b.y);
	}
	return f->t0 && now - f->t0 < scrollms;
}

/* Ends m's glide and gives its windows back to dwl, where their geom says. */
static void
filmleave(Film *f)
{
	Place *p;

	f->t0 = 0;
	wl_list_for_each(p, &places, link)
		if (p->on && p->c->mon == f->mon) {
			p->on = 0;
			wlr_scene_node_set_position(&p->c->scene->node, p->c->geom.x, p->c->geom.y);
		}
}

static void raisepopped(void);

/* The monitor is about to draw: our listener runs before dwl's. */
static void
filmframe(struct wl_listener *l, void *data)
{
	Film *f = wl_container_of(l, f, frame);

	raisepopped();
	if (!f->t0)
		return;
	if (!isscroll(f->mon)) {
		filmleave(f);
		return;
	}
	if (filmput(f, msnow()))
		wlr_output_schedule_frame(f->mon->wlr_output);
	else
		f->t0 = 0;
	/* the windows moved under the pointer, which isn't the pointer moving */
	motionnotify(0, NULL, 0, 0, 0, 0);
}

static void
filmgone(struct wl_listener *l, void *data)
{
	Film *f = wl_container_of(l, f, destroy);

	wl_list_remove(&f->frame.link);
	wl_list_remove(&f->destroy.link);
	wl_list_remove(&f->link);
	free(f);
}

static Film *
filmof(Monitor *m)
{
	Film *f;

	wl_list_for_each(f, &films, link)
		if (f->mon == m)
			return f;
	f = ecalloc(1, sizeof(*f));
	f->mon = m;
	wl_list_insert(&films, &f->link);
	f->frame.notify = filmframe;
	wl_list_insert(&m->wlr_output->events.frame.listener_list, &f->frame.link);   /* first in line */
	LISTEN(&m->wlr_output->events.destroy, &f->destroy, filmgone);
	return f;
}

static Strip *
stripof(Film *f)
{
	uint32_t tags = f->mon->tagset[f->mon->seltags] & TAGMASK;

	return &f->strip[tags ? __builtin_ctz(tags) : 0];
}

/* c takes room on m's strip: tiled and in view, fullscreen or not; and it
 * is laid out there: not while it's fullscreen. */
static int
onstrip(Monitor *m, Client *c)
{
	return VISIBLEON(c, m) && !c->isfloating;
}

static int
laidout(Monitor *m, Client *c)
{
	return onstrip(m, c) && !c->isfullscreen;
}

/* The windows of a column there is room for. */
static int
coltiled(Monitor *m, Column *col)
{
	int k, n = 0;

	for (k = 0; k < col->n; k++)
		n += onstrip(m, col->win[k]);
	return n;
}

/* The strip made to match the windows: those out of view leave it, tiled
 * ones not on it yet get a column each right of the column focused last (in
 * dwl's order when the strip was empty, as when the layout is picked). */
static void
stripsync(Monitor *m, Strip *s)
{
	Client *c;
	int i, k, at = -1;

	for (i = s->ncol - 1; i >= 0; i--)
		for (k = s->col[i].n - 1; k >= 0; k--)
			if (!VISIBLEON(s->col[i].win[k], m))
				stripremove(s, i, k);
	wl_list_for_each(c, &fstack, flink)
		if ((at = stripfind(s, c, NULL)) >= 0)
			break;
	wl_list_for_each(c, &clients, link) {
		if (!onstrip(m, c) || stripfind(s, c, NULL) >= 0)
			continue;
		if (at < 0)
			at = s->ncol - 1;
		if (stripinsert(s, at + 1, c, newcolw))
			at++;
		else if (s->col[MAXCOLS - 1].n < MAXROWS)   /* the strip is full: the last column takes it */
			s->col[MAXCOLS - 1].win[s->col[MAXCOLS - 1].n++] = c;
		placeof(c)->fresh = 1;
	}
}

/* A width from a column's share: two halves and a gap fill the area. */
static int
colpx(float w, int aw, int g)
{
	return MAX(1, MIN(aw, (int)(w * (aw + g) + 0.5f) - g));
}

/* A column's width: its share, or what its windows say they need. */
static int
colwidth(Monitor *m, Column *col, int aw, int g)
{
	struct wlr_box max, min;
	int k, w = colpx(col->w, aw, g);

	for (k = 0; k < col->n; k++)
		if (laidout(m, col->win[k])) {
			memset(&max, 0, sizeof(max));
			memset(&min, 0, sizeof(min));
			client_get_size_hints(col->win[k], &max, &min);
			w = MAX(w, min.width + 2 * (int)col->win[k]->bw);
		}
	return MIN(w, aw);
}

static void
scrolling(Monitor *m)
{
	Film *f = filmof(m);
	Strip *s = stripof(f);
	struct wlr_box a = gaparea(m);
	Client *c, *sel = focustop(m);
	Place *p;
	int g = gaps ? gappx : 0, hold = coldrag.c && coldrag.c->mon == m, still = hold || carried.c;
	int jump = f->view != m->tagset[m->seltags], changed = 0, moving = 0;
	int cx[MAXCOLS], cw[MAXCOLS], i, k, j, n, was, pos = 0, total, x, y, h;
	long now = msnow();

	stripsync(m, s);
	/* Where each window is, in mid-glide or not: where the strip has it,
	 * unless something else has moved it since. */
	wl_list_for_each(p, &places, link) {
		if (p->c->mon != m)
			continue;
		if (p->on && wlr_box_equal(&p->geom, &p->c->geom)) {
			placeat(f, p, now, &p->cx, &p->cy);
		} else {
			p->cx = p->c->geom.x;
			p->cy = p->c->geom.y;
		}
		if (p->on)   /* one that leaves the strip now is where its geom says */
			wlr_scene_node_set_position(&p->c->scene->node, p->c->geom.x, p->c->geom.y);
	}
	for (i = 0; i < s->ncol; i++) {
		cw[i] = coltiled(m, &s->col[i]) ? colwidth(m, &s->col[i], a.width, g) : 0;
		cx[i] = pos;
		if (cw[i])
			pos += cw[i] + g;
	}
	total = pos ? pos - g : 0;
	/* The focused column stays where it was in the area, as sizes change
	 * and columns come and go beside it, unless the view moves to show it
	 * (or to keep it whole): by the least that shows it whole. */
	if (!still && sel && laidout(m, sel) && (i = stripfind(s, sel, NULL)) >= 0) {
		p = placeof(sel);
		if (!p->fresh)
			s->off = cx[i] - p->rx;
		if (sel != f->shown || (p->whole && !p->fresh) || cx[i] + cw[i] <= s->off || cx[i] >= s->off + a.width) {
			if (cx[i] < s->off)
				s->off = cx[i];
			else if (cx[i] + cw[i] > s->off + a.width)
				s->off = cx[i] + cw[i] - a.width;
		}
		f->shown = sel;
	}
	if (!hold)
		s->off = total <= a.width ? -(a.width - total) / 2 : MAX(0, MIN(s->off, total - a.width));
	wl_list_for_each(p, &places, link)
		if (p->c->mon == m && p->on && (!laidout(m, p->c) || stripfind(s, p->c, NULL) < 0))
			p->on = 0;
	for (i = 0; i < s->ncol; i++) {
		for (k = n = 0; k < s->col[i].n; k++)
			n += laidout(m, s->col[i].win[k]);
		x = a.x + cx[i] - s->off;
		for (k = j = 0, y = a.y; k < s->col[i].n && n; k++) {
			if (!laidout(m, (c = s->col[i].win[k])))
				continue;
			h = j == n - 1 ? a.y + a.height - y : (a.height - g * (n - 1)) / n;
			p = placeof(c);
			was = p->on;
			changed |= !was || p->x != x || p->y != y;
			if (p->fresh || jump) {
				p->cx = x;
				p->cy = y;
			}
			resize(c, (struct wlr_box){ .x = x, .y = y, .width = cw[i], .height = h }, 0);
			p->geom = c->geom;
			p->x = x;
			p->y = y;
			p->w = cw[i];
			p->h = h;
			p->rx = cx[i] - s->off;
			p->whole = p->rx >= 0 && p->rx + cw[i] <= a.width;
			p->on = 1;
			p->fresh = 0;
			j++;
			y += h + g;
		}
	}
	/* A glide already on its way to the same places goes on as it is. */
	if (changed || jump) {
		wl_list_for_each(p, &places, link) {
			if (!p->on || p->c->mon != m)
				continue;
			p->fx = p->cx;
			p->fy = p->cy;
			moving |= p->fx != p->x || p->fy != p->y;
		}
		f->t0 = moving && !hold ? now : 0;
	}
	f->view = m->tagset[m->seltags];
	filmput(f, now);
	if (f->t0 && m->wlr_output->data == m)
		wlr_output_schedule_frame(m->wlr_output);
}

/* Mission Control's picture of c: where the strip has it, past the screen's
 * edges too, so the columns keep their order. */
static struct wlr_box
stripbox(Client *c)
{
	Place *p;

	/* one on a hidden tag too, while nothing else has moved it */
	if (isscroll(c->mon) && !c->isfloating && !c->isfullscreen)
		wl_list_for_each(p, &places, link)
			if (p->c == c && !p->fresh && wlr_box_equal(&p->geom, &c->geom))
				return (struct wlr_box){ .x = p->x, .y = p->y, .width = p->w, .height = p->h };
	return c->geom;
}

/* After a change on the strip: the view shows the focused column again. */
static void
stripchanged(Monitor *m)
{
	filmof(m)->shown = NULL;
	arrange(m);
}

/* Theme. sxn-theme renders the theme's colours to
 * ~/.local/state/scionux/theme/dwl-colors, one "<name> 0xRRGGBBAA" a line, and
 * writes theme.name beside it last. dwl watches that directory and recolours
 * when theme.name lands. setuptheme() is called from setup() in dwl.c. */
static void
setcolor(float *color, unsigned int hex)
{
	color[0] = ((hex >> 24) & 0xFF) / 255.0f;
	color[1] = ((hex >> 16) & 0xFF) / 255.0f;
	color[2] = ((hex >> 8) & 0xFF) / 255.0f;
	color[3] = (hex & 0xFF) / 255.0f;
}

static void
loadtheme(void)
{
	const char *home = getenv("HOME");
	char path[PATH_MAX], name[16];
	unsigned int hex;
	FILE *f;

	if (!home)
		return;
	snprintf(path, sizeof(path), "%s/.local/state/scionux/theme/dwl-colors", home);
	if (!(f = fopen(path, "r")))
		return;
	while (fscanf(f, "%15s %x", name, &hex) == 2) {
		if (!strcmp(name, "root"))
			setcolor(rootcolor, hex);
		else if (!strcmp(name, "border"))
			setcolor(bordercolor, hex);
		else if (!strcmp(name, "focus"))
			setcolor(focuscolor, hex);
		else if (!strcmp(name, "urgent"))
			setcolor(urgentcolor, hex);
	}
	fclose(f);
}

/* The blur behind the terminals, which sxn-blur keeps in
 * ~/.local/state/scionux/blur: off, soft or deep, and its amount, 1 to 20.
 * Each amount is about as wide as picom's at that strength, measured across
 * an edge (the library's dv_blurwidth has the widths). */
static int termblur, dockglass;   /* the terminals have it; the dock does (its style is frosted) */
static float termstrength = 1, dockstrength = 1;   /* of blur_data, which is the wider of the two */

/* The first line of a file in the dock's settings folder. */
static void
docksetting(const char *name, char *line, int size)
{
	const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char path[PATH_MAX];
	FILE *f;

	line[0] = '\0';
	if (config && *config)
		snprintf(path, sizeof(path), "%s/scionux/dock/%s", config, name);
	else
		snprintf(path, sizeof(path), "%s/.config/scionux/dock/%s", home ? home : "", name);
	if (!(f = fopen(path, "r")))
		return;
	if (!fgets(line, size, f))
		line[0] = '\0';
	fclose(f);
	line[strcspn(line, "\n")] = '\0';
}

static void
loadblur(void)
{
	static const unsigned char widths[][2] = {   /* passes, radius */
		{ 1, 2 }, { 1, 3 }, { 2, 3 }, { 2, 4 }, { 2, 6 }, { 2, 7 }, { 3, 4 }, { 3, 6 }, { 3, 7 }, { 4, 4 },
		{ 4, 5 }, { 4, 7 }, { 4, 8 }, { 4, 10 }, { 4, 11 }, { 5, 6 }, { 5, 7 }, { 5, 8 }, { 5, 10 }, { 5, 11 },
	};
	const char *home = getenv("HOME");
	char path[PATH_MAX], word[8] = "";
	char line[32];
	int amount = 0, term = 0, dock = 0, size[2] = { 0, 0 };
	FILE *f;

	termblur = 0;
	docksetting("style", line, sizeof(line));
	if ((dockglass = !strcmp(line, "frosted"))) {
		docksetting("blur", line, sizeof(line));
		amount = atoi(line);
		if (amount < 1 || amount > (int)LENGTH(widths))
			amount = 12;
		dock = amount;
	}
	snprintf(path, sizeof(path), "%s/.local/state/scionux/blur", home ? home : "");
	f = fopen(path, "r");
	amount = 0;
	if (f && fscanf(f, "%7s %d", word, &amount) >= 1 && (!strcmp(word, "soft") || !strcmp(word, "deep"))) {
		if (amount < 1 || amount > (int)LENGTH(widths))
			amount = strcmp(word, "deep") ? 8 : 14;
		termblur = 1;
		term = amount;
	}
	if (f)
		fclose(f);

	/* SceneFX has one amount for the scene: it is the wider one's, and the
	 * other is a share of it (how far a blur reaches: radius times 2 to the
	 * passes and one). */
	amount = term > dock ? term : dock;
	blur_data.num_passes = amount ? widths[amount - 1][0] : 0;
	if (!amount)
		return;
	blur_data.radius = widths[amount - 1][1];
	if (term)
		size[0] = widths[term - 1][1] << (widths[term - 1][0] + 1);
	if (dock)
		size[1] = widths[dock - 1][1] << (widths[dock - 1][0] + 1);
	termstrength = !term || term >= dock ? 1 : (float)size[0] / (float)size[1];
	dockstrength = !dock || dock >= term ? 1 : (float)size[1] / (float)size[0];
}

/* Of the windows only the terminals (foot, and sxn-ui term's names for it) have the blur:
 * behind any other app it would be work for nothing. resize() in dwl.c asks. */
static inline const char *client_get_appid(Client *c);   /* client.h comes after this */
static int
blurred(Client *c)
{
	static const char *const glass[] = { "foot", "Alacritty", "sxn-terminal", "sxn-agent",
		"sxn-calc", "sxn-console", "sxn-ask" };
	const char *id;
	size_t i;

	if (!termblur || c->isfullscreen || !(id = client_get_appid(c)))
		return 0;
	for (i = 0; i < LENGTH(glass); i++)
		if (!strcmp(id, glass[i]))
			return 1;
	return 0;
}

/* resize() in dwl.c has a tiled terminal show the wallpaper's blur, made once
 * at the scene's amount. While the dock's is wider the terminals need one of
 * their own. */
static void
blurlayer(struct wlr_scene_blur *blur, int wallpaper)
{
	wlr_scene_blur_set_strength(blur, termstrength);
	wlr_scene_blur_set_should_only_blur_bottom_layer(blur, wallpaper && termstrength >= 1);
}

/* The frosted dock: a blur of all that is behind its surface, windows too,
 * shown only where the dock's own picture is (its shelf's round corners, its
 * slide). dwl.c knows nothing of it: a listener after its own on the layer
 * shell, set from the idle callback that makes the request FIFO. */
typedef struct {
	struct wl_list link;
	struct wlr_layer_surface_v1 *surface;
	struct wlr_scene_blur *blur;
	struct wl_listener commit, destroy;
} DockGlass;
static struct wl_list dockglasses;

static void
firstbuffer(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
	struct wlr_scene_buffer **first = data;

	if (!*first)
		*first = buffer;
}

static void
placedockglass(DockGlass *g)
{
	struct wlr_surface *surface = g->surface->surface;
	struct wlr_scene_buffer *buffer = NULL;
	int on = dockglass && surface->mapped;

	wlr_scene_node_set_enabled(&g->blur->node, on);
	if (!on)
		return;
	wlr_scene_node_for_each_buffer(&g->blur->node.parent->node, firstbuffer, &buffer);
	if (wlr_scene_blur_get_transparency_mask_source(g->blur) != buffer)
		wlr_scene_blur_set_transparency_mask_source(g->blur, buffer);
	wlr_scene_blur_set_strength(g->blur, dockstrength);
	wlr_scene_blur_set_size(g->blur, surface->current.width, surface->current.height);
}

static void
dockcommit(struct wl_listener *listener, void *data)
{
	DockGlass *g = wl_container_of(listener, g, commit);
	placedockglass(g);
}

static void
dockgone(struct wl_listener *listener, void *data)
{
	DockGlass *g = wl_container_of(listener, g, destroy);

	wl_list_remove(&g->link);
	wl_list_remove(&g->commit.link);
	wl_list_remove(&g->destroy.link);
	free(g);   /* the node goes with the surface's tree */
}

static void
newdock(struct wl_listener *listener, void *data)
{
	struct wlr_layer_surface_v1 *surface = data;
	DockGlass *g;
	struct wlr_scene_tree *tree;

	/* dwl's own listener has run: data is its LayerSurface, or none when it
	 * had no output to put it on */
	if (!surface->data || !surface->namespace || strcmp(surface->namespace, "sxn-dock"))
		return;
	tree = ((LayerSurface *)surface->data)->scene;
	g = ecalloc(1, sizeof(*g));
	g->surface = surface;
	g->blur = wlr_scene_blur_create(tree, 0, 0);
	wlr_scene_node_lower_to_bottom(&g->blur->node);
	wlr_scene_node_set_enabled(&g->blur->node, 0);
	wlr_scene_blur_set_should_only_blur_bottom_layer(g->blur, 0);
	g->commit.notify = dockcommit;
	wl_signal_add(&surface->surface->events.commit, &g->commit);
	g->destroy.notify = dockgone;
	wl_signal_add(&surface->events.destroy, &g->destroy);
	wl_list_insert(&dockglasses, &g->link);
}

static struct wl_listener docklistener = { .notify = newdock };
static struct wl_listener shelllistener;

/* wlroots wants nothing listening to a layer shell that goes. */
static void
shellgone(struct wl_listener *listener, void *data)
{
	wl_list_remove(&docklistener.link);
	wl_list_remove(&shelllistener.link);
}

static void
setupdockglass(void)
{
	wl_list_init(&dockglasses);
	wl_signal_add(&layer_shell->events.new_surface, &docklistener);
	LISTEN(&layer_shell->events.destroy, &shelllistener, shellgone);
}

static void
blurchanged(void)
{
	DockGlass *g;
	Client *c;
	Monitor *m;

	loadblur();
	wlr_scene_set_blur_data(scene, blur_data.num_passes, (int)blur_data.radius, blur_data.noise,
			blur_data.brightness, blur_data.contrast, blur_data.saturation);
	wl_list_for_each(m, &mons, link) {
		wlr_scene_node_set_enabled(&m->blur->node, blur_data.num_passes > 0);
		wlr_scene_optimized_blur_mark_dirty(m->blur);
	}
	wl_list_for_each(c, &clients, link)
		resize(c, c->geom, 0);   /* which asks blurred() and blurlayer() */
	if (dockglasses.next)
		wl_list_for_each(g, &dockglasses, link)
			placedockglass(g);
}

#define wlr_scene_blur_set_should_only_blur_bottom_layer(blur, wallpaper) blurlayer(blur, wallpaper)

/* The dock's settings folder: its style or blur changed. */
static int
dockchanged(int fd, uint32_t mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	const struct inotify_event *event;
	int changed = 0;
	ssize_t len;
	char *p;

	while ((len = read(fd, buf, sizeof(buf))) > 0)
		for (p = buf; p < buf + len; p += sizeof(*event) + event->len) {
			event = (const struct inotify_event *)p;
			changed |= event->len && (!strcmp(event->name, "style") || !strcmp(event->name, "blur"));
		}
	if (changed)
		blurchanged();
	return 0;
}

/* Follows it; the dock makes the folder, so this does too when it's first. */
static void
watchdock(struct wl_event_loop *loop)
{
	const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char path[PATH_MAX], *p;
	int fd;

	if (config && *config)
		snprintf(path, sizeof(path), "%s/scionux/dock", config);
	else if (home)
		snprintf(path, sizeof(path), "%s/.config/scionux/dock", home);
	else
		return;
	for (p = path + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(path, 0755);
			*p = '/';
		}
	mkdir(path, 0755);
	if ((fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) < 0)
		return;
	if (inotify_add_watch(fd, path, IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE) < 0) {
		close(fd);
		return;
	}
	wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE, dockchanged, NULL);
}

static int
themechanged(int fd, uint32_t mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	const struct inotify_event *event;
	Client *c, *focused;
	ssize_t len;
	char *p;
	int changed = 0, blur = 0;

	while ((len = read(fd, buf, sizeof(buf))) > 0) {
		for (p = buf; p < buf + len; p += sizeof(*event) + event->len) {
			event = (const struct inotify_event *)p;
			if (event->len && !strcmp(event->name, "theme.name"))
				changed = 1;
			else if (event->len && !strcmp(event->name, "blur"))
				blur = 1;
		}
	}
	if (blur)
		blurchanged();
	if (!changed)
		return 0;

	loadtheme();
	wlr_scene_rect_set_color(root_bg, rootcolor);
	focused = focustop(selmon);
	wl_list_for_each(c, &clients, link)
		wlr_scene_rect_set_color(c->border,
			c == focused ? focuscolor : c->isurgent ? urgentcolor : bordercolor);
	return 0;
}

static void setuprequests(void *data);
static void loadscale(void);

static void
setuptheme(struct wl_event_loop *loop)
{
	const char *home = getenv("HOME");
	char path[PATH_MAX];
	int fd;

	/* The bar's requests, once the loop runs (see setuprequests below). */
	wl_event_loop_add_idle(loop, setuprequests, loop);
	loadtheme();
	loadblur();
	loadscale();
	watchdock(loop);
	if (!home)
		return;
	snprintf(path, sizeof(path), "%s/.local/state/scionux", home);
	if ((fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) < 0)
		return;
	if (inotify_add_watch(fd, path, IN_MOVED_TO | IN_CLOSE_WRITE) < 0) {
		close(fd);
		return;
	}
	wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE, themechanged, NULL);
}

/* layout(s): Super + L cycles through them in this order */
static const Layout layouts[] = {
	/* symbol     arrange function */
	{ "[@]",      dwindle },     /* the default */
	{ "[]=",      tilegaps },    /* dwm's main-and-stack */
	{ "[M]",      monoclegaps },
	{ "[S]",      scrolling },   /* columns on a strip the screen scrolls along */
	{ "><>",      NULL },        /* no layout function means floating behavior */
};

/* monitors */
/* (x=-1, y=-1) is reserved as an "autoconfigure" monitor position indicator
 * WARNING: negative values other than (-1, -1) cause problems with Xwayland clients due to
 * https://gitlab.freedesktop.org/xorg/xserver/-/issues/899 */
static MonitorRule monrules[] = {   /* not const: loadscale() sets the built-in screen's */
   /* name        mfact  nmaster scale layout       rotate/reflect                x    y
    * example of a HiDPI laptop monitor:
    { "eDP-1",    0.5f,  1,      2,    &layouts[0], WL_OUTPUT_TRANSFORM_NORMAL,   -1,  -1 }, */
	{ "eDP-1",    0.5f,  1,      2,    &layouts[0], WL_OUTPUT_TRANSFORM_NORMAL,   -1,  -1 }, /* the built-in screen: loadscale()'s, else 2 */
	{ NULL,       0.5f,  1,      1,    &layouts[0], WL_OUTPUT_TRANSFORM_NORMAL,   -1,  -1 },
	/* default monitor rule: can be changed but cannot be eliminated; at least one monitor rule must exist */
};

/* The built-in screen starts at the scale the dwm session draws at,
 * ~/.local/state/scionux/scale in hundredths (sxn-dwl-session has
 * sxn-dwm-scale work it out the first time; both sessions' display panels
 * set it), so dwl's first frame is already at it and the sessions look
 * alike. Read before the outputs are, from setuptheme(). */
static void
loadscale(void)
{
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	char path[PATH_MAX];
	MonitorRule *r;
	FILE *f;
	int v = 0;

	if (state && *state)
		snprintf(path, sizeof(path), "%s/scionux/scale", state);
	else if (home)
		snprintf(path, sizeof(path), "%s/.local/state/scionux/scale", home);
	else
		return;
	if (!(f = fopen(path, "r")))
		return;
	if (fscanf(f, "%d", &v) != 1)
		v = 0;
	fclose(f);
	if (v < 100 || v > 400)
		return;
	for (r = monrules; r < END(monrules); r++)
		if (r->name && (!strncmp(r->name, "eDP", 3) || !strncmp(r->name, "LVDS", 4)
				|| !strncmp(r->name, "DSI", 3)))
			r->scale = v / 100.0f;
}

/* The wallpaper. dwl draws it itself, at the bottom of the layer shell's
 * backgrounds, so it is in the first frame: swaybg showed it half a second
 * and more after dwl started, reading the picture whole (580 ms for 16
 * megapixels), and the screen was the theme's colour meanwhile. It shows a
 * copy at the display's own pixel size, made ahead by sxn-display
 * --wallpaper (sxn-background runs it when the wallpaper is set):
 * ~/.cache/scionux/wallpaper/<w>x<h>.xrgb, the pixels as XRGB8888, mapped
 * and handed to the renderer as they are. A display with no copy at its size
 * asks for one (sxn-background cache) and keeps what it showed meanwhile; a
 * copy moved into the folder is shown at once (inotify). The runtime
 * folder's "wallpaper" tells sxn-background this dwl does it, so it doesn't
 * start swaybg. */
typedef struct {
	struct wlr_buffer base;
	void *data;
	size_t size;
} Wall;

typedef struct {
	struct wlr_output *output;
	struct wlr_scene_buffer *node;
	int w, h;                     /* the copy shown, in pixels */
	struct wl_listener destroy;
	struct wl_list link;
} Ground;

static struct wl_list grounds;
static struct wl_listener groundslayout, groundslayoutgone;
static char walldir[PATH_MAX];
static char wallasked[32];        /* the size last asked for */

static void
walldestroy(struct wlr_buffer *buffer)
{
	Wall *wall = wl_container_of(buffer, wall, base);

	munmap(wall->data, wall->size);
	free(wall);
}

static bool
wallaccess(struct wlr_buffer *buffer, uint32_t flags, void **data, uint32_t *format, size_t *stride)
{
	Wall *wall = wl_container_of(buffer, wall, base);

	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;
	*data = wall->data;
	*format = DRM_FORMAT_XRGB8888;
	*stride = (size_t)buffer->width * 4;
	return true;
}

static void
wallaccessend(struct wlr_buffer *buffer)
{
}

/* The pointer goes through it: dwl's xytonode() takes any buffer it finds
 * for a surface's. */
static bool
wallinput(struct wlr_scene_buffer *buffer, double *x, double *y)
{
	return false;
}

static const struct wlr_buffer_impl wallimpl = {
	.destroy = walldestroy,
	.begin_data_ptr_access = wallaccess,
	.end_data_ptr_access = wallaccessend,
};

/* The copy for w by h pixels; NULL when there's none. The file is replaced
 * by moving another onto it, never rewritten, so the mapping stays whole. */
static struct wlr_buffer *
wallcopy(int w, int h)
{
	char path[PATH_MAX + 32];
	struct stat st;
	Wall *wall;
	void *data;
	int fd;

	if (!*walldir)
		return NULL;
	snprintf(path, sizeof(path), "%s/%dx%d.xrgb", walldir, w, h);
	if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		return NULL;
	if (fstat(fd, &st) < 0 || st.st_size != (off_t)w * h * 4
			|| (data = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0)) == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	close(fd);
	wall = ecalloc(1, sizeof(*wall));
	wall->data = data;
	wall->size = st.st_size;
	wlr_buffer_init(&wall->base, &wallimpl, w, h);
	return &wall->base;
}

/* Its output is gone, after dwl's cleanupmon(), which listened first. */
static void
groundgone(struct wl_listener *listener, void *data)
{
	Ground *g = wl_container_of(listener, g, destroy);

	if (g->node)
		wlr_scene_node_destroy(&g->node->node);
	wl_list_remove(&g->destroy.link);
	wl_list_remove(&g->link);
	free(g);
}

/* m's wallpaper at its place and size; again when the copies have changed.
 * Nothing is switched off: a node switched off while its output is being
 * unplugged makes wlroots abort (see unplugging()). */
static void
placeground(Monitor *m, int again)
{
	struct wlr_buffer *buffer;
	Ground *g = NULL, *it;
	char size[32];
	int w, h;

	wl_list_for_each(it, &grounds, link)
		if (it->output == m->wlr_output)
			g = it;
	if (!g) {
		g = ecalloc(1, sizeof(*g));
		g->output = m->wlr_output;
		LISTEN(&m->wlr_output->events.destroy, &g->destroy, groundgone);
		wl_list_insert(&grounds, &g->link);
	}
	if (!m->wlr_output->enabled || m->m.width <= 0 || m->m.height <= 0)
		return;
	wlr_output_transformed_resolution(m->wlr_output, &w, &h);
	if (again || w != g->w || h != g->h) {
		if ((buffer = wallcopy(w, h))) {
			if (g->node)
				wlr_scene_buffer_set_buffer(g->node, buffer);
			else if ((g->node = wlr_scene_buffer_create(layers[LyrBg], buffer)))
				g->node->point_accepts_input = wallinput;
			wlr_buffer_drop(buffer);
			g->w = w;
			g->h = h;
		} else {
			snprintf(size, sizeof(size), "%dx%d", w, h);
			if (strcmp(size, wallasked)) {
				snprintf(wallasked, sizeof(wallasked), "%s", size);
				spawn(&(Arg){ .v = (const char *[]){ "sxn-background", "cache", NULL } });
			}
		}
	}
	if (!g->node)
		return;
	wlr_scene_node_set_position(&g->node->node, m->m.x, m->m.y);
	wlr_scene_buffer_set_dest_size(g->node, m->m.width, m->m.height);
	wlr_scene_node_lower_to_bottom(&g->node->node);
	wlr_scene_optimized_blur_mark_dirty(m->blur);
}

static void
placegrounds(struct wl_listener *listener, void *data)
{
	Monitor *m;

	wl_list_for_each(m, &mons, link)
		placeground(m, 0);
}

/* wlroots wants its signals' lists empty when it ends */
static void
groundsend(struct wl_listener *listener, void *data)
{
	wl_list_remove(&groundslayout.link);
	wl_list_remove(&groundslayoutgone.link);
}

static int
wallchanged(int fd, uint32_t mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	const struct inotify_event *event;
	ssize_t len;
	size_t n;
	char *p;
	int changed = 0;
	Monitor *m;

	while ((len = read(fd, buf, sizeof(buf))) > 0)
		for (p = buf; p < buf + len; p += sizeof(*event) + event->len) {
			event = (const struct inotify_event *)p;
			n = event->len ? strlen(event->name) : 0;
			changed |= n > 5 && event->name[0] != '.' && !strcmp(event->name + n - 5, ".xrgb");
		}
	if (!changed)
		return 0;
	*wallasked = '\0';
	wl_list_for_each(m, &mons, link)
		placeground(m, 1);
	return 0;
}

/* From setuprequests(), once the outputs are there and before the first
 * frame is drawn. */
static void
setupgrounds(struct wl_event_loop *loop)
{
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	char path[PATH_MAX - 16];   /* with /wallpaper, walldir's */
	Monitor *m;
	int fd;

	wl_list_init(&grounds);
	if (cache && *cache)
		snprintf(path, sizeof(path), "%s", cache);
	else if (home)
		snprintf(path, sizeof(path), "%s/.cache", home);
	else
		return;
	mkdir(path, 0700);
	strncat(path, "/scionux", sizeof(path) - strlen(path) - 1);
	mkdir(path, 0755);
	snprintf(walldir, sizeof(walldir), "%s/wallpaper", path);
	mkdir(walldir, 0755);
	if ((fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) >= 0) {
		if (inotify_add_watch(fd, walldir, IN_MOVED_TO) >= 0)
			wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE, wallchanged, NULL);
		else
			close(fd);
	}
	LISTEN(&output_layout->events.change, &groundslayout, placegrounds);
	LISTEN(&output_layout->events.destroy, &groundslayoutgone, groundsend);
	wl_list_for_each(m, &mons, link)
		placeground(m, 0);
}

/* keyboard */
static const struct xkb_rule_names xkb_rules = {
	/* can specify fields: rules, model, layout, variant, options */
	/* example:
	.options = "ctrl:nocaps",
	*/
	.options = NULL,
};

static const int repeat_rate = 40;
static const int repeat_delay = 250;

/* Trackpad */
static const int tap_to_click = 1;
static const int tap_and_drag = 1;
static const int drag_lock = 1;
static const int natural_scrolling = 1;
static const int disable_while_typing = 1;
static const int left_handed = 0;
static const int middle_button_emulation = 0;
/* You can choose between:
LIBINPUT_CONFIG_SCROLL_NO_SCROLL
LIBINPUT_CONFIG_SCROLL_2FG
LIBINPUT_CONFIG_SCROLL_EDGE
LIBINPUT_CONFIG_SCROLL_ON_BUTTON_DOWN
*/
static const enum libinput_config_scroll_method scroll_method = LIBINPUT_CONFIG_SCROLL_2FG;

/* You can choose between:
LIBINPUT_CONFIG_CLICK_METHOD_NONE
LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS
LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER
*/
static const enum libinput_config_click_method click_method = LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER; /* two-finger click is a right click */

/* You can choose between:
LIBINPUT_CONFIG_SEND_EVENTS_ENABLED
LIBINPUT_CONFIG_SEND_EVENTS_DISABLED
LIBINPUT_CONFIG_SEND_EVENTS_DISABLED_ON_EXTERNAL_MOUSE
*/
static const uint32_t send_events_mode = LIBINPUT_CONFIG_SEND_EVENTS_ENABLED;

/* You can choose between:
LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT
LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE
*/
static const enum libinput_config_accel_profile accel_profile = LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE;
/* The trackpad's speed is Xfce's for it (Acceleration 3.1, which
 * xfsettingsd makes libinput's 3.1 / 5 - 1), as in the dwm session; mice
 * keep libinput's own. dwl.c gives every pointer accel_speed, in
 * createpointer() where the device is `device`, so the name stands for a
 * call that tells a trackpad (it can tap) from the rest. */
static const double trackpad_speed = -0.38;
static const double mouse_speed = 0.0;
static double
pointerspeed(struct libinput_device *device)
{
	return libinput_device_config_tap_get_finger_count(device) ? trackpad_speed : mouse_speed;
}
#define accel_speed pointerspeed(device)

/* You can choose between:
LIBINPUT_CONFIG_TAP_MAP_LRM -- 1/2/3 finger tap maps to left/right/middle
LIBINPUT_CONFIG_TAP_MAP_LMR -- 1/2/3 finger tap maps to left/middle/right
*/
static const enum libinput_config_tap_button_map button_map = LIBINPUT_CONFIG_TAP_MAP_LRM;

/* Keybindings come in planes:
 *   Super + key               the system: windows, tags, layouts, menus
 *   Super + Shift + key       apps
 *   Super + Ctrl + key        panels and system menus
 *   Super + Ctrl + Alt + key  quick actions
 * Adding Alt gives a variant of the same binding. Super is the Command key. */
#define MODKEY WLR_MODIFIER_LOGO
#define SHIFT  WLR_MODIFIER_SHIFT
#define CTRL   WLR_MODIFIER_CTRL
#define ALT    WLR_MODIFIER_ALT

/* Workspaces are dwl's tags. Super + Shift + number moves a window
 * and follows it; with Alt it moves without following. Ctrl
 * adds dwm's own tag tricks: show a second tag alongside, or put a window on
 * two tags. */
#define TAGKEYS(KEY,TAG) \
	{ MODKEY,                KEY, viewtag,    {.ui = 1 << TAG} }, \
	{ MODKEY|SHIFT,          KEY, tagfollow,  {.ui = 1 << TAG} }, \
	{ MODKEY|SHIFT|ALT,      KEY, tag,        {.ui = 1 << TAG} }, \
	{ MODKEY|CTRL,           KEY, toggleview, {.ui = 1 << TAG} }, \
	{ MODKEY|CTRL|SHIFT,     KEY, toggletag,  {.ui = 1 << TAG} }

/* helper for spawning shell commands in the pre dwm-5.0 fashion */
#define SHCMD(cmd) { .v = (const char*[]){ "/bin/sh", "-c", cmd, NULL } }

/* Pop-out windows, as dwm's: Super + O takes the focused window out of the
 * layout, big and in the middle, on every tag and over the other windows (not
 * over a fullscreen one). Super + O again puts it back in line, on the tag in
 * view, or where it floated. */
typedef struct {
	Client *c;                     /* NULL: a free place */
	int floated;
	struct wlr_box was;
	struct wl_listener unmap;
} Popped;
static Popped popped[16];
#define POPSHARE 3 / 5   /* of the screen's width and height */

static Popped *
poppedof(Client *c)
{
	size_t i;

	for (i = 0; c && i < LENGTH(popped); i++)
		if (popped[i].c == c)
			return &popped[i];
	return NULL;
}

/* No longer popped out: only its tags change back; the caller arranges. */
static void
unpop(Client *c)
{
	Popped *p = poppedof(c);

	if (!p)
		return;
	wl_list_remove(&p->unmap.link);
	p->c = NULL;
	if (c->mon && (c->tags & TAGMASK) == TAGMASK)
		c->tags = c->mon->tagset[c->mon->seltags];
}

static void
poppedgone(struct wl_listener *l, void *data)
{
	Popped *p = wl_container_of(l, p, unmap);

	wl_list_remove(&p->unmap.link);
	p->c = NULL;
}

/* Before a frame is drawn: those another window has come over go up again. */
static void
raisepopped(void)
{
	struct wlr_scene_node *node;
	size_t i;

	for (i = 0; i < LENGTH(popped); i++) {
		if (!popped[i].c || popped[i].c->isfullscreen)
			continue;
		node = &popped[i].c->scene->node;
		wl_list_for_each_reverse(node, &popped[i].c->scene->node.parent->children, link) {
			if (node == &popped[i].c->scene->node)
				break;
			if (node->enabled && !poppedof(node->data)) {
				wlr_scene_node_raise_to_top(&popped[i].c->scene->node);
				break;
			}
		}
	}
}

/* view(), focusing the tag's own window before one popped out, which is on
 * every tag and so could be the one focused on each. */
static void
viewtag(const Arg *arg)
{
	Client *c;

	view(arg);
	if (!selmon || !poppedof(focustop(selmon)))
		return;
	wl_list_for_each(c, &fstack, flink)
		if (VISIBLEON(c, selmon) && !poppedof(c)) {
			focusclient(c, 1);
			return;
		}
}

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
	uint32_t tags, current;
	unsigned int i = 0;
	Arg next;

	if (!selmon)
		return;
	tags = selmon->tagset[selmon->seltags];
	current = tags & -tags;
	while (current > 1u << i)
		i++;
	i = (i + TAGCOUNT + arg->i) % TAGCOUNT;
	next.ui = 1u << i;
	viewtag(&next);
}

/* Scrolling left for another layout: its glide ends, and dwl's list of
 * windows takes the strip's order, so they tile as they stood. */
static void
leavescrolling(Monitor *m)
{
	Strip *s = stripof(filmof(m));
	Client *c;
	int i, k;

	filmleave(filmof(m));
	for (i = 0; i < s->ncol; i++)
		for (k = 0; k < s->col[i].n; k++) {
			c = s->col[i].win[k];
			wl_list_remove(&c->link);
			wl_list_insert(clients.prev, &c->link);
		}
}

/* Steps through the layouts above, wrapping around (Super + L). */
static void
cyclelayout(const Arg *arg)
{
	int n = (int)LENGTH(layouts), i;
	Arg next;

	if (!selmon)
		return;
	if (isscroll(selmon))
		leavescrolling(selmon);
	for (i = 0; i < n && &layouts[i] != selmon->lt[selmon->sellt]; i++);
	next.v = &layouts[(i + n + arg->i) % n];
	setlayout(&next);
}

/* The scrolling layout's keys (see "Scrolling" above). Outside it, Super +
 * the arrows walk the windows as before, with Shift they move the focused one
 * (see "Rearranging" below), and Super + minus / equal size the main area;
 * the others do nothing. */
static void movetiled(int dx, int dy);

/* The focused window's place on the strip, or, with a floating window
 * focused, the place of the tiled one focused last. */
static int
stripready(Strip **s, Client **c, int *col, int *row)
{
	Client *sel = focustop(selmon), *i;

	if (!isscroll(selmon) || !sel || sel->isfullscreen)
		return 0;
	*s = stripof(filmof(selmon));
	wl_list_for_each(i, &fstack, flink)
		if (laidout(selmon, i) && (*col = stripfind(*s, i, row)) >= 0) {
			*c = i;
			return 1;
		}
	return 0;
}

/* The window of a column focused last. */
static Client *
colfocus(Monitor *m, Column *col)
{
	Client *c;
	int k;

	wl_list_for_each(c, &fstack, flink)
		for (k = 0; k < col->n; k++)
			if (col->win[k] == c && laidout(m, c))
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

static void
stripgo(Client *c)
{
	focusclient(c, 1);
	stripchanged(selmon);
}

/* Super + Left / Right: the column beside. */
static void
scrollcolumn(const Arg *arg)
{
	Strip *s;
	Client *c;
	int i, r;

	if (!isscroll(selmon))
		focusstack(arg);
	else if (stripready(&s, &c, &i, &r) && (i = nextcol(selmon, s, i, arg->i)) >= 0)
		stripgo(colfocus(selmon, &s->col[i]));
}

/* Super + Up / Down: the window above or below in the column. */
static void
scrollrow(const Arg *arg)
{
	Strip *s;
	Client *c;
	int i, r, k;

	if (!isscroll(selmon)) {
		focusstack(arg);
		return;
	}
	if (!stripready(&s, &c, &i, &r))
		return;
	for (k = r + arg->i; k >= 0 && k < s->col[i].n; k += arg->i)
		if (laidout(selmon, s->col[i].win[k])) {
			stripgo(s->col[i].win[k]);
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

	if (stripready(&s, &c, &i, &r) &&
			(i = nextcol(selmon, s, arg->i < 0 ? -1 : s->ncol, arg->i < 0 ? 1 : -1)) >= 0)
		stripgo(colfocus(selmon, &s->col[i]));
}

/* Alt + Tab: the windows in the strip's order, then the floating ones. */
static void
scrollstack(const Arg *arg)
{
	Client *c, *sel = focustop(selmon), *all[256];
	Strip *s;
	int i, k, n = 0, at = 0;

	if (!isscroll(selmon)) {
		focusstack(arg);
		return;
	}
	if (!sel || sel->isfullscreen)
		return;
	s = stripof(filmof(selmon));
	for (i = 0; i < s->ncol; i++)
		for (k = 0; k < s->col[i].n && n < (int)LENGTH(all); k++)
			if (laidout(selmon, s->col[i].win[k]))
				all[n++] = s->col[i].win[k];
	wl_list_for_each(c, &clients, link)
		if (VISIBLEON(c, selmon) && !laidout(selmon, c) && n < (int)LENGTH(all))
			all[n++] = c;
	for (i = 0; i < n; i++)
		if (all[i] == sel)
			at = i;
	if (n)
		stripgo(all[(at + n + arg->i) % n]);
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
	if (!stripready(&s, &c, &i, &r) || (j = nextcol(selmon, s, i, arg->i)) < 0)
		return;
	t = s->col[i];
	if (j > i)
		memmove(&s->col[i], &s->col[i + 1], (j - i) * sizeof(t));
	else
		memmove(&s->col[j + 1], &s->col[j], (i - j) * sizeof(t));
	s->col[j] = t;
	stripchanged(selmon);
}

/* Super + Shift + Up / Down: the window changes places with the one above
 * or below it, here in its column. */
static void
scrollmoverow(const Arg *arg)
{
	Strip *s;
	Client *c;
	int i, r, k;

	if (!isscroll(selmon)) {
		movetiled(0, arg->i);
		return;
	}
	if (!stripready(&s, &c, &i, &r))
		return;
	for (k = r + arg->i; k >= 0 && k < s->col[i].n; k += arg->i)
		if (laidout(selmon, s->col[i].win[k])) {
			s->col[i].win[r] = s->col[i].win[k];
			s->col[i].win[k] = c;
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

	if (!stripready(&s, &c, &i, &r))
		return;
	if (coltiled(selmon, &s->col[i]) > 1) {
		if (s->ncol == MAXCOLS)
			return;
		w = s->col[i].w;
		stripremove(s, i, r);
		stripinsert(s, arg->i < 0 ? i : i + 1, c, w);
	} else {
		if ((j = nextcol(selmon, s, i, arg->i)) < 0 || s->col[j].n == MAXROWS)
			return;
		s->col[j].win[s->col[j].n++] = c;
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

	return stripready(&s, &c, &i, &r) ? &s->col[i] : NULL;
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

/* Super + Shift + wheel, Super + a sideways scroll: a column for each notch
 * of the wheel, or as far on a trackpad, at most one each wheelms. */
static double wheeled;   /* what the axis event being dealt with scrolled */

static void
scrollwheel(const Arg *arg)
{
	static const long wheelms = 150;
	static const double notch = 15;
	static long last, seen;
	static double sum;
	long now = msnow();

	if (!isscroll(selmon) || wheeled == 0)
		return;
	if (now - seen > 300 || (wheeled > 0) != (sum > 0))
		sum = 0;
	seen = now;
	sum += wheeled;
	if (fabs(sum) < notch || now - last < wheelms)
		return;
	sum = 0;
	last = now;
	scrollcolumn(arg);
}

/* A drag on c's column sets its width, from its left edge or its right:
 * Super + right drag on a window, or a drag in the gap right of one. */
static void
dragcolumn(Client *c, int left)
{
	struct wlr_box a = gaparea(c->mon);
	int i = stripfind(stripof(filmof(c->mon)), c, NULL);

	if (i < 0)
		return;
	coldrag.c = c;
	coldrag.x0 = cursor->x;
	coldrag.w0 = colwidth(c->mon, &stripof(filmof(c->mon))->col[i], a.width, gaps ? gappx : 0);
	coldrag.left = left;
}

static void
dragcolumnto(double x)
{
	Monitor *m = coldrag.c->mon;
	struct wlr_box a = gaparea(m);
	Strip *s = stripof(filmof(m));
	int i = stripfind(s, coldrag.c, NULL), g = gaps ? gappx : 0, old;
	double w = coldrag.w0 + (coldrag.left ? coldrag.x0 - x : x - coldrag.x0);

	if (i < 0)
		return;
	old = colwidth(m, &s->col[i], a.width, g);
	s->col[i].w = MAX(0.1f, MIN(1.0f, (float)(w + g) / (a.width + g)));
	s->col[i].wasw = 0;
	if (coldrag.left)   /* the right edge stays put */
		s->off += colwidth(m, &s->col[i], a.width, g) - old;
	arrange(m);
}

/* Super + right drag: a column's width here, dwl's resize elsewhere. */
static void
resizedrag(const Arg *arg)
{
	Client *c = NULL;

	if (carried.c)
		return;
	xytonode(cursor->x, cursor->y, NULL, &c, NULL, NULL, NULL);
	if (c && c->mon == selmon && isscroll(c->mon) && laidout(c->mon, c))
		dragcolumn(c, cursor->x < c->geom.x + c->geom.width / 2);
	else
		moveresize(arg);
}

/* Rearranging: tiled windows take another place in the layout, by the keys or
 * the pointer; dwm's "Rearranging" (wm/dwm/config.h), which says what goes
 * where. Super + Shift + an arrow trades places with the window on that side;
 * Super + left drag marks the place the window would take and puts it there
 * when it's let go. The drag hangs on our pointer listeners (below), and the
 * strip going on at the screen's edges on a timer; dwl has no zones. */
static const int edgescroll = 24;   /* px at the screen's sides where the strip goes on */
static const int edgems = 400;      /* how long a window is held there for each column */

enum { DropNone, DropSwap, DropBefore, DropLeft, DropRight, DropAbove, DropBelow, DropMon };
typedef struct {
	int how;
	Monitor *m;
	Client *c;             /* the window it goes by */
	struct wlr_box box;    /* the place, for the mark */
} Drop;

/* Where the layout has c, on the strip or not. */
static struct wlr_box
tiledbox(Client *c)
{
	Place *p;

	if (isscroll(c->mon)) {
		p = placeof(c);
		if (p->on)
			return (struct wlr_box){ .x = p->x, .y = p->y, .width = p->w, .height = p->h };
	}
	return c->geom;
}

/* Two windows trade their turns in the tiling order. */
static void
swaptiled(Client *a, Client *b)
{
	struct wl_list *before = a->link.prev;

	wl_list_remove(&a->link);
	if (before == &b->link) {
		wl_list_insert(b->link.prev, &a->link);
		return;
	}
	wl_list_insert(&b->link, &a->link);
	wl_list_remove(&b->link);
	wl_list_insert(before, &b->link);
}

/* Whether b lies on that side of a, and is a better pick than best[] (how far,
 * how much of the side it shares, how far along it), which it then becomes.
 * A few px of difference are the layouts' rounding. */
static int
beside(struct wlr_box a, struct wlr_box b, int dx, int dy, int best[3])
{
	const int near = 4;
	int gap, over, along;

	if (dx) {
		gap = dx > 0 ? b.x - (a.x + a.width) : a.x - (b.x + b.width);
		over = MIN(a.y + a.height, b.y + b.height) - MAX(a.y, b.y);
		along = b.y;
	} else {
		gap = dy > 0 ? b.y - (a.y + a.height) : a.y - (b.y + b.height);
		over = MIN(a.x + a.width, b.x + b.width) - MAX(a.x, b.x);
		along = b.x;
	}
	if (gap < -near || over <= near)
		return 0;
	if (best[1] && (gap > best[0] + near || (gap >= best[0] - near
			&& (over < best[1] - near || (over <= best[1] + near && along >= best[2])))))
		return 0;
	best[0] = gap;
	best[1] = over;
	best[2] = along;
	return 1;
}

/* Super + Shift + the arrows, outside scrolling. */
static void
movetiled(int dx, int dy)
{
	Client *c = focustop(selmon), *t, *to = NULL;
	int best[3] = { 0 };

	if (!c || !laidout(selmon, c) || !selmon->lt[selmon->sellt]->arrange)
		return;
	wl_list_for_each(t, &clients, link)
		if (t != c && laidout(selmon, t) && beside(c->geom, t->geom, dx, dy, best))
			to = t;
	if (!to)
		return;
	swaptiled(c, to);
	arrange(selmon);
}

/* How far (x, y) is from b, squared; 0 inside it. */
static double
boxdist(double x, double y, struct wlr_box b)
{
	double dx = MAX(0, MAX(b.x - x, x - (b.x + b.width)));
	double dy = MAX(0, MAX(b.y - y, y - (b.y + b.height)));

	return dx * dx + dy * dy;
}

/* The scrolling layout's part of dropat(): where by d->c, the window the
 * pointer is on or nearest to. */
static void
dropstrip(Client *c, double x, double y, Drop *d)
{
	Monitor *m = d->m;
	Strip *s = stripof(filmof(m));
	struct wlr_box a = gaparea(m), b = tiledbox(d->c);
	int i, j, r = 0, k = 0, alone, side;

	side = x < b.x + b.width / 4 ? DropLeft : x >= b.x + b.width - b.width / 4 ? DropRight : 0;
	i = stripfind(s, c, &r);   /* -1 when it comes from another monitor */
	if ((j = stripfind(s, d->c, &k)) < 0)
		return;
	alone = i >= 0 && coltiled(m, &s->col[i]) < 2;
	if (d->c == c && (alone || !side))
		return;
	if (!side && i != j && s->col[j].n == MAXROWS)
		side = x < b.x + b.width / 2 ? DropLeft : DropRight;
	if (side) {   /* where it stands already? */
		if (alone && j == nextcol(m, s, i, side == DropLeft ? +1 : -1))
			return;
		d->how = side;
		d->box = (struct wlr_box){ .x = side == DropLeft ? b.x : b.x + b.width - b.width / 4,
			.y = a.y, .width = b.width / 4, .height = a.height };
	} else {
		side = y < b.y + b.height / 2 ? DropAbove : DropBelow;
		if (i == j && k == r + (side == DropAbove ? 1 : -1))
			return;
		d->how = side;
		d->box = b;
		d->box.height /= 2;
		if (side == DropBelow)
			d->box.y += b.height - d->box.height;
	}
}

/* Where c would go, let go at (x, y). */
static void
dropat(Client *c, double x, double y, Drop *d)
{
	Monitor *m = xytomon(x, y);
	struct wlr_box a, b, part;
	double best = INFINITY, k;
	Client *t;

	if (!m)
		m = c->mon;
	*d = (Drop){ .m = m, .box = tiledbox(c) };
	a = gaparea(m);
	if (!m->lt[m->sellt]->arrange) {   /* another monitor, floating: in its middle */
		d->how = DropMon;
		d->box.width = MIN(d->box.width, a.width);
		d->box.height = MIN(d->box.height, a.height);
		d->box.x = a.x + (a.width - d->box.width) / 2;
		d->box.y = a.y + (a.height - d->box.height) / 2;
		return;
	}
	if (m == c->mon && wlr_box_intersection(&part, &d->box, &m->w)) {   /* first: in monocle they all lie here */
		d->c = c;
		best = boxdist(x, y, d->box);
	}
	wl_list_for_each(t, &clients, link) {
		if (t == c || !laidout(m, t))
			continue;
		b = tiledbox(t);
		if (wlr_box_intersection(&part, &b, &m->w) && (k = boxdist(x, y, b)) < best) {
			best = k;
			d->c = t;
		}
	}
	if (!d->c) {   /* another monitor with nothing on it: all of it */
		d->how = m == c->mon ? DropNone : DropMon;
		d->box = a;
	} else if (isscroll(m)) {
		dropstrip(c, x, y, d);
	} else if (d->c != c) {
		d->how = m == c->mon ? DropSwap : DropBefore;
		d->box = tiledbox(d->c);
	}
}

/* c to its place by t on the strip, t staying where it is in view. */
static void
stripput(Monitor *m, Client *c, Client *t, int how)
{
	Strip *s = stripof(filmof(m));
	struct wlr_box a = gaparea(m);
	Column was, *col;
	Place *p = placeof(c);
	int g = gaps ? gappx : 0, i, j, r, k = 0, rx = placeof(t)->rx;

	if ((i = stripfind(s, c, &r)) < 0 || stripfind(s, t, NULL) < 0)
		return;
	was = s->col[i];
	if (how == DropLeft && t != c)
		rx -= colwidth(m, &was, a.width, g) + g;
	stripremove(s, i, r);
	j = t == c ? i : stripfind(s, t, &k);   /* t is c only in a shared column, which stays */
	col = &s->col[j];
	if (how == DropLeft || how == DropRight) {
		if (how == DropRight && t != c)
			rx += colwidth(m, col, a.width, g) + g;
		j += how == DropRight;
		if (stripinsert(s, j, c, was.n > 1 && was.wasw > 0 ? was.wasw : was.w) && was.n == 1)
			s->col[j].wasw = was.wasw;
	} else {
		k += how == DropBelow;
		memmove(&col->win[k + 1], &col->win[k], (col->n - k) * sizeof(col->win[0]));
		col->win[k] = c;
		col->n++;
	}
	p->rx = rx;   /* what scrolling() holds the view by */
	p->whole = 0;
}

static void
dropin(Client *c, Drop *d)
{
	Monitor *m = d->m;

	if (d->how == DropNone)
		return;
	if (m != c->mon) {
		selmon = m;
		setmon(c, m, 0);
	}
	switch (d->how) {
	case DropSwap:
		swaptiled(c, d->c);
		break;
	case DropBefore:
		wl_list_remove(&c->link);
		wl_list_insert(d->c->link.prev, &c->link);
		break;
	case DropMon:
		if (!m->lt[m->sellt]->arrange)
			resize(c, d->box, 0);
		break;
	default:
		stripput(m, c, d->c, d->how);
		break;
	}
	focusclient(c, 1);
	if (isscroll(m))
		stripchanged(m);
	else
		arrange(m);
}

/* The mark over the place, see-through in the accent, above the floating
 * windows too; NULL takes it away. */
static void
drophint(Drop *d)
{
	const int line = 2;
	float fill[4], rim[4];
	int i, w, h;

	if (!d) {
		if (carried.fill)
			wlr_scene_node_destroy(&carried.fill->node);
		if (carried.rim)
			wlr_scene_node_destroy(&carried.rim->node);
		carried.fill = carried.rim = NULL;
		return;
	}
	w = MAX(2 * line + 1, d->box.width);
	h = MAX(2 * line + 1, d->box.height);
	if (!carried.fill) {
		for (i = 0; i < 4; i++) {   /* premultiplied */
			fill[i] = (i < 3 ? focuscolor[i] : 1) * 0.22f;
			rim[i] = (i < 3 ? focuscolor[i] : 1) * 0.9f;
		}
		carried.fill = wlr_scene_rect_create(layers[LyrFloat], w, h, fill);
		carried.rim = wlr_scene_rect_create(layers[LyrFloat], w, h, rim);
	}
	if (!carried.fill || !carried.rim)
		return;
	wlr_scene_rect_set_size(carried.fill, w, h);
	wlr_scene_rect_set_corner_radius(carried.fill, corner_radius);
	wlr_scene_rect_set_size(carried.rim, w, h);
	wlr_scene_rect_set_corner_radius(carried.rim, corner_radius);
	wlr_scene_rect_set_clipped_region(carried.rim, (struct clipped_region){
			.area = { line, line, w - 2 * line, h - 2 * line },
			.corners = corner_radii_all(MAX(0, corner_radius - line)) });
	wlr_scene_node_set_position(&carried.fill->node, d->box.x, d->box.y);
	wlr_scene_node_set_position(&carried.rim->node, d->box.x, d->box.y);
	wlr_scene_node_raise_to_top(&carried.fill->node);
	wlr_scene_node_raise_to_top(&carried.rim->node);
}

/* The strip goes on by what shows the next column that way whole; 0 at its
 * end. */
static int
stripstep(Monitor *m, int dir)
{
	struct wlr_box a = gaparea(m);
	Place *p;
	int past, by = 0;

	wl_list_for_each(p, &places, link) {
		if (!p->on || p->c->mon != m)
			continue;
		past = dir < 0 ? -p->rx : p->rx + p->w - a.width;
		if (past > 0 && (!by || past < by))
			by = past;
	}
	if (!by)
		return 0;
	stripof(filmof(m))->off += dir * by;
	arrange(m);
	return 1;
}

/* The drag ends, c put where it was let go or left where it was. */
static void
carryend(int put)
{
	Client *c = carried.c;
	int moved = carried.moved;
	Drop d = { 0 };

	if (!c)
		return;
	if (put && moved)
		dropat(c, cursor->x, cursor->y, &d);
	drophint(NULL);
	wl_event_source_timer_update(carried.timer, 0);
	wl_list_remove(&carried.unmap.link);
	carried.c = NULL;
	carried.side = carried.moved = 0;
	if (!moved)
		return;
	/* the pointer's window sets its own cursor again */
	wlr_seat_pointer_clear_focus(seat);
	dropin(c, &d);
	if (d.how == DropNone && c->mon && isscroll(c->mon))   /* the view back to it */
		stripchanged(c->mon);
	motionnotify(0, NULL, 0, 0, 0, 0);
}

static void
carriedgone(struct wl_listener *l, void *data)
{
	carried.moved = 0;   /* nothing to put anywhere */
	carryend(0);
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
}

/* Still where a drag can take it: not closed, sent away, floated or made
 * fullscreen by a key meanwhile. */
static int
cancarry(Client *c)
{
	return c->mon && laidout(c->mon, c) && c->mon->lt[c->mon->sellt]->arrange;
}

/* The pointer has moved, or the strip under it. */
static void
carryto(void)
{
	Drop d;
	int side;

	if (locked || !cancarry(carried.c)) {
		carryend(0);
		return;
	}
	if (!carried.moved && fabs(cursor->x - carried.x0) < 3 && fabs(cursor->y - carried.y0) < 3)
		return;
	carried.moved = 1;
	dropat(carried.c, cursor->x, cursor->y, &d);
	drophint(&d);
	side = !isscroll(d.m) ? 0 : cursor->x < d.m->m.x + edgescroll ? -1
		: cursor->x >= d.m->m.x + d.m->m.width - edgescroll ? +1 : 0;
	if (side != carried.side)
		wl_event_source_timer_update(carried.timer, side ? edgems : 0);
	carried.side = side;
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "all-scroll");
}

static int
carryon(void *data)
{
	Monitor *m = xytomon(cursor->x, cursor->y);

	if (!carried.c || !carried.side || !m || !isscroll(m))
		return 0;
	if (stripstep(m, carried.side))
		wl_event_source_timer_update(carried.timer, edgems);
	carryto();
	return 0;
}

/* Super + left drag: a tiled window to another place, a floating one moves
 * as it did. */
static void
movedrag(const Arg *arg)
{
	Client *c = NULL;

	if (carried.c || coldrag.c)
		return;
	xytonode(cursor->x, cursor->y, NULL, &c, NULL, NULL, NULL);
	if (!c || !c->mon || !cancarry(c)) {
		moveresize(arg);
		return;
	}
	if (!carried.timer && !(carried.timer = wl_event_loop_add_timer(event_loop, carryon, NULL)))
		return;
	carried.c = c;
	carried.x0 = cursor->x;
	carried.y0 = cursor->y;
	carried.moved = carried.side = 0;
	LISTEN(&client_surface(c)->events.unmap, &carried.unmap, carriedgone);
}

/* The window whose column the pointer is just right of, in the gap (or on
 * the borders beside it), nothing lying over it there. */
static Client *
gapat(double x, double y)
{
	struct wlr_surface *surface = NULL;
	Monitor *m = xytomon(x, y);
	Place *p;

	if (locked || !isscroll(m) || filmof(m)->t0)
		return NULL;
	xytonode(x, y, &surface, NULL, NULL, NULL, NULL);
	if (surface || seat->drag)
		return NULL;
	wl_list_for_each(p, &places, link)
		if (p->on && p->c->mon == m && y >= p->y && y < p->y + p->h
				&& x >= p->x + p->w - (int)p->c->bw
				&& x < p->x + p->w + (gaps ? gappx : 0) + (int)p->c->bw)
			return p->c;
	return NULL;
}

/* Focus has gone elsewhere: by the pointer, where it is; otherwise the
 * column it's in comes into view. */
static void
focuschanged(struct wl_listener *l, void *data)
{
	if (!isscroll(selmon))
		return;
	if (bypointer)
		filmof(selmon)->shown = focustop(selmon);
	else
		lookagain(0);
}

static void
pointerbefore(struct wl_listener *l, void *data)
{
	bypointer = 1;
}

static void
axisbefore(struct wl_listener *l, void *data)
{
	wheeled = ((struct wlr_pointer_axis_event *)data)->delta;
}

static void
motionafter(struct wl_listener *l, void *data)
{
	bypointer = 0;
	if (carried.c) {
		carryto();
		return;
	}
	if (coldrag.c)
		dragcolumnto(cursor->x);
	if (coldrag.c || (cursor_mode == CurNormal && gapat(cursor->x, cursor->y)))
		wlr_cursor_set_xcursor(cursor, cursor_mgr, "ew-resize");
}

/* Tells the windows a drag is resizing that it is, and that it's over: a
 * terminal (foot) then waits to wrap its text again and to tell the shell its
 * size, which would draw its prompt anew at every step, leaving bits of the
 * last ones behind. A column's width is all its windows'; dwl doesn't tell
 * for its own resizing either. */
static void
tellresizing(void)
{
	static int told;
	Client *c, *col = coldrag.c, *one = cursor_mode == CurResize ? grabc : NULL;
	Strip *s = col ? stripof(filmof(col->mon)) : NULL;
	int i = s ? stripfind(s, col, NULL) : -1, on;

	if (!told && !col && !one)
		return;
	wl_list_for_each(c, &clients, link) {
		if (client_is_x11(c) || !client_surface(c)->mapped)
			continue;
		on = c == one || (i >= 0 && c->mon == col->mon && stripfind(s, c, NULL) == i);
		if (c->surface.xdg->toplevel->scheduled.resizing != on)
			wlr_xdg_toplevel_set_resizing(c->surface.xdg->toplevel, on);
	}
	told = col || one;
}

static void
pressorrelease(struct wl_listener *l, void *data)
{
	struct wlr_pointer_button_event *e = data;
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	Client *c = NULL, *gap;
	Monitor *m;

	bypointer = 0;
	if (carried.c) {
		if (locked || (e->button == BTN_LEFT && e->state == WL_POINTER_BUTTON_STATE_RELEASED))
			carryend(!locked && cancarry(carried.c));
		return;
	}
	if (locked || !isscroll(selmon)) {
		coldrag.c = clicked = NULL;
		return;
	}
	if (e->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		if (coldrag.c || (keyboard && (wlr_keyboard_get_modifiers(keyboard) & WLR_MODIFIER_LOGO)))
			return;
		if (e->button == BTN_LEFT && (gap = gapat(cursor->x, cursor->y))) {
			dragcolumn(gap, 0);
			return;
		}
		xytonode(cursor->x, cursor->y, NULL, &c, NULL, NULL, NULL);
		clicked = e->button == BTN_LEFT || e->button == BTN_RIGHT || e->button == BTN_MIDDLE ? c : NULL;
	} else if ((c = coldrag.c)) {
		m = c->mon;
		coldrag.c = NULL;
		focusclient(c, 1);
		stripchanged(m);
	} else if (clicked) {
		if (clicked == focustop(selmon) && laidout(selmon, clicked) && !seat->drag)
			stripchanged(selmon);
		clicked = NULL;
	}
}

static void
buttonafter(struct wl_listener *l, void *data)
{
	pressorrelease(l, data);
	tellresizing();
}

static struct wl_listener focuslistener = { .notify = focuschanged };
static struct wl_listener seatlistener;
static struct wl_listener pointerlisteners[] = {
	{ .notify = pointerbefore }, { .notify = pointerbefore }, { .notify = pointerbefore }, { .notify = axisbefore },
	{ .notify = motionafter },   { .notify = motionafter },   { .notify = buttonafter },
};

/* wlroots wants nothing listening to a seat that goes. */
static void
seatgone(struct wl_listener *l, void *data)
{
	wl_list_remove(&focuslistener.link);
	wl_list_remove(&seatlistener.link);
}

/* Listens to the pointer before dwl (at the head of its signals) and after
 * it (at their tail), and to the keyboard's focus. */
static void
setupfilms(void)
{
	struct wl_signal *before[] = { &cursor->events.motion, &cursor->events.motion_absolute,
		&cursor->events.button, &cursor->events.axis };
	struct wl_signal *after[] = { &cursor->events.motion, &cursor->events.motion_absolute,
		&cursor->events.button };
	size_t i, n = 0;

	for (i = 0; i < LENGTH(before); i++)
		wl_list_insert(&before[i]->listener_list, &pointerlisteners[n++].link);
	for (i = 0; i < LENGTH(after); i++)
		wl_signal_add(after[i], &pointerlisteners[n++]);
	wl_signal_add(&seat->keyboard_state.events.focus_change, &focuslistener);
	LISTEN(&seat->events.destroy, &seatlistener, seatgone);
}

/* Requests from the bar (bar/sxn-bar) and the dock (dock/sxn-dock), what
 * dwm takes as client messages to the root: a line each, "view <tag>" (from
 * 0), "layout <+1|-1>", "cycle <window>...", "close <window>", "send
 * <window> <tag>", "swap <window> <window>" (windows by their
 * ext-foreign-toplevel identifier), "reorder <tag> <tag>" (the workspace at
 * the first to the second's place), "windows" (Mission Control's snapshot), "captured" (it has begun
 * capturing windows), "carry <tag>" (the focused window there, and the view
 * with it: the trackpad's four-finger swipe), "console" (Super + `'s, for
 * the three-finger swipe up) or "key <modifiers> <key>" (what that shortcut
 * does, for the list of them, sxn-keys search: X's modifier mask, which is
 * wlroots' too, and the keysym's name), written to the FIFO "request" in
 * the runtime folder,
 * $XDG_RUNTIME_DIR/sxn-<WAYLAND_DISPLAY>/ (lib/run.c). A FIFO rather than
 * a file so that two clicks close together are both read. The folder's name
 * is known only once run() has named the socket, after setup(), so this is
 * an idle callback setuptheme() adds: it runs as the loop starts. */
static char requestbuf[4096];   /* a cycle names up to 64 windows */
static size_t requestlen;

/* The window the dock names by its ext-foreign-toplevel identifier, which
 * dwl gives every window it shows (the dock's list comes from there). */
static Client *
clientbyid(const char *id)
{
	Client *c;

	wl_list_for_each(c, &clients, link)
		if (c->foreign_toplevel_handle && c->foreign_toplevel_handle->identifier
				&& !strcmp(c->foreign_toplevel_handle->identifier, id))
			return c;
	return NULL;
}

/* A click on an app in the dock, its windows named in the dock's order: the
 * ones in view first, then the rest, and the one after the focused window,
 * else the first; brought into view and focused, as dwm takes
 * _NET_ACTIVE_WINDOW from a taskbar. */
static void
cycle(char *ids)
{
	Client *list[64], *order[64] = { 0 }, *sel = focustop(selmon), *pick;
	char *id, *save;
	int n = 0, k = 0, i;
	Arg a;

	for (id = strtok_r(ids, " ", &save); id && n < 64; id = strtok_r(NULL, " ", &save))
		if ((list[n] = clientbyid(id)))
			n++;
	if (!n)
		return;
	for (i = 0; i < n; i++)
		if (VISIBLEON(list[i], list[i]->mon))
			order[k++] = list[i];
	for (i = 0; i < n; i++)
		if (!VISIBLEON(list[i], list[i]->mon))
			order[k++] = list[i];
	pick = order[0];
	for (i = 0; i < k; i++)
		if (order[i] == sel)
			pick = order[(i + 1) % k];
	if (!pick->mon)
		return;
	if (!VISIBLEON(pick, pick->mon)) {
		selmon = pick->mon;
		a.ui = pick->tags;
		view(&a);
	}
	focusclient(pick, 1);
}

/* Mission Control's view of the windows (mission/sxn-mission), written
 * to the runtime folder's "windows" when it asks: a first line with the
 * tags in view, then the selected monitor's box, then a line a window,
 * bottom to top (the least recently focused first), as
 *   identifier TAB tags TAB x y w h TAB border TAB floating fullscreen tiled
 *   TAB title
 * tiled being the monitor whose layout places it, from 1, or 0 when none
 * does (two of the same monitor's can trade places), and boxes in layout coordinates, the border included, a scrolling column's
 * past the screen's edges too. Replaced whole. */
static void
writewindows(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
	char path[PATH_MAX], tmp[PATH_MAX + 8], *t;
	struct wlr_box b;
	Client *c;
	Monitor *m;
	int tiled;
	FILE *f;

	if (!run || !display || strchr(display, '/') || !selmon)
		return;
	snprintf(path, sizeof(path), "%s/sxn-%s/windows", run, display);
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fprintf(f, "view %u\nmonitor %d %d %d %d\n", selmon->tagset[selmon->seltags],
		selmon->m.x, selmon->m.y, selmon->m.width, selmon->m.height);
	wl_list_for_each_reverse(c, &fstack, flink) {
		if (!c->foreign_toplevel_handle || !c->foreign_toplevel_handle->identifier || !c->mon)
			continue;
		b = stripbox(c);
		tiled = 0;
		if (!c->isfloating && !c->isfullscreen && c->mon->lt[c->mon->sellt]->arrange)
			wl_list_for_each(m, &mons, link) {
				tiled++;
				if (m == c->mon)
					break;
			}
		fprintf(f, "%s\t%u\t%d %d %d %d\t%u\t%d %d %d\t", c->foreign_toplevel_handle->identifier, c->tags,
			b.x, b.y, b.width, b.height, c->bw, c->isfloating, c->isfullscreen, tiled);
		for (t = c->foreign_toplevel_handle->title; t && *t; t++)
			fputc(*t == '\t' || *t == '\n' ? ' ' : *t, f);
		fputc('\n', f);
	}
	if (fclose(f) == 0)
		rename(tmp, path);
}

/* A window to another workspace, as tag() does for the focused one. */
static void
sendto(Client *c, unsigned int tag)
{
	if (tag >= TAGCOUNT)
		return;
	c->tags = 1u << tag;
	focusclient(focustop(selmon), 1);
	arrange(c->mon);
	printstatus();
}

/* Two windows trade places, on the strip too: one dropped on the other in
 * Mission Control, as dwm's _SXN_SWAP. */
static void
trade(Client *a, Client *b)
{
	Strip *s;
	Place *p, *q;
	struct wlr_box ga, gb, box;
	int i, j, k, l;

	if (a == b || !a->mon || a->mon != b->mon)
		return;
	swaptiled(a, b);
	s = VISIBLEON(a, a->mon) ? stripof(filmof(a->mon))
		: &filmof(a->mon)->strip[a->tags & TAGMASK ? __builtin_ctz(a->tags & TAGMASK) : 0];
	if ((i = stripfind(s, a, &k)) >= 0 && (j = stripfind(s, b, &l)) >= 0) {
		s->col[i].win[k] = b;
		s->col[j].win[l] = a;
	}
	/* out of view they trade boxes at once: arrange() lays out only what's
	 * in view, and Mission Control shows the others too */
	if (!VISIBLEON(a, a->mon) && !VISIBLEON(b, b->mon)) {
		p = placeof(a);
		q = placeof(b);
		ga = stripbox(a);
		gb = stripbox(b);
		box = a->geom;
		resize(a, b->geom, 0);
		resize(b, box, 0);
		p->x = gb.x, p->y = gb.y, p->w = gb.width, p->h = gb.height;
		q->x = ga.x, q->y = ga.y, q->w = ga.width, q->h = ga.height;
		i = p->rx, p->rx = q->rx, q->rx = i;
		i = p->whole, p->whole = q->whole, q->whole = i;
		p->geom = a->geom;
		q->geom = b->geom;
	}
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

static uint32_t
movedtags(uint32_t ts, int from, int to)
{
	uint32_t out = ts & ~TAGMASK;   /* the console */
	int t;

	for (t = 0; t < TAGCOUNT; t++)
		if (ts & 1u << t)
			out |= 1u << movedtag(t, from, to);
	return out;
}

/* A workspace to another place among them, those between moving up, as dwm's:
 * its windows and strips go with it, and the view, so nothing on the screen
 * changes. */
static void
moveworkspace(int from, int to)
{
	static Strip old[TAGCOUNT];
	Client *c;
	Monitor *m;
	Film *f;
	int t;

	if (from < 0 || to < 0 || from >= TAGCOUNT || to >= TAGCOUNT || from == to)
		return;
	wl_list_for_each(c, &clients, link)
		c->tags = movedtags(c->tags, from, to);
	wl_list_for_each(m, &mons, link) {
		m->tagset[0] = movedtags(m->tagset[0], from, to);
		m->tagset[1] = movedtags(m->tagset[1], from, to);
	}
	wl_list_for_each(f, &films, link) {
		memcpy(old, f->strip, sizeof(old));
		for (t = 0; t < TAGCOUNT; t++)
			f->strip[movedtag(t, from, to)] = old[t];
		f->view = movedtags(f->view, from, to);
	}
	printstatus();
}

static void toggleconsole(const Arg *arg);

static int picked;   /* running a shortcut picked from the list: no key is down */

static void
request(const char *line)
{
	unsigned int tag, mods;
	int dir, from, to;
	char ids[sizeof(requestbuf)], other[64];
	const Key *k;
	Client *c, *with;
	Monitor *m;
	Arg a;

	if (sscanf(line, "view %u", &tag) == 1 && tag < TAGCOUNT) {
		a.ui = 1u << tag;
		viewtag(&a);
	} else if (sscanf(line, "layout %d", &dir) == 1) {
		a.i = dir < 0 ? -1 : +1;
		cyclelayout(&a);
	} else if (!strncmp(line, "cycle ", 6)) {
		snprintf(ids, sizeof(ids), "%s", line + 6);
		cycle(ids);
	} else if (sscanf(line, "carry %u", &tag) == 1 && tag < TAGCOUNT) {
		if ((c = focustop(selmon)))
			sendto(c, tag);
		a.ui = 1u << tag;
		view(&a);
	} else if (!strcmp(line, "console")) {
		toggleconsole(&a);
	} else if (sscanf(line, "key %u %63s", &mods, other) == 2) {
		if ((k = keybinding(mods, xkb_keysym_from_name(other, XKB_KEYSYM_NO_FLAGS)))) {
			picked = 1;
			k->func(&k->arg);
			picked = 0;
		}
	} else if (!strcmp(line, "windows")) {
		writewindows();
	} else if (!strcmp(line, "captured")) {
		/* Mission Control has captures on windows now: dwl lets a hidden
		 * window draw for one, but only decides so when it arranges */
		wl_list_for_each(m, &mons, link)
			arrange(m);
	} else if (sscanf(line, "send %63s %u", ids, &tag) == 2 && (c = clientbyid(ids))) {
		sendto(c, tag);
	} else if (sscanf(line, "swap %63s %63s", ids, other) == 2 && (c = clientbyid(ids)) &&
	           (with = clientbyid(other))) {
		trade(c, with);
	} else if (sscanf(line, "reorder %d %d", &from, &to) == 2) {
		moveworkspace(from, to);
	} else if (!strncmp(line, "close ", 6) && (c = clientbyid(line + 6))) {
		/* client.h's client_send_close, which comes after this file */
#ifdef XWAYLAND
		if (c->type != XDGShell)
			wlr_xwayland_surface_close(c->surface.xwayland);
		else
#endif
			wlr_xdg_toplevel_send_close(c->surface.xdg->toplevel);
	}
}

static int
requestread(int fd, uint32_t mask, void *data)
{
	ssize_t n;
	char *nl;

	while ((n = read(fd, requestbuf + requestlen, sizeof(requestbuf) - 1 - requestlen)) > 0) {
		requestlen += n;
		requestbuf[requestlen] = '\0';
		while ((nl = strchr(requestbuf, '\n'))) {
			*nl = '\0';
			request(requestbuf);
			requestlen -= nl + 1 - requestbuf;
			memmove(requestbuf, nl + 1, requestlen + 1);
		}
		if (requestlen == sizeof(requestbuf) - 1)
			requestlen = 0; /* too long to be a request */
	}
	return 0;
}

/* Trackpad gestures passed on to the window under the pointer
 * (pointer-gestures-v1), which upstream dwl leaves out: pinch to zoom in
 * Firefox, Chromium and GTK, and swipes for apps that use them. dwl acts on
 * none itself; the session's own swipes are libinput-gestures', which reads
 * the trackpad beside it (session/gestures-dwl.conf). Set up here, from
 * config.h, so dwl.c needs no lines for it. */
static struct wlr_pointer_gestures_v1 *gestures;

static void
swipebegin(struct wl_listener *l, void *data)
{
	struct wlr_pointer_swipe_begin_event *e = data;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);
	wlr_pointer_gestures_v1_send_swipe_begin(gestures, seat, e->time_msec, e->fingers);
}

static void
swipeupdate(struct wl_listener *l, void *data)
{
	struct wlr_pointer_swipe_update_event *e = data;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);
	wlr_pointer_gestures_v1_send_swipe_update(gestures, seat, e->time_msec, e->dx, e->dy);
}

static void
swipeend(struct wl_listener *l, void *data)
{
	struct wlr_pointer_swipe_end_event *e = data;

	wlr_pointer_gestures_v1_send_swipe_end(gestures, seat, e->time_msec, e->cancelled);
}

static void
pinchbegin(struct wl_listener *l, void *data)
{
	struct wlr_pointer_pinch_begin_event *e = data;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);
	wlr_pointer_gestures_v1_send_pinch_begin(gestures, seat, e->time_msec, e->fingers);
}

static void
pinchupdate(struct wl_listener *l, void *data)
{
	struct wlr_pointer_pinch_update_event *e = data;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);
	wlr_pointer_gestures_v1_send_pinch_update(gestures, seat, e->time_msec, e->dx, e->dy,
		e->scale, e->rotation);
}

static void
pinchend(struct wl_listener *l, void *data)
{
	struct wlr_pointer_pinch_end_event *e = data;

	wlr_pointer_gestures_v1_send_pinch_end(gestures, seat, e->time_msec, e->cancelled);
}

static void
holdbegin(struct wl_listener *l, void *data)
{
	struct wlr_pointer_hold_begin_event *e = data;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);
	wlr_pointer_gestures_v1_send_hold_begin(gestures, seat, e->time_msec, e->fingers);
}

static void
holdend(struct wl_listener *l, void *data)
{
	struct wlr_pointer_hold_end_event *e = data;

	wlr_pointer_gestures_v1_send_hold_end(gestures, seat, e->time_msec, e->cancelled);
}

static struct wl_listener gesturelisteners[] = {
	{ .notify = swipebegin }, { .notify = swipeupdate }, { .notify = swipeend },
	{ .notify = pinchbegin }, { .notify = pinchupdate }, { .notify = pinchend },
	{ .notify = holdbegin },  { .notify = holdend },
};

static void
setupgestures(void)
{
	struct wl_signal *signals[] = {
		&cursor->events.swipe_begin, &cursor->events.swipe_update, &cursor->events.swipe_end,
		&cursor->events.pinch_begin, &cursor->events.pinch_update, &cursor->events.pinch_end,
		&cursor->events.hold_begin, &cursor->events.hold_end,
	};
	size_t i;

	if (!(gestures = wlr_pointer_gestures_v1_create(dpy)))
		return;
	for (i = 0; i < LENGTH(signals); i++)
		wl_signal_add(signals[i], &gesturelisteners[i]);
}

static void
setuprequests(void *data)
{
	const char *run = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
	char path[PATH_MAX];
	int fd;

	/* the cursor exists by now, as it doesn't when setuptheme() runs */
	setupgestures();
	setupfilms();
	setupdockglass();
	setupgrounds(data);
	if (!run || !display || strchr(display, '/'))
		return;
	snprintf(path, sizeof(path), "%s/sxn-%s", run, display);
	mkdir(path, 0700);
	/* sxn-background: this dwl draws the wallpaper, from there */
	snprintf(path, sizeof(path), "%s/sxn-%s/wallpaper", run, display);
	if (*walldir && (fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)) >= 0) {
		dprintf(fd, "%s\n", walldir);
		close(fd);
	}
	snprintf(path, sizeof(path), "%s/sxn-%s/request", run, display);
	unlink(path);
	/* Held open for writing too, so it never reads as ended. */
	if (mkfifo(path, 0600) < 0 || (fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0)
		return;
	wl_event_loop_add_fd(data, fd, WL_EVENT_READABLE, requestread, NULL);
}

/* The drop-down console: Super + ` brings it down
 * over the current tag, and puts it away again. Put away, it waits on a tag
 * no key shows. Super + Shift + ` sends it the focused window, a terminal
 * say, and the one that was there comes back among the others; on the
 * console itself it takes it out. With none sent, Super + ` starts the
 * default agent in a terminal of its own. */
#define CONSOLE_APPID "sxn-console"
#define CONSOLE_HIDDEN (1u << TAGCOUNT)
static const char *consolecmd[] = { "foot", "--app-id", CONSOLE_APPID, "sxn-agent", "run", NULL };

static Client *sentconsole;          /* the window sent there */
static struct wl_listener sentunmap;

static void
sentgone(struct wl_listener *l, void *data)
{
	wl_list_remove(&sentunmap.link);
	sentconsole = NULL;
}

static Client *
findconsole(void)
{
	Client *c;
	const char *appid;

	if (sentconsole)
		return sentconsole;
	wl_list_for_each(c, &clients, link) {
		if (c->type != XDGShell)
			continue;
		appid = c->surface.xdg->toplevel->app_id;
		if (appid && !strcmp(appid, CONSOLE_APPID))
			return c;
	}
	return NULL;
}

static void
toggleconsole(const Arg *arg)
{
	Client *c = findconsole();
	Arg start = { .v = consolecmd };
	struct wlr_box area;

	if (!c) {
		spawn(&start);
		return;
	}
	if (!selmon)
		return;
	if (VISIBLEON(c, selmon) && c == focustop(selmon)) {
		c->tags = CONSOLE_HIDDEN;
		arrange(selmon);
		focusclient(focustop(selmon), 1);
		return;
	}
	if (c->mon != selmon)
		setmon(c, selmon, selmon->tagset[selmon->seltags]);
	c->tags = selmon->tagset[selmon->seltags];
	setfloating(c, 1);
	area = selmon->w;
	resize(c, (struct wlr_box){ .x = area.x + area.width / 8, .y = area.y,
		.width = area.width * 3 / 4, .height = area.height / 2 }, 0);
	arrange(selmon);
	focusclient(c, 1);
}

/* Super + Shift + `: the focused window becomes the console, put away. */
static void
sendconsole(const Arg *arg)
{
	static const char *said[] = { "sxn-osd", "-m", "In the console: Super + `", NULL };
	Client *c = focustop(selmon), *old = findconsole();
	Arg say = { .v = said };

	if (!c || c->isfullscreen)
		return;
	unpop(c);
	if (old) {   /* back in line, on the tag in view */
		if (sentconsole)
			sentgone(NULL, NULL);
		if (old->mon != selmon)
			setmon(old, selmon, selmon->tagset[selmon->seltags]);
		old->tags = selmon->tagset[selmon->seltags];
		setfloating(old, 0);
	}
	if (c != old) {
		sentconsole = c;
		LISTEN(&client_surface(c)->events.unmap, &sentunmap, sentgone);
		c->tags = CONSOLE_HIDDEN;
		setfloating(c, 1);
		spawn(&say);
	}
	arrange(selmon);
	focusclient(focustop(selmon), 1);
	printstatus();
}

/* Super + O: see "Pop-out windows" above. */
static void
popout(const Arg *arg)
{
	Client *c = focustop(selmon);
	Popped *p;
	struct wlr_box was, area;
	int floated;
	size_t i;

	if (!c || c->isfullscreen || c == findconsole())
		return;
	if ((p = poppedof(c))) {
		was = p->was;
		floated = p->floated;
		unpop(c);
		setfloating(c, floated);
		if (floated)
			resize(c, was, 0);
	} else {
		for (i = 0; i < LENGTH(popped) && popped[i].c; i++);
		if (i == LENGTH(popped))
			return;
		p = &popped[i];
		p->c = c;
		p->was = c->geom;
		p->floated = c->isfloating;
		LISTEN(&client_surface(c)->events.unmap, &p->unmap, poppedgone);
		filmof(selmon);   /* its frame listener keeps it on top */
		c->tags = TAGMASK;
		setfloating(c, 1);
		area = selmon->w;
		resize(c, (struct wlr_box){ .x = area.x + area.width / 5, .y = area.y + area.height / 5,
			.width = area.width * POPSHARE, .height = area.height * POPSHARE }, 0);
	}
	arrange(selmon);
	focusclient(c, 1);
	printstatus();
}

/* A popped window put back in the layout by another key is popped no more. */
static void
floatortile(const Arg *arg)
{
	unpop(focustop(selmon));
	togglefloating(arg);
}

/* commands */
static const char *termcmd[]    = { "foot", NULL };
static const char *menucmd[]    = { "sxn-ui", "run", NULL }; /* sxn-menu, or fuzzel */
static const char *browsercmd[] = { "brave", NULL };
static const char *privatecmd[] = { "brave", "--incognito", NULL };
static const char *filescmd[]   = { "thunar", NULL };
static const char *editorcmd[]  = { "foot", "nvim", NULL };
static const char *powercmd[]   = { "sxn-dwl-power", NULL };
static const char *calccmd[]    = { "foot", "qalc", NULL };

/* The same scripts as dwm's: each changes the level and shows it on the OSD
 * (osd/sxn-osd, on the overlay layer here). VOLUME also refreshes dwlb's
 * status until the bar is ported. */
#define KBD_LIGHT "sxn-brightness keyboard "
#define SCREEN    "sxn-brightness display "
#define VOLUME(v) "sxn-volume " v "; sxn-dwl-status refresh"

/* Super + C, V, X and A: the app gets Ctrl and that key (a terminal Ctrl +
 * Shift, for copy and paste) from dwl itself, on the keyboard in use, then the
 * modifiers as they really are. Another program's virtual keyboard would do it
 * while Super and the key are still down. */
static void
sendkeys(const Arg *arg)
{
	static const char *const terms[] = { "foot", "footclient", "kitty", "Alacritty",
		"com.mitchellh.ghostty", "org.wezfurlong.wezterm", "xfce4-terminal" };
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(seat);
	struct wlr_keyboard_modifiers mods = { .depressed = WLR_MODIFIER_CTRL };
	Client *c = focustop(selmon);
	const char *id = c ? client_get_appid(c) : NULL;
	struct timespec now;
	xkb_keycode_t code, max;
	const xkb_keysym_t *syms;
	uint32_t ms;
	size_t i;
	int term;

	if (!kb || !kb->keymap || !id || locked || exclusive_focus)
		return;
	term = !strncmp(id, "sxn-", 4);
	for (i = 0; i < LENGTH(terms); i++)
		term |= !strcmp(id, terms[i]);
	if (term && (arg->ui == XKB_KEY_c || arg->ui == XKB_KEY_v))
		mods.depressed |= WLR_MODIFIER_SHIFT;
	mods.group = kb->modifiers.group;
	max = xkb_keymap_max_keycode(kb->keymap);
	for (code = xkb_keymap_min_keycode(kb->keymap); code <= max; code++)
		if (xkb_keymap_key_get_syms_by_level(kb->keymap, code, 0, 0, &syms) == 1 && syms[0] == arg->ui)
			break;
	if (code > max)
		return;
	clock_gettime(CLOCK_MONOTONIC, &now);
	ms = (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
	wlr_seat_keyboard_notify_modifiers(seat, &mods);
	wlr_seat_keyboard_notify_key(seat, ms, code - 8, WL_KEYBOARD_KEY_STATE_PRESSED);
	wlr_seat_keyboard_notify_key(seat, ms, code - 8, WL_KEYBOARD_KEY_STATE_RELEASED);
	wlr_seat_keyboard_notify_modifiers(seat, &kb->modifiers);
}

/* A held key repeats: what starts a program does so once a press, or Super + K
 * held a little long opened its list and closed it again, over and over. The
 * volume and brightness keys (XF86's) go on repeating. In keys[] spawn is this. */
static void launch(const Arg *arg);

#define spawn launch
static const Key keys[] = {
	/* modifier                  key                       function          argument */

	/* Menus */
	{ MODKEY,                    XKB_KEY_space,            spawn,            {.v = menucmd} },
	{ MODKEY|ALT,                XKB_KEY_space,            spawn,            SHCMD("sxn-dock apps 2>/dev/null || sxn-ui run") }, /* the dock's app grid */
	{ 0,                         XKB_KEY_XF86LaunchA,      spawn,            SHCMD("sxn-dashboard") }, /* Mission Control, F3 */
	{ 0,                         XKB_KEY_XF86LaunchB,      spawn,            SHCMD("sxn-dock apps 2>/dev/null || sxn-ui run") }, /* the app grid, F4 */
	{ MODKEY,                    XKB_KEY_Escape,           spawn,            {.v = powercmd} },

	/* Apps */
	{ MODKEY,                    XKB_KEY_Return,           spawn,            {.v = termcmd} },
	{ MODKEY|SHIFT,              XKB_KEY_Return,           spawn,            {.v = browsercmd} },
	{ MODKEY|SHIFT,              XKB_KEY_b,                spawn,            {.v = browsercmd} },
	{ MODKEY|SHIFT|ALT,          XKB_KEY_b,                spawn,            {.v = privatecmd} },
	{ MODKEY|SHIFT,              XKB_KEY_f,                spawn,            {.v = filescmd} },
	{ MODKEY|SHIFT,              XKB_KEY_n,                spawn,            {.v = editorcmd} },
	{ MODKEY|SHIFT,              XKB_KEY_q,                spawn,            {.v = calccmd} },

	/* AI: the default agent in a window; the console, which has it until a
	 * terminal is sent there */
	{ MODKEY|SHIFT|CTRL,         XKB_KEY_a,                spawn,            SHCMD("sxn-agent launch") },
	{ MODKEY,                    XKB_KEY_grave,            toggleconsole,    {0} },
	{ MODKEY|SHIFT,              XKB_KEY_grave,            sendconsole,      {0} }, /* the focused window becomes the console */
	{ MODKEY|CTRL|ALT,           XKB_KEY_a,                spawn,            SHCMD("sxn-ask") },
	{ ALT,                       XKB_KEY_space,            spawn,            SHCMD("sxn-dictate toggle") },
	{ 0,                         XKB_KEY_XF86Calculator,   spawn,            {.v = calccmd} },

	/* Universal clipboard on the Command key, and its history */
	{ MODKEY,                    XKB_KEY_c,                sendkeys,         {.ui = XKB_KEY_c} },
	{ MODKEY,                    XKB_KEY_v,                sendkeys,         {.ui = XKB_KEY_v} },
	{ MODKEY,                    XKB_KEY_x,                sendkeys,         {.ui = XKB_KEY_x} },
	{ MODKEY,                    XKB_KEY_a,                sendkeys,         {.ui = XKB_KEY_a} },
	{ MODKEY|CTRL,               XKB_KEY_v,                spawn,            SHCMD("sxn-dwl-clipboard history") },

	/* Panels and system menus */
	{ MODKEY|CTRL,               XKB_KEY_c,                spawn,            SHCMD("sxn-dwl-capture menu") },
	{ MODKEY|CTRL,               XKB_KEY_o,                spawn,            SHCMD("sxn-dwl-toggle menu") },
	{ MODKEY,                    XKB_KEY_slash,            spawn,            SHCMD("sxn-keys dwl") }, /* these keys, as a map */
	{ MODKEY,                    XKB_KEY_k,                spawn,            SHCMD("sxn-keys search") }, /* and as a list to search, that runs the one picked */
	{ MODKEY|CTRL|ALT,           XKB_KEY_e,                spawn,            SHCMD("sxn-panel elsewhen") }, /* the world clock */
	{ MODKEY|CTRL,               XKB_KEY_r,                spawn,            SHCMD("sxn-remind") },     /* a reminder in so many minutes */
	{ MODKEY|CTRL,               XKB_KEY_period,           spawn,            SHCMD("sxn-convert") },    /* a picture or video to another kind, a GIF say */
	{ MODKEY|CTRL,               XKB_KEY_i,                spawn,            SHCMD("sxn-dwl-toggle idle") },
	{ MODKEY|CTRL,               XKB_KEY_space,            spawn,            SHCMD("sxn-background menu") },
	{ MODKEY|CTRL,               XKB_KEY_t,                spawn,            SHCMD("sxn-theme menu") },
	{ MODKEY|SHIFT|CTRL,         XKB_KEY_space,            spawn,            SHCMD("sxn-theme menu") },
	{ MODKEY|CTRL,               XKB_KEY_w,                spawn,            SHCMD("sxn-background menu") },

	/* Capture: Print takes a region, Alt + Print records one (again to stop) */
	{ 0,                         XKB_KEY_Print,            spawn,            SHCMD("sxn-dwl-capture screenshot") },
	{ MODKEY|CTRL|ALT,           XKB_KEY_c,                spawn,            SHCMD("sxn-dwl-capture screenshot") },
	{ ALT,                       XKB_KEY_Print,            spawn,            SHCMD("sxn-dwl-capture record") },
	{ MODKEY|SHIFT|CTRL|ALT,     XKB_KEY_c,                spawn,            SHCMD("sxn-dwl-capture record-silent") },
	{ MODKEY,                    XKB_KEY_Print,            spawn,            SHCMD("sxn-dwl-capture color") },
	{ MODKEY|CTRL,               XKB_KEY_Print,            spawn,            SHCMD("sxn-dwl-capture text") },
	{ MODKEY|SHIFT,              XKB_KEY_t,                spawn,            SHCMD("sxn-dwl-capture text") }, /* the MacBook has no Print */

	/* Notifications */
	/* sxn-notify, as dwm's: a layer surface here (notify/). */
	{ MODKEY,                    XKB_KEY_comma,            spawn,            SHCMD("sxn-notify invoke") },     /* its action */
	{ MODKEY|ALT,                XKB_KEY_comma,            spawn,            SHCMD("sxn-notify dismiss") },
	{ MODKEY|SHIFT,              XKB_KEY_comma,            spawn,            SHCMD("sxn-notify dismiss-all") },
	{ MODKEY|SHIFT|ALT,          XKB_KEY_comma,            spawn,            SHCMD("sxn-notify history") },    /* the last few closed */
	{ MODKEY|CTRL,               XKB_KEY_comma,            spawn,            SHCMD("sxn-notify keyboard") },   /* work the cards from the keys */
	{ MODKEY|CTRL|ALT,           XKB_KEY_comma,            spawn,            SHCMD("sxn-dwl-toggle silence") },

	/* Windows */
	{ MODKEY,                    XKB_KEY_w,                killclient,       {0} },
	{ MODKEY,                    XKB_KEY_q,                killclient,       {0} },
	{ MODKEY,                    XKB_KEY_t,                floatortile,      {0} },
	{ MODKEY,                    XKB_KEY_o,                popout,           {0} }, /* on every workspace, over the rest */
	{ MODKEY,                    XKB_KEY_f,                togglefullscreen, {0} },
	{ MODKEY,                    XKB_KEY_j,                zoom,             {0} }, /* swap with the main window */
	{ MODKEY,                    XKB_KEY_Left,             scrollcolumn,     {.i = -1} }, /* in scrolling a column, elsewhere a window */
	{ MODKEY,                    XKB_KEY_Up,               scrollrow,        {.i = -1} }, /* the window above in its column; elsewhere as Left */
	{ MODKEY,                    XKB_KEY_Right,            scrollcolumn,     {.i = +1} },
	{ MODKEY,                    XKB_KEY_Down,             scrollrow,        {.i = +1} },
	{ ALT,                       XKB_KEY_Tab,              scrollstack,      {.i = +1} },
	{ ALT|SHIFT,                 XKB_KEY_Tab,              scrollstack,      {.i = -1} },

	/* Rearranging: the window trades places with the one on that side; in
	 * the scrolling layout, the column or the window in it */
	{ MODKEY|SHIFT,              XKB_KEY_Left,             scrollmovecolumn, {.i = -1} },
	{ MODKEY|SHIFT,              XKB_KEY_Right,            scrollmovecolumn, {.i = +1} },
	{ MODKEY|SHIFT,              XKB_KEY_Up,               scrollmoverow,    {.i = -1} },
	{ MODKEY|SHIFT,              XKB_KEY_Down,             scrollmoverow,    {.i = +1} },

	/* The scrolling layout: these do nothing in the others */
	{ MODKEY,                    XKB_KEY_Home,             scrollend,        {.i = -1} },
	{ MODKEY,                    XKB_KEY_End,              scrollend,        {.i = +1} },
	{ MODKEY,                    XKB_KEY_bracketleft,      scrollconsume,    {.i = -1} }, /* into the column beside, or out of a shared one */
	{ MODKEY,                    XKB_KEY_bracketright,     scrollconsume,    {.i = +1} },
	{ MODKEY,                    XKB_KEY_r,                scrollwidth,      {.i = +1} }, /* a third, a half, two thirds */
	{ MODKEY|ALT,                XKB_KEY_r,                scrollwidth,      {.i = -1} },
	{ MODKEY|ALT,                XKB_KEY_f,                scrollfill,       {0} },

	/* Sizes: Super + minus / equal resize the main area (a column, in
	 * scrolling), Shift changes how many windows share it. Alt makes the
	 * step smaller. */
	{ MODKEY,                    XKB_KEY_minus,            sizemain,         {.f = -0.05f} },
	{ MODKEY,                    XKB_KEY_equal,            sizemain,         {.f = +0.05f} },
	{ MODKEY|ALT,                XKB_KEY_minus,            sizemain,         {.f = -0.01f} },
	{ MODKEY|ALT,                XKB_KEY_equal,            sizemain,         {.f = +0.01f} },
	{ MODKEY|SHIFT,              XKB_KEY_minus,            incnmaster,       {.i = -1} },
	{ MODKEY|SHIFT,              XKB_KEY_equal,            incnmaster,       {.i = +1} },

	/* Layouts */
	{ MODKEY,                    XKB_KEY_l,                cyclelayout,      {.i = +1} },
	{ MODKEY|ALT,                XKB_KEY_l,                cyclelayout,      {.i = -1} },
	{ MODKEY|SHIFT,              XKB_KEY_BackSpace,        togglegaps,       {0} },

	/* Tags */
	{ MODKEY,                    XKB_KEY_Tab,              shiftview,        {.i = +1} },
	{ MODKEY|SHIFT,              XKB_KEY_Tab,              shiftview,        {.i = -1} },
	{ MODKEY|CTRL,               XKB_KEY_Tab,              view,             {0} }, /* former tag */
	{ MODKEY,                    XKB_KEY_0,                view,             {.ui = ~0} }, /* every tag */
	{ MODKEY|SHIFT,              XKB_KEY_0,                tag,              {.ui = ~0} }, /* window on every tag */
	TAGKEYS(                     XKB_KEY_1, 0),
	TAGKEYS(                     XKB_KEY_2, 1),
	TAGKEYS(                     XKB_KEY_3, 2),
	TAGKEYS(                     XKB_KEY_4, 3),
	TAGKEYS(                     XKB_KEY_5, 4),
	TAGKEYS(                     XKB_KEY_6, 5),
	TAGKEYS(                     XKB_KEY_7, 6),
	TAGKEYS(                     XKB_KEY_8, 7),
	TAGKEYS(                     XKB_KEY_9, 8),

	/* Monitors */
	{ CTRL|ALT,                  XKB_KEY_Tab,              focusmon,         {.i = WLR_DIRECTION_RIGHT} },
	{ CTRL|ALT|SHIFT,            XKB_KEY_Tab,              focusmon,         {.i = WLR_DIRECTION_LEFT} },
	{ MODKEY|SHIFT|CTRL,         XKB_KEY_Left,             tagmon,           {.i = WLR_DIRECTION_LEFT} },
	{ MODKEY|SHIFT|CTRL,         XKB_KEY_Right,            tagmon,           {.i = WLR_DIRECTION_RIGHT} },

	/* Volume, brightness and keyboard backlight. Shift goes to the end of the
	 * range, Alt takes a smaller step, and Ctrl with the screen keys drives the
	 * keyboard backlight. */
	{ 0,                         XKB_KEY_XF86AudioRaiseVolume,  spawn, SHCMD(VOLUME("+5")) },
	{ 0,                         XKB_KEY_XF86AudioLowerVolume,  spawn, SHCMD(VOLUME("-5")) },
	{ ALT,                       XKB_KEY_XF86AudioRaiseVolume,  spawn, SHCMD(VOLUME("+1")) },
	{ ALT,                       XKB_KEY_XF86AudioLowerVolume,  spawn, SHCMD(VOLUME("-1")) },
	{ 0,                         XKB_KEY_XF86AudioMute,         spawn, SHCMD(VOLUME("mute-toggle")) },
	{ 0,                         XKB_KEY_XF86AudioMicMute,      spawn, SHCMD("sxn-mic-mute") },
	{ 0,                         XKB_KEY_XF86MonBrightnessUp,   spawn, SHCMD(SCREEN "5%+") },
	{ 0,                         XKB_KEY_XF86MonBrightnessDown, spawn, SHCMD(SCREEN "5%-") },
	{ SHIFT,                     XKB_KEY_XF86MonBrightnessUp,   spawn, SHCMD(SCREEN "100%") },
	{ SHIFT,                     XKB_KEY_XF86MonBrightnessDown, spawn, SHCMD(SCREEN "1%") },
	{ ALT,                       XKB_KEY_XF86MonBrightnessUp,   spawn, SHCMD(SCREEN "1%+") },
	{ ALT,                       XKB_KEY_XF86MonBrightnessDown, spawn, SHCMD(SCREEN "1%-") },
	{ 0,                         XKB_KEY_XF86KbdBrightnessUp,   spawn, SHCMD(KBD_LIGHT "10%+") },
	{ 0,                         XKB_KEY_XF86KbdBrightnessDown, spawn, SHCMD(KBD_LIGHT "10%-") },
	{ CTRL,                      XKB_KEY_XF86MonBrightnessUp,   spawn, SHCMD(KBD_LIGHT "10%+") },
	{ CTRL,                      XKB_KEY_XF86MonBrightnessDown, spawn, SHCMD(KBD_LIGHT "10%-") },

	/* Media: through sxn-media's daemon, with the OSD (playerctl without it) */
	{ 0,                         XKB_KEY_XF86AudioPlay,         spawn, SHCMD("sxn-media play-pause") },
	{ 0,                         XKB_KEY_XF86AudioPause,        spawn, SHCMD("sxn-media play-pause") },
	{ 0,                         XKB_KEY_XF86AudioNext,         spawn, SHCMD("sxn-media next") },
	{ 0,                         XKB_KEY_XF86AudioPrev,         spawn, SHCMD("sxn-media previous") },
	{ 0,                         XKB_KEY_XF86Eject,             spawn, SHCMD("eject") },

	/* Leaving: Ctrl + Alt + Backspace quits dwl at once, as X used to */
	{ CTRL|ALT,                  XKB_KEY_BackSpace,        quit,             {0} },

	/* Ctrl-Alt-Fx is used to switch to another VT, if you don't know what a VT is
	 * do not remove them.
	 */
#define CHVT(n) { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT,XKB_KEY_F##n, chvt, {.ui = (n)} }
	CHVT(1), CHVT(2), CHVT(3), CHVT(4), CHVT(5), CHVT(6),
	CHVT(7), CHVT(8), CHVT(9), CHVT(10), CHVT(11), CHVT(12),
};
#undef spawn

static void
launch(const Arg *arg)
{
	int i, fresh = picked;

	for (i = 0; i < (int)LENGTH(keys); i++)
		if (&keys[i].arg == arg && (keys[i].keysym & 0xffff0000) == 0x10080000)
			fresh = 1;
	/* dwl marks a shortcut's key 1 as it goes down and clears it as it
	 * comes up; 2 is one that has started its program */
	for (i = 0; i <= KEY_MAX; i++)
		if (consumed[i] == 1) {
			consumed[i] = 2;
			fresh = 1;
		}
	if (fresh)
		spawn(arg);
}


static const Button buttons[] = {
	{ MODKEY, BTN_LEFT,   movedrag,       {.ui = CurMove} },   /* a floating window; a tiled one to another place */
	{ MODKEY|ALT, BTN_LEFT, moveresize,   {.ui = CurMove} },   /* out of the layout, floating */
	{ MODKEY, BTN_MIDDLE, floatortile, {0} },
	{ MODKEY, BTN_RIGHT,  resizedrag,     {.ui = CurResize} },
};

/* Super + scroll steps through the tags; with Shift, or sideways, through
 * the scrolling layout's columns */
static const Axis axes[] = {
	{ MODKEY,       AxisUp,    shiftview,   {.i = -1} },
	{ MODKEY,       AxisDown,  shiftview,   {.i = +1} },
	{ MODKEY|SHIFT, AxisUp,    scrollwheel, {.i = -1} },
	{ MODKEY|SHIFT, AxisDown,  scrollwheel, {.i = +1} },
	{ MODKEY,       AxisLeft,  scrollwheel, {.i = -1} },
	{ MODKEY,       AxisRight, scrollwheel, {.i = +1} },
};
