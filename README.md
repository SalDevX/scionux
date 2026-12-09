# devos-calamary: the suckless devos session

A tiling session for DevOS on the MacBook, modelled on Omarchy's hotkeys, themes and local AI. The main session is dwm on X11, next to Xfce; a dwl (Wayland) version of the same session is kept alongside. Everything runs from this folder; nothing is installed system-wide except the login entries.

| Folder | What it is |
| --- | --- |
| `dwm/` | dwm 6.8, cloned by `tools/fetch-upstream`. All our changes live in `config.h`, a link to `wm/dwm/config.h`; `dwm.c` is upstream's, untouched |
| `dwl/` | dwl v0.9, cloned by `tools/fetch-upstream`, for the Wayland session. Our changes live in `config.h` (a link to `wm/dwl/config.h`), plus one line in `dwl.c` (`setuptheme`) and XWayland in `config.mk`, applied from `wm/dwl/devos.patch` |
| `wm/` | Our changes to dwm and dwl, kept here because their folders are other people's repositories |
| `lib/` | libdevos, what the C programs share: the theme, drawing helpers, Omarchy's easing, the icon theme, pictures (JPEG, WebP and PNG, read by their first bytes), what's playing as the media daemon publishes it, Omarchy's panel controls (buttons, switch, text field, tooltip), and the X11 window, grab and monitor code. Linked into each statically |
| `bar/` | The dwm session's top bar, Omarchy's bar in C; its layout and glyphs are in `bar/config.h` |
| `dock/` | The dwm session's dock and app grid, Omarchy's, in C; their sizes and pins are in `dock/config.h` |
| `lock/` | The dwm session's lock screen, Omarchy's, in C; its sizes and text are in `lock/config.h` |
| `menu/` | The dwm session's menus and launcher, Omarchy's select menu in C, in place of dmenu; its sizes are in `menu/config.h` |
| `notify/` | The dwm session's notifications, Omarchy's, in C, in place of dunst; its sizes and timings are in `notify/config.h` |
| `mission/` | The dwm session's Mission Control, in C, in Omarchy's style; its sizes are in `mission/config.h` |
| `picker/` | The dwm session's theme and background pickers, Omarchy's image carousel, in C; its sizes are in `picker/config.h` |
| `polkit/` | The dwm session's password dialog for administrator actions, Omarchy's, in C, in place of polkit-gnome's; its sizes and text are in `polkit/config.h` |
| `osd/` | The dwm session's on-screen display for volume and brightness, Omarchy's, in C; its sizes and glyphs are in `osd/config.h` |
| `network/` | The bar's network panel, Omarchy's, in C on NetworkManager (libnm); the bar's network button opens it through `devos-panel network`. `devos-network --demo` shows it with invented networks. Its sizes are in `network/config.h` |
| `agents/` | The bar's agents panel, Omarchy's, in C: each subscription's limits (several accounts per agent, with Use and Autoswitch), pay-as-you-go balances and spend, the week's tokens, the default agent, signing in (subscriptions through the browser, API keys saved in OpenCode), and starter tasks. `devos-agent-usage` runs Omarchy's usage collectors (`agents/collectors/`, MIT) into `~/.local/state/omarchy/agents/usage/`; `accounts/account-state` is Omarchy's account registry, behind `session/devos-agent-account` |
| `power/` | The bar's power panel, Omarchy's, in C on UPower: the charge, time left or to full and the draw, size, health and cycles, the last 24 hours (the level an hour, the part on external power, screen-on time, what was used), and TLP's modes. `devos-power --demo` shows an invented battery (`DEVOS_POWERDEMO`: draining, charging, full, holding, low, none, notlp) |
| `audio/` | The bar's audio panel, Omarchy's, in C on PipeWire's PulseAudio server (libpulse): the output's level and the devices to play through, the input's level with its live meter and the devices to record from, and a level for each app playing. `devos-audio --demo` shows invented devices (`DEVOS_AUDIODEMO`: playing, muted, quiet, nomic) |
| `bluetooth/` | The bar's Bluetooth panel, Omarchy's, in C on BlueZ over D-Bus: power, the devices connected (with their battery), the paired ones and, while it's open and scanning, the ones in reach; connect, pair (with its own pairing agent while open), disconnect and forget. `devos-bluetooth --demo` shows invented devices (`DEVOS_BTDEMO`: nearby, off, noadapter, empty) |
| `display/` | The bar's display panel, Omarchy's, in C on XRandR: brightness, text size (as `Xft.dpi`), resolution and refresh rate, mirror or extend, and the displays drawn to scale, dragged to arrange them and right-clicked to rotate; `devos-display --demo` invents a second display, `--list` prints what it sees |
| `media/` | What's playing, Omarchy's media service in C: `devos-media daemon` follows the MPRIS players on the session bus, picks the active one by Omarchy's rules and publishes it on the root for the bar, the audio panel and its card (album art, title, artist and album, previous, play and next, and the players to choose between). The media keys and the bar's now-playing button go through it, with Omarchy's OSD; `devos-media --demo` shows the card with invented players |
| `calendar/` | The clock's panel, Omarchy's, in C: today written out, the year's progress (and a life's, from a birth year), and the month with ISO week numbers; `devos-calendar --today YYYY-MM-DD` pretends it's another day |
| `dwlb/` | The dwl session's bar, built from source (cloned) |
| `folio/` | Folio, Omarchy's file manager, built from source (cloned); `session/devos-files` runs it |
| `session/` | The session launchers and every `devos-*` helper; the sessions put this folder on `PATH`. `devos-dwm-*` belong to dwm, `devos-dwl-*` to dwl, the rest serve both |
| `tools/hotkeys-pdf` | Draws `docs/hotkeys.pdf`, the keyboard map, from `dwm/config.h` (`tools/hotkeys-pdf dwl` for dwl's) |
| `themes/`, `themed/` | Palettes in Omarchy's `colors.toml` format, and the templates rendered from them |
| `models/catalog` | The local models that fit this machine |
| `llama.cpp/`, `whisper.cpp/` | The local model runtimes, built from source (cloned) |
| `upstream` | The repositories cloned into the folders above, each at a pinned commit; none of them is committed here |
| `tools/baseline` | Measures the session's memory, idle CPU, battery draw and how fast windows open; results in `docs/benchmarks.md` |

## Build

```bash
# The tools the session uses that aren't installed yet
sudo pacman -S --needed dmenu i3lock xss-lock clipmenu xcolor slop

# dwm and our programs. dwm is cloned first if it isn't here (tools/fetch-upstream)
make

# Optional, each cloned on first use:
make folio   # Folio, the dwm session's file manager (Omarchy's)
make dwl     # dwl and its bar, the Wayland session (needs tllist)
make ai      # the local model runtimes, several minutes each on the MacBook's four cores

# The old dashboard, only if mission/ isn't built: your xfdashboard fork's
# dwm branch, in a worktree beside the fork, installed apart from Xfce's build
cd ~/dev/xfdashboard-dwm
meson setup build --native-file ~/dev/xfdashboard-build-tools/native.ini \
  --prefix="$HOME/.local/opt/xfdashboard-dwm" --buildtype=debugoptimized \
  -Dc_link_args="-Wl,-rpath,$HOME/.local/opt/xfdashboard-dwm/lib"
meson compile -C build && meson install -C build
cd -

# Add "dwm (devos)" and "dwl" to the login screen, once (and again if this folder moves)
make install
```

## The dwm session

Files is Folio, Omarchy's file manager, on `Super + Shift + F` and in the dock; Thunar stays Xfce's. Folio follows the theme through `~/.local/state/omarchy/current/theme`, a link `devos-theme` keeps pointing at the current theme. It uses what's already on the system where it can: Alacritty (your own config, with the theme's colours laid over it), flameshot, feh, picom (your `~/.config/picom.conf`), gammastep and polkit-gnome. On top of those come clipmenu for clipboard history (shown in our own menu), xss-lock for locking (with i3lock behind our own lock screen, in case it isn't built), slop for picking a recording region and xcolor for picking colours.

The top bar is Omarchy's, in `bar/`: a small C program drawn with cairo and pango, in place of dwm's own bar, which dwm's `config.h` hides while keeping its space. On the left are the menu button, which opens Omarchy's menu (`session/devos-dwm-menu`), and the workspaces (dwm's tags), 1 to 5 and any others with windows; the one in view shows the layout's glyph, and clicking it changes the layout. In the middle is the clock (the right button shows the date), with nightlight, silenced notifications and staying awake beside it while they're on, and left of those what's playing: the play or pause glyph and the title and artist, scrolling while it plays if they're longer than the space. A left click plays or pauses, the middle button skips, the wheel goes back or on, and the right button opens a card with the album art, the controls and, with several players, which one to follow. On the right are the tray, tucked behind a chevron until the pointer comes to it, then Bluetooth, audio, network and battery. `session/devos-bar-status` feeds it, listening to PipeWire, NetworkManager, BlueZ and UPower rather than polling. Clicks go to `session/devos-bar-action`: the left button opens a panel, the right one mutes, turns Bluetooth off and on or shows the battery's percentage, and the wheel over audio changes the volume (with the OSD; the right button over audio mutes the speakers and the microphone together, as Omarchy's).

The lock screen is Omarchy's, in `lock/`: a small C program like the bar, drawn with cairo and pango. It shows the wallpaper blurred and, in the middle of each screen, one field that says "Enter Password". Each key typed adds a dot; Enter checks the password through PAM (`system-auth`), and the field says "Checking…" meanwhile. A wrong password shakes the field and turns it red with "Authentication failed (n)", and whatever PAM says goes beneath it: after 3 wrong passwords in a row `pam_faillock` refuses even the right one for 10 minutes, and says so there. Escape or `Ctrl + U` clears the field. It locks after 5 idle minutes, before sleep and on Lock in the power menu: xss-lock runs `session/devos-dwm-lock`, which starts `lock/devos-lock` with the wallpaper and lets sleep go ahead once the screen is locked. Before it locks it closes whatever holds the keyboard (a menu, a panel, the app grid), since a lock can't start over them. It is up in under a second; the blurred wallpaper is cached in `~/.cache/devos`, made at login and whenever you pick a wallpaper. If the lock is missing or dies, i3lock takes over in the theme's colour.

The menus are Omarchy's, in `menu/`: a card in the middle of the screen, dimmed behind, with a search line that shows the prompt and the options under it. Typing narrows them (a word at the start of a label comes first), the arrows, Page Up and Down, Home and End move, Enter picks and Escape or a click outside cancels; Tab copies the option into the search line and Shift + Enter takes what's typed. It reads options on stdin and prints the pick, as dmenu does, so every menu goes through it: `devos-ui menu` and `ask` (power, theme, background, toggles, capture, the agent, the dock's right-click menus), the launcher on `Super + Space` (`devos-ui run`, the commands on your `PATH`) and clipboard history (clipmenu, with `CM_LAUNCHER=devos-menu`). As in Omarchy's `omarchy-menu-select`, an option may carry a glyph and a line of subtext, written `glyph<TAB>label<TAB>subtext`.

Notifications are Omarchy's, in `notify/`, in place of dunst: cards hanging from the top-right corner under the bar, with the sender's picture or its app's icon (or its first letter), a bold title and two lines of body. Cards from one app stack into a deck, the newest in front and two more peeking out beneath; the pointer over a deck opens it, shows each card's full text and holds every card on screen while it's there. A click runs the card's default action or brings its app's window up, a right click dismisses it, and its actions are buttons along its bottom edge. Low urgency stays 5 seconds and normal 8 (up to 30 if the sender asks); critical stays until dismissed. `Super + comma` clicks the newest, `Super + Alt + comma` dismisses it, `Super + Shift + comma` dismisses them all and `Super + Shift + Alt + comma` brings back the last six closed in the past day, for 20 seconds (or "No recent notifications" if there are none). `Super + Ctrl + comma` works the cards from the keyboard: the newest is selected and tinted, with its buttons numbered; Down, j or Tab and Up, k or Shift + Tab move through them, Enter clicks, Delete or Backspace dismisses, 1 to 9 press its buttons, and Escape, or ten seconds without a key, lets go. A card five minutes old says how long ago it came (`7m`, then the time, `yesterday`, then the day), where the close mark shows on hover. Silenced (`Super + Ctrl + Alt + comma`, the bar shows it), or with a fullscreen window in view, only critical ones show; the rest go to the history. `devos-notify daemon` serves `org.freedesktop.Notifications`, and the other `devos-notify` commands talk to it over D-Bus. If it isn't built, the session starts dunst as before.

The theme and background pickers are Omarchy's image picker, in `picker/`: a carousel over the desktop, the image picked large in the middle and the others as slanted, dimmed slices either side. Left and Right (or Tab, or the wheel) move through them, as does moving the pointer across them; Enter or a click picks, Escape or a click away cancels. The theme picker (`Super + Shift + Ctrl + Space`, or Appearance › Theme) shows each theme's `preview.png` with its name underneath, and typing narrows it; the background picker (`Super + Ctrl + Space`, or Appearance › Background) shows the current theme's own wallpapers (its `backgrounds/`) first, then those in `/usr/share/backgrounds/devos` and `~/Pictures/Wallpapers`. Images are decoded once, on a thread of their own, and kept in `~/.cache/devos/picker/`; the session makes them at login, at low priority, so the pickers open at once.

The emoji picker is Omarchy's, on `Super + Ctrl + E` and under Trigger in Omarchy's menu: `devos-menu --grid` over Omarchy's emoji list (`menu/emojis.tsv`), a grid you search by name. The emoji picked is pasted into the window you were in (through both selections and Shift + Insert, as Omarchy pastes it); the clipboard is put back after, and clipboard history doesn't record it.

The password dialog for administrator actions (pkexec, mounting, package tools) is Omarchy's, in `polkit/`, in place of polkit-gnome's window: a card in the middle of the screen over a dimmed scrim, a padlock and one password field, with what's being asked for in a pill above it (for pkexec, "Authorize running command" and the command). A wrong password shakes the card and says "Wrong", and it asks again; PAM's own messages, such as faillock's, show in the pill. Escape cancels, as does the Cancel pill that appears once the pointer moves. `devos-polkit` is the session's polkit agent; if it isn't built, the session starts polkit-gnome as before.

The on-screen display is Omarchy's, in `osd/`: a card near the bottom of the screen with a glyph, a bar and the percentage, or a glyph and a message, gone after a moment. The volume, mute, microphone, screen and keyboard-light keys show it: dwm runs `session/devos-volume`, `devos-mic-mute` and `devos-brightness`, which change the level and then call `devos-osd -i <icon> -p <percent>` (or `-m <message>`), as Omarchy's scripts call `omarchy-osd`. As in Omarchy, changing the volume unmutes it and keeps it between 0 and 100%. `devos-osd daemon`, started with the session, draws the card; it sleeps until a request lands on the root window's `_DEVOS_OSD` property, takes no clicks, and reads the theme's colours each time it shows.

The panels are Omarchy's panels redone in C on the shared library, since Omarchy's own need Quickshell and Wayland; each has its own folder. Audio (`audio/devos-audio`) has a switch muting everything, the output and microphone levels (the microphone's with a live meter), the devices to use and a level for each app playing, up to 150%, each app named as its media player names itself (Spotify's stream is only "audio-src") and the one the bar follows in bold; behind a speaker tuning or EasyEffects the output level is the speakers', as the volume keys' are; j/k walk the rows, h/l move the slider the cursor is on, m mutes, and a right click on a slider mutes it. Network (`network/devos-network`) has Wi-Fi on and off and the networks in reach, asking for a password in the panel. Bluetooth (`bluetooth/devos-bluetooth`) has power, the devices connected with their battery, the paired ones and, while it's open, the ones in reach (several with one name folded into a group), to connect, pair, disconnect or forget; a connected headset becomes the default output. Power (`power/devos-power`) has the charge, the time left or to full and the draw, the battery's size, health and cycles, the last 24 hours as a column an hour with the screen-on time and what was used, and TLP's three modes (power-saver, balanced, performance; switching asks for your password, since TLP runs as root). Lock, suspend and the rest are under System in Omarchy's menu (`Super + Escape`), as in Omarchy. Display (`display/devos-display`, the screen button beside the battery, or `Super + Ctrl + D`) has the screen's brightness, the text size, the resolution and refresh rate, and with another display connected, mirror or extend and a map of the displays to drag into place; right-click one, or press r, to rotate it. A lower resolution is how things get bigger here (X11 can't scale one display sharply, so Omarchy's Scale isn't there), and the text size sets `Xft.dpi`, which GTK, Qt, Chromium, Electron and Alacritty read when they start (DevOS's own programs keep their sizes). The wheel over the display button changes the brightness. The clock opens a calendar (`calendar/devos-calendar`): today, the year's progress, and the month with week numbers; h/l or the wheel step a month, j/k a year, t comes back to today, w or a click on W starts weeks on Sunday or Monday, and a double click on the year asks for a birth year to add a life's progress (a double click on that line takes it away). A panel drops from the bar under its button, takes the keyboard while open, and goes away on Escape or a click elsewhere; `devos-panel <name>` opens one from anywhere.

The app grid is Omarchy's too, part of the dock as Omarchy's is: every app on one card in the middle of the screen, opened by the dock's apps button or `Super + Alt + Space` (again to close it; `devos-dwm-dock apps` does the same). Type to narrow it (Omarchy's ranking: the name's start first, then the id, the description and keywords, and initials), arrows to move, Enter to open; Backspace, Ctrl + Backspace and Ctrl + U edit the search, and Escape clears it, then closes. The app in focus shows its package's version. The right button opens it, or keeps it in the dock or takes it out; dragging an app down onto the dock keeps it there, in the gap the dock opens for it. It follows apps being installed and removed while open. Apps with `Terminal=true` open in a devos terminal. It lists what app menus would (no `NoDisplay`, `OnlyShowIn`/`NotShowIn` for this session, `TryExec` found) and draws icons from your icon theme at full colour.

The dock is Omarchy's, in `dock/`: a small C program like dwm's bar, drawn with cairo. Mission Control comes first, then the apps button, then your pinned apps and anything else that's running, on a see-through shelf that floats just off the bottom edge (picom blurs behind it). It stays out on an empty tag; once the tag has a window it slides away until the pointer reaches the bottom edge, and a fullscreen window hides it. Clicking an app brings its window forward, again for the next one, or opens it; Terminal and Agent always open another. Dragging an app along the dock moves it there and keeps it in the dock in that place. The middle button opens another window; the right button keeps an app in the dock, takes it out or quits it, and on the apps button picks when the dock shows. Pins are kept in `~/.config/devos/dock/pins`, one desktop file a line (the dock writes its defaults there the first time it runs), and the choice of when it shows in `visibility` beside it; it picks up edits to either at once. `session/devos-dwm-dock` writes hidden desktop files for the devos apps into `~/.local/share/applications/` and starts it. It takes its colours from the theme and its icons from your GTK icon theme, picked from the theme's small set (Gruvbox's silhouettes) and drawn in the theme's text colour; `iconlookup` and `tinticons` in `dock/config.h` change that.

Mission Control is our own, in `mission/`: F3 (the MacBook's Mission Control key, without Fn), the dock's first button or a four-finger swipe up opens it, and again (or Escape) closes it. The windows on the workspace in view fly from where they are to places side by side, live and rounded as on screen, over the wallpaper blurred and dimmed in the theme's background; the bar stays in view. The workspaces run along the top as small live pictures, the same ones the bar shows. As in macOS, "+" adds a workspace (Mission Control stays open), and the last one added has a ✕ on hover that removes it, its windows going to the one before; the first five always stay. dwm has nine; the bar, Mission Control and the trackpad swipes all show and step through the ones you have (any other workspace with windows shows too), and the number is kept for the next login; minimized windows wait, dimmed, along the bottom. Hovering a window rings it in the accent and shows its title and a close button. A click on a window goes to it, on a workspace goes there, on nothing closes; dragging a window onto a workspace moves it there; the middle button closes a window. The arrows (or h j k l) and Tab move, Enter goes, 1 to 9 pick a workspace, Delete closes the window selected. It starts when it's asked for and ends when it closes, and uses no CPU while open and still: the pictures are the windows' own, redrawn only when they change. dwm's stacked windows are thin strips beside the master, so small windows are shown larger than their share, up to three times.

If `mission/` isn't built, `session/devos-dashboard` falls back to your xfdashboard fork with its focus theme, as in Xfce: F3 (the MacBook's Mission Control key, without Fn), the dock's first button (drawn like that key) or a four-finger swipe up opens it, and again closes it. It fills the screen below the bar, which stays in view, and the dock comes up over it from the bottom edge as usual. It shows the windows of the tag in view, the nine tags along its top edge with their windows, and search. `session/devos-dashboard` starts it hidden at login and toggles it over D-Bus. The session runs the fork's `dwm` branch (worktree `~/dev/xfdashboard-dwm`, installed to `~/.local/opt/xfdashboard-dwm`): dwm parks windows on hidden tags off the screen, so the branch draws them where dwm last laid them out, which dwm publishes as `_DEVOS_CLIENT_GEOMETRY`. Xfce keeps its own build and settings are shared (the `xfdashboard` xfconf channel). For it, dwm's `config.h` also handles minimize, sticky windows, moving a window to a tag and closing on request, which dwm leaves out.

The trackpad gestures are Omarchy's, in `session/gestures.conf`, run by libinput-gestures through `session/devos-dwm-gestures` (Xfce keeps `~/.config/libinput-gestures.conf`):

| Fingers | Left / right | Up | Down |
|---|---|---|---|
| 3 | previous / next workspace | the console (Super + `` ` ``) | the system menu |
| 4 | take the window to the previous / next workspace | Mission Control | |

Pinching zooms out and in. `session/devos-dwm-workspace view|carry next|prev` does the workspace moves.

The built-in screen runs at 1680x1050, as in Xfce, until the display panel picks another size: what it changes (each display's mode, rate, rotation and place) is kept in `~/.local/state/devos/displays` and put back at login, and the text size in `~/.local/state/devos/text-size`. The session's log is `~/.local/state/devos/dwm.log`.

## Local AI

| Do this | To |
| --- | --- |
| `devos-models use qwen3.5-4b` | Download the recommended text model and start it |
| `devos-models get whisper-base.en` | Download the dictation model |
| `devos-models status` / `stop` | See or stop the running model |
| `Super + Ctrl + Alt + A` | Ask the local model; selected text goes along with the question |
| `Alt + Space` | Dictate: press to start, again to type what you said |
| `Super + Shift + Ctrl + A` | Open your coding agent (`devos-agent pick` chooses it) |
| ``Super + ` `` | Drop the agent console down, and put it away |
| `Super + Ctrl + Print` | Copy the text in a screen region (OCR) |

The text model serves an OpenAI-compatible API on `http://127.0.0.1:11435/v1`, listening on this machine only. The model is the name from `devos-models list` and the key is in `~/.config/devos/models/key`, so any agent that takes a custom OpenAI provider can use it.

## Making things with an agent

As in Omarchy, the coding agents know how this desktop is made. `agents/skills/` holds DevOS's agent skills, which the session links at login into the folders Claude Code, Codex, Pi, Gemini and Hermes read skills from (`devos-agent skills`; a skill of your own by the same name wins): `devos` for changing the session (keys, the bar, themes, apps), `devos-make-theme`, `devos-make-bar-plugin`, `devos-make-app`, `devos-make-game` and `devos-diagnose-crash`. The agents panel's Make Something Cool tiles start your default agent on one (`devos-agent make theme|bar|app|game`).

| What | Where it goes | How it shows |
| --- | --- | --- |
| a theme | `~/.config/devos/themes/<name>/` | the theme picker, `devos-theme set <name>` |
| a bar plugin | `~/.config/devos/bar/plugins/<name>/` | on the bar, left of its own icons, after `devos-dwm-bar reload` |
| an app | `~/Work/<name>`, a C program on `lib/` from a scaffold | the app grid, after `make install` |
| a game | `~/Games/<name>/index.html`, three.js | the app grid and `devos-game`, in a window of its own |
| a program to run all session | an executable (or a link to one) in `~/.config/devos/autostart/` | started at login, stopped at logout |

A bar plugin is a folder with an executable `status`, which runs all session and prints `glyph<TAB>label[<TAB>urgent]` each time what it shows changes, and an optional `click`, run with the button. Games open in Chromium's app mode with a profile of their own, so best scores stay, in the current theme; Q or Escape closes them.

Agents look at what they make before saying it's done, without changing your desktop: `devos-agent look theme|bar|app|page` draws a theme as a desktop, runs a bar plugin and draws it on a strip of bar, has an app from the scaffold draw itself offscreen, or renders a page or game in headless Chromium, and each lists what's wrong. `devos-agent instructions` links one `~/.agents/AGENTS.md` into every agent's global instructions (it moves files you wrote there, so it only runs when you ask).

## Credits

The palettes in `themes/` (except `devos`) and the hotkey layout come from [Omarchy](https://github.com/basecamp/omarchy), MIT licensed; see `themes/NOTICE`.
