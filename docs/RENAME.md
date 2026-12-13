# Rename: DevOS → Scionux

**Status (2026-12-13):** phases 1 and 2 done, and the switch: the dwm session runs from `~/dev/scionux-session`, the user's state has moved (checked on the real home), and this folder is public on GitHub as `SalDevX/scionux`. Phase 3 surveyed; its first step (the DNS drop-ins) done 2026-12-13, the rest waits on the user's choice below. Phase 4 under way from its own agent session in `~/dev/devos-blueprint`: the profile renamed on its own `rename-scionux` branch and the machine's files brought in (2026-12-12), its check in a VM going on. Phases 4b and 5 not started. The goal is one repository for the whole project, this one (decision 6).

## Why

"DevOS" is too general: several other projects already use it, and it doesn't come up first in a web search. **Scionux** is *scion* (a cutting grafted onto existing rootstock that keeps growing: Linux grafted onto Macs Apple stopped supporting) + *-ux*.

What was checked on 2026-12-10:

- **Web:** no project or product uses the name.
- **Domains:** scionux.com, .org, .io and .dev are all unregistered. Register at least .org and .com before announcing.
- **GitHub:** `scionux` and `scionux-os` were both free. `SalDevX/scionux` is this repository since 2026-12-11.
- **Trademarks:** no "Scionux" mark found on public listing sites. Nearby software marks: SCIONY (US, class 42) and SCIONIQ (India, class 9). Confirm by hand on TMview, USPTO and WIPO in classes 9 and 42.

## Decisions (2026-12-11)

1. **Prefix: `sxn-`.** `scx` was dropped: sched_ext, the kernel's scheduler project, already ships `scx-scheds`, `scxctl` and `scx_*` in Arch. So commands, units and packages are `sxn-bar`, `sxn-dock`…; environment variables `SXN_*`; X properties `_SXN_*`; the runtime folder `$XDG_RUNTIME_DIR/sxn-<display>/`. Paths and the product keep the full name: `~/.config/scionux`, `/var/lib/scionux`, `libscionux`, `lib/scionux.h`, `os-release` `ID=scionux`.
2. **The C prefix `dv_` / `DV_*` stays** for now, an internal detail; only the library's file and archive names change.
3. **Names:** this folder becomes `scionux-session`. The ISO profile (`devos-blueprint/devos`, `SalDevX/devos` on GitHub) is renamed where it is and then moves into this folder as `iso/` (decision 6).
4. **Scope:** this folder, the ISO profile (its skel, SDDM, Plymouth, installer modules and Xfce defaults), the boot splash and devos-rain. This machine's own Xfce setup and `/etc` stay as they are until the user asks (phase 3 waits).
5. **Timing:** now, before the session is packaged (the PKGBUILD would otherwise put the old names into `/usr/share/xsessions`, `/usr/bin` and the installer).
6. **One repository.** The whole project ends up in this folder, `SalDevX/scionux` on GitHub. Each piece is renamed and rebranded where it is first: the ISO profile in `~/dev/devos-blueprint/devos`, the boot splash in `~/devos-aurora-splash`, devos-rain in `~/Work/devos-rain`. Then each moves in with its history: the profile as `iso/`, the splash as `splash/`, the rain as `rain/`. `SalDevX/devos` is then archived with a pointer here; GitHub can't redirect it, since the name it would have taken is this repository's. `devos-blueprint` stays private and separate, because it describes this machine. The devoslinux.org site and the xfdashboard fork stay out too.
7. **The rebrand needs a logo.** The boot splash shows DevOS's mark (`logo.png`: a "d" with "OS" under it), and the SDDM theme and the Calamares branding probably carry it too (phase 4 checks). The rebrand isn't done until it's replaced, and phase 3's boot step waits for it. **Designed 2026-12-13**, in `brand/` (drawn by `tools/logo`): the mark is SXN with a wedge set into the X's notch (the scion in the cleft), blue since the same day (`#1793d1`, the user's call; it was orange), the wordmark SCIONUX, and the icon SXN on a dark tile, the user's choice over the S or the X with the wedge. Phase 4 puts them where DevOS's mark is.

## Where the name appears (counted 2026-12-10, corrected 2026-12-11)

| Where | What |
| --- | --- |
| This folder | 198 files mention it; 103 file and folder names; about 40 commands (`devos-bar`, `devos-dock`, `devos-agent`…); `libdevos`, `lib/devos.h`, `DEVOS_*` environment variables, X properties such as `_DEVOS_MEDIA`; the 6 skills in `agents/skills/` |
| Installed system | 9 commands in `/usr/local/bin`, plus `devos-rain` in `~/.local/bin`; 7 systemd units; about 20 files in `/etc` and mentions in more (phase 3 lists them); the `devos` and `devos-aurora` Plymouth themes; the SDDM theme; the `devos-dwm.desktop` session |
| State | `~/.config/devos` (6 MB), `~/.cache/devos` (30 MB), `~/.local/state/devos`, `/var/lib/devos` (45 MB), `$XDG_RUNTIME_DIR/devos-*` |
| Other repositories | the ISO profile (`SalDevX/devos`, public) inside the private `SalDevX/devos-blueprint`; devos-aurora-splash (`~/devos-aurora-splash`, not in git); devos-rain (`~/Work/devos-rain`, local only); xfdashboard-dwm; the site, devoslinux.org (its repository is on another GitHub account) |
| Agents | the `~/.claude/skills/devos*` links into `agents/skills/` |

## Plan

### Phase 1: this folder (a branch, undone with one checkout)

**Done 2026-12-11**; `docs/CHANGELOG.md` has how it was checked.

1. Tag the current state `pre-rename`. Branch `rename-scionux` off the current branch.
2. A script, read before it runs, that:
   - `git mv`s every file and folder with devos in its name;
   - replaces text in this order: `DEVOS_` → `SXN_`, `DevOS` and `devOS` → `Scionux`, `devos-` → `sxn-`, then the remaining `devos` (paths, the runtime folder, `libdevos`, `devos.h`) → `scionux`;
   - leaves alone: the upstream clones (dwm, dwl, dwlb, Folio, llama.cpp, whisper.cpp), the credits in `LICENSE` and `themes/NOTICE`, and `dv_`;
   - lists every name it would change before changing anything, so oddities (a `devos` inside another word, a URL, the Folio theme path) are caught by eye.
3. Regenerate `wm/dwl/devos.patch` under its new name. Update `CLAUDE.md`, `README.md`, `docs/ROADMAP.md` and the skills.
4. Check: `make clean && make`, `make dwl`, the tests, and Xephyr screenshots compared with `compare -metric AE` against the `pre-rename` build. Nothing should change by a single pixel. Check that each binary is really new (`nm`, file times), as CLAUDE.md says.

### Phase 2: state

**Done 2026-12-11**, in `session/sxn-migrate-state`, which both logins run first. Every step is safe at every login, since the old session, if used in between, writes some things again under the old names. What it does, beyond moving the four folders and linking the old names to them: `theme.name`, `alacritty.toml`, foot's include and the fuzzel and swaylock links; the account registries' paths and the dispatchers; the dock's pins; the four desktop files `sxn-dock` writes (removed, it writes them again), web apps (renamed, `X-Scionux-WebApp`, `Exec` on the new script, a fetched icon renamed) and games; the skills' old links. Tested on an invented home shaped like the real one: everything moved and rewritten, a second run changing nothing, the old session's writes put right by the next run, the user's own files left alone. Ran on the real home at the switch, checked below.

The user's own files, changed by hand with their approval (2026-12-11): `~/.config/picom.conf` (shared with Xfce) has the four `sxn-` window classes beside the `devos-` ones in `fade-exclude`; the mpv script `~/.config/mpv/scripts/devos-playing.lua` sets `_SXN_PLAYING` and `_DEVOS_PLAYING` (one `xprop` call each: it takes one `-set` a call), checked with a test pattern in Xephyr, playing and paused. Phase 5 can drop the old names from both.

The links at the old paths stay as long as the Xfce session reads them (`~/.config/devos/display.sh`, `panel-dynamic.sh`), so phase 5 waits for Xfce's own rename.

### The switch (between phases 2 and 3)

**Done 2026-12-11**, but for step 5.

1. In the new folder: clone Folio, llama.cpp and whisper.cpp from the old folder's copies (nothing downloaded) and build them (`make folio`, `make ai`); CMake builds hold absolute paths, so they aren't copied.
2. `sudo session/install.sh` from the new folder: the login screen gets "dwm (Scionux)" and dwl from the new folder. The old "dwm (devos)" entry stays, running the old folder, as the fallback until phase 5.
3. Log out and log in to "dwm (Scionux)": the migration runs.
4. Copy the coding agent's memory for this project (`~/.claude/projects/` keys it by the folder's path). Copied; but while this folder is a worktree, Claude Code keys its memory by the main repository's path (`~/dev/devos-calamary`), so that copy is the one in use until phase 5.
5. Once settled: the old folder's worktree can be removed and the branch merged; the old folder stays until then as the fallback.

Checked after the first login: the session runs from the new folder and nothing from the old one; the four folders are real under `scionux` with links at `devos`, the state whole (the screen log, layouts, zones, displays, text size); `dwm.log` empty, so the migration printed nothing; `theme.name` and both theme links (Folio's too) on the new folder's `themes/scionux`; the terminal configs, the account registry and dispatcher, the pins, the generated desktop files and both web apps renamed; only `scionux*` skill links. Left over, harmless: `alacritty.toml`'s first comment still names `devos-theme` (it's written once), and the old session's pid files in the runtime folder, gone at reboot. Everything else still named devos is the installed system (phase 3).

Published the same day: `SalDevX/scionux`, public. Before the push, the history's author and committer address became GitHub's noreply one (`git filter-branch`: the same files and commit count on every branch; the old history is the local tag `pre-noreply`), and the repository's config uses it for new commits. `rename-scionux` is pushed as `main`: `git push origin rename-scionux:main`.

What else carried the old name outside the repository (found in phase 1, handled in phase 2):

- `theme.name` holding `devos` (now `scionux`), and the current theme link, which points into the old folder's `themes/devos`.
- The dock's pins: `devos-terminal.desktop`, `devos-files.desktop` and the others are now `sxn-…`.
- Web apps and games in `~/.local/share/applications/`: `devos-webapp-*` and `devos-game-*` files, the `X-DevOS-WebApp` key (now `X-Scionux-WebApp`), and `Exec` paths into the old folder.
- The agent account registry's absolute paths (`~/.local/state/devos/agents/accounts/`), as the last migration rewrote them.
- The skill links `~/.claude/skills/devos*` and `~/.agents/skills/devos*`: the linker now removes only stale `scionux*` links, so the migration removes the old ones.
- The user's own mpv script sets `_DEVOS_PLAYING` (now `_SXN_PLAYING`): ask before changing it.
- `~/.claude/projects/` keys an agent's memory by the folder's path: copy the old folder's memory when the session moves.

### Phase 3: the installed system (sudo; ask before each step)

Surveyed 2026-12-11, read only:

- **What carries the name:** 7 units (`devos-wifi-driver`, `devos-wifi-firmware`, `devos-aurora-chime`, `devos-greeter-tty` as a service and a path, `devos-touchbar-init`, and `devos-firstboot`, disabled); 9 commands in `/usr/local/bin`; files in `/etc`'s `sddm.conf.d`, `mkinitcpio.conf.d`, `modprobe.d`, `modules-load.d`, `udev/rules.d`, `fonts/conf.d`, `systemd/logind.conf.d`, `tmpfiles.d`, `pacman.d/hooks` (two), the DNS drop-ins, `os-release` and `plymouth/plymouthd.conf`; mentions in `xprofile`, `brcmfmac.conf`, `wl.conf`, `facetimehd.conf`, `X11/xorg.conf.d/20-modesetting.conf` and `acpi/actions/lid.handler.sh`. Outside `/etc`: the SDDM theme; two Plymouth themes (`devos`, and `devos-aurora` in use, a native plugin, `/usr/lib/plymouth/devos-aurora.so`); `/usr/share/backgrounds/devos`; `/var/lib/devos` (the greeter's wallpaper and faces, 45 MB); `/usr/local/share/devos-aurora`; the recovery login `/usr/local/share/xsessions/devos-recovery.desktop`; `/etc/skel`; the boot entry `devos-6.18.35-1-lts.conf`. No package owns any of them, so pacman won't conflict.
- **Where they came from:** most from the ISO profile (`airootfs`, `customize_airootfs.sh`, the Calamares modules, `installer/install.sh`). The aurora theme, the chime and `zz-devos-aurora-sound.conf` came from `~/devos-aurora-splash`. Some were made on this machine and are in no repository: the greeter's exit to a terminal (`devos-greeter-tty` with its service and path, `tmpfiles.d/devos-greeter.conf`, `sddm.conf.d/devos-tty.conf`, and the `/run/devos-greeter/tty-request` the SDDM theme writes), the recovery session (`devos-recovery-session` and its entry), the `zz-devos-no-wayland-session` hook, `20-modesetting.conf`. Phase 4 copies these into the profile.
- **Drift:** the machine differs from the profile in SDDM's `Main.qml` (edited here, two backups beside it), the `devos` Plymouth theme's script and logo, `xprofile`, `lid.handler.sh`, `os-release`, and two extra wallpapers. Phase 4 decides which side wins, file by file.
- **Read under the old names by Xfce** (the user's files, left alone): `/usr/share/backgrounds/devos` (`xfce4-desktop.xml`, `~/.config/scionux/display.sh`) and the `devos-sddm-*-sync` commands (`~/.config/autostart`). They keep links until Xfce's own rename.
- **No fallback boot:** one kernel (`linux-lts`), and its preset builds only the default initramfs.
- **Wrong since the switch:** the DNS drop-ins were still `20-devos-dns.conf` (Cloudflare). The network panel reads `20-sxn-dns.conf`, so it showed DHCP, and its DHCP pill wouldn't have removed them. Step 1 fixed it.

The order: rename in place, leave a link at the old name wherever something may still read it, and touch nothing the initramfs reads until the last step. A kernel update rebuilds the initramfs by itself and would pick up a half-done rename.

0. Back up every file below and `/boot/loader` in one archive outside `/etc`. Read the boot entries and `loader.conf`'s default.
1. DNS: both drop-ins renamed `20-sxn-dns.conf`. The same content, so no reload. **Done 2026-12-13**, backed up first (a tar of the two files); `resolved.conf.d` reads them before `dot.conf` as before, and `resolvectl dns` still shows Cloudflare. The old session's `devos-dns`, if used from the fallback login, would write the old name again.
2. Names, with links back and no restarts: `/var/lib/devos` and `/usr/share/backgrounds/devos` become `scionux`. The 9 commands become `sxn-*` with `devos-*` links, since Xfce's autostart, the `install brcmfmac` line and the old units still call them. Also the recovery entry; the font, logind and pacman hook files (the Wayland hook removes only Xfce's Wayland entry, never dwl's, but its comment says X11-only, which is no longer true); and `os-release` (`NAME="Scionux"`, `ID=scionux`, `IMAGE_ID=scionux`, keeping `ID_LIKE=arch`).
3. Units: the 7 written as `sxn-*`, running the new commands. The old ones are disabled and the new ones enabled without `--now`, so the running wifi isn't touched. `sxn-wifi-driver` writes `sxn-wifi.conf`, and the old `devos-wifi.conf` goes. Then reboot and check wifi, the chime and the greeter's exit to a terminal.
4. SDDM: the theme, `Current=`, the two conf files (their order stays the same), and `/run/devos-greeter` in `Main.qml`, `tmpfiles.d` and the path unit, together. Try it first with `sddm-greeter-qt6 --test-mode --theme …`; it shows at the next logout. If it breaks, SDDM falls back to its built-in theme.
5. Boot, last, after phase 4b's splash and the logo (decision 7):
   - a fallback first: the current initramfs copied, with its own loader entry. It is good only until the next kernel update, so the rest follows at once;
   - the aurora theme from the renamed splash (its `install.sh` sets the theme, rebuilds the initramfs and undoes itself on failure), and the `devos` script theme it falls back to;
   - `mkinitcpio.conf.d`'s two files (their order kept), `plymouthd.conf`, the stray `plymouthd.confe` removed, the loader entry's title and file;
   - one `mkinitcpio -P`, its output read, then reboot.
6. Left for later: `/etc/skel` (it matters only for new users; phase 4's install brings it) and the `devos-*` links (phase 5).

Open, for the user: rename in place (recommended: it keeps the machine's own changes, which phase 4 copies into the profile), or reinstall the files from the renamed profile.

### Phase 4: the ISO profile, then one repository

Done from its own agent session in `~/dev/devos-blueprint`, with that repository's `CLAUDE.md`, memory and `agents/iso-builder.prompt`, reading this file first.

1. **Rename in place.** `~/dev/devos-blueprint/devos` is its own repository (`SalDevX/devos`, public), a submodule of the private blueprint, checked out at a detached HEAD: tag it and branch first. `~/dev/scionux-session/tools/rename-scionux ~/dev/devos-blueprint/devos` lists what would change. Its rules now cover the profile's names too (2026-12-12): `devos-blueprint` and `devoslinux.org` are kept (the site moves to scionux.org, phase 4b), `devos-aurora` is `scionux-aurora` (not `sxn-aurora`), `devos-calamary` means this folder, the ISO's own names (`devos-*.iso`, `devos-iso`, the `DEVOS_` volume label, `devos-firmware/`, `devos-tty.conf`) become `scionux-…`, `devos.dev` becomes scionux.org, and `DEVOS` on its own becomes `SCIONUX`. They change nothing in this folder: its dry run is the same as before them. The user reads the list before `--apply`. What the profile holds:
   - Calamares: `branding/devos`, the `devossetup`, `devoscleanup` and `copyairootfs` modules (keep their in-sync note with `installer/install.sh`), the `devosnetwork` page and its source in `src/calamares-devosnetwork`, `/usr/local/bin/devos-calamares`, the autostart entry.
   - SDDM: the `devos` theme, `sddm.conf.d/devos.conf`, `/var/lib/devos/faces` and `sddm-wallpaper.jpg`, the `devos-sddm-*-sync` helpers.
   - `os-release`, Plymouth (`devos`; `devos-aurora` comes from the splash), the boot menus (`grub`, `syslinux`, `efiboot`), `profiledef.sh` (ISO name, label, publisher), `/etc/skel` with its Xfce defaults, `devos-firstboot.service`, the pacman hooks, udev and modprobe files.
   - Brought in from this machine: the files made here and the drift that should win (phase 3's survey).
   - The logo, wherever DevOS's mark is drawn (decision 7). **Done 2026-12-13** in the profile (`853dbb3`, with a copy of `brand/` until it moves in): the splash's `sxn-logo.png` and the boot menus' backgrounds are the mark, drawn from its SVG by `tools/gen-plymouth-assets.py` and `tools/gen-boot-splash.py`; the installer's `logo.png` is the icon and `welcome.png` the lockup; `docs/favicon.svg` the icon; the splash's unused `logo.png` (the "do" block) and `Scionux-Mark.html` (the old mark's design page, which loaded scripts from the web) are gone. Found on the way: `branding.desc` wrote its sidebar colours as `sidebarTextSelect` and the like, which Calamares ignores (it reads `SidebarTextCurrent`, `SidebarBackgroundCurrent`…), so the sidebar showed its defaults; fixed, the current step in the logo's blue, still to be seen in the VM. Left: the aurora splash's `logo.png` (phase 4b), and the site's installer preview, still drawn in the old blue.
   - The blueprint's own README, `DEVOS-BLUEPRINT.md`, the installer animation and the site's live preview link: renamed for its own sake, though it stays private.
2. **Check:** the ISO builds (`tools/build-iso.sh`; its output and pacman cache are on the other SSD), boots in a VM, installs through Calamares and `install.sh`, and the installed system logs in to Xfce with the new names. `grep -ri devos` finds only credits.
3. **Move in as `iso/`,** with its history: the profile's commits rewritten under `iso/` and merged here with `--allow-unrelated-histories`, keeping the build output and pacman cache (`tools/archiso-out`, `tools/pacman-cache`) out. Its commits carry another address: ask whether to rewrite it to GitHub's noreply one, as this folder's was. Then check that the ISO still builds from `iso/`.
4. **Archive `SalDevX/devos`,** with a README pointing to `SalDevX/scionux` (the user does it or approves it). The blueprint's submodule then points at the archive, or goes.

### Phase 4b: the rest of the outside world

- The boot splash (`~/devos-aurora-splash`, not in git) and devos-rain (`~/Work/devos-rain`, local only): renamed where they are (the splash's plugin rebuilt as `scionux-aurora.so`), then moved in as `splash/` and `rain/`. The running rain is `~/.local/bin/devos-rain`, started from `~/.config/scionux/autostart/`.
- xfdashboard-dwm: renamed where it is; it stays out, as other people's code.
- The site: rename its repository (GitHub redirects the old name) and move it to scionux.org, after registering the domains. Make devoslinux.org a 301 redirect so search ranking carries over.

### Phase 5: clean up (after about a week of normal use)

- Remove the old login entry, `/usr/share/xsessions/devos-dwm.desktop` (the old folder's fallback), and then the old folder. First make `~/dev/scionux-session` the repository itself: today it is a worktree whose `.git` is a file pointing into `~/dev/devos-calamary/.git`, so deleting the old folder would take its history with it. The agent's memory then follows the new path: bring over what was written in the old one's since the switch.
- Delete the local tag `pre-noreply` once the published history is settled: it holds the old commit address.
- Remove the compatibility links, once the Xfce session no longer reads them. Check for leftovers with `grep -ri devos`, outside the credits.

## Rollback

- Phases 1 and 2: a branch and some links. Check out the `pre-rename` tag and remove the links.
- Phase 3: restore the backed-up `/etc` files and re-enable the old units.
- Phase 4: the profile's tag; here, revert the merge commit.
