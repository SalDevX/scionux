/*
 * wl-pointer: a pointer for testing in a headless dwl, which has none. One
 * virtual pointer (wlr-virtual-pointer) for the whole test, fed lines on
 * stdin, positions on a 1280x720 output (WLR_HEADLESS_OUTPUTS=1's size):
 *   move x y | click x y [button] | press x y [button] | release x y [button]
 *   | scroll x y steps | hscroll x y steps (press, moves and release make a
 *   drag), or nudge dx dy: a move from where it is, as a trackpad's, with
 *   which dwl's focus follows the pointer (a warp to x y doesn't move it)
 * tools/wl-test sets it up behind a FIFO. Never point it at a real session.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <linux/input-event-codes.h>
#include <wayland-client.h>
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

static struct zwlr_virtual_pointer_manager_v1 *mgr;
static struct wl_seat *seat;

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t v)
{
	if (!strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name))
		mgr = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name))
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
}
static void gremove(void *d, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener rl = { global, gremove };

/* One device for the whole test, fed lines from stdin:
 *   move x y | click x y [button] | scroll x y steps */
int main(int argc, char **argv)
{
	struct wl_display *dpy = wl_display_connect(NULL);
	struct zwlr_virtual_pointer_v1 *p;
	struct timespec ts;
	char cmd[16], line[128];
	int x, y, a, b;
	uint32_t t;

	wl_registry_add_listener(wl_display_get_registry(dpy), &rl, NULL);
	wl_display_roundtrip(dpy);
	p = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(mgr, seat);
	wl_display_roundtrip(dpy);
	while (fgets(line, sizeof line, stdin)) {
		a = 1;
		if ((sscanf(line, "%15s %d %d %d", cmd, &x, &y, &a)) < 3)
			continue;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		t = ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
		if (!strcmp(cmd, "nudge")) {
			zwlr_virtual_pointer_v1_motion(p, t, wl_fixed_from_int(x), wl_fixed_from_int(y));
			zwlr_virtual_pointer_v1_frame(p);
			wl_display_roundtrip(dpy);
			continue;
		}
		/* Time 0, as dwl expects of virtual pointers: it warps, then finds the
		 * surface; with a time it finds it before moving (one event late). */
		zwlr_virtual_pointer_v1_motion_absolute(p, 0, x, y, 1280, 720);
		zwlr_virtual_pointer_v1_frame(p);
		wl_display_roundtrip(dpy);
		if (!strcmp(cmd, "click")) {
			b = a == 3 ? BTN_RIGHT : a == 2 ? BTN_MIDDLE : BTN_LEFT;
			usleep(30000);
			zwlr_virtual_pointer_v1_button(p, t + 30, b, 1);
			zwlr_virtual_pointer_v1_frame(p);
			zwlr_virtual_pointer_v1_button(p, t + 40, b, 0);
			zwlr_virtual_pointer_v1_frame(p);
		} else if (!strcmp(cmd, "press") || !strcmp(cmd, "release")) {
			b = a == 3 ? BTN_RIGHT : a == 2 ? BTN_MIDDLE : BTN_LEFT;
			usleep(30000);
			zwlr_virtual_pointer_v1_button(p, t + 30, b, !strcmp(cmd, "press"));
			zwlr_virtual_pointer_v1_frame(p);
		} else if (!strcmp(cmd, "scroll") || !strcmp(cmd, "hscroll")) {
			zwlr_virtual_pointer_v1_axis_discrete(p, t + 10, *cmd == 'h', wl_fixed_from_int(15 * a), a);
			zwlr_virtual_pointer_v1_frame(p);
		}
		wl_display_roundtrip(dpy);
	}
	return 0;
}
