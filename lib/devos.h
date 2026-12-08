/*
 * libdevos: what the session's programs share, so a fix in one reaches all.
 * Linked statically into each (lib/libdevos.a).
 *
 * Two halves, kept apart on purpose:
 *   - theme, time and drawing know nothing of X: they work on numbers and on
 *     a cairo context, so a Wayland backend could use them as they are;
 *   - the X11 part (dv_x*) is the only one that includes Xlib.
 * The X11 half is declared only when the program has included Xlib first.
 */
#ifndef DEVOS_H
#define DEVOS_H

#include <time.h>
#include <cairo.h>
#include <pango/pangocairo.h>

/* ------------------------------------------------------------------ theme */

/* The current theme's colours, 0 to 1. Each starts at the devos theme's, so a
 * missing file or key leaves a usable colour. */
typedef struct {
	double bg[3];       /* background, or color0 */
	double fg[3];       /* foreground, or color7 */
	double accent[3];   /* accent, or color4 */
	double urgent[3];   /* red, or color1 */
	double muted[3];    /* muted, or color8 */
	double selection[3];/* selection */
} DvTheme;

/* The theme Omarchy's way: ~/.local/state/omarchy/current/theme, a link
 * devos-theme keeps at the current one. */
const char *dv_themedir(void);

/* Sets t to the devos theme's colours. */
void dv_themedefaults(DvTheme *t);

/* Reads the current theme's colors.toml over t, keeping what it doesn't
 * name; a named key (background) wins over its terminal colour (color0).
 * Returns 0 if there was no file. Cheap enough to call each time something
 * shows, so a new theme shows at once. */
int dv_themeload(DvTheme *t);

/* "#rrggbb" into rgb; returns 0, and leaves rgb, if s isn't one. */
int dv_parsehex(const char *s, double rgb[3]);

/* ------------------------------------------------------------------- time */

/* Milliseconds since t, on the monotonic clock (negative if t is ahead). */
double dv_since(const struct timespec *t);

/* Sets t to ms from now. */
void dv_later(struct timespec *t, int ms);

/* Omarchy's easings, p from 0 to 1: Easing.OutCubic, and Style.easeOut,
 * the cubic bezier (0.23, 1, 0.32, 1) its panels and toasts move on. */
double dv_outcubic(double p);
double dv_easeout(double p);

/* ---------------------------------------------------------------- drawing */

/* Sets the source to colour c at alpha a. */
void dv_rgba(cairo_t *cr, const double c[3], double a);

/* A rounded rectangle's path; the radius shrinks to fit a small one. */
void dv_roundrect(cairo_t *cr, double x, double y, double w, double h, double r);

/* Softens an image in place, ARGB32 bytes as cairo keeps them: a box blur
 * of radius r across, then down. Cheap on a small copy, which is how the lock
 * and Mission Control use it (shrink, blur a few times, stretch back). */
void dv_boxblur(unsigned char *data, int w, int h, int stride, int r);

/* A layout of text in font at px pixels and weight (PANGO_WEIGHT_*).
 * g_object_unref() it when done. */
PangoLayout *dv_text(cairo_t *cr, const char *font, const char *text, int px, int weight);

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

/* Whether an icon is all one colour, like Gruvbox's silhouettes, so it can
 * be drawn in the theme's own. */
int dv_iconmono(cairo_surface_t *s);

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

/* An override-redirect window, unmapped, w by h at x, y, named and classed
 * name, with type (an _NET_WM_WINDOW_TYPE_ suffix such as "NOTIFICATION")
 * if not NULL. Its background is clear. */
Window dv_xpopup(Display *dpy, int screen, const DvVisual *v, int x, int y, int w, int h,
                 const char *name, const char *type);

/* Takes the window out of input: clicks go through to what's below. */
void dv_xpassthrough(Display *dpy, Window win);

/* The <prefix>_S<screen> selection, held by the one copy running on a
 * display. dv_xowned says if some window holds it. */
Atom dv_xselection(Display *dpy, int screen, const char *prefix);
int dv_xowned(Display *dpy, Atom sel);

/* The monitor the pointer is on, or the whole screen without Xinerama. */
void dv_xmonitor(Display *dpy, int screen, int *x, int *y, int *w, int *h);

/* Grabs the keyboard and pointer for win, retrying for a second: another
 * client may hold them a moment (a menu closing, the key that ran us still
 * down). pointermask 0 leaves the pointer alone. Returns which it got. */
enum { DV_GRABKEYBOARD = 1, DV_GRABPOINTER = 2 };
int dv_xgrab(Display *dpy, Window win, unsigned int pointermask, Cursor cursor);

#endif /* _X11_XLIB_H_ */

#endif /* DEVOS_H */
