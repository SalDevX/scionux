/*
 * sxn-shot: a picture of a part of the screen, of a page longer than the
 * screen, or a colour from it; for sxn-dwm-capture and sxn-dwl-capture.
 *
 *   sxn-shot [--long] <out.png>    drag a box; S turns to a long page and back,
 *                                  Return takes the whole monitor, Escape
 *                                  cancels (exit 1)
 *   sxn-shot --color               X only: the pointer is a magnifier with the
 *                                  colour's code under it; a click prints it
 *   sxn-shot --stitch <out.png> <picture>...   puts pictures of a scrolling
 *                                  page together, without a display (a test)
 *
 * A long page: once the box is drawn, what's in it is live again, with a bar
 * of buttons under it (over it, or inside at the bottom, when there's no room).
 * Scroll it by hand, or let Auto turn the wheel until nothing moves any more;
 * Done saves it all as one picture. The page is looked at on a timer, since
 * nothing says when another program's scrolling has come to rest, and only
 * while this runs. stitch.c puts the looks together.
 */
#include <locale.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "shot.h"
#include "stitch.h"
#include "config.h"

DvTheme theme;
int phase, longpage, autoon;
Box box, barbox, area;

static Host scr;
static const char *outfile;
static int exitcode = -1;
static int dragging, fromx, fromy;

static Stitch page;
static int started;                       /* page has its first picture */
static uint32_t *before;                  /* the last look, to see it come to rest */
static unsigned char *changing;  /* the rows that differed between the last two looks */
static struct timespec looked, turned;    /* the last look; the last turn of the wheel, or the box chosen */
static int clicks = 1, expect, still, lost, ended;
static double perclick;                   /* the pixels one click moved the page */

#define GL_CLOSE "\U000f0156"

void
finish(int code)
{
	if (exitcode < 0)
		exitcode = code;
}

/* ---------------------------------------------------------------- drawing */

static const char *
hinttext(void)
{
	return longpage ? "Drag a box round the page, with room under it      S  one picture      Esc  cancel"
		: "Drag a box      S  a long page, scrolled      Return  the whole screen      Esc  cancel";
}

void
hintsize(int *w, int *h)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);

	*w = (int)dv_textwidth(cr, font, hinttext(), DV_BODY, PANGO_WEIGHT_NORMAL) + 2 * DV_POPUPPAD + 2;
	*h = barh - 8;
	cairo_destroy(cr);
	cairo_surface_destroy(s);
}

static void
card(cairo_t *cr, int w, int h)
{
	dv_rgba(cr, theme.bg, 1);
	dv_roundrect(cr, 0, 0, w, h, DV_RADIUS);
	cairo_fill(cr);
	dv_rgba(cr, theme.muted, 1);
	dv_roundrect(cr, 0.5, 0.5, w - 1, h - 1, DV_RADIUS);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
}

void
drawhint(cairo_t *cr)
{
	int w, h;

	hintsize(&w, &h);
	card(cr, w, h);
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, hinttext(), DV_BODY, PANGO_WEIGHT_NORMAL, w / 2.0,
		(h - dv_textheight(cr, font, DV_BODY)) / 2, 0, DV_CENTER);
}

static const DvRect autobutton = { 158, 8, 72, 28 }, donebutton = { 236, 8, 60, 28 }, closebutton = { 302, 8, 28, 28 };

void
drawbar(cairo_t *cr)
{
	char text[64];

	card(cr, barw, barh);
	if (lost)
		snprintf(text, sizeof text, "Scroll back a bit");
	else if (page.full)
		snprintf(text, sizeof text, "As long as it gets");
	else if (ended)
		snprintf(text, sizeof text, "The end, %ld px", page.rows);
	else if (started && page.rows > page.h)
		snprintf(text, sizeof text, "%ld px", page.rows);
	else
		snprintf(text, sizeof text, "Scroll, or Auto");
	dv_rgba(cr, lost ? theme.urgent : theme.fg, 1);
	dv_label(cr, font, text, DV_BODY, PANGO_WEIGHT_NORMAL, DV_POPUPPAD,
		(barh - dv_textheight(cr, font, DV_BODY)) / 2, autobutton.x - DV_POPUPPAD - 6, DV_LEFT);
	dv_button(cr, &theme, font, autobutton, autoon ? "Stop" : "Auto", DV_BODY, DV_BORDERED | (autoon ? DV_CHOSEN : 0));
	dv_button(cr, &theme, font, donebutton, "Done", DV_BODY, DV_BORDERED | (ended ? DV_CHOSEN : 0));
	dv_iconbutton(cr, &theme, font, closebutton, GL_CLOSE, DV_TITLE, 0);
}

/* ---------------------------------------------------------------- choosing */

static void
takebox(void)
{
	uint32_t *px;
	int w, h;

	if (!(px = scr.grab(box, &w, &h)) || !writepng(outfile, px, w, h)) {
		fprintf(stderr, "sxn-shot: can't save %s\n", outfile);
		finish(3);
	}
	free(px);
	finish(0);
}

/* The bar goes under the box, else over it, else the box gives up its last
 * rows to it, so it's never in the picture. */
static void
placebar(void)
{
	int w = (int)(barw * scr.k), h = (int)(barh * scr.k), gap = (int)(bargap * scr.k);

	barbox = (Box){ box.x + (box.w - w) / 2, box.y + box.h + gap, w, h };
	if (barbox.y + h > area.y + area.h) {
		if (box.y - gap - h >= area.y) {
			barbox.y = box.y - gap - h;
		} else {
			box.h = area.y + area.h - h - 2 * gap - box.y;
			barbox.y = box.y + box.h + gap;
		}
	}
	if (barbox.x + w > area.x + area.w)
		barbox.x = area.x + area.w - w;
	if (barbox.x < area.x)
		barbox.x = area.x;
}

static void
chosen(void)
{
	if (!longpage) {
		takebox();
		return;
	}
	placebar();
	if (box.h < 4 * minbox) {
		finish(1);
		return;
	}
	phase = Scrolling;
	scr.scrolling();
	scr.show();
	clock_gettime(CLOCK_MONOTONIC, &looked);
	turned = looked;
}

static Box
between(int ax, int ay, int bx, int by)
{
	return (Box){ ax < bx ? ax : bx, ay < by ? ay : by, abs(ax - bx) + 1, abs(ay - by) + 1 };
}

/* --------------------------------------------------------------- scrolling */

static void
turn(int n)
{
	scr.wheel(n);
	clock_gettime(CLOCK_MONOTONIC, &turned);
	free(before);
	before = NULL;
	free(changing);
	changing = NULL;
}

static void
setauto(int on)
{
	autoon = on;
	still = lost = 0;
	if (on && started) {
		ended = 0;
		clicks = perclick > 0 ? clicks : 1;
		expect = (int)(perclick * clicks);
		turn(clicks);
	}
	scr.show();
}

static void
done(void)
{
	if (!started || !writepng(outfile, page.page, page.w, page.rows)) {
		fprintf(stderr, "sxn-shot: can't save %s\n", outfile);
		finish(3);
	}
	finish(0);
}

/* The page stands still between two looks: nothing in it changed, or only the
 * rows that changed between the two before, as an animation's do. A gliding
 * page changes other rows each time, however few when most of it is empty. */
static int
atrest(const uint32_t *a, const uint32_t *b, int w, int h)
{
	unsigned char *now = calloc(h, 1);
	int y, n = 0, rest;

	if (!now)
		return 1;
	for (y = 0; y < h; y++)
		n += now[y] = memcmp(a + (size_t)y * w, b + (size_t)y * w, sizeof *a * w) != 0;
	rest = !n || (n <= h * restless && changing && !memcmp(now, changing, h));
	free(changing);
	changing = now;
	return rest;
}

/* A look at the page. While Auto runs, only once it has come to rest; the
 * first, once what lay over the page is gone, which a compositor may fade. */
static void
look(void)
{
	long rows = page.rows;
	int w, h, d, waslost = lost, wasended = ended, wasauto = autoon;
	uint32_t *px;

	clock_gettime(CLOCK_MONOTONIC, &looked);
	if (started && autoon && dv_since(&turned) < settlems)
		return;
	if (!(px = scr.grab(box, &w, &h)))
		return;
	if (!started) {
		if (!before || !atrest(before, px, w, h)) {
			if (dv_since(&turned) < patience) {
				free(before);
				before = px;
				return;
			}
		}
		stitchstart(&page, px, w, h);
		started = 1;
		free(px);
		free(before);
		before = NULL;
		if (autoon)
			setauto(1);   /* asked for meanwhile */
		return;
	}
	if (w != page.w || h != page.h) {
		free(px);
		return;
	}
	if (!autoon) {
		d = stitchadd(&page, px, 0);
		lost = d == StitchLost;
		if (d > 0)
			ended = 0;
	} else {
		if ((!before || !atrest(before, px, w, h)) && dv_since(&turned) < patience) {
			free(before);
			before = px;
			return;
		}
		d = stitchadd(&page, px, expect);
		if (d > 0 && page.blind > blindmax * h) {
			/* nothing but emptiness for so long: the page had ended */
			stitchtrim(&page);
			still = endtries;
			d = 0;
		}
		if (d > 0) {
			if (!page.blind && (expect || perclick <= 0))
				perclick = fmax(perclick, (double)d / clicks);
			clicks = (int)(stride * h / (perclick > 1 ? perclick : 1));
			clicks = clicks < 1 ? 1 : clicks > maxclicks ? maxclicks : clicks;
			expect = (int)(perclick * clicks);
			still = lost = 0;
			turn(clicks);
		} else if (d == 0 && !page.full && ++still < endtries) {
			turn(clicks);   /* it may still be loading what comes next */
		} else if (d == 0) {
			autoon = lost = 0;
			ended = 1;
		} else if (++lost <= 4) {
			/* too far, or the page changed: back half of it, to meet what's
			 * known, and by single clicks from there */
			turn(-(clicks > 1 ? clicks / 2 : 1));
			clicks = 1;
			expect = 0;
			lost++;
		} else {
			autoon = 0;
		}
		free(before);
		before = NULL;
	}
	free(px);
	if (page.rows != rows || lost != waslost || ended != wasended || autoon != wasauto)
		scr.show();
}

/* ------------------------------------------------------------------ events */

void
pressed(int x, int y, int button)
{
	double ux, uy;

	if (phase == Scrolling) {
		ux = (x - barbox.x) / scr.k;
		uy = (y - barbox.y) / scr.k;
		if (button != 1)
			return;
		if (dv_in(autobutton, ux, uy))
			setauto(!autoon);
		else if (dv_in(donebutton, ux, uy))
			done();
		else if (dv_in(closebutton, ux, uy))
			finish(1);
		return;
	}
	if (button == 3) {
		finish(1);
	} else if (button == 1) {
		dragging = 1;
		fromx = x;
		fromy = y;
	}
}

void
dragged(int x, int y)
{
	if (phase != Choosing || !dragging)
		return;
	box = between(fromx, fromy, x, y);
	scr.show();
}

void
released(int x, int y)
{
	if (phase != Choosing || !dragging)
		return;
	dragging = 0;
	box = between(fromx, fromy, x, y);
	if (box.w < minbox || box.h < minbox) {
		box.w = 0;
		scr.show();
		return;
	}
	chosen();
}

void
key(int k)
{
	switch (k) {
	case KeyCancel:
		finish(1);
		break;
	case KeyLong:
		if (phase == Choosing) {
			longpage = !longpage;
			scr.show();
		}
		break;
	case KeyAll:
	case KeyDone:
		if (phase == Scrolling) {
			done();
		} else if (!dragging) {
			box = area;
			chosen();
		}
		break;
	case KeyAuto:
		if (phase == Scrolling)
			setauto(!autoon);
		break;
	}
}

/* -------------------------------------------------------------------- main */

static int
stitchfiles(int n, char **files)
{
	uint32_t *px;
	int i, w, h, d;

	for (i = 1; i < n; i++) {
		if (!(px = readpng(files[i], &w, &h)) || (started && (w != page.w || h != page.h))) {
			fprintf(stderr, "sxn-shot: can't use %s\n", files[i]);
			return 1;
		}
		if (!started) {
			stitchstart(&page, px, w, h);
			started = 1;
			d = 0;
		} else {
			d = stitchadd(&page, px, 0);
		}
		printf("%s\t%d\t%ld\n", files[i], d, page.rows);
		free(px);
	}
	return !started || !writepng(files[0], page.page, page.w, page.rows);
}

int
main(int argc, char *argv[])
{
	setlocale(LC_ALL, "");
	if (argc >= 4 && !strcmp(argv[1], "--stitch"))
		return stitchfiles(argc - 2, argv + 2);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	if (argc == 2 && !strcmp(argv[1], "--color"))
		return xopen(&scr, 1) ? xcolor() : 1;
	if (argc == 3 && !strcmp(argv[1], "--long"))
		longpage = 1;
	else if (argc != 2 || argv[1][0] == '-') {
		fputs("usage: sxn-shot [--long] <out.png> | --color | --stitch <out.png> <picture>...\n", stderr);
		return 2;
	}
	outfile = argv[argc - 1];
	if (!(getenv("WAYLAND_DISPLAY") ? wopen(&scr) : xopen(&scr, 0)))
		return 1;
	scr.show();
	while (exitcode < 0) {
		int left = phase == Scrolling ? scr.beat - (int)dv_since(&looked) : -1;

		if (scr.wait(phase == Scrolling && left < 0 ? 0 : left) < 0)
			finish(1);
		if (exitcode < 0 && phase == Scrolling && dv_since(&looked) >= scr.beat)
			look();
	}
	scr.close();
	return exitcode;
}
