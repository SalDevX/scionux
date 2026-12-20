/* libscionux: the panels' controls, drawn with cairo. No X here:
 * each widget draws into a rectangle the program gives it, in the state the
 * program says, and the program does its own hit testing with dv_in. The
 * states and their alphas are DV_FILL* and DV_LINE*. */
#include <math.h>
#include <string.h>

#include "scionux.h"

int
dv_in(DvRect r, double x, double y)
{
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

void
dv_darker(cairo_t *cr, const double c[3], double factor, double alpha)
{
	cairo_set_source_rgba(cr, c[0] / factor, c[1] / factor, c[2] / factor, alpha);
}

void
dv_box(cairo_t *cr, DvRect r, double radius, const double c[3], double fill, double line)
{
	if (fill > 0) {
		dv_roundrect(cr, r.x, r.y, r.w, r.h, radius);
		dv_rgba(cr, c, fill);
		cairo_fill(cr);
	}
	if (line > 0) {
		/* a 1px border inside the box, as Qt draws Rectangle's */
		dv_roundrect(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1, radius > 0.5 ? radius - 0.5 : 0);
		dv_rgba(cr, c, line);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
	}
}

void
dv_surface(cairo_t *cr, DvRect r, const double c[3], int state)
{
	if (state & DV_HOT)
		dv_box(cr, r, DV_RADIUS, c, DV_FILLHOT, DV_LINEHOT);
	else if (state & DV_CHOSEN)
		dv_box(cr, r, DV_RADIUS, c, DV_FILLCHOSEN, (state & DV_BORDERED) ? DV_LINEIDLE : 0);
	else if (state & DV_BORDERED)
		dv_box(cr, r, DV_RADIUS, c, 0, DV_LINEIDLE);
}

/* A layout's logical size: what Qt's Text gives as its implicit size. */
static void
extent(PangoLayout *l, double *w, double *h)
{
	PangoRectangle r;

	pango_layout_get_pixel_extents(l, NULL, &r);
	if (w)
		*w = r.width;
	if (h)
		*h = r.height;
}

double
dv_textwidth(cairo_t *cr, const char *font, const char *text, int px, int weight)
{
	PangoLayout *l = dv_text(cr, font, text, px, weight);
	double w;

	extent(l, &w, NULL);
	g_object_unref(l);
	return w;
}

double
dv_textheight(cairo_t *cr, const char *font, int px)
{
	PangoLayout *l = dv_text(cr, font, "Ag", px, PANGO_WEIGHT_NORMAL);
	double h;

	extent(l, NULL, &h);
	g_object_unref(l);
	return h;
}

double
dv_label(cairo_t *cr, const char *font, const char *text, int px, int weight,
         double x, double y, double maxw, int align)
{
	PangoLayout *l = dv_text(cr, font, text, px, weight);
	double w, h;

	if (maxw > 0) {
		pango_layout_set_width(l, (int)(maxw * PANGO_SCALE));
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	}
	extent(l, &w, &h);
	if (align == DV_CENTER)
		x -= w / 2;
	else if (align == DV_RIGHT)
		x -= w;
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	return w;
}

double
dv_header(cairo_t *cr, const DvTheme *t, const char *font, const char *text, double x, double y)
{
	double pad = ceil(DV_CAPTION * 0.15);

	if (text) {
		dv_darker(cr, t->fg, 1.4, 1);
		dv_label(cr, font, text, DV_CAPTION, PANGO_WEIGHT_BOLD, x, y + pad, 0, DV_LEFT);
	}
	return pad + dv_textheight(cr, font, DV_CAPTION);
}

void
dv_separator(cairo_t *cr, const DvTheme *t, double x, double y, double w)
{
	dv_rgba(cr, t->fg, 0.12);
	cairo_rectangle(cr, x, y, w, 1);
	cairo_fill(cr);
}

double
dv_buttonheight(cairo_t *cr, const char *font, int px, double padh)
{
	/* the border is reserved whether drawn or not, so states don't shift */
	return dv_textheight(cr, font, px) + 2 * padh + 2;
}

void
dv_button(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, const char *text, int px, int state)
{
	double fill = 0, line = 0, th = dv_textheight(cr, font, px);

	if (state & DV_HOT)
		fill = DV_FILLHOT, line = DV_LINEHOT;
	else if (state & (DV_CHOSEN | DV_ACTIVE))
		fill = DV_FILLCHOSEN, line = (state & DV_BORDERED) ? DV_LINEIDLE : 0;
	else if (state & DV_BORDERED)
		line = DV_LINEIDLE;
	int weight = (state & DV_CHOSEN) ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, fit = px;
	double room = r.w - 2 * DV_PADX - 2;

	dv_box(cr, r, DV_RADIUS, t->fg, fill, line);
	/* fontSizeMode: HorizontalFit, down to three quarters, then the ellipsis */
	while (fit > (int)round(px * 0.75) && dv_textwidth(cr, font, text, fit, weight) > room)
		fit--;
	dv_rgba(cr, t->fg, 1);
	dv_label(cr, font, text, fit, weight, r.x + r.w / 2, r.y + (r.h - dv_textheight(cr, font, fit)) / 2 + 0 * th,
	         room, DV_CENTER);
}

double
dv_glyphbuttonheight(cairo_t *cr, const char *font, int glyphpx, int px, double padh)
{
	return fmax(dv_textheight(cr, font, glyphpx), dv_textheight(cr, font, px)) + 2 * padh + 2;
}

void
dv_glyphbutton(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, const char *glyph, int glyphpx,
               const char *text, int px, int state)
{
	double fill = 0, line = 0, gw, room, tw, x;
	int weight = (state & DV_CHOSEN) ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, fit = px;

	if (state & DV_HOT)
		fill = DV_FILLHOT, line = DV_LINEHOT;
	else if (state & (DV_CHOSEN | DV_ACTIVE))
		fill = DV_FILLCHOSEN, line = (state & DV_BORDERED) ? DV_LINEIDLE : 0;
	else if (state & DV_BORDERED)
		line = DV_LINEIDLE;
	dv_box(cr, r, DV_RADIUS, t->fg, fill, line);

	gw = dv_textwidth(cr, font, glyph, glyphpx, PANGO_WEIGHT_NORMAL);
	room = r.w - 2 * DV_PADX - 2 - gw - 8;
	/* the label spends a size or two before it is cut, as dv_button's */
	while (fit > (int)round(px * 0.75) && dv_textwidth(cr, font, text, fit, weight) > room)
		fit--;
	tw = fmin(room, dv_textwidth(cr, font, text, fit, weight));
	x = r.x + (r.w - gw - 8 - tw) / 2;
	dv_rgba(cr, t->fg, 1);
	dv_label(cr, font, glyph, glyphpx, PANGO_WEIGHT_NORMAL, x, r.y + (r.h - dv_textheight(cr, font, glyphpx)) / 2,
	         0, DV_LEFT);
	dv_label(cr, font, text, fit, weight, x + gw + 8, r.y + (r.h - dv_textheight(cr, font, fit)) / 2, room, DV_LEFT);
}

void
dv_slider(cairo_t *cr, const DvTheme *t, DvRect r, double progress, int hot)
{
	dv_sliderticks(cr, t, r, progress, hot, 0);
}

void
dv_sliderticks(cairo_t *cr, const DvTheme *t, DvRect r, double progress, int hot, int ticks)
{
	double knob = 14, tx = r.x + knob / 2, tw = r.w - knob, cy = r.y + r.h / 2, k;
	int i;

	progress = fmax(0, fmin(1, progress));
	dv_roundrect(cr, tx, cy - 2, tw, 4, 2);
	dv_rgba(cr, t->fg, DV_FILLCHOSEN);
	cairo_fill(cr);
	if (progress > 0) {
		dv_roundrect(cr, tx, cy - 2, tw * progress, 4, fmin(2, tw * progress / 2));
		dv_rgba(cr, t->fg, 1);
		cairo_fill(cr);
	}
	/* notches cut across the track in the background, under the knob */
	for (i = 0; ticks > 1 && i < ticks; i++) {
		dv_roundrect(cr, tx + tw * i / (ticks - 1) - 1, cy - 4, 2, 8, 1);
		dv_rgba(cr, t->bg, 1);
		cairo_fill(cr);
	}
	k = hot ? knob * 1.15 : knob;
	cairo_new_path(cr);
	cairo_arc(cr, tx + tw * progress, cy, k / 2, 0, 2 * M_PI);
	dv_rgba(cr, t->bg, 1);
	cairo_fill(cr);
	cairo_arc(cr, tx + tw * progress, cy, k / 2 - 2, 0, 2 * M_PI);
	dv_rgba(cr, t->fg, 1);
	cairo_fill(cr);
}

double
dv_sliderat(DvRect r, double x)
{
	double tw = r.w - 14;

	return tw > 0 ? fmax(0, fmin(1, (x - r.x - 7) / tw)) : 0;
}

double
dv_iconbuttonsize(int px)
{
	return (int)round(fmax(22, px + 2 * DV_SM)) | 1;
}

void
dv_iconbutton(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, const char *glyph, int px, int state)
{
	double th = dv_textheight(cr, font, px);
	int hot = (state & DV_HOT) && !(state & DV_DISABLED);

	if (hot && (state & DV_OUTLINED))
		dv_box(cr, r, DV_RADIUS, t->accent, 0, DV_LINEHOT);
	else if (hot)
		dv_box(cr, r, DV_RADIUS, t->fg, DV_FILLHOT, 0);
	if (state & DV_DISABLED)
		dv_darker(cr, t->fg, 2.0, 1);
	else
		dv_rgba(cr, hot && (state & DV_OUTLINED) ? t->accent : t->fg, 1);
	dv_label(cr, font, glyph, px, PANGO_WEIGHT_NORMAL, round(r.x + r.w / 2), round(r.y + (r.h - th) / 2),
	         0, DV_CENTER);
}

/* The hero: the title is set past a fixed inset, so it lands at
 * the same spot in every panel; the meta line is caps, letter-spaced 1.2. */
double
dv_hero(cairo_t *cr, const DvTheme *t, const char *font, double x, double y, double w,
        const char *glyph, const double glyphc[3], double glyphalpha, const char *title,
        const char *meta, const double metac[3], double metaalpha, double trailw, double trailh, int draw)
{
	double iconw = dv_textwidth(cr, font, glyph, DV_DISPLAY, PANGO_WEIGHT_NORMAL);
	double iconh = dv_textheight(cr, font, DV_DISPLAY);
	double titleh = dv_textheight(cr, font, DV_TITLE), metah = dv_textheight(cr, font, DV_CAPTION);
	int hasmeta = meta && *meta;
	double h = fmax(iconh, fmax(titleh + (hasmeta ? 2 + metah : 0), trailh)), labelx, labelw;
	PangoLayout *l;
	PangoAttrList *attrs;
	char *caps;

	if (!draw)
		return h;
	dv_rgba(cr, glyphc, glyphalpha);
	dv_label(cr, font, glyph, DV_DISPLAY, PANGO_WEIGHT_NORMAL, x, y + (h - iconh) / 2, 0, DV_LEFT);

	labelx = x + iconw + 14 + fmax(0, round(DV_DISPLAY * 7.0 / 6) - iconw);
	labelw = x + w - (trailw > 0 ? trailw + 12 : 0) - labelx;
	y += (h - (titleh + (hasmeta ? 2 + metah : 0))) / 2;
	dv_rgba(cr, t->fg, 1);
	dv_label(cr, font, title, DV_TITLE, PANGO_WEIGHT_BOLD, labelx, y, labelw, DV_LEFT);
	if (hasmeta) {
		caps = g_utf8_strup(meta, -1);
		l = dv_text(cr, font, caps, DV_CAPTION, PANGO_WEIGHT_BOLD);
		g_free(caps);
		attrs = pango_attr_list_new();
		pango_attr_list_insert(attrs, pango_attr_letter_spacing_new((int)(1.2 * PANGO_SCALE)));
		pango_layout_set_attributes(l, attrs);
		pango_attr_list_unref(attrs);
		pango_layout_set_width(l, (int)(labelw * PANGO_SCALE));
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
		if (metac)
			dv_rgba(cr, metac, metaalpha);
		else
			dv_darker(cr, t->fg, 1.4, metaalpha);
		cairo_move_to(cr, labelx, y + titleh + 2);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
	return h;
}

/* The agents panel's Meter: the track in the selected fill, the fill in the
 * foreground, a pill at both ends. */
void
dv_meter(cairo_t *cr, const DvTheme *t, double x, double y, double w, double h, double value, int alarming)
{
	double fill = w * fmin(1, fmax(0, value));

	dv_roundrect(cr, x, y, w, h, h / 2);
	dv_rgba(cr, t->fg, DV_FILLCHOSEN);
	cairo_fill(cr);
	if (fill <= 0)
		return;
	dv_roundrect(cr, x, y, fill, h, fmin(h / 2, fill / 2));
	dv_rgba(cr, alarming ? t->urgent : t->fg, 1);
	cairo_fill(cr);
}

/* The switch: a 22px track 1.9 times as wide, its knob inset to 72% of
 * the height; the cursor ring sits pad pixels outside it. */
void
dv_switchsize(double trackh, double pad, double *w, double *h)
{
	*w = round(trackh * 1.9) + 2 * pad;
	*h = trackh + 2 * pad;
}

void
dv_switch(cairo_t *cr, const DvTheme *t, double x, double y, double trackh, double pad, double on, int state)
{
	double tw = round(trackh * 1.9), inset = fmax(2, round((trackh - round(trackh * 0.72)) / 2));
	double knob = fmax(4, trackh - 2 * inset), kx, k[3];
	DvRect track = { x + pad, y + pad, tw, trackh };
	int i;

	if (state & DV_HOT)
		dv_box(cr, (DvRect){ x, y, tw + 2 * pad, trackh + 2 * pad }, DV_RADIUS, t->fg, 0, DV_LINEHOT);
	/* off: the idle fill with its border; on: the chosen fill, no border */
	dv_box(cr, track, trackh / 2, t->fg, DV_FILLIDLE + (DV_FILLCHOSEN - DV_FILLIDLE) * on, DV_LINEIDLE * (1 - on));
	for (i = 0; i < 3; i++)
		k[i] = t->fg[i] / 1.25 + (t->fg[i] - t->fg[i] / 1.25) * on;
	kx = track.x + inset + (tw - knob - 2 * inset) * on;
	cairo_new_sub_path(cr);
	cairo_arc(cr, kx + knob / 2, track.y + inset + knob / 2, knob / 2, 0, 2 * M_PI);
	dv_rgba(cr, k, (state & DV_DISABLED) ? 0.5 : 1);
	cairo_fill(cr);
}

double
dv_fieldheight(cairo_t *cr, const char *font, double padh)
{
	return dv_textheight(cr, font, DV_BODY) + 2 * padh + 2;
}

void
dv_fieldpad(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, double padl, double padr,
            const char *text, const char *placeholder, int masked, int state)
{
	double th = dv_textheight(cr, font, DV_BODY), x = r.x + 1 + padl, y = r.y + (r.h - th) / 2, w;
	char dots[3 * 128 + 1];
	PangoLayout *l;
	PangoAttrList *attrs;
	size_t n, i;

	if (state & (DV_FOCUS | DV_HOT))
		dv_box(cr, r, DV_RADIUS, t->fg, DV_FILLHOT, DV_LINEHOT);
	else
		dv_box(cr, r, DV_RADIUS, t->fg, DV_FILLIDLE, DV_LINEIDLE);
	cairo_save(cr);
	cairo_rectangle(cr, x, r.y, r.w - 2 - (padl + padr), r.h);
	cairo_clip(cr);
	if (!*text) {
		dv_darker(cr, t->fg, 1.5, 1);
		if (placeholder)
			dv_label(cr, font, placeholder, DV_BODY, PANGO_WEIGHT_NORMAL, x, y, r.w - 2 - (padl + padr), DV_LEFT);
		w = 0;
	} else {
		if (masked) {
			n = g_utf8_strlen(text, -1);
			for (i = 0; i < n && i < 128; i++)
				memcpy(dots + 3 * i, "•", 3);
			dots[3 * i] = '\0';
		}
		l = dv_text(cr, font, masked ? dots : text, DV_BODY, PANGO_WEIGHT_NORMAL);
		if (masked) {
			/* the dots spaced by a quarter of the size */
			attrs = pango_attr_list_new();
			pango_attr_list_insert(attrs, pango_attr_letter_spacing_new((int)round(DV_BODY * 0.25) * PANGO_SCALE));
			pango_layout_set_attributes(l, attrs);
			pango_attr_list_unref(attrs);
		}
		extent(l, &w, NULL);
		/* the end of a long text stays in view, as a line edit scrolls */
		if (w > r.w - 2 - (padl + padr) - 2)
			x -= w - (r.w - 2 - (padl + padr) - 2);
		dv_rgba(cr, t->fg, 1);
		cairo_move_to(cr, x, y);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
	if (state & DV_FOCUS) {
		dv_rgba(cr, t->fg, 1);
		cairo_rectangle(cr, x + w + 1, y + 1, 1, th - 2);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

void
dv_field(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, double padw,
         const char *text, const char *placeholder, int masked, int state)
{
	dv_fieldpad(cr, t, font, r, padw, padw, text, placeholder, masked, state);
}

void
dv_tooltip(cairo_t *cr, const DvTheme *t, const char *font, const char *text, double x, double y,
           double minx, double maxx)
{
	double w = dv_textwidth(cr, font, text, DV_BODYSMALL, PANGO_WEIGHT_NORMAL) + 2 * DV_PADX + 2;
	double h = dv_tooltipheight(cr, font, text);
	DvRect r;

	x -= w / 2;
	x = fmin(fmax(x, minx), maxx - w);
	r = (DvRect){ round(x), round(y), ceil(w), ceil(h) };
	dv_roundrect(cr, r.x, r.y, r.w, r.h, DV_RADIUS);
	dv_rgba(cr, t->bg, 0.97);
	cairo_fill(cr);
	dv_box(cr, r, DV_RADIUS, t->fg, 0, 1);
	dv_rgba(cr, t->fg, 1);
	dv_label(cr, font, text, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, r.x + 1 + DV_PADX, r.y + 1 + DV_PADY, 0, DV_LEFT);
}

double
dv_tooltipheight(cairo_t *cr, const char *font, const char *text)
{
	const char *c;
	int lines = 1;

	for (c = text; *c; c++)
		lines += *c == '\n';
	return lines * dv_textheight(cr, font, DV_BODYSMALL) + 2 * DV_PADY + 2;
}
