# Benchmarks

What the session costs, measured with `tools/baseline` on the MacBookPro11,2 (Late 2013, i7 with Iris Pro, 16 GB), linux-lts. Re-run at the end of each roadmap phase and add a dated section; don't overwrite old ones.

- `tools/baseline idle [seconds]` reads the live session: memory as PSS (each process's share of what it shares, so a library isn't counted twice) and CPU over the window, for everything the session script started except what dwm and the dock launched (the apps). It also reads the battery's draw when unplugged.
- `tools/baseline open` times each program from starting to its window being mapped (the root's MapNotify), in Xephyr on :7 with dwm running. That is the window appearing, not the end of its first frame.

## 2026-12-08: baseline, before the shared library

Idle, 120 s, on mains power, with Folio, Alacritty and a browser open (not counted):

| Process | PSS MB | CPU % |
| --- | ---: | ---: |
| picom | 23.8 | 0.77 |
| libinput-gestures (python3) | 22.6 | 0.08 |
| xdg-desktop-portal (two) | 18.0 | 0.00 |
| devos-notify | 8.0 | 0.00 |
| devos-bar | 5.2 | 0.03 |
| devos-dock | 4.6 | 0.00 |
| nmcli monitor | 3.2 | 0.00 |
| dwm | 3.2 | 0.02 |
| devos-polkit | 1.6 | 0.00 |
| pactl subscribe | 1.4 | 0.00 |
| libinput debug-events | 1.2 | 0.13 |
| devos-osd | 1.1 | 0.00 |
| devos-bar-status, upower, xss-lock, gdbus, clipnotify, the session script | 4.7 | 0.00 |
| **Desktop total** | **101.6** | **1.05** |

Battery draw: not measured (plugged in, battery full). To do: unplug, let it settle, `tools/baseline idle 300`.

Time to show the window, three runs (ms):

| Program | Run 1 | Run 2 | Run 3 |
| --- | ---: | ---: | ---: |
| menu, 20 lines | 23 | 22 | 22 |
| polkit dialog (`--demo`) | 10 | 10 | 12 |
| Mission Control | 36 | 33 | 38 |
| lock screen | 37 | 36 | 39 |
| panel: network (Python) | 304 | 276 | 304 |
| panel: power (Python) | 232 | 229 | 232 |

What it says:

- Our C programs are under 10 MB each and do nothing when nothing happens. Most of the 102 MB is other people's: picom, libinput-gestures (Python, 23 MB for swipes) and xdg-desktop-portal.
- picom is almost all of the idle CPU. Worth trying its config (vsync, fading, `unredir-if-possible`) before anything else.
- The Python panels take 230 to 300 ms to open, ten times the C programs. Phase 2 should bring them under 40 ms.
- Found on the way: a finished `devos-dwm-workspace` stays a zombie under libinput-gestures (it doesn't reap its children). Harmless, on the phase 3 list.
