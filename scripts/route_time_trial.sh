#!/usr/bin/env bash
# The headless route bot: from boot to a Time Trial at Phakisa and a whole lap ridden by the autopilot
# (runtime/mgp4_bot.cpp), from the pit exit across the timing line, round the circuit and across the line again,
# recording the race state at every frame and comparing it with the last good run's.
#   scripts/route_time_trial.sh [out dir]   (default build/route_tt)
# Fresh memory cards in memory (no --card-dir): no save is read or written.
#
# The route (game frames; the pad script holds each button for the frames after the slash):
#    1000-2500  scripts/routes/main_menu.txt: the title, the three first-run questions, the main menu (~2850)
#    2900  CROSS   Single Player
#    3000, 3040    DOWN twice: Time Trial;  3100 CROSS
#    3500  CROSS   class MotoGP;  3800 CROSS: the bike (Yamaha YZR-M1, the defaults)
#    4100  CROSS   Phakisa, dry, the defaults;  4400 DOWN, 4450 CROSS: the trail image of RD S-Yamada's 1:30.716
#    4750  CROSS   the track (on the pit exit by ~4900)
#    4900-         the autopilot: Cross (throttle), Square (brake), the left stick
# The line the autopilot follows is made once from the player's disc and kept in the out dir (not in the repository):
# 1. cpu.line: an Arcade race at Phakisa (scripts/routes/race.txt) to frame 17000, CPU rider 2 traced; its lap from
#    frame 8600 (tools/mgp4_route_line.py). Good enough from the pit exit to the timing line only.
# 2. trail.line: the route on cpu.line to frame 6700 (the timing line crossed at ~5840; the trail image, RD S-Yamada's
#    lap, is then built in RAM) and a RAM dump; the trail image's points (tools/mgp4_route_line.py --trail).
# 3. The route on trail.line (MGP4_BOT_BEND=16): the timing line crossed at frame 5830, the lap (about 1:58) done at
#    frame 12900; the run ends at 13000.
# Checkpoints captured (window build, hidden): 2850 the main menu, 4190 the trail images, 4400 RD S-Yamada's chosen,
# 5000 on the track, 6000 the start straight, 7000 8500 9990 11500 round the lap, 12990 lap 2 (the HUD: the course record 1:57.838).
# The trace (state.trace) is compared with baseline.trace, the last good run's (kept in the out dir: the first run
# makes it; delete it to take a new run as the baseline).
source "$(dirname "$0")/common.sh"
cd "$ROOT"
OUT="${1:-$ROOT/build/route_tt}"
LAST=13000
mkdir -p "$OUT"
rm -f "$OUT"/frame_*.png
HEADLESS="$GAME_BUILD/mgp4-headless$EXE"
WINDOW="$GAME_BUILD/motogp4$EXE"
[ -x "$HEADLESS" ] && [ -x "$WINDOW" ] || { echo "missing $HEADLESS or $WINDOW; run scripts/build_runtime.sh"; exit 1; }
PAD="$OUT/time_trial.pad"
printf '%s' "$(cat scripts/routes/main_menu.txt),2900:CROSS/8,3000:DOWN/6,3040:DOWN/6,3100:CROSS/8,3500:CROSS/8,3800:CROSS/8,4100:CROSS/8,4400:DOWN/6,4450:CROSS/8,4750:CROSS/8" > "$PAD"
# The engine writes a default input.ini where there is none: here, not in the player's folder.
export PS2X_INPUT_CONFIG="$OUT/input.ini"
export MGP4_BOT_FROM=4900

if [ ! -s "$OUT/trail.line" ]; then
    if [ ! -s "$OUT/cpu.line" ]; then
        echo "route: recording the CPU riders' line (an Arcade race, CPU rider 2)"
        MGP4_TRACE_STATE="$OUT/arcade.trace" MGP4_TRACE_RIDER=2 "$HEADLESS" --quiet --pad-script scripts/routes/race.txt \
            --frames 17000 > "$OUT/arcade.log" 2>&1 || true
        "$PYTHON" -I tools/mgp4_route_line.py "$OUT/arcade.trace" "$OUT/cpu.line" 8600
    fi
    echo "route: reading the trail image's line"
    MGP4_BOT="$OUT/cpu.line" "$HEADLESS" --quiet --pad-script "$PAD" --frames 6700 --dump-ram "$OUT/trail.ram" \
        > "$OUT/trail.log" 2>&1 || true
    "$PYTHON" -I tools/mgp4_route_line.py --trail "$OUT/trail.ram" "$OUT/trail.line"
    rm -f "$OUT/trail.ram" "$OUT/arcade.trace"
fi

export MGP4_BOT="$OUT/trail.line" MGP4_BOT_BEND=16
caps=()
for f in 2850 4190 4400 5000 6000 7000 8500 9990 11500 12990; do caps+=(--capture-frame "$f"); done
MGP4_TRACE_STATE="$OUT/state.trace" "$HEADLESS" --quiet --pad-script "$PAD" --frames "$LAST" > "$OUT/route.log" 2>&1 || true
grep -q "end=frame limit $LAST reached" "$OUT/route.log" || { grep "end=" "$OUT/route.log"; echo "route: the run did not reach frame $LAST"; exit 1; }
"$WINDOW" --hidden --quiet --pad-script "$PAD" --frames "$LAST" --capture-dir "$OUT" "${caps[@]}" > "$OUT/capture.log" 2>&1 || true
ls "$OUT"/frame_*.png
# The lap: the bike across the timing line (x about 6, z from + to -) twice, at least 4000 frames apart.
"$PYTHON" -I - "$OUT/state.trace" <<'EOF'
import sys
prev, cross = None, []
for l in open(sys.argv[1]):
    if l.startswith("#"):
        continue
    p = l.split()
    f, x, z = int(p[0]), float(p[1]), float(p[3])
    if f > 4900 and prev is not None and prev >= 0 > z and abs(x - 6) < 20:
        cross.append(f)
    prev = z
print(f"route: the timing line crossed at frames {cross}")
if len(cross) < 2 or cross[1] - cross[0] < 4000:
    sys.exit("route: no whole lap")
t = (cross[1] - cross[0]) / 60
print(f"route: a lap in {cross[1] - cross[0]} frames ({int(t // 60)}:{t % 60:06.3f})")
EOF
if [ -s "$OUT/baseline.trace" ]; then
    "$PYTHON" -I tools/mgp4_route_compare.py "$OUT/baseline.trace" "$OUT/state.trace"
else
    cp "$OUT/state.trace" "$OUT/baseline.trace"
    echo "route: no baseline yet; this run's trace is now the baseline"
fi
