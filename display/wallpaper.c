/* sxn-display --wallpaper <picture>: the wallpaper at each display's own size,
 * made ahead, so dwl can show it in its first frame (wm/dwl/config.h's
 * "Wallpaper"): reading the picture itself takes half a second and more.
 *
 * The copies are in ~/.cache/scionux/wallpaper: <w>x<h>.xrgb for a display w
 * by h pixels as it's turned, the pixels as DRM's XRGB8888 (cairo's RGB24 on
 * a little-endian machine) and nothing else, the picture filling it as swaybg
 * -m fill does (scaled to cover it, centred); and "source", the picture they
 * were made from with its time and size, so a copy isn't made again. Copies
 * of another picture go. Each is written beside its name and moved onto it,
 * which is when dwl takes it up. */
#include <cairo.h>
#include <dirent.h>
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "scionux.h"
#include "disp.h"

/* the picture covering w by h, centred, written as w*h*4 bytes */
static int
writecopy(const char *dir, cairo_surface_t *img, int w, int h)
{
	int iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img), y, stride, ok;
	double k = fmax((double)w / iw, (double)h / ih);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cairo_t *cr = cairo_create(s);
	char *path = g_strdup_printf("%s/%dx%d.xrgb", dir, w, h);
	char *tmp = g_strdup_printf("%s/.%dx%d.%d", dir, w, h, (int)getpid());
	unsigned char *data;
	FILE *f;

	cairo_translate(cr, (w - iw * k) / 2, (h - ih * k) / 2);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, img, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(s);
	data = cairo_image_surface_get_data(s);
	stride = cairo_image_surface_get_stride(s);
	ok = (f = fopen(tmp, "wb")) != NULL;
	for (y = 0; ok && y < h; y++)
		ok = fwrite(data + (size_t)y * stride, 4, w, f) == (size_t)w;
	if (f && fclose(f))
		ok = 0;
	if (!ok || rename(tmp, path) < 0) {
		unlink(tmp);
		ok = 0;
	}
	cairo_surface_destroy(s);
	g_free(path);
	g_free(tmp);
	return ok;
}

/* copies of sizes not in sizes[n], made from another picture */
static void
dropothers(const char *dir, int sizes[][2], int n)
{
	struct dirent *e;
	DIR *d = opendir(dir);
	int i, w, h, keep;
	char end[8];

	while (d && (e = readdir(d))) {
		if (sscanf(e->d_name, "%dx%d.%5s", &w, &h, end) != 3 || strcmp(end, "xrgb"))
			continue;
		for (i = 0, keep = 0; i < n && !keep; i++)
			keep = sizes[i][0] == w && sizes[i][1] == h;
		if (!keep) {
			char *path = g_strdup_printf("%s/%s", dir, e->d_name);

			unlink(path);
			g_free(path);
		}
	}
	if (d)
		closedir(d);
}

int
wallpapers(const char *file)
{
	char *dir, *stamp, *now, *old = NULL, *path;
	int sizes[MAXDISP][2], i, j, n = 0, maxw = 0, maxh = 0, fresh, failed = 0;
	cairo_surface_t *img = NULL;
	struct stat st, cst;

	if (!file || stat(file, &st) < 0) {
		fprintf(stderr, "sxn-display: no picture %s\n", file ? file : "");
		return 1;
	}
	for (i = 0; i < ds.n; i++) {
		const Disp *d = &ds.d[i];
		int w = d->rotation % 2 ? d->h : d->w, h = d->rotation % 2 ? d->w : d->h;

		if (!d->enabled || w <= 0 || h <= 0)
			continue;
		for (j = 0; j < n && (sizes[j][0] != w || sizes[j][1] != h); j++)
			;
		if (j == n) {
			sizes[n][0] = w, sizes[n++][1] = h;
			maxw = w > maxw ? w : maxw, maxh = h > maxh ? h : maxh;
		}
	}
	if (!n)
		return 1;
	dir = g_build_filename(g_get_user_cache_dir(), "scionux", "wallpaper", NULL);
	g_mkdir_with_parents(dir, 0755);
	stamp = g_build_filename(dir, "source", NULL);
	now = g_strdup_printf("%s\t%lld\t%lld\n", file, (long long)st.st_mtime, (long long)st.st_size);
	g_file_get_contents(stamp, &old, NULL, NULL);
	fresh = old && !strcmp(old, now);
	for (i = 0; i < n; i++) {
		path = g_strdup_printf("%s/%dx%d.xrgb", dir, sizes[i][0], sizes[i][1]);
		if (!fresh || stat(path, &cst) < 0 || cst.st_size != (off_t)sizes[i][0] * sizes[i][1] * 4) {
			if (!img && !(img = dv_image(file, maxw, maxh))) {
				fprintf(stderr, "sxn-display: can't read %s\n", file);
				g_free(path);
				failed = 1;
				break;
			}
			failed |= !writecopy(dir, img, sizes[i][0], sizes[i][1]);
		}
		g_free(path);
	}
	if (!fresh && !failed) {
		dropothers(dir, sizes, n);
		g_file_set_contents(stamp, now, -1, NULL);
	}
	if (img)
		cairo_surface_destroy(img);
	g_free(old);
	g_free(now);
	g_free(stamp);
	g_free(dir);
	return failed;
}
