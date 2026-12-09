// MotoGP 4's movies, played natively. The game plays them (GP4MOVIE.BIN: the intro, the staff roll, the 192 x 144 clips)
// through a movie object (0x1b5130 starts movie n from the table at 0x568150, 0x1b5318 a file; its word +4 is 0 idle,
// 1 playing, -1 stopping) over its "nuMpeg" layer: decoder threads over libmpeg 3.1 that drive the IPU themselves. Only
// the movie object calls nuMpeg, through eleven small functions (0x2b92ec..0x2b9f80), and those are answered here: the
// pictures come from BozoEngine's MPEG-2 decoder (FFmpeg) instead of the IPU, and the game's own draw (0x1b5600) uploads
// each one from the buffer nuMpeg names (in 16 x 16 macroblocks, column by column: 1 KB each, RGBA) and draws it, the
// staff roll's text over it as on the console.
//
// GP4MOVIE.BIN: each movie is a run of 0x4000-byte blocks, a 0x40-byte header (+0 the type: 0 video, 1 sound; +8 the
// payload's bytes; +12 set on the movie's last block) then the payload. The video is a raw MPEG-2 elementary stream at
// 29.97 pictures a second; the sound (movies 19 and later) SPU ADPCM, 0x2000 bytes a block: 0x1000 of the left channel
// then 0x1000 of the right, 44100 Hz (0x2b9ee4's rate), resampled here to the mixer's 48 kHz.
//
// A window run plays them; a headless or scripted run (whose pad scripts count frames from boot) skips them as before.
// MGP4_MOVIES=1 plays them and MGP4_MOVIES=0 skips them in any run.
#include "mgp4_port.h"
#include "mgp4_functions.h"

#include "bozo/audio/port_stream.h"
#include "bozo/libs/cd.h"
#include "bozo/libs/mpeg.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <vector>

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
        uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
        std::string guestString(const uint8_t *ram, uint32_t address)
        {
            std::string s;
            for (uint32_t i = 0; i < 256; ++i)
            {
                const char c = static_cast<char>(ram[(address + i) & 0x1ffffffu]);
                if (!c)
                    break;
                s += c;
            }
            return s;
        }

        void ret(R5900Context *ctx, uint32_t v)
        {
            ctx->r[2].ud[0] = v;
            ctx->pc = ctx->r[31].uw[0];
        }

        constexpr uint32_t kBlock = 0x4000, kHeader = 0x40;

        // SPU ADPCM, one channel.
        struct Adpcm
        {
            int s1 = 0, s2 = 0;
            void decode(const uint8_t *data, size_t bytes, std::vector<int16_t> &out)
            {
                static const int kFilters[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
                for (size_t o = 0; o + 16 <= bytes; o += 16)
                {
                    const int shift = data[o] & 15, filter = std::min(data[o] >> 4, 4);
                    const int f0 = kFilters[filter][0], f1 = kFilters[filter][1];
                    for (int i = 2; i < 16; ++i)
                        for (int half = 0; half < 2; ++half)
                        {
                            int n = half ? data[o + i] >> 4 : data[o + i] & 15;
                            if (n > 7)
                                n -= 16;
                            int v = ((n << 12) >> shift) + ((s1 * f0 + s2 * f1 + 32) >> 6);
                            v = std::clamp(v, -32768, 32767);
                            s2 = s1;
                            s1 = v;
                            out.push_back(static_cast<int16_t>(v));
                        }
                }
            }
        };

        // RGBA (alpha 0x80, as the IPU's conversion gives it) from a decoded 4:2:0 picture, BT.601 video range.
        uint32_t rgba(const bozo::libs::YuvPicture &p, int x, int y)
        {
            const int w = p.width;
            const int Y = p.y[static_cast<size_t>(y) * w + x];
            const size_t ci = static_cast<size_t>(y / 2) * (w / 2) + x / 2;
            const int U = p.u[ci] - 128, V = p.v[ci] - 128;
            const int l = (9539 * (Y - 16)) >> 13;
            auto clamp = [](int v) { return static_cast<uint32_t>(v < 0 ? 0 : v > 255 ? 255 : v); };
            const uint32_t r = clamp(l + ((13074 * V) >> 13));
            const uint32_t g = clamp(l + ((-3210 * U) >> 13) + ((-6660 * V) >> 13));
            const uint32_t b = clamp(l + ((16524 * U) >> 13));
            return r | g << 8 | b << 16 | 0x80u << 24;
        }

        struct Movie
        {
            bool open = false, playing = false, paused = false, ended = false;
            uint32_t width = 0, height = 0, work = 0, workSize = 0;
            uint32_t lbn = 0, fileBytes = 0;  // GP4MOVIE.BIN on the disc
            uint64_t at = 0;                  // the next block's byte offset in the file
            bool lastBlock = false;           // the movie's last block was read
            uint32_t soundRate = 0;

            // The video: its bytes, cut into coded pictures (each from its first sequence or GOP header, else its
            // picture header) as CoD5's player cuts them.
            std::vector<uint8_t> es;
            size_t scanned = 0, cut = 0;
            bool pictureSeen = false, headerOpen = false, flushed = false;
            std::deque<std::vector<uint8_t>> coded;
            std::unique_ptr<bozo::libs::VideoDecoder> decoder;

            // The sound: decoded, resampled, waiting for the mixer.
            Adpcm left, right;
            double phase = 0.0;
            int16_t previous[2] = {0, 0};
            std::vector<int16_t> sound; // interleaved, 48 kHz

            // Pacing: the vblank the first picture was due at, the pictures given to the game, the vblank of the last
            // call (the draw asks up to three times a frame: one answer a frame).
            uint64_t start = 0, pausedAt = 0;
            uint32_t shown = 0;
            uint64_t lastCall = ~0ull;
            bool fresh = false;
        };
        Movie g_movie;
        bool g_skipping = false; // the current start was skipped (the old behaviour)

        bool g_byDefault = false;
        bool enabled()
        {
            if (const char *e = std::getenv("MGP4_MOVIES"))
                return e[0] == '1';
            return g_byDefault;
        }

        void scan(Movie &m)
        {
            size_t i = m.scanned;
            auto &es = m.es;
            while (i + 4 <= es.size())
            {
                if (es[i] == 0 && es[i + 1] == 0 && es[i + 2] == 1)
                {
                    const uint8_t code = es[i + 3];
                    const bool header = code == 0xB3 || code == 0xB8;
                    if ((header || code == 0x00) && m.pictureSeen && !(code == 0x00 && m.headerOpen))
                    {
                        m.coded.emplace_back(es.begin() + static_cast<std::ptrdiff_t>(m.cut), es.begin() + static_cast<std::ptrdiff_t>(i));
                        m.cut = i;
                        m.pictureSeen = false;
                    }
                    if (header)
                        m.headerOpen = true;
                    else if (code == 0x00)
                    {
                        m.pictureSeen = true;
                        m.headerOpen = false;
                    }
                    i += 4;
                }
                else
                    ++i;
            }
            m.scanned = i;
            if (m.cut > (1u << 20))
            {
                es.erase(es.begin(), es.begin() + static_cast<std::ptrdiff_t>(m.cut));
                m.scanned -= m.cut;
                m.cut = 0;
            }
        }

        void soundBlock(Movie &m, const uint8_t *data, uint32_t bytes)
        {
            if (bytes < 0x2000 || m.soundRate == 0)
                return;
            std::vector<int16_t> l, r;
            m.left.decode(data, 0x1000, l);
            m.right.decode(data + 0x1000, 0x1000, r);
            // Linear resampling to 48 kHz.
            const double step = static_cast<double>(m.soundRate) / 48000.0;
            const size_t n = std::min(l.size(), r.size());
            while (m.phase < static_cast<double>(n))
            {
                const size_t i = static_cast<size_t>(m.phase);
                const double f = m.phase - static_cast<double>(i);
                const int l0 = i == 0 ? m.previous[0] : l[i - 1], r0 = i == 0 ? m.previous[1] : r[i - 1];
                m.sound.push_back(static_cast<int16_t>(l0 + (l[i] - l0) * f));
                m.sound.push_back(static_cast<int16_t>(r0 + (r[i] - r0) * f));
                m.phase += step;
            }
            m.phase -= static_cast<double>(n);
            if (n)
            {
                m.previous[0] = l[n - 1];
                m.previous[1] = r[n - 1];
            }
        }

        // The next block of the movie: false at its end.
        bool readBlock(Runtime *rt, Movie &m)
        {
            if (m.lastBlock || m.at + kBlock > m.fileBytes)
                return false;
            bozo::libs::CdState &cd = bozo::port::libraries(rt).cd;
            uint8_t block[kBlock];
            if (!cd.disc.read(m.lbn + static_cast<uint32_t>(m.at / bozo::libs::kSectorBytes), kBlock / bozo::libs::kSectorBytes, block))
                return false;
            m.at += kBlock;
            const uint32_t bytes = std::min(le32(block + 8), kBlock - kHeader);
            m.lastBlock = block[12] != 0;
            if (block[0] == 0)
            {
                m.es.insert(m.es.end(), block + kHeader, block + kHeader + bytes);
                scan(m);
            }
            else if (block[0] == 1)
                soundBlock(m, block + kHeader, bytes);
            return true;
        }

        // The next picture in display order, false at the movie's end.
        bool nextPicture(Runtime *rt, Movie &m, bozo::libs::YuvPicture &out)
        {
            if (!m.decoder)
                return false;
            while (!m.decoder->next(out))
            {
                if (!m.coded.empty())
                {
                    m.decoder->picture(m.coded.front().data(), m.coded.front().size());
                    m.coded.pop_front();
                }
                else if (readBlock(rt, m))
                {
                }
                else if (m.pictureSeen)
                {
                    m.coded.emplace_back(m.es.begin() + static_cast<std::ptrdiff_t>(m.cut), m.es.end());
                    m.pictureSeen = false;
                    m.cut = m.es.size();
                }
                else if (!m.flushed)
                {
                    m.decoder->flush();
                    m.flushed = true;
                }
                else
                    return false;
            }
            return true;
        }

        // The picture into nuMpeg's buffer as the game's draw reads it: 16 x 16 blocks, x outer, y inner.
        void writePicture(uint8_t *ram, const Movie &m, const bozo::libs::YuvPicture &p)
        {
            const uint32_t w = std::min<uint32_t>(m.width, static_cast<uint32_t>(p.width) & ~15u);
            const uint32_t h = std::min<uint32_t>(m.height, static_cast<uint32_t>(p.height) & ~15u);
            uint32_t address = m.work;
            for (uint32_t bx = 0; bx < m.width; bx += 16)
                for (uint32_t by = 0; by < m.height; by += 16)
                {
                    uint32_t px[256];
                    for (uint32_t y = 0; y < 16; ++y)
                        for (uint32_t x = 0; x < 16; ++x)
                            px[y * 16 + x] = bx + x < w && by + y < h ? rgba(p, static_cast<int>(bx + x), static_cast<int>(by + y)) : 0x80000000u;
                    std::memcpy(ram + (address & 0x1ffffffu), px, sizeof px);
                    address += sizeof px;
                }
        }

        void pushSound(Runtime *rt, Movie &m)
        {
            if (m.sound.empty())
                return;
            bozo::audio::PortStream &audio = bozo::port::audioStream(rt);
            const size_t taken = audio.push(m.sound.data(), m.sound.size() / 2);
            m.sound.erase(m.sound.begin(), m.sound.begin() + static_cast<std::ptrdiff_t>(taken * 2));
            // A run whose mixer does not take it (no audio device): at most 4 s waits.
            constexpr size_t kMost = 2u * 48000u * 4u;
            if (m.sound.size() > kMost)
                m.sound.erase(m.sound.begin(), m.sound.end() - kMost);
        }

        void finish(Runtime *rt, bool clearSound)
        {
            if (clearSound)
                bozo::port::audioStream(rt).clear();
            g_movie = Movie{};
        }

        // ---- The movie object's start and exit ----------------------------------------------------------------------

        void skipStart(uint8_t *ram, R5900Context *ctx, uint32_t object)
        {
            std::printf("[mgp4:movie] movie skipped (object 0x%x, number %d)\n", object, int(ctx->r[9].sw[0]));
            setWord(ram, object + 0, 0);           // no work area
            setWord(ram, object + 12, 0);          // no sound stream to stop
            setWord(ram, object + 24, 0);          // no frame shown
            setWord(ram, object + 4, 0xffffffffu); // stopping: the next update asks for the exit
            ret(ctx, 1);
        }

        // Movie start (object, x, y, width, height, number): 0 when the object is busy, else 1.
        void movieStart(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t object = ctx->r[4].uw[0];
            if (word(ram, object + 4) != 0)
                return ret(ctx, 0);
            g_skipping = !enabled();
            if (g_skipping)
                return skipStart(ram, ctx, object);
            // MGP4_MOVIE_NUMBER=<n>: movie n where the intro (19) plays (study: the staff roll, 20..23, and the others
            // play from a bonus menu the game unlocks later).
            if (const char *n = std::getenv("MGP4_MOVIE_NUMBER"); n && ctx->r[9].sw[0] == 19)
                ctx->r[9].ud[0] = std::strtoul(n, nullptr, 0);
            func_0x1b5130(ram, ctx, rt);
        }
        void movieStartFile(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t object = ctx->r[4].uw[0];
            if (word(ram, object + 4) != 0)
                return ret(ctx, 0);
            g_skipping = !enabled();
            if (g_skipping)
                return skipStart(ram, ctx, object);
            func_0x1b5318(ram, ctx, rt);
        }
        // Movie exit (object): 1 when the movie is over (the caller then marks the object idle).
        void movieExit(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            if (g_skipping)
                return ret(ctx, 1);
            func_0x1b5540(ram, ctx, rt);
        }

        // ---- nuMpeg ---------------------------------------------------------------------------------------------------

        // Init (config: +4 width, +8 height; work area, its size).
        void mpegInit(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            finish(rt, false);
            const uint32_t config = ctx->r[4].uw[0];
            g_movie.width = word(ram, config + 4);
            g_movie.height = word(ram, config + 8);
            g_movie.work = ctx->r[5].uw[0];
            g_movie.workSize = ctx->r[6].uw[0];
            ret(ctx, 1);
        }

        // Open (path, byte offset, 0).
        void mpegOpen(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            Movie &m = g_movie;
            std::string path = guestString(ram, ctx->r[4].uw[0]);
            const uint32_t offset = ctx->r[5].uw[0];
            if (const size_t slash = path.find_last_of(":/\\"); slash != std::string::npos)
                path = path.substr(slash + 1);
            for (char &c : path)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            m.ended = true; // until it opens
            if (static_cast<uint64_t>(m.width) * m.height * 4u > m.workSize || m.width % 16 || m.height % 16 || !m.width || !m.height)
            {
                std::printf("[mgp4:movie] %ux%u does not fit the work area (%u bytes): not played\n", m.width, m.height, m.workSize);
                return ret(ctx, 1);
            }
            m.decoder = bozo::libs::makeVideoDecoder();
            if (!m.decoder)
            {
                std::printf("[mgp4:movie] no MPEG decoder in this build (FFmpeg): %s not played\n", path.c_str());
                return ret(ctx, 1);
            }
            bozo::libs::CdState &cd = bozo::port::libraries(rt).cd;
            std::string error;
            if (!cd.disc.isOpen() && (cd.imagePath.empty() || !cd.disc.open(cd.imagePath, error)))
            {
                std::printf("[mgp4:movie] no disc image: %s not played\n", path.c_str());
                return ret(ctx, 1);
            }
            if (!cd.disc.findFile(path, m.lbn, m.fileBytes) || offset >= m.fileBytes)
            {
                std::printf("[mgp4:movie] %s (+0x%x) not found on the disc\n", path.c_str(), offset);
                return ret(ctx, 1);
            }
            m.at = offset;
            m.open = true;
            m.ended = false;
            std::printf("[mgp4:movie] %s +0x%x: %ux%u\n", path.c_str(), offset, m.width, m.height);
            ret(ctx, 1);
        }

        // The sound's set-up (0, 0, rate, 0).
        void mpegSound(uint8_t *, R5900Context *ctx, Runtime *)
        {
            g_movie.soundRate = ctx->r[6].uw[0];
            ret(ctx, 0);
        }

        // Play, or go on after a pause.
        void mpegPlay(uint8_t *, R5900Context *ctx, Runtime *rt)
        {
            Movie &m = g_movie;
            const uint64_t now = bozo::port::vblankCount(rt);
            if (!m.playing)
                m.start = now;
            else if (m.paused)
                m.start += now - m.pausedAt;
            m.playing = true;
            m.paused = false;
            ret(ctx, 0);
        }
        void mpegPause(uint8_t *, R5900Context *ctx, Runtime *rt)
        {
            Movie &m = g_movie;
            if (m.playing && !m.paused)
            {
                m.paused = true;
                m.pausedAt = bozo::port::vblankCount(rt);
            }
            ret(ctx, 0);
        }

        // Whether a picture is in the buffer this frame: the draw then uploads it and draws it (both only then, so the
        // answer is yes on every frame a picture is held, not only on the frames a new one arrives).
        void mpegNewPicture(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            Movie &m = g_movie;
            const uint64_t now = bozo::port::vblankCount(rt);
            if (now != m.lastCall)
            {
                m.lastCall = now;
                m.fresh = false;
                if (m.open && m.playing && !m.paused && !m.ended)
                {
                    // Two vblanks a picture (29.97 a second); one late picture or more are dropped, not slowed.
                    const uint64_t due = (now - m.start) / 2 + 1;
                    bozo::libs::YuvPicture picture;
                    bool have = false;
                    while (m.shown < due)
                    {
                        if (!nextPicture(rt, m, picture))
                        {
                            m.ended = true;
                            std::printf("[mgp4:movie] ended after %u pictures\n", m.shown);
                            break;
                        }
                        have = true;
                        ++m.shown;
                    }
                    if (have)
                        writePicture(ram, m, picture);
                }
                m.fresh = m.open && m.shown > 0 && !m.ended;
                pushSound(rt, m);
            }
            ret(ctx, m.fresh ? 1 : 0);
        }

        // The picture buffer.
        void mpegBuffer(uint8_t *, R5900Context *ctx, Runtime *) { ret(ctx, g_movie.work); }

        // Whether the movie is over.
        void mpegEnded(uint8_t *, R5900Context *ctx, Runtime *) { ret(ctx, g_movie.ended ? 1 : 0); }

        // Stop (the game's skip, or the end).
        void mpegStop(uint8_t *, R5900Context *ctx, Runtime *rt)
        {
            Movie &m = g_movie;
            if (!m.ended)
            {
                std::printf("[mgp4:movie] stopped after %u pictures\n", m.shown);
                bozo::port::audioStream(rt).clear();
                m.sound.clear();
            }
            m.ended = true;
            ret(ctx, 0);
        }

        // Whether the exit may go on, and the exit.
        void mpegCanExit(uint8_t *, R5900Context *ctx, Runtime *) { ret(ctx, 1); }
        void mpegExit(uint8_t *, R5900Context *ctx, Runtime *rt)
        {
            finish(rt, false);
            ret(ctx, 1);
        }

        // The movie object's wrappers that reach nuMpeg by a tail jump (which the overrides above do not see): while
        // the object plays (+4 == 1), ended, pause and play; otherwise 0.
        void objectEnded(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            if (word(ram, ctx->r[4].uw[0] + 4) != 1)
                return ret(ctx, 0);
            mpegEnded(ram, ctx, rt);
        }
        void objectPause(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            if (word(ram, ctx->r[4].uw[0] + 4) != 1)
                return ret(ctx, 0);
            mpegPause(ram, ctx, rt);
        }
        void objectPlay(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            if (word(ram, ctx->r[4].uw[0] + 4) != 1)
                return ret(ctx, 0);
            mpegPlay(ram, ctx, rt);
        }
    } // namespace

    void setMoviesByDefault(bool play) { g_byDefault = play; }
    bool moviePlaying() { return g_movie.open && !g_skipping; }
    // A state loaded while a movie plays: states hold no movie (none is saved during one), so the player closes.
    void closeMovieForLoad()
    {
        if (g_movie.open && !g_skipping)
            std::printf("[mgp4:movie] closed by a loaded state\n");
        g_movie = Movie{};
    }

    void installMovies(bozo::port::Registry &r)
    {
        r.registerFunction(0x1b5130, movieStart);     // start a movie by number (a literal: tools/mgp4_overrides_list.py reads it)
        r.registerFunction(0x1b5318, movieStartFile); // start a movie from a file
        r.registerFunction(0x1b5540, movieExit);      // a stopping movie's exit
        r.registerFunction(0x1b54c0, objectEnded);
        r.registerFunction(0x1b5470, objectPause);
        r.registerFunction(0x1b5498, objectPlay);
        r.registerFunction(0x2b92ec, mpegInit);
        r.registerFunction(0x2b9510, mpegOpen);
        r.registerFunction(0x2b9ee4, mpegSound);
        r.registerFunction(0x2b9ab4, mpegPlay);
        r.registerFunction(0x2b9b9c, mpegPause);
        r.registerFunction(0x2b9c84, mpegNewPicture);
        r.registerFunction(0x2b9f80, mpegBuffer);
        r.registerFunction(0x2b9a38, mpegEnded);
        r.registerFunction(0x2b95a4, mpegStop);
        r.registerFunction(0x2b93c8, mpegCanExit);
        r.registerFunction(0x2b9444, mpegExit);
    }
} // namespace mgp4
