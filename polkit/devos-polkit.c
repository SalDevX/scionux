/* devos-polkit: Omarchy's polkit dialog (shell/plugins/polkit) for the dwm
 * session, in place of polkit-gnome's window.
 *
 *   devos-polkit                    the session's polkit agent
 *   devos-polkit --process <pid>    the agent for that process only (testing)
 *   devos-polkit --demo [message]   the dialog alone, without polkit (testing:
 *                                   Enter says "Checking...", then "Wrong")
 *
 * When something asks for authorization (pkexec, a mount, a package tool), a
 * card comes up in the middle of the screen over a dimmed scrim: a padlock
 * and one password field, with what's asked for in a pill above. Enter
 * checks it, through polkit's own helper and PAM; a wrong one shakes the card
 * and says "Wrong", and it asks again. Escape cancels; so does the Cancel
 * pill that shows once the pointer moves. PAM's own messages, such as
 * faillock's, show under what's asked for.
 *
 * It holds the keyboard and pointer while open. SIGUSR1 cancels the open
 * request: the lock screen sends it before locking, as it can't lock while
 * something else holds the keyboard.
 */
#define _GNU_SOURCE
#define POLKIT_AGENT_I_KNOW_API_IS_SUBJECT_TO_CHANGE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xinerama.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>
#include <polkitagent/polkitagent.h>
#include <glib-unix.h>
#include <ctype.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

/* --------------------------------------------------------------- the agent */

typedef struct { PolkitAgentListener parent; } Listener;
typedef struct { PolkitAgentListenerClass parent; } ListenerClass;

static GType listener_get_type(void);
G_DEFINE_TYPE(Listener, listener, POLKIT_AGENT_TYPE_LISTENER)

/* One request: polkit's, or the demo's. */
typedef struct {
	GTask *task;
	char *message, *cookie;
	PolkitIdentity *identity;
	GCancellable *cancellable;
	gulong cancelled;
} Request;

static GQueue queue = G_QUEUE_INIT;   /* requests waiting their turn */
static Request *req;                  /* the one shown */
static PolkitAgentSession *session;
static int demo;

/* ------------------------------------------------------------------ the ui */

static Display *dpy;
static int screen;
static Window root, win;
static Visual *visual;
static int depth;
static Colormap cmap;
static XIC xic;
static cairo_surface_t *surface;
static int shown, sw, sh, mx, my, mw, mh;

static double bg[3] = { 0x1a / 255.0, 0x1b / 255.0, 0x26 / 255.0 };
static double fg[3] = { 0xe0 / 255.0, 0xe0 / 255.0, 0xe0 / 255.0 };
static double accent[3] = { 0x33 / 255.0, 0xcc / 255.0, 0xff / 255.0 };
static double urgent[3] = { 0xa5 / 255.0, 0x55 / 255.0, 0x55 / 255.0 };

static char password[512];
static size_t passlen;
static int echo, required, submitted, errorflash, retrying;
static char *label, *program, *notice;   /* what's asked for, the command, PAM's word */
static double shake;                    /* the card's offset */
static gint64 shakestart;
static guint shakesrc, errorsrc, cancelsrc;
static int cancelrevealed, cancelhot, gatex = -1, gatey = -1;
static double cancelshown;              /* 0 to 1, eased */
static gint64 cancelstart;
static double cancelfrom;

static void startsession(void);
static void finish(int gained);
static void draw(void);

/* ----------------------------------------------------------------- helpers */

static void
parsehex(const char *s, double rgb[3])
{
	unsigned int r, g, b;

	if (s[0] == '#' && sscanf(s + 1, "%2x%2x%2x", &r, &g, &b) == 3) {
		rgb[0] = r / 255.0;
		rgb[1] = g / 255.0;
		rgb[2] = b / 255.0;
	}
}

/* The theme's colors.toml, as Omarchy's Color.qml reads it for polkit. */
static void
loadcolors(void)
{
	char path[4096], line[256], key[64], val[16];
	const char *home = getenv("HOME");
	FILE *f;

	snprintf(path, sizeof path, "%s/.local/state/omarchy/current/theme/colors.toml", home ? home : "");
	if (!(f = fopen(path, "r")))
		return;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, " %63[A-Za-z0-9_-] = \"%15[#0-9A-Fa-f]\"", key, val) != 2)
			continue;
		if (!strcmp(key, "background"))
			parsehex(val, bg);
		else if (!strcmp(key, "foreground"))
			parsehex(val, fg);
		else if (!strcmp(key, "accent"))
			parsehex(val, accent);
		else if (!strcmp(key, "red"))
			parsehex(val, urgent);
	}
	fclose(f);
}

static void
rgba(cairo_t *cr, const double c[3], double a)
{
	cairo_set_source_rgba(cr, c[0], c[1], c[2], a);
}

static void
roundrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	r = MIN(r, MIN(w, h) / 2);
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static PangoLayout *
layout(cairo_t *cr, const char *s, int px)
{
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_new();

	pango_font_description_set_family(fd, font);
	pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
	pango_layout_set_font_description(l, fd);
	pango_font_description_free(fd);
	pango_layout_set_text(l, s, -1);
	return l;
}

static double
bezier(double a, double b, double s)
{
	return 3 * a * (1 - s) * (1 - s) * s + 3 * b * (1 - s) * s * s + s * s * s;
}

/* Style.easeOut, the cubic bezier (0.23, 1, 0.32, 1). */
static double
easeout(double x)
{
	double lo = 0, hi = 1, s = x;
	int i;

	for (i = 0; i < 30; i++) {
		s = (lo + hi) / 2;
		if (bezier(0.23, 0.32, s) < x)
			lo = s;
		else
			hi = s;
	}
	return bezier(1.0, 1.0, s);
}

/* ------------------------------------------------------------------ labels */

static char *
singleline(const char *s)
{
	GRegex *re = g_regex_new("\\s+", 0, 0, NULL);
	char *out = g_regex_replace_literal(re, s ? s : "", -1, 0, " ", 0, NULL);

	g_regex_unref(re);
	return g_strstrip(out);
}

/* What the pill above the card says (PolkitModel.authorizationLabel), and
 * for pkexec the command it would run, on a line of its own. */
static void
labelfor(const char *message)
{
	GRegex *re;
	GMatchInfo *m;
	char *clean = singleline(message);

	g_free(label);
	g_free(program);
	label = program = NULL;
	re = g_regex_new("^Authentication is (?:needed|required) to run [`']([\\s\\S]+)[`'] as (?:the super user|user )",
	                 G_REGEX_CASELESS, 0, NULL);
	if (g_regex_match(re, message ? message : "", 0, &m)) {
		char *p = g_match_info_fetch(m, 1);

		program = singleline(p);
		g_free(p);
		label = g_strdup("Authorize running command");
	}
	g_match_info_free(m);
	g_regex_unref(re);
	if (!label) {
		re = g_regex_new("^Authentication is required to format (.+)$", G_REGEX_CASELESS, 0, NULL);
		if (g_regex_match(re, clean, 0, &m)) {
			char *what = g_match_info_fetch(m, 1);

			label = g_strdup_printf("Authorize formatting of %s", what);
			g_free(what);
		}
		g_match_info_free(m);
		g_regex_unref(re);
	}
	if (!label)
		label = g_strdup(*clean ? clean : needed);
	g_free(clean);
}

/* ------------------------------------------------------------------ drawing */

typedef struct { double x, y, w, h; } Box;

static Box
cardbox(void)
{
	int w = MIN(cardwidth, MAX(260, mw - 10)), h = fieldheight + 2 * padding;

	return (Box){ mx + (mw - w) / 2.0 + shake, my + (mh - h) / 2.0, w, h };
}

/* The pill above the card: what's asked for, the command, PAM's notice. */
static void
drawlabel(cairo_t *cr, Box card)
{
	PangoLayout *lines[3];
	const double *ink[3];
	double alpha[3], x, y;
	int n = 0, i, tw, th, w = 0, text = 0, h, maxw = mw - 10 - 2 * pillpad;

	lines[n] = layout(cr, label, program ? labelsize : smallsize);
	pango_layout_set_ellipsize(lines[n], program ? PANGO_ELLIPSIZE_END : PANGO_ELLIPSIZE_MIDDLE);
	ink[n] = fg, alpha[n++] = 1;
	if (program) {
		lines[n] = layout(cr, program, smallsize);
		pango_layout_set_ellipsize(lines[n], PANGO_ELLIPSIZE_MIDDLE);
		ink[n] = fg, alpha[n++] = programalpha;
	}
	if (notice) {
		lines[n] = layout(cr, notice, smallsize);
		pango_layout_set_ellipsize(lines[n], PANGO_ELLIPSIZE_END);
		ink[n] = urgent, alpha[n++] = 1;
	}
	for (i = 0; i < n; i++) {
		pango_layout_get_pixel_size(lines[i], &tw, &th);
		w = MAX(w, MIN(tw, maxw));
		text += th + (i ? 3 : 0);
	}
	h = MAX(28, text + (n > 1 ? 16 : 10));
	x = card.x - shake + (card.w - (w + 2 * pillpad)) / 2;
	y = card.y - pillgap - h;
	roundrect(cr, x, y, w + 2 * pillpad, h, radius);
	rgba(cr, bg, 1);
	cairo_fill(cr);
	y += (h - text) / 2.0;
	for (i = 0; i < n; i++) {
		pango_layout_set_width(lines[i], w * PANGO_SCALE);
		pango_layout_set_alignment(lines[i], PANGO_ALIGN_CENTER);
		pango_layout_get_pixel_size(lines[i], &tw, &th);
		rgba(cr, ink[i], alpha[i]);
		cairo_move_to(cr, x + pillpad, y);
		pango_cairo_show_layout(cr, lines[i]);
		y += th + 3;
		g_object_unref(lines[i]);
	}
}

static Box
cancelbox(cairo_t *cr, PangoLayout **out)
{
	Box card = cardbox();
	PangoLayout *l = layout(cr, "Cancel", smallsize);
	int tw, th;

	pango_layout_get_pixel_size(l, &tw, &th);
	if (out)
		*out = l;
	else
		g_object_unref(l);
	return (Box){ card.x - shake + (card.w - (tw + 24)) / 2.0, card.y + card.h + pillgap - 4 * (1 - cancelshown),
	              tw + 24, MAX(28, th + 10) };
}

static void
draw(void)
{
	cairo_t *cr;
	Box card, c;
	PangoLayout *l;
	double *ink = errorflash ? urgent : fg, fx, fy, fw;
	int tw, th;
	char *dots;
	size_t i, n;

	if (!shown)
		return;
	cr = cairo_create(surface);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	rgba(cr, bg, scrimalpha);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	card = cardbox();
	roundrect(cr, card.x, card.y, card.w, card.h, radius);
	rgba(cr, bg, 1);
	cairo_fill(cr);
	roundrect(cr, card.x + border / 2.0, card.y + border / 2.0, card.w - border, card.h - border, radius - border / 2.0);
	cairo_set_line_width(cr, border);
	rgba(cr, errorflash ? urgent : accent, 1);
	cairo_stroke(cr);

	/* The padlock. */
	l = layout(cr, "", textsize);
	pango_layout_get_pixel_size(l, &tw, &th);
	rgba(cr, errorflash ? urgent : accent, 1);
	cairo_move_to(cr, card.x + padding + (glyphcolumn - tw) / 2.0, card.y + padding + (fieldheight - th) / 2.0);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);

	/* The field: dots (or the text, when PAM asks for something it may show),
	 * else what it's waiting for. */
	fx = card.x + padding + glyphcolumn + glyphgap;
	fw = card.w - 2 * padding - glyphcolumn - glyphgap;
	fy = card.y + padding;
	cairo_save(cr);
	cairo_rectangle(cr, fx - 3, fy, fw + 3, fieldheight);
	cairo_clip(cr);
	if (passlen) {
		if (echo) {
			l = layout(cr, password, textsize);
		} else {
			n = g_utf8_strlen(password, passlen);
			dots = g_malloc(n * 3 + 1);
			for (i = 0; i < n; i++)
				memcpy(dots + 3 * i, "•", 3);
			dots[3 * n] = '\0';
			l = layout(cr, dots, textsize);
			g_free(dots);
		}
		pango_layout_get_pixel_size(l, &tw, &th);
		rgba(cr, ink, 1);
		cairo_move_to(cr, fx + MIN(0, fw - 4 - tw), fy + (fieldheight - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		if (!submitted && !errorflash) {
			rgba(cr, fg, 1);
			cairo_rectangle(cr, fx + MIN(tw + 1, fw - 3), fy + (fieldheight - 24) / 2.0, 2, 24);
			cairo_fill(cr);
		}
	} else {
		l = layout(cr, errorflash ? wrong : submitted ? checking : enterpassword, textsize);
		pango_layout_set_width(l, (int)fw * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
		pango_layout_get_pixel_size(l, &tw, &th);
		rgba(cr, ink, errorflash ? 1 : placeholderalpha);
		cairo_move_to(cr, fx, fy + (fieldheight - th) / 2.0);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		if (!submitted && !errorflash) {
			rgba(cr, fg, 1);
			cairo_rectangle(cr, fx - 3, fy + (fieldheight - 24) / 2.0, 2, 24);
			cairo_fill(cr);
		}
	}
	cairo_restore(cr);

	drawlabel(cr, card);

	/* Cancel, once the pointer has moved. */
	if (cancelshown > 0) {
		c = cancelbox(cr, &l);
		cairo_push_group(cr);
		roundrect(cr, c.x, c.y, c.w, c.h, radius);
		rgba(cr, bg, 1);
		cairo_fill_preserve(cr);
		if (cancelhot) {
			rgba(cr, fg, hoveralpha);
			cairo_fill(cr);
		}
		cairo_new_path(cr);
		pango_layout_get_pixel_size(l, &tw, &th);
		rgba(cr, fg, cancelhot ? 1 : cancelalpha);
		cairo_move_to(cr, c.x + (c.w - tw) / 2, c.y + (c.h - th) / 2);
		pango_cairo_show_layout(cr, l);
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, cancelshown);
		g_object_unref(l);
	}

	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	XFlush(dpy);
}

/* ------------------------------------------------------------ animations */

static gboolean
shaketick(gpointer data)
{
	double t = (g_get_monotonic_time() - shakestart) / 1000.0, from = 0, k;
	unsigned int i;

	for (i = 0; i < LENGTH(shakems); i++) {
		if (t < shakems[i]) {
			k = t / shakems[i];
			k = i == 1 ? (k < 0.5 ? 2 * k * k : 1 - pow(-2 * k + 2, 2) / 2) : 1 - (1 - k) * (1 - k);
			shake = from + (shakeoffset[i] - from) * k;
			draw();
			return G_SOURCE_CONTINUE;
		}
		t -= shakems[i];
		from = shakeoffset[i];
	}
	shake = 0;
	shakesrc = 0;
	draw();
	return G_SOURCE_REMOVE;
}

static gboolean
canceltick(gpointer data)
{
	double target = cancelrevealed ? 1 : 0, ms = cancelrevealed ? 180 : 120;
	double t = MIN(1, (g_get_monotonic_time() - cancelstart) / (ms * 1000));

	cancelshown = cancelfrom + (target - cancelfrom) * easeout(t);
	draw();
	if (t >= 1) {
		cancelsrc = 0;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void
revealcancel(int on)
{
	if (on == cancelrevealed)
		return;
	cancelrevealed = on;
	cancelfrom = cancelshown;
	cancelstart = g_get_monotonic_time();
	if (!on)
		gatex = gatey = -1;
	if (!cancelsrc)
		cancelsrc = g_timeout_add(16, canceltick, NULL);
}

static gboolean
errorover(gpointer data)
{
	errorsrc = 0;
	errorflash = 0;
	draw();
	return G_SOURCE_REMOVE;
}

/* A wrong password: the card shakes and says so, then asks again. */
static void
failed(void)
{
	submitted = 0;
	errorflash = 1;
	passlen = 0;
	password[0] = '\0';
	if (errorsrc)
		g_source_remove(errorsrc);
	errorsrc = g_timeout_add(errorms, errorover, NULL);
	shakestart = g_get_monotonic_time();
	if (!shakesrc)
		shakesrc = g_timeout_add(16, shaketick, NULL);
	draw();
}

/* ------------------------------------------------------------------ window */

static void
monitor(void)
{
	XineramaScreenInfo *info;
	Window w;
	int px = 0, py = 0, i, n, wx, wy;
	unsigned int mask;

	mx = my = 0;
	mw = sw;
	mh = sh;
	XQueryPointer(dpy, root, &w, &w, &px, &py, &wx, &wy, &mask);
	if (!XineramaIsActive(dpy) || !(info = XineramaQueryScreens(dpy, &n)))
		return;
	for (i = 0; i < n; i++)
		if (px >= info[i].x_org && px < info[i].x_org + info[i].width &&
		    py >= info[i].y_org && py < info[i].y_org + info[i].height) {
			mx = info[i].x_org;
			my = info[i].y_org;
			mw = info[i].width;
			mh = info[i].height;
		}
	XFree(info);
}

static int
grab(void)
{
	int i, pointer = 0, keyboard = 0;

	/* Another client may hold them a moment (a menu closing, a key held). */
	for (i = 0; i < 100 && !(pointer && keyboard); i++) {
		if (!pointer)
			pointer = XGrabPointer(dpy, win, False, ButtonPressMask | PointerMotionMask,
			                       GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess;
		if (!keyboard)
			keyboard = XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
		if (!(pointer && keyboard))
			usleep(10000);
	}
	if (!keyboard)
		fputs("devos-polkit: couldn't take the keyboard\n", stderr);
	return keyboard;
}

static void
showwindow(void)
{
	loadcolors();
	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	monitor();
	XMoveResizeWindow(dpy, win, 0, 0, sw, sh);
	cairo_xlib_surface_set_size(surface, sw, sh);
	XMapRaised(dpy, win);
	shown = 1;
	grab();
	if (xic)
		XSetICFocus(xic);
	draw();
}

static void
hidewindow(void)
{
	if (!shown)
		return;
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XUnmapWindow(dpy, win);
	XFlush(dpy);
	shown = 0;
}

static void
resetui(void)
{
	explicit_bzero(password, sizeof password);
	passlen = 0;
	echo = required = submitted = errorflash = retrying = 0;
	g_free(notice);
	notice = NULL;
	cancelrevealed = 0;
	cancelshown = 0;
	gatex = gatey = -1;
	shake = 0;
}

/* --------------------------------------------------------------- requests */

static void
onrequest(PolkitAgentSession *s, const char *prompt, gboolean echoon, gpointer data)
{
	echo = echoon;
	required = 1;
	submitted = 0;
	draw();
}

static void
onmessage(PolkitAgentSession *s, const char *text, gpointer data)
{
	g_free(notice);
	notice = singleline(text);
	if (!*notice) {
		g_free(notice);
		notice = NULL;
	}
	draw();
}

static void
endsession(void)
{
	if (!session)
		return;
	g_signal_handlers_disconnect_matched(session, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, &session);
	g_object_unref(session);
	session = NULL;
}

static void
oncompleted(PolkitAgentSession *s, gboolean gained, gpointer data)
{
	int asked = submitted;

	endsession();
	if (gained) {
		finish(1);
	} else if (asked) {
		/* Wrong: say so, and ask again, as polkit-gnome does. */
		failed();
		startsession();
	} else {
		/* The helper gave up before a password went in (faillock, say):
		 * leave its message up and wait for Escape. */
		required = 0;
		draw();
	}
}

static void
startsession(void)
{
	if (demo || !req)
		return;
	session = polkit_agent_session_new(req->identity, req->cookie);
	g_signal_connect(session, "request", G_CALLBACK(onrequest), &session);
	g_signal_connect(session, "show-error", G_CALLBACK(onmessage), &session);
	g_signal_connect(session, "show-info", G_CALLBACK(onmessage), &session);
	g_signal_connect(session, "completed", G_CALLBACK(oncompleted), &session);
	polkit_agent_session_initiate(session);
}

static void begin(void);
static gboolean beginlater(gpointer data) { begin(); return G_SOURCE_REMOVE; }

static void
freerequest(Request *r)
{
	if (r->cancellable && r->cancelled)
		g_cancellable_disconnect(r->cancellable, r->cancelled);
	g_clear_object(&r->cancellable);
	g_clear_object(&r->identity);
	g_free(r->message);
	g_free(r->cookie);
	g_free(r);
}

/* Done with the request shown: authorized, or not (cancelled). */
static void
finish(int gained)
{
	Request *r = req;

	endsession();
	req = NULL;
	resetui();
	hidewindow();
	if (r) {
		if (r->task) {
			if (gained)
				g_task_return_boolean(r->task, TRUE);
			else
				g_task_return_new_error(r->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED,
				                        "Authentication was cancelled");
			g_object_unref(r->task);
		}
		freerequest(r);
	}
	if (demo && !gained)
		exit(1);
	g_idle_add(beginlater, NULL);
}

static void
cancel(void)
{
	if (!req)
		return;
	if (session)
		polkit_agent_session_cancel(session);
	finish(0);
}

static gboolean cancellater(gpointer data) { cancel(); return G_SOURCE_REMOVE; }

/* polkitd took the request back (pkexec gave up, say). */
static void
oncancelled(GCancellable *c, gpointer data)
{
	Request *r = data;
	GList *l;

	if (r == req) {
		g_idle_add(cancellater, NULL);
		return;
	}
	if ((l = g_queue_find(&queue, r))) {
		g_queue_delete_link(&queue, l);
		g_task_return_new_error(r->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Cancelled");
		g_object_unref(r->task);
		r->cancelled = 0;  /* can't disconnect from inside the handler */
		freerequest(r);
	}
}

/* The next request in line, if none is shown. */
static void
begin(void)
{
	if (req || !(req = g_queue_pop_head(&queue)))
		return;
	resetui();
	labelfor(req->message);
	showwindow();
	if (demo)
		required = 1, draw();
	else
		startsession();
}

/* The demo's check: always wrong. */
static gboolean demowrong(gpointer data) { failed(); required = 1; return G_SOURCE_REMOVE; }

static void
submit(void)
{
	if (!required || submitted || errorflash)
		return;
	submitted = 1;
	required = 0;
	g_free(notice);
	notice = NULL;
	revealcancel(0);
	if (demo) {
		explicit_bzero(password, sizeof password);
		passlen = 0;
		draw();
		g_timeout_add(900, demowrong, NULL);
		return;
	}
	polkit_agent_session_response(session, password);
	explicit_bzero(password, sizeof password);
	passlen = 0;
	draw();
}

/* The identity to ask for: this user, if polkit allows it; else the first
 * it offers (the administrator's, for a user who isn't one). */
static PolkitIdentity *
pickidentity(GList *identities)
{
	GList *l;

	for (l = identities; l; l = l->next)
		if (POLKIT_IS_UNIX_USER(l->data) && polkit_unix_user_get_uid(l->data) == (gint)getuid())
			return g_object_ref(l->data);
	return identities ? g_object_ref(identities->data) : NULL;
}

static void
initiate(PolkitAgentListener *listener, const gchar *action, const gchar *message, const gchar *icon,
         PolkitDetails *details, const gchar *cookie, GList *identities, GCancellable *cancellable,
         GAsyncReadyCallback callback, gpointer data)
{
	Request *r = g_new0(Request, 1);

	r->task = g_task_new(listener, cancellable, callback, data);
	r->message = g_strdup(message);
	r->cookie = g_strdup(cookie);
	r->identity = pickidentity(identities);
	if (cancellable) {
		r->cancellable = g_object_ref(cancellable);
		r->cancelled = g_cancellable_connect(cancellable, G_CALLBACK(oncancelled), r, NULL);
	}
	if (!r->identity) {
		g_task_return_new_error(r->task, POLKIT_ERROR, POLKIT_ERROR_FAILED, "No identity to authenticate as");
		g_object_unref(r->task);
		freerequest(r);
		return;
	}
	g_queue_push_tail(&queue, r);
	begin();
}

static gboolean
initiatefinish(PolkitAgentListener *listener, GAsyncResult *res, GError **error)
{
	return g_task_propagate_boolean(G_TASK(res), error);
}

static void
listener_init(Listener *l)
{
}

static void
listener_class_init(ListenerClass *k)
{
	POLKIT_AGENT_LISTENER_CLASS(k)->initiate_authentication = initiate;
	POLKIT_AGENT_LISTENER_CLASS(k)->initiate_authentication_finish = initiatefinish;
}

/* ------------------------------------------------------------------ events */

static void
keypress(XKeyEvent *e)
{
	char buf[64];
	KeySym ks = NoSymbol;
	Status status;
	int n;

	if (xic)
		n = Xutf8LookupString(xic, e, buf, sizeof buf - 1, &ks, &status);
	else
		n = XLookupString(e, buf, sizeof buf - 1, &ks, NULL);
	n = MAX(n, 0);
	buf[n] = '\0';

	if (ks == XK_Escape) {
		cancel();
		return;
	}
	if (ks == XK_Return || ks == XK_KP_Enter) {
		submit();
		return;
	}
	if (submitted || errorflash || !required)
		return;
	revealcancel(0);   /* typing hides Cancel again (hideCancel) */
	if ((e->state & ControlMask) && (ks == XK_u || ks == XK_U)) {
		explicit_bzero(password, sizeof password);
		passlen = 0;
	} else if (ks == XK_BackSpace) {
		while (passlen > 0)
			if (((unsigned char)password[--passlen] & 0xC0) != 0x80)
				break;
		password[passlen] = '\0';
	} else if (n > 0 && !(e->state & ControlMask) && !iscntrl((unsigned char)buf[0]) &&
	           passlen + n < sizeof password - 1) {
		memcpy(password + passlen, buf, n);
		passlen += n;
		password[passlen] = '\0';
	}
	draw();
}

static int
inbox(Box b, int x, int y)
{
	return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

static Box
cancelhit(void)
{
	cairo_t *cr = cairo_create(surface);
	Box b = cancelbox(cr, NULL);

	cairo_destroy(cr);
	return b;
}

static void
motion(int x, int y)
{
	int hot;

	/* Cancel shows once the pointer has really moved (PointerMoveGate). */
	if (gatex < 0) {
		gatex = x;
		gatey = y;
	} else if (!cancelrevealed && hypot(x - gatex, y - gatey) >= pointergate) {
		revealcancel(1);
	}
	hot = cancelrevealed && inbox(cancelhit(), x, y);
	if (hot != cancelhot) {
		cancelhot = hot;
		draw();
	}
}

static void
press(XButtonEvent *e)
{
	if (e->button != Button1)
		return;
	if (cancelrevealed && inbox(cancelhit(), e->x, e->y))
		cancel();
	else if (!inbox(cardbox(), e->x, e->y))
		revealcancel(1);
}

static gboolean
xevents(gint fd, GIOCondition cond, gpointer data)
{
	XEvent ev;

	while (XPending(dpy)) {
		XNextEvent(dpy, &ev);
		if (XFilterEvent(&ev, None))
			continue;
		switch (ev.type) {
		case KeyPress:
			keypress(&ev.xkey);
			break;
		case MotionNotify:
			motion(ev.xmotion.x, ev.xmotion.y);
			break;
		case ButtonPress:
			press(&ev.xbutton);
			break;
		case Expose:
			if (!ev.xexpose.count)
				draw();
			break;
		}
	}
	return G_SOURCE_CONTINUE;
}

static gboolean
onusr1(gpointer data)
{
	cancel();
	return G_SOURCE_CONTINUE;
}

static void
setupx(void)
{
	XSetWindowAttributes wa = { 0 };
	XVisualInfo vi;
	XIM xim;
	Atom type, dialog;

	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-polkit: can't open the display\n", stderr);
		exit(1);
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	if (XMatchVisualInfo(dpy, screen, 32, TrueColor, &vi)) {
		visual = vi.visual;
		depth = vi.depth;
		cmap = XCreateColormap(dpy, root, visual, AllocNone);
	} else {
		visual = DefaultVisual(dpy, screen);
		depth = DefaultDepth(dpy, screen);
		cmap = DefaultColormap(dpy, screen);
	}
	wa.override_redirect = True;
	wa.background_pixel = 0;
	wa.border_pixel = 0;
	wa.colormap = cmap;
	wa.event_mask = KeyPressMask | ButtonPressMask | PointerMotionMask | ExposureMask;
	win = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, depth, InputOutput, visual,
	                    CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap | CWEventMask, &wa);
	XStoreName(dpy, win, "devos-polkit");
	XSetClassHint(dpy, win, &(XClassHint){ "devos-polkit", "devos-polkit" });
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	XChangeProperty(dpy, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&dialog, 1);
	surface = cairo_xlib_surface_create(dpy, win, visual, 1, 1);
	if ((xim = XOpenIM(dpy, NULL, NULL, NULL)))
		xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
		                XNClientWindow, win, XNFocusWindow, win, NULL);
	g_unix_fd_add(ConnectionNumber(dpy), G_IO_IN, xevents, NULL);
}

int
main(int argc, char *argv[])
{
	PolkitAgentListener *listener;
	PolkitSubject *subject;
	GError *err = NULL;
	GMainLoop *loop = g_main_loop_new(NULL, FALSE);
	gpointer handle;

	if (argc > 1 && !strcmp(argv[1], "--demo")) {
		Request *r = g_new0(Request, 1);

		demo = 1;
		setupx();
		r->message = g_strdup(argc > 2 ? argv[2] :
			"Authentication is needed to run `/usr/bin/pacman -Syu' as the super user");
		g_queue_push_tail(&queue, r);
		begin();
		g_main_loop_run(loop);
		return 0;
	}

	if (argc > 2 && !strcmp(argv[1], "--process"))
		subject = polkit_unix_process_new_for_owner(atoi(argv[2]), 0, getuid());
	else if (argc > 1)
		return fputs("usage: devos-polkit [--process pid | --demo [message]]\n", stderr), 2;
	else if (!(subject = polkit_unix_session_new_for_process_sync(getpid(), NULL, &err))) {
		fprintf(stderr, "devos-polkit: no login session: %s\n", err->message);
		return 1;
	}

	setupx();
	listener = g_object_new(listener_get_type(), NULL);
	handle = polkit_agent_listener_register(listener, POLKIT_AGENT_REGISTER_FLAGS_NONE, subject,
	                                        "/org/devos/PolkitAgent", NULL, &err);
	if (!handle) {
		fprintf(stderr, "devos-polkit: can't register as the polkit agent: %s\n", err->message);
		return 1;
	}
	g_unix_signal_add(SIGUSR1, onusr1, NULL);
	g_main_loop_run(loop);
	polkit_agent_listener_unregister(handle);
	return 0;
}
