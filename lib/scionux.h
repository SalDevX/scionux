/*
 * libscionux: what the session's programs share, so a fix in one reaches all.
 * Linked statically into each (lib/libscionux.a).
 *
 * Two halves, kept apart on purpose:
 *   - theme, time and drawing know nothing of X: they work on numbers and on
 *     a cairo context, so a Wayland backend could use them as they are;
 *   - the X11 part (dv_x*) is the only one that includes Xlib, and the
 *     Wayland part (dv_w*, wl.c) the only one that includes Wayland's headers.
 * The X11 half is declared only when the program has included Xlib first.
 */
#ifndef SXN_H
#define SXN_H

#include <time.h>
#include <cairo.h>
#include <pango/pangocairo.h>

/* C++ programs (moon/) call it as C. */
#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ theme */

/* The current theme's colours, 0 to 1. Each starts at the scionux theme's, so a
 * missing file or key leaves a usable colour. */
typedef struct {
	double bg[3];       /* background, or color0 */
	double fg[3];       /* foreground, or color7 */
	double accent[3];   /* accent, or color4 */
	double urgent[3];   /* red, or color1 */
	double muted[3];    /* muted, or color8 */
	double selection[3];/* selection */
	double mark[3];      /* a second hue beside the accent: icon_mark, else magenta */
} DvTheme;

/* The theme's folder: ~/.local/state/scionux/current/theme, a link
 * sxn-theme keeps at the current one. */
const char *dv_themedir(void);

/* Sets t to the scionux theme's colours. */
void dv_themedefaults(DvTheme *t);

/* Reads the current theme's colors.toml over t, keeping what it doesn't
 * name; a named key (background) wins over its terminal colour (color0).
 * Returns 0 if there was no file. Cheap enough to call each time something
 * shows, so a new theme shows at once. */
int dv_themeload(DvTheme *t);

/* ---------------------------------------------------------------- color.c */

/* sRGB's curve, each way, and OKLab (lightness 0 to 1, then two axes of
 * colour), where equal steps look equal. dv_fromlab clamps what the screen
 * can't show and returns 0 when it had to. */
double dv_tolinear(double v);
double dv_fromlinear(double v);
void dv_tolab(const double rgb[3], double lab[3]);
int dv_fromlab(const double lab[3], double rgb[3]);

/* "#rrggbb" into rgb; returns 0, and leaves rgb, if s isn't one. */
int dv_parsehex(const char *s, double rgb[3]);

/* The contrast between two colours, 1 to 21, as WCAG counts it. */
double dv_contrast(const double a[3], const double b[3]);

/* c made lighter or darker, whichever is nearer, its hue kept, until its contrast with ground is
 * at least ratio (or as near as the screen has); c itself when it is. */
void dv_readable(const double c[3], const double ground[3], double ratio, double out[3]);

/* ------------------------------------------------------------------- time */

/* Milliseconds since t, on the monotonic clock (negative if t is ahead). */
double dv_since(const struct timespec *t);

/* Sets t to ms from now. */
void dv_later(struct timespec *t, int ms);

/* The easings, p from 0 to 1: out-cubic, and ease-out, the cubic bezier
 * (0.23, 1, 0.32, 1) the panels and notifications move on. */
double dv_outcubic(double p);
double dv_easeout(double p);

/* ---------------------------------------------------------------- drawing */

/* The session's size: the display panel's text size in px (SXN_TEXTSIZE,
 * which sxn-dwm-session exports from ~/.local/state/scionux/text-size at
 * login) over 12, the size everything is drawn for; 1 when unset or out of 9 to 20. dv_px scales a
 * size in pixels by it, rounded, as dwm's config.h scales its barheight. */
int dv_textsize(void);
int dv_px(int px);

/* Sets the source to colour c at alpha a. */
void dv_rgba(cairo_t *cr, const double c[3], double a);

/* A rounded rectangle's path; the radius shrinks to fit a small one. */
void dv_roundrect(cairo_t *cr, double x, double y, double w, double h, double r);

/* Softens an image in place, ARGB32 bytes as cairo keeps them: a box blur
 * of radius r across, then down. Cheap on a small copy, which is how the lock
 * and Mission Control use it (shrink, blur a few times, stretch back). */
void dv_boxblur(unsigned char *data, int w, int h, int stride, int r);

/* How wide the blur is at an amount from 1 to DV_MAXBLUR: its standard
 * deviation in pixels, as measured across an edge on picom's dual Kawase at
 * that strength, so what a program blurs itself looks like picom's
 * (sxn-blur). */
#define DV_MAXBLUR 20
double dv_blurwidth(int amount);

/* An image w by h in the units drawn in, k times that in pixels (cairo's
 * device scale): a program's own picture for a surface at scale k (dv_wscale,
 * or dv_xscale's fractional one) stays as sharp as the surface. k 1 is a
 * plain image. */
cairo_surface_t *dv_scaledimage(cairo_format_t format, int w, int h, double k);

/* units at scale k in pixels, rounded up, so nothing drawn to the edge is
 * cut: a window's or a buffer's size. */
int dv_pixels(double units, double k);

/* The point x, y (either may be NULL) moved onto the nearest pixel's corner
 * of what cr draws into (its device scale included, which
 * cairo_user_to_device leaves out), so an edge drawn there stays sharp at a
 * fractional scale; with no scale or transform, round() itself. */
void dv_snap(cairo_t *cr, double *x, double *y);

/* A layout of text in font at px pixels and weight (PANGO_WEIGHT_*).
 * g_object_unref() it when done. If cr's font options turn metric hinting
 * off, its glyphs keep fractional places, as Qt sets text. */
PangoLayout *dv_text(cairo_t *cr, const char *font, const char *text, int px, int weight);

/* --------------------------------------------------------------- controls */

/* The panels' style: text sizes, spacing and the controls' fills and
 * borders, with this session's corner radius: picom's, as the menu and notify use. */
enum { DV_CAPTION = 10, DV_BODYSMALL = 11, DV_BODY = 12, DV_SUBTITLE = 13,
       DV_TITLE = 14, DV_HEADING = 16, DV_DISPLAY = 24 };            /* text sizes */
enum { DV_RADIUS = 10, DV_SM = 4, DV_PADX = 10, DV_PADY = 6, DV_GAP = 8,
       DV_ROWPADX = 12, DV_LABELGAP = 4, DV_CONTROLH = 28,
       DV_POPUPPAD = 14, DV_POPUPBORDER = 2 };                         /* spacing */
#define DV_FILLIDLE   0.04 /* idle */
#define DV_FILLHOT    0.08 /* hover-cursor: the pointer or the keyboard cursor */
#define DV_FILLCHOSEN 0.18 /* selected */
#define DV_LINEIDLE   0.40 /* idle; selected has no border */
#define DV_LINEHOT    0.25

/* A control's state, or'ed: DV_HOT is under the pointer or the keyboard
 * cursor, DV_CHOSEN the current or selected one (a button also bolds its
 * text), DV_ACTIVE a button's fill without the bold, DV_BORDERED a border
 * when idle, DV_FOCUS a text field taking keys. */
enum { DV_HOT = 1, DV_CHOSEN = 2, DV_ACTIVE = 4, DV_BORDERED = 8, DV_DISABLED = 16, DV_FOCUS = 32,
       DV_OUTLINED = 64 };
enum { DV_LEFT, DV_CENTER, DV_RIGHT };

typedef struct { double x, y, w, h; } DvRect;
int dv_in(DvRect r, double x, double y);

/* Qt.darker: colour c with its value divided by factor. */
void dv_darker(cairo_t *cr, const double c[3], double factor, double alpha);

/* A rounded box in colour c: fill and a 1px border inside it at the given
 * alphas (0 for none). */
void dv_box(cairo_t *cr, DvRect r, double radius, const double c[3], double fill, double line);

/* A list row or similar in its state (DV_HOT, DV_CHOSEN,
 * DV_BORDERED); nothing when idle and borderless. */
void dv_surface(cairo_t *cr, DvRect r, const double c[3], int state);

/* Text: its width, a line's height at px, and one line drawn at x, y (its
 * top), aligned on x, cut with an ellipsis past maxw if maxw > 0. dv_label
 * uses the source already set and returns the width drawn. */
double dv_textwidth(cairo_t *cr, const char *font, const char *text, int px, int weight);
double dv_textheight(cairo_t *cr, const char *font, int px);
double dv_label(cairo_t *cr, const char *font, const char *text, int px, int weight,
                double x, double y, double maxw, int align);

/* PanelSectionHeader: small bold caps in the dimmed foreground. Returns its
 * height; with text NULL it only measures. */
double dv_header(cairo_t *cr, const DvTheme *t, const char *font, const char *text, double x, double y);

/* PanelSeparator: a 1px line. */
void dv_separator(cairo_t *cr, const DvTheme *t, double x, double y, double w);

/* Button: text centred in r. dv_buttonheight is its height for text at px
 * with padh above and below. */
double dv_buttonheight(cairo_t *cr, const char *font, int px, double padh);
void dv_button(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, const char *text, int px, int state);
/* Button with iconText: a glyph at glyphpx, controlGap (8) before the text,
 * the two centred together; its height for those sizes with padh. */
double dv_glyphbuttonheight(cairo_t *cr, const char *font, int glyphpx, int px, double padh);
void dv_glyphbutton(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, const char *glyph, int glyphpx,
                    const char *text, int px, int state);

/* A slider: a 4px track at the selected fill, filled in the foreground
 * to progress (0 to 1), and a 14px knob ringed in the background, 15%
 * larger when hot; the track is inset half a knob each side. Its height is
 * DV_SLIDERH; dv_sliderat is the progress at x. */
#define DV_SLIDERH 22
void dv_slider(cairo_t *cr, const DvTheme *t, DvRect r, double progress, int hot);
double dv_sliderat(DvRect r, double x);
/* dv_slider with ticks notches, evenly spaced from end to end, cut across
 * the track (macOS's stops). */
void dv_sliderticks(cairo_t *cr, const DvTheme *t, DvRect r, double progress, int hot, int ticks);

/* An icon button: a glyph at px in a square dv_iconbuttonsize(px) wide,
 * filled under the pointer; DV_OUTLINED lights it with an accent outline and
 * glyph instead, as the agents panel's are. */
double dv_iconbuttonsize(int px);
void dv_iconbutton(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, const char *glyph, int px, int state);

/* A panel's hero: its glyph at display size, its title, and a line of
 * small bold caps under it (meta, may be NULL or empty), beside trailing
 * controls trailw by trailh that the caller draws at the right. The title
 * starts at the same place in every panel, whatever the glyph's width.
 * glyphc and metac are colours (metac NULL for the dimmed foreground), with
 * their alphas. Returns its height; with draw 0 it only measures. */
double dv_hero(cairo_t *cr, const DvTheme *t, const char *font, double x, double y, double w,
               const char *glyph, const double glyphc[3], double glyphalpha, const char *title,
               const char *meta, const double metac[3], double metaalpha, double trailw, double trailh, int draw);

/* A meter: a rounded track w long and h thick (4 at the panels' sizes) filled
 * to value (0 to 1), in the urgent colour when alarming. */
void dv_meter(cairo_t *cr, const DvTheme *t, double x, double y, double w, double h, double value, int alarming);

/* A switch: the track trackh high (22 by default) with pad around it for
 * the cursor ring; on runs 0 (off) to 1 (on), so it can slide between. */
void dv_switchsize(double trackh, double pad, double *w, double *h);
void dv_switch(cairo_t *cr, const DvTheme *t, double x, double y, double trackh, double pad, double on, int state);

/* A text field: text, or the placeholder when empty, with padw at the sides; a
 * caret when DV_FOCUS. masked draws the text as dots. */
double dv_fieldheight(cairo_t *cr, const char *font, double padh);
void dv_field(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, double padw,
              const char *text, const char *placeholder, int masked, int state);
/* dv_field with its own padding each side: room
 * for a button inside the field's right end. */
void dv_fieldpad(cairo_t *cr, const DvTheme *t, const char *font, DvRect r, double padl, double padr,
                 const char *text, const char *placeholder, int masked, int state);

/* A tooltip: text in a box whose top is at y, centred on x, kept between
 * minx and maxx; a line in the text for each newline. dv_tooltipheight is
 * the box's height. */
void dv_tooltip(cairo_t *cr, const DvTheme *t, const char *font, const char *text, double x, double y,
                double minx, double maxx);
double dv_tooltipheight(cairo_t *cr, const char *font, const char *text);

/* ------------------------------------------------------------------ icons */

/* Finds the icon theme GTK apps use (GTK's settings, then Xfce's) and the
 * themes it inherits, hicolor last. ownicons, if not NULL, is a folder of a
 * program's own <name>.svg drawings, looked at before any theme. Call once.
 * Programs using icons link librsvg. */
void dv_iconsetup(const char *ownicons);

/* The icon called name, drawn px square, picked as if for want pixels (the
 * theme's silhouettes are drawn at small sizes; a small PNG is passed over
 * for a larger one when px is large). name may be a path or file:// URI.
 * NULL if there's none. */
cairo_surface_t *dv_icon(const char *name, int want, int px);

/* An SVG or PNG file drawn px square: fitted inside, or with crop, filling
 * the square and cut to it. NULL if it can't be read. */
cairo_surface_t *dv_iconfile(const char *path, int px, int crop);

/* A picture w by h drawn px square, fitted or with crop filled, as
 * dv_iconfile draws files. */
cairo_surface_t *dv_square(cairo_surface_t *src, int w, int h, int px, int crop);

/* The scale icons are drawn at: dv_icon, dv_iconfile and dv_square make
 * pictures k times px in pixels (rounded), with the device scale that draws
 * them at px as before. dv_wopen sets it to the largest output's; on X a
 * program sets it to dv_xscale's, else it stays 1. */
void dv_iconscale(double k);
extern double dv_iconk;

/* Whether an icon is all one colour, like Gruvbox's silhouettes, so it can
 * be drawn in the theme's own. */
int dv_iconmono(cairo_surface_t *s);

/* Repaints an icon (an ARGB32 picture) in the theme's colours, in place: its
 * dark parts deep, its middle the accent, its light parts near the text's
 * colour, and the parts of another hue than most of it in the theme's second
 * one, so a two-colour logo still reads. One colour becomes the accent. */
void dv_icontheme(cairo_surface_t *s, const DvTheme *t);

/* ------------------------------------------------------------------- app.c */

/* The name of the app a window belongs to, by its WM_CLASS (either part may
 * be NULL): its desktop file's, in the user's language, else the class with
 * a capital. Reads every desktop file the first time. Needs gio-unix-2.0. */
void dv_appname(const char *instance, const char *class_, char *out, size_t size);

/* ----------------------------------------------------------------- image.c */

/* A JPEG, WebP or PNG file, by its first bytes; a JPEG at the smallest of
 * libjpeg's scales that still covers minw x minh. NULL if it can't be read.
 * Needs libjpeg and libwebp. */
cairo_surface_t *dv_image(const char *path, int minw, int minh);

/* ------------------------------------------------------------- wallpaper.c */

/* The folder of the wallpaper's copies, one at each display's size
 * (sxn-display --wallpaper): a program follows it with inotify, each copy
 * being moved onto its name. */
const char *dv_walldir(void);

/* The copy w by h pixels, RGB24, mapped rather than read; w or h 0 is
 * whichever there is, and picture, unless NULL, the file it must have been
 * made from. NULL when there is none. */
cairo_surface_t *dv_wallcopy(int w, int h, const char *picture);

/* Up to max colours the picture (RGB24 or ARGB32) is made of, unlike one
 * another, its largest and most vivid first; returns how many. Quick on a
 * picture a few hundred pixels wide: shrink a large one first. */
int dv_swatches(cairo_surface_t *s, double rgb[][3], int max);

/* ---------------------------------------------------------------- models.c */

/* sxn-models' catalogs (models/catalog, models/colab/catalog): a line a
 * model, tab-separated: its name, kind (text or speech), file, url, size in
 * GiB, what it's for and a last column, the memory it takes here or the GPU
 * it needs on Colab; # starts a comment. dv_catalog reads up to max entries
 * and returns how many; dv_modeltitle makes a name a title, qwen3.5-35b-a3b
 * "Qwen3.5 35B A3B". */
typedef struct {
	char name[48], kind[8], file[128], about[96], last[16];
	double gib;
} DvModelEntry;
int dv_catalog(const char *path, DvModelEntry *out, int max);
void dv_modeltitle(const char *name, char *out, size_t size);

/* ------------------------------------------------------------------ moon.c */

/* The moon. dv_moonphase: its phase at ms (Unix milliseconds) from the mean
 * month, within about half a day: 0 new, 0.25 first quarter, 0.5 full, 0.75
 * last quarter. dv_moonquarter: the true time of the first of those four at
 * or after ms (Meeus' algorithm, to a minute), and which it is in *quarter
 * (0 to 3). dv_moon: the moon at a phase on a disc of radius r centred on
 * x, y, the dark part faint. */
double dv_moonphase(long long ms);
long long dv_moonquarter(long long ms, int *quarter);
void dv_moon(cairo_t *cr, double x, double y, double r, double phase, const double rgb[3]);

/* ----------------------------------------------------------------- astro.c */
/* Where the sky's bodies are, after Meeus' Astronomical Algorithms (2nd
 * edition). Angles in degrees, distances in km. Times are Julian days:
 * dv_jd from Unix milliseconds (universal time), dv_jde in dynamical time,
 * which the orbits run on (dv_deltat, the difference in seconds: 69 these
 * years).
 * dv_moonpos: the Moon's apparent place (chapter 47, to about 10"), and
 * dv_sunpos the Sun's (25, about 0.01°): ecliptic longitude and latitude
 * of date, distance, right ascension and declination. dv_nutation: in
 * longitude and obliquity (22, half an arcsecond).
 * dv_moonlook: how the Moon looks from the Earth's centre. dv_sidereal:
 * Greenwich's mean sidereal time; dv_horizon: a place in the sky seen from
 * lat, lon (east positive): azimuth from north through east, altitude, and
 * the parallactic angle q (the zenith's position angle there; any may be
 * NULL). dv_moonalt: the Moon's altitude from there, its parallax taken off.
 * dv_moonrise: the first rise and set in [from, to), Unix ms, 0 for none
 * (its upper limb on the horizon, refraction counted). dv_moonapsis: the
 * next perigee (*perigee 1) or apogee after ms, and how far. dv_eclipse:
 * the eclipse at a new or full moon at ms (dv_moonquarter's time), and its
 * magnitude. dv_galilean: Jupiter's four great moons, Io to Callisto (44);
 * dv_jupiter: Jupiter itself, to a few tenths of a degree. */
typedef struct {
	double lon, lat;    /* ecliptic, apparent */
	double dist;
	double ra, dec;
} DvBody;
typedef struct {
	double phase;       /* the elongation's share of a turn: 0 new, 0.25 first quarter, 0.5 full */
	double lit;         /* the lit share of the disc, 0 to 1 */
	double phaseangle;  /* Sun-Moon-Earth: 180 new, 0 full */
	double limb;        /* the bright limb's position angle, from north through east */
	double axis;        /* the Moon's north pole's position angle */
	double libl, libb;  /* optical libration: the selenographic place at the disc's centre */
	double radius;      /* apparent, from the Earth's centre */
	double dist;
} DvMoonLook;
enum { DV_NOECLIPSE, DV_PENUMBRAL, DV_PARTIALLUNAR, DV_TOTALLUNAR, DV_PARTIALSOLAR, DV_ANNULAR, DV_TOTALSOLAR };
typedef struct {
	double x, y;        /* from Jupiter's centre, west and north, in its equatorial radii */
	int front;          /* nearer than Jupiter */
} DvSatellite;
double dv_jd(long long ms);
double dv_jde(long long ms);
double dv_deltat(double jd);
void dv_nutation(double jde, double *dpsi, double *deps);
void dv_moonpos(double jde, DvBody *b);
void dv_sunpos(double jde, DvBody *b);
void dv_moonlook(double jde, DvMoonLook *m);
double dv_sidereal(double jd);
void dv_horizon(double jd, double ra, double dec, double lat, double lon, double *az, double *alt, double *q);
double dv_moonalt(long long ms, double lat, double lon);
void dv_moonrise(long long from, long long to, double lat, double lon, long long *rise, long long *set);
long long dv_moonapsis(long long ms, int *perigee, double *km);
int dv_eclipse(long long ms, double *mag);
void dv_galilean(double jde, DvSatellite s[4], double *dist);
void dv_jupiter(double jde, DvBody *b);

/* ----------------------------------------------------------------- media.c */

/* What's playing: the root's _SXN_MEDIA, or under Wayland the runtime
 * folder's media, which sxn-media's daemon writes from the MPRIS players
 * on the session bus (see media.c for the format). */
#define DV_MAXPLAYERS 16
enum { DV_MPLAYING = 1, DV_MPROXY = 2, DV_MNEXT = 4, DV_MPREV = 8, DV_MPLAY = 16, DV_MPAUSE = 32,
       DV_MTOGGLE = 64, DV_MMETA = 128 };
typedef struct {
	char key[128];           /* the bus name, org.mpris.MediaPlayer2.<name> */
	unsigned flags;
	char identity[128], desktop[128];
	char title[256], artist[256], album[256], art[1024];
} DvPlayer;
typedef struct {
	DvPlayer p[DV_MAXPLAYERS];
	int n, active;           /* active: an index into p, -1 none */
} DvMedia;
int dv_mediaparse(const char *text, DvMedia *m);
void dv_medialine(const DvPlayer *p, char *out, size_t size, const char *fallback);
/* The runtime folder's media, parsed (none when it isn't there). */
int dv_runmedia(DvMedia *m);

/* ------------------------------------------------------ the runtime folder */

/* What the root window's properties are on X, for a Wayland session, which
 * has no root window: small files in $XDG_RUNTIME_DIR/sxn-<display>/
 * (WAYLAND_DISPLAY's name), so a nested compositor has its own. (run.c) */

/* The folder, made if missing; NULL without XDG_RUNTIME_DIR. */
const char *dv_rundir(void);

/* Replaces the file name with data whole: a reader never sees half. */
int dv_runwrite(const char *name, const char *data, size_t len);

/* Reads it into buf, NUL-terminated; its length, or -1. */
int dv_runread(const char *name, char *buf, size_t size);

/* An inotify descriptor (non-blocking) following the folder, and, once it
 * is readable, whether name is among what changed (it reads them all). */
int dv_runwatch(void);
int dv_runchanged(int fd, const char *name);
/* The same for several names (at most 32): bit i set when names[i] changed. */
unsigned dv_runchanges(int fd, const char *const *names, int n);

/* The one copy running on a display, as dv_xselection is on X: a lock held
 * on <name>.lock while the descriptor returned stays open; -1 if another
 * copy holds it. */
int dv_runlock(const char *name);

/* Requests, as lines in a FIFO: dv_runfifo makes name and opens it for the
 * one program reading it (non-blocking; -1 on failure), dv_runsend writes
 * a line to it, failing (-1) when no one reads it. */
int dv_runfifo(const char *name);
int dv_runsend(const char *name, const char *line);

/* Keeping the dock out while a window about the look is open, whatever its
 * setting: dv_dockhold holds it until the program ends (nothing happens
 * without a dock). The dock opens dv_dockfifo, readable when that changes,
 * and asks dv_dockheld, which opens it afresh once nobody holds it. On X and
 * Wayland alike. */
void dv_dockhold(void);
int dv_dockfifo(void);
int dv_dockheld(int *fd);

/* ---------------------------------------------------------------- Wayland */

/* The Wayland half (wl.c), declared without Wayland's types: layer-shell
 * surfaces drawn with cairo into shared memory. */

typedef struct DvWl DvWl;
typedef struct DvWsurface DvWsurface;

/* zwlr_layer_shell_v1's layers and anchors, and its keyboard modes. */
enum { DV_WBACKGROUND, DV_WBOTTOM, DV_WTOP, DV_WOVERLAY };
enum { DV_WANCHORTOP = 1, DV_WANCHORBOTTOM = 2, DV_WANCHORLEFT = 4, DV_WANCHORRIGHT = 8 };
enum { DV_WKEYNONE, DV_WKEYEXCLUSIVE, DV_WKEYONDEMAND };

/* What the seat sends, for the surface it's on (keys for whichever has the
 * keyboard). Buttons are numbered as X's: 1 left, 2 middle, 3 right, 4 and 5
 * the wheel up and down, 6 and 7 sideways; keys come with X's keysym values
 * (XKB_KEY_* are XK_*) and their text. A key held repeats, at the
 * compositor's rate and delay. */
enum { DV_WENTER, DV_WLEAVE, DV_WMOTION, DV_WPRESS, DV_WRELEASE, DV_WKEY };
enum { DV_WSHIFT = 1, DV_WCTRL = 4, DV_WALT = 8, DV_WSUPER = 64 };   /* X's masks */
enum { DV_WCURSORDEFAULT, DV_WCURSORHAND, DV_WCURSORTEXT, DV_WCURSORMOVE, DV_WCURSORCROSS };
typedef struct {
	int type;
	DvWsurface *surface;
	double x, y;
	int button;
	unsigned int sym;
	char text[16];
	unsigned int mods;
} DvWinput;

/* Connects to the compositor; NULL without one, or with neither a layer
 * shell nor a session lock. */
DvWl *dv_wopen(void);
void dv_wclose(DvWl *wl);

/* Runs the connection from GLib's main loop (dv_xwatch's counterpart);
 * input goes to fn. Returns the source's id. dv_wflush sends what's pending
 * at once, for a program about to block. */
unsigned int dv_wwatch(DvWl *wl);
void dv_winput(DvWl *wl, void (*fn)(const DvWinput *e, void *data), void *data);
void dv_wflush(DvWl *wl);

/* Sends what's pending, waits up to timeout ms (-1 for ever) for the
 * compositor or one of more's descriptors, and runs what came. more's
 * revents are set (at most 8). Returns -1 once the compositor is gone. */
struct pollfd;
int dv_wpoll(DvWl *wl, struct pollfd *more, int nmore, int timeout);

/* A layer surface w by h (0 stretches between opposite anchors), on the
 * focused output. Nothing shows until it's committed (dv_wcommit), the
 * compositor answers with a configure, and a buffer is presented.
 * configure runs on each answer with the size to draw at, and with 0 by 0
 * when the compositor closed the surface (its output went away). */
DvWsurface *dv_wlayer(DvWl *wl, int layer, int anchor, int w, int h, const char *name,
                      void (*configure)(DvWsurface *s, int w, int h, void *data), void *data);
/* Asks for another size: it's drawn at once the compositor's configure
 * comes (after a dv_wcommit), not before. */
void dv_wsize(DvWsurface *s, int w, int h);
void dv_wmargin(DvWsurface *s, int top, int right, int bottom, int left);
/* -1: placed against the output's edge, ignoring the bar's zone. */
void dv_wexclusive(DvWsurface *s, int zone);
void dv_wkeyboard(DvWsurface *s, int mode);
/* Takes the surface out of input: clicks go through to what's below. */
void dv_wpassthrough(DvWsurface *s);
/* Only the n rectangles (x, y, w, h each) take input; on the next commit. */
void dv_wregion(DvWsurface *s, const int *rects, int n);
/* The pointer's shape over the surface (cursor-shape-v1): at once while the
 * pointer is over it, else from its next entry. */
void dv_wcursor(DvWsurface *s, int shape);
void dv_wcommit(DvWsurface *s);
int dv_wconfigured(DvWsurface *s);

/* A buffer of the configured size to draw the next frame into (its old
 * contents undefined), or NULL while there's none free; dv_wpresent puts it
 * on screen. */
cairo_surface_t *dv_wbuffer(DvWsurface *s);
void dv_wpresent(DvWsurface *s);
/* For a card on a surface over the whole output (a panel, which must see a
 * click outside it): the next buffer's rectangle x, y, w by h alone, to be
 * drawn at its own origin; the rest of the surface stays clear, and
 * dv_wpresent damages only this rectangle and the last one shown. */
cairo_surface_t *dv_wbufferpart(DvWsurface *s, int x, int y, int w, int h);
/* A panel's surface: the overlay layer over the whole output, the bar
 * included, holding the keyboard; committed, so configure comes next.
 * dv_wpanelhold lets the keyboard and pointer go (0), for a password
 * dialog, or takes them back (1), as the X grab and ungrab. */
DvWsurface *dv_wpanel(DvWl *wl, const char *name, void (*configure)(DvWsurface *s, int w, int h, void *data), void *data);
void dv_wpanelhold(DvWsurface *s, int hold);
void dv_wdestroy(DvWsurface *s);

/* Layers in a surface (subsurfaces), which the compositor's GPU puts together:
 * moving, scaling or fading one sends where it goes and draws nothing here.
 * dv_wsub makes one above those there are, taking no input; NULL when the
 * compositor can't (wl_subcompositor, viewporter, alpha-modifier). Its picture
 * is drawn in dv_wsubbuffer's pw by ph pixels (at no scale, old contents
 * undefined; NULL while both buffers are in use). dv_wsubplace puts the new
 * picture up, or the one there is, at x, y, w, h in its parent's units, at an
 * opacity; src is the part of the picture, in its pixels, that fills that
 * place (NULL for all of it), so a place between whole units is one a little
 * larger with the picture's clear edge in it. All of it shows at the parent's
 * next dv_wframe, at once. */
DvWsurface *dv_wsub(DvWsurface *parent);
cairo_surface_t *dv_wsubbuffer(DvWsurface *s, int pw, int ph);
void dv_wsubplace(DvWsurface *s, int x, int y, int w, int h, const double *src, double alpha);
void dv_wsubabove(DvWsurface *s, DvWsurface *below); /* below may be the parent */
/* A surface's own opacity, and that it covers all that's behind it (while its
 * opacity is 1), which the compositor then leaves out; on its next commit. */
void dv_walpha(DvWsurface *s, double alpha);
void dv_wopaque(DvWsurface *s);
/* Shows what was drawn and placed, as dv_wpresent does, and asks to be told
 * when the compositor has drawn it: dv_wready is 1 from then on, the time to
 * send the next frame. It isn't told while the output is off. */
void dv_wframe(DvWsurface *s);
int dv_wready(DvWsurface *s);

/* Waits for the compositor to answer everything sent so far, running what
 * it sends meanwhile. */
void dv_wroundtrip(DvWl *wl);

/* The outputs' sizes in the compositor's units, as a layer surface over
 * one is sized (the mode, turned, over the scale, 1.5 as well as 2), at most
 * max; their count.
 * Known once dv_wopen returns. */
int dv_woutputs(DvWl *wl, int *w, int *h, int max);

/* The scale a surface is drawn at, 1.5 as well as 2: its buffers are that
 * many pixels to its unit, which dv_wbuffer's cairo surface hides. A surface
 * that changes scale gets its configure again at the same size. */
double dv_wscale(DvWsurface *s);

/* The compositor's windows (ext-foreign-toplevel-list), in the order they
 * came: each one's identifier (stable while it lives; dwl's requests name
 * windows by it), app id and title. dv_wtoplevels starts following them
 * (0 when the compositor offers no list); changed runs after each window
 * comes, changes or goes. dv_wtoplevellist gives them as they stand, valid
 * until the next call or dispatch. */
typedef struct {
	char id[64], appid[256], title[256];
} DvWtoplevel;
int dv_wtoplevels(DvWl *wl, void (*changed)(void *data), void *data);
int dv_wtoplevellist(DvWl *wl, const DvWtoplevel **list);

/* The outputs' settings (wlr-output-management), for the display panel: each
 * one's name (eDP-1), maker, model and serial number, its mode among those it
 * offers (none listed on a virtual one), its place in the compositor's units,
 * its transform (wl_output's: 1 to 3 quarter turns counter-clockwise, 4 to 7
 * the same mirrored) and its scale. dv_wheads reads them and starts following
 * them (0 when the compositor doesn't offer it); changed runs after each
 * change, from whoever. dv_wheadlist gives them as they stand, valid until
 * the next call or dispatch. */
#define DV_MAXHEADS 16
typedef struct {
	int w, h, mhz, preferred;
} DvWmode;
typedef struct {
	char name[32], make[64], model[64], serial[64];
	int enabled, x, y, transform, mmw, mmh;
	double scale;
	DvWmode mode;
	const DvWmode *modes;
	int nmodes;
} DvWhead;
int dv_wheads(DvWl *wl, void (*changed)(void *data), void *data);
int dv_wheadlist(DvWl *wl, const DvWhead **list);
/* Asks for want's n outputs, by name, to be as they say, in one step; those
 * not among them stay as they are. done runs with the answer: 1 they are, 0
 * the compositor refused and nothing changed, -1 the outputs changed
 * meanwhile (read them and ask again). Returns 0, done never running, when
 * there's nothing to ask. */
int dv_wheadapply(DvWl *wl, const DvWhead *want, int n, void (*done)(int result, void *data), void *data);

/* A window's picture, kept up to date (ext-image-copy-capture of a toplevel,
 * named by its identifier from dv_wtoplevels): ready runs with each new
 * picture, the window's content at its own size, which stays valid until the
 * next one or dv_wcapturestop. NULL when the compositor can't, or doesn't
 * know the window. */
typedef struct DvWcapture DvWcapture;
DvWcapture *dv_wcapture(DvWl *wl, const char *id, void (*ready)(cairo_surface_t *pic, void *data), void *data);
void dv_wcapturestop(DvWcapture *c);
/* No new pictures while hold is on (a first one still comes), as during an
 * animation they would hold up; off, those changed meanwhile come. */
void dv_wcapturehold(DvWl *wl, int hold);

/* The session lock (ext-session-lock): dv_wlock asks for it and waits for
 * the answer; NULL if refused (another locker holds it) or not offered.
 * Locked, every output has a lock surface (and one plugged in later gets
 * one): configure runs for each with its size, as for a layer surface, and
 * each is drawn with dv_wbuffer and dv_wpresent; the keyboard goes to them.
 * dv_wlockheld turns 0 if the compositor ends the lock. dv_wunlock unlocks
 * and frees it. A locker that dies without unlocking leaves the session
 * locked, as the protocol means it to. */
typedef struct DvWlock DvWlock;
DvWlock *dv_wlock(DvWl *wl, void (*configure)(DvWsurface *s, int w, int h, void *data), void *data);
int dv_wlocksurfaces(DvWlock *l, DvWsurface ***surfaces);
int dv_wlockheld(DvWlock *l);
void dv_wunlock(DvWlock *l);

/* ------------------------------------------------------------------- X11 */

#ifdef _X11_XLIB_H_

/* A 32-bit visual where there is one, so windows can be see-through under a
 * compositor; else the screen's own. */
typedef struct {
	Visual *visual;
	int depth;
	Colormap cmap;
} DvVisual;

void dv_xvisual(Display *dpy, int screen, DvVisual *v);

/* An override-redirect window, unmapped, w by h at x, y in units at scale k
 * (1 for pixels), named and classed name, with type (an _NET_WM_WINDOW_TYPE_ suffix such as "NOTIFICATION")
 * if not NULL. Its background is clear. */
Window dv_xpopup(Display *dpy, int screen, const DvVisual *v, int x, int y, int w, int h, double k,
                 const char *name, const char *type);

/* Moves and sizes a window, in units at scale k. */
void dv_xplace(Display *dpy, Window win, int x, int y, int w, int h, double k);

/* A pointer event's place, in the window and on the root, from pixels to units at scale k:
 * first thing on each event, so the rest of a program knows only units. */
void dv_xunits(XEvent *ev, double k);

/* Takes the window out of input: clicks go through to what's below. */
void dv_xpassthrough(Display *dpy, Window win);

/* The <prefix>_S<screen> selection, held by the one copy running on a
 * display. dv_xowned says if some window holds it. */
Atom dv_xselection(Display *dpy, int screen, const char *prefix);
int dv_xowned(Display *dpy, Atom sel);

/* The session's scale on X: the root's _SXN_SCALE, one CARDINAL, the scale
 * in hundredths (150 for 1.5), which the login sets; 1 when it isn't set or
 * is out of 1 to 4. X has no scale of its own, so a program does what
 * Wayland's scaled buffers do: it lays out in units, makes its windows
 * dv_pixels(units, k) in size, draws on them through dv_xsurface (cairo's
 * device scale at k) and takes the pointer's events through dv_xunits. A program
 * that runs all session follows the property's PropertyNotify on the root. */
double dv_xscale(Display *dpy);

/* The scale went from was to now, and the program is about to start again:
 * the pointer's size it was given at login (XCURSOR_SIZE) goes with it, here
 * and in what it runs. */
void dv_xpointersize(double was, double now);

/* A cairo surface for drawable, w by h units at scale k: dv_pixels in size,
 * with device scale k, so it's drawn in units. dv_xresize gives it a new size
 * in units at the device scale it has; a new scale is
 * cairo_surface_set_device_scale, then dv_xresize. */
cairo_surface_t *dv_xsurface(Display *dpy, Drawable d, Visual *visual, int w, int h, double k);
void dv_xresize(cairo_surface_t *s, int w, int h);

/* The monitor the pointer is on, or the whole screen without Xinerama, in
 * units at scale k (1 for pixels); a size that isn't whole rounds up, so a
 * window over all of it leaves no edge. */
void dv_xmonitor(Display *dpy, int screen, double k, int *x, int *y, int *w, int *h);

/* Grabs the keyboard and pointer for win, retrying for a second (ten
 * while a key is held): another client may hold them a moment (a menu
 * closing, the key that ran us still down). pointermask 0 leaves the pointer alone. Returns which it got. */
enum { DV_GRABKEYBOARD = 1, DV_GRABPOINTER = 2 };
int dv_xgrab(Display *dpy, Window win, unsigned int pointermask, Cursor cursor);

/* Runs fn on each X event from GLib's main loop, so a program can wait on
 * D-Bus, children and X at once. Returns the GLib source id. */
unsigned int dv_xwatch(Display *dpy, void (*fn)(XEvent *ev, void *data), void *data);
/* the root's _SXN_MEDIA, read into m; returns the players' count */
int dv_xmedia(Display *dpy, Window root, DvMedia *m);
/* The volume, mute, brightness and keyboard light keys, run as dwm runs them
 * (dwm/config.h), for a program holding the keyboard, which dwm then doesn't
 * see. Call it first on each KeyPress; returns 1 when the key was one. */
int dv_xlevelkey(XKeyEvent *e);

#endif /* _X11_XLIB_H_ */

#ifdef __cplusplus
}
#endif

#endif /* SXN_H */
