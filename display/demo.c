/* The display panel's demo: a built-in display and, unless DEVOS_DISPDEMO
 * says otherwise, an outside one, acting out every change a moment later
 * and touching nothing real. DEVOS_DISPDEMO picks a start: dual (the
 * default), single, mirror, rotated, highrate (the built-in one at 120 Hz). */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "disp.h"

static void
modes(Disp *d, const int (*sizes)[2], int nsizes, const double *rates, int nrates)
{
	int i, j;

	for (i = 0; i < nsizes; i++)
		for (j = 0; j < nrates && d->nmodes < MAXMODES; j++)
			d->modes[d->nmodes] = (DispMode){ (unsigned long)(d->nmodes + 1 + 100 * (d - ds.d)), sizes[i][0],
			                                  sizes[i][1], rates[j] },
			d->nmodes++;
}

static Disp *
find(const char *name)
{
	int i;

	for (i = 0; i < ds.n; i++)
		if (!strcmp(ds.d[i].name, name))
			return &ds.d[i];
	return NULL;
}

static gboolean
done(gpointer data)
{
	dschanged();
	dsdone(NULL);
	return G_SOURCE_REMOVE;
}

static void
later(void)
{
	g_timeout_add(300, done, NULL);
}

static int
start(void *dpy)
{
	static const int mac[][2] = { { 2880, 1800 }, { 2560, 1600 }, { 2048, 1280 }, { 1920, 1200 }, { 1680, 1050 },
	                              { 1440, 900 }, { 1280, 800 }, { 1920, 1080 }, { 1024, 768 } };
	static const int lg[][2] = { { 3840, 2160 }, { 2560, 1440 }, { 1920, 1080 }, { 1280, 720 } };
	static const double mac60[] = { 59.95 }, mac120[] = { 59.95, 120.0 }, lgrates[] = { 60.0, 119.88, 143.97, 50.0 };
	const char *what = getenv("DEVOS_DISPDEMO");
	Disp *b = &ds.d[0], *e = &ds.d[1];

	what = what ? what : "dual";
	ds.n = 1;
	*b = (Disp){ .name = "eDP-1", .builtin = 1, .enabled = 1, .primary = 1, .w = 1680, .h = 1050, .rate = 59.95,
	             .mmw = 331, .mmh = 207, .brightness = 70 };
	modes(b, mac, G_N_ELEMENTS(mac), !strcmp(what, "highrate") ? mac120 : mac60,
	      !strcmp(what, "highrate") ? 2 : 1);
	ds.textpx = 12;
	if (!strcmp(what, "single") || !strcmp(what, "highrate"))
		return 1;
	ds.n = 2;
	*e = (Disp){ .name = "DP-1", .make = "GSM", .model = "LG ULTRAGEAR", .enabled = 1, .x = 1680, .y = 0,
	             .w = 2560, .h = 1440, .rate = 143.97, .mmw = 597, .mmh = 336, .brightness = -1 };
	modes(e, lg, G_N_ELEMENTS(lg), lgrates, G_N_ELEMENTS(lgrates));
	if (!strcmp(what, "mirror")) {
		e->x = 0;
		snprintf(e->mirrorof, sizeof e->mirrorof, "eDP-1");
	} else if (!strcmp(what, "rotated")) {
		e->rotation = 1;
	}
	return 1;
}

static void
event(void *ev)
{
}

static void
setbrightness(const char *name, int percent)
{
	Disp *d = find(name);

	if (d && d->brightness >= 0)
		d->brightness = percent;
}

static void
settextsize(int px)
{
	ds.textpx = px;
	later();
}

static void
setmode(const char *name, unsigned long mode)
{
	Disp *d = find(name);
	int i;

	for (i = 0; d && i < d->nmodes; i++)
		if (d->modes[i].id == mode)
			d->w = d->modes[i].w, d->h = d->modes[i].h, d->rate = d->modes[i].rate;
	later();
}

static void
setrotation(const char *name, int quarter)
{
	Disp *d = find(name);

	if (d)
		d->rotation = quarter & 3;
	later();
}

static void
setmirror(int on)
{
	Disp *b = find("eDP-1");
	int i;

	for (i = 0; b && i < ds.n; i++) {
		Disp *d = &ds.d[i];
		Rect r = logicalrect(b);

		if (d == b)
			continue;
		if (on) {
			d->x = b->x, d->y = b->y;
			snprintf(d->mirrorof, sizeof d->mirrorof, "%s", b->name);
		} else {
			d->x = b->x + r.w, d->y = b->y;
			*d->mirrorof = '\0';
		}
	}
	later();
}

static void
setlayout(const Rect *rects, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		Disp *d = find(rects[i].name);

		if (d)
			d->x = rects[i].x, d->y = rects[i].y;
	}
	later();
}

const Backend demo = { start, event, setbrightness, settextsize, setmode, setrotation, setmirror, setlayout };
