/* What sxn-intro's parts share (stage.c), and what tour.c gives the window. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>

#include "scionux.h"

#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))
#define GAP 10.0

extern const double ground[3], tile[3], light[3], blue[3], pale[3];
extern const char *sans, *mono;

/* The stage: the monitor in the window, in pixels, and pixels to a unit. */
extern int W, H;
extern double S;
extern int apple;                  /* a Mac's keyboard: Super is the Command key */

double clamp(double v);
double part(double t, double from, double len);      /* how far t is through len from from, 0 to 1 */
double inout(double p);
double settle(double p);
double lerp(double a, double b, double p);
double noise(unsigned n);

void makeglow(void);
void shine(cairo_t *cr, double x, double y, double r, double alpha);
double text(cairo_t *cr, const char *font, const char *s, double px, int weight, double spacing,
            double x, double y, double maxw, int centred, const double c[3], double alpha);
double keycap(cairo_t *cr, const char *s, double x, double y, double px, int down, double lit, double alpha, int draw);

/* The tour (tour.c): chapters 1 to tourpages(), after the welcome (0): dwm's
 * keys' tiles or Xfce's greeting. */
void tourbook(int xfce);                              /* which book: dwm's (0, the first) or Xfce's */
int tourpages(void);
extern int page;
void turn(int to, double t);
int touring(void);                                    /* a chapter shows, or one is sliding away */
double turning(double t, int *from);                  /* how far the turn is, 1 when done */
void drawpage(cairo_t *cr, int n, double t);
int pagetiles(int n, DvRect *r);                      /* its tiles, for the way out */
double stillfor(double t);                            /* seconds until something moves, 0 now */
DvRect tourline(void);                                /* what moves while it's still */
void tourahead(void);                                 /* reads the next chapter's pictures */
enum { STAY, LEAVE, LEAVEFORMAP };
int tourkey(XKeyEvent *e, KeySym sym, int press, double t);
void tourtry(const char *row, double t);              /* for --frame: shows this row */
