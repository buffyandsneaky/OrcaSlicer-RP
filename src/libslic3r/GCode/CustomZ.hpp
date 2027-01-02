#pragma once

#include <cmath>
#include <string_view>
#include <system_error>

#include <fast_float/fast_float.h>

namespace Slic3r {
// The caller captures Z *before* expanding the template. A template is free
// to write position[2] itself, so reading the writer afterwards can add a lift twice.
// Only explicit axes are knowable here. Firmware docking stays opaque.
inline bool custom_gcode_z(std::string_view code, double start, double &result, bool bambu = false)
{
    double z = start;
    bool absolute = true;
    bool changed = false;
    while (!code.empty()) {
        const auto end = code.find('\n');
        auto line = code.substr(0, end);
        code.remove_prefix(end == std::string_view::npos ? code.size() : end + 1);
        line = line.substr(0, line.find(';'));
        const auto pos = line.find_first_not_of(" \t\r");
        if (pos == std::string_view::npos)
            continue;
        line.remove_prefix(pos);
        const auto cmd = line.substr(0, line.find_first_of(" \t\r"));
        if (cmd == "G90" || cmd == "G91") {
            absolute = cmd == "G90";
            continue;
        }
        const bool reset = cmd == "G92" || (bambu && cmd == "M9711");
        if (!reset && cmd != "G0" && cmd != "G1" && cmd != "G2" && cmd != "G3" &&
            cmd != "G00" && cmd != "G01" && cmd != "G02" && cmd != "G03")
            continue;
        line.remove_prefix(cmd.size());
        while (!line.empty()) {
            const auto word = line.find_first_not_of(" \t\r");
            if (word == std::string_view::npos)
                break;
            line.remove_prefix(word);
            const auto token = line.substr(0, line.find_first_of(" \t\r"));
            line.remove_prefix(token.size());
            if (token.size() < 2 || token.front() != 'Z')
                continue;
            const char *first = token.data() + 1;
            const char *last  = token.data() + token.size();
            if (*first == '+')
                ++first;
            double value = 0.;
            const auto parsed = fast_float::from_chars(first, last, value);
            if (parsed.ec == std::errc{} && parsed.ptr == last && std::isfinite(value)) {
                z = absolute || reset ? value : z + value;
                changed = true;
            }
        }
    }
    if (!changed || !std::isfinite(z))
        return false;
    result = z;
    return true;
}
} // namespace Slic3r
