// AI riders in the split-screen VS races ("2 + AI", "3 + AI" and "4 + AI" in the game's Players list,
// mgp4_split_menu.cpp): a full grid of 21, as in the game's own 2-player Split Screen - Grand Prix.
//
// The game's VS races are made for their humans alone, each number of players a race of its own (kRaces), the same code
// written three times over: a site below often has a twin in the two others. The race loader (0x111ed8), the rider records, the physics and the drawing take any count up to 22 and a type for each rider; what the mode
// leaves out is added at the instructions below (native sites: `return false` lets the instruction run):
// - the list of AI riders, which the Grand Prix makes with 0x120358 from the season's tables, in the menu's settings;
// - the AI's racing line and pace on the track, a file of their own (CCarArcade<track>);
// - the race's own counts (all, humans, AI), written as 4, 4 and 0 by its set-up (0x209878 with four players);
// - the AI's set-up and its pace, which look at the race's mode (11: the Grand Prix) and read that race's own object:
//   answered from this one's (the leading human, the leading AI rider, the laps, the clock);
// - the standings, sorted by the game for its players: sorted here for all;
// - the HUD's places, one digit wide with 3 and 4 players: two;
// - the grid: the AI riders in front, the players behind them, as in the Grand Prix.
// docs/RECOMP_NOTES.md has the addresses' story.
#include "mgp4_port.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>

namespace mgp4
{
    namespace
    {
        constexpr int kRiders = 21, kMostPlayers = 4, kGrandPrix = 11;
        constexpr uint32_t kMode = 0x4bf250;       // the race's mode
        constexpr uint32_t kTrack = 0x352dc8;      // the track's index, a row of the AI riders' tables
        constexpr uint32_t kLoaded = 0x352ae8;     // the loader: the players at +744 (count, riders), the AI at +1164
        constexpr uint32_t kRace = 0x4bf21c;       // the live race + 16
        constexpr uint32_t kLapLength = 0x4bf298;
        // The game's race for 2, 3 and 4 players: its mode and, in its information (from the race), its laps, its clock and
        // each player's place, from 0. The loader's number for it is the players + 4.
        struct Race
        {
            uint32_t players, mode, info, laps, clock;
            std::array<uint32_t, kMostPlayers> placeAt;
        };
        constexpr std::array<Race, 3> kRaces = {{{2, 6, 0x438e0, 548, 560, {172, 472}},
                                                 {3, 9, 0x64d20, 692, 708, {172, 560, 608}},
                                                 {4, 10, 0x86160, 836, 856, {172, 648, 696, 744}}}};
        constexpr uint32_t kRecord = 704;          // a rider's record
        // The AI riders of each class by track, 21 a row (0x120358's).
        constexpr std::array<uint32_t, 3> kTables = {0x58a200, 0x58a890, 0x58af20};
        constexpr uint32_t kTracks = 40, kRow = 21, kListRoom = 20; // a row ends with a 0

        uint32_t rd(const uint8_t *ram, uint32_t a)
        {
            uint32_t v;
            std::memcpy(&v, ram + (a & 0x1fffffcu), 4);
            return v;
        }
        float rdf(const uint8_t *ram, uint32_t a)
        {
            float v;
            std::memcpy(&v, ram + (a & 0x1fffffcu), 4);
            return v;
        }
        void wr(uint8_t *ram, uint32_t a, uint32_t v) { std::memcpy(ram + (a & 0x1fffffcu), &v, 4); }
        void set(R5900Context *ctx, int reg, uint32_t v)
        {
            ctx->r[reg].ud[0] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(v)));
        }

        // The riders who finished, in order; 0 riders between races.
        struct Finished
        {
            uint32_t count = 0;
            std::array<uint32_t, kRiders> rider{};
        } g_finished;

        uint32_t riderClass(uint32_t rider) { return rider < 50 ? 0u : rider < 110 ? 1u : 2u; }

        // The race that is loading or running, when the players' menu made it; null: another kind of race.
        const Race *race(const uint8_t *ram)
        {
            const uint32_t players = rd(ram, kLoaded + 744);
            return players >= 2 && players <= kMostPlayers && rd(ram, kLoaded + 740) == players + 4 ? &kRaces[players - 2] : nullptr;
        }
        // Its AI riders; 0: the game's own race for its players alone.
        uint32_t aiRiders(const uint8_t *ram)
        {
            const Race *r = race(ram);
            const uint32_t n = r ? rd(ram, kLoaded + 1164) : 0;
            return r && n <= kRiders - r->players ? n : 0;
        }
        bool active(const uint8_t *ram) { return aiRiders(ram) != 0 && rd(ram, kMode) == race(ram)->mode; }
        uint32_t info(const uint8_t *ram) { return rd(ram, kRace) - 16 + race(ram)->info; }

        // The menu's settings hold the players: the AI riders follow them (count, then riders), none who is a player.
        void fillRiders(uint8_t *ram, uint32_t players)
        {
            const uint32_t list = players + 420, track = rd(ram, kTrack), humans = rd(ram, players);
            for (uint32_t i = 0; i < 43; ++i)
                wr(ram, list + i * 4, 0);
            if (!splitGridChosen(ram) || humans < 2 || humans > kMostPlayers || track >= kTracks)
                return;
            const uint32_t row = kTables[riderClass(rd(ram, players + 4))] + track * kRow * 4;
            uint32_t n = 0;
            for (uint32_t i = 0; i < kListRoom && n < kRiders - humans; ++i)
            {
                const uint32_t rider = rd(ram, row + i * 4);
                bool taken = false;
                for (uint32_t p = 0; p < humans; ++p)
                    taken = taken || rd(ram, players + 4 + p * 4) == rider;
                if (!taken)
                    wr(ram, list + 4 + 4 * n++, rider);
            }
            wr(ram, list, n);
        }

        bool named(const uint8_t *ram, uint32_t text, const char *name, const char *rest = "")
        {
            const char *t = reinterpret_cast<const char *>(ram + (text & 0x1ffffffu));
            const size_t n = std::strlen(name);
            return std::strncmp(t, name, n) == 0 && std::strcmp(t + n, rest) == 0;
        }

        // The address of an entry of a loaded group (the game's 0x1060f8 then 0x107fb8); 0: not loaded.
        uint32_t loadedEntry(const uint8_t *ram, const char *group, const char *track, const char *entry)
        {
            constexpr uint32_t kSlots = kLoaded + 1408, kGroups = 0x3fdfc0, kEntries = 0x40b128;
            for (uint32_t i = 0; i < 512; ++i)
            {
                const uint32_t slot = kSlots + i * 1048, g = rd(ram, slot);
                if (g == 0xffffffffu || !named(ram, rd(ram, kGroups + g * 36), group, track))
                    continue;
                int16_t range[2];
                std::memcpy(range, ram + kGroups + g * 36 + 10, 4);
                for (int32_t e = range[0]; e < range[1]; ++e)
                    if (named(ram, rd(ram, kEntries + static_cast<uint32_t>(e) * 24), entry))
                        return rd(ram, slot + 12 + 4 * static_cast<uint32_t>(e - range[0]));
            }
            return 0;
        }

        // The AI's racing line on this track, its pace and its settings, as the Grand Prix's set-up reads them
        // (0x20f1fc to 0x20f2b8, and 0x1b86c0).
        void readLines(uint8_t *ram)
        {
            constexpr std::array<const char *, 3> kClass = {"Moto", "250", "125"};
            constexpr std::array<const char *, 4> kPace = {"MotoGP", "GP250", "GP125", "Legend"};
            const uint32_t names = 0x569f58, track = rd(ram, 0x4bf248);
            const std::string c = kClass[riderClass(rd(ram, kLoaded + 748))];
            const char *course = track < 60 ? reinterpret_cast<const char *>(ram + (rd(ram, names + track * 4) & 0x1ffffffu)) : "";
            const auto line = [&](const std::string &entry) { return loadedEntry(ram, "CCarArcade", course, entry.c_str()); };
            wr(ram, 0x4bf238, loadedEntry(ram, "CourseCommon", "", ("ComCar" + c).c_str()));
            wr(ram, 0x4bf23c, line("ComCarLine" + c));
            wr(ram, 0x4bf240, line("ComCarCurv" + c));
            for (uint32_t i = 0; i < 4; ++i)
            {
                wr(ram, 0x4e3f58 + i * 4, line(std::string("ComCarPace") + kPace[i]));
                wr(ram, 0x4e3f68 + i * 4, line(std::string("ComCarRubber") + kPace[i]));
            }
            wr(ram, 0x4e3f50, 0);
            if (rd(ram, 0x4bf238) == 0 || rd(ram, 0x4bf23c) == 0 || rd(ram, 0x4bf240) == 0)
                std::fprintf(stderr, "[mgp4] split grid: no racing line for the AI riders (track %u)\n", track);
        }

        struct Standings
        {
            uint32_t count = 0;
            std::array<uint32_t, kRiders> record{}; // first to last
        };

        // Every rider's record, first to last: those who finished in their order, then by laps and distance.
        Standings standings(const uint8_t *ram)
        {
            const uint32_t race = rd(ram, kRace) - 16, records = rd(ram, race + 64);
            const uint32_t count = std::min<uint32_t>(rd(ram, race + 36), kRiders);
            const float lap = rdf(ram, kLapLength);
            std::array<float, kRiders> key{};
            std::array<uint32_t, kRiders> order{};
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint32_t r = records + i * kRecord;
                key[i] = static_cast<float>(static_cast<int32_t>(rd(ram, r + 404))) * lap + rdf(ram, r + 356);
                order[i] = i;
            }
            for (uint32_t i = 0; i < std::min(g_finished.count, count); ++i)
                if (g_finished.rider[i] < count)
                    key[g_finished.rider[i]] = 1e12f * static_cast<float>(kRiders - i);
            std::stable_sort(order.begin(), order.begin() + count, [&](uint32_t a, uint32_t b) { return key[a] > key[b]; });
            Standings s;
            s.count = count;
            for (uint32_t i = 0; i < count; ++i)
                s.record[i] = records + order[i] * kRecord;
            return s;
        }

        // The best-placed rider of a type (1: a player, 2: AI).
        uint32_t leading(const uint8_t *ram, uint32_t type)
        {
            const Standings s = standings(ram);
            for (uint32_t i = 0; i < s.count; ++i)
                if (rd(ram, s.record[i]) == type)
                    return s.record[i];
            return rd(ram, rd(ram, kRace) - 16 + 64);
        }

        // The 3 and 4-player HUD's panel of places (SwgPosition, a word and one digit for each player): from 10th on the
        // digit's sprite is drawn twice, the tens where it was, the units and the word to their right. The sprite is as
        // the game left it once the panel is drawn.
        constexpr uint32_t kPlaces = 0x4fcf90; // the panel: its sprites at +4, each player's first at +68
        constexpr float kDigit = 17.0f;        // from a digit to the next
        struct Digits
        {
            bool saved = false, tens = false;
            std::array<uint8_t, 96> sprite{};
        } g_digits;

        // The player's place (from 1) whose sprite this is, 0 if it is not one of the panel's.
        uint32_t placeOf(const uint8_t *ram, uint32_t panel, uint32_t index)
        {
            if (panel != kPlaces + 4 || !active(ram))
                return 0;
            const Race &r = *race(ram);
            for (uint32_t i = 0; r.players > 2 && i < r.players; ++i)
                if (rd(ram, kPlaces + 68 + i * 4) == (index & ~1u))
                    return rd(ram, info(ram) + r.placeAt[i]) + 1;
            return 0;
        }

        void shift(uint8_t *ram, uint32_t sprite, float by)
        {
            for (uint32_t i = 0; i < 8; ++i)
            {
                const float x = rdf(ram, sprite + i * 4) + by;
                std::memcpy(ram + ((sprite + i * 4) & 0x1fffffcu), &x, 4);
            }
        }

        // Before a sprite of a panel is drawn (0x130eb4).
        void beforeSprite(uint8_t *ram, uint32_t panel, uint32_t index, uint32_t sprite)
        {
            const uint32_t place = placeOf(ram, panel, index);
            if (place < 10 || g_digits.saved)
                return;
            std::memcpy(g_digits.sprite.data(), ram + (sprite & 0x1fffffcu), g_digits.sprite.size());
            g_digits.saved = true;
            g_digits.tens = false;
            shift(ram, sprite, kDigit);
        }

        // After it (0x130ecc): true to draw the same sprite again, now the tens.
        bool afterSprite(uint8_t *ram, uint32_t panel, uint32_t index, uint32_t sprite)
        {
            if (!g_digits.saved)
                return false;
            std::memcpy(ram + (sprite & 0x1fffffcu), g_digits.sprite.data(), g_digits.sprite.size());
            if ((index & 1u) != 0 && !g_digits.tens)
            {
                // The game's own way to a digit's picture (0x12f6d0), 144 the first.
                const uint32_t frame = rd(ram, panel + 44) + (144 + placeOf(ram, panel, index) / 10 % 10) * 16;
                constexpr std::array<uint32_t, 8> corner = {0, 8, 8, 0, 4, 4, 12, 12};
                for (uint32_t i = 0; i < corner.size(); ++i)
                    wr(ram, sprite + 64 + i * 4, rd(ram, frame + corner[i]));
                g_digits.tens = true;
                return true;
            }
            g_digits.saved = false;
            return false;
        }

        // After the game's own sort of its players: each one's place among all, and each AI rider's.
        void place(uint8_t *ram)
        {
            const Race &r = *race(ram);
            const uint32_t live = rd(ram, kRace) - 16, records = rd(ram, live + 64);
            const uint32_t count = std::min<uint32_t>(rd(ram, live + 36), kRiders), laps = rd(ram, info(ram) + r.laps);
            for (uint32_t i = 0; i < count; ++i)
            {
                const auto end = g_finished.rider.begin() + g_finished.count;
                if (static_cast<int32_t>(rd(ram, records + i * kRecord + 404)) >= static_cast<int32_t>(laps) && laps != 0 &&
                    g_finished.count < kRiders && std::find(g_finished.rider.begin(), end, i) == end)
                    g_finished.rider[g_finished.count++] = i;
            }
            const Standings s = standings(ram);
            for (uint32_t i = 0; i < s.count; ++i)
            {
                const uint32_t rider = (s.record[i] - records) / kRecord;
                if (rider < r.players)
                    wr(ram, info(ram) + r.placeAt[rider], i);
                else
                    wr(ram, rd(ram, s.record[i] + 28) + 272, i);
            }
        }

        // The results' WIN! and the places after it: a player's place (from 0) among the players, from the race's
        // information.
        bool result(const uint8_t *ram, R5900Context *ctx, int reg, uint32_t player, uint32_t from)
        {
            if (aiRiders(ram) == 0)
                return false;
            const Race &r = *race(ram);
            const uint32_t own = rd(ram, from + r.placeAt[player]);
            uint32_t ahead = 0;
            for (uint32_t i = 0; i < r.players; ++i)
                ahead += rd(ram, from + r.placeAt[i]) < own;
            set(ctx, reg, ahead);
            return true;
        }

        // The set-up's counts, in the race: all the riders, then the AI's.
        bool setUp(uint8_t *ram, uint32_t live, bool all)
        {
            if (all)
                g_finished = {};
            const uint32_t n = aiRiders(ram);
            if (n != 0)
                wr(ram, live + (all ? 36 : 44), all ? race(ram)->players + n : n);
            return n != 0;
        }

        bool instruction(uint8_t *ram, R5900Context *ctx, Runtime *, uint32_t pc)
        {
            switch (pc)
            {
            // The menu starts a race for 2, 3 or 4 players (0x195378): s0 + 660 their settings, copied to the loader next.
            case 0x1953e8: // native site
            case 0x195498: // native site
            case 0x195450: // native site
                fillRiders(ram, ctx->r[16].uw[0] + 660);
                return false;
            // The race's set-up, 2, 3 and 4 players: how many riders, how many of them AI.
            case 0x21fc54: // native site
            case 0x21fc5c: // native site
                return setUp(ram, ctx->r[20].uw[0], pc == 0x21fc54);
            case 0x205248: // native site
            case 0x20524c: // native site
                return setUp(ram, ctx->r[23].uw[0], pc == 0x205248);
            case 0x209974: // native site
            case 0x209980: // native site
                return setUp(ram, ctx->r[30].uw[0], pc == 0x209974);
            // The panel's drawing (0x130e50), a sprite at a time: s0 the sprite, s1 its number, s2 the panel.
            case 0x130eb4: // native site
                beforeSprite(ram, ctx->r[18].uw[0], ctx->r[17].uw[0], ctx->r[16].uw[0]);
                return false;
            case 0x130ecc: // native site
                if (!afterSprite(ram, ctx->r[18].uw[0], ctx->r[17].uw[0], ctx->r[16].uw[0]))
                    return false;
                set(ctx, 16, ctx->r[16].uw[0] - 140); // the loop goes on to the next: this one
                return true;
            // The loader brings the AI's racing line (CCarArcade<track>) for a Grand Prix (9), not for a VS (6 to 8).
            case 0x10448c: // native site
                if (aiRiders(ram) == 0)
                    return false;
                set(ctx, 12, 9);
                return true;
            // With 3 and 4 players the bikes' drawing has a list of its own, 200 KB (0x1eaaf0). Three views of 21 bikes
            // wrote past it, over the riders' movements (206 KB at most over the 17 tracks): 320.
            case 0x1eab00: // native site
                if (aiRiders(ram) == 0)
                    return false;
                set(ctx, 5, 0x50000);
                return true;
            // The race's set-up: the line, read where the Grand Prix's does.
            case 0x21fdb4: // native site
            case 0x205478: // native site
            case 0x209c74: // native site
                if (aiRiders(ram) != 0)
                    readLines(ram);
                return false;
            // A player's place on the grid (0x13c350): behind the AI riders, as in the Grand Prix.
            case 0x13c7f4: // native site
            case 0x13c974: // native site
            case 0x13cac0: // native site
                if (!active(ram))
                    return false;
                set(ctx, 5, aiRiders(ram) + rd(ram, ctx->r[20].uw[0] + 4));
                return true;
            // An AI rider's number among them (its place in the list and on the grid): the record's, less the players.
            case 0x13d294: // native site
                if (!active(ram))
                    return false;
                set(ctx, 15, ctx->r[15].uw[0] - race(ram)->players);
                return true;
            // The AI's level, kind and class (0x13d868), nought for a race without AI: the Grand Prix's own defaults.
            case 0x13d990: // native site
                if (!active(ram))
                    return false;
                wr(ram, 0x4bf224, 1);
                return true;
            case 0x13d99c: // native site
                if (!active(ram))
                    return false;
                wr(ram, 0x4bf228, riderClass(rd(ram, kLoaded + 748)));
                return true;
            // The AI's code asks the mode (lw rt, 0x4bf250): the Grand Prix's.
            case 0x13d138: // native site
            case 0x13ded4: // native site
            case 0x13e128: // native site
            case 0x13e180: // native site
            case 0x13e228: // native site
            case 0x13faa0: // native site
            case 0x13fcc8: // native site
            case 0x13fcfc: // native site
            case 0x13fd3c: // native site
            case 0x13fd8c: // native site
            case 0x13fe54: // native site
            case 0x13feec: // native site
            case 0x13ffbc: // native site
            case 0x140070: // native site
            case 0x140104: // native site
            case 0x1401c8: // native site
            case 0x1404f4: // native site
            case 0x1405a8: // native site
            case 0x141704: // native site
            case 0x141bbc: // native site
            case 0x141bfc: // native site
                if (!active(ram))
                    return false;
                set(ctx, static_cast<int>(rd(ram, pc) >> 16 & 31), kGrandPrix);
                return true;
            // ...and reads the Grand Prix's race object: the settings (their AI riders).
            case 0x13df18: // native site
                if (!active(ram))
                    return false;
                set(ctx, 12, rd(ram, info(ram) + 44));
                return true;
            // The places of its two players, the first then taken: here the best-placed of them all.
            case 0x13fd1c: // native site
            case 0x13fd20: // native site
                if (!active(ram))
                    return false;
                set(ctx, pc == 0x13fd1c ? 13 : 15, pc == 0x13fd1c ? 1 : 0);
                return true;
            case 0x13fd2c: // native site
                if (!active(ram))
                    return false;
                set(ctx, 15, leading(ram, 1));
                return true;
            // The best-placed AI rider.
            case 0x141648: // native site
                if (!active(ram))
                    return false;
                set(ctx, 13, leading(ram, 2));
                return true;
            // The race's laps (0x14152c, into a float register) and its clock.
            case 0x14152c: // native site
                if (!active(ram))
                    return false;
                std::memcpy(&ctx->f[0], ram + ((info(ram) + race(ram)->laps) & 0x1fffffcu), 4);
                return true;
            case 0x1403f8: // native site
            case 0x141c80: // native site
                if (!active(ram))
                    return false;
                set(ctx, pc == 0x1403f8 ? 2 : 15, rd(ram, info(ram) + race(ram)->clock));
                return true;
            // With 2 players the information (0x221a70) sorts as many as the race's count at [+152] says: t3 the players'
            // own, 4 bytes on, until they are sorted.
            case 0x221e48: // native site
            case 0x221ecc: // native site
            case 0x221ed0: // native site: s1, s4 and s4 the information, t7 the count
                if (!active(ram))
                    return false;
                set(ctx, 11, rd(ram, ctx->r[pc == 0x221e48 ? 17 : 20].uw[0] + 152) + 4);
                if (pc == 0x221ed0)
                    set(ctx, 15, rd(ram, ctx->r[11].uw[0]));
                return true;
            case 0x22208c: // native site
                if (active(ram))
                {
                    set(ctx, 11, rd(ram, ctx->r[17].uw[0] + 152));
                    place(ram);
                }
                return false;
            // The 2-player race keeps the first player's place as the race ends: 0, the replay is theirs (the bike it
            // follows, the controller that quits it), or else the second's. The place is among the two.
            case 0x2220f8: // native site
            case 0x22216c: // native site: t0, s1 the information
                if (active(ram))
                    result(ram, ctx, 8, 0, ctx->r[17].uw[0]);
                return false;
            case 0x222bbc: // native site: t5, a0 the information
                return active(ram) && result(ram, ctx, 13, 0, ctx->r[4].uw[0]);
            case 0x222c94: // native site: t7
                return active(ram) && result(ram, ctx, 15, 0, ctx->r[4].uw[0]);
            // The race's information, each frame, once its players are sorted, and once more when the race is over.
            case 0x2084a0: // native site
            case 0x20d874: // native site
            case 0x222bb0: // native site
            case 0x209330: // native site
            case 0x20ea40: // native site
                if (active(ram))
                    place(ram);
                return false;
            // That last sort: a0 the information.
            case 0x2229ac: // native site
            case 0x20912c: // native site
            case 0x20e83c: // native site: how many to sort, the race's players (+40), not all its riders (+36)
                if (!active(ram))
                    return false;
                set(ctx, 13, rd(ram, ctx->r[4].uw[0] + 152) + 4);
                return true;
            // The results (0x247190, 0x2472b8 and 0x247440): the win is counted for the first of the players.
            case 0x2471d4: // native site
                return result(ram, ctx, 15, 0, ctx->r[5].uw[0]);
            case 0x2471dc: // native site
                return result(ram, ctx, 12, 1, ctx->r[5].uw[0]);
            case 0x247318: // native site
                return result(ram, ctx, 14, 0, ctx->r[16].uw[0]);
            case 0x247324: // native site
                return result(ram, ctx, 15, 1, ctx->r[16].uw[0]);
            case 0x247330: // native site
                return result(ram, ctx, 12, 2, ctx->r[16].uw[0]);
            case 0x2474a0: // native site
                return result(ram, ctx, 15, 0, ctx->r[16].uw[0]);
            case 0x2474b0: // native site
                return result(ram, ctx, 15, 1, ctx->r[16].uw[0]);
            case 0x2474b8: // native site
                return result(ram, ctx, 14, 2, ctx->r[16].uw[0]);
            case 0x2474c4: // native site
                return result(ram, ctx, 12, 3, ctx->r[16].uw[0]);
            default:
                return splitMenu(ram, ctx, pc);
            }
        }
    } // namespace

    void installSplitGrid(bozo::port::Registry &registry)
    {
        g_finished = {};
        registry.nativeSites(instruction);
    }

    void serializeSplitGrid(bozo::state::Archive &a)
    {
        a.raw(&g_finished.count, sizeof g_finished.count);
        a.raw(g_finished.rider.data(), sizeof g_finished.rider);
        g_finished.count = std::min<uint32_t>(g_finished.count, kRiders);
    }
} // namespace mgp4
