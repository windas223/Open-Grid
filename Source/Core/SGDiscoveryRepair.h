#pragma once
#include <string>
#include <vector>
namespace sg::discovery::sourceRepair
{
// Only repair explicit missing-semicolon diagnostics at a statement boundary.
// Never guess DSP constants, change topology or suppress a failed runtime probe.
inline bool missingSemicolon (std::string& source, int line, const std::string& message)
{
    if (line < 1 || (message.find("expected ';' after") == std::string::npos &&
                     message.find("expected ‘;’ after") == std::string::npos)) return false;
    std::size_t start = 0;
    for (int i = 1; i < line; ++i) {
        auto next = source.find('\n', start);
        if (next == std::string::npos) return false;
        start = next + 1;
    }
    auto end = source.find('\n', start);
    if (end == std::string::npos) end = source.size();
    if (end <= start) return false;
    auto last = source.find_last_not_of(" \t\r", end ? end - 1 : 0);
    if (last == std::string::npos || last < start) return false;
    auto text = source.substr(start, last - start + 1);
    if (text.find("//") != std::string::npos || text.find("/*") != std::string::npos ||
        text.find('"') != std::string::npos || text.find('#') != std::string::npos ||
        text.find("SG_") != std::string::npos || source[last] == ';' || source[last] == '{') return false;
    source.insert(last + 1, ";");
    return true;
}
}
