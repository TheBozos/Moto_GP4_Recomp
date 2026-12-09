"""mgp4_route_line.py <trace> <out line> [from frame]: one lap of a CPU rider's line from a state trace.
mgp4_route_line.py --trail <RAM dump> <out line>: the Time Trial trail image's lap (the racing line) from a RAM dump.

The trail image (the purple line of a recorded lap, drawn on the track in a Time Trial) is built in RAM once the bike
crosses the timing line, about 3 points a frame: a strip of 48-byte points from 0x15cd450, each the strip's left edge,
its right edge and its middle (x, y, z floats, a thousandth of a world unit), about 2.4 units apart, from the timing
line round the whole lap (Phakisa: 1759 points, 4148 units, by frame 6700 of scripts/route_time_trial.sh). Its middles
are the line written. The CPU riders' line (the first form) is only good enough to reach the timing line: they crawl
through the first hairpin.

The trace is MGP4_TRACE_STATE's (runtime/mgp4_bot.cpp) with MGP4_TRACE_RIDER set to a CPU rider. From `from` (default:
1500 frames after the rider first moves, well into the race), the rider's positions until it is back where it was,
going the same way, after at least 300 world units: "x z speed" lines (speed in world units a frame, smoothed), one
point every unit or so. MGP4_BOT follows it. The line is made from the player's own disc at build time: not kept in
the repository.
"""
import math
import struct
import sys


def trail(ram_path, out):
    ram = open(ram_path, "rb").read()
    pts, a = [], 0x15cd450
    while True:
        left, right = struct.unpack_from("<3f", ram, a), struct.unpack_from("<3f", ram, a + 12)
        if not all(v == v and abs(v) < 1e7 for v in left + right) or not 100 < math.dist(left, right) < 600:
            break
        pts.append(((left[0] + right[0]) / 2000, (left[2] + right[2]) / 2000))
        a += 48
    if len(pts) < 100:
        sys.exit(f"{ram_path}: no trail image at 0x15cd450")
    length = sum(math.dist(pts[i], pts[i - 1]) for i in range(1, len(pts)))
    with open(out, "w") as f:
        f.writelines(f"{x:.3f} {z:.3f} 0\n" for x, z in pts)
    print(f"{out}: {len(pts)} points, {length:.0f} units (the trail image)")


def main():
    if sys.argv[1] == "--trail":
        return trail(sys.argv[2], sys.argv[3])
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
