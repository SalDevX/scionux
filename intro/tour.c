/*
 * sxn-intro's tour: chapters after the welcome, each a workspace of two
 * tiles: on the left what there is and its keys, on the right the thing
 * itself. A row at a time is acted out; the arrows turn the chapters and pick
 * rows, and a row's own keys pick it too. There are two books of them: dwm's,
 * after the first keys, and Xfce's, after its greeting.
 *
 * dwm's pictures are the real programs on invented data (tools/shots): cards
 * at twice their size, whole screens 1600 wide for a desktop of 1280. Xfce's
 * (xfce-*) are the installed system's desktop, 1680 by 1050, in a virtual
 * machine with an invented user. The windows chapters are drawn here.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "stage.h"

#define SIDE 430.0             /* the left tile's width */
#define TURN 0.50              /* one chapter sliding into the next */

enum { SUPER = 1, SHIFT = 2, CTRL = 4, ALT = 8 };

/* What a row shows: an act drawn here, or pictures. */
enum { FOCUS, SWAP, RESIZE, LAYOUT, FLOAT, FULL,            /* windows */
       GO, CARRY, MISSION, SWIPE,                           /* workspaces */
       WHOLE, DOCK,                                         /* a whole screen; the dock up close */
       PANEL,                                               /* a panel under the bar */
       SWITCH, CONSOLE, ASK, DICTATE,                       /* agents */
       THEMES, CARD, MAP,
       SNAP, DOTS, DESK,                                    /* Xfce's windows */
       ROLL, ALONG, MOVECOL, STACK, WIDEN, FILL, WHEEL };   /* the scrolling layout */

typedef struct {
	int mods;
	KeySym sym, alt;
	const char *cap;           /* the key's cap; NULL for a glyph instead of keys */
	const char *glyph;
	const char *label, *title, *about;
	int act;
	const char *pic;
	double lasts;
} Row;

typedef struct {
	const char *title, *about;
	Row rows[7];
} Page;

static const Page dwmpages[] = {
	{ "Windows", "Every window has a place, and the others make room. You never drag one to fit.", {
		{ SUPER, XK_Right, XK_Left, "← →", NULL, "Move between them", "The bright edge is the window you're in",
		  "Pointing at a window moves you there too.", FOCUS, NULL, 3.0 },
		{ SUPER, XK_j, 0, "J", NULL, "Swap with the main one", "Bring what matters to the big place", "The two windows trade places.", SWAP, NULL, 2.8 },
		{ SUPER, XK_equal, XK_minus, "− =", NULL, "More or less room", "Give one side more room",
		  "Or drag the gap between two windows with the pointer.", RESIZE, NULL, 3.4 },
		{ SUPER, XK_l, 0, "L", NULL, "Another layout", "One by one, side by side, or one at a time", "Each workspace remembers its own.", LAYOUT, NULL, 4.4 },
		{ SUPER, XK_t, 0, "T", NULL, "Let it float", "Or let one float free", "Hold the key and drag it anywhere; drag with the right button to resize.", FLOAT, NULL, 3.4 },
		{ SUPER, XK_f, 0, "F", NULL, "Full screen", "The whole screen, and back", "The same key again puts it back in its place.", FULL, NULL, 3.2 },
	} },
	{ "Scrolling", "More windows than the screen can hold? Stand them on a long strip, and let the screen slide along it.", {
		{ SUPER, XK_l, 0, "L", NULL, "Roll them out", "Like a roll of film",
		  "Each window gets a column of its own. Press it until they stand in a row.", ROLL, NULL, 5.6 },
		{ SUPER, XK_Right, XK_Left, "← →", NULL, "Along the strip", "The screen goes where you go",
		  "Up and down go between windows that share a column.", ALONG, NULL, 5.0 },
		{ SUPER | SHIFT, XK_Right, XK_Left, "← →", NULL, "Move the column", "Put them in your own order", "Shift takes the column along.", MOVECOL, NULL, 4.2 },
		{ SUPER, XK_bracketleft, XK_bracketright, "[ ]", NULL, "Share a column", "Two that belong together", "Into the column beside it, and out again into one of its own.", STACK, NULL, 4.2 },
		{ SUPER, XK_r, 0, "R", NULL, "How wide", "A third, a half, two thirds", "Or drag the gap beside a column with the pointer.", WIDEN, NULL, 4.0 },
		{ SUPER | ALT, XK_f, 0, "F", NULL, "Fill the screen", "The whole width, and back", "The others wait past the edges.", FILL, NULL, 3.6 },
		{ 0, 0, 0, NULL, "\U000f07f8", "On the trackpad", "Or slide along with two fingers",
		  "Hold Super and go sideways. With a mouse, it's Super, Shift and the wheel.", WHEEL, NULL, 4.8 },
	} },
	{ "Workspaces", "Nine desks, one key each. Keep the browser on one and your work on another.", {
		{ SUPER, XK_2, 0, "1 – 9", NULL, "Go to one", "A desk for each thing you're doing", "The bar at the top shows where you are.", GO, NULL, 3.2 },
		{ SUPER | SHIFT, XK_2, 0, "1 – 9", NULL, "Take the window", "Take this window with you", "The others stay where they were.", CARRY, NULL, 3.2 },
		{ 0, XK_F3, XF86XK_LaunchA, "F3", NULL, "Mission Control", "See it all at once",
		  "Every window, every workspace. Click one to go there. Drag one to a workspace to move it there, or onto another window to trade places.", MISSION, "mission", 4.6 },
		{ 0, 0, 0, NULL, "\U000f07f8", "On the trackpad", "Or use your fingers",
		  "Three sideways change workspace, four take the window along, four up open Mission Control.", SWIPE, NULL, 4.4 },
	} },
	{ "Apps and the dock", "Three ways to open something, whichever your hands are nearest to.", {
		{ SUPER, XK_space, 0, "Space", NULL, "The launcher", "Type a few letters, press Return", "The quickest way to anything that's installed.", WHOLE, "launcher", 3.4 },
		{ SUPER | ALT, XK_space, 0, "Space", NULL, "The app grid", "Every app, as a grid", "Type to search. Drag an app down to keep it in the dock.", WHOLE, "grid", 3.6 },
		{ 0, 0, 0, NULL, "\U000f10a9", "The dock", "Your apps, at the bottom edge",
		  "It hides when a window needs the room. Right-click it to move it to a side, resize it or change its style.", DOCK, "desktop", 4.4 },
	} },
	{ "The bar", "Each icon at the top right opens a panel. Everything in them works from the keys too.", {
		{ 0, 0, 0, NULL, "\U000f05a9", "Wi-Fi", "Networks, speed and DNS", "Join, forget, share with a QR code, or pick who answers your DNS.", PANEL, "network", 3.2 },
		{ 0, 0, 0, NULL, "\U000f00af", "Bluetooth", "Your devices and their batteries", "Pair a new one from here; headphones take the sound by themselves.", PANEL, "bluetooth", 2.8 },
		{ 0, 0, 0, NULL, "\U000f057e", "Sound", "Speakers, microphone, each app's volume", "Turn one app down and leave the rest.", PANEL, "audio", 2.8 },
		{ SUPER | CTRL, XK_d, 0, "D", NULL, "Displays", "Screens, brightness and text size", "Mirror or extend a second screen, and drag it to where it stands.", PANEL, "display", 3.2 },
		{ SUPER, XK_b, 0, "B", NULL, "Power", "The battery, hour by hour", "What it has left, its health, and three power modes.", PANEL, "power", 3.0 },
		{ 0, 0, 0, NULL, "\U000f00ed", "Calendar", "Click the clock for the month", NULL, PANEL, "calendar", 2.6 },
		{ 0, 0, 0, NULL, "\U000f059f", "World clock", "Where everyone is, and their weather", "Drag along a day to see every city at that hour.", PANEL, "elsewhen", 3.2 },
	} },
	{ "AI agents", "Claude, Codex, Grok and the rest, in one panel behind the robot in the bar.", {
		{ 0, 0, 0, NULL, "\U000f06a9", "What's left", "Every plan's limits at a glance", "The session, the week and when each starts again, or what's left of a balance.", PANEL, "agents-before", 3.4 },
		{ 0, 0, 0, NULL, "\U000f04e1", "Switching by itself", "Two accounts? It changes for you",
		  "Turn on Autoswitch, and before one account runs out the next takes over. Claude sessions already open carry on.", SWITCH, "agents-before", 6.0 },
		{ SUPER | SHIFT | CTRL, XK_a, 0, "A", NULL, "Start your agent", "Your agent, ready in a terminal", "The star in the panel picks which one.", CONSOLE, "start", 3.6 },
		{ SUPER, XK_grave, 0, "`", NULL, "The agent console", "One that drops over anything", "The same key, or three fingers up, sends it away again.", CONSOLE, "drop", 5.6 },
		{ SUPER | CTRL | ALT, XK_a, 0, "A", NULL, "Ask the local AI", "A model that runs on this machine", "Nothing you ask leaves it. Download one first: sxn-models list.", ASK, NULL, 5.0 },
		{ ALT, XK_space, 0, "Space", NULL, "Dictate", "Say it, and it's typed", "Press to start, again to stop. It stays on this machine; its model comes with sxn-models get whisper-base.en.", DICTATE, NULL, 4.4 },
	} },
	{ "Make it yours", "Change the theme and everything follows: the bar, the panels, the terminals.", {
		{ SUPER | CTRL, XK_t, 0, "T", NULL, "Themes", "Twenty-four of them", "Or make one: ask your agent for a theme that feels like somewhere.", THEMES, "picker", 9.6 },
		{ SUPER | CTRL, XK_w, 0, "W", NULL, "Wallpapers", "Pick by looking", "Your own go in Pictures, in a folder called Wallpapers.", WHOLE, "wallpapers", 3.6 },
	} },
	{ "Every day", "The small things you'll reach for most.", {
		{ SUPER, XK_c, XK_v, "C X V", NULL, "Copy, cut, paste", "The same keys everywhere", "In the terminal too.", CARD, "menu-clipboard", 2.8 },
		{ SUPER | CTRL, XK_v, 0, "V", NULL, "What you copied", "Everything you copied lately", "Pick one and it's back on the clipboard.", CARD, "menu-clipboard", 3.0 },
		{ SUPER | CTRL, XK_c, 0, "C", NULL, "Capture", "Screenshots and recordings", "A region, the screen, a colour, or the words in a picture.", CARD, "menu-capture", 3.0 },
		{ SUPER | CTRL, XK_e, 0, "E", NULL, "Emoji", "Search, press Return, it's typed", NULL, CARD, "emoji", 2.8 },
		{ SUPER, XK_comma, 0, ",", NULL, "Notifications", "Act on the latest one", "With Control you work them all from the keys.", CARD, "notify", 2.8 },
		{ SUPER, XK_Escape, 0, "Esc", NULL, "Lock, sleep, leave", "The system menu", "Or sweep three fingers down.", CARD, "menu-system", 3.0 },
	} },
	{ "All the keys", "There are more than a hundred, and you don't have to remember them.", {
		{ SUPER, XK_slash, 0, "/", NULL, "The key map", "Super and / opens this, any time",
		  "Drawn on your keyboard, a page for each key you hold.", MAP, "keys-1", 9.0 },
		{ 0, 0, 0, NULL, "\U000f0219", "Your own copy", "Scionux keys.pdf, in your Documents",
		  "Print it, or keep it open beside you for the first week.", MAP, "keys-1", 9.0 },
	} },
};

/* Xfce's keys are the ones its settings bind (the ISO's skel); a Mac's F keys
 * are its media keys unless Fn is held, so none are taught but F3, which is
 * the Mission Control key there. */
static const Page xfcepages[] = {
	{ "The panel", "Everything starts at the top: the menu, the app you're in, and the time.", {
		{ 0, 0, 0, NULL, "\U000f003b", "The Scionux menu", "Every app, a click away", "Click the mark at the top left.", WHOLE, "xfce-menu", 3.4 },
		{ 0, 0, 0, NULL, "\U000f0349", "Search", "Type a few letters", "The menu searches as you type, and Return opens the first.", WHOLE, "xfce-search", 3.2 },
		{ 0, 0, 0, NULL, "\U000f035c", "The app's own menu", "File, Edit and View, up top",
		  "The window in front keeps its menu in the panel, beside the mark.", WHOLE, "xfce-appmenu", 4.2 },
		{ 0, 0, 0, NULL, "\U000f00ed", "Calendar", "Click the clock for the month", NULL, WHOLE, "xfce-calendar", 3.8 },
		{ CTRL | ALT, XK_l, 0, "L", NULL, "Lock, sleep, leave", "The button at the far right",
		  "Lock, suspend, restart or log out. These keys lock the screen at once.", WHOLE, "xfce-actions", 4.0 },
	} },
	{ "Windows", "They stay where you put them. Drag one to an edge and it takes half the screen.", {
		{ ALT, XK_Tab, 0, "Tab", NULL, "Switch windows", "Hold the first key and tap Tab", "Each tap goes one window further; let go to land there.", WHOLE, "xfce-switch", 3.4 },
		{ 0, 0, 0, NULL, "\U000f01be", "Drag to an edge", "Half the screen, or a quarter", "Drag a window by its title to a side, or into a corner.", SNAP, NULL, 5.2 },
		{ 0, 0, 0, NULL, "\U000f01d8", "The three dots", "Fill the screen, hide, close",
		  "At the right of every title. A double click on the title fills the screen too.", DOTS, NULL, 5.6 },
		{ CTRL | ALT, XK_d, 0, "D", NULL, "Show the desktop", "Every window out of the way", "The same keys bring them back.", DESK, NULL, 3.4 },
	} },
	{ "Workspaces", "Four desks. Keep the browser on one and your work on another.", {
		{ CTRL | ALT, XK_Right, XK_Left, "← →", NULL, "Next and previous", "A desk for each thing you're doing", "A note says which one you're on.", GO, NULL, 3.2 },
		{ 0, 0, 0, NULL, "\U000f07f8", "On the trackpad", "Or use your fingers",
		  "Four sideways change desk, four up open Mission Control, four down show the desktop.", SWIPE, NULL, 4.4 },
	} },
	{ "Mission Control", "Every window and every desk at once, and any app a few letters away.", {
		{ 0, XK_F3, XF86XK_LaunchA, "F3", NULL, "Open it", "Every window, side by side",
		  "Or four fingers up. Click a window to go to it; Escape goes back.", MISSION, "xfce-mc", 3.6 },
		{ 0, 0, 0, NULL, "\U000f0208", "Rest on a window", "It comes forward, the rest blurs",
		  "Click it to go there, or swipe two fingers sideways to the next one.", MISSION, "xfce-mc-preview", 3.8 },
		{ 0, 0, 0, NULL, "\U000f005d", "The top edge", "Your desks slide in",
		  "Rest on one to go to it, or drag a window onto one to move it there.", MISSION, "xfce-mc-top", 3.8 },
		{ 0, 0, 0, NULL, "\U000f0045", "The bottom edge", "Your favourite apps", "Click one to open it.", MISSION, "xfce-mc-bottom", 3.4 },
		{ 0, 0, 0, NULL, "\U000f0349", "Type to find", "Any app, a few letters away", "Return opens the one that's lit.", MISSION, "xfce-mc-search", 3.4 },
		{ CTRL, XK_a, 0, "A", NULL, "All the apps", "Every app, by kind", "Control and W go back to the windows.", MISSION, "xfce-mc-apps", 3.4 },
	} },
	{ "Apps and the dock", "Three ways to open something, whichever your hands are nearest to.", {
		{ 0, 0, 0, NULL, "\U000f10a9", "The dock", "Your apps, at the bottom edge",
		  "It steps aside when a window needs the room, and comes back when you point at it.", DOCK, "xfce-desktop", 4.4 },
		{ SUPER, XK_r, 0, "R", NULL, "The app finder", "Type a few letters, press Return", "The quickest way to anything that's installed.", WHOLE, "xfce-finder", 3.8 },
		{ CTRL | ALT, XK_t, 0, "T", NULL, "A terminal", "Ready when you are", NULL, CONSOLE, "shell", 3.6 },
	} },
	{ "Make it yours", "The look, the panel, the keys: everything is in one window.", {
		{ 0, 0, 0, NULL, "\U000f0493", "Settings", "Everything in one place",
		  "Appearance, the panel, the keyboard and the displays, from the menu or its gear.", WHOLE, "xfce-settings", 3.8 },
		{ 0, 0, 0, NULL, "\U000f0342", "Two more desktops", "Scionux DWM and DWL",
		  "Pick one from the menu at the top right of the login screen. This one stays as it is.", WHOLE, "xfce-sessions", 4.2 },
	} },
};

/* Whole screens shown closer about a point (its share of the width and the
 * height), so what's small in them can be read. */
static const struct { const char *pic; double x, y, k; } zooms[] = {
	{ "xfce-appmenu", 0, 0, 2.4 }, { "xfce-calendar", 1, 0, 2.6 }, { "xfce-actions", 1, 0, 2.6 },
	{ "xfce-finder", 0.518, 0.57, 2.5 }, { "xfce-settings", 0.5, 0.45, 1.5 }, { "xfce-sessions", 1, 0, 2.4 },
};

/* Pictures that come in over another than the desktop in use: Mission
 * Control's, over its windows. */
static const struct { const char *pic, *over; } overs[] = {
	{ "xfce-mc-preview", "xfce-mc" }, { "xfce-mc-top", "xfce-mc" }, { "xfce-mc-bottom", "xfce-mc" },
	{ "xfce-mc-search", "xfce-mc" }, { "xfce-mc-apps", "xfce-mc" },
};

/* Rows left out where a file isn't: the other desktops, when they aren't installed. */
static const struct { const char *pic, *needs; } needs[] = {
	{ "xfce-sessions", "/usr/share/xsessions/sxn-dwm.desktop" },
};

/* whether the row can be done here */
static int
possible(const Row *w)
{
	int i;

	for (i = 0; i < LEN(needs); i++)
		if (w->pic && !strcmp(w->pic, needs[i].pic) && access(needs[i].needs, F_OK))
			return 0;
	return 1;
}

/* A book of chapters, and what its acts are drawn on. */
typedef struct {
	const Page *pages;
	int n;
	const char *desk, *busy, *overview;  /* the desktop bare, in use, and all of it at once */
	double deskw, bar;                    /* the desktop's width in its pictures' pixels, and its bar's height */
	int fingers;                          /* how many fingers change workspace */
	double dock;                          /* how much closer the dock is shown */
} Book;

static Page xfce[LEN(xfcepages)];         /* Xfce's, without the rows this system can't do */
static const Book books[] = {
	{ dwmpages, LEN(dwmpages), "desktop", "tiled", "mission", 1280, 28, 3, 2.5 },
	{ xfce, LEN(xfcepages), "xfce-desktop", "xfce-busy", "xfce-mc", 1680, 27, 4, 1.5 },
};
static const Book *book = &books[0];

void
tourbook(int isxfce)
{
	int i, j, k;

	book = &books[!!isxfce];
	if (!isxfce)
		return;
	for (i = 0; i < LEN(xfcepages); i++) {
		xfce[i] = xfcepages[i];
		memset(xfce[i].rows, 0, sizeof xfce[i].rows);
		for (j = k = 0; j < LEN(xfcepages[i].rows) && xfcepages[i].rows[j].label; j++)
			if (possible(&xfcepages[i].rows[j]))
				xfce[i].rows[k++] = xfcepages[i].rows[j];
	}
}

int
tourpages(void)
{
	return book->n;
}

int page;
static int from, row;
static double turned = -10, rowat, held = -10;     /* when the page turned, the row began, a row was picked */
static int down = -1, mods;                        /* the row whose key is down; the modifiers held */

static int
nrows(int n)
{
	int i;

	for (i = 0; i < LEN(book->pages[0].rows) && book->pages[n - 1].rows[i].label; i++)
		;
	return i;
}

/* -------------------------------------------------------------- pictures */

typedef struct {
	char name[40];
	cairo_surface_t *src, *fit;      /* as read, and at the size it's shown */
	int w, h, fw, fh;
} Pic;

static Pic pics[48];
static int npics;

/* a picture of ours (shots/), or with a "/" a theme's preview */
static Pic *
pic(const char *name)
{
	static char dir[2048];
	char path[2200];
	Pic *p;
	int i;

	for (i = 0; i < npics; i++)
		if (!strcmp(pics[i].name, name))
			return pics[i].src ? &pics[i] : NULL;
	if (npics == LEN(pics))
		return NULL;
	if (!*dir) {
		ssize_t n = readlink("/proc/self/exe", dir, sizeof dir - 1);
		char *slash;

		dir[n > 0 ? n : 0] = '\0';
		if ((slash = strrchr(dir, '/')))
			*slash = '\0';
	}
	p = &pics[npics++];
	snprintf(p->name, sizeof p->name, "%s", name);
	if (name[0] == '/')
		snprintf(path, sizeof path, "%s/../themes%s/preview.png", dir, name);
	else
		snprintf(path, sizeof path, "%s/shots/%s.webp", dir, name);
	if (!(p->src = dv_image(path, 0, 0)))
		return NULL;
	p->w = cairo_image_surface_get_width(p->src);
	p->h = cairo_image_surface_get_height(p->src);
	return p;
}

/* p over x, y, w by h in the units drawn in, rounded; made once at the size
 * it has on the screen, so it's sharp and a frame only copies it. */
static void
drawpic(cairo_t *cr, Pic *p, double x, double y, double w, double h, double radius, double alpha)
{
	double dx = x, dy = y, ex = x + w, ey = y + h;
	cairo_matrix_t m;
	int pw, ph;

	if (!p || alpha <= 0)
		return;
	cairo_user_to_device(cr, &dx, &dy);
	cairo_user_to_device(cr, &ex, &ey);
	pw = (int)round(ex - dx);
	ph = (int)round(ey - dy);
	if (pw < 2 || ph < 2)
		return;
	if (!p->fit || p->fw != pw || p->fh != ph) {
		cairo_t *c;

		if (p->fit)
			cairo_surface_destroy(p->fit);
		p->fit = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
		p->fw = pw;
		p->fh = ph;
		c = cairo_create(p->fit);
		cairo_scale(c, (double)pw / p->w, (double)ph / p->h);
		cairo_set_source_surface(c, p->src, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_GOOD);
		cairo_pattern_set_extend(cairo_get_source(c), CAIRO_EXTEND_PAD);
		cairo_paint(c);
		cairo_destroy(c);
	}
	cairo_save(cr);
	if (radius > 0)
		dv_roundrect(cr, x + 0.4, y + 0.4, w - 0.8, h - 0.8, radius);
	else
		cairo_rectangle(cr, x, y, w, h);
	cairo_clip(cr);
	cairo_get_matrix(cr, &m);
	cairo_identity_matrix(cr);
	cairo_set_source_surface(cr, p->fit, round(dx), round(dy));
	cairo_paint_with_alpha(cr, alpha);
	cairo_set_matrix(cr, &m);
	cairo_restore(cr);
}

/* a card's shadow on the desktop behind it */
static void
shadow(cairo_t *cr, double x, double y, double w, double h, double alpha)
{
	int i;

	for (i = 8; i > 0; i--) {
		dv_roundrect(cr, x - i * 3, y - i * 3 + 8, w + i * 6, h + i * 6, 10 + i * 3);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.055 * alpha);
		cairo_fill(cr);
	}
}

static const char *const shown[] = { "/tokyo-night", "/gruvbox", "/rose-pine", "/everforest", "/catppuccin", "/nord", "/scionux" };
static const char *const shownas[] = { "Tokyo Night", "Gruvbox", "Rosé Pine", "Everforest", "Catppuccin", "Nord", "Scionux" };

/* Reads the pictures of chapter n, one a call; 1 while there may be more. */
static int
readone(int n)
{
	int i, before = npics;

	if (n < 1 || n > book->n)
		return 0;
	pic(book->desk);
	for (i = 0; i < nrows(n) && npics == before; i++) {
		int a = book->pages[n - 1].rows[i].act;

		if (a == GO || a == CARRY || a == SWIPE || a == MISSION)
			pic(book->busy);
		if (npics == before && a == SWIPE)
			pic(book->overview);
	}
	for (i = 0; i < nrows(n) && npics == before; i++) {
		const Row *r = &book->pages[n - 1].rows[i];

		if (r->act == THEMES) {
			int j;

			pic(r->pic);
			for (j = 0; j < LEN(shown) && npics == before; j++)
				pic(shown[j]);
		} else if (r->act == SWITCH)
			pic("agents-after");
		else if (r->act == MAP) {
			pic("keys-1");
			if (npics == before)
				pic("keys-2");
			if (npics == before)
				pic("keys-3");
		} else if (r->pic && r->act != CONSOLE)
			pic(r->pic);
	}
	return npics != before;
}

void
tourahead(void)
{
	if (!readone(page) && page < book->n)
		readone(page + 1);
}

/* ------------------------------------------------------- the small desktop */

typedef struct { double x, y, w, h; int top; } Box;

static Box
mix(Box a, Box b, double p)
{
	return (Box){ lerp(a.x, b.x, p), lerp(a.y, b.y, p), lerp(a.w, b.w, p), lerp(a.h, b.h, p), b.top };
}

/* A window with something in it: 0 code, 1 a terminal, 2 a page; 3 more is
 * another of the same. */
static void
window(cairo_t *cr, int kind, Box b, int focused)
{
	static const double cols[][3] = { { 0.48, 0.64, 0.97 }, { 0.62, 0.81, 0.42 }, { 0.73, 0.60, 0.97 }, { 0.88, 0.69, 0.41 }, { 0.75, 0.79, 0.96 } };
	int i, n, other = kind / 3, seed = other * 1000;
	double x, y;

	if (b.w < 8 || b.h < 8)
		return;
	kind %= 3;
	cairo_save(cr);
	dv_roundrect(cr, b.x, b.y, b.w, b.h, 8);
	cairo_set_source_rgb(cr, 0.102, 0.106, 0.149);
	cairo_fill_preserve(cr);
	cairo_clip(cr);
	if (kind == 2) {
		static const double skies[2][2][3] = { { { 0.16, 0.22, 0.42 }, { 0.75, 0.42, 0.46 } }, { { 0.20, 0.45, 0.55 }, { 0.90, 0.78, 0.58 } } };
		const double (*sky)[3] = skies[other & 1];
		cairo_pattern_t *p = cairo_pattern_create_linear(0, b.y, 0, b.y + b.h * 0.55);

		cairo_pattern_add_color_stop_rgb(p, 0, sky[0][0], sky[0][1], sky[0][2]);
		cairo_pattern_add_color_stop_rgb(p, 1, sky[1][0], sky[1][1], sky[1][2]);
		cairo_rectangle(cr, b.x, b.y, b.w, b.h * 0.55);
		cairo_set_source(cr, p);
		cairo_fill(cr);
		cairo_pattern_destroy(p);
		for (i = 0; i < 5; i++)
			dv_box(cr, (DvRect){ b.x + 18, b.y + b.h * 0.55 + 18 + i * 15, (b.w - 36) * (0.5 + 0.5 * noise(i + 300 + seed)), 6 }, 3, light, i ? 0.25 : 0.7, 0);
	} else
		for (n = 0, y = b.y + 18; y < b.y + b.h - 10 && n < 40; y += 15, n++) {
			x = b.x + 18 + (kind == 0 ? 16 * (int)(3 * noise(n * 5 + 11 + seed)) : 0);
			if (kind == 1) {
				dv_box(cr, (DvRect){ x, y, 22, 6 }, 3, blue, 0.9, 0);
				dv_box(cr, (DvRect){ x + 30, y, 60 + 170 * noise(n + 70 + seed), 6 }, 3, light, 0.45, 0);
				continue;
			}
			if (noise(n * 3 + 5 + seed) < 0.14)
				continue;
			for (i = 0; i < 1 + (int)(3 * noise(n + 20 + seed)); i++) {
				double w = 22 + 70 * noise(n * 7 + i + seed);

				dv_box(cr, (DvRect){ x, y, w, 6 }, 3, cols[(int)(4.99 * noise(n * 11 + i * 3 + seed))], 0.75, 0);
				x += w + 8;
			}
		}
	cairo_restore(cr);
	dv_roundrect(cr, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 7);
	dv_rgba(cr, focused ? pale : light, focused ? 1 : 0.22);
	cairo_set_line_width(cr, 2);
	cairo_stroke(cr);
}

/* Three windows as dwindle places them on a desk, the main one's share m. */
static void
desk3(DvRect d, double m, Box *b)
{
	double g = 7, top = 27, x = d.x + g, y = d.y + top, w = d.w - 2 * g, h = d.h - top - g, mw = (w - g) * m, hh = (h - g) / 2;

	b[0] = (Box){ x, y, mw, h, 0 };
	b[1] = (Box){ x + mw + g, y, w - mw - g, hh, 0 };
	b[2] = (Box){ x + mw + g, y + hh + g, w - mw - g, hh, 0 };
}

/* the pointer, its tip at x, y */
static void
pointer(cairo_t *cr, double x, double y, double alpha)
{
	if (alpha <= 0)
		return;
	cairo_move_to(cr, x, y);
	cairo_line_to(cr, x, y + 17);
	cairo_line_to(cr, x + 4.4, y + 13);
	cairo_line_to(cr, x + 12, y + 12.4);
	cairo_close_path(cr);
	dv_rgba(cr, light, alpha);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0, 0, 0, alpha);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
}

/* how far a move begun at `at` has come */
static double
moved(double t, double at)
{
	return dv_easeout(part(t, at, 0.45));
}

/* The bare desktop without its dock, which hides when windows need the
 * room: the wallpaper just above it, over it. */
static void
undocked(cairo_t *cr, DvRect d)
{
	const double share = 0.10;

	drawpic(cr, pic(book->desk), d.x, d.y, d.w, d.h, 0, 1);
	cairo_save(cr);
	cairo_rectangle(cr, d.x, d.y + d.h * (1 - share), d.w, d.h * share);
	cairo_clip(cr);
	drawpic(cr, pic(book->desk), d.x, d.y + d.h * share, d.w, d.h, 0, 1);
	cairo_restore(cr);
}

/* A desktop doing what the row's key does; t since the row began. */
static void
desktop(cairo_t *cr, DvRect d, int act, double t)
{
	Box b[3], to[3], full = { d.x, d.y, d.w, d.h, 1 };
	int focus = 0, i, j, order[3] = { 0, 1, 2 };
	double g = 7, w = d.w - 2 * g, top = d.y + 27, h = d.h - 27 - g, m = 0.5;

	cairo_save(cr);
	dv_roundrect(cr, d.x, d.y, d.w, d.h, 10);
	cairo_clip(cr);
	undocked(cr, d);
	if (act == RESIZE)
		for (i = 0; i < 3; i++)
			m += 0.055 * moved(t, 0.5 + i * 0.3) - 0.055 * moved(t, 2.1 + i * 0.25);
	desk3(d, m, b);
	switch (act) {
	case FOCUS:
		focus = t < 0.7 ? 0 : t < 1.3 ? 1 : t < 1.9 ? 2 : t < 2.5 ? 1 : 0;
		break;
	case SWAP:
		focus = 2;
		to[0] = b[2];
		to[2] = b[0];
		b[0] = mix(b[0], to[0], moved(t, 0.8));
		b[2] = mix(b[2], to[2], moved(t, 0.8));
		b[2].top = 1;
		break;
	case LAYOUT:          /* main and stack are dwindle's with three; so a fourth look: columns, then one at a time */
		for (i = 0; i < 3; i++) {
			to[i] = (Box){ d.x + g + i * (w + g) / 3, top, (w - 2 * g) / 3, h, 0 };
			b[i] = mix(b[i], to[i], moved(t, 0.7));
			to[i] = (Box){ d.x + g, top, w, h, i == focus };
			b[i] = mix(b[i], to[i], moved(t, 2.0));
		}
		desk3(d, 0.5, to);
		for (i = 0; i < 3; i++)
			b[i] = mix(b[i], to[i], moved(t, 3.4));
		break;
	case FLOAT:
		focus = 2;
		to[2] = (Box){ d.x + d.w * 0.30, d.y + d.h * 0.26, d.w * 0.42, d.h * 0.52, 1 };
		to[1] = (Box){ b[1].x, b[1].y, b[1].w, h, 0 };
		b[1] = mix(b[1], to[1], moved(t, 0.6));
		b[2] = mix(b[2], to[2], moved(t, 0.6));
		to[2].x += d.w * 0.16;
		to[2].y -= d.h * 0.07;
		b[2] = mix(b[2], to[2], inout(part(t, 1.5, 0.9)));
		break;
	case FULL:
		b[0] = mix(b[0], full, moved(t, 0.6) - moved(t, 2.4));
		b[0].top = 1;
		break;
	}
	for (i = 0; i < 3; i++)          /* the one on top last */
		for (j = 0; j < 2; j++)
			if (b[order[j]].top > b[order[j + 1]].top) {
				int s = order[j];

				order[j] = order[j + 1];
				order[j + 1] = s;
			}
	for (i = 0; i < 3; i++)
		window(cr, order[i], b[order[i]], order[i] == focus);
	if (act == FLOAT && t > 1.3 && t < 2.6)           /* the pointer that drags it */
		pointer(cr, b[2].x + b[2].w * 0.5, b[2].y + 20, 1);
	cairo_restore(cr);
}

/* a screen's outline */
static void
framed(cairo_t *cr, DvRect d, double alpha)
{
	dv_roundrect(cr, d.x + 0.5, d.y + 0.5, d.w - 1, d.h - 1, 10);
	dv_rgba(cr, light, 0.16 * alpha);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
}

/* ------------------------------------------------------------- scrolling */

/* The strip at one moment: its columns left to right, each its windows top
 * to bottom, how wide each is (1 a third of the screen, 2 a half, 3 two
 * thirds, 4 all of it) and the window in use. */
typedef struct {
	double at;                       /* when it starts to become this */
	const char *cols, *wide;
	int focus;
} Roll;

static const Roll rolls[][8] = {
	[ROLL - ROLL] = { { 1.1, "0 1 2 3 4", "22222", 0 }, { 2.7, "0 1 2 3 4", "22222", 2 }, { 3.5, "0 1 2 3 4", "22222", 3 }, { 4.3, "0 1 2 3 4", "22222", 4 } },
	[ALONG - ROLL] = { { 0, "0 1 2 3 4", "22222", 0 }, { 0.6, "0 1 2 3 4", "22222", 1 }, { 1.2, "0 1 2 3 4", "22222", 2 }, { 1.9, "0 1 2 3 4", "22222", 3 },
	                   { 2.6, "0 1 2 3 4", "22222", 4 }, { 3.3, "0 1 2 3 4", "22222", 3 }, { 3.8, "0 1 2 3 4", "22222", 2 } },
	[MOVECOL - ROLL] = { { 0, "0 1 2 3 4", "22222", 1 }, { 0.8, "0 2 1 3 4", "22222", 1 }, { 1.7, "0 2 3 1 4", "22222", 1 }, { 3.0, "0 2 1 3 4", "22222", 1 } },
	[STACK - ROLL] = { { 0, "0 1 2 3 4", "22222", 1 }, { 0, "0 1 2 3 4", "22222", 2 }, { 0.8, "0 12 3 4", "2222", 2 }, { 2.7, "0 1 2 3 4", "22222", 2 } },
	[WIDEN - ROLL] = { { 0, "0 1 2 3 4", "22222", 1 }, { 0.7, "0 1 2 3 4", "23222", 1 }, { 1.7, "0 1 2 3 4", "21222", 1 }, { 2.7, "0 1 2 3 4", "22222", 1 } },
	[FILL - ROLL] = { { 0, "0 1 2 3 4", "22222", 2 }, { 0.7, "0 1 2 3 4", "22422", 2 }, { 2.4, "0 1 2 3 4", "22222", 2 } },
	[WHEEL - ROLL] = { { 0, "0 1 2 3 4", "22222", 1 }, { 0.7, "0 1 2 3 4", "22222", 2 }, { 1.1, "0 1 2 3 4", "22222", 3 }, { 1.5, "0 1 2 3 4", "22222", 4 },
	                   { 2.9, "0 1 2 3 4", "22222", 3 }, { 3.3, "0 1 2 3 4", "22222", 2 }, { 3.7, "0 1 2 3 4", "22222", 1 } },
};

/* Where the strip has its windows at k, on the screen d or past its edges;
 * off is how far it was scrolled, and is now: by the least that shows the
 * column in use whole, as the layout does. */
static void
rolled(const Roll *k, DvRect d, double *off, Box *b)
{
	static const double shares[] = { 1.0 / 3, 0.5, 2.0 / 3, 1 };
	double g = 7, aw = d.w - 2 * g, ah = d.h - 27 - g, x = 0, w, h, fx = 0, fw = 0;
	const char *p = k->cols;
	int i, j, n;

	for (i = 0; *p; i++) {
		w = shares[k->wide[i] - '1'] * (aw + g) - g;
		n = strcspn(p, " ");
		h = (ah - g * (n - 1)) / n;
		for (j = 0; j < n; j++) {
			b[p[j] - '0'] = (Box){ d.x + g + x, d.y + 27 + j * (h + g), w, h, p[j] - '0' == k->focus };
			if (p[j] - '0' == k->focus) {
				fx = x;
				fw = w;
			}
		}
		x += w + g;
		p += n + (p[n] == ' ');
	}
	*off = clamp((fx < *off ? fx : MAX(*off, fx + fw - aw)) / (x - g - aw)) * (x - g - aw);
	for (i = 0; i < 5; i++)
		b[i].x -= *off;
}

/* The scrolling layout doing what the row's key does: a screen in the middle
 * of the tile, and the strip running on past it, faint, to the tile's edges. */
static void
film(cairo_t *cr, DvRect r, DvRect full, int act, double t)
{
	static const int kinds[] = { 0, 2, 1, 5, 3 };
	const Roll *k = rolls[act - ROLL];
	DvRect d = { full.x + full.w * 0.16, full.y + full.h * 0.16, full.w * 0.68, full.h * 0.68 };
	Box b[5], to[5];
	double off = 0, g = 7;
	int i, n, focus = k->focus, pass;
	cairo_pattern_t *fade;

	if (act == ROLL) {               /* squeezed in first, as dwindle does */
		Box a = { d.x + g, d.y + 27, d.w - 2 * g, d.h - 27 - g, 0 };

		for (i = 0; i < 5; i++) {
			b[i] = a;
			if (i < 4 && i % 2 == 0) {
				b[i].w = (a.w - g) / 2;
				a.x += b[i].w + g;
				a.w = b[i].w;
			} else if (i < 4) {
				b[i].h = (a.h - g) / 2;
				a.y += b[i].h + g;
				a.h = b[i].h;
			}
		}
	} else
		rolled(k, d, &off, b);
	for (n = act == ROLL ? 0 : 1; n < LEN(rolls[0]) && k[n].cols; n++) {
		rolled(&k[n], d, &off, to);
		for (i = 0; i < 5; i++)
			b[i] = mix(b[i], to[i], k[n].at > 0 ? moved(t, k[n].at) : 1);
		if (t >= k[n].at)
			focus = k[n].focus;
	}
	/* past the screen's edges, then on the screen; the one in use last */
	for (pass = 0; pass < 2; pass++) {
		cairo_save(cr);
		if (pass) {
			dv_roundrect(cr, d.x, d.y, d.w, d.h, 10);
			cairo_clip(cr);
			undocked(cr, d);
		} else {
			cairo_rectangle(cr, r.x, d.y, r.w, d.h);
			cairo_clip(cr);
			cairo_push_group(cr);
		}
		for (n = 0; n < 2; n++)
			for (i = 0; i < 5; i++)
				if ((i == focus) == n && b[i].x < r.x + r.w && b[i].x + b[i].w > r.x)
					window(cr, kinds[i], b[i], i == focus);
		if (!pass) {
			cairo_pop_group_to_source(cr);
			fade = cairo_pattern_create_linear(r.x, 0, r.x + r.w, 0);
			cairo_pattern_add_color_stop_rgba(fade, 0.01, 0, 0, 0, 0);
			cairo_pattern_add_color_stop_rgba(fade, (d.x - r.x) / r.w, 0, 0, 0, 0.5);
			cairo_pattern_add_color_stop_rgba(fade, (d.x + d.w - r.x) / r.w, 0, 0, 0, 0.5);
			cairo_pattern_add_color_stop_rgba(fade, 0.99, 0, 0, 0, 0);
			cairo_mask(cr, fade);
			cairo_pattern_destroy(fade);
		}
		cairo_restore(cr);
		if (!pass)
			shadow(cr, d.x, d.y, d.w, d.h, 0.8);
	}
	framed(cr, d, 1.6);
}

/* ---------------------------------------------------- Xfce's small desktop */

/* An Xfce window: a light title with its three dots at the right (hide,
 * fill, close), bar units tall, 0 for none; 0 files, 1 a terminal, 2 a picture. */
static void
xwindow(cairo_t *cr, int kind, Box b, int focused, double bar, double alpha)
{
	static const double dots[3][3] = { { 0.97, 0.77, 0.25 }, { 0.24, 0.76, 0.32 }, { 1.00, 0.37, 0.34 } };
	double r = bar ? 7 : 0, side, x, y;
	cairo_pattern_t *p;
	int i, j;

	if (b.w < 8 || b.h < 8 || alpha <= 0)
		return;
	for (i = 4; i > 0 && bar; i--) {
		dv_roundrect(cr, b.x - i * 2, b.y - i * 2 + 5, b.w + i * 4, b.h + i * 4, r + i * 2);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.06 * alpha);
		cairo_fill(cr);
	}
	cairo_save(cr);
	dv_roundrect(cr, b.x, b.y, b.w, b.h, r);
	cairo_clip(cr);
	cairo_push_group(cr);
	if (kind == 1)
		cairo_set_source_rgb(cr, 0.102, 0.106, 0.149);
	else
		cairo_set_source_rgb(cr, 0.975, 0.975, 0.978);
	cairo_paint(cr);
	y = b.y + bar;
	if (kind == 0) {
		/* the places down the side, the files as a grid */
		side = MIN(110, b.w * 0.26);
		cairo_rectangle(cr, b.x, y, side, b.h);
		cairo_set_source_rgb(cr, 0.935, 0.937, 0.945);
		cairo_fill(cr);
		for (i = 0; i < 9 && y + 16 + i * 15 < b.y + b.h - 8; i++) {
			if (i == 4) {
				cairo_rectangle(cr, b.x, y + 10 + i * 15, side, 13);
				dv_rgba(cr, blue, 1);
				cairo_fill(cr);
			}
			dv_box(cr, (DvRect){ b.x + 12, y + 14 + i * 15, 6, 6 }, 1.5, i == 4 ? light : ground, i == 4 ? 1 : 0.45, 0);
			dv_box(cr, (DvRect){ b.x + 24, y + 15 + i * 15, side * (0.35 + 0.3 * noise(i + 500)), 4 }, 2,
			       i == 4 ? light : ground, i == 4 ? 0.95 : 0.35, 0);
		}
		for (j = 0; b.y + bar + 14 + j * 40 < b.y + b.h - 8; j++)
			for (i = 0, x = b.x + side + 14; x + 30 < b.x + b.w - 8; i++, x += 92) {
				static const double tints[][3] = { { 0.55, 0.20, 0.35 }, { 0.20, 0.32, 0.55 }, { 0.85, 0.48, 0.30 }, { 0.18, 0.45, 0.52 }, { 0.40, 0.30, 0.62 } };
				const double *c = tints[(int)(4.99 * noise(i * 7 + j * 13 + 41))];

				dv_box(cr, (DvRect){ x, b.y + bar + 14 + j * 40, 30, 22 }, 2, c, 1, 0);
				dv_box(cr, (DvRect){ x + 36, b.y + bar + 17 + j * 40, 34 + 16 * noise(i + j * 5 + 600), 4 }, 2, ground, 0.55, 0);
				dv_box(cr, (DvRect){ x + 36, b.y + bar + 26 + j * 40, 22 + 20 * noise(i + j * 5 + 700), 4 }, 2, ground, 0.3, 0);
			}
	} else if (kind == 1) {
		for (i = 0, y = b.y + bar + 14; y < b.y + b.h - 10 && i < 30; y += 15, i++) {
			dv_box(cr, (DvRect){ b.x + 14, y, 18, 6 }, 3, blue, 0.9, 0);
			dv_box(cr, (DvRect){ b.x + 40, y, 50 + 150 * noise(i + 70), 6 }, 3, light, 0.45, 0);
		}
	} else {
		/* a canyon's light, as the picture in the viewer */
		double top = y + 22, h = b.y + b.h - 16 - top;

		cairo_rectangle(cr, b.x, y, b.w, 22);
		cairo_set_source_rgb(cr, 0.95, 0.95, 0.955);
		cairo_fill(cr);
		p = cairo_pattern_create_linear(b.x, top, b.x + b.w * 0.6, top + h);
		cairo_pattern_add_color_stop_rgb(p, 0, 0.30, 0.18, 0.30);
		cairo_pattern_add_color_stop_rgb(p, 0.45, 0.82, 0.45, 0.28);
		cairo_pattern_add_color_stop_rgb(p, 0.6, 0.40, 0.72, 0.80);
		cairo_pattern_add_color_stop_rgb(p, 1, 0.42, 0.22, 0.30);
		cairo_rectangle(cr, b.x + 10, top, b.w - 20, MAX(0, h));
		cairo_set_source(cr, p);
		cairo_fill(cr);
		cairo_pattern_destroy(p);
	}
	if (bar) {
		cairo_rectangle(cr, b.x, b.y, b.w, bar);
		cairo_set_source_rgb(cr, focused ? 0.925 : 0.955, focused ? 0.925 : 0.955, focused ? 0.93 : 0.96);
		cairo_fill(cr);
		for (i = 0; i < 3; i++) {
			cairo_arc(cr, b.x + b.w - bar * (0.62 + 0.72 * (2 - i)), b.y + bar / 2, bar * 0.24, 0, 2 * M_PI);
			if (focused)
				dv_rgba(cr, dots[i], 1);
			else
				cairo_set_source_rgb(cr, 0.80, 0.80, 0.81);
			cairo_fill(cr);
		}
	}
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, alpha);
	cairo_restore(cr);
}

/* where a window's dot i is: 0 hide, 1 fill, 2 close */
static void
xdot(Box b, double bar, int i, double *x, double *y)
{
	*x = b.x + b.w - bar * (0.62 + 0.72 * (2 - i));
	*y = b.y + bar / 2;
}

/* a click where the pointer is: a ring that grows and fades */
static void
clicked(cairo_t *cr, double x, double y, double since)
{
	double p = part(since, 0, 0.35);

	if (since < 0 || p >= 1)
		return;
	cairo_arc(cr, x, y, lerp(3, 15, dv_easeout(p)), 0, 2 * M_PI);
	dv_rgba(cr, pale, 0.9 * (1 - p));
	cairo_set_line_width(cr, 2);
	cairo_stroke(cr);
}

static Box
mixd(Box a, Box b, double p)
{
	Box m = mix(a, b, p);

	m.top = a.top;
	return m;
}

/* The Xfce desktop doing what the row says; t since the row began. */
static void
xdesktop(cairo_t *cr, DvRect d, int act, double t)
{
	double s = d.w / book->deskw, bar = 34 * s, top = d.y + book->bar * s, h = d.y + d.h - top;
	double px = 0, py = 0, e, k, x, y;
	int pointed = 1;                     /* the pointer shows */
	Box files = { d.x + d.w * 0.08, top + h * 0.09, d.w * 0.50, h * 0.56, 0 };
	Box shown = { d.x + d.w * 0.44, top + h * 0.30, d.w * 0.48, h * 0.54, 0 };
	Box dock = { d.x + d.w * 0.5 - 6, d.y + d.h * 0.981 - 4, 12, 8, 0 };
	Box left = { d.x, top, d.w / 2, h, 0 }, corner = { d.x + d.w / 2, top, d.w / 2, h / 2, 0 };
	Box whole = { d.x, top, d.w, h, 0 }, a, b;

	cairo_save(cr);
	dv_roundrect(cr, d.x, d.y, d.w, d.h, 10);
	cairo_clip(cr);
	drawpic(cr, pic(book->desk), d.x, d.y, d.w, d.h, 0, 1);
	switch (act) {
	case SNAP:
		/* the files by their title to the left edge, then the picture to the top right corner */
		e = inout(part(t, 0.5, 1.0));
		a = files;
		a.x = lerp(files.x, d.x - files.w * 0.4 + 4, e);
		a.y = lerp(files.y, top + h * 0.2, e);
		pointed = (t > 0.3 && t < 1.7) || (t > 2.2 && t < 3.6);
		if (t < 2) {
			px = a.x + files.w * 0.4;
			py = a.y + bar / 2;
		}
		a = mixd(a, left, moved(t, 1.55));
		e = inout(part(t, 2.4, 1.0));
		b = shown;
		b.x = lerp(shown.x, d.x + d.w - shown.w * 0.55 - 4, e);
		b.y = lerp(shown.y, top + 2, e);
		if (t >= 2) {
			px = b.x + shown.w * 0.55;
			py = b.y + bar / 2;
		}
		b = mixd(b, corner, moved(t, 3.45));
		xwindow(cr, 0, a, t < 2.2, bar, 1);
		xwindow(cr, 2, b, t >= 2.2, bar, 1);
		break;
	case DOTS:
		/* fill and back with the green dot, then hide with the yellow and back from the dock */
		a = (Box){ d.x + d.w * 0.18, top + h * 0.14, d.w * 0.62, h * 0.62, 0 };
		e = moved(t, 1.15) - moved(t, 2.75);
		b = mixd(a, whole, e);
		k = inout(part(t, 3.75, 0.45)) - inout(part(t, 4.85, 0.45));
		b = mixd(b, dock, k);
		xwindow(cr, 2, b, 1, bar * (1 - k), 1 - k * k);
		if (t < 2.45) {                   /* to the green dot */
			xdot(a, bar, 1, &x, &y);
			px = lerp(d.x + d.w * 0.55, x, inout(part(t, 0.3, 0.6)));
			py = lerp(d.y + d.h * 0.62, y, inout(part(t, 0.3, 0.6)));
			if (t > 1.15)
				xdot(b, bar, 1, &px, &py);
			clicked(cr, px, py, t - 1.0);
		} else if (t < 3.2) {             /* the green again, on the whole screen's title */
			xdot(whole, bar, 1, &x, &y);
			px = x;
			py = y;
			if (t > 2.75)
				xdot(b, bar, 1, &px, &py);
			clicked(cr, px, py, t - 2.6);
		} else if (t < 4.3) {             /* to the yellow */
			xdot(a, bar, 0, &x, &y);
			e = inout(part(t, 3.2, 0.4));
			xdot(a, bar, 1, &px, &py);
			px = lerp(px, x, e);
			py = lerp(py, y, e);
			clicked(cr, px, py, t - 3.6);
		} else {                          /* to the dock, and it comes back */
			xdot(a, bar, 0, &x, &y);
			e = inout(part(t, 4.3, 0.4));
			px = lerp(x, dock.x + 6, e);
			py = lerp(y, dock.y + 2, e);
			clicked(cr, px, py, t - 4.75);
		}
		break;
	case DESK:
		/* both out of the way, into the dock, and back */
		pointed = 0;
		k = inout(part(t, 0.7, 0.5)) - inout(part(t, 2.2, 0.5));
		xwindow(cr, 0, mixd(files, dock, k), 0, bar * (1 - k), 1 - k * k);
		xwindow(cr, 2, mixd(shown, dock, k), 1, bar * (1 - k), 1 - k * k);
		break;
	}
	if (pointed)
		pointer(cr, px, py, 1);
	cairo_restore(cr);
}

/* --------------------------------------------------------------- showing */

/* the part of a tile a whole screen fits in, above the words */
static DvRect
screenin(DvRect r)
{
	double w = r.w - 56, h = w * 10 / 16;

	if (h > r.h - 190) {
		h = r.h - 190;
		w = h * 16 / 10;
	}
	return (DvRect){ r.x + (r.w - w) / 2, r.y + 36 + MAX(0, (r.h - 190 - h) / 2 - 20), w, h };
}

/* how tall text set in maxw stands */
static double
tall(cairo_t *cr, const char *s, double px, int weight, double maxw)
{
	PangoLayout *l = dv_text(cr, sans, s, 64, weight);
	int h;

	pango_layout_set_width(l, maxw * 64 / px * PANGO_SCALE);
	pango_layout_set_wrap(l, PANGO_WRAP_WORD);
	pango_layout_get_pixel_size(l, NULL, &h);
	g_object_unref(l);
	return h * px / 64;
}

/* The row's title and what it adds: centred from y down, or, with maxw, on
 * the left and ending above y. */
static void
words(cairo_t *cr, DvRect r, const Row *w, double t, double y, double maxw)
{
	double a = dv_easeout(part(t, 0.1, 0.5)), x = maxw ? r.x + 34 : r.x + r.w / 2, wide = maxw ? maxw : MIN(r.w - 80, 620);
	double first = tall(cr, w->title, 24, PANGO_WEIGHT_LIGHT, wide), second = w->about ? tall(cr, w->about, 15, PANGO_WEIGHT_NORMAL, wide) : 0;

	if (maxw)
		y -= first + (second ? 8 + second : 0);
	text(cr, sans, w->title, 24, PANGO_WEIGHT_LIGHT, 0, x, y + 8 * (1 - a), wide, !maxw, light, a);
	if (w->about) {
		a = dv_easeout(part(t, 0.22, 0.5));
		text(cr, sans, w->about, 15, PANGO_WEIGHT_NORMAL, 0, x, y + first + 8 + 8 * (1 - a), wide, !maxw, light, 0.66 * a);
	}
}

/* Two screens side by side, moving e of the way from one to the next. */
static void
slide(cairo_t *cr, DvRect d, const char *a, const char *b, double e)
{
	cairo_save(cr);
	dv_roundrect(cr, d.x, d.y, d.w, d.h, 10);
	cairo_clip(cr);
	drawpic(cr, pic(a), d.x - e * (d.w + 20), d.y, d.w, d.h, 0, 1);
	drawpic(cr, pic(b), d.x + (1 - e) * (d.w + 20), d.y, d.w, d.h, 0, 1);
	cairo_restore(cr);
}

/* The fingers of a swipe on a trackpad, n of them, going dx, dy by p. */
static void
trackpad(cairo_t *cr, double x, double y, int n, double dx, double dy, double p, double alpha)
{
	double fade = alpha * MIN(1, MIN(p, 1 - p) * 8);
	int i;

	dv_roundrect(cr, x - 92, y - 60, 184, 120, 12);
	cairo_set_source_rgba(cr, 0.05, 0.05, 0.07, 0.88 * alpha);
	cairo_fill_preserve(cr);
	dv_rgba(cr, light, 0.35 * alpha);
	cairo_set_line_width(cr, 1.2);
	cairo_stroke(cr);
	for (i = 0; i < n; i++) {
		double fx = x + (i - (n - 1) / 2.0) * 24 + dx * (p - 0.5), fy = y + (i % 3 == 1 ? -8 : 0) + dy * (p - 0.5);

		shine(cr, fx, fy, 22, 0.5 * fade);
		cairo_arc(cr, fx, fy, 8, 0, 2 * M_PI);
		dv_rgba(cr, pale, fade);
		cairo_fill(cr);
	}
}

/* A terminal's window with lines in it: what's typed, then what answers. */
static void
terminal(cairo_t *cr, DvRect b, const char *typed, const char *answer, double t, double alpha)
{
	char part_[160];
	int n = MAX(0, MIN((int)strlen(typed), (int)(t / 0.055))), k;
	double x = b.x + 24, y = b.y + 22;

	shadow(cr, b.x, b.y, b.w, b.h, alpha);
	dv_roundrect(cr, b.x, b.y, b.w, b.h, 10);
	cairo_set_source_rgba(cr, 0.102, 0.106, 0.149, 0.98 * alpha);
	cairo_fill_preserve(cr);
	dv_rgba(cr, pale, 0.9 * alpha);
	cairo_set_line_width(cr, 2);
	cairo_stroke(cr);
	snprintf(part_, sizeof part_, "%.*s", n, typed);
	x += text(cr, mono, "❯ ", 16, PANGO_WEIGHT_BOLD, 0, x, y, 0, 0, blue, alpha);
	x += text(cr, mono, part_, 16, PANGO_WEIGHT_NORMAL, 0, x, y, 0, 0, light, 0.9 * alpha);
	if (fmod(t, 1) < 0.55 || n < (int)strlen(typed)) {
		cairo_rectangle(cr, x + 1, y + 1, 9, 19);
		dv_rgba(cr, light, 0.8 * alpha);
		cairo_fill(cr);
	}
	k = (int)((t - strlen(typed) * 0.055 - 0.3) / 0.011);
	if (k > 0 && answer) {
		/* whole characters only */
		k = MIN(k, (int)strlen(answer));
		while (k > 0 && (answer[k] & 0xc0) == 0x80)
			k--;
		snprintf(part_, sizeof part_, "%.*s", k, answer);
		text(cr, mono, part_, 15, PANGO_WEIGHT_NORMAL, 0, b.x + 24, y + 36, b.w - 48, 0, light, 0.62 * alpha);
	}
}

/* The desktop filling the tile, its right end in view, where the bar's icons are. */
static double
backdrop(cairo_t *cr, DvRect r, double dim)
{
	double w = MAX(r.w, r.h * 1.6), h = w / 1.6;
	cairo_pattern_t *p;

	drawpic(cr, pic(book->desk), r.x + r.w - w, r.y, w, h, 0, 1);
	cairo_rectangle(cr, r.x, r.y + book->bar * w / book->deskw, r.w, r.h);
	cairo_set_source_rgba(cr, ground[0], ground[1], ground[2], dim);
	cairo_fill(cr);
	/* darker towards the bottom, where the words go */
	p = cairo_pattern_create_linear(0, r.y + r.h - 330, 0, r.y + r.h - 70);
	cairo_pattern_add_color_stop_rgba(p, 0, ground[0], ground[1], ground[2], 0);
	cairo_pattern_add_color_stop_rgba(p, 1, ground[0], ground[1], ground[2], 1);
	cairo_rectangle(cr, r.x, r.y + r.h - 330, r.w, 330);
	cairo_set_source(cr, p);
	cairo_fill(cr);
	cairo_pattern_destroy(p);
	return w / book->deskw;      /* the size of things on it */
}

/* which of zooms[] the row's picture is, or -1 */
static int
zoomof(const Row *w)
{
	int i;

	for (i = 0; w->pic && i < LEN(zooms); i++)
		if (!strcmp(w->pic, zooms[i].pic))
			return i;
	return -1;
}

/* p over d, k times as large about zx, zy (its share of the width and
 * height), which stays where it is; the view stays inside the picture.
 * Quicker and coarser while it moves. */
static void
closer(cairo_t *cr, DvRect d, Pic *p, double zx, double zy, double k, int moving, double alpha)
{
	double cx, cy;

	if (!p || alpha <= 0)
		return;
	if (k <= 1) {
		drawpic(cr, p, d.x, d.y, d.w, d.h, 10, alpha);
		return;
	}
	cx = MIN(MAX(lerp(0.5, zx, 1 - 1 / k), 0.5 / k), 1 - 0.5 / k);
	cy = MIN(MAX(lerp(0.5, zy, 1 - 1 / k), 0.5 / k), 1 - 0.5 / k);
	cairo_save(cr);
	dv_roundrect(cr, d.x + 0.4, d.y + 0.4, d.w - 0.8, d.h - 0.8, 10);
	cairo_clip(cr);
	cairo_translate(cr, d.x + d.w / 2, d.y + d.h / 2);
	cairo_scale(cr, k * d.w / p->w, k * d.h / p->h);
	cairo_set_source_surface(cr, p->src, -cx * p->w, -cy * p->h);
	cairo_pattern_set_filter(cairo_get_source(cr), moving ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_GOOD);
	cairo_paint_with_alpha(cr, alpha);
	cairo_restore(cr);
}

static void
drawrow(cairo_t *cr, DvRect r, const Row *w, double t)
{
	DvRect d = screenin(r);
	double a = dv_easeout(part(t, 0, 0.35)), e, k, x, y;
	Pic *p;
	int i;

	switch (w->act) {
	case FOCUS: case SWAP: case RESIZE: case LAYOUT: case FLOAT: case FULL:
		desktop(cr, d, w->act, t);
		framed(cr, d, 1);
		break;
	case SNAP: case DOTS: case DESK:
		xdesktop(cr, d, w->act, t);
		framed(cr, d, 1);
		break;
	case ROLL: case ALONG: case MOVECOL: case STACK: case WIDEN: case FILL: case WHEEL:
		film(cr, r, d, w->act, t);
		if (w->act != WHEEL)
			break;
		/* two fingers one way, then the other */
		if (t < 2.4)
			trackpad(cr, d.x + d.w / 2, d.y + d.h - 90, 2, -110, 0, part(t, 0.45, 1.4), a);
		else
			trackpad(cr, d.x + d.w / 2, d.y + d.h - 90, 2, 110, 0, part(t, 2.65, 1.4), 1 - part(t, 4.4, 0.3));
		break;
	case GO:
		e = inout(part(t, 0.7, 0.55)) - inout(part(t, 2.2, 0.55));
		slide(cr, d, book->busy, book->desk, e);
		framed(cr, d, 1);
		break;
	case CARRY:
		slide(cr, d, book->busy, book->desk, inout(part(t, 0.8, 0.6)));
		if ((p = pic(book->busy))) {
			/* the window at the top right, which doesn't move */
			DvRect c = { d.x + d.w * 0.505, d.y + d.h * 0.055, d.w * 0.49, d.h * 0.467 };

			cairo_save(cr);
			dv_roundrect(cr, c.x, c.y, c.w, c.h, 6);
			cairo_clip(cr);
			drawpic(cr, p, d.x, d.y, d.w, d.h, 0, 1);
			cairo_restore(cr);
			dv_roundrect(cr, c.x + 1, c.y + 1, c.w - 2, c.h - 2, 6);
			dv_rgba(cr, pale, 1);
			cairo_set_line_width(cr, 2);
			cairo_stroke(cr);
		}
		framed(cr, d, 1);
		break;
	case SWIPE:
		e = inout(part(t, 0.45, 0.6)) - inout(part(t, 1.75, 0.6));
		slide(cr, d, book->busy, book->desk, e);
		drawpic(cr, pic(book->overview), d.x, d.y, d.w, d.h, 10, dv_easeout(part(t, 3.1, 0.4)));
		framed(cr, d, 1);
		if (t < 1.4)
			trackpad(cr, d.x + d.w / 2, d.y + d.h - 90, book->fingers, -90, 0, part(t, 0.25, 0.9), a);
		else if (t < 2.75)
			trackpad(cr, d.x + d.w / 2, d.y + d.h - 90, book->fingers, 90, 0, part(t, 1.55, 0.9), 1);
		else
			trackpad(cr, d.x + d.w / 2, d.y + d.h - 90, 4, 0, -60, part(t, 2.8, 0.8), 1 - part(t, 3.5, 0.3));
		break;
	case MISSION:
		for (i = 0; i < LEN(overs); i++)
			if (!strcmp(w->pic, overs[i].pic))
				break;
		drawpic(cr, pic(i < LEN(overs) ? overs[i].over : book->busy), d.x, d.y, d.w, d.h, 10, 1);
		drawpic(cr, pic(w->pic), d.x, d.y, d.w, d.h, 10, dv_easeout(part(t, 0.7, 0.45)));
		framed(cr, d, 1);
		break;
	case WHOLE:
		drawpic(cr, pic(book->desk), d.x, d.y, d.w, d.h, 10, 1);
		e = inout(part(t, 1.1, 1.0));
		if ((i = zoomof(w)) >= 0)
			closer(cr, d, pic(w->pic), zooms[i].x, zooms[i].y, lerp(1, zooms[i].k, e), e > 0 && e < 1, dv_easeout(part(t, 0.35, 0.35)));
		else
			drawpic(cr, pic(w->pic), d.x, d.y, d.w, d.h, 10, dv_easeout(part(t, 0.35, 0.35)));
		framed(cr, d, 1);
		break;
	case DOCK:
		/* closer to the dock, and back */
		e = inout(part(t, 0.5, 1.0));
		if ((p = pic(book->desk))) {
			k = lerp(1, book->dock, e);
			cairo_save(cr);
			dv_roundrect(cr, d.x, d.y, d.w, d.h, 10);
			cairo_clip(cr);
			cairo_translate(cr, d.x + d.w / 2, d.y + d.h);
			cairo_scale(cr, k * d.w / p->w, k * d.h / p->h);
			cairo_set_source_surface(cr, p->src, -p->w / 2.0, -p->h);
			cairo_pattern_set_filter(cairo_get_source(cr), e > 0 && e < 1 ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_GOOD);
			cairo_paint(cr);
			cairo_restore(cr);
		}
		framed(cr, d, 1);
		break;
	case PANEL: case SWITCH:
		k = backdrop(cr, r, 0.45);
		for (i = 0; i < (w->act == SWITCH ? 2 : 1); i++) {
			double over = i ? part(t, 2.6, 0.5) : 1;

			if (!(p = pic(i ? "agents-after" : w->pic)))
				continue;
			/* as large as fits under the bar, at most its own size and a fifth */
			e = MIN(k * 1.2, (r.h - 28 * k - 24) / (p->h / 2.0));
			e = MIN(e, (r.w - 60) / (p->w / 2.0));
			x = r.x + r.w - 22 - p->w / 2.0 * e;
			y = r.y + 34 * k - (w->act == SWITCH ? 0 : 16 * (1 - a));
			if (!i) {
				/* beside it, or under it when it's short */
				words(cr, r, w, t, r.y + r.h - 34, y + p->h / 2.0 * e > r.y + r.h - 130 || w->act == SWITCH ? x - r.x - 60 : r.w - 80);
				shadow(cr, x, y, p->w / 2.0 * e, p->h / 2.0 * e, w->act == SWITCH ? 1 : a);
			}
			drawpic(cr, p, x, y, p->w / 2.0 * e, p->h / 2.0 * e, 10 * e, (w->act == SWITCH ? 1 : a) * over);
			if (i && t > 2.6) {
				/* the light falls on the account that takes over */
				double glow_ = pow(1 - part(t, 2.6, 1.6), 2);

				shine(cr, x + p->w / 2.0 * e * 0.88, y + 219 * e, 130, 0.9 * glow_);
			}
		}
		break;
	case CONSOLE:
		k = backdrop(cr, r, 0.45);
		words(cr, r, w, t, r.y + r.h - 34, r.w - 80);
		if (!strcmp(w->pic, "drop")) {
			e = dv_easeout(part(t, 0.4, 0.5));
			cairo_save(cr);
			cairo_rectangle(cr, r.x, r.y + 28 * k, r.w, r.h);
			cairo_clip(cr);
			terminal(cr, (DvRect){ r.x + 60, r.y + 28 * k + 8 - (1 - e) * 360, r.w - 120, 330 }, "why does this test fail?",
			         "Reading the test and what it calls…\n\nThe clock is read twice, and midnight falls between. I'd read it once and pass it along.", t - 0.9, 1);
			cairo_restore(cr);
		} else {
			e = dv_easeout(part(t, 0.4, 0.4));
			if (!strcmp(w->pic, "shell"))
				terminal(cr, (DvRect){ r.x + 60 + r.w * 0.04 * (1 - e), r.y + 90, (r.w - 120) * lerp(0.92, 1, e), 360 }, "ls",
				         "Desktop    Documents  Downloads  Music\nPictures   Projects   Public     Videos", t - 0.8, e);
			else
				terminal(cr, (DvRect){ r.x + 60 + r.w * 0.04 * (1 - e), r.y + 90, (r.w - 120) * lerp(0.92, 1, e), 360 }, "claude",
				         "Ready in ~/Projects\n\nWhat are we building?", t - 0.8, e);
		}
		break;
	case ASK:
		k = backdrop(cr, r, 0.45);
		words(cr, r, w, t, r.y + r.h - 34, r.w - 80);
		e = dv_easeout(part(t, 0.3, 0.4));
		terminal(cr, (DvRect){ r.x + 100, r.y + 150 + 14 * (1 - e), r.w - 200, 230 }, "a word for a cutting set into older roots?",
		         "A scion: the young shoot that's grafted on, and grows.", t - 0.7, e);
		break;
	case DICTATE: {
		static const char said[] = "Dear Ada, the lighthouse is open on Sunday.";
		DvRect b = { r.x + 90, r.y + 130, r.w - 180, 270 };
		char typed[sizeof said];
		int n = MAX(0, MIN((int)sizeof said - 1, (int)((t - 2.3) / 0.018)));

		backdrop(cr, r, 0.45);
		words(cr, r, w, t, r.y + r.h - 34, r.w - 80);
		shadow(cr, b.x, b.y, b.w, b.h, a);
		dv_roundrect(cr, b.x, b.y, b.w, b.h, 10);
		cairo_set_source_rgba(cr, 0.955, 0.95, 0.935, a);
		cairo_fill(cr);
		memcpy(typed, said, n);
		typed[n] = '\0';
		text(cr, sans, typed, 21, PANGO_WEIGHT_NORMAL, 0, b.x + 34, b.y + 34, b.w - 68, 0, ground, a);
		/* the voice, while it listens */
		e = a * (1 - part(t, 2.0, 0.3));
		for (i = 0; i < 41 && e > 0; i++) {
			double loud = fabs(sin(t * 5.1 + i * 0.55) * sin(t * 2.3 + i * 0.21)) * (1 - abs(i - 20) / 26.0) * part(t, 0.4, 0.3);

			dv_roundrect(cr, b.x + b.w / 2 + (i - 20) * 9 - 2, b.y + b.h - 70 - 3 - 34 * loud, 4, 6 + 68 * loud, 2);
			dv_rgba(cr, blue, e);
			cairo_fill(cr);
		}
		break;
	}
	case THEMES: {
		/* the picker first, then each on the desktop */
		int n = (int)((t - 1.8) / 1.12) % LEN(shown);

		if (t < 2.4) {
			drawpic(cr, pic(book->desk), d.x, d.y, d.w, d.h, 10, a);
			drawpic(cr, pic(w->pic), d.x, d.y, d.w, d.h, 10, dv_easeout(part(t, 0.3, 0.35)));
		}
		if (t < 1.8) {
			framed(cr, d, 1);
			break;
		}
		e = dv_easeout(part(fmod(t - 1.8, 1.12), 0, 0.4));
		if (t >= 1.8 + 1.12)
			drawpic(cr, pic(shown[(n + LEN(shown) - 1) % LEN(shown)]), d.x, d.y, d.w, d.h, 10, 1);
		drawpic(cr, pic(shown[n]), d.x, d.y, d.w, d.h, 10, e);
		framed(cr, d, 1);
		y = d.y + d.h - 46;
		x = dv_textwidth(cr, sans, shownas[n], 15, PANGO_WEIGHT_NORMAL) + 32;
		dv_roundrect(cr, d.x + d.w / 2 - x / 2, y, x, 30, 15);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.72 * (t < 2.92 ? e : 1));
		cairo_fill(cr);
		text(cr, sans, shownas[n], 15, PANGO_WEIGHT_NORMAL, 0, d.x + d.w / 2, y + 5, 0, 1, light, t < 2.92 ? e : 1);
		break;
	}
	case CARD:
		k = backdrop(cr, r, 0.45);
		words(cr, r, w, t, r.y + r.h - 34, r.w - 80);
		if ((p = pic(w->pic))) {
			e = MIN(k * 1.15, (r.h - 230) / (p->h / 2.0));
			e = MIN(e, (r.w - 80) / (p->w / 2.0)) * lerp(0.97, 1, a);
			x = r.x + (r.w - p->w / 2.0 * e) / 2;
			y = r.y + 40 + (r.h - 200 - p->h / 2.0 * e) / 2;
			if (!strcmp(w->pic, "notify")) {          /* they come in at the top right */
				x = r.x + r.w - 22 - p->w / 2.0 * e + 40 * (1 - a);
				y = r.y + 40 * k;
				/* two cards: the ground between them isn't shown */
				for (i = 0; i < 2; i++) {
					double cy = y + (i ? p->h / 2.0 * e * 0.545 : 0), ch = p->h / 2.0 * e * 0.455;

					cairo_save(cr);
					dv_roundrect(cr, x + 0.5, cy + 0.5, p->w / 2.0 * e - 1, ch - 1, 10 * e);
					cairo_clip(cr);
					drawpic(cr, p, x, y, p->w / 2.0 * e, p->h / 2.0 * e, 0, a);
					cairo_restore(cr);
				}
				break;
			}
			shadow(cr, x, y, p->w / 2.0 * e, p->h / 2.0 * e, a);
			drawpic(cr, p, x, y, p->w / 2.0 * e, p->h / 2.0 * e, 10 * e, a);
		}
		break;
	case MAP:
		/* its pages, one in front of the other */
		for (i = 2; i >= 0; i--) {
			static const char *const sheets[] = { "keys-1", "keys-2", "keys-3" };
			int n = (i + (int)(t / 3)) % 3;
			double lift = dv_easeout(part(fmod(t, 3), 0, 0.6)), depth = t < 3 ? i * a : i + 1 - lift;

			if (!(p = pic(sheets[n])))
				continue;
			e = (r.w - 150) / p->w;
			e = MIN(e, (r.h - 250) / p->h);
			x = r.x + (r.w - p->w * e) / 2 + depth * 18 - 18;
			y = r.y + 64 - depth * 16 + MAX(0, (r.h - 250 - p->h * e) / 2);
			if (t >= 3 && i == 2)              /* the one that was in front goes to the back */
				depth = 2;
			shadow(cr, x, y, p->w * e, p->h * e, 0.7);
			drawpic(cr, p, x, y, p->w * e, p->h * e, 8, 1);
			cairo_save(cr);
			dv_roundrect(cr, x, y, p->w * e, p->h * e, 8);
			cairo_set_source_rgba(cr, 0.03, 0.03, 0.04, MIN(0.75, 0.10 + 0.30 * depth));
			cairo_fill(cr);
			cairo_restore(cr);
		}
		break;
	}
	if (w->act <= DOCK || w->act == THEMES || w->act >= SNAP)
		words(cr, r, w, t, d.y + d.h + 26, 0);
	else if (w->act == MAP)
		words(cr, r, w, t, r.y + r.h - 118, 0);
}

/* ---------------------------------------------------------------- a page */

static void
sides(DvRect *l, DvRect *r)
{
	*l = (DvRect){ -W / S / 2 + GAP, -H / S / 2 + GAP, SIDE, H / S - 2 * GAP };
	*r = (DvRect){ l->x + l->w + GAP, l->y, W / S - SIDE - 3 * GAP, l->h };
}

int
pagetiles(int n, DvRect *r)
{
	sides(&r[0], &r[1]);
	return 2;
}

static double
drawkeys(cairo_t *cr, const Row *w, double x, double y, int lit, int isdown, double alpha)
{
	static const struct { int mod; const char *mac, *other; } caps[] = {
		{ CTRL, "\U000f0634", "Ctrl" }, { ALT, "\U000f0635", "Alt" }, { SHIFT, "\U000f0636", "Shift" }, { SUPER, "\U000f0633", "Super" },
	};
	double px = 12.5;
	int i;

	for (i = 0; i < LEN(caps); i++)
		if (w->mods & caps[i].mod)
			x += keycap(cr, apple ? caps[i].mac : caps[i].other, x, y, px, mods & caps[i].mod, lit, alpha, 1) + 5;
	return x + keycap(cr, w->cap, x, y, px, isdown, lit, alpha, 1);
}

void
drawpage(cairo_t *cr, int n, double t)
{
	const Page *p = &book->pages[n - 1];
	const int now = n == page;
	double since = t - turned, y, a, at = now ? t - rowat : 60, step;
	DvRect l, r, h;
	int i, count = nrows(n), cur = now ? row : count - 1, glyphs = 0;

	for (i = 0; i < count; i++)
		glyphs += !p->rows[i].cap;
	sides(&l, &r);
	dv_roundrect(cr, l.x, l.y, l.w, l.h, 10);
	dv_rgba(cr, tile, 1);
	cairo_fill(cr);
	dv_roundrect(cr, l.x + 1, l.y + 1, l.w - 2, l.h - 2, 9);
	dv_rgba(cr, light, 0.09);
	cairo_set_line_width(cr, 2);
	cairo_stroke(cr);

	a = now ? dv_easeout(part(since, 0.12, 0.6)) : 1;
	text(cr, sans, p->title, 38, PANGO_WEIGHT_LIGHT, 0, l.x + 32, l.y + 34, 0, 0, light, a);
	text(cr, sans, p->about, 16, PANGO_WEIGHT_NORMAL, 0, l.x + 33, l.y + 92, l.w - 70, 0, light, 0.62 * a);

	step = MIN(64, (l.h - 270) / count);
	for (i = 0, y = l.y + 178; i < count; i++, y += step) {
		const Row *w = &p->rows[i];
		double in = now ? dv_easeout(part(since, 0.2 + i * 0.05, 0.5)) : 1, lx = l.x + 32, ky = y + (step - 30) / 2;

		h = (DvRect){ l.x + 18, y + 3, l.w - 36, step - 6 };
		if (i == cur) {
			dv_box(cr, h, 8, blue, 0.16 * in, 0);
			/* how long it has left */
			dv_box(cr, (DvRect){ h.x + 8, h.y + h.h - 3, (h.w - 16) * clamp(at / w->lasts), 2 }, 1, pale, 0.65 * in, 0);
		}
		lx += 10 * (1 - in);
		if (w->cap)
			lx = drawkeys(cr, w, lx, ky, 0, now && down == i, in);
		else {
			text(cr, mono, w->glyph, 22, PANGO_WEIGHT_NORMAL, 0, lx + 3, ky, 0, 0, i == cur ? pale : light, in * (i == cur ? 1 : 0.7));
			lx += 27;
		}
		/* the words line up, unless the keys need the room */
		lx = MAX(lx + 14, l.x + (glyphs * 2 > count ? 112 : apple ? 168 : 196));
		text(cr, sans, w->label, 16, PANGO_WEIGHT_NORMAL, 0, lx, ky + 3, 0, 0, light, in * (i == cur ? 1 : 0.72));
	}

	/* where you are: the bar's workspaces, one a chapter */
	for (i = 0, y = l.y + l.h - 66; i <= book->n; i++) {
		double w = i == n ? 26 : 8, x = l.x + 33 + i * 16 + (i > n ? 18 : 0);

		dv_roundrect(cr, x, y, w, 8, 4);
		dv_rgba(cr, i == n ? blue : light, i == n ? 1 : 0.24);
		cairo_fill(cr);
	}
	text(cr, mono, n < book->n ? "← → turn   ↑ ↓ choose   Esc start" : "Return starts Scionux", 12.5, PANGO_WEIGHT_NORMAL, 0.01,
	     l.x + 32, y + 20, 0, 0, light, 0.55);

	cairo_save(cr);
	dv_roundrect(cr, r.x, r.y, r.w, r.h, 10);
	dv_rgba(cr, tile, 1);
	cairo_fill_preserve(cr);
	cairo_clip(cr);
	drawrow(cr, r, &p->rows[cur], at);
	cairo_restore(cr);
	cairo_new_path(cr);
	dv_roundrect(cr, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 9);
	dv_rgba(cr, blue, 0.95);
	cairo_set_line_width(cr, 2);
	cairo_stroke(cr);
}

/* ------------------------------------------------------------------ time */

static void
pick(int i, double t)
{
	row = i;
	rowat = t;
}

void
turn(int to, double t)
{
	if (to < 0 || to > book->n || to == page)
		return;
	from = page;
	page = to;
	turned = t;
	held = -10;
	down = -1;
	pick(0, t + 0.15);
	if (to)
		while (readone(to))       /* what wasn't read ahead */
			;
}

int
touring(void)
{
	return page > 0;
}

double
turning(double t, int *was)
{
	*was = from;
	return dv_easeout(part(t, turned, TURN));
}

/* when the row's own motion ends, and whether it never does */
static double
moves(const Row *w)
{
	switch (w->act) {
	case WHOLE: return zoomof(w) >= 0 ? 2.2 : 0.9;
	case PANEL: case CARD: return 0.9;
	case MISSION: return 1.3;
	case DOCK: return 1.7;
	default: return w->lasts;
	}
}

double
stillfor(double t)
{
	const Row *w;
	double at;

	if (!page || t - turned < 1.3 || down >= 0)
		return 0;
	w = &book->pages[page - 1].rows[row];
	at = t - rowat;
	if (at >= w->lasts) {
		if (t - held < 9 && at < w->lasts + 9)        /* picked by hand: it stays a while */
			return 0.1;
		pick((row + 1) % nrows(page), t);
		return 0;
	}
	/* only the line under the row moves */
	return at < moves(w) ? 0 : 0.05;
}

/* at rest, all that moves: the line under the row */
DvRect
tourline(void)
{
	DvRect l, r;
	double step;

	sides(&l, &r);
	step = MIN(64, (l.h - 270) / nrows(page));
	return (DvRect){ l.x + 18, l.y + 178 + row * step + step - 12, l.w - 36, 12 };
}

void
tourtry(const char *s, double t)
{
	page = atoi(s);
	row = strchr(s, '.') ? atoi(strchr(s, '.') + 1) : 0;
	page = page < 1 ? 1 : page > book->n ? book->n : page;
	row = MIN(row, nrows(page) - 1);
	rowat = strchr(s, '@') ? t - atof(strchr(s, '@') + 1) : t - 2;
	turned = rowat - 1;
	while (readone(page))
		;
}

int
tourkey(XKeyEvent *e, KeySym sym, int press, double t)
{
	int i, m = (e->state & Mod4Mask ? SUPER : 0) | (e->state & ShiftMask ? SHIFT : 0) |
	           (e->state & ControlMask ? CTRL : 0) | (e->state & Mod1Mask ? ALT : 0), bit = 0;

	if (sym == XK_Super_L || sym == XK_Super_R)
		bit = SUPER;
	else if (sym == XK_Shift_L || sym == XK_Shift_R)
		bit = SHIFT;
	else if (sym == XK_Control_L || sym == XK_Control_R)
		bit = CTRL;
	else if (sym == XK_Alt_L || sym == XK_Alt_R || sym == XK_Meta_L || sym == XK_Meta_R)
		bit = ALT;
	if (bit) {
		mods = press ? mods | bit : mods & ~bit;
		return STAY;
	}
	if (!press) {
		down = -1;
		return STAY;
	}
	if (sym >= XK_1 && sym <= XK_9)
		sym = XK_2;
	if (sym == XF86XK_LaunchA)
		sym = XK_F3;
	for (i = 0; page && i < nrows(page); i++) {
		const Row *w = &book->pages[page - 1].rows[i];

		if (w->cap && w->mods == m && (sym == w->sym || (w->alt && sym == w->alt) || (w->sym == XK_c && m == SUPER && sym == XK_x))) {
			down = i;
			held = t;
			pick(i, t);
			return m == SUPER && sym == XK_slash ? LEAVEFORMAP : STAY;
		}
	}
	if (m & ~SHIFT)
		return STAY;
	switch (sym) {
	case XK_Escape:
		return LEAVE;
	case XK_Right: case XK_space: case XK_Return: case XK_KP_Enter: case XK_Page_Down: case XK_Tab:
		if (page == book->n)
			return sym == XK_Right || sym == XK_Page_Down ? STAY : LEAVE;
		turn(page + 1, t);
		return STAY;
	case XK_Left: case XK_BackSpace: case XK_Page_Up:
		turn(page - 1, t);
		return STAY;
	case XK_Down: case XK_Up:
		if (page) {
			held = t;
			pick((row + (sym == XK_Down ? 1 : nrows(page) - 1)) % nrows(page), t);
		}
		return STAY;
	}
	return STAY;
}
