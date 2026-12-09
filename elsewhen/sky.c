/* Omarchy's GlobeModel.js and Sun.js (shell/plugins/panels/elsewhen): where
 * the sun is overhead, a place's sunrise and sunset on its own day, the
 * moon's phase, and an orthographic globe clipped to its disc. */
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

#include "elsewhen.h"

#define DEG (M_PI / 180)
#define HORIZON -0.833 /* refraction plus the sun's radius, as sunrise tables use */

double **land;
int *landn, nland;

static double
wrap180(double deg)
{
	return fmod(fmod(deg + 540, 360) + 360, 360) - 180;
}

/* The point with the sun directly overhead, good to a fraction of a degree. */
static void
subsolar(gint64 ms, double *lat, double *lon)
{
	double n = ms / 86400000.0 + 2440587.5 - 2451545.0;
	double L = fmod(280.460 + 0.9856474 * n, 360);
	double g = fmod(357.528 + 0.9856003 * n, 360) * DEG;
	double lambda = (L + 1.915 * sin(g) + 0.020 * sin(2 * g)) * DEG;
	double eps = (AXIAL_TILT - 0.0000004 * n) * DEG;
	double alpha = atan2(cos(eps) * sin(lambda), cos(lambda)) / DEG;
	double eot = fmod(L - alpha + 540, 360) - 180;
	double secs = fmod((double)ms / 1000, 86400);

	if (secs < 0)
		secs += 86400;
	*lat = asin(sin(eps) * sin(lambda)) / DEG;
	*lon = wrap180(-15 * (secs / 3600 - 12) - eot);
}

/* Local solar noon: the subsolar meridian moves 15 degrees an hour, so three
 * corrections take the residual below a second. */
static gint64
solarnoon(double lon, gint64 near)
{
	double t = (double)near, slat, slon;
	int i;

	for (i = 0; i < 3; i++) {
		subsolar((gint64)t, &slat, &slon);
		t += wrap180(slon - lon) / 15 * 3600000;
	}
	return (gint64)t;
}

/* The zone's own local midnight, as a UTC instant. */
gint64
localmidnight(gint64 ms, int offset)
{
	gint64 local = ms + (gint64)offset * 60000;
	gint64 day = local >= 0 ? local / 86400000 : (local - 86399999) / 86400000;

	return day * 86400000 - (gint64)offset * 60000;
}

/* Sunrise and sunset for the local day containing ms, as minutes from local
 * midnight; they may fall outside 0..1440 for a zone far from its own sun. */
void
suntimes(double lat, double lon, gint64 ms, int offset, SunTimes *s)
{
	gint64 midnight = localmidnight(ms, offset), noon = solarnoon(lon, midnight + 43200000);
	double dec, dlon, cosh, half;

	subsolar(noon, &dec, &dlon);
	cosh = (sin(HORIZON * DEG) - sin(lat * DEG) * sin(dec * DEG)) / (cos(lat * DEG) * cos(dec * DEG));
	memset(s, 0, sizeof *s);
	if (cosh <= -1) {
		s->kind = SUN_MIDNIGHT;
		return;
	}
	if (cosh >= 1) {
		s->kind = SUN_POLAR;
		return;
	}
	half = acos(cosh) / DEG / 15 * 3600000;
	s->kind = SUN_NORMAL;
	s->rise = (noon - half - midnight) / 60000.0;
	s->set = (noon + half - midnight) / 60000.0;
}

/* The lit parts of a 24-hour strip as 0..1 spans; the day is also drawn a day
 * either side, so a sunset past midnight lights the start of the bar too. */
int
litspans(const SunTimes *s, double spans[][2])
{
	int n = 0, shift;

	if (s->kind == SUN_POLAR)
		return 0;
	if (s->kind == SUN_MIDNIGHT) {
		spans[0][0] = 0, spans[0][1] = 1;
		return 1;
	}
	for (shift = -1440; shift <= 1440; shift += 1440) {
		double a = fmax(0, fmin(1440, s->rise + shift)), b = fmax(0, fmin(1440, s->set + shift));

		if (b > a)
			spans[n][0] = a / 1440, spans[n][1] = b / 1440, n++;
	}
	return n;
}

int
litat(const SunTimes *s, double minutes)
{
	int shift;

	if (s->kind != SUN_NORMAL)
		return s->kind == SUN_MIDNIGHT;
	for (shift = -1440; shift <= 1440; shift += 1440)
		if (minutes >= s->rise + shift && minutes < s->set + shift)
			return 1;
	return 0;
}

/* The mean synodic month against a known new moon: 0 new, 0.25 first quarter,
 * 0.5 full, 0.75 last quarter. */
double
moonphase(gint64 ms)
{
	double jd = ms / 86400000.0 + 2440587.5, p = fmod((jd - 2451550.1) / 29.530588853, 1);

	return p < 0 ? p + 1 : p;
}

/* The lit part on a disc of radius r: the limb, then the terminator back. */
int
moonlit(double phase, double r, int steps, Pt *out)
{
	double squash = cos(2 * M_PI * phase), side = phase > 0.5 ? -1 : 1;
	int i, n = 0;

	for (i = 0; i <= steps; i++)
		out[n++] = (Pt){ side * r * sin(M_PI * i / steps), -r * cos(M_PI * i / steps) };
	for (i = steps; i >= 0; i--)
		out[n++] = (Pt){ side * r * squash * sin(M_PI * i / steps), -r * cos(M_PI * i / steps) };
	return n;
}

/* Orthographic projection onto a disc of radius r seen from over the equator
 * at longitude spin; returns whether the point is on the near side. */
int
project(double lat, double lon, double spin, double r, Pt *p)
{
	double phi = lat * DEG, lam = (lon - spin) * DEG;

	p->x = r * cos(phi) * sin(lam);
	p->y = -r * sin(phi);
	return cos(phi) * cos(lam) > 0;
}

/* Where a [lat, lon] segment crosses the horizon, by bisection; 0 across the
 * antimeridian, which can't be interpolated in lat/lon. */
static int
limb(const double a[2], const double b[2], double spin, double r, Pt *p)
{
	double lo = 0, hi = 1, m;
	Pt q;
	int i;

	if (fabs(b[1] - a[1]) > 180)
		return 0;
	for (i = 0; i < 8; i++) {
		m = (lo + hi) / 2;
		if (project(a[0] + (b[0] - a[0]) * m, a[1] + (b[1] - a[1]) * m, spin, r, &q))
			lo = m;
		else
			hi = m;
	}
	project(a[0] + (b[0] - a[0]) * lo, a[1] + (b[1] - a[1]) * lo, spin, r, p);
	return 1;
}

/* The near-side runs of a polyline of [lat, lon], each ending on the horizon:
 * the points go in out, each run's length in runs. */
int
visiblesegment(const double (*pts)[2], int n, double spin, double r, Pt *out, int *runs, int maxruns)
{
	int i, nruns = 0, len = 0, total = 0, prevvis = 0;
	Pt p, e;

	for (i = 0; i < n; i++) {
		int vis = project(pts[i][0], pts[i][1], spin, r, &p);

		if (vis) {
			if (!len && i && !prevvis && limb(pts[i], pts[i - 1], spin, r, &e))
				out[total + len++] = e;
			out[total + len++] = p;
		} else {
			if (len && i && limb(pts[i - 1], pts[i], spin, r, &e))
				out[total + len++] = e;
			if (len > 1 && nruns < maxruns)
				runs[nruns++] = len, total += len;
			len = 0;
		}
		prevvis = vis;
	}
	if (len > 1 && nruns < maxruns)
		runs[nruns++] = len;
	return nruns;
}

/* A flat [lon, lat, ...] ring clipped to the near hemisphere as one polygon
 * that follows the limb, so its area changes smoothly as the globe turns. */
int
clipring(const double *ring, int n, double spin, double r, Pt *out, int max)
{
	struct { Pt p; int limb; } *pts = g_new(typeof(*pts), n * 2 + 2);
	int i, m = 0, k = 0;

	for (i = 0; i < n; i++) {
		double A[2] = { ring[2 * i + 1], ring[2 * i] };
		double B[2] = { ring[2 * ((i + 1) % n) + 1], ring[2 * ((i + 1) % n)] };
		Pt pa, pb, e;
		int va = project(A[0], A[1], spin, r, &pa), vb = project(B[0], B[1], spin, r, &pb);

		if (va && vb)
			pts[m].p = pb, pts[m++].limb = 0;
		else if (va) {
			if (limb(A, B, spin, r, &e))
				pts[m].p = e, pts[m++].limb = 1;
		} else if (vb) {
			if (limb(B, A, spin, r, &e))
				pts[m].p = e, pts[m++].limb = 1;
			pts[m].p = pb, pts[m++].limb = 0;
		}
	}
	if (m < 3) {
		g_free(pts);
		return 0;
	}
	for (i = 0; i < m && k < max; i++) {
		int j = (i + 1) % m, steps, t;
		double a0, d;

		out[k++] = pts[i].p;
		if (!pts[i].limb || !pts[j].limb)
			continue;
		a0 = atan2(pts[i].p.y, pts[i].p.x);
		d = atan2(pts[j].p.y, pts[j].p.x) - a0;
		while (d > M_PI)
			d -= 2 * M_PI;
		while (d < -M_PI)
			d += 2 * M_PI;
		steps = (int)fmax(1, round(fabs(d) / 0.15));
		for (t = 1; t < steps && k < max; t++)
			out[k++] = (Pt){ r * cos(a0 + d * t / steps), r * sin(a0 + d * t / steps) };
	}
	g_free(pts);
	return k;
}

/* Signed degrees in (-180, 180] to turn from one longitude to another. */
double
shortestturn(double from, double to)
{
	double d = fmod(fmod(to - from, 360) + 360, 360);

	return d > 180 ? d - 360 : d;
}

/* world.json: rings of [lon, lat, ...]. Only the major landmasses are kept:
 * at a little globe's size islands read as dirt on the lens. */
int
landload(const char *path)
{
	JsonParser *p = json_parser_new();
	JsonArray *a;
	guint i, j;

	if (!json_parser_load_from_file(p, path, NULL) || !JSON_NODE_HOLDS_ARRAY(json_parser_get_root(p))) {
		g_object_unref(p);
		return 0;
	}
	a = json_node_get_array(json_parser_get_root(p));
	land = g_new0(double *, json_array_get_length(a));
	landn = g_new0(int, json_array_get_length(a));
	for (i = 0; i < json_array_get_length(a); i++) {
		JsonArray *ring = json_array_get_array_element(a, i);
		guint len = ring ? json_array_get_length(ring) : 0;

		if (len < 40 || len % 2)
			continue;
		land[nland] = g_new(double, len);
		for (j = 0; j < len; j++)
			land[nland][j] = json_array_get_double_element(ring, j);
		landn[nland++] = len / 2;
	}
	g_object_unref(p);
	return nland;
}
