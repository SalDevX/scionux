/* devos-network: Omarchy's network panel (shell/plugins/panels/network),
 * dropping from the bar under the button that opened it.
 *
 *   devos-network [--demo] [x]
 *
 * x is where along the bar to open (devos-bar passes DEVOS_BAR_X); without
 * either, under the pointer. --demo shows invented networks (demo.c) and
 * touches nothing real. Escape or a click outside closes it.
 *
 * The panel draws Net (net.h) and asks its backend for changes; it keeps no
 * network state of its own beyond what's on screen: the keyboard cursor, the
 * passphrase being typed, the list's order and scroll. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <glib.h>
#include <glib-unix.h>
#include <math.h>
#include <qrencode.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "devos.h"
#include "net.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

/* Omarchy's glyphs (Model.js, Panel.qml) */
static const char *wifiglyphs[] = { "\U000f092f", "\U000f091f", "\U000f0922", "\U000f0925", "\U000f0928" };
#define GL_WIFIRESTRICTED "\U000f0929"
#define GL_ETHERNET       "\U000f0200"
#define GL_ETHERRESTRICT  "\U000f0202"
#define GL_OFFLINE        "\U000f092e"
#define GL_QR             "\U000f0432"
#define GL_SPEED          "\U000f04c5"
#define GL_PORTAL         "\U000f03cc"
#define GL_FORGET         "\U000f0159"
#define GL_LOCK           "\U000f033e"
#define GL_EYEOFF         "\U000f0209"
#define GL_EYE            "\U000f0208"
#define GL_CHECK          "\U000f012c"
#define GL_CANCEL         "✕"
#define GL_SETTINGS       "\U000f0493"

Net net;
static const Backend *backend;

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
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
static int anchorset, outh;

/* what can be pointed at, as drawn last */
enum { H_QR, H_SPEED, H_SWITCH, H_PORTAL, H_COPYIP, H_COPYGW, H_BANDAUTO, H_BAND, H_DNS,
       H_ROW, H_FORGET, H_GEAR, H_OPT, H_PRIO, H_REVEAL, H_SUBMIT, H_CANCEL, H_PASS, H_IDENT, H_LIST };
typedef struct {
	DvRect r;
	int kind, index;
	const char *tip;
} Hit;
static Hit hits[MAXNETS * 3 + 64];
static int nhits;
static DvRect listbox;                /* the list's clip */
static double listfull;               /* its whole height, scrolled or not */

/* the keyboard cursor, as Omarchy's: which section, and where in it; the
 * pointer moves it too */
enum { S_HEADER, S_PORTAL, S_BAND, S_DNS, S_WIFI };
static int cursoron, section = S_DNS, headerindex, bandindex, bandauto = 1, dnsindex, selected = -1;
static int forgetfocus, gearfocus;

/* the passphrase prompt, open under one row */
static char promptssid[sizeof net.nets[0].ssid];
static int promptopen, revealed, identfocus;
static char pass[256], ident[256];
static int failshown;                 /* the prompt's "Wrong password", for 2s */
static int promptsave;                /* the prompt changes a saved password, without joining */

/* a saved network's settings, open under its row: auto-connect, metered,
 * priority and, for a secured one, its password; optfocus is the cursor in
 * it (OPT_* for the switches and the priority, OPT_PASS for the button, -1
 * on the row itself) and priofocus the priority pill under it */
#define OPT_PASS 3
static char drawerssid[sizeof net.nets[0].ssid];
static int draweropen, optfocus = -1, priofocus;
static const char *priolabels[] = { "Low", "Normal", "High" };
static char shownsaved[sizeof net.savedssid];  /* the "Saved" being shown */

/* the list's order while open: first seen first, so rows don't move under
 * the pointer; a network moves only between known and other */
static char order[MAXNETS][sizeof net.nets[0].ssid];
static int norder;
static int rows[MAXNETS], nrows;      /* indexes into net.nets, in order */
static double scroll;

static int phrase;
static double switchon = -1;          /* the Wi-Fi switch's knob, sliding */
static struct timespec switchfrom;

/* the QR code overlay (Omarchy's wifiqr panel): the window covers the
 * monitor while it shows */
enum { QR_OFF, QR_LOADING, QR_SHOWN, QR_FAILED };
static int qrstate;
static QRcode *qr;
static char qrssid[sizeof net.name], qrpass[256], qrerror[128];
static int qrsecured, qrreveal;
static DvRect qrpassbox, qrcontent;
static int monx, mony, monw, monh;

static int tiphit = -1;               /* the hit whose tooltip shows */
static guint tipid;

static void keepinview(void);

/* ------------------------------------------------------------------ model */

static int
needscreds(const Wifi *w)
{
	return w->security != SEC_OPEN && w->security != SEC_OWE;
}

/* a saved network whose settings drawer is open */
static int
draweron(const Wifi *w)
{
	return draweropen && !strcmp(drawerssid, w->ssid);
}

static int
prompton(const Wifi *w)
{
	return promptopen && !strcmp(promptssid, w->ssid);
}

static int
saving(const Wifi *w)
{
	return *net.savingssid && !strcmp(net.savingssid, w->ssid);
}

/* the drawer's items in order, for the cursor: the password's only for a
 * network that has one */
static int
draweritems(const Wifi *w)
{
	return needscreds(w) ? 4 : 3;
}

static int
restricted(void)
{
	return net.kind != KIND_NONE && (net.reach == REACH_PORTAL || net.reach == REACH_LIMITED);
}

static int
portal(void)
{
	return net.kind != KIND_NONE && net.reach == REACH_PORTAL;
}

static int
connecting(void)
{
	return net.action == ACT_CONNECT;
}

static const char *
wifiglyph(int strength)
{
	return wifiglyphs[strength >= 60 ? 4 : strength >= 50 ? 3 : strength >= 40 ? 2 : strength >= 15 ? 1 : 0];
}

static const char *
heroglyph(void)
{
	if (net.kind == KIND_WIFI)
		return restricted() ? GL_WIFIRESTRICTED : wifiglyph(net.signal);
	if (net.kind == KIND_ETHERNET)
		return restricted() ? GL_ETHERRESTRICT : GL_ETHERNET;
	return GL_OFFLINE;
}

static Wifi *
connectedwifi(void)
{
	int i;

	for (i = 0; i < net.nnets; i++)
		if (net.nets[i].connected)
			return &net.nets[i];
	return NULL;
}

static int
canshare(void)
{
	Wifi *w = connectedwifi();

	return net.kind == KIND_WIFI && w && w->known && w->security != SEC_EAP;
}

/* Omarchy's speed test needs its own client; the button shows only with
 * devos-network-speedtest on PATH. */
static int
canspeed(void)
{
	static int have = -1;
	char *p;

	if (have < 0) {
		p = g_find_program_in_path("devos-network-speedtest");
		have = p != NULL;
		g_free(p);
	}
	return have && *net.iface != '\0';
}

static int
cantoggle(void)
{
	return net.nm && net.station;
}

static int
headercount(void)
{
	return canshare() + canspeed() + cantoggle();
}

static const char *
bandeffective(void)
{
	return *net.pendingband ? net.pendingband : net.bandsel;
}

static int
bandpinned(void)
{
	return strcmp(bandeffective(), "auto") != 0;
}

static int
canband(void)
{
	return (net.kind == KIND_WIFI || *net.pendingband || connecting()) && (net.nbands > 1 || bandpinned());
}

static const char *
dnseffective(void)
{
	return *net.pendingdns ? net.pendingdns : net.dns;
}

/* Rows in the order kept for this opening: connected, then known, then the
 * rest, each group in the order first seen (strongest first among those
 * seen together). */
static int
bysignal(const void *a, const void *b)
{
	const Wifi *x = &net.nets[*(const int *)a], *y = &net.nets[*(const int *)b];

	return x->signal != y->signal ? y->signal - x->signal : strcmp(x->ssid, y->ssid);
}

static void
sortrows(void)
{
	int fresh[MAXNETS], nfresh = 0, i, j, g, group;
	char cursorssid[sizeof net.nets[0].ssid] = "";
	int hadcursor = selected >= 0 && selected < nrows;

	/* the cursor stays on its network, wherever that moves (cursorSsid) */
	if (hadcursor)
		snprintf(cursorssid, sizeof cursorssid, "%s", net.nets[rows[selected]].ssid);

	for (i = 0; i < net.nnets; i++) {
		for (j = 0; j < norder && strcmp(order[j], net.nets[i].ssid); j++)
			;
		if (j == norder)
			fresh[nfresh++] = i;
	}
	qsort(fresh, nfresh, sizeof *fresh, bysignal);
	for (i = 0; i < nfresh && norder < MAXNETS; i++)
		snprintf(order[norder++], sizeof order[0], "%s", net.nets[fresh[i]].ssid);
	nrows = 0;
	for (g = 0; g < 4; g++)
		for (j = 0; j < norder; j++)
			for (i = 0; i < net.nnets; i++) {
				if (strcmp(order[j], net.nets[i].ssid))
					continue;
				group = net.nets[i].connected ? 0 : !net.nets[i].inrange ? 3 : net.nets[i].known ? 1 : 2;
				if (group == g)
					rows[nrows++] = i;
				break;
			}
	if (hadcursor)
		for (i = 0; i < nrows; i++)
			if (!strcmp(net.nets[rows[i]].ssid, cursorssid)) {
				selected = i;
				break;
			}
	if (selected >= nrows)
		selected = nrows - 1;
	if (forgetfocus && (selected < 0 || !net.nets[rows[selected]].known || net.nets[rows[selected]].connected))
		forgetfocus = 0;
	if (gearfocus && (selected < 0 || !net.nets[rows[selected]].known))
		gearfocus = 0;
	/* a forgotten network's drawer goes with it */
	if (draweropen) {
		for (i = 0; i < nrows && strcmp(net.nets[rows[i]].ssid, drawerssid); i++)
			;
		if (i == nrows || !net.nets[rows[i]].known)
			draweropen = 0, optfocus = -1;
	}
}

static const char *
sectiontitle(int r)
{
	Wifi *w = &net.nets[rows[r]], *prev = r > 0 ? &net.nets[rows[r - 1]] : NULL;

	if (!w->inrange && !w->connected)
		return r == 0 || prev->inrange || prev->connected ? "SAVED, OUT OF RANGE" : NULL;
	if ((w->known || w->connected) && r == 0)
		return "KNOWN NETWORKS";
	if (!w->known && !w->connected && (r == 0 || prev->known || prev->connected))
		return "OTHER NETWORKS";
	return NULL;
}

/* ------------------------------------------------------------- formatting */

static void
formatbytes(double n, char *out, size_t size)
{
	if (n < 1024)
		snprintf(out, size, "%.0f B", n);
	else if (n < 1024 * 1024)
		snprintf(out, size, "%.1f KB", n / 1024);
	else if (n < 1024.0 * 1024 * 1024)
		snprintf(out, size, "%.1f MB", n / (1024 * 1024));
	else
		snprintf(out, size, "%.2f GB", n / (1024.0 * 1024 * 1024));
}

/* Model.js: ping and loss read "--" until a probe comes back and while the
 * internet can't be reached; the latency is the mean of the last five. */
static int
pingreadable(void)
{
	if (net.reach == REACH_PORTAL || net.reach == REACH_LIMITED || net.reach == REACH_NONE)
		return 0;
	return net.npings > 0;
}

static double
pingmean(void)
{
	double sum = 0;
	int i, n = 0;

	for (i = net.npings > 5 ? net.npings - 5 : 0; i < net.npings; i++)
		if (net.ping[i] >= 0)
			sum += net.ping[i], n++;
	return n ? sum / n : -1;
}

static int
pingloss(void)
{
	int i, lost = 0;

	for (i = 0; i < net.npings; i++)
		lost += net.ping[i] < 0;
	return net.npings ? (int)round(100.0 * lost / net.npings) : 0;
}

static void
upper(char *s)
{
	for (; *s; s++)
		if (*s >= 'a' && *s <= 'z')
			*s -= 32;
}

/* A cairo context to measure or draw with. Metric hinting off: Qt keeps a
 * font's fractional advances (JetBrains Mono at 11px is 6.6px a character,
 * not hinting's 7), and Omarchy's layout is measured that way; with hinting
 * the details grid would come out 20px wider than the card. */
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

/* ----------------------------------------------------------------- layout */

static void
addhit(DvRect r, int kind, int index, const char *tip)
{
	if (nhits < (int)LENGTH(hits))
		hits[nhits++] = (Hit){ r, kind, index, tip };
}

static int
pointed(int kind, int index)
{
	int i;

	for (i = nhits - 1; i >= 0; i--)
		if (dv_in(hits[i].r, px, py) && (hits[i].kind != H_LIST))
			return hits[i].kind == kind && hits[i].index == index;
	return 0;
}

static int
headerhot(int which)
{
	int qr = canshare() ? 0 : -1, speed = canspeed() ? canshare() : -1;
	int toggle = cantoggle() ? canshare() + canspeed() : -1;
	int idx = which == H_QR ? qr : which == H_SPEED ? speed : toggle;

	return cursoron && section == S_HEADER && headerindex == idx;
}

/* The hero: the connection's glyph, its name and state, and the actions. */
static double
hero(cairo_t *cr, double y, int draw)
{
	const char *glyph = heroglyph();
	double ab = dv_iconbuttonsize((int)(DV_SUBTITLE * 1.5)), sw, sh, aw = 0, h, x;
	char title[256], meta[64] = "";
	int n = 0;

	dv_switchsize(22, 6, &sw, &sh);
	if (canshare())
		aw += ab, n++;
	if (canspeed())
		aw += ab, n++;
	if (cantoggle())
		aw += sw, n++;
	if (n > 1)
		aw += (n - 1) * 8;

	/* the title, with the ethernet link's speed after it */
	if (connecting())
		snprintf(title, sizeof title, "%s", *net.actionssid ? net.actionssid : "Hidden");
	else if (net.kind == KIND_WIFI)
		snprintf(title, sizeof title, "%s", *net.name ? net.name : "Wi-Fi");
	else if (net.kind == KIND_ETHERNET && net.speed >= 1000)
		snprintf(title, sizeof title, "Ethernet (%g%s)", net.speed / 1000.0, "gbit");
	else if (net.kind == KIND_ETHERNET && net.speed > 0)
		snprintf(title, sizeof title, "Ethernet (%dmbit)", net.speed);
	else if (net.kind == KIND_ETHERNET)
		snprintf(title, sizeof title, "Ethernet");
	else
		snprintf(title, sizeof title, "%s", *net.iface ? net.iface : "Disconnected");
	if (connecting())
		snprintf(meta, sizeof meta, "CONNECTING…");
	else if (portal())
		*meta = '\0'; /* the sign-in button right below says it */
	else if (restricted())
		snprintf(meta, sizeof meta, "LIMITED INTERNET ACCESS");
	else if (net.kind != KIND_NONE)
		snprintf(meta, sizeof meta, "%s", phrases[phrase % LENGTH(phrases)]);
	else
		snprintf(meta, sizeof meta, "NOT CONNECTED");
	upper(meta);

	h = dv_hero(cr, &theme, font, ox, y, cw, glyph, restricted() ? theme.urgent : theme.fg, net.nm ? 1 : 0.5,
	            title, meta, restricted() ? theme.urgent : NULL, 1, aw, aw > 0 ? sh : 0, draw);
	if (!draw)
		return h;

	x = ox + cw - aw;
	if (canshare()) {
		DvRect r = { x, y + (h - ab) / 2, ab, ab };
		dv_iconbutton(cr, &theme, font, r, GL_QR, (int)(DV_SUBTITLE * 1.5),
		              headerhot(H_QR) ? DV_HOT : 0);
		addhit(r, H_QR, 0, "Show QR code");
		x += ab + 8;
	}
	if (canspeed()) {
		DvRect r = { x, y + (h - ab) / 2, ab, ab };
		dv_iconbutton(cr, &theme, font, r, GL_SPEED, (int)(DV_SUBTITLE * 1.5),
		              headerhot(H_SPEED) ? DV_HOT : 0);
		addhit(r, H_SPEED, 0, "Run a speed test");
		x += ab + 8;
	}
	if (cantoggle()) {
		double on = switchon >= 0 ? switchon : net.wifion;
		DvRect r = { x, y + (h - sh) / 2, sw, sh };

		dv_switch(cr, &theme, r.x, r.y, 22, 6, on, headerhot(H_SWITCH) ? DV_HOT : 0);
		addhit(r, H_SWITCH, 0, net.wifion ? "Turn Wi-Fi off" : "Turn Wi-Fi on");
	}
	return h;
}

/* "Sign into network", in the urgent colour, when a portal holds the link. */
static double
portalbutton(cairo_t *cr, double y, int draw)
{
	double h = dv_textheight(cr, font, DV_BODY) + 20 + 2, th, tw, gw, x;
	DvRect r = { ox, y, cw, h };
	int hot = cursoron && section == S_PORTAL;

	if (!draw)
		return h;
	dv_box(cr, r, DV_RADIUS, theme.urgent, hot ? DV_FILLHOT : DV_FILLCHOSEN, hot ? DV_LINEHOT : DV_LINEIDLE);
	gw = dv_textwidth(cr, font, GL_PORTAL, DV_TITLE, PANGO_WEIGHT_NORMAL);
	tw = dv_textwidth(cr, font, "Sign into network", DV_BODY, PANGO_WEIGHT_NORMAL);
	x = ox + (cw - gw - 8 - tw) / 2;
	dv_rgba(cr, theme.urgent, 1);
	th = dv_textheight(cr, font, DV_TITLE);
	dv_label(cr, font, GL_PORTAL, DV_TITLE, PANGO_WEIGHT_NORMAL, x, y + (h - th) / 2, 0, DV_LEFT);
	th = dv_textheight(cr, font, DV_BODY);
	dv_label(cr, font, "Sign into network", DV_BODY, PANGO_WEIGHT_NORMAL, x + gw + 8, y + (h - th) / 2, 0, DV_LEFT);
	addhit(r, H_PORTAL, 0, NULL);
	return h;
}

/* The details grid: four columns, labels dimmed, values right-aligned. */
static double
details(cairo_t *cr, double y, int draw)
{
	static const char *labels[] = { "Ping", "Packet Loss", "Receiving", "Sending",
	                                 "Downloaded", "Uploaded", "IP Address", "Gateway" };
	char values[8][64];
	double rowh = dv_textheight(cr, font, DV_BODYSMALL), l1 = 0, l2 = 0, v1 = 0, v2 = 0, extra, gap, vw, x;
	int i, lossy = pingreadable() && pingloss() > 0;

	if (!draw)
		return 4 * rowh + 3 * DV_LABELGAP;

	if (!pingreadable()) {
		snprintf(values[0], sizeof values[0], "--");
		snprintf(values[1], sizeof values[1], "--");
	} else {
		double m = pingmean();

		if (m < 0)
			snprintf(values[0], sizeof values[0], "Timeout");
		else
			snprintf(values[0], sizeof values[0], m > 0 && m < 10 ? "%.1f ms" : "%.0f ms", m);
		snprintf(values[1], sizeof values[1], "%d%%", pingloss());
	}
	if (net.havestats) {
		formatbytes(net.rxrate, values[2], sizeof values[2] - 2);
		strcat(values[2], "/s");
		formatbytes(net.txrate, values[3], sizeof values[3] - 2);
		strcat(values[3], "/s");
		formatbytes(net.rx, values[4], sizeof values[4]);
		formatbytes(net.tx, values[5], sizeof values[5]);
	} else {
		for (i = 2; i < 6; i++)
			snprintf(values[i], sizeof values[i], "--");
	}
	snprintf(values[6], sizeof values[6], "%s", *net.ip ? net.ip : "--");
	snprintf(values[7], sizeof values[7], "%s", *net.gateway ? net.gateway : "--");

	/* GridLayout: each column its widest cell, then the two value columns
	 * (fillWidth) share what's left, or give up what's missing, evenly */
	for (i = 0; i < 8; i += 2) {
		l1 = fmax(l1, dv_textwidth(cr, font, labels[i], DV_BODYSMALL, PANGO_WEIGHT_NORMAL));
		l2 = fmax(l2, dv_textwidth(cr, font, labels[i + 1], DV_BODYSMALL, PANGO_WEIGHT_NORMAL));
		/* a pixel over: pango's widths are rounded, and a hair short cuts */
		v1 = fmax(v1, dv_textwidth(cr, font, values[i], DV_BODYSMALL, PANGO_WEIGHT_NORMAL) + 1);
		v2 = fmax(v2, dv_textwidth(cr, font, values[i + 1], DV_BODYSMALL, PANGO_WEIGHT_NORMAL) + 1);
	}
	/* past that, the three gaps give way, down to 8px each, before
	 * anything is cut: the values are right-aligned, so a gap is only air,
	 * and an address shouldn't lose its last digits to it */
	gap = 20;
	extra = (cw - l1 - v1 - l2 - v2 - 3 * gap) / 2;
	if (extra < 0) {
		gap = fmax(8, gap + 2 * extra / 3);
		extra = (cw - l1 - v1 - l2 - v2 - 3 * gap) / 2;
	}
	v1 += extra;
	v2 += extra;
	for (i = 0; i < 8; i++) {
		double ry = y + (i / 2) * (rowh + DV_LABELGAP);

		vw = i % 2 ? v2 : v1;
		x = ox + (i % 2 ? l1 + v1 + 2 * gap : 0);
		dv_rgba(cr, theme.fg, 0.6);
		dv_label(cr, font, labels[i], DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, ry, 0, DV_LEFT);
		x += (i % 2 ? l2 : l1) + gap + vw;
		dv_rgba(cr, i < 2 && lossy ? theme.urgent : theme.fg, 1);
		dv_label(cr, font, values[i], DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, ry, vw, DV_RIGHT);
		if (i >= 6 && strcmp(values[i], "--"))
			addhit((DvRect){ x - vw, ry, vw, rowh }, i == 6 ? H_COPYIP : H_COPYGW, 0,
			       i == 6 ? "Copy IP" : "Copy gateway");
	}
	return 4 * rowh + 3 * DV_LABELGAP;
}

static void
bandlabel(const char *band, char *out, size_t size)
{
	if (!strcmp(band, "auto"))
		snprintf(out, size, "Auto");
	else
		snprintf(out, size, "%sghz", band);
}

/* The band: its header line with Automatic and a small switch, and the
 * bands as pills while one is pinned. */
static double
bandsection(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), sw, sh, pillh, h, x, cell, autow;
	char title[64], label[16];
	int i, state;

	dv_switchsize(round(DV_CAPTION * 1.2), 3, &sw, &sh);
	pillh = dv_buttonheight(cr, font, DV_BODYSMALL, DV_PADY + 2);
	h = fmax(headh, sh);
	if (!draw)
		return h + (bandpinned() ? 10 + pillh : 0);

	if (bandpinned() || !*net.band) {
		snprintf(title, sizeof title, "WI-FI BAND");
	} else {
		bandlabel(net.band, label, sizeof label);
		upper(label);
		snprintf(title, sizeof title, "WI-FI BAND: %s", label);
	}
	dv_header(cr, &theme, font, title, ox, y + (h - headh) / 2);
	autow = dv_textwidth(cr, font, "AUTOMATIC", DV_CAPTION, PANGO_WEIGHT_BOLD);
	x = ox + cw - sw;
	{
		DvRect r = { x, y + (h - sh) / 2 + ceil(DV_CAPTION * 0.15) / 2, sw, sh };

		state = cursoron && section == S_BAND && bandauto ? DV_HOT : 0;
		dv_switch(cr, &theme, r.x, r.y, round(DV_CAPTION * 1.2), 3, bandpinned() ? 0 : 1,
		          state | (*net.pendingband ? DV_DISABLED : 0));
		bandlabel(net.band, label, sizeof label);
		addhit(r, H_BANDAUTO, 0, bandpinned() ? "Let Wi-Fi pick the band" : NULL);
	}
	dv_header(cr, &theme, font, "AUTOMATIC", x - 6 - autow, y + (h - headh) / 2);
	if (!bandpinned())
		return h;

	y += h + 10;
	cell = (cw - 6 * (net.nbands - 1)) / (net.nbands > 0 ? net.nbands : 1);
	for (i = 0; i < net.nbands; i++) {
		DvRect r = { ox + i * (cell + 6), y, cell, pillh };

		state = DV_BORDERED;
		if (!strcmp(net.band, net.bands[i]))
			state |= DV_ACTIVE;
		if (!strcmp(bandeffective(), net.bands[i]))
			state |= DV_CHOSEN;
		if (cursoron && section == S_BAND && !bandauto && bandindex == i)
			state |= DV_HOT;
		bandlabel(net.bands[i], label, sizeof label);
		dv_button(cr, &theme, font, r, label, DV_BODYSMALL, state);
		addhit(r, H_BAND, i, NULL);
	}
	return h + 10 + pillh;
}

static double
dnssection(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), pillh, cell;
	int i, n = LENGTH(dnsproviders), state;

	pillh = dv_buttonheight(cr, font, DV_BODYSMALL, DV_PADY + 2);
	if (!draw)
		return headh + 10 + pillh;
	dv_header(cr, &theme, font, "DNS PROVIDER", ox, y);
	y += headh + 10;
	cell = (cw - 6 * (n - 1)) / n;
	for (i = 0; i < n; i++) {
		DvRect r = { ox + i * (cell + 6), y, cell, pillh };

		state = DV_BORDERED;
		if (!strcmp(dnseffective(), dnsproviders[i]))
			state |= DV_ACTIVE;
		if (cursoron && section == S_DNS && dnsindex == i)
			state |= DV_HOT;
		dv_button(cr, &theme, font, r, dnsproviders[i], DV_BODYSMALL, state);
		addhit(r, H_DNS, i, !strcmp(dnsproviders[i], "DHCP") ? "Use DNS from DHCP"
		       : !strcmp(dnsproviders[i], "Custom") ? "Set custom DNS servers" : NULL);
	}
	return headh + 10 + pillh;
}

/* one network's row: what it says under its name, and in what colour */
static const char *
rowstatus(Wifi *w, int *urgent, int *dim)
{
	int busy = net.action != ACT_NONE && !strcmp(net.actionssid, w->ssid);
	int failed = *net.failure && !strcmp(net.failssid, w->ssid);

	*urgent = *dim = 0;
	if (prompton(w) && !promptsave)
		return *dim = !busy && !failed && !w->connected, NULL;
	if (saving(w))
		return *dim = !w->connected, "Saving…";
	if (busy)
		return net.action == ACT_CONNECT ? "Connecting…" : net.action == ACT_DISCONNECT
		       ? "Disconnecting…" : "Forgetting…";
	if (failed)
		return *urgent = 1, net.failure;
	if (w->connected && net.kind == KIND_WIFI && portal())
		return *urgent = 1, "Sign-in required";
	if (*net.savedssid && !strcmp(net.savedssid, w->ssid))
		return *dim = !w->connected, w->connected ? "Connected · Saved" : "Saved";
	if (w->connected)
		return "Connected";
	*dim = 1;
	if (!w->inrange)
		return w->known && !w->autoconnect ? "Out of range · Won't join automatically" : "Out of range";
	if (w->known && !w->autoconnect)
		return "Won't join automatically";
	return NULL;
}

static double drawer(cairo_t *cr, Wifi *w, double x, double y, double width, int draw);

static double
rowheight(cairo_t *cr, Wifi *w)
{
	int urgent, dim;
	double info = dv_textheight(cr, font, DV_BODY), h;

	if (rowstatus(w, &urgent, &dim))
		info += 1 + dv_textheight(cr, font, DV_CAPTION);
	h = fmax(dv_textheight(cr, font, DV_TITLE), info) + DV_ROWPADX;
	if (prompton(w))
		h += 4 + (w->security == SEC_EAP ? dv_fieldheight(cr, font, DV_PADY) + 4 : 0)
		     + dv_fieldheight(cr, font, DV_PADY) + DV_GAP + 6;
	else if (draweron(w))
		h += 4 + drawer(cr, w, 0, 0, 0, 0) + 8;
	return h;
}

/* The prompt under a row: the identity for an enterprise network, the
 * passphrase, and show, connect and cancel; or how the attempt is going. */
static void
prompt(cairo_t *cr, Wifi *w, double x, double y, double width)
{
	double fh = dv_fieldheight(cr, font, DV_PADY), b = dv_iconbuttonsize(DV_TITLE), aw = 3 * b + 4, ay;
	int busy = promptsave ? saving(w) : net.action == ACT_CONNECT && !strcmp(net.actionssid, w->ssid);
	DvRect r;

	if (busy || failshown) {
		double th = dv_textheight(cr, font, DV_BODYSMALL);
		r = (DvRect){ x, y + (fh + DV_GAP - DV_CONTROLH) / 2 - (DV_GAP / 2.0), width, DV_CONTROLH };
		if (w->security == SEC_EAP)
			r.y += (fh + 4) / 2;
		dv_box(cr, r, DV_RADIUS, theme.fg, DV_FILLIDLE, DV_LINEIDLE);
		dv_rgba(cr, failshown ? theme.urgent : theme.fg, 1);
		dv_label(cr, font, failshown ? "Wrong password" : promptsave ? "Saving…" : "Connecting…", DV_BODYSMALL,
		         PANGO_WEIGHT_NORMAL,
		         x + width / 2, r.y + (r.h - th) / 2, 0, DV_CENTER);
		return;
	}
	if (w->security == SEC_EAP) {
		r = (DvRect){ x, y, width - aw - 6, fh };
		dv_field(cr, &theme, font, r, DV_GAP, ident, "Identity (user@domain)", 0,
		         (identfocus ? DV_FOCUS : 0) | (dv_in(r, px, py) ? DV_HOT : 0));
		addhit(r, H_IDENT, 0, NULL);
		y += fh + 4;
	}
	r = (DvRect){ x, y, width - aw - 6, fh };
	dv_field(cr, &theme, font, r, DV_GAP, pass, promptsave ? "New passphrase" : "Passphrase", !revealed,
	         (!identfocus ? DV_FOCUS : 0) | (dv_in(r, px, py) ? DV_HOT : 0));
	addhit(r, H_PASS, 0, NULL);
	ay = y + (fh - b) / 2;
	r = (DvRect){ x + width - aw, ay, b, b };
	dv_iconbutton(cr, &theme, font, r, revealed ? GL_EYEOFF : GL_EYE, DV_TITLE, pointed(H_REVEAL, 0) ? DV_HOT : 0);
	addhit(r, H_REVEAL, 0, revealed ? "Hide password" : "Show password");
	r.x += b + 2;
	dv_iconbutton(cr, &theme, font, r, GL_CHECK, DV_TITLE,
	              (!*pass || (w->security == SEC_EAP && !*ident)) ? DV_DISABLED
	              : pointed(H_SUBMIT, 0) ? DV_HOT : 0);
	addhit(r, H_SUBMIT, 0, promptsave ? "Save password" : "Connect");
	r.x += b + 2;
	dv_iconbutton(cr, &theme, font, r, GL_CANCEL, DV_BODYSMALL, pointed(H_CANCEL, 0) ? DV_HOT : 0);
	addhit(r, H_CANCEL, 0, "Cancel");
}

/* is the cursor or the pointer on a drawer item */
static int
optpointed(int option)
{
	return cursoron && section == S_WIFI && optfocus == option;
}

/* The settings drawer under a saved network's row: Join automatically and
 * Metered as switches, Priority as three pills, and Change password for a
 * secured network. Returns its height; with draw 0 it only measures. */
static double
drawer(cairo_t *cr, Wifi *w, double x, double y, double width, int draw)
{
	/* in OPT_* order, which is the cursor's */
	static const char *labels[] = { "Join automatically", "Priority", "Metered connection" };
	double sw, sh, pillh = dv_buttonheight(cr, font, DV_BODYSMALL, DV_PADY), th, ih, pill = 58, top = y;
	int i, n = draweritems(w), busy = saving(w), state, on;

	dv_switchsize(round(DV_CAPTION * 1.2), 3, &sw, &sh);
	th = dv_textheight(cr, font, DV_BODYSMALL);
	ih = fmax(th, fmax(sh, pillh));
	if (!draw)
		return n * ih + (n - 1) * 6;

	for (i = 0; i < n; i++, y += ih + 6) {
		int opt = i;
		DvRect line = { x, y, width, ih };

		if (opt == OPT_PASS) {
			state = DV_BORDERED | (busy ? DV_DISABLED : 0) | (optpointed(OPT_PASS) ? DV_HOT : 0);
			dv_button(cr, &theme, font, line, "Change password…", DV_BODYSMALL, state);
			addhit(line, H_OPT, OPT_PASS, NULL);
			continue;
		}
		dv_rgba(cr, theme.fg, busy ? 0.5 : 1);
		dv_label(cr, font, labels[opt], DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y + (ih - th) / 2,
		         width - (opt == OPT_PRIORITY ? 3 * pill + 8 : sw) - 8, DV_LEFT);
		if (opt == OPT_PRIORITY) {
			for (int k = 0; k < 3; k++) {
				DvRect r = { x + width - (3 - k) * pill - (2 - k) * 4, y + (ih - pillh) / 2, pill, pillh };

				state = DV_BORDERED | (busy ? DV_DISABLED : 0);
				if (w->priority == k - 1)
					state |= DV_ACTIVE;
				if (optpointed(OPT_PRIORITY) && priofocus == k)
					state |= DV_HOT;
				dv_button(cr, &theme, font, r, priolabels[k], DV_BODYSMALL, state);
				addhit(r, H_PRIO, k, k == 2 ? "Join before other saved networks"
				                     : k == 0 ? "Join only when nothing better is around" : NULL);
			}
			continue;
		}
		on = opt == OPT_AUTOCONNECT ? w->autoconnect : w->metered;
		state = (busy ? DV_DISABLED : 0) | (optpointed(opt) ? DV_HOT : 0);
		dv_switch(cr, &theme, x + width - sw, y + (ih - sh) / 2, round(DV_CAPTION * 1.2), 3, on, state);
		addhit(line, H_OPT, opt, opt == OPT_METERED ? "Apps and updates go easy on data" : NULL);
	}
	return y - 6 - top;
}

static void
drawrow(cairo_t *cr, int r, double y, double h)
{
	Wifi *w = &net.nets[rows[r]];
	int urgent, dim, state = 0, isselected = section == S_WIFI && selected == r;
	int canforget = w->known && !w->connected;
	int forgetfocused = isselected && forgetfocus && canforget;
	int gearfocused = isselected && cursoron && gearfocus && w->known;
	int forgetvisible, rightvisible = needscreds(w) || canforget, gearvisible;
	const char *status = rowstatus(w, &urgent, &dim), *glyph;
	double bodyh = h, gh = dv_textheight(cr, font, DV_TITLE), nameh = dv_textheight(cr, font, DV_BODY);
	double infoh = nameh + (status ? 1 + dv_textheight(cr, font, DV_CAPTION) : 0), gw, x, infow;
	DvRect body, right, gear;

	if (prompton(w) || draweron(w))
		bodyh = fmax(gh, infoh) + DV_ROWPADX;
	body = (DvRect){ ox, y, cw, bodyh };
	right = (DvRect){ ox + cw - 10 - 22, y + (bodyh - 22) / 2, 22, 22 };
	gear = right;
	if (rightvisible)
		gear.x -= 22 + 4;
	forgetvisible = canforget && (!needscreds(w) || forgetfocused || dv_in(right, px, py));
	/* the settings button shows on a saved network under the cursor or
	 * pointer, and while its drawer is open */
	gearvisible = w->known && (draweron(w) || gearfocused || (cursoron && isselected) || dv_in(body, px, py));

	if (cursoron && isselected && !forgetfocus && !gearfocus && optfocus < 0)
		state |= DV_HOT;
	if (w->connected)
		state |= DV_CHOSEN;
	/* an open drawer stays framed with its row while the cursor's in it */
	if (draweron(w))
		state |= DV_BORDERED;
	dv_surface(cr, (DvRect){ ox, y, cw, h }, theme.fg, state);

	/* the signal, in the status's colour */
	glyph = w->connected && net.kind == KIND_WIFI && restricted() ? GL_WIFIRESTRICTED : wifiglyph(w->signal);
	if (urgent)
		dv_rgba(cr, theme.urgent, 1);
	else if (dim)
		dv_darker(cr, theme.fg, 1.5, 1);
	else
		dv_rgba(cr, theme.fg, 1);
	gw = dv_textwidth(cr, font, glyph, DV_TITLE, PANGO_WEIGHT_NORMAL);
	dv_label(cr, font, glyph, DV_TITLE, PANGO_WEIGHT_NORMAL, ox + 10, y + (bodyh - gh) / 2, 0, DV_LEFT);

	if (rightvisible && (needscreds(w) || forgetvisible)) {
		if (forgetfocused)
			dv_box(cr, right, DV_RADIUS, theme.urgent, DV_FILLHOT, DV_LINEHOT);
		if (forgetvisible)
			dv_rgba(cr, theme.urgent, 1);
		else
			dv_darker(cr, theme.fg, 1.4, 1);
		dv_label(cr, font, forgetvisible ? GL_FORGET : GL_LOCK, DV_SUBTITLE, PANGO_WEIGHT_NORMAL,
		         right.x + 11, right.y + (22 - dv_textheight(cr, font, DV_SUBTITLE)) / 2, 0, DV_CENTER);
	}
	/* the row first: what's drawn on it is found before it */
	addhit(body, H_ROW, r, NULL);
	if (canforget)
		addhit(right, H_FORGET, r, "Forget network");
	if (gearvisible) {
		if (gearfocused || draweron(w))
			dv_box(cr, gear, DV_RADIUS, theme.fg, gearfocused ? DV_FILLHOT : DV_FILLIDLE,
			       gearfocused ? DV_LINEHOT : DV_LINEIDLE);
		if (gearfocused || draweron(w) || dv_in(gear, px, py))
			dv_rgba(cr, theme.fg, 1);
		else
			dv_darker(cr, theme.fg, 1.4, 1);
		dv_label(cr, font, GL_SETTINGS, DV_SUBTITLE, PANGO_WEIGHT_NORMAL,
		         gear.x + 11, gear.y + (22 - dv_textheight(cr, font, DV_SUBTITLE)) / 2, 0, DV_CENTER);
	}
	if (w->known)
		addhit(gear, H_GEAR, r, draweron(w) ? "Hide settings" : "Network settings");

	x = ox + 10 + gw + 10;
	infow = ox + cw - 10 - (rightvisible ? 22 + 8 : 0) - (w->known ? 22 + 4 : 0) - x;
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, *w->ssid ? w->ssid : "Hidden", DV_BODY, PANGO_WEIGHT_NORMAL, x, y + (bodyh - infoh) / 2,
	         infow, DV_LEFT);
	if (status) {
		if (urgent)
			dv_rgba(cr, theme.urgent, 1);
		else
			dv_rgba(cr, theme.fg, 1);
		dv_label(cr, font, status, DV_CAPTION, PANGO_WEIGHT_NORMAL, x, y + (bodyh - infoh) / 2 + nameh + 1,
		         infow, DV_LEFT);
	}
	if (prompton(w))
		prompt(cr, w, ox + 10, y + bodyh + 4, cw - 20);
	else if (draweron(w))
		drawer(cr, w, ox + 10, y + bodyh + 4, cw - 20, 1);
}

/* The networks: a scrolling list with Known and Other headers. */
static double
list(cairo_t *cr, double y, int draw)
{
	double headh = dv_header(cr, &theme, font, NULL, 0, 0), ry = 0, h;
	const char *title;
	int r;

	listfull = 0;
	for (r = 0; r < nrows; r++) {
		if ((title = sectiontitle(r)))
			listfull += (r > 0 ? 8 : 0) + headh + 4;
		listfull += rowheight(cr, &net.nets[rows[r]]) + (r + 1 < nrows ? 4 : 0);
	}
	h = fmin(listfull, listmax);
	scroll = fmax(0, fmin(scroll, listfull - h));
	if (!draw)
		return h;

	listbox = (DvRect){ ox, y, cw, h };
	addhit(listbox, H_LIST, 0, NULL);
	cairo_save(cr);
	cairo_rectangle(cr, ox - 1, y, cw + 2, h);
	cairo_clip(cr);
	for (r = 0; r < nrows; r++) {
		double rh = rowheight(cr, &net.nets[rows[r]]);

		if ((title = sectiontitle(r))) {
			ry += r > 0 ? 8 : 0;
			if (y + ry - scroll + headh > y && y + ry - scroll < y + h)
				dv_header(cr, &theme, font, title, ox, y + ry - scroll);
			ry += headh + 4;
		}
		if (y + ry - scroll + rh > y && y + ry - scroll < y + h) {
			int before = nhits;

			drawrow(cr, r, y + ry - scroll, rh);
			/* what's scrolled out of the clip can't be pointed at */
			for (int i = before; i < nhits; i++) {
				double top = fmax(hits[i].r.y, y), bottom = fmin(hits[i].r.y + hits[i].r.h, y + h);

				hits[i].r.h = fmax(0, bottom - top);
				hits[i].r.y = top;
			}
		}
		ry += rh + 4;
	}
	cairo_restore(cr);

	/* ScrollBar.AsNeeded: a thin bar while there's more and the pointer is
	 * over the list */
	if (listfull > h && dv_in(listbox, px, py)) {
		double bh = fmax(20, h * h / listfull), by = y + (h - bh) * scroll / (listfull - h);

		dv_roundrect(cr, ox + cw - 3, by, 3, bh, 1.5);
		dv_rgba(cr, theme.fg, 0.3);
		cairo_fill(cr);
	}
	return h;
}

static int
wifisection(void)
{
	return net.station;
}

/* The whole card, top to bottom: returns its content's height. Hits are kept
 * when drawing. */
static double
layout(cairo_t *cr, int draw)
{
	double y = oy, h;
	int first = 1;

#define NEXT(x) do { if (!first) y += 12; first = 0; h = (x); y += h; } while (0)
	if (draw)
		nhits = 0;
	NEXT(hero(cr, y, draw));
	if (portal())
		NEXT(portalbutton(cr, y, draw));
	if (*net.iface || net.kind != KIND_NONE || connecting())
		NEXT(details(cr, y, draw));
	if (canband()) {
		NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
		NEXT(bandsection(cr, y, draw));
	}
	NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
	NEXT(dnssection(cr, y, draw));
	/* Omarchy draws the separator even with nothing under it (Wi-Fi off) */
	if (wifisection() && (nrows || net.scanning)) {
		NEXT((draw ? dv_separator(cr, &theme, ox, y, cw) : (void)0, 1));
		if (net.scanning)
			NEXT((draw ? dv_header(cr, &theme, font, "SCANNING WI-FI…", ox, y) : 0,
			      dv_header(cr, &theme, font, NULL, 0, 0)));
		if (nrows)
			NEXT(list(cr, y, draw));
	}
#undef NEXT
	return y - oy;
}

/* ------------------------------------------------------------------ drawing */

static void
tooltip(cairo_t *cr)
{
	Hit *h;
	double y;

	if (tiphit < 0 || tiphit >= nhits || !hits[tiphit].tip || !dv_in(hits[tiphit].r, px, py))
		return;
	h = &hits[tiphit];
	y = h->r.y + h->r.h + 4;
	if (y + 28 > winh - 4)
		y = h->r.y - 4 - (dv_textheight(cr, font, DV_BODYSMALL) + 2 * DV_PADY + 2);
	dv_tooltip(cr, &theme, font, h->tip, h->r.x + h->r.w / 2, y, 4, width - 4);
}

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	int maxh = (wl ? outh : DisplayHeight(dpy, screen)) - winy - edge;

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	if (h > maxh)
		h = maxh;
	if (h != winh) {
		winh = h;
		if (!wl) {
			XResizeWindow(dpy, win, width, winh);
			cairo_xlib_surface_set_size(surface, width, winh);
		}
	}
}

static void drawqr(void);

static gboolean redrawnow(gpointer data);

static void
draw(void)
{
	cairo_t *cr;

	if (qrstate != QR_OFF) {
		drawqr();
		return;
	}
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
	tooltip(cr);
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

/* ------------------------------------------------------------------- QR */

/* WIFI: payload's escaping (omarchy-network-qr's escape_wifi_qr) */
static void
qrescape(GString *g, const char *v)
{
	for (; *v; v++) {
		if (strchr("\\;,:", *v))
			g_string_append_c(g, '\\');
		g_string_append_c(g, *v);
	}
}

static void
gotsecret(const char *ssid, const char *type, const char *password, int hidden, const char *error)
{
	GString *g;

	if (qrstate == QR_OFF)
		return;
	if (error || !ssid) {
		qrstate = QR_FAILED;
		snprintf(qrerror, sizeof qrerror, "%s", error ? error : "Could not generate the Wi-Fi QR code");
		redraw();
		return;
	}
	g = g_string_new("WIFI:T:");
	g_string_append(g, type);
	g_string_append(g, ";S:");
	qrescape(g, ssid);
	g_string_append(g, ";P:");
	qrescape(g, password);
	g_string_append(g, ";");
	if (hidden)
		g_string_append(g, "H:true;");
	g_string_append(g, ";");
	/* qrencode's defaults, as the CLI omarchy-network-qr runs */
	qr = QRcode_encodeString(g->str, 0, QR_ECLEVEL_L, QR_MODE_8, 1);
	memset(g->str, 0, g->len);
	g_string_free(g, TRUE);
	snprintf(qrssid, sizeof qrssid, "%s", ssid);
	snprintf(qrpass, sizeof qrpass, "%s", password);
	qrsecured = strcmp(type, "nopass") != 0;
	qrstate = qr ? QR_SHOWN : QR_FAILED;
	if (!qr)
		snprintf(qrerror, sizeof qrerror, "Could not generate the Wi-Fi QR code");
	redraw();
}

static void
showqr(void)
{
	qrstate = QR_LOADING;
	qrreveal = 0;
	tiphit = -1;
	if (!wl) {
		dv_xmonitor(dpy, screen, &monx, &mony, &monw, &monh);
		XMoveResizeWindow(dpy, win, monx, mony, monw, monh);
		cairo_xlib_surface_set_size(surface, monw, monh);
	}
	backend->secret(gotsecret);
	redraw();
}

/* The overlay: a scrim over the screen and, in the middle, the network's
 * name, the code on white, how to use it and the password on a click. */
static void
drawqr(void)
{
	static const double white[3] = { 1, 1, 1 }, red[3] = { 1, 0x6b / 255.0, 0x6b / 255.0 };
	cairo_t *cr;
	char name[sizeof qrssid];
	double y, h = 0, w, th, ch;
	int margin = 4, n = qr ? qr->width + 2 * margin : 0, module = n ? (int)fmax(4, floor(240.0 / n)) : 0;
	int i, j;
	PangoLayout *l;
	PangoAttrList *attrs;

	if (wl && !(surface = dv_wbuffer(wsurf))) {
		if (!redrawid) /* both buffers on screen: soon */
			redrawid = g_timeout_add(8, redrawnow, NULL);
		return;
	}
	cr = context(surface);
	th = dv_textheight(cr, font, DV_BODYSMALL), ch = dv_textheight(cr, font, DV_CAPTION);
	snprintf(name, sizeof name, "%s", *qrssid ? qrssid : *net.name ? net.name : "Wi-Fi");
	upper(name);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.78);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* the column's height, to centre it: spacing 16 between what shows */
	h = ch;
	if (qrstate == QR_SHOWN)
		h += 16 + n * module + 16 + th + (qrsecured ? 16 + th : 0);
	else
		h += 16 + th;
	y = round((monh - h) / 2);
	qrcontent = (DvRect){ monw / 2.0 - 170, y, 340, h };

	l = dv_text(cr, font, name, DV_CAPTION, PANGO_WEIGHT_BOLD);
	attrs = pango_attr_list_new();
	pango_attr_list_insert(attrs, pango_attr_letter_spacing_new(2 * PANGO_SCALE));
	pango_layout_set_attributes(l, attrs);
	pango_attr_list_unref(attrs);
	pango_layout_set_width(l, 320 * PANGO_SCALE);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
	dv_rgba(cr, white, 0.55);
	cairo_move_to(cr, monw / 2.0 - 160, y);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	y += ch + 16;

	if (qrstate == QR_LOADING || qrstate == QR_FAILED) {
		dv_rgba(cr, qrstate == QR_FAILED ? red : white, qrstate == QR_FAILED ? 1 : 0.55);
		dv_label(cr, font, qrstate == QR_FAILED ? qrerror : "Generating QR code…", DV_BODYSMALL,
		         PANGO_WEIGHT_NORMAL, monw / 2.0, y, 320, DV_CENTER);
	} else {
		double x0 = round(monw / 2.0 - n * module / 2.0);

		dv_roundrect(cr, x0, y, n * module, n * module, DV_RADIUS);
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, 0x11 / 255.0, 0x11 / 255.0, 0x11 / 255.0);
		for (i = 0; i < qr->width; i++)
			for (j = 0; j < qr->width; j++)
				if (qr->data[i * qr->width + j] & 1)
					cairo_rectangle(cr, x0 + (j + margin) * module, y + (i + margin) * module, module, module);
		cairo_fill(cr);
		y += n * module + 16;
		dv_rgba(cr, white, 0.55);
		dv_label(cr, font, "Scan to join this network", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, monw / 2.0, y, 320,
		         DV_CENTER);
		y += th + 16;
		if (qrsecured) {
			const char *t = qrreveal ? qrpass : "Show password";

			w = fmin(320, dv_textwidth(cr, font, t, DV_BODYSMALL, PANGO_WEIGHT_NORMAL));
			dv_rgba(cr, white, qrreveal ? 1 : 0.6);
			dv_label(cr, font, t, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, monw / 2.0, y, 320, DV_CENTER);
			qrpassbox = (DvRect){ monw / 2.0 - w / 2, y, w, th };
		}
	}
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

/* ---------------------------------------------------------------- actions */

static gboolean
slideswitch(gpointer data)
{
	double t = dv_since(&switchfrom) / 120.0, from = net.wifion ? 0 : 1;

	if (t >= 1) {
		switchon = -1;
		redraw();
		return G_SOURCE_REMOVE;
	}
	switchon = from + ((net.wifion ? 1 : 0) - from) * dv_outcubic(t);
	redraw();
	return G_SOURCE_CONTINUE;
}

static void
togglewifi(void)
{
	if (!net.nm)
		return;
	backend->setwifi(!net.wifion);
}

static void
cancelprompt(void)
{
	promptopen = revealed = identfocus = failshown = promptsave = 0;
	*promptssid = '\0';
	memset(pass, 0, sizeof pass);
	memset(ident, 0, sizeof ident);
}

/* Opens the passphrase prompt under a network's row, scrolled into view as
 * Omarchy's revealPrompt does. */
static void
openprompt(const char *ssid)
{
	cancelprompt();
	promptopen = 1;
	snprintf(promptssid, sizeof promptssid, "%s", ssid);
	identfocus = 0;
	for (int i = 0; i < net.nnets; i++)
		if (!strcmp(net.nets[i].ssid, ssid) && net.nets[i].security == SEC_EAP)
			identfocus = 1;
	for (int r = 0; r < nrows; r++)
		if (!strcmp(net.nets[rows[r]].ssid, ssid))
			section = S_WIFI, selected = r, forgetfocus = 0;
	keepinview();
}

static void
submit(void)
{
	Wifi *w = NULL;

	for (int i = 0; i < net.nnets; i++)
		if (!strcmp(net.nets[i].ssid, promptssid))
			w = &net.nets[i];
	if (!w || !*pass)
		return;
	if (promptsave) {
		/* an enterprise network's identity stays as saved when left empty */
		if (*net.savingssid)
			return;
		backend->setpass(promptssid, w->security == SEC_EAP ? ident : NULL, pass);
		memset(pass, 0, sizeof pass);
		return;
	}
	if (net.action != ACT_NONE || (w->security == SEC_EAP && !*ident))
		return;
	backend->connect(promptssid, w->security == SEC_EAP ? ident : NULL, pass);
	memset(pass, 0, sizeof pass);
}

/* the row an SSID is on, or -1 */
static int
rowof(const char *ssid)
{
	for (int r = 0; r < nrows; r++)
		if (!strcmp(net.nets[rows[r]].ssid, ssid))
			return r;
	return -1;
}

static void
closedrawer(void)
{
	draweropen = 0;
	optfocus = -1;
}

/* Opens or closes a saved network's settings under its row. */
static void
toggledrawer(int r)
{
	Wifi *w;

	if (r < 0 || r >= nrows || !net.nets[rows[r]].known)
		return;
	w = &net.nets[rows[r]];
	if (draweron(w)) {
		closedrawer();
	} else {
		if (promptopen)
			cancelprompt();
		draweropen = 1;
		snprintf(drawerssid, sizeof drawerssid, "%s", w->ssid);
		priofocus = w->priority + 1;
	}
	section = S_WIFI, selected = r, forgetfocus = 0;
	keepinview();
}

/* A drawer item done: a switch flips, the priority takes the pill under the
 * cursor, the password button opens the prompt to change it. */
static void
optact(int option, int level)
{
	Wifi *w;
	int r = rowof(drawerssid);

	if (!draweropen || r < 0 || *net.savingssid)
		return;
	w = &net.nets[rows[r]];
	switch (option) {
	case OPT_AUTOCONNECT:
		backend->setoption(w->ssid, OPT_AUTOCONNECT, !w->autoconnect);
		break;
	case OPT_METERED:
		backend->setoption(w->ssid, OPT_METERED, !w->metered);
		break;
	case OPT_PRIORITY:
		if (level - 1 != w->priority)
			backend->setoption(w->ssid, OPT_PRIORITY, level - 1);
		break;
	case OPT_PASS:
		if (!needscreds(w))
			break;
		closedrawer();
		openprompt(w->ssid);
		promptsave = 1;
		/* the identity's kept unless a new one's typed */
		identfocus = 0;
		break;
	}
}

static void
activaterow(int r)
{
	Wifi *w;

	if (r < 0 || r >= nrows || net.action != ACT_NONE)
		return;
	w = &net.nets[rows[r]];
	if (prompton(w))
		return;
	/* out of reach, the row can only show its settings */
	if (!w->inrange && !w->connected) {
		toggledrawer(r);
		return;
	}
	if (w->connected)
		backend->disconnect(w->ssid);
	else if (needscreds(w) && !w->known)
		openprompt(w->ssid);
	else
		backend->connect(w->ssid, NULL, NULL);
}

static void
forgetrow(int r)
{
	if (r >= 0 && r < nrows && net.action == ACT_NONE && net.nets[rows[r]].known && !net.nets[rows[r]].connected)
		backend->forget(net.nets[rows[r]].ssid);
}

static void
setband(const char *band)
{
	if (*net.pendingband || !strcmp(band, bandeffective()))
		return;
	backend->setband(band);
}

static void
toggleauto(void)
{
	if (strcmp(net.bandsel, "auto"))
		setband("auto");
	else if (*net.band)
		setband(net.band);
}

static void
setdns(const char *provider)
{
	if (strcmp(provider, dnseffective()))
		backend->setdns(provider);
}

static void
run(const char *cmd)
{
	GError *err = NULL;

	if (!g_spawn_command_line_async(cmd, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
	}
}

static void
reaped(GPid pid, gint status, gpointer data)
{
	g_spawn_close_pid(pid);
}

/* left to xsel (wl-copy under Wayland), which keeps serving the clipboard
 * after we close */
static void
copy(const char *text)
{
	char *xsel[] = { "xsel", "--clipboard", "--input", NULL }, *wlcopy[] = { "wl-copy", NULL };
	char **argv = wl ? wlcopy : xsel;
	GError *err = NULL;
	GPid pid;
	int in;

	if (!g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL,
	                              &pid, &in, NULL, NULL, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		return;
	}
	if (write(in, text, strlen(text)) < 0)
		perror("devos-network: xsel");
	close(in);
	g_child_watch_add(pid, reaped, NULL);
}

static void quit(void);

/* The portal's login: NM's check page in the browser, which the portal
 * redirects; the panel steps aside. */
static void
openportal(void)
{
	char *argv[] = { "xdg-open", net.portaluri, NULL };

	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
	quit();
}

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

/* What Enter does where the keyboard cursor is. */
static void
activate(void)
{
	if (!cursoron)
		return;
	switch (section) {
	case S_HEADER: {
		int qr = canshare() ? 0 : -1, speed = canspeed() ? canshare() : -1;

		if (headerindex == qr)
			showqr();
		else if (headerindex == speed)
			run("devos-network-speedtest");
		else
			togglewifi();
		break;
	}
	case S_PORTAL:
		openportal();
		break;
	case S_BAND:
		if (bandauto)
			toggleauto();
		else if (bandindex < net.nbands)
			setband(net.bands[bandindex]);
		break;
	case S_DNS:
		setdns(dnsproviders[dnsindex]);
		break;
	case S_WIFI:
		if (optfocus >= 0)
			optact(optfocus, priofocus);
		else if (gearfocus)
			toggledrawer(selected);
		else if (forgetfocus)
			forgetrow(selected);
		else
			activaterow(selected);
		break;
	}
}

/* --------------------------------------------------------------- keyboard */

static void
keepinview(void)
{
	cairo_surface_t *tmp;
	cairo_t *cr;
	double headh, ry = 0, rh;
	int r;

	if (section != S_WIFI || selected < 0)
		return;
	tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cr = context(tmp);
	headh = dv_header(cr, &theme, font, NULL, 0, 0);
	for (r = 0; r < nrows; r++) {
		if (sectiontitle(r))
			ry += (r > 0 ? 8 : 0) + headh + 4;
		rh = rowheight(cr, &net.nets[rows[r]]);
		if (r == selected) {
			if (ry - (sectiontitle(r) ? headh + 4 : 0) < scroll)
				scroll = ry - (sectiontitle(r) ? headh + 4 : 0);
			if (ry + rh > scroll + listmax)
				scroll = ry + rh - listmax;
			break;
		}
		ry += rh + 4;
	}
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
}

/* PanelKeyCatcher's moveRequested, as the network panel handles it: up and
 * down walk the sections (skipping hidden ones), sideways walks within. */
static void
move(int dx, int dy)
{
	int hc = headercount();

	if (!cursoron) {
		cursoron = 1;
		if (dy >= 0 && !dx)
			return;
	}
	if (dy) {
		switch (section) {
		case S_HEADER:
			if (dy > 0) {
				if (portal())
					section = S_PORTAL;
				else if (canband())
					section = S_BAND, bandauto = 1;
				else
					section = S_DNS;
			}
			break;
		case S_PORTAL:
			if (dy < 0 && hc > 0)
				section = S_HEADER, headerindex = 0;
			else if (dy > 0)
				section = canband() ? S_BAND : S_DNS, bandauto = 1;
			break;
		case S_BAND:
			if (dy < 0) {
				if (!bandauto)
					bandauto = 1;
				else if (portal())
					section = S_PORTAL;
				else if (hc > 0)
					section = S_HEADER, headerindex = 0;
			} else if (bandauto && bandpinned()) {
				bandauto = 0;
			} else {
				section = S_DNS;
			}
			break;
		case S_DNS:
			if (dy < 0) {
				if (canband())
					section = S_BAND, bandauto = !bandpinned();
				else if (portal())
					section = S_PORTAL;
				else if (hc > 0)
					section = S_HEADER, headerindex = 0;
			} else if (nrows > 0) {
				section = S_WIFI;
				if (selected < 0)
					selected = 0;
			}
			break;
		case S_WIFI: {
			/* the open drawer's items are stops between its row and the next */
			int dr = draweropen ? rowof(drawerssid) : -1;
			int items = dr >= 0 ? draweritems(&net.nets[rows[dr]]) : 0;

			forgetfocus = gearfocus = 0;
			if (optfocus >= 0 && selected == dr) {
				optfocus += dy;
				if (optfocus >= items) {
					optfocus = -1;
					if (selected + 1 < nrows)
						selected++;
				}
				/* back above the first item is the row itself (-1) */
			} else if (dy > 0 && selected == dr && dr >= 0) {
				optfocus = 0;
			} else if (dy < 0 && selected <= 0) {
				section = S_DNS;
			} else {
				selected = selected + dy < 0 ? 0 : selected + dy >= nrows ? nrows - 1 : selected + dy;
				if (dy < 0 && selected == dr && dr >= 0)
					optfocus = items - 1;
			}
			break;
		}
		}
	}
	if (dx) {
		if (section == S_HEADER)
			headerindex = headerindex + dx < 0 ? 0 : headerindex + dx >= hc ? hc - 1 : headerindex + dx;
		else if (section == S_BAND && !bandauto)
			bandindex = bandindex + dx < 0 ? 0 : bandindex + dx >= net.nbands ? net.nbands - 1 : bandindex + dx;
		else if (section == S_DNS)
			dnsindex = dnsindex + dx < 0 ? 0 : dnsindex + dx >= (int)LENGTH(dnsproviders)
			           ? (int)LENGTH(dnsproviders) - 1 : dnsindex + dx;
		else if (section == S_WIFI && optfocus == OPT_PRIORITY)
			priofocus = priofocus + dx < 0 ? 0 : priofocus + dx > 2 ? 2 : priofocus + dx;
		else if (section == S_WIFI && optfocus < 0 && selected >= 0 && selected < nrows) {
			/* sideways along the row: itself, its settings, Forget */
			Wifi *w = &net.nets[rows[selected]];
			int stops[3], n = 0, at = 0;

			stops[n++] = 0;
			if (w->known)
				stops[n++] = 1;
			if (w->known && !w->connected)
				stops[n++] = 2;
			for (int i = 0; i < n; i++)
				if (stops[i] == (forgetfocus ? 2 : gearfocus ? 1 : 0))
					at = i;
			at = at + dx < 0 ? 0 : at + dx >= n ? n - 1 : at + dx;
			gearfocus = stops[at] == 1;
			forgetfocus = stops[at] == 2;
		}
	}
	keepinview();
}

/* Keys while the passphrase prompt is open: the fields take them. */
static void
promptkey(KeySym sym, const char *text, int len, unsigned int mods)
{
	char *field = identfocus ? ident : pass;
	size_t n = strlen(field);
	Wifi *w = NULL;

	for (int i = 0; i < net.nnets; i++)
		if (!strcmp(net.nets[i].ssid, promptssid))
			w = &net.nets[i];
	if (sym == XK_Escape) {
		cancelprompt();
	} else if (sym == XK_Return || sym == XK_KP_Enter) {
		if (identfocus)
			identfocus = 0;
		else
			submit();
	} else if (sym == XK_Tab || sym == XK_ISO_Left_Tab) {
		if (w && w->security == SEC_EAP)
			identfocus = !identfocus;
	} else if (sym == XK_BackSpace) {
		while (n > 0 && (field[n - 1] & 0xc0) == 0x80)
			n--;
		if (n > 0)
			field[n - 1] = '\0';
	} else if ((mods & ControlMask) && (sym == XK_u || sym == XK_U)) {
		memset(field, 0, identfocus ? sizeof ident : sizeof pass);
	} else if (len > 0 && !(mods & ControlMask) && (unsigned char)text[0] >= 0x20 && text[0] != 0x7f) {
		if (n + len < (identfocus ? sizeof ident : sizeof pass))
			memcpy(field + n, text, len), field[n + len] = '\0';
	}
}

/* A key, with its text (len bytes) and the modifiers as X's mask. */
static void
keyact(KeySym sym, const char *text, int len, unsigned int state)
{
	int busy = promptsave ? *net.savingssid && !strcmp(net.savingssid, promptssid)
	                      : net.action == ACT_CONNECT && !strcmp(net.actionssid, promptssid);

	if (qrstate != QR_OFF) {
		if (sym == XK_Escape)
			quit();
		return;
	}
	if (promptopen && !busy && !failshown) {
		promptkey(sym, text, len, state);
		redraw();
		return;
	}
	if (promptopen && sym == XK_Escape) {
		cancelprompt();
		redraw();
		return;
	}
	switch (sym) {
	case XK_Escape:
		/* an open drawer closes before the panel does */
		if (draweropen) {
			int r = rowof(drawerssid);

			closedrawer();
			if (r >= 0)
				section = S_WIFI, selected = r;
		} else {
			quit();
		}
		break;
	case XK_Down: case XK_j:
		move(0, 1);
		break;
	case XK_Up: case XK_k:
		move(0, -1);
		break;
	case XK_Right: case XK_l:
		move(1, 0);
		break;
	case XK_Left: case XK_h:
		move(-1, 0);
		break;
	case XK_Return: case XK_KP_Enter: case XK_space:
		activate();
		break;
	case XK_r: case XK_R:
		backend->open();
		break;
	case XK_w: case XK_W:
		togglewifi();
		break;
	}
	redraw();
}

static void
keypress(XKeyEvent *e)
{
	char text[32];
	KeySym sym;
	int len = XLookupString(e, text, sizeof text - 1, &sym, NULL);

	if (dv_xlevelkey(e))
		return;
	text[len > 0 ? len : 0] = '\0';
	keyact(sym, text, len > 0 ? len : 0, e->state);
}

/* ---------------------------------------------------------------- pointer */

static gboolean
showtip(gpointer data)
{
	tipid = 0;
	redraw();
	return G_SOURCE_REMOVE;
}

static int
hitat(double x, double y)
{
	int i;

	for (i = nhits - 1; i >= 0; i--)
		if (hits[i].kind != H_LIST && dv_in(hits[i].r, x, y))
			return i;
	return -1;
}

/* The pointer moves the keyboard cursor onto what it's over, as Omarchy's
 * onHovered handlers do; leaving doesn't clear it. */
static void
motion(double x, double y)
{
	int i, hc;
	Hit *h;

	if (qrstate != QR_OFF)
		return;
	i = hitat(x, y);

	px = x, py = y;
	if (i != tiphit) {
		tiphit = i;
		if (tipid)
			g_source_remove(tipid);
		tipid = i >= 0 && hits[i].tip ? g_timeout_add(tooltipms, showtip, NULL) : 0;
		/* a tooltip shown goes when the pointer moves off */
	}
	if (i < 0) {
		redraw();
		return;
	}
	h = &hits[i];
	hc = 0;
	switch (h->kind) {
	case H_QR: case H_SPEED: case H_SWITCH:
		cursoron = 1, section = S_HEADER;
		headerindex = h->kind == H_QR ? 0 : h->kind == H_SPEED ? canshare() : canshare() + canspeed();
		break;
	case H_PORTAL:
		cursoron = 1, section = S_PORTAL;
		break;
	case H_BANDAUTO:
		cursoron = 1, section = S_BAND, bandauto = 1;
		break;
	case H_BAND:
		cursoron = 1, section = S_BAND, bandauto = 0, bandindex = h->index;
		break;
	case H_DNS:
		cursoron = 1, section = S_DNS, dnsindex = h->index;
		break;
	case H_ROW:
		cursoron = 1, section = S_WIFI, selected = h->index, forgetfocus = gearfocus = 0, optfocus = -1;
		break;
	case H_FORGET:
		cursoron = 1, section = S_WIFI, selected = h->index, forgetfocus = 1, gearfocus = 0, optfocus = -1;
		break;
	case H_GEAR:
		cursoron = 1, section = S_WIFI, selected = h->index, gearfocus = 1, forgetfocus = 0, optfocus = -1;
		break;
	case H_OPT: case H_PRIO:
		cursoron = 1, section = S_WIFI, forgetfocus = gearfocus = 0;
		if (rowof(drawerssid) >= 0)
			selected = rowof(drawerssid);
		optfocus = h->kind == H_PRIO ? OPT_PRIORITY : h->index;
		if (h->kind == H_PRIO)
			priofocus = h->index;
		break;
	}
	(void)hc;
	redraw();
}

/* A button at x, y on the card, at time ms. */
static void
press(int x, int y, unsigned int button, unsigned long time)
{
	int i;
	Hit *h;

	if (qrstate != QR_OFF) {
		/* the password shows on a click; the content takes clicks; the
		 * scrim closes */
		if (qrstate == QR_SHOWN && qrsecured && dv_in(qrpassbox, x, y))
			qrreveal = !qrreveal, redraw();
		else if (!dv_in(qrcontent, x, y))
			quit();
		return;
	}
	if (x < 0 || y < 0 || x >= width || y >= winh) {
		quit();
		return;
	}
	if (button == Button4 || button == Button5) {
		if (dv_in(listbox, x, y)) {
			scroll += button == Button4 ? -40 : 40;
			redraw();
		}
		return;
	}
	if (button != Button1 || (i = hitat(x, y)) < 0)
		return;
	h = &hits[i];
	switch (h->kind) {
	case H_QR:
		showqr();
		break;
	case H_SPEED:
		run("devos-network-speedtest");
		break;
	case H_SWITCH:
		togglewifi();
		break;
	case H_PORTAL:
		openportal();
		break;
	case H_COPYIP:
		copy(net.ip);
		break;
	case H_COPYGW:
		copy(net.gateway);
		break;
	case H_BANDAUTO:
		if (!*net.pendingband)
			toggleauto();
		break;
	case H_BAND:
		setband(net.bands[h->index]);
		break;
	case H_DNS:
		setdns(dnsproviders[h->index]);
		break;
	case H_ROW:
		activaterow(h->index);
		break;
	case H_FORGET:
		forgetrow(h->index);
		break;
	case H_GEAR:
		toggledrawer(h->index);
		break;
	case H_OPT:
		optact(h->index, priofocus);
		break;
	case H_PRIO:
		optact(OPT_PRIORITY, h->index);
		break;
	case H_REVEAL:
		revealed = !revealed;
		break;
	case H_SUBMIT:
		submit();
		break;
	case H_CANCEL:
		cancelprompt();
		break;
	case H_PASS:
		identfocus = 0;
		break;
	case H_IDENT:
		identfocus = 1;
		break;
	}
	redraw();
}

static void
xevent(XEvent *ev, void *data)
{
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			redraw();
		break;
	case KeyPress:
		keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button, ev->xbutton.time);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		px = py = -1;
		redraw();
		break;
	}
}

/* ----------------------------------------------------------- the backend */

static gboolean
failtimeout(gpointer data)
{
	failshown = 0;
	*net.failure = *net.failssid = '\0';
	redraw();
	return G_SOURCE_REMOVE;
}

static int lastwifion = -1;

static gboolean
savedtimeout(gpointer data)
{
	/* only the "Saved" this timer was for */
	if (!strcmp(net.savedssid, shownsaved))
		*net.savedssid = '\0';
	*shownsaved = '\0';
	redraw();
	return G_SOURCE_REMOVE;
}

static gboolean
savefailtimeout(gpointer data)
{
	if (!strcmp(net.failure, "Couldn't save"))
		*net.failure = *net.failssid = '\0';
	redraw();
	return G_SOURCE_REMOVE;
}

void
netchanged(void)
{
	int before = selected;

	sortrows();
	if (section == S_WIFI && cursoron && selected >= 0 && selected != before)
		keepinview();
	if (lastwifion >= 0 && lastwifion != net.wifion) {
		/* the switch slides to where the radio now is */
		dv_later(&switchfrom, 0);
		switchon = net.wifion ? 0 : 1;
		g_timeout_add(16, slideswitch, NULL);
	}
	lastwifion = net.wifion;
	/* a failed connect from here asks again for what it needs */
	if (net.reprompt && *net.failssid) {
		net.reprompt = 0;
		if (!promptopen || strcmp(promptssid, net.failssid))
			openprompt(net.failssid);
		failshown = 1;
		g_timeout_add(2000, failtimeout, NULL);
	}
	/* a saved setting or password says so for two seconds; a password
	 * changed closes its prompt */
	if (*net.savedssid && strcmp(net.savedssid, shownsaved)) {
		snprintf(shownsaved, sizeof shownsaved, "%s", net.savedssid);
		g_timeout_add(2000, savedtimeout, NULL);
		if (promptopen && promptsave && !strcmp(promptssid, net.savedssid))
			cancelprompt();
	}
	if (*net.failure && !strcmp(net.failure, "Couldn't save") && !*net.savingssid) {
		if (promptopen && promptsave && !strcmp(promptssid, net.failssid))
			cancelprompt();
		g_timeout_add(3000, savefailtimeout, NULL);
	}
	/* a network that joined closes its prompt */
	if (promptopen && !promptsave)
		for (int i = 0; i < net.nnets; i++)
			if (net.nets[i].connected && !strcmp(net.nets[i].ssid, promptssid))
				cancelprompt();
	if (section == S_BAND && !canband())
		section = S_DNS, bandauto = 1;
	if (!bandpinned())
		bandauto = 1;
	if (section == S_WIFI && nrows == 0)
		section = S_DNS;
	/* devos-dns asks for the password through pkexec, whose dialog takes
	 * the keyboard and pointer: let go of them while it runs */
	if (wsurf && (!*net.pendingdns) != grabbed) {
		grabbed = !*net.pendingdns;
		dv_wpanelhold(wsurf, grabbed);
	} else if (win && *net.pendingdns && grabbed) {
		XUngrabKeyboard(dpy, CurrentTime);
		XUngrabPointer(dpy, CurrentTime);
		XFlush(dpy);
		grabbed = 0;
	} else if (win && !*net.pendingdns && !grabbed) {
		grabbed = dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask | LeaveWindowMask, None);
	}
	redraw();
}

static gboolean
nextphrase(gpointer data)
{
	phrase++;
	redraw();
	return G_SOURCE_CONTINUE;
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

	dv_xmonitor(dpy, screen, &mx, &my, &mw, &mh);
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
	outh = h;
	monw = w, monh = h;
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		keyact(e->sym, e->text, strlen(e->text), e->mods);
		break;
	case DV_WPRESS:
		/* the QR overlay covers the output, as on X: its own coordinates */
		if (qrstate != QR_OFF)
			press((int)floor(e->x), (int)floor(e->y), e->button, 0);
		else
			press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button, 0);
		break;
	case DV_WENTER:
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		px = py = -1;
		redraw();
		break;
	}
}

static int
wmain(void)
{
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;
	winh = 100;
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "devos-network", wconfigure, NULL);
	grabbed = 1;
	sortrows();
	g_timeout_add(phrasems, nextphrase, NULL);
	backend->open();
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("DEVOS_BAR_X");
	int i, xarg = -1, rx, ry, wx, wy;
	unsigned int mask;
	Window dummy;
	cairo_t *cr;
	cairo_surface_t *tmp;

	backend = &nm;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--demo"))
			backend = &demo;
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: devos-network [--demo] [x]\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("devos-network: can't open the Wayland display\n", stderr);
			return 1;
		}
	} else if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-network: can't open the display\n", stderr);
		return 1;
	}
	dv_themedefaults(&theme);
	dv_themeload(&theme);
	if (!backend->start()) {
		fputs("devos-network: NetworkManager isn't answering\n", stderr);
		return 1;
	}
	if (wl) {
		anchorset = xarg >= 0 || barx;
		anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : 0;
		return wmain();
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);

	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : rx;
	place();
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;

	dv_xvisual(dpy, screen, &vis);
	sortrows();
	tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cr = context(tmp);
	winh = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, width, winh, "devos-network", "DROPDOWN_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = cairo_xlib_surface_create(dpy, win, vis.visual, width, winh);
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("devos-network: can't take the keyboard\n", stderr);
		return 1;
	}

	dv_xwatch(dpy, xevent, NULL);
	g_timeout_add(phrasems, nextphrase, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	backend->open();
	draw();
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
