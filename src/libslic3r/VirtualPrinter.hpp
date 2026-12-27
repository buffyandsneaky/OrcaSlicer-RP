#pragma once
#include "libslic3r/Utils.hpp"
#include <boost/filesystem.hpp>
#include <cstdlib>
#include <string_view>

namespace Slic3r {
// A package marker also protects direct EXE launches. Latch before agent
// construction. A project or preset cannot turn a virtual session live.
inline bool virtual_printer()
{
    static const bool offline = [] {
        const char *value = std::getenv("ORCA_VIRTUAL_H2C");
        return (value && std::string_view(value) == "1") ||
               boost::filesystem::exists(boost::filesystem::path(resources_dir()) / "virtual-h2c.offline");
    }();
    return offline;
}
}
