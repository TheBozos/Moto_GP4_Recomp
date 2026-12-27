// "4 + AI", the row added to the game's own Players list (Multiplayer, Split Screen - VS: 2, 3, 4): the 4-player race
// with a full grid of AI riders (runtime/mgp4_split_grid.cpp).
//
// The menus are one movie ("mainmenu": sprites, frames, scripts, texts), whose tables hold offsets from its start. As
// the menu hands it to the player (0x1a06c8), the Players window (sprite 0xe5a) is given one more row: its frames'
// lists, its cursor's and its scripts are copied from the movie with the row's own entries, and the tables that need
// one more entry are copied with it. The copies stay in the 512 KB below 1 MB, which the game never uses (the
// kernel's, on the console). A movie that is not the one expected is left alone.
//
// The window speaks to the game in one value, 210, the number of players: the row writes 5, kept as 4 and a flag beside
// the copies (so that a save state holds it), and the window alone reads 5 back.
// docs/RECOMP_NOTES.md has the movie's format.
#include "mgp4_port.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <vector>

namespace mgp4
{
    namespace
    {
        constexpr uint32_t kArea = 0x80000, kAreaEnd = 0x100000; // the copies; its first word is the choice
        constexpr uint32_t kPlayers = 210;                       // the menu's value: the number of players
        constexpr uint32_t kPlayersRow = 0x5210;                 // the same, as the window alone asks for it
        constexpr uint32_t kTextId = 99999001;                   // the row's text: a number the game's lists have not
        constexpr const char *kTextKey = "TEXT099999001";

        // The movie's header: each table's offset and count.
        constexpr uint32_t kMatrices = 0x34, kMatrixCount = 0x38, kChars = 0x5c, kCharCount = 0x60;
        constexpr uint32_t kKeyCount = 0x90, kKeys = 0x94;
        // Its entries used here.
        constexpr uint32_t kWindow = 0xe5a, kCursor = 0xe51, kIcon = 0xe58, kLabel = 0xe56, kLabelText = 0xa07;
        constexpr uint32_t kPanelMatrix = 0x926, kLastRowMatrix = 0x925, kIconMatrix = 816, kLabelMatrix = 1014;
        constexpr uint32_t kBoxesOp = 0xffdf8, kThreeBoxes = 0x1b6, kFourBoxes = 0x182;
        constexpr uint32_t kNameSelect5 = 595, kNameSelect6 = 596;       // instance names, free in this window
        constexpr uint32_t kStringSelect5 = 798, kStringSelect6 = 799;   // the same names, as the scripts have them
        constexpr uint32_t kStringPerson4 = 664, kStringIcon4 = 861;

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

        constexpr uint8_t kString = 0, kInteger = 7;

        // The window's script: SetButton (the choice within the list, the cursor and the icons by it) and the values the
        // window opens with. A fourth choice in each.
        bool windowScript(Movie &m, uint32_t &offset)
        {
            constexpr int kOff = 0x1d, kTest = 0xe, kCase = 0x20;
            Script s{m, {}};
            bool ok = true;
            size_t at = s.copy(0x55f24, 0x55fe2);                      // the function, the wrap, the icons OFF
            s.longer(at + 7, kOff + kTest + kCase);
            ok &= s.value(at + (0x55f53 - 0x55f24), kInteger, 2, 3);   // before the first: the last; after the last
            at = s.copy(0x55fc5, 0x55fe2);
            ok &= s.value(at, kString, kStringIcon4, kStringSelect6);
            at = s.copy(0x55fe2, 0x5604c);                             // the cursor, and which icon
            for (const uint32_t jump : {0x5602du, 0x5603bu, 0x56049u})
                s.longer(at + (jump - 0x55fe2) + 1, kTest);
            at = s.copy(0x5603e, 0x5604c);
            ok &= s.value(at, kInteger, 2, 3);
            const int16_t toCase = 0x560af - 0x5604c;
            std::memcpy(s.bytes.data() + at + 0xc, &toCase, 2);
            at = s.copy(0x5604c, 0x560af);
            for (const uint32_t jump : {0x5604cu, 0x5606cu, 0x5608cu, 0x560acu})
                s.longer(at + (jump - 0x5604c) + 1, kCase);
            at = s.copy(0x5608f, 0x560af);
            ok &= s.value(at, kString, kStringIcon4, kStringSelect6);
            at = s.copy(0x560af, 0x5618d);                             // the values
            ok &= s.value(at, kInteger, kPlayers, kPlayersRow);
            at = s.copy(0x56176, 0x5618d);
            ok &= s.value(at, kInteger, 2, 3);
            s.copy(0x5618d, 0x561a0);
            offset = m.add(s.bytes.data(), s.bytes.size());
            return ok;
        }

        // The controllers' script, run at each frame: the rows of players without one are dimmed, and refused. The new
        // row goes with the row of four.
        bool controllersScript(Movie &m, uint32_t &offset)
        {
            Script s{m, {}};
            bool ok = true;
            s.copy(0x55bf0, 0x55f22);
            s.copy(0x55bf0, 0x55c02);
            const std::array<uint8_t, 8> three = {0x32, 5, 0, kInteger, 3, 0, 0, 0};
            s.bytes.insert(s.bytes.end(), three.begin(), three.end());
            s.copy(0x55e80, 0x55e9b);
            s.bytes.push_back(0x4d);
            const size_t at = s.copy(0x55e80, 0x55f22);
            ok &= s.value(at, kString, kStringPerson4, kStringSelect5);
            ok &= s.value(at, kString, kStringIcon4, kStringSelect6);
            s.bytes.insert(s.bytes.end(), 4, 0);
            offset = m.add(s.bytes.data(), s.bytes.size());
            return ok;
        }

        bool expected(const Movie &m)
        {
            const auto text = [&m](uint32_t table, uint32_t i, const char *name)
            { return std::strcmp(reinterpret_cast<const char *>(m.at(m.rd(table + i * 4))), name) == 0; };
            return std::memcmp(m.at(0), "SWG\0", 4) == 0 && std::memcmp(m.at(6), "swmainmenu", 10) == 0 &&
                   m.rd(kMatrices) == 0x1343c0 && m.rd(kMatrixCount) == 0xad8 && m.rd(kChars) == 0x12b6f0 &&
                   m.rd(kCharCount) == 0xf63 && m.rd(kKeys) == 0x170bec && m.rd(kKeyCount) == 0x68e &&
                   m.rd(m.character(kWindow) + 12) == 0x100700 && m.rd(m.character(kWindow) + 16) == 6 &&
                   m.rd(m.character(kCursor) + 12) == 0xffe68 && m.rd(m.character(kCursor) + 16) == 3 &&
                   m.rd(0x1001b8) == 6 && m.rd(0x1001bc) == 0x55f24 && m.rd(kBoxesOp) == 4 && m.rd(kBoxesOp + 8) == kThreeBoxes &&
                   m.rd(0xffff0) == 6 && m.rd(0xffff4) == 0x55bf0 &&
                   *m.at(0x55f24) == 0x5b && *m.at(0x561a0) == 0x32 && text(0x1735a0, kStringSelect5, "Select5") &&
                   text(0x1735a0, kStringSelect6, "Select6") && text(0x1735a0, kStringPerson4, "Person4") &&
                   text(0x1735a0, kStringIcon4, "SplitVS_Person_4") && text(0x172624, kNameSelect5, "Select5") &&
                   text(0x172624, kNameSelect6, "Select6");
        }

        void addRow(uint8_t *ram, uint32_t base)
        {
            Movie m{ram, base, kArea + 64};
            if (m.rd(kMatrixCount) == 0xada) // the same movie again, with its row
                return;
            uint32_t window = 0, controllers = 0;
            if (!expected(m) || !windowScript(m, window) || !controllersScript(m, controllers))
            {
                std::fprintf(stderr, "[mgp4] the menu's movie is not the one expected: no \"4 + AI\" row\n");
                return;
            }

            // The matrices: the cursor's fourth place, 32 below the third; the panel, a row taller.
            std::array<float, 16> place;
            std::memcpy(place.data(), m.at(m.rd(kMatrices) + kLastRowMatrix * 64), 64);
            place[13] += 32.0f;
            std::array<float, 32> places{};
            std::copy(place.begin(), place.end(), places.begin());
            places[16] = places[21] = places[26] = places[31] = 1.0f; // the boxes' own: 16 up
            places[29] = -16.0f;
            const uint32_t cursorMatrix = m.grow(kMatrices, kMatrixCount, 64, places.data(), 2, 64);
            const uint32_t boxesMatrix = cursorMatrix + 1;
            const uint32_t panel = m.rd(kMatrices) + kPanelMatrix * 64;
            std::memcpy(place.data(), m.at(panel), 64);
            place[5] += 0.5f;
            place[13] += 16.0f;
            std::memcpy(m.at(panel), place.data(), 64);

            // The label: the text's key, its text, its sprite.
            const uint32_t key = m.grow(kKeys, kKeyCount, 4, std::array<uint32_t, 1>{m.add(kTextKey, 16)}.data(), 1, 4);
            std::array<uint32_t, 8> text;
            std::memcpy(text.data(), m.at(m.character(kLabelText)), 32);
            text[0] = key;
            std::array<uint32_t, 5> label;
            std::memcpy(label.data(), m.at(m.character(kLabel)), 20);
            std::array<uint32_t, 6> op;
            std::memcpy(op.data(), m.at(m.rd(label[3])), 24);
            const uint32_t newText = m.rd(kCharCount), newLabel = newText + 1;
            op[2] = newText;
            label[3] = m.add({m.add(op.data(), 24), 1});
            const std::array<uint32_t, 4> chars = {3, m.add(text.data(), 32), 5, m.add(label.data(), 20)};
            m.grow(kChars, kCharCount, 8, chars.data(), 2, 4);

            // The cursor's fourth frame: the third's list, elsewhere.
            const uint32_t cursor = m.character(kCursor);
            std::array<uint32_t, 10> last;
            std::memcpy(last.data(), m.at(0xffe40), 40);
            last[3] = cursorMatrix;
            const uint32_t frame = m.add(last.data(), 40);
            std::vector<uint32_t> frames(8);
            std::memcpy(frames.data(), m.at(0xffe68), 24);
            frames[6] = frame;
            frames[7] = 3;
            m.wr(cursor + 12, m.add(frames));
            m.wr(cursor + 16, 4);
            // The rows' boxes, placed by the first frame: those of the Multiplayer list, as wide and four of them.
            m.wr(kBoxesOp + 8, kFourBoxes);
            m.wr(kBoxesOp + 20, boxesMatrix);

            // The window's frames: each one's list with the label and the icon, at depths of their own (33 and 37, the
            // lists being in the depths' order). The first frame places them, the others keep them.
            const uint32_t colour = 0xde;
            const uint32_t labelOp = m.add({5, 33, newLabel, kNameSelect5, 0, kLabelMatrix, colour});
            const uint32_t iconOp = m.add({5, 37, kIcon, kNameSelect6, 0, kIconMatrix, colour});
            const auto words = [](uint32_t type) { return type == 5 ? 7u : type == 4 ? 6u : type == 6 || type == 8 ? 2u : 4u; };
            std::vector<uint32_t> table;
            for (uint32_t f = 0; f < 6; ++f)
            {
                uint32_t from = m.rd(0x100700 + f * 8);
                const uint32_t count = m.rd(0x100700 + f * 8 + 4);
                std::vector<uint32_t> list;
                for (uint32_t i = 0; i < count; ++i)
                {
                    const uint32_t type = m.rd(from), placed = type == 0 ? m.rd(from + 4) : from;
                    for (uint32_t w = 0; w < words(type); ++w)
                        list.push_back(m.rd(from + w * 4));
                    if (type == 6 && list.back() == 0x55f24)
                        list.back() = window;
                    from += words(type) * 4;
                    const uint32_t depth = type == 6 || type == 8 ? 0 : m.rd(placed + 4);
                    const uint32_t mine = depth == 32 ? labelOp : depth == 36 ? iconOp : 0;
                    if (mine != 0 && f == 0)
                        for (uint32_t w = 0; w < 7; ++w)
                            list.push_back(m.rd(mine + w * 4));
                    else if (mine != 0)
                        list.insert(list.end(), {0, mine, mine, mine});
                }
                table.push_back(m.add(list));
                table.push_back(count + 2);
            }
            m.wr(m.character(kWindow) + 12, m.add(table));
            m.wr(0xffff4, controllers);
            if (m.next > kAreaEnd)
                std::fprintf(stderr, "[mgp4] the menu's row does not fit: %x\n", m.next);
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
            addRow(ram, ctx->r[23].uw[0]);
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
            if (!g_rowAsks || players != 4 || !splitGridChosen(ram))
                return false;
            ctx->r[4].ud[0] = 5;
            return true;
        }
        // And writes it (s3).
        case 0x1a8530: // native site
        {
            const uint32_t row = ctx->r[19].uw[0], chosen = row == 5 ? 1 : 0, players = row == 5 ? 4 : row;
            std::memcpy(ram + kArea, &chosen, 4);
            std::memcpy(ram + ((ctx->r[15].uw[0] + 216) & 0x1ffffffu), &players, 4);
            return true;
        }
        // A text (a1) the game's list has not: v0 its bytes, an empty one. The row's: "4 + AI" in the font's own
        // numbers, behind the two that begin a menu text; AI as the language chosen has it.
        case 0x131c94: // native site
        {
            if (ctx->r[5].uw[0] != kTextId)
                return false;
            constexpr uint32_t kText = kArea + 16;
            constexpr uint16_t kA = 2, kI = 10, kK = 12;
            std::array<uint16_t, 9> text = {0, 0xfffc, 0x3a, 1, 0x4a, 1, kA, kI, 0};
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
            std::memcpy(ram + kText, text.data(), sizeof text);
            ctx->r[2].ud[0] = kText;
            return true;
        }
        default:
            return false;
        }
    }
} // namespace mgp4
