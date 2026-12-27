#pragma once
#include "SGCore.h"
#include <complex>
#include <vector>
#include <algorithm>

namespace sgstereo
{
// Keep the original channels for rendering. Mono-only estimators use the
// strongest projection when the centre cancels, without rectifying the wave.
inline float projection (const float* l, const float* r, int n)
{
    double mid = 0, side = 0;
    for (int i = 0; i < n; ++i)
    {
        const double a = l[i] + r[i], b = l[i] - r[i];
        mid += a * a; side += b * b;
    }
    return side > 4 * mid ? -1.f : 1.f;
}

inline void guide (const float* l, const float* r, int n, float* dst)
{
    const float sign = projection (l, r, n);
    for (int i = 0; i < n; ++i) dst[i] = 0.5f * (l[i] + sign * r[i]);
}

inline void prepare (std::vector<float>& mono, std::vector<float>& right,
                     std::vector<float>& left, std::vector<float>& savedRight)
{
    if (mono.size() != right.size() || mono == right) return;
    left = mono;
    savedRight = std::move (right);
    guide (left.data(), savedRight.data(), (int) mono.size(), mono.data());
}

struct Image
{
    float pan = 0, phase = 0;
    Image blend (Image b, float t) const noexcept
    {
        float d = b.phase - phase;
        if (d > sg::kPi) d -= sg::kTwoPi;
        if (d < -sg::kPi) d += sg::kTwoPi;
        float p = phase + t * d;
        if (p > sg::kPi) p -= sg::kTwoPi;
        if (p < -sg::kPi) p += sg::kTwoPi;
        return { pan + t * (b.pan - pan), p };
    }
};

// One packed complex FFT measures both channels. Keep the strongest bin
// per cell, with finer resolution at low frequencies. Analysis thread only.
struct Field
{
    static constexpr int width = 1024;
    struct Cell { short pan = 0, phase = 0; };
    std::vector<Cell> cells;
    float binsPerHz = 0;
    bool active() const { return ! cells.empty(); }
    static int cell (int k) { return k < 512 ? k : std::min (width - 1, 512 + (k - 512) / 15); }

    void measure (int frame, int frames, int off, int n, float sr, const float* win,
                  const std::vector<float>& l, const std::vector<float>& r, float* magnitude, float scale)
    {
        if (l.empty()) return;
        if (frame == 0) { cells.resize ((size_t) frames * width); binsPerHz = n / sr; }
        std::vector<std::complex<float>> z (n);
        for (int j = 0; j < n; ++j)
            if ((size_t) (off + j) < l.size())
                z[j] = std::complex<float> (l[off + j], r[off + j]) * win[j];
        sg::FFT::get (n).perform (z.data(), false);
        float best[width] {};
        for (int k = 0; k <= n / 2; ++k)
        {
            const auto back = std::conj (z[(n - k) % n]);
            const auto a = (z[k] + back) * 0.5f;
            const auto b = (z[k] - back) * std::complex<float> (0, -0.5f);
            const float p = std::norm (a) + std::norm (b);
            magnitude[k] = std::sqrt (0.5f * p) * scale;
            const int j = cell (k);
            if (p <= best[j] || p < 1e-18f) continue;
            best[j] = p;
            const float pan = std::atan2 (std::abs (b), std::abs (a)) * (4 / sg::kPi) - 1;
            cells[(size_t) frame * width + j] = { (short) (32767 * pan),
                (short) (32767 * (std::arg (b * std::conj (a)) / sg::kPi)) };
        }
    }

    Image at (int frame, float hz) const noexcept
    {
        if (! active() || !(hz >= 0 && hz * binsPerHz < 8192)) return {};
        const auto& c = cells[(size_t) frame * width + cell ((int) (hz * binsPerHz + 0.5f))];
        return { c.pan / 32767.f, c.phase * (sg::kPi / 32767.f) };
    }
};
}
