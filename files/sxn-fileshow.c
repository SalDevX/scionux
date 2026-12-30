/* sxn-fileshow: opens the file manager when another app asks for it.
 *
 *   sxn-fileshow <command>     run with the file or folder to show
 *
 * A browser's "show in folder" and the desktop portal call
 * org.freedesktop.FileManager1 on the session bus, and with nobody there the
 * bus starts Thunar for it. Folio can answer it too, but only while a window
 * of it is open; this holds the name all session at next to no cost. While
 * another program has the name it waits its turn. */
#include <gio/gio.h>
#include <stdlib.h>

static const char xml[] =
	"<node><interface name='org.freedesktop.FileManager1'>"
	"<method name='ShowFolders'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='ShowItems'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='ShowItemProperties'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
	"</interface></node>";

static char *command;

/* The first local one, as Folio does: it shows one place at a time. A file
 * is shown chosen in its folder. An item that is itself a folder is opened. */
static void
called(GDBusConnection *bus, const char *sender, const char *path, const char *iface,
	const char *method, GVariant *args, GDBusMethodInvocation *call, gpointer data)
{
	GVariantIter *uris;
	const char *uri;
	char *file = NULL;
	GError *err = NULL;

	g_variant_get(args, "(as&s)", &uris, NULL);
	while (!file && g_variant_iter_next(uris, "&s", &uri))
		file = g_filename_from_uri(uri, NULL, NULL);
	g_variant_iter_free(uris);

	if (file) {
		char *argv[] = { command, "--", file, NULL };

		if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &err)) {
			g_dbus_method_invocation_take_error(call, err);
			g_free(file);
			return;
		}
	}
	g_free(file);
	g_dbus_method_invocation_return_value(call, NULL);
}

static void
connected(GDBusConnection *bus, const char *name, gpointer info)
{
	static const GDBusInterfaceVTable calls = { .method_call = called };

	g_dbus_connection_register_object(bus, "/org/freedesktop/FileManager1",
		((GDBusNodeInfo *)info)->interfaces[0], &calls, NULL, NULL, NULL);
}

static void
lost(GDBusConnection *bus, const char *name, gpointer data)
{
	if (!bus)               /* no bus, or it has gone */
		exit(1);
}

int
main(int argc, char *argv[])
{
	if (argc != 2) {
		g_printerr("usage: sxn-fileshow <command>\n");
		return 2;
	}
	command = argv[1];
	g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.FileManager1", G_BUS_NAME_OWNER_FLAGS_REPLACE,
		connected, NULL, lost, g_dbus_node_info_new_for_xml(xml, NULL), NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
}
