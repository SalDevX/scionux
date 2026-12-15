/* sxn-intro's stage: its colours, its time, its light, its text and keys. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#include "stage.h"

/* The brand's colours (tools/logo), not the theme's: this is the logo. */
const double ground[3] = { 0.027, 0.027, 0.032 };
const double tile[3]   = { 0.058, 0.060, 0.070 };
const double light[3]  = { 0.957, 0.949, 0.933 };
const double blue[3]   = { 0.090, 0.576, 0.820 };
const double pale[3]   = { 0.560, 0.830, 0.980 };   /* the blue, lit */

const char *sans = "Geist Light, Noto Sans Light, Sans Light";
const char *mono = "JetBrainsMono Nerd Font";

int W, H;
double S;
int apple;
static cairo_surface_t *glow;      /* a round light, dithered: a gradient this dark shows its steps */

/* ------------------------------------------------------------------ time */

double
clamp(double v)
{
	return v < 0 ? 0 : v > 1 ? 1 : v;
}

double
part(double t, double from, double len)
{
	return clamp((t - from) / len);
}

double
inout(double p)
{
	return p < 0.5 ? 4 * p * p * p : 1 - pow(-2 * p + 2, 3) / 2;
}

/* a press that settles: past 1 a little, and back */
double
settle(double p)
{
	const double c = 1.4;

	return p <= 0 ? 0 : p >= 1 ? 1 : 1 + (c + 1) * pow(p - 1, 3) + c * pow(p - 1, 2);
}

double
lerp(double a, double b, double p)
{
	return a + (b - a) * p;
}

/* a fixed "random" number, 0 to 1 */
double
noise(unsigned n)
{
	n = (n ^ 61) ^ (n >> 16);
	n *= 9;
	n ^= n >> 4;
	n *= 0x27d4eb2d;
	n ^= n >> 15;
	return (n & 0xffff) / 65535.0;
}

void
makeglow(void)
{
	const int size = 512;
	unsigned char *data;
	int x, y, i, stride;

	glow = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
	data = cairo_image_surface_get_data(glow);
	stride = cairo_image_surface_get_stride(glow);
	for (y = 0; y < size; y++)
		for (x = 0; x < size; x++) {
			double r = hypot(x - size / 2 + 0.5, y - size / 2 + 0.5) / (size / 2), a = 0;
			uint32_t px = 0;

			if (r < 1)
				a = pow(1 - r, 2.4) + 0.35 * pow(1 - r, 9);
			a = MIN(a, 1);
			for (i = 0; i < 3 && a > 0; i++) {
				double v = a * lerp(blue[i], pale[i], a * a) * 255 + noise(y * size + x + i * 7919) - 0.5;

				px |= (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5) << (16 - 8 * i);
			}
			px |= (uint32_t)(a * 255 + 0.999) << 24;
			/* premultiplied: no colour above its alpha */
			for (i = 0; i < 3; i++)
				if (((px >> (8 * i)) & 255) > px >> 24)
					px = (px & ~(255u << (8 * i))) | (px >> 24) << (8 * i);
			((uint32_t *)(void *)(data + y * stride))[x] = px;
		}
	cairo_surface_mark_dirty(glow);
}

/* the light, radius r round x, y, added to what's there */
void
shine(cairo_t *cr, double x, double y, double r, double alpha)
{
	if (alpha < 0.004 || r <= 0)
		return;
	cairo_save(cr);
	cairo_translate(cr, x - r, y - r);
	cairo_scale(cr, r / 256, r / 256);
	cairo_rectangle(cr, 0, 0, 512, 512);
	cairo_clip(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
	cairo_set_source_surface(cr, glow, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
	cairo_paint_with_alpha(cr, MIN(alpha, 1));
	cairo_restore(cr);
}

/* Text at px units, centred on x when centred, its top at y; returns its width. */
double
text(cairo_t *cr, const char *font, const char *s, double px, int weight, double spacing,
     double x, double y, double maxw, int centred, const double c[3], double alpha)
{
	PangoLayout *l;
	PangoAttrList *attrs;
	int w, h;

	if (alpha <= 0 || !*s)
		return 0;
	/* laid out large and scaled, so it doesn't step as the stage scales */
	cairo_save(cr);
	cairo_translate(cr, x, y);
	cairo_scale(cr, px / 64, px / 64);
	l = dv_text(cr, font, s, 64, weight);
	if (spacing) {
		attrs = pango_attr_list_new();
		pango_attr_list_insert(attrs, pango_attr_letter_spacing_new(spacing * 64 * PANGO_SCALE));
		pango_layout_set_attributes(l, attrs);
		pango_attr_list_unref(attrs);
	}
	if (maxw > 0) {
		pango_layout_set_width(l, maxw * 64 / px * PANGO_SCALE);
		pango_layout_set_wrap(l, PANGO_WRAP_WORD);
		pango_layout_set_alignment(l, centred ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
	}
	pango_layout_get_pixel_size(l, &w, &h);
	if (centred)
		cairo_translate(cr, -(maxw > 0 ? maxw * 64 / px : w - spacing * 64) / 2, 0);
	dv_rgba(cr, c, alpha);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	cairo_restore(cr);
	return w * px / 64;
}

/* A key: its cap goes down while it's held, and stays lit once tried. */
double
keycap(cairo_t *cr, const char *s, double x, double y, double px, int down, double lit, double alpha, int draw)
{
	PangoLayout *l = dv_text(cr, mono, s, 64, PANGO_WEIGHT_MEDIUM);
	double w, h = px * 2.1;
	int tw, th;

	pango_layout_get_pixel_size(l, &tw, &th);
	w = MAX(h, tw * px / 64 + px * 1.3);
	if (draw) {
		double up = down ? 0 : px * 0.14, on = MAX(lit, down);

		cairo_save(cr);
		cairo_translate(cr, x, y);
		dv_roundrect(cr, 0, px * 0.14, w, h, px * 0.42);
		dv_rgba(cr, on > 0.5 ? blue : light, (on > 0.5 ? 0.45 : 0.10) * alpha);
		cairo_fill(cr);
		dv_roundrect(cr, 0, px * 0.14 - up, w, h, px * 0.42);
		cairo_set_source_rgba(cr, lerp(0.125, blue[0], 0.55 * on), lerp(0.130, blue[1], 0.55 * on), lerp(0.150, blue[2], 0.55 * on), alpha);
		cairo_fill_preserve(cr);
		dv_rgba(cr, on > 0 ? pale : light, lerp(0.16, 0.8, on) * alpha);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		cairo_translate(cr, (w - tw * px / 64) / 2, px * 0.14 - up + (h - th * px / 64) / 2);
		cairo_scale(cr, px / 64, px / 64);
		dv_rgba(cr, light, alpha);
		pango_cairo_show_layout(cr, l);
		cairo_restore(cr);
	}
	g_object_unref(l);
	return w;
}

