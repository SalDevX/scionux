/* What both backends share: the labels and glyph kinds. */
#define _GNU_SOURCE
#include <ctype.h>
#include <string.h>
#include <strings.h>

#include "audio.h"

static int
has(const char *blob, const char *word)
{
	size_t n = strlen(word);

	for (; *blob; blob++)
		if (!strncasecmp(blob, word, n))
			return 1;
	return 0;
}

static void
cutprefix(char *s, const char *prefix)
{
	size_t n = strlen(prefix);

	if (!strncasecmp(s, prefix, n))
		memmove(s, s + n, strlen(s + n) + 1);
}

static void
cutsuffix(char *s, const char *suffix)
{
	size_t n = strlen(suffix), l = strlen(s);

	if (l > n && !strcasecmp(s + l - n, suffix))
		s[l - n] = '\0';
}

/* "Built-in Audio Analog Stereo Output" → "Analog Stereo" */
void
friendlylabel(char *label)
{
	char *p;
	size_t l;

	while (isspace((unsigned char)*label))
		memmove(label, label + 1, strlen(label));
	l = strlen(label);
	while (l && isspace((unsigned char)label[l - 1]))
		label[--l] = '\0';
	cutprefix(label, "sof-soundwire ");
	cutprefix(label, "built-in audio ");
	cutprefix(label, "builtin audio ");
	cutsuffix(label, " Output");
	cutsuffix(label, " Input");
	while ((p = strstr(label, "Microphones")))
		memmove(p + 10, p + 11, strlen(p + 11) + 1);
}

int
devkind(int sink, const char *blob)
{
	if (sink) {
		if (has(blob, "headphone") || has(blob, "headset") || has(blob, "earbud") || has(blob, "earphone") ||
		    has(blob, "airpod"))
			return DEV_HEADPHONES;
		if (has(blob, "bluetooth"))
			return DEV_BLUETOOTH;
		if (has(blob, "hdmi") || has(blob, "display"))
			return DEV_DISPLAY;
		return DEV_SPEAKER;
	}
	if (has(blob, "headset"))
		return DEV_HEADPHONES;
	if (has(blob, "bluetooth"))
		return DEV_BLUETOOTH;
	if (has(blob, "webcam") || has(blob, "camera"))
		return DEV_CAMERA;
	return DEV_MIC;
}

/* ------------------------------------------------------- profiles, codecs */

#include <stdio.h>

/* s with its first from made to, which is no longer */
static void
cut(char *s, const char *from, const char *to)
{
	char *p = strstr(s, from);
	size_t n = strlen(from), m = strlen(to);

	if (!p || m > n)
		return;
	memcpy(p, to, m);
	memmove(p + m, p + n, strlen(p + n) + 1);
}

void
codecname(const char *raw, char *out, size_t size)
{
	static const struct { const char *raw, *name; } known[] = {
		{ "msbc", "mSBC" }, { "aptx", "aptX" }, { "aptx_hd", "aptX HD" }, { "aptx_ll", "aptX LL" },
		{ "aptx_ll_duplex", "aptX LL" }, { "faststream", "FastStream" }, { "faststream_duplex", "FastStream" },
		{ "opus_05", "Opus" }, { "opus_05_duplex", "Opus" }, { "opus_05_pro", "Opus" }, { "opus_g", "Opus" },
		{ "lc3plus_h3", "LC3plus" },
	};
	size_t i;
	char *p;

	for (i = 0; i < sizeof known / sizeof *known; i++)
		if (!strcasecmp(raw, known[i].raw)) {
			snprintf(out, size, "%s", known[i].name);
			return;
		}
	snprintf(out, size, "%s", raw);
	for (p = out; *p; p++)
		*p = *p == '_' ? '-' : toupper((unsigned char)*p);
}

/* What a Bluetooth codec sounds like, in a few words */
static const char *
codechint(const char *codec, int calls)
{
	static const struct { const char *codec, *hint; } known[] = {
		{ "SBC", "Standard quality" },
		{ "SBC-XQ", "Better quality; may stutter on a weak signal" },
		{ "AAC", "High quality" },
		{ "aptX", "High quality" },
		{ "aptX HD", "Higher quality; needs a good signal" },
		{ "aptX LL", "Low delay, for games and video" },
		{ "LDAC", "Best quality; needs a strong signal" },
		{ "FastStream", "Low delay, for older devices" },
		{ "Opus", "High quality" },
		{ "LC3plus", "High quality, low delay" },
		{ "LC3", "LE Audio, high quality" },
		{ "mSBC", "Clearer voice" },
		{ "CVSD", "Basic voice, for older devices" },
	};
	size_t i;

	for (i = 0; i < sizeof known / sizeof *known; i++)
		if (!strcmp(codec, known[i].codec))
			return known[i].hint;
	return calls ? "Voice quality" : "";
}

void
profiletext(const char *name, const char *description, Opt *o)
{
	const char *c = description ? strstr(description, "codec ") : NULL;
	char raw[32] = "", codec[32] = "";
	int music = !strncmp(name, "a2dp-sink", 9) || !strncmp(name, "bap-sink", 8);
	int calls = !strncmp(name, "headset-head-unit", 17) || !strncmp(name, "handsfree-head-unit", 19) ||
	            !strncmp(name, "bap-duplex", 10);

	if (c) {
		c += 6;
		snprintf(raw, sizeof raw, "%.*s", (int)strcspn(c, ")"), c);
		codecname(raw, codec, sizeof codec);
	} else if (!strncmp(name, "bap-", 4)) {
		snprintf(codec, sizeof codec, "LC3");
	}
	if (music || calls) {
		snprintf(o->label, sizeof o->label, *codec ? "%s · %s" : "%s%s", music ? "Music" : "Calls", codec);
		snprintf(o->hint, sizeof o->hint, "%s", codechint(codec, calls));
		return;
	}
	if (!strcmp(name, "pro-audio")) {
		snprintf(o->label, sizeof o->label, "Pro Audio");
		snprintf(o->hint, sizeof o->hint, "Every channel, unprocessed");
		return;
	}
	snprintf(o->label, sizeof o->label, "%s", description && *description ? description : name);
	/* "Analog Surround 2.1 Output + Analog Stereo Input" is "Analog
	 * Surround 2.1 + Analog Input", short enough for the panel */
	cut(o->label, " Output + ", " + ");
	cut(o->label, "+ Analog Stereo Input", "+ Analog Input");
	snprintf(o->hint, sizeof o->hint, "%s",
	         o->sinks && o->sources ? "Plays and records" : o->sinks ? "Plays only, no input" : "Records only, no output");
}

/* ------------------------------------------------------- names from players */

#include <stdio.h>
#include "scionux.h"

/* friendlyStreamLabel: trimmed, Spotify's own lower case put right */
static void
friendlystream(const char *in, char *out, size_t size)
{
	size_t l;

	while (isspace((unsigned char)*in))
		in++;
	snprintf(out, size, "%s", in);
	l = strlen(out);
	while (l && isspace((unsigned char)out[l - 1]))
		out[--l] = '\0';
	if (!strcasecmp(out, "spotify"))
		snprintf(out, size, "Spotify");
}

static int
generic(const char *label)
{
	char key[128];

	friendlystream(label, key, sizeof key);
	return !strcasecmp(key, "audio-src");
}

/* mprisPlayerLabel */
static void
playerlabel(const DvPlayer *p, char *out, size_t size)
{
	friendlystream(*p->identity ? p->identity : p->desktop, out, size);
}

/* streamRepresentsMprisPlayer: one name inside the other, case aside */
static int
represents(const char *stream, const char *player)
{
	char s[128], q[128];

	friendlystream(stream, s, sizeof s);
	friendlystream(player, q, sizeof q);
	if (!*s || !*q)
		return 0;
	return !strcasecmp(s, q) || strcasestr(s, q) || strcasestr(q, s);
}

typedef int (*Pred)(const char *playerlabel, const void *data);

/* mprisLabelsFor: of the players playing or able to play that match, the one
 * playing, else the one there is; proxies (playerctld) only when no player
 * of its own is there; "" when it can't tell */
static void
labelsfor(const DvMedia *m, Pred pred, const void *data, char *out, size_t size)
{
	char label[128];
	int i, playing = -1, nplaying = 0, cand = -1, ncand = 0, pproxy = -1, npproxy = 0, proxy = -1, nproxy = 0, pick;

	*out = '\0';
	for (i = 0; m && i < m->n; i++) {
		const DvPlayer *p = &m->p[i];

		if (!(p->flags & (DV_MPLAYING | DV_MPLAY)))
			continue;
		playerlabel(p, label, sizeof label);
		if (!*label || !pred(label, data))
			continue;
		if (p->flags & DV_MPROXY) {
			if (p->flags & DV_MPLAYING)
				pproxy = i, npproxy++;
			proxy = i, nproxy++;
		} else {
			if (p->flags & DV_MPLAYING)
				playing = i, nplaying++;
			cand = i, ncand++;
		}
	}
	if (nplaying == 1)
		pick = playing;
	else if (!nplaying && npproxy == 1)
		pick = pproxy;
	else if (ncand == 1)
		pick = cand;
	else if (!ncand && nproxy == 1)
		pick = proxy;
	else
		return;
	playerlabel(&m->p[pick], out, size);
}

static int
matches(const char *playerlabel, const void *stream)
{
	return represents(stream, playerlabel);
}

/* no other stream, one with a name of its own, is already this player's */
static int
unclaimed(const char *playerlabel, const void *data)
{
	int i;

	for (i = 0; i < au.napps[OUT]; i++)
		if (!generic(au.apps[OUT][i].label) && represents(au.apps[OUT][i].label, playerlabel))
			return 0;
	return 1;
}

void
streamlabel(int i, const void *players, char *out, size_t size)
{
	const DvMedia *m = players;
	const char *raw = au.apps[OUT][i].label;
	char name[128] = "";

	if (!generic(raw))
		labelsfor(m, matches, raw, name, sizeof name);   /* matchingMprisStreamLabel */
	else
		labelsfor(m, unclaimed, NULL, name, sizeof name); /* unmatchedMprisStreamLabel */
	friendlystream(*name ? name : raw, out, size);
	if (!*out)
		snprintf(out, size, "Stream");
}

int
streamactive(int i, const void *players)
{
	const DvMedia *m = players;
	char player[128], label[128];

	if (!m || m->active < 0)
		return 0;
	playerlabel(&m->p[m->active], player, sizeof player);
	if (!*player)
		return 0;
	if (!generic(au.apps[OUT][i].label))
		return represents(au.apps[OUT][i].label, player);
	streamlabel(i, players, label, sizeof label);
	return represents(label, player);
}
