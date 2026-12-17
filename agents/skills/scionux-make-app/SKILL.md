---
name: scionux-make-app
description: >
  Build a new desktop app for Scionux the way Scionux's own programs are built: one small C program drawn with
  cairo and pango on libscionux (the session's shared library of panel controls, theme and drawing), one
  window on X11, driven from the keyboard, following the theme live, waiting on events instead of polling,
  tested without a display, looked at offscreen with sxn-agent look app, and installed so it shows in the
  app grid. Starts from a scaffold that is a working app. Use when asked to make, build, or scaffold an app,
  tool, utility, or GUI program for the desktop. Triggers: new app, make me an app, desktop app, GUI, C app,
  cairo, X11 window, app grid entry, launcher entry.
---

# Building a Scionux app

Scionux's own programs (the bar, dock, menus, panels, notifications, Mission
Control) are small C programs drawn with cairo and pango, each one window and one
job, on libscionux, the library they share. Build new apps the same way: they open
in milliseconds, use a few megabytes, and look like the rest of the desktop
because they draw with the same controls.

**In the agents' sandbox** (`SXN_SANDBOX` is 1), `~` is the sandbox's own home, not the user's: an app made there never reaches the desktop. Don't build it there; tell the user to start this from the agents panel's starter, `sxn-agent make app`, which runs outside.

`$scionux` is the Scionux folder:
`scionux=$(dirname "$(dirname "$(realpath "$(command -v sxn-theme)")")")`. Its
`lib/scionux.h` declares the whole library, with a comment on each function: read
it before drawing anything. The programs beside it are the reference for
anything bigger: `agents/sxn-agents.c` (a panel with rows, fields, buttons,
tooltips and a subprocess), `network/sxn-network.c` (lists, a text field,
keyboard navigation), `osd/sxn-osd.c` (the smallest whole program).

## Before writing code

Ask what the app should do if it isn't clear, and settle the one job it does.
Pick a short lowercase name (`tally`, `pomo`): it is the binary, the desktop
entry, and the window's class. Make the project in `~/Work/<name>` unless the
user says otherwise.

Start from the scaffold, never by retyping it. In the empty project folder:

```bash
"$SKILL_DIR/scaffold" <name> "<Display Name>"
```

(`SKILL_DIR` is the folder you read this file from.) It writes a working counter
app with the name filled in, a Makefile that links libscionux from `$scionux/lib`, a
README, a desktop entry and a `.gitignore`, then `git init`, builds it, runs its
checks and looks at it, and commits: it starts green. Change it into the app a
piece at a time (the state and its keys, then the drawing, then the checks),
running `make check` and looking after each piece.

## Shape

```text
<name>.c          the app: state, draw(), the X window
Makefile          make, make check, make install (SXNLIB points at $scionux/lib)
<name>.desktop    its entry in the app grid
README.md         what it does, and its shortcuts as a table
```

One file until it's past a thousand lines or so; then split the state from the
drawing (`state.c`, `draw.c`), as `network/` does.

## How the pieces split

The scaffold keeps three parts apart, and the app should too:

- **The state and what each key does** (`State`, `press()`): plain C, no X and
  no drawing. `<name> --check` drives it with keys and checks the result, so the
  behaviour is tested without a display. Add a case to `check()` for every
  behaviour the app gains.
- **`draw()`**: the whole window from the state, onto any cairo context. Nothing
  in it changes the state.
- **X**: the window, its events, the theme. It waits in `XNextEvent` and nothing
  else.

Work that takes time (a process, a large file, the network) must not stop the
window answering: run it as a child (`fork` and a pipe, or GLib's `GSubprocess`
with `dv_xwatch` to wait on X and the child at once, as `agents/` does) and
read its answer as an event.

## Scionux conventions

- **Draw with the library.** `dv_label`, `dv_button`, `dv_iconbutton`,
  `dv_field`, `dv_switch`, `dv_meter`, `dv_surface` (a list row), `dv_header`,
  `dv_separator`, `dv_tooltip`, `dv_hero` are the panels' controls at their sizes
  (`DV_RADIUS`, `DV_PADX`, `DV_GAP`, `DV_BODY`…) and in its states (`DV_HOT`
  under the pointer or keyboard cursor, `DV_CHOSEN`, `DV_FOCUS`). Use them
  instead of drawing your own, and their sizes instead of numbers of your own.
  Hit-test with `dv_in(rect, x, y)` against the rectangles you drew into.
- **Follow the theme live, all of it.** `dv_themeload` reads the current
  theme's `colors.toml`; dwm and every program learn of a change from the root
  window's `_SXN_THEME` property, which the scaffold watches. Colours come only
  from the theme (`t.bg`, `t.fg`, `t.accent`, `t.urgent`, `t.muted`,
  `t.selection`), never a hex of your own: themes are light as well as dark.
- **React to events, never poll.** No timer that wakes to check: wait on X, a
  file descriptor, inotify (`GFileMonitor`), D-Bus. An animation's frames are the
  one timer allowed, and only while it moves (see `dv_easeout`).
- **Keyboard first.** `?` shows every shortcut, `Q` and Escape quit (asking
  first when there's unsaved work), Space is the main action, arrows or `h j k
  l` move, Enter acts. The README lists the shortcuts in a table. An app you type
  into can't give bare keys away: Ctrl + Q quits, F1 shows the shortcuts.
- **The pointer works too**: hover lights a control (`DV_HOT`), a click acts. Use
  the 32-bit visual the scaffold sets up, so picom rounds and fades the window
  as it does the others.
- **Careful with data.** Never change the user's originals unless that's the
  job. Save by writing a temporary file in the same folder and `rename()`-ing it
  over the old one, keeping the old one's permissions. Ask before throwing work
  away.
- **Say what's wrong.** A missing tool, device or permission is said in the
  window, not quietly worked around.
- **Nothing personal in the code** or its README: no names, paths under a home,
  hosts or addresses. Screenshots for the README come from `look app`, with made
  up content.
- Comments say why, in full sentences. Commit messages are short and imperative.

## Look at it

Tests can't tell a cramped or clipped window from a good one, so look after
every change to `draw()`, in each of its states:

```bash
sxn-agent look app -- ./<name>
sxn-agent look app --keys "space space question" -- ./<name>
sxn-agent look app --theme catppuccin-latte --keys "space" -- ./<name>
sxn-agent look app --size 260x200 -- ./<name>
```

The scaffold's `main()` draws offscreen when `SXN_LOOK_SCREENSHOT` is set: it
presses the keys (X keysym names, or single characters) through `press()`, draws
at `SXN_LOOK_SIZE`, writes the PNG and exits, printing what it says. Keep that
working as the app grows: a state reached by keys must be reachable there.
Never run the app itself from your shell to look at it: its window opens on the
user's screen and the command never returns. Open every image and fix anything
cut off, overlapping, empty or hard to read, on a light theme as well as dark,
and at the smallest size the window allows.

## Loop

1. `make` after each change, free of warnings.
2. `make check` after each change.
3. `sxn-agent look app` in each state, dark and light, before calling it done.
4. `make install` puts the binary in `~/.local/bin` and the entry in
   `~/.local/share/applications`, where the app grid finds it at once (Super +
   Alt + Space). Run it again after every change the user should see there.

Done is the app doing its one job: `make check` green, each look checked, installed,
and the work committed (`git add -A && git commit`). Then tell the user what it
does, its shortcuts, and that it's in the app grid. A detail that two rounds of
fixing haven't settled can wait: finish, and mention it.

## C and X traps

- Anything holding the keyboard (`XGrabKeyboard`) must be added to the list
  `$scionux/session/sxn-dwm-lock` closes before locking, or the screen can't
  lock. An ordinary window, like the scaffold's, needs nothing.
- Xlib reads a 32-bit CARDINAL property back sign-extended into a `long`:
  compare such values as `(uint32_t)`.
- `cairo_xlib_surface_set_size` on every resize, or drawing stops at the old
  size.
- `XLookupString` gives the keysym with Shift applied (`XK_Q`); compare after
  `XConvertCase`, as `press()` does.
- A cairo context's font options decide whether text is hinted: leave the
  default unless matching a panel exactly (`dv_text` explains).
- Free what you `g_object_unref`/`cairo_*_destroy` each frame: a leak per frame
  is a leak per keystroke.
