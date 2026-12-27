// The port's own options (motogp4.ini in the user folder, the window's MotoGP 4 tab, RecompLauncher's settings).
//
// language: the game's language. The US build (SLUS-21159) has the whole language code of the European one and the US
// disc holds every translation (MOTOGP.DAT's TextListUk / Fr / Ge / It / Sp, Panel_TextEn / Fr / Ge / It / Sp); only
// its getter (0x15b7e0) answers English always. The game reads it once, as it boots (the text list, 0x1012b8), so a
// change applies at the next start. MGP4_LANGUAGE (en, fr, de, it, es or 0-4) wins over the file.
//
// trigger_full: how far an analog trigger goes for full throttle or brake (app/mgp4_triggers.cpp).
#include "mgp4_port.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

namespace mgp4::options
{
    namespace
    {
        constexpr std::array<const char *, kLanguages> kCodes = {"en", "fr", "de", "it", "es"};
        constexpr std::array<const char *, kLanguages> kNames = {"English", "Fran\xc3\xa7" "ais", "Deutsch", "Italiano",
                                                                 "Espa\xc3\xb1ol"};
        std::atomic<int> g_language{0};
        std::atomic<int> g_triggerFull{100};
        std::filesystem::path g_path;

        std::string trim(const std::string &s)
        {
            const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        }

        int parseLanguage(std::string value)
        {
            for (char &c : value)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (int i = 0; i < kLanguages; ++i)
                if (value == kCodes[i])
                    return i;
            if (value.size() == 1 && value[0] >= '0' && value[0] < '0' + kLanguages)
                return value[0] - '0';
            return -1;
        }
    } // namespace

    const char *languageCode(int language) { return kCodes[language >= 0 && language < kLanguages ? language : 0]; }
    const char *languageName(int language) { return kNames[language >= 0 && language < kLanguages ? language : 0]; }
    int language() { return g_language.load(std::memory_order_relaxed); }

    void setLanguage(int language)
    {
        if (language >= 0 && language < kLanguages)
            g_language.store(language, std::memory_order_relaxed);
    }

    int triggerFull() { return g_triggerFull.load(std::memory_order_relaxed); }
    void setTriggerFull(int percent) { g_triggerFull.store(std::clamp(percent, 30, 100), std::memory_order_relaxed); }

    void load(const std::filesystem::path &file)
    {
        g_path = file;
        if (!file.empty())
        {
            std::ifstream in(file);
            std::string line;
            while (std::getline(in, line))
            {
                const size_t eq = line.find('=');
                if (eq == std::string::npos || line.empty() || line[0] == '#' || line[0] == ';')
                    continue;
                if (trim(line.substr(0, eq)) == "language")
                {
                    const int l = parseLanguage(trim(line.substr(eq + 1)));
                    if (l >= 0)
                        setLanguage(l);
                }
                else if (trim(line.substr(0, eq)) == "trigger_full")
                {
                    const int percent = std::atoi(trim(line.substr(eq + 1)).c_str());
                    if (percent > 0)
                        setTriggerFull(percent);
                }
            }
        }
        if (const char *e = std::getenv("MGP4_LANGUAGE"))
        {
            const int l = parseLanguage(e);
            if (l >= 0)
                setLanguage(l);
            else
                std::fprintf(stderr, "[mgp4] MGP4_LANGUAGE=%s: not en, fr, de, it, es or 0-4\n", e);
        }
    }

    void save()
    {
        if (g_path.empty())
            return;
        std::ofstream out(g_path, std::ios::trunc);
        out << "# MotoGP 4's options (the window's MotoGP 4 tab, F2)\n";
        out << "# language: en, fr, de, it or es (applies when the game next starts)\n";
        out << "language = " << languageCode(language()) << "\n";
        out << "# trigger_full: how far a gamepad's analog trigger goes for full throttle or brake, in percent (30-100)\n";
        out << "trigger_full = " << triggerFull() << "\n";
    }
} // namespace mgp4::options
