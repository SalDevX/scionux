/* sxn-rain: digital rain over the wallpaper. Sizes are in units. */

static const int fps          = 12;    /* the rain falls a cell at a time: more isn't smoother */
static const int livefps      = 15;    /* a living wallpaper's: light that moves slowly */
static const int cellw        = 15, cellh = 19;
static const double fontsize  = 15;    /* px */
static const double slowest   = 4, fastest = 11;   /* cells a second */
static const int shortest     = 8, longest = 26;   /* a trail, in cells */
static const double rest      = 5;     /* the longest wait before a column's next drop, seconds */
static const double faintest  = 0.45;  /* a far drop's strength; the nearest have 1 */
static const double shade     = 0.75;  /* the dark edge round each glyph, so it reads on a bright picture */
static const double edge      = 2.6;   /* that edge's width, px */
static const double glow      = 0.7;   /* the glow round a glyph behind a blurred terminal, its strength */
static const double glowwidth = 0.6;   /* and its width, of a cell's */
static const double whiter    = 0.25;  /* the colours, this far toward white */
static const double flicker   = 0.012; /* the share of a trail's glyphs that change each frame */
static const int barh         = 26;    /* dwm's barheight: */
static const int behindbar    = 4;     /* the brightest behind the bar, of 12, so it reads */
static const char *const green = "#22e06a";
