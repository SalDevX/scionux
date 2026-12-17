---
name: scionux-make-theme
description: >
  Make a new Scionux theme from a look, mood, or inspiration: a colors.toml palette that
  dwm, the bar, dock, menus, panels, terminals and Folio all take their colours from, two to four
  wallpapers downloaded (never drawn), and a preview for the theme picker, in ~/.config/scionux/themes/<slug>/,
  checked with sxn-agent look theme and then applied. Use when asked to make, create, or design a theme or
  colour scheme. Switching to or tweaking an existing theme, backgrounds and fonts belong to the scionux skill.
  Triggers: make a theme, new theme, custom theme, color scheme, colour scheme, palette, theme inspired by.
---

# Making a Scionux theme

A theme is a folder, `~/.config/scionux/themes/<slug>/` (the slug becomes the name:
`tea-house` shows as "Tea House"), holding:

- `colors.toml`, the palette. `sxn-theme` renders every
  program's colours from it when the theme is applied (`$scionux/themed/*.tpl`:
  Alacritty, dmenu, dunst, dwm's borders…), and the C programs and Folio
  read it directly. Nothing else needs writing: a theme here has no per-app files.
- `backgrounds/`, two to four wallpapers named `1-<name>.jpg`, `2-<name>.jpg`, and
  so on, each at least 1920x1080. Applying the theme sets the first.
- `preview.png`, what the theme picker (Super + Shift + Ctrl + Space) shows for it.

**In the agents' sandbox** (`SXN_SANDBOX` is 1), `~` is the sandbox's own home, not the user's: a theme made there never reaches the desktop. Don't build it there; tell the user to start this from the agents panel's starter, `sxn-agent make theme`, which runs outside.

`$scionux` is the Scionux folder: `scionux=$(dirname "$(dirname "$(realpath "$(command -v sxn-theme)")")")`.

## 1. The palette

Ask what look or inspiration the user has in mind if they haven't said. Pick a
slug of lowercase letters, digits and dashes that no theme has yet
(`sxn-theme list`).

Copy the `colors.toml` of a stock theme of the same `mode` (dark or light) from
`$scionux/themes/` (`grep -l 'mode = "light"' "$scionux"/themes/*/colors.toml` lists
the light ones) and change its values. Some stock themes are older than the
checks in step 3 and don't pass them; yours must, whichever you started from. It must keep every key,
each a quoted `"#rrggbb"`: `mode`, `accent`, `selection`, `muted`, `background`,
`dark_background`, `darker_background`, `lighter_background`, `foreground`,
`dark_foreground`, `light_foreground`, `bright_foreground`, `red`, `yellow`,
`orange`, `green`, `cyan`, `blue`, `magenta`, `brown`, and `bright_` versions of red
through magenta. Keep text readable: `foreground` on `background` at 7:1 contrast
or more, `accent` and the colours at 3:1 or more.

How the desktop uses them, so the palette is chosen for its job:

- `background` fills panels, menus and cards (the bar itself is see-through over the wallpaper); `foreground` is all text.
- `accent` is the focused window's border, the workspace in view, cursors, rings and selections.
- `muted` is dim text and empty workspaces; `selection` a selected line's fill.
- `red` is urgent: an urgent bar icon, a wrong password, a critical notification.

## 2. The wallpapers

Download photographs or artwork. Never draw them with ImageMagick or code:
generated scenes come out as blurry blobs. Wallhaven's API searches by short tag
and needs no key; `categories=100` keeps to general images, `+` joins words.
There's no jq here, so Python reads the answer:

```bash
mkdir -p /tmp/candidates && cd /tmp/candidates
for q in lantern+night misty+temple paper+lantern; do
  curl -s "https://wallhaven.cc/api/v1/search?q=$q&categories=100&purity=100&atleast=1920x1080&ratios=landscape&sorting=relevance" \
    | python3 -c 'import json, sys; [print(d["path"]) for d in json.load(sys.stdin)["data"][:4]]'
done | while read -r url; do curl -sLO "$url"; done
```

Use one or two words per query, and change them until the results fit. Then look
at all of them at once, each file's name under it, and pick by eye:

```bash
magick montage -font "$(fc-match -f '%{file}' sans)" -label '%f' /tmp/candidates/* \
  -resize 480x270^ -gravity center -extent 480x270 -geometry +4+4 -tile 4x -depth 8 -quality 85 /tmp/candidates.jpg
```

Open `/tmp/candidates.jpg` and look at it. Copy the two to four that fit the
theme's mood and colours into `backgrounds/` as `1-<name>.jpg`, `2-<name>.jpg`,
and so on; then delete `/tmp/candidates*`. The bar is see-through over the
wallpaper, so its top edge should be calm enough for the bar's text to read on.

## 3. Look at it

```bash
sxn-agent look theme <slug> --out ~/.config/scionux/themes/<slug>/preview.png
```

draws the theme as a desktop (its first background, the bar, a terminal and a
window in its colours) without applying it, checks the palette's keys and
contrast and the backgrounds' size and brightness, and prints the problems.
Open the image, fix every problem it lists and any colour that clashes with the
wallpaper, and run it again until it's clean. Its last picture stays as the
theme's `preview.png`.

## 4. Switch to it

```bash
sxn-theme set <slug>
```

Everything recolours at once (open terminals too). Tell the user the theme's
name, that it's in the theme picker (Super + Shift + Ctrl + Space), and where
its folder is.
