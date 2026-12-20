# notifytools

Small desktop-notification helpers, in C, talking D-Bus directly (no notify-send process, no
Python start-up).

- **claude-notify**: desktop notifications for [Claude Code](https://claude.com/claude-code)
  hooks: "Claude finished" on the Stop hook, "Claude asks" on a permission prompt. A click
  focuses the terminal or editor the session runs in. About 10 ms per hook. See
  `examples/claude-settings.json`.

  One notification per Claude session: "Claude finished" replaces a "Claude asks" that is
  still on screen instead of stacking under it. A "Claude asks" waits 4 seconds first and is
  dropped if the session moved on meanwhile (the transcript changed because you answered at
  the keyboard or the prompt was approved automatically, or a newer event of the session came
  in). Set the wait with `CLAUDE_NOTIFY_ASK_DELAY_MS` (milliseconds, `0` posts at once). Run
  the hooks with `"async": true` so the wait never holds Claude Code up. The last notification
  id of each session is kept in `$XDG_RUNTIME_DIR/claude-notify/<session_id>.state`; files
  older than a day are removed by the next run. Without `XDG_RUNTIME_DIR` or a session id in
  the hook input, every event posts its own notification at once, as in 0.1.
- **bt-notify**: a notification when a Bluetooth device connects or disconnects (BlueZ).
- **rice-notify-hold**: for people who run two desktop sessions of one account on two VTs.
  While you are on the other session, notifications of this one are held silently
  ([swaync](https://github.com/ErikReider/SwayNotificationCenter) Do-Not-Disturb); when you
  come back they are shown again in order, or summed up in one toast when there were many.
  Your own Do-Not-Disturb is respected, critical notifications are never touched. See the top
  of `src/rice-notify-hold.c` and `examples/swaync-hook.sh`.

## Build

Needs gcc, make, jansson, systemd (libsystemd).

    make check                                 # unit tests under ASan + UBSan
    make install-flat DEST=~/.local/lib/notifytools   # one directory in your home
    sudo make install PREFIX=/usr/local             # or system-wide (links in bin/)

The build is strict on purpose (`strict.mk`): every warning is an error, the static analyzer
runs, the binaries are hardened.

## Packaging

`packaging/PKGBUILD` builds the tagged release for Arch Linux (`makepkg -si` in that folder).

## Licence

Copyright (C) 2026 Côme Plantin-Carrenard

GPL-3.0-or-later (see `LICENSE`).

I use these every day and keep them maintained. No guarantees, patches welcome.
