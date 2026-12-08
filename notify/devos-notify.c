/* devos-notify: Omarchy's notifications (shell/plugins/notifications) for the
 * dwm session, in place of dunst.
 *
 *   devos-notify daemon                 serve org.freedesktop.Notifications
 *   devos-notify dismiss|dismiss-all    close the newest card, or every one
 *   devos-notify invoke                 click the newest card
 *   devos-notify history                bring back the last few (restore, too)
 *   devos-notify keyboard               work the cards from the keyboard
 *   devos-notify quiet [on|off|toggle]  Do Not Disturb; with nothing, say which
 *
 * Cards hang from the top-right corner under the bar, grouped by app into
 * decks: the newest card in front, two more peeking out beneath it
 * (Layout.js). The pointer over a deck opens it and holds every card while
 * it's there; a click runs the card's default action or brings its app's
 * window up, a right click dismisses it, and its own actions are buttons
 * along its bottom edge (Toast.qml). Low urgency stays 5 s, normal 8 s (or up
 * to 30 s if the sender asks), critical until it's dismissed. Quiet, or with
 * a fullscreen window in view, only critical cards show; the rest go
 * straight to the history.
 *
 * A card says how long ago it came once it's five minutes old (Toast.qml's
 * ago()). `history` brings back the last six closed in the past day, for 20 s
 * each (Service.qml's replayHistory). `keyboard` selects the newest card and
 * takes the keyboard: Down, j or Tab and Up, k or Shift + Tab move, Enter
 * clicks, Delete or Backspace dismisses, 1 to 9 press its buttons, Escape or
 * ten seconds without a key lets go (Service.qml's keyboardPressed). SIGUSR1
 * lets go too; the lock sends it.
 *
 * The other commands talk to the daemon over D-Bus, through its own
 * org.devos.Notifications interface on the same object.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#include <X11/extensions/Xinerama.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>
#include <librsvg/rsvg.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <limits.h>
#include <signal.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define MAXDIRS   16
#define MAXNOTES  100
#define MAXACTIONS 9

typedef struct { double y, scale, opacity, h, w; } Place;

typedef struct Note Note;
struct Note {
	guint32 id;
	char *app, *summary, *body;    /* body: Pango markup, or NULL */
	char *tag, *entry;             /* a stack tag replaces its own; the desktop entry */
	char *actions[2 * MAXACTIONS]; /* id, label; "default" is the card's click */
	int nactions, hasdefault, resident, transient;
	cairo_surface_t *icon;
	int photo, mono;
	char letter[8];                /* when there's no picture, or "" */
	int urgency, duration;         /* ms on screen; 0 waits */
	gint64 ts, closed;             /* when it came and went, wall clock in s */
	int replayed;                  /* brought back by `history`: kept there already */
	gint64 remaining, deadline;    /* µs */

	/* the scene: where it was when the target last moved, and where it's going */
	Place was, to;
	int placed, z, front, open, hidden, mark;
	int leaving;
	gint64 gone;
	Note *next;
};

/* A card's insides at the size it's going to be. */
typedef struct {
	int w, h, fixedh, deedsh;
	int thumb, thumby, colx, colw, coly, headh;
	int pady, reserved, slotw, agew;
	char age[32];
	PangoLayout *title, *body;
} Card;

typedef struct { int x, y, w, h; } Rect;

typedef struct { char *path; int size, min, max, type; } IconDir;
typedef struct { char *name; char *bases[MAXDIRS]; int nbases; IconDir *dirs; int ndirs; } Theme;

static const char *introspection =
	"<node>"
	" <interface name='org.freedesktop.Notifications'>"
	"  <method name='Notify'>"
	"   <arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/>"
	"   <arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='as' direction='in'/>"
	"   <arg type='a{sv}' direction='in'/><arg type='i' direction='in'/><arg type='u' direction='out'/>"
	"  </method>"
	"  <method name='CloseNotification'><arg type='u' direction='in'/></method>"
	"  <method name='GetCapabilities'><arg type='as' direction='out'/></method>"
	"  <method name='GetServerInformation'>"
	"   <arg type='s' direction='out'/><arg type='s' direction='out'/>"
	"   <arg type='s' direction='out'/><arg type='s' direction='out'/>"
	"  </method>"
	"  <signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
	"  <signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
	"  <signal name='ActivationToken'><arg type='u'/><arg type='s'/></signal>"
	" </interface>"
	" <interface name='org.devos.Notifications'>"
	"  <method name='Dismiss'><arg type='b' direction='out'/></method>"
	"  <method name='DismissAll'/>"
	"  <method name='Invoke'><arg type='b' direction='out'/></method>"
	"  <method name='History'><arg type='b' direction='out'/></method>"
	"  <method name='Keyboard'><arg type='b' direction='out'/></method>"
	"  <method name='Quiet'><arg type='b' direction='out'/></method>"
	"  <method name='SetQuiet'><arg type='b' direction='in'/></method>"
	" </interface>"
	"</node>";

static Display *dpy;
static int screen;
static Window root, win;
static Visual *visual;
static int depth;
static cairo_surface_t *surface;
static PangoContext *pango;
static int winx, winy, winw, winh, mapped;
static Atom bar_state, net_client_list, net_active_window;

static GMainLoop *loop;
static GDBusConnection *bus;

static double bg[3] = { 0x1a / 255.0, 0x1b / 255.0, 0x26 / 255.0 };
static double fg[3] = { 0xe0 / 255.0, 0xe0 / 255.0, 0xe0 / 255.0 };
static double accent[3] = { 0x33 / 255.0, 0xcc / 255.0, 0xff / 255.0 };
static double urgent[3] = { 0xa5 / 255.0, 0x55 / 255.0, 0x55 / 255.0 };

static Note *notes;            /* on screen, newest first, leaving ones too */
static Note *held;             /* new ones waiting while the pointer holds the deck */
static Note *history;          /* closed, newest first */
static guint32 nextid = 1;
static int quiet;

static double t = 1;           /* the scene's clock, 0 to 1 */
static gint64 scenestart;
static int scenems = 250;
static guint animsrc, expirysrc, gracesrc, heldsrc;

static int expanded, pointerin, paused;
static char *opendeck;
static guint32 hoverid;
static int hoverclose, hoverdeed = -1;
static int closew, closeh;
static guint agesrc;

/* Keyboard mode: the card selected, by id, and the grab. */
static int keyboard;
static guint32 keyid;
static guint idlesrc, grabsrc;
static int grabtries, keyindex;

static void stopkeyboard(void);
static gboolean shut(gpointer data);
static gboolean letgo(gpointer data) { keyboard = 1; stopkeyboard(); return G_SOURCE_REMOVE; }

static Rect bands[MAXNOTES];
static int nbands;

static Theme themes[8];
static int nthemes;

static void relayout(int ms);
static void draw(void);
static void keepselection(void);
static void ageschedule(void);

/* ------------------------------------------------------------------ helpers */

static gint64 now(void) { return g_get_monotonic_time(); }

static char *
xstrdup(const char *s)
{
	return g_strdup(s ? s : "");
}

static char *
trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r'))
		*--e = '\0';
	return s;
}

static int
endswith(const char *s, const char *suffix)
{
	size_t n = strlen(s), m = strlen(suffix);

	return n >= m && !strcmp(s + n - m, suffix);
}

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

/* The theme's colors.toml, as Omarchy's Color.qml reads it: notifications'
 * background, text and border are the theme's background, foreground and
 * accent, and urgent is its red. */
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

/* Qt.darker: the same hue, its value divided. */
static void
source(cairo_t *cr, const double c[3], double darker, double alpha)
{
	cairo_set_source_rgba(cr, c[0] / darker, c[1] / darker, c[2] / darker, alpha);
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
layout(const char *family, int px, PangoWeight weight, const char *s, int markup)
{
	PangoLayout *l = pango_layout_new(pango);
	PangoFontDescription *fd = pango_font_description_new();

	pango_font_description_set_family(fd, family);
	pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
	pango_font_description_set_weight(fd, weight);
	pango_layout_set_font_description(l, fd);
	pango_font_description_free(fd);
	if (markup)
		pango_layout_set_markup(l, s, -1);
	else
		pango_layout_set_text(l, s, -1);
	return l;
}

/* Wraps to width, at most lines lines, the last ending in "…". */
static void
wrap(PangoLayout *l, int width, int lines)
{
	pango_layout_set_width(l, MAX(1, width) * PANGO_SCALE);
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_height(l, -lines);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
}

static void
show(cairo_t *cr, PangoLayout *l, double x, double y)
{
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, l);
}

/* -------------------------------------------------------------------- icons */

static int
distance(IconDir *d, int want)
{
	if (d->type)
		return want < d->min ? d->min - want : want > d->max ? want - d->max : 0;
	return abs(d->size - want);
}

/* A theme's index.theme: its folders, and the themes it inherits from. As the
 * dock reads them. */
static void
addtheme(const char *name, char **bases, int nbases)
{
	char path[PATH_MAX], line[8192], section[512] = "", inherits[1024] = "", *eq, *k, *v, *tok, *save;
	char **dirnames = NULL;
	int ndirnames = 0, i, j, threshold = 2;
	struct stat st;
	Theme *th;
	FILE *f = NULL;

	for (i = 0; i < nthemes; i++)
		if (!strcmp(themes[i].name, name))
			return;
	if (nthemes == (int)LENGTH(themes))
		return;
	th = &themes[nthemes];
	memset(th, 0, sizeof *th);
	for (i = 0; i < nbases; i++) {
		snprintf(path, sizeof path, "%s/%s", bases[i], name);
		if (stat(path, &st) || !S_ISDIR(st.st_mode))
			continue;
		th->bases[th->nbases++] = xstrdup(path);
		if (!f) {
			snprintf(path, sizeof path, "%s/%s/index.theme", bases[i], name);
			f = fopen(path, "r");
		}
	}
	if (!th->nbases)
		return;
	th->name = xstrdup(name);
	nthemes++;
	if (!f)
		return;

	while (fgets(line, sizeof line, f)) {
		k = trim(line);
		if (*k == '[') {
			snprintf(section, sizeof section, "%.*s", (int)strcspn(k + 1, "]"), k + 1);
			for (i = 0, j = -1; i < ndirnames && j < 0; i++)
				if (!strcmp(dirnames[i], section))
					j = i;
			if (j >= 0) {
				th->dirs = realloc(th->dirs, (th->ndirs + 1) * sizeof *th->dirs);
				memset(&th->dirs[th->ndirs], 0, sizeof *th->dirs);
				th->dirs[th->ndirs].path = xstrdup(section);
				th->dirs[th->ndirs].min = th->dirs[th->ndirs].max = -1;
				th->ndirs++;
				threshold = 2;
			}
			continue;
		}
		if (!(eq = strchr(k, '=')))
			continue;
		*eq = '\0';
		k = trim(k);
		v = trim(eq + 1);
		if (!strcmp(section, "Icon Theme")) {
			if (!strcmp(k, "Directories")) {
				for (tok = strtok_r(v, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
					dirnames = realloc(dirnames, (ndirnames + 1) * sizeof *dirnames);
					dirnames[ndirnames++] = xstrdup(trim(tok));
				}
			} else if (!strcmp(k, "Inherits")) {
				snprintf(inherits, sizeof inherits, "%s", v);
			}
			continue;
		}
		if (!th->ndirs || strcmp(th->dirs[th->ndirs - 1].path, section))
			continue;
		IconDir *d = &th->dirs[th->ndirs - 1];
		if (!strcmp(k, "Size"))
			d->size = atoi(v);
		else if (!strcmp(k, "MinSize"))
			d->min = atoi(v);
		else if (!strcmp(k, "MaxSize"))
			d->max = atoi(v);
		else if (!strcmp(k, "Threshold"))
			threshold = atoi(v);
		else if (!strcmp(k, "Scale") && atoi(v) > 1)
			d->size = -1000;
		else if (!strcmp(k, "Type"))
			d->type = !strcmp(v, "Scalable") ? 1 : !strcmp(v, "Threshold") ? 2 : 0;
		if (d->type == 2) {
			d->min = d->size - threshold;
			d->max = d->size + threshold;
		}
	}
	fclose(f);
	for (i = 0; i < th->ndirs; i++) {
		if (th->dirs[i].min < 0)
			th->dirs[i].min = th->dirs[i].size;
		if (th->dirs[i].max < 0)
			th->dirs[i].max = th->dirs[i].size;
	}
	for (i = 0; i < ndirnames; i++)
		free(dirnames[i]);
	free(dirnames);
	for (tok = strtok_r(inherits, ",", &save); tok; tok = strtok_r(NULL, ",", &save))
		addtheme(trim(tok), bases, nbases);
}

/* The icon theme GTK apps use: GTK's own settings, then Xfce's. */
static void
icontheme(char *out, size_t n)
{
	char path[PATH_MAX], line[1024], *p, *q;
	const char *home = getenv("HOME");
	const char *files[] = { ".config/gtk-3.0/settings.ini", ".gtkrc-2.0",
		".config/xfce4/xfconf/xfce-perchannel-xml/xsettings.xml" };
	unsigned int i;
	FILE *f;

	*out = '\0';
	for (i = 0; i < LENGTH(files) && !*out; i++) {
		snprintf(path, sizeof path, "%s/%s", home ? home : "", files[i]);
		if (!(f = fopen(path, "r")))
			continue;
		while (fgets(line, sizeof line, f) && !*out) {
			if ((p = strstr(line, "gtk-icon-theme-name")) && (p = strchr(p, '='))) {
				p = trim(p + 1);
				p += *p == '"';
				p[strcspn(p, "\"\n")] = '\0';
				snprintf(out, n, "%s", p);
			} else if (strstr(line, "\"IconThemeName\"") && (p = strstr(line, "value=\""))) {
				p += 7;
				if ((q = strchr(p, '"')))
					*q = '\0';
				snprintf(out, n, "%s", p);
			}
		}
		fclose(f);
	}
}

static void
setupicons(void)
{
	char *bases[MAXDIRS], path[PATH_MAX], name[256], *dirs, *tok, *save;
	const char *home = getenv("HOME"), *datahome = getenv("XDG_DATA_HOME"), *datadirs = getenv("XDG_DATA_DIRS");
	int n = 0;

	snprintf(path, sizeof path, "%s/.icons", home ? home : "");
	bases[n++] = xstrdup(path);
	if (datahome && *datahome)
		snprintf(path, sizeof path, "%s/icons", datahome);
	else
		snprintf(path, sizeof path, "%s/.local/share/icons", home ? home : "");
	bases[n++] = xstrdup(path);
	dirs = xstrdup(datadirs && *datadirs ? datadirs : "/usr/local/share:/usr/share");
	for (tok = strtok_r(dirs, ":", &save); tok && n < MAXDIRS; tok = strtok_r(NULL, ":", &save)) {
		snprintf(path, sizeof path, "%s/icons", tok);
		bases[n++] = xstrdup(path);
	}
	g_free(dirs);

	icontheme(name, sizeof name);
	if (*name)
		addtheme(name, bases, n);
	addtheme("hicolor", bases, n);
}

/* A picture drawn into a px square: fitted inside it, or, for a photo,
 * filling it and cropped (PreserveAspectFit and PreserveAspectCrop). */
static cairo_surface_t *
square(cairo_surface_t *src, int w, int h, int px, int crop)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	cairo_t *cr = cairo_create(s);
	double scale = crop ? (double)px / MIN(w, h) : (double)px / MAX(w, h);

	cairo_translate(cr, (px - w * scale) / 2, (px - h * scale) / 2);
	cairo_scale(cr, scale, scale);
	cairo_set_source_surface(cr, src, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	return s;
}

/* An SVG or PNG file. Others (JPEG) would go through gdk-pixbuf, which now
 * decodes in a sandboxed process and takes seconds: the card goes without. */
static cairo_surface_t *
loadfile(const char *path, int px, int crop)
{
	cairo_surface_t *s = NULL, *png;
	cairo_t *cr;
	RsvgHandle *h;
	RsvgRectangle vp = { 0, 0, px, px };
	GError *err = NULL;

	if (!strncmp(path, "file://", 7))
		path += 7;
	if (endswith(path, ".svg")) {
		if ((h = rsvg_handle_new_from_file(path, &err))) {
			s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
			cr = cairo_create(s);
			if (!rsvg_handle_render_document(h, cr, &vp, &err)) {
				cairo_surface_destroy(s);
				s = NULL;
			}
			cairo_destroy(cr);
			g_object_unref(h);
		}
		if (err)
			g_error_free(err);
	} else if (endswith(path, ".png")) {
		png = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(png) == CAIRO_STATUS_SUCCESS)
			s = square(png, cairo_image_surface_get_width(png), cairo_image_surface_get_height(png), px, crop);
		cairo_surface_destroy(png);
	}
	return s;
}

/* An icon by name, from the icon theme's set closest to px. */
static cairo_surface_t *
lookupicon(const char *name, int px)
{
	static const char *exts[] = { "svg", "png" };
	char path[PATH_MAX], best[PATH_MAX];
	int i, j, b, e, d, bestd;
	struct stat st;

	if (!name || !*name)
		return NULL;
	if (name[0] == '/' || !strncmp(name, "file://", 7))
		return loadfile(name, px, 0);
	if (strchr(name, '/'))
		return NULL;
	for (i = 0; i < nthemes; i++) {
		bestd = INT_MAX;
		for (j = 0; j < themes[i].ndirs; j++) {
			d = distance(&themes[i].dirs[j], px);
			if (d >= bestd)
				continue;
			for (b = 0; b < themes[i].nbases; b++)
				for (e = 0; e < (int)LENGTH(exts); e++) {
					snprintf(path, sizeof path, "%s/%s/%s.%s", themes[i].bases[b],
						themes[i].dirs[j].path, name, exts[e]);
					if (d < bestd && !stat(path, &st)) {
						bestd = d;
						snprintf(best, sizeof best, "%s", path);
					}
				}
		}
		if (bestd != INT_MAX)
			return loadfile(best, px, 0);
	}
	for (e = 0; e < (int)LENGTH(exts); e++) {
		snprintf(path, sizeof path, "/usr/share/pixmaps/%s.%s", name, exts[e]);
		if (!stat(path, &st))
			return loadfile(path, px, 0);
	}
	return NULL;
}

/* Whether an icon is all one colour, to be drawn in the theme's text colour
 * as Omarchy draws -symbolic ones (and the dock draws silhouettes). */
static int
monochrome(cairo_surface_t *s)
{
	unsigned char *pix = cairo_image_surface_get_data(s);
	int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
	int stride = cairo_image_surface_get_stride(s), x, y, c, n = 0;
	int lo[3] = { 255, 255, 255 }, hi[3] = { 0, 0, 0 };
	uint32_t v;
	unsigned int a, ch;

	cairo_surface_flush(s);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			v = *(uint32_t *)(pix + y * stride + x * 4);
			a = v >> 24;
			if (a < 160)
				continue;
			n++;
			for (c = 0; c < 3; c++) {
				ch = (v >> (16 - 8 * c) & 0xff) * 255 / a;
				lo[c] = MIN((int)ch, lo[c]);
				hi[c] = MAX((int)ch, hi[c]);
			}
		}
	return n > 0 && hi[0] - lo[0] <= 40 && hi[1] - lo[1] <= 40 && hi[2] - lo[2] <= 40;
}

/* The image-data hint: raw RGB(A) rows. */
static cairo_surface_t *
imagedata(GVariant *v, int px)
{
	gint32 w, h, stride, bps, ch, x, y;
	gboolean alpha;
	GVariant *data;
	const guchar *p, *q;
	gsize len;
	cairo_surface_t *img, *s = NULL;
	unsigned char *out;
	unsigned int r, g, b, a;

	g_variant_get(v, "(iiibii@ay)", &w, &h, &stride, &alpha, &bps, &ch, &data);
	p = g_variant_get_fixed_array(data, &len, 1);
	if (w > 0 && h > 0 && w <= 4096 && h <= 4096 && bps == 8 && ch == (alpha ? 4 : 3) &&
	    stride >= w * ch && len >= (gsize)(h - 1) * stride + (gsize)w * ch) {
		img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
		out = cairo_image_surface_get_data(img);
		for (y = 0; y < h; y++)
			for (x = 0; x < w; x++) {
				q = p + y * stride + x * ch;
				a = alpha ? q[3] : 255;
				r = q[0] * a / 255;
				g = q[1] * a / 255;
				b = q[2] * a / 255;
				*(uint32_t *)(out + y * cairo_image_surface_get_stride(img) + x * 4) =
					a << 24 | r << 16 | g << 8 | b;
			}
		cairo_surface_mark_dirty(img);
		s = square(img, w, h, px, 1);
		cairo_surface_destroy(img);
	}
	g_variant_unref(data);
	return s;
}

/* What a card shows on its left (Toast.qml's thumb): the sender's picture,
 * else an icon for its app, else the first letter of the app's name. */
static void
findicon(Note *n, const char *appicon, GVariant *hints)
{
	GVariant *v = NULL;
	const char *path = NULL;
	char *names[5], *slug;
	int i;

	if ((v = g_variant_lookup_value(hints, "image-data", G_VARIANT_TYPE("(iiibiiay)"))) ||
	    (v = g_variant_lookup_value(hints, "image_data", G_VARIANT_TYPE("(iiibiiay)")))) {
		n->icon = imagedata(v, thumbsize);
		n->photo = n->icon != NULL;
		g_variant_unref(v);
	}
	if (!n->icon && (g_variant_lookup(hints, "image-path", "&s", &path) ||
	                 g_variant_lookup(hints, "image_path", "&s", &path)) && *path) {
		if (path[0] == '/' || !strncmp(path, "file://", 7)) {
			n->icon = loadfile(path, thumbsize, 1);
			n->photo = n->icon != NULL;
		} else {
			n->icon = lookupicon(path, thumbsize);
		}
	}
	if (!n->icon && (v = g_variant_lookup_value(hints, "icon_data", G_VARIANT_TYPE("(iiibiiay)")))) {
		n->icon = imagedata(v, thumbsize);
		g_variant_unref(v);
	}

	/* The icon theme by every name it may go by (Icons.js's candidates). */
	slug = g_ascii_strdown(n->app, -1);
	g_strdelimit(slug, " ", '-');
	names[0] = (char *)appicon;
	names[1] = n->entry;
	names[2] = n->app;
	names[3] = slug;
	names[4] = NULL;
	for (i = 0; !n->icon && names[i]; i++)
		if (*names[i])
			n->icon = lookupicon(names[i], thumbsize);
	g_free(slug);
	if (n->icon && !n->photo)
		n->mono = monochrome(n->icon);
}

/* A summary that opens with its own glyph already carries its mark
 * (Delivery.summaryStartsWithGlyph): Nerd Font glyphs are private use. */
static int
glyphled(const char *s)
{
	gunichar c;

	while (*s == ' ')
		s++;
	if (!*s)
		return 0;
	c = g_utf8_get_char_validated(s, -1);
	return (c >= 0xe000 && c <= 0xf8ff) || (c >= 0xf0000 && c <= 0x10ffff);
}

/* ------------------------------------------------------------------- markup */

/* The body as Pango markup: the spec's <b>, <i> and <u> kept, <br> a line
 * break, links and images dropped for their text, stray & and < escaped. */
static char *
markup(const char *s)
{
	GString *out = g_string_new(NULL);
	const char *p = s, *end;
	char name[16];
	int closing, i;

	while (*p) {
		if (*p == '<' && (end = strchr(p, '>'))) {
			closing = p[1] == '/';
			for (i = 0; i < (int)sizeof name - 1 && g_ascii_isalpha(p[1 + closing + i]); i++)
				name[i] = g_ascii_tolower(p[1 + closing + i]);
			name[i] = '\0';
			if (!i) {
				g_string_append(out, "&lt;");
				p++;
				continue;
			}
			if (!strcmp(name, "b") || !strcmp(name, "i") || !strcmp(name, "u"))
				g_string_append_printf(out, "<%s%s>", closing ? "/" : "", name);
			else if (!strcmp(name, "br"))
				g_string_append_c(out, '\n');
			p = end + 1;
		} else if (*p == '&') {
			const char *semi = strchr(p, ';');
			int ok = 0;

			if (semi && semi - p <= 10) {
				ok = !strncmp(p, "&amp;", 5) || !strncmp(p, "&lt;", 4) || !strncmp(p, "&gt;", 4) ||
				     !strncmp(p, "&quot;", 6) || !strncmp(p, "&apos;", 6) || p[1] == '#';
			}
			g_string_append(out, ok ? "&" : "&amp;");
			p++;
		} else if (*p == '<') {
			g_string_append(out, "&lt;");
			p++;
		} else if (*p == '>') {
			g_string_append(out, "&gt;");
			p++;
		} else {
			g_string_append_c(out, *p++);
		}
	}
	if (!pango_parse_markup(out->str, -1, 0, NULL, NULL, NULL, NULL)) {
		g_string_free(out, TRUE);
		return g_markup_escape_text(s, -1);
	}
	return g_string_free(out, FALSE);
}

/* -------------------------------------------------------------------- notes */

static void
freenote(Note *n)
{
	int i;

	g_free(n->app);
	g_free(n->summary);
	g_free(n->body);
	g_free(n->tag);
	g_free(n->entry);
	for (i = 0; i < 2 * n->nactions; i++)
		g_free(n->actions[i]);
	if (n->icon)
		cairo_surface_destroy(n->icon);
	g_free(n);
}

static const char *
group(Note *n)
{
	return *n->app ? n->app : "?";
}

static int
live(void)
{
	Note *n;
	int c = 0;

	for (n = notes; n; n = n->next)
		c += !n->leaving;
	return c;
}

static Note *
findnote(guint32 id)
{
	Note *n;

	for (n = notes; n; n = n->next)
		if (n->id == id && !n->leaving)
			return n;
	return NULL;
}

static void
unlink_(Note **list, Note *n)
{
	Note **pp;

	for (pp = list; *pp; pp = &(*pp)->next)
		if (*pp == n) {
			*pp = n->next;
			n->next = NULL;
			return;
		}
}

/* Critical waits; everything else gets at least its urgency's time,
 * stretched up to 30 s when the sender asks for longer. */
static int
durationfor(int urgency, int requested)
{
	if (urgency == 2)
		return 0;
	return MIN(maxms, MAX(urgency == 0 ? lowms : normalms, requested > 0 ? requested : 0));
}

static void
startclock(Note *n)
{
	n->remaining = (gint64)n->duration * 1000;
	n->deadline = now() + n->remaining;
}

/* A card's words and picture, not its sender's actions, as the sender may be
 * gone: what history keeps, and what it brings back. */
static Note *
copynote(Note *n)
{
	Note *h = g_new0(Note, 1);

	h->id = n->id;
	h->app = xstrdup(n->app);
	h->summary = xstrdup(n->summary);
	h->body = n->body ? xstrdup(n->body) : NULL;
	h->entry = xstrdup(n->entry);
	h->icon = n->icon ? cairo_surface_reference(n->icon) : NULL;
	h->photo = n->photo;
	h->mono = n->mono;
	memcpy(h->letter, n->letter, sizeof h->letter);
	h->urgency = n->urgency;
	h->ts = n->ts;
	h->closed = n->closed;
	return h;
}

static void
remember(Note *n)
{
	Note *h, *p, **pp;
	int count = 0;

	if (n->transient || n->replayed)
		return;
	n->closed = g_get_real_time() / G_USEC_PER_SEC;
	h = copynote(n);
	/* Newest first, by when they went and then when they came: cards that
	 * close together (dismiss-all) keep the order they came in. */
	for (pp = &history; *pp && ((*pp)->closed > h->closed ||
	     ((*pp)->closed == h->closed && (*pp)->ts > h->ts)); pp = &(*pp)->next)
		;
	h->next = *pp;
	*pp = h;
	for (p = history; p; p = p->next)
		if (++count == historymax && p->next) {
			Note *rest = p->next;

			p->next = NULL;
			while (rest) {
				Note *next = rest->next;

				freenote(rest);
				rest = next;
			}
			break;
		}
}

/* ------------------------------------------------------------------- d-bus */

static void
signalclosed(guint32 id, guint32 reason)
{
	if (bus)
		g_dbus_connection_emit_signal(bus, NULL, "/org/freedesktop/Notifications",
			"org.freedesktop.Notifications", "NotificationClosed", g_variant_new("(uu)", id, reason), NULL);
}

static void
signalaction(guint32 id, const char *action)
{
	if (bus)
		g_dbus_connection_emit_signal(bus, NULL, "/org/freedesktop/Notifications",
			"org.freedesktop.Notifications", "ActionInvoked", g_variant_new("(us)", id, action), NULL);
}

/* ---------------------------------------------------------------- the scene */

static double
bezier(double a, double b, double s)
{
	return 3 * a * (1 - s) * (1 - s) * s + 3 * b * (1 - s) * s * s + s * s * s;
}

/* Style.easeOut, the cubic bezier (0.23, 1, 0.32, 1). */
static double
ease(double x)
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

static Place
at(Note *n)
{
	Place p = n->to;
	double e;

	if (t >= 1 || !n->placed)
		return p;
	e = ease(t);
	p.y = n->was.y + (n->to.y - n->was.y) * e;
	p.scale = n->was.scale + (n->to.scale - n->was.scale) * e;
	p.opacity = n->was.opacity + (n->to.opacity - n->was.opacity) * e;
	p.h = n->was.h + (n->to.h - n->was.h) * e;
	p.w = n->was.w + (n->to.w - n->was.w) * e;
	return p;
}

/* Where everything is right now, taken before a change so it moves from
 * there (Service.qml's snapshot). */
static void
snapshot(void)
{
	Note *n;

	for (n = notes; n; n = n->next)
		if (n->placed)
			n->was = at(n);
}

/* ---------------------------------------------------------------- the cards */

static int
selected(Note *n)
{
	return keyboard && keyid == n->id;
}

static int
hovered(Note *n)
{
	return (pointerin && hoverid == n->id) || selected(n);
}

/* How long ago a card came (Toast.qml's ago()): nothing while it's fresh,
 * then minutes, then the time, "yesterday", then the day. */
static void
ago(Note *n, char *out, size_t size)
{
	gint64 tnow = g_get_real_time() / G_USEC_PER_SEC, s = MAX(0, tnow - n->ts);
	GDateTime *then, *today, *yest;

	*out = '\0';
	if (!n->ts || s < 300)
		return;
	if (s < 3600) {
		snprintf(out, size, "%dm", (int)((s + 30) / 60));
		return;
	}
	then = g_date_time_new_from_unix_local(n->ts);
	today = g_date_time_new_now_local();
	yest = g_date_time_add_days(today, -1);
	if (g_date_time_get_day_of_year(then) == g_date_time_get_day_of_year(today) &&
	    g_date_time_get_year(then) == g_date_time_get_year(today))
		snprintf(out, size, "%02d:%02d", g_date_time_get_hour(then), g_date_time_get_minute(then));
	else if (g_date_time_get_day_of_year(then) == g_date_time_get_day_of_year(yest) &&
	         g_date_time_get_year(then) == g_date_time_get_year(yest))
		snprintf(out, size, "yesterday");
	else {
		char *d = g_date_time_format(then, "%a");

		snprintf(out, size, "%s", d);
		g_free(d);
	}
	g_date_time_unref(then);
	g_date_time_unref(today);
	g_date_time_unref(yest);
}

static void
freecard(Card *c)
{
	if (c->title)
		g_object_unref(c->title);
	if (c->body)
		g_object_unref(c->body);
}

/* A card's insides (Toast.qml). Single-line cards without buttons hug their
 * words, within [minwidth, maxwidth]; the rest are the standard width. */
static void
measure(Note *n, Card *c)
{
	int hasbody = n->body && *n->body, bodyopen, lines, tw, th, bh, resth, textblock, resting, off, rows;
	int dynamic, colw;
	PangoLayout *probe;

	memset(c, 0, sizeof *c);
	bodyopen = n->open || (hovered(n) && live() == 1);
	c->pady = hasbody ? pady : padyshort;
	c->thumb = n->icon || *n->letter ? thumbsize : 0;
	dynamic = !hasbody && !n->nactions;
	ago(n, c->age, sizeof c->age);
	if (*c->age) {
		probe = layout(font, agesize, PANGO_WEIGHT_NORMAL, c->age, 0);
		pango_layout_get_pixel_size(probe, &c->agew, &th);
		g_object_unref(probe);
	}
	/* The time and the close mark share one slot, so nothing moves. */
	c->slotw = MAX(closew, c->agew);
	c->reserved = !dynamic || hovered(n) || *c->age;

	probe = layout(textfont, titlesize, PANGO_WEIGHT_BOLD, n->summary, 0);
	pango_layout_get_pixel_size(probe, &tw, &th);
	g_object_unref(probe);
	if (dynamic)
		c->w = MIN(maxwidth, MAX(minwidth, 2 * border + 2 * padx + (c->thumb ? c->thumb + thumbgap : 0) +
			tw + 1 + (c->reserved ? c->slotw + 8 : 0)));
	else
		c->w = width;

	c->colx = border + padx + (c->thumb ? c->thumb + thumbgap : 0);
	colw = c->colw = c->w - 2 * border - 2 * padx - (c->thumb ? c->thumb + thumbgap : 0);
	c->title = layout(textfont, titlesize, PANGO_WEIGHT_BOLD, n->summary, 0);
	wrap(c->title, colw - (c->reserved ? c->slotw + 8 : 0), bodyopen ? 8 : 3);
	pango_layout_get_pixel_size(c->title, &tw, &th);
	c->headh = MAX(th, closeh);

	bh = resth = 0;
	if (hasbody) {
		c->body = layout(textfont, bodysize, PANGO_WEIGHT_NORMAL, n->body, 1);
		wrap(c->body, colw, 2);
		pango_layout_get_pixel_size(c->body, &tw, &resth);
		bh = resth;
		if (bodyopen) {
			wrap(c->body, colw, 8);
			pango_layout_get_pixel_size(c->body, &tw, &bh);
		}
	}
	textblock = c->headh + (hasbody ? linegap + bh : 0);
	resting = c->headh + (hasbody ? linegap + resth : 0);
	off = MAX(0, (c->thumb - resting) / 2);
	c->thumby = border + c->pady + MAX(0, (resting - c->thumb) / 2);
	c->coly = border + c->pady + off;
	c->fixedh = 2 * border + 2 * c->pady + MAX(c->thumb, off + textblock);

	lines = n->nactions && (n->open ? hovered(n) : n->front);
	rows = (n->nactions + 2) / 3;
	c->deedsh = lines ? rows * (1 + buttonh) : 0;
	c->h = c->fixedh + c->deedsh;
}

/* Where every card goes (Layout.js): cards grouped by app into decks, the
 * newest deck first. A shut deck shows its front card with two more peeking
 * out below, each a little smaller, all at the front card's size; the open
 * one lays its cards out in full. */
static void
place(void)
{
	Note *n, *m, *deck[MAXNOTES];
	Card c;
	int y = 0, r, nd, open, fronth, frontw, decktop, maxw;

	for (n = notes; n; n = n->next)
		n->mark = n->leaving;
	nbands = 0;
	for (n = notes; n; n = n->next) {
		if (n->mark)
			continue;
		nd = 0;
		for (m = n; m && nd < MAXNOTES; m = m->next)
			if (!m->mark && !strcmp(group(m), group(n))) {
				m->mark = 1;
				deck[nd++] = m;
			}
		open = expanded && opendeck && !strcmp(opendeck, group(n));
		if (y)
			y += deckgap;
		decktop = y;
		fronth = frontw = maxw = 0;
		for (r = 0; r < nd; r++) {
			m = deck[r];
			m->front = r == 0;
			m->open = open;
			m->z = 1000 - r;
			measure(m, &c);
			freecard(&c);
			if (r == 0) {
				fronth = c.h;
				frontw = c.w;
			}
			if (open) {
				m->to = (Place){ y, 1, 1, c.h, c.w };
				m->hidden = 0;
				y += c.h + gap;
				maxw = MAX(maxw, c.w);
			} else {
				m->hidden = r >= visible;
				m->to = (Place){ decktop + r * peek, MAX(0.7, 1 - r * shrink),
					r == 0 ? 1 : m->hidden ? 0 : r == visible - 1 ? fade : 0.85, fronth, frontw };
				maxw = frontw;
			}
		}
		if (open)
			y -= gap;
		else
			y = decktop + fronth + MIN(nd - 1, visible - 1) * peek;
		if (nbands < MAXNOTES)
			bands[nbands++] = (Rect){ winw - maxw, decktop, maxw, y - decktop };
	}
}

/* Only the decks take the pointer; clicks anywhere else go through. */
static void
shape(void)
{
	XRectangle rects[MAXNOTES];
	int i;

	for (i = 0; i < nbands; i++)
		rects[i] = (XRectangle){ bands[i].x, bands[i].y, bands[i].w, bands[i].h };
	XShapeCombineRectangles(dpy, win, ShapeInput, 0, 0, rects, nbands, ShapeSet, Unsorted);
}

static gboolean
tick(gpointer data)
{
	Note *n, *next;

	t = MIN(1.0, (now() - scenestart) / (scenems * 1000.0));
	if (t >= 1) {
		for (n = notes; n; n = next) {
			next = n->next;
			if (n->leaving && now() >= n->gone) {
				unlink_(&notes, n);
				freenote(n);
			}
		}
	}
	draw();
	if (t >= 1) {
		animsrc = 0;
		if (!notes && mapped) {
			XUnmapWindow(dpy, win);
			XFlush(dpy);
			mapped = 0;
		}
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

/* Lays everything out again and moves it there over ms, from where the last
 * snapshot found it. A card new to the scene drops in from above, fading in. */
static void
relayout(int ms)
{
	Note *n;

	keepselection();
	place();
	for (n = notes; n; n = n->next)
		if (!n->placed) {
			n->was = n->to;
			n->was.y -= travel;
			n->was.opacity = 0;
			n->placed = 1;
		}
	shape();
	scenems = ms;
	scenestart = now();
	t = 0;
	if (!animsrc)
		animsrc = g_timeout_add(16, tick, NULL);
	draw();
	ageschedule();
}

/* Ages change on their own: wake when the next one does, and only then. */
static gboolean
agetick(gpointer data)
{
	agesrc = 0;
	snapshot();
	relayout(arrivems);
	return G_SOURCE_REMOVE;
}

static void
ageschedule(void)
{
	Note *n;
	gint64 tnow = g_get_real_time() / G_USEC_PER_SEC, s, wait = G_MAXINT64;

	if (agesrc)
		g_source_remove(agesrc);
	agesrc = 0;
	for (n = notes; n; n = n->next) {
		if (n->leaving || !n->ts)
			continue;
		s = MAX(0, tnow - n->ts);
		if (s < 300)
			wait = MIN(wait, 300 - s);
		else if (s < 3600)
			wait = MIN(wait, 60 * ((s + 30) / 60) + 30 - s);
		else
			wait = MIN(wait, 60 - tnow % 60);   /* the clock's minute, and midnight */
	}
	if (wait != G_MAXINT64)
		agesrc = g_timeout_add(MAX(1, wait) * 1000 + 50, agetick, NULL);
}

/* ------------------------------------------------------------------ drawing */

static void
drawthumb(cairo_t *cr, Note *n, double x, double y)
{
	PangoLayout *l;
	int tw, th;

	if (n->icon) {
		cairo_save(cr);
		if (n->photo) {
			roundrect(cr, x, y, thumbsize, thumbsize, radius);
			cairo_clip(cr);
		}
		if (n->mono) {
			source(cr, fg, 1, 0.85);
			cairo_mask_surface(cr, n->icon, x, y);
		} else {
			cairo_set_source_surface(cr, n->icon, x, y);
			cairo_paint(cr);
		}
		cairo_restore(cr);
		return;
	}
	/* The letter, dim on a faint tile. */
	roundrect(cr, x, y, thumbsize, thumbsize, radius);
	source(cr, fg, 1, fillalpha);
	cairo_fill(cr);
	l = layout(font, lettersize, PANGO_WEIGHT_SEMIBOLD, n->letter, 0);
	pango_layout_get_pixel_size(l, &tw, &th);
	source(cr, fg, 1.4, 1);
	show(cr, l, x + (thumbsize - tw) / 2.0, y + (thumbsize - th) / 2.0);
	g_object_unref(l);
}

/* The buttons, as a bar along the card's bottom edge: a hairline above,
 * three to a line split by hairlines, a short last line stretched across. */
static void
drawdeeds(cairo_t *cr, Note *n, Card *c, double w, double h)
{
	int cols = MIN(3, n->nactions), rows = (n->nactions + 2) / 3, i, line, slot, perline;
	double barw = w - 2 * border, top = h - border - rows * (1 + buttonh), x0, x1, y;
	PangoLayout *l, *hint;
	int tw, th, hot, hw, hh;
	double lx;

	for (i = 0; i < n->nactions; i++) {
		line = i / cols;
		slot = i % cols;
		perline = line < rows - 1 ? cols : n->nactions - line * cols;
		x0 = border + round(slot * barw / perline);
		x1 = border + round((slot + 1) * barw / perline);
		y = top + line * (1 + buttonh);
		hot = hovered(n) && hoverdeed == i;
		if (hot) {
			cairo_rectangle(cr, x0, y + 1, x1 - x0, buttonh);
			source(cr, fg, 1, hoveralpha);
			cairo_fill(cr);
		}
		source(cr, fg, 1.4, 0.35);
		cairo_rectangle(cr, x0, y, x1 - x0, 1);
		if (slot > 0)
			cairo_rectangle(cr, x0, y + 1, 1, buttonh);
		cairo_fill(cr);
		/* In keyboard mode each button shows its number key first, in the
		 * accent (DeedButton.qml's hint). */
		hint = NULL;
		hw = hh = 0;
		if (selected(n) && i < 9) {
			char num[2] = { '1' + i, '\0' };

			hint = layout(font, hintsize, PANGO_WEIGHT_BOLD, num, 0);
			pango_layout_get_pixel_size(hint, &hw, &hh);
		}
		l = layout(font, buttonsize, PANGO_WEIGHT_NORMAL, n->actions[2 * i + 1], 0);
		pango_layout_set_width(l, (int)(x1 - x0 - 16 - (hint ? hw + 6 : 0)) * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
		pango_layout_get_pixel_size(l, &tw, &th);
		lx = x0 + (x1 - x0 - tw - (hint ? hw + 6 : 0)) / 2.0;
		if (hint) {
			source(cr, accent, 1, 1);
			show(cr, hint, lx, y + 1 + (buttonh - hh) / 2.0);
			g_object_unref(hint);
			lx += hw + 6;
		}
		source(cr, fg, hot ? 1 : 1.15, 1);
		show(cr, l, lx, y + 1 + (buttonh - th) / 2.0);
		g_object_unref(l);
	}
}

static void
drawcard(cairo_t *cr, Note *n)
{
	Place p = at(n);
	Card c;
	PangoLayout *x;
	int tw, th;

	if (p.opacity <= 0.003)
		return;
	measure(n, &c);
	cairo_save(cr);
	cairo_translate(cr, winw - p.w + p.w / 2, p.y);
	cairo_scale(cr, p.scale, p.scale);
	cairo_translate(cr, -p.w / 2, 0);
	cairo_push_group(cr);

	roundrect(cr, 0, 0, p.w, p.h, radius);
	cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
	cairo_fill(cr);
	/* The keyboard's card is tinted with the hover fill, buttons and all. */
	if (selected(n)) {
		roundrect(cr, border, border, p.w - 2 * border, p.h - 2 * border, radius - border);
		source(cr, fg, 1, hoveralpha);
		cairo_fill(cr);
	}

	/* Behind the front of a shut deck a card is only a shape: the text would
	 * read through the one in front. */
	if (n->front || n->open) {
		cairo_save(cr);
		roundrect(cr, border, border, p.w - 2 * border, p.h - 2 * border, radius - border);
		cairo_clip(cr);
		if (c.thumb)
			drawthumb(cr, n, border + padx, c.thumby);
		source(cr, fg, 1, 1);
		pango_layout_get_pixel_size(c.title, &tw, &th);
		show(cr, c.title, c.colx, c.coly + (c.headh - th) / 2.0);
		if (c.body) {
			source(cr, fg, 1.15, 1);
			show(cr, c.body, c.colx, c.coly + c.headh + linegap);
		}
		/* The close mark, on hover, where the time is. */
		if (hovered(n)) {
			x = layout(font, closesize, PANGO_WEIGHT_NORMAL, "✕", 0);
			source(cr, fg, hoverclose && !selected(n) ? 1 : 1.4, 1);
			show(cr, x, c.colx + c.colw - closew + 3, c.coly + (c.headh - closeh) / 2.0);
			g_object_unref(x);
		} else if (*c.age) {
			x = layout(font, agesize, PANGO_WEIGHT_NORMAL, c.age, 0);
			pango_layout_get_pixel_size(x, &tw, &th);
			source(cr, fg, 1.4, 1);
			show(cr, x, c.colx + c.colw - c.slotw + (c.slotw - tw) / 2.0, c.coly + (c.headh - th) / 2.0);
			g_object_unref(x);
		}
		if (c.deedsh && p.h > c.fixedh)
			drawdeeds(cr, n, &c, p.w, p.h);
		cairo_restore(cr);
	}

	roundrect(cr, border / 2.0, border / 2.0, p.w - border, p.h - border, radius - border / 2.0);
	cairo_set_line_width(cr, border);
	source(cr, accent, 1, 1);
	cairo_stroke(cr);

	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, p.opacity);
	cairo_restore(cr);
	freecard(&c);
}

static int
byz(const void *a, const void *b)
{
	return (*(Note *const *)a)->z - (*(Note *const *)b)->z;
}

static void
draw(void)
{
	Note *n, *order[2 * MAXNOTES];
	cairo_t *cr;
	int count = 0, i;

	if (!mapped)
		return;
	for (n = notes; n && count < (int)LENGTH(order); n = n->next)
		order[count++] = n;
	qsort(order, count, sizeof *order, byz);

	cr = cairo_create(surface);
	cairo_push_group(cr);
	for (i = 0; i < count; i++)
		drawcard(cr, order[i]);
	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	XFlush(dpy);
}

/* ------------------------------------------------------------------- window */

static long *
cardinals(Window w, Atom a, unsigned long *n)
{
	Atom type;
	int format;
	unsigned long after;
	unsigned char *data = NULL;

	*n = 0;
	if (XGetWindowProperty(dpy, w, a, 0, 1024, False, AnyPropertyType, &type, &format, n, &after, &data) != Success ||
	    !data || format != 32) {
		if (data)
			XFree(data);
		*n = 0;
		return NULL;
	}
	return (long *)data;
}

/* The bar's state from dwm: [0] the bar is on, [4] a fullscreen window is in
 * view. */
static int
barstate(int i, int def)
{
	unsigned long n;
	long *v = cardinals(root, bar_state, &n);
	int r = def;

	if (v && n > (unsigned long)i)
		r = v[i];
	if (v)
		XFree(v);
	return r;
}

/* The deck hangs from the monitor's top-right corner, under the bar. */
static void
placewindow(void)
{
	XineramaScreenInfo *info;
	int mx = 0, my = 0, mw = DisplayWidth(dpy, screen), mh = DisplayHeight(dpy, screen), n, top;

	if (XineramaIsActive(dpy) && (info = XineramaQueryScreens(dpy, &n))) {
		mx = info[0].x_org;
		my = info[0].y_org;
		mw = info[0].width;
		mh = info[0].height;
		XFree(info);
	}
	top = (barstate(0, 1) ? barheight : 0) + gapsout;
	winx = mx + mw - gapsout - maxwidth;
	winy = my + top;
	if (winw != maxwidth || winh != mh - top - gapsout) {
		winw = maxwidth;
		winh = mh - top - gapsout;
		cairo_xlib_surface_set_size(surface, winw, winh);
	}
	XMoveResizeWindow(dpy, win, winx, winy, winw, winh);
}

static void
raise_(void)
{
	if (!mapped) {
		placewindow();
		XMapRaised(dpy, win);
		mapped = 1;
	} else {
		XRaiseWindow(dpy, win);
	}
}

/* Brings up a window of the card's app, as Omarchy's click does for a card
 * without a default action: dwm takes a taskbar activation as "go there". */
static void
focusapp(Note *n)
{
	unsigned long count, i;
	long *list = cardinals(root, net_client_list, &count);
	XClassHint ch;
	XEvent ev = { 0 };
	Window found = None;
	char *want[2] = { n->entry, n->app };
	int j;

	if (!list)
		return;
	for (i = count; i-- > 0 && !found;) {
		if (!XGetClassHint(dpy, list[i], &ch))
			continue;
		for (j = 0; j < 2 && !found; j++)
			if (want[j] && *want[j] && ((ch.res_class && !strcasecmp(ch.res_class, want[j])) ||
			    (ch.res_name && !strcasecmp(ch.res_name, want[j]))))
				found = list[i];
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	XFree(list);
	if (!found)
		return;
	ev.xclient.type = ClientMessage;
	ev.xclient.window = found;
	ev.xclient.message_type = net_active_window;
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = 2;
	ev.xclient.data.l[1] = CurrentTime;
	XSendEvent(dpy, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
	XFlush(dpy);
}

/* ------------------------------------------------------------------- timers */

static gboolean expire(gpointer data);

static void
schedule(void)
{
	Note *n;
	gint64 soonest = G_MAXINT64;

	if (expirysrc)
		g_source_remove(expirysrc);
	expirysrc = 0;
	if (paused)
		return;
	for (n = notes; n; n = n->next)
		if (!n->leaving && n->duration)
			soonest = MIN(soonest, n->deadline);
	if (soonest != G_MAXINT64)
		expirysrc = g_timeout_add(MAX(0, (soonest - now()) / 1000) + 1, expire, NULL);
}

/* The pointer over the deck holds every card's time where it is. */
static void
pause_(int on)
{
	Note *n;
	gint64 tnow = now();

	if (on == paused)
		return;
	paused = on;
	for (n = notes; n; n = n->next) {
		if (on)
			n->remaining = MAX(0, n->deadline - tnow);
		else
			n->deadline = tnow + n->remaining;
	}
	schedule();
}

/* Starts a card on its way out. Take a snapshot first, relayout after. */
static void
closenote(Note *n, guint32 reason)
{
	n->was = at(n);
	n->to = n->was;
	n->to.y -= travel / 2;
	n->to.opacity = 0;
	n->leaving = 1;
	n->gone = now() + leavems * 1000;
	if (hoverid == n->id)
		hoverid = 0;
	remember(n);
	signalclosed(n->id, reason);
}

static gboolean
expire(gpointer data)
{
	Note *n;
	gint64 tnow = now();
	int any = 0;

	expirysrc = 0;
	snapshot();
	for (n = notes; n; n = n->next)
		if (!n->leaving && n->duration && n->deadline <= tnow + 1000) {
			closenote(n, 1);
			any = 1;
		}
	if (any)
		relayout(leavems);
	schedule();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------ showing them */

static void
insert(Note *n)
{
	snapshot();
	n->next = notes;
	notes = n;
	startclock(n);
	raise_();
	relayout(arrivems);
	schedule();
}

static void releaseheld(void);
static gboolean heldtoolong(gpointer data) { heldsrc = 0; releaseheld(); return G_SOURCE_REMOVE; }

/* New cards wait while the pointer holds an open deck, or they'd move it
 * out from under it; 30 s at most. */
static void
hold(Note *n)
{
	Note **pp = &held;

	while (*pp)
		pp = &(*pp)->next;
	*pp = n;
	if (!heldsrc)
		heldsrc = g_timeout_add(heldms, heldtoolong, NULL);
}

static void
releaseheld(void)
{
	Note *n;

	if (heldsrc)
		g_source_remove(heldsrc);
	heldsrc = 0;
	while ((n = held)) {
		held = n->next;
		n->next = NULL;
		insert(n);
	}
}

static int
holding(void)
{
	return (pointerin && expanded) || keyboard;
}

static guint32
notify(const char *app, guint32 replaces, const char *appicon, const char *summary, const char *body,
       const char **actions, GVariant *hints, gint32 timeout)
{
	Note *n, *old = NULL;
	guchar urgency = 1;
	gboolean flag;
	const char *s;
	int i, update;

	loadcolors();
	if (replaces)
		old = findnote(replaces);

	n = g_new0(Note, 1);
	n->ts = g_get_real_time() / G_USEC_PER_SEC;
	n->app = xstrdup(app);
	n->summary = xstrdup(summary);
	n->body = body && *body ? markup(body) : NULL;
	if (g_variant_lookup(hints, "urgency", "y", &urgency))
		n->urgency = MIN(urgency, 2);
	else
		n->urgency = 1;
	if (g_variant_lookup(hints, "transient", "b", &flag))
		n->transient = flag;
	if (g_variant_lookup(hints, "resident", "b", &flag))
		n->resident = flag;
	n->entry = xstrdup(g_variant_lookup(hints, "desktop-entry", "&s", &s) ? s : "");
	if (g_variant_lookup(hints, "x-dunst-stack-tag", "&s", &s) ||
	    g_variant_lookup(hints, "x-canonical-private-synchronous", "&s", &s))
		n->tag = xstrdup(s);
	for (i = 0; actions[i] && actions[i + 1]; i += 2) {
		if (!strcmp(actions[i], "default")) {
			n->hasdefault = 1;
			continue;
		}
		if (n->nactions == MAXACTIONS || !*actions[i + 1])
			continue;
		n->actions[2 * n->nactions] = xstrdup(actions[i]);
		n->actions[2 * n->nactions + 1] = xstrdup(actions[i + 1]);
		n->nactions++;
	}
	n->duration = durationfor(n->urgency, timeout);
	findicon(n, appicon, hints);
	/* Omarchy's own toasts and bare notify-send calls name no app worth a
	 * letter, and a summary that opens with a glyph has its mark. */
	if (!n->icon && *n->app && strcmp(n->app, "notify-send") && strcmp(n->app, "devos") &&
	    !glyphled(n->summary)) {
		char *up = g_utf8_strup(n->app, g_utf8_next_char(n->app) - n->app);

		snprintf(n->letter, sizeof n->letter, "%s", up);
		g_free(up);
	}

	/* A stack tag replaces the card with the same tag. */
	if (!old && n->tag)
		for (old = notes; old; old = old->next)
			if (!old->leaving && old->tag && !strcmp(old->tag, n->tag) && !strcmp(old->app, n->app))
				break;
	update = old != NULL;
	n->id = update ? old->id : nextid++;
	if (!nextid)
		nextid = 1;

	/* Quiet, or a fullscreen window in view: only critical ones show. */
	if (n->urgency != 2 && (quiet || barstate(4, 0))) {
		remember(n);
		signalclosed(n->id, 1);
		freenote(n);
		if (old) {
			snapshot();
			closenote(old, 3);
			relayout(leavems);
		}
		return update ? old->id : n->id;
	}

	if (update) {
		/* An update, in place, with a fresh life of its own. */
		snapshot();
		n->was = old->was;
		n->to = old->to;
		n->placed = old->placed;
		{
			Note **pp;

			for (pp = &notes; *pp != old; pp = &(*pp)->next)
				;
			n->next = old->next;
			*pp = n;
		}
		old->next = NULL;
		freenote(old);
		startclock(n);
		if (paused)
			n->remaining = (gint64)n->duration * 1000;
		raise_();
		relayout(arrivems);
		schedule();
		return n->id;
	}

	/* No more than a hundred: the oldest goes. */
	if (live() >= MAXNOTES) {
		Note *last = NULL, *p;

		for (p = notes; p; p = p->next)
			if (!p->leaving)
				last = p;
		snapshot();
		closenote(last, 1);
	}
	if (holding())
		hold(n);
	else
		insert(n);
	return n->id;
}

static Note *
newest(void)
{
	Note *n;

	for (n = notes; n; n = n->next)
		if (!n->leaving)
			return n;
	return NULL;
}

static void
dismiss(Note *n)
{
	snapshot();
	closenote(n, 2);
	relayout(leavems);
	schedule();
}

/* A click on the card: its default action, else its app's window. */
static void
activate(Note *n)
{
	if (n->hasdefault)
		signalaction(n->id, "default");
	else
		focusapp(n);
	dismiss(n);
}

static void
invoke(Note *n, int i)
{
	signalaction(n->id, n->actions[2 * i]);
	if (!n->resident)
		dismiss(n);
}

static void
show_(Note *n)
{
	if (holding())
		hold(n);
	else
		insert(n);
}

/* The last few closed in the past day come back, the newest in front, for a
 * short while; critical ones wait again. They stay in history. With nothing,
 * a card says so: a key doing nothing looks broken (replayHistory). */
static int
replay(void)
{
	Note *h, *pick[64], *n;
	gint64 cutoff = g_get_real_time() / G_USEC_PER_SEC - retention;
	int count = 0, i;

	for (h = history; h && count < MIN(replaycount, (int)LENGTH(pick)); h = h->next)
		if (h->closed > cutoff)
			pick[count++] = h;
	for (i = count - 1; i >= 0; i--) {
		n = copynote(pick[i]);
		n->id = nextid++;
		n->replayed = 1;
		n->duration = n->urgency == 2 ? 0 : replayms;
		show_(n);
	}
	if (!count) {
		n = g_new0(Note, 1);
		n->id = nextid++;
		n->app = xstrdup("devos");
		n->summary = xstrdup("\U000f009a  No recent notifications");
		n->entry = xstrdup("");
		n->urgency = 0;
		n->replayed = 1;
		n->ts = g_get_real_time() / G_USEC_PER_SEC;
		n->duration = lowms;
		show_(n);
	}
	return count > 0;
}

static void
savequiet(void)
{
	char *dir = g_build_filename(g_get_user_state_dir(), "devos", NULL);
	char *path = g_build_filename(dir, "notify-quiet", NULL);

	if (quiet) {
		g_mkdir_with_parents(dir, 0755);
		g_file_set_contents(path, "on\n", -1, NULL);
	} else {
		unlink(path);
	}
	g_free(path);
	g_free(dir);
}

static void
loadquiet(void)
{
	char *path = g_build_filename(g_get_user_state_dir(), "devos", "notify-quiet", NULL);

	quiet = g_file_test(path, G_FILE_TEST_EXISTS);
	g_free(path);
}

/* ----------------------------------------------------------------- keyboard */

/* The cards in the order they stand: deck by deck, front to back. */
static int
order(Note **out, int max)
{
	Note *n, *m;
	int count = 0;

	for (n = notes; n; n = n->next)
		n->mark = n->leaving;
	for (n = notes; n; n = n->next) {
		if (n->mark)
			continue;
		for (m = n; m; m = m->next)
			if (!m->mark && !strcmp(group(m), group(n))) {
				m->mark = 1;
				if (count < max)
					out[count++] = m;
			}
	}
	return count;
}

static int
indexof(Note **list, int count, guint32 id)
{
	int i;

	for (i = 0; i < count; i++)
		if (list[i]->id == id)
			return i;
	return -1;
}

static void
choose(Note *n)
{
	keyid = n->id;
	expanded = 1;
	if (!opendeck || strcmp(opendeck, group(n))) {
		g_free(opendeck);
		opendeck = xstrdup(group(n));
	}
}

/* The deck doesn't scroll: a card that would open past the bottom of the
 * screen is out of reach (Service.qml's reachable). Lays out to see. */
static int
reachable(Note *n)
{
	choose(n);
	place();
	return n->to.y + n->to.h <= winh;
}

static gboolean
idle(gpointer data)
{
	idlesrc = 0;
	stopkeyboard();
	return G_SOURCE_REMOVE;
}

static void
stopkeyboard(void)
{
	if (!keyboard)
		return;
	keyboard = 0;
	keyid = 0;
	if (idlesrc)
		g_source_remove(idlesrc), idlesrc = 0;
	if (grabsrc)
		g_source_remove(grabsrc), grabsrc = 0;
	XUngrabKeyboard(dpy, CurrentTime);
	XFlush(dpy);
	snapshot();
	/* With the pointer over the deck, it stays as the pointer has it. */
	if (!pointerin) {
		expanded = 0;
		g_free(opendeck);
		opendeck = NULL;
		pause_(0);
	}
	relayout(leavems);
	if (!pointerin)
		releaseheld();
}

/* The card selected went away: the one that took its place, else the
 * nearest above it, else keyboard mode ends. */
static void
keepselection(void)
{
	static int busy;
	Note *list[MAXNOTES];
	int count, i;

	if (!keyboard || busy || findnote(keyid))
		return;
	busy = 1;
	count = order(list, MAXNOTES);
	for (i = MIN(keyindex, count - 1); i >= 0; i--)
		if (reachable(list[i]))
			break;
	busy = 0;
	if (i >= 0) {
		keyindex = i;
		return;
	}
	keyboard = 0;   /* nothing left: let go once this layout is done */
	g_idle_add(letgo, NULL);
}

static void
move(int step)
{
	Note *list[MAXNOTES], *was;
	int count = order(list, MAXNOTES), at = indexof(list, count, keyid), i;

	if (at < 0)
		return;
	was = list[at];
	snapshot();
	for (i = at + step; i >= 0 && i < count; i += step)
		if (reachable(list[i])) {
			keyindex = i;
			relayout(arrivems);
			return;
		}
	choose(was);
	relayout(arrivems);
}

static gboolean
grabkeys(gpointer data)
{
	if (XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess) {
		grabsrc = 0;
		return G_SOURCE_REMOVE;
	}
	/* dwm holds the keyboard until the key that ran us comes up. */
	if (++grabtries < 100)
		return G_SOURCE_CONTINUE;
	grabsrc = 0;
	fputs("devos-notify: couldn't take the keyboard\n", stderr);
	stopkeyboard();
	return G_SOURCE_REMOVE;
}

static int
startkeyboard(void)
{
	Note *list[MAXNOTES];
	int count = order(list, MAXNOTES);

	if (!count || !mapped)
		return 0;
	if (idlesrc)
		g_source_remove(idlesrc);
	idlesrc = g_timeout_add(keyidlems, idle, NULL);
	if (keyboard)
		return 1;
	keyboard = 1;
	keyindex = 0;
	snapshot();
	choose(list[0]);
	pause_(1);
	relayout(arrivems);
	grabtries = 0;
	if (grabkeys(NULL) == G_SOURCE_CONTINUE)
		grabsrc = g_timeout_add(10, grabkeys, NULL);
	return 1;
}

static void
keypress(XKeyEvent *e)
{
	char text[16] = "";
	KeySym ks;
	Note *n = findnote(keyid), *list[MAXNOTES];
	int len, at, count;

	if (!keyboard || !n)
		return;
	len = XLookupString(e, text, sizeof text - 1, &ks, NULL);
	text[MAX(0, len)] = '\0';
	if (idlesrc)
		g_source_remove(idlesrc);
	idlesrc = g_timeout_add(keyidlems, idle, NULL);

	switch (ks) {
	case XK_Escape:
		stopkeyboard();
		break;
	case XK_Down: case XK_j: case XK_Tab:
		move(1);
		break;
	case XK_Up: case XK_k: case XK_ISO_Left_Tab:
		move(-1);
		break;
	case XK_Return: case XK_KP_Enter:
		stopkeyboard();
		activate(n);
		break;
	case XK_Delete: case XK_BackSpace:
		count = order(list, MAXNOTES);
		at = indexof(list, count, keyid);
		keyindex = MAX(0, at);
		dismiss(n);
		break;
	default:
		if (len == 1 && text[0] >= '1' && text[0] <= '9' && text[0] - '1' < n->nactions) {
			stopkeyboard();
			invoke(n, text[0] - '1');
		}
	}
	if (!live())
		shut(NULL);
}

/* ------------------------------------------------------------------ pointer */

/* The card under (x, y), front first, and what on it. */
static Note *
cardat(int x, int y, int *close, int *deed)
{
	Note *n, *best = NULL;
	Place p, bp = { 0 };
	Card c;
	double lx, ly;
	int cols, rows, top, line, slot, perline, i;

	for (n = notes; n; n = n->next) {
		if (n->leaving || n->hidden)
			continue;
		p = at(n);
		if (x < winw - p.w || y < p.y || y >= p.y + p.h * p.scale)
			continue;
		if (!best || n->z > best->z || p.y > bp.y + 0.5) {
			/* A shut deck's front card is on top of those behind it. */
			if (best && !strcmp(group(best), group(n)) && best->z > n->z && !n->open)
				continue;
			best = n;
			bp = p;
		}
	}
	*close = 0;
	*deed = -1;
	if (!best || !(best->front || best->open))
		return best;
	measure(best, &c);
	lx = x - (winw - bp.w);
	ly = y - bp.y;
	if (hovered(best) && lx >= c.colx + c.colw - closew - 3 && lx < c.colx + c.colw + 3 &&
	    ly >= c.coly - 3 && ly < c.coly + c.headh + 3)
		*close = 1;
	if (c.deedsh && ly >= bp.h - border - c.deedsh) {
		cols = MIN(3, best->nactions);
		rows = (best->nactions + 2) / 3;
		top = bp.h - border - rows * (1 + buttonh);
		line = MIN(rows - 1, MAX(0, (int)((ly - top) / (1 + buttonh))));
		perline = line < rows - 1 ? cols : best->nactions - line * cols;
		slot = MIN(perline - 1, MAX(0, (int)((lx - border) * perline / (bp.w - 2 * border))));
		i = line * cols + slot;
		if (i < best->nactions)
			*deed = i;
	}
	freecard(&c);
	return best;
}

static gboolean
shut(gpointer data)
{
	gracesrc = 0;
	snapshot();
	pointerin = 0;
	hoverid = 0;
	/* The keyboard holds the deck it's in. */
	if (keyboard) {
		relayout(leavems);
		return G_SOURCE_REMOVE;
	}
	expanded = 0;
	g_free(opendeck);
	opendeck = NULL;
	relayout(leavems);
	pause_(0);
	releaseheld();
	return G_SOURCE_REMOVE;
}

static void
motion(int x, int y)
{
	int close, deed, moved = 0;
	Note *n = cardat(x, y, &close, &deed);

	if (gracesrc)
		g_source_remove(gracesrc), gracesrc = 0;
	if (!n)
		return;
	snapshot();
	if (!pointerin) {
		pointerin = 1;
		pause_(1);
		moved = 1;
	}
	/* The pointer over a deck opens it. */
	if (!expanded || !opendeck || strcmp(opendeck, group(n))) {
		expanded = 1;
		g_free(opendeck);
		opendeck = xstrdup(group(n));
		moved = 1;
	}
	if (hoverid != n->id) {
		hoverid = n->id;
		moved = 1;
	}
	if (moved) {
		n = cardat(x, y, &close, &deed);
		hoverclose = close;
		hoverdeed = deed;
		relayout(arrivems);
	} else if (close != hoverclose || deed != hoverdeed) {
		hoverclose = close;
		hoverdeed = deed;
		draw();
	}
}

static void
leave(void)
{
	if (pointerin && !gracesrc)
		gracesrc = g_timeout_add(graceems, shut, NULL);
}

static void
press(XButtonEvent *e)
{
	int close, deed;
	Note *n = cardat(e->x, e->y, &close, &deed);

	if (!n)
		return;
	if (e->button == Button1) {
		if (close)
			dismiss(n);
		else if (deed >= 0)
			invoke(n, deed);
		else
			activate(n);
	} else if (e->button == Button2 || e->button == Button3) {
		dismiss(n);
	}
	if (!live())
		shut(NULL);
}

static gboolean
xevents(gint fd, GIOCondition cond, gpointer data)
{
	XEvent ev;

	while (XPending(dpy)) {
		XNextEvent(dpy, &ev);
		switch (ev.type) {
		case MotionNotify:
			motion(ev.xmotion.x, ev.xmotion.y);
			break;
		case EnterNotify:
			motion(ev.xcrossing.x, ev.xcrossing.y);
			break;
		case LeaveNotify:
			if (ev.xcrossing.detail != NotifyInferior)
				leave();
			break;
		case ButtonPress:
			press(&ev.xbutton);
			break;
		case KeyPress:
			keypress(&ev.xkey);
			break;
		case Expose:
			if (!ev.xexpose.count)
				draw();
			break;
		}
	}
	return G_SOURCE_CONTINUE;
}

/* Xlib may have read events off the socket while answering a request. */
static gboolean
pump(gpointer data)
{
	xevents(0, 0, NULL);
	return G_SOURCE_REMOVE;
}

/* -------------------------------------------------------------------- d-bus */

static void
call(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
     GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
	Note *n;

	if (!strcmp(method, "Notify")) {
		const char *app, *icon, *summary, *body, **actions;
		guint32 replaces, id;
		gint32 timeout;
		GVariant *hints;

		g_variant_get(params, "(&su&s&s&s^a&s@a{sv}i)", &app, &replaces, &icon, &summary, &body,
		              &actions, &hints, &timeout);
		id = notify(app, replaces, icon, summary, body, actions, hints, timeout);
		g_free(actions);
		g_variant_unref(hints);
		g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", id));
	} else if (!strcmp(method, "CloseNotification")) {
		guint32 id;

		g_variant_get(params, "(u)", &id);
		if ((n = findnote(id))) {
			snapshot();
			closenote(n, 3);
			relayout(leavems);
			schedule();
		}
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "GetCapabilities")) {
		const char *caps[] = { "actions", "body", "body-markup", "icon-static", NULL };

		g_dbus_method_invocation_return_value(inv, g_variant_new("(^as)", caps));
	} else if (!strcmp(method, "GetServerInformation")) {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(ssss)", "devos-notify", "devos", "1.0", "1.2"));
	} else if (!strcmp(method, "Dismiss")) {
		if ((n = newest()))
			dismiss(n);
		g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", n != NULL));
	} else if (!strcmp(method, "DismissAll")) {
		snapshot();
		for (n = notes; n; n = n->next)
			if (!n->leaving)
				closenote(n, 2);
		relayout(leavems);
		schedule();
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "Invoke")) {
		if ((n = newest()))
			activate(n);
		g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", n != NULL));
	} else if (!strcmp(method, "History")) {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", replay()));
	} else if (!strcmp(method, "Keyboard")) {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", startkeyboard()));
	} else if (!strcmp(method, "Quiet")) {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", quiet));
	} else if (!strcmp(method, "SetQuiet")) {
		gboolean on;

		g_variant_get(params, "(b)", &on);
		quiet = on;
		savequiet();
		g_dbus_method_invocation_return_value(inv, NULL);
	} else {
		g_dbus_method_invocation_return_error(inv, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "%s", method);
	}
	g_idle_add(pump, NULL);
}

static const GDBusInterfaceVTable vtable = { call, NULL, NULL, { 0 } };

static void
acquired(GDBusConnection *c, const char *name, gpointer data)
{
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(introspection, NULL);
	int i;

	bus = c;
	for (i = 0; info->interfaces[i]; i++)
		g_dbus_connection_register_object(c, "/org/freedesktop/Notifications", info->interfaces[i],
		                                  &vtable, NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
}

static void
lost(GDBusConnection *c, const char *name, gpointer data)
{
	fprintf(stderr, "devos-notify: can't own %s; is another notification daemon running?\n", name);
	exit(1);
}

/* ------------------------------------------------------------------- daemon */

/* The lock lets the keyboard go before it takes it. */
static gboolean
letgousr1(gpointer data)
{
	stopkeyboard();
	XSync(dpy, False);
	return G_SOURCE_CONTINUE;
}

static int
daemonmain(void)
{
	XSetWindowAttributes wa = { 0 };
	XVisualInfo vi;
	Colormap cmap;
	Atom type, notification;
	cairo_surface_t *tmp;
	cairo_t *cr;
	cairo_font_options_t *fo;
	PangoLayout *l;

	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-notify: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	bar_state = XInternAtom(dpy, "_DEVOS_BAR_STATE", False);
	net_client_list = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
	net_active_window = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);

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
	wa.event_mask = ButtonPressMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask | ExposureMask;
	winw = winh = 1;
	win = XCreateWindow(dpy, root, 0, 0, winw, winh, 0, depth, InputOutput, visual,
	                    CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap | CWEventMask, &wa);
	XStoreName(dpy, win, "devos-notify");
	XSetClassHint(dpy, win, &(XClassHint){ "devos-notify", "devos-notify" });
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	notification = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NOTIFICATION", False);
	XChangeProperty(dpy, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&notification, 1);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, 60 /* XC_hand2 */));
	surface = cairo_xlib_surface_create(dpy, win, visual, winw, winh);

	tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cr = cairo_create(tmp);
	pango = pango_cairo_create_context(cr);
	pango_cairo_context_set_resolution(pango, 96);
	fo = cairo_font_options_create();
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
	pango_cairo_context_set_font_options(pango, fo);
	cairo_font_options_destroy(fo);
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);

	l = layout(font, closesize, PANGO_WEIGHT_NORMAL, "✕", 0);
	pango_layout_get_pixel_size(l, &closew, &closeh);
	closew += 6;
	g_object_unref(l);

	loadcolors();
	loadquiet();
	setupicons();

	loop = g_main_loop_new(NULL, FALSE);
	g_unix_fd_add(ConnectionNumber(dpy), G_IO_IN, xevents, NULL);
	g_unix_signal_add(SIGUSR1, letgousr1, NULL);
	g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.Notifications", G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
	               acquired, NULL, lost, NULL, NULL);
	XFlush(dpy);
	g_main_loop_run(loop);
	return 0;
}

/* ------------------------------------------------------------------- client */

static GVariant *
ask(const char *method, GVariant *params)
{
	GError *err = NULL;
	GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
	GVariant *r;

	if (!c) {
		fprintf(stderr, "devos-notify: %s\n", err->message);
		exit(1);
	}
	r = g_dbus_connection_call_sync(c, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
		"org.devos.Notifications", method, params, NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, &err);
	if (!r) {
		fprintf(stderr, "devos-notify: %s\n", err->message);
		exit(1);
	}
	return r;
}

static int
answer(GVariant *r)
{
	gboolean b = TRUE;

	if (g_variant_is_of_type(r, G_VARIANT_TYPE("(b)")))
		g_variant_get(r, "(b)", &b);
	g_variant_unref(r);
	return b ? 0 : 1;
}

static void
usage(void)
{
	fputs("usage: devos-notify daemon|dismiss|dismiss-all|invoke|history|keyboard|quiet [on|off|toggle]\n", stderr);
	exit(2);
}

int
main(int argc, char *argv[])
{
	gboolean on;

	if (argc < 2)
		usage();
	if (!strcmp(argv[1], "daemon"))
		return daemonmain();
	if (!strcmp(argv[1], "dismiss"))
		return answer(ask("Dismiss", NULL));
	if (!strcmp(argv[1], "dismiss-all"))
		return answer(ask("DismissAll", NULL));
	if (!strcmp(argv[1], "invoke"))
		return answer(ask("Invoke", NULL));
	if (!strcmp(argv[1], "history") || !strcmp(argv[1], "restore"))
		return answer(ask("History", NULL));
	if (!strcmp(argv[1], "keyboard"))
		return answer(ask("Keyboard", NULL));
	if (!strcmp(argv[1], "quiet")) {
		GVariant *r = ask("Quiet", NULL);

		g_variant_get(r, "(b)", &on);
		g_variant_unref(r);
		if (argc < 3) {
			puts(on ? "on" : "off");
			return 0;
		}
		if (!strcmp(argv[2], "on"))
			on = TRUE;
		else if (!strcmp(argv[2], "off"))
			on = FALSE;
		else if (!strcmp(argv[2], "toggle"))
			on = !on;
		else
			usage();
		answer(ask("SetQuiet", g_variant_new("(b)", on)));
		puts(on ? "on" : "off");
		return 0;
	}
	usage();
	return 2;
}
