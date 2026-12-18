/* sxn-media's popup: the media card,
 * dropping from the bar under its now-playing button.
 *
 * The active player's album art (64px, its picture inset 2px and cropped),
 * title, artist and album; previous, play or pause and next; and, when more
 * than one player has something to show, a row each to pick which one the
 * controls and the bar follow. It reads the root's _SXN_MEDIA and follows
 * it while open; what it does goes to the daemon as a request.
 *
 * Keys: Space or Enter plays or
 * pauses, h/l or the arrows skip, j/k pick the next or previous player.
 * Escape or a click outside closes it.
 *
 * Art from the web is fetched with curl into ~/.cache/scionux/media/ (the last
 * 64 kept) only while the card is open. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <dirent.h>
#include <glib-unix.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "scionux.h"
#include "media.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

#define GL_MUSIC "\U000f075a"
#define GL_PREV  "\U000f04ae"
#define GL_PLAY  "\U000f040a"
#define GL_PAUSE "\U000f03e4"
#define GL_NEXT  "\U000f04ad"

static Display *dpy;
static int screen;
static Window root, win;
static Atom statea, requesta, utf8;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winw, winh;
static double ox, oy, cw;
static double px = -1, py = -1;
static guint redrawid;

/* Wayland: a surface over the output, the card drawn in its rectangle at
 * winx, winy, so that a click outside it is seen and closes it */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset, anchor, runfd = -1;
static int demo;

static DvMedia media;
/* the players with something to show, in the daemon's order (sourcePlayers) */
static int sources[DV_MAXPLAYERS], nsources;

/* the art shown, by its URL; one fetch at a time */
static char arturl[1024];
static cairo_surface_t *art;
static char fetching[1024];

enum { H_PREV, H_PLAY, H_NEXT, H_SOURCE };
typedef struct {
	DvRect r;
	int kind, index;
} Hit;
static Hit hits[32];
static int nhits;

static void redraw(void);

/* ------------------------------------------------------------------- demo */

static const struct { const char *title, *artist, *album; } tracks[] = {
	{ "Midnight City", "M83", "Hurry Up, We're Dreaming" },
	{ "Teardrop", "Massive Attack", "Mezzanine" },
	{ "Intro", "The xx", "xx" },
};
static int demotrack;

static void
demoplayer(DvPlayer *p, const char *key, const char *identity, unsigned flags, int track, const char *art)
{
	memset(p, 0, sizeof *p);
	snprintf(p->key, sizeof p->key, "org.mpris.MediaPlayer2.%s", key);
	snprintf(p->identity, sizeof p->identity, "%s", identity);
	snprintf(p->desktop, sizeof p->desktop, "%s", key);
	p->flags = flags | DV_MMETA | DV_MPLAY | DV_MPAUSE | DV_MTOGGLE | DV_MNEXT | DV_MPREV;
	if (track >= 0) {
		snprintf(p->title, sizeof p->title, "%s", tracks[track].title);
		snprintf(p->artist, sizeof p->artist, "%s", tracks[track].artist);
		snprintf(p->album, sizeof p->album, "%s", tracks[track].album);
	}
	if (art)
		snprintf(p->art, sizeof p->art, "%s", art);
}

/* SXN_MEDIADEMO: playing (the default), paused, several, nothing, long */
static void
demostate(void)
{
	const char *kind = getenv("SXN_MEDIADEMO");
	char *dir = g_path_get_dirname(g_file_read_link("/proc/self/exe", NULL)), *pic;

	pic = g_strdup_printf("file://%s/../themes/scionux/preview.png", dir);
	memset(&media, 0, sizeof media);
	media.active = 0;
	if (!kind)
		kind = "playing";
	if (!strcmp(kind, "nothing")) {
		media.active = -1;
	} else if (!strcmp(kind, "several")) {
		demoplayer(&media.p[0], "spotify", "Spotify", DV_MPLAYING, demotrack, pic);
		demoplayer(&media.p[1], "chromium.instance2", "Chromium", 0, -1, NULL);
		snprintf(media.p[1].title, sizeof media.p[1].title, "Lo-fi beats to code to");
		snprintf(media.p[1].artist, sizeof media.p[1].artist, "Lofi Girl");
		demoplayer(&media.p[2], "mpv", "mpv", 0, -1, NULL);
		snprintf(media.p[2].title, sizeof media.p[2].title, "lecture-03.mkv");
		media.n = 3;
	} else {
		demoplayer(&media.p[0], "spotify", "Spotify", strcmp(kind, "paused") ? DV_MPLAYING : 0, demotrack,
		           strcmp(kind, "noart") ? pic : NULL);
		if (!strcmp(kind, "long"))
			snprintf(media.p[0].title, sizeof media.p[0].title,
			         "Everything In Its Right Place (Live at the Hollywood Bowl, 2001)");
		media.n = 1;
	}
	g_free(pic);
	g_free(dir);
}

static void
demorequest(const char *action, const char *key)
{
	DvPlayer *p = media.active >= 0 ? &media.p[media.active] : NULL;
	int i, n = LENGTH(tracks);

	if (!strcmp(action, "select")) {
		for (i = 0; i < media.n; i++)
			if (!strcmp(media.p[i].key, key))
				media.active = i;
		return;
	}
	if (!p)
		return;
	if (!strcmp(action, "playPause")) {
		p->flags ^= DV_MPLAYING;
	} else if (!strcmp(action, "next") || !strcmp(action, "previous")) {
		demotrack = (demotrack + (!strcmp(action, "next") ? 1 : n - 1)) % n;
		snprintf(p->title, sizeof p->title, "%s", tracks[demotrack].title);
		snprintf(p->artist, sizeof p->artist, "%s", tracks[demotrack].artist);
		snprintf(p->album, sizeof p->album, "%s", tracks[demotrack].album);
	}
}

/* ---------------------------------------------------------------- state */

static void
sortsources(void)
{
	int i;

	nsources = 0;
	for (i = 0; i < media.n; i++)
		if (media.p[i].flags & DV_MMETA)
			sources[nsources++] = i;
}

static void
readstate(void)
{
	if (!demo && wl)
		dv_runmedia(&media);
	else if (!demo)
		dv_xmedia(dpy, root, &media);
	sortsources();
}

static void
send(const char *action, const char *key)
{
	char *line;

	if (demo) {
		demorequest(action, key ? key : "");
		sortsources();
		redraw();
		return;
	}
	line = g_strdup_printf("%s\t%s\n", action, key ? key : "");
	if (wl) {
		dv_runsend("media-request", line);
	} else {
		XChangeProperty(dpy, root, requesta, utf8, 8, PropModeAppend, (unsigned char *)line, strlen(line));
		XFlush(dpy);
	}
	g_free(line);
}

static DvPlayer *
active(void)
{
	return media.active >= 0 ? &media.p[media.active] : NULL;
}

/* ------------------------------------------------------------------ art */

static char *
cachedir(void)
{
	return g_build_filename(g_get_user_cache_dir(), "scionux", "media", NULL);
}

static char *
cachepath(const char *url)
{
	char *sum = g_compute_checksum_for_string(G_CHECKSUM_MD5, url, -1), *dir = cachedir();
	char *path = g_build_filename(dir, sum, NULL);

	g_free(sum);
	g_free(dir);
	return path;
}

/* keeps the last few dozen pictures: the oldest go */
static void
prune(void)
{
	char *dir = cachedir(), *path;
	DIR *d = opendir(dir);
	struct dirent *e;
	struct stat st;
	int n;

	for (;;) {
		time_t oldest = 0;
		char *victim = NULL;

		if (!d)
			break;
		rewinddir(d);
		n = 0;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.')
				continue;
			n++;
			path = g_build_filename(dir, e->d_name, NULL);
			if (!stat(path, &st) && (!victim || st.st_mtime < oldest)) {
				g_free(victim);
				victim = path, oldest = st.st_mtime;
			} else {
				g_free(path);
			}
		}
		if (n <= keepart || !victim) {
			g_free(victim);
			break;
		}
		g_unlink(victim);
		g_free(victim);
	}
	if (d)
		closedir(d);
	g_free(dir);
}

static void loadart(void);

static void
fetched(GPid pid, gint status, gpointer data)
{
	char *part = data, *path = cachepath(fetching);

	g_spawn_close_pid(pid);
	if (g_spawn_check_wait_status(status, NULL))
		g_rename(part, path);
	else
		g_unlink(part);
	g_free(part);
	g_free(path);
	*fetching = '\0';
	prune();
	*arturl = '\0'; /* try again now it's here */
	loadart();
	redraw();
}

static void
fetch(const char *url)
{
	char *path = cachepath(url), *part = g_strconcat(path, ".part", NULL), *dir = cachedir();
	char *argv[] = { "curl", "-sfL", "--max-time", "10", "--max-filesize", "10000000", "-o", part, (char *)url, NULL };
	GPid pid;

	g_mkdir_with_parents(dir, 0700);
	if (!*fetching && g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
	                                G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &pid, NULL)) {
		snprintf(fetching, sizeof fetching, "%s", url);
		g_child_watch_add(pid, fetched, part);
	} else {
		g_free(part);
	}
	g_free(path);
	g_free(dir);
}

/* the active player's art, when it isn't the one shown: a file at once, a
 * picture from the web from the cache or fetched */
static void
loadart(void)
{
	DvPlayer *p = active();
	const char *url = p ? p->art : "";
	char *path = NULL;

	if (!strcmp(url, arturl))
		return;
	snprintf(arturl, sizeof arturl, "%s", url);
	if (art)
		cairo_surface_destroy(art);
	art = NULL;
	if (!strncmp(url, "file://", 7)) {
		path = g_filename_from_uri(url, NULL, NULL);
	} else if (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8)) {
		path = cachepath(url);
		if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
			fetch(url);
			g_free(path);
			return;
		}
	}
	if (path)
		art = dv_image(path, artsize * 2, artsize * 2);
	g_free(path);
}

/* --------------------------------------------------------------- drawing */

static cairo_t *
context(cairo_surface_t *s)
{
	cairo_t *cr = cairo_create(s);
	cairo_font_options_t *fo = cairo_font_options_create();

	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
	cairo_set_font_options(cr, fo);
	cairo_font_options_destroy(fo);
	return cr;
}

static void
addhit(DvRect r, int kind, int index)
{
	if (nhits < (int)LENGTH(hits))
		hits[nhits++] = (Hit){ r, kind, index };
}

/* the art box: the normal fill and border, the picture inset 2px, cropped to
 * fill it; the music glyph until there's one */
static void
artbox(cairo_t *cr, double x, double y)
{
	DvRect r = { x, y, artsize, artsize };
	double in = artsize - 4, w, h, k;

	dv_box(cr, r, DV_LABELGAP, theme.fg, DV_FILLIDLE, DV_LINEIDLE);
	if (!art) {
		dv_rgba(cr, theme.fg, 1);
		dv_label(cr, font, GL_MUSIC, 28, PANGO_WEIGHT_NORMAL, x + artsize / 2.0,
		         y + (artsize - dv_textheight(cr, font, 28)) / 2, 0, DV_CENTER);
		return;
	}
	w = cairo_image_surface_get_width(art);
	h = cairo_image_surface_get_height(art);
	k = fmax(in / w, in / h);
	cairo_save(cr);
	cairo_rectangle(cr, x + 2, y + 2, in, in);
	cairo_clip(cr);
	cairo_translate(cr, x + 2 + (in - w * k) / 2, y + 2 + (in - h * k) / 2);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, art, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_restore(cr);
}

static double
nowplaying(cairo_t *cr, double y, int draw)
{
	DvPlayer *p = active();
	double tx = ox + artsize + 10, tw = cw - artsize - 10, ty = y, h;

	if (draw)
		artbox(cr, ox, y);
	h = dv_textheight(cr, font, DV_SUBTITLE);
	if (draw) {
		dv_rgba(cr, theme.fg, 1);
		dv_label(cr, font, p && *p->title ? p->title : "Nothing playing", DV_SUBTITLE, PANGO_WEIGHT_BOLD, tx, ty,
		         tw, DV_LEFT);
	}
	ty += h;
	if (p && *p->artist) {
		ty += 4;
		if (draw) {
			dv_darker(cr, theme.fg, 1.3, 1);
			dv_label(cr, font, p->artist, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, tx, ty, tw, DV_LEFT);
		}
		ty += dv_textheight(cr, font, DV_BODYSMALL);
	}
	if (p && *p->album) {
		ty += 4;
		if (draw) {
			dv_darker(cr, theme.fg, 1.6, 1);
			dv_label(cr, font, p->album, DV_CAPTION, PANGO_WEIGHT_NORMAL, tx, ty, tw, DV_LEFT);
		}
		ty += dv_textheight(cr, font, DV_CAPTION);
	}
	return fmax(artsize, ty - y);
}

/* A glyph button: no fill until hovered, dimmed when it
 * can't act */
static void
glyphbutton(cairo_t *cr, DvRect r, const char *glyph, int px_, int enabled, int kind)
{
	int hot = enabled && dv_in(r, px, py);

	cairo_push_group(cr);
	if (hot)
		dv_box(cr, r, DV_RADIUS, theme.fg, DV_FILLHOT, DV_LINEHOT);
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, glyph, px_, PANGO_WEIGHT_NORMAL, r.x + r.w / 2, r.y + (r.h - dv_textheight(cr, font, px_)) / 2,
	         0, DV_CENTER);
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, enabled ? 1 : 0.4);
	if (enabled)
		addhit(r, kind, 0);
}

static double
transport(cairo_t *cr, double y, int draw)
{
	DvPlayer *p = active();
	unsigned f = p ? p->flags : 0;
	const char *play = f & DV_MPLAYING ? GL_PAUSE : GL_PLAY;
	double sw = dv_textwidth(cr, font, GL_PREV, DV_TITLE, PANGO_WEIGHT_NORMAL) + 2 * DV_PADX + 2,
	       nw = dv_textwidth(cr, font, GL_NEXT, DV_TITLE, PANGO_WEIGHT_NORMAL) + 2 * DV_PADX + 2,
	       pw = dv_textwidth(cr, font, play, 18, PANGO_WEIGHT_NORMAL) + 2 * 14 + 2,
	       sh = dv_textheight(cr, font, DV_TITLE) + 2 * DV_PADY + 2, ph = dv_textheight(cr, font, 18) + 2 * DV_PADY + 2,
	       x = ox + (cw - sw - 6 - pw - 6 - nw) / 2;

	if (draw) {
		glyphbutton(cr, (DvRect){ x, y + (ph - sh) / 2, sw, sh }, GL_PREV, DV_TITLE, (f & DV_MPREV) != 0, H_PREV);
		glyphbutton(cr, (DvRect){ x + sw + 6, y, pw, ph }, play, 18,
		            (f & (DV_MTOGGLE | DV_MPLAY | DV_MPAUSE)) != 0, H_PLAY);
		glyphbutton(cr, (DvRect){ x + sw + 6 + pw + 6, y + (ph - sh) / 2, nw, sh }, GL_NEXT, DV_TITLE,
		            (f & DV_MNEXT) != 0, H_NEXT);
	}
	return ph;
}

/* a player to pick: play or pause glyph, its title (else its name) and its
 * artist (else its name); the active one on the selected fill, bordered */
static double
sourcerow(cairo_t *cr, double y, int i, int draw)
{
	DvPlayer *p = &media.p[sources[i]];
	int selected = sources[i] == media.active;
	const char *title = *p->title ? p->title : *p->identity ? p->identity : *p->desktop ? p->desktop : "Media source",
	           *detail = *p->artist ? p->artist : p->identity;
	double th = dv_textheight(cr, font, DV_BODYSMALL), dh = *detail ? 1 + dv_textheight(cr, font, DV_CAPTION) : 0,
	       h = th + dh + 10, x = ox + 8 + 18 + 8, w = cw - 16 - 26;
	DvRect r = { ox, y, cw, h };

	if (!draw)
		return h;
	if (selected)
		dv_box(cr, r, DV_LABELGAP, theme.fg, DV_FILLCHOSEN, DV_LINEIDLE);
	else if (dv_in(r, px, py))
		dv_box(cr, r, DV_LABELGAP, theme.fg, DV_FILLHOT, 0);
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, p->flags & DV_MPLAYING ? GL_PAUSE : GL_PLAY, DV_BODY, PANGO_WEIGHT_NORMAL, ox + 8 + 9,
	         y + (h - dv_textheight(cr, font, DV_BODY)) / 2, 0, DV_CENTER);
	dv_label(cr, font, title, DV_BODYSMALL, selected ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, x, y + 5, w, DV_LEFT);
	if (*detail) {
		dv_darker(cr, theme.fg, 1.5, 1);
		dv_label(cr, font, detail, DV_CAPTION, PANGO_WEIGHT_NORMAL, x, y + 5 + th + 1, w, DV_LEFT);
	}
	addhit(r, H_SOURCE, sources[i]);
	return h;
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy;
	int i;

	if (draw)
		nhits = 0;
	y += nowplaying(cr, y, draw) + 10;
	y += transport(cr, y, draw);
	if (nsources > 1) {
		y += 10;
		if (draw)
			dv_separator(cr, &theme, ox, y, cw);
		y += 1 + 10;
		for (i = 0; i < nsources; i++)
			y += (i ? 4 : 0) + sourcerow(cr, y + (i ? 4 : 0), i, draw);
	}
	return y - oy;
}

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	if (h != winh) {
		winh = h;
		if (!wl) {
			XResizeWindow(dpy, win, dv_pixels(winw, xk), dv_pixels(winh, xk));
			dv_xresize(surface, winw, winh);
		}
	}
}

static gboolean redrawnow(gpointer data);

static void
draw(void)
{
	cairo_t *cr;

	resize();
	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, winw, winh))) {
		if (!redrawid) /* both buffers on screen: soon */
			redrawid = g_timeout_add(8, redrawnow, NULL);
		return;
	}
	cr = context(surface);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	dv_roundrect(cr, 0, 0, winw, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, 1, 1, winw - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);
	layout(cr, 1);
	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	if (wl)
		dv_wpresent(wsurf);
	else
		XFlush(dpy);
}

static gboolean
redrawnow(gpointer data)
{
	redrawid = 0;
	loadart();
	draw();
	return G_SOURCE_REMOVE;
}

static void
redraw(void)
{
	if (!redrawid)
		redrawid = g_idle_add(redrawnow, NULL);
}

/* ---------------------------------------------------------------- input */

static void
quit(void)
{
	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
		exit(0);
	}
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XFlush(dpy);
	exit(0);
}

/* j/k: the next or previous player in the list */
static void
stepsource(int d)
{
	int i, at = 0;

	if (nsources < 2)
		return;
	for (i = 0; i < nsources; i++)
		if (sources[i] == media.active)
			at = i;
	send("select", media.p[sources[(at + d + nsources) % nsources]].key);
}

static void
keyact(KeySym sym)
{

	switch (sym) {
	case XK_Escape: quit(); return;
	case XK_space: case XK_Return: case XK_KP_Enter: case XK_p: send("playPause", NULL); break;
	case XK_Left: case XK_h: send("previous", NULL); break;
	case XK_Right: case XK_l: send("next", NULL); break;
	case XK_Down: case XK_j: stepsource(1); break;
	case XK_Up: case XK_k: stepsource(-1); break;
	}
}

static void
keypress(XKeyEvent *e)
{
	if (dv_xlevelkey(e))
		return;
	keyact(XLookupKeysym(e, 0));
}

static int
hitat(double x, double y)
{
	int i;

	for (i = nhits - 1; i >= 0; i--)
		if (dv_in(hits[i].r, x, y))
			return i;
	return -1;
}

/* A button at x, y on the card, at time ms. */
static void
press(int x, int y, unsigned int button, unsigned long time)
{
	int i;

	if (x < 0 || y < 0 || x >= winw || y >= winh) {
		quit();
		return;
	}
	if (button != Button1 || (i = hitat(x, y)) < 0)
		return;
	switch (hits[i].kind) {
	case H_PREV: send("previous", NULL); break;
	case H_PLAY: send("playPause", NULL); break;
	case H_NEXT: send("next", NULL); break;
	case H_SOURCE: send("select", media.p[hits[i].index].key); break;
	}
}

static void
motion(double x, double y)
{
	px = x, py = y;
	redraw();
}

static void
xevent(XEvent *ev, void *data)
{
	dv_xunits(ev, xk);
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			redraw();
		break;
	case KeyPress:
		keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button, ev->xbutton.time);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		px = py = -1;
		redraw();
		break;
	case PropertyNotify:
		if (ev->xproperty.window == root && ev->xproperty.atom == statea) {
			readstate();
			redraw();
		} else if (ev->xproperty.window == root && ev->xproperty.atom == XInternAtom(dpy, "_SXN_THEME", False)) {
			dv_themeload(&theme);
			redraw();
		}
		break;
	}
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ Wayland */

/* the daemon's state, from the runtime folder */
static gboolean
runchanged(int fd, GIOCondition cond, gpointer data)
{
	if (dv_runchanged(fd, "media")) {
		readstate();
		redraw();
	}
	return G_SOURCE_CONTINUE;
}

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	int x;

	if (!w || !h)
		quit(); /* its output went away */
	if (!anchorset)
		anchor = w / 2;
	x = anchor - winw / 2;
	if (x > w - winw - edge)
		x = w - winw - edge;
	if (x < edge)
		x = edge;
	winx = x;
	winy = barheight + bargap;
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		/* the key's own symbol, as XLookupKeysym(e, 0): x and X alike */
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button, g_get_monotonic_time() / 1000);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		px = py = -1;
		redraw();
		break;
	}
}

static int
wmain(void)
{
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	winw = contentw + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	cw = contentw;
	winh = 100;
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-media", wconfigure, NULL);
	loadart();
	resize();
	if (!demo && (runfd = dv_runwatch()) >= 0)
		g_unix_fd_add(runfd, G_IO_IN, runchanged, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
popupmain(int demomode, int xarg)
{
	const char *barx = getenv("SXN_BAR_X");
	int rx, ry, wx, wy, grabbed, mx, my, mw, mh;
	unsigned int mask;
	Window dummy;

	demo = demomode;
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-media: can't open the Wayland display\n", stderr);
			return 1;
		}
		dv_themedefaults(&theme);
		dv_themeload(&theme);
		if (demo)
			demostate();
		readstate();
		anchorset = xarg >= 0 || barx;
		anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : 0;
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-media: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	root = RootWindow(dpy, screen);
	statea = XInternAtom(dpy, STATE_ATOM, False);
	requesta = XInternAtom(dpy, REQUEST_ATOM, False);
	utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	if (demo)
		demostate();
	readstate();

	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	anchor = (int)((xarg >= 0 ? xarg : barx ? atoi(barx) : rx) / xk); /* on the root: pixels */
	winw = contentw + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	winx = anchor - winw / 2;
	if (winx > mx + mw - winw - edge)
		winx = mx + mw - winw - edge;
	if (winx < mx + edge)
		winx = mx + edge;
	winy = my + barheight + bargap;
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = contentw;

	dv_xvisual(dpy, screen, &vis);
	winh = 100;
	win = dv_xpopup(dpy, screen, &vis, winx, winy, winw, winh, xk, "sxn-media", "DROPDOWN_MENU");
	surface = dv_xsurface(dpy, win, vis.visual, winw, winh, xk);
	loadart();
	resize();
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask);
	XSelectInput(dpy, root, PropertyChangeMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-media: can't take the keyboard\n", stderr);
		return 1;
	}
	dv_xwatch(dpy, xevent, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
