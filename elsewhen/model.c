/* Omarchy's Model.js (shell/plugins/panels/elsewhen): the stored list, the
 * clocks, the labels, the list's editing rules, search and the first run.
 *
 * QML has no Intl, so Omarchy asks `date` for each zone's offset; here GLib's
 * time zones answer directly, for any instant, so a scrubbed time crossing a
 * DST change is right too. */
#include <ctype.h>
#include <json-glib/json-glib.h>
#include <langinfo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "elsewhen.h"
#include "greetings.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

Settings set = { .hour24 = -1 };
char localzone[64];

/* Places people think of that the tz database files under another city's zone. */
static const struct { const char *label, *id; } aliases[] = {
	{ "Miami", "America/New_York" }, { "Boca Raton", "America/New_York" }, { "Boston", "America/New_York" },
	{ "Philadelphia", "America/New_York" }, { "Washington DC", "America/New_York" },
	{ "Atlanta", "America/New_York" }, { "Orlando", "America/New_York" }, { "Tampa", "America/New_York" },
	{ "Charlotte", "America/New_York" }, { "Pittsburgh", "America/New_York" },
	{ "Cleveland", "America/New_York" },
	{ "Chicago", "America/Chicago" }, { "Austin", "America/Chicago" }, { "Dallas", "America/Chicago" },
	{ "Houston", "America/Chicago" }, { "San Antonio", "America/Chicago" }, { "Nashville", "America/Chicago" },
	{ "New Orleans", "America/Chicago" }, { "Minneapolis", "America/Chicago" },
	{ "Kansas City", "America/Chicago" }, { "St. Louis", "America/Chicago" }, { "Memphis", "America/Chicago" },
	{ "Salt Lake City", "America/Denver" }, { "Albuquerque", "America/Denver" },
	{ "Colorado Springs", "America/Denver" }, { "Boulder", "America/Denver" },
	{ "Tucson", "America/Phoenix" }, { "Scottsdale", "America/Phoenix" },
	{ "San Francisco", "America/Los_Angeles" }, { "San Diego", "America/Los_Angeles" },
	{ "San Jose", "America/Los_Angeles" }, { "Oakland", "America/Los_Angeles" },
	{ "Sacramento", "America/Los_Angeles" }, { "Seattle", "America/Los_Angeles" },
	{ "Portland", "America/Los_Angeles" }, { "Las Vegas", "America/Los_Angeles" },
	{ "Montreal", "America/Toronto" }, { "Ottawa", "America/Toronto" }, { "Calgary", "America/Edmonton" },
	{ "Victoria", "America/Vancouver" },
	{ "Rio de Janeiro", "America/Sao_Paulo" }, { "Brasilia", "America/Sao_Paulo" },
	{ "Guadalajara", "America/Mexico_City" },
	{ "Manchester", "Europe/London" }, { "Edinburgh", "Europe/London" }, { "Glasgow", "Europe/London" },
	{ "Birmingham", "Europe/London" }, { "Cambridge", "Europe/London" }, { "Oxford", "Europe/London" },
	{ "Munich", "Europe/Berlin" }, { "Frankfurt", "Europe/Berlin" }, { "Hamburg", "Europe/Berlin" },
	{ "Cologne", "Europe/Berlin" }, { "Lyon", "Europe/Paris" }, { "Marseille", "Europe/Paris" },
	{ "Nice", "Europe/Paris" }, { "Barcelona", "Europe/Madrid" }, { "Valencia", "Europe/Madrid" },
	{ "Seville", "Europe/Madrid" }, { "Milan", "Europe/Rome" }, { "Naples", "Europe/Rome" },
	{ "Florence", "Europe/Rome" }, { "Venice", "Europe/Rome" }, { "Turin", "Europe/Rome" },
	{ "Rotterdam", "Europe/Amsterdam" }, { "Geneva", "Europe/Zurich" }, { "Basel", "Europe/Zurich" },
	{ "Gothenburg", "Europe/Stockholm" }, { "Porto", "Europe/Lisbon" }, { "Krakow", "Europe/Warsaw" },
	{ "St Petersburg", "Europe/Moscow" },
	{ "Beijing", "Asia/Shanghai" }, { "Shenzhen", "Asia/Shanghai" }, { "Guangzhou", "Asia/Shanghai" },
	{ "Osaka", "Asia/Tokyo" }, { "Kyoto", "Asia/Tokyo" }, { "Yokohama", "Asia/Tokyo" },
	{ "Nagoya", "Asia/Tokyo" }, { "Busan", "Asia/Seoul" }, { "Mumbai", "Asia/Kolkata" },
	{ "Delhi", "Asia/Kolkata" }, { "New Delhi", "Asia/Kolkata" }, { "Bangalore", "Asia/Kolkata" },
	{ "Bengaluru", "Asia/Kolkata" }, { "Chennai", "Asia/Kolkata" }, { "Hyderabad", "Asia/Kolkata" },
	{ "Pune", "Asia/Kolkata" }, { "Abu Dhabi", "Asia/Dubai" }, { "Tel Aviv", "Asia/Jerusalem" },
	{ "Canberra", "Australia/Sydney" }, { "Cape Town", "Africa/Johannesburg" },
	{ "Durban", "Africa/Johannesburg" }, { "Alexandria", "Africa/Cairo" },
};

/* Home plus four well-known cities spread round the clock from it. Rank breaks ties. */
static const struct { const char *label, *id; int rank; } seeds[] = {
	{ "Honolulu", "Pacific/Honolulu", 3 }, { "Anchorage", "America/Anchorage", 3 },
	{ "Los Angeles", "America/Los_Angeles", 2 }, { "Vancouver", "America/Vancouver", 3 },
	{ "Mexico City", "America/Mexico_City", 3 }, { "Chicago", "America/Chicago", 3 },
	{ "New York", "America/New_York", 1 }, { "Sao Paulo", "America/Sao_Paulo", 2 },
	{ "Buenos Aires", "America/Argentina/Buenos_Aires", 3 }, { "Reykjavik", "Atlantic/Reykjavik", 3 },
	{ "London", "Europe/London", 1 }, { "Lisbon", "Europe/Lisbon", 3 }, { "Paris", "Europe/Paris", 1 },
	{ "Berlin", "Europe/Berlin", 3 }, { "Madrid", "Europe/Madrid", 3 }, { "Rome", "Europe/Rome", 3 },
	{ "Cairo", "Africa/Cairo", 3 }, { "Johannesburg", "Africa/Johannesburg", 3 },
	{ "Istanbul", "Europe/Istanbul", 3 }, { "Moscow", "Europe/Moscow", 3 }, { "Nairobi", "Africa/Nairobi", 3 },
	{ "Dubai", "Asia/Dubai", 2 }, { "Karachi", "Asia/Karachi", 3 }, { "Delhi", "Asia/Kolkata", 2 },
	{ "Bangkok", "Asia/Bangkok", 3 }, { "Jakarta", "Asia/Jakarta", 3 }, { "Singapore", "Asia/Singapore", 2 },
	{ "Hong Kong", "Asia/Hong_Kong", 2 }, { "Shanghai", "Asia/Shanghai", 2 }, { "Perth", "Australia/Perth", 3 },
	{ "Seoul", "Asia/Seoul", 3 }, { "Tokyo", "Asia/Tokyo", 1 }, { "Sydney", "Australia/Sydney", 2 },
	{ "Auckland", "Pacific/Auckland", 3 },
};

/* ------------------------------------------------------------- the names */

/* In place, as JavaScript's toLowerCase. */
static char *
lowercase(char *s)
{
	char *low = g_utf8_strdown(s, -1);

	if (strlen(low) <= strlen(s))
		strcpy(s, low);
	g_free(low);
	return s;
}

static int
validzone(const char *id)
{
	const char *p;

	if (!id || !*id)
		return 0;
	for (p = id; *p; p++)
		if (!isalnum((unsigned char)*p) && !strchr("_+-/", *p))
			return 0;
	return 1;
}

/* Labels may not carry the old list's delimiters. */
void
cleanlabel(const char *in, char *out, size_t size)
{
	size_t n = 0;
	int space = 0;

	for (; in && *in && n + 1 < size; in++) {
		int c = (unsigned char)*in;

		if (c == ',' || c == '|' || isspace(c)) {
			space = n > 0;
			continue;
		}
		if (space && n + 2 < size)
			out[n++] = ' ';
		space = 0;
		out[n++] = (char)c;
	}
	out[n] = '\0';
}

/* A region keeps its commas ("Maine, US"): only the spaces are tidied. */
static void
cleanregion(const char *in, char *out, size_t size)
{
	char *s = g_strdup(in ? in : ""), **words = g_strsplit_set(g_strstrip(s), " \t\n\r", -1), **w;
	size_t n = 0;

	*out = '\0';
	for (w = words; *w; w++) {
		if (!**w)
			continue;
		if (n++)
			g_strlcat(out, " ", size);
		g_strlcat(out, *w, size);
	}
	g_strfreev(words);
	g_free(s);
}

void
labelforzone(const char *id, char *out, size_t size)
{
	const char *slash = strrchr(id, '/');
	char *p;

	snprintf(out, size, "%s", slash ? slash + 1 : id);
	for (p = out; *p; p++)
		if (*p == '_')
			*p = ' ';
}

void
factskey(const City *c, char *out, size_t size)
{
	snprintf(out, size, "%s|%s", c->label, c->id);
}

static int
hasentry(const char *id, const char *label)
{
	int i;

	for (i = 0; i < set.ncities; i++)
		if (!strcmp(set.cities[i].id, id) && !strcmp(set.cities[i].label, label))
			return 1;
	return 0;
}

static int
indexofzone(const char *label, const char *id)
{
	int i;

	for (i = 0; i < set.ncities; i++)
		if (!strcmp(set.cities[i].label, label) && !strcmp(set.cities[i].id, id))
			return i;
	return -1;
}

/* Within about a kilometre: the same place, whichever list it came from. */
static int
nearplace(int ap, double alat, double alon, int bp, double blat, double blon)
{
	return ap && bp && fabs(alat - blat) < 0.01 && fabs(alon - blon) < 0.01;
}

/* ------------------------------------------------------------ the people */

static int
githubhandle(const char *h)
{
	size_t n = strlen(h), i;

	if (n < 1 || n > 39 || !isalnum((unsigned char)h[0]))
		return 0;
	for (i = 1; i < n; i++)
		if (!isalnum((unsigned char)h[i]) && h[i] != '-')
			return 0;
	return 1;
}

int
personhandle(const char *person, char *out, size_t size)
{
	size_t i;

	if (person[0] != '@' || !githubhandle(person + 1))
		return 0;
	for (i = 0; person[i + 1] && i + 1 < size; i++)
		out[i] = (char)tolower((unsigned char)person[i + 1]);
	out[i] = '\0';
	return 1;
}

/* "Emir, @sarahdev" -> the people: trimmed, without repeats, and a handle
 * GitHub couldn't have kept as a plain name. */
static int
parsepeople(const char *text, char people[][48])
{
	char **parts = g_strsplit(text ? text : "", ",", -1), name[48], *low;
	GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	int n = 0, i;

	for (i = 0; parts[i] && n < MAXPEOPLE; i++) {
		cleanlabel(parts[i], name, sizeof name);
		if (name[0] == '@') {
			char handle[48];

			cleanlabel(name + 1, handle, sizeof handle);
			name[0] = '@';
			g_strlcpy(name + !!githubhandle(handle), handle, sizeof name - 1);
		}
		if (!*name)
			continue;
		low = g_utf8_strdown(name, -1);
		if (g_hash_table_contains(seen, low)) {
			g_free(low);
			continue;
		}
		g_hash_table_add(seen, low);
		snprintf(people[n++], 48, "%s", name);
	}
	g_hash_table_destroy(seen);
	g_strfreev(parts);
	return n;
}

void
peopletext(const City *c, char *out, size_t size)
{
	int i;

	*out = '\0';
	for (i = 0; i < c->npeople; i++) {
		if (i)
			g_strlcat(out, ", ", size);
		g_strlcat(out, c->people[i], size);
	}
}

void
setpeople(int i, const char *text)
{
	if (i < 0 || i >= set.ncities)
		return;
	set.cities[i].npeople = parsepeople(text, set.cities[i].people);
	settingswrite();
}

/* -------------------------------------------------------------- settings */

static char *
settingspath(void)
{
	return g_build_filename(g_get_user_config_dir(), "devos", "elsewhen.json", NULL);
}

static void
readplace(JsonObject *o, City *c)
{
	JsonNode *lat = json_object_get_member(o, "lat"), *lon = json_object_get_member(o, "lon");
	const char *region = json_object_get_string_member_with_default(o, "region", "");

	if (lat && lon && JSON_NODE_HOLDS_VALUE(lat) && JSON_NODE_HOLDS_VALUE(lon)) {
		double a = json_node_get_double(lat), b = json_node_get_double(lon);

		if (fabs(a) <= 90 && fabs(b) <= 180)
			c->haspos = 1, c->lat = a, c->lon = b;
	}
	cleanregion(region, c->region, sizeof c->region);
}

static int
readcity(JsonObject *o, City *c)
{
	const char *zone = json_object_get_string_member_with_default(o, "zone", "");
	char name[96];

	memset(c, 0, sizeof *c);
	if (!validzone(zone) || strlen(zone) >= sizeof c->id)
		return 0;
	snprintf(c->id, sizeof c->id, "%s", zone);
	cleanlabel(json_object_get_string_member_with_default(o, "name", ""), name, sizeof name);
	if (*name)
		snprintf(c->label, sizeof c->label, "%s", name);
	else
		labelforzone(zone, c->label, sizeof c->label);
	readplace(o, c);
	if (json_object_has_member(o, "people")) {
		JsonArray *a = json_object_get_array_member(o, "people");
		GString *s = g_string_new(NULL);
		guint i;

		for (i = 0; a && i < json_array_get_length(a); i++) {
			const char *p = json_array_get_string_element(a, i);
			char *flat = g_strdelimit(g_strdup(p ? p : ""), ",", ' ');

			g_string_append_printf(s, "%s%s", i ? "," : "", flat);
			g_free(flat);
		}
		c->npeople = parsepeople(s->str, c->people);
		g_string_free(s, TRUE);
	}
	return 1;
}

void
settingsread(void)
{
	char *path = settingspath();
	JsonParser *p = json_parser_new();
	JsonObject *o;

	memset(&set, 0, sizeof set);
	set.hour24 = -1;
	if (json_parser_load_from_file(p, path, NULL) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p))) {
		o = json_node_get_object(json_parser_get_root(p));
		if (json_object_has_member(o, "cities")) {
			JsonArray *a = json_object_get_array_member(o, "cities");
			guint i;

			set.seeded = 1;
			for (i = 0; a && i < json_array_get_length(a) && set.ncities < MAXCITIES; i++) {
				JsonNode *n = json_array_get_element(a, i);

				if (JSON_NODE_HOLDS_OBJECT(n) && readcity(json_node_get_object(n), &set.cities[set.ncities]))
					set.ncities++;
			}
		}
		if (json_object_has_member(o, "hour24"))
			set.hour24 = json_object_get_boolean_member(o, "hour24");
		set.utc = !strcmp(json_object_get_string_member_with_default(o, "offsetMode", "home"), "utc");
		{
			const char *u = json_object_get_string_member_with_default(o, "units", "");

			set.units = (*u == 'C' || *u == 'c') ? 'C' : (*u == 'F' || *u == 'f') ? 'F' : 0;
		}
		if (json_object_has_member(o, "here") && JSON_NODE_HOLDS_OBJECT(json_object_get_member(o, "here")))
			set.hashere = readcity(json_object_get_object_member(o, "here"), &set.here);
	}
	g_object_unref(p);
	g_free(path);
}

static void
writeplace(JsonBuilder *b, const City *c, int people)
{
	int i;

	json_builder_begin_object(b);
	json_builder_set_member_name(b, "name");
	json_builder_add_string_value(b, c->label);
	json_builder_set_member_name(b, "zone");
	json_builder_add_string_value(b, c->id);
	if (c->haspos) {
		json_builder_set_member_name(b, "lat");
		json_builder_add_double_value(b, c->lat);
		json_builder_set_member_name(b, "lon");
		json_builder_add_double_value(b, c->lon);
	}
	if (*c->region) {
		json_builder_set_member_name(b, "region");
		json_builder_add_string_value(b, c->region);
	}
	if (people && c->npeople) {
		json_builder_set_member_name(b, "people");
		json_builder_begin_array(b);
		for (i = 0; i < c->npeople; i++)
			json_builder_add_string_value(b, c->people[i]);
		json_builder_end_array(b);
	}
	json_builder_end_object(b);
}

void
settingswrite(void)
{
	char *path = settingspath(), *dir = g_path_get_dirname(path), *text;
	JsonBuilder *b = json_builder_new();
	JsonGenerator *g = json_generator_new();
	JsonNode *root;
	int i;

	json_builder_begin_object(b);
	json_builder_set_member_name(b, "cities");
	json_builder_begin_array(b);
	for (i = 0; i < set.ncities; i++)
		writeplace(b, &set.cities[i], 1);
	json_builder_end_array(b);
	if (set.hour24 >= 0) {
		json_builder_set_member_name(b, "hour24");
		json_builder_add_boolean_value(b, set.hour24);
	}
	json_builder_set_member_name(b, "offsetMode");
	json_builder_add_string_value(b, set.utc ? "utc" : "home");
	if (set.units) {
		char u[2] = { set.units, 0 };

		json_builder_set_member_name(b, "units");
		json_builder_add_string_value(b, u);
	}
	if (set.hashere) {
		json_builder_set_member_name(b, "here");
		writeplace(b, &set.here, 0);
	}
	json_builder_end_object(b);
	root = json_builder_get_root(b);
	json_generator_set_root(g, root);
	json_generator_set_pretty(g, TRUE);
	text = json_generator_to_data(g, NULL);
	g_mkdir_with_parents(dir, 0755);
	g_file_set_contents(path, text, -1, NULL);
	set.seeded = 1;
	g_free(text);
	json_node_unref(root);
	g_object_unref(g);
	g_object_unref(b);
	g_free(dir);
	g_free(path);
}

/* ---------------------------------------------------------------- clocks */

/* The machine's zone: TZ when it names one, as the C library's clocks
 * follow it, else where /etc/localtime points (timedatectl's answer). */
void
readlocalzone(void)
{
	const char *tz = getenv("TZ");
	char buf[512], *z;
	ssize_t n;

	*localzone = '\0';
	if (tz && *tz == ':')
		tz++;
	if (tz && validzone(tz) && strchr(tz, '/') && strlen(tz) < sizeof localzone) {
		snprintf(localzone, sizeof localzone, "%s", tz);
		return;
	}
	n = readlink("/etc/localtime", buf, sizeof buf - 1);
	if (n <= 0)
		return;
	buf[n] = '\0';
	if ((z = strstr(buf, "zoneinfo/")))
		snprintf(localzone, sizeof localzone, "%s", z + 9);
}

static GTimeZone *
zonenamed(const char *id)
{
	static GHashTable *zones;
	GTimeZone *tz;

	if (!zones)
		zones = g_hash_table_new(g_str_hash, g_str_equal);
	if (g_hash_table_lookup_extended(zones, id, NULL, (gpointer *)&tz))
		return tz;
	tz = validzone(id) ? g_time_zone_new_identifier(id) : NULL;
	g_hash_table_insert(zones, g_strdup(id), tz);
	return tz;
}

/* Minutes east of UTC at ms, and the zone's abbreviation then; INT_MIN for a
 * zone GLib doesn't know. */
int
zoneoffset(const char *id, gint64 ms, char *abbr, size_t size)
{
	GTimeZone *tz = zonenamed(id);
	gint64 secs = ms / 1000;
	int i;

	if (!tz)
		return G_MININT;
	i = g_time_zone_find_interval(tz, G_TIME_TYPE_UNIVERSAL, secs);
	if (abbr)
		snprintf(abbr, size, "%s", i >= 0 ? g_time_zone_get_abbreviation(tz, i) : "");
	return i >= 0 ? g_time_zone_get_offset(tz, i) / 60 : G_MININT;
}

int
localoffset(gint64 ms)
{
	time_t t = (time_t)(ms / 1000);
	struct tm tm;

	localtime_r(&t, &tm);
	return (int)(tm.tm_gmtoff / 60);
}

/* Only a 12-hour pattern has an AM/PM designator. */
int
use24(void)
{
	const char *f = nl_langinfo(T_FMT);

	if (set.hour24 >= 0)
		return set.hour24;
	for (; *f; f++)
		if (*f == '%' && f[1] && strchr("pPrIl", f[1]))
			return 0;
	return 1;
}

/* Only the US measurement system means Fahrenheit. */
char
useunits(void)
{
	if (set.units)
		return set.units;
	return nl_langinfo(_NL_MEASUREMENT_MEASUREMENT)[0] == 2 ? 'F' : 'C';
}

void
formattime(int hour, int minute, int h24, char *out, size_t size, char *mer, size_t msize)
{
	const char *am = nl_langinfo(AM_STR), *pm = nl_langinfo(PM_STR);

	if (h24) {
		snprintf(out, size, "%02d:%02d", hour, minute);
		if (mer)
			*mer = '\0';
		return;
	}
	snprintf(out, size, "%d:%02d", hour % 12 ? hour % 12 : 12, minute);
	if (mer)
		snprintf(mer, msize, "%s", hour < 12 ? (*am ? am : "AM") : (*pm ? pm : "PM"));
}

static void
parts(gint64 ms, int offset, struct tm *tm)
{
	time_t t = (time_t)(ms / 1000 + (gint64)offset * 60);

	if (ms < 0 && ms % 1000)
		t--;
	gmtime_r(&t, tm);
}

static long
civil(const struct tm *tm)
{
	return (long)tm->tm_year * 400 + tm->tm_yday; /* only compared within a day or two */
}

void
rowfor(const City *c, gint64 ms, Row *r)
{
	struct tm z, here;
	int delta, h24 = use24(), diff;

	memset(r, 0, sizeof *r);
	r->offset = zoneoffset(c->id, ms, r->abbr, sizeof r->abbr);
	if (r->offset == G_MININT)
		return;
	r->ready = 1;
	parts(ms, r->offset, &z);
	parts(ms, localoffset(ms), &here);
	r->hour = z.tm_hour, r->minute = z.tm_min;
	formattime(z.tm_hour, z.tm_min, h24, r->time, sizeof r->time, r->meridiem, sizeof r->meridiem);
	strftime(r->date, sizeof r->date, "%a %b %-d", &z);
	delta = z.tm_year != here.tm_year ? (z.tm_year > here.tm_year ? 1 : -1) : (int)(civil(&z) - civil(&here));
	if (delta == 1)
		snprintf(r->daylabel, sizeof r->daylabel, "Tomorrow");
	else if (delta == -1)
		snprintf(r->daylabel, sizeof r->daylabel, "Yesterday");
	else if (delta)
		snprintf(r->daylabel, sizeof r->daylabel, "%+d day%s", delta, abs(delta) == 1 ? "" : "s");
	r->progress = (z.tm_hour * 60 + z.tm_min) / 1440.0;
	r->phase = z.tm_hour < 6 || z.tm_hour >= 20 ? PH_NIGHT : z.tm_hour < 8 ? PH_DAWN : z.tm_hour < 17 ? PH_DAY
	         : PH_DUSK;
	r->lit = r->progress >= 6 / 24.0 && r->progress < 18 / 24.0;
	diff = r->offset - localoffset(ms);
	if (diff)
		snprintf(r->relative, sizeof r->relative, "%s%gh", diff > 0 ? "+" : "", round(diff / 6.0) / 10);
}

/* "UTC+2", "UTC-3:30", "UTC". */
void
utcoffsetlabel(int minutes, char *out, size_t size)
{
	int a = abs(minutes);

	if (!minutes)
		snprintf(out, size, "UTC");
	else if (a % 60)
		snprintf(out, size, "UTC%c%d:%02d", minutes < 0 ? '-' : '+', a / 60, a % 60);
	else
		snprintf(out, size, "UTC%c%d", minutes < 0 ? '-' : '+', a / 60);
}

/* "+3h", "-45m", "+1d 2h", "" for now. */
void
scrublabel(double minutes, char *out, size_t size)
{
	long m = lround(minutes), a = labs(m);
	long d = a / 1440, h = a % 1440 / 60, rem = a % 60;
	char buf[48] = "";

	*out = '\0';
	if (!m)
		return;
	if (d)
		snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " %ldd", d);
	if (h)
		snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " %ldh", h);
	if (rem)
		snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " %ldm", rem);
	snprintf(out, size, "%c%s", m > 0 ? '+' : '-', buf + 1);
}

/* The nearest occurrence of the local time under the pointer, in (-720, 720]. */
double
scrubdelta(double fraction, double citymin)
{
	double delta = fmax(0, fmin(1, fraction)) * 1440 - citymin;

	while (delta > 720)
		delta -= 1440;
	while (delta <= -720)
		delta += 1440;
	return delta;
}

/* ----------------------------------------------------------------- here */

/* Where here is: the chosen place while the machine is still on its zone,
 * else the zone's own city. NULL until the zone is known. */
City *
heres(City *out)
{
	if (!*localzone)
		return NULL;
	if (set.hashere && !strcmp(set.here.id, localzone)) {
		*out = set.here;
		return out;
	}
	memset(out, 0, sizeof *out);
	snprintf(out->id, sizeof out->id, "%s", localzone);
	labelforzone(localzone, out->label, sizeof out->label);
	return out;
}

/* No full stop: a period hanging off the arc reads as a speck. */
void
herecaption(gint64 ms, double scrub, char *out, size_t size)
{
	char time[16], mer[8], shift[48];
	City here;
	time_t t = (time_t)(ms / 1000);
	struct tm tm;

	localtime_r(&t, &tm);
	formattime(tm.tm_hour, tm.tm_min, use24(), time, sizeof time, mer, sizeof mer);
	if (*mer)
		g_strlcat(time, " ", sizeof time), g_strlcat(time, mer, sizeof time);
	if (heres(&here))
		snprintf(out, size, "It's %s here in %s", time, here.label);
	else
		snprintf(out, size, "It's %s here", time);
	scrublabel(scrub, shift, sizeof shift);
	if (*shift)
		g_strlcat(out, "  ", size), g_strlcat(out, shift, size);
}

/* Picking a place as here. On this machine's zone, the row that stood for the
 * old here is renamed to the new one, keeping its place and people; returns 0.
 * A place on another zone moves the machine's clock: its zone goes in
 * zonechange and 1 comes back, and herepicked() finishes once the clock has
 * moved. -1 when it isn't a place. */
static Match pending;

static void
applyhere(const Match *pick, int samezone)
{
	char name[96], bare[96];
	City old;
	int had = heres(&old) != NULL;

	cleanlabel(pick->label, name, sizeof name);
	labelforzone(pick->id, bare, sizeof bare);
	if (samezone && had) {
		int at = indexofzone(old.label, pick->id);

		if (at >= 0 && (!strcmp(name, old.label) || !hasentry(pick->id, name))) {
			City *c = &set.cities[at];

			snprintf(c->label, sizeof c->label, "%s", name);
			c->haspos = pick->haspos, c->lat = pick->lat, c->lon = pick->lon;
			snprintf(c->region, sizeof c->region, "%s", pick->region);
		}
	}
	if (!strcmp(name, bare) && !pick->haspos) {
		set.hashere = 0;
	} else {
		memset(&set.here, 0, sizeof set.here);
		snprintf(set.here.label, sizeof set.here.label, "%s", name);
		snprintf(set.here.id, sizeof set.here.id, "%s", pick->id);
		set.here.haspos = pick->haspos, set.here.lat = pick->lat, set.here.lon = pick->lon;
		snprintf(set.here.region, sizeof set.here.region, "%s", pick->region);
		set.hashere = 1;
	}
	settingswrite();
}

int
hereafterpick(const Match *pick, char *zonechange, size_t size)
{
	char name[96];

	cleanlabel(pick->label, name, sizeof name);
	if (!*localzone || !validzone(pick->id) || !*name)
		return -1;
	if (strcmp(pick->id, localzone)) {
		pending = *pick;
		snprintf(zonechange, size, "%s", pick->id);
		return 1;
	}
	applyhere(pick, 1);
	return 0;
}

/* The clock moved to the pending pick's zone. */
void
sethere(const Match *pick)
{
	snprintf(localzone, sizeof localzone, "%s", (pick ? pick : &pending)->id);
	applyhere(pick ? pick : &pending, 0);
}

/* --------------------------------------------------------------- editing */

static void
regionalname(const char *name, const char *region, char *out, size_t size)
{
	char first[192], *comma;

	snprintf(first, sizeof first, "%s", region);
	if ((comma = strchr(first, ',')))
		*comma = '\0';
	cleanlabel(first, first, sizeof first);
	if (*first) {
		char *s = g_strdup_printf("%s (%s)", name, first);

		g_strlcpy(out, s, size);
		g_free(s);
	} else {
		g_strlcpy(out, name, size);
	}
}

/* Returns whether the list changed. A second town with a name and zone
 * already on the list is a different place when the coordinates say so, and
 * is named with its region to tell them apart. */
int
addcity(const char *id, const char *label, const Match *place)
{
	City row = { 0 };
	int at;

	if (!validzone(id) || set.ncities >= MAXCITIES)
		return 0;
	cleanlabel(label, row.label, sizeof row.label);
	if (!*row.label)
		labelforzone(id, row.label, sizeof row.label);
	snprintf(row.id, sizeof row.id, "%s", id);
	if (place && place->haspos)
		row.haspos = 1, row.lat = place->lat, row.lon = place->lon;
	if (place)
		cleanregion(place->region, row.region, sizeof row.region);
	if ((at = indexofzone(row.label, id)) >= 0) {
		City *c = &set.cities[at];
		char named[96];

		if (!row.haspos || !c->haspos || nearplace(1, c->lat, c->lon, 1, row.lat, row.lon))
			return 0;
		regionalname(row.label, row.region, named, sizeof named);
		if (!strcmp(named, row.label) || hasentry(id, named))
			return 0;
		snprintf(row.label, sizeof row.label, "%s", named);
	}
	set.cities[set.ncities++] = row;
	settingswrite();
	return 1;
}

/* The last city stays, so there is always one clock. */
void
removecityat(int i)
{
	if (set.ncities <= 1 || i < 0 || i >= set.ncities)
		return;
	memmove(&set.cities[i], &set.cities[i + 1], (set.ncities - i - 1) * sizeof(City));
	set.ncities--;
	settingswrite();
}

void
movecity(int from, int to)
{
	City c;

	if (from == to || from < 0 || to < 0 || from >= set.ncities || to >= set.ncities)
		return;
	c = set.cities[from];
	if (from < to)
		memmove(&set.cities[from], &set.cities[from + 1], (to - from) * sizeof(City));
	else
		memmove(&set.cities[to + 1], &set.cities[to], (from - to) * sizeof(City));
	set.cities[to] = c;
	settingswrite();
}

/* ------------------------------------------------------------- first run */

static int
eastof(int off, int home)
{
	int d = (off - home) % 1440;

	return d < 0 ? d + 1440 : d;
}

static int
dialdistance(int a, int b)
{
	int d = abs(a - b) % 1440;

	return d < 1440 - d ? d : 1440 - d;
}

typedef struct { int seed, east; } Pick;

static int
pickat(const City *home, int homeoff, gint64 now, int count, int gap, Pick *picked)
{
	char low[96], seedlow[96];
	int n = 0, r, j, k;

	snprintf(low, sizeof low, "%s", home->label);
	lowercase(low);
	for (r = 1; r <= 3; r++) {
		for (j = 0; j < (int)LENGTH(seeds) && n < count; j++) {
			int off, east, clash = 0;

			if (seeds[j].rank != r || !strcmp(seeds[j].id, home->id))
				continue;
			snprintf(seedlow, sizeof seedlow, "%s", seeds[j].label);
			if (!strcmp(lowercase(seedlow), low))
				continue;
			if ((off = zoneoffset(seeds[j].id, now, NULL, 0)) == G_MININT)
				continue;
			east = eastof(off, homeoff);
			if ((east < 1440 - east ? east : 1440 - east) < gap)
				continue;
			for (k = 0; k < n && !clash; k++)
				clash = dialdistance(picked[k].east, east) < gap;
			if (!clash)
				picked[n++] = (Pick){ j, east };
		}
	}
	return n;
}

static int
byeast(const void *a, const void *b)
{
	return ((const Pick *)a)->east - ((const Pick *)b)->east;
}

/* The local city plus four places spread round the clock from it: the gap
 * relaxes where half the world sits within a couple of hours of home. Without
 * a zone, Omarchy's three defaults. */
void
seedfirstrun(void)
{
	static const int gaps[] = { 180, 120, 60 };
	gint64 now = g_get_real_time() / 1000;
	City home;
	Pick picked[4];
	int n = 0, g, i, homeoff;

	if (set.seeded || set.ncities)
		return;
	if (!heres(&home) || (homeoff = zoneoffset(home.id, now, NULL, 0)) == G_MININT) {
		addcity("America/Los_Angeles", "Los Angeles", NULL);
		addcity("Europe/Paris", "Paris", NULL);
		addcity("Asia/Tokyo", "Tokyo", NULL);
		return;
	}
	for (g = 0; g < (int)LENGTH(gaps) && n < 4; g++)
		n = pickat(&home, homeoff, now, 4, gaps[g], picked);
	qsort(picked, n, sizeof *picked, byeast);
	home.npeople = 0;
	set.cities[set.ncities++] = home;
	for (i = 0; i < n; i++) {
		City *c = &set.cities[set.ncities++];

		memset(c, 0, sizeof *c);
		snprintf(c->label, sizeof c->label, "%s", seeds[picked[i].seed].label);
		snprintf(c->id, sizeof c->id, "%s", seeds[picked[i].seed].id);
	}
	settingswrite();
}

/* ---------------------------------------------------------------- search */

typedef struct {
	char label[96], id[64], low[96], idlow[64];
} Option;

static Option *options;
static int noptions;

static int
bylabel(const void *a, const void *b)
{
	return strcmp(((const Option *)a)->label, ((const Option *)b)->label);
}

/* timedatectl's zones, each by its city, plus the aliases; sorted by name. */
static void
buildoptions(const char **cat, int n)
{
	GHashTable *seen;
	int i;

	if (options || !n)
		return;
	seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	options = g_new0(Option, n + LENGTH(aliases));
	for (i = 0; i < n + (int)LENGTH(aliases); i++) {
		Option *o = &options[noptions];
		const char *id = i < n ? cat[i] : aliases[i - n].id;
		char *key;

		if (!strchr(id, '/') || strlen(id) >= sizeof o->id)
			continue;
		if (i < n)
			labelforzone(id, o->label, sizeof o->label);
		else
			snprintf(o->label, sizeof o->label, "%s", aliases[i - n].label);
		snprintf(o->id, sizeof o->id, "%s", id);
		key = g_strdup_printf("%s|%s", o->label, id);
		if (g_hash_table_contains(seen, key)) {
			g_free(key);
			continue;
		}
		g_hash_table_add(seen, key);
		snprintf(o->low, sizeof o->low, "%s", o->label);
		lowercase(o->low);
		snprintf(o->idlow, sizeof o->idlow, "%s", id);
		lowercase(o->idlow);
		noptions++;
	}
	g_hash_table_destroy(seen);
	qsort(options, noptions, sizeof *options, bylabel);
}

/* The catalogue's matches, city-name prefixes first; the list's own entries
 * left out when skipexisting. */
int
searchzones(const char *query, const char **cat, int ncat, int skipexisting, Match *out, int max)
{
	char q[96];
	Match contains[MAXMATCHES];
	int n = 0, nc = 0, i;

	buildoptions(cat, ncat);
	cleanlabel(query, q, sizeof q);
	lowercase(q);
	for (i = 0; i < noptions && n < max; i++) {
		Option *o = &options[i];
		Match *m;

		if (skipexisting && hasentry(o->id, o->label))
			continue;
		if (!*q || g_str_has_prefix(o->low, q))
			m = &out[n++];
		else if (nc < max && (strstr(o->low, q) || strstr(o->idlow, q)))
			m = &contains[nc++];
		else
			continue;
		memset(m, 0, sizeof *m);
		snprintf(m->label, sizeof m->label, "%s", o->label);
		snprintf(m->id, sizeof m->id, "%s", o->id);
	}
	for (i = 0; i < nc && n < max; i++)
		out[n++] = contains[i];
	return n;
}

/* The offline matches first, so three letters and Return still pick what
 * they did; then the geocoder's places. A place whose name and zone match an
 * offline city lends it its region and coordinates rather than being listed
 * twice; another town of that name and zone is a place of its own. A place
 * already on the list is left out. offline has room for max. */
int
mergeplaces(Match *offline, int n, const Match *places, int np, int skipexisting, int max)
{
	int noffline = n, i, j, k;

	for (i = 0; i < np && n < max; i++) {
		const Match *p = &places[i];
		int tracked = 0, twin = -1;

		for (k = 0; skipexisting && k < set.ncities && !tracked; k++) {
			City *c = &set.cities[k];

			tracked = !strcmp(c->id, p->id) && (nearplace(c->haspos, c->lat, c->lon, 1, p->lat, p->lon)
			          || (!c->haspos && !g_ascii_strcasecmp(c->label, p->label)));
		}
		if (tracked)
			continue;
		for (j = 0; j < noffline && twin < 0; j++)
			if (!strcmp(offline[j].id, p->id) && !g_utf8_collate(offline[j].label, p->label))
				twin = j;
		if (twin >= 0 && !offline[twin].haspos) {
			offline[twin].haspos = 1, offline[twin].lat = p->lat, offline[twin].lon = p->lon;
			snprintf(offline[twin].region, sizeof offline[twin].region, "%s", p->region);
		} else if (twin < 0 || !nearplace(1, offline[twin].lat, offline[twin].lon, 1, p->lat, p->lon)) {
			offline[n++] = *p;
		}
	}
	return n;
}

/* The query a place search runs for, or NULL when too short to be worth one. */
char *
placequery(const char *text)
{
	char q[96];

	cleanlabel(text, q, sizeof q);
	if (g_utf8_strlen(q, -1) < 3)
		return NULL;
	return g_utf8_strdown(q, -1);
}

/* Open-Meteo's geocoder answer -> places: a name, a zone it keeps, where it
 * is, and the region that tells Portland, Oregon from Portland, Maine. Only
 * as many as were asked for. */
int
placeoptions(const char *json, Match *out, int max)
{
	JsonParser *p = json_parser_new();
	JsonArray *a;
	GHashTable *seen;
	int n = 0;
	guint i;

	if (!json_parser_load_from_data(p, json, -1, NULL) || !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p))
	    || !json_object_has_member(json_node_get_object(json_parser_get_root(p)), "results")) {
		g_object_unref(p);
		return 0;
	}
	a = json_object_get_array_member(json_node_get_object(json_parser_get_root(p)), "results");
	seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (i = 0; a && i < json_array_get_length(a) && i < 10 && n < max; i++) {
		JsonNode *node = json_array_get_element(a, i);
		JsonObject *r;
		Match *m = &out[n];
		const char *zone, *admin, *cc;
		char name[96], adm[96], *key;

		if (!JSON_NODE_HOLDS_OBJECT(node))
			continue;
		r = json_node_get_object(node);
		zone = json_object_get_string_member_with_default(r, "timezone", "");
		cleanlabel(json_object_get_string_member_with_default(r, "name", ""), name, sizeof name);
		if (!*name || !validzone(zone) || !strchr(zone, '/') || strlen(zone) >= sizeof m->id
		    || !json_object_has_member(r, "latitude") || !json_object_has_member(r, "longitude"))
			continue;
		memset(m, 0, sizeof *m);
		snprintf(m->label, sizeof m->label, "%s", name);
		snprintf(m->id, sizeof m->id, "%s", zone);
		m->haspos = 1;
		m->lat = json_object_get_double_member(r, "latitude");
		m->lon = json_object_get_double_member(r, "longitude");
		if (fabs(m->lat) > 90 || fabs(m->lon) > 180)
			continue;
		admin = json_object_get_string_member_with_default(r, "admin1", "");
		cc = json_object_get_string_member_with_default(r, "country_code",
		                                                json_object_get_string_member_with_default(r, "country", ""));
		cleanlabel(admin, adm, sizeof adm);
		if (*adm && strcmp(adm, name))
			snprintf(m->region, sizeof m->region, "%s", adm);
		if (*cc) {
			char c[64];

			cleanlabel(cc, c, sizeof c);
			if (strlen(c) == 2)
				c[0] = g_ascii_toupper(c[0]), c[1] = g_ascii_toupper(c[1]);
			if (*m->region)
				g_strlcat(m->region, ", ", sizeof m->region);
			g_strlcat(m->region, c, sizeof m->region);
		}
		key = g_strdup_printf("%s|%s|%s", m->label, m->region, m->id);
		if (g_hash_table_contains(seen, key)) {
			g_free(key);
			continue;
		}
		g_hash_table_add(seen, key);
		n++;
	}
	g_hash_table_destroy(seen);
	g_object_unref(p);
	return n;
}

/* --------------------------------------------------------------- weather */

/* WMO present-weather codes as the five glyphs a row can show. */
const char *
weatherglyph(int c)
{
	if (c < 0)
		return "";
	if (c <= 1)
		return "\U000f05a8"; /* white-balance-sunny: a solid disc */
	if (c == 2)
		return "\U000f0595";
	if (c == 3 || c == 45 || c == 48)
		return "\U000f0590";
	if ((c >= 71 && c <= 77) || c == 85 || c == 86)
		return "\U000f0598";
	if ((c >= 51 && c <= 67) || (c >= 80 && c <= 82) || (c >= 95 && c <= 99))
		return "\U000f0597";
	return "";
}

void
formattemp(double c, char units, char *out, size_t size)
{
	if (units == 'C')
		snprintf(out, size, "%ld°C", lround(c));
	else
		snprintf(out, size, "%ld°F", lround(c * 9 / 5 + 32));
}

/* ------------------------------------------------------------- greetings */

static const char *
pairfind(const GreetPair *p, size_t n, const char *key)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (!strcmp(p[i].a, key))
			return p[i].b;
	return NULL;
}

static const GreetLanguage *
language(const char *key)
{
	size_t i;

	for (i = 0; key && i < LENGTH(greetlanguages); i++)
		if (!strcmp(greetlanguages[i].key, key))
			return &greetlanguages[i];
	return NULL;
}

/* What people say to each other at this hour where the zone is. */
void
greeting(const char *zone, int hour, const char **text, const char **roman)
{
	const GreetLanguage *l = language(pairfind(greetoverrides, LENGTH(greetoverrides), zone));
	const char *country;
	int i, b = 0;

	if (!l) {
		country = pairfind(greetaliases, LENGTH(greetaliases), zone);
		if (!country)
			country = pairfind(greetzones, LENGTH(greetzones), zone);
		l = language(country ? pairfind(greetcountries, LENGTH(greetcountries), country) : NULL);
	}
	if (!l)
		l = language(GREET_FALLBACK);
	hour = hour < 0 ? 0 : hour > 23 ? 23 : hour;
	for (i = 1; i < l->n && l->bands[i].from <= hour; i++)
		b = i;
	*text = l->bands[b].text;
	*roman = l->bands[b].roman;
}
