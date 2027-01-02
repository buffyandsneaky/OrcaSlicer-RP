#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>
#include "libslic3r/Config.hpp"
#include "libslic3r/GCodeReader.hpp"
#include "libslic3r/GCode/PreviewCapacity.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/libslic3r.h"
#include "test_utils.hpp"

#include <boost/nowide/fstream.hpp>
#include <tbb/task_arena.h>
#include <cstddef>
#include <ios>
#include <string>
#include <utility>
#include <vector>

using namespace Slic3r;

namespace {

// The extrusion of the second of two moves that both give E1.
float second_move_extrusion(GCodeReader &reader)
{
    float extrusion = -1.f;
    reader.parse_buffer("G1 X1 E1\nG1 X2 E1\n", [&extrusion](GCodeReader &reader, const GCodeReader::GCodeLine &line) {
        extrusion = line.dist_E(reader);
    });
    return extrusion;
}

} // namespace

TEST_CASE("A G-code reader measures extrusion as relative or absolute as its config says", "[GCodeReader]")
{
    const bool  relative = GENERATE(false, true);
    const float expected = relative ? 1.f : 0.f;

    GCodeConfig config;
    config.use_relative_e_distances.value = relative;
    GCodeReader applied;
    applied.apply_config(config);
    CHECK(applied.config().use_relative_e_distances.value == relative);
    CHECK_THAT(second_move_extrusion(applied), Catch::Matchers::WithinAbs(expected, 1e-6));

    DynamicPrintConfig dynamic;
    dynamic.set_key_value("use_relative_e_distances", new ConfigOptionBool(relative));
    GCodeReader applied_dynamic;
    applied_dynamic.apply_config(dynamic);
    CHECK_THAT(second_move_extrusion(applied_dynamic), Catch::Matchers::WithinAbs(expected, 1e-6));

    GCodeReader copy = applied;
    CHECK(copy.config().use_relative_e_distances.value == relative);
    CHECK_THAT(second_move_extrusion(copy), Catch::Matchers::WithinAbs(expected, 1e-6));
}

TEST_CASE("A G-code reader follows relative positioning", "[GCodeReader]")
{
    std::vector<float> targets, distances;
    float height_after_lift = 0.f;
    GCodeReader reader;
    reader.parse_buffer("G1 Z10\nG91\nG1 Z2\nG90\nG1 X5\nG92 Z3\nG1 Z4\n",
        [&](GCodeReader &reader, const GCodeReader::GCodeLine &line) {
            if (line.cmd_is("G1") && line.has_z()) {
                targets.push_back(line.new_Z(reader));
                distances.push_back(line.dist_Z(reader));
            } else if (line.has_x())
                height_after_lift = reader.z();
        });
    // The lift is 2 mm up from 10 mm, and G92 then sets the height to 3 mm.
    CHECK_THAT(targets, Catch::Matchers::Approx(std::vector<float>{ 10.f, 12.f, 4.f }).margin(1e-4));
    CHECK_THAT(distances, Catch::Matchers::Approx(std::vector<float>{ 10.f, 2.f, 1.f }).margin(1e-4));
    CHECK_THAT(height_after_lift, Catch::Matchers::WithinAbs(12., 1e-4));
}

TEST_CASE("A G-code reader fails on a file it cannot open", "[GCodeReader]")
{
    const ScopedTemporaryFile missing(".gcode");
    GCodeReader reader;
    bool called = false;
    CHECK_FALSE(reader.parse_file(missing.string(), [&called](GCodeReader &, const GCodeReader::GCodeLine &) { called = true; }));
    CHECK_FALSE(reader.parse_file_raw(missing.string(), [&called](GCodeReader &, const char *, const char *) { called = true; }));
    CHECK_FALSE(called);
}

TEST_CASE("A G-code reader without a config uses the default one", "[GCodeReader]")
{
    const bool  relative = GCodeConfig().use_relative_e_distances.value;
    GCodeReader reader;
    CHECK(reader.config().use_relative_e_distances.value == relative);
    CHECK_THAT(second_move_extrusion(reader), Catch::Matchers::WithinAbs(relative ? 1.f : 0.f, 1e-6));
}

namespace {

// Everything a callback can see of a line, together with the position of the reader before it.
struct SeenLine
{
    std::string        raw;
    std::vector<double> axes;
    std::vector<float> position;
    bool               relative{ false };

    bool operator==(const SeenLine &other) const
        { return raw == other.raw && axes == other.axes && position == other.position && relative == other.relative; }
};

GCodeReader::callback_t collect_lines(std::vector<SeenLine> &lines)
{
    return [&lines](GCodeReader &reader, const GCodeReader::GCodeLine &line) {
        SeenLine seen;
        seen.raw = line.raw();
        for (int axis = 0; axis < int(NUM_AXES_WITH_UNKNOWN); ++axis)
            if (line.has(Axis(axis)))
                seen.axes.insert(seen.axes.end(), { double(axis), axis < int(NUM_AXES) ? line.precise_value(Axis(axis)) : 0. });
        seen.position = { reader.x(), reader.y(), reader.z(), reader.e(), reader.f(), reader.i(), reader.j() };
        seen.relative = reader.relative_xyz();
        lines.push_back(std::move(seen));
    };
}

std::string mixed_gcode(size_t count)
{
    static const char *const lines[] = {
        "G1 X10.125 Y-3.5 E.0421", "G1 X11 F1800 ; comment X5", "G2 X12 Y4 I1.5 J-.5 E0.1", "G91", "G1 X0.25 Z.2", "  G0 X1\tY1",
        "G90", "G92 E0", "G92 X1 Y2", ";LAYER_CHANGE", "", "M104 S210 T1", "G1 X Y7", "G1 X1e-2 Y+3", "T1", "G3 X9 Y9 I-1 J2 P1", "G10 X4", "G28 W"
    };
    std::string gcode;
    for (size_t i = 0; i < count; ++i) {
        gcode += lines[(i * 7 + i / 5) % (sizeof(lines) / sizeof(lines[0]))];
        gcode += i % 11 == 3 ? "\r\n" : "\n";
    }
    return gcode;
}

} // namespace

TEST_CASE("Lines decoded ahead reach the callback as those parsed one by one", "[GCodeReader]")
{
    GCodeConfig config;
    config.use_relative_e_distances.value = GENERATE(false, true);
    // The last line has no line end.
    const std::string gcode = mixed_gcode(400) + "G1 X3 E2";

    std::vector<SeenLine> expected, seen;
    GCodeReader           one_by_one, ahead;
    one_by_one.apply_config(config);
    ahead.apply_config(config);
    one_by_one.parse_buffer(gcode, collect_lines(expected));

    GCodeReader::DecodedLines lines;
    GCodeReader::decode_buffer(gcode, lines);
    ahead.parse_buffer(gcode, lines, collect_lines(seen));

    REQUIRE(expected.size() == 401);
    REQUIRE(seen.size() == expected.size());
    CHECK(seen == expected);
    CHECK(ahead.x() == one_by_one.x());
    CHECK(ahead.e() == one_by_one.e());
}

TEST_CASE("A G-code file read in blocks yields every line and line end in order", "[GCodeReader]")
{
    // With one or two threads the file spans several blocks of 256 or 512 kB.
    const int         threads = GENERATE(1, 2, 8);
    const std::string gcode   = mixed_gcode(120000) + "G1 X3 E2";
    ScopedTemporaryFile file(".gcode");
    boost::nowide::ofstream(file.string(), std::ios::binary) << gcode;

    std::vector<SeenLine> expected, seen;
    GCodeReader           whole;
    whole.parse_buffer(gcode, collect_lines(expected));
    // parse_file() passes the line without leading whitespace.
    for (SeenLine &line : expected)
        line.raw.erase(0, line.raw.find_first_not_of(" \t") == std::string::npos ? 0 : line.raw.find_first_not_of(" \t"));
    std::vector<size_t> expected_ends;
    for (size_t i = gcode.find('\n'); i != std::string::npos; i = gcode.find('\n', i + 1))
        expected_ends.push_back(i + 1);

    std::vector<size_t> ends;
    bool                ok = false;
    tbb::task_arena(threads).execute([&] {
        GCodeReader reader;
        ok = reader.parse_file(file.string(), collect_lines(seen), ends);
    });
    REQUIRE(ok);
    REQUIRE(seen.size() == expected.size());
    CHECK(seen == expected);
    CHECK(ends == expected_ends);
}

TEST_CASE("Reading a G-code file stops at the line whose callback asks for it", "[GCodeReader]")
{
    ScopedTemporaryFile file(".gcode");
    boost::nowide::ofstream(file.string(), std::ios::binary) << mixed_gcode(120000);
    size_t              count = 0;
    std::vector<size_t> ends;
    GCodeReader         reader;
    REQUIRE(reader.parse_file(file.string(), [&count](GCodeReader &reader, const GCodeReader::GCodeLine &) {
        if (++count == 90000)
            reader.quit_parsing();
    }, ends));
    CHECK(count == 90000);
}

TEST_CASE("Preview move allocation combines only two likely late copies", "[GCode][PreviewCapacity]")
{
    using Slic3r::preview_capacity_hint;
    CHECK(preview_capacity_hint(950000, 1000000, 60, 40, 100) == 2052000);
    CHECK(preview_capacity_hint(950000, 1000000, 55, 46, 100) == 2250000);
    CHECK(preview_capacity_hint(950000, 1000000, 85, 40, 100) == 0);
    CHECK(preview_capacity_hint(950000, 1000000, 30, 10, 100) == 0);
    CHECK(preview_capacity_hint(950000, 1000000, 60, 60, 100) == 0);
    CHECK(preview_capacity_hint(950000, 1000000, 60, 65, 100) == 0);
    CHECK(preview_capacity_hint(950000, 1000000, 60, 42, 0) == 0);
    CHECK(preview_capacity_hint(950000, 1000000, 100, 55, 100) == 0);
    CHECK(preview_capacity_hint(60000, 62000, 60, 42, 100) == 0);
    CHECK(preview_capacity_hint(700000, 1000000, 60, 42, 100) == 0);
}
