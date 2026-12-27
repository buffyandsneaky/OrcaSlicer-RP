#pragma once
#include <memory>

namespace Slic3r {
struct GCodeProcessorResult;
namespace GUI {
class GCodeViewer;

// One session per loaded Preview. The worker never references a plate or GUI.
class SupportReview {
public:
    SupportReview();
    ~SupportReview();
    void render(GCodeViewer &viewer, const GCodeProcessorResult &source, int width, int height, float scale);
private:
    struct State;
    std::unique_ptr<State> m_state;
};
}
}
