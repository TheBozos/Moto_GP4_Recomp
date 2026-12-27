// A gamepad's analog triggers as the throttle and the brake (the window's builds only).
//
// The game's accelerator and brake are the pressures of two pad buttons (Cross and Square in its default layout), and
// it answers to part of their range, a thumb's on a DualShock 2: measured at Phakisa with MGP4_BOT_PRESSURE and
// MGP4_BOT_HOLD, the throttle moves the bike from about 26 and is full from 102 (0.4 of 255), the brake bites from
// about 45 and is full by 102. A trigger's whole travel is given that range (input::setTriggerCurve); keys and the
// pad's digital buttons keep the full pressure.
//
// Which buttons: the layout the player chose in the game. A controller object (0x4be478, 508 bytes a player) points at
// +504 to its map, signed bytes: +9 the accelerator and brake's mode (7: the raw pressure), +10 and +11 the pad data
// each reads (0x26ca98: from 20 on, the twelve pressures), +13 and +14 the same for the third control (L2).
#include "../mgp4_port.h"
#include "bozo/app/input_bindings.h"

#include <array>
#include <cstdio>
#include <cstring>

namespace mgp4
{
    namespace
    {
        constexpr uint32_t kControllers = 0x4be478, kControllerSize = 508, kMapAt = 504;
        constexpr uint32_t kRamSize = 32u << 20;
        constexpr int kPressureMode = 7, kFirstPressure = 20;
        constexpr float kStart = 0.05f; // of the travel: a released trigger's own play

        uint16_t pressureButton(int source)
        {
            return source >= kFirstPressure && source < kFirstPressure + 12
                       ? bozo::libs::kPadPressureOrder[source - kFirstPressure]
                       : uint16_t{0};
        }
    } // namespace

    void updateTriggers(const uint8_t *ram)
    {
        namespace input = bozo::app::input;
        struct Setup
        {
            uint16_t accelerate = 0, brake = 0, third = 0;
            int full = 0;
            bool operator==(const Setup &) const = default;
        };
        static std::array<Setup, 2> applied;
        for (int player = 0; player < 2; ++player)
        {
            uint32_t map = 0;
            std::memcpy(&map, ram + kControllers + kControllerSize * static_cast<uint32_t>(player) + kMapAt, 4);
            Setup setup;
            setup.full = options::triggerFull();
            if (map != 0 && map < kRamSize - 16)
            {
                const auto at = [&](uint32_t i) { return static_cast<int>(static_cast<int8_t>(ram[map + i])); };
                if (at(9) == kPressureMode)
                {
                    setup.accelerate = pressureButton(at(10));
                    setup.brake = pressureButton(at(11));
                }
                if (at(13) == kPressureMode)
                    setup.third = pressureButton(at(14));
            }
            if (setup == applied[static_cast<size_t>(player)])
                continue;
            applied[static_cast<size_t>(player)] = setup;
            const float to = static_cast<float>(setup.full) / 100.0f;
            input::clearTriggerCurves(player);
            input::setTriggerCurve(player, setup.third, {kStart, to, 1, 255});
            input::setTriggerCurve(player, setup.brake, {kStart, to, 44, 102});
            input::setTriggerCurve(player, setup.accelerate, {kStart, to, 26, 102});
            std::printf("[mgp4] triggers, player %d: accelerate %04x, brake %04x, third %04x, full at %d%%\n", player + 1,
                        setup.accelerate, setup.brake, setup.third, setup.full);
        }
    }
} // namespace mgp4
