# Scionux

**A desktop for the Mac that stays out of your way.** Scionux is a Linux distribution with a desktop of its own, written from the ground up in C: windows that arrange themselves, a bar and panels that answer at once, Mission Control, twenty-four themes and your AI agents, the whole desktop running in about 100 MB of memory ([measured](docs/benchmarks.md)).

**[See it moving: saldevx.github.io/scionux](https://saldevx.github.io/scionux/)**

![The DWL edition: a strip of windows with rounded corners, the file manager, a column of code and a terminal, and a photograph running on past the screen's edge.](site/media/edition-dwl.webp)

## Where it is

The first ISO is on its way: one ISO with three editions and a graphical installer, published on GitHub's [releases](https://github.com/SalDevX/scionux/releases). Until then the sessions can be built from this repository and run from its folder, beside the desktop you have.

It is made on a 2013 MacBook Pro (MacBookPro11,2). The ISO sets Apple's hardware up from the first boot; the sessions make the keys printed on the keyboard do what they say, and run the Retina screen at its own resolution with everything drawn larger, so nothing is blurry.

| Edition | What it is |
| --- | --- |
| Scionux Xfce | The classic desktop, with a dock and Mission Control. On X11, for most machines. It comes with the ISO; this repository holds its welcome and its scaling |
| Scionux DWM | Tiling on X11 with dwm, and everything in [the guide](docs/guide.md). The lightest of the three |
| Scionux DWL | The same desktop on Wayland with dwl, each display at its own scale |

## Build it

On a system with pacman. Each `make` target clones the code it builds from (dwm, dwl and dwlb, Folio, llama.cpp and whisper.cpp) the first time, at the commit [`upstream`](upstream) pins.

```bash
git clone https://github.com/SalDevX/scionux
cd scionux

# Scionux's programs and dwm
sudo pacman -S --needed base-devel git cairo pango librsvg gdk-pixbuf2 libjpeg-turbo libwebp \
  glib2 json-glib libx11 libxext libxft libxinerama libxrandr libxcomposite libxdamage libxfixes \
  wayland libxkbcommon pam polkit upower libnm libpulse qrencode
make

# dwl, for the Wayland session
sudo pacman -S --needed wlroots0.20 scenefx wayland-protocols libinput xcb-util-wm \
  xorg-xwayland fcft pixman tllist
make dwl

# Folio, the file manager
sudo pacman -S --needed cmake ninja qt6-base qt6-declarative qt6-tools
make folio

# Optional: llama.cpp and whisper.cpp, for the local model and dictation
# (several minutes each on four cores)
make ai

# "Scionux DWM" and "Scionux DWL" on the login screen. It asks for sudo, and is
# needed again if the folder moves: the entries run the sessions from here.
make install
```

What the sessions run, beside Scionux's own programs:

```bash
sudo pacman -S --needed picom alacritty foot feh flameshot gammastep xss-lock i3lock \
  clipmenu dmenu xcolor slop xdotool xsel xorg-xprop xorg-xrandr xorg-xrdb xorg-xinput \
  brightnessctl playerctl libnotify imagemagick tesseract tesseract-data-eng libqalculate \
  ffmpeg curl python bubblewrap swayidle wl-clipboard wtype grim slurp wf-recorder yt-dlp \
  networkmanager bluez-utils pipewire-pulse wireplumber tlp ttf-jetbrains-mono-nerd
```

The trackpad gestures need libinput-gestures, which isn't in the official repositories. Log out and back in to pick up a rebuild: the sessions run the binaries in this folder.

## What's here

Each program is a folder of its own, in C on the shared library in `lib/`, with its sizes in its `config.h` and its colours from the theme.

| Folder | What it is |
| --- | --- |
| `dwm/` | dwm 6.8, cloned by `tools/fetch-upstream`. All our changes live in `config.h`, a link to `wm/dwm/config.h`; `dwm.c` is upstream's, untouched |
| `dwl/` | dwl v0.9, cloned by `tools/fetch-upstream`, for the Wayland session. Our changes live in `config.h` (a link to `wm/dwl/config.h`) and `wm/dwl/scionux.patch`: one line in `dwl.c` (`setuptheme`), XWayland in `config.mk`, and SceneFX for the rounded corners (dwl-patches' `scenefx`, ported to v0.9) |
| `wm/` | Our changes to dwm, dwl and Folio, kept here because their folders are other people's repositories |
| `lib/` | libscionux, what the C programs share: the theme, drawing helpers, the easing curves, the icon theme, pictures (JPEG, WebP and PNG, read by their first bytes), what's playing as the media daemon publishes it, the panels' controls (buttons, switch, text field, tooltip), and both kinds of window: X11's (popups, grabs, monitors, the session's scale) and Wayland's (layer surfaces, panels, the session lock, input, the displays and their scale). Linked into each statically |
| `bar/` | The top bar, in C, for both sessions (a layer surface under dwl, in place of dwlb); its layout and glyphs are in `bar/config.h` |
| `dock/` | The dock and the app grid, in C, for both sessions; their sizes and pins are in `dock/config.h` |
| `lock/` | The lock screen, in C, for both sessions (ext-session-lock under dwl); its sizes and text are in `lock/config.h` |
| `menu/` | The menus and launcher of both sessions, in C, in place of dmenu and fuzzel; its sizes are in `menu/config.h` |
| `keys/` | Every shortcut by category in large text, with what the one chosen does, to find and run (`Super + K`), in C; its sizes are in `keys/config.h` |
| `notify/` | The notifications, in C, for both sessions, in place of dunst and mako; its sizes and timings are in `notify/config.h` |
| `mission/` | Mission Control, in C, for both sessions; its sizes are in `mission/config.h` |
| `picker/` | The theme and background pickers, an image carousel in C, for both sessions; its sizes are in `picker/config.h` |
| `polkit/` | The password dialog for administrator actions, in C, for both sessions, in place of polkit-gnome's; its sizes and text are in `polkit/config.h` |
| `osd/` | The on-screen display for volume and brightness, in C, for both sessions; its sizes and glyphs are in `osd/config.h` |
| `intro/` | The animated welcome at a user's first login: the logo drawn, then a tour of the desktop (Xfce), or the keys to try and a tour of everything here (dwm); `sxn-intro tour [xfce]` plays one again. The boot splash's opening is drawn by it too |
| `tools/shots` | Takes the tour's pictures and the themes' previews: the real programs on invented data, in a headless session of their own |
| `network/` | The bar's network panel, in C on NetworkManager (libnm); the bar's network button opens it through `sxn-panel network`. `sxn-network --demo` shows it with invented networks. Its sizes are in `network/config.h` |
| `agents/` | The bar's agents panel, in C: each subscription's limits (several accounts per agent, with Use and Autoswitch), pay-as-you-go balances and spend, the models you run (here and on Colab: start, stop, add, remove; Colab's chosen in the Colab panel), the week's tokens, the default agent, signing in (subscriptions through the browser, API keys saved in OpenCode), and starter tasks. `sxn-agent-usage` runs its usage collectors (`agents/collectors/`, MIT) into `~/.local/state/scionux/agents/usage/`; `accounts/account-state` is the account registry, behind `session/sxn-agent-account` |
| `colab/` | The Colab panel, in C, opened from the agents panel's Colab line: the compute units left, the GPU (those your plan doesn't offer dimmed, each one's rate once it has run), the text model (Colab's or this machine's, or Whisper alone), Whisper beside it, how long the machine may go unused before it's released, and start, apply or stop, with what the machine is doing and what it has cost so far. `sxn-colab --demo` shows an invented account (`SXN_COLABDEMO`: off, asking, setup, running, reconnecting, failed, signin, noanswer, nocli, checking, whisper) |
| `power/` | The bar's power panel, in C on UPower: the charge, time left or to full and the draw, size, health and cycles, the last 24 hours (the level an hour, the part on external power, screen-on time, what was used), and TLP's modes. `sxn-power --demo` shows an invented battery (`SXN_POWERDEMO`: draining, charging, full, holding, low, none, notlp) |
| `audio/` | The bar's audio panel, in C on PipeWire's PulseAudio server (libpulse): the output's and input's volume with their live levels and the devices to play through and record from, a volume and a live level for each app playing, the apps recording, and details for each device (its own volume, balance, connector and mode: for Bluetooth, music by codec or calls with the microphone) and app (its balance and the device it uses). `sxn-audio --demo` shows invented devices (`SXN_AUDIODEMO`: playing, muted, quiet, nomic, browser) |
| `bluetooth/` | The bar's Bluetooth panel, in C on BlueZ over D-Bus: power, the devices connected (with their battery), the paired ones and, while it's open and scanning, the ones in reach; connect, pair (with its own pairing agent while open), disconnect and forget. `sxn-bluetooth --demo` shows invented devices (`SXN_BTDEMO`: nearby, off, noadapter, empty) |
| `display/` | The bar's display panel, in C, on XRandR in dwm and on the compositor's output settings in dwl: brightness, the night light, text size (as `Xft.dpi`, dwm only), scale (the session's in dwm, each display's in dwl), resolution and refresh rate, mirror (dwm) or extend, and the displays drawn to scale, dragged to arrange them and right-clicked to rotate; `sxn-display --demo` invents a second display, `--list` prints what it sees |
| `media/` | What's playing, a media service in C: `sxn-media daemon` follows the MPRIS players on the session bus, picks the active one and publishes it on the root for the bar, the audio panel and its card (album art, title, artist and album, previous, play and next, and the players to choose between). The media keys and the bar's now-playing button go through it, with the OSD; `sxn-media --demo` shows the card with invented players |
| `appmenu/` | The focused app's menu, in C: its name is in the bar after the workspaces, and a click opens a card with File, Edit and the rest, or what can be done with the window when the app has no menu; `/` searches them all. `sxn-appmenu daemon` is what apps announce their menus to; `sxn-appmenu --demo` shows an invented one. dwm only so far |
| `elsewhen/` | The world clock, Elsewhen (by Jason Fried) in C: a row per city with its time, weather, the people there and its day lit from sunrise to sunset; drag a strip or press Left and Right to move every clock; Space turns the list into a globe to drag; "+ Add a city" searches the zones and Open-Meteo's places |
| `shot/` | Screenshots of a box, of a long page as it scrolls (one tall picture), and dwm's colour magnifier, in C; `session/sxn-dwm-capture` and `sxn-dwl-capture` run it |
| `clip/` | Puts a file (a GIF, a picture) on X's clipboard, in C; `sxn-ui copyfile` runs it |
| `download/extension/` | The browser extension that saves a page's video with Alt+Shift+D, through `session/sxn-download` (`sxn-download setup` first) |
| `calendar/` | The clock's panel, in C: today written out, the year's progress (and a life's, from a birth year), the moon (its phase, how much is lit, the next new moon, quarter or full moon), and the month with ISO week numbers and the moon's phases on their days; `sxn-calendar --today YYYY-MM-DD` pretends it's another day |
| `moon/` | Moon, an app in C++ on the library: the Moon's orbit seen from above, the Moon as it looks from here tonight (the real Moon, from NASA's maps of its colour and heights in `moon/data/`, lit per pixel from the Sun's place, turned by libration, red in the Earth's shadow during an eclipse; its height over the day) and Jupiter's four great moons, at any time: drag the month along the bottom or the Moon round its orbit, or play time forward. The astronomy is `lib/astro.c`, after Meeus; `sxn-moon --check` tests it against his worked examples. The calendar's moon opens it |
| `dwlb/` | dwl's bar before `bar/` replaced it, built from source (cloned) and run only when `bar/` isn't built |
| `folio/` | Folio, the file manager, built from source (cloned, with `wm/folio/scionux.patch`: its preview can be dragged); `session/sxn-files` runs it |
| `session/` | The session launchers and every `sxn-*` helper; the sessions put this folder on `PATH`. `sxn-dwm-*` belong to dwm, `sxn-dwl-*` to dwl, the rest serve both |
| `tools/wl-test`, `tools/wl-pointer` | A headless dwl and a test pointer for it, to try a program on Wayland without a login |
| `tools/hotkeys-pdf` | Draws `docs/hotkeys.pdf`, the keyboard map, and writes `docs/hotkeys.tsv`, the list `Super + K` shows (its categories are `CATEGORIES` there, what it says of each shortcut `ABOUT`), from `dwm/config.h` (`tools/hotkeys-pdf dwl` for dwl's) |
| `brand/`, `tools/logo` | The logo as SVG: the mark (SXN with the blue wedge), the wordmark, the two side by side, and the icon (SXN on a dark tile), and the mark in block characters for `sxn-info`. `tools/logo` draws them from exact geometry |
| `themes/`, `themed/` | Palettes as `colors.toml` files, and the templates rendered from them |
| `frame/` | The colours moving round the focused window, in the dwm session |
| `info/` | System Info's window: the logo in shifting colours and a card for each part, in a terminal (`session/sxn-info --wait`) |
| `hold/` | Holds the screen's picture while picom rereads its settings, so it doesn't flash |
| `appearance/` | Appearance: theme, wallpaper, windows, dock and bar in one window, with a small desktop that shows them |
| `rain/` | Digital rain over the wallpaper, and living wallpapers drawn by the GPU, in the dwm session |
| `palette/` | Makes the `wallpaper` theme: a palette from the current wallpaper, followed as it changes |
| `models/catalog` | The local models that fit this machine |
| `llama.cpp/`, `whisper.cpp/` | The local model runtimes, built from source (cloned) |
| `upstream`, `tools/fetch-upstream` | The repositories cloned into the folders above, each at a pinned commit, and the script that clones them; none of them is committed here |
| `tools/baseline` | Measures the session's memory, idle CPU, battery draw and how fast windows open; results in `docs/benchmarks.md` |
| `docs/` | The guide, the keyboard maps (`hotkeys.pdf`, `hotkeys-dwl.pdf`), the roadmap, the changelog and the benchmarks |
| `site/`, `tools/reels` | The web site, on GitHub Pages (`saldevx.github.io/scionux`): one page, put together by `site/build` and published by `.github/workflows/pages.yml` on a push to `main`. Its films are `tools/reels`': the welcome's drawings frame by frame, and the real desktop on invented data in a headless dwl, as `tools/shots` takes its pictures |

## More

- [The guide](docs/guide.md): the sessions part by part, the local AI, and making things with an agent
- [The keys](docs/hotkeys.pdf), and [dwl's](docs/hotkeys-dwl.pdf)
- [The roadmap](docs/ROADMAP.md), [the changelog](docs/CHANGELOG.md) and [the benchmarks](docs/benchmarks.md)
- [`CLAUDE.md`](CLAUDE.md): the rules for changing the code, and why things are as they are

## Licence

Scionux is free software under the MIT licence. Some palettes, data and code come from other MIT-licensed projects; [`LICENSE`](LICENSE) and [`themes/NOTICE`](themes/NOTICE) say which and carry their notices. dwm, dwl, dwlb, Folio, llama.cpp and whisper.cpp are cloned, not copied here, and keep their own licences.
