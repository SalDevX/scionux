/* The display panel's model: which resolutions and refresh rates to
 * offer, what to call a display, and arranging them by dragging. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "disp.h"

#define RESOLUTION_LIMIT 5
#define RESOLUTION_MINH  1080
#define REFRESH_MIN      59.5

static int
byarea(const void *a, const void *b)
{
	const Size *x = a, *y = b;
	long d = (long)y->w * y->h - (long)x->w * x->h;

	return d ? (d > 0 ? 1 : -1) : y->w - x->w;
}

/* resolutionOptions: the native aspect's sizes at least 1080 high, the five
 * largest, with the current one added if it isn't among them; smallest
 * first. */
int
resolutions(const Disp *d, Size *out)
{
	Size all[MAXMODES], opts[MAXOPTS];
	int n = 0, k = 0, i, j, have = 0;
	double aspect;

	for (i = 0; i < d->nmodes; i++) {
		for (j = 0; j < n; j++)
			if (all[j].w == d->modes[i].w && all[j].h == d->modes[i].h)
				break;
		if (j == n && d->modes[i].w > 0 && d->modes[i].h > 0)
			all[n++] = (Size){ d->modes[i].w, d->modes[i].h };
	}
	if (!n)
		return 0;
	qsort(all, n, sizeof *all, byarea);
	aspect = (double)all[0].w / all[0].h;
	for (i = 0; i < n && k < RESOLUTION_LIMIT; i++)
		if (all[i].h >= RESOLUTION_MINH && fabs((double)all[i].w / all[i].h - aspect) < 0.01)
			opts[k++] = all[i];
	for (i = 0; i < k; i++)
		have |= opts[i].w == d->w && opts[i].h == d->h;
	for (i = 0; !have && i < n; i++)
		if (all[i].w == d->w && all[i].h == d->h) {
			opts[k++] = all[i];
			qsort(opts, k, sizeof *opts, byarea);
			break;
		}
	if (k < 2)
		return 0;
	for (i = 0; i < k; i++)
		out[i] = opts[k - 1 - i];
	return k;
}

void
resolutionlabel(int w, int h, char *out, size_t size)
{
	if (h >= 4320)
		snprintf(out, size, "8K");
	else if (w >= 6000)
		snprintf(out, size, "6K");
	else if (w >= 5120 && h >= 2880)
		snprintf(out, size, "5K");
	else if (w >= 5120 && h >= 2160)
		snprintf(out, size, "5K2K");
	else if (w >= 3840 && h >= 2160)
		snprintf(out, size, "4K");
	else
		snprintf(out, size, "%dp", h);
}

/* refreshOptions: the current size's rates from 59.5 Hz up, one per whole
 * number (its highest), offered only when one is above 60. */
int
refreshes(const Disp *d, Refresh *out)
{
	Refresh r[MAXOPTS];
	int n = 0, i, j;

	for (i = 0; i < d->nmodes; i++) {
		const DispMode *m = &d->modes[i];
		int whole = (int)round(m->rate);

		if (m->w != d->w || m->h != d->h || !(m->rate >= REFRESH_MIN))
			continue;
		for (j = 0; j < n && r[j].whole != whole; j++)
			;
		if (j < n) {
			if (m->rate > r[j].rate)
				r[j].rate = m->rate;
		} else if (n < MAXOPTS) {
			r[n++] = (Refresh){ whole, m->rate };
		}
	}
	for (i = 1; i < n; i++)
		for (j = i; j > 0 && r[j - 1].whole > r[j].whole; j--) {
			Refresh t = r[j];
			r[j] = r[j - 1], r[j - 1] = t;
		}
	if (n < 2 || r[n - 1].whole <= 60)
		return 0;
	memcpy(out, r, n * sizeof *r);
	return n;
}

/* The mode to ask for: w by h at rate, or at the rate nearest the current
 * one when rate is 0. */
unsigned long
modefor(const Disp *d, int w, int h, double rate)
{
	unsigned long best = 0;
	double want = rate > 0 ? rate : d->rate, dist = 1e9;
	int i;

	for (i = 0; i < d->nmodes; i++)
		if (d->modes[i].w == w && d->modes[i].h == h && fabs(d->modes[i].rate - want) < dist) {
			dist = fabs(d->modes[i].rate - want);
			best = d->modes[i].id;
		}
	return best;
}

/* The scales to offer for a w by h mode: those that leave whole units on
 * both sides, so nothing is cut or blurred at an edge, and at least 720 of
 * them down the shorter side. Each is a whole number of 256ths, which is how
 * the compositor is asked. X has no such rule, but takes the same ones. */
static int
scalesof(int w, int h, double now, double *out)
{
	static const double steps[] = { 1, 1.25, 1.5, 1.75, 2, 2.25, 2.5, 3 };
	int i, n = 0, have = 0;

	for (i = 0; i < (int)(sizeof steps / sizeof *steps); i++) {
		double uw = w / steps[i], uh = h / steps[i];

		if (steps[i] > 1 && (uw != floor(uw) || uh != floor(uh) || fmin(uw, uh) < 720))
			continue;
		have |= fabs(steps[i] - now) < 0.005;
		out[n++] = steps[i];
	}
	/* one set some other way (dwl's rule, another tool) shows too */
	if (!have && now > 0 && n < MAXOPTS) {
		for (i = n++; i > 0 && out[i - 1] > now; i--)
			out[i] = out[i - 1];
		out[i] = now;
	}
	return n;
}

int
scales(const Disp *d, double *out)
{
	int n;

	if (!(d->scale > 0) || d->w <= 0)
		return 0;
	n = scalesof(d->w, d->h, d->scale, out);
	return n > 1 ? n : 0;
}

/* Another mode keeps the scale if that suits it, else the largest offered
 * that isn't larger: 2 on a 4K display is 1 on the same one at 1080p. */
double
scalefor(const Disp *d, int w, int h)
{
	double all[MAXOPTS], best = 1;
	int i, n = scalesof(w, h, 0, all);

	for (i = 0; i < n; i++)
		if (all[i] <= d->scale + 0.005)
			best = all[i];
	return best;
}

void
displaytitle(const Disp *d, char *out, size_t size)
{
	const char *m = d->model;
	int hex = *m != '\0';

	if (d->builtin) {
		snprintf(out, size, "Built-in Display");
		return;
	}
	for (; *m; m++)
		if (!strchr("0123456789abcdefABCDEFx", *m))
			hex = 0;
	if (*d->model && !hex)
		snprintf(out, size, "%s", d->model);
	else
		snprintf(out, size, "%s", *d->make ? d->make : d->name);
}

static int
pixeldensity(int w, int h, int mmw, int mmh)
{
	double across, down;
	int ppi;

	if (!(w > 0 && h > 0 && mmw > 0 && mmh > 0))
		return 0;
	across = w / (mmw / 25.4), down = h / (mmh / 25.4);
	if (fabs(across - down) / fmax(across, down) > 0.1)
		return 0;
	ppi = (int)round((across + down) / 2);
	return ppi >= 50 && ppi <= 600 ? ppi : 0;
}

/* "1680×1050 · 60 Hz · 129 ppi" */
void
displayspecs(const Disp *d, char *out, size_t size)
{
	int ppi = pixeldensity(d->w, d->h, d->mmw, d->mmh), n = 0;

	*out = '\0';
	if (d->w > 0 && d->h > 0)
		n += snprintf(out + n, size - n, "%d×%d", d->w, d->h);
	if (d->rate > 0 && n < (int)size)
		n += snprintf(out + n, size - n, "%s%d Hz", n ? " · " : "", (int)round(d->rate));
	if (ppi && n < (int)size)
		snprintf(out + n, size - n, "%s%d ppi", n ? " · " : "", ppi);
}

Rect
logicalrect(const Disp *d)
{
	Rect r = { .x = d->x, .y = d->y, .w = d->w, .h = d->h };

	snprintf(r.name, sizeof r.name, "%s", d->name);
	if (d->rotation % 2)
		r.w = d->h, r.h = d->w;
	if (d->scale > 0 && !ds.onescale)
		r.w = (int)(r.w / d->scale), r.h = (int)(r.h / d->scale);
	return r;
}

Size
lookslike(const Disp *d)
{
	double k = d->scale > 0 ? d->scale : 1;

	return d->rotation % 2 ? (Size){ (int)(d->h / k), (int)(d->w / k) } : (Size){ (int)(d->w / k), (int)(d->h / k) };
}

int
layoutrects(Rect *out)
{
	int i, n = 0;

	for (i = 0; i < ds.n; i++)
		if (ds.d[i].enabled && ds.d[i].w > 0 && !*ds.d[i].mirrorof)
			out[n++] = logicalrect(&ds.d[i]);
	return n;
}

static int
overlaps(Rect a, Rect b)
{
	return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static void
bounds(const Rect *r, int n, int skip, int *x, int *y, int *right, int *bottom)
{
	int i;

	*x = *y = 1 << 30;
	*right = *bottom = -(1 << 30);
	for (i = 0; i < n; i++) {
		if (i == skip)
			continue;
		*x = r[i].x < *x ? r[i].x : *x;
		*y = r[i].y < *y ? r[i].y : *y;
		*right = r[i].x + r[i].w > *right ? r[i].x + r[i].w : *right;
		*bottom = r[i].y + r[i].h > *bottom ? r[i].y + r[i].h : *bottom;
	}
}

static void
normalize(Rect *r, int n)
{
	int x, y, right, bottom, i;

	bounds(r, n, -1, &x, &y, &right, &bottom);
	for (i = 0; i < n; i++)
		r[i].x -= x, r[i].y -= y;
}

int
sameplaces(const Rect *a, const Rect *b, int n)
{
	int i, j;

	for (i = 0; i < n; i++) {
		for (j = 0; j < n && strcmp(a[i].name, b[j].name); j++)
			;
		if (j == n || a[i].x != b[j].x || a[i].y != b[j].y)
			return 0;
	}
	return 1;
}

/* alignAlong: pos kept touching the other side's span, snapped to its start,
 * centre or end when within snap. */
static int
alignalong(double pos, int size, int start, int length, double snap)
{
	double aligned = round(fmax(start - size + 1, fmin(start + length - 1, pos)));
	double targets[3] = { start, start + (length - size) / 2.0, start + length - size }, best = aligned, bd = snap;
	int i;

	for (i = 0; i < 3; i++)
		if (fabs(aligned - targets[i]) <= bd) {
			best = round(targets[i]);
			bd = fabs(aligned - targets[i]);
		}
	return (int)best;
}

/* dropDisplay: name moved to x, y lands against the nearest side of another
 * display, overlapping none; the layout then starts at 0, 0. */
int
dropdisplay(Rect *r, int n, const char *name, double x, double y, double snap)
{
	int mi = -1, i, c, found = 0;
	Rect best = { 0 };
	double bd = 1e18;

	for (i = 0; i < n; i++)
		if (!strcmp(r[i].name, name))
			mi = i;
	if (mi < 0 || n < 2)
		return 0;
	for (i = 0; i < n; i++) {
		int ay, ax;
		Rect cand[4];

		if (i == mi)
			continue;
		ay = alignalong(y, r[mi].h, r[i].y, r[i].h, snap);
		ax = alignalong(x, r[mi].w, r[i].x, r[i].w, snap);
		cand[0] = (Rect){ .x = r[i].x - r[mi].w, .y = ay };
		cand[1] = (Rect){ .x = r[i].x + r[i].w, .y = ay };
		cand[2] = (Rect){ .x = ax, .y = r[i].y - r[mi].h };
		cand[3] = (Rect){ .x = ax, .y = r[i].y + r[i].h };
		for (c = 0; c < 4; c++) {
			Rect p = r[mi];
			int j, clash = 0;
			double dist;

			p.x = cand[c].x, p.y = cand[c].y;
			for (j = 0; j < n && !clash; j++)
				clash = j != mi && overlaps(p, r[j]);
			if (clash)
				continue;
			dist = hypot(p.x - x, p.y - y);
			if (dist < bd)
				best = p, bd = dist, found = 1;
		}
	}
	if (!found)
		return 0;
	r[mi] = best;
	normalize(r, n);
	return 1;
}

/* name changes size where it is: the displays past its right side or its
 * bottom move by as much, so they neither overlap it nor leave a gap. */
void
resizeplace(Rect *r, int n, const char *name, int w, int h)
{
	int mi = -1, i, right, bottom;

	for (i = 0; i < n; i++)
		if (!strcmp(r[i].name, name))
			mi = i;
	if (mi < 0)
		return;
	right = r[mi].x + r[mi].w, bottom = r[mi].y + r[mi].h;
	for (i = 0; i < n; i++) {
		if (i == mi)
			continue;
		if (r[i].x >= right)
			r[i].x += w - r[mi].w;
		else if (r[i].y >= bottom)
			r[i].y += h - r[mi].h;
	}
	r[mi].w = w, r[mi].h = h;
}

/* placeDisplay: name moved to one side of the others, centred along it. */
int
placedisplay(Rect *r, int n, const char *name, char side)
{
	int mi = -1, i, bx, by, right, bottom;
	double cx, cy, x, y;

	for (i = 0; i < n; i++)
		if (!strcmp(r[i].name, name))
			mi = i;
	if (mi < 0 || n < 2)
		return 0;
	bounds(r, n, mi, &bx, &by, &right, &bottom);
	cx = round(bx + (right - bx - r[mi].w) / 2.0);
	cy = round(by + (bottom - by - r[mi].h) / 2.0);
	x = side == 'l' ? bx - r[mi].w : side == 'r' ? right : cx;
	y = side == 'a' ? by - r[mi].h : side == 'b' ? bottom : cy;
	return dropdisplay(r, n, name, x, y, 1e9);
}
