# notifytools

Small desktop-notification helpers, in C, talking D-Bus directly (no notify-send process, no
Python start-up).

- **claude-notify**: desktop notifications for [Claude Code](https://claude.com/claude-code)
  hooks: "Claude finished" on the Stop hook, "Claude asks" on a permission prompt. A click
  focuses the terminal or editor the session runs in. About 10 ms per hook. See
  `examples/claude-settings.json`.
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
