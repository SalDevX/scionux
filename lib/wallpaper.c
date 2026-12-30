/* libscionux: the wallpaper as sxn-display --wallpaper keeps it, a raw copy
 * at each display's size, and the colours a picture is made of. No X, and no
 * decoder: a program that must read the picture itself uses dv_image. */
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "scionux.h"

const char *
dv_walldir(void)
{
	static char dir[PATH_MAX];
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");

	if (cache && *cache)
		snprintf(dir, sizeof dir, "%s/scionux/wallpaper", cache);
	else
		snprintf(dir, sizeof dir, "%s/.cache/scionux/wallpaper", home ? home : "");
	return dir;
}

typedef struct { void *p; size_t len; } Map;

static void
unmap(void *data)
{
	Map *m = data;

	munmap(m->p, m->len);
	free(m);
}

cairo_surface_t *
dv_wallcopy(int w, int h, const char *picture)
{
	static const cairo_user_data_key_t key;
	char path[PATH_MAX + 300], line[PATH_MAX + 64], end[8];
	const char *dir = dv_walldir();
	cairo_surface_t *s;
	struct dirent *e;
	struct stat st;
	size_t len;
	Map *m;
	FILE *f;
	DIR *d;
	int fd, ew, eh;

	if (picture) { /* "source" is the picture, a tab, its time and size */
		snprintf(path, sizeof path, "%s/source", dir);
		if (!(f = fopen(path, "r")))
			return NULL;
		if (!fgets(line, sizeof line, f))
			line[0] = '\0';
		fclose(f);
		line[strcspn(line, "\t\n")] = '\0';
		if (strcmp(line, picture))
			return NULL;
	}
	if (w <= 0 || h <= 0) { /* any of them */
		if (!(d = opendir(dir)))
			return NULL;
		w = h = 0;
		while (!w && (e = readdir(d)))
			if (sscanf(e->d_name, "%dx%d.%5s", &ew, &eh, end) == 3 && !strcmp(end, "xrgb"))
				w = ew, h = eh;
		closedir(d);
		if (w <= 0 || h <= 0)
			return NULL;
	}
	snprintf(path, sizeof path, "%s/%dx%d.xrgb", dir, w, h);
	if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		return NULL;
	len = (size_t)w * h * 4;
	if (fstat(fd, &st) < 0 || (size_t)st.st_size != len || !(m = malloc(sizeof *m))) {
		close(fd);
		return NULL;
	}
	/* private: cairo wants it writable, and the file must stay as it is */
	m->len = len;
	m->p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m->p == MAP_FAILED) {
		free(m);
		return NULL;
	}
	s = cairo_image_surface_create_for_data(m->p, CAIRO_FORMAT_RGB24, w, h, w * 4);
	if (cairo_surface_set_user_data(s, &key, m, unmap) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(s);
		unmap(m);
		return NULL;
	}
	return s;
}

/* The picture's pixels are counted in boxes of OKLab; each colour taken is
 * the one that is much of the picture, or vivid, and unlike those before. */
#define LBOXES 10
#define CBOXES 20
#define CSPAN  0.4   /* a and b run from minus this to this */

int
dv_swatches(cairo_surface_t *s, double rgb[][3], int max)
{
	typedef struct { double lab[3]; int n; } Box;
	Box *boxes, *b, *best;
	double (*got)[3], c[3], lab[3], score, top, near, d;
	int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
	int stride = cairo_image_surface_get_stride(s), x, y, i, j, at[3], total = w * h, n = 0;
	const unsigned char *pix;
	uint32_t v;

	cairo_surface_flush(s);
	pix = cairo_image_surface_get_data(s);
	boxes = calloc(LBOXES * CBOXES * CBOXES, sizeof *boxes);
	got = calloc(max > 0 ? max : 1, sizeof *got);
	if (!pix || !boxes || !got || total <= 0) {
		free(boxes);
		free(got);
		return 0;
	}
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			memcpy(&v, pix + (size_t)y * stride + 4 * x, 4);
			for (i = 0; i < 3; i++)
				c[i] = (v >> (16 - 8 * i) & 0xff) / 255.0;
			dv_tolab(c, lab);
			at[0] = (int)(lab[0] * LBOXES);
			at[1] = (int)((lab[1] + CSPAN) / (2 * CSPAN) * CBOXES);
			at[2] = (int)((lab[2] + CSPAN) / (2 * CSPAN) * CBOXES);
			for (i = 0; i < 3; i++) {
				j = i ? CBOXES : LBOXES;
				at[i] = at[i] < 0 ? 0 : at[i] >= j ? j - 1 : at[i];
			}
			b = &boxes[(at[0] * CBOXES + at[1]) * CBOXES + at[2]];
			for (i = 0; i < 3; i++)
				b->lab[i] += lab[i];
			b->n++;
		}
	while (n < max) {
		best = NULL, top = 0;
		for (i = 0; i < LBOXES * CBOXES * CBOXES; i++) {
			b = &boxes[i];
			if (b->n < 1 + total / 1500) /* a speck */
				continue;
			for (j = 0; j < 3; j++)
				lab[j] = b->lab[j] / b->n;
			for (j = 0, near = 1; j < n; j++) {
				d = sqrt(pow(lab[0] - got[j][0], 2)
					+ 4 * (pow(lab[1] - got[j][1], 2) + pow(lab[2] - got[j][2], 2)));
				near = fmin(near, d);
			}
			if (near < 0.09)
				continue;
			score = pow((double)b->n / total, 0.4) * (0.15 + fmin(1, hypot(lab[1], lab[2]) / 0.14))
				* fmin(1, near / 0.3);
			if (score > top)
				top = score, best = b;
		}
		if (!best)
			break;
		for (j = 0; j < 3; j++)
			got[n][j] = best->lab[j] / best->n;
		dv_fromlab(got[n], rgb[n]);
		n++;
	}
	free(boxes);
	free(got);
	return n;
}
