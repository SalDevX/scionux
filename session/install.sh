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
# X starts at the built-in screen's mode the dwm session uses (the display
# panel's saved choice, else 1680x1050), so neither the login screen nor the
# login has to change it: each change blanks the screen for a second or so.
# Written from the saved choice of the user running sudo; run this again
# after picking another resolution for the built-in screen.
user=${SUDO_USER:-$USER}
home=$(getent passwd "$user" | cut -d: -f6)
mode=1680x1050
output=eDP-1
if [[ -n $home && -f $home/.local/state/devos/displays ]]; then
  while read -r o m _; do
    if [[ $o =~ ^eDP-?[0-9]+$ && $m =~ ^[0-9]+x[0-9]+$ ]]; then
      output=$o mode=$m
      break
    fi
  done <"$home/.local/state/devos/displays"
fi
install -Dm644 /dev/stdin /etc/X11/xorg.conf.d/30-devos-mode.conf <<CONF
# Written by devos-calamary's session/install.sh: X starts the built-in
# screen at the mode the dwm session uses, so logging in and out doesn't
# change it again. Delete this file to go back to the native mode.
Section "Monitor"
    Identifier "$output"
    Option "PreferredMode" "$mode"
EndSection
CONF
# Earlier, SDDM changed the mode itself before the login screen: a second
# blank screen at every logout. Removed.
rm -f /etc/sddm.conf.d/devos-display.conf /usr/local/lib/devos/devos-sddm-setup
rmdir /usr/local/lib/devos 2>/dev/null || true
