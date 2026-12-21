// sxn-moon's drawing. See view.hpp.
#include "view.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>
#include <vector>

#include "config.hpp"
#include "face.hpp"

namespace {

constexpr double deg = M_PI / 180;

using Col = std::array<double, 3>;

Col
col(const double c[3])
{
	return {c[0], c[1], c[2]};
}

Col
mix(const Col &a, const Col &b, double t)
{
	return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
}

double
lum(const Col &c)
{
	return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
}

void
paint(cairo_t *cr, const Col &c, double a = 1)
{
	cairo_set_source_rgba(cr, c[0], c[1], c[2], a);
}

// An arc of its own: a label leaves cairo's current point where it was
// drawn, and a plain cairo_arc would join a line to it.
void
arc(cairo_t *cr, double x, double y, double r, double from = 0, double to = 2 * M_PI)
{
	cairo_new_sub_path(cr);
	cairo_arc(cr, x, y, r, from, to);
}

// The theme's colours, and the sky's: the views are night, the darker of
// the theme's background and text, and what's in them its light.
struct Ink {
	Col bg, fg, accent, urgent, muted;
	Col night, light, card;
};

Ink
inkof(const DvTheme &t)
{
	Ink k{col(t.bg), col(t.fg), col(t.accent), col(t.urgent), col(t.muted), {}, {}, {}};
	bool dark = lum(k.bg) <= lum(k.fg);

	k.night = dark ? k.bg : k.fg;
	k.light = dark ? k.fg : k.bg;
	k.card = mix(k.night, k.light, 0.04);
	return k;
}

// Io to Callisto, on the sky or on the panel's background.
std::array<Col, 4>
mooninks(const Ink &k, bool onsky)
{
	Col c = onsky ? k.light : k.fg;
	return {k.urgent, c, k.accent, mix(c, onsky ? k.night : k.bg, 0.45)};
}

struct Frame {
	cairo_t *cr;
	const DvTheme &t;
	Ink k;
	const State &s;
	const Sky &sky;
	const Jove *jove;
	const Place &place;
	Ms now;
	std::string tip = {}; // drawn last, over everything
	double tipx = 0, tipy = 0, tipmin = 0, tipmax = 0;
};

// The Moon's face on a disc of radius r, made at the size it's drawn at
// in pixels and kept while nothing it depends on changes: the big ones a
// picture a slot (it changes every frame while playing), the small ones
// (slot 0) a few dozen. Moving, it is made at fewer pixels (sharp is
// fine) and drawn at full size again once it stops. turn turns the picture
// as it is drawn, clockwise.
void
drawface(cairo_t *cr, double cx, double cy, double r, const face::Pose &pose, const face::Light &light, int slot = 0,
         double fine = 1, double turn = 0)
{
	struct Kept {
		std::vector<double> key;
		cairo_surface_t *s;
		long used;
	};
	static std::vector<Kept> kept;
	static long clock;
	double k, ky;
	cairo_surface_get_device_scale(cairo_get_group_target(cr), &k, &ky);
	int diam = std::max(1, static_cast<int>(std::lround(2 * r * k))), made = std::max(1, static_cast<int>(diam * fine));
	std::vector<double> key = {static_cast<double>(slot), static_cast<double>(made)};
	for (const double *v : {pose.right, pose.down, pose.toward, light.sun, light.air, light.sky})
		key.insert(key.end(), v, v + 3);
	key.insert(key.end(), {light.phaseangle, light.dark, light.bright, light.shadow ? 1.0 : 0.0, light.sx, light.sy, light.umbra,
	                       light.penumbra});
	auto it = std::find_if(kept.begin(), kept.end(), [&](const Kept &c) { return c.key == key; });
	if (it == kept.end()) {
		// a slot's last picture goes; the least used small one when there are too many
		auto old = kept.end();
		if (slot)
			old = std::find_if(kept.begin(), kept.end(), [&](const Kept &c) { return c.key[0] == slot; });
		else if (std::count_if(kept.begin(), kept.end(), [](const Kept &c) { return c.key[0] == 0; }) >= 48)
			old = std::min_element(kept.begin(), kept.end(), [](const Kept &a, const Kept &b) {
				return (a.key[0] == 0 ? a.used : LONG_MAX) < (b.key[0] == 0 ? b.used : LONG_MAX);
			});
		if (old != kept.end()) {
			cairo_surface_destroy(old->s);
			kept.erase(old);
		}
		kept.push_back({key, face::render(made, pose, light), 0});
		it = kept.end() - 1;
	}
	it->used = ++clock;
	double x = cx - diam / (2 * k), y = cy - diam / (2 * k);
	dv_snap(cr, &x, &y);
	cairo_save(cr);
	if (turn) {
		cairo_translate(cr, cx, cy);
		cairo_rotate(cr, turn);
		cairo_translate(cr, -cx, -cy);
	}
	cairo_translate(cr, x, y);
	cairo_scale(cr, static_cast<double>(diam) / made / k, static_cast<double>(diam) / made / k);
	cairo_set_source_surface(cr, it->s, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
}

// A phase of the Moon as it looks from the Earth, north up: phase 0 new,
// 0.25 first quarter, lit on the right while waxing. Its night side
// faintly there, so a new moon still shows.
face::Light
phaselight(double phase)
{
	double e = std::fmod(phase, 1.0) * 360, i = std::fabs(180 - e) * deg, side = e < 180 ? 1 : -1;
	face::Light l;
	l.sun[0] = std::sin(i) * side;
	l.sun[1] = 0;
	l.sun[2] = std::cos(i);
	l.phaseangle = i / deg;
	// a few pixels: brighter, and the night side darker, so the phase
	// reads, a new moon still a faint disc
	l.dark = 0.02;
	l.bright = 1.4;
	return l;
}

// A small Moon at a phase, or the drawn one without the maps.
void
moonicon(cairo_t *cr, double x, double y, double r, double phase, const double ink[3])
{
	if (face::ready())
		drawface(cr, x, y, r, face::fromearth(0, 0, 0), phaselight(phase));
	else
		dv_moon(cr, x, y, r, phase, ink);
}

double
label(Frame &f, const Col &c, const std::string &s, int px, int weight, double x, double y, double maxw = 0,
      int align = DV_LEFT, double alpha = 1)
{
	paint(f.cr, c, alpha);
	return dv_label(f.cr, font, s.c_str(), px, weight, x, y, maxw, align);
}

double
lineh(Frame &f, int px)
{
	return dv_textheight(f.cr, font, px);
}

std::string
thousands(double v)
{
	std::string s = std::format("{:.0f}", v);

	for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3)
		s.insert(i, ",");
	return s;
}

std::string
capital(std::string s)
{
	if (!s.empty())
		s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
	return s;
}

std::string
upper(const std::string &s)
{
	char *u = g_utf8_strup(s.c_str(), -1);
	std::string out = u;
	g_free(u);
	return out;
}

// "in 3 days, 4 hours", "2 years, 10 days ago"
std::string
fromnow(Ms d)
{
	Ms a = d < 0 ? -d : d;
	long long mins = a / minutems, hours = mins / 60, days = hours / 24;
	auto unit = [](long long n, const char *one) { return std::format("{} {}{}", n, one, n == 1 ? "" : "s"); };
	std::string s;

	if (mins < 1)
		return "now";
	if (hours < 1)
		s = unit(mins, "minute");
	else if (days < 1)
		s = unit(hours, "hour") + (mins % 60 ? ", " + unit(mins % 60, "minute") : "");
	else if (days < 400)
		s = unit(days, "day") + (hours % 24 ? ", " + unit(hours % 24, "hour") : "");
	else {
		long long years = static_cast<long long>(days / 365.2425);
		long long left = days - static_cast<long long>(years * 365.2425);
		s = unit(years, "year") + (left ? ", " + unit(left, "day") : "");
	}
	return d > 0 ? "in " + s : s + " ago";
}

// A date in a list: the year in place of the weekday when it isn't the
// shown time's.
std::string
when(Ms t, Ms ref)
{
	return fmttime(t, fmttime(t, "%Y") == fmttime(ref, "%Y") ? "%a %-d %b, %H:%M" : "%-d %b %Y, %H:%M");
}

void
separator(Frame &f, double x, double &y, double w)
{
	y += 10;
	dv_separator(f.cr, &f.t, x, y, w);
	y += 11;
}

// ------------------------------------------------------------------ top

void
drawtop(Frame &f, const Layout &l)
{
	static const char *names[nviews] = {"Orbit", "Tonight", "Jupiter"};
	double x = l.top.x, y = l.top.y, maxw = l.tabs[0].x - x - 20;

	if (f.s.asking) {
		double fh = dv_fieldheight(f.cr, font, 4);
		dv_field(f.cr, &f.t, font, DvRect{x, y, std::min(maxw, 300.0), fh}, DV_PADX, f.s.typed.c_str(),
		         "YYYY-MM-DD HH:MM", 0, DV_FOCUS);
		label(f, f.k.muted, "Enter goes there; Escape doesn't", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y + fh + 3, maxw);
	} else {
		label(f, f.k.fg, fmttime(f.s.at, "%A %-d %B %Y, %H:%M"), DV_HEADING, PANGO_WEIGHT_BOLD, x, y, maxw);
		y += lineh(f, DV_HEADING) + 3;
		std::string status = f.s.live ? "Now, following the clock" : capital(fromnow(f.s.at - f.now));
		if (f.s.playing)
			status = std::format("\U0000f04b  {}, {}", capital(speeds[f.s.speed].name), fromnow(f.s.at - f.now));
		label(f, f.s.live || f.s.playing ? f.k.accent : f.k.muted, status, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y,
		      maxw);
	}
	for (int i = 0; i < nviews; i++) {
		int state = static_cast<int>(f.s.view) == i ? DV_CHOSEN
		            : dv_in(l.tabs[i], f.s.px, f.s.py) ? DV_HOT | DV_BORDERED
		                                               : DV_BORDERED;
		dv_button(f.cr, &f.t, font, l.tabs[i], names[i], DV_BODY, state);
	}
}

// ---------------------------------------------------------------- orbit

// The Sun kept to the left, the Earth in the middle: the Moon goes round
// once a month, counterclockwise as seen from the north.
void
draworbit(Frame &f, const DvRect &v)
{
	static const double dash[] = {2, 4};
	cairo_t *cr = f.cr;
	const Lunation &lun = f.sky.lun;
	const Col &light = f.k.light;
	Orbit o = orbitgeo(v);
	double cap = lineh(f, DV_CAPTION);

	// the Sun's light, drawn once a size and theme: a radial gradient over
	// the card took most of a frame
	static cairo_surface_t *glow;
	static double glowkey[6];
	double sx, sy, key[6] = {v.w, v.h, light[0], light[1], light[2], 0};
	cairo_surface_get_device_scale(cairo_get_group_target(cr), &sx, &sy);
	key[5] = sx;
	if (!glow || !std::equal(key, key + 6, glowkey)) {
		if (glow)
			cairo_surface_destroy(glow);
		glow = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dv_pixels(v.w, sx), dv_pixels(v.h, sx));
		cairo_surface_set_device_scale(glow, sx, sx);
		cairo_t *g = cairo_create(glow);
		cairo_pattern_t *p = cairo_pattern_create_radial(-140, o.cy - v.y, 0, -140, o.cy - v.y, v.w * 0.6);
		cairo_pattern_add_color_stop_rgba(p, 0, light[0], light[1], light[2], 0.22);
		cairo_pattern_add_color_stop_rgba(p, 1, light[0], light[1], light[2], 0);
		cairo_set_source(g, p);
		cairo_paint(g);
		cairo_pattern_destroy(p);
		cairo_destroy(g);
		std::copy(key, key + 6, glowkey);
	}
	cairo_set_source_surface(cr, glow, v.x, v.y);
	cairo_paint(cr);
	label(f, light, "\u2190 the Sun", DV_BODYSMALL, PANGO_WEIGHT_BOLD, v.x + 14, v.y + 12, 0, DV_LEFT, 0.75);

	// its mean distance
	cairo_set_dash(cr, dash, 2, 0);
	cairo_set_line_width(cr, 1);
	paint(cr, light, 0.16);
	arc(cr, o.cx, o.cy, o.r, 0, 2 * M_PI);
	cairo_stroke(cr);
	cairo_set_dash(cr, nullptr, 0, 0);

	// this month's path, brighter where the Moon is north of the Sun's plane
	const int n = 180;
	std::vector<std::array<double, 3>> path(n + 1);
	for (int i = 0; i <= n; i++) {
		Ms t = lun.start + (lun.end - lun.start) * i / n;
		DvBody m;
		dv_moonpos(dv_jde(t), &m);
		orbitmoon(o, t, &path[i][0], &path[i][1]);
		path[i][2] = m.lat;
	}
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	for (int i = 0, from = 0; i < n; i++) {
		bool north = path[from][2] + path[from + 1][2] > 0;
		if (i + 1 < n && (path[i + 1][2] + path[i + 2][2] > 0) == north)
			continue;
		cairo_move_to(cr, path[from][0], path[from][1]);
		for (int k = from + 1; k <= i + 1; k++)
			cairo_line_to(cr, path[k][0], path[k][1]);
		paint(cr, light, north ? 0.8 : 0.3);
		cairo_set_line_width(cr, north ? 2 : 1.2);
		cairo_stroke(cr);
		from = i + 1;
	}
	// where it crosses the plane: an eclipse needs a new or full moon there
	for (int i = 0; i < n; i++) {
		double a = path[i][2], b = path[i + 1][2];
		if ((a > 0) == (b > 0))
			continue;
		double k = a / (a - b), x = path[i][0] + (path[i + 1][0] - path[i][0]) * k;
		double y = path[i][1] + (path[i + 1][1] - path[i][1]) * k;
		cairo_set_dash(cr, dash, 2, 0);
		paint(cr, light, 0.3);
		cairo_set_line_width(cr, 1);
		cairo_move_to(cr, o.cx, o.cy);
		cairo_line_to(cr, x, y);
		cairo_stroke(cr);
		cairo_set_dash(cr, nullptr, 0, 0);
		cairo_move_to(cr, x, y - 5);
		cairo_line_to(cr, x + 5, y);
		cairo_line_to(cr, x, y + 5);
		cairo_line_to(cr, x - 5, y);
		cairo_close_path(cr);
		paint(cr, f.k.card);
		cairo_fill_preserve(cr);
		paint(cr, light, 0.9);
		cairo_set_line_width(cr, 1.2);
		cairo_stroke(cr);
	}

	// its nearest and farthest this month
	for (const auto &a : lun.apsides) {
		double x, y;
		orbitmoon(o, a.at, &x, &y);
		double dx = o.cx - x, dy = o.cy - y, d = std::hypot(dx, dy);
		paint(cr, light, 0.9);
		arc(cr, x, y, 2.5, 0, 2 * M_PI);
		cairo_fill(cr);
		label(f, light, a.perigee ? "nearest" : "farthest", DV_CAPTION, PANGO_WEIGHT_NORMAL, x + dx / d * 34,
		      y + dy / d * 34 - cap / 2, 0, DV_CENTER, 0.6);
	}

	// the phases round it, as they look from the Earth
	static const char *names[] = {"New", "First quarter", "Full", "Last quarter"};
	for (int i = 0; i < 8; i++) {
		double e = i * 45 * deg, rr = o.r + 38;
		double x = o.cx - std::cos(e) * rr, y = o.cy + std::sin(e) * rr;
		moonicon(cr, x, y, 8, i / 8.0, light.data());
		if (i % 2)
			continue;
		if (i % 4 == 0)
			label(f, light, names[i / 2], DV_CAPTION, PANGO_WEIGHT_NORMAL, x, y + 12, 0, DV_CENTER, 0.6);
		else
			label(f, light, names[i / 2], DV_CAPTION, PANGO_WEIGHT_NORMAL, x + 14, y - cap / 2, 0, DV_LEFT, 0.6);
	}

	// the Earth, lit from the left
	double mx, my;
	orbitmoon(o, f.s.at, &mx, &my);
	paint(cr, light, 0.14);
	cairo_set_line_width(cr, 1);
	cairo_move_to(cr, o.cx, o.cy);
	cairo_line_to(cr, mx, my);
	cairo_stroke(cr);
	paint(cr, mix(f.k.accent, f.k.night, 0.7));
	arc(cr, o.cx, o.cy, 13, 0, 2 * M_PI);
	cairo_fill(cr);
	paint(cr, f.k.accent);
	arc(cr, o.cx, o.cy, 13, M_PI / 2, 3 * M_PI / 2);
	cairo_fill(cr);
	label(f, light, "Earth", DV_CAPTION, PANGO_WEIGHT_NORMAL, o.cx, o.cy + 17, 0, DV_CENTER, 0.6);

	// and the Moon, its near side to the Earth, lit from the left
	if (face::ready()) {
		double d = std::hypot(o.cx - mx, o.cy - my);
		face::Light sunlit;
		sunlit.sun[0] = -1;
		sunlit.sun[2] = 0;
		sunlit.phaseangle = 90;
		sunlit.dark = 0.15;
		drawface(cr, mx, my, 9, face::fromabove((o.cx - mx) / d, (o.cy - my) / d), sunlit, 1);
	} else {
		paint(cr, mix(light, f.k.night, 0.7));
		arc(cr, mx, my, 9, 0, 2 * M_PI);
		cairo_fill(cr);
		paint(cr, light);
		arc(cr, mx, my, 9, M_PI / 2, 3 * M_PI / 2);
		cairo_fill(cr);
	}
	if (f.s.drag == Drag::Orbit || std::hypot(f.s.px - mx, f.s.py - my) < 18) {
		paint(cr, f.k.accent);
		cairo_set_line_width(cr, 2);
		arc(cr, mx, my, 13, 0, 2 * M_PI);
		cairo_stroke(cr);
	}

	double y = v.y + v.h - 12 - cap;
	auto ec = std::find_if(lun.quarters.begin(), lun.quarters.end(), [](const Quarter &q) { return q.eclipse; });
	if (ec != lun.quarters.end()) {
		label(f, light,
		      std::format("An eclipse this month: the {} moon falls where the path crosses the Sun's plane \u25c7.",
		                  ec->q == 0 ? "new" : "full"),
		      DV_CAPTION, PANGO_WEIGHT_NORMAL, v.x + 14, y, v.w - 28, DV_LEFT, 0.8);
		y -= cap + 2;
	}
	label(f, light, "Seen from above the north pole. Sizes not to scale. Drag the Moon to move in time.", DV_CAPTION,
	      PANGO_WEIGHT_NORMAL, v.x + 14, y, v.w - 28, DV_LEFT, 0.55);
}

// -------------------------------------------------------------- tonight

struct Patch {
	double lat, lon, km;
};

// The maria near enough, as circles whose union takes their shapes, in
// selenographic degrees (east toward Crisium) and kilometres.
constexpr Patch maria[] = {
	{33, -16, 540},      // Imbrium
	{45, -31, 120},      // Sinus Iridum
	{12, -9, 130},       // Sinus Aestuum
	{45, -45, 220},      // Oceanus Procellarum
	{35, -50, 330},
	{22, -52, 380},
	{8, -48, 380},
	{-4, -42, 280},
	{-10, -50, 200},
	{0, -60, 250},
	{15, -66, 300},
	{30, -63, 260},
	{8, -31, 230},       // Insularum
	{12, -22, 150},
	{-10, -23, 170},     // Cognitum
	{-21, -17, 280},     // Nubium
	{-17, -10, 180},
	{-24.4, -38.6, 190}, // Humorum
	{28, 17.5, 340},     // Serenitatis
	{38, 29, 170},       // Lacus Somniorum
	{13.3, 3.6, 120},    // Vaporum
	{2.4, 1.7, 150},     // Sinus Medii
	{12, 28, 280},       // Tranquillitatis
	{5, 35, 260},
	{0, 25, 160},
	{13, 40, 170},
	{17, 59, 270},       // Crisium
	{1, 65, 70},         // Spumans
	{7, 69, 110},        // Undarum
	{-2, 51, 200},       // Fecunditatis
	{-10, 52, 220},
	{-17, 50, 140},
	{-15.2, 35.5, 165},  // Nectaris
	{58, -40, 140},      // Frigoris
	{58, -30, 150},
	{58, -20, 150},
	{58, -10, 150},
	{58, 0, 150},
	{57, 10, 150},
	{57, 20, 140},
	{56, 30, 130},
	{55, 40, 110},
	{57, 81, 140},       // Humboldtianum
	{1.3, 87.5, 180},    // Smythii
	{13.3, 86.1, 200},   // Marginis
	{-38.9, 93, 280},    // Australe
	{-19.4, -92.8, 160}, // Orientale
	{-5.2, -68.6, 90},   // Grimaldi
	{51.6, -9.4, 50},    // Plato
};
// The brightest young craters: Tycho, Copernicus, Kepler, Aristarchus.
constexpr Patch craters[] = {{-43.3, -11.4, 40}, {9.6, -20.1, 45}, {8.1, -38.0, 25}, {23.7, -47.4, 25}};

// The Moon as it looks on a disc of radius r: its north pole at position
// angle axis and its bright limb at limb (both from the top of the
// picture), turned by libration, lit at its phase angle, and the Earth's
// shadow on it in an eclipse.
void
drawdisc(Frame &f, double cx, double cy, double r, double axis, double limb)
{
	cairo_t *cr = f.cr;
	const Sky &sky = f.sky;
	if (face::ready()) {
		double i = sky.look.phaseangle * deg, b = limb * deg;
		face::Light l;
		// toward the Sun: the bright limb's side, as far round as the phase angle
		l.sun[0] = -std::sin(b) * std::sin(i);
		l.sun[1] = -std::cos(b) * std::sin(i);
		l.sun[2] = std::cos(i);
		l.phaseangle = sky.look.phaseangle;
		// the Earth seen from the Moon is full at new moon, and its light
		// falls off faster than its lit part
		l.dark = 0.02 * std::pow((1 - std::cos(i)) / 2, 2.5);
		if (sky.shadowsep < sky.penumbra + sky.look.radius) {
			l.shadow = true;
			l.sx = std::sin(b) * sky.shadowsep / sky.look.radius;
			l.sy = std::cos(b) * sky.shadowsep / sky.look.radius;
			l.umbra = sky.umbra / sky.look.radius;
			l.penumbra = sky.penumbra / sky.look.radius;
		}
		// low in the sky, through more air, it reddens (Kasten and Young's
		// air mass; the eye keeps its brightness)
		if (f.place.known && sky.alt > 0) {
			double h = sky.alt, mass = 1 / (std::sin(h * deg) + 0.50572 * std::pow(h + 6.07995, -1.6364));
			const double redder[3] = {0, 0.04, 0.12};
			for (int c = 0; c < 3; c++)
				l.air[c] = std::exp(-redder[c] * (mass - 1));
		}
		// on the sky, its light added to the sky's
		std::copy(f.k.card.begin(), f.k.card.end(), l.sky);
		if (!f.s.playing) {
			drawface(cr, cx, cy, r, face::fromearth(sky.look.libl, sky.look.libb, axis), l, 2);
			return;
		}
		// moving, it is made north up and turned as it's drawn, its
		// libration rounded to a fifth of a pixel, so the surface under it
		// is kept from frame to frame and only its light changes
		double p = axis * deg, c = std::cos(p), s = std::sin(p);
		auto turned = [&](double &x, double &y) {
			double tx = x * c - y * s;
			y = x * s + y * c;
			x = tx;
		};
		turned(l.sun[0], l.sun[1]);
		turned(l.sx, l.sy);
		auto round = [](double v) { return std::round(v / 0.05) * 0.05; };
		drawface(cr, cx, cy, r, face::fromearth(round(sky.look.libl), round(sky.look.libb), 0), l, 2, 0.6, -p);
		return;
	}
	const Col &light = f.k.light, &night = f.k.night;
	double bl = sky.look.libb * deg, ll = sky.look.libl * deg, p = axis * deg;
	double ex = std::cos(p), ey = -std::sin(p), nx = -std::sin(p), ny = -std::cos(p);
	double cb = std::cos(bl), sb = std::sin(bl), cl = std::cos(ll), sl = std::sin(ll);

	// a point on the Moon (x toward its mean Earth-facing point, y east, z
	// north) on the picture; behind, onto the limb
	auto project = [&](const double v[3], double &sx, double &sy) {
		double depth = cb * cl * v[0] + cb * sl * v[1] + sb * v[2];
		double e = -sl * v[0] + cl * v[1];
		double n = -sb * cl * v[0] - sb * sl * v[1] + cb * v[2];
		if (depth < 0) {
			double h = std::hypot(e, n);
			if (h > 0)
				e /= h, n /= h;
		}
		sx = cx + r * (e * ex + n * nx);
		sy = cy + r * (e * ey + n * ny);
		return depth >= 0;
	};
	// a patch's outline added to the path, if any of it is in view
	auto outline = [&](const Patch &c, double scale) {
		double la = c.lat * deg, lo = c.lon * deg, rho = c.km * scale / 1737.4;
		double mid[3] = {std::cos(la) * std::cos(lo), std::cos(la) * std::sin(lo), std::sin(la)};
		double east[3] = {-std::sin(lo), std::cos(lo), 0};
		double north[3] = {-std::sin(la) * std::cos(lo), -std::sin(la) * std::sin(lo), std::cos(la)};
		// within half a pixel of a circle at the sizes drawn
		int steps = c.km * scale > 60 ? 24 : 10;
		double pts[24][2];
		bool seen = false;
		for (int i = 0; i < steps; i++) {
			double a = 2 * M_PI * i / steps, v[3];
			for (int j = 0; j < 3; j++)
				v[j] = std::cos(rho) * mid[j] + std::sin(rho) * (std::cos(a) * east[j] + std::sin(a) * north[j]);
			seen |= project(v, pts[i][0], pts[i][1]);
		}
		if (!seen)
			return;
		cairo_move_to(cr, pts[0][0], pts[0][1]);
		for (int i = 1; i < steps; i++)
			cairo_line_to(cr, pts[i][0], pts[i][1]);
		cairo_close_path(cr);
	};
	auto patch = [&](const Patch &c, double scale, const Col &ink, double alpha) {
		cairo_new_path(cr);
		outline(c, scale);
		paint(cr, ink, alpha);
		cairo_fill(cr);
	};

	cairo_save(cr);
	arc(cr, cx, cy, r, 0, 2 * M_PI);
	paint(cr, mix(light, night, 0.1));
	cairo_fill_preserve(cr);
	cairo_clip(cr);
	// the maria, soft-edged: each ring is one fill of them all at a size,
	// so where they overlap isn't darker (all go round the same way, and
	// the winding rule joins them)
	Col sea = mix(light, night, 0.55);
	static const struct {
		double scale, alpha;
	} rings[] = {{1.14, 0.08}, {1.06, 0.14}, {1.0, 0.45}};
	for (const auto &ring : rings) {
		cairo_new_path(cr);
		for (const auto &m : maria)
			outline(m, ring.scale);
		paint(cr, sea, ring.alpha);
		cairo_fill(cr);
	}
	// small craters for the highlands' grain, always in the same places
	static const std::vector<Patch> grain = [] {
		std::vector<Patch> g;
		unsigned seed = 12345;
		auto next = [&seed] { return (seed = seed * 1103515245 + 12345) / 4294967296.0; };
		for (int i = 0; i < 140; i++) {
			double lat = std::asin(2 * next() - 1) / deg, lon = next() * 200 - 100;
			g.push_back({lat, lon, 12 + 40 * next() * next()});
		}
		return g;
	}();
	cairo_new_path(cr);
	for (const auto &c : grain)
		outline(c, 1);
	paint(cr, night, 0.07);
	cairo_fill(cr);
	patch({-43.3, -11.4, 150}, 1, light, 0.14);
	for (const auto &c : craters)
		patch(c, 1, light, 0.85);

	// the Earth's shadow, when the Moon is in it
	if (sky.shadowsep < sky.penumbra + sky.look.radius) {
		double pa = (limb + 180) * deg, k = r / sky.look.radius;
		double sx = cx - std::sin(pa) * sky.shadowsep * k, sy = cy - std::cos(pa) * sky.shadowsep * k;
		arc(cr, sx, sy, sky.penumbra * k, 0, 2 * M_PI);
		paint(cr, night, 0.3);
		cairo_fill(cr);
		arc(cr, sx, sy, sky.umbra * k, 0, 2 * M_PI);
		paint(cr, mix(f.k.urgent, night, 0.5), 0.82);
		cairo_fill(cr);
	}

	// the night side, lit faintly by the Earth: the disc less the lit part,
	// in a frame turned so x points at the Sun. Twice softer just inside the
	// terminator.
	double toward = std::atan2(-std::cos(limb * deg), -std::sin(limb * deg));
	auto shade = [&](double i, double alpha) {
		cairo_new_path(cr);
		arc(cr, cx, cy, r, 0, 2 * M_PI);
		cairo_new_sub_path(cr);
		cairo_save(cr);
		cairo_translate(cr, cx, cy);
		cairo_rotate(cr, toward);
		arc(cr, 0, 0, r, -M_PI / 2, M_PI / 2);
		for (int k = 0; k <= 64; k++) {
			double t = M_PI / 2 - M_PI * k / 64;
			cairo_line_to(cr, -std::cos(i) * std::cos(t) * r, std::sin(t) * r);
		}
		cairo_close_path(cr);
		cairo_restore(cr);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
		paint(cr, night, alpha);
		cairo_fill(cr);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
	};
	double i = sky.look.phaseangle * deg;
	shade(i + 5 * deg, 0.12);
	shade(i + 2.5 * deg, 0.16);
	shade(i, 0.78);
	cairo_restore(cr);

	paint(cr, light, 0.15);
	cairo_set_line_width(cr, 1);
	arc(cr, cx, cy, r, 0, 2 * M_PI);
	cairo_stroke(cr);
}

// The Moon's height over a day, the shown time in the middle.
void
drawaltitude(Frame &f, const DvRect &c)
{
	cairo_t *cr = f.cr;
	const Col &light = f.k.light;
	Ms from = f.s.at - 12 * hourms, span = 24 * hourms;
	auto X = [&](Ms t) { return c.x + c.w * static_cast<double>(t - from) / span; };
	auto Y = [&](double alt) { return c.y + c.h * (90 - std::clamp(alt, -30.0, 90.0)) / 120; };
	const int n = 144;
	double cap = lineh(f, DV_CAPTION);

	// day and twilight behind it, a rectangle a run
	std::array<int, n + 1> sky;
	for (int i = 0; i < n; i++) {
		double s = sunalt(from + span * (2 * i + 1) / (2 * n), f.place);
		sky[i] = s > -0.833 ? 2 : s > -12 ? 1 : 0;
	}
	sky[n] = -1;
	for (int i = 0, from = 0; i <= n; i++) {
		if (i < n && sky[i] == sky[from])
			continue;
		if (sky[from]) {
			paint(cr, light, sky[from] == 2 ? 0.13 : 0.06);
			cairo_rectangle(cr, c.x + c.w * from / n, c.y, c.w * (i - from) / n, c.h);
			cairo_fill(cr);
		}
		from = i;
	}
	paint(cr, light, 0.35);
	cairo_rectangle(cr, c.x, Y(0), c.w, 1);
	cairo_fill(cr);
	label(f, light, "horizon", DV_CAPTION, PANGO_WEIGHT_NORMAL, c.x + 4, Y(0) + 2, 0, DV_LEFT, 0.5);

	std::array<double, n + 1> alt;
	for (int i = 0; i <= n; i++)
		alt[i] = dv_moonalt(from + span * i / n, f.place.lat, f.place.lon);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	for (int i = 0, from = 0; i < n; i++) {
		bool up = alt[from] + alt[from + 1] > 0;
		if (i + 1 < n && (alt[i + 1] + alt[i + 2] > 0) == up)
			continue;
		cairo_move_to(cr, c.x + c.w * from / n, Y(alt[from]));
		for (int k = from + 1; k <= i + 1; k++)
			cairo_line_to(cr, c.x + c.w * k / n, Y(alt[k]));
		paint(cr, light, up ? 0.9 : 0.3);
		cairo_set_line_width(cr, up ? 2 : 1.2);
		cairo_stroke(cr);
		from = i + 1;
	}
	Ms rise, set;
	dv_moonrise(from, from + span, f.place.lat, f.place.lon, &rise, &set);
	for (auto [t, word] : {std::pair{rise, "rises"}, std::pair{set, "sets"}}) {
		if (!t)
			continue;
		double x = X(t);
		paint(cr, light);
		arc(cr, x, Y(0), 3, 0, 2 * M_PI);
		cairo_fill(cr);
		label(f, light, std::format("{} {}", word, fmttime(t, "%H:%M")), DV_CAPTION, PANGO_WEIGHT_NORMAL,
		      std::clamp(x, c.x + 40, c.x + c.w - 40), Y(0) - cap - 5, 0, DV_CENTER, 0.8);
	}
	paint(cr, f.k.accent);
	cairo_rectangle(cr, X(f.s.at) - 1, c.y, 2, c.h);
	cairo_fill(cr);

	// every third hour along the bottom
	for (Ms t = localday(from).first; t <= from + span; t += hourms) {
		int h = std::atoi(fmttime(t, "%H").c_str());
		if (t < from || h % 3)
			continue;
		label(f, light, fmttime(t, "%H:00"), DV_CAPTION, PANGO_WEIGHT_NORMAL, X(t), c.y + c.h + 3, 0, DV_CENTER, 0.55);
	}
}

// The Moon as it looks from here, the zenith up, and its day.
void
drawtonight(Frame &f, const DvRect &v)
{
	const Sky &sky = f.sky;
	const Col &light = f.k.light;
	bool placed = f.place.known;
	double cap = lineh(f, DV_CAPTION), small = lineh(f, DV_BODYSMALL);
	double chart = placed ? 140 : 40;
	double r = std::max(40.0, std::min(v.w - 80, v.h - chart - 80) / 2);
	double cx = v.x + v.w / 2, cy = v.y + 22 + r;
	double up = placed ? sky.q : 0; // the position angle drawn at the top

	drawdisc(f, cx, cy, r, sky.look.axis - up, sky.look.limb - up);
	if (placed && sky.alt < 0) {
		paint(f.cr, f.k.card, 0.45);
		arc(f.cr, cx, cy, r + 1);
		cairo_fill(f.cr);
	}

	double y = cy + r + 12;
	std::string from = placed ? std::format("From {}, the zenith up", f.place.name)
	                          : "From the Earth's centre, celestial north up";
	if (placed)
		from += sky.alt > 0 ? std::format(": {:.0f}\u00b0 high in the {}", sky.alt, compass(sky.az))
		                    : ": below the horizon";
	label(f, light, from, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, cx, y, v.w - 28, DV_CENTER, 0.85);
	y += small + 2;
	label(f, light,
	      std::format("Tilted to show {:.1f}\u00b0 more of its {} edge and {:.1f}\u00b0 of its {}", std::fabs(sky.look.libl),
	                  sky.look.libl >= 0 ? "east" : "west", std::fabs(sky.look.libb),
	                  sky.look.libb >= 0 ? "north" : "south"),
	      DV_CAPTION, PANGO_WEIGHT_NORMAL, cx, y, v.w - 28, DV_CENTER, 0.55);
	y += cap + 18;
	if (placed)
		drawaltitude(f, {v.x + 28, y, v.w - 56, v.y + v.h - 20 - cap - y});
	else
		label(f, light, "Add your city to Elsewhen, or start with --place lat,lon, to see it from where you are.",
		      DV_CAPTION, PANGO_WEIGHT_NORMAL, cx, y, v.w - 28, DV_CENTER, 0.7);
}

// -------------------------------------------------------------- jupiter

// Jupiter and its moons as binoculars show them, north up and west to the
// right, and their paths over the coming days, time running down.
void
drawjupiter(Frame &f, const DvRect &v)
{
	cairo_t *cr = f.cr;
	const Jove &j = *f.jove;
	const Col &light = f.k.light;
	auto ink = mooninks(f.k, true);
	double cx = v.x + v.w / 2, y0 = v.y + 60, s = (v.w - 80) / 2 / 28.0, cap = lineh(f, DV_CAPTION);

	auto planet = [&](double y) {
		cairo_save(cr);
		cairo_translate(cr, cx, y);
		cairo_scale(cr, s, s * 0.935);
		arc(cr, 0, 0, 1, 0, 2 * M_PI);
		cairo_restore(cr);
	};
	auto moon = [&](int i) {
		paint(cr, ink[i]);
		arc(cr, cx + j.sats[i].x * s, y0 - j.sats[i].y * s, 3.4, 0, 2 * M_PI);
		cairo_fill(cr);
	};
	for (int i = 0; i < 4; i++)
		if (!j.sats[i].front)
			moon(i);
	planet(y0);
	paint(cr, mix(light, f.k.night, 0.08));
	cairo_fill_preserve(cr);
	cairo_save(cr);
	cairo_clip(cr);
	paint(cr, mix(light, f.k.urgent, 0.35), 0.45);
	for (double b : {-0.32, 0.18}) {
		cairo_rectangle(cr, cx - s, y0 + b * s, 2 * s, 0.16 * s);
		cairo_fill(cr);
	}
	cairo_restore(cr);
	for (int i = 0; i < 4; i++)
		if (j.sats[i].front)
			moon(i);

	// their names above, or below where that would touch the one before
	std::array<int, 4> order{0, 1, 2, 3};
	std::sort(order.begin(), order.end(), [&](int a, int b) { return j.sats[a].x < j.sats[b].x; });
	double ends[2] = {-1e9, -1e9}; // where the last name above and below ended
	for (int i : order) {
		double x = cx + j.sats[i].x * s, half = dv_textwidth(cr, font, moonnames[i], DV_CAPTION, PANGO_WEIGHT_BOLD) / 2;
		int below = x - half < ends[0] + 6 && x - half >= ends[1] + 6;
		ends[below] = x + half;
		label(f, ink[i], moonnames[i], DV_CAPTION, PANGO_WEIGHT_BOLD, x, below ? y0 + 9 : y0 - 9 - cap, 0, DV_CENTER);
	}
	label(f, light, "east", DV_CAPTION, PANGO_WEIGHT_NORMAL, v.x + 14, y0 - cap / 2, 0, DV_LEFT, 0.5);
	label(f, light, "west", DV_CAPTION, PANGO_WEIGHT_NORMAL, v.x + v.w - 14, y0 - cap / 2, 0, DV_RIGHT, 0.5);

	// the days ahead
	double top = y0 + 40, bottom = v.y + v.h - 22 - cap, h = bottom - top;
	Ms span = jupiterdays * dayms;
	auto Y = [&](Ms t) { return top + h * static_cast<double>(t - f.s.at) / span; };
	paint(cr, light, 0.08);
	cairo_rectangle(cr, cx - s, top, 2 * s, h);
	cairo_fill(cr);
	for (Ms d = localday(f.s.at).second; d < f.s.at + span; d = localday(d + 12 * hourms).second) {
		paint(cr, light, 0.12);
		cairo_rectangle(cr, v.x + 64, Y(d), v.w - 78, 1);
		cairo_fill(cr);
		label(f, light, fmttime(d + 12 * hourms, "%a %-d"), DV_CAPTION, PANGO_WEIGHT_NORMAL, v.x + 14, Y(d) - cap / 2,
		      0, DV_LEFT, 0.6);
	}
	const int n = jupiterdays * 96;
	std::vector<std::array<DvSatellite, 4>> at(n + 1);
	for (int i = 0; i <= n; i++)
		dv_galilean(dv_jde(f.s.at + span * i / n), at[i].data(), nullptr);
	cairo_set_line_width(cr, 1.6);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	for (int m = 0; m < 4; m++) {
		bool drawing = false;
		for (int i = 0; i <= n; i++) {
			const DvSatellite &p = at[i][m];
			bool hidden = !p.front && p.x * p.x + (p.y / 0.935) * (p.y / 0.935) < 1;
			double x = cx + p.x * s, y = top + h * i / n;
			if (hidden)
				drawing = false;
			else if (drawing)
				cairo_line_to(cr, x, y);
			else
				cairo_move_to(cr, x, y), drawing = true;
		}
		paint(cr, ink[m], 0.9);
		cairo_stroke(cr);
	}
	label(f, light,
	      std::format("North up, west to the right, as binoculars show them. Down: the next {} days.", jupiterdays),
	      DV_CAPTION, PANGO_WEIGHT_NORMAL, v.x + 14, v.y + v.h - 12 - cap, v.w - 28, DV_LEFT, 0.55);
}

// ------------------------------------------------------------------ side

void
drawhere(Frame &f, double x, double &y, double w)
{
	double small = lineh(f, DV_BODYSMALL);

	y += dv_header(f.cr, &f.t, font, f.place.known ? ("HERE, " + upper(f.place.name)).c_str() : "HERE", x, y) + 4;
	if (!f.place.known) {
		label(f, f.k.muted, "Unknown: add your city to Elsewhen,", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y, w);
		y += small + 1;
		label(f, f.k.muted, "or start with --place lat,lon.", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y, w);
		y += small;
	}
}

void
drawmoonside(Frame &f, const DvRect &r)
{
	cairo_t *cr = f.cr;
	const Sky &sky = f.sky;
	double x = r.x, y = r.y, w = r.w, body = lineh(f, DV_BODY), small = lineh(f, DV_BODYSMALL);

	label(f, f.k.fg, phasename(sky.look.phase), DV_DISPLAY, PANGO_WEIGHT_BOLD, x, y - 2, w);
	y += lineh(f, DV_DISPLAY);
	label(f, f.k.muted, std::format("{:.0f}% lit, {:.1f} days old", sky.look.lit * 100, sky.age), DV_BODY,
	      PANGO_WEIGHT_NORMAL, x, y, w);
	y += body;
	separator(f, x, y, w);

	y += dv_header(cr, &f.t, font, "DISTANCE", x, y) + 4;
	label(f, f.k.fg, thousands(sky.look.dist) + " km", DV_SUBTITLE, PANGO_WEIGHT_BOLD, x, y, w);
	label(f, f.k.muted, std::format("{:.1f}\u2032 across", sky.look.radius * 120), DV_BODYSMALL, PANGO_WEIGHT_NORMAL,
	      x + w, y + 1, 0, DV_RIGHT);
	y += lineh(f, DV_SUBTITLE) + 9;
	double g = std::clamp((sky.look.dist - nearestkm) / (farthestkm - nearestkm), 0.0, 1.0);
	dv_rgba(cr, f.t.fg, 0.18);
	cairo_rectangle(cr, x, y - 1, w, 2);
	cairo_fill(cr);
	paint(cr, f.k.accent);
	arc(cr, x + 5 + g * (w - 10), y, 5, 0, 2 * M_PI);
	cairo_fill(cr);
	y += 8;
	label(f, f.k.muted, "nearest", DV_CAPTION, PANGO_WEIGHT_NORMAL, x, y);
	label(f, f.k.muted, "farthest", DV_CAPTION, PANGO_WEIGHT_NORMAL, x + w, y, 0, DV_RIGHT);
	y += lineh(f, DV_CAPTION);
	separator(f, x, y, w);

	// the phases and the nearest and farthest to come, in their order
	struct Row {
		Ms at;
		int kind; // a quarter, 4 perigee, 5 apogee
		std::string name;
		bool eclipse;
	};
	std::vector<Row> rows;
	for (const auto &q : sky.next)
		rows.push_back({q.at, q.q, quartername(q.q), q.eclipse != DV_NOECLIPSE});
	if (sky.perigee)
		rows.push_back({sky.perigee->at, 4, "Nearest, " + thousands(sky.perigee->km) + " km", false});
	if (sky.apogee)
		rows.push_back({sky.apogee->at, 5, "Farthest, " + thousands(sky.apogee->km) + " km", false});
	std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.at < b.at; });
	y += dv_header(cr, &f.t, font, "COMING", x, y) + 4;
	for (const auto &row : rows) {
		double cy = y + body / 2;
		if (row.kind < 4) {
			moonicon(cr, x + 7, cy, 6, row.kind / 4.0, f.t.fg);
			if (row.eclipse) {
				paint(cr, f.k.urgent);
				cairo_set_line_width(cr, 1.5);
				arc(cr, x + 7, cy, 8.5, 0, 2 * M_PI);
				cairo_stroke(cr);
			}
		} else {
			paint(cr, f.k.fg, 0.8);
			cairo_set_line_width(cr, 1.2);
			arc(cr, x + 7, cy, 3.5, 0, 2 * M_PI);
			if (row.kind == 4)
				cairo_fill(cr);
			else
				cairo_stroke(cr);
		}
		label(f, f.k.fg, row.name, DV_BODY, PANGO_WEIGHT_NORMAL, x + 22, y, w * 0.55);
		label(f, f.k.muted, when(row.at, f.s.at), DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x + w, y + (body - small) / 2, 0,
		      DV_RIGHT);
		y += body + 6;
	}
	y -= 6;

	if (sky.eclipse) {
		const Quarter &e = *sky.eclipse;
		separator(f, x, y, w);
		y += dv_header(cr, &f.t, font, "NEXT ECLIPSE", x, y) + 4;
		label(f, f.k.fg, eclipsename(e.eclipse), DV_BODY, PANGO_WEIGHT_BOLD, x, y, w);
		y += body + 2;
		Ms days = (e.at - f.s.at) / dayms;
		label(f, f.k.muted, when(e.at, f.s.at), DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y, w);
		label(f, f.k.muted, days > 1 ? std::format("in {} days", days) : fromnow(e.at - f.s.at), DV_BODYSMALL,
		      PANGO_WEIGHT_NORMAL, x + w, y, 0, DV_RIGHT);
		y += small + 1;
		std::string where = e.eclipse == DV_PARTIALSOLAR ? "Seen from part of the Earth"
		                    : e.eclipse > DV_PARTIALSOLAR ? "Seen only along its narrow path"
		                    : !f.place.known          ? "Seen wherever the Moon is up"
		                    : f.sky.eclipseup         ? "The Moon is up here then"
		                                              : "The Moon is down here then";
		label(f, f.k.muted, where, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y, w);
		y += small;
	}

	separator(f, x, y, w);
	drawhere(f, x, y, w);
	if (f.place.known) {
		label(f, f.k.fg,
		      sky.alt > 0 ? std::format("Up, {:.0f}\u00b0 high in the {}", sky.alt, compass(sky.az)) : "Below the horizon",
		      DV_BODY, PANGO_WEIGHT_NORMAL, x, y, w);
		y += body + 2;
		std::string rise = sky.rise ? "rises " + fmttime(sky.rise, "%H:%M") : "doesn't rise";
		std::string set = sky.set ? "sets " + fmttime(sky.set, "%H:%M") : "doesn't set";
		bool setfirst = sky.set && (!sky.rise || sky.set < sky.rise);
		label(f, f.k.muted, capital(setfirst ? set + ", " + rise : rise + ", " + set) + " that day", DV_BODYSMALL,
		      PANGO_WEIGHT_NORMAL, x, y, w);
	}
}

void
drawjupiterside(Frame &f, const DvRect &r)
{
	cairo_t *cr = f.cr;
	const Jove &j = *f.jove;
	auto ink = mooninks(f.k, false);
	double x = r.x, y = r.y, w = r.w, body = lineh(f, DV_BODY), small = lineh(f, DV_BODYSMALL);

	label(f, f.k.fg, "Jupiter", DV_DISPLAY, PANGO_WEIGHT_BOLD, x, y - 2, w);
	y += lineh(f, DV_DISPLAY);
	label(f, f.k.muted, std::format("{:.2f} au away; its light takes {:.0f} minutes", j.au, j.au * 8.3167), DV_BODY,
	      PANGO_WEIGHT_NORMAL, x, y, w);
	y += body;
	separator(f, x, y, w);

	drawhere(f, x, y, w);
	if (j.placed) {
		label(f, f.k.fg,
		      j.alt > 0 ? std::format("Up, {:.0f}\u00b0 high in the {}", j.alt, compass(j.az)) : "Below the horizon",
		      DV_BODY, PANGO_WEIGHT_NORMAL, x, y, w);
		y += body + 2;
		if (j.cross) {
			label(f, f.k.muted, std::format("{} {}", j.alt > 0 ? "Sets" : "Rises", when(j.cross, f.s.at)),
			      DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y, w);
			y += small;
		}
	}
	separator(f, x, y, w);

	y += dv_header(cr, &f.t, font, "THE GREAT MOONS", x, y) + 4;
	for (int i = 0; i < 4; i++) {
		const DvSatellite &p = j.sats[i];
		bool over = p.x * p.x + (p.y / 0.935) * (p.y / 0.935) < 1;
		paint(cr, ink[i]);
		arc(cr, x + 6, y + body / 2, 4, 0, 2 * M_PI);
		cairo_fill(cr);
		label(f, f.k.fg, moonnames[i], DV_BODY, PANGO_WEIGHT_NORMAL, x + 20, y, w / 2);
		std::string where = over ? (p.front ? "in front of Jupiter" : "behind Jupiter")
		                         : std::format("{:.1f} radii {}", std::fabs(p.x), p.x > 0 ? "west" : "east");
		label(f, f.k.muted, where, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x + w, y + (body - small) / 2, 0, DV_RIGHT);
		y += body + 6;
	}
	y -= 6;
	separator(f, x, y, w);

	y += dv_header(cr, &f.t, font, "CROSSING JUPITER", x, y) + 4;
	auto ps = passes(f.s.at, f.s.at + 3 * dayms);
	int shown = 0;
	for (const auto &p : ps) {
		if (y + body > r.y + r.h || shown++ == 6)
			break;
		paint(cr, ink[p.moon]);
		arc(cr, x + 6, y + body / 2, 4, 0, 2 * M_PI);
		cairo_fill(cr);
		label(f, f.k.fg, std::format("{} {}", moonnames[p.moon], p.front ? "in front" : "behind"), DV_BODY,
		      PANGO_WEIGHT_NORMAL, x + 20, y, w * 0.5);
		std::string span = p.from <= f.s.at ? (p.to ? "until " + fmttime(p.to, "%H:%M") : "now")
		                   : fmttime(p.from, "%a %H:%M") + (p.to ? "\u2013" + fmttime(p.to, "%H:%M") : "");
		label(f, f.k.muted, span, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x + w, y + (body - small) / 2, 0, DV_RIGHT);
		y += body + 6;
	}
	if (!shown)
		label(f, f.k.muted, "None in the next three days", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y, w);
}

// ------------------------------------------------------------- timeline

// The month from one new moon to the next: its days, phases, nearest and
// farthest, and the time shown.
void
drawtimeline(Frame &f, const Layout &l)
{
	cairo_t *cr = f.cr;
	const DvRect &r = l.timeline;
	const Lunation &lun = f.sky.lun;
	Ms from = lun.start, to = lun.end;
	double ty = r.y + 52, cap = lineh(f, DV_CAPTION), x0 = r.x + 18;
	auto X = [&](Ms t) { return timelinex(r, from, to, t); };

	dv_box(cr, r, DV_RADIUS, f.t.fg, DV_FILLIDLE, 0);
	std::string head = std::format("LUNATION {}", brownlunation(from));
	dv_header(cr, &f.t, font, head.c_str(), x0, r.y + 9);
	label(f, f.k.muted, fmttime(from, "%-d %B") + " to " + fmttime(to, "%-d %B %Y"), DV_CAPTION, PANGO_WEIGHT_NORMAL,
	      x0 + dv_textwidth(cr, font, head.c_str(), DV_CAPTION, PANGO_WEIGHT_BOLD) + 10, r.y + 9 + std::ceil(1.5));

	dv_rgba(cr, f.t.fg, 0.18);
	cairo_rectangle(cr, x0, ty - 1, r.w - 36, 2);
	cairo_fill(cr);
	for (Ms d = localday(from).first, next; d < to; d = next) {
		next = localday(d + 12 * hourms).second;
		if (d > from) {
			dv_rgba(cr, f.t.fg, 0.3);
			cairo_rectangle(cr, X(d) - 0.5, ty + 4, 1, 4);
			cairo_fill(cr);
		}
		Ms mid = d + (next - d) / 2;
		if (mid <= from || mid >= to)
			continue;
		bool first = fmttime(mid, "%-d") == "1";
		label(f, first ? f.k.fg : f.k.muted, fmttime(mid, first ? "%b" : "%-d"), DV_CAPTION,
		      first ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, X(mid), ty + 10, 0, DV_CENTER);
	}

	// what the pointer is over
	bool over = dv_in(r, f.s.px, f.s.py) || f.s.drag == Drag::Timeline;
	std::string tip;
	double tipx = 0, best = 9;

	for (const auto &a : lun.apsides) {
		double x = X(a.at);
		dv_rgba(cr, f.t.fg, 0.7);
		cairo_rectangle(cr, x - 0.5, ty - 13, 1, 6);
		cairo_fill(cr);
		label(f, f.k.muted, a.perigee ? "near" : "far", DV_CAPTION, PANGO_WEIGHT_NORMAL, x, ty - 13 - cap, 0, DV_CENTER);
		if (over && std::fabs(f.s.px - x) < best)
			best = std::fabs(f.s.px - x), tipx = x,
			tip = std::format("{}, {} km\n{}", a.perigee ? "Nearest" : "Farthest", thousands(a.km), when(a.at, f.s.at));
	}
	for (const auto &q : lun.quarters) {
		double x = X(q.at);
		paint(cr, f.k.bg);
		arc(cr, x, ty, 10, 0, 2 * M_PI);
		cairo_fill(cr);
		moonicon(cr, x, ty, 8, q.q / 4.0, f.t.fg);
		if (q.eclipse) {
			paint(cr, f.k.urgent);
			cairo_set_line_width(cr, 1.5);
			arc(cr, x, ty, 10.5, 0, 2 * M_PI);
			cairo_stroke(cr);
		}
		if (over && std::fabs(f.s.px - x) < best)
			best = std::fabs(f.s.px - x), tipx = x,
			tip = std::format("{}{}\n{}", quartername(q.q), q.eclipse ? std::string("\n") + eclipsename(q.eclipse) : "",
			                  when(q.at, f.s.at));
	}
	if (!f.s.live && f.now > from && f.now < to) {
		static const double dash[] = {2, 3};
		cairo_set_dash(cr, dash, 2, 0);
		dv_rgba(cr, f.t.fg, 0.45);
		cairo_set_line_width(cr, 1);
		cairo_move_to(cr, X(f.now), r.y + 30);
		cairo_line_to(cr, X(f.now), r.y + r.h - 6);
		cairo_stroke(cr);
		cairo_set_dash(cr, nullptr, 0, 0);
	}
	double x = X(f.s.at);
	paint(cr, f.k.accent);
	cairo_rectangle(cr, x - 1, r.y + 28, 2, r.h - 34);
	cairo_fill(cr);
	arc(cr, x, ty, 4, 0, 2 * M_PI);
	cairo_fill(cr);

	if (over && tip.empty() && f.s.drag != Drag::Timeline)
		tipx = f.s.px, tip = when(timelineat(r, from, to, f.s.px), f.s.at);
	if (!tip.empty()) {
		f.tip = tip, f.tipx = tipx, f.tipmin = r.x, f.tipmax = r.x + r.w;
		f.tipy = r.y - 6 - dv_tooltipheight(cr, font, tip.c_str());
	}
}

// ----------------------------------------------------------------- help

void
drawhelp(Frame &f, double w, double h)
{
	static const struct {
		const char *keys, *what;
	} rows[] = {
		{"\u2190 \u2192   h l", "A day back, on"},
		{"\u2191 \u2193   k j", "An hour back, on"},
		{"H L", "A month back, on"},
		{"[ ]", "The phase before, the next"},
		{"E e", "The eclipse before, the next"},
		{"Space", "Play, pause"},
		{"- +", "Slower, faster"},
		{"T", "Now"},
		{"G", "Go to a date"},
		{"1 2 3   Tab", "Orbit, Tonight, Jupiter"},
		{"Wheel", "An hour; with Shift, a day"},
		{"?", "These keys"},
		{"Q   Escape", "Quit"},
	};
	cairo_t *cr = f.cr;
	const double in = DV_POPUPPAD;
	double rowh = lineh(f, DV_BODY) + 8, bw = 380, bh = in * 2 + rowh * std::size(rows);
	DvRect box{(w - bw) / 2, (h - bh) / 2, bw, bh};

	paint(cr, f.k.bg, 0.85);
	cairo_paint(cr);
	dv_box(cr, box, DV_RADIUS, f.t.bg, 1, 0);
	dv_box(cr, box, DV_RADIUS, f.t.accent, 0, 1);
	for (size_t i = 0; i < std::size(rows); i++) {
		double y = box.y + in + i * rowh + 4;
		label(f, f.k.accent, rows[i].keys, DV_BODY, PANGO_WEIGHT_BOLD, box.x + in, y, 120);
		label(f, f.k.fg, rows[i].what, DV_BODY, PANGO_WEIGHT_NORMAL, box.x + in + 130, y, bw - in * 2 - 130);
	}
}

} // namespace

Layout
layout(double w, double h)
{
	Layout l;
	double tabw = 86, tabh = 28, tabgap = 4, x = w - pad - nviews * tabw - (nviews - 1) * tabgap;
	double y = pad + topbarh + gap, bottom = h - pad - timelineh - gap;

	l.top = {pad, pad, w - 2 * pad, topbarh};
	for (int i = 0; i < nviews; i++)
		l.tabs[i] = {x + i * (tabw + tabgap), pad + (topbarh - tabh) / 2, tabw, tabh};
	l.view = {pad, y, w - 2 * pad - sidew - gap, bottom - y};
	l.side = {l.view.x + l.view.w + gap, y, sidew, bottom - y};
	l.timeline = {pad, h - pad - timelineh, w - 2 * pad, timelineh};
	return l;
}

Orbit
orbitgeo(const DvRect &v)
{
	double r = std::max(60.0, std::min(v.w - 200, v.h - 150) / 2);
	return {v.x + v.w / 2 + 24, v.y + (v.h - 34) / 2 + 6, r};
}

void
orbitmoon(const Orbit &o, Ms t, double *x, double *y)
{
	DvBody m, s;
	double jde = dv_jde(t);

	dv_moonpos(jde, &m);
	dv_sunpos(jde, &s);
	double e = (m.lon - s.lon) * deg, rho = m.dist / 384400 * o.r;
	*x = o.cx - std::cos(e) * rho;
	*y = o.cy + std::sin(e) * rho;
}

double
timelinex(const DvRect &r, Ms from, Ms to, Ms t)
{
	double x0 = r.x + 18, x1 = r.x + r.w - 18;
	return x0 + (x1 - x0) * static_cast<double>(t - from) / static_cast<double>(to - from);
}

Ms
timelineat(const DvRect &r, Ms from, Ms to, double x)
{
	double x0 = r.x + 18, x1 = r.x + r.w - 18, k = std::clamp((x - x0) / (x1 - x0), 0.0, 1.0);
	return from + static_cast<Ms>(k * static_cast<double>(to - from));
}

void
draw(cairo_t *cr, const DvTheme &t, const State &s, const Sky &sky, const Jove *jove, const Place &place, Ms now,
     double w, double h)
{
	Frame f{cr, t, inkof(t), s, sky, jove, place, now};
	Layout l = layout(w, h);
	// SXN_MOON_STATS: what each part of a frame took, on stderr
	static const bool stats = std::getenv("SXN_MOON_STATS");
	auto clock = std::chrono::steady_clock::now();
	auto lap = [&](const char *part) {
		if (!stats)
			return;
		auto now = std::chrono::steady_clock::now();
		std::fprintf(stderr, "%s %.1f ms  ", part, std::chrono::duration<double, std::milli>(now - clock).count());
		clock = now;
	};

	paint(cr, f.k.bg);
	cairo_paint(cr);
	drawtop(f, l);
	lap("top");

	// the view in a plain rectangle, its corners rounded after: drawing
	// inside a rounded clip is masked, and took most of a frame
	cairo_save(cr);
	cairo_rectangle(cr, l.view.x, l.view.y, l.view.w, l.view.h);
	cairo_clip(cr);
	paint(cr, f.k.card);
	cairo_paint(cr);
	if (s.view == View::Orbit)
		draworbit(f, l.view);
	else if (s.view == View::Tonight)
		drawtonight(f, l.view);
	else if (jove)
		drawjupiter(f, l.view);
	cairo_new_path(cr);
	cairo_rectangle(cr, l.view.x, l.view.y, l.view.w, l.view.h);
	dv_roundrect(cr, l.view.x, l.view.y, l.view.w, l.view.h, DV_RADIUS);
	cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
	paint(cr, f.k.bg);
	cairo_fill(cr);
	cairo_restore(cr);
	lap("view");

	cairo_save(cr);
	cairo_rectangle(cr, l.side.x, l.side.y - 4, l.side.w, l.side.h + 4);
	cairo_clip(cr);
	if (s.view == View::Jupiter && jove)
		drawjupiterside(f, l.side);
	else
		drawmoonside(f, l.side);
	cairo_restore(cr);
	lap("side");

	drawtimeline(f, l);
	lap("timeline");
	if (!f.tip.empty() && !s.help)
		dv_tooltip(cr, &t, font, f.tip.c_str(), f.tipx, f.tipy, f.tipmin, f.tipmax);
	if (s.help)
		drawhelp(f, w, h);
	if (stats)
		std::fprintf(stderr, "\n");
}
