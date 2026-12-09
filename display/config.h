/* devos-display: Omarchy's display panel (shell/plugins/panels/monitor). */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as Omarchy's panels use */
static const int width       = 380;  /* Style.space(380), the card's whole width, as the other panels */
static const int maxheight   = 860;  /* the content scrolls past this */
#define barheight   dv_px(26)   /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the other panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int tooltipms   = 400;  /* hover before a tooltip shows */
static const int brightnessms = 180; /* a drag sets the backlight this long after it stops */

/* the text size's stops, in px (12 is 96 dpi, Xft.dpi = 8 × px); the bar,
 * dwm's room for it and the panels follow it at the next login */
static const int textstops[] = { 9, 10, 11, 12, 13, 14, 15, 16, 18, 20 };
