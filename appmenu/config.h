/* sxn-appmenu: the focused app's menu. Sizes are in units. */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */
#define barheight   dv_px(26)   /* dwm's barheight: the card drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int minw = 240, maxw = 460;      /* the card's width, by what's in it */
static const double mosth    = 0.75; /* the most of the screen's height it takes; it scrolls past that */
static const int pad         = 6;    /* round the rows */
static const int rowh = 28, seph = 9, headh = 24;
static const int waitms      = 250;  /* how long it waits for the app's menu before it opens without */
