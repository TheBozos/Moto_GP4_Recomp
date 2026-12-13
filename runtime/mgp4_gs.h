// MotoGP 4's GIF packets drawn natively (runtime/mgp4_gs.cpp): the game's display lists read as data, their
// primitives drawn by BozoEngine's renderer (docs/RECOMP_NOTES.md, "Drawing").
#pragma once
#include <cstdint>
#include <cstddef>

namespace bozo::state { class Archive; }

namespace mgp4::gs
{
    // A frame's drawing: begin, the packets in the order the GS takes them, end (publishes the frame).
    void beginFrame();
    // GIF packets (PATH3: the GIF channel's chain; PATH2: VIF1's DIRECT payloads): tags and their data.
    void packets(const uint8_t *data, size_t bytes);
    // Whether a movie played when the packets that follow were sent (its pictures are not the game's textures).
    void setMovie(bool playing);
    void endFrame();
    // The frame drawn so far published and the next begun (the game's field wait); packets begin a frame if none is.
    void nextFrame();
    // A PSMCT32 rectangle of the GS's memory as the reader holds it (the game's readbacks: sceGsExecStoreImage).
    void storeImage(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t *out);
    // MGP4_TRACE_GS=1: a line per frame (primitives, batches, textures decoded, uploads).
    void report(uint64_t frame);
    // The frames begun so far (the traces' clock).
    uint64_t frame();
    // A save state's part: the GS's memory and registers, the screens learnt. The texture cache is rebuilt on load.
    void serialize(bozo::state::Archive &a);
    // A reboot of the game (LoadExecPS2 of itself or of the network programs): the GS as at power-on.
    void reset();
}
