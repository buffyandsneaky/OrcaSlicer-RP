#pragma once
#include <memory>
#include <string>
#include <vector>

class wxWindow;
class wxSizer;

namespace Slic3r {
class Model;
struct GCodeProcessorResult;
namespace GUI {
class GLCanvas3D;
class PartPlate;

// One working session per running Plater. Only the owning canvas routes input.
namespace SupportEngineering {
std::unique_ptr<Model> slicing_model(const Model &model, PartPlate &target);
void add_fill_slots(const PartPlate &target,std::vector<int> &slots);
std::string fill_error(PartPlate &target);
wxSizer *material_widget(wxWindow *parent);
void enter(const GCodeProcessorResult *source, bool start_filling = false);
void launcher(int width, int height);
bool active(const GLCanvas3D *canvas = nullptr);
double orbit_radians_per_pixel(const GLCanvas3D &canvas);
void draw(int width, int height);
bool owns_history();
bool can_history(bool forward);
bool route_history(bool forward);
void cancel_gesture();
void leave();
void reset();
}
}
}
