/* sxn-shortcuts: sizes in the session's units, all of them times base and the
 * text size, which Ctrl and plus or minus take to the next of zooms[]. */

static const char *font = "JetBrainsMono Nerd Font";

static const double base    = 1.3;
static const double zooms[] = { 0.8, 1, 1.2, 1.4, 1.6, 1.8 };

static const int cardwidth  = 1120;  /* times the text size, as far as the screen goes */
static const int cardheight = 800;
static const int screengap  = 24;    /* left round the card */
static const int border     = 2;
static const int radius     = 10;    /* the panels', and picom's corner-radius */
static const int pad        = 22;

static const int headerh    = 76;    /* what's typed, and the text size */
static const int footerh    = 48;    /* the keys that work here */
static const int sidebarw   = 290;   /* the categories */
static const int narrow     = 700;   /* a card narrower than this (at a large text size) has them smaller */
static const int narrowbarw = 236;

static const int searchsize = 26;
static const int labelsize  = 21;
static const int catsize    = 19;
static const int headsize   = 19;
static const int capsize    = 18;    /* on the keycaps */
static const int hintsize   = 16;
static const int aboutsize  = 19;    /* what the shortcut chosen does, under the list */

static const int cath       = 50;
static const int headh      = 54;
static const int rowh       = 60;
static const int caph       = 38;
static const int capminw    = 40;
static const int cappad     = 11;
static const int capgap     = 6;
static const int aboutpad   = 14;    /* above and below what's said there */
static const double aboutmost = 0.5;  /* of the height between header and footer; longer texts are cut */
static const int labelgap   = 28;    /* at least this between a label and its keys, or they go under it */

/* Contrast against what they're on (WCAG's ratio): text of any size, and
 * lines that mean something. A theme's colours are moved until they have it. */
static const double textcontrast = 7;
static const double dimcontrast  = 4.5;
static const double linecontrast = 3;

static const double scrimalpha   = 0.6;

/* The categories' glyphs, by the names tools/hotkeys-pdf gives them. */
static const struct { const char *name, *glyph; } glyphs[] = {
	{ "All",              "\U000f0572" },
	{ "Apps and tools",   "\U000f003b" },
	{ "Windows",          "\U000f05b2" },
	{ "Workspaces",       "\U000f0570" },
	{ "Layout",           "\U000f0bcc" },
	{ "Capture",          "\U000f0100" },
	{ "Copy and paste",   "\U000f0147" },
	{ "Sound and screen", "\U000f057e" },
	{ "Notifications",    "\U000f009a" },
	{ "System and look",  "\U000f0493" },
};

/* A key's name in the list, what its cap says (the Mac's symbol with it), and
 * other words it can be found by. */
static const struct { const char *name, *cap, *words; } caps[] = {
	{ "Super",  "⌘ Super",  "super command cmd" },
	{ "Shift",  "⇧ Shift",  "shift" },
	{ "Ctrl",   "⌃ Ctrl",   "ctrl control" },
	{ "Alt",    "⌥ Alt",    "alt option" },
	{ "Left",   "← Left",   "left arrow" },
	{ "Right",  "→ Right",  "right arrow" },
	{ "Up",     "↑ Up",     "up arrow" },
	{ "Down",   "↓ Down",   "down arrow" },
	{ "Return", "⏎ Return", "return enter" },
	{ "Tab",    "⇥ Tab",    "tab" },
	{ "Delete", "⌫ Delete", "delete backspace" },
	{ "Esc",    "Esc",      "esc escape" },
};
