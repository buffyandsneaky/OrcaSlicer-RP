#ifndef slic3r_PaintRegionSelection_hpp_
#define slic3r_PaintRegionSelection_hpp_

#include "TriangleSelector.hpp"
#include <algorithm>

namespace Slic3r::PaintRegionSelection {

using Mask = TriangleSelector::FacetMask;

inline double segment_distance_squared(const Vec2d &point, const Vec2d &a, const Vec2d &b)
{
    const Vec2d edge = b - a;
    const double len = edge.squaredNorm();
    const double t = len == 0. ? 0. : std::clamp((point - a).dot(edge) / len, 0., 1.);
    return (point - a - t * edge).squaredNorm();
}

// Even-odd fill also gives a deterministic result for a self-crossing stroke.
inline bool inside_lasso(const std::vector<Vec2d> &path, const Vec2d &point)
{
    if (path.size() < 3)
        return false;
    bool inside = false;
    for (size_t i = 0, j = path.size() - 1; i < path.size(); j = i++) {
        const auto &a = path[j], &b = path[i];
        if (segment_distance_squared(point, a, b) <= 1e-12)
            return true;
        if ((a.y() > point.y()) != (b.y() > point.y()) &&
            point.x() < a.x() + (b.x() - a.x()) * (point.y() - a.y()) / (b.y() - a.y()))
            inside = !inside;
    }
    return inside;
}

inline bool inside_brush(const std::vector<Vec2d> &path, const Vec2d &point, double radius)
{
    if (path.empty())
        return false;
    if ((point - path.front()).squaredNorm() <= radius * radius)
        return true;
    for (size_t i = 1; i < path.size(); ++i)
        if (segment_distance_squared(point, path[i - 1], path[i]) <= radius * radius)
            return true;
    return false;
}

// One edge ring per invocation. A missing neighbor is exterior on an open mesh.
inline void resize_one_ring(Mask &selection, const std::vector<Vec3i32> &neighbors, bool grow)
{
    const Mask original = selection;
    for (auto face = original.find_first(); face != Mask::npos; face = original.find_next(face)) {
        for (int neighbor : neighbors[face]) {
            if (grow && neighbor >= 0)
                selection.set(neighbor);
            if (!grow && (neighbor < 0 || !original.test(neighbor))) {
                selection.reset(face);
                break;
            }
        }
    }
}

} // namespace Slic3r::PaintRegionSelection

#endif
