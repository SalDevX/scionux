/* What Elsewhen looks up, as Omarchy's Panel.qml does: where each city is
 * (Open-Meteo's geocoder, or the zone's own city from zone1970.tab when that
 * fails), its weather (Open-Meteo, at most every 20 minutes), the places a
 * search names, the zone catalogue (timedatectl), and GitHub faces for the
 * people in a city. Everything runs as a child process (curl, bash,
 * timedatectl) on GLib's loop.
 *
 * Omarchy's shell keeps these in memory for its whole session; this panel
 * lives only while open, so places found and the last readings are kept in
 * ~/.cache/devos/elsewhen/facts.json, and opening shows them at once. */
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "elsewhen.h"

typedef struct {
	double lat, lon;
} Coord;

typedef struct {
	double c, lat, lon;
	int code;
	gint64 at;
} Reading;

static void (*notify)(void);
static int weatherttl;     /* seconds a reading stays fresh */
static GHashTable *geo;      /* key -> Coord: geocoder answers, kept */
static GHashTable *fallback; /* key -> Coord: zone1970.tab's, retried next time */
static GHashTable *weather;  /* key -> Reading */
static GHashTable *places;   /* query -> GArray of Match, empty when the lookup failed */
static GHashTable *profiles; /* handle -> Profile */
static GHashTable *tried;    /* handles fetched this time */
static int factsbusy, factsqueued, placesbusy, profilesbusy, profilesqueued;
static char *placewanted;
static guint placetimer;
static char **zones;
static int nzones, cataloguebusy;

/* --------------------------------------------------------------- helpers */

static char *
cachedir(void)
{
	return g_build_filename(g_get_user_cache_dir(), "devos", "elsewhen", NULL);
}

typedef void (*Done)(const char *out, gpointer data);
typedef struct {
	Done done;
	gpointer data;
} Call;

static void
ran(GObject *src, GAsyncResult *res, gpointer user)
{
	Call *c = user;
	char *out = NULL;

	g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, NULL);
	c->done(out ? out : "", c->data);
	g_free(out);
	g_object_unref(src);
	g_free(c);
}

/* Runs argv, then done(stdout, data); stderr is dropped. */
static int
run(const char *const *argv, Done done, gpointer data)
{
	GSubprocess *p = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
	Call *c;

	if (!p)
		return 0;
	c = g_new(Call, 1);
	c->done = done, c->data = data;
	g_subprocess_communicate_utf8_async(p, NULL, NULL, ran, c);
	return 1;
}

static JsonNode *
parse(const char *text)
{
	JsonParser *p = json_parser_new();
	JsonNode *n = NULL;

	if (json_parser_load_from_data(p, text, -1, NULL) && json_parser_get_root(p))
		n = json_node_copy(json_parser_get_root(p));
	g_object_unref(p);
	return n;
}

/* ------------------------------------------------------------ the cache */

static void
cacheread(void)
{
	char *dir = cachedir(), *path = g_build_filename(dir, "facts.json", NULL), *text = NULL;
	JsonNode *n;
	JsonObject *o, *m;
	GList *keys, *k;

	if (g_file_get_contents(path, &text, NULL, NULL) && (n = parse(text))) {
		if (JSON_NODE_HOLDS_OBJECT(n)) {
			o = json_node_get_object(n);
			if (json_object_has_member(o, "geo") && (m = json_object_get_object_member(o, "geo"))) {
				keys = json_object_get_members(m);
				for (k = keys; k; k = k->next) {
					JsonArray *a = json_object_get_array_member(m, k->data);
					Coord *c;

					if (!a || json_array_get_length(a) != 2)
						continue;
					c = g_new(Coord, 1);
					c->lat = json_array_get_double_element(a, 0), c->lon = json_array_get_double_element(a, 1);
					g_hash_table_insert(geo, g_strdup(k->data), c);
				}
				g_list_free(keys);
			}
			if (json_object_has_member(o, "weather") && (m = json_object_get_object_member(o, "weather"))) {
				keys = json_object_get_members(m);
				for (k = keys; k; k = k->next) {
					JsonObject *w = json_object_get_object_member(m, k->data);
					Reading *r;

					if (!w)
						continue;
					r = g_new(Reading, 1);
					r->c = json_object_get_double_member_with_default(w, "c", 0);
					r->code = (int)json_object_get_int_member_with_default(w, "w", -1);
					r->at = json_object_get_int_member_with_default(w, "at", 0);
					r->lat = json_object_get_double_member_with_default(w, "lat", NAN);
					r->lon = json_object_get_double_member_with_default(w, "lon", NAN);
					g_hash_table_insert(weather, g_strdup(k->data), r);
				}
				g_list_free(keys);
			}
		}
		json_node_unref(n);
	}
	g_free(text);
	g_free(path);
	g_free(dir);
}

static void
cachewrite(void)
{
	char *dir = cachedir(), *path = g_build_filename(dir, "facts.json", NULL), *text;
	JsonBuilder *b = json_builder_new();
	JsonGenerator *g = json_generator_new();
	JsonNode *root;
	GHashTableIter it;
	gpointer k, v;

	json_builder_begin_object(b);
	json_builder_set_member_name(b, "geo");
	json_builder_begin_object(b);
	g_hash_table_iter_init(&it, geo);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		Coord *c = v;

		json_builder_set_member_name(b, k);
		json_builder_begin_array(b);
		json_builder_add_double_value(b, c->lat);
		json_builder_add_double_value(b, c->lon);
		json_builder_end_array(b);
	}
	json_builder_end_object(b);
	json_builder_set_member_name(b, "weather");
	json_builder_begin_object(b);
	g_hash_table_iter_init(&it, weather);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		Reading *r = v;

		json_builder_set_member_name(b, k);
		json_builder_begin_object(b);
		json_builder_set_member_name(b, "c");
		json_builder_add_double_value(b, r->c);
		json_builder_set_member_name(b, "w");
		json_builder_add_int_value(b, r->code);
		json_builder_set_member_name(b, "at");
		json_builder_add_int_value(b, r->at);
		if (!isnan(r->lat)) {
			json_builder_set_member_name(b, "lat");
			json_builder_add_double_value(b, r->lat);
			json_builder_set_member_name(b, "lon");
			json_builder_add_double_value(b, r->lon);
		}
		json_builder_end_object(b);
	}
	json_builder_end_object(b);
	json_builder_end_object(b);
	root = json_builder_get_root(b);
	json_generator_set_root(g, root);
	text = json_generator_to_data(g, NULL);
	g_mkdir_with_parents(dir, 0700);
	g_file_set_contents(path, text, -1, NULL);
	g_free(text);
	json_node_unref(root);
	g_object_unref(g);
	g_object_unref(b);
	g_free(path);
	g_free(dir);
}

void
fetchinit(void (*changed)(void), int ttl)
{
	notify = changed;
	weatherttl = ttl;
	geo = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	fallback = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	weather = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	places = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_array_unref);
	profiles = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	tried = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	cacheread();
}

/* ----------------------------------------------------- places and weather */

/* Tracked cities, and the city you are in (the little globe's home). */
static int
wanted(City *out)
{
	int n = 0, i;
	City here;

	for (i = 0; i < set.ncities; i++)
		out[n++] = set.cities[i];
	if (heres(&here))
		out[n++] = here;
	return n;
}

static const Coord *
coordsfor(const City *c, Coord *pinned)
{
	char key[192];
	const Coord *k;

	if (c->haspos) {
		pinned->lat = c->lat, pinned->lon = c->lon;
		return pinned;
	}
	factskey(c, key, sizeof key);
	if ((k = g_hash_table_lookup(geo, key)))
		return k;
	return g_hash_table_lookup(fallback, key);
}

const Facts *
factsfor(const City *c)
{
	static Facts f;
	char key[192];
	Coord pinned;
	const Coord *k = coordsfor(c, &pinned);
	const Reading *r;

	memset(&f, 0, sizeof f);
	f.code = -1;
	if (k)
		f.haspos = 1, f.lat = k->lat, f.lon = k->lon;
	factskey(c, key, sizeof key);
	if ((r = g_hash_table_lookup(weather, key)))
		f.hasweather = 1, f.c = r->c, f.code = r->code;
	return &f;
}

/* The zone's representative city from zone1970.tab (ISO 6709). */
static int
zonetab(const char *zone, Coord *c)
{
	static char *tab;
	char **lines, sign1, sign2;
	int i, found = 0;

	if (!tab && !g_file_get_contents("/usr/share/zoneinfo/zone1970.tab", &tab, NULL, NULL))
		return 0;
	lines = g_strsplit(tab, "\n", -1);
	for (i = 0; lines[i] && !found; i++) {
		char **f;
		int d1, m1, s1 = 0, d2, m2, s2 = 0, n1, n2;
		const char *p;

		if (lines[i][0] == '#')
			continue;
		f = g_strsplit(lines[i], "\t", 4);
		if (g_strv_length(f) >= 3 && !strcmp(f[2], zone)) {
			p = f[1];
			sign1 = *p++;
			n1 = strspn(p, "0123456789");
			if (n1 == 4 || n1 == 6) {
				sscanf(p, n1 == 4 ? "%2d%2d" : "%2d%2d%2d", &d1, &m1, &s1);
				p += n1;
				sign2 = *p++;
				n2 = strspn(p, "0123456789");
				if (n2 == 5 || n2 == 7) {
					sscanf(p, n2 == 5 ? "%3d%2d" : "%3d%2d%2d", &d2, &m2, &s2);
					c->lat = (sign1 == '-' ? -1 : 1) * (d1 + m1 / 60.0 + s1 / 3600.0);
					c->lon = (sign2 == '-' ? -1 : 1) * (d2 + m2 / 60.0 + s2 / 3600.0);
					found = 1;
				}
			}
		}
		g_strfreev(f);
	}
	g_strfreev(lines);
	return found;
}

static char *
geocodeurl(const char *name)
{
	char *q = g_uri_escape_string(name, NULL, FALSE);
	char *url = g_strdup_printf("https://geocoding-api.open-meteo.com/v1/search?count=10&language=en&format=json&name=%s", q);

	g_free(q);
	return url;
}

static int
stale(const Reading *r, const Coord *at)
{
	if (!r || g_get_real_time() / 1000000 - r->at >= weatherttl)
		return 1;
	return !isnan(r->lat) && (fabs(r->lat - at->lat) >= 0.01 || fabs(r->lon - at->lon) >= 0.01);
}

static void factsdone(void);

/* Open-Meteo answers one point as an object and several as an array, in
 * request order; each reading remembers where it was read for. */
static void
gotweather(const char *out, gpointer data)
{
	GPtrArray *keys = data;
	JsonNode *n = parse(out);
	JsonArray *a = NULL;
	guint i;

	if (n && JSON_NODE_HOLDS_ARRAY(n))
		a = json_array_ref(json_node_get_array(n));
	else if (n && JSON_NODE_HOLDS_OBJECT(n)) {
		a = json_array_new();
		json_array_add_element(a, json_node_copy(n));
	}
	for (i = 0; a && i < keys->len / 3 && i < json_array_get_length(a); i++) {
		JsonNode *e = json_array_get_element(a, i);
		JsonObject *cur;
		Reading *r;

		if (!JSON_NODE_HOLDS_OBJECT(e) || !json_object_has_member(json_node_get_object(e), "current"))
			continue;
		cur = json_object_get_object_member(json_node_get_object(e), "current");
		if (!cur || !json_object_has_member(cur, "temperature_2m")
		    || json_node_is_null(json_object_get_member(cur, "temperature_2m")))
			continue;
		r = g_new(Reading, 1);
		r->c = round(json_object_get_double_member(cur, "temperature_2m") * 10) / 10;
		r->code = json_object_has_member(cur, "weather_code")
		        && !json_node_is_null(json_object_get_member(cur, "weather_code"))
		        ? (int)json_object_get_int_member(cur, "weather_code") : -1;
		r->at = g_get_real_time() / 1000000;
		r->lat = *(double *)g_ptr_array_index(keys, 3 * i + 1);
		r->lon = *(double *)g_ptr_array_index(keys, 3 * i + 2);
		g_hash_table_insert(weather, g_strdup(g_ptr_array_index(keys, 3 * i)), r);
	}
	if (a)
		json_array_unref(a);
	if (n)
		json_node_unref(n);
	g_ptr_array_unref(keys);
	cachewrite();
	factsdone();
}

/* A reading for somewhere else is stale too: a city's coordinates can move
 * under its name. */
static void
fetchweather(void)
{
	City rows[MAXCITIES + 1];
	int n = wanted(rows), i;
	GPtrArray *keys = g_ptr_array_new_with_free_func(g_free);
	GString *lat = g_string_new(NULL), *lon = g_string_new(NULL);
	GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);

	for (i = 0; i < n; i++) {
		char key[192];
		Coord pinned;
		const Coord *c = coordsfor(&rows[i], &pinned);
		double *a, *b;

		factskey(&rows[i], key, sizeof key);
		if (!c || g_hash_table_contains(seen, key) || !stale(g_hash_table_lookup(weather, key), c))
			continue;
		g_ptr_array_add(keys, g_strdup(key));
		g_hash_table_add(seen, g_ptr_array_index(keys, keys->len - 1));
		a = g_new(double, 1), b = g_new(double, 1);
		*a = c->lat, *b = c->lon;
		g_ptr_array_add(keys, a);
		g_ptr_array_add(keys, b);
		g_string_append_printf(lat, "%s%.4f", lat->len ? "," : "", c->lat);
		g_string_append_printf(lon, "%s%.4f", lon->len ? "," : "", c->lon);
	}
	g_hash_table_destroy(seen);
	if (keys->len) {
		char *url = g_strdup_printf("https://api.open-meteo.com/v1/forecast?current=temperature_2m,weather_code"
		                            "&temperature_unit=celsius&latitude=%s&longitude=%s", lat->str, lon->str);
		const char *argv[] = { "curl", "-fsS", "--max-time", "8", url, NULL };

		if (!run(argv, gotweather, keys)) {
			g_ptr_array_unref(keys);
			factsdone();
		}
		g_free(url);
	} else {
		g_ptr_array_unref(keys);
		factsdone();
	}
	g_string_free(lat, TRUE);
	g_string_free(lon, TRUE);
}

/* A place in the row's own zone beats the geocoder's top result. */
static void
gotgeo(const char *out, gpointer data)
{
	GPtrArray *asked = data;
	char **answers = g_strsplit(out, "\n\036\n", -1);
	guint i;

	for (i = 0; i < asked->len; i++) {
		City *c = g_ptr_array_index(asked, i);
		JsonNode *n = answers[i] ? parse(answers[i]) : NULL;
		char key[192];
		Coord found, *k;
		int have = 0, answered = n && JSON_NODE_HOLDS_OBJECT(n);

		if (answered && json_object_has_member(json_node_get_object(n), "results")) {
			JsonArray *a = json_object_get_array_member(json_node_get_object(n), "results");
			guint j, best = G_MAXUINT;

			for (j = 0; a && j < json_array_get_length(a) && j < 10 && best == G_MAXUINT; j++) {
				JsonNode *e = json_array_get_element(a, j);

				if (JSON_NODE_HOLDS_OBJECT(e)
				    && !g_strcmp0(json_object_get_string_member_with_default(json_node_get_object(e), "timezone", ""),
				                  c->id))
					best = j;
			}
			if (best == G_MAXUINT && a && json_array_get_length(a))
				best = 0;
			if (best != G_MAXUINT && JSON_NODE_HOLDS_OBJECT(json_array_get_element(a, best))) {
				JsonObject *r = json_node_get_object(json_array_get_element(a, best));

				found.lat = json_object_get_double_member_with_default(r, "latitude", 0);
				found.lon = json_object_get_double_member_with_default(r, "longitude", 0);
				have = 1;
			}
		}
		if (n)
			json_node_unref(n);
		factskey(c, key, sizeof key);
		if (!have)
			have = zonetab(c->id, &found), answered = 0;
		if (!have)
			continue;
		k = g_new(Coord, 1);
		*k = found;
		g_hash_table_insert(answered ? geo : fallback, g_strdup(key), k);
	}
	g_strfreev(answers);
	g_ptr_array_unref(asked);
	fetchweather();
}

static void
factsdone(void)
{
	factsbusy = 0;
	if (notify)
		notify();
	if (factsqueued) {
		factsqueued = 0;
		fetchfacts();
	}
}

/* Geocodes the cities that need it, one curl per name in one shell, then
 * reads the weather that's stale. */
void
fetchfacts(void)
{
	City rows[MAXCITIES + 1];
	int n = wanted(rows), i;
	GPtrArray *asked, *argv;

	if (factsbusy) {
		factsqueued = 1;
		return;
	}
	factsbusy = 1;
	asked = g_ptr_array_new_with_free_func(g_free);
	argv = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(argv, g_strdup("bash"));
	g_ptr_array_add(argv, g_strdup("-c"));
	g_ptr_array_add(argv, g_strdup("for url; do curl -fsS --max-time 8 \"$url\"; printf '\\n\\036\\n'; done"));
	g_ptr_array_add(argv, g_strdup("bash"));
	for (i = 0; i < n; i++) {
		char key[192];

		factskey(&rows[i], key, sizeof key);
		if (rows[i].haspos || g_hash_table_contains(geo, key))
			continue;
		g_ptr_array_add(asked, g_memdup2(&rows[i], sizeof rows[i]));
		g_ptr_array_add(argv, geocodeurl(rows[i].label));
	}
	g_ptr_array_add(argv, NULL);
	if (!asked->len || !run((const char *const *)argv->pdata, gotgeo, asked)) {
		g_ptr_array_unref(asked);
		fetchweather();
	}
	g_ptr_array_unref(argv);
}

/* ---------------------------------------------------------- place search */

static void lookupplaces(void);

static void
gotplaces(const char *out, gpointer data)
{
	char *query = data;
	GArray *a = g_array_new(FALSE, TRUE, sizeof(Match));
	Match m[MAXMATCHES];
	int n = placeoptions(out, m, MAXMATCHES);

	g_array_append_vals(a, m, n);
	g_hash_table_insert(places, query, a);
	placesbusy = 0;
	if (notify)
		notify();
	lookupplaces();
}

/* One request at a time; the latest query wins. */
static void
lookupplaces(void)
{
	char *url;

	if (!placewanted || placesbusy || g_hash_table_contains(places, placewanted))
		return;
	url = geocodeurl(placewanted);
	{
		const char *argv[] = { "curl", "-fsS", "--max-time", "8", url, NULL };

		placesbusy = run(argv, gotplaces, g_strdup(placewanted));
	}
	g_free(url);
}

static gboolean
placedue(gpointer data)
{
	placetimer = 0;
	lookupplaces();
	return G_SOURCE_REMOVE;
}

/* Looked up once the typing pauses for 300 ms. */
void
fetchplaces(const char *text)
{
	char *q = placequery(text);

	if (!q || g_hash_table_contains(places, q)) {
		g_free(q);
		return;
	}
	g_free(placewanted);
	placewanted = q;
	if (placetimer)
		g_source_remove(placetimer);
	placetimer = g_timeout_add(300, placedue, NULL);
}

int
placesfor(const char *text, Match *out, int max)
{
	char *q = placequery(text);
	GArray *a = q ? g_hash_table_lookup(places, q) : NULL;
	int n = a ? (int)MIN(a->len, (guint)max) : 0;

	if (n)
		memcpy(out, a->data, n * sizeof(Match));
	g_free(q);
	return n;
}

int
placespending(const char *text)
{
	char *q = placequery(text);
	int pending = q && !g_hash_table_contains(places, q);

	g_free(q);
	return pending;
}

/* ------------------------------------------------------- zone catalogue */

static void
gotzones(const char *out, gpointer data)
{
	char **lines = g_strsplit(out, "\n", -1);
	int i;

	zones = g_new0(char *, g_strv_length(lines) + 1);
	for (i = 0; lines[i]; i++)
		if (*g_strstrip(lines[i]))
			zones[nzones++] = g_strdup(lines[i]);
	g_strfreev(lines);
	if (notify)
		notify();
}

void
fetchcatalogue(void)
{
	const char *argv[] = { "timedatectl", "list-timezones", NULL };

	if (zones || cataloguebusy)
		return;
	cataloguebusy = run(argv, gotzones, NULL);
}

const char **
catalogue(int *n)
{
	*n = nzones;
	return (const char **)zones;
}

/* ---------------------------------------------------------------- people */

/* Each handle's profile is fetched when missing or a week old, and its
 * avatar with it or whenever the avatar is missing. Omarchy's own script,
 * without jq: the API's answer isn't trusted to name a URL, so the avatar
 * comes from GitHub's avatar host by the account's number, curl speaks only
 * HTTPS, and downloads land in fresh temporary files renamed into place. */
static const char peoplescript[] =
	"dir=\"$1\"; shift\n"
	"mkdir -p \"$dir\" && chmod 700 \"$dir\" || exit 0\n"
	"fetch() {\n"
	"  local tmp\n"
	"  tmp=$(mktemp \"$dir/.fetch.XXXXXX\") || return 1\n"
	"  if curl -fsSL --max-time 8 --proto =https --proto-redir =https --globoff -o \"$tmp\" --url \"$1\"; then\n"
	"    mv -f \"$tmp\" \"$2\"\n"
	"  else\n"
	"    rm -f \"$tmp\"\n"
	"    return 1\n"
	"  fi\n"
	"}\n"
	"for h; do\n"
	"  json=\"$dir/$h.json\" img=\"$dir/$h.avatar\"\n"
	"  (\n"
	"    flock -w 30 9 || exit 0\n"
	"    fresh=1\n"
	"    if [[ ! -s $json || -n $(find \"$json\" -mmin +10080) ]]; then\n"
	"      fetch \"https://api.github.com/users/$h\" \"$json\" && fresh=0\n"
	"    fi\n"
	"    if [[ -s $json ]] && { (( fresh == 0 )) || [[ ! -s $img ]]; }; then\n"
	"      id=$(grep -m1 -o '\"id\": *[0-9]*' \"$json\" | grep -o '[0-9]*$')\n"
	"      [[ $id =~ ^[0-9]+$ ]] && fetch \"https://avatars.githubusercontent.com/u/$id?s=96\" \"$img\"\n"
	"    fi\n"
	"  ) 9>>\"$dir/.$h.lock\"\n"
	"done\n"
	"true\n";

static void
readprofile(const char *dir, const char *handle)
{
	char *json = g_strdup_printf("%s/%s.json", dir, handle), *img = g_strdup_printf("%s/%s.avatar", dir, handle);
	char *text = NULL;
	JsonNode *n;

	if (g_file_get_contents(json, &text, NULL, NULL) && (n = parse(text))) {
		if (JSON_NODE_HOLDS_OBJECT(n)) {
			JsonObject *o = json_node_get_object(n);
			Profile *p = g_new0(Profile, 1);
			JsonNode *name = json_object_get_member(o, "name");

			snprintf(p->login, sizeof p->login, "%s", json_object_get_string_member_with_default(o, "login", handle));
			if (name && JSON_NODE_HOLDS_VALUE(name) && json_node_get_value_type(name) == G_TYPE_STRING)
				cleanlabel(json_node_get_string(name), p->name, sizeof p->name);
			if (g_file_test(img, G_FILE_TEST_EXISTS))
				snprintf(p->avatar, sizeof p->avatar, "%s", img);
			g_hash_table_insert(profiles, g_strdup(handle), p);
		}
		json_node_unref(n);
	}
	g_free(text);
	g_free(json);
	g_free(img);
}

static void
gotprofiles(const char *out, gpointer data)
{
	GPtrArray *handles = data;
	char *dir = cachedir(), *people = g_build_filename(dir, "people", NULL);
	guint i;

	for (i = 0; i < handles->len; i++)
		readprofile(people, g_ptr_array_index(handles, i));
	g_ptr_array_unref(handles);
	g_free(people);
	g_free(dir);
	profilesbusy = 0;
	if (notify)
		notify();
	if (profilesqueued) {
		profilesqueued = 0;
		fetchprofiles();
	}
}

void
fetchprofiles(void)
{
	char *dir = cachedir(), *people = g_build_filename(dir, "people", NULL), handle[48];
	GPtrArray *handles = g_ptr_array_new_with_free_func(g_free), *argv;
	int i, j;

	if (profilesbusy) {
		profilesqueued = 1;
		goto out;
	}
	for (i = 0; i < set.ncities; i++)
		for (j = 0; j < set.cities[i].npeople; j++)
			if (personhandle(set.cities[i].people[j], handle, sizeof handle) && !g_hash_table_contains(tried, handle)) {
				g_hash_table_add(tried, g_strdup(handle));
				readprofile(people, handle); /* last time's, at once */
				g_ptr_array_add(handles, g_strdup(handle));
			}
	if (!handles->len)
		goto out;
	argv = g_ptr_array_new();
	g_ptr_array_add(argv, "bash");
	g_ptr_array_add(argv, "-c");
	g_ptr_array_add(argv, (char *)peoplescript);
	g_ptr_array_add(argv, "bash");
	g_ptr_array_add(argv, people);
	for (i = 0; i < (int)handles->len; i++)
		g_ptr_array_add(argv, g_ptr_array_index(handles, i));
	g_ptr_array_add(argv, NULL);
	profilesbusy = run((const char *const *)argv->pdata, gotprofiles, handles);
	g_ptr_array_free(argv, TRUE);
	if (profilesbusy)
		handles = NULL;
out:
	if (handles)
		g_ptr_array_unref(handles);
	g_free(people);
	g_free(dir);
}

const Profile *
profilefor(const char *handle)
{
	return g_hash_table_lookup(profiles, handle);
}
