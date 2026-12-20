/* sxn-audio: the audio panel. */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */
static const int width       = 380;  /* the card's whole width */
static const int maxheight   = 900;  /* the content scrolls past this, or past the screen's room under the bar */
#define barheight   dv_px(26)   /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the other panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int tooltipms   = 400;  /* hover before a tooltip shows */
static const double step     = 0.05; /* a level: a key or a wheel notch */
static const double finestep = 0.01; /* with Alt or Shift, as Alt makes the volume keys' 1% */
static const double balstep  = 0.10; /* a balance, from -1 (left) to 1 (right) */
static const double finebal  = 0.02;
static const double detent   = 0.03; /* a balance dragged this near the middle stays there */
static const int meters      = 1;    /* live levels for the output and each app playing (the input's is always on) */
