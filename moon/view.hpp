// sxn-moon's state and drawing. draw() makes the whole window from the
// state and the sky, onto any cairo context, in units; layout() and the
// geometry below are shared with the pointer's hit tests.
#pragma once

#include <string>

#include "sky.hpp"

enum class View { Orbit, Tonight, Jupiter };
inline constexpr int nviews = 3;

enum class Drag { Still, Timeline, Orbit };

struct State {
	Ms at = 0;           // the time shown
	bool live = true;    // following the clock
	bool playing = false;
	int speed = 2;       // in speeds[]
	View view = View::Orbit;
	bool help = false;   // the keys' overlay
	bool asking = false; // the go-to field
	std::string typed;
	bool quit = false;
	double px = -1, py = -1; // the pointer, in units
	Drag drag = Drag::Still;
	Ms dragfrom = 0, dragto = 0; // the month held while the timeline is dragged
};

struct Layout {
	DvRect top, tabs[nviews], view, side, timeline;
};
Layout layout(double w, double h);

// The orbit's centre (the Earth) and its mean radius.
struct Orbit {
	double cx, cy, r;
};
Orbit orbitgeo(const DvRect &view);
// Where the Moon is drawn in the Orbit view at t.
void orbitmoon(const Orbit &o, Ms t, double *x, double *y);

// The timeline's track and the month it shows.
double timelinex(const DvRect &r, Ms from, Ms to, Ms t);
Ms timelineat(const DvRect &r, Ms from, Ms to, double x);

void draw(cairo_t *cr, const DvTheme &t, const State &s, const Sky &sky, const Jove *jove, const Place &place, Ms now,
          double w, double h);
