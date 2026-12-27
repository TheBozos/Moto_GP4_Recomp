// What the game sends to VIF1 and the GIF, read as it starts each transfer (the engine completes it at once): the GIF
// packets go to the native GS reader (runtime/mgp4_gs.cpp) in the order the GS would take them. The game's drawing is
// PATH2 (VIF1 DIRECT) and PATH3 (the GIF's chains): no VU1 microprogram. The chains are walked as the DMAC walks a
// source chain (tags CNT / NEXT / REF / REFS / REFE / CALL / RET / END), VIF1's tags carrying two VIF codes when CHCR's
// TTE is set.
//
// MGP4_TRACE_DMA=<n>: the first <n> transfers of each channel counted (VIF commands, GIF packets of each kind), from
// frame MGP4_TRACE_DMA_FROM (default 0).
#include "mgp4_port.h"
#include "mgp4_gs.h"
#include "mgp4_vu1.h"
#ifdef MGP4_WITH_WINDOW
#include "bozo/app/profiler.h"
#endif
#include "bozo/libs/libraries.h"
#include "bozo/port.h"
#include "bozo/render/renderer.h"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace mgp4
{
    namespace
    {
        uint8_t *g_ram = nullptr;
        bool g_tagTrace = false; // (VIF0's chains: each tag printed)
        bool g_vifTrace = false; // (study: MGP4_TRACE_TADR's transfer, each VIF command printed)
        unsigned g_limit = 0, g_seen[3] = {};
        uint64_t g_fromFrame = 0;
        uint64_t g_otherVif = 0; // VIF1 codes the drawing does not take (counted for the trace)

        const uint8_t *at(uint32_t address)
        {
            static uint8_t zero[16] = {};
            if (address & 0x80000000u)
                return zero; // the scratchpad: not traced
            return g_ram + (address & 0x1fffff0u);
        }

        // The data words of a source chain from `tadr`, in order (tags' VIF codes included when `tte`).
        void chainWords(std::vector<uint32_t> &out, uint32_t tadr, bool tte, unsigned &tags)
        {
            out.clear();
            uint32_t stack[2] = {}, depth = 0;
            for (tags = 0; tags < 100000; ++tags)
            {
                uint32_t t[4];
                std::memcpy(t, at(tadr), 16);
                const uint32_t qwc = t[0] & 0xffffu, id = (t[0] >> 28) & 7u, addr = t[1] & 0x7ffffff0u;
                if (g_tagTrace)
                    std::printf("[mgp4:dma]   tag @%08x id %u qwc %u addr %08x vif %08x %08x\n", tadr, id, qwc, addr, t[2], t[3]);
                if (tte)
                {
                    // The tag's VIF codes are the upper half of its qword: two NOPs keep the stream's qword
                    // phase, which DIRECT's alignment counts on.
                    out.push_back(0);
                    out.push_back(0);
                    out.push_back(t[2]);
                    out.push_back(t[3]);
                }
                auto data = [&](uint32_t from) {
                    for (uint32_t q = 0; q < qwc; ++q)
                    {
                        uint32_t w[4];
                        std::memcpy(w, at(from + 16 * q), 16);
                        out.insert(out.end(), w, w + 4);
                    }
                };
                const uint32_t after = tadr + 16;
                switch (id)
                {
                case 0: data(addr); return;                       // REFE
                case 1: data(after); tadr = after + 16 * qwc; break;   // CNT
                case 2: data(after); tadr = addr; break;               // NEXT
                case 3: case 4: data(addr); tadr = after; break;       // REF, REFS
                case 5:                                                // CALL
                    data(after);
                    if (depth < 2) stack[depth++] = after + 16 * qwc;
                    tadr = addr;
                    break;
                case 6:                                                // RET
                    data(after);
                    if (!depth) return;
                    tadr = stack[--depth];
                    break;
                default: data(after); return;                      // END
                }
            }
            return;
        }

        void traceVif(const std::vector<uint32_t> &w)
        {
            std::map<std::string, unsigned> count;
            unsigned wl = 1, cl = 1, directQwords = 0, unpackWords = 0, mpgWords = 0;
            for (size_t i = 0; i < w.size();)
            {
                const uint32_t code = w[i++], cmd = (code >> 24) & 0x7fu, imm = code & 0xffffu, num = (code >> 16) & 0xffu;
                char name[32];
                if (cmd >= 0x60)
                {
                    const uint32_t vl = cmd & 3u, vn = (cmd >> 2) & 3u, n = num ? num : 256u;
                    const uint32_t reads = wl <= cl ? n : (n / wl) * cl + std::min(n % wl, cl);
                    const uint32_t words = (reads * (vn + 1) * (32u >> vl) + 31) / 32;
                    std::snprintf(name, sizeof name, "UNPACK %u-%u", vn + 1, 32u >> vl);
                    i += words;
                    unpackWords += words;
                }
                else
                    switch (cmd)
                    {
                    case 0x01: wl = (imm >> 8) & 0xff; cl = imm & 0xff; std::strcpy(name, "STCYCL"); break;
                    case 0x14: std::snprintf(name, sizeof name, "MSCAL %04x", imm * 8); break;
                    case 0x15: std::snprintf(name, sizeof name, "MSCALF %04x", imm * 8); break;
                    case 0x17: std::strcpy(name, "MSCNT"); break;
                    case 0x20: std::strcpy(name, "STMASK"); i += 1; break;
                    case 0x30: std::strcpy(name, "STROW"); i += 4; break;
                    case 0x31: std::strcpy(name, "STCOL"); i += 4; break;
                    case 0x4a: { const uint32_t n = num ? num : 256u; std::snprintf(name, sizeof name, "MPG @%04x", imm * 8); i += 2 * n; mpgWords += 2 * n; break; }
                    case 0x50: case 0x51: { const uint32_t q = imm ? imm : 65536u; std::strcpy(name, cmd == 0x50 ? "DIRECT" : "DIRECTHL"); i = (i + 3) & ~size_t(3); i += 4 * q; directQwords += q; break; }
                    default: std::snprintf(name, sizeof name, "%02x", cmd); break;
                    }
                ++count[name];
            }
            std::printf("[mgp4:dma] VIF1 %zu words: DIRECT %u qwords, UNPACK %u words, MPG %u words;", w.size(), directQwords,
                        unpackWords, mpgWords);
            for (const auto &[name, n] : count)
                std::printf(" %s x%u", name.c_str(), n);
            std::printf("\n");
        }

        void traceGif(const std::vector<uint32_t> &w)
        {
            unsigned packed = 0, reglist = 0, image = 0, primitives = 0;
            for (size_t i = 0; i + 4 <= w.size();)
            {
                const uint64_t lo = w[i] | uint64_t(w[i + 1]) << 32, hi = w[i + 2] | uint64_t(w[i + 3]) << 32;
                i += 4;
                const uint32_t nloop = lo & 0x7fffu, flg = (lo >> 58) & 3u, nreg = ((lo >> 60) & 15u) ? (lo >> 60) & 15u : 16u;
                if ((lo >> 46) & 1u)
                    ++primitives;
                (void)hi;
                if (flg == 0) { ++packed; i += 4ull * nloop * nreg; }
                else if (flg == 1) { ++reglist; i += 2ull * ((nloop * nreg + 1) & ~1u); }
                else { ++image; i += 4ull * nloop; }
            }
            std::printf("[mgp4:dma] GIF %zu qwords: %u PACKED, %u REGLIST, %u IMAGE tags (%u with PRIM)\n", w.size() / 4, packed,
                        reglist, image, primitives);
        }

        // VIF1's DIRECT / DIRECTHL payloads, in order, to the GS reader; the other codes skipped by their sizes.
        // VIF1's stream: DIRECT / DIRECTHL payloads to the GS reader (PATH2), everything else to the VU1 path
        // (runtime/mgp4_vu1.cpp: unpacks, MPG, MSCAL: the translated programs, whose kicks reach the reader as PATH1).
        void drawVif(const std::vector<uint32_t> &w)
        {
            for (size_t i = 0; i < w.size();)
            {
                const uint32_t code = w[i], cmd = (code >> 24) & 0x7fu, imm = code & 0xffffu;
                if (cmd == 0x50 || cmd == 0x51)
                {
                    const size_t q = imm ? imm : 65536u;
                    i = (i + 1 + 3) & ~size_t(3);
                    const size_t words = i < w.size() ? std::min(4 * q, w.size() - i) : 0;
                    if (words)
                        toGs(reinterpret_cast<const uint8_t *>(w.data() + i), words * 4);
                    i += 4 * q;
                    continue;
                }
                if (cmd >= 0x60 || cmd == 0x4a || cmd == 0x14 || cmd == 0x15 || cmd == 0x17)
                    ++g_otherVif;
                if (g_vifTrace)
                    std::printf("[mgp4:vif] %5zu: %08x\n", i, code);
                i = mgp4::vu1::command(w.data(), i, w.size());
            }
        }

        void nameThread([[maybe_unused]] const char *name) // (the window's profiler)
        {
#ifdef MGP4_WITH_WINDOW
            bozo::app::profiler::registerThread(name);
#endif
        }

        // The GS reader's thread: the drawing thread's second half. What VIF1 and the VU1 programs send the GS (PATH2's
        // DIRECTs, PATH1's kicks) and the GIF's own transfers go to it in order, many packets at a time, and it reads them
        // into the renderer's draws while the next vertices are transformed.
        struct ReadThread
        {
            struct Batch
            {
                bool movie = false;
                std::vector<uint8_t> bytes;
                std::vector<uint32_t> sizes; // each packet's
            };
            static constexpr size_t kBatch = 64 * 1024;
            std::mutex mutex;
            std::condition_variable work, done;
            std::deque<Batch> batches;
            std::vector<Batch> spare;
            Batch filling; // (the drawing thread's)
            bool busy = false, started = false;

            void run()
            {
                nameThread("GS reader");
                std::unique_lock<std::mutex> lock(mutex);
                for (;;)
                {
                    work.wait(lock, [this] { return !batches.empty(); });
                    Batch batch = std::move(batches.front());
                    batches.pop_front();
                    busy = true;
                    lock.unlock();
                    mgp4::gs::setMovie(batch.movie);
                    size_t at = 0;
                    for (const uint32_t size : batch.sizes)
                    {
                        mgp4::gs::packets(batch.bytes.data() + at, size);
                        at += size;
                    }
                    batch.bytes.clear();
                    batch.sizes.clear();
                    lock.lock();
                    if (spare.size() < 32)
                        spare.push_back(std::move(batch));
                    busy = false;
                    if (batches.empty())
                        done.notify_all();
                }
            }
            void add(const uint8_t *data, size_t size)
            {
                filling.bytes.insert(filling.bytes.end(), data, data + size);
                filling.sizes.push_back(static_cast<uint32_t>(size));
                if (filling.bytes.size() >= kBatch)
                    submit();
            }
            void submit()
            {
                if (filling.sizes.empty())
                    return;
                const bool movie = filling.movie;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (!started)
                    {
                        started = true;
                        std::thread([this] { run(); }).detach();
                    }
                    batches.push_back(std::move(filling));
                    filling = Batch{};
                    if (!spare.empty())
                    {
                        filling = std::move(spare.back());
                        spare.pop_back();
                    }
                }
                filling.movie = movie;
                work.notify_one();
            }
            void movie(bool playing) // (of the packets that follow)
            {
                if (filling.movie != playing)
                    submit();
                filling.movie = playing;
            }
            void drain()
            {
                std::unique_lock<std::mutex> lock(mutex);
                done.wait(lock, [this] { return batches.empty() && !busy; });
            }
        };
        ReadThread &readThread()
        {
            static ReadThread *s_thread = new ReadThread; // (never destroyed, as the drawing thread)
            return *s_thread;
        }
        thread_local bool t_drawing = false; // the drawing thread: its packets go on to the GS reader's

        // The drawing thread: the transfers' words, copied from RAM as each one starts (the game thread's part), are read
        // in order on two threads of their own: VIF1's codes with the VU1 programs they start on this one, the GS reader
        // with the renderer's draws on the next (ReadThread), as the console's VIF1, VU1 and GS run beside the EE. Nothing of it goes back to the game (VU1
        // and the GS write no RAM here), so the game runs the same. The game thread waits for both at each frame's end
        // (the renderer's frame is taken then), before a save state or a reset, and before the GS's memory is read back.
        // MGP4_DRAW_THREAD=0: all on the game thread (comparison); so too while MGP4_TRACE_DMA or MGP4_TRACE_TADR trace.
        void drawVif(const std::vector<uint32_t> &w);
        struct DrawThread
        {
            struct Job
            {
                uint32_t channel = 0;
                bool movie = false; // a movie played when it started (the game thread's, read as it was)
                std::vector<uint32_t> words;
            };
            std::mutex mutex;
            std::condition_variable work, done;
            std::deque<Job> jobs;
            std::vector<std::vector<uint32_t>> spare; // emptied word buffers, kept for the next transfers
            bool busy = false, started = false;

            void run()
            {
                nameThread("drawing");
                t_drawing = true;
                ReadThread &reader = readThread();
                std::unique_lock<std::mutex> lock(mutex);
                for (;;)
                {
                    work.wait(lock, [this] { return !jobs.empty(); });
                    Job job = std::move(jobs.front());
                    jobs.pop_front();
                    busy = true;
                    lock.unlock();
                    reader.movie(job.movie);
                    if (job.channel == 1u)
                        drawVif(job.words);
                    else
                        toGs(reinterpret_cast<const uint8_t *>(job.words.data()), job.words.size() * 4);
                    job.words.clear();
                    lock.lock();
                    if (jobs.empty())
                        reader.submit(); // (before the drain sees this thread idle)
                    if (spare.size() < 64)
                        spare.push_back(std::move(job.words));
                    busy = false;
                    if (jobs.empty())
                        done.notify_all();
                }
            }
            void push(uint32_t channel, std::vector<uint32_t> &&words)
            {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (!started)
                    {
                        started = true;
                        std::thread([this] { run(); }).detach();
                    }
                    jobs.push_back(Job{channel, mgp4::moviePlaying(), std::move(words)});
                }
                work.notify_one();
            }
            std::vector<uint32_t> buffer()
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (spare.empty())
                    return {};
                std::vector<uint32_t> out = std::move(spare.back());
                spare.pop_back();
                return out;
            }
            void drain()
            {
                std::unique_lock<std::mutex> lock(mutex);
                done.wait(lock, [this] { return jobs.empty() && !busy; });
            }
        };
        DrawThread &drawThread()
        {
            static DrawThread *s_thread = new DrawThread; // (never destroyed: its thread may still wait at exit)
            return *s_thread;
        }
        const bool g_drawThreadOn = [] { const char *e = std::getenv("MGP4_DRAW_THREAD"); return !(e && *e == '0'); }();

        void dmaStarted(uint32_t channel, const bozo::libs::IoState::Channel &c)
        {
            if (channel == 0u && g_limit)
            {
                // VIF0 (VU0's microcode and data): each MPG's destination and the first words it loads (study).
                const bool chain = ((c.chcr >> 2) & 3u) == 1u, tte = (c.chcr >> 6) & 1u;
                unsigned tags = 0;
                std::vector<uint32_t> w;
                if (chain)
                {
                    g_tagTrace = true;
                    chainWords(w, c.tadr, tte, tags);
                    g_tagTrace = false;
                }
                else
                    for (uint32_t q = 0; q < c.qwc; ++q)
                    {
                        uint32_t x[4];
                        std::memcpy(x, at(c.madr + 16 * q), 16);
                        w.insert(w.end(), x, x + 4);
                    }
                std::printf("[mgp4:dma] ch0 chcr %08x madr %08x qwc %u tadr %08x: %zu words\n", c.chcr, c.madr, c.qwc,
                            c.tadr, w.size());
                for (size_t i = 0; i < w.size(); ++i)
                    if (((w[i] >> 24) & 0x7fu) == 0x4au && i + 2 < w.size())
                        std::printf("[mgp4:dma]   MPG @%04x %u pairs: %08x %08x\n", (w[i] & 0xffffu) * 8,
                                    ((w[i] >> 16) & 0xffu) ? (w[i] >> 16) & 0xffu : 256u, w[i + 1], w[i + 2]);
            }
            if (channel != 1u && channel != 2u)
                return;
            const bool trace = g_limit && mgp4::gs::frame() >= g_fromFrame && g_seen[channel]++ < g_limit;
            const bool chain = ((c.chcr >> 2) & 3u) == 1u, tte = (c.chcr >> 6) & 1u;
            if (trace)
                std::printf("[mgp4:dma] ch%u chcr %08x madr %08x qwc %u tadr %08x\n", channel, c.chcr, c.madr, c.qwc, c.tadr);
            std::vector<uint32_t> words;
            unsigned tags = 0;
            static const uint32_t traceTadr = [] { const char *e = std::getenv("MGP4_TRACE_TADR"); return e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 0)) : 0u; }();
            const bool threaded = g_drawThreadOn && !g_limit && !traceTadr;
            if (threaded)
                words = drawThread().buffer();
            // MGP4_TRACE_TADR=<address>: the first chain from that tag, its tags and VIF codes printed (study).
            if (chain && traceTadr && c.tadr == traceTadr)
            {
                static int shown = 0;
                g_tagTrace = shown++ < 1;
            }
            if (chain)
                chainWords(words, c.tadr, channel == 1u && tte, tags);
            else
                for (uint32_t q = 0; q < c.qwc; ++q)
                {
                    uint32_t w[4];
                    std::memcpy(w, at(c.madr + 16 * q), 16);
                    words.insert(words.end(), w, w + 4);
                }
            if (threaded)
            {
                drawThread().push(channel, std::move(words));
                return;
            }
            g_vifTrace = g_tagTrace;
            if (traceTadr)
                g_tagTrace = false;
            mgp4::gs::setMovie(mgp4::moviePlaying());
            if (channel == 1u)
                drawVif(words);
            else
                mgp4::gs::packets(reinterpret_cast<const uint8_t *>(words.data()), words.size() * 4);
            g_vifTrace = false;
            if (!trace)
                return;
            if (channel == 1u)
                traceVif(words);
            else
                traceGif(words);
        }
    } // namespace

    void toGs(const uint8_t *data, size_t size)
    {
        if (t_drawing)
            readThread().add(data, size);
        else
            gs::packets(data, size);
    }

    void drainDrawing()
    {
        if (g_drawThreadOn)
        {
            drawThread().drain();
            readThread().drain();
        }
    }

    void installDrawing(bozo::libs::Libraries &libraries, uint8_t *ram)
    {
        const char *e = std::getenv("MGP4_TRACE_DMA");
        g_ram = ram;
        g_limit = e ? static_cast<unsigned>(std::strtoul(e, nullptr, 0)) : 0u;
        const char *from = std::getenv("MGP4_TRACE_DMA_FROM");
        g_fromFrame = from ? std::strtoull(from, nullptr, 0) : 0u;
        libraries.dmaStarted = dmaStarted;
        // The renderer shows what the GS reader draws: on, and presenting alone (no frame of the engine's own).
        auto &renderer = bozo::render::Renderer::instance();
        renderer.setEnabled(true);
        renderer.setPresentsAlone(true);
    }
} // namespace mgp4
