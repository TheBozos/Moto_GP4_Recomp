// MotoGP 4 on BozoEngine: the headless runner (mgp4-headless) and the window (motogp4).
// The headless runner prints what is not native yet: the end reason, unknown device accesses by site, library calls by
// name (MGP4_CALL_STATS=1). Each stop is the next thing to name or answer. From CoD:WaW's runtime/cod5_main.cpp.
#include "bozo/app/frame_pacer.h"
#include "bozo/audio/wav.h"
#include "bozo/ee/dispatcher.h"
#include "bozo/host/free_host.h"
#include "bozo/port.h"
#include "mgp4_functions.h"
#include "mgp4_gs.h"
#include "mgp4_port.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <filesystem>
#include <string>
#include <vector>
#ifdef MGP4_WITH_WINDOW
#include "bozo/app/app.h"
#include "bozo/app/audio_device.h"
#include "bozo/app/device_pad.h"
#include "bozo/app/video_settings.h"
#include "bozo/app/window.h"
#endif


#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <thread>
#include <unordered_map>
namespace
{
    // MGP4_SAMPLE=FILE [MGP4_SAMPLE_FROM=frame]: a sampling profiler for the EE thread (the one running the game's
    // code, its port overrides and the GS reader): every millisecond it stops that thread, notes where it is (offset in
    // this executable) and lets it go; at exit it writes "offset count" lines, for tools/mgp4_sample_report.py.
    std::atomic<uint64_t> g_sampleFrame{0};
    struct Sampler
    {
        std::thread thread;
        std::atomic<bool> done{false};
        std::unordered_map<uint64_t, uint64_t> hits;
        std::string path;
        explicit Sampler(const char *file) : path(file)
        {
            HANDLE target = nullptr;
            DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &target, 0, FALSE,
                            DUPLICATE_SAME_ACCESS);
            const uint64_t base = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
            const char *from = std::getenv("MGP4_SAMPLE_FROM");
            const uint64_t first = from ? std::strtoull(from, nullptr, 10) : 0;
            timeBeginPeriod(1);
            thread = std::thread([this, target, base, first] {
                while (!done)
                {
                    Sleep(1);
                    if (g_sampleFrame < first || SuspendThread(target) == DWORD(-1))
                        continue;
                    CONTEXT c{};
                    c.ContextFlags = CONTEXT_CONTROL;
                    if (GetThreadContext(target, &c))
                        ++hits[c.Rip - base];
                    ResumeThread(target);
                }
                CloseHandle(target);
            });
        }
        ~Sampler()
        {
            done = true;
            thread.join();
            timeEndPeriod(1);
            if (FILE *f = std::fopen(path.c_str(), "w"))
            {
                for (auto &[offset, count] : hits)
                    std::fprintf(f, "%llx %llu\n", (unsigned long long)offset, (unsigned long long)count);
                std::fclose(f);
            }
        }
    };
} // namespace
#endif

namespace
{
    // The folder of this executable ("" when unknown).
    std::filesystem::path executableFolder()
    {
#ifdef _WIN32
        std::wstring buffer(32768, L'\0');
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0 || n >= buffer.size())
            return {};
        buffer.resize(n);
        return std::filesystem::path(buffer).parent_path();
#else
        std::error_code ec;
        const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec);
        return ec ? std::filesystem::path() : self.parent_path();
#endif
    }

    // A game folder staged by tools/mgp4_build.py (the release's launcher builds it on the player's PC) holds what the
    // build's absolute paths name in a developer's tree: the prepared ELF (mgp4.elf), the symbol map (mgp4_symbols.txt)
    // and the disc image (disc.iso) beside the executable. Each is taken from there when present, so the folder can be
    // moved; --elf, --iso and --symbols still come first. Only a folder the stage step made (it writes mgp4_build.json):
    // a developer's build folder is left as it is. (YuGiOh_The_Duelists_Of_The_Roses_Recomp's and Shinobido's scheme.)
    void useStagedFolder(bozo::host::FreeOptions &options)
    {
        const std::filesystem::path here = executableFolder();
        std::error_code ec;
        if (here.empty() || !std::filesystem::exists(here / "mgp4_build.json", ec))
            return;
        if (std::filesystem::exists(here / "mgp4.elf", ec))
            options.elf = (here / "mgp4.elf").string();
        if (std::filesystem::exists(here / "disc.iso", ec))
            options.iso = (here / "disc.iso").string();
        if (std::filesystem::exists(here / "mgp4_symbols.txt", ec))
            options.symbolMap = (here / "mgp4_symbols.txt").string();
    }
} // namespace

int main(int argc, char **argv)
{
    bozo::host::FreeOptions options;
    options.framePeriodCycles = 294912000 / 60;
    bool window = false;
#ifdef MGP4_WITH_WINDOW
    window = true;
    bozo::app::setIdentity({"MotoGP 4", "Moto_GP4_Recomp", "mgp4-recomp", "SLUS_211.59"});
    bozo::app::WindowOptions windowOptions;
    windowOptions.title = "MotoGP 4 - BozoEngine";
    windowOptions.width = 960;
    windowOptions.height = 720;
#endif
    options.elf = MGP4_DEFAULT_ELF;
    options.iso = MGP4_DEFAULT_ISO;
    options.symbolMap = MGP4_SYMBOL_MAP;
    useStagedFolder(options); // (a release's game folder: mgp4.elf, disc.iso and mgp4_symbols.txt beside it)
    options.frames = window ? 0 : 600;
    options.printGameOutput = true;
    // The IOP modules advance while no frame ends (a boot that waits on an RPC server before its first frame).
    options.advanceLibrariesWhileStalled = true;
    std::string wav, dumpRam;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc)
            options.frames = std::stoul(argv[++i]);
        else if (a == "--pad-script" && i + 1 < argc)
            options.padScript = argv[++i];
        else if ((a == "--pad-script2" || a == "--pad-script3" || a == "--pad-script4") && i + 1 < argc)
            options.playerScripts[static_cast<size_t>(a.back() - '2')] = argv[++i]; // players 2-4 (3, 4: multitap)
        else if (a == "--card-dir" && i + 1 < argc)
            options.cardDir = argv[++i];
        else if (a == "--elf" && i + 1 < argc)
            options.elf = argv[++i];
        else if (a == "--iso" && i + 1 < argc)
            options.iso = argv[++i];
        else if (a == "--symbols" && i + 1 < argc)
            options.symbolMap = argv[++i];
        else if (a == "--wav" && i + 1 < argc)
            wav = argv[++i];
        else if (a == "--headless")
            window = false;
        else if (a == "--profile-io")
            options.profileIo = true;
        else if (a == "--quiet")
            options.printGameOutput = false;
        else if (a == "--mute") // (the IOP modules advance only with the sound: the game would wait for them)
            options.sound = false;
        else if (a == "--dump-ram" && i + 1 < argc)
            dumpRam = argv[++i];
        else if (a == "--load-state" && i + 1 < argc)
            options.loadState = argv[++i];
        else if (a == "--load-state-at" && i + 1 < argc) // the state loads at the end of that frame, not before the first
            options.loadStateFrame = std::stoul(argv[++i]);
        else if (a == "--save-state" && i + 1 < argc)
            options.saveState = argv[++i];
        else if (a == "--save-state-at" && i + 1 < argc)
            options.saveStateFrame = std::stoul(argv[++i]);
#ifdef MGP4_WITH_WINDOW
        else if (a == "--no-vsync")
            windowOptions.vsync = false;
        else if (a == "--hidden") // no window on the desktop and no sound: captures from the offscreen picture
            windowOptions.hidden = true;
        else if (a == "--fullscreen")
            windowOptions.fullscreen = true;
        else if (a == "--capture-dir" && i + 1 < argc)
            windowOptions.captureDir = argv[++i];
        else if (a == "--capture-frame" && i + 1 < argc)
            windowOptions.captureFrames.push_back(std::stoull(argv[++i]));
#endif
        else
        {
            std::fprintf(stderr, "Usage: motogp4 [--frames N] [--headless] [--elf FILE] [--iso FILE] [--symbols FILE] [--card-dir DIR]\n"
                                 "               [--pad-script FILE [--pad-script2 FILE]] [--wav FILE] [--profile-io] [--quiet] [--mute]\n"
                                 "               [--dump-ram FILE] [--load-state FILE [--load-state-at N]] [--save-state FILE --save-state-at N]\n"
                                 "               [--fullscreen] [--no-vsync] [--hidden] [--capture-dir DIR --capture-frame N]\n");
            return a == "--help" ? 0 : 2;
        }
    }
    options.realTime = window;
    mgp4::setMoviesByDefault(window && options.padScript.empty());
#ifdef MGP4_WITH_WINDOW
    // The memory cards of a played game live in the user folder (%APPDATA%\Moto_GP4_Recomp: mc0, mc1, or PS2X_USER_DIR),
    // so a save outlives the session without --card-dir. Headless and scripted runs (a pad script, a hidden window's
    // captures) keep fresh cards in memory unless given --card-dir, so a test never touches the player's saves;
    // MGP4_MEMORY_CARDS=1 keeps them in memory for a played game too. (Shinobido's and Onimusha's rule.)
    if (window && !windowOptions.hidden && options.padScript.empty() && options.cardDir.empty() &&
        !std::getenv("MGP4_MEMORY_CARDS") && !bozo::app::userDirectory().empty())
    {
        options.cardDir = bozo::app::userDirectory().string();
        std::printf("[mgp4] memory cards in %s\n", options.cardDir.c_str());
    }
#endif
    // The port's options (motogp4.ini, the language): a played game's, from the user folder; headless and scripted runs
    // (as the memory cards above) take the defaults, so a test never depends on the player's choices. MGP4_LANGUAGE
    // applies to both.
    std::filesystem::path optionsFile;
#ifdef MGP4_WITH_WINDOW
    if (window && !windowOptions.hidden && options.padScript.empty() && !bozo::app::userDirectory().empty())
        optionsFile = bozo::app::userDirectory() / "motogp4.ini";
#endif
    mgp4::options::load(optionsFile);
    if (mgp4::options::language() != 0)
        std::printf("[mgp4] language: %s\n", mgp4::options::languageName(mgp4::options::language()));
    options.gameTag = "SLUS-21159"; // a save state loads only into this game
    // MGP4_STALL_FIELDS=<n>: fields with no frame end before a run is stopped as stalled (debugging long loads).
    if (const char *v = std::getenv("MGP4_STALL_FIELDS"))
        options.stallFields = static_cast<uint32_t>(std::strtoul(v, nullptr, 0));
    // One boot of the game: its host, EE and overrides. LoadExecPS2 of the game itself or of the network programs
    // (NET.ELF, the game built with online play, and NETGUI2.ELF, the network settings: never translated, online is out
    // of scope) boots the game again in this process, as the console comes back to it when they hand over: the game's
    // main reads only argv[1] == "1", which neither return passes (docs/RECOMP_NOTES.md).
    struct Session
    {
        bozo::host::FreeHost host;
        bozo::ee::Dispatcher d;
        bozo::port::Registry registry;
        explicit Session(const bozo::host::FreeOptions &o) : host(o), d(host) {}
    };
    std::unique_ptr<Session> session;
    std::mutex sessionMutex;
    std::atomic<bool> stopping{false};
    std::string execRequest;
    uint32_t boots = 0;

    bozo::app::FramePacer pacer;
    pacer.setPaced(window);
    // MGP4_THREADS_AT=<frame>: every thread's state and pc at that frame (where a loop spins).
    const uint64_t threadsAt = std::getenv("MGP4_THREADS_AT") ? std::strtoull(std::getenv("MGP4_THREADS_AT"), nullptr, 0) : 0;
    bozo::audio::WavWriter recording;
    if (!wav.empty() && !recording.open(wav))
    {
        std::fprintf(stderr, "cannot open WAV %s\n", wav.c_str());
        return 2;
    }
#ifdef MGP4_WITH_WINDOW
    bozo::app::DevicePad devices;
    bozo::app::AudioOptions audioOptions;
    bozo::app::AudioDevice audio(audioOptions);
#endif

    // Builds the next boot's host (the previous one, if any, taken down first). False when the set-up fails.
    auto boot = [&]() -> bool
    {
        std::lock_guard lock(sessionMutex);
        if (session)
        {
            mgp4::resetForBoot();
            session.reset();
            // A reboot starts from the disc: no state to load or save again.
            options.loadState.clear();
            options.loadStateFrame = 0;
            options.saveState.clear();
        }
        session = std::make_unique<Session>(options);
        auto &host = session->host;
        auto &d = session->d;
        mgp4::installAudio(host.libraries(), d.runtime().memory.ram());
        mgp4::installDrawing(host.libraries(), d.runtime().memory.ram());
        // The game opens a multitap in port 2 (0x26d040): players 2-4 on it, player 1 on port 1.
        host.libraries().pad.multitapPort = 1;
        d.setFunctions(mgp4_function_table, mgp4_function_count, mgp4_resume_table, mgp4_resume_count);
        mgp4::PortHost portHost;
        portHost.exec = [&host, &execRequest](const std::string &path)
        {
            execRequest = path;
            host.requestStop();
        };
        mgp4::install(d.runtime(), session->registry, host.libraries(), std::move(portHost));
        mgp4::installState(*host.stateSections());
        std::string error;
        if (!host.setUp(d, mgp4_external_table, mgp4_external_count, &session->registry, error))
        {
            std::fprintf(stderr, "%s\n", error.c_str());
            return false;
        }
        host.onFrame = [&host, &d, &pacer, threadsAt](uint64_t f, const R5900Context *ctx)
        {
            if (threadsAt && f == threadsAt)
                for (const auto &[id, t] : d.kernel().threads())
                    std::printf("[mgp4:threads] %d state=%u wait=%u object=%u entry=%x pc=%x %s\n", id, unsigned(t->state),
                                t->waitReason, t->waitObject, t->entry, t->frames.empty() ? 0 : t->frames.front()->ctx.pc,
                                host.functionAt(t->frames.empty() ? 0 : t->frames.front()->ctx.pc).c_str());
            // MGP4_WATCH=<addr>[,<addr>...]: a 32-bit word of the game's RAM each, logged when it changes (at frame ends).
            static const std::vector<uint32_t> watch = []
            {
                std::vector<uint32_t> out;
                if (const char *s = std::getenv("MGP4_WATCH"))
                    for (char *end = nullptr; *s; s = *end ? end + 1 : end)
                        out.push_back(static_cast<uint32_t>(std::strtoul(s, &end, 16)) & 0x1fffffcu);
                return out;
            }();
            if (!watch.empty())
            {
                static std::vector<uint32_t> last(watch.size(), 0xdeadbeefu);
                const uint8_t *ram = d.runtime().memory.ram();
                for (size_t k = 0; k < watch.size(); ++k)
                {
                    uint32_t v;
                    std::memcpy(&v, ram + watch[k], 4);
                    if (v != last[k])
                        std::printf("[mgp4:watch] frame %llu %06x = %08x\n", (unsigned long long)f, watch[k], v);
                    last[k] = v;
                }
            }
            // MGP4_POKE=<addr>=<value>[@<from>-<to>][,...]: a test cheat for the route bot, a 32-bit word (hex) of the
            // game's RAM written at each frame end from `from` to `to` (decimal frames; every frame without them).
            struct Poke
            {
                uint32_t addr, value;
                uint64_t from, to;
            };
            static const std::vector<Poke> pokes = []
            {
                std::vector<Poke> out;
                if (const char *s = std::getenv("MGP4_POKE"))
                    for (char *end = nullptr; *s; s = *end ? end + 1 : end)
                    {
                        Poke p{static_cast<uint32_t>(std::strtoul(s, &end, 16)) & 0x1fffffcu, 0, 0, ~0ull};
                        if (*end == '=')
                            p.value = static_cast<uint32_t>(std::strtoul(end + 1, &end, 16));
                        if (*end == '@')
                        {
                            p.from = std::strtoull(end + 1, &end, 10);
                            if (*end == '-')
                                p.to = std::strtoull(end + 1, &end, 10);
                        }
                        while (*end && *end != ',')
                            ++end;
                        out.push_back(p);
                    }
                return out;
            }();
            for (const Poke &p : pokes)
                if (f >= p.from && f <= p.to)
                    std::memcpy(d.runtime().memory.ram() + p.addr, &p.value, 4);
#ifdef MGP4_WITH_WINDOW
            mgp4::updateTriggers(d.runtime().memory.ram());
            // The game's Screen Type (Options, Screen): 16:9 draws the race anamorphic, for a TV that stretches it. The
            // settings routine (0x1b230c) copies the option to 0x430b6c, which the race camera reads (0x232fe8,
            // 0x233b40); the window shows a 16:9 picture while it is set, as such a TV does (the menus too).
            {
                static int shownWide = -1;
                uint32_t wide = 0;
                std::memcpy(&wide, d.runtime().memory.ram() + 0x430b6c, 4);
                if (static_cast<int>(wide != 0) != shownWide)
                {
                    shownWide = wide != 0;
                    bozo::app::setPictureAspect(shownWide ? 16.0f / 9.0f : 0.0f);
                    std::printf("[mgp4] picture %s\n", shownWide ? "16:9 (Screen Type 16:9)" : "4:3");
                }
            }
#endif
            pacer.frameEnd();
#ifdef _WIN32
            g_sampleFrame = f;
#endif
            mgp4::traceState(f, d.runtime().memory.ram());
            if (f % 60 == 0)
            {
                // Wall time per 60 frames: the host's cost for the game's work (headless), or with the window's pacing.
                static auto last = std::chrono::steady_clock::now();
                const auto now = std::chrono::steady_clock::now();
                const double ms = std::chrono::duration<double, std::milli>(now - last).count();
                last = now;
                std::printf("[mgp4] frame=%llu pc=%x cycles=%llu wall=%.0f ms/60\n", (unsigned long long)f, ctx->pc,
                            (unsigned long long)d.now(), ms);
            }
        };
#ifdef MGP4_WITH_WINDOW
        if (window && options.padScript.empty())
            host.libraries().pad.input = &devices;
        if (window)
            host.onStateMessage = [](bool, const std::string &message) { bozo::app::notify(message); };
#endif
        mgp4::installBot(host.libraries(), d.runtime().memory.ram()); // (MGP4_BOT, MGP4_TRACE_STATE: mgp4_bot.cpp)
        host.onAudio = [&](uint64_t, const int16_t *pcm, size_t count)
        {
            if (recording.isOpen())
                recording.write(pcm, count);
#ifdef MGP4_WITH_WINDOW
            if (window && !windowOptions.hidden)
                audio.push(pcm, count);
#endif
        };
        ++boots;
        return true;
    };
    if (!boot())
        return 2;

    // The programs a LoadExecPS2 may name that boot the game again.
    auto rebootsGame = [](std::string path)
    {
        for (char &c : path)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return path.find("SLUS_211.59") != std::string::npos || path.find("NET.ELF") != std::string::npos ||
               path.find("NETGUI2.ELF") != std::string::npos;
    };

    auto run = [&]()
    {
#ifdef _WIN32
        std::unique_ptr<Sampler> sampler;
        if (const char *file = std::getenv("MGP4_SAMPLE"))
            sampler = std::make_unique<Sampler>(file);
#endif
#ifdef MGP4_WITH_WINDOW
        if (window && !windowOptions.hidden)
            audio.open();
#endif
        for (;;)
        {
            auto &host = session->host;
            auto &d = session->d;
            uint64_t frames = 0;
            try
            {
                frames = host.run();
            }
            catch (const std::exception &e)
            {
                std::fprintf(stderr, "[mgp4] native failure: %s\n", e.what());
                return 1;
            }
            if (!dumpRam.empty())
                if (FILE *f = std::fopen(dumpRam.c_str(), "wb"))
                {
                    std::fwrite(d.runtime().memory.ram(), 1, bozo::kFlatBytes, f);
                    std::fclose(f);
                }
            std::printf("[mgp4] frames=%llu end=%s (%llu drawn: MGP4_TRACE_PRIMS counts these)\n", (unsigned long long)frames,
                        execRequest.empty() ? host.endReason().c_str() : ("LoadExecPS2 " + execRequest).c_str(),
                        (unsigned long long)mgp4::gs::frame());
            const auto &stats = host.stats();
            std::printf("[mgp4] compatibility: %llu register accesses, %llu unknown; %llu native VU0 calls\n",
                        (unsigned long long)stats.ioAccesses, (unsigned long long)stats.ioUnknown,
                        (unsigned long long)stats.vu0Calls);
            std::printf("[mgp4] calls: %llu kernel, %llu library, %llu port overrides\n", (unsigned long long)stats.kernelCalls,
                        (unsigned long long)stats.libraryCalls, (unsigned long long)stats.overrideCalls);
            for (const auto &[name, count] : stats.unanswered)
                std::printf("[mgp4:unanswered] %10llu %s\n", (unsigned long long)count, name.c_str());
            if (std::getenv("MGP4_CALL_STATS"))
            {
                std::vector<std::pair<uint64_t, std::string>> byName;
                for (const auto &[name, count] : stats.libraryByName)
                    byName.emplace_back(count, name);
                std::sort(byName.rbegin(), byName.rend());
                for (const auto &[count, name] : byName)
                    std::printf("[mgp4:lib] %10llu %s\n", (unsigned long long)count, name.c_str());
                for (const auto &[address, count] : host.overrideCalls())
                    std::printf("[mgp4:override] %10llu %08x\n", (unsigned long long)count, address);
            }
            for (const auto &[site, counts] : stats.ioSites)
                std::printf("[mgp4:io] pc=%08x address=%08x reads=%llu writes=%llu %s\n", site.first, site.second,
                            (unsigned long long)counts[0], (unsigned long long)counts[1], host.functionAt(site.first).c_str());
            // MGP4_NO_REBOOT=1: a LoadExecPS2 ends the run, as before (study).
            if (execRequest.empty() || stopping || !rebootsGame(execRequest) || std::getenv("MGP4_NO_REBOOT"))
                return host.endReason().rfind("FAULT:", 0) == 0 ? 1 : 0;
            const bool online = execRequest.find("NET") != std::string::npos;
            std::printf("[mgp4] reboot %u: %s; the game boots again\n", boots,
                        online ? "online play is not available" : "the game runs itself again");
#ifdef MGP4_WITH_WINDOW
            if (window && online)
                bozo::app::notify("Online play is not available: the game starts again");
#endif
            execRequest.clear();
            if (!boot())
                return 2;
        }
    };
    int result;
#ifdef MGP4_WITH_WINDOW
    if (window)
    {
        if (windowOptions.hidden && !std::getenv("PS2X_VIDEO_CONFIG"))
        {
            const std::string none = (std::filesystem::temp_directory_path() / "mgp4_no_video.ini").string();
#ifdef _WIN32
            _putenv_s("PS2X_VIDEO_CONFIG", none.c_str());
#else
            setenv("PS2X_VIDEO_CONFIG", none.c_str(), 1);
#endif
        }
        bozo::app::video::loadAtStartup(windowOptions.width, windowOptions.height);
        if (windowOptions.fullscreen)
            bozo::app::video::edited().mode = bozo::app::video::WindowMode::Borderless;
        windowOptions.videoSettings = true;
        bozo::app::Game game;
        game.run = run;
        game.stop = [&]
        {
            stopping = true;
            std::lock_guard lock(sessionMutex);
            session->host.requestStop();
        };
        game.framesEnded = [&]
        {
            std::lock_guard lock(sessionMutex);
            return session->host.framesEnded();
        };
        game.saveState = [&](int slot)
        {
            std::lock_guard lock(sessionMutex);
            session->host.requestSave(bozo::app::stateSlotPath(slot));
        };
        game.loadState = [&](int slot)
        {
            std::lock_guard lock(sessionMutex);
            session->host.requestLoad(bozo::app::stateSlotPath(slot));
        };
        mgp4::options::registerSettingsTab();
        result = bozo::app::runWindow(windowOptions, game, &devices);
    }
    else
#endif
        result = run();
    recording.close();
    return result;
}
