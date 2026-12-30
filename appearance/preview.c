/* The small desktop in Appearance (preview.h). It stands still: the rain and
 * the moving window colours are drawn as one moment of theirs. */
#include <cairo.h>
#include <math.h>
#include <pango/pangocairo.h>

#include "scionux.h"
/* the dock's shapes and outlines, by their names */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "../dock/config.h"
#include "../dock/look.h"
#pragma GCC diagnostic pop
#include "parts.h"
#include "preview.h"

static const double screenw = 1400;     /* units of the desktop drawn across the picture */

static void
say(cairo_t *cr, const Preview *p, const char *text, int px, double x, double y, int align)
{
	dv_label(cr, p->font, text, px, PANGO_WEIGHT_NORMAL, x, y, 0, align);
}

/* The rain in a box, falling from the same places wherever it's looked at. */
static void
rain(cairo_t *cr, const Preview *p, DvRect in, double strength)
{
	static const char *glyphs[] = { "0", "1", "7", "<", "+", "Z", ":", "4", "=", "9", "A", "|" };
	static const double green[3] = { 0.3, 1, 0.5 };
	const double *c = p->rain == 2 ? green : p->theme->accent;

	cairo_save(cr);
	cairo_rectangle(cr, in.x, in.y, in.w, in.h);
	cairo_clip(cr);
	for (int col = 0; col * 26 < screenw; col++) {
		int head = (col * 7919 + 5) % 34 + 2, len = 6 + col * 31 % 7;

		if (col * 26 + 26 < in.x || col * 26 > in.x + in.w)
			continue;
		for (int i = 0; i < len; i++) {
			double y = (head - i) * 18;

			if (y < in.y - 18 || y > in.y + in.h)
				continue;
			dv_rgba(cr, c, strength * (1 - (double)i / len));
			say(cr, p, glyphs[(col * 5 + i * 7) % 12], 15, col * 26 + 13, y, DV_CENTER);
		}
	}
	cairo_restore(cr);
}

/* The wallpaper through the path, blurred by an amount as picom has it: one
 * blur each for the terminal, the dock and the bar, kept while it's the same. */
enum { FrostTerminal, FrostDock, FrostBar };
static void
frosted(cairo_t *cr, const Preview *p, int which, int amount, double s, double k)
{
	static struct { cairo_surface_t *soft; int wallno, r; } kept[3];
	/* three box blurs of radius r spread as far as a deviation a little over r */
	int w = cairo_image_surface_get_width(p->wall), h = cairo_image_surface_get_height(p->wall);
	int r = (int)lround(dv_blurwidth(amount) * s);

	if (!kept[which].soft || kept[which].wallno != p->wallno || kept[which].r != r) {
		cairo_surface_t *soft = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
		cairo_t *c = cairo_create(soft);

		cairo_set_source_surface(c, p->wall, 0, 0);
		cairo_paint(c);
		cairo_destroy(c);
		cairo_surface_flush(soft);
		for (int i = 0; i < 3 && r > 0; i++)
			dv_boxblur(cairo_image_surface_get_data(soft), w, h, cairo_image_surface_get_stride(soft), r);
		cairo_surface_mark_dirty(soft);
		if (kept[which].soft)
			cairo_surface_destroy(kept[which].soft);
		kept[which].soft = soft;
		kept[which].wallno = p->wallno;
		kept[which].r = r;
	}
	cairo_save(cr);
	cairo_clip_preserve(cr);
	cairo_identity_matrix(cr);      /* the picture's own pixels */
	cairo_scale(cr, 1 / k, 1 / k);
	cairo_set_source_surface(cr, kept[which].soft, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
}

static void
terminal(cairo_t *cr, const Preview *p, DvRect b, double s, double k)
{
	const DvTheme *t = p->theme;
	double x = b.x + 20, y = b.y + 18;

	cairo_save(cr);
	dv_roundrect(cr, b.x, b.y, b.w, b.h, DV_RADIUS);
	if (p->blur && p->wall)
		frosted(cr, p, FrostTerminal, p->blur, s, k);
	cairo_clip(cr);
	if (p->blur && p->rain > 0 && p->under && !p->wayland)
		rain(cr, p, b, 0.7);
	dv_rgba(cr, t->bg, p->blur ? p->glass : 1);
	cairo_paint(cr);
	cairo_restore(cr);

	dv_roundrect(cr, b.x, b.y, b.w, b.h, DV_RADIUS);
	if (p->frame == 2 || p->wayland) {
		dv_rgba(cr, t->accent, 1);
		cairo_set_line_width(cr, 2);
	} else {
		cairo_pattern_t *g = cairo_pattern_create_linear(b.x, b.y, b.x + b.w, b.y + b.h);

		for (int i = 0; i < 5; i++) {
			const double *c = i % 2 ? t->mark : t->accent;

			cairo_pattern_add_color_stop_rgb(g, i / 4.0, c[0], c[1], c[2]);
		}
		cairo_set_source(cr, g);
		cairo_pattern_destroy(g);
		cairo_set_line_width(cr, 4);
	}
	cairo_stroke(cr);

	for (int l = 0; l < 4; l++) {
		static const char *lines[] = { "ls", "Documents  Music  Pictures", "notes.md   todo.txt", "" };
		int prompt = l == 0 || l == 3;

		if (prompt) {
			dv_rgba(cr, t->accent, 1);
			say(cr, p, "~ $", 15, x, y + l * 24, DV_LEFT);
		}
		dv_rgba(cr, l == 1 ? t->mark : t->fg, 1);
		say(cr, p, lines[l], 15, x + (prompt ? 40 : 0), y + l * 24, DV_LEFT);
	}
	dv_rgba(cr, t->fg, 0.9);
	cairo_rectangle(cr, x + 40, y + 73, 9, 18);
	cairo_fill(cr);
}

/* An ordinary app, floating: a browser, its page as dark or light as asked. */
static void
browser(cairo_t *cr, const Preview *p, DvRect b)
{
	static const double paper[2][3] = { { 0.12, 0.12, 0.12 }, { 1, 1, 1 } },
		chrome[2][3] = { { 0.19, 0.19, 0.19 }, { 0.91, 0.91, 0.93 } }, ink[2][3] = { { 0.93, 0.93, 0.93 }, { 0.13, 0.13, 0.13 } };
	const DvTheme *t = p->theme;
	double top = p->titles && !p->wayland ? 28 : 0;
	int l = p->light;

	cairo_save(cr);
	dv_roundrect(cr, b.x, b.y, b.w, b.h, DV_RADIUS);
	cairo_clip(cr);
	dv_rgba(cr, paper[l], 1);
	cairo_paint(cr);
	if (top > 0) {
		dv_rgba(cr, t->bg, 1);
		cairo_rectangle(cr, b.x, b.y, b.w, top);
		cairo_fill(cr);
		dv_rgba(cr, t->fg, 0.8);
		say(cr, p, "Browser", 13, b.x + 14, b.y + 6, DV_LEFT);
		say(cr, p, "\ueaba  \ueab9  \uea76", 14, b.x + b.w - 14, b.y + 5, DV_RIGHT);
	}
	dv_rgba(cr, chrome[l], 1);
	cairo_rectangle(cr, b.x, b.y + top, b.w, 38);
	cairo_fill(cr);
	dv_roundrect(cr, b.x + 14, b.y + top + 7, b.w - 28, 24, 12);
	dv_rgba(cr, paper[l], 1);
	cairo_fill(cr);
	dv_rgba(cr, ink[l], 1);
	dv_label(cr, p->font, l ? "Light pages" : "Dark pages", 24, PANGO_WEIGHT_BOLD, b.x + 22, b.y + top + 58, 0, DV_LEFT);
	for (int i = 0; i < 4; i++) {
		dv_roundrect(cr, b.x + 22, b.y + top + 108 + i * 24, (b.w - 44) * (i == 3 ? 0.5 : i == 1 ? 0.85 : 1), 9, 4.5);
		dv_rgba(cr, ink[l], 0.22);
		cairo_fill(cr);
	}
	cairo_restore(cr);
	dv_roundrect(cr, b.x, b.y, b.w, b.h, DV_RADIUS);
	dv_rgba(cr, t->muted, 1);
	cairo_set_line_width(cr, 2);
	cairo_stroke(cr);
}

static void
drawbar(cairo_t *cr, const Preview *p, double w, double s, double k)
{
	const DvTheme *t = p->theme;
	double lightness[2] = { t->bg[0] + t->bg[1] + t->bg[2], t->fg[0] + t->fg[1] + t->fg[2] };
	/* the text the theme's lighter or darker colour, the backdrop the other */
	int swap = bar.text && (bar.text == 1) != (lightness[1] > lightness[0]);
	const double *ink = swap ? t->bg : t->fg, *back = swap ? t->fg : t->bg;
	double a = bar.style == BarSolid ? 1 : bar.style == BarMinimal ? 0 : bar.style == BarAuto ? 0.35 : bar.opacity / 100.0;

	/* round below, square at the screen's edge */
	dv_roundrect(cr, 0, -20, w, 46, bar.corners ? DV_RADIUS : 0);
	if (bar.style == BarBlurred && p->wall)
		frosted(cr, p, FrostBar, bar.blur, s, k);
	dv_rgba(cr, back, a);
	cairo_fill(cr);
	dv_rgba(cr, ink, 1);
	say(cr, p, "1   2   3   4   5", 13, 18, 5, DV_LEFT);
	say(cr, p, "Wed 14:20", 13, w / 2, 5, DV_CENTER);
	say(cr, p, "82%", 13, w - 18, 5, DV_RIGHT);
}

static void
drawdock(cairo_t *cr, const Preview *p, double w, double h, double s, double k)
{
	static const double own[][3] = { { 0.31, 0.55, 0.97 }, { 0.95, 0.70, 0.20 }, { 0.94, 0.39, 0.32 }, { 0.22, 0.70, 0.54 },
		{ 0.63, 0.42, 0.94 }, { 0.90, 0.90, 0.92 } };
	const DvTheme *t = p->theme;
	int n = 6, side = dock.position - 1, see = dock.style == StyleGlass || dock.style == StyleFrosted;
	double px = dock.size, step = px + dock.spacing, thick = px + 2 * dock.padding;
	double along = n * step - dock.spacing + 2 * dock.padding, from = dock.shape == ShapeIsland ? dock.gap : 0;
	double r = thick / 2 * (dock.shape == ShapeFull ? 0 : dock.corners) / 100;
	/* attached or full it runs on past the screen's edge, which cuts it square */
	double past = dock.shape == ShapeIsland ? 0 : r + dock.outlinewidth + 1;
	double span = side ? h - 26 : w, middle = side ? 26 + span / 2 : w / 2;
	double len = dock.shape == ShapeFull ? span + 2 * past : along, deep = thick + past;
	DvRect b = side ? (DvRect){ side < 0 ? from - past : w - from - thick, middle - len / 2, deep, len }
		: (DvRect){ middle - len / 2, h - from - thick, len, deep };
	double half = dock.outlinewidth / 2.0, a = dock.opacity / 100.0;

	cairo_save(cr);
	if (dock.style != StyleMinimal) {
		dv_roundrect(cr, b.x, b.y, b.w, b.h, r);
		if (dock.style == StyleFrosted && p->wall)
			frosted(cr, p, FrostDock, dock.blur, s, k);
		dv_rgba(cr, t->bg, !see ? 1 : dock.style == StyleFrosted ? a * frosttint : a);
		cairo_fill(cr);
	}
	if (dock.outline != EdgeOff) {
		static const double white[3] = { 1, 1, 1 };

		dv_roundrect(cr, b.x + half, b.y + half, b.w - 2 * half, b.h - 2 * half, fmax(0, r - half));
		dv_rgba(cr, dock.outline == EdgeAccent ? t->accent : dock.outline == EdgeLight ? white : t->fg,
			dock.strength / 100.0 * (dock.outline == EdgeLight ? 0.7 : 1));
		cairo_set_line_width(cr, dock.outlinewidth);
		cairo_stroke(cr);
	}
	for (int i = 0; i < n; i++) {
		const double *c = dock.icons == 2 ? own[i] : dock.icons == 1 && i % 2 ? t->mark
			: dock.tinted ? dock.tint : dock.icons ? t->accent : t->fg;
		double at = middle - along / 2 + dock.padding + i * step;
		double big = px * (p->growing && i == 2 ? 1 + dock.magnify / 100.0 : 1), more = (big - px) / 2;
		double x = side ? (side < 0 ? from + dock.padding : w - from - dock.padding - px) : at;
		double y = side ? at : h - from - dock.padding - px;

		/* it grows away from the edge */
		x -= side < 0 ? 0 : side ? 2 * more : more;
		y -= side ? more : 2 * more;
		dv_roundrect(cr, x, y, big, big, big * 0.26);
		dv_rgba(cr, c, 0.95);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

void
drawdesk(cairo_surface_t *surface, const Preview *p, double w, double h, double k)
{
	cairo_t *cr = cairo_create(surface);
	double s = w / screenw, dh = h / s, top = 26 + 22, wh = dh - top - 22, bottomdock = 0;
	double x = 200;

	cairo_save(cr);
	cairo_scale(cr, 1 / k, 1 / k);
	if (p->wall)
		cairo_set_source_surface(cr, p->wall, 0, 0);
	else
		dv_rgba(cr, p->theme->selection, 1);
	cairo_paint(cr);
	cairo_restore(cr);

	cairo_scale(cr, s, s);
	if (dock.position == 1)
		bottomdock = dock.size + 2 * dock.padding + (dock.shape == ShapeIsland ? dock.gap : 0);
	wh -= bottomdock;
	if (p->rain > 0 && !p->wayland)
		rain(cr, p, (DvRect){ 0, 26, screenw, dh }, 0.9);
	if (wh > 60) {
		terminal(cr, p, (DvRect){ x, top, 480, wh }, s, k);
		browser(cr, p, (DvRect){ x + 510, top, screenw - 2 * x - 510, wh });
	}
	drawbar(cr, p, screenw, s, k);
	drawdock(cr, p, screenw, dh, s, k);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
}
