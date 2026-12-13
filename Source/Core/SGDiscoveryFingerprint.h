#pragma once
#include "SGCore.h"
#include <span>
#include <numeric>

namespace sg::research
{
using AudioFingerprint = std::array<double, 32>;

inline AudioFingerprint fingerprintAudio (std::span<const float> samples)
{
    AudioFingerprint result {};
    constexpr size_t section = 16;
    if (samples.size() < 1024) return result;
    double total = 0;
    for (size_t i = 0; i < samples.size(); ++i)
    {
        const double e = double (samples[i]) * samples[i];
        result[section + std::min (section - 1, i * section / samples.size())] += e;
        total += e;
    }
    if (! std::isfinite (total) || total < 1e-8) return {};
    for (size_t i = section; i < result.size(); ++i) result[i] = std::sqrt (result[i] / total);

    constexpr int n = 1024;
    FFT fft (n);
    std::array<std::complex<float>, n> bins;
    double spectral = 0;
    for (size_t position = 0; position + n <= samples.size(); position += n)
    {
        for (int i = 0; i < n; ++i)
            bins[i] = { samples[position + i] * float (0.5 - 0.5 * std::cos (6.283185307179586 * i / (n - 1))), 0 };
        fft.perform (bins.data(), false);
        for (size_t i = 1; i < n / 2; ++i)
        {
            const auto group = std::min (section - 1, size_t (std::log2 (double (i)) * 1.75));
            const double power = std::norm (bins[i]);
            spectral += power;
            result[group] += power;
        }
    }
    if (! std::isfinite (spectral) || spectral < 1e-12) return {};
    for (size_t i = 0; i < section; ++i) result[i] = std::sqrt (result[i] / spectral);
    return result;
}

inline bool similarAudio (const AudioFingerprint& a, const AudioFingerprint& b, double threshold)
{
    double aa = 0, bb = 0, distance = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        aa += a[i] * a[i]; bb += b[i] * b[i];
        const double diff = a[i] - b[i];
        distance += diff * diff;
    }
    return aa > 1 && bb > 1 && std::isfinite (distance) && std::sqrt (distance * 0.5) <= threshold;
}
}
