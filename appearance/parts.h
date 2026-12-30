/* The dock's and the bar's settings as Appearance shows them: a row of
 * choices or a slider for each file in ~/.config/scionux/dock and bar, which
 * those two follow. Each choice is written at once. */
typedef struct {
	const char *file, *title;
	int *value;                     /* the choice's index, or the slider's number */
	const char **names, **labels, **glyphs, **notes;     /* choices: the files' words, and the buttons' */
	int n;                          /* how many; 0 is a slider */
	int lo, hi, step, ticks;
	const char *unit;
} Part;

/* As they are now, the style's own where nothing is set. */
typedef struct {
	int position, shape, size, padding, spacing, gap, visibility;
	int style, opacity, blur, corners, outline, outlinewidth, strength;
	int icons, magnify, tinted;
	double tint[3];
} DockLook;
typedef struct { int style, corners, text, opacity, blur; } BarLook;
extern DockLook dock;
extern BarLook bar;

enum { DockPosition, DockShape, DockSize, DockPadding, DockSpacing, DockGap, DockShow,
	DockStyle, DockOpacity, DockBlur, DockCorners, DockOutline, DockWidth, DockStrength,
	DockIcons, DockMagnify, NDOCK };
enum { BarStyle, BarCorners, BarText, BarOpacity, BarBlur, NBAR };
enum { BarAuto, BarGlass, BarBlurred, BarSolid, BarMinimal };   /* its styles */
enum { PageLayout, PageStyle, PageIcons, NPAGES };              /* the dock's */

extern Part dockparts[NDOCK], barparts[NBAR];

void dockread(void);
void dockset(int i, int v);          /* kept in its ends and on its steps */
int dockidle(int i);                 /* does nothing as the others are */
void docktint(const double *rgb);    /* the icons' colour; NULL is the theme's */
void dockreset(int page);            /* its files gone: as to begin with */
void barread(void);
void barset(int i, int v);
int baridle(int i);

/* parts.c, for those two */
const char *partdir(const char *name);       /* ~/.config/scionux/<name>, made */
int partchoice(const char *dir, const Part *p, int otherwise);
int partnumber(const char *dir, const char *file, int otherwise, int lo, int hi);
void partwrite(const char *dir, const char *file, const char *text);
int partsnap(const Part *p, int v);
void partkeep(const char *dir, const Part *p);  /* its value to its file */
