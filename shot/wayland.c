/*
 * sxn-shot under dwl: a surface over the output with the hint and the bar on
 * it, and on that the dark round the box and its outline as layers, a pixel
 * each that the compositor stretches, so a drag draws nothing here. The box
 * itself stays see-through; while a long page is scrolled it takes no input
 * either, so the pointer over it is the page's. grim takes the pictures. The
 * wheel is a virtual pointer's: from where the pointer is on the dark part it
 * goes to the box, turns and comes back; if it isn't there it's in the box.
 */
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "shot.h"
#include "config.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

enum { Top, Bottom, Left, Right, Dims = 4 };   /* the dark, then the outline, in this order */

static DvWl *wl;
static DvWsurface *surf, *layers[8];
static int sw, sh, stale = 1;
static int ox, oy;                 /* the output's corner in the layout, for grim */
static int outside;                /* the pointer is on our surface */
static double px, py;

/* the virtual pointer's own connection */
static struct wl_display *vdpy;
static struct zwlr_virtual_pointer_manager_v1 *vmgr;
static struct wl_seat *vseat;
static struct zwlr_virtual_pointer_v1 *vptr;

static void
global(void *d, struct wl_registry *r, uint32_t id, const char *iface, uint32_t v)
{
	if (!strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name))
		vmgr = wl_registry_bind(r, id, &zwlr_virtual_pointer_manager_v1_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name))
		vseat = wl_registry_bind(r, id, &wl_seat_interface, 1);
}

static void
globalgone(void *d, struct wl_registry *r, uint32_t id)
{
}

static uint32_t
stamp(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void
nudge(double dx, double dy)
{
	zwlr_virtual_pointer_v1_motion(vptr, stamp(), wl_fixed_from_double(dx), wl_fixed_from_double(dy));
	zwlr_virtual_pointer_v1_frame(vptr);
	/* dwl finds what's under the pointer before it moves: once more, in place */
	zwlr_virtual_pointer_v1_motion(vptr, stamp(), 0, 0);
	zwlr_virtual_pointer_v1_frame(vptr);
}

static void
wwheel(int n)
{
	static const struct wl_registry_listener listener = { global, globalgone };
	double dx = box.x + box.w / 2.0 - px, dy = box.y + box.h / 2.0 - py;
	int there = !outside, i;

	if (!vptr) {
		if (!vdpy && (vdpy = wl_display_connect(NULL))) {
			wl_registry_add_listener(wl_display_get_registry(vdpy), &listener, NULL);
			wl_display_roundtrip(vdpy);
		}
		if (!vmgr || !vseat)
			return;
		vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(vmgr, vseat);
		wl_display_roundtrip(vdpy);
	}
	if (!there)
		nudge(dx, dy);
	for (i = 0; i < abs(n); i++) {
		zwlr_virtual_pointer_v1_axis_discrete(vptr, stamp(), WL_POINTER_AXIS_VERTICAL_SCROLL,
			wl_fixed_from_int(n < 0 ? -15 : 15), n < 0 ? -1 : 1);
		zwlr_virtual_pointer_v1_frame(vptr);
	}
	if (!there)
		nudge(-dx, -dy);
	wl_display_roundtrip(vdpy);
}

/* grim's picture of a part of the layout, as it is on the screen. */
static uint32_t *
wgrab(Box b, int *w, int *h)
{
	char cmd[128];
	unsigned char rgb[3 * 4096];
	uint32_t *out = NULL;
	size_t n = 0, all, got, i;
	int max;
	FILE *f;

	if (phase == Choosing) {   /* our own surface off the screen first */
		dv_wdestroy(surf);
		surf = NULL;
		dv_wroundtrip(wl);
		usleep(60000);
	}
	snprintf(cmd, sizeof cmd, "grim -t ppm -g '%d,%d %dx%d' -", b.x + ox, b.y + oy, b.w, b.h);
	if (!(f = popen(cmd, "r")))
		return NULL;
	if (fscanf(f, "P6 %d %d %d", w, h, &max) == 3 && max == 255 && fgetc(f) != EOF
			&& *w > 0 && *h > 0 && (out = malloc(sizeof *out * *w * *h))) {
		for (all = (size_t)*w * *h; n < all; n += got) {
			got = fread(rgb, 3, all - n < 4096 ? all - n : 4096, f);
			if (!got)
				break;
			for (i = 0; i < got; i++)
				out[n + i] = (uint32_t)rgb[3 * i] << 16 | rgb[3 * i + 1] << 8 | rgb[3 * i + 2];
		}
		if (n < all) {
			free(out);
			out = NULL;
		}
	}
	pclose(f);
	return out;
}

static void
fill(DvWsurface *s, const double c[3], double alpha)
{
	cairo_surface_t *out = s ? dv_wsubbuffer(s, 1, 1) : NULL;
	cairo_t *cr;

	if (!out)
		return;
	cr = cairo_create(out);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	dv_rgba(cr, c, alpha);
	cairo_paint(cr);
	cairo_destroy(cr);
}

static void
put(DvWsurface *s, int x, int y, int w, int h)
{
	if (s)
		dv_wsubplace(s, w > 0 && h > 0 ? x : -30000, y, w > 0 ? w : 1, h > 0 ? h : 1, NULL, 1);
}

static void
wshow(void)
{
	static const double black[3] = { 0, 0, 0 };
	static int hinted = -1;
	Box b = box;
	cairo_surface_t *out;
	cairo_t *cr;
	int i, e = edgew, w, h, want;

	if (!surf || !sw)
		return;
	if (!layers[0])
		for (i = 0; i < 8; i++) {
			if (!(layers[i] = dv_wsub(surf)))
				break;
			fill(layers[i], i < Dims ? black : theme.accent, i < Dims ? dimness : 1);
		}
	/* the surface itself only when what's written on it changes */
	want = phase == Scrolling ? -2 : box.w ? 2 : longpage;
	if (want != hinted || stale || phase == Scrolling) {
		if (!(out = dv_wbuffer(surf)))
			return;
		cr = cairo_create(out);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		if (phase == Scrolling) {
			cairo_translate(cr, barbox.x, barbox.y);
			drawbar(cr);
		} else if (!box.w) {
			hintsize(&w, &h);
			cairo_translate(cr, (sw - w) / 2, 48);
			drawhint(cr);
		}
		cairo_destroy(cr);
		hinted = want;
		stale = 0;
	}
	/* no box: all of it dark but the rows the hint is on would hide it, so the
	 * dark goes round the hint */
	if (!b.w) {
		hintsize(&w, &h);
		b = (Box){ (sw - w) / 2, 48, w, h };
		e = 0;
	}
	/* At 1.5 the box's edge can fall inside a pixel, where the outline would
	 * show in the pictures: clear of it by one while they are taken. */
	if (phase == Scrolling && dv_wscale(surf) != floor(dv_wscale(surf)))
		b = (Box){ b.x - 1, b.y - 1, b.w + 2, b.h + 2 };
	put(layers[Top], 0, 0, sw, b.y);
	put(layers[Bottom], 0, b.y + b.h, sw, sh - b.y - b.h);
	put(layers[Left], 0, b.y, b.x, b.h);
	put(layers[Right], b.x + b.w, b.y, sw - b.x - b.w, b.h);
	put(layers[Dims + Top], b.x - e, b.y - e, e ? b.w + 2 * e : 0, e);
	put(layers[Dims + Bottom], b.x - e, b.y + b.h, e ? b.w + 2 * e : 0, e);
	put(layers[Dims + Left], b.x - e, b.y, e, b.h);
	put(layers[Dims + Right], b.x + b.w, b.y, e, b.h);
	if (phase == Scrolling)   /* the bar is on the surface under them: the dark leaves it out */
		put(layers[barbox.y > box.y ? Bottom : Top], -30000, 0, 1, 1);
	dv_wframe(surf);
	dv_wflush(wl);
}

static void
wscrolling(void)
{
	int r[16] = { 0, 0, sw, box.y, 0, box.y + box.h, sw, sh - box.y - box.h,
		0, box.y, box.x, box.h, box.x + box.w, box.y, sw - box.x - box.w, box.h };

	dv_wregion(surf, r, 4);
	dv_wcursor(surf, DV_WCURSORDEFAULT);
	stale = 1;
}

static void
configure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h) {
		finish(1);   /* its output went away */
		return;
	}
	sw = w;
	sh = h;
	area = (Box){ 0, 0, w, h };
	stale = 1;
	wshow();
}

static void
input(const DvWinput *e, void *data)
{
	int x = (int)floor(e->x), y = (int)floor(e->y);

	switch (e->type) {
	case DV_WENTER:
	case DV_WMOTION:
		outside = 1;
		px = e->x;
		py = e->y;
		dragged(x, y);
		break;
	case DV_WLEAVE:
		outside = 0;
		break;
	case DV_WPRESS:
		pressed(x, y, e->button);
		break;
	case DV_WRELEASE:
		if (e->button == 1)
			released(x, y);
		break;
	case DV_WKEY:
		switch (e->sym) {
		case XKB_KEY_Escape: case XKB_KEY_q: key(KeyCancel); break;
		case XKB_KEY_Return: case XKB_KEY_KP_Enter: key(KeyDone); break;
		case XKB_KEY_s: case XKB_KEY_S: key(KeyLong); break;
		case XKB_KEY_a: case XKB_KEY_space: key(KeyAuto); break;
		}
		break;
	}
}

static int
wwait(int ms)
{
	return dv_wpoll(wl, NULL, 0, ms);
}

static void
wclose(void)
{
	if (vptr)
		zwlr_virtual_pointer_v1_destroy(vptr);
	if (vdpy)
		wl_display_disconnect(vdpy);
	if (surf)
		dv_wdestroy(surf);
	dv_wclose(wl);
}

/* Where the focused output is in the layout: dwl's snapshot says. */
static void
origin(void)
{
	char text[8192], *line;
	int fd = dv_runwatch(), i;

	dv_runsend("request", "windows");
	for (i = 0; i < 10; i++) {
		struct pollfd p = { fd, POLLIN, 0 };

		if (fd < 0 || poll(&p, 1, 50) <= 0 || dv_runchanged(fd, "windows"))
			break;
	}
	if (dv_runread("windows", text, sizeof text) > 0 && (line = strstr(text, "\nmonitor ")))
		sscanf(line, "\nmonitor %d %d", &ox, &oy);
	if (fd >= 0)
		close(fd);
}

int
wopen(Host *s)
{
	if (!(wl = dv_wopen())) {
		fputs("sxn-shot: can't open the Wayland display\n", stderr);
		return 0;
	}
	origin();
	dv_winput(wl, input, NULL);
	surf = dv_wpanel(wl, "sxn-shot", configure, NULL);
	if (!surf)
		return 0;
	dv_wcursor(surf, DV_WCURSORCROSS);
	*s = (Host){ .k = 1, .beat = wbeat, .show = wshow, .scrolling = wscrolling, .grab = wgrab,
		.wheel = wwheel, .wait = wwait, .close = wclose };
	return 1;
}
