#!/bin/sh
# swaync "scripts" hook, run-on receive (config.json):
#   "scripts": { "hold": { "exec": "~/.config/swaync/swaync-hook.sh", "run-on": "receive" } }
# While the user is on the other session, the notification is noted for later (no sound).
# Back here, the re-sent batch makes one sound, not one per notification.
HOLD=${NOTIFYTOOLS_DIR:-$HOME/.local/lib/notifytools}/rice-notify-hold
if [ -e "${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/rice-notify/away" ]; then
    "$HOLD" record
    exit 0
fi
"$HOLD" quiet && exit 0
# ... play your notification sound here ...
exit 0
