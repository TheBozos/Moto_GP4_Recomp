// The route bot's two halves in the runner (docs/RECOMP_NOTES.md, "Route bot"):
// - MGP4_TRACE_STATE=FILE: one line per frame of the race state (the player's position and speed, a rider's
//   position, a hash of the riders' array), so a run can be compared with the last good one
//   (tools/mgp4_route_compare.py) and a CPU rider's line recorded (tools/mgp4_route_line.py).
// - MGP4_BOT=LINE (MGP4_BOT_FROM=frame): from that frame the player's Cross and left stick come from an autopilot that
//   follows LINE (a CPU rider's line, "x z speed" a point) by pure pursuit; the pad script's other buttons pass.
//   MGP4_BOT_PRESSURE=0..255: how hard Cross is held when it is (255), to measure the game's analog throttle.
//   MGP4_BOT_HOLD=<0-11>=<0-255>@<from>-<to>: in those frames no Cross or Square, and that byte of the pad's twelve
//   pressures alone at that value (7 Square, 8 L1, then as kPadPressureOrder), to measure the brakes.
// Both read the game's rider array: 21 riders of 0x7d0 bytes, the player first, each one's world position (x, y, z
// floats) at 0x4555e0 + 0x7d0 * n; the player's speed (km/h, float) at 0x687cc8.
#include "mgp4_port.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace mgp4
{
    namespace
    {
        constexpr uint32_t kRiders = 0x4555e0, kRiderSize = 0x7d0, kRiderCount = 21, kSpeed = 0x687cc8;

        float ramFloat(const uint8_t *ram, uint32_t at)
        {
            float v;
            std::memcpy(&v, ram + at, 4);
            return v;
        }

        struct Point
        {
            float x, z, v; // v: the CPU rider's speed there, world units a frame
        };

        class Bot final : public bozo::libs::PadInput
        {
        public:
            Bot(bozo::libs::PadInput *script, const uint8_t *ram, std::vector<Point> line, uint64_t from)
                : script_(script), ram_(ram), line_(std::move(line)), from_(from)
            {
                // Each point's speed limit from the line's bend there (the circle through the points 6 before and 6
                // after; the tightest within 3): kBend * sqrt(radius) km/h, between 15 and 260.
                if (const char *b = std::getenv("MGP4_BOT_BEND"))
                    kBend = static_cast<float>(std::atof(b));
                if (const char *b = std::getenv("MGP4_BOT_BRAKING"))
                    kBraking = static_cast<float>(std::atof(b));
                const size_t n = line_.size();
                std::vector<float> radius(n, 1e6f);
                for (size_t i = 0; i < n && n > 12; ++i)
                {
                    const Point &a = line_[(i + n - 6) % n], &b = line_[i], &c = line_[(i + 6) % n];
                    const float ab = std::hypot(b.x - a.x, b.z - a.z), bc = std::hypot(c.x - b.x, c.z - b.z),
                                ca = std::hypot(a.x - c.x, a.z - c.z);
                    const float twiceArea = std::fabs((b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x));
                    radius[i] = twiceArea > 1e-4f ? ab * bc * ca / (2.0f * twiceArea) : 1e6f;
                }
                bend_.assign(n, 0.0f);
                for (size_t i = 0; i < n; ++i)
                {
                    float r = 1e6f;
                    for (size_t k = 0; k < 7; ++k)
                        r = std::min(r, radius[(i + n + k - 3) % n]);
                    bend_[i] = std::clamp(kBend * std::sqrt(r), 15.0f, 260.0f);
                }
                log_ = std::getenv("MGP4_BOT_LOG") != nullptr;
                if (const char *h = std::getenv("MGP4_BOT_HOLD"))
                {
                    int byte = -1, value = 0;
                    unsigned at = 0, until = 0;
                    if (std::sscanf(h, "%d=%d@%u-%u", &byte, &value, &at, &until) == 4 && byte >= 0 && byte < 12)
                        holdByte_ = byte, holdValue_ = static_cast<uint8_t>(value), holdFrom_ = at, holdUntil_ = until;
                }
                if (const char *t = std::getenv("MGP4_BOT_PRESSURE"))
                    pressure_ = static_cast<uint8_t>(std::clamp(std::atoi(t), 0, 255));
                if (const char *s = std::getenv("MGP4_BOT_SIGN"))
                    sign_ = std::atof(s) < 0 ? -1.0f : 1.0f;
            }

            void read(uint32_t frame, int player, bozo::libs::PadInputState &out) override
            {
                if (script_)
                    script_->read(frame, player, out);
                if (player != 0 || frame < from_ || line_.size() < 8)
                    return;
                if (frame != lastFrame_)
                    steer(frame);
                out.buttons &= ~static_cast<uint16_t>(bozo::libs::kPadCross | bozo::libs::kPadSquare);
                out.pressure[6] = out.pressure[7] = 0; // (cross, square: kPadPressureOrder)
                if (throttle_)
                {
                    out.buttons |= bozo::libs::kPadCross;
                    out.pressure[6] = pressure_;
                }
                if (brake_)
                {
                    out.buttons |= bozo::libs::kPadSquare;
                    out.pressure[7] = 255;
                }
                out.lx = stick_;
                if (holdByte_ >= 0 && frame >= holdFrom_ && frame < holdUntil_)
                {
                    out.buttons &= ~static_cast<uint16_t>(bozo::libs::kPadCross | bozo::libs::kPadSquare);
                    out.pressure[6] = out.pressure[7] = 0;
                    out.pressure[static_cast<size_t>(holdByte_)] = holdValue_;
                }
            }
            void rumble(int player, bool small, uint8_t large) override
            {
                if (script_)
                    script_->rumble(player, small, large);
            }

        private:
            void steer(uint32_t frame)
            {
                lastFrame_ = frame;
                const float x = ramFloat(ram_, kRiders), z = ramFloat(ram_, kRiders + 8);
                const float dx = x - lastX_, dz = z - lastZ_;
                const float moved = std::hypot(dx, dz);
                const bool fresh = !started_ || moved > 30.0f; // the first frame, or the bike put back after a fall
                lastX_ = x;
                lastZ_ = z;
                started_ = true;
                const size_t n = line_.size();
                // The nearest point of the line: all of it at first, then a window ahead of the last.
                auto dist2 = [&](size_t i) { const float a = line_[i].x - x, b = line_[i].z - z; return a * a + b * b; };
                if (fresh)
                {
                    size_t best = 0;
                    for (size_t i = 1; i < n; ++i)
                        if (dist2(i) < dist2(best))
                            best = i;
                    index_ = best;
                }
                else
                {
                    // Off the line (run wide): a longer window, from a little behind (the hairpins put the line's
                    // other way back a few units off, so not the whole line).
                    const bool off = dist2(index_) > 12.0f * 12.0f;
                    const size_t back = off ? 40 : 0, span = off ? 400 : 120;
                    size_t best = index_;
                    for (size_t k = 0; k < span; ++k)
                    {
                        const size_t i = (index_ + n - back + k) % n;
                        if (dist2(i) < dist2(best))
                            best = i;
                    }
                    index_ = best;
                }
                const Point &here = line_[index_];
                // Heading: where the bike went since the last frame, or along the line when it barely moves.
                if (!fresh && moved > 0.02f)
                {
                    headX_ = dx / moved;
                    headZ_ = dz / moved;
                }
                else
                {
                    const Point &next = line_[(index_ + 4) % n];
                    const float l = std::hypot(next.x - here.x, next.z - here.z);
                    if (l > 0)
                    {
                        headX_ = (next.x - here.x) / l;
                        headZ_ = (next.z - here.z) / l;
                    }
                }
                const float speed = fresh ? 0.0f : moved; // units a frame (for the lookahead)
                // Pure pursuit: the point a lookahead distance along the line.
                const float look = 10.0f + 25.0f * speed;
                size_t target = index_;
                float along = 0;
                while (along < look && target - index_ < n)
                {
                    const Point &a = line_[target % n], &b = line_[(target + 1) % n];
                    along += std::hypot(b.x - a.x, b.z - a.z);
                    ++target;
                }
                const Point &t = line_[target % n];
                const float tx = t.x - x, tz = t.z - z;
                const float angle = std::atan2(headX_ * tz - headZ_ * tx, headX_ * tx + headZ_ * tz);
                const float push = std::clamp(sign_ * angle * 320.0f, -127.0f, 127.0f);
                stick_ = static_cast<uint8_t>(std::lround(128.0f + push));
                // Speed (the game's km/h): the line's limit at each point ahead (its bend), less what braking takes
                // to get there; the CPU riders' own speeds are not used (traffic slows them at the hairpins).
                const float kmh = ramFloat(ram_, kSpeed);
                float limit = 1e9f, ahead = 0;
                for (size_t k = 0; k < 200 && ahead < 160.0f; ++k)
                {
                    const size_t i = (index_ + k) % n;
                    limit = std::min(limit, bend_[i] + kBraking * ahead);
                    const Point &a = line_[i], &b = line_[(i + 1) % n];
                    ahead += std::hypot(b.x - a.x, b.z - a.z);
                }
                throttle_ = kmh < limit;
                brake_ = kmh > limit + 12.0f;
                if (log_ && frame % 25 == 0)
                    std::printf("[mgp4:bot] frame %u at %zu (%.1f, %.1f) speed %.3f kmh %.0f limit %.0f angle %.2f stick %u%s%s\n",
                                frame, index_, x, z, speed, kmh, limit, angle, stick_, throttle_ ? " throttle" : "",
                                brake_ ? " brake" : "");
            }

            bozo::libs::PadInput *script_;
            const uint8_t *ram_;
            float kBend = 10.0f, kBraking = 2.0f; // km/h per sqrt(unit); km/h per unit of braking
            std::vector<Point> line_;
            std::vector<float> bend_;
            uint64_t from_;
            uint32_t lastFrame_ = ~0u;
            uint8_t pressure_ = 255; // the throttle's (Cross's) pressure
            int holdByte_ = -1;      // MGP4_BOT_HOLD
            uint8_t holdValue_ = 0;
            uint32_t holdFrom_ = 0, holdUntil_ = 0;
            bool started_ = false, throttle_ = false, brake_ = false, log_ = false;
            float lastX_ = 0, lastZ_ = 0, headX_ = 1, headZ_ = 0, sign_ = 1;
            size_t index_ = 0;
            uint8_t stick_ = 0x80;
        };

        std::unique_ptr<Bot> g_bot;
        std::FILE *g_trace = nullptr;
        uint32_t g_traceRider = 1;
    } // namespace

    void installBot(bozo::libs::Libraries &libraries, const uint8_t *ram)
    {
        g_bot.reset();
        if (g_trace)
        {
            std::fclose(g_trace);
            g_trace = nullptr;
        }
        if (const char *path = std::getenv("MGP4_TRACE_STATE"))
        {
            g_trace = std::fopen(path, "w");
            if (const char *r = std::getenv("MGP4_TRACE_RIDER"))
                g_traceRider = static_cast<uint32_t>(std::strtoul(r, nullptr, 10)) % kRiderCount;
            if (g_trace)
                std::fprintf(g_trace, "# frame player_x player_y player_z speed_kmh rider%u_x rider%u_z riders_hash\n",
                             g_traceRider, g_traceRider);
        }
        const char *linePath = std::getenv("MGP4_BOT");
        if (!linePath)
            return;
        std::vector<Point> line;
        std::ifstream in(linePath);
        for (Point p{}; in >> p.x >> p.z >> p.v;)
            line.push_back(p);
        const char *from = std::getenv("MGP4_BOT_FROM");
        std::printf("[mgp4:bot] following %zu points from %s, from frame %s\n", line.size(), linePath, from ? from : "0");
        g_bot = std::make_unique<Bot>(libraries.pad.input, ram, std::move(line), from ? std::strtoull(from, nullptr, 10) : 0);
        libraries.pad.input = g_bot.get();
    }

    void traceState(uint64_t frame, const uint8_t *ram)
    {
        if (!g_trace)
            return;
        uint32_t hash = 2166136261u; // FNV-1a over the riders' array
        for (uint32_t k = 0; k < kRiderSize * kRiderCount; ++k)
            hash = (hash ^ ram[kRiders - 0x7d0 / 2 + k]) * 16777619u;
        const uint32_t r = kRiders + kRiderSize * g_traceRider;
        std::fprintf(g_trace, "%llu %.3f %.3f %.3f %.2f %.3f %.3f %08x\n", static_cast<unsigned long long>(frame),
                     ramFloat(ram, kRiders), ramFloat(ram, kRiders + 4), ramFloat(ram, kRiders + 8),
                     ramFloat(ram, kSpeed), ramFloat(ram, r), ramFloat(ram, r + 8), hash);
        if (frame % 600 == 0)
            std::fflush(g_trace);
    }
} // namespace mgp4
