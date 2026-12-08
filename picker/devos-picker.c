/* devos-picker: Omarchy's image picker (shell/plugins/image-picker) for the
 * dwm session: the carousel its theme and background menus open.
 *
 *   devos-picker [--labels] [--filter] [--selected image] < lines
 *
 * Each line is "<image>[\t<label>[\t...]]"; the line picked is printed as it
 * came, and nothing (exit 1) on Escape. The image picked sits large in the
 * middle with the rest as slanted, dimmed slices either side. Left and Right
 * (or Tab, or the wheel) move, Enter picks, and moving the pointer across the
 * carousel walks through it; a click picks, a click away cancels. --labels
 * names the one picked underneath (its label, else its file's name);
 * --filter lets typing narrow the list by name.
 *
 * Images are JPEG, PNG or WebP. Each is decoded once, at about the size it's
 * shown, and kept in ~/.cache/devos/picker/ so the next opening is quick.
 * Decoding runs on a thread of its own, nearest the one picked first, so keys
 * never wait on it. `devos-picker --cache < lines` makes the thumbnails
 * ahead of time, without opening (the session does it at login).
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <jpeglib.h>
#include <webp/decode.h>
#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"

typedef struct {
	char *line, *path, *label, *flabel;
	cairo_surface_t *thumb;      /* covers expandedw x expandedh */
	int tried;
} Item;

static Display *dpy;
static int screen;
static Window root, win;
static Visual *visual;
static int depth;
static XIC xic;
static cairo_surface_t *surface;
static int sw, sh;

static double bg[3] = { 0x1a / 255.0, 0x1b / 255.0, 0x26 / 255.0 };
static double fg[3] = { 0xe0 / 255.0, 0xe0 / 255.0, 0xe0 / 255.0 };
static double accent[3] = { 0x33 / 255.0, 0xcc / 255.0, 0xff / 255.0 };

static Item *items;
static int nitems;
static int *matches, nmatches, pos;     /* pos: the one picked, among matches */
static int labels, filterable;
static char text[256];
static size_t textlen;
static char *cachedir;

static int gatex = -1, gatey = -1, scrubbing;

/* The decoding thread: it reads pos and matches, and sets thumb, under the
 * lock; it wakes the event loop through the pipe when one is ready. */
static GMutex lock;
static GCond wake;
static int ready[2];
static double anchorx, leftpitch, rightpitch;
static int anchorpos;

/* ------------------------------------------------------------------ helpers */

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
	}
	fclose(f);
}

/* ImagePickerModel.labelForPath: the file's name, dashes and underscores as
 * spaces, each word capitalised. */
static char *
labelforpath(const char *path)
{
	const char *base = strrchr(path, '/');
	char *s = g_strdup(base ? base + 1 : path), *dot, *p;
	int start = 1;

	if ((dot = strrchr(s, '.')) && dot != s)
		*dot = '\0';
	for (p = s; *p; p++) {
		if (*p == '-' || *p == '_')
			*p = ' ';
		if (start && isalpha((unsigned char)*p))
			*p = toupper((unsigned char)*p);
		start = !isalnum((unsigned char)*p) && *p != '\'';
	}
	return s;
}

static void
readitems(void)
{
	char *line = NULL, *tab, *end;
	size_t cap = 0;
	ssize_t n;
	Item *it;

	while ((n = getline(&line, &cap, stdin)) >= 0) {
		if (n > 0 && line[n - 1] == '\n')
			line[--n] = '\0';
		if (!n)
			continue;
		items = realloc(items, (nitems + 1) * sizeof *items);
		it = &items[nitems++];
		memset(it, 0, sizeof *it);
		it->line = g_strdup(line);
		if ((tab = strchr(line, '\t'))) {
			it->path = g_strndup(line, tab - line);
			end = strchr(tab + 1, '\t');
			it->label = end ? g_strndup(tab + 1, end - tab - 1) : g_strdup(tab + 1);
		} else {
			it->path = g_strdup(line);
		}
		if (!it->label || !*it->label) {
			g_free(it->label);
			it->label = labelforpath(it->path);
		}
		it->flabel = g_utf8_casefold(it->label, -1);
	}
	free(line);
	matches = calloc(nitems ? nitems : 1, sizeof *matches);
}

/* ------------------------------------------------------------------- images */

struct jerr { struct jpeg_error_mgr pub; jmp_buf jump; };

static void
jexit(j_common_ptr c)
{
	longjmp(((struct jerr *)c->err)->jump, 1);
}

/* A JPEG, decoded by libjpeg at the smallest of its built-in scales that
 * still covers the picker's large image: an eighth of a big photo is quick. */
static cairo_surface_t *
loadjpeg(const char *path)
{
	struct jpeg_decompress_struct c;
	struct jerr e;
	FILE *f = fopen(path, "rb");
	cairo_surface_t *s = NULL;
	unsigned char *row;
	int d;

	if (!f)
		return NULL;
	c.err = jpeg_std_error(&e.pub);
	e.pub.error_exit = jexit;
	if (setjmp(e.jump)) {
		jpeg_destroy_decompress(&c);
		fclose(f);
		if (s)
			cairo_surface_destroy(s);
		return NULL;
	}
	jpeg_create_decompress(&c);
	jpeg_stdio_src(&c, f);
	jpeg_read_header(&c, TRUE);
	for (d = 8; d > 1; d /= 2)
		if ((int)c.image_width / d >= expandedw && (int)c.image_height / d >= expandedh)
			break;
	c.scale_num = 1;
	c.scale_denom = d;
	c.out_color_space = JCS_EXT_BGRX;
	jpeg_start_decompress(&c);
	s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, c.output_width, c.output_height);
	while (c.output_scanline < c.output_height) {
		row = cairo_image_surface_get_data(s) + c.output_scanline * cairo_image_surface_get_stride(s);
		jpeg_read_scanlines(&c, &row, 1);
	}
	cairo_surface_mark_dirty(s);
	jpeg_finish_decompress(&c);
	jpeg_destroy_decompress(&c);
	fclose(f);
	return s;
}

static cairo_surface_t *
loadwebp(const char *path)
{
	gchar *data;
	gsize len;
	int w, h, x, y, stride;
	uint8_t *px;
	unsigned char *out, *p;
	cairo_surface_t *s;

	if (!g_file_get_contents(path, &data, &len, NULL))
		return NULL;
	px = WebPDecodeBGRA((uint8_t *)data, len, &w, &h);
	g_free(data);
	if (!px)
		return NULL;
	s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	out = cairo_image_surface_get_data(s);
	stride = cairo_image_surface_get_stride(s);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			p = px + (y * w + x) * 4;
			unsigned char *q = out + y * stride + x * 4;

			q[0] = p[0] * p[3] / 255;
			q[1] = p[1] * p[3] / 255;
			q[2] = p[2] * p[3] / 255;
			q[3] = p[3];
		}
	cairo_surface_mark_dirty(s);
	WebPFree(px);
	return s;
}

static int
hasext(const char *path, const char *ext)
{
	const char *dot = strrchr(path, '.');

	return dot && !strcasecmp(dot + 1, ext);
}

/* The thumbnail's name in the cache: the image's path, size and time. */
static char *
cachefile(const char *path, struct stat *st)
{
	char *key = g_strdup_printf("%s\t%lld:%lld", path, (long long)st->st_size, (long long)st->st_mtime);
	char *sum = g_compute_checksum_for_string(G_CHECKSUM_MD5, key, -1);
	char *name = g_strdup_printf("%s/%s.png", cachedir, sum);

	g_free(key);
	g_free(sum);
	return name;
}

/* An image at the size that covers the large one (ImagePicker.qml's
 * sourceSize with PreserveAspectCrop), from the cache or made and kept. */
static cairo_surface_t *
thumbnail(const char *path)
{
	struct stat st;
	char *cached;
	cairo_surface_t *src = NULL, *s;
	cairo_t *cr;
	double k;
	int w, h;

	if (!*path || stat(path, &st))
		return NULL;
	cached = cachefile(path, &st);
	s = cairo_image_surface_create_from_png(cached);
	if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) {
		g_free(cached);
		return s;
	}
	cairo_surface_destroy(s);

	if (hasext(path, "jpg") || hasext(path, "jpeg"))
		src = loadjpeg(path);
	else if (hasext(path, "webp"))
		src = loadwebp(path);
	else if (hasext(path, "png")) {
		src = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(src) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(src);
			src = NULL;
		}
	}
	if (!src) {
		g_free(cached);
		return NULL;
	}
	w = cairo_image_surface_get_width(src);
	h = cairo_image_surface_get_height(src);
	k = MAX((double)expandedw / w, (double)expandedh / h);
	s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, MAX(1, (int)ceil(w * k)), MAX(1, (int)ceil(h * k)));
	cr = cairo_create(s);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, src, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(src);
	g_mkdir_with_parents(cachedir, 0755);
	cairo_surface_write_to_png(s, cached);
	g_free(cached);
	return s;
}

/* ----------------------------------------------------------------- matching */

static void
filter(void)
{
	char *q = g_utf8_casefold(text, -1);
	int i, was, keep = -1;

	g_mutex_lock(&lock);
	was = nmatches ? matches[pos] : -1;
	nmatches = 0;
	for (i = 0; i < nitems; i++)
		if (!*q || strstr(items[i].flabel, q)) {
			if (i == was)
				keep = nmatches;
			matches[nmatches++] = i;
		}
	/* The one picked stays picked while it matches; else the first does. */
	pos = keep >= 0 ? keep : 0;
	g_mutex_unlock(&lock);
	g_cond_signal(&wake);
	g_free(q);
}

/* As many slices as fit either side (ImagePicker.qml's previewRadius). */
static int
radius(void)
{
	int r = (int)ceil((sw - expandedw) / (2.0 * (slicew + slicegap))) + 1;

	return MAX(1, MIN(maxradius, r));
}

/* ------------------------------------------------------------------ drawing */

static double carx, cary, cardh;

static void
place(void)
{
	int chrome = labels ? (filterable ? 104 : 74) : (filterable ? 60 : 30);

	cardh = expandedh + top + chrome;
	carx = (sw - expandedw) / 2.0;
	cary = (sh - cardh) / 2.0 + top;
}

/* Where the item r away from the one picked goes. */
static void
geometry(int r, double *x, double *y, double *w, double *h)
{
	double step = slicew + slicegap;

	if (r == 0) {
		*x = carx, *y = cary, *w = expandedw, *h = expandedh;
		return;
	}
	*w = slicew;
	*h = sliceh;
	*y = cary + (expandedh - sliceh) / 2.0;
	*x = r < 0 ? carx + r * step : carx + expandedw + slicegap + (r - 1) * step;
}

static void
lean(cairo_t *cr, double x, double y, double w, double h)
{
	cairo_new_path(cr);
	cairo_move_to(cr, x + skew, y);
	cairo_line_to(cr, x + w, y);
	cairo_line_to(cr, x + w - skew, y + h);
	cairo_line_to(cr, x, y + h);
	cairo_close_path(cr);
}

static void
drawitem(cairo_t *cr, int r)
{
	Item *it = &items[matches[pos + r]];
	double x, y, w, h, k, iw, ih;

	geometry(r, &x, &y, &w, &h);
	cairo_save(cr);
	lean(cr, x, y, w, h);
	cairo_clip(cr);
	cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
	cairo_paint(cr);
	if (it->thumb) {
		iw = cairo_image_surface_get_width(it->thumb);
		ih = cairo_image_surface_get_height(it->thumb);
		k = MAX(w / iw, h / ih);
		cairo_translate(cr, x + (w - iw * k) / 2, y + (h - ih * k) / 2);
		cairo_scale(cr, k, k);
		cairo_set_source_surface(cr, it->thumb, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint(cr);
	}
	cairo_restore(cr);
	if (r) {
		cairo_save(cr);
		lean(cr, x, y, w, h);
		cairo_set_source_rgba(cr, bg[0], bg[1], bg[2], dimalpha);
		cairo_fill(cr);
		cairo_restore(cr);
	}
	lean(cr, x, y, w, h);
	if (r) {
		cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], unselectedalpha);
		cairo_set_line_width(cr, 1);
	} else {
		cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
		cairo_set_line_width(cr, 3);
	}
	cairo_stroke(cr);
}

/* Text with a soft outline in the background colour, as Text.Outline. */
static double
drawlabel(cairo_t *cr, const char *s, int px, PangoWeight weight, double y, double alpha)
{
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_new();
	int tw, th;

	pango_font_description_set_family(fd, font);
	pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
	pango_font_description_set_weight(fd, weight);
	pango_layout_set_font_description(l, fd);
	pango_font_description_free(fd);
	pango_layout_set_text(l, s, -1);
	pango_layout_set_width(l, expandedw * PANGO_SCALE);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
	pango_layout_get_pixel_size(l, &tw, &th);
	cairo_move_to(cr, carx, y);
	pango_cairo_layout_path(cr, l);
	cairo_set_source_rgba(cr, bg[0], bg[1], bg[2], outlinealpha);
	cairo_set_line_width(cr, 2);
	cairo_stroke_preserve(cr);
	cairo_set_source_rgba(cr, fg[0], fg[1], fg[2], alpha);
	cairo_fill(cr);
	g_object_unref(l);
	return th;
}

static void
draw(void)
{
	cairo_t *cr = cairo_create(surface);
	int r, n = radius(), d;
	double y;

	g_mutex_lock(&lock);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* The farthest first, so nearer slices lie over them. */
	if (nmatches) {
		for (d = n; d >= 1; d--)
			for (r = -d; r <= d; r += 2 * d)
				if (pos + r >= 0 && pos + r < nmatches)
					drawitem(cr, r);
		drawitem(cr, 0);
	}
	y = cary + expandedh + labelgap;
	if (labels)
		y += drawlabel(cr, nmatches ? items[matches[pos]].label : "No matches", labelsize,
		               PANGO_WEIGHT_SEMIBOLD, y, 1) + filtergap;
	if (filterable && textlen)
		drawlabel(cr, text, filtersize, PANGO_WEIGHT_NORMAL, y, filteralpha);

	cairo_pop_group_to_source(cr);
	g_mutex_unlock(&lock);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	XFlush(dpy);
}

/* The next image to decode: the one picked, then outward from it; NULL when
 * every one on screen has been. Called with the lock held. */
static Item *
nextitem(void)
{
	int d, r, n = radius();
	Item *it;

	for (d = 0; d <= n; d++)
		for (r = -d; r <= d; r += d ? 2 * d : 1) {
			if (pos + r < 0 || pos + r >= nmatches)
				continue;
			it = &items[matches[pos + r]];
			if (!it->tried) {
				it->tried = 1;
				return it;
			}
		}
	return NULL;
}

static gpointer
decoder(gpointer data)
{
	Item *it;
	cairo_surface_t *s;

	for (;;) {
		g_mutex_lock(&lock);
		while (!(it = nextitem()))
			g_cond_wait(&wake, &lock);
		g_mutex_unlock(&lock);
		s = thumbnail(it->path);
		g_mutex_lock(&lock);
		it->thumb = s;
		g_mutex_unlock(&lock);
		(void)!write(ready[1], "", 1);
	}
	return NULL;
}

/* pos or the matches changed: the decoder may have more to do. */
static void
moved(void)
{
	g_cond_signal(&wake);
}

/* ------------------------------------------------------------------- events */

static void
quit(Item *picked)
{
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XDestroyWindow(dpy, win);
	XCloseDisplay(dpy);
	if (!picked)
		exit(1);
	puts(picked->line);
	fflush(stdout);
	exit(0);
}

static void
step(int by)
{
	if (!nmatches)
		return;
	g_mutex_lock(&lock);
	pos = (pos + by + nmatches) % nmatches;
	g_mutex_unlock(&lock);
	moved();
	scrubbing = 0;
	gatex = gatey = -1;
}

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

	switch (ks) {
	case XK_Escape:
		if (!textlen)
			quit(NULL);
		textlen = 0;
		text[0] = '\0';
		filter();
		break;
	case XK_Return:
	case XK_KP_Enter:
		if (nmatches)
			quit(&items[matches[pos]]);
		break;
	case XK_Left: case XK_KP_Left: case XK_ISO_Left_Tab: step(-1); break;
	case XK_Right: case XK_KP_Right: case XK_Tab: step(1); break;
	case XK_Home: step(-pos); break;
	case XK_End: step(nmatches - 1 - pos); break;
	case XK_BackSpace:
		if (!filterable || !textlen)
			break;
		while (textlen > 0)
			if (((unsigned char)text[--textlen] & 0xC0) != 0x80)
				break;
		text[textlen] = '\0';
		filter();
		break;
	default:
		if (filterable && n > 0 && !(e->state & ControlMask) && !iscntrl((unsigned char)buf[0]) &&
		    textlen + n < sizeof text - 1) {
			memcpy(text + textlen, buf, n);
			textlen += n;
			text[textlen] = '\0';
			filter();
		}
	}
	draw();
}

static int
inband(int y)
{
	return y >= cary && y < cary + expandedh;
}

/* ImagePickerModel's scrubbing: where the pointer first moves becomes the
 * one picked, and the rest spread out either side of it to the edges. */
static void
motion(int x, int y)
{
	int left, right, p;
	double c0, c1, lo, hi;

	if (!inband(y) || !nmatches) {
		scrubbing = 0;
		return;
	}
	if (gatex < 0) {
		gatex = x;
		gatey = y;
		return;
	}
	if (!scrubbing) {
		if (hypot(x - gatex, y - gatey) < pointergate)
			return;
		scrubbing = 1;
		anchorx = x;
		anchorpos = pos;
		left = pos;
		right = nmatches - 1 - pos;
		leftpitch = left ? MAX(scrubmin, MIN(scrubmax, MAX(0, x - scrubedge) / (double)left)) : scrubmax;
		rightpitch = right ? MAX(scrubmin, MIN(scrubmax, MAX(0, sw - scrubedge - x) / (double)right)) : scrubmax;
	}
#define CENTER(q) ((q) >= anchorpos ? anchorx + ((q) - anchorpos) * rightpitch : anchorx - (anchorpos - (q)) * leftpitch)
	c0 = CENTER(pos);
	lo = pos > 0 ? (CENTER(pos - 1) + c0) / 2 : -INFINITY;
	c1 = pos < nmatches - 1 ? CENTER(pos + 1) : INFINITY;
	hi = (c0 + c1) / 2;
	if (x >= lo - scrubslack && x <= hi + scrubslack)
		return;
	p = x >= anchorx ? anchorpos + (int)lround((x - anchorx) / rightpitch)
	                 : anchorpos - (int)lround((anchorx - x) / leftpitch);
	p = MAX(0, MIN(nmatches - 1, p));
#undef CENTER
	if (p != pos) {
		g_mutex_lock(&lock);
		pos = p;
		g_mutex_unlock(&lock);
		moved();
		draw();
	}
}

static void
press(XButtonEvent *e)
{
	switch (e->button) {
	case Button1:
		if (inband(e->y) && nmatches)
			quit(&items[matches[pos]]);
		else if (e->y < cary - top || e->y > cary - top + cardh)
			quit(NULL);
		break;
	case Button4: step(-1); draw(); break;
	case Button5: step(1); draw(); break;
	}
}

/* ---------------------------------------------------------------------- main */

static int
grab(void)
{
	int i, keyboard = 0, pointer = 0;

	for (i = 0; i < 100 && !(keyboard && pointer); i++) {
		if (!keyboard)
			keyboard = XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
		if (!pointer)
			pointer = XGrabPointer(dpy, win, False, ButtonPressMask | PointerMotionMask,
			                       GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess;
		if (!(keyboard && pointer))
			usleep(10000);
	}
	return keyboard;
}

int
main(int argc, char *argv[])
{
	XSetWindowAttributes wa = { 0 };
	XVisualInfo vi;
	XEvent ev;
	XIM xim;
	Colormap cmap;
	Atom type, dialog;
	const char *selected = NULL;
	struct pollfd pfd[2];
	char buf[64];
	int i, cacheonly = 0;

	setlocale(LC_CTYPE, "");
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--labels"))
			labels = 1;
		else if (!strcmp(argv[i], "--filter"))
			filterable = 1;
		else if (!strcmp(argv[i], "--selected") && i + 1 < argc)
			selected = argv[++i];
		else if (!strcmp(argv[i], "--cache"))
			cacheonly = 1;
		else {
			fputs("usage: devos-picker [--labels] [--filter] [--selected image] [--cache] < lines\n", stderr);
			return 2;
		}
	}
	readitems();
	if (!nitems)
		return 1;
	filter();
	for (i = 0; selected && i < nitems; i++)
		if (!strcmp(items[i].path, selected) || !strcmp(items[i].line, selected))
			pos = i;
	cachedir = g_build_filename(g_get_user_cache_dir(), "devos", "picker", NULL);
	if (cacheonly) {
		for (i = 0; i < nitems; i++)
			if ((items[i].thumb = thumbnail(items[i].path)))
				cairo_surface_destroy(items[i].thumb);
		return 0;
	}

	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-picker: can't open the display\n", stderr);
		return 1;
	}
	XSetLocaleModifiers("");
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	loadcolors();
	place();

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
	wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask;
	win = XCreateWindow(dpy, root, 0, 0, sw, sh, 0, depth, InputOutput, visual,
	                    CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap | CWEventMask, &wa);
	XStoreName(dpy, win, "devos-picker");
	XSetClassHint(dpy, win, &(XClassHint){ "devos-picker", "devos-picker" });
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	XChangeProperty(dpy, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&dialog, 1);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_hand2));
	if ((xim = XOpenIM(dpy, NULL, NULL, NULL)))
		xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
		                XNClientWindow, win, XNFocusWindow, win, NULL);
	if (xic)
		XSetICFocus(xic);
	surface = cairo_xlib_surface_create(dpy, win, visual, sw, sh);
	XMapRaised(dpy, win);
	if (!grab()) {
		fputs("devos-picker: couldn't take the keyboard\n", stderr);
		return 1;
	}
	draw();

	if (pipe(ready) < 0)
		return 1;
	g_thread_new("decoder", decoder, NULL);
	pfd[0] = (struct pollfd){ ConnectionNumber(dpy), POLLIN, 0 };
	pfd[1] = (struct pollfd){ ready[0], POLLIN, 0 };
	for (;;) {
		while (XPending(dpy)) {
			XNextEvent(dpy, &ev);
			if (XFilterEvent(&ev, None))
				continue;
			switch (ev.type) {
			case Expose:
				if (!ev.xexpose.count)
					draw();
				break;
			case KeyPress:
				keypress(&ev.xkey);
				break;
			case ButtonPress:
				press(&ev.xbutton);
				break;
			case MotionNotify:
				motion(ev.xmotion.x, ev.xmotion.y);
				break;
			}
		}
		if (poll(pfd, 2, -1) > 0 && pfd[1].revents & POLLIN) {
			if (read(ready[0], buf, sizeof buf) > 0)
				draw();
		}
	}
}
