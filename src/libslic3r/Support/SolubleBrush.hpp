#pragma once

#include "ConnectedCells.hpp"
#include "FillProposal.hpp"
#include "../Point.hpp"
#include <Eigen/Core>
#include <Eigen/Geometry>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <set>
#include <utility>
#include <vector>

namespace Slic3r::SupportRemoval::SolubleBrush {

enum class Tip { Off, Circle, Sphere, Triangle, Fill };
using Face = std::array<Vec3d, 3>;
using Column = std::vector<std::pair<double, double>>;
using Draft::pitch;

// Columns include all solids after subtracting their own negative parts.
// Combine overlapping intervals before looking for the floor of an overhang.
inline void merge_intervals(Column &spans)
{
    std::sort(spans.begin(), spans.end());
    size_t count = 0;
    for (auto [bottom, top] : spans) {
        if (count && bottom <= spans[count - 1].second)
            spans[count - 1].second = std::max(top, spans[count - 1].second);
        else
            spans[count++] = {bottom, top};
    }
    spans.resize(count);
}

struct Gap {
    double floor = 0., ceiling = 0.;
    bool contains(double z) const { return z > floor && z < ceiling; }
};

// Pick the underside of the solid the user actually hit. If they point
// at the floor of a pocket, the next solid above it is the ceiling.
inline Gap pick_gap(const Column &spans, double z, bool upward)
{
    double floor = 0.;
    for (size_t i = 0; i < spans.size(); ++i) {
        const auto [bottom, top] = spans[i];
        if (top >= z - pitch) {
            if (bottom > z + pitch) break;
            if (upward && std::abs(top - z) <= pitch && i + 1 < spans.size())
                return {top, spans[i + 1].first};
            return {floor, bottom};
        }
        floor = std::max(floor, top);
    }
    return {};
}

// Last centre strictly below a roof, including roofs on a grid centre.
inline int below(double z) { return int(std::ceil(z / pitch - .5)) - 1; }

inline Vec3d position(Cell c)
{
    return {Draft::middle(c[0]), Draft::middle(c[1]), Draft::middle(c[2])};
}

inline Cell index(const Vec3d &p)
{
    return {Draft::index_of(p.x()), Draft::index_of(p.y()), Draft::index_of(p.z())};
}

struct Stamp {
    Tip tip;
    Vec3d hit, normal;
    Face face;
    double radius, thickness;
};

// Limit the live preview and its undo record together. Reject an oversized
// gesture as a unit so a truncated pillar cannot look like a complete fill.
inline constexpr size_t max_cells = 512 * 1024;

enum class Result { Added, NoSpace, NoRoof, TooLarge };

template<class Allowed, class Columns>
Result stamp(const Stamp &s, Allowed allowed, Columns column, Draft::Mask &out)
{
    const bool fill = s.tip == Tip::Fill;
    const bool facet = s.tip == Tip::Triangle;
    const Cell base = index(s.hit);
    const double r2 = s.radius * s.radius;
    Vec3d edge[3];
    if (facet) {
        for (int i = 0; i < 3; ++i) {
            const Vec3d side = s.face[(i + 1) % 3] - s.face[i];
            edge[i] = s.normal.cross(side).normalized();
            if (edge[i].dot(s.face[(i + 2) % 3] - s.face[i]) < 0.)
                edge[i] *= -1.;
        }
    }
    auto inside = [&](Cell c) {
        const Vec3d p = position(c);
        const Vec3d d = p - s.hit;
        const double height = d.dot(s.normal);
        if (height < 0.) return false;
        if (s.tip == Tip::Sphere) return d.squaredNorm() <= r2;
        if (height > s.thickness) return false;
        if (!facet) return d.squaredNorm() - height * height <= r2;
        // Include cells along the edges of very small painted triangles.
        for (int i = 0; i < 3; ++i)
            if ((p - s.face[i]).dot(edge[i]) < -pitch * .5) return false;
        return true;
    };
    Cell seed{};
    Gap initial;
    double best = std::numeric_limits<double>::max();
    // A point can be on a voxel edge. Start on the nearest exposed side,
    // never a remote patch on the other side of a blocked stroke.
    for (int x = base[0] - 1; x <= base[0] + 1; ++x)
        for (int y = base[1] - 1; y <= base[1] + 1; ++y) {
            const double dx = Draft::middle(x) - s.hit.x(), dy = Draft::middle(y) - s.hit.y();
            const double d2 = dx * dx + dy * dy;
            if (fill) {
                if (d2 >= best || d2 > std::min(r2, pitch * pitch)) continue;
                const Gap gap = pick_gap(column(x, y), s.hit.z(), s.normal.z() > .25);
                const int z = below(gap.ceiling);
                if (!gap.contains(Draft::middle(z)) || !allowed(Cell{x,y,z})) continue;
                best = d2;
                seed = {x,y,z};
                initial = gap;
            } else {
                for (int z = base[2] - 1; z <= base[2] + 1; ++z) {
                    const Cell c{x,y,z};
                    const double dist = (position(c) - s.hit).squaredNorm();
                    if (dist < best && dist <= pitch * pitch && inside(c) && allowed(c)) {
                        best = dist;
                        seed = c;
                    }
                }
            }
        }
    if (best == std::numeric_limits<double>::max()) return fill ? Result::NoRoof : Result::NoSpace;

    Draft::Mask cells;
    if (fill) {
        // Walk neighbouring columns along the roof, then extend each one
        // down only to its first floor. Never flood horizontally under a wall.
        struct Entry { int x, y; Gap gap; };
        std::vector<Entry> queue{{seed[0],seed[1],initial}};
        std::set<std::pair<int,int>> seen{{seed[0],seed[1]}};
        for (size_t i = 0; i < queue.size(); ++i) {
            const auto [x,y,gap] = queue[i];
            if (!allowed(Cell{x,y,below(gap.ceiling)})) continue;
            for (int z = below(gap.ceiling); gap.contains(Draft::middle(z)); --z) {
                const Cell c{x,y,z};
                if (!allowed(c)) break;
                cells.insert(c);
                if (cells.size() > max_cells) return Result::TooLarge;
            }
            for (int axis : {0,1}) for (int step : {-1,1}) {
                const int a = x + (axis == 0 ? step : 0), b = y + (axis == 1 ? step : 0);
                const double dx = Draft::middle(a) - s.hit.x(), dy = Draft::middle(b) - s.hit.y();
                if (dx * dx + dy * dy > r2 || seen.count({a,b})) continue;
                double floor = 0.;
                for (auto [bottom, top] : column(a,b)) {
                    if (bottom > gap.ceiling + 2*pitch) break;
                    const double common = std::min(bottom, gap.ceiling);
                    const double z = Draft::middle(below(common));
                    if (bottom >= gap.ceiling - 2*pitch && z > std::max(gap.floor, floor) && z < common) {
                        seen.emplace(a,b);
                        queue.push_back({a,b,{floor,bottom}});
                        break;
                    }
                    floor = std::max(floor, top);
                }
            }
        }
    } else {
        std::vector<Cell> queue{seed};
        cells.insert(seed);
        for (size_t i = 0; i < queue.size(); ++i)
            for (int axis : {0,1,2}) for (int step : {-1,1}) {
                Cell c = queue[i];
                c[axis] += step;
                if (cells.count(c) || !inside(c) || !allowed(c)) continue;
                cells.insert(c);
                if (cells.size() > max_cells) return Result::TooLarge;
                queue.push_back(c);
            }
    }
    if (fill) {
        const auto connected = take_component(cells, seed);
        out.insert(connected.begin(), connected.end());
    } else out.merge(cells);
    return out.size() > max_cells ? Result::TooLarge : Result::Added;
}
} // namespace Slic3r::SupportRemoval::SolubleBrush
