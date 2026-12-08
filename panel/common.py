"""What every panel shares: the popup window, the theme, and the pieces
Omarchy's panels are built from (a hero header, section headers, rows,
sliders, switches and buttons)."""

import os
import signal
import subprocess
import tomllib

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, GLib, Gtk  # noqa: E402

FONT = "JetBrainsMono Nerd Font"
BARHEIGHT = 26  # bar/config.h's barheight: panels open just below it
EDGE = 8        # how close a panel comes to the screen's sides
WIDTH = 360

THEMEFILE = os.path.expanduser("~/.local/state/omarchy/current/theme/colors.toml")


def theme():
    """The theme's colours, from the colors.toml devos-theme links in."""
    colors = {"background": "#1a1b26", "foreground": "#e0e0e0", "accent": "#33ccff", "red": "#f7768e"}
    try:
        with open(THEMEFILE, "rb") as f:
            data = tomllib.load(f)
        for key in colors:
            if isinstance(data.get(key), str) and data[key].startswith("#"):
                colors[key] = data[key]
    except (OSError, tomllib.TOMLDecodeError):
        pass
    return colors


# Omarchy's style tokens (shell/Commons/Style.qml): fills of 0.04, 0.08 and
# 0.18, borders of 0.4, an 18px panel padding, 14px between sections.
CSS = """
@define-color bg %(background)s;
@define-color fg %(foreground)s;
@define-color accent %(accent)s;
@define-color urgent %(red)s;

* { font-family: "%(font)s"; font-size: 12px; color: @fg; text-shadow: none; -gtk-icon-shadow: none; }
window { background: transparent; }

.panel { background: @bg; border: 1px solid alpha(@fg, 0.4); border-radius: 10px; padding: 18px; }

.hero-icon { font-size: 30px; min-width: 42px; }
.hero-title { font-size: 15px; font-weight: bold; }
.meta { color: alpha(@fg, 0.6); font-size: 11px; }
.error { color: @urgent; font-size: 11px; }
.section { color: alpha(@fg, 0.6); font-size: 10px; font-weight: bold; margin-top: 4px; }
.glyph { font-size: 14px; min-width: 20px; }

button { background: alpha(@fg, 0.04); background-image: none; border: 1px solid alpha(@fg, 0.4);
  border-radius: 6px; padding: 5px 10px; box-shadow: none; outline: none; min-height: 0; }
button:hover { background: alpha(@fg, 0.08); }
button:active { background: alpha(@fg, 0.22); }
button.flat { border-color: transparent; background: transparent; padding: 2px 6px; }
button.flat:hover { background: alpha(@fg, 0.08); }
button.accent { background: alpha(@accent, 0.18); border-color: @accent; }

button.row { background: alpha(@fg, 0.04); border: 1px solid transparent; padding: 6px 10px; }
button.row:hover { background: alpha(@fg, 0.08); border-color: alpha(@fg, 0.25); }
button.row.selected { background: alpha(@accent, 0.18); border-color: @accent; }

scale { padding: 0; margin: 0 4px; }
scale trough { background: alpha(@fg, 0.15); border: none; border-radius: 3px; min-height: 6px; }
scale highlight { background: @accent; border: none; border-radius: 3px; }
scale slider { background: @fg; border: none; border-radius: 7px; min-width: 14px; min-height: 14px;
  margin: -4px; box-shadow: none; }
.value { min-width: 38px; font-size: 11px; }

switch { background: alpha(@fg, 0.15); border: 1px solid alpha(@fg, 0.4); border-radius: 12px;
  min-width: 40px; min-height: 20px; }
switch:checked { background: alpha(@accent, 0.6); border-color: @accent; }
switch slider { background: @fg; border: none; border-radius: 10px; min-width: 18px; min-height: 18px; margin: 0; }

entry { background: alpha(@fg, 0.04); border: 1px solid alpha(@fg, 0.4); border-radius: 6px;
  color: @fg; caret-color: @fg; padding: 5px 8px; box-shadow: none; min-height: 0; }
entry:focus { border-color: @accent; }
entry selection { background: alpha(@accent, 0.35); }

separator { background: alpha(@fg, 0.15); min-height: 1px; margin: 2px 0; }

calendar { background: transparent; border: none; padding: 4px; }
calendar.header { background: transparent; border: none; }
calendar.button { color: @fg; background: transparent; border: none; }
calendar.button:hover { background: alpha(@fg, 0.08); }
calendar:selected { background: alpha(@accent, 0.18); color: @fg; border-radius: 6px; }
calendar.highlight { color: alpha(@fg, 0.6); font-weight: bold; }
calendar:indeterminate { color: alpha(@fg, 0.3); }
"""


def label(text="", cls=None, xalign=0.0, ellipsize=False, wrap=False):
    w = Gtk.Label(label=text, xalign=xalign)
    if cls:
        for c in cls.split():
            w.get_style_context().add_class(c)
    if ellipsize:
        from gi.repository import Pango
        w.set_ellipsize(Pango.EllipsizeMode.END)
    if wrap:
        w.set_line_wrap(True)
    return w


def button(text, onclick, cls=None):
    b = Gtk.Button(label=text)
    if cls:
        for c in cls.split():
            b.get_style_context().add_class(c)
    if onclick:
        b.connect("clicked", lambda *_: onclick())
    b.set_can_focus(False)
    return b


def row(icon, title, meta=None, onclick=None, selected=False, trailing=None):
    """A list row: a glyph, a title with a line under it, and maybe a control
    at the end."""
    b = Gtk.Button()
    b.set_can_focus(False)
    b.get_style_context().add_class("row")
    if selected:
        b.get_style_context().add_class("selected")
    box = Gtk.Box(spacing=10)
    if icon is not None:
        box.pack_start(label(icon, "glyph", 0.5), False, False, 0)
    text = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
    text.pack_start(label(title, ellipsize=True), False, False, 0)
    if meta:
        text.pack_start(label(meta, "meta", ellipsize=True), False, False, 0)
    box.pack_start(text, True, True, 0)
    if trailing is not None:
        box.pack_end(trailing, False, False, 0)
    b.add(box)
    if onclick:
        b.connect("clicked", lambda *_: onclick())
    return b


def section(title):
    return label(title.upper(), "section")


class Hero(Gtk.Box):
    """A panel's header: a big glyph, a title, a line under it, and a control
    at the end (a switch, say)."""

    def __init__(self, trailing=None):
        super().__init__(spacing=12)
        self.icon = label("", "hero-icon", 0.5)
        self.title = label("", "hero-title", ellipsize=True)
        self.meta = label("", "meta", ellipsize=True)
        text = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        text.set_valign(Gtk.Align.CENTER)
        text.pack_start(self.title, False, False, 0)
        text.pack_start(self.meta, False, False, 0)
        self.pack_start(self.icon, False, False, 0)
        self.pack_start(text, True, True, 0)
        if trailing is not None:
            trailing.set_valign(Gtk.Align.CENTER)
            self.pack_end(trailing, False, False, 0)

    def set(self, icon, title, meta=""):
        self.icon.set_text(icon)
        self.title.set_text(title)
        self.meta.set_text(meta)


class Slider(Gtk.Box):
    """A level from 0 to 100 with a mute button before it and the number
    after. Changes go out as the knob moves, a few times a second at most;
    outside updates leave it alone while it is held."""

    def __init__(self, onchange, onmute=None, maximum=100):
        super().__init__(spacing=6)
        self.onchange = onchange
        self.held = False
        self.pending = None
        self.quiet = False
        self.mute = button("", onmute or (lambda: None), "flat glyph")
        self.scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, maximum, 1)
        self.scale.set_draw_value(False)
        self.scale.set_can_focus(False)
        self.scale.connect("value-changed", self.changed)
        self.scale.connect("button-press-event", lambda *_: self.hold(True))
        self.scale.connect("button-release-event", lambda *_: self.hold(False))
        self.value = label("", "value", 1.0)
        self.pack_start(self.mute, False, False, 0)
        self.pack_start(self.scale, True, True, 0)
        self.pack_start(self.value, False, False, 0)

    def hold(self, held):
        self.held = held
        return False

    def set(self, level, glyph):
        self.mute.set_label(glyph)
        self.value.set_text(f"{round(level)}%")
        if not self.held:
            self.quiet = True
            self.scale.set_value(level)
            self.quiet = False

    def changed(self, scale):
        self.value.set_text(f"{round(scale.get_value())}%")
        if self.quiet or self.pending:
            return
        self.pending = GLib.timeout_add(40, self.send)

    def send(self):
        self.pending = None
        self.onchange(round(self.scale.get_value()))
        return False


class Switch(Gtk.Switch):
    """An on/off switch; quiet() sets it from outside without calling back."""

    def __init__(self, active, ontoggle):
        super().__init__()
        self.set_active(active)
        self.set_can_focus(False)
        self.handler = self.connect("notify::active", lambda w, _: ontoggle(w.get_active()))

    def quiet(self, active):
        if self.get_active() != active:
            self.handler_block(self.handler)
            self.set_active(active)
            self.handler_unblock(self.handler)


def spawn(*argv):
    """Starts something that outlives the panel."""
    subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)


def run(*argv, done=None):
    """Runs a command without waiting; done(ok, output) gets the result."""
    from gi.repository import Gio
    try:
        proc = Gio.Subprocess.new(list(argv), Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_MERGE)
    except GLib.Error as e:
        if done:
            done(False, str(e))
        return

    def finished(p, result):
        try:
            _, out, _ = p.communicate_utf8_finish(result)
        except GLib.Error as e:
            out = str(e)
        if done:
            done(p.get_successful(), (out or "").strip())

    proc.communicate_utf8_async(None, None, finished)


class Debounce:
    """Calls fn once, a moment after the last of a burst of calls."""

    def __init__(self, fn, ms=120):
        self.fn, self.ms, self.source = fn, ms, None

    def __call__(self, *_):
        if self.source:
            GLib.source_remove(self.source)
        self.source = GLib.timeout_add(self.ms, self.fire)

    def fire(self):
        self.source = None
        self.fn()
        return False


class Popup(Gtk.Window):
    """The panel's window: it drops from the bar under the button that opened
    it, takes the pointer and keyboard while open, and goes away on Escape or
    a click anywhere else, as Omarchy's do. It is an override-redirect
    window, so dwm leaves it alone."""

    def __init__(self, x, content):
        super().__init__(type=Gtk.WindowType.POPUP)
        self.anchor = x
        self.placed = None
        self.set_title("devos-panel")
        self.set_wmclass("devos-panel", "devos-panel")
        self.set_type_hint(Gdk.WindowTypeHint.DROPDOWN_MENU)
        visual = self.get_screen().get_rgba_visual()
        if visual:
            self.set_visual(visual)
        self.set_app_paintable(True)

        provider = Gtk.CssProvider()
        provider.load_from_data((CSS % dict(theme(), font=FONT)).encode())
        Gtk.StyleContext.add_provider_for_screen(self.get_screen(), provider,
                                                 Gtk.STYLE_PROVIDER_PRIORITY_USER)

        frame = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        frame.get_style_context().add_class("panel")
        frame.set_size_request(WIDTH, -1)
        frame.pack_start(content, True, True, 0)
        self.add(frame)

        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.KEY_PRESS_MASK)
        self.connect("draw", self.clear)
        self.connect("size-allocate", self.place)
        self.connect("map-event", lambda *_: self.grab(0))
        self.connect("button-press-event", self.pressed)
        self.connect("key-press-event", self.key)
        self.connect("destroy", lambda *_: Gtk.main_quit())
        for sig in (signal.SIGTERM, signal.SIGINT):
            GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, sig, self.close)

    def clear(self, widget, cr):
        cr.set_source_rgba(0, 0, 0, 0)
        cr.set_operator(0)  # CAIRO_OPERATOR_CLEAR: only the panel itself shows
        cr.paint()
        cr.set_operator(2)  # CAIRO_OPERATOR_OVER
        return False

    def place(self, *_):
        width = self.get_allocated_width()
        screen = self.get_screen().get_width()
        x = int(min(max(self.anchor - width / 2, EDGE), screen - width - EDGE))
        y = BARHEIGHT + 4
        if self.placed != (x, y):
            self.placed = (x, y)
            self.move(x, y)

    def grab(self, tries):
        seat = Gdk.Display.get_default().get_default_seat()
        status = seat.grab(self.get_window(), Gdk.SeatCapabilities.ALL, True, None, None, None)
        if status != Gdk.GrabStatus.SUCCESS and tries < 20:
            GLib.timeout_add(50, self.grab, tries + 1)  # the bar's click may still hold it
        return False

    def pressed(self, widget, event):
        x, y = event.x_root, event.y_root
        wx, wy = self.get_window().get_origin()[1:]
        w, h = self.get_allocated_width(), self.get_allocated_height()
        if not (wx <= x < wx + w and wy <= y < wy + h):
            self.close()
            return True
        return False

    def key(self, widget, event):
        if event.keyval == Gdk.KEY_Escape:
            self.close()
            return True
        return False

    def close(self, *_):
        Gdk.Display.get_default().get_default_seat().ungrab()
        self.destroy()
        return False
