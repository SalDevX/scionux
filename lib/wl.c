/*
 * libscionux: the Wayland half, beside x11.c. The only part that knows about
 * Wayland; its header half has no Wayland types, so a program needs none of
 * Wayland's headers. What a program draws with cairo goes into shared-memory
 * buffers here, on layer-shell surfaces: the role an override-redirect
 * window has on X (the bar, the dock, notifications, the OSD, popups).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <glib.h>
#include <linux/input-event-codes.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "alpha-modifier-v1-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-output-management-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "scionux.h"

struct DvWl {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layershell;
	struct wp_cursor_shape_manager_v1 *shapes;
	struct ext_session_lock_manager_v1 *lockmanager;
	struct wp_viewporter *viewporter;
	struct wp_fractional_scale_manager_v1 *fractions;
	struct wl_subcompositor *subcompositor;
	struct wp_alpha_modifier_v1 *alphas;
	struct zxdg_output_manager_v1 *xdgoutputs;

	/* The outputs, as the registry names them. */
	struct {
		struct wl_output *output;
		struct zxdg_output_v1 *xdg;
		uint32_t name;
		int w, h;               /* its current mode, in pixels */
		int lw, lh;             /* its size in the compositor's units, turned */
		int scale, transform;   /* wl_output's: whole, 2 where it's really 1.5 */
	} outputs[16];
	int noutputs;
	DvWlock *lock;                  /* the session lock, while we hold one */

	/* The compositor's windows, bound only once dv_wtoplevels asks. */
	uint32_t toplevelname;
	struct ext_foreign_toplevel_list_v1 *toplevellist;
	struct Toplevel {
		struct ext_foreign_toplevel_handle_v1 *handle;
		DvWtoplevel now, next;  /* as last done, and as changing */
		int done;
	} *toplevels;
	int ntoplevels, toplevelcap;
	DvWtoplevel *toplevelview;      /* the done ones, for dv_wtoplevellist */
	void (*toplevelchanged)(void *data);
	void *topleveldata;

	/* The outputs' settings, bound only once dv_wheads asks. */
	uint32_t headsname, headsversion, headserial;
	struct zwlr_output_manager_v1 *headmanager;
	struct Head *heads[DV_MAXHEADS];
	int nheads;
	DvWhead headview[DV_MAXHEADS];  /* for dv_wheadlist */
	void (*headschanged)(void *data);
	void *headsdata;

	/* Window pictures, bound at the first dv_wcapture. */
	uint32_t sourcesname, copyname;
	struct ext_foreign_toplevel_image_capture_source_manager_v1 *sources;
	struct ext_image_copy_capture_manager_v1 *copier;
	DvWcapture *captures;
	int capturehold;

	/* The seat: one pointer and one keyboard, as dwl has. */
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct wp_cursor_shape_device_v1 *shapedevice;
	uint32_t enterserial;           /* the pointer's last enter, for a new shape */
	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	struct xkb_state *xkbstate;
	DvWsurface *pointerin;          /* the surface under the pointer */
	/* Key repeat, which a Wayland client does itself: the key held, and a
	 * timer at the compositor's delay and rate. */
	int repeatfd, rate, delay;
	uint32_t repeatcode;
	double px, py;
	void (*input)(const DvWinput *e, void *data);
	void *inputdata;
};

typedef struct {
	struct wl_buffer *buffer;
	cairo_surface_t *cairo;
	void *data;
	size_t size;
	int w, h, busy;         /* w and h in pixels: the surface's size times scale */
	double scale;
	int part[4];            /* dv_wbufferpart's rectangle last drawn here (all
	                           of it outside is clear); 0 wide when none */
} Buffer;

struct DvWsurface {
	DvWl *wl;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer;
	struct ext_session_lock_surface_v1 *locksurface;
	struct wl_output *output;       /* a lock surface's */
	struct wl_subsurface *sub;      /* a layer in another surface (dv_wsub) */
	struct wp_alpha_modifier_surface_v1 *alphamod;
	double alpha;                   /* as last set; 0 until it is */
	int placed[4], mapped;          /* a layer's place, and whether it has a picture */
	wl_fixed_t source[4];           /* and the part of the picture shown there */
	struct wl_callback *frame;      /* asked of the compositor: its next frame */
	int w, h, configured, closed;   /* w and h in the compositor's units */
	/* Drawn at the output's scale: buffers scale times the size, cairo's
	 * device scale making the programs' units the compositor's. The
	 * compositor's preferred scale (wl_compositor 6) when it says, else the
	 * largest of the outputs the surface is on, else of them all. A scale
	 * between two whole ones (1.5) comes in 120ths from fractional-scale;
	 * the buffer is then that many pixels, rounded, and a viewport says
	 * what size they make. */
	double scale;
	int prefscale, frac;
	struct wp_fractional_scale_v1 *fraction;
	struct wp_viewport *viewport;
	int viewed;             /* the viewport has a size set */
	struct wl_output *on[16];
	int non;
	int reqw, reqh;         /* asked for; w and h are what was configured */
	int cursor;             /* a DV_WCURSOR* shape */
	Buffer buf[2], *current;
	cairo_surface_t *part;  /* the rectangle handed out by dv_wbufferpart */
	int partrect[4], shown[4]; /* it, and the one last presented */
	void (*configure)(DvWsurface *s, int w, int h, void *data);
	void *data;
};

/* ----------------------------------------------------------- the globals */

static const struct wl_seat_listener seatlistener;

struct DvWlock {
	DvWl *wl;
	struct ext_session_lock_v1 *lock;
	int state;                      /* 0 asked, 1 locked, -1 refused or ended */
	DvWsurface *surfaces[16];
	int nsurfaces;
	void (*configure)(DvWsurface *s, int w, int h, void *data);
	void *data;
};

static void lockoutput(DvWlock *l, struct wl_output *output);
static void headsclose(DvWl *wl);

static int outputindex(DvWl *wl, struct wl_output *o);
static void rescaleall(DvWl *wl);

static void
outputgeometry(void *data, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t subpixel,
               const char *make, const char *model, int32_t transform)
{
	DvWl *wl = data;
	int i = outputindex(wl, o);

	if (i >= 0)
		wl->outputs[i].transform = transform;
}

static void
outputscale(void *data, struct wl_output *o, int32_t factor)
{
	DvWl *wl = data;
	int i = outputindex(wl, o);

	if (i >= 0 && factor > 0)
		wl->outputs[i].scale = factor;
}

static void
outputdone(void *data, struct wl_output *o)
{
	rescaleall(data);
}

static void outputname(void *data, struct wl_output *o, const char *name) {}
static void outputdescription(void *data, struct wl_output *o, const char *d) {}

static void
outputmode(void *data, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh)
{
	DvWl *wl = data;
	int i;

	if (!(flags & WL_OUTPUT_MODE_CURRENT))
		return;
	for (i = 0; i < wl->noutputs; i++)
		if (wl->outputs[i].output == o) {
			wl->outputs[i].w = w;
			wl->outputs[i].h = h;
		}
}

static const struct wl_output_listener outputlistener = {
	.geometry = outputgeometry, .mode = outputmode, .done = outputdone,
	.scale = outputscale, .name = outputname, .description = outputdescription,
};
static void lockforget(DvWlock *l, struct wl_output *output);

static void xdgposition(void *data, struct zxdg_output_v1 *x, int32_t px, int32_t py) {}

static void
xdgsize(void *data, struct zxdg_output_v1 *x, int32_t w, int32_t h)
{
	DvWl *wl = data;
	int i;

	for (i = 0; i < wl->noutputs; i++)
		if (wl->outputs[i].xdg == x)
			wl->outputs[i].lw = w, wl->outputs[i].lh = h;
}

static void xdgdone(void *data, struct zxdg_output_v1 *x) {}
static void xdgname(void *data, struct zxdg_output_v1 *x, const char *name) {}
static void xdgdescription(void *data, struct zxdg_output_v1 *x, const char *d) {}

static const struct zxdg_output_v1_listener xdglistener = {
	xdgposition, xdgsize, xdgdone, xdgname, xdgdescription,
};

/* An output's size in the compositor's units, which wl_output alone gives
 * only for whole scales; for those the registry named first once the manager
 * has come too. */
static void
xdgoutputs(DvWl *wl)
{
	int i;

	for (i = 0; wl->xdgoutputs && i < wl->noutputs; i++)
		if (!wl->outputs[i].xdg) {
			wl->outputs[i].xdg = zxdg_output_manager_v1_get_xdg_output(wl->xdgoutputs, wl->outputs[i].output);
			zxdg_output_v1_add_listener(wl->outputs[i].xdg, &xdglistener, wl);
		}
}

/* An output's size in the compositor's units. */
static void
outputunits(DvWl *wl, int i, int *w, int *h)
{
	int k = wl->outputs[i].scale > 0 ? wl->outputs[i].scale : 1, turned = wl->outputs[i].transform & 1;

	*w = wl->outputs[i].lw > 0 ? wl->outputs[i].lw : (turned ? wl->outputs[i].h : wl->outputs[i].w) / k;
	*h = wl->outputs[i].lh > 0 ? wl->outputs[i].lh : (turned ? wl->outputs[i].w : wl->outputs[i].h) / k;
}

/* Its scale: its pixels over that, to the nearest 120th. */
static double
outputscaleof(DvWl *wl, int i)
{
	int w, h, px = wl->outputs[i].transform & 1 ? wl->outputs[i].h : wl->outputs[i].w;

	outputunits(wl, i, &w, &h);
	return w > 0 && px > 0 ? round(120.0 * px / w) / 120 : wl->outputs[i].scale;
}

static void
global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
	DvWl *wl = data;

	if (!strcmp(interface, wl_compositor_interface.name))
		wl->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version < 6 ? version : 6);
	else if (!strcmp(interface, wl_shm_interface.name))
		wl->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (!strcmp(interface, zwlr_layer_shell_v1_interface.name))
		wl->layershell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
	else if (!strcmp(interface, wp_cursor_shape_manager_v1_interface.name))
		wl->shapes = wl_registry_bind(registry, name, &wp_cursor_shape_manager_v1_interface, 1);
	else if (!strcmp(interface, ext_foreign_toplevel_list_v1_interface.name))
		wl->toplevelname = name;
	else if (!strcmp(interface, zwlr_output_manager_v1_interface.name)) {
		wl->headsname = name;
		wl->headsversion = version < 4 ? version : 4;
	}
	else if (!strcmp(interface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name))
		wl->sourcesname = name;
	else if (!strcmp(interface, ext_image_copy_capture_manager_v1_interface.name))
		wl->copyname = name;
	else if (!strcmp(interface, ext_session_lock_manager_v1_interface.name))
		wl->lockmanager = wl_registry_bind(registry, name, &ext_session_lock_manager_v1_interface, 1);
	else if (!strcmp(interface, wp_viewporter_interface.name))
		wl->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
	else if (!strcmp(interface, wp_fractional_scale_manager_v1_interface.name))
		wl->fractions = wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
	else if (!strcmp(interface, wl_subcompositor_interface.name))
		wl->subcompositor = wl_registry_bind(registry, name, &wl_subcompositor_interface, 1);
	else if (!strcmp(interface, wp_alpha_modifier_v1_interface.name))
		wl->alphas = wl_registry_bind(registry, name, &wp_alpha_modifier_v1_interface, 1);
	else if (!strcmp(interface, zxdg_output_manager_v1_interface.name)) {
		wl->xdgoutputs = wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, version < 3 ? version : 3);
		xdgoutputs(wl);
	}
	else if (!strcmp(interface, wl_output_interface.name) && wl->noutputs < 16) {
		struct wl_output *o = wl_registry_bind(registry, name, &wl_output_interface, version < 4 ? version : 4);

		wl->outputs[wl->noutputs].output = o;
		wl->outputs[wl->noutputs].w = wl->outputs[wl->noutputs].h = 0;
		wl->outputs[wl->noutputs].lw = wl->outputs[wl->noutputs].lh = 0;
		wl->outputs[wl->noutputs].xdg = NULL;
		wl->outputs[wl->noutputs].scale = 1;
		wl->outputs[wl->noutputs].transform = 0;
		wl->outputs[wl->noutputs++].name = name;
		wl_output_add_listener(o, &outputlistener, wl);
		xdgoutputs(wl);
		/* A screen plugged in while locked is locked too. */
		if (wl->lock && wl->lock->state == 1)
			lockoutput(wl->lock, o);
	}
	else if (!strcmp(interface, wl_seat_interface.name) && !wl->seat) {
		wl->seat = wl_registry_bind(registry, name, &wl_seat_interface, version < 7 ? version : 7);
		wl_seat_add_listener(wl->seat, &seatlistener, wl);
	}
}

static void
globalremove(void *data, struct wl_registry *registry, uint32_t name)
{
	DvWl *wl = data;
	int i;

	for (i = 0; i < wl->noutputs; i++)
		if (wl->outputs[i].name == name) {
			if (wl->lock)
				lockforget(wl->lock, wl->outputs[i].output);
			if (wl->outputs[i].xdg)
				zxdg_output_v1_destroy(wl->outputs[i].xdg);
			wl_output_destroy(wl->outputs[i].output);
			wl->outputs[i] = wl->outputs[--wl->noutputs];
			rescaleall(wl);
			return;
		}
}

static const struct wl_registry_listener registrylistener = { global, globalremove };

/* ----------------------------------------------------------------- input */

static void
emit(DvWl *wl, DvWinput *e)
{
	if (wl->input)
		wl->input(e, wl->inputdata);
}

static unsigned int
mods(DvWl *wl)
{
	unsigned int m = 0;

	if (!wl->xkbstate)
		return 0;
	if (xkb_state_mod_name_is_active(wl->xkbstate, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0)
		m |= DV_WSHIFT;
	if (xkb_state_mod_name_is_active(wl->xkbstate, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0)
		m |= DV_WCTRL;
	if (xkb_state_mod_name_is_active(wl->xkbstate, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0)
		m |= DV_WALT;
	if (xkb_state_mod_name_is_active(wl->xkbstate, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0)
		m |= DV_WSUPER;
	return m;
}

static const int shapes[] = {
	[DV_WCURSORDEFAULT] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT,
	[DV_WCURSORHAND]    = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER,
	[DV_WCURSORTEXT]    = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT,
	[DV_WCURSORMOVE]    = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE,
	[DV_WCURSORCROSS]   = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR,
};

static void
pointerenter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y)
{
	DvWl *wl = data;
	DvWsurface *s = surface ? wl_surface_get_user_data(surface) : NULL;

	if (!s)
		return;
	wl->pointerin = s;
	wl->enterserial = serial;
	wl->px = wl_fixed_to_double(x);
	wl->py = wl_fixed_to_double(y);
	if (wl->shapedevice)
		wp_cursor_shape_device_v1_set_shape(wl->shapedevice, serial, shapes[s->cursor]);
	emit(wl, &(DvWinput){ .type = DV_WENTER, .surface = s, .x = wl->px, .y = wl->py, .mods = mods(wl) });
}

static void
pointerleave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surface)
{
	DvWl *wl = data;
	DvWsurface *s = wl->pointerin;

	wl->pointerin = NULL;
	if (s)
		emit(wl, &(DvWinput){ .type = DV_WLEAVE, .surface = s, .x = wl->px, .y = wl->py });
}

static void
pointermotion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
	DvWl *wl = data;

	wl->px = wl_fixed_to_double(x);
	wl->py = wl_fixed_to_double(y);
	if (wl->pointerin)
		emit(wl, &(DvWinput){ .type = DV_WMOTION, .surface = wl->pointerin, .x = wl->px, .y = wl->py,
		                      .mods = mods(wl) });
}

/* Buttons numbered as X numbers them, so a program's handling carries over. */
static void
pointerbutton(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button, uint32_t state)
{
	DvWl *wl = data;
	int b;

	switch (button) {
	case BTN_LEFT:   b = 1; break;
	case BTN_MIDDLE: b = 2; break;
	case BTN_RIGHT:  b = 3; break;
	case BTN_SIDE:   b = 8; break;
	case BTN_EXTRA:  b = 9; break;
	default: return;
	}
	if (wl->pointerin)
		emit(wl, &(DvWinput){ .type = state == WL_POINTER_BUTTON_STATE_PRESSED ? DV_WPRESS : DV_WRELEASE,
		                      .surface = wl->pointerin, .x = wl->px, .y = wl->py, .button = b, .mods = mods(wl) });
}

/* The wheel as X's buttons 4 to 7: a press per notch (axis_discrete), or
 * per 10 units of a smooth scroll that sends none. */
static void
wheel(DvWl *wl, uint32_t axis, int steps)
{
	int b = axis == WL_POINTER_AXIS_VERTICAL_SCROLL ? (steps < 0 ? 4 : 5) : (steps < 0 ? 6 : 7), i;

	for (i = 0; i < abs(steps) && wl->pointerin; i++)
		emit(wl, &(DvWinput){ .type = DV_WPRESS, .surface = wl->pointerin, .x = wl->px, .y = wl->py,
		                      .button = b, .mods = mods(wl) });
}

static double axisrest[2];
static int axisdiscrete;

static void
pointeraxis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value)
{
	DvWl *wl = data;
	int steps;

	if (axis > 1 || axisdiscrete)
		return;
	axisrest[axis] += wl_fixed_to_double(value);
	steps = (int)(axisrest[axis] / 10);
	axisrest[axis] -= steps * 10;
	if (steps)
		wheel(wl, axis, steps);
}

static void
pointerframe(void *data, struct wl_pointer *p)
{
	axisdiscrete = 0;
}

static void pointersource(void *data, struct wl_pointer *p, uint32_t source) {}
static void pointerstop(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis)
{
	if (axis <= 1)
		axisrest[axis] = 0;
}

static void
pointerdiscrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t discrete)
{
	axisdiscrete = 1;
	if (discrete)
		wheel(data, axis, discrete);
}

/* Bound at version 7 at most: none of the later events come. */
static const struct wl_pointer_listener pointerlistener = {
	.enter = pointerenter, .leave = pointerleave, .motion = pointermotion, .button = pointerbutton,
	.axis = pointeraxis, .frame = pointerframe, .axis_source = pointersource, .axis_stop = pointerstop,
	.axis_discrete = pointerdiscrete,
};

static void
keymap(void *data, struct wl_keyboard *k, uint32_t format, int fd, uint32_t size)
{
	DvWl *wl = data;
	char *map;

	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 ||
	    (map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0)) == MAP_FAILED) {
		close(fd);
		return;
	}
	if (wl->xkbstate)
		xkb_state_unref(wl->xkbstate);
	if (wl->keymap)
		xkb_keymap_unref(wl->keymap);
	wl->keymap = xkb_keymap_new_from_string(wl->xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	wl->xkbstate = wl->keymap ? xkb_state_new(wl->keymap) : NULL;
	munmap(map, size);
	close(fd);
}

static void keyenter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys) {}
static void setrepeat(DvWl *wl, int ms, int every);

static void
keyleave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s)
{
	DvWl *wl = data;

	wl->repeatcode = 0;
	setrepeat(wl, 0, 0);
}

static void
sendkey(DvWl *wl, uint32_t code)
{
	DvWinput e = { .type = DV_WKEY };

	e.sym = xkb_state_key_get_one_sym(wl->xkbstate, code + 8);
	xkb_state_key_get_utf8(wl->xkbstate, code + 8, e.text, sizeof e.text);
	e.mods = mods(wl);
	emit(wl, &e);
}

static void
setrepeat(DvWl *wl, int ms, int every)
{
	struct itimerspec t = { 0 };

	if (wl->repeatfd < 0)
		return;
	t.it_value.tv_sec = ms / 1000;
	t.it_value.tv_nsec = ms % 1000 * 1000000L;
	t.it_interval.tv_sec = every / 1000;
	t.it_interval.tv_nsec = every % 1000 * 1000000L;
	timerfd_settime(wl->repeatfd, 0, &t, NULL);
}

static void
key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t code, uint32_t state)
{
	DvWl *wl = data;

	if (!wl->xkbstate)
		return;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
		if (code == wl->repeatcode) {
			wl->repeatcode = 0;
			setrepeat(wl, 0, 0);
		}
		return;
	}
	if (wl->rate > 0 && xkb_keymap_key_repeats(wl->keymap, code + 8)) {
		wl->repeatcode = code;
		setrepeat(wl, wl->delay, 1000 / wl->rate > 0 ? 1000 / wl->rate : 1);
	} else if (wl->repeatcode) {
		wl->repeatcode = 0;
		setrepeat(wl, 0, 0);
	}
	sendkey(wl, code);
}

/* The repeat timer has run out: the key held, once more (however many
 * times it ran out meanwhile: a slow client doesn't catch up in a rush). */
static void
repeatfire(DvWl *wl)
{
	uint64_t n;

	if (read(wl->repeatfd, &n, sizeof n) == sizeof n && wl->repeatcode && wl->xkbstate)
		sendkey(wl, wl->repeatcode);
}

static void
keymods(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t depressed, uint32_t latched,
        uint32_t locked, uint32_t group)
{
	DvWl *wl = data;

	if (wl->xkbstate)
		xkb_state_update_mask(wl->xkbstate, depressed, latched, locked, 0, 0, group);
}

static void
keyrepeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay)
{
	DvWl *wl = data;

	wl->rate = rate;
	wl->delay = delay;
}

static const struct wl_keyboard_listener keyboardlistener = { keymap, keyenter, keyleave, key, keymods, keyrepeat };

static void
seatcaps(void *data, struct wl_seat *seat, uint32_t caps)
{
	DvWl *wl = data;

	if (caps & WL_SEAT_CAPABILITY_POINTER && !wl->pointer) {
		wl->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(wl->pointer, &pointerlistener, wl);
		if (wl->shapes)
			wl->shapedevice = wp_cursor_shape_manager_v1_get_pointer(wl->shapes, wl->pointer);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && wl->pointer) {
		if (wl->shapedevice)
			wp_cursor_shape_device_v1_destroy(wl->shapedevice);
		wl->shapedevice = NULL;
		wl_pointer_release(wl->pointer);
		wl->pointer = NULL;
		wl->pointerin = NULL;
	}
	if (caps & WL_SEAT_CAPABILITY_KEYBOARD && !wl->keyboard) {
		wl->keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(wl->keyboard, &keyboardlistener, wl);
	} else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && wl->keyboard) {
		wl_keyboard_release(wl->keyboard);
		wl->keyboard = NULL;
	}
}

static void seatname(void *data, struct wl_seat *seat, const char *name) {}

static const struct wl_seat_listener seatlistener = { seatcaps, seatname };

void
dv_winput(DvWl *wl, void (*fn)(const DvWinput *e, void *data), void *data)
{
	wl->input = fn;
	wl->inputdata = data;
}


DvWl *
dv_wopen(void)
{
	DvWl *wl = calloc(1, sizeof *wl);

	if (!wl || !(wl->display = wl_display_connect(NULL))) {
		free(wl);
		return NULL;
	}
	wl->xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	wl->repeatfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
	wl->rate = 25;          /* until the compositor says */
	wl->delay = 600;
	wl->registry = wl_display_get_registry(wl->display);
	wl_registry_add_listener(wl->registry, &registrylistener, wl);
	/* The globals, then the seat's capabilities and keymap. */
	wl_display_roundtrip(wl->display);
	wl_display_roundtrip(wl->display);
	/* icons as sharp as the sharpest output */
	{
		double k = 1;
		int i;

		for (i = 0; i < wl->noutputs; i++)
			k = fmax(k, outputscaleof(wl, i));
		dv_iconscale(k);
	}
	if (!wl->compositor || !wl->shm || (!wl->layershell && !wl->lockmanager)) {
		fputs("libscionux: the compositor has no layer shell\n", stderr);
		dv_wclose(wl);
		return NULL;
	}
	return wl;
}

void
dv_wclose(DvWl *wl)
{
	if (!wl)
		return;
	if (wl->repeatfd >= 0)
		close(wl->repeatfd);
	if (wl->shapedevice)
		wp_cursor_shape_device_v1_destroy(wl->shapedevice);
	if (wl->pointer)
		wl_pointer_release(wl->pointer);
	if (wl->keyboard)
		wl_keyboard_release(wl->keyboard);
	if (wl->seat)
		wl_seat_release(wl->seat);
	if (wl->xkbstate)
		xkb_state_unref(wl->xkbstate);
	if (wl->keymap)
		xkb_keymap_unref(wl->keymap);
	if (wl->xkb)
		xkb_context_unref(wl->xkb);
	if (wl->shapes)
		wp_cursor_shape_manager_v1_destroy(wl->shapes);
	if (wl->lockmanager)
		ext_session_lock_manager_v1_destroy(wl->lockmanager);
	if (wl->sources)
		ext_foreign_toplevel_image_capture_source_manager_v1_destroy(wl->sources);
	if (wl->copier)
		ext_image_copy_capture_manager_v1_destroy(wl->copier);
	headsclose(wl);
	while (wl->ntoplevels > 0)
		ext_foreign_toplevel_handle_v1_destroy(wl->toplevels[--wl->ntoplevels].handle);
	if (wl->toplevellist)
		ext_foreign_toplevel_list_v1_destroy(wl->toplevellist);
	free(wl->toplevels);
	free(wl->toplevelview);
	while (wl->noutputs > 0) {
		if (wl->outputs[--wl->noutputs].xdg)
			zxdg_output_v1_destroy(wl->outputs[wl->noutputs].xdg);
		wl_output_destroy(wl->outputs[wl->noutputs].output);
	}
	if (wl->xdgoutputs)
		zxdg_output_manager_v1_destroy(wl->xdgoutputs);
	if (wl->fractions)
		wp_fractional_scale_manager_v1_destroy(wl->fractions);
	if (wl->viewporter)
		wp_viewporter_destroy(wl->viewporter);
	if (wl->layershell)
		zwlr_layer_shell_v1_destroy(wl->layershell);
	if (wl->shm)
		wl_shm_destroy(wl->shm);
	if (wl->compositor)
		wl_compositor_destroy(wl->compositor);
	wl_registry_destroy(wl->registry);
	wl_display_disconnect(wl->display);
	free(wl);
}

int
dv_wpoll(DvWl *wl, struct pollfd *more, int nmore, int timeout)
{
	struct pollfd pfd[10];
	int i, n;

	if (nmore > 8)
		nmore = 8;
	while (wl_display_prepare_read(wl->display) != 0)
		if (wl_display_dispatch_pending(wl->display) < 0)
			return -1;
	/* A full socket (EAGAIN) is written on the next turn. */
	if (wl_display_flush(wl->display) < 0 && errno != EAGAIN) {
		wl_display_cancel_read(wl->display);
		return -1;
	}
	pfd[0] = (struct pollfd){ .fd = wl_display_get_fd(wl->display), .events = POLLIN };
	for (i = 0; i < nmore; i++) {
		pfd[i + 1] = more[i];
		pfd[i + 1].revents = 0;
	}
	pfd[nmore + 1] = (struct pollfd){ .fd = wl->repeatfd, .events = POLLIN };
	n = poll(pfd, nmore + 2, timeout);
	if (n > 0 && pfd[0].revents & POLLIN) {
		if (wl_display_read_events(wl->display) < 0)
			return -1;
	} else {
		wl_display_cancel_read(wl->display);
	}
	if (n < 0 && errno != EINTR)
		return -1;
	if (wl_display_dispatch_pending(wl->display) < 0)
		return -1;
	if (n > 0 && pfd[0].revents & (POLLERR | POLLHUP))
		return -1;
	if (n > 0 && pfd[nmore + 1].revents & POLLIN)
		repeatfire(wl);
	for (i = 0; i < nmore; i++)
		more[i].revents = n > 0 ? pfd[i + 1].revents : 0;
	return n < 0 ? 0 : n;
}

/* A GLib source for the connection, as GDK's Wayland one: before each wait
 * it runs what's queued and flushes, and reads only once poll says so. The
 * compositor gone ends the program, as Xlib's default does. */
typedef struct {
	GSource source;
	GPollFD fd, repeat;
	DvWl *wl;
	int reading;
} Watch;

static gboolean
watchprepare(GSource *source, gint *timeout)
{
	Watch *w = (Watch *)source;

	*timeout = -1;
	if (w->reading)
		return FALSE;
	if (wl_display_prepare_read(w->wl->display) != 0)
		return TRUE;
	w->reading = 1;
	if (wl_display_flush(w->wl->display) < 0 && errno != EAGAIN) {
		wl_display_cancel_read(w->wl->display);
		w->reading = 0;
		return TRUE;
	}
	return FALSE;
}

static gboolean
watchcheck(GSource *source)
{
	Watch *w = (Watch *)source;

	if (w->repeat.revents & G_IO_IN)
		return TRUE; /* a key held, whatever the connection says */
	if (!w->reading)
		return FALSE;
	w->reading = 0;
	if (w->fd.revents & G_IO_IN) {
		wl_display_read_events(w->wl->display);   /* an error shows in dispatch */
		return TRUE;
	}
	wl_display_cancel_read(w->wl->display);
	return (w->fd.revents & (G_IO_ERR | G_IO_HUP)) != 0;
}

static gboolean
watchdispatch(GSource *source, GSourceFunc cb, gpointer data)
{
	Watch *w = (Watch *)source;

	if (w->reading) { /* here only for the repeat: the read stays prepared */
		wl_display_cancel_read(w->wl->display);
		w->reading = 0;
	}
	if (wl_display_dispatch_pending(w->wl->display) < 0 || w->fd.revents & (G_IO_ERR | G_IO_HUP)) {
		fputs("libscionux: lost the compositor\n", stderr);
		exit(1);
	}
	if (w->repeat.revents & G_IO_IN)
		repeatfire(w->wl);
	wl_display_flush(w->wl->display);
	return G_SOURCE_CONTINUE;
}

static GSourceFuncs watchfuncs = { watchprepare, watchcheck, watchdispatch, NULL, NULL, NULL };

unsigned int
dv_wwatch(DvWl *wl)
{
	Watch *w = (Watch *)g_source_new(&watchfuncs, sizeof *w);
	unsigned int id;

	w->wl = wl;
	w->fd.fd = wl_display_get_fd(wl->display);
	w->fd.events = G_IO_IN | G_IO_ERR | G_IO_HUP;
	g_source_add_poll(&w->source, &w->fd);
	if (wl->repeatfd >= 0) {
		w->repeat.fd = wl->repeatfd;
		w->repeat.events = G_IO_IN;
		g_source_add_poll(&w->source, &w->repeat);
	}
	id = g_source_attach(&w->source, NULL);
	g_source_unref(&w->source);
	return id;
}

void
dv_wflush(DvWl *wl)
{
	wl_display_flush(wl->display);
}

/* ------------------------------------------------------------- buffers */

static void
bufferrelease(void *data, struct wl_buffer *buffer)
{
	((Buffer *)data)->busy = 0;
}

static const struct wl_buffer_listener bufferlistener = { bufferrelease };

static void
bufferfree(Buffer *b)
{
	if (b->cairo)
		cairo_surface_destroy(b->cairo);
	if (b->buffer)
		wl_buffer_destroy(b->buffer);
	if (b->data)
		munmap(b->data, b->size);
	*b = (Buffer){ 0 };
}

/* A w by h buffer in a memfd, ARGB8888 (premultiplied, as cairo's ARGB32)
 * or XRGB8888 (cairo's RGB24). */
static int
buffernewformat(DvWl *wl, Buffer *b, int w, int h, uint32_t format)
{
	struct wl_shm_pool *pool;
	int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, w), fd;

	b->size = (size_t)stride * h;
	if ((fd = memfd_create("sxn-buffer", MFD_CLOEXEC)) < 0)
		return -1;
	if (ftruncate(fd, b->size) < 0 ||
	    (b->data = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) {
		b->data = NULL;
		close(fd);
		return -1;
	}
	pool = wl_shm_create_pool(wl->shm, fd, b->size);
	b->buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, format);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b->buffer, &bufferlistener, b);
	b->cairo = cairo_image_surface_create_for_data(b->data,
		format == WL_SHM_FORMAT_XRGB8888 || format == WL_SHM_FORMAT_XBGR8888
		? CAIRO_FORMAT_RGB24 : CAIRO_FORMAT_ARGB32, w, h, stride);
	b->w = w;
	b->h = h;
	return 0;
}

static int
buffernew(DvWl *wl, Buffer *b, int w, int h)
{
	return buffernewformat(wl, b, w, h, WL_SHM_FORMAT_ARGB8888);
}

/* ------------------------------------------------------------- the scale */

static int
outputindex(DvWl *wl, struct wl_output *o)
{
	int i;

	for (i = 0; i < wl->noutputs; i++)
		if (wl->outputs[i].output == o)
			return i;
	return -1;
}

static double
surfacescale(DvWsurface *s)
{
	DvWl *wl = s->wl;
	double k = 0;
	int i, j;

	/* a scale between whole ones only with a viewport to show it by */
	if (s->frac > 0 && (s->viewport || !(s->frac % 120)))
		return s->frac / 120.0;
	if (s->prefscale > 0)
		return s->prefscale;
	for (i = 0; i < s->non; i++)
		if ((j = outputindex(wl, s->on[i])) >= 0)
			k = fmax(k, outputscaleof(wl, j));
	if (k <= 0 && s->output && (j = outputindex(wl, s->output)) >= 0)
		k = outputscaleof(wl, j);
	/* not shown yet: the largest, so a single output's is right from the
	 * first frame */
	if (k <= 0)
		for (i = 0; i < wl->noutputs; i++)
			k = fmax(k, outputscaleof(wl, i));
	return k <= 0 ? 1 : s->viewport ? k : ceil(k);
}

/* The scale again; a configured surface is drawn again at a new one, its
 * configure run with the same size. */
static void
rescale(DvWsurface *s)
{
	double k = surfacescale(s);

	if (k == s->scale)
		return;
	s->scale = k;
	if (s->configured && !s->closed && s->configure)
		s->configure(s, s->w, s->h, s->data);
}

static void
rescaleall(DvWl *wl)
{
	int i;

	/* only lock surfaces are listed; the others follow enter and leave */
	if (wl->lock)
		for (i = 0; i < wl->lock->nsurfaces; i++)
			rescale(wl->lock->surfaces[i]);
}

static void
surfaceenter(void *data, struct wl_surface *surface, struct wl_output *o)
{
	DvWsurface *s = data;

	if (s->non < 16)
		s->on[s->non++] = o;
	rescale(s);
}

static void
surfaceleave(void *data, struct wl_surface *surface, struct wl_output *o)
{
	DvWsurface *s = data;
	int i;

	for (i = 0; i < s->non; i++)
		if (s->on[i] == o) {
			s->on[i] = s->on[--s->non];
			break;
		}
	rescale(s);
}

static void
surfacepreferredscale(void *data, struct wl_surface *surface, int32_t factor)
{
	DvWsurface *s = data;

	s->prefscale = factor;
	rescale(s);
}

static void surfacepreferredtransform(void *data, struct wl_surface *surface, uint32_t t) {}

static const struct wl_surface_listener surfacelistener = {
	surfaceenter, surfaceleave, surfacepreferredscale, surfacepreferredtransform,
};

static void
surfacefraction(void *data, struct wp_fractional_scale_v1 *f, uint32_t scale)
{
	DvWsurface *s = data;

	s->frac = scale;
	rescale(s);
}

static const struct wp_fractional_scale_v1_listener fractionlistener = { surfacefraction };

/* A surface with its scale followed; user data is the DvWsurface, as
 * input looks it up. */
static void
surfacenew(DvWsurface *s)
{
	s->surface = wl_compositor_create_surface(s->wl->compositor);
	wl_surface_add_listener(s->surface, &surfacelistener, s);
	if (s->wl->fractions && s->wl->viewporter) {
		s->viewport = wp_viewporter_get_viewport(s->wl->viewporter, s->surface);
		s->fraction = wp_fractional_scale_manager_v1_get_fractional_scale(s->wl->fractions, s->surface);
		wp_fractional_scale_v1_add_listener(s->fraction, &fractionlistener, s);
	}
	s->scale = surfacescale(s);
}

double
dv_wscale(DvWsurface *s)
{
	return s && s->scale > 0 ? s->scale : 1;
}

/* ------------------------------------------------------------- surfaces */

static void
layerconfigure(void *data, struct zwlr_layer_surface_v1 *layer, uint32_t serial, uint32_t w, uint32_t h)
{
	DvWsurface *s = data;

	zwlr_layer_surface_v1_ack_configure(layer, serial);
	/* 0 leaves the size to us: the one asked for stands. */
	s->w = w ? (int)w : s->reqw;
	s->h = h ? (int)h : s->reqh;
	s->configured = 1;
	if (s->configure)
		s->configure(s, s->w, s->h, s->data);
}

static void
layerclosed(void *data, struct zwlr_layer_surface_v1 *layer)
{
	DvWsurface *s = data;

	s->closed = 1;
	if (s->configure)
		s->configure(s, 0, 0, s->data);
}

static const struct zwlr_layer_surface_v1_listener layerlistener = { layerconfigure, layerclosed };

DvWsurface *
dv_wlayer(DvWl *wl, int layer, int anchor, int w, int h, const char *name,
          void (*configure)(DvWsurface *s, int w, int h, void *data), void *data)
{
	DvWsurface *s;

	if (!wl->layershell || !(s = calloc(1, sizeof *s)))
		return NULL;
	s->wl = wl;
	s->reqw = w;
	s->reqh = h;
	s->configure = configure;
	s->data = data;
	surfacenew(s);
	/* NULL output: the compositor's choice, the focused one in dwl. */
	s->layer = zwlr_layer_shell_v1_get_layer_surface(wl->layershell, s->surface, NULL, layer, name);
	zwlr_layer_surface_v1_add_listener(s->layer, &layerlistener, s);
	zwlr_layer_surface_v1_set_anchor(s->layer, anchor);
	zwlr_layer_surface_v1_set_size(s->layer, w, h);
	return s;
}

void
dv_wsize(DvWsurface *s, int w, int h)
{
	s->reqw = w;
	s->reqh = h;
	zwlr_layer_surface_v1_set_size(s->layer, w, h);
}

void
dv_wmargin(DvWsurface *s, int top, int right, int bottom, int left)
{
	zwlr_layer_surface_v1_set_margin(s->layer, top, right, bottom, left);
}

void
dv_wexclusive(DvWsurface *s, int zone)
{
	zwlr_layer_surface_v1_set_exclusive_zone(s->layer, zone);
}

void
dv_wkeyboard(DvWsurface *s, int mode)
{
	zwlr_layer_surface_v1_set_keyboard_interactivity(s->layer, mode);
}

void
dv_wpassthrough(DvWsurface *s)
{
	struct wl_region *none = wl_compositor_create_region(s->wl->compositor);

	wl_surface_set_input_region(s->surface, none);
	wl_region_destroy(none);
}

void
dv_wregion(DvWsurface *s, const int *rects, int n)
{
	struct wl_region *r = wl_compositor_create_region(s->wl->compositor);
	int i;

	for (i = 0; i < n; i++)
		wl_region_add(r, rects[4 * i], rects[4 * i + 1], rects[4 * i + 2], rects[4 * i + 3]);
	wl_surface_set_input_region(s->surface, r);
	wl_region_destroy(r);
}

DvWsurface *
dv_wpanel(DvWl *wl, const char *name, void (*configure)(DvWsurface *s, int w, int h, void *data), void *data)
{
	DvWsurface *s = dv_wlayer(wl, DV_WOVERLAY,
		DV_WANCHORTOP | DV_WANCHORBOTTOM | DV_WANCHORLEFT | DV_WANCHORRIGHT, 0, 0, name, configure, data);

	if (!s)
		return NULL;
	dv_wexclusive(s, -1);
	dv_wkeyboard(s, DV_WKEYEXCLUSIVE);
	dv_wcommit(s);
	return s;
}

void
dv_wpanelhold(DvWsurface *s, int hold)
{
	if (hold) {
		wl_surface_set_input_region(s->surface, NULL); /* all of it */
		dv_wkeyboard(s, DV_WKEYEXCLUSIVE);
	} else {
		dv_wpassthrough(s);
		dv_wkeyboard(s, DV_WKEYNONE);
	}
	wl_surface_commit(s->surface);
}

void
dv_wcursor(DvWsurface *s, int shape)
{
	DvWl *wl = s->wl;

	/* the pointer over it now: the new shape at once, as XDefineCursor */
	if (shape != s->cursor && wl->pointerin == s && wl->shapedevice)
		wp_cursor_shape_device_v1_set_shape(wl->shapedevice, wl->enterserial, shapes[shape]);
	s->cursor = shape;
}

void
dv_wcommit(DvWsurface *s)
{
	wl_surface_commit(s->surface);
}

int
dv_wconfigured(DvWsurface *s)
{
	return s->configured && !s->closed;
}

static Buffer *
nextbuffer(DvWsurface *s)
{
	Buffer *b = NULL;
	int i, w, h;

	if (!dv_wconfigured(s) || s->w <= 0 || s->h <= 0)
		return NULL;
	for (i = 0; i < 2 && !b; i++)
		if (!s->buf[i].busy)
			b = &s->buf[i];
	if (!b)
		return NULL;    /* both on screen: draw on the next release */
	/* half a pixel rounds up, as the compositor places it */
	w = (int)floor(s->w * s->scale + 0.5);
	h = (int)floor(s->h * s->scale + 0.5);
	if (b->buffer && (b->w != w || b->h != h || b->scale != s->scale))
		bufferfree(b);
	if (!b->buffer) {
		if (buffernew(s->wl, b, w, h) < 0) {
			bufferfree(b);
			return NULL;
		}
		b->scale = s->scale;
		cairo_surface_set_device_scale(b->cairo, s->scale, s->scale);
	}
	s->current = b;
	return b;
}

cairo_surface_t *
dv_wbuffer(DvWsurface *s)
{
	Buffer *b = nextbuffer(s);

	if (!b)
		return NULL;
	/* drawn whole: a rectangle drawn in it later clears all of it first */
	b->part[0] = b->part[1] = 0;
	b->part[2] = s->w;
	b->part[3] = s->h;
	return b->cairo;
}

/* A rectangle of a buffer as a picture of its own, in the buffer's memory.
 * Its origin goes on a whole pixel and its sides are rounded outward: at 1.5
 * cairo's own (cairo_surface_create_for_rectangle) cuts a side that falls on
 * half a pixel. Only what lies on the buffer is there to be drawn on. */
static cairo_surface_t *
bufferrect(Buffer *b, int x, int y, int w, int h)
{
	int px = (int)floor(x * b->scale), py = (int)floor(y * b->scale);
	int x0 = px < 0 ? 0 : px, y0 = py < 0 ? 0 : py;
	int x1 = px + dv_pixels(w, b->scale), y1 = py + dv_pixels(h, b->scale);
	int stride = cairo_image_surface_get_stride(b->cairo);
	cairo_surface_t *r;

	x1 = x1 > b->w ? b->w : x1;
	y1 = y1 > b->h ? b->h : y1;
	if (x1 <= x0 || y1 <= y0)
		return cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1); /* all of it off */
	cairo_surface_flush(b->cairo);
	r = cairo_image_surface_create_for_data((unsigned char *)b->data + y0 * stride + x0 * 4, CAIRO_FORMAT_ARGB32,
		x1 - x0, y1 - y0, stride);
	cairo_surface_set_device_scale(r, b->scale, b->scale);
	cairo_surface_set_device_offset(r, px - x0, py - y0);
	return r;
}

/* A rectangle of units as the pixels it touches, for damage. */
static void
damage(DvWsurface *s, const int *r, double k)
{
	int x = (int)floor(r[0] * k), y = (int)floor(r[1] * k);

	wl_surface_damage_buffer(s->surface, x, y, (int)ceil((r[0] + r[2]) * k) - x + 1, (int)ceil((r[1] + r[3]) * k) - y + 1);
}

cairo_surface_t *
dv_wbufferpart(DvWsurface *s, int x, int y, int w, int h)
{
	Buffer *b;
	cairo_t *cr;

	if (!(b = nextbuffer(s)))
		return NULL;
	/* What this buffer last held elsewhere goes: the rest stays clear (a new
	 * buffer starts so). */
	if (b->part[2] && (b->part[0] != x || b->part[1] != y || b->part[2] != w || b->part[3] != h)) {
		cr = cairo_create(b->cairo);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		/* a unit more all round, for the sides rounded outward */
		cairo_rectangle(cr, b->part[0] - 1, b->part[1] - 1, b->part[2] + 2, b->part[3] + 2);
		cairo_fill(cr);
		cairo_destroy(cr);
	}
	b->part[0] = x;
	b->part[1] = y;
	b->part[2] = w;
	b->part[3] = h;
	if (s->part)
		cairo_surface_destroy(s->part);
	s->part = bufferrect(b, x, y, w, h);
	s->partrect[0] = x;
	s->partrect[1] = y;
	s->partrect[2] = w;
	s->partrect[3] = h;
	return s->part;
}

void
dv_wpresent(DvWsurface *s)
{
	Buffer *b = s->current;

	if (!b)
		return;
	double k = b->scale;

	/* a whole scale is the buffer's own; between two, the viewport says the
	 * size (and is cleared again when the scale is whole) */
	if (k == floor(k)) {
		wl_surface_set_buffer_scale(s->surface, (int)k);
		if (s->viewed)
			wp_viewport_set_destination(s->viewport, -1, -1);
		s->viewed = 0;
	} else {
		wl_surface_set_buffer_scale(s->surface, 1);
		wp_viewport_set_destination(s->viewport, s->w, s->h);
		s->viewed = 1;
	}
	wl_surface_attach(s->surface, b->buffer, 0, 0);
	if (s->part) {
		/* only what changed since the last frame: its rectangle and this one */
		cairo_surface_flush(s->part);
		cairo_surface_destroy(s->part);
		s->part = NULL;
		cairo_surface_mark_dirty(b->cairo);
		if (s->shown[2])
			damage(s, s->shown, k);
		damage(s, s->partrect, k);
		memcpy(s->shown, s->partrect, sizeof s->shown);
	} else {
		wl_surface_damage_buffer(s->surface, 0, 0, b->w, b->h);
		s->shown[0] = s->shown[1] = 0;
		s->shown[2] = s->w;
		s->shown[3] = s->h;
	}
	wl_surface_commit(s->surface);
	b->busy = 1;
	s->current = NULL;
}

void
dv_wdestroy(DvWsurface *s)
{
	if (!s)
		return;
	if (s->wl->pointerin == s)
		s->wl->pointerin = NULL;
	if (s->frame)
		wl_callback_destroy(s->frame);
	if (s->alphamod)
		wp_alpha_modifier_surface_v1_destroy(s->alphamod);
	if (s->sub)
		wl_subsurface_destroy(s->sub);
	if (s->layer)
		zwlr_layer_surface_v1_destroy(s->layer);
	if (s->locksurface)
		ext_session_lock_surface_v1_destroy(s->locksurface);
	if (s->fraction)
		wp_fractional_scale_v1_destroy(s->fraction);
	if (s->viewport)
		wp_viewport_destroy(s->viewport);
	wl_surface_destroy(s->surface);
	if (s->part)
		cairo_surface_destroy(s->part);
	bufferfree(&s->buf[0]);
	bufferfree(&s->buf[1]);
	free(s);
}

void
dv_wroundtrip(DvWl *wl)
{
	wl_display_roundtrip(wl->display);
}

/* ------------------------------------------------- layers, and the frames */

DvWsurface *
dv_wsub(DvWsurface *parent)
{
	DvWl *wl = parent->wl;
	DvWsurface *s;

	if (!wl->subcompositor || !wl->viewporter || !wl->alphas || !(s = calloc(1, sizeof *s)))
		return NULL;
	s->wl = wl;
	s->scale = 1;   /* its pictures are in pixels, the viewport sizes them */
	s->surface = wl_compositor_create_surface(wl->compositor);
	s->sub = wl_subcompositor_get_subsurface(wl->subcompositor, s->surface, parent->surface);
	s->viewport = wp_viewporter_get_viewport(wl->viewporter, s->surface);
	dv_wpassthrough(s);
	return s;
}

cairo_surface_t *
dv_wsubbuffer(DvWsurface *s, int pw, int ph)
{
	Buffer *b = NULL;
	int i;

	for (i = 0; i < 2 && !b; i++)
		if (!s->buf[i].busy)
			b = &s->buf[i];
	if (!b || pw <= 0 || ph <= 0)
		return NULL;
	if (b->buffer && (b->w != pw || b->h != ph))
		bufferfree(b);
	if (!b->buffer && buffernew(s->wl, b, pw, ph) < 0) {
		bufferfree(b);
		return NULL;
	}
	cairo_surface_set_device_scale(b->cairo, 1, 1);
	s->current = b;
	return b->cairo;
}

/* The opacity, when it isn't what it was; returns whether. */
static int
setalpha(DvWsurface *s, double alpha)
{
	if (!s->wl->alphas || (s->alphamod && s->alpha == alpha))
		return 0;
	if (!s->alphamod)
		s->alphamod = wp_alpha_modifier_v1_get_surface(s->wl->alphas, s->surface);
	s->alpha = alpha;
	wp_alpha_modifier_surface_v1_set_multiplier(s->alphamod, (uint32_t)(fmax(0, fmin(1, alpha)) * UINT32_MAX));
	return 1;
}

void
dv_wsubplace(DvWsurface *s, int x, int y, int w, int h, const double *src, double alpha)
{
	Buffer *b = s->current;
	int place[4] = { x, y, w, h }, change = 0, i;
	wl_fixed_t f[4];

	if ((!b && !s->mapped) || w <= 0 || h <= 0)
		return;
	if (b) {
		wl_surface_attach(s->surface, b->buffer, 0, 0);
		wl_surface_damage_buffer(s->surface, 0, 0, b->w, b->h);
		b->busy = 1;
		s->current = NULL;
		s->mapped = change = 1;
		s->w = b->w, s->h = b->h;
	}
	/* the part shown never reaches past the picture: that's an error */
	for (i = 0; i < 2; i++) {
		double most = i ? s->h : s->w, at = fmax(0, fmin(most - 1, src ? src[i] : 0));

		f[i] = wl_fixed_from_double(at);
		f[i + 2] = wl_fixed_from_double(fmax(1, src ? src[i + 2] - (at - src[i]) : most));
		if (f[i] + f[i + 2] > wl_fixed_from_int((int)most))
			f[i + 2] = wl_fixed_from_int((int)most) - f[i];
	}
	if (memcmp(f, s->source, sizeof f)) {
		wp_viewport_set_source(s->viewport, f[0], f[1], f[2], f[3]);
		memcpy(s->source, f, sizeof f);
		change = 1;
	}
	if (w != s->placed[2] || h != s->placed[3]) {
		wp_viewport_set_destination(s->viewport, w, h);
		change = 1;
	}
	if (x != s->placed[0] || y != s->placed[1])
		wl_subsurface_set_position(s->sub, x, y);   /* the parent's commit does it */
	memcpy(s->placed, place, sizeof place);
	if (setalpha(s, alpha) || change)
		wl_surface_commit(s->surface);
}

void
dv_wsubabove(DvWsurface *s, DvWsurface *below)
{
	wl_subsurface_place_above(s->sub, below->surface);
}

void
dv_walpha(DvWsurface *s, double alpha)
{
	setalpha(s, alpha);
}

void
dv_wopaque(DvWsurface *s)
{
	struct wl_region *all = wl_compositor_create_region(s->wl->compositor);

	wl_region_add(all, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_set_opaque_region(s->surface, all);
	wl_region_destroy(all);
}

static void
framedone(void *data, struct wl_callback *cb, uint32_t time)
{
	((DvWsurface *)data)->frame = NULL;
	wl_callback_destroy(cb);
}

static const struct wl_callback_listener framedonelistener = { framedone };

void
dv_wframe(DvWsurface *s)
{
	if (!s->frame) {
		s->frame = wl_surface_frame(s->surface);
		wl_callback_add_listener(s->frame, &framedonelistener, s);
	}
	if (s->current)
		dv_wpresent(s);
	else
		wl_surface_commit(s->surface);
	wl_display_flush(s->wl->display);
}

int
dv_wready(DvWsurface *s)
{
	return !s->frame;
}

/* ------------------------------------------------------- the session lock */

static void
lockconfigure(void *data, struct ext_session_lock_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h)
{
	DvWsurface *s = data;

	ext_session_lock_surface_v1_ack_configure(ls, serial);
	s->w = w;
	s->h = h;
	s->configured = 1;
	if (s->configure)
		s->configure(s, s->w, s->h, s->data);
}

static const struct ext_session_lock_surface_v1_listener locksurfacelistener = { lockconfigure };

static void
lockoutput(DvWlock *l, struct wl_output *output)
{
	DvWsurface *s;

	if (l->nsurfaces >= 16 || !(s = calloc(1, sizeof *s)))
		return;
	s->wl = l->wl;
	s->output = output;
	s->configure = l->configure;
	s->data = l->data;
	surfacenew(s);
	s->locksurface = ext_session_lock_v1_get_lock_surface(l->lock, s->surface, output);
	ext_session_lock_surface_v1_add_listener(s->locksurface, &locksurfacelistener, s);
	l->surfaces[l->nsurfaces++] = s;
}

static void
lockforget(DvWlock *l, struct wl_output *output)
{
	int i;

	for (i = 0; i < l->nsurfaces; i++)
		if (l->surfaces[i]->output == output) {
			dv_wdestroy(l->surfaces[i]);
			l->surfaces[i] = l->surfaces[--l->nsurfaces];
			return;
		}
}

static void
locked(void *data, struct ext_session_lock_v1 *lock)
{
	((DvWlock *)data)->state = 1;
}

static void
lockfinished(void *data, struct ext_session_lock_v1 *lock)
{
	((DvWlock *)data)->state = -1;
}

static const struct ext_session_lock_v1_listener locklistener = { locked, lockfinished };

DvWlock *
dv_wlock(DvWl *wl, void (*configure)(DvWsurface *s, int w, int h, void *data), void *data)
{
	DvWlock *l;
	int i;

	if (!wl->lockmanager || wl->lock || !(l = calloc(1, sizeof *l)))
		return NULL;
	l->wl = wl;
	l->configure = configure;
	l->data = data;
	l->lock = ext_session_lock_manager_v1_lock(wl->lockmanager);
	ext_session_lock_v1_add_listener(l->lock, &locklistener, l);
	for (i = 0; i < wl->noutputs; i++)
		lockoutput(l, wl->outputs[i].output);
	wl->lock = l;
	/* The answer: locked, or finished when another client holds the lock. */
	while (l->state == 0 && wl_display_dispatch(wl->display) >= 0)
		;
	if (l->state != 1) {
		dv_wunlock(l);
		return NULL;
	}
	return l;
}

int
dv_wlocksurfaces(DvWlock *l, DvWsurface ***surfaces)
{
	*surfaces = l->surfaces;
	return l->nsurfaces;
}

int
dv_wlockheld(DvWlock *l)
{
	return l->state == 1;
}

void
dv_wunlock(DvWlock *l)
{
	DvWl *wl = l->wl;

	while (l->nsurfaces > 0)
		dv_wdestroy(l->surfaces[--l->nsurfaces]);
	/* Unlocking is only for a lock that was granted; one refused or ended
	 * is only destroyed. */
	if (l->state == 1)
		ext_session_lock_v1_unlock_and_destroy(l->lock);
	else
		ext_session_lock_v1_destroy(l->lock);
	wl->lock = NULL;
	free(l);
	wl_display_roundtrip(wl->display);
}

int
dv_woutputs(DvWl *wl, int *w, int *h, int max)
{
	int i;

	for (i = 0; i < wl->noutputs && i < max; i++)
		outputunits(wl, i, &w[i], &h[i]);
	return i;
}

/* ------------------------------------------------------- the window list */

static struct Toplevel *
toplevelof(DvWl *wl, struct ext_foreign_toplevel_handle_v1 *h)
{
	int i;

	for (i = 0; i < wl->ntoplevels; i++)
		if (wl->toplevels[i].handle == h)
			return &wl->toplevels[i];
	return NULL;
}

static void
toplevelstr(char *dst, size_t size, const char *s)
{
	snprintf(dst, size, "%s", s ? s : "");
}

static void
tlclosed(void *data, struct ext_foreign_toplevel_handle_v1 *h)
{
	DvWl *wl = data;
	struct Toplevel *t = toplevelof(wl, h);
	int was;

	if (!t)
		return;
	was = t->done;
	ext_foreign_toplevel_handle_v1_destroy(h);
	/* the list keeps the order windows came in */
	memmove(t, t + 1, (wl->toplevels + --wl->ntoplevels - t) * sizeof *t);
	if (was && wl->toplevelchanged)
		wl->toplevelchanged(wl->topleveldata);
}

static void
tldone(void *data, struct ext_foreign_toplevel_handle_v1 *h)
{
	DvWl *wl = data;
	struct Toplevel *t = toplevelof(wl, h);

	if (!t)
		return;
	t->now = t->next;
	t->done = 1;
	if (wl->toplevelchanged)
		wl->toplevelchanged(wl->topleveldata);
}

static void
tltitle(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *title)
{
	struct Toplevel *t = toplevelof(data, h);

	if (t)
		toplevelstr(t->next.title, sizeof t->next.title, title);
}

static void
tlappid(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *appid)
{
	struct Toplevel *t = toplevelof(data, h);

	if (t)
		toplevelstr(t->next.appid, sizeof t->next.appid, appid);
}

static void
tlidentifier(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *id)
{
	struct Toplevel *t = toplevelof(data, h);

	if (t)
		toplevelstr(t->next.id, sizeof t->next.id, id);
}

static const struct ext_foreign_toplevel_handle_v1_listener tllistener = {
	tlclosed, tldone, tltitle, tlappid, tlidentifier,
};

static void
listtoplevel(void *data, struct ext_foreign_toplevel_list_v1 *list, struct ext_foreign_toplevel_handle_v1 *h)
{
	DvWl *wl = data;
	struct Toplevel *grown;

	if (wl->ntoplevels == wl->toplevelcap) {
		if (!(grown = realloc(wl->toplevels, (wl->toplevelcap * 2 + 16) * sizeof *grown))) {
			ext_foreign_toplevel_handle_v1_destroy(h);
			return;
		}
		wl->toplevels = grown;
		wl->toplevelcap = wl->toplevelcap * 2 + 16;
	}
	wl->toplevels[wl->ntoplevels++] = (struct Toplevel){ .handle = h };
	ext_foreign_toplevel_handle_v1_add_listener(h, &tllistener, wl);
}

static void
listfinished(void *data, struct ext_foreign_toplevel_list_v1 *list)
{
	DvWl *wl = data;

	ext_foreign_toplevel_list_v1_destroy(list);
	wl->toplevellist = NULL;
}

static const struct ext_foreign_toplevel_list_v1_listener listlistener = { listtoplevel, listfinished };

int
dv_wtoplevels(DvWl *wl, void (*changed)(void *data), void *data)
{
	if (!wl->toplevelname)
		return 0;
	wl->toplevelchanged = changed;
	wl->topleveldata = data;
	if (!wl->toplevellist) {
		wl->toplevellist = wl_registry_bind(wl->registry, wl->toplevelname,
			&ext_foreign_toplevel_list_v1_interface, 1);
		ext_foreign_toplevel_list_v1_add_listener(wl->toplevellist, &listlistener, wl);
	}
	return 1;
}

int
dv_wtoplevellist(DvWl *wl, const DvWtoplevel **list)
{
	DvWtoplevel *view;
	int i, n = 0;

	if (!(view = realloc(wl->toplevelview, (wl->ntoplevels ? wl->ntoplevels : 1) * sizeof *view))) {
		*list = NULL;
		return 0;
	}
	wl->toplevelview = view;
	for (i = 0; i < wl->ntoplevels; i++)
		if (wl->toplevels[i].done)
			view[n++] = wl->toplevels[i].now;
	*list = view;
	return n;
}

/* --------------------------------------------------- the outputs' settings */

struct HeadMode {
	struct zwlr_output_mode_v1 *handle;
	DvWmode m;
};

struct Head {
	DvWl *wl;
	struct zwlr_output_head_v1 *handle;
	struct HeadMode *modes;
	int nmodes, modecap;
	struct zwlr_output_mode_v1 *current;
	DvWhead h;
	DvWmode *view;          /* the modes alone, for dv_wheadlist */
};

static struct HeadMode *
headmodeof(struct Head *h, struct zwlr_output_mode_v1 *m)
{
	int i;

	for (i = 0; i < h->nmodes; i++)
		if (h->modes[i].handle == m)
			return &h->modes[i];
	return NULL;
}

static void
headmodefree(struct zwlr_output_mode_v1 *m)
{
	if (zwlr_output_mode_v1_get_version(m) >= ZWLR_OUTPUT_MODE_V1_RELEASE_SINCE_VERSION)
		zwlr_output_mode_v1_release(m);
	else
		zwlr_output_mode_v1_destroy(m);
}

static void
hmsize(void *data, struct zwlr_output_mode_v1 *handle, int32_t w, int32_t h)
{
	struct HeadMode *m = headmodeof(data, handle);

	if (m)
		m->m.w = w, m->m.h = h;
}

static void
hmrefresh(void *data, struct zwlr_output_mode_v1 *handle, int32_t mhz)
{
	struct HeadMode *m = headmodeof(data, handle);

	if (m)
		m->m.mhz = mhz;
}

static void
hmpreferred(void *data, struct zwlr_output_mode_v1 *handle)
{
	struct HeadMode *m = headmodeof(data, handle);

	if (m)
		m->m.preferred = 1;
}

static void
hmfinished(void *data, struct zwlr_output_mode_v1 *handle)
{
	struct Head *h = data;
	struct HeadMode *m = headmodeof(h, handle);

	if (h->current == handle)
		h->current = NULL;
	headmodefree(handle);
	if (m)
		memmove(m, m + 1, (h->modes + --h->nmodes - m) * sizeof *m);
}

static const struct zwlr_output_mode_v1_listener headmodelistener = {
	.size = hmsize, .refresh = hmrefresh, .preferred = hmpreferred, .finished = hmfinished,
};

static void
headname(void *data, struct zwlr_output_head_v1 *handle, const char *name)
{
	struct Head *h = data;

	g_strlcpy(h->h.name, name, sizeof h->h.name);
}

static void headdescription(void *data, struct zwlr_output_head_v1 *handle, const char *d) {}

static void
headphysical(void *data, struct zwlr_output_head_v1 *handle, int32_t w, int32_t h)
{
	struct Head *hd = data;

	hd->h.mmw = w, hd->h.mmh = h;
}

static void
headmode(void *data, struct zwlr_output_head_v1 *handle, struct zwlr_output_mode_v1 *mode)
{
	struct Head *h = data;
	struct HeadMode *grown;

	if (h->nmodes == h->modecap) {
		if (!(grown = realloc(h->modes, (h->modecap * 2 + 16) * sizeof *grown))) {
			headmodefree(mode);
			return;
		}
		h->modes = grown;
		h->modecap = h->modecap * 2 + 16;
	}
	h->modes[h->nmodes++] = (struct HeadMode){ .handle = mode };
	zwlr_output_mode_v1_add_listener(mode, &headmodelistener, h);
}

static void
headenabled(void *data, struct zwlr_output_head_v1 *handle, int32_t enabled)
{
	struct Head *h = data;

	h->h.enabled = enabled != 0;
}

static void
headcurrent(void *data, struct zwlr_output_head_v1 *handle, struct zwlr_output_mode_v1 *mode)
{
	struct Head *h = data;

	h->current = mode;
}

static void
headposition(void *data, struct zwlr_output_head_v1 *handle, int32_t x, int32_t y)
{
	struct Head *h = data;

	h->h.x = x, h->h.y = y;
}

static void
headtransform(void *data, struct zwlr_output_head_v1 *handle, int32_t transform)
{
	struct Head *h = data;

	h->h.transform = transform;
}

static void
headscale(void *data, struct zwlr_output_head_v1 *handle, wl_fixed_t scale)
{
	struct Head *h = data;

	h->h.scale = wl_fixed_to_double(scale);
}

static void
headmake(void *data, struct zwlr_output_head_v1 *handle, const char *make)
{
	struct Head *h = data;

	g_strlcpy(h->h.make, make, sizeof h->h.make);
}

static void
headmodel(void *data, struct zwlr_output_head_v1 *handle, const char *model)
{
	struct Head *h = data;

	g_strlcpy(h->h.model, model, sizeof h->h.model);
}

static void
headserialnumber(void *data, struct zwlr_output_head_v1 *handle, const char *serial)
{
	struct Head *h = data;

	g_strlcpy(h->h.serial, serial, sizeof h->h.serial);
}

static void headsync(void *data, struct zwlr_output_head_v1 *handle, uint32_t state) {}

static void
headfree(struct Head *h)
{
	while (h->nmodes > 0)
		headmodefree(h->modes[--h->nmodes].handle);
	if (zwlr_output_head_v1_get_version(h->handle) >= ZWLR_OUTPUT_HEAD_V1_RELEASE_SINCE_VERSION)
		zwlr_output_head_v1_release(h->handle);
	else
		zwlr_output_head_v1_destroy(h->handle);
	free(h->modes);
	free(h->view);
	free(h);
}

static void
headfinished(void *data, struct zwlr_output_head_v1 *handle)
{
	struct Head *h = data;
	DvWl *wl = h->wl;
	int i;

	for (i = 0; i < wl->nheads; i++)
		if (wl->heads[i] == h) {
			memmove(&wl->heads[i], &wl->heads[i + 1], (--wl->nheads - i) * sizeof wl->heads[0]);
			break;
		}
	headfree(h);
}

static const struct zwlr_output_head_v1_listener headlistener = {
	.name = headname, .description = headdescription, .physical_size = headphysical, .mode = headmode,
	.enabled = headenabled, .current_mode = headcurrent, .position = headposition, .transform = headtransform,
	.scale = headscale, .finished = headfinished, .make = headmake, .model = headmodel,
	.serial_number = headserialnumber, .adaptive_sync = headsync,
};

static void
headsnew(void *data, struct zwlr_output_manager_v1 *m, struct zwlr_output_head_v1 *handle)
{
	DvWl *wl = data;
	struct Head *h = wl->nheads < DV_MAXHEADS ? calloc(1, sizeof *h) : NULL;

	if (!h) {
		zwlr_output_head_v1_destroy(handle);
		return;
	}
	h->wl = wl;
	h->handle = handle;
	h->h.scale = 1;
	wl->heads[wl->nheads++] = h;
	zwlr_output_head_v1_add_listener(handle, &headlistener, h);
}

static void
headsdone(void *data, struct zwlr_output_manager_v1 *m, uint32_t serial)
{
	DvWl *wl = data;

	wl->headserial = serial;
	if (wl->headschanged)
		wl->headschanged(wl->headsdata);
}

static void
headsfinished(void *data, struct zwlr_output_manager_v1 *m)
{
	DvWl *wl = data;

	zwlr_output_manager_v1_destroy(m);
	wl->headmanager = NULL;
}

static const struct zwlr_output_manager_v1_listener headslistener = {
	.head = headsnew, .done = headsdone, .finished = headsfinished,
};

static void
headsclose(DvWl *wl)
{
	while (wl->nheads > 0)
		headfree(wl->heads[--wl->nheads]);
	if (wl->headmanager)
		zwlr_output_manager_v1_destroy(wl->headmanager);
	wl->headmanager = NULL;
}

int
dv_wheads(DvWl *wl, void (*changed)(void *data), void *data)
{
	if (!wl->headsname)
		return 0;
	if (!wl->headmanager) {
		wl->headmanager = wl_registry_bind(wl->registry, wl->headsname, &zwlr_output_manager_v1_interface,
		                                   wl->headsversion);
		zwlr_output_manager_v1_add_listener(wl->headmanager, &headslistener, wl);
		wl_display_roundtrip(wl->display);
	}
	wl->headschanged = changed;
	wl->headsdata = data;
	return 1;
}

int
dv_wheadlist(DvWl *wl, const DvWhead **list)
{
	int i, j;

	for (i = 0; i < wl->nheads; i++) {
		struct Head *h = wl->heads[i];
		struct HeadMode *m = headmodeof(h, h->current);
		DvWmode *view = realloc(h->view, (h->nmodes + 1) * sizeof *view);

		wl->headview[i] = h->h;
		wl->headview[i].modes = NULL;
		wl->headview[i].nmodes = 0;
		if (m)
			wl->headview[i].mode = m->m;
		if (!view)
			continue;
		h->view = view;
		for (j = 0; j < h->nmodes; j++)
			view[j] = h->modes[j].m;
		wl->headview[i].modes = view;
		wl->headview[i].nmodes = h->nmodes;
	}
	*list = wl->headview;
	return wl->nheads;
}

/* A configuration on its way to the compositor, until its answer. */
typedef struct {
	DvWl *wl;
	void (*done)(int result, void *data);
	void *data;
} HeadApply;

static void
headsanswer(HeadApply *a, struct zwlr_output_configuration_v1 *c, int result)
{
	zwlr_output_configuration_v1_destroy(c);
	if (a->done)
		a->done(result, a->data);
	free(a);
}

static void
headssucceeded(void *data, struct zwlr_output_configuration_v1 *c)
{
	headsanswer(data, c, 1);
}

static void
headsfailed(void *data, struct zwlr_output_configuration_v1 *c)
{
	headsanswer(data, c, 0);
}

static void
headscancelled(void *data, struct zwlr_output_configuration_v1 *c)
{
	headsanswer(data, c, -1);
}

static const struct zwlr_output_configuration_v1_listener headsapplylistener = {
	.succeeded = headssucceeded, .failed = headsfailed, .cancelled = headscancelled,
};

int
dv_wheadapply(DvWl *wl, const DvWhead *want, int n, void (*done)(int result, void *data), void *data)
{
	struct zwlr_output_configuration_v1 *c;
	HeadApply *a;
	int i, j, k;

	if (!wl->headmanager || !wl->nheads || !(a = calloc(1, sizeof *a)))
		return 0;
	*a = (HeadApply){ wl, done, data };
	c = zwlr_output_manager_v1_create_configuration(wl->headmanager, wl->headserial);
	zwlr_output_configuration_v1_add_listener(c, &headsapplylistener, a);
	/* every head must be in it, or it's an error: one not asked about
	 * stays as it is */
	for (i = 0; i < wl->nheads; i++) {
		struct Head *h = wl->heads[i];
		struct HeadMode *now = headmodeof(h, h->current), *m = NULL;
		struct zwlr_output_configuration_head_v1 *ch;
		const DvWhead *w = &h->h;

		for (j = 0; j < n; j++)
			if (!strcmp(want[j].name, h->h.name))
				w = &want[j];
		if (!w->enabled) {
			zwlr_output_configuration_v1_disable_head(c, h->handle);
			continue;
		}
		ch = zwlr_output_configuration_v1_enable_head(c, h->handle);
		if (w != &h->h && w->mode.w > 0 && (!now || now->m.w != w->mode.w || now->m.h != w->mode.h ||
		                                    now->m.mhz != w->mode.mhz)) {
			for (k = 0; k < h->nmodes && !m; k++)
				if (h->modes[k].m.w == w->mode.w && h->modes[k].m.h == w->mode.h && h->modes[k].m.mhz == w->mode.mhz)
					m = &h->modes[k];
			if (m)
				zwlr_output_configuration_head_v1_set_mode(ch, m->handle);
			else
				zwlr_output_configuration_head_v1_set_custom_mode(ch, w->mode.w, w->mode.h, w->mode.mhz);
		}
		zwlr_output_configuration_head_v1_set_position(ch, w->x, w->y);
		zwlr_output_configuration_head_v1_set_transform(ch, w->transform);
		if (w->scale > 0)
			zwlr_output_configuration_head_v1_set_scale(ch, wl_fixed_from_double(w->scale));
		zwlr_output_configuration_head_v1_destroy(ch);
	}
	zwlr_output_configuration_v1_apply(c);
	wl_display_flush(wl->display);
	return 1;
}

/* ---------------------------------------------------------- window pictures */

struct DvWcapture {
	DvWl *wl;
	DvWcapture *next;
	struct ext_image_capture_source_v1 *source;
	struct ext_image_copy_capture_session_v1 *session;
	struct ext_image_copy_capture_frame_v1 *frame;
	Buffer buf;
	int w, h;                       /* the size the compositor last asked for */
	uint32_t format;                /* ARGB8888 if offered, else XRGB8888, ABGR8888,
	                                   XBGR8888 (scenefx's only one); 0 none */
	int argb, xrgb, abgr, xbgr;     /* offered in this round of constraints */
	cairo_surface_t *pic;           /* the last picture, kept */
	void (*ready)(cairo_surface_t *pic, void *data);
	void *data;
};

static void capturenext(DvWcapture *c);

static void
csize(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t w, uint32_t h)
{
	DvWcapture *c = data;

	c->w = w, c->h = h;
}

static void
cformat(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t format)
{
	DvWcapture *c = data;

	if (format == WL_SHM_FORMAT_ARGB8888)
		c->argb = 1;
	else if (format == WL_SHM_FORMAT_XRGB8888)
		c->xrgb = 1;
	else if (format == WL_SHM_FORMAT_ABGR8888)
		c->abgr = 1;
	else if (format == WL_SHM_FORMAT_XBGR8888)
		c->xbgr = 1;
}

static void cdmabufdevice(void *data, struct ext_image_copy_capture_session_v1 *s, struct wl_array *dev) {}
static void cdmabufformat(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t f, struct wl_array *m) {}

/* The constraints are in (again, after a resize): a buffer to suit them, and
 * a frame if none is under way. */
static void
cdone(void *data, struct ext_image_copy_capture_session_v1 *s)
{
	DvWcapture *c = data;
	uint32_t format = c->argb ? WL_SHM_FORMAT_ARGB8888 : c->xrgb ? WL_SHM_FORMAT_XRGB8888
		: c->abgr ? WL_SHM_FORMAT_ABGR8888 : c->xbgr ? WL_SHM_FORMAT_XBGR8888 : 0;

	c->argb = c->xrgb = c->abgr = c->xbgr = 0;
	if (!format || c->w <= 0 || c->h <= 0)
		return;
	if (c->buf.buffer && (c->buf.w != c->w || c->buf.h != c->h || format != c->format))
		bufferfree(&c->buf);
	c->format = format;
	/* a picture asked for at the old size never comes while the window
	 * is still: it is asked for again */
	if (!c->buf.buffer && c->frame) {
		ext_image_copy_capture_frame_v1_destroy(c->frame);
		c->frame = NULL;
	}
	if (!c->buf.buffer && buffernewformat(c->wl, &c->buf, c->w, c->h, format) < 0) {
		bufferfree(&c->buf);
		return;
	}
	if (!c->frame)
		capturenext(c);
}

static void
cstopped(void *data, struct ext_image_copy_capture_session_v1 *s)
{
	DvWcapture *c = data;

	/* the window went: the last picture stays until it's stopped */
	if (c->frame)
		ext_image_copy_capture_frame_v1_destroy(c->frame);
	c->frame = NULL;
	ext_image_copy_capture_session_v1_destroy(c->session);
	c->session = NULL;
}

static const struct ext_image_copy_capture_session_v1_listener sessionlistener = {
	csize, cformat, cdmabufdevice, cdmabufformat, cdone, cstopped,
};

static void ftransform(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t t) {}
static void fdamage(void *data, struct ext_image_copy_capture_frame_v1 *f, int32_t x, int32_t y, int32_t w, int32_t h) {}
static void fpresented(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t hi, uint32_t lo, uint32_t ns) {}

/* A picture: copied out of the buffer, handed over, and the next asked for
 * (the compositor sends it once the window has changed). */
static void
fready(void *data, struct ext_image_copy_capture_frame_v1 *f)
{
	DvWcapture *c = data;
	int bgr = c->format == WL_SHM_FORMAT_ABGR8888 || c->format == WL_SHM_FORMAT_XBGR8888;
	cairo_format_t cf = c->format == WL_SHM_FORMAT_XRGB8888 || c->format == WL_SHM_FORMAT_XBGR8888
		? CAIRO_FORMAT_RGB24 : CAIRO_FORMAT_ARGB32;
	uint32_t *from, *to;
	int x, y, stride;

	ext_image_copy_capture_frame_v1_destroy(f);
	c->frame = NULL;
	if (!c->pic || cairo_image_surface_get_width(c->pic) != c->buf.w ||
	    cairo_image_surface_get_height(c->pic) != c->buf.h || cairo_image_surface_get_format(c->pic) != cf) {
		if (c->pic)
			cairo_surface_destroy(c->pic);
		c->pic = cairo_image_surface_create(cf, c->buf.w, c->buf.h);
	}
	/* pixel for pixel, whatever scale the program gave the last one; cairo's
	 * pixels are ARGB, so from ABGR red and blue trade places */
	cairo_surface_set_device_scale(c->pic, 1, 1);
	cairo_surface_flush(c->pic);
	stride = cairo_image_surface_get_stride(c->pic);
	for (y = 0; y < c->buf.h; y++) {
		from = (uint32_t *)((char *)c->buf.data + (size_t)y * cairo_image_surface_get_stride(c->buf.cairo));
		to = (uint32_t *)(cairo_image_surface_get_data(c->pic) + (size_t)y * stride);
		if (!bgr)
			memcpy(to, from, c->buf.w * 4);
		else
			for (x = 0; x < c->buf.w; x++)
				to[x] = (from[x] & 0xff00ff00) | (from[x] & 0xff) << 16 | (from[x] >> 16 & 0xff);
	}
	cairo_surface_mark_dirty(c->pic);
	capturenext(c);
	if (c->ready)
		c->ready(c->pic, c->data);
}

static void
ffailed(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason)
{
	DvWcapture *c = data;

	ext_image_copy_capture_frame_v1_destroy(f);
	c->frame = NULL;
	/* new constraints come with a done, which starts the next; stopped is
	 * the session's own event; anything else, try once more */
	if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN)
		capturenext(c);
}

static const struct ext_image_copy_capture_frame_v1_listener framelistener = {
	ftransform, fdamage, fpresented, fready, ffailed,
};

static void
capturenext(DvWcapture *c)
{
	if (!c->session || !c->buf.buffer || c->frame || (c->wl->capturehold && c->pic))
		return;
	c->frame = ext_image_copy_capture_session_v1_create_frame(c->session);
	ext_image_copy_capture_frame_v1_add_listener(c->frame, &framelistener, c);
	ext_image_copy_capture_frame_v1_attach_buffer(c->frame, c->buf.buffer);
	ext_image_copy_capture_frame_v1_damage_buffer(c->frame, 0, 0, c->buf.w, c->buf.h);
	ext_image_copy_capture_frame_v1_capture(c->frame);
}

DvWcapture *
dv_wcapture(DvWl *wl, const char *id, void (*ready)(cairo_surface_t *pic, void *data), void *data)
{
	struct Toplevel *t = NULL;
	DvWcapture *c;
	int i;

	if (!wl->sourcesname || !wl->copyname)
		return NULL;
	for (i = 0; i < wl->ntoplevels && !t; i++)
		if (!strcmp(wl->toplevels[i].now.id, id))
			t = &wl->toplevels[i];
	if (!t || !(c = calloc(1, sizeof *c)))
		return NULL;
	if (!wl->sources)
		wl->sources = wl_registry_bind(wl->registry, wl->sourcesname,
			&ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
	if (!wl->copier)
		wl->copier = wl_registry_bind(wl->registry, wl->copyname, &ext_image_copy_capture_manager_v1_interface, 1);
	c->wl = wl;
	c->ready = ready;
	c->data = data;
	c->source = ext_foreign_toplevel_image_capture_source_manager_v1_create_source(wl->sources, t->handle);
	c->session = ext_image_copy_capture_manager_v1_create_session(wl->copier, c->source, 0);
	ext_image_copy_capture_session_v1_add_listener(c->session, &sessionlistener, c);
	c->next = wl->captures;
	wl->captures = c;
	return c;
}

void
dv_wcapturehold(DvWl *wl, int hold)
{
	DvWcapture *c;

	if (wl->capturehold == !!hold)
		return;
	wl->capturehold = !!hold;
	for (c = wl->captures; c && !hold; c = c->next)
		capturenext(c);
}

void
dv_wcapturestop(DvWcapture *c)
{
	DvWcapture **p;

	if (!c)
		return;
	for (p = &c->wl->captures; *p; p = &(*p)->next)
		if (*p == c) {
			*p = c->next;
			break;
		}
	if (c->frame)
		ext_image_copy_capture_frame_v1_destroy(c->frame);
	if (c->session)
		ext_image_copy_capture_session_v1_destroy(c->session);
	ext_image_capture_source_v1_destroy(c->source);
	bufferfree(&c->buf);
	if (c->pic)
		cairo_surface_destroy(c->pic);
	free(c);
}
