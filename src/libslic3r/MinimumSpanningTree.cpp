#include "MinimumSpanningTree.hpp"

#include <cstddef>
#include <iterator>
#include <limits>
#include <algorithm>
#include "Point.hpp"
#include <vector>
#include <unordered_map>
#include <utility>
#include "libslic3r.h"

namespace Slic3r
{

#define unscale_(val) ((val) * SCALING_FACTOR)

inline double dot_with_unscale(const Point a, const Point b)
{
    return unscale_(a(0)) * unscale_(b(0)) + unscale_(a(1)) * unscale_(b(1));
}

inline double vsize2_with_unscale(const Point pt)
{
    return dot_with_unscale(pt, pt);
}

MinimumSpanningTree::MinimumSpanningTree(std::vector<Point> vertices) : adjacency_graph(prim(std::move(vertices)))
{
}

auto MinimumSpanningTree::prim(std::vector<Point> vertices) const -> AdjacencyGraph_t
{
    AdjacencyGraph_t result;
    if (vertices.empty())
    {
        return result; //No vertices, so we can't create edges either.
    }
    // If there's only one vertex, we can't go creating any edges so just add the point to the adjacency list with no
    // edges
    if (vertices.size() == 1)
    {
        // unordered_map::operator[]() will construct an empty vector in place for us when we try and access an element
        // that doesnt exist
        result[*vertices.begin()];
        return result;
    }
    result.reserve(vertices.size());

    // Fuse relaxation and selection. Keep the active set contiguous as it shrinks.
    // Preserve the original distance arithmetic, first parent on ties, and
    // lexicographic choice of the next point (including duplicate positions).
    struct Candidate {
        Point    point;
        Point    parent;
        coordf_t distance;
    };
    std::vector<Candidate> pending;
    pending.reserve(vertices.size() - 1);
    const Point root = vertices.front();
    for (size_t i = 1; i < vertices.size(); ++i)
        pending.push_back({vertices[i], root, std::numeric_limits<coordf_t>::max()});

    Point added = root;
    while (!pending.empty()) {
        size_t best = 0;
        // Keep the current minimum in a register. Re-reading pending[best]
        // inside the loop serializes candidate loads on large parts.
        coordf_t best_distance = std::numeric_limits<coordf_t>::max();
        for (size_t i = 0; i < pending.size(); ++i) {
            Candidate &candidate = pending[i];
            const coordf_t distance = vsize2_with_unscale(added - candidate.point);
            if (distance < candidate.distance) {
                candidate.distance = distance;
                candidate.parent = added;
            }
            const coordf_t nearest = candidate.distance;
            if (nearest < best_distance || (nearest == best_distance && candidate.point < pending[best].point)) {
                best_distance = nearest;
                best = i;
            }
        }
        added = pending[best].point;
        const Point parent = pending[best].parent;
        result[added].push_back({added, parent});
        result[parent].push_back({parent, added});
        pending[best] = pending.back();
        pending.pop_back();
    }

    return result;
}

std::vector<Point> MinimumSpanningTree::adjacent_nodes(Point node) const
{
    std::vector<Point> result;
    AdjacencyGraph_t::const_iterator adjacency_entry = adjacency_graph.find(node);
    if (adjacency_entry != adjacency_graph.end())
    {
        const auto& edges = adjacency_entry->second;
        result.reserve(edges.size());
        std::transform(edges.begin(), edges.end(), std::back_inserter(result),
                       [&node](const Edge& e) { return (e.start == node) ? e.end : e.start; });
    }
    return result;
}

std::vector<Point> MinimumSpanningTree::leaves() const
{
    std::vector<Point> result;
    for (const auto &node : adjacency_graph)
    {
        if (node.second.size() <= 1) //Leaves are nodes that have only one adjacent edge, or just the one node if the tree contains one node.
        {
            result.push_back(node.first);
        }
    }
    return result;
}

std::vector<Point> MinimumSpanningTree::vertices() const
{
    std::vector<Point> result;
    result.reserve(adjacency_graph.size());
    std::transform(adjacency_graph.begin(), adjacency_graph.end(), std::back_inserter(result),
                   [](const auto& node) { return node.first; });
    return result;
}

}
