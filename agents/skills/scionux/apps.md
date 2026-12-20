# Apps

## Default apps

The apps the keys open are commands near the top of `keys[]` in
`$scionux/wm/dwm/config.h`:

| Command | Opens | Key |
| --- | --- | --- |
| `termcmd` | a terminal: `sxn-ui term`, Alacritty | Super + Return |
| `browsercmd`, `privatecmd` | Brave, and a private window | Super + Shift + B (+ Alt) |
| `filescmd` | Folio, the file manager (`sxn-files`) | Super + Shift + F |
| `editorcmd` | Neovim in a terminal | Super + Shift + N |
| `calccmd` | qalc in a terminal | Super + Shift + Q |

To change one, change its command there (keeping the `NULL` at the end), rebuild
dwm (`make -C "$scionux/dwm"`) and have the user log out and in. The dock's pins
are separate: see `desktop.md`. Other programs pick the browser through
`xdg-settings get default-web-browser`, which is the user's choice and Xfce's
too: ask before changing it.

`sxn-ui term [class] [command…]` opens a terminal with its own window class;
the dock tells terminals apart by class (`sxn-terminal`, `sxn-agent`,
`sxn-calc`), so give a new kind of terminal window a class of its own.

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
`Terminal=true` opens it in a Scionux terminal. `Icon` is an icon theme name or an
absolute path to an SVG or PNG. Don't edit the entries `sxn-dock` writes
for Scionux's own apps: it writes them again at each login.

## Web apps

`sxn-webapp install <name> <url> [icon]` makes a site an app
(Install › Web App in the system menu asks instead):
`sxn-webapp-<slug>.desktop` in `~/.local/share/applications`, opening the
default Chromium-based browser's `--app` window in the user's own profile. Its
`StartupWMClass` is the instance Chromium gives that window on X11
(`sxn-webapp class <url>`), so the dock matches it. The icon is an image URL,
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

- `sxn-agent default [name]` prints or sets the default agent (Super + Shift +
  Ctrl + A opens it, Super + `` ` `` drops it down as a console); `sxn-agent
  pick` chooses from the installed ones.
- The agents `sxn-agent` starts (that key, the console, the agents panel's
  terminal buttons) run in a sandbox, `sxn-agent sandbox`: the folder they
  start in is writable, the rest of home is out of sight, and their home is
  their own (`~/.local/share/scionux/agent-home`, where they sign in once).
  The make starters and an agent typed in a terminal run outside;
  `sxn-agent run --host` starts one outside. `~/.config/scionux/agent-sandbox`
  takes `ro <path>` and `rw <path>` lines to let more in, or `off`.
- The agents panel (the bar's robot) shows every subscription's limits,
  and the models `sxn-models` runs, here and on Colab, with buttons that
  start and stop them; `sxn-agent model <name>` opens OpenCode on one
  (`colab:<name>` for one of this machine's models on Colab), and
  `sxn-agent default model:<name>` makes that the default agent. The gear
  on its Colab line opens the Colab panel (`sxn-panel colab`): the GPU,
  the models, Whisper, and how long an unused machine runs before it's
  released.
  `sxn-agent-account` handles several accounts per agent, switching between
  them. Never run its `use`, `add` or `remove` on the user's behalf without
  being asked: a switch moves logins.
- `sxn-agent skills` links Scionux's skills (this one among them) into every
  agent's skills folder; the session does it at login. `sxn-agent
  instructions` links one `~/.agents/AGENTS.md` into every agent's global
  instructions, moving files the user wrote: only when they ask.
- `sxn-models` serves local models (llama.cpp and whisper.cpp) for the dwl
  session and dictation. `sxn-models remote start` runs them on a Google
  Colab GPU instead, behind the same ports; it spends the user's Colab
  compute units until `sxn-models remote stop` (or until it has gone unused
  for `sxn-models remote idle` minutes, 30 by default; a machine a failed
  release left is given back at the next login), so start it only
  when asked. `sxn-models remote usage` shows the units left, and costs
  nothing.
