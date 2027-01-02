#include <catch2/catch_approx.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "libslic3r/Config.hpp"
#include "libslic3r/FilamentGroup.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/GCode/ToolOrdering.hpp"
#include "libslic3r/Machine.hpp"
#include "libslic3r/MachineTopology.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintBase.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Support/SolubleFill.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include "test_helpers.hpp"
#include "test_utils.hpp"

#include <boost/filesystem.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/nowide/cstdlib.hpp>

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <ios>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace Slic3r;

namespace {

// What stands under an object's overhang: the kept soluble fill Support Engineering adds to the slicer's input, a
// part the user prints there with the same filament, or nothing but supports.
enum class UnderOverhang { Fill, Part, Nothing };

// One multi-material print on one shipped printer profile.
struct GroupingFixture
{
    const char *name;
    const char *vendor;
    const char *printer;
    int         filaments;
    int         objects;
    // Project and plate settings set on top of the resolved presets, as the GUI or a 3MF would.
    std::vector<std::pair<std::string, std::string>> settings;
    // Slots, 0-based, that get the vendor's first TPU preset compatible with the printer.
    std::vector<int> tpu_slots;
    // Whether the printer reports the filaments it has loaded, as a Bambu printer synced to the GUI does.
    bool loaded_filaments = true;
    // The object placed at the bed's left edge, which only an H2D's left extruder can print; -1 for none.
    int left_edge_object = -1;
    // Whether each extruder has one AMS, as the CLI assumes for an auto-mode multi-extruder print.
    bool ams_units = true;
    // Slot, 1-based, that gets a preset of interface_type and prints the support interface and what stands under the overhang of
    // each object; 0 for plain cubes.
    int interface_slot = 0;
    // One entry per object, the last one for all that follow.
    std::vector<UnderOverhang> under_overhangs = {UnderOverhang::Fill};
    std::string interface_type = "PVA";
    Vec2d       plate_origin   = Vec2d::Zero();
    // Whether all plain cubes but the first one are a single layer high.
    bool        plates         = false;
};

const std::vector<GroupingFixture> &grouping_fixtures()
{
    static const std::vector<GroupingFixture> fixtures = {
        {"h2d_flush", "BBL", "Bambu Lab H2D 0.4 nozzle", 6, 8, {{"filament_map_mode", "Auto For Flush"}}},
        {"h2d_switcher", "BBL", "Bambu Lab H2D 0.4 nozzle", 6, 8, {{"filament_map_mode", "Auto For Flush"}, {"has_filament_switcher", "1"}}},
        // A project saved with the switcher, opened where no AMS was synced.
        {"h2d_switcher_no_ams", "BBL", "Bambu Lab H2D 0.4 nozzle", 6, 8, {{"filament_map_mode", "Auto For Flush"}, {"has_filament_switcher", "1"}}, {}, false, -1, false},
        {"h2d_match", "BBL", "Bambu Lab H2D 0.4 nozzle", 6, 8, {{"filament_map_mode", "Auto For Match"}}},
        {"h2d_manual", "BBL", "Bambu Lab H2D 0.4 nozzle", 6, 8, {{"filament_map_mode", "Manual"}, {"filament_map", "1,2,2,1,2,1"}}},
        {"h2d_tpu", "BBL", "Bambu Lab H2D 0.4 nozzle", 5, 6, {{"filament_map_mode", "Auto For Flush"}}, {3}},
        // A set order on layers 6 and 7, printed by object so the first layer starts from it, with a bottom
        // surface filament so that layer prints two filaments.
        {"h2d_sequence", "BBL", "Bambu Lab H2D 0.4 nozzle", 6, 8,
         {{"filament_map_mode", "Auto For Flush"}, {"other_layers_print_sequence_nums", "1"}, {"other_layers_print_sequence", "6,7,6,5,4,3,2,1"},
          {"bottom_surface_filament_id", "2"},
          {"print_sequence", "by object"}, {"extruder_clearance_radius", "1"}, {"extruder_clearance_height_to_rod", "100"},
          {"extruder_clearance_height_to_lid", "100"}}},
        // The first filament may only print on the right extruder and its object only fits the left one, so the
        // grouping keeps the filament's limit and drops the object's.
        {"h2d_conflict", "BBL", "Bambu Lab H2D 0.4 nozzle", 6, 8, {{"filament_map_mode", "Auto For Flush"}, {"filament_printable", "2,3,3,3,3,3"}}, {}, true, 0},
        // Sixteen used filaments on two extruders are too many for the exhaustive search, so k-medoids runs.
        {"h2d_kmedoids", "BBL", "Bambu Lab H2D 0.4 nozzle", 16, 16, {{"filament_map_mode", "Auto For Flush"}}, {}, false},
        {"h2c_flush", "BBL", "Bambu Lab H2C 0.4 nozzle", 6, 8, {{"filament_map_mode", "Auto For Flush"}}},
        {"h2c_match", "BBL", "Bambu Lab H2C 0.4 nozzle", 6, 8, {{"filament_map_mode", "Auto For Match"}}},
        {"h2c_manual", "BBL", "Bambu Lab H2C 0.4 nozzle", 6, 8, {{"filament_map_mode", "Manual"}, {"filament_map", "1,2,2,1,2,2"}}},
        // Eight filaments need every nozzle, the left one and the six in the rack.
        {"h2c_full_rack", "BBL", "Bambu Lab H2C 0.4 nozzle", 8, 8, {{"filament_map_mode", "Auto For Flush"}}, {}, false},
        // The rack holds two standard and two high-flow hotends, as the printer reports them.
        {"h2c_rack_inventory", "BBL", "Bambu Lab H2C 0.4 nozzle", 6, 8,
         {{"filament_map_mode", "Auto For Flush"}, {"nozzle_volume_type", "Standard,Hybrid"}, {"extruder_nozzle_stats", ";Standard#2|High Flow#2"}}},
        {"a2l", "BBL", "Bambu Lab A2L 0.4 nozzle", 4, 6, {}},
        {"x1c_ams", "BBL", "Bambu Lab X1 Carbon 0.4 nozzle", 4, 6, {}},
        // The fifth filament has no head of its own and prints on the master head.
        {"u1", "Snapmaker", "Snapmaker U1 (0.4 nozzle)", 5, 6, {}, {}, false},
        // Moved right, because the XL's process preset turns the tower 90 degrees about its corner.
        {"xl_5t", "Prusa", "Prusa XL 5T 0.4 nozzle", 5, 6, {{"wipe_tower_x", "100"}}, {}, false},
        {"xplorer_idex", "Vivedino", "Xplorer IDEX 0.4 nozzle", 2, 4, {}, {}, false},
        {"mk4s_mmu3", "Prusa", "Prusa MK4S MMU3 0.4 nozzle", 5, 6, {}, {}, false},
    };
    return fixtures;
}

const char *const PALETTE[] = {"#FF0000", "#00AE42", "#0A2CA0", "#FFFFFF", "#000000", "#F4EE2A", "#FF6A13", "#8E9089",
                               "#A03CF7", "#00B1B7", "#E4BD68", "#7D6556", "#F95D73", "#39541A", "#5F6367", "#C0DF16"};

// A deterministic, uneven purge matrix with one block per extruder, laid out as flush_volumes_matrix stores it.
std::vector<double> flush_matrix(int filaments, int extruders)
{
    std::vector<double> matrix;
    for (int e = 0; e < extruders; ++e)
        for (int from = 0; from < filaments; ++from)
            for (int to = 0; to < filaments; ++to)
                matrix.push_back(from == to ? 0. : 100. + 37. * ((from * 7 + to * 3 + e) % 11));
    return matrix;
}

// The vendor's system presets on top of the filament library's, loaded once per vendor from the shipped profiles.
PresetBundle &vendor_bundle(const std::string &vendor)
{
    static std::map<std::string, std::unique_ptr<PresetBundle>> bundles;
    auto                                                        &bundle = bundles[vendor];
    if (!bundle) {
        auto                          loaded = std::make_unique<PresetBundle>();
        const boost::filesystem::path dir(PROFILES_DIR);
        const auto                    errors = loaded->load_vendors({{PresetBundle::ORCA_FILAMENT_LIBRARY, dir}, {vendor, dir}},
                                                                    ForwardCompatibilitySubstitutionRule::EnableSilent, false)
                                .second;
        INFO("load errors: " << errors);
        REQUIRE(errors.empty());
        bundle = std::move(loaded);
    }
    return *bundle;
}

const Preset *find_filament(PresetBundle &bundle, const std::string &type)
{
    for (const Preset &preset : bundle.filaments)
        if (preset.is_system && preset.is_compatible && preset.config.opt_string("filament_type", 0u) == type)
            return &preset;
    return nullptr;
}

// Slices the fixture into print, with what its agent reports when reported is set, and returns the G-code.
std::string slice_fixture(const GroupingFixture &fixture, Print &print, const ReportedCapabilities *reported = nullptr)
{
    PresetBundle &bundle = vendor_bundle(fixture.vendor);
    // Each fixture starts from a new project.
    bundle.project_config.apply_only(FullPrintConfig::defaults(), bundle.project_config.keys());
    REQUIRE(bundle.printers.select_preset_by_name(fixture.printer, true));
    const DynamicPrintConfig &printer = bundle.printers.get_selected_preset().config;
    REQUIRE(bundle.prints.select_preset_by_name(printer.opt_string("default_print_profile"), true));
    bundle.update_compatible(PresetSelectCompatibleType::Never);

    const std::string default_filament = printer.option<ConfigOptionStrings>("default_filament_profile")->get_at(0);
    REQUIRE(bundle.filaments.find_preset(default_filament) != nullptr);
    bundle.filament_presets.assign(1, default_filament);
    REQUIRE(bundle.filaments.select_preset_by_name(default_filament, true));
    bundle.set_num_filaments(fixture.filaments);
    for (int slot : fixture.tpu_slots) {
        const Preset *tpu = find_filament(bundle, "TPU");
        REQUIRE(tpu != nullptr);
        bundle.filament_presets[slot] = tpu->name;
    }
    if (fixture.interface_slot > 0) {
        const Preset *preset = find_filament(bundle, fixture.interface_type);
        REQUIRE(preset != nullptr);
        bundle.filament_presets[fixture.interface_slot - 1] = preset->name;
    }

    const int extruders = int(printer.option<ConfigOptionFloats>("nozzle_diameter")->values.size());
    std::vector<std::string> colours;
    for (int i = 0; i < fixture.filaments; ++i)
        colours.emplace_back(PALETTE[i % std::size(PALETTE)]);
    bundle.project_config.option<ConfigOptionStrings>("filament_colour")->values       = colours;
    bundle.project_config.option<ConfigOptionStrings>("filament_multi_colour")->values = colours;
    bundle.project_config.option<ConfigOptionFloats>("flush_volumes_matrix")->values = flush_matrix(fixture.filaments, extruders);
    bundle.extruder_ams_counts.assign(size_t(extruders), fixture.ams_units ? std::map<int, int>{{1, 0}, {4, 1}} : std::map<int, int>{});

    // Skips applying the extruders, which Print::apply() does, as in the plater.
    DynamicPrintConfig config = bundle.full_config(false);
    // The prime tower goes in the front left corner, clear of the objects.
    const BoundingBoxf bed = BoundingBoxf(config.option<ConfigOptionPoints>("printable_area")->values);
    config.option<ConfigOptionFloats>("wipe_tower_x", true)->values = {bed.min.x() + 40.};
    config.option<ConfigOptionFloats>("wipe_tower_y", true)->values = {bed.min.y() + 40.};
    for (const auto &[key, value] : fixture.settings)
        config.set_deserialize_strict(key, value);

    // The filaments loaded in the printer, four to an AMS from the first extruder's, as a printer synced
    // to the GUI reports them.
    std::vector<std::vector<DynamicPrintConfig>> loaded(static_cast<size_t>(extruders));
    if (fixture.loaded_filaments) {
        const std::vector<std::string> &types = config.option<ConfigOptionStrings>("filament_type")->values;
        for (int f = 0; f < fixture.filaments; ++f) {
            DynamicPrintConfig tray;
            tray.set_key_value("filament_colour", new ConfigOptionStrings{colours[f]});
            tray.set_key_value("filament_type", new ConfigOptionStrings{types[f]});
            tray.set_key_value("tray_name", new ConfigOptionStrings{"A" + std::to_string(f % 4 + 1)});
            tray.set_key_value("filament_is_support", new ConfigOptionBools{false});
            loaded[size_t(f / 4 % extruders)].push_back(std::move(tray));
        }
    }

    // Small cubes of three heights in a grid near the bed center. Every other object prints its sparse
    // infill with the next filament, so some layers need two filaments from one object.
    const Vec2d center = bed.center();
    Model       model;
    for (int i = 0; i < fixture.objects; ++i) {
        ModelObject *object = model.add_object();
        object->name        = "cube_" + std::to_string(i) + ".stl";
        if (fixture.interface_slot > 0) {
            TriangleMesh table = make_cube(8., 10., 5.);
            TriangleMesh top   = make_cube(16., 10., 1.6);
            top.translate(0.f, 0.f, 5.f);
            table.merge(top);
            object->add_volume(std::move(table));
            const UnderOverhang under = fixture.under_overhangs[std::min(size_t(i), fixture.under_overhangs.size() - 1)];
            if (under != UnderOverhang::Nothing) {
                TriangleMesh below = make_cube(3., 8., 5.);
                below.translate(8.f, 1.f, 0.f);
                ModelVolume *volume = object->add_volume(std::move(below), ModelVolumeType::MODEL_PART, false);
                volume->config.set("extruder", fixture.interface_slot);
                if (under == UnderOverhang::Fill) {
                    volume->source.is_from_builtin_objects = true;
                    volume->set_material_id(SupportRemoval::fill_material);
                }
            }
        } else
            object->add_volume(make_cube(10., 10., fixture.plates && i > 0 ? 0.2 : 4. + 2. * (i % 3)));
        ModelInstance *instance = object->add_instance();
        // Label the object by its plate position, as a loaded 3MF does, because in-memory ids grow from one slice
        // to the next.
        instance->loaded_id               = i + 1;
        instance->use_loaded_id_for_label = true;
        const double x = i == fixture.left_edge_object ? bed.min.x() + 8. : center.x() - 20. + 18. * (i % 4);
        instance->set_offset(Vec3d(fixture.plate_origin.x() + x, fixture.plate_origin.y() + center.y() - 30. + 18. * (i / 4), 0.));
        DynamicPrintConfig overrides;
        overrides.set_deserialize_strict("extruder", std::to_string(i % fixture.filaments + 1));
        if (i % 2 == 1 && fixture.interface_slot == 0)
            overrides.set_deserialize_strict("sparse_infill_filament_id", std::to_string((i + 1) % fixture.filaments + 1));
        object->config.apply(overrides);
        object->ensure_on_bed();
    }

    print.set_machine(Machine::from_bambu_flag(bundle.is_bbl_vendor()));
    print.set_reported_capabilities(reported != nullptr ? std::optional<ReportedCapabilities>(*reported) : std::nullopt);
    print.set_extruder_filament_info(loaded);
    print.set_plate_origin(Vec3d(fixture.plate_origin.x(), fixture.plate_origin.y(), 0.));
    print.apply(model, config);
    const StringObjectException error = print.validate();
    INFO("validate: " << error.string);
    REQUIRE(error.string.empty());
    std::string gcode = Test::gcode(print);
    // The header's wall-clock time is the one line that differs between two exports of the same print.
    const size_t header = gcode.find("; generated by ");
    if (header != std::string::npos)
        gcode.erase(header, gcode.find('\n', header) - header);
    return gcode;
}

std::string slice_fixture(const GroupingFixture &fixture)
{
    Print print;
    return slice_fixture(fixture, print);
}

// The line number and text of the first line where the two G-code files differ.
std::string first_difference(const std::string &expected, const std::string &actual)
{
    std::istringstream a(expected), b(actual);
    std::string        la, lb;
    for (size_t line = 1;; ++line) {
        const bool more_a = bool(std::getline(a, la));
        const bool more_b = bool(std::getline(b, lb));
        if (!more_a && !more_b)
            return "none";
        if (!more_a || !more_b || la != lb)
            return "line " + std::to_string(line) + "\n  baseline: " + (more_a ? la : "<end>") + "\n  this run: " + (more_b ? lb : "<end>");
    }
}

} // namespace

// A before/after harness for refactors that must not change any printer's G-code, hidden because it needs a
// baseline from another build. With ORCA_GROUPING_BASELINE_DIR set to an empty or missing directory it writes one
// G-code file per fixture, and otherwise it compares each fixture with its file byte for byte.
TEST_CASE("Multi-material G-code matches the baseline from another build", "[.][FilamentGrouping][GroupingBaseline]")
{
    // Copied at once, because setting another variable may move the environment block the pointer points into.
    const char *baseline_env = boost::nowide::getenv("ORCA_GROUPING_BASELINE_DIR");
    if (baseline_env == nullptr)
        SKIP("ORCA_GROUPING_BASELINE_DIR is not set");
    const std::string baseline_dir = baseline_env;
    // Decided once per run, because writing the first fixture's file makes the directory non-empty.
    static const bool writing = !boost::filesystem::exists(baseline_dir) || boost::filesystem::is_empty(baseline_dir);
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);

    // A fixed clock for the custom G-code, and the filament_group goldens' restart budget.
    const ScopedEnvVar epoch("ORCA_SOURCE_DATE_EPOCH", "1000000000");
    const ClusteringBudget production_budget = default_clustering_budget();
    default_clustering_budget()              = ClusteringBudget{/*max_restarts*/ 4};
    struct RestoreBudget
    {
        ClusteringBudget budget;
        ~RestoreBudget() { default_clustering_budget() = budget; }
    } restore{production_budget};

    const GroupingFixture &fixture = grouping_fixtures()[size_t(GENERATE(range(0, int(grouping_fixtures().size()))))];
    CAPTURE(fixture.name, fixture.printer);

    const std::string gcode = slice_fixture(fixture);
    // A fixture that slices differently on the same build would make every comparison meaningless.
    const std::string again = slice_fixture(fixture);
    INFO("first difference between two slices: " << first_difference(gcode, again));
    const bool deterministic = gcode == again;
    REQUIRE(deterministic);

    const boost::filesystem::path file = boost::filesystem::path(baseline_dir) / (std::string(fixture.name) + ".gcode");
    if (writing) {
        boost::filesystem::create_directories(file.parent_path());
        std::ofstream out(file.string(), std::ios::binary);
        out << gcode;
        INFO("writing " << file.string());
        REQUIRE(out.good());
        return;
    }
    INFO("baseline: " << file.string());
    REQUIRE(boost::filesystem::exists(file));
    std::ifstream     in(file.string(), std::ios::binary);
    const std::string baseline((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    INFO("first difference: " << first_difference(baseline, gcode));
    const bool same = baseline == gcode;
    CHECK(same);
}

namespace {

// A Snapmaker U1 whose agent reports a six-lane Box Turtle, two lanes on each of the first two toolheads and one on each
// of the others, and that it takes a filament_mapping.
ReportedCapabilities u1_lanes_report(bool takes_filament_mapping)
{
    ReportedCapabilities reported;
    reported.material_units.push_back({6, {0, 1, 2, 3}, {0, 0, 1, 1, 2, 3}});
    reported.takes_filament_mapping = takes_filament_mapping;
    return reported;
}

} // namespace

TEST_CASE("A toolchanger that takes a filament map groups its filaments within each toolhead's lanes", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    const GroupingFixture       fixture{"u1_lanes", "Snapmaker", "Snapmaker U1 (0.4 nozzle)", 6, 6, {{"filament_map_mode", "Auto For Flush"}}, {}, false};
    const ReportedCapabilities reported = u1_lanes_report(true);
    Print print;
    slice_fixture(fixture, print, &reported);

    // Each toolhead holds its lanes and its external spool.
    const std::vector<int> capacity = {3, 3, 2, 2};
    const std::vector<int> map      = print.get_filament_maps();
    REQUIRE(map.size() == 6);
    std::vector<int> per_toolhead(4, 0);
    for (int toolhead : map) {
        REQUIRE(toolhead >= 1);
        REQUIRE(toolhead <= 4);
        ++per_toolhead[size_t(toolhead - 1)];
    }
    for (size_t toolhead = 0; toolhead < 4; ++toolhead) {
        CAPTURE(toolhead);
        CHECK(per_toolhead[toolhead] <= capacity[toolhead]);
    }
}

TEST_CASE("A filament change on one toolhead flushes and keeps the toolhead hot", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    // Two filaments on alternating objects, so most layers change between them. The change G-code prints the flush
    // length it is given, and ooze prevention cools the toolhead a change leaves.
    auto slice = [](const char *map, bool takes_filament_mapping) {
        const GroupingFixture fixture{"u1_flush", "Snapmaker", "Snapmaker U1 (0.4 nozzle)", 2, 4,
                                      {{"filament_map_mode", "Manual"}, {"filament_map", map}, {"change_filament_gcode", "; flush_length=[flush_length]"},
                                       {"ooze_prevention", "1"}, {"standby_temperature_delta", "-20"}},
                                      {}, false};
        const ReportedCapabilities reported = u1_lanes_report(takes_filament_mapping);
        Print print;
        return slice_fixture(fixture, print, &reported);
    };
    auto flushes = [](const std::string &gcode) {
        std::istringstream lines(gcode);
        int                count = 0;
        for (std::string line; std::getline(lines, line);)
            if (line.rfind("; flush_length=", 0) == 0 && std::stod(line.substr(15)) > 0.)
                ++count;
        return count;
    };
    auto cooldowns = [](const std::string &gcode) {
        std::istringstream lines(gcode);
        int                count = 0;
        for (std::string line; std::getline(lines, line);)
            if (line.find(";cooldown") != std::string::npos)
                ++count;
        return count;
    };

    // The second filament replaces the first in the first toolhead, so changes between them flush, and the toolhead
    // that goes on printing is not cooled.
    const std::string shared_toolhead = slice("1,1", true);
    CHECK(flushes(shared_toolhead) > 0);
    CHECK(cooldowns(shared_toolhead) == 0);
    // Toolheads that keep their own filament never flush, and the one a change leaves is cooled.
    const std::string own_toolheads = slice("1,2", true);
    CHECK(flushes(own_toolheads) == 0);
    CHECK(cooldowns(own_toolheads) > 0);
    // The report lists the toolhead of each lane, so the lanes pick the tools and a change between two lanes of one toolhead keeps it hot.
    CHECK(cooldowns(slice("1,1", false)) == 0);
}

TEST_CASE("An IDEX printer that takes a filament map prints each filament with its mapped head's nozzle", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    const GroupingFixture fixture{"idex_map", "Vivedino", "Xplorer IDEX 0.4 nozzle", 2, 4,
                                  {{"filament_map_mode", "Manual"}, {"filament_map", "2,1"}, {"nozzle_diameter", "0.4,0.6"}}, {}, false};
    ReportedCapabilities reported;
    reported.takes_filament_mapping = true;

    Print mapped;
    slice_fixture(fixture, mapped, &reported);
    CHECK(mapped.get_filament_maps() == std::vector<int>{2, 1});
    CHECK(mapped.filament_nozzle(1).diameter == Catch::Approx(0.6));
    CHECK(mapped.filament_nozzle(2).diameter == Catch::Approx(0.4));

    // Without the report filament n prints on head n.
    Print wired;
    slice_fixture(fixture, wired);
    CHECK(wired.filament_nozzle(1).diameter == Catch::Approx(0.4));
}

TEST_CASE("Grouping keeps each filament on a nozzle of the diameter it was sliced with", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    // Both filaments start on head 1, and any flush between them makes splitting them over the heads cheaper.
    auto group = [](const char *nozzle_diameter) {
        const GroupingFixture fixture{"idex_auto", "Vivedino", "Xplorer IDEX 0.4 nozzle", 2, 4,
                                      {{"filament_map_mode", "Auto For Flush"}, {"filament_map", "1,1"}, {"nozzle_diameter", nozzle_diameter}},
                                      {}, false};
        // Four lanes, two to each head.
        ReportedCapabilities reported;
        reported.material_units.push_back({4, {0, 1}, {0, 0, 1, 1}});
        reported.takes_filament_mapping = true;
        Print print;
        slice_fixture(fixture, print, &reported);
        return print.get_filament_maps();
    };

    // The same diameter written two ways.
    const std::vector<int> same = group("0.40,0.4");
    REQUIRE(same.size() == 2);
    CHECK(same[0] != same[1]);
    CHECK(group("0.4,0.6") == std::vector<int>{1, 1});
}

TEST_CASE("The automatic modes keep a filament off the heads its filament_printable bars, at that head's diameter", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    // Both filaments start on one head and filament_printable allows them only on the other, whose nozzle differs. The
    // outer walls are as wide as the nozzle.
    const auto [map, printable, head, diameter] = GENERATE(table<const char *, const char *, int, double>({{"2,2", "1,1", 1, 0.4}, {"1,1", "2,2", 2, 0.6}}));
    const GroupingFixture fixture{"idex_auto", "Vivedino", "Xplorer IDEX 0.4 nozzle", 2, 4,
                                  {{"filament_map_mode", "Auto For Flush"}, {"filament_map", map}, {"nozzle_diameter", "0.4,0.6"},
                                   {"filament_printable", printable}, {"wall_generator", "classic"},
                                   {"outer_wall_line_width", "100%"}, {"initial_layer_line_width", "100%"}},
                                  {}, false};
    // Four lanes, two to each head.
    ReportedCapabilities reported;
    reported.material_units.push_back({4, {0, 1}, {0, 0, 1, 1}});
    reported.takes_filament_mapping = true;
    Print print;
    const std::string gcode = slice_fixture(fixture, print, &reported);
    CHECK(print.get_filament_maps() == std::vector<int>{head, head});

    std::set<long> wall_widths;
    bool           in_wall = false;
    std::istringstream lines(gcode);
    for (std::string line; std::getline(lines, line);) {
        if (boost::starts_with(line, ";TYPE:"))
            in_wall = line.substr(6) == "Outer wall";
        else if (in_wall && boost::starts_with(line, ";WIDTH:"))
            wall_widths.insert(std::lround(std::stod(line.substr(7)) * 100.));
    }
    CHECK(wall_widths == std::set<long>{std::lround(diameter * 100.)});
}

TEST_CASE("The automatic modes move a filament to a nozzle of another diameter when the objects bar the others", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    // Both filaments start on the 0.4 head, which can't reach the tops of the cubes.
    const GroupingFixture fixture{"idex_auto_height", "Vivedino", "Xplorer IDEX 0.4 nozzle", 2, 4,
                                  {{"filament_map_mode", "Auto For Flush"}, {"filament_map", "1,1"}, {"nozzle_diameter", "0.4,0.6"},
                                   {"extruder_printable_height", "2,100"}},
                                  {}, false};
    // Four lanes, two to each head.
    ReportedCapabilities reported;
    reported.material_units.push_back({4, {0, 1}, {0, 0, 1, 1}});
    reported.takes_filament_mapping = true;
    Print print;
    slice_fixture(fixture, print, &reported);
    CHECK(print.get_filament_maps() == std::vector<int>{2, 2});
}

TEST_CASE("Manual mode stops a filament the map puts on a head its filament_printable bars", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    const std::string     sequence = GENERATE("by layer", "by object");
    CAPTURE(sequence);
    const GroupingFixture fixture{"idex_manual", "Vivedino", "Xplorer IDEX 0.4 nozzle", 2, 4,
                                  {{"filament_map_mode", "Manual"}, {"filament_map", "2,2"}, {"nozzle_diameter", "0.4,0.6"},
                                   {"filament_printable", "1,3"}, {"print_sequence", sequence}, {"extruder_clearance_radius", "1"},
                                   {"extruder_clearance_height_to_rod", "100"}, {"extruder_clearance_height_to_lid", "100"}},
                                  {}, false};
    // Four lanes, two to each head.
    ReportedCapabilities reported;
    reported.material_units.push_back({4, {0, 1}, {0, 0, 1, 1}});
    reported.takes_filament_mapping = true;
    Print print;
    CHECK_THROWS_WITH(slice_fixture(fixture, print, &reported), Catch::Matchers::ContainsSubstring("cannot be placed in the right nozzle"));
}

TEST_CASE("Manual mode prints a support interface and soluble fill from the nozzle the user chose", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    const std::string printer  = GENERATE("H2C", "H2D", "H2D Pro", "X2D");
    const std::string switcher = GENERATE("0", "1");
    // The interface filament alone on the left nozzle, then alone on the right one: neither side may be built in.
    const std::vector<int> map  = GENERATE(std::vector<int>{2, 2, 2, 1}, std::vector<int>{1, 1, 1, 2});
    const std::string      name = "Bambu Lab " + printer + " 0.4 nozzle";
    const std::string      maps = map.back() == 1 ? "2,2,2,1" : "1,1,1,2";
    CAPTURE(printer, switcher, maps);
    GroupingFixture fixture{"manual_interface", "BBL", name.c_str(), 4, 3,
                            {{"filament_map_mode", "Manual"}, {"filament_map", maps}, {"has_filament_switcher", switcher},
                             {"curr_bed_type", "Textured PEI Plate"}, {"enable_prime_tower", "1"}, {"enable_support", "1"},
                             {"support_filament", "0"}, {"support_interface_filament", "4"}}};
    fixture.interface_slot = 4;
    Print             print;
    std::istringstream gcode(slice_fixture(fixture, print));
    CHECK(print.get_filament_maps() == map);

    // Which filament extrudes the interface, what else the interface filament prints, and the hotends each change names.
    int           filament = -1, interface_moves = 0, foreign_interface_moves = 0, fill_moves = 0, changes = 0;
    std::string   feature;
    std::set<int> wrong_sides;
    for (std::string line; std::getline(gcode, line);) {
        int from, to, from_nozzle, to_nozzle, tool;
        if (std::sscanf(line.c_str(), "; NOZZLE_CHANGE_START OF%d NF%d ON%d NN%d", &from, &to, &from_nozzle, &to_nozzle) == 4) {
            ++changes;
            // The left extruder holds hotend 0, the right one every other.
            if ((from_nozzle == 0) != (map[from] == 1))
                wrong_sides.insert(from + 1);
            if ((to_nozzle == 0) != (map[to] == 1))
                wrong_sides.insert(to + 1);
        } else if (std::sscanf(line.c_str(), "T%d", &tool) == 1 && tool < 1000)
            filament = tool;
        else if (boost::starts_with(line, "; FEATURE: "))
            feature = line.substr(11);
        else if (boost::starts_with(line, "G1 X") && line.find(" E") != std::string::npos && line.find(" E-") == std::string::npos) {
            if (feature == "Support interface")
                ++(filament == 3 ? interface_moves : foreign_interface_moves);
            else if (filament == 3 && (feature == "Outer wall" || feature == "Sparse infill" || feature == "Internal solid infill"))
                ++fill_moves;
        }
    }
    CHECK(interface_moves > 0);
    CHECK(foreign_interface_moves == 0);
    CHECK(fill_moves > 0);
    CHECK(changes > 0);
    CHECK(wrong_sides.empty());
}

TEST_CASE("Filament Saving treats a kept soluble fill as support", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    using U = UnderOverhang;
    const std::string switcher = GENERATE("0", "1");
    CAPTURE(switcher);
    // Slot 4 prints the support interface and what stands under the overhangs. The X2D's Bowden extruder is kept for
    // filaments that print supports only.
    const auto bowden_prints_slot_4 = [&](const std::vector<U> &under) {
        GroupingFixture fixture{"saving_interface", "BBL", "Bambu Lab X2D 0.4 nozzle", 4, 3,
                                {{"filament_map_mode", "Auto For Flush"}, {"has_filament_switcher", switcher},
                                 {"curr_bed_type", "Textured PEI Plate"}, {"enable_prime_tower", "1"}, {"enable_support", "1"},
                                 {"support_filament", "0"}, {"support_interface_filament", "4"}}};
        fixture.interface_slot  = 4;
        fixture.under_overhangs = under;
        // Loaded filaments would have a say too: a grouping that matches them may purge a little more.
        fixture.loaded_filaments = false;
        Print print;
        slice_fixture(fixture, print);
        return print.config().extruder_type.get_at(size_t(print.get_filament_maps().at(3) - 1)) == int(ExtruderType::etBowden);
    };
    CHECK(bowden_prints_slot_4({U::Nothing}));
    CHECK(bowden_prints_slot_4({U::Fill}));
    // A part the user prints with the filament beside the fills makes it a model filament too, so purge decides.
    CHECK_FALSE(bowden_prints_slot_4({U::Fill, U::Fill, U::Part}));
}

TEST_CASE("The last position in a G-code follows relative moves", "[FilamentGrouping]")
{
    Vec3f pos(48.f, 256.f, 1.f);
    GCodeProcessor::get_last_position_from_gcode("G90\n    G1 Z3.2 F1200\n    G91\n    G0 Y-20 F18000\n    G90\n", pos);
    CHECK(pos.isApprox(Vec3f(48.f, 236.f, 3.2f)));
    GCodeProcessor::get_last_position_from_gcode("G91\nG1 X5 Y-1\nG1 X-2 Z1\n", pos);
    CHECK(pos.isApprox(Vec3f(51.f, 235.f, 4.2f)));
    // Every G-code begins with absolute coordinates.
    GCodeProcessor::get_last_position_from_gcode("G1 X10 Y20\n", pos);
    CHECK(pos.isApprox(Vec3f(10.f, 20.f, 4.2f)));
}

TEST_CASE("The last position in a G-code follows G387", "[FilamentGrouping]")
{
    // The H2C's change G-code leads the head away from its hotend rack this way.
    Vec3f pos(110.f, 92.f, 1.f);
    GCodeProcessor::get_last_position_from_gcode("G387 Y320 J1 F10000\nG1 X110 F30000\nG387 Y295 J1 F30000\nG387 Y265 J1 F18000\nG1 Z3.2 F3000\n", pos);
    CHECK(pos.isApprox(Vec3f(110.f, 265.f, 3.2f)));
    // J1 only moves toward lower coordinates than the move before, J-1 only toward higher ones.
    GCodeProcessor::get_last_position_from_gcode("G1 Y200\nG387 Y250 J1\n", pos);
    CHECK(pos.y() == 200.f);
    GCodeProcessor::get_last_position_from_gcode("G1 Y200\nG387 Y250 J-1\nG387 Y240 J-1\n", pos);
    CHECK(pos.y() == 250.f);
}

TEST_CASE("The way to the prime tower starts where the filament change left the head and leads around the tower", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    // The X2D's change G-code moves in Y only, so X is still that of the last move before it. Some layers begin with a
    // timelapse photo and change the filament right after it. With PETG and the Track Switch some changes continue
    // beside the tower, where the filament is primed, also on the side away from the head. The H2C moves in Y by G387. The
    // P2S takes its photos where the head is, and checks for clumps right before a change, long after the photo.
    const auto [name, maps, type] = GENERATE(table<std::string, std::string, std::string>(
        {{"X2D", "2,2,2,1", "PVA"}, {"X2D", "1,2,1,1", "PVA"}, {"X2D", "1,1,1,2", "PVA"}, {"X2D", "2,2,2,1", "PETG"}, {"X2D", "1,2,2,2", "PETG"},
         {"H2C", "2,2,2,1", "PVA"}, {"P2S", "1,1,1,1", "PVA"}}));
    const Vec2d origin      = GENERATE(Vec2d(0., 0.), Vec2d(400., -350.));
    CAPTURE(name, maps, type, origin.x(), origin.y());
    const std::string printer = "Bambu Lab " + name + " 0.4 nozzle";
    GroupingFixture fixture{"way_to_tower", "BBL", printer.c_str(), 4, 3,
                            {{"filament_map_mode", "Manual"}, {"filament_map", maps}, {"has_filament_switcher", type == "PETG" ? "1" : "0"},
                             {"curr_bed_type", "Textured PEI Plate"}, {"enable_prime_tower", "1"}, {"enable_support", "1"},
                             {"support_filament", "0"}, {"support_interface_filament", "4"}, {"wipe_tower_x", "45"}}};
    if (name == "P2S") {
        fixture.settings.push_back({"enable_wrapping_detection", "1"});
        fixture.settings.push_back({"farthest_point_timelapse", "0"});
    }
    fixture.interface_slot = 4;
    fixture.interface_type = type;
    fixture.plate_origin   = origin;
    Print              print;
    std::istringstream gcode(slice_fixture(fixture, print));

    // The tower's outline on each layer above its brim, and the travels from each change to where the tower continues.
    struct Way { Vec2d start; std::vector<Vec2d> points; };
    std::vector<Way>               ways;
    std::map<double, BoundingBoxf> outlines;
    Vec3d                          head(0., 0., 0.);
    bool                           relative = false, on_way = false, on_tower = false, in_change = false;
    const std::string              change_end = name == "H2C" ? "M1002 gcode_claim_action : 0" : ";not set fan changing filament";
    for (std::string line; std::getline(gcode, line);) {
        boost::trim(line);
        if (boost::starts_with(line, "; WIPE_TOWER_START")) on_tower = true;
        if (boost::starts_with(line, "; WIPE_TOWER_END")) on_tower = false;
        if (boost::contains(line, "TOOLCHANGE SIDE SCRAPE")) on_way = false; // along the tower's wall, after the way to it
        if (boost::starts_with(line, ";========") && boost::contains(line, "filament_change")) in_change = true;
        if (in_change && boost::starts_with(line, change_end)) { // no move of the change G-code follows
            in_change = false;
            on_way    = true;
            ways.push_back({head.head<2>(), {}});
        }
        if (const size_t u = line.find(" U"), v = line.find(" V"); boost::starts_with(line, "M9711 ") && u != std::string::npos && v != std::string::npos)
            head.head<2>() = Vec2d(std::atof(line.c_str() + u + 2), std::atof(line.c_str() + v + 2)); // a photo takes the head along
        if (boost::starts_with(line, "G90") || boost::starts_with(line, "G91")) relative = line[2] == '1';
        if (!boost::starts_with(line, "G0 ") && !boost::starts_with(line, "G1 ") && !boost::starts_with(line, "G2 ") && !boost::starts_with(line, "G3 ") &&
            !boost::starts_with(line, "G387 "))
            continue;
        const std::string command = line.substr(0, line.find(';'));
        Vec3d             next    = head;
        bool              moves   = false;
        for (int axis = 0; axis < 3; ++axis)
            if (const size_t at = command.find(std::string(" ") + "XYZ"[axis]); at != std::string::npos) {
                next[axis] = (relative ? head[axis] : 0.) + std::atof(command.c_str() + at + 2);
                moves |= axis < 2;
            }
        if (command.find(" E") != std::string::npos && moves) {
            on_way = false;
            if (on_tower && next.z() > 1. && command.find(" E-") == std::string::npos) {
                outlines[next.z()].merge(head.head<2>().eval());
                outlines[next.z()].merge(next.head<2>().eval());
            }
        } else if (moves && on_way)
            ways.back().points.push_back(next.head<2>());
        head = next;
    }

    // A few layers also prime filament beside the tower, so each side is the one in the middle of all layers.
    REQUIRE(!outlines.empty());
    const auto side = [&outlines](const auto &of) {
        std::vector<double> sides;
        for (const auto &[z, box] : outlines) sides.push_back(of(box));
        std::sort(sides.begin(), sides.end());
        return sides[sides.size() / 2];
    };
    const BoundingBoxf tower(Vec2d(side([](const BoundingBoxf &b) { return b.min.x(); }), side([](const BoundingBoxf &b) { return b.min.y(); })),
                             Vec2d(side([](const BoundingBoxf &b) { return b.max.x(); }), side([](const BoundingBoxf &b) { return b.max.y(); })));
    // The way leads around the tower to a point beside its next line, then along X to the line itself, where a lift may
    // split the move. A detour leaves the straight line from the head to that point where the line meets the tower.
    int detours = 0, beside_tower = 0;
    for (const Way &way : ways) {
        REQUIRE(!way.points.empty());
        const bool beside_the_tower = way.points.back().x() < tower.min.x() - 3. || way.points.back().x() > tower.max.x() + 3.;
        CHECK((way.points.size() >= 2 || beside_the_tower || name == "H2C"));
        size_t last = way.points.size() - 1;
        while (last > 0 && std::abs(way.points[last - 1].y() - way.points.back().y()) < 0.001) --last;
        const Vec2d beside = way.points[last], first = way.points.front();
        const Vec2d along = (beside - way.start).normalized(), aside = first - way.start;
        CAPTURE(way.start.x(), way.start.y(), first.x(), first.y(), beside.x(), beside.y());
        CHECK(std::abs(along.x() * aside.y() - along.y() * aside.x()) < 0.05);
        detours += last > 0;
        beside_tower += beside_the_tower;
        // After a swap of the hotends on the H2C's rack the head takes the direct way on purpose.
        for (size_t i = 0; i <= last && (name != "H2C" || last > 0); ++i) {
            const Vec2d from = i == 0 ? way.start : way.points[i - 1], to = way.points[i];
            bool        crosses = false;
            for (int step = 0; step <= 1000; ++step) {
                const Vec2d at = from + (to - from) * (step / 1000.);
                crosses |= (at.array() > tower.min.array() + 0.5).all() && (at.array() < tower.max.array() - 0.5).all();
            }
            CHECK_FALSE(crosses);
        }
    }
    CHECK(detours > 0);
    CHECK((beside_tower > 0) == (type == "PETG"));
}

TEST_CASE("An object printed after another begins with the filament that the loaded one purges least for", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    // The first layer of each object has walls of its own filament and a bottom surface of the second one. Changes between
    // these two cost the same both ways. From the third filament the second one costs far more than the first.
    const GroupingFixture fixture{"loaded_before", "BBL", "Bambu Lab X1 Carbon 0.4 nozzle", 3, 2,
                                  {{"bottom_surface_filament_id", "2"}, {"flush_volumes_matrix", "0,100,500,100,0,500,10,900,0"},
                                   {"print_sequence", "by object"}, {"extruder_clearance_radius", "1"}, {"extruder_clearance_height_to_rod", "100"},
                                   {"extruder_clearance_height_to_lid", "100"}},
                                  {}, false};
    Print print;
    slice_fixture(fixture, print);
    const PrintObject &object = *print.objects().front();
    const auto first_layer_after = [&object](unsigned int loaded) {
        ToolOrdering ordering(object, loaded);
        ordering.sort_and_build_data(object, loaded);
        return ordering.layer_tools().front().extruders;
    };
    CHECK(first_layer_after(2) == std::vector<unsigned int>{0, 1});
    // A loaded filament that the layer prints goes first.
    CHECK(first_layer_after(0) == std::vector<unsigned int>{0, 1});
    CHECK(first_layer_after(1) == std::vector<unsigned int>{1, 0});
}

// Only the first layer needs several filaments here, and two nozzles have to print them. Filament 1 before 2 purges the
// most and 2 before 1 nothing. The first layer is printed in the order 1, 2, 3, ..., so 1 and 2 belong on different nozzles.
// Three filaments are few enough to try every assignment, for sixteen the search goes by clusters.
TEST_CASE("The grouping counts the purge of the first layer in the order that is printed", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    const std::string printer = GENERATE("Bambu Lab H2C 0.4 nozzle", "Bambu Lab H2D 0.4 nozzle", "Bambu Lab H2D Pro 0.4 nozzle", "Bambu Lab X2D 0.4 nozzle");
    const int         filaments = GENERATE(3, 16);
    CAPTURE(printer, filaments);
    std::string flush, sequence;
    for (int extruder = 0; extruder < 2; ++extruder)
        for (int from = 0; from < filaments; ++from)
            for (int to = 0; to < filaments; ++to)
                flush += from == to || (from == 1 && to == 0) ? "0," : from == 0 && to == 1 ? "900," : "300,";
    flush.pop_back();
    for (int filament = 1; filament <= filaments; ++filament)
        sequence += (filament > 1 ? "," : "") + std::to_string(filament);
    GroupingFixture fixture{"first_layer", "BBL", printer.c_str(), filaments, filaments,
                            {{"filament_map_mode", "Auto For Flush"}, {"first_layer_print_sequence", sequence}, {"flush_volumes_matrix", flush},
                             {"extruder_nozzle_stats", "Standard#1;Standard#1"}},
                            {}, false};
    fixture.plates = true;
    Print print;
    slice_fixture(fixture, print);
    const std::vector<int> nozzles = print.get_layered_nozzle_group_result()->get_nozzle_map();
    CAPTURE(nozzles);
    CHECK(nozzles[0] != nozzles[1]);
}

// The main side of an H2C is the rack, here with three hotends. Filaments 1 to 4 purge nothing among themselves on the left
// nozzle, all other changes purge a lot. Without any purge the left nozzle prints 1 to 4 and every other filament has a hotend
// of its own. Giving the rack the larger group instead would put 5, 6 and 7 on one nozzle.
TEST_CASE("Filament Saving keeps an assignment to a hotend rack that saves the most purge", "[FilamentGrouping]")
{
    if (!boost::filesystem::exists(std::string(PROFILES_DIR)))
        SKIP("shipped profiles not present: " << PROFILES_DIR);
    const int   filaments = 7;
    std::string flush;
    for (int extruder = 0; extruder < 2; ++extruder)
        for (int from = 0; from < filaments; ++from)
            for (int to = 0; to < filaments; ++to)
                flush += from == to || (extruder == 0 && from < 4 && to < 4) ? "0," : "900,";
    flush.pop_back();
    const GroupingFixture fixture{"rack", "BBL", "Bambu Lab H2C 0.4 nozzle", filaments, filaments,
                                  {{"filament_map_mode", "Auto For Flush"}, {"flush_volumes_matrix", flush}, {"flush_multiplier", "1,1"},
                                   {"extruder_nozzle_stats", "Standard#1;Standard#3"}},
                                  {}, false};
    Print print;
    slice_fixture(fixture, print);
    const std::vector<int> nozzles = print.get_layered_nozzle_group_result()->get_nozzle_map();
    CAPTURE(nozzles);
    CHECK(print.get_filament_maps() == std::vector<int>{1, 1, 1, 1, 2, 2, 2});
    CHECK(std::set<int>(nozzles.begin() + 4, nozzles.end()).size() == 3);
}
