"""mgp4_sample_report.py <samples> <exe> [count]: the functions MGP4_SAMPLE's samples fell in, most first.

MGP4_SAMPLE=FILE (MGP4_SAMPLE_FROM=frame to skip the boot) makes motogp4 / mgp4-headless sample the thread running the
game every millisecond and write "offset count" lines (runtime/mgp4_main.cpp). This names them with nm (MSYS2's, on
the PATH) from the executable's symbols.
"""
import bisect
import collections
import subprocess
import sys


def main():
    samples, exe = sys.argv[1], sys.argv[2]
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 30
    base = 0x140000000  # the PE image base MinGW links at (the samples are offsets from where it was loaded)
    syms = []
    for line in subprocess.run(["nm", "-C", "--defined-only", exe], capture_output=True, text=True).stdout.splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3 and parts[1] in ("t", "T"):
            syms.append((int(parts[0], 16), parts[2]))
    syms.sort()
    starts = [a for a, _ in syms]
    hits, total = collections.Counter(), 0
    for line in open(samples):
        offset, n = line.split()
        n = int(n)
        total += n
        i = bisect.bisect_right(starts, int(offset, 16) + base) - 1
        hits[syms[i][1] if i >= 0 else "?"] += n
    print(f"{total} samples")
    for name, n in hits.most_common(count):
        print(f"{100 * n / max(total, 1):5.1f}% {name[:140]}")


if __name__ == "__main__":
    main()
