/* sxn-calendar: the clock panel. */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */
static const int contentw    = 560;  /* the content's width */
#define barheight   dv_px(26)   /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the other panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int tooltipms   = 400;  /* hover before a tooltip shows */

/* the month grid */
static const int cellw = 52, cellh = 34, cellgap = 2, rowgap = 3, weekw = 32, gutter = 14;
static const double moonmark = 3.5; /* the radius of a phase's moon in a day's corner */
