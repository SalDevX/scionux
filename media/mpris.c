/* devos-media daemon: Omarchy's media service (shell/plugins/services/media,
 * Service.qml and MediaModel.js) for the dwm session.
 *
 * It follows the MPRIS players on the session bus (their names coming and
 * going, and each one's PropertiesChanged), keeps the order they started
 * playing in, picks the active player by Omarchy's rules, and writes the
 * root's _DEVOS_MEDIA when what it says changes (the format is lib/media.c's).
 * Requests come as lines in the root's _DEVOS_MEDIA_REQUEST: play, pause,
 * playPause, next, previous, select, sourceNext, sourcePrevious,
 * sourceSwitch and sourceSwitchPrevious, each acted on as Omarchy's runAction
 * and switchSource do, with Omarchy's OSD after (devos-osd), a skip's OSD
 * waiting until the track it lands on is known.
 *
 * Left out: Omarchy prefers a player with a PipeWire stream of its own when
 * several say they're playing; this doesn't watch PipeWire, so every player
 * counts as having none. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "devos.h"
#include "media.h"

#define PREFIX     "org.mpris.MediaPlayer2."
#define MPRIS_PATH "/org/mpris/MediaPlayer2"
#define ROOT_IFACE "org.mpris.MediaPlayer2"
#define PLAY_IFACE "org.mpris.MediaPlayer2.Player"

typedef struct {
	DvPlayer d;            /* key: the bus name */
	char owner[64];        /* its unique name, which signals come from */
	guint sub;
	int playing, canctl, canplay, canpause, cannext, canprev;
	int raw[4];            /* CanPlay, CanPause, CanGoNext, CanGoPrevious as the player says */
	int order;             /* when it started playing, as a serial; 0 if it isn't */
	int alive, pending;    /* pending: GetAll answers still to come */
} Player;

static GDBusConnection *bus;
static Display *dpy;
static Window root, owner;
static Atom statea, requesta, utf8;
static int runmode;     /* Wayland: the runtime folder's media and media-request */
static Player *players[DV_MAXPLAYERS];
static int nplayers, serial;
static char preferred[128];
static char *published;
static guint changedid;

/* a skip waiting for the track it lands on (Service.qml's pendingTrackOsd) */
static struct {
	int on, shown, wasplaying;
	char key[128], message[640], label[32], icon[32];
} skip;
static guint settleid, timeoutid;

static void changed(void);

/* ------------------------------------------------------------------ model */

static int
isproxy(const Player *p)
{
	return strcasestr(p->d.key, "playerctld") || !strcasecmp(p->d.desktop, "playerctld");
}

static int
hasmetadata(const Player *p)
{
	return *p->d.title || *p->d.artist || *p->d.identity || *p->d.desktop;
}

static int
hastrackmetadata(const Player *p)
{
	return *p->d.title || *p->d.artist || *p->d.album || *p->d.art;
}

static int
hasshowntrack(const Player *p)
{
	return p && (*p->d.title || *p->d.artist);
}

static int
cantoggle(const Player *p)
{
	return p->canplay || p->canpause;
}

static int
cancontrol(const Player *p)
{
	return cantoggle(p) || p->canplay || p->canpause || p->cannext || p->canprev;
}

static int
canhandle(const Player *p, const char *action)
{
	if (!p)
		return 0;
	if (!strcmp(action, "next"))
		return p->cannext;
	if (!strcmp(action, "previous"))
		return p->canprev;
	if (!strcmp(action, "play"))
		return p->canplay || cantoggle(p);
	if (!strcmp(action, "pause"))
		return p->canpause || cantoggle(p);
	if (!strcmp(action, "playPause"))
		return cantoggle(p) || p->canplay || p->canpause;
	return 0;
}

static int
cancycle(const Player *p)
{
	return hasmetadata(p) && (p->playing || p->canplay);
}

static const char *
labelfor(const Player *p)
{
	return !p ? "" : *p->d.title ? p->d.title : *p->d.identity ? p->d.identity : p->d.desktop;
}

static void
osdmessage(const Player *p, char *out, size_t size, const char *fallback)
{
	dv_medialine(p ? &p->d : NULL, out, size, fallback);
}

static Player *
playerfor(const char *key)
{
	int i;

	if (!key || !*key)
		return NULL;
	for (i = 0; i < nplayers; i++)
		if (!strcmp(players[i]->d.key, key))
			return players[i];
	return NULL;
}

static int
orderof(const Player *p, int fallback)
{
	return p->order ? p->order : fallback;
}

/* syncPlayingOrder: a player gets the next serial as it starts playing */
static void
syncorder(void)
{
	int i;

	for (i = 0; i < nplayers; i++) {
		if (!players[i]->playing)
			players[i]->order = 0;
		else if (!players[i]->order)
			players[i]->order = ++serial;
	}
	if (*preferred && !playerfor(preferred))
		*preferred = '\0';
}

/* orderedSourcePlayers' sort: playing first, proxies after, the playing by
 * when they started, then by label */
static int
cmpsource(const void *a, const void *b)
{
	const Player *p = *(Player *const *)a, *q = *(Player *const *)b;
	int d;

	if (hasmetadata(p) != hasmetadata(q))
		return hasmetadata(p) ? -1 : 1;
	if (p->playing != q->playing)
		return p->playing ? -1 : 1;
	if (isproxy(p) != isproxy(q))
		return isproxy(p) ? 1 : -1;
	if (p->playing && q->playing && (d = orderof(p, 1000) - orderof(q, 1000)))
		return d;
	return g_utf8_collate(labelfor(p), labelfor(q));
}

/* orderedCycleSourcePlayers' sort: proxies last, then by label */
static int
cmpcycle(const void *a, const void *b)
{
	const Player *p = *(Player *const *)a, *q = *(Player *const *)b;

	if (isproxy(p) != isproxy(q))
		return isproxy(p) ? 1 : -1;
	return g_utf8_collate(labelfor(p), labelfor(q));
}

static Player *
oldestplaying(void)
{
	Player *oldest = NULL, *proxy = NULL;
	int i, o, oo = 0, po = 0;

	for (i = 0; i < nplayers; i++) {
		Player *p = players[i];

		if (!p->playing)
			continue;
		o = orderof(p, i + 1000);
		if (!isproxy(p) && (!oldest || o < oo))
			oldest = p, oo = o;
		else if (isproxy(p) && (!proxy || o < po))
			proxy = p, po = o;
	}
	return oldest ? oldest : proxy;
}

/* MediaModel.js's idlePlayer, with no player holding a PipeWire stream */
static Player *
idleplayer(Player *pref)
{
	enum { TRACK, CONTROL, IDENT, NBUCKETS };
	Player *slot[NBUCKETS][2] = { { NULL } }, *cand[1 + 2 * NBUCKETS], *fallback = NULL;
	int i, b, n = 0;

	for (i = 0; i < nplayers; i++) {
		Player *p = players[i], **s;

		b = hastrackmetadata(p) ? TRACK : cancontrol(p) ? CONTROL : hasmetadata(p) ? IDENT : -1;
		if (b < 0)
			continue;
		s = &slot[b][isproxy(p)];
		if (!*s || (!hasshowntrack(*s) && hasshowntrack(p)))
			*s = p;
	}
	cand[n++] = pref;
	for (b = 0; b < NBUCKETS; b++)
		cand[n++] = slot[b][0], cand[n++] = slot[b][1];
	for (i = 0; i < n; i++) {
		if (!cand[i])
			continue;
		if (cand[i] == pref || hasshowntrack(cand[i]))
			return cand[i];
		if (!fallback)
			fallback = cand[i];
	}
	return fallback;
}

static Player *
activeplayer(void)
{
	Player *pref = playerfor(preferred), *p;

	if (pref && !hasmetadata(pref))
		pref = NULL;
	if (pref && pref->playing)
		return pref;
	if ((p = oldestplaying()))
		return p;
	return idleplayer(pref);
}

/* ------------------------------------------------------------- publishing */

static void
clean(GString *s, const char *v)
{
	for (; *v; v++)
		g_string_append_c(s, *v == '\t' || *v == '\n' || *v == '\r' ? ' ' : *v);
}

static void
publish(void)
{
	Player *sorted[DV_MAXPLAYERS], *active = activeplayer();
	GString *s = g_string_new(active ? active->d.key : "");
	int i;

	memcpy(sorted, players, nplayers * sizeof *sorted);
	qsort(sorted, nplayers, sizeof *sorted, cmpsource);
	g_string_append_c(s, '\n');
	for (i = 0; i < nplayers; i++) {
		Player *p = sorted[i];
		unsigned f = (p->playing ? DV_MPLAYING : 0) | (isproxy(p) ? DV_MPROXY : 0) | (p->cannext ? DV_MNEXT : 0) |
		             (p->canprev ? DV_MPREV : 0) | (p->canplay ? DV_MPLAY : 0) | (p->canpause ? DV_MPAUSE : 0) |
		             (cantoggle(p) ? DV_MTOGGLE : 0) | (hasmetadata(p) ? DV_MMETA : 0);

		clean(s, p->d.key);
		g_string_append_printf(s, "\t%x\t", f);
		clean(s, p->d.identity);
		g_string_append_c(s, '\t');
		clean(s, p->d.desktop);
		g_string_append_c(s, '\t');
		clean(s, p->d.title);
		g_string_append_c(s, '\t');
		clean(s, p->d.artist);
		g_string_append_c(s, '\t');
		clean(s, p->d.album);
		g_string_append_c(s, '\t');
		clean(s, p->d.art);
		g_string_append_c(s, '\n');
	}
	if (!published || strcmp(published, s->str)) {
		g_free(published);
		published = g_strdup(s->str);
		if (runmode) {
			dv_runwrite("media", s->str, s->len);
		} else {
			XChangeProperty(dpy, root, statea, utf8, 8, PropModeReplace, (unsigned char *)s->str, s->len);
			XFlush(dpy);
		}
	}
	g_string_free(s, TRUE);
}

/* ---------------------------------------------------------------- the OSD */

static void
osd(const char *label, const char *icon, Player *p)
{
	char msg[640];
	char *argv[] = { "devos-osd", "-i", (char *)icon, "-m", msg, NULL };

	osdmessage(p ? p : activeplayer(), msg, sizeof msg, label);
	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
	              NULL, NULL, NULL, NULL);
}

static gboolean skipexpired(gpointer data);

/* MediaModel.js's skipLanded: a title, playing again if it was, and not the
 * one it skipped from (a browser blanks the title mid-skip) */
static int
landed(Player *p)
{
	char now[640];

	if (!p || !*p->d.title)
		return 0;
	if (skip.wasplaying && !p->playing)
		return 0;
	osdmessage(p, now, sizeof now, "");
	return strcmp(now, skip.message) != 0;
}

static void
checkskip(int expired)
{
	Player *p = playerfor(skip.key);

	if (!skip.on)
		return;
	if (landed(p) || (expired && !skip.shown)) {
		osd(skip.label, skip.icon, p);
		osdmessage(p, skip.message, sizeof skip.message, "");
		skip.shown = 1;
		if (timeoutid)
			g_source_remove(timeoutid);
		timeoutid = g_timeout_add(1200, skipexpired, NULL);
	} else if (expired) {
		skip.on = 0;
	}
}

static gboolean
skipsettled(gpointer data)
{
	settleid = 0;
	checkskip(!timeoutid);
	return G_SOURCE_REMOVE;
}

static gboolean
skipexpired(gpointer data)
{
	timeoutid = 0;
	if (!settleid)
		checkskip(1);
	return G_SOURCE_REMOVE;
}

/* a skip's player changed its title, artist or state: read it once it settles */
static void
skipmoved(Player *p)
{
	if (!skip.on || !timeoutid || strcmp(p->d.key, skip.key))
		return;
	if (settleid)
		g_source_remove(settleid);
	settleid = g_timeout_add(40, skipsettled, NULL);
}

/* ---------------------------------------------------------------- actions */

static void
call(Player *p, const char *method)
{
	g_dbus_connection_call(bus, p->d.key, MPRIS_PATH, PLAY_IFACE, method, NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000,
	                       NULL, NULL, NULL);
}

/* playerForAction */
static Player *
playerforaction(const char *action, const char *key)
{
	Player *p = playerfor(key), *sorted[DV_MAXPLAYERS], *active = activeplayer();
	int i;

	if (p)
		return p;
	if ((!strcmp(action, "pause") || !strcmp(action, "playPause")) && (p = oldestplaying()))
		return p;
	if (canhandle(active, action))
		return active;
	memcpy(sorted, players, nplayers * sizeof *sorted);
	qsort(sorted, nplayers, sizeof *sorted, cmpsource);
	for (i = 0; i < nplayers; i++)
		if (hasmetadata(sorted[i]) && canhandle(sorted[i], action))
			return sorted[i];
	return active;
}

/* runAction, always with feedback */
static void
runaction(const char *action, const char *key)
{
	Player *p = playerforaction(action, key);
	const char *label = "Play/pause", *icon = "media";
	int handled = 0, isskip;
	char before[640];

	osdmessage(p, before, sizeof before, "");
	if (!strcmp(action, "next")) {
		label = "Next", icon = "media-next";
		if (p && p->cannext)
			call(p, "Next"), handled = 1;
	} else if (!strcmp(action, "previous")) {
		label = "Previous", icon = "media-previous";
		if (p && p->canprev)
			call(p, "Previous"), handled = 1;
	} else if (!strcmp(action, "play")) {
		label = "Play", icon = "media-play";
		if (p && p->canplay)
			call(p, "Play"), handled = 1;
		else if (p && cantoggle(p) && !p->playing)
			call(p, "PlayPause"), handled = 1;
	} else if (!strcmp(action, "pause")) {
		label = "Pause", icon = "media-pause";
		if (p && p->canpause)
			call(p, "Pause"), handled = 1;
		else if (p && cantoggle(p) && p->playing)
			call(p, "PlayPause"), handled = 1;
	} else if (!strcmp(action, "playPause")) {
		label = p && p->playing ? "Pause" : "Play";
		icon = p && p->playing ? "media-pause" : "media-play";
		if (p && p->playing && p->canpause)
			call(p, "Pause"), handled = 1;
		else if (p && !p->playing && p->canplay)
			call(p, "Play"), handled = 1;
		else if (p && cantoggle(p))
			call(p, "PlayPause"), handled = 1;
	} else {
		return;
	}
	if (handled && p) {
		snprintf(preferred, sizeof preferred, "%s", p->d.key);
		changed();
	}

	/* A skip pressed while an earlier one is still landing joins it and keeps
	 * what it knew; anything else ends the skip. */
	isskip = !strcmp(action, "next") || !strcmp(action, "previous");
	if (isskip && (handled || (skip.on && p && !strcmp(skip.key, p->d.key)))) {
		if (!(skip.on && p && !strcmp(skip.key, p->d.key))) {
			skip.on = 1;
			skip.shown = 0;
			skip.wasplaying = p && p->playing;
			snprintf(skip.key, sizeof skip.key, "%s", p ? p->d.key : "");
			snprintf(skip.message, sizeof skip.message, "%s", before);
		}
		snprintf(skip.label, sizeof skip.label, "%s", label);
		snprintf(skip.icon, sizeof skip.icon, "%s", icon);
		if (timeoutid)
			g_source_remove(timeoutid);
		timeoutid = g_timeout_add(1200, skipexpired, NULL);
	} else {
		skip.on = 0;
		osd(label, icon, p);
	}
}

static void
pauseplayer(Player *p)
{
	if (p->canpause)
		call(p, "Pause");
	else if (cantoggle(p) && p->playing)
		call(p, "PlayPause");
}

/* switchSource */
static void
switchsource(int delta, int transfer)
{
	Player *list[DV_MAXPLAYERS], *current = activeplayer(), *next;
	int i, n = 0, index = 0;

	for (i = 0; i < nplayers; i++)
		if (cancycle(players[i]))
			list[n++] = players[i];
	if (!n)
		return;
	qsort(list, n, sizeof *list, cmpcycle);
	for (i = 0; i < n; i++)
		if (list[i] == current)
			index = i;
	next = list[(index + delta + n) % n];
	snprintf(preferred, sizeof preferred, "%s", next->d.key);
	if (transfer && current && current->playing && next != current) {
		if (next->playing || next->canplay) {
			if (!next->playing)
				call(next, "Play");
			pauseplayer(current);
		}
	}
	skip.on = 0;
	changed();
	osd("Source", "media-source", next);
}

static void
request(const char *action, const char *key)
{
	Player *p;

	if (!strcmp(action, "select")) {
		if ((p = playerfor(key)) && hasmetadata(p)) {
			snprintf(preferred, sizeof preferred, "%s", p->d.key);
			changed();
		}
	} else if (!strcmp(action, "sourceNext")) {
		switchsource(1, 0);
	} else if (!strcmp(action, "sourcePrevious")) {
		switchsource(-1, 0);
	} else if (!strcmp(action, "sourceSwitch")) {
		switchsource(1, 1);
	} else if (!strcmp(action, "sourceSwitchPrevious")) {
		switchsource(-1, 1);
	} else {
		runaction(action, key);
	}
}

/* Each line action<TAB>key. */
static void
requestlines(char *data)
{
	char *line, *next, *key;

	for (line = data; line && *line; line = next) {
		if ((next = strchr(line, '\n')))
			*next++ = '\0';
		key = strchr(line, '\t');
		if (key)
			*key++ = '\0';
		if (*line)
			request(line, key ? key : "");
	}
}

static void
readrequests(void)
{
	Atom type;
	int format;
	unsigned long len, after;
	unsigned char *data = NULL;

	if (XGetWindowProperty(dpy, root, requesta, 0, 1 << 16, True, AnyPropertyType, &type, &format, &len, &after,
	                       &data) != Success || !data)
		return;
	requestlines((char *)data);
	XFree(data);
}

/* Under Wayland the requests are lines in the FIFO, each written whole. */
static gboolean
fiforead(int fd, GIOCondition cond, gpointer data)
{
	static char buf[8192];
	static size_t have;
	char *end;
	ssize_t n;

	while ((n = read(fd, buf + have, sizeof buf - 1 - have)) > 0) {
		have += n;
		buf[have] = '\0';
		if (!(end = strrchr(buf, '\n'))) {
			if (have == sizeof buf - 1)
				have = 0; /* a line too long for anyone: dropped */
			continue;
		}
		*end++ = '\0';
		requestlines(buf);
		have = strlen(end);
		memmove(buf, end, have + 1);
	}
	return G_SOURCE_CONTINUE;
}

/* --------------------------------------------------------------- the bus */

static gboolean
changednow(gpointer data)
{
	changedid = 0;
	syncorder();
	publish();
	return G_SOURCE_REMOVE;
}

/* a burst of changes is published once, when the loop is idle */
static void
changed(void)
{
	if (!changedid)
		changedid = g_idle_add(changednow, NULL);
}

static void
setstr(char *dst, size_t size, GVariant *v)
{
	snprintf(dst, size, "%s", v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) ? g_variant_get_string(v, NULL) : "");
}

static int
getbool(GVariant *v)
{
	return v && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(v);
}

static void
setmetadata(Player *p, GVariant *meta)
{
	GVariant *v;

	*p->d.title = *p->d.artist = *p->d.album = *p->d.art = '\0';
	if (!meta || !g_variant_is_of_type(meta, G_VARIANT_TYPE_VARDICT))
		return;
	if ((v = g_variant_lookup_value(meta, "xesam:title", NULL)))
		setstr(p->d.title, sizeof p->d.title, v), g_variant_unref(v);
	if ((v = g_variant_lookup_value(meta, "xesam:album", NULL)))
		setstr(p->d.album, sizeof p->d.album, v), g_variant_unref(v);
	if ((v = g_variant_lookup_value(meta, "mpris:artUrl", NULL)))
		setstr(p->d.art, sizeof p->d.art, v), g_variant_unref(v);
	if ((v = g_variant_lookup_value(meta, "xesam:artist", NULL))) {
		if (g_variant_is_of_type(v, G_VARIANT_TYPE_STRING_ARRAY)) {
			gsize n;
			const gchar **a = g_variant_get_strv(v, &n);
			gchar *joined = g_strjoinv(", ", (gchar **)a);

			snprintf(p->d.artist, sizeof p->d.artist, "%s", joined);
			g_free(joined);
			g_free(a);
		} else {
			setstr(p->d.artist, sizeof p->d.artist, v);
		}
		g_variant_unref(v);
	}
}

/* one property of either interface */
static void
setprop(Player *p, const char *name, GVariant *v)
{
	if (!strcmp(name, "Identity"))
		setstr(p->d.identity, sizeof p->d.identity, v);
	else if (!strcmp(name, "DesktopEntry"))
		setstr(p->d.desktop, sizeof p->d.desktop, v);
	else if (!strcmp(name, "PlaybackStatus"))
		p->playing = v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) && !strcmp(g_variant_get_string(v, NULL), "Playing");
	else if (!strcmp(name, "Metadata"))
		setmetadata(p, v);
	else if (!strcmp(name, "CanControl"))
		p->canctl = getbool(v);
	else if (!strcmp(name, "CanPlay"))
		p->raw[0] = getbool(v);
	else if (!strcmp(name, "CanPause"))
		p->raw[1] = getbool(v);
	else if (!strcmp(name, "CanGoNext"))
		p->raw[2] = getbool(v);
	else if (!strcmp(name, "CanGoPrevious"))
		p->raw[3] = getbool(v);
}

static void
setprops(Player *p, GVariant *dict)
{
	GVariantIter it;
	const char *name;
	GVariant *v;

	g_variant_iter_init(&it, dict);
	while (g_variant_iter_next(&it, "{&sv}", &name, &v)) {
		setprop(p, name, v);
		g_variant_unref(v);
	}
	/* Quickshell's view: playing, pausing and skipping need CanControl too */
	p->canplay = p->canctl && p->raw[0];
	p->canpause = p->canctl && p->raw[1];
	p->cannext = p->canctl && p->raw[2];
	p->canprev = p->canctl && p->raw[3];
}

static void
gotall(GObject *src, GAsyncResult *res, gpointer data)
{
	Player *p = data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL), *dict;

	if (!p->alive) {
		if (r)
			g_variant_unref(r);
		if (--p->pending == 0)
			g_free(p);
		return;
	}
	p->pending--;
	if (!r)
		return;
	dict = g_variant_get_child_value(r, 0);
	setprops(p, dict);
	g_variant_unref(dict);
	g_variant_unref(r);
	changed();
}

/* an interface's properties; a player gone before its answers come is
 * freed by the last one */
static void
getall(Player *p, const char *iface)
{
	p->pending++;
	g_dbus_connection_call(bus, p->d.key, MPRIS_PATH, "org.freedesktop.DBus.Properties", "GetAll",
	                       g_variant_new("(s)", iface), G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL,
	                       gotall, p);
}

static void
propschanged(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
             GVariant *params, gpointer data)
{
	Player *p = data;
	const char *which;
	GVariant *dict, *inval;
	char before[640], after[640];
	int wasplaying = p->playing;

	g_variant_get(params, "(&s@a{sv}@as)", &which, &dict, &inval);
	osdmessage(p, before, sizeof before, "");
	setprops(p, dict);
	if (g_variant_n_children(inval))
		getall(p, which);
	g_variant_unref(dict);
	g_variant_unref(inval);
	osdmessage(p, after, sizeof after, "");
	if (strcmp(before, after) || wasplaying != p->playing)
		skipmoved(p);
	changed();
}

static void
addplayer(const char *name, const char *unique)
{
	Player *p;

	if (nplayers >= DV_MAXPLAYERS || playerfor(name))
		return;
	p = g_new0(Player, 1);
	p->alive = 1;
	snprintf(p->d.key, sizeof p->d.key, "%s", name);
	snprintf(p->owner, sizeof p->owner, "%s", unique);
	p->sub = g_dbus_connection_signal_subscribe(bus, unique, "org.freedesktop.DBus.Properties", "PropertiesChanged",
	                                            MPRIS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, propschanged, p, NULL);
	players[nplayers++] = p;
	getall(p, ROOT_IFACE);
	getall(p, PLAY_IFACE);
}

static void
removeplayer(const char *name)
{
	int i;

	for (i = 0; i < nplayers; i++)
		if (!strcmp(players[i]->d.key, name))
			break;
	if (i == nplayers)
		return;
	g_dbus_connection_signal_unsubscribe(bus, players[i]->sub);
	players[i]->alive = 0;
	if (!players[i]->pending)
		g_free(players[i]);
	memmove(&players[i], &players[i + 1], (nplayers - i - 1) * sizeof *players);
	nplayers--;
	changed();
}

static void
ownerchanged(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
             GVariant *params, gpointer data)
{
	const char *name, *old, *new;

	g_variant_get(params, "(&s&s&s)", &name, &old, &new);
	if (strncmp(name, PREFIX, strlen(PREFIX)))
		return;
	if (*old)
		removeplayer(name);
	if (*new)
		addplayer(name, new);
}

static void
gotowner(GObject *src, GAsyncResult *res, gpointer data)
{
	char *name = data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	const char *unique;

	if (r) {
		g_variant_get(r, "(&s)", &unique);
		addplayer(name, unique);
		g_variant_unref(r);
	}
	g_free(name);
}

static void
gotnames(GObject *src, GAsyncResult *res, gpointer data)
{
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	GVariantIter *it;
	const char *name;

	if (!r)
		return;
	g_variant_get(r, "(as)", &it);
	while (g_variant_iter_next(it, "&s", &name))
		if (!strncmp(name, PREFIX, strlen(PREFIX)))
			g_dbus_connection_call(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
			                       "GetNameOwner", g_variant_new("(s)", name), G_VARIANT_TYPE("(s)"),
			                       G_DBUS_CALL_FLAGS_NONE, 5000, NULL, gotowner, g_strdup(name));
	g_variant_iter_free(it);
	g_variant_unref(r);
}

/* ------------------------------------------------------------------- main */

static void
xevent(XEvent *ev, void *data)
{
	if (ev->type == PropertyNotify && ev->xproperty.window == root && ev->xproperty.atom == requesta &&
	    ev->xproperty.state == PropertyNewValue)
		readrequests();
	else if (ev->type == SelectionClear)
		exit(0); /* another daemon took over */
}

static gboolean
stop(gpointer data)
{
	if (runmode) {
		dv_runwrite("media", "", 0);
		exit(0);
	}
	XDeleteProperty(dpy, root, statea);
	XCloseDisplay(dpy);
	exit(0);
	return G_SOURCE_REMOVE;
}

static int
xerror(Display *d, XErrorEvent *e)
{
	return 0;
}

int
daemonmain(void)
{
	GError *err = NULL;
	Atom sel;
	int screen, fifo;

	if (getenv("WAYLAND_DISPLAY")) {
		/* one a display, held while it runs; requests through a FIFO */
		runmode = 1;
		if (dv_runlock("media") < 0) {
			fputs("devos-media: a daemon is already running on this display\n", stderr);
			return 1;
		}
		if ((fifo = dv_runfifo("media-request")) < 0) {
			perror("devos-media: media-request");
			return 1;
		}
		g_unix_fd_add(fifo, G_IO_IN, fiforead, NULL);
		goto bus;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-media: can't open the display\n", stderr);
		return 1;
	}
	XSetErrorHandler(xerror);
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	sel = dv_xselection(dpy, screen, OWNER_PREFIX);
	if (dv_xowned(dpy, sel)) {
		fputs("devos-media: a daemon is already running on this display\n", stderr);
		return 1;
	}
	owner = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
	XSetSelectionOwner(dpy, sel, owner, CurrentTime);
	statea = XInternAtom(dpy, STATE_ATOM, False);
	requesta = XInternAtom(dpy, REQUEST_ATOM, False);
	utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	XSelectInput(dpy, root, PropertyChangeMask);
	XDeleteProperty(dpy, root, requesta);

bus:
	if (!(bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err))) {
		fprintf(stderr, "devos-media: no session bus: %s\n", err->message);
		return 1;
	}
	g_dbus_connection_signal_subscribe(bus, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
	                                   "/org/freedesktop/DBus", "org.mpris.MediaPlayer2",
	                                   G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE, ownerchanged, NULL, NULL);
	g_dbus_connection_call(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames",
	                       NULL, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, gotnames, NULL);
	publish();
	if (!runmode)
		dv_xwatch(dpy, xevent, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_unix_signal_add(SIGHUP, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
