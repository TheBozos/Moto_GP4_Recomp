"""mgp4_route_compare.py <baseline trace> <new trace>: where two runs of a route bot first part.

The traces are MGP4_TRACE_STATE's (runtime/mgp4_bot.cpp): one line a frame of the race state. The runner is
deterministic (the same input gives the same game RAM), so a good build reproduces the last good run's trace exactly;
the first frame that differs is where a change to the port shows. Exit status 0 when they agree on every frame both
have, 1 otherwise.
"""
import sys


def rows(path):
    out = {}
    for line in open(path):
        if line.startswith("#") or not line.strip():
            continue
        frame, rest = line.split(" ", 1)
        out[int(frame)] = rest.rstrip("\n")
    return out


def main():
    base, new = rows(sys.argv[1]), rows(sys.argv[2])
    common = sorted(set(base) & set(new))
    if not common:
        print("no frame in common")
        return 1
    names = ["player_x", "player_y", "player_z", "speed_kmh", "rider_x", "rider_z", "riders_hash"]
    for f in common:
        if base[f] != new[f]:
            a, b = base[f].split(), new[f].split()
            fields = [n for n, x, y in zip(names, a, b) if x != y]
            print(f"frame {f}: the runs part ({', '.join(fields)})")
            print(f"  baseline {base[f]}")
            print(f"  new      {new[f]}")
            return 1
    print(f"the same on all {len(common)} frames in common ({common[0]}-{common[-1]})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
