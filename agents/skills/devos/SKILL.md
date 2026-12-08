---
name: devos
description: >
  REQUIRED for customizing a DevOS desktop: the "suckless Omarchy" session on dwm and X11, with its own
  top bar, dock, menus, panels, notifications, lock screen and Mission Control, all in one folder of C and
  bash. Triggers: dwm, keybindings, hotkeys, window rules, gaps, borders, layouts, workspaces, the bar,
  the dock and its pins, the app grid, menus, panels, notifications, themes, backgrounds, fonts, terminal,
  default apps (browser, editor), installing software, night light, idle and lock, screenshots, screen
  recording, gestures, the agents panel, and any devos-* command. Making a new theme, bar plugin, app or
  game follows devos-make-theme, devos-make-bar-plugin, devos-make-app or devos-make-game instead, and a
  crash follows devos-diagnose-crash.
---

# DevOS

DevOS is an Arch desktop for Macs. Its dwm session follows Omarchy's look and
behaviour without Omarchy's Hyprland and Quickshell: dwm 6.8 on X11, with small
C programs (cairo and pango) for the bar, dock, menus, panels, notifications,
OSD, lock screen, polkit dialog, pickers and Mission Control, and bash scripts
gluing them to the system. Most of what Omarchy keeps in `~/.config` lives here
in the DevOS folder itself, as source that is rebuilt.

## Find the DevOS folder

Everything below is relative to it. The session puts its `session/` folder
first on `PATH`, so:

```bash
devos=$(dirname "$(dirname "$(realpath "$(command -v devos-theme)")")")
cat "$devos/README.md"     # the map: every program, key and file, and how to build
cat "$devos/CLAUDE.md"     # the rules for changing it, and why things are as they are
```

Read `README.md` before changing anything, and `CLAUDE.md` before changing code
in the folder: it is a git repository with rules of its own (dwm's `dwm.c` stays
upstream's, long-running code waits on events and never polls, scripts are bash
with `[[ ]]`, nothing personal goes in the repository). Commit only when the user
asks.

## Topic guides

Read the matching guide before starting:

- [`keys.md`](keys.md) - keybindings, window rules, gaps, borders, layouts, workspaces, gestures
- [`desktop.md`](desktop.md) - the bar, dock and app grid, menus, panels, notifications, OSD, lock and idle, Mission Control
- [`theming.md`](theming.md) - switching and tweaking themes, backgrounds, fonts, the terminal's look
- [`apps.md`](apps.md) - default apps, desktop entries, installing software, the coding agents
- [`testing.md`](testing.md) - seeing a change before the user does: the look tools and a nested session in Xephyr

Making something new has a skill of its own: `devos-make-theme`,
`devos-make-bar-plugin`, `devos-make-app` and `devos-make-game`. A crash is
`devos-diagnose-crash`.

## Safety rules

- **Xfce is the user's daily session and stays untouched.** DevOS is a second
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
  otherwise `pkexec` (DevOS's own polkit dialog asks). Never put a password in a
  command.

## How a change takes effect

| Changed | Takes effect |
| --- | --- |
| `wm/dwm/config.h` (keys, rules, gaps) | `make -C "$devos/dwm"`, then the user logs out and back in |
| a program's `config.h` or source (`bar/`, `dock/`, `menu/`…) | `make -C "$devos/<program>"`, then log out and in (or restart that one program, below) |
| a script in `session/` | the next time it runs; the bar's status: `devos-dwm-bar reload` |
| a bar plugin (`~/.config/devos/bar/plugins/`) | `devos-dwm-bar reload` |
| the theme | `devos-theme set <name>`, at once everywhere |
| the dock's pins (`~/.config/devos/dock/pins`) | at once |
| a desktop entry in `~/.local/share/applications` | at once, in the app grid |

`make` at the top of the folder builds dwm and every program. A rebuilt dwm only
runs after a new login: say so rather than killing it, which ends the session and
every window in it. One of the session's own programs can be restarted on its own
(say so first: its window goes away a moment) by ending it and starting it again
the way `session/devos-dwm-session` does, for example `devos-dwm-dock`. The
session's log is `~/.local/state/devos/dwm.log`.

## Where things live

```text
$devos/wm/dwm/config.h        dwm: keys, rules, gaps, layouts, and the hooks that tell the bar and dock
$devos/<program>/config.h     each program's settings: bar/, dock/, menu/, notify/, osd/, lock/, mission/…
$devos/session/               the scripts on PATH (devos-*), and devos-dwm-session, the login itself
$devos/themes/<name>/         the stock themes (colors.toml, preview.png)
$devos/themed/*.tpl           what a theme renders into (Alacritty's colours, dmenu's, dunst's…)
~/.config/devos/themes/       the user's own themes, which win over stock ones of the same name
~/.config/devos/bar/plugins/  the user's own bar plugins
~/.config/devos/dock/         the dock's pins and when it shows
~/.config/devos/agent         the default coding agent
~/.local/state/devos/         what the session remembers: the theme, workspaces, the log
~/.local/state/omarchy/current/theme   a link to the current theme, where Omarchy's apps look
```

## Commands

Each `session/devos-*` script says what it does and how to call it in its first
lines: `head -20 "$devos/session/devos-theme"`. The ones a customization uses most:

```text
devos-theme [menu|set <name>|list|current]       themes
devos-background [menu|list|current|set <file>]  wallpapers
devos-dwm-menu [id]                              Omarchy's menu (Super + Escape at system)
devos-dwm-toggle [menu|nightlight|idle|silence]  the toggles beside the clock
devos-dwm-capture [menu|screenshot|record|…]     screenshots, recordings, the colour picker
devos-panel <audio|network|bluetooth|power|calendar|agents>
devos-notify [dismiss|history|quiet …]           notifications
devos-agent [launch|default|make|look|skills]    the default coding agent
devos-dwm-bar reload                             the bar reads its plugins again
devos-ui menu|ask|term                           a menu, a question, a terminal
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
