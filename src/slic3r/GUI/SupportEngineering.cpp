#include <boost/format.hpp>
#include "Tab.hpp"
#include "libslic3r/Support/SupportDraftProject.hpp"
#include "libslic3r/Support/SolubleFill.hpp"
#include "libslic3r/Support/SolubleBrush.hpp"
#include <Eigen/Geometry>
#include "libslic3r/Support/ConnectedCells.hpp"
#include "libslic3r/Support/WaterAccess.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Arrange.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/Config.hpp"
#include "libslic3r/Point.hpp"
#include <wx/strconv.h>
#include "libslic3r/GCode/WipeTowerEstimate.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Print.hpp"
#include <optional>
#include "libslic3r/Support/SupportUse.hpp"
#include <exception>
#include <stdexcept>
#include <wx/colour.h>
#include <wx/defs.h>
#include <wx/event.h>
#include <wx/gdicmn.h>
#include <wx/string.h>
#include <boost/uuid/uuid_generators.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <wx/bmpcbox.h>
#include <wx/dcmemory.h>
#include <wx/sizer.h>
#include "libslic3r/Support/AutomaticSupport.hpp"
#include "libslic3r/Support/FillProposal.hpp"
#include "SupportEngineering.hpp"
#include "ModelPaintPalette.hpp"
#include "SupportGrouping.hpp"
#include "FilamentGroupPopup.hpp"
#include "FilamentMapDialog.hpp"
#include "FilamentMapPanel.hpp"
#include "GLToolbar.hpp"
#include "Camera.hpp"
#include "3DScene.hpp"
#include "MeshUtils.hpp"
#include "GLCanvas3D.hpp"
#include "GLShader.hpp"
#include "GUI_App.hpp"
#include "GUI_ObjectList.hpp"
#include "I18N.hpp"
#include "ImGuiWrapper.hpp"
#include "MainFrame.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "libslic3r/AABBMesh.hpp"
#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Color.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PaintedSurface.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/Support/SupportRemoval.hpp"
#include "libslic3r/TriangleSelector.hpp"
#include "libslic3r/VirtualPrinter.hpp"
#include <glad/gl.h>
#include <imgui.h>
#include <boost/log/trivial.hpp>
#include <boost/filesystem/fstream.hpp>
#include <nlohmann/json.hpp>
#include <tbb/parallel_for.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace Slic3r::GUI::SupportEngineering {
namespace {
using namespace SupportRemoval;
using Clock = std::chrono::steady_clock;
using XYZ = std::array<float, 3>;
using Color = std::array<float, 4>;
constexpr Color water_model{.62f,.62f,.62f,1.f};
constexpr Color water_fill{1.f,.78f,.03f,1.f};
constexpr Color water_problem{1.f,.12f,.12f,1.f};
constexpr Color water_uncertain{.8f,.45f,1.f,1.f};
constexpr Color water_support{.39f,.49f,.61f,1.f};
constexpr Color waiting_color{.25f,.56f,1.f,.82f};
constexpr Color unassigned_color{.66f,.36f,1.f,1.f};
using Paint = EnforcerBlockerType;
const ImVec4 teal(.28f,.91f,.79f,1), amber(1,.74f,.27f,1), pink(1,.48f,.68f,1);
const ImVec4 white(.94f,.97f,1,1);
const ImVec4 colors[] = {pink, amber, ImVec4(.61f,.76f,1,1), ImVec4(.76f,.67f,1,1)};
std::string kind_name(Region::Kind k) {
    switch (k) {
    case Region::Delicate: return _u8L("Thin contact");
    case Region::Constricted: return _u8L("Tight clearance");
    case Region::Attachment: return _u8L("Attachment");
    default: return _u8L("Group only");
    }
}

Plater &plater() { return *wxGetApp().plater(); }
PartPlate &plate() { return *plater().get_partplate_list().get_curr_plate(); }
Vec3d point(const XYZ &v) { return {v[0],v[1],v[2]}; }
Vec3d center(const Cell &c) { return {Draft::middle(c[0]),Draft::middle(c[1]),Draft::middle(c[2])}; }
Cell cell(const Vec3d &p) { return {Draft::index_of(p.x()),Draft::index_of(p.y()),Draft::index_of(p.z())}; }
void redraw() { wxGetApp().imgui()->set_requires_extra_frame(); }

using Review::Binding;
using Review::Patch;
using Review::Json;
constexpr char default_key[]="OrcaRP:DraftMaterial";

const std::string &metadata(const std::string &key)
{
    static const std::string empty;
    const auto &info=plater().model().model_info;
    if (!info) return empty;
    auto it=info->metadata_items.find(key);
    return it==info->metadata_items.end() ? empty : it->second;
}
void save_metadata(const std::string &key, const std::string &value)
{
    if (metadata(key)==value) return;
    auto &info=plater().model().model_info;
    if (!info) info=std::make_shared<ModelInfo>();
    if (value.empty()) info->metadata_items.erase(key);
    else info->metadata_items[key]=value;
    plater().set_plater_dirty(true);
}
Binding configured()
{
    const auto &raw=metadata(default_key);
    if (!raw.empty()) {
        try { return Review::decode(Json::parse(raw)); }
        catch (const std::exception &) { return {-1,_u8L("Unreadable material record"),{}, {},{}}; }
    }
    return {};
}
std::vector<Binding> candidates()
{
    std::vector<Binding> entries;
    auto &bundle=*wxGetApp().preset_bundle;
    for (size_t i=0; i<bundle.filament_presets.size(); ++i) {
        if (bundle.is_mixed_filament(i)) continue;
        const auto *p=bundle.filaments.find_preset(bundle.filament_presets[i],false);
        if (!p || !p->config.has("filament_type")) continue;
        SupportUse::Slot s;
        s.material=p->config.opt_string("filament_type",0);
        s.declared_soluble=p->config.has("filament_soluble") && p->config.opt_bool("filament_soluble",0);
        if (s.soluble_candidate()) entries.push_back({int(i+1),p->name,s.material,p->filament_id,{}});
    }
    Review::identify(entries);
    return entries;
}
std::string material_label(const Binding &b,const std::vector<Binding> &stock)
{
    int slot=b.resolve(stock);
    if (!slot) return _u8L("Unassigned");
    return (slot<0 ? _u8L("Needs review") : std::to_string(slot))+"  "+b.material+"  "+b.name;
}

// A project metadata widget. Never forward a draft selection to Tab's
// support interface handler, preset dirty tracking or slice invalidation.
class RegionChoice final : public wxBitmapComboBox {
    std::vector<Binding> choices;
    std::vector<std::string> colors;
    Binding current;
    Clock::time_point checked{};
    bool dropped=false;

    void sync()
    {
        if (!wxGetApp().plater() || !wxGetApp().preset_bundle || dropped) return;
        auto next=candidates();
        auto selected=configured();
        auto palette=plater().get_extruder_colors_from_plater_config();
        if (GetCount() && current==selected && next==choices && palette==colors && GetStringSelection()==wxString::FromUTF8(material_label(current,choices))) return;
        // Also refresh when the profile changes under the same name.
        reserved_paint_slot(true);
        choices=std::move(next);
        current=selected;
        colors=std::move(palette);
        Freeze();
        Clear();
        Append(_L("Unassigned"));
        const int slot=current.resolve(choices);
        int row=0;
        for (const auto &b:choices) {
            const int edge=FromDIP(12);
            wxBitmap swatch(edge,edge);
            wxMemoryDC dc(swatch);
            wxColour color(150,150,150);
            if (b.slot<=int(colors.size())) {
                ColorRGBA c;
                if (decode_color(colors[b.slot-1],c)) color=wxColour(c.r()*255,c.g()*255,c.b()*255);
            }
            dc.SetBackground(wxBrush(color));
            dc.Clear();
            dc.SelectObject(wxNullBitmap);
            int index=Append(wxString::FromUTF8(material_label(b,choices)),swatch);
            if (b.slot==slot) row=index;
        }
        if (slot<0) row=Append(wxString::FromUTF8(material_label(current,choices)));
        SetSelection(row);
        SetToolTip(GetStringSelection()+"\n"+(choices.empty() ?
            _L("Add a soluble filament to this project to assign drafts. You can still analyze and edit.") :
            _L("New fills use this filament. Kept fills retain their own assignments. The support interface is independent.")));
        Thaw();
    }
public:
    explicit RegionChoice(wxWindow *parent) :
        wxBitmapComboBox(parent,wxID_ANY,wxEmptyString,wxDefaultPosition,parent->FromDIP(wxSize(120, -1)),0,nullptr,wxCB_READONLY)
    {
        SetName("rp_soluble_region_filament");
        Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent &e) {
            if (IsShownOnScreen() && Clock::now()-checked>std::chrono::milliseconds(350)) {
                checked=Clock::now();
                sync();
            }
            e.Skip();
        });
        Bind(wxEVT_COMBOBOX_DROPDOWN,[this](wxCommandEvent &e) { sync(); dropped=true; e.Skip(); });
        Bind(wxEVT_COMBOBOX_CLOSEUP,[this](wxCommandEvent &e) { dropped=false; e.Skip(); });
        // On MSW wxComboBox derives from wxChoice. Native dropdown events
        // and accessible item-container selection can take different routes.
        auto commit=[this](wxCommandEvent &e) {
            const int i=e.GetSelection();
            if (i>=0 && i<=int(choices.size()) && choices==candidates()) {
                save_metadata(default_key,i ? Review::encode(choices[i-1]).dump() : std::string());
                BOOST_LOG_TRIVIAL(info) << "Support Engineering configured draft slot=" << (i?choices[i-1].slot:0);
            }
            checked={};
        };
        Bind(wxEVT_COMBOBOX,commit);
        Bind(wxEVT_CHOICE,commit);
        sync();
    }
};

using Palette = std::vector<Color>;
Palette palette(const std::vector<std::string> &names) {
    Palette result;
    for (const auto &name:names) {
        ColorRGBA c;
        if (decode_color(name,c)) {
            c=adjust_color_for_rendering(c);
            result.push_back({c.r(),c.g(),c.b(),1.f});
        } else result.push_back({.72f,.81f,.88f,1.f});
    }
    return result;
}
Color filament_color(const Palette &colors, int index, float opacity) {
    Color c{.72f,.81f,.88f,opacity};
    if (index>=0 && index<int(colors.size())) c=colors[index];
    c[3]=opacity;
    return c;
}

// This canvas owns no Print pointers. The same shader clips the mesh, its
// separate support annotation, the completed paths and the draft.
const char *vertex = R"(#version 150
in vec3 position;
in vec4 ends;
uniform bool bead;
uniform mat4 projection;
uniform mat4 model;
out vec3 world;
void main() {
    if (bead) {
        // One compact instance per actual model extrusion. Expand in the
        // vertex shader instead of retaining millions of CPU-side prisms.
        const int corners[14]=int[14](0,1,2,3,7,1,5,0,4,2,6,7,4,5);
        int c=corners[gl_VertexID];
        vec2 delta=ends.zw-ends.xy;
        vec2 axis=length(delta)>1.e-6 ? normalize(delta) : vec2(1.,0.);
        float r=.5*position.y;
        vec2 xy=(c&1)!=0 ? ends.zw+axis*r : ends.xy-axis*r;
        xy+=vec2(-axis.y,axis.x)*((c&2)!=0 ? r : -r);
        world=vec3(xy,position.x-((c&4)!=0 ? 0. : position.z));
    } else world=(model*vec4(position,1.)).xyz;
    gl_Position = projection * vec4(world,1.);
})";
const char *fragment = R"(#version 150
in vec3 world;
uniform vec3 low, high;
uniform vec4 tint;
uniform bool shade, behind_wall;
out vec4 color;
void main() {
    if(any(lessThan(world,low)) || any(greaterThan(world,high))) discard;
    float light = 1.;
    if (shade) {
        vec3 n = normalize(cross(dFdx(world),dFdy(world)));
        light = .53 + .43 * abs(dot(n, normalize(vec3(-.4,-.55,.85)))) + .11 * n.z;
    }
    // Screen-space stripes show the actual intervening surface in the gaps.
    if (behind_wall && mod(gl_FragCoord.x + gl_FragCoord.y, 9.) >= 5.) discard;
    color = vec4(tint.rgb * light,tint.a);
})";

using Bead = std::array<float,7>;
struct Batch {
    GLuint vao = 0, vertices = 0, indices = 0;
    GLsizei count = 0;
    Batch() = default;
    Batch(const Batch&) = delete;
    ~Batch() {
        if (vao) glDeleteVertexArrays(1,&vao);
        if (vertices) glDeleteBuffers(1,&vertices);
        if (indices) glDeleteBuffers(1,&indices);
    }
    void upload(const GLShaderProgram &s, const std::vector<Vec3f> &points,
                const std::vector<Vec3i32> *faces = nullptr) {
        count = faces ? GLsizei(3*faces->size()) : GLsizei(points.size());
        if (!count) return;
        if (!vao) glGenVertexArrays(1,&vao);
        glBindVertexArray(vao);
        if (!vertices) glGenBuffers(1,&vertices);
        glBindBuffer(GL_ARRAY_BUFFER,vertices);
        glBufferData(GL_ARRAY_BUFFER,points.size()*sizeof(Vec3f),points.data(),GL_STATIC_DRAW);
        const auto attr = s.get_attrib_location("position");
        glVertexAttribPointer(attr,3,GL_FLOAT,GL_FALSE,sizeof(Vec3f),nullptr);
        glEnableVertexAttribArray(attr);
        if (faces) {
            if (!indices) glGenBuffers(1,&indices);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,indices);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER,faces->size()*sizeof(Vec3i32),faces->data(),GL_STATIC_DRAW);
        }
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER,0);
    }
    void mesh(const GLShaderProgram &s, const indexed_triangle_set &its) {
        upload(s,its.vertices,&its.indices);
    }
    void upload_beads(const GLShaderProgram &s, const std::vector<Bead> &beads) {
        count=GLsizei(beads.size());
        glGenVertexArrays(1,&vao);
        glBindVertexArray(vao);
        glGenBuffers(1,&vertices);
        glBindBuffer(GL_ARRAY_BUFFER,vertices);
        glBufferData(GL_ARRAY_BUFFER,beads.size()*sizeof(Bead),beads.data(),GL_STATIC_DRAW);
        for (bool ends:{true,false}) {
            GLuint attr=s.get_attrib_location(ends?"ends":"position");
            glVertexAttribPointer(attr,ends?4:3,GL_FLOAT,GL_FALSE,sizeof(Bead),
                                  ends ? nullptr : reinterpret_cast<void*>(4*sizeof(float)));
            glEnableVertexAttribArray(attr);
            glVertexAttribDivisor(attr,1);
        }
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER,0);
    }
    void draw_beads(GLShaderProgram &s,const Color &tint) const {
        s.set_uniform("tint",tint);
        s.set_uniform("shade",true);
        s.set_uniform("bead",true);
        glBindVertexArray(vao);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,14,count);
        glBindVertexArray(0);
        s.set_uniform("bead",false);
    }
    void draw(GLShaderProgram &s, const Color &tint, const Transform3d &matrix = Transform3d::Identity(),
              GLenum mode = GL_LINES) const {
        if (!count || tint[3] <= 0.f) return;
        s.set_uniform("model",matrix);
        s.set_uniform("tint",tint);
        s.set_uniform("shade",indices != 0 || mode == GL_TRIANGLES);
        glBindVertexArray(vao);
        if (indices) glDrawElements(GL_TRIANGLES,count,GL_UNSIGNED_INT,nullptr);
        else glDrawArrays(mode,0,count);
        glBindVertexArray(0);
    }
};

struct Surface {
    int object, instance, volume;
    ObjectID id, instance_id;
    Transform3d world, inverse;
    std::shared_ptr<const TriangleMesh> mesh;
    Batch solid, enforce, block;
    std::vector<std::pair<int,std::unique_ptr<Batch>>> painted;
    uint64_t paint_revision = 0;
    std::unique_ptr<AABBMesh> rays;
    std::unique_ptr<TriangleSelector> paint;
    std::future<std::unique_ptr<TriangleSelector>> warming;
    uint64_t revision = 0;
    ModelVolume &part() const { return *plater().model().objects[object]->volumes[volume]; }
    Surface(int o,int i,int v) : object(o),instance(i),volume(v) {
        auto *copy = plater().model().objects[o]->instances[i];
        id = part().id();
        instance_id = copy->id();
        mesh = part().mesh_ptr();
        world = copy->get_matrix()*part().get_matrix();
        world.translation() -= plate().get_origin();
        inverse = world.inverse();
    }
    const AABBMesh &tree() {
        // Prepare already indexes the original mesh. Do not keep a pointer
        // into GLVolume across frames, since undo may replace the volume.
        if (!rays) {
            if (auto *canvas = plater().get_view3D_canvas3D()) {
                for (const auto *v : canvas->get_volumes().volumes) {
                    if (!v || !v->mesh_raycaster) continue;
                    const auto &index = v->mesh_raycaster->get_aabb_mesh();
                    if (index.get_triangle_mesh() == &mesh->its) return index;
                }
            }
            BOOST_LOG_TRIVIAL(info) << "Support Engineering building fallback spatial index";
            rays = std::make_unique<AABBMesh>(*mesh,true);
        }
        return *rays;
    }
    void warm_selector() {
        if (paint || warming.valid()) return;
        // Only immutable geometry goes to the worker. Read the live support
        // annotation on the GUI thread when the first stroke actually hits.
        warming = std::async(std::launch::async, [source = mesh] {
            const auto start = Clock::now();
            auto result = std::make_unique<TriangleSelector>(*source);
            BOOST_LOG_TRIVIAL(info) << "Support Engineering prepare selector ms=" <<
                std::chrono::duration<float,std::milli>(Clock::now()-start).count();
            return result;
        });
    }
    TriangleSelector &selector() {
        if (!paint) {
            paint = warming.valid() ? warming.get() : std::make_unique<TriangleSelector>(*mesh);
            paint->deserialize(part().supported_facets.get_data(),false,Paint::BLOCKER);
            paint->acknowledge_model_paint();
        }
        return *paint;
    }
    void refresh_colors(GLShaderProgram &s) {
        auto &annotation=part().mmu_segmentation_facets;
        if (paint_revision==annotation.timestamp() && (solid.count || !painted.empty())) return;
        painted.clear();
        paint_revision=annotation.timestamp();
        if (annotation.empty()) {
            if (!solid.count) solid.mesh(s,mesh->its);
            return;
        }
        // Reuse Prepare's paged read-only color decoder. Never attach a
        // selector or write new color annotations to the original part.
        const auto pages=painted_surface_revision(annotation,mesh->its.indices.size());
        std::vector<std::vector<indexed_triangle_set>> chunks;
        if (pages && !pages->pages.empty()) {
            constexpr size_t step=65536/TriangleSelector::paint_page_size;
            chunks.resize((pages->pages.size()+step-1)/step);
            tbb::parallel_for(size_t(0),chunks.size(),[&](size_t i) {
                chunks[i]=painted_surface_chunk(*mesh,*pages,i*step,std::min((i+1)*step,pages->pages.size()));
            });
        } else {
            chunks.resize(1);
            annotation.get_facets(part(),chunks.front());
        }
        for (const auto &chunk:chunks) for (int i=0;i<int(chunk.size());++i)
            if (!chunk[i].indices.empty()) {
                auto &batch=painted.emplace_back(i,std::make_unique<Batch>());
                batch.second->mesh(s,chunk[i]);
            }
    }
    void draw_shell(GLShaderProgram &s,const Palette &colors,float alpha,bool muted) const {
        if (muted) {
            Color tint=water_model;
            tint[3]=alpha;
            if (painted.empty()) solid.draw(s,tint,world);
            for (const auto &entry:painted) entry.second->draw(s,tint,world);
            return;
        }
        const int base=std::max(1,part().extruder_id());
        if (painted.empty()) solid.draw(s,filament_color(colors,base-1,alpha),world);
        for (auto &[state,batch]:painted)
            batch->draw(s,filament_color(colors,(state?state:base)-1,alpha),world);
    }
    void refresh(GLShaderProgram &s) {
        auto &a = part().supported_facets;
        if (revision == a.timestamp()) return;
        if (paint) {
            // Keep topology and normals when restoring native project history.
            paint->deserialize(a.get_data(),true,Paint::BLOCKER);
            paint->acknowledge_model_paint();
        }
        revision = a.timestamp();
        if (a.empty()) { enforce.count = block.count = 0; return; }
        auto &sel = selector();
        enforce.mesh(s,sel.get_facets(Paint::ENFORCER));
        block.mesh(s,sel.get_facets(Paint::BLOCKER));
    }
};

struct View {
    Camera camera;
    Vec3d low = Vec3d::Constant(-1.e6), high = Vec3d::Constant(1.e6);
    bool bodies = true, transitions = true, interfaces = true, model = true;
    bool annotations = true, draft = true, marks = true, through = false, solo = false;
    bool sliced = true, overlap = false;
    float opacity = 1.f, support_alpha = .24f;
    bool types[4] = {false,true,false,false};
    int plane = 0;
    bool flip = false;
    bool contains(const Vec3d &p) const {
        return (p.array() >= low.array()).all() && (p.array() <= high.array()).all();
    }
    bool shown(const Segment &p) const {
        return p.is_interface ? interfaces : p.transition ? transitions : bodies;
    }
};
struct Hit {
    Surface *part = nullptr;
    Vec3d p = Vec3d::Zero();
    int face = -1;
    double distance = std::numeric_limits<double>::max();
};
struct Mark { int group, region; };
struct Spool { std::string name; int nozzle = 1; };
struct Frame {
    Vec2d mouse;
    int left = 0, w = 1, h = 1;
    Matrix4d projection, inverse;
    Vec3d project(const Vec3d &p) const {
        Vec4d a = projection*p.homogeneous();
        a /= a.w();
        return {left + (a.x()+1)*.5*w,(1-a.y())*.5*h,a.z()};
    }
    Vec3d unproject(const Vec2d &p,double z) const {
        const Vec4d v = inverse*Vec4d(2*(p.x()-left)/w-1,1-2*p.y()/h,z,1);
        return v.head<3>()/v.w();
    }
};
struct Analysis {
    Report report;
    std::map<int,std::vector<Bead>> deposits;
    std::vector<float> levels;
};
enum Target { Generated, ModelPaint, Volume, Inventory };
enum Brush { Disc, Sphere, Box, Connected, Smart };

using Draft::Mask;
namespace SB = Slic3r::SupportRemoval::SolubleBrush;
struct WaterIssue {
    Mask cells;
    Water::Access access=Water::Access::Uncertain;
    int patch=0;
};
using WaterIssues=std::vector<WaterIssue>;
struct Proposal {
    bool automatic=false;
    Binding binding=configured();
    int marker = -1, group = -1;
    Vec3d at = Vec3d::Zero();
    float reach = 4.f;
    float mouth = 4.f;
    Vec3d outward = Vec3d::Zero();
    bool walls = true, limited = false, open = false;
    std::vector<Draft::Gap> gaps;
    float back=8.f, span=16.f;
    Mask cells, added, trimmed;
};
struct DraftState {
    std::vector<Patch> patches;
    // Only automatic proposals await a decision. The last manual stroke
    // remains adjustable in Advanced, with real geometry in patches.
    std::shared_ptr<const Proposal> last_manual;
    uint64_t material_revision=0;
    std::shared_ptr<const Mask> accepted = std::make_shared<Mask>();
    std::vector<std::shared_ptr<const Proposal>> pending;
    int current = 0;
    bool all = false;
    bool editing(int i) const { return all || current==i; }
    bool mixed_selection() const {
        return all && std::any_of(pending.begin(),pending.end(),
            [&](const auto &p){ return !(p->binding==pending[current]->binding); });
    }
};
struct Session {
    GLCanvas3D *owner = nullptr;
    ObjectID plate_id;
    bool read_only = false, stale = false, ready = false, initialized = false;
    bool fit = true, save_view = false, linked = false;
    unsigned source_id = 0;
    Clock::time_point started;
    std::atomic<bool> cancel{false};
    std::future<Analysis> pending;
    Report report;
    SupportUse use;
    std::vector<int> nozzle_map;
    std::vector<Mark> marks;
    std::vector<float> layers;
    std::vector<std::unique_ptr<Surface>> surfaces, negatives;
    BoundingBoxf3 bounds;
    View view, previous;
    Frame screen;
    GLShaderProgram shader;
    Batch body, transition, interface_lines, highlight, draft, active_fill, other_fill, ghost;
    Batch soluble_paths[3];
    bool conventional=true, show_soluble=true;
    bool has_soluble_paths() const {
        return soluble_paths[0].count || soluble_paths[1].count || soluble_paths[2].count;
    }
    bool soluble(const Segment &p) const {
        return p.filament<use.slots.size() && use.slots[p.filament].soluble_candidate();
    }
    bool material_shown(const Segment &p) const {
        if (conventional==show_soluble) return conventional;
        return soluble(p) ? show_soluble : conventional;
    }
    bool shown(const Segment &p) const { return view.shown(p) && material_shown(p); }
    std::map<int,Batch> deposits;
    Palette slice_palette, project_palette;
    int saved_index=0;
    std::shared_ptr<const WaterIssues> water_issues;
    Batch issue_overlay, selected_overlay, uncertain_overlay;
    bool issue_dirty=false, water_xray=true;
    size_t issue_index=0;
    std::string fill_status, save_status;
    bool check_kept_fills();
    void locate_water_issue(size_t index);
    void water_controls();
    void save_fills(bool save_as, bool reslice=false);
    struct Totals {
        double total=0.,support=0.,tower=0.,flush=0.;
        size_t soluble_paths=0;
        unsigned changes=0, heads=0;
        bool unknown=false, pla=false;
    } costs;
    size_t cursor=0;
    bool batch_running=false, deferred_batch=false, advanced=false, auto_requested=false;
    std::string batch_status, batch_material;
    std::atomic<bool> cancel_suggest{false};
    std::future<Automatic::Result> suggesting;
    Automatic::Result batch;
    void clear_fills();
    Clock::time_point batch_started;
    std::vector<std::shared_ptr<const Proposal>> generated;
    Mask occupied;
    void summarize(const GCodeProcessorResult &result);
    void analyze_batch();
    void advance_batch();
    void stop_batch();
    void assignments();
    void guide();
    Color fill_color=unassigned_color, preview_color=unassigned_color;
    Batch covered[3];
    bool coverage_dirty=true, picking_gap=false;
    size_t covered_count=0;
    bool refresh_selection = false, refresh_draft = false;
    int selected = -1, group = -1, path = -1, selected_bay = 0;
    Vec3d anchor = Vec3d::Zero();
    bool has_anchor = false, whole = false;
    Target target = Generated;
    Brush tool[2] = {Disc, Sphere};
    bool box_through = false;
    Paint ink = Paint::ENFORCER;
    float radius = 4, angle = 30, depth = 5, height = 1;
    bool subtract = false, anchor_plane = false;
    int dragging = 0;
    bool orbit_gesture = false;
    bool left_dragged = false, volume_background = false, force_orbit = false;
    std::vector<float> depth_buffer;
    Vec2d down, last;
    std::vector<Vec2d> stroke;
    DraftState work;
    std::shared_ptr<const Mask> persisted=work.accepted;
    uint64_t material_clock=0, persisted_material=0;
    std::string draft_key;
    bool protected_data=false, refresh_tower=false;
    std::string location();
    void restore_project();
    void persist();
    void remove_cells(const Mask &removed);
    std::vector<DraftState> undo, redo;
    std::set<int> picks;
    bool slider_active = false, navigation = true, draft_history = false, picking_recess = false, multiple = false;
    float extent = 4, tallest = 0, manual_radius = 1.5f, search_span = 32.f;
    size_t proposed_count = 0;
    std::map<std::pair<int,int>,SB::Column> columns;
    const SB::Column &column(int x,int y);
    SB::Tip paint_tip=SB::Tip::Off;
    SB::Result brush_result=SB::Result::NoSpace;
    float paint_radius=1.5f, paint_depth=1.f;
    bool brush_clipped=false;
    bool painting_pva() const { return paint_tip!=SB::Tip::Off; }
    void paint_dab(const Vec2d &pixel);
    void paint_preview(const Vec2d &pixel);
    void finish_brush();
    Mask hover;
    // Shift is a temporary overlay on any 3D draft tool. Never change the
    // selected shape, work plane, proposal or paint mode to enter it.
    float erase_radius=1.5f;
    bool quick_stroke=false, quick_hover=false, quick_tool=false;
    Mask all_draft;
    void erase_dab(const Vec2d &pixel);
    void commit_erase();
    void clear_hover() {
        hover.clear(); ghost.count=0; preview_at={-1,-1};
        brush_result=SB::Result::NoSpace;
        brush_clipped=false;
    }
    Vec2d preview_at{-1,-1};
    bool blocked(Cell c);
    bool place(const Vec2d &pixel, Vec3d &at);
    void remember();
    void generate(Proposal &p);
    void suggest();
    void pick_recess(const Vec2d &pixel);
    void start_fill();
    void fill_controls();
    void apply_manual(std::shared_ptr<Proposal> p, bool replace);
    void pick_gap(const Vec2d &pixel);
    void update_coverage();
    void decide(bool accept);
    void review();
    void manual(bool commit);
    void upload_mask(Batch &batch, const Mask &cells);
    void reset_tool(bool keep_gap=false) {
        dragging=0; stroke.clear(); anchor_plane=false; picking_recess=false;
        if (!keep_gap) picking_gap=false;
        paint_tip=SB::Tip::Off;
        quick_stroke=quick_hover=quick_tool=false;
        clear_hover();
    }
    std::vector<Spool> stock;
    std::string message;
    float time_ms = 0;
    ~Session() {
        cancel = true;
        cancel_suggest = true;
        if (pending.valid()) pending.wait();
        if (suggesting.valid()) suggesting.wait();
    }
    void collect(bool registration_only=false);
    bool save_tower=false;
    Point tower_at{0,0};
    bool tower_offer=false;
    bool check_tower(bool accept);
    bool slice_fills(bool accept=false, bool saving=false);
    bool matches() const;
    void start(const GCodeProcessorResult &result);
    void poll();
    void render(int w,int h);
    void controls();
    void inspect();
    void tools();
    void inventory();
    void show_view();
    void focus(const Vec3d &a, const Vec3d &b);
    void choose(int i);
    void draw_marks(bool click);
    void input();
    void draw_scene();
    void select_paths();
    Hit hit(const Vec2d &pixel);
    Hit nearest(const Vec3d &at);
    void paint(const Hit &at, Brush brush, Paint state);
    void finish_paint(Surface &s);
    void update_volume();
    bool uses_draft_history() const { return target==Volume || (target==Generated && draft_history); }
    void history(bool forward);
    void load_stock();
    void save_stock();
    Region &region(int i) { const auto &m = marks[i]; return report.findings[m.group].regions[m.region]; }
    void notice(const std::string &text) { message = text; redraw(); }
};
std::unique_ptr<Session> session;

// Project slots describe material. A nozzle can carry different materials.
enum class Wall { Insoluble, Soluble, Uncertain };

std::vector<Wall> water_materials(Session &s,const std::vector<Binding> &stock)
{
    auto &bundle=*wxGetApp().preset_bundle;
    std::vector<Wall> result;
    result.reserve(s.surfaces.size());
    for (auto &surface:s.surfaces) {
        const auto &part=surface->part();
        const auto *obj=part.get_object();
        bool permanent=false,soluble=false,unknown=false;
        auto include=[&](int slot) {
            if (slot<=0 || size_t(slot)>bundle.filament_presets.size() || bundle.is_mixed_filament(slot-1))
                unknown=true;
            else if (std::any_of(stock.begin(),stock.end(),[slot](const Binding &b){ return b.slot==slot; }))
                soluble=true;
            else {
                const auto *preset=bundle.filaments.find_preset(bundle.filament_presets[slot-1],false);
                if (preset && preset->config.has("filament_type")) permanent=true;
                else unknown=true;
            }
        };
        // Use the slicer's own paint and feature assignments. A modifier
        // can change material within the part, but is never a separate wall.
        include(part.extruder_id());
        for (int id:part.get_extruders()) include(id);
        auto overrides=[&](const auto &config) {
            for (const char *key:{"extruder"})
                if (const auto *opt=config.option(key); opt && opt->getInt()>0) include(opt->getInt());
        };
        for (const auto &volume:obj->volumes)
            if (volume->is_modifier()) overrides(volume->config);
        for (const auto &range:obj->layer_config_ranges) overrides(range.second);
        result.push_back(unknown || permanent==soluble ? Wall::Uncertain :
                         soluble ? Wall::Soluble : Wall::Insoluble);
    }
    return result;
}

// A fill is a removable part in the FFF input, never a mesh added to
// Prepare or the 3MF model tree. Keep its IDs stable across identical
// apply() calls so camera changes do not invalidate the completed slice.
struct FillPlan {
    std::unique_ptr<Session> registration;
    std::string key, raw, error;
    std::vector<Binding> stock;
    std::vector<int> hosts, slots;
    std::vector<Wall> materials;
    std::unique_ptr<Model> geometry;
    std::shared_ptr<WaterIssues> issues;
};

std::string print_key(int index) { return "OrcaRP:SolubleGeometryV1_"+std::to_string(index); }

// The check describes the permanent part after removal from the plate.
// Soluble material can dissolve from any connected surface. A material
// assignment, an editing crop or a modifier is not a wall.
struct WaterScene {
    Session &s;
    std::vector<Surface*> walls;
    std::vector<double> inverse_scale;
    std::vector<bool> can_seal;
    bool closed;

    WaterScene(Session &session,const std::vector<Wall> &materials) : s(session), closed(s.negatives.empty()) {
        for (size_t i=0;i<s.surfaces.size();++i) {
            if (materials[i]==Wall::Soluble) continue;
            const auto &part=s.surfaces[i];
            walls.push_back(part.get());
            can_seal.push_back(materials[i]==Wall::Insoluble);
            const auto metric=(part->inverse.linear().transpose()*part->inverse.linear()).eval();
            const double scale=std::sqrt(metric.cwiseAbs().rowwise().sum().maxCoeff());
            inverse_scale.push_back(scale);
            const auto &stats=part->mesh->stats();
            closed=closed && stats.manifold() && stats.open_edges==0;
        }
    }
    // An upper bound on inverse stretch gives a lower bound on world
    // clearance, including non-uniform or mirrored instance transforms.
    double clearance(const Vec3d &p) const {
        double gap=std::numeric_limits<double>::infinity();
        for (size_t i=0;i<walls.size();++i) {
            auto &part=*walls[i];
            int face=-1;
            Vec3d foot;
            const Vec3d local=part.inverse*p;
            part.tree().squared_distance(local,face,foot);
            if (face<0 || !(inverse_scale[i]>0.)) return 0.;
            const double distance=(local-foot).norm()/inverse_scale[i];
            if (!std::isfinite(distance)) return 0.;
            gap=std::min(gap,distance);
        }
        return gap;
    }
    // Cover the whole segment with overlapping empty balls. A grazing
    // ray or an exhausted precision budget cannot certify a passage.
    bool clear_line(const Vec3d &p,const Vec3d &unit,double length) const {
        constexpr double tolerance=1.e-4; // mm, numerical guard
        double travelled=0.;
        for (int i=0;i<96;++i) {
            const double step=clearance(p+unit*travelled)-tolerance;
            if (!(step>0.)) return false;
            if (step>length-travelled) return true;
            travelled+=step;
        }
        return false;
    }
    static Vec3d sample(Cell c) {
        const auto p=Water::sample_position(c,Draft::pitch);
        return {p[0],p[1],p[2]};
    }
    bool exterior(Cell c,bool diagonals) const {
        const Vec3d p=sample(c);
        // A seed must have a path beyond the full mesh, even if it is
        // close to the bed or the edge of a search window.
        auto open=[&](const Vec3d &d) {
            double length=std::numeric_limits<double>::infinity();
            for (int k=0;k<3;++k) {
                if (d[k]==0.) continue;
                const double bound=d[k]<0. ? s.bounds.min[k] : s.bounds.max[k];
                length=std::min(length,(bound-p[k])/d[k]);
            }
            for (auto *part:walls) {
                const Vec3d dir=(part->inverse.linear()*d).normalized();
                if (part->tree().query_ray_hit(part->inverse*p,dir).is_hit()) return false;
            }
            return clear_line(p,d,std::max(0.,length)+.001);
        };
        for (int axis : {2,0,1})
            for (int sign : {-1,1})
                if (open(Vec3d::Unit(axis)*double(sign))) return true;
        if (diagonals)
            for (int x=-1;x<=1;++x)
                for (int y=-1;y<=1;++y)
                    for (int z=-1;z<=1;++z)
                        if (x*x+y*y+z*z>1 && open(Vec3d(x,y,z).normalized())) return true;
        return false;
    }
    bool connected(Cell a,Cell b) const {
        const Vec3d delta=sample(b)-sample(a);
        return clear_line(sample(a),delta.normalized(),delta.norm());
    }
    // A shared voxel face does not guarantee that the samples are on
    // the same side of a thin wall. Keep the manufacturing mask intact.
    bool joined(Cell a,Cell b) const {
        const auto p=Water::cell_position(a,Draft::pitch);
        const Vec3d start(p[0],p[1],p[2]);
        // Translation cancels in the displacement between the two samples.
        for (auto *part:walls) {
            const Vec3d edge=part->inverse.linear()*(center(b)-center(a));
            const auto hit=part->tree().query_ray_hit(part->inverse*start,edge.normalized());
            if (hit.is_hit() && hit.distance()<=edge.norm()+1.e-7) return false;
        }
        return true;
    }
    bool solid(Cell c) const {
        // The entire cube, including the column sampling offset, must
        // lie inside permanent material. Cuts or bad topology preclude
        // this negative proof. Session::blocked rejects negative print Z
        // for manufacturing, which does not restrict the water search.
        if (!closed || c[2]<0 || !s.blocked(c) ||
            clearance(center(c))<=Draft::pitch*std::sqrt(.75)+.001) return false;
        // Confirm the column result independently. A grazing ray or
        // unmatched hit on a single axis cannot prove enclosure.
        for (size_t i=0;i<walls.size();++i) {
            if (!can_seal[i]) continue;
            auto *part=walls[i];
            const Vec3d local=part->inverse*center(c);
            bool inside=true;
            for (int axis=0;axis<3;++axis) {
                const Vec3d dir=part->inverse.linear().col(axis).normalized();
                // The painting index can return both triangles sharing a
                // diagonal. Count coincident crossings once, locally.
                const auto hits=part->tree().query_ray_hits(local,dir);
                size_t crossings=0;
                double previous=-1.;
                for (const auto &hit:hits) {
                    if (!hit.is_hit()) return false;
                    if (hit.distance()!=previous) ++crossings;
                    previous=hit.distance();
                }
                if (crossings%2==0) {
                    inside=false;
                    break;
                }
            }
            if (inside) return true;
        }
        return false;
    }
};

// Merge vertical runs into watertight prisms. Adjacent sections are
// unioned on their actual slice planes, with no mesh boolean on the host.
TriangleMesh fill_mesh(const Mask &cells, const Transform3d &to_local)
{
    const auto cube=its_make_cube(1.,1.,1.);
    indexed_triangle_set out;
    for (auto it=cells.begin(); it!=cells.end();) {
        auto [x,y,z]=*it++;
        int top=z+1;
        while (it!=cells.end() && (*it)[0]==x && (*it)[1]==y && (*it)[2]==top) {
            ++top;
            ++it;
        }
        const int base=int(out.vertices.size());
        for (const auto &v:cube.vertices)
            out.vertices.emplace_back(float((x+v.x())*Draft::pitch),float((y+v.y())*Draft::pitch),
                                      float((z+(top-z)*v.z())*Draft::pitch));
        for (const auto &tri:cube.indices)
            out.indices.emplace_back(base+tri[0],base+tri[1],base+tri[2]);
    }
    TriangleMesh mesh(std::move(out));
    mesh.transform(to_local,true);
    return mesh;
}

std::string compile_fills(FillPlan &plan)
{
    auto &s=*plan.registration;
    if (s.protected_data || s.work.patches.empty() || s.location()!=plan.key)
        return _u8L("Soluble fills no longer match this plate. Review the current geometry in Support Engineering.");
    std::map<Cell,int> owners;
    for (const auto &patch:s.work.patches) {
        int slot=patch.binding.resolve(plan.stock);
        if (slot<=0)
            return _u8L("Choose a soluble filament below for the unassigned fills.");
        for (const auto &c:*patch.cells)
            if (owners.emplace(c,slot).first->second!=slot)
                return _u8L("Two soluble filaments overlap. Trim the overlap or assign the same filament.");
    }
    auto &objects=plater().model().objects;
    const Vec2d extent=plate().get_size();
    std::map<std::pair<int,int>,Mask> parts;
    const WaterScene water(s,plan.materials);
    size_t remaining_budget=196608;
    Mask remaining=*s.work.accepted;
    while (!remaining.empty()) {
        auto component=take_component(remaining,*remaining.begin());
        const auto hit=s.nearest(center(component.front()));
        if (!hit.part) return _u8L("No model surface was found near the soluble fill.");
        const int host=hit.part->object;
        auto *object=objects[host];
        if (object->instances.size()!=1)
            return _u8L("Make the filled copy an independent object first. Linked copies share the same geometry.");
        if (!object->instances.front()->is_printable())
            return _u8L("The object next to this fill is not printable. Check its position and visibility.");
        BoundingBoxf3 box;
        for (const Cell &c:component) {
            if (c[0]<0 || c[1]<0 || (c[0]+1)*Draft::pitch>extent.x() || (c[1]+1)*Draft::pitch>extent.y() ||
                c[2]<0 || center(c).z()>s.bounds.max.z()+Draft::pitch)
                return _u8L("Trim soluble fill outside the plate or above the model.");
            if (s.blocked(c))
                return _u8L("A fill crosses the model. Erase the overlap and review it again.");
            box.merge(center(c));
            parts[{host,owners.at(c)}].insert(c);
        }
        box.min.array()-=Draft::pitch/2;
        box.max.array()+=Draft::pitch/2;
        for (const auto &other:s.surfaces)
            if (other->object!=host && box.intersects(other->mesh->bounding_box().transformed(other->world)))
                return _u8L("The fill reaches another object's bounds. Separate the objects or trim the fill.");
        // Test the union of all strokes, including overlaps. A thin wall
        // can split a component for water without changing its print host.
        Mask regions(component.begin(),component.end());
        while (!regions.empty()) {
            auto mass=take_component(regions,*regions.begin(),[&](Cell a,Cell b){ return water.joined(a,b); });
            size_t allowance=std::min<size_t>(remaining_budget,32768);
            const auto initial=allowance;
            const auto access=Water::assess(mass,
                [&](Cell c,bool diagonals){ return water.exterior(c,diagonals); },
                [&](Cell a,Cell b){ return water.connected(a,b); },
                [&](Cell c){ return water.solid(c); },allowance);
            remaining_budget-=initial-allowance;
            if (access==Water::Access::Open) continue;
            if (!plan.issues) plan.issues=std::make_shared<WaterIssues>();
            auto &issue=plan.issues->emplace_back();
            issue.access=access;
            issue.cells.insert(mass.begin(),mass.end());
            for (const auto &patch:s.work.patches) {
                ++issue.patch;
                if (patch.cells->count(mass.front())) break;
            }
            BOOST_LOG_TRIVIAL(info) << "Support Engineering water check: fill " << issue.patch
                << " cells=" << mass.size() << (access==Water::Access::Sealed ? " sealed" : " uncertain");
        }
    }
    if (plan.issues)
        return (boost::format(_u8L("Water access needs review near fill %1%. Open Support Engineering and choose Find water path to see all problem areas.")) % plan.issues->front().patch).str();
    plan.geometry=std::make_unique<Model>();
    for (const auto &[key,cells]:parts) {
        const auto [host,slot]=key;
        Transform3d to_local=objects[host]->instances.front()->get_matrix().inverse();
        to_local.translate(plate().get_origin());
        auto *v=plan.geometry->add_object()->add_volume(fill_mesh(cells,to_local),ModelVolumeType::MODEL_PART,false);
        v->source.is_from_builtin_objects=true;
        v->set_material_id(fill_material);
        v->config.set("extruder",slot);
        v->name="Soluble fill";
        plan.hosts.push_back(host);
        plan.slots.push_back(slot);
    }
    BOOST_LOG_TRIVIAL(info) << "Support Engineering assembled sacrificial parts=" << parts.size() << " cells=" << owners.size();
    return {};
}

FillPlan cached;

FillPlan &fill_plan()
{
    const auto &key=metadata(print_key(plate().get_index()));
    const auto &raw=metadata(key);
    const auto stock=candidates();
    if (cached.registration && cached.key==key && cached.raw==raw && cached.stock==stock && cached.registration->matches() &&
        cached.materials==water_materials(*cached.registration,stock))
        return cached;
    cached=FillPlan{};
    cached.key=key;
    cached.raw=raw;
    cached.stock=stock;
    cached.registration=std::make_unique<Session>();
    cached.registration->collect(true);
    cached.materials=water_materials(*cached.registration,stock);
    cached.error=compile_fills(cached);
    // Retain only registration and shared geometry, not spatial indices or grids.
    cached.registration->columns.clear();
    cached.registration->work=DraftState{};
    cached.registration->persisted.reset();
    for (auto *group:{&cached.registration->surfaces,&cached.registration->negatives})
        for (auto &part:*group) part->rays.reset();
    return cached;
}

// Suggest an anchor only if the enlarged footprint no longer fits.
// Use the native estimate (including brim), the common reachable area,
// exclusions and the host hulls. Final slice validation still runs.
bool Session::check_tower(bool accept)
{
    auto &cfg=wxGetApp().preset_bundle->project_config;
    auto full=wxGetApp().preset_bundle->full_config();
    full.apply(*plate().config());
    if (!full.opt_bool("enable_prime_tower")) return true;
    const int index=plate().get_index();
    auto *xs=cfg.option<ConfigOptionFloats>("wipe_tower_x");
    auto *ys=cfg.option<ConfigOptionFloats>("wipe_tower_y");
    if (!xs || !ys || !plate().fff_print()) return true;
    const Point current(scaled(xs->get_at(index)),scaled(ys->get_at(index)));
    Vec3d pos,size;
    WipeTowerRelocation relocation;
    const auto ap=plate().estimate_wipe_tower_polygon(full,index,pos,size,0,false,&relocation);
    if (size.x()<=0. || size.y()<=0.) return true;
    Polygon footprint=ap.poly.contour;
    footprint.translate(-scaled(pos.x()),-scaled(pos.y()));
    footprint.rotate(Geometry::deg2rad(full.opt_float("wipe_tower_rotation_angle")));
    auto reachable=plate().fff_print()->get_extruder_shared_printable_polygon();
    if (reachable.empty()) return true; // Let native validation describe the problem.
    Polygons obstacles;
    const auto origin=plate().get_origin();
    for (const auto &exclude:plate().get_exclude_areas()) {
        const Vec3d a=exclude.min-origin,b=exclude.max-origin;
        obstacles.emplace_back(Polygon({{scaled(a.x()),scaled(a.y())},{scaled(b.x()),scaled(a.y())},
                                        {scaled(b.x()),scaled(b.y())},{scaled(a.x()),scaled(b.y())}}));
    }
    for (const auto &part:surfaces) {
        const auto *obj=plater().model().objects[part->object];
        auto *instance=obj->instances[part->instance];
        if (!instance->is_printable()) continue;
        auto hull=obj->convex_hull_2d(instance->get_matrix());
        hull.translate(-scaled(origin.x()),-scaled(origin.y()));
        const auto *brim=obj->config.get().option("brim_width");
        const double margin=std::max(0.,double(brim?brim->getFloat():full.opt_float("brim_width")));
        polygons_append(obstacles,offset(hull,float(scaled(margin+1.))));
    }
    auto fits=[&](const Point &at) {
        Polygon p=footprint;
        p.translate(at);
        if (!diff(Polygons{p},reachable).empty() || !intersection(Polygons{p},obstacles).empty()) return false;
        p.translate(scaled(origin.x()),scaled(origin.y()));
        return !plate().imex_hull_violates(p);
    };
    if (fits(current)) return true;
    const BoundingBox bed=get_extents(reachable),box=get_extents(footprint);
    std::optional<Point> proposed;
    for (double margin:{5.,1.,0.}) {
        const Point pad(scaled(margin),scaled(margin));
        const Point low=bed.min-box.min+pad, high=bed.max-box.max-pad;
        if (low.x()>high.x() || low.y()>high.y()) continue;
        auto point=nearest_clear_wipe_tower_anchor(BoundingBox(low,high),footprint,obstacles,current);
        if (point && fits(*point)) { proposed=point; break; }
    }
    if (!proposed) {
        tower_offer=false;
        notice(_u8L("No clear prime tower position found. Make room on the plate or adjust the tower settings."));
        return false;
    }
    const double x=unscaled(proposed->x()),y=unscaled(proposed->y());
    if (!accept || !tower_offer || *proposed!=tower_at) {
        tower_at=*proposed;
        tower_offer=true;
        notice(wxString::Format(_L("The prime tower now needs about %.1f x %.1f mm with its brim. Suggested position X %.2f, Y %.2f mm."),
            unscaled(box.size().x()),unscaled(box.size().y()),x,y).ToStdString(wxConvUTF8));
        return false;
    }
    ConfigOptionFloat new_x(x),new_y(y);
    xs->set_at(&new_x,index,0);
    ys->set_at(&new_y,index,0);
    plater().set_plater_dirty(true);
    tower_offer=false;
    return true;
}

void Session::locate_water_issue(size_t index)
{
    if (!water_issues || index>=water_issues->size()) return;
    issue_index=index;
    water_xray=true;
    const auto &issue=water_issues->at(index);
    saved_index=issue.patch-1;
    issue_dirty=true;
    BoundingBoxf3 bounds_mm;
    for (const auto &cell:issue.cells) bounds_mm.merge(center(cell));
    focus(bounds_mm.min,bounds_mm.max);
    fit=false;
    view.draft=true;
    view.low.setConstant(-1.e6);
    view.high.setConstant(1.e6);
}

bool Session::check_kept_fills()
{
    persist();
    if (read_only || protected_data || work.patches.empty() || !matches()) {
        notice(_u8L("Reopen the editable plate to check accepted fills."));
        return false;
    }
    const auto &plan=fill_plan();
    water_issues=plan.issues;
    if (water_issues) {
        fill_status.clear();
        reset_tool();
        target=Generated;
        navigation=true;
        advanced=false;
        message.clear();
        locate_water_issue(0);
    } else {
        issue_overlay.count=selected_overlay.count=uncertain_overlay.count=0;
        fill_status=plan.error.empty() ? _u8L("Water can reach all fills off the plate. Check supports in Preview.") : plan.error;
    }
    redraw();
    return plan.error.empty();
}

// Run the native project dialog outside the ImGui frame. Check the active
// workspace and revision again after any modal dialog, including a cancelled save.
void Session::save_fills(bool save_as, bool reslice)
{
    persist();
    if (reslice && !work.patches.empty() && !check_kept_fills()) return;
    wxGetApp().CallAfter([canvas=owner,source=this,revision=work.accepted,material=work.material_revision,save_as,reslice] {
        auto unchanged=[&] {
            return active(canvas) && session.get()==source && source->matches() &&
                source->work.accepted==revision && source->work.material_revision==material;
        };
        if (!unchanged() || !wxGetApp().mainframe) return;
        auto *frame=wxGetApp().mainframe;
        // Save dialogs and thumbnail rendering finish outside a render pass.
        // Request a real canvas update even if the pointer is now stationary.
        canvas->set_as_dirty();
        canvas->request_extra_frame();
        if (save_as ? frame->can_save_as() : frame->can_save()) {
            const int result=plater().save_project(save_as);
            if (!unchanged()) return;
            if (result!=wxID_YES) {
                source->save_status=_u8L("Save did not complete. Your edits are still here.");
                redraw();
                return;
            }
        } else if (save_as || !frame->can_save_as() || plater().is_project_dirty() ||
                   plater().get_project_filename(".3mf").IsEmpty()) {
            source->save_status=_u8L("Use Save as to write a project copy.");
            redraw();
            return;
        }
        canvas->set_as_dirty();
        canvas->request_extra_frame();
        source->save_status=_u8L("Project saved.");
        redraw();
        if (reslice) {
            source->slice_fills(false,true);
            if (unchanged() && source->tower_offer) source->save_tower=true;
        }
    });
}

// Only a synchronous grouping dialog opened by Save and reslice may
// write back a changed map. Never carry that permission to a later slice.
struct GroupingSave {
    const ObjectID plate_id;
    const wxString file;
    static inline const GroupingSave *current = nullptr;
    const GroupingSave *previous = current;
    GroupingSave(ObjectID id, const wxString &path) : plate_id(id), file(path) { current=this; }
    ~GroupingSave() { current=previous; }
};

bool Session::slice_fills(bool accept, bool saving)
{
    persist();
    if (!work.patches.empty()) {
        if (read_only || protected_data || !matches()) {
            notice(_u8L("Cannot build fills on this reference. Reopen the editable plate."));
            return false;
        }
        refresh_tower=true;
        save_tower=false;
        save_metadata(print_key(plate().get_index()),location());
        if (!check_kept_fills() || !check_tower(accept)) return false;
        plate().update_slice_result_valid_state(false);
    }
    const auto expected_plate=plate_id;
    const auto path=saving ? plater().get_project_filename(".3mf") : wxString{};
    leave();
    wxGetApp().CallAfter([expected_plate,path] {
        if (!wxGetApp().mainframe || !wxGetApp().plater() || plate().id()!=expected_plate) return;
        if (!path.empty() && path!=plater().get_project_filename(".3mf")) return;
        const GroupingSave save(expected_plate,path);
        // Draft-only edits live in project metadata. They need not mark the
        // regular model dirty. Apply them before evaluating any previous error.
        auto *ui=wxGetApp().plater();
        ui->exit_gizmo();
        fall_back_from_convenience_mode(ui,&plate(),false);
        ui->update(false,true);
        bool fits=false,invalid=false;
        ui->validate_current_plate(fits,invalid);
        if (!fits || invalid) return;
        // Clearing imported fills can resolve a plate error without changing
        // any model volumes. The first update can still see the old invalid
        // flag. Synchronize the background result with the validated plate
        // before posting Slice. Never clear a failed validation by hand.
        if (!ui->plate_validation_error(plate().get_index()).empty()) {
            ui->update(false,true);
            if (!plate().can_slice() || !ui->plate_validation_error(plate().get_index()).empty()) return;
        }
#ifdef __linux__
        const bool force_map=selected_printer_shows_filament_map();
#else
        const bool force_map=false;
#endif
        if (!try_pop_up_before_slice(false,ui,&plate(),force_map) || plate().id()!=expected_plate) return;
        wxPostEvent(ui,SimpleEvent(EVT_GLTOOLBAR_SLICE_PLATE));
        wxGetApp().mainframe->select_tab(TAB_ID_PREVIEW);
    });
    return true;
}


std::string Session::location()
{
    if (!draft_key.empty()) return draft_key;
    // Plate-frame registration, including cuts. Never reuse transient ObjectID
    // values across 3MF imports. Compute this lazily once per geometry revision.
    uint64_t fingerprint=14695981039346656037ULL;
    auto add=[&](int64_t value) { fingerprint=(fingerprint^uint64_t(value))*1099511628211ULL; };
    for (const auto *group_ptr:{&surfaces,&negatives}) {
        add(group_ptr->size());
        for (const auto &s:*group_ptr) {
            const auto &its=s->mesh->its;
            add(its.vertices.size());
            add(its.indices.size());
            for (int i=0;i<3;++i)
                for (int j=0;j<4;++j) add(std::llround(s->world.matrix()(i,j)*10000.));
            for (const auto &v:its.vertices)
                for (int i=0;i<3;++i) add(std::llround(v[i]*1000.));
            for (const auto &face:its.indices)
                for (int i=0;i<3;++i) add(face[i]);
        }
    }
    draft_key="OrcaRP:DraftPlate"+std::to_string(plate().get_index())+"_"+std::to_string(fingerprint);
    return draft_key;
}

void Session::restore_project()
{
    if (read_only || surfaces.empty()) return;
    const auto &info=plater().model().model_info;
    if (!info) return;
    const auto prefix="OrcaRP:DraftPlate"+std::to_string(plate().get_index())+"_";
    auto it=info->metadata_items.lower_bound(prefix);
    if (it==info->metadata_items.end() || it->first.rfind(prefix,0)!=0) return;
    const auto &raw=metadata(location());
    if (raw.empty()) {
        notice(_u8L("The plate geometry changed. Previous drafts are kept separately. Analyze the current slice."));
        return;
    }
    try {
        const auto data=Json::parse(raw);
        if (data.at("version")!=1 || data.at("pitch")!=Draft::pitch || !data.at("patches").is_array())
            throw std::invalid_argument("Draft format");
        DraftState loaded;
        auto visible=std::make_shared<Mask>();
        std::set<std::string> ids;
        size_t remaining=2000000; // Bound expansion of imported runs before allocating render buffers.
        for (const auto &record:data.at("patches")) {
            Patch p=Review::restore(record,remaining);
            if (!ids.insert(p.uid).second) throw std::invalid_argument("Duplicate draft ID");
            visible->insert(p.cells->begin(),p.cells->end());
            loaded.patches.push_back(std::move(p));
        }
        loaded.accepted=visible;
        work=std::move(loaded);
        persisted=work.accepted;
        refresh_draft=true;
        BOOST_LOG_TRIVIAL(info) << "Support Engineering restored patches=" << work.patches.size() << " cells=" << visible->size();
    } catch (const std::exception &) {
        protected_data=true;
        notice(_u8L("Cannot read the saved drafts. The original data is preserved. Edits are temporary."));
    }
}

void Session::persist()
{
    if (read_only || protected_data || (work.accepted==persisted && work.material_revision==persisted_material)) return;
    if (work.patches.empty()) save_metadata(location(),{});
    else {
        Json patches=Json::array();
        for (const auto &p:work.patches) patches.push_back(Review::encode(p));
        save_metadata(location(),Json{{"version",1},{"pitch",Draft::pitch},{"patches",std::move(patches)}}.dump());
    }
    persisted=work.accepted;
    persisted_material=work.material_revision;
    water_issues.reset();
    issue_overlay.count=selected_overlay.count=uncertain_overlay.count=0;
    save_status.clear();
    issue_dirty=false;
    save_tower=false;
    fill_status.clear();
    tower_offer=false;
    refresh_tower=true;
    save_metadata(print_key(plate().get_index()),work.patches.empty()?std::string{}:location());
    plate().update_slice_result_valid_state(false);
    // The buttons beside the workspace follow at once: printing the previous slice would leave out this change.
    wxGetApp().CallAfter([] {
        if (auto *frame = wxGetApp().mainframe) frame->update_slice_print_status(MainFrame::eEventPlateUpdate);
    });
    BOOST_LOG_TRIVIAL(info) << "Support Engineering retained patches=" << work.patches.size() << " cells=" << work.accepted->size();
}

void Session::remove_cells(const Mask &removed)
{
    for (auto &p:work.patches) {
        if (std::none_of(removed.begin(),removed.end(),[&](Cell c){ return p.cells->count(c); })) continue;
        auto kept=std::make_shared<Mask>(*p.cells);
        for (Cell c:removed) kept->erase(c);
        p.cells=kept;
    }
    work.patches.erase(std::remove_if(work.patches.begin(),work.patches.end(),
        [](const Patch &p){return p.cells->empty();}),work.patches.end());
}

std::string patch_id()
{
    return boost::uuids::to_string(boost::uuids::random_generator()());
}

void Session::collect(bool registration_only) {
    plate_id = plate().id();
    read_only = plater().only_gcode_mode() || plater().using_exported_file() || !wxGetApp().is_editor();
    if (!read_only) {
        auto &objects = plater().model().objects;
        for (int o = 0; o < int(objects.size()); ++o) {
            auto &obj = *objects[o];
            for (int i = 0; i < int(obj.instances.size()); ++i) {
                if (!plate().contain_instance(o,i)) continue;
                for (int v = 0; v < int(obj.volumes.size()); ++v) {
                    if (obj.volumes[v]->mesh().empty()) continue;
                    if (obj.volumes[v]->is_negative_volume()) {
                        negatives.emplace_back(std::make_unique<Surface>(o,i,v));
                        continue;
                    }
                    if (!obj.volumes[v]->is_model_part()) continue;
                    auto &s = *surfaces.emplace_back(std::make_unique<Surface>(o,i,v));
                    bounds.merge(s.mesh->bounding_box().transformed(s.world));
                }
            }
        }
    }
    if (!bounds.defined) bounds = BoundingBoxf3(Vec3d::Zero(),Vec3d(100,100,100));
    if (registration_only) { restore_project(); return; }
    view.camera = plater().get_camera();
    view.camera.enable_update_config_on_type_change(false);
    view.camera.set_scene_box(bounds);
    height = float(bounds.center().z());
    load_stock();
    restore_project();
}

bool Session::matches() const {
    if (plate_id != plate().id()) return false;
    if (read_only) return plater().only_gcode_mode() || plater().using_exported_file() || !wxGetApp().is_editor();
    const auto &objects = plater().model().objects;
    size_t n = 0, cuts = 0;
    for (int o = 0; o < int(objects.size()); ++o) {
        auto &obj = *objects[o];
        for (int i = 0; i < int(obj.instances.size()); ++i) {
            if (!plate().contain_instance(o,i)) continue;
            for (int v = 0; v < int(obj.volumes.size()); ++v) {
                const auto &part = *obj.volumes[v];
                if (part.mesh().empty() || (!part.is_model_part() && !part.is_negative_volume())) continue;
                auto &items=part.is_model_part()?surfaces:negatives;
                auto &index=part.is_model_part()?n:cuts;
                if (index >= items.size()) return false;
                auto &s = *items[index++];
                Transform3d world = obj.instances[i]->get_matrix()*part.get_matrix();
                world.translation() -= plate().get_origin();
                if (s.object != o || s.instance != i || s.volume != v || s.id != part.id() ||
                    s.instance_id != obj.instances[i]->id() || s.mesh != part.mesh_ptr() ||
                    !s.world.matrix().isApprox(world.matrix())) return false;
            }
        }
    }
    return n == surfaces.size() && cuts==negatives.size();
}

void Session::summarize(const GCodeProcessorResult &result)
{
    const auto &stats=result.print_statistics;
    costs={};
    costs.changes=stats.total_filament_changes;
    costs.heads=stats.total_extruder_changes;
    bool pla=false, other=false;
    for (size_t i=0;i<use.slots.size();++i) {
        const auto &s=use.slots[i];
        auto volume=[&](const auto &map) {
            auto it=map.find(i);
            return it==map.end() ? 0. : it->second;
        };
        if (volume(stats.model_volumes_per_extruder)>0.) {
            if (s.material=="PLA") pla=true;
            else other=true;
        }
        if (s.soluble_candidate()) costs.soluble_paths+=s.supports();
        if (s.material!="PVA") continue;
        if (i>=result.filament_densities.size() || !(result.filament_densities[i]>0)) {
            costs.unknown=true;
            continue;
        }
        const double grams=result.filament_densities[i]*.001;
        costs.total+=grams*volume(stats.total_volumes_per_extruder);
        costs.support+=grams*volume(stats.support_volumes_per_extruder);
        costs.tower+=grams*volume(stats.wipe_tower_volumes_per_extruder);
        costs.flush+=grams*volume(stats.flush_per_filament);
    }
    costs.pla=pla && !other;
    costs.unknown |= use.mapping_uncertain || use.slots.empty() || stats.total_volumes_per_extruder.empty();
    BOOST_LOG_TRIVIAL(info) << "Support Engineering PVA_g=" << costs.total << " support=" << costs.support
        << " tower=" << costs.tower << " flush=" << costs.flush << " changes=" << costs.changes << " heads=" << costs.heads;
}

void Session::analyze_batch()
{
    if (read_only || stale || !ready || surfaces.empty() || batch_running) return;
    if (!plate().is_slice_result_valid() || plater().is_background_process_slicing()) return;
    const auto *source=plate().get_slice_result();
    if (!source || source->id!=source_id || source->support_use.stale) { stale=true; return; }
    if (suggesting.valid()) {
        if (suggesting.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready) {
            owner->schedule_extra_frame(45);
            return;
        }
        suggesting={};
    }
    deferred_batch=false;
    batch_status.clear();
    batch_material=metadata(default_key);
    batch_started=Clock::now();
    cancel_suggest=false;
    try {
        // Only an immutable copy crosses the thread boundary. No pointers into
        // the live plate, the current model or its render buffers.
        suggesting=std::async(std::launch::async,[this,in=snapshot(*source),stock=use]() mutable {
            return Automatic::suggest(std::move(in),stock,cancel_suggest);
        });
        batch_running=true;
        redraw();
    } catch (const std::exception &e) { notice(e.what()); }
}

void Session::advance_batch()
{
    if (!batch_running) return;
    if (stale || !ready) { stop_batch(); return; }
    if (suggesting.valid()) {
        if (suggesting.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready) {
            owner->schedule_extra_frame(45);
            return;
        }
        try { batch=suggesting.get(); }
        catch (const std::exception &e) { stop_batch(); notice(e.what()); return; }
        occupied=*work.accepted;
        for (const auto &p:work.pending)
            if (!p->automatic) occupied.insert(p->cells.begin(),p->cells.end());
    }

    // Never offer a partial cut if it conflicts with a wall or another fill.
    // Keep live mesh checks on the canvas thread and yield between candidates.
    const auto start=Clock::now();
    while (cursor<batch.fills.size()) {
        auto &cells=batch.fills[cursor++];
        if (!cells.empty() && std::none_of(cells.begin(),cells.end(),
            [&](Cell c){return occupied.count(c) || blocked(c);})) {
            auto p=std::make_shared<Proposal>();
            p->automatic=true;
            p->at=center(*cells.begin());
            p->cells=std::move(cells);
            occupied.insert(p->cells.begin(),p->cells.end());
            generated.push_back(std::move(p));
        }
        if (Clock::now()-start>std::chrono::milliseconds(8)) { redraw(); return; }
    }
    BOOST_LOG_TRIVIAL(info) << "Support Engineering after dissolution groups=" << batch.groups
        << " constrained=" << batch.constrained << " candidates=" << batch.fills.size()
        << " proposals=" << generated.size() << " soluble_base=" << batch.soluble_base
        << " soluble_interface=" << batch.soluble_interface << " uncertain=" << batch.uncertain
        << " batch_ms=" << std::chrono::duration<double,std::milli>(Clock::now()-batch_started).count();
    if (batch.uncertain)
        batch_status=_u8L("Could not verify the sliced paths or materials. Check Preview.");
    else if (generated.empty())
        batch_status=_u8L("No extra PVA suggested. Check tight spots in Preview.");
    else
        batch_status=_u8L("Check the highlighted support before applying.");
    if (!batch.soluble_interface && !batch.soluble_base && !generated.empty()) {
        // Advice never changes settings. Only recommend a material switch
        // when the remaining support actually needs local intervention.
        const auto advice=Review::recommend(batch.constrained,generated.size(),batch.groups,costs.pla);
        if (advice==Review::Advice::PVA)
            batch_status+=" "+_u8L("A PVA interface may help. Reslice to compare.");
        else if (advice==Review::Advice::PETG)
            batch_status+=" "+_u8L("A PETG interface may release from PLA. Check compatibility.");
    }
    if (batch.soluble_interface)
        batch_status=_u8L("Soluble interface excluded.")+" "+batch_status;
    if (batch.soluble_base)
        batch_status=_u8L("Soluble base excluded.")+" "+batch_status;

    auto &items=work.pending;
    const auto automatic=[](const auto &p){ return p->automatic; };
    if (!generated.empty() || std::any_of(items.begin(),items.end(),automatic)) {
        remember();
        items.erase(std::remove_if(items.begin(),items.end(),automatic),items.end());
        work.current=generated.empty()?0:int(items.size());
        work.all=false;
        items.insert(items.end(),generated.begin(),generated.end());
        view.draft=true;
    }
    stop_batch();
    redraw();
}

void Session::stop_batch()
{
    cancel_suggest=true;
    batch_running=false;
    batch={};
    cursor=0;
    generated.clear();
    occupied.clear();
}

void Session::clear_fills()
{
    if (protected_data) { notice(_u8L("The saved fills could not be read. They were left untouched.")); return; }
    stop_batch();
    auto_requested=deferred_batch=false;
    batch_status.clear();
    reset_tool();
    target=Generated;
    advanced=false;
    navigation=true;
    if (work.patches.empty() && work.pending.empty()) {
        notice(_u8L("There are no fills on this plate."));
        return;
    }
    remember();
    work=DraftState{};
    saved_index=0;
    persist();
    notice(_u8L("All fills cleared on this plate. Undo brings them back."));
}

void Session::start(const GCodeProcessorResult &result) {
    stop_batch();
    deferred_batch=auto_requested;
    batch_status.clear();
    advanced=read_only;
    started = Clock::now();
    auto input = snapshot(result);
    use = result.support_use;
    summarize(result);
    nozzle_map = result.filament_maps;
    source_id = result.id;
    slice_palette=palette(result.extruder_colors.empty()?plater().get_extruder_colors_from_plater_config(&result):result.extruder_colors);
    pending = std::async(std::launch::async,[this,in = std::move(input)]() mutable {
        Analysis a;
        std::map<int,size_t> counts;
        for (const auto &p:in.paths) if (!p.support) ++counts[p.filament];
        for (auto [slot,n]:counts) a.deposits[slot].reserve(n);
        for (const auto &p : in.paths) {
            if (cancel) return Analysis{};
            if (a.levels.empty() || a.levels.back() != p.z) a.levels.push_back(p.z);
            if (!p.support) a.deposits[p.filament].push_back({p.x,p.y,p.x2,p.y2,p.z,p.width,p.height});
        }
        std::sort(a.levels.begin(),a.levels.end());
        a.levels.erase(std::unique(a.levels.begin(),a.levels.end()),a.levels.end());
        a.report = analyze(std::move(in),cancel);
        return a;
    });
}

void Session::poll() {
    if (!pending.valid()) return;
    if (pending.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
        owner->schedule_extra_frame(45);
        return;
    }
    try {
        Analysis a = pending.get();
        if (cancel || a.report.cancelled) return;
        report = std::move(a.report);
        layers = std::move(a.levels);
        std::vector<Vec3f> lines[3], soluble_lines[3];
        if (surfaces.empty()) bounds = BoundingBoxf3();
        deposits.clear();
        for (auto &[slot,paths]:a.deposits) {
            if (surfaces.empty()) for (const auto &p:paths) {
                bounds.merge(Vec3d(p[0],p[1],p[4]));
                bounds.merge(Vec3d(p[2],p[3],p[4]));
            }
            if (glVertexAttribDivisor) deposits[slot].upload_beads(shader,paths);
            else {
                std::vector<Vec3f> lines;
                for (auto &p:paths) {
                    lines.emplace_back(p[0],p[1],p[4]);
                    lines.emplace_back(p[2],p[3],p[4]);
                }
                deposits[slot].upload(shader,lines);
            }
        }
        a.deposits.clear();
        coverage_dirty=true;
        marks.clear();
        for (int g = 0; g < int(report.findings.size()); ++g) {
            const auto &f = report.findings[g];
            for (int r = 0; r < int(f.regions.size()); ++r) marks.push_back({g,r});
            for (const auto &p : f.paths) {
                tallest = std::max(tallest,p.height);
                auto &v = (soluble(p) ? soluble_lines : lines)[p.is_interface ? 2 : p.transition ? 1 : 0];
                v.emplace_back(p.x,p.y,p.z);
                v.emplace_back(p.x2,p.y2,p.z);
                bounds.merge(Vec3d(p.x,p.y,p.z));
                bounds.merge(Vec3d(p.x2,p.y2,p.z));
            }
        }
        if (!bounds.defined) bounds = BoundingBoxf3(Vec3d::Zero(),Vec3d(100,100,100));
        view.camera.set_scene_box(bounds);
        if (surfaces.empty()) fit = true;
        body.upload(shader,lines[0]);
        transition.upload(shader,lines[1]);
        interface_lines.upload(shader,lines[2]);
        for (int i=0;i<3;++i) soluble_paths[i].upload(shader,soluble_lines[i]);
        ready = true;
        // Only refresh a batch that the user actually requested.
        time_ms = std::chrono::duration<float,std::milli>(Clock::now()-started).count();
        BOOST_LOG_TRIVIAL(info) << "Support Engineering groups=" << report.findings.size()
            << " regions=" << marks.size() << " capture+analysis+upload_ms=" << time_ms;
    } catch (const std::exception &e) { notice(e.what()); }
}

// RP-style screen-space picking, with separate hit sets for surface and
// deposited paths. Geometry is transformed into plate coordinates once.
Hit Session::hit(const Vec2d &pixel) {
    Hit best;
    if (!view.model) return best;
    const Vec3d start = screen.unproject(pixel,-1), end = screen.unproject(pixel,1);
    for (auto &v : surfaces) {
        const Vec3d eye = v->inverse*start;
        const Vec3d dir = (v->inverse*end-eye).normalized();
        auto h = v->tree().query_paint_surface(eye,dir,std::numeric_limits<double>::max(),
            [&](size_t,const Vec3d &q) { return view.contains(v->world*q); });
        if (!h.is_hit()) continue;
        const Vec3d q = v->world*h.position();
        const double d = (q-start).norm();
        if (d < best.distance) best = {v.get(),q,h.face(),d};
    }
    return best;
}

Hit Session::nearest(const Vec3d &at) {
    Hit best;
    for (auto &v : surfaces) {
        int face = -1;
        Vec3d local;
        v->tree().squared_distance(v->inverse*at,face,local);
        if (face < 0) continue;
        const Vec3d q = v->world*local;
        const double d = (q-at).norm();
        if (d < best.distance) best = {v.get(),q,face,d};
    }
    return best;
}

void Session::focus(const Vec3d &a,const Vec3d &b) {
    if (!save_view) { previous = view; save_view = true; }
    Vec3d pad = Vec3d::Constant(std::max(3.,radius*1.2));
    view.camera.zoom_to_box(BoundingBoxf3(a-pad,b+pad),1.4);
    redraw();
}

void Session::choose(int i) {
    if (!multiple && !ImGui::GetIO().KeyShift) picks.clear();
    if (!picks.erase(i)) picks.insert(i);
    else if (picks.empty()) {
        selected=group=path=-1; has_anchor=false; refresh_selection=true; redraw(); return;
    } else i=*picks.rbegin();
    selected = i;
    group = marks[i].group;
    path = int(region(i).path);
    has_anchor = true;
    anchor = point(region(i).point);
    whole = false;
    refresh_selection = true;
    redraw();
}

void Session::select_paths() {
    refresh_selection = false;
    std::vector<Vec3f> lines;
    if (group >= 0) {
        const auto &f = report.findings[group];
        const Vec3d d = Vec3d::Constant(extent);
        Vec3d lo = anchor-d, hi = anchor+d;
        if (selected >= 0) {
            lo = point(region(selected).low)-d;
            hi = point(region(selected).high)+d;
        }
        for (const auto &p : f.paths) {
            if (!shown(p)) continue;
            Vec3d a(p.x,p.y,p.z), b(p.x2,p.y2,p.z);
            // Clip the local proposal to its extent, including long beads.
            if (!whole) {
                double t0 = 0, t1 = 1;
                Vec3d dir = b-a;
                for (int j=0; j<3; ++j) {
                    if (dir[j] == 0) {
                        if (a[j] < lo[j] || a[j] > hi[j]) t0 = 2;
                    } else {
                        double t = (lo[j]-a[j])/dir[j], u = (hi[j]-a[j])/dir[j];
                        t0 = std::max(t0,std::min(t,u));
                        t1 = std::min(t1,std::max(t,u));
                    }
                }
                if (t0 > t1) continue;
                b = a+t1*dir;
                a += t0*dir;
            }
            lines.push_back(a.cast<float>());
            lines.push_back(b.cast<float>());
        }
    }
    highlight.upload(shader,lines);
}

void explain(const std::string &text);
std::string region_help(Region::Kind kind) {
    switch (kind) {
    case Region::Delicate: return _u8L("Thin contact. A model sample near a support appears narrow. Check for fragile details before levering the support.");
    case Region::Constricted: return _u8L("Tight clearance. Model geometry obstructs all four sampled sideways directions. Inspect for trapped branches. Rotation or breakaway may still work.");
    case Region::Attachment: return _u8L("Attachment. A support sample lies near the model. Inspect these possible contact points for a place to start removal.");
    default: return _u8L("Group only. Show a representative location for a connected support with no localized findings. This does not guarantee easy removal.");
    }
}
void Session::draw_marks(bool click) {
    if (water_issues) return;
    if (!conventional && !(show_soluble && has_soluble_paths())) {
        if (click && !read_only) notice(_u8L("Support paths are hidden. Choose Add PVA / Soluble Fill to fill a gap."));
        return;
    }
    auto *dl = ImGui::GetForegroundDrawList();
    const auto &mouse = screen.mouse;
    const float r = ImGui::GetFontSize()*.30f;
    std::vector<std::pair<double,int>> hits;
    bool depth_read = false;
    int hovered=-1;
    auto visible = [&](const Vec3d &q) {
        if (!q.allFinite() || q.z() < -1. || q.z() > 1. || q.x() < screen.left || q.x() >= screen.left+screen.w || q.y() < 0 || q.y() >= screen.h) return false;
        if (view.through) return true;
        float z = 1;
        const int x = int(q.x()), y = screen.h-1-int(q.y());
        if (marks.size() > 32 && view.marks) {
            // Avoid a synchronous GPU round trip for each of hundreds of
            // visible-only markers. Read just the active viewport once.
            if (!depth_read) {
                depth_buffer.resize(size_t(screen.w)*screen.h);
                glReadPixels(screen.left,0,screen.w,screen.h,GL_DEPTH_COMPONENT,GL_FLOAT,depth_buffer.data());
                depth_read = true;
            }
            z = depth_buffer[size_t(y)*screen.w+(x-screen.left)];
        } else glReadPixels(x,y,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,&z);
        return (q.z()+1)*.5 <= z+.0001;
    };
    dl->PushClipRect(ImVec2(float(screen.left),0),ImVec2(float(screen.left+screen.w),float(screen.h)),true);
    if (view.marks) {
        for (int i=0; i<int(marks.size()); ++i) {
            const auto &m = marks[i];
            const auto &loc = region(i);
            const auto &p = report.findings[m.group].paths[loc.path];
            if (!view.types[loc.kind] || !shown(p) || !view.contains(point(loc.point)) ||
                (view.solo && m.group != group)) continue;
            Vec3d q = screen.project(point(loc.point));
            if (!visible(q)) continue;
            if (click && (q.head<2>()-mouse).norm() < 2*r) hits.emplace_back(q.z(),i);
            if (target==Generated && !picking_recess && !dragging && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) &&
                (q.head<2>()-mouse).norm()<r*1.5) hovered=i;
            ImVec2 c(float(q.x()),float(q.y()));
            ImU32 color = ImGui::ColorConvertFloat4ToU32(colors[loc.kind]);
            dl->AddCircleFilled(c,r+1.5f,IM_COL32(13,26,38,235));
            if (loc.kind == Region::Constricted)
                dl->AddTriangleFilled({c.x,c.y-r},{c.x-r,c.y+r*.8f},{c.x+r,c.y+r*.8f},color);
            else dl->AddCircleFilled(c,r,color);
            if (picks.count(i)) dl->AddCircle(c,r*1.8f,IM_COL32_WHITE,24,2.5f);
        }
    }
    auto cross = [&](const Vec3d &p,ImU32 col) {
        if (!view.contains(p)) return;
        const Vec3d q = screen.project(p);
        if (!visible(q)) return;
        const float x = float(q.x()), y = float(q.y());
        dl->AddLine({x-9,y},{x+9,y},col,2);
        dl->AddLine({x,y-9},{x,y+9},col,2);
        dl->AddCircle({x,y},11,col,24,1.8f);
    };
    if (target!=Volume && has_anchor && group>=0 && shown(report.findings[group].paths[path])) {
        if (group >= 0 && view.marks && report.findings[group].exposed)
            cross(point(report.findings[group].grip),IM_COL32(38,247,208,255));
        if (selected < 0) cross(anchor,IM_COL32_WHITE);
        if (target == Generated && work.pending.empty() && !surfaces.empty() && view.model && view.contains(anchor)) {
            Hit h = nearest(anchor);
            if (h.part && view.contains(h.p)) {
                Vec3d q = screen.project(h.p);
                dl->AddCircle({float(q.x()),float(q.y())},float(view.camera.get_zoom()*radius),IM_COL32(255,198,95,230),48,2);
            }
        }
    }
    dl->PopClipRect();
    if (hovered>=0) explain(region_help(region(hovered).kind)+"\n"+_u8L("Click to select. Shift-click to combine findings."));
    if (!click) return;
    if (!hits.empty()) {
        std::sort(hits.begin(),hits.end());
        auto it = std::find_if(hits.begin(),hits.end(),[&](auto t){ return t.second == selected; });
        if (!view.through || it == hits.end() || ++it == hits.end()) it = hits.begin();
        choose(it->second);
        return;
    }
    // Exact screen distance to a path, evaluated on click only.
    double best = 2.;
    int gbest = -1, pbest = -1;
    Vec3d best_pos;
    for (int g=0; g<int(report.findings.size()); ++g) {
        if (view.solo && group != g) continue;
        const auto &paths = report.findings[g].paths;
        for (int i=0; i<int(paths.size()); ++i) {
            const auto &p = paths[i];
            if (!shown(p) || p.z < view.low.z() || p.z > view.high.z()) continue;
            const Vec3d a(p.x,p.y,p.z), b(p.x2,p.y2,p.z);
            const Vec3d u = screen.project(a), v = screen.project(b);
            const Vec2d d = (v-u).head<2>();
            const double t = std::clamp((mouse-u.head<2>()).dot(d)/std::max(1.e-10,d.squaredNorm()),0.,1.);
            const Vec3d q = u+(v-u)*t;
            const double dist = (q.head<2>()-mouse).norm();
            if (dist > r || q.z() >= best) continue;
            const Vec3d pick = screen.unproject(q.head<2>(),q.z());
            if (!view.contains(pick) || !visible(q)) continue;
            best = q.z();
            best_pos = pick;
            gbest = g;
            pbest = i;
        }
    }
    if (gbest < 0) {
        notice(read_only ? _u8L("Click a marker or a visible support path.") :
            _u8L("Choose Add PVA / Soluble Fill above to fill a gap. Click a marker to inspect a support."));
        return;
    }
    selected = -1;
    picks.clear();
    group = gbest;
    path = pbest;
    anchor = best_pos;
    has_anchor = true;
    whole = false;
    refresh_selection = true;
    redraw();
}

void Session::finish_paint(Surface &s) {
    auto &sel = s.selector();
    if (!sel.model_paint_changed()) { notice(_u8L("No change to support paint.")); return; }
    draft_history=false;
    plater().take_snapshot(_u8L("Paint supports in Support Engineering"));
    if (!s.part().supported_facets.set(sel)) return;
    sel.acknowledge_model_paint();
    s.revision = s.part().supported_facets.timestamp();
    s.enforce.mesh(shader,sel.get_facets(Paint::ENFORCER));
    s.block.mesh(shader,sel.get_facets(Paint::BLOCKER));
    plater().get_partplate_list().invalidate_painted_object(s.object,s.part().get_object()->instances.size());
    stale = ready || pending.valid();
    wxGetApp().obj_list()->update_info_items(s.object);
    plater().schedule_background_process();
    view.annotations = true;
    notice(_u8L("Support paint changed. Slice when ready."));
}

void Session::paint(const Hit &at, Brush brush, Paint state) {
    if (plater().is_background_process_slicing()) {
        notice(_u8L("A slice is running. Finish or cancel it before painting."));
        return;
    }
    if (!at.part || !view.contains(at.p) || !view.model) {
        notice(_u8L("Show the model and choose a surface inside the section."));
        return;
    }
    auto &s = *at.part;
    if (s.part().get_object()->instances.size() > 1 && !linked) {
        notice(_u8L("This part shares paint. Enable linked copies or separate the instance in Prepare."));
        return;
    }
    auto &sel = s.selector();
    Transform3d linear = s.world;
    linear.translation().setZero();
    TriangleSelector::ClippingPlane clip;
    const Vec3f local = (s.inverse*at.p).cast<float>();
    if (view.plane) {
        const int k = view.plane-1;
        const double sign = view.flip ? -1 : 1;
        clip.normal = (sign*s.world.linear().row(k).transpose()).cast<float>();
        clip.offset = float(sign*((view.flip ? view.low[k] : view.high[k])-s.world.translation()[k]));
    }
    // Keep the region mask independent of MMU segmentation. The mask also
    // constrains fills when more than one physical section is active.
    std::shared_ptr<TriangleSelector::FacetMask> mask;
    const auto &its = s.mesh->its;
    const bool clipped = view.plane || view.low.z() > -1.e6 || view.high.z() < 1.e6;
    if (clipped || brush == Box) {
        mask = std::make_shared<TriangleSelector::FacetMask>(its.indices.size());
        auto lo = down.cwiseMin(screen.mouse).eval(), hi = down.cwiseMax(screen.mouse).eval();
        for (size_t i = 0; i < its.indices.size(); ++i) {
            const auto &t = its.indices[i];
            const Vec3d q = s.world*((its.vertices[t[0]]+its.vertices[t[1]]+its.vertices[t[2]])/3.f).cast<double>();
            if (!view.contains(q)) continue;
            if (brush == Box) {
                const Vec3d pix = screen.project(q);
                if ((pix.head<2>().array()<lo.array()).any() || (pix.head<2>().array()>hi.array()).any()) continue;
                if (!box_through) {
                    const Hit visible = hit(pix.head<2>());
                    if (visible.part != &s || visible.face != int(i)) continue;
                }
            }
            mask->set(i);
        }
        sel.set_paint_region(mask);
    }
    if (brush == Connected || brush == Smart) {
        if (brush == Connected)
            sel.bucket_fill_select_triangles(local,at.face,clip,-1.f,true,true);
        else
            sel.seed_fill_select_triangles(local,at.face,linear,clip,angle,0.f,Vec3f::UnitZ(),true);
        sel.seed_fill_apply_on_triangles(state);
        sel.seed_fill_unselect_all_triangles();
    } else if (brush == Box) {
        for (size_t i=mask->find_first(); i<mask->size(); i=mask->find_next(i))
            sel.set_facet(int(i),state);
    } else {
        auto dab = [&](const Hit &h) {
            if (h.part != &s) return;
            auto cursor = TriangleSelector::SinglePointCursor::cursor_factory(
                (s.inverse*h.p).cast<float>(),(s.inverse*view.camera.get_position()).cast<float>(),radius,
                brush == Disc ? TriangleSelector::CIRCLE : TriangleSelector::SPHERE,s.world,clip);
            sel.select_patch(h.face,std::move(cursor),state,linear,true);
        };
        dab(at);
        for (const auto &p : stroke) dab(hit(p));
    }
    sel.set_paint_region(nullptr);
    finish_paint(s);
}

// Draft cells are half a millimetre in the local plate frame. A finite edit
// envelope bounds the flood. Its edge is never evidence of water access.
// Sample a column once in plate coordinates. Cut only the matching instance.
// A section in the viewport must not silently truncate the underlying edit.
const SB::Column &Session::column(int x,int y) {
    auto [it,fresh]=columns.try_emplace({x,y});
    if (fresh) {
        const auto p=Water::cell_position({x,y,0},Draft::pitch);
        const Vec3d start(p[0],p[1],bounds.min.z()-1.);
        using Intervals=std::vector<std::pair<double,double>>;
        auto sample=[&](Surface &s) {
            Intervals spans;
            const Vec3d dir=(s.inverse.linear()*Vec3d::UnitZ()).normalized();
            auto hits=s.tree().query_ray_hits(s.inverse*start,dir);
            for (size_t i=0;i<hits.size();i+=2) {
                const double a=(s.world*hits[i].position()).z();
                const double b=i+1<hits.size()?(s.world*hits[i+1].position()).z():bounds.max.z();
                spans.emplace_back(a,b);
            }
            return spans;
        };
        for (auto &v:surfaces) {
            auto spans=sample(*v);
            for (auto &cut:negatives) {
                if (spans.empty() || cut->object!=v->object || cut->instance!=v->instance) continue;
                for (auto [lo,hi]:sample(*cut)) {
                    Intervals next;
                    for (auto [a,b]:spans) {
                        if (a<lo) next.emplace_back(a,std::min(lo,b));
                        if (b>hi) next.emplace_back(std::max(hi,a),b);
                    }
                    spans.swap(next);
                }
            }
            it->second.insert(it->second.end(),spans.begin(),spans.end());
        }
        SB::merge_intervals(it->second);
    }
    return it->second;
}

bool Session::blocked(Cell c) {
    if (c[2]<0) return true;
    const double z=Draft::middle(c[2]);
    for (auto [a,b]:column(c[0],c[1])) if (a<=z && z<=b) return true;
    return false;
}

void Session::remember() {
    undo.push_back(work);
    work.last_manual.reset();
    redo.clear();
    draft_history=true;
    refresh_draft=true;
    preview_at={-1,-1};
    redraw();
}

void Session::generate(Proposal &p) {
    if (p.automatic) return;
    const auto start=Clock::now();
    Draft::Point3 origin{p.at.x(),p.at.y(),p.at.z()};
    auto solid=[&](Cell c){return blocked(c);};
    Draft::Suggestion fill;
    if (!p.gaps.empty()) {
        // The build plate clips manual brush strokes, but is never a model wall.
        auto wall=[&](Cell c){return c[2]>=0 && blocked(c);};
        for (const auto &gap:p.gaps) {
            auto patch=Draft::fill_gap(gap,p.reach,p.mouth,p.back,p.span,wall);
            if (patch.cells.empty() || (!fill.cells.empty() && !Draft::touches(fill.cells,patch.cells)))
                fill.opening_limited=true;
            fill.cells.merge(patch.cells);
        }
    } else if (p.group<0) {
        Draft::Point3 dir{p.outward.x(),p.outward.y(),p.outward.z()};
        fill=Draft::recess(origin,dir,p.reach,p.mouth,solid,p.walls);
    } else {
        auto beads=Draft::footprints(report.findings[p.group].paths,origin,p.reach,tallest);
        fill=Draft::propose(beads,origin,p.reach,solid,p.walls);
    }
    p.cells=std::move(fill.cells);
    p.limited=fill.opening_limited;
    p.open=fill.open_site;
    p.cells.insert(p.added.begin(),p.added.end());
    for (auto c:p.trimmed) p.cells.erase(c);
    BOOST_LOG_TRIVIAL(info) << "Support Engineering suggestion group=" << p.group+1
        << " cells=" << p.cells.size() << " ms=" << std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}

void Session::start_fill()
{
    if (read_only) { notice(_u8L("Open an editable model to add a soluble fill.")); return; }
    if (surfaces.empty()) { notice(_u8L("Add a model to this plate before filling a gap.")); return; }
    if (batch_running) stop_batch();
    deferred_batch=false;
    reset_tool();
    target=Volume;
    advanced=false;
    navigation=picking_gap=view.model=view.draft=true;
    subtract=false;
    message.clear();
    redraw();
}

void Session::apply_manual(std::shared_ptr<Proposal> p, bool replace)
{
    // Do not steal existing cells or their filament. Regenerating the
    // latest stroke may shrink it but must never shrink an older owner.
    auto next=std::make_shared<Mask>(*work.accepted);
    if (replace)
        for (Cell c:*work.patches.back().cells) next->erase(c);
    for (auto i=p->cells.begin();i!=p->cells.end();)
        if (!next->insert(*i).second) i=p->cells.erase(i);
        else ++i;
    if (p->cells.empty()) {
        notice(_u8L("No new space here. Try another spot."));
        return;
    }
    if (!slider_active) remember();
    auto cells=std::shared_ptr<const Mask>(p,&p->cells);
    if (replace) work.patches.back().cells=cells;
    else work.patches.push_back({patch_id(),p->binding,cells});
    saved_index=int(work.patches.size())-1;
    work.last_manual=std::move(p);
    work.accepted=std::move(next);
    refresh_draft=view.draft=true;
    message.clear();
    persist();
}

void Session::pick_gap(const Vec2d &pixel) {
    if (!view.model) { notice(_u8L("The model is hidden. Enable Model under Visibility and sections.")); return; }
    const Vec3d a=screen.unproject(pixel,-1);
    const Vec3d dir=(screen.unproject(pixel,1)-a).normalized();
    const Hit h=hit(pixel);
    double start=0., end=h.distance;
    for (int k=0;k<3;++k) {
        const double lo=std::max(bounds.min[k],view.low[k]);
        const double hi=std::min(bounds.max[k],view.high[k]);
        if (std::abs(dir[k])<1.e-10) {
            if (a[k]<lo || a[k]>hi) end=-1.;
        } else {
            double t=(lo-a[k])/dir[k], u=(hi-a[k])/dir[k];
            start=std::max(start,std::min(t,u));
            end=std::min(end,std::max(t,u));
        }
    }
    if (end<start) {
        notice(_u8L("Outside the visible model. Aim inside an opening, or reset the section cuts."));
        return;
    }
    const Vec3d front=a+start*dir;
    auto solid=[&](Cell c){return c[2]>=0 && blocked(c);};
    auto gap=Draft::find_gap({front.x(),front.y(),front.z()},{dir.x(),dir.y(),dir.z()},end-start,search_span,solid);
    if (!gap.span) {
        notice(h.part ?
            _u8L("No gap before this surface. Rotate the model and click the space between two walls.") :
            _u8L("No two walls found within the search width. Click closer to the opening or increase Search gap."));
        return;
    }
    auto p=std::make_shared<Proposal>();
    const auto current=work.last_manual && work.last_manual->binding==p->binding ? work.last_manual : nullptr;
    if (current && !current->gaps.empty()) {
        p->reach=current->reach;
        p->mouth=current->mouth;
        p->back=current->back;
        p->span=std::max(current->span,float(gap.span));
    } else {
        // Start locally, particularly between fingers and along seams. The
        // full wall-to-wall column still fits a wide, off-centre pick.
        p->reach=std::max(extent,float(gap.span*.5));
        p->mouth=3.f;
        p->back=4.f;
        p->span=std::max(4.f,float(gap.span*1.35));
    }
    p->at=center(gap.seed);
    p->gaps.push_back(gap);
    generate(*p);
    if (p->cells.empty()) { notice(_u8L("The gap is too narrow or blocked at this point. Click a wider part of the opening.")); return; }
    const bool join=current && !current->gaps.empty() && Draft::touches(current->cells,p->cells);
    if (join) {
        p->binding=current->binding;
        p->gaps.insert(p->gaps.begin(),current->gaps.begin(),current->gaps.end());
        p->trimmed=current->trimmed;
        p->added=current->added;
        if (p->span!=current->span) generate(*p);
        else {
            p->cells.insert(current->cells.begin(),current->cells.end());
            for (const auto &c:p->trimmed) p->cells.erase(c);
        }
        if (p->cells==current->cells) {
            notice(_u8L("Already covered. Click farther along the gap.")); return;
        }
    }
    apply_manual(std::move(p),join);
}

void Session::pick_recess(const Vec2d &pixel) {
    const Hit h=hit(pixel);
    if (!h.part) { notice(_u8L("Click the visible inner wall of the recess.")); return; }
    auto p=std::make_shared<Proposal>();
    p->at=h.p;
    p->outward=(screen.unproject(pixel,-1)-screen.unproject(pixel,1)).normalized();
    p->reach=extent;
    p->mouth=.75f*extent;
    generate(*p);
    if (p->cells.empty()) { notice(_u8L("No free samples at this depth. Try another face or viewing angle.")); return; }
    apply_manual(std::move(p),false);
    reset_tool();
    target=Volume;
    navigation=view.draft=true;
}

void Session::suggest() {
    if (group<0 || !has_anchor || read_only) { notice(_u8L("First pick a support path or marker.")); return; }
    std::vector<std::shared_ptr<const Proposal>> staged;
    int empty=0;
    auto add=[&](int i, int g, const Vec3d &pos) {
        for (const auto &p:work.pending)
            if (p->group==g && p->at.isApprox(pos)) return;
        auto p=std::make_shared<Proposal>();
        p->marker=i; p->group=g; p->at=pos; p->reach=extent;
        generate(*p);
        if (!p->cells.empty()) staged.push_back(p);
        else ++empty;
    };
    if (picks.empty()) add(selected,group,anchor);
    else for (int i:picks) add(i,marks[i].group,point(region(i).point));
    if (!staged.empty()) {
        remember();
        work.current=int(work.pending.size());
        work.all=staged.size()>1 && work.pending.empty();
        work.pending.insert(work.pending.end(),staged.begin(),staged.end());
        reset_tool();
        target=Volume;
        multiple=false;
        navigation=true;
        subtract=false;
        view.draft=true;
        message.clear();
    } else if (!empty) notice(_u8L("Already in the review list."));
    if (empty) notice(_u8L("Some seeds have no free support samples here. Pick an adjacent path or increase extent."));
}

void Session::decide(bool accept) {
    if (accept && (stale || !plate().is_slice_result_valid() || plater().is_background_process_slicing())) {
        notice(_u8L("Reslice before applying suggestions. Your existing fills stay in place."));
        return;
    }
    if (work.pending.empty()) return;
    if (accept) {
        for (int i=0;i<int(work.pending.size());++i)
            if (work.editing(i) && work.pending[i]->cells.empty()) {
                notice(_u8L("An empty preview cannot add material. Adjust it or reject it."));
                return;
            }
    }
    remember();
    auto saved=accept ? std::make_shared<Mask>(*work.accepted) : nullptr;
    for (int i=int(work.pending.size())-1;i>=0;--i) if (work.editing(i)) {
        const auto &cells=work.pending[i]->cells;
        if (accept) {
            saved->insert(cells.begin(),cells.end());
            work.patches.push_back({patch_id(),work.pending[i]->binding,std::make_shared<Mask>(cells)});
        }
        work.pending.erase(work.pending.begin()+i);
    }
    if (accept) work.accepted=saved;
    work.current=std::max(0,std::min(work.current,int(work.pending.size())-1));
    work.all=false;
    reset_tool(picking_gap);
    navigation=true;
    message.clear();
}

bool Session::place(const Vec2d &pixel,Vec3d &out) {
    const Vec3d a=screen.unproject(pixel,-1), b=screen.unproject(pixel,1);
    if (anchor_plane) {
        if (std::abs(b.z()-a.z())<1.e-8) return false;
        out=a+(b-a)*((height-a.z())/(b.z()-a.z()));
        return out.allFinite();
    }
    auto h=hit(pixel);
    // Pick the draft itself when trimming. Step through its visible bounds
    // along the view ray so subtraction does not snap to a rear model wall.
    if (subtract && view.draft) {
        auto contains=[&](Cell c) {
            if (work.pending.empty()) return work.accepted->count(c)!=0;
            for (int i=0;i<int(work.pending.size());++i)
                if (work.editing(i) && work.pending[i]->cells.count(c)) return true;
            return false;
        };
        const Vec3d dir=(b-a).normalized();
        double limit=(b-a).norm();
        if (h.part && !view.through) limit=std::min(limit,h.distance);
        for (double d=0.;d<limit;d+=Draft::pitch*.45) {
            Vec3d q=a+d*dir;
            if (!view.contains(q) || !contains(cell(q))) continue;
            out=q;
            // Add seats a sphere on the model surface. Reuse that centre
            // for a thin, continuous coat so a matching Subtract stroke
            // doesn't leave a ring. Never jump a void to a rear wall.
            if (tool[1]==Sphere && h.part && h.distance>=d && h.distance-d<=manual_radius) {
                bool backed=true;
                for (double t=d+Draft::pitch*.25;t<h.distance;t+=Draft::pitch*.25)
                    if (!contains(cell(a+t*dir))) { backed=false; break; }
                if (backed) out=h.p;
            }
            return true;
        }
    }
    if (!h.part) return false;
    out=h.p;
    return true;
}

void Session::erase_dab(const Vec2d &pixel) {
    if (!view.draft || all_draft.empty()) return;
    const Vec3d a=screen.unproject(pixel,-1), delta=screen.unproject(pixel,1)-a;
    const Vec3d ray=delta.normalized();
    // Unlike the manual plane tools, a miss must never snap to a model wall.
    if (water_issues && water_xray) {
        const auto &region=water_issues->at(issue_index).cells;
        const auto first=center(*region.begin());
        const double near_t=std::max(0.,(first-a).dot(ray)-bounds.size().norm());
        const double far_t=std::min(delta.norm(),(first-a).dot(ray)+bounds.size().norm());
        for (double t=near_t;t<far_t;t+=Draft::pitch*.4) {
            const Vec3d pos=a+t*ray;
            if (!view.contains(pos) || !region.count(cell(pos))) continue;
            Draft::erase_patch(region,cell(pos),erase_radius,[](Cell){return true;},hover);
            return;
        }
    }
    const double limit=std::min(delta.norm(),hit(pixel).distance);
    for (double t=0;t<limit;t+=Draft::pitch*.4) {
        const Vec3d q=a+t*ray;
        if (!view.contains(q)) continue;
        const Cell seed=cell(q);
        if (!all_draft.count(seed)) continue;
        Draft::erase_patch(all_draft,seed,erase_radius,[&](Cell c){
            for (int k=0;k<3;++k)
                if ((c[k]+1)*Draft::pitch<=view.low[k] || c[k]*Draft::pitch>view.high[k]) return false;
            return true;
        },hover);
        return;
    }
}

void Session::commit_erase() {
    const bool recheck=bool(water_issues);
    if (hover.empty()) {
        notice(_u8L("No fill here. Drag over a visible fill."));
        return;
    }
    // Update every owner of an overlapping voxel in one history entry.
    // This also keeps the erased portion out of later slider regenerations.
    remember();
    auto affected=[&](const Mask &cells) {
        return std::any_of(hover.begin(),hover.end(),[&](Cell c){return cells.count(c)!=0;});
    };
    if (affected(*work.accepted)) {
        auto kept=std::make_shared<Mask>(*work.accepted);
        for (Cell c:hover) kept->erase(c);
        remove_cells(hover);
        work.accepted=kept;
    }
    for (int i=int(work.pending.size())-1;i>=0;--i) {
        if (!affected(work.pending[i]->cells)) continue;
        auto p=std::make_shared<Proposal>(*work.pending[i]);
        for (Cell c:hover) if (p->cells.erase(c)) {
            p->trimmed.insert(c);
            p->added.erase(c);
        }
        if (!p->cells.empty()) work.pending[i]=p;
        else {
            work.pending.erase(work.pending.begin()+i);
            if (i<work.current || work.current==int(work.pending.size()))
                work.current=std::max(0,work.current-1);
        }
    }
    if (work.pending.size()<2) work.all=false;
    message.clear();
    persist();
    if (recheck && !work.patches.empty()) check_kept_fills();
}

void Session::paint_dab(const Vec2d &pixel)
{
    if (brush_result==SB::Result::TooLarge) return;
    const Hit h=hit(pixel);
    if (!h.part || h.face<0) return;
    const auto &mesh=h.part->mesh->its;
    const auto &indices=mesh.indices[h.face];
    SB::Face face;
    for (int i=0;i<3;++i) face[i]=h.part->world*mesh.vertices[indices[i]].cast<double>();
    Vec3d normal=(face[1]-face[0]).cross(face[2]-face[0]);
    if (normal.squaredNorm()<1.e-20) return;
    normal.normalize();
    // Orient after transforming the face, including mirrored instances.
    if (normal.dot(screen.unproject(pixel,-1)-h.p)<0.) normal=-normal;
    const Vec2d size=plate().get_size();
    const auto free=[&](Cell c) {
        if (c[0]<0 || c[1]<0 || c[2]<0 || (c[0]+1)*Draft::pitch>size.x() ||
            (c[1]+1)*Draft::pitch>size.y() || center(c).z()>bounds.max.z()+Draft::pitch) {
            brush_clipped=true;
            return false;
        }
        return view.contains(center(c)) && !blocked(c);
    };
    const SB::Stamp stamp{paint_tip,h.p,normal,face,paint_radius,paint_depth};
    Mask dab;
    brush_result=SB::stamp(stamp,free,[&](int x,int y) -> const SB::Column & {
        return column(x,y);
    },dab);
    for (Cell c:dab)
        if (!work.accepted->count(c)) hover.insert(c);
    if (hover.size()>SB::max_cells) brush_result=SB::Result::TooLarge;
    if (brush_result==SB::Result::TooLarge) hover.clear();
}

void Session::paint_preview(const Vec2d &pixel)
{
    const bool pressed=dragging==1 && ImGui::IsMouseClicked(0);
    if (!pressed && (pixel-preview_at).squaredNorm()<=.01) return;
    if (!dragging || pressed) {
        clear_hover();
        paint_dab(pixel);
    } else {
        // Only sample the new segment. Keep one preview and one undo
        // record even if a fast stroke crosses several mouse frames.
        const double spacing=paint_tip==SB::Tip::Triangle ? Draft::pitch*.5 : paint_radius*.4;
        const double step=std::max(1.,view.camera.get_zoom()*spacing);
        const Vec2d delta=pixel-last;
        const int count=std::max(1,int(std::ceil(delta.norm()/step)));
        for (int i=1;i<=count && brush_result!=SB::Result::TooLarge;++i)
            paint_dab(last+delta*(double(i)/count));
        last=pixel;
    }
    preview_at=pixel;
    if (hover.empty()) ghost.count=0;
    else upload_mask(ghost,hover);
    redraw();
}

void Session::finish_brush()
{
    if (brush_result==SB::Result::TooLarge)
        notice(_u8L("This stroke is too large to preview. Try a shorter stroke or a smaller brush."));
    else if (hover.empty()) {
        if (brush_result==SB::Result::NoRoof)
            notice(_u8L("No open space under this surface. Click an overhang or use Circle to coat the surface."));
        else if (brush_result==SB::Result::Added)
            notice(_u8L("This area already has a fill."));
        else
            notice(_u8L("No room here. Try a wider brush or rotate to expose the surface."));
    } else if (protected_data)
        notice(_u8L("The saved fills could not be read. They were left untouched."));
    else {
        // A primary brush always creates a manual fill, even while an
        // automatic suggestion is selected. Existing owners keep their cells.
        auto next=std::make_shared<Mask>(*work.accepted);
        next->insert(hover.begin(),hover.end());
        remember();
        work.patches.push_back({patch_id(),configured(),std::make_shared<Mask>(std::move(hover))});
        saved_index=int(work.patches.size())-1;
        work.accepted=std::move(next);
        view.draft=true;
        message.clear();
        persist();
        if (brush_clipped) notice(_u8L("The stroke was trimmed at the plate or height limit."));
    }
    clear_hover();
}

void Session::manual(bool commit) {
    const auto brush=tool[1];
    const double r=manual_radius;
    Mask cells;
    auto apply=[&](const Vec3d &seed,Vec3d half) {
        Mask eligible;
        Cell closest{};
        double distance=std::numeric_limits<double>::max();
        Cell lo=cell(seed-half), hi=cell(seed+half);
        for (int x=lo[0];x<=hi[0];++x)
          for (int y=lo[1];y<=hi[1];++y)
            for (int z=lo[2];z<=hi[2];++z) {
                const Cell c{x,y,z};
                const Vec3d delta=center(c)-seed;
                if (brush==Sphere && delta.squaredNorm()>r*r) continue;
                if (brush==Disc && delta.head<2>().squaredNorm()>r*r) continue;
                if (subtract) {
                    bool present=work.pending.empty() && work.accepted->count(c);
                    for (int i=0;i<int(work.pending.size());++i)
                        if (work.editing(i) && work.pending[i]->cells.count(c)) { present=true; break; }
                    if (!present) continue;
                } else if (blocked(c)) continue;
                if (brush==Smart && nearest(center(c)).distance>depth) continue;
                if (delta.squaredNorm()<distance) { distance=delta.squaredNorm(); closest=c; }
                eligible.insert(c);
            }
        if (brush==Connected || brush==Smart || (!subtract && !anchor_plane && brush!=Box)) {
            auto component=take_component(eligible,closest);
            cells.insert(component.begin(),component.end());
        } else cells.insert(eligible.begin(),eligible.end());
    };
    Vec3d at;
    if (place(dragging || commit?down:screen.mouse,at)) {
        if (brush==Box) {
            const Vec3d a=screen.unproject(screen.mouse,-1), b=screen.unproject(screen.mouse,1);
            if (std::abs(b.z()-a.z())>1.e-8) {
                const Vec3d end=a+(b-a)*((at.z()-a.z())/(b.z()-a.z()));
                Vec3d half=(end-at).cwiseAbs()*.5;
                half.z()=.5*depth;
                if ((half.array()*2/Draft::pitch+2).prod()<2000000.)
                    apply((end+at)*.5,half);
                else if (commit) notice(_u8L("Prism exceeds interactive memory. Reduce depth or change view."));
            }
        } else {
            Vec3d half(r,r,brush==Sphere?r:depth*.5);
            apply(at,half);
            if (brush==Sphere || brush==Disc)
                for (const auto &pixel:stroke) if (place(pixel,at)) apply(at,half);
        }
    }
    if (!commit) {
        if (!subtract) {
            for (auto it=cells.begin();it!=cells.end();) {
                bool present=work.accepted->count(*it)!=0;
                for (auto &p:work.pending) if (p->cells.count(*it)) { present=true; break; }
                if (present) it=cells.erase(it); else ++it;
            }
        }
        hover=std::move(cells);
        upload_mask(ghost,hover);
        return;
    }
    ghost.count=0; hover.clear();
    if (cells.empty()) return;
    if (work.pending.empty()) {
        auto copy=std::make_shared<Mask>(*work.accepted);
        for (Cell c:cells) { if (subtract) copy->erase(c); else copy->insert(c); }
        if (copy->size()==work.accepted->size()) return;
        remember();
        if (subtract) remove_cells(cells);
        else {
            auto added=std::make_shared<Mask>();
            for (Cell c:cells) if (!work.accepted->count(c)) added->insert(c);
            work.patches.push_back({patch_id(),configured(),added});
        }
        work.accepted=copy;
    } else {
        remember();
        for (int i=0;i<int(work.pending.size());++i) if (work.editing(i)) {
            auto p=std::make_shared<Proposal>(*work.pending[i]);
            for (Cell c:cells) {
                if (subtract) {
                    if (p->cells.erase(c)) { p->trimmed.insert(c); p->added.erase(c); }
                } else {
                    // A shared brush adds to the closest proposal only.
                    if (work.all) {
                        int nearest=0;
                        for (int j=1;j<int(work.pending.size());++j)
                            if ((center(c)-work.pending[j]->at).squaredNorm()<(center(c)-work.pending[nearest]->at).squaredNorm()) nearest=j;
                        if (nearest!=i) continue;
                    }
                    p->cells.insert(c); p->added.insert(c); p->trimmed.erase(c);
                }
            }
            work.pending[i]=p;
        }
    }
    view.draft=true;
    message.clear();
}

void Session::update_volume() {
    refresh_draft=false;
    coverage_dirty=true;
    Mask active_cells, others;
    for (int i=0;i<int(work.pending.size());++i) {
        auto &dest=work.editing(i)?active_cells:others;
        dest.insert(work.pending[i]->cells.begin(),work.pending[i]->cells.end());
    }
    for (const auto &c:active_cells) others.erase(c);
    proposed_count=active_cells.size()+others.size();
    all_draft=*work.accepted;
    all_draft.insert(active_cells.begin(),active_cells.end());
    all_draft.insert(others.begin(),others.end());
    upload_mask(draft,*work.accepted);
    upload_mask(active_fill,active_cells);
    upload_mask(other_fill,others);
}

void Session::update_coverage() {
    coverage_dirty=false;
    const auto start=Clock::now();
    const Draft::Coverage coverage(all_draft);
    std::vector<Vec3f> lines[3];
    covered_count=0;
    if (!coverage.layers.empty()) for (const auto &f:report.findings) {
        const double low=coverage.layers.begin()->first*Draft::pitch;
        const double high=(coverage.layers.rbegin()->first+1)*Draft::pitch+.5*tallest;
        const auto first=std::lower_bound(f.paths.begin(),f.paths.end(),low,
            [](const Segment &p,double z){return p.z<z;});
        for (auto it=first;it!=f.paths.end() && it->z<=high;++it) {
            const auto &p=*it;
            if (!material_shown(p)) continue;
            coverage.overlaps(p,[&](double a,double b) {
                auto &v=lines[p.is_interface?2:p.transition?1:0];
                for (double t:{a,b}) v.emplace_back(p.x+t*(p.x2-p.x),p.y+t*(p.y2-p.y),p.z);
                ++covered_count;
            });
        }
    }
    for (int i=0;i<3;++i) covered[i].upload(shader,lines[i]);
    BOOST_LOG_TRIVIAL(info) << "Support Engineering draft overlap intervals=" << covered_count
        << " ms=" << std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    redraw();
}
void Session::upload_mask(Batch &batch,const Mask &voxels) {
    std::vector<Vec3f> triangles;
    constexpr float half=float(.5*Draft::pitch);
    for (auto c:voxels)
        for (int d=0;d<3;++d) for (int sign:{-1,1}) {
            Cell n=c; n[d]+=sign;
            if (voxels.count(n)) continue;
            Vec3f a=center(c).cast<float>();
            a[d]+=half*sign;
            Vec3f u=half*Vec3f::Unit((d+1)%3), v=(half*sign)*Vec3f::Unit((d+2)%3);
            for (const Vec3f &p:std::array<Vec3f,6>{a-u-v,a+u-v,a+u+v,a-u-v,a+u+v,a-u+v})
                triangles.push_back(p);
        }
    batch.upload(shader,triangles);
}

void Session::history(bool forward) {
    if (uses_draft_history()) {
        auto &from=forward?redo:undo;
        if (from.empty()) return;
        (forward?undo:redo).push_back(std::move(work));
        work=std::move(from.back());
        from.pop_back();
        draft_history=true;
        // Keep the selected refinement tool after undo and redo.
        dragging=0; quick_stroke=quick_hover=false;
        stroke.clear(); clear_hover();
        refresh_draft=view.draft=true;
        message.clear();
        persist();
    } else {
        reset_tool();
        message.clear();
        wxGetApp().CallAfter([forward] {
            if (!active()) return;
            if (forward && plater().can_redo()) plater().redo();
            if (!forward && plater().can_undo()) plater().undo();
        });
    }
    redraw();
}

auto inventory_path() { return boost::filesystem::path(data_dir()) / "support-inventory.json"; }
void Session::load_stock() {
    stock.clear();
    if (!virtual_printer()) return;
    boost::filesystem::ifstream in(inventory_path());
    try {
        if (in) {
            auto j = nlohmann::json::parse(in);
            for (auto &bay : j.at("bays"))
                stock.push_back({bay.at("preset").get<std::string>(),bay.at("nozzle").get<int>()});
        }
    } catch (const std::exception &) { message = _u8L("Could not read the local inventory."); }
    if (stock.empty()) stock.resize(4);
}
void Session::save_stock() {
    nlohmann::json j;
    j["bays"] = nlohmann::json::array();
    for (auto &b : stock) j["bays"].push_back({{"preset",b.name},{"nozzle",b.nozzle}});
    boost::filesystem::ofstream out(inventory_path());
    if (!(out << j.dump(2) << std::endl)) notice(_u8L("Could not save the local inventory."));
}
// Keep the explanation next to its widget. ImGui requires the hover query
// before another item (or a combo's popup window) takes ownership.
void explain(const std::string &text) {
    // Leave adjacent buttons and slider values readable while exploring the rail.
    const auto &io=ImGui::GetIO();
    const float u=ImGui::GetFontSize();
    if (session && session->owner && io.MousePos.x<session->screen.left &&
        session->screen.w>27*u && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup))
        ImGui::SetNextWindowPos({session->screen.left+.5f*u,io.MousePos.y},ImGuiCond_Always,
            {0.f,io.MousePos.y>io.DisplaySize.y*.5f?1.f:0.f});
    ImGui::BeginTooltip();
    ImGui::PushStyleColor(ImGuiCol_Text,white);
    ImGui::PushTextWrapPos(ImGui::GetFontSize()*24.f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::EndTooltip();
}
bool hint(bool changed,const std::string &text) {
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) explain(text);
    return changed;
}
bool button(const std::string &label,const std::string &tip,bool current=false,float width=0) {
    if (current) ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.04f,.48f,.46f,1));
    const bool clicked=ImGui::Button(label.c_str(),{width,0});
    if (current) ImGui::PopStyleColor();
    return hint(clicked,tip);
}
bool check(const std::string &label,bool &value,const std::string &tip) {
    return hint(ImGui::Checkbox(label.c_str(),&value),tip);
}
bool adjust(const std::string &label,float &value,float low,float high,const std::string &tip,const char *fmt="%.1f mm") {
    return hint(ImGui::SliderFloat(label.c_str(),&value,low,high,fmt,ImGuiSliderFlags_AlwaysClamp),tip);
}
bool combo(const char *id,const std::string &label,const std::string &tip) {
    if (ImGui::BeginCombo(id,label.c_str())) return true;
    if (ImGui::IsItemHovered()) explain(label+"\n"+tip);
    return false;
}

void Session::inventory() {
    auto &bundle = *wxGetApp().preset_bundle;
    ImGui::TextColored(teal,"%s",_u8L("Virtual H2C  /  Offline").c_str());
    ImGui::TextWrapped("%s",bundle.printers.get_edited_preset().name.c_str());
    ImGui::TextWrapped("%s",_u8L("Local AMS inventory. Only explicit project actions change the slice.").c_str());
    ImGui::Separator();
    ImGui::BeginChild("##inventory",ImVec2(0,ImGui::GetFontSize()*9),true);
    for (int i=0; i<int(stock.size()); ++i) {
        auto &b = stock[i];
        ImGui::PushID(i);
        auto label = std::to_string(i+1)+"   N"+std::to_string(b.nozzle)+"   "+(b.name.empty() ? _u8L("Empty") : b.name);
        if (hint(ImGui::Selectable(label.c_str(),selected_bay == i),label+"\n"+_u8L("Select this virtual bay to edit its local preset and nozzle. The project stays unchanged."))) selected_bay = i;
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (button(_u8L("Add bay"),_u8L("Append an empty virtual bay on nozzle 1 and select it. The offline inventory updates immediately."))) {
        selected_bay = int(stock.size()); stock.push_back({}); save_stock();
    }
    ImGui::SameLine();
    if (button(_u8L("Remove bay"),_u8L("Remove this local bay and renumber later bays. Project slots and presets are retained. At least one bay stays.")) && stock.size()>1) {
        stock.erase(stock.begin()+selected_bay); selected_bay = 0; save_stock();
    }
    auto &bay = stock[selected_bay];
    bool changed = false;
    ImGui::SetNextItemWidth(-1);
    if (combo("##stock",bay.name.empty()?_u8L("Choose a compatible filament"):bay.name,
              _u8L("Pick a compatible installed preset for this virtual bay. Use Add to project separately to make it available for slicing."))) {
        if (hint(ImGui::Selectable(_u8L("Empty").c_str()),_u8L("Unload the local bay while keeping its nozzle assignment and project slots."))) { bay.name.clear(); changed = true; }
        for (bool system : {false,true})
            for (const auto &p : bundle.filaments) {
                if (!p.is_visible || !p.is_compatible || p.is_system != system) continue;
                if (hint(ImGui::Selectable(p.name.c_str(),bay.name == p.name),p.name+"\n"+_u8L("Load this preset into the selected virtual bay. This saves the local inventory only."))) { bay.name = p.name; changed = true; }
            }
        ImGui::EndCombo();
    }
    changed |= hint(ImGui::RadioButton(_u8L("Nozzle 1").c_str(),&bay.nozzle,1),_u8L("Record the first nozzle for this bay. Use Assign below to apply it to a matching project slot."));
    ImGui::SameLine();
    changed |= hint(ImGui::RadioButton(_u8L("Nozzle 2").c_str(),&bay.nozzle,2),_u8L("Record the second nozzle for this bay. Useful for separating materials. Project mapping changes only when you assign a slot."));
    if (changed) save_stock();
    const auto *p = bundle.filaments.find_preset(bay.name,false);
    if (!bay.name.empty()) {
        ImGui::TextWrapped("%s",bay.name.c_str());
        if (!p || !p->is_compatible) ImGui::TextColored(amber,"%s",_u8L("Missing or incompatible preset").c_str());
        else {
            const bool soluble = p->config.opt_bool("filament_soluble",0);
            const auto &type = p->config.opt_string("filament_type",0);
            ImGui::TextColored(soluble ? teal : white,"%s   %s",type.c_str(),
                (soluble ? _u8L("Declared soluble") : _u8L("Soluble flag off")).c_str());
            if (!read_only && button(_u8L("Add to project"),_u8L("Append this preset as another project filament, even if already present. Check its color and nozzle before slicing."))) {
                wxGetApp().CallAfter([name=bay.name] {
                    if (active()) plater().sidebar().add_custom_filament(wxColour(109,197,206),name);
                });
            }
        }
    }
    ImGui::Separator();
    ImGui::TextUnformatted(_u8L("Project filaments").c_str());
    auto map = plater().get_global_filament_map();
    auto &slots = bundle.filament_presets;
    ImGui::TextDisabled("%s", (plater().get_global_filament_map_mode() == fmmManual ?
        _u8L("Manual project map") : _u8L("Automatic or nozzle-specific map")).c_str());
    map.resize(slots.size(),1);
    for (int i=0; i<int(slots.size()); ++i) {
        ImGui::PushID(i);
        if (plater().get_global_filament_map_mode() == fmmManual)
            ImGui::TextWrapped("%d   N%d   %s",i+1,map[i],slots[i].c_str());
        else ImGui::TextWrapped("%d   %s",i+1,slots[i].c_str());
        if (!read_only && !bay.name.empty() && bay.name == slots[i] &&
            button(_u8L("Assign bay nozzle to this slot"),_u8L("Copy the selected bay's nozzle to this project slot and switch the project to manual mapping. Reslice and check plate overrides."))) {
            map[i] = bay.nozzle;
            plater().set_global_filament_map_mode(fmmManual);
            plater().set_global_filament_map(map);
            plater().get_partplate_list().update_current_slice_result_state(false);
            plater().update();
            notice(_u8L("Project mapping set to manual. Check any plate override."));
        }
        ImGui::PopID();
    }
    ImGui::TextWrapped("%s",_u8L("Assigning a bay switches the project to manual mapping. Plate overrides can take priority.").c_str());
}

void Session::review() {
    const auto manual=work.last_manual;
    if (!manual && work.pending.empty()) return;
    const int n=manual?1:int(work.pending.size());
    auto change=[&](int next) {
        work.current=(next+n)%n;
        work.all=false;
        refresh_draft=true;
        reset_tool();
        navigation=true;
    };
    ImGui::TextColored(teal,"%s",(manual?_u8L("Adjust last fill"):_u8L("Suggested fill")).c_str());
    if (n>1) {
        if (button("<",_u8L("Select the previous preview, wrapping to the last. This returns to Orbit and turns off Edit all."))) change(work.current-1);
        ImGui::SameLine(); ImGui::Text("%d / %d",work.current+1,n);
        ImGui::SameLine(); if (button(">",_u8L("Select the next preview, wrapping to the first. Use Focus to find it in the model."))) change(work.current+1);
        ImGui::SameLine();
        if (check(_u8L("Edit all"),work.all,_u8L("Apply adjustments, acceptance or rejection to all pending previews. Each slider affects compatible shapes. Add goes to the nearest pick. Turn off for a single preview."))) refresh_draft=true;
    }
    // Keep an immutable handle during the frame, including after regeneration.
    auto current=manual?manual:work.pending[work.current];
    const bool gap=!current->gaps.empty();
    if (current->automatic) ImGui::TextUnformatted(_u8L("Trapped support").c_str());
    else if (current->group<0) ImGui::TextUnformatted((gap?_u8L("Gap"):_u8L("Recess")).c_str());
    else ImGui::Text("G%d",current->group+1);
    ImGui::SameLine();
    ImGui::Text("%.2f mm³",current->cells.size()*std::pow(Draft::pitch,3));
    ImGui::SameLine();
    if (button(_u8L("Focus"),_u8L("Center the camera on the current preview and fit its full extent. Rotate or use a section if it is hidden."))) {
        BoundingBoxf3 box(current->at,current->at);
        for (const auto &c:current->cells) box.merge(center(c));
        focus(box.min,box.max);
    }
    if (n>1) {
        ImGui::Text(_u8L("Combined   %.2f mm³").c_str(),proposed_count*std::pow(Draft::pitch,3));
        hint(false,_u8L("Total volume of all pending previews. Shared cells count once. Accepted draft cells are tracked separately."));
        if (work.all)
            ImGui::TextWrapped("%s",_u8L("All previews are selected. Turn off Edit all to adjust just one.").c_str());
        else
            ImGui::TextWrapped("%s",_u8L("Blue means waiting for review, regardless of filament. Use < or > to select a preview. Shift-drag erases across drafts.").c_str());
    }
    if (current->automatic) {
        ImGui::TextWrapped("%s",_u8L("Use Add or Subtract to adjust the suggested fill.").c_str());
    } else {
        float value=current->reach, mouth=current->mouth;
        bool walls=current->walls;
        float back=current->back, span=current->span;
        auto slider=[&](const std::string &label,float &v,float limit,const std::string &tip) {
            bool changed=ImGui::SliderFloat(label.c_str(),&v,.5f,limit,"%.1f mm",ImGuiSliderFlags_AlwaysClamp);
            if (changed && !slider_active) { remember(); work.last_manual=manual; slider_active=true; }
            if (ImGui::IsItemDeactivated()) slider_active=false;
            return hint(changed,tip);
        };
        const bool slide=slider(gap?_u8L("Spread"):_u8L("Extent"),value,gap?32.f:16.f,
            gap?_u8L("Increase the sideways radius around each gap pick. Lower it first when the preview spreads into fingers or along a seam. Each column still spans both walls.") :
            current->group<0?_u8L("Expand the search radius around the picked wall. Larger values reach farther around the recess and behind the pick. Reduce to stay near the click.") :
            _u8L("Include more nearby deposits in this support group. Lower the radius to keep material close to the selected contact."));
        const bool clip=current->group<0 && slider(gap?_u8L("Front"):_u8L("Mouth depth"),mouth,gap?32.f:16.f,
            gap?_u8L("Increase how far column centers can extend toward the camera used for each pick. Reduce to pull a bulge back from the lip. Rotating now does not change this direction.") :
            _u8L("Allow more growth from the picked wall toward the original camera. Lower it to keep the recess fill below the opening."));
        const bool rear=gap && slider(_u8L("Back"),back,32.f,_u8L("Increase how far column centers can extend away from each pick's original camera. Reduce if the preview runs deep into a neighboring pocket."));
        const bool width=gap && slider(_u8L("Max gap"),span,std::max(52.f,1.6f*search_span),
            _u8L("Allow wider wall pairs within this preview. Lower to stop at a widening opening. A limit below the selected gap width can empty the preview."));
        bool toggle=!gap && check(_u8L("Stop at opening"),walls,current->group<0?
            _u8L("Keep a clear line to the recess seed and limit spread where opposing walls end. Turn off to follow a bend, then check for spill outside the pocket.") :
            _u8L("At sheltered contacts, join nearby path samples with a thin skin and trim where opposing walls disappear. Turn off to use the connected support footprint alone."));
        if (slide || toggle || clip || rear || width) {
            if (toggle && !manual) remember();
            refresh_draft=true;
            for (int i=0;i<n;++i) if (manual || work.editing(i)) {
                auto p=std::make_shared<Proposal>(manual ? *manual : *work.pending[i]);
                if (slide) p->reach=p->gaps.empty()?std::min(16.f,value):value;
                if (clip && p->group<0) p->mouth=p->gaps.empty()?std::min(16.f,mouth):mouth;
                if (rear && !p->gaps.empty()) p->back=back;
                if (width && !p->gaps.empty()) p->span=span;
                if (toggle) p->walls=walls;
                generate(*p);
                if (manual) apply_manual(std::move(p),true);
                else work.pending[i]=p;
            }
            redraw();
        }
        if (gap) ImGui::Text(_u8L("Gap picks   %d").c_str(),int(current->gaps.size()));
        ImGui::TextWrapped("%s",current->cells.empty() ? _u8L("No cells here. Increase extent or reject.").c_str() :
            gap ? (current->limited ? _u8L("Some picks are separate or empty. Check the join.") :
                   _u8L("Front and back follow each pick's viewing direction. Max gap limits wall separation.")).c_str() :
            current->group<0 ? _u8L("Estimated pocket. Adjust depth toward the opening.").c_str() :
            current->open ? _u8L("Open edge. Check deposits or pick the recess directly.").c_str() :
            current->limited ? _u8L("Estimated opening. Inspect the edge from the side.").c_str() :
            _u8L("Following nearby support. Check the boundary.").c_str());
    }
    if (manual) return;
    if (button(work.all?_u8L("Accept all"):_u8L("Accept"),work.all?
        _u8L("Keep all previews for the next slice. Overlaps with the same material count once.") :
        _u8L("Include this fill on the next slice. Ctrl+Z restores the adjustable preview."),true)) { decide(true); return; }
    ImGui::SameLine();
    if (button(work.all?_u8L("Reject all"):_u8L("Reject"),work.all?
        _u8L("Discard all pending previews while retaining accepted cells. Ctrl+Z brings the previews back.") :
        _u8L("Discard only the selected preview. Other previews and accepted cells stay. Ctrl+Z restores it."))) { decide(false); return; }
    ImGui::Separator();
}

void Session::inspect() {
    if (pending.valid()) ImGui::TextColored(teal,"%s",_u8L("Analyzing deposited paths...").c_str());
    else if (!ready) ImGui::TextWrapped("%s",_u8L("Slice to inspect generated support. Surface painting and drafts are available now.").c_str());
    else {
        const int visible=int(std::count_if(marks.begin(),marks.end(),[&](const Mark &m){return view.types[report.findings[m.group].regions[m.region].kind];}));
        ImGui::Text(_u8L("Regions %d / %d    Groups %d").c_str(),visible,int(marks.size()),int(report.findings.size()));
        if (!surfaces.empty() && !marks.empty()) {
            if (button(_u8L("Suggest soluble fill"),_u8L("Select a marker, row or support line first. Build a temporary preview from nearby deposits in each selected group. Inspect and adjust before accepting."),true)) suggest();
            ImGui::SameLine();
            ImGui::Text("%d",int(picks.empty() && has_anchor ? 1:picks.size()));
            if (!work.pending.empty()) {
                if (button(_u8L("Review proposals"),_u8L("Return to pending previews in 3D draft without generating another suggestion."))) { target=Volume; navigation=true; reset_tool(); }
                ImGui::SameLine(); ImGui::Text("%d",int(work.pending.size()));
            }
            check(_u8L("Select multiple"),multiple,_u8L("Click markers or rows to toggle individual findings in a set. Shift-click does the same temporarily. Clicking a support line starts a single selection."));
            ImGui::SameLine();
            if (button(_u8L("Pick recess"),_u8L("Click the inside wall to fill a recess. Undo reverses the change."),picking_recess)) picking_recess=!picking_recess;
            ImGui::TextWrapped("%s",picking_recess ? _u8L("Click the inner wall to fill the recess.").c_str() :
                _u8L("Pick a marker or path. Shift-click to combine regions.").c_str());
        }
        ImGui::TextDisabled(_u8L("Estimate   %.2f mm grid    %.2f s").c_str(),report.pitch,time_ms/1000);
        if (use.mapping_uncertain || report.skipped || report.unknown)
            ImGui::TextWrapped("%s",_u8L("Some roles, mappings or deposits are unresolved.").c_str());
        if (marks.empty()) ImGui::TextWrapped("%s",_u8L("No support paths detected.").c_str());
        if (!marks.empty()) {
            for (int k=0;k<4;++k) {
                if (k%2) ImGui::SameLine(ImGui::GetContentRegionAvail().x*.51f);
                ImGui::PushStyleColor(ImGuiCol_Text,colors[k]);
                check(kind_name(Region::Kind(k)),view.types[k],region_help(Region::Kind(k)));
                ImGui::PopStyleColor();
            }
            ImGui::BeginChild("##locations",{0,ImGui::GetFontSize()*7.1f},true);
            for (int i=0;i<int(marks.size());++i) {
                const auto &r = region(i);
                if (!view.types[r.kind]) continue;
                ImGui::PushID(i);
                ImGui::PushStyleColor(ImGuiCol_Text,colors[r.kind]);
                char label[192];
                std::snprintf(label,sizeof(label),"%02d    G%d    %s    Z %.2f",i+1,marks[i].group+1,kind_name(r.kind).c_str(),r.point[2]);
                if (ImGui::Selectable(label,picks.count(i)!=0)) choose(i);
                if (ImGui::IsItemHovered()) explain(region_help(r.kind)+"\n"+_u8L("Click to select this location. G identifies the support group and Z gives the height in mm. Shift-click to combine findings."));
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
            ImGui::EndChild();
            if (group < 0) {
                ImGui::TextWrapped("%s",_u8L("Click a marker, a support path or a row. Repeat to cycle overlapping markers.").c_str());
                return;
            }
            auto &f = report.findings[group];
            const Segment &p = f.paths[path];
            const std::string role = p.is_interface ? _u8L("Contact layers") : p.transition ? _u8L("Connecting layers") : _u8L("Main support");
            std::string name = p.filament < use.slots.size() ? use.slots[p.filament].material : "?";
            ImGui::TextColored(teal,_u8L("G%d   %s   Slot %d   %s").c_str(),group+1,role.c_str(),int(p.filament)+1,name.c_str());
            if (p.filament < nozzle_map.size() && nozzle_map[p.filament] > 0)
                ImGui::Text(_u8L("Slice extruder map    %d").c_str(),nozzle_map[p.filament]);
            ImGui::Text("X %.1f   Y %.1f   Z %.2f",anchor.x(),anchor.y(),anchor.z());
            std::string axes;
            const char *labels[] = {"-X ","+X ","-Y ","+Y ","-Z ","+Z "};
            for (int k=0;k<6;++k) if (f.clear & (1<<k)) axes += labels[k];
            if (axes.empty()) ImGui::TextWrapped("%s",_u8L("All six sampled pulls meet obstacles. Breakaway or rotation may still work.").c_str());
            else ImGui::TextWrapped(_u8L("Possible pulls after detachment  %s").c_str(),axes.c_str());
            if (selected >= 0 && region(selected).kind == Region::Delicate)
                ImGui::TextWrapped("%s",_u8L("Check nearby thin walls before levering this contact.").c_str());
            if (button(_u8L("Zoom to region"),_u8L("Frame the selected finding or path point without changing layer limits. Use Restore view to return."))) {
                if (selected >= 0) focus(point(region(selected).low),point(region(selected).high));
                else focus(anchor,anchor);
            }
            ImGui::SameLine();
            if (button(_u8L("Isolate Z"),_u8L("Show only the selected height range, or the selected path's layer. All layers brings back the full height."))) {
                if (!save_view) { previous = view; save_view = true; }
                if (view.plane==3) view.plane=0;
                view.low.z() = selected >= 0 ? region(selected).low[2] : p.z;
                view.high.z() = selected >= 0 ? region(selected).high[2] : p.z;
            }
            if (f.exposed && button(_u8L("Candidate grip"),_u8L("Clear the height limits and zoom to an exposed support sample. Check space for a grip before attempting removal."))) {
                focus(point(f.grip),point(f.grip));
                if (view.plane==3) view.plane=0;
                view.low.z() = -1.e6; view.high.z() = 1.e6;
            }
            if (f.exposed) ImGui::SameLine();
            if (button(_u8L("Whole tree"),_u8L("Highlight all connected paths of this group instead of the local portion. Suggestions still use the local fill extent."),whole)) { whole = !whole; refresh_selection = true; }
            check(_u8L("Isolate selection"),view.solo,_u8L("Hide background support paths and other groups' markers. Use Whole tree to see the selected group beyond the contact."));
            if (adjust(_u8L("Fill extent"),extent,.5f,16.f,_u8L("Increase the local highlight and reach of new suggestions, recess picks and gap picks. Existing proposals keep their settings."))) refresh_selection = true;
            if (!surfaces.empty()) {
                ImGui::TextWrapped("%s",_u8L("Gold ring marks the nearest surface correction. Original paths remain unchanged.").c_str());
                if (button(_u8L("Block here"),_u8L("Paint a real spherical support blocker at the nearest model surface. Check the gold ring first. Ctrl+Z undoes the paint. Reslice to see new paths."))) { stroke.clear(); paint(nearest(anchor),Sphere,Paint::BLOCKER); }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x*.6f);
                adjust(_u8L("Block radius"),radius,.5f,25.f,_u8L("Larger values widen the gold ring and the next blocker. This radius is shared with Surface painting. Existing paint stays unchanged."));
            }
        }
    }
    if (read_only)
        ImGui::TextWrapped("%s",_u8L("Inspection only. Open the editable project to paint or draft.").c_str());
}

void Session::assignments()
{
    const auto slots=candidates();
    const auto def=configured();
    ImGui::TextWrapped(_u8L("New fills    %s").c_str(),material_label(def,slots).c_str());
    if (slots.empty()) ImGui::TextWrapped("%s",_u8L("Add a physical soluble filament to the project to bind drafts.").c_str());
    if (protected_data) ImGui::TextWrapped("%s",_u8L("Original draft data preserved. Changes here are temporary.").c_str());
    if (work.pending.empty() && work.patches.empty()) {
        ImGui::TextDisabled("%s",_u8L("No regions assigned").c_str());
        return;
    }
    auto bind=[&](const Binding &b, bool saved) {
        const bool mixed=!saved && work.mixed_selection();
        auto label=mixed?_u8L("Multiple assignments"):material_label(b,slots);
        const int slot=mixed?0:b.resolve(slots);
        if (slot>0 && slot<=int(project_palette.size())) {
            const auto &c=project_palette[slot-1];
            ImGui::ColorButton("##swatch",{c[0],c[1],c[2],1},ImGuiColorEditFlags_NoDragDrop|ImGuiColorEditFlags_NoTooltip);
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(-1);
        if (combo("##assign",label,_u8L("Assign a physical project slot to this draft. Undo restores its previous binding. Check the plate nozzle map separately."))) {
            auto select=[&](const Binding &choice) {
                if (!ImGui::Selectable(material_label(choice,slots).c_str(),b==choice)) return;
                remember();
                if (saved) {
                    work.patches[saved_index].binding=choice;
                    work.material_revision=++material_clock;
                } else {
                    for (int i=0;i<int(work.pending.size());++i) if (work.editing(i)) {
                        auto copy=std::make_shared<Proposal>(*work.pending[i]);
                        copy->binding=choice;
                        work.pending[i]=copy;
                    }
                }
            };
            select({});
            for (const auto &choice:slots) select(choice);
            ImGui::EndCombo();
        }
        if (slot<0) ImGui::TextWrapped("%s",_u8L("Missing or ambiguous slot. Choose a replacement.").c_str());
        if (ready && !stale && slot>0 && slot<=int(nozzle_map.size()) && nozzle_map[slot-1]>0)
            ImGui::TextDisabled(_u8L("Current slice mapping    %d").c_str(),nozzle_map[slot-1]);
    };
    if (!work.pending.empty()) {
        ImGui::PushID("pending_material");
        const auto selected_patch=work.pending[work.current];
        ImGui::Text(_u8L("Assign to selected previews    %d").c_str(),work.all?int(work.pending.size()):1);
        bind(selected_patch->binding,false);
        ImGui::PopID();
    }
    if (!work.patches.empty()) {
        saved_index=std::clamp(saved_index,0,int(work.patches.size())-1);
        ImGui::PushID("retained_material");
        if (button(_u8L("Find fill"),_u8L("Center the view on this accepted draft. The arrows here browse accepted drafts only. Use the preview arrows to change what you are editing."))) {
            BoundingBoxf3 box;
            for (auto c:*work.patches[saved_index].cells) box.merge(center(c));
            focus(box.min,box.max);
        }
        ImGui::SameLine();
        ImGui::Text("%d / %d",saved_index+1,int(work.patches.size()));
        if (work.patches.size()>1) {
            ImGui::SameLine();
            if (button("<",_u8L("Previous accepted draft"))) saved_index=saved_index?saved_index-1:int(work.patches.size())-1;
            ImGui::SameLine();
            if (button(">",_u8L("Next accepted draft"))) saved_index=(saved_index+1)%int(work.patches.size());
        }
        const Binding binding=work.patches[saved_index].binding;
        bind(binding,true);
        if (binding.resolve(slots)<=0 && slots.size()==1 && work.patches.size()>1 &&
            std::all_of(work.patches.begin(),work.patches.end(),[&](const Patch &p){ return p.binding==binding; })) {
            ImGui::TextWrapped("%s",material_label(slots.front(),slots).c_str());
            if (button(_u8L("Assign this slot to all accepted fills"),_u8L("Replace the same missing assignment across all accepted fills. Check the nozzle assignment separately."))) {
                remember();
                for (auto &patch:work.patches) patch.binding=slots.front();
                work.material_revision=++material_clock;
                persist();
                if (check_kept_fills()) plater().schedule_background_process();
            }
        }
        ImGui::PopID();
    }
}

void Session::fill_controls()
{
    const auto slots=candidates();
    const Binding binding=configured();
    ImGui::TextUnformatted(_u8L("Filament for new fills").c_str());
    ImGui::SetNextItemWidth(-1);
    if (combo("##fill_material",material_label(binding,slots),_u8L("Changing this leaves existing fills alone."))) {
        auto select=[&](const Binding &choice) {
            if (!ImGui::Selectable(material_label(choice,slots).c_str(),binding==choice) || binding==choice) return;
            save_metadata(default_key,choice.slot ? Review::encode(choice).dump() : std::string());
            redraw();
        };
        select({});
        for (const auto &choice:slots) select(choice);
        ImGui::EndCombo();
    }
    if (binding.resolve(slots)<=0)
        ImGui::TextWrapped("%s",(slots.empty() ? _u8L("Add a soluble filament to the project.") :
            _u8L("Choose a soluble filament here before adding fills.")).c_str());
    if (adjust(_u8L("Erase radius"),erase_radius,.5f,25.f,_u8L("Size of the eraser."))) clear_hover();
    if (picking_gap)
        adjust(_u8L("Search gap"),search_span,.5f,std::max(32.f,float(bounds.size().norm())),
            _u8L("Increase this to fill a wider opening."));
}

void Session::guide()
{
    ImGui::TextColored(teal,"%s",_u8L("Automatic suggestions").c_str());
    if (pending.valid()) {
        ImGui::TextWrapped("%s",_u8L("Analyzing deposited paths...").c_str());
        return;
    }
    if (!ready || stale) {
        ImGui::TextWrapped("%s",_u8L("Slice the plate and reopen Support Engineering to analyze current paths.").c_str());
    } else if (batch_running) {
        ImGui::TextWrapped("%s",_u8L("Checking what can slide out after soluble material dissolves...").c_str());
        if (button(_u8L("Cancel analysis"),_u8L("Keep previous suggestions."))) {
            stop_batch();
            auto_requested=deferred_batch=false;
        }
        return;
    } else if (!batch_status.empty()) {
        ImGui::TextWrapped("%s",batch_status.c_str());
        if (ImGui::IsItemHovered()) explain(_u8L("Checks 26 straight pulls after soluble paths dissolve. Turning, flexing and breaking support can make removal easier."));
    }
    if (!work.pending.empty()) {
        const int n=int(work.pending.size());
        const auto p=work.pending[work.current];
        if (button("<",_u8L("Previous suggestion"))) { work.current=(work.current+n-1)%n; work.all=false; refresh_draft=true; }
        ImGui::SameLine();
        ImGui::Text("%d / %d",work.current+1,n);
        ImGui::SameLine();
        if (button(">",_u8L("Next suggestion"))) { work.current=(work.current+1)%n; work.all=false; refresh_draft=true; }
        ImGui::SameLine();
        if (button(_u8L("Focus"),_u8L("Frame this suggestion."))) {
            BoundingBoxf3 box(p->at,p->at);
            for (auto c:p->cells) box.merge(center(c));
            focus(box.min,box.max);
        }
        ImGui::SameLine();
        if (button(_u8L("Dismiss"),_u8L("Drop this suggestion only. Undo brings it back."))) {
            const bool batch=work.all;
            work.all=false;
            decide(false);
            work.all=batch && work.pending.size()>1;
            return;
        }
        if (p->automatic) {
            const double volume=std::pow(Draft::pitch,3);
            ImGui::Text(_u8L("This fill  %.3f mm³").c_str(),p->cells.size()*volume);
            if (n>1) {
                ImGui::SameLine();
                ImGui::Text(_u8L("All  %.3f mm³").c_str(),proposed_count*volume);
            }
        }
        if (p->marker>=0) ImGui::Text("G%d   %s   %.2f mm³",p->group+1,kind_name(region(p->marker).kind).c_str(),p->cells.size()*std::pow(Draft::pitch,3));
        if (n>1 && check(_u8L("Select all suggestions"),work.all,_u8L("Apply all remaining previews together. Turn off to keep just the current one."))) refresh_draft=true;
        if (n>1 && button(_u8L("Dismiss all"),_u8L("Remove the suggestions. Your fills stay."))) {
            work.all=true; decide(false); return;
        }
        if (button(work.all?_u8L("Apply suggestions"):_u8L("Apply suggestion"),_u8L("Add the selected suggestions. Undo reverses this."))) { decide(true); return; }
        ImGui::SameLine();
        if (button(_u8L("Refine"),_u8L("Adjust reach, opening and local brush edits in Advanced."))) {
            advanced=true; target=Volume; reset_tool(); navigation=true;
        }
    }
    if (ready && !stale) {
        ImGui::Text(_u8L("Sliced soluble support segments    %d").c_str(),int(costs.soluble_paths));
        if (costs.unknown) ImGui::TextWrapped("%s",_u8L("PVA totals unavailable for this slice.").c_str());
        else {
            ImGui::Text(_u8L("PVA %.2f g    Support %.2f g").c_str(),costs.total,costs.support);
            ImGui::Text(_u8L("Tower %.2f g    Flush %.2f g").c_str(),costs.tower,costs.flush);
        }
        ImGui::Text(_u8L("Filament changes %u    Head changes %u").c_str(),costs.changes,costs.heads);
    }
}

void Session::tools() {
    const bool volume = target == Volume;
    Brush &b = tool[volume];
    if (volume) {
        assignments();
        if (button(_u8L("Pick recess"),_u8L("When only one inner wall is visible, click that wall once. The fill grows toward your current viewpoint. Check the mouth from the side."),picking_recess)) {
            bool start=!picking_recess;
            reset_tool();
            navigation=true;
            picking_recess=start;
            message.clear();
        }
        ImGui::SameLine();
        if (button(_u8L("Orbit"),_u8L("Leave the editing tool and drag to navigate without placing a fill. Shift still gives temporary access to the eraser."),navigation && !picking_recess && !picking_gap && !quick_tool)) { navigation=true; reset_tool(); }
        if (button(_u8L("Add"),_u8L("Paint free cells into the selected preview, or into the project draft if there are no pending previews. Green shows additions. Hold Ctrl to orbit."),!navigation && !subtract)) { navigation=false; subtract=false; reset_tool(); }
        ImGui::SameLine();
        if (button(_u8L("Subtract"),_u8L("Cut with a chosen shape from the active preview or Edit all set. With no previews it cuts the accepted draft. Use Shift for a quick correction to any visible patch."),!navigation && subtract)) { navigation=false; subtract=true; reset_tool(); }
        ImGui::SameLine();
        if (button(_u8L("Eraser"),_u8L("Drag over excess draft to remove the connected orange cells, including blue previews and accepted cells at the same spot. Ctrl+Z restores one stroke. Hold Shift from another tool for temporary use."),quick_tool)) {
            const bool start=!quick_tool;
            reset_tool(); navigation=true; quick_tool=start;
        }
        if (adjust(_u8L("Erase radius"),erase_radius,.5f,25.f,_u8L("Set the 3D radius for Eraser and Shift + left drag. Larger values cut wider and deeper into connected draft material. Reduce for fine edges. The orange preview shows affected cells."))) clear_hover();
        if (quick_tool) ImGui::TextWrapped("%s",_u8L("Drag to erase orange cells from any draft. Ctrl-drag to orbit.").c_str());
        else if (picking_gap) {
            ImGui::TextWrapped("%s",_u8L("Click in the opening between two walls. Click again along it to extend. Drag to orbit.").c_str());
            adjust(_u8L("Search gap"),search_span,.5f,std::max(32.f,float(bounds.size().norm())),
                       _u8L("Set the widest wall pair the next click may find. Increase for broad openings or decrease to ignore distant walls. Use Max gap to refine an existing preview."));
        }
        else if (picking_recess) ImGui::TextWrapped("%s",_u8L("Click the inner wall to fill the recess.").c_str());
        else if (work.pending.empty() && navigation) ImGui::TextWrapped("%s",_u8L("Choose Add PVA / Soluble Fill for a gap, or Pick recess for a single wall.").c_str());
        review();
        ImGui::TextColored(amber,"%s",_u8L("Manual fills are applied immediately.").c_str());
        ImGui::Text(_u8L("Draft cells   %d").c_str(),int(work.accepted->size()));
        hint(false,_u8L("Accepted cells only, excluding pending previews. Each sample measures 0.5 mm on each side. This is an estimate, not a filament requirement."));
        if (ready && (!work.accepted->empty() || !work.pending.empty())) {
            check(_u8L("Highlight support overlap"),view.overlap,_u8L("Show original support centerlines sampled inside the draft in orange through the model. This comparison leaves branches intact and pauses while erasing."));
            if (view.overlap)
                ImGui::TextWrapped(_u8L("Orange shows %d estimated path intervals inside all drafts. Original slice only.").c_str(),int(covered_count));
        }
        if (navigation) return;
    } else {
        const auto &cfg = wxGetApp().preset_bundle->prints.get_edited_preset().config;
        ImGui::TextWrapped("%s",cfg.opt_bool("enable_support") ? _u8L("Project support enabled. Check object overrides.").c_str() :
            _u8L("Project support disabled. Enable it in Process to use enforcers.").c_str());
        if (!cfg.opt_bool("enable_support") && button(_u8L("Enable project supports"),_u8L("Turn on global support generation so enforcers can take effect. Check object overrides and reslice to inspect the result."))) {
            wxGetApp().CallAfter([] {
                if (!active()) return;
                DynamicPrintConfig config;
                config.set_key_value("enable_support",new ConfigOptionBool(true));
                wxGetApp().get_tab(Preset::TYPE_PRINT)->load_config(config);
                plater().update();
            });
        }
        if (button(_u8L("Enforce"),_u8L("Left-paint teal annotations to request support under these faces. Enable supports and reslice to evaluate real paths."),ink==Paint::ENFORCER)) ink = Paint::ENFORCER;
        ImGui::SameLine();
        if (button(_u8L("Block"),_u8L("Left-paint coral annotations to discourage support on these model faces. This edits the project. Reslice to check the branches."),ink==Paint::BLOCKER)) ink = Paint::BLOCKER;
        ImGui::SameLine();
        if (button(_u8L("Erase"),_u8L("Left-paint to remove enforcers and blockers and return faces to automatic support rules. Filament colors and soluble drafts stay intact."),ink==Paint::NONE)) ink = Paint::NONE;
        ImGui::TextColored(teal,"%s",_u8L("Teal enforces. Coral blocks.").c_str());
    }
    ImGui::Separator();
    if (button(_u8L("Brush"),volume?
        _u8L("Drag a circular footprint parallel to the plate. Depth sets its vertical thickness. Use shallow passes to shape a flat ledge.") :
        _u8L("Left-drag a circular surface brush over the first part you touch. Use it for visible faces. Ctrl-drag orbits without painting."),b==Disc)) b=Disc;
    ImGui::SameLine();
    if (button(_u8L("Sphere"),volume?
        _u8L("Drag a round 3D tip. Add grows from the model. Subtract centers on the wall for a coat within one radius, otherwise on the draft surface. Check orange before cutting.") :
        _u8L("Left-drag a round brush along the connected surface. It reaches around curves more easily than the flat brush. Check the far edge."),b==Sphere)) b=Sphere;
    ImGui::SameLine();
    if (button(volume?_u8L("Prism"):_u8L("Rectangle"),volume?
        _u8L("Drag opposite corners of a plate-aligned box at the first hit's height. Depth extends above and below that height. Use Top view for precise corners.") :
        _u8L("Start on a model part and drag a screen rectangle. Paint whole triangles whose centers fall inside it. Hidden faces are excluded by default."),b==Box)) b=Box;
    if (button(volume?_u8L("Cavity flood"):_u8L("Connected fill"),volume?
        _u8L("Click to grow through face-connected cells within a local box. Radius sets its X and Y half-widths. Depth sets its height. Open pockets can fill to the box edge.") :
        _u8L("Click a face to fill its connected region of matching support paint. Use for broad areas with the same annotation. Color boundaries do not constrain it."),b==Connected)) b=Connected;
    ImGui::SameLine();
    if (button(volume?_u8L("Near walls"):_u8L("Smart fill"),volume?
        _u8L("Click to grow a local connected patch near model surfaces. Depth controls both box height and maximum distance to a wall. Lower it to avoid filling the center.") :
        _u8L("Click a face to spread across neighboring triangles within the angle tolerance. Useful for curved patches bounded by sharp folds."),b==Smart)) b=Smart;
    if (b==Disc || b==Sphere || (volume && b!=Box))
        adjust(_u8L("Radius"),volume?manual_radius:radius,.5f,25.f,!volume?
            _u8L("Increase the area affected by the next brush stroke. The same value sets Block here. Lower it near small details.") :
            b==Sphere?_u8L("Increase the sphere in every direction. Larger strokes can reach farther behind a visible edge. Check the preview before releasing.") :
            b==Disc?_u8L("Increase the radius of the circular footprint in plate XY. Depth controls height separately.") :
            _u8L("Increase the X and Y half-widths of the flood box. Reduce to contain a local fill when a recess opens into a larger space."));
    if (volume) {
        if (b != Sphere) adjust(_u8L("Depth"),depth,1.f,50.f,b==Smart?
            _u8L("Increase the total height about the picked Z and the maximum allowed wall distance. A large depth can include the middle of a cavity.") :
            _u8L("Increase total thickness along plate Z, half above and half below the first hit or brush center. Reduce it to avoid nearby layers."));
        check(_u8L("Free space on Z plane"),anchor_plane,_u8L("Use a horizontal work plane even over empty background. Use only for deliberate off-surface placement. Turn off to pick model or draft geometry again."));
        if (anchor_plane) adjust(_u8L("Z"),height,0.f,float(bounds.max.z()+manual_radius),_u8L("Raise or lower the manual tool's center above the build plate. Inspect from the side to check the actual height. Shift-erase always picks draft cells."));
        ImGui::TextWrapped("%s",anchor_plane ? _u8L("Click empty space to stamp the Z plane. Drag there to navigate.").c_str() :
            _u8L("Green adds, orange removes. Empty background or Ctrl-drag navigates.").c_str());
    } else {
        if (b==Smart) adjust(_u8L("Angle"),angle,0,90,_u8L("Allow Smart fill to cross sharper changes in neighboring face normals. Reduce the angle to stop sooner at creases."),"%.0f deg");
        if (b==Box) {
            check(_u8L("Include hidden faces"),box_through,_u8L("Include face centers behind the front surface of the picked part. Useful for painting both sides. Leave off to protect hidden faces."));
            ImGui::TextWrapped("%s",_u8L("Start on a part. Select whole faces by centre.").c_str());
        }
        else ImGui::TextWrapped("%s",_u8L("Left paints. Hold Alt to orbit. Sphere follows the connected surface.").c_str());
    }
}

void Session::show_view() {
    if (check(_u8L("Model"),view.model,_u8L("Hide the permanent model to inspect draft interiors and support paths. Show it again to pick walls or paint model faces."))) redraw();
    ImGui::SameLine(); check(_u8L("Paint"),view.annotations,_u8L("Show teal enforcer and coral blocker annotations. Hiding them leaves the annotations in the project."));
    ImGui::SameLine(); check(_u8L("Draft"),view.draft,_u8L("Show previews, accepted drafts and the brush. Hide them to see just the original slice. Visibility does not control slicing. Show them again to erase."));
    if (!surfaces.empty() && !deposits.empty() && target!=ModelPaint)
        check(_u8L("Model filament colors"),view.sliced,_u8L("Use deposited model lines and their slice colors. Turn off to inspect the smooth painted mesh used for picking. A previous slice can differ from the current model."));
    adjust(_u8L("Model opacity"),view.opacity,.03f,1.f,_u8L("Lower to fade the model. Enable Through as well to see paths and drafts behind its outer surface. Picking still uses the model."),"%.2f");
    ImGui::Separator();
    ImGui::TextColored(teal,"%s",_u8L("Slicer-generated supports").c_str());
    ImGui::TextWrapped("%s",_u8L("Show or hide parts of the sliced supports. Your drafts and print stay unchanged.").c_str());
    refresh_selection |= check(_u8L("Main support structure"),view.bodies,
        _u8L("The slicer builds a base, walls or tree branches to hold up the model. Hide them to see the layers near the model."));
    const auto connecting_tip=_u8L("These layers connect the main support to the contact layers. Only paths the slicer labels as transitions appear here. This does not mean a filament change.");
    if (ready && !transition.count && !soluble_paths[1].count) {
        ImGui::TextDisabled("%s",_u8L("No separate connecting layers (transition)").c_str());
        hint(false,connecting_tip);
    } else
        refresh_selection |= check(_u8L("Connecting layers (transition)"),view.transitions,connecting_tip);
    refresh_selection |= check(_u8L("Contact layers (interface)"),view.interfaces,
        _u8L("Support layers closest to the model, often denser than the rest. A Z gap may separate them from the model. The slicer can use a different filament for these layers."));
    adjust(_u8L("Support opacity"),view.support_alpha,.03f,1.f,_u8L("Increase to make generated support lines easier to follow. Lower to inspect the model through them. Draft and model opacity stay unchanged."),"%.2f");
    ImGui::Separator();
    check(_u8L("Markers"),view.marks,_u8L("Show the filtered removal findings on the model. Turn off for a clean view. The finding list and direct path selection still work."));
    ImGui::SameLine();
    check(_u8L("Through"),view.through,_u8L("Draw obscured paths and drafts behind the model and allow hidden marker picks. Lower model opacity to see inside. Repeat a marker click to cycle depth. Shift-erase still stops at the model."));
    if (button(_u8L("All layers"),_u8L("Remove height limits to inspect the full stack. X and Y sections are kept."))) {
        if (view.plane==3) view.plane=0;
        view.low.z()=-1.e6; view.high.z()=1.e6;
    }
    ImGui::SameLine();
    if (button(_u8L("Reset cuts"),_u8L("Remove every section and layer limit without moving the camera or changing geometry."))) {
        view.plane=0; view.low.setConstant(-1.e6); view.high.setConstant(1.e6);
    }
    if (!layers.empty()) {
        int a = int(std::lower_bound(layers.begin(),layers.end(),float(view.low.z()))-layers.begin());
        int b = int(std::upper_bound(layers.begin(),layers.end(),float(view.high.z()))-layers.begin());
        int n=int(layers.size());
        a=std::clamp(a+1,1,n); b=std::clamp(b,1,n);
        if (hint(ImGui::SliderInt(_u8L("From").c_str(),&a,1,n,"%d",ImGuiSliderFlags_AlwaysClamp),_u8L("Raise the lowest visible layer to cut away material below it. Passing the upper limit moves both ends together."))) {
            if (view.plane==3) view.plane=0;
            view.low.z()=layers[a-1]; view.high.z()=layers[std::max(a,b)-1];
        }
        if (hint(ImGui::SliderInt(_u8L("To").c_str(),&b,1,n,"%d",ImGuiSliderFlags_AlwaysClamp),_u8L("Lower the highest visible layer to see down into a cavity. Passing the lower limit moves both ends together."))) {
            if (view.plane==3) view.plane=0;
            view.high.z()=layers[b-1]; view.low.z()=layers[std::min(a,b)-1];
        }
        ImGui::Text("Z %.2f - %.2f mm",layers[a-1],layers[b-1]);
        ImGui::SameLine();
        if (button(_u8L("One layer"),_u8L("Show the upper selected path height alone. Use this for line inspection. Meshes and drafts have no solid cross-section cap."))) {
            if (view.plane==3) view.plane=0;
            view.low.z()=view.high.z()=layers[b-1];
        }
    }
    ImGui::TextUnformatted(_u8L("Section").c_str());
    for (int i=0; i<3; ++i) {
        ImGui::SameLine();
        if (button(i==0?"X":i==1?"Y":"Z",i==0?
            _u8L("Cut at the center across plate X to inspect a side view. Move Cut toward larger X to reveal more until flipped.") : i==1?
            _u8L("Cut at the center across plate Y to inspect front-to-back depth. Move Cut toward larger Y to reveal more until flipped.") :
            _u8L("Make a horizontal cut halfway up the model, replacing the current height range. Raise Cut to see more layers until flipped."),view.plane==i+1)) {
            if (view.plane) {
                view.low[view.plane-1]=-1.e6;
                view.high[view.plane-1]=1.e6;
            }
            view.plane=i+1;
            view.flip=false;
            view.low[i]=-1.e6;
            view.high[i]=bounds.center()[i];
        }
    }
    if (view.plane) {
        const int d = view.plane-1;
        float val = float(view.flip ? view.low[d] : view.high[d]);
        if (check(_u8L("Flip cut"),view.flip,_u8L("Keep the opposite side of this plane at the same position. Use it to inspect the back of the cavity."))) {
            view.low[d]=-1.e6; view.high[d]=1.e6;
        }
        adjust(_u8L("Cut"),val,float(bounds.min[d]),float(bounds.max[d]),view.flip?
            _u8L("Move the section along the selected axis in plate coordinates. Increasing it hides more of the low side.") :
            _u8L("Move the section along the selected axis in plate coordinates. Increasing it reveals more of the high side."),"%.2f mm");
        (view.flip ? view.low[d] : view.high[d])=val;
    }
}

// A self-contained guide works offline, scales with the UI font and uses
// the same colors as the picking and draft tools.
void quick_start() {
    const float u=ImGui::GetFontSize();
    const ImVec2 screen=ImGui::GetIO().DisplaySize;
    const auto title=_u8L("Support Engineering guide");
    if (button(_u8L("Help"),_u8L("Open the illustrated guide to finding support problems, filling gaps and removing excess. Your camera and edits are preserved.")))
        ImGui::OpenPopup(title.c_str());
    if (!ImGui::IsPopupOpen(title.c_str())) return;
    ImGui::SetNextWindowPos({screen.x*.5f,screen.y*.5f},ImGuiCond_Always,{.5f,.5f});
    ImGui::SetNextWindowSize({std::min(screen.x*.94f,u*44),std::min(screen.y*.92f,u*36)});
    if (!ImGui::BeginPopupModal(title.c_str(),nullptr,ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoSavedSettings)) return;
    if (button(_u8L("Back to workspace"),_u8L("Close the guide. Resume the current tool with the same previews and camera."),true)) ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    ImGui::TextColored(amber,"%s",_u8L("Kept fills use real material on the next slice.").c_str());
    ImGui::Separator();
    ImGui::BeginChild("##steps",ImVec2(0,0));
    ImGui::TextWrapped("%s",_u8L("Reinforce a fragile part with Circle, Sphere or Triangle. Paint directly on the model, even without a suggestion. The green preview shows the extra soluble material. Each stroke applies immediately and Undo removes it.").c_str());
    ImGui::TextWrapped("%s",_u8L("Use Fill to surface under an overhang. Radius limits the footprint. Check the full height from the side before slicing.").c_str());
    auto step=[&](int stage,const std::string &heading,const std::string &description) {
        const ImVec2 origin=ImGui::GetCursorScreenPos();
        auto at=[&](float x,float y){return ImVec2(origin.x+x*u,origin.y+y*u);};
        auto *d=ImGui::GetWindowDrawList();
        d->AddRectFilled(at(0,0),at(10,7),IM_COL32(17,27,39,255),u*.4f);
        const ImU32 wall=IM_COL32(211,184,142,255),fill=IM_COL32(83,213,192,255);
        d->AddRectFilled(at(1,5.2f),at(9,6),wall,u*.2f);
        if (stage==0) {
            for (float dx:{-1.f,1.f}) {
                d->AddLine(at(5,5.2f),at(5+dx,3.2f),IM_COL32(155,177,203,255),u*.45f);
                d->AddLine(at(5+dx,3.2f),at(5+2*dx,1.7f),IM_COL32(155,177,203,255),u*.32f);
            }
            d->AddTriangleFilled(at(6,2.1f),at(5.2f,3.5f),at(6.8f,3.5f),IM_COL32(255,183,42,255));
            d->AddCircle(at(6,2.95f),1.2f*u,IM_COL32_WHITE,32,1.5f);
        } else {
            for (int j=0;j<6;++j)
                d->AddRectFilled(at(2.f+j,2.1f+j*.15f),at(3.f+j,5.2f),fill);
            if (stage==1) {
                d->AddLine(at(3,3.8f),at(6,3.8f),IM_COL32_WHITE,2.f);
                for (float x:{3.f,6.f}) d->AddCircleFilled(at(x,3.8f),u*.32f,IM_COL32_WHITE);
            } else {
                d->AddRectFilled(at(8,3),at(9,5.2f),IM_COL32(255,110,31,255));
                d->AddCircle(at(8.5f,4.1f),u*1.25f,IM_COL32_WHITE,36,2.f);
            }
        }
        d->AddLine(at(1,1.6f),at(8.5f,stage?2.7f:1.6f),wall,u*.85f);
        ImGui::Dummy({u*10,u*7});
        ImGui::SameLine(0,u);
        ImGui::BeginGroup();
        ImGui::TextColored(teal,"%s",heading.c_str());
        ImGui::TextWrapped("%s",description.c_str());
        ImGui::EndGroup();
        ImGui::Spacing();
    };
    step(0,_u8L("1   Add PVA"),_u8L("Choose Add PVA and click in a gap. Click again to extend the fill. Changes apply right away."));
    step(1,_u8L("2   Erase or undo"),_u8L("Drag with Erase or hold Shift while filling. Undo restores a stroke. Stop leaves editing."));
    step(2,_u8L("3   Save and reslice"),_u8L("Red means sealed. Purple means uncertain. Trim or remove problem areas and check again."));
    ImGui::Separator();
    ImGui::TextWrapped("%s",_u8L("Drag the background or Ctrl-drag the model to rotate. Scroll to zoom.").c_str());
    ImGui::EndChild();
    ImGui::EndPopup();
}

void Session::water_controls()
{
    // Keep the old result alive through edits that replace the cached plan.
    const auto issues=water_issues;
    if (!issues || issue_index>=issues->size()) return;
    const auto &issue=issues->at(issue_index);
    auto label=[&](size_t i) {
        return (boost::format(_u8L("Problem %1% of %2%   /   Fill %3%")) % (i+1) % issues->size() % issues->at(i).patch).str();
    };
    ImGui::SetNextItemWidth(-1);
    if (combo("##water_regions",label(issue_index),_u8L("Choose any problem area to zoom to it."))) {
        for (size_t i=0;i<issues->size();++i)
            if (ImGui::Selectable(label(i).c_str(),i==issue_index)) locate_water_issue(i);
        ImGui::EndCombo();
        return;
    }
    if (button(_u8L("Show problem"),_u8L("Center this problem area, even if it is inside the model.")))
        locate_water_issue(issue_index);
    ImGui::SameLine();
    if (button(_u8L("Show all"),_u8L("Fit the model and see all problem areas."))) fit=true;
    if (issues->size()>1) {
        ImGui::SameLine();
        if (button(_u8L("Next problem"),_u8L("Zoom to the next problem area."))) {
            locate_water_issue((issue_index+1)%issues->size());
            return;
        }
    }
    check(_u8L("See through walls"),water_xray,_u8L("Stripes show what is hidden. Turn this off to see only exposed areas."));
    constexpr double unit=Draft::pitch*Draft::pitch*Draft::pitch;
    const bool sealed=issue.access==Water::Access::Sealed;
    ImGui::TextColored(amber,_u8L("Fill volume   %.3f mm³").c_str(),unit*issue.cells.size());
    ImGui::TextWrapped("%s",sealed ?
        _u8L("Red means sealed by non-soluble material. Remove this area to slice.").c_str() :
        _u8L("Purple means uncertain. We could not verify an opening. Trim or remove this area and check again.").c_str());
    if (button(_u8L("Done"),_u8L("Return to normal colors. Unfixed fills still need water access."))) {
        water_issues.reset();
        fill_status=_u8L("Water access still needs review.");
        redraw();
        return;
    }
    ImGui::SameLine();
    if (button(_u8L("Remove this area"),_u8L("Erase this connected area. Undo restores it."))) {
        remember();
        auto kept=std::make_shared<Mask>(*work.accepted);
        for (const auto &cell:issue.cells) kept->erase(cell);
        remove_cells(issue.cells);
        work.accepted=std::move(kept);
        persist();
        if (!work.patches.empty()) check_kept_fills();
        else notice(_u8L("No accepted fills remain. Undo draft restores the removed area."));
    }
}

void Session::controls() {
    ImGui::TextColored(teal,"%s",_u8L("SUPPORT ENGINEERING").c_str());
    ImGui::SameLine();
    quick_start();
    if (!read_only && !batch_running) {
        ImGui::SameLine();
        if (button(advanced?_u8L("Guided"):_u8L("Advanced"),_u8L("Switch between automatic review and manual tools. Keep all draft work."))) {
            advanced=!advanced;
            if (!picking_gap) {
                target=Generated;
                reset_tool();
                navigation=true;
            }
        }
    }
    if (!read_only) {
        if (button(_u8L("Add PVA / Soluble Fill"),_u8L("Click in a gap to add soluble material."),!quick_tool && !painting_pva(),ImGui::GetContentRegionAvail().x*.55f))
            start_fill();
        ImGui::SameLine();
        if (button(_u8L("Erase"),_u8L("Drag over a fill to remove it. Undo restores it."),quick_tool)) {
            start_fill();
            if (picking_gap) { picking_gap=false; quick_tool=true; }
        }
        if (picking_gap || quick_tool || picking_recess || (target==Volume && !navigation)) {
            ImGui::SameLine();
            if (button(_u8L("Stop"),_u8L("Stop editing. Your changes stay in the project."))) cancel_gesture();
        }
        ImGui::PushID("soluble_tips");
        auto tip=[&](SB::Tip shape,const std::string &label,const std::string &help) {
            if (button(label,help,paint_tip==shape)) {
                start_fill();
                if (picking_gap) {
                    picking_gap=navigation=subtract=false;
                    paint_tip=shape;
                }
            }
        };
        tip(SB::Tip::Circle,_u8L("Circle"),_u8L("Paint a round coat on a surface. Radius sets its width. Thickness sets how far it sticks out."));
        ImGui::SameLine();
        tip(SB::Tip::Sphere,_u8L("Sphere"),_u8L("Paint a rounded brace on the side you touch. Increase the radius for a wider and thicker brace."));
        ImGui::SameLine();
        tip(SB::Tip::Triangle,_u8L("Triangle"),_u8L("Coat the mesh triangle under the pointer. Drag across several triangles to cover more."));
        ImGui::SameLine();
        tip(SB::Tip::Fill,_u8L("Fill to surface"),_u8L("Click an overhang to fill up from the plate or the first surface below. In a pocket, click the floor to fill up to the roof."));
        if (painting_pva()) {
            ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x*.6f);
            if (paint_tip!=SB::Tip::Triangle &&
                adjust(_u8L("Radius"),paint_radius,.5f,25.f,_u8L("Distance from the centre to the edge. Ctrl-click the value to enter millimetres."))) clear_hover();
            if ((paint_tip==SB::Tip::Circle || paint_tip==SB::Tip::Triangle) &&
                adjust(_u8L("Thickness"),paint_depth,.5f,12.f,_u8L("Depth of the coat on the outside of the model."))) clear_hover();
            ImGui::PopItemWidth();
            ImGui::TextWrapped("%s",(paint_tip==SB::Tip::Fill ?
                _u8L("Click an overhang or the floor of a pocket. Green shows the fill up to the roof.") :
                _u8L("Click or drag on the model to add PVA. Shift-drag to erase.")).c_str());
        }
        ImGui::PopID();
        const float half_width=(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f;
        if (button(_u8L("Auto suggest"),_u8L("Check the current slice for support still trapped after soluble material dissolves."),true,half_width) && !batch_running) {
            reset_tool();
            advanced=false;
            target=Generated;
            navigation=true;
            water_issues.reset();
            auto_requested=deferred_batch=true;
            batch_status.clear();
            message.clear();
            redraw();
        }
        ImGui::SameLine();
        if (button(_u8L("Clear all fills"),_u8L("Clear fills and suggestions on this plate. Undo restores them. The model, paint and filament settings stay the same."),false,-1))
            clear_fills();
        if (auto_requested && !batch_running && !picking_gap && !quick_tool && !painting_pva() && !water_issues && !advanced) {
            if (!ready || stale) ImGui::TextWrapped("%s",_u8L("Slice the plate, then return here for fresh suggestions.").c_str());
            else if (deferred_batch) ImGui::TextWrapped("%s",_u8L("Preparing suggestions...").c_str());
        }
        if (quick_tool) ImGui::TextWrapped("%s",_u8L("Drag over the fill to erase it.").c_str());
        else if (picking_gap) ImGui::TextWrapped("%s",_u8L("Click in a gap to fill it. Shift-drag to erase.").c_str());
        else if (!painting_pva() && !water_issues && !advanced && !auto_requested) ImGui::TextWrapped("%s",_u8L("Use Add PVA for gaps. Use a brush to reinforce any surface.").c_str());
        if (!batch_running) {
            if (button(_u8L("Undo"),_u8L("Undo the last edit (Ctrl+Z)."))) history(false);
            ImGui::SameLine();
            if (button(_u8L("Redo"),_u8L("Restore the last edit (Ctrl+Y)."))) history(true);
            ImGui::SameLine();
            ImGui::Text(_u8L("Fills: %d").c_str(),int(work.patches.size()));
            if (water_issues) {
                ImGui::SameLine();
                ImGui::TextColored(amber,_u8L("Review: %d").c_str(),int(water_issues->size()));
            }
        }
        if (!message.empty()) ImGui::TextWrapped("%s",message.c_str());
    }
    if (stale) ImGui::TextColored(amber,"%s",_u8L("Old slice. Reslice to update supports.").c_str());
    auto toggle_paths=[&](bool &visible, const std::string &label, const std::string &tip) {
        if (button(label,tip,!visible,-1)) {
            visible=!visible;
            refresh_selection=coverage_dirty=true;
            redraw();
        }
    };
    if (!read_only && !batch_running) {
        ImGui::Separator();
        if (!work.patches.empty()) {
            if (button(_u8L("Find water path"),_u8L("Check where water can enter after plate removal."),bool(water_issues),-1))
                check_kept_fills();
            if (!fill_status.empty()) ImGui::TextWrapped("%s",fill_status.c_str());
            if (water_issues) water_controls();
        }
        if (!save_status.empty()) ImGui::TextWrapped("%s",save_status.c_str());
        if (!work.pending.empty())
            ImGui::TextWrapped(_u8L("Suggestions excluded from save: %d").c_str(),int(work.pending.size()));
        if (button(_u8L("Save and reslice"),_u8L("Check water access, save and rebuild the supports."),true,-1))
            save_fills(false,true);
        if (button(_u8L("Save project"),_u8L("Save your fills without slicing."))) save_fills(false);
        ImGui::SameLine();
        if (button(_u8L("Save as..."),_u8L("Save a separate copy."))) save_fills(true);
    }
    if (button(_u8L("Exit workspace"),_u8L("Return to the normal canvas without slicing. Save the project to keep accepted drafts. Pending suggestions are temporary."))) { leave(); return; }
    if (!read_only) ImGui::SameLine();
    if (!read_only && button(work.patches.empty()?_u8L("Slice plate"):_u8L("Reslice only"),
        _u8L("Slice kept fills with their assigned filament and regenerate supports around them. Unkept previews expire. Check Filament in Preview."),work.patches.empty() && !picking_gap)) {
        slice_fills();
        return;
    }
    if (tower_offer && !work.patches.empty()) {
        if (button(save_tower?_u8L("Use suggested position, save and reslice"):_u8L("Use suggested position and reslice"),_u8L("Move only the prime tower to the suggested position. Check it in Preview after slicing."),true,-1)) {
            if (save_tower) {
                if (check_kept_fills() && check_tower(true)) {
                    save_tower=false;
                    message.clear();
                    save_fills(false,true);
                }
            } else slice_fills(true);
            return;
        }
    }
    if (!read_only && work.patches.empty() && !metadata(print_key(plate().get_index())).empty()) {
        ImGui::TextWrapped("%s",_u8L("Saved fills no longer match this plate. Disable them to slice the current geometry.").c_str());
        if (button(_u8L("Disable previous fills"),_u8L("Keep the old drafts in the project without using them for this plate."))) {
            save_metadata(print_key(plate().get_index()),{});
            plate().update_slice_result_valid_state(false);
            refresh_tower=true;
            message.clear();
        }
    }
    if (button(_u8L("Fit"),_u8L("Frame the whole plate geometry at the current viewing angle. Existing sections stay in place."))) fit = true;
    ImGui::SameLine();
    if (button(_u8L("Restore view"),_u8L("Return to the camera, filters and sections saved before the first focus or isolation. Available after focusing or isolating a location.")) && save_view) { view=previous; save_view=false; refresh_selection=true; }
    ImGui::SameLine();
    if (button(_u8L("Top"),_u8L("Look straight down the plate Z axis and fit the model. Useful for a plate-aligned prism."))) { view.camera.select_view("top"); fit=true; }
    ImGui::SameLine();
    if (button(_u8L("Iso"),_u8L("Fit the model in an angled overview to compare height and depth after a close-up."))) { view.camera.select_view("iso"); fit=true; }
    ImGui::Separator();
    if (advanced || read_only) {
        auto tab = [&](Target t, const std::string &text,const std::string &tip) {
            if (button(text,tip,target==t)) {
                target=t; message.clear(); reset_tool();
                if (target==Volume) navigation=true;
                // For multiple parts we do not allocate every selector in advance.
                if (t==ModelPaint && surfaces.size()==1) surfaces.front()->warm_selector();
            }
        };
        tab(Generated,_u8L("Supports"),_u8L("Inspect generated support, select risk markers or lines and propose a local draft. Shift-click combines markers. Block here edits the actual project."));
        if (!surfaces.empty()) {
            ImGui::SameLine(); tab(ModelPaint,_u8L("Surface"),_u8L("Paint real support enforcers or blockers on model faces. Left paints, Ctrl-drag orbits and Ctrl+Z undoes a project edit. Reslice to evaluate."));
            ImGui::SameLine(); tab(Volume,_u8L("3D draft"),_u8L("Design removable soluble fills even before slicing. Choose Add PVA / Soluble Fill to start. Hold Shift and left-drag over any draft to erase. Kept fills enter the next slice."));
        }
        if (virtual_printer()) {
            ImGui::SameLine(); tab(Inventory,_u8L("Virtual AMS"),_u8L("Manage local virtual bays and assign project filaments offline. No pairing or physical printer commands are used."));
        }
    }
    ImGui::PushID(advanced?int(target):picking_gap?-2:-1);
    ImGui::BeginChild("##toolRail",ImVec2(0,0));
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x*.56f);
    if (target != Inventory && !read_only && !batch_running) {
        if (std::any_of(surfaces.begin(),surfaces.end(),[](auto &s){return s->part().get_object()->instances.size()>1;}))
            check(_u8L("Paint all linked copies"),linked,_u8L("Allow support paint on a shared model part. All linked instances receive the same annotations. Separate a copy in Prepare to paint it independently."));
    }
    ImGui::Separator();
    if (target==ModelPaint && surfaces.size()==1) {
        auto &job = surfaces.front()->warming;
        if (job.valid() && job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ImGui::TextColored(teal,"%s",_u8L("Preparing surface brush...").c_str());
            if (owner) owner->schedule_extra_frame(50);
        }
    }
    if (!advanced && !read_only) {
        if (picking_gap || quick_tool || painting_pva()) fill_controls();
        if (!water_issues && !picking_gap && !quick_tool && !painting_pva() && !work.patches.empty()) {
            const auto stock=candidates();
            if (std::any_of(work.patches.begin(),work.patches.end(),[&](const Patch &p){return p.binding.resolve(stock)<=0;})) assignments();
            else if (ImGui::CollapsingHeader(_u8L("Find or change a fill").c_str())) assignments();
        }
        if (batch_running || (!picking_gap && !quick_tool && !painting_pva() && !water_issues &&
            (ready || pending.valid() || !work.pending.empty()) &&
            ((auto_requested && ready && !stale) || ImGui::CollapsingHeader(_u8L("Suggestions").c_str(),work.pending.empty()?0:ImGuiTreeNodeFlags_DefaultOpen))))
            guide();
    }
    else if (target==Generated) inspect();
    else if (target==Inventory) inventory();
    else tools();
    ImGui::Separator();
    if (ready) {
        toggle_paths(conventional,conventional?_u8L("Hide slicer supports"):_u8L("Show slicer supports"),
            _u8L("Show or hide the ordinary supports in the last slice."));
        if (has_soluble_paths())
            toggle_paths(show_soluble,show_soluble?_u8L("Hide soluble supports"):_u8L("Show soluble supports"),
                _u8L("Show or hide soluble supports in the last slice."));
    }
    if (hint(ImGui::CollapsingHeader(_u8L("Visibility and sections").c_str(),ImGuiTreeNodeFlags_DefaultOpen),
        _u8L("Expand to adjust opacity, support roles, visible layers and section planes. Collapsing keeps all settings."))) show_view();
    ImGui::PopItemWidth();
    ImGui::EndChild();
    ImGui::PopID();
}

void Session::input() {
    const auto &io = ImGui::GetIO();
    const Vec2d m = screen.mouse;
    const bool inside = m.x() > screen.left && m.x() < screen.left+screen.w && m.y()>=0 && m.y()<screen.h &&
        !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const bool edit = target==ModelPaint || (target==Volume && !navigation);
    const bool orbit_key=io.KeyAlt || io.KeyCtrl || io.KeySuper;
    const bool quick=target==Volume && (quick_tool || io.KeyShift) && !orbit_key;
    const auto brush = tool[target==Volume];
    auto &cam = view.camera;
    if (inside && io.MouseWheel != 0) {
        const bool reverse = wxGetApp().app_config->get_bool("reverse_mouse_wheel_zoom");
        cam.update_zoom((reverse ? -1 : 1)*io.MouseWheel);
        preview_at={-1,-1};
        redraw();
    }
    // Latch the operation at press. Releasing Shift first finishes the
    // erasure and consumes the remaining drag, never a pick or add stroke.
    // Explicit Shift strokes can trim even a detached draft. A plain drag
    // starting in empty space belongs to the camera, including in Eraser.
    bool empty_eraser_press=false;
    if (!dragging && inside && quick && !io.KeyShift && ImGui::IsMouseClicked(0) && !hit(m).part) {
        // A visible soluble cell can extend beyond the model silhouette.
        clear_hover();
        erase_dab(m);
        empty_eraser_press=hover.empty();
    }
    const bool erasing=quick_stroke || (!dragging && inside && quick && !empty_eraser_press);
    if (quick_hover!=erasing) {
        clear_hover();
        quick_hover=erasing;
        redraw();
    }
    if (erasing && (quick_stroke || (!ImGui::IsMouseClicked(1) && !ImGui::IsMouseClicked(2)))) {
        const bool press=!quick_stroke && ImGui::IsMouseClicked(0);
        if (press) {
            clear_hover();
            quick_stroke=true;
            dragging=1;
            last=m;
            orbit_gesture=false;
        }
        if (inside && !orbit_key && (press || (m-preview_at).squaredNorm()>.1)) {
            if (!quick_stroke) hover.clear();
            else {
                const double step=std::max(2.,cam.get_zoom()*erase_radius*.45);
                while ((m-last).norm()>=step) {
                    last+=(m-last).normalized()*step;
                    erase_dab(last);
                }
            }
            erase_dab(m);
            preview_at=m;
            upload_mask(ghost,hover);
            redraw();
        }
        if (inside) {
            const auto color=hover.empty()?IM_COL32(238,226,204,255):IM_COL32(255,135,41,255);
            ImGui::GetForegroundDrawList()->AddCircle(io.MousePos,float(cam.get_zoom()*erase_radius),color,48,2.f);
        }
        if (quick_stroke && (!io.MouseDown[0] || !quick || !inside)) {
            if (inside && !orbit_key) commit_erase();
            quick_stroke=false;
            dragging=0;
            clear_hover();
            redraw();
        }
        draw_marks(false);
        return;
    }
    if (inside && !dragging) {
        for (int i=0;i<3;++i) if (ImGui::IsMouseClicked(i)) {
            dragging=i+1;
            // Decide ownership only at button down. Do not re-test the
            // surface as a camera drag crosses the object.
            left_dragged=volume_background=false;
            force_orbit=orbit_key;
            orbit_gesture=force_orbit || (i==0 && empty_eraser_press);
            if (i==0 && edit && !orbit_gesture) {
                if (!hit(m).part) {
                    // Preserve single-click access to detached drafts and
                    // the Z plane, but never paint a drag across the model.
                    volume_background=target==Volume && (anchor_plane || subtract);
                    orbit_gesture=!volume_background;
                }
            }
            down=last=m;
            stroke.clear();
            break;
        }
    }
    // Latch the maximum excursion, even for a return to the press point
    // or a fast drag whose only new position arrives on button up.
    if (dragging && orbit_key) orbit_gesture=force_orbit=true;
    if (dragging==1 && (down-m).squaredNorm()>=16.) {
        left_dragged=true;
        if (!edit || volume_background) orbit_gesture=true;
    }
    const bool painting = edit && (dragging ? dragging==1 && !orbit_gesture : !io.KeyAlt && !io.KeyCtrl && !io.KeySuper);
    auto *dl = ImGui::GetForegroundDrawList();
    if (picking_gap && inside && !orbit_key && (!dragging || (dragging==1 && !orbit_gesture))) {
        const ImVec2 at=io.MousePos;
        const float r=ImGui::GetFontSize()*.8f;
        // A dark outline keeps the crosshair readable over white and black stock.
        auto crosshair=[&](ImU32 color,float width) {
            dl->AddCircle(at,r,color,32,width);
            dl->AddLine({at.x-r*1.45f,at.y},{at.x+r*1.45f,at.y},color,width);
            dl->AddLine({at.x,at.y-r*1.45f},{at.x,at.y+r*1.45f},color,width);
        };
        crosshair(IM_COL32(10,24,32,245),4.f);
        crosshair(IM_COL32(95,255,218,255),1.8f);
    } else if (picking_recess && inside && !dragging) {
        const Hit pick=hit(m);
        dl->AddCircle(io.MousePos,7.f,pick.part ? IM_COL32(58,252,208,255) : IM_COL32(255,168,80,255),32,2);
    }
    if (inside && painting && target==Volume) {
        if (painting_pva()) {
            paint_preview(m);
            const float r=paint_tip==SB::Tip::Triangle ? 6.f : float(cam.get_zoom()*paint_radius);
            const auto tint=hover.empty() ? IM_COL32(255,180,90,255) : IM_COL32(138,255,94,255);
            dl->AddCircle(io.MousePos,r,IM_COL32(15,25,35,220),48,4.f);
            dl->AddCircle(io.MousePos,r,tint,48,2.f);
            if (!hover.empty()) {
                const auto volume=(boost::format(_u8L("Add %.2f mm³")) % (hover.size()*std::pow(Draft::pitch,3))).str();
                const ImVec2 at{io.MousePos.x+14,io.MousePos.y+15};
                const auto size=ImGui::CalcTextSize(volume.c_str());
                dl->AddRectFilled({at.x-4,at.y-3},{at.x+size.x+4,at.y+size.y+3},IM_COL32(14,24,33,228),3.f);
                dl->AddText(at,tint,volume.c_str());
            }
        } else if ((m-preview_at).squaredNorm()>.1) {
            preview_at=m;
            manual(false);
            redraw();
        }
    } else if (ghost.count || (painting_pva() && preview_at.x()>=0.)) {
        clear_hover();
        redraw();
    }
    if (inside && painting && target!=Volume) {
        const ImU32 col = ink==Paint::ENFORCER ? IM_COL32(60,246,193,255) : ink==Paint::BLOCKER ? IM_COL32(255,123,93,255) : IM_COL32_WHITE;
        if (brush==Box && dragging) dl->AddRect({float(down.x()),float(down.y())},io.MousePos,col,0,0,2);
        else dl->AddCircle(io.MousePos,float(brush==Connected || brush==Smart ? 7. : cam.get_zoom()*radius),col,48,2);
        if (!stroke.empty()) {
            ImVec2 a{float(down.x()),float(down.y())};
            for (auto p : stroke) {
                ImVec2 b{float(p.x()),float(p.y())};
                dl->AddLine(a,b,col,3);
                a=b;
            }
        }
    }
    bool pick = false;
    if (dragging) {
        int key=dragging-1;
        // Keep small click jitter out of the camera and include the first
        // four pixels once navigation starts. Keep the original press until then.
        if (key==0 && left_dragged && orbit_gesture) {
            const Vec2d delta=m-last;
            if (inside && delta.squaredNorm()>0.) {
                const auto action=wxGetApp().app_config->get("left_mouse_drag_action");
                if (force_orbit || action.empty() || action=="2") {
                    const double speed=orbit_radians_per_pixel(*owner);
                    cam.rotate_on_sphere(delta.x()*speed,delta.y()*speed,false);
                } else if (action=="1")
                    cam.translate_world((cam.get_dir_up()*delta.y()-cam.get_dir_right()*delta.x())/cam.get_zoom());
                redraw();
            }
            last=m;
        }
        if (ImGui::IsMouseReleased(key) || !io.MouseDown[key]) {
            dragging=0;
            if (!inside) { stroke.clear(); ghost.count=0; preview_at={-1,-1}; return; }
            if (painting) {
                auto start=Clock::now();
                if (painting_pva()) finish_brush();
                else if (target==Volume) manual(true);
                else paint(hit(down),brush,ink);
                BOOST_LOG_TRIVIAL(info) << "Support Engineering stroke ms=" <<
                    std::chrono::duration<float,std::milli>(Clock::now()-start).count();
            } else if (key==0 && painting_pva() && !left_dragged && !orbit_key) {
                notice(view.model ? _u8L("Click on the model to paint a fill.") : _u8L("Show the model to paint a fill."));
            } else if (key==0 && !orbit_gesture && !left_dragged) {
                if (picking_gap) pick_gap(m);
                else if (picking_recess) pick_recess(m);
                else if (target==Volume) notice(_u8L("Choose Add PVA / Soluble Fill above to start placing a fill."));
                else pick=target==Generated;
            }
            stroke.clear();
            redraw();
        } else if (painting) {
            if (!painting_pva() && (brush==Disc || brush==Sphere)) {
                const double step = std::max(2.,cam.get_zoom()*(target==Volume?manual_radius:radius)*.45);
                while (inside && (m-last).norm()>=step) {
                    last += (m-last).normalized()*step;
                    stroke.push_back(last);
                    preview_at={-1,-1};
                }
            }
        } else if (key!=0) {
            Vec2d delta=m-last;
            const char *name = key==1 ? "right_mouse_drag_action" : "middle_mouse_drag_action";
            const bool orbit = orbit_gesture || wxGetApp().app_config->get(name)=="2";
            if (inside && delta.norm()>0) {
                if (orbit) cam.rotate_on_sphere(delta.x()*.008,delta.y()*.008,false);
                else cam.translate_world((cam.get_dir_up()*delta.y()-cam.get_dir_right()*delta.x())/cam.get_zoom());
                redraw();
            }
            last=m;
        }
    }
    draw_marks(pick);
}

void Session::draw_scene() {
    shader.start_using();
    shader.set_uniform("projection",screen.projection);
    shader.set_uniform("low",Vec3f(view.low.cast<float>()));
    shader.set_uniform("high",Vec3f(view.high.cast<float>()));
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    // In Through mode the front shell tints the paths behind it. Draw
    // exposed paths at full contrast and keep the selection on top.
    const bool water=bool(water_issues);
    auto draw_paths = [&] {
        if (water) {
            if (conventional) {
                if (view.bodies) body.draw(shader,water_support);
                if (view.transitions) transition.draw(shader,water_support);
                if (view.interfaces) interface_lines.draw(shader,water_support);
            }
            if (show_soluble) {
                if (view.bodies) soluble_paths[0].draw(shader,water_fill);
                if (view.transitions) soluble_paths[1].draw(shader,water_fill);
                if (view.interfaces) soluble_paths[2].draw(shader,water_fill);
            }
            return;
        }
        const float alpha = view.support_alpha * (stale ? .45f : 1);
        if (!view.solo || group<0) {
            if (conventional) {
                if (view.bodies) body.draw(shader,{.64f,.71f,.81f,alpha*.42f});
                if (view.transitions) transition.draw(shader,{.57f,.65f,.86f,alpha*.7f});
                if (view.interfaces) interface_lines.draw(shader,{.89f,.84f,.61f,alpha});
            }
            if (show_soluble) {
                const Color wash{.35f,.92f,.82f,alpha};
                if (view.bodies) soluble_paths[0].draw(shader,wash);
                if (view.transitions) soluble_paths[1].draw(shader,wash);
                if (view.interfaces) soluble_paths[2].draw(shader,wash);
            }
        }
    };
    auto draw_volumes=[&] {
        if (!view.draft) return;
        const auto identity=Transform3d::Identity();
        draft.draw(shader,water?water_fill:fill_color,identity,GL_TRIANGLES);
        if (!water) {
            other_fill.draw(shader,waiting_color,identity,GL_TRIANGLES);
            active_fill.draw(shader,preview_color,identity,GL_TRIANGLES);
        }
        if (ghost.count) {
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(-2.f,-2.f);
            ghost.draw(shader,(quick_hover || subtract)?Color{1,.32f,.06f,1.f}:Color{.45f,1,.18f,.9f},identity,GL_TRIANGLES);
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
    };
    if (view.through && !water) { draw_paths(); draw_volumes(); }
    if (view.model) {
        const bool sliced=!deposits.empty() && (surfaces.empty() || (view.sliced && target!=ModelPaint));
        if (!sliced) for (auto &s:surfaces) s->refresh_colors(shader);
        auto model=[&] {
            if (sliced) for (auto &[slot,batch]:deposits) {
                auto tint=water ? water_model : filament_color(slice_palette,slot,view.opacity);
                tint[3]=view.opacity;
                if (glVertexAttribDivisor) batch.draw_beads(shader,tint);
                else batch.draw(shader,tint);
            }
            else for (auto &s:surfaces) s->draw_shell(shader,project_palette,view.opacity,water);
        };
        // Prepass keeps an almost transparent mesh from blending random
        // back-facing fragments into the silhouette in triangle order.
        if (view.opacity < 1.f) {
            glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
            model();
            glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        }
        model();
    }
    if (view.annotations && !water) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-2.f,-2.f);
        for (auto &s : surfaces) {
            s->enforce.draw(shader,{.09f,.97f,.7f,1},s->world);
            s->block.draw(shader,{1,.35f,.22f,1},s->world);
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
    if (!view.through || water) draw_paths();
    else glDisable(GL_DEPTH_TEST);
    if (!water && target!=Volume) highlight.draw(shader,{1,.86f,.34f,1});
    glEnable(GL_DEPTH_TEST);
    draw_volumes();
    if (water_issues && view.draft && selected_overlay.count) {
        // Compare all hidden fragments against the same scene depth.
        // Draw visible faces last, so a hidden fill cannot cover an exposed one.
        auto draw_issues=[&] {
            const auto identity=Transform3d::Identity();
            if (issue_overlay.count) issue_overlay.draw(shader,water_problem,identity,GL_TRIANGLES);
            if (uncertain_overlay.count) uncertain_overlay.draw(shader,water_uncertain,identity,GL_TRIANGLES);
            const bool sealed=water_issues->at(issue_index).access==Water::Access::Sealed;
            selected_overlay.draw(shader,sealed?water_problem:water_uncertain,identity,GL_TRIANGLES);
        };
        if (water_xray) {
            glDepthMask(GL_FALSE);
            glDepthFunc(GL_GREATER);
            shader.set_uniform("behind_wall",true);
            draw_issues();
            shader.set_uniform("behind_wall",false);
            glDepthFunc(GL_LEQUAL);
            glDepthMask(GL_TRUE);
        }
        draw_issues();
    }
    if (!water && target==Volume && view.overlap && !quick_hover && !(subtract && !navigation) && ready && (!work.accepted->empty() || !work.pending.empty())) {
        if (coverage_dirty) update_coverage();
        // This is a diagnostic X-ray of the original deposits only. No
        // feedback to Print, blockers, tree routing or export.
        glDisable(GL_DEPTH_TEST);
        const Color orange{1.f,.48f,.06f,1.f};
        if (view.bodies) covered[0].draw(shader,orange);
        if (view.transitions) covered[1].draw(shader,orange);
        if (view.interfaces) covered[2].draw(shader,orange);
    }
    shader.stop_using();
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
}

void Session::render(int w,int h) {
    if (!initialized) {
        initialized=true;
        if (!shader.init_from_texts("SupportEngineering",{vertex,fragment}))
            notice(_u8L("This graphics driver could not start the workspace renderer."));
    }
    if (!shader.get_id()) { leave(); return; }
    poll();
    if (!read_only && (ready || pending.valid()) && !stale) {
        if (!plate().is_slice_result_valid() || plater().is_background_process_slicing()) stale=true;
        else if (const auto *source=plate().get_slice_result())
            stale=source->id!=source_id || source->support_use.stale;
    }
    if (auto_requested && !deferred_batch && ready && !stale && batch_material!=metadata(default_key)) {
        // The region selector lives in project metadata. Its change alone
        // need not invalidate G-code. Refit previews, never accepted fills.
        stop_batch();
        deferred_batch=true;
    }
    if (deferred_batch && !picking_gap && !quick_tool && !painting_pva() && ready && !stale && !advanced) analyze_batch();
    advance_batch();
    project_palette=palette(plater().get_extruder_colors_from_plater_config());
    for (auto &s : surfaces) s->refresh(shader);
    const float unit = ImGui::GetFontSize();
    screen.left = int(std::min(w*.48f,std::max(344.f,unit*24.f)));
    screen.w = std::max(1,w-screen.left);
    screen.h = std::max(1,h);
    screen.mouse = {ImGui::GetIO().MousePos.x,ImGui::GetIO().MousePos.y};
    glViewport(0,0,w,h);
    glDisable(GL_SCISSOR_TEST);
    GLfloat background[4];
    glGetFloatv(GL_COLOR_CLEAR_VALUE,background);
    glClearColor(.085f,.114f,.15f,1);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glClearColor(background[0],background[1],background[2],background[3]);
    ImGui::SetNextWindowPos({0,0});
    ImGui::SetNextWindowSize({float(screen.left),float(h)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{unit*.78f,unit*.7f});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{unit*.42f,unit*.28f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{unit*.36f,unit*.37f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg,ImVec4(.09f,.14f,.18f,1));
    ImGui::PushStyleColor(ImGuiCol_Text,white);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled,ImVec4(.66f,.75f,.83f,1));
    ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.18f,.26f,.33f,1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(.05f,.53f,.49f,1));
    ImGui::PushStyleColor(ImGuiCol_FrameBg,ImVec4(.19f,.29f,.36f,1));
    ImGui::PushStyleColor(ImGuiCol_Header,ImVec4(.12f,.35f,.37f,1));
    ImGui::Begin("##SupportEngineering",nullptr,(ImGuiWindowFlags_NoDecoration & ~ImGuiWindowFlags_NoScrollbar) |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    controls();
    ImGui::End();
    ImGui::PopStyleColor(7);
    ImGui::PopStyleVar(4);
    if (!owner) return;
    auto &cam = view.camera;
    cam.set_viewport(screen.left,0,screen.w,screen.h);
    if (fit) { cam.zoom_to_box(bounds,1.18); fit=false; }
    // Camera::set_viewport deliberately normalizes x/y to zero. Restore
    // the rail offset for the drawing pass to match project/unproject.
    glViewport(screen.left,0,screen.w,screen.h);
    BoundingBoxf3 projection_bounds = bounds;
    projection_bounds.offset(40.);
    cam.apply_projection(projection_bounds);
    screen.projection=cam.get_projection_matrix().matrix()*cam.get_view_matrix().matrix();
    screen.inverse=screen.projection.inverse();
    if (refresh_selection) select_paths();
    if (refresh_draft) update_volume();
    if (issue_dirty && water_issues) {
        Mask sealed,uncertain;
        for (size_t i=0;i<water_issues->size();++i) {
            if (i==issue_index) continue;
            const auto &issue=water_issues->at(i);
            auto &other=issue.access==Water::Access::Sealed ? sealed : uncertain;
            other.insert(issue.cells.begin(),issue.cells.end());
        }
        if (sealed.empty()) issue_overlay.count=0;
        else upload_mask(issue_overlay,sealed);
        if (uncertain.empty()) uncertain_overlay.count=0;
        else upload_mask(uncertain_overlay,uncertain);
        upload_mask(selected_overlay,water_issues->at(issue_index).cells);
        issue_dirty=false;
    }
    if (!work.patches.empty() || !work.pending.empty()) {
        const auto materials=candidates();
        auto color_for=[&](const Binding &binding) {
            const int slot=binding.resolve(materials);
            return slot>0 && slot<=int(project_palette.size()) ? project_palette[slot-1] : unassigned_color;
        };
        if (!work.patches.empty()) {
            fill_color=color_for(work.patches.front().binding);
            for (const auto &p:work.patches)
                if (!(p.binding==work.patches.front().binding)) { fill_color=unassigned_color; break; }
        }
        if (!work.pending.empty()) {
            // A selected preview can have a different assignment from the accepted drafts.
            const auto color=work.mixed_selection() ? unassigned_color : color_for(work.pending[work.current]->binding);
            // Darken very pale stock and lighten the rest to distinguish pending previews.
            const float tint=std::min({color[0],color[1],color[2]})>.65f?0.f:.45f;
            preview_color={tint+.55f*color[0],tint+.55f*color[1],tint+.55f*color[2],.94f};
        }
    }
    draw_scene();
    const bool popup=ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup);
    if (!popup && !batch_running) input();
    persist();
    glViewport(0,0,w,h);
    if (popup) return;
    auto *dl=ImGui::GetForegroundDrawList();
    const auto status = quick_hover || quick_tool ? _u8L("ERASE   •   Drag over a fill") :
        paint_tip==SB::Tip::Circle ? _u8L("CIRCLE   •   Paint a surface coat") :
        paint_tip==SB::Tip::Sphere ? _u8L("SPHERE   •   Paint a round brace") :
        paint_tip==SB::Tip::Triangle ? _u8L("TRIANGLE   •   Paint a mesh face") :
        paint_tip==SB::Tip::Fill ? _u8L("FILL TO SURFACE   •   Click an overhang") :
        picking_gap ? _u8L("ADD PVA   •   Click a gap") :
        water_issues ? (water_xray ? _u8L("WATER CHECK   •   Stripes = behind a surface") : _u8L("WATER CHECK   •   Visible surfaces only")) :
        stale ? _u8L("RESLICE TO UPDATE SUPPORTS") : _u8L("SUPPORT ENGINEERING");
    auto caption = [&](float y,ImU32 color,const std::string &text) {
        const float x = screen.left+unit;
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        dl->AddRectFilled({x-6,y-4},{x+size.x+6,y+size.y+4},IM_COL32(14,24,33,228),4.f);
        dl->AddText({x,y},color,text.c_str());
    };
    caption(unit,stale ? IM_COL32(255,190,88,255) : IM_COL32(108,228,213,255),status);
    if (view.draft && (!work.pending.empty() || !work.patches.empty())) {
        // Use the very same tints as the 3D batches. Wrap the key on narrow viewports.
        const float left=screen.left+unit;
        float x=left, y=3.f*unit;
        auto key=[&](const Color &color,const wxString &label) {
            const auto text=label.utf8_string();
            const float width=unit*1.35f+ImGui::CalcTextSize(text.c_str()).x;
            if (x>left && x+width>w-unit) { x=left; y+=2.f*unit; }
            dl->AddRectFilled({x-6,y-4},{x+width+6,y+unit+4},IM_COL32(14,24,33,228),4.f);
            const auto swatch=ImGui::ColorConvertFloat4ToU32({color[0],color[1],color[2],color[3]});
            dl->AddRectFilled({x,y},{x+unit,y+unit},swatch,2.f);
            dl->AddText({x+unit*1.35f,y},IM_COL32(235,244,250,255),text.c_str());
            x+=width+unit*1.4f;
        };
        if (water_issues) {
            key(water_model,_L("Original model"));
            key(water_fill,_L("Existing soluble fill"));
            key(water_support,_L("Conventional supports"));
            key(water_problem,_L("Sealed inside"));
            key(water_uncertain,_L("Access uncertain"));
        }
        const int n=int(work.pending.size());
        if (!water_issues && n>0) {
            key(preview_color,work.all && n>1 ? wxString::Format(_L("All previews selected (%d)"),n) :
                wxString::Format(_L("Selected preview #%d"),work.current+1));
            if (!work.all && n>1)
                key(waiting_color,wxString::Format(_L("Waiting for review (%d)"),n-1));
        }
        if (!water_issues && !work.patches.empty())
            key(fill_color,wxString::Format(_L_PLURAL("Soluble fill (%d)","Soluble fills (%d)",unsigned(work.patches.size())),int(work.patches.size())));
    }
    const auto shortcuts=[&]() -> std::string {
        if (target==Inventory) return _u8L("Select a bay to edit offline inventory");
        if (quick_hover || quick_tool)
            return !view.draft ? _u8L("Show fills to erase material") :
                hover.empty() ? _u8L("Point at a fill to see what will be erased") :
                _u8L("Left drag erases the orange cells");
        if (picking_recess) return _u8L("Click an inner wall     Esc cancels the pick");
        if (target==Generated) return read_only ? _u8L("Click a line or finding     Shift-click combines findings") :
            _u8L("Choose Add PVA / Soluble Fill for gaps     Click a marker to inspect");
        if (target==Volume) {
            if (painting_pva()) return _u8L("Green shows new material     Shift-drag erases     Esc stops painting");
            if (picking_gap) return _u8L("Click inside a gap     Click along it to extend     Esc stops filling");
            if (navigation) return _u8L("Choose Add PVA / Soluble Fill to start filling a gap");
            if (tool[1]==Box) return _u8L("Left drag opposite corners     Esc cancels");
            if (tool[1]==Connected || tool[1]==Smart) return _u8L("Click to fill a connected patch     Esc stops editing");
            return subtract?_u8L("Left drag cuts selected cells     Esc stops editing"):_u8L("Left drag adds green cells     Esc stops editing");
        }
        if (tool[0]==Box) return _u8L("Left drag from a face to select a rectangle     Ctrl+Z undo");
        if (tool[0]==Connected || tool[0]==Smart) return _u8L("Click a face to fill     Ctrl+Z undo     Ctrl+Y redo");
        return _u8L("Left drag paints support annotations     Ctrl+Z undo     Ctrl+Y redo");
    };
    const ImU32 muted=IM_COL32(181,206,219,255);
    caption(h-unit*4,quick_hover?IM_COL32(255,162,69,255):muted,shortcuts());
    if (target==Volume)
        caption(h-unit*6,muted,quick_hover || quick_tool ? _u8L("Ctrl+Z undo     Ctrl+Y redo") :
            _u8L("Shift + left drag erases any draft     Ctrl+Z undo     Ctrl+Y redo"));
    caption(h-unit*2,muted,wxGetApp().app_config->get("right_mouse_drag_action")=="2"?
        _u8L("Drag background   Ctrl-drag or right drag to orbit") :
        _u8L("Drag background   Ctrl-drag to orbit   Right drag to pan"));
}

} // namespace

static bool enabled(const PartPlate &target)
{
    auto *ui=wxGetApp().plater();
    return ui && ui->get_partplate_list().get_curr_plate()==&target &&
        !metadata(print_key(plate().get_index())).empty() && !ui->only_gcode_mode() && !ui->using_exported_file();
}

std::unique_ptr<Model> slicing_model(const Model &model, PartPlate &target)
{
    if (!model.model_info || !enabled(target) || &model!=&plater().model()) return {};
    const auto &plan=fill_plan();
    if (!plan.error.empty()) return {};
    auto result=std::make_unique<Model>(model);
    for (size_t i=0;i<plan.hosts.size();++i) {
        auto *host=result->objects[plan.hosts[i]];
        host->add_volume(*plan.geometry->objects[i]->volumes.front());
        host->invalidate_bounding_box();
    }
    return result;
}

std::vector<int> grouping_slots(std::vector<int> slots)
{
    if (!wxGetApp().plater() || plater().only_gcode_mode() || plater().using_exported_file())
        return slots;
    auto *current=plater().get_partplate_list().get_curr_plate();
    if (!current) return slots;
    const Binding selected=configured();
    if (selected.slot<=0 && !enabled(*current)) return slots;
    const auto available=candidates();
    auto include=[&](const Binding &binding) {
        const int slot=binding.resolve(available);
        if (slot>0 && std::find(slots.begin(),slots.end(),slot)==slots.end())
            slots.push_back(slot);
    };
    include(selected);
    // Even an incomplete water check should leave assigned filaments editable.
    // Reuse the plate registration. Never create an extrusion just to list a slot.
    if (enabled(*current)) {
        const auto &plan=fill_plan();
        if (plan.registration && plan.registration->location()==plan.key)
            for (const auto &patch:plan.registration->work.patches)
                include(patch.binding);
    }
    return slots;
}

bool save_grouping_change(const PartPlate &target)
{
    const auto *save=GroupingSave::current;
    if (!save || save->file.empty()) return true;
    if (&plate()!=&target || plate().id()!=save->plate_id ||
        plater().get_project_filename(".3mf")!=save->file) return false;
    return plater().save_project(false)==wxID_YES;
}

int reserved_paint_slot(bool refresh)
{
    if (!wxGetApp().plater() || !wxGetApp().preset_bundle) return 0;
    const auto &record = metadata(default_key);
    if (record.empty()) return 0;

    // UI thread only. Reuse the same binding resolution as the support
    // selector, including reorders and duplicates. Avoid decoding JSON or
    // searching the preset library on each frame of a brush stroke.
    static std::string cached_record;
    static std::vector<std::string> cached_names;
    static int slot = 0;
    const auto &names = wxGetApp().preset_bundle->filament_presets;
    if (refresh || record != cached_record || names != cached_names) {
        slot = std::max(0, configured().resolve(candidates()));
        cached_record = record;
        cached_names = names;
    }
    return slot;
}

void add_fill_slots(const PartPlate &target,std::vector<int> &slots)
{
    if (!enabled(target)) return;
    const auto &plan=fill_plan();
    if (!plan.error.empty()) return;
    slots.insert(slots.end(),plan.slots.begin(),plan.slots.end());
}

std::string fill_error(PartPlate &target)
{
    return enabled(target)?fill_plan().error:std::string{};
}

wxSizer *material_widget(wxWindow *parent)
{
    auto *row=new wxBoxSizer(wxHORIZONTAL);
    row->Add(new RegionChoice(parent),0,wxALIGN_CENTER_VERTICAL);
    return row;
}

void enter(const GCodeProcessorResult *source,bool start_filling) {
    if (!session || !session->matches()) {
        session=std::make_unique<Session>();
        session->collect();
    }
    auto &s = *session;
    if (s.ready && !s.read_only && !plate().is_slice_result_valid()) s.stale = true;
    if (source && !source->support_use.stale && !source->moves.empty() &&
        (!s.ready || s.stale || s.source_id != source->id)) {
        if (s.pending.valid()) { s.cancel=true; s.pending.wait(); }
        s.cancel=false;
        s.ready=false;
        s.picks.clear();
        s.multiple=false;
        s.reset_tool();
        s.tallest=0;
        if (!s.work.pending.empty() || !s.undo.empty() || !s.redo.empty()) {
            s.work.pending.clear(); s.work.current=0; s.work.all=false;
            // Discard commands tied to old path indices. Preserve independent
            // accepted edits and their history across the slice boundary.
            for (auto *stack : {&s.undo,&s.redo}) {
                for (auto &item:*stack) { item.pending.clear(); item.current=0; item.all=false; }
                stack->erase(std::unique(stack->begin(),stack->end(),[](auto &a,auto &b) {
                    return a.accepted==b.accepted && a.material_revision==b.material_revision;
                }),stack->end());
                while (!stack->empty() && stack->back().accepted==s.work.accepted &&
                       stack->back().material_revision==s.work.material_revision) stack->pop_back();
            }
            s.refresh_draft=true;
            s.notice(s.work.patches.empty() ? _u8L("Slice updated.") :
                     _u8L("Slice updated. Your fills are still here."));
        }
        s.stale=false;
        s.report={};
        s.marks.clear(); s.layers.clear();
        s.selected=s.group=s.path=-1;
        s.has_anchor=false;
        s.body.count=s.transition.count=s.interface_lines.count=s.highlight.count=0;
        for (auto &batch:s.soluble_paths) batch.count=0;
        s.deposits.clear();
        s.view.solo=false;
        s.view.plane=0;
        s.view.low.setConstant(-1.e6);
        s.view.high.setConstant(1.e6);
        s.save_view=false;
        s.start(*source);
        s.target=Generated;
    }
    if (start_filling) s.start_fill();
    wxGetApp().CallAfter([] {
        if (!session || !session->matches()) return;
        if (!session->read_only && plater().is_preview_shown()) wxGetApp().mainframe->select_tab(TAB_ID_PREPARE);
        if (!session) return;
        // Tab selection is asynchronous on Windows. Bind to the intended
        // canvas, even while Preview is still the current panel.
        session->owner=session->read_only ? plater().get_preview_canvas3D() : plater().get_view3D_canvas3D();
        session->owner->set_as_dirty();
    });
    redraw();
}

void launcher(int width,int height) {
    if (!wxGetApp().is_editor() || plater().printer_technology()!=ptFFF || width<1 || height<1) return;
    const float unit=ImGui::GetFontSize();
    ImGui::SetNextWindowPos({width*.5f,height-unit*.8f},ImGuiCond_Always,{.5f,1});
    ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.02f,.39f,.39f,1));
    ImGui::PushStyleColor(ImGuiCol_Text,white);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{unit,unit*.48f});
    ImGui::Begin("##EngineeringLauncher",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBackground);
    const bool review=button(_u8L("Support Engineering"),_u8L("Review the current slice, edit supports or manage soluble drafts."));
    if (width>unit*28.f) ImGui::SameLine();
    const bool fill=button(_u8L("Add PVA / Soluble Fill"),_u8L("Click inside a gap to add a fill. No prior slice needed."),true);
    if (review || fill) {
        auto *p=plater().get_partplate_list().get_curr_plate();
        if (p) enter(p->is_slice_result_valid() && !plater().is_background_process_slicing() ? p->get_slice_result() : nullptr,fill);
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

bool active(const GLCanvas3D *canvas) {
    return session && session->owner && (!canvas || session->owner==canvas);
}
bool owns_history() {
    // The workspace canvas consumes the key event. Both native support paint
    // (including Block here) and drafts must reach the same handler as the buttons.
    return active() && !session->read_only && session->target!=Inventory && !session->batch_running;
}
bool can_history(bool forward) {
    if (!owns_history()) return false;
    if (session->uses_draft_history())
        return !(forward ? session->redo : session->undo).empty();
    return forward ? plater().can_redo() : plater().can_undo();
}
bool route_history(bool forward) {
    if (!owns_history()) return false;
    if (!ImGui::GetIO().WantTextInput) session->history(forward);
    return true;
}
void cancel_gesture() {
    if (!active()) return;
    if (session->picking_gap || session->quick_tool || session->painting_pva()) {
        session->message.clear();
        if (!session->advanced) session->target=Generated;
    }
    session->reset_tool();
    session->navigation=true;
    redraw();
}
void leave() {
    if (!active()) return;
    session->stop_batch();
    session->owner->set_as_dirty();
    session->persist();
    session->owner=nullptr;
    if (session->refresh_tower) {
        session->refresh_tower=false;
        // Use the same footprint clamp and user notification as a change
        // to painted filament count, before Preview snapshots project_config.
        wxGetApp().CallAfter([] {
            if (auto *ui=wxGetApp().plater())
                if (auto *canvas=ui->get_view3D_canvas3D()) canvas->reload_scene(false);
        });
    }
    if (!session->advanced) session->target=Generated;
    session->reset_tool();
    std::vector<float>().swap(session->depth_buffer);
    session->stroke.clear();
    if (session->pending.valid()) session->cancel=true;
}
void reset() { session.reset(); cached=FillPlan{}; }
void draw(int w,int h) {
    if (!session->matches()) { leave(); reset(); return; }
    if (!session->read_only && !session->picking_gap && !session->painting_pva() && session->stale && plate().is_slice_result_valid() &&
        !plater().is_background_process_slicing()) {
        const auto *result = plate().get_slice_result();
        if (result && result->id != session->source_id && !result->moves.empty()) {
            leave();
            enter(result);
            return;
        }
    }
    session->render(w,h);
}
} // namespace Slic3r::GUI::SupportEngineering
