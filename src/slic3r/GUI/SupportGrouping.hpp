#pragma once

#include <vector>

namespace Slic3r::GUI {
class PartPlate;

namespace SupportEngineering {
// Dialog choices are not the set of filaments consumed by the print.
std::vector<int> grouping_slots(std::vector<int> slots);
bool save_grouping_change(const PartPlate &target);
}
}
