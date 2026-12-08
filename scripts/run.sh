#!/usr/bin/env bash
# The headless runner: scripts/run.sh [--frames N] [...]; MGP4_WINDOW_RUN=1 runs the window build instead.
source "$(dirname "$0")/common.sh"
cd "$ROOT"
BIN="$GAME_BUILD/mgp4-headless$EXE"
[ -n "${MGP4_WINDOW_RUN:-}" ] && BIN="$GAME_BUILD/motogp4$EXE"
[ -x "$BIN" ] || { echo "missing $BIN; run scripts/build_runtime.sh first"; exit 1; }
exec "$BIN" "$@"
