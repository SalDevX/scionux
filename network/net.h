/* What the network panel shows, and what it asks for. A backend fills Net in
 * (nm.c from NetworkManager, demo.c from invented networks for testing) and
 * calls netchanged() after; the panel only reads it and calls the actions. */

enum { KIND_NONE, KIND_WIFI, KIND_ETHERNET };
enum { REACH_UNKNOWN, REACH_FULL, REACH_PORTAL, REACH_LIMITED, REACH_NONE };
enum { SEC_OPEN, SEC_OWE, SEC_PSK, SEC_EAP };
enum { ACT_NONE, ACT_CONNECT, ACT_DISCONNECT, ACT_FORGET };

#define MAXNETS 64
#define PINGS   24 /* Omarchy's pingHistoryWindow */

typedef struct {
	char ssid[33 * 4];  /* as UTF-8; empty for a hidden network */
	int signal;         /* 0 to 100 */
	int security;       /* SEC_* */
	int known;          /* a saved profile */
	int connected;
} Wifi;

typedef struct {
	int nm;             /* NetworkManager answers */
	int station;        /* there is a Wi-Fi device */
	int wifion;
	int scanning;

	int kind;           /* KIND_*: what the default route goes through */
	char name[33 * 4];  /* the Wi-Fi network or the interface */
	int signal;         /* the connected network's, -1 if unknown */
	int reach;          /* REACH_* */
	int speed;          /* ethernet link speed in Mbit/s, 0 if unknown */

	/* the details grid; iface empty when nothing's connected */
	char iface[32], ip[64], gateway[64];
	int havestats;
	double rx, tx;               /* bytes so far */
	double rxrate, txrate;       /* bytes a second */
	double ping[PINGS];          /* ms, -1 lost; the newest last */
	int npings;

	/* the band: "2.4", "5" or "6"; selected may be "auto" */
	char band[8], bandsel[8], bands[3][8];
	int nbands;
	char pendingband[8];         /* asked for and not yet in place */

	char portaluri[256];         /* the page a portal redirects to its login */

	char dns[16];                /* DHCP, Cloudflare, Google, AliDNS or Custom */
	char pendingdns[16];

	Wifi nets[MAXNETS];
	int nnets;

	/* what the panel last asked to happen to a network, and how it went */
	int action;                  /* ACT_* */
	char actionssid[33 * 4];
	char failssid[33 * 4], failure[64];
	int reprompt;                /* the failure wants the passphrase again */
} Net;

extern Net net;

/* the panel's, called by a backend when Net has changed */
void netchanged(void);

/* a backend: demo.c's or nm.c's */
typedef struct {
	int (*start)(void);          /* 0 if it can't run */
	void (*open)(void);          /* the panel is showing: scan, start sampling */
	void (*connect)(const char *ssid, const char *identity, const char *passphrase);
	void (*disconnect)(const char *ssid);
	void (*forget)(const char *ssid);
	void (*setwifi)(int on);
	void (*setband)(const char *band);
	void (*setdns)(const char *provider);
	/* the connected network's saved secret for its QR code: cb gets the
	 * SSID, "WPA", "WEP" or "nopass", the password, whether it's hidden, or
	 * an error with the rest NULL */
	void (*secret)(void (*cb)(const char *ssid, const char *type, const char *password, int hidden,
	                          const char *error));
} Backend;

extern const Backend demo, nm;
