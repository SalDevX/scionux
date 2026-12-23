/* The display panel under Wayland: the compositor's outputs, read, followed
 * and changed through the library's dv_wheads (wlr-output-management, which
 * dwl answers), and the built-in display's backlight from sysfs.
 *
 * What's set is kept in ~/.local/state/scionux/displays-wayland, an entry for
 * each set of displays it was set with (the laptop alone, with the monitor at
 * work), newest first: a line a display, "<which> <w>x<h> <mHz> <transform>
 * <scale> <x>,<y>" between tabs, a blank line after each set. The login puts
 * back the set that's connected (restoredisplays), and keepdisplays stays to
 * do the same when a display is plugged in or out. A set never seen before
 * takes each display's mode, turn and scale from the newest set it was in,
 * and the compositor's own places.
 *
 * The built-in screen's scale is the one both sessions share instead,
 * ~/.local/state/scionux/scale in hundredths (sxn-dwm-scale's): dwl starts it
 * at that (wm/dwl/config.h's loadscale), the login doesn't change it, and
 * setting it here keeps it there, so the dwm session draws at it too. */
#include <glib.h>
#include <glib-unix.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scionux.h"
#include "disp.h"

#define MAXSETS 16
#define RETRIES 5

static DvWl *wl;

/* The outputs as asked for: what they are, changed by each action, sent one
 * request at a time with whatever was asked meanwhile sent after it. */
static DvWhead want[DV_MAXHEADS];
static int nwant, applying, again, retries;
static void (*applied)(int ok);

/* ------------------------------------------------------------------ reading */

static int
isbuiltin(const char *name)
{
	return !strncmp(name, "eDP", 3) || !strncmp(name, "LVDS", 4) || !strncmp(name, "DSI", 3);
}

static void
readall(void)
{
	const DvWhead *h;
	int i, j, n = dv_wheadlist(wl, &h);

	ds.n = 0;
	for (i = 0; i < n && ds.n < MAXDISP; i++) {
		Disp *d = &ds.d[ds.n++];

		memset(d, 0, sizeof *d);
		g_strlcpy(d->name, h[i].name, sizeof d->name);
		g_strlcpy(d->make, h[i].make, sizeof d->make);
		g_strlcpy(d->model, h[i].model, sizeof d->model);
		d->builtin = d->primary = isbuiltin(d->name);
		d->enabled = h[i].enabled;
		d->x = h[i].x, d->y = h[i].y;
		d->w = h[i].mode.w, d->h = h[i].mode.h;
		d->rate = h[i].mode.mhz / 1000.0;
		d->scale = h[i].scale;
		d->rotation = h[i].transform & 3;
		d->mmw = h[i].mmw, d->mmh = h[i].mmh;
		d->brightness = d->builtin ? backlight() : -1;
		for (j = 0; j < h[i].nmodes && d->nmodes < MAXMODES; j++)
			d->modes[d->nmodes++] = (DispMode){ j + 1, h[i].modes[j].w, h[i].modes[j].h, h[i].modes[j].mhz / 1000.0 };
	}
}

/* ----------------------------------------------------------------- applying */

static void apply(void);

/* The displays are where they were asked to be. dwl leaves one whose place
 * didn't change to wlroots' own arranging, which then puts it right of those
 * that were moved: asked again, it has moved, and stays where it's put. */
static int
inplace(void)
{
	const DvWhead *h;
	int i, j, n = dv_wheadlist(wl, &h);

	for (i = 0; i < n; i++)
		for (j = 0; j < nwant; j++)
			if (!strcmp(h[i].name, want[j].name) && want[j].enabled && (h[i].x != want[j].x || h[i].y != want[j].y))
				return 0;
	return 1;
}

static void
answer(int result, void *data)
{
	applying = 0;
	/* the news of the change may come after the answer */
	dv_wroundtrip(wl);
	if (again) {
		again = 0;
		apply();
		return;
	}
	/* -1: the outputs changed as it was sent (one plugged in) */
	if ((result < 0 || (result > 0 && !inplace())) && retries++ < RETRIES) {
		apply();
		return;
	}
	retries = 0;
	if (applied)
		applied(result > 0);
}

static void
apply(void)
{
	if (applying) {
		again = 1;
		return;
	}
	applying = 1;
	if (!dv_wheadapply(wl, want, nwant, answer, NULL)) {
		applying = 0;
		if (applied)
			applied(0);
	}
}

/* what they are now, unless a change is still on its way */
static void
beginwant(void)
{
	const DvWhead *h;

	if (applying)
		return;
	nwant = dv_wheadlist(wl, &h);
	memcpy(want, h, nwant * sizeof *want);
}

static DvWhead *
wanted(const char *name)
{
	int i;

	for (i = 0; i < nwant; i++)
		if (!strcmp(want[i].name, name))
			return &want[i];
	return NULL;
}

static void
headsize(const DvWhead *h, int *w, int *hh)
{
	double k = h->scale > 0 ? h->scale : 1;
	int turned = h->transform & 1;

	*w = (int)((turned ? h->mode.h : h->mode.w) / k);
	*hh = (int)((turned ? h->mode.w : h->mode.h) / k);
}

static int
wantrects(Rect *r)
{
	int i, n = 0;

	for (i = 0; i < nwant && n < MAXDISP; i++)
		if (want[i].enabled) {
			g_strlcpy(r[n].name, want[i].name, sizeof r[n].name);
			r[n].x = want[i].x, r[n].y = want[i].y;
			headsize(&want[i], &r[n].w, &r[n].h);
			n++;
		}
	return n;
}

static void
wantplaces(const Rect *r, int n)
{
	DvWhead *h;
	int i;

	for (i = 0; i < n; i++)
		if ((h = wanted(r[i].name)))
			h->x = r[i].x, h->y = r[i].y;
}

/* A display at another mode, turn or scale, the others making room. */
static void
wantsize(DvWhead *h, DvWmode mode, int transform, double scale)
{
	Rect r[MAXDISP];
	int n = wantrects(r), w, hh;

	h->mode = mode;
	h->transform = transform;
	h->scale = scale;
	headsize(h, &w, &hh);
	resizeplace(r, n, h->name, w, hh);
	wantplaces(r, n);
}

/* ------------------------------------------------------------------ keeping */

typedef struct {
	char key[192];
	DvWmode mode;
	int transform, x, y;
	double scale;
} Kept;

typedef struct {
	Kept k[DV_MAXHEADS];
	int n;
} Set;

static Set sets[MAXSETS];
static int nsets;

static char *
keptpath(void)
{
	return g_build_filename(g_get_user_state_dir(), "scionux", "displays-wayland", NULL);
}

/* the shared scale; 0 when there's none */
static double
sharedscale(void)
{
	char *path = g_build_filename(g_get_user_state_dir(), "scionux", "scale", NULL), *s = NULL;
	int v = 0;

	if (g_file_get_contents(path, &s, NULL, NULL))
		v = atoi(s);
	g_free(s);
	g_free(path);
	return v >= 100 && v <= 400 ? v / 100.0 : 0;
}

static void
keepscale(double scale)
{
	char *path = g_build_filename(g_get_user_state_dir(), "scionux", "scale", NULL);
	char *dir = g_path_get_dirname(path), *s = g_strdup_printf("%d\n", (int)lround(scale * 100));

	if (scale >= 1 && scale <= 4 && fabs(scale - sharedscale()) >= 0.005) {
		g_mkdir_with_parents(dir, 0755);
		g_file_set_contents(path, s, -1, NULL);
	}
	g_free(s);
	g_free(dir);
	g_free(path);
}

/* Which display it is: a monitor by its maker, model and serial number,
 * since its connector's name is whatever it's plugged into. Two that say the
 * same are told apart by the name. */
static void
keyof(const DvWhead *h, int n, int i, char *out, size_t size)
{
	int j, same = 0;

	if (isbuiltin(h[i].name) || (!*h[i].model && !*h[i].serial)) {
		g_strlcpy(out, h[i].name, size);
		return;
	}
	for (j = 0; j < n; j++)
		same += !strcmp(h[j].make, h[i].make) && !strcmp(h[j].model, h[i].model) &&
		        !strcmp(h[j].serial, h[i].serial);
	snprintf(out, size, "%s|%s|%s%s%s", h[i].make, h[i].model, h[i].serial, same > 1 ? "|" : "",
	         same > 1 ? h[i].name : "");
	g_strdelimit(out, "\t\n", ' ');
}

static void
readkept(void)
{
	char *path = keptpath(), *text = NULL, **lines;
	int i, open = 0;

	nsets = 0;
	if (g_file_get_contents(path, &text, NULL, NULL)) {
		lines = g_strsplit(text, "\n", -1);
		for (i = 0; lines[i]; i++) {
			char **f = g_strsplit(lines[i], "\t", -1);
			Kept k = { 0 };

			if (!*lines[i]) {
				open = 0;
			} else if (g_strv_length(f) == 6 && sscanf(f[1], "%dx%d", &k.mode.w, &k.mode.h) == 2 &&
			           sscanf(f[5], "%d,%d", &k.x, &k.y) == 2) {
				g_strlcpy(k.key, f[0], sizeof k.key);
				k.mode.mhz = atoi(f[2]);
				k.transform = atoi(f[3]) & 7;
				k.scale = g_ascii_strtod(f[4], NULL);
				if (!open && nsets < MAXSETS) {
					open = 1;
					sets[nsets++].n = 0;
				}
				if (open && sets[nsets - 1].n < DV_MAXHEADS && k.scale >= 0.5 && k.scale <= 8)
					sets[nsets - 1].k[sets[nsets - 1].n++] = k;
			}
			g_strfreev(f);
		}
		g_strfreev(lines);
		g_free(text);
	}
	g_free(path);
}

static const Kept *
keptin(const Set *s, const char *key)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (!strcmp(s->k[i].key, key))
			return &s->k[i];
	return NULL;
}

static int
sameset(const Set *s, const DvWhead *h, int n)
{
	char key[192];
	int i;

	if (s->n != n)
		return 0;
	for (i = 0; i < n; i++) {
		keyof(h, n, i, key, sizeof key);
		if (!keptin(s, key))
			return 0;
	}
	return 1;
}

static int
allon(const DvWhead *h, int n)
{
	int i;

	for (i = 0; i < n; i++)
		if (!h[i].enabled || h[i].mode.w <= 0)
			return 0;
	return n > 0;
}

/* The displays as they are now, first in the file, in place of what was kept
 * for the same set. */
static void
save(void)
{
	const DvWhead *h;
	char *path = keptpath(), *dir = g_path_get_dirname(path), key[192], num[G_ASCII_DTOSTR_BUF_SIZE];
	GString *s = g_string_new(NULL);
	int i, j, n = dv_wheadlist(wl, &h), kept = 1;

	if (allon(h, n)) {
		for (i = 0; i < n; i++) {
			keyof(h, n, i, key, sizeof key);
			g_string_append_printf(s, "%s\t%dx%d\t%d\t%d\t%s\t%d,%d\n", key, h[i].mode.w, h[i].mode.h, h[i].mode.mhz,
			                       h[i].transform, g_ascii_formatd(num, sizeof num, "%.4f", h[i].scale), h[i].x, h[i].y);
		}
		readkept();
		for (i = 0; i < nsets && kept < MAXSETS; i++) {
			if (sameset(&sets[i], h, n))
				continue;
			g_string_append_c(s, '\n');
			kept++;
			for (j = 0; j < sets[i].n; j++) {
				const Kept *k = &sets[i].k[j];

				g_string_append_printf(s, "%s\t%dx%d\t%d\t%d\t%s\t%d,%d\n", k->key, k->mode.w, k->mode.h, k->mode.mhz,
				                       k->transform, g_ascii_formatd(num, sizeof num, "%.4f", k->scale), k->x, k->y);
			}
		}
		g_mkdir_with_parents(dir, 0755);
		g_file_set_contents(path, s->str, s->len, NULL);
		for (i = 0; i < n; i++)
			if (isbuiltin(h[i].name))
				keepscale(h[i].scale);
	}
	g_string_free(s, TRUE);
	g_free(dir);
	g_free(path);
}

/* A mode kept, if the display still offers it (or lists none to check). */
static int
offers(const DvWhead *h, const DvWmode *m)
{
	int i;

	for (i = 0; i < h->nmodes; i++)
		if (h->modes[i].w == m->w && h->modes[i].h == m->h && h->modes[i].mhz == m->mhz)
			return 1;
	return !h->nmodes && h->mode.w == m->w && h->mode.h == m->h;
}

static int
samehead(const DvWhead *a, const DvWhead *b)
{
	return a->x == b->x && a->y == b->y && a->transform == b->transform && fabs(a->scale - b->scale) < 0.005 &&
	       a->mode.w == b->mode.w && a->mode.h == b->mode.h && a->mode.mhz == b->mode.mhz;
}

/* want as it was kept for the displays connected; 0 when that's how they
 * are already. */
static int
wantkept(void)
{
	const DvWhead *h;
	int i, s, whole = -1, changes = 0;

	beginwant();
	if (!allon(want, nwant))
		return 0;
	readkept();
	for (s = 0; s < nsets && whole < 0; s++)
		if (sameset(&sets[s], want, nwant))
			whole = s;
	for (i = 0; i < nwant; i++) {
		char key[192];
		const Kept *k = NULL;
		double scale;

		keyof(want, nwant, i, key, sizeof key);
		for (s = whole < 0 ? 0 : whole; s < (whole < 0 ? nsets : whole + 1) && !k; s++)
			k = keptin(&sets[s], key);
		if (!k)
			continue;
		scale = isbuiltin(want[i].name) && sharedscale() > 0 ? sharedscale() : k->scale;
		wantsize(&want[i], offers(&want[i], &k->mode) ? k->mode : want[i].mode, k->transform, scale);
	}
	for (i = 0; whole >= 0 && i < nwant; i++) {
		char key[192];
		const Kept *k;

		keyof(want, nwant, i, key, sizeof key);
		if ((k = keptin(&sets[whole], key)))
			want[i].x = k->x, want[i].y = k->y;
	}
	dv_wheadlist(wl, &h);
	for (i = 0; i < nwant; i++)
		changes += !samehead(&want[i], &h[i]);
	return changes;
}

int
restoredisplays(void *display)
{
	int i;

	wl = display;
	if (!dv_wheads(wl, NULL, NULL)) {
		fputs("sxn-display: the compositor doesn't let displays be set\n", stderr);
		return 1;
	}
	if (wantkept())
		apply();
	/* dwl answers at once; its answer may ask once more */
	for (i = 0; i < 2 * RETRIES && applying; i++)
		dv_wroundtrip(wl);
	return 0;
}

/* the displays connected, to tell when one comes or goes */
static char *connected;

static void
plugged(void *data)
{
	const DvWhead *h;
	GString *s = g_string_new(NULL);
	int i, n = dv_wheadlist(wl, &h);

	for (i = 0; i < n; i++)
		g_string_append_printf(s, "%s %s %s %s\n", h[i].name, h[i].make, h[i].model, h[i].serial);
	/* Only a display coming or going matters, and while one is off (the
	 * idle screen) it waits, since setting them would turn it on. */
	if ((!connected || strcmp(connected, s->str)) && allon(h, n) && !applying) {
		g_free(connected);
		connected = g_string_free(s, FALSE);
		if (wantkept())
			apply();
		return;
	}
	g_string_free(s, TRUE);
}

/* one that came meanwhile */
static void
keptset(int ok)
{
	plugged(NULL);
}

int
keepdisplays(void *display)
{
	wl = display;
	applied = keptset;
	if (dv_runlock("display") < 0)
		return 0; /* one a session */
	if (!dv_wheads(wl, plugged, NULL)) {
		fputs("sxn-display: the compositor doesn't let displays be set\n", stderr);
		return 1;
	}
	dv_wwatch(wl);
	plugged(NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

/* --------------------------------------------------------------- the backend */

static void
changed(void *data)
{
	if (applying)
		return; /* the answer reads it all */
	readall();
	dschanged();
}

static void
set(int ok)
{
	readall();
	if (ok)
		save();
	dsdone(ok ? NULL : "Couldn't change the display");
}

static int
start(void *display)
{
	wl = display;
	backlightfind();
	ds.nomirror = 1;
	if (!dv_wheads(wl, changed, NULL))
		return 0;
	applied = set;
	readall();
	return 1;
}

static void
event(void *ev)
{
}

static void
brightset(GPid pid, gint status, gpointer data)
{
	g_spawn_close_pid(pid);
}

static void
setbrightness(const char *name, int percent)
{
	char **argv = backlightcommand(percent);
	GPid pid;
	int i;

	for (i = 0; i < ds.n; i++)
		if (!strcmp(ds.d[i].name, name))
			ds.d[i].brightness = percent;
	if (g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL,
	                  NULL, NULL, &pid, NULL))
		g_child_watch_add(pid, brightset, NULL);
	g_strfreev(argv);
}

static void
settextsize(int px)
{
}

static void
setmode(const char *name, unsigned long mode)
{
	DvWhead *h;
	int i;

	beginwant();
	h = wanted(name);
	for (i = 0; h && i < ds.n; i++) {
		Disp *d = &ds.d[i];
		const DispMode *m = &d->modes[mode - 1];

		if (strcmp(d->name, name) || mode < 1 || mode > (unsigned long)d->nmodes)
			continue;
		wantsize(h, (DvWmode){ m->w, m->h, (int)round(m->rate * 1000), 0 }, h->transform, scalefor(d, m->w, m->h));
	}
	apply();
}

static void
setrotation(const char *name, int quarter)
{
	DvWhead *h;

	beginwant();
	if ((h = wanted(name)))
		wantsize(h, h->mode, (h->transform & 4) | (quarter & 3), h->scale);
	apply();
}

static void
setscale(const char *name, double scale)
{
	DvWhead *h;

	beginwant();
	if ((h = wanted(name)))
		wantsize(h, h->mode, h->transform, scale);
	apply();
}

static void
setmirror(int on)
{
}

static void
setlayout(const Rect *rects, int n)
{
	beginwant();
	wantplaces(rects, n);
	apply();
}

const Backend wlr = { .start = start, .event = event, .setbrightness = setbrightness, .settextsize = settextsize,
	.setmode = setmode, .setrotation = setrotation, .setmirror = setmirror, .setlayout = setlayout,
	.setscale = setscale, .setnight = setnight };
