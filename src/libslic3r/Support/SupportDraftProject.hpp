#pragma once

#include "ConnectedCells.hpp"
#include "SupportRemoval.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <set>
#include <string>
#include <vector>

namespace Slic3r::SupportRemoval::Review {

// Physical filament slot is one-based. It is never an extruder or nozzle ID.
// A unique preset can follow a reorder. Repeated entries require the same
// ordered set of candidate slots, otherwise the operator must resolve them.
struct Binding {
    int slot = 0;
    std::string name, material, id;
    std::vector<int> matches;

    bool same_stock(const Binding &other) const {
        return name == other.name && material == other.material && id == other.id;
    }
    bool operator==(const Binding &other) const {
        return slot == other.slot && same_stock(other) && matches == other.matches;
    }
    int resolve(const std::vector<Binding> &stock) const {
        if (!slot) return 0;
        std::vector<int> positions;
        for (const auto &b : stock)
            if (same_stock(b)) positions.push_back(b.slot);
        if (matches.size() == 1 && positions.size() == 1) return positions.front();
        return matches == positions && std::find(positions.begin(), positions.end(), slot) != positions.end() ? slot : -1;
    }
};

inline void identify(std::vector<Binding> &stock)
{
    for (auto &b : stock) {
        b.matches.clear();
        for (const auto &other : stock)
            if (b.same_stock(other)) b.matches.push_back(other.slot);
    }
}

using Json = nlohmann::json;
inline Json encode(const Binding &b) { return {1, b.slot, b.name, b.material, b.id, b.matches}; }
inline Binding decode(const Json &j)
{
    if (!j.is_array() || j.size()!=6 || j.at(0)!=1) throw std::invalid_argument("Unsupported material record");
    Binding b{j.at(1).get<int>(), j.at(2).get<std::string>(), j.at(3).get<std::string>(),
              j.at(4).get<std::string>(), j.at(5).get<std::vector<int>>()};
    if (b.slot < 0 || (b.slot && (b.name.empty() || std::find(b.matches.begin(),b.matches.end(),b.slot)==b.matches.end())))
        throw std::invalid_argument("Invalid material record");
    return b;
}

using Cells = std::set<Cell>;
struct Patch {
    std::string uid;
    Binding binding;
    std::shared_ptr<const Cells> cells;
};

// Preserve distinct owners, even when their displayed envelopes overlap.
// Vertical runs keep the native plate-space grid lossless in the project.
inline Json encode(const Patch &p)
{
    Json runs = Json::array();
    for (auto it=p.cells->begin(); it!=p.cells->end();) {
        const auto [x,y,z] = *it++;
        int end=z;
        while (it!=p.cells->end() && (*it)[0]==x && (*it)[1]==y && (*it)[2]==end+1) { ++end; ++it; }
        runs.push_back({x,y,z,end});
    }
    return {{"uid",p.uid},{"material",encode(p.binding)},{"runs",std::move(runs)}};
}

inline Patch restore(const Json &j, size_t &remaining)
{
    const auto &runs=j.at("runs");
    auto cells=std::make_shared<Cells>();
    Patch p{j.at("uid").get<std::string>(),decode(j.at("material")),cells};
    if (p.uid.empty() || !runs.is_array() || runs.empty()) throw std::invalid_argument("Invalid draft record");
    for (const auto &run : runs) {
        if (!run.is_array() || run.size()!=4) throw std::invalid_argument("Invalid draft run");
        for (const auto &v : run)
            if (!v.is_number_integer() || std::abs(v.get<double>())>1000000.) throw std::invalid_argument("Invalid draft coordinate");
        auto [x,y,z,end]=run.get<std::array<int,4>>();
        if (z<0 || end<z || size_t(end-z+1)>remaining) throw std::invalid_argument("Invalid draft extent");
        remaining-=size_t(end-z+1);
        for (; z<=end; ++z) cells->insert(cells->end(),Cell{x,y,z});
    }
    return p;
}

// Six straight pull tests assume a detached support and no neighbours.
// No escape along those axes is a warning, never proof of a sealed cavity.
inline int priority(const Finding &f, const Region &r)
{
    const bool trapped = f.clear==0;
    if (r.kind==Region::Constricted) return trapped ? 6 : 4;
    if (r.kind==Region::Delicate) return trapped ? 5 : 3;
    if (trapped && (r.kind==Region::Attachment || r.kind==Region::Group)) return 2;
    return 0;
}
enum class Advice { Conventional, Local, PETG, PVA };
inline Advice recommend(size_t difficult, size_t severe, size_t groups, bool pla)
{
    if (!difficult) return Advice::Conventional;
    if (severe && (severe==groups || severe*2>=difficult+1)) return Advice::PVA;
    return pla ? Advice::PETG : Advice::Local;
}

} // namespace Slic3r::SupportRemoval::Review
