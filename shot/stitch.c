/*
 * stitch: how far a page has moved between two pictures of it, and the whole
 * of it put together from them.
 *
 * Each row is boiled down to the brightness of COLS stretches of it, its
 * cells. A page that moved up by d has row y + d of the last picture at row y
 * of the new one, so how far it went is the d that lines up the most edges for
 * the fewest cells that differ. What doesn't move is left out: the rows alike
 * at the top and bottom of both (a header or a cookie bar that stays), the
 * columns alike throughout (a table of contents at the side) and the right
 * edge, where the scroll bar is. A film or an advertisement in the page costs
 * every d much the same. Where the pictures can't tell (empty space, a
 * pattern), it's what the wheel was turned by, if nothing speaks against it;
 * rows added with nothing at all to go by are counted in blind, so that those
 * at the end, when the page had stopped, can be taken off again.
 *
 * The page kept always ends with the whole of the last picture. The new rows
 * go in above what stays at the bottom, which is written again under them.
 */
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stitch.h"

#define COLS 48
#define SHADE 12          /* of 2040: a cell differs from here */
#define MAXROWS 60000

static void *
need(void *p)
{
	if (!p) {
		fputs("sxn-shot: out of memory\n", stderr);
		exit(1);
	}
	return p;
}

/* The columns looked at: all but the scroll bar's. */
static int
inner(int w)
{
	int bar = w / 40 > 30 ? w / 40 : 30;

	return w > 8 * bar ? w - bar : w;
}

static short *
boil(const uint32_t *px, int w, int h)
{
	short *out = need(malloc(sizeof(short) * COLS * h));
	int in = inner(w), x, y, c, x0, x1;
	unsigned sum;

	for (y = 0; y < h; y++)
		for (c = 0; c < COLS; c++) {
			x0 = in * c / COLS;
			x1 = in * (c + 1) / COLS;
			if (x1 == x0)
				x1++;
			for (sum = 0, x = x0; x < x1; x++) {
				uint32_t p = px[(size_t)y * w + x];

				sum += (p >> 16 & 255) * 5 + (p >> 8 & 255) * 9 + (p & 255) * 2;
			}
			out[y * COLS + c] = sum / (unsigned)(x1 - x0) / 2;   /* 0 to 2040 */
		}
	return out;
}

/* How well the page moved by d (down for d > 0) fits, over the rows from top to
 * bottom and the first n of COLS columns: the cells that differ, and in good
 * the edges (cells unlike the one above) that are in both. */
static int
differ(const short *a, const short *b, const unsigned char *edges, int top, int bottom, int d, int n, int *good)
{
	int y, c, y0 = d < 0 ? top - d : top, y1 = d > 0 ? bottom - d : bottom, bad = 0, met = 0;

	for (y = y0; y < y1; y++) {
		const short *p = a + (y + d) * COLS, *q = b + y * COLS;
		const unsigned char *e = edges + (y + d) * COLS;
		int off = 0, in = 0;

		for (c = 0; c < n; c++) {
			int same = (short)(p[c] - q[c]) < SHADE && (short)(q[c] - p[c]) < SHADE;

			off += !same;
			in += same & e[c];
		}
		bad += off;
		met += in;
	}
	*good = met;
	return bad;
}

static int
alike(const uint32_t *px, int w, int in, int y, int z)
{
	return !memcmp(px + (size_t)y * w, px + (size_t)z * w, sizeof *px * in);
}

/* The move from last to px: rows down, 0 for none (or up), StitchLost; how
 * many rows at the bottom stay in place; and whether it's only what the wheel
 * should have done, nothing in the pictures telling. */
static int
moved(const Stitch *s, const uint32_t *px, int expect, int *stays, int *blind)
{
	int w = s->w, h = s->h, in = inner(w), top, foot, n = 0, d, c, y, all, far, slack, best = 0, high = -(1 << 30);
	int *good, *bad;
	size_t row = sizeof(uint32_t) * in;
	unsigned char *edges;
	short *a, *b;

	*stays = *blind = 0;
	for (top = 0; top < h && !memcmp(s->last + (size_t)top * w, px + (size_t)top * w, row); top++);
	if (top == h) {
		for (y = 1; y < h && alike(px, w, in, y, 0); y++);
		*blind = y == h && expect > 0;   /* every row alike: it may well have moved */
		return *blind ? expect : 0;
	}
	for (foot = 0; !memcmp(s->last + (size_t)(h - 1 - foot) * w, px + (size_t)(h - 1 - foot) * w, row); foot++);
	/* rows of what moves that happen to be alike in both, empty ones mostly,
	 * are no header or footer: those that go on into the rest */
	if (top && (alike(px, w, in, top, top - 1) || alike(s->last, w, in, top, top - 1)))
		for (top--; top && alike(px, w, in, top, top - 1); top--);
	y = h - foot;
	if (foot && (alike(px, w, in, y, y - 1) || alike(s->last, w, in, y, y - 1)))
		for (foot--; foot && alike(px, w, in, h - foot, h - foot - 1); foot--);
	for (y = h - foot + 1; y < h && alike(px, w, in, y, y - 1); y++);
	if (y - (h - foot) > h / 2)
		foot = h - y;   /* a footer isn't that much of nothing, though one may lie below it */
	*stays = foot;
	if (top + foot > h * 2 / 3)
		return 0;   /* a small thing changing in a page that stands still */

	a = boil(s->last, w, h);
	b = boil(px, w, h);
	/* the columns that changed, moved to the front */
	for (c = 0; c < COLS; c++) {
		for (y = top; y < h - foot && abs(a[y * COLS + c] - b[y * COLS + c]) < SHADE; y++);
		if (y == h - foot)
			continue;
		if (c != n)
			for (y = 0; y < h; y++) {
				a[y * COLS + n] = a[y * COLS + c];
				b[y * COLS + n] = b[y * COLS + c];
			}
		n++;
	}
	if (!n) {   /* less than a shade: nothing moved */
		free(a);
		free(b);
		return 0;
	}
	edges = need(calloc(h, COLS));
	for (y = top + 1; y < h - foot; y++)
		for (c = 0; c < n; c++)
			edges[y * COLS + c] = abs(a[y * COLS + c] - a[(y - 1) * COLS + c]) >= SHADE;

	all = h - foot - top;
	far = all - (all / 8 > 16 ? all / 8 : 16);   /* the overlap it takes */
	good = need(calloc(2 * h + 1, sizeof *good));
	bad = need(calloc(2 * h + 1, sizeof *bad));
	for (d = expect > 0 ? 0 : -far; d <= far; d++) {
		bad[d + h] = differ(a, b, edges, top, h - foot, d, n, &good[d + h]);
		if (good[d + h] - bad[d + h] > high) {
			high = good[d + h] - bad[d + h];
			best = d;
		}
	}
	slack = all * n / 100 + bad[best + h] / 8;
	if (far <= 0) {
		best = StitchLost;
	} else if (expect > 0 && expect <= far && best != expect && bad[expect + h] <= bad[best + h] + slack
			&& (best || good[h] <= bad[h] + slack)) {
		/* a pattern, or much empty space, fits in several places */
		*blind = good[best + h] <= slack && good[expect + h] <= slack;
		best = expect;
	} else if (best != expect && good[best + h] <= bad[best + h]) {
		/* a small thing changing in a page that stands still, else lost */
		best = n <= COLS / 4 && bad[h] <= h * COLS / 16 ? 0 : StitchLost;
	}
	free(good);
	free(bad);
	free(edges);
	free(a);
	free(b);
	return best < 0 && best != StitchLost ? 0 : best;
}

void
stitchstart(Stitch *s, const uint32_t *px, int w, int h)
{
	size_t size = sizeof(uint32_t) * w * h;

	memset(s, 0, sizeof *s);
	s->w = w;
	s->h = h;
	s->room = 4L * h;
	s->page = need(malloc(sizeof(uint32_t) * w * s->room));
	s->last = need(malloc(size));
	memcpy(s->page, px, size);
	memcpy(s->last, px, size);
	s->rows = h;
}

int
stitchadd(Stitch *s, const uint32_t *px, int expect)
{
	int foot, blind, d = moved(s, px, expect, &foot, &blind);
	size_t w = s->w;

	if (d <= 0)
		return d;
	if (s->rows + d > MAXROWS) {
		s->full = 1;
		return 0;
	}
	if (s->rows + d > s->room) {
		s->room = (s->rows + d) * 2;
		s->page = need(realloc(s->page, sizeof(uint32_t) * w * s->room));
	}
	memcpy(s->page + w * (s->rows - foot), px + w * (s->h - foot - d), sizeof(uint32_t) * w * (d + foot));
	s->rows += d;
	s->blind = blind ? s->blind + d : 0;
	memcpy(s->last, px, sizeof(uint32_t) * w * s->h);
	return d;
}

/* The page had ended: what was added since on the wheel's word goes, but for
 * what stays at the bottom, which is there again after it. */
void
stitchtrim(Stitch *s)
{
	size_t row = sizeof(uint32_t) * s->w;

	if (s->blind && s->rows - s->blind >= s->h)
		memcpy(s->page + s->w * (s->rows - s->blind - s->h), s->last, row * s->h);
	s->rows -= s->blind;
	s->blind = 0;
}

void
stitchend(Stitch *s)
{
	free(s->page);
	free(s->last);
	memset(s, 0, sizeof *s);
}

/* By libpng itself: cairo's pictures end at 32767 rows. */
int
writepng(const char *path, const uint32_t *px, int w, long h)
{
	FILE *f = fopen(path, "wb");
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png_create_info_struct(png);
	unsigned char *row = need(malloc(3 * (size_t)w));
	long y;
	int x;

	if (!f || !png || !info || setjmp(png_jmpbuf(png))) {
		png_destroy_write_struct(&png, &info);
		free(row);
		if (f)
			fclose(f);
		return 0;
	}
	png_init_io(png, f);
	png_set_compression_level(png, 4);
	png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
		PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			uint32_t p = px[(size_t)y * w + x];

			row[3 * x] = p >> 16;
			row[3 * x + 1] = p >> 8;
			row[3 * x + 2] = p;
		}
		png_write_row(png, row);
	}
	png_write_end(png, NULL);
	png_destroy_write_struct(&png, &info);
	free(row);
	return fclose(f) == 0;
}

uint32_t *
readpng(const char *path, int *w, int *h)
{
	png_image im = { .version = PNG_IMAGE_VERSION };
	uint32_t *px;
	size_t i;

	if (!png_image_begin_read_from_file(&im, path))
		return NULL;
	im.format = PNG_FORMAT_BGRA;
	px = need(malloc(PNG_IMAGE_SIZE(im)));
	if (!png_image_finish_read(&im, NULL, px, 0, NULL)) {
		free(px);
		return NULL;
	}
	*w = im.width;
	*h = im.height;
	for (i = 0; i < (size_t)*w * *h; i++)
		px[i] &= 0xffffff;
	return px;
}
