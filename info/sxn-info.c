/* sxn-info [--light] <name> <value> [<name> <value>...]: System Info, a card
 * for each part and the logo over them, its colours shifting as a chameleon's
 * and a glitch now and then. session/sxn-info --wait gathers the rows and runs
 * it. A row named "#" starts a part, its title the value; a row without a name
 * goes on from the one before.
 *
 * The trackpad, the wheel and the arrows (j and k) scroll; Escape, Return, Space or q close it.
 *
 * The logo is brand/mark.h's outlines cut from a slab seen from the front, so
 * its strokes have sides. A character is four quarters in one colour. */
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "../brand/mark.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

/* --- settings ------------------------------------------------------------ */

enum { framems = 50 };              /* 20 frames a second */
static const double shift = 18;     /* seconds for the colours to go round */
static const double depth = 9;      /* half the slab's thickness; the logo is 100 high */
static const double eye = 620;      /* how far off it's seen from */
static const double glitchevery = 7, glitchfor = .2;   /* seconds */
static const double decipherevery = 9;   /* the values are deciphered as it opens, and again */

/* the colours it goes through, round and round */
static const double neon[][3] = {
	{ 0, 240, 255 }, { 70, 120, 255 }, { 170, 60, 255 }, { 255, 45, 214 },
	{ 255, 70, 110 }, { 252, 238, 10 }, { 57, 255, 136 },
};

enum { namew = 12, pad = 2, cardw = 52, gapw = 2 };   /* the least a card is wide */

/* --- the logo ------------------------------------------------------------ */

enum { MAXW = 46, MAXH = 10, SUB = 2 };   /* it fills these at size 1 */
typedef struct { int quarters; double r, g, b; } Cell;

static unsigned char solid[100][MARKW];   /* 1 a letter, 2 the wedge */
static Cell pic[MAXH][MAXW];
static int light;

static int
inside(const Outline *o, double x, double y)
{
	int i, j, hit = 0;

	for (i = 0, j = o->n - 1; i < o->n; j = i++)
		if ((o->p[i][1] > y) != (o->p[j][1] > y) && x < o->p[i][0]
				+ (y - o->p[i][1]) * (o->p[j][0] - o->p[i][0]) / (o->p[j][1] - o->p[i][1]))
			hit = !hit;
	return hit;
}

static void
cut(void)
{
	int x, y;
	size_t i;

	for (y = 0; y < 100; y++)
		for (x = 0; x < MARKW; x++) {
			for (i = 0; i < LENGTH(mark); i++)
				if (inside(&mark[i], x + .5, y + .5))
					solid[y][x] = 1;
			if (inside(&wedge, x + .5, y + .5))
				solid[y][x] = 2;
		}
}

/* The colour at a place in the round, 0 to 1 and on again. */
static void
colour(double at, double out[3])
{
	int n = LENGTH(neon), i, k;
	double f;

	at = (at - floor(at)) * n;
	i = (int)at % n;
	f = at - floor(at);
	for (k = 0; k < 3; k++)
		out[k] = (neon[i][k] * (1 - f) + neon[(i + 1) % n][k] * f) * (light ? .55 : 1);
}

/* What the ray through u, v (from the middle, in the logo's units) meets: 0
 * nothing, else which part, where, and if it's a side. */
static int
ray(double u, double v, double *x, double *y, int *side)
{
	double z, s;
	int hit;

	for (z = -depth; z <= depth; z += 2) {
		s = 1 + z / eye;
		*x = u * s + MARKW / 2.;
		*y = v * s + 50;
		if (*x < 0 || *y < 0 || *x >= MARKW || *y >= 100)
			continue;
		if ((hit = solid[(int)*y][(int)*x])) {
			*side = z > -depth;
			return hit;
		}
	}
	return 0;
}

/* The logo at a time, in w by h characters, each unit of it `size` of the
 * height it has in brand/mark.txt. */
static void
logo(double at, int w, int h, double size)
{
	double half = 100 / 15. / size;       /* half a line, in the logo's units */
	double u, v, x, y, sx, sy, c[3], shade;
	int i, j, q, m, n, got, all, part, side, sides, wedges;

	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++) {
			Cell *cell = &pic[j][i];

			cell->quarters = all = sides = wedges = 0;
			sx = sy = 0;
			for (q = 0; q < 4; q++) {
				got = 0;
				for (m = 0; m < SUB; m++)
					for (n = 0; n < SUB; n++) {
						u = (2 * i + (q & 1) + (m + .5) / SUB - w) * half / 2;
						v = (2 * j + (q >> 1) + (n + .5) / SUB - h) * half;
						if (!(part = ray(u, v, &x, &y, &side)))
							continue;
						got++;
						sx += x, sy += y;
						sides += side, wedges += part == 2;
					}
				all += got;
				if (2 * got >= SUB * SUB)
					cell->quarters |= 1 << q;
			}
			if (!all)
				continue;
			/* the colour goes by the place and the time; the wedge is
			 * across the round from the letters */
			colour(at / shift + sx / all * .0013 + sy / all * .0016 + (2 * wedges > all ? .5 : 0), c);
			shade = 1 - .58 * sides / all;
			cell->r = c[0] * shade;
			cell->g = c[1] * shade;
			cell->b = c[2] * shade;
		}
}

/* --- the screen ---------------------------------------------------------- */

enum { MAXCOLS = 400, MAXLINES = 150, DIM = 1, RGB = 1 << 24 };
typedef struct { char s[4]; int colour, bold; } Glyph;   /* colour 0 is the text's own */

static Glyph screen[MAXLINES][MAXCOLS], shown[MAXLINES][MAXCOLS];
static int cols, lines;
static int from, to, down;   /* the lines drawn in, and how far they're scrolled */
static double t;             /* seconds since it opened */

static const char *blocks[] = { " ", "▘", "▝", "▀", "▖", "▌", "▞", "▛",
	"▗", "▚", "▐", "▜", "▄", "▙", "▟", "█" };
static const char noise[] = "01<>/\\#%&$*+=?";

static int
bytes(const char *p)
{
	int n = 1;

	while ((p[n] & 0xc0) == 0x80 && n < 4)
		n++;
	return n;
}

static void
glyph(int x, int y, const char *p, int colour, int bold)
{
	Glyph *g;

	y -= down;
	if (x < 0 || y < from || x >= cols || y >= to)
		return;
	g = &screen[y][x];
	memset(g, 0, sizeof *g);
	memcpy(g->s, p, (size_t)bytes(p));
	g->colour = colour;
	g->bold = bold;
}

static int
text(int x, int y, const char *p, int colour, int bold)
{
	for (; *p; p += bytes(p))
		glyph(x++, y, p, colour, bold);
	return x;
}

static int
rgb(const double c[3])
{
	return RGB | (int)c[0] << 16 | (int)c[1] << 8 | (int)c[2];
}

/* The rows' colour at a place in the round; it moves on a few times a second,
 * so most frames send the logo alone. */
static int
hue(double at)
{
	double c[3];

	colour(floor(t * 4) / 4 / shift + at, c);
	return rgb(c);
}

static unsigned
hash(unsigned a, unsigned b)
{
	a = a * 2654435761u ^ (b + 0x9e3779b9u) * 2246822519u;
	a = (a ^ a >> 15) * 3266489917u;
	return a ^ a >> 13;
}

/* What changed since the last frame, sent in one piece. */
static void
flush(void)
{
	static char out[1 << 20];
	size_t n = 0, done;
	ssize_t k;
	int x, y, cx = -1, cy = -1, col = -1, bold = -1;

	n += (size_t)sprintf(out + n, "\033[?2026h");
	for (y = 0; y < lines; y++)
		for (x = 0; x < cols && n < sizeof out - 128; x++) {
			Glyph *g = &screen[y][x];

			if (!memcmp(g, &shown[y][x], sizeof *g))
				continue;
			shown[y][x] = *g;
			if (cx != x || cy != y)
				n += (size_t)sprintf(out + n, "\033[%d;%dH", y + 1, x + 1);
			if (g->colour != col || g->bold != bold) {
				n += (size_t)sprintf(out + n, "\033[0%s", g->bold ? ";1" : "");
				if (g->colour == DIM)
					n += (size_t)sprintf(out + n, ";2");
				else if (g->colour)
					n += (size_t)sprintf(out + n, ";38;2;%d;%d;%d", g->colour >> 16 & 255,
						g->colour >> 8 & 255, g->colour & 255);
				out[n++] = 'm';
				col = g->colour, bold = g->bold;
			}
			n += (size_t)sprintf(out + n, "%.4s", g->s[0] ? g->s : " ");
			cx = x + 1, cy = y;
		}
	n += (size_t)sprintf(out + n, "\033[0m\033[?2026l");
	for (done = 0; done < n; done += (size_t)k)
		if ((k = write(1, out + done, n - done)) <= 0)
			break;
}

/* --- the parts ----------------------------------------------------------- */

typedef struct { const char *name; const char *value; } Row;
typedef struct { const char *title; int first, n; } Part;

static Row rows[256];
static Part parts[24];
static int nrows, nparts;

/* The logo's box at a size. */
static int logow(double size) { return (int)(46 * size); }
static int logoh(double size) { return (int)ceil(10 * size); }

/* The logo at x, y, a line now and then slipped aside by a glitch. */
static void
drawlogo(int x, int y, double size)
{
	double since = fmod(t, glitchevery) - (glitchevery - glitchfor);
	int w = logow(size), h = logoh(size), i, j, slip, c;
	unsigned r;

	if (w > MAXW) w = MAXW;
	if (h > MAXH) h = MAXH;
	logo(t, w, h, size);
	for (j = 0; j < h; j++) {
		r = hash((unsigned)(t * 14), (unsigned)j);
		slip = since > 0 && r % 3 == 0 ? (int)(r / 3 % 7) - 3 : 0;
		for (i = 0; i < w; i++) {
			Cell *cell = &pic[j][i];

			if (!cell->quarters)
				continue;
			c = (int)cell->r << 16 | (int)cell->g << 8 | (int)cell->b;
			if (slip)
				c = (c & 0xffff) << 8 | c >> 16;
			glyph(x + i + slip, y + j, blocks[cell->quarters], RGB | c, 0);
		}
	}
}

/* A row in w characters, its value going on under itself when it's longer, and
 * deciphered as the window opens and every so often after. Returns its height; only that unless `draw`. */
static int
row(int i, int x, int y, int w, int draw)
{
	const char *p = rows[i].value, *q;
	int room = w - namew, col = 0, line = 0, at = 0, word, c = hue(i * .02);

	if (room < 8)
		room = 8;
	if (draw)
		text(x, y, rows[i].name, c, 1);
	while (*p) {
		for (word = 0, q = p; *q && *q != ' '; q += bytes(q))
			word++;
		if (col && col + word > room)
			col = 0, line++;
		for (; p < q; p += bytes(p), at++) {
			if (col == room)
				col = 0, line++;
			if (draw && fmod(t, decipherevery) < .1 + i * .02 + at * .012) {
				char n[2] = { noise[hash((unsigned)(t * 20), (unsigned)(i * 97 + at))
					% (sizeof noise - 1)], 0 };
				glyph(x + namew + col, y + line, n, c, 0);
			} else if (draw) {
				glyph(x + namew + col, y + line, p, 0, 0);
			}
			col++;
		}
		while (*p == ' ')
			p++, col++, at++;
	}
	return line + 1;
}

static void
rule(int x, int y, int w, int c)
{
	while (w-- > 0)
		glyph(x++, y, "─", c, 0);
}

/* A part's card, w wide. Its height. */
static int
card(int i, int x, int y, int w, int draw)
{
	int h = 1, k, end, c = hue(i * .09);

	for (k = 0; k < parts[i].n; k++)
		h += row(parts[i].first + k, x + 2, y + h, w - 4, draw);
	if (!draw)
		return h + 1;
	glyph(x, y, "╭", c, 0);
	glyph(x + 1, y, "─", c, 0);
	end = text(x + 3, y, parts[i].title, c, 1);
	rule(end + 1, y, x + w - 1 - end - 1, c);
	glyph(x + w - 1, y, "╮", c, 0);
	for (k = 1; k < h; k++) {
		glyph(x, y + k, "│", c, 0);
		glyph(x + w - 1, y + k, "│", c, 0);
	}
	glyph(x, y + h, "╰", c, 0);
	rule(x + 1, y + h, w - 2, c);
	glyph(x + w - 1, y + h, "╯", c, 0);
	return h + 1;
}

/* The cards in as many columns as there's room for, in order, as even as they
 * go, the logo over the first. Returns the height. */
static int
cards(void)
{
	int w = cols - 2 * pad, n = (w + gapw) / (cardw + gapw), each, lead;
	int high[LENGTH(parts)], limit, i, c, h, tallest = 0;
	double size;

	n = n < 1 ? 1 : n > 3 ? 3 : n;
	each = (w - gapw * (n - 1)) / n;
	size = fmin(1, each / 46.);
	lead = logoh(size) + 1;
	drawlogo(pad + (each - logow(size)) / 2, 1, size);

	for (i = 0; i < nparts; i++)
		high[i] = card(i, 0, 0, each, 0);
	/* the least height at which they all fit */
	for (limit = lead + 1; ; limit++) {
		for (i = 0, c = 0, h = lead; i < nparts && c < n; ) {
			if (h + high[i] <= limit)
				h += high[i++];
			else
				c++, h = 0;
		}
		if (i == nparts)
			break;
	}
	for (i = 0, c = 0, h = lead; i < nparts; ) {
		if (h + high[i] > limit) {
			c++, h = 0;
			continue;
		}
		card(i, pad + c * (each + gapw), 1 + h, each, 1);
		h += high[i++];
		if (h > tallest)
			tallest = h;
	}
	return 1 + tallest;
}

static int scroll;

static void
draw(void)
{
	struct winsize ws = { 0 };
	int c = 80, l = 24, i, x = pad, high;

	if (!ioctl(1, TIOCGWINSZ, &ws) && ws.ws_col && ws.ws_row)
		c = ws.ws_col, l = ws.ws_row;
	c = c > MAXCOLS ? MAXCOLS : c;
	l = l > MAXLINES ? MAXLINES : l;
	if (c != cols || l != lines) {
		cols = c, lines = l;
		memset(shown, 0, sizeof shown);
		if (write(1, "\033[0m\033[2J", 8) < 0)
			return;
	}
	/* the last line says what the keys do, with a line free over it */
	from = 0, to = lines > 4 ? lines - 2 : lines;
	do {
		memset(screen, 0, sizeof screen);
		down = scroll;
		high = cards();
		i = high > to ? high - to : 0;
		if (scroll <= i)
			break;
		scroll = i;   /* past the end: there again */
	} while (1);

	if (lines <= 4) {
		flush();
		return;
	}
	from = lines - 1, to = lines, down = 0;
	if (high > lines - 2)
		x = 2 + text(x, lines - 1, scroll < high - (lines - 2) ? "↓ more" : "↑ more", hue(.3), 0);
	text(x, lines - 1, "q closes", DIM, 0);
	flush();
}

/* --- the terminal -------------------------------------------------------- */

static struct termios before;
static volatile sig_atomic_t ended;

static void
end(int sig)
{
	(void)sig;
	ended = 1;
}

static double
now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* What was typed. Returns 0 to close. The trackpad and the wheel come as the
 * arrows' keys, many in one read, as \033O and a letter or \033[ and one. */
static int
typed(void)
{
	char keys[512];
	ssize_t n = read(0, keys, sizeof keys - 1);
	const char *p;

	if (n <= 0)
		return 0;
	keys[n] = 0;
	if (!strcmp(keys, "\033"))
		return 0;
	for (p = keys; *p; p++) {
		if (*p == '\033' && (p[1] == '[' || p[1] == 'O')) {
			/* to its last character, past any numbers */
			for (p += 2; *p && (*p < '@' || *p > '~'); p++)
				;
			if (!*p)
				break;
			if (*p == 'B')
				scroll++;
			else if (*p == 'A')
				scroll--;
			else if (*p == '~' && p[-1] == '6')
				scroll += lines / 2;
			else if (*p == '~' && p[-1] == '5')
				scroll -= lines / 2;
		} else if (strchr("q\r\n ", *p)) {
			return 0;
		} else if (*p == 'j') {
			scroll++;
		} else if (*p == 'k') {
			scroll--;
		}
	}
	if (scroll < 0)
		scroll = 0;   /* draw() stops it at the end */
	return 1;
}

/* The rows and the parts they're in, from the arguments. */
static void
readrows(int argc, char **argv)
{
	for (; argc >= 2; argc -= 2, argv += 2) {
		if (!strcmp(argv[0], "#") || !nparts) {
			if (nparts == (int)LENGTH(parts))
				return;
			parts[nparts++] = (Part){ strcmp(argv[0], "#") ? "System" : argv[1], nrows, 0 };
			if (!strcmp(argv[0], "#"))
				continue;
		}
		if (nrows == (int)LENGTH(rows))
			return;
		rows[nrows] = (Row){ argv[0], argv[1] };
		nrows++;
		parts[nparts - 1].n++;
	}
}

int
main(int argc, char **argv)
{
	/* alternate scroll: the trackpad and the wheel as the arrows' keys */
	static const char enter[] = "\033[?1049h\033[?1007h\033[?25l", leave[] = "\033[0m\033[?25h\033[?1049l";
	struct pollfd in = { .fd = 0, .events = POLLIN };
	struct sigaction sa = { .sa_handler = end };
	struct termios raw;
	double start, next, wait;

	argv++, argc--;
	if (argc && !strcmp(*argv, "--light"))
		light = 1, argv++, argc--;
	if (argc < 2 || argc % 2 || !isatty(1) || tcgetattr(0, &before)) {
		fprintf(stderr, "usage: sxn-info [--light] <name> <value>..., in a terminal\n");
		return 2;
	}
	readrows(argc, argv);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	raw = before;
	raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
	raw.c_iflag &= ~(tcflag_t)ICRNL;
	tcsetattr(0, TCSANOW, &raw);
	if (write(1, enter, sizeof enter - 1) < 0)
		return 1;

	cut();
	start = next = now();
	while (!ended) {
		t = now() - start;
		draw();
		next += framems / 1000.;
		wait = next - now();
		if (wait < 0)
			next -= wait, wait = 0;   /* behind (suspended, say): go on from here */
		if (poll(&in, 1, (int)(wait * 1000)) > 0) {
			if (!typed())
				break;
			next = now();
		}
	}
	tcflush(0, TCIFLUSH);
	tcsetattr(0, TCSANOW, &before);
	return write(1, leave, sizeof leave - 1) < 0;
}
