// MotoGP 4's native port boundary. No hardware execution or interpreter fallback.
//
// Overrides: each registerFunction(0x...) below is listed for bozo-externals by tools/mgp4_overrides_list.py, so a direct
// call reaches the port's function. Native instruction sites: each `case 0x...u: // native site` is replaced by the
// handler, inline.
#include "mgp4_port.h"
#include "mgp4_gs.h"
#include "mgp4_vu1.h"
#include "mgp4_functions.h"
#include "bozo/ee/dispatcher.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

namespace mgp4
{
    namespace
    {
        PortHost g_host;

        void returnValue(R5900Context *ctx, int64_t v)
        {
            ctx->r[2].ud[0] = static_cast<uint64_t>(v);
            ctx->pc = ctx->r[31].uw[0];
        }

        std::string guestString(const uint8_t *ram, uint32_t address)
        {
            address &= 0x1ffffffu;
            if (!address)
                return "(null)";
            return std::string(reinterpret_cast<const char *>(ram + address));
        }

        // LoadExecPS2(path, argc, argv) (0x2b6b20: the SDK's clean-up 0x2b6990 / 0x2b6aa8, then syscall 6). The front end
        // calls it to run NET.ELF (argv {"1"}), NETGUI2.ELF (argv {"cdrom0:\SLUS_211.59", "2"}) or itself again (argv
        // {"2"}): docs/RECOMP_NOTES.md. Online play is out of scope and the other programs are never translated: the
        // request goes to the host, which stops this boot and boots the game again (runtime/mgp4_main.cpp). Answered -1 until
        // the stop.
        void loadExecPS2(uint8_t *ram, R5900Context *ctx, Runtime *)
        {
            const std::string path = guestString(ram, ctx->r[4].uw[0]);
            const uint32_t argc = ctx->r[5].uw[0], argv = ctx->r[6].uw[0] & 0x1ffffffu;
            std::printf("[mgp4] LoadExecPS2(%s, %u:", path.c_str(), argc);
            for (uint32_t i = 0; i < argc && i < 4 && argv; ++i)
            {
                uint32_t a;
                std::memcpy(&a, ram + argv + i * 4, 4);
                std::printf(" \"%s\"", guestString(ram, a).c_str());
            }
            std::printf(")\n");
            if (g_host.exec)
                g_host.exec(path);
            returnValue(ctx, -1);
        }
        // sceCdRead (0x2a9ab0). The archive reader 0x100cb8 (MOTOGP.DAT's group loads) calls it in a loop that goes on
        // while it returns non-zero (0x100d20: bne v0,zero): on the console the second call finds the drive still busy
        // with the first read and returns 0, which ends the loop before sceCdSync(0). BozoEngine's reads end at once, so
        // the loop never ended. At that site only, every second call answers 0 (busy) without reading; the others are
        // BozoEngine's sceCdRead as they are.
        void cdRead(uint8_t *, R5900Context *ctx, Runtime *rt)
        {
            static bool issued = false;
            if (ctx->r[31].uw[0] == 0x100d20u)
            {
                issued = !issued;
                if (!issued)
                {
                    returnValue(ctx, 0);
                    return;
                }
            }
            bozo::port::callLibrary(rt, ctx, 0x2a9ab0);
        }
        // SDK 3.1's libcdvd has two disc-ready calls: the "OLD DiskReady" (0x2a9678, server 0x8000059a: sceCdDiskReady,
        // answered by BozoEngine) and the "NEW DiskReady" (0x2a9890, server 0x8000059c), which the archive reader calls
        // when the search fails (0x100d50). Answered as BozoEngine answers sceCdDiskReady: always ready (2,
        // SCECdComplete). (CoD:WaW's port, the same SDK.)
        void cdDiskReadyNew(uint8_t *, R5900Context *ctx, Runtime *) { returnValue(ctx, 2); }

        // The game's wait for the next field (0x260efc, a virtual of its main loops): its main loop paces itself on the
        // semaphore its sync-V callback (0x260d98) signals and never calls sceGsSyncV there. The engine's frame ends at
        // that semaphore's wait (WaitSema from 0x260f4c, returning to 0x260f54), then the game's wait runs. (Not at
        // 0x260efc's entry: a thread that blocks there goes on in the generated code, not through the override again.)
        void waitSema(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            if (ctx->r[31].uw[0] == 0x260f54u)
            {
                static uint64_t frames = 0;
                drainDrawing();
                mgp4::gs::nextFrame();
                mgp4::gs::report(++frames);
                mgp4::vu1::report(frames);
                bozo::port::frameEnd(rt, ctx);
            }
            WaitSema_0x2acd60(ram, ctx, rt); // the game's own stub: its kernel call (and the switch it makes)
        }

        // The "temp texture from GS" save (0x278f80, object {u32 buffer, u16 base block at +4, s32 pages at +8}): the
        // pages from the base read back 64 pixels wide (sbw 1, PSMCT32), 60 pages per sceGsExecStoreImage, with the
        // DMA locked around it. Natively the reader's copy of the GS's memory is read: no transfer, no lock.
        void saveGsPages(uint8_t *ram, R5900Context *ctx, Runtime *)
        {
            const uint32_t obj = ctx->r[4].uw[0] & 0x1ffffffu;
            uint32_t buffer, pages;
            uint16_t base;
            std::memcpy(&buffer, ram + obj, 4);
            std::memcpy(&base, ram + obj + 4, 2);
            std::memcpy(&pages, ram + obj + 8, 4);
            drainDrawing();
            if (static_cast<int32_t>(pages) > 0 && buffer && (buffer & 0x1ffffffu) + pages * 8192u <= 0x2000000u)
                mgp4::gs::storeImage(base, 1, 0, 0, 64, pages * 32,
                                     reinterpret_cast<uint32_t *>(ram + (buffer & 0x1ffffffu)));
            ctx->pc = ctx->r[31].uw[0];
        }

        // The renderer's DMA packets (0x267030..: a packet object, its chain at +4) go out on VIF1 or GIF; each channel's
        // DMAC handler (0x2671dc / 0x267230 / 0x267284) takes the channel's pending packet (0x517db0 + 4 x channel),
        // clears it and completes it (0x266e04: the busy words the renderer polls, 0x267a54, cleared). For VIF1 the
        // packet is made pending (0x30e474) before the kick; for GIF after it (0x30e2e8 / 0x30e25c, then 0x30e4b0). On the
        // console the transfer is still running then. BozoEngine completes a transfer when CHCR starts it, so the GIF
        // handler has already run, found no packet, and the packet would stay busy for ever. Its transfer being done,
        // the packet is completed here as the handler would have (the previous pending one kept at 0x517dc4 as 0x30e4b0
        // keeps it).
        void gifPacketPending(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            const uint32_t packet = ctx->r[4].uw[0];
            std::memcpy(ram + 0x517dc4, ram + 0x517db8, 4);
            ctx->r[4].ud[0] = packet;
            func_0x266e04(ram, ctx, rt);
            ctx->pc = ra;
        }
        // The game's language (0x15b7e0): 0 English, 1 French, 2 German, 3 Italian, 4 Spanish. The US build answers 0
        // always; the rest of its code and the US disc's data have all five: the text list (0x1012b8: TextListUk / Fr /
        // Ge / It / Sp), the HUD's text (0x120fe4: Panel_TextEn..Sp), a new profile's country (0x109178) and 0x1a3944.
        // Answered with the chosen one (runtime/mgp4_options.cpp), fixed for the boot: the text is read once.
        int g_bootLanguage = 0; // options::language() when this boot began (install)
        void gameLanguage(uint8_t *, R5900Context *ctx, Runtime *) { returnValue(ctx, g_bootLanguage); }
    } // namespace

    void install(Runtime &, bozo::port::Registry &r, bozo::libs::Libraries &, PortHost host)
    {
        g_host = std::move(host);
        g_bootLanguage = options::language();
        installModuleLoads(r);
        installSif(r);
        installMovies(r);
        installVu0(r);
        installSplitGrid(r);
        r.registerFunction(0x2b6b20, loadExecPS2); // LoadExecPS2 (the SDK wrapper; syscall 6 is not in the engine)
        r.registerFunction(0x2a9890, cdDiskReadyNew); // libcdvd 3.1's new sceCdDiskReady
        r.registerFunction(0x2a9ab0, cdRead);      // sceCdRead: the archive reader's loop (0x100d20) ends
        // The main loop (0x260f00) waits on a semaphore the game's sync-V callback (0x260d98) signals each field.
        r.syncVCallbackAtVblank();
        r.registerFunction(0x30e4b0, gifPacketPending); // a GIF packet made pending after its kick: completed
        r.registerFunction(0x278f80, saveGsPages);      // the GS pages saved for a temp texture: from the reader's memory
        r.registerFunction(0x2acd60, waitSema);         // WaitSema: the field wait's ends the frame
        r.registerFunction(0x15b7e0, gameLanguage);     // the language: the one chosen
    }
} // namespace mgp4
