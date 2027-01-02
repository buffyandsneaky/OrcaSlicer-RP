#pragma once
#include "../Model.hpp"

namespace Slic3r::SupportRemoval {
// Only the private FFF input receives this role. A user's part printed
// with PVA or named like a fill is still permanent geometry.
inline constexpr char fill_material[] = "OrcaRP:SacrificialSoluble:v1";
inline bool is_fill(const ModelVolume &volume)
{
    return volume.source.is_from_builtin_objects && volume.material_id() == fill_material;
}
}
