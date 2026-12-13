// MotoGP 4's GIF packets drawn natively: the game's display lists read as data (no emulation: docs/RECOMP_NOTES.md,
// "Drawing"). No GS is modelled: nothing is rasterised and nothing draws into a copy of the GS's memory. Each primitive
// the packets describe (sprites, triangles, strips, fans, lines) and the register state it is drawn with (PRIM, TEX0,
// CLAMP, ALPHA, TEST, ZBUF, XYOFFSET) becomes a draw of BozoEngine's renderer, in the GS's own screen coordinates.
//
// Textures: the game uploads them with IMAGE transfers (BITBLTBUF, TRXPOS, TRXREG, TRXDIR, then the data). The uploads
// are kept in the GS's memory arrangement (runtime/mgp4_gs_layout.h) so that a texture is decoded as the GS reads it:
// T8 / T4 data with their palettes beside them. A texture is decoded once per TEX0 and the uploads it was read from (a
// generation per 8 KB page). The same memory answers the game's readbacks (storeImage).
//
// The reader is EyeToy_Recomp's (runtime/eyetoy_gs.cpp), renamed. Comments further down that speak of "the game"
// (its double buffering at blocks 0 and 0x8c0, Beat Freak's fade-in, the camera picture, Z32 3D) still describe EyeToy:
// Play's, kept as they were until MotoGP 4's own drawing is read (its front end: context 2, 512 x 448, T4 / T8
// textures in a temp area at block 0x2d80 sent each frame).
#include "mgp4_gs.h"
#include "mgp4_gs_layout.h"
#include "mgp4_port.h"
#include "bozo/render/renderer.h"
#include "bozo/state.h"
#include "bozo/render/texture.h"
#include "bozo/render/texture_dump.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace mgp4::gs
{
    namespace
    {
        using bozo::render::Material;
        using bozo::render::Texture;
        using bozo::render::Vertex;
        using namespace gslayout;

        // ---- The uploads, in the GS's memory arrangement (4 MB) --------------------------------------------------------
        std::vector<uint32_t> g_mem(1u << 20);
        std::array<uint32_t, 512> g_pageGeneration{};
        uint32_t g_generation = 1;
        uint8_t *bytes() { return reinterpret_cast<uint8_t *>(g_mem.data()); }

        // A pixel of an IMAGE transfer. A page's generation moves only when its contents change: the game sends many of
        // its textures again every frame, to the same place, and those need no new decode (nor a new upload to the GPU).
        void writePixel(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t v)
        {
            uint32_t word = 0;
            bool changed = false;
            const auto store32 = [&](uint32_t w, uint32_t value) {
                word = w;
                changed = g_mem[w] != value;
                g_mem[w] = value;
            };
            switch (psm)
            {
            case 0x00: store32(addr32(bp, bw, x, y), v); break;
            case 0x01: { const uint32_t w = addr32(bp, bw, x, y); store32(w, (g_mem[w] & 0xFF000000u) | (v & 0xFFFFFFu)); break; }
            case 0x02: case 0x0a:
            {
                const uint32_t h = addr16(bp, bw, x, y, psm == 0x0a);
                uint16_t &d = reinterpret_cast<uint16_t *>(g_mem.data())[h];
                changed = d != static_cast<uint16_t>(v);
                d = static_cast<uint16_t>(v);
                word = h >> 1;
                break;
            }
            case 0x13:
            {
                const uint32_t b = addr8(bp, bw, x, y);
                changed = bytes()[b] != static_cast<uint8_t>(v);
                bytes()[b] = static_cast<uint8_t>(v);
                word = b >> 2;
                break;
            }
            case 0x14:
            {
                const uint32_t n = addr4(bp, bw, x, y);
                uint8_t &b = bytes()[n >> 1];
                const uint8_t nb = (n & 1) ? static_cast<uint8_t>((b & 0x0F) | ((v & 0xF) << 4)) : static_cast<uint8_t>((b & 0xF0) | (v & 0xF));
                changed = b != nb;
                b = nb;
                word = n >> 3;
                break;
            }
            case 0x1b: { const uint32_t w = addr32(bp, bw, x, y); store32(w, (g_mem[w] & 0x00FFFFFFu) | ((v & 0xFF) << 24)); break; }
            case 0x24: { const uint32_t w = addr32(bp, bw, x, y); store32(w, (g_mem[w] & 0xF0FFFFFFu) | ((v & 0xF) << 24)); break; }
            case 0x2c: { const uint32_t w = addr32(bp, bw, x, y); store32(w, (g_mem[w] & 0x0FFFFFFFu) | ((v & 0xF) << 28)); break; }
            default: return;
            }
            if (changed)
                g_pageGeneration[(word >> 11) & 511] = g_generation;
        }

        uint32_t readPixel(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y)
        {
            switch (psm)
            {
            case 0x00: case 0x01: return g_mem[addr32(bp, bw, x, y)];
            case 0x02: case 0x0a: return reinterpret_cast<const uint16_t *>(g_mem.data())[addr16(bp, bw, x, y, psm == 0x0a)];
            case 0x13: return bytes()[addr8(bp, bw, x, y)];
            case 0x14: { const uint32_t n = addr4(bp, bw, x, y); return (bytes()[n >> 1] >> ((n & 1) * 4)) & 0xF; }
            case 0x1b: return g_mem[addr32(bp, bw, x, y)] >> 24;
            case 0x24: return (g_mem[addr32(bp, bw, x, y)] >> 24) & 0xF;
            case 0x2c: return g_mem[addr32(bp, bw, x, y)] >> 28;
            default: return 0;
            }
        }

        // ---- The registers -------------------------------------------------------------------------------------------
        struct Context
        {
            uint64_t tex0 = 0, tex1 = 0, clamp = 0, xyoffset = 0, alpha = 0, test = 0, frame = 0, zbuf = 0, scissor = 0, fba = 0;
        };
        struct State
        {
            uint64_t prim = 0, prmode = 0, prmodecont = 1, rgbaq = 0x3F80000080808080ull, st = 0, uv = 0, texa = 0;
            uint64_t bitbltbuf = 0, trxpos = 0, trxreg = 0, fogcol = 0;
            float q = 1.0f;
            Context ctx[2];
        } g_s;

        // An IMAGE transfer in progress.
        struct Image
        {
            bool active = false;
            uint32_t bp = 0, bw = 0, psm = 0, x0 = 0, y0 = 0, w = 0, h = 0, x = 0, y = 0;
            uint8_t carry[4] = {};   // CT24: a pixel's bytes cut by the quadword's end
            uint32_t carried = 0;
        } g_image;

        struct Counts
        {
            uint64_t prims = 0, batches = 0, decoded = 0, uploads = 0, uploadBytes = 0, skipped = 0, uploadsSkipped = 0;
            uint64_t uploadsRestored = 0; // repeated uploads copied back from a snapshot
            uint64_t reused = 0; // textures whose pages changed back to contents decoded before
        } g_counts;

        // ---- Textures ------------------------------------------------------------------------------------------------
        // A decoded texture and the contents it was decoded from (a hash of the bytes it reads, palette included).
        struct Decoded
        {
            std::shared_ptr<Texture> texture;
            uint64_t content = 0;
        };
        struct Cached
        {
            std::shared_ptr<Texture> texture;
            uint64_t stamp = 0;
            uint64_t content = 0;
            std::array<Decoded, 3> older; // earlier contents at the same TEX0, newest first
        };
        std::unordered_map<uint64_t, Cached> g_textures;
        uint64_t g_frame = 0; // the frames begun (texture dumps)
        bool g_movie = false; // a movie played when these packets were sent (setMovie)
        std::map<std::tuple<uint64_t, uint64_t, uint64_t, uint64_t>, uint64_t> g_texTrace;

        uint32_t expand16(uint32_t c)
        {
            const uint32_t r = (c & 0x1F) << 3, g = ((c >> 5) & 0x1F) << 3, b = ((c >> 10) & 0x1F) << 3;
            const uint32_t ta0 = g_s.texa & 0xFF, ta1 = (g_s.texa >> 32) & 0xFF;
            const bool aem = (g_s.texa >> 15) & 1;
            const uint32_t a = (c & 0x8000) ? ta1 : (aem && (c & 0x7FFF) == 0 ? 0 : ta0);
            return r | (g << 8) | (b << 16) | (a << 24);
        }

        // The pages a texture reads (its data and its palette), for the cache's stamp.
        uint64_t stampFor(uint32_t tbp, uint32_t bytesSpan, uint32_t cbp, bool palette)
        {
            uint64_t h = 1469598103934665603ull;
            const uint32_t first = tbp >> 5, last = std::min<uint32_t>(511, (tbp * 256 + bytesSpan + 8191) / 8192);
            for (uint32_t p = first; p <= last && p < 512; ++p)
                h = (h ^ g_pageGeneration[p]) * 1099511628211ull;
            if (palette)
                h = (h ^ g_pageGeneration[(cbp >> 5) & 511]) * 1099511628211ull;
            return h;
        }

        // A hash of the bytes a texture reads: its data (blocks from TBP on) and, indexed, its palette's 1 KB at CBP
        // (CSM1's 16 x 16 entries of CT32, or any CSA's 16).
        uint64_t contentHash(uint32_t tbp, uint32_t span, uint32_t cbp, bool palette)
        {
            auto hash = [](uint64_t h, size_t at, size_t size) {
                const size_t total = g_mem.size() * 4;
                at = std::min(at, total);
                size = std::min(size, total - at);
                const uint8_t *p = bytes() + at;
                uint64_t a = h, b = h ^ 0x9E3779B97F4A7C15ull; // two chains: half the multiply latency
                size_t i = 0;
                for (; i + 16 <= size; i += 16)
                {
                    uint64_t u, v;
                    std::memcpy(&u, p + i, 8);
                    std::memcpy(&v, p + i + 8, 8);
                    a = (a ^ u) * 0xFF51AFD7ED558CCDull;
                    b = (b ^ v) * 0xC4CEB9FE1A85EC53ull;
                    a ^= a >> 29;
                    b ^= b >> 31;
                }
                for (; i < size; ++i)
                    a = (a ^ p[i]) * 0x100000001B3ull;
                return (a ^ (b * 0x9E3779B97F4A7C15ull)) + size;
            };
            uint64_t h = hash(0x51ED270B27D2B4A1ull, size_t(tbp) * 256, span);
            if (palette)
                h = hash(h, size_t(cbp) * 256, 1024);
            return h;
        }

        std::shared_ptr<const Texture> texture(uint64_t tex0)
        {
            const uint32_t tbp = tex0 & 0x3FFF, tbw = (tex0 >> 14) & 0x3F, psm = (tex0 >> 20) & 0x3F;
            const uint32_t tw = 1u << std::min<uint32_t>((tex0 >> 26) & 0xF, 10), th = 1u << std::min<uint32_t>((tex0 >> 30) & 0xF, 10);
            const uint32_t cbp = (tex0 >> 37) & 0x3FFF, cpsm = (tex0 >> 51) & 0xF, csm = (tex0 >> 55) & 1, csa = (tex0 >> 56) & 0x1F;
            const bool indexed = psm == 0x13 || psm == 0x14 || psm == 0x1b || psm == 0x24 || psm == 0x2c;
            const uint32_t bpp = psm == 0x00 || psm == 0x01 ? 32 : psm == 0x02 || psm == 0x0a ? 16 : (psm == 0x13 || psm == 0x1b) ? 8 : 4;
            const uint32_t span = std::max(tbw, 1u) * 64 * th * bpp / 8;
            const uint64_t key = tex0 & 0x3FFFFFFFFFFFFFFFull ^ (g_s.texa * 0x9E3779B97F4A7C15ull);
            const uint64_t stamp = stampFor(tbp, span, cbp, indexed);
            Cached &c = g_textures[key];
            if (c.texture && c.stamp == stamp)
                return c.texture;
            // Its pages changed. The game often puts another picture there and its own texture back, every frame (the
            // camera's picture over the hub's 256 x 1024 T4 texture): the bytes the texture reads say whether it is
            // one decoded already.
            const uint64_t content = contentHash(tbp, span, cbp, indexed);
            if (c.texture && c.content == content)
            {
                c.stamp = stamp;
                return c.texture;
            }
            for (size_t i = 0; i < c.older.size(); ++i)
                if (c.older[i].texture && c.older[i].content == content)
                {
                    Decoded found = std::move(c.older[i]);
                    for (size_t j = i; j > 0; --j)
                        c.older[j] = std::move(c.older[j - 1]);
                    c.older[0] = {std::move(c.texture), c.content};
                    c.texture = std::move(found.texture);
                    c.content = content;
                    c.stamp = stamp;
                    ++g_counts.reused;
                    return c.texture;
                }
            if (c.texture)
            {
                for (size_t j = c.older.size() - 1; j > 0; --j)
                    c.older[j] = std::move(c.older[j - 1]);
                c.older[0] = {std::move(c.texture), c.content};
            }
            c.content = content;
            auto t = std::make_shared<Texture>();
            t->width = tw;
            t->height = th;
            t->key = key;
            t->version = ++g_counts.decoded;
            t->rgba.resize(size_t(tw) * th);
            // The palette (CSM1: 16 x 16 for T8, 8 x 2 per CSA for T4, CT32 or CT16).
            std::array<uint32_t, 256> clut{};
            if (indexed)
            {
                const uint32_t n = (psm == 0x13 || psm == 0x1b) ? 256 : 16;
                for (uint32_t i = 0; i < n; ++i)
                {
                    const uint32_t entry = (n == 16 ? csa * 16 : 0) + i;
                    uint32_t x, y;
                    if (csm == 0)
                        bozo::render::csm1Position(entry & 0xFF, x, y);
                    else
                        x = entry, y = 0;
                    const uint32_t v = readPixel(cpsm == 0 ? 0x00 : cpsm, cbp, 1, x, y);
                    clut[i] = cpsm == 0 ? v : expand16(v);
                }
            }
            const uint32_t bw = std::max(tbw, 1u);
            for (uint32_t y = 0; y < th; ++y)
                for (uint32_t x = 0; x < tw; ++x)
                {
                    const uint32_t v = readPixel(psm, tbp, bw, x, y);
                    uint32_t rgba;
                    switch (psm)
                    {
                    case 0x00: rgba = v; break;
                    case 0x01: rgba = (v & 0xFFFFFF) | ((g_s.texa & 0xFF) << 24); break;
                    case 0x02: case 0x0a: rgba = expand16(v); break;
                    default: rgba = clut[v & 0xFF]; break;
                    }
                    t->rgba[size_t(y) * tw + x] = rgba;
                }
            // The game's art: a player's texture pack replaces it by its identity (F2, Video, Texture pack), and
            // PS2X_TEXTURE_DUMP=1 writes each one once as <identity>.png to start a pack (docs/TEXTURE_PACKS.md). Not
            // a movie's pictures: while one plays, each picture is uploaded as a 1024 x 1024 CT32 texture (3,490 of
            // them, 14 GB, in a dump through the intro and the demo).
            t->asset = !(psm <= 0x01 && g_movie);
            if (bozo::render::TextureDump &dump = bozo::render::TextureDump::instance(); dump.active())
            {
                static const bool columns = [&dump] { dump.setSourceColumns("psm\ttex0\ttexa"); return true; }();
                (void)columns;
                char source[96];
                std::snprintf(source, sizeof(source), "%02x\t%016llx\t%llx", psm, static_cast<unsigned long long>(tex0),
                              static_cast<unsigned long long>(g_s.texa));
                dump.note(*t, source);
            }
            c.texture = t;
            c.stamp = stamp;
            // MGP4_DUMP_TEXTURES=<frame>:<folder>: the textures decoded from that frame on as PAM files (RGBA, alpha doubled
            // from the GS's 0x80), named by TEX0 (study).
            static const char *dump = std::getenv("MGP4_DUMP_TEXTURES");
            if (dump && g_frame >= std::strtoull(dump, nullptr, 0))
                if (const char *dir = std::strchr(dump, ':'))
                {
                    char name[512];
                    std::snprintf(name, sizeof(name), "%s/tex_%016llx.pam", dir + 1, static_cast<unsigned long long>(tex0));
                    if (FILE *f = std::fopen(name, "wb"))
                    {
                        std::fprintf(f, "P7%cWIDTH %u%cHEIGHT %u%cDEPTH 4%cMAXVAL 255%cTUPLTYPE RGB_ALPHA%cENDHDR%c", 10, tw, 10, th,
                                     10, 10, 10, 10, 10);
                        for (uint32_t px : t->rgba)
                        {
                            const uint32_t a = std::min<uint32_t>((px >> 24) * 2, 255);
                            const uint8_t b4[4] = {static_cast<uint8_t>(px), static_cast<uint8_t>(px >> 8),
                                                   static_cast<uint8_t>(px >> 16), static_cast<uint8_t>(a)};
                            std::fwrite(b4, 1, 4, f);
                        }
                        std::fclose(f);
                    }
                }
            return t;
        }

        // ---- Draws ---------------------------------------------------------------------------------------------------
        struct GsVertex
        {
            float x, y, z, u, v, q;
            uint32_t rgba;
            float fog;
        };
        std::vector<GsVertex> g_queue;

        // The batch being built: one material and texture, its triangles' vertices.
        struct Batch
        {
            Material material;
            std::shared_ptr<const Texture> texture;
            uint64_t key = ~0ull;
            int fixAlpha = -1;
            float clip[4] = {0, 0, 0, 0}; // SCISSOR, in the screen's pixels
            float scaleX = 1.0f, scaleY = 1.0f; // a target's pixels over the screen (the renderer maps it onto its image)
            float uvWidth = 0.0f, uvHeight = 0.0f; // a sampled image's size in texels (0: the screen's)
            std::vector<Vertex> vertices;
        } g_batch;
        constexpr float kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        bool g_inFrame = false;
        // The picture's size in the GS's screen pixels: context 1's SCISSOR as the frame before left it. The game draws
        // fields (640 x 224, the GS's interlaced field mode), and the display doubles them.
        float g_screenWidth = 640.0f, g_screenHeight = 224.0f;
        // The Z buffer's range from ZBUF's PSM (Z32, Z24, Z16 / Z16S): the game's is Z32 (its 3D's Z run to 2^32).
        float g_depthMax = 4294967295.0f;

        void flush()
        {
            if (!g_batch.vertices.empty() && g_inFrame)
            {
                auto &r = bozo::render::Renderer::instance();
                r.setClip(g_batch.clip[0], g_batch.clip[1], g_batch.clip[2], g_batch.clip[3]);
                if (g_batch.texture)
                    r.draw(g_batch.material, kIdentity, g_batch.vertices.data(), static_cast<uint32_t>(g_batch.vertices.size()), g_batch.texture);
                else
                    r.draw(g_batch.material, kIdentity, g_batch.vertices.data(), static_cast<uint32_t>(g_batch.vertices.size()));
                ++g_counts.batches;
            }
            g_batch.vertices.clear();
        }

        // Draws that reach each pixel at most once: TEST.DATE passing where alpha bit 7 is clear, FBA setting it as they
        // write (the race's bike shadow: overlapping triangles, one darkening). The renderer tests DATE against a copy
        // per batch, so a batch's overlaps would stack: instead the run is drawn opaque into an image of its own,
        // against the frame's depth, and that image blended over the frame once when the run ends.
        constexpr uint8_t kOnceImage = 9;
        bool g_onceRun = false;
        Material g_onceBlend;
        uint32_t g_onceRuns = 0, g_onceVertices = 0; // this frame's (MGP4_TRACE_ONCE=1: printed at its end)

        void finishOnce()
        {
            if (!g_onceRun)
                return;
            g_onceRun = false;
            ++g_onceRuns;
            if (!g_inFrame)
                return;
            Material m = g_onceBlend;
            m.target = 0;
            m.frameDepth = false;
            m.fromFrame = 1;
            m.source = kOnceImage;
            m.textured = true;
            m.textureFunction = Material::TextureFunction::Decal;
            m.textureAlpha = true;
            m.nearest = true;
            m.depthTest = m.depthWrite = false;
            m.destinationAlpha = Material::DestinationAlpha::Off;
            m.alphaTest = false;
            m.fog = false;
            m.uvBounds[0] = m.uvBounds[1] = m.uvBounds[2] = m.uvBounds[3] = 0.0f;
            const float w = g_screenWidth, h = g_screenHeight;
            Vertex q[6];
            const float corner[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
            for (int i = 0; i < 6; ++i)
            {
                q[i].x = corner[i][0] * w;
                q[i].y = corner[i][1] * h;
                q[i].z = 0.0f;
                q[i].u = corner[i][0];
                q[i].v = corner[i][1];
                q[i].rgba = 0x80808080u;
                q[i].fog = 1.0f;
                q[i].q = 1.0f;
            }
            bozo::render::Renderer::instance().clearClip(); // (the run's own draws were clipped)
            bozo::render::Renderer::instance().draw(m, kIdentity, q, 6);
            ++g_counts.batches;
        }

        // The batch's fixed alpha (ALPHA's FIX, for its equations with C = FIX): the vertices' alpha, the texture's not
        // read; -1: none.
        int g_fixAlpha = -1;

        Material material(const Context &c, uint64_t attrs)
        {
            Material m;
            g_fixAlpha = -1;
            m.textured = (attrs >> 4) & 1;
            m.tex0 = c.tex0;
            m.texa = g_s.texa;
            // ALPHA: (A - B) * C / 128 + D, A / B / D: 0 Cs, 1 Cd, 2 zero; C: 0 As, 1 Ad, 2 FIX.
            if ((attrs >> 6) & 1)
            {
                const uint32_t a = c.alpha & 3, b = (c.alpha >> 2) & 3, cc = (c.alpha >> 4) & 3, d = (c.alpha >> 6) & 3;
                if (a == 0 && b == 1 && cc == 0 && d == 1)
                    m.blend = Material::Blend::Alpha;
                else if (a == 0 && b == 2 && cc == 0 && d == 1)
                    m.blend = Material::Blend::Additive;
                else if (a == 0 && b == 2 && cc == 1 && d == 1)
                    m.blend = Material::Blend::AdditiveByDestination;
                else if (cc == 2 && a == 0 && b == 2 && d == 1)
                {
                    // Cs * FIX + Cd: additive by FIX at any FIX (0x80 is 1.0; the race's reflections add their image so).
                    g_fixAlpha = static_cast<int>(std::min<uint64_t>((c.alpha >> 32) & 0xFF, 0x80));
                    m.blend = Material::Blend::Additive;
                }
                else if (cc == 2 && a == 0 && b == 1 && d == 1 && ((c.alpha >> 32) & 0xFF) < 0x80)
                {
                    // FIX (bits 32-39) below 0x80 instead of an alpha: (Cs - Cd) * FIX + Cd a blend by FIX, Cs * FIX + Cd
                    // an additive one: the vertices carry FIX as their alpha, the texture's not read. At 0x80 and up
                    // (Cs's own colour) the source alpha's blend is kept: what the game's sprites drawn that way show.
                    g_fixAlpha = static_cast<int>((c.alpha >> 32) & 0xFF);
                    m.blend = b == 1 ? Material::Blend::Alpha : Material::Blend::Additive;
                }
                else if (a == 0 && b == 1 && d == 1)
                    m.blend = Material::Blend::Alpha; // (Cs - Cd) * Ad or FIX + Cd: as the source alpha's
                else
                {
                    // Any other equation as the GS computes it (the renderer's GS blend): Cd * As (ALPHA 0x89, the demo's
                    // helmet-camera visor darkening the picture at its edges) went black as a source-alpha blend.
                    m.gsBlend = true;
                    m.blendA = static_cast<uint8_t>(a);
                    m.blendB = static_cast<uint8_t>(b);
                    m.blendC = static_cast<uint8_t>(cc);
                    m.blendD = static_cast<uint8_t>(d);
                    m.blendFix = static_cast<uint8_t>((c.alpha >> 32) & 0xFF);
                }
            }
            else
                m.blend = Material::Blend::Opaque;
            // TEST: alpha test (ATE, ATST, AREF), depth (ZTE, ZTST).
            const uint32_t ate = c.test & 1, atst = (c.test >> 1) & 7, aref = (c.test >> 4) & 0xFF;
            // ATST 5 GEQUAL, 6 GREATER: texels at or below alphaRef are discarded; 7 NOTEQUAL with AREF 0: the
            // transparent ones (the GS's sprites drawn with a FIX blend keep their shape this way).
            // AFAIL 1 FB_ONLY / 3 RGB_ONLY with blending: a failing texel still writes its colour, blended by its alpha
            // (only depth is kept), so the test drops nothing (the race's road layers are drawn so).
            const uint32_t afail = (c.test >> 12) & 3;
            const bool failWrites = (afail == 1 || afail == 3) && ((attrs >> 6) & 1);
            if (ate && !failWrites && (atst == 5 || atst == 6 || (atst == 7 && aref == 0)))
            {
                m.alphaTest = true;
                m.alphaRef = static_cast<uint8_t>(atst == 6 || atst == 7 ? aref : (aref ? aref - 1 : 0));
            }
            const uint32_t ztst = (c.test >> 17) & 3;
            m.depthTest = ((c.test >> 16) & 1) && ztst >= 2;
            m.depthWrite = !((c.zbuf >> 32) & 1) && ((c.test >> 16) & 1);
            // CLAMP: WMS / WMT 0 repeat, 1 clamp, 2 REGION_CLAMP (MINU 4-13, MAXU 14-23, MINV 24-33, MAXV 34-43, in
            // texels): the texture sampled only inside that region, as the GS's camera picture is (its 320 x 240 inside
            // a 512 x 256 texture, which the medallions' reflections are clamped to).
            const uint32_t wms = c.clamp & 3, wmt = (c.clamp >> 2) & 3;
            m.clampU = wms == 1 || wms == 2;
            m.clampV = wmt == 1 || wmt == 2;
            if (wms == 2 || wmt == 2)
            {
                const float tw = float(1u << ((c.tex0 >> 26) & 0xF)), th = float(1u << ((c.tex0 >> 30) & 0xF));
                const float minu = float((c.clamp >> 4) & 0x3FF), maxu = float((c.clamp >> 14) & 0x3FF);
                const float minv = float((c.clamp >> 24) & 0x3FF), maxv = float((c.clamp >> 34) & 0x3FF);
                m.uvBounds[0] = wms == 2 ? minu / tw : 0.0f;
                m.uvBounds[1] = wmt == 2 ? minv / th : 0.0f;
                m.uvBounds[2] = wms == 2 ? (maxu + 1.0f) / tw : 1.0f;
                m.uvBounds[3] = wmt == 2 ? (maxv + 1.0f) / th : 1.0f;
            }
            m.nearest = !((c.tex1 >> 5) & 1);
            m.textureFunction = static_cast<Material::TextureFunction>((c.tex0 >> 35) & 3);
            m.textureAlpha = ((c.tex0 >> 34) & 1) && g_fixAlpha < 0;
            m.fog = (attrs >> 5) & 1;
            m.fogColour = static_cast<uint32_t>(g_s.fogcol & 0xFFFFFF);
            m.lines = (attrs & 7) == 1 || (attrs & 7) == 2;
            m.useQ = ((attrs >> 4) & 1) && !((attrs >> 8) & 1); // TME without FST: STQ
            // FRAME.FBMSK: a channel whose bits are all masked keeps the target's (32-bit formats: R G B A bytes). A
            // draw that writes the alpha byte writes its own As there, as the GS does: the race marks with alpha
            // passes (RGB masked) where the bike's shadow may fall, and the shadow is drawn with TEST.DATE.
            const uint32_t fbmsk = static_cast<uint32_t>(c.frame >> 32);
            m.colourMask = 0;
            for (uint32_t i = 0; i < 4; ++i)
                if (((fbmsk >> (8 * i)) & 0xFFu) != 0xFFu)
                    m.colourMask |= static_cast<uint8_t>(1u << i);
            m.frameAlpha = (m.colourMask >> 3) & 1;
            // ATST NEVER: every pixel fails; AFAIL 1 FB_ONLY writes the colour and not depth, 2 ZB_ONLY depth only,
            // 3 RGB_ONLY the colour but alpha and not depth (KEEP's draws are dropped in emit).
            if ((c.test & 1) && ((c.test >> 1) & 7) == 0)
            {
                const uint32_t afail = (c.test >> 12) & 3;
                if (afail == 1 || afail == 3)
                    m.depthWrite = false;
                if (afail == 2)
                    m.colourMask = 0;
                if (afail == 3)
                    m.colourMask &= 7u;
            }
            // TEST.DATE (bit 14), DATM (bit 15): the draw passes where the target's alpha bit 7 is 0 (DATM 0) or 1.
            if ((c.test >> 14) & 1)
                m.destinationAlpha = (c.test >> 15) & 1 ? Material::DestinationAlpha::Set : Material::DestinationAlpha::Clear;
            return m;
        }

        void addVertex(const GsVertex &g, const Texture *t)
        {
            Vertex v;
            v.x = g.x * g_batch.scaleX;
            v.y = g.y * g_batch.scaleY;
            v.z = g.z;
            if (g_batch.material.fromFrame) // the previous frame or a target's image: u, v in its GS pixels
            {
                v.u = g.u / (g_batch.uvWidth > 0.0f ? g_batch.uvWidth : g_screenWidth);
                v.v = g.v / (g_batch.uvHeight > 0.0f ? g_batch.uvHeight : g_screenHeight);
            }
            else
            {
                v.u = t ? g.u / float(t->width) : g.u;
                v.v = t ? g.v / float(t->height) : g.v;
            }
            v.rgba = g_batch.fixAlpha >= 0 ? (g.rgba & 0x00FFFFFFu) | (uint32_t(g_batch.fixAlpha) << 24) : g.rgba;
            v.fog = g.fog;
            // STQ: u, v are S / Q, T / Q, interpolated in perspective by Q as the GS does (an affine interpolation
            // smeared the race's verges, large triangles running into the distance).
            v.q = g_batch.material.useQ && g.q != 0.0f ? std::fabs(g.q) : 1.0f;
            g_batch.vertices.push_back(v);
        }

        // Render-to-texture. The frame buffers shown are learnt (the last primitive's FRAME of each frame: the game
        // ends its frames with the 2D over the screen); the game double-buffers, so there are two (blocks 0 and 0x8c0)
        // and each frame is drawn into the one not shown. A primitive whose texture is the other shown buffer samples
        // the previous frame (Beat Freak's fade-in draws a mesh over it): the renderer's previous presentation
        // (Material::kPreviousFrame), no copy of the GS's memory. A primitive drawn into a buffer that is never shown
        // goes into that target's auxiliary image, and one whose texture starts at a target samples the image (the
        // race's and bike select's reflection maps); one whose texture starts inside a target is left out.
        std::vector<uint32_t> g_screenFbps, g_targetFbps; // FRAME's FBP in blocks
        uint32_t g_lastFbp = 0;
        // The screens drawn into since the frame began: a texture at one of them is the frame drawn so far, not the
        // previous frame (the demo's motion blur copies the picture it has just drawn, then blends it back shifted).
        std::vector<uint32_t> g_drawnScreens;
        uint64_t g_targetDraws = 0;
        // MGP4_TRACE_TARGETS=1: per frame, the draws into other buffers and the draws sampling them (study).
        std::map<std::tuple<int, uint64_t, uint64_t, uint64_t, uint64_t>, uint64_t> g_targetTrace;
        // MGP4_PREVIOUS_FRAME=0: primitives sampling the previous frame are left out (comparison).
        const bool g_noPreviousFrame = [] { const char *v = std::getenv("MGP4_PREVIOUS_FRAME"); return v && *v == '0'; }();
        bool traceTargets() { static const bool on = std::getenv("MGP4_TRACE_TARGETS") != nullptr; return on; }

        bool isScreen(uint32_t fbp) { return std::find(g_screenFbps.begin(), g_screenFbps.end(), fbp) != g_screenFbps.end(); }

        // Each target's size in blocks (FBW x 64 by the scissor's height, at the PSM's pixel size) and the last frame it was
        // drawn into: a texture is the target's picture only inside it, and only while the game still draws there
        // (MotoGP 4's race: 128 x 64 targets beside its textures; a target unused for 2 frames is forgotten).
        struct TargetInfo
        {
            uint32_t blocks = 0x80;
            uint64_t lastFrame = 0;
            uint32_t psm = 0;
            uint32_t width = 0, height = 0; // pixels: FBW x 64 by the scissor's height
            uint8_t image = 0;              // the renderer's auxiliary image drawn into (1..7)
            uint64_t lastSeq = 0;           // g_seq at its last draw
        };
        // Draws into targets and uploads in one count, and each 8 KiB page's last upload in it: a texture inside a target
        // but uploaded after the target was last drawn is the game's texture again. (The demo blurs through a buffer at
        // 0x33a0, 512 x 448, then uploads the riders' leathers over it: left out as the target's, the riders went.)
        uint64_t g_seq = 0;
        uint64_t g_pageUpload[512] = {};
        // Targets get the renderer's auxiliary images 1..7, the least recently drawn one reused past seven.
        uint8_t imageFor(uint32_t fbp, std::map<uint32_t, TargetInfo> &infos)
        {
            TargetInfo &mine = infos[fbp];
            if (mine.image)
                return mine.image;
            bool used[8] = {};
            for (const auto &[f, info] : infos)
                if (info.image && info.lastFrame + 2 >= mine.lastFrame)
                    used[info.image] = true;
            uint8_t image = 0;
            for (uint8_t i = 1; i < 8 && !image; ++i)
                if (!used[i])
                    image = i;
            if (!image) // all recent: the oldest
            {
                uint64_t oldest = ~0ull;
                for (const auto &[f, info] : infos)
                    if (info.image && info.lastFrame < oldest)
                        oldest = info.lastFrame, image = info.image;
            }
            for (auto &[f, info] : infos)
                if (info.image == image)
                    info.image = 0;
            mine.image = image;
            return image;
        }
        std::map<uint32_t, TargetInfo> g_targetInfo;

        // (A texture in the alpha byte, PSMT8H / T4HL / T4HH, is not a 24-bit target's picture: a CT24 draw leaves that
        // byte alone. The race copies its frame as CT24 to FBP 0x70, over the road's T4HL textures.)
        bool inTarget(uint32_t tbp, uint32_t tpsm, uint32_t *base = nullptr)
        {
            const bool alphaByte = tpsm == 0x1b || tpsm == 0x24 || tpsm == 0x2c;
            for (uint32_t t : g_targetFbps)
            {
                const auto it = g_targetInfo.find(t);
                const TargetInfo info = it != g_targetInfo.end() ? it->second : TargetInfo{0x80, g_frame};
                if (alphaByte && info.psm == 0x01)
                    continue;
                if (info.lastFrame + 2 >= g_frame && tbp >= t && tbp < t + info.blocks)
                {
                    if (tbp != t && g_pageUpload[(tbp >> 5) & 511] > info.lastSeq)
                        continue;
                    if (base)
                        *base = t;
                    return true;
                }
            }
            return false;
        }

        // A FRAME register the GS could draw with: a colour format and a width up to 2048 pixels (a draw with anything
        // else is a stray register write and is left out). (The front end's context 2 keeps FRAME_2 at 0, width 0.)
        bool validFrame(uint64_t frame)
        {
            const uint32_t fbw = (frame >> 16) & 0x3F, psm = (frame >> 24) & 0x3F;
            return fbw <= 32 && (psm == 0x00 || psm == 0x01 || psm == 0x02 || psm == 0x0a);
        }

        void emit(const GsVertex *v, uint32_t type, uint64_t attrs)
        {
            const Context &c = g_s.ctx[(attrs >> 9) & 1];
            const uint32_t fbp = static_cast<uint32_t>(c.frame & 0x1FF) * 32;
            // MGP4_TRACE_PRIMS=<frame>: that frame's primitives, one line each (study).
            static const uint64_t tracePrims = [] { const char *e = std::getenv("MGP4_TRACE_PRIMS"); return e ? std::strtoull(e, nullptr, 0) : 0ull; }();
            if (tracePrims && g_frame == tracePrims)
                std::printf("[mgp4:prim] type %u attrs %03llx FRAME %llx TEX0 %llx (%.1f,%.1f) (%.1f,%.1f) rgba %08x uv (%.1f,%.1f) screens %zu alpha %llx test %llx v2 (%.1f,%.1f) z %.0f zbuf %llx fog %.2f fogcol %06llx sc %llx tex1 %llx clamp %llx fba %llx\n",
                            type, (unsigned long long)(attrs & 0x7ff), (unsigned long long)c.frame,
                            (unsigned long long)c.tex0, v[0].x, v[0].y, v[type == 6 ? 1 : 0].x, v[type == 6 ? 1 : 0].y,
                            v[0].rgba, v[0].u, v[0].v, g_screenFbps.size(), (unsigned long long)c.alpha, (unsigned long long)c.test, v[type == 6 ? 1 : 2].x, v[type == 6 ? 1 : 2].y, double(v[type == 6 ? 1 : 0].z), (unsigned long long)c.zbuf, double(v[0].fog),
                            (unsigned long long)(g_s.fogcol & 0xFFFFFF), (unsigned long long)c.scissor, (unsigned long long)c.tex1, (unsigned long long)c.clamp, (unsigned long long)c.fba);
            if (!validFrame(c.frame))
            {
                ++g_counts.skipped;
                return;
            }
            // ATE with ATST NEVER and AFAIL KEEP, or FBMSK and ZMSK holding everything: the draw changes nothing.
            {
                const uint32_t ate = c.test & 1, atst = (c.test >> 1) & 7, afail = (c.test >> 12) & 3;
                if (ate && atst == 0 && afail == 0)
                {
                    ++g_counts.skipped;
                    return;
                }
            }
            g_lastFbp = fbp;
            // A draw into a buffer that is never shown: into the target's auxiliary image, at the target's size.
            uint8_t toImage = 0;
            uint32_t targetW = 0, targetH = 0;
            if (!g_screenFbps.empty() && std::find(g_screenFbps.begin(), g_screenFbps.end(), fbp) == g_screenFbps.end())
            {
                if (std::find(g_targetFbps.begin(), g_targetFbps.end(), fbp) == g_targetFbps.end())
                    g_targetFbps.push_back(fbp);
                const uint32_t fbw = (c.frame >> 16) & 0x3F, psm = (c.frame >> 24) & 0x3F;
                const uint32_t height = static_cast<uint32_t>((c.scissor >> 48) & 0x7FF) + 1u;
                const uint32_t bytes = fbw * 64u * height * (psm == 0x02 || psm == 0x0a ? 2u : 4u);
                TargetInfo &info = g_targetInfo[fbp];
                if (info.width != std::max(1u, fbw) * 64u || info.height != height)
                    info.image = 0; // (a new size: another picture)
                info.blocks = std::max(1u, (bytes + 255u) / 256u);
                info.lastFrame = g_frame;
                info.lastSeq = ++g_seq;
                info.psm = psm;
                info.width = std::max(1u, fbw) * 64u;
                info.height = height;
                toImage = imageFor(fbp, g_targetInfo);
                targetW = info.width;
                targetH = info.height;
                ++g_targetDraws;
                if (traceTargets())
                    ++g_targetTrace[{0, c.frame, (attrs >> 4) & 1 ? c.tex0 : 0, c.alpha, attrs & 0x7FF}];
            }
            if (!toImage && std::find(g_drawnScreens.begin(), g_drawnScreens.end(), fbp) == g_drawnScreens.end())
                g_drawnScreens.push_back(fbp);
            const uint32_t tbp = static_cast<uint32_t>(c.tex0 & 0x3FFF);
            const bool otherScreen = ((attrs >> 4) & 1) && tbp != fbp && isScreen(tbp);
            // A screen drawn into this frame already holds the frame so far (the renderer's main frame, source 0); one
            // not drawn yet still holds the last picture (the race's copy at the frame's start). Taken as the previous
            // frame, the demo's blur blended the last finished picture, its own blur included, back every frame: long
            // stepped trails.
            const bool currentFrame = otherScreen &&
                                      std::find(g_drawnScreens.begin(), g_drawnScreens.end(), tbp) != g_drawnScreens.end();
            const bool previousFrame = otherScreen && !currentFrame;
            if (previousFrame && g_noPreviousFrame)
                return;
            // MGP4_SKIP_TBP=<hex>[,<hex>...]: textured draws from those blocks left out (study).
            static const std::vector<uint32_t> skipTbp = [] {
                std::vector<uint32_t> out;
                if (const char *e = std::getenv("MGP4_SKIP_TBP"))
                    for (char *end = nullptr; *e; e = *end ? end + 1 : end)
                        out.push_back(static_cast<uint32_t>(std::strtoul(e, &end, 16)));
                return out;
            }();
            if (!skipTbp.empty() && ((attrs >> 4) & 1) && std::find(skipTbp.begin(), skipTbp.end(), tbp) != skipTbp.end())
                return;
            // A texture that is a target's picture (from its first block): its auxiliary image, sampled as the GS reads
            // its pixels. One starting inside a target is still left out.
            uint8_t fromImage = 0;
            uint32_t sampledW = 0, sampledH = 0;
            uint32_t base = 0;
            if (((attrs >> 4) & 1) && !otherScreen && inTarget(tbp, static_cast<uint32_t>(c.tex0 >> 20) & 0x3Fu, &base))
            {
                ++g_targetDraws;
                if (traceTargets())
                    ++g_targetTrace[{1, c.frame, c.tex0, c.alpha, attrs & 0x7FF}];
                const auto it = g_targetInfo.find(base);
                if (tbp != base || it == g_targetInfo.end() || !it->second.image || base == fbp)
                    return;
                fromImage = it->second.image;
                sampledW = it->second.width;
                sampledH = it->second.height;
            }
            if (type == 0 || type == 7) // points: none of the game's visible pictures (counted)
            {
                ++g_counts.skipped;
                return;
            }
            ++g_counts.prims;
            // MGP4_TRACE_TEX=<frame>: that frame's triangles by TEX0, CLAMP, ALPHA, PRIM (study)
            static const uint64_t traceTex = [] { const char *v = std::getenv("MGP4_TRACE_TEX"); return v ? std::strtoull(v, nullptr, 0) : 0ull; }();
            if (traceTex && g_frame == traceTex && type >= 3 && type <= 5)
                ++g_texTrace[{c.tex0, c.clamp, c.alpha, attrs}];
            const bool textured = (attrs >> 4) & 1;
            // A texture that is the frame being drawn into (TBP its FRAME's, 32-bit): the GS reads the frame as drawn so
            // far (the demo's heat haze: sprites sampling the picture under them, a little shifted). The renderer's copy
            // of it (Material::sampleTarget), u, v in GS pixels; decoded from the GS's memory, which never holds the
            // picture, the sprites were black blocks.
            const uint32_t texPsm = static_cast<uint32_t>(c.tex0 >> 20) & 0x3Fu;
            const bool ownFrame = textured && !toImage && tbp == fbp && (texPsm == 0x00 || texPsm == 0x01);
            std::shared_ptr<const Texture> tex = textured && !otherScreen && !fromImage && !ownFrame ? texture(c.tex0) : nullptr;
            const uint64_t key = (attrs & 0x7F8) ^ (c.tex0 * 31) ^ (c.alpha * 131) ^ (c.test * 1031) ^ (c.clamp * 7) ^
                                 (c.tex1 * 3) ^ (uint64_t(type == 1 || type == 2) << 63) ^ (tex ? tex->version << 40 : 0) ^
                                 (uint64_t(previousFrame) << 62) ^ (uint64_t(currentFrame) << 60) ^ ((c.frame >> 32) * 0x9E3779B97F4A7C15ull) ^
                                 (c.scissor * 0xC2B2AE3D27D4EB4Full) ^ (uint64_t(toImage) << 56) ^ (uint64_t(fromImage) << 52) ^
                                 (uint64_t(fbp) << 20) ^ (uint64_t(ownFrame) << 61);
            if (key != g_batch.key || tex != g_batch.texture)
            {
                flush();
                g_batch.material = material(c, attrs);
                const bool once = ((c.test >> 14) & 3) == 1 && (c.fba & 1) && !otherScreen && !toImage;
                if (!once)
                    finishOnce();
                else
                {
                    if (!g_onceRun)
                        g_onceBlend = g_batch.material;
                    g_onceRun = true;
                    Material &m = g_batch.material;
                    m.target = kOnceImage;
                    m.frameDepth = true;
                    m.targetWidth = m.targetHeight = 0;
                    m.blend = Material::Blend::Opaque;
                    m.frameAlpha = true;
                    m.colourMask = 0xF;
                    m.destinationAlpha = Material::DestinationAlpha::Off;
                    m.depthWrite = false;
                    // Toward the camera by 2^16 of Z24: the shadow lies on the road, whose first (T4HL) pass is a little
                    // nearer than the shadow's mesh; without it the shadow is hidden under the bike.
                    m.depthOffsetSlope = 1.0f;
                    m.depthOffsetUnits = 65536.0f;
                }
                if (ownFrame)
                    g_batch.material.sampleTarget = true;
                if (previousFrame)
                {
                    g_batch.material.fromFrame = 1;
                    g_batch.material.source = Material::kPreviousFrame;
                    g_batch.material.uvBounds[0] = g_batch.material.uvBounds[1] = 0.0f;
                    g_batch.material.uvBounds[2] = g_batch.material.uvBounds[3] = 0.0f;
                }
                if (currentFrame) // the frame drawn so far (the renderer's main frame), u, v in its GS pixels
                {
                    Material &m = g_batch.material;
                    m.fromFrame = 1;
                    m.source = 0;
                    m.frameAverage = true; // (no LOD bias: the copy is as large as the frame)
                    m.nearest = !((c.tex1 >> 5) & 1);
                    m.uvBounds[0] = m.uvBounds[1] = m.uvBounds[2] = m.uvBounds[3] = 0.0f;
                }
                g_batch.scaleX = g_batch.scaleY = 1.0f;
                g_batch.uvWidth = g_batch.uvHeight = 0.0f;
                if (toImage)
                {
                    Material &m = g_batch.material;
                    m.target = toImage;
                    // A target the screen's size (the demo's blur copy at 0x33a0, 512 x 448) is drawn at the frame's
                    // own size, the render scale's: at the GS's 512 x 448 its copy came back blown up into blocks.
                    const bool screenSized = float(targetW) == g_screenWidth && float(targetH) == g_screenHeight;
                    m.targetWidth = screenSized ? 0 : static_cast<uint16_t>(targetW);
                    m.targetHeight = screenSized ? 0 : static_cast<uint16_t>(targetH);
                    g_batch.scaleX = g_screenWidth / float(targetW);
                    g_batch.scaleY = g_screenHeight / float(targetH);
                }
                if (fromImage)
                {
                    Material &m = g_batch.material;
                    m.fromFrame = 1;
                    m.source = fromImage;
                    m.nearest = !((c.tex1 >> 5) & 1);
                    m.uvBounds[0] = m.uvBounds[1] = m.uvBounds[2] = m.uvBounds[3] = 0.0f;
                    g_batch.uvWidth = float(sampledW);
                    g_batch.uvHeight = float(sampledH);
                }
                g_batch.fixAlpha = g_fixAlpha;
                // SCISSOR (X0, X1, Y0, Y1, 11 bits each): the screen's pixels the draw may touch (the bike select's
                // 3D, its depth reset and backdrop included, stays inside its Display panel).
                g_batch.clip[0] = float(c.scissor & 0x7FF);
                g_batch.clip[2] = float(((c.scissor >> 16) & 0x7FF) + 1);
                g_batch.clip[1] = float((c.scissor >> 32) & 0x7FF);
                g_batch.clip[3] = float(((c.scissor >> 48) & 0x7FF) + 1);
                g_batch.clip[0] *= g_batch.scaleX;
                g_batch.clip[2] *= g_batch.scaleX;
                g_batch.clip[1] *= g_batch.scaleY;
                g_batch.clip[3] *= g_batch.scaleY;
                g_batch.texture = tex;
                g_batch.key = key;
            }
            const Texture *t = tex.get();
            if (g_onceRun)
                g_onceVertices += type == 6 ? 6 : 3;
            switch (type)
            {
            case 1: case 2: // a line: its two ends
                addVertex(v[0], t);
                addVertex(v[1], t);
                break;
            case 6: // a sprite: two corners, the second's colour (the GS's flat shading)
            {
                GsVertex a = v[0], b = v[1];
                a.rgba = b.rgba;
                // A sprite sampling a frame or a target's image: the GS reads a pixel's texel at its top left corner,
                // the renderer at its centre, half a pixel on. Moved back by that half pixel (in texels), each pixel
                // reads what the GS's does: the demo's blur, copied in two halves of 224 lines, read the unwritten
                // line under its upper half (a dark line across the middle), and its copies drifted a line a frame.
                if (g_batch.material.fromFrame && b.x != a.x && b.y != a.y)
                {
                    const float du = 0.5f * (b.u - a.u) / (b.x - a.x), dv = 0.5f * (b.v - a.v) / (b.y - a.y);
                    a.u -= du, b.u -= du;
                    a.v -= dv, b.v -= dv;
                }
                GsVertex ab{b.x, a.y, b.z, b.u, a.v, b.q, b.rgba, b.fog}, ba{a.x, b.y, b.z, a.u, b.v, b.q, b.rgba, b.fog};
                a.z = b.z;
                addVertex(a, t); addVertex(ab, t); addVertex(ba, t);
                addVertex(ab, t); addVertex(b, t); addVertex(ba, t);
                break;
            }
            default: // triangles
            {
                GsVertex a = v[0], b = v[1], d = v[2];
                if (!((attrs >> 3) & 1)) // flat shading: the last vertex's colour
                    a.rgba = b.rgba = d.rgba;
                addVertex(a, t); addVertex(b, t); addVertex(d, t);
                break;
            }
            }
        }

        // A vertex: X and Y in 12.4 primitive coordinates, Z, F (0-255).
        void vertexKick(uint32_t x16, uint32_t y16, uint32_t z, uint32_t fog, bool draw)
        {
            const uint64_t attrs = (g_s.prmodecont & 1) ? g_s.prim : (g_s.prmode & ~7ull) | (g_s.prim & 7);
            const Context &c = g_s.ctx[(attrs >> 9) & 1];
            GsVertex v;
            v.x = (float(x16) - float(c.xyoffset & 0xFFFF)) / 16.0f;
            // The game moves its Y offset half a line every other frame (an interlaced field's place on the TV: 1936.0, then
            // 1936.5); drawn progressively and scaled to the window, that half line bobs the whole picture up and down at
            // 30 Hz. Whole lines only: every frame in one place.
            v.y = (float(y16) - float((c.xyoffset >> 32) & 0xFFF0)) / 16.0f;
            // Z past its buffer's range is clamped to the format's largest value, as the GS does: the race's HUD and pause
            // menu are drawn at Z 0xFFFFFFFF (nearest, GEQUAL) into a Z24 buffer. Wrapped to 24 bits (the renderer's
            // mapping), or rounded to 2^32 as a float, they came out farthest, behind the track and the rider.
            {
                const uint32_t psmz = (c.zbuf >> 24) & 0xF;
                const uint32_t zmax = psmz == 0 ? 0xFFFFFF00u : psmz == 1 ? 0xFFFFFFu : 0xFFFFu;
                v.z = float(z > zmax ? zmax : z);
            }
            v.fog = float(fog) / 255.0f;
            v.rgba = static_cast<uint32_t>(g_s.rgbaq);
            v.q = g_s.q;
            if ((attrs >> 8) & 1) // FST: UV in texels (10.4)
            {
                v.u = float(g_s.uv & 0x3FFF) / 16.0f;
                v.v = float((g_s.uv >> 16) & 0x3FFF) / 16.0f;
            }
            else // STQ, divided here (perspective is the 3D's, not the 2D's)
            {
                float s, t;
                const uint32_t sb = static_cast<uint32_t>(g_s.st), tb = static_cast<uint32_t>(g_s.st >> 32);
                std::memcpy(&s, &sb, 4);
                std::memcpy(&t, &tb, 4);
                const float q = g_s.q != 0.0f ? g_s.q : 1.0f;
                const uint32_t tw = 1u << ((c.tex0 >> 26) & 0xF), th = 1u << ((c.tex0 >> 30) & 0xF);
                v.u = s / q * float(tw);
                v.v = t / q * float(th);
            }
            const uint32_t type = attrs & 7;
            static const uint32_t need[8] = {1, 2, 2, 3, 3, 3, 2, 1};
            g_queue.push_back(v);
            if (g_queue.size() < need[type])
                return;
            if (draw)
                emit(g_queue.data() + g_queue.size() - need[type], type, attrs);
            switch (type)
            {
            case 2: g_queue.erase(g_queue.begin()); break;                     // line strip: keep the last
            case 4: g_queue.erase(g_queue.begin()); break;                     // triangle strip: keep two
            case 5: g_queue.erase(g_queue.begin() + 1); break;                 // fan: keep the first and the last
            default: g_queue.clear(); break;
            }
        }

        void imageStart()
        {
            const uint64_t b = g_s.bitbltbuf, p = g_s.trxpos, r = g_s.trxreg;
            g_image.active = true;
            g_image.bp = (b >> 32) & 0x3FFF;
            g_image.bw = std::max<uint32_t>((b >> 48) & 0x3F, 1);
            g_image.psm = (b >> 56) & 0x3F;
            g_image.x0 = (p >> 32) & 0x7FF;
            g_image.y0 = (p >> 48) & 0x7FF;
            g_image.w = r & 0xFFF;
            g_image.h = (r >> 32) & 0xFFF;
            g_image.x = g_image.y = 0;
            g_image.carried = 0;
            ++g_generation;
            ++g_counts.uploads;
        }

        void imagePixel(uint32_t v)
        {
            Image &im = g_image;
            if (!im.active || im.y >= im.h)
                return;
            writePixel(im.psm, im.bp, im.bw, im.x0 + im.x, im.y0 + im.y, v);
            if (++im.x >= im.w)
            {
                im.x = 0;
                if (++im.y >= im.h)
                    im.active = false;
            }
        }

        // CT32, T8 and T4 data (nearly all of the uploads: the hub sends 1 to 1.7 MB a frame), a row at a time: the
        // row's blocks and columns are looked up once (addr32 / addr8 / addr4 do it per pixel). `row(y)` gives the
        // row's writer, `write(x, k)` stores the run's k-th pixel at x.
        template <class Row>
        void imageRows(size_t count, Row row)
        {
            Image &im = g_image;
            size_t i = 0;
            while (i < count && im.active && im.y < im.h)
            {
                const uint32_t run = static_cast<uint32_t>(std::min<size_t>(im.w - im.x, count - i));
                auto write = row(im.y0 + im.y);
                for (uint32_t k = 0; k < run; ++k)
                    write(im.x0 + im.x + k, i + k);
                i += run;
                im.x += run;
                if (im.x >= im.w)
                {
                    im.x = 0;
                    if (++im.y >= im.h)
                        im.active = false;
                }
            }
        }

        // The pages a transfer covers, whether it changed them or not (g_touched[page] == g_touchStamp); a page's
        // generation moves when its contents change.
        std::array<uint32_t, 512> g_touched{};
        uint32_t g_touchStamp = 0;
        void touch(uint32_t word, bool changed)
        {
            const uint32_t page = (word >> 11) & 511;
            g_touched[page] = g_touchStamp;
            if (changed)
                g_pageGeneration[page] = g_generation;
        }

        // The game sends most of its textures again every frame, the same data to the same place. A transfer sent whole
        // in one IMAGE tag is remembered by its place (BITBLTBUF, TRXPOS, TRXREG as the GS reads them) with a hash of
        // its data and the generations of the pages it covered; sent again while those pages are as it left them, it
        // has nothing to write and is passed over.
        struct Transfer
        {
            uint64_t hash = 0;
            std::array<uint32_t, 7> place{}; // bp, bw, psm, x, y, width, height
            std::vector<std::pair<uint16_t, uint32_t>> pages; // page, its generation after the transfer
            // A transfer that fills whole pages (its width the buffer's, both a multiple of the page's) writes one run of
            // bytes from BP on: sent again with the same data after other uploads went over it (the hub puts the camera's
            // picture over its 256 x 1024 T4 texture and the texture back, every frame), that run is copied back
            // instead of swizzling every pixel again. Kept from the second time the same data comes.
            std::vector<uint8_t> snapshot;
            uint32_t snapshotAt = 0; // its first byte in the GS's memory
        };
        // By place, the last few different data sent there (the game takes turns with two 256 x 1024 T4 textures at one
        // place several times a frame on the name entry screen), the oldest dropped first.
        constexpr size_t kTransfersAPlace = 4;
        std::unordered_map<uint64_t, std::vector<Transfer>> g_transfers;

        // The bytes a page-filling transfer writes, or 0 when it does not fill whole pages.
        uint32_t pageRunBytes(const Image &im, uint32_t bits)
        {
            const uint32_t pageW = bits == 32 ? 64 : 128, pageH = bits == 32 ? 32 : bits == 8 ? 64 : 128;
            if (im.x0 != 0 || im.y0 != 0 || im.w == 0 || im.h == 0 || im.w != im.bw * 64 || im.w % pageW || im.h % pageH)
                return 0;
            const uint64_t n = uint64_t(im.w) * im.h * bits / 8;
            return uint64_t(im.bp) * 256 + n <= g_mem.size() * 4 ? static_cast<uint32_t>(n) : 0;
        }

        // A snapshot copied back: the pages it covers, the changed ones with a new generation.
        void restore(const Transfer &t)
        {
            const uint32_t start = t.snapshotAt, end = start + static_cast<uint32_t>(t.snapshot.size());
            for (uint32_t page = start >> 13; page <= (end - 1) >> 13; ++page)
            {
                const uint32_t a = std::max(start, page << 13), b = std::min(end, (page + 1) << 13);
                const uint8_t *from = t.snapshot.data() + (a - start);
                g_touched[page] = g_touchStamp;
                if (std::memcmp(bytes() + a, from, b - a) != 0)
                {
                    std::memcpy(bytes() + a, from, b - a);
                    g_pageGeneration[page] = g_generation;
                }
            }
        }

        uint64_t hashBytes(const uint8_t *p, size_t size)
        {
            uint64_t h = 0x9E3779B97F4A7C15ull ^ size;
            size_t i = 0;
            for (; i + 8 <= size; i += 8)
            {
                uint64_t v;
                std::memcpy(&v, p + i, 8);
                h = (h ^ v) * 0xFF51AFD7ED558CCDull;
                h ^= h >> 29;
            }
            for (; i < size; ++i)
                h = (h ^ p[i]) * 0x100000001B3ull;
            return h;
        }

        // A transfer's destination as the GS reads it from the registers (the game leaves other bits set in them).
        std::array<uint32_t, 7> transferPlace()
        {
            const Image &im = g_image;
            return {im.bp, im.bw, im.psm, im.x0, im.y0, im.w, im.h};
        }

        // `count` quadwords of IMAGE data in the transfer's format, or false for the other formats (imageQuadword).
        bool imageFast(const uint8_t *src, size_t count)
        {
            Image &im = g_image;
            const uint32_t bits = im.psm == 0x00 ? 32 : im.psm == 0x13 ? 8 : im.psm == 0x14 ? 4 : 0;
            if (!bits)
                return false;
            const uint32_t bp = im.bp, bw = im.bw, half = (im.bw + 1) >> 1;
            Transfer *record = nullptr;
            uint64_t hash = 0;
            const bool whole = im.active && im.x == 0 && im.y == 0 && count * 16 == (uint64_t(im.w) * im.h * bits / 8 + 15) / 16 * 16;
            // MGP4_TRACE_UPLOADS=<frame>: that frame's IMAGE transfers (study).
            static const uint64_t traceUploads = [] { const char *v = std::getenv("MGP4_TRACE_UPLOADS"); return v ? std::strtoull(v, nullptr, 0) : 0ull; }();
            if (traceUploads && g_frame == traceUploads)
                std::printf("[mgp4:upload] BITBLTBUF %llx TRXPOS %llx TRXREG %llx: psm %x %ux%u, %zu quadwords%s%c",
                            static_cast<unsigned long long>(g_s.bitbltbuf), static_cast<unsigned long long>(g_s.trxpos),
                            static_cast<unsigned long long>(g_s.trxreg), im.psm, im.w, im.h, count, whole ? ", whole" : "", 10);
            if (whole)
            {
                hash = hashBytes(src, count * 16);
                const auto place = transferPlace();
                uint64_t key = 0;
                for (uint32_t v : place)
                    key = (key ^ v) * 0x100000001B3ull;
                std::vector<Transfer> &sent = g_transfers[key];
                auto found = std::find_if(sent.begin(), sent.end(), [&](const Transfer &x) { return x.hash == hash && x.place == place; });
                if (found == sent.end())
                {
                    if (sent.size() >= kTransfersAPlace)
                        sent.erase(sent.begin());
                    sent.emplace_back();
                    found = sent.end() - 1;
                }
                Transfer &t = *found;
                if (t.hash == hash && t.place == place && !t.pages.empty() &&
                    std::all_of(t.pages.begin(), t.pages.end(), [](const auto &p) { return g_pageGeneration[p.first] == p.second; }))
                {
                    im.active = false;
                    g_counts.uploadBytes += count * 16;
                    ++g_counts.uploadsSkipped;
                    if (traceUploads && g_frame == traceUploads)
                        std::printf("[mgp4:upload]   unchanged: passed over%c", 10);
                    return true;
                }
                record = &t;
                if (t.hash == hash && t.place == place && !t.snapshot.empty())
                {
                    ++g_touchStamp;
                    restore(t);
                    t.pages.clear();
                    for (uint32_t p = 0; p < 512; ++p)
                        if (g_touched[p] == g_touchStamp)
                            t.pages.emplace_back(static_cast<uint16_t>(p), g_pageGeneration[p]);
                    im.active = false;
                    g_counts.uploadBytes += count * 16;
                    ++g_counts.uploadsRestored;
                    if (traceUploads && g_frame == traceUploads)
                        std::printf("[mgp4:upload]   the same data again: copied back%c", 10);
                    return true;
                }
            }
            ++g_touchStamp;
            switch (im.psm)
            {
            case 0x00:
                imageRows(count * 4, [&](uint32_t y) {
                    const uint32_t rowBlock = bp + ((y >> 5) * bw << 5);
                    const uint8_t *blocks = kBlock32[(y >> 3) & 3], *columns = kColumn32[y & 7];
                    return [=](uint32_t x, size_t k) {
                        const uint32_t w = (((rowBlock + ((x >> 6) << 5) + blocks[(x >> 3) & 7]) << 6) + columns[x & 7]) & 0xFFFFFu;
                        uint32_t v;
                        std::memcpy(&v, src + k * 4, 4);
                        touch(w, g_mem[w] != v);
                        g_mem[w] = v;
                    };
                });
                break;
            case 0x13:
                imageRows(count * 16, [&](uint32_t y) {
                    const uint32_t rowBlock = bp + ((y >> 6) * half << 5);
                    const uint8_t *blocks = kBlock32[(y >> 4) & 3], *columns = kColumn8[y & 15];
                    return [=](uint32_t x, size_t k) {
                        const uint32_t b = (((rowBlock + ((x >> 7) << 5) + blocks[(x >> 4) & 7]) << 8) + columns[x & 15]) & 0x3FFFFFu;
                        touch(b >> 2, bytes()[b] != src[k]);
                        bytes()[b] = src[k];
                    };
                });
                break;
            case 0x14:
                imageRows(count * 32, [&](uint32_t y) {
                    const uint32_t rowBlock = bp + ((y >> 7) * half << 5);
                    const uint8_t *blocks = kBlock16[(y >> 4) & 7];
                    const uint16_t *columns = kColumn4[y & 15];
                    return [=](uint32_t x, size_t k) {
                        const uint32_t n = (((rowBlock + ((x >> 7) << 5) + blocks[(x >> 5) & 3]) << 9) + columns[x & 31]) & 0x7FFFFFu;
                        const uint32_t v = (src[k >> 1] >> ((k & 1) * 4)) & 0xF;
                        uint8_t &b = bytes()[n >> 1];
                        const uint8_t nb = (n & 1) ? static_cast<uint8_t>((b & 0x0F) | (v << 4)) : static_cast<uint8_t>((b & 0xF0) | v);
                        touch(n >> 3, b != nb);
                        b = nb;
                    };
                });
                break;
            }
            if (record)
            {
                // The same data a second time at a place it fills whole pages of: kept, to copy back next time.
                const uint32_t run = record->hash == hash && record->place == transferPlace() ? pageRunBytes(im, bits) : 0;
                if (run)
                {
                    record->snapshotAt = im.bp * 256;
                    record->snapshot.assign(bytes() + record->snapshotAt, bytes() + record->snapshotAt + run);
                }
                else
                    record->snapshot.clear();
                record->hash = hash;
                record->place = transferPlace();
                record->pages.clear();
                for (uint32_t p = 0; p < 512; ++p)
                    if (g_touched[p] == g_touchStamp)
                        record->pages.emplace_back(static_cast<uint16_t>(p), g_pageGeneration[p]);
            }
            g_counts.uploadBytes += count * 16;
            return true;
        }

        void imageQuadword(const uint8_t *q)
        {
            g_counts.uploadBytes += 16;
            switch (g_image.psm)
            {
            case 0x00: for (int i = 0; i < 4; ++i) { uint32_t v; std::memcpy(&v, q + i * 4, 4); imagePixel(v); } break;
            case 0x01: // 3 bytes a pixel, running on across the quadwords
                for (int i = 0; i < 16; ++i)
                {
                    g_image.carry[g_image.carried++] = q[i];
                    if (g_image.carried == 3)
                    {
                        imagePixel(g_image.carry[0] | (g_image.carry[1] << 8) | (g_image.carry[2] << 16));
                        g_image.carried = 0;
                    }
                }
                break;
            case 0x02: case 0x0a: for (int i = 0; i < 8; ++i) imagePixel(q[i * 2] | (q[i * 2 + 1] << 8)); break;
            case 0x13: case 0x1b: for (int i = 0; i < 16; ++i) imagePixel(q[i]); break;
            default: for (int i = 0; i < 16; ++i) { imagePixel(q[i] & 0xF); imagePixel(q[i] >> 4); } break;
            }
        }

        // MGP4_TRACE_OFFSET=1: each frame's XYOFFSET values (context 1), for the frames' vertical place (study).
        bool traceOffset() { static const bool on = std::getenv("MGP4_TRACE_OFFSET") != nullptr; return on; }
        std::vector<uint64_t> g_offsets;
        void noteOffset(uint64_t d)
        {
            if (traceOffset() && std::find(g_offsets.begin(), g_offsets.end(), d) == g_offsets.end() && g_offsets.size() < 8)
                g_offsets.push_back(d);
        }

        void writeRegister(uint32_t a, uint64_t d)
        {
            switch (a)
            {
            case 0x00: g_s.prim = d & 0x7FF; g_queue.clear(); break;
            case 0x01: { g_s.rgbaq = d; const uint32_t qb = static_cast<uint32_t>(d >> 32); std::memcpy(&g_s.q, &qb, 4); break; }
            case 0x02: g_s.st = d; break;
            case 0x03: g_s.uv = d; break;
            // XYZF2 / XYZ2 (X 0-15, Y 16-31, Z 32-55 or 32-63, F 56-63); XYZF3 / XYZ3 set the vertex without drawing.
            case 0x04: vertexKick(d & 0xFFFF, (d >> 16) & 0xFFFF, static_cast<uint32_t>(d >> 32) & 0xFFFFFF, static_cast<uint32_t>(d >> 56), true); break;
            case 0x05: vertexKick(d & 0xFFFF, (d >> 16) & 0xFFFF, static_cast<uint32_t>(d >> 32), 255, true); break;
            case 0x0c: vertexKick(d & 0xFFFF, (d >> 16) & 0xFFFF, static_cast<uint32_t>(d >> 32) & 0xFFFFFF, static_cast<uint32_t>(d >> 56), false); break;
            case 0x0d: vertexKick(d & 0xFFFF, (d >> 16) & 0xFFFF, static_cast<uint32_t>(d >> 32), 255, false); break;
            case 0x06: g_s.ctx[0].tex0 = d; break;
            case 0x07: g_s.ctx[1].tex0 = d; break;
            case 0x08: g_s.ctx[0].clamp = d; break;
            case 0x09: g_s.ctx[1].clamp = d; break;
            case 0x14: g_s.ctx[0].tex1 = d; break;
            case 0x15: g_s.ctx[1].tex1 = d; break;
            case 0x18: g_s.ctx[0].xyoffset = d; noteOffset(d); break;
            case 0x19: g_s.ctx[1].xyoffset = d; break;
            case 0x1a: g_s.prmodecont = d; break;
            case 0x1b: g_s.prmode = d; break;
            case 0x3b: g_s.texa = d; break;
            case 0x3d: g_s.fogcol = d; break;
            case 0x40: g_s.ctx[0].scissor = d; break;
            case 0x41: g_s.ctx[1].scissor = d; break;
            case 0x42: g_s.ctx[0].alpha = d; break;
            case 0x43: g_s.ctx[1].alpha = d; break;
            case 0x47: g_s.ctx[0].test = d; break;
            case 0x48: g_s.ctx[1].test = d; break;
            case 0x4a: g_s.ctx[0].fba = d; break;
            case 0x4b: g_s.ctx[1].fba = d; break;
            case 0x4c: g_s.ctx[0].frame = d; break;
            case 0x4d: g_s.ctx[1].frame = d; break;
            case 0x4e: g_s.ctx[0].zbuf = d; break;
            case 0x4f: g_s.ctx[1].zbuf = d; break;
            case 0x50: g_s.bitbltbuf = d; break;
            case 0x51: g_s.trxpos = d; break;
            case 0x52: g_s.trxreg = d; break;
            case 0x53:
                if (traceTargets() && (d & 3) != 0)
                    std::printf("[mgp4:target] frame %llu: TRXDIR %llu BITBLTBUF %llx TRXPOS %llx TRXREG %llx%c",
                                static_cast<unsigned long long>(g_frame), static_cast<unsigned long long>(d & 3),
                                static_cast<unsigned long long>(g_s.bitbltbuf), static_cast<unsigned long long>(g_s.trxpos),
                                static_cast<unsigned long long>(g_s.trxreg), 10);
                if ((d & 3) == 0)
                {
                    // (the pages it writes, by its size from DBP: the upload's stamp, against the targets')
                    const uint32_t dbp = static_cast<uint32_t>(g_s.bitbltbuf >> 32) & 0x3FFF, dpsm = static_cast<uint32_t>(g_s.bitbltbuf >> 56) & 0x3F;
                    const uint32_t bits = dpsm == 0x13 || dpsm == 0x1b ? 8 : dpsm == 0x14 || dpsm == 0x24 || dpsm == 0x2c ? 4 : dpsm == 0x02 || dpsm == 0x0a ? 16 : 32;
                    const uint64_t bytes = uint64_t(g_s.trxreg & 0xFFF) * ((g_s.trxreg >> 32) & 0xFFF) * bits / 8;
                    const uint64_t seq = ++g_seq;
                    for (uint64_t page = dbp >> 5, last = (uint64_t(dbp) * 256 + (bytes ? bytes : 1) - 1) >> 13; page <= last && page < (dbp >> 5) + 512; ++page)
                        g_pageUpload[page & 511] = seq;
                    imageStart();
                }
                else
                    g_image.active = false;
                break;
            default: break;
            }
        }

        // A PACKED quadword for register descriptor r.
        void packed(uint32_t r, uint64_t lo, uint64_t hi)
        {
            switch (r)
            {
            case 0x0: writeRegister(0x00, lo); break;
            case 0x1: // RGBAQ: R G B A in the four words' low bytes; Q is the last ST's
            {
                const uint64_t rgba = (lo & 0xFF) | (((lo >> 32) & 0xFF) << 8) | ((hi & 0xFF) << 16) | (((hi >> 32) & 0xFF) << 24);
                uint32_t qb;
                std::memcpy(&qb, &g_s.q, 4);
                g_s.rgbaq = rgba | (uint64_t(qb) << 32);
                break;
            }
            case 0x2: { g_s.st = lo; const uint32_t qb = static_cast<uint32_t>(hi); std::memcpy(&g_s.q, &qb, 4); break; }
            case 0x3: g_s.uv = (lo & 0x3FFF) | (((lo >> 32) & 0x3FFF) << 16); break;
            case 0x4: // XYZF2: X Y in the low words, Z (24) and F (8) in the high
            {
                const bool adc = (hi >> 47) & 1;
                vertexKick(lo & 0xFFFF, (lo >> 32) & 0xFFFF, static_cast<uint32_t>((hi >> 4) & 0xFFFFFF), static_cast<uint32_t>((hi >> 36) & 0xFF), !adc);
                break;
            }
            case 0x5:
            {
                const bool adc = (hi >> 47) & 1;
                vertexKick(lo & 0xFFFF, (lo >> 32) & 0xFFFF, static_cast<uint32_t>(hi), 255, !adc);
                break;
            }
            case 0xa: break; // FOG
            case 0xe: writeRegister(static_cast<uint32_t>(hi & 0xFF), lo); break;
            case 0xf: break; // NOP
            default: writeRegister(r, lo); break;
            }
        }
    } // namespace

    void beginFrame()
    {
        auto &r = bozo::render::Renderer::instance();
        bozo::render::Screen screen;
        screen.originX = 0.0f; // the vertices are the GS's screen pixels already (vertexKick)
        screen.originY = 0.0f;
        screen.width = g_screenWidth;
        screen.height = g_screenHeight;
        screen.depthMax = g_depthMax;
        r.beginFrame(screen);
        g_inFrame = true;
        g_onceRun = false;
        g_drawnScreens.clear();
        ++g_frame;
        g_batch.key = ~0ull;
        g_batch.texture.reset();
        g_batch.vertices.clear();
    }

    void packets(const uint8_t *data, size_t size)
    {
        if (!g_inFrame)
            beginFrame();
        const size_t n = size / 16;
        size_t q = 0;
        while (q < n)
        {
            uint64_t lo, hi;
            std::memcpy(&lo, data + q * 16, 8);
            std::memcpy(&hi, data + q * 16 + 8, 8);
            ++q;
            const uint32_t nloop = lo & 0x7FFF, flg = (lo >> 58) & 3, nreg = static_cast<uint32_t>(lo >> 60) ? static_cast<uint32_t>(lo >> 60) : 16;
            if ((lo >> 46) & 1)
                writeRegister(0x00, (lo >> 47) & 0x7FF);
            if (flg == 0) // PACKED
            {
                for (uint32_t l = 0; l < nloop; ++l)
                    for (uint32_t r = 0; r < nreg; ++r)
                    {
                        if (q >= n)
                            return;
                        uint64_t dl, dh;
                        std::memcpy(&dl, data + q * 16, 8);
                        std::memcpy(&dh, data + q * 16 + 8, 8);
                        ++q;
                        packed(static_cast<uint32_t>((hi >> (4 * r)) & 0xF), dl, dh);
                    }
            }
            else if (flg == 1) // REGLIST: 64-bit register values, two per quadword
            {
                const uint32_t count = nloop * nreg;
                for (uint32_t i = 0; i < count; ++i)
                {
                    const size_t at = (q * 16) + i * 8;
                    if (at + 8 > size)
                        return;
                    uint64_t d;
                    std::memcpy(&d, data + at, 8);
                    const uint32_t reg = static_cast<uint32_t>((hi >> (4 * (i % nreg))) & 0xF);
                    if (reg != 0xE && reg != 0xF)
                        writeRegister(reg == 0x1 ? 0x01 : reg == 0x2 ? 0x02 : reg == 0x3 ? 0x03 : reg, d);
                }
                q += (count + 1) / 2;
            }
            else // IMAGE
            {
                const size_t count = std::min<size_t>(nloop, n - q);
                if (imageFast(data + q * 16, count))
                    q += count;
                else
                    for (uint32_t i = 0; i < nloop && q < n; ++i, ++q)
                        imageQuadword(data + q * 16);
            }
        }
    }

    void endFrame()
    {
        flush();
        finishOnce();
        static const bool traceOnce = std::getenv("MGP4_TRACE_ONCE") != nullptr;
        if (traceOnce && (g_onceRuns || g_frame % 60 == 0))
            std::printf("[mgp4:once] frame %llu: %u runs, %u vertices%c", static_cast<unsigned long long>(g_frame), g_onceRuns,
                        g_onceVertices, 10);
        g_onceRuns = g_onceVertices = 0;
        if (traceOffset())
        {
            std::printf("[mgp4:offset] frame %llu:", static_cast<unsigned long long>(g_frame));
            for (uint64_t d : g_offsets)
                std::printf(" (%.4f, %.4f)", double(d & 0xFFFF) / 16.0, double((d >> 32) & 0xFFFF) / 16.0);
            std::printf("%c", 10);
            g_offsets.clear();
        }
        for (const auto &[k, n] : g_texTrace)
            std::printf("[mgp4:tex] frame %llu: TEX0 %016llx CLAMP %llx ALPHA %llx PRIM %llx: %llu triangles%c",
                        static_cast<unsigned long long>(g_frame), static_cast<unsigned long long>(std::get<0>(k)),
                        static_cast<unsigned long long>(std::get<1>(k)), static_cast<unsigned long long>(std::get<2>(k)),
                        static_cast<unsigned long long>(std::get<3>(k)), static_cast<unsigned long long>(n), 10);
        g_texTrace.clear();
        for (const auto &[k, n] : g_targetTrace)
            std::printf("[mgp4:target] frame %llu: %s FRAME %llx TEX0 %llx ALPHA %llx PRIM %llx: %llu%c",
                        static_cast<unsigned long long>(g_frame), std::get<0>(k) ? "samples" : "draws into",
                        static_cast<unsigned long long>(std::get<1>(k)), static_cast<unsigned long long>(std::get<2>(k)),
                        static_cast<unsigned long long>(std::get<3>(k)), static_cast<unsigned long long>(std::get<4>(k)),
                        static_cast<unsigned long long>(n), 10);
        g_targetTrace.clear();
        if (!isScreen(g_lastFbp) && g_screenFbps.size() < 4)
        {
            g_screenFbps.push_back(g_lastFbp);
            // a buffer drawn into before it was first shown (the first frames) is a screen, not a target
            g_targetFbps.erase(std::remove(g_targetFbps.begin(), g_targetFbps.end(), g_lastFbp), g_targetFbps.end());
        }
        // The screen's size: context 1's scissor at the frame's end, when it is a whole screen's (from 0, 0). The bike
        // select leaves it on its Display panel (the 3D bike's scissor, not from 0, 0); learnt from that, the whole menu
        // was drawn zoomed in, cut at Brake Assist and without its bottom bar.
        const uint64_t sc = g_s.ctx[0].scissor;
        const uint32_t x0 = sc & 0x7FF, y0 = (sc >> 32) & 0x7FF;
        const float w = float(((sc >> 16) & 0x7FF) + 1), h = float(((sc >> 48) & 0x7FF) + 1);
        const bool whole = x0 == 0 && y0 == 0 && w >= 256.0f && w <= 1024.0f && h >= 200.0f && h <= 1024.0f;
        // MGP4_TRACE_SCREEN=1: each new SCISSOR_1 seen at a frame's end, and whether the screen's size follows it.
        static const bool traceScreen = std::getenv("MGP4_TRACE_SCREEN") != nullptr;
        static uint64_t lastScissor = ~0ull;
        if (traceScreen && sc != lastScissor)
            std::printf("[mgp4:screen] frame %llu: SCISSOR_1 %llx (%u,%u)-(%.0f,%.0f)%s%c", static_cast<unsigned long long>(g_frame),
                        static_cast<unsigned long long>(sc), x0, y0, double(w), double(h), whole ? ": the screen's size" : "", 10);
        lastScissor = sc;
        if (whole)
            g_screenWidth = w, g_screenHeight = h;
        const uint32_t psmz = (g_s.ctx[0].zbuf >> 24) & 0xF;
        g_depthMax = psmz == 0 ? 4294967295.0f : psmz == 1 ? 16777215.0f : 65535.0f;
        bozo::render::Renderer::instance().endFrame();
        g_inFrame = false;
    }

    uint64_t frame() { return g_frame; }
    void setMovie(bool playing) { g_movie = playing; }

    void nextFrame()
    {
        if (g_inFrame)
            endFrame();
        beginFrame();
    }

    void storeImage(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t *out)
    {
        for (uint32_t j = 0; j < h; ++j)
            for (uint32_t i = 0; i < w; ++i)
                *out++ = g_mem[addr32(bp, bw, x + i, y + j) & (g_mem.size() - 1)];
    }

    void report(uint64_t frame)
    {
        static const bool on = std::getenv("MGP4_TRACE_GS") != nullptr;
        if (on && (frame <= 3 || frame % 300 == 0))
            std::printf("[mgp4:gs] ZBUF %llx TEST %llx (context 1)%c", static_cast<unsigned long long>(g_s.ctx[0].zbuf),
                        static_cast<unsigned long long>(g_s.ctx[0].test), 10);
        if (on && (frame <= 3 || frame % 300 == 0))
            std::printf("[mgp4:gs] frame %llu: %llu primitives, %llu batches, %llu textures decoded (%llu found again), %llu uploads (%llu KB, %llu unchanged and passed over, %llu copied back), %llu points skipped\n",
                        static_cast<unsigned long long>(frame), static_cast<unsigned long long>(g_counts.prims),
                        static_cast<unsigned long long>(g_counts.batches), static_cast<unsigned long long>(g_counts.decoded), static_cast<unsigned long long>(g_counts.reused),
                        static_cast<unsigned long long>(g_counts.uploads), static_cast<unsigned long long>(g_counts.uploadBytes / 1024),
                        static_cast<unsigned long long>(g_counts.uploadsSkipped), static_cast<unsigned long long>(g_counts.uploadsRestored), static_cast<unsigned long long>(g_counts.skipped));
        g_counts = Counts{};
    }
    void reset()
    {
        std::fill(g_mem.begin(), g_mem.end(), 0u);
        g_pageGeneration.fill(0);
        g_generation = 1;
        g_s = {};
        g_image = {};
        g_screenWidth = 640.0f;
        g_screenHeight = 224.0f;
        g_depthMax = 4294967295.0f;
        g_screenFbps.clear();
        g_targetFbps.clear();
        g_targetInfo.clear();
        g_seq = 0;
        std::fill(std::begin(g_pageUpload), std::end(g_pageUpload), 0ull);
        g_lastFbp = 0;
        g_frame = 0;
        g_offsets.clear();
        g_textures.clear();
        g_transfers.clear();
        g_queue.clear();
        g_batch.vertices.clear();
        g_batch.texture.reset();
        g_batch.key = ~0ull;
        g_fixAlpha = -1;
        g_inFrame = false;
        g_onceRun = false;
    }

    void serialize(bozo::state::Archive &a)
    {
        using bozo::state::io;
        io(a, g_mem);
        io(a, g_pageGeneration);
        io(a, g_generation);
        bozo::state::pod(a, g_s);
        bozo::state::pod(a, g_image);
        io(a, g_screenWidth);
        io(a, g_screenHeight);
        io(a, g_depthMax);
        io(a, g_screenFbps);
        io(a, g_targetFbps);
        io(a, g_lastFbp);
        io(a, g_frame);
        if (a.loading())
        {
            // Saved between frames: nothing queued. The textures decoded from the old memory are dropped.
            g_textures.clear();
            g_transfers.clear();
            g_queue.clear();
            g_batch.vertices.clear();
            g_batch.texture.reset();
            g_batch.key = ~0ull;
            g_fixAlpha = -1;
            g_inFrame = false;
        }
    }
} // namespace mgp4::gs
