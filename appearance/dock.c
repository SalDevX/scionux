/* The dock's settings (parts.h), by its own config.h and look.h. */
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "scionux.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "../dock/config.h"
#include "../dock/look.h"
#pragma GCC diagnostic pop
#include "parts.h"

DockLook dock;
/* What is set, or -1 for the style's own. */
static int cornersset = -1, outlineset = -1, strengthset = -1;

static const char *posnames[]    = { "left", "bottom", "right" };
static const char *poslabels[]   = { "Left", "Bottom", "Right" };
static const char *posglyphs[]   = { "\U000f10aa", "\U000f10a9", "\U000f10ab" };
static const char *visnames[]    = { "always", "first-app", "hidden" };
static const char *vislabels[]   = { "Always", "Auto", "Hidden" };
static const char *visglyphs[]   = { "\U000f0208", "\U000f10ad", "\U000f0209" };
static const char *visnotes[]    = {
	"Always out, over the windows.",
	"Out on an empty workspace, away once a window opens. It stays out while this window is open.",
	"Away until the pointer reaches its edge. It stays out while this window is open.",
};
static const char *stylelabels[] = { "Glass", "Frosted", "Solid", "Minimal" };
static const char *styleglyphs[] = { "\U000f01cb", "\U000f00b5", "\U000f14fb", "\U000f01d8" };
static const char *shapelabels[] = { "Island", "Attached", "Full" };
static const char *shapeglyphs[] = { "\U000f0e0e", "\U000f10a9", "\U000f0e74" };
static const char *edgelabels[]  = { "Off", "Light", "Line", "Accent" };
static const char *edgeglyphs[]  = { "\U000f0156", "\U000f0599", "\U000f0131", "\U000f03d8" };
static const char *iconnames[]   = { "mono", "theme", "colour" };
static const char *iconlabels[]  = { "Silhouette", "Theme", "Colour" };
static const char *iconglyphs[]  = { "\U000f0301", "\U000f02e9", "\U000f03d8" };

Part dockparts[NDOCK] = {
	[DockPosition] = { "position", "POSITION", &dock.position, posnames, poslabels, posglyphs, NULL, 3, 0, 0, 0, 0, "" },
	[DockShape]    = { "shape", "SHAPE", &dock.shape, shapenames, shapelabels, shapeglyphs, NULL, 3, 0, 0, 0, 0, "" },
	[DockShow]     = { "visibility", "SHOW", &dock.visibility, visnames, vislabels, visglyphs, visnotes, 3, 0, 0, 0, 0, "" },
	[DockStyle]    = { "style", "STYLE", &dock.style, stylenames, stylelabels, styleglyphs, NULL, 4, 0, 0, 0, 0, "" },
	[DockOutline]  = { "outline", "OUTLINE", &dock.outline, edgenames, edgelabels, edgeglyphs, NULL, 4, 0, 0, 0, 0, "" },
	[DockIcons]    = { "icons", "ICONS", &dock.icons, iconnames, iconlabels, iconglyphs, NULL, 3, 0, 0, 0, 0, "" },
#define SLIDER(value, lo, hi, step, ticks, unit) &dock.value, NULL, NULL, NULL, NULL, 0, lo, hi, step, ticks, unit
	[DockSize]     = { "size", "SIZE", SLIDER(size, minicon, maxicon, sizestep, 1, " px") },
	[DockPadding]  = { "padding", "PADDING", SLIDER(padding, 0, 20, 1, 0, " px") },
	[DockSpacing]  = { "spacing", "SPACING", SLIDER(spacing, 0, 32, 2, 0, " px") },
	[DockGap]      = { "gap", "FROM THE EDGE", SLIDER(gap, 0, 40, 1, 0, " px") },
	[DockOpacity]  = { "opacity", "OPACITY", SLIDER(opacity, minopacity, 100, opacitystep, 0, " %") },
	[DockBlur]     = { "blur", "BLUR", SLIDER(blur, 1, DV_MAXBLUR, 1, 0, "") },
	[DockCorners]  = { "corners", "ROUNDNESS", SLIDER(corners, 0, 100, 5, 0, " %") },
	[DockWidth]    = { "outline-width", "OUTLINE WIDTH", SLIDER(outlinewidth, 1, 6, 1, 1, " px") },
	[DockStrength] = { "outline-strength", "OUTLINE STRENGTH", SLIDER(strength, 5, 100, 5, 0, " %") },
	[DockMagnify]  = { "magnify", "GROW UNDER THE POINTER", SLIDER(magnify, 0, 40, 5, 0, " %") },
};

/* The style's own where nothing is set, as the dock works it out. */
static void
settle(void)
{
	int thick = dock.size + 2 * dock.padding;

	dock.corners = cornersset >= 0 ? cornersset : (int)lround(cornerradius(-1, dock.style, thick) * 200 / thick);
	dock.outline = edgekind(outlineset, dock.style);
	dock.strength = edgestrength(strengthset, dock.outline, outlineset);
}

void
dockread(void)
{
	const char *dir = partdir("dock");
	char path[PATH_MAX + 64], line[64] = "";
	FILE *f;

	dock.position = partchoice(dir, &dockparts[DockPosition], 1);
	dock.shape = partchoice(dir, &dockparts[DockShape], ShapeIsland);
	dock.visibility = partchoice(dir, &dockparts[DockShow], 1);
	dock.style = partchoice(dir, &dockparts[DockStyle], StyleGlass);
	dock.icons = partchoice(dir, &dockparts[DockIcons], 0);
	dock.size = partnumber(dir, "size", defaulticon, minicon, maxicon);
	dock.padding = partnumber(dir, "padding", shelfpadding, 0, 20);
	dock.spacing = partnumber(dir, "spacing", iconspacing, 0, 32);
	dock.gap = partnumber(dir, "gap", shelfgap, 0, 40);
	dock.opacity = partnumber(dir, "opacity", shelfopacity, minopacity, 100);
	dock.blur = partnumber(dir, "blur", blurdefault, 1, DV_MAXBLUR);
	dock.magnify = partnumber(dir, "magnify", iconmagnify, 0, 40);
	dock.outlinewidth = partnumber(dir, "outline-width", 1, 1, 6);
	cornersset = partnumber(dir, "corners", -1, 0, 100);
	strengthset = partnumber(dir, "outline-strength", -1, 5, 100);
	outlineset = partchoice(dir, &dockparts[DockOutline], -1);
	dock.tinted = 0;
	snprintf(path, sizeof path, "%s/tint", dir);
	if ((f = fopen(path, "r"))) {
		if (fscanf(f, "%63s", line) == 1)
			dock.tinted = dv_parsehex(line, dock.tint);
		fclose(f);
	}
	settle();
}

void
dockset(int i, int v)
{
	Part *p = &dockparts[i];

	v = partsnap(p, v);
	if (v == *p->value && !(i == DockOutline && outlineset < 0))
		return;
	*p->value = v;
	if (i == DockOutline)
		outlineset = v;
	if (i == DockCorners)
		cornersset = v;
	if (i == DockStrength)
		strengthset = v;
	partkeep(partdir("dock"), p);
	settle();
}

int
dockidle(int i)
{
	switch (i) {
	case DockGap:      return dock.shape != ShapeIsland;
	case DockOpacity:  return dock.style != StyleGlass && dock.style != StyleFrosted;
	case DockBlur:     return dock.style != StyleFrosted;
	case DockCorners:  return dock.shape == ShapeFull || (dock.style == StyleMinimal && dock.outline == EdgeOff);
	case DockWidth:
	case DockStrength: return dock.outline == EdgeOff;
	}
	return 0;
}

void
docktint(const double *rgb)
{
	char text[16] = "auto\n";

	if (rgb ? dock.tinted && !memcmp(rgb, dock.tint, sizeof dock.tint) : !dock.tinted)
		return;
	if (rgb) {
		snprintf(text, sizeof text, "#%02x%02x%02x\n", (int)lround(rgb[0] * 255), (int)lround(rgb[1] * 255),
			(int)lround(rgb[2] * 255));
		memcpy(dock.tint, rgb, sizeof dock.tint);
	}
	dock.tinted = rgb != NULL;
	partwrite(partdir("dock"), "tint", text);
}

void
dockreset(int page)
{
	static const char *files[][7] = {
		[PageLayout] = { "shape", "size", "padding", "spacing", "gap" },
		[PageStyle] = { "opacity", "blur", "corners", "outline", "outline-width", "outline-strength" },
		[PageIcons] = { NULL },
	};
	const char *dir = partdir("dock");
	char path[PATH_MAX + 64];

	for (int i = 0; files[page][i]; i++) {
		snprintf(path, sizeof path, "%s/%s", dir, files[page][i]);
		unlink(path);
	}
	dockread();
}
