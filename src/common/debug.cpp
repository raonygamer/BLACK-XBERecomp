#include "common/debug.h"
#include "common/menu.h"
#include "common/mouse_keyboard.h"
#include <imgui.h>
#include <mutex>
#include <algorithm>

namespace debug {
namespace {
std::mutex pickup_mutex;
PickupNames pickup_names;
}
void PublishPickupNames(PickupNames names) {
    std::lock_guard lock(pickup_mutex);
    pickup_names = std::move(names);
}
bool BlocksInput() { return flying || panel; }
void ToggleFlight() {
    if constexpr (!enabled) return;
    if (!ready) return;
    flying = !flying;
    mouse_x = mouse_y = 0;
    input::ReleaseCursor();
}
void TogglePanel() {
    if constexpr (!enabled) return;
    panel = !panel;
    mouse_x = mouse_y = 0;
    input::ReleaseCursor();
}
void Draw() {
    if constexpr (!enabled) return;
    if (flying && !panel) {
        ImGui::SetNextWindowBgAlpha(0.65f);
        ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_Always);
        ImGui::Begin("Flight controls", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings);
        ImGui::TextUnformatted("F6: return to player | F7: debug menu");
        ImGui::TextUnformatted("WASD + mouse | Space/Ctrl: up/down | Shift: faster");
        ImGui::End();
    }
    if (!panel) return;
    bool open = true;
    ImGui::SetNextWindowSize(ImVec2(480, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Debug tools (F7)", &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::BeginDisabled(!ready);
        bool fly = flying;
        if (ImGui::Checkbox("Fly camera (F6)", &fly)) ToggleFlight();
        float value = speed;
        if (ImGui::SliderFloat("Flight speed", &value, 0.5f, 80.0f, "%.1f")) speed = value;
        ImGui::EndDisabled();
        ImGui::TextWrapped("WASD and mouse to fly. Space/Ctrl move vertically; Shift moves four times faster. F6 returns to the player. The world keeps running.");
        ImGui::Separator();
        static int selection = 1;
        constexpr const char* names[] = {"Veblensk City Streets", "Treneska Border Crossing", "Naszran Town",
            "Naszran Foundry", "Tivliz Asylum", "Vratska Dockyard", "Graznei Bridge", "Spetriniv Gulag"};
        constexpr int ids[] = {0, 1, 5, 3, 4, 6, 7, 8};
        ImGui::Combo("Mission", &selection, names, 8);
        ImGui::BeginDisabled(!ready || level_request >= 0);
        if (ImGui::Button("Load mission from start")) {
            level_request = ids[selection];
            flying = false;
            panel = false;
            input::ReleaseCursor();
        }
        ImGui::EndDisabled();
        ImGui::TextWrapped("Loading a mission discards the current unsaved run.");
        ImGui::Separator();
        static int kind = 0, variant = 0;
        constexpr const char* categories[] = {"Health", "Ammunition", "Weapons", "Objective items", "Suppressors"};
        if (ImGui::Combo("Pickup category", &kind, categories, 5)) variant = 0;
        PickupNames names_snapshot;
        { std::lock_guard lock(pickup_mutex); names_snapshot = pickup_names; }
        int count = pickup_counts[kind];
        variant = count > 0 ? (variant < count ? variant : count - 1) : 0;
        const auto& choices = names_snapshot[kind];
        if (variant >= int(choices.size()) || choices[variant].empty()) {
            auto first = std::find_if(choices.begin(), choices.end(), [](const auto& name) { return !name.empty(); });
            variant = int(first - choices.begin());
        }
        int available = int(std::count_if(choices.begin(), choices.end(), [](const auto& name) { return !name.empty(); }));
        ImGui::BeginDisabled(!ready || !available || spawn_request >= 0);
        const char* preview = variant < int(choices.size()) ? choices[variant].c_str() : "No pickup loaded";
        if (ImGui::BeginCombo("Pickup", preview)) {
            for (int i = 0; i < count && i < int(choices.size()); ++i) {
                if (choices[i].empty()) continue;
                ImGui::PushID(i);
                if (ImGui::Selectable((choices[i] + " [" + std::to_string(i) + "]").c_str(), variant == i)) variant = i;
                if (variant == i) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::Button("Spawn pickup in front of camera")) spawn_request = kind * 256 + variant;
        ImGui::EndDisabled();
        ImGui::Text("%d pickups available in this level", available);
        ImGui::TextWrapped("Uses the level's loaded pickups. Places the object three units ahead of the camera.");
        if (spawn_result == 1) ImGui::TextUnformatted("Pickup spawned.");
        ImGui::TextWrapped("Uses the game's pickup recycling when the pool is full.");
        if (spawn_result == -1) ImGui::TextUnformatted("Pickup unavailable.");
        if (spawn_result == -2) ImGui::TextUnformatted("The game could not allocate or recycle a pickup.");
        if (!ready) ImGui::TextUnformatted("Controls become available during gameplay.");
    }
    ImGui::End();
    if (!open) TogglePanel();
}
}
