/* The small desktop in Appearance: a wallpaper, the bar, the dock and two
 * windows, drawn as the settings would have them. */
typedef struct {
	const DvTheme *theme;
	const char *font;
	cairo_surface_t *wall;       /* filling the picture, in its pixels; NULL until it's read */
	int wallno;                  /* another each time that is */
	int asked;                   /* its reading has been asked for */
	int wayland;                 /* dwl: no frame, rain or title bars of ours */
	int light;                   /* ordinary apps */
	int rain, under;             /* 0 off, 1 the theme's, 2 green; behind terminals too */
	int frame, titles;           /* 0 moving, 1 still, 2 plain */
	int blur;                    /* 0 off, else its amount */
	double glass;                /* a blurred terminal's opacity */
	int growing;                 /* the dock's icons are being set: one as under the pointer */
} Preview;

/* Draws it, the dock and the bar as parts.h has them, over s, w by h units at scale k. */
void drawdesk(cairo_surface_t *s, const Preview *p, double w, double h, double k);
