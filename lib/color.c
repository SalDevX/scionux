/* libscionux: colours. sRGB's curve, and Björn Ottosson's OKLab, where equal
 * steps look equal. No X here. */
#include <math.h>

#include "scionux.h"

double
dv_tolinear(double v)
{
	return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

double
dv_fromlinear(double v)
{
	return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - 0.055;
}

void
dv_tolab(const double rgb[3], double lab[3])
{
	double r = dv_tolinear(rgb[0]), g = dv_tolinear(rgb[1]), b = dv_tolinear(rgb[2]);
	double l = cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
	double m = cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
	double s = cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);

	lab[0] = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
	lab[1] = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
	lab[2] = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
}

int
dv_fromlab(const double lab[3], double rgb[3])
{
	double l = pow(lab[0] + 0.3963377774 * lab[1] + 0.2158037573 * lab[2], 3);
	double m = pow(lab[0] - 0.1055613458 * lab[1] - 0.0638541728 * lab[2], 3);
	double s = pow(lab[0] - 0.0894841775 * lab[1] - 1.2914855480 * lab[2], 3);
	double v[3] = {
		4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
		-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
		-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s,
	};
	int in = 1;

	for (int i = 0; i < 3; i++) {
		in &= v[i] > -0.0005 && v[i] < 1.0005;
		rgb[i] = dv_fromlinear(fmin(1, fmax(0, v[i])));
	}
	return in;
}

static double
luminance(const double c[3])
{
	return 0.2126 * dv_tolinear(c[0]) + 0.7152 * dv_tolinear(c[1]) + 0.0722 * dv_tolinear(c[2]);
}

double
dv_contrast(const double a[3], const double b[3])
{
	double x = luminance(a) + 0.05, y = luminance(b) + 0.05;

	return x > y ? x / y : y / x;
}

/* c moved by steps of lightness until it reads on ground: how many it took,
 * or a thousand more when the end came first. */
static int
moveuntil(const double c[3], const double ground[3], double ratio, double step, double out[3])
{
	double lab[3];
	int n = 0;

	dv_tolab(c, lab);
	while (dv_contrast(out, ground) < ratio) {
		if (lab[0] < 0.01 || lab[0] > 0.99)
			return n + 1000;
		lab[0] += step;
		/* near white and black the screen has less colour to give */
		if (!dv_fromlab(lab, out))
			lab[1] *= 0.96, lab[2] *= 0.96;
		n++;
	}
	return n;
}

void
dv_readable(const double c[3], const double ground[3], double ratio, double out[3])
{
	double up[3] = { c[0], c[1], c[2] }, down[3] = { c[0], c[1], c[2] };
	int nup = moveuntil(c, ground, ratio, 0.01, up), ndown = moveuntil(c, ground, ratio, -0.01, down);

	/* neither reads: the end further from the ground */
	if (nup >= 1000 && ndown >= 1000)
		nup = dv_contrast(up, ground) >= dv_contrast(down, ground) ? 0 : 2000;
	for (int i = 0; i < 3; i++)
		out[i] = nup <= ndown ? up[i] : down[i];
}
