/* sxn-dock-settings: the dock's settings panel.
 *
 *   sxn-dock-settings [x y]
 *
 * The dock opens it from Dock Settings… in its right-button menu, in the
 * middle of the screen where that menu was. x y, when given, is a point on
 * the dock's inner side to open against instead. Escape or a click
 * outside closes it.
 *
 * Where the dock sits (the left, bottom or right edge), how large its icons
 * are, when it shows, and its style: the shelf (glass, frosted, solid or
 * none), how opaque it is and how blurred, and the icons (silhouettes, the
 * theme's colours or their own) with the colour they are drawn in: the
 * theme's, or one from the wallpaper, a swatch or any point of its picture.
 * The rows are on three pages, Layout, Style and Icons (1 to 3), and a row
 * shows only while it does something, so the card changes its height.
 * Each choice is written at once to its file in ~/.config/scionux/dock
 * (position, shape, size, padding, spacing, gap, visibility; style, opacity,
 * blur, corners, outline, outline-width, outline-strength; icons, magnify,
 * tint; one that isn't there is the style's own or config.h's), which the
 * dock follows, so the dock changes under the card as it is set. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <glib.h>
#include <glib-unix.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "scionux.h"
/* the dock's own settings, of which the panel uses its sizes */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "config.h"
#include "look.h"
#pragma GCC diagnostic pop

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

static const char *font = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */

/* The choices, in the order the buttons show them, with the words the
 * dock's files use. */
static const char *posnames[]   = { "left", "bottom", "right" };
static const char *poslabels[]  = { "Left", "Bottom", "Right" };
static const char *posglyphs[]  = { "\U000f10aa", "\U000f10a9", "\U000f10ab" };
static const char *visnames[]   = { "always", "first-app", "hidden" };
static const char *vislabels[]  = { "Always", "Auto", "Hidden" };
static const char *visglyphs[]  = { "\U000f0208", "\U000f10ad", "\U000f0209" };
static const char *visnotes[]   = {
	"Always out, over the windows.",
	"Out on an empty workspace, away once a window opens.",
	"Away until the pointer reaches its edge.",
};
static const char *stylelabels[]= { "Glass", "Frosted", "Solid", "Minimal" };
static const char *styleglyphs[]= { "\U000f01cb", "\U000f00b5", "\U000f14fb", "\U000f01d8" };
static const char *shapelabels[]= { "Island", "Attached", "Full" };
static const char *shapeglyphs[]= { "\U000f0e0e", "\U000f10a9", "\U000f0e74" };
static const char *edgelabels[] = { "Off", "Light", "Line", "Accent" };
static const char *edgeglyphs[] = { "\U000f0156", "\U000f0599", "\U000f0131", "\U000f03d8" };
/* The card's pages, and the button that ends the first two. */
enum { PageLayout, PageStyle, PageIcons, NPAGES };
static const char *pagelabels[] = { "Layout", "Style", "Icons" };
static const char *pageglyphs[] = { "\U000f056e", "\U000f03d8", "\U000f003b" };
static const char *resetlabels[]= { "Reset sizes", "Reset style" };
static const char *resetglyphs[]= { "\U000f099b", "\U000f099b" };
static const char *iconnames[]  = { "mono", "theme", "colour" };
/* The middle one says Wallpaper when the theme is made from it. */
static const char *iconlabels[] = { "Silhouette", "Theme", "Colour" };
static const char *iconglyphs[] = { "\U000f0301", "\U000f02e9", "\U000f03d8" };
enum { OwnColours = 2 };              /* of the icons */
enum { RowPage, RowPosition, RowShape, RowSize, RowPadding, RowSpacing, RowGap, RowShow,
	RowStyle, RowOpacity, RowBlur, RowCorners, RowOutline, RowOutlineWidth, RowOutlineStrength,
	RowIcons, RowMagnify, RowTint, RowReset, NROWS };
#define MAXCHOICES 4
#define MAXSWATCHES 7
static const int pictureh = 104;      /* the wallpaper to pick from, drawn this high */

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, grabbed;
static int anchorx = -1, anchory = -1;
static double ox, oy, cw;            /* the content's corner and width */
static guint redrawid;

/* Wayland: a surface over the output, the card drawn at winx, winy */
static DvWl *wl;
static DvWsurface *wsurf;

static char confdir[PATH_MAX];
static int opacity = shelfopacity, blur = blurdefault;
static int mony, monw, monh;  /* the screen the card is on */
static int position = 1, size = defaulticon, visibility = 1, style = 0, icons = 0; /* indexes into the arrays above */
static int page = PageLayout, shape, padding = shelfpadding, spacing = iconspacing, gap = shelfgap, magnify = iconmagnify;
/* What is set, or -1 for the style's own; and what that comes to, which the
 * card shows (settle). */
static int cornersset = -1, outlineset = -1, strengthset = -1, outlinewidth = 1;
static int corners, outline, strength, nothing = -1;
static int openedat = -1;           /* the position the card was placed for */

/* what can be pointed at, as drawn last */
/* each row of choices: its names (for its file), how many, the current one
 * and the buttons as drawn last */
static struct { const char *file, **names; int n, *current; DvRect box[MAXCHOICES]; } rows[NROWS] = {
	[RowPage]     = { NULL, pagelabels, 3, &page },
	[RowReset]    = { NULL, resetlabels, 1, &nothing },
	[RowShape]    = { "shape", shapenames, 3, &shape },
	[RowOutline]  = { "outline", edgenames, 4, &outline },
	[RowPosition] = { "position", posnames, 3, &position },
	[RowShow]     = { "visibility", visnames, 3, &visibility },
	[RowStyle]    = { "style", stylenames, 4, &style },
	[RowIcons]    = { "icons", iconnames, 3, &icons },
};
/* the sliders, by their rows: the track, and the rectangle that takes hold */
static DvRect sliderbox[NROWS], sliderhit[NROWS];
static int cursoron, row = RowPage, hotrow = -1, hotitem = -1, sliding = -1; /* sliding: the slider's row */

/* The icons' colour: the theme's, or tint. The wallpaper is read on a thread
 * as the card opens (a picture with no copy takes half a second): the
 * picture drawn on the card, and the swatches found in it. */
static int tinted;
static double tint[3];
static cairo_surface_t *picture;
static double swatches[MAXSWATCHES][3];
static int nswatches, looked;           /* looked: the thread is done */
static DvRect swatchbox[MAXSWATCHES + 1], picturebox;
static int nopicture;                   /* the screen is too low for it: the swatches alone */
static int picking, overpicture;        /* the button is down on the picture; the pointer is over it */
static double overx, overy, over[3];    /* where, and the colour there */

/* ------------------------------------------------------------ the files */

static char *
trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == '\n' || e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
		*--e = '\0';
	return s;
}

static int
readchoice(const char *name, const char **names, int n, int def)
{
	char path[PATH_MAX + 64], line[64];
	FILE *f;
	int i, got = def;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	if (!(f = fopen(path, "r")))
		return def;
	if (fgets(line, sizeof line, f))
		for (i = 0; i < n; i++)
			if (!strcmp(trim(line), names[i]))
				got = i;
	fclose(f);
	return got;
}

/* The number in a file, from lo to hi, or def. */
static int
readnumber(const char *name, int def, int lo, int hi)
{
	char path[PATH_MAX + 64], line[64], *end;
	FILE *f;
	long v;
	int n = def;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	if (!(f = fopen(path, "r")))
		return def;
	if (fgets(line, sizeof line, f)) {
		v = strtol(line, &end, 10);
		if (end != line)
			n = (int)CLAMP(v, lo, hi);
	}
	fclose(f);
	return n;
}

/* Replaced whole, so the dock never reads half a file. */
static void
writefile(const char *name, const char *text)
{
	char path[PATH_MAX + 64], tmp[PATH_MAX + 128];
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", confdir, name);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fputs(text, f);
	if (fclose(f) == 0)
		rename(tmp, path);
	else
		unlink(tmp);
}

/* The style's own where nothing is set, as the dock works it out. */
static void
settle(void)
{
	int thick = size + 2 * padding;

	corners = cornersset >= 0 ? cornersset : (int)lround(cornerradius(-1, style, thick) * 200 / thick);
	outline = edgekind(outlineset, style);
	strength = edgestrength(strengthset, outline, outlineset);
}

static void
readsettings(void)
{
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME");
	char path[PATH_MAX + 64], line[64];
	FILE *f;

	if (cfg && *cfg)
		snprintf(confdir, sizeof confdir, "%s/scionux/dock", cfg);
	else
		snprintf(confdir, sizeof confdir, "%s/.config/scionux/dock", home ? home : "");
	for (char *p = confdir + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(confdir, 0755);
			*p = '/';
		}
	mkdir(confdir, 0755);

	position = readchoice("position", posnames, LENGTH(posnames), 1);
	visibility = readchoice("visibility", visnames, LENGTH(visnames), 1);
	style = readchoice("style", stylenames, LENGTH(stylenames), 0);
	opacity = readnumber("opacity", shelfopacity, minopacity, 100);
	blur = readnumber("blur", blurdefault, 1, DV_MAXBLUR);
	snprintf(path, sizeof path, "%s/tint", confdir);
	if ((f = fopen(path, "r"))) {
		if (fgets(line, sizeof line, f))
			tinted = dv_parsehex(trim(line), tint);
		fclose(f);
	}
	{
		char real[PATH_MAX], *base = realpath(dv_themedir(), real) ? strrchr(real, '/') : NULL;

		if (base && !strcmp(base, "/wallpaper"))
			iconlabels[1] = "Wallpaper";
	}
	icons = readchoice("icons", iconnames, LENGTH(iconnames), 0);
	size = readnumber("size", defaulticon, minicon, maxicon);
	shape = readchoice("shape", shapenames, LENGTH(shapenames), ShapeIsland);
	padding = readnumber("padding", shelfpadding, 0, 20);
	spacing = readnumber("spacing", iconspacing, 0, 32);
	gap = readnumber("gap", shelfgap, 0, 40);
	magnify = readnumber("magnify", iconmagnify, 0, 40);
	cornersset = readnumber("corners", -1, 0, 100);
	outlineset = readchoice("outline", edgenames, LENGTH(edgenames), -1);
	outlinewidth = readnumber("outline-width", 1, 1, 6);
	strengthset = readnumber("outline-strength", -1, 5, 100);
	settle();
}

static void redraw(void);

/* The page's sizes or its look as they were to begin with: their files gone. */
static void
reset(void)
{
	static const char *files[][7] = {
		{ "shape", "size", "padding", "spacing", "gap" },
		{ "opacity", "blur", "corners", "outline", "outline-width", "outline-strength" },
	};
	char path[PATH_MAX + 64];

	for (int i = 0; page != PageIcons && files[page][i]; i++) {
		snprintf(path, sizeof path, "%s/%s", confdir, files[page][i]);
		unlink(path);
	}
	readsettings();
	redraw();
}

/* Row r's choice i, written to its file. */
static void
choose(int r, int i)
{
	char text[32];

	if (r == RowReset && !i) {
		reset();
		return;
	}
	if (!rows[r].names || i < 0 || i >= rows[r].n || (i == *rows[r].current && !(r == RowOutline && outlineset < 0)))
		return;
	*rows[r].current = i;
	if (r == RowOutline)
		outlineset = i;
	settle();
	if (!rows[r].file) { /* a page: nothing of the dock's */
		redraw();
		return;
	}
	snprintf(text, sizeof text, "%s\n", rows[r].names[i]);
	writefile(rows[r].file, text);
	redraw();
}

/* The sliders: each one's file, number, ends, step and what follows the
 * number in its label. */
static const struct { int row, *value; const char *file, *title, *unit; int lo, hi, step, ticks; } sliders[] = {
	{ RowSize, &size, "size", "SIZE", " px", minicon, maxicon, sizestep, 1 },
	{ RowPadding, &padding, "padding", "PADDING", " px", 0, 20, 1, 0 },
	{ RowSpacing, &spacing, "spacing", "SPACING", " px", 0, 32, 2, 0 },
	{ RowGap, &gap, "gap", "FROM THE EDGE", " px", 0, 40, 1, 0 },
	{ RowCorners, &corners, "corners", "ROUNDNESS", " %", 0, 100, 5, 0 },
	{ RowOutlineWidth, &outlinewidth, "outline-width", "OUTLINE WIDTH", " px", 1, 6, 1, 1 },
	{ RowOutlineStrength, &strength, "outline-strength", "OUTLINE STRENGTH", " %", 5, 100, 5, 0 },
	{ RowMagnify, &magnify, "magnify", "GROW UNDER THE POINTER", " %", 0, 40, 5, 0 },
	{ RowOpacity, &opacity, "opacity", "OPACITY", " %", minopacity, 100, opacitystep, 0 },
	{ RowBlur, &blur, "blur", "BLUR", "", 1, DV_MAXBLUR, 1, 0 },
};

/* The slider of row r, or -1. */
static int
sliderof(int r)
{
	for (int i = 0; i < (int)LENGTH(sliders); i++)
		if (sliders[i].row == r)
			return i;
	return -1;
}

static void
setslider(int i, int v)
{
	int lo = sliders[i].lo, step = sliders[i].step;
	char text[16];

	v = lo + (int)lround((double)(v - lo) / step) * step;
	v = CLAMP(v, lo, sliders[i].hi);
	if (v == *sliders[i].value)
		return;
	*sliders[i].value = v;
	if (sliders[i].row == RowCorners)
		cornersset = v;
	else if (sliders[i].row == RowOutlineStrength)
		strengthset = v;
	settle();
	snprintf(text, sizeof text, "%d\n", v);
	writefile(sliders[i].file, text);
	redraw();
}

/* The slider under the pointer at x along it. */
static void
slideto(int r, double x)
{
	int i = sliderof(r);

	setslider(i, sliders[i].lo + (int)lround(dv_sliderat(sliderbox[r], x) * (sliders[i].hi - sliders[i].lo)));
}

/* The icons' colour: rgb, or NULL for the theme's own. */
static void
settint(const double *rgb)
{
	char text[16] = "auto\n";

	if (rgb) {
		snprintf(text, sizeof text, "#%02x%02x%02x\n", (int)lround(rgb[0] * 255), (int)lround(rgb[1] * 255),
			(int)lround(rgb[2] * 255));
		if (tinted && !memcmp(rgb, tint, sizeof tint))
			return;
		memcpy(tint, rgb, sizeof tint);
	} else if (!tinted) {
		return;
	}
	tinted = rgb != NULL;
	writefile("tint", text);
	redraw();
}

/* Which swatch is the colour set: 0 the theme's, then the wallpaper's; -1
 * one picked from the picture, or from another wallpaper. */
static int
swatchset(void)
{
	int i, c, same;

	if (!tinted)
		return 0;
	for (i = 0; i < nswatches; i++) {
		for (c = 0, same = 1; c < 3; c++)
			same &= lround(swatches[i][c] * 255) == lround(tint[c] * 255);
		if (same)
			return i + 1;
	}
	return -1;
}

static void
chooseswatch(int i)
{
	if (i >= 0 && i <= nswatches)
		settint(i ? swatches[i - 1] : NULL);
}

/* Whether row r is on the card: only one that does something is. */
static int
showing(int r)
{
	switch (r) {
	case RowPage:     return 1;
	case RowReset:    return page != PageIcons;
	case RowGap:      return page == PageLayout && shape == ShapeIsland;
	case RowOpacity:  return page == PageStyle && (style == StyleGlass || style == StyleFrosted);
	case RowBlur:     return page == PageStyle && style == StyleFrosted;
	case RowCorners:  return page == PageStyle && shape != ShapeFull && (style != StyleMinimal || outline != EdgeOff);
	case RowOutlineWidth:
	case RowOutlineStrength: return page == PageStyle && outline != EdgeOff;
	case RowTint:     return page == PageIcons && icons != OwnColours;
	case RowIcons:
	case RowMagnify:  return page == PageIcons;
	case RowStyle:
	case RowOutline:  return page == PageStyle;
	}
	return page == PageLayout;
}

/* ------------------------------------------------------------ the wallpaper */

/* The picture's colour at x, y of the card. */
static void
colourat(double x, double y, double rgb[3])
{
	int w = cairo_image_surface_get_width(picture), h = cairo_image_surface_get_height(picture), i, j, c;
	int stride = cairo_image_surface_get_stride(picture), px, py, n = 0;
	int sum[3] = { 0, 0, 0 };
	const unsigned char *p;

	px = CLAMP((int)((x - picturebox.x) / picturebox.w * w), 0, w - 1);
	py = CLAMP((int)((y - picturebox.y) / picturebox.h * h), 0, h - 1);
	for (j = MAX(0, py - 1); j <= MIN(h - 1, py + 1); j++)
		for (i = MAX(0, px - 1); i <= MIN(w - 1, px + 1); i++, n++) {
			p = cairo_image_surface_get_data(picture) + j * stride + 4 * i;
			for (c = 0; c < 3; c++)
				sum[c] += p[2 - c];
		}
	for (c = 0; c < 3; c++)
		rgb[c] = lround((double)sum[c] / n) / 255.0; /* as the file will have it */
}

typedef struct { int w, h; cairo_surface_t *s; double swatches[MAXSWATCHES][3]; int n; } Look;

static gboolean
gotwall(gpointer data)
{
	Look *l = data;

	picture = l->s;
	nswatches = l->n;
	memcpy(swatches, l->swatches, sizeof swatches);
	looked = 1;
	g_free(l);
	redraw();
	return G_SOURCE_REMOVE;
}

/* The wallpaper filling l->w by l->h pixels, centred, as the screen has it. */
static gpointer
lookatwall(gpointer data)
{
	Look *l = data;
	char *file = NULL;
	cairo_surface_t *img = NULL;
	cairo_t *cr;
	double k;
	int w, h, c, i;

	if (g_spawn_command_line_sync("sxn-background current", &file, NULL, NULL, NULL) && file && *g_strstrip(file))
		if (!(img = dv_wallcopy(0, 0, file)))
			img = dv_image(file, l->w, l->h);
	g_free(file);
	if (img) {
		w = cairo_image_surface_get_width(img), h = cairo_image_surface_get_height(img);
		k = fmax((double)l->w / w, (double)l->h / h);
		l->s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, l->w, l->h);
		cr = cairo_create(l->s);
		cairo_translate(cr, (l->w - w * k) / 2, (l->h - h * k) / 2);
		cairo_scale(cr, k, k);
		cairo_set_source_surface(cr, img, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
		cairo_paint(cr);
		cairo_destroy(cr);
		cairo_surface_flush(l->s);
		cairo_surface_destroy(img);
		l->n = dv_swatches(l->s, l->swatches, MAXSWATCHES);
		for (i = 0; i < l->n; i++)
			for (c = 0; c < 3; c++)
				l->swatches[i][c] = lround(l->swatches[i][c] * 255) / 255.0;
	}
	g_idle_add(gotwall, l);
	return NULL;
}

/* How wide the picture is: the screen's shape, with room for the colour
 * beside it. */
static double
picturew(void)
{
	double w = monw > 0 && monh > 0 ? round((double)pictureh * monw / monh) : pictureh * 1.6;

	return fmin(w, cw - 92);
}

static void
startlook(void)
{
	static int started;
	Look *l;

	if (started || !monw || !showing(RowTint))
		return;
	started = 1;
	l = g_new0(Look, 1);
	l->w = 2 * (int)picturew(), l->h = 2 * pictureh;
	g_thread_unref(g_thread_new("wallpaper", lookatwall, l));
}

/* ------------------------------------------------------------------ layout */

/* Metric hinting off, as the other panels. */
static cairo_t *
context(cairo_surface_t *s)
{
	cairo_t *cr = cairo_create(s);
	cairo_font_options_t *fo = cairo_font_options_create();

	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
	cairo_set_font_options(cr, fo);
	cairo_font_options_destroy(fo);
	return cr;
}

/* A row of choices as glyph buttons, the current one lit. */
static double
choices(cairo_t *cr, double y, int draw, int r, const char *title, const char **glyphs, const char **labels)
{
	int n = rows[r].n, current = *rows[r].current;
	DvRect *boxes = rows[r].box;
	double headh = title ? dv_header(cr, &theme, font, NULL, 0, 0) : -10;
	double bh = dv_glyphbuttonheight(cr, font, DV_TITLE, DV_BODYSMALL, DV_PADY + 2), cell;
	int i, state;

	if (!draw)
		return headh + 10 + bh;
	if (title)
		dv_header(cr, &theme, font, title, ox, y);
	y += headh + 10;
	cell = (cw - 6 * (n - 1)) / n;
	for (i = 0; i < n; i++) {
		boxes[i] = (DvRect){ ox + i * (cell + 6), y, cell, bh };
		state = DV_BORDERED;
		if (i == current)
			state |= DV_ACTIVE;
		if ((cursoron && row == r && (i == current || r == RowReset)) || (hotrow == r && hotitem == i))
			state |= DV_HOT;
		dv_glyphbutton(cr, &theme, font, boxes[i], glyphs[i], DV_TITLE, labels[i], DV_BODYSMALL, state);
	}
	return headh + 10 + bh;
}

/* Slider i under its title, its number on the right. */
static double
sliderrow(cairo_t *cr, double y, int draw, int i)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), at;
	int r = sliders[i].row, lo = sliders[i].lo, hi = sliders[i].hi, hot;
	char text[24];

	if (!draw)
		return headh + 10 + DV_SLIDERH;
	dv_header(cr, &theme, font, sliders[i].title, ox, y);
	snprintf(text, sizeof text, "%d%s", *sliders[i].value, sliders[i].unit);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, text, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox + cw, y, 0, DV_RIGHT);
	y += headh + 10;
	sliderbox[r] = (DvRect){ ox, y, cw, DV_SLIDERH };
	sliderhit[r] = (DvRect){ ox - 6, y - 6, cw + 12, DV_SLIDERH + 12 };
	at = (double)(*sliders[i].value - lo) / (hi - lo);
	hot = sliding == r || (cursoron && row == r) || hotrow == r;
	if (sliders[i].ticks)
		dv_sliderticks(cr, &theme, sliderbox[r], at, hot, (hi - lo) / sliders[i].step + 1);
	else
		dv_slider(cr, &theme, sliderbox[r], at, hot);
	return headh + 10 + DV_SLIDERH;
}

/* The icons' colour: the theme's and the wallpaper's as swatches, then the
 * wallpaper itself to pick from, with the colour set (or under the pointer)
 * beside it. */
static double
tintrow(cairo_t *cr, double y, int draw)
{
	const double side = 28, gap = (cw - (MAXSWATCHES + 1) * side) / MAXSWATCHES;
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), x, c[3];
	double total = headh + 10 + side + (nopicture ? 0 : 10 + pictureh);
	const double *own = icons ? theme.accent : theme.fg;
	int i, set = swatchset(), hot;
	char text[16];

	if (!draw)
		return total;
	dv_header(cr, &theme, font, "ICON COLOUR", ox, y);
	y += headh + 10;
	for (i = 0; i <= nswatches; i++) {
		DvRect b = swatchbox[i] = (DvRect){ ox + i * (side + gap), y, side, side };

		hot = (hotrow == RowTint && hotitem == i) || (cursoron && row == RowTint && i == (set < 0 ? 0 : set));
		dv_roundrect(cr, b.x + 4, b.y + 4, side - 8, side - 8, 5);
		dv_rgba(cr, i ? swatches[i - 1] : own, 1);
		cairo_fill_preserve(cr);
		dv_rgba(cr, theme.fg, 0.25); /* a colour like the card's still shows */
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		if (i == set || hot) {
			dv_roundrect(cr, b.x + 1, b.y + 1, side - 2, side - 2, 8);
			dv_rgba(cr, i == set ? theme.accent : theme.fg, i == set ? 1 : 0.5);
			cairo_set_line_width(cr, 2);
			cairo_stroke(cr);
		}
		if (!i) { /* the theme's own */
			dv_readable(own, own, 7, c);
			dv_rgba(cr, c, 1);
			dv_label(cr, font, "A", DV_BODYSMALL, PANGO_WEIGHT_BOLD, b.x + side / 2,
				b.y + (side - dv_textheight(cr, font, DV_BODYSMALL)) / 2, 0, DV_CENTER);
		}
	}
	if (nopicture)
		return total;
	y += side + 10;

	picturebox = (DvRect){ ox, y, picturew(), pictureh };
	cairo_save(cr);
	dv_roundrect(cr, picturebox.x, picturebox.y, picturebox.w, picturebox.h, 6);
	cairo_clip(cr);
	if (picture) {
		cairo_translate(cr, picturebox.x, picturebox.y);
		cairo_scale(cr, picturebox.w / cairo_image_surface_get_width(picture),
			picturebox.h / cairo_image_surface_get_height(picture));
		cairo_set_source_surface(cr, picture, 0, 0);
		cairo_paint(cr);
	} else {
		dv_rgba(cr, theme.fg, 0.08);
		cairo_paint(cr);
	}
	cairo_restore(cr);
	if (!picture && looked) {
		dv_rgba(cr, theme.fg, 0.6);
		dv_label(cr, font, "No wallpaper", DV_CAPTION, PANGO_WEIGHT_NORMAL, picturebox.x + picturebox.w / 2,
			y + (pictureh - dv_textheight(cr, font, DV_CAPTION)) / 2, 0, DV_CENTER);
	}
	if (overpicture && picture) { /* the point, in the colour under it */
		cairo_new_path(cr);
		cairo_arc(cr, overx, overy, 7, 0, 2 * M_PI);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
		cairo_set_line_width(cr, 4);
		cairo_stroke_preserve(cr);
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_set_line_width(cr, 2);
		cairo_stroke(cr);
	}

	x = ox + picturebox.w + 12;
	memcpy(c, overpicture && picture ? over : tinted ? tint : own, sizeof c);
	dv_roundrect(cr, x + 0.5, y + 0.5, ox + cw - x - 1, pictureh - 45, 6);
	dv_rgba(cr, c, 1);
	cairo_fill_preserve(cr);
	dv_rgba(cr, theme.fg, 0.25);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	snprintf(text, sizeof text, "#%02x%02x%02x", (int)lround(c[0] * 255), (int)lround(c[1] * 255),
		(int)lround(c[2] * 255));
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, text, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, (x + ox + cw) / 2, y + pictureh - 34, 0, DV_CENTER);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, overpicture && picture ? "Click to set" : set > 0 ? "Wallpaper" : set ? "Picked" : "Theme",
		DV_CAPTION, PANGO_WEIGHT_NORMAL, (x + ox + cw) / 2, y + pictureh - 15, 0, DV_CENTER);
	return total;
}

static double
showrow(cairo_t *cr, double y, int draw)
{
	double h = choices(cr, y, draw, RowShow, "SHOW", visglyphs, vislabels);
	double nh = dv_textheight(cr, font, DV_CAPTION);

	if (draw) {
		dv_rgba(cr, theme.fg, 0.6);
		dv_label(cr, font, visnotes[visibility], DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y + h + 8, cw, DV_LEFT);
	}
	return h + 8 + nh;
}

/* A line between two parts of the card; returns where the next begins. */
static double
part(cairo_t *cr, double y, int draw)
{
	if (draw)
		dv_separator(cr, &theme, ox, y + 14, cw);
	return y + 14 + 1 + 14;
}

/* Row r's slider under what is above it, when it does something. */
static double
slide(cairo_t *cr, double y, int draw, int r)
{
	return showing(r) ? y + 14 + sliderrow(cr, y + 14, draw, sliderof(r)) : y;
}

/* The whole card, top to bottom: returns its content's height. */
static double
layout(cairo_t *cr, int draw)
{
	double y = oy;
	int i, j;

	for (i = 0; draw && i < NROWS; i++) { /* a row left out takes no clicks */
		sliderhit[i] = (DvRect){ 0, 0, 0, 0 };
		for (j = 0; j < MAXCHOICES; j++)
			rows[i].box[j] = (DvRect){ 0, 0, 0, 0 };
	}
	for (i = 0; draw && i <= MAXSWATCHES; i++)
		swatchbox[i] = (DvRect){ 0, 0, 0, 0 };
	if (draw)
		picturebox = (DvRect){ 0, 0, 0, 0 };
	y += choices(cr, y, draw, RowPage, NULL, pageglyphs, pagelabels);
	y = part(cr, y, draw);
	switch (page) {
	case PageLayout:
		y += choices(cr, y, draw, RowPosition, "POSITION", posglyphs, poslabels);
		y += 14, y += choices(cr, y, draw, RowShape, "SHAPE", shapeglyphs, shapelabels);
		y = part(cr, y, draw);
		y += sliderrow(cr, y, draw, sliderof(RowSize));
		y = slide(cr, y, draw, RowPadding);
		y = slide(cr, y, draw, RowSpacing);
		y = slide(cr, y, draw, RowGap);
		y = part(cr, y, draw);
		y += showrow(cr, y, draw);
		break;
	case PageStyle:
		y += choices(cr, y, draw, RowStyle, "STYLE", styleglyphs, stylelabels);
		y = slide(cr, y, draw, RowOpacity);
		y = slide(cr, y, draw, RowBlur);
		y = slide(cr, y, draw, RowCorners);
		y = part(cr, y, draw);
		y += choices(cr, y, draw, RowOutline, "OUTLINE", edgeglyphs, edgelabels);
		y = slide(cr, y, draw, RowOutlineWidth);
		y = slide(cr, y, draw, RowOutlineStrength);
		break;
	case PageIcons:
		y += choices(cr, y, draw, RowIcons, "ICONS", iconglyphs, iconlabels);
		y = slide(cr, y, draw, RowMagnify);
		if (showing(RowTint))
			y += 14, y += tintrow(cr, y, draw);
		return y - oy;
	}
	y = part(cr, y, draw);
	y += choices(cr, y, draw, RowReset, NULL, resetglyphs + page, resetlabels + page);
	return y - oy;
}

static int
measure(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h, most = monh - settingsbar - 2 * settingsedge;

	nopicture = 0;
	h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	if (monh && h > most && showing(RowTint)) {
		nopicture = 1;
		h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	}

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	return h;
}

/* ------------------------------------------------------------------ drawing */

static gboolean redrawnow(gpointer data);

/* The card as high as the rows on it: it grows and shrinks at the bottom,
 * and moves up only when that would leave the screen. */
static void
fitcard(void)
{
	int h = measure(), most = mony + monh - settingsedge, top = mony + settingsbar + settingsedge;

	startlook();
	if (h == winh || !monh)
		return;
	winh = h;
	if (winy + winh > most)
		winy = MAX(top, most - winh);
	if (!wl) {
		dv_xplace(dpy, win, winx, winy, settingswidth, winh, xk);
		dv_xresize(surface, settingswidth, winh);
	}
}

static void
draw(void)
{
	int w = settingswidth;
	cairo_t *cr;

	fitcard();

	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, w, winh))) {
		if (!redrawid) /* both buffers on screen: soon */
			redrawid = g_timeout_add(8, redrawnow, NULL);
		return;
	}
	cr = context(surface);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* the card: the theme's background, a 2px border in the accent */
	dv_roundrect(cr, 0, 0, w, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, 1, 1, w - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);

	cairo_save(cr);
	dv_roundrect(cr, DV_POPUPBORDER, DV_POPUPBORDER, w - 2 * DV_POPUPBORDER, winh - 2 * DV_POPUPBORDER,
	             DV_RADIUS - DV_POPUPBORDER);
	cairo_clip(cr);
	layout(cr, 1);
	cairo_restore(cr);

	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	if (wl)
		dv_wpresent(wsurf);
	else
		XFlush(dpy);
}

static gboolean
redrawnow(gpointer data)
{
	redrawid = 0;
	draw();
	return G_SOURCE_REMOVE;
}

/* Draws once the loop is idle, so several changes make one frame. */
static void
redraw(void)
{
	if (!redrawid)
		redrawid = g_idle_add(redrawnow, NULL);
}

/* ------------------------------------------------------------- the panel */

static void
quit(void)
{
	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
		exit(0);
	}
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XFlush(dpy);
	exit(0);
}

/* Left and right change the row's choice; the first key only shows the
 * cursor. */
static void
keyact(KeySym sym)
{
	int dx = 0, dy = 0, i;

	switch (sym) {
	case XK_Escape: case XK_q:
		quit();
		return;
	case XK_Right: case XK_l:
		dx = 1;
		break;
	case XK_Left: case XK_h:
		dx = -1;
		break;
	case XK_1: case XK_2: case XK_3:
		choose(RowPage, (int)(sym - XK_1));
		row = RowPage;
		return;
	case XK_Return: case XK_space:
		if (cursoron && row == RowReset)
			reset();
		return;
	case XK_Down: case XK_j: case XK_Tab:
		dy = 1;
		break;
	case XK_Up: case XK_k: case XK_ISO_Left_Tab:
		dy = -1;
		break;
	default:
		return;
	}
	if (!cursoron) {
		cursoron = 1;
		redraw();
		return;
	}
	if (dy)
		do
			row = (row + dy + NROWS) % NROWS;
		while (!showing(row));
	else if ((i = sliderof(row)) >= 0)
		setslider(i, *sliders[i].value + dx * sliders[i].step);
	else if (row == RowTint)
		chooseswatch(MAX(0, swatchset()) + dx);
	else if (row != RowReset)
		choose(row, *rows[row].current + dx);
	redraw();
}

static void
motion(double x, double y)
{
	int i, j, r = -1, item = -1;

	if (sliding >= 0) {
		slideto(sliding, x);
		return;
	}
	if (picture && (picking || dv_in(picturebox, x, y))) {
		overpicture = 1;
		overx = CLAMP(x, picturebox.x, picturebox.x + picturebox.w - 1);
		overy = CLAMP(y, picturebox.y, picturebox.y + picturebox.h - 1);
		colourat(overx, overy, over);
		if (picking)
			settint(over);
		hotrow = hotitem = -1;
		cursoron = 0;
		redraw();
		return;
	}
	if (overpicture) {
		overpicture = 0;
		redraw();
	}
	for (j = 0; j < NROWS; j++)
		for (i = 0; i < rows[j].n; i++)
			if (dv_in(rows[j].box[i], x, y))
				r = j, item = i;
	for (i = 0; i < NROWS; i++)
		if (dv_in(sliderhit[i], x, y))
			r = i;
	for (i = 0; i <= nswatches; i++)
		if (dv_in(swatchbox[i], x, y))
			r = RowTint, item = i;
	if (r != hotrow || item != hotitem) {
		hotrow = r, hotitem = item;
		if (r >= 0)
			cursoron = 0; /* the pointer leads now */
		redraw();
	}
}

static void
press(int x, int y, unsigned int button)
{
	int i, j;

	if (x < 0 || y < 0 || x >= settingswidth || y >= winh) {
		quit();
		return;
	}
	if (button == Button4 || button == Button5) { /* the wheel over the slider */
		for (i = 0; i < (int)LENGTH(sliders); i++)
			if (dv_in(sliderhit[sliders[i].row], x, y))
				setslider(i, *sliders[i].value + (button == Button4 ? 1 : -1) * sliders[i].step);
		return;
	}
	if (button != Button1)
		return;
	for (j = 0; j < NROWS; j++)
		for (i = 0; i < rows[j].n; i++)
			if (dv_in(rows[j].box[i], x, y))
				choose(j, i);
	for (i = 0; i <= nswatches; i++)
		if (dv_in(swatchbox[i], x, y))
			chooseswatch(i);
	for (i = 0; i < NROWS; i++)
		if (dv_in(sliderhit[i], x, y)) {
			sliding = i;
			motion(x, y);
		}
	if (picture && dv_in(picturebox, x, y)) {
		picking = 1;
		motion(x, y);
	}
	redraw();
}

static void
release(unsigned int button)
{
	if (button == Button1 && (sliding >= 0 || picking)) {
		sliding = -1;
		picking = 0;
		redraw();
	}
}

/* The pointer went away. */
static void
left(void)
{
	if (sliding >= 0 || picking || (hotrow < 0 && !overpicture))
		return;
	hotrow = hotitem = -1;
	overpicture = 0;
	redraw();
}

static void
xevent(XEvent *ev, void *data)
{
	dv_xunits(ev, xk);
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			redraw();
		break;
	case KeyPress:
		if (!dv_xlevelkey(&ev->xkey))
			keyact(XLookupKeysym(&ev->xkey, 0));
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button);
		break;
	case ButtonRelease:
		release(ev->xbutton.button);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		left();
		break;
	}
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ placing */

/* Against the dock's inner side at the anchor, on the side the dock was on
 * when it opened, kept on the monitor mx, my, mw, mh and below the bar;
 * without an anchor, in the middle. */
static void
place(int mx, int my, int mw, int mh)
{
	int w = settingswidth, top = my + settingsbar + settingsedge, x, y;

	mony = my, monw = mw, monh = mh;
	winh = measure();
	if (anchorx < 0 || anchory < 0) {
		x = mx + (mw - w) / 2;
		y = my + (mh - winh) / 2;
	} else if (openedat == 0) { /* the left edge */
		x = anchorx + settingsgap;
		y = anchory - winh / 2;
	} else if (openedat == 2) { /* the right */
		x = anchorx - settingsgap - w;
		y = anchory - winh / 2;
	} else {
		x = anchorx - w / 2;
		y = anchory - settingsgap - winh;
	}
	if (x > mx + mw - w - settingsedge)
		x = mx + mw - w - settingsedge;
	if (x < mx + settingsedge)
		x = mx + settingsedge;
	if (y > my + mh - winh - settingsedge)
		y = my + mh - winh - settingsedge;
	if (y < top)
		y = top;
	winx = x, winy = y;
}

/* ------------------------------------------------------------------ Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	if (!w || !h)
		quit(); /* its output went away */
	place(0, 0, w, h);
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		/* the key's own symbol, as XLookupKeysym(e, 0): h and H alike */
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button);
		break;
	case DV_WRELEASE:
		release(e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		left();
		break;
	}
}

static int
wmain(void)
{
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-dock-settings", wconfigure, NULL);
	dv_dockhold();
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	int mx, my, mw, mh;

	if (argc == 3) {
		anchorx = atoi(argv[1]);
		anchory = atoi(argv[2]);
	} else if (argc != 1) {
		fputs("usage: sxn-dock-settings [x y]\n", stderr);
		return 2;
	}
	readsettings();
	openedat = position;
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = settingswidth - 2 * ox;

	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-dock-settings: can't open the Wayland display\n", stderr);
			return 1;
		}
		dv_themedefaults(&theme);
		dv_themeload(&theme);
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-dock-settings: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	if (anchorx >= 0 && anchory >= 0) /* on the root: pixels */
		anchorx = (int)(anchorx / xk), anchory = (int)(anchory / xk);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	place(mx, my, mw, mh);

	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, settingswidth, winh, xk, "sxn-dock-settings", "POPUP_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask
		| PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = dv_xsurface(dpy, win, vis.visual, settingswidth, winh, xk);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-dock-settings: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_dockhold();  /* the dock knows of the one it opened, not of Appearance's */
	dv_xwatch(dpy, xevent, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
