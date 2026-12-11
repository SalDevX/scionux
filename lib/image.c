/* Pictures from files: JPEG through libjpeg at the smallest of its built-in
 * scales that still covers the size asked for (an eighth of a big photo is
 * quick), WebP through libwebp, PNG through cairo. gdk-pixbuf would go
 * through glycin, a sandboxed process per image, which takes seconds.
 *
 * The kind is read from the file's first bytes, not its name: album art from
 * a browser comes as a file with no extension. A program using this links
 * libjpeg and libwebp. */
#include <glib.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <jpeglib.h>
#include <string.h>
#include <webp/decode.h>

#include "scionux.h"

struct jerr { struct jpeg_error_mgr pub; jmp_buf jump; };

static void
jexit(j_common_ptr c)
{
	longjmp(((struct jerr *)c->err)->jump, 1);
}

static cairo_surface_t *
loadjpeg(FILE *f, int minw, int minh)
{
	struct jpeg_decompress_struct c;
	struct jerr e;
	cairo_surface_t *volatile s = NULL;
	unsigned char *row;
	int d;

	c.err = jpeg_std_error(&e.pub);
	e.pub.error_exit = jexit;
	if (setjmp(e.jump)) {
		jpeg_destroy_decompress(&c);
		if (s)
			cairo_surface_destroy(s);
		return NULL;
	}
	jpeg_create_decompress(&c);
	jpeg_stdio_src(&c, f);
	jpeg_read_header(&c, TRUE);
	for (d = 8; d > 1; d /= 2)
		if ((int)c.image_width / d >= minw && (int)c.image_height / d >= minh)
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

cairo_surface_t *
dv_image(const char *path, int minw, int minh)
{
	unsigned char head[12] = { 0 };
	cairo_surface_t *s = NULL;
	FILE *f;
	size_t n;

	if (!path || !*path || !(f = fopen(path, "rb")))
		return NULL;
	n = fread(head, 1, sizeof head, f);
	rewind(f);
	if (n >= 3 && head[0] == 0xff && head[1] == 0xd8 && head[2] == 0xff) {
		s = loadjpeg(f, minw, minh);
	} else if (n >= 12 && !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WEBP", 4)) {
		s = loadwebp(path);
	} else if (n >= 8 && !memcmp(head, "\x89PNG\r\n\x1a\n", 8)) {
		s = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(s);
			s = NULL;
		}
	}
	fclose(f);
	return s;
}
