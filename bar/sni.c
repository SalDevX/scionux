/* sni.c: the bar's tray under Wayland, a StatusNotifierItem watcher and
 * host (the freedesktop draft KDE and Ayatana's libappindicator follow).
 *
 * The bar owns org.kde.StatusNotifierWatcher: apps register their item
 * with it (a bus name, or an object path on their own connection, as
 * libappindicator does), and the bar reads each item's properties (the
 * icon by name, from the item's own folder or the icon theme, or as
 * pixels; NeedsAttention's icon; Passive hides it) again on each of its
 * New* signals, until its connection goes. A click is Activate,
 * SecondaryActivate, ContextMenu or Scroll; the menu, when the item has a
 * dbusmenu, is read whole (GetLayout), its submenus flattened into
 * "Parent › Child" lines, and shown through `devos-ui menu`, the pick sent
 * back as a "clicked" event. Nothing is polled. */

#include <gio/gio.h>
#include <glib-unix.h>
#include <cairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "devos.h"
#include "sni.h"

#define MAXITEMS 32
#define ITEMIFACE "org.kde.StatusNotifierItem"
#define MENUIFACE "com.canonical.dbusmenu"

typedef struct {
	char *id;            /* as registered: a bus name, or the sender and a path */
	char *bus, *path;    /* where its object is */
	char *menu;          /* its dbusmenu's path, or NULL */
	char *title;
	int ismenu, passive;
	guint watch, sub;
	cairo_surface_t *icon;
} Item;

static GDBusConnection *bus;
static Item items[MAXITEMS];
static int nitems, iconpx, watcher;
static void (*changed)(void);

static const char watcherxml[] =
	"<node><interface name='org.kde.StatusNotifierWatcher'>"
	"<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
	"<method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method>"
	"<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
	"<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
	"<property name='ProtocolVersion' type='i' access='read'/>"
	"<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierHostRegistered'/>"
	"</interface></node>";

static Item *
finditem(const char *id)
{
	int i;

	for (i = 0; i < nitems; i++)
		if (!strcmp(items[i].id, id))
			return &items[i];
	return NULL;
}

static void
emit(const char *signal, GVariant *args)
{
	if (watcher)
		g_dbus_connection_emit_signal(bus, NULL, "/StatusNotifierWatcher",
			"org.kde.StatusNotifierWatcher", signal, args, NULL);
}

/* ------------------------------------------------------------------- icons */

/* IconPixmap: pictures as (width, height, ARGB32 in network order), the
 * smallest at least px wide, else the largest. */
static cairo_surface_t *
pixmapicon(GVariant *v)
{
	GVariantIter it;
	GVariant *data, *best = NULL;
	gint w, h, bw = 0, bh = 0;
	const guchar *p;
	gsize n;
	cairo_surface_t *img, *out;
	unsigned char *row;
	int x, y, stride;

	if (!v)
		return NULL;
	g_variant_iter_init(&it, v);
	while (g_variant_iter_next(&it, "(ii@ay)", &w, &h, &data)) {
		if (w > 0 && h > 0 && g_variant_get_size(data) >= (gsize)w * h * 4
			&& (!best || (bw < iconpx ? w > bw : w >= iconpx && w < bw))) {
			if (best)
				g_variant_unref(best);
			best = data;
			bw = w;
			bh = h;
		} else {
			g_variant_unref(data);
		}
	}
	if (!best)
		return NULL;
	p = g_variant_get_fixed_array(best, &n, 1);
	img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
	stride = cairo_image_surface_get_stride(img);
	row = cairo_image_surface_get_data(img);
	for (y = 0; y < bh; y++, row += stride)
		for (x = 0; x < bw; x++, p += 4) {
			unsigned int a = p[0], r = p[1] * a / 255, g = p[2] * a / 255, b = p[3] * a / 255;

			((uint32_t *)row)[x] = a << 24 | r << 16 | g << 8 | b;
		}
	cairo_surface_mark_dirty(img);
	g_variant_unref(best);
	out = dv_square(img, bw, bh, iconpx, 0);
	cairo_surface_destroy(img);
	return out;
}

/* An icon by name: the item's own folder first (IconThemePath, itself or
 * laid out as a theme), then the icon theme. */
static cairo_surface_t *
namedicon(const char *name, const char *dir)
{
	static const char *sub[] = { "", "hicolor/scalable/apps/", "hicolor/48x48/apps/",
		"hicolor/32x32/apps/", "hicolor/24x24/apps/", "hicolor/22x22/apps/", "hicolor/16x16/apps/" };
	static const char *ext[] = { "svg", "png" };
	char path[4096];
	unsigned int i, j;
	cairo_surface_t *s;

	if (!name || !*name)
		return NULL;
	if (dir && *dir && !strchr(name, '/'))
		for (i = 0; i < G_N_ELEMENTS(sub); i++)
			for (j = 0; j < G_N_ELEMENTS(ext); j++) {
				snprintf(path, sizeof path, "%s/%s%s.%s", dir, sub[i], name, ext[j]);
				if (access(path, R_OK) == 0 && (s = dv_iconfile(path, iconpx, 0)))
					return s;
			}
	return dv_icon(name, iconpx, iconpx);
}

static const char *
lookupstr(GVariant *dict, const char *key)
{
	const char *s = NULL;

	g_variant_lookup(dict, key, "&s", &s);
	return s;
}

static void
gotprops(GObject *src, GAsyncResult *res, gpointer data)
{
	char *id = data;
	GVariant *r, *dict, *pix;
	Item *it;
	const char *status, *dir, *name, *menu = NULL, *title;
	gboolean ismenu = FALSE;
	int attention;

	r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	if (!r || !(it = finditem(id))) {
		if (r)
			g_variant_unref(r);
		g_free(id);
		return;
	}
	dict = g_variant_get_child_value(r, 0);
	status = lookupstr(dict, "Status");
	dir = lookupstr(dict, "IconThemePath");
	title = lookupstr(dict, "Title");
	attention = status && !strcmp(status, "NeedsAttention");
	it->passive = status && !strcmp(status, "Passive");
	g_variant_lookup(dict, "Menu", "&o", &menu);
	g_variant_lookup(dict, "ItemIsMenu", "b", &ismenu);
	it->ismenu = ismenu;
	g_free(it->menu);
	it->menu = menu && strcmp(menu, "/") ? g_strdup(menu) : NULL;
	g_free(it->title);
	it->title = g_strdup(title && *title ? title : "Tray");

	if (it->icon)
		cairo_surface_destroy(it->icon);
	it->icon = NULL;
	if (attention) {
		name = lookupstr(dict, "AttentionIconName");
		if (!(it->icon = namedicon(name, dir))) {
			pix = g_variant_lookup_value(dict, "AttentionIconPixmap", G_VARIANT_TYPE("a(iiay)"));
			it->icon = pixmapicon(pix);
			if (pix)
				g_variant_unref(pix);
		}
	}
	if (!it->icon && !(it->icon = namedicon(lookupstr(dict, "IconName"), dir))) {
		pix = g_variant_lookup_value(dict, "IconPixmap", G_VARIANT_TYPE("a(iiay)"));
		it->icon = pixmapicon(pix);
		if (pix)
			g_variant_unref(pix);
	}
	g_variant_unref(dict);
	g_variant_unref(r);
	g_free(id);
	changed();
}

static void
readitem(Item *it)
{
	g_dbus_connection_call(bus, it->bus, it->path, "org.freedesktop.DBus.Properties", "GetAll",
		g_variant_new("(s)", ITEMIFACE), G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE,
		5000, NULL, gotprops, g_strdup(it->id));
}

/* ---------------------------------------------------------- the registry */

static void
itemsignal(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface,
	const gchar *signal, GVariant *params, gpointer data)
{
	Item *it = finditem(data);

	if (it && g_str_has_prefix(signal, "New"))
		readitem(it);
}

static void
removeitem(Item *it)
{
	char *id = it->id;

	g_bus_unwatch_name(it->watch);
	g_dbus_connection_signal_unsubscribe(bus, it->sub);
	if (it->icon)
		cairo_surface_destroy(it->icon);
	g_free(it->bus);
	g_free(it->path);
	g_free(it->menu);
	g_free(it->title);
	memmove(it, it + 1, (items + nitems - it - 1) * sizeof *it);
	nitems--;
	emit("StatusNotifierItemUnregistered", g_variant_new("(s)", id));
	g_free(id);
	changed();
}

static void
vanished(GDBusConnection *c, const gchar *name, gpointer data)
{
	int i;

	/* Every item on that connection goes with it. */
	for (i = nitems - 1; i >= 0; i--)
		if (!strcmp(items[i].bus, name))
			removeitem(&items[i]);
}

/* service is a bus name (its object at /StatusNotifierItem) or a path on
 * the sender's own connection. */
static void
additem(const char *sender, const char *service)
{
	Item *it;
	char *id;

	if (*service == '/')
		id = g_strconcat(sender, service, NULL);
	else
		id = g_strdup(service);
	if (finditem(id) || nitems >= MAXITEMS) {
		g_free(id);
		return;
	}
	it = &items[nitems++];
	memset(it, 0, sizeof *it);
	it->id = id;
	it->bus = g_strdup(sender);
	it->path = g_strdup(*service == '/' ? service : "/StatusNotifierItem");
	it->watch = g_bus_watch_name_on_connection(bus, sender, G_BUS_NAME_WATCHER_FLAGS_NONE,
		NULL, vanished, NULL, NULL);
	it->sub = g_dbus_connection_signal_subscribe(bus, sender, ITEMIFACE, NULL, it->path, NULL,
		G_DBUS_SIGNAL_FLAGS_NONE, itemsignal, g_strdup(id), g_free);
	emit("StatusNotifierItemRegistered", g_variant_new("(s)", id));
	readitem(it);
}

static void
watchercall(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface,
	const gchar *method, GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
	const char *s;

	if (!strcmp(method, "RegisterStatusNotifierItem")) {
		g_variant_get(params, "(&s)", &s);
		additem(sender, s);
	}
	g_dbus_method_invocation_return_value(inv, NULL);
}

static GVariant *
watcherget(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface,
	const gchar *prop, GError **error, gpointer data)
{
	GVariantBuilder b;
	int i;

	if (!strcmp(prop, "IsStatusNotifierHostRegistered"))
		return g_variant_new_boolean(TRUE);
	if (!strcmp(prop, "ProtocolVersion"))
		return g_variant_new_int32(0);
	g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
	for (i = 0; i < nitems; i++)
		g_variant_builder_add(&b, "s", items[i].id);
	return g_variant_builder_end(&b);
}

static void
acquired(GDBusConnection *c, const gchar *name, gpointer data)
{
	watcher = 1;
	emit("StatusNotifierHostRegistered", NULL);
}

static void
lost(GDBusConnection *c, const gchar *name, gpointer data)
{
	if (!watcher)
		fputs("devos-bar: another program is the tray's watcher; no tray\n", stderr);
	watcher = 0;
}

void
sni_start(int px, void (*fn)(void))
{
	static const GDBusInterfaceVTable vtable = { watchercall, watcherget, NULL, { 0 } };
	GDBusNodeInfo *info;
	char host[64];

	iconpx = px;
	changed = fn;
	if (!(bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL)))
		return;
	dv_iconsetup(NULL);
	info = g_dbus_node_info_new_for_xml(watcherxml, NULL);
	g_dbus_connection_register_object(bus, "/StatusNotifierWatcher", info->interfaces[0],
		&vtable, NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
	g_bus_own_name_on_connection(bus, "org.kde.StatusNotifierWatcher", G_BUS_NAME_OWNER_FLAGS_NONE,
		acquired, lost, NULL, NULL);
	snprintf(host, sizeof host, "org.kde.StatusNotifierHost-%d", (int)getpid());
	g_bus_own_name_on_connection(bus, host, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
}

/* ------------------------------------------------------------ the bar's */

static Item *
shown(int i)
{
	int j;

	for (j = 0; j < nitems; j++)
		if (!items[j].passive && i-- == 0)
			return &items[j];
	return NULL;
}

int
sni_count(void)
{
	int i, n = 0;

	for (i = 0; i < nitems; i++)
		n += !items[i].passive;
	return n;
}

cairo_surface_t *
sni_icon(int i)
{
	Item *it = shown(i);

	return it ? it->icon : NULL;
}

/* ---------------------------------------------------------------- menus */

typedef struct {
	char *bus, *path, *title;
	GString *lines, *out;
	GArray *ids;
} Menu;

static void
menufree(Menu *m)
{
	g_free(m->bus);
	g_free(m->path);
	g_free(m->title);
	g_string_free(m->lines, TRUE);
	g_string_free(m->out, TRUE);
	g_array_unref(m->ids);
	g_free(m);
}

/* A label without its mnemonic's underscore ("__" is one underscore). */
static void
addlabel(GString *s, const char *l)
{
	for (; *l; l++) {
		if (*l == '_' && *++l == '\0')
			break;
		if (*l != '\n' && *l != '\t')
			g_string_append_c(s, *l);
	}
}

/* Each item a line: the submenus' labels before it, a check when it's on. */
static void
flatten(Menu *m, GVariant *node, const char *prefix)
{
	GVariant *props, *children, *child;
	GVariantIter it;
	gint32 id, toggle;
	gboolean visible, enabled;
	const char *type, *label, *display;
	GString *line;

	g_variant_get(node, "(i@a{sv}@av)", &id, &props, &children);
	g_variant_iter_init(&it, children);
	while (g_variant_iter_next(&it, "v", &child)) {
		GVariant *cprops, *cchildren;
		gint32 cid;

		g_variant_get(child, "(i@a{sv}@av)", &cid, &cprops, &cchildren);
		visible = enabled = TRUE;
		type = label = display = NULL;
		toggle = 0;
		g_variant_lookup(cprops, "visible", "b", &visible);
		g_variant_lookup(cprops, "enabled", "b", &enabled);
		g_variant_lookup(cprops, "type", "&s", &type);
		g_variant_lookup(cprops, "label", "&s", &label);
		g_variant_lookup(cprops, "children-display", "&s", &display);
		g_variant_lookup(cprops, "toggle-state", "i", &toggle);
		if (visible && !(type && !strcmp(type, "separator")) && label && *label) {
			line = g_string_new(prefix);
			if (toggle == 1)
				g_string_append(line, "✓ ");
			addlabel(line, label);
			if (g_variant_n_children(cchildren) || (display && !strcmp(display, "submenu"))) {
				g_string_append(line, " › ");
				flatten(m, child, line->str);
			} else if (enabled) {
				g_string_append_printf(m->lines, "%s\n", line->str);
				g_array_append_val(m->ids, cid);
			}
			g_string_free(line, TRUE);
		}
		g_variant_unref(cprops);
		g_variant_unref(cchildren);
		g_variant_unref(child);
	}
	g_variant_unref(props);
	g_variant_unref(children);
}

static gboolean
menupicked(gint fd, GIOCondition cond, gpointer data)
{
	Menu *m = data;
	char buf[1024], *line, *nl;
	ssize_t n;
	guint i;
	gint32 id;

	if ((n = read(fd, buf, sizeof buf)) > 0) {
		g_string_append_len(m->out, buf, n);
		return G_SOURCE_CONTINUE;
	}
	close(fd);
	if ((nl = strchr(m->out->str, '\n')))
		*nl = '\0';
	/* the line picked, found among those offered */
	for (i = 0, line = m->lines->str; *m->out->str && i < m->ids->len; i++) {
		nl = strchr(line, '\n');
		if ((size_t)(nl - line) == strlen(m->out->str) && !strncmp(line, m->out->str, nl - line)) {
			id = g_array_index(m->ids, gint32, i);
			g_dbus_connection_call(bus, m->bus, m->path, MENUIFACE, "Event",
				g_variant_new("(isvu)", id, "clicked", g_variant_new_int32(0), (guint32)0),
				NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
			break;
		}
		line = nl + 1;
	}
	menufree(m);
	return G_SOURCE_REMOVE;
}

static void
gotlayout(GObject *src, GAsyncResult *res, gpointer data)
{
	Menu *m = data;
	GVariant *r, *layout;
	guint32 revision;
	char *argv[] = { "devos-ui", "menu", m->title, NULL };
	gint in, out;
	ssize_t done = 0, n;

	if (!(r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL))) {
		menufree(m);
		return;
	}
	g_variant_get(r, "(u@(ia{sv}av))", &revision, &layout);
	flatten(m, layout, "");
	g_variant_unref(layout);
	g_variant_unref(r);
	if (!m->ids->len || !g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
		NULL, NULL, NULL, &in, &out, NULL, NULL)) {
		menufree(m);
		return;
	}
	while (done < (ssize_t)m->lines->len && (n = write(in, m->lines->str + done, m->lines->len - done)) > 0)
		done += n;
	close(in);
	g_unix_fd_add(out, G_IO_IN | G_IO_HUP | G_IO_ERR, menupicked, m);
}

static void
showmenu(Item *it)
{
	Menu *m = g_new0(Menu, 1);

	m->bus = g_strdup(it->bus);
	m->path = g_strdup(it->menu);
	m->title = g_strdup(it->title ? it->title : "Tray");
	m->lines = g_string_new(NULL);
	m->out = g_string_new(NULL);
	m->ids = g_array_new(FALSE, FALSE, sizeof(gint32));
	g_dbus_connection_call(bus, m->bus, m->path, MENUIFACE, "AboutToShow", g_variant_new("(i)", 0),
		NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
	g_dbus_connection_call(bus, m->bus, m->path, MENUIFACE, "GetLayout",
		g_variant_new("(ii@as)", 0, -1, g_variant_new_strv(NULL, 0)),
		G_VARIANT_TYPE("(u(ia{sv}av))"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, gotlayout, m);
}

/* Activate refused (an item that only has a menu): the menu instead. */
static void
activated(GObject *src, GAsyncResult *res, gpointer data)
{
	char *id = data;
	GVariant *r;
	Item *it;

	if ((r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL)))
		g_variant_unref(r);
	else if ((it = finditem(id)) && it->menu)
		showmenu(it);
	g_free(id);
}

void
sni_click(int i, int button, int x, int y)
{
	Item *it = shown(i);

	if (!it)
		return;
	switch (button) {
	case 1:
		if (it->ismenu && it->menu)
			showmenu(it);
		else
			g_dbus_connection_call(bus, it->bus, it->path, ITEMIFACE, "Activate",
				g_variant_new("(ii)", x, y), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL,
				activated, g_strdup(it->id));
		break;
	case 2:
		g_dbus_connection_call(bus, it->bus, it->path, ITEMIFACE, "SecondaryActivate",
			g_variant_new("(ii)", x, y), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
		break;
	case 3:
		if (it->menu)
			showmenu(it);
		else
			g_dbus_connection_call(bus, it->bus, it->path, ITEMIFACE, "ContextMenu",
				g_variant_new("(ii)", x, y), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
		break;
	case 4: case 5: case 6: case 7:
		g_dbus_connection_call(bus, it->bus, it->path, ITEMIFACE, "Scroll",
			g_variant_new("(is)", button == 4 || button == 6 ? 1 : -1,
				button <= 5 ? "vertical" : "horizontal"),
			NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
		break;
	}
}
