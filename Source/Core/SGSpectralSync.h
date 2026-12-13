// =============================================================================
//  Open Grid - alias-free oscillator synchronisation by spectral resampling (v29.14)
//  After Roth, Keller, Castaneda & Studer, "Alias-Free Oscillator Synchronization via Additive Synthesis", DAFx 2026.
//
//  The follower's free-running cycle r(t) = sum_k c_k e^{j 2 pi k t} (follower period = 1) is turned into the Fourier
//  series of the synchronised waveform, whose period is set by the leader (P = T_lead / T_follow):
//    Hard     s(t) = r(t), 0 <= t < P                       S_n = sum_k c_k e^{j pi (kP - n)} sinc (kP - n)
//    Mirrored s(t) = r(t) on [0, P), r(2P - t) on [P, 2P)   period 2P (the follower reflects at each leader reset)
//             S_n = 1/2 sum_k c_k [ e^{j pi (kP - n/2)} sinc (kP - n/2) + e^{j pi (kP + n/2)} sinc (kP + n/2) ]
//    Pulsar   s(t) = r(t) on [0, 1), 0 on [1, P), P >= 1    S_n = (1/P) sum_k c_k e^{j pi (k - n/P)} sinc (k - n/P)
//  Only harmonics below Nyquist are kept, so the result has no aliasing at all - without oversampling. A band-limited
//  2048-point cycle is built from S_n (inverse FFT) and played at the leader's rate; it is rebuilt whenever the
//  leader / follower ratio changes and crossfaded over 64 samples. The sinc sums use a +-24 window (the exact sum's
//  tail is below -50 dB). Leader period: measured between sync edges at sub-sample precision.
// =============================================================================
#pragma once
#include <complex>
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <cstdint>

namespace sg
{
namespace ssync
{
enum Mode { Edge = 0, Hard = 1, Mirrored = 2, Pulsar = 3 };
constexpr int kTab = 2048, kMaxFollow = 256, kWin = 24;

inline void fftInPlace (std::complex<double>* a, int n, bool inverse)
{
    for (int i = 1, j = 0; i < n; ++i) { int bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (a[i], a[j]); }
    for (int len = 2; len <= n; len <<= 1)
    {
        const double ang = (inverse ? 2.0 : -2.0) * 3.14159265358979323846 / len;
        const std::complex<double> wl (std::cos (ang), std::sin (ang));
        for (int i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0, 0.0);
            for (int j = 0; j < len / 2; ++j) { const auto u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; }
        }
    }
}
inline double sinc (double x) { return std::abs (x) < 1e-9 ? 1.0 : std::sin (3.14159265358979323846 * x) / (3.14159265358979323846 * x); }
// e^{j pi x} sinc (x) = (e^{j 2 pi x} - 1) / (j 2 pi x): the integral of e^{j 2 pi x t} over one unit
inline std::complex<double> unitInt (double x)
{
    if (std::abs (x) < 1e-9) return { 1.0, 0.0 };
    const double a = 3.14159265358979323846 * x;
    return std::polar (sinc (x), a);
}

struct Voice
{
    // follower spectrum (k = 1 .. N, plus DC), computed from one cycle of the follower's own waveform
    std::complex<double> c[kMaxFollow + 1] {};
    int N = 0;
    float tab[2][kTab + 1] {};
    int cur = 0;
    float xf = 1.0f;                     // crossfade 0 -> 1 from the old table to the current one
    double phase = 0.0;                  // position in the output cycle (0..1)
    double period = 0.0;                 // leader period (samples)
    double sinceEdge = 0.0;              // samples since the last edge (sub-sample)
    int edges = 0;
    bool mirrorHalf = false;
    double builtP = -1.0, builtF = -1.0; int builtMode = -1; uint32_t builtWave = 0;
    int sinceBuild = 1 << 20;
    std::complex<double> scratch[kTab];
    void reset() { edges = 0; period = 0; sinceEdge = 0; phase = 0; builtP = -1; xf = 1.0f; mirrorHalf = false; }

    // one free-running follower cycle (kTab points, phase 0..1) -> its first kMaxFollow harmonics
    void setFollower (const float* cycle)
    {
        for (int i = 0; i < kTab; ++i) scratch[i] = { (double) cycle[i], 0.0 };
        fftInPlace (scratch, kTab, false);
        N = kMaxFollow;
        for (int k = 0; k <= N; ++k) c[k] = scratch[k] / (double) kTab;
        builtP = -1.0;
    }
    // the synchronised spectrum -> band-limited cycle (output period = mult * leader period)
    void build (int mode, double P, double outFreq, double sr)
    {
        const int K = std::clamp ((int) std::floor (0.47 * sr / std::max (1e-6, outFreq)), 1, kTab / 2 - 1);
        std::fill (scratch, scratch + kTab, std::complex<double> {});
        auto cAt = [&] (int k) -> std::complex<double> { return k >= 0 ? c[k] : std::conj (c[-k]); };
        for (int n = 0; n <= K; ++n)
        {
            std::complex<double> S {};
            if (mode == Hard)
            {   // sum over k with |kP - n| <= W
                const int k0 = std::max (-N, (int) std::ceil ((n - kWin) / P)), k1 = std::min (N, (int) std::floor ((n + kWin) / P));
                for (int k = k0; k <= k1; ++k) S += cAt (k) * unitInt (k * P - n);
            }
            else if (mode == Mirrored)
            {
                const double h = 0.5 * n;
                int k0 = std::max (-N, (int) std::ceil ((h - kWin) / P)), k1 = std::min (N, (int) std::floor ((h + kWin) / P));
                for (int k = k0; k <= k1; ++k) S += 0.5 * cAt (k) * unitInt (k * P - h);
                k0 = std::max (-N, (int) std::ceil ((-h - kWin) / P)); k1 = std::min (N, (int) std::floor ((-h + kWin) / P));
                for (int k = k0; k <= k1; ++k) S += 0.5 * cAt (k) * unitInt (k * P + h);
            }
            else
            {   // Pulsar (P >= 1)
                const double q = n / P;
                const int k0 = std::max (-N, (int) std::ceil (q - kWin)), k1 = std::min (N, (int) std::floor (q + kWin));
                for (int k = k0; k <= k1; ++k) S += cAt (k) * unitInt (k - q);
                S /= P;
            }
            scratch[n] = S;
            if (n > 0) scratch[kTab - n] = std::conj (S);
        }
        if (mode == Mirrored) for (int n = 1; n <= K; ++n) { scratch[n] = { scratch[n].real(), 0.0 }; scratch[kTab - n] = scratch[n]; }   // even: b_n = 0
        fftInPlace (scratch, kTab, true);
        const int nx = 1 - cur;
        for (int i = 0; i < kTab; ++i) tab[nx][i] = (float) scratch[i].real();
        tab[nx][kTab] = tab[nx][0];
        cur = nx; xf = 0.0f;
    }
    float read (int t, double ph) const noexcept
    {
        const double x = ph * kTab; const int i = (int) x; const float f = (float) (x - i);
        const float* T = tab[t];
        return T[i & (kTab - 1)] + f * (T[(i & (kTab - 1)) + 1] - T[i & (kTab - 1)]);
    }
};

// one sample. edgeFrac: < 0 no sync edge in this sample, else the edge's position (0..1) inside it.
// followerHz: the follower's own frequency. Returns false while the leader period is not known yet (caller plays edge sync).
inline bool process (Voice& v, int mode, double edgeFrac, double followerHz, double sr, uint32_t waveId, float& out)
{
    if (edgeFrac >= 0.0)
    {
        // Phase-locked to the leader. Edge times taken from a band-limited leader jitter (a 1 kHz saw has ~22
        // harmonics: its ramp ripples, the zero crossing moves +-0.2 samples) - a hard reset on every edge turns that
        // into phase noise. So: the period is averaged (one-pole, ~50 edges) and an edge only nudges the phase (1/20 of
        // the error). A jump (new leader pitch: > 3 % period change or > 0.08 cycle off) resets at once.
        const double t = v.sinceEdge + edgeFrac;
        bool hard = true;
        if (v.edges > 0 && t > 2.0)
        {
            if (v.period > 0.0 && std::abs (t / v.period - 1.0) < 0.03) { v.period += 0.02 * (t - v.period); hard = false; }
            else v.period = t;
        }
        ++v.edges;
        v.sinceEdge = 1.0 - edgeFrac;
        const double mult = mode == Mirrored ? 2.0 : 1.0;
        if (mode == Mirrored) v.mirrorHalf = ! v.mirrorHalf;
        const double target = (mode == Mirrored && v.mirrorHalf ? 0.5 : 0.0) + (1.0 - edgeFrac) / std::max (1.0, mult * v.period);
        double err = target - v.phase; err -= std::round (err);
        if (hard || v.edges < 4 || std::abs (err) > 0.08 / mult) v.phase = target - std::floor (target);
        else { v.phase += 0.05 * err; v.phase -= std::floor (v.phase); }
    }
    else v.sinceEdge += 1.0;
    if (v.edges < 2 || v.period <= 2.0 || v.sinceEdge > 4.0 * v.period + sr * 0.05) return false;
    const double mult = mode == Mirrored ? 2.0 : 1.0;
    const double P = std::max (1e-3, followerHz * v.period / sr);
    if (mode == Pulsar && P < 1.0) return false;
    const double outF = sr / (v.period * mult);
    ++v.sinceBuild;
    if (v.builtMode != mode || v.builtWave != waveId || v.builtP < 0.0 || (v.sinceBuild >= 64 && (std::abs (P / v.builtP - 1.0) > 2e-4 || std::abs (outF / v.builtF - 1.0) > 0.01)))
    {
        v.build (mode, P, outF, sr);
        v.builtP = P; v.builtF = outF; v.builtMode = mode; v.builtWave = waveId; v.sinceBuild = 0;
    }
    float y = v.read (v.cur, v.phase);
    if (v.xf < 1.0f) { y = v.read (1 - v.cur, v.phase) + v.xf * (y - v.read (1 - v.cur, v.phase)); v.xf = std::min (1.0f, v.xf + 1.0f / 64.0f); }
    out = y;
    v.phase += 1.0 / (v.period * mult);
    v.phase -= std::floor (v.phase);
    return true;
}
} // namespace ssync
} // namespace sg
