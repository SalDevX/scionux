# Apps

## Default apps

The apps the keys open are commands near the top of `keys[]` in
`$devos/wm/dwm/config.h`:

| Command | Opens | Key |
| --- | --- | --- |
| `termcmd` | a terminal: `devos-ui term`, Alacritty | Super + Return |
| `browsercmd`, `privatecmd` | Brave, and a private window | Super + Shift + B (+ Alt) |
| `filescmd` | Folio, Omarchy's file manager (`devos-files`) | Super + Shift + F |
| `editorcmd` | Neovim in a terminal | Super + Shift + N |
| `calccmd` | qalc in a terminal | Super + Shift + Q |

To change one, change its command there (keeping the `NULL` at the end), rebuild
dwm (`make -C "$devos/dwm"`) and have the user log out and in. The dock's pins
are separate: see `desktop.md`. Other programs pick the browser through
`xdg-settings get default-web-browser`, which is the user's choice and Xfce's
too: ask before changing it.

`devos-ui term [class] [command…]` opens a terminal with its own window class;
the dock tells terminals apart by class (`devos-terminal`, `devos-agent`,
`devos-calc`), so give a new kind of terminal window a class of its own.

## Desktop entries

The app grid and the dock list `.desktop` files. A new app gets one in
`~/.local/share/applications/<name>.desktop`:

```ini
[Desktop Entry]
Type=Application
Name=Tally
Comment=Count things
Exec=tally
Icon=accessories-calculator
Terminal=false
Categories=Utility;
StartupWMClass=tally
```

It shows in the grid at once. `StartupWMClass` must be the window's class
(`xprop WM_CLASS`) for the dock to match the running window to its icon;
`Terminal=true` opens it in a devos terminal. `Icon` is an icon theme name or an
absolute path to an SVG or PNG. Don't edit the entries `devos-dwm-dock` writes
for DevOS's own apps: it writes them again at each login.

## Web apps

`devos-webapp install <name> <url> [icon]` makes a site an app (Omarchy's
`omarchy-webapp-install`; Install › Web App in Omarchy's menu asks instead):
`devos-webapp-<slug>.desktop` in `~/.local/share/applications`, opening the
default Chromium-based browser's `--app` window in the user's own profile. Its
`StartupWMClass` is the instance Chromium gives that window on X11
(`devos-webapp class <url>`), so the dock matches it. The icon is an image URL,
a file or an icon name; left out, the site's own is downloaded. `remove`, `list`
and `launch <url>` do the rest.

## Installing software

Arch's repositories through pacman, the AUR through yay, both in a terminal
where the user can type their password:

```bash
sudo pacman -S <package>       # or: yay -S <package>
```

Search first (`pacman -Ss`, `yay -Ss`), and say which package you're about to
install and from where before installing it. Don't install anything the user
didn't ask for; ask before an AUR package, which runs its maintainer's build
script. Flatpak is there too, for apps that are only there.

## Coding agents

- `devos-agent default [name]` prints or sets the default agent (Super + Shift +
  Ctrl + A opens it, Super + `` ` `` drops it down as a console); `devos-agent
  pick` chooses from the installed ones.
- The agents panel (the bar's robot) shows every subscription's limits;
  `devos-agent-account` handles several accounts per agent, switching between
  them. Never run its `use`, `add` or `remove` on the user's behalf without
  being asked: a switch moves logins.
- `devos-agent skills` links DevOS's skills (this one among them) into every
  agent's skills folder; the session does it at login. `devos-agent
  instructions` links one `~/.agents/AGENTS.md` into every agent's global
  instructions, moving files the user wrote: only when they ask.
- `devos-models` serves local models (llama.cpp and whisper.cpp) for the dwl
  session and dictation.
