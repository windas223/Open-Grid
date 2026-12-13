// =============================================================================
//  Open Grid - v38: what a code-declared control (ui ... / SG_UI) points at
//    name            -> this module's own parameter / output / variable (as before)
//    macro1..macroN  -> host macro N
//    Module.Param    -> a parameter (or output) of another module, matched by its
//                       label or type name; case, spaces and punctuation ignored
//                       ("Filter1.Cutoff" finds the module "Filter 1", param "Cutoff")
//  Header-only, no JUCE: shared by Spectra Script, C++ Code and the Panel builder.
// =============================================================================
#pragma once
#include <string>
#include <cctype>
#include <cstdlib>

namespace sg
{
struct UiTarget
{
    int macro = -1;                  // 0-based host macro, -1 = not a macro
    std::string module, param;       // other module (both non-empty), else local
    bool isMacro() const    { return macro >= 0; }
    bool isExternal() const { return ! module.empty() && ! param.empty(); }
    bool isLocal() const    { return ! isMacro() && ! isExternal(); }
};

// lower-case letters and digits only - the key used for matching names
inline std::string uiKey (const std::string& s)
{
    std::string k;
    for (unsigned char c : s) if (std::isalnum (c)) k += (char) std::tolower (c);
    return k;
}

inline UiTarget parseUiTarget (const std::string& name, int numMacros)
{
    UiTarget t;
    if (name.size() > 5 && name.compare (0, 5, "macro") == 0)
    {
        bool digits = true;
        for (size_t i = 5; i < name.size(); ++i) digits &= std::isdigit ((unsigned char) name[i]) != 0;
        if (digits && name.size() <= 10)
        {
            const int n = std::atoi (name.c_str() + 5);
            if (n >= 1 && n <= numMacros) t.macro = n - 1;
            return t;
        }
    }
    const auto dot = name.find ('.');
    if (dot != std::string::npos && dot > 0 && dot + 1 < name.size())
    {
        t.module = name.substr (0, dot);
        t.param = name.substr (dot + 1);
    }
    return t;
}

// true if 'name' refers outside the module (macro or other module); such names skip local checks
inline bool isOutsideUiTarget (const std::string& name, int numMacros)
{
    const auto t = parseUiTarget (name, numMacros);
    return t.isMacro() || t.isExternal();
}
} // namespace sg
