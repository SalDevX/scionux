/* devos-notify: Omarchy's notifications (shell/plugins/notifications). Sizes
 * are Toast.qml's, Service.qml's and Layout.js's at Omarchy's scale of 1. */

static const char *font      = "JetBrainsMono Nerd Font"; /* Style.font.family */
static const char *textfont  = "Liberation Sans";         /* the title and body */

static const int width       = 380;  /* notificationWidth */
static const int minwidth    = 160;  /* a one-line card hugs its text, within these */
static const int maxwidth    = 560;
static const int radius      = 10;   /* Style.cornerRadius, as picom rounds windows */
static const int border      = 2;
static const int padx        = 12;
static const int pady        = 10;   /* 7 for a card without a body */
static const int padyshort   = 7;
static const int thumbsize   = 40;   /* the picture or letter */
static const int thumbgap    = 12;
static const int linegap     = 3;    /* between the title and the body */
static const int titlesize   = 14;   /* Style.font.title, bold */
static const int bodysize    = 14;
static const int lettersize  = 12;   /* Style.font.body */
static const int buttonsize  = 12;
static const int closesize   = 14;   /* Style.font.caption * 1.44 */
static const int buttonh     = 34;   /* controlHeight + 6 */

static const int gap         = 6;    /* between cards in an open deck */
static const int deckgap     = 11;   /* between decks */
static const int peek        = 10;   /* each card behind the front one drops */
static const double shrink   = 0.035;/* and the scale it loses */
static const int visible     = 3;    /* cards drawn in a shut deck */
static const double fade     = 0.55; /* opacity of the last one drawn */
static const int travel      = 24;   /* a card drops in from this far above */

static const int barheight   = 26;   /* the top bar, when it's on */
static const int gapsout     = 5;    /* Style.gapsOut: from the screen's edges */

static const int lowms       = 5000; /* low urgency's time on screen */
static const int normalms    = 8000; /* normal's; critical waits for you */
static const int maxms       = 30000;/* a sender may ask for up to this */
static const int arrivems    = 250;
static const int leavems     = 200;
static const int graceems    = 120;  /* the pointer leaving, before the deck shuts */
static const int heldms      = 30000;/* new cards wait this long at most for the pointer */
static const int historymax  = 100;  /* Store.js's HISTORY_LIMIT */
static const int retention   = 24 * 3600; /* s: history older than this isn't replayed */
static const int replaycount = 6;    /* cards `history` brings back */
static const int replayms    = 20000;/* Store.js's RESTORE_GRACE; critical still waits */
static const int keyidlems   = 10000;/* keyboard mode ends after this without a key */
static const int agesize     = 11;   /* Style.font.bodySmall: how long ago */
static const int hintsize    = 12;   /* Style.font.body, bold: a button's number key */

static const double fillalpha  = 0.04; /* Style.normalFillAlpha */
static const double hoveralpha = 0.08; /* Style.hoverFillAlpha */
