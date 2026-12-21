// face.cpp: the Moon's face, a pixel at a time. See face.hpp.
//
// Each pixel of the disc is a point on the sphere, turned into selenographic
// latitude and longitude: its colour is the LRO camera's map there, its
// slope LOLA's heights round it. It is lit by the lunar-Lambert law with
// McEwen's fit (1991), so the full moon is as bright at its edge as in its
// middle and the terminator softens as on the real one, and a point near
// the terminator looks toward the Sun across the heights drawn round it, so
// crater walls and mountains cast shadows, soft by the Sun's width. Beyond
// the terminator a peak still in sunlight shines.

#include "face.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <png.h>
#include <thread>
#include <vector>

#include "scionux.h"

namespace face {
namespace {

constexpr float pi = 3.14159265f;
constexpr float moonkm = 1737.4f;
// the relief drawn as it is
constexpr float relief = 1;
// the highest point over the mean radius, in Moon radii
constexpr float highest = 10.6f / moonkm * relief;
// the Sun's half width, radians: how soft shadows' edges are
constexpr float sunhalf = 0.00465f;
// how bright the day side is drawn: its brightest part, as a share of the
// albedo, before the shoulder
constexpr float exposure = 1.5f;
// the copper light in the umbra, sunlight bent through the Earth's air
constexpr float copper[3] = {1.0f, 0.27f, 0.07f};
// in an eclipse the eye opens up to the brightest part of the disc, at
// most this much: a sliver of sunlight left keeps the umbra nearly black,
// and in totality the umbra itself shows
constexpr float widest = 70;
// the Earth's light is bluer than the Sun's
constexpr float earthlight[3] = {0.80f, 0.90f, 1.0f};
// how much of the map's colour is kept: it was made from three of the
// camera's bands and keeps their colour, which the eye sees only faintly
constexpr float chroma = 0.5f;
// the maria against the highlands, as a photograph has them: the map's
// albedo to this power, its brightest kept where it was
constexpr float contrast = 1.35f;

struct Albedo {
	int w, h;
	std::vector<uint32_t> px; // xRGB, sRGB
};
struct Heights {
	int w, h;
	std::vector<float> km; // over 1737.4 km
};
// each a mip chain, each level half the last
std::vector<Albedo> albedo;
std::vector<Heights> heights;
float linear[256];
// sRGB to linear in sixteenths: a blend of texels is made in sRGB, a
// grey level's difference at most, and turned to light once
float linear16[256 * 16];
uint8_t srgb[4097];

// atan2 to within 1e-5 radians (17 m on the Moon), several times quicker
inline float fastatan2(float y, float x)
{
	float ax = std::fabs(x), ay = std::fabs(y), mx = std::max(ax, ay);
	if (mx == 0)
		return 0;
	float a = std::min(ax, ay) / mx, s = a * a;
	float r = a * (0.99997726f +
	               s * (-0.33262347f + s * (0.19354346f + s * (-0.11643287f + s * (0.05265332f + s * -0.01172120f)))));
	if (ay > ax)
		r = pi / 2 - r;
	if (x < 0)
		r = pi - r;
	return y < 0 ? -r : r;
}

// The cores, not counting a core's second thread: work like this keeps a
// core's units busy, so a second thread on it doubles the CPU time for
// nothing.
int cores()
{
	static int n = [] {
		int all = static_cast<int>(std::thread::hardware_concurrency());
		char line[64] = "";
		if (FILE *fp = std::fopen("/sys/devices/system/cpu/cpu0/topology/thread_siblings_list", "r")) {
			if (!std::fgets(line, sizeof line, fp))
				line[0] = '\0';
			std::fclose(fp);
		}
		bool twice = std::strpbrk(line, ",-") != nullptr;
		return std::clamp(twice ? all / 2 : all, 1, 16);
	}();
	return n;
}

// f(from, to) over the rows, on every core when there are enough of them
template <class F>
void rows(int h, F &&f)
{
	int nt = h < 64 ? 1 : cores();
	std::atomic<int> next{0};
	auto work = [&] {
		for (int r; (r = next.fetch_add(4)) < h;)
			f(r, std::min(h, r + 4));
	};
	std::vector<std::thread> ts;
	for (int t = 1; t < nt; t++)
		ts.emplace_back(work);
	work();
	for (auto &t : ts)
		t.join();
}

// The map as it is drawn: less colour, more contrast, in linear light and
// back to sRGB.
uint32_t develop(uint32_t p)
{
	float c[3];
	for (int i = 0; i < 3; i++)
		c[i] = linear[(p >> (16 - 8 * i)) & 255];
	float grey = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
	float lift = grey > 0 ? std::pow(grey / 0.7f, contrast - 1) : 0;
	uint32_t out = 0xff000000;
	for (int i = 0; i < 3; i++) {
		float v = std::clamp((grey + (c[i] - grey) * chroma) * lift, 0.0f, 1.0f);
		out |= static_cast<uint32_t>(srgb[static_cast<int>(v * 4096)]) << (16 - 8 * i);
	}
	return out;
}

bool readalbedo(const std::string &path)
{
	cairo_surface_t *s = dv_image(path.c_str(), 0, 0);
	if (!s)
		return false;
	int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
	int stride = cairo_image_surface_get_stride(s);
	const unsigned char *d = cairo_image_surface_get_data(s);
	if (!d || w < 64 || h < 32) {
		cairo_surface_destroy(s);
		return false;
	}
	Albedo a{w, h, std::vector<uint32_t>(static_cast<size_t>(w) * h)};
	rows(h, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			const uint32_t *in = reinterpret_cast<const uint32_t *>(d + static_cast<size_t>(y) * stride);
			for (int x = 0; x < w; x++)
				a.px[static_cast<size_t>(y) * w + x] = develop(in[x]);
		}
	});
	cairo_surface_destroy(s);
	albedo.push_back(std::move(a));
	while (albedo.back().w >= 64) {
		const Albedo &b = albedo.back();
		Albedo n{b.w / 2, b.h / 2, {}};
		n.px.resize(static_cast<size_t>(n.w) * n.h);
		for (int y = 0; y < n.h; y++)
			for (int x = 0; x < n.w; x++) {
				const uint32_t *p = &b.px[static_cast<size_t>(2 * y) * b.w + 2 * x];
				uint32_t q[4] = {p[0], p[1], p[b.w], p[b.w + 1]}, out = 0xff000000;
				for (int c = 0; c < 3; c++) {
					unsigned sum = 0;
					for (uint32_t t : q)
						sum += (t >> (16 - 8 * c)) & 255;
					out |= ((sum + 2) / 4) << (16 - 8 * c);
				}
				n.px[static_cast<size_t>(y) * n.w + x] = out;
			}
		albedo.push_back(std::move(n));
	}
	return true;
}

// 16-bit grey: km = value * 0.02 - 10
bool readheights(const std::string &path)
{
	FILE *fp = std::fopen(path.c_str(), "rb");
	if (!fp)
		return false;
	png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
	png_infop info = png ? png_create_info_struct(png) : nullptr;
	std::vector<uint16_t> row;
	Heights l{0, 0, {}};
	if (!info || setjmp(png_jmpbuf(png))) {
		png_destroy_read_struct(&png, &info, nullptr);
		std::fclose(fp);
		return false;
	}
	png_init_io(png, fp);
	png_read_info(png, info);
	l.w = png_get_image_width(png, info);
	l.h = png_get_image_height(png, info);
	if (png_get_bit_depth(png, info) != 16 || png_get_color_type(png, info) != PNG_COLOR_TYPE_GRAY || l.w < 64 ||
	    png_get_interlace_type(png, info) != PNG_INTERLACE_NONE) {
		png_destroy_read_struct(&png, &info, nullptr);
		std::fclose(fp);
		return false;
	}
	if constexpr (std::endian::native == std::endian::little)
		png_set_swap(png);
	row.resize(l.w);
	l.km.resize(static_cast<size_t>(l.w) * l.h);
	for (int y = 0; y < l.h; y++) {
		png_read_row(png, reinterpret_cast<png_bytep>(row.data()), nullptr);
		for (int x = 0; x < l.w; x++)
			l.km[static_cast<size_t>(y) * l.w + x] = row[x] * 0.02f - 10;
	}
	png_read_end(png, nullptr);
	png_destroy_read_struct(&png, &info, nullptr);
	std::fclose(fp);
	heights.push_back(std::move(l));
	while (heights.back().w >= 64) {
		const Heights &b = heights.back();
		Heights n{b.w / 2, b.h / 2, {}};
		n.km.resize(static_cast<size_t>(n.w) * n.h);
		for (int y = 0; y < n.h; y++)
			for (int x = 0; x < n.w; x++) {
				const float *p = &b.km[static_cast<size_t>(2 * y) * b.w + 2 * x];
				n.km[static_cast<size_t>(y) * n.w + x] = (p[0] + p[1] + p[b.w] + p[b.w + 1]) / 4;
			}
		heights.push_back(std::move(n));
	}
	return true;
}

// x is never more than a map's width off it
inline int wrap(int x, int w)
{
	return x < 0 ? x + w : x >= w ? x - w : x;
}

// floor for x above -1, without the library's call
inline int below(float x)
{
	return static_cast<int>(x + 1) - 1;
}

// log2 to a hundredth, from the float's bits: enough to pick a map's level
inline float roughlog2(float x)
{
	uint32_t b = std::bit_cast<uint32_t>(x);
	float m = std::bit_cast<float>((b & 0x007fffff) | 0x3f800000); // 1 to 2
	return static_cast<float>(static_cast<int>(b >> 23) - 127) + (-0.34484843f * m + 2.02466578f) * m - 1.67487759f;
}

// u round the Moon from longitude -180, v from the north pole to the south,
// both 0 to 1; bilinear, in sRGB's 0 to 255
void albedoat(const Albedo &l, float u, float v, float out[3])
{
	float x = u * l.w - 0.5f, y = v * l.h - 0.5f;
	int x0 = below(x), y0 = below(y);
	float fx = x - x0, fy = y - y0;
	int x1 = wrap(x0 + 1, l.w), y1 = std::clamp(y0 + 1, 0, l.h - 1);
	x0 = wrap(x0, l.w);
	y0 = std::clamp(y0, 0, l.h - 1);
	uint32_t p00 = l.px[static_cast<size_t>(y0) * l.w + x0], p10 = l.px[static_cast<size_t>(y0) * l.w + x1];
	uint32_t p01 = l.px[static_cast<size_t>(y1) * l.w + x0], p11 = l.px[static_cast<size_t>(y1) * l.w + x1];
	for (int c = 0; c < 3; c++) {
		int sh = 16 - 8 * c;
		float a = (p00 >> sh) & 255, b = (p10 >> sh) & 255, d = (p01 >> sh) & 255, e = (p11 >> sh) & 255;
		float top = a + (b - a) * fx, bottom = d + (e - d) * fx;
		out[c] = top + (bottom - top) * fy;
	}
}

// between the two levels lod falls between, in linear light
void albedolod(float u, float v, float lod, float out[3])
{
	int n = static_cast<int>(albedo.size());
	if (lod <= 0) {
		albedoat(albedo[0], u, v, out);
	} else {
		int l = static_cast<int>(lod);
		if (l >= n - 1) {
			albedoat(albedo[n - 1], u, v, out);
		} else {
			float b[3], f = lod - l;
			albedoat(albedo[l], u, v, out);
			albedoat(albedo[l + 1], u, v, b);
			for (int c = 0; c < 3; c++)
				out[c] += (b[c] - out[c]) * f;
		}
	}
	for (int c = 0; c < 3; c++)
		out[c] = linear16[std::min(static_cast<int>(out[c] * 16), 256 * 16 - 1)];
}

// the height, and how fast it rises a texel east (dx) and south (dy): the
// slope of the bilinear patch, from the same four texels
float heightat(const Heights &l, float u, float v, float &dx, float &dy)
{
	float x = u * l.w - 0.5f, y = v * l.h - 0.5f;
	int x0 = below(x), y0 = below(y);
	float fx = x - x0, fy = y - y0;
	int x1 = wrap(x0 + 1, l.w), y1 = std::clamp(y0 + 1, 0, l.h - 1);
	x0 = wrap(x0, l.w);
	y0 = std::clamp(y0, 0, l.h - 1);
	const float *r0 = &l.km[static_cast<size_t>(y0) * l.w], *r1 = &l.km[static_cast<size_t>(y1) * l.w];
	float a = r0[x0], b = r0[x1], c = r1[x0], d = r1[x1];
	float top = a + (b - a) * fx, bottom = c + (d - c) * fx;
	dx = (b - a) + (d - c - b + a) * fy;
	dy = bottom - top;
	return top + (bottom - top) * fy;
}

// how much of the Sun's disc shows over an edge t of its half widths above
// its middle (-1 all of it, 1 none)
inline float sunshown(float t)
{
	if (t <= -1)
		return 1;
	if (t >= 1)
		return 0;
	return (std::acos(t) - t * std::sqrt(1 - t * t)) / pi;
}

inline float dot(const float a[3], const float b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

struct Pixel {
	float a[3]; // albedo, linear
	float n[3]; // the surface's normal, on the picture
	float z;    // the sphere's depth there
};

} // namespace

bool load(const std::string &dir)
{
	auto tolinear = [](double c) { return static_cast<float>(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4)); };
	for (int i = 0; i < 256; i++)
		linear[i] = tolinear(i / 255.0);
	for (int i = 0; i < 256 * 16; i++)
		linear16[i] = tolinear((i + 0.5) / 16 / 255.0);
	for (int i = 0; i <= 4096; i++) {
		double c = i / 4096.0, s = c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
		srgb[i] = static_cast<uint8_t>(std::lround(std::clamp(s, 0.0, 1.0) * 255));
	}
	albedo.clear();
	heights.clear();
	bool high = false;
	std::thread other([&] { high = readheights(dir + "/height.png"); });
	bool coloured = readalbedo(dir + "/albedo.webp");
	other.join();
	if (!coloured || !high) {
		albedo.clear();
		heights.clear();
		return false;
	}
	return true;
}

bool ready()
{
	return !albedo.empty() && !heights.empty();
}

Pose fromearth(double libl, double libb, double axis)
{
	const double deg = M_PI / 180;
	double cb = std::cos(libb * deg), sb = std::sin(libb * deg), cl = std::cos(libl * deg), sl = std::sin(libl * deg);
	double p = axis * deg, ex = std::cos(p), ey = -std::sin(p), nx = -std::sin(p), ny = -std::cos(p);
	// the sub-Earth point, and east and north on the disc
	double depth[3] = {cb * cl, cb * sl, sb}, east[3] = {-sl, cl, 0}, north[3] = {-sb * cl, -sb * sl, cb};
	Pose o;
	for (int i = 0; i < 3; i++) {
		o.right[i] = ex * east[i] + nx * north[i];
		o.down[i] = ey * east[i] + ny * north[i];
		o.toward[i] = depth[i];
	}
	return o;
}

Pose fromabove(double dx, double dy)
{
	return {{dx, dy, 0}, {dy, -dx, 0}, {0, 0, 1}};
}

cairo_surface_t *render(int diam, const Pose &pose, const Light &light)
{
	diam = std::max(diam, 1);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, diam, diam);
	if (!ready() || cairo_surface_status(s) != CAIRO_STATUS_SUCCESS)
		return s;
	cairo_surface_flush(s);
	unsigned char *data = cairo_image_surface_get_data(s);
	int stride = cairo_image_surface_get_stride(s);
	size_t n = static_cast<size_t>(diam) * diam;
	// the surface under the pixels, kept for the two sizes and poses made
	// last: while the Moon moves only its light changes from frame to frame
	struct Surface {
		int diam = 0;
		Pose pose{};
		long used = 0;
		std::vector<Pixel> px;
		std::vector<float> hz, cov;
	};
	static Surface kept[2];
	static long clock;
	auto samepose = [&](const Surface &k) {
		return k.diam == diam && std::memcmp(&k.pose, &pose, sizeof pose) == 0;
	};
	Surface *sf = samepose(kept[0]) ? &kept[0] : samepose(kept[1]) ? &kept[1] : nullptr;
	bool same = sf != nullptr;
	if (!sf) {
		sf = kept[0].used <= kept[1].used ? &kept[0] : &kept[1];
		sf->diam = diam;
		sf->pose = pose;
		sf->px.resize(n);
		sf->hz.resize(n);
		sf->cov.resize(n);
	}
	sf->used = ++clock;
	std::vector<Pixel> &px = sf->px;
	std::vector<float> &hz = sf->hz, &cov = sf->cov;

	const float rad = diam / 2.0f;
	float R[3], D[3], V[3], L[3];
	double ls = std::sqrt(light.sun[0] * light.sun[0] + light.sun[1] * light.sun[1] + light.sun[2] * light.sun[2]);
	for (int i = 0; i < 3; i++) {
		R[i] = static_cast<float>(pose.right[i]);
		D[i] = static_cast<float>(pose.down[i]);
		V[i] = static_cast<float>(pose.toward[i]);
		L[i] = static_cast<float>(ls > 0 ? light.sun[i] / ls : i == 2);
	}
	// texels a radian, at each map's finest
	const float atex = albedo[0].h / pi, htex = heights[0].h / pi;
	const int nh = static_cast<int>(heights.size());

	// the surface: colour, slope and height under each pixel, unless
	// it is the one made last at this size and pose
	if (!same)
		rows(diam, [&](int j0, int j1) {
			for (int j = j0; j < j1; j++)
				for (int i = 0; i < diam; i++) {
					size_t k = static_cast<size_t>(j) * diam + i;
					float x = (i + 0.5f - rad) / rad, y = (j + 0.5f - rad) / rad, rr = x * x + y * y, d = std::sqrt(rr);
					float c = std::clamp((1 - d) * rad + 0.5f, 0.0f, 1.0f);
					cov[k] = c;
					hz[k] = 0;
					if (c <= 0)
						continue;
					// a pixel on the edge is lit as the part of it inside
					float edge = 1 - 0.5f / rad;
					if (d > edge)
						x *= edge / d, y *= edge / d, rr = edge * edge;
					float z = std::sqrt(1 - rr);
					float v[3];
					for (int m = 0; m < 3; m++)
						v[m] = x * R[m] + y * D[m] + z * V[m];
					float cp = std::sqrt(v[0] * v[0] + v[1] * v[1]);
					float lat = fastatan2(v[2], cp), lon = fastatan2(v[1], v[0]);
					float u = lon / (2 * pi) + 0.5f, t = 0.5f - lat / pi;
					// a pixel's width on the Moon, radians, wider where it slants away
					float wide = 1 / (rad * std::sqrt(std::max(z, 0.03f)));
					Pixel &p = px[k];
					albedolod(u, t, roughlog2(atex * wide), p.a);
					const Heights &H = heights[std::clamp(below(std::max(roughlog2(htex * wide), -0.5f) + 0.5f), 0, nh - 1)];
					float hx, hy, h0 = heightat(H, u, t, hx, hy);
					float se = hx / ((2 * pi / H.w) * moonkm * std::max(cp, 0.05f)) * relief;
					float sn = -hy / ((pi / H.h) * moonkm) * relief;
					float ci = 1 / std::max(cp, 1e-6f);
					float east[3] = {-v[1] * ci, v[0] * ci, 0}, north[3] = {-v[2] * v[0] * ci, -v[2] * v[1] * ci, cp};
					float ns[3];
					for (int m = 0; m < 3; m++)
						ns[m] = v[m] - se * east[m] - sn * north[m];
					float nl = 1 / std::sqrt(dot(ns, ns));
					p.n[0] = dot(ns, R) * nl;
					p.n[1] = dot(ns, D) * nl;
					p.n[2] = dot(ns, V) * nl;
					p.z = z;
					hz[k] = z * h0 / moonkm * relief;
				}
		});

	// lunar-Lambert: brightness = albedo (2 L mu0 / (mu0 + mu) + (1 - L) mu0)
	double a = std::clamp(light.phaseangle, 0.0, 180.0);
	float lph = static_cast<float>(std::clamp(1 - 0.019 * a + 2.42e-4 * a * a - 1.46e-6 * a * a * a, 0.0, 1.0));
	auto bracket = [lph](float mu0, float mu) { return 2 * lph * mu0 / (mu0 + mu + 1e-6f) + (1 - lph) * mu0; };
	// the brightest part of a smooth Moon is drawn at the exposure, as the
	// eye takes a crescent in as readily as a full moon
	float brightest = 1e-4f;
	for (int q = 0; q < 48 * 48 + 360; q++) {
		float x, y;
		if (q < 48 * 48)
			x = (q % 48 + 0.5f) / 24 - 1, y = (q / 48 + 0.5f) / 24 - 1;
		else
			x = 0.999f * std::cos((q - 48 * 48) * pi / 180), y = 0.999f * std::sin((q - 48 * 48) * pi / 180);
		float rr = x * x + y * y;
		if (rr >= 1)
			continue;
		float z = std::sqrt(1 - rr), mu0 = x * L[0] + y * L[1] + z * L[2];
		if (mu0 > 0)
			brightest = std::max(brightest, bracket(mu0, std::max(z, 1e-3f)));
	}
	const float gain = exposure * static_cast<float>(light.bright) / brightest;

	// the Earth's shadow, as a share of full sunlight: the Sun partly
	// hidden in the penumbra, and in the umbra only the light the Earth's
	// air bends in, darkest in its middle; a little blue at its edge, from
	// the ozone
	const float ux = static_cast<float>(light.sx), uy = static_cast<float>(light.sy);
	const float umbra = static_cast<float>(light.umbra), penumbra = static_cast<float>(light.penumbra);
	struct Shade {
		float sun, bent, blue;
	};
	auto shade = [&](float x, float y) {
		Shade s{1, 0, 0};
		float dd = std::hypot(x - ux, y - uy), q = dd / umbra;
		if (dd < umbra)
			s.sun = 0;
		else if (dd < penumbra)
			s.sun = sunshown(1 - 2 * (dd - umbra) / (penumbra - umbra));
		if (q < 1)
			s.bent = 0.0012f + 0.0048f * q * q * q;
		else if (q < 1.2f)
			s.bent = 0.006f * (1 - (q - 1) / 0.2f);
		if (q > 0.85f && q < 1.15f)
			s.bent += 0.0008f * (1 - std::fabs(q - 1) / 0.15f), s.blue = 0.0008f * (1 - std::fabs(q - 1) / 0.15f);
		return s;
	};
	float open = 1;
	if (light.shadow) {
		float most = 0;
		for (int q = 0; q < 64 * 64; q++) {
			float x = (q % 64 + 0.5f) / 32 - 1, y = (q / 64 + 0.5f) / 32 - 1;
			if (x * x + y * y < 1) {
				Shade s = shade(x, y);
				most = std::max(most, s.sun + s.bent);
			}
		}
		open = std::clamp(1 / most, 1.0f, widest);
	}

	// looking toward the Sun across the relief: a step a pixel
	const float lxy = std::sqrt(L[0] * L[0] + L[1] * L[1]);
	const float stepx = lxy > 0 ? L[0] / lxy : 0, stepy = lxy > 0 ? L[1] / lxy : 0;
	const float rise = lxy > 0 ? L[2] / lxy / rad : 0;
	const float reach = 1 / (rad * lxy * lxy + 1e-6f);
	const int steps = static_cast<int>(0.25f * rad) + 2;
	auto seen = [&](int i, int j, float x, float y, float z0) {
		float ray = z0, best = -1e9f;
		// where the line comes nearest the middle: the sphere is highest there
		float along = -(x * stepx + y * stepy) * rad, across = x * stepy - y * stepx;
		// a pixel at a time near, coarser farther, where a shadow's edge is
		// softer anyway
		for (int s = 1, last = 0; s <= steps; last = s, s += 1 + s / 12) {
			float qx = i + 0.5f + stepx * s, qy = j + 0.5f + stepy * s;
			if (qx < 0 || qy < 0 || qx >= diam || qy >= diam)
				break;
			float xs = (qx - rad) / rad, ys = (qy - rad) / rad, r2 = xs * xs + ys * ys;
			if (r2 >= 1)
				break;
			ray += rise * (s - last);
			size_t k = static_cast<size_t>(qy) * diam + static_cast<size_t>(qx);
			float over = std::sqrt(1 - r2) + hz[k] - ray, t = over / (s * reach);
			if (t > best) {
				best = t;
				if (best >= sunhalf)
					return 0.0f;
			}
			// nothing further on can rise above the ray
			float low = s > along ? r2 : across * across;
			float top = std::sqrt(std::max(0.0f, (1 + highest) * (1 + highest) - low));
			if (ray - top > sunhalf * s * reach)
				break;
		}
		return sunshown(best / sunhalf);
	};

	const float dark = static_cast<float>(light.dark) * exposure;
	float air[3], sky[3] = {0, 0, 0};
	for (int c = 0; c < 3; c++) {
		air[c] = static_cast<float>(light.air[c]);
		if (light.sky[c] > 0)
			sky[c] = linear[std::clamp(static_cast<int>(std::lround(light.sky[c] * 255)), 0, 255)];
	}

	rows(diam, [&](int j0, int j1) {
		for (int j = j0; j < j1; j++) {
			uint32_t *row = reinterpret_cast<uint32_t *>(data + static_cast<size_t>(j) * stride);
			for (int i = 0; i < diam; i++) {
				size_t k = static_cast<size_t>(j) * diam + i;
				float c = cov[k];
				if (c <= 0) {
					row[i] = 0;
					continue;
				}
				const Pixel &p = px[k];
				float x = (i + 0.5f - rad) / rad, y = (j + 0.5f - rad) / rad, d = std::sqrt(x * x + y * y);
				float edge = 1 - 0.5f / rad;
				if (d > edge)
					x *= edge / d, y *= edge / d;
				float mu0 = dot(p.n, L), sun = 0;
				if (mu0 > 0) {
					float flat = x * L[0] + y * L[1] + p.z * L[2];
					float vis = lxy > 1e-3f && flat < 0.95f ? seen(i, j, x, y, p.z + hz[k]) : 1;
					sun = bracket(mu0, std::max(p.n[2], 0.05f)) * vis * gain;
				}
				float bent = 0, blue = 0;
				if (light.shadow) {
					Shade s = shade(x, y);
					sun *= s.sun * open;
					bent = s.bent * open * exposure;
					blue = s.blue * open * exposure;
				}
				uint32_t out = static_cast<uint32_t>(std::lround(c * 255)) << 24;
				for (int ch = 0; ch < 3; ch++) {
					float e = p.a[ch] * ((sun + bent * copper[ch]) * air[ch] + blue * (ch == 2 ? 1 : ch == 1 ? 0.6f : 0) +
					                     dark * earthlight[ch]) +
					          sky[ch];
					// a shoulder, so the brightest rays and craters don't clip
					if (e > 0.8f) {
						float over = (e - 0.8f) / 0.2f;
						e = 0.8f + 0.2f * over / (1 + over);
					}
					float sv = srgb[static_cast<int>(std::min(e, 1.0f) * 4096)] * c;
					out |= static_cast<uint32_t>(sv + 0.5f) << (16 - 8 * ch);
				}
				row[i] = out;
			}
		}
	});
	cairo_surface_mark_dirty(s);
	return s;
}

} // namespace face
