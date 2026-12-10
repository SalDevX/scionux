/* The audio panel on this machine: PipeWire through its PulseAudio server
 * (libpulse on GLib's loop). A subscription says when anything changes, and
 * the lists are read again, a burst at once; while the panel is open a
 * record stream with peak detection gives the input's level, 25 times a
 * second.
 *
 * The output's level and mute are the volume sink's: a DSP sink
 * (a speaker tuning, EasyEffects) chosen as the output is followed through
 * to the hardware it plays into (devos-audio-output-sink), so the slider
 * moves real loudness and the processing keeps a full-scale input. */
#include <glib.h>
#include <pulse/glib-mainloop.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "audio.h"

typedef struct {
	Dev d;
	int channels, hidden;
	double volume;
	int muted;
} Found;

static pa_glib_mainloop *ml;
static pa_context *ctx;
static pa_stream *peak;
static char peaksource[256];

/* one reading of everything, filled by four answers */
static Found sinks[MAXDEVS], sources[MAXDEVS];
static int nsinks, nsources, pending, again;
static Stream streams[MAXSTREAMS];
static int streamch[MAXSTREAMS], nstreams;
/* every app's and every DSP sink's playback: which sink it plays into, for
 * following a DSP sink to the hardware */
static struct { uint32_t sink; char node[256], app[64]; } inputs[64];
static int ninputs;
static uint32_t volindex = PA_INVALID_INDEX; /* the volume sink, as finish() found it */
static int volch;
static char defsink[256], defsource[256];
static int sourcech[MAXDEVS];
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

/* devos-audio-output-sink's: the hardware a DSP sink plays into, through the
 * stream it feeds it with (an effect_input's effect_output, or a stream
 * named after it, or EasyEffects' own); for an idle EasyEffects, the device
 * it's set to feed. Itself when nothing is found, or when it's hardware. */
static int
volumesink(int def)
{
	const char *virt = sinks[def].d.name;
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
	for (j = 0; selected != PA_INVALID_INDEX && j < nsinks; j++)
		if (sinks[j].d.index == selected)
			return j;
	/* EasyEffects 8 links its ports straight to the device, which this
	 * doesn't see; its settings name the device it feeds */
	if (!strcmp(virt, "easyeffects_sink")) {
		path = g_build_filename(g_get_user_config_dir(), "easyeffects", "db", "easyeffectsrc", NULL);
		if (g_file_get_contents(path, &conf, NULL, NULL) && (line = strstr(conf, "\noutputDevice="))) {
			line += 14;
			line[strcspn(line, "\n")] = '\0';
			for (j = 0; j < nsinks; j++)
				if (!strcmp(sinks[j].d.name, line)) {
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

static void
finish(void)
{
	int i, n, def = -1, vol;

	if (--pending > 0)
		return;
	for (i = 0; i < nsinks; i++)
		if (!strcmp(sinks[i].d.name, defsink))
			def = i;
	vol = def >= 0 ? volumesink(def) : -1;
	volindex = vol >= 0 ? sinks[vol].d.index : PA_INVALID_INDEX;
	volch = vol >= 0 ? sinks[vol].channels : 0;
	au.nsinks = au.nsources = 0;
	au.sink = au.source = -1;
	au.outvol = au.invol = 0;
	au.outmuted = au.inmuted = 0;
	for (i = 0; i < nsinks; i++) {
		int current = !strcmp(sinks[i].d.name, defsink);

		if (sinks[i].hidden && !current)
			continue;
		n = au.nsinks++;
		au.sinks[n] = sinks[i].d;
		if (current)
			au.sink = n;
	}
	if (vol >= 0) {
		au.outvol = sinks[vol].volume;
		au.outmuted = sinks[vol].muted;
	}
	for (i = 0; i < nsources; i++) {
		int current = !strcmp(sources[i].d.name, defsource);

		if (sources[i].hidden && !current)
			continue;
		n = au.nsources++;
		au.sources[n] = sources[i].d;
		sourcech[n] = sources[i].channels;
		if (current) {
			au.source = n;
			au.invol = sources[i].volume;
			au.inmuted = sources[i].muted;
		}
	}
	memcpy(au.streams, streams, sizeof streams);
	au.nstreams = nstreams;
	au.ready = 1;

	/* the level follows the input in use */
	if (strcmp(peaksource, au.source >= 0 ? au.sources[au.source].name : "")) {
		if (peak) {
			pa_stream_disconnect(peak);
			pa_stream_unref(peak);
			peak = NULL;
		}
		au.peak = -1;
		snprintf(peaksource, sizeof peaksource, "%s", au.source >= 0 ? au.sources[au.source].name : "");
		if (*peaksource) {
			pa_sample_spec ss = { PA_SAMPLE_FLOAT32NE, 25, 1 };
			pa_buffer_attr attr = { (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, sizeof(float) };

			peak = pa_stream_new(ctx, "devos-audio level", &ss, NULL);
			pa_stream_set_read_callback(peak, peakread, NULL);
			if (pa_stream_connect_record(peak, peaksource, &attr,
			                             PA_STREAM_DONT_MOVE | PA_STREAM_PEAK_DETECT | PA_STREAM_ADJUST_LATENCY) < 0) {
				pa_stream_unref(peak);
				peak = NULL;
			} else {
				au.peak = 0;
			}
		}
	}
	audiochanged();
	if (again) {
		again = 0;
		query();
	}
}

static void
peakread(pa_stream *s, size_t bytes, void *data)
{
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
	au.peak = v > 1 ? 1 : v;
	peakchanged();
}

static void
gotserver(pa_context *c, const pa_server_info *i, void *data)
{
	snprintf(defsink, sizeof defsink, "%s", i && i->default_sink_name ? i->default_sink_name : "");
	snprintf(defsource, sizeof defsource, "%s", i && i->default_source_name ? i->default_source_name : "");
	finish();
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
	if (nsinks >= MAXDEVS)
		return;
	f = &sinks[nsinks++];
	memset(f, 0, sizeof *f);
	f->d.index = i->index;
	snprintf(f->d.name, sizeof f->d.name, "%s", i->name);
	devlabel(f->d.label, sizeof f->d.label, i->proplist, i->description, i->name);
	devblob(blob, sizeof blob, i->proplist, i->name, i->description);
	if (i->active_port)
		strncat(blob, i->active_port->name, sizeof blob - strlen(blob) - 1);
	f->d.kind = devkind(1, blob);
	f->channels = i->volume.channels;
	f->volume = (double)pa_cvolume_avg(&i->volume) / PA_VOLUME_NORM;
	f->muted = i->mute;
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
	if (i->monitor_of_sink != PA_INVALID_INDEX || nsources >= MAXDEVS)
		return;
	f = &sources[nsources++];
	memset(f, 0, sizeof *f);
	f->d.index = i->index;
	snprintf(f->d.name, sizeof f->d.name, "%s", i->name);
	devlabel(f->d.label, sizeof f->d.label, i->proplist, i->description, i->name);
	devblob(blob, sizeof blob, i->proplist, i->name, i->description);
	f->d.kind = devkind(0, blob);
	f->channels = i->volume.channels;
	f->volume = (double)pa_cvolume_avg(&i->volume) / PA_VOLUME_NORM;
	f->muted = i->mute;
	f->hidden = unplugged(i->n_ports, (void **)i->ports, 0);
}

static void
gotstream(pa_context *c, const pa_sink_input_info *i, int eol, void *data)
{
	const char *label;
	Stream *s;

	if (eol) {
		finish();
		return;
	}
	if (ninputs < (int)(sizeof inputs / sizeof *inputs)) {
		inputs[ninputs].sink = i->sink;
		snprintf(inputs[ninputs].node, sizeof inputs[0].node, "%s", prop(i->proplist, "node.name") ? prop(i->proplist, "node.name") : "");
		snprintf(inputs[ninputs].app, sizeof inputs[0].app, "%s",
		         prop(i->proplist, PA_PROP_APPLICATION_NAME) ? prop(i->proplist, PA_PROP_APPLICATION_NAME) : "");
		ninputs++;
	}
	if (nstreams >= MAXSTREAMS || !i->has_volume)
		return;
	/* a filter-chain's output (a speaker tuning) is processing, not an app;
	 * its stream is named effect_output.<name>, as devos-audio-output-sink
	 * follows it */
	if (prop(i->proplist, "node.name") && !strncmp(prop(i->proplist, "node.name"), "effect_output.", 14))
		return;
	label = prop(i->proplist, PA_PROP_APPLICATION_NAME);
	if (!label)
		label = *i->name ? i->name : prop(i->proplist, PA_PROP_MEDIA_NAME);
	s = &streams[nstreams];
	streamch[nstreams++] = i->volume.channels;
	s->index = i->index;
	snprintf(s->label, sizeof s->label, "%s", label ? label : "Stream");
	if (!strcasecmp(s->label, "spotify"))
		snprintf(s->label, sizeof s->label, "Spotify");
	s->volume = (double)pa_cvolume_avg(&i->volume) / PA_VOLUME_NORM;
	s->muted = i->mute;
}

static void
query(void)
{
	pa_operation *o;

	if (pending) {
		again = 1;
		return;
	}
	nsinks = nsources = nstreams = ninputs = 0;
	pending = 4;
	if ((o = pa_context_get_server_info(ctx, gotserver, NULL)))
		pa_operation_unref(o);
	if ((o = pa_context_get_sink_info_list(ctx, gotsink, NULL)))
		pa_operation_unref(o);
	if ((o = pa_context_get_source_info_list(ctx, gotsource, NULL)))
		pa_operation_unref(o);
	if ((o = pa_context_get_sink_input_info_list(ctx, gotstream, NULL)))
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
		                                     PA_SUBSCRIPTION_MASK_SINK_INPUT | PA_SUBSCRIPTION_MASK_SERVER |
		                                     PA_SUBSCRIPTION_MASK_CARD, NULL, NULL)))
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

	au.peak = -1;
	pa_proplist_sets(p, PA_PROP_APPLICATION_NAME, "devos-audio");
	pa_proplist_sets(p, PA_PROP_APPLICATION_ID, "org.devos.audio");
	ml = pa_glib_mainloop_new(NULL);
	ctx = pa_context_new_with_proplist(pa_glib_mainloop_get_api(ml), "devos-audio", p);
	pa_proplist_free(p);
	pa_context_set_state_callback(ctx, state, NULL);
	return pa_context_connect(ctx, NULL, PA_CONTEXT_NOFLAGS, NULL) >= 0;
}

static pa_cvolume *
level(pa_cvolume *cv, int channels, double v, double max)
{
	v = v < 0 ? 0 : v > max ? max : v;
	return pa_cvolume_set(cv, channels > 0 ? channels : 2, (pa_volume_t)(v * PA_VOLUME_NORM + 0.5));
}

static void
done(pa_operation *o)
{
	if (o)
		pa_operation_unref(o);
}

static void
setoutvol(double v)
{
	pa_cvolume cv;

	if (volindex != PA_INVALID_INDEX)
		done(pa_context_set_sink_volume_by_index(ctx, volindex, level(&cv, volch, v, 1), NULL, NULL));
}

static void
setinvol(double v)
{
	pa_cvolume cv;

	if (au.source >= 0)
		done(pa_context_set_source_volume_by_index(ctx, au.sources[au.source].index,
		                                           level(&cv, sourcech[au.source], v, 1), NULL, NULL));
}

static void
setoutmute(int muted)
{
	if (volindex != PA_INVALID_INDEX)
		done(pa_context_set_sink_mute_by_index(ctx, volindex, muted, NULL, NULL));
}

static void
setinmute(int muted)
{
	if (au.source >= 0)
		done(pa_context_set_source_mute_by_index(ctx, au.sources[au.source].index, muted, NULL, NULL));
}

static void
setsink(int i)
{
	if (i >= 0 && i < au.nsinks)
		done(pa_context_set_default_sink(ctx, au.sinks[i].name, NULL, NULL));
}

static void
setsource(int i)
{
	if (i >= 0 && i < au.nsources)
		done(pa_context_set_default_source(ctx, au.sources[i].name, NULL, NULL));
}

static void
setstreamvol(int i, double v)
{
	pa_cvolume cv;

	if (i >= 0 && i < au.nstreams)
		done(pa_context_set_sink_input_volume(ctx, au.streams[i].index, level(&cv, streamch[i], v, 1.5), NULL,
		                                      NULL));
}

static void
setstreammute(int i, int muted)
{
	if (i >= 0 && i < au.nstreams)
		done(pa_context_set_sink_input_mute(ctx, au.streams[i].index, muted, NULL, NULL));
}

const Backend pulse = { start, setoutvol, setinvol, setoutmute, setinmute, setsink, setsource, setstreamvol,
                        setstreammute };
