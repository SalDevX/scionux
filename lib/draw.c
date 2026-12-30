/* libscionux: time and drawing. No X here. */
#include <math.h>
#include <stdlib.h>

#include "scionux.h"

double
dv_since(const struct timespec *t)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - t->tv_sec) * 1e3 + (now.tv_nsec - t->tv_nsec) / 1e6;
}

void
dv_later(struct timespec *t, int ms)
{
	clock_gettime(CLOCK_MONOTONIC, t);
	t->tv_sec += ms / 1000;
	t->tv_nsec += (long)(ms % 1000) * 1000000;
	if (t->tv_nsec >= 1000000000) {
		t->tv_sec++;
		t->tv_nsec -= 1000000000;
	}
}

double
dv_outcubic(double p)
{
	return 1 - pow(1 - p, 3);
}

static double
bezier(double a, double b, double s)
{
	return 3 * a * (1 - s) * (1 - s) * s + 3 * b * (1 - s) * s * s + s * s * s;
}

double
dv_easeout(double x)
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

int
dv_textsize(void)
{
	const char *s = getenv("SXN_TEXTSIZE");
	int t = s ? atoi(s) : 0;

	return t >= 9 && t <= 20 ? t : 12;
}

int
dv_px(int px)
{
	return (px * dv_textsize() + 6) / 12;
}

void
dv_rgba(cairo_t *cr, const double c[3], double a)
{
	cairo_set_source_rgba(cr, c[0], c[1], c[2], a);
}

void
dv_roundrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	r = fmin(r, fmin(w, h) / 2);
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

PangoLayout *
dv_text(cairo_t *cr, const char *font, const char *text, int px, int weight)
{
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font);
	cairo_font_options_t *fo = cairo_font_options_create();

	/* With metric hinting off (as Qt measures), glyphs keep their fractional
	 * places too, which pango otherwise rounds to whole pixels. */
	cairo_get_font_options(cr, fo);
	if (cairo_font_options_get_hint_metrics(fo) == CAIRO_HINT_METRICS_OFF) {
		pango_context_set_round_glyph_positions(pango_layout_get_context(l), FALSE);
		pango_layout_context_changed(l);
	}
	cairo_font_options_destroy(fo);
	pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
	if (weight != PANGO_WEIGHT_NORMAL)
		pango_font_description_set_weight(fd, weight);
	pango_layout_set_font_description(l, fd);
	pango_font_description_free(fd);
	pango_layout_set_text(l, text, -1);
	return l;
}

/* Here rather than in icons.c, which only programs with librsvg link:
 * dv_wopen sets it in every program. */
double dv_iconk = 1;

void
dv_iconscale(double k)
{
	dv_iconk = k > 1 ? k : 1;
}

int
dv_pixels(double units, double k)
{
	/* the slack keeps 2 * 1.5 at 3, not 4 */
	return (int)ceil(units * k - 1e-6);
}

void
dv_snap(cairo_t *cr, double *x, double *y)
{
	cairo_surface_t *t = cairo_get_group_target(cr);
	double dx = x ? *x : 0, dy = y ? *y : 0, sx, sy, ox, oy;

	/* cairo's "device" here is the matrix alone: the surface's device
	 * scale and offset (a group's) come after it, so they're done here */
	cairo_surface_get_device_scale(t, &sx, &sy);
	cairo_surface_get_device_offset(t, &ox, &oy);
	cairo_user_to_device(cr, &dx, &dy);
	dx = (round(dx * sx + ox) - ox) / sx;
	dy = (round(dy * sy + oy) - oy) / sy;
	cairo_device_to_user(cr, &dx, &dy);
	if (x)
		*x = dx;
	if (y)
		*y = dy;
}

cairo_surface_t *
dv_scaledimage(cairo_format_t format, int w, int h, double k)
{
	cairo_surface_t *s;

	if (k < 1)
		k = 1;
	s = cairo_image_surface_create(format, dv_pixels(w, k), dv_pixels(h, k));
	if (k > 1)
		cairo_surface_set_device_scale(s, k, k);
	return s;
}

void
dv_boxblur(unsigned char *data, int w, int h, int stride, int r)
{
	unsigned char *tmp = malloc((size_t)stride * h);
	int *sums = malloc((size_t)w * 4 * sizeof *sums);
	int x, y, i, c, n = 2 * r + 1, sum[4];
	/* a sum over n, without dividing: exact while 255 n squared is under
	 * 2 to the 20th */
	const int by = n < 64 ? (1 << 20) / n + 1 : 0;

	if (!tmp || !sums) {
		free(tmp);
		free(sums);
		return;
	}
	/* a running sum: each step adds the pixel it reaches and drops the one it
	 * leaves, the edge's standing for those past it */
	for (y = 0; y < h; y++) {
		const unsigned char *from = data + (size_t)y * stride, *in, *out;
		unsigned char *to = tmp + (size_t)y * stride;

		sum[0] = sum[1] = sum[2] = sum[3] = 0;
		for (i = -r; i <= r; i++)
			for (c = 0; c < 4; c++)
				sum[c] += from[(i < 0 ? 0 : i >= w ? w - 1 : i) * 4 + c];
		for (x = 0; x < w; x++) {
			in = from + (x + r + 1 >= w ? w - 1 : x + r + 1) * 4;
			out = from + (x - r < 0 ? 0 : x - r) * 4;
			for (c = 0; c < 4; c++) {
				to[x * 4 + c] = by ? sum[c] * by >> 20 : sum[c] / n;
				sum[c] += in[c] - out[c];
			}
		}
	}
	for (x = 0; x < 4 * w; x++)
		for (sums[x] = 0, i = -r; i <= r; i++)
			sums[x] += tmp[(size_t)(i < 0 ? 0 : i >= h ? h - 1 : i) * stride + x];
	for (y = 0; y < h; y++) {
		const unsigned char *in = tmp + (size_t)(y + r + 1 >= h ? h - 1 : y + r + 1) * stride;
		const unsigned char *out = tmp + (size_t)(y - r < 0 ? 0 : y - r) * stride;
		unsigned char *to = data + (size_t)y * stride;

		for (x = 0; x < 4 * w; x++) {
			to[x] = by ? sums[x] * by >> 20 : sums[x] / n;
			sums[x] += in[x] - out[x];
		}
	}
	free(tmp);
	free(sums);
}

double
dv_blurwidth(int amount)
{
	static const double widths[DV_MAXBLUR] = { 1.8, 3.1, 6.1, 8.9, 12.4, 15.1, 19.3, 25.3, 32.2, 39.2, 47.2, 59.2,
		70.2, 85.7, 96.7, 106.7, 123.2, 147.2, 171.2, 196.5 };

	return widths[amount < 1 ? 0 : amount > DV_MAXBLUR ? DV_MAXBLUR - 1 : amount - 1];
}
