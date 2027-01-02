#pragma once
#include <array>
#include <cstddef>
#include <set>
#include <vector>

namespace Slic3r::SupportRemoval {
using Cell = std::array<int, 3>;

// Face neighbours only. The caller supplies both the finite domain and
// seed. An editing crop is not an exterior seed for a water test.
template<class Connected>
inline std::vector<Cell> take_component(std::set<Cell> &available, Cell seed, Connected connected)
{
    std::vector<Cell> result;
    if (!available.erase(seed)) return result;
    result.push_back(seed);
    for (size_t i = 0; i < result.size(); ++i)
        for (int axis = 0; axis < 3; ++axis)
            for (int delta : {-1, 1}) {
                Cell n = result[i];
                n[axis] += delta;
                const auto found=available.find(n);
                if (found!=available.end() && connected(result[i],n)) {
                    available.erase(found);
                    result.push_back(n);
                }
            }
    return result;
}

inline std::vector<Cell> take_component(std::set<Cell> &available, Cell seed)
{
    return take_component(available,seed,[](Cell,Cell){ return true; });
}
}
