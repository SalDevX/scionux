#!/bin/bash
# Adds the Scionux sessions to the login screen: dwm (X11) and dwl (Wayland).
# They run straight from this working folder, so a rebuild needs no
# reinstall; the entries are written with this folder's path. Run once with
# sudo, and again if the folder moves.
set -e
here="$(dirname "$(readlink -f "$0")")"
root="$(dirname "$here")"
render() {
  sed "s|@ROOT@|$root|g" "$1" | install -Dm644 /dev/stdin "$2"
}
render "$here/dwm.desktop.in" /usr/share/xsessions/sxn-dwm.desktop
render "$here/dwl.desktop.in" /usr/share/wayland-sessions/dwl.desktop
# The built-in screen stays at its own mode from boot to logout: the dwm
# session scales its resolution to it, since the kernel's console, which
# shows between two X servers, can't run the panel at anything else (i915
# refuses video= modes for it), and each mode change blanks the screen for a
# second and a half. Earlier versions made X start at the session's mode, or
# had SDDM change it; both put the changes into every logout. Removed.
# They kept the name the project had then.
rm -f /etc/X11/xorg.conf.d/30-devos-mode.conf /etc/sddm.conf.d/devos-display.conf /usr/local/lib/devos/devos-sddm-setup
rmdir /usr/local/lib/devos 2>/dev/null || true
# The dwm session's entry under the project's old name (DevOS, until 2026-12-11).
rm -f /usr/share/xsessions/devos-dwm.desktop
