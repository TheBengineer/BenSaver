#!/usr/bin/env bash
# Launch BenSaver fullscreen. Extra args are passed through (e.g. --scene swarm).
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
PY="$DIR/.venv/bin/python"
[ -x "$PY" ] || PY="python3"
exec "$PY" "$DIR/bensaver.py" "$@"
