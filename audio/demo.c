/* Invented devices and apps for trying the panel: nothing real is read or
 * changed. DEVOS_AUDIODEMO picks a start: playing (the default), muted,
 * quiet (nothing playing), nomic (no input) or browser (Spotify's stream
 * named only "audio-src" beside a browser's, for the names devos-media's
 * players give them). */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"

static guint peakid;

static gboolean
talk(gpointer data)
{
	static int t;
	double v = fabs(sin(t * 0.37) * sin(t * 0.11)) * 0.8;

	t++;
	au.peak = au.inmuted ? 0 : v;
	peakchanged();
	return G_SOURCE_CONTINUE;
}

static void
add(Dev *list, int *n, const char *name, const char *label, int sink)
{
	Dev *d = &list[(*n)++];
	char blob[300];

	d->index = 40 + *n + (sink ? 0 : 20);
	snprintf(d->name, sizeof d->name, "%s", name);
	snprintf(d->label, sizeof d->label, "%s", label);
	friendlylabel(d->label);
	snprintf(blob, sizeof blob, "%s %s", name, label);
	d->kind = devkind(sink, blob);
}

static void
stream(const char *label, double v, int muted)
{
	Stream *s = &au.streams[au.nstreams];

	s->index = 100 + au.nstreams++;
	snprintf(s->label, sizeof s->label, "%s", label);
	s->volume = v;
	s->muted = muted;
}

static int
start(void)
{
	const char *mode = getenv("DEVOS_AUDIODEMO");

	if (!mode || !*mode)
		mode = "playing";
	add(au.sinks, &au.nsinks, "alsa_output.pci-0000_00_1b.0.analog-stereo", "Built-in Audio Analog Stereo", 1);
	add(au.sinks, &au.nsinks, "bluez_output.AC_80_0A_00_00_00.1", "WH-1000XM4 Headphones", 1);
	add(au.sinks, &au.nsinks, "alsa_output.pci-0000_00_03.0.hdmi-stereo", "LG HDR 4K HDMI Output", 1);
	au.sink = 0;
	au.outvol = 0.62;
	au.outmuted = !strcmp(mode, "muted");
	if (strcmp(mode, "nomic")) {
		add(au.sources, &au.nsources, "alsa_input.pci-0000_00_1b.0.analog-stereo",
		    "Built-in Audio Internal Microphones", 0);
		add(au.sources, &au.nsources, "alsa_input.usb-Apple_FaceTime_HD_Camera", "FaceTime HD Camera", 0);
		au.source = 0;
		au.invol = 0.8;
		au.inmuted = !strcmp(mode, "muted");
		peakid = g_timeout_add(40, talk, NULL);
	} else {
		au.source = -1;
	}
	au.peak = -1;
	if (!strcmp(mode, "browser")) {
		stream("audio-src", 0.8, 0);
		stream("Chromium", 1.0, 0);
	} else if (strcmp(mode, "quiet")) {
		stream("Spotify", 0.8, 0);
		stream("Firefox", 1.0, 1);
		stream("Zoom", 1.25, 0);
	}
	au.ready = 1;
	audiochanged();
	return 1;
}

static void setoutvol(double v) { au.outvol = fmax(0, fmin(1, v)); audiochanged(); }
static void setinvol(double v) { au.invol = fmax(0, fmin(1, v)); audiochanged(); }
static void setoutmute(int m) { au.outmuted = m; audiochanged(); }
static void setinmute(int m) { au.inmuted = m; audiochanged(); }

static void
setsink(int i)
{
	au.sink = i;
	audiochanged();
}

static void
setsource(int i)
{
	au.source = i;
	audiochanged();
}

static void
setstreamvol(int i, double v)
{
	au.streams[i].volume = fmax(0, fmin(1.5, v));
	audiochanged();
}

static void
setstreammute(int i, int m)
{
	au.streams[i].muted = m;
	audiochanged();
}

const Backend demo = { start, setoutvol, setinvol, setoutmute, setinmute, setsink, setsource, setstreamvol,
                       setstreammute };
