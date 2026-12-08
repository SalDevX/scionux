"""The Bluetooth panel, Omarchy's: Bluetooth on or off, the devices paired
with this machine (a click connects or disconnects one, the cross forgets
it), and, while the panel is open, the devices in reach to pair with. It
talks to BlueZ over D-Bus, which says when anything changes, and answers
pairing requests itself while open, as blueman's applet would."""

from gi.repository import Gio, GLib, Gtk

from common import Debounce, Hero, Switch, button, label, row, run, section, spawn

OFF, CONNECTED, ON = "\U000f00b2", "\U000f00b1", "\U000f00af"
FORGET = "\U000f0159"
GLYPHS = {
    "audio-headphones": "\U000f02cb", "audio-headset": "\U000f02cb", "audio-card": "\U000f04c3",
    "input-keyboard": "\U000f030c", "input-mouse": "\U000f037d", "input-tablet": "\U000f037d",
    "phone": "\U000f011c", "computer": "\U000f0322",
}
BLUEZ = "org.bluez"
ADAPTER, DEVICE, BATTERY = "org.bluez.Adapter1", "org.bluez.Device1", "org.bluez.Battery1"
AGENTPATH = "/org/devos/panel/agent"
AGENTXML = """<node><interface name="org.bluez.Agent1">
<method name="Release"/>
<method name="RequestPinCode"><arg type="o" direction="in"/><arg type="s" direction="out"/></method>
<method name="DisplayPinCode"><arg type="o" direction="in"/><arg type="s" direction="in"/></method>
<method name="RequestPasskey"><arg type="o" direction="in"/><arg type="u" direction="out"/></method>
<method name="DisplayPasskey"><arg type="o" direction="in"/><arg type="u" direction="in"/><arg type="q" direction="in"/></method>
<method name="RequestConfirmation"><arg type="o" direction="in"/><arg type="u" direction="in"/></method>
<method name="RequestAuthorization"><arg type="o" direction="in"/></method>
<method name="AuthorizeService"><arg type="o" direction="in"/><arg type="s" direction="in"/></method>
<method name="Cancel"/>
</interface></node>"""


def prop(proxy, name, default=None):
    v = proxy.get_cached_property(name) if proxy else None
    return v.unpack() if v is not None else default


class Panel(Gtk.Box):
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=14)
        self.status = {}  # what is happening to each device: "Connecting", a passkey to type
        self.later = Debounce(self.refresh, 80)
        self.discovering = False

        self.switch = Switch(False, self.setpower)
        self.hero = Hero(self.switch)
        self.paired = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.nearby = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.set_propagate_natural_height(True)
        scroll.set_max_content_height(300)
        lists = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14)
        lists.pack_start(self.paired, False, False, 0)
        lists.pack_start(self.nearby, False, False, 0)
        scroll.add(lists)
        self.pack_start(self.hero, False, False, 0)
        self.pack_start(scroll, True, True, 0)
        self.pack_start(button("Bluetooth settings", self.settings), False, False, 0)

        try:
            self.bus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
            self.manager = Gio.DBusObjectManagerClient.new_for_bus_sync(
                Gio.BusType.SYSTEM, Gio.DBusObjectManagerClientFlags.NONE, BLUEZ, "/", None, None, None)
        except GLib.Error:
            self.manager = None
        if self.manager:
            for sig in ("object-added", "object-removed", "interface-proxy-properties-changed",
                        "notify::name-owner"):
                self.manager.connect(sig, self.later)
            self.agent()
        self.connect("destroy", lambda *_: self.stopdiscovery())
        self.refresh()

    def settings(self):
        spawn("blueman-manager")
        self.get_toplevel().close()

    # ---------------------------------------------------------------- BlueZ

    def objects(self, iface):
        if not self.manager:
            return []
        found = []
        for obj in self.manager.get_objects():
            proxy = obj.get_interface(iface)
            if proxy:
                found.append(proxy)
        return found

    def adapter(self):
        adapters = self.objects(ADAPTER)
        return adapters[0] if adapters else None

    def call(self, proxy, method, done=None, timeout=30000):
        def finished(p, result):
            try:
                p.call_finish(result)
                ok, err = True, ""
            except GLib.Error as e:
                ok, err = False, e.message
            if done:
                done(ok, err)
        proxy.call(method, None, Gio.DBusCallFlags.NONE, timeout, None, finished)

    def setprop(self, proxy, iface, name, value, done=None):
        def finished(bus, result):
            try:
                bus.call_finish(result)
                ok = True
            except GLib.Error:
                ok = False
            if done:
                done(ok)
        self.bus.call(BLUEZ, proxy.get_object_path(), "org.freedesktop.DBus.Properties", "Set",
                      GLib.Variant("(ssv)", (iface, name, value)), None, Gio.DBusCallFlags.NONE, -1, None,
                      finished)

    def agent(self):
        """Answers pairing requests for the pairs started here: a PIN of 0000
        for old devices, yes to confirmations, and a passkey to type shown on
        the device's row."""
        def handle(conn, sender, path, iface, method, params, invocation):
            args = params.unpack()
            if method == "RequestPinCode":
                invocation.return_value(GLib.Variant("(s)", ("0000",)))
            elif method == "RequestPasskey":
                invocation.return_value(GLib.Variant("(u)", (0,)))
            elif method in ("DisplayPasskey", "DisplayPinCode"):
                code = args[1] if method == "DisplayPinCode" else f"{args[1]:06d}"
                self.status[args[0]] = f"Type {code} on it, then Enter"
                self.later()
                invocation.return_value(None)
            else:
                invocation.return_value(None)

        try:
            node = Gio.DBusNodeInfo.new_for_xml(AGENTXML)
            self.bus.register_object(AGENTPATH, node.interfaces[0], handle, None, None)
            self.bus.call_sync(BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
                               GLib.Variant("(os)", (AGENTPATH, "KeyboardDisplay")), None,
                               Gio.DBusCallFlags.NONE, -1, None)
        except GLib.Error:
            pass  # another agent will have to do

    def startdiscovery(self, adapter):
        if not self.discovering:
            self.discovering = True
            self.call(adapter, "StartDiscovery")

    def stopdiscovery(self):
        adapter = self.adapter()
        if self.discovering and adapter:
            self.call(adapter, "StopDiscovery")

    # ----------------------------------------------------------------- panel

    def refresh(self):
        adapter = self.adapter()
        powered = bool(prop(adapter, "Powered"))
        devices = [d for d in self.objects(DEVICE) if adapter and prop(d, "Adapter") == adapter.get_object_path()]
        paired = [d for d in devices if prop(d, "Paired")]
        connected = [d for d in paired if prop(d, "Connected")]

        self.switch.quiet(powered)
        self.switch.set_sensitive(adapter is not None)
        if not adapter:
            self.hero.set(OFF, "Bluetooth", "No Bluetooth adapter")
        elif not powered:
            self.hero.set(OFF, "Bluetooth", "Off")
        elif connected:
            names = ", ".join(prop(d, "Alias", "") for d in connected)
            self.hero.set(CONNECTED, "Bluetooth", f"Connected · {names}")
        else:
            self.hero.set(ON, "Bluetooth", "On")
        if adapter and powered:
            self.startdiscovery(adapter)
        else:
            self.discovering = False

        for box in (self.paired, self.nearby):
            for child in box.get_children():
                child.destroy()
        if adapter and powered:
            self.fillpaired(paired)
            self.fillnearby([d for d in devices if not prop(d, "Paired") and prop(d, "Name")])
        elif adapter:
            self.paired.pack_start(label("Turn Bluetooth on to see your devices", "meta"), False, False, 0)
        self.paired.show_all()
        self.nearby.show_all()

    def meta(self, d):
        path = d.get_object_path()
        if path in self.status:
            return self.status[path]
        if prop(d, "Connected"):
            battery = next((prop(b, "Percentage") for b in self.objects(BATTERY)
                            if b.get_object_path() == path), None)
            return "Connected" + (f" · {battery}%" if battery is not None else "")
        return "Paired" if prop(d, "Paired") else None

    def fillpaired(self, devices):
        if not devices:
            return
        self.paired.pack_start(section("Devices"), False, False, 0)
        for d in sorted(devices, key=lambda d: (not prop(d, "Connected"), prop(d, "Alias", "").lower())):
            forget = button(FORGET, lambda d=d: self.forget(d), "flat glyph")
            self.paired.pack_start(row(GLYPHS.get(prop(d, "Icon"), ON), prop(d, "Alias", ""), self.meta(d),
                                       selected=bool(prop(d, "Connected")), trailing=forget,
                                       onclick=lambda d=d: self.toggle(d)), False, False, 0)

    def fillnearby(self, devices):
        self.nearby.pack_start(section("Available"), False, False, 0)
        if not devices:
            self.nearby.pack_start(label("Looking for devices", "meta"), False, False, 0)
        for d in sorted(devices, key=lambda d: -prop(d, "RSSI", -200))[:15]:
            self.nearby.pack_start(row(GLYPHS.get(prop(d, "Icon"), ON), prop(d, "Alias", ""), self.meta(d),
                                       onclick=lambda d=d: self.pair(d)), False, False, 0)

    def busy(self, d, text):
        self.status[d.get_object_path()] = text
        self.refresh()

    def done(self, d, ok, err):
        path = d.get_object_path()
        if ok:
            self.status.pop(path, None)
        else:
            self.status[path] = "Failed: " + err.split(".")[-1] if err else "Failed"
        self.refresh()

    def toggle(self, d):
        if prop(d, "Connected"):
            self.busy(d, "Disconnecting")
            self.call(d, "Disconnect", lambda ok, err: self.done(d, ok, err))
        else:
            self.busy(d, "Connecting")
            self.call(d, "Connect", lambda ok, err: self.done(d, ok, err))

    def pair(self, d):
        self.busy(d, "Pairing")

        def paired(ok, err):
            if not ok:
                self.done(d, ok, err)
                return
            self.setprop(d, DEVICE, "Trusted", GLib.Variant("b", True))
            self.busy(d, "Connecting")
            self.call(d, "Connect", lambda ok, err: self.done(d, ok, err))

        self.call(d, "Pair", paired, 60000)

    def forget(self, d):
        adapter = self.adapter()
        if not adapter:
            return
        self.bus.call(BLUEZ, adapter.get_object_path(), ADAPTER, "RemoveDevice",
                      GLib.Variant("(o)", (d.get_object_path(),)), None, Gio.DBusCallFlags.NONE, -1, None,
                      lambda *_: self.later())

    def setpower(self, on):
        adapter = self.adapter()
        if not adapter:
            return

        def done(ok):
            if not ok and on:
                # Switched off with the radio kill switch: lift it, then try again.
                run("rfkill", "unblock", "bluetooth",
                    done=lambda *_: self.setprop(adapter, ADAPTER, "Powered", GLib.Variant("b", True)))
            self.later()

        self.setprop(adapter, ADAPTER, "Powered", GLib.Variant("b", on), done)
