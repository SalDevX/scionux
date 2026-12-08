/*
 * devos-lock: the dwm session's lock screen, Omarchy's
 * (shell/plugins/lock/LockView.qml): the wallpaper blurred, and in the middle
 * of each screen one rounded field that says "Enter Password". Typing shows a
 * dot a key, Enter checks the password through PAM, and a wrong one shakes the
 * field and says so, with PAM's own message beneath when it has one (after 3
 * wrong tries pam_faillock refuses even the right password for a while).
 *
 *   devos-lock [wallpaper]
 *   devos-lock --cache <wallpaper>   blur it ahead of time (see cachepath)
 *
 * xss-lock runs it through session/devos-dwm-lock, and waits for it: it exits
 * once the password is right. If it can't take the keyboard it exits at once
 * with 1, rather than show a lock that can't be typed into.
 */
#define _GNU_SOURCE
#include <ctype.h>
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

static double bg[3] = { 0x1a / 255.0, 0x1b / 255.0, 0x26 / 255.0 };
static double fg[3] = { 0xe0 / 255.0, 0xe0 / 255.0, 0xe0 / 255.0 };
static double accent[3] = { 0x33 / 255.0, 0xcc / 255.0, 0xff / 255.0 };
static double urgent[3] = { 0xa5 / 255.0, 0x55 / 255.0, 0x55 / 255.0 };

static char pw[256];               /* what's been typed, UTF-8 */
static size_t pwlen;
static int checkingnow;            /* the password is being checked */
static int failures;
static int failshown;              /* the field shows the failure */
static char notice[256];           /* PAM's message after a failure */
static char down[256];             /* keys held, to drop key repeat */

static int shaking;
static struct timespec shakestart;

/* ---------------------------------------------------------------- the theme */

static int
parsehex(const char *s, double rgb[3])
{
	unsigned int r, g, b;

	if (s[0] != '#' || sscanf(s + 1, "%2x%2x%2x", &r, &g, &b) != 3)
		return 0;
	rgb[0] = r / 255.0;
	rgb[1] = g / 255.0;
	rgb[2] = b / 255.0;
	return 1;
}

/* The theme's colors.toml, read as Omarchy's Color.qml reads it: the field's
 * text is the foreground, its border the accent, and a failure is red. */
static void
loadcolors(void)
{
	char path[4096], line[256], key[64], value[16];
	const char *home = getenv("HOME");
	FILE *f;

	snprintf(path, sizeof path, "%s/.local/state/omarchy/current/theme/colors.toml", home ? home : "");
	if (!(f = fopen(path, "r")))
		return;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, " %63[A-Za-z0-9_-] = \"%15[#0-9A-Fa-f]\"", key, value) != 2)
			continue;
		if (!strcmp(key, "background") || !strcmp(key, "color0"))
			parsehex(value, bg);
		else if (!strcmp(key, "foreground") || !strcmp(key, "color7"))
			parsehex(value, fg);
		else if (!strcmp(key, "accent") || !strcmp(key, "color4"))
			parsehex(value, accent);
		else if (!strcmp(key, "red") || !strcmp(key, "color1"))
			parsehex(value, urgent);
	}
	fclose(f);
}

/* ------------------------------------------------------------ the wallpaper */

/* Softens the small copy of the wallpaper: a box blur across, then down. */
static void
boxblur(unsigned char *data, int w, int h, int stride, int r)
{
	unsigned char *tmp = malloc((size_t)stride * h);
	int x, y, i, c, n, sum[4];

	if (!tmp)
		return;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			sum[0] = sum[1] = sum[2] = sum[3] = n = 0;
			for (i = x - r; i <= x + r; i++, n++)
				for (c = 0; c < 4; c++)
					sum[c] += data[y * stride + (i < 0 ? 0 : i >= w ? w - 1 : i) * 4 + c];
			for (c = 0; c < 4; c++)
				tmp[y * stride + x * 4 + c] = sum[c] / n;
		}
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			sum[0] = sum[1] = sum[2] = sum[3] = n = 0;
			for (i = y - r; i <= y + r; i++, n++)
				for (c = 0; c < 4; c++)
					sum[c] += tmp[(i < 0 ? 0 : i >= h ? h - 1 : i) * stride + x * 4 + c];
			for (c = 0; c < 4; c++)
				data[y * stride + x * 4 + c] = sum[c] / n;
		}
	free(tmp);
}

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
		boxblur(cairo_image_surface_get_data(small), cw, ch, cairo_image_surface_get_stride(small), 2);
	cairo_surface_mark_dirty(small);
	return small;
}

/* gdk-pixbuf decodes through glycin, which starts a sandboxed decoder each
 * time: seconds, too slow for a lock that must be up before sleep. So the
 * small blurred wallpaper is kept as a PNG, which cairo reads at once,
 * named for the wallpaper, its date and size, and the screen's size.
 * `devos-lock --cache` makes it at login and when the wallpaper changes. */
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
		snprintf(buf, size, "%s/devos/lock-%016llx.png", cache, h);
	else
		snprintf(buf, size, "%s/.cache/devos/lock-%016llx.png", home ? home : "", h);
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

/* What's behind the fields, drawn for the screen's size: the theme's
 * background, and the blurred wallpaper over it. With slow 0 it takes the
 * wallpaper only from the cache, and returns 1 if it's still to be loaded. */
static int
makebackdrop(int slow)
{
	cairo_surface_t *small;
	int cw = (sw + blurshrink - 1) / blurshrink, ch = (sh + blurshrink - 1) / blurshrink;
	int pending = 0;
	cairo_t *cr;

	if (!(small = cachedwallpaper(cw, ch)) && wallpaperpath && *wallpaperpath) {
		if (slow && (small = loadwallpaper(cw, ch)))
			savewallpaper(small, cw, ch);
		pending = !slow;
	}

	if (backdrop)
		cairo_surface_destroy(backdrop);
	backdrop = cairo_surface_create_similar(xsurf, CAIRO_CONTENT_COLOR, sw, sh);
	cr = cairo_create(backdrop);
	cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
	cairo_paint(cr);
	if (small) {
		cairo_scale(cr, (double)sw / cw, (double)sh / ch);
		cairo_set_source_surface(cr, small, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
		cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
		cairo_paint(cr);
		cairo_surface_destroy(small);
	}
	cairo_destroy(cr);
	return pending;
}

/* devos-lock --cache <wallpaper>: makes the cached blur, and nothing else. */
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
			mons[nmons++] = (Rect){ info[i].x_org, info[i].y_org, info[i].width, info[i].height };
		XFree(info);
	}
	if (!nmons)
		mons[nmons++] = (Rect){ 0, 0, sw, sh };
}

/* ---------------------------------------------------------------- the field */

static double
elapsedms(const struct timespec *since)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - since->tv_sec) * 1e3 + (now.tv_nsec - since->tv_nsec) / 1e6;
}

/* Where the shake has the field now, eased between the swings. */
static double
shakeoffset(void)
{
	double t, from = 0;
	size_t i;

	if (!shaking)
		return 0;
	t = elapsedms(&shakestart);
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

static void
roundrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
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
	cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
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
	const double *border = failshown ? urgent : accent;
	char msg[64];

	roundrect(cr, x, y, fieldwidth, fieldheight, radius);
	cairo_set_source_rgba(cr, bg[0], bg[1], bg[2], fieldalpha);
	cairo_fill(cr);
	roundrect(cr, x + outline / 2.0, y + outline / 2.0, fieldwidth - outline, fieldheight - outline, radius - outline / 2.0);
	cairo_set_line_width(cr, outline);
	cairo_set_source_rgb(cr, border[0], border[1], border[2]);
	cairo_stroke(cr);

	if (checkingnow) {
		cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
		centred(cr, checking, textsize, 0, tx, y, tw, fieldheight);
	} else if (pwlen) {
		drawdots(cr, tx, y, tw, fieldheight);
	} else if (failshown) {
		snprintf(msg, sizeof msg, failedfmt, failures);
		cairo_set_source_rgb(cr, urgent[0], urgent[1], urgent[2]);
		centred(cr, msg, textsize, 1, tx, y, tw, fieldheight);
	} else {
		cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], placeholderalpha);
		centred(cr, placeholder, textsize, 0, tx, y, tw, fieldheight);
	}

	/* PAM's word on the failure, such as pam_faillock's lockout, beneath. */
	if (failshown && *notice) {
		PangoLayout *l = layout(cr, notice, noticesize, 1, 0);
		int nw, nh;

		pango_layout_set_width(l, fieldwidth * 2 * PANGO_SCALE);
		pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
		pango_layout_get_pixel_size(l, &nw, &nh);
		cairo_set_source_rgb(cr, urgent[0], urgent[1], urgent[2]);
		cairo_move_to(cr, x + fieldwidth / 2.0 - fieldwidth, y + fieldheight + noticegap);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
}

static void
draw(void)
{
	cairo_t *cr = cairo_create(xsurf);
	double dx = shakeoffset();
	int i;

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
 * pressed while PAM thinks are dropped, as Omarchy's field is disabled. */
static int
submit(void)
{
	XEvent ev;
	int ok;

	checkingnow = 1;
	draw();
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
	XSync(dpy, False);
	while (XCheckMaskEvent(dpy, KeyPressMask | KeyReleaseMask, &ev))
		;
	memset(down, 0, sizeof down);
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
	if (e->state & ControlMask) {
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
	explicit_bzero(buf, sizeof buf);
	return 0;
}

/* --------------------------------------------------------------------- main */

static int
grab(Cursor cursor)
{
	int i, pointer = 0, keyboard = 0;

	/* Another client may hold them a moment (a menu closing, a key held). */
	for (i = 0; i < 100 && !(pointer && keyboard); i++) {
		if (!pointer)
			pointer = XGrabPointer(dpy, win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
			                       GrabModeAsync, GrabModeAsync, None, cursor, CurrentTime) == GrabSuccess;
		if (!keyboard)
			keyboard = XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
		if (!(pointer && keyboard))
			usleep(10000);
	}
	if (!keyboard)
		fputs("devos-lock: couldn't take the keyboard\n", stderr);
	else if (!pointer)
		fputs("devos-lock: couldn't take the pointer\n", stderr);
	return pointer && keyboard;
}

static void
resize(void)
{
	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	XMoveResizeWindow(dpy, win, 0, 0, sw, sh);
	cairo_xlib_surface_set_size(xsurf, sw, sh);
	getmonitors();
	makebackdrop(1);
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

	setlocale(LC_CTYPE, "");
	XSetLocaleModifiers("");
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-lock: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	if (argc == 3 && !strcmp(argv[1], "--cache")) {
		wallpaperpath = argv[2];
		return cacheonly();
	}
	wallpaperpath = argc > 1 ? argv[1] : NULL;
	mlock(pw, sizeof pw);
	loadcolors();
	getmonitors();

	wa.override_redirect = True;
	wa.background_pixel = BlackPixel(dpy, screen);
	wa.event_mask = ExposureMask | VisibilityChangeMask | KeyPressMask | KeyReleaseMask;
	win = XCreateWindow(dpy, root, 0, 0, sw, sh, 0, CopyFromParent, InputOutput, CopyFromParent,
	                    CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
	XStoreName(dpy, win, "devos-lock");
	XSetClassHint(dpy, win, &(XClassHint){ "devos-lock", "devos-lock" });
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

	xsurf = cairo_xlib_surface_create(dpy, win, DefaultVisual(dpy, screen), sw, sh);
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
