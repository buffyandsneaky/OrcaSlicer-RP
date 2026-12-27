#include "GLGizmoMmuSegmentation.hpp"
#include "GLGizmosCommon.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PaintRegionSelection.hpp"
#include "slic3r/GUI/Camera.hpp"
#include "slic3r/GUI/GLCanvas3D.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/ImGuiWrapper.hpp"
#include "slic3r/GUI/MeshUtils.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/Selection.hpp"
#include <imgui.h>

namespace Slic3r::GUI {

void GLGizmoMmuSegmentation::arm_region_tool(RegionTool tool)
{
    m_moving_window = m_reveal_region = false;
    m_selection_path.clear();
    m_rectangle.stop_dragging();
    m_selecting = !(m_selecting && m_region_tool == tool);
    m_region_tool = tool;
    const auto *object = m_c->selection_info()->model_object();
    if (object && (tool == RegionTool::Height || tool == RegionTool::Box) && m_spatial_object != object->id()) {
        const auto &bounds = m_parent.get_selection().get_bounding_box();
        m_box_center = bounds.center().cast<float>();
        m_box_size = bounds.size().cast<float>().cwiseMax(.01f);
        m_box_angles.setZero();
        m_lower_z = float(bounds.min.z());
        m_upper_z = float(bounds.max.z());
        m_spatial_object = object->id();
    }
    apply_region();
}

Matrix3d GLGizmoMmuSegmentation::box_orientation() const
{
    return (Eigen::AngleAxisd(Geometry::deg2rad(double(m_box_angles.z())), Vec3d::UnitZ()) *
            Eigen::AngleAxisd(Geometry::deg2rad(double(m_box_angles.y())), Vec3d::UnitY()) *
            Eigen::AngleAxisd(Geometry::deg2rad(double(m_box_angles.x())), Vec3d::UnitX())).toRotationMatrix();
}

void GLGizmoMmuSegmentation::select_spatial_region()
{
    const auto transforms = mesh_trafo_matrices();
    const auto casters = m_c->raycaster()->raycasters();
    if (transforms.size() != casters.size())
        return;
    Transform3d from_box = Transform3d::Identity();
    from_box.linear() = box_orientation();
    from_box.translation() = m_box_center.cast<double>();
    const Vec3d half = .5 * m_box_size.cast<double>();
    edit_region(MaskEdit::Combine, [&](size_t idx, const ModelVolume &volume, FacetMask &faces) {
        const bool height = m_region_tool == RegionTool::Height;
        const Matrix4d frame = height ? transforms[idx].matrix() : (from_box.inverse() * transforms[idx]).matrix();
        std::array<Vec4d, 6> planes;
        for (int axis = 0; axis < 3; ++axis) {
            planes[2 * axis] = frame.row(axis).transpose();
            planes[2 * axis + 1] = -planes[2 * axis];
            if (height && axis != 2) {
                planes[2 * axis].setZero();
                planes[2 * axis + 1].setZero();
            } else {
                planes[2 * axis].w() += height ? -m_lower_z : half[axis];
                planes[2 * axis + 1].w() += height ? m_upper_z : half[axis];
            }
        }
        const auto &mesh = volume.mesh().its;
        casters[idx]->get_aabb_mesh().visit_frustum(planes, [&](size_t face) {
            const auto &f = mesh.indices[face];
            const Vec3d center = (mesh.vertices[f[0]].cast<double>() + mesh.vertices[f[1]].cast<double>() +
                                  mesh.vertices[f[2]].cast<double>()) / 3.;
            if (std::all_of(planes.begin(), planes.end(), [&](const Vec4d &p) {
                    return p.head<3>().dot(center) + p.w() >= -1e-8;
                }))
                faces.set(face);
        });
    });
}

void GLGizmoMmuSegmentation::select_connected(const Vec2d &mouse)
{
    int picked, seed;
    Vec3f hit;
    if (!pick_original(mouse, picked, seed, hit))
        return;
    const auto transforms = mesh_trafo_matrices();
    const auto casters = m_c->raycaster()->raycasters();
    if (size_t(picked) >= casters.size() || transforms.size() != casters.size())
        return;
    const auto &selector = *m_triangle_selectors[picked];
    auto filament = [&](int face, const Vec3f &point) {
        const auto state = selector.filament_at(face, point);
        return state == EnforcerBlockerType::NONE ? std::max(1, m_volumes_extruder_idxs[picked]) : int(state);
    };
    const int color = filament(seed, hit);
    const auto &transform = transforms[picked];
    const Vec3d start = transform * hit.cast<double>();
    const Matrix3d normal_transform = transform.linear().inverse().transpose();
    const double cosine = std::cos(Geometry::deg2rad(double(m_connected_angle)));
    const auto &adj = casters[picked]->get_aabb_mesh().face_neighbor_index();
    edit_region(MaskEdit::Combine, [&](size_t idx, const ModelVolume &volume, FacetMask &faces) {
        if (idx != size_t(picked))
            return;
        const auto &mesh = volume.mesh().its;
        auto normal = [&](int f) -> Vec3d { return (normal_transform * selector.original_normal(f).cast<double>()).normalized(); };
        std::vector<int> queue{seed};
        faces.set(seed);
        for (size_t i = 0; i < queue.size(); ++i) {
            const int current = queue[i];
            Vec3d n;
            if (m_connected_angle < 180.f)
                n = normal(current);
            for (int next : adj[current]) {
                if (next < 0 || faces.test(next))
                    continue;
                if (m_connected_angle < 180.f && n.dot(normal(next)) < cosine - 1e-7)
                    continue;
                if (m_connected_distance > 0.f || m_connected_filament) {
                    const auto &f = mesh.indices[next];
                    const Vec3f center = (mesh.vertices[f[0]] + mesh.vertices[f[1]] + mesh.vertices[f[2]]) / 3.f;
                    if (m_connected_distance > 0.f && (transform * center.cast<double>() - start).squaredNorm() >
                        double(m_connected_distance) * m_connected_distance)
                        continue;
                    if (m_connected_filament && filament(next, center) != color)
                        continue;
                }
                faces.set(next);
                queue.push_back(next);
            }
        }
    });
}

void GLGizmoMmuSegmentation::render_advanced_controls()
{
    const auto &bounds = m_parent.get_selection().get_bounding_box();
    const float span = std::max(1.f, float(bounds.size().norm()));
    if (m_imgui->button(_L("Draw lasso"), _L("Drag an outline around face centers. Release to finish and resume painting. Right-click to cancel.")))
        arm_region_tool(RegionTool::Lasso);
    ImGui::SameLine();
    if (m_imgui->button(_L("Selection brush"), _L("Drag over face centers to edit the selection. Release to resume painting. Right-click to cancel.")))
        arm_region_tool(RegionTool::Brush);
    if (m_selecting && m_region_tool == RegionTool::Brush) {
        m_imgui->slider_float(_L("Brush diameter (px)"), &m_brush_diameter, 2.f, 400.f, "%.0f");
        region_help(_L("Set the diameter of the geometry selection brush in viewport pixels."));
    }
    if (m_imgui->button(_L("Pick connected"), _L("Click a starting face to select connected faces in its part and resume painting. Right-click to cancel.")))
        arm_region_tool(RegionTool::Connected);
    if (m_selecting && m_region_tool == RegionTool::Connected) {
        m_imgui->slider_float(_L("Maximum edge angle"), &m_connected_angle, 0.f, 180.f, "%.1f");
        region_help(_L("Stop connected selection when the angle between adjacent faces exceeds this value."));
        m_imgui->slider_float(_L("Maximum distance (mm, 0 = unlimited)"), &m_connected_distance, 0.f, span, "%.2f");
        region_help(_L("Limit connected selection to this distance from the picked point. Zero allows any distance."));
        m_imgui->checkbox(_L("Match filament at face center"), m_connected_filament);
        region_help(_L("Limit connected selection to neighboring faces whose center has the picked filament."));
    }
    if (m_imgui->button(_L("Selection box"), _L("Adjust the world-space box, then use Apply box to select face centers and resume painting.")))
        arm_region_tool(RegionTool::Box);
    ImGui::SameLine();
    if (m_imgui->button(_L("Height band"), _L("Set two world Z heights and use Apply height band to select face centers and resume painting.")))
        arm_region_tool(RegionTool::Height);
    if (m_selecting && m_region_tool == RegionTool::Box) {
        if (m_imgui->radio_button(_L("Center"), m_box_parameter == 0)) m_box_parameter = 0;
        region_help(_L("Adjust the world position of the selection box."));
        ImGui::SameLine();
        if (m_imgui->radio_button(_L("Size"), m_box_parameter == 1)) m_box_parameter = 1;
        region_help(_L("Adjust the width, depth and height of the selection box."));
        ImGui::SameLine();
        if (m_imgui->radio_button(_L("Rotation"), m_box_parameter == 2)) m_box_parameter = 2;
        region_help(_L("Rotate the selection box about its world center."));
        const wxString axes[] = { _L("Box X"), _L("Box Y"), _L("Box Z") };
        for (int axis = 0; axis < 3; ++axis) {
            if (m_box_parameter == 0)
                m_imgui->slider_float(axes[axis], &m_box_center[axis], float(bounds.min[axis]) - span,
                                      float(bounds.max[axis]) + span, "%.2f mm");
            else if (m_box_parameter == 1)
                m_imgui->slider_float(axes[axis], &m_box_size[axis], .01f, 2.f * span, "%.2f mm");
            else
                m_imgui->slider_float(axes[axis], &m_box_angles[axis], -180.f, 180.f, "%.1f deg");
            region_help(_L("Adjust this axis, or drag the box in the viewport. Release a drag or choose Apply box to paint the new region."));
        }
        if (m_imgui->button(_L("Apply box"), _L("Select original face centers inside this box and resume painting.")) && m_box_size.allFinite() && m_box_center.allFinite() && m_box_angles.allFinite())
            select_spatial_region();
    }
    if (m_selecting && m_region_tool == RegionTool::Height) {
        const float low = float(bounds.min.z()), high = std::max(low + .01f, float(bounds.max.z()));
        m_imgui->slider_float(_L("Minimum Z (mm)"), &m_lower_z, low, high, "%.2f");
        region_help(_L("Lowest face-center elevation to include."));
        m_imgui->slider_float(_L("Maximum Z (mm)"), &m_upper_z, low, high, "%.2f");
        region_help(_L("Highest face-center elevation to include."));
        if (m_imgui->button(_L("Apply height band"), _L("Select original face centers between these world heights and resume painting.")) && std::isfinite(m_lower_z) && std::isfinite(m_upper_z) && m_lower_z <= m_upper_z)
            select_spatial_region();
    }
    if (m_selecting && m_region_tool != RegionTool::Rectangle && m_imgui->button(_L("Cancel selection"), _L("Discard the gesture and resume painting with the existing selection. Right-click in the viewport also cancels."))) {
        m_selecting = false;
        m_rectangle.stop_dragging();
        m_selection_path.clear();
        apply_region();
    }
    if (m_imgui->button(_L("Select all faces"), _L("Make every printable face editable and resume painting.")))
        edit_region(MaskEdit::Modify, [](size_t, const ModelVolume &, FacetMask &f) { f.set(); });
    ImGui::SameLine();
    if (m_imgui->button(_L("Invert faces"), _L("Swap the editable and locked faces and resume painting.")))
        edit_region(MaskEdit::Modify, [](size_t, const ModelVolume &, FacetMask &f) { f.flip(); });
    const bool grow = m_imgui->button(_L("Expand one ring"), _L("Include the neighbors across one mesh edge and resume painting."));
    ImGui::SameLine();
    if (m_imgui->button(_L("Shrink one ring"), _L("Remove one ring of faces touching the selection boundary or an open mesh edge.")) || grow) {
        const auto casters = m_c->raycaster()->raycasters();
        if (casters.size() == m_triangle_selectors.size())
            edit_region(MaskEdit::Modify, [&](size_t idx, const ModelVolume &, FacetMask &f) {
                PaintRegionSelection::resize_one_ring(f, casters[idx]->get_aabb_mesh().face_neighbor_index(), grow);
            });
    }
}

void GLGizmoMmuSegmentation::render_region_preview()
{
    if (!m_selecting)
        return;
    ImDrawList *draw = ImGui::GetBackgroundDrawList();
    const ImU32 color = m_region_op == RegionOp::Subtract ? IM_COL32(255, 100, 90, 245) : IM_COL32(70, 230, 190, 245);
    if (m_region_tool == RegionTool::Rectangle) {
        if (!m_rectangle.is_dragging() && !(m_moving_window && m_screen_region)) return;
        const auto b = m_rectangle.is_dragging() ? screen_bounds() : m_screen_region->bounds;
        ImVec2 lo(float(b.min().x()),float(b.min().y())), hi(float(b.max().x()),float(b.max().y()));
        draw->AddRectFilled(lo, hi, IM_COL32(30,190,176,32));
        draw->AddRect(lo, hi, IM_COL32(10,35,40,245), 0.f, 0, 4.f);
        draw->AddRect(lo, hi, color, 0.f, 0, 2.f);
        if (m_moving_window)
            for (int x=0; x<3; ++x) for (int y=0; y<3; ++y) {
                if (x==1 && y==1) continue;
                const float px = lo.x + (hi.x-lo.x)*x*.5f, py = lo.y + (hi.y-lo.y)*y*.5f;
                draw->AddRectFilled(ImVec2(px-4,py-4), ImVec2(px+4,py+4), color);
            }
        return;
    }
    if (m_region_tool == RegionTool::Brush || m_region_tool == RegionTool::Lasso) {
        const bool brush = m_region_tool == RegionTool::Brush;
        for (size_t i = 1; i < m_selection_path.size(); ++i) {
            const auto &a = m_selection_path[i - 1], &b = m_selection_path[i];
            draw->AddLine(ImVec2(float(a.x()), float(a.y())), ImVec2(float(b.x()), float(b.y())),
                          brush ? IM_COL32(70, 200, 190, 80) : color, brush ? m_brush_diameter : 2.f);
        }
        if (brush && !ImGui::GetIO().WantCaptureMouse)
            draw->AddCircle(ImGui::GetIO().MousePos, .5f * m_brush_diameter, color, 48, 2.f);
        else if (!brush && m_selection_path.size() >= 3) {
            const auto &first = m_selection_path.front(), &last = m_selection_path.back();
            draw->AddLine(ImVec2(float(first.x()), float(first.y())), ImVec2(float(last.x()), float(last.y())), color, 1.f);
        }
        return;
    }
    if (m_region_tool != RegionTool::Box && m_region_tool != RegionTool::Height)
        return;
    const auto &camera = wxGetApp().plater()->get_camera();
    const auto &vp = camera.get_viewport();
    const Matrix4d projection = camera.get_projection_matrix().matrix() * camera.get_view_matrix().matrix();
    const bool height = m_region_tool == RegionTool::Height;
    const auto &bounds = m_parent.get_selection().get_bounding_box();
    const Vec3d half = height ? Vec3d(.5 * bounds.size().x(), .5 * bounds.size().y(), .5 * (m_upper_z - m_lower_z)) :
                                Vec3d(.5 * m_box_size.cast<double>());
    const Vec3d center = height ? Vec3d(bounds.center().x(), bounds.center().y(), .5 * (m_lower_z + m_upper_z)) :
                                  Vec3d(m_box_center.cast<double>());
    const Matrix3d rotation = height ? Matrix3d::Identity() : box_orientation();
    std::array<std::optional<ImVec2>, 8> corners;
    for (int i = 0; i < 8; ++i) {
        Vec3d local = half;
        for (int axis = 0; axis < 3; ++axis)
            if (!(i & (1 << axis))) local[axis] *= -1.;
        const Vec4d point = projection * (center + rotation * local).homogeneous();
        if (point.allFinite() && point.w() > 1e-6) {
            const Vec2d ndc = point.head<2>() / point.w();
            corners[i] = ImVec2(float(vp[0] + (1. + ndc.x()) * .5 * vp[2]), float(vp[3] - vp[1] - (1. + ndc.y()) * .5 * vp[3]));
        }
    }
    for (int i = 0; i < 8; ++i)
        for (int axis = 0; axis < 3; ++axis) {
            int j = i ^ (1 << axis);
            if (j > i && corners[i] && corners[j] && (!height || axis < 2))
                draw->AddLine(*corners[i], *corners[j], color, 2.f);
        }
}

} // namespace Slic3r::GUI
