#pragma once

#include "AABBMesh.hpp"
#include "PaintViewport.hpp"
#include "Point.hpp"
#include "TriangleMesh.hpp"
#include <boost/dynamic_bitset/dynamic_bitset.hpp>
#include <tbb/enumerable_thread_specific.h>
#include <tbb/parallel_for.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include <utility>

namespace Slic3r::PaintViewport {

struct ViewMask {
    boost::dynamic_bitset<std::uint64_t> editable, draw_blocks;
    ViewMask(size_t originals, size_t block_size)
        : editable(originals), draw_blocks((originals + block_size - 1) / block_size) {}
};
using Masks = std::vector<ViewMask>;

// The caller owns the mesh and tree for the duration of rasterize().
// All parts share a depth test. Matrices and clip planes are local to each mesh.
struct Part {
    const indexed_triangle_set &mesh;
    const AABBMesh &tree;
    Matrix4d projection;
    std::array<std::optional<Vec4d>, 2> height;
    std::optional<Vec4d> section;
};

inline Masks rasterize(const std::vector<Part> &parts, const Vec2i32 &size, size_t block_size,
                       const std::atomic_bool &cancel, size_t *worker_count = nullptr)
{
    if (parts.empty() || size.x() <= 0 || size.y() <= 0 || block_size == 0 || cancel.load()) return {};
    const int nx = (size.x() + tile_size - 1) / tile_size;
    const int ny = (size.y() + tile_size - 1) / tile_size;
    struct Scratch {
        Coverage coverage;
        Masks masks;
    };
    tbb::enumerable_thread_specific<Scratch> workers;
    tbb::parallel_for(0, nx * ny, [&](int index) {
        if (cancel.load(std::memory_order_relaxed)) return;
        auto &local = workers.local();
        if (local.masks.empty())
            for (const auto &part : parts) local.masks.emplace_back(part.mesh.indices.size(), block_size);

        auto &coverage = local.coverage;
        coverage.clear();
        const int x = index % nx * tile_size, y = index / nx * tile_size;
        const Tile tile{x, y, std::min(tile_size, size.x() - x), std::min(tile_size, size.y() - y)};
        for (size_t i = 0; i < parts.size(); ++i) {
            const auto &part = parts[i];
            const auto &mesh = part.mesh;
            const auto &m = part.projection;
            const auto planes = tile.planes(m, size);
            const auto &height = part.height;
            // Only the draw list gets a shader rounding margin. Eligibility is
            // clipped to the exact six planes, section cut and drawable heights.
            const bool border = x == 0 || y == 0 || x + tile.width == size.x() || y + tile.height == size.y();
            const auto draw = border ? tile.planes(m, size, 2.) : planes;
            part.tree.visit_frustum(draw, [&](size_t f) {
                if (cancel.load(std::memory_order_relaxed)) return;
                local.masks[i].draw_blocks.set(f / block_size);
                PaintViewport::Polygon polygon;
                const auto &face = mesh.indices[f];
                for (int k = 0; k < 3; ++k) polygon.points[k] = mesh.vertices[face[k]].cast<double>();
                for (const auto &plane : planes)
                    if (!polygon.clip(plane)) return;
                if ((height[0] && !polygon.clip(*height[0])) || (height[1] && !polygon.clip(*height[1])) ||
                    (part.section && !polygon.clip(*part.section))) return;
                coverage.add(polygon, m, size, tile, {int(i), int(f)});
            });
        }
        coverage.resolve(tile, cancel, [&](PaintViewport::Face face) { local.masks[face.part].editable.set(face.index); });
    });
    Masks masks;
    for (auto &local : workers) {
        if (cancel.load()) return {};
        if (masks.empty()) masks = std::move(local.masks);
        else for (size_t i = 0; i < masks.size(); ++i) {
            masks[i].editable |= local.masks[i].editable;
            masks[i].draw_blocks |= local.masks[i].draw_blocks;
        }
    }
    if (worker_count) *worker_count = workers.size();
    return cancel.load() ? Masks{} : std::move(masks);
}

} // namespace Slic3r::PaintViewport
