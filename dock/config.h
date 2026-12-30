/* sxn-dock settings: the dock's sizes and timings. */

static const int defaulticon    = 36;   /* an app's icon, until ~/.config/scionux/dock/size says otherwise */
static const int minicon        = 24;   /* the smallest and largest the settings panel offers */
static const int maxicon        = 64;
static const int shelfpadding   = 4;    /* room in the shelf over and under an icon, 0 to 20 */
static const int iconspacing    = 12;   /* between two icons, 0 to 32 */
static const int shelfgap       = 5;    /* from the shelf to the screen edge, 0 to 40 */
static const int iconlookup     = 24;   /* icons are picked from the theme's set for this size and scaled:
                                         * Gruvbox draws its silhouettes at 24 and under, as in your Xfce dock */
static const int tinticons      = 1;    /* draw one-colour icons, like those silhouettes, in the theme's text colour */
static const int shelfinset     = 2;    /* clear round the shelf, for its edge */
static const int iconmagnify    = 15;   /* an icon under the pointer grows by this many percent, 0 to 40 */
static const int shelfopacity   = 35;   /* Glass's and Frosted's: percent of the theme's background, until the panel sets another */
static const int blurdefault    = 12;   /* Frosted's amount, 1 to 20, until the panel sets another */
static const int framems        = 16;   /* ms between drawings while something in the dock moves */
static const int liveframe      = 40;   /* ms between looks at what is behind it, while that changes */
static const int slowframe      = 250;  /* and when only the moving frame or the rain does */
static const int compwait       = 1500; /* ms without a compositor before the dock draws for none */
static const double frosttint   = 0.7;  /* Frosted at an opacity of 100: the blur always shows through */
static const double frostround  = 0.3;  /* Frosted's corners, as a share of a slot (the others' are 0.2) */
static const double frostvivid  = 1.45; /* its wallpaper's colours, this much stronger: a blur alone looks grey */
static const double behindvivid = 1.15; /* and with the windows in it, which have strong ones of their own */
static const double iconcontrast = 3;   /* a picked icon colour is made lighter or darker until it has this */
static const int solidedge      = 12;   /* the solid style's edge: percent of the text colour, faint */
static const int zonestrip      = 10;   /* the way in while the dock is away, this deep */
static const double pulsealpha  = 0.7;  /* an app starting up pulses down to this */
static const int ringperiod     = 1600; /* ms for the ring on a playing app (_SXN_PLAYING) to go round */
static const int ringframe      = 33;   /* ms between its frames: 30 a second, only while one plays */

static const int hidedelay      = 150;  /* ms: long enough to cross from the edge to the icons */
static const int showtime       = 180;  /* ms to slide out */
static const int hidetime       = 156;  /* ms to slide away */
static const int launchtime     = 10000;/* ms an app may take to open its window */

/* The menus go through sxn-ui, which opens sxn-menu; the prompt is added to
 * menucmd. Apps with Terminal=true open in termcmd, their command after it. */
static const char *menucmd[]    = { "sxn-ui", "menu", NULL };
static const char *termcmd      = "sxn-ui term ''";
static const char *missioncmd   = "sxn-dashboard"; /* the dock's first button, as F3 */
static const char *launchercmd  = "sxn-ui run"; /* Super + Space over the app grid: dwm's dmenucmd */

/* The app grid, on the apps button and `sxn-dock apps`: the menu's
 * colours, the theme's
 * background half over the screen behind it. */
static const char *gridfont     = "JetBrainsMono Nerd Font";
static const int gridicon       = 56;   /* an app's icon */
static const int gridcolumns    = 7;    /* at most */
static const int gridrows       = 4;    /* on show before it scrolls */
static const double scrimalpha  = 0.5;

/* The settings panel (sxn-dock-settings), on the right button over the
 * dock anywhere but an app. */
static const int settingswidth  = 420;  /* the card's whole width */
static const int settingsgap    = 8;    /* between the dock and the card */
static const int settingsedge   = 8;    /* how close the card comes to the screen's sides */
static const int sizestep       = 4;    /* the size slider's step, from minicon to maxicon */
static const int minopacity     = 5;    /* the opacity slider's least and step */
static const int opacitystep    = 5;
#define settingsbar dv_px(26)           /* dwm's barheight: the card keeps below the bar */

/* Pinned until ~/.config/scionux/dock/pins says otherwise: files, the browser,
 * a terminal, the coding agent and the calculator. */
static const char *defaultpins[] = {
	"sxn-files.desktop",
	"brave-browser.desktop",
	"sxn-terminal.desktop",
	"sxn-agent.desktop",
	"sxn-calc.desktop",
};
