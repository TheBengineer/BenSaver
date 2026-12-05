#!/bin/sh
# Screensaver launcher for xscreensaver: pauses the desktop's pcmanfm-qt desktop window
# (it stacks above the saver on LXQt and hides it), runs tron_web fullscreen, then restores the desktop.
DIR=$(cd "$(dirname "$0")" && pwd)

restore_desktop() {
    pgrep -x pcmanfm-qt >/dev/null 2>&1 || pcmanfm-qt --desktop --profile=lxqt >/dev/null 2>&1 &
}

child=""
stop() {
    [ -n "$child" ] && kill "$child" 2>/dev/null
    restore_desktop
    exit 0
}
trap stop INT TERM HUP

pgrep -x pcmanfm-qt | xargs -r kill 2>/dev/null
"$DIR/tron_web" --fullscreen "$@" &
child=$!
wait "$child"
restore_desktop
