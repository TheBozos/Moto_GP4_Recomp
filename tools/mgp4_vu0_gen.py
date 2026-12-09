"""mgp4_vu0_gen.py <SLUS_211.59 ELF> <out.cpp>: MotoGP 4's VU0 microprogram as native C++ for BozoEngine.

The game sends two images to VU0 through VIF0 (traced with MGP4_TRACE_DMA, runtime/mgp4_dma.cpp):
- A: the CNT block at .vutext 0x344b20: MPG of 256 pairs at micro address 0, then 103 pairs at 0x800;
- B: the RET tag at 0x345690, whose VIF codes are one MPG of 8 pairs at 0: the jump table at the program's start, sent
  over A's.

It starts the program with VCALLMS at byte addresses 0x10 (0x132758), 0x20 (0x132748) and 0x30 (0x250b00), each a jump
table entry. BozoEngine has no VU0 micro mode: each entry becomes a function on the calling context's VU0 state
(Registry::vu0Program). The translation and its pair model are tools/mgp4_vu0_pairs.py's (TTA's, through Onimusha,
BoFDQ and Call of Duty: World at War); anything it does not know is refused.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mgp4_vu0_pairs as vu0  # noqa: E402

ELF_DELTA = 0xFF000  # the executable's load address minus its file offset
vu0.IMAGES = [(0x344B3C - ELF_DELTA, "A"), (0x34569C - ELF_DELTA, "B")]
vu0.ENTRIES = [0x10, 0x20, 0x30]

# VU0's data memory instructions, which the earlier ports' programs did not use (the shared translator refuses them):
# LQ / SQ / LQI / SQI / LQD / SQD / ILW / ISW / ILWR / ISWR / MTIR, on BozoEngine's VU0 data memory (bozo::vu0::lq /
# sq / quad, the same memory VSQI / VLQI and VIF0 reach). Read before the pair's writes like any lower instruction.
_lower = vu0.lower_insn


def _memory(p):
    w = p.lo
    if p.up >> 31 & 1:
        return False
    op = (w >> 25) & 0x7F
    it, is_, imm11 = (w >> 16) & 31, (w >> 11) & 31, w & 0x7FF
    simm11 = imm11 - 0x800 if imm11 & 0x400 else imm11
    dest = vu0.dest_of(w)
    first = next(k for k in range(4) if dest >> (3 - k) & 1) if dest else 0
    p.uses_memory = True
    if op == 0x00:  # LQ.dest ft, imm(is)
        if it:
            p.lbody.append(f"Vec l = vf[{it}]; lq(rt, l, vi[{is_}] + {simm11}, {dest});")
            p.lwrites.add(it)
            p.commit.insert(0, f"vf[{it}] = l;")
        return True
    if op == 0x01:  # SQ.dest fs, imm(it)
        p.lbody.append(f"sq(rt, vf[{is_}], vi[{it}] + {simm11}, {dest});")
        return True
    if op == 0x04:  # ILW.dest it, imm(is)
        if it:
            p.lbody.append(f"uint32_t word; std::memcpy(&word, quad(rt, vi[{is_}] + {simm11}) + {4 * first}, 4);")
            p.lbody.append("const uint32_t iNext = word & 0xFFFFu;")
            p.commit.insert(0, f"vi[{it}] = iNext;")
        return True
    if op == 0x05:  # ISW.dest it, imm(is)
        p.lbody.append(f"{{ uint8_t *m = quad(rt, vi[{is_}] + {simm11}); const uint32_t word = vi[{it}] & 0xFFFFu; "
                       f"for (int k = 0; k < 4; ++k) if (fieldOn({dest}, k)) std::memcpy(m + 4 * k, &word, 4); }}")
        return True
    if op != 0x40 or (w & 0x3F) < 0x3C:
        p.uses_memory = False
        return False
    sp = ((w >> 4) & 0x7C) | (w & 3)
    fsf = (w >> 21) & 3
    if sp == 0x34:  # LQI.dest ft, (is++)
        if it:
            p.lbody.append(f"Vec l = vf[{it}]; lq(rt, l, vi[{is_}], {dest});")
            p.lwrites.add(it)
            p.commit.insert(0, f"vf[{it}] = l;")
        if is_:
            p.lbody.append(f"const uint32_t incNext = (vi[{is_}] + 1u) & 0xFFFFu;")
            p.commit.insert(0, f"vi[{is_}] = incNext;")
        return True
    if sp == 0x35:  # SQI.dest fs, (it++)
        p.lbody.append(f"sq(rt, vf[{is_}], vi[{it}], {dest});")
        if it:
            p.lbody.append(f"const uint32_t incNext = (vi[{it}] + 1u) & 0xFFFFu;")
            p.commit.insert(0, f"vi[{it}] = incNext;")
        return True
    if sp == 0x36:  # LQD.dest ft, (--is)
        p.lbody.append(f"const uint32_t decNext = (vi[{is_}] - 1u) & 0xFFFFu;")
        if it:
            p.lbody.append(f"Vec l = vf[{it}]; lq(rt, l, decNext, {dest});")
            p.lwrites.add(it)
            p.commit.insert(0, f"vf[{it}] = l;")
        if is_:
            p.commit.insert(0, f"vi[{is_}] = decNext;")
        return True
    if sp == 0x37:  # SQD.dest fs, (--it)
        p.lbody.append(f"const uint32_t decNext = (vi[{it}] - 1u) & 0xFFFFu;")
        p.lbody.append(f"sq(rt, vf[{is_}], decNext, {dest});")
        if it:
            p.commit.insert(0, f"vi[{it}] = decNext;")
        return True
    if sp == 0x3C:  # MTIR it, fs.fsf: the field's low 16 bits
        if it:
            p.lbody.append(f"const uint32_t iNext = vf[{is_}].u[{fsf}] & 0xFFFFu;")
            p.commit.insert(0, f"vi[{it}] = iNext;")
        return True
    if sp == 0x3E:  # ILWR.dest it, (is)
        if it:
            p.lbody.append(f"uint32_t word; std::memcpy(&word, quad(rt, vi[{is_}]) + {4 * first}, 4);")
            p.lbody.append("const uint32_t iNext = word & 0xFFFFu;")
            p.commit.insert(0, f"vi[{it}] = iNext;")
        return True
    if sp == 0x3F:  # ISWR.dest it, (is)
        p.lbody.append(f"{{ uint8_t *m = quad(rt, vi[{is_}]); const uint32_t word = vi[{it}] & 0xFFFFu; "
                       f"for (int k = 0; k < 4; ++k) if (fieldOn({dest}, k)) std::memcpy(m + 4 * k, &word, 4); }}")
        return True
    p.uses_memory = False
    return False


def lower_insn(p):
    if not _memory(p):
        _lower(p)


vu0.lower_insn = lower_insn


def main():
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    vu0.emit(vu0.load(sys.argv[1]), sys.argv[2])
    src = open(sys.argv[2]).read()
    src = src.replace("// Generated by tools/oni_vu0_gen.py from SLUS_200.18", "// Generated by tools/mgp4_vu0_gen.py from SLUS_211.59")
    # The programs reach VU0's data memory through the runtime.
    src = src.replace("(uint8_t *, R5900Context *ctx, Runtime *)", "(uint8_t *, R5900Context *ctx, Runtime *rt)")
    src = src.replace('#include "bozo/ops_vu0.h"', '#include "bozo/ops_vu0.h"\n#include <cstring>', 1)
    src = src.replace("namespace oni", "namespace mgp4").replace("Onimusha's VU0 microprogram", "MotoGP 4's VU0 microprogram")
    open(sys.argv[2], "w", newline="\n").write(src)
    print(f"mgp4_vu0_gen: {len(vu0.ENTRIES)} entries translated")
    return 0


if __name__ == "__main__":
    sys.exit(main())
