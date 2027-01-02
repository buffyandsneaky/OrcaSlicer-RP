#pragma once

#include <cstddef>

namespace Slic3r::GUI {

namespace SupportEngineering {
// One-based project slot. Zero means the project has no resolved reservation.
int reserved_paint_slot(bool refresh = false);
}

// Keep the original slot numbers and the complete face-color table. Only
// choices for new model paint are filtered. The gizmo stores zero-based indices.
struct ModelPaintPalette {
    std::size_t count;
    int reserved;

    bool allows(std::size_t index) const
    {
        return index < count && index + 1 != static_cast<std::size_t>(reserved);
    }

    bool ensure_selection(std::size_t &index) const
    {
        if (!allows(index))
            index = reserved == 1 && count > 1 ? 1 : 0;
        return allows(index);
    }

    bool allows_remap(std::size_t from, std::size_t to) const
    {
        return allows(from) && allows(to);
    }
};

} // namespace Slic3r::GUI
