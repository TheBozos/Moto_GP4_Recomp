"""mgp4_route_line.py <trace> <out line> [from frame]: one lap of a CPU rider's line from a state trace.

The trace is MGP4_TRACE_STATE's (runtime/mgp4_bot.cpp) with MGP4_TRACE_RIDER set to a CPU rider. From `from` (default:
1500 frames after the rider first moves, well into the race), the rider's positions until it is back where it was,
going the same way, after at least 300 world units: "x z speed" lines (speed in world units a frame, smoothed), one
point every unit or so. MGP4_BOT follows it. The line is made from the player's own disc at build time: not kept in
the repository.
"""
import math
import sys


def main():
    trace, out = sys.argv[1], sys.argv[2]
    pts = []
    for line in open(trace):
        if line.startswith("#"):
            continue
        p = line.split()
        pts.append((int(p[0]), float(p[5]), float(p[6])))
    moving = next(i for i in range(1, len(pts)) if math.hypot(pts[i][1] - pts[i - 1][1], pts[i][2] - pts[i - 1][2]) > 0.05)
    start = int(sys.argv[3]) if len(sys.argv) > 3 else pts[moving][0] + 1500
    i0 = next(i for i, p in enumerate(pts) if p[0] >= start)
    hx, hz = pts[i0 + 10][1] - pts[i0][1], pts[i0 + 10][2] - pts[i0][2]
    travelled, end = 0.0, None
    for i in range(i0 + 1, len(pts)):
        travelled += math.hypot(pts[i][1] - pts[i - 1][1], pts[i][2] - pts[i - 1][2])
        if travelled > 300 and math.hypot(pts[i][1] - pts[i0][1], pts[i][2] - pts[i0][2]) < 4.0:
            dx, dz = pts[min(i + 10, len(pts) - 1)][1] - pts[i][1], pts[min(i + 10, len(pts) - 1)][2] - pts[i][2]
            if dx * hx + dz * hz > 0:
                end = i
                break
    if end is None:
        sys.exit(f"{trace}: the rider is not back at frame {pts[i0][0]}'s place in the trace")
    lap = pts[i0:end + 1]
    speed = [math.hypot(lap[k][1] - lap[k - 1][1], lap[k][2] - lap[k - 1][2]) for k in range(1, len(lap))]
    speed = [speed[0]] + speed
    smooth = [sum(speed[max(0, k - 15):k + 16]) / len(speed[max(0, k - 15):k + 16]) for k in range(len(speed))]
    kept, last = [], None
    for (f, x, z), v in zip(lap, smooth):
        if last is None or math.hypot(x - last[0], z - last[1]) >= 1.0:
            kept.append((x, z, v))
            last = (x, z)
    with open(out, "w") as o:
        for x, z, v in kept:
            o.write(f"{x:.3f} {z:.3f} {v:.4f}\n")
    print(f"{out}: {len(kept)} points, frames {lap[0][0]}-{lap[-1][0]} ({lap[-1][0] - lap[0][0]} frames), "
          f"{travelled:.0f} units")


if __name__ == "__main__":
    main()
