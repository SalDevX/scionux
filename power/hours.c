/* The last 24 hours, as Omarchy's battery service tallies them (Service.qml's
 * recordUsage, Model.js's usageChart), from what this machine keeps instead:
 * UPower's charge history for the level and external power, and the screen
 * log the session writes for the screen. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "power.h"

#define MAXGAP 1800 /* readings further apart may span a sleep */

static int
plugged(int state)
{
	return state == BAT_CHARGING || state == BAT_FULL || state == BAT_PENDINGCHARGE;
}

/* Adds the part of [from, to) in each hour to its plugged or screen time. */
static void
spread(time_t from, time_t to, int screen)
{
	time_t oldest = pw.hours[0].start, end;
	int i;

	if (from < oldest)
		from = oldest;
	for (; from < to; from = end) {
		i = (int)((from - oldest) / 3600);
		if (i < 0 || i > 23)
			break;
		end = pw.hours[i].start + 3600 < to ? pw.hours[i].start + 3600 : to;
		if (screen)
			pw.hours[i].screen += end - from;
		else
			pw.hours[i].plugged += end - from;
	}
}

/* r: readings oldest first; the last span runs from the newest to now, in
 * the state and level the battery is in now. */
void
hoursfrom(const Reading *r, int n, time_t now, int pluggednow, double levelnow)
{
	time_t current = now - now % 3600, oldest = current - 23 * 3600;
	int i, k, before;
	double ref;

	for (i = 0; i < 24; i++) {
		double screen = pw.hours[i].start == oldest + i * 3600 ? pw.hours[i].screen : 0;

		pw.hours[i] = (Hour){ .start = oldest + i * 3600, .level = -1, .screen = screen };
	}
	pw.used = 0;
	ref = -1;
	for (k = 0; k < n; k++) {
		Reading a = r[k], b = k + 1 < n ? r[k + 1]
		                               : (Reading){ now, levelnow, pluggednow ? BAT_CHARGING : BAT_DISCHARGING };
		int lng = b.at - a.at > MAXGAP;
		/* UPower writes nothing while the level holds: a long gap that
		 * starts on power and ends within a few percent of where it began
		 * was on power until its end, unplugged only then */
		int held = plugged(a.state) && fabs(a.level - b.level) < 3;

		if (b.at < oldest)
			continue;
		if (a.at >= oldest) {
			i = (int)((a.at - oldest) / 3600);
			pw.hours[i].level = a.level, pw.hours[i].measured = 1;
		}
		/* what was used: drops while on battery, below the lowest level
		 * since the charge last rose, so the readings' wobble of a few
		 * tenths isn't counted again and again; a drop since a reading
		 * older than the window is mostly older drain */
		if (plugged(a.state) || ref < 0)
			ref = a.level;
		if (a.at >= oldest && b.level < ref) {
			pw.used += ref - b.level;
			ref = b.level;
		} else if (b.level < ref) {
			ref = b.level;
		}
		/* plugged at both ends of a long gap: on power throughout, and the
		 * hours inside it measured, since UPower writes only on a change */
		if (plugged(a.state) && (!lng || plugged(b.state) || held)) {
			spread(a.at, b.at, 0);
			for (i = 0; i < 24; i++)
				if (pw.hours[i].start > a.at && pw.hours[i].start + 3600 <= b.at && !pw.hours[i].measured) {
					double t = (double)(pw.hours[i].start + 3600 - a.at) / (b.at - a.at);

					pw.hours[i].level = a.level + (b.level - a.level) * t;
					pw.hours[i].measured = 1;
				}
		}
	}
	pw.hours[23].level = levelnow, pw.hours[23].measured = 1;

	/* an hour without a reading sits on the line between its neighbours */
	for (before = -1, i = 0; i < 24; i++) {
		if (!pw.hours[i].measured)
			continue;
		if (before >= 0)
			for (k = before + 1; k < i; k++)
				pw.hours[k].level = pw.hours[before].level +
				                    (pw.hours[i].level - pw.hours[before].level) * (k - before) / (i - before);
		before = i;
	}
	for (i = 0; i < 24; i++) {
		if (pw.hours[i].plugged > 3600)
			pw.hours[i].plugged = 3600;
		pw.hours[i].change = i > 0 && pw.hours[i - 1].level >= 0 && pw.hours[i].level >= 0
		                     ? pw.hours[i].level - pw.hours[i - 1].level : 0;
	}
}

/* The screen log: "<unix time> on|off" a line, written at login and logout
 * and around the lock (devos-dwm-session, devos-dwm-lock). The screen counts
 * as on while the session is unlocked: the lock comes with the screen going
 * off at idle and before sleep. A session that ended without its "off" (a
 * crash) counts until its next line in the same boot, and not past a boot. */
void
screenfrom(const char *path, time_t now, time_t boot)
{
	FILE *f = fopen(path, "r");
	char line[64], word[8];
	long long t;
	time_t on = 0;
	int i, ison = 0;

	for (i = 0; i < 24; i++)
		pw.hours[i].screen = 0;
	pw.screen = 0;
	if (f) {
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "%lld %7s", &t, word) != 2)
				continue;
			if (ison && !(on < boot && (time_t)t >= boot))
				spread(on, (time_t)t, 1);
			ison = !strcmp(word, "on");
			on = (time_t)t;
		}
		fclose(f);
	}
	if (ison && on >= boot)
		spread(on, now, 1);
	for (i = 0; i < 24; i++) {
		if (pw.hours[i].screen > 3600)
			pw.hours[i].screen = 3600;
		pw.screen += pw.hours[i].screen;
	}
}
