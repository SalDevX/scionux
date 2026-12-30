/* What the dock (sxn-dock) and its settings panel both work out from the
 * settings: the words in the files, and what a style has where none is set. */

enum { StyleGlass, StyleFrosted, StyleSolid, StyleMinimal };
static const char *stylenames[] = { "glass", "frosted", "solid", "minimal" };
/* Floating, against the screen's edge with that side square, or all along it. */
enum { ShapeIsland, ShapeAttached, ShapeFull };
static const char *shapenames[] = { "island", "attached", "full" };
/* The shelf's outline: none, lit from above, the text's colour or the accent. */
enum { EdgeOff, EdgeLight, EdgeLine, EdgeAccent };
static const char *edgenames[]  = { "off", "light", "line", "accent" };

/* The shelf's corners in units, on one thick across: percent of a half circle,
 * or below 0 the style's own. */
static inline double
cornerradius(int percent, int style, int thick)
{
	double r = percent < 0 ? round((thick + 2 * shelfinset) * (style == StyleFrosted ? frostround : 0.2))
		: thick / 2.0 * percent / 100;

	return r > thick / 2.0 ? thick / 2.0 : r;
}

/* The outline: the one set, or below 0 the style's own. */
static inline int
edgekind(int set, int style)
{
	return set >= 0 ? set : style == StyleFrosted ? EdgeLight : style == StyleSolid ? EdgeLine : EdgeOff;
}

/* And how strong, in percent: the one set, or what suits the outline. */
static inline int
edgestrength(int set, int kind, int kindset)
{
	return set >= 0 ? set : kind == EdgeAccent ? 100 : kind == EdgeLight ? 50 : kindset >= 0 ? 30 : solidedge;
}
