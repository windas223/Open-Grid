// =============================================================================
//  Spectra Grid - process / system memory (for the RAM meter)
// =============================================================================
#pragma once
#include <cstddef>
#include <cstdint>
#include <algorithm>

namespace sg
{
uint64_t processMemoryBytes() noexcept;     // resident set / working set of this process
uint64_t systemMemoryBytes() noexcept;      // physical RAM

// How many seconds of audio fit when one second costs bytesPerSecond: up to 45 % of the physical RAM minus what
// this process already uses (the rest stays for the OS, the host and other plugins), clamped to [minS, maxS].
inline double ramAllowedSeconds (double bytesPerSecond, double minS, double maxS) noexcept
{
    const double total = (double) systemMemoryBytes(), used = (double) processMemoryBytes();
    if (total <= 0.0 || bytesPerSecond <= 0.0) return minS;
    const double budget = std::max (0.0, total * 0.45 - used);
    return std::clamp (budget / bytesPerSecond, minS, maxS);
}
}
