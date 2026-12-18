/* sxn-mission: Mission Control. Sizes are the panels' where they have one
 * (radius, border, fonts, fills, the ease-out curve and its durations); the
 * layout is macOS's. */

static const char *font        = "JetBrainsMono Nerd Font"; /* the panels' font */

static const int radius        = 10;   /* picom's corner-radius: previews look like the windows */
static const int tileradius    = 8;    /* a workspace */
static const int border        = 2;    /* Style border: the hovered window, the workspace in view */
static const int ringgap       = 4;    /* the ring around a hovered window stands off it */

#define barheight     dv_px(26)   /* the top bar stays in view above */
static const int stripmargin   = 16;   /* above the workspaces */
static const double tilefrac   = 0.11; /* a workspace's height, as part of the screen's */
static const int tilegap       = 18;
static const int mintags       = 5;    /* workspaces there always are, as the bar's (bar/config.h) */
static const int tileclose     = 20;   /* the ✕ on the last workspace added */
static const int labelgap      = 6;
static const int labelsize     = 11;   /* DV_BODYSMALL: a workspace's number */
static const int margin        = 48;   /* around the windows */
static const int wingap        = 32;   /* between them */
static const double maxscale   = 0.86; /* a window is never shown larger than this */
static const double evening    = 3.0;  /* a small window grows up to this much beside a big one */
static const double evenpower  = 0.6;  /* how far toward the big one's size: 0 none, 1 all */
static const double minfrac    = 0.10; /* the minimized row's height */

static const int titlesize     = 12;   /* DV_BODY: the hovered window's title */
static const int pillh         = 26;
static const int pillpad       = 12;
static const int pillgap       = 10;   /* between a window and its title */
static const int pillmax       = 420;
static const int closesize     = 24;   /* the close button on a hovered window */
static const int textsize      = 14;

static const double scrimalpha = 0.40; /* the theme's background over the blurred wallpaper */
static const double dimalpha   = 0.45; /* over a minimized window */
static const double hoveralpha = 0.08; /* DV_FILLHOT */
static const double edgealpha  = 0.16; /* a workspace's outline */

static const int openms        = 250;  /* in, on the ease-out curve */
static const int closems       = 200;  /* and out */
static const int movems        = 250;  /* windows finding new places */
static const int leavems       = 150;  /* fading off onto a workspace picked */
static const int dragstart     = 8;    /* px the pointer moves before a press is a drag */
static const int blurshrink    = 16;   /* the wallpaper is blurred at this fraction, as the lock's */
static const int blurpasses    = 3;

/* Layout mode (E, or the button beside the workspaces): the workspace's zones,
 * which dwm's zones layout ([#]) tiles into. Trees: L is a zone; H<n> splits
 * side by side and V<n> stacked, the first part n thousandths, then the two
 * parts. Keys 1 to 9 pick these. */
static const struct { const char *name, *tree; } presets[] = {
	{ "Halves",          "H500 L L" },
	{ "Main and stack",  "H600 L V500 L L" },
	{ "Thirds",          "H333 L H500 L L" },
	{ "Centered",        "H250 L H667 L L" },
	{ "Grid",            "V500 H500 L L H500 L L" },
	{ "Main and three",  "H600 L V333 L V500 L L" },
	{ "Wide and two",    "V600 L H500 L L" },
	{ "Columns",         "H250 L H333 L H500 L L" },
	{ "One",             "L" },
};
static const char *defaulttree = "H600 L V500 L L"; /* a workspace not drawn yet: dwm's own fallback */
/* dwm's layouts[] (wm/dwm/config.h), by their place there: keep in step */
static const int zoneslayout   = 3;
static const struct { const char *name, *symbol; int index; const char *about; } builtins[] = {
	{ "Dwindle",  "[@]", 0, "Dwindle: the default, each new window taking half the space of the one before" },
	{ "Tile",     "[]=", 1, "Tile: dwm's main window on the left, the rest stacked on the right" },
	{ "Monocle",  "[M]", 2, "Monocle: one window at a time, filling the screen" },
	{ "Scrolling", "[S]", 4, "Scrolling: columns on a strip that runs past the screen's edges, the screen scrolling along it" },
	{ "Floating", "><>", 5, "Floating: windows stay where you put them" },
};
static const int zonegap       = 10;   /* dwm's gappx */
static const int chiph         = 36;   /* a preset's button */
static const int chipw         = 54;
static const int chipgap       = 8;
static const int toolgap       = 14;   /* between the workspaces and the presets */
static const int zonebtn       = 26;   /* split, stack and remove on a zone */
static const int divgrab       = 7;    /* px either side of a divider that take it */
static const double minratio   = 0.10; /* a divider stops this near an edge */
static const int editbtnw      = 132;  /* the Edit layout / Done button */
