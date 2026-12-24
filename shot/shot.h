/* sxn-shot's parts: the state and its drawing (sxn-shot.c), and the two
 * displays (x.c, wayland.c). Boxes and points are in the display's own
 * measure: pixels on X, the compositor's units on Wayland. */
#include <cairo.h>
#include <stdint.h>

#include "scionux.h"

enum { Choosing, Scrolling };             /* phase */
enum { KeyCancel, KeyDone, KeyAuto, KeyLong, KeyAll };

typedef struct { int x, y, w, h; } Box;

extern DvTheme theme;
extern int phase, longpage, autoon;
extern Box box;                           /* what's drawn, w 0 for nothing */
extern Box barbox;                        /* the buttons' place while scrolling */
extern Box area;                          /* the monitor the pointer is on */

/* What a display does for sxn-shot.c. */
typedef struct {
	double k;                             /* its measure to a unit of drawing */
	int beat;
	void (*show)(void);                   /* draws the phase as it stands */
	void (*scrolling)(void);              /* the box is chosen: out of its way, the bar up */
	/* what's in the box, as pixels; NULL when it can't */
	uint32_t *(*grab)(Box b, int *w, int *h);
	void (*wheel)(int clicks);            /* over the box: down, or up for less than 0 */
	int (*wait)(int ms);                  /* runs what comes, for up to ms (-1: until something does); -1 when the display is gone */
	void (*close)(void);
} Host;

int xopen(Host *s, int color);          /* 0 when it can't */
int wopen(Host *s);
int xcolor(void);                         /* the picker, its colour printed: the exit code */

/* From the displays, as things happen. */
void pressed(int x, int y, int button);
void dragged(int x, int y);
void released(int x, int y);
void key(int k);
void finish(int code);

/* The hint at the top of the area, and the bar, drawn at 0, 0 in units. */
void hintsize(int *w, int *h);
void drawhint(cairo_t *cr);
void drawbar(cairo_t *cr);
