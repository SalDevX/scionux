/* devos-media: the media service and card. */

static const char *font    = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */
static const int contentw  = 320;  /* the card's content */
static const int artsize   = 64;   /* the album art's box */
#define barheight dv_px(26)   /* dwm's barheight: the card drops from below it */
static const int bargap    = 4;    /* between the bar and the card, as the panels */
static const int edge      = 8;    /* how close the card comes to the screen's sides */
static const int keepart   = 64;   /* pictures from the web kept in ~/.cache/devos/media */
