/* The bar's settings (parts.h), by its own config.h. What Auto and the rest
 * come to is the bar's to work out (sxn-bar.c). */
#include <string.h>

#include "scionux.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "../bar/config.h"
#pragma GCC diagnostic pop
#include "parts.h"

BarLook bar;

static const char *stylenames[]   = { "auto", "glass", "blur", "solid", "minimal" };
static const char *stylelabels[]  = { "Auto", "Glass", "Blur", "Solid", "Minimal" };
static const char *styleglyphs[]  = { "\U000f0068", "\U000f01cb", "\U000f00b5", "\U000f14fb", "\U000f01d8" };
static const char *stylenotes[]   = {
	"Readable on any wallpaper: a backdrop only if needed.",
	"The theme's background, see-through.",
	"Glass over the wallpaper blurred. Drawn once: no extra power.",
	"The theme's background.",
	"No backdrop: the wallpaper as it is.",
};
static const char *cornernames[]  = { "square", "round" };
static const char *cornerlabels[] = { "Square", "Round" };
static const char *cornerglyphs[] = { "\U000f0763", "\U000f14fc" };
static const char *textnames[]    = { "auto", "light", "dark" };
static const char *textlabels[]   = { "Auto", "Light", "Dark" };
static const char *textglyphs[]   = { "\U000f00e1", "\U000f05a8", "\U000f0594" };

Part barparts[NBAR] = {
	[BarStyle]   = { "style", "STYLE", &bar.style, stylenames, stylelabels, styleglyphs, stylenotes, 5, 0, 0, 0, 0, "" },
	[BarCorners] = { "corners", "CORNERS", &bar.corners, cornernames, cornerlabels, cornerglyphs, NULL, 2, 0, 0, 0, 0, "" },
	[BarText]    = { "text", "TEXT", &bar.text, textnames, textlabels, textglyphs, NULL, 3, 0, 0, 0, 0, "" },
	[BarOpacity] = { "opacity", "OPACITY", &bar.opacity, NULL, NULL, NULL, NULL, 0, 10, 100, 5, 0, " %" },
	[BarBlur]    = { "blur", "BLUR AMOUNT", &bar.blur, NULL, NULL, NULL, NULL, 0, 1, DV_MAXBLUR, 1, 0, "" },
};

void
barread(void)
{
	const char *dir = partdir("bar");

	bar.style = partchoice(dir, &barparts[BarStyle], BarAuto);
	bar.corners = partchoice(dir, &barparts[BarCorners], 0);
	bar.text = partchoice(dir, &barparts[BarText], 0);
	bar.opacity = partnumber(dir, "opacity", glassopacity, 10, 100);
	bar.blur = partnumber(dir, "blur", blurdefault, 1, DV_MAXBLUR);
}

void
barset(int i, int v)
{
	v = partsnap(&barparts[i], v);
	if (v == *barparts[i].value)
		return;
	*barparts[i].value = v;
	partkeep(partdir("bar"), &barparts[i]);
}

int
baridle(int i)
{
	return i == BarOpacity ? bar.style != BarGlass && bar.style != BarBlurred : i == BarBlur && bar.style != BarBlurred;
}
