#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace Slic3r {

// Effective filament indices, never physical nozzle IDs. Counts are deposited
// segments, not connected components. A slot's mere presence is not usage.
struct SupportUse {
    struct Slot {
        std::string material;
        bool declared_soluble = false;
        size_t body = 0, transition = 0, interface_paths = 0, sacrificial = 0;
        size_t supports() const { return body + transition + interface_paths; }
        bool used() const { return supports() != 0 || sacrificial != 0; }
        // Some stock BVOH presets inherit filament_soluble=false. Flag them
        // for review without modifying the preset or assuming wash success.
        bool soluble_candidate() const { return declared_soluble || material == "BVOH" || material == "PVA"; }
    };
    std::vector<Slot> slots;
    bool mapping_uncertain = false;
    bool stale = false;

    Slot &slot(size_t id) {
        if (slots.size() <= id)
            slots.resize(id + 1);
        return slots[id];
    }
    bool requires_water_check() const {
        for (const Slot &s : slots)
            if (s.used() && s.soluble_candidate())
                return true;
        return false;
    }
};

} // namespace Slic3r
