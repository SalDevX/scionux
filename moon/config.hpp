// sxn-moon's look: sizes in the session's units, the speeds it plays at.
#pragma once

inline constexpr const char *font = "JetBrainsMono Nerd Font"; // the bar's, as every panel uses
inline constexpr int winw = 1000, winh = 700;                  // the window at first
inline constexpr int minw = 820, minh = 600;
inline constexpr int pad = 20;        // round the window's edges
inline constexpr int topbarh = 42;    // the time shown and the views
inline constexpr int sidew = 290;     // the facts at the right
inline constexpr int timelineh = 82;  // the month along the bottom
inline constexpr int gap = 16;        // between those
inline constexpr int framems = 33;    // a frame while playing

// Playing: the sky's time a second of ours.
inline constexpr struct {
	double secs;
	const char *name;
} speeds[] = {
	{3600, "an hour a second"},  {6 * 3600, "6 hours a second"}, {86400, "a day a second"},
	{3 * 86400, "3 days a second"}, {7 * 86400, "a week a second"},
};
inline constexpr int nspeeds = sizeof speeds / sizeof *speeds;
inline constexpr int firstspeed = 2;

inline constexpr int jupiterdays = 4; // the great moons' paths ahead

// The Moon's distance at its nearest and farthest these centuries, for
// the gauge.
inline constexpr double nearestkm = 356400, farthestkm = 406700;
