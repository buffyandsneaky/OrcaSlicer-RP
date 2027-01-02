#include "slic3r/GUI/PaintTrace.hpp"
#include "GLGizmoMmuSegmentation.hpp"
#include "slic3r/GUI/ModelPaintPalette.hpp"
#include <tbb/parallel_for.h>
#include <chrono>
#include "libslic3r/PaintRegionSelection.hpp"

#include "slic3r/GUI/GLCanvas3D.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/Shortcuts.hpp"
#include "slic3r/GUI/ImGuiWrapper.hpp"
#include "slic3r/GUI/Camera.hpp"
#include "slic3r/GUI/CameraUtils.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/BitmapCache.hpp"
#include "slic3r/GUI/format.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/NotificationManager.hpp"
#include "slic3r/GUI/GUI.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Utils.hpp"
#include "slic3r/Utils/UndoRedo.hpp"
#include "GLGizmoUtils.hpp"


#include <cstddef>
#include <cassert>
#include <algorithm>
#include <array>
#include <glad/gl.h>
#include <string>
#include "libslic3r/Config.hpp"
#include <vector>
#include <utility>
#include "slic3r/GUI/Gizmos/GLGizmoPainterBase.hpp"
#include "slic3r/GUI/3DScene.hpp"
#include "slic3r/GUI/Gizmos/GLGizmoBase.hpp"
#include "libslic3r/Color.hpp"
#include <imgui.h>
#include <wx/colour.h>
#include "libslic3r/TriangleSelector.hpp"
#include "slic3r/GUI/Event.hpp"
#include <memory>
#include <wx/busycursor.h>
#include <wx/busyinfo.h>
#include <wx/glcanvas.h>
#include <optional>
#include <cmath>
#include "libslic3r/Format/bbs_3mf.hpp"
#include "slic3r/GUI/OpenGLManager.hpp"
#include "slic3r/GUI/GLShader.hpp"
#include "libslic3r/CutUtils.hpp"
#include "libslic3r/Preset.hpp"
#include "slic3r/GUI/Gizmos/GLGizmosCommon.hpp"
#include "slic3r/GUI/Gizmos/GLGizmosManager.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "slic3r/GUI/PartPlate.hpp"
#include "slic3r/GUI/Selection.hpp"
#include "slic3r/GUI/GUI_Utils.hpp"

namespace Slic3r::GUI {

static ModelPaintPalette paint_palette(size_t count)
{
    return {std::min(count, size_t(EnforcerBlockerType::ExtruderMax)), SupportEngineering::reserved_paint_slot()};
}

static inline void show_notification_extruders_limit_exceeded()
{
    wxGetApp()
        .plater()
        ->get_notification_manager()
        ->push_notification(NotificationType::MmSegmentationExceededExtrudersLimit, NotificationManager::NotificationLevel::PrintInfoNotificationLevel,
                            GUI::format(_L_PLURAL("Filament count exceeds the maximum number that painting tool supports. Only the "
                                                  "first %1% filament will be available in painting tool.",
                                                  "Filament count exceeds the maximum number that painting tool supports. Only the "
                                                  "first %1% filaments will be available in painting tool.",
                                                  unsigned(GLGizmoMmuSegmentation::EXTRUDERS_LIMIT)),
                                        GLGizmoMmuSegmentation::EXTRUDERS_LIMIT));
}

void GLGizmoMmuSegmentation::on_opening()
{
    if (wxGetApp().filaments_cnt() > int(GLGizmoMmuSegmentation::EXTRUDERS_LIMIT))
        show_notification_extruders_limit_exceeded();
}

void GLGizmoMmuSegmentation::on_shutdown()
{
    cancel_brush_drag();
    restore_region_view();
    reset_visible_region();
    m_automatic = true;
    m_region.clear();
    m_previous_region.reset();
    m_region_enabled = m_selecting = false;
    m_selected_faces = m_total_faces = 0;
    m_outside = TriangleSelectorGUI::OutsideRegion::Hide;
    m_moving_window = m_reveal_region = false;
    m_screen_region.reset();
    m_advanced = false;
    m_selector_sources.clear();
    m_spatial_object.reset();
    m_region_tool = RegionTool::Rectangle;
    m_selection_path.clear();
    m_rectangle.stop_dragging();
    m_parent.use_slope(false);
    m_parent.toggle_model_objects_visibility(true);
}

std::string GLGizmoMmuSegmentation::on_get_name() const
{
    return _u8L("Color Painting");
}

bool GLGizmoMmuSegmentation::on_is_selectable() const
{
    return (wxGetApp().preset_bundle->printers.get_edited_preset().printer_technology() == ptFFF
            && /*wxGetApp().get_mode() != comSimple && */wxGetApp().filaments_cnt() > 1);
}

bool GLGizmoMmuSegmentation::on_is_activable() const
{
    const Selection& selection = m_parent.get_selection();
    return !selection.is_empty() && (selection.is_single_full_instance() || selection.is_any_volume()) && wxGetApp().filaments_cnt() > 1;
}

static std::vector<int> get_extruder_id_for_volumes(const ModelObject &model_object)
{
    std::vector<int> extruders_idx;
    extruders_idx.reserve(model_object.volumes.size());
    for (const ModelVolume *model_volume : model_object.volumes) {
        if (!model_volume->is_model_part())
            continue;

        extruders_idx.emplace_back(model_volume->extruder_id());
    }

    return extruders_idx;
}

void GLGizmoMmuSegmentation::init_extruders_data()
{
    SupportEngineering::reserved_paint_slot(true);
    m_extruders_colors      = wxGetApp().plater()->get_extruders_colors();
    if (m_selected_extruder_idx >= m_extruders_colors.size())
        m_selected_extruder_idx = 0;

    paint_palette(m_extruders_colors.size()).ensure_selection(m_selected_extruder_idx);
    m_gradient_ramps = wxGetApp().plater()->get_filament_gradient_ramps();
    m_gradient_ramps.resize(m_extruders_colors.size());

    // keep remap table consistent with current extruder count
    m_extruder_remap.resize(m_extruders_colors.size());
    for (size_t i = 0; i < m_extruder_remap.size(); ++i)
        m_extruder_remap[i] = i;
}

bool GLGizmoMmuSegmentation::on_init()
{
    // BBS
    m_shortcut = Shortcut::GizmoMmuSegmentation;

    const wxString ctrl  = GUI::shortkey_ctrl_prefix();
    const wxString alt   = GUI::shortkey_alt_prefix();
    const wxString shift = GUI::shortkey_shift_prefix();

    m_desc["cursor_size"]      = _L("Brush size");
    m_desc["cursor_type"]      = _L("Brush shape");
    m_desc["paint"]            = _L("Paint");
    m_desc["erase"]            = _L("Erase");
    m_desc["shortcut_key"]     = _L("Choose filament");
    m_desc["planar_fill_offset"] = _L("Plane offset");
    m_desc["gap_area"]         = _L("Gap area");
    m_desc["perform"]          = _L("Apply");
    m_desc["remove_all"]       = _L("Erase all");
    m_desc["circle"]           = _L("Circle");
    m_desc["sphere"]           = _L("Sphere");
    m_desc["pointer"]          = _L("Triangles");
    m_desc["filaments"]        = _L("Filaments");
    m_desc["tool_type"]        = _L("Tool type");
    m_desc["tool_brush"]       = _L("Brush");
    m_desc["tool_smart_fill"]  = _L("Smart fill");
    m_desc["tool_bucket_fill"] = _L("Bucket fill");
    m_desc["smart_fill_angle"] = _L("Smart fill angle");
    m_desc["height_range"]     = _L("Height range");
    m_desc["toggle_wireframe"] = _L("Toggle Wireframe");
    m_desc["perform_remap"]    = _u8L("Remap filaments");
    m_desc["remap"]            = _L("Remap");
    m_desc["remap_reset"]      = _L("Reset");

    std::pair<wxString, wxString> paint_shortcut            = {_L("Left mouse button"),         m_desc["paint"]};
    std::pair<wxString, wxString> erase_shortcut            = {shift + _L("Left mouse button"), m_desc["erase"]};
    std::pair<wxString, wxString> toggle_wireframe_shortcut = {alt + shift + _L_CONTEXT("Enter", "Keyboard Shortcut"),       m_desc["toggle_wireframe"]};

    m_shortcuts_brush = {
        paint_shortcut,
        erase_shortcut,
        {ctrl + _L("Mouse wheel"), m_desc["cursor_size"]},
        toggle_wireframe_shortcut
    };

    m_shortcuts_bucket_fill = {
        paint_shortcut,
        erase_shortcut,
        {ctrl + _L("Mouse wheel"), m_desc["smart_fill_angle"]},
        toggle_wireframe_shortcut
    };

    m_shortcuts_planar_fill = {
        paint_shortcut,
        erase_shortcut,
        {ctrl + _L("Mouse wheel"), m_desc["planar_fill_offset"]},
        toggle_wireframe_shortcut
    };

    m_shortcuts_connected_fill = {
        paint_shortcut,
        erase_shortcut,
        toggle_wireframe_shortcut
    };

    m_shortcuts_gap_fill = {
        {ctrl + _L("Mouse wheel"), m_desc["gap_area"]},
        toggle_wireframe_shortcut
    };

    init_extruders_data();

    return true;
}

GLGizmoMmuSegmentation::GLGizmoMmuSegmentation(GLCanvas3D& parent, const std::string& icon_filename, unsigned int sprite_id)
    : GLGizmoPainterBase(parent, icon_filename, sprite_id), m_current_tool(ImGui::CircleButtonIcon)
{
}

void GLGizmoMmuSegmentation::render_painter_gizmo()
{
    commit_brush_drag(false);
    refresh_visible_region(false);
    const Selection& selection = m_parent.get_selection();

    glsafe(::glEnable(GL_BLEND));
    glsafe(::glEnable(GL_DEPTH_TEST));

    if (m_current_tool == ImGui::GapFillIcon) {
        const int slot = SupportEngineering::reserved_paint_slot();
        for (size_t i = 0; i < m_triangle_selectors.size() && i < m_volumes_extruder_idxs.size(); ++i)
            static_cast<TriangleSelectorPatch &>(*m_triangle_selectors[i]).set_gap_reservation(slot, std::max(1, m_volumes_extruder_idxs[i]));
    }
    render_triangles(selection);

    if (!m_region_enabled || m_automatic || m_selecting || m_outside != TriangleSelectorGUI::OutsideRegion::Hide) {
        m_c->object_clipper()->render_cut();
        m_c->instances_hider()->render_cut();
    }
    if (!m_selecting && (!m_region_enabled || (m_selected_faces && (!m_automatic || m_visible_ready))))
    {
        PaintTrace trace("cursor");
        render_cursor();
        if (PaintTrace::enabled()) {
            const auto mouse = m_parent.get_local_mouse_position();
            BOOST_LOG_TRIVIAL(info) << "paint_cursor x=" << mouse.x() << " y=" << mouse.y();
        }
    }

    glsafe(::glDisable(GL_BLEND));
}

void GLGizmoMmuSegmentation::data_changed(bool is_serializing)
{
    GLGizmoPainterBase::data_changed(is_serializing);

    if (m_state != On || wxGetApp().preset_bundle->printers.get_edited_preset().printer_technology() != ptFFF || wxGetApp().filaments_cnt() <= 1)
        return;

    ModelObject* model_object = m_c->selection_info()->model_object();
    int prev_extruders_count = int(m_extruders_colors.size());
    // A mixed slot can switch between blended and gradient without its colour changing.
    auto gradient_ramps = wxGetApp().plater()->get_filament_gradient_ramps();
    gradient_ramps.resize(m_extruders_colors.size());
    if (prev_extruders_count != wxGetApp().filaments_cnt()) {
        if (wxGetApp().filaments_cnt() > int(GLGizmoMmuSegmentation::EXTRUDERS_LIMIT))
            show_notification_extruders_limit_exceeded();

        this->init_extruders_data();
        // Reinitialize triangle selectors because of change of extruder count need also change the size of GLIndexedVertexArray
        if (prev_extruders_count != wxGetApp().filaments_cnt())
            this->init_model_triangle_selectors();
    } else if (wxGetApp().plater()->get_extruders_colors() != m_extruders_colors || gradient_ramps != m_gradient_ramps) {
        this->init_extruders_data();
        this->update_triangle_selectors_colors();
    }
    else if (model_object != nullptr && get_extruder_id_for_volumes(*model_object) != m_volumes_extruder_idxs) {
        this->init_model_triangle_selectors();
    }
}

// BBS
bool GLGizmoMmuSegmentation::on_number_key_down(int number)
{
    const auto palette = paint_palette(m_extruders_colors.size());
    if (number > 0 && palette.allows(size_t(number - 1)))
        m_selected_extruder_idx = size_t(number - 1);

    // Consume a reserved shortcut too, so it cannot fall through to object assignment.
    return true;
}

bool GLGizmoMmuSegmentation::on_tool_shortcut(Shortcut shortcut)
{
    switch (shortcut) {
    case Shortcut::PaintToolFill:        m_current_tool = ImGui::FillButtonIcon; break;
    case Shortcut::PaintToolTriangle:    m_current_tool = ImGui::TriangleButtonIcon; break;
    case Shortcut::PaintToolSphere:      m_current_tool = ImGui::SphereButtonIcon; break;
    case Shortcut::PaintToolCircle:      m_current_tool = ImGui::CircleButtonIcon; break;
    case Shortcut::PaintToolHeightRange: m_current_tool = ImGui::HeightRangeIcon; break;
    case Shortcut::PaintToolGapFill:     m_current_tool = ImGui::GapFillIcon; break;
    default: return false;
    }
    return true;
}

static void render_extruders_combo(const std::string& label,
                                   const std::vector<std::string>& extruders,
                                   const std::vector<ColorRGBA>& extruders_colors,
                                   size_t& selection_idx)
{
    assert(!extruders_colors.empty());
    assert(extruders_colors.size() == extruders_colors.size());

    size_t selection_out = selection_idx;
    // It is necessary to use BeginGroup(). Otherwise, when using SameLine() is called, then other items will be drawn inside the combobox.
    ImGui::BeginGroup();
    ImVec2 combo_pos = ImGui::GetCursorScreenPos();
    if (ImGui::BeginCombo(label.c_str(), "")) {
        for (size_t extruder_idx = 0; extruder_idx < std::min(extruders.size(), GLGizmoMmuSegmentation::EXTRUDERS_LIMIT); ++extruder_idx) {
            ImGui::PushID(int(extruder_idx));
            ImVec2 start_position = ImGui::GetCursorScreenPos();

            if (ImGui::Selectable("", extruder_idx == selection_idx))
                selection_out = extruder_idx;

            ImGui::SameLine();
            ImGuiStyle &style  = ImGui::GetStyle();
            float       height = ImGui::GetTextLineHeight();
            ImGui::GetWindowDrawList()->AddRectFilled(start_position, ImVec2(start_position.x + height + height / 2, start_position.y + height), ImGuiWrapper::to_ImU32(extruders_colors[extruder_idx]));
            ImGui::GetWindowDrawList()->AddRect(start_position, ImVec2(start_position.x + height + height / 2, start_position.y + height), IM_COL32_BLACK);

            ImGui::SetCursorScreenPos(ImVec2(start_position.x + height + height / 2 + style.FramePadding.x, start_position.y));
            ImGui::Text("%s", extruders[extruder_idx].c_str());
            ImGui::PopID();
        }

        ImGui::EndCombo();
    }

    ImVec2      backup_pos = ImGui::GetCursorScreenPos();
    ImGuiStyle &style      = ImGui::GetStyle();

    ImGui::SetCursorScreenPos(ImVec2(combo_pos.x + style.FramePadding.x, combo_pos.y + style.FramePadding.y));
    ImVec2 p      = ImGui::GetCursorScreenPos();
    float  height = ImGui::GetTextLineHeight();

    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + height + height / 2, p.y + height), ImGuiWrapper::to_ImU32(extruders_colors[selection_idx]));
    ImGui::GetWindowDrawList()->AddRect(p, ImVec2(p.x + height + height / 2, p.y + height), IM_COL32_BLACK);

    ImGui::SetCursorScreenPos(ImVec2(p.x + height + height / 2 + style.FramePadding.x, p.y));
    ImGui::Text("%s", extruders[selection_out].c_str());
    ImGui::SetCursorScreenPos(backup_pos);
    ImGui::EndGroup();

    selection_idx = selection_out;
}

void GLGizmoMmuSegmentation::render_tooltip_button(float x, float y)
{
    auto get_shortcuts = [this]() -> std::vector<std::pair<wxString, wxString>> {
        switch (m_tool_type) {
        case ToolType::BRUSH: return m_shortcuts_brush;

        case ToolType::BUCKET_FILL:
        case ToolType::SMART_FILL: return m_fill_mode == FillMode::Planar    ? m_shortcuts_planar_fill :
                                          m_fill_mode == FillMode::Connected ? m_shortcuts_connected_fill : m_shortcuts_bucket_fill;

        case ToolType::GAP_FILL: return m_shortcuts_gap_fill;

        default: return {};
        }
    };

    GLGizmoUtils::render_tooltip_button(m_imgui, m_parent, get_shortcuts(), x, y);
}

// ORCA
bool GLGizmoMmuSegmentation::draw_color_button(int idx, const char* id_str, const ColorRGBA& color, ColorRGBA& map_color, bool active, float scale)
{
    // Inset of the frame stroked below, which is what trims the swatch down to its visible shape.
    const float frame_inset = 1.5f;

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    std::string label_id  = std::to_string(idx) + id_str + std::to_string(idx);
    ImVec2      pos       = ImGui::GetCursorScreenPos();
    ImVec2      size      = ImVec2(27.f * scale, 27.f * scale);
    ImVec4      color_vec = ImGuiWrapper::to_ImVec4(color);
    ImU32       br_color  = ImGui::ColorConvertFloat4ToU32(active ? ImGuiWrapper::COL_ORCA : m_is_dark_mode ? ImVec4(.35f, .35f, .35f, 1) : ImVec4(.85f, .85f, .85f, 1));
    // Every caller labels the button with the 1 based slot number, so idx - 1 picks out the slot's fade.
    const std::vector<wxColour>* gradient = gradient_of(idx - 1);
    // The centered slot number sits at the swatch's mid height, so take its contrast from the colour
    // printed there rather than from the slot's blended color.
    bool dark_tone = gradient ? (*gradient)[gradient->size() / 2].GetLuminance() < 0.51 :
                                (0.299f * color.r() + 0.587f * color.g() + 0.114f * color.b()) < 0.51f; // matching values used by wxWidgets with clr.GetLuminance() < 0.51

    // Paint a gradient mixed filament's fade before the button and keep the button transparent, so
    // the slot number and the frame below stay on top of it. The bands cannot round their corners,
    // so the fade is inset to the frame, which masks it into the shape a plain color slot gets.
    if (gradient) {
        ImGuiWrapper::draw_gradient_ramp(draw_list, {pos.x + frame_inset * scale, pos.y + frame_inset * scale},
                                         {pos.x + size.x - frame_inset * scale, pos.y + size.y - frame_inset * scale}, *gradient);
        color_vec.w = 0.f; // let the fade show through
    }

    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding  , 7.f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding   , ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text         , dark_tone ? ImVec4(1,1,1,1) : ImVec4(0,0,0,1));
    ImGui::PushStyleColor(ImGuiCol_Button       , color_vec);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color_vec);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive , color_vec);
    bool clicked = ImGui::Button(label_id.c_str(), size);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);

    auto drawBorder = [&](float d, float r, float t, ImU32 col) {
        draw_list->AddRect({pos.x + d * scale, pos.y + d * scale}, {pos.x + size.x - d * scale , pos.y + size.y - d * scale}, col, r * scale, 0, t * scale);
    };
    drawBorder(frame_inset, 3.f, 4.f, ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg)));
    if(active)
        drawBorder(.5f, 4.f , 2.f, br_color);
    else
        drawBorder(3.f, 2.5f, 1.f, br_color);

    if (color != map_color){ // show mapped color as bubble if mapped
        ImVec2 center = {pos.x + size.x - 3.f * scale, pos.y + 3.f * scale};
        draw_list->AddCircleFilled(center, 6.f * scale, br_color, 16); // outer border for better visibility
        draw_list->AddCircleFilled(center, 5.f * scale, ImGuiWrapper::to_ImU32(map_color), 16);
    }

    return clicked;
};

void GLGizmoMmuSegmentation::on_render_input_window(float x, float y, float bottom_limit)
{
    if (!m_c->selection_info()->model_object()) return;

    float  scale       = m_parent.get_scale();
    #ifdef WIN32
        int dpi = get_dpi_for_window(wxGetApp().GetTopWindow());
        scale *= (float) dpi / (float) DPI_DEFAULT;
    #endif // WIN32

    const float approx_height = m_imgui->scaled(22.0f);
    y = std::min(y, bottom_limit - approx_height);
    GizmoImguiSetNextWIndowPos(x, y, ImGuiCond_Always);

    wchar_t old_tool = m_current_tool;

    // BBS
    ImGuiWrapper::push_toolbar_style(m_parent.get_scale());
    float f_scale = m_parent.get_gizmos_manager().get_layout_scale();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 4.0f * f_scale));

    if (m_parent.get_canvas_type() != GLCanvas3D::ECanvasType::CanvasAssembleView) {
        const float notices = wxGetApp().plater()->get_notification_manager()->visible_stack_height();
        if (notices > 0.f)
            bottom_limit = std::min(bottom_limit, float(m_parent.get_canvas_size().get_height()) - notices - m_imgui->scaled(.5f));
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.f, 0.f), ImVec2(FLT_MAX, std::max(120.f, bottom_limit - y)));
    GizmoImguiBegin(get_name(), ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar);

    // First calculate width of all the texts that are could possibly be shown. We will decide set the dialog width based on that:
    const float space_size = m_imgui->get_style_scaling() * 8;
    const float cursor_slider_left = m_imgui->calc_text_size(m_desc.at("cursor_size")).x + m_imgui->scaled(1.5f);
    const float smart_fill_slider_left = std::max(m_imgui->calc_text_size(m_desc.at("smart_fill_angle")).x, m_imgui->calc_text_size(m_desc.at("planar_fill_offset")).x) + m_imgui->scaled(1.5f);
    const float gap_area_slider_left = m_imgui->calc_text_size(m_desc.at("gap_area")).x + m_imgui->scaled(1.5f) + space_size;
    const float height_range_slider_left = m_imgui->calc_text_size(m_desc.at("height_range")).x + m_imgui->scaled(2.f);

    const float filter_btn_width = m_imgui->calc_text_size(m_desc.at("perform")).x + m_imgui->scaled(1.f);
    const float remap_btn_width = m_imgui->calc_text_size(m_desc.at("perform_remap")).x + m_imgui->scaled(1.f);
    const float buttons_width = filter_btn_width + remap_btn_width + m_imgui->scaled(2.f);
    const float minimal_slider_width = m_imgui->scaled(4.f);
    const float color_button_width = m_imgui->calc_text_size(std::string_view{""}).x + m_imgui->scaled(1.75f);

    float caption_max = 0.f;
    float total_text_max = 0.f;
    for (const auto &t : std::array<std::string, 5>{"paint", "erase", "cursor_size", "smart_fill_angle", "height_range"}) {
        caption_max = std::max(caption_max, m_imgui->calc_text_size(m_desc[t + "_caption"]).x);
        total_text_max = std::max(total_text_max, m_imgui->calc_text_size(m_desc[t]).x);
    }
    total_text_max += caption_max + m_imgui->scaled(1.f);
    caption_max += m_imgui->scaled(1.f);

    const float sliders_left_width = std::max(smart_fill_slider_left,
                                         std::max(cursor_slider_left, std::max(gap_area_slider_left, height_range_slider_left))) + space_size;
    const float slider_icon_width = m_imgui->get_slider_icon_size().x;
    float window_width = minimal_slider_width + sliders_left_width + slider_icon_width;
    const int max_filament_items_per_line = 8;
    const float empty_button_width = m_imgui->calc_button_size("").x;
    const float filament_item_width = empty_button_width + m_imgui->scaled(1.5f);

    window_width = std::max(window_width, total_text_max);
    window_width = std::max(window_width, buttons_width);
    window_width = std::max(window_width, max_filament_items_per_line * filament_item_width + +m_imgui->scaled(0.5f));

    const float sliders_width = m_imgui->scaled(7.0f);
    const float drag_left_width = ImGui::GetStyle().WindowPadding.x + sliders_width - space_size;

    const float max_tooltip_width = ImGui::GetFontSize() * 20.0f;


    m_imgui->text(m_desc.at("filaments"));
    ImGui::SameLine();
    GLGizmoUtils::begin_right_aligned_buttons({_L("Done")});
    const bool done = m_imgui->button(_L("Done"));

    size_t n_extruder_colors = std::min((size_t)EnforcerBlockerType::ExtruderMax, m_extruders_colors.size());
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(7.f * scale, 7.f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, 0); // removes extra space on tree node indentation
    const auto palette = paint_palette(n_extruder_colors);
    palette.ensure_selection(m_selected_extruder_idx);
    int visible_index = 0;
    for (int extruder_idx = 0; extruder_idx < n_extruder_colors; extruder_idx++) {
        if (!palette.allows(extruder_idx)) continue;
        const int column = visible_index++ % max_filament_items_per_line;

        if (column != 0)
            ImGui::SameLine();

        if (draw_color_button(
            extruder_idx + 1,                        // idx
            "###extruder_color_",                    // button_id
            m_extruders_colors[extruder_idx],        // color
            m_extruders_colors[extruder_idx],        // mapped_color (not used in here)
            m_selected_extruder_idx == extruder_idx, // is_active
            scale
        )){
            m_selected_extruder_idx = extruder_idx;
        }

        if (extruder_idx < int(GLGizmoMmuSegmentation::EXTRUDERS_LIMIT) && ImGui::IsItemHovered()) m_imgui->tooltip(wxString::Format(_L("Shortcut Key %d"), extruder_idx + 1), max_tooltip_width);
    }
    if (palette.reserved > 0)
        m_imgui->text(wxString::Format(_L("Slot %d reserved for soluble fill"), palette.reserved));
    ImGui::Separator();
    render_region_controls();
    m_imgui->text(_L("Color painting"));
    // ORCA: Remap filaments section (Border only, Title in border). 
    // Styled as a panel for visual grouping.
    const bool remap_open = ImGui::TreeNodeEx(m_desc.at("perform_remap").c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding);
    region_help(_L("Replace existing filament assignments in the editable geometry. The brush filament is selected in the palette above."));
    // Discard a pending mapping if the soluble binding changed while the painter was open.
    if (palette.reserved > 0)
        for (size_t i = 0; i < m_extruder_remap.size(); ++i)
            if (!palette.allows_remap(i, m_extruder_remap[i])) m_extruder_remap[i] = i;
    if (remap_open) {
        render_filament_remap_ui(window_width, max_tooltip_width, scale);

        bool has_mapping = false;
        for (size_t i = 0; i < m_extruder_remap.size(); ++i){
            if(m_extruder_remap[i] != i){
                has_mapping = true;
                break;
            }
        }

        ImGui::Dummy(ImVec2(0,0));

        // ORCA: Add Remap and Cancel buttons (outside the panel)
        m_imgui->disabled_begin(!has_mapping || (m_region_enabled && m_automatic && !m_visible_ready)); // disable when no mapping
        if (m_imgui->button(m_desc.at("remap")) && refresh_visible_region(true)) {
            this->remap_filament_assignments();
            // Reset mapping to identity after apply
            for (size_t i = 0; i < m_extruder_remap.size(); ++i) m_extruder_remap[i] = i;
        }
        m_imgui->disabled_end(/*m_is_unknown_font*/);

        if (has_mapping){  // show only when it has mapping
            ImGui::SameLine();
            if (m_imgui->button(m_desc.at("remap_reset"))) {
                // Reset mapping to identity
                for (size_t i = 0; i < m_extruder_remap.size(); ++i) m_extruder_remap[i] = i;
            }
        }

        //ImGui::Dummy(ImVec2(0.0f, 3.f * scale));
        ImGui::TreePop();
    }
    ImGui::PopStyleVar(2); // IndentSpacing ItemSpacing

    ImGui::Dummy(ImVec2(0.0f, ImGui::GetFontSize() * 0.1));

    m_imgui->text(m_desc.at("tool_type"));

    std::array<wchar_t, 6> tool_ids;
    tool_ids = { ImGui::CircleButtonIcon, ImGui::SphereButtonIcon, ImGui::TriangleButtonIcon, ImGui::HeightRangeIcon, ImGui::FillButtonIcon, ImGui::GapFillIcon };
    std::array<wchar_t, 6> icons;
    if (m_is_dark_mode)
        icons = { ImGui::CircleButtonDarkIcon, ImGui::SphereButtonDarkIcon, ImGui::TriangleButtonDarkIcon, ImGui::HeightRangeDarkIcon, ImGui::FillButtonDarkIcon, ImGui::GapFillDarkIcon };
    else
        icons = { ImGui::CircleButtonIcon, ImGui::SphereButtonIcon, ImGui::TriangleButtonIcon, ImGui::HeightRangeIcon, ImGui::FillButtonIcon, ImGui::GapFillIcon };
    // English, as the tools are named for automation; the tooltips translate them.
    std::array<const char*, 6> tool_names = { L("Circle"), L("Sphere"), L("Triangle"), L("Height Range"), L("Fill"), L("Gap Fill") };
    for (int i = 0; i < tool_ids.size(); i++) {
        //std::string  str_label = std::string("");
        //std::wstring btn_name  = icons[i] + boost::nowide::widen(str_label);

        if (i != 0) ImGui::SameLine((empty_button_width + m_imgui->scaled(1.75f)) * i + m_imgui->scaled(1.5f));

        bool is_active = m_current_tool == tool_ids[i];
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding  , 3.f * scale);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding   , ImVec2(4.f * scale, 4.f * scale));
        ImGui::PushStyleColor(ImGuiCol_Text         , ImVec4(1,1,1,1)); // ORCA Fixes icon rendered without colors while using Light theme
        ImGui::PushStyleColor(ImGuiCol_Button       , is_active ? ImVec4(0.f, .59f, .53f, .25f) : ImVec4(0,0,0,0));         // ORCA
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, is_active ? ImVec4(0.f, .59f, .53f, .25f) : ImVec4(.6f,.6f,.6f,.2f)); // ORCA
        ImGui::PushStyleColor(ImGuiCol_ButtonActive , is_active ? ImVec4(0.f, .59f, .53f, .30f) : ImVec4(0,0,0,0));         // ORCA
        ImGui::PushStyleColor(ImGuiCol_Border       , is_active ? ImGuiWrapper::COL_ORCA        : ImVec4(0,0,0,0));         // ORCA
        ImGui::PushStyleColor(ImGuiCol_BorderActive , is_active ? ImGuiWrapper::COL_ORCA        : ImVec4(0,0,0,0));         // ORCA matched color for fixing flicker on click
        bool btn_clicked = m_imgui->glyph_button(icons[i], ImVec2(16.f  * scale, 16.f  * scale), tool_names[i]); // ORCA glyph_button for fixing unequal paddings
        ImGui::PopStyleColor(6);
        ImGui::PopStyleVar(3);

        if (btn_clicked && m_current_tool != tool_ids[i]) {
            m_current_tool = tool_ids[i];
            for (auto &triangle_selector : m_triangle_selectors) {
                triangle_selector->seed_fill_unselect_all_triangles();
                triangle_selector->request_update_render_data();
            }
        }

        if (ImGui::IsItemHovered()) {
            m_imgui->tooltip(_(tool_names[i]), max_tooltip_width);
        }
    }

    ImGui::Dummy(ImVec2(0.0f, ImGui::GetFontSize() * 0.1));

    if (m_current_tool != old_tool)
        this->tool_changed(old_tool, m_current_tool);

    if (m_current_tool == ImGui::CircleButtonIcon || m_current_tool == ImGui::SphereButtonIcon) {
        if (m_current_tool == ImGui::CircleButtonIcon)
            m_cursor_type = TriangleSelector::CursorType::CIRCLE;
        else
             m_cursor_type = TriangleSelector::CursorType::SPHERE;
        m_tool_type = ToolType::BRUSH;

        ImGui::AlignTextToFramePadding();
        m_imgui->text(m_desc.at("cursor_size"));
        ImGui::SameLine(sliders_left_width);
        ImGui::PushItemWidth(sliders_width);
        m_imgui->bbl_slider_float_style("##cursor_radius", &m_cursor_radius, CursorRadiusMin, CursorRadiusMax, "%.2f", 1.0f, true);
        ImGui::SameLine(drag_left_width + sliders_left_width);
        ImGui::PushItemWidth(1.5 * slider_icon_width);
        ImGui::BBLDragFloat("##cursor_radius_input", &m_cursor_radius, 0.05f, 0.0f, 0.0f, "%.2f");

        render_ortho_switch(scale);
    } 
    else if (m_current_tool == ImGui::TriangleButtonIcon) {
        m_cursor_type = TriangleSelector::CursorType::POINTER;
        m_tool_type   = ToolType::BRUSH;

        render_ortho_switch(scale);
    } 
    else if (m_current_tool == ImGui::FillButtonIcon) {
        m_cursor_type = TriangleSelector::CursorType::POINTER;
        m_tool_type = ToolType::BUCKET_FILL;

        render_fill_mode_switch(scale, true);
        if (m_fill_mode == FillMode::Smart) {
            ImGui::AlignTextToFramePadding();
            m_imgui->text(m_desc["smart_fill_angle"]);
            std::string format_str = std::string("%.f") + I18N::translate_utf8("°", "Face angle threshold,"
                                                                                    "placed after the number with no whitespace in between.");
            ImGui::SameLine(sliders_left_width);
            ImGui::PushItemWidth(sliders_width);
            if (m_imgui->bbl_slider_float_style("##smart_fill_angle", &m_smart_fill_angle, SmartFillAngleMin, SmartFillAngleMax, format_str.data(), 1.0f, true))
                for (auto &triangle_selector : m_triangle_selectors) {
                    triangle_selector->seed_fill_unselect_all_triangles();
                    triangle_selector->request_update_render_data();
                }
            ImGui::SameLine(drag_left_width + sliders_left_width);
            ImGui::PushItemWidth(1.5 * slider_icon_width);
            ImGui::BBLDragFloat("##smart_fill_angle_input", &m_smart_fill_angle, 0.05f, 0.0f, 0.0f, "%.2f");
        } else if (m_fill_mode == FillMode::Planar) {
            render_planar_fill_options(m_desc["planar_fill_offset"], sliders_left_width, drag_left_width, sliders_width, slider_icon_width);
        }
    } 
    else if (m_current_tool == ImGui::HeightRangeIcon) {
        m_tool_type   = ToolType::BRUSH;
        m_cursor_type = TriangleSelector::CursorType::HEIGHT_RANGE;
        ImGui::AlignTextToFramePadding();
        m_imgui->text(m_desc["height_range"] + ":");
        ImGui::SameLine(sliders_left_width);
        ImGui::PushItemWidth(sliders_width);
        std::string format_str = std::string("%.2f") + I18N::translate_utf8("mm", "Height range," "Facet in [cursor z, cursor z + height] will be selected.");
        m_imgui->bbl_slider_float_style("##cursor_height", &m_cursor_height, CursorHeightMin, CursorHeightMax, format_str.data(), 1.0f, true);
        ImGui::SameLine(drag_left_width + sliders_left_width);
        ImGui::PushItemWidth(1.5 * slider_icon_width);
        ImGui::BBLDragFloat("##cursor_height_input", &m_cursor_height, 0.05f, 0.0f, 0.0f, "%.2f");
    }
    else if (m_current_tool == ImGui::GapFillIcon) {
        m_tool_type = ToolType::GAP_FILL;
        m_cursor_type = TriangleSelector::CursorType::POINTER;
        ImGui::AlignTextToFramePadding();
        m_imgui->text(m_desc["gap_area"] + ":");
        ImGui::SameLine(sliders_left_width);
        ImGui::PushItemWidth(sliders_width);
        std::string format_str = std::string("%.2f") + I18N::translate_utf8("", "Triangle patch area threshold,""triangle patch will be merged to neighbor if its area is less than threshold");
        m_imgui->bbl_slider_float_style("##gap_area", &TriangleSelectorPatch::gap_area, TriangleSelectorPatch::GapAreaMin, TriangleSelectorPatch::GapAreaMax, format_str.data(), 1.0f, true);
        ImGui::SameLine(drag_left_width + sliders_left_width);
        ImGui::PushItemWidth(1.5 * slider_icon_width);
        ImGui::BBLDragFloat("##gap_area_input", &TriangleSelectorPatch::gap_area, 0.05f, 0.0f, 0.0f, "%.2f");

        // Apply Gap fill button
        m_imgui->disabled_begin(m_region_enabled && m_automatic && !m_visible_ready);
        if (m_imgui->button(m_desc.at("perform")) && refresh_visible_region(true)) {
            std::optional<wxBusyInfo> working;
            if (m_total_faces >= 100000)
                working.emplace(_L("Applying gap fill…"), m_parent.get_wxglcanvas());
            Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Gap fill", UndoRedo::SnapshotType::GizmoAction);

            for (int i = 0; i < m_triangle_selectors.size(); i++) {
                TriangleSelectorPatch* ts_mm = dynamic_cast<TriangleSelectorPatch*>(m_triangle_selectors[i].get());
                if (size_t(i) < m_volumes_extruder_idxs.size())
                    ts_mm->set_gap_reservation(SupportEngineering::reserved_paint_slot(), std::max(1, m_volumes_extruder_idxs[i]));
                ts_mm->update_selector_triangles();
                ts_mm->request_update_render_data(true);
            }
            update_model_object();
            m_parent.set_as_dirty();
        }
        m_imgui->disabled_end();
    }

    ImGui::Separator();

    render_tooltip_button(x, y);

    ImGui::SameLine();
    m_imgui->disabled_begin(!m_c->selection_info()->model_object()->is_mm_painted() || (m_region_enabled && m_automatic && !m_visible_ready));
    if (m_imgui->button(m_desc.at("remove_all")) && refresh_visible_region(true)) {
        Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Reset selection", UndoRedo::SnapshotType::GizmoAction);
        ModelObject *        mo  = m_c->selection_info()->model_object();
        int                  idx = -1;
        for (ModelVolume *mv : mo->volumes)
            if (mv->is_model_part()) {
                ++idx;
                m_triangle_selectors[idx]->erase_paint();
                m_triangle_selectors[idx]->request_update_render_data(true);
            }

        update_model_object();
        m_parent.set_as_dirty();
    }
    m_imgui->disabled_end();

    ImGui::PopStyleVar(1); // ImGuiStyleVar_FramePadding
    GizmoImguiEnd();

    // BBS
    ImGuiWrapper::pop_toolbar_style();
    if (done)
        m_parent.reset_all_gizmos();
}


void GLGizmoMmuSegmentation::update_model_object()
{
    const auto start = std::chrono::steady_clock::now();
    bool updated = false;
    bool paint_badge_changed = false;
    ModelObject* mo = m_c->selection_info()->model_object();
    bool stale = false;
    int idx = -1;
    for (ModelVolume* mv : mo->volumes) {
        if (! mv->is_model_part())
            continue;
        ++idx;
        auto &selector = *m_triangle_selectors[idx];
        if (selector.model_paint_changed()) {
            auto &annotation = mv->mmu_segmentation_facets;
            if (selector.annotation_revision() != annotation.timestamp()) {
                stale = true;
                continue;
            }
            PaintTrace trace("annotation_encode");
            const bool was_empty = annotation.empty();
            if (annotation.set_paint_pages(selector)) {
                updated = true;
                paint_badge_changed |= was_empty != annotation.empty();
            }
            selector.acknowledge_model_paint(annotation.timestamp());
            m_selector_sources[idx].paint = annotation.paint_revision();
        }
    }

    if (updated) {
        const ModelObjectPtrs &mos = wxGetApp().model().objects;
        size_t obj_idx = std::find(mos.begin(), mos.end(), mo) - mos.begin();
        PaintTrace trace("object_list_update");
        if (paint_badge_changed)
            wxGetApp().obj_list()->update_info_items(obj_idx);
        trace.next("plate_update");
        wxGetApp().plater()->get_partplate_list().invalidate_painted_object(int(obj_idx), mo->instances.size());
        trace.next("notify_backend");
        // The plate is already invalid and the model contains the committed
        // stroke. A large object's Print::apply would block input after a
        // half-second pause. Closing the painter posts FORCE_UPDATE, which
        // schedules the normal print update for the final revision.
        if (!defer_paint_validation())
            m_parent.post_event(SimpleEvent(EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS));

        // ORCA: Refresh cache
        this->update_used_filaments();
    }
    if (stale) update_from_model_object(false);
    m_publish_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void GLGizmoMmuSegmentation::apply_region()
{
    commit_brush_drag(true);
    invalidate_paint_hit();
    m_seed_fill_last_mesh_id = -1;
    const auto *object = m_c->selection_info()->model_object();
    size_t idx = 0;
    m_selected_faces = m_total_faces = 0;
    Region &active = m_automatic ? m_visible_region : m_region;
    const bool empty_region = std::none_of(active.begin(), active.end(), [](const auto &entry) {
        return entry.second.faces && entry.second.faces->any();
    });
    if (!object)
        return;
    for (const auto *volume : object->volumes) {
        if (!volume->is_model_part())
            continue;
        if (idx >= m_triangle_selectors.size())
            break;
        auto &selector = *m_triangle_selectors[idx++];
        m_total_faces += volume->mesh().its.indices.size();
        std::shared_ptr<const TriangleSelector::FacetMask> faces;
        if (m_region_enabled) {
            auto &entry = active[volume->id()];
            if (!entry.faces || entry.mesh.lock() != volume->mesh_ptr()) {
                entry = {volume->mesh_ptr(), std::make_shared<TriangleSelector::FacetMask>(volume->mesh().its.indices.size())};
            }
            faces = entry.faces;
            m_selected_faces += faces->count();
        }
        const bool reveal = !m_region_enabled || m_automatic || (m_selecting && !m_moving_window) || m_reveal_region || empty_region;
        const auto outside = reveal ? TriangleSelectorGUI::OutsideRegion::Lock : m_outside;
        if (faces.get() == selector.paint_region() && outside == selector.outside_region)
            continue;
        selector.set_paint_region(std::move(faces));
        selector.outside_region = outside;
        selector.request_update_render_data(true);
    }
    m_parent.request_extra_frame();
    m_parent.set_as_dirty();
}

void GLGizmoMmuSegmentation::queue_brush_drag(const Vec2d &end, bool erase)
{
    struct Surface {
        std::shared_ptr<const MeshRaycaster> tree;
        Transform3d transform;
        std::shared_ptr<const TriangleSelector::FacetMask> region;
        bool hide;
    };
    struct Ray { Vec3d origin, direction; };

    const auto &camera = paint_camera();
    const auto &trees = m_c->raycaster()->shared_raycasters();
    const auto transforms = mesh_trafo_matrices();
    if (trees.size() != transforms.size() || trees.size() != m_triangle_selectors.size())
        return;
    std::vector<Surface> surfaces;
    std::vector<TriangleSelector::ClippingPlane> clips;
    for (size_t i = 0; i < trees.size(); ++i) {
        auto &selector = *m_triangle_selectors[i];
        surfaces.push_back({trees[i], transforms[i], selector.shared_paint_region(),
                            selector.outside_region == TriangleSelectorGUI::OutsideRegion::Hide});
        clips.push_back(get_clipping_plane_in_volume_coordinates(transforms[i]));
    }
    std::optional<ClippingPlane> clip;
    if (const auto *plane = m_c->object_clipper()->get_clipping_plane())
        clip = *plane;
    const double z_shift = m_c->object_clipper()->get_position() == 0. ? 0. : m_c->selection_info()->get_sla_shift();
    const bool sinking = m_parent.get_canvas_type() != GLCanvas3D::CanvasAssembleView;
    const Vec3d eye = camera.get_position();
    const auto state = erase ? EnforcerBlockerType::NONE : get_left_button_state_type();
    if (!m_stroke_cancel) m_stroke_cancel = std::make_shared<std::atomic_bool>(false);
    const Vec2d start = *m_stroke_last;
    const int samples = std::max(1, int(std::ceil((end - start).norm())));
    constexpr int batch_size = 128;
    for (int first = 0; first < samples; first += batch_size) {
        // At most two outstanding batches. Apply the older work on saturation
        // so even a fast direction change keeps every sampled segment.
        if (m_stroke_work.size() >= 2)
            commit_brush_drag(true, true);
        std::vector<Ray> rays;
        int last = std::min(first + batch_size, samples);
        rays.reserve(last - first + 1);
        for (int i = first; i <= last; ++i) {
            Ray ray;
            CameraUtils::ray_from_screen_pos(camera, start + (end - start) * (double(i) / samples), ray.origin, ray.direction);
            rays.push_back(ray);
        }
        auto intersect = [surfaces, rays = std::move(rays), clip, z_shift, eye, sinking, cancel = m_stroke_cancel] {
            PaintTrace trace("stroke_intersections");
            std::vector<StrokeHit> hits;
            hits.reserve(rays.size());
            for (const auto &ray : rays) {
                if (cancel->load(std::memory_order_relaxed)) break;
                StrokeHit nearest;
                double distance = std::numeric_limits<double>::infinity();
                for (size_t i = 0; i < surfaces.size(); ++i) {
                    const auto &surface = surfaces[i];
                    Vec3f local, normal;
                    size_t facet = 0;
                    if (!surface.tree->hit_from_world_ray(ray.origin, ray.direction, surface.transform, local, normal,
                            clip ? &*clip : nullptr, &facet, sinking, surface.region.get(), surface.hide))
                        continue;
                    const Vec3d world = surface.transform * local.cast<double>();
                    if (z_shift != 0. && clip && clip->is_point_clipped(world + Vec3d(0., 0., z_shift)))
                        continue;
                    const double d = (eye - world).squaredNorm();
                    if (d < distance) {
                        distance = d;
                        const bool editable = !surface.region || (facet < surface.region->size() && surface.region->test(facet));
                        nearest = {editable ? int(i) : -1, facet, local};
                    }
                }
                hits.push_back(nearest); // Misses split a stroke at clipped and locked surfaces.
            }
            return hits;
        };
        // Deferred execution is a valid fallback when the runtime cannot
        // create a worker. Mouse-up is a synchronization point for history.
        // A few rays take microseconds. Handing those to a worker can miss
        // the current frame. Keep longer segments asynchronous and ordered.
        const bool short_segment = last - first <= 8;
        const auto policy = short_segment ? std::launch::deferred : (std::launch::async | std::launch::deferred);
        auto result = std::async(policy, std::move(intersect));
        m_stroke_work.push_back({std::move(result), clips, state, wxGetApp().plater()->project_revision(), m_cursor_type,
                                 m_cursor_radius, m_triangle_splitting_enabled,
                                 m_paint_on_overhangs_only ? get_highlight_angle_limit_deg() : 0.f,
                                 get_tilt_up_direction(), eye, transforms});
        if (short_segment)
            commit_brush_drag(false);
    }
    if (!m_stroke_work.empty())
        m_parent.request_extra_frame();
}

void GLGizmoMmuSegmentation::commit_brush_drag(bool wait, bool only_oldest)
{
    while (!m_stroke_work.empty()) {
        auto &batch = m_stroke_work.front();
        if (!wait && batch.hits.wait_for(std::chrono::seconds(0)) == std::future_status::timeout) {
            m_parent.request_extra_frame();
            return;
        }
        PaintTrace sync("stroke_wait");
        const auto hits = batch.hits.get();
        sync.next("stroke_commit");
        if (PaintTrace::enabled())
            BOOST_LOG_TRIVIAL(info) << "paint_batch depth=" << m_stroke_work.size() << " rays=" << hits.size() << " blocking=" << wait;
        if (batch.revision == wxGetApp().plater()->project_revision() && is_painting()) {
            PaintTrace trace("stroke_apply");
            size_t candidates = 0;
            double traversal_ms = 0.;
            for (size_t i = 0; i < hits.size(); ++i) {
                const auto &hit = hits[i];
                if (hit.volume < 0) continue;
                auto &selector = *m_triangle_selectors[hit.volume];
                const auto &clip = batch.clip[hit.volume];
                if (batch.cursor == TriangleSelector::CursorType::POINTER) {
                    selector.bucket_fill_select_triangles(hit.point, int(hit.facet), clip, -1.f, false, true);
                    selector.seed_fill_apply_on_triangles(batch.state);
                } else {
                    const auto &transform = batch.transforms[hit.volume];
                    const Vec3f eye = (transform.inverse() * batch.eye).cast<float>();
                    // Consecutive samples on a single original facet lie on the
                    // same plane. A swept cursor covers the entire segment.
                    size_t end = i;
                    while (end + 1 < hits.size() && hits[end + 1].volume == hit.volume &&
                           hits[end + 1].facet == hit.facet) ++end;
                    std::unique_ptr<TriangleSelector::Cursor> cursor;
                    if (end == i && end + 1 < hits.size() && hits[end + 1].volume == hit.volume)
                        ++end;
                    if (end == i)
                        cursor = TriangleSelector::SinglePointCursor::cursor_factory(hit.point, eye, batch.radius, batch.cursor, transform, clip);
                    else
                        cursor = TriangleSelector::DoublePointCursor::cursor_factory(hit.point, hits[end].point, eye, batch.radius, batch.cursor, transform, clip);
                    auto linear = transform;
                    linear.translation().setZero();
                    selector.select_patch(int(hit.facet), std::move(cursor), batch.state, linear, batch.split, batch.overhang_angle, batch.tilt);
                    if (PaintTrace::enabled()) {
                        candidates += selector.traversal_stats().candidates;
                        traversal_ms += selector.traversal_stats().ms;
                    }
                    if (end > i) i = end - 1;
                }
                selector.request_update_render_data(true);
            }
            if (PaintTrace::enabled())
                BOOST_LOG_TRIVIAL(info) << "paint_traversal candidates=" << candidates << " traversal_ms=" << traversal_ms;
            m_seed_fill_last_mesh_id = -1;
            m_parent.set_as_dirty();
        }
        m_stroke_work.pop_front();
        if (only_oldest) return;
    }
}

void GLGizmoMmuSegmentation::cancel_brush_drag()
{
    cancel_open_stroke();
    if (m_stroke_cancel) m_stroke_cancel->store(true, std::memory_order_relaxed);
    m_stroke_work.clear();
    m_stroke_cancel.reset();
    m_stroke_last.reset();
}

bool GLGizmoMmuSegmentation::on_mouse(const wxMouseEvent &event)
{
    // Dragging in gizmo_event carries no mouse button. Only a left drag belongs
    // to the color painter; let the canvas use the configured navigation binding.
    if (event.Dragging() && !event.LeftIsDown())
        return false;
    if (event.RightDown() && !event.LeftIsDown())
        return false;
    if (event.RightUp() && !m_parent.is_mouse_dragging()) {
        if (m_selecting && !event.CmdDown())
            gizmo_event(SLAGizmoEventType::RightDown, Vec2d(event.GetX(), event.GetY()), false, false, false);
        return true;
    }
#ifdef __WXGTK__
    // GTK can coalesce every motion of a short stroke. Complete its final
    // segment on a real button release, never on a synthetic end caused by
    // navigation or by returning to the canvas after losing the release.
    if (event.LeftUp() && !event.CmdDown() && !m_parent.is_mouse_dragging() && !m_selecting &&
        is_painting() && m_stroke_last && m_tool_type == ToolType::BRUSH) {
        const Vec2d end(event.GetX(), event.GetY());
        if (end != *m_stroke_last)
            gizmo_event(SLAGizmoEventType::Dragging, end, event.ShiftDown(), event.AltDown(), false);
    }
#endif
    return GLGizmoPainterBase::on_mouse(event);
}

bool GLGizmoMmuSegmentation::gizmo_event(SLAGizmoEventType action, const Vec2d &mouse, bool shift, bool alt, bool control)
{
    // Check again at press, including replayed regional input and a
    // restored undo selection. Empty palettes still allow erase and navigation.
    if (!m_selecting && !shift && (action == SLAGizmoEventType::LeftDown ||
                                  (action == SLAGizmoEventType::Dragging && is_painting()))) {
        const ModelPaintPalette palette{std::min(m_extruders_colors.size(), size_t(EnforcerBlockerType::ExtruderMax)),
                                        SupportEngineering::reserved_paint_slot()};
        if (!palette.ensure_selection(m_selected_extruder_idx)) return false;
    }
    // The region tools use pointer gestures. Preserve the normal wheel bindings
    // (zoom and modifier-assisted brush adjustments) even while a tool is armed.
    if (action == SLAGizmoEventType::MouseWheelUp || action == SLAGizmoEventType::MouseWheelDown)
        return GLGizmoPainterBase::gizmo_event(action, mouse, shift, alt, control);
    // Zoom and layout may change between the last render and a native
    // press. Project the input with the new dimensions immediately, without
    // changing the GL camera or waiting for a frame. Keep its depth limits.
    const Camera *previous = m_replay_camera;
    std::optional<Camera> projected;
    ScopeGuard restore_camera([this, previous] { m_replay_camera = previous; });
    if (!previous && m_region_enabled && m_automatic &&
        (action == SLAGizmoEventType::LeftDown || action == SLAGizmoEventType::Dragging)) {
        const auto &camera = paint_camera();
        const auto &vp = camera.get_viewport();
        const auto canvas = m_parent.get_canvas_size();
        const int width = canvas.get_width(), height = canvas.get_height();
        const auto &projection = camera.get_projection_matrix().matrix();
        const bool perspective = camera.get_type() == Camera::EType::Perspective;
        const double projected_zoom = projection(0, 0) * .5 * width * camera.get_gui_scale();
        if (width >= 10 && height >= 10 && camera.get_near_z() > 0. && camera.get_far_z() > camera.get_near_z() &&
            (vp[2] != width || vp[3] != height || perspective != (projection(3, 2) == -1.) ||
             std::abs(projected_zoom - camera.get_zoom()) > 1e-10 * camera.get_zoom())) {
            PaintTrace corrected("viewport_input_projection");
            projected.emplace(camera);
            projected->set_viewport(0, 0, width, height);
            const double scale = perspective ? camera.get_near_z() / projected->get_distance() : 1.;
            const double w = .5 * width * camera.get_inv_zoom() * scale;
            const double h = .5 * height * camera.get_inv_zoom() * scale;
            projected->apply_projection(-w, w, -h, h, camera.get_near_z(), camera.get_far_z());
            m_replay_camera = &*projected;
        }
    }
    if (!m_selecting && action == SLAGizmoEventType::LeftDown) {
        m_stroke_last.reset();
        if (!press_hits_visible_surface(mouse))
            return false;
    }
    if (!previous && m_region_enabled && m_automatic && !is_painting()) {
        if (defer_viewport_input(action, mouse, shift, alt, control))
            return true;
        if (action == SLAGizmoEventType::Moving && !refresh_visible_region(false))
            return false;
    }
    if (!m_selecting) {
        if (action == SLAGizmoEventType::LeftDown) m_stroke_last = mouse;
        if (action == SLAGizmoEventType::Moving && !is_painting())
            m_stroke_last.reset();
        // A press on visible locked geometry can enter the editable region later.
        // A drag that began in empty space stays with the camera until release.
        const bool regional_press = m_region_enabled && m_stroke_last &&
            (action == SLAGizmoEventType::LeftDown || action == SLAGizmoEventType::Dragging);
        if (regional_press && m_selected_faces == 0)
            return true;
        if (regional_press && action == SLAGizmoEventType::Dragging && !is_painting())
            action = SLAGizmoEventType::LeftDown;
        if (action == SLAGizmoEventType::Dragging && is_painting() && m_stroke_last &&
            m_total_faces >= 100000 && m_tool_type == ToolType::BRUSH &&
            m_c->raycaster()->shared_raycasters().size() == m_triangle_selectors.size() &&
            (m_cursor_type == TriangleSelector::CursorType::POINTER || m_cursor_type == TriangleSelector::CursorType::SPHERE ||
             m_cursor_type == TriangleSelector::CursorType::CIRCLE)) {
            queue_brush_drag(mouse, shift);
            m_stroke_last = mouse;
            return true;
        }
        commit_brush_drag(true);
        if (action == SLAGizmoEventType::LeftUp || action == SLAGizmoEventType::RightUp) {
            m_stroke_last.reset();
            if (is_painting() && std::none_of(m_triangle_selectors.begin(), m_triangle_selectors.end(),
                    [](const auto &selector) { return selector->model_paint_changed(); })) {
                cancel_open_stroke();
                return true;
            }
        } else if (action == SLAGizmoEventType::Dragging && m_stroke_last)
            m_stroke_last = mouse;
        PaintTrace input(action == SLAGizmoEventType::LeftUp ? "paint_release" : action == SLAGizmoEventType::LeftDown ? "paint_down" : action == SLAGizmoEventType::Dragging ? "paint_drag" : "paint_hover");
        return GLGizmoPainterBase::gizmo_event(action, mouse, shift, alt, control) || regional_press;
    }
    const bool path_tool = m_region_tool == RegionTool::Lasso || m_region_tool == RegionTool::Brush;
    if (action == SLAGizmoEventType::RightDown) {
        m_rectangle.stop_dragging();
        m_selection_path.clear();
        m_selecting = m_moving_window = false;
        apply_region();
    } else if (action == SLAGizmoEventType::LeftDown) {
        if (m_moving_window && m_screen_region) {
            const auto &bounds = m_screen_region->bounds;
            const double grip = 9. * m_parent.get_scale();
            if ((mouse.array() < bounds.min().array() - grip).any() || (mouse.array() > bounds.max().array() + grip).any()) return true;
            m_drag_origin = mouse;
            for (int i = 0; i < 2; ++i)
                m_resize_edges[i] = std::abs(mouse[i] - bounds.min()[i]) <= grip ? -1 :
                                    std::abs(mouse[i] - bounds.max()[i]) <= grip ? 1 : 0;
            m_rectangle.start_dragging(bounds.min(), GLSelectionRectangle::Select);
            m_rectangle.dragging(bounds.max());
        } else if (m_region_tool == RegionTool::Box) {
            m_drag_origin = mouse;
            m_box_drag_start = m_box_center;
            m_rectangle.start_dragging(mouse, GLSelectionRectangle::Select);
        } else if (m_region_tool == RegionTool::Connected || m_region_tool == RegionTool::Rectangle || path_tool) {
            m_rectangle.start_dragging(mouse, m_region_op == RegionOp::Subtract ? GLSelectionRectangle::Deselect : GLSelectionRectangle::Select);
            m_selection_path.assign(1, mouse);
        }
    } else if (m_rectangle.is_dragging() && (action == SLAGizmoEventType::Dragging || action == SLAGizmoEventType::LeftUp)) {
        if (m_moving_window && m_screen_region) {
            Vec2d lo = m_screen_region->bounds.min(), hi = m_screen_region->bounds.max();
            const Vec2d delta = mouse - m_drag_origin;
            if (m_resize_edges.isZero()) { lo += delta; hi += delta; }
            else for (int i = 0; i < 2; ++i) {
                if (m_resize_edges[i] < 0) lo[i] = std::min(lo[i] + delta[i], hi[i] - 2.);
                if (m_resize_edges[i] > 0) hi[i] = std::max(hi[i] + delta[i], lo[i] + 2.);
            }
            // start_dragging preserves the anchor of an active drag. A moving
            // window replaces both corners together on each pointer event.
            m_rectangle.stop_dragging();
            m_rectangle.start_dragging(lo, GLSelectionRectangle::Select);
            m_rectangle.dragging(hi);
        } else if (m_region_tool == RegionTool::Box) {
            const auto &cam = wxGetApp().plater()->get_camera();
            const auto &vp = cam.get_viewport();
            const Matrix4d matrix = cam.get_projection_matrix().matrix() * cam.get_view_matrix().matrix();
            Vec4d projected = matrix * m_box_drag_start.cast<double>().homogeneous();
            if (vp[2] > 0 && vp[3] > 0 && projected.w() > 0.) {
                projected.x() += 2. * projected.w() * (mouse.x()-m_drag_origin.x()) / vp[2];
                projected.y() -= 2. * projected.w() * (mouse.y()-m_drag_origin.y()) / vp[3];
                m_box_center = (matrix.inverse()*projected).hnormalized().cast<float>();
            }
        } else m_rectangle.dragging(mouse);
        if (path_tool && (mouse - m_selection_path.back()).squaredNorm() >= 1.)
            m_selection_path.push_back(mouse);
        if (action == SLAGizmoEventType::LeftUp) {
            if (!control) {
                if (m_region_tool == RegionTool::Box)
                    select_spatial_region();
                else if (m_region_tool == RegionTool::Connected)
                    select_connected(mouse);
                else if (m_region_tool != RegionTool::Lasso || m_selection_path.size() >= 3)
                    select_screen_region();
            }
            m_rectangle.stop_dragging();
            m_selection_path.clear();
            m_moving_window = false;
            if (m_selecting) {
                m_selecting = false;
                apply_region();
            }
        }
    }
    m_parent.set_as_dirty();
    return true;
}

Eigen::AlignedBox2d GLGizmoMmuSegmentation::screen_bounds() const
{
    Eigen::AlignedBox2d bounds;
    if (m_region_tool == RegionTool::Rectangle) {
        bounds.extend(Vec2d(m_rectangle.get_left(), m_rectangle.get_bottom()));
        bounds.extend(Vec2d(m_rectangle.get_right(), m_rectangle.get_top()));
    } else {
        for (const Vec2d &point : m_selection_path)
            bounds.extend(point);
        if (!bounds.isEmpty() && m_region_tool == RegionTool::Brush) {
            bounds.min().array() -= .5 * m_brush_diameter;
            bounds.max().array() += .5 * m_brush_diameter;
        }
    }
    return bounds;
}

void GLGizmoMmuSegmentation::edit_region(MaskEdit mode, const std::function<void(size_t, const ModelVolume &, FacetMask &)> &edit)
{
    const auto *object = m_c->selection_info()->model_object();
    if (!object)
        return;
    std::optional<wxBusyInfo> progress;
    if (m_total_faces >= 100000)
        progress.emplace(_L("Processing geometry selection…"), m_parent.get_wxglcanvas());
    const bool move_rectangle = mode == MaskEdit::Combine && m_moving_window && m_screen_region;
    const Region &base = move_rectangle ? m_screen_region->base : m_region;
    const auto operation = move_rectangle ? m_screen_region->operation : m_region_op;
    Region next;
    size_t idx = 0;
    for (const auto *volume : object->volumes) {
        if (!volume->is_model_part())
            continue;
        auto faces = std::make_shared<FacetMask>(volume->mesh().its.indices.size());
        const auto prev = base.find(volume->id());
        const FacetMask *old = prev != base.end() && prev->second.mesh.lock() == volume->mesh_ptr() ? prev->second.faces.get() : nullptr;
        if (mode == MaskEdit::Modify && old)
            *faces = *old;
        edit(idx++, *volume, *faces);
        if (mode == MaskEdit::Combine) {
            if (operation == RegionOp::Add && old)
                *faces |= *old;
            else if (operation == RegionOp::Subtract) {
                if (old)
                    faces->flip() &= *old;
                else
                    faces->reset();
            }
        }
        next.emplace(volume->id(), VolumeRegion{volume->mesh_ptr(), std::move(faces)});
    }
    m_screen_region.reset();
    m_reveal_region = false;
    m_previous_region = std::move(m_region);
    m_region = std::move(next);
    m_selecting = m_moving_window = false;
    m_rectangle.stop_dragging();
    apply_region();
}

void GLGizmoMmuSegmentation::select_screen_region()
{
    const auto *object = m_c->selection_info()->model_object();
    if (!object)
        return;
    const auto transforms = mesh_trafo_matrices();
    const auto casters = m_c->raycaster()->raycasters();
    if (transforms.size() != casters.size())
        return;
    const auto &camera = wxGetApp().plater()->get_camera();
    const auto &vp = camera.get_viewport();
    const Matrix4d projection = camera.get_projection_matrix().matrix() * camera.get_view_matrix().matrix();
    const Matrix4d unproject = projection.inverse();
    const auto *clip = m_c->object_clipper()->get_clipping_plane();
    const bool limit_bed = m_parent.get_canvas_type() != GLCanvas3D::CanvasAssembleView;
    std::vector<Transform3d> inverse;
    for (const auto &transform : transforms)
        inverse.emplace_back(transform.inverse());

    // Trace the segment from the near plane to the face center. All model parts
    // participate, including occluders belonging to the candidate's own volume.
    auto obscured = [&](const Vec3d &world, const Vec4d &ndc, size_t volume_idx, size_t face, const Vec3d &normal) {
        const Vec4d start4 = unproject * Vec4d(ndc.x(), ndc.y(), -1., 1.);
        const Vec3d start = start4.head<3>() / start4.w();
        for (size_t j = 0; j < casters.size(); ++j) {
            const Vec3d origin = inverse[j] * start;
            const Vec3d segment = inverse[j].linear() * (world - start);
            const double length = segment.norm();
            if (length == 0.)
                continue;
            const Vec3d dir = segment / length;
            // A face edge-on to its centroid ray has zero projected area. At
            // a silhouette, roundoff can move that ray just outside the mesh.
            // Test in volume coordinates and retain both sides of open meshes.
            if (j == volume_idx && std::abs(normal.dot(dir)) <= 1e-12 * normal.norm())
                return true;
            const auto &tree = casters[j]->get_aabb_mesh();
            const auto hit = tree.query_paint_surface(origin, dir, length - std::max(1e-6, length * 2e-7),
                [&](size_t other, const Vec3d &local) {
                    if (j == volume_idx && other == face)
                        return false;
                    const Vec3d point = transforms[j] * local;
                    return (!limit_bed || point.z() >= SINKING_Z_THRESHOLD) && (!clip || !clip->is_point_clipped(point));
                });
            if (hit.is_hit())
                return true;
        }
        return false;
    };

    if (vp[2] <= 0 || vp[3] <= 0)
        return;
    const auto start = std::chrono::steady_clock::now();
    m_rectangle_candidates = 0;
    const auto bounds = screen_bounds();
    if (bounds.isEmpty())
        return;
    const bool rectangle = m_region_tool == RegionTool::Rectangle;
    const auto *old = m_moving_window && m_screen_region ? &*m_screen_region : nullptr;
    ScreenRegion screen{bounds, projection, transforms, Vec2i32(vp[2],vp[3]), {},
                        old ? old->base : m_region, old ? old->operation : m_region_op, m_through,
                        !clip || !clip->is_active()};
    const bool same_view = old && screen.unclipped && old->unclipped && old->through == m_through &&
        old->viewport == screen.viewport && old->projection == projection && old->transforms.size() == transforms.size() &&
        std::equal(transforms.begin(), transforms.end(), old->transforms.begin(),
                   [](const auto &x, const auto &y) { return x.matrix() == y.matrix(); }) &&
        std::all_of(object->volumes.begin(), object->volumes.end(), [&](const auto *part) {
            if (!part->is_model_part()) return true;
            const auto prior = old->raw.find(part->id());
            return prior != old->raw.end() && prior->second.mesh.lock() == part->mesh_ptr();
        });
    // Non-overlapping screen bands limit both BVH traversal and visibility rays
    // to the difference of two windows. A camera or clip change invalidates reuse.
    auto difference = [](const Eigen::AlignedBox2d &area, const Eigen::AlignedBox2d &other) {
        std::vector<Eigen::AlignedBox2d> bands;
        const auto overlap = area.intersection(other);
        if (overlap.isEmpty()) { bands.push_back(area); return bands; }
        auto band = [&](Vec2d lo, Vec2d hi) { if ((hi.array() > lo.array()).all()) bands.emplace_back(lo,hi); };
        band(area.min(), {overlap.min().x(),area.max().y()});
        band({overlap.max().x(),area.min().y()}, area.max());
        band({overlap.min().x(),area.min().y()}, {overlap.max().x(),overlap.min().y()});
        band({overlap.min().x(),overlap.max().y()}, {overlap.max().x(),area.max().y()});
        return bands;
    };
    m_visibility_tests = 0;
    edit_region(MaskEdit::Combine, [&](size_t idx, const ModelVolume &volume, FacetMask &faces) {
        const auto &mesh = volume.mesh().its;
        const Matrix4d m = projection * transforms[idx].matrix();
        bool reuse = false;
        if (same_view) {
            const auto i = old->raw.find(volume.id());
            reuse = i != old->raw.end() && i->second.mesh.lock() == volume.mesh_ptr();
            if (reuse) faces = *i->second.faces;
        }
        std::vector<size_t> entering;
        auto visit = [&](const Eigen::AlignedBox2d &band, bool add) {
            const double xmin = 2.*(band.min().x()-vp[0])/vp[2]-1., xmax = 2.*(band.max().x()-vp[0])/vp[2]-1.;
            const double ymin = 2.*(vp[3]-band.max().y()-vp[1])/vp[3]-1., ymax = 2.*(vp[3]-band.min().y()-vp[1])/vp[3]-1.;
            const std::array<Vec4d,6> planes = {
                (m.row(0)-xmin*m.row(3)).transpose(), (xmax*m.row(3)-m.row(0)).transpose(),
                (m.row(1)-ymin*m.row(3)).transpose(), (ymax*m.row(3)-m.row(1)).transpose(),
                (m.row(3)+m.row(2)).transpose(), (m.row(3)-m.row(2)).transpose()};
            casters[idx]->get_aabb_mesh().visit_frustum(planes, [&](size_t i) {
                ++m_rectangle_candidates;
                const auto &f = mesh.indices[i];
                const Vec3d center = (mesh.vertices[f[0]].cast<double>() + mesh.vertices[f[1]].cast<double>() + mesh.vertices[f[2]].cast<double>())/3.;
                const Vec3d world = transforms[idx]*center;
                if ((limit_bed && world.z() < SINKING_Z_THRESHOLD) || (clip && clip->is_point_clipped(world))) return;
                Vec4d ndc = projection * world.homogeneous();
                if (ndc.w() <= 0. || std::abs(ndc.z()) > ndc.w()) return;
                ndc /= ndc.w();
                const Vec2d point(vp[0]+(1.+ndc.x())*.5*vp[2], vp[3]-vp[1]-(1.+ndc.y())*.5*vp[3]);
                if (!band.contains(point) || bounds.contains(point) != add) return;
                if (!add) { faces.reset(i); return; }
                if (reuse && old->bounds.contains(point)) return;
                if (m_region_tool == RegionTool::Lasso && !PaintRegionSelection::inside_lasso(m_selection_path,point)) return;
                if (m_region_tool == RegionTool::Brush && !PaintRegionSelection::inside_brush(m_selection_path,point,.5*m_brush_diameter)) return;
                if (m_through) faces.set(i); else entering.push_back(i);
            });
        };
        if (reuse) {
            for (const auto &band : difference(old->bounds,bounds)) visit(band,false);
            for (const auto &band : difference(bounds,old->bounds)) visit(band,true);
        } else visit(bounds,true);
        // Independent visibility queries read only the existing raycasters.
        // Avoid concurrent bit writes even if two faces share a mask word.
        std::vector<unsigned char> visible(entering.size());
        auto test = [&](size_t j) {
            size_t i = entering[j];
            const auto &f = mesh.indices[i];
            const Vec3d a = mesh.vertices[f[0]].cast<double>();
            const Vec3d b = mesh.vertices[f[1]].cast<double>();
            const Vec3d c = mesh.vertices[f[2]].cast<double>();
            const Vec3d world = transforms[idx] * ((a + b + c) / 3.);
            Vec4d p = projection*world.homogeneous();
            p /= p.w();
            visible[j] = !obscured(world, p, idx, i, (b - a).cross(c - a));
        };
        if (entering.size() >= 2048) tbb::parallel_for(size_t(0), entering.size(), test);
        else for (size_t j=0; j<entering.size(); ++j) test(j);
        for (size_t j=0; j<entering.size(); ++j) if (visible[j]) faces.set(entering[j]);
        m_visibility_tests += entering.size();
        if (rectangle) screen.raw.emplace(volume.id(), VolumeRegion{volume.mesh_ptr(),std::make_shared<FacetMask>(faces)});
    });
    if (rectangle) m_screen_region = std::move(screen);
    m_rectangle_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void GLGizmoMmuSegmentation::focus_region()
{
    const auto *object = m_c->selection_info()->model_object();
    if (!object || !m_selected_faces)
        return;
    const auto transforms = mesh_trafo_matrices();
    size_t idx = 0;
    BoundingBoxf3 box;
    for (const auto *volume : object->volumes) {
        if (!volume->is_model_part())
            continue;
        const auto *mask = m_triangle_selectors[idx]->paint_region();
        const auto &mesh = volume->mesh().its;
        if (mask)
            for (auto i = mask->find_first(); i != mask->npos; i = mask->find_next(i))
                for (int v : mesh.indices[i])
                    box.merge(Vec3d(transforms[idx] * mesh.vertices[v].cast<double>()));
        ++idx;
    }
    auto &camera = wxGetApp().plater()->get_camera();
    if (!m_prefocus_view)
        m_prefocus_view = SavedView{camera.get_position(), camera.get_target(), camera.get_dir_up(), camera.get_zoom()};
    camera.zoom_to_box(box);
    invalidate_paint_hit();
    m_parent.set_as_dirty();
}

void GLGizmoMmuSegmentation::restore_region_view()
{
    if (m_prefocus_view) {
        auto &camera = wxGetApp().plater()->get_camera();
        camera.look_at(m_prefocus_view->position, m_prefocus_view->target, m_prefocus_view->up);
        camera.set_zoom(m_prefocus_view->zoom);
        m_prefocus_view.reset();
        invalidate_paint_hit();
        m_parent.set_as_dirty();
    }
}

void GLGizmoMmuSegmentation::region_help(const wxString &message) const
{
    if (ImGui::IsItemHovered())
        m_imgui->tooltip(message, 25.f * ImGui::GetFontSize());
}

wxString GLGizmoMmuSegmentation::active_selection_tool() const
{
    switch (m_region_tool) {
    case RegionTool::Lasso:     return _L("Lasso");
    case RegionTool::Brush:     return _L("Selection brush");
    case RegionTool::Connected: return _L("Connected faces");
    case RegionTool::Box:       return _L("Selection box");
    case RegionTool::Height:    return _L("Height band");
    default:                    return _L("Rectangle");
    }
}

void GLGizmoMmuSegmentation::enable_region_selection()
{
    m_region_enabled = true;
    enter_region_mode();
}

void GLGizmoMmuSegmentation::enter_region_mode()
{
    reset_visible_region();
    m_selecting = m_region_enabled && !m_automatic &&
        std::none_of(m_region.begin(), m_region.end(), [](const auto &entry) {
            return entry.second.faces && entry.second.faces->any();
        });
    m_moving_window = m_reveal_region = false;
    m_region_tool = RegionTool::Rectangle;
    m_rectangle.stop_dragging();
    m_selection_path.clear();
    apply_region();
}

void GLGizmoMmuSegmentation::render_region_controls()
{
    m_imgui->text(_L("Geometry selection"));
    // The standard toolbar uses white check marks on a transparent frame.
    // Give unfilled checkboxes and radio dots a contrasting color in each theme.
    ImGui::PushStyleColor(ImGuiCol_CheckMark, m_is_dark_mode ? ImVec4(.35f,.90f,.81f,1.f) : ImVec4(0.f,.37f,.34f,1.f));
    ScopeGuard restore_style([] { ImGui::PopStyleColor(); });
    auto radio = [&](const wxString &label, bool active, const wxString &tip) {
        const bool clicked = m_imgui->radio_button(label, active);
        region_help(tip);
        if (clicked) m_parent.request_extra_frame();
        return clicked;
    };
    if (m_imgui->checkbox(_L("Regional painting"), m_region_enabled)) {
        if (!m_region_enabled)
            restore_region_view();
        enter_region_mode();
    }
    region_help(_L("Limit painting to the current view or choose an area manually."));
    if (m_region_enabled) {
        if (radio(_L("Automatic (visible on screen)"), m_automatic,
                  _L("Paint the visible surface. Rotate, pan or zoom to change which faces can be painted.")) && !m_automatic) {
            restore_region_view();
            m_automatic = true;
            enter_region_mode();
        }
        if (radio(_L("Manual selection"), !m_automatic,
                  _L("Draw a rectangle or use another selection tool to choose which faces can be painted.")) && m_automatic) {
            m_automatic = false;
            enter_region_mode();
        }
    }
    if (!m_region_enabled)
        m_imgui->text(_L("Off · Painting the full model"));
    else if (m_automatic) {
        if (m_visible_ready)
            m_imgui->text(wxString::Format(_L("Visible faces: %zu of %zu (%.2f%%)"), m_selected_faces, m_total_faces,
                m_total_faces ? 100. * double(m_selected_faces) / double(m_total_faces) : 0.));
        else
            m_imgui->text(_L("Updating visible faces…"));
    } else if (m_moving_window)
        m_imgui->text(_L("Move or resize the rectangle"));
    else if (m_selecting) {
        const auto tool = active_selection_tool();
        m_imgui->text(GUI::format(m_rectangle.is_dragging() ? _L("Selecting geometry · %1%") :
                                  _L("Awaiting selection · %1%"), tool));
    } else
        m_imgui->text(m_selected_faces ? _L("Ready · Painting selected faces") : _L("Empty selection · Choose a selection tool"));
    m_imgui->checkbox(_L("Painting diagnostics"), m_show_paint_timings);
    region_help(_L("Show the last selection, brush, model commit and GPU upload timings."));
    if (m_show_paint_timings) {
        if (m_region_enabled && !m_automatic) ImGui::Text("Rectangle %.2f ms | %zu candidates", m_rectangle_ms, m_rectangle_candidates);
        ImGui::Text("Model commit %.2f ms", m_publish_ms);
        const bool log = m_imgui->button(_L("Log painting timings"), _L("Write these timings to the portable application log."));
        for (size_t i = 0; i < m_triangle_selectors.size(); ++i) {
            const auto &traversal = m_triangle_selectors[i]->traversal_stats();
            ImGui::Text("%s %.2f ms | %zu candidates", traversal.stage, traversal.ms, traversal.candidates);
            auto &stats = static_cast<TriangleSelectorPatch &>(*m_triangle_selectors[i]).render_stats();
            ImGui::Text("%s #%zu", stats.stage, stats.revision);
            ImGui::Text("Volume %zu | %zu pages | %.2f ms geometry", i + 1, stats.pages, stats.geometry_ms);
            ImGui::Text("  %.2f ms upload | %.1f KiB", stats.upload_ms, double(stats.upload_bytes) / 1024.);
            if (log)
                BOOST_LOG_TRIVIAL(info) << "Regional painting volume=" << i + 1 << " operation=" << traversal.stage
                    << " traversal_ms=" << traversal.ms << " candidates=" << traversal.candidates
                    << " render_stage=" << stats.stage << " render_revision=" << stats.revision << " visibility_tests=" << m_visibility_tests
                    << " rectangle_ms=" << m_rectangle_ms << " rectangle_candidates=" << m_rectangle_candidates
                    << " publish_ms=" << m_publish_ms << " geometry_ms=" << stats.geometry_ms
                    << " pages=" << stats.pages << " upload_ms=" << stats.upload_ms << " upload_bytes=" << stats.upload_bytes;
        }
    }
    if (!m_region_enabled || m_automatic) { ImGui::Separator(); return; }
    if (radio(_L("Visible only"), !m_through, _L("Select only face centers visible from this camera. Surfaces behind other geometry stay outside the selection."))) m_through = false;
    ImGui::SameLine();
    if (radio(_L("Through selection"), m_through, _L("Select face centers throughout the projected area, including surfaces behind the front surface."))) m_through = true;
    if (radio(_L("Replace faces"), m_region_op == RegionOp::Replace, _L("Use only the faces in the next gesture as the editable selection. Existing filament colors are preserved."))) m_region_op = RegionOp::Replace;
    ImGui::SameLine();
    if (radio(_L("Add faces"), m_region_op == RegionOp::Add, _L("Keep the current selection and include faces from the next gesture."))) m_region_op = RegionOp::Add;
    ImGui::SameLine();
    if (radio(_L("Subtract faces"), m_region_op == RegionOp::Subtract, _L("Remove faces in the next gesture from the editable selection."))) m_region_op = RegionOp::Subtract;
    if (m_imgui->button(m_selecting && !m_moving_window && m_region_tool == RegionTool::Rectangle ? _L("Cancel rectangle") : _L("Select rectangle"), _L("Drag a rectangle around face centers and release to resume painting. Right-click cancels the gesture."))) {
        m_rectangle.stop_dragging();
        const bool cancel = m_selecting && !m_moving_window && m_region_tool == RegionTool::Rectangle;
        m_moving_window = m_reveal_region = false;
        m_region_tool = RegionTool::Rectangle;
        m_selection_path.clear();
        m_selecting = !cancel;
        apply_region();
    }
    if (m_screen_region) {
        ImGui::SameLine();
        if (m_imgui->button(m_moving_window ? _L("Finish moving") : _L("Move / resize"),
                _L("Drag inside the rectangle to move it, or drag a corner or edge to resize it. Release to resume painting."))) {
            m_moving_window = !m_moving_window;
            m_selecting = m_moving_window;
            m_region_tool = RegionTool::Rectangle;
            m_rectangle.stop_dragging();
            apply_region();
        }
    }
    render_region_preview();
    if (m_previous_region) {
        if (m_imgui->button(_L("Previous region"), _L("Switch between the current and previous geometry selection, then resume painting."))) {
            m_region.swap(*m_previous_region);
            m_screen_region.reset();
            m_moving_window = m_reveal_region = false;
            m_selecting = false;
            m_rectangle.stop_dragging();
            apply_region();
        }
    }
    if (m_imgui->button(_L("Clear selection"), _L("Empty the editable geometry selection. Paint assignments stay in the project.")))
        edit_region(MaskEdit::Modify, [](size_t, const ModelVolume &, FacetMask &faces) { faces.reset(); });
    m_imgui->text(wxString::Format(_L("Selected faces: %zu of %zu (%.2f%%)"), m_selected_faces, m_total_faces,
                                   m_total_faces ? 100. * double(m_selected_faces) / double(m_total_faces) : 0.));
    if (m_imgui->checkbox(_L("Advanced selection"), m_advanced) && !m_advanced && m_region_tool != RegionTool::Rectangle) {
        m_selecting = false;
        m_rectangle.stop_dragging();
        m_selection_path.clear();
        apply_region();
    }
    region_help(_L("Show lasso, selection brush, connected faces, spatial selection and edge-ring controls. These edit geometry selection."));
    if (m_advanced) render_advanced_controls();
    using Outside = TriangleSelectorGUI::OutsideRegion;
    m_imgui->text(_L("Unselected geometry"));
    auto display = [&](const wxString &label, Outside mode, const wxString &tip) {
        if (radio(label, m_outside == mode, tip)) {
            m_outside = mode;
            apply_region();
        }
    };
    display(_L("Lock"), Outside::Lock, _L("Keep unselected faces in their original colors. They block the brush and cannot be painted."));
    ImGui::SameLine();
    display(_L("Dim"), Outside::Dim, _L("Mute only unselected faces. They stay locked and block the brush."));
    ImGui::SameLine();
    display(_L("Hide"), Outside::Hide, _L("Hide unselected faces and paint through them onto the selected surface."));
    if (m_imgui->checkbox(_L("Reveal full model"), m_reveal_region))
        apply_region();
    region_help(_L("Temporarily show every face. Only the active region can be painted."));
    if (m_imgui->button(_L("Focus selection"), _L("Frame the selected faces in the viewport. Full model restores the view.")))
        focus_region();
    ImGui::SameLine();
    if (m_imgui->button(_L("Full model"), _L("Return to whole-model painting and restore the view. The region can be reused until you close Color Painting."))) {
        if (m_prefocus_view)
            restore_region_view();
        else
            wxGetApp().plater()->get_camera().zoom_to_box(m_parent.get_selection().get_bounding_box());
        m_rectangle.stop_dragging();
        m_moving_window = m_reveal_region = false;
        m_region_enabled = m_selecting = false;
        apply_region();
    }
    ImGui::Separator();
}

void GLGizmoMmuSegmentation::init_model_triangle_selectors()
{
    cancel_brush_drag();
    const ModelObject *mo = m_c->selection_info()->model_object();
    std::vector<ModelVolume *> volumes;
    if (mo && !m_extruders_colors.empty())
        for (auto *volume : mo->volumes)
            if (volume->is_model_part()) volumes.push_back(volume);

    const auto max_state = EnforcerBlockerType(std::min(m_extruders_colors.size(), size_t(EnforcerBlockerType::ExtruderMax)));
    bool reuse = volumes.size() == m_triangle_selectors.size() && volumes.size() == m_selector_sources.size()
        && m_selector_color_count == m_extruders_colors.size();
    for (size_t i = 0; i < volumes.size() && reuse; ++i) {
        const auto &source = m_selector_sources[i];
        const auto &volume = *volumes[i];
        reuse = source.volume == volume.id() && source.mesh.lock() == volume.mesh_ptr()
            && source.paint && volume.mmu_segmentation_facets.paint_revision()
            && source.paint->pages.size() == volume.mmu_segmentation_facets.paint_revision()->pages.size();
    }
    if (reuse) {
        for (size_t i = 0; i < volumes.size(); ++i) {
            auto &selector = *m_triangle_selectors[i];
            auto &source = m_selector_sources[i];
            const auto &annotation = volumes[i]->mmu_segmentation_facets;
            const auto &target = annotation.paint_revision();
            selector.seed_fill_unselect_all_triangles();
            for (size_t page = 0; page < target->pages.size(); ++page)
                if (source.paint->pages[page] != target->pages[page] || selector.dirty_model_pages().test(page))
                    selector.restore_page(page, target->pages[page]->data, max_state);
            selector.acknowledge_model_paint(annotation.timestamp());
            selector.request_update_render_data(true);
            source.paint = target;
            m_volumes_extruder_idxs[i] = volumes[i]->extruder_id();
        }
        update_triangle_selectors_colors();
        apply_region();
        return;
    }

    m_triangle_selectors.clear();
    m_selector_sources.clear();
    m_volumes_extruder_idxs.clear();
    m_selector_color_count = m_extruders_colors.size();
    for (ModelVolume *mv : volumes) {
        int extruder_idx = (mv->extruder_id() > 0) ? mv->extruder_id() - 1 : 0;
        // A volume may be assigned to a mixed-color slot, whose index can sit past the
        // physical colour list; fall back to the first colour rather than reading OOB.
        if (extruder_idx >= (int)m_extruders_colors.size())
            extruder_idx = 0;
        std::vector<ColorRGBA> ebt_colors;
        ebt_colors.push_back(m_extruders_colors[size_t(extruder_idx)]);
        ebt_colors.insert(ebt_colors.end(), m_extruders_colors.begin(), m_extruders_colors.end());

        // This mesh does not account for the possible Z up SLA offset.
        const TriangleMesh* mesh = &mv->mesh();
        m_triangle_selectors.emplace_back(std::make_unique<TriangleSelectorPatch>(*mesh, ebt_colors, 0.2));
        // Reset of TriangleSelector is done inside TriangleSelectorMmGUI's constructor, so we don't need it to perform it again in deserialize().
        auto &annotation = mv->mmu_segmentation_facets;
        annotation.prepare_paint_pages(mesh->its.indices.size());
        const auto &revision = annotation.paint_revision();
        if (revision) {
            for (const auto &page : revision->pages)
                if (!page->data.triangles_to_split.empty())
                    m_triangle_selectors.back()->deserialize(page->data, false, max_state);
        } else
            m_triangle_selectors.back()->deserialize(annotation.get_data(), false, max_state);
        m_selector_sources.push_back({mv->id(), mv->mesh_ptr(), revision});
        m_triangle_selectors.back()->acknowledge_model_paint(mv->mmu_segmentation_facets.timestamp());
        m_triangle_selectors.back()->request_update_render_data();
        m_triangle_selectors.back()->set_wireframe_needed(true);
        m_volumes_extruder_idxs.push_back(mv->extruder_id());
    }
    apply_region();
}

void GLGizmoMmuSegmentation::update_triangle_selectors_colors()
{
    for (int i = 0; i < m_triangle_selectors.size(); i++) {
        TriangleSelectorPatch* selector = dynamic_cast<TriangleSelectorPatch*>(m_triangle_selectors[i].get());
        int extruder_idx = m_volumes_extruder_idxs[i];
        int extruder_color_idx = std::max(0, extruder_idx - 1);
        // A mixed-color slot can index past the physical colour list; fall back to the first colour.
        if (extruder_color_idx >= (int)m_extruders_colors.size())
            extruder_color_idx = 0;
        std::vector<ColorRGBA> ebt_colors;
        ebt_colors.push_back(m_extruders_colors[extruder_color_idx]);
        ebt_colors.insert(ebt_colors.end(), m_extruders_colors.begin(), m_extruders_colors.end());
        selector->set_ebt_colors(ebt_colors);
    }
}

void GLGizmoMmuSegmentation::update_from_model_object(bool first_update)
{
    wxBusyCursor wait;

    // Extruder colors need to be reloaded before calling init_model_triangle_selectors to render painted triangles
    // using colors from loaded 3MF and not from printer profile in Slicer.
    if (int prev_extruders_count = int(m_extruders_colors.size());
        prev_extruders_count != wxGetApp().filaments_cnt() || wxGetApp().plater()->get_extruders_colors() != m_extruders_colors)
        this->init_extruders_data();

    this->init_model_triangle_selectors();

    // ORCA: Refresh cache when model changes
    this->update_used_filaments();
}

void GLGizmoMmuSegmentation::tool_changed(wchar_t old_tool, wchar_t new_tool)
{
    if ((old_tool == ImGui::GapFillIcon && new_tool == ImGui::GapFillIcon) ||
        (old_tool != ImGui::GapFillIcon && new_tool != ImGui::GapFillIcon))
        return;

    std::optional<wxBusyInfo> working;
    if (new_tool == ImGui::GapFillIcon && m_total_faces >= 100000)
        working.emplace(_L("Finding small painted patches…"), m_parent.get_wxglcanvas());
    for (auto& selector_ptr : m_triangle_selectors) {
        TriangleSelectorPatch* tsp = dynamic_cast<TriangleSelectorPatch*>(selector_ptr.get());
        tsp->set_filter_state(new_tool == ImGui::GapFillIcon);
    }
}

PainterGizmoType GLGizmoMmuSegmentation::get_painter_type() const
{
    return PainterGizmoType::MM_SEGMENTATION;
}

// BBS
ColorRGBA GLGizmoMmuSegmentation::get_cursor_hover_color() const
{
    ColorRGBA color = m_selected_extruder_idx < m_extruders_colors.size() ? m_extruders_colors[m_selected_extruder_idx] : m_extruders_colors[0];
    // ORCA: translucent hover sphere, so the colors under it stay visible
    if (m_current_tool == ImGui::SphereButtonIcon)
        color.a(0.4f);
    return color;
}

void GLGizmoMmuSegmentation::on_set_state()
{
    GLGizmoPainterBase::on_set_state();

    if (get_state() == Off) {
        ModelObject* mo = m_c->selection_info()->model_object();
        if (mo) Slic3r::save_object_mesh(*mo);
        m_parent.post_event(SimpleEvent(EVT_GLCANVAS_FORCE_UPDATE));
        if (m_current_tool == ImGui::GapFillIcon) {//exit gap fill
            m_current_tool = ImGui::CircleButtonIcon;
        }
    }
}

wxString GLGizmoMmuSegmentation::handle_snapshot_action_name(bool shift_down, GLGizmoPainterBase::Button button_down) const
{
    wxString action_name;
    if (shift_down)
        action_name = _L("Remove painted color");
    else {
        action_name        = GUI::format(_L("Painted using: Filament %1%"), m_selected_extruder_idx + 1);
    }
    return action_name;
}

void GLMmSegmentationGizmo3DScene::release_geometry() {
    if (this->vertices_VBO_id) {
        glsafe(::glDeleteBuffers(1, &this->vertices_VBO_id));
        this->vertices_VBO_id = 0;
    }
    for(auto &triangle_indices_VBO_id : triangle_indices_VBO_ids) {
        glsafe(::glDeleteBuffers(1, &triangle_indices_VBO_id));
        triangle_indices_VBO_id = 0;
    }
#if !SLIC3R_OPENGL_ES
    if (OpenGLManager::get_gl_info().is_core_profile()) {
#endif // !SLIC3R_OPENGL_ES
        if (this->vertices_VAO_id > 0) {
            glsafe(::glDeleteVertexArrays(1, &this->vertices_VAO_id));
            this->vertices_VAO_id = 0;
        }
#if !SLIC3R_OPENGL_ES
    }
#endif // !SLIC3R_OPENGL_ES

    this->clear();
}

void GLMmSegmentationGizmo3DScene::render(size_t triangle_indices_idx) const
{
    assert(triangle_indices_idx < this->triangle_indices_VBO_ids.size());
    assert(this->triangle_patches.size() == this->triangle_indices_VBO_ids.size());
#if !SLIC3R_OPENGL_ES
    if (OpenGLManager::get_gl_info().is_core_profile()) {
#endif // !SLIC3R_OPENGL_ES
        assert(this->vertices_VAO_id != 0);
#if !SLIC3R_OPENGL_ES
    }
#endif // !SLIC3R_OPENGL_ES
    assert(this->vertices_VBO_id != 0);
    assert(this->triangle_indices_VBO_ids[triangle_indices_idx] != 0);

    GLShaderProgram* shader = wxGetApp().get_current_shader();
    if (shader == nullptr)
        return;

#if !SLIC3R_OPENGL_ES
    if (OpenGLManager::get_gl_info().is_core_profile()) {
#endif // !SLIC3R_OPENGL_ES
        glsafe(::glBindVertexArray(this->vertices_VAO_id));
#if !SLIC3R_OPENGL_ES
    }
#endif // !SLIC3R_OPENGL_ES
    // the following binding is needed to set the vertex attributes
    glsafe(::glBindBuffer(GL_ARRAY_BUFFER, this->vertices_VBO_id));
    const GLint position_id = shader->get_attrib_location("v_position");
    if (position_id != -1) {
        glsafe(::glVertexAttribPointer(position_id, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (GLvoid*)0));
        glsafe(::glEnableVertexAttribArray(position_id));
    }

    // Render using the Vertex Buffer Objects.
    if (this->triangle_indices_VBO_ids[triangle_indices_idx] != 0 &&
        this->triangle_indices_sizes[triangle_indices_idx] > 0) {
        glsafe(::glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, this->triangle_indices_VBO_ids[triangle_indices_idx]));
        glsafe(::glDrawElements(GL_TRIANGLES, GLsizei(this->triangle_indices_sizes[triangle_indices_idx]), GL_UNSIGNED_INT, nullptr));
        glsafe(::glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0));
    }

    if (position_id != -1)
        glsafe(::glDisableVertexAttribArray(position_id));

    glsafe(::glBindBuffer(GL_ARRAY_BUFFER, 0));
#if !SLIC3R_OPENGL_ES
    if (OpenGLManager::get_gl_info().is_core_profile()) {
#endif // !SLIC3R_OPENGL_ES
        glsafe(::glBindVertexArray(0));
#if !SLIC3R_OPENGL_ES
    }
#endif // !SLIC3R_OPENGL_ES
}

void GLMmSegmentationGizmo3DScene::finalize_vertices()
{
#if !SLIC3R_OPENGL_ES
    if (OpenGLManager::get_gl_info().is_core_profile()) {
#endif // !SLIC3R_OPENGL_ES
        assert(this->vertices_VAO_id == 0);
#if !SLIC3R_OPENGL_ES
    }
#endif // !SLIC3R_OPENGL_ES
    assert(this->vertices_VBO_id == 0);
    if (!this->vertices.empty()) {
#if !SLIC3R_OPENGL_ES
        if (OpenGLManager::get_gl_info().is_core_profile()) {
#endif // !SLIC3R_OPENGL_ES
            glsafe(::glGenVertexArrays(1, &this->vertices_VAO_id));
            glsafe(::glBindVertexArray(this->vertices_VAO_id));
#if !SLIC3R_OPENGL_ES
        }
#endif // !SLIC3R_OPENGL_ES

        glsafe(::glGenBuffers(1, &this->vertices_VBO_id));
        glsafe(::glBindBuffer(GL_ARRAY_BUFFER, this->vertices_VBO_id));
        glsafe(::glBufferData(GL_ARRAY_BUFFER, this->vertices.size() * sizeof(float), this->vertices.data(), GL_STATIC_DRAW));
        glsafe(::glBindBuffer(GL_ARRAY_BUFFER, 0));
        this->vertices.clear();

#if !SLIC3R_OPENGL_ES
        if (OpenGLManager::get_gl_info().is_core_profile()) {
#endif // !SLIC3R_OPENGL_ES
            glsafe(::glBindVertexArray(0));
#if !SLIC3R_OPENGL_ES
        }
#endif // !SLIC3R_OPENGL_ES
    }
}

void GLMmSegmentationGizmo3DScene::finalize_triangle_indices()
{
    triangle_indices_VBO_ids.resize(this->triangle_patches.size());
    triangle_indices_sizes.resize(this->triangle_patches.size());
    assert(std::all_of(triangle_indices_VBO_ids.cbegin(), triangle_indices_VBO_ids.cend(), [](const auto &ti_VBO_id) { return ti_VBO_id == 0; }));

    for (size_t buffer_idx = 0; buffer_idx < this->triangle_patches.size(); ++buffer_idx) {
        std::vector<int>& triangle_indices = this->triangle_patches[buffer_idx].triangle_indices;
        triangle_indices_sizes[buffer_idx] = triangle_indices.size();
        if (!triangle_indices.empty()) {
            glsafe(::glGenBuffers(1, &this->triangle_indices_VBO_ids[buffer_idx]));
            glsafe(::glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, this->triangle_indices_VBO_ids[buffer_idx]));
            glsafe(::glBufferData(GL_ELEMENT_ARRAY_BUFFER, triangle_indices.size() * sizeof(int), triangle_indices.data(), GL_STATIC_DRAW));
            glsafe(::glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0));
            triangle_indices.clear();
        }
    }
}

// ORCA: Update the cache of used filaments (both base volume extruders and painted triangles)
void GLGizmoMmuSegmentation::update_used_filaments()
{
    m_used_filaments.clear();

    // Add base extruder IDs from volumes (unpainted areas)
    for (int ext_id : m_volumes_extruder_idxs) {
        // ext_id is 1-based (1 = Extruder 1), 0 = Default (usually maps to first available or object default)
        // Here we assume 0 maps to index 0 (Extruder 1) for simplicity in display, 
        // or we should check logic in init_model_triangle_selectors where it does:
        // int extruder_idx = (mv->extruder_id() > 0) ? mv->extruder_id() - 1 : 0;
        int idx = (ext_id > 0) ? ext_id - 1 : 0;
        if (idx >= 0 && idx < m_extruders_colors.size())
             m_used_filaments.insert((size_t)idx);
    }

    // Add painted states
    const ModelObject *object = m_c->selection_info()->model_object();
    if (!object)
        return;
    for (const auto *volume : object->volumes) {
        if (!volume->is_model_part())
            continue;
        const auto &states = volume->mmu_segmentation_facets.used_states();
        for (size_t i = size_t(EnforcerBlockerType::Extruder1); i < states.size(); ++i) {
            const size_t idx = i - size_t(EnforcerBlockerType::Extruder1);
            if (states[i] && idx < m_extruders_colors.size())
                m_used_filaments.insert(idx);
        }
    }
}

void GLGizmoMmuSegmentation::render_filament_remap_ui(float window_width, float max_tooltip_width, float scale)
{
    size_t n_extr = std::min((size_t)EnforcerBlockerType::ExtruderMax, m_extruders_colors.size());

    const auto palette = paint_palette(n_extr);
    int displayed_count = 0;
    const int max_per_line = 8;

    // ORCA: Use m_used_filaments to show only relevant source filaments
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(7.f * scale, 7.f * scale));
    for (size_t src : m_used_filaments) {
        if (!palette.allows(src) || src >= m_extruder_remap.size()) continue;

        if (displayed_count > 0 && (displayed_count % max_per_line != 0))
            ImGui::SameLine();
        
        std::string pop_id = "popup_" + std::to_string(src);

        bool src_clicked = draw_color_button(
            (int)src + 1,                              // idx
            "###remap_src_",                           // button_id
            m_extruders_colors[src],                   // color
            m_extruders_colors[m_extruder_remap[src]], // mapped_color (shows bubble if not matches with Color)
            ImGui::IsPopupOpen(pop_id.c_str()),        // is_active
            scale
        );

        if (src_clicked) {
            // Calculate popup position centered below the current button
            ImVec2 button_pos = ImGui::GetItemRectMin();
            ImVec2 button_size = ImGui::GetItemRectSize();

            // Ensure popup is within the main viewport bounds
            int   dst_count   = (int)std::min(n_extr, (size_t)max_per_line);
            float est_popup_w = button_size.x * dst_count
                              + ImGui::GetStyle().ItemSpacing.x * (dst_count - 1)
                              + ImGui::GetStyle().WindowPadding.x * 2.f;

            ImGuiViewport* vp = ImGui::GetMainViewport();
            float right_limit = vp->WorkPos.x + vp->WorkSize.x - est_popup_w * 0.5f; // pivot is 0.5 so subtract half
            float centered_x  = button_pos.x + button_size.x * 0.5f;                 // pivot 0.5 just needs center x

            ImVec2 popup_pos(std::min(centered_x, right_limit), button_pos.y + button_size.y);

            ImGui::SetNextWindowPos(popup_pos, ImGuiCond_Appearing, ImVec2(0.5f, -0.1f));
            ImGui::SetNextWindowBgAlpha(1.0f); // Ensure full opacity
            ImGui::OpenPopup(pop_id.c_str());
        }

        if (ImGui::IsItemHovered() && src != m_extruder_remap[src]) // show tooltip if it has mapping info
            m_imgui->tooltip(std::to_string(src + 1) + " >> " + std::to_string(m_extruder_remap[src] + 1), max_tooltip_width);
        
        // Apply popup styling before BeginPopup using standard Orca colors
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding  , 8.0f * scale);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 2.0f * scale); // thicker & colored border to prevent mixing with main window. Current ImGui version not supports shadows
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
        ImGui::PushStyleColor(ImGuiCol_Border , ImGui::ColorConvertFloat4ToU32(ImGuiWrapper::COL_ORCA));
        
        if (ImGui::BeginPopup(pop_id.c_str(), ImGuiWindowFlags_NoMove)) {
            
            m_imgui->text(_L("To:"));

            int visible = 0;
            for (int dst = 0; dst < (int)n_extr; ++dst) {
                if (!palette.allows(dst)) continue;
                if (visible++ % max_per_line != 0)
                     ImGui::SameLine();
                bool dst_clicked = draw_color_button(
                    dst + 1,                      // idx
                    "###remap_dst_",              // button_id
                    m_extruders_colors[dst],      // color
                    m_extruders_colors[dst],      // mapped_color (non fuctional in here)
                    m_extruder_remap[src] == dst, // is_active
                    scale
                );
                if (dst_clicked) {
                    m_extruder_remap[src] = dst;
                    // update the source button color immediately
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::Dummy(ImVec2(0.0f, 2.f * scale));
            ImGui::EndPopup();
        }
        
        // Clean up popup styling (always pop, whether popup was open or not)
        ImGui::PopStyleColor(2); // PopupBg and Border
        ImGui::PopStyleVar(2);   // PopupRounding and PopupBorderSize
        
        displayed_count++;
    }
    ImGui::PopStyleVar(1); // ItemSpacing
}

void GLGizmoMmuSegmentation::remap_filament_assignments()
{
    if (m_extruder_remap.empty())
        return;

    constexpr size_t MAX_EBT = (size_t)EnforcerBlockerType::ExtruderMax;
    EnforcerBlockerStateMap state_map;

    // identity mapping by default
    for (size_t i = 0; i <= MAX_EBT; ++i)
        state_map[i] = static_cast<EnforcerBlockerType>(i);

    const auto palette = paint_palette(m_extruders_colors.size());
    // Validate before taking a snapshot or touching painted faces or base volumes.
    for (size_t src = 0; src < m_extruder_remap.size(); ++src)
        if (src != m_extruder_remap[src] && !palette.allows_remap(src, m_extruder_remap[src]))
            return;
    size_t n_extr = std::min(m_extruder_remap.size(), MAX_EBT);
    const int start_extruder = (int) EnforcerBlockerType::Extruder1;
    bool   any_change = false;
    for (size_t src = 0; src < n_extr; ++src) {
        size_t dst = m_extruder_remap[src];
        if (dst != src) {
            state_map[src+start_extruder] = static_cast<EnforcerBlockerType>(dst+start_extruder);
            any_change     = true;
        }
    }
    if (!any_change)
        return;

    Plater::TakeSnapshot snapshot(wxGetApp().plater(),
                                  "Remap filament assignments",
                                  UndoRedo::SnapshotType::GizmoAction);

    bool updated = false;
    int idx = -1;
    ModelObject* mo = m_c->selection_info()->model_object();
    if (!mo) return;

    bool volume_extruder_changed = false;

    for (ModelVolume* mv : mo->volumes) {
        if (!mv->is_model_part()) continue;
        ++idx;
        TriangleSelectorGUI* ts = m_triangle_selectors[idx].get();
        if (!ts) continue;

        if (ts->paint_region()) {
            auto local_map = state_map;
            const size_t base = size_t(std::max(1, mv->extruder_id()));
            if (base < local_map.size() && local_map[base] != EnforcerBlockerType(base))
                local_map[0] = local_map[base];
            ts->remap_triangle_state(local_map);
            ts->request_update_render_data(true);
            updated = true;
            continue;
        }

        // Remap painted triangles
        ts->remap_triangle_state(state_map);
        ts->request_update_render_data(true);

        // ORCA: Remap base volume extruder as well if selected
        int current_ext_id = mv->extruder_id();
        int current_idx = (current_ext_id > 0) ? current_ext_id - 1 : 0;

        if (current_idx >= 0 && current_idx < m_extruder_remap.size()) {
            size_t dest_idx = m_extruder_remap[current_idx];
            if (dest_idx != current_idx) {
                // Check if volume has its own extruder config or uses object's fallback                                                                                                                                            
                const ConfigOption *vol_opt = mv->config.option("extruder");                                                                                                                                                        
                if (vol_opt != nullptr && vol_opt->getInt() != 0) {                                                                                                                                                                 
                    // Volume has its own extruder setting, update it                                                                                                                                                               
                    mv->config.set("extruder", (int)dest_idx + 1);                                                                                                                                                                  
                } else {                                                                                                                                                                                                            
                    // Volume uses object's extruder setting, update the object                                                                                                                                                     
                    mo->config.set("extruder", (int)dest_idx + 1);                                                                                                                                                                  
                }      
                if (idx < m_volumes_extruder_idxs.size())
                    m_volumes_extruder_idxs[idx] = (int)dest_idx + 1;
                volume_extruder_changed = true;
            }
        }

        updated = true;
    }

    if (updated) {
        // ORCA: Update renderer colors if base volume extruder changed
        if (volume_extruder_changed) {
            this->update_triangle_selectors_colors();
            // ORCA: Update GUI_ObjectList extruder column to reflect the new extruder value
            wxGetApp().obj_list()->update_objects_list_filament_column(wxGetApp().filaments_cnt());
        }

        // ORCA: Removed "Filament remapping finished" notification to reduce UI noise.
        update_model_object();
        m_parent.set_as_dirty();
        
        // ORCA: Refresh used filaments cache
        this->update_used_filaments();
    }
}

} // namespace Slic3r
