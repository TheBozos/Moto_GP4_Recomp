#!/usr/bin/env python3
"""Reads MOTOGP.DAT, MotoGP 4's main archive, with the table the executable carries (nothing is guessed from the archive).

    python -I tools/mgp4_dat.py list    <SLUS_211.59> [--groups]
    python -I tools/mgp4_dat.py extract <SLUS_211.59> <MOTOGP.DAT> <out dir> [name ...]
    python -I tools/mgp4_dat.py check   <SLUS_211.59> <MOTOGP.DAT> <MODULES dir>

The layout (docs/RECOMP_NOTES.md, "MOTOGP.DAT"), from SLUS_211.59 (SHA-1 a64e8122...):
  - group table at 0x3fdfc0, 36 bytes an entry, ended by the first entry whose name is not a string:
      +0 name*, +4 first sector in the archive, +8 u16 sector count, +0xa/+0xc s16 first/end sub-entry index;
      +0x10.. filled at run time. The 1489 groups cover the whole file.
  - sub-entry table at 0x40b128, 24 bytes an entry: +0 name*, +4 a sector number in an unpacked address space (= the
      archive sector for stored groups), +8 0x08000000 | unpacked sector count, +0xc size in bytes, +0x10 byte offset in
      the group's buffer.
  - a group is STORED when its sectors hold its entries' sectors as they are (AssistData*: floats), else PACKED: ONE LZ
      stream for the whole group (0x2e5bb8, driven by 0x100d60/0x100db0), placed at the END of the group's sectors (zeros
      before it, for unpacking in place): 16-bit little-endian token w; w >= 0xff00: (w & 0xff) + 1 literal bytes follow;
      else copy (w & 31) + 3 bytes from (w >> 5) + 1 bytes back. The stream ends with the group's last sector.

Writes only where it is told to: extracted data is the player's own and never goes in the repository.
"""
import hashlib
import os
import struct
import sys

ELF_SHA1 = "a64e8122c28d984d5c3aaf504734266c1987fcc6"
FILE_BASE = 0x100000 - 0x1000  # vaddr - file offset of the one segment
GROUPS = 0x3FDFC0
SUBS = 0x40B128
SECTOR = 0x800


def load_elf(path):
    data = open(path, "rb").read()
    if hashlib.sha1(data).hexdigest() != ELF_SHA1:
        sys.exit(f"{path}: not SLUS_211.59 of SLUS-21159 (SHA-1 {ELF_SHA1} expected)")
    return data


def cstr(elf, addr):
    off = addr - FILE_BASE
    return elf[off:elf.index(b"\0", off)].decode("latin1")


def is_ptr(addr):
    return 0x500000 <= addr < 0x5B0000


def table(elf):
    groups = []
    i = 0
    while True:
        name, sector, count, first, end = struct.unpack_from("<IIHhh", elf, GROUPS - FILE_BASE + i * 36)
        if not is_ptr(name):
            break
        subs = []
        for k in range(first, end):
            sname, ssec, sflags, size, dest, _ = struct.unpack_from("<6I", elf, SUBS - FILE_BASE + k * 24)
            subs.append(dict(index=k, name=cstr(elf, sname), sector=ssec, sectors=sflags & 0xFFFF,
                             flags=sflags >> 16, size=size, dest=dest))
        groups.append(dict(index=i, name=cstr(elf, name), sector=sector, sectors=count, subs=subs))
        i += 1
    return groups


def unpack(src):
    """Decompresses a whole stream (to the end of src)."""
    out = bytearray()
    p, n_src = 0, len(src)
    while p < n_src:
        if p + 2 > n_src:
            raise ValueError("token cut by the end")
        w = src[p] | src[p + 1] << 8
        p += 2
        if w >= 0xFF00:
            n = (w & 0xFF) + 1
            if p + n > n_src:
                raise ValueError("literals cut by the end")
            out += src[p:p + n]
            p += n
        else:
            dist, n = (w >> 5) + 1, (w & 31) + 3
            if dist > len(out):
                raise ValueError("reference before the start")
            if dist >= n:
                out += out[-dist:len(out) - dist + n]
            else:
                for _ in range(n):
                    out.append(out[-dist])
    return bytes(out)


def read_group(dat, group):
    """The group's unpacked buffer. The stream is right-aligned in its sectors: it starts at the first non-zero byte, or
    one before it (a first token whose low byte is 0)."""
    dat.seek(group["sector"] * SECTOR)
    region = dat.read(group["sectors"] * SECTOR)
    if is_stored(group):
        return region
    first = next((i for i, b in enumerate(region) if b), len(region))
    need = max((s["dest"] + s["size"] for s in group["subs"]), default=0)
    errors = []
    for start in (first, first - 1):
        if start < 0:
            continue
        try:
            out = unpack(region[start:])
        except ValueError as e:
            errors.append(str(e))
            continue
        if len(out) >= need:
            return out
        errors.append(f"{len(out)} bytes, {need} needed")
    raise ValueError(f"{group['name']}: " + "; ".join(errors))


def is_stored(group):
    return group["sectors"] >= sum(s["sectors"] for s in group["subs"])


def sub_data(buf, sub):
    return buf[sub["dest"]:sub["dest"] + sub["size"]]


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    cmd, elf = argv[0], load_elf(argv[1])
    groups = table(elf)
    if cmd == "list":
        for g in groups:
            print(f"{g['index']:4} {g['name']:<32} sector {g['sector']:6} x{g['sectors']:<5} {len(g['subs'])} entries")
            if "--groups" not in argv:
                for s in g["subs"]:
                    print(f"       {s['name']:<32} +{s['sector']:<5} x{s['sectors']:<4} {s['size']:9} bytes -> +0x{s['dest']:x}")
        return 0
    dat = open(argv[2], "rb")
    if cmd == "check":
        mods = argv[3]
        iop = next(g for g in groups if g["name"] == "IopModule")
        bad = 0
        buf = read_group(dat, iop)
        for s in iop["subs"]:
            data = sub_data(buf, s)
            ref = os.path.join(mods, s["name"] + ".IRX")
            same = os.path.exists(ref) and open(ref, "rb").read() == data
            bad += not same
            print(f"{s['name']:<10} {len(data):7} bytes  {'= MODULES/' + s['name'] + '.IRX' if same else 'DIFFERS from the disc file'}")
        return 1 if bad else 0
    if cmd == "extract":
        out, names = argv[3], set(argv[4:])
        n = 0
        for g in groups:
            if names and g["name"] not in names:
                continue
            os.makedirs(os.path.join(out, g["name"]), exist_ok=True)
            buf = read_group(dat, g)
            for s in g["subs"]:
                with open(os.path.join(out, g["name"], s["name"]), "wb") as f:
                    f.write(sub_data(buf, s))
                n += 1
        print(f"{n} entries written to {out}")
        return 0
    sys.exit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
