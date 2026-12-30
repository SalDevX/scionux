#define _GNU_SOURCE
/* sxn-rain: digital rain falling over the wallpaper.
 *
 *   sxn-rain [--green|--dry] [--still] [--under]
 *       in the theme's colours, the classic green, or no rain; --still keeps
 *       a living wallpaper's pattern still, --under rains behind the blurred
 *       terminals too
 *   sxn-rain --film <w>x<h> <seconds> <scale> [the same options]
 *       frames of the current wallpaper alive, as raw RGBA on stdout
 *
 * A wallpaper with layers for it lives: live.c draws it, its pattern and the
 * rain with the GPU, in a window of its own. Over any other:
 *
 * A see-through window under every other, letting the pointer through, so the
 * wallpaper itself is never touched. The glyphs are drawn once, at each
 * brightness, into a sheet the X server keeps; a frame only copies the cells
 * that changed from it. Cells wholly under a window are left out, so it falls in
 * the gaps too, and with no wallpaper in view, or no compositor, nothing runs.
 *
 * With --under a tiled terminal with only the wallpaper beneath it doesn't cover
 * its cells, and has _SXN_RAINED on it (a CARDINAL, 1), by which picom shows what
 * lies under it (session/sxn-blur); under the others it leaves that out.
 *
 * A wallpaper can keep the rain off a part of it: a picture named after it,
 * ~/.config/scionux/rain/<its name without the extension>.png, black where
 * no rain falls, in the wallpaper's shape.
 *
 * SIGUSR1 stops it while the screen is locked, SIGUSR2 goes on. */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <cairo-xlib.h>
#include <pango/pangocairo.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "scionux.h"
#include "config.h"
#include "live.h"

#define LEVELS  12               /* a trail's brightnesses; one more for its head */
#define HEAD    (LEVELS + 1)
#define HUES    2
#define CELL(l, h, g) ((unsigned)(l) << 12 | (unsigned)(h) << 8 | (unsigned)(g))

/* Half-width katakana and digits, or without a font for them letters. */
static const char *const kana[] = {
	"ｱ", "ｲ", "ｳ", "ｴ", "ｵ", "ｶ", "ｷ", "ｸ", "ｹ", "ｺ", "ｻ", "ｼ", "ｽ", "ｾ", "ｿ", "ﾀ", "ﾁ", "ﾂ", "ﾃ", "ﾄ",
	"ﾅ", "ﾆ", "ﾇ", "ﾈ", "ﾉ", "ﾊ", "ﾋ", "ﾌ", "ﾍ", "ﾎ", "ﾏ", "ﾐ", "ﾑ", "ﾒ", "ﾓ", "ﾔ", "ﾕ", "ﾖ", "ﾗ", "ﾘ",
	"ﾜ", "ﾝ", "0", "1", "2", "3", "4", "5", "7", "8", "9", ":", "=", "*", "+", "<", ">",
};
#define GLYPHS ((int)(sizeof kana / sizeof *kana))

typedef struct {
	double at, speed;   /* the head's row, and cells a second */
	double wait;        /* seconds until it starts */
	double strength;
	int length, hue, row;
} Drop;

static Display *dpy;
static int screen, sw, sh;
static Window root, win, livewin;
static DvVisual vis;
static GC gc;
static Pixmap sheet;
static Atom themeatom, scaleatom, cmatom, clientsatom, tiledatom, rainedatom, pictureatom;
static double xk = 1;
static int cw, ch, top, cols, rows, barrows, usegreen, dry, stillpattern, under;
static int live;                    /* the wallpaper lives: live.c draws it all */
static Cell *cells;
static Area *seen, monitors[16];
static int nseen, nmonitors;
static Drop *drops;
static unsigned *shown;             /* each cell as it is on the window, 0 when clear */
static unsigned char *glyphs, *covered, *kept, *frosted;   /* a byte a cell; frosted: behind a terminal */
static int composited, falling;
static int wakefd[2];
static volatile sig_atomic_t paused, ending;

static void
onsignal(int sig)
{
	int e = errno;

	if (sig == SIGUSR1)
		paused = 1;
	else if (sig == SIGUSR2)
		paused = 0;
	else
		ending = 1;
	if (write(wakefd[1], "", 1) < 0) { /* full: it wakes anyway */ }
	errno = e;
}

/* Windows close while we ask about them. */
static int
xerror(Display *d, XErrorEvent *e)
{
	(void)d;
	(void)e;
	return 0;
}

static double
now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static double
chance(void)
{
	return random() / (RAND_MAX + 1.0);
}

static void
gethues(double hues[HUES][3])
{
	DvTheme t;

	dv_themedefaults(&t);
	dv_themeload(&t);
	memcpy(hues[0], t.accent, sizeof hues[0]);
	memcpy(hues[1], t.mark, sizeof hues[1]);
	if (usegreen) {
		dv_parsehex(green, hues[0]);
		dv_parsehex(green, hues[1]);
	}
}

static PangoLayout *
glyphlayout(cairo_t *cr)
{
	PangoLayout *lay = pango_cairo_create_layout(cr);
	PangoFontDescription *font = pango_font_description_from_string("JetBrainsMono Nerd Font, IPAGothic, monospace");

	pango_font_description_set_absolute_size(font, fontsize * xk * PANGO_SCALE);
	pango_font_description_set_weight(font, PANGO_WEIGHT_BOLD);
	pango_layout_set_font_description(lay, font);
	pango_font_description_free(font);
	return lay;
}

/* Glyph g in the cell at x, y, mirrored as the film's: the context is left
 * where it draws. */
static void
aim(cairo_t *cr, PangoLayout *lay, int g, int x, int y)
{
	int w, h;

	pango_layout_set_text(lay, kana[g], -1);
	if (pango_layout_get_unknown_glyphs_count(lay)) {
		char letter[2] = { 'A' + g % 26, 0 };

		pango_layout_set_text(lay, letter, -1);
	}
	pango_layout_get_pixel_size(lay, &w, &h);
	cairo_rectangle(cr, x, y, cw, ch);
	cairo_clip(cr);
	cairo_translate(cr, x + (cw + w) / 2.0, y + (ch - h) / 2.0);
	cairo_scale(cr, -1, 1);
	pango_cairo_update_layout(cr, lay);
}

/* The glyphs for live.c: each cell's glyph in its first byte, its dark edge
 * in the second. */
static void
makeglyphs(void)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, cw * GLYPHS, ch);
	cairo_t *cr = cairo_create(s);
	PangoLayout *lay = glyphlayout(cr);
	double hues[HUES][3];

	cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	for (int g = 0; g < GLYPHS; g++) {
		cairo_save(cr);
		aim(cr, lay, g, g * cw, 0);
		for (int e = 1; e <= 2; e++) {
			cairo_move_to(cr, 0, 0);
			pango_cairo_layout_path(cr, lay);
			cairo_set_source_rgb(cr, 0, e / 2.0, 0);
			cairo_set_line_width(cr, edge * xk * 2 / e);
			cairo_stroke(cr);
		}
		cairo_move_to(cr, 0, 0);
		cairo_set_source_rgb(cr, 0, 0, 1);
		pango_cairo_show_layout(cr, lay);
		cairo_restore(cr);
	}
	g_object_unref(lay);
	cairo_destroy(cr);
	cairo_surface_flush(s);
	gethues(hues);
	for (int h = 0; h < HUES; h++)
		for (int c = 0; c < 3; c++)
			hues[h][c] += (1 - hues[h][c]) * whiter;
	liveglyphs(cairo_image_surface_get_data(s), cw * GLYPHS, ch, GLYPHS, hues);
	cairo_surface_destroy(s);
}

/* ---- the sheet: a row for each hue's brightness, a column a glyph; under
 * them the hues again with a glow, for behind the terminals: blurred, a glyph's
 * thin lines are all but gone */

static void
makesheet(void)
{
	double hues[HUES][3], light[3];
	int nh = under ? 2 * HUES : HUES;
	cairo_surface_t *s;
	cairo_t *cr;
	PangoLayout *lay;

	gethues(hues);
	if (sheet)
		XFreePixmap(dpy, sheet);
	sheet = XCreatePixmap(dpy, root, cw * GLYPHS, ch * nh * (HEAD + 1), vis.depth);
	s = cairo_xlib_surface_create(dpy, sheet, vis.visual, cw * GLYPHS, ch * nh * (HEAD + 1));
	cr = cairo_create(s);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	lay = glyphlayout(cr);
	for (int h = 0; h < nh; h++)
		for (int l = 1; l <= HEAD; l++)
			for (int g = 0; g < GLYPHS; g++) {
				double k = fmin(1, l / (double)LEVELS);
				int x = g * cw, y = (h * (HEAD + 1) + l) * ch;

				for (int c = 0; c < 3; c++)   /* the head nearly white, the hue still in it */
					light[c] = l == HEAD ? 0.8 + 0.2 * hues[h % HUES][c]
						: hues[h % HUES][c] + (1 - hues[h % HUES][c]) * whiter;
				if (h >= HUES) {
					cairo_rectangle(cr, x + cw * (1 - glowwidth) / 2, y, cw * glowwidth, ch);
					dv_rgba(cr, light, glow * k);
					cairo_fill(cr);
				}
				cairo_save(cr);
				aim(cr, lay, g, x, y);
				cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
				for (int e = 1; e <= 2 && h < HUES; e++) {   /* wide and faint, then narrow */
					cairo_move_to(cr, 0, 0);
					pango_cairo_layout_path(cr, lay);
					cairo_set_source_rgba(cr, 0, 0, 0, shade * k * e / 2);
					cairo_set_line_width(cr, edge * xk * 2 / e);
					cairo_stroke(cr);
				}
				cairo_move_to(cr, 0, 0);
				dv_rgba(cr, light, l == HEAD ? 1 : 0.1 + 0.9 * k);
				pango_cairo_show_layout(cr, lay);
				cairo_restore(cr);
			}
	g_object_unref(lay);
	cairo_destroy(cr);
	cairo_surface_flush(s);
	cairo_surface_destroy(s);
}

/* ---- the cells */

static void
put(int c, int r, unsigned v)
{
	unsigned *at = &shown[r * cols + c];

	if (*at == v)
		return;
	*at = v;
	if (v)
		XCopyArea(dpy, sheet, win, gc, (v & 0xff) * cw, ((v >> 8 & 0xf) * (HEAD + 1) + (v >> 12)) * ch,
			cw, ch, c * cw, top + r * ch);
	else
		XClearArea(dpy, win, c * cw, top + r * ch, cw, ch, False);
}

static void
newdrop(Drop *d, int first)
{
	d->strength = faintest + (1 - faintest) * chance();
	/* the near ones fall faster */
	d->speed = slowest + (fastest - slowest) * (0.6 * d->strength + 0.4 * chance());
	d->length = shortest + (longest - shortest) * chance();
	d->hue = chance() < 0.22;
	d->wait = chance() * rest * (first ? 2 : 1);
	d->at = -1;
	d->row = -1;
}

static void
fall(double dt)
{
	for (int c = 0; c < cols; c++) {
		Drop *d = &drops[c];
		int from;

		if (d->wait > 0) {
			d->wait -= dt;
			continue;
		}
		from = d->row - d->length;
		d->at += d->speed * dt;
		while (d->row < (int)floor(d->at))
			if (++d->row < rows)
				glyphs[d->row * cols + c] = random() % GLYPHS;
		for (int r = MAX(0, from); r < rows && r <= d->row; r++) {
			int i = r * cols + c, behind = d->row - r, l;

			if (live) {
				double b = d->strength * pow(1 - (double)behind / d->length, 0.8);

				if (behind >= d->length)
					cells[i].bright = 0;
				else
					cells[i] = (Cell){ glyphs[i], !behind && d->strength >= 0.7 ? 255 : 1 + 230 * (behind ? b : 1),
						d->hue * 255, 255 * (0.12 + 0.8 * (d->strength - faintest) / (1 - faintest)) };
				if (behind && behind < d->length && chance() < flicker)
					glyphs[i] = random() % GLYPHS;
				continue;
			}
			if (covered[i] || kept[i] || behind >= d->length) {
				put(c, r, 0);
				continue;
			}
			if (behind && chance() < flicker)
				glyphs[i] = random() % GLYPHS;
			l = behind ? ceil(LEVELS * d->strength * pow(1 - (double)behind / d->length, 0.8)) : HEAD;
			if (!behind && d->strength < 0.7)   /* a far one's head is only bright */
				l = LEVELS;
			if (r < barrows)
				l = MIN(l, behindbar);
			put(c, r, CELL(MAX(1, l), d->hue + (frosted[i] ? HUES : 0), glyphs[i]));
		}
		if (d->row - d->length >= rows)
			newdrop(d, 0);
	}
	if (dpy)
		XFlush(dpy);
}

static void
startdrops(void)
{
	for (int c = 0; c < cols; c++)
		newdrop(&drops[c], 1);
}

static int
readwallpaper(char *file, int len)
{
	const char *home = getenv("HOME");
	char path[PATH_MAX];
	FILE *f;

	*file = '\0';
	snprintf(path, sizeof path, "%s/.local/state/scionux/background", home ? home : "");
	if ((f = fopen(path, "r"))) {
		if (fgets(file, len, f))
			file[strcspn(file, "\n")] = '\0';
		fclose(f);
	}
	return *file != '\0';
}

/* The part of the wallpaper its owner wants left alone. */
static void
readkept(void)
{
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME"), *name;
	char path[PATH_MAX], file[PATH_MAX], *dot;
	cairo_surface_t *s = NULL;

	memset(kept, 0, (size_t)cols * rows);
	readwallpaper(file, sizeof file);
	name = strrchr(file, '/');
	name = name ? name + 1 : file;
	if (!*name)
		return;
	if ((dot = strrchr(file, '.')) && dot > name)
		*dot = '\0';
	if (cfg && *cfg)
		snprintf(path, sizeof path, "%.1500s/scionux/rain/%.1500s.png", cfg, name);
	else
		snprintf(path, sizeof path, "%.1500s/.config/scionux/rain/%.1500s.png", home ? home : "", name);
	if (access(path, R_OK) || !(s = dv_image(path, 1, 1)))
		return;
	{
		int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
		cairo_surface_t *plain = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
		cairo_t *cr = cairo_create(plain);

		/* any kind of picture (16-bit too) as plain pixels, clear parts white */
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_paint(cr);
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_paint(cr);
		cairo_destroy(cr);
		cairo_surface_destroy(s);
		s = plain;
		cairo_surface_flush(s);
		int stride = cairo_image_surface_get_stride(s);
		const unsigned char *px = cairo_image_surface_get_data(s);
		int n = 0;
		XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &n);

		/* on each monitor filling it, as the wallpaper does */
		for (int i = 0; m && i < n && px; i++) {
			double k = fmax((double)m[i].width / w, (double)m[i].height / h);

			for (int r = 0; r < rows; r++)
				for (int c = 0; c < cols; c++) {
					int x0 = c * cw - m[i].x, y0 = top + r * ch - m[i].y, black = 0;

					if (x0 + cw <= 0 || y0 + ch <= 0 || x0 >= m[i].width || y0 >= m[i].height)
						continue;
					/* a few points of the cell: any black one keeps it clear */
					for (int p = 0; p < 9; p++) {
						int x = (x0 + cw * (p % 3) / 2.0 - m[i].width / 2.0) / k + w / 2.0;
						int y = (y0 + ch * (p / 3) / 2.0 - m[i].height / 2.0) / k + h / 2.0;

						if (x >= 0 && y >= 0 && x < w && y < h)
							black |= px[y * stride + x * 4 + 1] < 128;
					}
					if (black)
						kept[r * cols + c] = 1;
				}
		}
		if (m)
			XRRFreeMonitors(m);
	}
	cairo_surface_destroy(s);
}

static void
clearall(void)
{
	if (live)
		return;
	memset(shown, 0, sizeof *shown * cols * rows);
	XClearWindow(dpy, win);
}

/* A window's CARDINAL, 0 without it. */
static unsigned long
cardinal(Window w, Atom a)
{
	Atom type;
	int format;
	unsigned long n, after, v = 0;
	unsigned char *data = NULL;

	if (XGetWindowProperty(dpy, w, a, 0, 1, False, XA_CARDINAL, &type, &format, &n, &after, &data) == Success
	    && data) {
		if (format == 32 && n == 1)
			v = *(unsigned long *)(void *)data;
		XFree(data);
	}
	return v;
}

/* One of the terminals the blur is behind: sxn-blur's names for them. */
static int
isglass(Window w)
{
	static const char *const names[] = { "sxn-terminal", "sxn-agent", "sxn-calc", "sxn-console", "sxn-ask", "Alacritty" };
	XClassHint h = { 0 };
	int is = 0;

	if (!XGetClassHint(dpy, w, &h))
		return 0;
	for (size_t i = 0; i < sizeof names / sizeof *names; i++)
		is |= h.res_class && !strcmp(h.res_class, names[i]);
	XFree(h.res_name);
	XFree(h.res_class);
	return is;
}

/* Whether it rains behind the n-th window: a tiled terminal with no other
 * window beneath it. A floating one has its title bar's frame there. all[]
 * is bottom to top, at[] where each is, no width for those out of view. */
static int
rained(const Window *all, const XRectangle *at, int n)
{
	int is;

	if (!isglass(all[n]))
		return 0;
	XSelectInput(dpy, all[n], PropertyChangeMask);   /* for when it floats or is tiled */
	is = cardinal(all[n], tiledatom) != 0;
	for (int i = 0; i < n && is; i++)
		is = !at[i].width || at[i].x >= at[n].x + at[n].width || at[i].x + at[i].width <= at[n].x
			|| at[i].y >= at[n].y + at[n].height || at[i].y + at[i].height <= at[n].y;
	return is;
}

/* Tells picom, only when it changes. */
static void
mark(Window w, int is)
{
	unsigned long one = 1;

	if (is == (cardinal(w, rainedatom) == 1))
		return;
	if (is)
		XChangeProperty(dpy, w, rainedatom, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&one, 1);
	else
		XDeleteProperty(dpy, w, rainedatom);
}

/* The windows as they lie, bottom to top, by the server: the window manager's
 * own list has the focus' order. free it. */
static Window *
windows(unsigned long *n)
{
	Atom type;
	Window r, parent, *all = NULL, *mine = NULL, *list = NULL;
	int format;
	unsigned int na = 0;
	unsigned long nl = 0, after;
	unsigned char *data = NULL;

	*n = 0;
	if (XGetWindowProperty(dpy, root, clientsatom, 0, 4096, False, XA_WINDOW, &type, &format, &nl, &after, &data)
	    == Success && data && format == 32 && nl && XQueryTree(dpy, root, &r, &parent, &all, &na)
	    && (mine = malloc(nl * sizeof *mine))) {
		list = (Window *)(void *)data;
		for (unsigned int i = 0; i < na && *n < nl; i++)
			for (unsigned long j = 0; j < nl; j++)
				if (all[i] == list[j]) {
					mine[(*n)++] = all[i];
					break;
				}
	}
	if (all)
		XFree(all);
	if (data)
		XFree(data);
	return mine;
}

/* At the end nothing falls behind them any more. */
static void
unmark(void)
{
	unsigned long n;
	Window *all = windows(&n);

	for (unsigned long i = 0; i < n; i++)
		XDeleteProperty(dpy, all[i], rainedatom);
	free(all);
}

/* Which cells the windows in view cover, and whether to rain at all. */
static void
look(void)
{
	int was = falling;
	unsigned long n = 0, open = 0;
	Window *all = windows(&n);
	XRectangle *at = calloc(n + 1, sizeof *at);
	XWindowAttributes a;

	memset(covered, 0, (size_t)cols * rows);
	memset(frosted, 0, (size_t)cols * rows);
	if (all && at)
		for (unsigned long i = 0; i < n; i++) {
			if (!XGetWindowAttributes(dpy, all[i], &a) || a.map_state != IsViewable)
				continue;
			int right = a.x + a.width + 2 * a.border_width, bottom = a.y + a.height + 2 * a.border_width;
			/* the cells wholly inside it; the screen's last ones may reach past it */
			int x0 = MAX(0, (int)ceil(a.x / (double)cw)), y0 = MAX(0, (int)ceil((a.y - top) / (double)ch));
			int x1 = right >= sw ? cols : right / cw, y1 = bottom >= sh ? rows : (bottom - top) / ch;

			if (right <= 0 || bottom <= 0 || a.x >= sw || a.y >= sh)
				continue;
			at[i] = (XRectangle){ a.x, a.y, right - a.x, bottom - a.y };
			if (under) {
				int is = rained(all, at, i);

				mark(all[i], is);
				for (int r = y0; is && r < y1; r++)
					memset(frosted + r * cols + x0, 1, MAX(0, x1 - x0));
				if (is)
					continue;
			}
			for (int r = y0; r < y1; r++)
				for (int c = x0; c < x1; c++)
					covered[r * cols + c] = 1;
		}
	free(all);
	free(at);
	for (int i = 0; i < cols * rows; i++)
		open += !covered[i];
	falling = !paused && open && (live || (composited && !dry));
	/* what is in view, a rectangle for each run of cells, those alike in the
	 * rows under them joined */
	nseen = 0;
	for (int r = 0; live && r < rows; r++)
		for (int c = 0, from; c < cols; c++) {
			Area a;
			int i;

			if (covered[r * cols + c])
				continue;
			for (from = c; c < cols && !covered[r * cols + c]; c++)
				;
			a = (Area){ from * cw, r * ch, MIN(c * cw, sw) - from * cw, MIN(ch, sh - r * ch) };
			for (i = nseen - 1; i >= 0 && i >= nseen - 2 * cols; i--)
				if (seen[i].x == a.x && seen[i].w == a.w && seen[i].y + seen[i].h == a.y)
					break;
			if (i >= 0 && i >= nseen - 2 * cols)
				seen[i].h += a.h;
			else
				seen[nseen++] = a;
		}
	if (!falling && was && !paused)
		clearall();
	else if (falling && !live)
		for (int i = 0; i < cols * rows; i++)
			if (covered[i] || kept[i])
				put(i % cols, i / cols, 0);
	XFlush(dpy);
}

/* The cells, at the screen's size and scale. */
static void
makecells(void)
{
	cw = dv_pixels(cellw, xk), ch = dv_pixels(cellh, xk), top = 0;
	barrows = (dv_pixels(barh, xk) + ch - 1) / ch;
	cols = (sw + cw - 1) / cw, rows = MAX(1, (sh - top + ch - 1) / ch);
	free(drops);
	free(shown);
	free(glyphs);
	free(covered);
	free(frosted);
	free(kept);
	free(cells);
	free(seen);
	drops = calloc(cols, sizeof *drops);
	shown = calloc((size_t)cols * rows, sizeof *shown);
	glyphs = calloc(cols, rows);
	covered = calloc(cols, rows);
	frosted = calloc(cols, rows);
	kept = calloc(cols, rows);
	cells = calloc((size_t)cols * rows, sizeof *cells);
	seen = calloc((size_t)cols * rows, sizeof *seen);
	if (!drops || !shown || !glyphs || !covered || !frosted || !kept || !cells || !seen) {
		fputs("sxn-rain: out of memory\n", stderr);
		exit(1);
	}
	startdrops();
}

static void
endlive(void)
{
	if (livewin) {
		liveclose();
		XDestroyWindow(dpy, livewin);
	}
	livewin = None;
	live = 0;
}

/* Whether the wallpaper lives, and all it needs then. */
static void
wake(void)
{
	char file[PATH_MAX], dir[PATH_MAX];

	endlive();
	if (!stillpattern && readwallpaper(file, sizeof file) && livefolder(file, dir, sizeof dir)) {
		XSetWindowAttributes wa = { .override_redirect = True };
		XVisualInfo want = { .visualid = liveopen(dpy) }, *v = NULL;
		XClassHint hint = { "sxn-rain", "sxn-rain" };
		Atom desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
		int n = 0;

		if (want.visualid && (v = XGetVisualInfo(dpy, VisualIDMask, &want, &n)) && n) {
			wa.colormap = XCreateColormap(dpy, root, v->visual, AllocNone);
			livewin = XCreateWindow(dpy, root, 0, 0, sw, sh, 0, v->depth, InputOutput, v->visual,
				CWOverrideRedirect | CWColormap | CWBackPixmap | CWBorderPixel, &wa);
			XSetClassHint(dpy, livewin, &hint);
			XStoreName(dpy, livewin, "sxn-rain");
			XChangeProperty(dpy, livewin, XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32,
				PropModeReplace, (unsigned char *)&desktop, 1);
			dv_xpassthrough(dpy, livewin);
			live = livewindow(livewin, sw, sh) && liveload(file, dir);
		}
		if (v)
			XFree(v);
		if (!live) {
			fputs("sxn-rain: this wallpaper can't live here; it stays still\n", stderr);
			endlive();
		}
	}
	memset(cells, 0, sizeof *cells * cols * rows);
	memset(shown, 0, sizeof *shown * cols * rows);
	XClearWindow(dpy, win);
	startdrops();
	if (live) {
		makeglyphs();
		XUnmapWindow(dpy, win);
		XLowerWindow(dpy, livewin);
	} else {
		makesheet();
		readkept();
		if (composited && !dry) {   /* without one it would hide the wallpaper */
			XLowerWindow(dpy, win);
			XMapWindow(dpy, win);
		}
	}
}

static void
readmonitors(void)
{
	XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &nmonitors);

	nmonitors = m ? MIN(nmonitors, 16) : 0;
	for (int i = 0; i < nmonitors; i++)
		monitors[i] = (Area){ m[i].x, m[i].y, m[i].width, m[i].height };
	if (m)
		XRRFreeMonitors(m);
	if (!nmonitors)
		monitors[nmonitors++] = (Area){ 0, 0, sw, sh };
}

static void
setup(void)
{
	xk = dv_xscale(dpy);
	makecells();
	readmonitors();
	XMoveResizeWindow(dpy, win, 0, 0, sw, sh);
	wake();
}

static void
drawlive(double t)
{
	Scene s = { sw, sh, cw, ch, cols, rows, dv_pixels(barh, xk), cells, monitors, nmonitors, seen, nseen };

	livedraw(&s, t);
	if (livewin)   /* shown once there is a picture in it */
		XMapWindow(dpy, livewin);
}

/* The living wallpaper as raw frames, without a display. */
static int
film(int argc, char *argv[])
{
	char file[PATH_MAX], dir[PATH_MAX];
	unsigned char *px;
	double t = 60, spent = 0, length;

	if (argc < 5 || sscanf(argv[2], "%dx%d", &sw, &sh) != 2 || sw < 16 || sh < 16 || (length = atof(argv[3])) <= 0
	    || (xk = atof(argv[4])) < 0.25) {
		fputs("usage: sxn-rain --film <w>x<h> <seconds> <scale>\n", stderr);
		return 2;
	}
	if (!readwallpaper(file, sizeof file) || !livefolder(file, dir, sizeof dir)) {
		fputs("sxn-rain: the wallpaper has no layers to live\n", stderr);
		return 1;
	}
	live = 1;
	srandom(3);
	makecells();
	monitors[nmonitors++] = (Area){ 0, 0, sw, sh };
	seen[nseen++] = monitors[0];
	if (!(px = malloc((size_t)sw * sh * 4)) || !liveopen(NULL) || !livewindow(0, sw, sh) || !liveload(file, dir)) {
		fputs("sxn-rain: can't draw it here\n", stderr);
		return 1;
	}
	makeglyphs();
	for (int i = 0; !dry && i < 8 * livefps; i++)
		fall(1.0 / livefps);
	for (int i = 0; i < length * livefps; i++, t += 1.0 / livefps) {
		double from = now();

		if (!dry)
			fall(1.0 / livefps);
		drawlive(t);
		spent += now() - from;
		liveread(px, sw, sh);
		for (int y = sh - 1; y >= 0; y--)   /* it comes bottom up */
			if (fwrite(px + (size_t)y * sw * 4, 4, sw, stdout) != (size_t)sw)
				return 1;
	}
	fprintf(stderr, "%.1f ms a frame\n", spent / ceil(length * livefps) * 1000);
	return 0;
}

int
main(int argc, char *argv[])
{
	XSetWindowAttributes wa = { .override_redirect = True, .event_mask = ExposureMask };
	XClassHint hint = { "sxn-rain", "sxn-rain" };
	struct sigaction sa = { .sa_handler = onsignal };
	Atom desktop;
	char name[32], junk[64];
	int fixes = 0, error;
	double next = 0, last = 0;

	for (int i = 1; i < argc; i++) {
		usegreen |= !strcmp(argv[i], "--green");
		dry |= !strcmp(argv[i], "--dry");
		stillpattern |= !strcmp(argv[i], "--still");
		under |= !strcmp(argv[i], "--under");
	}
	if (argc > 1 && !strcmp(argv[1], "--film"))
		return film(argc, argv);
	if (argc - 1 != usegreen + dry + stillpattern + under) {
		fputs("usage: sxn-rain [--green|--dry] [--still] [--under]\n", stderr);
		return 2;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-rain: can't open the display\n", stderr);
		return 1;
	}
	XSetErrorHandler(xerror);
	srandom(time(NULL) ^ getpid());
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	sw = DisplayWidth(dpy, screen), sh = DisplayHeight(dpy, screen);
	if (dv_xowned(dpy, dv_xselection(dpy, screen, "_SXN_RAIN")))
		return 0;   /* one a display */
	dv_xvisual(dpy, screen, &vis);
	if (vis.depth != 32 || !XFixesQueryExtension(dpy, &fixes, &error)) {
		fputs("sxn-rain: this display can't show it\n", stderr);
		return 1;
	}
	if (pipe2(wakefd, O_NONBLOCK | O_CLOEXEC) < 0)
		return 1;
	sigaction(SIGUSR1, &sa, NULL);
	sigaction(SIGUSR2, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	wa.colormap = vis.cmap;
	win = XCreateWindow(dpy, root, 0, 0, sw, sh, 0, vis.depth, InputOutput, vis.visual,
		CWOverrideRedirect | CWEventMask | CWColormap | CWBackPixel | CWBorderPixel, &wa);
	XSetClassHint(dpy, win, &hint);
	XStoreName(dpy, win, "sxn-rain");
	desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace,
		(unsigned char *)&desktop, 1);
	dv_xpassthrough(dpy, win);
	XSetSelectionOwner(dpy, dv_xselection(dpy, screen, "_SXN_RAIN"), win, CurrentTime);
	gc = XCreateGC(dpy, win, 0, NULL);
	XSetGraphicsExposures(dpy, gc, False);

	themeatom = XInternAtom(dpy, "_SXN_THEME", False);
	scaleatom = XInternAtom(dpy, "_SXN_SCALE", False);
	clientsatom = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
	tiledatom = XInternAtom(dpy, "_SXN_TILED", False);
	rainedatom = XInternAtom(dpy, "_SXN_RAINED", False);
	pictureatom = XInternAtom(dpy, "_XROOTPMAP_ID", False);
	snprintf(name, sizeof name, "_NET_WM_CM_S%d", screen);
	cmatom = XInternAtom(dpy, name, False);
	XSelectInput(dpy, root, PropertyChangeMask | SubstructureNotifyMask | StructureNotifyMask);
	XFixesSelectSelectionInput(dpy, root, cmatom, XFixesSetSelectionOwnerNotifyMask
		| XFixesSelectionWindowDestroyNotifyMask | XFixesSelectionClientCloseNotifyMask);
	composited = XGetSelectionOwner(dpy, cmatom) != None;
	setup();
	if (!under)
		unmark();   /* one that was killed left them */
	look();

	while (!ending) {
		struct pollfd fds[2] = { { ConnectionNumber(dpy), POLLIN, 0 }, { wakefd[0], POLLIN, 0 } };
		int again = 0;
		double left;

		XFlush(dpy);
		left = falling ? fmax(0, next - now()) : -1;
		if (!XEventsQueued(dpy, QueuedAlready) && poll(fds, 2, left < 0 ? -1 : (int)ceil(left * 1000)) < 0
		    && errno != EINTR)
			break;
		if (read(wakefd[0], junk, sizeof junk) > 0)
			again = 1;
		while (XPending(dpy)) {
			XEvent ev;

			XNextEvent(dpy, &ev);
			if (ev.type == PropertyNotify) {
				if (ev.xproperty.atom == themeatom) {
					if (live)
						makeglyphs();
					else
						makesheet();
					clearall();
				} else if (ev.xproperty.atom == scaleatom) {
					setup();
				} else if (ev.xproperty.atom == pictureatom) {
					wake();
				} else if (ev.xproperty.atom != clientsatom && !(under && ev.xproperty.atom == tiledatom)) {
					continue;
				}
				again = 1;
			} else if (ev.type == ConfigureNotify && ev.xconfigure.window == root) {
				readmonitors();
				if (ev.xconfigure.width != sw || ev.xconfigure.height != sh) {
					sw = ev.xconfigure.width, sh = ev.xconfigure.height;
					setup();
					again = 1;
				}
			} else if (ev.type == ConfigureNotify && ev.xconfigure.window != win && ev.xconfigure.window != livewin) {
				if (ev.xconfigure.above == None)   /* put under us */
					XLowerWindow(dpy, live ? livewin : win);
				/* another program's own popups move often: only windows count */
				if (!ev.xconfigure.override_redirect)
					again = 1;
			} else if ((ev.type == MapNotify || ev.type == UnmapNotify) && (ev.xmap.window == win
			    || ev.xmap.window == livewin)) {
				continue;
			} else if (ev.type == MapNotify || ev.type == UnmapNotify || ev.type == DestroyNotify) {
				again = 1;
			} else if (ev.type == Expose && !ev.xexpose.count) {
				clearall();
			} else if (ev.type == fixes + XFixesSelectionNotify) {
				composited = ((XFixesSelectionNotifyEvent *)(void *)&ev)->owner != None;
				if (live) {
					again = 1;
					continue;
				}
				if (composited && !dry) {
					XLowerWindow(dpy, win);
					XMapWindow(dpy, win);
				} else {
					XUnmapWindow(dpy, win);
				}
				again = 1;
			}
		}
		if (again)
			look();
		if (falling && now() >= next) {
			double t = now();

			double beat = 1.0 / (live ? livefps : fps);

			if (!dry)
				fall(fmin(t - last, 2 * beat));
			if (live)
				drawlive(t);
			last = t;
			next = MAX(next + beat, t + 0.5 * beat);
		}
	}
	if (under)
		unmark();
	endlive();
	XCloseDisplay(dpy);
	return 0;
}
