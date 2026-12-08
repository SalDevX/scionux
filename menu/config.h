/* devos-menu: Omarchy's select menu (shell/plugins/menu/Menu.qml) */

static const char *font = "JetBrainsMono Nerd Font";

/* Menu.qml's sizes, with Style's tokens at their defaults. */
static const int cardwidth   = 300;  /* --width changes it */
static const int padding     = 18;   /* Style.spacing.panelPadding */
static const int border      = 2;
static const int radius      = 10;   /* Style.cornerRadius; picom's corner-radius here */
static const int headerheight = 34;  /* the search line */
static const int spacing     = 6;    /* between the search line and the rows */
static const int rowheight   = 50;
static const int detailrowheight = 58; /* a row with subtext under its label */
static const int rowspacing  = 3;
static const int iconwidth   = 36;   /* the glyph's column */
static const int iconsize    = 18;   /* Style.font.iconLarge */
static const int textsize    = 16;   /* Style.font.heading: the search line and labels */
static const int detailsize  = 11;   /* Style.font.bodySmall */
static const int fadeheight  = 28;   /* the list fades out where it's scrolled */
static const int gapsout     = 5;    /* the card keeps this far from the screen's edges */
static const double maxlist  = 0.7;  /* of the screen's height, at most */
static const double peek     = 0.55; /* of a row, left showing at the fold */

/* Color.qml's menu colours: the theme's foreground and background, a scrim
 * of the background over the screen, and the row under the cursor tinted
 * with the foreground and its text in the accent. */
static const double scrimalpha       = 0.5;
static const double selectedalpha    = 0.08;
static const double placeholderalpha = 0.58;
static const double detailalpha      = 0.52;

/* The emoji picker (--grid; shell/plugins/emojis/Emojis.qml). */
static const int gridwidth     = 400;
static const int gridheight    = 500;
static const int cellsize      = 44;  /* Style.font.display + Style.spacing.md, at least 44 */
static const int cellglyphsize = 24;  /* Style.font.display */
