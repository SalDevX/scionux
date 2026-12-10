# The desktop's own programs

Each is a small C program in its own folder of `$devos`, with its settings
(sizes, fonts, timings, what it shows) in that folder's `config.h`, commented.
Change the setting, `make -C "$devos/<folder>"`, and tell the user it shows
after they log out and back in. Their sizes and colours are the library's
(`lib/devos.h`: `DV_*`); keep new ones in step with what's beside them.

| Folder | What it is |
| --- | --- |
| `bar/` | the top bar: menu button, workspaces, clock, toggles, tray, modules |
| `dock/` | the dock and the app grid (Super + Alt + Space) |
| `menu/` | every menu (`devos-menu`, dmenu's interface) |
| `notify/` | notifications, in place of dunst |
| `osd/` | the volume and brightness display |
| `lock/` | the lock screen |
| `polkit/` | the administrator password dialog |
| `picker/` | the theme and background pickers |
| `mission/` | Mission Control (F3) |
| `media/` | what's playing: the daemon behind the bar's now-playing button and the media keys, and its card |
| `network/`, `audio/`, `bluetooth/`, `power/`, `calendar/`, `display/`, `agents/`, `elsewhen/` | the bar's panels, one program each (`--demo` shows invented devices; `elsewhen` is the world clock, its cities in `~/.config/devos/elsewhen.json`) |

## The bar

- The modules on the right and beside the clock are named in `bar/config.h`
  (`rightmodules`, `centermodules`); `session/devos-bar-status` prints what each
  shows (`module<TAB>glyph<TAB>label[<TAB>urgent]`, a line each time it changes,
  following events, never polling), and `session/devos-bar-action <module>
  <button>` is what a click does.
- **Something new on the bar is a plugin**, not a change to those files: the
  `devos-make-bar-plugin` skill. A plugin lives in
  `~/.config/devos/bar/plugins/<name>/` and needs no rebuild.
- The clock's formats, the font and sizes, the see-through background
  (`bgalpha`) and the tray drawer are in `bar/config.h`.
- What's playing shows left of the clock, drawn by the bar itself from the
  root's `_DEVOS_MEDIA`, which `devos-media daemon` writes from the MPRIS
  players. `devos-media play-pause|next|previous|select <player>` controls
  them (the media keys run these), `devos-media status` prints the players,
  and `devos-panel media` opens the card.

## The dock and the app grid

- Pins: `~/.config/devos/dock/pins`, one desktop file name a line, in order.
  Where it sits: `~/.config/devos/dock/position`, `bottom` (the default),
  `left` or `right`. Its icons' size in px: `size` beside it (24 to 64,
  default 36; drawn smaller when the dock wouldn't fit along its edge).
  Its look: `style` (`glass`, `solid`, `minimal`) and `icons` (`mono`,
  `colour`).
  The settings panel (`dock/devos-dock-settings`, Dock Settings… at the
  end of the dock's right-button menu) writes all five.
  When it shows: `~/.config/devos/dock/visibility`, one of `always`,
  `first-app` (the default: out on an empty workspace, hidden once a window is
  there) or `hidden`. The dock picks up edits to either at once. The user can
  also pin, unpin and reorder from the dock itself.
- The app grid lists the desktop entries in `~/.local/share/applications` and
  the system's; a new entry shows at once.
- Icons come from the GTK icon theme; a one-colour drawing in
  `dock/icons/<icon name>.svg` overrides one, tinted like the rest.

## Menus

- `session/devos-dwm-menu` is the system menu, as a table at the top of the
  script: `id|glyph|label|action|when`. Dotted ids nest; a row without an action
  is a submenu; `when` is a shell test that must pass for the row to show.
  Glyphs are written as escapes (`\U000f03d8`).
- Any script can ask with `devos-ui menu "Prompt…"` (options on stdin, the pick
  on stdout, exit 1 on Escape) and `devos-ui ask "Prompt…"`.

## Panels

The bar's left clicks open them; `devos-panel <name>` opens one from anywhere.
They act on the real machine: open them and look, never click a row, switch
or slider to test.

## Notifications

`notify/config.h` for sizes and timings. `devos-notify quiet on|off|toggle`
silences all but critical (the bar shows it); `devos-notify history` brings
back the last few. Any program sends one with `notify-send`.

## Lock and idle

`session/devos-dwm-session` sets the idle time (`xset s 300 300`: lock after 5
minutes) and starts xss-lock with `devos-dwm-lock`. `devos-dwm-toggle idle`
stays awake until toggled again. `devos-dwm-idle` (started by the session)
turns the idle timer off while anything plays (an uncorked sound stream or an
MPRIS player Playing, followed with `pactl subscribe` and `playerctl --follow`)
and back to 5 minutes, counted from then, when it stops. Anything new that holds the keyboard must be
added to the list `devos-dwm-lock` closes before locking, or the lock can't
start.

## Mission Control

`mission/config.h`. It starts when asked and ends when it closes; workspaces
are covered in `keys.md`. Its Layout mode (E, or Edit layout beside the
workspaces) edits the workspace's zones for dwm's zones layout: presets, split
(S), stack (V), remove (X), drag the dividers, drag windows into zones, Shift +
arrows to move the selected one; every change is dwm's at once.
