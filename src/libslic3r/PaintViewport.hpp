#pragma once

#include "Point.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <vector>

namespace Slic3r::PaintViewport {

// A tile partitions work only. The union covers the entire drawable, including
// partial tiles at the far edges. Coordinates are physical GL pixels, y up.
constexpr int tile_size = 32;
struct Face {
    int part = -1;
    int index = -1;
};

struct Tile {
    int x, y, width, height;
    std::array<Vec4d, 6> planes(const Matrix4d &m, const Vec2i32 &size, double pad = 0.) const
    {
        const Vec4d w = m.row(3).transpose();
        return {m.row(0).transpose() - (2. * (x - pad) / size.x() - 1.) * w,
                (2. * (x + width + pad) / size.x() - 1.) * w - m.row(0).transpose(),
                m.row(1).transpose() - (2. * (y - pad) / size.y() - 1.) * w,
                (2. * (y + height + pad) / size.y() - 1.) * w - m.row(1).transpose(),
                w + m.row(2).transpose(), w - m.row(2).transpose()};
    }
};

inline std::array<std::optional<Vec4d>, 2> height_planes(const Matrix4d &world, const std::array<double, 2> &range)
{
    std::array<std::optional<Vec4d>, 2> planes;
    if (range[0] > -std::numeric_limits<double>::max()) {
        planes[0] = world.row(2).transpose();
        planes[0]->w() -= range[0];
    }
    if (range[1] < std::numeric_limits<double>::max()) {
        planes[1] = -world.row(2).transpose();
        planes[1]->w() += range[1];
    }
    return planes;
}

// Clip in local coordinates before perspective division. Six frustum, one
// object and two height planes can add at most nine vertices to a triangle.
struct Polygon {
    std::array<Vec3d, 12> points;
    int count = 3;

    bool clip(const Vec4d &plane)
    {
        // Most triangles are entirely inside the tile. Avoid copying the
        // polygon for every frustum and section plane in that common case.
        std::array<double, 12> distance;
        int inside = 0;
        // Most faces stay triangles through all six frustum tests. Keep
        // distances for the exact same interpolation on straddling edges.
        if (count == 3) {
            for (int i = 0; i < 3; ++i)
                distance[i] = plane.head<3>().dot(points[i]) + plane.w();
            inside = int(distance[0] >= 0.) + int(distance[1] >= 0.) + int(distance[2] >= 0.);
        } else {
            for (int i = 0; i < count; ++i) {
                distance[i] = plane.head<3>().dot(points[i]) + plane.w();
                inside += distance[i] >= 0.;
            }
        }
        if (inside == count) return count >= 3;
        if (inside == 0) { count = 0; return false; }
        std::array<Vec3d, 12> result;
        int n = 0;
        Vec3d a = points[count - 1];
        double da = distance[count - 1];
        for (int i = 0; i < count; ++i) {
            const Vec3d &b = points[i];
            const double db = distance[i];
            if ((da < 0. && db > 0.) || (da > 0. && db < 0.))
                result[n++] = a + (da / (da - db)) * (b - a);
            if (db >= 0.) result[n++] = b;
            a = b;
            da = db;
        }
        count = n;
        std::copy_n(result.begin(), n, points.begin());
        return n >= 3;
    }
};

class Coverage {
    struct Triangle {
        Vec3d a, b, c;
        Face face;
    };
    struct Sample {
        double x, y;
        double depth = std::numeric_limits<double>::infinity();
        Face face;
        int next = -1;
    };
    std::vector<Triangle> m_triangles;
    std::vector<Sample> m_samples;
    std::vector<int> m_heads;
    int m_stride = tile_size;

    int cell(double v) const { return std::clamp(int(v * m_stride / tile_size), 0, m_stride - 1); }
    void probe(double x, double y)
    {
        m_samples.push_back({x, y, std::numeric_limits<double>::infinity(), {}, -1});
    }

public:
    void clear()
    {
        m_samples.clear();
        m_triangles.clear();
    }

    void add(Polygon &polygon, const Matrix4d &m, const Vec2i32 &size, const Tile &tile, Face face)
    {
        for (int i = 0; i < polygon.count; ++i) {
            Vec3d &v = polygon.points[i];
            const Vec4d p = m * Vec4d(v.x(), v.y(), v.z(), 1.);
            if (p.w() <= 0.) return;
            // Clipping the two sides of a shared silhouette independently can
            // put the same raster edge a few ulps apart. Use a common 32-bit
            // fractional pixel grid for coverage only. Keep depth unrounded.
            auto raster = [](double x) { return std::round(x * 0x1p32) * 0x1p-32; };
            v = Vec3d(raster((p.x() / p.w() + 1.) * .5 * size.x() - tile.x),
                      raster((p.y() / p.w() + 1.) * .5 * size.y() - tile.y), p.z() / p.w());
        }
        for (int i = 2; i < polygon.count; ++i) {
            const Vec3d &a = polygon.points[0], &b = polygon.points[i - 1], &c = polygon.points[i];
            if ((b.x()-a.x())*(c.y()-a.y()) == (c.x()-a.x())*(b.y()-a.y())) continue;
            m_triangles.push_back({a, b, c, face});
            // A visible sliver can miss every pixel center and have its original
            // centroid off screen. Test inside the clipped fragment at full depth.
            probe((a.x()+b.x()+c.x()) / 3., (a.y()+b.y()+c.y()) / 3.);
        }
    }

    template<class Emit>
    void resolve(const Tile &tile, const std::atomic_bool &cancel, Emit emit)
    {
        if (m_triangles.empty()) return;
        for (int y = 0; y < tile.height; ++y)
            for (int x = 0; x < tile.width; ++x) {
                probe(x + .5, y + .5);
                // CameraUtils unprojects integral mouse coordinates, with Y inverted.
                probe(x, y + 1.);
            }
        // Increase bin resolution at distant zoom levels. Thousands of
        // subpixel faces may share a pixel but have disjoint screen bounds.
        m_stride = std::max(tile_size, int(std::sqrt(double(m_triangles.size()))));
        m_heads.assign(size_t(m_stride) * m_stride, -1);
        for (size_t i = 0; i < m_samples.size(); ++i) {
            Sample &s = m_samples[i];
            int &head = m_heads[cell(s.y) * m_stride + cell(s.x)];
            s.next = head;
            head = int(i);
        }
        for (const auto &tr : m_triangles) {
            if (cancel.load(std::memory_order_relaxed)) return;
            const auto &[a,b,c,face] = tr;
            const Vec3d u = b-a, v = c-a;
            const double area = u.x()*v.y() - u.y()*v.x();
            const int x0 = cell(std::min({a.x(),b.x(),c.x()})), x1 = cell(std::max({a.x(),b.x(),c.x()}));
            const int y0 = cell(std::min({a.y(),b.y(),c.y()})), y1 = cell(std::max({a.y(),b.y(),c.y()}));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    for (int j = m_heads[y * m_stride + x]; j >= 0; j = m_samples[j].next) {
                        auto &s = m_samples[j];
                        const double dx = s.x-a.x(), dy = s.y-a.y();
                        const double r = dx*v.y() - dy*v.x(), t = u.x()*dy - u.y()*dx;
                        if (area > 0. ? (r < 0. || t < 0. || r+t > area) : (r > 0. || t > 0. || r+t < area)) continue;
                        const double z = a.z() + (r*u.z() + t*v.z()) / area;
                        if (z < s.depth || (z == s.depth && (face.part < s.face.part ||
                            (face.part == s.face.part && face.index < s.face.index)))) {
                            s.depth = z;
                            s.face = face;
                        }
                    }
        }
        for (const Sample &s : m_samples)
            if (s.face.part >= 0) emit(s.face);
    }
};

} // namespace Slic3r::PaintViewport
