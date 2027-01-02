#include <catch2/catch_test_macros.hpp>
#include "libslic3r/Support/SolubleBrush.hpp"
#include "libslic3r/Support/ConnectedCells.hpp"
#include "libslic3r/Support/FillProposal.hpp"
#include "libslic3r/Point.hpp"
#include <algorithm>
#include <utility>

namespace {
using namespace Slic3r::SupportRemoval;
namespace SB = Slic3r::SupportRemoval::SolubleBrush;
using Slic3r::Vec3d;

SB::Stamp test_tip(SB::Tip tip)
{
    const SB::Face face{Vec3d(0.,0.,1.),Vec3d(4.,0.,1.),Vec3d(0.,4.,1.)};
    return {tip,Vec3d(1.25,1.25,1.),Vec3d::UnitZ(),face,1.,1.};
}
Draft::Mask brush_cells(const SB::Stamp &s)
{
    Draft::Mask cells;
    SB::stamp(s, [](Cell c) { return c[2] >= 0; }, [](int,int) { return SB::Column{}; }, cells);
    return cells;
}

TEST_CASE("A circle follows the picked face with independent radius and thickness", "[SolubleBrush]")
{
    auto s = test_tip(SB::Tip::Circle);
    const auto small = brush_cells(s);
    REQUIRE(small.count({2,2,2}) == 1);
    CHECK_FALSE(small.count({2,2,1}));
    CHECK_FALSE(small.count({2,2,4}));
    s.radius = 2.;
    const auto wide = brush_cells(s);
    CHECK(wide.size() > small.size());
    CHECK_FALSE(wide.count({2,2,4}));
    s.thickness = 2.;
    CHECK(brush_cells(s).count({2,2,5}) == 1);
    s.normal = Vec3d::UnitX();
    s.hit.x() = 1.;
    const auto vertical = brush_cells(s);
    CHECK(vertical.count({5,2,2}) == 1);
    CHECK_FALSE(vertical.count({1,2,2}));
}

TEST_CASE("A sphere reinforces an exposed surface without requiring a gap", "[SolubleBrush]")
{
    const auto s = test_tip(SB::Tip::Sphere);
    const auto cells = brush_cells(s);
    REQUIRE_FALSE(cells.empty());
    for (Cell c : cells) {
        CHECK(c[2] >= 2);
        CHECK((SB::position(c) - s.hit).squaredNorm() <= 1.);
    }
    Draft::Mask limited;
    SB::stamp(s, [](Cell c) { return c[0] != 3; }, [](int,int) { return SB::Column{}; }, limited);
    REQUIRE_FALSE(limited.empty());
    for (Cell c : limited) CHECK(c[0] < 3);
}

TEST_CASE("A triangle coat uses the selected facet even with reversed winding", "[SolubleBrush]")
{
    auto s = test_tip(SB::Tip::Triangle);
    const auto cells = brush_cells(s);
    CHECK(cells.count({4,1,2}) == 1);
    CHECK_FALSE(cells.count({6,6,2}));
    std::swap(s.face[1], s.face[2]);
    CHECK(brush_cells(s) == cells);
}

TEST_CASE("Fill reaches a stepped ceiling above the first floor and stops at open edges", "[SolubleBrush]")
{
    auto s = test_tip(SB::Tip::Fill);
    s.hit.z() = 4.;
    s.normal = -Vec3d::UnitZ();
    auto spans = [](int x,int) -> SB::Column {
        if (x == 2) return {{0.,1.},{4.,6.},{8.,9.}};
        if (x == 3) return {{0.,2.},{4.5,6.}};
        if (x == 4) return {{8.,9.}};
        return {};
    };
    Draft::Mask cells;
    REQUIRE(SB::stamp(s, [](Cell){ return true; }, spans, cells) == SB::Result::Added);
    CHECK(cells.count({2,2,2}) == 1);
    CHECK(cells.count({2,2,7}) == 1);
    CHECK(cells.count({3,2,8}) == 1);
    for (Cell c : cells) {
        REQUIRE(c[0] >= 2);
        REQUIRE(c[0] <= 3);
        CHECK(c[2] >= (c[0] == 2 ? 2 : 4));
        CHECK(c[2] <= (c[0] == 2 ? 7 : 8));
    }
    s.hit.z() = 1.;
    s.normal = Vec3d::UnitZ();
    Draft::Mask floor;
    SB::stamp(s, [](Cell){ return true; }, spans, floor);
    CHECK(floor == cells);
}

TEST_CASE("Fill starts on the plate when there is no floor and refuses empty sky", "[SolubleBrush]")
{
    auto s = test_tip(SB::Tip::Fill);
    s.hit.z() = 3.25;
    s.normal = -Vec3d::UnitZ();
    Draft::Mask cells;
    auto allow = [](Cell){ return true; };
    CHECK(SB::stamp(s, allow, [](int,int){ return SB::Column{}; }, cells) == SB::Result::NoRoof);
    REQUIRE(cells.empty());
    SB::Column spans{{4.,6.},{3.25,5.},{3.75,4.5}};
    SB::merge_intervals(spans);
    REQUIRE(spans.size() == 1);
    CHECK(SB::stamp(s, allow, [&](int,int){ return spans; }, cells) == SB::Result::Added);
    CHECK(cells.count({2,2,0}) == 1);
    CHECK(cells.count({2,2,5}) == 1);
    CHECK_FALSE(cells.count({2,2,6}));
}
} // namespace
