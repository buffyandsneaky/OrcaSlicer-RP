#pragma once

#include <boost/log/trivial.hpp>
#include <chrono>
#include <cstdlib>

namespace Slic3r::GUI {

// Opt-in host timings. The monotonic endpoints allow a frame presentation to
// be correlated with input and worker events without including log I/O.
class PaintTrace {
    using Clock = std::chrono::steady_clock;
public:
    explicit PaintTrace(const char *stage) : m_stage(stage), m_begin(enabled() ? Clock::now() : Clock::time_point{}) {}
    void next(const char *stage) {
        if (!enabled()) return;
        const auto end = Clock::now();
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(end.time_since_epoch()).count();
        BOOST_LOG_TRIVIAL(info) << "paint_trace stage=" << m_stage << " end_us=" << us
            << " duration_us=" << std::chrono::duration_cast<std::chrono::microseconds>(end - m_begin).count();
        m_stage = stage;
        m_begin = Clock::now();
    }
    ~PaintTrace() { if (enabled()) next(nullptr); }
    static bool enabled() {
        static const bool on = std::getenv("ORCA_PAINT_TRACE") != nullptr;
        return on;
    }
private:
    const char *m_stage;
    Clock::time_point m_begin;
};

} // namespace Slic3r::GUI
