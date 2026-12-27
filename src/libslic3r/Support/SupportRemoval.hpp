#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "SupportUse.hpp"
#include "libslic3r/ExPolygon.hpp"

namespace Slic3r {
struct GCodeProcessorResult;
namespace SupportRemoval {

struct Segment {
    float x, y, x2, y2, z, height, width;
    unsigned layer;
    bool support;
    bool is_interface = false;
    uint8_t filament = 0;
    bool transition = false;
};

// No Print, GL or mutable G-code storage survives the handoff to a worker.
struct Input {
    std::vector<Segment> paths;
    size_t skipped = 0;
    size_t unknown = 0;
};

struct Region {
    enum Kind { Delicate, Constricted, Attachment, Group } kind;
    std::array<float, 3> point, low, high;
    size_t path; // representative in Finding::paths
};

struct Finding {
    std::vector<Region> regions;
    // Bits for straight pulls in -X, +X, -Y, +Y, -Z, +Z respectively.
    // A clear sweep assumes detached contacts and other supports removed.
    uint8_t clear = 63;
    bool exposed = false;
    bool thin_contact = false;
    bool contact = false;
    bool constriction = false;
    unsigned first_layer = 0, last_layer = 0, focus_layer = 0;
    unsigned grip_layer = 0;
    bool at_interface = false;
    std::array<float, 3> focus{}, attachment{}, grip{};
    std::vector<Segment> paths;
};

struct Report {
    std::vector<Finding> findings;
    float pitch = 0;
    size_t skipped = 0;
    size_t unknown = 0;
    bool cancelled = false;
};

Input snapshot(const GCodeProcessorResult &source);
// Explicit footprint of a marked part in deposited coordinates. Never infer
// purpose from the material, display colour or an object's name.
struct Footprint {
    float bottom, top;
    ExPolygon boundary;
};
SupportUse usage_in_part(const GCodeProcessorResult &source, const std::vector<Footprint> &sections);
Report analyze(Input input, const std::atomic<bool> &cancel);
}
}
