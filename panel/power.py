"""The power panel, Omarchy's battery panel: the charge and how long it will
last or take to fill, the battery's health and how fast it is being used,
the power profile when power-profiles-daemon is there, and the session's
buttons (lock, suspend, log out, restart, shut down). UPower says when the
battery changes."""

import shutil
import warnings

import gi

gi.require_version("UPowerGlib", "1.0")
from gi.repository import GLib, Gtk  # noqa: E402
from gi.repository import UPowerGlib as UP  # noqa: E402

from common import Hero, button, label, run, section, spawn  # noqa: E402

DRAINING = ["\U000f007a", "\U000f007b", "\U000f007c", "\U000f007d", "\U000f007e",
            "\U000f007f", "\U000f0080", "\U000f0081", "\U000f0082", "\U000f0079"]
CHARGING = ["\U000f089c", "\U000f0086", "\U000f0087", "\U000f0088", "\U000f089d",
            "\U000f0089", "\U000f089e", "\U000f008a", "\U000f008b", "\U000f0085"]
FULL = "\U000f0085"
PLUG = "\U000f06a5"
PROFILES = [("power-saver", "\U000f032a", "Saver"), ("balanced", "\U000f029a", "Balanced"),
            ("performance", "\U000f04c5", "Performance")]
SESSION = [
    ("\U000f033e", "Lock", ["loginctl", "lock-session"]),
    ("\U000f04b2", "Suspend", ["systemctl", "suspend"]),
    ("\U000f0343", "Log out", ["pkill", "-TERM", "-u", GLib.get_user_name(), "-x", "dwm"]),
    ("\U000f0709", "Restart", ["systemctl", "reboot"]),
    ("\U000f0425", "Shut down", ["systemctl", "poweroff"]),
]


def duration(seconds):
    hours, minutes = divmod(round(seconds / 60), 60)
    if hours and minutes:
        return f"{hours}h {minutes}m"
    return f"{hours}h" if hours else f"{minutes}m"


def fact(name, value):
    box = Gtk.Box(spacing=8)
    box.pack_start(label(name, "meta"), True, True, 0)
    box.pack_start(label(value, xalign=1.0), False, False, 0)
    return box


class Panel(Gtk.Box):
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=14)
        self.client = UP.Client.new()
        self.display = self.client.get_display_device()
        with warnings.catch_warnings():
            # get_devices2(), its replacement, crashes PyGObject.
            warnings.simplefilter("ignore", DeprecationWarning)
            devices = self.client.get_devices()
        self.battery = next((d for d in devices
                             if d.props.kind == UP.DeviceKind.BATTERY and d.props.power_supply), None)
        self.hero = Hero()
        self.facts = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.profiles = Gtk.Box(spacing=6)
        self.pack_start(self.hero, False, False, 0)
        self.pack_start(self.facts, False, False, 0)

        if shutil.which("powerprofilesctl"):
            box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
            box.pack_start(section("Power profile"), False, False, 0)
            box.pack_start(self.profiles, False, False, 0)
            self.pack_start(box, False, False, 0)
            self.loadprofile()

        session = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        session.pack_start(section("Session"), False, False, 0)
        buttons = Gtk.Box(spacing=6, homogeneous=True)
        for glyph, name, argv in SESSION:
            b = button(glyph, lambda argv=argv: self.leave(argv), "glyph")
            b.set_tooltip_text(name)
            buttons.pack_start(b, True, True, 0)
        session.pack_start(buttons, False, False, 0)
        self.pack_start(session, False, False, 0)

        self.display.connect("notify", lambda *_: self.refresh())
        self.refresh()

    def leave(self, argv):
        self.get_toplevel().close()
        spawn(*argv)

    def refresh(self):
        d = self.display
        for child in self.facts.get_children():
            child.destroy()
        if not d.props.is_present:
            self.hero.set(PLUG, "On power", "No battery")
            return
        pct = round(d.props.percentage)
        i = min(9, max(0, (pct - 1) // 10))
        state = d.props.state
        if state == UP.DeviceState.FULLY_CHARGED:
            self.hero.set(FULL, f"Battery {pct}%", "Fully charged")
        elif state == UP.DeviceState.CHARGING:
            left = f" · {duration(d.props.time_to_full)} to full" if d.props.time_to_full else ""
            self.hero.set(CHARGING[i], f"Battery {pct}%", "Charging" + left)
        elif state == UP.DeviceState.PENDING_CHARGE:
            self.hero.set(CHARGING[i], f"Battery {pct}%", "Plugged in, holding")
        else:
            left = f" · {duration(d.props.time_to_empty)} left" if d.props.time_to_empty else ""
            self.hero.set(DRAINING[i], f"Battery {pct}%", "Discharging" + left)

        if d.props.energy_rate:
            self.facts.pack_start(fact("Power draw", f"{d.props.energy_rate:.1f} W"), False, False, 0)
        b = self.battery
        if b:
            if b.props.energy_full and b.props.energy_full_design:
                health = min(100, round(100 * b.props.energy_full / b.props.energy_full_design))
                self.facts.pack_start(fact("Health", f"{health}%"), False, False, 0)
                self.facts.pack_start(fact("Capacity", f"{b.props.energy_full:.1f} of "
                                           f"{b.props.energy_full_design:.1f} Wh"), False, False, 0)
            if b.props.charge_cycles and b.props.charge_cycles > 0:
                self.facts.pack_start(fact("Cycles", str(b.props.charge_cycles)), False, False, 0)
        self.facts.show_all()

    def loadprofile(self):
        run("powerprofilesctl", "get", done=lambda ok, out: self.fillprofiles(out if ok else ""))

    def fillprofiles(self, current):
        for child in self.profiles.get_children():
            child.destroy()
        for name, glyph, title in PROFILES:
            b = button(f"{glyph}  {title}", lambda n=name: run("powerprofilesctl", "set", n,
                                                                done=lambda *_: self.loadprofile()),
                       "accent" if name == current else None)
            self.profiles.pack_start(b, True, True, 0)
        self.profiles.show_all()
