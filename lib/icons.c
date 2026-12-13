/* libscionux: icons by name from the icon theme, as the freedesktop spec
 * looks them up. No X here. */
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <librsvg/rsvg.h>

#include "scionux.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define MAXDIRS   16

typedef struct { char *path; int size, min, max, type; } IconDir; /* type: 0 fixed, 1 scalable, 2 threshold */
typedef struct { char *name; char *bases[MAXDIRS]; int nbases; IconDir *dirs; int ndirs; } Theme;

static Theme themes[8];
static int nthemes;
static char owndir[PATH_MAX]; /* a program's own drawings, ahead of the theme */

static char *
xstrdup(const char *s)
{
	char *p = strdup(s);

	if (!p) {
		perror("libscionux: strdup");
		exit(1);
	}
	return p;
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

static int
distance(IconDir *d, int want)
{
	if (d->type) /* scalable or threshold: anything in its range is as good */
		return want < d->min ? d->min - want : want > d->max ? want - d->max : 0;
	return abs(d->size - want);
}

/* Reads a theme's index.theme: its folders, and the themes it inherits from,
 * which are added after it. */
static void
addtheme(const char *name, char **bases, int nbases)
{
	char path[PATH_MAX], line[8192], section[512] = "", inherits[1024] = "", *eq, *k, *v, *tok, *save;
	char **dirnames = NULL;
	int ndirnames = 0, i, j, threshold = 2;
	struct stat st;
	Theme *t;
	FILE *f = NULL;

	for (i = 0; i < nthemes; i++)
		if (!strcmp(themes[i].name, name))
			return;
	if (nthemes == (int)LENGTH(themes))
		return;
	t = &themes[nthemes];
	memset(t, 0, sizeof *t);
	for (i = 0; i < nbases; i++) {
		snprintf(path, sizeof path, "%s/%s", bases[i], name);
		if (stat(path, &st) || !S_ISDIR(st.st_mode))
			continue;
		t->bases[t->nbases++] = xstrdup(path);
		if (!f) {
			snprintf(path, sizeof path, "%s/%s/index.theme", bases[i], name);
			f = fopen(path, "r");
		}
	}
	if (!t->nbases)
		return;
	t->name = xstrdup(name);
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
				t->dirs = realloc(t->dirs, (t->ndirs + 1) * sizeof *t->dirs);
				memset(&t->dirs[t->ndirs], 0, sizeof *t->dirs);
				t->dirs[t->ndirs].path = xstrdup(section);
				t->dirs[t->ndirs].min = t->dirs[t->ndirs].max = -1;
				t->ndirs++;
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
		if (!t->ndirs || strcmp(t->dirs[t->ndirs - 1].path, section))
			continue;
		IconDir *d = &t->dirs[t->ndirs - 1];
		if (!strcmp(k, "Size"))
			d->size = atoi(v);
		else if (!strcmp(k, "MinSize"))
			d->min = atoi(v);
		else if (!strcmp(k, "MaxSize"))
			d->max = atoi(v);
		else if (!strcmp(k, "Threshold"))
			threshold = atoi(v);
		else if (!strcmp(k, "Scale") && atoi(v) > 1)
			d->size = -1000; /* for scaled screens; never the closest */
		else if (!strcmp(k, "Type"))
			d->type = !strcmp(v, "Scalable") ? 1 : !strcmp(v, "Threshold") ? 2 : 0;
		if (d->type == 2) {
			d->min = d->size - threshold;
			d->max = d->size + threshold;
		}
	}
	fclose(f);
	for (i = 0; i < t->ndirs; i++) {
		if (t->dirs[i].min < 0)
			t->dirs[i].min = t->dirs[i].size;
		if (t->dirs[i].max < 0)
			t->dirs[i].max = t->dirs[i].size;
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

void
dv_iconsetup(const char *ownicons)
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
	free(dirs);


	if (ownicons)
		snprintf(owndir, sizeof owndir, "%s", ownicons);
	icontheme(name, sizeof name);
	if (*name)
		addtheme(name, bases, n);
	addtheme("hicolor", bases, n);
}

/* A picture drawn into a px square: fitted inside it, or, for a photo,
 * filling it and cropped (PreserveAspectFit and PreserveAspectCrop). */
static cairo_surface_t *
squareat(cairo_surface_t *src, int w, int h, int px, int crop)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	cairo_t *cr = cairo_create(s);
	double scale = crop ? (double)px / (w < h ? w : h) : (double)px / (w > h ? w : h);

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
fileat(const char *path, int px, int crop)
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
			s = squareat(png, cairo_image_surface_get_width(png), cairo_image_surface_get_height(png), px, crop);
		cairo_surface_destroy(png);
	}
	return s;
}

/* An icon by name, from the icon theme's set closest to the size want,
 * drawn px square. A picture smaller than px only scales up well as an SVG;
 * a small PNG gives way to the theme's larger icon. */
static cairo_surface_t *
iconat(const char *name, int want, int px)
{
	static const char *exts[] = { "svg", "png" };
	char path[2 * PATH_MAX], best[2 * PATH_MAX];
	int i, j, b, e, d, bestd, bestsize = 0;
	struct stat st;
	cairo_surface_t *large;

	if (!name || !*name)
		return NULL;
	if (name[0] == '/' || !strncmp(name, "file://", 7))
		return fileat(name, px, 0);
	if (strchr(name, '/'))
		return NULL;
	/* Our own drawing of an app the theme has no silhouette for, by its icon
	 * name: kept here, as the app's own install would undo a desktop file's. */
	if (*owndir) {
		snprintf(path, sizeof path, "%s/%s.svg", owndir, name);
		if (!stat(path, &st))
			return fileat(path, px, 0);
	}
	for (i = 0; i < nthemes; i++) {
		bestd = INT_MAX;
		for (j = 0; j < themes[i].ndirs; j++) {
			d = distance(&themes[i].dirs[j], want);
			if (d >= bestd)
				continue;
			for (b = 0; b < themes[i].nbases; b++)
				for (e = 0; e < (int)LENGTH(exts); e++) {
					snprintf(path, sizeof path, "%s/%s/%s.%s", themes[i].bases[b],
						themes[i].dirs[j].path, name, exts[e]);
					if (d < bestd && !stat(path, &st)) {
						bestd = d;
						bestsize = themes[i].dirs[j].type == 1 ? px : themes[i].dirs[j].size;
						snprintf(best, sizeof best, "%s", path);
					}
				}
		}
		if (bestd == INT_MAX)
			continue;
		if (want < px && bestsize < px && endswith(best, ".png") && (large = iconat(name, px, px)))
			return large;
		return fileat(best, px, 0);
	}
	for (e = 0; e < (int)LENGTH(exts); e++) {
		snprintf(path, sizeof path, "/usr/share/pixmaps/%s.%s", name, exts[e]);
		if (!stat(path, &st))
			return fileat(path, px, 0);
	}
	return NULL;
}

/* The public three draw at the icon scale: px times it in pixels, with
 * the device scale that draws that at px (the scale itself when it's whole),
 * so a program draws one as before and a 2x output gets it sharp. */
#define iconk dv_iconk

static int
scaled(int px)
{
	return iconk > 1 ? (int)lround(px * iconk) : px;
}

static cairo_surface_t *
atscale(cairo_surface_t *s, int px)
{
	if (s && iconk > 1 && px > 0)
		cairo_surface_set_device_scale(s, (double)scaled(px) / px, (double)scaled(px) / px);
	return s;
}

cairo_surface_t *
dv_square(cairo_surface_t *src, int w, int h, int px, int crop)
{
	return atscale(squareat(src, w, h, scaled(px), crop), px);
}

cairo_surface_t *
dv_iconfile(const char *path, int px, int crop)
{
	return atscale(fileat(path, scaled(px), crop), px);
}

cairo_surface_t *
dv_icon(const char *name, int want, int px)
{
	/* picked for want as at 1x: a theme's sets differ (Gruvbox's 24 is
	 * silhouettes, its 48 colour), and the same icon is wanted sharper,
	 * not another one */
	return atscale(iconat(name, want, scaled(px)), px);
}

/* Whether an icon is all one colour, like Gruvbox's silhouettes, so it can
 * be drawn in the theme's own. */
int
dv_iconmono(cairo_surface_t *s)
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
				continue; /* edges blend into the background */
			n++;
			for (c = 0; c < 3; c++) {
				ch = (v >> (16 - 8 * c) & 0xff) * 255 / a;
				lo[c] = (int)ch < lo[c] ? (int)ch : lo[c];
				hi[c] = (int)ch > hi[c] ? (int)ch : hi[c];
			}
		}
	return n > 0 && hi[0] - lo[0] <= 40 && hi[1] - lo[1] <= 40 && hi[2] - lo[2] <= 40;
}
