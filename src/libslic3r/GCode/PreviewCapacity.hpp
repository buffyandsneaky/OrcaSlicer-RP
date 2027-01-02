#pragma once

#include <algorithm>
#include <cstddef>
#include <new>

#include "../Workload.hpp"

namespace Slic3r {

// Called between complete buffers on the ordered interpreter thread. With
// 1.5x vector growth, the last two copies can overlap a large live slice.
// Estimate the tail from the latest half of the moves (not the file size:
// speed samples and arc interpolation differ between processors).
inline size_t preview_capacity_hint(size_t size, size_t capacity, size_t completed,
                                    size_t halfway_layer, size_t layers)
{
    if (size < 65536 || size < 0.92 * capacity || completed < 0.53 * layers ||
        completed >= layers || halfway_layer >= completed || completed - halfway_layer < 8)
        return 0;
    const double remaining = (0.5 * size) * (layers - completed) / (completed - halfway_layer);
    const double estimate = size + remaining;
    // Leave a single normal growth alone. At most combine two growths and
    // allow a small margin for layer-to-layer variation and final commands.
    if (estimate < 1.65 * capacity)
        return 0;
    return static_cast<size_t>((std::min)(estimate * 1.08, 2.25 * capacity));
}

template<class Moves, class LayerOf>
inline void prepare_preview_moves(Moves &moves, size_t layers, bool &attempted, LayerOf layer_of)
{
    // Other standard libraries already double capacity. Do not replace their
    // native policy without evidence. No prediction for imported G-code.
#ifdef _MSVC_STL_VERSION
    const size_t size = moves.size();
    if (attempted || size < 65536 || size < 0.92 * moves.capacity())
        return;
    const size_t target = preview_capacity_hint(size, moves.capacity(), size_t(layer_of(moves.back())) + 1,
                                               size_t(layer_of(moves[size / 2])) + 1, layers);
    if (target == 0)
        return;
    attempted = true;
    if (target > moves.max_size() || target > available_work_memory() / 8 / sizeof(moves[0]))
        return;
    try {
        moves.reserve(target);
    } catch (const std::bad_alloc &) {
        // Optional only. Keep normal vector growth and its error handling.
    }
#else
    (void)moves;
    (void)layers;
    (void)attempted;
    (void)layer_of;
#endif
}

} // namespace Slic3r
