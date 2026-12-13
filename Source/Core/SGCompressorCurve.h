#pragma once
#include <algorithm>
#include <cmath>

namespace sg::dynamics
{
enum Mode { Compress, Upward, Limit, Expand, Gate, UpwardExpand, Dual };
inline constexpr int modeParam = 15, rangeParam = 16;
inline constexpr int ironGrip = 6, clearSummit = 7, gripHarmonicsParam = 17;

// Continuously differentiable positive part used for the knee on either side.
inline float kneeDepth (float over, float knee) noexcept
{
    if (knee <= 0.0f) return std::max (0.0f, over);
    const float half = 0.5f * knee;
    if (over <= -half) return 0.0f;
    if (over >= half) return over;
    const float x = over + half;
    return x * x / (2.0f * knee);
}

inline float gainDb (float level, float threshold, float ratio, float knee, int circuit,
                     int mode, float range) noexcept
{
    ratio = std::max (1.0f, ratio);
    if (circuit == 1) ratio = 1.0f + (ratio - 1.0f) * 1.12f;
    if (circuit == 2) ratio = std::min (30.0f, 1.0f + (ratio - 1.0f) * 1.15f);
    if (circuit == 3) ratio = 1.0f + (ratio - 1.0f) * 0.78f;
    knee *= circuit == 2 ? 0.35f : (circuit == 1 || circuit == 3 || circuit == 5 ? 1.2f : 1.0f);
    if (circuit == ironGrip)
    {
        // Lower ratios round off the transition. High ratios progressively
        // tighten the knee into the hard drum-squash region.
        const float grip = std::clamp ((ratio - 4.0f) / 16.0f, 0.0f, 1.0f);
        knee *= 1.45f - 1.27f * grip;
        ratio = 1.0f + (ratio - 1.0f) * (1.0f + 2.0f * grip * grip);
    }
    else if (circuit == clearSummit)
    {
        knee *= 1.55f;
    }
    const float above = kneeDepth (level - threshold, knee);
    const float below = kneeDepth (threshold - level, knee);
    const float compression = 1.0f - 1.0f / ratio;
    switch (mode)
    {
        case Upward:       return std::min (range, below * compression);
        case Limit:        return -above; // peak dynamics, without lookahead
        case Expand:       return -std::min (range, below * (ratio - 1.0f));
        case Gate:         return -std::min (range, below * 30.0f);
        case UpwardExpand: return std::min (range, above * (ratio - 1.0f));
        case Dual:         return std::min (range, below * compression) - above * compression;
        default:           return -above * compression;
    }
}
} // namespace sg::dynamics
