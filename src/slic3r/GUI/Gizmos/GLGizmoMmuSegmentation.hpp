#ifndef slic3r_GLGizmoMmuSegmentation_hpp_
#define slic3r_GLGizmoMmuSegmentation_hpp_

#include "GLGizmoPainterBase.hpp"
#include "slic3r/GUI/GLSelectionRectangle.hpp"
#include "slic3r/GUI/I18N.hpp"
#include <cstddef>
#include <functional>
#include <atomic>
#include <deque>
#include <future>
#include <cassert>
#include <vector>
#include "slic3r/GUI/Gizmos/GLGizmoBase.hpp"
#include <string>
#include "libslic3r/TriangleSelector.hpp"
#include "libslic3r/Color.hpp"
#include <wx/string.h>
#include <wx/gdicmn.h>
#include <set>
#include <map>
#include <utility>

namespace Slic3r { class FacetPaintRevision; }

namespace Slic3r::GUI {

class GLMmSegmentationGizmo3DScene
{
public:
    GLMmSegmentationGizmo3DScene() = delete;

    explicit GLMmSegmentationGizmo3DScene(size_t triangle_indices_buffers_count)
    {
    }

    virtual ~GLMmSegmentationGizmo3DScene() { release_geometry(); }

    [[nodiscard]] inline bool has_VBOs(size_t triangle_indices_idx) const
    {
        assert(triangle_indices_idx < this->triangle_patches.size());
        return this->triangle_indices_VBO_ids[triangle_indices_idx] != 0;
    }

    // Release the geometry data, release OpenGL VBOs.
    void release_geometry();
    // Finalize the initialization of the geometry, upload the geometry to OpenGL VBO objects
    // and possibly releasing it if it has been loaded into the VBOs.
    void finalize_vertices();
    // Finalize the initialization of the indices, upload the indices to OpenGL VBO objects
    // and possibly releasing it if it has been loaded into the VBOs.
    void finalize_triangle_indices();

    void clear()
    {
        this->vertices.clear();
        // BBS
        this->triangle_indices_VBO_ids.clear();
        this->triangle_indices_sizes.clear();

        for (TrianglePatch& patch : this->triangle_patches)
            patch.triangle_indices.clear();
        this->triangle_patches.clear();
    }

    void render(size_t triangle_indices_idx) const;

    std::vector<float>            vertices;
    //std::vector<std::vector<int>> triangle_indices;

    // BBS
    std::vector<TrianglePatch>    triangle_patches;

    // When the triangle indices are loaded into the graphics card as Vertex Buffer Objects,
    // the above mentioned std::vectors are cleared and the following variables keep their original length.
    std::vector<size_t> triangle_indices_sizes;

    // IDs of the Vertex Array Objects, into which the geometry has been loaded.
    // Zero if the VBOs are not sent to GPU yet.
    unsigned int              vertices_VAO_id{ 0 };
    unsigned int              vertices_VBO_id{0};
    std::vector<unsigned int> triangle_indices_VBO_ids;
};

class GLGizmoMmuSegmentation : public GLGizmoPainterBase
{
public:
    GLGizmoMmuSegmentation(GLCanvas3D& parent, const std::string& icon_filename, unsigned int sprite_id);
    ~GLGizmoMmuSegmentation() override = default;

    void render_painter_gizmo() override;
    bool on_mouse(const wxMouseEvent &event) override;
    bool is_dragging_region() const { return m_selecting && m_rectangle.is_dragging(); }
    bool gizmo_event(SLAGizmoEventType action, const Vec2d &mouse, bool shift, bool alt, bool control) override;

    void enable_region_selection();
    void data_changed(bool is_serializing) override;
    void refresh_paint_history() { update_from_model_object(false); }
    bool defer_paint_validation() const { return m_total_faces >= 100000; }

    // The paint material limit follows EnforcerBlockerType::ExtruderMax: TriangleSelector
    // serialization covers the extended (17..32) range through an escape nibble. Mixed-color
    // filaments occupy ordinary slots, so they draw from the same budget as physical ones.
    static const constexpr size_t EXTRUDERS_LIMIT = static_cast<size_t>(EnforcerBlockerType::ExtruderMax);

    const float get_cursor_radius_min() const override { return CursorRadiusMin; }

    // BBS
    bool on_number_key_down(int number);
    bool on_tool_shortcut(Shortcut shortcut) override;

protected:
    // BBS
    ColorRGBA get_cursor_hover_color() const override;
    void on_set_state() override;

    EnforcerBlockerType get_left_button_state_type() const override { return EnforcerBlockerType(m_selected_extruder_idx + 1); }
    EnforcerBlockerType get_right_button_state_type() const override { return EnforcerBlockerType(-1); }

    void on_render_input_window(float x, float y, float bottom_limit) override;
    std::string on_get_name() const override;
    void render_tooltip_button(float x, float y);
    bool on_is_selectable() const override;
    bool on_is_activable() const override;

    wxString handle_snapshot_action_name(bool shift_down, Button button_down) const override;

    std::string get_gizmo_entering_text() const override { return _u8L("Entering color painting"); }
    std::string get_gizmo_leaving_text() const override { return _u8L("Leaving color painting"); }
    std::string get_action_snapshot_name() const override { return _u8L("Color painting editing"); }

    // BBS
    size_t                            m_selected_extruder_idx = 0;
    std::vector<ColorRGBA>            m_extruders_colors;
    std::vector<int>                  m_volumes_extruder_idxs;

    // BBS
    wchar_t                           m_current_tool = 0;
    
    // Filament remap feature
    std::vector<size_t>               m_extruder_remap;      // index → target extruder index
    // Colours each gradient mixed filament actually prints, bottom of the model first, mirrored
    // from Plater so the extruder swatches draw the same fade the editor previews. Plain
    // filament slots keep an empty ramp.
    std::vector<std::vector<wxColour>> m_gradient_ramps;
    // ORCA: Cache used filaments to filter UI
    std::set<size_t>                  m_used_filaments;      // Set of used filament indices (cached)

    static const constexpr float      CursorRadiusMin = 0.1f; // cannot be zero

private:
    bool on_init() override;

    // BBS. remove const.
    void update_model_object() override;
    //BBS: add logic to distinguish the first_time_update and later_update
    void update_from_model_object(bool first_update = false) override;
    void tool_changed(wchar_t old_tool, wchar_t new_tool);

    void on_opening() override;
    void on_shutdown() override;
    PainterGizmoType get_painter_type() const override;

    struct StrokeHit {
        int volume = -1;
        size_t facet = 0;
        Vec3f point = Vec3f::Zero();
    };
    struct StrokeBatch {
        std::future<std::vector<StrokeHit>> hits;
        std::vector<TriangleSelector::ClippingPlane> clip;
        EnforcerBlockerType state;
        uint64_t revision;
        TriangleSelector::CursorType cursor;
        float radius;
        bool split;
        float overhang_angle;
        Vec3f tilt;
        Vec3d eye;
        std::vector<Transform3d> transforms;
    };
    std::deque<StrokeBatch> m_stroke_work;
    std::shared_ptr<std::atomic_bool> m_stroke_cancel;
    std::optional<Vec2d> m_stroke_last;
    void queue_brush_drag(const Vec2d &end, bool erase);
    void commit_brush_drag(bool wait, bool only_oldest = false);
    void cancel_brush_drag();

    struct SelectorSource {
        ObjectID volume;
        std::weak_ptr<const TriangleMesh> mesh;
        std::shared_ptr<const FacetPaintRevision> paint;
    };
    std::vector<SelectorSource> m_selector_sources;
    size_t m_selector_color_count = 0;
    void init_model_triangle_selectors();
    void render_region_controls();
    enum class RegionTool { Rectangle, Lasso, Brush, Connected, Box, Height };
    enum class MaskEdit { Combine, Modify };
    using FacetMask = TriangleSelector::FacetMask;
    void select_screen_region();
    void edit_region(MaskEdit mode, const std::function<void(size_t, const ModelVolume &, FacetMask &)> &edit);
    void select_connected(const Vec2d &mouse);
    void select_spatial_region();
    void arm_region_tool(RegionTool tool);
    void render_advanced_controls();
    void render_region_preview();
    Eigen::AlignedBox2d screen_bounds() const;
    Matrix3d box_orientation() const;
    void apply_region();
    void focus_region();
    void restore_region_view();

    struct VolumeRegion {
        std::weak_ptr<const TriangleMesh> mesh;
        std::shared_ptr<const TriangleSelector::FacetMask> faces;
    };
    using Region = std::map<ObjectID, VolumeRegion>;
    Region m_region;
    Region m_visible_region;
    struct ViewportRegion;
    std::shared_ptr<ViewportRegion> m_viewport_region;
    bool m_automatic = true;
    bool m_visible_ready = false;
    bool refresh_visible_region(bool urgent);
    bool defer_viewport_input(SLAGizmoEventType action, const Vec2d &mouse, bool shift, bool alt, bool control);
    void reset_visible_region();
    void enter_region_mode();
    std::optional<Region> m_previous_region;
    GLSelectionRectangle m_rectangle;
    enum class RegionOp { Replace, Add, Subtract };
    struct ScreenRegion {
        Eigen::AlignedBox2d bounds;
        Matrix4d projection;
        std::vector<Transform3d> transforms;
        Vec2i32 viewport;
        Region raw, base;
        RegionOp operation;
        bool through, unclipped;
    };
    std::optional<ScreenRegion> m_screen_region;
    bool m_moving_window = false, m_reveal_region = false;
    Vec2i32 m_resize_edges = Vec2i32::Zero();
    Vec2d m_drag_origin = Vec2d::Zero();
    Vec3f m_box_drag_start = Vec3f::Zero();
    size_t m_visibility_tests = 0;
    RegionOp m_region_op = RegionOp::Replace;
    RegionTool m_region_tool = RegionTool::Rectangle;
    std::vector<Vec2d> m_selection_path;
    bool m_advanced = false;
    float m_brush_diameter = 40.f;
    float m_connected_angle = 180.f;
    float m_connected_distance = 0.f;
    bool m_connected_filament = false;
    std::optional<ObjectID> m_spatial_object;
    int m_box_parameter = 0;
    Vec3f m_box_center = Vec3f::Zero();
    Vec3f m_box_size = Vec3f::Ones();
    Vec3f m_box_angles = Vec3f::Zero();
    float m_lower_z = 0.f, m_upper_z = 1.f;
    TriangleSelectorGUI::OutsideRegion m_outside = TriangleSelectorGUI::OutsideRegion::Hide;
    bool m_region_enabled = false;
    bool m_selecting = false;
    bool m_through = false;
    size_t m_selected_faces = 0;
    size_t m_total_faces = 0;
    void region_help(const wxString &message) const;
    wxString active_selection_tool() const;
    size_t m_rectangle_candidates = 0;
    double m_rectangle_ms = 0.;
    double m_publish_ms = 0.;
    bool m_show_paint_timings = false;
    struct SavedView { Vec3d position, target, up; double zoom; };
    std::optional<SavedView> m_prefocus_view;

    // ORCA
    bool draw_color_button(int idx, const char* id_str, const ColorRGBA& color, ColorRGBA& map_color, bool active, float scale);
    // Gradient ramp of a filament slot, or nullptr when the slot is a plain single color
    // filament. A non-null result is never empty.
    const std::vector<wxColour>* gradient_of(int idx) const
    {
        return idx >= 0 && idx < (int) m_gradient_ramps.size() && !m_gradient_ramps[idx].empty() ? &m_gradient_ramps[idx] : nullptr;
    }

    // BBS
    void update_triangle_selectors_colors();
    void init_extruders_data();
    
    // Filament remapping methods
    void remap_filament_assignments();
    void render_filament_remap_ui(float window_width, float max_tooltip_width, float scale);
    // ORCA: Helper to update the cache of used filaments
    void update_used_filaments();

    // This map holds all translated description texts, so they can be easily referenced during layout calculations
    // etc. When language changes, GUI is recreated and this class constructed again, so the change takes effect.
    std::map<std::string, wxString> m_desc;

    // Contains all shortcuts in the format of {shortcut, description}, e.g. {alt + _L("Left mouse button"), _L("Part_selection")}
    std::vector<std::pair<wxString, wxString>> m_shortcuts_brush;
    // Contains all shortcuts in the format of {shortcut, description}, e.g. {alt + _L("Left mouse button"), _L("Part_selection")}
    std::vector<std::pair<wxString, wxString>> m_shortcuts_bucket_fill;
    std::vector<std::pair<wxString, wxString>> m_shortcuts_planar_fill; // ORCA
    std::vector<std::pair<wxString, wxString>> m_shortcuts_connected_fill; // ORCA no Ctrl + mouse wheel line
    // Contains all shortcuts in the format of {shortcut, description}, e.g. {alt + _L("Left mouse button"), _L("Part_selection")}
    std::vector<std::pair<wxString, wxString>> m_shortcuts_gap_fill;
};

} // namespace Slic3r


#endif // slic3r_GLGizmoMmuSegmentation_hpp_
