// The window's MotoGP 4 tab (F2, beside Controls and Video): the port's options (runtime/mgp4_options.cpp). Only in the
// window build.
#include "mgp4_port.h"

#include "bozo/app/settings_tabs.h"
#include "imgui.h"

namespace mgp4::options
{
    void registerSettingsTab()
    {
        const int running = language(); // the language this session's game booted with
        bozo::app::ui::registerTab("MotoGP 4", [running] {
            ImGui::SeparatorText("Language");
            int chosen = language();
            ImGui::SetNextItemWidth(220);
            if (ImGui::BeginCombo("Language", languageName(chosen)))
            {
                for (int i = 0; i < kLanguages; ++i)
                    if (ImGui::Selectable(languageName(i), i == chosen))
                    {
                        setLanguage(i);
                        save();
                    }
                ImGui::EndCombo();
            }
            ImGui::TextDisabled("The menus, the race's text and a new profile's country. The game reads its text as it\n"
                                "starts, so a new language shows the next time you start the game.");
            if (language() != running)
                ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "Restart the game to play in %s.", languageName(language()));
        });
    }
} // namespace mgp4::options
