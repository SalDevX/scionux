# Themes, backgrounds and fonts

## Themes

A theme is a folder with a `colors.toml`: the stock ones in
`$scionux/themes/<name>/`, the user's own in `~/.config/scionux/themes/<name>/`
(which win over a stock one of the same name). The folder's name is the theme's
(`tea-house` shows as "Tea House").

```bash
sxn-theme list               # every theme
sxn-theme current            # the one in use
sxn-theme set <name>         # switch, everywhere at once
sxn-theme menu               # the picker (Super + Shift + Ctrl + Space)
```

Switching renders each template in `$scionux/themed/*.tpl` with the theme's
colours into `~/.local/state/scionux/theme/` (`{{ accent }}` is a colour as
written, `{{ accent_strip }}` without its `#`), points
`~/.local/state/scionux/current/theme` at the theme (where the C programs read
`colors.toml`; Folio has a link of its own), sets the root's `_SXN_THEME` so dwm and every
program recolour, and touches Alacritty's file so open terminals do too. If the
theme has a `backgrounds/` folder, its first image becomes the wallpaper.

- **Colours from the wallpaper**: `sxn-theme set wallpaper`, a theme made from
  the current picture and made again each time the wallpaper changes. Picking
  any other theme ends it. To keep one, copy
  `~/.local/state/scionux/themes/wallpaper/` to `~/.config/scionux/themes/<new-name>/`.
- **Tweak a stock theme** by copying it to `~/.config/scionux/themes/<new-name>/`
  and changing the copy, then `sxn-theme set <new-name>`. Never edit
  `$scionux/themes/` for the user's own taste: it is the project's.
- **A new theme** follows the `scionux-make-theme` skill.
- **Something new that should follow the theme**: a template in `themed/` (a
  `.tpl` named as the file it renders), read from `~/.local/state/scionux/theme/`.
  A template naming a colour a theme lacks makes `sxn-theme` complain; use the
  keys every theme has.
- `sxn-agent look theme <name>` draws a theme as a desktop and checks it
  without switching to it.

## The colours round the focused window

In the dwm session a slow loop of colours moves round it: `sxn-frame moving|still|off`.
They are the theme's `frame_colors = "#rrggbb #rrggbb ..."` (two to eight) when
its `colors.toml` has that line, else its accent, magenta, blue and cyan. The
speed and thickness are in `$scionux/frame/config.h`: rebuild with
`make -C $scionux/frame`, then `sxn-frame off` and `moving`.

## Backgrounds

```bash
sxn-background list          # the current theme's backgrounds/, /usr/share/backgrounds/scionux, ~/Pictures/Wallpapers
sxn-background set <file>    # set it, and remember it for the next login
sxn-background menu          # the picker (Super + Ctrl + Space)
```

To add wallpapers, put them in `~/Pictures/Wallpapers` (the user's Pictures
folder, as `xdg-user-dir PICTURES` says). Setting one also refreshes the lock
screen's blurred copy.

## Fonts

- The bar, dock, menus, panels and notifications each name their font in their
  `config.h` (`JetBrainsMono Nerd Font` by default), and draw glyphs
  from it: a font without Nerd Font glyphs shows empty boxes on the bar. Change
  them together, rebuild, and the user logs out and in.
- Alacritty's font is the user's own `~/.config/alacritty/alacritty.toml`, which
  Xfce shares: ask first. The session's Alacritty imports it, then the theme's
  colours, from `~/.local/state/scionux/alacritty.toml`; never write the user's file.
- `fc-list : family | sort -u` lists what's installed.

## Picom

Rounded corners, shadows, blur and fades are picom's, from
`~/.config/picom.conf`. It's shared with Xfce: ask before changing it. If its
`corner-radius` changes, the C programs' radius (`DV_RADIUS` in
`$scionux/lib/scionux.h`, 10) should change with it.
