/* Invented devices for trying the panel: nothing real is read or changed.
 * DEVOS_BTDEMO picks a start: nearby (the default), off, noadapter or empty
 * (on, nothing known, nothing near). Pairing the JBL shows a passkey; the
 * Old Speaker fails to connect. */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "bt.h"

static const char *mode;

static BtDev *
find(const char *address)
{
	int i;

	for (i = 0; i < bt.ndevs; i++)
		if (!strcasecmp(bt.devs[i].address, address))
			return &bt.devs[i];
	return NULL;
}

static void
add(const char *address, const char *name, int paired, int connected, int battery)
{
	BtDev *d = &bt.devs[bt.ndevs++];

	memset(d, 0, sizeof *d);
	snprintf(d->address, sizeof d->address, "%s", address);
	snprintf(d->name, sizeof d->name, "%s", name);
	d->paired = paired;
	d->connected = connected;
	d->battery = battery;
}

static gboolean
nearby(gpointer data)
{
	if (!bt.powered || !bt.discovering || strcmp(mode, "nearby"))
		return G_SOURCE_REMOVE;
	add("F4:4E:FD:12:34:56", "JBL Flip 6", 0, 0, -1);
	add("10:94:BB:01:02:03", "Old Speaker", 0, 0, -1);
	add("5C:A1:E0:AA:00:01", "Galaxy Buds2", 0, 0, -1);
	add("5C:A1:E0:AA:00:02", "Galaxy Buds2", 0, 0, -1);
	add("7A:3F:21:00:9B:4C", "7A-3F-21-00-9B-4C", 0, 0, -1);
	btchanged();
	return G_SOURCE_REMOVE;
}

static int
start(void)
{
	mode = getenv("DEVOS_BTDEMO");
	if (!mode || !*mode)
		mode = "nearby";
	bt.adapter = strcmp(mode, "noadapter") != 0;
	bt.powered = bt.adapter && strcmp(mode, "off") != 0;
	if (bt.adapter && strcmp(mode, "empty")) {
		add("AC:80:0A:11:22:33", "WH-1000XM4", 1, bt.powered, bt.powered ? 80 : -1);
		add("D4:1B:7C:44:55:66", "MX Master 3S", 1, bt.powered, bt.powered ? 55 : -1);
		add("60:93:16:77:88:99", "AirPods Pro", 1, 0, -1);
		add("90:9C:4A:AB:CD:EF", "Magic Keyboard", 1, 0, -1);
	}
	btchanged();
	return 1;
}

static void
discover(void)
{
	if (!bt.powered || bt.discovering)
		return;
	bt.discovering = 1;
	g_timeout_add(700, nearby, NULL);
	btchanged();
}

static void
setpower(int on)
{
	int i;

	bt.powered = on;
	bt.discovering = 0;
	for (i = 0; i < bt.ndevs; i++)
		if (!on)
			bt.devs[i].connected = 0, bt.devs[i].battery = -1;
	if (!on)
		for (i = bt.ndevs - 1; i >= 0; i--)
			if (!bt.devs[i].paired)
				bt.devs[i] = bt.devs[--bt.ndevs];
	btchanged();
}

static gboolean
connected(gpointer data)
{
	char *address = data;
	BtDev *d = find(address);

	if (d && !strcmp(d->name, "Old Speaker")) {
		btdone(address, "Page Timeout");
	} else if (d) {
		d->paired = d->connected = 1;
		*d->passkey = '\0';
		d->battery = !strcmp(d->name, "AirPods Pro") ? 64 : -1;
		btchanged();
		btdone(address, NULL);
	}
	g_free(address);
	return G_SOURCE_REMOVE;
}

static void
connect(const char *address)
{
	BtDev *d = find(address);

	if (!d)
		return;
	if (!strcmp(d->name, "JBL Flip 6")) {
		snprintf(d->passkey, sizeof d->passkey, "Type 482913 on it, then Enter");
		btchanged();
	}
	g_timeout_add(d->paired ? 1200 : 2500, connected, g_strdup(address));
}

static gboolean
disconnected(gpointer data)
{
	BtDev *d = find(data);

	if (d)
		d->connected = 0, d->battery = -1;
	btchanged();
	btdone(data, NULL);
	g_free(data);
	return G_SOURCE_REMOVE;
}

static void
disconnect(const char *address)
{
	g_timeout_add(600, disconnected, g_strdup(address));
}

static gboolean
forgotten(gpointer data)
{
	BtDev *d = find(data);

	if (d)
		*d = bt.devs[--bt.ndevs];
	btchanged();
	btdone(data, NULL);
	g_free(data);
	return G_SOURCE_REMOVE;
}

static void
forget(const char *address)
{
	g_timeout_add(500, forgotten, g_strdup(address));
}

const Backend demo = { start, discover, setpower, connect, disconnect, forget };
