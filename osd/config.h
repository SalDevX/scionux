/* devos-osd: Omarchy's on-screen display (shell/plugins/osd/Osd.qml) */

static const char *font = "JetBrainsMono Nerd Font";

/* Osd.qml's sizes, with Style's tokens at their defaults. */
static const int pad          = 16;   /* between the border and the content */
static const int gap          = 16;   /* between the glyph, the bar and the readout */
static const int messagegap   = 11;   /* between the glyph and a message: two thirds of gap */
static const int barwidth     = 142;
static const int barheight    = 6;
static const int maxmessage   = 190;  /* a message elides past this */
static const int maxmedia     = 325;  /* ...or this, for media */
static const int border       = 2;
static const int radius       = 10;   /* Style.cornerRadius; picom's corner-radius here */
static const int bottommargin = 67;   /* from the bottom of the screen */
static const int iconsize     = 28;   /* Style.font.displayLarge */
static const int textsize     = 14;   /* Style.font.title, bold */

static const double bgalpha    = 0.97;  /* the card's background */
static const double trackalpha = 0.45;  /* the bar's track, in the text colour */

static const int duration     = 1200; /* ms on screen, unless told otherwise */
static const int animation    = 140;  /* ms for the bar to reach a new value */

/* OsdModel.js's iconFor: the names scripts pass, and their glyphs. */
static const struct {
	const char *name;
	const char *glyph;
} icons[] = {
	{ "volume-muted",     "\U0000eee8" }, { "volume-mute",      "\U0000eee8" },
	{ "muted",            "\U0000eee8" }, { "mute",             "\U0000eee8" },
	{ "volume-low",       "\U0000f026" },
	{ "volume-medium",    "\U0000f027" },
	{ "volume-high",      "\U0000f028" }, { "volume",           "\U0000f028" },
	{ "microphone-muted", "\U000f036d" }, { "microphone-off",   "\U000f036d" },
	{ "mic-muted",        "\U000f036d" }, { "mic-off",          "\U000f036d" },
	{ "microphone",       "\U000f036c" }, { "mic",              "\U000f036c" },
	{ "keyboard",         "\U000f030c" },
	{ "brightness",       "\U000f0379" }, { "display",          "\U000f0379" },
	{ "touchpad",         "\U000f07f8" },
	{ "touch",            "\U000f0741" }, { "touchscreen",      "\U000f0741" },
	{ "reboot",           "\U000f0709" }, { "restart",          "\U000f0709" },
	{ "shutdown",         "\U000f0425" }, { "power",            "\U000f0425" },
	{ "poweroff",         "\U000f0425" },
	{ "logout",           "\U000f0343" }, { "sign-out",         "\U000f0343" },
	{ "leave",            "\U000f0343" },
	{ "media",            "\U000f075a" }, { "player",           "\U000f075a" },
	{ "media-source",     "\U000f075a" }, { "player-source",    "\U000f075a" },
	{ "media-play",       "\U000f040a" }, { "player-play",      "\U000f040a" },
	{ "media-pause",      "\U000f03e4" }, { "player-pause",     "\U000f03e4" },
	{ "media-next",       "\U000f04ad" }, { "player-next",      "\U000f04ad" },
	{ "media-previous",   "\U000f04ae" }, { "player-previous",  "\U000f04ae" },
};

/* The widest glyph a bar can carry: its column is that wide, so the bar
 * keeps its place as the glyph changes. */
static const char *widesticon = "\U0000f028";
