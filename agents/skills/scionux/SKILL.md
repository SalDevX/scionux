---
name: scionux
description: >
  REQUIRED for customizing a Scionux desktop: the suckless session on dwm and X11, with its own
  top bar, dock, menus, panels, notifications, lock screen and Mission Control, all in one folder of C and
  bash. Triggers: dwm, keybindings, hotkeys, window rules, gaps, borders, layouts, workspaces, the bar,
  the dock and its pins, the app grid, menus, panels, notifications, themes, backgrounds, fonts, terminal,
  default apps (browser, editor), installing software, night light, idle and lock, screenshots, screen
  recording, gestures, the agents panel, and any sxn-* command. Making a new theme, bar plugin, app or
  game follows scionux-make-theme, scionux-make-bar-plugin, scionux-make-app or scionux-make-game instead, and a
  crash follows scionux-diagnose-crash.
---

# Scionux

Scionux is an Arch desktop for Macs. Its dwm session is dwm 6.8 on X11, with small
C programs (cairo and pango) for the bar, dock, menus, panels, notifications,
OSD, lock screen, polkit dialog, pickers and Mission Control, and bash scripts
gluing them to the system. Most of what a desktop keeps in `~/.config` lives
here in the Scionux folder itself, as source that is rebuilt.

## Find the Scionux folder

Everything below is relative to it. The session puts its `session/` folder
first on `PATH`, so:

```bash
scionux=$(dirname "$(dirname "$(realpath "$(command -v sxn-theme)")")")
cat "$scionux/README.md"     # the map: every program and folder, and how to build
cat "$scionux/docs/guide.md"  # every part of the sessions: its keys, files and settings
cat "$scionux/CLAUDE.md"     # the rules for changing it, and why things are as they are
```

Read `README.md` and `docs/guide.md` before changing anything, and `CLAUDE.md`
before changing code in the folder: it is a git repository with rules of its own
(dwm's `dwm.c` stays upstream's, long-running code waits on events and never
polls, scripts are bash with `[[ ]]`, nothing personal goes in the repository).
Commit only when the user asks.

## Topic guides

Read the matching guide before starting:

- [`keys.md`](keys.md) - keybindings, window rules, gaps, borders, layouts, workspaces, gestures
- [`desktop.md`](desktop.md) - the bar, dock and app grid, menus, panels, notifications, OSD, lock and idle, Mission Control
- [`theming.md`](theming.md) - switching and tweaking themes, backgrounds, fonts, the terminal's look
- [`apps.md`](apps.md) - default apps, desktop entries, installing software, the coding agents
- [`testing.md`](testing.md) - seeing a change before the user does: the look tools and a nested session in Xephyr

Making something new has a skill of its own: `scionux-make-theme`,
`scionux-make-bar-plugin`, `scionux-make-app` and `scionux-make-game`. A crash is
`scionux-diagnose-crash`.

## Safety rules

- **In the agents' sandbox** (`SXN_SANDBOX` is 1), `~` is the sandbox's own
  home, not the user's, and nothing changed there reaches the desktop. Scionux's
  folder is read only unless it is the project you were started in (`git
  rev-parse --show-toplevel` names it): then you may change its source and
  build it, and the session picks the new build up at the next login. For
  anything else outside the project, say what you would change, and that it
  needs an agent started outside: an agent typed in a terminal, or
  `sxn-agent run --host`.
- **Xfce is the user's daily session and stays untouched.** Scionux is a second
  login beside it. Don't change Xfce's setup or shared config
  (`~/.config/picom.conf`, Alacritty's `~/.config/alacritty`, the systemd user
  manager, `~/.config/autostart`) without asking: Xfce reads them too.
- **The panels act on the real machine.** Audio, Wi-Fi, Bluetooth and power are
  not mocked. Never click a row, switch or slider in a panel to test it: a test
  click once switched the real Wi-Fi network.
- **Things that keep state write the real state**, even from a nested session:
  the lock's cached wallpaper, the pickers' thumbnails, the agents' accounts. Test
  with `HOME` and `XDG_CACHE_HOME` pointing at a scratch folder.
- **Ask before downloading code** from the internet. Packages from Arch's
  repositories are ordinary software installs (see `apps.md`).
- In the nested session, end only processes whose `/proc/<pid>/environ` holds
  `DISPLAY=:7`. Never `pkill -f` a broad pattern: one once killed the shell
  running the test, and such patterns can hit the user's real session.
- Privileged commands: `sudo` only when a terminal is there for the password;
  otherwise `pkexec` (Scionux's own polkit dialog asks). Never put a password in a
  command.

## How a change takes effect

| Changed | Takes effect |
| --- | --- |
| `wm/dwm/config.h` (keys, rules, gaps) | `make -C "$scionux/dwm"`, then the user logs out and back in |
| a program's `config.h` or source (`bar/`, `dock/`, `menu/`…) | `make -C "$scionux/<program>"`, then log out and in (or restart that one program, below) |
| a script in `session/` | the next time it runs; the bar's status: `sxn-dwm-bar reload` |
| a bar plugin (`~/.config/scionux/bar/plugins/`) | `sxn-dwm-bar reload` |
| the theme | `sxn-theme set <name>`, at once everywhere |
| the dock's pins (`~/.config/scionux/dock/pins`) | at once |
| a desktop entry in `~/.local/share/applications` | at once, in the app grid |

`make` at the top of the folder builds dwm and every program. A rebuilt dwm only
runs after a new login: say so rather than killing it, which ends the session and
every window in it. One of the session's own programs can be restarted on its own
(say so first: its window goes away a moment) by ending it and starting it again
the way `session/sxn-dwm-session` does, for example `sxn-dock`. The
session's log is `~/.local/state/scionux/dwm.log`.

## Where things live

```text
$scionux/wm/dwm/config.h        dwm: keys, rules, gaps, layouts, and the hooks that tell the bar and dock
$scionux/<program>/config.h     each program's settings: bar/, dock/, menu/, notify/, osd/, lock/, mission/…
$scionux/session/               the scripts on PATH (sxn-*), and sxn-dwm-session, the login itself
$scionux/themes/<name>/         the stock themes (colors.toml, preview.png)
$scionux/themed/*.tpl           what a theme renders into (Alacritty's colours, dmenu's, dunst's…)
~/.config/scionux/themes/       the user's own themes, which win over stock ones of the same name
~/.config/scionux/bar/plugins/  the user's own bar plugins
~/.config/scionux/dock/         the dock's pins and when it shows
~/.config/scionux/agent         the default coding agent
~/.local/state/scionux/         what the session remembers: the theme, workspaces, the log
~/.local/state/scionux/current/theme   a link to the current theme, where the C programs look
```

## Commands

Each `session/sxn-*` script says what it does and how to call it in its first
lines: `head -20 "$scionux/session/sxn-theme"`. The ones a customization uses most:

```text
sxn-theme [menu|set <name>|list|current]       themes
sxn-apptheme [dark|light|toggle|theme <name>|list|state]  ordinary apps' GTK theme, and browsers
sxn-background [menu|list|current|set <file>]  wallpapers
sxn-dwm-menu [id]                              the system menu (Super + Escape at system)
sxn-dwm-toggle [menu|nightlight|idle|silence|frame|rain|look|apps]  the toggles beside the clock
sxn-appearance [look|theme|wallpaper|titles|frame ...]  Appearance, or one of its choices (look new|classic|toggle)
sxn-rain [off|theme|green|toggle|state]        digital rain over the wallpaper (dwm)
sxn-rain under [on|off]                        the rain behind the blurred terminals too (dwm)
sxn-rain [alive|still|pattern]                 living wallpapers' moving light (dwm)
sxn-frame [moving|still|off|toggle|state]      the colours round the focused window (dwm)
sxn-blur [off|soft|deep|toggle|state]          blur behind the terminals
sxn-blur amount [1-20]                         how wide it is
sxn-nightlight [on|off|toggle|state]           the night light (gammastep, sunset to sunrise)
sxn-dwm-capture [menu|screenshot|record|…]     screenshots, recordings, the colour picker
sxn-record [none|computer|both|stop|on]        a screen recording, saved in Videos
sxn-convert [file [kind [size]]]               a picture or video as another kind (gif, mp4, png …)
sxn-cut <video> [start end]                    keeps a part of a video
sxn-download [address|setup]                   saves a page's video; setup readies the browser extension
sxn-remind [minutes [text]|list]               a reminder
sxn-panel <audio|network|bluetooth|power|calendar|agents|elsewhen>
sxn-notify [dismiss|history|quiet …]           notifications
sxn-agent [launch|default|make|look|skills]    the default coding agent
sxn-dwm-bar reload                             the bar reads its plugins again
sxn-ui menu|ask|term                           a menu, a question, a terminal
```

## Decision framework

1. A setting the user can change from the desktop (theme, wallpaper, toggles,
   dock pins, the default agent): use the command, not a file.
2. A key, rule or look in dwm: `wm/dwm/config.h`, then rebuild (`keys.md`).
3. Something a program shows or how it behaves: its `config.h` first, its source
   only when no setting covers it, following `CLAUDE.md`.
4. Something new on the bar, a new app or game, a theme: the make skills.
5. Always tell the user what changed, where, and what they have to do for it to
   take effect (usually: log out and back in).
