/* Where the sky's bodies are, after Jean Meeus, Astronomical Algorithms
 * (2nd edition, 1998): the Moon's place (chapter 47) and how it looks from
 * here (48, 53), the Sun's (25), nutation (22), the sky's turning (12, 13,
 * 14), rising and setting (15's limits), and Jupiter's four great moons
 * (44, its lower accuracy method). The nearest and farthest points of the
 * Moon's orbit and the eclipses are found from the Moon's own place rather
 * than from Meeus' tables for them (50, 54). Angles are degrees, distances
 * kilometres; the orbits run on dynamical time (jde), the Earth's turning
 * on universal time (jd). */
#include <math.h>

#include "scionux.h"

#define DEG (M_PI / 180)

static double
norm360(double a)
{
	a = fmod(a, 360);
	return a < 0 ? a + 360 : a;
}

/* -180 to 180 */
static double
norm180(double a)
{
	a = norm360(a);
	return a > 180 ? a - 360 : a;
}

double
dv_jd(long long ms)
{
	return ms / 86400000.0 + 2440587.5;
}

/* Dynamical less universal time, in seconds: measured, 69 s through these
 * years (to a second); further off, the long-term parabola (Morrison and
 * Stephenson), which is minutes out by then anyway. */
double
dv_deltat(double jd)
{
	double y = 2000 + (jd - 2451544.5) / 365.25, t;

	if (y >= 2010 && y < 2040)
		return 69.2;
	t = (y - 1820) / 100;
	return -20 + 32 * t * t;
}

double
dv_jde(long long ms)
{
	double jd = dv_jd(ms);

	return jd + dv_deltat(jd) / 86400;
}

/* Chapter 22's shorter series, to half an arcsecond: the nutation in
 * longitude and in obliquity, in degrees. */
void
dv_nutation(double jde, double *dpsi, double *deps)
{
	double t = (jde - 2451545.0) / 36525;
	double om = (125.04452 - 1934.136261 * t) * DEG, l = (280.4665 + 36000.7698 * t) * DEG;
	double lp = (218.3165 + 481267.8813 * t) * DEG;

	if (dpsi)
		*dpsi = (-17.20 * sin(om) - 1.32 * sin(2 * l) - 0.23 * sin(2 * lp) + 0.21 * sin(2 * om)) / 3600;
	if (deps)
		*deps = (9.20 * cos(om) + 0.57 * cos(2 * l) + 0.10 * cos(2 * lp) - 0.09 * cos(2 * om)) / 3600;
}

/* The mean obliquity of the ecliptic (22.2). */
static double
obliquity(double t)
{
	return 23.4392911 - 0.0130041667 * t - 1.6389e-7 * t * t + 5.0361e-7 * t * t * t;
}

/* Ecliptic to equatorial (13.3, 13.4). */
static void
equatorial(double lon, double lat, double eps, double *ra, double *dec)
{
	double l = lon * DEG, b = lat * DEG, e = eps * DEG;

	*ra = norm360(atan2(sin(l) * cos(e) - tan(b) * sin(e), cos(l)) / DEG);
	*dec = asin(sin(b) * cos(e) + cos(b) * sin(e) * sin(l)) / DEG;
}

/* The Sun's apparent place (chapter 25's lower accuracy, about 0.01°). */
void
dv_sunpos(double jde, DvBody *b)
{
	double t = (jde - 2451545.0) / 36525;
	double l0 = 280.46646 + 36000.76983 * t + 0.0003032 * t * t;
	double m = 357.52911 + 35999.05029 * t - 0.0001537 * t * t;
	double e = 0.016708634 - 0.000042037 * t - 0.0000001267 * t * t;
	double c = (1.914602 - 0.004817 * t - 0.000014 * t * t) * sin(m * DEG)
	           + (0.019993 - 0.000101 * t) * sin(2 * m * DEG) + 0.000289 * sin(3 * m * DEG);
	double om = 125.04 - 1934.136 * t, deps;

	dv_nutation(jde, NULL, &deps);
	b->lon = norm360(l0 + c - 0.00569 - 0.00478 * sin(om * DEG));
	b->lat = 0;
	b->dist = 1.000001018 * (1 - e * e) / (1 + e * cos((m + c) * DEG)) * 149597870.7;
	equatorial(b->lon, 0, obliquity(t) + deps, &b->ra, &b->dec);
}

/* Chapter 47's periodic terms: the multiples of D, M, M' and F, then the
 * coefficients of the sine of their sum in longitude and of its cosine in
 * distance (table 47.A), and of its sine in latitude (47.B). */
static const struct { signed char d, m, mm, f; int l, r; } lterms[] = {
	{ 0, 0, 1, 0, 6288774, -20905355 }, { 2, 0, -1, 0, 1274027, -3699111 },
	{ 2, 0, 0, 0, 658314, -2955968 },   { 0, 0, 2, 0, 213618, -569925 },
	{ 0, 1, 0, 0, -185116, 48888 },     { 0, 0, 0, 2, -114332, -3149 },
	{ 2, 0, -2, 0, 58793, 246158 },     { 2, -1, -1, 0, 57066, -152138 },
	{ 2, 0, 1, 0, 53322, -170733 },     { 2, -1, 0, 0, 45758, -204586 },
	{ 0, 1, -1, 0, -40923, -129620 },   { 1, 0, 0, 0, -34720, 108743 },
	{ 0, 1, 1, 0, -30383, 104755 },     { 2, 0, 0, -2, 15327, 10321 },
	{ 0, 0, 1, 2, -12528, 0 },          { 0, 0, 1, -2, 10980, 79661 },
	{ 4, 0, -1, 0, 10675, -34782 },     { 0, 0, 3, 0, 10034, -23210 },
	{ 4, 0, -2, 0, 8548, -21636 },      { 2, 1, -1, 0, -7888, 24208 },
	{ 2, 1, 0, 0, -6766, 30824 },       { 1, 0, -1, 0, -5163, -8379 },
	{ 1, 1, 0, 0, 4987, -16675 },       { 2, -1, 1, 0, 4036, -12831 },
	{ 2, 0, 2, 0, 3994, -10445 },       { 4, 0, 0, 0, 3861, -11650 },
	{ 2, 0, -3, 0, 3665, 14403 },       { 0, 1, -2, 0, -2689, -7003 },
	{ 2, 0, -1, 2, -2602, 0 },          { 2, -1, -2, 0, 2390, 10056 },
	{ 1, 0, 1, 0, -2348, 6322 },        { 2, -2, 0, 0, 2236, -9884 },
	{ 0, 1, 2, 0, -2120, 5751 },        { 0, 2, 0, 0, -2069, 0 },
	{ 2, -2, -1, 0, 2048, -4950 },      { 2, 0, 1, -2, -1773, 4130 },
	{ 2, 0, 0, 2, -1595, 0 },           { 4, -1, -1, 0, 1215, -3958 },
	{ 0, 0, 2, 2, -1110, 0 },           { 3, 0, -1, 0, -892, 3258 },
	{ 2, 1, 1, 0, -810, 2616 },         { 4, -1, -2, 0, 759, -1897 },
	{ 0, 2, -1, 0, -713, -2117 },       { 2, 2, -1, 0, -700, 2354 },
	{ 2, 1, -2, 0, 691, 0 },            { 2, -1, 0, -2, 596, 0 },
	{ 4, 0, 1, 0, 549, -1423 },         { 0, 0, 4, 0, 537, -1117 },
	{ 4, -1, 0, 0, 520, -1571 },        { 1, 0, -2, 0, -487, -1739 },
	{ 2, 1, 0, -2, -399, 0 },           { 0, 0, 2, -2, -381, -4421 },
	{ 1, 1, 1, 0, 351, 0 },             { 3, 0, -2, 0, -340, 0 },
	{ 4, 0, -3, 0, 330, 0 },            { 2, -1, 2, 0, 327, 0 },
	{ 0, 2, 1, 0, -323, 1165 },         { 1, 1, -1, 0, 299, 0 },
	{ 2, 0, 3, 0, 294, 0 },             { 2, 0, -1, -2, 0, 8752 },
};

static const struct { signed char d, m, mm, f; int b; } bterms[] = {
	{ 0, 0, 0, 1, 5128122 }, { 0, 0, 1, 1, 280602 },  { 0, 0, 1, -1, 277693 }, { 2, 0, 0, -1, 173237 },
	{ 2, 0, -1, 1, 55413 },  { 2, 0, -1, -1, 46271 }, { 2, 0, 0, 1, 32573 },   { 0, 0, 2, 1, 17198 },
	{ 2, 0, 1, -1, 9266 },   { 0, 0, 2, -1, 8822 },   { 2, -1, 0, -1, 8216 },  { 2, 0, -2, -1, 4324 },
	{ 2, 0, 1, 1, 4200 },    { 2, 1, 0, -1, -3359 },  { 2, -1, -1, 1, 2463 },  { 2, -1, 0, 1, 2211 },
	{ 2, -1, -1, -1, 2065 }, { 0, 1, -1, -1, -1870 }, { 4, 0, -1, -1, 1828 },  { 0, 1, 0, 1, -1794 },
	{ 0, 0, 0, 3, -1749 },   { 0, 1, -1, 1, -1565 },  { 1, 0, 0, 1, -1491 },   { 0, 1, 1, 1, -1475 },
	{ 0, 1, 1, -1, -1410 },  { 0, 1, 0, -1, -1344 },  { 1, 0, 0, -1, -1335 },  { 0, 0, 3, 1, 1107 },
	{ 4, 0, 0, -1, 1021 },   { 4, 0, -1, 1, 833 },    { 0, 0, 1, -3, 777 },    { 4, 0, -2, 1, 671 },
	{ 2, 0, 0, -3, 607 },    { 2, 0, 2, -1, 596 },    { 2, -1, 1, -1, 491 },   { 2, 0, -2, 1, -451 },
	{ 0, 0, 3, -1, 439 },    { 2, 0, 2, 1, 422 },     { 2, 0, -3, -1, 421 },   { 2, 1, -1, 1, -366 },
	{ 2, 1, 0, 1, -351 },    { 4, 0, 0, 1, 331 },     { 2, -1, 1, 1, 315 },    { 2, -2, 0, -1, 302 },
	{ 0, 0, 1, 3, -283 },    { 2, 1, 1, -1, -229 },   { 1, 1, 0, -1, 223 },    { 1, 1, 0, 1, 223 },
	{ 0, 1, -2, -1, -220 },  { 2, 1, -1, -1, -220 },  { 1, 0, 1, 1, -185 },    { 2, -1, -2, -1, 181 },
	{ 0, 1, 2, 1, -177 },    { 4, 0, -2, -1, 176 },   { 4, -1, -1, -1, 166 },  { 1, 0, 1, -1, -164 },
	{ 4, 0, 1, -1, 132 },    { 1, 0, -1, -1, -119 },  { 4, -1, 0, -1, 115 },   { 2, -2, 0, 1, 107 },
};

/* The Moon's mean longitude, elongation, the Sun's and its own mean
 * anomalies, its argument of latitude and its node, at t centuries. */
typedef struct { double lp, d, m, mm, f, om; } Args;

static void
moonargs(double t, Args *a)
{
	double t2 = t * t, t3 = t2 * t, t4 = t3 * t;

	a->lp = 218.3164477 + 481267.88123421 * t - 0.0015786 * t2 + t3 / 538841 - t4 / 65194000;
	a->d = 297.8501921 + 445267.1114034 * t - 0.0018819 * t2 + t3 / 545868 - t4 / 113065000;
	a->m = 357.5291092 + 35999.0502909 * t - 0.0001536 * t2 + t3 / 24490000;
	a->mm = 134.9633964 + 477198.8675055 * t + 0.0087414 * t2 + t3 / 69699 - t4 / 14712000;
	a->f = 93.2720950 + 483202.0175233 * t - 0.0036539 * t2 - t3 / 3526000 + t4 / 863310000;
	a->om = 125.0445479 - 1934.1362891 * t + 0.0020754 * t2 + t3 / 467441 - t4 / 60616000;
}

/* The geometric place, before nutation: longitude, latitude, distance. */
static void
moonecliptic(double jde, double *lon, double *lat, double *dist, Args *a)
{
	double t = (jde - 2451545.0) / 36525, e = 1 - 0.002516 * t - 0.0000074 * t * t;
	double a1 = (119.75 + 131.849 * t) * DEG, a2 = (53.09 + 479264.290 * t) * DEG;
	double a3 = (313.45 + 481266.484 * t) * DEG, sl = 0, sb = 0, sr = 0, arg, ef;
	double lp, f, mm;
	unsigned int i;

	moonargs(t, a);
	lp = a->lp * DEG, f = a->f * DEG, mm = a->mm * DEG;
	for (i = 0; i < sizeof lterms / sizeof *lterms; i++) {
		arg = (lterms[i].d * a->d + lterms[i].m * a->m + lterms[i].mm * a->mm + lterms[i].f * a->f) * DEG;
		ef = abs(lterms[i].m) == 1 ? e : abs(lterms[i].m) == 2 ? e * e : 1;
		sl += lterms[i].l * ef * sin(arg);
		sr += lterms[i].r * ef * cos(arg);
	}
	for (i = 0; i < sizeof bterms / sizeof *bterms; i++) {
		arg = (bterms[i].d * a->d + bterms[i].m * a->m + bterms[i].mm * a->mm + bterms[i].f * a->f) * DEG;
		ef = abs(bterms[i].m) == 1 ? e : abs(bterms[i].m) == 2 ? e * e : 1;
		sb += bterms[i].b * ef * sin(arg);
	}
	/* Venus, Jupiter and the Earth's flattening */
	sl += 3958 * sin(a1) + 1962 * sin(lp - f) + 318 * sin(a2);
	sb += -2235 * sin(lp) + 382 * sin(a3) + 175 * sin(a1 - f) + 175 * sin(a1 + f) + 127 * sin(lp - mm)
	      - 115 * sin(lp + mm);
	*lon = norm360(a->lp + sl / 1e6);
	*lat = sb / 1e6;
	*dist = 385000.56 + sr / 1000;
}

void
dv_moonpos(double jde, DvBody *b)
{
	double t = (jde - 2451545.0) / 36525, lon, dpsi, deps;
	Args a;

	moonecliptic(jde, &lon, &b->lat, &b->dist, &a);
	dv_nutation(jde, &dpsi, &deps);
	b->lon = norm360(lon + dpsi);
	equatorial(b->lon, b->lat, obliquity(t) + deps, &b->ra, &b->dec);
}

/* How it looks from the Earth's centre: the lit fraction and the bright
 * limb's position angle (48), the optical libration and the axis' position
 * angle (53, the physical libration left out: hundredths of a degree). */
void
dv_moonlook(double jde, DvMoonLook *o)
{
	const double inc = 1.54242 * DEG;   /* the Moon's equator to the ecliptic */
	double t = (jde - 2451545.0) / 36525, lon, lat, dist, dpsi, deps, eps, psi, i, w, x, y, om, bb;
	double a0, d0, a, d;
	DvBody sun, moon;
	Args args;

	moonecliptic(jde, &lon, &lat, &dist, &args);
	dv_moonpos(jde, &moon);
	dv_sunpos(jde, &sun);
	dv_nutation(jde, &dpsi, &deps);
	eps = (obliquity(t) + deps) * DEG;

	a0 = sun.ra * DEG, d0 = sun.dec * DEG, a = moon.ra * DEG, d = moon.dec * DEG;
	psi = acos(sin(d0) * sin(d) + cos(d0) * cos(d) * cos(a0 - a));
	i = atan2(sun.dist * sin(psi), moon.dist - sun.dist * cos(psi));
	o->lit = (1 + cos(i)) / 2;
	o->phaseangle = i / DEG;
	o->phase = norm360(moon.lon - sun.lon) / 360;
	o->limb = norm360(atan2(cos(d0) * sin(a0 - a), sin(d0) * cos(d) - cos(d0) * sin(d) * cos(a0 - a)) / DEG);
	o->dist = moon.dist;
	o->radius = asin(1737.4 / moon.dist) / DEG;

	om = args.om * DEG;
	w = (lon - args.om) * DEG;
	bb = lat * DEG;
	o->libl = norm180(atan2(sin(w) * cos(bb) * cos(inc) - sin(bb) * sin(inc), cos(w) * cos(bb)) / DEG - args.f);
	o->libb = asin(-sin(w) * cos(bb) * sin(inc) - sin(bb) * cos(inc)) / DEG;
	x = sin(inc) * sin(om + dpsi * DEG);
	y = sin(inc) * cos(om + dpsi * DEG) * cos(eps) - cos(inc) * sin(eps);
	o->axis = norm360(asin(sqrt(x * x + y * y) * cos(a - atan2(x, y)) / cos(o->libb * DEG)) / DEG);
}

/* Greenwich's mean sidereal time (12.4). */
double
dv_sidereal(double jd)
{
	double t = (jd - 2451545.0) / 36525;

	return norm360(280.46061837 + 360.98564736629 * (jd - 2451545.0) + 0.000387933 * t * t - t * t * t / 38710000);
}

/* A place in the sky seen from lat, lon (east positive): azimuth from north
 * through east, altitude (13.5, 13.6), and the parallactic angle, the
 * zenith's position angle there (14.1). */
void
dv_horizon(double jd, double ra, double dec, double lat, double lon, double *az, double *alt, double *q)
{
	double h = (dv_sidereal(jd) + lon - ra) * DEG, p = lat * DEG, d = dec * DEG;

	if (az)
		*az = norm360(atan2(sin(h), cos(h) * sin(p) - tan(d) * cos(p)) / DEG + 180);
	if (alt)
		*alt = asin(sin(p) * sin(d) + cos(p) * cos(d) * cos(h)) / DEG;
	if (q)
		*q = atan2(sin(h), tan(p) * cos(d) - sin(d) * cos(h)) / DEG;
}

/* The Moon's altitude from there: geocentric, and how far it is above the
 * altitude at which its upper limb touches the horizon (15's h0, parallax
 * and refraction in it). */
static double
moonabove(long long ms, double lat, double lon, double *alt)
{
	DvBody m;
	double a, parallax;

	dv_moonpos(dv_jde(ms), &m);
	dv_horizon(dv_jd(ms), m.ra, m.dec, lat, lon, NULL, &a, NULL);
	parallax = asin(6378.14 / m.dist) / DEG;
	if (alt)
		*alt = a;
	return a - (0.7275 * parallax - 0.5667);
}

/* Seen from the ground: the parallax taken off, about a degree when it's
 * low. */
double
dv_moonalt(long long ms, double lat, double lon)
{
	DvBody m;
	double a;

	dv_moonpos(dv_jde(ms), &m);
	dv_horizon(dv_jd(ms), m.ra, m.dec, lat, lon, NULL, &a, NULL);
	return a - asin(6378.14 / m.dist) / DEG * cos(a * DEG);
}

/* The first rise and set in [from, to), or 0: stepped through in ten
 * minutes (the Moon moves half a degree an hour against the sky, so it
 * can't rise and set between two steps), each crossing found to a second. */
void
dv_moonrise(long long from, long long to, double lat, double lon, long long *rise, long long *set)
{
	const long long step = 600000;
	long long t, lo, hi, mid;
	double was, now, at;
	int up;

	*rise = *set = 0;
	was = moonabove(from, lat, lon, NULL);
	for (t = from; t < to && !(*rise && *set); t += step, was = now) {
		now = moonabove(t + step, lat, lon, NULL);
		if ((was > 0) == (now > 0))
			continue;
		up = now > 0;
		lo = t, hi = t + step;
		while (hi - lo > 1000) {
			mid = lo + (hi - lo) / 2;
			at = moonabove(mid, lat, lon, NULL);
			if ((at > 0) == up)
				hi = mid;
			else
				lo = mid;
		}
		if (hi >= to)
			break;
		if (up && !*rise)
			*rise = hi;
		else if (!up && !*set)
			*set = hi;
	}
}

static double
moondist(long long ms)
{
	double lon, lat, dist;
	Args a;

	moonecliptic(dv_jde(ms), &lon, &lat, &dist, &a);
	return dist;
}

/* The next perigee or apogee after ms: where the distance turns, stepped
 * through in six hours (they are a fortnight apart) and narrowed to a
 * minute. *perigee says which, *km how far. */
long long
dv_moonapsis(long long ms, int *perigee, double *km)
{
	const long long step = 6 * 3600000LL;
	long long t = ms, lo, hi, m1, m2;
	double a = moondist(t), b = moondist(t + step), c;
	int i, near;

	for (i = 0; i < 80; i++, t += step, a = b, b = c) {
		c = moondist(t + 2 * step);
		if ((b < a) == (b < c) && b != a) {
			near = b < a;
			lo = t, hi = t + 2 * step;
			while (hi - lo > 60000) {
				m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
				if ((moondist(m1) < moondist(m2)) == near)
					hi = m2;
				else
					lo = m1;
			}
			t = (lo + hi) / 2;
			if (t <= ms)
				continue;
			if (perigee)
				*perigee = near;
			if (km)
				*km = moondist(t);
			return t;
		}
	}
	return 0;
}

/* The eclipse at a new or full moon, at its time (dv_moonquarter's): from
 * the Moon's distance from the shadow's axis, or from the Sun, against the
 * sizes of the shadows and discs there. The least distance along its path
 * is its latitude then, a little less (the path's slope, 5.5°). Lunar
 * shadows are made 2% larger, as the Earth's air makes them. *mag is the
 * umbral magnitude of a lunar eclipse, the share of the Sun's diameter
 * covered at a solar one's greatest. */
int
dv_eclipse(long long ms, double *mag)
{
	double jde = dv_jde(ms), pm, ps, ss, sm, sep, umbra, penumbra, gamma;
	DvBody m, s;

	dv_moonpos(jde, &m);
	dv_sunpos(jde, &s);
	pm = asin(6378.14 / m.dist) / DEG;
	ps = 8.794 / 3600 / (s.dist / 149597870.7);
	ss = 959.63 / 3600 / (s.dist / 149597870.7);
	sm = asin(1737.4 / m.dist) / DEG;
	sep = fabs(m.lat) * cos(5.5 * DEG);
	if (mag)
		*mag = 0;
	if (fabs(norm180(m.lon - s.lon)) > 90) {
		umbra = 1.02 * (pm + ps - ss);
		penumbra = 1.02 * (pm + ps + ss);
		if (sep - sm >= penumbra)
			return DV_NOECLIPSE;
		if (mag)
			*mag = (umbra + sm - sep) / (2 * sm);
		if (sep + sm <= umbra)
			return DV_TOTALLUNAR;
		return sep - sm < umbra ? DV_PARTIALLUNAR : DV_PENUMBRAL;
	}
	if (sep >= pm - ps + ss + sm)
		return DV_NOECLIPSE;
	/* the shadow's axis misses the Earth when it passes further than its
	 * radius from its centre */
	gamma = sep / (pm - ps);
	if (mag)
		*mag = fmin(1, (pm - ps + ss + sm - sep) / (2 * ss));
	if (gamma >= 0.9972)
		return DV_PARTIALSOLAR;
	/* the Moon seen from under it is nearer by about the Earth's radius */
	if (mag)
		*mag = sm * (1 + sin(pm * DEG)) / ss;
	return sm * (1 + sin(pm * DEG)) > ss ? DV_TOTALSOLAR : DV_ANNULAR;
}

/* Jupiter's heliocentric longitude and distance in au (chapter 44's lower
 * accuracy quantities), d days from J2000. */
static void
jupiterhelio(double d, double *lon, double *r)
{
	double v = (172.74 + 0.00111588 * d) * DEG, n = (20.020 + 0.0830853 * d + 0.329 * sin(v)) * DEG;
	double b = 5.555 * sin(n) + 0.168 * sin(2 * n);

	*lon = norm360(34.35 + 0.083091 * d + 0.329 * sin(v) + b);
	*r = 5.20872 - 0.25208 * cos(n) - 0.00611 * cos(2 * n);
}

/* Jupiter seen from the Earth, to a few tenths of a degree: its
 * heliocentric place less the Earth's (the Sun's, turned round), light
 * time counted, its latitude (under 1.5 degrees) left out. */
void
dv_jupiter(double jde, DvBody *b)
{
	double t = (jde - 2451545.0) / 36525, lon, r, x, y, re, le, deps, delta = 5;
	DvBody sun;
	int i;

	dv_sunpos(jde, &sun);
	re = sun.dist / 149597870.7;
	le = (sun.lon + 180) * DEG;
	for (i = 0; i < 2; i++) {
		jupiterhelio(jde - 2451545.0 - delta / 173.1446, &lon, &r);
		x = r * cos(lon * DEG) - re * cos(le);
		y = r * sin(lon * DEG) - re * sin(le);
		delta = sqrt(x * x + y * y);
	}
	dv_nutation(jde, NULL, &deps);
	b->lon = norm360(atan2(y, x) / DEG);
	b->lat = 0;
	b->dist = delta * 149597870.7;
	equatorial(b->lon, 0, obliquity(t) + deps, &b->ra, &b->dec);
}

/* Jupiter's four great moons seen from the Earth (chapter 44's lower
 * accuracy): x west and y north, in Jupiter's equatorial radii, and
 * whether each is nearer than Jupiter. *dist is Jupiter's distance in au. */
void
dv_galilean(double jde, DvSatellite s[4], double *dist)
{
	static const double base[4] = { 163.8069, 358.4140, 5.7176, 224.8092 };
	static const double rate[4] = { 203.4058646, 101.2916335, 50.2345180, 21.4879800 };
	double d = jde - 2451545.0, v, m, n, j, a, b, k, r, rr, delta, psi, lam, ds, de, g, h, u[4], rad[4], dt;
	int i;

	v = (172.74 + 0.00111588 * d) * DEG;
	m = (357.529 + 0.9856003 * d) * DEG;
	n = (20.020 + 0.0830853 * d + 0.329 * sin(v)) * DEG;
	j = 66.115 + 0.9025179 * d - 0.329 * sin(v);
	a = 1.915 * sin(m) + 0.020 * sin(2 * m);
	b = 5.555 * sin(n) + 0.168 * sin(2 * n);
	k = (j + a - b) * DEG;
	rr = 1.00014 - 0.01671 * cos(m) - 0.00014 * cos(2 * m);
	r = 5.20872 - 0.25208 * cos(n) - 0.00611 * cos(2 * n);
	delta = sqrt(r * r + rr * rr - 2 * r * rr * cos(k));
	psi = asin(rr / delta * sin(k)) / DEG;
	dt = d - delta / 173;
	for (i = 0; i < 4; i++)
		u[i] = base[i] + rate[i] * dt + psi - b;
	g = (331.18 + 50.310482 * dt) * DEG;
	h = (87.45 + 21.569231 * dt) * DEG;
	{
		double u1 = u[0], u2 = u[1], u3 = u[2];

		u[0] += 0.473 * sin(2 * (u1 - u2) * DEG);
		u[1] += 1.065 * sin(2 * (u2 - u3) * DEG);
		u[2] += 0.165 * sin(g);
		u[3] += 0.843 * sin(h);
		rad[0] = 5.9057 - 0.0244 * cos(2 * (u1 - u2) * DEG);
		rad[1] = 9.3966 - 0.0882 * cos(2 * (u2 - u3) * DEG);
		rad[2] = 14.9883 - 0.0216 * cos(g);
		rad[3] = 26.3627 - 0.1939 * cos(h);
	}
	lam = 34.35 + 0.083091 * d + 0.329 * sin(v) + b;
	ds = 3.12 * sin((lam + 42.8) * DEG);
	de = ds - 2.22 * sin(psi * DEG) * cos((lam + 22) * DEG) - 1.30 * (r - delta) / delta * sin((lam - 100.5) * DEG);
	for (i = 0; i < 4; i++) {
		s[i].x = rad[i] * sin(u[i] * DEG);
		s[i].y = -rad[i] * cos(u[i] * DEG) * sin(de * DEG);
		s[i].front = cos(u[i] * DEG) > 0;
	}
	if (dist)
		*dist = delta;
}
