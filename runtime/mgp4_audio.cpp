// MotoGP 4's IOP modules: the game's own NUFILE (file server, exports nuFile), NUSOUND (sound driver) and NUSNDSTR
// (streams), statically compiled from the player's disc (tools/mgp4_bozo_audio.py) and run by BozoEngine's native IRX host.
// The game reaches them through SIF RPC as on the console's IOP; no IOP is modelled. From CoD:WaW's runtime/cod5_audio.cpp.
#include "mgp4_audio_modules.h"
#include "mgp4_port.h"
#include "mgp4_gs.h"
#include "mgp4_vu1.h"
#include "bozo/libs/guest.h"
#include "bozo/libs/libraries.h"
#include "bozo/port.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace mgp4
{
    namespace
    {
        std::unique_ptr<bozo::native::irx::CompiledLibraries> sound;
        bozo::libs::Libraries *g_libraries = nullptr;

        // The game unpacks its IRX modules from MOTOGP.DAT's IopModule group (docs/RECOMP_NOTES.md) and may start them
        // with sceSifLoadModuleBuffer(iop address): no name reaches the module loader. The bytes sent to IOP memory are
        // kept by destination, from an ELF header on, so the load can name the module by its .iopmod name.
        struct SentImage
        {
            uint32_t address = 0;
            std::vector<uint8_t> bytes;
        };
        std::vector<SentImage> g_sent;

        void keepSent(uint32_t address, const uint8_t *bytes, uint32_t count)
        {
            if (count >= 4 && bytes[0] == 0x7f && bytes[1] == 'E' && bytes[2] == 'L' && bytes[3] == 'F')
            {
                std::erase_if(g_sent, [&](const SentImage &s) { return s.address == address; });
                g_sent.push_back({address, std::vector<uint8_t>(bytes, bytes + count)});
                if (g_sent.size() > 16)
                    g_sent.erase(g_sent.begin());
                return;
            }
            for (SentImage &s : g_sent) // a later piece of the same image
                if (address == s.address + s.bytes.size() && s.bytes.size() + count <= 0x100000u)
                {
                    s.bytes.insert(s.bytes.end(), bytes, bytes + count);
                    return;
                }
        }

        // The disc's modules by the name in their .iopmod section (MODULES/*.IRX).
        struct KnownModule
        {
            const char *iopmod, *file;
        };
        constexpr KnownModule kModules[] = {
            {"sio2man", "SIO2MAN.IRX"},      {"multitap_manager", "MTAPMAN.IRX"},    {"padman", "PADMAN.IRX"},
            {"USB_driver", "USBD.IRX"},      {"mcman", "MCMAN.IRX"},                 {"mcserv", "MCSERV.IRX"},
            {"NU_File_Manager", "NUFILE.IRX"}, {"Sound_Device_Library", "LIBSD.IRX"}, {"NU_SOUND", "NUSOUND.IRX"},
            {"NU-Stream module", "NUSNDSTR.IRX"}, {"lgAud", "LGAUD.IRX"},
        };

        // The module's name in its .iopmod section (type 0x70000080, name at +0x1a). A search of the bytes would find
        // an imported library's name first (MTAPMAN imports sio2man).
        std::string iopmodName(const std::vector<uint8_t> &e)
        {
            auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= e.size()) std::memcpy(&v, e.data() + o, 4); return v; };
            auto u16 = [&](size_t o) { uint16_t v = 0; if (o + 2 <= e.size()) std::memcpy(&v, e.data() + o, 2); return v; };
            const uint32_t shoff = u32(0x20);
            const uint16_t shentsize = u16(0x2e), shnum = u16(0x30);
            for (uint32_t i = 0; shoff && i < shnum; ++i)
            {
                const size_t sh = shoff + size_t(i) * shentsize;
                if (u32(sh + 4) != 0x70000080u)
                    continue;
                const size_t at = u32(sh + 16) + 0x1a;
                std::string name;
                for (size_t k = at; k < e.size() && e[k]; ++k)
                    name.push_back(static_cast<char>(e[k]));
                return name;
            }
            return {};
        }

        // The modules loaded so far, by .iopmod name, and the id each load returned (sceSifSearchModuleByName).
        std::map<std::string, int32_t> g_loaded;

        std::string moduleAt(uint32_t address)
        {
            for (const SentImage &s : g_sent)
                if (s.address == address)
                {
                    const std::string name = iopmodName(s.bytes);
                    for (const KnownModule &m : kModules)
                        if (name == m.iopmod)
                            return m.file;
                }
            return {};
        }

        int32_t loadByName(const std::string &file, const std::vector<std::string> &arguments)
        {
            // Answered at their EE APIs by BozoEngine (pad, multitap, memory card; libsd is native under the modules).
            if (file == "SIO2MAN.IRX" || file == "MTAPMAN.IRX" || file == "PADMAN.IRX" || file == "MCMAN.IRX" ||
                file == "MCSERV.IRX" || file == "LIBSD.IRX")
                return 1;
            // USB: no USB on the engine. USBD and LGAUD (a USB audio device driver, online voice) answered as loaded;
            // nothing will ever be plugged in.
            if (file == "USBD.IRX" || file == "LGAUD.IRX")
                return 1;
            if (file == "NUFILE.IRX" || file == "NUSOUND.IRX" || file == "NUSNDSTR.IRX")
                return sound->startImage(file + ";1", arguments);
            return -1;
        }

        std::vector<std::string> readArguments(const uint8_t *ram, uint32_t args, uint32_t length)
        {
            std::vector<std::string> arguments;
            args &= 0x1ffffffu;
            for (uint32_t at = 0; args && at < length && at < 0x400;)
            {
                std::string a(reinterpret_cast<const char *>(ram + args + at));
                at += static_cast<uint32_t>(a.size()) + 1;
                if (!a.empty())
                    arguments.push_back(a);
            }
            return arguments;
        }

        // sceSifLoadModuleBuffer(iop address, args length, args) (0x2b5c08).
        void loadModuleBuffer(uint8_t *ram, R5900Context *ctx, Runtime *)
        {
            const uint32_t address = ctx->r[4].uw[0];
            const auto arguments = readArguments(ram, ctx->r[6].uw[0], ctx->r[5].uw[0]);
            const std::string file = moduleAt(address);
            const int32_t result = file.empty() ? -1 : loadByName(file, arguments);
            if (result >= 0)
                for (const KnownModule &m : kModules)
                    if (file == m.file)
                        g_loaded[m.iopmod] = result;
            std::printf("[mgp4:iop] load buffer %x: %s -> %d\n", address, file.empty() ? "(not recognised)" : file.c_str(), result);
            ctx->r[2].ud[0] = static_cast<uint64_t>(static_cast<int64_t>(result));
            ctx->pc = ctx->r[31].uw[0];
        }

        // sceSifLoadStartModuleBuffer(iop address, args length, args, int *result) (0x2b5c28).
        void loadStartModuleBuffer(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t resultAddress = ctx->r[7].uw[0] & 0x1ffffffu;
            loadModuleBuffer(ram, ctx, rt);
            if (resultAddress)
            {
                const int32_t started = 0; // the module's start routine reports "resident"
                std::memcpy(ram + resultAddress, &started, 4);
            }
        }
    }

    namespace
    {
        // sceSifSearchModuleByName(name) (0x2b5ad8): the id a loaded module's load returned, else -1 (KE_ERROR: the
        // loadfile service's "not found"). The game asks for one module after its loads (0x294d0c).
        void searchModuleByName(uint8_t *ram, R5900Context *ctx, Runtime *)
        {
            const std::string name(reinterpret_cast<const char *>(ram + (ctx->r[4].uw[0] & 0x1ffffffu)));
            const auto found = g_loaded.find(name);
            const int32_t result = found == g_loaded.end() ? -1 : found->second;
            std::printf("[mgp4:iop] search module \"%s\" -> %d\n", name.c_str(), result);
            ctx->r[2].ud[0] = static_cast<uint64_t>(static_cast<int64_t>(result));
            ctx->pc = ctx->r[31].uw[0];
        }
    }

    // MGP4_TRACE_RPC=1: every call the game makes to the IOP modules' RPC servers (service, command, first words sent).
    void traceRpc()
    {
        static const bool on = std::getenv("MGP4_TRACE_RPC") != nullptr;
        static std::set<uint32_t> wrapped;
        if (!on || !g_libraries)
            return;
        for (auto &[service, handler] : g_libraries->sif.servers)
            if (wrapped.insert(service).second && (std::printf("[mgp4:rpc] server %x\n", service), true))
                handler = [service, inner = handler](bozo::libs::Libraries &l, bozo::libs::Guest &g,
                                                     const bozo::libs::NativeRpcRequest &r)
                {
                    std::printf("[mgp4:rpc] frame %llu %x/%x send %x (%u) receive %x (%u):", (unsigned long long)l.framesEnded,
                                service, r.command, r.send, r.sendBytes, r.receive, r.receiveBytes);
                    for (uint32_t i = 0; i < r.sendBytes && i < 32; i += 4)
                        std::printf(" %08x", g.read32(r.send + i));
                    std::printf("\n");
                    inner(l, g, r);
                };
    }

    void installModuleLoads(bozo::port::Registry &r)
    {
        r.registerFunction(0x2b5c08, loadModuleBuffer);      // sceSifLoadModuleBuffer
        r.registerFunction(0x2b5c28, loadStartModuleBuffer); // sceSifLoadStartModuleBuffer
        r.registerFunction(0x2b5ad8, searchModuleByName);    // sceSifSearchModuleByName
    }

    void resetForBoot()
    {
        // The IOP modules' host goes first: it belongs to the libraries of the host being taken down.
        sound.reset();
        g_libraries = nullptr;
        g_sent.clear();
        g_loaded.clear();
        resetSif();
        closeMovieForLoad();
        drainDrawing();
        gs::reset();
        vu1::reset();
    }

    void installAudio(bozo::libs::Libraries &libraries, uint8_t *)
    {
        sound = std::make_unique<bozo::native::irx::CompiledLibraries>(libraries, kMgp4AudioHeapStart);
        g_libraries = &libraries;
        addMgp4AudioImages(*sound);
        // NUFILE reads the disc itself through cdvdman: the native disc file backend reads the disc image for it.
        sound->useNativeDiscFiles();
        // The IOP's clock moves with its timers and the EE, not with the modules' instruction counts.
        sound->useWorkFreeClock();
        // NUSOUND's microsecond delay (0x52870 (usec, prescale): a hard timer allocated, started, its counter read until
        // the time is up, the timer freed; returns 1). The modules' work does not move the IOP's clock, so the counter
        // never would: natively the delay is over at once.
        sound->bindNative(0x52870, [](bozo::native::irx::Env &e) {
            e.cpu.gpr[2] = 1;
            e.cpu.pc = e.cpu.gpr[31];
        });
        libraries.audioProvider = [](uint64_t cycle)
        {
            traceRpc();
            return sound->advanceTo(cycle);
        };
        libraries.sif.transfer = [](uint32_t address, const uint8_t *bytes, uint32_t count)
        {
            // MGP4_TRACE_SIF=<most>: the SIF DMA transfers into the IOP's memory (address, size, first bytes).
            static const char *trace = std::getenv("MGP4_TRACE_SIF");
            static int traced = 0;
            if (trace && traced < std::atoi(trace))
            {
                ++traced;
                std::printf("[mgp4:sif] %x <- %u bytes:", address, count);
                for (uint32_t i = 0; i < count && i < 32; ++i)
                    std::printf(" %02x", bytes[i]);
                std::printf("\n");
            }
            keepSent(address, bytes, count);
            sound->writeBuffer(address, bytes, count);
        };
        libraries.sif.allocateBuffer = [](uint32_t bytes) { return sound->allocateBuffer(bytes); };
        libraries.sif.freeBuffer = [](uint32_t address) { return sound->freeBuffer(address); };
        libraries.sif.resetProvider = [] { sound->reset(); };
        libraries.sif.moduleLoaderWithArguments = [](const std::string &path, const std::vector<std::string> &arguments)
        {
            auto name = path.substr(path.find_last_of("/\\:") + 1);
            if (const auto version = name.find(';'); version != std::string::npos)
                name.resize(version);
            for (char &c : name)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            const int32_t result = loadByName(name, arguments);
            std::printf("[mgp4:iop] load %s -> %d\n", path.c_str(), result);
            return result;
        };
    }

    // The port's save-state section: what the engine's own sections do not hold. The sound modules' IOP host (its
    // memory, tasks, RPC servers, libsd and the mixer); the native GS reader's local memory and registers (the title
    // and the race upload some textures once, and the frame buffers' places are learnt); VU1's registers and memory
    // and VIF1's (the race's programs are sent once a race); the game's EE RPC servers made native services (NUFE, which
    // NUFILE calls back on each file read). States saved before the GS and VU1 parts end after the
    // sound. A movie's decoder is not saved: no state while one plays.
    void installState(bozo::state::Sections &sections)
    {
        sections.add({"mgp4",
                      [](bozo::state::Archive &a)
                      {
                          if (a.loading())
                              closeMovieForLoad();
                          sound->serialize(a);
                          if (!a.loading() || a.sectionLeft() > 0)
                          {
                              drainDrawing();
                              gs::serialize(a);
                              vu1::state(a);
                          }
                          // The EE services the IOP modules call (NUFE): states saved before them keep the run's own.
                          if (!a.loading() || a.sectionLeft() > 0)
                              serializeSif(a, *g_libraries);
                          // The 4-player race's finishers: states saved before it have none.
                          if (!a.loading() || a.sectionLeft() > 0)
                              serializeSplitGrid(a);
                      },
                      []
                      {
                          if (moviePlaying())
                              return std::string("a movie is playing");
                          return sound ? sound->unsaveable() : std::string();
                      }});
    }
} // namespace mgp4
