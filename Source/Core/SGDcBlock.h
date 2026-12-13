// =============================================================================
//  Open Grid - v45 native DC blocking for the code modules (Script + C++)
//  Every AUDIO output of a code module goes through a 1-pole DC blocker (-3 dB at 3.5 Hz, < 0.1 dB above 20 Hz)
//  unless the code says otherwise:   Script: @dc off      C++: SG_DC_OFF
//  Mod / pitch / gate outputs are never touched (a DC offset is their whole point).
// =============================================================================
#pragma once
#include "SGNode.h"
#include <cmath>

namespace sg
{
struct DcBlockBank
{
    static constexpr int kPorts = 16;
    float x1[kMaxVoices][2][kPorts] {}, y1[kMaxVoices][2][kPorts] {};
    float R = 0.99954f;                                    // set by prepare()
    void prepare (float sr) noexcept { R = (float) std::exp (-2.0 * 3.14159265358979 * 3.5 / std::max (1000.0f, sr)); clearAll(); }
    void clearAll() noexcept { for (auto& v : x1) for (auto& c : v) for (auto& p : c) p = 0.0f; for (auto& v : y1) for (auto& c : v) for (auto& p : c) p = 0.0f; }
    void clearVoice (int v) noexcept { if (v < 0 || v >= kMaxVoices) return; for (auto& c : x1[v]) for (auto& p : c) p = 0.0f; for (auto& c : y1[v]) for (auto& p : c) p = 0.0f; }
    void run (float* y, int n, int v, int ch, int port) noexcept
    {
        if (v < 0 || v >= kMaxVoices || ch < 0 || ch >= 2 || port < 0 || port >= kPorts) return;
        float xp = x1[v][ch][port], yp = y1[v][ch][port];
        if (!std::isfinite (xp) || !std::isfinite (yp)) xp = yp = 0.0f;
        for (int i = 0; i < n; ++i) { const float x = y[i]; yp = x - xp + R * yp; xp = x; y[i] = yp; }
        if (std::abs (yp) < 1.0e-20f) yp = 0.0f;           // no denormals in the tail
        x1[v][ch][port] = xp; y1[v][ch][port] = yp;
    }
};
} // namespace sg
