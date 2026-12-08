/* devos-bluetooth: Omarchy's Bluetooth panel (shell/plugins/panels/bluetooth). */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as Omarchy's panels use */
static const int width       = 380;  /* Style.space(380), the card's whole width */
static const int listmax     = 400;  /* the paired and available list scrolls past this */
static const int barheight   = 26;   /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the other panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int phrasems    = 2800; /* how long each phrase shows */
static const int tooltipms   = 400;  /* hover before a tooltip shows */
static const int pendingms   = 20000;/* an action that hasn't ended by then is forgotten */

/* bluetooth.phrase1..8 */
static const char *phrases[] = {
	"Untangling wires", "Streaming vikings", "Pairing mysteries", "Herding headsets",
	"Taming radios", "Summoning speakers", "Wrangling codecs", "Polishing packets",
};
