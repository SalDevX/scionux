/* devos-elsewhen's model, shared by the panel (devos-elsewhen.c), the
 * fetcher (fetch.c) and the sky (sky.c). model.c is Omarchy's Model.js. */

#include <glib.h>

#define MAXCITIES 32
#define MAXPEOPLE 12
#define MAXMATCHES 10

typedef struct {
	char label[96], id[64], region[96];
	int haspos;
	double lat, lon;
	int npeople;
	char people[MAXPEOPLE][48];
} City;

/* Settings, kept in ~/.config/devos/elsewhen.json. */
typedef struct {
	City cities[MAXCITIES];
	int ncities, seeded;     /* seeded: the list was ever written */
	int hour24;              /* -1 follows the locale */
	int utc;                 /* offsets as UTC±n rather than from here */
	char units;              /* 'C', 'F', or 0 to follow the locale */
	int hashere;             /* a chosen here, on its zone */
	City here;
} Settings;

extern Settings set;
extern char localzone[64];

/* One row, as Model.rowFor makes it. */
typedef struct {
	int ready;
	char abbr[16], time[16], meridiem[8], date[32], daylabel[24], relative[16];
	int offset;              /* minutes east of UTC */
	int hour, minute;
	double progress;         /* through the local day, 0 to 1 */
	int phase;               /* PH_* */
	int lit;
} Row;
enum { PH_NIGHT, PH_DAWN, PH_DAY, PH_DUSK };

/* A search match: a zone from the catalogue or a place from the geocoder. */
typedef struct {
	char label[96], id[64], region[96];
	int haspos;
	double lat, lon;
} Match;

/* model.c */
void settingsread(void);
void settingswrite(void);
void readlocalzone(void);
int zoneoffset(const char *id, gint64 ms, char *abbr, size_t size);
int localoffset(gint64 ms);
int use24(void);
char useunits(void);
void rowfor(const City *c, gint64 ms, Row *r);
void formattime(int hour, int minute, int h24, char *out, size_t size, char *mer, size_t msize);
void utcoffsetlabel(int minutes, char *out, size_t size);
void scrublabel(double minutes, char *out, size_t size);
double scrubdelta(double fraction, double citymin);
void cleanlabel(const char *in, char *out, size_t size);
void labelforzone(const char *id, char *out, size_t size);
void factskey(const City *c, char *out, size_t size);
City *heres(City *out);
void herecaption(gint64 ms, double scrub, char *out, size_t size);
int addcity(const char *id, const char *label, const Match *place);
void removecityat(int i);
void movecity(int from, int to);
void setpeople(int i, const char *text);
void peopletext(const City *c, char *out, size_t size);
int personhandle(const char *person, char *out, size_t size);
void seedfirstrun(void);
int hereafterpick(const Match *pick, char *zonechange, size_t size);
void sethere(const Match *pick);
int searchzones(const char *query, const char **catalogue, int ncatalogue, int skipexisting, Match *out, int max);
int mergeplaces(Match *offline, int noffline, const Match *places, int nplaces, int skipexisting, int max);
int placeoptions(const char *json, Match *out, int max);
const char *weatherglyph(int code);
void formattemp(double c, char units, char *out, size_t size);
void greeting(const char *zone, int hour, const char **text, const char **roman);
char *placequery(const char *text);

/* sky.c: Omarchy's GlobeModel.js and Sun.js */
typedef struct { double x, y; } Pt;
typedef struct {
	int kind;                /* SUN_NORMAL, SUN_MIDNIGHT (never sets), SUN_POLAR (never rises) */
	double rise, set;        /* minutes from local midnight, possibly outside the day */
} SunTimes;
enum { SUN_NORMAL, SUN_MIDNIGHT, SUN_POLAR };
#define AXIAL_TILT 23.44
gint64 localmidnight(gint64 ms, int offset);
void suntimes(double lat, double lon, gint64 ms, int offset, SunTimes *s);
int litspans(const SunTimes *s, double spans[][2]);
int litat(const SunTimes *s, double minutes);
double moonphase(gint64 ms);
int moonlit(double phase, double r, int steps, Pt *out);
int project(double lat, double lon, double spin, double r, Pt *p);
int visiblesegment(const double (*pts)[2], int n, double spin, double r, Pt *out, int *runs, int maxruns);
int clipring(const double *ring, int n, double spin, double r, Pt *out, int max);
double shortestturn(double from, double to);
int landload(const char *path);
extern double **land;
extern int *landn, nland;

/* fetch.c */
typedef struct {
	int haspos;
	double lat, lon;
	int hasweather;
	double c;
	int code;
} Facts;
typedef struct {
	char login[48], name[96], avatar[512];
} Profile;
void fetchinit(void (*changed)(void), int ttl);
void fetchfacts(void);
const Facts *factsfor(const City *c);
void fetchplaces(const char *query);
int placesfor(const char *query, Match *out, int max);
int placespending(const char *query);
void fetchprofiles(void);
const Profile *profilefor(const char *handle);
void fetchcatalogue(void);
const char **catalogue(int *n);
