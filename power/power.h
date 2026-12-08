/* The power panel's model: what devos-power draws, filled by a backend
 * (upower.c for the machine, demo.c for invented batteries). */
#include <time.h>

/* UPower's device states, by its numbers */
enum { BAT_UNKNOWN, BAT_CHARGING, BAT_DISCHARGING, BAT_EMPTY, BAT_FULL, BAT_PENDINGCHARGE, BAT_PENDINGDISCHARGE };

/* TLP's modes, in the order Omarchy lists power-profiles-daemon's */
enum { PROFILE_SAVER, PROFILE_BALANCED, PROFILE_PERFORMANCE, NPROFILES };

/* One hour of the last 24, as Omarchy's usageChart: the level at its end
 * (-1 unknown; measured 0 where it's only the line between two readings),
 * the change against the hour before, and how much of it was on external
 * power and with the screen on, in seconds. */
typedef struct {
	time_t start;
	double level, change, plugged, screen;
	int measured;
} Hour;

typedef struct {
	int present, onbattery, state;
	double percent;              /* 0 to 100 */
	double energy, full, design; /* Wh; 0 unknown */
	double rate;                 /* W, live; 0 unknown */
	double tofull, toempty;      /* UPower's own estimates, seconds */
	int cycles;                  /* -1 unknown */
	int profiles;                /* 0 without TLP */
	int profile;                 /* PROFILE_*, -1 unknown */
	int profilebusy;             /* a switch is running */
	char profileerror[128];
	Hour hours[24];              /* oldest first */
	double screen, used;         /* over the 24 hours: seconds, percent */
} Power;

typedef struct {
	int (*start)(void);          /* 0 if there's nothing to ask */
	void (*refresh)(void);       /* read again now */
	void (*setprofile)(int profile);
} Backend;

extern Power pw;
extern const Backend upower, demo;

/* the backends call this when anything in pw has changed */
void powerchanged(void);

/* shared by the backends: the 24 hours from a series of readings */
typedef struct {
	time_t at;
	double level;
	int state;
} Reading;
void hoursfrom(const Reading *r, int n, time_t now, int pluggednow, double levelnow);
void screenfrom(const char *path, time_t now, time_t boot);
