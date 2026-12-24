/* sxn-bar's settings; see sxn-bar.c. Sizes are pixels, times
 * milliseconds. Rebuild with make -C bar after changing them. Glyphs are
 * Nerd Font codepoints. */

/* The bar: 26 pixels, 8 pixels in from each side. The
 * height must match barheight in dwm/config.h, which keeps the space free.
 * The sizes below that aren't const are for text size 12: the bar
 * scales them by the display panel's text size at login (dv_px), as dwm
 * scales its barheight and the panels theirs. */
static int barheight  = 26;
static int sidemargin = 8;

/* Its look is the user's, from the Bar Settings panel (sxn-bar-settings:
 * the files style, text, opacity and blur in ~/.config/scionux/bar): Auto
 * (the default), Glass, Blur, Solid or Minimal, and the text Auto, Light or Dark.
 * Auto keeps the wallpaper when the text is readable on it and adds the
 * least backdrop that makes it so; readable is mincontrast against the
 * lightest and darkest 5% of the wallpaper behind the bar (WCAG's 4.5:1
 * for text). */
static const int glassopacity    = 62;    /* Glass's backdrop, percent, until the panel sets another */
static const int blurdefault     = 12;    /* Blur's amount, 1 to 20 (dv_blurwidth), until the panel sets another */
static const int barradius       = 10;    /* the corners when the panel says Round: picom's radius, as the panels' */
static const double mincontrast  = 4.5;
static const double solidedge    = 0.12;  /* Solid's bottom edge: the text colour, faint */

static const char *font     = "JetBrainsMono Nerd Font";
static int textsize   = 12;    /* the clock and labels */
static int glyphsize  = 13;    /* the icons */
static int iconslot   = 27;    /* each icon on the right and in the middle */
static int tagslot    = 20;    /* each workspace */
static int tagspacing = 1;
static const int mintags    = 5;     /* workspaces always shown (more if Mission Control added them: _SXN_WORKSPACES); others appear once they have windows */
static const double emptyalpha = 0.5;  /* a workspace without windows */

/* The menu button, at the far left: Scionux's mark (brand/mark.h), its
 * letters in the theme's text colour and its wedge in the logo's blue. */
static const double markheight = 10;           /* px, the letters' height */
static const double markwedge[3] = { 0.090, 0.576, 0.820 };   /* #1793d1 */

/* The layout in view, shown on the active workspace, by dwm's symbol. */
static const struct { const char *symbol, *glyph; } layoutglyphs[] = {
	{ "[@]", "\U000f14fb" }, /* tiling */
	{ "[]=", "\U000f14fb" },
	{ "[M]", "\U000f0293" }, /* monocle */
	{ "[#]", "\U000f056e" }, /* zones */
	{ "[S]", "\U000f056c" }, /* scrolling: a carousel */
	{ "><>", "\U000f0536" }, /* floating */
};

/* The clock: strftime(3) formats; the right button swaps them. The left
 * opens the calendar, the middle the world clock (sxn-bar-action). */
static const char *clockformat    = "%A %H:%M";
static const char *clockaltformat = "%-d %B W%V %Y";

/* Modules filled in by sxn-bar-status, by name, in order. Middle ones sit
 * just before the clock and show only while on (the world clock always is,
 * right beside it); right ones go after the tray. Clicks on them, and on
 * the menu button and clock, run sxn-bar-action <module> <button>. */
static const char *centermodules[] = { "silence", "awake", "elsewhen", "reminder", "recording" };
static const char *rightmodules[]  = { "agents", "bluetooth", "audio", "network", "display", "battery" };

/* What's playing (from sxn-media's daemon):
 * the play or pause glyph and "title · artist", left of the middle modules.
 * A longer label scrolls while it plays, at medialabelms per pixel of its
 * width (6 s at least for a pass). Left plays or pauses, middle skips, the
 * wheel goes back or on, right opens the card (sxn-bar-action media). */
static int medialabelw  = 180;
static const int medialabelms = 25;
static const char *mediaplay  = "\U000f040a";
static const char *mediapause = "\U000f03e4";

/* The tray: icons stay tucked behind a chevron until the pointer comes to it,
 * 0 shows them all the time. */
static const int traydrawer  = 1;
static int trayicon    = 16;
static const int traydelay   = 400; /* how long the drawer stays open once the pointer leaves it */
static const char *trayglyph = ""; /* the chevron */

static const char *statuscmd = "sxn-bar-status";
static const char *actioncmd = "sxn-bar-action";

/* The Bar Settings panel (sxn-bar-settings), which a right click on an
 * empty part of the bar opens under the pointer. */
static const int settingswidth = 470;  /* the card's whole width: five buttons with their labels */
static const int settingsgap   = 4;    /* between the bar and the card, as the other panels */
static const int settingsedge  = 8;    /* how close the card comes to the screen's sides */
