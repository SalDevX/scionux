/* The display panel on the real X server: XRandR for the displays, read
 * again when RandR says something changed, and changed through the xrandr
 * command; the built-in
 * display's backlight from sysfs, set with brightnessctl; the session's scale
 * (the root's _SXN_SCALE), set with sxn-dwm-scale, in place of the built-in
 * screen's resolution, which stays its own: changing mode blanks it for over
 * a second, and a smaller one is blurred; the text size as
 * Xft.dpi in the X resources (xrdb), which GTK, Qt, Chromium, Electron and
 * Alacritty read as they start, kept in ~/.local/state/scionux/text-size for
 * the next login. What xrandr changes is kept in ~/.local/state/scionux/displays
 * for the next login too. */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../lib/scionux.h"
#include "disp.h"

static Display *dpy;
static Window root;
static int rrevent, rrerror;
static int scaled;        /* the dwm running follows the scale */
static guint readid;

/* the commands waiting, one running at a time */
static GQueue queue = G_QUEUE_INIT;
static GPid running;

/* ------------------------------------------------------------------ reading */

static char *
textsizepath(void)
{
	return g_build_filename(g_get_user_state_dir(), "scionux", "text-size", NULL);
}

static void
edid(RROutput o, Disp *d)
{
	Atom prop = XInternAtom(dpy, "EDID", True), type;
	unsigned char *data = NULL;
	unsigned long n, after;
	int format, i, j;

	if (prop == None || XRRGetOutputProperty(dpy, o, prop, 0, 128, False, False, AnyPropertyType, &type, &format,
	                                         &n, &after, &data) != Success)
		return;
	if (n >= 128 && format == 8) {
		/* the maker's three letters, five bits each */
		d->make[0] = '@' + ((data[8] >> 2) & 0x1f);
		d->make[1] = '@' + (((data[8] & 3) << 3) | (data[9] >> 5));
		d->make[2] = '@' + (data[9] & 0x1f);
		d->make[3] = '\0';
		/* the monitor's name, in one of the four descriptors */
		for (i = 54; i + 18 <= 126; i += 18)
			if (!data[i] && !data[i + 1] && !data[i + 2] && data[i + 3] == 0xfc) {
				for (j = 0; j < 13 && data[i + 5 + j] != '\n' && data[i + 5 + j]; j++)
					d->model[j] = data[i + 5 + j];
				d->model[j] = '\0';
				g_strstrip(d->model);
			}
	}
	XFree(data);
}

/* Whether the window manager says it follows the scale: one started before
 * it did would stay as it is while everything else grew, so the panel offers
 * resolutions, as it used to, until the next login. */
static int
followsscale(void)
{
	Atom want = XInternAtom(dpy, "_SXN_SCALE", False), type;
	unsigned long n, after, i;
	unsigned char *data = NULL;
	int format, found = 0;

	if (XGetWindowProperty(dpy, root, XInternAtom(dpy, "_NET_SUPPORTED", False), 0, 1024, False, XA_ATOM, &type,
	                       &format, &n, &after, &data) != Success || !data)
		return 0;
	for (i = 0; format == 32 && i < n && !found; i++)
		found = ((Atom *)data)[i] == want;
	XFree(data);
	return found;
}

/* A display's own resolution: its largest mode, at the rate nearest the
 * current one. */
static const DispMode *
native(const Disp *d)
{
	const DispMode *best = NULL;
	int i;

	for (i = 0; i < d->nmodes; i++) {
		const DispMode *m = &d->modes[i];
		long more = best ? (long)m->w * m->h - (long)best->w * best->h : 1;

		if (more > 0 || (more == 0 && fabs(m->rate - d->rate) < fabs(best->rate - d->rate)))
			best = m;
	}
	return best;
}

static double
moderate(const XRRModeInfo *m)
{
	double v = m->vTotal;

	if (m->modeFlags & RR_DoubleScan)
		v *= 2;
	if (m->modeFlags & RR_Interlace)
		v /= 2;
	return m->hTotal && v ? m->dotClock / (m->hTotal * v) : 0;
}

static XRRModeInfo *
findmode(XRRScreenResources *res, RRMode id)
{
	int i;

	for (i = 0; i < res->nmode; i++)
		if (res->modes[i].id == id)
			return &res->modes[i];
	return NULL;
}

static void
readall(void)
{
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(dpy, root);
	RROutput primary = XRRGetOutputPrimary(dpy, root);
	int i, j, builtin = -1;

	ds.n = 0;
	for (i = 0; res && i < res->noutput && ds.n < MAXDISP; i++) {
		XRROutputInfo *oi = XRRGetOutputInfo(dpy, res, res->outputs[i]);
		Disp *d = &ds.d[ds.n];

		if (!oi || oi->connection != RR_Connected) {
			if (oi)
				XRRFreeOutputInfo(oi);
			continue;
		}
		memset(d, 0, sizeof *d);
		snprintf(d->name, sizeof d->name, "%s", oi->name);
		d->builtin = !strncmp(d->name, "eDP", 3) || !strncmp(d->name, "LVDS", 4) || !strncmp(d->name, "DSI", 3);
		d->primary = res->outputs[i] == primary;
		d->mmw = oi->mm_width, d->mmh = oi->mm_height;
		d->brightness = -1;
		for (j = 0; j < oi->nmode && d->nmodes < MAXMODES; j++) {
			XRRModeInfo *m = findmode(res, oi->modes[j]);

			if (m)
				d->modes[d->nmodes++] = (DispMode){ m->id, m->width, m->height, moderate(m) };
		}
		if (oi->crtc) {
			XRRCrtcInfo *ci = XRRGetCrtcInfo(dpy, res, oi->crtc);
			XRRModeInfo *m = ci ? findmode(res, ci->mode) : NULL;

			if (ci && m) {
				Rotation r = ci->rotation & 0xf;

				d->enabled = 1;
				d->x = ci->x, d->y = ci->y;
				d->w = m->width, d->h = m->height;
				d->rate = moderate(m);
				d->rotation = r == RR_Rotate_90 ? 1 : r == RR_Rotate_180 ? 2 : r == RR_Rotate_270 ? 3 : 0;
				/* The built-in screen's size is the crtc's place on the
				 * screen, before rotation: a --scale-from left from before
				 * makes it differ from the mode. */
				if (d->builtin) {
					d->w = d->rotation & 1 ? (int)ci->height : (int)ci->width;
					d->h = d->rotation & 1 ? (int)ci->width : (int)ci->height;
				}
			}
			if (ci)
				XRRFreeCrtcInfo(ci);
		}
		edid(res->outputs[i], d);
		if (d->builtin) {
			d->brightness = backlight();
			d->scale = scaled ? dv_xscale(dpy) : 0;
			if (builtin < 0)
				builtin = ds.n;
		}
		ds.n++;
		XRRFreeOutputInfo(oi);
	}
	if (res)
		XRRFreeScreenResources(res);
	/* an outside display at the built-in one's place shows a copy of it */
	for (i = 0; builtin >= 0 && i < ds.n; i++)
		if (i != builtin && ds.d[i].enabled && ds.d[builtin].enabled && ds.d[i].x == ds.d[builtin].x &&
		    ds.d[i].y == ds.d[builtin].y)
			snprintf(ds.d[i].mirrorof, sizeof ds.d[i].mirrorof, "%s", ds.d[builtin].name);
}

static void
readtextsize(void)
{
	char *path = textsizepath();
	int px = readint(path);

	ds.textpx = px >= 9 && px <= 20 ? px : 12;
	g_free(path);
}

static gboolean
readnow(gpointer data)
{
	readid = 0;
	readall();
	dschanged();
	return G_SOURCE_REMOVE;
}

/* RandR's events come in bursts (each output and crtc of one change): read
 * them once, when the loop is idle. */
static void
event(void *ev)
{
	XEvent *e = ev;

	if (e->type != rrevent + RRScreenChangeNotify && e->type != rrevent + RRNotify)
		return;
	if (e->type == rrevent + RRScreenChangeNotify)
		XRRUpdateConfiguration(e);
	if (!readid)
		readid = g_idle_add(readnow, NULL);
}

/* ----------------------------------------------------------------- commands */

static void runnext(void);

/* Each display's mode, rotation and place, for sxn-dwm-session to put
 * back at the next login:
 * "<output> <w>x<h> <rate> <rotation> <x> <y>" a line. A copy isn't kept:
 * it follows what it copies. */
static void
save(void)
{
	static const char *turns[] = { "normal", "left", "inverted", "right" };
	char *path = g_build_filename(g_get_user_state_dir(), "scionux", "displays", NULL), *dir = g_path_get_dirname(path);
	GString *s = g_string_new(NULL);
	int i;

	for (i = 0; i < ds.n; i++) {
		Disp *d = &ds.d[i];

		if (d->enabled && !*d->mirrorof)
			g_string_append_printf(s, "%s %dx%d %.2f %s %d %d\n", d->name, d->w, d->h, d->rate, turns[d->rotation & 3],
			                       d->x, d->y);
	}
	g_mkdir_with_parents(dir, 0755);
	g_file_set_contents(path, s->str, s->len, NULL);
	g_string_free(s, TRUE);
	g_free(dir);
	g_free(path);
}

/* feh draws the wallpaper once, at the screen's size then: after the screen
 * grows or shrinks it is drawn again, or it would stay cut or tiled. */
static void
rewallpaper(void)
{
	static unsigned int lastw, lasth;
	char *argv[] = { "sxn-background", "restore", NULL };
	Window r;
	int x, y;
	unsigned int w, h, b, depth;

	if (!XGetGeometry(dpy, root, &r, &x, &y, &w, &h, &b, &depth) || (w == lastw && h == lasth))
		return;
	if (lastw)
		g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
		              NULL, NULL, NULL, NULL);
	lastw = w;
	lasth = h;
}

static void
exited(GPid pid, gint status, gpointer data)
{
	GError *err = NULL;
	int ok = g_spawn_check_wait_status(status, &err);

	g_spawn_close_pid(pid);
	running = 0;
	g_clear_error(&err);
	runnext();
	if (!running && g_queue_is_empty(&queue)) {
		readall();
		if (data) {
			save();
			rewallpaper();
		}
		dsdone(ok ? NULL : "Couldn't change the display");
	}
}

static void
runnext(void)
{
	char **argv;
	GError *err = NULL;

	if (running || !(argv = g_queue_pop_head(&queue)))
		return;
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL,
	                   NULL, NULL, &running, &err)) {
		g_clear_error(&err);
		running = 0;
	} else {
		g_child_watch_add(running, exited, GINT_TO_POINTER(!strcmp(argv[0], "xrandr") || !strcmp(argv[0], "sxn-dwm-scale")));
	}
	g_strfreev(argv);
	if (!running)
		runnext();
}

/* argv as a NULL-ended list of strings, queued */
static void
run(GPtrArray *a)
{
	g_ptr_array_add(a, NULL);
	g_queue_push_tail(&queue, g_ptr_array_free(a, FALSE));
	runnext();
}

static GPtrArray *
xrandr(void)
{
	GPtrArray *a = g_ptr_array_new();

	g_ptr_array_add(a, g_strdup("xrandr"));
	return a;
}

static void
add(GPtrArray *a, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	g_ptr_array_add(a, g_strdup_vprintf(fmt, ap));
	va_end(ap);
}

/* --------------------------------------------------------------- the backend */

static int
start(void *display)
{
	dpy = display;
	root = DefaultRootWindow(dpy);
	backlightfind();
	readtextsize();
	ds.onescale = scaled = followsscale();
	if (!XRRQueryExtension(dpy, &rrevent, &rrerror))
		return 0;
	XRRSelectInput(dpy, root, RRScreenChangeNotifyMask | RROutputChangeNotifyMask | RRCrtcChangeNotifyMask);
	readall();
	rewallpaper(); /* the size the wallpaper was drawn at */
	return 1;
}

static void
setbrightness(const char *name, int percent)
{
	int i;

	for (i = 0; i < ds.n; i++)
		if (!strcmp(ds.d[i].name, name))
			ds.d[i].brightness = percent;
	g_queue_push_tail(&queue, backlightcommand(percent));
	runnext();
}

static void
settextsize(int px)
{
	char *path = textsizepath(), *dir = g_path_get_dirname(path), *text = g_strdup_printf("%d\n", px);
	char *argv[] = { "xrdb", "-merge", "-", NULL }, *line = g_strdup_printf("Xft.dpi: %d\n", (int)round(px * 8 * dv_xscale(dpy)));
	GPid pid;
	int in;

	long v = px;

	ds.textpx = px;
	/* the bar, the room dwm keeps for it and the panels follow at once */
	XChangeProperty(dpy, DefaultRootWindow(dpy), XInternAtom(dpy, "_SXN_TEXTSIZE", False),
		XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&v, 1);
	XFlush(dpy);
	g_mkdir_with_parents(dir, 0755);
	g_file_set_contents(path, text, -1, NULL);
	if (g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, &pid, &in, NULL, NULL, NULL)) {
		if (write(in, line, strlen(line)) < 0)
			perror("sxn-display: xrdb");
		close(in);
		g_spawn_close_pid(pid);
	}
	g_free(line);
	g_free(text);
	g_free(dir);
	g_free(path);
	dsdone(NULL);
}

/* The session's scale, for every display, and the built-in screen at its own
 * resolution if it isn't yet, the displays past it making room. */
static void
setscale(const char *name, double scale)
{
	const DispMode *m = NULL;
	Rect r[MAXDISP], now;
	GPtrArray *a;
	int i, n;

	for (i = 0; i < ds.n; i++) {
		Disp *d = &ds.d[i];

		if (strcmp(d->name, name) || !(m = native(d)) || (m->w == d->w && m->h == d->h))
			continue;
		n = layoutrects(r);
		now = logicalrect(&(Disp){ .w = m->w, .h = m->h, .rotation = d->rotation });
		resizeplace(r, n, name, now.w, now.h);
		a = xrandr();
		for (i = 0; i < n; i++) {
			add(a, "--output");
			add(a, "%s", r[i].name);
			if (!strcmp(r[i].name, name)) {
				add(a, "--mode");
				add(a, "0x%lx", m->id);
				add(a, "--scale");
				add(a, "1x1");
			}
			add(a, "--pos");
			add(a, "%dx%d", r[i].x, r[i].y);
		}
		run(a);
		break;
	}
	a = g_ptr_array_new();
	add(a, "sxn-dwm-scale");
	add(a, "set");
	add(a, "%d", (int)round(scale * 100));
	run(a);
}

/* Every display, the built-in one included, changes to the mode picked, with
 * no X scaling: X scaling the built-in screen (--scale-from) copied every
 * frame through a transform outside vsync, so video tore. --scale 1x1 clears
 * a scale left from before. */
static void
setmode(const char *name, unsigned long mode)
{
	GPtrArray *a = xrandr();
	const Disp *d = NULL;
	const DispMode *want = NULL;
	int i;

	for (i = 0; i < ds.n; i++)
		if (!strcmp(ds.d[i].name, name))
			d = &ds.d[i];
	for (i = 0; d && i < d->nmodes; i++)
		if (d->modes[i].id == mode)
			want = &d->modes[i];
	add(a, "--output");
	add(a, "%s", name);
	add(a, "--mode");
	add(a, "0x%lx", mode);
	if (d && d->builtin && want) {
		add(a, "--scale");
		add(a, "1x1");
	}
	run(a);
}

static void
setrotation(const char *name, int quarter)
{
	static const char *turns[] = { "normal", "left", "inverted", "right" };
	GPtrArray *a = xrandr();

	add(a, "--output");
	add(a, "%s", name);
	add(a, "--rotate");
	add(a, "%s", turns[quarter & 3]);
	run(a);
}

/* Mirroring shows the built-in display on every other one, scaled to fill
 * it (--scale-from);
 * extending puts each back at its own best mode, to the right. */
static void
setmirror(int on)
{
	GPtrArray *a = xrandr();
	Disp *b = NULL;
	int i;
	Rect r;

	for (i = 0; i < ds.n; i++)
		if (ds.d[i].builtin && ds.d[i].enabled)
			b = &ds.d[i];
	if (!b) {
		g_ptr_array_free(a, TRUE);
		return;
	}
	r = logicalrect(b);
	for (i = 0; i < ds.n; i++) {
		if (&ds.d[i] == b)
			continue;
		add(a, "--output");
		add(a, "%s", ds.d[i].name);
		add(a, "--auto");
		if (on) {
			add(a, "--same-as");
			add(a, "%s", b->name);
			add(a, "--scale-from");
			add(a, "%dx%d", r.w, r.h);
		} else {
			add(a, "--scale");
			add(a, "1x1");
			add(a, "--right-of");
			add(a, "%s", b->name);
		}
	}
	run(a);
}

static void
setlayout(const Rect *rects, int n)
{
	GPtrArray *a = xrandr();
	int i;

	for (i = 0; i < n; i++) {
		add(a, "--output");
		add(a, "%s", rects[i].name);
		add(a, "--pos");
		add(a, "%dx%d", rects[i].x, rects[i].y);
	}
	run(a);
}

const Backend xrr = { .start = start, .event = event, .setbrightness = setbrightness, .settextsize = settextsize,
	.setmode = setmode, .setrotation = setrotation, .setmirror = setmirror, .setlayout = setlayout,
	.setscale = setscale, .setnight = setnight };
