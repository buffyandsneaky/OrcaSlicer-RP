#include <catch2/catch_all.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "libslic3r/TriangleSelector.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PaintedSurface.hpp"
#include "libslic3r/AABBMesh.hpp"
#include "libslic3r/PaintRegionSelection.hpp"
#include "libslic3r/PaintViewport.hpp"
#include "libslic3r/PaintViewportRaster.hpp"
#include <chrono>
#include <iostream>
#include <ratio>
#include <atomic>
#include <limits>
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Point.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include "libslic3r/libslic3r.h"
#include "libslic3r/Point.hpp"
#include <vector>
#include <initializer_list>
#include <memory>
#include <cstddef>
#include <string>
#include <functional>
#include <utility>
#include <tbb/task_arena.h>

using namespace Slic3r;

// A sphere gives well over ExtruderMax original facets, so every extruder state can be assigned
// to a facet of its own without any splitting getting in the way.
static TriangleMesh test_mesh() { return make_sphere(5., 2 * PI / 24); }

TEST_CASE("A stationary drag has the footprint of one brush dab", "[TriangleSelector]")
{
    const Vec3f center(1.f, 2.f, 3.f);
    const Vec3f eye(1.f, 2.f, 15.f);
    for (auto type : {TriangleSelector::CursorType::CIRCLE, TriangleSelector::CursorType::SPHERE}) {
        auto brush = TriangleSelector::DoublePointCursor::cursor_factory(center, center, eye, 0.23f, type,
                                                                          Transform3d::Identity(), {});
        REQUIRE(brush->is_mesh_point_inside(center));
        REQUIRE_FALSE(brush->is_mesh_point_inside(center + Vec3f(1.f, 0.f, 0.f)));
        REQUIRE_FALSE(brush->is_mesh_point_inside(center + Vec3f(20.f, 30.f, 0.f)));
    }
}

// Read the nibble_idx-th 4-bit group of a serialized bitstream, least significant bit first.
static int nibble_at(const std::vector<bool> &bitstream, size_t nibble_idx)
{
    int n = 0;
    for (size_t bit = 0; bit < 4; ++bit)
        n |= int(bitstream[nibble_idx * 4 + bit]) << bit;
    return n;
}

TEST_CASE("Every extruder state survives a serialize/deserialize round trip", "[TriangleSelector]")
{
    const TriangleMesh mesh      = test_mesh();
    const int          max_state = int(EnforcerBlockerType::ExtruderMax);
    REQUIRE(int(mesh.its.indices.size()) >= max_state);

    TriangleSelector selector(mesh);
    for (int state = 1; state <= max_state; ++state)
        selector.set_facet(state - 1, EnforcerBlockerType(state));

    TriangleSelector restored(mesh);
    restored.deserialize(selector.serialize());

    for (int state = 1; state <= max_state; ++state) {
        INFO("Extruder " << state);
        REQUIRE(restored.has_facets(EnforcerBlockerType(state)));
        REQUIRE(restored.num_facets(EnforcerBlockerType(state)) == 1);
    }
}

TEST_CASE("Serialized data reports the extruder states it uses", "[TriangleSelector]")
{
    const TriangleMesh mesh = test_mesh();
    TriangleSelector   selector(mesh);
    selector.set_facet(0, EnforcerBlockerType::Extruder16);
    selector.set_facet(1, EnforcerBlockerType::Extruder32);

    const TriangleSelector::TriangleSplittingData data = selector.serialize();

    REQUIRE(data.used_states.size() == size_t(EnforcerBlockerType::ExtruderMax) + 1);
    REQUIRE(data.used_states[size_t(EnforcerBlockerType::Extruder16)]);
    REQUIRE(data.used_states[size_t(EnforcerBlockerType::Extruder32)]);
    REQUIRE_FALSE(data.used_states[size_t(EnforcerBlockerType::Extruder17)]);

    SECTION("used_states recomputed from the bitstream agrees") {
        TriangleSelector::TriangleSplittingData recomputed = data;
        recomputed.reset_used_states();
        recomputed.update_used_states(0);
        REQUIRE(recomputed.used_states == data.used_states);
    }

    SECTION("has_facets on the raw data agrees") {
        REQUIRE(TriangleSelector::has_facets(data, EnforcerBlockerType::Extruder32));
        REQUIRE_FALSE(TriangleSelector::has_facets(data, EnforcerBlockerType::Extruder17));
    }
}

// States 3..17 must keep the pre-existing encoding ("11" prefix plus one nibble of state-3) so
// projects written by older builds stay readable and newly written ones stay readable by them.
TEST_CASE("Extruder states up to 17 keep the single-nibble encoding", "[TriangleSelector]")
{
    const int state = GENERATE(3, 8, 16, 17);

    TriangleSelector selector(test_mesh());
    selector.set_facet(0, EnforcerBlockerType(state));
    const std::vector<bool> bitstream = selector.serialize().bitstream;

    INFO("Extruder " << state);
    // Two nibbles: the "11"-prefixed leaf code, then the state itself.
    REQUIRE(bitstream.size() == 8);
    REQUIRE(nibble_at(bitstream, 0) == 0b1100);
    REQUIRE(nibble_at(bitstream, 1) == state - 3);
}

// States 18 and above set the state nibble to 0b1111 and carry (state-18) in one more nibble.
TEST_CASE("Extruder states above 17 are encoded in a second nibble", "[TriangleSelector]")
{
    const int state = GENERATE(18, 25, 32);

    TriangleSelector selector(test_mesh());
    selector.set_facet(0, EnforcerBlockerType(state));
    const std::vector<bool> bitstream = selector.serialize().bitstream;

    INFO("Extruder " << state);
    REQUIRE(bitstream.size() == 12);
    REQUIRE(nibble_at(bitstream, 0) == 0b1100);
    REQUIRE(nibble_at(bitstream, 1) == 0b1111);
    REQUIRE(nibble_at(bitstream, 2) == state - 18);
}

// Model.cpp writes these hex strings into the 3MF for colored mesh imports; the selector must
// decode exactly the states CONST_FILAMENTS assigns to them.
TEST_CASE("Extruder states match the CONST_FILAMENTS hex encoding", "[TriangleSelector]")
{
    struct Case { const char *hex; int state; };
    const auto c = GENERATE(values<Case>({
        {"8", 2}, {"0C", 3}, {"DC", 16}, {"EC", 17}, {"0FC", 18}, {"EFC", 32},
    }));

    // get_triangle_as_string emits the nibbles most significant first, so read the hex backwards.
    const std::string hex = c.hex;
    std::vector<bool> bitstream;
    for (auto it = hex.rbegin(); it != hex.rend(); ++it) {
        const int nibble = *it >= 'A' ? (*it - 'A' + 10) : (*it - '0');
        for (int bit = 0; bit < 4; ++bit)
            bitstream.push_back((nibble >> bit) & 1);
    }

    TriangleSelector::TriangleSplittingData data;
    data.triangles_to_split.emplace_back(0, 0);
    data.bitstream = bitstream;

    INFO("Hex " << c.hex << " -> extruder " << c.state);
    REQUIRE(TriangleSelector::has_facets(data, EnforcerBlockerType(c.state)));
}

// Pack 4-bit codes into a bitstream, least significant bit first, in the order the decoder reads them.
static std::vector<bool> pack_nibbles(const std::vector<int> &nibbles)
{
    std::vector<bool> bitstream;
    for (const int nibble : nibbles)
        for (int bit = 0; bit < 4; ++bit)
            bitstream.push_back((nibble >> bit) & 1);
    return bitstream;
}

TEST_CASE("A valid paint stream with nested splits round-trips bit for bit", "[TriangleSelector]")
{
    const TriangleMesh mesh = test_mesh();

    TriangleSelector::TriangleSplittingData data;
    data.triangles_to_split.emplace_back(0, 0);
    // A three-side split whose children, in stream order, are: a one-side split (side 2) into two
    // leaves, a two-side split (side 1) into leaves of states 20, 0 and 8, then two plain leaves.
    const std::vector<int> triangle_0 = {0b0011,
                                         0b1001, 0b1000, 0b0100,
                                         0b0110, 0b1100, 0b1111, 20 - 18, 0b0000, 0b1100, 8 - 3,
                                         0b1000,
                                         0b0100};
    data.bitstream = pack_nibbles(triangle_0);
    data.triangles_to_split.emplace_back(5, int(data.bitstream.size()));
    const std::vector<bool> triangle_5 = pack_nibbles({0b1100, 3 - 3});
    data.bitstream.insert(data.bitstream.end(), triangle_5.begin(), triangle_5.end());
    data.reset_used_states();
    REQUIRE(data.update_used_states(0));

    TriangleSelector restored(mesh);
    restored.deserialize(data);

    REQUIRE(restored.num_facets(EnforcerBlockerType::Extruder20) == 1);
    REQUIRE(restored.num_facets(EnforcerBlockerType::Extruder3) == 1);
    REQUIRE(restored.serialize() == data);
}

TEST_CASE("A truncated or malformed paint stream drops only the damaged triangle", "[TriangleSelector][Regression]")
{
    struct Case { const char *name; std::vector<int> nibbles; };
    const auto c = GENERATE(values<Case>({
        {"three-side split missing two children", {0b0011, 0b1000, 0b1000}},
        {"leaf missing its state nibble",         {0b1100}},
        {"leaf missing its second state nibble",  {0b1100, 0b1111}},
        {"splits nested past the end",            {0b0011, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF,
                                                    0xF, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF, 0xF}},
        {"one-side split of the nonexistent side 3", {0b1101, 0b1000, 0b1000}},
    }));
    INFO(c.name);

    const TriangleMesh mesh = test_mesh();
    TriangleSelector   intact(mesh);
    intact.set_facet(0, EnforcerBlockerType::Extruder2);

    // Triangle 0 stays intact, triangle 1 carries the damaged stream.
    TriangleSelector::TriangleSplittingData data = intact.serialize();
    data.triangles_to_split.emplace_back(1, int(data.bitstream.size()));
    const std::vector<bool> damaged = pack_nibbles(c.nibbles);
    data.bitstream.insert(data.bitstream.end(), damaged.begin(), damaged.end());

    TriangleSelector restored(mesh);
    REQUIRE_NOTHROW(restored.deserialize(data));
    // Triangle 1 unwinds completely, so the selector holds exactly the intact paint.
    REQUIRE(restored.serialize() == intact.serialize());

    REQUIRE_NOTHROW(TriangleSelector::has_facets(data, EnforcerBlockerType::Extruder3));

    TriangleSelector::TriangleSplittingData recomputed = data;
    recomputed.reset_used_states();
    REQUIRE_FALSE(recomputed.update_used_states(0));
    REQUIRE(std::none_of(recomputed.used_states.begin(), recomputed.used_states.end(), [](bool used) { return used; }));
}

// Paint state's total area on a mesh and its area-weighted centroid, measured on the leaf triangles of the deserialized paint.
static std::pair<double, Vec3d> painted_area_and_centroid(const TriangleMesh &mesh, const TriangleSelector::TriangleSplittingData &data,
                                                          EnforcerBlockerType state)
{
    TriangleSelector selector(mesh);
    selector.deserialize(data);
    const indexed_triangle_set facets = selector.get_facets(state);
    double area = 0.;
    Vec3d  moment = Vec3d::Zero();
    for (const stl_triangle_vertex_indices &f : facets.indices) {
        const Vec3f &a = facets.vertices[f(0)], &b = facets.vertices[f(1)], &c = facets.vertices[f(2)];
        const double facet_area = 0.5 * double((b - a).cross(c - a).norm());
        area += facet_area;
        moment += facet_area * (a + b + c).cast<double>() / 3.;
    }
    return {area, area > 0. ? Vec3d(moment / area) : Vec3d::Zero()};
}

static double painted_area(const TriangleMesh &mesh, const TriangleSelector::TriangleSplittingData &data, EnforcerBlockerType state)
{
    return painted_area_and_centroid(mesh, data, state).first;
}

// Brush strokes cycling through every paint state over the sphere, deep enough to subdivide the facets.
// States 18 and up are serialized with an extra nibble, so they need covering too.
static TriangleSelector::TriangleSplittingData brush_paint(const TriangleMesh &mesh, int strokes)
{
    TriangleSelector selector(mesh);
    const int step = std::max(1, int(mesh.its.indices.size()) / strokes);
    for (int facet = 0, i = 0; facet < int(mesh.its.indices.size()); facet += step, ++i) {
        const stl_triangle_vertex_indices &f = mesh.its.indices[facet];
        const Vec3f center = (mesh.its.vertices[f(0)] + mesh.its.vertices[f(1)] + mesh.its.vertices[f(2)]) / 3.f;
        auto cursor = std::make_unique<TriangleSelector::Sphere>(center, 2.f * center, 1.f, Transform3d::Identity(),
                                                                 TriangleSelector::ClippingPlane());
        selector.select_patch(facet, std::move(cursor), EnforcerBlockerType(1 + i % int(EnforcerBlockerType::ExtruderMax)), Transform3d::Identity(), true);
    }
    return selector.serialize();
}

TEST_CASE("Remapping paint onto an unchanged mesh copies it exactly", "[TriangleSelector]")
{
    const TriangleMesh mesh  = make_sphere(20., 2 * PI / 48);
    const auto         paint = brush_paint(mesh, 64);
    REQUIRE(!paint.triangles_to_split.empty());

    SECTION("same coordinates") {
        REQUIRE(TriangleSelector::remap_painting(mesh.its, paint, mesh.its, Transform3d::Identity(), {}) == paint);
    }
    SECTION("target shifted, as after recentering a volume") {
        const Vec3d  shift(12.345, -6.789, 3.21);
        TriangleMesh shifted = mesh;
        shifted.translate(-shift.cast<float>());
        REQUIRE(TriangleSelector::remap_painting(mesh.its, paint, shifted.its, Geometry::translation_transform(shift), {}) == paint);
    }
}

TEST_CASE("Remapping paint onto a mesh with rotated triangle vertices keeps the paint", "[TriangleSelector]")
{
    const TriangleMesh mesh  = make_sphere(20., 2 * PI / 48);
    const auto         paint = brush_paint(mesh, 64);

    TriangleMesh rotated = mesh;
    for (size_t i = 0; i < rotated.its.indices.size(); ++i) {
        stl_triangle_vertex_indices &f = rotated.its.indices[i];
        for (size_t r = 0; r < i % 3; ++r)
            f = stl_triangle_vertex_indices(f(1), f(2), f(0));
    }

    const auto remapped = TriangleSelector::remap_painting(mesh.its, paint, rotated.its, Transform3d::Identity(), {});
    for (int state = 1; state <= int(EnforcerBlockerType::ExtruderMax); ++state) {
        const auto [expected_area, expected_centroid] = painted_area_and_centroid(mesh, paint, EnforcerBlockerType(state));
        const auto [area, centroid]                   = painted_area_and_centroid(rotated, remapped, EnforcerBlockerType(state));
        REQUIRE(expected_area > 0.);
        // A midpoint split gives every child the same share of the area whichever side is special,
        // so the area alone would not notice the paint landing on the wrong children. Its centroid does.
        REQUIRE_THAT(area, Catch::Matchers::WithinRel(expected_area, 1e-5));
        REQUIRE((centroid - expected_centroid).norm() < 1e-4);
    }
}

TEST_CASE("Remapping paint onto a changed triangle still paints it", "[TriangleSelector]")
{
    const TriangleMesh mesh = make_sphere(20., 2 * PI / 48);
    TriangleSelector   selector(mesh);
    selector.set_facet(0, EnforcerBlockerType::Extruder2);
    selector.set_facet(1, EnforcerBlockerType::Extruder3);
    const auto paint = selector.serialize();

    // Replace facet 0 by three facets meeting at its centroid, as a repair re-triangulating it would.
    indexed_triangle_set its = mesh.its;
    const stl_triangle_vertex_indices f = its.indices[0];
    its.vertices.emplace_back((its.vertices[f(0)] + its.vertices[f(1)] + its.vertices[f(2)]) / 3.f);
    const int c = int(its.vertices.size()) - 1;
    its.indices[0] = stl_triangle_vertex_indices(f(0), f(1), c);
    its.indices.emplace_back(f(1), f(2), c);
    its.indices.emplace_back(f(2), f(0), c);
    const TriangleMesh changed(its);

    const auto remapped = TriangleSelector::remap_painting(mesh.its, paint, changed.its, Transform3d::Identity(), {});
    // The changed facet is painted again geometrically, which is approximate. Its unchanged neighbor keeps its paint exactly.
    REQUIRE_THAT(painted_area(changed, remapped, EnforcerBlockerType::Extruder2),
                 Catch::Matchers::WithinRel(painted_area(mesh, paint, EnforcerBlockerType::Extruder2), 0.05));
    REQUIRE_THAT(painted_area(changed, remapped, EnforcerBlockerType::Extruder3),
                 Catch::Matchers::WithinRel(painted_area(mesh, paint, EnforcerBlockerType::Extruder3), 1e-5));
}

TEST_CASE("Remapping ignores existing paint whose triangle index is out of range", "[TriangleSelector][Regression]")
{
    const TriangleMesh mesh  = make_sphere(20., 2 * PI / 48);
    const auto         paint = brush_paint(mesh, 64);

    // deserialize() rejects this stream as a whole, so it must not keep any face from being copied either.
    TriangleSelector::TriangleSplittingData existing;
    existing.triangles_to_split.emplace_back(paint.triangles_to_split.front().triangle_idx, 0);
    existing.triangles_to_split.emplace_back(int(mesh.its.indices.size()) + 100, 4);
    existing.bitstream = pack_nibbles({1, 1});

    REQUIRE(TriangleSelector::remap_painting(mesh.its, paint, mesh.its, Transform3d::Identity(), std::cref(existing)) == paint);
}

TEST_CASE("Remapping paint from an inside out mesh does not copy it to faces facing the other way", "[TriangleSelector]")
{
    const TriangleMesh mesh  = make_sphere(20., 2 * PI / 48);
    const auto         paint = brush_paint(mesh, 64);

    // The same winding means the opposite facing here, as the source's normals are turned around.
    REQUIRE(TriangleSelector::remap_painting(mesh.its, paint, mesh.its, Transform3d::Identity(), {}, true).triangles_to_split.empty());
}

// Adds rectangles of two facets each to a mesh. Faces that meet share their vertices, which is what makes them neighbors.
struct PlanarFillMeshBuilder
{
    indexed_triangle_set its;

    int vertex(const Vec3f &v)
    {
        const auto it = std::find(its.vertices.begin(), its.vertices.end(), v);
        if (it != its.vertices.end())
            return int(it - its.vertices.begin());
        its.vertices.emplace_back(v);
        return int(its.vertices.size()) - 1;
    }

    void add_face(const Vec3f &a, const Vec3f &b, const Vec3f &c, const Vec3f &d)
    {
        its.indices.emplace_back(vertex(a), vertex(b), vertex(c));
        its.indices.emplace_back(vertex(a), vertex(c), vertex(d));
    }
};

// Faces of the steps test part, in the order planar_fill_steps() adds them. Each is a 10 x 10 rectangle.
// Slope, Top10, Wall and Top11 share their edges in that order; the other faces touch nothing.
enum PlanarFillFace {
    Top10,      // facing up at z = 10
    Top10Apart, // facing up at z = 10, not connected to Top10
    Top11,      // facing up at z = 11
    Top12,      // facing up at z = 12
    Wall,       // vertical, from Top10 up to Top11
    Slope,      // rising from Top10 to z = 10.5, touching no other face
};

// The part can be lowered, as centering it on load does. Its heights are then no longer exact as floats.
static TriangleMesh planar_fill_steps(double lowered_by = 0.)
{
    PlanarFillMeshBuilder mesh;
    auto z = [lowered_by](double height) { return float(height - lowered_by); };
    auto add_top = [&mesh](float x, float z) { mesh.add_face({x, 0, z}, {x + 10, 0, z}, {x + 10, 10, z}, {x, 10, z}); };
    add_top(0, z(10));
    add_top(30, z(10));
    add_top(10, z(11));
    add_top(50, z(12));
    mesh.add_face({10, 0, z(10)}, {10, 0, z(11)}, {10, 10, z(11)}, {10, 10, z(10)});
    mesh.add_face({0, 0, z(10)}, {0, 10, z(10)}, {-10, 10, z(10.5)}, {-10, 0, z(10.5)});
    return TriangleMesh(mesh.its);
}

// Faces of the plate test part, in the order planar_fill_plate() adds them: a 30 x 30 plate with its top at z = 10 and
// a square groove, 1 deep, around an island, like a debossed "0". All but Island and Shelf are bands of four rectangles.
enum PlanarFillPlateFace {
    PlateTop,    // facing up at z = 10, around the groove
    GrooveWall,  // from PlateTop down to GrooveFloor
    GrooveFloor, // facing up at z = 9, around the island
    IslandWall,  // from GrooveFloor up to Island
    Island,      // facing up at z = 10, inside the groove
    PlateSide,   // from PlateTop down to z = 0
    Trench,      // one rectangle, from the bottom of a PlateSide up to Shelf
    Shelf,       // one rectangle, facing up at z = 10 next to the plate
};

static TriangleMesh planar_fill_plate()
{
    PlanarFillMeshBuilder mesh;
    // Corners of a square around the middle of the plate, counter-clockwise seen from above.
    auto square = [](float half_size, float z) {
        return std::array<Vec3f, 4>{Vec3f(15 - half_size, 15 - half_size, z), Vec3f(15 + half_size, 15 - half_size, z),
                                    Vec3f(15 + half_size, 15 + half_size, z), Vec3f(15 - half_size, 15 + half_size, z)};
    };
    auto add_band = [&mesh](const std::array<Vec3f, 4> &from, const std::array<Vec3f, 4> &to) {
        for (int i = 0; i < 4; ++i)
            mesh.add_face(from[i], from[(i + 1) % 4], to[(i + 1) % 4], to[i]);
    };
    const std::array<Vec3f, 4> plate = square(15, 10), groove = square(5, 10), floor = square(5, 9), foot = square(2, 9), island = square(2, 10), bottom = square(15, 0);
    add_band(plate, groove);
    add_band(groove, floor);
    add_band(floor, foot);
    add_band(foot, island);
    mesh.add_face(island[0], island[1], island[2], island[3]);
    for (int i = 0; i < 4; ++i)
        mesh.add_face(plate[(i + 1) % 4], plate[i], bottom[i], bottom[(i + 1) % 4]);
    mesh.add_face(bottom[1], bottom[0], {0, -5, 10}, {30, -5, 10});
    mesh.add_face({30, -5, 10}, {0, -5, 10}, {0, -15, 10}, {30, -15, 10});
    return TriangleMesh(mesh.its);
}

// Faces of the ramp test part, in the order planar_fill_ramp() adds them: three segments, each 20 x 20, rising at 20, 30 and
// 45 degrees one after the other. The middle and the right one have a square pocket, 1 deep, like a debossed mark.
enum PlanarFillRampFace {
    LeftSegment,       // one rectangle
    MiddleSegment,     // band of four rectangles around the pocket
    MiddlePocketWall,  // band of four rectangles, from MiddleSegment down to MiddlePocketFloor
    MiddlePocketFloor, // one rectangle, parallel to MiddleSegment
    RightSegment,      // as the middle one
    RightPocketWall,
    RightPocketFloor,
};

static TriangleMesh planar_fill_ramp()
{
    PlanarFillMeshBuilder mesh;
    // The segment from one line across the ramp to the next, both given by their (x, z). Returns the end of the segment.
    auto add_segment = [&mesh](const Vec2f &from, float slope_deg, bool pocket) {
        const Vec2f dir(std::cos(Geometry::deg2rad(slope_deg)), std::sin(Geometry::deg2rad(slope_deg)));
        const Vec2f to = from + 20.f * dir;
        const std::array<Vec3f, 4> outline = {Vec3f(from.x(), 0, from.y()), Vec3f(to.x(), 0, to.y()), Vec3f(to.x(), 20, to.y()), Vec3f(from.x(), 20, from.y())};
        if (!pocket) {
            mesh.add_face(outline[0], outline[1], outline[2], outline[3]);
            return to;
        }
        // Corners of a square around the middle of the segment, in its plane or below it.
        const Vec3f along(dir.x(), 0, dir.y()), across(0, 1, 0), normal = along.cross(across);
        const Vec3f middle = 0.25f * (outline[0] + outline[1] + outline[2] + outline[3]);
        auto square = [&](float depth) {
            return std::array<Vec3f, 4>{middle - 4.f * along - 4.f * across - depth * normal, middle + 4.f * along - 4.f * across - depth * normal,
                                        middle + 4.f * along + 4.f * across - depth * normal, middle - 4.f * along + 4.f * across - depth * normal};
        };
        auto add_band = [&mesh](const std::array<Vec3f, 4> &outer, const std::array<Vec3f, 4> &inner) {
            for (int i = 0; i < 4; ++i)
                mesh.add_face(outer[i], outer[(i + 1) % 4], inner[(i + 1) % 4], inner[i]);
        };
        const std::array<Vec3f, 4> rim = square(0.f), floor = square(1.f);
        add_band(outline, rim);
        add_band(rim, floor);
        mesh.add_face(floor[0], floor[1], floor[2], floor[3]);
        return to;
    };
    Vec2f at(0.f, 0.f);
    at = add_segment(at, 20.f, false);
    at = add_segment(at, 30.f, true);
    at = add_segment(at, 45.f, true);
    return TriangleMesh(mesh.its);
}

// Facets of the given faces of the steps part.
static std::vector<int> facets_of(std::initializer_list<PlanarFillFace> faces)
{
    std::vector<int> facets;
    for (const PlanarFillFace face : faces) {
        facets.push_back(2 * face);
        facets.push_back(2 * face + 1);
    }
    std::sort(facets.begin(), facets.end());
    return facets;
}

// Facets of the given faces of a part whose face i has the facets from first_facet[i] up to first_facet[i + 1].
template<typename Face> static std::vector<int> facets_of(std::initializer_list<Face> faces, const int *first_facet)
{
    std::vector<int> facets;
    for (const Face face : faces)
        for (int facet = first_facet[face]; facet < first_facet[face + 1]; ++facet)
            facets.push_back(facet);
    std::sort(facets.begin(), facets.end());
    return facets;
}

// Facets of the given faces of the plate part.
static std::vector<int> facets_of(std::initializer_list<PlanarFillPlateFace> faces)
{
    static const int first_facet[] = {0, 8, 16, 24, 32, 34, 42, 44, 46};
    return facets_of(faces, first_facet);
}

// Facets of the given faces of the ramp part.
static std::vector<int> facets_of(std::initializer_list<PlanarFillRampFace> faces)
{
    static const int first_facet[] = {0, 2, 10, 18, 20, 28, 36, 38};
    return facets_of(faces, first_facet);
}

// Facets with paint on them, whole or in part.
static std::vector<int> painted_facets(const TriangleSelector &selector)
{
    std::vector<int> facets;
    for (const TriangleSelector::TriangleBitStreamMapping &mapping : selector.serialize().triangles_to_split)
        facets.push_back(mapping.triangle_idx);
    std::sort(facets.begin(), facets.end());
    return facets;
}

// Planar fill preview with the cursor in the middle of a facet, as hovering it does.
static void planar_preview(TriangleSelector &selector, const TriangleMesh &mesh, int facet, float plane_offset, bool connected = false)
{
    const stl_triangle_vertex_indices &indices = mesh.its.indices[facet];
    const Vec3f hit = (mesh.its.vertices[indices[0]] + mesh.its.vertices[indices[1]] + mesh.its.vertices[indices[2]]) / 3.f;
    selector.coplanar_select_triangles(hit, facet, Transform3d::Identity(), plane_offset, connected, 0.f, Vec3f::UnitZ());
}

// Planar fill as clicking a facet does. Returns the facets with paint on them.
static std::vector<int> planar_paint(TriangleSelector &selector, int facet, float plane_offset, bool connected = false, const Transform3d &trafo = Transform3d::Identity(),
                                     const TriangleSelector::ClippingPlane &clp = TriangleSelector::ClippingPlane())
{
    selector.coplanar_paint_triangles(facet, trafo, clp, plane_offset, connected, 0.f, Vec3f::UnitZ(), EnforcerBlockerType::ENFORCER);
    return painted_facets(selector);
}

TEST_CASE("Planar fill takes the faces on the clicked plane, connected or not", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_steps();
    TriangleSelector   selector(mesh);

    REQUIRE(planar_paint(selector, 2 * Top10, 0.f) == facets_of({Top10, Top10Apart}));
}

TEST_CASE("Planar fill takes parallel faces within the plane offset", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_steps();
    TriangleSelector   selector(mesh);

    SECTION("in mm") {
        REQUIRE(planar_paint(selector, 2 * Top10, 1.5f) == facets_of({Top10, Top10Apart, Top11}));
    }

    // Scaled to twice the size, Top11 is 2 mm above Top10.
    Transform3d twice = Transform3d::Identity();
    twice.scale(2.);

    SECTION("in mm of the scaled part, too small") {
        REQUIRE(planar_paint(selector, 2 * Top10, 1.5f, false, twice) == facets_of({Top10, Top10Apart}));
    }

    SECTION("in mm of the scaled part, large enough") {
        REQUIRE(planar_paint(selector, 2 * Top10, 3.f, false, twice) == facets_of({Top10, Top10Apart, Top11}));
    }
}

// Lowered by 6.2, the steps at 10 and 11 are at 3.8f and 4.8f, which are 1.00000024 apart.
TEST_CASE("Planar fill takes a face exactly at the plane offset, whatever the rounding", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_steps(6.2);
    TriangleSelector   selector(mesh);
    REQUIRE(mesh.its.vertices[mesh.its.indices[2 * Top11][0]].z() - mesh.its.vertices[mesh.its.indices[2 * Top10][0]].z() > 1.f);

    SECTION("at the offset") {
        REQUIRE(planar_paint(selector, 2 * Top10, 1.f) == facets_of({Top10, Top10Apart, Top11}));
    }

    SECTION("not with the offset one step of the slider lower") {
        REQUIRE(planar_paint(selector, 2 * Top10, 0.99f) == facets_of({Top10, Top10Apart}));
    }

    SECTION("with connected faces, the wall up to it too") {
        REQUIRE(planar_paint(selector, 2 * Top10, 1.f, true) == facets_of({Top10, Top11, Wall}));
    }
}

TEST_CASE("Connected planar fill takes parallel faces connected to the clicked one and the faces between them", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_steps();
    TriangleSelector   selector(mesh);

    SECTION("not a face on the same plane that is apart") {
        REQUIRE(planar_paint(selector, 2 * Top10, 0.f, true) == facets_of({Top10}));
    }

    SECTION("the wall between two parallel faces, not the slope that leads to none") {
        REQUIRE(planar_paint(selector, 2 * Top10, 1.5f, true) == facets_of({Top10, Top11, Wall}));
    }

    SECTION("not past a face that is out of the plane offset") {
        REQUIRE(planar_paint(selector, 2 * Top10, 0.75f, true) == facets_of({Top10}));
    }

    SECTION("the preview shows the same faces") {
        planar_preview(selector, mesh, 2 * Top10, 1.5f, true);
        selector.seed_fill_apply_on_triangles(EnforcerBlockerType::ENFORCER);
        REQUIRE(painted_facets(selector) == facets_of({Top10, Top11, Wall}));
    }
}

TEST_CASE("Connected planar fill takes the parallel faces it encloses", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_plate();
    TriangleSelector   selector(mesh);

    SECTION("the island inside a groove that is out of the plane offset, not the shelf outside the plate") {
        REQUIRE(planar_paint(selector, 0, 0.f, true) == facets_of({PlateTop, Island}));
    }

    SECTION("a full regional mask keeps the enclosed island inside the fill") {
        auto mask = std::make_shared<TriangleSelector::FacetMask>(mesh.its.indices.size());
        mask->set();
        selector.set_paint_region(mask);
        REQUIRE(planar_paint(selector, 0, 0.f, true) == facets_of({PlateTop, Island}));
    }

    SECTION("a locked groove blocks propagation from the plate into the island") {
        auto mask = std::make_shared<TriangleSelector::FacetMask>(mesh.its.indices.size());
        for (int f : facets_of({PlateTop, Island}))
            mask->set(f);
        selector.set_paint_region(mask);
        REQUIRE(planar_paint(selector, 0, 1.5f, true) == facets_of({PlateTop}));
    }

    SECTION("the groove too once it is within the plane offset") {
        REQUIRE(planar_paint(selector, 0, 1.5f, true) == facets_of({PlateTop, GrooveWall, GrooveFloor, IslandWall, Island}));
    }

    SECTION("the plate from its island") {
        REQUIRE(planar_paint(selector, facets_of({Island}).front(), 1.5f, true) == facets_of({PlateTop, GrooveWall, GrooveFloor, IslandWall, Island}));
    }

    SECTION("without connected, the shelf as well") {
        REQUIRE(planar_paint(selector, 0, 0.f, false) == facets_of({PlateTop, Island, Shelf}));
    }

    // From the island the plate is neither connected nor enclosed, so the preview made on the plate must not be kept there.
    SECTION("the preview follows the cursor from the plate onto the island") {
        planar_preview(selector, mesh, 0, 0.f, true);
        planar_preview(selector, mesh, facets_of({Island}).front(), 0.f, true);
        selector.seed_fill_apply_on_triangles(EnforcerBlockerType::ENFORCER);
        REQUIRE(painted_facets(selector) == facets_of({Island}));
    }
}

// The segments next to the clicked one are at another angle and touch no other face parallel to it, so they lead nowhere.
TEST_CASE("Connected planar fill stays on the clicked segment of a ramp", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_ramp();
    TriangleSelector   selector(mesh);
    const int          clicked      = facets_of({MiddleSegment}).front();
    const float        plane_offset = 7.f;

    // The whole ramp is within the plane offset of the clicked segment, so it is not the offset that keeps the other segments out.
    const stl_triangle_vertex_indices &corners = mesh.its.indices[clicked];
    const Vec3f &corner = mesh.its.vertices[corners[0]];
    const Vec3f  normal = (mesh.its.vertices[corners[1]] - corner).cross(mesh.its.vertices[corners[2]] - corner).normalized();
    float furthest = 0.f;
    for (const Vec3f &vertex : mesh.its.vertices)
        furthest = std::max(furthest, std::abs(normal.dot(vertex - corner)));
    REQUIRE(furthest < plane_offset);

    SECTION("with its pocket, without the segments next to it and their pocket") {
        REQUIRE(planar_paint(selector, clicked, plane_offset, true) == facets_of({MiddleSegment, MiddlePocketWall, MiddlePocketFloor}));
    }

    SECTION("the preview shows the same faces") {
        planar_preview(selector, mesh, clicked, plane_offset, true);
        selector.seed_fill_apply_on_triangles(EnforcerBlockerType::ENFORCER);
        REQUIRE(painted_facets(selector) == facets_of({MiddleSegment, MiddlePocketWall, MiddlePocketFloor}));
    }

    SECTION("without connected, the segment and the floor of its pocket") {
        REQUIRE(planar_paint(selector, clicked, plane_offset, false) == facets_of({MiddleSegment, MiddlePocketFloor}));
    }
}

TEST_CASE("Planar fill on overhangs only takes overhanging faces", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_steps();
    TriangleSelector   selector(mesh);
    const TriangleSelector::ClippingPlane no_clp;

    SECTION("nothing from a face that is not an overhang") {
        selector.coplanar_paint_triangles(2 * Top10, Transform3d::Identity(), no_clp, 1.5f, true, 45.f, Vec3f::UnitZ(), EnforcerBlockerType::ENFORCER);
        REQUIRE(painted_facets(selector).empty());
    }

    // Upside down the tops are overhangs. The wall is not, so it does not lead to Top11.
    SECTION("each face at another angle is tested") {
        selector.coplanar_paint_triangles(2 * Top10, Transform3d::Identity(), no_clp, 1.5f, true, 45.f, -Vec3f::UnitZ(), EnforcerBlockerType::ENFORCER);
        REQUIRE(painted_facets(selector) == facets_of({Top10}));
    }
}

TEST_CASE("Planar fill paints only what the section view shows", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_steps();
    TriangleSelector   selector(mesh);

    // Everything at x > 5 is hidden: half of Top10, and all of Top10Apart.
    const TriangleSelector::ClippingPlane clp({1.f, 0.f, 0.f, 5.f});
    REQUIRE(planar_paint(selector, 2 * Top10 + 1, 0.f, false, Transform3d::Identity(), clp) == facets_of({Top10}));

    // The visible half of Top10 has an area of 50, less what the triangles along the cut leave out.
    const indexed_triangle_set painted = selector.get_facets(EnforcerBlockerType::ENFORCER);
    double area = 0.;
    for (const stl_triangle_vertex_indices &indices : painted.indices) {
        const Vec3f &a = painted.vertices[indices[0]], &b = painted.vertices[indices[1]], &c = painted.vertices[indices[2]];
        REQUIRE(std::max({a.x(), b.x(), c.x()}) <= 5.001f);
        area += 0.5 * double((b - a).cross(c - a).norm());
    }
    REQUIRE(area > 48.);
}

TEST_CASE("Planar fill previews the whole fill again after painting", "[TriangleSelector]")
{
    const TriangleMesh mesh = planar_fill_steps();
    TriangleSelector   selector(mesh);

    // The section view hides half of Top10 and all of Top10Apart from painting, but not from the preview.
    const TriangleSelector::ClippingPlane clp({1.f, 0.f, 0.f, 5.f});
    planar_paint(selector, 2 * Top10 + 1, 0.f, false, Transform3d::Identity(), clp);
    selector.seed_fill_apply_on_triangles(EnforcerBlockerType::BLOCKER);
    REQUIRE(painted_facets(selector) == facets_of({Top10, Top10Apart}));
    REQUIRE(selector.num_facets(EnforcerBlockerType::ENFORCER) == 0);
}

// With a plane offset, a previewed facet of another plane gives a different selection than the previewed one.
TEST_CASE("Planar fill preview follows the cursor to a previewed facet of another plane", "[TriangleSelector][Regression]")
{
    const TriangleMesh mesh = planar_fill_steps();
    TriangleSelector   selector(mesh);

    planar_preview(selector, mesh, 2 * Top10, 1.5f); // previews Top10, Top10Apart and Top11
    planar_preview(selector, mesh, 2 * Top11, 1.5f); // Top12 is within the offset of Top11
    selector.seed_fill_apply_on_triangles(EnforcerBlockerType::ENFORCER);
    REQUIRE(painted_facets(selector) == facets_of({Top10, Top10Apart, Top11, Top12}));
}

// Paints a sphere of the given radius at the middle of the top face of a cube of the given size,
// shown at the given scale, and returns how many painted triangles that left.
static size_t painted_triangles(float size, float scale, float radius_world)
{
    const TriangleMesh mesh = make_cube(size, size, size);
    TriangleSelector selector(mesh);
    Transform3d trafo = Transform3d::Identity();
    trafo.scale(double(scale));
    const Vec3f center(0.5f * size, 0.5f * size, size);
    int top_facet = -1;
    for (int i = 0; i < int(mesh.its.indices.size()) && top_facet < 0; ++i) {
        const auto &f = mesh.its.indices[i];
        const Vec3f a = mesh.its.vertices[f[0]], b = mesh.its.vertices[f[1]], c = mesh.its.vertices[f[2]];
        if (a.z() == size && b.z() == size && c.z() == size)
            top_facet = i;
    }
    REQUIRE(top_facet >= 0);
    selector.select_patch(top_facet,
                          std::make_unique<TriangleSelector::Sphere>(center, center + Vec3f(0.f, 0.f, size), radius_world, trafo,
                                                                     TriangleSelector::ClippingPlane()),
                          EnforcerBlockerType::ENFORCER, trafo, true);
    return selector.get_facets(EnforcerBlockerType::ENFORCER).indices.size();
}

TEST_CASE("A brush splits a scaled-down mesh as finely as the same mesh at full size", "[TriangleSelector][Regression]")
{
    // A 1 mm cube, and a 100 mm cube shown at 1%: the same part in the world.
    const size_t full_size   = painted_triangles(1.f, 1.f, 0.25f);
    const size_t scaled_down = painted_triangles(100.f, 0.01f, 0.25f);
    CAPTURE(full_size, scaled_down);
    REQUIRE(full_size > 0);
    CHECK(scaled_down < 2 * full_size);
}

TEST_CASE("A regional brush preserves locked original faces and their paint", "[TriangleSelector]")
{
    const TriangleMesh mesh = make_cube(2.f, 2.f, 2.f);
    TriangleSelector selector(mesh);
    TriangleSelector expected(mesh);
    selector.set_facet(1, EnforcerBlockerType::Extruder2);
    expected.set_facet(1, EnforcerBlockerType::Extruder2);
    TriangleSelector::FacetMask mask(mesh.its.indices.size());
    mask.set(0);
    const Transform3d trafo = Transform3d::Identity();
    const Vec3f source(1.f, 1.f, 10.f);
    auto stroke = [&](int start) {
        auto cursor = std::make_unique<TriangleSelector::Sphere>(Vec3f(1.f, 1.f, 1.f), source, 10.f, trafo,
                                                                 TriangleSelector::ClippingPlane());
        selector.select_patch(start, std::move(cursor), EnforcerBlockerType::Extruder3, trafo, true, 0.f, Vec3f::UnitZ(), false, &mask);
        CHECK(selector.serialize() == expected.serialize());
    };
    SECTION("a brush covering the whole cube edits only the active face") {
        expected.set_facet(0, EnforcerBlockerType::Extruder3);
        stroke(0);
    }
    SECTION("starting on a locked face leaves the whole edit unchanged") { stroke(1); }
    SECTION("an empty region locks all faces") { mask.reset(); stroke(0); }
    SECTION("a mask for a different number of originals cannot enable painting") { mask.resize(1); stroke(0); }
}

TEST_CASE("A height-range brush finds disconnected editable faces in its band", "[TriangleSelector]")
{
    const TriangleMesh mesh = make_cube(2.f, 2.f, 2.f);
    TriangleSelector selector(mesh);
    TriangleSelector expected(mesh);
    TriangleSelector::FacetMask mask(mesh.its.indices.size());
    mask.set(0);
    mask.set(mesh.its.indices.size() - 1);
    const Transform3d trafo = Transform3d::Identity();
    auto cursor = std::make_unique<TriangleSelector::HeightRange>(-1.f, Vec3f(1.f, 1.f, 10.f), 4.f, trafo, TriangleSelector::ClippingPlane());
    selector.select_patch(1, std::move(cursor), EnforcerBlockerType::Extruder3, trafo, true, 0.f, Vec3f::UnitZ(), false, &mask);
    expected.set_facet(0, EnforcerBlockerType::Extruder3);
    expected.set_facet(int(mesh.its.indices.size() - 1), EnforcerBlockerType::Extruder3);
    CHECK(selector.serialize() == expected.serialize());
}

TEST_CASE("A regional brush keeps subdivided paint on its selected original face", "[TriangleSelector]")
{
    const TriangleMesh mesh = make_cube(2.f, 2.f, 2.f);
    TriangleSelector selector(mesh);
    TriangleSelector::FacetMask mask(mesh.its.indices.size());
    mask.set(0);
    const auto &indices = mesh.its.indices.front();
    const Vec3f center = (mesh.its.vertices[indices[0]] + mesh.its.vertices[indices[1]] + mesh.its.vertices[indices[2]]) / 3.f;
    const Transform3d trafo = Transform3d::Identity();
    auto cursor = std::make_unique<TriangleSelector::Sphere>(center, center + Vec3f(0.f, 0.f, 5.f), 0.4f, trafo,
                                                             TriangleSelector::ClippingPlane());
    selector.select_patch(0, std::move(cursor), EnforcerBlockerType::Extruder3, trafo, true, 0.f, Vec3f::UnitZ(), false, &mask);
    std::vector<int> sources;
    const auto painted = selector.get_facets_strict(EnforcerBlockerType::Extruder3, &sources);
    REQUIRE(painted.indices.size() > 1);
    REQUIRE(sources.size() == painted.indices.size());
    CHECK(std::all_of(sources.begin(), sources.end(), [](int source) { return source == 0; }));
}

TEST_CASE("Regional fill, remap and erase retain locked paint trees", "[TriangleSelector][RegionalPainting]")
{
    const TriangleMesh mesh = make_cube(2.f, 2.f, 2.f);
    TriangleSelector actual(mesh), expected(mesh);
    const auto center = [&](int i) -> Vec3f {
        const auto &f = mesh.its.indices[i];
        return (mesh.its.vertices[f[0]] + mesh.its.vertices[f[1]] + mesh.its.vertices[f[2]]) / 3.f;
    };
    const Transform3d transform = Transform3d::Identity();
    const TriangleSelector::ClippingPlane plane;
    for (auto *selector : {&actual, &expected}) {
        auto cursor = std::make_unique<TriangleSelector::Sphere>(center(1), center(1) + Vec3f::UnitZ(), 0.25f, transform, plane);
        selector->select_patch(1, std::move(cursor), EnforcerBlockerType::Extruder3, transform, true);
    }
    REQUIRE(actual.get_facets(EnforcerBlockerType::Extruder3).indices.size() > 1);
    auto mask = std::make_shared<TriangleSelector::FacetMask>(mesh.its.indices.size());
    mask->set(0);
    actual.set_paint_region(mask);
    SECTION("smart fill only reaches editable originals") {
        actual.seed_fill_select_triangles(center(0), 0, transform, plane, 180.f);
        actual.seed_fill_apply_on_triangles(EnforcerBlockerType::Extruder2);
        CHECK(actual.seed_fill_originals() == *mask);
        actual.seed_fill_unselect_all_triangles();
        CHECK(actual.seed_fill_originals().none());
        expected.set_facet(0, EnforcerBlockerType::Extruder2);
        CHECK(actual.serialize() == expected.serialize());
    }
    SECTION("bucket fill only reaches editable descendants") {
        actual.bucket_fill_select_triangles(center(0), 0, plane, -1.f, true, true);
        actual.seed_fill_apply_on_triangles(EnforcerBlockerType::Extruder2);
        expected.set_facet(0, EnforcerBlockerType::Extruder2);
        CHECK(actual.serialize() == expected.serialize());
    }
    SECTION("switching masks discards a previous fill preview") {
        actual.bucket_fill_select_triangles(center(0), 0, plane, -1.f, true, true);
        actual.set_paint_region(std::make_shared<TriangleSelector::FacetMask>(mesh.its.indices.size()));
        actual.seed_fill_apply_on_triangles(EnforcerBlockerType::Extruder2);
        CHECK(actual.serialize() == expected.serialize());
    }
    SECTION("replace changes only editable assignments") {
        EnforcerBlockerStateMap remap;
        for (size_t i = 0; i < remap.size(); ++i)
            remap[i] = EnforcerBlockerType::Extruder2;
        actual.remap_triangle_state(remap);
        expected.set_facet(0, EnforcerBlockerType::Extruder2);
        CHECK(actual.serialize() == expected.serialize());
    }
    SECTION("replacement visits the painted leaves of a selected split face") {
        auto selected = std::make_shared<TriangleSelector::FacetMask>(mesh.its.indices.size());
        selected->set(1);
        actual.set_paint_region(selected);
        EnforcerBlockerStateMap remap;
        for (size_t i = 0; i < remap.size(); ++i)
            remap[i] = EnforcerBlockerType(i);
        remap[size_t(EnforcerBlockerType::Extruder3)] = EnforcerBlockerType::Extruder2;
        actual.remap_triangle_state(remap);
        auto cursor = std::make_unique<TriangleSelector::Sphere>(center(1), center(1) + Vec3f::UnitZ(), 0.25f, transform, plane);
        expected.select_patch(1, std::move(cursor), EnforcerBlockerType::Extruder2, transform, true);
        CHECK(actual.serialize() == expected.serialize());
    }
    SECTION("regional erase preserves locked subdivisions") {
        actual.set_facet(0, EnforcerBlockerType::Extruder2);
        actual.erase_paint();
        expected.set_facet(0, EnforcerBlockerType::NONE);
        CHECK(actual.serialize() == expected.serialize());
    }
}

TEST_CASE("Regional visibility and filtered picking share edges without cracks", "[TriangleSelector][region]")
{
    indexed_triangle_set plates;
    plates.vertices = {{-12,-1.5f,-12}, {12,-1.5f,-12}, {12,-1.5f,12}, {-12,-1.5f,12},
                       {-12,1.5f,-12}, {12,1.5f,-12}, {12,1.5f,12}, {-12,1.5f,12}};
    plates.indices = {{0,1,3}, {1,2,3}, {4,5,6}, {4,6,7}};
    const AABBMesh tree(plates);
    const auto all = [](size_t, const Vec3d &) { return true; };
    const Vec3d target(-4., 1.5, 4.);
    for (double depth : {-13.134, -100.0001, -894.094, -1750.3156}) {
        const Vec3d origin(0., depth, 0.), ray = (target - origin).normalized();
        const double limit = (target - origin).norm() - 1e-5;
        for (double dx : {-1e-12, 0., 1e-12}) {
            const auto hit = tree.query_paint_surface(origin + Vec3d(dx,0,0), ray, limit, all);
            REQUIRE(hit.is_hit());
            CHECK(hit.face() < 2);
            CHECK(std::abs(hit.position().y() + 1.5) < 1e-9);
        }
        const auto rear = tree.query_paint_surface(origin, ray, limit + .1,
            [](size_t f, const Vec3d &p) { return f >= 2 && p.y() > 0.; });
        REQUIRE(rear.is_hit());
        CHECK(rear.face() >= 2);
        CHECK_FALSE(tree.query_paint_surface(origin, ray, limit,
            [](size_t f, const Vec3d &) { return f >= 2; }).is_hit());
    }
    const auto corner = tree.query_paint_surface(Vec3d(12,-3,12), Vec3d::UnitY(), 10., all);
    REQUIRE(corner.is_hit());
    CHECK_FALSE(tree.query_paint_surface(Vec3d(13,-3,12), Vec3d::UnitY(), 10., all).is_hit());
}

TEST_CASE("Regional candidates conservatively contain the brute force selection", "[TriangleSelector][region]")
{
    const TriangleMesh mesh = make_sphere(5., 2 * PI / 96);
    const AABBMesh tree(mesh);
    // Oblique side planes intersect triangle edges and cut through both hemispheres.
    const std::array<Vec4d, 6> planes = {Vec4d(1., .1, 0., .3), Vec4d(-1., .1, 0., 1.2),
        Vec4d(.2, 1., 0., .7), Vec4d(.2, -1., 0., .7), Vec4d(0., 0., 1., 8.), Vec4d(0., 0., -1., 8.)};
    TriangleSelector::FacetMask candidates(mesh.its.indices.size());
    tree.visit_frustum(planes, [&](size_t i) { candidates.set(i); });
    size_t hits = 0, missed = 0;
    for (size_t i = 0; i < mesh.its.indices.size(); ++i) {
        const auto &f = mesh.its.indices[i];
        const Vec3d center = (mesh.its.vertices[f[0]] + mesh.its.vertices[f[1]] + mesh.its.vertices[f[2]]).cast<double>() / 3.;
        if (std::all_of(planes.begin(), planes.end(), [&](const Vec4d &plane) { return plane.dot(center.homogeneous()) >= 0.; })) {
            ++hits;
            missed += !candidates.test(i);
        }
    }
    CHECK(hits > 0);
    CHECK(missed == 0);
    CHECK(candidates.count() < mesh.its.indices.size() / 4);

    // An entirely enclosed parent may omit all remaining plane tests. Every
    // original must still be visited exactly once, including the back side.
    std::array<Vec4d, 6> enclosing;
    for (size_t i = 0; i < enclosing.size(); ++i) {
        enclosing[i] = Vec4d(0., 0., 0., 6.);
        enclosing[i][i / 2] = i % 2 ? -1. : 1.;
    }
    candidates.reset();
    size_t visits = 0;
    tree.visit_frustum(enclosing, [&](size_t i) { candidates.set(i); ++visits; });
    CHECK(candidates.all());
    CHECK(visits == candidates.size());
}

TEST_CASE("Sparse commits preserve paint on distant original-face pages", "[TriangleSelector][region]")
{
    const TriangleMesh mesh = make_sphere(5., 2 * PI / 128);
    REQUIRE(mesh.its.indices.size() > 8192);
    TriangleSelector selector(mesh);
    const int last = int(mesh.its.indices.size()) - 1;
    selector.set_facet(last, EnforcerBlockerType::Extruder2);
    selector.set_facet(1, EnforcerBlockerType::Extruder1);
    const auto before = selector.serialize();
    selector.acknowledge_model_paint();
    auto mask = std::make_shared<TriangleSelector::FacetMask>(mesh.its.indices.size());
    mask->set(1);
    selector.set_paint_region(mask);
    selector.set_facet(1, EnforcerBlockerType::Extruder1);
    CHECK_FALSE(selector.model_paint_changed());
    selector.erase_paint();
    CHECK(selector.model_paint_changed());
    const auto after = selector.serialize();
    REQUIRE(after.triangles_to_split.size() == 1);
    CHECK(after.triangles_to_split.front().triangle_idx == last);
    selector.deserialize(before);
    CHECK(selector.serialize() == before);
    auto committed = selector.serialize_for_model({}, 1);
    selector.acknowledge_model_paint(2);
    selector.set_facet(1, EnforcerBlockerType::Extruder32);
    auto next = selector.serialize_for_model(committed, 2);
    CHECK(next == selector.serialize());
    CHECK(next.used_states == selector.serialize().used_states);
    selector.acknowledge_model_paint(3);
    selector.set_facet(last, EnforcerBlockerType::NONE);
    auto removed = selector.serialize_for_model(next, 3);
    CHECK(removed.used_states == selector.serialize().used_states);
    CHECK(removed == selector.serialize());
    // A different model revision cannot supply ranges to this cache.
    CHECK(selector.serialize_for_model({}, 9) == selector.serialize());
    selector.reset();
    CHECK(selector.serialize().triangles_to_split.empty());
}

TEST_CASE("Concave lasso and swept brush preserve gaps and include their boundary", "[TriangleSelector][region]")
{
    using namespace PaintRegionSelection;
    const std::vector<Vec2d> path{{0, 0}, {5, 0}, {5, 2}, {2, 2}, {2, 5}, {0, 5}};
    CHECK(inside_lasso(path, Vec2d(1, 4)));
    CHECK(inside_lasso(path, Vec2d(4, 1)));
    CHECK(inside_lasso(path, Vec2d(2, 4)));
    CHECK_FALSE(inside_lasso(path, Vec2d(4, 4)));
    const std::vector<Vec2d> stroke{{0, 0}, {0, 0}, {10, 0}};
    CHECK(inside_brush(stroke, Vec2d(5, 1), 1.));
    CHECK(inside_brush(stroke, Vec2d(10.5, 0), 1.));
    CHECK_FALSE(inside_brush(stroke, Vec2d(5, 1.1), 1.));
    CHECK_FALSE(inside_brush({}, Vec2d::Zero(), 1.));
}

TEST_CASE("Selection expansion and erosion advance by exactly one edge ring", "[TriangleSelector][region]")
{
    using namespace PaintRegionSelection;
    const std::vector<Vec3i32> adjacency{{1, -1, -1}, {0, 2, -1}, {1, 3, -1}, {2, -1, -1}};
    Mask region(4);
    region.set(0);
    resize_one_ring(region, adjacency, true);
    CHECK(region.count() == 2);
    CHECK(region.test(1));
    CHECK_FALSE(region.test(2));
    resize_one_ring(region, adjacency, true);
    CHECK(region.count() == 3);
    resize_one_ring(region, adjacency, false);
    CHECK(region.none());
    const std::vector<Vec3i32> closed{{1, 2, 3}, {0, 2, 3}, {0, 1, 3}, {0, 1, 2}};
    region.set();
    resize_one_ring(region, closed, false);
    CHECK(region.all());
    region.reset(0);
    resize_one_ring(region, closed, false);
    CHECK(region.none());
}

TEST_CASE("Localized paint revisions share locked pages and round-trip canonical trees", "[TriangleSelector][PaintPages]")
{
    using State = EnforcerBlockerType;
    Model model;
    ModelVolume *volume = model.add_object()->add_volume(make_sphere(5., 2 * PI / 128));
    auto &annotation = volume->mmu_segmentation_facets;
    const auto &mesh = volume->mesh();
    const int page_size = TriangleSelector::paint_page_size;
    REQUIRE(mesh.its.indices.size() > size_t(2 * page_size));
    TriangleSelector selector(mesh);
    selector.set_facet(0, State::Extruder16);
    selector.set_facet(page_size, State::Extruder2);
    const auto original = selector.serialize();
    annotation.set_data(selector.serialize());
    const auto encoded = annotation.get_triangle_as_string(0);
    const auto initial_timestamp = annotation.timestamp();
    annotation.prepare_paint_pages(mesh.its.indices.size());
    REQUIRE(annotation.paint_revision());
    CHECK(annotation.get_data() == original);
    CHECK(annotation.timestamp() == initial_timestamp);
    selector.acknowledge_model_paint(initial_timestamp);
    auto old = annotation.paint_revision();
    selector.set_facet(page_size, State::Extruder3);
    REQUIRE(annotation.set_paint_pages(selector));
    auto edited = annotation.paint_revision();
    REQUIRE(edited->pages[0] == old->pages[0]);
    REQUIRE(edited->pages[1] != old->pages[1]);
    CHECK(edited->pages[2] == old->pages[2]);
    CHECK(annotation.get_data() == selector.serialize());
    CHECK(annotation.get_triangle_as_string(0) == encoded);
    std::vector<int> expected_extruders{3, 16};
    if (volume->extruder_id() > 0)
        expected_extruders.push_back(volume->extruder_id());
    CHECK(volume->get_extruders() == expected_extruders);
    CHECK_FALSE(annotation.used_states()[size_t(State::Extruder2)]);
    CHECK(annotation.used_states()[size_t(State::Extruder3)]);
    CHECK(old->flat() == original);
    selector.restore_page(1, old->pages[1]->data, State::ExtruderMax);
    CHECK(selector.serialize() == original);
    selector.restore_page(1, edited->pages[1]->data, State::ExtruderMax);
    CHECK(selector.serialize() == annotation.get_data());
    selector.acknowledge_model_paint(annotation.timestamp());
    CHECK_FALSE(annotation.set_paint_pages(selector));
    annotation.reset();
    CHECK(annotation.empty());
    CHECK_FALSE(annotation.used_states()[size_t(State::Extruder16)]);
}

TEST_CASE("Plate filament lookup agrees with reconstructed meshes across flat paint changes", "[TriangleSelector][Model]")
{
    Model model;
    auto *volume = model.add_object()->add_volume(make_cube(2.f, 2.f, 2.f));
    auto &paint = volume->mmu_segmentation_facets;
    auto check_lookup = [&] {
        std::vector<indexed_triangle_set> meshes;
        paint.get_facets(*volume, meshes);
        std::vector<int> expected;
        for (size_t i = 1; i < meshes.size(); ++i)
            if (!meshes[i].indices.empty())
                expected.push_back(int(i));
        if (const int id = volume->extruder_id(); id > 0)
            expected.push_back(id);
        CHECK(volume->get_extruders() == expected);
    };
    check_lookup();
    paint.set_triangle_from_string(1, "8");
    paint.set_triangle_from_string(8, "4");
    check_lookup();
    TriangleSelector selector(volume->mesh());
    selector.set_facet(4, EnforcerBlockerType::ExtruderMax);
    auto data = selector.serialize();
    data.reset_used_states();
    paint.set_data(std::move(data));
    check_lookup();
    paint.reset();
    check_lookup();
}

TEST_CASE("Normal-view chunks preserve colored subdivided triangles and winding", "[TriangleSelector][PaintPages]")
{
    Model model;
    auto *volume = model.add_object()->add_volume(make_sphere(5., 2 * PI / 128));
    const auto &mesh = volume->mesh();
    const int root = TriangleSelector::paint_page_size - 1;
    TriangleSelector selector(mesh);
    selector.set_facet(root + 1, EnforcerBlockerType::ExtruderMax);
    const auto &f = mesh.its.indices[root];
    const Vec3f center = (mesh.its.vertices[f(0)] + mesh.its.vertices[f(1)] + mesh.its.vertices[f(2)]) / 3.f;
    const Transform3d transform = Transform3d::Identity();
    auto cursor = std::make_unique<TriangleSelector::Sphere>(center, center + Vec3f::UnitZ(), .1f,
                                                           transform, TriangleSelector::ClippingPlane());
    selector.select_patch(root, std::move(cursor), EnforcerBlockerType::Extruder3, transform, true);
    auto &annotation = volume->mmu_segmentation_facets;
    annotation.set_data(selector.serialize());
    const auto revision = painted_surface_revision(annotation, mesh.its.indices.size());
    REQUIRE(revision);
    REQUIRE_FALSE(annotation.paint_revision());
    std::vector<indexed_triangle_set> whole;
    annotation.get_facets(*volume, whole);
    const auto flat_extruders = volume->get_extruders();
    std::vector<int> from_geometry;
    for (size_t i = 1; i < whole.size(); ++i)
        if (!whole[i].indices.empty())
            from_geometry.push_back(int(i));
    if (const int id = volume->extruder_id(); id > 0)
        from_geometry.push_back(id);
    CHECK(flat_extruders == from_geometry);
    annotation.prepare_paint_pages(mesh.its.indices.size());
    REQUIRE(annotation.paint_revision());
    CHECK(volume->get_extruders() == flat_extruders);
    using Face = std::array<float, 9>;
    auto append = [](std::vector<Face> &out, const indexed_triangle_set &its) {
        for (const auto &triangle : its.indices) {
            Face face;
            for (int i = 0; i < 3; ++i)
                std::copy_n(its.vertices[triangle(i)].data(), 3, face.begin() + 3 * i);
            out.emplace_back(face);
        }
    };
    std::vector<std::vector<Face>> chunked(whole.size());
    for (size_t page = 0; page < revision->pages.size(); ++page) {
        const auto chunk = painted_surface_chunk(mesh, *revision, page, page + 1);
        REQUIRE(chunk.size() == whole.size());
        for (size_t state = 0; state < chunk.size(); ++state)
            append(chunked[state], chunk[state]);
    }
    REQUIRE(!chunked[size_t(EnforcerBlockerType::Extruder3)].empty());
    for (size_t state = 0; state < whole.size(); ++state) {
        std::vector<Face> expected;
        append(expected, whole[state]);
        std::sort(expected.begin(), expected.end());
        std::sort(chunked[state].begin(), chunked[state].end());
        CHECK(chunked[state] == expected);
    }
}


TEST_CASE("Automatic coverage includes clipped slivers at every viewport edge", "[TriangleSelector][PaintViewport]")
{
    const int axis = GENERATE(0, 1);
    const double sign = GENERATE(-1., 1.);
    const Vec2i32 size(35, 37);
    const Matrix4d projection = Matrix4d::Identity();
    PaintViewport::Polygon triangle;
    triangle.points[0] = Vec3d(.13, .17, 0.);
    triangle.points[1] = Vec3d(.42, .56, 0.);
    triangle.points[2] = Vec3d(.61, .41, 0.);
    triangle.points[0][axis] = sign * .9999;
    triangle.points[1][axis] = triangle.points[2][axis] = sign * 1.5;
    bool visible = false;
    for (int y = 0; y < size.y(); y += PaintViewport::tile_size)
        for (int x = 0; x < size.x(); x += PaintViewport::tile_size) {
            const PaintViewport::Tile tile{x, y, std::min(32, size.x()-x), std::min(32, size.y()-y)};
            auto clipped = triangle;
            for (const auto &p : tile.planes(projection, size))
                if (!clipped.clip(p)) break;
            if (clipped.count < 3) continue;
            PaintViewport::Coverage coverage;
            coverage.clear();
            coverage.add(clipped, projection, size, tile, {0, 7});
            coverage.resolve(tile, std::atomic_bool{false}, [&](auto face) { visible |= face.index == 7; });
        }
    REQUIRE(visible);
}

TEST_CASE("Automatic depth resolves overlapping parts and rejects canceled samples", "[TriangleSelector][PaintViewport]")
{
    const Vec2i32 size(32, 32);
    const PaintViewport::Tile tile{0, 0, 32, 32};
    PaintViewport::Coverage coverage;
    coverage.clear();
    for (int part : {1, 0}) {
        PaintViewport::Polygon triangle;
        triangle.points[0] = Vec3d(-.5, -.5, part * .5);
        triangle.points[1] = Vec3d(.5, -.5, part * .5);
        triangle.points[2] = Vec3d(.5, .5, part * .5);
        coverage.add(triangle, Matrix4d::Identity(), size, tile, {part, 0});
    }
    const bool cancel = GENERATE(true, false);
    int parts = 0;
    coverage.resolve(tile, std::atomic_bool{cancel}, [&](auto face) { parts |= 1 << face.part; });
    REQUIRE(parts == (cancel ? 0 : 1));
}

TEST_CASE("Automatic coverage clips before the perspective divide and respects height cuts", "[TriangleSelector][PaintViewport]")
{
    Matrix4d projection = Matrix4d::Identity();
    projection(3, 2) = -1.;
    const Vec2i32 size(32, 32);
    const PaintViewport::Tile tile{0, 0, 32, 32};
    PaintViewport::Polygon triangle;
    const bool edge_on = GENERATE(true, false);
    triangle.points[0] = Vec3d(-.3, 0., 0.);
    triangle.points[1] = Vec3d(.3, 0., 0.);
    triangle.points[2] = Vec3d(0., edge_on ? 0. : .8, 2.);
    for (const auto &plane : tile.planes(projection, size))
        REQUIRE(triangle.clip(plane));
    REQUIRE(triangle.count == 4);
    REQUIRE(triangle.clip(Vec4d(0., 0., 1., -.49)));
    auto hidden = triangle;
    REQUIRE_FALSE(hidden.clip(Vec4d(0., 0., -1., .48)));
    PaintViewport::Coverage coverage;
    coverage.clear();
    coverage.add(triangle, projection, size, tile, {0, 9});
    bool visible = false;
    coverage.resolve(tile, std::atomic_bool{false}, [&](auto face) { visible |= face.index == 9; });
    REQUIRE(visible == !edge_on);
}

TEST_CASE("Automatic height clipping preserves an unlimited upper plane above the bed", "[TriangleSelector][PaintViewport]")
{
    Matrix4d world = Matrix4d::Identity();
    world(2,3) = 125.;
    const auto planes = PaintViewport::height_planes(world, {0., std::numeric_limits<double>::max()});
    REQUIRE(planes[0].has_value());
    REQUIRE_FALSE(planes[1].has_value());
    PaintViewport::Polygon p;
    p.points[0] = Vec3d(-1., -1., 0.);
    p.points[1] = Vec3d(1., -1., 0.);
    p.points[2] = Vec3d(1., 1., 0.);
    REQUIRE(p.clip(*planes[0]));
    const auto cut = PaintViewport::height_planes(world, {0., 124.});
    REQUIRE(cut[1].has_value());
    REQUIRE_FALSE(p.clip(*cut[1]));
}

TEST_CASE("Roundoff on a shared silhouette cannot expose a hidden plate", "[TriangleSelector][PaintViewport]")
{
    const PaintViewport::Tile tile{0, 0, 32, 32};
    PaintViewport::Coverage coverage;
    coverage.clear();
    for (int part : {0, 1}) {
        const double edge = part == 0 ? .5 - 1.e-15 : .5;
        PaintViewport::Polygon p;
        p.points[0] = Vec3d(-.5, -.5, part * .5);
        p.points[1] = Vec3d(edge, -.5, part * .5);
        p.points[2] = Vec3d(edge, .5, part * .5);
        coverage.add(p, Matrix4d::Identity(), {32, 32}, tile, {part, 0});
    }
    int parts = 0;
    coverage.resolve(tile, std::atomic_bool{false}, [&](auto face) { parts |= 1 << face.part; });
    REQUIRE(parts == 1);
}

static TriangleMesh organic(int sides, int rows)
{
    constexpr double pi = 3.14159265358979323846;
    indexed_triangle_set its;
    its.vertices.reserve(size_t(sides) * rows + 2);
    its.indices.reserve(size_t(2) * sides * rows);
    its.vertices.emplace_back(0, 0, 0);
    for (int r = 0; r < rows; ++r) {
        const double lat = pi * (r + 1) / (rows + 1);
        for (int c = 0; c < sides; ++c) {
            const double lon = 2 * pi * c / sides;
            const double radius = 21 * std::sin(lat) * (1 + .16 * std::sin(3*lon + 2*lat) + .05 * std::cos(13*lon - 5*lat));
            its.vertices.emplace_back(float(radius*std::cos(lon)), float(radius*std::sin(lon)), float(32*(1-std::cos(lat))));
        }
    }
    const int top = int(its.vertices.size());
    its.vertices.emplace_back(0, 0, 64);
    for (int c = 0; c < sides; ++c) {
        int a = 1+c, b = 1+(c+1)%sides;
        its.indices.emplace_back(0,b,a);
        for (int r = 1; r < rows; ++r) {
            its.indices.emplace_back(a,b,a+sides);
            its.indices.emplace_back(b,b+sides,a+sides);
            a += sides;
            b += sides;
        }
        its.indices.emplace_back(a,b,top);
    }
    return TriangleMesh(std::move(its));
}

TEST_CASE("Ten million original faces retain deterministic visibility after navigation", "[.][PaintViewportStress]")
{
    const auto mesh = organic(4000, 1250);
    REQUIRE(mesh.its.indices.size() == 10000000);
    const AABBMesh tree(mesh);
    std::atomic_bool cancel{false};
    std::array<TriangleSelector::FacetMask, 3> reference;
    for (int run = 0; run < 3; ++run) {
        for (int pose = 0; pose < 3; ++pose) {
            Matrix4d projection = Matrix4d::Identity();
            projection(0,0) = pose == 2 ? 1./34 : 1./4;
            projection(1,1) = pose == 2 ? 1./26 : 1./3;
            projection(0,3) = pose == 1 ? -1.5 : 0.;
            projection(2,2) = 1./40;
            projection(2,3) = -.8;
            const std::vector<PaintViewport::Part> parts{{mesh.its, tree, projection, {}, {}}};
            size_t workers = 0;
            const auto start = std::chrono::steady_clock::now();
            auto result = PaintViewport::rasterize(parts, {1280, 960}, 256, cancel, &workers);
            const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count();
            REQUIRE(result.size() == 1);
            const auto &mask = result.front().editable;
            std::cout << "viewport_stress run=" << run << " pose=" << pose << " visible=" << mask.count()
                      << " workers=" << workers << " ms=" << ms << std::endl;
            REQUIRE(mask.size() == mesh.its.indices.size());
            REQUIRE(mask.any());
            if (run == 0) reference[pose] = mask;
            else REQUIRE(bool(mask == reference[pose]));
            cancel.store(true);
            REQUIRE(PaintViewport::rasterize(parts, {1280, 960}, 256, cancel).empty());
            cancel.store(false);
        }
    }
    REQUIRE(bool(reference[0] != reference[1]));
    REQUIRE(reference[2].count() > reference[0].count());
}

TEST_CASE("Paint of a large mesh is restored the same with one thread and with many", "[TriangleSelector]")
{
    const TriangleMesh mesh = make_sphere(5., 2 * PI / 180);
    const int          faces = int(mesh.its.indices.size());
    REQUIRE(faces > 20000);

    // Whole faces in many states, and a brush stroke that splits faces between them.
    TriangleSelector painted(mesh);
    for (int i = 0; i < faces; ++i)
        if (i % 5 != 0)
            painted.set_facet(i, EnforcerBlockerType(1 + i % 32));
    const int   start  = faces / 2;
    const Vec3f center = mesh.its.vertices[mesh.its.indices[start][0]];
    painted.select_patch(start, std::make_unique<TriangleSelector::Sphere>(center, center * 3.f, 0.4f, Transform3d::Identity(), TriangleSelector::ClippingPlane()),
                         EnforcerBlockerType::Extruder3, Transform3d::Identity(), true);
    const TriangleSelector::TriangleSplittingData data = painted.serialize();
    REQUIRE(data.triangles_to_split.size() > 16384);

    TriangleSelector one(mesh), many(mesh);
    tbb::task_arena(1).execute([&] { one.deserialize(data); });
    many.deserialize(data);
    for (const TriangleSelector *restored : { &one, &many }) {
        const TriangleSelector::TriangleSplittingData again = restored->serialize();
        CHECK(again.bitstream == data.bitstream);
        CHECK(again.used_states == data.used_states);
    }
    for (int state = 0; state <= 32; ++state)
        REQUIRE(many.num_facets(EnforcerBlockerType(state)) == painted.num_facets(EnforcerBlockerType(state)));
    CHECK(many.get_facets_strict(EnforcerBlockerType::Extruder3).indices == one.get_facets_strict(EnforcerBlockerType::Extruder3).indices);

    // One pass over all states lists the faces of each in the order of a query for that state alone.
    for (const size_t states : { size_t(8), size_t(33) }) {
        std::vector<std::vector<stl_triangle_vertex_indices>> faces_per_state;
        const std::vector<stl_vertex> vertices = many.get_facets_strict(states, faces_per_state);
        REQUIRE(faces_per_state.size() == states);
        for (size_t state = 0; state < states; ++state) {
            const indexed_triangle_set alone = many.get_facets_strict(EnforcerBlockerType(state));
            REQUIRE(vertices == alone.vertices);
            REQUIRE(faces_per_state[state] == alone.indices);
        }
    }

    // Restoring onto a selector that already holds other paint replaces all of it.
    TriangleSelector used(mesh);
    for (int i = 0; i < faces; ++i)
        used.set_facet(i, EnforcerBlockerType::Extruder7);
    used.deserialize(data);
    CHECK(used.serialize().bitstream == data.bitstream);
}
