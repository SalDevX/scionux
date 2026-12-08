# Themes, backgrounds and fonts

## Themes

A theme is a folder with a `colors.toml` in Omarchy's format: the stock ones in
`$devos/themes/<name>/`, the user's own in `~/.config/devos/themes/<name>/`
(which win over a stock one of the same name). The folder's name is the theme's
(`tea-house` shows as "Tea House").

```bash
devos-theme list               # every theme
devos-theme current            # the one in use
devos-theme set <name>         # switch, everywhere at once
devos-theme menu               # Omarchy's picker (Super + Shift + Ctrl + Space)
```

Switching renders each template in `$devos/themed/*.tpl` with the theme's
colours into `~/.local/state/devos/theme/` (`{{ accent }}` is a colour as
written, `{{ accent_strip }}` without its `#`), points
`~/.local/state/omarchy/current/theme` at the theme (where Folio and the C
programs read `colors.toml`), sets the root's `_DEVOS_THEME` so dwm and every
program recolour, and touches Alacritty's file so open terminals do too. If the
theme has a `backgrounds/` folder, its first image becomes the wallpaper.

- **Tweak a stock theme** by copying it to `~/.config/devos/themes/<new-name>/`
  and changing the copy, then `devos-theme set <new-name>`. Never edit
  `$devos/themes/` for the user's own taste: it is the project's.
- **A new theme** follows the `devos-make-theme` skill.
- **Something new that should follow the theme**: a template in `themed/` (a
  `.tpl` named as the file it renders), read from `~/.local/state/devos/theme/`.
  A template naming a colour a theme lacks makes `devos-theme` complain; use the
  keys every theme has.
- `devos-agent look theme <name>` draws a theme as a desktop and checks it
  without switching to it.

## Backgrounds

```bash
devos-background list          # the current theme's backgrounds/, /usr/share/backgrounds/devos, ~/Pictures/Wallpapers
devos-background set <file>    # set it, and remember it for the next login
devos-background menu          # the picker (Super + Ctrl + Space)
```

To add wallpapers, put them in `~/Pictures/Wallpapers` (the user's Pictures
folder, as `xdg-user-dir PICTURES` says). Setting one also refreshes the lock
screen's blurred copy.

## Fonts

- The bar, dock, menus, panels and notifications each name their font in their
  `config.h` (`JetBrainsMono Nerd Font` by default, Omarchy's), and draw glyphs
  from it: a font without Nerd Font glyphs shows empty boxes on the bar. Change
  them together, rebuild, and the user logs out and in.
- Alacritty's font is the user's own `~/.config/alacritty/alacritty.toml`, which
  Xfce shares: ask first. The session's Alacritty imports it, then the theme's
  colours, from `~/.local/state/devos/alacritty.toml`; never write the user's file.
- `fc-list : family | sort -u` lists what's installed.

## Picom

Rounded corners, shadows, blur and fades are picom's, from
`~/.config/picom.conf`. It's shared with Xfce: ask before changing it. If its
`corner-radius` changes, the C programs' radius (`DV_RADIUS` in
`$devos/lib/devos.h`, 10) should change with it.
