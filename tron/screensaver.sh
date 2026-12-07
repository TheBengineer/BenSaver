#!/bin/sh
# Screensaver launcher, started by idle_saver.py. While Tron runs it:
#   - pauses the desktop's pcmanfm-qt desktop window (it stacks above the saver on LXQt),
#   - minimizes the Claude and qterminal windows (they cover the screen above the saver),
# then restores all of it when Tron exits or the saver is stopped.
DIR=$(cd "$(dirname "$0")" && pwd)
HIDDEN=""

restore_desktop() {
    pgrep -x pcmanfm-qt >/dev/null 2>&1 || pcmanfm-qt --desktop --profile=lxqt >/dev/null 2>&1 &
}

restore_windows() {
    [ -n "$HIDDEN" ] && python3 "$DIR/iconify.py" show $HIDDEN >/dev/null 2>&1
    HIDDEN=""
}

child=""
stop() {
    [ -n "$child" ] && kill "$child" 2>/dev/null
    restore_windows
    restore_desktop
    exit 0
}
trap stop INT TERM HUP

pgrep -x pcmanfm-qt | xargs -r kill 2>/dev/null
HIDDEN="$(python3 "$DIR/iconify.py" hide claude 2>/dev/null) $(python3 "$DIR/iconify.py" hide qterminal 2>/dev/null)"

"$DIR/tron_web" --fullscreen --screensaver "$@" &
child=$!
wait "$child"
restore_windows
restore_desktop
