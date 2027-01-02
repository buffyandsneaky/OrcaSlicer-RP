#include <catch2/catch_all.hpp>
#include <algorithm>
#include "libslic3r/TriangleMesh.hpp"
#include <cstdint>
#include <ios>
#include <string>
#include "libslic3r/Point.hpp"

#include <catch2/catch_test_macros.hpp>
#include "libslic3r/Model.hpp"
#include "libslic3r/Format/STL.hpp"
#include "libslic3r/libslic3r.h"
#include "test_utils.hpp"
#include <boost/nowide/fstream.hpp>
#include <admesh/stl.h>
#include <cstddef>
#include <map>
#include <utility>
#include <vector>

using namespace Slic3r;

static inline std::string stl_path(const char* path)
{
	return std::string(TEST_DATA_DIR) + "/test_stl/" + path;
}

SCENARIO("Reading an STL file", "[stl]") {
	GIVEN("umlauts in the path of a binary STL file, Czech characters in the file name") {
        WHEN("STL file is read") {
			Slic3r::Model model;
			THEN("load should succeed") {
                REQUIRE(Slic3r::load_stl(stl_path("Geräte/20mmbox-čřšřěá.stl").c_str(), &model));
				REQUIRE(is_approx(model.objects.front()->volumes.front()->mesh().size(), Vec3d(20, 20, 20)));
            }
        }
    }
	GIVEN("in ASCII format") {
		WHEN("line endings LF") {
			Slic3r::Model model;
			THEN("load should succeed") {
				REQUIRE(Slic3r::load_stl(stl_path("ASCII/20mmbox-LF.stl").c_str(), &model));
				REQUIRE(is_approx(model.objects.front()->volumes.front()->mesh().size(), Vec3d(20, 20, 20)));
			}
		}
		WHEN("line endings CRLF") {
			Slic3r::Model model;
			THEN("load should succeed") {
				REQUIRE(Slic3r::load_stl(stl_path("ASCII/20mmbox-CRLF.stl").c_str(), &model));
				REQUIRE(is_approx(model.objects.front()->volumes.front()->mesh().size(), Vec3d(20, 20, 20)));
			}
		}
#if 0
		// ASCII STLs ending with just carriage returns are not supported. These were used by the old Macs, while the Unix based MacOS uses LFs as any other Unix.
		WHEN("line endings CR") {
			Slic3r::Model model;
			THEN("load should succeed") {
				REQUIRE(Slic3r::load_stl(stl_path("ASCII/20mmbox-CR.stl").c_str(), &model));
				REQUIRE(is_approx(model.objects.front()->volumes.front()->mesh().size(), Vec3d(20, 20, 20)));
			}
		}

#endif
		WHEN("nonstandard STL file (text after ending tags, invalid normals, for example infinities)") {
			Slic3r::Model model;
			THEN("load should succeed") {
				REQUIRE(Slic3r::load_stl(stl_path("ASCII/20mmbox-nonstandard.stl").c_str(), &model));
				REQUIRE(is_approx(model.objects.front()->volumes.front()->mesh().size(), Vec3d(20, 20, 20)));
			}
		}
	}
}

TEST_CASE("A binary STL whose facet bytes never exceed 127 is read as binary", "[stl]")
{
    const indexed_triangle_set cube = its_make_cube(10., 10., 10.);
    std::string stl(80, '\0');
    const auto append = [&stl](const auto &value) { stl.append(reinterpret_cast<const char *>(&value), sizeof(value)); };
    append(uint32_t(cube.indices.size()));
    const stl_normal zero_normal = stl_normal::Zero();
    for (const stl_triangle_vertex_indices &facet : cube.indices) {
        append(zero_normal);
        for (int i = 0; i < 3; ++i)
            append(cube.vertices[facet[i]]);
        append(uint16_t(0));
    }
    REQUIRE(std::none_of(stl.begin() + 84, stl.begin() + 84 + 128, [](unsigned char c) { return c > 127; }));

    ScopedTemporaryFile file(".stl");
    boost::nowide::ofstream(file.string(), std::ios::binary) << stl;
    Model model;
    REQUIRE(load_stl(file.string().c_str(), &model));
    REQUIRE(is_approx(model.objects.front()->volumes.front()->mesh().size(), Vec3d(10, 10, 10)));
}

TEST_CASE("Facets are joined to the earliest facet with a free equal edge", "[stl]")
{
    // A sphere, a second one inside out in the same place and loose fans, so many edges have more than two facets.
    TriangleMesh mesh = make_sphere(10., 2. * PI / 60.);
    indexed_triangle_set its = mesh.its;
    const size_t faces = its.indices.size();
    for (size_t i = 0; i < faces; i += 3)
        its.indices.emplace_back(its.indices[i][0], its.indices[i][2], its.indices[i][1]);
    for (size_t i = 0; i < faces; i += 7)
        its.indices.emplace_back(its.indices[i]);

    stl_file stl;
    stl.stats.number_of_facets = uint32_t(its.indices.size());
    stl_allocate(&stl);
    for (size_t i = 0; i < its.indices.size(); ++i)
        for (int j = 0; j < 3; ++j)
            stl.facet_start[i].vertex[j] = its.vertices[its.indices[i][j]];
    // The loader starts from an edge of the first facet.
    const auto edge_length = [&stl](size_t facet, int edge) -> float {
        return (stl.facet_start[facet].vertex[edge] - stl.facet_start[facet].vertex[(edge + 1) % 3]).cwiseAbs().maxCoeff();
    };
    stl.stats.shortest_edge = edge_length(0, 0);
    float shortest_edge = stl.stats.shortest_edge;
    for (size_t i = 0; i < its.indices.size(); ++i)
        for (int j = 0; j < 3; ++j)
            shortest_edge = std::min(shortest_edge, edge_length(i, j));
    stl_check_facets_exact(&stl);
    REQUIRE(stl.stats.number_of_facets == its.indices.size());

    // The rule spelled out: go over the edges in order and take the first waiting edge of another facet.
    struct Edge { int facet, edge; bool reversed; };
    std::map<std::pair<int, int>, std::vector<Edge>> waiting;
    std::vector<stl_neighbors> expected(its.indices.size());
    int  connected = 0;
    for (int facet = 0; facet < int(its.indices.size()); ++facet)
        for (int edge = 0; edge < 3; ++edge) {
            const int a = its.indices[facet][edge], b = its.indices[facet][(edge + 1) % 3];
            const Edge current{ facet, edge, a > b };
            std::vector<Edge> &others = waiting[std::minmax(a, b)];
            const auto match = std::find_if(others.begin(), others.end(), [facet](const Edge &other) { return other.facet != facet; });
            if (match == others.end()) {
                others.push_back(current);
                continue;
            }
            const int flip = match->reversed == current.reversed ? 3 : 0;
            expected[facet].neighbor[edge]                      = match->facet;
            expected[facet].which_vertex_not[edge]              = char((match->edge + 2) % 3 + flip);
            expected[match->facet].neighbor[match->edge]         = facet;
            expected[match->facet].which_vertex_not[match->edge] = char((edge + 2) % 3 + flip);
            others.erase(match);
            connected += 2;
        }
    size_t different = 0;
    for (size_t i = 0; i < expected.size(); ++i)
        for (int j = 0; j < 3; ++j)
            different += stl.neighbors_start[i].neighbor[j] != expected[i].neighbor[j] ||
                         (expected[i].neighbor[j] != -1 && stl.neighbors_start[i].which_vertex_not[j] != expected[i].which_vertex_not[j]);
    CHECK(different == 0);
    CHECK(stl.stats.connected_edges == connected);
    CHECK(stl.stats.shortest_edge == shortest_edge);
}
