# Rename: DevOS → Scionux

**Status: phase 1 done** (2026-12-11) in `~/dev/scionux-session`, branch `rename-scionux`, tag `pre-rename` before it; `docs/CHANGELOG.md` has how it was checked. The running session still runs from `~/dev/devos-calamary`. Phase 2 written and tested on an invented home; it runs at the first login from the new folder. Phases 3 to 5 not started.

## Why

"DevOS" is too general: several other projects already use it, and it doesn't come up first in a web search. **Scionux** is *scion* (a cutting grafted onto existing rootstock that keeps growing: Linux grafted onto Macs Apple stopped supporting) + *-ux*.

What was checked on 2026-12-10:

- **Web:** no project or product uses the name.
- **Domains:** scionux.com, .org, .io and .dev are all unregistered. Register at least .org and .com before announcing.
- **GitHub:** `scionux` and `scionux-os` are both free.
- **Trademarks:** no "Scionux" mark found on public listing sites. Nearby software marks: SCIONY (US, class 42) and SCIONIQ (India, class 9). Confirm by hand on TMview, USPTO and WIPO in classes 9 and 42.

## Decisions (2026-12-11)

1. **Prefix: `sxn-`.** `scx` was dropped: sched_ext, the kernel's scheduler project, already ships `scx-scheds`, `scxctl` and `scx_*` in Arch. So commands, units and packages are `sxn-bar`, `sxn-dock`…; environment variables `SXN_*`; X properties `_SXN_*`. Paths and the product keep the full name: `~/.config/scionux`, `/var/lib/scionux`, `$XDG_RUNTIME_DIR/scionux-<display>`, `libscionux`, `lib/scionux.h`, `os-release` `ID=scionux`.
2. **The C prefix `dv_` / `DV_*` stays** for now, an internal detail; only the library's file and archive names change.
3. **Names:** this folder becomes `scionux-session`; the ISO profile (`devos-blueprint/devos`, `SalDevX/devos` on GitHub) becomes `scionux`.
4. **Scope:** this folder and the ISO profile (its skel, SDDM, Plymouth, installer modules and Xfce defaults). This machine's own Xfce setup and `/etc` stay as they are until the user asks (phase 3 waits).
5. **Timing:** now, before the session is packaged (the PKGBUILD would otherwise put the old names into `/usr/share/xsessions`, `/usr/bin` and the installer).

## Where the name appears (counted 2026-12-10)

| Where | What |
| --- | --- |
| This folder | 198 files mention it; 103 file and folder names; about 40 commands (`devos-bar`, `devos-dock`, `devos-agent`…); `libdevos`, `lib/devos.h`, `DEVOS_*` environment variables, X properties such as `_DEVOS_MEDIA`; the 6 skills in `agents/skills/` |
| Installed system | 10 commands in `/usr/bin`, plus `devos-rain` in `~/.local/bin`; 8 systemd units; ~35 files in `/etc` (sddm, plymouth, udev, modprobe, fonts, pacman hooks, `/etc/skel`, `os-release` with `ID=devos`); the `devos-aurora` Plymouth theme; the `devos-dwm.desktop` session |
| State | `~/.config/devos` (6 MB), `~/.cache/devos` (30 MB), `~/.local/state/devos`, `/var/lib/devos` (45 MB), `$XDG_RUNTIME_DIR/devos-*` |
| Other repositories | devos-rain, devos-aurora-splash, xfdashboard-dwm, devoslinux.org (GitHub), the Calamares branding and the ISO |
| Agents | the `~/.claude/skills/devos*` links into `agents/skills/` |

## Plan

### Phase 1: this folder (a branch, undone with one checkout)

1. Tag the current state `pre-rename`. Branch `rename-scionux` off the current branch.
2. A script, read before it runs, that:
   - `git mv`s every file and folder with devos in its name;
   - replaces text in this order: `DEVOS_` → `SXN_`, `DevOS` and `devOS` → `Scionux`, `devos-` → `sxn-`, then the remaining `devos` (paths, the runtime folder, `libdevos`, `devos.h`) → `scionux`;
   - leaves alone: the upstream clones (dwm, dwl, dwlb, Folio, llama.cpp, whisper.cpp), the credits in `LICENSE` and `themes/NOTICE`, and `dv_`;
   - lists every name it would change before changing anything, so oddities (a `devos` inside another word, a URL, the Folio theme path) are caught by eye.
3. Regenerate `wm/dwl/devos.patch` under its new name. Update `CLAUDE.md`, `README.md`, `docs/ROADMAP.md` and the skills.
4. Check: `make clean && make`, `make dwl`, the tests, and Xephyr screenshots compared with `compare -metric AE` against the `pre-rename` build. Nothing should change by a single pixel. Check that each binary is really new (`nm`, file times), as CLAUDE.md says.

### Phase 2: state

**Written 2026-12-11** in `session/sxn-migrate-state`, which both logins run first. Every step is safe at every login, since the old session, if used in between, writes some things again under the old names. What it does, beyond moving the four folders and linking the old names to them: `theme.name`, `alacritty.toml`, foot's include and the fuzzel and swaylock links; the account registries' paths and the dispatchers; the dock's pins; the four desktop files `sxn-dock` writes (removed, it writes them again), web apps (renamed, `X-Scionux-WebApp`, `Exec` on the new script, a fetched icon renamed) and games; the skills' old links. Tested on an invented home shaped like the real one: everything moved and rewritten, a second run changing nothing, the old session's writes put right by the next run, the user's own files left alone. Not run on the real home: that happens at the switch.

The user's own files, changed by hand with their approval (2026-12-11): `~/.config/picom.conf` (shared with Xfce) has the four `sxn-` window classes beside the `devos-` ones in `fade-exclude`; the mpv script `~/.config/mpv/scripts/devos-playing.lua` sets `_SXN_PLAYING` and `_DEVOS_PLAYING` (one `xprop` call each: it takes one `-set` a call), checked with a test pattern in Xephyr, playing and paused. Phase 5 can drop the old names from both.

The links at the old paths stay as long as the Xfce session reads them (`~/.config/devos/display.sh`, `panel-dynamic.sh`), so phase 5 waits for Xfce's own rename.

### The switch (between phases 2 and 3)

1. In the new folder: clone Folio, llama.cpp and whisper.cpp from the old folder's copies (nothing downloaded) and build them (`make folio`, `make ai`); CMake builds hold absolute paths, so they aren't copied.
2. `sudo session/install.sh` from the new folder: the login screen gets "dwm (Scionux)" and dwl from the new folder. The old "dwm (devos)" entry stays, running the old folder, as the fallback until phase 5.
3. Log out and log in to "dwm (Scionux)": the migration runs.
4. Copy the coding agent's memory for this project (`~/.claude/projects/` keys it by the folder's path).
5. Once settled: the old folder's worktree can be removed and the branch merged; the old folder stays until then as the fallback.


- What else carries the old name outside the repository (found in phase 1):
  - `theme.name` holding `devos` (now `scionux`), and the current theme link, which points into the old folder's `themes/devos`.
  - The dock's pins: `devos-terminal.desktop`, `devos-files.desktop` and the others are now `sxn-…`.
  - Web apps and games in `~/.local/share/applications/`: `devos-webapp-*` and `devos-game-*` files, the `X-DevOS-WebApp` key (now `X-Scionux-WebApp`), and `Exec` paths into the old folder.
  - The agent account registry's absolute paths (`~/.local/state/devos/agents/accounts/`), as the last migration rewrote them.
  - The skill links `~/.claude/skills/devos*` and `~/.agents/skills/devos*`: the linker now removes only stale `scionux*` links, so the migration removes the old ones.
  - The user's own mpv script sets `_DEVOS_PLAYING` (now `_SXN_PLAYING`): ask before changing it.
  - `~/.claude/projects/` keys an agent's memory by the folder's path: copy the old folder's memory when the session moves.

### Phase 3: the installed system (sudo; ask before each step)

1. Back up every `/etc` file that will change.
2. Install new units, sddm config, xsession, udev, modprobe, font and pacman hook files under the new names. The login entries: `sudo session/install.sh` from the new folder writes `sxn-dwm.desktop` and removes `devos-dwm.desktop`. `/usr/share/backgrounds/devos` becomes `/usr/share/backgrounds/scionux`. A DNS drop-in set from the panel is `20-devos-dns.conf` in `/etc/NetworkManager/conf.d/` and `/etc/systemd/resolved.conf.d/`: rename it, or `sxn-dns`'s DHCP won't remove it. Disable the old units, enable the new ones, then delete the old files.
3. Move `/var/lib/devos`. Change `/etc/os-release` to `NAME="Scionux"`, `ID=scionux`.
4. Keep `devos-*` links to the new `sxn-*` commands until everything has been tested.
5. **Last:** rename the Plymouth theme to `scionux-aurora` and rebuild the initramfs. This is the only step that can stop the machine from booting, so keep a fallback boot entry ready.

### Phase 4: the ISO profile (`devos-blueprint/devos` → `scionux`)

Done like phase 1: a tag, a branch, the same script with its list read first. What it holds:

- Calamares: `branding/devos`, the `devossetup`, `devoscleanup` and `copyairootfs` modules (keep their in-sync note with `installer/install.sh`), the `devosnetwork` page and its source in `src/calamares-devosnetwork`, `/usr/local/bin/devos-calamares`, the autostart entry.
- SDDM: the `devos` theme, `sddm.conf.d/devos.conf`, `/var/lib/devos/faces` and `sddm-wallpaper.jpg`, the `devos-sddm-*-sync` helpers.
- `os-release`, Plymouth (`devos-aurora`), the boot menus (`grub`, `syslinux`, `efiboot`), `profiledef.sh` (ISO name, label, publisher), `/etc/skel` with its Xfce defaults, `devos-firstboot.service`, the pacman hooks, udev and modprobe files.
- The blueprint's README, `DEVOS-BLUEPRINT.md`, the installer animation, the site's live preview link.
- Check: the ISO builds (`tools/build-iso.sh`; its output and pacman cache are on the other SSD), boots in a VM, installs through Calamares and `install.sh`, and the installed system logs in to Xfce with the new names. `grep -ri devos` finds only credits.
- Then rename `SalDevX/devos` to `SalDevX/scionux` on GitHub (it redirects the old name) and update the blueprint's `.gitmodules`.

### Phase 4b: the rest of the outside world

- devos-rain, devos-aurora-splash, xfdashboard-dwm.
- Rename the site's GitHub repository (GitHub redirects the old name) and move it to scionux.org. Make devoslinux.org a 301 redirect so search ranking carries over.
- Update the skill links in `~/.claude/skills`.

### Phase 5: clean up (after about a week of normal use)

- Remove the old login entry, `/usr/share/xsessions/devos-dwm.desktop` (the old folder's fallback), and then the old folder. First make `~/dev/scionux-session` the repository itself: today it is a worktree whose `.git` is a file pointing into `~/dev/devos-calamary/.git`, so deleting the old folder would take its history with it.
- Remove the compatibility links, once the Xfce session no longer reads them. Check for leftovers with `grep -ri devos`, outside the credits.

## Rollback

- Phases 1 and 2: a branch and some links. Check out the `pre-rename` tag and remove the links.
- Phase 3: restore the backed-up `/etc` files and re-enable the old units.
