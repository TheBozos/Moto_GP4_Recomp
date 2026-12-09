#!/usr/bin/env bash
# The headless route bot, first stage: from boot to a Time Trial at Phakisa, the out-lap from the pit exit ridden by
# the autopilot (runtime/mgp4_bot.cpp) across the timing line, recording the race state at every frame and comparing
# it with the last good run's.
#   scripts/route_time_trial.sh [out dir]   (default build/route_tt)
# Fresh memory cards in memory (no --card-dir): no save is read or written.
#
# 1. The line: an Arcade race at Phakisa (scripts/routes/race.txt) run to frame 17000 with CPU rider 2 traced
#    (MGP4_TRACE_RIDER=2); tools/mgp4_route_line.py takes its lap from frame 8600 (made once, kept in the out dir).
# 2. The route (game frames; the pad script holds each button for the frames after the slash):
#    1000-2500  scripts/routes/main_menu.txt: the title, the three first-run questions, the main menu (~2850)
#    2900  CROSS   Single Player
#    3000, 3040    DOWN twice: Time Trial;  3100 CROSS
#    3500  CROSS   class MotoGP;  3800 CROSS: the bike (Yamaha YZR-M1, the defaults)
#    4100  CROSS   Phakisa, dry, the defaults;  4400 DOWN, 4450 CROSS: the trail image of RD S-Yamada's 1:30.716
#    4750  CROSS   the track (on the pit exit by ~4900)
#    4900-         the autopilot: Cross (throttle), Square (brake), the left stick; through the infield, up the
#                  start straight, the timer starts at about frame 6100 (the bot runs to the top hairpin, ~6250)
# Checkpoints captured (window build, hidden): 2850 the main menu, 4190 the trail images, 4400 RD S-Yamada's chosen,
# 5000 on the track, 6000 the start straight, 6190 the timer running with the trail image shown.
# The trace (state.trace) is compared with baseline.trace, the last good run's (kept in the out dir: the first run
# makes it; delete it to take a new run as the baseline).
source "$(dirname "$0")/common.sh"
cd "$ROOT"
OUT="${1:-$ROOT/build/route_tt}"
LAST=6200
mkdir -p "$OUT"
rm -f "$OUT"/frame_*.png
HEADLESS="$GAME_BUILD/mgp4-headless$EXE"
WINDOW="$GAME_BUILD/motogp4$EXE"
[ -x "$HEADLESS" ] && [ -x "$WINDOW" ] || { echo "missing $HEADLESS or $WINDOW; run scripts/build_runtime.sh"; exit 1; }

if [ ! -s "$OUT/phakisa.line" ]; then
    echo "route: recording the line (an Arcade race, CPU rider 2)"
    MGP4_TRACE_STATE="$OUT/arcade.trace" MGP4_TRACE_RIDER=2 "$HEADLESS" --quiet --pad-script scripts/routes/race.txt \
        --frames 17000 > "$OUT/arcade.log" 2>&1
    python -I tools/mgp4_route_line.py "$OUT/arcade.trace" "$OUT/phakisa.line" 8600
fi

PAD="$OUT/time_trial.pad"
printf '%s' "$(cat scripts/routes/main_menu.txt),2900:CROSS/8,3000:DOWN/6,3040:DOWN/6,3100:CROSS/8,3500:CROSS/8,3800:CROSS/8,4100:CROSS/8,4400:DOWN/6,4450:CROSS/8,4750:CROSS/8" > "$PAD"
export MGP4_BOT="$OUT/phakisa.line" MGP4_BOT_FROM=4900
caps=()
for f in 2850 4190 4400 5000 6000 6190; do caps+=(--capture-frame "$f"); done
MGP4_TRACE_STATE="$OUT/state.trace" "$HEADLESS" --quiet --pad-script "$PAD" --frames "$LAST" > "$OUT/route.log" 2>&1 || true
grep -q "end=frame limit $LAST reached" "$OUT/route.log" || { grep "end=" "$OUT/route.log"; echo "route: the run did not reach frame $LAST"; exit 1; }
"$WINDOW" --hidden --quiet --pad-script "$PAD" --frames "$LAST" --capture-dir "$OUT" "${caps[@]}" > "$OUT/capture.log" 2>&1 || true
ls "$OUT"/frame_*.png
# The timer runs from the line: the bike past the start straight's middle (z < 0, the line's way) at speed.
python -I - "$OUT/state.trace" <<'EOF'
import sys
last = [l.split() for l in open(sys.argv[1]) if not l.startswith("#")][-1]
x, z, kmh = float(last[1]), float(last[3]), float(last[4])
print(f"route: frame {last[0]}: the bike at ({x:.1f}, {z:.1f}), {kmh:.0f} km/h")
sys.exit(0 if z < 0 and kmh > 60 else 1)
EOF
if [ -s "$OUT/baseline.trace" ]; then
    python -I tools/mgp4_route_compare.py "$OUT/baseline.trace" "$OUT/state.trace"
else
    cp "$OUT/state.trace" "$OUT/baseline.trace"
    echo "route: no baseline yet; this run's trace is now the baseline"
fi
