---
name: devos-diagnose-crash
description: >
  Diagnose why a program crashed on a DevOS machine, from a systemd-coredump core dump, the journal and the
  session's own log: an app, or one of DevOS's own programs (the bar, dock, notifications, lock, menus,
  dwm itself) or the whole session ending. Use when a process has segfaulted, aborted, dumped core or
  disappeared, when the bar or dock is gone, or when the user was sent back to the login screen. Triggers:
  crash, segfault, SIGSEGV, SIGABRT, core dump, coredumpctl, "why did X crash", "X keeps crashing", "the bar
  disappeared", "dwm crashed", "logged me out", backtrace. Omarchy's omarchy-diagnose-crash, for DevOS.
---

# Diagnosing a crash

Work from evidence. The goal is an honest account of what happened, not a
plausible-sounding story.

## First: did anything crash?

On this machine, "it crashed" has more than once been something else:

- **The session ended.** Killed from a text console (Ctrl + Alt + F-key), or
  quit with Ctrl + Alt + Backspace, it looks like a crash from the login screen.
  Look in the journal for how the session ended
  (`journalctl --user -b -o short-iso | grep -i -E 'dwm|session|logout'`, and
  `loginctl list-sessions`), and in the session's log,
  `~/.local/state/devos/dwm.log`, which every program the session starts writes
  to.
- **The screen locked or blanked.** After 5 idle minutes, and before sleep, the
  lock comes up; once it was taken for a crash. A lock that refuses the right
  password after three wrong ones is `pam_faillock` (10 minutes), and says so
  under the field.
- **A program was closed on purpose.** `devos-dwm-lock` closes menus, panels and
  pickers before locking.

## Establish the facts

`coredumpctl list` shows what dumped core, when, and whether it's a one-off or a
pattern: repeated crashes of one program, or several dying together, point
somewhere different than a single failure does. `coredumpctl info <pid>` is the
starting point; beside the backtrace, note the **command line**, which usually
shows what the program was working on.

DevOS's own programs live in the DevOS folder
(`devos=$(dirname "$(dirname "$(realpath "$(command -v devos-theme)")")")`):
`dwm/dwm`, `bar/devos-bar`, `dock/devos-dock`, `notify/devos-notify` and the
rest. If the crash is one of them, `git -C "$devos" log -3 --format='%h %ci %s'`
and the binary's time (`stat -c %y`) say which code was running: a binary
newer than the login that started it isn't the one that crashed (rebuilt
programs run only after a new login).

## Rule out the boring causes first

Resource exhaustion before blaming the program: `free -h`, and the journal for
OOM kills (`journalctl -k -b | grep -i -E 'out of memory|oom'`). A process the
OOM killer ended is not a bug in that process.

## Correlate against the timeline

The crash's time is the most underused evidence. Compare it against:

- **The session log** and the journal around that moment
  (`journalctl -b --since '<time> - 1 min' --until '<time> + 1 min'`), for
  warnings from the same or neighbouring processes.
- **Files' times.** A file or folder changed in the same second as the crash
  suggests what triggered it (a theme switch writes `~/.local/state/devos/theme/`;
  a wallpaper change, the lock's cache).
- **Recent updates**: `grep -E 'upgraded|installed' /var/log/pacman.log | tail`.
  A crash that starts right after an update points at the update.
- **Recent DevOS changes**: `git -C "$devos" log --since '<a day before>'`.

## Read the whole core, not just frame 0

Other threads' stacks show what was in flight (an image decoder, a D-Bus call, a
GPU queue), which often explains the trigger even when the crashing frame can't
be named. Note any third-party code in the process (plugins, extensions,
out-of-tree drivers), but don't blame it without evidence that it's involved.

## Symbolize when you can

Arch runs a public debuginfod server for its packages:

```bash
core=$(mktemp -t crash-XXXXXX.core)
trap 'rm -f "$core"' EXIT
coredumpctl dump <pid> --output="$core"
DEBUGINFOD_URLS="https://debuginfod.archlinux.org" \
  gdb -q <executable> "$core" -batch -ex 'set debuginfod enabled on' -ex 'thread apply all bt'
```

DevOS's own programs are built `-O2` without debug symbols. Rebuild the same
commit with them in a scratch copy (never over the running binary) and load the
core with that build; compiling with `-g` doesn't change the code, so the
addresses line up:

```bash
git -C "$devos" worktree add /tmp/devos-debug <commit>   # the commit that was running
CFLAGS='-O2 -g' make -C /tmp/devos-debug/<program>     # in the environment, so the Makefile adds its own
gdb -q /tmp/devos-debug/<program>/<binary> "$core" -batch -ex 'thread apply all bt full'
git -C "$devos" worktree remove --force /tmp/devos-debug
```

For dwm itself, run `tools/fetch-upstream` in the worktree first (dwm's source
isn't in the repository), add `-g` after `-Os` on `CFLAGS` in its
`dwm/config.mk`, and `make -C /tmp/devos-debug/dwm`. A core is a verbatim copy of the process's memory and
can hold passwords, tokens and private documents: write it to a fresh `mktemp`
path, as above, and delete it when done.

Many packages publish no debug symbols. When frames stay unresolved, say so:
never invent function names to fill the gap. An unsymbolized stack still has
shape: which library each frame is in, and whether it died in a signal handler,
a main loop or a worker thread.

## Report

1. What crashed, and what it was doing at the time.
2. The most likely mechanism, separating what the evidence **proves** from what
   you are **inferring**.
3. Whether any user data was lost, and where it can be recovered from. Check the
   trash (`~/.local/share/Trash`) before concluding anything is gone.
4. Whether it is likely to happen again, and what would avoid or fix it. For one
   of DevOS's own programs, a fix is a change in the DevOS folder, following its
   `CLAUDE.md`, and only when the user asks for it.

Be straight about the limits of the evidence. If the cause is genuinely unclear,
say so rather than assembling confidence out of guesswork.

**Leave the system as you found it.** Diagnosis reads; it doesn't fix, tidy or
reconfigure. The only thing to clean up is your own: the core you extracted and
any scratch worktree.
