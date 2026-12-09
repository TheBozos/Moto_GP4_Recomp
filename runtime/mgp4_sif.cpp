// MotoGP 4's EE RPC servers the compiled IOP modules call. NUFILE.IRX binds the game's EE service "NUFE"
// (0x4e554645) and waits until it is bound before it registers its own "NUFI". The game registers NUFE from a thread
// of its own (0x28a838: sceSifSetRpcQueue, sceSifRegisterRpc(0x4e554645, handler 0x28a960, buffer 0x5f8a40), then a
// sceSifGetNextRequest / sceSifExecRequest loop that sleeps, waiting for SIF commands that do not exist here). So each
// registration also becomes a native EE service (Libraries::sif.eeServers): the request goes into the server's buffer
// and the game's handler runs at once, handler(command, buffer, size), its result the reply's address, on a context of
// its own (the registering thread's gp, a stack at the bottom of that thread's stack). The same scheme as
// Call_Of_Duty_World_At_War_Recomp's runtime/cod5_sif.cpp.
#include "mgp4_port.h"
#include "mgp4_functions.h"
#include "bozo/ee/dispatcher.h"
#include "bozo/ee/kernel.h"
#include "bozo/libs/libraries.h"
#include "bozo/state.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace mgp4
{
    namespace
    {
        bool trace()
        {
            static const bool on = std::getenv("MGP4_TRACE_SIF") != nullptr;
            return on;
        }

        struct EeServer
        {
            uint32_t service = 0, function = 0, buffer = 0, gp = 0, stack = 0;
        };
        std::map<uint32_t, EeServer> g_servers;
        int g_handlerDepth = 0; // a handler runs on its own context (runHandler)
        std::vector<int32_t> g_deferredSignals; // SignalSema calls a handler made, applied when it returns

        // The game's handler run at once, as its request loop would: handler(command, buffer, size) -> the reply's address.
        void runHandlerContext(Runtime *rt, const EeServer &s, uint32_t command, std::span<const uint8_t> in,
                               std::span<uint8_t> out)
        {
            uint8_t *ram = rt->memory.ram();
            static int depth = 0;
            static unsigned calls = 0;
            if (trace() && (calls++ < 64 || calls % 2000 == 0))
                std::fprintf(stderr, "[mgp4:sif] EE 0x%x command 0x%x, %zu bytes in, %zu out (depth %d)\n", s.service, command,
                            in.size(), out.size(), depth);
            if (depth > 4)
                throw std::runtime_error("EE RPC handlers nested too deep");
            struct Depth
            {
                Depth() { ++depth; ++g_handlerDepth; }
                ~Depth() { --depth; --g_handlerDepth; }
            } guard;
            std::memcpy(ram + (s.buffer & 0x1FFFFFFu), in.data(), in.size());
            R5900Context handler{};
            handler.r[4].ud[0] = command;
            handler.r[5].ud[0] = s.buffer;
            handler.r[6].ud[0] = in.size();
            handler.r[28].ud[0] = s.gp;
            handler.r[29].ud[0] = s.stack + 0x800u;
            handler.r[31].ud[0] = 0u;
            handler.cycles = bozo::port::now(rt);
            // A native out-call on a context of its own: nothing stops it; it runs to its end.
            auto &dispatcher = dynamic_cast<bozo::ee::Dispatcher &>(*rt->services);
            dispatcher.beginOutcall(&handler);
            struct End
            {
                bozo::ee::Dispatcher &d;
                R5900Context *c;
                ~End() { d.endOutcall(c); }
            } end{dispatcher, &handler};
            if (!dispatcher.ownContext(&handler))
                throw std::runtime_error("EE RPC handler called outside guest code");
            handler.cycleLimit = ~0ull;
            rt->functions.generated(s.function)(ram, &handler, rt);
            if (depth == 1) // the signals the handler made, still inside the out-call (a switch is deferred there)
            {
                const auto signals = std::move(g_deferredSignals);
                g_deferredSignals.clear();
                for (const int32_t id : signals)
                    bozo::port::kernel(rt).signalSema(id, true);
            }
            const uint32_t reply = handler.r[2].uw[0];
            if (!out.empty())
            {
                if (!reply)
                    throw std::runtime_error("EE RPC handler gave no reply for service " + std::to_string(s.service));
                std::memcpy(out.data(), ram + (reply & 0x1FFFFFFu), out.size());
            }
        }

        void runHandler(Runtime *rt, const EeServer &s, uint32_t command, std::span<const uint8_t> in, std::span<uint8_t> out)
        {
            runHandlerContext(rt, s, command, in, out);
        }

        void registerEeServer(Runtime *rt, const EeServer &server)
        {
            g_servers[server.service] = server;
            const EeServer s = server;
            bozo::port::libraries(rt).sif.eeServers[s.service] =
                [rt, s](uint32_t command, std::span<const uint8_t> in, std::span<uint8_t> out) { runHandler(rt, s, command, in, out); };
        }

        // sceSifRegisterRpc(server data, service, function, buffer, cfunc, cbuffer, queue): the game's own libsif runs,
        // then the server is also a native EE service.
        void sifRegisterRpc(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t service = ctx->r[5].uw[0], function = ctx->r[6].uw[0], buffer = ctx->r[7].uw[0];
            const uint32_t gp = ctx->r[28].uw[0];
            uint32_t stack = 0;
            if (const auto *thread = bozo::port::kernel(rt).thread(bozo::port::currentThread(rt)))
                stack = thread->stack;
            std::printf("[mgp4:sif] EE server 0x%x: handler 0x%x buffer 0x%x, stack bottom 0x%x (ra 0x%x)\n", service,
                        function, buffer, stack, ctx->r[31].uw[0]);
            if (!stack || !rt->functions.generated(function))
                throw std::runtime_error("EE RPC server without a thread stack or a recompiled handler");
            sceSifRegisterRpc_0x2b0e90(ram, ctx, rt); // the game's own libsif (the generated function, not this override)
            registerEeServer(rt, {service, function, buffer, gp, stack});
        }
        // SignalSema (0x2acd40) inside a handler: NUFE's handler signals the semaphore the game's file request waits on
        // (0x28e5ac). On the console the handler runs in the server thread, which the woken thread may then preempt. Here
        // the handler's own context cannot be left, and it may run while no EE thread does (the IOP advanced while every
        // thread waits), so the signal is made when the handler has returned, as an interrupt-safe one: the woken
        // thread runs at the scheduler's next choice.
        void signalSema(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            if (trace())
                std::fprintf(stderr, "[mgp4:sif] SignalSema(%d) ra 0x%x thread %d depth %d\n", int(ctx->r[4].uw[0]), ctx->r[31].uw[0],
                            bozo::port::currentThread(rt), g_handlerDepth);
            const int32_t id = static_cast<int32_t>(ctx->r[4].uw[0]);
            const uint32_t ra = ctx->r[31].uw[0];
            if (g_handlerDepth)
            {
                g_deferredSignals.push_back(id);
                ctx->r[2].ud[0] = static_cast<uint64_t>(id);
                ctx->pc = ra;
                return;
            }
            // The memory card monitor (thread entry 0x295000) checks both card ports over and over while card checks
            // are on, unlocking its state (semaphore at gp-32144) after each one (here, ra 0x2950f0). On the PS2 each
            // check is sceMcGetInfo and sceMcSync, a round trip to the IOP of a few milliseconds that lets the other
            // threads and the vblank in; natively they finish in the call, the loop takes no time, and the main thread
            // waits for a vblank that never comes. Each check is given the round trip's time: 4 ms.
            if (ra == 0x2950f0u)
                bozo::port::accountCycles(rt, ctx, bozo::port::kEeClockHz / 250);
            SignalSema_0x2acd40(ram, ctx, rt); // the game's own stub: its kernel call (and the switch it makes)
            ctx->pc = ra;
        }
    } // namespace

    // The native EE services in a save state: they are made when the game registers its servers at boot, so a state
    // loaded before that (or into a run that registered others) would leave the IOP's clients bound to nothing.
    void serializeSif(bozo::state::Archive &a, bozo::libs::Libraries &libraries)
    {
        uint32_t count = static_cast<uint32_t>(g_servers.size());
        bozo::state::io(a, count);
        if (!a.loading())
        {
            for (auto &[service, server] : g_servers)
                bozo::state::pod(a, server);
            return;
        }
        auto *dispatcher = libraries.dispatcher();
        if (!dispatcher)
            throw std::runtime_error("EE RPC servers loaded without an EE");
        for (const auto &[service, server] : g_servers)
            libraries.sif.eeServers.erase(service);
        g_servers.clear();
        for (uint32_t i = 0; i < count; ++i)
        {
            EeServer server;
            bozo::state::pod(a, server);
            registerEeServer(&dispatcher->runtime(), server);
        }
        g_deferredSignals.clear();
    }

    void resetSif()
    {
        g_servers.clear();
        g_handlerDepth = 0;
        g_deferredSignals.clear();
    }

    void installSif(bozo::port::Registry &r)
    {
        r.registerFunction(0x2b0e90, sifRegisterRpc); // sceSifRegisterRpc (a literal: tools/mgp4_overrides_list.py reads it)
        r.registerFunction(0x2acd40, signalSema);     // SignalSema
    }
} // namespace mgp4
