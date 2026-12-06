#!/usr/bin/env bash
# Installs BenSaver: builds the Tron screensaver and sets it to start after idle time.
#
#   ./install.sh                     build Tron, start it on idle (5 minutes), at login
#   ./install.sh --idle-minutes 10   change the idle time
#   ./install.sh --python            also set up the Python screensaver in .venv
#   ./install.sh --no-autostart      build only; do not add the login autostart
#
# Nothing here needs root. Missing system packages are listed with the command to install
# them; run that yourself if you want them.
set -e

DIR="$(cd "$(dirname "$0")" && pwd)"
IDLE_MINUTES=5
AUTOSTART=1
PYTHON=0

while [ $# -gt 0 ]; do
    case "$1" in
        --idle-minutes) IDLE_MINUTES="$2"; shift ;;
        --python) PYTHON=1 ;;
        --no-autostart) AUTOSTART=0 ;;
        -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

say() { printf '\n== %s\n' "$*"; }
missing=""

say "Checking build tools and libraries"
for tool in gcc make python3; do
    command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
done
for header in X11/Xlib.h GL/gl.h; do
    [ -f "/usr/include/$header" ] || missing="$missing (header $header)"
done
[ -e /usr/lib/x86_64-linux-gnu/libXss.so.1 ] || [ -e /usr/lib/libXss.so.1 ] || missing="$missing libxss1"
RAYLIB="${RAYLIB:-$HOME/.local}"
if [ ! -f "$RAYLIB/include/raylib.h" ] || [ ! -f "$RAYLIB/lib/libraylib.a" ]; then
    echo "raylib not found under $RAYLIB (need include/raylib.h and lib/libraylib.a)."
    echo "  Build and install raylib (5.x or later) from https://github.com/raysan5/raylib"
    echo "  into $RAYLIB (headers in include/, library in lib/), or set RAYLIB=/path/to/prefix."
    missing="$missing raylib"
fi
if [ -n "$missing" ]; then
    echo "Missing:$missing"
    echo "Install the system packages with (run this yourself, it needs sudo):"
    echo "  sudo apt install -y build-essential python3-venv libx11-dev libgl-dev libxss1"
    echo "Then rerun ./install.sh."
    exit 1
fi
echo "OK (raylib at $RAYLIB)"

say "Building tron_web"
make -C "$DIR/tron" RAYLIB="$RAYLIB"
chmod +x "$DIR/tron/screensaver.sh" "$DIR/tron/idle_saver.py" "$DIR/tron/iconify.py"

if [ "$PYTHON" = 1 ]; then
    say "Setting up the Python screensaver"
    python3 -m venv "$DIR/.venv"
    "$DIR/.venv/bin/pip" install -r "$DIR/requirements.txt"
fi

if [ "$AUTOSTART" = 1 ]; then
    say "Starting Tron after $IDLE_MINUTES minute(s) idle, at login"
    mkdir -p "$HOME/.config/autostart"
    rm -f "$HOME/.config/autostart/idle-saver-tron.desktop"   # entry from earlier manual setup
    cat > "$HOME/.config/autostart/bensaver-idle.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=BenSaver idle screensaver
Comment=Starts the Tron screensaver after idle time
Exec=python3 $DIR/tron/idle_saver.py --idle-seconds $((IDLE_MINUTES * 60))
X-GNOME-Autostart-enabled=true
EOF
    echo "Wrote ~/.config/autostart/bensaver-idle.desktop"
    echo "Start it now without logging out:"
    echo "  (cd $DIR/tron && nohup python3 idle_saver.py --idle-seconds $((IDLE_MINUTES * 60)) >/dev/null 2>&1 &)"
fi

say "Done"
echo "Run it now:   $DIR/tron/screensaver.sh"
echo "Test window:  $DIR/tron/tron_web --windowed --hud"
