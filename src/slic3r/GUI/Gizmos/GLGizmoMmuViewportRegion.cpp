#include "GLGizmoMmuSegmentation.hpp"
#include "slic3r/GUI/PaintTrace.hpp"
#include <tbb/enumerable_thread_specific.h>
#include "GLGizmosCommon.hpp"
#include "libslic3r/Model.hpp"
#include "slic3r/GUI/Camera.hpp"
#include "slic3r/GUI/GLCanvas3D.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/MeshUtils.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/Selection.hpp"
#include <tbb/parallel_for.h>
#include <array>
#include <chrono>
#include <future>
#include <optional>

namespace Slic3r::GUI {
namespace {

struct ViewPart {
    ObjectID id;
    std::shared_ptr<const TriangleMesh> mesh;
    std::shared_ptr<const MeshRaycaster> caster;
    Transform3d transform, inverse;

    bool operator==(const ViewPart &other) const {
        return id == other.id && mesh == other.mesh && transform.matrix() == other.transform.matrix();
    }
};

struct PaintView {
    Matrix4d projection;
    Vec2i32 size;
    bool clip_bed;
    std::optional<ClippingPlane> clip;
    std::vector<ViewPart> parts;

    bool operator==(const PaintView &other) const {
        return size == other.size && projection == other.projection && clip_bed == other.clip_bed &&
               clip.has_value() == other.clip.has_value() && (!clip || clip->get_data() == other.clip->get_data()) &&
               parts == other.parts;
    }
};

struct FaceHit { int part = -1, face = -1; };
struct ViewMask {
    TriangleSelector::FacetMask editable, draw_blocks;
    explicit ViewMask(size_t originals)
        : editable(originals), draw_blocks((originals + TriangleSelectorPatch::draw_block_size - 1) / TriangleSelectorPatch::draw_block_size) {}
};
using Masks = std::vector<ViewMask>;

Masks visible_faces(const PaintView &view, const std::atomic_bool &cancel)
{
    PaintTrace trace("viewport_visibility");
    tbb::enumerable_thread_specific<unsigned> worker_rows(0u);
    const Matrix4d inverse_projection = view.projection.inverse();
    auto closest = [&](double x, double y) {
        const Vec4d near4 = inverse_projection * Vec4d(x, y, -1., 1.);
        const Vec4d far4 = inverse_projection * Vec4d(x, y, 1., 1.);
        const Vec3d start = near4.head<3>() / near4.w();
        const Vec3d segment = far4.head<3>() / far4.w() - start;
        double nearest = 1.;
        FaceHit owner;
        for (size_t i = 0; i < view.parts.size(); ++i) {
            const auto &part = view.parts[i];
            const Vec3d local = part.inverse.linear() * segment;
            const double length = local.norm();
            if (length == 0.) continue;
            const auto hit = part.caster->get_aabb_mesh().query_paint_surface(part.inverse * start, local / length,
                nearest * length, [&](size_t, const Vec3d &p) {
                    const Vec3d world = part.transform * p;
                    return (!view.clip_bed || world.z() >= SINKING_Z_THRESHOLD) &&
                           (!view.clip || !view.clip->is_point_clipped(world));
                });
            if (hit.is_hit()) {
                nearest = hit.distance() / length;
                owner = {int(i), hit.face()};
            }
        }
        return owner;
    };

    // Screen samples include visible fragments of triangles crossing the viewport
    // boundary and triangles whose center lies behind a different surface.
    const int width = view.size.x(), height = view.size.y();
    std::vector<FaceHit> pixels(size_t(width) * height);
    tbb::parallel_for(0, height, [&](int y) {
        if (PaintTrace::enabled()) ++worker_rows.local();
        for (int x = 0; x < width; ++x) {
            if ((x % 32 == 0) && cancel.load(std::memory_order_relaxed)) break;
            pixels[size_t(y) * width + x] = closest((2. * x + 1.) / width - 1., (2. * y + 1.) / height - 1.);
        }
    });
    if (cancel.load()) return {};
    Masks masks;
    for (const auto &part : view.parts) masks.emplace_back(part.mesh->its.indices.size());
    for (const FaceHit pixel : pixels)
        if (pixel.part >= 0) masks[pixel.part].editable.set(pixel.face);

    // A dense model can have multiple visible faces within one display pixel.
    // Confirm unrepresented face centers against the same cross-volume depth test.
    for (size_t i = 0; i < view.parts.size(); ++i) {
        const auto &part = view.parts[i];
        const Matrix4d m = view.projection * part.transform.matrix();
        // Pad the draw frustum for shader rounding and samples on pixel boundaries.
        // Editable face centers below are still tested against the exact view.
        Matrix4d draw = m;
        draw.row(0) /= 1. + 4. / width;
        draw.row(1) /= 1. + 4. / height;
        draw.row(2) /= 1.00001;
        const std::array<Vec4d, 6> planes = {
            (draw.row(3)+draw.row(0)).transpose(), (draw.row(3)-draw.row(0)).transpose(),
            (draw.row(3)+draw.row(1)).transpose(), (draw.row(3)-draw.row(1)).transpose(),
            (draw.row(3)+draw.row(2)).transpose(), (draw.row(3)-draw.row(2)).transpose()};
        std::vector<size_t> remaining;
        part.caster->get_aabb_mesh().visit_frustum(planes, [&](size_t f) {
            if (cancel.load(std::memory_order_relaxed)) return;
            masks[i].draw_blocks.set(f / TriangleSelectorPatch::draw_block_size);
            if (!masks[i].editable.test(f)) remaining.push_back(f);
        });
        std::vector<unsigned char> visible(remaining.size());
        const auto &mesh = part.mesh->its;
        tbb::parallel_for(size_t(0), remaining.size(), [&](size_t j) {
            if (cancel.load(std::memory_order_relaxed)) return;
            const auto f = remaining[j];
            const auto &v = mesh.indices[f];
            const Vec3d center = (mesh.vertices[v[0]].cast<double>() + mesh.vertices[v[1]].cast<double>() +
                                  mesh.vertices[v[2]].cast<double>()) / 3.;
            const Vec4d p = m * center.homogeneous();
            if (p.w() <= 0. || (p.head<3>().array().abs() > p.w()).any()) return;
            const auto hit = closest(p.x() / p.w(), p.y() / p.w());
            visible[j] = hit.part == int(i) && hit.face == int(f);
        });
        if (cancel.load()) return {};
        for (size_t j = 0; j < remaining.size(); ++j)
            if (visible[j]) masks[i].editable.set(remaining[j]);
    }
    if (PaintTrace::enabled())
        BOOST_LOG_TRIVIAL(info) << "paint_visibility workers=" << worker_rows.size() << " rows=" << height;
    return masks;
}
} // namespace

struct GLGizmoMmuSegmentation::ViewportRegion {
    std::optional<PaintView> requested;
    std::shared_ptr<std::atomic_bool> cancel;
    std::future<Masks> work;
    std::chrono::steady_clock::time_point changed;
};

void GLGizmoMmuSegmentation::reset_visible_region()
{
    if (m_viewport_region && m_viewport_region->cancel) m_viewport_region->cancel->store(true);
    m_viewport_region.reset();
    m_visible_region.clear();
    m_visible_ready = false;
}

bool GLGizmoMmuSegmentation::refresh_visible_region(bool wait)
{
    if (!m_region_enabled || !m_automatic || is_painting()) return true;
    const auto *object = m_c->selection_info()->model_object();
    const auto &camera = wxGetApp().plater()->get_camera();
    const auto &vp = camera.get_viewport();
    const int instance = m_parent.get_selection().get_instance_idx();
    if (!object || instance < 0 || size_t(instance) >= object->instances.size()) {
        reset_visible_region();
        return false;
    }
    const auto transforms = mesh_trafo_matrices();
    const auto &trees = m_c->raycaster()->shared_raycasters();
    if (vp[2] <= 0 || vp[3] <= 0 || trees.empty() ||
        trees.size() != transforms.size() || trees.size() != m_triangle_selectors.size()) {
        reset_visible_region();
        return false;
    }
    PaintView current{camera.get_projection_matrix().matrix() * camera.get_view_matrix().matrix(),
                      {vp[2], vp[3]}, m_parent.get_canvas_type() != GLCanvas3D::CanvasAssembleView, {}, {}};
    if (const auto *clip = m_c->object_clipper()->get_clipping_plane(); clip && clip->is_active())
        current.clip = *clip;
    for (const auto *volume : object->volumes) {
        if (!volume->is_model_part()) continue;
        size_t i = current.parts.size();
        if (i >= trees.size() || !trees[i]) { reset_visible_region(); return false; }
        current.parts.push_back({volume->id(), volume->mesh_ptr(), trees[i], transforms[i], transforms[i].inverse()});
    }
    if (current.parts.size() != trees.size()) { reset_visible_region(); return false; }

    if (!m_viewport_region) m_viewport_region = std::make_shared<ViewportRegion>();
    auto &state = *m_viewport_region;
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;
    if (!state.requested || !(current == *state.requested)) {
        if (state.cancel) state.cancel->store(true);
        state.requested = std::move(current);
        state.changed = Clock::now();
        m_visible_ready = false;
    }
    if (m_visible_ready) return true;
    // The canvas drives redraws during a camera gesture. A mask for an
    // intermediate pose is obsolete at the next movement. Mouse-up dirties
    // the canvas and resumes the refresh for the final pose.
    if (!wait && m_parent.is_mouse_dragging())
        return false;
    m_parent.request_extra_frame();
    if (state.work.valid() && state.cancel->load()) {
        if (!wait && state.work.wait_for(0ms) != std::future_status::ready) return false;
        state.work.get();
    }
    if (!state.work.valid()) {
        if (!wait && Clock::now() - state.changed < 80ms) return false;
        state.cancel = std::make_shared<std::atomic_bool>(false);
        state.work = std::async(std::launch::async, [view = *state.requested, cancel = state.cancel] {
            return visible_faces(view, *cancel);
        });
    }
    if (!wait && state.work.wait_for(0ms) != std::future_status::ready) return false;
    auto masks = state.work.get();
    Region result;
    for (size_t i = 0; i < masks.size(); ++i) {
        const auto &part = state.requested->parts[i];
        auto editable = std::make_shared<FacetMask>(std::move(masks[i].editable));
        auto &selector = static_cast<TriangleSelectorPatch &>(*m_triangle_selectors[i]);
        selector.set_draw_view(std::move(masks[i].draw_blocks), state.requested->projection * part.transform.matrix(), editable);
        result.emplace(part.id, VolumeRegion{part.mesh, std::move(editable)});
    }
    m_visible_region = std::move(result);
    m_visible_ready = true;
    apply_region();
    return true;
}
} // namespace Slic3r::GUI
