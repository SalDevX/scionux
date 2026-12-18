/*
 * sxn-lock: the lock screen, for the dwm and dwl sessions: the wallpaper blurred, and in the middle
 * of each screen one rounded field that says "Enter Password". Typing shows a
 * dot a key, Enter checks the password through PAM, and a wrong one shakes the
 * field and says so, with PAM's own message beneath when it has one (after 3
 * wrong tries pam_faillock refuses even the right password for a while).
 *
 *   sxn-lock [-f] [wallpaper]
 *   sxn-lock --cache <wallpaper>   blur it ahead of time (see cachepath)
 *
 * xss-lock runs it through session/sxn-dwm-lock, and waits for it: it exits
 * once the password is right. If it can't take the keyboard it exits at once
 * with 1, rather than show a lock that can't be typed into.
 *
 * On Wayland (WAYLAND_DISPLAY set) it locks through ext-session-lock: a lock
 * surface on every output, which the compositor keeps above everything and
 * gives the keyboard. If the compositor refuses (another locker holds it) it
 * exits with 1. -f, as swaylock's, returns once the session is locked and
 * goes on in the background, so swayidle's before-sleep can let sleep go
 * ahead. If the lock dies, the session stays locked until another locker
 * takes over: the protocol's rule, and the safe one.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/extensions/Xinerama.h>
#include <X11/extensions/Xrandr.h>
#include <cairo/cairo-xlib.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <pango/pangocairo.h>
#include <security/pam_appl.h>

#include "scionux.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

typedef struct {
	int x, y, w, h;
} Rect;

static Display *dpy;
static int screen;
static Window root, win;
static int sw, sh;                 /* the screen's size */
static Rect mons[16];
static int nmons;
static int rrbase = -1;            /* XRandR's first event */
static XIC xic;

static cairo_surface_t *xsurf;     /* the window */
static cairo_surface_t *backdrop;  /* the blurred wallpaper at full size */
static const char *wallpaperpath;

static DvTheme theme;

static char pw[256];               /* what's been typed, UTF-8 */
static size_t pwlen;
static int checkingnow;            /* the password is being checked */
static int failures;
static int failshown;              /* the field shows the failure */
static char notice[256];           /* PAM's message after a failure */
static char down[256];             /* keys held, to drop key repeat */

static int shaking;
static struct timespec shakestart;

/* On Wayland: the lock, and each output's surface with its own backdrop. */
static DvWl *wl;
static DvWlock *wlock;
typedef struct {
	DvWsurface *s;
	cairo_surface_t *backdrop;
	int w, h;
} Out;
static Out outs[16];
static int nouts;
static double xk = 1;              /* on X: the session's scale (dv_xscale), pixels to a unit */
static int wpending;               /* a backdrop still waits for the wallpaper */
static int dirty;                  /* something to draw */
static int ignorekeys;             /* keys typed while PAM thought */

/* ------------------------------------------------------------ the wallpaper */

/* The wallpaper, shrunk to cover the screen at 1/blurshrink of its size and
 * blurred there; makebackdrop stretches it back. Loading it that small also
 * lets the JPEG decoder skip most of the work. */
static cairo_surface_t *
loadwallpaper(int cw, int ch)
{
	cairo_surface_t *img, *small;
	GdkPixbuf *pb;
	const guchar *p;
	unsigned char *d;
	int iw, ih, lw, lh, n, ps, ds, x, y, i;
	double s;
	cairo_t *cr;

	if (!wallpaperpath || !*wallpaperpath || !gdk_pixbuf_get_file_info(wallpaperpath, &iw, &ih))
		return NULL;
	s = fmax((double)cw / iw, (double)ch / ih);
	lw = (int)ceil(iw * s);
	lh = (int)ceil(ih * s);
	if (!(pb = gdk_pixbuf_new_from_file_at_scale(wallpaperpath, lw < 1 ? 1 : lw, lh < 1 ? 1 : lh, TRUE, NULL)))
		return NULL;

	lw = gdk_pixbuf_get_width(pb);
	lh = gdk_pixbuf_get_height(pb);
	n = gdk_pixbuf_get_n_channels(pb);
	ps = gdk_pixbuf_get_rowstride(pb);
	p = gdk_pixbuf_read_pixels(pb);
	img = cairo_image_surface_create(CAIRO_FORMAT_RGB24, lw, lh);
	cairo_surface_flush(img);
	d = cairo_image_surface_get_data(img);
	ds = cairo_image_surface_get_stride(img);
	for (y = 0; y < lh; y++)
		for (x = 0; x < lw; x++) {
			const guchar *q = p + y * ps + x * n;
			*(uint32_t *)(d + y * ds + x * 4) = (uint32_t)q[0] << 16 | (uint32_t)q[1] << 8 | q[2];
		}
	cairo_surface_mark_dirty(img);
	g_object_unref(pb);

	small = cairo_image_surface_create(CAIRO_FORMAT_RGB24, cw, ch);
	cr = cairo_create(small);
	cairo_set_source_surface(cr, img, (cw - lw) / 2.0, (ch - lh) / 2.0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(img);

	cairo_surface_flush(small);
	for (i = 0; i < blurpasses; i++)
		dv_boxblur(cairo_image_surface_get_data(small), cw, ch, cairo_image_surface_get_stride(small), 2);
	cairo_surface_mark_dirty(small);
	return small;
}

/* gdk-pixbuf decodes through glycin, which starts a sandboxed decoder each
 * time: seconds, too slow for a lock that must be up before sleep. So the
 * small blurred wallpaper is kept as a PNG, which cairo reads at once,
 * named for the wallpaper, its date and size, and the screen's size.
 * `sxn-lock --cache` makes it at login and when the wallpaper changes. */
static int
cachepath(char *buf, size_t size, int cw, int ch)
{
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	char key[4200];
	unsigned long long h = 1469598103934665603ULL;
	struct stat st;
	size_t i;

	if (!wallpaperpath || !*wallpaperpath || stat(wallpaperpath, &st))
		return 0;
	snprintf(key, sizeof key, "%s|%lld|%lld|%dx%d", wallpaperpath,
	         (long long)st.st_mtime, (long long)st.st_size, cw, ch);
	for (i = 0; key[i]; i++)
		h = (h ^ (unsigned char)key[i]) * 1099511628211ULL;    /* FNV-1a */
	if (cache && *cache)
		snprintf(buf, size, "%s/scionux/lock-%016llx.png", cache, h);
	else
		snprintf(buf, size, "%s/.cache/scionux/lock-%016llx.png", home ? home : "", h);
	return 1;
}

static cairo_surface_t *
cachedwallpaper(int cw, int ch)
{
	cairo_surface_t *s;
	char path[4200];

	if (!cachepath(path, sizeof path, cw, ch) || access(path, R_OK))
		return NULL;
	s = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS &&
	    cairo_image_surface_get_width(s) == cw && cairo_image_surface_get_height(s) == ch)
		return s;
	cairo_surface_destroy(s);
	return NULL;
}

/* Saves it, in place of the one for an earlier wallpaper or screen. */
static void
savewallpaper(cairo_surface_t *small, int cw, int ch)
{
	char path[4200], tmp[4300], dir[4200], old[4500], *slash;
	struct dirent *e;
	DIR *d;

	if (!cachepath(path, sizeof path, cw, ch))
		return;
	snprintf(dir, sizeof dir, "%s", path);
	if (!(slash = strrchr(dir, '/')))
		return;
	*slash = '\0';
	if ((slash = strrchr(dir, '/'))) {
		*slash = '\0';
		mkdir(dir, 0755);    /* ~/.cache */
		*slash = '/';
	}
	mkdir(dir, 0755);
	if ((d = opendir(dir))) {
		while ((e = readdir(d)))
			if (!strncmp(e->d_name, "lock-", 5) && strstr(e->d_name, ".png")) {
				snprintf(old, sizeof old, "%s/%s", dir, e->d_name);
				unlink(old);
			}
		closedir(d);
	}
	snprintf(tmp, sizeof tmp, "%s.%d", path, (int)getpid());
	if (cairo_surface_write_to_png(small, tmp) == CAIRO_STATUS_SUCCESS)
		rename(tmp, path);
	else
		unlink(tmp);
}

/* What's behind the fields, drawn for a screen w by h: the theme's
 * background, and the blurred wallpaper over it, made like the surface like
 * (an image without one). With slow 0 it takes the wallpaper only from the
 * cache, and sets *pending if it's still to be loaded. */
static cairo_surface_t *
backdropfor(cairo_surface_t *like, int w, int h, int slow, int *pending)
{
	cairo_surface_t *small, *b;
	int cw = (w + blurshrink - 1) / blurshrink, ch = (h + blurshrink - 1) / blurshrink;
	cairo_t *cr;

	if (!(small = cachedwallpaper(cw, ch)) && wallpaperpath && *wallpaperpath) {
		if (slow && (small = loadwallpaper(cw, ch)))
			savewallpaper(small, cw, ch);
		if (!slow)
			*pending = 1;
	}

	b = like ? cairo_surface_create_similar(like, CAIRO_CONTENT_COLOR, w, h)
	         : cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cr = cairo_create(b);
	cairo_set_source_rgb(cr, theme.bg[0], theme.bg[1], theme.bg[2]);
	cairo_paint(cr);
	if (small) {
		cairo_scale(cr, (double)w / cw, (double)h / ch);
		cairo_set_source_surface(cr, small, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
		cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
		cairo_paint(cr);
		cairo_surface_destroy(small);
	}
	cairo_destroy(cr);
	return b;
}

/* The X window's backdrop, for the whole screen; returns 1 while the
 * wallpaper is still to be loaded. */
static int
makebackdrop(int slow)
{
	int pending = 0;

	if (backdrop)
		cairo_surface_destroy(backdrop);
	backdrop = backdropfor(xsurf, sw, sh, slow, &pending);
	return pending;
}

/* sxn-lock --cache <wallpaper>: makes the cached blur, and nothing else. */
static int
cacheonly(void)
{
	int cw = (sw + blurshrink - 1) / blurshrink, ch = (sh + blurshrink - 1) / blurshrink;
	cairo_surface_t *small;

	if ((small = cachedwallpaper(cw, ch))) {
		cairo_surface_destroy(small);
		return 0;
	}
	if (!(small = loadwallpaper(cw, ch)))
		return 1;
	savewallpaper(small, cw, ch);
	cairo_surface_destroy(small);
	return 0;
}

/* -------------------------------------------------------------- the screens */

static void
getmonitors(void)
{
	XineramaScreenInfo *info;
	int i, n = 0;

	nmons = 0;
	if (XineramaIsActive(dpy) && (info = XineramaQueryScreens(dpy, &n))) {
		for (i = 0; i < n && nmons < (int)LENGTH(mons); i++)
			mons[nmons++] = (Rect){ (int)round(info[i].x_org / xk), (int)round(info[i].y_org / xk),
			                        dv_pixels(info[i].width, 1 / xk), dv_pixels(info[i].height, 1 / xk) };
		XFree(info);
	}
	if (!nmons)
		mons[nmons++] = (Rect){ 0, 0, sw, sh };
}

/* ---------------------------------------------------------------- the field */

/* Where the shake has the field now, eased between the swings. */
static double
shakeoffset(void)
{
	double t, from = 0;
	size_t i;

	if (!shaking)
		return 0;
	t = dv_since(&shakestart);
	for (i = 0; i < LENGTH(shakex); i++) {
		if (t < shakems[i]) {
			double p = (1 - cos(M_PI * t / shakems[i])) / 2;
			return from + (shakex[i] - from) * p;
		}
		t -= shakems[i];
		from = shakex[i];
	}
	shaking = 0;
	return 0;
}

static PangoLayout *
layout(cairo_t *cr, const char *s, double px, int italic, double spacing)
{
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font);
	PangoAttrList *attrs;

	pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
	if (italic)
		pango_font_description_set_style(fd, PANGO_STYLE_ITALIC);
	pango_layout_set_font_description(l, fd);
	pango_font_description_free(fd);
	if (spacing > 0) {
		attrs = pango_attr_list_new();
		pango_attr_list_insert(attrs, pango_attr_letter_spacing_new((int)(spacing * PANGO_SCALE)));
		pango_layout_set_attributes(l, attrs);
		pango_attr_list_unref(attrs);
	}
	pango_layout_set_text(l, s, -1);
	return l;
}

/* A line of text centred in a box, cut short with an ellipsis if too long. */
static void
centred(cairo_t *cr, const char *s, double px, int italic, double x, double y, double w, double h)
{
	PangoLayout *l = layout(cr, s, px, italic, 0);
	int tw, th;

	pango_layout_set_width(l, (int)(w * PANGO_SCALE));
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
	pango_layout_get_pixel_size(l, &tw, &th);
	cairo_move_to(cr, x, y + (h - th) / 2.0);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

static size_t
utf8chars(const char *s, size_t n)
{
	size_t i, c = 0;

	for (i = 0; i < n; i++)
		c += ((unsigned char)s[i] & 0xC0) != 0x80;
	return c;
}

/* The password as dots, shrunk to fit once they outgrow the field so every
 * key still shows, and the cursor after them. */
static void
drawdots(cairo_t *cr, double x, double y, double w, double h)
{
	size_t i, n = utf8chars(pw, pwlen);
	char *dots = malloc(n * 3 + 1);
	PangoLayout *l;
	double scale = 1;
	int tw, th;

	if (!dots)
		return;
	for (i = 0; i < n; i++)
		memcpy(dots + i * 3, "\xe2\x97\x8f", 3);    /* ● */
	dots[n * 3] = '\0';

	l = layout(cr, dots, dotsize, 0, dotspacing);
	pango_layout_get_pixel_size(l, &tw, &th);
	if (tw > w - 4) {
		scale = (w - 4) / tw;
		g_object_unref(l);
		l = layout(cr, dots, floor(dotsize * scale) < 1 ? 1 : floor(dotsize * scale), 0, dotspacing * scale);
		pango_layout_get_pixel_size(l, &tw, &th);
	}
	cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
	cairo_move_to(cr, x + (w - tw) / 2.0, y + (h - th) / 2.0);
	pango_cairo_show_layout(cr, l);
	cairo_rectangle(cr, x + (w + tw) / 2.0, y + (h - th) / 2.0, 2, th);
	cairo_fill(cr);
	g_object_unref(l);
	free(dots);
}

static void
drawfield(cairo_t *cr, Rect m, double dx)
{
	double x = m.x + (m.w - fieldwidth) / 2.0 + dx, y = m.y + (m.h - fieldheight) / 2.0;
	double tx = x + outline + padding, tw = fieldwidth - 2 * (outline + padding);
	const double *border = failshown ? theme.urgent : theme.accent;
	char msg[64];

	dv_roundrect(cr, x, y, fieldwidth, fieldheight, radius);
	cairo_set_source_rgba(cr, theme.bg[0], theme.bg[1], theme.bg[2], fieldalpha);
	cairo_fill(cr);
	dv_roundrect(cr, x + outline / 2.0, y + outline / 2.0, fieldwidth - outline, fieldheight - outline, radius - outline / 2.0);
	cairo_set_line_width(cr, outline);
	cairo_set_source_rgb(cr, border[0], border[1], border[2]);
	cairo_stroke(cr);

	if (checkingnow) {
		cairo_set_source_rgb(cr, theme.fg[0], theme.fg[1], theme.fg[2]);
		centred(cr, checking, textsize, 0, tx, y, tw, fieldheight);
	} else if (pwlen) {
		drawdots(cr, tx, y, tw, fieldheight);
	} else if (failshown) {
		snprintf(msg, sizeof msg, failedfmt, failures);
		cairo_set_source_rgb(cr, theme.urgent[0], theme.urgent[1], theme.urgent[2]);
		centred(cr, msg, textsize, 1, tx, y, tw, fieldheight);
	} else {
		cairo_set_source_rgba(cr, theme.fg[0], theme.fg[1], theme.fg[2], placeholderalpha);
		centred(cr, placeholder, textsize, 0, tx, y, tw, fieldheight);
	}

	/* PAM's word on the failure, such as pam_faillock's lockout, beneath. */
	if (failshown && *notice) {
		PangoLayout *l = layout(cr, notice, noticesize, 1, 0);
		int nw, nh;

		pango_layout_set_width(l, fieldwidth * 2 * PANGO_SCALE);
		pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
		pango_layout_get_pixel_size(l, &nw, &nh);
		cairo_set_source_rgb(cr, theme.urgent[0], theme.urgent[1], theme.urgent[2]);
		cairo_move_to(cr, x + fieldwidth / 2.0 - fieldwidth, y + fieldheight + noticegap);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
}

/* One output's lock surface: its backdrop and its field. Returns 0 if it
 * couldn't draw now (not configured, or both buffers on screen). */
static int
wpaint(int i)
{
	cairo_surface_t *out;
	cairo_t *cr;

	if (!(out = dv_wbuffer(outs[i].s)))
		return 0;
	cr = cairo_create(out);
	cairo_push_group(cr);
	cairo_set_source_surface(cr, outs[i].backdrop, 0, 0);
	cairo_paint(cr);
	drawfield(cr, (Rect){ 0, 0, outs[i].w, outs[i].h }, shakeoffset());
	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	dv_wpresent(outs[i].s);
	return 1;
}

static void
wdraw(void)
{
	int i, all = 1;

	for (i = 0; i < nouts; i++)
		all &= wpaint(i);
	/* A buffer still on screen: its release wakes the loop to try again. */
	dirty = !all;
}

static void
draw(void)
{
	cairo_t *cr;
	double dx;
	int i;

	if (wl) {
		wdraw();
		return;
	}
	cr = cairo_create(xsurf);
	dx = shakeoffset();

	cairo_push_group(cr);
	cairo_set_source_surface(cr, backdrop, 0, 0);
	cairo_paint(cr);
	for (i = 0; i < nmons; i++)
		drawfield(cr, mons[i], dx);
	cairo_pop_group_to_source(cr);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(xsurf);
	XFlush(dpy);
}

/* ------------------------------------------------------------- the password */

static void
clearpassword(void)
{
	explicit_bzero(pw, sizeof pw);
	pwlen = 0;
}

static int
conversation(int n, const struct pam_message **msg, struct pam_response **resp, void *data)
{
	struct pam_response *r;
	int i;

	if (n <= 0 || !(r = calloc(n, sizeof *r)))
		return PAM_BUF_ERR;
	for (i = 0; i < n; i++) {
		switch (msg[i]->msg_style) {
		case PAM_PROMPT_ECHO_OFF:
		case PAM_PROMPT_ECHO_ON:
			if (!(r[i].resp = strdup(pw))) {
				while (i--)
					if (r[i].resp) {
						explicit_bzero(r[i].resp, strlen(r[i].resp));
						free(r[i].resp);
					}
				free(r);
				return PAM_BUF_ERR;
			}
			break;
		case PAM_ERROR_MSG:
		case PAM_TEXT_INFO:
			if (msg[i]->msg && *msg[i]->msg) {
				size_t len = strlen(notice);
				snprintf(notice + len, sizeof notice - len, "%s%s", len ? " " : "", msg[i]->msg);
			}
			break;
		}
	}
	*resp = r;
	return PAM_SUCCESS;
}

static int
authenticate(void)
{
	struct pam_conv conv = { conversation, NULL };
	struct passwd *user = getpwuid(getuid());
	pam_handle_t *pam;
	int r;

	notice[0] = '\0';
	if (!user || pam_start(pamservice, user->pw_name, &conv, &pam) != PAM_SUCCESS)
		return 0;
	r = pam_authenticate(pam, 0);
	if (r == PAM_SUCCESS)
		pam_setcred(pam, PAM_REFRESH_CRED);
	pam_end(pam, r);
	return r == PAM_SUCCESS;
}

/* Checks what's been typed. The field says "Checking…" meanwhile, and keys
 * pressed while PAM thinks are dropped, the field disabled. */
static int
submit(void)
{
	XEvent ev;
	int ok;

	checkingnow = 1;
	draw();
	if (wl)
		dv_wflush(wl);
	else
		XSync(dpy, False);
	ok = authenticate();
	clearpassword();
	checkingnow = 0;
	if (ok)
		return 1;

	failures++;
	failshown = 1;
	shaking = 1;
	clock_gettime(CLOCK_MONOTONIC, &shakestart);
	if (wl) {
		/* Whatever the compositor sent while PAM thought is read and
		 * dropped. */
		ignorekeys = 1;
		dv_wroundtrip(wl);
		ignorekeys = 0;
		return 0;
	}
	XSync(dpy, False);
	while (XCheckMaskEvent(dpy, KeyPressMask | KeyReleaseMask, &ev))
		;
	memset(down, 0, sizeof down);
	return 0;
}

/* A key, with its text (n bytes) and whether Ctrl is held; returns 1 once
 * the password is right. */
static int
keyact(KeySym ks, const char *buf, int n, int ctrl)
{
	if (checkingnow)
		return 0;

	switch (ks) {
	case XK_Return:
	case XK_KP_Enter:
		return pwlen ? submit() : 0;
	case XK_Escape:
		clearpassword();
		return 0;
	case XK_BackSpace:
		while (pwlen > 0)
			if (((unsigned char)pw[--pwlen] & 0xC0) != 0x80)
				break;
		pw[pwlen] = '\0';
		return 0;
	}
	if (ctrl) {
		if (ks == XK_u || ks == XK_U)
			clearpassword();
		return 0;
	}
	if (n > 0 && !iscntrl((unsigned char)buf[0]) && pwlen + n < sizeof pw - 1) {
		memcpy(pw + pwlen, buf, n);
		pwlen += n;
		pw[pwlen] = '\0';
		failshown = 0;
		notice[0] = '\0';
	}
	return 0;
}

/* Returns 1 once the password is right. */
static int
keypress(XKeyEvent *e)
{
	char buf[64];
	KeySym ks = NoSymbol;
	Status status;
	int n, repeat;

	if (dv_xlevelkey(e))
		return 0;

	if (xic)
		n = Xutf8LookupString(xic, e, buf, sizeof buf - 1, &ks, &status);
	else
		n = XLookupString(e, buf, sizeof buf - 1, &ks, NULL);
	if (n < 0)
		n = 0;
	buf[n] = '\0';

	/* A held key has no business typing a password, and the key that wakes
	 * the screen can be held a while; holding Backspace still clears. */
	repeat = down[e->keycode];
	down[e->keycode] = 1;
	if (repeat && ks != XK_BackSpace)
		return 0;
	repeat = keyact(ks, buf, n, e->state & ControlMask);
	explicit_bzero(buf, sizeof buf);
	return repeat;
}

/* --------------------------------------------------------------------- main */

static int
grab(Cursor cursor)
{
	int got = dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, cursor);

	if (!(got & DV_GRABKEYBOARD))
		fputs("sxn-lock: couldn't take the keyboard\n", stderr);
	else if (!(got & DV_GRABPOINTER))
		fputs("sxn-lock: couldn't take the pointer\n", stderr);
	return got == (DV_GRABKEYBOARD | DV_GRABPOINTER);
}

static void
resize(void)
{
	xk = dv_xscale(dpy);
	cairo_surface_set_device_scale(xsurf, xk, xk);
	sw = dv_pixels(DisplayWidth(dpy, screen), 1 / xk);
	sh = dv_pixels(DisplayHeight(dpy, screen), 1 / xk);
	dv_xplace(dpy, win, 0, 0, sw, sh, xk);
	dv_xresize(xsurf, sw, sh);
	getmonitors();
	makebackdrop(1);
}

/* ------------------------------------------------------------ on Wayland */

static int wunlocked;

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	int i;

	if (!w)
		return;
	for (i = 0; i < nouts && outs[i].s != s; i++)
		;
	if (i == nouts) {
		if (nouts == (int)LENGTH(outs))
			return;
		outs[nouts++] = (Out){ s, NULL, 0, 0 };
	}
	if (!outs[i].backdrop || outs[i].w != w || outs[i].h != h) {
		if (outs[i].backdrop)
			cairo_surface_destroy(outs[i].backdrop);
		outs[i].backdrop = backdropfor(NULL, w, h, 0, &wpending);
		outs[i].w = w;
		outs[i].h = h;
	}
	dirty = 1;
}

static void
winput(const DvWinput *e, void *data)
{
	if (e->type != DV_WKEY || ignorekeys || wunlocked)
		return;
	if (keyact(e->sym, e->text, strlen(e->text), e->mods & DV_WCTRL))
		wunlocked = 1;
	dirty = 1;
}

/* The outputs' surfaces come and go with the outputs; forget the gone. */
static void
wsync(void)
{
	DvWsurface **s;
	int n = dv_wlocksurfaces(wlock, &s), i, j;

	for (i = 0; i < nouts;) {
		for (j = 0; j < n && s[j] != outs[i].s; j++)
			;
		if (j < n) {
			i++;
			continue;
		}
		cairo_surface_destroy(outs[i].backdrop);
		outs[i] = outs[--nouts];
	}
}

/* ready, if not -1, is told "1" once the session is locked (see main). */
static int
wmain(int ready)
{
	int i;

	if (!(wl = dv_wopen()))
		return 1;
	mlock(pw, sizeof pw);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	dv_winput(wl, winput, NULL);
	if (!(wlock = dv_wlock(wl, wconfigure, NULL))) {
		fputs("sxn-lock: the compositor wouldn't lock the session\n", stderr);
		return 1;
	}
	/* The surfaces' sizes, then the first frame. */
	dv_wroundtrip(wl);
	draw();
	dv_wroundtrip(wl);

	/* Locked: as swaylock -f, let whoever ran us go on. */
	if (ready >= 0) {
		if (write(ready, "1", 1) < 0)
			perror("sxn-lock");
		close(ready);
	}

	/* Only now, with the session locked, a wallpaper not yet cached. */
	if (wpending) {
		for (i = 0; i < nouts; i++) {
			cairo_surface_destroy(outs[i].backdrop);
			outs[i].backdrop = backdropfor(NULL, outs[i].w, outs[i].h, 1, &wpending);
		}
		wpending = 0;
		dirty = 1;
	}

	while (!wunlocked) {
		/* The compositor ended the lock itself (it's quitting). */
		if (!dv_wlockheld(wlock))
			return 1;
		wsync();
		if (dirty || shaking)
			draw();
		if (dv_wpoll(wl, NULL, 0, shaking ? 16 : -1) < 0)
			return 1;
	}
	clearpassword();
	dv_wunlock(wlock);
	for (i = 0; i < nouts; i++)
		cairo_surface_destroy(outs[i].backdrop);
	dv_wclose(wl);
	return 0;
}

/* -f: the lock runs in a child forked before anything else starts (a fork
 * after GLib's and pango's threads exist can leave the child stuck on a lock
 * one of them held), and this process waits only until the child says the
 * session is locked: 0 then, 1 if it never was. */
static int
wdetach(void)
{
	int fds[2], fd;
	char ok = 0;
	pid_t pid;

	if (pipe(fds) < 0 || (pid = fork()) < 0) {
		perror("sxn-lock");
		return 1;
	}
	if (pid == 0) {
		/* Detached: not holding whatever the caller reads from us open
		 * (stderr stays, for the session's log). */
		close(fds[0]);
		setsid();
		if ((fd = open("/dev/null", O_RDWR)) >= 0) {
			dup2(fd, 0);
			dup2(fd, 1);
			if (fd > 2)
				close(fd);
		}
		_exit(wmain(fds[1]));
	}
	close(fds[1]);
	while (read(fds[0], &ok, 1) < 0 && errno == EINTR)
		;
	return ok == '1' ? 0 : 1;
}

/* sxn-lock --cache on Wayland: the first output's size, as the built-in
 * screen's. */
static int
wcache(void)
{
	int w[1], h[1];

	if (!(wl = dv_wopen()) || dv_woutputs(wl, w, h, 1) < 1 || !w[0])
		return 1;
	sw = w[0];
	sh = h[0];
	dv_wclose(wl);
	return cacheonly();
}

int
main(int argc, char *argv[])
{
	XSetWindowAttributes wa = { 0 };
	struct pollfd pfd;
	XEvent ev;
	XIM xim;
	Cursor cursor;
	Bool detectable;
	const char *sleepfd;
	int rrerror, pending, unlocked = 0;

	const char *wayland = getenv("WAYLAND_DISPLAY");
	int fork_ = 0;

	setlocale(LC_CTYPE, "");
	if (wayland && *wayland) {
		if (argc == 3 && !strcmp(argv[1], "--cache")) {
			wallpaperpath = argv[2];
			return wcache();
		}
		if (argc > 1 && !strcmp(argv[1], "-f")) {
			fork_ = 1;
			argc--;
			argv++;
		}
		wallpaperpath = argc > 1 ? argv[1] : NULL;
		if (fork_)
			return wdetach();
		return wmain(-1);
	}
	XSetLocaleModifiers("");
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-lock: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	xk = dv_xscale(dpy);
	sw = dv_pixels(DisplayWidth(dpy, screen), 1 / xk);
	sh = dv_pixels(DisplayHeight(dpy, screen), 1 / xk);
	if (argc == 3 && !strcmp(argv[1], "--cache")) {
		wallpaperpath = argv[2];
		return cacheonly();
	}
	wallpaperpath = argc > 1 ? argv[1] : NULL;
	mlock(pw, sizeof pw);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	getmonitors();

	wa.override_redirect = True;
	wa.background_pixel = BlackPixel(dpy, screen);
	wa.event_mask = ExposureMask | VisibilityChangeMask | KeyPressMask | KeyReleaseMask;
	win = XCreateWindow(dpy, root, 0, 0, dv_pixels(sw, xk), dv_pixels(sh, xk), 0, CopyFromParent, InputOutput, CopyFromParent,
	                    CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
	XStoreName(dpy, win, "sxn-lock");
	XSetClassHint(dpy, win, &(XClassHint){ "sxn-lock", "sxn-lock" });
	cursor = XCreateFontCursor(dpy, XC_left_ptr);
	XDefineCursor(dpy, win, cursor);
	/* Under a compositor every window counts as unobscured, so a window
	 * coming up over the lock sends no VisibilityNotify: watch for it. */
	XSelectInput(dpy, root, SubstructureNotifyMask);
	if (XRRQueryExtension(dpy, &rrbase, &rrerror))
		XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);
	else
		rrbase = -1;
	XkbSetDetectableAutoRepeat(dpy, True, &detectable);
	if ((xim = XOpenIM(dpy, NULL, NULL, NULL)))
		xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
		                XNClientWindow, win, XNFocusWindow, win, NULL);
	if (xic)
		XSetICFocus(xic);

	xsurf = dv_xsurface(dpy, win, DefaultVisual(dpy, screen), sw, sh, xk);
	pending = makebackdrop(0);
	XMapRaised(dpy, win);
	draw();
	XSync(dpy, False);
	if (!grab(cursor))
		return 1;

	/* Locked: let xss-lock's sleep go ahead. */
	if ((sleepfd = getenv("XSS_SLEEP_LOCK_FD")) && atoi(sleepfd) > 2)
		close(atoi(sleepfd));

	/* Only now, with the screen locked, a wallpaper not yet cached. */
	if (pending) {
		makebackdrop(1);
		draw();
	}

	pfd.fd = ConnectionNumber(dpy);
	pfd.events = POLLIN;
	while (!unlocked) {
		while (XPending(dpy) && !unlocked) {
			XNextEvent(dpy, &ev);
			if (XFilterEvent(&ev, None))
				continue;
			switch (ev.type) {
			case KeyPress:
				unlocked = keypress(&ev.xkey);
				break;
			case KeyRelease:
				down[ev.xkey.keycode] = 0;
				break;
			/* Notifications, the dock and the bar are override-redirect
			 * too; nothing stays over the lock. */
			case VisibilityNotify:
				if (ev.xvisibility.state != VisibilityUnobscured)
					XRaiseWindow(dpy, win);
				break;
			case MapNotify:
				if (ev.xmap.window != win)
					XRaiseWindow(dpy, win);
				break;
			case ConfigureNotify:
				if (ev.xconfigure.window != win)
					XRaiseWindow(dpy, win);
				break;
			default:
				if (rrbase >= 0 && ev.type == rrbase + RRScreenChangeNotify) {
					XRRUpdateConfiguration(&ev);
					resize();
				}
				break;
			}
		}
		if (unlocked)
			break;
		draw();
		poll(&pfd, 1, shaking ? 16 : -1);
	}

	clearpassword();
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XDestroyWindow(dpy, win);
	XCloseDisplay(dpy);
	return 0;
}
