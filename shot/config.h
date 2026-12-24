/* sxn-shot: sizes, in the session's units, and timings. */

static const char *const font = "JetBrainsMono Nerd Font";  /* the panels' */
static const double dimness = 0.45;  /* how dark it is outside the box */
static const int repaintms = 200;   /* for the compositor to draw the screen without the menu that ran this */
static const int minbox     = 6;     /* a smaller drag is a slip */
static const int edgew      = 2;     /* the box's outline */

static const int barw       = 336;   /* Auto and Done, under the box */
static const int barh       = 44;
static const int bargap     = 10;

static const int beat       = 60;    /* ms between looks at the page, on X */
static const int wbeat      = 130;   /* under dwl, where each look runs grim */
static const int settlems   = 140;   /* after a turn of the wheel, before the first look */
static const int patience   = 1500;  /* ms a page may take to come to rest */
static const double restless = 0.15; /* the share of a page's rows that may change while it's at rest */
static const double stride  = 0.55;  /* how much of the page in view a step scrolls */
static const int maxclicks  = 12;    /* of the wheel in a step */
static const int blindmax   = 4;     /* boxes of emptiness before the page is taken to have ended */
static const int endtries   = 3;     /* steps that move nothing: the end, or a page still loading */

static const int lenspx     = 15;    /* the magnifier's pixels across, odd */
static const int lenscell   = 10;    /* and each one's size */
