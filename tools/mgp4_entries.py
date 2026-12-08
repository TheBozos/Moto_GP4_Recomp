#!/usr/bin/env python3
"""mgp4_entries.py <SLUS_211.59> <out entries> [--report <file>]: explicit entries for bozo-recomp (--entries).

SLUS_211.59 is stripped GCC C++ that kept its RTTI. Its calls through vtables and function-pointer tables reach code no
direct call leads to, so this lists:
  1. every slot of every vtable: a GCC 3 vtable is [offset to top][type_info*][virtual functions...]; a type_info object is
     [its class's vtable + 8][name*], and the names are the mangled type names in .rodata/.data ("N2ym9CMainLoopE");
  2. every other word of .data/.rodata/.eh_frame-free data that points into .text at a function start (the word before
     the target is the delay slot of a `jr ra`, or the target opens a frame with `addiu sp,sp,-N`): menu and state
     tables such as the one at 0x5651d0 (docs/RECOMP_NOTES.md). Pointers into the middle of a function (jump tables)
     are left to bozo-recomp's own analysis.
The format (BozoEngine docs/explicit-entries.md): one address per line, "#" comments.
"""
import re
import struct
import sys

FILE_BASE = 0xFF000
TEXT = (0x100000, 0x100000 + 0x23EC98)
DATA = [(0x351200, 0x351200 + 0x1D9BC0), (0x532A80, 0x532A80 + 0x73498)]  # .data, .rodata
JR_RA = 0x03E00008


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    d = open(argv[0], "rb").read()
    report = argv[argv.index("--report") + 1] if "--report" in argv else None

    def w(a):
        return struct.unpack_from("<I", d, a - FILE_BASE)[0]

    def in_text(a):
        return TEXT[0] <= a < TEXT[1] and a % 4 == 0

    def in_data(a):
        return any(lo <= a < hi for lo, hi in DATA)

    names = {}
    for lo, hi in DATA:
        for m in re.finditer(rb"(?<=\x00)(N?[0-9]+[A-Za-z_][A-Za-z0-9_]*E?)\x00", d[lo - FILE_BASE:hi - FILE_BASE]):
            names[lo + m.start()] = m.group(1).decode()
    typeinfo = {}
    for lo, hi in DATA:
        for a in range(lo, hi - 8, 4):
            if w(a + 4) in names and in_data(w(a)):
                typeinfo[a] = names[w(a + 4)]

    vt_slots = {}
    vtables = []
    for lo, hi in DATA:
        for a in range(lo + 4, hi - 8, 4):
            if w(a) in typeinfo and (w(a - 4) == 0 or w(a - 4) >= 0xFFFFF000):
                k, n = a + 4, 0
                while k < hi and in_text(w(k)):
                    vt_slots.setdefault(w(k), f"{typeinfo[w(a)]} vtable 0x{a - 4:x} slot {n}")
                    k += 4
                    n += 1
                if n:
                    vtables.append((a - 4, typeinfo[w(a)], n))

    def starts_function(t):
        if w(t) >> 16 == 0x27BD and w(t) & 0x8000:  # addiu sp,sp,-N
            return True
        return t - 8 >= TEXT[0] and w(t - 8) == JR_RA

    pointers = {}
    for lo, hi in DATA:
        for a in range(lo, hi, 4):
            t = w(a)
            if in_text(t) and t not in vt_slots and starts_function(t):
                pointers.setdefault(t, f"data 0x{a:x}")

    entries = {**pointers, **vt_slots}
    with open(argv[1], "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# Explicit entries of SLUS_211.59 (tools/mgp4_entries.py): {len(vt_slots)} virtual functions of "
                f"{len(vtables)} vtables, {len(pointers)} other code pointers in data.\n")
        for t in sorted(entries):
            f.write(f"0x{t:x} # {entries[t]}\n")
    if report:
        with open(report, "w", encoding="utf-8", newline="\n") as f:
            for a, name, n in vtables:
                f.write(f"0x{a:x} {name} {n} slots\n")
    print(f"{argv[1]}: {len(entries)} entries ({len(vt_slots)} virtual, {len(pointers)} data pointers), "
          f"{len(vtables)} vtables, {len(typeinfo)} type_info")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
