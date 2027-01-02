#pragma once
#include "../BoundingBox.hpp"
#include "../ExPolygon.hpp"
#include "../Point.hpp"
#include <algorithm>
#include <cstddef>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>
#include <tbb/task_arena.h>
#include <vector>

namespace Slic3r::LayerIslands {

// The first containing contour wins in the writer's original area order.
// Keep the half-open bounds and the extra, unmatched island unchanged.
inline size_t locate(const Point &point, const ExPolygons &slices,
                     const std::vector<BoundingBox> &boxes, const std::vector<size_t> &order)
{
    for (const size_t i : order) {
        const auto &box = boxes[i];
        if (point.x() >= box.min.x() && point.x() < box.max.x() &&
            point.y() >= box.min.y() && point.y() < box.max.y() &&
            slices[i].contour.contains(point))
            return i;
    }
    return slices.size();
}

// Call visit in exactly the same order as the extrusion collection. Only
// point/contour queries run on workers. No tool or wipe state crosses tasks.
template<class Collection, class FirstPoint, class Visit>
void visit_ordered(const Collection &entities, const ExPolygons &slices,
                   const std::vector<BoundingBox> &boxes, const std::vector<size_t> &order,
                   FirstPoint first_point, Visit visit)
{
    const auto lookup = [&](size_t i) {
        const auto point = first_point(entities[i]);
        return point ? locate(*point, slices, boxes, order) : slices.size();
    };
    bool batch = entities.size() >= 64 && tbb::this_task_arena::max_concurrency() > 1;
    if (batch && slices.size() < 32) {
        size_t edges = 0;
        for (const auto &slice : slices)
            edges += slice.contour.points.size();
        batch = edges >= 512;
    }
    if (!batch) {
        for (size_t i = 0; i < entities.size(); ++i)
            visit(entities[i], lookup(i));
        return;
    }

    // Bound scratch even on layers containing millions of islands.
    constexpr size_t window = 16384;
    std::vector<size_t> ids(std::min(window, entities.size()));
    for (size_t start = 0; start < entities.size(); start += window) {
        const size_t size = std::min(window, entities.size() - start);
        tbb::parallel_for(tbb::blocked_range<size_t>(0, size, 16), [&](const auto &range) {
            for (size_t i = range.begin(); i != range.end(); ++i)
                ids[i] = lookup(start + i);
        });
        for (size_t i = 0; i < size; ++i)
            visit(entities[start + i], ids[i]);
    }
}

} // namespace Slic3r::LayerIslands
