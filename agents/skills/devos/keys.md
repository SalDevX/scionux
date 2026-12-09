# Keys, windows and workspaces

All of dwm's behaviour is in one file, `$devos/wm/dwm/config.h` (`$devos/dwm/config.h`
is a link to it). dwm's own `dwm.c` stays upstream's and is never edited: anything
dwm doesn't do is added in `config.h`, the way the file already does it (a
function there, or a hook `setuphooks()` installs over dwm's event handlers).

After any change:

```bash
make -C "$devos/dwm"        # must build without errors or warnings
```

then tell the user to log out and back in: the running dwm keeps the old build
until then. Ctrl + Alt + Backspace quits dwm at once, ending the session and
every window in it; never run it for them.

## Keybindings

`keys[]` in `config.h`, grouped under comments (Menus, Apps, AI, clipboard…).
Read the whole table before adding one, and search it for the key first: dwm
runs every entry that matches a key, so a duplicate does both things at once.

```c
/* modifier                  key                       function          argument */
{ MODKEY|SHIFT,              XK_f,                     spawn,            {.v = filescmd} },
{ MODKEY|CTRL,               XK_v,                     spawn,            SHCMD("devos-dwm-clipboard history") },
```

- `MODKEY` is Super (the Command key on the Mac keyboard), and `SHIFT`, `CTRL`
  and `ALT` are shorthands defined above the table.
- A command is a `static const char *name[] = { "prog", "arg", NULL };` beside
  the others (above `keys[]`), or `SHCMD("a shell line")`. Commands in
  `$devos/session` are on `PATH`.
- Key names are X keysyms: `XK_` and the name `xev` or
  `/usr/include/X11/keysymdef.h` gives; media keys are `XF86XK_*`.
- Follow Omarchy's planes: Super for the everyday (apps, windows), Super + Shift
  for apps and moving, Super + Ctrl for system things and toggles, Super + Alt
  for variants. Omarchy's own bindings, for reference:
  `~/dev/omarchy/default/hypr/bindings/` when that clone is there.
- Workspace keys come from `TAGKEYS(XK_1, 0)` and the rest: Super + number views,
  with Shift it moves the window and follows.
- `tools/hotkeys-pdf` redraws `docs/hotkeys.pdf`, the printable map of every key;
  run it after changing keys, and update README's table if the change is one it
  lists.

Programs that hold the keyboard while open (the app grid, menus, panels, the
notification keyboard mode) get dwm's keys themselves while open, so a key they
must answer (as the app grid answers Super + Space) is handled in that program
too.

## Window rules

`rules[]`: a window matched by class, instance or title opens floating, on given
tags, or on a monitor. Find a window's class and instance with
`xprop WM_CLASS` (the first string is the instance, the second the class), run
in a terminal and then clicking the window.

```c
/* class      instance          title       tags mask     isfloating   monitor */
{ "Pavucontrol", NULL,          NULL,       0,            1,           -1 },
```

## Look

- `borderpx` (2), `gappx` (10: around the screen and between windows; Super +
  Shift + Backspace turns gaps off and on) and `mfact` (the main area's share).
- Border colours follow the theme (`devos-theme` renders `dwm-colors`; dwm
  recolours when the theme changes): change the theme, not `config.h`.
- Rounded corners, shadows and fades are picom's, from the user's own
  `~/.config/picom.conf`, which Xfce shares: ask before changing it.
- `barheight` (26) must match `bar/config.h`'s, or windows go under the bar.

## Resizing with the pointer

dwm's own `resizemouse()` only moves the bottom right corner; `config.h`
replaces it (`resizeedge`, `dragedges`). Super + right drag takes the edge or
corner nearest the pointer. A plain drag within `bordergrab` (8) px outside a
floating window's edge takes that edge, or the corner within `cornergrab` (24)
px of one: twelve input-only windows around each floating window catch it
(`synchandles()`, run after every event). In the gap between dwindle's or
tile's main window and the rest, a drag moves that split (mfact). Other tiled
edges belong to the layout and do nothing.

## Layouts

`layouts[]`, cycled with Super + L in that order: dwindle (Omarchy's tiling,
and the one every workspace starts in),
dwm's main and stack, monocle, zones, floating. The bar shows the glyph for each
symbol, from `layoutglyphs[]` in `$devos/bar/config.h`: a new layout's symbol
needs a glyph there too. Mission Control picks a layout by its place in
`layouts[]` (`builtins[]` and `zoneslayout` in `$devos/mission/config.h`):
keep the two in step when the order changes. Each workspace keeps its own
layout (`viewtag()` and `synctaglayout()` in `config.h`), saved in
`~/.local/state/devos/layouts` (a symbol a tag) for the next login.

Zones (`[#]`) is a layout the user draws: Mission Control's Layout mode (E, or
Edit layout) gives each workspace its own zones, from presets (`presets[]` in
`mission/config.h`) or by splitting, removing and resizing, and drags windows
into them. They are kept in `~/.local/state/devos/zones` (`<tag> <tree>` a
line) and changed from Mission Control, not by hand: a new preset goes in
`presets[]`.

## Workspaces

dwm always has nine tags. How many the bar, Mission Control and the swipes show
is the root's `_DEVOS_WORKSPACES` (5 to 9), which Mission Control's "+" and ✕
change and `~/.local/state/devos/workspaces` keeps for the next login. Change it
there rather than in dwm.

## Gestures

`$devos/session/gestures.conf`, libinput-gestures' format: `gesture swipe <dir>
<fingers> <command>`. It is read when the session starts libinput-gestures, so a
change shows at the next login. Xfce keeps its own
`~/.config/libinput-gestures.conf`: leave that one alone. Never run
`libinput-gestures -l`: it rewrites the user's autostart entry.
