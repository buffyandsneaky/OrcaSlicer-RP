#pragma once

#include "ConnectedCells.hpp"
#include "FillProposal.hpp"
#include "SupportRemoval.hpp"
#include "SupportUse.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace Slic3r::SupportRemoval::Automatic {
struct Result {
    std::vector<Draft::Mask> fills;
    size_t groups = 0, constrained = 0;
    bool uncertain = false, soluble_base = false, soluble_interface = false;
};

// Sample the deposited centreline, without filling the air between branches
// or expanding the contact by a brush radius. Layers sharing a cell count once.
template<class Visit> void sample(const Segment &s, Visit visit)
{
    const double dx = s.x2 - s.x, dy = s.y2 - s.y;
    const int n = std::max(1, int(std::ceil(std::max(std::abs(dx), std::abs(dy)) * 2 / Draft::pitch)));
    const int bottom = Draft::index_of(s.z - s.height + 1e-5);
    const int top = std::max(bottom, Draft::index_of(s.z - 1e-5));
    for (int i = 0; i <= n; ++i) {
        const int x = Draft::index_of(s.x + dx * i / n);
        const int y = Draft::index_of(s.y + dy * i / n);
        for (int z = bottom; z <= top; ++z) visit(Cell{x,y,z});
    }
}

// One bit per half-mm cell for the occupied print bounds only. Incomplete
// geometry or an oversize grid means no recommendation, never an invented wall.
class Model {
    Cell low{}, high{};
    size_t nx = 0, plane = 0;
    std::vector<bool> solid;

    size_t index(Cell c) const {
        return size_t(c[2] - low[2]) * plane + size_t(c[1] - low[1]) * nx + size_t(c[0] - low[0]);
    }
public:
    bool prepare(const std::vector<Segment> &paths, const std::atomic<bool> &cancel) {
        low.fill(std::numeric_limits<int>::max());
        high.fill(std::numeric_limits<int>::lowest());
        for (const Segment &s : paths) {
            low[0] = std::min(low[0], Draft::index_of(std::min(s.x, s.x2)));
            low[1] = std::min(low[1], Draft::index_of(std::min(s.y, s.y2)));
            low[2] = std::min(low[2], Draft::index_of(s.z - s.height));
            high[0] = std::max(high[0], Draft::index_of(std::max(s.x, s.x2)));
            high[1] = std::max(high[1], Draft::index_of(std::max(s.y, s.y2)));
            high[2] = std::max(high[2], Draft::index_of(s.z));
        }
        size_t cells = 1;
        constexpr size_t max_bits = 64u * 1024 * 1024 * 8;
        for (int k = 0; k < 3; ++k) {
            if (low[k] > high[k]) return false;
            const size_t extent = size_t(int64_t(high[k]) - low[k]) + 1;
            if (cells > max_bits / extent) return false;
            cells *= extent;
            if (k == 0) nx = cells;
            if (k == 1) plane = cells;
        }
        solid.resize(cells);
        for (const Segment &s : paths) {
            if (cancel.load(std::memory_order_relaxed)) return false;
            if (!s.support) sample(s, [&](Cell c) { solid[index(c)] = true; });
        }
        return true;
    }

    bool contains(Cell c) const {
        for (int i = 0; i < 3; ++i)
            if (c[i] < low[i] || c[i] > high[i]) return false;
        return true;
    }
    bool occupied(Cell c) const { return solid[index(c)]; }
    bool hit(Cell c, const Cell &step) const {
        if (step == Cell{}) return false;
        while (contains(c)) {
            if (solid[index(c)]) return true;
            for (int i = 0; i < 3; ++i) c[i] += step[i];
        }
        return false;
    }
};

// A large tree can have no common pull just because its tips face different
// ways. Only replace cells individually boxed in along all three axes.
// Require a free sweep of the entire remainder after removing those cells.
inline Draft::Mask minimum_cut(const Finding &group, const Model &model, const std::atomic<bool> &cancel)
{
    Draft::Mask beads;
    for (const auto &s : group.paths) {
        if (cancel.load(std::memory_order_relaxed)) return {};
        sample(s, [&](Cell c) { beads.insert(c); });
    }
    std::array<Cell,26> steps{};
    unsigned count = 0;
    for (int norm = 1; norm <= 3; ++norm)
        for (int x = -1; x <= 1; ++x)
            for (int y = -1; y <= 1; ++y)
                for (int z = -1; z <= 1; ++z)
                    if (x*x + y*y + z*z == norm) steps[count++] = {x,y,z};

    std::array<size_t,26> cost{};
    std::vector<unsigned> collisions;
    collisions.reserve(beads.size());
    unsigned possible = (1u << steps.size()) - 1;
    for (const Cell &c : beads) {
        if (cancel.load(std::memory_order_relaxed)) return {};
        // Unsupported by this local projection or ambiguous model overlap.
        // Never solve an ambiguous collision by adding PVA.
        if (!model.contains(c) || model.occupied(c)) return {};
        unsigned mask = 0;
        for (unsigned i = 0; i < steps.size(); ++i) {
            if (i >= 6 && !(possible & (1u << i))) continue;
            if (model.hit(c, steps[i])) {
                mask |= 1u << i;
                ++cost[i];
            }
        }
        if ((mask & 63u) != 63u) possible &= ~mask;
        if (!possible) return {};
        collisions.push_back(mask);
    }
    size_t minimum = beads.size() + 1;
    unsigned best = 0;
    for (unsigned i = 0; i < cost.size(); ++i) {
        if ((possible & (1u << i)) && cost[i] < minimum) {
            minimum = cost[i];
            best = 1u << i;
        }
    }
    if (!minimum || !best) return {};
    Draft::Mask cut;
    size_t i = 0;
    for (const Cell &c : beads)
        if (collisions[i++] & best) cut.insert(c);
    return cut;
}

inline Result suggest(Input input, const SupportUse &use, const std::atomic<bool> &cancel)
{
    Result result;
    result.uncertain = use.stale || use.mapping_uncertain || input.skipped || input.unknown;
    if (result.uncertain) return result;
    // Resolve each extruded path, including default, mixed, transition and
    // per-object overrides. Remove soluble paths BEFORE joining components.
    auto &paths = input.paths;
    paths.erase(std::remove_if(paths.begin(), paths.end(), [&](const Segment &s) {
        if (s.filament >= use.slots.size()) { result.uncertain = true; return false; }
        const auto &slot = use.slots[s.filament];
        if (!slot.soluble_candidate()) {
            if (slot.material.empty()) result.uncertain = true;
            return false;
        }
        if (s.support) {
            if (s.is_interface) result.soluble_interface = true;
            else result.soluble_base = true;
        }
        return true;
    }), paths.end());
    if (result.uncertain || cancel || std::none_of(paths.begin(), paths.end(),
        [](const Segment &s) { return s.support; })) return result;

    Model model;
    if (!model.prepare(paths, cancel)) { result.uncertain = true; return result; }
    const Report remaining = analyze(std::move(input), cancel);
    if (remaining.cancelled || remaining.skipped) { result.uncertain = true; return result; }
    result.groups = remaining.findings.size();
    for (const auto &f : remaining.findings) {
        if (cancel) return {};
        if (f.clear || !f.constriction) continue;
        ++result.constrained;
        auto cut = minimum_cut(f, model, cancel);
        if (!cut.empty()) result.fills.push_back(std::move(cut));
    }
    return result;
}
} // namespace Slic3r::SupportRemoval::Automatic
