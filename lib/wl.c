/*
 * libdevos: the Wayland half, beside x11.c. The only part that knows about
 * Wayland; its header half has no Wayland types, so a program needs none of
 * Wayland's headers. What a program draws with cairo goes into shared-memory
 * buffers here, on layer-shell surfaces: the role an override-redirect
 * window has on X (the bar, the dock, notifications, the OSD, popups).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "devos.h"

struct DvWl {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layershell;
};

typedef struct {
	struct wl_buffer *buffer;
	cairo_surface_t *cairo;
	void *data;
	size_t size;
	int w, h, busy;
} Buffer;

struct DvWsurface {
	DvWl *wl;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer;
	int w, h, configured, closed;
	int reqw, reqh;         /* asked for; w and h are what was configured */
	Buffer buf[2], *current;
	void (*configure)(DvWsurface *s, int w, int h, void *data);
	void *data;
};

/* ----------------------------------------------------------- the globals */

static void
global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
	DvWl *wl = data;

	if (!strcmp(interface, wl_compositor_interface.name))
		wl->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version < 4 ? version : 4);
	else if (!strcmp(interface, wl_shm_interface.name))
		wl->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (!strcmp(interface, zwlr_layer_shell_v1_interface.name))
		wl->layershell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
}

static void
globalremove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registrylistener = { global, globalremove };

DvWl *
dv_wopen(void)
{
	DvWl *wl = calloc(1, sizeof *wl);

	if (!wl || !(wl->display = wl_display_connect(NULL))) {
		free(wl);
		return NULL;
	}
	wl->registry = wl_display_get_registry(wl->display);
	wl_registry_add_listener(wl->registry, &registrylistener, wl);
	wl_display_roundtrip(wl->display);
	if (!wl->compositor || !wl->shm || !wl->layershell) {
		fputs("libdevos: the compositor has no layer shell\n", stderr);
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
	struct pollfd pfd[9];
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
	n = poll(pfd, nmore + 1, timeout);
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
	for (i = 0; i < nmore; i++)
		more[i].revents = n > 0 ? pfd[i + 1].revents : 0;
	return n < 0 ? 0 : n;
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

/* A w by h ARGB buffer in a memfd: premultiplied, as cairo's ARGB32. */
static int
buffernew(DvWl *wl, Buffer *b, int w, int h)
{
	struct wl_shm_pool *pool;
	int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, w), fd;

	b->size = (size_t)stride * h;
	if ((fd = memfd_create("devos-buffer", MFD_CLOEXEC)) < 0)
		return -1;
	if (ftruncate(fd, b->size) < 0 ||
	    (b->data = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) {
		b->data = NULL;
		close(fd);
		return -1;
	}
	pool = wl_shm_create_pool(wl->shm, fd, b->size);
	b->buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b->buffer, &bufferlistener, b);
	b->cairo = cairo_image_surface_create_for_data(b->data, CAIRO_FORMAT_ARGB32, w, h, stride);
	b->w = w;
	b->h = h;
	return 0;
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
	DvWsurface *s = calloc(1, sizeof *s);

	if (!s)
		return NULL;
	s->wl = wl;
	s->reqw = w;
	s->reqh = h;
	s->configure = configure;
	s->data = data;
	s->surface = wl_compositor_create_surface(wl->compositor);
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
dv_wcommit(DvWsurface *s)
{
	wl_surface_commit(s->surface);
}

int
dv_wconfigured(DvWsurface *s)
{
	return s->configured && !s->closed;
}

cairo_surface_t *
dv_wbuffer(DvWsurface *s)
{
	Buffer *b = NULL;
	int i;

	if (!dv_wconfigured(s) || s->w <= 0 || s->h <= 0)
		return NULL;
	for (i = 0; i < 2 && !b; i++)
		if (!s->buf[i].busy)
			b = &s->buf[i];
	if (!b)
		return NULL;    /* both on screen: draw on the next release */
	if (b->buffer && (b->w != s->w || b->h != s->h))
		bufferfree(b);
	if (!b->buffer && buffernew(s->wl, b, s->w, s->h) < 0) {
		bufferfree(b);
		return NULL;
	}
	s->current = b;
	return b->cairo;
}

void
dv_wpresent(DvWsurface *s)
{
	Buffer *b = s->current;

	if (!b)
		return;
	cairo_surface_flush(b->cairo);
	wl_surface_attach(s->surface, b->buffer, 0, 0);
	wl_surface_damage_buffer(s->surface, 0, 0, b->w, b->h);
	wl_surface_commit(s->surface);
	b->busy = 1;
	s->current = NULL;
}

void
dv_wdestroy(DvWsurface *s)
{
	if (!s)
		return;
	zwlr_layer_surface_v1_destroy(s->layer);
	wl_surface_destroy(s->surface);
	bufferfree(&s->buf[0]);
	bufferfree(&s->buf[1]);
	free(s);
}
