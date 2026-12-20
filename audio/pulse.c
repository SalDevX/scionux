/* The audio panel on this machine: PipeWire through its PulseAudio server
 * (libpulse on GLib's loop). A subscription says when anything changes, and
 * everything is read again, a burst at once: the defaults, the cards and
 * their profiles, the devices and their ports, the apps playing and the apps
 * recording. While the panel is open, record streams with peak detection
 * give the levels, 25 times a second: the input's (it opens the
 * microphone), and with levels set the output's (its monitor) and each
 * playing app's (its output's monitor, following that app alone), these
 * letting an idle device sleep.
 *
 * The output's level and mute are the volume sink's: a DSP sink
 * (a speaker tuning, EasyEffects) chosen as the output is followed through
 * to the hardware it plays into (sxn-audio-output-sink), so the slider
 * moves real loudness and the processing keeps a full-scale input. A level
 * is its loudest channel's, and setting one scales the others with it, so a
 * balance is kept, as sxn-volume keeps it. */
#include <glib.h>
#include <pulse/glib-mainloop.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "audio.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

typedef struct {
	Dev d;
	int hidden;
	int loopback;            /* WirePlumber's Bluetooth input, there in every mode */
	uint32_t card;           /* the server's index; PA_INVALID_INDEX for none */
	pa_cvolume cv;
	pa_channel_map map;
	char monitor[256];       /* a sink's monitor source */
} Found;

typedef struct {
	Stream s;
	uint32_t dev;            /* the sink or source, by the server's index */
	pa_cvolume cv;
	pa_channel_map map;
} FoundApp;

/* a level: a record stream with peak detection */
enum { M_OUT, M_IN, M_APP };
typedef struct {
	int role;
	uint32_t app;            /* the playing app it follows, for M_APP */
	const char *source;
} Want;
typedef struct {
	pa_stream *s;
	int role;
	uint32_t app;
	char source[256];
	double peak;
} Meter;

static pa_glib_mainloop *ml;
static pa_context *ctx;
static Meter meters[2 + MAXSTREAMS];

/* one reading of everything, filled by six answers */
static Found found[2][MAXDEVS];
static FoundApp foundapps[2][MAXSTREAMS];
static Card foundcards[MAXCARDS];
static int nfound[2], nfoundapps[2], nfoundcards, pending, again;
/* every app's and every DSP sink's playback: which sink it plays into, for
 * following a DSP sink to the hardware */
static struct { uint32_t sink; char node[256], app[64]; } inputs[64];
static int ninputs;
static char defsink[256], defsource[256];

/* as published in au: the volumes and channel maps, so a level set keeps
 * the balance; the outputs' monitors, for their levels */
static pa_cvolume devcv[2][MAXDEVS], appcv[2][MAXSTREAMS], volcv;
static pa_channel_map devmap[2][MAXDEVS], appmap[2][MAXSTREAMS];
static char monitors[MAXDEVS][256];
static uint32_t volindex = PA_INVALID_INDEX; /* the volume sink, as finish() found it */
static guint idleid;

static void query(void);
static void peakread(pa_stream *s, size_t bytes, void *data);

static const char *
prop(pa_proplist *p, const char *key)
{
	const char *v = p ? pa_proplist_gets(p, key) : NULL;

	return v && *v ? v : NULL;
}

/* A node's label: the nickname, else the description, made friendly */
static void
devlabel(char *out, size_t size, pa_proplist *p, const char *description, const char *name)
{
	const char *nick = prop(p, "node.nick");

	if (!nick)
		nick = prop(p, "device.profile.description");
	snprintf(out, size, "%s", nick ? nick : description && *description ? description : name);
	friendlylabel(out);
	if (!*out)
		snprintf(out, size, "Unknown");
}

static void
devblob(char *out, size_t size, pa_proplist *p, const char *name, const char *description)
{
	const char *icon = prop(p, "device.icon_name"), *product = prop(p, "device.product.name"),
	           *nick = prop(p, "node.nick"), *bus = prop(p, "device.bus");

	snprintf(out, size, "%s %s %s %s %s %s", name ? name : "", description ? description : "", nick ? nick : "",
	         icon ? icon : "", product ? product : "", bus ? bus : "");
}

/* A device's format: "SBC · 48 kHz · 16-bit · stereo" */
static void
devinfo(char *out, size_t size, const pa_sample_spec *ss, pa_proplist *p)
{
	const char *raw = prop(p, "api.bluez5.codec"), *bits = "";
	char codec[32] = "", rate[16] = "", ch[16] = "";

	if (raw)
		codecname(raw, codec, sizeof codec);
	if (ss->rate % 1000)
		snprintf(rate, sizeof rate, "%.1f kHz", ss->rate / 1000.0);
	else if (ss->rate)
		snprintf(rate, sizeof rate, "%u kHz", ss->rate / 1000);
	switch (ss->format) {
	case PA_SAMPLE_U8: case PA_SAMPLE_ALAW: case PA_SAMPLE_ULAW: bits = "8-bit"; break;
	case PA_SAMPLE_S16LE: case PA_SAMPLE_S16BE: bits = "16-bit"; break;
	case PA_SAMPLE_S24LE: case PA_SAMPLE_S24BE: case PA_SAMPLE_S24_32LE: case PA_SAMPLE_S24_32BE: bits = "24-bit"; break;
	case PA_SAMPLE_S32LE: case PA_SAMPLE_S32BE: bits = "32-bit"; break;
	case PA_SAMPLE_FLOAT32LE: case PA_SAMPLE_FLOAT32BE: bits = "32-bit float"; break;
	default: break;
	}
	if (ss->channels == 1)
		snprintf(ch, sizeof ch, "mono");
	else if (ss->channels == 2)
		snprintf(ch, sizeof ch, "stereo");
	else if (ss->channels == 6)
		snprintf(ch, sizeof ch, "5.1");
	else if (ss->channels == 8)
		snprintf(ch, sizeof ch, "7.1");
	else if (ss->channels)
		snprintf(ch, sizeof ch, "%u channels", ss->channels);
	snprintf(out, size, "%s%s%s%s%s%s%s", codec, *codec && *rate ? " · " : "", rate, *bits ? " · " : "", bits,
	         *ch ? " · " : "", ch);
}

/* a level is the loudest channel's; a balance needs a left and a right */
static void
readlevel(const pa_cvolume *v, const pa_channel_map *m, double *volume, double *balance, int *stereo)
{
	*volume = (double)pa_cvolume_max(v) / PA_VOLUME_NORM;
	*stereo = pa_channel_map_can_balance(m);
	*balance = *stereo ? pa_cvolume_get_balance(v, m) : 0;
}

/* a device whose ports are all unplugged (a headset jack with nothing in
 * it) stays out of the list, unless it is the one in use */
static int
unplugged(uint32_t n, void **ports, int sink)
{
	uint32_t i;

	if (!n)
		return 0;
	for (i = 0; i < n; i++) {
		int a = sink ? ((pa_sink_port_info *)ports[i])->available : ((pa_source_port_info *)ports[i])->available;

		if (a != PA_PORT_AVAILABLE_NO)
			return 0;
	}
	return 1;
}

/* the ports of a pa_sink_info or pa_source_info, alike but for their types */
#define READPORTS(d, i) do { \
	uint32_t j_; \
	(d)->port = -1; \
	for (j_ = 0; j_ < (i)->n_ports && (d)->nports < MAXOPTS; j_++) { \
		Opt *o_ = &(d)->ports[(d)->nports]; \
		snprintf(o_->name, sizeof o_->name, "%s", (i)->ports[j_]->name); \
		snprintf(o_->label, sizeof o_->label, "%s", \
		         (i)->ports[j_]->description && *(i)->ports[j_]->description ? (i)->ports[j_]->description \
		                                                                        : (i)->ports[j_]->name); \
		o_->available = (i)->ports[j_]->available != PA_PORT_AVAILABLE_NO; \
		if ((i)->active_port && !strcmp((i)->ports[j_]->name, (i)->active_port->name)) \
			(d)->port = (d)->nports; \
		(d)->nports++; \
	} \
} while (0)

/* PipeWire's own plumbing (a Bluetooth headset's capture) isn't an app */
static int
internal(pa_proplist *p)
{
	const char *class = prop(p, "media.class");
	size_t n = class ? strlen(class) : 0;

	return n > 9 && !strcmp(class + n - 9, "/Internal");
}

/* sxn-audio-output-sink's: the hardware a DSP sink plays into, through the
 * stream it feeds it with (an effect_input's effect_output, or a stream
 * named after it, or EasyEffects' own); for an idle EasyEffects, the device
 * it's set to feed. Itself when nothing is found, or when it's hardware. */
static int
volumesink(int def)
{
	const char *virt = found[OUT][def].d.name;
	char output[256], *path, *conf = NULL, *line;
	uint32_t selected = PA_INVALID_INDEX, fallback = PA_INVALID_INDEX;
	int i, j;

	if (!strncmp(virt, "alsa_output.", 12) || !strncmp(virt, "bluez_output.", 13))
		return def;
	snprintf(output, sizeof output, "%s", virt);
	if (!strncmp(virt, "effect_input.", 13))
		snprintf(output, sizeof output, "effect_output.%s", virt + 13);
	for (i = 0; i < ninputs && selected == PA_INVALID_INDEX; i++) {
		if (!strcmp(inputs[i].node, output) ||
		    (!strcmp(output, virt) && !strncmp(inputs[i].node, virt, strlen(virt))))
			selected = inputs[i].sink;
		else if (fallback == PA_INVALID_INDEX && *inputs[i].node && !strncmp(inputs[i].node, virt, strlen(virt)))
			fallback = inputs[i].sink;
		if (!strcmp(virt, "easyeffects_sink") && !strcmp(inputs[i].app, "EasyEffects"))
			selected = inputs[i].sink;
	}
	if (selected == PA_INVALID_INDEX)
		selected = fallback;
	for (j = 0; selected != PA_INVALID_INDEX && j < nfound[OUT]; j++)
		if (found[OUT][j].d.index == selected)
			return j;
	/* EasyEffects 8 links its ports straight to the device, which this
	 * doesn't see; its settings name the device it feeds */
	if (!strcmp(virt, "easyeffects_sink")) {
		path = g_build_filename(g_get_user_config_dir(), "easyeffects", "db", "easyeffectsrc", NULL);
		if (g_file_get_contents(path, &conf, NULL, NULL) && (line = strstr(conf, "\noutputDevice="))) {
			line += 14;
			line[strcspn(line, "\n")] = '\0';
			for (j = 0; j < nfound[OUT]; j++)
				if (!strcmp(found[OUT][j].d.name, line)) {
					g_free(conf);
					g_free(path);
					return j;
				}
		}
		g_free(conf);
		g_free(path);
	}
	return def;
}

/* ----------------------------------------------------------------- levels */

static int
matches(const Meter *m, const Want *w)
{
	return m->role == w->role && m->app == w->app && !strcmp(m->source, w->source);
}

static void
startmeter(Meter *m, const Want *w)
{
	pa_sample_spec ss = { PA_SAMPLE_FLOAT32NE, 25, 1 };
	pa_buffer_attr attr = { (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, sizeof(float) };
	pa_stream_flags_t flags = PA_STREAM_DONT_MOVE | PA_STREAM_PEAK_DETECT | PA_STREAM_ADJUST_LATENCY;
	pa_stream *s;

	/* only the input's keeps its device awake */
	if (w->role != M_IN)
		flags |= PA_STREAM_DONT_INHIBIT_AUTO_SUSPEND;
	if (!(s = pa_stream_new(ctx, w->role == M_APP ? "sxn-audio app level" : "sxn-audio level", &ss, NULL)))
		return;
	if (w->role == M_APP)
		pa_stream_set_monitor_stream(s, w->app);
	m->role = w->role;
	m->app = w->app;
	snprintf(m->source, sizeof m->source, "%s", w->source);
	m->peak = 0;
	pa_stream_set_read_callback(s, peakread, m);
	if (pa_stream_connect_record(s, m->source, &attr, flags) < 0) {
		pa_stream_unref(s);
		return;
	}
	m->s = s;
}

static void
stopmeter(Meter *m)
{
	pa_stream_set_read_callback(m->s, NULL, NULL);
	pa_stream_disconnect(m->s);
	pa_stream_unref(m->s);
	m->s = NULL;
}

static void
publish(const Meter *m)
{
	int i;

	if (m->role != M_APP)
		au.peak[m->role == M_OUT ? OUT : IN] = m->peak;
	else
		for (i = 0; i < au.napps[OUT]; i++)
			if (au.apps[OUT][i].index == m->app)
				au.apps[OUT][i].peak = m->peak;
}

/* The levels follow what's in use: a meter stays while it measures the
 * same thing, one is made for something new, and one whose thing is gone
 * ends. */
static void
measure(void)
{
	Want want[2 + MAXSTREAMS];
	int nw = 0, i, j;

	if (levels && au.def[OUT] >= 0)
		want[nw++] = (Want){ M_OUT, PA_INVALID_INDEX, monitors[au.def[OUT]] };
	if (au.def[IN] >= 0)
		want[nw++] = (Want){ M_IN, PA_INVALID_INDEX, au.devs[IN][au.def[IN]].name };
	for (i = 0; levels && i < au.napps[OUT]; i++)
		if (au.apps[OUT][i].dev >= 0)
			want[nw++] = (Want){ M_APP, au.apps[OUT][i].index, monitors[au.apps[OUT][i].dev] };
	for (i = 0; i < (int)LENGTH(meters); i++) {
		if (!meters[i].s)
			continue;
		for (j = 0; j < nw && !matches(&meters[i], &want[j]); j++)
			;
		if (j == nw)
			stopmeter(&meters[i]);
	}
	for (j = 0; j < nw; j++) {
		Meter *have = NULL, *spare = NULL;

		if (!*want[j].source)
			continue;
		for (i = 0; i < (int)LENGTH(meters); i++)
			if (meters[i].s && matches(&meters[i], &want[j]))
				have = &meters[i];
			else if (!meters[i].s && !spare)
				spare = &meters[i];
		if (!have && spare)
			startmeter(spare, &want[j]);
	}
	au.peak[OUT] = au.peak[IN] = -1;
	for (i = 0; i < au.napps[OUT]; i++)
		au.apps[OUT][i].peak = -1;
	for (i = 0; i < (int)LENGTH(meters); i++)
		if (meters[i].s)
			publish(&meters[i]);
}

static void
peakread(pa_stream *s, size_t bytes, void *data)
{
	Meter *m = data;
	const void *buf;
	size_t n;
	float v = 0;

	while (pa_stream_readable_size(s) > 0) {
		if (pa_stream_peek(s, &buf, &n) < 0)
			return;
		if (buf && n >= sizeof(float))
			memcpy(&v, (const char *)buf + n - sizeof(float), sizeof(float));
		pa_stream_drop(s);
	}
	v = v < 0 ? -v : v;
	m->peak = v > 1 ? 1 : v;
	publish(m);
	peakchanged();
}

/* one of our own levels: its comings and goings aren't news */
static int
ours(uint32_t idx)
{
	int i;

	for (i = 0; i < (int)LENGTH(meters); i++)
		if (meters[i].s && pa_stream_get_state(meters[i].s) == PA_STREAM_READY &&
		    pa_stream_get_index(meters[i].s) == idx)
			return 1;
	return 0;
}

/* ---------------------------------------------------------------- reading */

static void
finish(void)
{
	int io, i, k, n, def = -1, vol;

	if (--pending > 0)
		return;
	for (i = 0; i < nfound[OUT]; i++)
		if (!strcmp(found[OUT][i].d.name, defsink))
			def = i;
	vol = def >= 0 ? volumesink(def) : -1;
	volindex = vol >= 0 ? found[OUT][vol].d.index : PA_INVALID_INDEX;
	if (vol >= 0)
		volcv = found[OUT][vol].cv;
	memcpy(au.cards, foundcards, sizeof foundcards);
	au.ncards = nfoundcards;
	for (io = OUT; io <= IN; io++) {
		const char *defname = io == OUT ? defsink : defsource;

		au.ndevs[io] = 0;
		au.def[io] = -1;
		for (i = 0; i < nfound[io]; i++) {
			Found *f = &found[io][i];
			int current = !strcmp(f->d.name, defname);

			if (f->hidden && !current)
				continue;
			n = au.ndevs[io]++;
			au.devs[io][n] = f->d;
			au.devs[io][n].card = -1;
			for (k = 0; k < au.ncards; k++)
				if (au.cards[k].index == f->card)
					au.devs[io][n].card = k;
			devcv[io][n] = f->cv;
			devmap[io][n] = f->map;
			if (io == OUT)
				snprintf(monitors[n], sizeof monitors[n], "%s", f->monitor);
			/* in a music mode, a Bluetooth input records nothing */
			k = au.devs[io][n].card;
			au.devs[io][n].standin = f->loopback && k >= 0 && au.cards[k].profile >= 0 &&
			                         !au.cards[k].profiles[au.cards[k].profile].sources;
			if (current)
				au.def[io] = n;
		}
		au.napps[io] = nfoundapps[io];
		for (i = 0; i < nfoundapps[io]; i++) {
			au.apps[io][i] = foundapps[io][i].s;
			au.apps[io][i].dev = -1;
			for (k = 0; k < au.ndevs[io]; k++)
				if (au.devs[io][k].index == foundapps[io][i].dev)
					au.apps[io][i].dev = k;
			appcv[io][i] = foundapps[io][i].cv;
			appmap[io][i] = foundapps[io][i].map;
		}
	}
	au.vol[OUT] = vol >= 0 ? found[OUT][vol].d.volume : 0;
	au.muted[OUT] = vol >= 0 && found[OUT][vol].d.muted;
	au.vol[IN] = au.def[IN] >= 0 ? au.devs[IN][au.def[IN]].volume : 0;
	au.muted[IN] = au.def[IN] >= 0 && au.devs[IN][au.def[IN]].muted;
	au.ready = 1;
	measure();
	audiochanged();
	if (again) {
		again = 0;
		query();
	}
}

static void
gotserver(pa_context *c, const pa_server_info *i, void *data)
{
	snprintf(defsink, sizeof defsink, "%s", i && i->default_sink_name ? i->default_sink_name : "");
	snprintf(defsource, sizeof defsource, "%s", i && i->default_source_name ? i->default_source_name : "");
	finish();
}

/* A card's profiles, best first, "off" left out: turning a card off from
 * here would take its device, and the way back, out of the panel. */
static void
gotcard(pa_context *c, const pa_card_info *i, int eol, void *data)
{
	uint32_t prio[MAXOPTS], j;
	Card *k;
	int n, m;

	if (eol) {
		finish();
		return;
	}
	if (nfoundcards >= MAXCARDS)
		return;
	k = &foundcards[nfoundcards++];
	memset(k, 0, sizeof *k);
	k->index = i->index;
	snprintf(k->name, sizeof k->name, "%s", i->name);
	for (j = 0; j < i->n_profiles && k->nprofiles < MAXOPTS; j++) {
		const pa_card_profile_info2 *p = i->profiles2[j];
		Opt o = { 0 };

		if (!strcmp(p->name, "off"))
			continue;
		snprintf(o.name, sizeof o.name, "%s", p->name);
		o.available = p->available;
		o.sinks = p->n_sinks;
		o.sources = p->n_sources;
		profiletext(p->name, p->description, &o);
		for (n = k->nprofiles; n > 0 && prio[n - 1] < p->priority; n--) {
			k->profiles[n] = k->profiles[n - 1];
			prio[n] = prio[n - 1];
		}
		k->profiles[n] = o;
		prio[n] = p->priority;
		k->nprofiles++;
	}
	k->profile = -1;
	for (m = 0; i->active_profile2 && m < k->nprofiles; m++)
		if (!strcmp(k->profiles[m].name, i->active_profile2->name))
			k->profile = m;
}

static void
gotsink(pa_context *c, const pa_sink_info *i, int eol, void *data)
{
	char blob[1024];
	Found *f;

	if (eol) {
		finish();
		return;
	}
	if (nfound[OUT] >= MAXDEVS)
		return;
	f = &found[OUT][nfound[OUT]++];
	memset(f, 0, sizeof *f);
	f->d.index = i->index;
	snprintf(f->d.name, sizeof f->d.name, "%s", i->name);
	devlabel(f->d.label, sizeof f->d.label, i->proplist, i->description, i->name);
	devblob(blob, sizeof blob, i->proplist, i->name, i->description);
	if (i->active_port)
		strncat(blob, i->active_port->name, sizeof blob - strlen(blob) - 1);
	f->d.kind = devkind(1, blob);
	f->cv = i->volume;
	f->map = i->channel_map;
	readlevel(&i->volume, &i->channel_map, &f->d.volume, &f->d.balance, &f->d.stereo);
	f->d.muted = i->mute;
	f->card = i->card;
	snprintf(f->monitor, sizeof f->monitor, "%s", i->monitor_source_name ? i->monitor_source_name : "");
	READPORTS(&f->d, i);
	devinfo(f->d.info, sizeof f->d.info, &i->sample_spec, i->proplist);
	f->hidden = unplugged(i->n_ports, (void **)i->ports, 1);
}

static void
gotsource(pa_context *c, const pa_source_info *i, int eol, void *data)
{
	char blob[1024];
	Found *f;

	if (eol) {
		finish();
		return;
	}
	/* a sink's monitor isn't an input */
	if (i->monitor_of_sink != PA_INVALID_INDEX || nfound[IN] >= MAXDEVS)
		return;
	f = &found[IN][nfound[IN]++];
	memset(f, 0, sizeof *f);
	f->d.index = i->index;
	snprintf(f->d.name, sizeof f->d.name, "%s", i->name);
	devlabel(f->d.label, sizeof f->d.label, i->proplist, i->description, i->name);
	devblob(blob, sizeof blob, i->proplist, i->name, i->description);
	f->d.kind = devkind(0, blob);
	f->cv = i->volume;
	f->map = i->channel_map;
	readlevel(&i->volume, &i->channel_map, &f->d.volume, &f->d.balance, &f->d.stereo);
	f->d.muted = i->mute;
	f->card = i->card;
	READPORTS(&f->d, i);
	devinfo(f->d.info, sizeof f->d.info, &i->sample_spec, i->proplist);
	f->hidden = unplugged(i->n_ports, (void **)i->ports, 0);
	f->loopback = prop(i->proplist, "bluez5.loopback") && !strcmp(prop(i->proplist, "bluez5.loopback"), "true");
}

static FoundApp *
newapp(int io, uint32_t index, const char *label, const pa_cvolume *v, const pa_channel_map *m, int mute,
       uint32_t dev)
{
	FoundApp *a = &foundapps[io][nfoundapps[io]++];

	memset(a, 0, sizeof *a);
	a->s.index = index;
	snprintf(a->s.label, sizeof a->s.label, "%s", label ? label : "Stream");
	if (!strcasecmp(a->s.label, "spotify"))
		snprintf(a->s.label, sizeof a->s.label, "Spotify");
	a->cv = *v;
	a->map = *m;
	readlevel(v, m, &a->s.volume, &a->s.balance, &a->s.stereo);
	a->s.muted = mute;
	a->s.peak = -1;
	a->dev = dev;
	return a;
}

static void
gotstream(pa_context *c, const pa_sink_input_info *i, int eol, void *data)
{
	const char *label;

	if (eol) {
		finish();
		return;
	}
	if (ninputs < (int)LENGTH(inputs)) {
		inputs[ninputs].sink = i->sink;
		snprintf(inputs[ninputs].node, sizeof inputs[0].node, "%s", prop(i->proplist, "node.name") ? prop(i->proplist, "node.name") : "");
		snprintf(inputs[ninputs].app, sizeof inputs[0].app, "%s",
		         prop(i->proplist, PA_PROP_APPLICATION_NAME) ? prop(i->proplist, PA_PROP_APPLICATION_NAME) : "");
		ninputs++;
	}
	if (nfoundapps[OUT] >= MAXSTREAMS || !i->has_volume || internal(i->proplist))
		return;
	/* a filter-chain's output (a speaker tuning) is processing, not an app;
	 * its stream is named effect_output.<name>, as sxn-audio-output-sink
	 * follows it */
	if (prop(i->proplist, "node.name") && !strncmp(prop(i->proplist, "node.name"), "effect_output.", 14))
		return;
	label = prop(i->proplist, PA_PROP_APPLICATION_NAME);
	if (!label)
		label = *i->name ? i->name : prop(i->proplist, PA_PROP_MEDIA_NAME);
	newapp(OUT, i->index, label, &i->volume, &i->channel_map, i->mute, i->sink);
}

/* An app recording: not our own levels, nor another mixer's (pavucontrol
 * measures with streams named "Peak detect") */
static void
gotrecording(pa_context *c, const pa_source_output_info *i, int eol, void *data)
{
	const char *label, *id;

	if (eol) {
		finish();
		return;
	}
	if (nfoundapps[IN] >= MAXSTREAMS || !i->has_volume || internal(i->proplist) ||
	    i->client == pa_context_get_index(c))
		return;
	id = prop(i->proplist, PA_PROP_APPLICATION_ID);
	if ((id && !strcmp(id, "org.PulseAudio.pavucontrol")) ||
	    (prop(i->proplist, PA_PROP_MEDIA_NAME) && !strcmp(prop(i->proplist, PA_PROP_MEDIA_NAME), "Peak detect")))
		return;
	label = prop(i->proplist, PA_PROP_APPLICATION_NAME);
	if (!label)
		label = *i->name ? i->name : prop(i->proplist, PA_PROP_MEDIA_NAME);
	newapp(IN, i->index, label, &i->volume, &i->channel_map, i->mute, i->source);
}

static void
query(void)
{
	pa_operation *o;

	if (pending) {
		again = 1;
		return;
	}
	nfound[OUT] = nfound[IN] = nfoundapps[OUT] = nfoundapps[IN] = nfoundcards = ninputs = 0;
	pending = 6;
	if ((o = pa_context_get_server_info(ctx, gotserver, NULL)))
		pa_operation_unref(o);
	if ((o = pa_context_get_card_info_list(ctx, gotcard, NULL)))
		pa_operation_unref(o);
	if ((o = pa_context_get_sink_info_list(ctx, gotsink, NULL)))
		pa_operation_unref(o);
	if ((o = pa_context_get_source_info_list(ctx, gotsource, NULL)))
		pa_operation_unref(o);
	if ((o = pa_context_get_sink_input_info_list(ctx, gotstream, NULL)))
		pa_operation_unref(o);
	if ((o = pa_context_get_source_output_info_list(ctx, gotrecording, NULL)))
		pa_operation_unref(o);
}

static gboolean
queryidle(gpointer data)
{
	idleid = 0;
	query();
	return G_SOURCE_REMOVE;
}

/* a burst of changes is read once, when the loop is idle */
static void
changed(pa_context *c, pa_subscription_event_type_t t, uint32_t idx, void *data)
{
	if ((t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) == PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT && ours(idx))
		return;
	if (!idleid)
		idleid = g_idle_add(queryidle, NULL);
}

static void
state(pa_context *c, void *data)
{
	pa_operation *o;

	switch (pa_context_get_state(c)) {
	case PA_CONTEXT_READY:
		pa_context_set_subscribe_callback(c, changed, NULL);
		if ((o = pa_context_subscribe(c, PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE |
		                                     PA_SUBSCRIPTION_MASK_SINK_INPUT | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT |
		                                     PA_SUBSCRIPTION_MASK_SERVER | PA_SUBSCRIPTION_MASK_CARD, NULL, NULL)))
			pa_operation_unref(o);
		query();
		break;
	case PA_CONTEXT_FAILED:
	case PA_CONTEXT_TERMINATED:
		au.ready = 0;
		audiochanged();
		break;
	default:
		break;
	}
}

static int
start(void)
{
	pa_proplist *p = pa_proplist_new();

	au.peak[OUT] = au.peak[IN] = -1;
	pa_proplist_sets(p, PA_PROP_APPLICATION_NAME, "sxn-audio");
	pa_proplist_sets(p, PA_PROP_APPLICATION_ID, "org.scionux.audio");
	ml = pa_glib_mainloop_new(NULL);
	ctx = pa_context_new_with_proplist(pa_glib_mainloop_get_api(ml), "sxn-audio", p);
	pa_proplist_free(p);
	pa_context_set_state_callback(ctx, state, NULL);
	return pa_context_connect(ctx, NULL, PA_CONTEXT_NOFLAGS, NULL) >= 0;
}

/* ---------------------------------------------------------------- setting */

static void
done(pa_operation *o)
{
	if (o)
		pa_operation_unref(o);
}

/* cur with its loudest channel at v, the others in proportion; cur is
 * changed too, so a quick second change starts from the first */
static pa_cvolume *
scaled(pa_cvolume *cur, double v, double max)
{
	v = v < 0 ? 0 : v > max ? max : v;
	if (!pa_cvolume_valid(cur))
		pa_cvolume_set(cur, 2, PA_VOLUME_MUTED);
	return pa_cvolume_scale(cur, (pa_volume_t)(v * PA_VOLUME_NORM + 0.5));
}

static int
devok(int io, int i)
{
	return io >= OUT && io <= IN && i >= 0 && i < au.ndevs[io];
}

static int
appok(int io, int i)
{
	return io >= OUT && io <= IN && i >= 0 && i < au.napps[io];
}

static void
setdevvol(int io, int i, double v)
{
	if (!devok(io, i))
		return;
	if (io == OUT)
		done(pa_context_set_sink_volume_by_index(ctx, au.devs[io][i].index, scaled(&devcv[io][i], v, 1), NULL, NULL));
	else
		done(pa_context_set_source_volume_by_index(ctx, au.devs[io][i].index, scaled(&devcv[io][i], v, 1), NULL,
		                                           NULL));
}

static void
setdevmute(int io, int i, int muted)
{
	if (!devok(io, i))
		return;
	if (io == OUT)
		done(pa_context_set_sink_mute_by_index(ctx, au.devs[io][i].index, muted, NULL, NULL));
	else
		done(pa_context_set_source_mute_by_index(ctx, au.devs[io][i].index, muted, NULL, NULL));
}

static void
setvol(int io, double v)
{
	if (io == IN)
		setdevvol(IN, au.def[IN], v);
	else if (volindex != PA_INVALID_INDEX)
		done(pa_context_set_sink_volume_by_index(ctx, volindex, scaled(&volcv, v, 1), NULL, NULL));
}

static void
setmute(int io, int muted)
{
	if (io == IN)
		setdevmute(IN, au.def[IN], muted);
	else if (volindex != PA_INVALID_INDEX)
		done(pa_context_set_sink_mute_by_index(ctx, volindex, muted, NULL, NULL));
}

static void
setdefault(int io, int i)
{
	if (!devok(io, i))
		return;
	if (io == OUT)
		done(pa_context_set_default_sink(ctx, au.devs[io][i].name, NULL, NULL));
	else
		done(pa_context_set_default_source(ctx, au.devs[io][i].name, NULL, NULL));
}

static void
setdevbalance(int io, int i, double b)
{
	if (!devok(io, i) || !pa_channel_map_can_balance(&devmap[io][i]) ||
	    !pa_cvolume_set_balance(&devcv[io][i], &devmap[io][i], b < -1 ? -1 : b > 1 ? 1 : b))
		return;
	if (io == OUT)
		done(pa_context_set_sink_volume_by_index(ctx, au.devs[io][i].index, &devcv[io][i], NULL, NULL));
	else
		done(pa_context_set_source_volume_by_index(ctx, au.devs[io][i].index, &devcv[io][i], NULL, NULL));
}

static void
setport(int io, int i, int port)
{
	if (!devok(io, i) || port < 0 || port >= au.devs[io][i].nports)
		return;
	if (io == OUT)
		done(pa_context_set_sink_port_by_index(ctx, au.devs[io][i].index, au.devs[io][i].ports[port].name, NULL,
		                                       NULL));
	else
		done(pa_context_set_source_port_by_index(ctx, au.devs[io][i].index, au.devs[io][i].ports[port].name, NULL,
		                                         NULL));
}

static void
setprofile(int card, int profile)
{
	if (card < 0 || card >= au.ncards || profile < 0 || profile >= au.cards[card].nprofiles)
		return;
	done(pa_context_set_card_profile_by_index(ctx, au.cards[card].index, au.cards[card].profiles[profile].name, NULL,
	                                          NULL));
}

static void
setappvol(int io, int i, double v)
{
	if (!appok(io, i))
		return;
	if (io == OUT)
		done(pa_context_set_sink_input_volume(ctx, au.apps[io][i].index, scaled(&appcv[io][i], v, 1.5), NULL, NULL));
	else
		done(pa_context_set_source_output_volume(ctx, au.apps[io][i].index, scaled(&appcv[io][i], v, 1.5), NULL,
		                                         NULL));
}

static void
setappmute(int io, int i, int muted)
{
	if (!appok(io, i))
		return;
	if (io == OUT)
		done(pa_context_set_sink_input_mute(ctx, au.apps[io][i].index, muted, NULL, NULL));
	else
		done(pa_context_set_source_output_mute(ctx, au.apps[io][i].index, muted, NULL, NULL));
}

static void
setappbalance(int io, int i, double b)
{
	if (!appok(io, i) || !pa_channel_map_can_balance(&appmap[io][i]) ||
	    !pa_cvolume_set_balance(&appcv[io][i], &appmap[io][i], b < -1 ? -1 : b > 1 ? 1 : b))
		return;
	if (io == OUT)
		done(pa_context_set_sink_input_volume(ctx, au.apps[io][i].index, &appcv[io][i], NULL, NULL));
	else
		done(pa_context_set_source_output_volume(ctx, au.apps[io][i].index, &appcv[io][i], NULL, NULL));
}

static void
moveapp(int io, int i, int dev)
{
	if (!appok(io, i) || !devok(io, dev))
		return;
	if (io == OUT)
		done(pa_context_move_sink_input_by_index(ctx, au.apps[io][i].index, au.devs[io][dev].index, NULL, NULL));
	else
		done(pa_context_move_source_output_by_index(ctx, au.apps[io][i].index, au.devs[io][dev].index, NULL, NULL));
}

const Backend pulse = { start, setvol, setmute, setdefault, setdevvol, setdevmute, setdevbalance, setport,
                        setprofile, setappvol, setappmute, setappbalance, moveapp };
