#pragma once
#include <algorithm>
#include <cmath>
namespace sg {
// Time-domain ramp, independent of host block size. No allocations or locks.
struct ParameterRamp {
    static constexpr double milliseconds = 1.5;
    double start = 0, target = 0, current = 0, remaining = 0;
    double blockStart = 0, blockStep = 0, blockRemaining = 0;
    void snap(double v) noexcept { start = target = current = blockStart = v; remaining = blockStep = blockRemaining = 0; }
    void advance(double v, double rate, int samples, bool discrete = false) noexcept {
        if (discrete) { snap(v); return; }
        if (v != target) { start = current; target = v; remaining = std::max(1.0, std::round(rate * milliseconds * .001)); }
        blockStart = current; blockRemaining = remaining;
        blockStep = remaining > 0 ? (target-current)/remaining : 0;
        const double n = std::min(remaining, double(std::max(0,samples)));
        current += blockStep*n; remaining -= n;
        if (remaining <= 0) current = target;
    }
    double at(double sample) const noexcept { return blockStart + blockStep * std::clamp(sample, 0.0, blockRemaining); }
};
}
