/* devos-power: Omarchy's power panel (shell/plugins/panels/power). */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as Omarchy's panels use */
static const int width       = 380;  /* Style.space(380), the card's whole width */
static const int barheight   = 26;   /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the other panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int phrasems    = 2800; /* how long each charging or draining phrase shows */
static const int refreshms   = 5000; /* the live draw is read this often while open */
static const int tooltipms   = 400;  /* hover before a tooltip shows */

/* power.chargingPhrase1..9 */
static const char *chargingphrases[] = {
	"Pumping power", "Injecting electrons", "Pouring juice", "Amassing watts", "Hoarding joules",
	"Sucking volts", "Topping reserves", "Soaking amps", "Inhaling kilowatts",
};

/* power.dischargingPhrase1..9 */
static const char *drainingphrases[] = {
	"Slurping power", "Spending joules", "Draining watts", "Burning electrons", "Sipping juice",
	"Spending coulombs", "Bleeding amps", "Guzzling volts", "Munching reserves",
};
