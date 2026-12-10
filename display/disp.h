/* What the display panel draws: the displays connected, as XRandR sees
 * them, the built-in one's backlight, and the text size. A backend fills it
 * (xrr.c on the real X server, demo.c invented) and calls dschanged() when
 * it changes. */

#define MAXDISP  8
#define MAXMODES 96

typedef struct {
	unsigned long id;   /* the X mode, for the backend */
	int w, h;
	double rate;
} DispMode;

typedef struct {
	char name[32];      /* XRandR's: eDP-1, HDMI-1 */
	char make[16], model[64];
	int builtin, enabled, primary;
	int x, y, w, h;     /* where it is, and its mode's size before rotation */
	double rate;
	int rotation;       /* quarter turns: 0 normal, 1 90°, 2 180°, 3 270° */
	int mmw, mmh;       /* its size in millimetres, 0 when unknown */
	int brightness;     /* percent, -1 when it can't be set */
	char mirrorof[32];  /* the display it shows a copy of, or "" */
	DispMode modes[MAXMODES];
	int nmodes;
} Disp;

typedef struct {
	Disp d[MAXDISP];
	int n;
	int textpx;         /* the text size, 9 to 20 (12 is 96 dpi) */
} Displays;

/* A display's place and size on the screen, as the layout arranges it. */
typedef struct {
	char name[32];
	int x, y, w, h;
} Rect;

typedef struct {
	int (*start)(void *dpy);
	void (*event)(void *xevent);     /* each X event, for RandR's */
	void (*setbrightness)(const char *name, int percent);
	void (*settextsize)(int px);
	void (*setmode)(const char *name, unsigned long mode);
	void (*setrotation)(const char *name, int quarter);
	void (*setmirror)(int on);
	void (*setlayout)(const Rect *rects, int n);
} Backend;

extern Displays ds;
extern const Backend xrr, demo;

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
void displaytitle(const Disp *d, char *out, size_t size);
void displayspecs(const Disp *d, char *out, size_t size);
Rect logicalrect(const Disp *d);
int layoutrects(Rect *out);                          /* the enabled, minus mirrors */
int sameplaces(const Rect *a, const Rect *b, int n);
int dropdisplay(Rect *rects, int n, const char *name, double x, double y, double snap);
int placedisplay(Rect *rects, int n, const char *name, char side); /* l, r, a(bove), b(elow) */
