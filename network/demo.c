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

static const Wifi seed[] = {
	{ "Lighthouse", 78, SEC_PSK, 1, 1 },
	{ "Lighthouse Guest", 64, SEC_OPEN, 1, 0 },
	{ "Studio 5G", 52, SEC_PSK, 1, 0 },
	{ "Harbour Library", 71, SEC_OWE, 0, 0 },
	{ "Campus", 46, SEC_EAP, 0, 0 },
	{ "Orchard Lane", 38, SEC_PSK, 0, 0 },
	{ "", 33, SEC_PSK, 0, 0 },
	{ "Pixel Garden", 22, SEC_PSK, 0, 0 },
	{ "Old Mill Café", 12, SEC_OPEN, 0, 0 },
};

static double tick;
static int known[sizeof seed / sizeof *seed];

static char wantssid[33 * 4], wantpass[128];

static void
setnets(void)
{
	unsigned int i;
	int n = 0, connected = net.kind == KIND_WIFI;

	net.nnets = 0;
	if (!net.wifion)
		return;
	for (i = 0; i < sizeof seed / sizeof *seed; i++) {
		net.nets[n] = seed[i];
		net.nets[n].known = known[i];
		net.nets[n].connected = connected && !strcmp(seed[i].ssid, net.name) && *seed[i].ssid;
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
	for (i = 0; i < sizeof seed / sizeof *seed; i++)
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
		for (i = 0; i < sizeof seed / sizeof *seed; i++)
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

	for (i = 0; i < sizeof seed / sizeof *seed; i++)
		known[i] = seed[i].known;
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

static void
dsecret(void (*cb)(const char *, const char *, const char *, int, const char *))
{
	cb(net.name, "WPA", "correct horse battery staple", 0, NULL);
}

const Backend demo = { dstart, dopen, dconnect, ddisconnect, dforget, dsetwifi, dsetband, dsetdns, dsecret };
