/* The Bluetooth panel's model: what devos-bluetooth draws, filled by a
 * backend (bluez.c for the machine, demo.c for invented devices). */
#define MAXBT 64

typedef struct {
	char address[18], name[128];
	int paired, connected;
	int battery;                 /* percent, -1 unknown */
	char passkey[64];            /* what the pairing agent asks to be typed on it */
} BtDev;

typedef struct {
	int adapter, powered, discovering;
	BtDev devs[MAXBT];
	int ndevs;
} Bt;

typedef struct {
	int (*start)(void);          /* 0 if BlueZ isn't there */
	void (*discover)(void);      /* scan while open; stops when the panel exits */
	void (*setpower)(int on);
	void (*connect)(const char *address);    /* pairs, trusts and connects a new one */
	void (*disconnect)(const char *address);
	void (*forget)(const char *address);
} Backend;

extern Bt bt;
extern const Backend bluez, demo;

/* the backends call these: anything changed; an action ended */
void btchanged(void);
void btdone(const char *address, const char *error);
