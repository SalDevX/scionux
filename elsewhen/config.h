/* devos-elsewhen: Omarchy's world clock (shell/plugins/panels/elsewhen). */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as Omarchy's panels use */
static const int contentw    = 340;  /* Style.space(340), the content's width */
static const int maxcontenth = 680;  /* past this the list scrolls */
static const int barheight   = 26;   /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the other panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int tooltipms   = 400;  /* hover before a tooltip shows */

/* A literal gold for the sun on the strip: several themes' "yellow" is not yellow. */
static const double daylightmarker[3] = { 0xe5 / 255.0, 0xc7 / 255.0, 0x36 / 255.0 };

/* The network: weather and place names from Open-Meteo, faces from GitHub. */
static const int weatherttl  = 20 * 60;  /* seconds a reading stays fresh */
static const int weatherpoll = 15 * 60;  /* how often it's checked while open */
static const int scrubhold   = 2500;     /* ms a scrubbed time stays after the pointer lets go */
