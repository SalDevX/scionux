/* The audio panel's model: what devos-audio draws, filled by a backend
 * (pulse.c for PipeWire through its PulseAudio server, demo.c for invented
 * devices). Volumes are 0 to 1 at 100%; a stream goes to 1.5. */
#define MAXDEVS    16
#define MAXSTREAMS 16

/* a device's kind, for its glyph (Model.js's sinkGlyph and sourceGlyph) */
enum { DEV_SPEAKER, DEV_HEADPHONES, DEV_BLUETOOTH, DEV_DISPLAY, DEV_MIC, DEV_CAMERA };

typedef struct {
	unsigned index;
	char name[256], label[128];
	int kind;
} Dev;

typedef struct {
	unsigned index;
	char label[128];         /* as the app names it (Model.js's rawStreamLabel) */
	double volume;
	int muted;
} Stream;

typedef struct {
	int ready;
	Dev sinks[MAXDEVS], sources[MAXDEVS];
	int nsinks, nsources;
	int sink, source;        /* the defaults, as indexes into the lists; -1 none */
	double outvol, invol;
	int outmuted, inmuted;
	Stream streams[MAXSTREAMS];
	int nstreams;
	double peak;             /* the input's level, 0 to 1, while open; -1 not measured */
} Audio;

typedef struct {
	int (*start)(void);      /* 0 if there's no sound server */
	void (*setoutvol)(double v);
	void (*setinvol)(double v);
	void (*setoutmute)(int muted);
	void (*setinmute)(int muted);
	void (*setsink)(int i);
	void (*setsource)(int i);
	void (*setstreamvol)(int i, double v);
	void (*setstreammute)(int i, int muted);
} Backend;

extern Audio au;
extern const Backend pulse, demo;

/* the backends call these: the model changed; only the level moved */
void audiochanged(void);
void peakchanged(void);

/* shared: Model.js's friendlyDeviceLabel, and the glyph kind from what's known */
void friendlylabel(char *label);
int devkind(int sink, const char *blob);

/* Model.js's streamLabel and streamRepresentsPlayer: an app's name as its
 * media player gives it (Spotify's stream is only "audio-src"), and whether
 * it's the player devos-media has active. players is the root's
 * _DEVOS_MEDIA, as libdevos reads it. */
void streamlabel(int i, const void *players, char *out, size_t size);
int streamactive(int i, const void *players);
