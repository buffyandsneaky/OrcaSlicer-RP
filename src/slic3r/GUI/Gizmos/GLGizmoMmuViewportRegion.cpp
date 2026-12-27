#include "GLGizmoMmuSegmentation.hpp"
#include "slic3r/GUI/PaintTrace.hpp"
#include "libslic3r/PaintViewportRaster.hpp"
#include "libslic3r/Utils.hpp"
#include <boost/log/trivial.hpp>
#include "GLGizmosCommon.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PaintViewport.hpp"
#include "libslic3r/AABBMesh.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleSelector.hpp"
#include "libslic3r/Point.hpp"
#include "GLGizmoPainterBase.hpp"
#include <algorithm>
#include <atomic>
#include <limits>
#include <memory>
#include <utility>
#include <vector>
#include "slic3r/GUI/Camera.hpp"
#include "slic3r/GUI/GLCanvas3D.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/MeshUtils.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/Selection.hpp"
#include <deque>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <optional>

namespace Slic3r::GUI {
namespace {

struct ViewPart {
    ObjectID id;
    std::shared_ptr<const TriangleMesh> mesh;
    std::shared_ptr<const MeshRaycaster> caster;
    Transform3d transform;

    bool operator==(const ViewPart &other) const {
        return id == other.id && mesh == other.mesh && transform.matrix() == other.transform.matrix();
    }
};

struct PaintView {
    Matrix4d projection;
    Vec2i32 size;
    std::array<double, 2> z_range;
    std::optional<ClippingPlane> clip;
    std::vector<ViewPart> parts;

    bool operator==(const PaintView &other) const {
        return size == other.size && projection == other.projection && same_scene(other);
    }

    bool same_scene(const PaintView &other) const {
        return z_range == other.z_range &&
               clip.has_value() == other.clip.has_value() && (!clip || clip->get_data() == other.clip->get_data()) &&
               parts == other.parts;
    }
};


using PaintViewport::Masks;

Masks visible_faces(const PaintView &view, const std::atomic_bool &cancel)
{
    PaintTrace trace("viewport_visibility");
    std::vector<PaintViewport::Part> parts;
    for (const auto &part : view.parts) {
        const auto &world = part.transform.matrix();
        std::optional<Vec4d> section;
        if (view.clip) {
            const auto &p = view.clip->get_data();
            section = world.transpose() * Vec4d(-p[0], -p[1], -p[2], p[3]);
        }
        parts.push_back({part.mesh->its, part.caster->get_aabb_mesh(), view.projection * world,
                         PaintViewport::height_planes(world, view.z_range), section});
    }
    size_t workers = 0;
    auto masks = PaintViewport::rasterize(parts, view.size, TriangleSelectorPatch::draw_block_size, cancel, &workers);
    if (PaintTrace::enabled())
        BOOST_LOG_TRIVIAL(info) << "paint_visibility workers=" << workers << " width=" << view.size.x()
                                << " height=" << view.size.y();
    return masks;
}
} // namespace

struct GLGizmoMmuSegmentation::ViewportRegion {
    struct Input {
        SLAGizmoEventType action;
        Vec2d mouse;
        bool shift, alt, control;
    };
    using View = std::shared_ptr<const PaintView>;
    struct Batch {
        View view;
        Camera camera;
        std::vector<Input> events;
    };
    struct Entry {
        View view;
        std::shared_ptr<const Masks> masks;
    };
    std::deque<Batch> pending;
    std::deque<Entry> recent;
    uint64_t revision = 0;
    size_t extruder = 0;
    wchar_t tool = 0;
    float radius = 0.f;
    bool held = false;
    View requested, running;
    std::shared_ptr<std::atomic_bool> cancel;
    std::future<Masks> work;
    std::chrono::steady_clock::time_point changed;
};

void GLGizmoMmuSegmentation::reset_visible_region()
{
    if (m_viewport_region && m_viewport_region->cancel) m_viewport_region->cancel->store(true);
    // Destroying the last async future can join the worker. Retain canceled
    // work across mode changes and reap it on a later, nonblocking poll.
    if (m_viewport_region) {
        m_viewport_region->requested.reset();
        m_viewport_region->pending.clear();
        m_viewport_region->recent.clear();
        m_viewport_region->held = false;
    }
    m_visible_region.clear();
    m_visible_ready = false;
}

bool GLGizmoMmuSegmentation::defer_viewport_input(SLAGizmoEventType action, const Vec2d &mouse, bool shift, bool alt, bool control)
{
    const bool press = action == SLAGizmoEventType::LeftDown;
    if (!press && (!m_viewport_region || !m_viewport_region->held)) return false;
    if (refresh_visible_region(true)) return false;
    if (!m_viewport_region || !m_viewport_region->requested) return press;
    auto &state = *m_viewport_region;
    if (!press && !state.held) return false;
    if (press) {
        if (state.pending.empty()) {
            state.revision = wxGetApp().plater()->project_revision();
            state.extruder = m_selected_extruder_idx;
            state.tool = m_current_tool;
            state.radius = m_cursor_radius;
        }
        if (state.pending.empty() || !(*state.pending.back().view == *state.requested))
            state.pending.push_back({state.requested, paint_camera(), {}});
        state.held = true;
    } else if (action == SLAGizmoEventType::LeftUp || action == SLAGizmoEventType::Moving) {
        action = SLAGizmoEventType::LeftUp;
        state.held = false;
    } else if (action != SLAGizmoEventType::Dragging)
        return false;
    state.pending.back().events.push_back({action, mouse, shift, alt, control});
    return true;
}

bool GLGizmoMmuSegmentation::refresh_visible_region(bool urgent)
{
    if (!m_region_enabled || !m_automatic || is_painting()) return true;
    const auto *object = m_c->selection_info()->model_object();
    const auto &camera = paint_camera();
    const auto &vp = camera.get_viewport();
    const int instance = m_parent.get_selection().get_instance_idx();
    if (!object || instance < 0 || size_t(instance) >= object->instances.size()) {
        reset_visible_region();
        return false;
    }
    const auto transforms = mesh_trafo_matrices();
    const auto &trees = m_c->raycaster()->shared_raycasters();
    // The camera viewport is installed during GLCanvas3D::render. A size
    // event may already have resized the wx canvas before that frame.
    const auto canvas = m_parent.get_canvas_size();
    if (canvas.get_width() < 10 || canvas.get_height() < 10) {
        reset_visible_region();
        return false;
    }
    if (vp[2] != canvas.get_width() || vp[3] != canvas.get_height()) {
        m_visible_ready = false;
        m_parent.request_extra_frame();
        return false;
    }
    if (vp[2] <= 0 || vp[3] <= 0 || trees.empty() ||
        trees.size() != transforms.size() || trees.size() != m_triangle_selectors.size()) {
        reset_visible_region();
        return false;
    }
    // Preserve the inactive plane sentinel. The shader's float z_range can
    // contain infinity, which cannot be multiplied by an affine matrix.
    constexpr double unlimited = std::numeric_limits<double>::max();
    PaintView current{camera.get_projection_matrix().matrix() * camera.get_view_matrix().matrix(),
                      {vp[2], vp[3]}, {-unlimited, unlimited}, {}, {}};
    if (m_parent.get_use_clipping_planes()) {
        const auto &planes = m_parent.get_clipping_planes();
        current.z_range = {-planes[0].get_offset(), planes[1].get_offset()};
    }
    if (m_parent.get_canvas_type() != GLCanvas3D::CanvasAssembleView)
        current.z_range[0] = std::max(current.z_range[0], double(SINKING_Z_THRESHOLD));
    if (const auto *clip = m_c->object_clipper()->get_clipping_plane(); clip && clip->is_active())
        current.clip = *clip;
    for (const auto *volume : object->volumes) {
        if (!volume->is_model_part()) continue;
        size_t i = current.parts.size();
        if (i >= trees.size() || !trees[i]) { reset_visible_region(); return false; }
        current.parts.push_back({volume->id(), volume->mesh_ptr(), trees[i], transforms[i]});
    }
    if (current.parts.size() != trees.size()) { reset_visible_region(); return false; }

    if (!m_viewport_region) m_viewport_region = std::make_shared<ViewportRegion>();
    auto &state = *m_viewport_region;
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;
    if (!state.pending.empty() &&
        (state.revision != wxGetApp().plater()->project_revision() ||
         state.extruder != m_selected_extruder_idx || state.tool != m_current_tool || state.radius != m_cursor_radius ||
         !current.same_scene(*state.pending.front().view))) {
        PaintTrace discarded("viewport_context_changed");
        state.pending.clear();
        state.held = false;
    }
    if (!state.requested || !(current == *state.requested)) {
        if (state.requested && !current.same_scene(*state.requested)) state.recent.clear();
        state.requested = std::make_shared<PaintView>(std::move(current));
        state.changed = Clock::now();
        m_visible_ready = false;
    }

    // Retain work for an accepted press even when the user immediately pans
    // or zooms. Intermediate camera-only requests are still superseded.
    const auto wanted = state.pending.empty() ? state.requested : state.pending.front().view;
    if (state.work.valid() && !(*state.running == *wanted)) state.cancel->store(true);
    if (state.work.valid() && state.cancel->load() && state.work.wait_for(0ms) == std::future_status::ready) {
        state.work.get();
        state.running.reset();
    }
    if (m_visible_ready && state.pending.empty()) return true;
    if (!urgent && state.pending.empty() && m_parent.is_mouse_dragging()) return false;

    m_parent.request_extra_frame();
    std::shared_ptr<const Masks> masks;
    auto hit = std::find_if(state.recent.begin(), state.recent.end(),
                            [&](const auto &entry) { return *entry.view == *wanted; });
    if (hit != state.recent.end()) {
        PaintTrace reuse("viewport_cache_hit");
        masks = hit->masks;
        state.recent.erase(hit);
    } else {
        if (!state.work.valid()) {
            if (!urgent && state.pending.empty() && Clock::now() - state.changed < 32ms) return false;
            state.running = wanted;
            state.cancel = std::make_shared<std::atomic_bool>(false);
            state.work = std::async(std::launch::async, [wanted, cancel = state.cancel] {
                return visible_faces(*wanted, *cancel);
            });
        }
        if (state.cancel->load() || state.work.wait_for(0ms) != std::future_status::ready) return false;
        masks = std::make_shared<Masks>(state.work.get());
        state.running.reset();
        if (masks->size() != wanted->parts.size()) return false;
    }
    // Two exact poses cover a return from a detail view. Each cache entry
    // shares immutable original-face bits with the selector and brush jobs.
    state.recent.push_front({wanted, masks});
    if (state.recent.size() > 2) state.recent.pop_back();
    const bool live = *wanted == *state.requested;
    if (!live && state.pending.size() == 1 && state.held) return false;

    Region result;
    for (size_t i = 0; i < masks->size(); ++i) {
        const auto &part = wanted->parts[i];
        const auto &mask = (*masks)[i];
        std::shared_ptr<const FacetMask> editable(masks, &mask.editable);
        auto &selector = static_cast<TriangleSelectorPatch &>(*m_triangle_selectors[i]);
        selector.set_draw_view(mask.draw_blocks, wanted->projection * part.transform.matrix(), editable);
        result.emplace(part.id, VolumeRegion{part.mesh, std::move(editable)});
    }
    m_visible_region = std::move(result);
    m_visible_ready = live;
    apply_region();
    if (!state.pending.empty()) {
        auto batch = std::move(state.pending.front());
        state.pending.pop_front();
        if (state.pending.empty()) state.held = false;
        PaintTrace replay("viewport_replay");
        // Only input projection uses the press-time camera. Rendering and
        // navigation always use the live camera, even during a nested event.
        ScopeGuard restore([this, previous = m_replay_camera] { m_replay_camera = previous; invalidate_paint_hit(); });
        m_replay_camera = &batch.camera;
        invalidate_paint_hit();
        for (const auto &input : batch.events)
            gizmo_event(input.action, input.mouse, input.shift, input.alt, input.control);
        state.revision = wxGetApp().plater()->project_revision();
        m_parent.set_as_dirty();
    }
    return live && state.pending.empty();
}
} // namespace Slic3r::GUI
