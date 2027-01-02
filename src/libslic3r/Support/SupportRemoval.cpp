#include "SupportRemoval.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polyline.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/ExtrusionEntity.hpp"

#include "libslic3r/Workload.hpp"
#include <tbb/parallel_for.h>
#include <tbb/task_arena.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <map>
#include <tuple>
#include <utility>

namespace Slic3r::SupportRemoval {
SupportUse usage_in_part(const GCodeProcessorResult &source, const std::vector<Footprint> &sections)
{
    SupportUse use = source.support_use;
    for (auto &slot : use.slots)
        slot.body = slot.transition = slot.interface_paths = slot.sacrificial = 0;
    size_t previous = 0;
    for (size_t i = 1; i < source.moves.size(); ++i) {
        const auto &m = source.moves[i];
        if (m.internal_only) continue;
        const auto &a = source.moves[std::exchange(previous, i)].position;
        if (m.type != EMoveType::Extrude || m.delta_extruder <= 0 ||
            m.extrusion_role < erPerimeter || m.extrusion_role > erGapFill)
            continue;
        const auto start = Point::new_scale(a), end = Point::new_scale(m.position);
        if (start == end) continue;
        for (const auto &section : sections) {
            const float z = m.position.z() - 0.5f * m.height;
            if (z < section.bottom || z >= section.top) continue;
            // A single move may cross multiple part boundaries. Count a move
            // once per query, and ignore mere touches on a shared edge.
            const auto pieces = intersection_pl(Polyline{start,end}, section.boundary);
            if (std::any_of(pieces.begin(), pieces.end(), [&](const Polyline &piece) {
                for (size_t j = 1; j < piece.points.size(); ++j)
                    if (section.boundary.contains((piece.points[j - 1] + piece.points[j]) / 2, false)) return true;
                return false;
            })) {
                ++use.slot(m.extruder_id).sacrificial;
                break;
            }
        }
    }
    return use;
}

Input snapshot(const GCodeProcessorResult &source)
{
    Input input;
    const auto &moves = source.moves;
    if (moves.empty())
        return input;
    // Calls emit for the deposits of a run of moves. A line starts at the last move before it which is not a
    // speed-only interpolant, also where that belongs to the previous run.
    auto visit = [&moves](size_t first, size_t last, auto emit) {
        size_t previous = first - 1;
        while (previous > 0 && moves[previous].internal_only)
            --previous;
        for (size_t i = first; i < last; ++i) {
            const auto &m = moves[i];
            // Skip speed-only interpolants, retaining the complete swept line.
            if (m.internal_only) continue;
            const auto &a = moves[std::exchange(previous, i)].position;
            if (m.type != EMoveType::Extrude || m.delta_extruder <= 0 || m.extrusion_role == erSkirt ||
                m.extrusion_role == erWipeTower || m.extrusion_role == erCustom)
                continue;
            emit(m, a, m.position);
        }
    };
    auto valid = [](const auto &m, const Vec3f &a, const Vec3f &b) {
        return a.allFinite() && b.allFinite() && m.width > 0 && m.height > 0 && std::isfinite(m.width + m.height);
    };

    // Count the deposits of every run first, so that each run knows where its own go.
    struct Counts { size_t paths = 0, skipped = 0, unknown = 0; };
    constexpr size_t run = 16384;
    std::vector<Counts> counts((moves.size() - 1 + run - 1) / run);
    tbb::parallel_for(size_t(0), counts.size(), [&](size_t i) {
        Counts c;
        visit(1 + i * run, std::min(moves.size(), 1 + (i + 1) * run), [&](const auto &m, const Vec3f &a, const Vec3f &b) {
            if (!valid(m, a, b)) {
                ++c.skipped;
                return;
            }
            ++c.paths;
            // Include unidentified deposits as obstacles (e.g. Bambu's floating
            // vertical shell). Never guess that these are removable supports.
            if (m.extrusion_role == erNone) ++c.unknown;
        });
        counts[i] = c;
    });
    std::vector<size_t> begins;
    begins.reserve(counts.size());
    size_t total = 0;
    for (const Counts &c : counts) {
        begins.push_back(total);
        total += c.paths;
        input.skipped += c.skipped;
        input.unknown += c.unknown;
    }
    input.paths.resize(total);
    tbb::parallel_for(size_t(0), counts.size(), [&](size_t i) {
        size_t out = begins[i];
        visit(1 + i * run, std::min(moves.size(), 1 + (i + 1) * run), [&](const auto &m, const Vec3f &a, const Vec3f &b) {
            // Keep positive deposits even when rounding collapses a chord to a
            // point. The grid samples its footprint at the deposited position.
            if (valid(m, a, b))
                input.paths[out++] = {a.x(), a.y(), b.x(), b.y(), b.z(), m.height, m.width, m.layer_id,
                                      is_support(m.extrusion_role), m.extrusion_role == erSupportMaterialInterface,
                                      m.extruder_id, m.extrusion_role == erSupportTransition};
        });
    });
    return input;
}

namespace {
constexpr float inf = std::numeric_limits<float>::infinity();
constexpr float z_epsilon = 0.0001f;
constexpr size_t none = size_t(-1);

struct Range {
    float low = inf, high = -inf;
    void add(float value) { low = std::min(low, value); high = std::max(high, value); }
    unsigned blocked(float point) const { return unsigned(low <= point) | (unsigned(high >= point) << 1); }
};

struct Column {
    Range model_z;
    float last_model = -inf;
    float last_support = -inf;
    size_t owner = none;
    float model_layer = -inf;
};

struct Evidence {
    unsigned blocked = 0;
    bool exposed = false, contact = false, thin = false, narrow = false;
    std::array<float, 3> contact_point{}, grip_point{}, worst{};
};

struct Components {
    std::vector<size_t> parent;
    size_t root(size_t i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    }
    void join(size_t a, size_t b) {
        a = root(a);
        b = root(b);
        parent[std::max(a, b)] = std::min(a, b);
    }
};

// Rasterize a swept bead in its dominant direction. The transverse sample
// covers the bead width, with at least one cell for a sub-pixel line.
struct Grid {
    float x0, y0, pitch;
    int nx, ny;
    explicit Grid(const Range &x, const Range &y, float bead) {
        // Bound the projection working set on very large beds. Always report
        // the actual sampling pitch, including any loss of resolution.
        pitch = std::max({bead * 0.75f, (x.high - x.low) / 1536.f, (y.high - y.low) / 1536.f});
        x0 = x.low - 3 * pitch;
        y0 = y.low - 3 * pitch;
        nx = int((x.high - x.low) / pitch) + 7;
        ny = int((y.high - y.low) / pitch) + 7;
    }
    size_t index(int x, int y) const { return size_t(y) * nx + x; }

    template<class F> void visit(const Segment &p, const F &fn) const {
        float a = (p.x - x0) / pitch, b = (p.y - y0) / pitch;
        float c = (p.x2 - x0) / pitch, d = (p.y2 - y0) / pitch;
        const bool swap_xy = std::abs(c - a) < std::abs(d - b);
        if (swap_xy) { std::swap(a, b); std::swap(c, d); }
        if (a > c) { std::swap(a, c); std::swap(b, d); }
        const float slope = c > a ? (d - b) / (c - a) : 0.f;
        const float half = std::max(0.5f, 0.5f * p.width / pitch * std::sqrt(1.f + slope * slope));
        for (int u = int(a); u <= int(c); ++u) {
            const float mid = b + (std::clamp(u + 0.5f, a, c) - a) * slope;
            const int from = std::max(2, int(std::ceil(mid - half - 0.5f)));
            const int to = std::min((swap_xy ? nx : ny) - 3, int(mid + half - 0.5f));
            for (int v = from; v <= to; ++v)
                fn(swap_xy ? v : u, swap_xy ? u : v);
        }
    }
};
} // namespace

Report analyze(Input input, const std::atomic<bool> &cancel)
{
    Report report;
    report.skipped = input.skipped;
    report.unknown = input.unknown;
    auto stopped = [&]() { return report.cancelled = cancel.load(std::memory_order_relaxed); };
    auto &paths = input.paths;
    Range xs, ys;
    size_t count = 0;
    double widths = 0.;
    for (size_t i = 0; i < paths.size(); ++i) {
        if ((i & 4095) == 0 && stopped()) return report;
        const Segment &p = paths[i];
        xs.add(std::min(p.x, p.x2) - p.width);
        xs.add(std::max(p.x, p.x2) + p.width);
        ys.add(std::min(p.y, p.y2) - p.width);
        ys.add(std::max(p.y, p.y2) + p.width);
        if (p.support) { widths += p.width; ++count; }
    }
    if (!count || stopped())
        return report;
    if (!std::isfinite(xs.high - xs.low) || !std::isfinite(ys.high - ys.low)) {
        report.skipped += paths.size();
        return report;
    }

    const Grid grid(xs, ys, float(widths / count));
    report.pitch = grid.pitch;
    // Sweep in physical height order even for sequential objects. Layers are
    // already in this order for ordinary plates.
    auto by_z = [](const Segment &p, const Segment &q) { return p.z < q.z; };
    if (!std::is_sorted(paths.begin(), paths.end(), by_z))
        std::sort(paths.begin(), paths.end(), by_z);

    if (stopped()) return report;
    std::vector<Column> columns(size_t(grid.nx) * grid.ny);
    std::vector<Range> rows(grid.ny), cols(grid.nx);
    std::vector<Range> all_rows(grid.ny), all_cols(grid.nx);
    Components pieces;
    pieces.parent.resize(count);
    std::iota(pieces.parent.begin(), pieces.parent.end(), size_t(0));
    std::vector<Evidence> evidence(count);
    std::vector<const Segment *> support;
    support.reserve(count);

    // A column's two outermost deposited surfaces suffice to test both
    // vertical rays. No 3D array or source-mesh traversal is needed.
    // Min/max is independent across disjoint runs. Keep private planes
    // compact and only duplicate them for dense jobs with enough headroom.
    const size_t jobs = paths.size() / std::max(size_t(65536), columns.size());
    const size_t workers = jobs < 2 ? 1 : scratch_workers(tbb::this_task_arena::max_concurrency(),
                                                        jobs, columns.size() * sizeof(Range), available_work_memory());
    auto project = [&](size_t first, size_t last, auto at) {
        for (size_t i = first; i < last; ++i) {
            if ((i & 4095) == 0 && cancel.load(std::memory_order_relaxed)) return;
            const Segment &p = paths[i];
            if (!p.support)
                grid.visit(p, [&](int x, int y) {
                    Range &r = at(grid.index(x, y));
                    r.add(p.z - p.height);
                    r.add(p.z);
                });
        }
    };
    if (workers == 1) {
        project(0, paths.size(), [&](size_t k) -> Range & { return columns[k].model_z; });
    } else {
        std::vector<std::vector<Range>> planes(workers);
        tbb::parallel_for(size_t(0), workers, [&](size_t w) {
            auto &plane = planes[w];
            plane.resize(columns.size());
            project(paths.size() * w / workers, paths.size() * (w + 1) / workers,
                    [&](size_t k) -> Range & { return plane[k]; });
        });
        if (stopped()) return report;
        tbb::parallel_for(tbb::blocked_range<size_t>(0, columns.size(), 1024), [&](const auto &range) {
            for (const auto &plane : planes)
                for (size_t i = range.begin(); i < range.end(); ++i) {
                    auto &r = columns[i].model_z;
                    r.low = std::min(r.low, plane[i].low);
                    r.high = std::max(r.high, plane[i].high);
                }
        });
    }
    if (stopped()) return report;

    struct Sample { size_t owner; Region::Kind kind; std::array<float, 3> point; };
    std::vector<Sample> samples;
    // Keep separate contacts even when several lie along one long bead.
    const float cell = std::max(1.f, 4.f * grid.pitch);
    auto sample = [&](size_t owner, Region::Kind kind, const std::array<float, 3> &point) {
        if (!samples.empty()) {
            const auto &s = samples.back();
            if (s.owner == owner && s.kind == kind &&
                std::abs(s.point[0] - point[0]) < cell * .5f &&
                std::abs(s.point[1] - point[1]) < cell * .5f) return;
        }
        samples.push_back({owner, kind, point});
    };

    auto mark_contact = [&](size_t owner, int x, int y, float z) {
        // Thin-contact proxy: little printed material on BOTH sides along
        // one axis at this contact. Does not estimate force or breakage.
        const size_t i = grid.index(x, y);
        const auto printed = [&](size_t at) { return columns[at].model_layer == z; };
        const bool thin = (!printed(i-2) && !printed(i+2)) ||
                          (!printed(i-2*grid.nx) && !printed(i+2*grid.nx));
        Evidence &e = evidence[owner];
        if (!e.contact || (thin && !e.thin))
            e.contact_point = {grid.x0 + (x + 0.5f) * grid.pitch, grid.y0 + (y + 0.5f) * grid.pitch, z};
        sample(owner, thin ? Region::Delicate : Region::Attachment,
               {grid.x0 + (x + .5f) * grid.pitch, grid.y0 + (y + .5f) * grid.pitch, support[owner]->z});
        e.contact = true;
        e.thin |= thin;
    };

    // Contact candidates depend on the previous support layer. Only the
    // thin-contact test must wait for all model cells on this layer.
    std::vector<size_t> contacts;
    constexpr size_t contact_limit = 65536;
    for (size_t start = 0; start < paths.size();) {
        contacts.clear();
        if (stopped()) return report;
        const float top = paths[start].z;
        size_t end = start + 1;
        while (end < paths.size() && paths[end].z == top) ++end;
        std::fill(rows.begin(), rows.end(), Range{});
        std::fill(cols.begin(), cols.end(), Range{});
        std::fill(all_rows.begin(), all_rows.end(), Range{});
        std::fill(all_cols.begin(), all_cols.end(), Range{});

        for (size_t i = start; i < end; ++i) {
            const Segment &p = paths[i];
            grid.visit(p, [&](int x, int y) {
                all_rows[y].add(float(x));
                all_cols[x].add(float(y));
                if (p.support) return;
                rows[y].add(float(x));
                cols[x].add(float(y));
                Column &c = columns[grid.index(x,y)];
                c.model_layer = c.last_model = top;
                if (c.owner != none && top - p.height - c.last_support <= p.width && contacts.size() < contact_limit)
                    contacts.push_back(grid.index(x, y));
            });
        }
        // Preserve visit order and duplicates. For exceptionally dense interfaces
        // replay the layer instead of growing a potentially unbounded list.
        if (contacts.size() < contact_limit) {
            for (size_t k : contacts)
                mark_contact(columns[k].owner, int(k % grid.nx), int(k / grid.nx), top);
        } else {
            for (size_t i = start; i < end; ++i) {
                const Segment &p = paths[i];
                if (!p.support)
                    grid.visit(p, [&](int x, int y) {
                        const Column &c = columns[grid.index(x,y)];
                        if (c.owner != none && top - p.height - c.last_support <= p.width)
                            mark_contact(c.owner, x, y, top);
                    });
            }
        }
        for (size_t i = start; i < end; ++i) {
            const Segment &p = paths[i];
            if (!p.support) continue;
            const size_t id = support.size();
            support.push_back(&p);
            Evidence &e = evidence[id];
            e.worst = {p.x, p.y, top};
            grid.visit(p, [&](int x, int y) {
                const size_t k = grid.index(x,y);
                Column &c = columns[k];
                const float bottom = top - p.height;
                if (c.owner != none && c.last_support + z_epsilon >= bottom)
                    pieces.join(id, c.owner);
                // Join adjacent cells on this layer, never across a missing layer.
                for (size_t n : {k-1, k+1, k-grid.nx, k+grid.nx}) {
                    const Column &neighbor = columns[n];
                    if (neighbor.last_support == top && neighbor.owner != id)
                        pieces.join(id, neighbor.owner);
                }
                c.last_support = top;
                c.owner = id;
                const unsigned mask = rows[y].blocked(float(x)) | (cols[x].blocked(float(y)) << 2) |
                    (unsigned(c.model_z.low < top - z_epsilon) << 4) |
                    (unsigned(c.model_z.high > bottom + z_epsilon) << 5);
                e.blocked |= mask;
                const std::array<float, 3> point{grid.x0 + (x + 0.5f) * grid.pitch, grid.y0 + (y + 0.5f) * grid.pitch, top};
                if ((mask & 15) == 15) {
                    e.narrow = true;
                    e.worst = point;
                    sample(id, Region::Constricted, point);
                }
                if (x == all_rows[y].low || x == all_rows[y].high || y == all_cols[x].low || y == all_cols[x].high) {
                    e.exposed = true;
                    e.grip_point = point;
                }
                if (bottom - c.last_model <= p.width)
                    mark_contact(id, x, y, c.last_model);
            });
        }
        start = end;
    }
    // The sweep is over. Avoid holding the projection while constructing
    // the report. Reuse local_path first for exact component sizes.
    std::vector<Column>().swap(columns);
    std::vector<size_t> indices(count, none), local_path(count);
    for (size_t i = 0; i < count; ++i) {
        if ((i & 4095) == 0 && stopped()) return report;
        ++local_path[pieces.root(i)];
    }
    for (size_t i = 0; i < count; ++i) {
        if ((i & 4095) == 0 && stopped()) return report;
        const Segment &p = *support[i];
        const Evidence &e = evidence[i];
        size_t &index = indices[pieces.root(i)];
        if (index == none) {
            index = report.findings.size();
            auto &f = report.findings.emplace_back();
            // join() always keeps the lowest index as root. Its size is
            // still here until the first path is appended below.
            f.paths.reserve(local_path[i]);
            f.first_layer = f.last_layer = f.focus_layer = p.layer;
            f.focus = e.worst;
        }
        Finding &f = report.findings[index];
        local_path[i] = f.paths.size();
        f.paths.push_back(p);
        f.first_layer = std::min(f.first_layer, p.layer);
        f.last_layer = std::max(f.last_layer, p.layer);
        f.clear &= ~e.blocked;
        // Prefer the interface over incidental proximity to the support base.
        // Pin both the layer and marker to the support side of the gap.
        if (e.contact && (!f.contact || (e.thin && !f.thin_contact) ||
                          (e.thin == f.thin_contact && p.is_interface && !f.at_interface))) {
            f.attachment = e.contact_point;
            f.attachment[2] = p.z;
            f.focus = f.attachment;
            f.focus_layer = p.layer;
            f.at_interface = p.is_interface;
        }
        if (e.narrow && !f.constriction && !f.contact && !e.contact) {
            f.focus = e.worst;
            f.focus_layer = p.layer;
        }
        if (e.exposed && !f.exposed) {
            f.grip = e.grip_point;
            f.grip_layer = p.layer;
        }
        f.constriction |= e.narrow;
        f.contact |= e.contact;
        f.thin_contact |= e.thin;
        f.exposed |= e.exposed;
    }
    // All path references now point into the findings. Clustering only
    // uses owner indices and samples, so release the large slice snapshot.
    std::vector<const Segment *>().swap(support);
    std::vector<Segment>().swap(paths);
    std::vector<Evidence>().swap(evidence);
    // Merge adjacent observations by kind, connected group and physical
    // space. Use an actual sample near each centre as the selection anchor.
    using Key = std::tuple<size_t, Region::Kind, int, int, int>;
    std::map<Key, size_t> bins;
    Components clusters;
    std::vector<Region> cells;
    for (size_t i = 0; i < samples.size(); ++i) {
        if ((i & 4095) == 0 && stopped()) return report;
        const auto &[owner, kind, point] = samples[i];
        const size_t group = indices[pieces.root(owner)];
        const int x = int(std::floor((point[0] - grid.x0) / cell));
        const int y = int(std::floor((point[1] - grid.y0) / cell));
        const int z = int(std::floor(point[2] / cell));
        const auto [it, inserted] = bins.emplace(Key(group, kind, x, y, z), cells.size());
        if (!inserted) continue;
        const size_t id = it->second;
        cells.push_back({kind, point, point, point, local_path[owner]});
        clusters.parent.push_back(id);
        for (int a = x-1; a <= x+1; ++a)
            for (int b = y-1; b <= y+1; ++b)
                for (int c = z-1; c <= z+1; ++c) {
                    auto n = bins.find(Key(group, kind, a, b, c));
                    if (n != bins.end()) clusters.join(id, n->second);
                }
    }
    std::vector<size_t> region_index(cells.size(), none);
    for (const auto &[key, i] : bins) {
        if (stopped()) return report;
        auto &regions = report.findings[std::get<0>(key)].regions;
        auto &slot = region_index[clusters.root(i)];
        if (slot == none) {
            slot = regions.size();
            regions.push_back(cells[i]);
        }
        auto &r = regions[slot];
        for (int d = 0; d < 3; ++d) {
            r.low[d] = std::min(r.low[d], cells[i].point[d]);
            r.high[d] = std::max(r.high[d], cells[i].point[d]);
        }
    }
    for (const auto &[key, i] : bins) {
        if (stopped()) return report;
        auto &r = report.findings[std::get<0>(key)].regions[region_index[clusters.root(i)]];
        auto distance = [&](const std::array<float, 3> &p) {
            float sum = 0;
            for (int d = 0; d < 3; ++d) {
                const float delta = p[d] - .5f * (r.low[d] + r.high[d]);
                sum += delta * delta;
            }
            return sum;
        };
        if (distance(cells[i].point) < distance(r.point)) {
            r.point = cells[i].point;
            r.path = cells[i].path;
        }
    }
    for (Finding &f : report.findings)
        if (f.regions.empty())
            f.regions.push_back({Region::Group, f.focus, f.focus, f.focus, 0});

    auto priority = [](const Finding &f) {
        return (f.clear == 0 ? 8 : 0) + (!f.exposed ? 4 : 0) + (f.thin_contact ? 2 : 0) + int(f.constriction);
    };
    std::stable_sort(report.findings.begin(), report.findings.end(), [&](const Finding &a, const Finding &b) {
        if (priority(a) != priority(b)) return priority(a) > priority(b);
        return a.paths.size() > b.paths.size();
    });
    return report;
}
} // namespace Slic3r::SupportRemoval
