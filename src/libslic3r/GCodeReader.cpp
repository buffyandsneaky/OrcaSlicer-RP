#include "GCodeReader.hpp"
#include <Shiny/ShinyMacros.h>
#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>
#include <boost/nowide/cstdio.hpp>
#include <boost/format.hpp>
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iomanip>
#include "PrintConfig.hpp"
#include "Utils.hpp"

#include "LocalesUtils.hpp"
#include "libslic3r.h"

#include <Shiny/Shiny.h>
#include <fast_float/fast_float.h>
#include <tbb/parallel_for.h>
#include <tbb/task_arena.h>
#include <tbb/task_group.h>
#include <functional>
#include <memory>
#include <utility>
#include <vector>
#include <string_view>
#include <sstream>
#include "Config.hpp"

namespace Slic3r {

const GCodeConfig& GCodeReader::default_config()
{
    static const GCodeConfig config;
    return config;
}

void GCodeReader::apply_config(const GCodeConfig &config)
{
    m_config                   = std::make_shared<const GCodeConfig>(config);
    m_use_relative_e_distances = config.use_relative_e_distances.value;
}

void GCodeReader::apply_config(const DynamicPrintConfig &config)
{
    auto applied = std::make_shared<GCodeConfig>(m_config ? *m_config : default_config());
    applied->apply(config, true);
    m_use_relative_e_distances = applied->use_relative_e_distances.value;
    m_config                   = std::move(applied);
}

const char* GCodeReader::decode_line(const char *ptr, const char *end, uint32_t &mask, double *axis_values, std::pair<const char*, const char*> &command)
{
    assert(is_decimal_separator_point());
    
    // command and args
    const char *c = ptr;
    {
        // Skip the whitespaces.
        command.first = skip_whitespaces(c);
        // Skip the command.
        c = command.second = skip_word(command.first);
        // Up to the end of line or comment.
		while (! is_end_of_gcode_line(*c)) {
            // Skip whitespaces.
            c = skip_whitespaces(c);
			if (is_end_of_gcode_line(*c))
				break;
            // Check the name of the axis.
            Axis axis = NUM_AXES_WITH_UNKNOWN;
            switch (*c) {
            case 'X': axis = X; break;
            case 'Y': axis = Y; break;
            case 'Z': axis = Z; break;
            case 'F': axis = F; break;
            //BBS: add I and J axis
            case 'I': axis = I; break;
            case 'J': axis = J; break;
            case 'E': axis = E; break;
            case 'P': axis = P; break;
            default:
                if (*c >= 'A' && *c <= 'Z')
                	// Unknown axis, but we still want to remember that such a axis was seen.
                	axis = UNKNOWN_AXIS;
                break;
            }
            if (axis != NUM_AXES_WITH_UNKNOWN) {
                // Try to parse the numeric value.
                double v;
                auto [pend, ec] = fast_float::from_chars(++ c, end, v);
                if (pend != c && is_end_of_word(*pend)) {
                    // The axis value has been parsed correctly.
                    if (axis != UNKNOWN_AXIS)
	                    axis_values[int(axis)] = v;
                    mask |= 1 << int(axis);
                    c = pend;
                } else
                    // Skip the rest of the word.
                    c = skip_word(c);
            } else
                // Skip the rest of the word.
                c = skip_word(c);
        }
    }

    // Skip the rest of the line.
    for (; ! is_end_of_line(*c); ++ c);
    return c;
}

const char* GCodeReader::skip_line_end(const char *c)
{
    if (*c == '\r')
        ++ c;
    if (*c == '\n')
        ++ c;
    return c;
}

const char* GCodeReader::parse_line_internal(const char *ptr, const char *end, GCodeLine &gline, std::pair<const char*, const char*> &command)
{
    PROFILE_FUNC();

    const char *c = decode_line(ptr, end, gline.m_mask, gline.m_axis, command);

    if (gline.has(E) && m_use_relative_e_distances)
        m_position[E] = 0;

    // Copy the raw string including the comment, without the trailing newlines.
    if (c > ptr) {
        PROFILE_BLOCK(copy_raw_string);
        gline.m_raw.assign(ptr, c);
    }

    if (m_verbose)
        std::cout << gline.m_raw << std::endl;

    return skip_line_end(c);
}

void GCodeReader::decode_buffer(const std::string &buffer, DecodedLines &lines)
{
    lines.clear();
    const char *const begin = buffer.c_str();
    const char *const end   = begin + buffer.size();
    for (const char *ptr = begin; *ptr != 0;) {
        DecodedLine line;
        line.begin = size_t(ptr - begin);
        std::pair<const char*, const char*> command;
        const char *line_end = decode_line(ptr, end, line.mask, line.axis, command);
        line.length = uint32_t(line_end - ptr);
        line.motion = motion(command);
        lines.push_back(line);
        ptr = skip_line_end(line_end);
    }
}

void GCodeReader::decode_file_lines(const std::string &text, size_t begin, size_t end, size_t file_pos, DecodedLines &lines, std::vector<size_t> &ends)
{
    const char *const data = text.c_str();
    for (const char *c = data + begin; c != data + end;) {
        const char *line_end = c;
        while (line_end != data + end && *line_end != '\r' && *line_end != '\n')
            ++ line_end;
        // Skip the line number.
        const char *ptr = skip_whitespaces(c);
        if (std::toupper(static_cast<unsigned char>(*ptr)) == 'N')
            ptr = skip_word(ptr);
        ptr = skip_whitespaces(ptr);
        DecodedLine line;
        line.begin = size_t(ptr - data);
        std::pair<const char*, const char*> command;
        line.length = uint32_t(decode_line(ptr, line_end, line.mask, line.axis, command) - ptr);
        line.motion = motion(command);
        lines.push_back(line);
        c = line_end;
        if (c != data + end && *c == '\r')
            ++ c;
        if (c != data + end && *c == '\n') {
            ++ c;
            ends.push_back(file_pos + (c - data));
        }
    }
}

GCodeReader::Motion GCodeReader::motion(const std::pair<const char*, const char*> &command)
{
    if (*command.first != 'G')
        return Motion::None;
    const int cmd_len = int(command.second - command.first);
    //BBS: add support of G2 and G3
    if (cmd_len == 2)
        return command.first[1] >= '0' && command.first[1] <= '3' ? Motion::Move : Motion::None;
    if (cmd_len == 3 && command.first[1] == '9')
        switch (command.first[2]) {
        case '0': return Motion::Absolute;
        case '1': return Motion::Relative;
        case '2': return Motion::SetPosition;
        default:  break;
        }
    return Motion::None;
}

void GCodeReader::update_coordinates(const GCodeLine &gline, Motion motion)
{
    PROFILE_FUNC();
    switch (motion) {
    case Motion::None:     return;
    case Motion::Absolute: m_relative_xyz = false; return;
    case Motion::Relative: m_relative_xyz = true; return;
    case Motion::Move:
    case Motion::SetPosition:
        for (size_t i = 0; i < NUM_AXES; ++ i)
            if (gline.has(Axis(i))) {
                // G92 sets the position even in relative mode.
                if (m_relative_xyz && motion == Motion::Move && i <= size_t(Z))
                    m_position[i] += gline.value(Axis(i));
                else
                    m_position[i] = gline.value(Axis(i));
            }
    }
}

template<typename ParseLineCallback, typename LineEndCallback>
bool GCodeReader::parse_file_raw_internal(const std::string &filename, ParseLineCallback parse_line_callback, LineEndCallback line_end_callback)
{
    FilePtr in{ boost::nowide::fopen(filename.c_str(), "rb") };
    if (in.f == nullptr) {
        BOOST_LOG_TRIVIAL(error) << "GCodeReader: failed to open " << filename;
        return false;
    }

    // Read the input stream 64kB at a time, extract lines and process them.
    std::vector<char> buffer(65536 * 10, 0);
    // Line buffer.
    std::string gcode_line;
    size_t file_pos = 0;
    m_parsing = true;
    for (;;) {
        size_t cnt_read = ::fread(buffer.data(), 1, buffer.size(), in.f);
        if (::ferror(in.f))
            return false;
        bool eof       = cnt_read == 0;
        auto it        = buffer.begin();
        auto it_bufend = buffer.begin() + cnt_read;
        while (it != it_bufend || (eof && ! gcode_line.empty())) {
            // Find end of line.
            bool eol    = false;
            auto it_end = it;
            for (; it_end != it_bufend && ! (eol = *it_end == '\r' || *it_end == '\n'); ++ it_end)
                if (*it_end == '\n')
                    line_end_callback(file_pos + (it_end - buffer.begin()) + 1);
            // End of line is indicated also if end of file was reached.
            eol |= eof && it_end == it_bufend;
            if (eol) {
                if (gcode_line.empty())
                    parse_line_callback(&(*it), &(*it_end));
                else {
                    gcode_line.insert(gcode_line.end(), it, it_end);
                    parse_line_callback(gcode_line.c_str(), gcode_line.c_str() + gcode_line.size());
                    gcode_line.clear();
                }
                if (! m_parsing)
                    // The callback wishes to exit.
                    return true;
            } else
                gcode_line.insert(gcode_line.end(), it, it_end);
            // Skip EOL.
            it = it_end; 
            if (it != it_bufend && *it == '\r')
                ++ it;
            if (it != it_bufend && *it == '\n') {
                line_end_callback(file_pos + (it - buffer.begin()) + 1);
                ++ it;
            }
        }
        if (eof)
            break;
        file_pos += cnt_read;
    }
    return true;
}

template<typename ParseLineCallback, typename LineEndCallback>
bool GCodeReader::parse_file_internal(const std::string &filename, ParseLineCallback parse_line_callback, LineEndCallback line_end_callback)
{
    GCodeLine gline;    
    return this->parse_file_raw_internal(filename, 
        [this, &gline, parse_line_callback](const char *begin, const char *end) {
            gline.reset();

            const char* begin_new = begin;
            begin_new = skip_whitespaces(begin_new);
            if (std::toupper(*begin_new) == 'N')
                begin_new = skip_word(begin_new);
            begin_new = skip_whitespaces(begin_new);
            this->parse_line(begin_new, end, gline, parse_line_callback);
        }, 
        line_end_callback);
}

bool GCodeReader::parse_file(const std::string &file, callback_t callback)
{
    BOOST_LOG_TRIVIAL(info) << __FUNCTION__ << boost::format(":  before parse_file %1%") % file.c_str();
    auto ret = this->parse_file_internal(file, callback, [](size_t) {});
    BOOST_LOG_TRIVIAL(info) << __FUNCTION__ << boost::format(":  finished parse_file %1%") % file.c_str();

    return ret;
}

namespace {

// Complete lines of a file with their decoded form.
struct FileText
{
    struct Piece {
        GCodeReader::DecodedLines lines;
        std::vector<size_t>       ends;
    };
    std::string        text;
    std::vector<Piece> pieces;
    bool               valid{ true };
};

} // namespace

bool GCodeReader::parse_file(const std::string &file, callback_t callback, std::vector<size_t> &lines_ends)
{
    lines_ends.clear();
    BOOST_LOG_TRIVIAL(info) << __FUNCTION__ << boost::format(":  before parse_file %1%") % file.c_str();

    FilePtr in{ boost::nowide::fopen(file.c_str(), "rb") };
    if (in.f == nullptr) {
        BOOST_LOG_TRIVIAL(error) << "GCodeReader: failed to open " << file;
        return false;
    }

    // While this thread calls back with the lines of one text, the next one is read and decoded by the others.
    constexpr size_t piece_size = 256 * 1024;
    const size_t     text_size  = piece_size * std::clamp(tbb::this_task_arena::max_concurrency(), 1, 32);
    std::string      rest;
    size_t           text_pos = 0;
    const auto read_text = [&in, &rest, &text_pos, text_size, piece_size](FileText &out) {
        out.text.swap(rest);
        rest.clear();
        out.pieces.clear();
        size_t complete = 0;
        for (bool eof = false; complete == 0 && ! eof;) {
            const size_t old_size = out.text.size();
            out.text.resize(old_size + text_size);
            const size_t count = ::fread(out.text.data() + old_size, 1, text_size, in.f);
            if (::ferror(in.f)) {
                out.text.clear();
                out.valid = false;
                return;
            }
            out.text.resize(old_size + count);
            eof = count == 0;
            if (eof)
                complete = out.text.size();
            else if (const size_t last = out.text.find_last_of('\n'); last != std::string::npos && last >= old_size)
                complete = last + 1;
        }
        rest.assign(out.text, complete, std::string::npos);
        out.text.resize(complete);

        std::vector<size_t> starts{ 0 };
        while (starts.back() < complete) {
            const size_t next = out.text.find('\n', std::min(complete, starts.back() + piece_size));
            starts.push_back(next == std::string::npos ? complete : next + 1);
        }
        out.pieces.resize(starts.size() - 1);
        tbb::parallel_for(size_t(0), out.pieces.size(), [&out, &starts, text_pos](size_t i) {
            decode_file_lines(out.text, starts[i], starts[i + 1], text_pos, out.pieces[i].lines, out.pieces[i].ends);
        });
        text_pos += complete;
    };

    FileText current, next;
    read_text(current);
    m_parsing = true;
    tbb::task_group group;
    while (current.valid && ! current.text.empty() && m_parsing) {
        group.run([&read_text, &next] { read_text(next); });
        try {
            for (FileText::Piece &piece : current.pieces) {
                lines_ends.insert(lines_ends.end(), piece.ends.begin(), piece.ends.end());
                this->parse_buffer(current.text, piece.lines, std::ref(callback));
                if (! m_parsing)
                    break;
            }
        } catch (...) {
            group.wait();
            throw;
        }
        group.wait();
        std::swap(current, next);
    }
    BOOST_LOG_TRIVIAL(info) << __FUNCTION__ << boost::format(":  finished parse_file %1%") % file.c_str();

    return current.valid;
}

bool GCodeReader::parse_file_raw(const std::string &filename, raw_line_callback_t line_callback)
{
    return this->parse_file_raw_internal(filename,
        [this, line_callback](const char *begin, const char *end) { line_callback(*this, begin, end); }, 
        [](size_t){});
}

const char* GCodeReader::axis_pos(const char *raw_str, char axis)
{
    const char *c = raw_str;
    // Skip the whitespaces.
    c = skip_whitespaces(c);
    // Skip the command.
    c = skip_word(c);
    // Up to the end of line or comment.
    while (! is_end_of_gcode_line(*c)) {
        // Skip whitespaces.
        c = skip_whitespaces(c);
        if (is_end_of_gcode_line(*c))
            break;
        // Check the name of the axis.
        if (*c == axis)
            return c;
        // Skip the rest of the word.
        c = skip_word(c);
    }
    return nullptr;
}

bool GCodeReader::GCodeLine::has(char axis) const
{
    const char *c = m_raw.c_str();
    // Skip the whitespaces.
    c = skip_whitespaces(c);
    // Skip the command.
    c = skip_word(c);
    // Up to the end of line or comment.
    while (! is_end_of_gcode_line(*c)) {
        // Skip whitespaces.
        c = skip_whitespaces(c);
        if (is_end_of_gcode_line(*c))
            break;
        // Check the name of the axis.
        if (*c == axis)
            return true;
        // Skip the rest of the word.
        c = skip_word(c);
    }
    return false;
}

std::string_view GCodeReader::GCodeLine::axis_pos(char axis) const
{
    const std::string &s = this->raw();
    const char *c = GCodeReader::axis_pos(this->raw().c_str(), axis);
    return c ? std::string_view{ c, s.size() - (c - s.data()) } : std::string_view();
}

bool GCodeReader::GCodeLine::has_value(std::string_view axis_pos, float &value)
{
    if (const char *c = axis_pos.data(); c) {
        // Try to parse the numeric value.
        double v = 0.;
        const char *end = axis_pos.data() + axis_pos.size();
        auto [pend, ec] = fast_float::from_chars(++ c, end, v);
        if (pend != c && is_end_of_word(*pend)) {
            // The axis value has been parsed correctly.
            value = float(v);
            return true;
        }
    }
    return false;
}

bool GCodeReader::GCodeLine::has_value(char axis, float &value) const
{
    assert(is_decimal_separator_point());
    const char *c = m_raw.c_str();
    // Skip the whitespaces.
    c = skip_whitespaces(c);
    // Skip the command.
    c = skip_word(c);
    // Up to the end of line or comment.
    while (! is_end_of_gcode_line(*c)) {
        // Skip whitespaces.
        c = skip_whitespaces(c);
        if (is_end_of_gcode_line(*c))
            break;
        // Check the name of the axis.
        if (*c == axis) {
            // Try to parse the numeric value.
            char   *pend = nullptr;
            double  v = strtod(++ c, &pend);
            if (pend != nullptr && is_end_of_word(*pend)) {
                // The axis value has been parsed correctly.
                value = float(v);
                return true;
            }
        }
        // Skip the rest of the word.
        c = skip_word(c);
    }
    return false;
}

void GCodeReader::GCodeLine::set(const Axis axis, const float new_value, const int decimal_digits)
{
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(decimal_digits) << new_value;

    char match[3] = " X";
    if (int(axis) < 3)
        match[1] += int(axis);
    else if (axis == F)
        match[1] = 'F';
    //BBS： handle I and J axis
    else if (axis == I)
        match[1] = 'I';
    else if (axis == J)
        match[1] = 'J';
    else {
        assert(axis == E);
        match[1] = 'E';
    }

    if (this->has(axis)) {
        size_t pos = m_raw.find(match)+2;
        size_t end = m_raw.find(' ', pos+1);
        m_raw = m_raw.replace(pos, end-pos, ss.str());
    } else {
        size_t pos = m_raw.find(' ');
        if (pos == std::string::npos)
            m_raw += std::string(match) + ss.str();
        else
            m_raw = m_raw.replace(pos, 0, std::string(match) + ss.str());
    }
    m_axis[axis] = new_value;
    m_mask |= 1 << int(axis);
}

}
