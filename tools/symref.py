#!/usr/bin/env python3
"""Makes a reference executable for BozoEngine's symbol matcher from a STRIPPED executable and a port's name map.

    python -I tools/symref.py <stripped.elf> <out.elf> <names.txt>...

The matcher (BozoEngine/tools/symbolmap/bozo_symbolmap.py) learns from executables that keep a .symtab. A port of a game of
the same SDK may have no symbols but a reviewed map ("name 0xADDR" lines): this writes a copy of its executable with a
.symtab made of those names (STT_FUNC, size 0) plus one unnamed STT_NOTYPE symbol at every jal target, which the matcher
uses as function starts to size the named bodies. MotoGP 4 uses Call of Duty: World at War's map (SDK 3.1, the same as
SLUS_211.59): libmc, libmpeg, libcdvd's streaming. The output is derived from the player's disc: keep it under build/.
"""
import struct
import sys


def main(src, out, maps):
    d = bytearray(open(src, "rb").read())
    if d[:4] != b"\x7fELF":
        sys.exit(f"{src}: not an ELF")
    shoff, = struct.unpack_from("<I", d, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x2E)
    secs = [list(struct.unpack_from("<10I", d, shoff + i * shentsize)) for i in range(shnum)]
    if any(s[1] == 2 for s in secs):
        sys.exit(f"{src}: already has a .symtab")
    shstr = secs[shstrndx]

    def sname(s):
        o = shstr[4] + s[0]
        return d[o:d.index(b"\0", o)].decode("latin-1")

    text = next(i for i, s in enumerate(secs) if sname(s) == ".text")
    lo, hi = secs[text][3], secs[text][3] + secs[text][5]
    toff = secs[text][4]

    names = {}
    for path in maps:
        for line in open(path, encoding="utf-8"):
            line = line.split("#", 1)[0].split()
            if len(line) >= 2 and line[1].startswith("0x"):
                a = int(line[1], 16)
                if lo <= a < hi and a % 4 == 0:
                    names.setdefault(a, line[0])
    starts = set()
    for k in range(0, secs[text][5] - 3, 4):
        w, = struct.unpack_from("<I", d, toff + k)
        if w >> 26 == 3:
            t = ((lo + k + 4) & 0xF0000000) | ((w & 0x3FFFFFF) << 2)
            if lo <= t < hi:
                starts.add(t)

    strtab = bytearray(b"\0")
    syms = bytearray(16)  # the null symbol
    for a in sorted(set(names) | starts):
        if a in names:
            off = len(strtab)
            strtab += names[a].encode() + b"\0"
            syms += struct.pack("<IIIBBH", off, a, 0, 0x12, 0, text)  # GLOBAL FUNC
        else:
            syms += struct.pack("<IIIBBH", 0, a, 0, 0x10, 0, text)  # GLOBAL NOTYPE

    shstrtab = bytearray(d[shstr[4]:shstr[4] + shstr[5]])
    n_sym, n_str = len(shstrtab), len(shstrtab) + len(".symtab") + 1
    shstrtab += b".symtab\0.strtab\0"

    def align(buf, n=4):
        while len(buf) % n:
            buf += b"\0"

    align(d)
    sym_off = len(d); d += syms
    str_off = len(d); d += strtab
    align(d)
    shs_off = len(d); d += shstrtab
    align(d)
    secs[shstrndx][4], secs[shstrndx][5] = shs_off, len(shstrtab)
    new_str = len(secs) + 1
    secs.append([n_sym, 2, 0, 0, sym_off, len(syms), new_str, 1, 4, 16])
    secs.append([n_str, 3, 0, 0, str_off, len(strtab), 0, 0, 1, 0])
    new_shoff = len(d)
    for s in secs:
        d += struct.pack("<10I", *s)
    struct.pack_into("<I", d, 0x20, new_shoff)
    struct.pack_into("<HH", d, 0x2E, 40, len(secs))
    open(out, "wb").write(d)
    print(f"{out}: {len(names)} names, {len(starts)} call targets")


if __name__ == "__main__":
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2], sys.argv[3:])
