// MotoGP 4's native port boundary. No hardware execution or interpreter fallback.
//
// Overrides: each registerFunction(0x...) below is listed for bozo-externals by tools/mgp4_overrides_list.py, so a direct
// call reaches the port's function. Native instruction sites: each `case 0x...u: // native site` is replaced by the
// handler, inline.
#include "mgp4_port.h"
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
    } // namespace

    void install(Runtime &, bozo::port::Registry &r, bozo::libs::Libraries &, PortHost host)
    {
        g_host = std::move(host);
        installModuleLoads(r);
        r.registerFunction(0x2b6b20, loadExecPS2); // LoadExecPS2 (the SDK wrapper; syscall 6 is not in the engine)
    }
} // namespace mgp4
