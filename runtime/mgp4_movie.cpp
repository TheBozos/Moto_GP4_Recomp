// MotoGP 4's movies, skipped for now. The game plays its movies (GP4MOVIE.BIN: the intro and the attract loop) through
// a movie object (0x1b5130 / 0x1b5318 start one; its word +4 is 0 idle, 1 playing, -1 stopping) over its own "nuMpeg"
// layer (0x2b9xxx..0x2bdxxx: decoder threads over libmpeg 3.1, which drive the IPU's registers themselves). BozoEngine
// answers libmpeg at its API (sceMpeg*), but the symbol map does not name libmpeg 3.1 yet, so the decoder threads would
// reach the IPU. Until the movies are played natively, a start leaves the object stopping (-1) and its exit (0x1b5540)
// reports the movie over at once: the game goes on as after the movie's end.
#include "mgp4_port.h"

#include <cstdio>
#include <cstring>

namespace mgp4
{
    namespace
    {
        uint32_t word(const uint8_t *ram, uint32_t address)
        {
            uint32_t v = 0;
            std::memcpy(&v, ram + (address & 0x1ffffffu), 4);
            return v;
        }
        void setWord(uint8_t *ram, uint32_t address, uint32_t v) { std::memcpy(ram + (address & 0x1ffffffu), &v, 4); }

        void ret(R5900Context *ctx, uint32_t v)
        {
            ctx->r[2].ud[0] = v;
            ctx->pc = ctx->r[31].uw[0];
        }

        // Movie start (object, ...): 0 when the object is busy, else 1, the object then stopping with nothing to free.
        void movieStart(uint8_t *ram, R5900Context *ctx, Runtime *)
        {
            const uint32_t object = ctx->r[4].uw[0];
            if (word(ram, object + 4) != 0)
                return ret(ctx, 0);
            std::printf("[mgp4:movie] movie skipped (object 0x%x, number %d)\n", object, int(ctx->r[9].sw[0]));
            setWord(ram, object + 0, 0);       // no work area
            setWord(ram, object + 12, 0);      // no sound stream to stop
            setWord(ram, object + 24, 0);      // no frame shown
            setWord(ram, object + 4, 0xffffffffu); // stopping: the next update asks for the exit
            ret(ctx, 1);
        }

        // Movie exit (object): 1, the movie over (the caller then marks the object idle).
        void movieExit(uint8_t *, R5900Context *ctx, Runtime *) { ret(ctx, 1); }
    } // namespace

    void installMovies(bozo::port::Registry &r)
    {
        r.registerFunction(0x1b5130, movieStart); // start a movie by number (a literal: tools/mgp4_overrides_list.py reads it)
        r.registerFunction(0x1b5318, movieStart); // start a movie (attract)
        r.registerFunction(0x1b5540, movieExit);  // a stopping movie's exit
    }
} // namespace mgp4
