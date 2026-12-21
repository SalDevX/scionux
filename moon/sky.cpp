// sxn-moon's model: the sky at an instant. See sky.hpp.
#include "sky.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <format>

#include <json-glib/json-glib.h>
#include <unistd.h>

namespace {

constexpr double deg = M_PI / 180;

time_t
seconds(Ms t)
{
	return static_cast<time_t>(t >= 0 ? t / 1000 : -((-t + 999) / 1000));
}

// The first time in [from, from + span) at which up(t) changes sign, to
// a second, stepped through in ten minutes; 0 if it doesn't.
template <class F>
Ms
crossing(Ms from, Ms span, F up)
{
	const Ms step = 10 * minutems;
	double was = up(from);

	for (Ms t = from; t < from + span; t += step) {
		double now = up(t + step);
		if ((was > 0) != (now > 0)) {
			Ms lo = t, hi = t + step;
			bool rising = now > 0;
			while (hi - lo > 1000) {
				Ms mid = lo + (hi - lo) / 2;
				((up(mid) > 0) == rising ? hi : lo) = mid;
			}
			return hi;
		}
		was = now;
	}
	return 0;
}

} // namespace

std::vector<Quarter>
quarters(Ms from, Ms to)
{
	std::vector<Quarter> out;

	for (Ms t = from;;) {
		int q;
		Ms at = dv_moonquarter(t, &q);
		if (at >= to)
			break;
		Quarter x{at, q};
		if (q % 2 == 0)
			x.eclipse = dv_eclipse(at, &x.mag);
		out.push_back(x);
		t = at + 1;
	}
	return out;
}

Lunation
lunation(Ms t)
{
	Lunation l;
	int q;

	for (const auto &x : quarters(t - 32 * dayms, t + 1))
		if (x.q == 0)
			l.start = x.at;
	Ms u = t + 1;
	do {
		l.end = dv_moonquarter(u, &q);
		u = l.end + 1;
	} while (q != 0);
	l.quarters = quarters(l.start, l.end + 1);
	for (Ms a = l.start;;) {
		int perigee;
		double km;
		a = dv_moonapsis(a, &perigee, &km);
		if (!a || a >= l.end)
			break;
		l.apsides.push_back({a, perigee != 0, km});
	}
	return l;
}

Ms
nextquarter(Ms t)
{
	return dv_moonquarter(t + minutems, nullptr);
}

// The one before t, a minute's grace: from one, the one before it.
Ms
prevquarter(Ms t)
{
	auto qs = quarters(t - 10 * dayms, t - minutems);
	return qs.empty() ? t - 7 * dayms : qs.back().at;
}

std::optional<Quarter>
nexteclipse(Ms t)
{
	for (Ms from = t + minutems; from < t + 4 * 366 * dayms; from += 60 * dayms)
		for (const auto &q : quarters(from, from + 60 * dayms))
			if (q.eclipse)
				return q;
	return {};
}

std::optional<Quarter>
preveclipse(Ms t)
{
	for (Ms to = t - minutems; to > t - 4 * 366 * dayms; to -= 60 * dayms) {
		auto qs = quarters(to - 60 * dayms, to);
		for (auto it = qs.rbegin(); it != qs.rend(); ++it)
			if (it->eclipse)
				return *it;
	}
	return {};
}

Ms
whenphase(Ms t, double phase)
{
	for (int i = 0; i < 4; i++) {
		DvMoonLook l;
		dv_moonlook(dv_jde(t), &l);
		double d = phase - l.phase;
		d -= std::round(d);
		t += std::llround(d * monthdays * dayms);
	}
	return t;
}

double
sunalt(Ms t, const Place &p)
{
	DvBody s;
	double alt;

	dv_sunpos(dv_jde(t), &s);
	dv_horizon(dv_jd(t), s.ra, s.dec, p.lat, p.lon, nullptr, &alt, nullptr);
	return alt;
}

// Brown's numbering, lunation 1 starting on 17 January 1923: the new moon
// of 6 January 2000 began the 953rd.
int
brownlunation(Ms newmoon)
{
	return static_cast<int>(std::lround((dv_jd(newmoon) - 2451550.09766) / monthdays)) + 953;
}

Sky
skyat(Ms t, const Place &p)
{
	Sky s{};
	double jde = dv_jde(t);

	s.at = t;
	dv_moonlook(jde, &s.look);
	dv_moonpos(jde, &s.moon);
	dv_sunpos(jde, &s.sun);
	s.lun = lunation(t);
	s.age = static_cast<double>(t - s.lun.start) / dayms;
	for (Ms u = t + minutems; s.next.size() < 4;) {
		int q;
		Ms at = dv_moonquarter(u, &q);
		Quarter x{at, q};
		if (q % 2 == 0)
			x.eclipse = dv_eclipse(at, &x.mag);
		s.next.push_back(x);
		u = at + 1;
	}
	for (Ms a = t; !(s.perigee && s.apogee);) {
		int perigee;
		double km;
		if (!(a = dv_moonapsis(a, &perigee, &km)))
			break;
		auto &slot = perigee ? s.perigee : s.apogee;
		if (!slot)
			slot = Apsis{a, perigee != 0, km};
	}
	s.eclipse = nexteclipse(t);

	// the shadow's size as astro.c's eclipses take it, 2% for the air
	double au = s.sun.dist / 149597870.7;
	double pm = std::asin(6378.14 / s.moon.dist) / deg, ps = 8.794 / 3600 / au, ss = 959.63 / 3600 / au;
	double dl = (s.moon.lon - s.sun.lon - 180) * deg;
	s.shadowsep = std::acos(std::cos(s.moon.lat * deg) * std::cos(dl)) / deg;
	s.umbra = 1.02 * (pm + ps - ss);
	s.penumbra = 1.02 * (pm + ps + ss);

	if (p.known) {
		dv_horizon(dv_jd(t), s.moon.ra, s.moon.dec, p.lat, p.lon, &s.az, nullptr, &s.q);
		s.alt = dv_moonalt(t, p.lat, p.lon);
		auto [from, to] = localday(t);
		dv_moonrise(from, to, p.lat, p.lon, &s.rise, &s.set);
		if (s.eclipse)
			s.eclipseup = dv_moonalt(s.eclipse->at, p.lat, p.lon) > 0;
	}
	return s;
}

Jove
joveat(Ms t, const Place &p)
{
	Jove j{};
	double jde = dv_jde(t);

	dv_galilean(jde, j.sats.data(), &j.au);
	dv_jupiter(jde, &j.body);
	if (p.known) {
		j.placed = true;
		dv_horizon(dv_jd(t), j.body.ra, j.body.dec, p.lat, p.lon, &j.az, &j.alt, nullptr);
		// its centre at the horizon less refraction (15's h0 for stars)
		j.cross = crossing(t, dayms, [&](Ms u) {
			DvBody b;
			double alt;
			dv_jupiter(dv_jde(u), &b);
			dv_horizon(dv_jd(u), b.ra, b.dec, p.lat, p.lon, nullptr, &alt, nullptr);
			return alt + 0.5667;
		});
	}
	return j;
}

// Stepped through in five minutes, from six hours before from so a pass
// under way is found whole (Callisto's take five at most).
std::vector<Pass>
passes(Ms from, Ms to)
{
	const Ms step = 5 * minutems;
	std::vector<Pass> out;
	std::array<Ms, 4> since{};
	std::array<bool, 4> front{}, in{};

	for (Ms t = from - 6 * hourms; t <= to; t += step) {
		DvSatellite s[4];
		dv_galilean(dv_jde(t), s, nullptr);
		for (int i = 0; i < 4; i++) {
			// Jupiter's disc, its poles 6.5% flatter
			bool now = s[i].x * s[i].x + (s[i].y / 0.935) * (s[i].y / 0.935) < 1;
			if (now && !in[i])
				since[i] = t, front[i] = s[i].front;
			else if (!now && in[i] && t > from)
				out.push_back({i, front[i], since[i], t});
			in[i] = now;
		}
	}
	for (int i = 0; i < 4; i++)
		if (in[i])
			out.push_back({i, front[i], since[i], 0});
	std::sort(out.begin(), out.end(), [](const Pass &a, const Pass &b) { return a.from < b.from; });
	return out;
}

// Named by the true quarters, a day either side of each, as the calendar
// names them.
const char *
phasename(double phase)
{
	static const char *names[] = {"New moon", "Waxing crescent", "First quarter", "Waxing gibbous",
	                              "Full moon", "Waning gibbous", "Last quarter", "Waning crescent"};
	double day = 1 / monthdays, p = phase - std::floor(phase);

	for (int q = 0; q < 4; q++)
		if (std::fabs(p - q * 0.25) < day || (q == 0 && p > 1 - day))
			return names[q * 2];
	return names[static_cast<int>(p * 4) * 2 + 1];
}

const char *
quartername(int q)
{
	static const char *names[] = {"New moon", "First quarter", "Full moon", "Last quarter"};
	return names[q & 3];
}

const char *
eclipsename(int kind)
{
	static const char *names[] = {"No eclipse", "Penumbral lunar eclipse", "Partial lunar eclipse",
	                              "Total lunar eclipse", "Partial solar eclipse", "Annular solar eclipse",
	                              "Total solar eclipse"};
	return names[std::clamp(kind, 0, 6)];
}

std::string
compass(double az)
{
	static const char *names[] = {"north", "north-east", "east", "south-east",
	                              "south", "south-west", "west", "north-west"};
	return names[static_cast<int>(std::floor(az / 45 + 0.5)) % 8];
}

std::pair<Ms, Ms>
localday(Ms t)
{
	time_t s = seconds(t);
	struct tm tm;

	localtime_r(&s, &tm);
	tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
	tm.tm_isdst = -1;
	time_t a = mktime(&tm);
	tm.tm_mday++;
	tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
	tm.tm_isdst = -1;
	time_t b = mktime(&tm);
	return {static_cast<Ms>(a) * 1000, static_cast<Ms>(b) * 1000};
}

std::string
fmttime(Ms t, const char *fmt)
{
	time_t s = seconds(t);
	struct tm tm;
	char buf[96];

	localtime_r(&s, &tm);
	return strftime(buf, sizeof buf, fmt, &tm) ? buf : "";
}

std::optional<Ms>
parsewhen(std::string s)
{
	int y, mo, d, h = 21, mi = 0, n = 0;

	while (!s.empty() && s.back() == ' ')
		s.pop_back();
	while (!s.empty() && s.front() == ' ')
		s.erase(0, 1);
	if (std::sscanf(s.c_str(), "%d-%d-%d %d:%d%n", &y, &mo, &d, &h, &mi, &n) == 5 && n == (int)s.size())
		;
	else if (h = 21, mi = 0, n = 0, std::sscanf(s.c_str(), "%d-%d-%d%n", &y, &mo, &d, &n) == 3 && n == (int)s.size())
		;
	else
		return {};
	if (y < 1700 || y >= 2300 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59)
		return {};
	struct tm tm{};
	tm.tm_year = y - 1900, tm.tm_mon = mo - 1, tm.tm_mday = d, tm.tm_hour = h, tm.tm_min = mi;
	tm.tm_isdst = -1;
	return static_cast<Ms>(mktime(&tm)) * 1000;
}

namespace {

// The machine's time zone: TZ when set, else where /etc/localtime points.
std::string
herezone()
{
	if (const char *tz = std::getenv("TZ"); tz && *tz)
		return tz[0] == ':' ? tz + 1 : tz;
	char buf[256];
	ssize_t n = readlink("/etc/localtime", buf, sizeof buf - 1);
	if (n <= 0)
		return "";
	buf[n] = 0;
	const char *z = std::strstr(buf, "zoneinfo/");
	return z ? z + 9 : "";
}

JsonObject *
loadobject(JsonParser *p, const std::string &path)
{
	if (!json_parser_load_from_file(p, path.c_str(), nullptr))
		return nullptr;
	JsonNode *n = json_parser_get_root(p);
	return n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : nullptr;
}

} // namespace

// --place lat,lon[,name]; else the first of Elsewhen's cities in this
// zone whose place it has looked up (its facts.json, "City|Zone": [lat,
// lon]), then any city of the zone it has looked up.
Place
findplace(const char *arg)
{
	Place p;

	if (arg) {
		char name[128] = "";
		int n = std::sscanf(arg, "%lf,%lf,%127[^\n]", &p.lat, &p.lon, name);
		if (n >= 2 && std::fabs(p.lat) <= 90 && std::fabs(p.lon) <= 180) {
			p.known = true;
			p.name = n == 3 ? name : std::format("{:.2f}, {:.2f}", p.lat, p.lon);
		}
		return p;
	}
	std::string zone = herezone();
	if (zone.empty())
		return p;
	JsonParser *facts = json_parser_new(), *settings = json_parser_new();
	JsonObject *f = loadobject(facts, std::string(g_get_user_cache_dir()) + "/scionux/elsewhen/facts.json");
	JsonObject *geo = f && json_object_has_member(f, "geo") ? json_object_get_object_member(f, "geo") : nullptr;
	std::vector<std::string> names;
	if (JsonObject *s = loadobject(settings, std::string(g_get_user_config_dir()) + "/scionux/elsewhen.json");
	    s && json_object_has_member(s, "cities")) {
		JsonArray *a = json_object_get_array_member(s, "cities");
		for (guint i = 0; a && i < json_array_get_length(a); i++) {
			JsonObject *c = json_array_get_object_element(a, i);
			if (c && json_object_has_member(c, "name") && json_object_has_member(c, "zone") &&
			    zone == json_object_get_string_member(c, "zone"))
				names.push_back(json_object_get_string_member(c, "name"));
		}
	}
	if (geo) {
		GList *keys = json_object_get_members(geo);
		for (GList *k = keys; k; k = k->next) {
			std::string key = static_cast<const char *>(k->data);
			if (auto bar = key.rfind('|'); bar != std::string::npos && key.substr(bar + 1) == zone)
				names.push_back(key.substr(0, bar));
		}
		g_list_free(keys);
		for (const auto &name : names) {
			std::string key = name + "|" + zone;
			if (!json_object_has_member(geo, key.c_str()))
				continue;
			JsonArray *a = json_object_get_array_member(geo, key.c_str());
			if (!a || json_array_get_length(a) != 2)
				continue;
			p = {json_array_get_double_element(a, 0), json_array_get_double_element(a, 1), name, true};
			break;
		}
	}
	g_object_unref(facts);
	g_object_unref(settings);
	return p;
}
