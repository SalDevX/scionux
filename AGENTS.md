# Scionux's session: a short guide for coding agents

This folder is Scionux's suckless desktop session: dwm (X11) and dwl
(Wayland) with their own bar, dock, panels, menus, notifications, lock
screen and Mission Control, each a small C program drawn with cairo and
pango, plus bash scripts in `session/`. Scionux is an Arch distribution for
Macs. The session runs straight from this folder.

`CLAUDE.md` holds everything: how each program works, how it's tested, what
went wrong before. It is about 24,000 tokens. If your context is large,
read it whole before changing anything. If it isn't, don't: search it for
the part you work on, as `grep -n "calendar/" CLAUDE.md`, and read those
paragraphs. `README.md` maps the folders, `docs/guide.md` describes the
session part by part, and `docs/CHANGELOG.md` says why things are as they
are.

## Where things are

- `lib/`: libscionux, shared by every C program. `lib/scionux.h` declares
  all of it: theme and colours (`dv_rgba`, `dv_darker`), text (`dv_label`,
  `dv_textwidth`), the panels' controls (`dv_button`, `dv_switch`,
  `dv_slider`, `dv_field`, `dv_tooltip`), X and Wayland windows, the moon.
  Look there before writing a helper; something two programs need goes
  there, not into both.
- One folder a program: `bar/`, `dock/`, `menu/`, `keys/`, `notify/`, `lock/`,
  `osd/`, `mission/`, `media/`, and the panels `audio/`, `network/`,
  `bluetooth/`, `power/`, `display/`, `calendar/`, `elsewhen/`, `appmenu/`, `agents/`,
  `colab/`; `shot/` takes screenshots, `clip/` puts a file on X's clipboard.
  Each has `sxn-<name>.c`, a `config.h` with its sizes, and often
  a `demo.c`. `moon/` is an app in C++ on the same library.
- `session/`: the bash scripts (`sxn-*`), on `PATH` in the session.
- `wm/`: our changes to dwm, dwl and Folio. `dwm/`, `dwl/`, `llama.cpp/` and
  `whisper.cpp/` are other people's code, fetched by `tools/fetch-upstream`:
  never edit them (dwm's `dwm.c` stays upstream's; changes go in
  `wm/dwm/config.h`).
- `themes/`: the themes, `colors.toml` each. `agents/skills/`: the skills.

## Build

- `make` here builds every program; `make -C calendar` builds one. The
  library rebuilds itself when its sources change.
- Build with no warnings: fix any you cause.

## See what you changed

- A panel or any X program: `sxn-agent look panel -- calendar/sxn-calendar
  --today 2026-12-24` draws it on a screen of its own (Xvfb) and prints the
  PNG's path; read the image. `--keys "j j Return"` types into it, `--point
  X,Y` rests the pointer on the window (for hovers and tooltips), `--scale
  1.5` draws it as on the Mac's Retina screen, `--theme <name>` in another
  theme. It works in the agents' sandbox, which has no display.
- Panels act on the real machine (wifi, sound, Bluetooth, the power
  modes): look at them with `--demo` (`network/sxn-network --demo`), which
  invents devices; without it only open them. The calendar takes `--today
  YYYY-MM-DD`.
- A program that saves settings or a cache: run it with
  `XDG_CONFIG_HOME`, `XDG_STATE_HOME` and `XDG_CACHE_HOME` pointing into a
  scratch folder, so the user's aren't touched.
- An app made from the make-app template: `sxn-agent look app -- ./app`.
- Check a calculation against known values (a date's result, a sum) before
  drawing it; the picture won't show an off-by-one day.

## Rules

- C: C99, tabs, the style of the file you're in. Sizes and colours come from
  the library and `config.h`, not numbers in the drawing code. Glyphs are
  Nerd Font escapes (`"\U000f0928"`), never literal characters.
- Bash: `#!/bin/bash`, `[[ ]]` and `(( ))`, two-space indents.
- React to events (X properties, inotify, D-Bus signals, GLib's main loop),
  don't poll; a timer is the last resort.
- Nothing personal goes in the repository: no home paths (write
  `$HOME`, or a template), user or host names, addresses, network names, or
  screenshots showing them. It is public.
- Don't download code or install packages unless the user asks.
- Don't edit a script the running session executes (`session/sxn-dwm-session`,
  `session/sxn-dwl-startup`) in place: write the new one beside it and move
  it over.
- Commit only when the user asks, and never push unless asked. When
  something lands, add an entry to `docs/CHANGELOG.md` (newest first) and
  keep `CLAUDE.md` and this file true.
- Name things for what they are, in plain words, in code, comments and what
  the user reads. Scionux follows no other distribution: name none.
