/* sxn-frame: moving colours round the focused window */

static const double turnsecs = 16;  /* a colour's way once round the window */
static const int fps         = 20;  /* enough for colours this slow */
static const int border      = 2;   /* the least thickness, in units: dwm's borderpx */
static const int radius      = 10;  /* picom's corner-radius */
