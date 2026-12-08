// MotoGP 4's native port boundary.
#pragma once
#include "bozo/libs/libraries.h"
#include "bozo/port.h"
#include "bozo/state.h"
#include <cstdint>
#include <functional>
#include <string>

namespace mgp4
{
    // What the host does when the game asks to leave for another program (LoadExecPS2: NET.ELF, NETGUI2.ELF, a restart).
    struct PortHost
    {
        std::function<void(const std::string &path)> exec;
    };

    // The port's overrides (runtime/mgp4_port.cpp).
    void install(Runtime &rt, bozo::port::Registry &registry, bozo::libs::Libraries &libraries, PortHost host);
    // The IOP modules (runtime/mgp4_audio.cpp): module loads, SIF transfers, the game's own NU modules.
    void installAudio(bozo::libs::Libraries &libraries, uint8_t *eeRam);
    // sceSifLoadModuleBuffer / sceSifLoadStartModuleBuffer: the module named from the bytes the game sent to IOP memory.
    void installModuleLoads(bozo::port::Registry &registry);
    // The game's EE RPC servers the IOP modules call (runtime/mgp4_sif.cpp).
    void installSif(bozo::port::Registry &registry);
    // The game's movies, skipped until they play natively (runtime/mgp4_movie.cpp).
    void installMovies(bozo::port::Registry &registry);
    // The port's save-state section: the IOP modules' host.
    void installState(bozo::state::Sections &sections);
} // namespace mgp4
