// The Moon's face from NASA's maps (data/: the LRO camera's colour and
// LOLA's heights), lit as the Moon reflects light, its relief casting
// shadows, the night side lit by the Earth and the Earth's shadow on it in
// an eclipse. A picture is made per pixel, on every core.
#pragma once

#include <cairo.h>
#include <string>

namespace face {

// Reads data/albedo.webp and data/height.png from dir; false if it can't,
// and render() then gives an empty picture.
bool load(const std::string &dir);
bool ready();

// Which way the Moon is turned: the selenographic directions (x toward its
// mean Earth-facing point, y east, z north) of the picture's right, down,
// and toward the viewer.
struct Pose {
	double right[3], down[3], toward[3];
};
// From the Earth: optical libration in longitude and latitude, and the
// north pole at position angle axis from the picture's top (degrees, the
// angle growing toward the left, as east is on the sky).
Pose fromearth(double libl, double libb, double axis);
// From above the north pole of the ecliptic, the Earth at (dx, dy) from it
// on the picture (a unit vector, y down).
Pose fromabove(double dx, double dy);

struct Light {
	double sun[3] = {0, 0, 1}; // toward the Sun: x right, y down, z toward the viewer
	double phaseangle = 0;     // Sun, Moon and viewer, degrees
	double dark = 0;           // the night side's light from the Earth, a share of the day side's
	double bright = 1;         // the exposure, times this: an icon's few pixels need more
	bool shadow = false;       // the Earth's shadow: its centre and radii on the picture, in Moon radii
	double sx = 0, sy = 0, umbra = 0, penumbra = 0;
	double air[3] = {1, 1, 1}; // what the air lets through, by channel
	double sky[3] = {-1, -1, -1}; // the sky behind it (sRGB, 0 to 1), its light added to the Moon's; none when below 0
};

// The Moon on a picture diam pixels across, the disc filling it and clear
// outside it: ARGB32, premultiplied. The caller destroys it. With a sky
// the disc is the Moon's light and the sky's added, as the air's glow lies
// over it, so its night side is the sky's colour; without, it is the
// Moon's light alone, its night side black but for the Earth's light.
cairo_surface_t *render(int diam, const Pose &pose, const Light &light);

} // namespace face
