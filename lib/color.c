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
