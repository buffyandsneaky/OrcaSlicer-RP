#include "libslic3r/Support/AutomaticSupport.hpp"
#include "libslic3r/Support/TreeSupportCommon.hpp"
#include "libslic3r/libslic3r.h"
#include <memory>
#include "libslic3r/Support/SupportDraftProject.hpp"
#include "libslic3r/Support/ConnectedCells.hpp"
#include "libslic3r/Support/FillProposal.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/Support/SupportRemoval.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/Machine.hpp"
#include "libslic3r/Point.hpp"
#include "test_helpers.hpp"
#include "test_utils.hpp"
#include <fstream>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <utility>
#include <vector>
#include <cstdlib>
#include <chrono>
#include <map>
#include <set>
#include <iostream>

using namespace Slic3r;
using namespace Slic3r::SupportRemoval;

namespace {
Segment line(float x, float y, float x2, float y2, unsigned layer, bool support = true)
{
    return {x, y, x2, y2, 0.2f * (layer + 1), .2f, .4f, layer, support};
}

Report review(Input input)
{
    std::atomic<bool> cancel{false};
    return analyze(std::move(input), cancel);
}
}

TEST_CASE("Quick erase follows connected visible draft cells and accumulates only the previewed stroke", "[SupportRemoval][FillProposal]")
{
    const Draft::Mask cells{{0,0,0},{1,0,0},{2,0,0},{3,0,0},{1,1,0},{0,0,2}};
    auto visible=[](Cell c) { return c[1]==0; };
    Draft::Mask stroke;
    Draft::erase_patch(cells,{0,0,1},2.,visible,stroke);
    CHECK(stroke.empty());
    Draft::erase_patch(cells,{0,0,0},Draft::pitch,visible,stroke);
    CHECK(stroke==Draft::Mask{{0,0,0},{1,0,0}});
    Draft::erase_patch(cells,{3,0,0},Draft::pitch,visible,stroke);
    CHECK(stroke.size()==4);
    stroke.clear();
    Draft::erase_patch(cells,{0,0,0},2.,visible,stroke);
    CHECK(stroke.size()==4);
    CHECK_FALSE(stroke.count({0,0,2}));
    CHECK_FALSE(stroke.count({1,1,0}));
    CHECK(cells.size()==6);
}

TEST_CASE("A click in air fills the space between a sloping hand and brim and stops at the lip", "[SupportRemoval][FillProposal]")
{
    auto walls=[](Cell c) {
        return c[2]==0 || (c[2]==6+(c[0]>2) && c[1]>=-6 && c[1]<=8 && c[0]<=12);
    };
    auto gap=Draft::find_gap({.25,-6.,1.75},{0.,1.,0.},12.,6.,walls);
    REQUIRE(gap.span>0.);
    REQUIRE(gap.axis==Cell{0,0,1});
    const auto one=Draft::fill_gap(gap,3.,4.,6.,6.,walls);
    REQUIRE_FALSE(one.cells.empty());
    for (int z=1;z<7;++z) CHECK(one.cells.count({4,0,z})==1);
    for (Cell c:one.cells) {
        CHECK_FALSE(walls(c));
        CHECK(c[1]>=-6);
        CHECK(c[1]<=8);
    }
    auto narrow=Draft::fill_gap(gap,3.,1.,1.,6.,walls);
    CHECK(narrow.cells.size()<one.cells.size());
    auto next=Draft::find_gap({4.25,-6.,1.75},{0.,1.,0.},12.,6.,walls);
    auto more=Draft::fill_gap(next,3.,4.,6.,6.,walls);
    CHECK(Draft::touches(one.cells,more.cells));
    CHECK(more.cells.count({12,0,3})==1);
    CHECK(more.cells.count({13,0,3})==0);
}

TEST_CASE("An open side or an intervening wall cannot seed a hidden pocket", "[SupportRemoval][FillProposal]")
{
    auto walls=[](Cell c){return c[1]==0 || (c[1]>1 && (c[2]==0 || c[2]==6));};
    const auto miss=Draft::find_gap({0.,-6.,1.5},{0.,1.,0.},12.,8.,walls);
    CHECK_FALSE(miss.span>0.);
    auto divider=[](Cell c){return c[0]==2 || c[2]==0 || c[2]==5;};
    Draft::Gap a{{0,0,2},{0,0,1},{0.,-1.,0.},2.}, b=a;
    b.seed[0]=4;
    auto left=Draft::fill_gap(a,5.,2.,3.,6.,divider);
    auto right=Draft::fill_gap(b,5.,2.,3.,6.,divider);
    REQUIRE_FALSE(left.cells.empty());
    REQUIRE_FALSE(right.cells.empty());
    CHECK_FALSE(Draft::touches(left.cells,right.cells));
    for (Cell c:left.cells) CHECK(c[0]<2);
}

TEST_CASE("Support overlap highlights only crossing intervals and leaves original deposits intact", "[SupportRemoval][FillProposal]")
{
    const Draft::Mask cells{{0,0,4},{1,0,4},{3,0,4}};
    Draft::Coverage coverage(cells);
    auto p=line(-1,.25,3,.25,11);
    auto spans=[&] {
        std::vector<std::pair<int,int>> result;
        coverage.overlaps(p,[&](double a,double b) {result.emplace_back(int(std::round(a*8)),int(std::round(b*8)));});
        return result;
    };
    const std::vector<std::pair<int,int>> expected{{2,4},{5,6}};
    CHECK(spans()==expected);
    CHECK(spans()==expected);
    std::swap(p.x,p.x2);
    const std::vector<std::pair<int,int>> reverse{{2,3},{4,6}};
    CHECK(spans()==reverse);
    p.z+=1;
    CHECK(spans().empty());
    p=line(-1,.25,3,.25,11,false);
    CHECK(spans().empty());
}

TEST_CASE("A local suggestion follows deposited support along an open sleeve and stops at the mouth", "[SupportRemoval][FillProposal]")
{
    const Draft::Point3 at{.25,.25,2.25};
    std::vector<Segment> paths{line(-30,.25,30,.25,11)};
    auto beads=Draft::footprints(paths,at,5.,.2);
    REQUIRE(beads.count({0,0,4})==1);
    CHECK(beads.count({20,0,4})==0);
    auto sleeve=[](Cell c) { return c[0]<=3 && std::abs(c[1])==2; };
    auto limited=Draft::propose(beads,at,5.,sleeve,true);
    REQUIRE_FALSE(limited.open_site);
    CHECK(limited.opening_limited);
    REQUIRE(limited.cells.count({0,0,4})==1);
    for (auto c:limited.cells) {
        CHECK_FALSE(sleeve(c));
        CHECK(c[0]<=3);
    }
    auto released=Draft::propose(beads,at,5.,sleeve,false);
    CHECK(released.cells.count({5,0,4})==1);
}

TEST_CASE("A wall splits two suggestions seeded from one connected support group", "[SupportRemoval][FillProposal]")
{
    const std::vector<Segment> paths{line(-9,.25,9,.25,11)};
    auto divider=[](Cell c) { return c[0]==0; };
    auto fill=[&](double x, double reach) {
        Draft::Point3 at{x,.25,2.25};
        return Draft::propose(Draft::footprints(paths,at,reach,.2),at,reach,divider,true).cells;
    };
    auto first=fill(-1.25,4.);
    auto second=fill(1.25,4.);
    REQUIRE_FALSE(first.empty());
    REQUIRE_FALSE(second.empty());
    CHECK(first.size()>fill(-1.25,1.).size());
    for (Cell c:first) CHECK(c[0]<0);
    for (Cell c:second) CHECK(c[0]>0);
}

TEST_CASE("An uncertain open gap proposes only nearby deposits and excludes blocked seeds", "[SupportRemoval][FillProposal]")
{
    const Draft::Point3 at{0.,0.,2.2};
    auto beads=Draft::footprints({line(-1,.2,1,.2,11)},at,3.,.2);
    auto gap=Draft::propose(beads,at,3.,[](Cell){return false;},true);
    REQUIRE_FALSE(gap.cells.empty());
    CHECK(gap.open_site);
    CHECK(gap.cells==beads);
    CHECK(Draft::propose(beads,at,3.,[](Cell){return true;},true).cells.empty());
}

TEST_CASE("A directly picked recessed wall follows the opening and the user's depth boundary", "[SupportRemoval][FillProposal]")
{
    const Draft::Point3 at{.25,.25,1.}, direction{0.,0.,1.};
    auto sleeve=[](Cell c) { return c[2]<2 || (c[2]<8 && std::abs(c[0])==3); };
    auto fill=Draft::recess(at,direction,5.,5.,sleeve,true);
    auto trimmed=Draft::recess(at,direction,5.,1.,sleeve,true);
    REQUIRE_FALSE(trimmed.cells.empty());
    CHECK(fill.cells.size()>trimmed.cells.size());
    CHECK(fill.opening_limited);
    for (Cell c:fill.cells) {
        CHECK_FALSE(sleeve(c));
        CHECK(std::abs(c[0])<3);
        CHECK(c[2]<8);
    }
    for (Cell c:trimmed.cells) CHECK(Draft::middle(c[2])<=2.);
}

TEST_CASE("The wall probe can see past the fill extent without growing the draft past it", "[SupportRemoval][FillProposal]")
{
    const Draft::Point3 at{.25,.25,2.25};
    auto beads=Draft::footprints({line(-10,.25,10,.25,11)},at,4.,.2);
    auto hand=[](Cell c) { return c[2]==5 || c[2]==-5; };
    auto fill=Draft::propose(beads,at,4.,hand,true);
    REQUIRE_FALSE(fill.open_site);
    REQUIRE(fill.cells.size()>1);
    for (Cell c:fill.cells) {
        CHECK_FALSE(hand(c));
        CHECK(c[0]*c[0]+c[1]*c[1]+(c[2]-4)*(c[2]-4)<=64);
    }
}

TEST_CASE("A picked fill stops before wrapping around a lip into an exterior crease", "[SupportRemoval][FillProposal]")
{
    const Draft::Point3 at{.25,.25,0.}, direction{0.,0.,1.};
    auto fold=[](Cell c) {
        return c[2]<0 || std::abs(c[1])==2 || (c[0]==2 && c[2]<3);
    };
    auto fill=Draft::recess(at,direction,4.,4.,fold,true);
    auto free=Draft::recess(at,direction,4.,4.,fold,false);
    REQUIRE(fill.cells.count({0,0,1})==1);
    CHECK(fill.cells.count({4,0,1})==0);
    CHECK(free.cells.count({4,0,1})==1);
    CHECK(fill.opening_limited);
}

TEST_CASE("The Preview groups touching support and preserves physical height gaps", "[SupportRemoval]")
{
    Input input;
    input.paths = {line(0,0,5,0,3), line(0,0,5,0,0), line(0,0,5,0,1), line(5,0,5,2,1)};
    auto report = review(input);
    REQUIRE(report.findings.size() == 2);
    const auto &piece = report.findings.front();
    CHECK(piece.paths.size() == 3);
    CHECK(piece.first_layer == 0);
    CHECK(piece.last_layer == 1);
    CHECK(piece.clear == 63);
    CHECK(piece.exposed);
    CHECK_FALSE(piece.contact);
}

TEST_CASE("A sleeve blocks lateral pulls and a pair of caps blocks vertical pulls", "[SupportRemoval]")
{
    const bool caps = GENERATE(false, true);
    Input input;
    input.paths = {line(-1,0,1,0,1), line(-4,-4,4,-4,1,false), line(-4,4,4,4,1,false),
                   line(-4,-4,-4,4,1,false), line(4,-4,4,4,1,false)};
    if (caps) {
        input.paths.push_back(line(-2,0,2,0,0,false));
        input.paths.push_back(line(-2,0,2,0,2,false));
    }
    const Report report = review(input);
    REQUIRE(report.findings.size() == 1);
    const auto &piece = report.findings.front();
    CHECK(piece.clear == (caps ? 0 : 48));
    CHECK(piece.constriction);
    CHECK_FALSE(piece.exposed);
    CHECK(piece.contact == caps);
    CHECK(piece.thin_contact == caps);
}

TEST_CASE("A single blocked branch rules out a straight pull for its connected trunk", "[SupportRemoval]")
{
    Input input;
    input.paths = {line(0,0,3,0,0),line(0,0,0,3,0),line(6,2,6,4,0,false)};
    const auto report = review(input);
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings[0].clear == 61);
    CHECK(report.findings[0].exposed);
}

TEST_CASE("Two separate cuffs remain selectable along a single support path", "[SupportRemoval]")
{
    Input input;
    input.paths = {line(0,0,30,0,0), line(2,-1,2,1,1,false), line(28,-1,28,1,1,false)};
    input.paths.front().filament = 3;
    const auto report = review(input);
    REQUIRE(report.findings.size() == 1);
    const auto &group = report.findings.front();
    REQUIRE(group.regions.size() == 2);
    for (const auto &r : group.regions) {
        CHECK(r.kind == Region::Delicate);
        REQUIRE(r.path < group.paths.size());
        CHECK(group.paths[r.path].filament == 3);
    }
    CHECK(group.regions[1].point[0] - group.regions[0].point[0] > 20.f);
}

TEST_CASE("A cancelled inspection returns no usable findings", "[SupportRemoval]")
{
    Input input;
    input.paths.push_back(line(0,0,1,0,0));
    std::atomic<bool> cancel{true};
    auto report = analyze(std::move(input), cancel);
    CHECK(report.cancelled);
    CHECK(report.findings.empty());
}

TEST_CASE("The focus stays on the support side of the gap and favors the interface", "[SupportRemoval]")
{
    Input input;
    input.paths = {line(1,0,1,0,0), line(1,0,1,0,1), line(1,0,2,0,2,false)};
    input.paths[1].is_interface = true;
    const auto report = review(input);
    REQUIRE(report.findings.size() == 1);
    const auto &piece = report.findings.front();
    CHECK(piece.at_interface);
    CHECK(piece.focus_layer == 1);
    CHECK(piece.attachment[2] == input.paths[1].z);
    CHECK(piece.grip_layer == 0);
    CHECK(piece.paths.size() == 2);
}

TEST_CASE("Support use counts deposited roles and excludes purge and unused soluble slots", "[SupportRemoval]")
{
    const int soluble_slot = GENERATE(0, 1, 2);
    auto config = Test::multifilament_config(3);
    config.set_deserialize_strict({{"filament_type", "PLA;PETG;PLA"},
        {"filament_soluble", soluble_slot == 0 ? "1,0,0" : soluble_slot == 1 ? "0,1,0" : "0,0,1"}});
    GCodeProcessor processor;
    processor.set_machine(Machine{});
    FullPrintConfig full;
    full.apply(config);
    full.filament_map.values = {1,1,1};
    processor.apply_config(full);
    processor.initialize("support-use.gcode");
    processor.initialize_result_moves();
    processor.process_buffer("G90\nM83\nT0\nG1 X0 Y0 Z0.2 F1200\n;TYPE:Support\nG1 X5 E0.3\n"
                             ";TYPE:Support transition\nG1 Y5 E0.3\nT1\n;TYPE:Support interface\n"
                             "G1 X0 E0.3\nT2\nG1 X2\n;TYPE:Prime tower\nG1 X5 E0.2\n");
    processor.finalize(false);
    GCodeProcessorResult copy;
    copy = processor.get_result();
    auto &use = copy.support_use;
    REQUIRE(use.slots.size() >= 3);
    CHECK(use.slots[0].body == 1);
    CHECK(use.slots[0].transition == 1);
    CHECK(use.slots[1].interface_paths == 1);
    CHECK_FALSE(use.slots[2].used());
    CHECK(use.requires_water_check() == (soluble_slot != 2));
    CHECK(snapshot(copy).paths.size() == 3);
    copy.lines_ends = {12, 25};
    copy.overhang_line_profiles.push_back({Vec3f::Zero(), Vec3f::UnitX(), {{1, 0.f}, {2, 100.f}}});
    const auto *moves = copy.moves.data();
    const auto *offsets = copy.lines_ends.data();
    const auto *profiles = copy.overhang_line_profiles.data();
    GCodeProcessorResult plate;
    plate = std::move(copy);
    CHECK(plate.moves.data() == moves);
    CHECK(plate.lines_ends.data() == offsets);
    CHECK(plate.overhang_line_profiles.data() == profiles);
    REQUIRE(plate.support_use.slots.size() >= 3);
    CHECK(plate.support_use.slots[1].interface_paths == 1);
    CHECK(plate.support_use.requires_water_check() == (soluble_slot != 2));
    plate.reset();
    CHECK(plate.moves.capacity() == 0);
    CHECK(plate.lines_ends.capacity() == 0);
    CHECK(plate.overhang_line_profiles.capacity() == 0);
    CHECK(plate.support_use.slots.empty());
    CHECK(snapshot(processor.get_result()).paths.size() == 3);
}

TEST_CASE("A marked part is identified by its footprint with the emitted filament", "[SupportRemoval]")
{
    GCodeProcessor processor;
    processor.set_machine(Machine{});
    auto config = Test::multifilament_config(2);
    config.set_deserialize_strict({{"filament_soluble", "0,1"}});
    FullPrintConfig full;
    full.apply(config);
    full.filament_map.values = {1,1};
    processor.apply_config(full);
    processor.initialize("marked-part.gcode");
    processor.initialize_result_moves();
    processor.process_buffer("G90\nM83\nT1\nG1 X0 Y0 Z0.2 F1200\n;TYPE:Outer wall\n"
                             "G1 X2 E0.1\nG1 X9\nG1 X12 E0.2\nT0\nG1 X1 Y1\nG1 X2 E0.1\n");
    processor.finalize(false);
    const auto &source = processor.get_result();
    CHECK_FALSE(source.support_use.requires_water_check());
    const auto use = usage_in_part(source, {{0.f, .2f, ExPolygon{Point::new_scale(-1,-1), Point::new_scale(3,-1),
                                                        Point::new_scale(3,2), Point::new_scale(-1,2)}}});
    REQUIRE(use.slots.size() >= 2);
    CHECK(use.slots[1].sacrificial == 1);
    CHECK(use.slots[0].sacrificial == 1);
    CHECK(use.requires_water_check());
}

TEST_CASE("Adjacent marked and permanent parts keep distinct attribution with a shared filament", "[SupportRemoval]")
{
    GCodeProcessor processor;
    processor.set_machine(Machine{});
    processor.initialize("adjacent.gcode");
    processor.initialize_result_moves();
    processor.process_buffer("G90\nM83\nG1 X0 Y1 Z0.2 F1200\n;TYPE:Outer wall\n"
                             "G1 X2 E0.15\nG1 X4 E0.15\n");
    processor.finalize(false);
    auto section = [](int x) {
        return Footprint{0.f, .2f, ExPolygon{Point::new_scale(x,0),Point::new_scale(x+2,0),
                                            Point::new_scale(x+2,2),Point::new_scale(x,2)}};
    };
    const auto &result = processor.get_result();
    for (const auto &part : {section(0),section(2)}) {
        const auto use = usage_in_part(result,{part});
        REQUIRE_FALSE(use.slots.empty());
        CHECK(use.slots[0].sacrificial == 1);
    }
    CHECK(usage_in_part(result,{section(0),section(2)}).slots.at(0).sacrificial == 2);
}

TEST_CASE("A local flood stops at a wall and cannot cross a corner", "[SupportRemoval]")
{
    std::set<Cell> domain{{0,0,0},{1,0,0},{1,0,1},{2,1,1},{5,0,0}};
    CHECK(take_component(domain,{0,0,0}).size() == 3);
    CHECK(domain.size() == 2);
    CHECK(take_component(domain,{1,0,0}).empty());
}

TEST_CASE("A finished pocket distinguishes an open route, a removable plug and a permanent cap", "[SupportRemoval]")
{
    // Idealized 7x7x7 assembly. Empty outside shell, permanent interior
    // except the vertical passage and side pocket. An explicit exterior
    // seed is required even if a local editing box would cut the wall.
    const int obstruction = GENERATE(0,1,2);
    const Cell entry{3,3,5}, source{0,0,0}, first{3,3,3}, second{3,4,3}, sealed{2,2,2};
    std::set<Cell> domain{{3,3,4},first,second,sealed};
    for (int x=0; x<7; ++x)
        for (int y=0; y<7; ++y)
            for (int z=0; z<7; ++z)
                if (x==0 || x==6 || y==0 || y==6 || z==0 || z==6) domain.insert({x,y,z});
    if (obstruction==0) domain.insert(entry);
    auto check = [&](bool after_removal) {
        auto passable = domain;
        if (after_removal && obstruction==1) passable.insert(entry);
        auto connected = take_component(passable,source);
        const bool wet = (obstruction==0 || (obstruction==1 && after_removal));
        for (const auto &p : {first,second})
            CHECK((std::find(connected.begin(),connected.end(),p) != connected.end()) == wet);
        CHECK(passable.count(sealed) == 1);
    };
    check(false);
    check(true);
}

TEST_CASE("A real overhang slice provides conventional supports without requiring water analysis", "[SupportRemoval]")
{
    Print print;
    Model model;
    Test::init_print({Test::TestMesh::overhang},print,model,{{"enable_support",1},
        {"support_type","normal(auto)"},{"support_threshold_angle",30},{"layer_height",0.2}});
    GCodeProcessorResult result;
    Test::gcode(print, &result);
    REQUIRE_FALSE(result.support_use.slots.empty());
    CHECK(result.support_use.slots[0].supports() > 0);
    CHECK_FALSE(result.support_use.requires_water_check());
    CHECK_FALSE(review(snapshot(result)).findings.empty());
}

TEST_CASE("A fresh slice uses the emitted support interface filament only when assigned", "[SupportRemoval]")
{
    const bool assign = GENERATE(false, true);
    auto config = Test::multifilament_config(2, {
        {"enable_prime_tower", 0}, {"enable_support", 1}, {"support_filament", 1},
        {"support_interface_filament", assign ? 2 : 1}, {"filament_soluble", "0,1"},
        {"support_type","normal(auto)"}, {"support_threshold_angle",30}});
    Print print;
    Model model;
    Test::init_print({Test::TestMesh::overhang}, print, model, config);
    GCodeProcessorResult result;
    Test::gcode(print, &result);
    REQUIRE(result.support_use.slots.size() >= 2);
    CHECK(result.support_use.slots[0].body > 0);
    CHECK(result.support_use.slots[assign ? 1 : 0].interface_paths > 0);
    CHECK(result.support_use.slots[1].used() == assign);
    CHECK(result.support_use.requires_water_check() == assign);
}

TEST_CASE("A stock soluble material name is a candidate even if the inherited flag is false", "[SupportRemoval]")
{
    SupportUse use;
    use.slot(1).material = GENERATE("BVOH", "PVA");
    CHECK_FALSE(use.requires_water_check());
    use.slot(1).transition++;
    CHECK(use.requires_water_check());
}

TEST_CASE("Bambu Studio reference slices retain the configuration integrity checks", "[SupportRemoval]")
{
    ScopedTemporaryFile file(".gcode");
    const bool complete = GENERATE(false, true);
    std::ofstream out(file.string());
    out << "; HEADER_BLOCK_START\n; BambuStudio 02.09.02.65\n; CONFIG_BLOCK_START\n";
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    for (const auto &key : config.keys())
        out << "; " << key << " = " << config.opt_serialize(key) << "\n";
    if (complete) out << "; CONFIG_BLOCK_END\n";
    out.close();
    DynamicPrintConfig loaded;
    if (complete)
        REQUIRE_NOTHROW(loaded.load_from_gcode_file(file.string(), ForwardCompatibilitySubstitutionRule::EnableSilent));
    else
        REQUIRE_THROWS(loaded.load_from_gcode_file(file.string(), ForwardCompatibilitySubstitutionRule::EnableSilent));
}

TEST_CASE("Review a local reference slice without modifying its G-code", "[.][SupportRemovalBenchmark]")
{
    const char *file = std::getenv("ORCA_REFERENCE_GCODE");
    if (!file) SKIP("Set ORCA_REFERENCE_GCODE to a reference G-code path.");
    using Clock = std::chrono::steady_clock;
    GCodeProcessor proc;
    const auto start = Clock::now();
    proc.process_file(file);
    const auto parsed = Clock::now();
    const auto &source = proc.get_result();
    auto input = snapshot(source);
    const auto captured = Clock::now();
    std::cout << "moves=" << source.moves.size() << " paths=" << input.paths.size()
              << " soluble=" << source.support_use.requires_water_check() << " unknown=" << source.support_use.mapping_uncertain << std::endl;
    const auto report = review(std::move(input));
    const auto done = Clock::now();
    auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b-a).count(); };
    std::cout << "parse_ms=" << ms(start,parsed) << " capture_ms=" << ms(parsed,captured) << " review_ms=" << ms(captured,done)
              << " pieces=" << report.findings.size() << " pitch=" << report.pitch << " omitted=" << report.skipped
              << " unidentified=" << report.unknown
              << " blocked=" << std::count_if(report.findings.begin(),report.findings.end(),[](const Finding &f){return !f.clear;})
              << " thin=" << std::count_if(report.findings.begin(),report.findings.end(),[](const Finding &f){return f.thin_contact;})
              << std::endl;
    std::map<std::pair<int, int>,std::set<unsigned>> layers;
    std::map<std::pair<int, int>,size_t> runs;
    size_t extracted = 0, grouped = 0;
    int last_role = -1, last_slot = -1;
    unsigned last_layer = 0;
    Vec3f previous = Vec3f::Zero();
    for (const auto &m : source.moves) {
        if (m.internal_only) continue;
        const Vec3f from = std::exchange(previous, m.position);
        if (m.type != EMoveType::Extrude || m.delta_extruder <= 0.f) continue;
        if (is_support(m.extrusion_role)) {
            if (from.x() == m.position.x() && from.y() == m.position.y())
                std::cout << "point deposit line " << m.gcode_id << " E " << m.delta_extruder << std::endl;
            const auto key = std::make_pair(int(m.extrusion_role),int(m.extruder_id));
            layers[key].insert(m.layer_id+1);
            if (last_role != key.first || last_slot != key.second || last_layer != m.layer_id)
                ++runs[key];
            ++extracted;
        }
        last_role = int(m.extrusion_role);
        last_slot = int(m.extruder_id);
        last_layer = m.layer_id;
    }
    for (auto &p : layers)
        std::cout << "role=" << p.first.first << " slot=" << p.first.second+1 << " layers=" << p.second.size()
                  << " passes=" << runs[p.first] << " 80=" << p.second.count(80) << " 417=" << p.second.count(417) << std::endl;
    size_t regions = 0;
    for (const auto &piece : report.findings) {
        grouped += piece.paths.size();
        regions += piece.regions.size();
        for (const auto &r : piece.regions) REQUIRE(r.path < piece.paths.size());
    }
    std::cout << "regional observations=" << regions << std::endl;
    size_t attributed = 0;
    for (const auto &s : source.support_use.slots) attributed += s.supports();
    CHECK(attributed == extracted);
    CHECK(extracted > 0);
    CHECK(grouped == extracted);
    CHECK_FALSE(report.cancelled);
}

TEST_CASE("Preferred organic slope stays in the allowed range for vertical branches", "[SupportRemoval]")
{
    using TreeSupport3D::preferred_branch_angle;
    CHECK(preferred_branch_angle(10., 0.) == 0.);
    CHECK(preferred_branch_angle(85., EPSILON / 2.) == 0.);
    CHECK(preferred_branch_angle(30., 1.) == 30. * M_PI / 180.);
    CHECK(preferred_branch_angle(85., 1.) == 1. - EPSILON);
}

TEST_CASE("Shared filament crossing a short owned interval counts once per owner", "[SupportRemoval]")
{
    GCodeProcessor processor;
    processor.set_machine(Machine{});
    processor.initialize("crossing.gcode");
    processor.initialize_result_moves();
    processor.process_buffer("G90\nM83\nG1 X0 Y1 Z0.2 F1200\n;TYPE:Outer wall\nG1 X8 E0.6\n");
    processor.finalize(false);
    auto part = [](int x) {
        return Footprint{0.f,.2f,ExPolygon{Point::new_scale(x,0),Point::new_scale(x+2,0),
            Point::new_scale(x+2,2), Point::new_scale(x,2)}};
    };
    const auto &r = processor.get_result();
    CHECK(usage_in_part(r,{part(0)}).slots.at(0).sacrificial == 1);
    CHECK(usage_in_part(r,{part(6)}).slots.at(0).sacrificial == 1);
    CHECK(usage_in_part(r,{part(0),part(6)}).slots.at(0).sacrificial == 1);
    CHECK_FALSE(usage_in_part(r,{part(8)}).requires_water_check());
}

TEST_CASE("Draft binding follows unique stock and requires repair after ambiguity", "[SupportRemoval]")
{
    using namespace SupportRemoval::Review;
    Binding b{5,"Custom <PVA>","PVA","abc",{5}};
    std::vector<Binding> stock{b};
    stock.front().slot=3;
    identify(stock);
    CHECK(b.resolve(stock)==3);
    stock.push_back(b);
    identify(stock);
    CHECK(b.resolve(stock)==-1);
    CHECK(stock.back().resolve(stock)==5);
    CHECK(stock.back().resolve({b})==-1);
    CHECK(b.resolve({})==-1);
    CHECK(Binding{}.resolve(stock)==0);
    stock.front().name="Other";
    stock.pop_back();
    CHECK(b.resolve(stock)==-1);
    auto cells=std::make_shared<Cells>(Cells{{-2,1,0},{-2,1,1},{-2,1,3},{2,1,4}});
    const auto j=Json::parse(encode(Patch{"A",b,cells}).dump());
    size_t remaining=cells->size();
    auto p=restore(j,remaining);
    CHECK(p.uid=="A");
    CHECK(p.binding==b);
    CHECK(*p.cells==*cells);
    CHECK(remaining==0);
    CHECK_THROWS(restore(j,remaining));
    CHECK_THROWS(decode(Json::array({2})));
}

TEST_CASE("Removal advice distinguishes conventional, local and widespread removal risks", "[SupportRemoval]")
{
    using namespace SupportRemoval::Review;
    Finding f;
    Region r{};
    r.kind=Region::Attachment;
    CHECK(priority(f,r)==0);
    f.clear=0;
    CHECK(priority(f,r)>0);
    CHECK(recommend(0,0,5,true)==Advice::Conventional);
    CHECK(recommend(1,0,5,true)==Advice::PETG);
    CHECK(recommend(1,0,5,false)==Advice::Local);
    CHECK(recommend(3,3,5,true)==Advice::PVA);
}

// A short support in a recess with a removable lid. A single support cell
// remains after removing the lid only when the lid is non-soluble.
namespace {
SupportRemoval::Input support_pocket(bool open, bool diagonal)
{
    SupportRemoval::Input input;
    auto bead = [&](float x, float y, int z, bool support = false) {
        input.paths.push_back({x,y,x + .05f,y,(z+1)*.5f,.5f,.4f,unsigned(z),support});
    };
    bead(.25f,.25f,2,true);
    for (int z=0; z<=4; ++z)
        for (int x=-2; x<=2; ++x)
            for (int y=-2; y<=2; ++y) {
                if (z==4 && open) continue;
                if (x==2 && y==2 && z==4 && diagonal) continue;
                if (std::abs(x)==2 || std::abs(y)==2 || z==0 || z==4)
                    bead(.25f + .5f*x,.25f + .5f*y,z);
            }
    return input;
}

SupportUse support_stock()
{
    SupportUse stock;
    stock.slot(0).material="PLA";
    stock.slot(1).material="PVA";
    stock.slot(2).material="PETG";
    return stock;
}
}

TEST_CASE("Auto suggest rejects removable support and diagonal exits", "[AutoSuggest]")
{
    std::atomic<bool> cancel{false};
    const auto stock=support_stock();
    auto open=Automatic::suggest(support_pocket(true,false),stock,cancel);
    REQUIRE(open.groups==1);
    CHECK(open.fills.empty());
    auto sloped=Automatic::suggest(support_pocket(false,true),stock,cancel);
    CHECK(sloped.constrained==1);
    CHECK(sloped.fills.empty());
}

TEST_CASE("Auto suggest restricts replacement to the trapped centreline", "[AutoSuggest]")
{
    std::atomic<bool> cancel{false};
    auto input=support_pocket(false,false);
    auto stock=support_stock();
    input.paths[0].filament=2;
    auto result=Automatic::suggest(input,stock,cancel);
    REQUIRE(result.fills.size()==1);
    const Draft::Mask expected{{0,0,2}};
    CHECK(result.fills.front()==expected);
    input.paths[0].filament=1;
    result=Automatic::suggest(input,stock,cancel);
    CHECK(result.fills.empty());
    CHECK(result.soluble_base);
    CHECK_FALSE(result.uncertain);
}

TEST_CASE("Re-evaluate the body after the actual interface and soluble deposits dissolve", "[AutoSuggest]")
{
    std::atomic<bool> cancel{false};
    auto input=support_pocket(false,false);
    auto stock=support_stock();
    input.paths[0].is_interface=true;
    input.paths[0].filament=1;
    input.paths.push_back({.25f,.25f,.30f,.25f,2.f,.5f,.4f,3,true});
    auto result=Automatic::suggest(input,stock,cancel);
    CHECK(result.soluble_interface);
    CHECK_FALSE(result.soluble_base);
    REQUIRE(result.fills.size()==1);
    CHECK(result.fills.front().size()==1);
    for (auto &s:input.paths) if (!s.support && s.z==2.5f) s.filament=1;
    CHECK(Automatic::suggest(input,stock,cancel).fills.empty());
    for (auto &s:input.paths) if (!s.support && s.z==2.5f) s.filament=2;
    input.paths[0].filament=2;
    result=Automatic::suggest(input,stock,cancel);
    REQUIRE(result.fills.size()==1);
    CHECK(result.fills.front().size()==2);
}

TEST_CASE("Never use outdated or uncertain filament data for automatic fills", "[AutoSuggest]")
{
    std::atomic<bool> cancel{false};
    auto input=support_pocket(false,false);
    auto stock=support_stock();
    stock.stale=true;
    CHECK(Automatic::suggest(input,stock,cancel).uncertain);
    stock.stale=false;
    stock.mapping_uncertain=true;
    CHECK(Automatic::suggest(input,stock,cancel).uncertain);
    stock.mapping_uncertain=false;
    input.paths.front().filament=10;
    CHECK(Automatic::suggest(input,stock,cancel).uncertain);
    input.paths.front().filament=0;
    cancel=true;
    CHECK(Automatic::suggest(input,stock,cancel).fills.empty());
}

TEST_CASE("Replace only the obstructed end when the rest fits through the opening", "[AutoSuggest]")
{
    std::atomic<bool> cancel{false};
    auto input=support_pocket(false,false);
    auto stock=support_stock();
    // A one-cell exit above the second half. The first half cannot slide
    // through it without first moving sideways.
    auto &beads=input.paths;
    beads.erase(std::remove_if(beads.begin(),beads.end(),[](const Segment &s){
        return s.z==2.5f && s.x==.25f && s.y==.75f;
    }),beads.end());
    beads.front().y2=.75f;
    auto result=Automatic::suggest(input,stock,cancel);
    REQUIRE(result.fills.size()==1);
    const Draft::Mask expected{{0,0,2}};
    CHECK(result.fills.front()==expected);

    // The trapped end alone becomes soluble interface. The PLA left over
    // has a clear pull, so adding any extra PVA would be a false positive.
    beads.front().y2=.25f;
    beads.front().is_interface=true;
    beads.front().filament=1;
    beads.push_back({.25f,.75f,.30f,.75f,1.5f,.5f,.4f,2,true});
    result=Automatic::suggest(input,stock,cancel);
    REQUIRE(result.groups==1);
    CHECK(result.soluble_interface);
    CHECK(result.fills.empty());
}
