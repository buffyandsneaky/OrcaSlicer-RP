#pragma once

#include "ConnectedCells.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <set>
#include <vector>

namespace Slic3r::SupportRemoval::Water {

// A vertical occupancy ray is displaced slightly to avoid coincident mesh
// edges. Use the SAME physical sample for water connectivity and outlets.
// Otherwise a sloped surface can isolate a perfectly accessible boundary
// cell. The sampling displacement never changes the printed geometry.
inline std::array<double,3> sample_position(const Cell &fine, double pitch)
{
    const double step = pitch * .5;
    return {(fine[0]+1.)*step + .00013, (fine[1]+1.)*step + .00017, (fine[2]+1.)*step};
}

inline std::array<double,3> cell_position(const Cell &c, double pitch)
{
    return sample_position({2*c[0],2*c[1],2*c[2]}, pitch);
}

struct Route {
    std::vector<Cell> extension;
    Cell source{};
    bool drains = false;
    bool limited = false;
};

// Multi-source breadth-first search in the plate frame. Each edge crosses a
// face, never just a corner. An exit requires a positive test all the way to
// the exterior, even at a search boundary. Only new cells belong to the route.
// Prefer a low, non-rising drain. An uphill access path needs tilting to drain.
struct Adjacent {
    bool operator()(Cell, Cell) const { return true; }
};
template<class Vacant, class Outlet, class Passage=Adjacent>
Route find_route(const std::vector<Cell> &original, Vacant vacant, Outlet outlet, size_t &budget,
                 bool air=false, Passage passage={})
{
    if (original.empty()) return {};
    struct Step { Cell at; size_t parent; };
    std::vector<Step> queue;
    std::set<Cell> seen;
    const int base = (*std::min_element(original.begin(), original.end(),
        [](const Cell &a, const Cell &b) { return a[2] < b[2]; }))[2];
    for (const bool drain : {true, false}) {
        if (air && drain) continue;
        queue.clear();
        seen.clear();
        if (air) seen.insert(original.begin(),original.end());
        for (auto c : original)
            if (!drain || c[2] == base) queue.push_back({c, queue.size()});
        // Reserve room for unrestricted access if a bottom drain is impossible.
        const size_t floor = drain ? budget / 2 : 0;
        bool stopped = false;
        for (size_t head = 0; head < queue.size() && !stopped; ++head) {
            const Cell c = queue[head].at;
            for (int axis : {2, 0, 1}) {
                for (int sign : {-1, 1}) {
                    if (drain && axis == 2 && sign > 0) continue;
                    Cell n = c;
                    n[axis] += sign;
                    if ((!air && n[2]<0) || seen.count(n)) continue;
                    if (budget <= floor) { stopped = true; break; }
                    --budget;
                    if (!passage(c,n)) continue;
                    seen.insert(n);
                    if (!vacant(n)) continue;
                    if (outlet(n, drain)) {
                        Route result;
                        result.drains = drain;
                        result.extension.push_back(n);
                        size_t i = head;
                        while (i != queue[i].parent) {
                            result.extension.push_back(queue[i].at);
                            i = queue[i].parent;
                        }
                        result.source = queue[i].at;
                        std::reverse(result.extension.begin(), result.extension.end());
                        return result;
                    }
                    queue.push_back({n, head});
                }
                if (stopped) break;
            }
        }
        if (!drain && stopped) {
            Route result;
            result.limited = true;
            return result;
        }
    }
    return {};
}

enum class Access { Open, Sealed, Uncertain };

// Air can follow a winding path. Test the entire union of dissolved material,
// including points under the former build plate. The caller certifies every
// connecting segment against the uncut scene, independently of the display.
template<class Exterior, class Passage, class Solid>
Access assess(const std::vector<Cell> &mass, Exterior exterior, Passage passage, Solid solid, size_t &budget)
{
    if (mass.empty()) return Access::Uncertain;
    // A fine grid is used for free space only. The stored project grid is unchanged.
    // Coordinates are in half-pitch units relative to cell (0,0,0)'s centre.
    // Spread direct probes across large masses before the finer search.
    const size_t stride=1+(mass.size()-1)/2048;
    for (size_t i=0;i<mass.size();i+=stride) {
        const Cell &c=mass[i];
        if (exterior(Cell{2*c[0],2*c[1],2*c[2]}, true)) return Access::Open;
    }
    if (budget == 0 || mass.size() > budget) return Access::Uncertain;
    std::vector<Cell> seeds;
    seeds.reserve(mass.size());
    for (const Cell &c : mass) seeds.push_back({2*c[0],2*c[1],2*c[2]});
    // Only a continuous clear path to a verified exit can establish access.
    // Reserve work for the independent enclosure check.
    size_t available = budget * 2 / 3;
    budget -= available;
    const auto route = find_route(seeds, [](Cell){ return true; },
        [&](Cell p, bool){ return exterior(p, false); }, available, true, passage);
    budget += available;
    if (!route.extension.empty()) return Access::Open;

    // Optimistic flood: assume EVERY partially occupied cell can pass water.
    // Only a fully solid barrier enclosing the entire mass proves a seal.
    // A narrow opening, an incomplete search or a crop can never prove it.
    std::vector<Cell> queue = mass;
    std::set<Cell> visited(mass.begin(),mass.end());
    for (size_t i=0; i<queue.size(); ++i)
        for (int axis=0; axis<3; ++axis)
            for (int sign : {-1,1}) {
                Cell n=queue[i];
                n[axis]+=sign;
                if (n[2]<0) return Access::Uncertain;
                if (!visited.insert(n).second) continue;
                if (!budget) return Access::Uncertain;
                --budget;
                if (!solid(n)) queue.push_back(n);
            }
    return Access::Sealed;
}
} // namespace Slic3r::SupportRemoval::Water
