/* The power panel on this machine: UPower for the battery (its signals say
 * when it changes, its history gives the last 24 hours), sysfs for the live
 * draw and the cycle count, TLP's run file for the mode and `pkexec tlp` to
 * change it. */
#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <upower.h>

#include "power.h"

#define TLPRUN "/run/tlp/last_pwr"

static UpClient *client;
static UpDevice *display, *battery;
static char sysfs[256];
static GFileMonitor *tlpmonitor;
static time_t lasthistory;
static int forcehistory = 1;
static const char *tlpnames[] = { "power-saver", "balanced", "performance" };

static int
readnumber(const char *name, double *out)
{
	char path[320], buf[64];
	FILE *f;
	int ok;

	snprintf(path, sizeof path, "%s/%s", sysfs, name);
	if (!*sysfs || !(f = fopen(path, "r")))
		return 0;
	ok = fgets(buf, sizeof buf, f) != NULL;
	fclose(f);
	if (!ok)
		return 0;
	*out = strtod(buf, NULL);
	return 1;
}

/* TLP writes "<profile> <power source>", its profile 0 performance, 1
 * balanced, 2 power saver */
static void
readprofile(void)
{
	FILE *f = fopen(TLPRUN, "r");
	int p = -1;

	if (f) {
		if (fscanf(f, "%d", &p) != 1)
			p = -1;
		fclose(f);
	}
	pw.profile = p == 0 ? PROFILE_PERFORMANCE : p == 1 ? PROFILE_BALANCED : p == 2 ? PROFILE_SAVER : -1;
}

static void
history(time_t now)
{
	GPtrArray *items;
	GError *err = NULL;
	Reading *r;
	int n = 0, i;

	if (!battery || !(items = up_device_get_history_sync(battery, "charge", 25 * 3600, 2000, NULL, &err))) {
		g_clear_error(&err);
		hoursfrom(NULL, 0, now, !pw.onbattery, pw.percent);
		return;
	}
	r = g_new(Reading, items->len);
	/* newest first; state 0 marks a restart, with no level */
	for (i = (int)items->len - 1; i >= 0; i--) {
		UpHistoryItem *h = g_ptr_array_index(items, i);

		if (up_history_item_get_state(h) == UP_DEVICE_STATE_UNKNOWN)
			continue;
		r[n++] = (Reading){ up_history_item_get_time(h), up_history_item_get_value(h),
		                    (int)up_history_item_get_state(h) };
	}
	hoursfrom(r, n, now, !pw.onbattery, pw.percent);
	g_free(r);
	g_ptr_array_unref(items);
}

static void
refresh(void)
{
	gboolean present = FALSE;
	guint state = 0;
	gdouble percent = 0, energy = 0, full = 0, design = 0, rate = 0;
	gint64 tofull = 0, toempty = 0;
	gint cycles = -1;
	double v, a;
	time_t now = time(NULL);
	char path[300];

	g_object_get(display, "is-present", &present, "state", &state, "percentage", &percent, "energy", &energy,
	             "energy-full", &full, "energy-rate", &rate, "time-to-full", &tofull, "time-to-empty", &toempty,
	             NULL);
	pw.present = present;
	pw.onbattery = up_client_get_on_battery(client);
	pw.state = (int)state;
	pw.percent = percent;
	pw.energy = energy;
	pw.full = full;
	pw.tofull = tofull;
	pw.toempty = toempty;
	pw.design = 0;
	pw.cycles = -1;
	if (battery) {
		g_object_get(battery, "energy-full-design", &design, "charge-cycles", &cycles, NULL);
		pw.design = design;
		pw.cycles = cycles > 0 ? cycles : -1;
	}
	if (pw.cycles < 0 && readnumber("cycle_count", &v) && v > 0)
		pw.cycles = (int)v;

	/* the draw as the battery reports it now, as omarchy-battery-status
	 * reads it; UPower's own averages a falling charge */
	if (readnumber("power_now", &v))
		pw.rate = v / 1e6;
	else if (readnumber("current_now", &a) && readnumber("voltage_now", &v))
		pw.rate = a * v / 1e12;
	else
		pw.rate = rate;
	if (pw.rate < 0)
		pw.rate = -pw.rate;

	/* the history is a D-Bus call: on UPower's signals, else once a minute */
	if (forcehistory || now - lasthistory >= 60) {
		history(now);
		lasthistory = now;
		forcehistory = 0;
	}
	snprintf(path, sizeof path, "%s/devos/screen", g_get_user_state_dir());
	{
		FILE *f = fopen("/proc/stat", "r");
		char line[256];
		long long btime = 0;

		while (f && fgets(line, sizeof line, f))
			if (sscanf(line, "btime %lld", &btime) == 1)
				break;
		if (f)
			fclose(f);
		screenfrom(path, now, (time_t)btime);
	}
	powerchanged();
}

static void
changed(GObject *obj, GParamSpec *spec, gpointer data)
{
	forcehistory = 1;
	refresh();
}

static void
tlpchanged(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent ev, gpointer data)
{
	if (ev != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT && ev != G_FILE_MONITOR_EVENT_CREATED &&
	    ev != G_FILE_MONITOR_EVENT_CHANGED)
		return;
	if (!pw.profilebusy)
		readprofile();
	powerchanged();
}

static int
start(void)
{
	GPtrArray *devices;
	GError *err = NULL;
	guint i;

	if (!(client = up_client_new_full(NULL, &err))) {
		g_clear_error(&err);
		return 0;
	}
	display = up_client_get_display_device(client);
	devices = up_client_get_devices2(client);
	for (i = 0; devices && i < devices->len; i++) {
		UpDevice *d = g_ptr_array_index(devices, i);
		guint kind = 0;
		gboolean supply = FALSE;
		gchar *native = NULL;

		g_object_get(d, "kind", &kind, "power-supply", &supply, "native-path", &native, NULL);
		if (kind == UP_DEVICE_KIND_BATTERY && supply && !battery) {
			battery = g_object_ref(d);
			if (native && *native && !strchr(native, '/'))
				snprintf(sysfs, sizeof sysfs, "/sys/class/power_supply/%s", native);
			else if (native && *native)
				snprintf(sysfs, sizeof sysfs, "%s", native);
		}
		g_free(native);
	}
	if (devices)
		g_ptr_array_unref(devices);

	pw.profiles = g_file_test("/usr/bin/tlp", G_FILE_TEST_IS_EXECUTABLE) ? NPROFILES : 0;
	if (pw.profiles) {
		GFile *f = g_file_new_for_path(TLPRUN);

		readprofile();
		if ((tlpmonitor = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL)))
			g_signal_connect(tlpmonitor, "changed", G_CALLBACK(tlpchanged), NULL);
		g_object_unref(f);
	}
	g_signal_connect(display, "notify", G_CALLBACK(changed), NULL);
	g_signal_connect(client, "notify::on-battery", G_CALLBACK(changed), NULL);
	refresh();
	return 1;
}

static void
switched(GPid pid, gint status, gpointer data)
{
	GError *err = NULL;
	int want = GPOINTER_TO_INT(data);

	g_spawn_close_pid(pid);
	pw.profilebusy = 0;
	readprofile();
	/* pkexec's 126 is the password dialog dismissed: nothing to say */
	if (!g_spawn_check_wait_status(status, &err) && !g_error_matches(err, G_SPAWN_EXIT_ERROR, 126))
		snprintf(pw.profileerror, sizeof pw.profileerror, "Couldn't switch to %s", tlpnames[want]);
	g_clear_error(&err);
	powerchanged();
}

/* TLP's modes need root: pkexec asks through the session's polkit dialog. */
static void
setprofile(int profile)
{
	char *argv[] = { "pkexec", "/usr/bin/tlp", (char *)tlpnames[profile], NULL };
	GError *err = NULL;
	GPid pid;

	if (pw.profilebusy || profile < 0 || profile >= NPROFILES || profile == pw.profile)
		return;
	*pw.profileerror = '\0';
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL,
	                   NULL, NULL, &pid, &err)) {
		snprintf(pw.profileerror, sizeof pw.profileerror, "%s", err->message);
		g_error_free(err);
		powerchanged();
		return;
	}
	pw.profilebusy = 1;
	pw.profile = profile; /* shown at once, as Omarchy's setProfile */
	g_child_watch_add(pid, switched, GINT_TO_POINTER(profile));
	powerchanged();
}

const Backend upower = { start, refresh, setprofile };
