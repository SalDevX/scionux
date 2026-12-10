/* The panel's demo backend: invented networks, and actions acted out after a
 * short wait, so the panel can be seen and clicked without touching the real
 * network. "wrong" as a passphrase fails as a wrong one would.
 * DEVOS_NETDEMO picks where it starts: wifi (the default), portal, limited,
 * ethernet, disconnected or off. */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net.h"

/* signal -1 is a saved network out of reach */
static const Wifi seed[] = {
	{ .ssid = "Lighthouse", .signal = 78, .security = SEC_PSK, .known = 1, .connected = 1 },
	{ .ssid = "Lighthouse Guest", .signal = 64, .security = SEC_OPEN, .known = 1, .connected = 0 },
	{ .ssid = "Studio 5G", .signal = 52, .security = SEC_PSK, .known = 1, .connected = 0 },
	{ .ssid = "Harbour Library", .signal = 71, .security = SEC_OWE, .known = 0, .connected = 0 },
	{ .ssid = "Campus", .signal = 46, .security = SEC_EAP, .known = 0, .connected = 0 },
	{ .ssid = "Orchard Lane", .signal = 38, .security = SEC_PSK, .known = 0, .connected = 0 },
	{ .ssid = "", .signal = 33, .security = SEC_PSK, .known = 0, .connected = 0 },
	{ .ssid = "Pixel Garden", .signal = 22, .security = SEC_PSK, .known = 0, .connected = 0 },
	{ .ssid = "Old Mill Café", .signal = 12, .security = SEC_OPEN, .known = 0, .connected = 0 },
	{ .ssid = "Grandma's House", .signal = -1, .security = SEC_PSK, .known = 1, .connected = 0 },
	{ .ssid = "Airport Free Wi-Fi", .signal = -1, .security = SEC_OPEN, .known = 1, .connected = 0 },
};
#define NSEED (sizeof seed / sizeof *seed)

static double tick;
static int known[NSEED];
/* each network's saved settings: autoconnect, priority, metered */
static int opts[NSEED][3];

static char wantssid[33 * 4], wantpass[128];

static void
setnets(void)
{
	unsigned int i;
	int n = 0, connected = net.kind == KIND_WIFI;

	net.nnets = 0;
	if (!net.wifion)
		return;
	for (i = 0; i < NSEED; i++) {
		if (seed[i].signal < 0 && !known[i])
			continue; /* forgotten and out of reach: gone */
		net.nets[n] = seed[i];
		net.nets[n].known = known[i];
		net.nets[n].inrange = seed[i].signal >= 0;
		net.nets[n].connected = connected && !strcmp(seed[i].ssid, net.name) && *seed[i].ssid;
		net.nets[n].autoconnect = opts[i][OPT_AUTOCONNECT];
		net.nets[n].priority = opts[i][OPT_PRIORITY];
		net.nets[n].metered = opts[i][OPT_METERED];
		n++;
	}
	net.nnets = n;
}

static gboolean
sample(gpointer data)
{
	int i;
	double p;

	tick++;
	if (!*net.iface)
		return G_SOURCE_CONTINUE;
	net.rxrate = 180000 + 90000 * (((int)tick * 7) % 5);
	net.txrate = 21000 + 8000 * (((int)tick * 3) % 4);
	net.rx += net.rxrate * 1.5;
	net.tx += net.txrate * 1.5;
	p = net.reach == REACH_FULL ? 14.2 + ((int)tick % 4) * 1.7 : -1;
	if (net.npings == PINGS) {
		for (i = 1; i < PINGS; i++)
			net.ping[i - 1] = net.ping[i];
		net.npings--;
	}
	net.ping[net.npings++] = p;
	netchanged();
	return G_SOURCE_CONTINUE;
}

static void
connectedto(const char *ssid)
{
	unsigned int i;

	net.kind = KIND_WIFI;
	snprintf(net.name, sizeof net.name, "%s", ssid);
	for (i = 0; i < NSEED; i++)
		if (!strcmp(seed[i].ssid, ssid)) {
			net.signal = seed[i].signal;
			known[i] = 1;
		}
	snprintf(net.iface, sizeof net.iface, "wlan0");
	snprintf(net.ip, sizeof net.ip, "192.168.1.42");
	snprintf(net.gateway, sizeof net.gateway, "192.168.1.1");
	net.reach = REACH_FULL;
	net.npings = 0;
	snprintf(net.band, sizeof net.band, "5");
	net.nbands = 2;
	snprintf(net.bands[0], sizeof net.bands[0], "2.4");
	snprintf(net.bands[1], sizeof net.bands[1], "5");
}

static void
disconnected(void)
{
	net.kind = KIND_NONE;
	*net.name = *net.iface = *net.ip = *net.gateway = '\0';
	net.signal = -1;
	net.reach = REACH_NONE;
	net.npings = 0;
	net.nbands = 0;
	*net.band = '\0';
}

static gboolean
finish(gpointer data)
{
	unsigned int i;
	int kind = net.action;

	net.action = ACT_NONE;
	if (kind == ACT_CONNECT) {
		if (!strcmp(wantpass, "wrong")) {
			snprintf(net.failssid, sizeof net.failssid, "%s", wantssid);
			snprintf(net.failure, sizeof net.failure, "Wrong password");
			net.reprompt = 1;
		} else {
			connectedto(wantssid);
		}
	} else if (kind == ACT_DISCONNECT) {
		disconnected();
	} else if (kind == ACT_FORGET) {
		for (i = 0; i < NSEED; i++)
			if (!strcmp(seed[i].ssid, wantssid))
				known[i] = 0;
	}
	setnets();
	netchanged();
	return G_SOURCE_REMOVE;
}

static void
act(int kind, const char *ssid, int ms)
{
	net.action = kind;
	snprintf(net.actionssid, sizeof net.actionssid, "%s", ssid);
	snprintf(wantssid, sizeof wantssid, "%s", ssid);
	*net.failssid = *net.failure = '\0';
	net.reprompt = 0;
	g_timeout_add(ms, finish, NULL);
	netchanged();
}

static int
dstart(void)
{
	const char *state = getenv("DEVOS_NETDEMO");
	unsigned int i;

	for (i = 0; i < NSEED; i++) {
		known[i] = seed[i].known;
		opts[i][OPT_AUTOCONNECT] = 1;
	}
	/* one of each kind to look at */
	opts[1][OPT_AUTOCONNECT] = 0;
	opts[2][OPT_PRIORITY] = PRIO_HIGH;
	opts[10][OPT_PRIORITY] = PRIO_LOW;
	opts[10][OPT_METERED] = 1;
	net.nm = net.station = net.wifion = 1;
	net.rx = 3.4e9;
	net.tx = 412e6;
	net.havestats = 1;
	snprintf(net.bandsel, sizeof net.bandsel, "auto");
	snprintf(net.dns, sizeof net.dns, "DHCP");
	snprintf(net.portaluri, sizeof net.portaluri, "http://example.com/");
	connectedto("Lighthouse");
	if (state && !strcmp(state, "portal")) {
		connectedto("Harbour Library");
		net.reach = REACH_PORTAL;
	} else if (state && !strcmp(state, "limited")) {
		net.reach = REACH_LIMITED;
	} else if (state && !strcmp(state, "ethernet")) {
		connectedto("Lighthouse");
		net.kind = KIND_ETHERNET;
		snprintf(net.name, sizeof net.name, "enp0s20u1");
		snprintf(net.iface, sizeof net.iface, "enp0s20u1");
		net.speed = 1000;
		net.nbands = 0;
		*net.band = '\0';
	} else if (state && !strcmp(state, "disconnected")) {
		disconnected();
	} else if (state && !strcmp(state, "off")) {
		disconnected();
		net.wifion = 0;
	} else if (state && !strcmp(state, "pinned")) {
		snprintf(net.bandsel, sizeof net.bandsel, "5");
	}
	setnets();
	return 1;
}

static gboolean
scanned(gpointer data)
{
	net.scanning = 0;
	netchanged();
	return G_SOURCE_REMOVE;
}

static void
dopen(void)
{
	if (net.wifion) {
		net.scanning = 1;
		g_timeout_add(1500, scanned, NULL);
	}
	sample(NULL);
	g_timeout_add(1500, sample, NULL);
}

static void
dconnect(const char *ssid, const char *identity, const char *passphrase)
{
	snprintf(wantpass, sizeof wantpass, "%s", passphrase ? passphrase : "");
	act(ACT_CONNECT, ssid, 1400);
}

static void
ddisconnect(const char *ssid)
{
	act(ACT_DISCONNECT, ssid, 800);
}

static void
dforget(const char *ssid)
{
	act(ACT_FORGET, ssid, 600);
}

static void
dsetwifi(int on)
{
	net.wifion = on;
	if (!on)
		disconnected();
	setnets();
	netchanged();
}

static gboolean
bandset(gpointer data)
{
	snprintf(net.bandsel, sizeof net.bandsel, "%s", net.pendingband);
	if (strcmp(net.bandsel, "auto"))
		snprintf(net.band, sizeof net.band, "%s", net.bandsel);
	*net.pendingband = '\0';
	netchanged();
	return G_SOURCE_REMOVE;
}

static void
dsetband(const char *band)
{
	snprintf(net.pendingband, sizeof net.pendingband, "%s", band);
	g_timeout_add(500, bandset, NULL);
	netchanged();
}

static void
dsetdns(const char *provider)
{
	snprintf(net.dns, sizeof net.dns, "%s", provider);
	netchanged();
}

static char savessid[33 * 4];
static int saveopt = -1, saveval;

/* Grandma's House refuses to save as metered: how a failure looks */
static gboolean
saved(gpointer data)
{
	unsigned int i;

	for (i = 0; i < NSEED; i++)
		if (!strcmp(seed[i].ssid, savessid) && saveopt >= 0)
			opts[i][saveopt] = saveval;
	if (saveopt == OPT_METERED && !strcmp(savessid, "Grandma's House")) {
		snprintf(net.failssid, sizeof net.failssid, "%s", savessid);
		snprintf(net.failure, sizeof net.failure, "Couldn't save");
		opts[9][OPT_METERED] = 0;
	} else {
		snprintf(net.savedssid, sizeof net.savedssid, "%s", savessid);
	}
	*net.savingssid = '\0';
	setnets();
	netchanged();
	return G_SOURCE_REMOVE;
}

static void
dsetoption(const char *ssid, int option, int value)
{
	if (*net.savingssid)
		return;
	snprintf(savessid, sizeof savessid, "%s", ssid);
	snprintf(net.savingssid, sizeof net.savingssid, "%s", ssid);
	*net.savedssid = '\0';
	saveopt = option, saveval = value;
	g_timeout_add(400, saved, NULL);
	netchanged();
}

static void
dsetpass(const char *ssid, const char *identity, const char *passphrase)
{
	if (*net.savingssid)
		return;
	snprintf(savessid, sizeof savessid, "%s", ssid);
	snprintf(net.savingssid, sizeof net.savingssid, "%s", ssid);
	*net.savedssid = '\0';
	saveopt = -1;
	g_timeout_add(600, saved, NULL);
	netchanged();
}

static void
dsecret(void (*cb)(const char *, const char *, const char *, int, const char *))
{
	cb(net.name, "WPA", "correct horse battery staple", 0, NULL);
}

const Backend demo = { dstart, dopen, dconnect, ddisconnect, dforget, dsetwifi, dsetband, dsetdns, dsetoption, dsetpass,
                       dsecret };
