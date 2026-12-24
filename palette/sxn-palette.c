/* sxn-palette: a theme's colors.toml from a picture, on stdout.
 *
 *   sxn-palette <picture>
 *
 * The picture's pixels vote for its hues, in OKLab, where equal steps look
 * equal: the most colour gives the accent, the next hue well away from it the
 * second one, the dark (or in a light picture the light) parts the tint of
 * the background. Lightness is ours, not the picture's, so text always reads:
 * the ratios are checked on the colours as written. The terminal's red stays
 * a red and its green a green, only leaning toward the picture. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scionux.h"

#define BINS     72          /* 5 degrees of hue each */
#define SAMPLES  60000       /* pixels looked at, spread evenly */
#define APART    50.0        /* degrees between the accent and the second hue */
#define GREY     0.00004     /* fewer votes a pixel than this: no colour. A bright
                              * drawing on black has twenty times it */
#define LIGHTAT  0.72        /* a picture lighter than this gets a light theme */

typedef struct { double L, C, h; } Lch;     /* h in degrees */

/* The colour in sRGB, its chroma lowered until the screen has it, as it
 * will be written: in 8 bits. */
static void
torgb(Lch c, double rgb[3])
{
	for (;; c.C = c.C < 0.002 ? 0 : c.C - 0.002) {
		double lab[3] = { c.L, c.C * cos(c.h * M_PI / 180), c.C * sin(c.h * M_PI / 180) };

		if (!dv_fromlab(lab, rgb) && c.C > 0)
			continue;
		for (int i = 0; i < 3; i++)
			rgb[i] = round(rgb[i] * 255) / 255;
		return;
	}
}

static double
luminance(const double c[3])
{
	return 0.2126 * dv_tolinear(c[0]) + 0.7152 * dv_tolinear(c[1]) + 0.0722 * dv_tolinear(c[2]);
}

static double
contrast(const double a[3], const double b[3])
{
	double x = luminance(a) + 0.05, y = luminance(b) + 0.05;

	return x > y ? x / y : y / x;
}

/* The colour moved away from the ground until it reads at the ratio. */
static Lch
readable(Lch c, Lch ground, double ratio)
{
	double g[3], v[3], step = ground.L < 0.5 ? 0.005 : -0.005;

	torgb(ground, g);
	for (torgb(c, v); contrast(v, g) < ratio && c.L > 0.02 && c.L < 0.98; torgb(c, v))
		c.L += step;
	return c;
}

/* From one hue to another by the short way, -180 to 180. */
static double
turn(double from, double to)
{
	return remainder(to - from, 360);
}

static void
put(const char *name, Lch c)
{
	double v[3];

	torgb(c, v);
	printf("%s = \"#%02x%02x%02x\"\n", name, (int)lround(v[0] * 255),
		(int)lround(v[1] * 255), (int)lround(v[2] * 255));
}

/* The heaviest bin at least `apart` degrees from `away` (-1: anywhere). */
static int
peak(const double *bins, double away, double apart)
{
	int best = -1;

	for (int i = 0; i < BINS; i++) {
		if (away >= 0 && fabs(turn(away, i * 360.0 / BINS)) < apart)
			continue;
		if (best < 0 || bins[i] > bins[best])
			best = i;
	}
	return best;
}

static void
smooth(double *bins)
{
	static const double w[] = { 1, 3, 5, 6, 5, 3, 1 };
	double out[BINS];

	for (int i = 0; i < BINS; i++) {
		out[i] = 0;
		for (int k = -3; k <= 3; k++)
			out[i] += w[k + 3] * bins[(i + k + BINS) % BINS] / 24;
	}
	memcpy(bins, out, sizeof out);
}

int
main(int argc, char *argv[])
{
	cairo_surface_t *pic;
	unsigned char *data;
	int w, h, stride, step;
	double vivid[BINS] = { 0 }, chroma[BINS] = { 0 }, sumL = 0, total = 0;
	double weight = 0, ga = 0, gb = 0, gw = 0;

	if (argc != 2) {
		fprintf(stderr, "usage: sxn-palette <picture>\n");
		return 2;
	}
	if (!(pic = dv_image(argv[1], 480, 300))) {
		fprintf(stderr, "sxn-palette: can't read %s\n", argv[1]);
		return 1;
	}
	/* A 16-bit PNG comes with more than 8 bits a colour: drawn into one that
	 * has 8, at a size worth looking at. */
	if (cairo_image_surface_get_format(pic) != CAIRO_FORMAT_ARGB32
	    && cairo_image_surface_get_format(pic) != CAIRO_FORMAT_RGB24) {
		w = cairo_image_surface_get_width(pic);
		h = cairo_image_surface_get_height(pic);
		double k = fmin(1, 600.0 / fmax(1, fmax(w, h)));
		cairo_surface_t *eight = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
			fmax(1, w * k), fmax(1, h * k));
		cairo_t *cr = cairo_create(eight);

		cairo_scale(cr, k, k);
		cairo_set_source_surface(cr, pic, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_FAST);
		cairo_paint(cr);
		cairo_destroy(cr);
		cairo_surface_destroy(pic);
		pic = eight;
	}
	cairo_surface_flush(pic);
	w = cairo_image_surface_get_width(pic);
	h = cairo_image_surface_get_height(pic);
	stride = cairo_image_surface_get_stride(pic);
	data = cairo_image_surface_get_data(pic);
	if (!data || w < 1 || h < 1) {
		fprintf(stderr, "sxn-palette: can't use the pixels of %s\n", argv[1]);
		return 1;
	}
	step = fmax(1, sqrt((double)w * h / SAMPLES));

	for (int y = step / 2; y < h; y += step)
		for (int x = step / 2; x < w; x += step) {
			unsigned int p = ((unsigned int *)(void *)(data + (size_t)y * stride))[x];
			double rgb[3] = { (p >> 16 & 255) / 255.0, (p >> 8 & 255) / 255.0, (p & 255) / 255.0 };
			double lab[3], C, hue, v;
			int bin;

			dv_tolab(rgb, lab);
			C = hypot(lab[1], lab[2]);
			hue = atan2(lab[2], lab[1]) * 180 / M_PI;
			bin = (int)floor((hue + 360) / (360.0 / BINS) + 0.5) % BINS;
			/* Colour counts by how much of it is seen: near black and
			 * near white a hue is only a number. */
			v = C * C * fmin(1, fmax(0, (lab[0] - 0.12) / 0.3)) * fmin(1, fmax(0, (1 - lab[0]) / 0.1));
			vivid[bin] += v;
			chroma[bin] += v * C;
			sumL += lab[0];
			total++;
		}
	if (total < 1)
		return 1;
	sumL /= total;

	int light = sumL > LIGHTAT;

	/* The tint: the mean colour of the parts the background stands for. */
	for (int y = step / 2; y < h; y += step)
		for (int x = step / 2; x < w; x += step) {
			unsigned int p = ((unsigned int *)(void *)(data + (size_t)y * stride))[x];
			double rgb[3] = { (p >> 16 & 255) / 255.0, (p >> 8 & 255) / 255.0, (p & 255) / 255.0 };
			double lab[3];

			dv_tolab(rgb, lab);
			if (light ? lab[0] < sumL : lab[0] > sumL)
				continue;
			ga += lab[1];
			gb += lab[2];
			gw++;
		}
	cairo_surface_destroy(pic);

	for (int i = 0; i < BINS; i++)
		weight += vivid[i];
	double meanc[BINS];
	for (int i = 0; i < BINS; i++)
		meanc[i] = vivid[i] > 0 ? chroma[i] / vivid[i] : 0;
	smooth(vivid);

	int grey = weight / total < GREY;
	int first = peak(vivid, -1, 0);
	double hue = first * 360.0 / BINS;
	int next = peak(vivid, hue, APART);
	/* A second hue only where the picture really has one; else a neighbour
	 * of the first. */
	double hue2 = next >= 0 && vivid[next] > vivid[first] * 0.04 ? next * 360.0 / BINS : fmod(hue + 40, 360);
	double strong = grey ? 0 : fmin(0.17, fmax(fmin(0.09, meanc[first] * 2), meanc[first] * 1.05));
	double tinthue = gw ? atan2(gb, ga) * 180 / M_PI : hue;
	double tint = grey ? 0 : fmin(light ? 0.016 : 0.034, hypot(ga, gb) / fmax(1, gw) * 0.7);

	/* Black parts have no hue of their own: a breath of the accent's. */
	if (!grey && tint < 0.014)
		tint = 0.014, tinthue = hue;

	Lch bg = { light ? 0.965 : 0.195, tint, tinthue };
	/* The bar and the dock draw in the text's colour, so it carries the
	 * picture's hue too, short of looking coloured in a page of text. */
	Lch fg = readable((Lch){ light ? 0.31 : 0.88, fmin(0.052, strong * 0.36), hue }, bg, 7);
	Lch accent = readable((Lch){ light ? 0.53 : 0.77, strong, hue }, bg, 4.5);
	Lch second = readable((Lch){ light ? 0.53 : 0.79, strong * 0.95, hue2 }, bg, 4.5);
	double up = light ? -1 : 1;     /* away from the ground */
	Lch c;

	printf("# Made by sxn-theme from the wallpaper; the next one replaces it.\n");
	printf("mode = \"%s\"\n\n", light ? "light" : "dark");
	put("accent", accent);
	put("selection", (Lch){ light ? 0.87 : 0.34, grey ? 0 : light ? 0.04 : 0.07, hue });
	put("muted", readable((Lch){ light ? 0.64 : 0.50, tint * 1.3, tinthue }, bg, 2.6));
	printf("\n");
	put("background", bg);
	c = bg, c.L = light ? 0.94 : 0.165;
	put("dark_background", c);
	c.L = light ? 0.915 : 0.135;
	put("darker_background", c);
	c.L = light ? 0.90 : 0.27, c.C = tint * 1.3;
	put("lighter_background", c);
	printf("\n");
	put("foreground", fg);
	put("dark_foreground", readable((Lch){ light ? 0.55 : 0.62, fmin(0.06, strong * 0.4), hue }, bg, 4.5));
	c = fg, c.L -= up * 0.06;
	put("light_foreground", c);
	c.L = light ? 0.2 : 0.96, c.C *= 0.6;
	put("bright_foreground", c);
	printf("\n");

	/* The terminal's colours, each leaning toward the nearer of the
	 * picture's two hues, at most `lean` degrees so it keeps its name. */
	static const struct { const char *name; double hue; int bright; } ansi[] = {
		{ "red", 18, 1 }, { "yellow", 85, 1 }, { "orange", 52, 0 }, { "green", 145, 1 },
		{ "cyan", 205, 1 }, { "blue", 262, 1 }, { "magenta", 325, 1 }, { "brown", 58, 0 },
	};
	double vigour = grey ? 0.09 : fmin(0.145, fmax(0.10, strong));

	for (int pass = 0; pass < 2; pass++) {
		for (size_t i = 0; i < sizeof ansi / sizeof *ansi; i++) {
			double a = turn(ansi[i].hue, hue), b = turn(ansi[i].hue, hue2), lean = 14;
			double d = fabs(a) < fabs(b) ? a : b;
			char name[32];

			if (pass && !ansi[i].bright)
				continue;
			d = grey ? 0 : fmax(-lean, fmin(lean, d * 0.35));
			c = (Lch){ (light ? 0.54 : 0.77) + up * pass * 0.06, vigour, ansi[i].hue + d };
			if (!strcmp(ansi[i].name, "red"))
				c.L -= light ? 0 : 0.05, c.C += 0.03;
			if (!strcmp(ansi[i].name, "brown"))
				c.L -= up * 0.17, c.C *= 0.6;
			else
				c = readable(c, bg, 4.5);
			snprintf(name, sizeof name, "%s%s", pass ? "bright_" : "", ansi[i].name);
			put(name, c);
		}
		printf("\n");
	}
	put("icon_mark", second);

	/* What moves round the focused window (frame/sxn-frame): the two hues and
	 * a third the picture has, else the one between, in hue order. */
	double hues[3] = { hue, hue2, fmod(hue + turn(hue, hue2) / 2 + 360, 360) }, most = 0;
	for (int i = 0; i < BINS; i++) {
		double h3 = i * 360.0 / BINS;

		if (fabs(turn(hue, h3)) >= 35 && fabs(turn(hue2, h3)) >= 35
		    && vivid[i] > vivid[first] * 0.04 && vivid[i] > most)
			most = vivid[i], hues[2] = h3;
	}
	for (int i = 0; i < 2; i++)
		for (int j = 0; j < 2 - i; j++)
			if (hues[j] > hues[j + 1]) {
				double t = hues[j];
				hues[j] = hues[j + 1], hues[j + 1] = t;
			}
	printf("frame_colors = \"");
	for (int i = 0; i < 3; i++) {
		double v[3];

		torgb((Lch){ grey ? (light ? 0.35 : 0.55) + i * 0.15 : light ? 0.55 : 0.75, strong * 1.15, hues[i] }, v);
		printf("%s#%02x%02x%02x", i ? " " : "", (int)lround(v[0] * 255),
			(int)lround(v[1] * 255), (int)lround(v[2] * 255));
	}
	printf("\"\n");
	return 0;
}
