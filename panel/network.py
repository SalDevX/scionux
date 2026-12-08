"""The network panel, Omarchy's: Wi-Fi on or off, the network you are on,
and the ones in reach. A click on a network joins it, asking for its
password in the panel when it needs one; a click on the one you are on
offers to leave or forget it. It reads NetworkManager through libnm, which
says when anything changes, and makes changes with nmcli."""

import gi

gi.require_version("NM", "1.0")
from gi.repository import GLib, Gtk, NM  # noqa: E402

from common import Debounce, Hero, Switch, button, label, row, run, section, spawn  # noqa: E402

WIFI = ["\U000f092f", "\U000f091f", "\U000f0922", "\U000f0925", "\U000f0928"]
ETHERNET = "\U000f0200"
OFFLINE = "\U000f092e"
LOCK = "\U000f033e"
EYE, EYEOFF = "\U000f0208", "\U000f0209"
PRIVACY = 0x1  # NM_802_11_AP_FLAGS_PRIVACY


def ssidof(ap):
    data = ap.get_ssid()
    return NM.utils_ssid_to_utf8(data.get_data()) if data else None


def secured(ap):
    return bool(int(ap.get_flags()) & PRIVACY or int(ap.get_wpa_flags()) or int(ap.get_rsn_flags()))


def strengthglyph(strength):
    return WIFI[min(4, strength // 20)]


def address(dev):
    config = dev.get_ip4_config()
    addresses = config.get_addresses() if config else []
    return addresses[0].get_address() if addresses else ""


class Panel(Gtk.Box):
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=14)
        self.client = NM.Client.new(None)
        self.expanded = None  # the network showing its Disconnect and Forget
        self.asking = None    # the network asking for its password
        self.status = {}      # what is happening to each network: "Connecting", a failure
        self.order = []       # the networks in the order shown
        self.later = Debounce(self.refresh, 80)

        self.switch = Switch(self.client.wireless_get_enabled(), self.setwifi)
        self.hero = Hero(self.switch)
        self.wired = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.networks = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.set_propagate_natural_height(True)
        scroll.set_max_content_height(340)
        scroll.add(self.networks)

        self.pack_start(self.hero, False, False, 0)
        self.pack_start(self.wired, False, False, 0)
        wifi = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        wifi.pack_start(section("Wi-Fi"), False, False, 0)
        wifi.pack_start(scroll, True, True, 0)
        self.pack_start(wifi, True, True, 0)
        self.pack_start(button("Network settings", self.settings), False, False, 0)

        for sig in ("notify::wireless-enabled", "device-added", "device-removed",
                    "active-connection-added", "active-connection-removed",
                    "connection-added", "connection-removed"):
            self.client.connect(sig, self.later)
        for dev in self.client.get_devices():
            for sig in ("access-point-added", "access-point-removed", "notify::active-access-point"):
                if isinstance(dev, NM.DeviceWifi):
                    dev.connect(sig, self.later)
            dev.connect("state-changed", self.later)

        self.refresh()
        self.scan()

    def settings(self):
        spawn("nm-connection-editor")
        self.get_toplevel().close()

    def wifidevice(self):
        return next((d for d in self.client.get_devices() if isinstance(d, NM.DeviceWifi)), None)

    def scan(self):
        dev = self.wifidevice()
        if dev and self.client.wireless_get_enabled():
            def done(d, result):
                try:
                    d.request_scan_finish(result)
                except GLib.Error:
                    pass  # scanned too recently; the list is fresh enough
            dev.request_scan_async(None, done)

    def saved(self):
        known = {}
        for c in self.client.get_connections():
            s = c.get_setting_wireless()
            if s and s.get_ssid():
                known[NM.utils_ssid_to_utf8(s.get_ssid().get_data())] = c
        return known

    def refresh(self):
        dev = self.wifidevice()
        enabled = self.client.wireless_get_enabled()
        active = dev.get_active_access_point() if dev else None
        activessid = ssidof(active) if active else None
        wired = [d for d in self.client.get_devices()
                 if isinstance(d, NM.DeviceEthernet) and d.get_state() == NM.DeviceState.ACTIVATED]

        self.switch.quiet(enabled)
        self.switch.set_sensitive(dev is not None)
        if active and dev.get_state() == NM.DeviceState.ACTIVATED:
            self.hero.set(strengthglyph(active.get_strength()), activessid, "Connected · " + address(dev))
        elif active:
            self.hero.set(strengthglyph(active.get_strength()), activessid, "Connecting")
        elif wired:
            self.hero.set(ETHERNET, "Ethernet", "Connected · " + address(wired[0]))
        else:
            self.hero.set(OFFLINE, "Not connected", "Wi-Fi is off" if not enabled else "")

        for child in self.wired.get_children():
            child.destroy()
        for d in wired:
            self.wired.pack_start(row(ETHERNET, d.get_iface(), "Connected · " + address(d), selected=True),
                                  False, False, 0)
        self.wired.show_all()

        for child in self.networks.get_children():
            child.destroy()
        if not dev:
            self.networks.pack_start(label("No Wi-Fi adapter", "meta"), False, False, 0)
        elif not enabled:
            self.networks.pack_start(label("Wi-Fi is off", "meta"), False, False, 0)
        else:
            self.fill(dev, activessid)
        self.networks.show_all()

    def fill(self, dev, activessid):
        known = self.saved()
        best = {}
        for ap in dev.get_access_points():
            ssid = ssidof(ap)
            if ssid and (ssid not in best or ap.get_strength() > best[ssid].get_strength()):
                best[ssid] = ap
        # The order is settled once and then kept while the panel is open:
        # networks that turn up later go at the end, so a row never moves
        # out from under the pointer.
        fresh = sorted((s for s in best if s not in self.order),
                       key=lambda s: (s != activessid, s not in known, -best[s].get_strength()))
        self.order = [s for s in self.order if s in best] + fresh
        order = [best[s] for s in self.order]
        if not order:
            self.networks.pack_start(label("Looking for networks", "meta"), False, False, 0)
        for ap in order[:20]:
            ssid = ssidof(ap)
            on = ssid == activessid
            if ssid in self.status:
                meta = self.status[ssid]
            elif on:
                meta = "Connected"
            elif ssid in known:
                meta = "Saved"
            else:
                meta = "Secured" if secured(ap) else "Open"
            lock = label(LOCK, "meta") if secured(ap) else None
            self.networks.pack_start(row(strengthglyph(ap.get_strength()), ssid, meta, selected=on,
                                         trailing=lock, onclick=lambda s=ssid: self.clicked(s)),
                                     False, False, 0)
            if on and self.expanded == ssid:
                self.networks.pack_start(self.options(dev, ssid, known.get(ssid)), False, False, 0)
            elif self.asking == ssid:
                self.networks.pack_start(self.password(dev, ssid), False, False, 0)

    def options(self, dev, ssid, conn):
        box = Gtk.Box(spacing=6)
        box.pack_start(button("Disconnect", lambda: self.disconnect(dev)), True, True, 0)
        if conn:
            box.pack_start(button("Forget", lambda: self.forget(ssid, conn)), True, True, 0)
        return box

    def password(self, dev, ssid):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        line = Gtk.Box(spacing=6)
        entry = Gtk.Entry()
        entry.set_visibility(False)
        entry.set_placeholder_text("Password")
        reveal = button(EYE, None, "flat glyph")
        reveal.connect("clicked", lambda b: (entry.set_visibility(not entry.get_visibility()),
                                             b.set_label(EYEOFF if entry.get_visibility() else EYE)))
        line.pack_start(entry, True, True, 0)
        line.pack_start(reveal, False, False, 0)
        actions = Gtk.Box(spacing=6)
        go = button("Connect", lambda: self.join(dev, ssid, entry.get_text()), "accent")
        actions.pack_start(button("Cancel", self.cancel), True, True, 0)
        actions.pack_start(go, True, True, 0)
        entry.connect("activate", lambda e: self.join(dev, ssid, e.get_text()))
        box.pack_start(line, False, False, 0)
        box.pack_start(actions, False, False, 0)
        GLib.idle_add(entry.grab_focus)
        return box

    def clicked(self, ssid):
        dev = self.wifidevice()
        active = dev.get_active_access_point() if dev else None
        if active and ssidof(active) == ssid:
            self.expanded = None if self.expanded == ssid else ssid
            self.refresh()
            return
        known = self.saved()
        ap = next((a for a in dev.get_access_points() if ssidof(a) == ssid), None)
        if ssid in known:
            self.status[ssid] = "Connecting"
            run("nmcli", "connection", "up", "uuid", known[ssid].get_uuid(), "ifname", dev.get_iface(),
                done=lambda ok, out: self.finished(ssid, ok, out, False))
            self.refresh()
        elif ap and secured(ap):
            self.asking = None if self.asking == ssid else ssid
            self.refresh()
        else:
            self.join(dev, ssid, None)

    def cancel(self):
        self.asking = None
        self.refresh()

    def join(self, dev, ssid, password):
        argv = ["nmcli", "device", "wifi", "connect", ssid, "ifname", dev.get_iface()]
        if password:
            argv += ["password", password]
        self.asking = None
        self.status[ssid] = "Connecting"
        run(*argv, done=lambda ok, out: self.finished(ssid, ok, out, True))
        self.refresh()

    def finished(self, ssid, ok, out, new):
        if ok:
            self.status.pop(ssid, None)
        else:
            wrong = "secrets" in out.lower() or "password" in out.lower()
            self.status[ssid] = "Wrong password" if wrong else "Couldn't connect"
            if new:
                # nmcli keeps the profile it made even when joining failed.
                conn = self.saved().get(ssid)
                if conn:
                    conn.delete_async(None, None)
        self.refresh()

    def disconnect(self, dev):
        self.expanded = None
        run("nmcli", "device", "disconnect", dev.get_iface(), done=lambda *_: self.refresh())

    def forget(self, ssid, conn):
        self.expanded = None
        run("nmcli", "connection", "delete", "uuid", conn.get_uuid(), done=lambda *_: self.refresh())

    def setwifi(self, on):
        run("nmcli", "radio", "wifi", "on" if on else "off", done=lambda *_: (self.refresh(), self.scan()))
