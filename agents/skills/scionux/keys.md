# Keys, windows and workspaces

All of dwm's behaviour is in one file, `$scionux/wm/dwm/config.h` (`$scionux/dwm/config.h`
is a link to it). dwm's own `dwm.c` stays upstream's and is never edited: anything
dwm doesn't do is added in `config.h`, the way the file already does it (a
function there, or a hook `setuphooks()` installs over dwm's event handlers).

After any change:

```bash
make -C "$scionux/dwm"        # must build without errors or warnings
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
{ MODKEY|CTRL,               XK_v,                     spawn,            SHCMD("sxn-dwm-clipboard history") },
```

- `MODKEY` is Super (the Command key on the Mac keyboard), and `SHIFT`, `CTRL`
  and `ALT` are shorthands defined above the table.
- A command is a `static const char *name[] = { "prog", "arg", NULL };` beside
  the others (above `keys[]`), or `SHCMD("a shell line")`. Commands in
  `$scionux/session` are on `PATH`.
- Key names are X keysyms: `XK_` and the name `xev` or
  `/usr/include/X11/keysymdef.h` gives; media keys are `XF86XK_*`.
- Follow the planes: Super for the everyday (apps, windows), Super + Shift
  for apps and moving, Super + Ctrl for system things and toggles, Super + Alt
  for variants.
- Workspace keys come from `TAGKEYS(XK_1, 0)` and the rest: Super + number views,
  with Shift it moves the window and follows.
- `tools/hotkeys-pdf` redraws `docs/hotkeys.pdf`, the printable map of every key,
  and writes `docs/hotkeys.tsv`, the list Super + K shows by category (`tools/hotkeys-pdf
  dwl` for dwl's; a new action needs a line in its `CATEGORIES` and a sentence or two in its `ABOUT`, or it says so); run it after changing keys, and update `docs/guide.md`'s tables if the change
  is one they list.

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
- Border colours follow the theme (`sxn-theme` renders `dwm-colors`; dwm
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

## Rearranging tiled windows

"Rearranging" in `config.h`, in both sessions. Super + Shift + an arrow trades
the focused window's place with the one on that side (`movetiled()`; in the
scrolling layout it moves the column, or the window in it); in zones an empty
zone there takes it. Super + left drag on a tiled window marks the place it
would take and puts it there when let go (dwm's `dragtiled()`, dwl's
`movedrag()`; `dropat()` decides the place, `dropin()` does it, `drophint()`
draws the mark). Super + Alt + left drag lifts a tiled window out to float.
`edgescroll` and `edgems` are how near the screen's side, and how long, a
window is held for the scrolling layout to slide on.

## Title bars

A floating window on screen (every window in the floating layout) has a title
bar above it, drawn by dwm's `config.h` (`placetitle()`, `drawtitle()`): the
app's icon on the left, then minimize, maximize (restore once maximized), tile
(back into the layout; not in the floating layout) and close. A drag on the
rest moves the window, a double click maximizes it or puts it back; Super +
left drag moves it too (`movewindow`, in place of dwm's `movemouse`; on a
tiled window it rearranges, below).
**Super + D** turns the title bars off and on (`toggletitles`), kept in
`~/.local/state/scionux/titlebars` for the next login.

The look: the bar a shade lighter than the theme's background (toward its
muted grey), a thin grey outline round bar and window, no line between them,
thin glyphs; no accent colour. The icon is the dock's: the dock puts each
window's icon, in its style, on the window as `_SXN_ICON`, and a silhouette
is drawn in the text colour as the dock draws it; without the dock, or for a
window it doesn't match to a desktop file, the window's own `_NET_WM_ICON`.

Tiled and fullscreen windows have none, and neither do windows that ask for
no decorations through `_MOTIF_WM_HINTS` and aren't terminals (`terminals[]`:
they ask it but draw none on X11), the instances in `untitled[]` (the console,
quick answers), the dashboard, and windows covering their monitor. Sizes
follow the text size (`titleh`, 30 at 12), colours the theme. A window getting
a bar moves down so the bar clears dwm's; a drag keeps it there. While a
window has a bar it has no border of its own: it lends it to the bar's frame
(an override-redirect window of class `sxn-titlebar` stacked right below it,
the outline its border), and gets it back when it is tiled again.

## Layouts

`layouts[]`, cycled with Super + L in that order: dwindle (the one every
workspace starts in),
dwm's main and stack, monocle, zones, scrolling, floating. The bar shows the glyph for each
symbol, from `layoutglyphs[]` in `$scionux/bar/config.h`: a new layout's symbol
needs a glyph there too. Each workspace keeps its own
layout (`viewtag()` and `synctaglayout()` in `config.h`), saved in
`~/.local/state/scionux/layouts` (a symbol a tag) for the next login.

Scrolling (`[S]`) stands windows in columns on a strip that runs past the
screen's edges, and the screen glides along it to the focused column
("Scrolling" in `config.h`). Each workspace keeps its own strip: columns, each
with its windows top to bottom and a width (a share of the screen: Super + R
steps a third, a half, two thirds; Super + Alt + F fills it), and how far it's
scrolled. New windows open in a column right of the focused one, half wide
(`newcolw`); the widths Super + R steps through are `colwidths[]`, the glide's
length `scrollms`. In it, Super + Left / Right go a column and Up / Down a
window in it, Home / End to the ends, Shift moves instead, Super + [ and ]
take a window into the column beside or out into its own, Super + minus /
equal size the column. The strips are dwm's memory only: they start again at
the next login. dwl has the same layout, keys and names in
`$scionux/wm/dwl/config.h` (its "Scrolling" section, `colwidths[]`,
`newcolw`, `scrollms`); change both, or say which session was changed. dwl
keeps one layout a monitor, not one a workspace.

Zones (`[#]`, dwm only) gives each workspace zones of its own to tile into,
from `~/.local/state/scionux/zones`: a line per workspace, `<tag> <tree>`, the
tag counted from 0. A tree is `L`, a zone, or a split and its two parts:
`H<n>` side by side or `V<n>` stacked, the first part n thousandths (100 to
900; 16 zones at most). Halves are `0 H500 L L`; a main area and two stacked,
what a workspace without a line uses, `0 H600 L V500 L L`. There is no editor
(Mission Control had one until 2026-12-18): write the line, then run
`$scionux/mission/sxn-mission --restore` in the dwm session, and dwm lays the
windows out again at once. Login runs it too.

## Workspaces

dwm always has nine tags. How many the bar, Mission Control and the swipes show
is the root's `_SXN_WORKSPACES` (5 to 9), which Mission Control's "+" and ✕
change and `~/.local/state/scionux/workspaces` keeps for the next login. Change it
there rather than in dwm. A workspace dragged along Mission Control's top takes
another number, those between moving up by one: in both sessions its windows and
strips go with it, and in dwm its layout and its line in the zones' file too.

## Gestures

`$scionux/session/gestures.conf`, libinput-gestures' format: `gesture swipe <dir>
<fingers> <command>`. It is read when the session starts libinput-gestures, so a
change shows at the next login. Xfce keeps its own
`~/.config/libinput-gestures.conf`: leave that one alone. Never run
`libinput-gestures -l`: it rewrites the user's autostart entry.
