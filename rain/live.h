/* The living wallpaper, drawn by the GPU: see live.c. */

typedef struct { int x, y, w, h; } Area;

/* What the rain is in a cell: glyph, brightness (0 none, 255 a head), hue,
 * nearness, one byte each. */
typedef struct { unsigned char glyph, bright, hue, near; } Cell;

typedef struct {
	int w, h;               /* the screen, in pixels */
	int cw, ch, cols, rows; /* the rain's cells */
	int barh;               /* the bar's height, where all is fainter */
	const Cell *cells;
	const Area *monitors;
	int nmonitors;
	const Area *seen;       /* what to draw; the rest is under windows */
	int nseen;
} Scene;

/* The layers for a wallpaper, if it has them: writes their folder. */
int livefolder(const char *wallpaper, char *dir, size_t len);

/* The X visual the window needs, 0 when the GPU can't do it. dpy NULL draws
 * into memory instead (--film). */
unsigned long liveopen(void *dpy);
int livewindow(unsigned long win, int w, int h);
int liveload(const char *wallpaper, const char *dir);
void liveglyphs(const unsigned char *pixels, int w, int h, int across, double hues[2][3]);
void livedraw(const Scene *s, double t);
void liveread(unsigned char *rgba, int w, int h);
void liveclose(void);
