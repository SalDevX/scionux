/* sxn-appmenu: the focused app's menu, dropping from its name in the bar.
 *
 *   sxn-appmenu [--demo] [x]   the card; x is where along the bar its left
 *                              side goes (sxn-bar passes SXN_BAR_X)
 *   sxn-appmenu daemon         what apps announce their menus to, all session
 *
 * The menus are File, Edit and so on as rows; choosing one shows what's in
 * it in the same card. Under them, or alone for an app without a menu, is
 * what can be done with the window. Arrows or h/j/k/l move, Enter or l
 * opens, Backspace or h goes back, / searches every item of every menu,
 * Escape or a click outside closes.
 *
 * Where a window's menu is: in properties on it for GTK (_GTK_MENUBAR_...),
 * else with the registrar (registrar.c). menu.c reads either. --demo shows
 * an invented app's and prints what's chosen. On X only so far. */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <glib-unix.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scionux.h"
#include "menu.h"
#include "config.h"

#define GL_BACK   "\U000f0141"
#define GL_INTO   "\U000f0142"
#define GL_CHECK  "\U000f012c"
#define GL_RADIO  "\U000f09de"
#define GL_SEARCH "\U000f0349"
#define BORDER DV_POPUPBORDER
#define MAXPAGES 12

enum { W_MENU, W_MINIMIZE, W_FLOAT, W_FULLSCREEN, W_MOVE, W_SEND, W_CLOSE };

static Display *dpy;
static int screen;
static Window root, win, target;     /* target: the focused window */
static DvVisual vis;
static double xk = 1;
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winw, winh, mx, my, mw, mh;
static guint redrawid;
static int mapped, demo;
static char appname[128];
static int floating, fullscreen, desktop, ndesktops = 5;

/* The submenus gone into, the last one shown; the cursor each was left at */
static Row *pages[MAXPAGES];
static int cursors[MAXPAGES + 1], npages;
static GPtrArray *rows, *everything; /* what's shown; while searching, what's searched */
static int cursor = -1;
static double scroll;
static int searching;
static GString *query;

/* ---------------------------------------------------------------------- X */

static int
xerror(Display *d, XErrorEvent *e)
{
	return 0; /* the window may close while its menu is open */
}

static unsigned long
property(Window w, const char *name, Atom type, unsigned char **data)
{
	Atom real;
	int format;
	unsigned long n = 0, extra;

	*data = NULL;
	if (XGetWindowProperty(dpy, w, XInternAtom(dpy, name, False), 0L, 1024L, False, type,
		&real, &format, &n, &extra, data) != Success)
		return 0;
	if (!*data || real != type || !n) {
		if (*data)
			XFree(*data);
		*data = NULL;
		return 0;
	}
	return n;
}

static char *
textprop(const char *name)
{
	unsigned char *d;
	char *s = NULL;

	if (property(target, name, XInternAtom(dpy, "UTF8_STRING", False), &d)) {
		s = g_strdup((char *)d);
		XFree(d);
	}
	return s;
}

static long
number(Window w, const char *name, long def)
{
	unsigned char *d;

	if (property(w, name, XA_CARDINAL, &d)) {
		def = *(long *)d;
		XFree(d);
	}
	return def;
}

static void
ask(Window w, const char *type, long a, long b)
{
	XEvent ev = { 0 };

	ev.xclient.type = ClientMessage;
	ev.xclient.window = w;
	ev.xclient.message_type = XInternAtom(dpy, type, False);
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = a;
	ev.xclient.data.l[1] = b;
	XSendEvent(dpy, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
}

/* The focused window: its app's name, what state it's in, its menu. */
static int
readwindow(void)
{
	unsigned char *d;
	XClassHint ch = { 0 };
	unsigned long n, i;

	if (!property(root, "_NET_ACTIVE_WINDOW", XA_WINDOW, &d))
		return 0;
	target = *(Window *)d;
	XFree(d);
	if (!target || !XGetClassHint(dpy, target, &ch))
		return 0;
	dv_appname(ch.res_name, ch.res_class, appname, sizeof appname);
	XFree(ch.res_name);
	XFree(ch.res_class);
	floating = number(target, "_SXN_TILED", 1) == 0;
	desktop = number(target, "_NET_WM_DESKTOP", -1);
	ndesktops = CLAMP(number(root, "_SXN_WORKSPACES", 5), 5, 9);
	n = property(target, "_NET_WM_STATE", XA_ATOM, &d);
	for (i = 0; i < n; i++)
		if (((Atom *)d)[i] == XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False))
			fullscreen = 1;
	if (d)
		XFree(d);
	return 1;
}

static void
findmenu(GDBusConnection *bus)
{
	static const char *const groups[][2] = { { "app", "_GTK_APPLICATION_OBJECT_PATH" },
		{ "win", "_GTK_WINDOW_OBJECT_PATH" }, { "unity", "_UNITY_OBJECT_PATH" } };
	char *name = textprop("_GTK_UNIQUE_BUS_NAME"), *bar = textprop("_GTK_MENUBAR_OBJECT_PATH"),
		*app = textprop("_GTK_APP_MENU_OBJECT_PATH"), *path;
	GVariant *r;
	const char *dbus, *obj;
	guint i;

	if (bar && !g_variant_is_object_path(bar))
		g_clear_pointer(&bar, g_free);
	if (app && !g_variant_is_object_path(app))
		g_clear_pointer(&app, g_free);
	if (name && g_dbus_is_name(name) && (bar || app)) {
		for (i = 0; i < G_N_ELEMENTS(groups); i++) {
			if ((path = textprop(groups[i][1])) && g_variant_is_object_path(path))
				menu_group(groups[i][0], name, path);
			g_free(path);
		}
		menu_gtk(name, bar, app);
	}
	/* and the registrar: appmenu-gtk-module marks windows without a menu
	 * bar too, and one of those may have announced its own */
	if ((r = g_dbus_connection_call_sync(bus, "com.canonical.AppMenu.Registrar",
		"/com/canonical/AppMenu/Registrar", "com.canonical.AppMenu.Registrar", "GetMenuForWindow",
		g_variant_new("(u)", (guint32)target), G_VARIANT_TYPE("(so)"),
		G_DBUS_CALL_FLAGS_NO_AUTO_START, 300, NULL, NULL))) {
		g_variant_get(r, "(&s&o)", &dbus, &obj);
		if (*dbus && g_dbus_is_name(dbus))
			menu_dbus(dbus, obj);
		g_variant_unref(r);
	}
	g_free(name);
	g_free(bar);
	g_free(app);
}

/* ------------------------------------------------------------------- rows */

static void
windowrow(GPtrArray *to, int kind, int id, const char *label, const char *accel)
{
	Row *r = menu_addrow(to, kind, S_WIN, label);

	r->id = id;
	r->accel = g_strdup(accel);
}

/* What dwm can do with the window; the keys are wm/dwm/config.h's. */
static void
windowrows(GPtrArray *to)
{
	windowrow(to, R_ITEM, W_MINIMIZE, "Minimize", NULL);
	windowrow(to, R_ITEM, W_FLOAT, floating ? "Tile" : "Float", "Super+T");
	windowrow(to, R_ITEM, W_FULLSCREEN, fullscreen ? "Leave Full Screen" : "Full Screen", NULL);
	windowrow(to, R_SUB, W_MOVE, "Move to Workspace", NULL);
	menu_addrow(to, R_SEP, S_WIN, NULL);
	windowrow(to, R_ITEM, W_CLOSE, "Close", "Super+W");
}

static int
selectable(int i)
{
	Row *r;

	if (i < 0 || i >= (int)rows->len)
		return 0;
	r = rows->pdata[i];
	return (r->kind == R_ITEM || r->kind == R_SUB) && r->enabled;
}

static void
fill(void)
{
	Row *page = npages ? pages[npages - 1] : NULL;
	char label[32];
	guint i;

	g_clear_pointer(&rows, g_ptr_array_unref);
	rows = menu_newrows();
	if (searching) {
		char *q = g_utf8_casefold(query->str, -1);

		for (i = 0; i < everything->len; i++) {
			Row *r = everything->pdata[i];
			char *all = g_strdup_printf("%s %s", r->path, r->label), *l = g_utf8_casefold(all, -1);
			char **words = g_strsplit(q, " ", -1);
			int w, ok = 1;

			for (w = 0; words[w] && ok; w++)
				ok = strstr(l, words[w]) != NULL;
			if (ok)
				g_ptr_array_add(rows, menu_copyrow(r));
			g_strfreev(words);
			g_free(l);
			g_free(all);
		}
		g_free(q);
	} else if (!page) {
		menu_top(rows, appname);
		if (rows->len) {
			menu_addrow(rows, R_SEP, S_WIN, NULL);
			windowrow(rows, R_SUB, W_MENU, "Window", NULL);
		} else {
			windowrows(rows);
		}
	} else if (page->src == S_WIN && page->id == W_MENU) {
		windowrows(rows);
	} else if (page->src == S_WIN) {
		for (i = 0; (int)i < ndesktops; i++) {
			snprintf(label, sizeof label, "Workspace %u", i + 1);
			windowrow(rows, R_ITEM, W_SEND, label, NULL);
			((Row *)rows->pdata[i])->arg = i;
			((Row *)rows->pdata[i])->toggle = T_RADIO;
			((Row *)rows->pdata[i])->on = (int)i == desktop;
		}
	} else {
		menu_sub(rows, page);
	}
	if (cursor >= (int)rows->len || (cursor >= 0 && !selectable(cursor)))
		cursor = -1;
}

static void
gathereverything(void)
{
	g_clear_pointer(&everything, g_ptr_array_unref);
	everything = menu_newrows();
	menu_all(everything, appname);
	windowrows(everything);
	for (guint i = everything->len; i-- > 0;) {
		Row *r = everything->pdata[i];

		if (r->kind != R_ITEM)
			g_ptr_array_remove_index(everything, i);
		else if (!r->path)
			r->path = g_strdup("Window");
	}
}

/* --------------------------------------------------------------- drawing */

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

static int headerh(void) { return BORDER + pad + 32; }

static int
rowheight(const Row *r)
{
	return r->kind == R_SEP ? seph : r->kind == R_HEAD ? headh : rowh;
}

static int
listheight(void)
{
	int h = 0;
	guint i;

	for (i = 0; i < rows->len; i++)
		h += rowheight(rows->pdata[i]);
	return h ? h : rowh; /* the line that says there's nothing */
}

static int viewheight(void) { return winh - headerh() - pad - BORDER; }

static int
rowtop(int at)
{
	int y = 0, i;

	for (i = 0; i < at; i++)
		y += rowheight(rows->pdata[i]);
	return y;
}

/* Whether the page has marks, which then keep a column before every label. */
static int
marked(void)
{
	guint i;

	for (i = 0; i < rows->len && !searching; i++)
		if (((Row *)rows->pdata[i])->toggle)
			return 1;
	return 0;
}

/* The card's size: wide enough for its rows, never narrower than it has
 * been, so it doesn't jump about; and no taller than mosth of the screen. */
static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	double w = minw, need;
	int h, inset = marked() ? 20 : 0, neww, x;
	guint i;

	for (i = 0; i < rows->len; i++) {
		Row *r = rows->pdata[i];

		if (r->kind != R_ITEM && r->kind != R_SUB)
			continue;
		need = dv_textwidth(cr, font, r->label, DV_BODY, PANGO_WEIGHT_NORMAL) + inset;
		if (searching && r->path && *r->path)
			need += 24 + dv_textwidth(cr, font, r->path, DV_BODYSMALL, PANGO_WEIGHT_NORMAL);
		else if (r->accel)
			need += 24 + dv_textwidth(cr, font, r->accel, DV_BODYSMALL, PANGO_WEIGHT_NORMAL);
		else if (r->kind == R_SUB)
			need += 24;
		need += 2 * (BORDER + pad + DV_PADX);
		w = MAX(w, need);
	}
	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	neww = MAX(winw, (int)ceil(MIN(w, maxw)));
	h = MIN(headerh() + listheight() + pad + BORDER, (int)(mh * mosth));
	x = MAX(mx + edge, MIN(winx, mx + mw - neww - edge));
	if (h != winh || neww != winw || x != winx) {
		winh = h, winw = neww, winx = x;
		dv_xplace(dpy, win, winx, winy, winw, winh, xk);
		dv_xresize(surface, winw, winh);
	}
	scroll = CLAMP(scroll, 0, MAX(0, listheight() - viewheight()));
}

static void
drawheader(cairo_t *cr)
{
	double x = BORDER + pad + DV_PADX, y = BORDER + pad, h = 28, right = winw - BORDER - pad - DV_PADX;
	double th = dv_textheight(cr, font, DV_TITLE), sh = dv_textheight(cr, font, DV_BODY);

	dv_rgba(cr, theme.fg, 1);
	if (searching) {
		dv_field(cr, &theme, font, (DvRect){ BORDER + pad, y, winw - 2 * (BORDER + pad), h }, DV_PADX,
			query->str, "Search the menus", 0, DV_FOCUS);
		return;
	}
	if (npages)
		x += dv_label(cr, font, GL_BACK, DV_TITLE, PANGO_WEIGHT_NORMAL, x - 4, y + (h - th) / 2, 0, DV_LEFT) + 2;
	dv_label(cr, font, npages ? pages[npages - 1]->label : appname, DV_TITLE, PANGO_WEIGHT_BOLD,
		x, y + (h - th) / 2, right - 24 - x, DV_LEFT);
	dv_rgba(cr, theme.fg, 0.6);
	dv_label(cr, font, GL_SEARCH, DV_BODY, PANGO_WEIGHT_NORMAL, right, y + (h - sh) / 2, 0, DV_RIGHT);
}

static void
drawrow(cairo_t *cr, const Row *r, double y, int hot)
{
	double x = BORDER + pad, w = winw - 2 * x, left = x + DV_PADX, right = x + w - DV_PADX;
	double th = dv_textheight(cr, font, DV_BODY), sh = dv_textheight(cr, font, DV_BODYSMALL);
	double a = r->enabled ? 1 : 0.4, ty = y + (rowh - th) / 2, used = 0;
	const char *side = searching ? r->path : r->accel;

	if (r->kind == R_SEP) {
		dv_separator(cr, &theme, left, y + seph / 2, right - left);
		return;
	}
	if (r->kind == R_HEAD) {
		dv_header(cr, &theme, font, r->label, left, y + (headh - dv_header(cr, &theme, font, NULL, 0, 0)) / 2);
		return;
	}
	if (hot)
		dv_surface(cr, (DvRect){ x, y, w, rowh }, theme.fg, DV_HOT);
	if (marked()) {
		if (r->toggle && r->on) {
			dv_rgba(cr, theme.accent, a);
			dv_label(cr, font, r->toggle == T_RADIO ? GL_RADIO : GL_CHECK, DV_BODY, PANGO_WEIGHT_NORMAL,
				left, ty, 0, DV_LEFT);
		}
		left += 20;
	}
	dv_rgba(cr, theme.fg, a * 0.6);
	if (r->kind == R_SUB)
		used = 24 + dv_label(cr, font, GL_INTO, DV_BODY, PANGO_WEIGHT_NORMAL, right, ty, 0, DV_RIGHT);
	else if (side && *side)
		used = 24 + dv_label(cr, font, side, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, right, y + (rowh - sh) / 2,
			w / 2, DV_RIGHT);
	dv_rgba(cr, theme.fg, a);
	dv_label(cr, font, r->label, DV_BODY, PANGO_WEIGHT_NORMAL, left, ty, right - left - used, DV_LEFT);
}

static void
draw(void)
{
	cairo_t *cr;
	double y;
	guint i;

	resize();
	cr = context(surface);
	cairo_push_group(cr);
	dv_roundrect(cr, 0, 0, winw, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	drawheader(cr);
	cairo_save(cr);
	cairo_rectangle(cr, 0, headerh(), winw, viewheight());
	cairo_clip(cr);
	y = headerh() - scroll;
	for (i = 0; i < rows->len; i++) {
		int h = rowheight(rows->pdata[i]);

		if (y + h > headerh() && y < winh)
			drawrow(cr, rows->pdata[i], y, (int)i == cursor);
		y += h;
	}
	if (!rows->len) {
		dv_rgba(cr, theme.fg, 0.5);
		dv_label(cr, font, searching ? "Nothing by that name" : "Empty", DV_BODY, PANGO_WEIGHT_NORMAL,
			BORDER + pad + DV_PADX, y + (rowh - dv_textheight(cr, font, DV_BODY)) / 2, 0, DV_LEFT);
	}
	cairo_restore(cr);
	dv_roundrect(cr, 1, 1, winw - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, BORDER);
	cairo_stroke(cr);
	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	XFlush(dpy);
}

static gboolean
redrawnow(gpointer data)
{
	redrawid = 0;
	draw();
	return G_SOURCE_REMOVE;
}

static void
redraw(void)
{
	if (mapped && !redrawid)
		redrawid = g_idle_add(redrawnow, NULL);
}

/* ---------------------------------------------------------------- actions */

static void
letgo(void)
{
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XUnmapWindow(dpy, win);
	XSync(dpy, False);
}

static void
quit(void)
{
	while (npages) /* a menu filled as it opened may be emptied again */
		menu_opened(pages[--npages], 0);
	letgo();
	menu_activate(&(Row){ .src = S_WIN }, 0);
	exit(0);
}

static void
windowact(const Row *r)
{
	static const char key[] = "64 t"; /* Super + T, run by dwm itself */

	switch (r->id) {
	case W_MINIMIZE: ask(target, "WM_CHANGE_STATE", IconicState, 0); break;
	case W_FLOAT:
		XChangeProperty(dpy, root, XInternAtom(dpy, "_SXN_KEY", False), XA_STRING, 8, PropModeReplace,
			(unsigned char *)key, sizeof key - 1);
		break;
	case W_FULLSCREEN:
		ask(target, "_NET_WM_STATE", 2, XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False));
		break;
	case W_SEND: ask(target, "_NET_WM_DESKTOP", r->arg, 2); break;
	case W_CLOSE: ask(target, "_NET_CLOSE_WINDOW", CurrentTime, 2); break;
	}
	XSync(dpy, False);
}

static void
ensurevisible(void)
{
	int top;

	if (cursor < 0)
		return;
	top = rowtop(cursor);
	resize();
	scroll = MIN(scroll, top);
	scroll = MAX(scroll, top + rowh - viewheight());
}

static void
step(int from, int dir)
{
	int i, n = rows->len, at = from;

	for (i = 0; i < n; i++) {
		at = ((at + dir) % n + n) % n;
		if (selectable(at)) {
			cursor = at;
			ensurevisible();
			return;
		}
	}
}

static void
choose(int i, guint32 time)
{
	Row *r;

	if (!selectable(i))
		return;
	r = rows->pdata[i];
	if (r->kind == R_SUB) {
		if (npages == MAXPAGES)
			return;
		cursors[npages] = i;
		pages[npages++] = menu_copyrow(r);
		menu_opened(pages[npages - 1], 1);
		cursor = -1;
		scroll = 0;
		fill();
		return;
	}
	if (demo && r->src == S_WIN) {
		g_print("%s\n", r->label);
	} else if (r->src == S_WIN) {
		windowact(r);
	} else {
		/* let go first: what it opens may want the keyboard itself */
		letgo();
		menu_activate(r, time);
	}
	quit();
}

static void
back(void)
{
	Row *r;

	if (!npages)
		return;
	r = pages[--npages];
	menu_opened(r, 0);
	menu_freerow(r);
	cursor = cursors[npages];
	scroll = 0;
	fill();
	ensurevisible();
}

static void
search(int on)
{
	searching = on;
	g_string_truncate(query, 0);
	if (on)
		gathereverything();
	cursor = -1;
	scroll = 0;
	fill();
	if (on)
		step(-1, 1);
}

static void
keypress(XKeyEvent *e)
{
	char text[16];
	KeySym sym;
	int len = XLookupString(e, text, sizeof text - 1, &sym, NULL), vi = !searching;

	if (dv_xlevelkey(e))
		return;
	text[len > 0 ? len : 0] = '\0';
	if (sym == XK_Escape) {
		if (!searching)
			quit();
		search(0);
	} else if (sym == XK_Down || sym == XK_Tab || (vi && sym == XK_j)) {
		step(cursor, 1);
	} else if (sym == XK_Up || sym == XK_ISO_Left_Tab || (vi && sym == XK_k)) {
		step(cursor < 0 ? 0 : cursor, -1);
	} else if (sym == XK_Return || sym == XK_KP_Enter) {
		choose(cursor, e->time);
	} else if (searching) {
		if (sym == XK_BackSpace && !query->len) {
			search(0);
		} else {
			if (sym == XK_BackSpace) {
				g_string_truncate(query, g_utf8_find_prev_char(query->str, query->str + query->len) - query->str);
			} else if ((unsigned char)*text >= ' ' && *text != 127 && !(e->state & (ControlMask | Mod1Mask | Mod4Mask))) {
				char *u = g_convert(text, len, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);

				g_string_append(query, u ? u : "");
				g_free(u);
			} else {
				return;
			}
			scroll = 0;
			fill();
			cursor = -1;
			step(-1, 1);
		}
	} else if (sym == XK_Right || sym == XK_l) {
		if (selectable(cursor) && ((Row *)rows->pdata[cursor])->kind == R_SUB) {
			choose(cursor, e->time);
			step(-1, 1);
		}
	} else if (sym == XK_Left || sym == XK_h || sym == XK_BackSpace) {
		back();
	} else if (sym == XK_slash) {
		search(1);
	} else if (sym == XK_Home) {
		step(-1, 1);
	} else if (sym == XK_End) {
		step(0, -1);
	}
	redraw();
}

static int
rowat(int x, int y)
{
	double at = headerh() - scroll;
	guint i;

	if (x < 0 || x >= winw || y < headerh() || y >= headerh() + viewheight())
		return -1;
	for (i = 0; i < rows->len; i++) {
		int h = rowheight(rows->pdata[i]);

		if (y >= at && y < at + h)
			return i;
		at += h;
	}
	return -1;
}

static void
press(int x, int y, unsigned int button, guint32 time)
{
	if (x < 0 || y < 0 || x >= winw || y >= winh)
		quit();
	if (button == Button4 || button == Button5) {
		scroll = CLAMP(scroll + (button == Button4 ? -3 : 3) * rowh, 0, MAX(0, listheight() - viewheight()));
	} else if (button == Button1 && y < headerh()) {
		if (!searching && x >= winw - 40)
			search(1);
		else if (!searching)
			back();
	} else if (button == Button1) {
		choose(rowat(x, y), time);
		if (selectable(rowat(x, y)))
			cursor = rowat(x, y);
	}
	redraw();
}

static void
xevent(XEvent *ev, void *data)
{
	int i;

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
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button, ev->xbutton.time);
		break;
	case MotionNotify:
		i = rowat(ev->xmotion.x, ev->xmotion.y);
		if ((i = selectable(i) ? i : -1) != cursor) {
			cursor = i;
			redraw();
		}
		break;
	}
}

/* ------------------------------------------------------------------- main */

static void
show(void)
{
	if (mapped)
		return;
	fill();
	resize();
	XMapRaised(dpy, win);
	XFlush(dpy);
	if (!(dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask, None) & DV_GRABKEYBOARD)) {
		fputs("sxn-appmenu: can't take the keyboard\n", stderr);
		exit(1);
	}
	mapped = 1;
	draw();
}

static gboolean
late(gpointer data)
{
	show();
	return G_SOURCE_REMOVE;
}

/* The menu came, or changed. */
static void
changed(void)
{
	if (!mapped) {
		if (menu_loaded())
			show();
		return;
	}
	if (searching)
		gathereverything();
	fill();
	redraw();
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
	GDBusConnection *bus = NULL;
	int i, xarg = -1, rx, ry, wx, wy;
	unsigned int mask;
	Window dummy;

	setlocale(LC_ALL, "");
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "daemon") && argc == 2)
			return registrar();
		else if (!strcmp(argv[i], "--demo"))
			demo = 1;
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: sxn-appmenu [--demo] [x] | daemon\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		fputs("sxn-appmenu: on X only so far\n", stderr);
		return 1;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-appmenu: can't open the display\n", stderr);
		return 1;
	}
	XSetErrorHandler(xerror);
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	xk = dv_xscale(dpy);
	query = g_string_new(NULL);
	if (demo)
		snprintf(appname, sizeof appname, "Editor");
	else if (!readwindow())
		return 0; /* no window has the focus */

	dv_themedefaults(&theme);
	dv_themeload(&theme);
	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	winx = (int)((xarg >= 0 ? xarg : barx ? atoi(barx) : rx) / xk);
	winy = my + barheight + bargap;
	winw = minw, winh = 100;
	dv_xvisual(dpy, screen, &vis);
	win = dv_xpopup(dpy, screen, &vis, winx, winy, winw, winh, xk, "sxn-appmenu", "DROPDOWN_MENU");
	surface = dv_xsurface(dpy, win, vis.visual, winw, winh, xk);
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));

	if (!demo)
		bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	menu_init(bus, changed);
	if (demo)
		menu_demo();
	else if (bus)
		findmenu(bus);
	dv_xwatch(dpy, xevent, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	if (demo || !menu_pending())
		show();
	else
		g_timeout_add(waitms, late, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
