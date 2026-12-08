/* Invented batteries for trying the panel: nothing real is read or changed.
 * DEVOS_POWERDEMO picks the state: draining (the default), charging, full,
 * holding, low, none (no battery) or notlp (no modes to pick). */
#include <glib.h>
#include <stdlib.h>
#include <string.h>

#include "power.h"

static const char *mode;

static gboolean
switched(gpointer data)
{
	pw.profilebusy = 0;
	pw.profile = GPOINTER_TO_INT(data);
	powerchanged();
	return G_SOURCE_REMOVE;
}

static void
refresh(void)
{
	time_t now = time(NULL), current = now - now % 3600;
	Reading r[64];
	int n = 0, i, charging = !strcmp(mode, "charging"), full = !strcmp(mode, "full"),
	    holding = !strcmp(mode, "holding"), low = !strcmp(mode, "low");
	double level;

	pw.present = strcmp(mode, "none") != 0;
	pw.onbattery = !(charging || full || holding);
	pw.percent = charging ? 63.4 : full ? 100 : holding ? 95 : low ? 8.2 : 71.6;
	pw.state = charging ? BAT_CHARGING : full ? BAT_FULL : holding ? BAT_PENDINGCHARGE : BAT_DISCHARGING;
	pw.full = 96.3;
	pw.design = 99.5;
	pw.energy = pw.full * pw.percent / 100;
	pw.rate = charging ? 41.7 : pw.onbattery ? 9.4 : 0.6;
	pw.tofull = pw.toempty = 0;
	pw.cycles = 214;

	/* a day: overnight asleep on the desk, a morning on the charger, an
	 * afternoon on battery, plugged in again at dinner (in the charging,
	 * full and holding states) */
	level = 88;
	r[n++] = (Reading){ current - 23 * 3600 + 600, level, BAT_DISCHARGING };
	r[n++] = (Reading){ current - 22 * 3600 + 1200, level -= 9, BAT_DISCHARGING };
	r[n++] = (Reading){ current - 21 * 3600 + 300, level -= 6, BAT_DISCHARGING };
	/* asleep for eight hours: no readings, a small drop */
	r[n++] = (Reading){ current - 13 * 3600 + 900, level -= 3, BAT_CHARGING };
	for (i = 12; i >= 10; i--)
		r[n++] = (Reading){ current - i * 3600 + 1800, level = level + 9 > 100 ? 100 : level + 9,
		                    BAT_CHARGING };
	r[n++] = (Reading){ current - 9 * 3600 + 1200, level = 100, BAT_FULL };
	for (i = 8; i >= 1; i--)
		r[n++] = (Reading){ current - i * 3600 + 2400, level -= i == 4 ? 15 : 6, BAT_DISCHARGING };
	if (!pw.onbattery)
		r[n++] = (Reading){ current - 1800, level, BAT_CHARGING };
	hoursfrom(r, n, now, !pw.onbattery, pw.percent);
	for (i = 0; i < 24; i++)
		pw.hours[i].screen = i < 3 ? 2400 : i < 11 ? 0 : i < 13 ? 1200 : 3000;
	for (pw.screen = 0, i = 0; i < 24; i++)
		pw.screen += pw.hours[i].screen;
	powerchanged();
}

static int
start(void)
{
	mode = getenv("DEVOS_POWERDEMO");
	if (!mode || !*mode)
		mode = "draining";
	pw.profiles = strcmp(mode, "notlp") ? NPROFILES : 0;
	pw.profile = PROFILE_BALANCED;
	refresh();
	return 1;
}

/* a switch takes a moment, as pkexec and TLP do */
static void
setprofile(int profile)
{
	if (pw.profilebusy || profile == pw.profile)
		return;
	pw.profilebusy = 1;
	pw.profile = profile;
	g_timeout_add(600, switched, GINT_TO_POINTER(profile));
	powerchanged();
}

const Backend demo = { start, refresh, setprofile };
