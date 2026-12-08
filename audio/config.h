/* devos-audio: Omarchy's audio panel (shell/plugins/panels/audio). */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as Omarchy's panels use */
static const int width       = 380;  /* Style.space(380), the card's whole width */
static const int maxheight   = 560;  /* the content scrolls past this, as Omarchy's */
static const int barheight   = 26;   /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the other panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int tooltipms   = 400;  /* hover before a tooltip shows */
static const double step     = 0.05; /* a key or a wheel notch */
