// sxn-moon's model: the sky at an instant, from libscionux's astronomy
// (lib/astro.c, after Meeus). No X and no drawing here.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "scionux.h"

using Ms = long long; // Unix milliseconds

inline constexpr Ms minutems = 60000, hourms = 60 * minutems, dayms = 24 * hourms;
inline constexpr double monthdays = 29.530588861; // the mean synodic month
inline constexpr Ms monthms = static_cast<Ms>(monthdays * dayms);
// Meeus' series hold for centuries either side of 2000; ΔT is guessed
// outside the years measured. The years the app goes to: 1700 to 2300.
inline constexpr Ms earliest = -8520336000000LL, latest = 10413792000000LL;

// Where the sky is seen from: --place, or Elsewhen's city in this
// machine's time zone.
struct Place {
	double lat = 0, lon = 0; // degrees, east positive
	std::string name;
	bool known = false;
};

// A new moon (q 0), first quarter, full moon or last quarter, and the
// eclipse at it if any (DV_*ECLIPSE*, its magnitude).
struct Quarter {
	Ms at;
	int q;
	int eclipse = DV_NOECLIPSE;
	double mag = 0;
};

struct Apsis {
	Ms at;
	bool perigee;
	double km;
};

// A month from one new moon to the next: its principal phases (the
// closing new moon included) and its perigees and apogees.
struct Lunation {
	Ms start = 0, end = 0;
	std::vector<Quarter> quarters;
	std::vector<Apsis> apsides;
};

struct Sky {
	Ms at;
	DvMoonLook look; // from the Earth's centre
	DvBody moon, sun;
	Lunation lun;               // the one at falls in
	double age;                 // days since its new moon
	std::vector<Quarter> next;  // the next four principal phases
	std::optional<Apsis> perigee, apogee;
	std::optional<Quarter> eclipse; // the next one
	// The Earth's shadow, for an eclipse in progress, in degrees: the
	// Moon's distance from its centre and its umbra's and penumbra's radii.
	double shadowsep, umbra, penumbra;
	// From the place, when it's known: the Moon's altitude (parallax
	// taken off), its azimuth, the zenith's position angle at it, its rise
	// and set in at's day (0 for none), and whether it's up at the next
	// eclipse's greatest.
	double alt = 0, az = 0, q = 0;
	Ms rise = 0, set = 0;
	bool eclipseup = false;
};

// Jupiter and its four great moons, Io to Callisto.
struct Jove {
	std::array<DvSatellite, 4> sats;
	double au;
	DvBody body;
	bool placed = false;
	double alt = 0, az = 0;
	Ms cross = 0; // the next rise when it's down, else set, within a day
};

// One of the great moons in front of Jupiter (front) or hidden behind it.
struct Pass {
	int moon;
	bool front;
	Ms from, to; // to 0: past the end looked at
};

inline constexpr const char *moonnames[4] = {"Io", "Europa", "Ganymede", "Callisto"};

Sky skyat(Ms t, const Place &p);
Jove joveat(Ms t, const Place &p);
std::vector<Pass> passes(Ms from, Ms to);
std::vector<Quarter> quarters(Ms from, Ms to);
Lunation lunation(Ms t);
Ms nextquarter(Ms t);
Ms prevquarter(Ms t);
std::optional<Quarter> nexteclipse(Ms t);
std::optional<Quarter> preveclipse(Ms t);
// The time nearest t at which the Moon's elongation is phase of a turn.
Ms whenphase(Ms t, double phase);
double sunalt(Ms t, const Place &p);
int brownlunation(Ms newmoon);

const char *phasename(double phase);
const char *quartername(int q);
const char *eclipsename(int kind);
std::string compass(double az);

// The local day t falls in, midnight to midnight.
std::pair<Ms, Ms> localday(Ms t);
std::string fmttime(Ms t, const char *fmt);
// "2026-12-24" (21:00 that evening) or "2026-12-24 06:30", local time.
std::optional<Ms> parsewhen(std::string s);

Place findplace(const char *arg);
