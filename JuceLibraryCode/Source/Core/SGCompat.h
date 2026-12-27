// =============================================================================
//  Open Grid - port compatibility (v37): how well a module fits a cable from / to a port of a given signal type.
//  UI-free, unit-tested. Used by the quick-add popup (drop a cable on empty space) and the module browser.
// =============================================================================
#pragma once
#include "SGNode.h"
#include <algorithm>

namespace sg::compat
{
// signal of type 'from' into a port of type 'to': 1 = native, 0.6 = useful (audio-rate modulation), 0.4 = possible, 0 = no
inline float fit (SigType from, SigType to) noexcept
{
    if (from == to) return 1.0f;
    switch (from)
    {
        case SigType::Audio: return to == SigType::Mod ? 0.6f : to == SigType::Phase ? 0.4f : 0.0f;     // FM / AM / audio-rate mod
        case SigType::Mod:   return to == SigType::Audio ? 0.4f : to == SigType::Pitch ? 0.4f : to == SigType::Phase ? 0.4f : 0.0f;
        case SigType::Pitch: return to == SigType::Mod ? 0.4f : 0.0f;
        case SigType::Gate:  return to == SigType::Mod ? 0.4f : 0.0f;
        case SigType::Phase: return to == SigType::Mod || to == SigType::Audio ? 0.4f : 0.0f;
    }
    return 0.0f;
}
// a module that would receive a signal of type t (fromOutput: the cable starts at an output, so the module needs an input)
// or deliver one to an input of type t. Knob-modulation inputs (autoMod) count a little less than real inputs.
inline float moduleFit (const NodeSpec& s, SigType t, bool fromOutput) noexcept
{
    float best = 0.0f;
    if (fromOutput) for (auto& p : s.ins)  best = std::max (best, fit (t, p.type) * (p.autoMod ? 0.85f : 1.0f));
    else            for (auto& p : s.outs) best = std::max (best, fit (p.type, t));
    return best;
}
// the port index a new cable should use (-1 = none fits)
inline int bestPort (const NodeSpec& s, SigType t, bool fromOutput) noexcept
{
    int bi = -1; float bf = 0.0f;
    const auto& ports = fromOutput ? s.ins : s.outs;
    for (int i = 0; i < (int) ports.size(); ++i)
    {
        const float f = fromOutput ? fit (t, ports[(size_t) i].type) * (ports[(size_t) i].autoMod ? 0.85f : 1.0f) : fit (ports[(size_t) i].type, t);
        if (f > bf + 1.0e-6f) { bf = f; bi = i; }
    }
    return bi;
}
constexpr float kCompatible = 0.55f;      // >= : shown by the "compatible only" filter
} // namespace sg::compat
