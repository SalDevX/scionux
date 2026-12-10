#include <fcntl.h>
#include <limits.h>
#include <sys/inotify.h>
#include <sys/stat.h>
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
/* blur behind translucent windows. Set num_passes to 0 to disable it: off,
 * since three passes at 2880x1800 lagged on the Iris Pro (2026-12-10) */
static const struct blur_data blur_data    = { .num_passes = 0, .radius = 5, .noise = 0.02f,
                                               .brightness = 0.9f, .contrast = 0.9f, .saturation = 1.1f };

/* tagging - TAGCOUNT must be no greater than 31 */
#define TAGCOUNT (9)

/* logging */
static int log_level = WLR_ERROR;

static const Rule rules[] = {
	/* app_id             title       tags mask     isfloating   monitor */
	{ "devos-console",    NULL,       0,            1,           -1 }, /* the drop-down agent console floats */
	{ "devos-ask",        NULL,       0,            1,           -1 }, /* and so do quick answers */
    /* default/example rule: can be changed but cannot be eliminated; at least one rule must exist */
};

/* Gaps, as in Omarchy: 10px around the screen edge and between windows.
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

/* Omarchy's default tiling (Hyprland's dwindle): each new window takes half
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

/* Theme. devos-theme renders the theme's colours to
 * ~/.local/state/devos/theme/dwl-colors, one "<name> 0xRRGGBBAA" a line, and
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
	snprintf(path, sizeof(path), "%s/.local/state/devos/theme/dwl-colors", home);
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

static int
themechanged(int fd, uint32_t mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	const struct inotify_event *event;
	Client *c, *focused;
	ssize_t len;
	char *p;
	int changed = 0;

	while ((len = read(fd, buf, sizeof(buf))) > 0) {
		for (p = buf; p < buf + len; p += sizeof(*event) + event->len) {
			event = (const struct inotify_event *)p;
			if (event->len && !strcmp(event->name, "theme.name"))
				changed = 1;
		}
	}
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

static void
setuptheme(struct wl_event_loop *loop)
{
	const char *home = getenv("HOME");
	char path[PATH_MAX];
	int fd;

	/* The bar's requests, once the loop runs (see setuprequests below). */
	wl_event_loop_add_idle(loop, setuprequests, loop);
	loadtheme();
	if (!home)
		return;
	snprintf(path, sizeof(path), "%s/.local/state/devos", home);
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
	{ "[@]",      dwindle },     /* Omarchy's tiling */
	{ "[]=",      tilegaps },    /* dwm's main-and-stack */
	{ "[M]",      monoclegaps },
	{ "><>",      NULL },        /* no layout function means floating behavior */
};

/* monitors */
/* (x=-1, y=-1) is reserved as an "autoconfigure" monitor position indicator
 * WARNING: negative values other than (-1, -1) cause problems with Xwayland clients due to
 * https://gitlab.freedesktop.org/xorg/xserver/-/issues/899 */
static const MonitorRule monrules[] = {
   /* name        mfact  nmaster scale layout       rotate/reflect                x    y
    * example of a HiDPI laptop monitor:
    { "eDP-1",    0.5f,  1,      2,    &layouts[0], WL_OUTPUT_TRANSFORM_NORMAL,   -1,  -1 }, */
	{ "eDP-1",    0.5f,  1,      2,    &layouts[0], WL_OUTPUT_TRANSFORM_NORMAL,   -1,  -1 }, /* Retina panel at 2x */
	{ NULL,       0.5f,  1,      1,    &layouts[0], WL_OUTPUT_TRANSFORM_NORMAL,   -1,  -1 },
	/* default monitor rule: can be changed but cannot be eliminated; at least one monitor rule must exist */
};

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
static const double accel_speed = 0.0;

/* You can choose between:
LIBINPUT_CONFIG_TAP_MAP_LRM -- 1/2/3 finger tap maps to left/right/middle
LIBINPUT_CONFIG_TAP_MAP_LMR -- 1/2/3 finger tap maps to left/middle/right
*/
static const enum libinput_config_tap_button_map button_map = LIBINPUT_CONFIG_TAP_MAP_LRM;

/* Keybindings follow Omarchy's planes (manual/10-hotkeys.md in Omarchy):
 *   Super + key               the system: windows, tags, layouts, menus
 *   Super + Shift + key       apps
 *   Super + Ctrl + key        panels and system menus
 *   Super + Ctrl + Alt + key  quick actions
 * Adding Alt gives a variant of the same binding. Super is the Command key. */
#define MODKEY WLR_MODIFIER_LOGO
#define SHIFT  WLR_MODIFIER_SHIFT
#define CTRL   WLR_MODIFIER_CTRL
#define ALT    WLR_MODIFIER_ALT

/* Omarchy's workspaces are dwl's tags. Super + Shift + number moves a window
 * and follows it, as in Omarchy; with Alt it moves without following. Ctrl
 * adds dwm's own tag tricks: show a second tag alongside, or put a window on
 * two tags. */
#define TAGKEYS(KEY,TAG) \
	{ MODKEY,                KEY, view,       {.ui = 1 << TAG} }, \
	{ MODKEY|SHIFT,          KEY, tagfollow,  {.ui = 1 << TAG} }, \
	{ MODKEY|SHIFT|ALT,      KEY, tag,        {.ui = 1 << TAG} }, \
	{ MODKEY|CTRL,           KEY, toggleview, {.ui = 1 << TAG} }, \
	{ MODKEY|CTRL|SHIFT,     KEY, toggletag,  {.ui = 1 << TAG} }

/* helper for spawning shell commands in the pre dwm-5.0 fashion */
#define SHCMD(cmd) { .v = (const char*[]){ "/bin/sh", "-c", cmd, NULL } }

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
	view(&next);
}

/* Steps through the layouts above, wrapping around, like Omarchy's Super + L. */
static void
cyclelayout(const Arg *arg)
{
	int n = (int)LENGTH(layouts), i;
	Arg next;

	if (!selmon)
		return;
	for (i = 0; i < n && &layouts[i] != selmon->lt[selmon->sellt]; i++);
	next.v = &layouts[(i + n + arg->i) % n];
	setlayout(&next);
}

/* Requests from the bar (bar/devos-bar) and the dock (dock/devos-dock), what
 * dwm takes as client messages to the root: a line each, "view <tag>" (from
 * 0), "layout <+1|-1>", "cycle <window>...", "close <window>", "send
 * <window> <tag>" (windows by their ext-foreign-toplevel identifier),
 * "windows" (Mission Control's snapshot), "captured" (it has begun
 * capturing windows), "carry <tag>" (the focused window there, and the view
 * with it: the trackpad's four-finger swipe) or "console" (Super + `'s, for
 * the three-finger swipe up), written to the FIFO "request" in
 * the runtime folder,
 * $XDG_RUNTIME_DIR/devos-<WAYLAND_DISPLAY>/ (lib/run.c). A FIFO rather than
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

/* Mission Control's view of the windows (mission/devos-mission), written
 * to the runtime folder's "windows" when it asks: a first line with the
 * tags in view, then the selected monitor's box, then a line a window,
 * bottom to top (the least recently focused first), as
 *   identifier TAB tags TAB x y w h TAB border TAB floating fullscreen TAB title
 * boxes in layout coordinates, the border included. Replaced whole. */
static void
writewindows(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
	char path[PATH_MAX], tmp[PATH_MAX + 8], *t;
	Client *c;
	FILE *f;

	if (!run || !display || strchr(display, '/') || !selmon)
		return;
	snprintf(path, sizeof(path), "%s/devos-%s/windows", run, display);
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fprintf(f, "view %u\nmonitor %d %d %d %d\n", selmon->tagset[selmon->seltags],
		selmon->m.x, selmon->m.y, selmon->m.width, selmon->m.height);
	wl_list_for_each_reverse(c, &fstack, flink) {
		if (!c->foreign_toplevel_handle || !c->foreign_toplevel_handle->identifier || !c->mon)
			continue;
		fprintf(f, "%s\t%u\t%d %d %d %d\t%u\t%d %d\t", c->foreign_toplevel_handle->identifier, c->tags,
			c->geom.x, c->geom.y, c->geom.width, c->geom.height, c->bw, c->isfloating, c->isfullscreen);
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

static void toggleconsole(const Arg *arg);

static void
request(const char *line)
{
	unsigned int tag;
	int dir;
	char ids[sizeof(requestbuf)];
	Client *c;
	Monitor *m;
	Arg a;

	if (sscanf(line, "view %u", &tag) == 1 && tag < TAGCOUNT) {
		a.ui = 1u << tag;
		view(&a);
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
	} else if (!strcmp(line, "windows")) {
		writewindows();
	} else if (!strcmp(line, "captured")) {
		/* Mission Control has captures on windows now: dwl lets a hidden
		 * window draw for one, but only decides so when it arranges */
		wl_list_for_each(m, &mons, link)
			arrange(m);
	} else if (sscanf(line, "send %63s %u", ids, &tag) == 2 && (c = clientbyid(ids))) {
		sendto(c, tag);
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
	if (!run || !display || strchr(display, '/'))
		return;
	snprintf(path, sizeof(path), "%s/devos-%s", run, display);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/devos-%s/request", run, display);
	unlink(path);
	/* Held open for writing too, so it never reads as ended. */
	if (mkfifo(path, 0600) < 0 || (fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0)
		return;
	wl_event_loop_add_fd(data, fd, WL_EVENT_READABLE, requestread, NULL);
}

/* The drop-down console (Omarchy's Quake console): Super + ` brings it down
 * over the current tag with the default agent in it, starting it the first
 * time, and puts it away again. Put away, it waits on a tag no key shows. */
#define CONSOLE_APPID "devos-console"
#define CONSOLE_HIDDEN (1u << TAGCOUNT)
static const char *consolecmd[] = { "foot", "--app-id", CONSOLE_APPID, "devos-agent", "run", NULL };

static Client *
findconsole(void)
{
	Client *c;
	const char *appid;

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

/* commands */
static const char *termcmd[]    = { "foot", NULL };
static const char *menucmd[]    = { "devos-ui", "run", NULL }; /* devos-menu, or fuzzel */
static const char *browsercmd[] = { "brave", NULL };
static const char *privatecmd[] = { "brave", "--incognito", NULL };
static const char *filescmd[]   = { "thunar", NULL };
static const char *editorcmd[]  = { "foot", "nvim", NULL };
static const char *powercmd[]   = { "devos-dwl-power", NULL };
static const char *calccmd[]    = { "foot", "qalc", NULL };

/* The same scripts as dwm's: each changes the level and shows it on the OSD
 * (osd/devos-osd, on the overlay layer here). VOLUME also refreshes dwlb's
 * status until the bar is ported. */
#define KBD_LIGHT "devos-brightness keyboard "
#define SCREEN    "devos-brightness display "
#define VOLUME(v) "devos-volume " v "; devos-dwl-status refresh"

static const Key keys[] = {
	/* modifier                  key                       function          argument */

	/* Menus */
	{ MODKEY,                    XKB_KEY_space,            spawn,            {.v = menucmd} },
	{ MODKEY|ALT,                XKB_KEY_space,            spawn,            SHCMD("devos-dock apps 2>/dev/null || devos-ui run") }, /* the dock's app grid */
	{ 0,                         XKB_KEY_XF86LaunchA,      spawn,            SHCMD("devos-dashboard") }, /* Mission Control, F3 */
	{ MODKEY,                    XKB_KEY_Escape,           spawn,            {.v = powercmd} },

	/* Apps */
	{ MODKEY,                    XKB_KEY_Return,           spawn,            {.v = termcmd} },
	{ MODKEY|SHIFT,              XKB_KEY_Return,           spawn,            {.v = browsercmd} },
	{ MODKEY|SHIFT,              XKB_KEY_b,                spawn,            {.v = browsercmd} },
	{ MODKEY|SHIFT|ALT,          XKB_KEY_b,                spawn,            {.v = privatecmd} },
	{ MODKEY|SHIFT,              XKB_KEY_f,                spawn,            {.v = filescmd} },
	{ MODKEY|SHIFT,              XKB_KEY_n,                spawn,            {.v = editorcmd} },
	{ MODKEY|SHIFT,              XKB_KEY_q,                spawn,            {.v = calccmd} },

	/* AI: the default agent in a window, or dropped down as a console */
	{ MODKEY|SHIFT|CTRL,         XKB_KEY_a,                spawn,            SHCMD("devos-agent launch") },
	{ MODKEY,                    XKB_KEY_grave,            toggleconsole,    {0} },
	{ MODKEY|CTRL|ALT,           XKB_KEY_a,                spawn,            SHCMD("devos-ask") },
	{ ALT,                       XKB_KEY_space,            spawn,            SHCMD("devos-dictate toggle") },
	{ 0,                         XKB_KEY_XF86Calculator,   spawn,            {.v = calccmd} },

	/* Universal clipboard on the Command key, and its history */
	{ MODKEY,                    XKB_KEY_c,                spawn,            SHCMD("devos-dwl-clipboard copy") },
	{ MODKEY,                    XKB_KEY_v,                spawn,            SHCMD("devos-dwl-clipboard paste") },
	{ MODKEY,                    XKB_KEY_x,                spawn,            SHCMD("devos-dwl-clipboard cut") },
	{ MODKEY,                    XKB_KEY_a,                spawn,            SHCMD("devos-dwl-clipboard all") },
	{ MODKEY|CTRL,               XKB_KEY_v,                spawn,            SHCMD("devos-dwl-clipboard history") },

	/* Panels and system menus */
	{ MODKEY|CTRL,               XKB_KEY_c,                spawn,            SHCMD("devos-dwl-capture menu") },
	{ MODKEY|CTRL,               XKB_KEY_o,                spawn,            SHCMD("devos-dwl-toggle menu") },
	{ MODKEY|CTRL,               XKB_KEY_i,                spawn,            SHCMD("devos-dwl-toggle idle") },
	{ MODKEY|CTRL,               XKB_KEY_space,            spawn,            SHCMD("devos-background menu") },
	{ MODKEY|CTRL,               XKB_KEY_t,                spawn,            SHCMD("devos-theme menu") },
	{ MODKEY|SHIFT|CTRL,         XKB_KEY_space,            spawn,            SHCMD("devos-theme menu") },
	{ MODKEY|CTRL,               XKB_KEY_w,                spawn,            SHCMD("devos-background menu") },

	/* Capture: Print takes a region, Alt + Print records one (again to stop) */
	{ 0,                         XKB_KEY_Print,            spawn,            SHCMD("devos-dwl-capture screenshot") },
	{ MODKEY|CTRL|ALT,           XKB_KEY_c,                spawn,            SHCMD("devos-dwl-capture screenshot") },
	{ ALT,                       XKB_KEY_Print,            spawn,            SHCMD("devos-dwl-capture record") },
	{ MODKEY|SHIFT|CTRL|ALT,     XKB_KEY_c,                spawn,            SHCMD("devos-dwl-capture record-silent") },
	{ MODKEY,                    XKB_KEY_Print,            spawn,            SHCMD("devos-dwl-capture color") },
	{ MODKEY|CTRL,               XKB_KEY_Print,            spawn,            SHCMD("devos-dwl-capture text") },

	/* Notifications */
	/* devos-notify, as dwm's: a layer surface here (notify/). */
	{ MODKEY,                    XKB_KEY_comma,            spawn,            SHCMD("devos-notify invoke") },     /* its action */
	{ MODKEY|ALT,                XKB_KEY_comma,            spawn,            SHCMD("devos-notify dismiss") },
	{ MODKEY|SHIFT,              XKB_KEY_comma,            spawn,            SHCMD("devos-notify dismiss-all") },
	{ MODKEY|SHIFT|ALT,          XKB_KEY_comma,            spawn,            SHCMD("devos-notify history") },    /* the last few closed */
	{ MODKEY|CTRL,               XKB_KEY_comma,            spawn,            SHCMD("devos-notify keyboard") },   /* work the cards from the keys */
	{ MODKEY|CTRL|ALT,           XKB_KEY_comma,            spawn,            SHCMD("devos-dwl-toggle silence") },

	/* Windows */
	{ MODKEY,                    XKB_KEY_w,                killclient,       {0} },
	{ MODKEY,                    XKB_KEY_q,                killclient,       {0} },
	{ MODKEY,                    XKB_KEY_t,                togglefloating,   {0} },
	{ MODKEY,                    XKB_KEY_f,                togglefullscreen, {0} },
	{ MODKEY,                    XKB_KEY_j,                zoom,             {0} }, /* swap with the main window */
	{ MODKEY,                    XKB_KEY_Left,             focusstack,       {.i = -1} },
	{ MODKEY,                    XKB_KEY_Up,               focusstack,       {.i = -1} },
	{ MODKEY,                    XKB_KEY_Right,            focusstack,       {.i = +1} },
	{ MODKEY,                    XKB_KEY_Down,             focusstack,       {.i = +1} },
	{ ALT,                       XKB_KEY_Tab,              focusstack,       {.i = +1} },
	{ ALT|SHIFT,                 XKB_KEY_Tab,              focusstack,       {.i = -1} },

	/* Sizes: Super + minus / equal resize the main area, Shift changes how
	 * many windows share it. Alt makes the step smaller. */
	{ MODKEY,                    XKB_KEY_minus,            setmfact,         {.f = -0.05f} },
	{ MODKEY,                    XKB_KEY_equal,            setmfact,         {.f = +0.05f} },
	{ MODKEY|ALT,                XKB_KEY_minus,            setmfact,         {.f = -0.01f} },
	{ MODKEY|ALT,                XKB_KEY_equal,            setmfact,         {.f = +0.01f} },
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
	 * keyboard backlight, as in Omarchy. */
	{ 0,                         XKB_KEY_XF86AudioRaiseVolume,  spawn, SHCMD(VOLUME("+5")) },
	{ 0,                         XKB_KEY_XF86AudioLowerVolume,  spawn, SHCMD(VOLUME("-5")) },
	{ ALT,                       XKB_KEY_XF86AudioRaiseVolume,  spawn, SHCMD(VOLUME("+1")) },
	{ ALT,                       XKB_KEY_XF86AudioLowerVolume,  spawn, SHCMD(VOLUME("-1")) },
	{ 0,                         XKB_KEY_XF86AudioMute,         spawn, SHCMD(VOLUME("mute-toggle")) },
	{ 0,                         XKB_KEY_XF86AudioMicMute,      spawn, SHCMD("devos-mic-mute") },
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

	/* Media: through devos-media's daemon, with the OSD (playerctl without it) */
	{ 0,                         XKB_KEY_XF86AudioPlay,         spawn, SHCMD("devos-media play-pause") },
	{ 0,                         XKB_KEY_XF86AudioPause,        spawn, SHCMD("devos-media play-pause") },
	{ 0,                         XKB_KEY_XF86AudioNext,         spawn, SHCMD("devos-media next") },
	{ 0,                         XKB_KEY_XF86AudioPrev,         spawn, SHCMD("devos-media previous") },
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

static const Button buttons[] = {
	{ MODKEY, BTN_LEFT,   moveresize,     {.ui = CurMove} },
	{ MODKEY, BTN_MIDDLE, togglefloating, {0} },
	{ MODKEY, BTN_RIGHT,  moveresize,     {.ui = CurResize} },
};

/* Super + scroll steps through the tags, as in Omarchy */
static const Axis axes[] = {
	{ MODKEY, AxisUp,   shiftview, {.i = -1} },
	{ MODKEY, AxisDown, shiftview, {.i = +1} },
};
