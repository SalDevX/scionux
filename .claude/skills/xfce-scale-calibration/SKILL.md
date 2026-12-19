---
name: xfce-scale-calibration
description: Calibrate one part of Xfce (a program, a panel plugin, a theme, the pointer) so that on the built-in screen at its own resolution it is the size it was when Xfce ran at a smaller mode, measured against that in X servers nobody sees, never on the real desktop. Use when Xfce's scale at the native resolution is wrong somewhere: text or icons too big or too small, a program zoomed, the pointer tiny, something bolder than before.
---

# Calibrating Xfce's scale

## The goal

Before `session/sxn-dwm-scale xfce on`, Xfce ran the 2880x1800 panel at 1680x1050 and the panel's scaler blew the picture up: every pixel was r = 2880/1680 = 1.714 pixels on the glass, the same for every program. Now Xfce runs at 2880x1800, the native resolution, which the user requires (any mode change or X transform blanks the screen for 1.4 s at login), so each program must draw itself r times larger by its own means, and each has its own.

The reference is the old look scaled up by r: what each part measured on the glass then. Get each part within 3% of it (about a pixel at text sizes), or as near as the program allows, and say what is left and why.

## What is set today

`session/sxn-dwm-scale`, the Xfce part (`xfcesizes()`, run by `xfce on` and by the autostart entry at each login, undone by `xfce off`; its state, with the values from before, in `~/.local/state/scionux/xfce-scale`):

- `xfcetimes()` gives each size: times r, divided by what multiplies it again.
- GTK's window scale, `/Gdk/WindowScalingFactor` 2. GTK on X scales only by whole numbers: widgets and padding are 2, which is 17% larger than 1.714, and nothing in GTK can make them 1.714. Plank too, whose icons can't go below 24.
- GTK's text, and all that Chromium, Electron and Firefox draw: `/Gdk/UnscaledDPI` = 96 × 1024 × r / 2.
- Xfce's own sizes in pixels, at r / 2: the panel's row, border and icons, the Whisker menu, the desktop's icons.
- `/Xft/DPI` 165 (96 × r), in xsettings and xrdb's `Xft.dpi`: programs outside GTK (Alacritty, Qt 6).
- The pointer: twice the size it drew, 48 for WhiteSur-cursors (41 on the glass before; Xcursor takes a theme's nearest size).
- The window borders: a copy of the xfwm4 theme's pictures at r, `<theme>-sxn`.
- rofi: `session/sxn-xfce-rofi`, through a shim in `~/.local/bin`.
- Mission Control (the xfdashboard fork): at a scale of 1, a copy of its theme's lengths times r.
- The pointers' matrix, picom's corners and shadows, and `_SXN_SCALE` for Scionux's own programs: r.

`docs/CHANGELOG.md` (2026-12-19) has what was tried and why the first version, 1.5 through the dots an inch alone, failed: text 2× among widgets at 1×.

## The bench: `tools/xfce-look`

An Xfce with a copy of the user's settings, in a headless dwl of its own, a rootless Xwayland on it and Xephyr inside that: nothing shows on the user's screen. Read the top of the script.

```
B=<your scratch folder>
tools/xfce-look up $B/old old    # 1680x1050, the settings from before `on`; prints the display
tools/xfce-look up $B/new new    # 2880x1800, as the login step sets it (session/'s script, copied when it starts)
tools/xfce-look run $B/new <command> [args] &   # a program there, with its HOME, XDG folders, bus, DISPLAY
tools/xfce-look shot $B/new $B/new.png
tools/xfce-look down $B/new      # ends only that one's processes
```

- Both run side by side, and so do other agents' benches: name your folders after your part.
- The settings are a copy in `<dir>/home`: change them there freely (`tools/xfce-look run $B/new xfconf-query ...`), and `up` again to start afresh. The xsettings the login step sets are in that copy too, so a change to them shows in GTK programs at once; xfwm4, the panel and others may need restarting there (`run ... xfce4-panel -r`).
- To try a change to the login step, edit `$B/new/bin/sxn-dwm-scale` (the copy), not `session/`, and run it there. `xfce sizes` sets only `_SXN_SCALE` and the pointers' matrix; for `xfcesizes()` itself: `tools/xfce-look run $B/new bash -c 'source <(sed "/^case \${1:-} in/,\$d" "$0"); xfcesizes 200' $B/new/bin/sxn-dwm-scale`, after deleting `applied` from `$B/new/home/.local/state/scionux/xfce-scale`.
- Measuring: scale the old shot by r (`magick old.png -filter Lanczos -resize 2880x1800! old-up.png`), crop the same part from both, and compare what can be counted: a capital letter's height or a line of text's box (`-colorspace gray -threshold 60% -trim -format '%wx%h%O' info:`; use `-negate` for dark text on light), an icon's box, a row's height, padding, the whole thing's box. Look at the two crops side by side as well: weight and crispness show only there.
- Pointer and Clutter or GL programs: Xephyr has no GPU; if a program needs GL and fails there, say so and measure what you can (its own debug output, its settings, its source).
- The bench leaves out the user's `~/.local/bin`. Read a script from there before running it by its path: one that does `pkill -x rofi` ends the real session's too. Run the command it builds instead.
- Clean up: `down` every bench you started before you finish.

## Find out how the part takes its size before changing anything

Its settings and documentation, its source (`/usr/share/doc`, the user's clones under `~/dev`, the binary's `strings`), its environment: `GDK_SCALE`, `GDK_DPI_SCALE`, Clutter's `CLUTTER_SCALE`, Qt's `QT_SCALE_FACTOR`, `QT_ENABLE_HIGHDPI_SCALING`, `QT_FONT_DPI`, winit's `WINIT_X11_SCALE_FACTOR`, Chromium's and Electron's `--force-device-scale-factor`, rofi's `-dpi` and its theme's units (px are pixels; em and mm follow the dots an inch), Xcursor's sizes (`xcursorgen`, the theme's files). Then pick, in this order:

1. A setting of the program that the login step can set at the whole scale and `xfce off` can put back (xfconf, dconf, a key in its own config), recording the value from before in the state file.
2. An environment variable for that program alone, where it is started (its autostart entry's or launcher's `Exec`, a wrapper the login step writes).
3. A copy of its theme or config at the scale, generated by the login step (under `$XDG_RUNTIME_DIR`, or `~/.local/state/scionux/xfce/`), the program pointed at the copy. Never edit the user's own files in place.
4. A change to the program's code, last, as a proposal only (a patch in your scratch folder).

A fraction GTK can't take is fine elsewhere: rofi, Clutter, Qt, Chromium and winit can scale by 1.714 exactly.

## Rules

- Never the real session: not the windows on `:0`, not the real xfconf, dconf, `~/.config`, `~/.local`, the real `XDG_RUNTIME_DIR`'s files; everything through the bench in your own folder. Never `pkill` by name; `down` ends what the bench started.
- Don't edit the repository (not `session/`, not `tools/`), don't commit or push. If the bench itself is wrong, say how.
- No downloads, no sign-ins; a browser or app opens only local or blank pages.
- Pictures stay in your scratch folder: the user's wallpapers are private art (the bench shows none, but don't screenshot the real screen).
- Stay in your part; if you find a problem in another, note it in your report.

## The report

For your part, short and exact:

1. How it takes its size (with the evidence: source line, documentation, a measured experiment).
2. The reference and today, measured: the numbers and the crops' paths.
3. The change: exact commands or file contents, written as bash for `xfcesizes()` (what it sets at whole scale w > 1 from the ratio r, what it records in the state file, what it puts back at w = 1), or for the autostart or a wrapper.
4. Measured after the change, with the crops' paths.
5. What is left and why, and anything it touches outside Xfce (the dwm session shares `~/.config`, GTK's `gtk.css`, and xrdb).
