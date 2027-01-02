#ifndef slic3r_Format_PlainXml_hpp_
#define slic3r_Format_PlainXml_hpp_

#include <array>
#include <cstring>
#include <string_view>

namespace Slic3r {

// Reader for the empty elements which make up nearly all of a 3MF mesh, like <vertex x="1" y="2" z="3"/>.
// It accepts only text which any XML parser reads the same way. Entities, single quotes, non ASCII characters,
// repeated attributes and everything else out of the ordinary are left to the XML parser.
class PlainXmlElement
{
public:
    enum class Result { Complete, Incomplete, Other };

    // Reads one element starting at text. On success text is moved past it, and attributes() holds its names and values,
    // which are null terminated in place until restore(). Otherwise nothing changes. Incomplete means that end cuts the element.
    Result read(char *&text, char *end, std::string_view tag)
    {
        char *c = text;
        if (const Result r = expect(c, end, '<'); r != Result::Complete)
            return r;
        for (const char expected : tag)
            if (const Result r = expect(c, end, expected); r != Result::Complete)
                return r;
        m_size = 0;
        for (;;) {
            char *const after_last = c;
            c = skip_space(c, end);
            if (c == end)
                return Result::Incomplete;
            if (*c == '/') {
                ++ c;
                if (const Result r = expect(c, end, '>'); r != Result::Complete)
                    return r;
                break;
            }
            if (c == after_last || m_size == m_attributes.size())
                return Result::Other;
            char *const name = c;
            while (c != end && is_name(*c, c == name))
                ++ c;
            char *const name_end = c;
            if (c != end && c == name)
                return Result::Other;
            for (const char expected : { '=', '"' })
                if (const Result r = expect(c, end, expected); r != Result::Complete)
                    return r;
            char *const value = c;
            while (c != end && is_value(*c))
                ++ c;
            char *const value_end = c;
            if (const Result r = expect(c, end, '"'); r != Result::Complete)
                return r;
            const std::string_view key(name, name_end - name);
            for (size_t i = 0; i < m_size; i += 2)
                if (key == std::string_view(m_attributes[i], m_ends[i] - m_attributes[i]))
                    return Result::Other;
            m_attributes[m_size]     = name;
            m_ends[m_size]           = name_end;
            m_attributes[m_size + 1] = value;
            m_ends[m_size + 1]       = value_end;
            m_size += 2;
        }
        for (size_t i = 0; i < m_size; ++ i)
            *m_ends[i] = 0;
        text = c;
        return Result::Complete;
    }

    // Puts back the characters replaced by the null terminators.
    void restore()
    {
        for (size_t i = 0; i < m_size; i += 2) {
            *m_ends[i]     = '=';
            *m_ends[i + 1] = '"';
        }
        m_size = 0;
    }

    // Pairs of name and value like those Expat passes to its handlers. size() counts both.
    const char** attributes() { return m_attributes.data(); }
    unsigned int size() const { return (unsigned int)m_size; }

    static bool is_space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }
    static char* skip_space(char *c, const char *end)
    {
        while (c != end && is_space(*c))
            ++ c;
        return c;
    }

private:
    static Result expect(char *&c, const char *end, char expected)
    {
        if (c == end)
            return Result::Incomplete;
        return *c ++ == expected ? Result::Complete : Result::Other;
    }
    static bool is_name(char c, bool first)
    {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (! first && c >= '0' && c <= '9');
    }
    static bool is_value(char c) { return c >= ' ' && c < 127 && c != '"' && c != '<' && c != '&'; }

    std::array<const char*, 24> m_attributes;
    std::array<char*, 24>       m_ends;
    size_t                      m_size{ 0 };
};

} // namespace Slic3r

#endif // slic3r_Format_PlainXml_hpp_
