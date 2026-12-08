/* devos-polkit: Omarchy's polkit dialog (shell/plugins/polkit/PolkitAgent.qml).
 * Sizes are Omarchy's at its scale of 1. */

static const char *font      = "JetBrainsMono Nerd Font"; /* Style.font.menuFamily */

static const int cardwidth   = 312;  /* 260 on a narrow screen */
static const int fieldheight = 42;
static const int padding     = 18;   /* Style.spacing.panelPadding */
static const int border      = 2;
static const int radius      = 10;   /* as picom rounds windows */
static const int glyphcolumn = 26;   /* the padlock's */
static const int glyphgap    = 14;
static const int textsize    = 18;   /* Style.font.iconLarge: field, dots and padlock */
static const int labelsize   = 12;   /* Style.font.body; 11 without a command line */
static const int smallsize   = 11;   /* Style.font.bodySmall */
static const int pillgap     = 10;   /* the label above the card, Cancel below */
static const int pillpad     = 12;

static const double scrimalpha       = 0.5;
static const double placeholderalpha = 0.36;
static const double programalpha     = 0.6;
static const double cancelalpha      = 0.72;
static const double hoveralpha       = 0.08;

static const int errorms     = 1200; /* "Wrong" and the red border */
static const int pointergate = 8;    /* px the pointer moves before Cancel shows */

/* The shake on a wrong password: offsets and the time to reach each. */
static const int shakeoffset[] = { -8, 8, 0 };
static const int shakems[]     = { 35, 50, 55 };

static const char *enterpassword = "Enter password";
static const char *checking      = "Checking...";
static const char *wrong         = "Wrong";
static const char *needed        = "Authentication is needed...";
