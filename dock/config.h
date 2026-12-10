/* devos-dock settings: the dock's sizes and timings. */

static const int defaulticon    = 36;   /* an app's icon, until ~/.config/devos/dock/size says otherwise */
static const int minicon        = 24;   /* the smallest and largest the settings panel offers */
static const int maxicon        = 64;
static const int iconinset      = 6;    /* room around an icon in its slot */
static const int iconlookup     = 24;   /* icons are picked from the theme's set for this size and scaled:
                                         * Gruvbox draws its silhouettes at 24 and under, as in your Xfce dock */
static const int tinticons      = 1;    /* draw one-colour icons, like those silhouettes, in the theme's text colour */
static const int edgegap        = 3;    /* between the slots and the screen edge */
static const int shelfinset     = 2;    /* the shelf is this much slimmer than a slot, top and bottom */
static const int shelfpast      = 2;    /* and runs this far past the end slots */
static const double shelfalpha  = 0.35; /* the theme's background, see-through */
static const double solidedge   = 0.12; /* the solid style's edge: the text colour, faint */
static const double hoverscale  = 1.15; /* an icon under the pointer grows */
static const double pulsealpha  = 0.7;  /* an app starting up pulses down to this */
static const int ringperiod     = 1600; /* ms for the ring on a playing app (_DEVOS_PLAYING) to go round */
static const int ringframe      = 33;   /* ms between its frames: 30 a second, only while one plays */

static const int hidedelay      = 150;  /* ms: long enough to cross from the edge to the icons */
static const int showtime       = 180;  /* ms to slide out */
static const int hidetime       = 156;  /* ms to slide away */
static const int launchtime     = 10000;/* ms an app may take to open its window */

/* The menus go through devos-ui, which opens devos-menu; the prompt is added to
 * menucmd. Apps with Terminal=true open in termcmd, their command after it. */
static const char *menucmd[]    = { "devos-ui", "menu", NULL };
static const char *termcmd      = "devos-ui term ''";
static const char *missioncmd   = "devos-dashboard"; /* the dock's first button, as F3 */
static const char *launchercmd  = "devos-ui run"; /* Super + Space over the app grid: dwm's dmenucmd */

/* The app grid, on the apps button and `devos-dock apps`: the menu's
 * colours, the theme's
 * background half over the screen behind it. */
static const char *gridfont     = "JetBrainsMono Nerd Font";
static const int gridicon       = 56;   /* an app's icon */
static const int gridcolumns    = 7;    /* at most */
static const int gridrows       = 4;    /* on show before it scrolls */
static const double scrimalpha  = 0.5;

/* The settings panel (devos-dock-settings), on the right button over the
 * dock anywhere but an app. */
static const int settingswidth  = 340;  /* the card's whole width */
static const int settingsgap    = 8;    /* between the dock and the card */
static const int settingsedge   = 8;    /* how close the card comes to the screen's sides */
static const int sizestep       = 4;    /* the size slider's step, from minicon to maxicon */
#define settingsbar dv_px(26)           /* dwm's barheight: the card keeps below the bar */

/* Pinned until ~/.config/devos/dock/pins says otherwise: files, the browser,
 * a terminal, the coding agent and the calculator. */
static const char *defaultpins[] = {
	"devos-files.desktop",
	"brave-browser.desktop",
	"devos-terminal.desktop",
	"devos-agent.desktop",
	"devos-calc.desktop",
};
