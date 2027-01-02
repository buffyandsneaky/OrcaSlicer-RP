// Build this driver against each pinned selector revision. The same closed,
// asymmetric surface, hit point and strokes are used at both mesh resolutions.
#include "libslic3r/TriangleSelector.hpp"
#include <chrono>
#include <array>
#include <cstdint>
#include <string>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace Slic3r;
using Clock = std::chrono::steady_clock;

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

int main(int argc, char **argv)
{
    const bool color_fill = argc == 4 && std::string(argv[3]) == "--color-fill";
    if (argc != 3 && !color_fill) return 2;
    const int count = std::stoi(argv[1]), repetitions = std::stoi(argv[2]);
    if ((count != 1000000 && count != 10000000) || repetitions < 1) return 2;
    const int rows = count == 1000000 ? 500 : 1250;
    const int sides = count / (2*rows);
    const TriangleMesh mesh = organic(sides,rows);
    const int seed = (sides*3/4)*2*rows + rows;
    const auto &f = mesh.its.indices[seed];
    const Vec3f hit = (mesh.its.vertices[f[0]] + mesh.its.vertices[f[1]] + mesh.its.vertices[f[2]]) / 3.f;
    const Transform3d transform = Transform3d::Identity();
    const Vec3f eye(0,-1000,32);
    const TriangleSelector::ClippingPlane plane;
    std::cout << "faces,mode,sample,stage,ms,originals,bits,digest\n";
    const std::array<double, 7> percent = {100., 1., 2.5, 5., 10., 25., 50.};
    for (size_t mode = 0; mode < (REGIONAL_API ? percent.size() : 1); ++mode) {
        if (color_fill && mode && percent[mode] != 2.5)
            continue;
        TriangleSelector selector(mesh);
        const std::string label = mode ? "region-" + std::to_string(int(10 * percent[mode])) : "full";
#if REGIONAL_API
        if (mode) {
            auto mask = std::make_shared<TriangleSelector::FacetMask>(count);
            const size_t selected = size_t(count * percent[mode] / 100.);
            const size_t begin = std::min(size_t(seed) - selected / 2, size_t(count) - selected);
            mask->set(begin, selected, true);
            selector.set_paint_region(mask);
        }
#endif
        for (int sample = 0; sample <= repetitions; ++sample) {
            selector.reset();
            TriangleSelector::TriangleSplittingData paint;
            uint64_t revision = 1;
            auto publish = [&] {
#ifdef INCREMENTAL_SERIALIZE
                paint = selector.serialize_for_model(paint, revision);
                selector.acknowledge_model_paint(++revision);
#else
                paint = selector.serialize();
#endif
            };
            auto measure = [&](const char *stage, auto action) {
                const auto t = Clock::now();
                action();
                const double ms = std::chrono::duration<double,std::milli>(Clock::now()-t).count();
                uint64_t hash = 1469598103934665603ULL;
                for (const auto &m : paint.triangles_to_split) {
                    hash = (hash ^ uint64_t(m.triangle_idx)) * 1099511628211ULL;
                    hash = (hash ^ uint64_t(m.bitstream_start_idx)) * 1099511628211ULL;
                }
                for (bool bit : paint.bitstream) hash = (hash ^ uint64_t(bit)) * 1099511628211ULL;
                std::cout << count << ',' << label << ',' << sample << ',' << stage << ',' << ms << ','
                          << paint.triangles_to_split.size() << ',' << paint.bitstream.size() << ',' << hash << std::endl;
            };
            if (color_fill) {
                // Color Painting uses the same-state flood with an angle limit
                // in Smart mode and a disabled angle limit in Connected mode.
                for (bool smart : {true, false}) {
                    measure(smart ? "color_smart" : "color_connected", [&] {
                        selector.bucket_fill_select_triangles(hit, seed, plane, smart ? 30.f : -1.f, true, true);
                    });
                    measure(smart ? "smart_apply" : "connected_apply", [&] {
                        selector.seed_fill_apply_on_triangles(EnforcerBlockerType::Extruder3);
                    });
                    measure(smart ? "smart_stream" : "connected_stream", publish);
                    selector.reset();
                    paint = {};
                }
                continue;
            }
            measure("brush", [&] {
                auto cursor = std::make_unique<TriangleSelector::Sphere>(hit,eye,.8f,transform,plane);
                selector.select_patch(seed,std::move(cursor),EnforcerBlockerType::Extruder2,transform,true);
            });
            measure("serialize", publish);
            if (paint.triangles_to_split.empty()) throw std::runtime_error("reference stroke missed");
            measure("bucket", [&] { selector.bucket_fill_select_triangles(hit,seed,plane,-1.f,true,true); });
            measure("contour", [&] { if (selector.get_seed_fill_contour().empty()) throw std::runtime_error("missing contour"); });
            measure("bucket_apply", [&] { selector.seed_fill_apply_on_triangles(EnforcerBlockerType::Extruder1); });
            measure("bucket_serialize", publish);
            measure("smart", [&] { selector.seed_fill_select_triangles(hit,seed,transform,plane,30.f,0.f,Vec3f::UnitZ(),true); });
            measure("apply", [&] { selector.seed_fill_apply_on_triangles(EnforcerBlockerType::Extruder3); });
            measure("filled_serialize", publish);
        }
    }
}
