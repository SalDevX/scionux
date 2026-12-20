/* Invented devices and apps for trying the panel: nothing real is read or
 * changed. SXN_AUDIODEMO picks a start: playing (the default), muted,
 * quiet (nothing playing), nomic (no input) or browser (Spotify's stream
 * named only "audio-src" beside a browser's, for the names sxn-media's
 * players give them). The built-in card has ports (the headphone jack
 * empty) and profiles, the Bluetooth headphones codecs and a headset mode,
 * Zoom plays to the headphones and records, and the levels move. */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"

static guint peakid;

/* levels that move like sound: the input like talk, each app to its own
 * beat at its own volume, the output the loudest app playing to it */
static gboolean
tick(gpointer data)
{
	static int t;
	double mix = 0;
	int i;

	t++;
	au.peak[IN] = au.def[IN] < 0 ? -1 : au.muted[IN] ? 0 : fabs(sin(t * 0.37) * sin(t * 0.11)) * 0.8;
	for (i = 0; levels && i < au.napps[OUT]; i++) {
		Stream *s = &au.apps[OUT][i];
		double v = s->muted ? 0 : fabs(sin(t * (0.23 + 0.17 * i)) * cos(t * (0.05 + 0.03 * i))) * fmin(1, s->volume);

		s->peak = s->dev >= 0 ? v : -1;
		if (s->dev == au.def[OUT])
			mix = fmax(mix, v);
	}
	au.peak[OUT] = !levels || au.def[OUT] < 0 ? -1 : au.muted[OUT] ? 0 : mix;
	peakchanged();
	return G_SOURCE_CONTINUE;
}

static int
addcard(const char *name)
{
	Card *c = &au.cards[au.ncards];

	c->index = 10 + au.ncards;
	snprintf(c->name, sizeof c->name, "%s", name);
	return au.ncards++;
}

static void
addprofile(int card, const char *name, const char *description, int sinks, int sources)
{
	Card *c = &au.cards[card];
	Opt *o = &c->profiles[c->nprofiles++];

	snprintf(o->name, sizeof o->name, "%s", name);
	o->available = 1;
	o->sinks = sinks;
	o->sources = sources;
	profiletext(name, description, o);
}

static Dev *
adddev(int io, const char *name, const char *label, int card, double volume, const char *info)
{
	Dev *d = &au.devs[io][au.ndevs[io]];
	char blob[300];

	d->index = 40 + au.ndevs[io]++ + (io == OUT ? 0 : 20);
	snprintf(d->name, sizeof d->name, "%s", name);
	snprintf(d->label, sizeof d->label, "%s", label);
	friendlylabel(d->label);
	snprintf(blob, sizeof blob, "%s %s", name, label);
	d->kind = devkind(io == OUT, blob);
	d->card = card;
	d->volume = volume;
	d->stereo = 1;
	d->port = -1;
	snprintf(d->info, sizeof d->info, "%s", info);
	return d;
}

static void
addport(Dev *d, const char *name, const char *label, int available)
{
	Opt *o = &d->ports[d->nports];

	if (d->port < 0)
		d->port = d->nports;
	snprintf(o->name, sizeof o->name, "%s", name);
	snprintf(o->label, sizeof o->label, "%s", label);
	o->available = available;
	d->nports++;
}

static void
app(int io, const char *label, double v, int muted, int dev, int stereo)
{
	Stream *s = &au.apps[io][au.napps[io]];

	s->index = 100 + au.napps[io]++ + (io == OUT ? 0 : 50);
	snprintf(s->label, sizeof s->label, "%s", label);
	s->volume = v;
	s->muted = muted;
	s->dev = dev;
	s->stereo = stereo;
	s->peak = -1;
}

static int
start(void)
{
	const char *mode = getenv("SXN_AUDIODEMO");
	int builtin, bt, hdmi;
	Dev *d;

	if (!mode || !*mode)
		mode = "playing";
	builtin = addcard("alsa_card.pci-0000_00_1b.0");
	addprofile(builtin, "output:analog-stereo+input:analog-stereo", "Analog Stereo Duplex", 1, 1);
	addprofile(builtin, "output:analog-stereo", "Analog Stereo Output", 1, 0);
	addprofile(builtin, "output:iec958-stereo+input:analog-stereo",
	           "Digital Stereo (IEC958) Output + Analog Stereo Input", 1, 1);
	addprofile(builtin, "input:analog-stereo", "Analog Stereo Input", 0, 1);
	bt = addcard("bluez_card.AC_80_0A_00_00_00");
	addprofile(bt, "a2dp-sink-ldac", "High Fidelity Playback (A2DP Sink, codec LDAC)", 1, 0);
	addprofile(bt, "a2dp-sink-aac", "High Fidelity Playback (A2DP Sink, codec AAC)", 1, 0);
	addprofile(bt, "a2dp-sink", "High Fidelity Playback (A2DP Sink, codec SBC)", 1, 0);
	addprofile(bt, "a2dp-sink-sbc_xq", "High Fidelity Playback (A2DP Sink, codec SBC-XQ)", 1, 0);
	addprofile(bt, "headset-head-unit", "Headset Head Unit (HSP/HFP, codec mSBC)", 1, 1);
	addprofile(bt, "headset-head-unit-cvsd", "Headset Head Unit (HSP/HFP, codec CVSD)", 1, 1);
	hdmi = addcard("alsa_card.pci-0000_00_03.0");
	addprofile(hdmi, "output:hdmi-stereo", "Digital Stereo (HDMI) Output", 1, 0);
	addprofile(hdmi, "output:hdmi-surround", "Digital Surround 5.1 (HDMI) Output", 1, 0);

	d = adddev(OUT, "alsa_output.pci-0000_00_1b.0.analog-stereo", "Built-in Audio Analog Stereo", builtin, 0.62,
	           "48 kHz · 32-bit · stereo");
	addport(d, "analog-output-speaker", "Speakers", 1);
	addport(d, "analog-output-headphones", "Headphones", 0);
	d = adddev(OUT, "bluez_output.AC_80_0A_00_00_00.1", "WH-1000XM4 Headphones", bt, 0.45,
	           "LDAC · 48 kHz · 24-bit · stereo");
	d->balance = -0.2;
	adddev(OUT, "alsa_output.pci-0000_00_03.0.hdmi-stereo", "LG HDR 4K HDMI Output", hdmi, 1,
	       "48 kHz · 16-bit · stereo");
	au.def[OUT] = 0;
	au.vol[OUT] = au.devs[OUT][0].volume;
	au.muted[OUT] = au.devs[OUT][0].muted = !strcmp(mode, "muted");
	if (strcmp(mode, "nomic")) {
		d = adddev(IN, "alsa_input.pci-0000_00_1b.0.analog-stereo", "Built-in Audio Internal Microphones", builtin,
		           0.8, "48 kHz · 32-bit · stereo");
		addport(d, "analog-input-internal-mic", "Internal Microphone", 1);
		addport(d, "analog-input-mic", "Microphone", 0);
		d = adddev(IN, "alsa_input.usb-Apple_FaceTime_HD_Camera", "FaceTime HD Camera", -1, 1,
		           "48 kHz · 16-bit · mono");
		d->stereo = 0;
		/* the headphones' input, recording nothing in a music mode */
		d = adddev(IN, "bluez_input.AC:80:0A:00:00:00", "WH-1000XM4 Headphones", bt, 1, "48 kHz · 32-bit float · mono");
		d->stereo = 0;
		d->standin = 1;
		au.def[IN] = 0;
		au.vol[IN] = au.devs[IN][0].volume;
		au.muted[IN] = au.devs[IN][0].muted = !strcmp(mode, "muted");
	} else {
		au.def[IN] = -1;
	}
	if (!strcmp(mode, "browser")) {
		app(OUT, "audio-src", 0.8, 0, 0, 1);
		app(OUT, "Chromium", 1.0, 0, 0, 1);
	} else if (strcmp(mode, "quiet")) {
		app(OUT, "Spotify", 0.8, 0, 0, 1);
		app(OUT, "Firefox", 1.0, 1, 0, 1);
		app(OUT, "Zoom", 1.25, 0, 1, 1);
		if (au.def[IN] >= 0)
			app(IN, "Zoom", 1.0, 0, 0, 0);
	}
	au.peak[OUT] = au.peak[IN] = -1;
	peakid = g_timeout_add(40, tick, NULL);
	au.ready = 1;
	audiochanged();
	return 1;
}

static double
clamp(double v, double lo, double hi)
{
	return fmax(lo, fmin(hi, v));
}

static void
setdevvol(int io, int i, double v)
{
	au.devs[io][i].volume = clamp(v, 0, 1);
	if (i == au.def[io])
		au.vol[io] = au.devs[io][i].volume;
	audiochanged();
}

static void
setdevmute(int io, int i, int m)
{
	au.devs[io][i].muted = m;
	if (i == au.def[io])
		au.muted[io] = m;
	audiochanged();
}

static void
setvol(int io, double v)
{
	if (au.def[io] >= 0)
		setdevvol(io, au.def[io], v);
}

static void
setmute(int io, int m)
{
	if (au.def[io] >= 0)
		setdevmute(io, au.def[io], m);
}

static void
setdefault(int io, int i)
{
	au.def[io] = i;
	au.vol[io] = au.devs[io][i].volume;
	au.muted[io] = au.devs[io][i].muted;
	audiochanged();
}

static void
setdevbalance(int io, int i, double b)
{
	au.devs[io][i].balance = clamp(b, -1, 1);
	audiochanged();
}

static void
setport(int io, int i, int port)
{
	au.devs[io][i].port = port;
	audiochanged();
}

/* a Bluetooth profile is its codec: the card's devices take its format */
static void
setprofile(int card, int profile)
{
	const char *label = au.cards[card].profiles[profile].label, *codec = strstr(label, "· ");
	int headset = !strncmp(au.cards[card].profiles[profile].name, "headset", 7), i;

	au.cards[card].profile = profile;
	for (i = 0; codec && i < au.ndevs[OUT]; i++)
		if (au.devs[OUT][i].card == card) {
			snprintf(au.devs[OUT][i].info, sizeof au.devs[OUT][i].info, "%s · %s", codec + strlen("· "),
			         headset ? "16 kHz · 16-bit · mono" : "48 kHz · 24-bit · stereo");
			au.devs[OUT][i].stereo = !headset;
		}
	for (i = 0; i < au.ndevs[IN]; i++)
		if (au.devs[IN][i].card == card)
			au.devs[IN][i].standin = !headset;
	audiochanged();
}

static void
setappvol(int io, int i, double v)
{
	au.apps[io][i].volume = clamp(v, 0, 1.5);
	audiochanged();
}

static void
setappmute(int io, int i, int m)
{
	au.apps[io][i].muted = m;
	audiochanged();
}

static void
setappbalance(int io, int i, double b)
{
	au.apps[io][i].balance = clamp(b, -1, 1);
	audiochanged();
}

static void
moveapp(int io, int i, int dev)
{
	au.apps[io][i].dev = dev;
	audiochanged();
}

const Backend demo = { start, setvol, setmute, setdefault, setdevvol, setdevmute, setdevbalance, setport,
                       setprofile, setappvol, setappmute, setappbalance, moveapp };
