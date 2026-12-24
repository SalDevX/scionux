# Roadmap

Written 2026-12-08, after eight months of Scionux and the move from dwl to dwm. It turns a long talk about the project's direction into steps, checked against what is in this folder. Update it as things land; `docs/CHANGELOG.md` records what did.

## What the project is

A polished desktop on a light X11 session: dwm, and the desktop's own programs written in C with cairo and pango. It is meant for hardware that heavier compositors treat badly (this MacBookPro11,2 first), and it leaves as much of the machine as possible to the apps people actually run.

Where it stands (measured 2026-12-08, the live session):

| | |
| --- | --- |
| Our C programs | 9 (bar, dock, menu, notify, picker, polkit, osd, lock, mission), 12,970 lines |
| Still Python | the bar's 5 panels, 1,245 lines |
| Memory of the desktop itself | dwm 11 MB, bar 20, dock 17, notify 27, polkit 10, osd 8, picom 54: about 150 MB |
| Memory of the apps beside it | Folio 279 MB, a browser or an agent 200+ each |

The desktop is already the small part. Keeping it that way, while it gains features, is the goal.

## Principles

- **Own the experience, not the subsystems.** Write the parts people see and touch (bar, dock, menus, panels, overviews, dialogs). Reuse mature parts underneath: NetworkManager, PipeWire, BlueZ, UPower, polkit, PAM, picom, the terminal, the browser.
- **One look, from one place.** Sizes, colours, curves and timings live in one library, not copied into each program.
- **React, don't poll.** Already a rule; it stays one.
- **Measure, don't assume.** Every claim about speed, memory or battery comes with a number taken on this machine.
- **Nothing gets the whole desktop because it was installed.** The AI agent least of all.
- **Stability before features.** A crash or a lost keyboard grab outranks any new panel.

## Phase 0: make it shareable (about a week)

**Done 2026-12-08**, except the PKGBUILD (later) and the battery reading (needs the machine unplugged). See `docs/CHANGELOG.md` and `docs/benchmarks.md`.

Nothing here is committed yet, and a stranger couldn't build it. Before anyone else can help:

1. **Git at the top level.** `dwm/` and `dwl/` stay their own repositories (submodules, or a build step that clones them). `llama.cpp/` (361 MB), `whisper.cpp/` (70 MB), `folio/` (65 MB) and `dwlb/` are other people's code: fetched by the build, not committed.
2. **Licence.** dwm is MIT/X; the palettes and theme previews taken from other projects are MIT (`themes/NOTICE`). MIT for our own code keeps it simple.
3. **Privacy pass.** No home paths, user names, addresses or personal screenshots in anything committed. (A first scan of the C, Python and Markdown found none; the scripts, desktop files and PDFs still need one.)
4. **One-command build and install.** Today the session runs from this folder, wired to it by path. A `make` at the top that builds every program, and a script (later a PKGBUILD) that installs the session and its SDDM entry.
5. **A baseline to measure against:** memory of each program, idle CPU over 10 minutes, idle watts (`powertop`), time to open the menu, panels, Mission Control and the lock. Kept in `docs/benchmarks.md`, re-run at each phase.

## Phase 1: the shared library (about two weeks)

**Done 2026-12-08** for what the programs shared: theme, draw, window and icons are in `lib/`, and all nine programs are on it, each compared pixel for pixel with its old build (see `CLAUDE.md`). Not built yet, since no program shares them today: the style header, the widgets and the loop. They come with phase 2, where the panels are the first to need them.

The same code is copied from program to program today: `loadcolors()` and `parsehex()` are in all 9, `roundrect()` in 7, the keyboard and pointer grab with its retry in 5, the icon-theme lookup in the dock and notify. A fix in one doesn't reach the others.

A small C library, `lib/` (name to be decided), linked statically into each program:

| Part | What it holds |
| --- | --- |
| theme | reading `colors.toml`, following the current theme link, the colour helpers |
| style | the sizes, radii, fonts, durations and ease-out curve, in one header |
| draw | rounded rectangles, borders, shadows, text layout with pango, glyphs, blur |
| widgets | button, toggle, slider, segmented buttons, text field (with the password mode the lock and polkit already have), list rows, scrolling, stat grid, bar chart |
| window | the X11 part: the ARGB override-redirect window, the popup grab with retry, input shapes, the selection a program holds to be the only one, root properties |
| icons | the icon-theme lookup, now with the dock's `icons/` overrides |
| loop | GLib's main loop with the X connection on it, as `sxn-notify` does |

Two rules for it:

- **Drawing never touches X.** Widgets draw into a cairo context and take input events of their own; only `window` knows about Xlib. That is the seam a Wayland backend would use later, and it costs nothing to keep now.
- **Move programs over one at a time**, smallest first (osd, then lock, polkit, menu, picker, bar, notify, mission, dock), each checked against the screenshots and the baseline before the next.

## Phase 2: the panels in C (about three weeks)

The panels become C programs on the library, `sxn-panel` keeping its command line, so the bar doesn't change.

1. **Wi-Fi**, the biggest gap: status and signal; ping, packet loss, live rates and totals; IP and gateway, click to copy; captive-portal detection and *Open Captive Portal* (NetworkManager's connectivity check); DNS provider buttons (systemd-resolved is running); QR code to share (`qrencode`); speed test (`speedtest`); known networks, forget, show password, hidden networks.
2. **Battery** (done 2026-12-09, `power/sxn-power`): percentage, state, time left or to full, size, health and cycles from `BAT0`, the history chart from UPower, screen-on time. Power profiles switch TLP's modes (this machine runs TLP, not power-profiles-daemon). No charge limit: the Mac's battery doesn't offer one to Linux.
3. **Display** (done 2026-12-09, `display/sxn-display`), new on the bar: brightness, resolution and refresh, rotation, mirror or extend with the layout diagram, through XRandR; text size through the X DPI setting. Not per-monitor scale, which X11 can't do sharply.
4. **Audio, Bluetooth, Calendar** (all three done 2026-12-09, `audio/sxn-audio`, `bluetooth/sxn-bluetooth`, `calendar/sxn-calendar`) ported as they are, then the Python and GTK removed (done 2026-12-09: `sxn-panel` is a bash script now).

Testing as `CLAUDE.md` says: screenshots and mock data, never clicks on the real network, audio or Bluetooth.

## Phase 2b: Wayland, with dwl as the main session (begun 2026-12-09)

The user's call, ahead of "only on evidence" below: dwl becomes the main session, and dwm stays as the fallback until everything has been ported. Three rules for it:

1. **Keep libscionux and all the cairo and pango drawing.** A program that draws onto a cairo surface doesn't care whether the window underneath is X11 or Wayland. Theme, draw, widgets, icons and images don't change.
2. **Swap only the window and input layer.** X11's override-redirect windows become layer-shell surfaces (bar, dock, notifications, OSD, menus, panels), and the lock screen becomes ext-session-lock. foot and mako are the models in C. In the library that's `lib/wl.c`, beside `x11.c`, with its header half free of Wayland's types. The protocol XML is copied into `lib/protocols/` (see its `NOTICE`: wlr-layer-shell from dwl's copy, MIT/X11-style; xdg-shell from wayland-protocols, MIT).
3. **One binary for both sessions while dwm is the fallback.** Each program picks its backend at run time (`WAYLAND_DISPLAY` set means Wayland), so the dwm session keeps working unchanged, and its X build is compared with the old one pixel for pixel, as in phase 1.

What the root window does on X, Wayland has no place for. The programs leave each other files in a runtime folder instead (`lib/run.c`: `$XDG_RUNTIME_DIR/sxn-<display>/`, replaced whole, followed with inotify, a lock file in place of the selection). dwl will write its state there from `config.h` and read requests the same way, as its theme already does.

The order, smallest and most self-contained first:

| | Program | Wayland needs | Replaces in dwl |
| --- | --- | --- | --- |
| 1 | OSD (done 2026-12-09, headless dwl only: a real login and key presses untested) | layer surface, no input | nothing (no OSD before) |
| 2 | notifications (done 2026-12-09, headless dwl only) | layer surface, input region for the decks, exclusive keyboard in keyboard mode | mako |
| 3 | lock (done 2026-12-09, headless dwl only, PAM stubbed) | ext-session-lock, the keyboard through xkbcommon | swaylock in `sxn-dwl-lock` |
| 4 | bar (done 2026-12-09, headless dwl only; the tray with fake apps, menus through `sxn-ui`) | top layer with an exclusive zone; dwl's state in the runtime folder (written by `sxn-dwl-startup`), requests through a FIFO `config.h` reads; StatusNotifierItem for the tray (XEmbed is X only) | dwlb |
| 5 | menu and picker (done 2026-12-09), the panels but display (done 2026-12-10), display (done 2026-12-18, without mirroring); all headless dwl only | overlay layer with the keyboard exclusive; pointer and keyboard in the library, key repeat | fuzzel in the dwl menu scripts |
| 6 | polkit (done 2026-12-10, headless dwl only) | as the panels | polkit-gnome |
| 7 | dock and app grid (done 2026-12-10, headless dwl only) | the window list from ext-foreign-toplevel-list, which upstream dwl has; actions on dwl's request FIFO in `config.h` (cycle, close), so the hooks the user allowed (2026-12-09) weren't needed | nothing |
| 8 | Mission Control (done 2026-12-10, headless dwl only) | window pictures through ext-image-copy-capture of toplevels, which upstream dwl has; dwl's snapshot and requests in `config.h`, no dwl.c hooks | nothing |

On the way: the pointer and keyboard (wl_seat, xkbcommon) and frame callbacks (done 2026-12-19, with Mission Control's layers) in `lib/wl.c`, the output scale (done: whole ones 2026-12-12, those between, such as 1.5, 2026-12-18), and the dwm features dwl lacks (zones, per-tag layouts, edge resizing, `_SXN_*` messages) moved into `wm/dwl/config.h`. A level key needs no `dv_xlevelkey` there: dwl sees its bindings before any client.

dwm becomes the fallback once the bar, notifications, lock, menus and panels run on dwl and the session has been used daily (phase 3) on it. Until then the login screen keeps both.

## Phase 3: daily use, stability first (30 days, overlapping phase 2)

Use the session every day and change no architecture. Every crash, lost grab, stuck window or slow open goes in a list and is fixed before new features. At the end, re-run the baseline and decide what phase 4 and beyond really need.

## Phase 4: the agent, behind a boundary

The real risk is not X11 alone. An agent running as you, unsandboxed, can read every file you can (`~/.ssh` included) and run any command, whatever the display server. So the boundary is first the sandbox, then the display:

1. **Sandbox:** `sxn-agent` runs its agent under bubblewrap (installed): its project folder writable, the rest of home hidden, no access to the session bus except what it is given. **Done 2026-12-17** (`agents/sandbox`, `sxn-agent sandbox`), for the agents the desktop starts (the hotkey, the console, the agents panel); an agent typed in a terminal and the make starters run outside (the user's call). Its home is its own, so nothing it writes reaches the agents run outside. It gets no bus at all. The network is still shared, localhost included: a network namespace of its own (pasta) is the next tightening, if needed.
2. **Display:** X11 has its own answer, the SECURITY extension (enabled on this server): an *untrusted* X cookie (`xauth generate :0 . untrusted`) gives a client that can't read other windows' contents, can't fake input with XTEST, and can't grab the keyboard. The agent's windows get that cookie; a nested X server (Xephyr) is the stronger fallback. For now the sandbox has no display at all (`sxn-agent look` draws without one), so this waits for an agent that needs the screen; under dwl it is the compositor's to grant (wlroots' security-context-v1, which dwl doesn't offer yet).
3. **Asking:** when the agent wants the screen, a window or input, a broker asks you in our own dialog (in the polkit dialog's style), lets you pick the region or window, and hands over only that. Remembered per agent, revocable from a panel.

This gives most of what Wayland's isolation would, without leaving X11.

## Shortcuts still to fix

From the audit of 2026-12-24 (`docs/CHANGELOG.md`), which pressed the shortcuts in both sessions on hidden screens. Take a line out when it's done.

Not working on the test machine:

- [ ] **Dictation (Alt + Space):** the speech model was never downloaded. `sxn-models get whisper-base.en`, then try it with a real microphone.
- [ ] **Key map (Super + /):** it opens in whatever program PDFs open in, here a vector drawing app. Either set the PDF default to a reader, or have `sxn-keys` pick one itself.
- [ ] **Super + C inside Claude Code or tmux:** it copies only what the terminal itself has selected, and there the program inside makes the selection. Sending Ctrl + C instead isn't safe: with nothing selected it interrupts what's running.
- [ ] **Print, Calculator, Pause, Mic mute and Eject:** a MacBook has none of these keys (Eject has no drive either). Recording with a choice of sound and the colour picker have no other shortcut, only the capture menu (Super + Ctrl + C): give them one. Copying text has Super + Shift + T.

To decide:

- [ ] **Doubles:** 12 actions have two shortcuts or more (close window, browser, wallpaper, theme, next and previous window, app grid, screenshot, keyboard light up and down, calculator, play/pause). Keep them, or free some keys.
- [ ] **Only in dwm:** emoji, the display and power panels, the bar's on/off and the title bars have no shortcut in dwl.

Not tried yet:

- [ ] The new Super + C, V, X and A on the real keyboard, after logging in again.
- [ ] The AI agent, Ask local AI, and sound, brightness and keyboard light really changing.
- [ ] The shortcuts' window with two monitors.

## Later, and only on evidence

- **Wayland.** Moved up to phase 2b on 2026-12-09, at the user's call. Benchmark both sessions on the same hardware as the port goes, as phase 0's baseline does.
- **Apple Silicon.** Through Asahi Linux, where X11 and dwm run. Keep the code free of x86 assumptions; testing it needs a contributor with an M1 or M2.
- **Own kernel.** Not planned. Arch's kernels run this machine well; a custom one would need numbers from phase 0's baseline showing what it would gain, and it is a lot to maintain.

## Community

Start when phase 0 is done, not when everything is finished.

- **Where:** the GitHub repository with Discussions on, as the one home. A chat room once a few people are active. Posts with screenshots and numbers on r/unixporn, r/archlinux and the Arch forums.
- **What people find:** a README written for someone new (what it is, screenshots, the numbers, how to install), this roadmap, `CONTRIBUTING.md` (the C style, the `config.h` rules, how to test in Xephyr), and issues labelled *good first issue*.
- **Who to look for**, five to ten at first: testers on other Intel Macs and old laptops, one Apple Silicon owner, a designer for the visual identity, C contributors for panels and widgets, someone to read the sandbox design with a security eye.
- **You stay the architect.** Contributions go through review against these principles.

## Open decisions

- **The name: settled, Scionux** (2026-12-11, `docs/RENAME.md`), the library libscionux. Still open: whether the library is ever installed as a shared library for others, or stays inside this repository.
- **The visual identity: settled, its own.** Scionux no longer follows another distribution's design (2026-12-10); the library's style header is where the look is changed.
