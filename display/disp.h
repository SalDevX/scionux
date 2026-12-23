/* What the display panel draws: the displays connected, the built-in one's
 * backlight, the night light, the text size and the session's scale on X, or each display's
 * scale under Wayland. A
 * backend fills it (xrr.c from XRandR on the real X server, wlr.c from the
 * Wayland compositor, demo.c invented) and calls dschanged() when it
 * changes. */

#define MAXDISP  8
#define MAXMODES 96

typedef struct {
	unsigned long id;   /* the X mode, for the backend */
	int w, h;
	double rate;
} DispMode;

typedef struct {
	char name[32];      /* XRandR's or the compositor's: eDP-1, HDMI-1 */
	char make[64], model[64];
	int builtin, enabled, primary;
	int x, y, w, h;     /* where it is, and its mode's size before rotation */
	double scale;       /* what it's drawn at, the mode's pixels to a unit; 0
	                       when it can't be set */
	double rate;
	int rotation;       /* quarter turns: 0 normal, 1 90°, 2 180°, 3 270° */
	int mmw, mmh;       /* its size in millimetres, 0 when unknown */
	int brightness;     /* percent, -1 when it can't be set */
	char mirrorof[32];  /* the display it shows a copy of, or "" */
	DispMode modes[MAXMODES];
	int nmodes;
} Disp;

/* the night light: no gammastep to run it; off; on, the period not known yet;
 * on, by day; on and warming the screen */
enum { NIGHT_NONE, NIGHT_OFF, NIGHT_ON, NIGHT_DAY, NIGHT_WARM };

typedef struct {
	Disp d[MAXDISP];
	int n;
	int textpx;         /* the text size, 9 to 20 (12 is 96 dpi), or 0 where
	                       the scale does that (Wayland) */
	int nomirror;       /* the backend can't show one display on another */
	int onescale;       /* X: one scale for the whole screen, whose places are
	                       in pixels; a display with one runs at its own
	                       resolution */
	int night;          /* NIGHT_* */
} Displays;

/* A display's place and size on the screen, as the layout arranges it. */
typedef struct {
	char name[32];
	int x, y, w, h;
} Rect;

typedef struct {
	int (*start)(void *dpy);         /* the X Display, or the library's DvWl */
	void (*event)(void *xevent);     /* each X event, for RandR's */
	void (*setbrightness)(const char *name, int percent);
	void (*settextsize)(int px);
	void (*setmode)(const char *name, unsigned long mode);
	void (*setrotation)(const char *name, int quarter);
	void (*setmirror)(int on);
	void (*setlayout)(const Rect *rects, int n);
	void (*setscale)(const char *name, double scale);
	void (*setnight)(int on);
} Backend;

extern Displays ds;
extern const Backend xrr, wlr, demo;

/* wlr.c: putting back what the panel set, at login (restore) and for the
 * whole session as displays come and go (keep) */
int restoredisplays(void *wl);
int keepdisplays(void *wl);

/* wallpaper.c: the wallpaper at each display's size, for dwl (--wallpaper) */
int wallpapers(const char *file);

/* night.c: the night light, for both real backends */
void nightstart(void);
void setnight(int on);

/* backlight.c */
int readint(const char *path);
void backlightfind(void);
int backlight(void);
char **backlightcommand(int percent);

/* the backend's news: a change, or an action's end (error NULL if it worked) */
void dschanged(void);
void dsdone(const char *error);

/* model.c: the modes to offer, names, and arranging */
#define MAXOPTS 8
typedef struct { int w, h; } Size;
typedef struct { int whole; double rate; } Refresh;

int resolutions(const Disp *d, Size *out);           /* ascending; none if only one */
void resolutionlabel(int w, int h, char *out, size_t size);
int refreshes(const Disp *d, Refresh *out);          /* none unless one is over 60 */
unsigned long modefor(const Disp *d, int w, int h, double rate); /* rate 0: nearest the current */
int scales(const Disp *d, double *out);              /* ascending; none if only one */
double scalefor(const Disp *d, int w, int h);        /* the one to use at another size */
void displaytitle(const Disp *d, char *out, size_t size);
void displayspecs(const Disp *d, char *out, size_t size);
Rect logicalrect(const Disp *d);
Size lookslike(const Disp *d);                        /* its size in units, as it's turned */
int layoutrects(Rect *out);                          /* the enabled, minus mirrors */
int sameplaces(const Rect *a, const Rect *b, int n);
int dropdisplay(Rect *rects, int n, const char *name, double x, double y, double snap);
void resizeplace(Rect *rects, int n, const char *name, int w, int h); /* the others make room */
int placedisplay(Rect *rects, int n, const char *name, char side); /* l, r, a(bove), b(elow) */
