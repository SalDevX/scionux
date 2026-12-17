---
name: scionux-make-bar-plugin
description: >
  Add something new to the Scionux top bar as a plugin: an icon (and a short label) that shows some state and
  changes when it does, and does something when clicked, in ~/.config/scionux/bar/plugins/<name>/, with no
  rebuild. Covers the status and click scripts, following events instead of polling, glyphs, the urgent
  colour, checking it with sxn-agent look bar, and reloading the bar. Use when asked to add a widget, indicator, module, counter or button to the bar. Triggers: bar
  plugin, bar module, bar widget, status bar, indicator, tray icon, show X on the bar, top bar.
---

# Making a bar plugin

**In the agents' sandbox** (`SXN_SANDBOX` is 1), `~` is the sandbox's own home, not the user's: a plugin made there never reaches the desktop. Don't build it there; tell the user to start this from the agents panel's starter, `sxn-agent make bar`, which runs outside.

The bar (`$scionux/bar/sxn-bar`) shows the plugins in `~/.config/scionux/bar/plugins/`
on its right, left of its own icons (agents, Bluetooth, audio, network,
battery), in the order of their names. A plugin is a folder:

```text
~/.config/scionux/bar/plugins/<name>/
  status   what it shows: runs all session, printing a line each time that changes
  click    what a click does (optional)
  center   an empty file, if wanted: shows it in the middle, right after the clock
```

The name is lowercase letters, digits, `.`, `_` and `-`, and can't be one of the
bar's own (`menu`, `clock`, `agents`, `bluetooth`, `audio`, `network`, `battery`,
`nightlight`, `silence`, `awake`). At most eight plugins show. Both files are
executables in any language; bash with `[[ ]]` and two-space indents, as Scionux's
own scripts are, unless the job needs more.

`example/` beside this file is a complete plugin: how many lines `~/todo.txt`
has, urgent at ten, the list opened on a left click. Start from it.

## status

It starts with the bar and runs until the bar goes (it's in the bar's process
group), in its own folder, with nothing on stdin. Each line it prints replaces
what the plugin shows:

```text
<glyph>\t<label>[\turgent]
```

- `glyph` is one icon from the bar's font (JetBrainsMono Nerd Font). Write it as
  an escape, never a literal character: `$'\U000f0e1e'` in bash, `"\U000f0e1e"` in
  Python. The ones Scionux already uses are a good start
  (`grep -rhoE 'U000f[0-9a-f]{4}' "$scionux"/session "$scionux"/*/config.h | sort -u`);
  Nerd Fonts' cheat sheet (https://www.nerdfonts.com/cheat-sheet) finds one by
  name, `nf-md-` names being the `U000f` ones. Print one in a terminal to see
  it: `printf '\U000f0e1e\n'`.
- `label` is short text after the icon (a number, a time); empty for an icon alone.
- `urgent` draws the icon in the theme's red: for something that needs the user
  now, not for every state.
- An empty glyph hides the plugin until a line brings one back.
- End every line with a newline, and print only when the line changes: the bar
  redraws for each.
- Print at least one line at once: the plugin isn't shown until it does.
- Anything on stderr is thrown away. Exiting freezes the plugin on its last line
  until the bar reloads; a status meant to change must keep running.

**Follow events, never poll** when anything announces the change, as the bar's own
status does. Read once at start, then wait on one of these and read again when
it speaks:

| What changes | What says so |
| --- | --- |
| a file or folder | `gio monitor --file <file>` (also before it exists), `gio monitor --dir <dir>` |
| audio | `pactl subscribe` |
| the network | `nmcli monitor` |
| battery and power | `upower --monitor` |
| Bluetooth, and any D-Bus service | `gdbus monitor --system --dest <name>`, `dbus-monitor` |
| devices plugged in | `udevadm monitor --udev` |
| an X property (the theme, the workspace, the focused window) | `xprop -spy -root <PROPERTY>` |
| a service's log | `journalctl -f -u <unit> -o cat` |

Only when nothing announces it (the weather, a web API, disk space) loop with a
`sleep`, as slowly as the thing changes (minutes, not seconds), and still print
only on change.

## click

Run with the button: `1` left, `2` middle, `3` right, `4` and `5` the wheel up and
down; `SXN_BAR_X` is where the plugin sits along the bar. It runs in its own
session, detached from the bar, so it may take its time.

What a click can open, in Scionux's own style:

- a menu: `printf 'A\nB\n' | sxn-ui menu "Prompt…"` prints the pick, exits 1 on Escape;
- a question: `sxn-ui ask "Name…"`;
- a terminal: `sxn-ui term "" <command…>`;
- a notification: `notify-send "Title" "Body"`;
- something bigger than a menu is an app of its own (the `scionux-make-app` skill),
  which the click starts.

A click that changes what the plugin shows needn't tell the status: the status
follows the thing itself, and sees the change.

## Check it, then show it

```bash
chmod +x ~/.config/scionux/bar/plugins/<name>/{status,click}
sxn-agent look bar ~/.config/scionux/bar/plugins/<name> --for 5
```

runs the status for five seconds without touching the running bar, checks every
line, and draws the bar's right end with the plugin in each state it showed.
Open the image. Make the thing change while it runs (touch the file, change the
setting) to see the other states, and the urgent one if there is one. Fix every
problem it lists, and the notes too unless there's a reason (a timer with no
event to follow).

Then put it on the bar:

```bash
sxn-dwm-bar reload
```

and tell the user what it shows, what each button does, and where its folder
is. Removing the folder and reloading takes it away again.
