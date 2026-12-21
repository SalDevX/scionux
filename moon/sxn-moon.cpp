// sxn-moon: the Moon, where it is and how it looks, at any time. Its orbit
// seen from above the north pole, the Moon as it looks from here, and
// Jupiter's four great moons, with the month along the bottom to move
// through, and time to play forward.
//
// The astronomy is libscionux's (lib/astro.c, after Meeus), which the
// calendar shares; this is C++20 on the C library, in three parts:
//   - sky.cpp, the model: the sky at an instant, no X and no drawing;
//   - view.cpp, the window drawn from the state and the sky, in units;
//   - here, the keys, the pointer and X: one window at the session's scale
//     (_SXN_SCALE), following the theme (_SXN_THEME). It waits on X, and on
//     a timer only while playing (a frame) or following the clock (the next
//     minute).
// --frame draws one picture without a display; --check tests the astronomy
// against Meeus' worked examples and known eclipses, and the keys.

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <poll.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <format>
#include <optional>
#include <string>
#include <thread>

#include "config.hpp"
#include "face.hpp"
#include "view.hpp"

namespace {

Ms
clockms()
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return static_cast<Ms>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

Ms
steadyms()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<Ms>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

void
go(State &s, Ms t)
{
	s.at = std::clamp(t, earliest, latest - 1);
	s.live = false;
}

// ---------------------------------------------------------------- keys

// The go-to field's: a date and maybe a time; a date it can't read keeps
// the field open.
void
typing(State &s, KeySym k)
{
	switch (k) {
	case XK_Return:
	case XK_KP_Enter:
		if (auto t = parsewhen(s.typed)) {
			go(s, *t);
			s.playing = false;
			s.asking = false;
		}
		break;
	case XK_Escape:
		s.asking = false;
		break;
	case XK_BackSpace:
		if (!s.typed.empty())
			s.typed.pop_back();
		break;
	default:
		if (k >= XK_KP_0 && k <= XK_KP_9)
			k = XK_0 + (k - XK_KP_0);
		if (s.typed.size() < 16 && ((k >= XK_0 && k <= XK_9) || k == XK_minus || k == XK_colon || k == XK_space))
			s.typed += static_cast<char>(k);
	}
}

// What a key does; now is the clock's time. The overlay and the field take
// the keys while they're open.
void
press(State &s, KeySym k, Ms now)
{
	if (s.help) {
		if (k == XK_question || k == XK_Escape || k == XK_q || k == XK_Q)
			s.help = false;
		return;
	}
	if (s.asking)
		return typing(s, k);
	switch (k) {
	case XK_h:
	case XK_Left:
		go(s, s.at - dayms);
		break;
	case XK_l:
	case XK_Right:
		go(s, s.at + dayms);
		break;
	case XK_k:
	case XK_Up:
		go(s, s.at - hourms);
		break;
	case XK_j:
	case XK_Down:
		go(s, s.at + hourms);
		break;
	case XK_H:
		go(s, s.at - monthms);
		break;
	case XK_L:
		go(s, s.at + monthms);
		break;
	case XK_bracketleft:
		go(s, prevquarter(s.at));
		break;
	case XK_bracketright:
		go(s, nextquarter(s.at));
		break;
	case XK_e:
		if (auto e = nexteclipse(s.at))
			go(s, e->at);
		break;
	case XK_E:
		if (auto e = preveclipse(s.at))
			go(s, e->at);
		break;
	case XK_space:
		s.playing = !s.playing;
		if (s.playing)
			s.live = false;
		break;
	case XK_plus:
	case XK_equal:
	case XK_KP_Add:
		s.speed = std::min(s.speed + 1, nspeeds - 1);
		break;
	case XK_minus:
	case XK_underscore:
	case XK_KP_Subtract:
		s.speed = std::max(s.speed - 1, 0);
		break;
	case XK_t:
	case XK_T:
	case XK_0:
	case XK_Home:
		s.at = now;
		s.live = true;
		s.playing = false;
		break;
	case XK_g:
	case XK_G:
		s.asking = true;
		s.typed.clear();
		break;
	case XK_1:
	case XK_2:
	case XK_3:
		s.view = static_cast<View>(k - XK_1);
		break;
	case XK_Tab:
		s.view = static_cast<View>((static_cast<int>(s.view) + 1) % nviews);
		break;
	case XK_ISO_Left_Tab:
		s.view = static_cast<View>((static_cast<int>(s.view) + nviews - 1) % nviews);
		break;
	case XK_question:
		s.help = true;
		break;
	case XK_q:
	case XK_Q:
	case XK_Escape:
		s.quit = true;
		break;
	}
}

// ------------------------------------------------------------- pointer

// The time at which the Moon is where the pointer is round its orbit: the
// nearest to the time shown, so a drag goes on past a new moon.
void
orbitdrag(State &s, const Orbit &o, double x, double y)
{
	double phase = std::atan2(y - o.cy, -(x - o.cx)) / (2 * M_PI);
	go(s, whenphase(s.at, phase - std::floor(phase)));
}

void
timelinedrag(State &s, const Layout &l, double x)
{
	go(s, std::min(timelineat(l.timeline, s.dragfrom, s.dragto, x), s.dragto - minutems));
}

bool
onorbit(const Layout &l, double x, double y)
{
	Orbit o = orbitgeo(l.view);
	double d = std::hypot(x - o.cx, y - o.cy);
	return dv_in(l.view, x, y) && d > o.r * 0.45 && d < o.r * 1.3;
}

void
pointerpress(State &s, const XButtonEvent &e, double w, double h)
{
	Layout l = layout(w, h);
	double x = e.x, y = e.y;

	if (s.help) {
		s.help = false;
		return;
	}
	if (e.button == Button4 || e.button == Button5) {
		Ms by = e.state & ShiftMask ? dayms : hourms;
		go(s, s.at + (e.button == Button5 ? by : -by));
		return;
	}
	if (e.button == 6 || e.button == 7) {
		go(s, s.at + (e.button == 7 ? dayms : -dayms));
		return;
	}
	if (e.button != Button1)
		return;
	for (int i = 0; i < nviews; i++)
		if (dv_in(l.tabs[i], x, y)) {
			s.view = static_cast<View>(i);
			return;
		}
	if (dv_in(l.timeline, x, y)) {
		// the month stays put while it's dragged
		Lunation lun = lunation(s.at);
		s.drag = Drag::Timeline;
		s.dragfrom = lun.start, s.dragto = lun.end;
		s.playing = false;
		timelinedrag(s, l, x);
	} else if (s.view == View::Orbit && onorbit(l, x, y)) {
		s.drag = Drag::Orbit;
		s.playing = false;
		orbitdrag(s, orbitgeo(l.view), x, y);
	}
}

// Moves the pointer; returns whether what's under it can be clicked.
bool
pointermove(State &s, double x, double y, double w, double h)
{
	Layout l = layout(w, h);

	s.px = x, s.py = y;
	if (s.drag == Drag::Timeline)
		timelinedrag(s, l, x);
	else if (s.drag == Drag::Orbit)
		orbitdrag(s, orbitgeo(l.view), x, y);
	if (s.help || s.drag != Drag::Still)
		return s.drag != Drag::Still;
	for (const auto &tab : l.tabs)
		if (dv_in(tab, x, y))
			return true;
	return dv_in(l.timeline, x, y) || (s.view == View::Orbit && onorbit(l, x, y));
}

// --------------------------------------------------------------- frames

void
render(cairo_t *cr, const DvTheme &t, const State &s, const Place &p, Ms now, double w, double h)
{
	Sky sky = skyat(s.at, p);
	std::optional<Jove> jove;

	if (s.view == View::Jupiter)
		jove = joveat(s.at, p);
	draw(cr, t, s, sky, jove ? &*jove : nullptr, p, now, w, h);
}

// The maps are read while the window and the sky are made, and waited for
// before the first picture.
std::thread reading;

void
mapsread()
{
	if (reading.joinable())
		reading.join();
}

int
frame(const char *out, const State &s, const Place &p, double w, double h, double k)
{
	mapsread();
	DvTheme t;
	dv_themedefaults(&t);
	dv_themeload(&t);
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dv_pixels(w, k), dv_pixels(h, k));
	cairo_surface_set_device_scale(surface, k, k);
	cairo_t *cr = cairo_create(surface);
	render(cr, t, s, p, clockms(), w, h);
	cairo_destroy(cr);
	bool bad = cairo_surface_write_to_png(surface, out) != CAIRO_STATUS_SUCCESS;
	cairo_surface_destroy(surface);
	if (bad)
		std::fprintf(stderr, "sxn-moon: can't write %s\n", out);
	return bad;
}

// ------------------------------------------------------------------- X

void
sizehints(Display *dpy, Window win, double k)
{
	if (XSizeHints *hints = XAllocSizeHints()) {
		hints->flags = PMinSize;
		hints->min_width = dv_pixels(minw, k);
		hints->min_height = dv_pixels(minh, k);
		XSetWMNormalHints(dpy, win, hints);
		XFree(hints);
	}
}

int
run(State &s, const Place &p)
{
	Display *dpy = XOpenDisplay(nullptr);
	if (!dpy) {
		std::fprintf(stderr, "sxn-moon: can't open the display\n");
		return 1;
	}
	int screen = DefaultScreen(dpy);
	Window root = RootWindow(dpy, screen);
	Atom wmdelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	Atom themeatom = XInternAtom(dpy, "_SXN_THEME", False), scaleatom = XInternAtom(dpy, "_SXN_SCALE", False);
	double k = dv_xscale(dpy), w = winw, h = winh;
	DvVisual vis;
	XSetWindowAttributes wa{};

	dv_xvisual(dpy, screen, &vis);
	wa.colormap = vis.cmap;
	wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
	                LeaveWindowMask | StructureNotifyMask;
	Window win = XCreateWindow(dpy, root, 0, 0, dv_pixels(w, k), dv_pixels(h, k), 0, vis.depth, InputOutput,
	                           vis.visual, CWColormap | CWBorderPixel | CWBackPixel | CWEventMask, &wa);
	char name[] = "sxn-moon";
	XClassHint ch{name, name}; // the dock knows it by this
	XSetClassHint(dpy, win, &ch);
	XStoreName(dpy, win, "Moon");
	XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False), 8,
	                PropModeReplace, reinterpret_cast<const unsigned char *>("Moon"), 4);
	XSetWMProtocols(dpy, win, &wmdelete, 1);
	sizehints(dpy, win, k);
	XSelectInput(dpy, root, PropertyChangeMask);

	DvTheme t;
	dv_themedefaults(&t);
	dv_themeload(&t);
	cairo_surface_t *surface = dv_xsurface(dpy, win, vis.visual, winw, winh, k);
	Cursor hand = XCreateFontCursor(dpy, XC_hand2);
	bool handed = false, dirty = true;
	XMapWindow(dpy, win);
	mapsread();

	// last: when time last moved while playing; drawn: when the last frame
	// began. Playing draws a frame each framems and no more often: X answers
	// each picture cairo sends through shared memory with an event, and a
	// loop that drew whenever it woke drew 80 frames a second
	for (Ms last = steadyms(), drawn = 0; !s.quit;) {
		if (dirty) {
			drawn = steadyms();
			cairo_t *cr = cairo_create(surface);
			cairo_push_group(cr);
			render(cr, t, s, p, clockms(), w, h);
			cairo_pop_group_to_source(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
			cairo_paint(cr);
			cairo_destroy(cr);
			cairo_surface_flush(surface);
			XFlush(dpy);
			dirty = false;
		}
		int timeout = -1;
		if (s.playing)
			timeout = static_cast<int>(std::clamp<Ms>(drawn + framems - steadyms(), 0, framems));
		else if (s.live)
			timeout = static_cast<int>(minutems - clockms() % minutems) + 20;
		if (!XPending(dpy)) {
			struct pollfd pfd{ConnectionNumber(dpy), POLLIN, 0};
			poll(&pfd, 1, timeout);
		}
		while (XPending(dpy)) {
			XEvent ev;
			XNextEvent(dpy, &ev);
			dv_xunits(&ev, k);
			switch (ev.type) {
			case Expose:
				dirty = true;
				break;
			case ConfigureNotify:
				if (ev.xconfigure.window != win)
					break;
				cairo_xlib_surface_set_size(surface, ev.xconfigure.width, ev.xconfigure.height);
				w = ev.xconfigure.width / k, h = ev.xconfigure.height / k;
				dirty = true;
				break;
			case KeyPress: {
				char buf[8];
				KeySym sym;
				XLookupString(&ev.xkey, buf, sizeof buf, &sym, nullptr);
				press(s, sym, clockms());
				dirty = true;
				break;
			}
			case ButtonPress:
				pointerpress(s, ev.xbutton, w, h);
				dirty = true;
				break;
			case ButtonRelease:
				if (ev.xbutton.button == Button1 && s.drag != Drag::Still)
					s.drag = Drag::Still, dirty = true;
				break;
			case MotionNotify: {
				bool over = pointermove(s, ev.xmotion.x, ev.xmotion.y, w, h);
				if (over != handed) {
					handed = over;
					XDefineCursor(dpy, win, over ? hand : None);
				}
				dirty = true;
				break;
			}
			case LeaveNotify:
				if (s.drag == Drag::Still)
					s.px = s.py = -1, dirty = true;
				break;
			case PropertyNotify:
				if (ev.xproperty.atom == themeatom) {
					dv_themeload(&t);
					dirty = true;
				} else if (ev.xproperty.atom == scaleatom) {
					double was = k;
					if ((k = dv_xscale(dpy)) != was) {
						// the same size in units, in the new pixels
						cairo_surface_set_device_scale(surface, k, k);
						sizehints(dpy, win, k);
						XResizeWindow(dpy, win, dv_pixels(w, k), dv_pixels(h, k));
						dirty = true;
					}
				}
				break;
			case ClientMessage:
				if (static_cast<Atom>(ev.xclient.data.l[0]) == wmdelete)
					s.quit = true;
				break;
			}
		}
		Ms tick = steadyms();
		if (!s.playing) {
			last = tick;
		} else if (tick - drawn >= framems) {
			go(s, s.at + static_cast<Ms>((tick - last) * speeds[s.speed].secs));
			if (s.at <= earliest || s.at >= latest - 1)
				s.playing = false;
			dirty = true;
			last = tick;
		}
		if (s.live) {
			Ms now = clockms();
			dirty |= now / minutems != s.at / minutems;
			s.at = now;
		}
	}
	cairo_surface_destroy(surface);
	XFreeCursor(dpy, hand);
	XDestroyWindow(dpy, win);
	XCloseDisplay(dpy);
	return 0;
}

// ---------------------------------------------------------------- check

Ms
utc(int y, int mo, int d, int h = 0, int mi = 0)
{
	struct tm tm{};
	tm.tm_year = y - 1900, tm.tm_mon = mo - 1, tm.tm_mday = d, tm.tm_hour = h, tm.tm_min = mi;
	return static_cast<Ms>(timegm(&tm)) * 1000;
}

int
check()
{
	int bad = 0;
	auto expect = [&](const std::string &what, bool ok) {
		bad += !ok;
		std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
	};
	auto near = [&](const std::string &what, double got, double want, double tol) {
		expect(std::format("{}: {:.6f}, Meeus {:.6f}", what, got, want), std::fabs(got - want) <= tol);
	};
	DvBody b;
	DvMoonLook l;
	DvSatellite sat[4];
	double dpsi;

	// Meeus' worked examples
	dv_moonpos(2448724.5, &b);
	dv_nutation(2448724.5, &dpsi, nullptr);
	near("47.a the Moon's longitude", b.lon - dpsi, 133.162655, 1e-5);
	near("47.a its latitude", b.lat, -3.229126, 2e-6);
	near("47.a its distance", b.dist, 368409.7, 0.1);
	near("47.a its right ascension", b.ra, 134.688470, 5e-4);
	near("47.a its declination", b.dec, 13.768368, 5e-4);
	dv_sunpos(2448908.5, &b);
	near("25.a the Sun's right ascension", b.ra, 198.38083, 1e-3);
	near("25.a its declination", b.dec, -7.78507, 1e-3);
	near("25.a its distance in au", b.dist / 149597870.7, 0.99766, 1e-5);
	dv_moonlook(2448724.5, &l);
	near("48.a the lit fraction", l.lit, 0.6786, 3e-4);
	near("48.a the bright limb", l.limb, 285.0, 0.1);
	near("53.a libration in longitude", l.libl, -1.206, 3e-3);
	near("53.a libration in latitude", l.libb, 4.194, 3e-3);
	near("53.a the axis", l.axis, 15.08, 0.05);
	near("12.a sidereal time", dv_sidereal(2446895.5), 197.693195, 1e-6);
	dv_galilean(2448972.50068, sat, nullptr);
	const double want[4][2] = {{-3.44, 0.21}, {7.44, 0.25}, {1.24, 0.65}, {7.08, 1.10}};
	for (int i = 0; i < 4; i++) {
		near(std::format("44.a {} x", moonnames[i]), sat[i].x, want[i][0], 0.02);
		near(std::format("44.a {} y", moonnames[i]), sat[i].y, want[i][1], 0.02);
	}

	// eclipses as they came, and three ordinary months
	const struct {
		int y, m, d, kind;
	} eclipses[] = {
		{2024, 4, 8, DV_TOTALSOLAR},     {2026, 2, 17, DV_ANNULAR},       {2026, 8, 12, DV_TOTALSOLAR},
		{2025, 3, 29, DV_PARTIALSOLAR},  {2025, 9, 21, DV_PARTIALSOLAR},  {2023, 10, 14, DV_ANNULAR},
		{2027, 8, 2, DV_TOTALSOLAR},     {2025, 3, 14, DV_TOTALLUNAR},    {2025, 9, 7, DV_TOTALLUNAR},
		{2026, 3, 3, DV_TOTALLUNAR},     {2026, 8, 28, DV_PARTIALLUNAR},  {2024, 9, 18, DV_PARTIALLUNAR},
		{2024, 3, 25, DV_PENUMBRAL},     {2023, 5, 5, DV_PENUMBRAL},      {2023, 10, 28, DV_PARTIALLUNAR},
		{2026, 12, 24, DV_NOECLIPSE},    {2026, 12, 9, DV_NOECLIPSE},     {2026, 6, 29, DV_NOECLIPSE},
	};
	for (const auto &e : eclipses) {
		Ms at = dv_moonquarter(utc(e.y, e.m, e.d) - dayms, nullptr);
		int kind = dv_eclipse(at, nullptr);
		expect(std::format("{:04}-{:02}-{:02}: {}", e.y, e.m, e.d, eclipsename(kind)), kind == e.kind);
	}

	// Jupiter opposite the Sun at its oppositions, to a degree
	for (Ms at : {utc(2023, 11, 3, 5), utc(2024, 12, 7, 21), utc(2026, 1, 10, 8)}) {
		DvBody j, s;
		dv_jupiter(dv_jde(at), &j);
		dv_sunpos(dv_jde(at), &s);
		double e = std::fmod(j.lon - s.lon + 720, 360);
		expect(std::format("Jupiter at opposition {}: {:.2f} from the Sun", fmttime(at, "%Y-%m-%d"), e),
		       std::fabs(e - 180) < 1);
	}

	// the names
	expect("0 is a new moon", std::string(phasename(0)) == "New moon");
	expect("0.99 is a new moon too", std::string(phasename(0.99)) == "New moon");
	expect("0.1 is a waxing crescent", std::string(phasename(0.1)) == "Waxing crescent");
	expect("0.5 is full", std::string(phasename(0.5)) == "Full moon");
	expect("0.6 is waning gibbous", std::string(phasename(0.6)) == "Waning gibbous");

	// the keys
	Ms now = utc(2026, 12, 21, 12);
	State s;
	s.at = now;
	press(s, XK_l, now);
	expect("l goes a day on, and the clock is left", s.at == now + dayms && !s.live);
	press(s, XK_k, now);
	expect("k goes an hour back", s.at == now + dayms - hourms);
	press(s, XK_t, now);
	expect("t comes back to now", s.at == now && s.live);
	press(s, XK_bracketright, now);
	dv_moonlook(dv_jde(s.at), &l);
	expect(std::format("] goes to the next phase, {}", fmttime(s.at, "%Y-%m-%d %H:%M")),
	       s.at > now && std::fabs(l.phase * 4 - std::round(l.phase * 4)) < 0.0005);
	Ms quarter = s.at;
	press(s, XK_bracketleft, now);
	expect("[ goes back to the one before it", s.at < now && nextquarter(s.at) == quarter);
	s.at = now;
	press(s, XK_e, now);
	auto e = nexteclipse(now);
	expect(std::format("e goes to the next eclipse: {}, {}", e ? eclipsename(e->eclipse) : "none",
	                   e ? fmttime(e->at, "%Y-%m-%d") : ""),
	       e && s.at == e->at && e->eclipse == DV_ANNULAR && fmttime(e->at, "%Y-%m") == "2027-02");
	press(s, XK_E, now);
	expect(std::format("E goes back from it to {}", fmttime(s.at, "%Y-%m-%d")),
	       fmttime(s.at, "%Y-%m-%d") == "2026-08-28" && dv_eclipse(s.at, nullptr) == DV_PARTIALLUNAR);
	s.at = quarter;
	Ms t = whenphase(s.at, 0.5);
	dv_moonlook(dv_jde(t), &l);
	expect("whenphase finds the full moon", std::fabs(l.phase - 0.5) < 1e-4);
	press(s, XK_g, now);
	for (char c : std::string("2027-08-02 10:07"))
		press(s, c == ' ' ? XK_space : c == '-' ? XK_minus : c == ':' ? XK_colon : XK_0 + (c - '0'), now);
	press(s, XK_Return, now);
	expect("g goes to a date and time", !s.asking && s.at == *parsewhen("2027-08-02 10:07"));
	press(s, XK_g, now);
	for (char c : std::string("2027-13"))
		press(s, c == '-' ? XK_minus : XK_0 + (c - '0'), now);
	press(s, XK_Return, now);
	expect("a date it can't read keeps the field open", s.asking);
	press(s, XK_Escape, now);
	expect("Escape closes the field, not the app", !s.asking && !s.quit);
	press(s, XK_Tab, now);
	press(s, XK_Tab, now);
	expect("Tab walks the views", s.view == View::Jupiter);
	press(s, XK_Tab, now);
	expect("and round", s.view == View::Orbit);
	press(s, XK_ISO_Left_Tab, now);
	expect("Shift + Tab goes back", s.view == View::Jupiter);
	press(s, XK_question, now);
	Ms before = s.at;
	press(s, XK_l, now);
	expect("the keys' overlay takes the keys", s.help && s.at == before);
	press(s, XK_Escape, now);
	expect("Escape closes it, not the app", !s.help && !s.quit);
	press(s, XK_space, now);
	expect("Space plays", s.playing);
	press(s, XK_t, now);
	expect("t stops playing", !s.playing && s.live);
	press(s, XK_Q, now);
	expect("Q quits", s.quit);
	return bad != 0;
}

[[noreturn]] void
usage()
{
	std::fprintf(stderr,
	             "usage: sxn-moon [--at YYYY-MM-DD[ HH:MM]] [--view orbit|tonight|jupiter] [--place lat,lon[,name]]\n"
	             "       sxn-moon ... --frame out.png [--size WxH] [--scale k] [--keys 'l ] e'] [--point x,y]\n"
	             "       sxn-moon --check\n");
	std::exit(2);
}

} // namespace

int
main(int argc, char *argv[])
{
	const char *at = nullptr, *view = nullptr, *place = nullptr, *out = nullptr, *size = nullptr;
	const char *keys = nullptr, *point = nullptr;
	double scale = 1;

	for (int i = 1; i < argc; i++) {
		std::string a = argv[i];
		auto value = [&] {
			if (i + 1 >= argc)
				usage();
			return argv[++i];
		};
		if (a == "--check")
			return check();
		else if (a == "--at")
			at = value();
		else if (a == "--view")
			view = value();
		else if (a == "--place")
			place = value();
		else if (a == "--frame")
			out = value();
		else if (a == "--size")
			size = value();
		else if (a == "--scale")
			scale = std::atof(value());
		else if (a == "--keys")
			keys = value();
		else if (a == "--point")
			point = value();
		else
			usage();
	}
	// sxn-agent look's way in
	if (const char *shot = std::getenv("SXN_LOOK_SCREENSHOT"); shot && *shot) {
		out = shot;
		size = std::getenv("SXN_LOOK_SIZE");
		keys = std::getenv("SXN_LOOK_KEYS");
	}

	Place p = findplace(place);
	if (place && !p.known) {
		std::fprintf(stderr, "sxn-moon: %s isn't a place (lat,lon[,name], east positive)\n", place);
		return 2;
	}
	State s;
	Ms now = clockms();
	s.speed = firstspeed;
	s.at = now;
	if (at) {
		auto t = parsewhen(at);
		if (!t) {
			std::fprintf(stderr, "sxn-moon: %s isn't a date: YYYY-MM-DD, or YYYY-MM-DD HH:MM\n", at);
			return 2;
		}
		s.at = *t, s.live = false;
	}
	if (view) {
		std::string v = view;
		if (v == "orbit")
			s.view = View::Orbit;
		else if (v == "tonight")
			s.view = View::Tonight;
		else if (v == "jupiter")
			s.view = View::Jupiter;
		else
			usage();
	}
	// the maps beside the binary; without them the face is drawn
	char exe[4096];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n > 0)
		reading = std::thread([dir = std::string(exe, n)] {
			std::string data = dir.substr(0, dir.rfind('/')) + "/data";
			if (!face::load(data))
				std::fprintf(stderr, "sxn-moon: no maps in %s; drawing the face instead\n", data.c_str());
		});

	if (!out) {
		int done = run(s, p);
		mapsread();
		return done;
	}

	// one picture: the keys pressed first, the pointer where it's put
	std::string list = keys ? keys : "";
	for (size_t from = 0, to; from < list.size(); from = to + 1) {
		to = list.find(' ', from);
		if (to == std::string::npos)
			to = list.size();
		std::string key = list.substr(from, to - from);
		if (key.empty())
			continue;
		KeySym k = key.size() == 1 ? static_cast<KeySym>(static_cast<unsigned char>(key[0])) : XStringToKeysym(key.c_str());
		if (k == NoSymbol)
			std::fprintf(stderr, "sxn-moon: no key called %s\n", key.c_str());
		else
			press(s, k, now);
	}
	double w = winw, h = winh;
	if (size && std::sscanf(size, "%lfx%lf", &w, &h) != 2)
		w = winw, h = winh;
	if (point)
		std::sscanf(point, "%lf,%lf", &s.px, &s.py);
	return frame(out, s, p, w, h, scale > 0 ? scale : 1);
}
