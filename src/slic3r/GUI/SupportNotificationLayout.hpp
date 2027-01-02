#pragma once

#include <imgui/imgui_internal.h>

namespace Slic3r {
namespace GUI {

// Distances are canvas pixels measured up from the bottom. Keep both ordinary
// and blocking notices clear of the actual controls, including a wrapped row.
constexpr float clear_support_bar(float bottom, float height, float left, float right, float canvas_height,
                                  float bar_left, float bar_right, float bar_top, float bar_bottom)
{
    const float raised = canvas_height - bar_top + 10.0f;
    if (right <= bar_left || left >= bar_right || canvas_height - bottom <= bar_top ||
        canvas_height - bottom - height >= bar_bottom || raised + height > canvas_height)
        return bottom;
    return raised;
}

// Small Prepare canvas, wide canvas, wrapped controls, stacked notices and a
// preview expanded too far to move the notice without hiding its close button.
static_assert(clear_support_bar(10, 310, 350, 750, 720, 165, 595, 660, 710) == 70);
static_assert(clear_support_bar(10, 310, 900, 1300, 720, 350, 780, 660, 710) == 10);
static_assert(clear_support_bar(10, 310, 10, 410, 720, 80, 330, 615, 710) == 115);
static_assert(clear_support_bar(370, 85, 350, 750, 720, 165, 595, 660, 710) == 370);
static_assert(clear_support_bar(80, 310, 350, 750, 720, 165, 595, 120, 630) == 80);

// Collapsed Slice complete and expanded Daily Tips use a separate renderer.
static_assert(clear_support_bar(10, 116, 375, 750, 725, 215, 550, 665, 710) == 70);
static_assert(clear_support_bar(10, 448, 375, 750, 725, 215, 550, 665, 710) == 70);

inline float support_notice_bottom(float bottom, float height, float width, float right, float canvas_height)
{
    const ImGuiWindow *bar = ImGui::FindWindowByName("##EngineeringLauncher");
    if (!bar || !bar->Active || bar->Hidden)
        return bottom;
    return clear_support_bar(bottom, height, right - width, right, canvas_height,
                             bar->Pos.x, bar->Pos.x + bar->Size.x, bar->Pos.y, bar->Pos.y + bar->Size.y);
}

} // namespace GUI
} // namespace Slic3r
