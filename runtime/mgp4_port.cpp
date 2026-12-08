// MotoGP 4's native port boundary. No hardware execution or interpreter fallback.
//
// Overrides: each registerFunction(0x...) below is listed for bozo-externals by tools/mgp4_overrides_list.py, so a direct
// call reaches the port's function. Native instruction sites: each `case 0x...u: // native site` is replaced by the
// handler, inline.
#include "mgp4_port.h"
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
        // request goes to the host (the runner ends the run and says so). Answered -1 if the host returns.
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

        // The renderer's DMA packets (0x267030..: a packet object, its chain at +4) go out on VIF1 or GIF; each channel's
        // DMAC handler (0x2671dc / 0x267230 / 0x267284) takes the channel's pending packet (0x517db0 + 4 x channel),
        // clears it and completes it (0x266e04: the busy words the renderer polls, 0x267a54, cleared). For VIF1 the
        // packet is made pending (0x30e474) before the kick; for GIF after it (0x30e2e8 / 0x30e25c, then 0x30e4b0). On the
        // console the transfer is still running then. BozoEngine completes a transfer when CHCR starts it, so the GIF
        // handler has already run, found no packet, and the packet would stay busy for ever. Its transfer being done,
        // the packet is completed here as the handler would have (the previous pending one kept at 0x517dc4 as 0x30e4b0
        // keeps it).
        // The game's wait for the next field (0x260efc, reached through a pointer): its main loop paces itself on the
        // semaphore its sync-V callback (0x260d98) signals and never calls sceGsSyncV there, so the engine's frame ends
        // here, then the game's wait runs.
        void waitField(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            bozo::port::frameEnd(rt, ctx);
            func_0x260efc(ram, ctx, rt);
        }

        void gifPacketPending(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            const uint32_t packet = ctx->r[4].uw[0];
            std::memcpy(ram + 0x517dc4, ram + 0x517db8, 4);
            ctx->r[4].ud[0] = packet;
            func_0x266e04(ram, ctx, rt);
            ctx->pc = ra;
        }
    } // namespace

    void install(Runtime &, bozo::port::Registry &r, bozo::libs::Libraries &, PortHost host)
    {
        g_host = std::move(host);
        installModuleLoads(r);
        installSif(r);
        installMovies(r);
        r.registerFunction(0x2b6b20, loadExecPS2); // LoadExecPS2 (the SDK wrapper; syscall 6 is not in the engine)
        r.registerFunction(0x2a9890, cdDiskReadyNew); // libcdvd 3.1's new sceCdDiskReady
        r.registerFunction(0x2a9ab0, cdRead);      // sceCdRead: the archive reader's loop (0x100d20) ends
        // The main loop (0x260f00) waits on a semaphore the game's sync-V callback (0x260d98) signals each field.
        r.syncVCallbackAtVblank();
        r.registerFunction(0x30e4b0, gifPacketPending);
        r.registerFunction(0x260efc, waitField);        // the main loop's wait for the next field: the frame ends // a GIF packet made pending after its kick: completed
    }
} // namespace mgp4
