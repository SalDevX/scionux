/* The small desktop in Appearance: a wallpaper, the bar, the dock and two
 * windows, drawn as the settings would have them. */
typedef struct {
	const DvTheme *theme;
	const char *font;
	cairo_surface_t *wall;       /* filling the picture, in its pixels; NULL until it's read */
	int asked;                   /* its reading has been asked for */
	int wayland;                 /* dwl: no frame, rain or title bars of ours */
	int light;                   /* ordinary apps */
	int rain, under;             /* 0 off, 1 the theme's, 2 green; behind terminals too */
	int frame, titles;           /* 0 moving, 1 still, 2 plain */
	int blur;                    /* 0 off, else its amount */
	double glass;                /* a blurred terminal's opacity */
	/* the bar's and the dock's own settings, as their files have them */
	char barstyle[12], dockstyle[12], dockedge[12], dockicons[12];
	int baropacity, barround, dockopacity, docksize;
} Preview;

/* Reads the bar's and the dock's settings. */
void readdesk(Preview *p);

/* Draws it over s, w by h units at scale k. */
void drawdesk(cairo_surface_t *s, const Preview *p, double w, double h, double k);
