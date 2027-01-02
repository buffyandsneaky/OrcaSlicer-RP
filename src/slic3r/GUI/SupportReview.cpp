#include "SupportEngineering.hpp"
#include "SupportReview.hpp"
#include "GCodeViewer.hpp"
#include "GUI_App.hpp"
#include "Plater.hpp"
#include "GLCanvas3D.hpp"
#include "Camera.hpp"
#include "ImGuiWrapper.hpp"
#include "I18N.hpp"
#include "libslic3r/Support/SupportRemoval.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include <imgui.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <boost/log/trivial.hpp>
#ifdef _WIN32
#include <windows.h>
#endif
#include <cmath>
#include <exception>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r::GUI {
using namespace SupportRemoval;
using ReviewClock = std::chrono::steady_clock;

struct SupportReview::State {
    std::atomic<bool> cancel{false};
    std::future<Report> pending;
    Report report;
    ReviewClock::time_point started;
    size_t selected = 0;
    bool open = false, complete = false, failed = false, show_grip = false;
    double seconds = 0;

    const bool trace = std::getenv("ORCA_RP_PREVIEW_MEMORY") != nullptr;

    void sample(const char *event) const
    {
        if (!trace) return;
        size_t bytes = report.findings.capacity() * sizeof(Finding);
        for (const auto &finding : report.findings)
            bytes += finding.paths.capacity() * sizeof(Segment) + finding.regions.capacity() * sizeof(Region);
        BOOST_LOG_TRIVIAL(info) << "RP review " << event << " pending=" << pending.valid()
                                << " complete=" << complete << " report_bytes=" << bytes;
#ifdef _WIN32
        // This covers the default process heap only. Driver allocations, other
        // heaps and direct VirtualAlloc blocks are outside these counters.
        HEAP_SUMMARY heap{};
        heap.cb = sizeof(heap);
        if (HeapSummary(GetProcessHeap(), 0, &heap))
            BOOST_LOG_TRIVIAL(info) << "RP heap " << event << " allocated=" << heap.cbAllocated
                                    << " committed=" << heap.cbCommitted << " reserved=" << heap.cbReserved;
#endif
    }

    ~State() {
        cancel = true;
        if (pending.valid()) {
            const auto begin = ReviewClock::now();
            pending.wait();
            if (trace)
                BOOST_LOG_TRIVIAL(info) << "RP review waited_us="
                    << std::chrono::duration_cast<std::chrono::microseconds>(ReviewClock::now() - begin).count();
        }
        sample("release");
    }

    void start(const GCodeProcessorResult &source) {
        cancel = false;
        failed = false;
        started = ReviewClock::now();
        try {
            auto input = snapshot(source);
            if (trace)
                BOOST_LOG_TRIVIAL(info) << "RP review start id=" << source.id << " paths=" << input.paths.size()
                                        << " snapshot_bytes=" << input.paths.capacity() * sizeof(Segment);
            pending = std::async(std::launch::async, [this, input = std::move(input)]() mutable {
                Report result = analyze(std::move(input), cancel);
                if (trace)
                    BOOST_LOG_TRIVIAL(info) << "RP review finished cancelled=" << result.cancelled << " elapsed_us="
                        << std::chrono::duration_cast<std::chrono::microseconds>(ReviewClock::now() - started).count();
                return result;
            });
        } catch (const std::exception &) { failed = true; }
    }

    void poll() {
        if (!pending.valid()) return;
        if (pending.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
            wxGetApp().plater()->get_current_canvas3D()->schedule_extra_frame(75);
            return;
        }
        try {
            Report result = pending.get();
            if (result.cancelled || cancel) return;
            report = std::move(result);
            seconds = std::chrono::duration<double>(ReviewClock::now() - started).count();
            selected = 0;
            complete = true;
            sample("cached");
        } catch (const std::exception &) { failed = true; }
    }
};

SupportReview::SupportReview() : m_state(std::make_unique<State>()) { m_state->sample("new"); }
SupportReview::~SupportReview() = default;

namespace {
using Point3 = std::array<float, 3>;
const ImVec4 amber(1.f, 0.69f, 0.22f, 1.f);
const ImVec4 aqua(0.25f, 0.88f, 0.8f, 1.f);

std::string slots_for(const SupportUse &use, bool interfaces)
{
    std::string slots;
    for (size_t i = 0; i < use.slots.size(); ++i) {
        const auto &s = use.slots[i];
        if (!(interfaces ? s.interface_paths : s.body + s.transition)) continue;
        if (!slots.empty()) slots += ", ";
        slots += std::to_string(i + 1) + " " + (s.material.empty() ? "?" : s.material);
        if (s.declared_soluble)
            slots += " " + _u8L("(soluble)");
        else if (s.soluble_candidate())
            slots += " " + _u8L("(by type)");
    }
    return slots.empty() ? "-" : slots;
}

void highlight(const Finding &f, bool show_grip, int w, int h, float scale)
{
    const Camera &camera = wxGetApp().plater()->get_camera();
    const Eigen::Matrix4d matrix = camera.get_projection_matrix().matrix() * camera.get_view_matrix().matrix();
    auto project = [&](const Point3 &p, ImVec2 &out) {
        Eigen::Vector4d clip = matrix * Eigen::Vector4d(p[0], p[1], p[2], 1.);
        if (clip.w() <= 0. || std::abs(clip.z()) > clip.w()) return false;
        out = ImVec2(float((1. + clip.x() / clip.w()) * w * 0.5), float((1. - clip.y() / clip.w()) * h * 0.5));
        return true;
    };
    ImDrawList *draw = ImGui::GetBackgroundDrawList();
    const ImU32 gold = IM_COL32(255, 165, 32, 255);
    // Deliberate X-ray overlay. Draw the actual selected slice of the branch,
    // even if occluded by model walls. Focus is independent of the camera.
    const auto &point = show_grip ? f.grip : f.focus;
    // Paths are in physical height order, including on sequential plates.
    // Avoid scanning the entire connected tree on every camera update.
    auto it = std::lower_bound(f.paths.begin(), f.paths.end(), point[2],
                               [](const Segment &p, float z) { return p.z < z; });
    for (; it != f.paths.end() && it->z == point[2]; ++it) {
        const Segment &p = *it;
        if (p.layer != (show_grip ? f.grip_layer : f.focus_layer)) continue;
        ImVec2 a, b;
        if (project({p.x, p.y, p.z}, a) && project({p.x2, p.y2, p.z}, b))
            draw->AddLine(a, b, gold, 2.f * scale);
    }
    auto marker = [&](const Point3 &point, ImU32 color, float radius) {
        ImVec2 center;
        if (!project(point, center)) return;
        draw->AddCircle(center, radius * scale, IM_COL32(26, 29, 34, 235), 32, 5.f * scale);
        draw->AddCircle(center, radius * scale, color, 32, 2.5f * scale);
        draw->AddCircleFilled(center, 2.5f * scale, color);
    };
    marker(point, gold, 15.f);
    if (f.contact) marker(f.attachment, IM_COL32(255, 105, 120, 255), 8.f);
    if (f.exposed) marker(f.grip, IM_COL32(40, 235, 211, 255), 8.f);
}

std::string directions(unsigned clear)
{
    constexpr const char *names[] = {"-X", "+X", "-Y", "+Y", "-Z", "+Z"};
    std::string out;
    for (unsigned i = 0; i < 6; ++i)
        if (clear & (1u << i)) {
            if (!out.empty()) out += "  ";
            out += names[i];
        }
    return out;
}
} // namespace

void SupportReview::render(GCodeViewer &viewer, const GCodeProcessorResult &source, int width, int height, float scale)
{
    State &s = *m_state;
    const auto &use = source.support_use;
    s.poll();
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(88.f * scale, 64.f * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.95f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(width * .65f, height * .8f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 7.f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.f * scale, 9.f * scale));
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(30, 110, 107, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(28, 135, 129, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(25, 84, 83, 255));
    ImGui::Begin("##SupportRemovalReview", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    if (ImGui::Button(_u8L("Support Engineering").c_str()))
        SupportEngineering::enter(&source);
    ImGui::SameLine();
    if (ImGui::Button(_u8L("Support removal").c_str())) {
        s.open = !s.open;
        if (!s.open) s.cancel = true;
        else s.failed = false;
        s.sample(s.open ? "open" : "close");
        wxGetApp().imgui()->set_requires_extra_frame();
    }
    if (wxGetApp().is_editor() && !wxGetApp().plater()->only_gcode_mode() && !wxGetApp().plater()->using_exported_file()) {
        if (width*.65f>font*29.f) ImGui::SameLine();
        if (ImGui::Button(_u8L("Add PVA / Soluble Fill").c_str()))
            SupportEngineering::enter(&source,true);
    }
    if (s.open) {
        // A rapid close/reopen may still have the cancelled worker in flight.
        // Start its replacement only once poll() has collected that result.
        if (!s.complete && !s.failed && !s.pending.valid() && !use.stale &&
            std::any_of(use.slots.begin(), use.slots.end(), [](const auto &slot) { return slot.supports() > 0; }))
            s.start(source);
        ImGui::SameLine();
        if (ImGui::SmallButton(_u8L("Close").c_str())) { s.cancel = true; s.open = false; }
        ImGui::PushTextWrapPos(std::min(23.f * font, width * .6f));
        ImGui::Separator();
        if (!use.stale) {
            ImGui::TextColored(aqua, "%s", _u8L("Deposited material").c_str());
            ImGui::Text(_u8L("Structure and connecting layers   %s").c_str(), slots_for(use, false).c_str());
            ImGui::Text(_u8L("Contact layers (interface)   %s").c_str(), slots_for(use, true).c_str());
            if (use.requires_water_check())
                ImGui::TextColored(amber, "%s", _u8L("Soluble material indicated. Water access has not been tested.").c_str());
            if (use.mapping_uncertain)
                ImGui::TextWrapped("%s", _u8L("Some filament assignments could not be confirmed.").c_str());
        }
        if (use.stale)
            ImGui::TextWrapped("%s", _u8L("Edited G-code could not be reloaded. Support results are unavailable.").c_str());
        else if (s.failed)
            ImGui::TextWrapped("%s", _u8L("Analysis could not finish. Close and reopen to retry.").c_str());
        else if (s.pending.valid())
            ImGui::TextUnformatted(_u8L("Checking support clearance...").c_str());
        else if (!s.complete || s.report.findings.empty())
            ImGui::TextWrapped("%s", _u8L("No analyzable support paths were identified.").c_str());
        else {
            const auto &findings = s.report.findings;
            ImGui::Separator();
            ImGui::TextColored(aqua, "%s", _u8L("Estimated removal risks").c_str());
            ImGui::Text(_u8L("Grid %.2f mm    %.2f s").c_str(), s.report.pitch, s.seconds);
            if (s.report.skipped)
                ImGui::TextWrapped("%s", _u8L("Some path dimensions are missing. Results are incomplete.").c_str());
            if (s.report.unknown)
                ImGui::TextWrapped("%s", _u8L("Unclassified deposits are treated as obstacles.").c_str());
            const size_t previous = s.selected;
            if (ImGui::Button(_u8L("Previous").c_str()))
                s.selected = (s.selected + findings.size() - 1) % findings.size();
            ImGui::SameLine();
            if (ImGui::Button(_u8L("Next").c_str())) s.selected = (s.selected + 1) % findings.size();
            ImGui::SameLine();
            ImGui::Text("%zu / %zu", s.selected + 1, findings.size());
            if (s.selected != previous) s.show_grip = false;
            const Finding &f = findings[s.selected];
            ImGui::Text(_u8L("Layers %u to %u").c_str(), f.first_layer + 1, f.last_layer + 1);
            if (ImGui::Button(_u8L("Inspect layer").c_str())) {
                s.show_grip = false;
                viewer.show_layer_range(int(f.focus_layer), int(f.focus_layer));
            }
            if (f.exposed) {
                ImGui::SameLine();
                if (ImGui::Button(_u8L("Inspect grip").c_str())) {
                    s.show_grip = true;
                    viewer.show_layer_range(int(f.grip_layer), int(f.grip_layer));
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(_u8L("All layers").c_str()) && viewer.get_layers_slider())
                viewer.show_layer_range(0, viewer.get_layers_slider()->GetMaxValue());
            const auto &point = s.show_grip ? f.grip : f.focus;
            ImGui::TextColored(amber, _u8L("Gold overlay through walls on layer %u").c_str(),
                               (s.show_grip ? f.grip_layer : f.focus_layer) + 1);
            ImGui::Text("X %.2f   Y %.2f   Z %.2f", point[0], point[1], point[2]);
            if (f.clear)
                ImGui::Text(_u8L("Clear sampled directions   %s").c_str(), directions(f.clear).c_str());
            else
                ImGui::TextColored(amber, "%s", _u8L("All six sampled pulls meet obstacles. Check for a turn or a cut.").c_str());
            if (f.constriction)
                ImGui::TextWrapped("%s", _u8L("Model paths surround part of this support on four sides.").c_str());
            if (f.exposed)
                ImGui::TextColored(aqua, "%s", _u8L("Teal ring marks a possible grip.").c_str());
            else
                ImGui::TextWrapped("%s", _u8L("No exposed side grip found. Inspect access from above or below.").c_str());
            if (f.contact)
                ImGui::TextColored(ImVec4(1.f, .50f, .56f, 1.f), "%s", f.thin_contact ?
                    _u8L("Pink ring near a possible thin edge. Avoid levering here.").c_str() :
                    _u8L("Pink ring marks a likely attachment.").c_str());
            ImGui::TextWrapped("%s", _u8L("Estimates assume contact release and other supports removed. A clear direction does not guarantee removal.").c_str());
            if (viewer.is_belt_view() && viewer.is_belt_show_designed())
                ImGui::TextWrapped("%s", _u8L("Switch to raw belt coordinates to see the markers.").c_str());
            else
                highlight(f, s.show_grip, width, height, scale);
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
}
} // namespace Slic3r::GUI
