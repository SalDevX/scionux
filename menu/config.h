/* devos-menu: the session's menus */

static const char *font = "JetBrainsMono Nerd Font";

/* The menu's sizes. */
static const int cardwidth   = 300;  /* --width changes it */
static const int padding     = 18;   /* the panels' padding */
static const int border      = 2;
static const int radius      = 10;   /* picom's corner-radius */
static const int headerheight = 34;  /* the search line */
static const int spacing     = 6;    /* between the search line and the rows */
static const int rowheight   = 50;
static const int detailrowheight = 58; /* a row with subtext under its label */
static const int rowspacing  = 3;
static const int iconwidth   = 36;   /* the glyph's column */
static const int iconsize    = 18;   /* the large icon size */
static const int textsize    = 16;   /* DV_HEADING: the search line and labels */
static const int detailsize  = 11;   /* DV_BODYSMALL */
static const int fadeheight  = 28;   /* the list fades out where it's scrolled */
static const int gapsout     = 5;    /* the card keeps this far from the screen's edges */
static const double maxlist  = 0.7;  /* of the screen's height, at most */
static const double peek     = 0.55; /* of a row, left showing at the fold */

/* The menu's colours: the theme's foreground and background, a scrim
 * of the background over the screen, and the row under the cursor tinted
 * with the foreground and its text in the accent. */
static const double scrimalpha       = 0.5;
static const double selectedalpha    = 0.08;
static const double placeholderalpha = 0.58;
static const double detailalpha      = 0.52;

/* The emoji picker (--grid). */
static const int gridwidth     = 400;
static const int gridheight    = 500;
static const int cellsize      = 44;  /* DV_DISPLAY + DV_GAP, at least 44 */
static const int cellglyphsize = 24;  /* DV_DISPLAY */
