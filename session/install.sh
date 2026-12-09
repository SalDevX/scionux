#!/bin/bash
# Adds the devos sessions to the login screen: dwm (X11) and dwl (Wayland).
# They run straight from this working folder, so a rebuild needs no
# reinstall; the entries are written with this folder's path. Run once with
# sudo, and again if the folder moves.
set -e
here="$(dirname "$(readlink -f "$0")")"
root="$(dirname "$here")"
render() {
  sed "s|@ROOT@|$root|g" "$1" | install -Dm644 /dev/stdin "$2"
}
render "$here/dwm.desktop.in" /usr/share/xsessions/devos-dwm.desktop
render "$here/dwl.desktop.in" /usr/share/wayland-sessions/dwl.desktop
# The login screen at the dwm session's display modes (devos-sddm-setup).
install -Dm755 "$here/devos-sddm-setup" /usr/local/lib/devos/devos-sddm-setup
install -Dm644 "$here/sddm-devos-display.conf" /etc/sddm.conf.d/devos-display.conf
