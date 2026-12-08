/* devos-network: Omarchy's network panel (shell/plugins/panels/network). */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as Omarchy's panels use */
static const int width       = 380;  /* Style.space(380), the card's whole width */
static const int barheight   = 26;   /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;    /* between the bar and the card, as the Python panels */
static const int edge        = 8;    /* how close the card comes to the screen's sides */
static const int listmax     = 252;  /* the network list scrolls past this */
static const int phrasems    = 2800; /* how long each connection phrase shows */
static const int tooltipms   = 400;  /* hover before a tooltip shows */

/* ConnectionPhrase: what the hero says while the link is fine */
static const char *phrases[] = {
	"Wiring bits", "Handling packets", "Sorting frames", "Hauling bytes",
	"Routing crumbs", "Counting collisions", "Bending light",
};

/* the DNS pills, and their order; the "cn" region's are DHCP, AliDNS, Custom */
static const char *dnsproviders[] = { "DHCP", "Cloudflare", "Google", "Custom" };
