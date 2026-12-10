/* The panel's NetworkManager backend, through libnm. It follows NM's own
 * signals; the only clocks are the panel's 1.5 s samples while it's open
 * (byte counters and a ping, as Omarchy's detailsPoll), and Omarchy's
 * settling and give-up times.
 *
 * Joining a network goes the way omarchy-network-wifi goes: a saved profile
 * is activated; a new one is added with the security its access point asks
 * for (WPA3's SAE where it offers only that, OWE, PEAP with MSCHAPv2 for an
 * enterprise network); a passphrase given for a saved network replaces the
 * stored one. Nothing registers a secret agent, so a missing or wrong
 * passphrase comes back as NM's "no secrets", and the panel asks again. */
#include <NetworkManager.h>
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "net.h"

#define PROBE      "1.1.1.1"  /* Omarchy's internet_probe */
#define SAMPLEMS   1500       /* detailsPoll */
#define SETTLEMS   3000       /* limitedSettle: a fresh link reads Limited until NM's first probe */
#define SCANMS     1500       /* scanDone */
#define GIVEUPMS   35000      /* actionTimeout */
#define DNSCONF    "/etc/NetworkManager/conf.d/20-devos-dns.conf"

static NMClient *client;
static NMDeviceWifi *wifi;
static guint refreshid, sampleid, settleid, giveupid;
static int settled, opened;
static double lastrx = -1, lasttx = -1;
static struct timespec lastsample;
static char lastiface[32];
static int pinging;

/* what's being done, so the device's next failure can be told */
static char wantssid[33 * 4];
static NMDevice *watched;
static gulong watchid;

static void refresh(void);

/* ----------------------------------------------------------------- reading */

static char *
apssid(NMAccessPoint *ap)
{
	GBytes *b = nm_access_point_get_ssid(ap);
	gsize n;
	const guint8 *d;

	if (!b)
		return g_strdup("");
	d = g_bytes_get_data(b, &n);
	return nm_utils_ssid_to_utf8(d, n);
}

static char *
connssid(NMConnection *c)
{
	NMSettingWireless *w = nm_connection_get_setting_wireless(c);
	GBytes *b = w ? nm_setting_wireless_get_ssid(w) : NULL;
	gsize n;
	const guint8 *d;

	if (!b)
		return NULL;
	d = g_bytes_get_data(b, &n);
	return nm_utils_ssid_to_utf8(d, n);
}

static int
security(NMAccessPoint *ap)
{
	NM80211ApSecurityFlags wpa = nm_access_point_get_wpa_flags(ap), rsn = nm_access_point_get_rsn_flags(ap);
	NM80211ApFlags flags = nm_access_point_get_flags(ap);

	if ((wpa | rsn) & NM_802_11_AP_SEC_KEY_MGMT_802_1X)
		return SEC_EAP;
	if ((wpa | rsn) & (NM_802_11_AP_SEC_KEY_MGMT_PSK | NM_802_11_AP_SEC_KEY_MGMT_SAE))
		return SEC_PSK;
	if (rsn & NM_802_11_AP_SEC_KEY_MGMT_OWE)
		return SEC_OWE;
	if ((flags & NM_802_11_AP_FLAGS_PRIVACY) || wpa || rsn)
		return SEC_PSK; /* WEP, or something unknown: ask, as Omarchy does */
	return SEC_OPEN;
}

static int joinable(NMConnection *c);

/* The most recently used saved profile for an SSID, if any. */
static NMRemoteConnection *
saved(const char *ssid)
{
	const GPtrArray *all = nm_client_get_connections(client);
	NMRemoteConnection *best = NULL;
	guint64 besttime = 0, t;
	NMSettingConnection *sc;
	char *s;
	guint i;

	for (i = 0; i < all->len; i++) {
		NMConnection *c = NM_CONNECTION(all->pdata[i]);

		if (!joinable(c) || !(s = connssid(c)))
			continue;
		if (!strcmp(s, ssid)) {
			sc = nm_connection_get_setting_connection(c);
			t = sc ? nm_setting_connection_get_timestamp(sc) : 0;
			if (!best || t > besttime)
				best = all->pdata[i], besttime = t;
		}
		g_free(s);
	}
	return best;
}

/* A saved profile's security, as an access point's would read. */
static int
profilesecurity(NMConnection *c)
{
	NMSettingWirelessSecurity *sec = nm_connection_get_setting_wireless_security(c);
	const char *mgmt = sec ? nm_setting_wireless_security_get_key_mgmt(sec) : NULL;

	if (!mgmt)
		return SEC_OPEN;
	if (!strncmp(mgmt, "wpa-eap", 7) || !strcmp(mgmt, "ieee8021x"))
		return SEC_EAP;
	if (!strcmp(mgmt, "owe"))
		return SEC_OWE;
	return SEC_PSK;
}

/* A client profile (not a hotspot this machine runs) for a network. */
static int
joinable(NMConnection *c)
{
	NMSettingWireless *w = nm_connection_get_setting_wireless(c);
	const char *mode = w ? nm_setting_wireless_get_mode(w) : NULL;

	return w && (!mode || !strcmp(mode, NM_SETTING_WIRELESS_MODE_INFRA));
}

/* A saved network's settings, from its most recently used profile. */
static void
readsettings(Wifi *w, NMRemoteConnection *rc)
{
	NMSettingConnection *sc = nm_connection_get_setting_connection(NM_CONNECTION(rc));
	int prio;

	w->autoconnect = sc ? nm_setting_connection_get_autoconnect(sc) : 1;
	prio = sc ? nm_setting_connection_get_autoconnect_priority(sc) : 0;
	w->priority = prio > 0 ? PRIO_HIGH : prio < 0 ? PRIO_LOW : PRIO_NORMAL;
	w->metered = sc && nm_setting_connection_get_metered(sc) == NM_METERED_YES;
}

static const char *
bandfor(guint32 mhz)
{
	if (mhz >= 2400 && mhz < 2500)
		return "2.4";
	if (mhz >= 4900 && mhz < 5925)
		return "5";
	if (mhz >= 5925 && mhz < 7125)
		return "6";
	return NULL;
}

static void
addband(const char *b)
{
	int i, j;

	if (!b)
		return;
	for (i = 0; i < net.nbands; i++)
		if (!strcmp(net.bands[i], b))
			return;
	if (net.nbands == 3)
		return;
	/* low to high, as omarchy-network-band sorts them */
	for (i = net.nbands; i > 0 && atof(net.bands[i - 1]) > atof(b); i--)
		;
	for (j = net.nbands; j > i; j--)
		memcpy(net.bands[j], net.bands[j - 1], sizeof net.bands[0]);
	snprintf(net.bands[i], sizeof net.bands[i], "%s", b);
	net.nbands++;
}

/* DNS as the panel names it, from what devos-dns wrote: NM's global DNS,
 * else resolved's; nothing set is DHCP (omarchy-dns's current_dns_provider). */
static void
readdns(void)
{
	char line[512], servers[512] = "";
	FILE *f;
	int indomain = 0;

	if ((f = fopen(DNSCONF, "r"))) {
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '[')
				indomain = !strncmp(line, "[global-dns-domain-*]", 21);
			else if (indomain && !strncmp(line, "servers=", 8))
				snprintf(servers, sizeof servers, "%s", line + 8);
		}
		fclose(f);
	}
	if (!*servers && (f = fopen("/etc/systemd/resolved.conf.d/20-devos-dns.conf", "r"))) {
		while (fgets(line, sizeof line, f))
			if (!strncmp(line, "DNS=", 4))
				snprintf(servers, sizeof servers, "%s", line + 4);
		fclose(f);
	}
	g_strstrip(servers);
	if (!*servers)
		snprintf(net.dns, sizeof net.dns, "DHCP");
	else if (strstr(servers, "1.1.1.1") || strstr(servers, "cloudflare-dns.com") || strstr(servers, "2606:4700:4700::1111"))
		snprintf(net.dns, sizeof net.dns, "Cloudflare");
	else if (strstr(servers, "8.8.8.8") || strstr(servers, "dns.google") || strstr(servers, "2001:4860:4860::8888"))
		snprintf(net.dns, sizeof net.dns, "Google");
	else if (strstr(servers, "223.5.5.5") || strstr(servers, "dns.alidns.com"))
		snprintf(net.dns, sizeof net.dns, "AliDNS");
	else
		snprintf(net.dns, sizeof net.dns, "Custom");
}

static void
readreach(void)
{
	switch (nm_client_get_connectivity(client)) {
	case NM_CONNECTIVITY_FULL:
		net.reach = REACH_FULL;
		break;
	case NM_CONNECTIVITY_PORTAL:
		net.reach = REACH_PORTAL;
		break;
	case NM_CONNECTIVITY_LIMITED:
		/* Limited holds for every new link until NM's first probe
		 * answers: an outage only once it has lasted (limitedSettled) */
		net.reach = settled ? REACH_LIMITED : REACH_UNKNOWN;
		break;
	case NM_CONNECTIVITY_NONE:
		net.reach = REACH_NONE;
		break;
	default:
		net.reach = REACH_UNKNOWN;
		break;
	}
	if (!nm_client_connectivity_check_get_enabled(client))
		net.reach = REACH_UNKNOWN; /* stale results when checking is off */
	/* NM's own check page: plain HTTP, which a portal redirects to its
	 * login (Omarchy's captivePortalUrl is the same idea) */
	snprintf(net.portaluri, sizeof net.portaluri, "%s",
	         nm_client_connectivity_check_get_uri(client) ? nm_client_connectivity_check_get_uri(client)
	                                                     : "http://ping.archlinux.org/nm-check.txt");
}

static void
readdevice(NMDevice *dev)
{
	NMIPConfig *ip4 = nm_device_get_ip4_config(dev);
	GPtrArray *addrs = ip4 ? nm_ip_config_get_addresses(ip4) : NULL;
	const char *gw = ip4 ? nm_ip_config_get_gateway(ip4) : NULL;

	snprintf(net.iface, sizeof net.iface, "%s", nm_device_get_iface(dev));
	snprintf(net.ip, sizeof net.ip, "%s", addrs && addrs->len ? nm_ip_address_get_address(addrs->pdata[0]) : "");
	snprintf(net.gateway, sizeof net.gateway, "%s", gw ? gw : "");
}

/* Reads everything the panel shows from libnm's cache. */
static void
read_(void)
{
	const GPtrArray *devs = nm_client_get_devices(client);
	NMActiveConnection *primary = nm_client_get_primary_connection(client);
	const GPtrArray *aps, *pdevs, *all;
	NMAccessPoint *active = NULL;
	NMRemoteConnection *rc;
	NMSettingWireless *sw;
	char *activessid = NULL, *s;
	const char *type, *b;
	guint i;
	int j, n;

	net.nm = nm_client_get_nm_running(client);
	wifi = NULL;
	for (i = 0; devs && i < devs->len; i++)
		if (NM_IS_DEVICE_WIFI(devs->pdata[i]) && nm_device_get_managed(devs->pdata[i]))
			wifi = devs->pdata[i];
	net.station = wifi != NULL;
	net.wifion = nm_client_wireless_get_enabled(client);
	if (wifi && nm_device_get_state(NM_DEVICE(wifi)) == NM_DEVICE_STATE_ACTIVATED)
		active = nm_device_wifi_get_active_access_point(wifi);

	/* the default route's connection */
	net.kind = KIND_NONE;
	*net.name = *net.iface = *net.ip = *net.gateway = '\0';
	net.signal = -1;
	net.speed = 0;
	type = primary ? nm_active_connection_get_connection_type(primary) : NULL;
	pdevs = primary ? nm_active_connection_get_devices(primary) : NULL;
	if (type && pdevs && pdevs->len) {
		NMDevice *d = pdevs->pdata[0];

		readdevice(d);
		if (!strcmp(type, NM_SETTING_WIRELESS_SETTING_NAME) && active) {
			net.kind = KIND_WIFI;
			activessid = apssid(active);
			snprintf(net.name, sizeof net.name, "%s", activessid);
			net.signal = nm_access_point_get_strength(active);
		} else if (!strcmp(type, NM_SETTING_WIRED_SETTING_NAME)) {
			net.kind = KIND_ETHERNET;
			snprintf(net.name, sizeof net.name, "%s", nm_device_get_iface(d));
			if (NM_IS_DEVICE_ETHERNET(d))
				net.speed = nm_device_ethernet_get_speed(NM_DEVICE_ETHERNET(d));
		} else {
			snprintf(net.name, sizeof net.name, "%s", nm_device_get_iface(d));
			net.kind = KIND_ETHERNET; /* some other link carries the route */
		}
	}
	if (!activessid && active)
		activessid = apssid(active);
	readreach();

	/* the band: the one in use, the ones its SSID answers on, the pinned one */
	net.nbands = 0;
	*net.band = '\0';
	snprintf(net.bandsel, sizeof net.bandsel, "auto");
	if (active && activessid) {
		if ((b = bandfor(nm_access_point_get_frequency(active))))
			snprintf(net.band, sizeof net.band, "%s", b);
		addband(b);
		aps = nm_device_wifi_get_access_points(wifi);
		for (i = 0; i < aps->len; i++) {
			s = apssid(aps->pdata[i]);
			if (!strcmp(s, activessid))
				addband(bandfor(nm_access_point_get_frequency(aps->pdata[i])));
			g_free(s);
		}
		if (primary && (rc = nm_active_connection_get_connection(primary)) &&
		    (sw = nm_connection_get_setting_wireless(NM_CONNECTION(rc))) && nm_setting_wireless_get_band(sw)) {
			b = nm_setting_wireless_get_band(sw);
			snprintf(net.bandsel, sizeof net.bandsel, "%s", !strcmp(b, "bg") ? "2.4" : !strcmp(b, "a") ? "5"
			         : !strcmp(b, "6GHz") ? "6" : "auto");
		}
	}

	/* the networks in reach: one row an SSID, its strongest access point */
	net.nnets = 0;
	if (wifi && net.wifion) {
		aps = nm_device_wifi_get_access_points(wifi);
		for (i = 0; i < aps->len; i++) {
			NMAccessPoint *ap = aps->pdata[i];
			int strength = nm_access_point_get_strength(ap);

			s = apssid(ap);
			/* the hidden twin an OWE transition network files its AP under */
			if (nm_access_point_get_rsn_flags(ap) & NM_802_11_AP_SEC_KEY_MGMT_OWE_TM && !*s) {
				g_free(s);
				continue;
			}
			for (j = 0, n = -1; j < net.nnets; j++)
				if (!strcmp(net.nets[j].ssid, s))
					n = j;
			if (n < 0 && net.nnets < MAXNETS) {
				n = net.nnets++;
				memset(&net.nets[n], 0, sizeof net.nets[n]);
				snprintf(net.nets[n].ssid, sizeof net.nets[n].ssid, "%s", s);
				net.nets[n].signal = -1;
			}
			if (n >= 0) {
				net.nets[n].inrange = 1;
				if (strength > net.nets[n].signal) {
					net.nets[n].signal = strength;
					net.nets[n].security = security(ap);
				}
				if (ap == active)
					net.nets[n].connected = 1;
			}
			g_free(s);
		}
		for (j = 0; j < net.nnets; j++) {
			rc = *net.nets[j].ssid ? saved(net.nets[j].ssid) : NULL;
			net.nets[j].known = rc != NULL;
			if (rc)
				readsettings(&net.nets[j], rc);
		}

		/* the saved networks out of reach, so their settings can still be
		 * changed and they can be forgotten */
		all = nm_client_get_connections(client);
		for (i = 0; all && i < all->len; i++) {
			NMConnection *c = NM_CONNECTION(all->pdata[i]);

			if (!joinable(c) || !(s = connssid(c)))
				continue;
			for (j = 0, n = -1; j < net.nnets; j++)
				if (!strcmp(net.nets[j].ssid, s))
					n = j;
			if (n < 0 && *s && net.nnets < MAXNETS) {
				Wifi *w = &net.nets[net.nnets++];

				memset(w, 0, sizeof *w);
				snprintf(w->ssid, sizeof w->ssid, "%s", s);
				w->signal = -1;
				w->known = 1;
				rc = saved(s);
				w->security = profilesecurity(NM_CONNECTION(rc));
				readsettings(w, rc);
			}
			g_free(s);
		}
	}
	g_free(activessid);
}

/* ----------------------------------------------------------------- refresh */

static gboolean
refreshnow(gpointer data)
{
	refreshid = 0;
	read_();
	netchanged();
	return G_SOURCE_REMOVE;
}

/* NM's signals come in bursts (a scan adds dozens of access points): one
 * read once the loop is idle. */
static void
refresh(void)
{
	if (!refreshid)
		refreshid = g_idle_add(refreshnow, NULL);
}

static void
changed(void)
{
	refresh();
}

static gboolean
settle(gpointer data)
{
	settleid = 0;
	settled = 1;
	refresh();
	return G_SOURCE_REMOVE;
}

static void
connectivitychanged(void)
{
	/* each new Limited gets its three seconds again */
	if (nm_client_get_connectivity(client) == NM_CONNECTIVITY_LIMITED) {
		if (!settleid && !settled)
			settleid = g_timeout_add(SETTLEMS, settle, NULL);
	} else {
		settled = 0;
		if (settleid)
			g_source_remove(settleid), settleid = 0;
	}
	refresh();
}

static void
watchap(NMAccessPoint *ap)
{
	g_signal_connect_swapped(ap, "notify::" NM_ACCESS_POINT_STRENGTH, G_CALLBACK(changed), NULL);
}

static void
apadded(NMDeviceWifi *d, NMAccessPoint *ap)
{
	watchap(ap);
	refresh();
}

static void
watchdevice(NMDevice *d)
{
	const GPtrArray *aps;
	guint i;

	g_signal_connect_swapped(d, "state-changed", G_CALLBACK(changed), NULL);
	g_signal_connect_swapped(d, "notify::" NM_DEVICE_IP4_CONFIG, G_CALLBACK(changed), NULL);
	if (NM_IS_DEVICE_WIFI(d)) {
		g_signal_connect(d, "access-point-added", G_CALLBACK(apadded), NULL);
		g_signal_connect_swapped(d, "access-point-removed", G_CALLBACK(changed), NULL);
		g_signal_connect_swapped(d, "notify::" NM_DEVICE_WIFI_ACTIVE_ACCESS_POINT, G_CALLBACK(changed), NULL);
		aps = nm_device_wifi_get_access_points(NM_DEVICE_WIFI(d));
		for (i = 0; i < aps->len; i++)
			watchap(aps->pdata[i]);
	}
}

/* a profile changed elsewhere (nmcli, another panel) */
static void
watchconnection(NMRemoteConnection *rc)
{
	g_signal_connect_swapped(rc, NM_CONNECTION_CHANGED, G_CALLBACK(changed), NULL);
}

static void
connectionadded(NMClient *c, NMRemoteConnection *rc)
{
	watchconnection(rc);
	refresh();
}

static void
deviceadded(NMClient *c, NMDevice *d)
{
	watchdevice(d);
	refresh();
}

/* ----------------------------------------------------------------- samples */

static double
counter(const char *iface, const char *which)
{
	char path[128], buf[32];
	FILE *f;
	double v = -1;

	snprintf(path, sizeof path, "/sys/class/net/%s/statistics/%s", iface, which);
	if ((f = fopen(path, "r"))) {
		if (fgets(buf, sizeof buf, f))
			v = atof(buf);
		fclose(f);
	}
	return v;
}

static void
pushping(double ms)
{
	int i;

	if (net.npings == PINGS) {
		for (i = 1; i < PINGS; i++)
			net.ping[i - 1] = net.ping[i];
		net.npings--;
	}
	net.ping[net.npings++] = ms;
}

static void
pinged(GObject *src, GAsyncResult *res, gpointer data)
{
	char *out = NULL, *t;
	double ms = -1;

	pinging = 0;
	if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, NULL) && out &&
	    ((t = strstr(out, "time=")) || (t = strstr(out, "time<"))))
		ms = atof(t + 5);
	g_free(out);
	g_object_unref(src);
	/* a sample from an interface since gone isn't this one's */
	if (strcmp(lastiface, net.iface))
		return;
	pushping(ms);
	netchanged();
}

/* One 1.5 s sample: the counters' rates, and a ping to the probe (one at a
 * time; a lost one waits its second out). */
static gboolean
sample(gpointer data)
{
	struct timespec now;
	double rx, tx, dt;
	GSubprocess *p;

	if (!*net.iface) {
		net.havestats = 0;
		net.npings = 0;
		*lastiface = '\0';
		netchanged();
		return G_SOURCE_CONTINUE;
	}
	if (strcmp(lastiface, net.iface)) {
		snprintf(lastiface, sizeof lastiface, "%s", net.iface);
		lastrx = lasttx = -1;
		net.npings = 0;
		net.rxrate = net.txrate = 0;
	}
	clock_gettime(CLOCK_MONOTONIC, &now);
	rx = counter(net.iface, "rx_bytes");
	tx = counter(net.iface, "tx_bytes");
	net.havestats = rx >= 0 && tx >= 0;
	if (net.havestats && lastrx >= 0) {
		dt = (now.tv_sec - lastsample.tv_sec) + (now.tv_nsec - lastsample.tv_nsec) / 1e9;
		if (dt > 0) {
			net.rxrate = rx > lastrx ? (rx - lastrx) / dt : 0;
			net.txrate = tx > lasttx ? (tx - lasttx) / dt : 0;
		}
	}
	net.rx = rx;
	net.tx = tx;
	lastrx = rx;
	lasttx = tx;
	lastsample = now;
	if (!pinging && (p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
	                                      "ping", "-n", "-c", "1", "-W", "1", PROBE, NULL))) {
		pinging = 1;
		g_subprocess_communicate_utf8_async(p, NULL, NULL, pinged, NULL);
	}
	netchanged();
	return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------- start */

static int
nstart(void)
{
	GError *err = NULL;
	const GPtrArray *devs;
	guint i;

	if (!(client = nm_client_new(NULL, &err))) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		return 0;
	}
	if (!nm_client_get_nm_running(client))
		return 0;
	g_signal_connect_swapped(client, "notify::" NM_CLIENT_WIRELESS_ENABLED, G_CALLBACK(changed), NULL);
	g_signal_connect_swapped(client, "notify::" NM_CLIENT_PRIMARY_CONNECTION, G_CALLBACK(changed), NULL);
	g_signal_connect_swapped(client, "notify::" NM_CLIENT_ACTIVE_CONNECTIONS, G_CALLBACK(changed), NULL);
	g_signal_connect_swapped(client, "notify::" NM_CLIENT_CONNECTIVITY, G_CALLBACK(connectivitychanged), NULL);
	g_signal_connect_swapped(client, "notify::" NM_CLIENT_NM_RUNNING, G_CALLBACK(changed), NULL);
	g_signal_connect(client, "connection-added", G_CALLBACK(connectionadded), NULL);
	g_signal_connect_swapped(client, "connection-removed", G_CALLBACK(changed), NULL);
	g_signal_connect(client, "device-added", G_CALLBACK(deviceadded), NULL);
	g_signal_connect_swapped(client, "device-removed", G_CALLBACK(changed), NULL);
	devs = nm_client_get_devices(client);
	for (i = 0; i < devs->len; i++)
		watchdevice(devs->pdata[i]);
	devs = nm_client_get_connections(client);
	for (i = 0; i < devs->len; i++)
		watchconnection(devs->pdata[i]);
	if (nm_client_get_connectivity(client) == NM_CONNECTIVITY_LIMITED)
		connectivitychanged();
	read_();
	readdns();
	return 1;
}

static gboolean
scandone(gpointer data)
{
	net.scanning = 0;
	netchanged();
	return G_SOURCE_REMOVE;
}

static void
scanned(GObject *src, GAsyncResult *res, gpointer data)
{
	/* "scanned too recently" is fine: the list is fresh */
	nm_device_wifi_request_scan_finish(NM_DEVICE_WIFI(src), res, NULL);
}

static void
nopen(void)
{
	if (wifi && net.wifion) {
		net.scanning = 1;
		nm_device_wifi_request_scan_async(wifi, NULL, scanned, NULL);
		g_timeout_add(SCANMS, scandone, NULL);
	}
	nm_client_check_connectivity_async(client, NULL, NULL, NULL);
	if (!opened) {
		opened = 1;
		sample(NULL);
		sampleid = g_timeout_add(SAMPLEMS, sample, NULL);
	}
	netchanged();
}

/* ----------------------------------------------------------------- actions */

static void
done(void)
{
	if (giveupid)
		g_source_remove(giveupid), giveupid = 0;
	if (watched && watchid)
		g_signal_handler_disconnect(watched, watchid);
	watched = NULL;
	watchid = 0;
	net.action = ACT_NONE;
	refresh();
}

static void
fail(const char *why, int reprompt)
{
	snprintf(net.failssid, sizeof net.failssid, "%s", net.actionssid);
	snprintf(net.failure, sizeof net.failure, "%s", why);
	net.reprompt = reprompt;
	done();
}

static gboolean
giveup(gpointer data)
{
	giveupid = 0;
	fail(net.action == ACT_CONNECT ? "Timed out connecting" : net.action == ACT_DISCONNECT
	     ? "Timed out disconnecting" : "Timed out forgetting", 0);
	return G_SOURCE_REMOVE;
}

static void
begin(int kind, const char *ssid)
{
	net.action = kind;
	snprintf(net.actionssid, sizeof net.actionssid, "%s", ssid);
	snprintf(wantssid, sizeof wantssid, "%s", ssid);
	*net.failssid = *net.failure = '\0';
	net.reprompt = 0;
	giveupid = g_timeout_add(GIVEUPMS, giveup, NULL);
	netchanged();
}

/* The device's states while joining: activated is done, failed is told by
 * its reason as Omarchy's networkFailureReason tells them. */
static void
statechanged(NMDevice *d, guint state, guint old, guint reason)
{
	NMAccessPoint *ap;
	char *s;
	int ours = 0;

	if (net.action != ACT_CONNECT)
		return;
	if (state == NM_DEVICE_STATE_ACTIVATED) {
		ap = nm_device_wifi_get_active_access_point(NM_DEVICE_WIFI(d));
		if (ap) {
			s = apssid(ap);
			ours = !strcmp(s, wantssid);
			g_free(s);
		}
		if (ours)
			done();
		return;
	}
	if (state != NM_DEVICE_STATE_FAILED)
		return;
	switch (reason) {
	case NM_DEVICE_STATE_REASON_NO_SECRETS:
		fail("Passphrase required", 1);
		break;
	case NM_DEVICE_STATE_REASON_SUPPLICANT_TIMEOUT:
	case NM_DEVICE_STATE_REASON_SUPPLICANT_DISCONNECT:
		fail("Wrong password", 1);
		break;
	case NM_DEVICE_STATE_REASON_SSID_NOT_FOUND:
		fail("Network lost", 0);
		break;
	case NM_DEVICE_STATE_REASON_SUPPLICANT_FAILED:
		fail("Connection failed", 0);
		break;
	default:
		fail("Failed to connect", 0);
		break;
	}
}

static void
watch(void)
{
	watched = NM_DEVICE(wifi);
	watchid = g_signal_connect(watched, "state-changed", G_CALLBACK(statechanged), NULL);
}

static void
activated(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;
	NMActiveConnection *ac;

	ac = data ? nm_client_add_and_activate_connection_finish(client, res, &err)
	          : nm_client_activate_connection_finish(client, res, &err);
	if (!ac) {
		/* refused before it started: polkit, a profile NM won't take */
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		if (net.action == ACT_CONNECT)
			fail("Failed to connect", 0);
		return;
	}
	g_object_unref(ac);
}

/* The strongest access point for an SSID: the one to join. */
static NMAccessPoint *
bestap(const char *ssid)
{
	const GPtrArray *aps = nm_device_wifi_get_access_points(wifi);
	NMAccessPoint *best = NULL;
	char *s;
	guint i;

	for (i = 0; i < aps->len; i++) {
		s = apssid(aps->pdata[i]);
		if (!strcmp(s, ssid) && (!best || nm_access_point_get_strength(aps->pdata[i]) >
		                                  nm_access_point_get_strength(best)))
			best = aps->pdata[i];
		g_free(s);
	}
	return best;
}

static void
committed(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;

	if (!nm_remote_connection_commit_changes_finish(NM_REMOTE_CONNECTION(src), res, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		fail("Failed to connect", 0);
		return;
	}
	nm_client_activate_connection_async(client, NM_CONNECTION(src), NM_DEVICE(wifi), NULL, NULL, activated, NULL);
}

static void
nconnect(const char *ssid, const char *identity, const char *passphrase)
{
	NMRemoteConnection *rc = saved(ssid);
	NMAccessPoint *ap;
	NMConnection *c;
	NMSettingWirelessSecurity *sec;
	NMSetting8021x *x;
	NM80211ApSecurityFlags rsn, wpa;
	GBytes *b;
	const char *mgmt;

	if (!wifi || net.action != ACT_NONE)
		return;
	begin(ACT_CONNECT, ssid);
	watch();

	/* a saved network: as it is, or with the passphrase just typed */
	if (rc) {
		sec = nm_connection_get_setting_wireless_security(NM_CONNECTION(rc));
		if (passphrase && *passphrase && sec) {
			if (identity && (x = nm_connection_get_setting_802_1x(NM_CONNECTION(rc))))
				g_object_set(x, NM_SETTING_802_1X_IDENTITY, identity, NM_SETTING_802_1X_PASSWORD, passphrase, NULL);
			else
				g_object_set(sec, NM_SETTING_WIRELESS_SECURITY_PSK, passphrase, NULL);
			nm_remote_connection_commit_changes_async(rc, TRUE, NULL, committed, NULL);
			return;
		}
		nm_client_activate_connection_async(client, NM_CONNECTION(rc), NM_DEVICE(wifi), NULL, NULL, activated, NULL);
		return;
	}

	/* a new one, made for what its access point asks */
	if (!(ap = bestap(ssid))) {
		fail("Network lost", 0);
		return;
	}
	c = nm_simple_connection_new();
	b = g_bytes_new(ssid, strlen(ssid));
	nm_connection_add_setting(c, g_object_new(NM_TYPE_SETTING_WIRELESS, NM_SETTING_WIRELESS_SSID, b, NULL));
	g_bytes_unref(b);
	rsn = nm_access_point_get_rsn_flags(ap);
	wpa = nm_access_point_get_wpa_flags(ap);
	switch (security(ap)) {
	case SEC_OPEN:
		break;
	case SEC_OWE:
		nm_connection_add_setting(c, g_object_new(NM_TYPE_SETTING_WIRELESS_SECURITY,
		                                          NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, "owe", NULL));
		break;
	case SEC_EAP:
		nm_connection_add_setting(c, g_object_new(NM_TYPE_SETTING_WIRELESS_SECURITY,
		                                          NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, "wpa-eap", NULL));
		x = NM_SETTING_802_1X(nm_setting_802_1x_new());
		nm_setting_802_1x_add_eap_method(x, "peap");
		g_object_set(x, NM_SETTING_802_1X_PHASE2_AUTH, "mschapv2", NM_SETTING_802_1X_IDENTITY, identity ? identity : "",
		             NM_SETTING_802_1X_PASSWORD, passphrase ? passphrase : "", NULL);
		nm_connection_add_setting(c, NM_SETTING(x));
		break;
	default:
		/* WPA3-only networks want SAE; anything offering PSK takes it */
		mgmt = (rsn & NM_802_11_AP_SEC_KEY_MGMT_SAE) && !((rsn | wpa) & NM_802_11_AP_SEC_KEY_MGMT_PSK)
		       ? "sae" : "wpa-psk";
		nm_connection_add_setting(c, g_object_new(NM_TYPE_SETTING_WIRELESS_SECURITY,
		                                          NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, mgmt,
		                                          NM_SETTING_WIRELESS_SECURITY_PSK, passphrase ? passphrase : "",
		                                          NULL));
		break;
	}
	nm_client_add_and_activate_connection_async(client, c, NM_DEVICE(wifi), nm_object_get_path(NM_OBJECT(ap)), NULL,
	                                            activated, c);
	g_object_unref(c);
}

static void
disconnected(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;

	if (!nm_device_disconnect_finish(NM_DEVICE(src), res, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		fail("Failed", 0);
		return;
	}
	done();
}

static void
ndisconnect(const char *ssid)
{
	if (!wifi || net.action != ACT_NONE)
		return;
	begin(ACT_DISCONNECT, ssid);
	nm_device_disconnect_async(NM_DEVICE(wifi), NULL, disconnected, NULL);
}

static int forgetting;

static void
deleted(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;

	if (!nm_remote_connection_delete_finish(NM_REMOTE_CONNECTION(src), res, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
	}
	if (--forgetting == 0)
		done();
}

/* Forgets every profile saved for the SSID. */
static void
nforget(const char *ssid)
{
	const GPtrArray *all = nm_client_get_connections(client);
	GPtrArray *mine = g_ptr_array_new();
	char *s;
	guint i;

	if (net.action != ACT_NONE)
		return;
	for (i = 0; i < all->len; i++)
		if ((s = connssid(NM_CONNECTION(all->pdata[i])))) {
			if (!strcmp(s, ssid))
				g_ptr_array_add(mine, all->pdata[i]);
			g_free(s);
		}
	if (mine->len) {
		begin(ACT_FORGET, ssid);
		forgetting = mine->len;
		for (i = 0; i < mine->len; i++)
			nm_remote_connection_delete_async(mine->pdata[i], NULL, deleted, NULL);
	}
	g_ptr_array_unref(mine);
}

static void
wifiset(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;

	if (!nm_client_dbus_set_property_finish(client, res, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
	}
}

static void
nsetwifi(int on)
{
	nm_client_dbus_set_property(client, NM_DBUS_PATH, NM_DBUS_INTERFACE, "WirelessEnabled",
	                            g_variant_new_boolean(on), -1, NULL, wifiset, NULL);
}

/* A band is pinned on the profile and the profile brought up again; if it
 * won't come up on the band, the old one goes back (omarchy-network-band). */
static char previousband[16];
static NMRemoteConnection *bandconn;

static void bandsaved(GObject *src, GAsyncResult *res, gpointer revert);

static void
bandup(GObject *src, GAsyncResult *res, gpointer revert)
{
	GError *err = NULL;
	NMActiveConnection *ac = nm_client_activate_connection_finish(client, res, &err);
	NMSettingWireless *sw;

	if (ac) {
		g_object_unref(ac);
	} else {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		if (!revert && bandconn && (sw = nm_connection_get_setting_wireless(NM_CONNECTION(bandconn)))) {
			g_object_set(sw, NM_SETTING_WIRELESS_BAND, *previousband ? previousband : NULL, NULL);
			nm_remote_connection_commit_changes_async(bandconn, TRUE, NULL, bandsaved, GINT_TO_POINTER(1));
			return;
		}
	}
	*net.pendingband = '\0';
	refresh();
}

static void
bandsaved(GObject *src, GAsyncResult *res, gpointer revert)
{
	GError *err = NULL;

	if (!nm_remote_connection_commit_changes_finish(NM_REMOTE_CONNECTION(src), res, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		*net.pendingband = '\0';
		refresh();
		return;
	}
	nm_client_activate_connection_async(client, NM_CONNECTION(src), NM_DEVICE(wifi), NULL, NULL, bandup, revert);
}

static void
nsetband(const char *band)
{
	NMActiveConnection *primary = nm_client_get_primary_connection(client);
	NMRemoteConnection *rc = primary ? nm_active_connection_get_connection(primary) : NULL;
	NMSettingWireless *sw = rc ? nm_connection_get_setting_wireless(NM_CONNECTION(rc)) : NULL;
	const char *nmband, *was;

	if (!sw || !wifi)
		return;
	nmband = !strcmp(band, "2.4") ? "bg" : !strcmp(band, "5") ? "a" : !strcmp(band, "6") ? "6GHz" : NULL;
	was = nm_setting_wireless_get_band(sw);
	if ((!was && !nmband) || (was && nmband && !strcmp(was, nmband)))
		return;
	snprintf(previousband, sizeof previousband, "%s", was ? was : "");
	snprintf(net.pendingband, sizeof net.pendingband, "%s", band);
	bandconn = rc;
	g_object_set(sw, NM_SETTING_WIRELESS_BAND, nmband, NULL);
	nm_remote_connection_commit_changes_async(rc, TRUE, NULL, bandsaved, NULL);
	netchanged();
}

static void
dnsdone(GObject *src, GAsyncResult *res, gpointer data)
{
	g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
	g_object_unref(src);
	*net.pendingdns = '\0';
	readdns();
	netchanged();
}

/* DNS is the system's (/etc), so it goes through devos-dns, which asks for
 * the password as omarchy-dns does. */
static void
nsetdns(const char *provider)
{
	GError *err = NULL;
	GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &err, "devos-dns", provider, NULL);

	if (!p) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		return;
	}
	snprintf(net.pendingdns, sizeof net.pendingdns, "%s", provider);
	g_subprocess_wait_async(p, NULL, dnsdone, NULL);
	netchanged();
}

/* ------------------------------------------------------- saved settings */

/* One profile's change being written: what to put back if NM refuses it. */
typedef struct {
	int option, old;
} Undo;

static int saving, savefailed;

/* the NM property an OPT_* is, and the value it's stored as */
static const char *
optionprop(int option)
{
	return option == OPT_AUTOCONNECT ? NM_SETTING_CONNECTION_AUTOCONNECT
	       : option == OPT_PRIORITY ? NM_SETTING_CONNECTION_AUTOCONNECT_PRIORITY : NM_SETTING_CONNECTION_METERED;
}

static int
optionraw(int option, int value)
{
	if (option == OPT_AUTOCONNECT)
		return value != 0;
	if (option == OPT_PRIORITY)
		return value * 10; /* a priority set by hand stays until a level is picked */
	return value ? NM_METERED_YES : NM_METERED_UNKNOWN;
}

static void
rawset(NMSettingConnection *sc, int option, int raw)
{
	if (option == OPT_AUTOCONNECT)
		g_object_set(sc, optionprop(option), (gboolean)raw, NULL);
	else
		g_object_set(sc, optionprop(option), raw, NULL);
}

static int
rawget(NMSettingConnection *sc, int option)
{
	if (option == OPT_AUTOCONNECT)
		return nm_setting_connection_get_autoconnect(sc);
	if (option == OPT_PRIORITY)
		return nm_setting_connection_get_autoconnect_priority(sc);
	return nm_setting_connection_get_metered(sc);
}

static void
savedone(void)
{
	if (savefailed) {
		snprintf(net.failssid, sizeof net.failssid, "%s", net.savingssid);
		snprintf(net.failure, sizeof net.failure, "Couldn't save");
		net.reprompt = 0;
	} else {
		snprintf(net.savedssid, sizeof net.savedssid, "%s", net.savingssid);
	}
	*net.savingssid = '\0';
	refresh();
}

static void
optioncommitted(GObject *src, GAsyncResult *res, gpointer data)
{
	Undo *u = data;
	GError *err = NULL;
	NMSettingConnection *sc;

	if (!nm_remote_connection_commit_changes_finish(NM_REMOTE_CONNECTION(src), res, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		savefailed = 1;
		/* the local copy took the change NM didn't: put it back */
		if ((sc = nm_connection_get_setting_connection(NM_CONNECTION(src))))
			rawset(sc, u->option, u->old);
	}
	g_free(u);
	if (--saving == 0)
		savedone();
}

/* Changes a setting in every profile saved for the SSID, as forget deletes
 * every one: a second profile left as it was would go on joining. */
static void
nsetoption(const char *ssid, int option, int value)
{
	const GPtrArray *all = nm_client_get_connections(client);
	NMSettingConnection *sc;
	char *s;
	guint i;

	if (saving)
		return;
	savefailed = 0;
	*net.savedssid = '\0';
	if (!strcmp(net.failssid, ssid))
		*net.failssid = *net.failure = '\0';
	snprintf(net.savingssid, sizeof net.savingssid, "%s", ssid);
	for (i = 0; i < all->len; i++) {
		NMConnection *c = NM_CONNECTION(all->pdata[i]);
		Undo *u;

		if (!joinable(c) || !(s = connssid(c)))
			continue;
		if (!strcmp(s, ssid) && (sc = nm_connection_get_setting_connection(c))) {
			u = g_new(Undo, 1);
			u->option = option;
			u->old = rawget(sc, option);
			rawset(sc, option, optionraw(option, value));
			saving++;
			nm_remote_connection_commit_changes_async(all->pdata[i], TRUE, NULL, optioncommitted, u);
		}
		g_free(s);
	}
	if (!saving)
		*net.savingssid = '\0';
	netchanged();
}

static void
passcommitted(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *err = NULL;

	if (!nm_remote_connection_commit_changes_finish(NM_REMOTE_CONNECTION(src), res, &err)) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		savefailed = 1;
	}
	saving = 0;
	savedone();
}

/* Stores a new passphrase in the network's profile, without joining: it's
 * used the next time the network is joined. */
static void
nsetpass(const char *ssid, const char *identity, const char *passphrase)
{
	NMRemoteConnection *rc = saved(ssid);
	NMSettingWirelessSecurity *sec;
	NMSetting8021x *x;

	if (saving || !rc || !passphrase || !*passphrase)
		return;
	savefailed = 0;
	*net.savedssid = '\0';
	if (!strcmp(net.failssid, ssid))
		*net.failssid = *net.failure = '\0';
	if ((x = nm_connection_get_setting_802_1x(NM_CONNECTION(rc)))) {
		if (identity && *identity)
			g_object_set(x, NM_SETTING_802_1X_IDENTITY, identity, NULL);
		g_object_set(x, NM_SETTING_802_1X_PASSWORD, passphrase, NULL);
	} else if ((sec = nm_connection_get_setting_wireless_security(NM_CONNECTION(rc)))) {
		g_object_set(sec, NM_SETTING_WIRELESS_SECURITY_PSK, passphrase, NULL);
	} else {
		return;
	}
	snprintf(net.savingssid, sizeof net.savingssid, "%s", ssid);
	saving = 1;
	nm_remote_connection_commit_changes_async(rc, TRUE, NULL, passcommitted, NULL);
	netchanged();
}

/* ----------------------------------------------------------------- the QR */

static void (*secretcb)(const char *, const char *, const char *, int, const char *);

static void
gotsecrets(GObject *src, GAsyncResult *res, gpointer data)
{
	NMRemoteConnection *rc = NM_REMOTE_CONNECTION(src);
	GError *err = NULL;
	GVariant *v = nm_remote_connection_get_secrets_finish(rc, res, &err);
	NMConnection *copy;
	NMSettingWirelessSecurity *sec;
	NMSettingWireless *sw;
	const char *mgmt, *psk, *wep;
	char *ssid;

	if (!v) {
		fprintf(stderr, "devos-network: %s\n", err->message);
		g_error_free(err);
		secretcb(NULL, NULL, NULL, 0, "Could not read the Wi-Fi password");
		return;
	}
	/* the secrets go into a copy, so the cached profile never holds them */
	copy = nm_simple_connection_new_clone(NM_CONNECTION(rc));
	nm_connection_update_secrets(copy, NM_SETTING_WIRELESS_SECURITY_SETTING_NAME, v, NULL);
	g_variant_unref(v);
	sec = nm_connection_get_setting_wireless_security(copy);
	sw = nm_connection_get_setting_wireless(copy);
	ssid = connssid(copy);
	mgmt = sec ? nm_setting_wireless_security_get_key_mgmt(sec) : NULL;
	psk = sec ? nm_setting_wireless_security_get_psk(sec) : NULL;
	wep = sec ? nm_setting_wireless_security_get_wep_key(sec, 0) : NULL;
	if (mgmt && (strstr(mgmt, "eap") || strstr(mgmt, "ieee8021x")))
		secretcb(NULL, NULL, NULL, 0, "Enterprise Wi-Fi cannot be shared with a password QR code");
	else if (mgmt && strcmp(mgmt, "none") && strcmp(mgmt, "owe") && psk && *psk)
		secretcb(ssid, "WPA", psk, sw && nm_setting_wireless_get_hidden(sw), NULL);
	else if (mgmt && !strcmp(mgmt, "none") && wep && *wep)
		secretcb(ssid, "WEP", wep, sw && nm_setting_wireless_get_hidden(sw), NULL);
	else if (!mgmt || !strcmp(mgmt, "owe"))
		secretcb(ssid, "nopass", "", sw && nm_setting_wireless_get_hidden(sw), NULL);
	else
		secretcb(NULL, NULL, NULL, 0, "Could not read the Wi-Fi password");
	g_free(ssid);
	g_object_unref(copy);
}

static void
nsecret(void (*cb)(const char *, const char *, const char *, int, const char *))
{
	NMActiveConnection *ac = wifi ? nm_device_get_active_connection(NM_DEVICE(wifi)) : NULL;
	NMRemoteConnection *rc = ac ? nm_active_connection_get_connection(ac) : NULL;

	secretcb = cb;
	if (!rc) {
		cb(NULL, NULL, NULL, 0, "No active Wi-Fi connection");
		return;
	}
	nm_remote_connection_get_secrets_async(rc, NM_SETTING_WIRELESS_SECURITY_SETTING_NAME, NULL, gotsecrets, NULL);
}

const Backend nm = { nstart, nopen, nconnect, ndisconnect, nforget, nsetwifi, nsetband, nsetdns, nsetoption, nsetpass,
                     nsecret };
