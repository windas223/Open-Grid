// =============================================================================
//  Open Grid - single-cycle resynthesis (v33)
//  Turns any dropped sample into oscillator material:
//    extractSingleCycle  - finds the pitch (YIN, FFT-based), picks the steadiest stretch after the attack, measures
//                          every harmonic over several periods (Hann-weighted, exactly pitch-synchronous) and rebuilds
//                          ONE clean, band-limited, phase-aligned cycle from them (averaging rejects noise and jitter)
//    extractCycleFrames  - the same, pitch-synchronously across the whole sample -> an evolving wavetable whose frames
//                          are true single cycles (what wavetable editors call "import with pitch detection")
//  Unpitched material (drums, noise) is reported as such; callers fall back to a raw window.
// =============================================================================
#pragma once
#include "SGCore.h"
#include <vector>
#include <complex>
#include <cmath>
#include <algorithm>

namespace sg
{
namespace cycle
{
constexpr double kTwoPiD = 2.0 * kPiD;
struct Pitch { float f0 = 0.0f, clarity = 0.0f, rms = 0.0f; };

// YIN (cumulative mean normalised difference) on W samples (W a power of two, 256..4096). Allocation-free core:
// the caller owns the scratch (A, B: 2W complex; pre: W + 1; d: W / 2 + 2), so it can run on the audio thread.
// The difference function's cross term comes from one FFT correlation, so an analysis costs O(W log W).
inline Pitch yinCore (const float* s, int W, float sr, float fMin, float fMax, float threshold,
                      std::complex<float>* A, std::complex<float>* B, double* pre, double* d)
{
    Pitch p;
    const int H = W / 2, NF = 2 * W;
    double e = 0; for (int i = 0; i < W; ++i) e += (double) s[i] * s[i];
    p.rms = (float) std::sqrt (e / W);
    if (! (p.rms >= 1.0e-5f)) return p;                               // silence or NaN
    for (int i = 0; i < NF; ++i) { A[i] = { i < H ? s[i] : 0.0f, 0.0f }; B[i] = { i < W ? s[i] : 0.0f, 0.0f }; }
    const auto& fft = FFT::get (NF);
    fft.perform (A, false); fft.perform (B, false);
    for (int k = 0; k < NF; ++k) A[k] = std::conj (A[k]) * B[k];
    fft.perform (A, true);                                            // A[tau] = NF * sum_j a_j b_(j + tau)
    pre[0] = 0.0;
    for (int i = 0; i < W; ++i) pre[i + 1] = pre[i] + (double) s[i] * s[i];
    const int tMin = std::max (2, (int) (sr / std::max (fMax, 1.0f))), tMax = std::min (H - 2, (int) (sr / std::max (fMin, 1.0f)));
    if (tMax <= tMin + 2) return p;
    double run = 0;
    const double e0 = pre[H];
    d[0] = 1.0;
    for (int t = 1; t <= tMax + 1; ++t)
    {
        const double et = pre[t + H] - pre[t];
        const double dt = std::max (0.0, e0 + et - 2.0 * (double) A[t].real() / NF);
        run += dt;
        d[t] = run > 0 ? dt * t / run : 1.0;
    }
    int best = -1;
    for (int t = tMin; t <= tMax; ++t)
        if (d[t] < threshold) { while (t + 1 <= tMax && d[t + 1] < d[t]) ++t; best = t; break; }
    if (best < 0) { best = tMin; for (int t = tMin; t <= tMax; ++t) if (d[t] < d[best]) best = t; }
    const double a = d[best - 1], b = d[best], c = d[best + 1], den = a - 2 * b + c;
    const double off = std::abs (den) > 1e-12 ? std::clamp (0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
    p.f0 = (float) (sr / ((double) best + off));
    p.clarity = (float) std::clamp (1.0 - b, 0.0, 1.0);
    return p;
}

// offline convenience: a 4096-sample frame starting at 'start' (25 Hz .. 4 kHz)
inline Pitch yin (const std::vector<float>& x, int start, float sr)
{
    constexpr int W = 4096;
    if (start < 0 || start + W > (int) x.size()) return {};
    static thread_local std::vector<std::complex<float>> A, B;
    static thread_local std::vector<double> pre, d;
    A.resize ((size_t) 2 * W); B.resize ((size_t) 2 * W); pre.resize ((size_t) W + 1); d.resize ((size_t) W / 2 + 2);
    return yinCore (x.data() + start, W, sr, 25.0f, 4000.0f, 0.15f, A.data(), B.data(), pre.data(), d.data());
}

// harmonic amplitudes / phases (cosine phase) over 'periods' periods centred on 'centre', Hann-weighted
inline bool harmonics (const std::vector<float>& x, double centre, float f0, float sr, int periods, std::vector<float>& amp, std::vector<float>& ph)
{
    const double P = sr / f0, L = P * periods;
    const int a0 = (int) std::floor (centre - L * 0.5), a1 = (int) std::ceil (centre + L * 0.5);
    if (a0 < 0 || a1 >= (int) x.size() || f0 <= 0.0f) return false;
    const int nh = std::min (1023, (int) (0.5f * sr / f0 * 0.98f));
    amp.assign ((size_t) nh + 1, 0.0f); ph.assign ((size_t) nh + 1, 0.0f);
    std::vector<double> w ((size_t) (a1 - a0 + 1)); double ws = 0;
    for (int n = a0; n <= a1; ++n)
    {
        const double u = ((double) n - (centre - L * 0.5)) / L;
        const double wv = (u <= 0.0 || u >= 1.0) ? 0.0 : 0.5 - 0.5 * std::cos (kTwoPiD * u);
        w[(size_t) (n - a0)] = wv; ws += wv;
    }
    if (ws <= 0) return false;
    for (int h = 1; h <= nh; ++h)
    {
        // recursive rotation of exp(-i 2 pi h n / P)
        const double dw = -kTwoPiD * h / P;
        std::complex<double> rot (std::cos (dw), std::sin (dw)), z (std::cos (dw * (a0 - centre)), std::sin (dw * (a0 - centre))), acc (0, 0);
        for (int n = a0; n <= a1; ++n) { acc += (double) x[(size_t) n] * w[(size_t) (n - a0)] * z; z *= rot; }
        acc *= 2.0 / ws;
        amp[(size_t) h] = (float) std::abs (acc);
        ph[(size_t) h] = (float) std::arg (acc);          // cos phase at 'centre'
    }
    return true;
}

// rebuild one cycle of 'size' samples: fundamental phase-aligned to a rising sine, DC removed
inline std::vector<float> synthCycle (const std::vector<float>& amp, const std::vector<float>& ph, int size, bool align = true)
{
    std::vector<float> y ((size_t) size, 0.0f);
    const int nh = std::min ((int) amp.size() - 1, size / 2 - 1);
    const double delta = align && nh >= 1 ? ((double) ph[1] + kPiD * 0.5) / kTwoPiD : 0.0;   // rotate so harmonic 1 = sine
    std::vector<std::complex<float>> spec ((size_t) size, std::complex<float> (0.0f, 0.0f));
    for (int h = 1; h <= nh; ++h)
    {
        const double phi = (double) ph[(size_t) h] - kTwoPiD * h * delta;
        spec[(size_t) h] = std::polar (amp[(size_t) h] * 0.5f, (float) phi);
        spec[(size_t) (size - h)] = std::conj (spec[(size_t) h]);
    }
    FFT::get (size).perform (spec.data(), true);
    float pk = 1.0e-9f;
    for (int i = 0; i < size; ++i) { y[(size_t) i] = spec[(size_t) i].real(); pk = std::max (pk, std::abs (y[(size_t) i])); }
    for (auto& v : y) v *= 0.95f / pk;
    return y;
}

struct Result { std::vector<float> cycle; float f0 = 0.0f, clarity = 0.0f; bool pitched = false; };

inline Result extractSingleCycle (const std::vector<float>& x, float sr, int size = 2048)
{
    Result r;
    if ((int) x.size() < 4096 + 16) return r;
    const int hop = 1024, skip = (int) (0.03f * sr);                  // skip the attack's first 30 ms
    float maxRms = 0.0f; std::vector<std::pair<int, Pitch>> fr;
    const int last = std::min ((int) x.size() - 4096, (int) (sr * 20.0f));
    for (int s = std::min (skip, last); s <= last; s += hop) { auto p = yin (x, s, sr); fr.push_back ({ s, p }); maxRms = std::max (maxRms, p.rms); }
    // steadiest loud frame: clarity high, energy within 20 dB of the loudest, pitch agreeing with its neighbours
    int bi = -1; float bs = -1.0f;
    for (size_t i = 0; i < fr.size(); ++i)
    {
        const auto& p = fr[i].second;
        if (p.f0 <= 0 || p.rms < maxRms * 0.1f) continue;
        float stab = 1.0f;
        for (int j : { -1, 1 })
        {
            const long k = (long) i + j;
            if (k >= 0 && k < (long) fr.size() && fr[(size_t) k].second.f0 > 0)
                stab *= std::max (0.0f, 1.0f - 20.0f * std::abs (std::log2 (fr[(size_t) k].second.f0 / p.f0)));
        }
        const float sc = p.clarity * (0.5f + 0.5f * stab) * (0.6f + 0.4f * p.rms / maxRms);
        if (sc > bs) { bs = sc; bi = (int) i; }
    }
    if (bi < 0) return r;
    const auto& p = fr[(size_t) bi].second;
    r.f0 = p.f0; r.clarity = p.clarity;
    r.pitched = p.clarity > 0.75f;
    if (! r.pitched) return r;
    std::vector<float> amp, ph;
    const double centre = fr[(size_t) bi].first + 2048.0;
    int periods = std::clamp ((int) (0.06f * p.f0), 4, 16);           // ~60 ms worth of periods (4..16)
    while (periods > 2 && ! harmonics (x, centre, p.f0, sr, periods, amp, ph)) --periods;
    if (amp.empty()) { r.pitched = false; return r; }
    r.cycle = synthCycle (amp, ph, size);
    return r;
}

// pitch-synchronous wavetable: up to maxFrames single cycles evenly spread over the pitched part of the sample.
// Consecutive frames share phase alignment (each rotated so its fundamental is a rising sine), so the table morphs smoothly.
inline std::vector<std::vector<float>> extractCycleFrames (const std::vector<float>& x, float sr, int maxFrames = 64, int size = 2048, float* f0Out = nullptr)
{
    std::vector<std::vector<float>> out;
    auto one = extractSingleCycle (x, sr, size);
    if (f0Out) *f0Out = one.f0;
    if (! one.pitched) return out;
    const int start = (int) (0.02f * sr), end = (int) x.size() - 4096;
    if (end <= start) { out.push_back (one.cycle); return out; }
    const int n = std::clamp ((end - start) / 2048, 1, maxFrames);
    std::vector<float> amp, ph; float lastF0 = one.f0;
    for (int i = 0; i < n; ++i)
    {
        const int s = start + (int) ((double) (end - start) * i / std::max (1, n - 1));
        auto p = yin (x, std::min (s, end), sr);
        float f0 = (p.clarity > 0.6f && p.f0 > 0) ? p.f0 : lastF0;
        if (std::abs (std::log2 (f0 / one.f0)) > 0.6f) f0 = lastF0;       // octave slips: keep the previous pitch
        lastF0 = f0;
        if (! harmonics (x, s + 2048.0, f0, sr, 4, amp, ph)) continue;
        out.push_back (synthCycle (amp, ph, size));
    }
    if (out.empty()) out.push_back (one.cycle);
    return out;
}
} // namespace cycle
} // namespace sg
