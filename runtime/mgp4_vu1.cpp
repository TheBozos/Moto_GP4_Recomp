// MotoGP 4's VU1 path, natively (from Breath_Of_Fire_Dragon_Quarter_Recomp's runtime/bofdq_vu1.cpp). The race's 3D
// goes to VIF1 as VIF codes for VU1: MPG uploads a microprogram, UNPACK writes the vertices, matrices and GIF tags into
// VU1's data memory, MSCAL / MSCNT start the program on them. Here VIF1's commands are followed on a VU1 state kept
// natively (its 16 KB data memory, the double-buffer registers, the micro memory), the program at the called address
// recognised by its words and its translation (tools/mgp4_vu1_gen.py) run, and each GIF packet it kicks (XGKICK) goes
// to the GS reader. MotoGP 4 keeps a small jump table at micro address 0 over the start of a bigger image: a call
// begins in one image and goes on in the other where it branches out.
#include "mgp4_vu1.h"
#include "mgp4_gs.h"
#include "mgp4_port.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <unordered_map>
#include <vector>

namespace mgp4::vu1
{
    namespace
    {
        bool trace()
        {
            static const bool on = [] { const char *e = std::getenv("MGP4_VU1_TRACE"); return e && *e == '1'; }();
            return on;
        }

        // ---- VU1 and VIF1 ----
        struct State
        {
            alignas(16) std::array<uint8_t, 16384> mem{};    // VU1 data memory
            std::array<uint32_t, 4096> micro{};               // VU1 micro memory: 2048 pairs (lower, upper)
            uint32_t microPairs = 0;                          // the highest pair written + 1
            uint64_t microGeneration = 1;                     // bumped by every MPG
            // VIF1's registers.
            uint32_t cl = 1, wl = 1, mode = 0, mask = 0, row[4] = {}, col[4] = {};
            uint32_t base = 0, offset = 0, tops = 0, top = 0, itops = 0, itop = 0, dbf = 0;
            uint32_t pc = 0; // where the next MSCNT goes on
        } g_vu;
        R5900Context g_ctx; // VU1's registers (BozoEngine's VU operations take a context)

        // The program at a micro address: the translated image covering it whose words, from that pair to the image's
        // end, are what micro memory holds (cached per address until the next MPG).
        std::unordered_map<uint32_t, const Program *> g_byPc;
        uint64_t g_byPcGeneration = 0;
        std::set<uint64_t> g_reported;
        uint64_t g_calls = 0, g_kicks = 0, g_unknown = 0;

        const Program *programAt(uint32_t pc)
        {
            if (g_byPcGeneration != g_vu.microGeneration)
            {
                g_byPc.clear();
                g_byPcGeneration = g_vu.microGeneration;
            }
            const uint32_t pair = (pc >> 3) & 0x7ffu;
            if (auto it = g_byPc.find(pair); it != g_byPc.end())
                return it->second;
            // The image whose pairs from here on match micro memory the longest (at least two: a branch and its delay
            // slot), or to its end: the game loads a jump table over another image's start, so neither matches whole.
            const Program *found = nullptr;
            uint32_t best = 0;
            for (size_t i = 0; i < kProgramCount; ++i)
            {
                const Program &p = kPrograms[i];
                if (pair < p.first || pair >= p.pairs)
                    continue;
                uint32_t run = 0;
                const uint32_t *words = p.words + (pair - p.first) * 2u;
                while (pair + run < p.pairs && words[2u * run] == g_vu.micro[(pair + run) * 2u] &&
                       words[2u * run + 1u] == g_vu.micro[(pair + run) * 2u + 1u])
                    ++run;
                const bool whole = pair + run == p.pairs;
                if ((run >= 2 || whole) && run > best)
                {
                    best = run;
                    found = &p;
                }
            }
            g_byPc[pair] = found;
            if (!found && g_reported.insert(pair).second)
            {
                std::fprintf(stderr, "[mgp4:vu1] micro address 0x%x: no translated program there (words %08x %08x)\n",
                             pair * 8u, g_vu.micro[pair * 2u], g_vu.micro[pair * 2u + 1u]);
                if (const char *dump = std::getenv("MGP4_VU1_DUMP")) // (study: the micro memory, to find the program)
                    if (FILE *f = std::fopen(dump, "wb"))
                    {
                        std::fwrite(g_vu.micro.data(), 4, g_vu.micro.size(), f);
                        std::fclose(f);
                    }
            }
            else if (found && trace())
                std::printf("[mgp4:vu1] 0x%x: program %s\n", pair * 8u, found->name);
            return found;
        }

        // XGKICK: the GIF packets from the qword up to the one with EOP, to the GS reader (PATH1).
        void kick(Vu1Io &io, uint32_t qword)
        {
            ++g_kicks;
            static std::vector<uint8_t> packet;
            packet.clear();
            uint32_t at = qword & 0x3ffu;
            for (int packets = 0; packets < 64; ++packets)
            {
                uint64_t tag[2];
                std::memcpy(tag, io.mem + at * 16u, 16);
                const uint32_t nloop = tag[0] & 0x7fff, flg = (tag[0] >> 58) & 3;
                uint32_t nreg = (tag[0] >> 60) & 15;
                if (!nreg)
                    nreg = 16;
                const uint32_t qwords = 1u + (flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop);
                for (uint32_t k = 0; k < qwords; ++k)
                {
                    packet.insert(packet.end(), io.mem + at * 16u, io.mem + at * 16u + 16u);
                    at = (at + 1) & 0x3ffu;
                }
                if ((tag[0] >> 15) & 1) // EOP
                    break;
            }
            mgp4::toGs(packet.data(), packet.size());
        }

        // MSCAL / MSCALF (start at imm), MSCNT (go on): TOP and ITOP latched, the double buffer flipped, the program run.
        void start(bool call, uint32_t imm)
        {
            ++g_calls;
            g_ctx.vu0_vf[0].u[3] = 0x3F800000u; // (VF00's w: 1)
            g_vu.top = g_vu.tops;
            g_vu.itop = g_vu.itops;
            g_vu.dbf ^= 1u;
            g_vu.tops = g_vu.base + (g_vu.dbf ? g_vu.offset : 0u);
            Vu1Io io;
            io.mem = g_vu.mem.data();
            io.top = g_vu.top;
            io.itop = g_vu.itop;
            io.kick = kick;
            uint32_t from = call ? (imm * 8u) & 0x3fffu : g_vu.pc;
            for (int hops = 0; hops < 64; ++hops)
            {
                const Program *p = programAt(from);
                if (!p)
                {
                    ++g_unknown;
                    break;
                }
                io.fault = ~0u;
                g_vu.pc = p->run(&g_ctx, io, from);
                if (io.fault == ~0u)
                    break;
                from = io.fault & 0x3fffu; // (a branch into another image, or a fall past this one's end)
            }
            g_ctx.vi[0] = 0;
            g_ctx.vu0_vf[0].u[0] = g_ctx.vu0_vf[0].u[1] = g_ctx.vu0_vf[0].u[2] = 0;
            g_ctx.vu0_vf[0].u[3] = 0x3F800000u;
        }

        // UNPACK (cmd 0x60..0x7f): num vectors written from the data at w[i], CYCLE's skipping / filling write, MODE,
        // MASK (the m bit), USN, FLG (TOPS added). Returns the words of data used.
        size_t unpack(uint32_t cmd, uint32_t num, uint32_t imm, const uint32_t *data, size_t words)
        {
            const uint32_t vn = (cmd >> 2) & 3, vl = cmd & 3;
            const bool masked = (cmd >> 4) & 1, usn = (imm >> 14) & 1;
            if (trace())
            {
                static std::set<uint64_t> seen;
                const uint64_t key = uint64_t(cmd) | uint64_t(usn) << 8 | uint64_t(g_vu.mode) << 9 | uint64_t(g_vu.cl) << 16 |
                                     uint64_t(g_vu.wl) << 24 | (masked ? uint64_t(g_vu.mask) << 32 : 0);
                if (seen.insert(key).second)
                    std::printf("[mgp4:vu1] UNPACK %02x (V%u-%u%s%s) cl %u wl %u mode %u mask %08x row %08x %08x %08x %08x\n",
                                cmd, vn + 1, vl == 3 ? 5u : 32u >> vl, usn ? " usn" : "", masked ? " masked" : "", g_vu.cl,
                                g_vu.wl, g_vu.mode, masked ? g_vu.mask : 0u, g_vu.row[0], g_vu.row[1], g_vu.row[2], g_vu.row[3]);
            }
            uint32_t addr = imm & 0x3ffu;
            if ((imm >> 15) & 1)
                addr += g_vu.tops;
            const uint32_t n = num ? num : 256u;
            // (CL 0: a filling write of nothing but fill, no data used: the game sets its models' constant colour so,
            // CL 0 WL 48 with every field masked to ROW)
            const uint32_t cl = g_vu.cl, wl = g_vu.wl ? g_vu.wl : 1u;
            const uint32_t bitsPerField = vl == 3 ? 16u : 32u >> vl; // V4-5: one 16-bit word per vector
            const uint32_t fields = vn + 1;
            const uint32_t bitsPerVector = vl == 3 ? 16u : bitsPerField * fields;
            // The data vectors: all of them in a skipping write (CL >= WL); CL of each WL in a filling one.
            uint32_t dataVectors = n;
            if (wl > cl)
                dataVectors = cl * (n / wl) + std::min(n % wl, cl);
            const size_t used = (static_cast<size_t>(bitsPerVector) * dataVectors + 31) / 32;
            // The common form (most of the frame's unpacks): 32-bit fields, no mask, no mode, a skipping write. The
            // fields copied straight, the rest repeated as the general path does.
            // V4-32 in a straight run (CL = WL): the qwords copied as they come.
            if (vn == 3 && vl == 0 && !masked && g_vu.mode == 0 && wl == cl && used <= words)
            {
                for (uint32_t k = 0; k < n;)
                {
                    const uint32_t at = (addr + k) & 0x3ffu;
                    const uint32_t run = std::min(n - k, 0x400u - at);
                    std::memcpy(g_vu.mem.data() + at * 16u, data + static_cast<size_t>(k) * 4u, run * 16u);
                    k += run;
                }
                return used;
            }
            if (vl != 3 && !masked && g_vu.mode == 0 && wl <= cl && used <= words)
            {
                const uint8_t *bytes = reinterpret_cast<const uint8_t *>(data);
                uint32_t block = 0, cycle = 0; // (k / wl, k % wl)
                for (uint32_t k = 0; k < n; ++k)
                {
                    const uint32_t qword = addr + block * cl + cycle;
                    if (++cycle == wl)
                    {
                        cycle = 0;
                        ++block;
                    }
                    const size_t first = static_cast<size_t>(k) * fields;
                    uint32_t out[4];
                    for (uint32_t f = 0; f < 4; ++f)
                    {
                        const size_t at = first + (vn == 0 ? 0u : f <= vn ? f : f % fields);
                        uint32_t v;
                        if (vl == 0)
                            std::memcpy(&v, bytes + at * 4, 4);
                        else if (vl == 1)
                        {
                            uint16_t h;
                            std::memcpy(&h, bytes + at * 2, 2);
                            v = usn ? h : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(h)));
                        }
                        else
                            v = usn ? bytes[at] : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(bytes[at])));
                        out[f] = v;
                    }
                    std::memcpy(g_vu.mem.data() + (qword & 0x3ffu) * 16u, out, 16);
                }
                return used;
            }
            uint32_t vector = 0;
            auto field = [&](uint32_t index) -> uint32_t
            {
                const uint64_t bit = static_cast<uint64_t>(vector) * bitsPerVector + static_cast<uint64_t>(index) * bitsPerField;
                const size_t word = static_cast<size_t>(bit / 32);
                if (word >= words)
                    return 0;
                uint32_t v = data[word] >> (bit % 32);
                if (bitsPerField == 32)
                    return v;
                v &= (1u << bitsPerField) - 1u;
                if (!usn && (v >> (bitsPerField - 1)) & 1u)
                    v |= ~((1u << bitsPerField) - 1u);
                return v;
            };
            for (uint32_t k = 0; k < n; ++k)
            {
                const uint32_t cycle = k % wl;
                const uint32_t qword = wl <= cl ? addr + (k / wl) * cl + cycle : addr + k;
                const bool fill = wl > cl && cycle >= cl;
                uint32_t value[4] = {};
                if (!fill)
                {
                    if (vl == 3) // V4-5: RGBA 5:5:5:1 to four bytes
                    {
                        const uint32_t h = field(0) & 0xffffu;
                        value[0] = (h & 31u) << 3;
                        value[1] = ((h >> 5) & 31u) << 3;
                        value[2] = ((h >> 10) & 31u) << 3;
                        value[3] = ((h >> 15) & 1u) << 7;
                    }
                    else
                        for (uint32_t f = 0; f < 4; ++f) // S: one value in every field; V2 / V3: the fields given, the rest repeated
                            value[f] = field(vn == 0 ? 0u : f <= vn ? f : f % (vn + 1));
                    ++vector;
                }
                uint8_t *q = g_vu.mem.data() + (qword & 0x3ffu) * 16u;
                const uint32_t row = std::min(cycle, 3u);
                for (uint32_t f = 0; f < 4; ++f)
                {
                    uint32_t m = masked ? (g_vu.mask >> (2 * (row * 4 + f))) & 3u : 0u;
                    if (fill && !masked)
                        m = 1; // (a filling write's vectors with no mask: ROW)
                    if (m == 3)
                        continue; // write-protected
                    uint32_t out;
                    if (m == 1)
                        out = g_vu.row[f];
                    else if (m == 2)
                        out = g_vu.col[row];
                    else
                    {
                        out = value[f];
                        if (g_vu.mode == 1)
                            out += g_vu.row[f];
                        else if (g_vu.mode == 2)
                            out = g_vu.row[f] = out + g_vu.row[f];
                    }
                    std::memcpy(q + 4 * f, &out, 4);
                }
            }
            return used;
        }
    } // namespace

    size_t command(const uint32_t *w, size_t i, size_t size)
    {
        const uint32_t code = w[i++];
        const uint32_t cmd = (code >> 24) & 0x7f, num = (code >> 16) & 0xff, imm = code & 0xffff;
        if (cmd >= 0x60)
            return i + unpack(cmd, num, imm, w + i, size - i);
        switch (cmd)
        {
        case 0x01: g_vu.cl = imm & 0xff; g_vu.wl = (imm >> 8) & 0xff; if (!g_vu.wl) g_vu.wl = 256; break; // STCYCL
        case 0x02: g_vu.offset = imm & 0x3ff; g_vu.dbf = 0; g_vu.tops = g_vu.base; break;                // OFFSET
        case 0x03: g_vu.base = imm & 0x3ff; break;                                                        // BASE
        case 0x04: g_vu.itops = imm & 0x3ff; break;                                                       // ITOP
        case 0x05: g_vu.mode = imm & 3; break;                                                            // STMOD
        case 0x14: case 0x15: start(true, imm); break;                                                     // MSCAL, MSCALF
        case 0x17: start(false, 0); break;                                                                 // MSCNT
        case 0x20: if (i < size) g_vu.mask = w[i]; i += 1; break;                                         // STMASK
        case 0x30: for (int k = 0; k < 4 && i + k < size; ++k) g_vu.row[k] = w[i + k]; i += 4; break;      // STROW
        case 0x31: for (int k = 0; k < 4 && i + k < size; ++k) g_vu.col[k] = w[i + k]; i += 4; break;      // STCOL
        case 0x4a: // MPG: num pairs (0: 256) to micro address imm
        {
            const uint32_t pairs = num ? num : 256u;
            bool changed = false; // (the game sends the same program again for each model: the same words keep it)
            const uint32_t have = static_cast<uint32_t>(std::min<size_t>(pairs, size > i ? (size - i) / 2 : 0));
            for (uint32_t k = 0; k < have;) // (in runs up to micro memory's end, where the address wraps)
            {
                const uint32_t at = (imm + k) & 0x7ffu, run = std::min(have - k, 0x800u - at);
                const size_t bytes = static_cast<size_t>(run) * 8u;
                if (std::memcmp(&g_vu.micro[at * 2u], &w[i + 2u * k], bytes) != 0)
                {
                    std::memcpy(&g_vu.micro[at * 2u], &w[i + 2u * k], bytes);
                    changed = true;
                }
                k += run;
            }
            const uint32_t end = std::min<uint32_t>(2048u, imm + pairs);
            if (end > g_vu.microPairs)
            {
                g_vu.microPairs = end;
                changed = true;
            }
            if (changed)
                ++g_vu.microGeneration;
            i += static_cast<size_t>(pairs) * 2;
            break;
        }
        default: break; // NOP, MSKPATH3, MARK, FLUSHE, FLUSH, FLUSHA: nothing to wait for natively
        }
        return i;
    }

    void report(uint64_t frame)
    {
        static const bool on = [] { const char *e = std::getenv("MGP4_VU1_STATS"); return e && *e == '1'; }();
        if (on && g_calls)
            std::printf("[mgp4:vu1] frame %llu: %llu programs run, %llu unknown, %llu kicks\n", (unsigned long long)frame,
                        (unsigned long long)g_calls, (unsigned long long)g_unknown, (unsigned long long)g_kicks);
        if (on)
            g_calls = g_kicks = g_unknown = 0;
    }

    void frameStats(uint64_t &calls, uint64_t &kicks, uint64_t &unknown)
    {
        calls = g_calls;
        kicks = g_kicks;
        unknown = g_unknown;
        g_calls = g_kicks = g_unknown = 0;
    }

    void reset()
    {
        g_vu = {};
        g_ctx = R5900Context{};
        g_byPc.clear();
        g_byPcGeneration = 0;
    }

    void state(bozo::state::Archive &a)
    {
        bozo::state::pod(a, g_vu);
        bozo::state::pod(a, g_ctx);
        if (a.loading())
            g_byPcGeneration = 0;
    }
} // namespace mgp4::vu1
