#pragma once

#include <juce_core/juce_core.h>
#include <cctype>

namespace Moonwake
{
// Bound recursion before passing data-only XML to XmlDocument.
inline bool boundedXml (const juce::String& text, int maximumNodes, int maximumDepth = 16)
{
    const auto bytes = text.toStdString();
    size_t cursor = 0;
    int depth = 0, nodes = 0;
    while (cursor < bytes.size())
    {
        if (bytes[cursor] != '<')
        {
            if (! std::isspace (static_cast<unsigned char> (bytes[cursor]))) return false;
            ++cursor;
            continue;
        }
        if (bytes.compare (cursor, 4, "<!--") == 0)
        {
            const auto end = bytes.find ("-->", cursor + 4);
            if (end == std::string::npos) return false;
            cursor = end + 3;
            continue;
        }
        if (cursor + 1 >= bytes.size() || bytes[cursor + 1] == '!') return false;
        char quote = 0;
        size_t end = cursor + 1;
        for (; end < bytes.size(); ++end)
        {
            const char c = bytes[end];
            if (quote != 0) { if (c == quote) quote = 0; }
            else if (c == '\'' || c == '"') quote = c;
            else if (c == '>') break;
        }
        if (end == bytes.size()) return false;
        if (bytes[cursor + 1] == '?')
        {
            if (bytes.compare (cursor, 5, "<?xml") != 0 || bytes[end - 1] != '?') return false;
        }
        else if (bytes[cursor + 1] == '/') { if (--depth < 0) return false; }
        else
        {
            if (depth == 0 && nodes > 0) return false;
            if (++nodes > maximumNodes) return false;
            if (++depth > maximumDepth) return false;
            if (bytes[end - 1] == '/') --depth;
        }
        cursor = end + 1;
    }
    return depth == 0 && nodes > 0;
}
}
