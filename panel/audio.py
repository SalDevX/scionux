"""The audio panel, Omarchy's: the output's level, the devices to play
through, the microphone's level and devices, and a level for each app
playing. It reads PipeWire through pactl and follows `pactl subscribe`, so
it changes as the volume keys or another app change things."""

import json
import subprocess

from gi.repository import GLib, Gtk

from common import Debounce, Hero, Slider, button, label, row, run, section, spawn

MUTED = ""
MIC, MICMUTED = "\U000f036c", "\U000f036d"
HEADPHONES = "\U000f02cb"
SPEAKER = "\U000f04c3"
HDMI = "\U000f0379"
BLUETOOTH = "\U000f00af"


def pactl(*args):
    try:
        out = subprocess.run(["pactl", "-f", "json", *args], capture_output=True, text=True, timeout=3).stdout
        return json.loads(out or "[]")
    except (OSError, subprocess.TimeoutExpired, json.JSONDecodeError):
        return []


def default(kind):
    try:
        return subprocess.run(["pactl", f"get-default-{kind}"], capture_output=True, text=True,
                              timeout=3).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return ""


def level(node):
    vols = [int(c["value_percent"].rstrip("%")) for c in node.get("volume", {}).values()]
    return max(vols) if vols else 0


def outputglyph(level, muted):
    if muted or level == 0:
        return MUTED
    return "" if level >= 67 else "" if level >= 34 else ""


def deviceglyph(node):
    blob = " ".join(str(node.get(k, "")) for k in ("name", "active_port", "description")).lower()
    if "headphone" in blob or "headset" in blob:
        return HEADPHONES
    if "bluez" in blob or "bluetooth" in blob:
        return BLUETOOTH
    if "hdmi" in blob or "displayport" in blob:
        return HDMI
    return SPEAKER


class Panel(Gtk.Box):
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=14)
        self.hero = Hero()
        self.output = Slider(lambda v: self.setlevel("sink", v), lambda: self.togglemute("sink"))
        self.outputs = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.input = Slider(lambda v: self.setlevel("source", v), lambda: self.togglemute("source"))
        self.inputs = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.apps = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        self.shape = None
        self.appsliders = {}

        self.pack_start(self.hero, False, False, 0)
        out = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        out.pack_start(section("Output"), False, False, 0)
        out.pack_start(self.output, False, False, 0)
        out.pack_start(self.outputs, False, False, 0)
        self.pack_start(out, False, False, 0)
        inp = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        inp.pack_start(section("Input"), False, False, 0)
        inp.pack_start(self.input, False, False, 0)
        inp.pack_start(self.inputs, False, False, 0)
        self.pack_start(inp, False, False, 0)
        self.pack_start(self.apps, False, False, 0)
        self.pack_start(button("Sound settings", self.settings), False, False, 0)

        self.refresh()
        self.follow()

    def settings(self):
        spawn("pavucontrol")
        self.get_toplevel().close()

    def follow(self):
        """Looks again whenever PipeWire says something changed."""
        later = Debounce(self.refresh, 60)
        try:
            self.watch = subprocess.Popen(["pactl", "subscribe"], stdout=subprocess.PIPE,
                                          stderr=subprocess.DEVNULL, text=True)
        except OSError:
            return

        def news(source, cond):
            line = self.watch.stdout.readline()
            if not line:
                return False
            if any(f"on {k} " in line for k in ("sink", "source", "sink-input", "server")):
                later()
            return True

        GLib.io_add_watch(self.watch.stdout, GLib.PRIORITY_DEFAULT, GLib.IO_IN | GLib.IO_HUP, news)
        self.connect("destroy", lambda *_: self.watch.terminate())

    def refresh(self):
        sinks = pactl("list", "sinks")
        sources = [s for s in pactl("list", "sources") if not s["name"].endswith(".monitor")]
        streams = pactl("list", "sink-inputs")
        cursink, cursource = default("sink"), default("source")
        sink = next((s for s in sinks if s["name"] == cursink), sinks[0] if sinks else None)
        source = next((s for s in sources if s["name"] == cursource), sources[0] if sources else None)

        if sink:
            v = level(sink)
            self.hero.set(outputglyph(v, sink["mute"]), "Audio", sink["description"])
            self.output.set(v, outputglyph(v, sink["mute"]))
        else:
            self.hero.set(MUTED, "Audio", "No output")
        self.output.set_sensitive(sink is not None)
        if source:
            self.input.set(level(source), MICMUTED if source["mute"] else MIC)
        self.input.set_sensitive(source is not None)

        # The lists are built again only when what is in them changes, so a
        # level being dragged keeps its knob.
        shape = ([(s["name"], s["description"]) for s in sinks], cursink,
                 [(s["name"], s["description"]) for s in sources], cursource,
                 [s["index"] for s in streams])
        if shape != self.shape:
            self.shape = shape
            self.fill(self.outputs, sinks, cursink, "sink")
            self.fill(self.inputs, sources, cursource, "source")
            self.fillapps(streams)
        for s in streams:
            if s["index"] in self.appsliders:
                self.appsliders[s["index"]].set(level(s), outputglyph(level(s), s["mute"]))

    def fill(self, box, nodes, current, kind):
        for child in box.get_children():
            child.destroy()
        if len(nodes) > 1:
            for n in nodes:
                box.pack_start(row(deviceglyph(n), n["description"], selected=n["name"] == current,
                                   onclick=lambda n=n: run("pactl", f"set-default-{kind}", n["name"])),
                               False, False, 0)
        elif nodes:
            box.pack_start(label(nodes[0]["description"], "meta", ellipsize=True), False, False, 0)
        box.show_all()

    def fillapps(self, streams):
        for child in self.apps.get_children():
            child.destroy()
        self.appsliders = {}
        if streams:
            self.apps.pack_start(section("Apps"), False, False, 0)
        for s in streams:
            props = s.get("properties", {})
            name = props.get("application.name") or props.get("media.name") or "App"
            i = str(s["index"])
            slider = Slider(lambda v, i=i: run("pactl", "set-sink-input-volume", i, f"{v}%"),
                            lambda i=i: run("pactl", "set-sink-input-mute", i, "toggle"))
            self.appsliders[s["index"]] = slider
            self.apps.pack_start(label(name, "meta", ellipsize=True), False, False, 0)
            self.apps.pack_start(slider, False, False, 0)
        self.apps.show_all()

    def setlevel(self, kind, value):
        run("pactl", f"set-{kind}-volume", f"@DEFAULT_{kind.upper()}@", f"{value}%")

    def togglemute(self, kind):
        run("pactl", f"set-{kind}-mute", f"@DEFAULT_{kind.upper()}@", "toggle")
