// MotoGP 4's VU1: its microprograms translated to C++ at build time (tools/mgp4_vu1_gen.py, from
// Breath_Of_Fire_Dragon_Quarter_Recomp's bofdq_vu1_gen.py) and what runs them natively (runtime/mgp4_vu1.cpp, from its
// bofdq_vu1.cpp): VIF1's commands in the chains the game sends (unpacks into VU1's data memory, MPG uploads, MSCAL /
// MSCNT), the programs, and the GIF packets they kick handed to the GS reader (runtime/mgp4_gs.cpp) as PATH1. No VU is
// interpreted: a program not translated is reported and skipped.
#pragma once
#include "bozo/context.h"
#include "bozo/ops_vu0.h"
#include "bozo/state.h"

#include <emmintrin.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mgp4::vu1
{
    using bozo::vu0::Vec;

    // What a translated program sees besides its registers: VU1's data memory (16 KB), VIF1's TOP / ITOP, and where
    // its XGKICKs go.
    struct Vu1Io
    {
        uint8_t *mem = nullptr;
        uint32_t top = 0, itop = 0;
        void (*kick)(Vu1Io &, uint32_t qword) = nullptr;
        uint64_t cycles = 0;
        uint32_t fault = ~0u; // a pc the translation does not have
    };

    inline uint8_t *quad(Vu1Io &io, uint32_t index) { return io.mem + ((index & 0x3FFu) << 4); }
    inline void vu1Lq(Vu1Io &io, Vec &d, uint32_t index, uint32_t dest)
    {
        const uint8_t *s = quad(io, index);
        for (int k = 0; k < 4; ++k)
            if (bozo::vu0::fieldOn(dest, k))
                std::memcpy(&d.u[k], s + 4 * k, 4);
    }
    inline void vu1Sq(Vu1Io &io, const Vec &v, uint32_t index, uint32_t dest)
    {
        uint8_t *d = quad(io, index);
        for (int k = 0; k < 4; ++k)
            if (bozo::vu0::fieldOn(dest, k))
                std::memcpy(d + 4 * k, &v.u[k], 4);
    }
    inline uint32_t vu1Ilw(Vu1Io &io, uint32_t index, uint32_t dest)
    {
        const uint8_t *s = quad(io, index);
        for (int k = 0; k < 4; ++k)
            if (bozo::vu0::fieldOn(dest, k))
            {
                uint32_t w;
                std::memcpy(&w, s + 4 * k, 4);
                return w & 0xFFFFu;
            }
        return 0;
    }
    inline void vu1Isw(Vu1Io &io, uint32_t value, uint32_t index, uint32_t dest)
    {
        uint8_t *d = quad(io, index);
        const uint32_t w = value & 0xFFFFu;
        for (int k = 0; k < 4; ++k)
            if (bozo::vu0::fieldOn(dest, k))
                std::memcpy(d + 4 * k, &w, 4);
    }

    // The flag-free arithmetic for programs that never read the MAC flags (Onimusha_Recomp's oni_vu1.h): four fields at
    // once in the host's floats, the result held to the PS2's range (no infinity, no NaN: the largest magnitude).
    inline __m128 fastLoad(const Vec &v) { return _mm_loadu_ps(reinterpret_cast<const float *>(v.u)); }
    inline __m128 fastRange(__m128 r)
    {
        const __m128 most = _mm_castsi128_ps(_mm_set1_epi32(0x7F7FFFFF));
        r = _mm_min_ps(r, most); // a NaN becomes the largest value (min returns its second operand)
        return _mm_max_ps(r, _mm_xor_ps(most, _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u)))));
    }
    inline void fastStore(Vec &d, __m128 r, uint32_t dest)
    {
        if (dest == 15)
        {
            _mm_storeu_ps(reinterpret_cast<float *>(d.u), r);
            return;
        }
        const __m128 on = _mm_castsi128_ps(_mm_set_epi32(dest & 1 ? -1 : 0, dest & 2 ? -1 : 0, dest & 4 ? -1 : 0, dest & 8 ? -1 : 0));
        _mm_storeu_ps(reinterpret_cast<float *>(d.u), _mm_or_ps(_mm_and_ps(on, r), _mm_andnot_ps(on, fastLoad(d))));
    }
    inline void fast_add(Vec &d, const Vec &s, const Vec &t, uint32_t dest) { fastStore(d, fastRange(_mm_add_ps(fastLoad(s), fastLoad(t))), dest); }
    inline void fast_sub(Vec &d, const Vec &s, const Vec &t, uint32_t dest) { fastStore(d, fastRange(_mm_sub_ps(fastLoad(s), fastLoad(t))), dest); }
    inline void fast_mul(Vec &d, const Vec &s, const Vec &t, uint32_t dest) { fastStore(d, fastRange(_mm_mul_ps(fastLoad(s), fastLoad(t))), dest); }
    inline void fast_madd(Vec &d, const Vec &a, const Vec &s, const Vec &t, uint32_t dest)
    {
        fastStore(d, fastRange(_mm_add_ps(fastLoad(a), fastRange(_mm_mul_ps(fastLoad(s), fastLoad(t))))), dest);
    }
    inline void fast_msub(Vec &d, const Vec &a, const Vec &s, const Vec &t, uint32_t dest)
    {
        fastStore(d, fastRange(_mm_sub_ps(fastLoad(a), fastRange(_mm_mul_ps(fastLoad(s), fastLoad(t))))), dest);
    }

    // ITOF / FTOI in the host's arithmetic for the fast path: fixed point with `frac` fraction bits to float; float to
    // fixed point, truncated toward zero and held to the int32 range as the PS2's FTOI saturates.
    inline void fast_itof(Vec &d, Vec s, uint32_t dest, int frac)
    {
        const __m128 f = _mm_mul_ps(_mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(s.u))),
                                    _mm_set1_ps(1.0f / static_cast<float>(1u << frac)));
        fastStore(d, f, dest);
    }
    inline void fast_ftoi(Vec &d, Vec s, uint32_t dest, int frac)
    {
        const __m128 f = _mm_mul_ps(fastLoad(s), _mm_set1_ps(static_cast<float>(1u << frac)));
        __m128i i = _mm_cvttps_epi32(f); // 0x80000000 for anything out of range
        const __m128i over = _mm_castps_si128(_mm_cmpge_ps(f, _mm_set1_ps(2147483648.0f)));
        i = _mm_or_si128(_mm_andnot_si128(over, i), _mm_and_si128(over, _mm_set1_epi32(0x7FFFFFFF)));
        fastStore(d, _mm_castsi128_ps(i), dest);
    }

    // The EFU (P's results), in the host's floats held to the PS2's range.
    inline float efuF(uint32_t bits)
    {
        float f;
        std::memcpy(&f, &bits, 4);
        return std::isfinite(f) ? f : (std::signbit(f) ? -3.4028235e38f : 3.4028235e38f);
    }
    inline uint32_t efuBits(float f)
    {
        if (!std::isfinite(f))
            f = std::signbit(f) ? -3.4028235e38f : 3.4028235e38f;
        uint32_t b;
        std::memcpy(&b, &f, 4);
        return b;
    }
    inline float efuSq3(const Vec &v) { const float x = efuF(v.u[0]), y = efuF(v.u[1]), z = efuF(v.u[2]); return x * x + y * y + z * z; }
    inline uint32_t efuSadd(const Vec &v) { return efuBits(efuSq3(v)); }
    inline uint32_t efuRsadd(const Vec &v) { return efuBits(1.0f / efuSq3(v)); }
    inline uint32_t efuLeng(const Vec &v) { return efuBits(std::sqrt(efuSq3(v))); }
    inline uint32_t efuRleng(const Vec &v) { return efuBits(1.0f / std::sqrt(efuSq3(v))); }
    inline uint32_t efuSum(const Vec &v) { return efuBits(efuF(v.u[0]) + efuF(v.u[1]) + efuF(v.u[2]) + efuF(v.u[3])); }
    inline uint32_t efuAtanXy(const Vec &v) { return efuBits(std::atan2(efuF(v.u[1]), efuF(v.u[0]))); }
    inline uint32_t efuAtanXz(const Vec &v) { return efuBits(std::atan2(efuF(v.u[2]), efuF(v.u[0]))); }
    inline uint32_t efuSqrt(uint32_t f) { return efuBits(std::sqrt(std::fabs(efuF(f)))); }
    inline uint32_t efuRsqrt(uint32_t f) { return efuBits(1.0f / std::sqrt(std::fabs(efuF(f)))); }
    inline uint32_t efuRcpr(uint32_t f) { return efuBits(1.0f / efuF(f)); }
    inline uint32_t efuSin(uint32_t f) { return efuBits(std::sin(efuF(f))); }
    inline uint32_t efuAtan(uint32_t f) { return efuBits(std::atan(efuF(f))); }
    inline uint32_t efuExp(uint32_t f) { return efuBits(std::exp(-efuF(f))); }

    // One translated image: the micro pairs it occupies (first .. pairs - 1) and their words (how the micro memory is
    // recognised), its function (runs from pc to the pair after the next E bit; returns where an MSCNT goes on; a branch
    // out of the image leaves io.fault at its target).
    struct Program
    {
        uint32_t first, pairs;
        uint64_t hash;
        const char *name;
        uint32_t (*run)(R5900Context *, Vu1Io &, uint32_t pc);
        const uint32_t *words; // (pairs - first) * 2: lower, upper
    };
    extern const Program kPrograms[];
    extern const size_t kProgramCount;

    // VIF1's command at w[i] (a code, then its data): run, the index past it returned. DIRECT / DIRECTHL are not
    // handled here (the caller's).
    size_t command(const uint32_t *w, size_t i, size_t size);
    // The frame's counts (programs run, unknown programs, kicks), reset by the call.
    void frameStats(uint64_t &calls, uint64_t &kicks, uint64_t &unknown);
    // VU1's and VIF1's state in save states.
    void state(bozo::state::Archive &a);
    // A reboot of the game: VU1 and VIF1 as at power-on.
    void reset();
    // MGP4_VU1_STATS=1: a line per frame (programs run, unknown, kicks).
    void report(uint64_t frame);
} // namespace mgp4::vu1
