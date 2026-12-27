#pragma once
#include "ConnectedCells.hpp"
#include "SupportRemoval.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace Slic3r::SupportRemoval::Draft {
// A half-millimetre diagnostic mask. Never use it for manufacturing clearance.
constexpr double pitch = 0.5;
using Mask = std::set<Cell>;
using Point3 = std::array<double,3>;
inline int index_of(double v) { return int(std::floor(v / pitch)); }
inline double middle(int v) { return (v + .5) * pitch; }

struct Suggestion {
    Mask cells;
    bool opening_limited = false;
    bool open_site = false;
};

// A quick erase starts on a draft cell, never on the model behind it.
// Visit only the connected patch inside the ball, keeping nearby drafts
// across a wall, an air gap or a section cut out of the stroke.
template<class Visible>
void erase_patch(const Mask &occupied, Cell seed, double radius, Visible visible, Mask &stroke)
{
    if (!occupied.count(seed) || !visible(seed)) return;
    std::vector<Cell> queue{seed};
    Mask visited{seed};
    for (size_t i=0;i<queue.size();++i) {
        const Cell c=queue[i];
        stroke.insert(c);
        for (int k=0;k<3;++k) for (int sign : {-1,1}) {
            Cell n=c;
            n[k]+=sign;
            double d2=0.;
            for (int j=0;j<3;++j) {
                const double d=(n[j]-seed[j])*pitch;
                d2+=d*d;
            }
            if (d2<=radius*radius && visible(n) && occupied.count(n) && visited.insert(n).second)
                queue.push_back(n);
        }
    }
}

// A gap is an interval of free samples between two model walls. Probe along
// lattice directions so adjacent columns share a common integer coordinate.
// Unlike a spherical stamp, the endpoints follow BOTH walls, including on a
// sloping brim. Never use the plate or the edge of the search as a wall.
struct Gap {
    Cell seed{}, axis{};
    Point3 eye{};
    double span = 0.;
};

inline Cell offset(Cell c, const Cell &axis, int steps)
{
    for (int i=0;i<3;++i) c[i]+=axis[i]*steps;
    return c;
}

template<class Occupied>
std::pair<int,int> interval(Cell c, Cell axis, int limit, Occupied &solid)
{
    if (solid(c)) return {1,0};
    int lo=0, hi=0;
    while (lo>=-limit && !solid(offset(c,axis,lo-1))) --lo;
    if (lo < -limit) return {1,0};
    while (hi-lo<=limit && !solid(offset(c,axis,hi+1))) ++hi;
    return hi-lo+1<=limit ? std::make_pair(lo,hi) : std::make_pair(1,0);
}

// Search only the visible part of the cursor ray. The cursor may be over air.
// Prefer a pair facing across the screen with the click near its centre.
template<class Occupied>
Gap find_gap(Point3 from, Point3 ray, double length, double max_span, Occupied solid)
{
    Gap best;
    double score=std::numeric_limits<double>::infinity();
    Cell last{};
    for (double t=0;t<=length;t+=pitch*.5) {
        Cell c;
        for (int k=0;k<3;++k) c[k]=index_of(from[k]+t*ray[k]);
        if (t>0 && c==last) continue;
        last=c;
        if (solid(c)) break;
        for (Cell axis : {Cell{1,0,0},Cell{0,1,0},Cell{0,0,1},Cell{1,1,0},Cell{1,-1,0},
                          Cell{1,0,1},Cell{1,0,-1},Cell{0,1,1},Cell{0,1,-1},
                          Cell{1,1,1},Cell{1,1,-1},Cell{1,-1,1},Cell{1,-1,-1}}) {
            const double scale=std::sqrt(double(std::abs(axis[0])+std::abs(axis[1])+std::abs(axis[2])));
            const double tilt=std::abs(ray[0]*axis[0]+ray[1]*axis[1]+ray[2]*axis[2])/scale;
            if (tilt>.7) continue;
            auto [a,b]=interval(c,axis,int(max_span/(scale*pitch)),solid);
            if (a>b) continue;
            const double span=(b-a+1)*scale*pitch;
            const double cost=span*(1.+tilt)+pitch*std::abs(a+b)+.25*t;
            if (cost<score) {
                score=cost;
                best={c,axis,{-ray[0],-ray[1],-ray[2]},span};
            }
        }
        if (t*.25>score) break;
    }
    return best;
}

template<class Occupied>
Suggestion fill_gap(const Gap &gap, double spread, double front, double back,
                    double max_span, Occupied solid)
{
    Suggestion out;
    if (gap.span<=0.) return out;
    const Cell axis=gap.axis;
    int primary=0;
    while (primary<3 && axis[primary]==0) ++primary;
    if (primary==3) return out;
    const double scale=std::sqrt(double(std::abs(axis[0])+std::abs(axis[1])+std::abs(axis[2])));
    // The slider stores millimetres as float, even for diagonal columns.
    const int limit=int(max_span/(scale*pitch)+1.e-5);
    std::vector<Cell> queue{gap.seed};
    Mask seen;
    for (size_t i=0;i<queue.size();++i) {
        Cell c=queue[i];
        const Cell key=offset(c,axis,-c[primary]*axis[primary]);
        if (seen.count(key) || solid(c)) continue;
        auto [lo,hi]=interval(c,axis,limit,solid);
        if (lo>hi) { out.opening_limited=true; continue; }
        // Clip whole wall-to-wall columns by their midpoints. A hole in a
        // wall ends that column, rather than continuing into the exterior.
        double depth=0, distance2=0;
        for (int k=0;k<3;++k) {
            double d=pitch*(c[k]-gap.seed[k]+.5*(lo+hi)*axis[k]);
            depth+=d*gap.eye[k];
            distance2+=d*d;
        }
        if (depth>front || depth < -back || distance2-depth*depth>spread*spread) continue;
        seen.insert(key);
        for (int step=lo;step<=hi;++step) {
            Cell point=offset(c,axis,step);
            out.cells.insert(point);
            // Fill staircase gaps on diagonals only through free cells.
            if (step<hi) for (int k=0;k<3;++k) if (axis[k]) {
                point[k]+=axis[k];
                if (solid(point)) break;
                out.cells.insert(point);
            }
        }
        for (int k=0;k<3;++k) if (k!=primary)
            for (int sign:{-1,1}) {
                Cell next=offset(c,axis,(lo+hi)/2);
                next[k]+=sign;
                queue.push_back(next);
            }
    }
    Mask available=std::move(out.cells);
    auto cells=take_component(available,gap.seed);
    out.cells=Mask(cells.begin(),cells.end());
    return out;
}

inline bool touches(const Mask &a,const Mask &b)
{
    if (b.size()<a.size()) return touches(b,a);
    for (Cell c:a) {
        if (b.count(c)) return true;
        for (int k=0;k<3;++k) for (int sign:{-1,1}) {
            Cell n=c; n[k]+=sign;
            if (b.count(n)) return true;
        }
    }
    return false;
}

// Diagnostic overlay only. Classify portions of a deposited centreline at
// mid-height, including long lines with both endpoints outside the draft.
// Never write to the slice or infer that shortened branches would be safe.
struct Coverage {
    struct Bounds { int xmin,xmax,ymin,ymax; };
    const Mask &cells;
    std::map<int,Bounds> layers;
    explicit Coverage(const Mask &mask):cells(mask) {
        for (auto c:mask) {
            auto &b=layers.try_emplace(c[2],Bounds{c[0],c[0],c[1],c[1]}).first->second;
            b.xmin=std::min(b.xmin,c[0]); b.xmax=std::max(b.xmax,c[0]);
            b.ymin=std::min(b.ymin,c[1]); b.ymax=std::max(b.ymax,c[1]);
        }
    }
    template<class Emit>
    void overlaps(const Segment &p, Emit emit) const {
        const int z=index_of(p.z-.5*p.height);
        auto it=layers.find(z);
        if (it==layers.end() || !p.support) return;
        const auto &b=it->second;
        const double dx=double(p.x2)-p.x, dy=double(p.y2)-p.y;
        double start=0.,end=1.;
        auto clip=[&](double x,double d,int lo,int hi) {
            if (d==0.) return index_of(x)>=lo && index_of(x)<=hi;
            double a=(pitch*lo-x)/d, e=(pitch*(hi+1)-x)/d;
            start=std::max(start,std::min(a,e)); end=std::min(end,std::max(a,e));
            return end>start;
        };
        if (!clip(p.x,dx,b.xmin,b.xmax) || !clip(p.y,dy,b.ymin,b.ymax)) return;
        auto crossing=[](double x,double d,double t) {
            if (d==0.) return std::numeric_limits<double>::infinity();
            double grid=(x+t*d)/pitch;
            return ((d>0 ? std::floor(grid+1.e-9)+1 : std::ceil(grid-1.e-9)-1)*pitch-x)/d;
        };
        double run=-1.;
        for (double t=start;t<end;) {
            double next=std::min({end,crossing(p.x,dx,t),crossing(p.y,dy,t)});
            if (next<=t) break;
            const double m=(t+next)*.5;
            if (cells.count({index_of(p.x+m*dx),index_of(p.y+m*dy),z})) {
                if (run<0.) run=t;
            } else if (run>=0.) { emit(run,t); run=-1.; }
            t=next;
        }
        if (run>=0.) emit(run,end);
    }
};

// Only examine the neighbourhood of a selected support. The group is ordered
// by top Z. Sweep finite bead cross sections, including long crossing segments.
inline Mask footprints(const std::vector<Segment> &paths, Point3 at, double reach, double tallest)
{
    Mask beads;
    const auto first = std::lower_bound(paths.begin(), paths.end(), at[2]-reach,
        [](const Segment &p, double z) { return p.z < z; });
    for (auto it = first; it != paths.end() && it->z <= at[2]+reach+tallest; ++it) {
        const auto &p = *it;
        const double r = .5*p.width + .5*pitch;
        const double x0 = std::max(at[0]-reach, std::min(p.x,p.x2)-r);
        const double y0 = std::max(at[1]-reach, std::min(p.y,p.y2)-r);
        const double x1 = std::min(at[0]+reach, std::max(p.x,p.x2)+r);
        const double y1 = std::min(at[1]+reach, std::max(p.y,p.y2)+r);
        if (x0>x1 || y0>y1 || p.z-p.height > at[2]+reach) continue;
        const double u = p.x2-p.x, v = p.y2-p.y;
        const double length2 = std::max(1.e-12, u*u+v*v);
        for (int i=index_of(x0); i<=index_of(x1); ++i)
            for (int j=index_of(y0); j<=index_of(y1); ++j) {
                const double x=middle(i)-p.x, y=middle(j)-p.y;
                const double t=std::clamp((x*u+y*v)/length2,0.,1.);
                if ((x-t*u)*(x-t*u)+(y-t*v)*(y-t*v)>r*r) continue;
                for (int k=index_of(std::max(at[2]-reach,double(p.z-p.height)));
                     k<=index_of(std::min(at[2]+reach,double(p.z)-1.e-6)); ++k)
                    beads.insert({i,j,k});
            }
    }
    return beads;
}

template<class Occupied>
bool opposing(const Cell &c, double reach, Occupied &blocked)
{
    // A wall just past the edit extent still confines the selected deposit.
    // Use the same minimum probe span as the direct recess picker. This
    // changes the search for walls, never the maximum fill distance.
    const int steps = int(std::ceil(std::max(5.,reach)/pitch));
    for (const Cell dir : {Cell{1,0,0},Cell{0,1,0},Cell{0,0,1},Cell{1,1,0},Cell{1,-1,0},
                           Cell{1,0,1},Cell{1,0,-1},Cell{0,1,1},Cell{0,1,-1}}) {
        auto wall = [&](int sign) {
            Cell q=c;
            for (int i=0;i<steps;++i) {
                for (int d=0;d<3;++d) q[d]+=dir[d]*sign;
                if (blocked(q)) return true;
            }
            return false;
        };
        if (wall(-1) && wall(1)) return true;
    }
    return false;
}

// A marker on a cuff can belong to the outside of the ankle. A separate
// ray-picked wall can seed its inside, including when no slice exists.
// Grow through face neighbours inside the visible recess. Limit growth
// toward the viewer using the pick direction saved at creation, not world Z.
template<class Occupied>
Suggestion recess(Point3 at, Point3 outward, double reach, double depth,
                  Occupied blocked, bool follow_walls)
{
    Suggestion out;
    Cell seed{};
    bool found=false;
    for (double t=.03;t<=pitch*1.5;t+=pitch*.2) {
        for (int d=0;d<3;++d) seed[d]=index_of(at[d]+t*outward[d]);
        if (!blocked(seed)) { found=true; break; }
    }
    if (!found) return out;
    const int radius=int(std::ceil(reach/pitch))+3;
    const int side=radius*2+1;
    std::vector<unsigned char> visited(size_t(side)*side*side);
    std::vector<Cell> queue{seed};
    for (size_t i=0;i<queue.size();++i) {
        const Cell c=queue[i];
        double along=0., norm=0.;
        int key=0;
        for (int k=0;k<3;++k) {
            const double d=middle(c[k])-at[k];
            along+=outward[k]*d;
            norm+=d*d;
            key=key*side+c[k]-seed[k]+radius;
        }
        if (norm>reach*reach || along>depth || along < -reach*.45) continue;
        if (visited[key]) continue;
        visited[key]=1;
        if (blocked(c)) continue;
        // A fold on the outside of the lip can itself have opposing walls.
        // Keep a direct line through free cells to the selected pocket. The
        // user can release this test for a genuinely curving channel.
        if (follow_walls && i>0) {
            const int steps=std::max({std::abs(c[0]-seed[0]),std::abs(c[1]-seed[1]),std::abs(c[2]-seed[2])});
            bool hidden=false;
            for (int j=1;j<steps;++j) {
                Cell q=seed;
                for (int k=0;k<3;++k)
                    q[k]+=int(std::round(double((c[k]-seed[k])*j)/steps));
                if (blocked(q)) { hidden=true; break; }
            }
            if (hidden) { out.opening_limited=true; continue; }
        }
        if (!opposing(c,reach,blocked)) {
            if (i==0) out.open_site=true;
            // Even with the lip released, limit unconfined growth to a skin
            // near a surface. Never fill all the exterior air in the crop.
            bool skin=false;
            for (int d=0; d<3 && !skin; ++d)
                for (int sign : {-1,1}) {
                    Cell q=c; q[d]+=sign;
                    if (blocked(q)) skin=true;
                }
            if (!skin || (follow_walls && i>0 && !out.open_site)) {
                out.opening_limited=true;
                continue;
            }
        }
        out.cells.insert(c);
        for (int k=0;k<3;++k)
            for (int sign : {-1,1}) {
                Cell n=c; n[k]+=sign;
                queue.push_back(n);
            }
    }
    return out;
}

template<class Occupied>
Suggestion propose(const Mask &beads, Point3 at, double reach, Occupied blocked, bool follow_walls)
{
    Suggestion out;
    Mask allowed;
    Cell seed{};
    double best=std::numeric_limits<double>::infinity();
    auto distance2 = [&](const Cell &c) {
        double d=0;
        for (int k=0;k<3;++k) {
            const double delta=middle(c[k])-at[k];
            d+=delta*delta;
        }
        return d;
    };
    for (Cell c : beads) {
        const double d=distance2(c);
        if (d>reach*reach || blocked(c)) continue;
        allowed.insert(c);
        if (d<best) { seed=c; best=d; }
    }
    if (allowed.empty()) return out;

    // A mouth is estimated where opposing walls disappear. Oblique pairs
    // handle sloping sleeves. An exposed site stays close to the deposit.
    auto sheltered = [&](const Cell &c) { return opposing(c,reach,blocked); };
    out.open_site=!sheltered(seed);
    // Permit a one-cell skin around the deposited paths to join neighbouring
    // infill lines, but never bridge a model wall or flood the whole pocket.
    if (!out.open_site && follow_walls) {
        const auto originals=allowed;
        for (Cell c : originals)
            for (int d=0;d<3;++d)
                for (int sign : {-1,1}) {
                    Cell q=c;
                    q[d]+=sign;
                    if (distance2(q)<=reach*reach && !blocked(q)) allowed.insert(q);
                }
        for (auto it=allowed.begin();it!=allowed.end();) {
            if (sheltered(*it)) ++it;
            else { it=allowed.erase(it); out.opening_limited=true; }
        }
    }
    const auto component=take_component(allowed,seed);
    out.cells.insert(component.begin(),component.end());
    return out;
}
} // namespace Slic3r::SupportRemoval::Draft
