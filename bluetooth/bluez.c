/* The Bluetooth panel on this machine: BlueZ over D-Bus, following its
 * object manager's signals. While open it scans, and answers pairing for the
 * pairs started here (a PIN of 0000 for old devices, yes to confirmations, a
 * passkey to type shown on the device's row), as the Python panel did. A
 * device that connects with an audio sink becomes the default output, as
 * Omarchy's panel does. */
#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "bt.h"

#define BLUEZ     "org.bluez"
#define ADAPTER   "org.bluez.Adapter1"
#define DEVICE    "org.bluez.Device1"
#define BATTERY   "org.bluez.Battery1"
#define AGENTPATH "/org/devos/bluetooth/agent"

static GDBusConnection *bus;
static GDBusObjectManager *om;
static char adapterpath[128];
static guint readid;

static const char agentxml[] =
	"<node><interface name='org.bluez.Agent1'>"
	"<method name='Release'/>"
	"<method name='RequestPinCode'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
	"<method name='DisplayPinCode'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='RequestPasskey'><arg type='o' direction='in'/><arg type='u' direction='out'/></method>"
	"<method name='DisplayPasskey'><arg type='o' direction='in'/><arg type='u' direction='in'/>"
	"<arg type='q' direction='in'/></method>"
	"<method name='RequestConfirmation'><arg type='o' direction='in'/><arg type='u' direction='in'/></method>"
	"<method name='RequestAuthorization'><arg type='o' direction='in'/></method>"
	"<method name='AuthorizeService'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='Cancel'/>"
	"</interface></node>";

static GVariant *
cached(GDBusObject *o, const char *iface, const char *name)
{
	GDBusInterface *i = g_dbus_object_get_interface(o, iface);
	GVariant *v = i ? g_dbus_proxy_get_cached_property(G_DBUS_PROXY(i), name) : NULL;

	if (i)
		g_object_unref(i);
	return v;
}

static int
flag(GDBusObject *o, const char *iface, const char *name)
{
	GVariant *v = cached(o, iface, name);
	int b = v && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(v);

	if (v)
		g_variant_unref(v);
	return b;
}

static void
text(GDBusObject *o, const char *name, char *out, size_t size)
{
	GVariant *v = cached(o, DEVICE, name);

	*out = '\0';
	if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING))
		snprintf(out, size, "%s", g_variant_get_string(v, NULL));
	if (v)
		g_variant_unref(v);
}

static const char *
pathof(const char *address)
{
	static char path[160];
	GList *objs, *l;

	*path = '\0';
	objs = g_dbus_object_manager_get_objects(om);
	for (l = objs; l; l = l->next) {
		char a[18];

		text(l->data, "Address", a, sizeof a);
		if (*a && !strcasecmp(a, address) && g_str_has_prefix(g_dbus_object_get_object_path(l->data), adapterpath))
			snprintf(path, sizeof path, "%s", g_dbus_object_get_object_path(l->data));
	}
	g_list_free_full(objs, g_object_unref);
	return *path ? path : NULL;
}

static void
readall(void)
{
	GList *objs, *l;
	char passkeys[MAXBT][2][64];
	int i, n = 0;

	/* the agent's messages stay with their devices */
	for (i = 0; i < bt.ndevs && n < MAXBT; i++)
		if (*bt.devs[i].passkey) {
			snprintf(passkeys[n][0], 64, "%s", bt.devs[i].address);
			snprintf(passkeys[n++][1], 64, "%s", bt.devs[i].passkey);
		}
	bt.adapter = bt.powered = bt.discovering = 0;
	bt.ndevs = 0;
	*adapterpath = '\0';
	objs = g_dbus_object_manager_get_objects(om);
	for (l = objs; l; l = l->next) {
		GDBusInterface *a = g_dbus_object_get_interface(l->data, ADAPTER);

		if (a && !*adapterpath) {
			snprintf(adapterpath, sizeof adapterpath, "%s", g_dbus_object_get_object_path(l->data));
			bt.adapter = 1;
			bt.powered = flag(l->data, ADAPTER, "Powered");
			bt.discovering = flag(l->data, ADAPTER, "Discovering");
		}
		if (a)
			g_object_unref(a);
	}
	for (l = objs; l && *adapterpath; l = l->next) {
		GDBusInterface *d = g_dbus_object_get_interface(l->data, DEVICE);
		BtDev *dev;
		GVariant *v;
		char alias[128];

		if (!d)
			continue;
		g_object_unref(d);
		if (!g_str_has_prefix(g_dbus_object_get_object_path(l->data), adapterpath) || bt.ndevs >= MAXBT)
			continue;
		dev = &bt.devs[bt.ndevs++];
		memset(dev, 0, sizeof *dev);
		text(l->data, "Address", dev->address, sizeof dev->address);
		/* Quickshell's deviceName (BlueZ's Name), else the alias */
		text(l->data, "Name", dev->name, sizeof dev->name);
		text(l->data, "Alias", alias, sizeof alias);
		if (!*dev->name)
			snprintf(dev->name, sizeof dev->name, "%s", alias);
		dev->paired = flag(l->data, DEVICE, "Paired") || flag(l->data, DEVICE, "Bonded") ||
		              flag(l->data, DEVICE, "Trusted");
		dev->connected = flag(l->data, DEVICE, "Connected");
		dev->battery = -1;
		if ((v = cached(l->data, BATTERY, "Percentage"))) {
			dev->battery = g_variant_get_byte(v);
			g_variant_unref(v);
		}
		for (i = 0; i < n; i++)
			if (!strcasecmp(passkeys[i][0], dev->address))
				snprintf(dev->passkey, sizeof dev->passkey, "%s", passkeys[i][1]);
	}
	g_list_free_full(objs, g_object_unref);
	btchanged();
}

static gboolean
readidle(gpointer data)
{
	readid = 0;
	readall();
	return G_SOURCE_REMOVE;
}

/* a burst of signals is read once, when the loop is idle */
static void
changed(void)
{
	if (!readid)
		readid = g_idle_add(readidle, NULL);
}

static void
objchanged(GDBusObjectManager *m, GDBusObject *o, gpointer data)
{
	changed();
}

static void
ifacechanged(GDBusObjectManager *m, GDBusObject *o, GDBusInterface *i, gpointer data)
{
	changed();
}

static void
propschanged(GDBusObjectManagerClient *m, GDBusObjectProxy *o, GDBusProxy *p, GVariant *changedprops,
             GStrv invalidated, gpointer data)
{
	changed();
}

static void
agentcall(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
          GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
	if (!strcmp(method, "RequestPinCode")) {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", "0000"));
	} else if (!strcmp(method, "RequestPasskey")) {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", 0));
	} else if (!strcmp(method, "DisplayPasskey") || !strcmp(method, "DisplayPinCode")) {
		const char *dev = NULL, *pin = NULL;
		guint32 key = 0;
		guint16 entered = 0;
		char code[16];
		int i;

		if (!strcmp(method, "DisplayPinCode")) {
			g_variant_get(params, "(&o&s)", &dev, &pin);
			snprintf(code, sizeof code, "%s", pin);
		} else {
			g_variant_get(params, "(&ouq)", &dev, &key, &entered);
			snprintf(code, sizeof code, "%06u", key);
		}
		for (i = 0; i < bt.ndevs; i++) {
			const char *p = pathof(bt.devs[i].address);

			if (p && !strcmp(p, dev))
				snprintf(bt.devs[i].passkey, sizeof bt.devs[i].passkey, "Type %s on it, then Enter", code);
		}
		btchanged();
		g_dbus_method_invocation_return_value(inv, NULL);
	} else {
		g_dbus_method_invocation_return_value(inv, NULL);
	}
}

static const GDBusInterfaceVTable agentvtable = { agentcall, NULL, NULL, { 0 } };

static int
start(void)
{
	GError *err = NULL;
	GDBusNodeInfo *node;

	if (!(bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err))) {
		g_clear_error(&err);
		return 0;
	}
	om = g_dbus_object_manager_client_new_sync(bus, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START, BLUEZ, "/",
	                                           NULL, NULL, NULL, NULL, &err);
	if (!om) {
		g_clear_error(&err);
		return 0;
	}
	g_signal_connect(om, "object-added", G_CALLBACK(objchanged), NULL);
	g_signal_connect(om, "object-removed", G_CALLBACK(objchanged), NULL);
	g_signal_connect(om, "interface-added", G_CALLBACK(ifacechanged), NULL);
	g_signal_connect(om, "interface-removed", G_CALLBACK(ifacechanged), NULL);
	g_signal_connect(om, "interface-proxy-properties-changed", G_CALLBACK(propschanged), NULL);

	/* the agent for pairs started here; another agent answers if this
	 * one can't register */
	if ((node = g_dbus_node_info_new_for_xml(agentxml, NULL))) {
		if (g_dbus_connection_register_object(bus, AGENTPATH, node->interfaces[0], &agentvtable, NULL, NULL, NULL)) {
			GVariant *r = g_dbus_connection_call_sync(bus, BLUEZ, "/org/bluez", "org.bluez.AgentManager1",
			                                          "RegisterAgent",
			                                          g_variant_new("(os)", AGENTPATH, "KeyboardDisplay"), NULL,
			                                          G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL);
			if (r)
				g_variant_unref(r);
		}
		g_dbus_node_info_unref(node);
	}
	readall();
	return 1;
}

static void
discover(void)
{
	if (!*adapterpath || !bt.powered || bt.discovering)
		return;
	g_dbus_connection_call(bus, BLUEZ, adapterpath, ADAPTER, "StartDiscovery", NULL, NULL, G_DBUS_CALL_FLAGS_NONE,
	                       -1, NULL, NULL, NULL);
}

static void
setprop(const char *path, const char *iface, const char *name, GVariant *value, GAsyncReadyCallback done,
        gpointer data)
{
	g_dbus_connection_call(bus, BLUEZ, path, "org.freedesktop.DBus.Properties", "Set",
	                       g_variant_new("(ssv)", iface, name, value), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, done,
	                       data);
}

static void
poweredagain(GObject *src, GAsyncResult *res, gpointer data)
{
	GVariant *r = g_dbus_connection_call_finish(bus, res, NULL);

	if (r)
		g_variant_unref(r);
}

/* switched off with the radio kill switch: lift it, then try again */
static void
powered(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(bus, res, &err);
	char *argv[] = { "rfkill", "unblock", "bluetooth", NULL };

	if (r) {
		g_variant_unref(r);
		return;
	}
	g_clear_error(&err);
	if (GPOINTER_TO_INT(data) && g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
	                                          G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL))
		setprop(adapterpath, ADAPTER, "Powered", g_variant_new_boolean(TRUE), poweredagain, NULL);
}

static void
setpower(int on)
{
	if (*adapterpath)
		setprop(adapterpath, ADAPTER, "Powered", g_variant_new_boolean(on), powered, GINT_TO_POINTER(on));
}

/* the default output follows a device that connects with a sink: PipeWire
 * names it bluez_output.<address with underscores>.<n> */
static int audiotries;
static char audioaddr[18];

static gboolean
audioswitch(gpointer data)
{
	char *out = NULL, prefix[40], *line, *save = NULL;
	char *argv[] = { "pactl", "list", "short", "sinks", NULL };
	int i;

	snprintf(prefix, sizeof prefix, "bluez_output.%s", audioaddr);
	for (i = 13; prefix[i]; i++)
		if (prefix[i] == ':')
			prefix[i] = '_';
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL,
	                 NULL, NULL) && out) {
		for (line = strtok_r(out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
			char *name = strchr(line, '\t'), *end;

			if (!name)
				continue;
			name++;
			if ((end = strchr(name, '\t')))
				*end = '\0';
			if (!strncasecmp(name, prefix, strlen(prefix))) {
				char *set[] = { "pactl", "set-default-sink", name, NULL };

				g_spawn_sync(NULL, set, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL,
				             NULL, NULL, NULL);
				g_free(out);
				return G_SOURCE_REMOVE;
			}
		}
	}
	g_free(out);
	return ++audiotries < 8 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

typedef struct {
	char address[18], path[160];
	int step; /* 0 pairing, 1 connecting */
} Job;

static void
finished(Job *j, GError *err)
{
	int i;

	for (i = 0; i < bt.ndevs; i++)
		if (!strcasecmp(bt.devs[i].address, j->address))
			*bt.devs[i].passkey = '\0';
	if (!err && j->step == 1) {
		snprintf(audioaddr, sizeof audioaddr, "%s", j->address);
		audiotries = 0;
		g_timeout_add(500, audioswitch, NULL);
	}
	btdone(j->address, err ? (g_dbus_error_strip_remote_error(err), err->message) : NULL);
	g_free(j);
}

static void
connected(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(bus, res, &err);

	if (r)
		g_variant_unref(r);
	finished(data, err);
	g_clear_error(&err);
}

static void
trusted(GObject *src, GAsyncResult *res, gpointer data)
{
	Job *j = data;
	GVariant *r = g_dbus_connection_call_finish(bus, res, NULL);

	if (r)
		g_variant_unref(r);
	j->step = 1;
	g_dbus_connection_call(bus, BLUEZ, j->path, DEVICE, "Connect", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 60000, NULL,
	                       connected, j);
}

static void
paired(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(bus, res, &err);

	if (!r && !g_dbus_error_is_remote_error(err)) {
		finished(data, err);
		g_clear_error(&err);
		return;
	}
	/* AlreadyExists is a pair that's done */
	if (!r && err && !strstr(err->message, "AlreadyExists")) {
		finished(data, err);
		g_clear_error(&err);
		return;
	}
	if (r)
		g_variant_unref(r);
	g_clear_error(&err);
	setprop(((Job *)data)->path, DEVICE, "Trusted", g_variant_new_boolean(TRUE), trusted, data);
}

static void
connect(const char *address)
{
	const char *path = pathof(address);
	Job *j;
	int i, known = 0;

	if (!path)
		return;
	for (i = 0; i < bt.ndevs; i++)
		if (!strcasecmp(bt.devs[i].address, address))
			known = bt.devs[i].paired;
	j = g_new0(Job, 1);
	snprintf(j->address, sizeof j->address, "%s", address);
	snprintf(j->path, sizeof j->path, "%s", path);
	if (known) {
		j->step = 1;
		g_dbus_connection_call(bus, BLUEZ, path, DEVICE, "Connect", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 60000, NULL,
		                       connected, j);
	} else {
		g_dbus_connection_call(bus, BLUEZ, path, DEVICE, "Pair", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 60000, NULL,
		                       paired, j);
	}
}

static void
plain(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(bus, res, &err);

	if (r)
		g_variant_unref(r);
	if (err)
		g_dbus_error_strip_remote_error(err);
	btdone(data, err ? err->message : NULL);
	g_clear_error(&err);
	g_free(data);
}

static void
disconnect(const char *address)
{
	const char *path = pathof(address);

	if (path)
		g_dbus_connection_call(bus, BLUEZ, path, DEVICE, "Disconnect", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL,
		                       plain, g_strdup(address));
}

static void
forget(const char *address)
{
	const char *path = pathof(address);

	if (path)
		g_dbus_connection_call(bus, BLUEZ, adapterpath, ADAPTER, "RemoveDevice", g_variant_new("(o)", path), NULL,
		                       G_DBUS_CALL_FLAGS_NONE, -1, NULL, plain, g_strdup(address));
}

const Backend bluez = { start, discover, setpower, connect, disconnect, forget };
