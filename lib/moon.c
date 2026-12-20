/* The moon: its phase now, the times of its four phases, and its picture,
 * for the calendar and Elsewhen. */
#include <math.h>

#include "scionux.h"

#define DEG (M_PI / 180)

/* The mean synodic month against a known new moon: 0 new, 0.25 first quarter,
 * 0.5 full, 0.75 last quarter; within about half a day of the true one. */
double
dv_moonphase(long long ms)
{
	double jd = ms / 86400000.0 + 2440587.5, p = fmod((jd - 2451550.1) / 29.530588853, 1);

	return p < 0 ? p + 1 : p;
}

/* The true time of the phase k counts to (Meeus, Astronomical Algorithms,
 * chapter 49): k a whole number for a new moon since January 2000, .25 a
 * first quarter, .5 a full moon, .75 a last quarter. A Julian day in
 * dynamical time, to within a minute. */
static double
quarterjde(double k)
{
	double t = k / 1236.85, t2 = t * t, t3 = t2 * t, t4 = t3 * t, q = k - floor(k);
	double jde = 2451550.09766 + 29.530588861 * k + 0.00015437 * t2 - 0.000000150 * t3 + 0.00000000073 * t4;
	double e = 1 - 0.002516 * t - 0.0000074 * t2, e2 = e * e;
	double m = (2.5534 + 29.10535670 * k - 0.0000014 * t2 - 0.00000011 * t3) * DEG;
	double mm = (201.5643 + 385.81693528 * k + 0.0107582 * t2 + 0.00001238 * t3 - 0.000000058 * t4) * DEG;
	double f = (160.7108 + 390.67050284 * k - 0.0016118 * t2 - 0.00000227 * t3 + 0.000000011 * t4) * DEG;
	double om = (124.7746 - 1.56375588 * k + 0.0020672 * t2 + 0.00000215 * t3) * DEG;
	/* the planetary arguments, in degrees, and their coefficients */
	static const double a[14][3] = {
		{ 299.77, 0.107408, 0.000325 }, { 251.88, 0.016321, 0.000165 }, { 251.83, 26.651886, 0.000164 },
		{ 349.42, 36.412478, 0.000126 }, { 84.66, 18.206239, 0.000110 }, { 141.74, 53.303771, 0.000062 },
		{ 207.14, 2.453732, 0.000060 }, { 154.84, 7.306860, 0.000056 }, { 34.52, 27.261239, 0.000047 },
		{ 207.19, 0.121824, 0.000042 }, { 291.34, 1.844379, 0.000040 }, { 161.72, 24.198154, 0.000037 },
		{ 239.56, 25.513099, 0.000035 }, { 331.55, 3.592518, 0.000023 },
	};
	double c;
	int i;

	if (q < 0.125 || q > 0.875 || (q > 0.375 && q < 0.625)) {
		int full = q > 0.375 && q < 0.625;

		c = (full ? -0.40614 : -0.40720) * sin(mm)
		    + (full ? 0.17302 : 0.17241) * e * sin(m)
		    + (full ? 0.01614 : 0.01608) * sin(2 * mm)
		    + (full ? 0.01043 : 0.01039) * sin(2 * f)
		    + (full ? 0.00734 : 0.00739) * e * sin(mm - m)
		    + (full ? -0.00515 : -0.00514) * e * sin(mm + m)
		    + (full ? 0.00209 : 0.00208) * e2 * sin(2 * m)
		    - 0.00111 * sin(mm - 2 * f)
		    - 0.00057 * sin(mm + 2 * f)
		    + 0.00056 * e * sin(2 * mm + m)
		    - 0.00042 * sin(3 * mm)
		    + 0.00042 * e * sin(m + 2 * f)
		    + 0.00038 * e * sin(m - 2 * f)
		    - 0.00024 * e * sin(2 * mm - m)
		    - 0.00017 * sin(om)
		    - 0.00007 * sin(mm + 2 * m)
		    + 0.00004 * sin(2 * mm - 2 * f)
		    + 0.00004 * sin(3 * m)
		    + 0.00003 * sin(mm + m - 2 * f)
		    + 0.00003 * sin(2 * mm + 2 * f)
		    - 0.00003 * sin(mm + m + 2 * f)
		    + 0.00003 * sin(mm - m + 2 * f)
		    - 0.00002 * sin(mm - m - 2 * f)
		    - 0.00002 * sin(3 * mm + m)
		    + 0.00002 * sin(4 * mm);
	} else {
		double w = 0.00306 - 0.00038 * e * cos(m) + 0.00026 * cos(mm) - 0.00002 * cos(mm - m)
		           + 0.00002 * cos(mm + m) + 0.00002 * cos(2 * f);

		c = -0.62801 * sin(mm)
		    + 0.17172 * e * sin(m)
		    - 0.01183 * e * sin(mm + m)
		    + 0.00862 * sin(2 * mm)
		    + 0.00804 * sin(2 * f)
		    + 0.00454 * e * sin(mm - m)
		    + 0.00204 * e2 * sin(2 * m)
		    - 0.00180 * sin(mm - 2 * f)
		    - 0.00070 * sin(mm + 2 * f)
		    - 0.00040 * sin(3 * mm)
		    - 0.00034 * e * sin(2 * mm - m)
		    + 0.00032 * e * sin(m + 2 * f)
		    + 0.00032 * e * sin(m - 2 * f)
		    - 0.00028 * e2 * sin(mm + 2 * m)
		    + 0.00027 * e * sin(2 * mm + m)
		    - 0.00017 * sin(om)
		    - 0.00005 * sin(mm - m - 2 * f)
		    + 0.00004 * sin(2 * mm + 2 * f)
		    - 0.00004 * sin(mm + m + 2 * f)
		    + 0.00004 * sin(mm - 2 * m)
		    + 0.00003 * sin(mm + m - 2 * f)
		    + 0.00003 * sin(3 * m)
		    + 0.00002 * sin(2 * mm - 2 * f)
		    + 0.00002 * sin(mm - m + 2 * f)
		    - 0.00002 * sin(3 * mm + m);
		c += q < 0.5 ? w : -w;
	}
	for (i = 0; i < 14; i++)
		c += a[i][2] * sin((a[i][0] + a[i][1] * k - (i ? 0 : 0.009173 * t2)) * DEG);
	return jde + c;
}

/* The first of the moon's four phases at or after ms: its time, and which
 * (0 new, 1 first quarter, 2 full, 3 last quarter). Unix milliseconds, in
 * universal time (dynamical time less ΔT, about 69 s these years). */
long long
dv_moonquarter(long long ms, int *quarter)
{
	double k = floor((ms / 86400000.0 + 2440587.5 - 2451550.09766) / 29.530588861 * 4) / 4 - 0.25;
	long long t;
	int i;

	for (i = 0; i < 8; i++, k += 0.25) {
		t = llround((quarterjde(k) - 2440587.5) * 86400000.0) - 69000;
		if (t >= ms) {
			if (quarter)
				*quarter = (int)lround((k - floor(k)) * 4) % 4;
			return t;
		}
	}
	return t; /* not reached: a quarter is never more than a week and a day off its mean */
}

/* The moon at phase on a disc of radius r centred on x, y: the dark part
 * faint, the lit part, the limb and then the terminator back, in rgb. */
void
dv_moon(cairo_t *cr, double x, double y, double r, double phase, const double rgb[3])
{
	double squash = cos(2 * M_PI * phase), side = phase > 0.5 ? -1 : 1;
	int i, steps = 28;

	cairo_arc(cr, x, y, r, 0, 2 * M_PI);
	dv_rgba(cr, rgb, 0.22);
	cairo_fill(cr);
	cairo_move_to(cr, x + side * r * sin(0), y - r * cos(0));
	for (i = 1; i <= steps; i++)
		cairo_line_to(cr, x + side * r * sin(M_PI * i / steps), y - r * cos(M_PI * i / steps));
	for (i = steps; i >= 0; i--)
		cairo_line_to(cr, x + side * r * squash * sin(M_PI * i / steps), y - r * cos(M_PI * i / steps));
	cairo_close_path(cr);
	dv_rgba(cr, rgb, 1);
	cairo_fill(cr);
}
