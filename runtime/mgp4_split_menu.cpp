// "2 + AI", "3 + AI" and "4 + AI", the rows added to the game's own Players list (Multiplayer, Split Screen - VS: 2, 3,
// 4): the same races with a full grid of AI riders (runtime/mgp4_split_grid.cpp).
//
// The menus are one movie ("mainmenu": sprites, frames, scripts, texts), whose tables hold offsets from its start. As
// the menu hands it to the player (0x1a06c8), the Players window (sprite 0xe5a) is given three more rows: its frames'
// lists, its cursor's and its scripts are copied from the movie with the rows' own entries, and the tables that need
// more entries are copied with them. The copies stay in the 512 KB below 1 MB, which the game never uses (the
// kernel's, on the console). A movie that is not the one expected is left alone.
//
// The window speaks to the game in one value, 210, the number of players: the rows write 5 to 7, kept as 2 to 4 and a
// flag beside the copies (so that a save state holds it), and the window alone reads 5 to 7 back.
// docs/RECOMP_NOTES.md has the movie's format.
#include "mgp4_port.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace mgp4
{
    namespace
    {
        constexpr uint32_t kArea = 0x80000, kAreaEnd = 0x100000; // the copies; its first word is the choice
        constexpr uint32_t kPlayers = 210;                       // the menu's value: the number of players
        constexpr uint32_t kPlayersRow = 0x5210;                 // the same, as the window alone asks for it
        constexpr uint32_t kRows = 3;                            // the new rows: 2, 3 and 4 players with AI riders
        constexpr uint32_t kRowValue = 3;                        // what they add to the number of players
        constexpr uint32_t kTextId = 99999001;                   // the first one's text: numbers the game's lists have not
        constexpr std::array<const char *, kRows> kTextKeys = {"TEXT099999001", "TEXT099999002", "TEXT099999003"};
        constexpr uint32_t kTexts = kArea + 16, kTextRoom = 32;  // their texts, once asked for
        constexpr uint32_t kCopies = kArea + 128;

        // The movie's header: each table's offset and count.
        constexpr uint32_t kMatrices = 0x34, kMatrixCount = 0x38, kChars = 0x5c, kCharCount = 0x60;
        constexpr uint32_t kKeyCount = 0x90, kKeys = 0x94;
        // Its entries used here.
        constexpr uint32_t kWindow = 0xe5a, kCursor = 0xe51, kLabel = 0xe56, kLabelText = 0xa07, kBoxes = 0x1b6;
        constexpr std::array<uint32_t, kRows> kIcons = {0xe52, 0xe57, 0xe58};
        constexpr uint32_t kPanelMatrix = 0x926, kLastRowMatrix = 0x925, kLastIconMatrix = 815, kLastLabelMatrix = 1013;
        constexpr uint32_t kNewMatrices = kRows * 3 + 1;
        // Instance names free in this window, Check01 to 06 (labels, then icons), and the same as the scripts have them.
        constexpr uint32_t kName = 37, kString = 101;
        constexpr std::array<uint32_t, kRows> kPersons = {662, 663, 664}, kPersonIcons = {859, 860, 861};

        // The movie, by offsets from its start; the copies are below it, so their offsets wrap around.
        struct Movie
        {
            uint8_t *ram;
            uint32_t base, next;

            uint8_t *at(uint32_t offset) const { return ram + ((base + offset) & 0x1ffffffu); }
            uint32_t rd(uint32_t offset) const
            {
                uint32_t v;
                std::memcpy(&v, at(offset), 4);
                return v;
            }
            void wr(uint32_t offset, uint32_t v) const { std::memcpy(at(offset), &v, 4); }
            uint32_t add(const void *data, size_t bytes, uint32_t align = 4)
            {
                next = (next + align - 1) & ~(align - 1);
                std::memcpy(ram + next, data, bytes);
                const uint32_t offset = next - base;
                next += static_cast<uint32_t>(bytes);
                return offset;
            }
            uint32_t add(const std::vector<uint32_t> &words) { return add(words.data(), words.size() * 4); }
            // A table copied with one or more entries behind it, the header told.
            uint32_t grow(uint32_t header, uint32_t countAt, uint32_t entry, const void *more, uint32_t entries, uint32_t align)
            {
                const uint32_t count = rd(countAt), bytes = count * entry;
                std::vector<uint8_t> table(bytes + entries * entry);
                std::memcpy(table.data(), at(rd(header)), bytes);
                std::memcpy(table.data() + bytes, more, entries * entry);
                wr(header, add(table.data(), table.size(), align));
                wr(countAt, count + entries);
                return count; // the first new entry
            }
            uint32_t character(uint32_t id) const { return rd(rd(kChars) + id * 8 + 4); }
        };

        // A script: bytes copied from the movie's, with some values changed.
        struct Script
        {
            const Movie &movie;
            std::vector<uint8_t> bytes;

            size_t copy(uint32_t from, uint32_t to)
            {
                const size_t start = bytes.size();
                bytes.insert(bytes.end(), movie.at(from), movie.at(to));
                return start;
            }
            // A pushed value (type 0: a string, 7: an integer), from `start` on: every one, or none is an error.
            bool value(size_t start, uint8_t type, uint32_t from, uint32_t to)
            {
                std::array<uint8_t, 5> a{type}, b{type};
                std::memcpy(a.data() + 1, &from, 4);
                std::memcpy(b.data() + 1, &to, 4);
                bool found = false;
                for (size_t i = start; i + a.size() <= bytes.size(); ++i)
                    if (std::memcmp(bytes.data() + i, a.data(), a.size()) == 0)
                    {
                        std::memcpy(bytes.data() + i, b.data(), b.size());
                        found = true;
                    }
                return found;
            }
            // A 16-bit field (a jump's distance, a function's size) made longer.
            void longer(size_t at, int by)
            {
                int16_t v;
                std::memcpy(&v, bytes.data() + at, 2);
                v = static_cast<int16_t>(v + by);
                std::memcpy(bytes.data() + at, &v, 2);
            }
        };

        constexpr uint8_t kText = 0, kInteger = 7;

        // The window's script: SetButton (the choice within the list, the cursor and the icons by it) and the values the
        // window opens with. Three more choices in each.
        bool windowScript(Movie &m, uint32_t &offset)
        {
            constexpr int kOff = 0x1d, kTest = 0xe, kCase = 0x20, kMore = kRows, kCases = 0x560af - 0x5604c;
            Script s{m, {}};
            bool ok = true;
            size_t at = s.copy(0x55f24, 0x55fe2);                      // the function, the wrap, the icons OFF
            s.longer(at + 7, kMore * (kOff + kTest + kCase));
            ok &= s.value(at + (0x55f53 - 0x55f24), kInteger, 2, 2 + kRows); // before the first: the last; after the last
            for (uint32_t i = 0; i < kRows; ++i)
                ok &= s.value(s.copy(0x55fc5, 0x55fe2), kText, kPersonIcons[2], kString + kRows + i);
            at = s.copy(0x55fe2, 0x5604c);                             // the cursor, and which icon
            for (const uint32_t jump : {0x5602du, 0x5603bu, 0x56049u})
                s.longer(at + (jump - 0x55fe2) + 1, kMore * kTest);
            for (int i = 0; i < kMore; ++i)
            {
                at = s.copy(0x5603e, 0x5604c);
                ok &= s.value(at, kInteger, 2, 3 + static_cast<uint32_t>(i));
                const int16_t toCase = static_cast<int16_t>((kMore - 1 - i) * kTest + kCases + i * kCase);
                std::memcpy(s.bytes.data() + at + 0xc, &toCase, 2);
            }
            at = s.copy(0x5604c, 0x560af);
            for (const uint32_t jump : {0x5604cu, 0x5606cu, 0x5608cu, 0x560acu})
                s.longer(at + (jump - 0x5604c) + 1, kMore * kCase);
            for (int i = 0; i < kMore; ++i)
            {
                at = s.copy(0x5608f, 0x560af);
                ok &= s.value(at, kText, kPersonIcons[2], kString + kRows + static_cast<uint32_t>(i));
                s.longer(at + (0x560ac - 0x5608f) + 1, (kMore - 1 - i) * kCase);
            }
            at = s.copy(0x560af, 0x5618d);                             // the values
            ok &= s.value(at, kInteger, kPlayers, kPlayersRow);
            for (uint32_t i = 0; i < kRows; ++i)
                ok &= s.value(s.copy(0x56176, 0x5618d), kInteger, 2, 3 + i);
            s.copy(0x5618d, 0x561a0);
            offset = m.add(s.bytes.data(), s.bytes.size());
            return ok;
        }

        // The controllers' script, run at each frame: the rows of players without one are dimmed, and refused. Each new
        // row goes with the game's own of as many players.
        bool controllersScript(Movie &m, uint32_t &offset)
        {
            constexpr std::array<uint32_t, kRows + 1> kBlocks = {0x55d3c, 0x55dde, 0x55e80, 0x55f22}; // the game's rows
            Script s{m, {}};
            bool ok = true;
            s.copy(0x55bf0, 0x55f22);
            for (uint32_t i = 0; i < kRows; ++i)
            {
                s.copy(0x55bf0, 0x55c02); // the row's flag: the other's
                const std::array<uint8_t, 8> index = {0x32, 5, 0, kInteger, static_cast<uint8_t>(3 + i), 0, 0, 0};
                s.bytes.insert(s.bytes.end(), index.begin(), index.end());
                s.copy(kBlocks[i], kBlocks[i] + 0x1b);
                s.bytes.push_back(0x4d);
                const size_t at = s.copy(kBlocks[i], kBlocks[i + 1]);
                ok &= s.value(at, kText, kPersons[i], kString + i);
                ok &= s.value(at, kText, kPersonIcons[i], kString + kRows + i);
            }
            s.bytes.insert(s.bytes.end(), 4, 0);
            offset = m.add(s.bytes.data(), s.bytes.size());
            return ok;
        }

        bool expected(const Movie &m)
        {
            const auto text = [&m](uint32_t table, uint32_t i, const std::string &name)
            { return name == reinterpret_cast<const char *>(m.at(m.rd(table + i * 4))); };
            bool ok = std::memcmp(m.at(0), "SWG\0", 4) == 0 && std::memcmp(m.at(6), "swmainmenu", 10) == 0 &&
                      m.rd(kMatrices) == 0x1343c0 && m.rd(kMatrixCount) == 0xad8 && m.rd(kChars) == 0x12b6f0 &&
                      m.rd(kCharCount) == 0xf63 && m.rd(kKeys) == 0x170bec && m.rd(kKeyCount) == 0x68e &&
                      m.rd(m.character(kWindow) + 12) == 0x100700 && m.rd(m.character(kWindow) + 16) == 6 &&
                      m.rd(m.character(kCursor)) == 8 && m.rd(m.character(kCursor) + 12) == 0xffe68 &&
                      m.rd(m.character(kCursor) + 16) == 3 && m.rd(0x1001b8) == 6 && m.rd(0x1001bc) == 0x55f24 &&
                      m.rd(0xffdf8) == 4 && m.rd(0xffdf8 + 8) == kBoxes && m.rd(0xffff0) == 6 && m.rd(0xffff4) == 0x55bf0 &&
                      *m.at(0x55f24) == 0x5b && *m.at(0x561a0) == 0x32;
            for (uint32_t i = 0; ok && i < kRows * 2; ++i)
            {
                const std::string name = "Check0" + std::to_string(i + 1);
                ok = text(0x1735a0, kString + i, name) && text(0x172624, kName + i, name);
            }
            for (uint32_t i = 0; ok && i < kRows; ++i)
                ok = text(0x1735a0, kPersons[i], "Person" + std::to_string(i + 2)) &&
                     text(0x1735a0, kPersonIcons[i], "SplitVS_Person_" + std::to_string(i + 2));
            return ok;
        }

        void addRows(uint8_t *ram, uint32_t base)
        {
            Movie m{ram, base, kCopies};
            if (m.rd(kMatrixCount) == 0xad8 + kNewMatrices) // the same movie again, with its rows
                return;
            uint32_t window = 0, controllers = 0;
            if (!expected(m) || !windowScript(m, window) || !controllersScript(m, controllers))
            {
                std::fprintf(stderr, "[mgp4] the menu's movie is not the one expected: no rows with AI riders\n");
                return;
            }

            // The matrices: each row's cursor, label and icon, 32 below the one before; three more boxes, 96 below the
            // game's; the panel, three rows taller.
            std::vector<float> places;
            const auto below = [&](uint32_t matrix, float by)
            {
                std::array<float, 16> place;
                std::memcpy(place.data(), m.at(m.rd(kMatrices) + matrix * 64), 64);
                place[13] += by;
                places.insert(places.end(), place.begin(), place.end());
            };
            for (const uint32_t matrix : {kLastRowMatrix, kLastLabelMatrix, kLastIconMatrix})
                for (uint32_t i = 0; i < kRows; ++i)
                    below(matrix, 32.0f * static_cast<float>(i + 1));
            below(m.rd(0xffdf8 + 20), 96.0f);
            const uint32_t cursorMatrix = m.grow(kMatrices, kMatrixCount, 64, places.data(), kNewMatrices, 64);
            const uint32_t labelMatrix = cursorMatrix + kRows, iconMatrix = labelMatrix + kRows, boxesMatrix = iconMatrix + kRows;
            const uint32_t panel = m.rd(kMatrices) + kPanelMatrix * 64;
            std::array<float, 16> place;
            std::memcpy(place.data(), m.at(panel), 64);
            place[5] += 0.5f * kRows;
            place[13] += 16.0f * kRows;
            std::memcpy(m.at(panel), place.data(), 64);

            // The labels: each text's key, its text, its sprite.
            std::array<uint32_t, kRows> keys;
            for (uint32_t i = 0; i < kRows; ++i)
                keys[i] = m.add(kTextKeys[i], 16);
            const uint32_t key = m.grow(kKeys, kKeyCount, 4, keys.data(), kRows, 4);
            const uint32_t newChars = m.rd(kCharCount); // text, sprite, text, sprite...
            std::vector<uint32_t> chars;
            for (uint32_t i = 0; i < kRows; ++i)
            {
                std::array<uint32_t, 8> text;
                std::memcpy(text.data(), m.at(m.character(kLabelText)), 32);
                text[0] = key + i;
                std::array<uint32_t, 5> label;
                std::memcpy(label.data(), m.at(m.character(kLabel)), 20);
                std::array<uint32_t, 6> op;
                std::memcpy(op.data(), m.at(m.rd(label[3])), 24);
                op[2] = newChars + i * 2;
                label[3] = m.add({m.add(op.data(), 24), 1});
                chars.insert(chars.end(), {3, m.add(text.data(), 32), 5, m.add(label.data(), 20)});
            }
            m.grow(kChars, kCharCount, 8, chars.data(), kRows * 2, 4);

            // The cursor's frames, one for each row: the game's three with the new boxes behind its own (at a depth more),
            // then the third again, elsewhere.
            const uint32_t boxes = m.add({4, 8, kBoxes, 0xffffffffu, 0, boxesMatrix});
            std::vector<uint32_t> cursorFrames;
            for (uint32_t f = 0; f < 3 + kRows; ++f)
            {
                const uint32_t from = f == 0 ? 0xffde0 : f == 1 ? 0xffe18 : 0xffe40, own = f == 0 ? 12 : 8;
                std::vector<uint32_t> list(own);
                std::memcpy(list.data(), m.at(from), own * 4);
                if (f >= 3)
                    list[3] = cursorMatrix + f - 3;
                if (f == 0)
                    list.insert(list.end(), {4, 8, kBoxes, 0xffffffffu, 0, boxesMatrix});
                else
                    list.insert(list.end(), {0, boxes, boxes, boxes});
                list.insert(list.end(), {m.rd(from + own * 4), m.rd(from + own * 4 + 4)}); // its script
                cursorFrames.insert(cursorFrames.end(), {m.add(list), 4});
            }
            const uint32_t cursor = m.character(kCursor);
            m.wr(cursor, 9);
            m.wr(cursor + 12, m.add(cursorFrames));
            m.wr(cursor + 16, 3 + kRows);

            // The window's frames: each one's list with the labels and the icons, at depths of their own, each behind the
            // one before it (the lists being in the depths' order). The first frame places them, the others keep them.
            const uint32_t colour = 0xde;
            constexpr std::array<uint32_t, kRows * 2> kBehind = {32, 34, 36, 24, 26, 28}; // labels, then icons
            std::array<std::array<uint32_t, 7>, kRows * 2> mine;
            std::array<uint32_t, kRows * 2> ops;
            for (uint32_t i = 0; i < kRows * 2; ++i)
            {
                const uint32_t row = i % kRows;
                mine[i] = {5, kBehind[i] + 1, i < kRows ? newChars + row * 2 + 1 : kIcons[row], kName + i, 0,
                           (i < kRows ? labelMatrix : iconMatrix) + row, colour};
                ops[i] = m.add(mine[i].data(), 28);
            }
            const auto words = [](uint32_t type) { return type == 5 ? 7u : type == 4 ? 6u : type == 6 || type == 8 ? 2u : 4u; };
            std::vector<uint32_t> table;
            for (uint32_t f = 0; f < 6; ++f)
            {
                uint32_t from = m.rd(0x100700 + f * 8);
                const uint32_t count = m.rd(0x100700 + f * 8 + 4);
                std::vector<uint32_t> list;
                for (uint32_t n = 0; n < count; ++n)
                {
                    const uint32_t type = m.rd(from), placed = type == 0 ? m.rd(from + 4) : from;
                    for (uint32_t w = 0; w < words(type); ++w)
                        list.push_back(m.rd(from + w * 4));
                    if (type == 6 && list.back() == 0x55f24)
                        list.back() = window;
                    from += words(type) * 4;
                    const uint32_t depth = type == 6 || type == 8 ? 0 : m.rd(placed + 4);
                    for (uint32_t i = 0; i < kRows * 2; ++i)
                        if (depth == kBehind[i] && f == 0)
                            list.insert(list.end(), mine[i].begin(), mine[i].end());
                        else if (depth == kBehind[i])
                            list.insert(list.end(), {0, ops[i], ops[i], ops[i]});
                }
                table.push_back(m.add(list));
                table.push_back(count + kRows * 2);
            }
            m.wr(m.character(kWindow) + 12, m.add(table));
            m.wr(0xffff4, controllers);
            if (m.next > kAreaEnd)
                std::fprintf(stderr, "[mgp4] the menu's rows do not fit: %x\n", m.next);
        }

        bool g_rowAsks = false; // the window's own reading of the value, answered a few instructions later

        uint32_t choice(const uint8_t *ram)
        {
            uint32_t v;
            std::memcpy(&v, ram + kArea, 4);
            return v;
        }
    } // namespace

    bool splitGridChosen(const uint8_t *ram) { return choice(ram) == 1; }

    bool splitMenu(uint8_t *ram, R5900Context *ctx, uint32_t pc)
    {
        switch (pc)
        {
        // The main menu hands its movie (s7) to the player.
        case 0x1a06c8: // native site
            addRows(ram, ctx->r[23].uw[0]);
            return false;
        // The movie reads a value (0x1a57b0: a1 which).
        case 0x1a57b4: // native site
            g_rowAsks = ctx->r[5].uw[0] == kPlayersRow;
            if (g_rowAsks)
                ctx->r[5].ud[0] = kPlayers;
            return false;
        case 0x1a58b4: // native site: the number of players, t7 the menu's settings
        {
            uint32_t players;
            std::memcpy(&players, ram + ((ctx->r[15].uw[0] + 216) & 0x1ffffffu), 4);
            if (!g_rowAsks || players < 2 || players > 4 || !splitGridChosen(ram))
                return false;
            ctx->r[4].ud[0] = players + kRowValue;
            return true;
        }
        // And writes it (s3).
        case 0x1a8530: // native site
        {
            const uint32_t row = ctx->r[19].uw[0], chosen = row > 4 ? 1 : 0, players = row > 4 ? row - kRowValue : row;
            std::memcpy(ram + kArea, &chosen, 4);
            std::memcpy(ram + ((ctx->r[15].uw[0] + 216) & 0x1ffffffu), &players, 4);
            return true;
        }
        // A text (a1) the game's list has not: v0 its bytes, an empty one. The rows': "2 + AI" and so on in the font's own
        // numbers, behind the two that begin a menu text; AI as the language chosen has it.
        case 0x131c94: // native site
        {
            const uint32_t row = ctx->r[5].uw[0] - kTextId;
            if (row >= kRows)
                return false;
            constexpr uint16_t kA = 2, kI = 10, kK = 12;
            std::array<uint16_t, 9> text = {0, 0xfffc, static_cast<uint16_t>(0x38 + row), 1, 0x4a, 1, kA, kI, 0};
            switch (options::language())
            {
            case 1:
            case 3:
            case 4:
                text[6] = kI, text[7] = kA; // IA: French, Italian, Spanish
                break;
            case 2:
                text[6] = kK, text[7] = kI; // KI: German
                break;
            default:
                break;
            }
            std::memcpy(ram + kTexts + row * kTextRoom, text.data(), sizeof text);
            ctx->r[2].ud[0] = kTexts + row * kTextRoom;
            return true;
        }
        default:
            return false;
        }
    }
} // namespace mgp4
