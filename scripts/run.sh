#!/usr/bin/env bash
# The headless runner: scripts/run.sh [--frames N] [...]; ROTK_WINDOW_RUN=1 runs the window build instead.
source "$(dirname "$0")/common.sh"
cd "$ROOT"
BIN="$GAME_BUILD/rotk-headless$EXE"
[ -n "${ROTK_WINDOW_RUN:-}" ] && BIN="$GAME_BUILD/rotk$EXE"
[ -x "$BIN" ] || { echo "missing $BIN; run scripts/build_runtime.sh first"; exit 1; }
exec "$BIN" "$@"
