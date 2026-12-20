/* The audio panel's model: what sxn-audio draws, filled by a backend
 * (pulse.c for PipeWire through its PulseAudio server, demo.c for invented
 * devices). Volumes are 0 to 1 at 100%, a device's its loudest channel's; an
 * app's goes to 1.5. A balance runs from -1 (all left) to 1 (all right). */
#define MAXDEVS    16
#define MAXSTREAMS 16
#define MAXCARDS   8
#define MAXOPTS    16

/* a device's kind, for its glyph */
enum { DEV_SPEAKER, DEV_HEADPHONES, DEV_BLUETOOTH, DEV_DISPLAY, DEV_MIC, DEV_CAMERA };

/* the two sides of everything: the outputs (sinks) and the apps playing,
 * the inputs (sources) and the apps recording */
enum { OUT, IN };

/* a choice: one of a device's ports, or of a card's profiles */
typedef struct {
	char name[96], label[96];
	char hint[96];           /* a profile's: what it means, in words */
	int available;
	int sinks, sources;      /* a profile's: the devices it makes */
} Opt;

typedef struct {
	unsigned index;
	char name[128];
	Opt profiles[MAXOPTS];   /* best first; "off" left out */
	int nprofiles, profile;  /* the active one; -1 none (off) */
} Card;

typedef struct {
	unsigned index;
	char name[256], label[128];
	int kind;
	int card;                /* into au.cards; -1 for a virtual device */
	double volume, balance;  /* its own */
	int muted, stereo;       /* stereo: a left and a right, so a balance */
	Opt ports[MAXOPTS];
	int nports, port;        /* the active one; -1 none */
	char info[96];           /* its format: "SBC · 48 kHz · 16-bit · stereo" */
	int standin;             /* a Bluetooth device's input while its card is in a music mode:
	                          * WirePlumber's stand-in, recording nothing until a calls mode */
} Dev;

typedef struct {
	unsigned index;
	char label[128];         /* as the app names it */
	double volume, balance;
	int muted, stereo;
	int dev;                 /* the device it plays to or records from, into its list; -1 another */
	double peak;             /* its level, 0 to 1; -1 not measured */
} Stream;

typedef struct {
	int ready;
	Dev devs[2][MAXDEVS];    /* OUT the outputs, IN the inputs */
	int ndevs[2];
	int def[2];              /* the defaults, as indexes into devs; -1 none */
	double vol[2];           /* the default output's (its volume sink's) and input's */
	int muted[2];
	Stream apps[2][MAXSTREAMS]; /* OUT playing, IN recording */
	int napps[2];
	Card cards[MAXCARDS];
	int ncards;
	double peak[2];          /* the default output's and input's levels while open; -1 not measured */
} Audio;

typedef struct {
	int (*start)(void);      /* 0 if there's no sound server */
	void (*setvol)(int io, double v);       /* the default output's or input's */
	void (*setmute)(int io, int muted);
	void (*setdefault)(int io, int i);
	void (*setdevvol)(int io, int i, double v);
	void (*setdevmute)(int io, int i, int muted);
	void (*setdevbalance)(int io, int i, double b);
	void (*setport)(int io, int i, int port);
	void (*setprofile)(int card, int profile);
	void (*setappvol)(int io, int i, double v);
	void (*setappmute)(int io, int i, int muted);
	void (*setappbalance)(int io, int i, double b);
	void (*moveapp)(int io, int i, int dev); /* to another device of its side */
} Backend;

extern Audio au;
extern const Backend pulse, demo;
extern int levels;           /* measure the output's and the apps' levels (config.h's meters) */

/* the backends call these: the model changed; only a level moved */
void audiochanged(void);
void peakchanged(void);

/* shared: a device's friendly label, and the glyph kind from what's known */
void friendlylabel(char *label);
int devkind(int sink, const char *blob);

/* A profile's label and hint, in words: "High Fidelity Playback (A2DP
 * Sink, codec SBC-XQ)" is "Music · SBC-XQ", "Clearer; may stutter on a
 * weak signal". A codec's name as people write it: msbc is mSBC, aptx_hd
 * aptX HD. */
void profiletext(const char *name, const char *description, Opt *o);
void codecname(const char *raw, char *out, size_t size);

/* A playing app's label, and whether it is a player's: an app's name as its
 * media player gives it (Spotify's stream is only "audio-src"), and whether
 * it's the player sxn-media has active. players is the root's
 * _SXN_MEDIA, as libscionux reads it. */
void streamlabel(int i, const void *players, char *out, size_t size);
int streamactive(int i, const void *players);
