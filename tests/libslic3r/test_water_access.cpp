#include <catch2/catch_test_macros.hpp>
#include "libslic3r/Support/WaterAccess.hpp"

#include <array>
#include <cstddef>
#include <set>
#include <vector>

using Slic3r::SupportRemoval::Cell;
using Slic3r::SupportRemoval::Water::find_route;

TEST_CASE("A soluble channel turns around walls and drains from the lowest face", "[WaterAccess]")
{
    const std::vector<Cell> fill{{0,0,3}, {0,0,2}};
    const std::vector<Cell> drain{{1,0,2}, {1,1,2}, {1,1,1}, {2,1,1}};
    std::set<Cell> open(drain.begin(), drain.end());
    open.insert({0,0,4});
    size_t budget = 512;
    auto route = find_route(fill, [&](Cell c){ return open.count(c); },
        [&](Cell c, bool){ return c == drain.back() || c[2] == 4; }, budget);
    CHECK(route.drains);
    CHECK(route.extension == drain);
    CHECK(route.source == fill.back());
    CHECK_FALSE(route.limited);
}

TEST_CASE("An uphill opening provides access but requires tilting to drain", "[WaterAccess]")
{
    const std::vector<Cell> fill{{0,0,0}};
    size_t budget = 128;
    auto route = find_route(fill, [](Cell c){ return c[2] > 0; },
        [](Cell c, bool drain){ return !drain && c[2] == 2; }, budget);
    CHECK_FALSE(route.drains);
    CHECK(route.extension.size() == 2);
}

TEST_CASE("Touching a corner or reaching the search limit never proves water access", "[WaterAccess]")
{
    const std::vector<Cell> fill{{0,0,1}};
    size_t budget = 60;
    auto diagonal = find_route(fill, [](Cell c){ return c[0] == 1 && c[1] == 1; },
        [](Cell, bool){ return true; }, budget);
    CHECK(diagonal.extension.empty());
    CHECK_FALSE(diagonal.limited);
    auto sealed = find_route(fill, [](Cell){ return true; },
        [](Cell, bool){ return false; }, budget);
    CHECK(sealed.limited);
    CHECK(sealed.extension.empty());
    CHECK(budget == 0);
}

TEST_CASE("Disconnected regions stay separate when finding a water channel", "[WaterAccess]")
{
    std::set<Cell> remaining{{0,0,0}, {1,0,0}, {2,1,0}, {2,1,1}};
    const auto first = Slic3r::SupportRemoval::take_component(remaining, *remaining.begin());
    REQUIRE(first.size() == 2);
    REQUIRE(remaining.size() == 2);
    const auto second = Slic3r::SupportRemoval::take_component(remaining, *remaining.begin());
    CHECK(second.size() == 2);
    CHECK(remaining.empty());
}

namespace {
namespace Water = Slic3r::SupportRemoval::Water;
bool no_exit(Cell, bool) { return false; }
bool no_passage(Cell, Cell) { return false; }
bool not_solid(Cell) { return false; }
}

TEST_CASE("Water reaches the whole soluble mass from one diagonal outlet", "[WaterAccess]")
{
    // Touching and overlapping strokes share one component, regardless of owner.
    std::set<Cell> cells{{0,0,1},{1,0,1},{1,0,1},{2,0,1}};
    auto region=Slic3r::SupportRemoval::take_component(cells,*cells.begin());
    REQUIRE(region.size()==3);
    size_t budget=128;
    auto outlet=[](Cell p,bool diagonal){ return diagonal && p[0]==4; };
    CHECK(Water::assess(region,outlet,no_passage,not_solid,budget)==Water::Access::Open);
    CHECK(budget==128);
}

TEST_CASE("An existing winding air passage needs no added filament", "[WaterAccess]")
{
    const std::vector<Cell> region{{0,0,1}};
    const std::set<Cell> air{{1,0,2},{1,1,2},{1,2,2},{1,2,3}};
    size_t budget=256;
    auto outlet=[](Cell p,bool){ return p==Cell{1,2,3}; };
    auto passage=[&](Cell,Cell p){ return air.count(p)!=0; };
    CHECK(Water::assess(region,outlet,passage,not_solid,budget)==Water::Access::Open);
}

TEST_CASE("Water can travel below the first layer once the plate is removed", "[WaterAccess]")
{
    size_t budget=128;
    auto below=[](Cell p,bool){ return p[2]<0; };
    auto down=[](Cell,Cell p){ return p[2]<0; };
    CHECK(Water::assess({{0,0,0}},below,down,not_solid,budget)==Water::Access::Open);
}

TEST_CASE("Only a complete permanent barrier proves a sealed fill", "[WaterAccess]")
{
    const std::vector<Cell> region{{0,0,1}};
    size_t budget=256;
    auto wall=[](Cell){ return true; };
    CHECK(Water::assess(region,no_exit,no_passage,wall,budget)==Water::Access::Sealed);
    auto partial=[](Cell p){ return p[2]>0; };
    CHECK(Water::assess(region,no_exit,no_passage,partial,budget)==Water::Access::Uncertain);
    budget=1;
    CHECK(Water::assess(region,no_exit,no_passage,wall,budget)==Water::Access::Uncertain);
}

TEST_CASE("A thin wall may separate adjacent soluble cells", "[WaterAccess]")
{
    std::set<Cell> cells{{0,0,1},{1,0,1}};
    const auto region=Slic3r::SupportRemoval::take_component(cells,*cells.begin(),no_passage);
    CHECK(region.size()==1);
    CHECK(cells.size()==1);
}

TEST_CASE("An exposed boundary voxel uses the same sample for fill and water checks", "[WaterAccess]")
{
    using Slic3r::SupportRemoval::Water::cell_position;
    using Slic3r::SupportRemoval::Water::sample_position;
    // Local tangent plane of the sloped face at Moonwalk fill 157.
    const auto outside = [](const std::array<double,3> &point) {
        return (point[0]-110.0242150583)*.4764933013 -
               (point[1]-162.5827592751)*.0283508942 +
               (point[2]-12.3670425400)*.8787208662 > 0.;
    };
    const Cell edge{220,325,24};
    const auto placed = cell_position(edge,.5);
    const auto probe = sample_position({440,650,48},.5);
    CHECK_FALSE(outside({110.25,162.75,12.25}));
    CHECK(outside(placed));
    CHECK(placed == probe);
    std::set<Cell> cells{edge,{221,325,24},{220,324,24},{220,325,25}};
    // A linear segment between two points in the exterior half space
    // never crosses the plane. The model on the opposite side still blocks.
    const auto connected = [&](Cell a, Cell b) {
        return outside(cell_position(a,.5)) && outside(cell_position(b,.5));
    };
    const auto group = Slic3r::SupportRemoval::take_component(cells,edge,connected);
    CHECK(group.size()==4);
    CHECK_FALSE(connected(edge,{220,325,23}));
    size_t budget=128;
    const auto outlet = [&](Cell c,bool){ return outside(sample_position(c,.5)); };
    CHECK(Slic3r::SupportRemoval::Water::assess({edge},outlet,no_passage,not_solid,budget)==
          Slic3r::SupportRemoval::Water::Access::Open);
}
