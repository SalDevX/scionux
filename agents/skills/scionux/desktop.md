# The desktop's own programs

Each is a small C program in its own folder of `$scionux`, with its settings
(sizes, fonts, timings, what it shows) in that folder's `config.h`, commented.
Change the setting, `make -C "$scionux/<folder>"`, and tell the user it shows
after they log out and back in. Their sizes and colours are the library's
(`lib/scionux.h`: `DV_*`); keep new ones in step with what's beside them.

| Folder | What it is |
| --- | --- |
| `bar/` | the top bar: menu button, workspaces, clock, toggles, tray, modules |
| `dock/` | the dock and the app grid (F4, or Super + Alt + Space) |
| `menu/` | every menu (`sxn-menu`, dmenu's interface) |
| `notify/` | notifications, in place of dunst |
| `osd/` | the volume and brightness display |
| `lock/` | the lock screen |
| `polkit/` | the administrator password dialog |
| `picker/` | the theme and background pickers |
| `mission/` | Mission Control (F3) |
| `media/` | what's playing: the daemon behind the bar's now-playing button and the media keys, and its card |
| `network/`, `audio/`, `bluetooth/`, `power/`, `calendar/`, `display/`, `agents/`, `elsewhen/` | the bar's panels, one program each (`--demo` shows invented devices; `elsewhen` is the world clock, its cities in `~/.config/scionux/elsewhen.json`) |
| `moon/` | Moon, an app (C++): the Moon's orbit, how it looks from here and Jupiter's moons, at any time; the calendar's moon opens it |

## The bar

- The modules on the right and beside the clock are named in `bar/config.h`
  (`rightmodules`, `centermodules`); `session/sxn-bar-status` prints what each
  shows (`module<TAB>glyph<TAB>label[<TAB>urgent]`, a line each time it changes,
  following events, never polling), and `session/sxn-bar-action <module>
  <button>` is what a click does.
- **Something new on the bar is a plugin**, not a change to those files: the
  `scionux-make-bar-plugin` skill. A plugin lives in
  `~/.config/scionux/bar/plugins/<name>/` and needs no rebuild.
- The clock's formats, the font and sizes and the tray drawer are in
  `bar/config.h`. The bar's look is the user's, not config.h's: Appearance's
  Bar section (`sxn-appearance panel bar`, or a right click on an empty part of the bar) writes
  `style` (auto, glass, blur, solid, minimal), `corners` (square, round), `text`
  (auto, light, dark), `opacity` (10 to 100, Glass's and Blur's) and `blur`
  (1 to 20, how wide Blur's is) in
  `~/.config/scionux/bar/`, and the bar follows them at once. The bar draws
  its own corners; picom's `rounded-corners-exclude` must keep listing
  `class_g = 'sxn-bar'`, or picom rounds it whatever the setting. Auto, the default, reads the wallpaper behind the
  bar whenever it changes and keeps the text readable on it (the theme's
  text with no backdrop, else dark text, else the least backdrop): if the bar
  is hard to read, check that the style is Auto before changing anything.
- What's playing shows left of the clock, drawn by the bar itself from the
  root's `_SXN_MEDIA`, which `sxn-media daemon` writes from the MPRIS
  players. `sxn-media play-pause|next|previous|select <player>` controls
  them (the media keys run these), `sxn-media status` prints the players,
  and `sxn-panel media` opens the card.

## The dock and the app grid

- Pins: `~/.config/scionux/dock/pins`, one desktop file name a line, in order.
  Where it sits: `~/.config/scionux/dock/position`, `bottom` (the default),
  `left` or `right`. Its icons' size in px: `size` beside it (24 to 64,
  default 36; drawn smaller when the dock wouldn't fit along its edge).
  Its look: `style` (`glass`, `frosted`: what is behind it blurred,
  `solid`, `minimal`), `opacity` (Glass's and Frosted's, 5 to 100, default
  35), `blur` (Frosted's, 1 to 20, default 12), `corners` (0 to 100, square
  to a pill), `outline` (`off`, `light`, `line`, `accent`), `outline-width` (1 to
  6), `outline-strength` (5 to 100), `shape` (`island`, `attached`, `full`),
  `padding` (0 to 20), `spacing` (0 to 32), `gap` (from the edge, 0 to 40),
  `magnify` (0 to 40; a missing file is the default), `icons` (`mono`, `theme`:
  every icon repainted in the theme's colours, `colour`) and `tint`
  (`#rrggbb`, the colour `mono` and `theme` icons are drawn in, or `auto`,
  the theme's; made lighter or darker where it couldn't be read).
  Appearance's Dock section (`sxn-appearance panel dock`, or Dock Settings… at
  the end of the dock's right-button menu) writes them all, and picks the tint from the
  wallpaper.
  When it shows: `~/.config/scionux/dock/visibility`, one of `always`,
  `first-app` (the default: out on an empty workspace, hidden once a window is
  there) or `hidden`. The dock picks up edits to either at once. The user can
  also pin, unpin and reorder from the dock itself.
- The app grid lists the desktop entries in `~/.local/share/applications` and
  the system's; a new entry shows at once.
- Icons come from the GTK icon theme; a one-colour drawing in
  `dock/icons/<icon name>.svg` overrides one, tinted like the rest.

## Menus

- `session/sxn-dwm-menu` is the system menu, as a table at the top of the
  script: `id|glyph|label|action|when`. Dotted ids nest; a row without an action
  is a submenu; `when` is a shell test that must pass for the row to show.
  Glyphs are written as escapes (`\U000f03d8`).
- Any script can ask with `sxn-ui menu "Prompt…"` (options on stdin, the pick
  on stdout, exit 1 on Escape) and `sxn-ui ask "Prompt…"`.

## Panels

The bar's left clicks open them; `sxn-panel <name>` opens one from anywhere.
They act on the real machine: open them and look, never click a row, switch
or slider to test.

## Notifications

`notify/config.h` for sizes and timings. `sxn-notify quiet on|off|toggle`
silences all but critical (the bar shows it); `sxn-notify history` brings
back the last few. Any program sends one with `notify-send`.

## Lock and idle

`session/sxn-dwm-session` sets the idle time (`xset s 300 300`: lock after 5
minutes) and starts xss-lock with `sxn-dwm-lock`. `sxn-dwm-toggle idle`
stays awake until toggled again. `sxn-dwm-idle` (started by the session)
turns the idle timer off while anything plays (an uncorked sound stream or an
MPRIS player Playing, followed with `pactl subscribe` and `playerctl --follow`)
and back to 5 minutes, counted from then, when it stops. Anything new that holds the keyboard must be
added to the list `sxn-dwm-lock` closes before locking, or the lock can't
start.

## Night light

`session/sxn-nightlight`, started by both sessions: gammastep from sunset to
sunrise, as Xfce's redshift. Its settings (place, day and night temperatures,
fade) are gammastep's `~/.config/gammastep/config.ini` if there is one, else
redshift's `~/.config/redshift.conf`; a change there applies once it is turned
off and on (`sxn-nightlight off`, then `on`). The display panel has its switch;
that, `on`, `off` and `toggle` (which also notifies) keep the choice for the
next login (`~/.local/state/scionux/nightlight`).

## Mission Control

`mission/config.h`. It starts when asked and ends when it closes; workspaces
are covered in `keys.md`, with layouts and rearranging windows: it has no part
in either but trading two windows' places, when one is dropped on the other or
with Shift and an arrow. Resting the pointer on a workspace along its top (or
Ctrl and Left or Right) shows that one's windows without going there
(`peekms` is how long it rests); dragging one along the top (or Ctrl, Shift
and Left or Right) renumbers the workspaces.
