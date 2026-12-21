/* sxn-colab: the Colab panel. */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as every panel uses */
static const int width       = 380;   /* the card's whole width */
#define barheight   dv_px(26)    /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;     /* between the bar and the card */
static const int edge        = 8;     /* how close the card comes to the screen's sides */
static const int tooltipms   = 400;   /* hover before a tooltip shows */
static const int tickms      = 30000; /* the time running is redrawn this often */

/* Each GPU's memory, in GB as it's sold, by GPU_* */
static const int gpumemory[] = { 16, 24, 40, 80, 96 };

/* What a machine may go unused for before it's released, in minutes (0:
 * never), and how they're shown */
static const int idles[] = { 30, 60, 120, 0 };
static const char *idlelabels[] = { "30 min", "1 hour", "2 hours", "Never" };
