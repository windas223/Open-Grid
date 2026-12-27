// =============================================================================
//  Open Grid - v39: parameter values as text, without JUCE
//    parseParamText  - what the user typed ("440 Hz", "2.5k", "-6 dB", "120 ms",
//                      "1.2 s", "50 %", a choice name or its number) -> value in
//                      the parameter's own units, clamped to its range
//    shortFloat      - the shortest text that reads back to exactly the same float
//                      (small, exact preset files)
//  Header-only: used by the full-screen editors (type value / paste) and the
//  preset writer, and unit-tested in Core.
// =============================================================================
#pragma once
#include "SGNode.h"
#include <charconv>
#include <optional>
#include <string>
#include <cctype>
#include <cmath>
#include <algorithm>

namespace sg
{
inline std::string shortFloat (float v)
{
    if (! std::isfinite (v)) v = 0.0f;
    if (v == 0.0f) return "0";
    char buf[32];
    const auto r = std::to_chars (buf, buf + sizeof (buf), v);
    return std::string (buf, r.ptr);
}

inline std::optional<float> parseParamText (const ParamSpec& ps, const std::string& textIn)
{
    std::string t;
    for (char c : textIn) t += (char) std::tolower ((unsigned char) c);
    while (! t.empty() && std::isspace ((unsigned char) t.back())) t.pop_back();
    size_t b = 0; while (b < t.size() && std::isspace ((unsigned char) t[b])) ++b;
    t = t.substr (b);
    if (t.empty()) return std::nullopt;
    if (ps.unrestricted)
    {
        std::replace (t.begin(), t.end(), ',', '.');
        const char* first = t.data(); const char* last = first + t.size();
        if (*first == '+') ++first;
        float value = 0.0f;
        const auto result = std::from_chars (first, last, value, std::chars_format::general);
        if (result.ec != std::errc{} || result.ptr != last || !std::isfinite (value)) return std::nullopt;
        return value;
    }
    auto clampV = [&ps] (float v) { v = std::clamp (v, std::min (ps.minV, ps.maxV), std::max (ps.minV, ps.maxV)); return (ps.isInt || ps.isChoice()) ? std::round (v) : v; };
    if (ps.isChoice())
    {
        for (size_t i = 0; i < ps.choices.size(); ++i)
        {
            std::string c; for (char ch : ps.choices[i]) c += (char) std::tolower ((unsigned char) ch);
            if (c == t) return (float) i;
        }
        for (size_t i = 0; i < ps.choices.size(); ++i)          // unique prefix
        {
            std::string c; for (char ch : ps.choices[i]) c += (char) std::tolower ((unsigned char) ch);
            if (c.rfind (t, 0) == 0) return (float) i;
        }
    }
    // number (C locale; a decimal comma also works)
    std::string num;
    size_t i = 0;
    for (; i < t.size(); ++i)
    {
        const char c = t[i];
        if (std::isdigit ((unsigned char) c) || c == '.' || ((c == '-' || c == '+') && num.empty())) num += c;
        else if (c == ',' ) num += '.';
        else if ((c == 'e') && ! num.empty() && i + 1 < t.size() && (std::isdigit ((unsigned char) t[i + 1]) || t[i + 1] == '-')) num += c;
        else break;
    }
    if (num.empty() || num == "-" || num == "+" || num == ".") return std::nullopt;
    char* end = nullptr;
    double v = std::strtod (num.c_str(), &end);
    if (end == num.c_str()) return std::nullopt;
    std::string unit = t.substr (i);
    unit.erase (std::remove_if (unit.begin(), unit.end(), [] (char c) { return std::isspace ((unsigned char) c) != 0; }), unit.end());
    if (ps.isChoice()) return clampV ((float) v);                // a number picks the item (0-based)
    // multipliers / units
    double mult = 1.0;
    if (unit.rfind ("khz", 0) == 0)      { mult = 1000.0; unit = "hz"; }
    else if (unit == "k")                { mult = 1000.0; unit.clear(); }
    if (ps.unit == "ms")
    {
        if (unit == "s" || unit == "sec") v *= 1000.0;
    }
    else if (ps.unit == "s")
    {
        if (unit == "ms") v /= 1000.0;
    }
    v *= mult;
    if (ps.unit == "%" && unit.empty() && ps.maxV <= 1.0f && std::abs (v) > 1.0) v /= 100.0;   // "50" on a 0..1 percent knob
    if (ps.unit == "pitchHz")
    {
        // typed with Hz (or a bare number above the pitch range) means a frequency; "st" / "note" means the pitch itself
        if (unit == "hz" || (unit.empty() && v > (double) ps.maxV)) return clampV (freqToPitch ((float) v));
        return clampV ((float) v);
    }
    return clampV ((float) v);
}
} // namespace sg
