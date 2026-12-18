/* sxn-power: the power panel, dropping
 * from the bar under the battery.
 *
 *   sxn-power [--demo] [x]
 *
 * x is where along the bar to open (sxn-bar passes SXN_BAR_X); without
 * either, under the pointer. --demo shows an invented battery (demo.c,
 * SXN_POWERDEMO picks its state) and changes nothing. Escape or a click
 * outside closes it.
 *
 * The hero (the battery, what it's doing, the charge), the charge as a bar,
 * its size, health and cycles, the time left or to full and the draw, the
 * last 24 hours (the level an hour, the part on external power, the screen-on
 * time and how much was used), and TLP's three modes. There's no charge
 * limit: the Mac's battery doesn't offer one to Linux. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <glib.h>
#include <glib-unix.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "scionux.h"
#include "power.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

/* the glyphs */
static const char *drainglyphs[] = { "\U000f007a", "\U000f007b", "\U000f007c", "\U000f007d", "\U000f007e",
                                     "\U000f007f", "\U000f0080", "\U000f0081", "\U000f0082", "\U000f0079" };
static const char *chargeglyphs[] = { "\U000f089c", "\U000f0086", "\U000f0087", "\U000f0088", "\U000f089d",
                                      "\U000f0089", "\U000f089e", "\U000f008a", "\U000f008b", "\U000f0085" };
#define GL_FULL "\U000f0085"
#define GL_PLUG "\U000f06a5"
static const char *profileglyphs[] = { "\U000f032a", "\U000f029a", "\U000f04c5" };
static const char *profilelabels[] = { "Power-saver", "Balanced", "Performance" };

Power pw;
static const Backend *backend;

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, anchor, grabbed;
static double ox, oy, cw;             /* the content's corner and width */
static double px = -1, py = -1;       /* the pointer, in the window */
static guint redrawid;

/* Wayland: a surface over the output, the card drawn in its rectangle at
 * winx, winy, so that a click outside it is seen and closes it */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset;

/* what can be pointed at, as drawn last */
static DvRect profilebox[NPROFILES], chartbox;
static int cursoron, profileindex = PROFILE_BALANCED, hovered = -1;

static int phrase;
static double metaalpha = 1;          /* the phrase fading out and in */
static struct timespec fadefrom;
static guint fadeid;
static double pulse = 1;              /* the bar's fill while charging */
static struct timespec pulsefrom;
static guint pulseid;
static int wasonbattery = -1;
static struct timespec freshat;       /* when the charge rate can be believed */

/* ------------------------------------------------------------------ model */

/* Holding at a charge limit: on power but not taking any. A rate read
 * within 90 s of plugging in still dates from before, so it doesn't count. */
static int
holding(void)
{
	if (!pw.present || pw.onbattery)
		return 0;
	if (pw.state == BAT_DISCHARGING)
		return 0;
	if (pw.state == BAT_PENDINGCHARGE)
		return 1;
	if (pw.state == BAT_FULL && pw.percent < 99)
		return 1;
	if (pw.state != BAT_CHARGING || pw.percent >= 99 || dv_since(&freshat) < 0)
		return 0;
	return pw.rate <= 0.2 || pw.tofull >= 8 * 3600;
}

static int
fullycharged(void)
{
	return pw.present && pw.state == BAT_FULL && !holding();
}

static int
discharging(void)
{
	return pw.present && pw.onbattery;
}

static int
batteryfull(void)
{
	return fullycharged() || (!discharging() && pw.percent >= 100);
}

static int
flowidle(void)
{
	return batteryfull() || holding();
}

static int
charging(void)
{
	return pw.present && !pw.onbattery && !flowidle();
}

static int
nphrases(void)
{
	if (fullycharged())
		return 0;
	return charging() ? LENGTH(chargingphrases) : discharging() ? LENGTH(drainingphrases) : 0;
}

static const char *
glyph(void)
{
	int i = (int)floor(pw.percent / 10);

	if (!pw.present)
		return GL_PLUG;
	i = i < 0 ? 0 : i > 9 ? 9 : i;
	if (holding())
		return drainglyphs[i];
	if (pw.state == BAT_FULL)
		return GL_FULL;
	return pw.onbattery ? drainglyphs[i] : chargeglyphs[i];
}

/* heroStatusText: without a charge limit there is no "Holding at" a level */
static const char *
status(void)
{
	if (!pw.present)
		return "No battery";
	if (holding())
		return "Holding";
	if (fullycharged())
		return "Fully charged";
	if (charging())
		return chargingphrases[phrase % LENGTH(chargingphrases)];
	if (discharging())
		return drainingphrases[phrase % LENGTH(drainingphrases)];
	return pw.percent >= 100 ? "Fully charged" : "Charging";
}

/* a duration, as "2h 5m" */
static void
duration(double minutes, char *out, size_t size)
{
	int m = (int)round(minutes);

	if (m <= 0)
		snprintf(out, size, "—");
	else if (m < 60)
		snprintf(out, size, "%dm", m);
	else if (m % 60 == 0)
		snprintf(out, size, "%dh", m / 60);
	else
		snprintf(out, size, "%dh %dm", m / 60, m % 60);
}

/* Time left is the energy left over the draw shown beside it, so the two
 * agree; UPower's own estimate stands in when the readings are missing. */
static double
minutesleft(void)
{
	if (pw.energy > 0 && pw.full > 0 && pw.rate > 0.2)
		return 60 * (pw.onbattery ? pw.energy / pw.rate : fmax(0, pw.full - pw.energy) / pw.rate);
	return (pw.onbattery ? pw.toempty : pw.tofull) / 60;
}

static int
health(void)
{
	double h;

	if (pw.full <= 0 || pw.design <= 0)
		return -1;
	h = 100 * pw.full / pw.design;
	return (int)round(h > 100 ? 100 : h < 1 ? 1 : h);
}

/* ----------------------------------------------------------------- layout */

/* Metric hinting off, as the network panel: the panels' sizes are
 * measured with fractional advances. */
static cairo_t *
context(cairo_surface_t *s)
{
	cairo_t *cr = cairo_create(s);
	cairo_font_options_t *fo = cairo_font_options_create();

	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
	cairo_set_font_options(cr, fo);
	cairo_font_options_destroy(fo);
	return cr;
}

static double
hero(cairo_t *cr, double y, int draw)
{
	char percent[16];
	double tw, th, h;

	if (pw.present)
		snprintf(percent, sizeof percent, "%d%%", (int)round(pw.percent));
	else
		snprintf(percent, sizeof percent, "—");
	tw = dv_textwidth(cr, font, percent, 28, PANGO_WEIGHT_BOLD);
	th = dv_textheight(cr, font, 28);
	h = dv_hero(cr, &theme, font, ox, y, cw, glyph(), theme.fg, 1, "Battery", status(), NULL,
	            nphrases() ? metaalpha : 1, tw, th, draw);
	if (draw) {
		dv_rgba(cr, theme.fg, 1);
		dv_label(cr, font, percent, 28, PANGO_WEIGHT_BOLD, ox + cw, y + (h - th) / 2, 0, DV_RIGHT);
	}
	return h;
}

/* The charge: an 8px track at 12%, the fill in the foreground, pulsing
 * while it charges. */
static double
bar(cairo_t *cr, double y, int draw)
{
	double frac = fmax(0, fmin(1, pw.percent / 100));

	if (!draw)
		return 12;
	dv_roundrect(cr, ox, y + 2, cw, 8, 4);
	dv_rgba(cr, theme.fg, 0.12);
	cairo_fill(cr);
	dv_roundrect(cr, ox, y + 2, fmax(8, cw * frac), 8, 4);
	dv_rgba(cr, theme.fg, charging() ? pulse : 1);
	cairo_fill(cr);
	return 12;
}

/* InfoPair: the label dimmed on the left, the value on the right. */
static void
pair(cairo_t *cr, double x, double y, double w, const char *label, const char *value)
{
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, label, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y, 0, DV_LEFT);
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, value, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x + w, y, 0, DV_RIGHT);
}

static double
stats(cairo_t *cr, double y, int draw)
{
	double rowh = dv_textheight(cr, font, DV_BODYSMALL), colw = (cw - 20) / 2, x2 = ox + colw + 20;
	char size[32], hl[16], cycles[16], time[32], rate[32];
	int left = 1, right = 2, i = 0;

	if (health() > 0)
		left++;
	if (pw.cycles > 0)
		left++;
	if (!draw)
		return fmax(left, right) * rowh + (fmax(left, right) - 1) * DV_LABELGAP;

	if (pw.full > 0)
		snprintf(size, sizeof size, "%dWh", (int)pw.full);
	else
		snprintf(size, sizeof size, "—");
	pair(cr, ox, y, colw, "Battery size", size);
	if (health() > 0) {
		snprintf(hl, sizeof hl, "%d%%", health());
		pair(cr, ox, y + ++i * (rowh + DV_LABELGAP), colw, "Battery health", hl);
	}
	if (pw.cycles > 0) {
		snprintf(cycles, sizeof cycles, "%d", pw.cycles);
		pair(cr, ox, y + ++i * (rowh + DV_LABELGAP), colw, "Cycles", cycles);
	}

	if (holding()) {
		pair(cr, x2, y, colw, "Time to full", "-");
		pair(cr, x2, y + rowh + DV_LABELGAP, colw, "Battery state", "Holding");
		return fmax(left, right) * rowh + (fmax(left, right) - 1) * DV_LABELGAP;
	}
	if (flowidle())
		snprintf(time, sizeof time, "-");
	else
		duration(minutesleft(), time, sizeof time);
	if (batteryfull()) {
		snprintf(rate, sizeof rate, "-");
	} else {
		snprintf(rate, sizeof rate, "%.1f", pw.rate);
		if (!strcmp(rate + strlen(rate) - 2, ".0"))
			rate[strlen(rate) - 2] = '\0';
		strcat(rate, "W");
	}
	pair(cr, x2, y, colw, discharging() ? "Time left" : "Time to full", time);
	pair(cr, x2, y + rowh + DV_LABELGAP, colw, discharging() ? "Discharging" : "Charging", rate);
	return fmax(left, right) * rowh + (fmax(left, right) - 1) * DV_LABELGAP;
}

/* Battery history: a column an hour, oldest first, the level as a bar
 * (dimmed where it's only the line between two readings) over a 3px strip
 * for the part of the hour on external power; then the screen-on time and
 * how much was used. */
static double
usage(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), rowh = dv_textheight(cr, font, DV_BODYSMALL);
	double levelh = 36, stripy, slot = cw / 24, colw = (cw - 20) / 2;
	char screenon[32], used[16];
	int i;

	if (!draw)
		return headh + 10 + levelh + 3 + 3 + 10 + rowh;
	dv_header(cr, &theme, font, "BATTERY HISTORY", ox, y);
	y += headh + 10;
	chartbox = (DvRect){ ox, y, cw, levelh + 6 };
	stripy = y + levelh + 3;
	for (i = 0; i < 24; i++) {
		Hour *h = &pw.hours[i];
		double x = ox + round(i * slot), w = ox + round((i + 1) * slot) - x - 1;

		if (hovered == i) {
			dv_roundrect(cr, x - 1, y - 2, w + 2, levelh + 6 + 4, 2);
			dv_rgba(cr, theme.fg, 0.14);
			cairo_fill(cr);
		}
		if (h->level >= 0) {
			double lh = fmax(1, round(levelh * h->level / 100));

			dv_roundrect(cr, x, y + levelh - lh, w, lh, 1);
			dv_rgba(cr, theme.fg, h->measured ? 0.9 : 0.3);
			cairo_fill(cr);
		}
		cairo_rectangle(cr, x, stripy, w, 3);
		dv_rgba(cr, theme.fg, 0.12);
		cairo_fill(cr);
		if (h->plugged > 0) {
			cairo_rectangle(cr, x, stripy, round(w * h->plugged / 3600), 3);
			dv_rgba(cr, theme.fg, 1);
			cairo_fill(cr);
		}
	}
	y += levelh + 6 + 10;
	duration(pw.screen / 60, screenon, sizeof screenon);
	if (pw.screen < 30)
		snprintf(screenon, sizeof screenon, "0m");
	snprintf(used, sizeof used, "%d%%", (int)round(pw.used));
	pair(cr, ox, y, colw, "Screen on (24h)", screenon);
	pair(cr, ox + colw + 20, y, colw, "Used (24h)", used);
	return headh + 10 + levelh + 6 + 10 + rowh;
}

/* The hovered hour: its time and the level's change over it. */
static void
charttip(cairo_t *cr)
{
	Hour *h;
	char from[8], to[8], text[96];
	double change, tiph = dv_textheight(cr, font, DV_BODYSMALL) + 2 * DV_PADY + 2;
	time_t t;
	struct tm tm;

	if (hovered < 0)
		return;
	h = &pw.hours[hovered];
	t = h->start;
	localtime_r(&t, &tm);
	strftime(from, sizeof from, "%H:%M", &tm);
	t += 3600;
	localtime_r(&t, &tm);
	strftime(to, sizeof to, "%H:%M", &tm);
	/* a single-digit change keeps a decimal, unless that decimal is zero */
	change = fabs(h->change) < 9.95 ? round(h->change * 10) / 10 : round(h->change);
	if (h->level < 0 || change == 0)
		snprintf(text, sizeof text, "%s – %s", from, to);
	else if (fmod(fabs(change), 1) == 0)
		snprintf(text, sizeof text, "%s – %s %s %.0f%%", from, to, change > 0 ? "gained" : "used", fabs(change));
	else
		snprintf(text, sizeof text, "%s – %s %s %.1f%%", from, to, change > 0 ? "gained" : "used", fabs(change));
	dv_tooltip(cr, &theme, font, text, chartbox.x + (hovered + 0.5) * cw / 24, chartbox.y - tiph - 6, ox,
	           ox + cw);
}

static double
profiles(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0);
	double bh = dv_glyphbuttonheight(cr, font, DV_TITLE, DV_BODYSMALL, DV_PADY + 2);
	double errh = *pw.profileerror ? 6 + dv_textheight(cr, font, DV_CAPTION) : 0, cell;
	int i, state;

	if (!draw)
		return headh + 10 + bh + errh;
	dv_header(cr, &theme, font, "POWER PROFILE", ox, y);
	y += headh + 10;
	cell = (cw - 6 * (NPROFILES - 1)) / NPROFILES;
	for (i = 0; i < NPROFILES; i++) {
		profilebox[i] = (DvRect){ ox + i * (cell + 6), y, cell, bh };
		state = DV_BORDERED;
		if (pw.profile == i)
			state |= DV_ACTIVE;
		if (cursoron && profileindex == i)
			state |= DV_HOT;
		dv_glyphbutton(cr, &theme, font, profilebox[i], profileglyphs[i], DV_TITLE, profilelabels[i],
		               DV_BODYSMALL, state);
	}
	if (*pw.profileerror) {
		dv_rgba(cr, theme.urgent, 1);
		dv_label(cr, font, pw.profileerror, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y + bh + 6, cw, DV_LEFT);
	}
	return headh + 10 + bh + errh;
}

/* The whole card, top to bottom: returns its content's height. */
static double
layout(cairo_t *cr, int draw)
{
	double y = oy, h;
	int first = 1;

#define NEXT(x) do { if (!first) y += 14; first = 0; h = (x); y += h; } while (0)
	if (draw) {
		memset(profilebox, 0, sizeof profilebox);
		chartbox = (DvRect){ 0 };
	}
	NEXT(hero(cr, y, draw));
	if (pw.present) {
		NEXT(bar(cr, y, draw));
		NEXT(stats(cr, y, draw));
		NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
		NEXT(usage(cr, y, draw));
	}
	if (pw.profiles) {
		NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
		NEXT(profiles(cr, y, draw));
	}
#undef NEXT
	return y - oy;
}

/* ------------------------------------------------------------------ drawing */

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	if (h != winh) {
		winh = h;
		if (!wl) {
			XResizeWindow(dpy, win, dv_pixels(width, xk), dv_pixels(winh, xk));
			dv_xresize(surface, width, winh);
		}
	}
}

static gboolean redrawnow(gpointer data);

static void
draw(void)
{
	cairo_t *cr;

	resize();
	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, width, winh))) {
		if (!redrawid) /* both buffers on screen: soon */
			redrawid = g_timeout_add(8, redrawnow, NULL);
		return;
	}
	cr = context(surface);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* the card: the theme's background, a 2px border in the accent */
	dv_roundrect(cr, 0, 0, width, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, 1, 1, width - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);

	cairo_save(cr);
	dv_roundrect(cr, DV_POPUPBORDER, DV_POPUPBORDER, width - 2 * DV_POPUPBORDER, winh - 2 * DV_POPUPBORDER,
	             DV_RADIUS - DV_POPUPBORDER);
	cairo_clip(cr);
	layout(cr, 1);
	charttip(cr);
	cairo_restore(cr);

	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	if (wl)
		dv_wpresent(wsurf);
	else
		XFlush(dpy);
}

static gboolean
redrawnow(gpointer data)
{
	redrawid = 0;
	draw();
	return G_SOURCE_REMOVE;
}

/* Draws once the loop is idle, so several changes make one frame. */
static void
redraw(void)
{
	if (!redrawid)
		redrawid = g_idle_add(redrawnow, NULL);
}

/* ------------------------------------------------------------------ time */

/* The phrase fades out over 150 ms, changes, and fades back in over 200. */
static gboolean
fade(gpointer data)
{
	double t = dv_since(&fadefrom);

	if (t < 150) {
		metaalpha = 1 - dv_outcubic(t / 150);
	} else if (t < 350) {
		metaalpha = dv_outcubic((t - 150) / 200);
	} else {
		metaalpha = 1;
		fadeid = 0;
		redraw();
		return G_SOURCE_REMOVE;
	}
	redraw();
	return G_SOURCE_CONTINUE;
}

static gboolean
swapphrase(gpointer data)
{
	phrase++;
	return G_SOURCE_REMOVE;
}

static gboolean
nextphrase(gpointer data)
{
	if (nphrases() > 1 && !fadeid) {
		dv_later(&fadefrom, 0);
		fadeid = g_timeout_add(33, fade, NULL);
		g_timeout_add(150, swapphrase, NULL);
	}
	return G_SOURCE_CONTINUE;
}

/* The fill breathes from 1 to 0.55 and back, 950 ms each way (InOutSine),
 * at 20 frames a second: it is slow enough not to need more. */
static gboolean
pulseframe(gpointer data)
{
	double t = fmod(dv_since(&pulsefrom), 1900) / 1900;

	if (!charging()) {
		pulse = 1;
		pulseid = 0;
		redraw();
		return G_SOURCE_REMOVE;
	}
	pulse = 0.775 + 0.225 * cos(2 * M_PI * t);
	redraw();
	return G_SOURCE_CONTINUE;
}

static gboolean
refreshtick(gpointer data)
{
	backend->refresh();
	return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------- the panel */

static void
quit(void)
{
	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
		exit(0);
	}
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XFlush(dpy);
	exit(0);
}

static void
grab(void)
{
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask | LeaveWindowMask, None);
}

void
powerchanged(void)
{
	if (wasonbattery != pw.onbattery) {
		/* plugged in now: the rate still says what it was before */
		dv_later(&freshat, wasonbattery == 1 && !pw.onbattery ? 90000 : 0);
		wasonbattery = pw.onbattery;
	}
	if (!cursoron && pw.profile >= 0)
		profileindex = pw.profile;
	if (charging() && !pulseid && (win || wsurf)) {
		dv_later(&pulsefrom, 0);
		pulseid = g_timeout_add(50, pulseframe, NULL);
	}
	/* pkexec's password dialog takes the keyboard and pointer: let go of
	 * them while a switch runs, and take them back after */
	if (wsurf && pw.profilebusy != !grabbed) {
		grabbed = !pw.profilebusy;
		dv_wpanelhold(wsurf, grabbed);
	} else if (win && pw.profilebusy && grabbed) {
		XUngrabKeyboard(dpy, CurrentTime);
		XUngrabPointer(dpy, CurrentTime);
		XFlush(dpy);
		grabbed = 0;
	} else if (win && !pw.profilebusy && !grabbed) {
		grab();
	}
	redraw();
}

static void
choose(int i)
{
	if (i < 0 || i >= NPROFILES || !pw.profiles)
		return;
	profileindex = i;
	backend->setprofile(i);
}

static void
keyact(KeySym sym)
{
	int dx = 0;

	switch (sym) {
	case XK_Escape:
		quit();
		return;
	case XK_Right: case XK_l: case XK_Down: case XK_j:
		dx = 1;
		break;
	case XK_Left: case XK_h: case XK_Up: case XK_k:
		dx = -1;
		break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		if (cursoron)
			choose(profileindex);
		break;
	}
	/* the first move only shows the cursor */
	if (dx && pw.profiles) {
		if (!cursoron)
			cursoron = 1;
		else
			profileindex = profileindex + dx < 0 ? 0 : profileindex + dx >= NPROFILES ? NPROFILES - 1
			                                                                     : profileindex + dx;
	}
	redraw();
}

static void
keypress(XKeyEvent *e)
{
	if (dv_xlevelkey(e))
		return;
	keyact(XLookupKeysym(e, 0));
}

static void
motion(double x, double y)
{
	int i, was = hovered;

	px = x, py = y;
	hovered = dv_in(chartbox, x, y) ? (int)fmin(23, fmax(0, floor((x - chartbox.x) / (cw / 24)))) : -1;
	for (i = 0; i < NPROFILES; i++)
		if (dv_in(profilebox[i], x, y) && (!cursoron || profileindex != i)) {
			cursoron = 1, profileindex = i;
			redraw();
		}
	if (hovered != was)
		redraw();
}

static void
press(int x, int y, unsigned int button)
{
	int i;

	if (x < 0 || y < 0 || x >= width || y >= winh) {
		quit();
		return;
	}
	if (button != Button1)
		return;
	for (i = 0; i < NPROFILES; i++)
		if (dv_in(profilebox[i], x, y))
			choose(i);
	redraw();
}

static void
xevent(XEvent *ev, void *data)
{
	dv_xunits(ev, xk);
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			redraw();
		break;
	case KeyPress:
		keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		px = py = -1;
		if (hovered >= 0)
			hovered = -1, redraw();
		break;
	}
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------- main */

static void
place(void)
{
	int x, mx, my, mw, mh;

	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	x = anchor - width / 2;
	if (x > mx + mw - width - edge)
		x = mx + mw - width - edge;
	if (x < mx + edge)
		x = mx + edge;
	winx = x;
	winy = my + barheight + bargap;
}

/* ------------------------------------------------------------------ Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	int x;

	if (!w || !h)
		quit(); /* its output went away */
	if (!anchorset)
		anchor = w / 2;
	x = anchor - width / 2;
	if (x > w - width - edge)
		x = w - width - edge;
	if (x < edge)
		x = edge;
	winx = x;
	winy = barheight + bargap;
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		/* the key's own symbol, as XLookupKeysym(e, 0): h and H alike */
		keyact(e->sym >= 'A' && e->sym <= 'Z' ? e->sym + 32 : e->sym);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		px = py = -1;
		if (hovered >= 0)
			hovered = -1, redraw();
		break;
	}
}

static int
wmain(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr;

	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;
	cr = context(tmp);
	winh = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-power", wconfigure, NULL);
	grabbed = 1;
	g_timeout_add(phrasems, nextphrase, NULL);
	g_timeout_add(refreshms, refreshtick, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	powerchanged();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
	int i, xarg = -1, rx, ry, wx, wy;
	unsigned int mask;
	Window dummy;
	cairo_t *cr;
	cairo_surface_t *tmp;

	backend = &upower;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--demo"))
			backend = &demo;
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: sxn-power [--demo] [x]\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-power: can't open the Wayland display\n", stderr);
			return 1;
		}
		dv_themedefaults(&theme);
		dv_themeload(&theme);
		if (!backend->start()) {
			fputs("sxn-power: UPower isn't answering\n", stderr);
			return 1;
		}
		anchorset = xarg >= 0 || barx;
		anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : 0;
		return wmain();
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-power: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	if (!backend->start()) {
		fputs("sxn-power: UPower isn't answering\n", stderr);
		return 1;
	}

	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	anchor = (int)((xarg >= 0 ? xarg : barx ? atoi(barx) : rx) / xk); /* on the root: pixels */
	place();
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;

	dv_xvisual(dpy, screen, &vis);
	tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cr = context(tmp);
	winh = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, width, winh, xk, "sxn-power", "DROPDOWN_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = dv_xsurface(dpy, win, vis.visual, width, winh, xk);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grab();
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-power: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_xwatch(dpy, xevent, NULL);
	g_timeout_add(phrasems, nextphrase, NULL);
	g_timeout_add(refreshms, refreshtick, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	powerchanged();
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
