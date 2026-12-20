# Seeing a change before the user does

Look at what you made before calling it done. Reading a path is not looking:
open each image with your tool for viewing images.

## The look tools

They show a thing without changing the desktop, and print an image's path and
the problems they found (exit 1 when there are any):

```bash
sxn-agent look theme <name|dir>                   # a theme as a desktop, its palette checked
sxn-agent look bar <plugin-dir> [--for 5]         # a bar plugin's lines checked, drawn on a strip of bar
sxn-agent look app [--keys "space question"] [--theme <name>] -- ./build/app
                                                    # an app from the scionux-make-app scaffold, drawn offscreen
sxn-agent look panel [--keys "j j Return"] [--point X,Y] [--scale 1.5] [--theme <name>] -- <command> [args]
                                                    # a panel or any X program on a screen of its own (Xvfb),
                                                    # its window cut out; --point rests the pointer on it
sxn-agent look page <file.html> [--keys "Space ArrowLeft:400"] [--theme <name>]
                                                    # a web page or game in headless Chromium, its console errors
```

A panel acts on the real machine (wifi, sound, Bluetooth, power): look at
it with `--demo` where it has one (`network/sxn-network --demo`); the
calendar takes `--today 2026-12-24`. `look panel` works in the agents'
sandbox, which has no display of its own.

## A nested session

For anything else (a change to dwm, the bar, the dock, a menu), run the
session nested, in Xephyr on display `:7`, with your build. It opens a window
on the user's screen, so say so first.

```bash
Xephyr :7 -screen 1280x800 -ac -br -noreset &
```

Then a script, run under `setsid dbus-run-session` so its D-Bus names don't
fight the real session's, with `DISPLAY=:7` and `$scionux/session` first on
`PATH`:

```bash
picom --config /dev/null --backend xrender &
"$scionux/dwm/dwm" &
sxn-dock &
sxn-dwm-bar &
wait
```

Take screenshots with `DISPLAY=:7 import -window root shot.png`, press keys
with `DISPLAY=:7 xdotool key super+Return`.

- Point `HOME`, `XDG_CONFIG_HOME`, `XDG_STATE_HOME` and `XDG_CACHE_HOME` at a
  scratch folder for anything that writes state or a cache: from Xephyr, a
  program still writes the real ones (`XDG_CACHE_HOME` is set in this session
  and wins over `HOME`).
- The panels act on the real machine even from Xephyr: open them and look,
  never click a row, switch or slider.
- Clean up by ending only the processes whose `/proc/<pid>/environ` has
  `DISPLAY=:7`, then Xephyr:

  ```bash
  for p in $(pgrep -u "$USER"); do
    grep -qz '^DISPLAY=:7$' /proc/$p/environ 2>/dev/null && kill "$p"
  done
  ```

  Never `pkill -f` a pattern like `dwm/dwm`: it once killed the shell running
  the test, and can reach the user's real session.

Xephyr has no OpenGL, so a WebGL page shows "No 3D" there; use `look page`
for those.

## After the change is in

Tell the user what to do for it to take effect: almost always, log out and back
in, since a rebuilt dwm or program only runs in a new login.
