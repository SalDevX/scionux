/* registrar.c: com.canonical.AppMenu.Registrar, the name apps announce their
 * windows' menus to (Qt, Chromium's family, Electron): which window, and the
 * dbusmenu that is its menu. They look for it as they start, so it runs from
 * the login on. The card asks it for the focused window's.
 *
 * It keeps what an app said until the app takes it back or its connection
 * goes. GTK's menus don't come this way: they are properties on the window. */
#include <glib-unix.h>
#include <stdio.h>
#include <sys/prctl.h>

#include "menu.h"

#define NAME "com.canonical.AppMenu.Registrar"
#define PATH "/com/canonical/AppMenu/Registrar"

typedef struct {
	char *bus, *path;
	guint watch;
} Menu;

static GDBusConnection *bus;
static GHashTable *menus;          /* window id: Menu */
static GMainLoop *loop;

static const char xml[] =
	"<node><interface name='" NAME "'>"
	"<method name='RegisterWindow'><arg type='u' direction='in'/><arg type='o' direction='in'/></method>"
	"<method name='UnregisterWindow'><arg type='u' direction='in'/></method>"
	"<method name='GetMenuForWindow'><arg type='u' direction='in'/><arg type='s' direction='out'/><arg type='o' direction='out'/></method>"
	"<method name='GetMenus'><arg type='a(uso)' direction='out'/></method>"
	"<signal name='WindowRegistered'><arg type='u'/><arg type='s'/><arg type='o'/></signal>"
	"<signal name='WindowUnregistered'><arg type='u'/></signal>"
	"</interface></node>";

static void
freemenu(gpointer p)
{
	Menu *m = p;

	g_bus_unwatch_name(m->watch);
	g_free(m->bus);
	g_free(m->path);
	g_free(m);
}

static void
emit(const char *signal, GVariant *args)
{
	g_dbus_connection_emit_signal(bus, NULL, PATH, NAME, signal, args, NULL);
}

static void
drop(guint32 win)
{
	if (g_hash_table_remove(menus, GUINT_TO_POINTER(win)))
		emit("WindowUnregistered", g_variant_new("(u)", win));
}

static void
gone(GDBusConnection *c, const char *name, gpointer win)
{
	drop(GPOINTER_TO_UINT(win));
}

static void
call(GDBusConnection *c, const char *sender, const char *path, const char *iface,
     const char *method, GVariant *args, GDBusMethodInvocation *inv, gpointer data)
{
	guint32 win;
	const char *obj;
	Menu *m;

	if (!strcmp(method, "RegisterWindow")) {
		g_variant_get(args, "(u&o)", &win, &obj);
		m = g_new0(Menu, 1);
		m->bus = g_strdup(sender);
		m->path = g_strdup(obj);
		g_hash_table_replace(menus, GUINT_TO_POINTER(win), m);
		m->watch = g_bus_watch_name_on_connection(bus, sender, G_BUS_NAME_WATCHER_FLAGS_NONE,
			NULL, gone, GUINT_TO_POINTER(win), NULL);
		emit("WindowRegistered", g_variant_new("(uso)", win, sender, obj));
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "UnregisterWindow")) {
		g_variant_get(args, "(u)", &win);
		/* its own alone: one app can't take another's menu away */
		if ((m = g_hash_table_lookup(menus, GUINT_TO_POINTER(win))) && !strcmp(m->bus, sender))
			drop(win);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "GetMenuForWindow")) {
		g_variant_get(args, "(u)", &win);
		m = g_hash_table_lookup(menus, GUINT_TO_POINTER(win));
		g_dbus_method_invocation_return_value(inv, g_variant_new("(so)", m ? m->bus : "", m ? m->path : "/"));
	} else {
		GVariantBuilder b;
		GHashTableIter it;
		gpointer k, v;

		g_variant_builder_init(&b, G_VARIANT_TYPE("a(uso)"));
		g_hash_table_iter_init(&it, menus);
		while (g_hash_table_iter_next(&it, &k, &v))
			g_variant_builder_add(&b, "(uso)", GPOINTER_TO_UINT(k), ((Menu *)v)->bus, ((Menu *)v)->path);
		g_dbus_method_invocation_return_value(inv, g_variant_new("(a(uso))", &b));
	}
}

static void
lost(GDBusConnection *c, const char *name, gpointer data)
{
	if (!c)
		g_main_loop_quit(loop);
	else /* and it becomes ours when that one goes */
		fprintf(stderr, "sxn-appmenu: another program holds %s\n", name);
}

static gboolean
stop(gpointer data)
{
	g_main_loop_quit(loop);
	return G_SOURCE_REMOVE;
}

int
registrar(void)
{
	static const GDBusInterfaceVTable vtable = { .method_call = call };
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);

	/* a name of its own: the lock ends an open card by the program's */
	prctl(PR_SET_NAME, "sxn-registrar");
	if (!(bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL))) {
		fputs("sxn-appmenu: no session bus\n", stderr);
		return 1;
	}
	menus = g_hash_table_new_full(NULL, NULL, NULL, freemenu);
	loop = g_main_loop_new(NULL, FALSE);
	g_dbus_connection_register_object(bus, PATH, info->interfaces[0], &vtable, NULL, NULL, NULL);
	g_bus_own_name_on_connection(bus, NAME, G_BUS_NAME_OWNER_FLAGS_REPLACE, NULL, lost, NULL, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(loop);
	return 0;
}
