// =============================================================================
//  Open Grid v29.16 - per-partial detune engine for the Spectral Osc ("Spectral Detune") and Additive ("Additive Unison")
//  A detuned partial set is no longer periodic, so it cannot live in the single-cycle table: when any control below is
//  active the oscillator renders its partials directly (sine bank, 4096-point table, per-sample pitch / FM / PM / sync),
//  up to 8 copies (unison voices) of each partial, every copy with its own frequency offset, drift, phase and stereo position.
//  Every control at its default -> the engine is off and the table path runs unchanged (bit-identical to v29.15).
//
//  Offset of partial k in voice u, in multiples of the fundamental:
//     d(u,k) = D * o(u,k) * k^(1 - Lock) * tilt(k)        D = 2^(cents/1200) - 1, cents = 100 * Detune^2
//     o(u,k) = (1 - Rnd) * s_u + Rnd * h(u,k)               s_u = symmetric power-law voice position (-1..1), h = hash (-1..1)
//     tilt(k) = 2^(4 * Tilt * log2 k / 11)                  Tilt +1: highs detune 16x more at 2048, -1: lows dominate
//  Lock 0 = cents (harmonic k beats k times faster, classic), Lock 1 = all partials beat at the same rate (Harmor "Hz" unison
//  generalised and continuous). Stretch: f_k = k f sqrt(1 + B k^2) (piano-like / compressed partials).
//  Drift: per copy, per partial band-limited random walk (0.2..3 Hz, up to about +-12 cents) - spectral motion Harmor has not.
//  Width: per copy, per partial equal-power pan. Level: 1/sqrt(voices). Partials fade out between 0.46 and 0.48 sr (no aliasing).
//  Cost: at most 2048 partial-copies per voice (voices x partials, partials capped at 1024).
// =============================================================================
#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <array>
#ifndef M_PI
#define M_PI 3.14159265358979323846     // MSVC: not defined without _USE_MATH_DEFINES
#endif

namespace sg
{
namespace pdet
{
constexpr int kU = 8, kK = 1024, kBudget = 2048, kLut = 4096;

inline const float* sinLut()
{
    static const auto t = []
    {
        std::array<float, kLut + 1> a {};
        for (int i = 0; i <= kLut; ++i) a[(size_t) i] = (float) std::sin (2.0 * M_PI * i / kLut);
        return a;
    }();
    return t.data();
}
inline float hash11 (uint32_t x)            // -1..1
{
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return (float) (x & 0xffffff) / (float) 0x7fffff - 1.0f;
}

struct Settings
{
    int voices = 1; float detune = 0, rnd = 0.5f, lock = 0, tilt = 0, drift = 0, stretch = 0, width = 0;
    bool active() const { return voices > 1 || detune > 0 || drift > 0 || stretch != 0 || width > 0; }
    bool operator== (const Settings& o) const { return voices == o.voices && detune == o.detune && rnd == o.rnd && lock == o.lock && tilt == o.tilt && stretch == o.stretch && width == o.width; }
};

#if defined(_MSC_VER)
#pragma warning(push)
// Intentional padding: SIMD buffers require 32-byte alignment.
#pragma warning(disable: 4324)
#endif
struct Bank
{
    float ph[kU][kK + 1] {};          // phase in cycles
    float mult[kU][kK + 1] {};        // frequency in multiples of f (without drift)
    float dr[kU][kK + 1] {}, drv[kU][kK + 1] {};   // drift state (value, velocity)
    float gl[kU][kK + 1] {}, gr[kU][kK + 1] {};
    float amp[kK + 1] {}, target[kK + 1] {};
    float base[kK + 1] {}, dOff[kU][kK + 1] {};      // v29.17: harmonic position (with Stretch) and detune offset, for applyRatios
    int U = 1, K = 0, lastPartials = -1; Settings last; bool needReset = true, resetPhase = true; bool fresh = true; uint32_t seed = 1, rng = 12345;

    float urand() { rng = rng * 1664525u + 1013904223u; return (float) (rng >> 8) / 16777216.0f; }

    // new note (or Note Reset): voice 0 starts at the source phases, the other copies at random phases
    void reset (const float* phsRad, bool resetPh)
    {
        for (int u = 0; u < kU; ++u)
            for (int k = 1; k <= kK; ++k)
            {
                if (resetPh || fresh)
                    ph[u][k] = u == 0 ? (float) (phsRad ? phsRad[k] / (2.0 * M_PI) - std::floor (phsRad[k] / (2.0 * M_PI)) : 0.0) : urand();
                dr[u][k] = drv[u][k] = 0.0f;
            }
        if (fresh) for (int k = 0; k <= kK; ++k) amp[k] = target[k];
        fresh = false;
    }

    // recompute offsets / pans for the current settings (cheap; called on the control tick when settings change)
    void configure (const Settings& s, int partials)
    {
        U = std::clamp (s.voices, 1, kU);
        K = std::min ({ partials, kK, kBudget / U });
        const double D = std::exp2 (100.0 * s.detune * s.detune / 1200.0) - 1.0;
        const double B = s.stretch >= 0 ? s.stretch * s.stretch * 4e-4 : -s.stretch * s.stretch * 2e-5;
        for (int u = 0; u < U; ++u)
        {
            float su = 0.0f;
            if (U > 1) { const float x = 2.0f * u / (U - 1) - 1.0f; su = (x < 0 ? -1.0f : 1.0f) * std::pow (std::abs (x), 0.75f); }
            for (int k = 1; k <= K; ++k)
            {
                const double kEff = k * std::sqrt (std::max (0.05, 1.0 + (s.stretch >= 0 ? B : -B) * k * k));
                const float o = (1.0f - s.rnd) * su + s.rnd * hash11 (seed * 7919u + (uint32_t) (u * 4099 + k));
                const double tilt = std::exp2 (4.0 * s.tilt * std::log2 ((double) k) / 11.0);
                mult[u][k] = (float) (kEff + D * o * std::pow ((double) k, 1.0 - s.lock) * tilt);
                base[k] = (float) kEff; dOff[u][k] = mult[u][k] - (float) kEff;
                const float pan = s.width * hash11 (seed * 104729u + (uint32_t) (u * 8191 + k * 31 + 7));
                const float th = (pan + 1.0f) * (float) M_PI * 0.25f;
                gl[u][k] = std::cos (th) * 1.41421356f; gr[u][k] = std::sin (th) * 1.41421356f;
            }
        }
        last = s;
    }

    // v29.17: partial k sits at ratio r[k] (x f0) instead of k; Stretch and detune scale with it
    void applyRatios (const float* r)
    {
        for (int k = 1; k <= K; ++k)
        {
            const float sc = r[k] / (float) k, b = base[k] * sc;
            for (int u = 0; u < U; ++u) mult[u][k] = b + dOff[u][k] * sc;
        }
    }

    // control-rate drift step (every n samples)
    void stepDrift (float amount, int n, float sr)
    {
        if (amount <= 0.0f) return;
        const float a = std::min (1.0f, (float) n / sr * 6.0f), kick = std::sqrt (a) * 0.9f;
        for (int u = 0; u < U; ++u)
            for (int k = 1; k <= K; ++k)
            {
                drv[u][k] += (urand() * 2.0f - 1.0f) * kick - drv[u][k] * a;
                dr[u][k] = std::clamp (dr[u][k] + drv[u][k] * a - dr[u][k] * a * 0.15f, -1.0f, 1.0f);
            }
    }

    // ---- fast path (no audio-rate PM / FM): complex rotators, frequencies and gains updated every 32 samples, SoA so the
    // inner loop vectorises. Exact phase continuity with the slow path (phases are converted when switching).
    static constexpr int kSlots = kBudget;
    alignas (32) float zr[kSlots] {}, zi[kSlots] {}, wr[kSlots] {}, wi[kSlots] {}, al[kSlots] {}, ar[kSlots] {}, dal[kSlots] {}, dar[kSlots] {};
    short su_[kSlots] {}, sk_[kSlots] {};
    int nSlots = 0; bool rotLive = false;
    float fb[32] {}, lv[32] {};
    void toRotators()
    {
        for (int u = 0; u < U; ++u) for (int k = 1; k <= K; ++k) { const int j = u * K + (k - 1); su_[j] = (short) u; sk_[j] = (short) k; zr[j] = std::cos (2.0f * (float) M_PI * ph[u][k]); zi[j] = std::sin (2.0f * (float) M_PI * ph[u][k]); al[j] = ar[j] = 0.0f; }
        nSlots = U * K; rotLive = true;
        for (int j = nSlots; j < ((nSlots + 7) & ~7); ++j) { zr[j] = 1.0f; zi[j] = 0.0f; wr[j] = 1.0f; wi[j] = 0.0f; al[j] = ar[j] = dal[j] = dar[j] = 0.0f; }
        for (int k = 0; k <= K; ++k) amp[k] = target[k];
    }
    void toPhases()
    {
        for (int j = 0; j < nSlots; ++j) { float p = std::atan2 (zi[j], zr[j]) / (2.0f * (float) M_PI); ph[su_[j]][sk_[j]] = p - std::floor (p); }
        rotLive = false;
    }
    void renderFast (const float* f, const float* syncIn, float& prevSync, const float* phsRad, float gain, float driftAmt, float sr, int n, float* L, float* R)
    {
        if (! rotLive || nSlots != U * K) toRotators();
        const float norm = gain / std::sqrt ((float) U), dScale = driftAmt * 0.0069f;
        const float nyq = 0.48f * sr, fadeW = 0.02f * sr;
        int i0 = 0;
        while (i0 < n)
        {
            // sync edge inside this sub-block?
            int i1 = std::min (n, i0 + 32);
            if (syncIn != nullptr)
                for (int i = i0; i < i1; ++i) { const bool edge = syncIn[i] > 0.0f && prevSync <= 0.0f; prevSync = syncIn[i]; if (edge) { if (i > i0) { i1 = i; prevSync = 0.0f; break; } reset (phsRad, true); toRotators(); } }
            const int m = i1 - i0; const float inv = 1.0f / (float) m;
            const float fc = std::abs (f[i0]);
            for (int j = 0; j < nSlots; ++j)
            {
                const int u = su_[j], k = sk_[j];
                float mm = mult[u][k]; if (dScale != 0.0f) mm *= 1.0f + dScale * dr[u][k];
                const float hz = mm * fc, w = 2.0f * (float) M_PI * mm * f[i0] / sr;
                wr[j] = std::cos (w); wi[j] = std::sin (w);
                float a = (amp[k] = target[k]) * norm;
                if (hz > nyq) a = 0.0f; else if (hz > nyq - fadeW) a *= (nyq - hz) / fadeW;
                dal[j] = (a * gl[u][k] - al[j]) * inv; dar[j] = (a * gr[u][k] - ar[j]) * inv;
                // renormalise (rotator magnitude drift)
                const float g = 1.5f - 0.5f * (zr[j] * zr[j] + zi[j] * zi[j]); zr[j] *= g; zi[j] *= g;
            }
            const int nPad = (nSlots + 7) & ~7;
            for (int i = i0; i < i1; ++i)
            {
                // 8 independent lanes so the compiler vectorises without fast-math (MSVC and GCC alike)
                float l8[8] {}, r8[8] {};
                for (int j = 0; j < nPad; j += 8)
                    for (int q = 0; q < 8; ++q)
                    {
                        const int x = j + q;
                        const float zre = zr[x], zim = zi[x];
                        l8[q] += zim * al[x]; r8[q] += zim * ar[x];
                        al[x] += dal[x]; ar[x] += dar[x];
                        zr[x] = zre * wr[x] - zim * wi[x]; zi[x] = zre * wi[x] + zim * wr[x];
                    }
                L[i] = ((l8[0] + l8[1]) + (l8[2] + l8[3])) + ((l8[4] + l8[5]) + (l8[6] + l8[7]));
                R[i] = ((r8[0] + r8[1]) + (r8[2] + r8[3])) + ((r8[4] + r8[5]) + (r8[6] + r8[7]));
            }
            stepDrift (driftAmt, m, sr);
            i0 = i1;
        }
    }

    // render n samples; f = fundamental (Hz) per sample, pm = phase modulation (cycles), sync resets
    void render (const float* f, const float* pm, const float* syncIn, float& prevSync, const float* phsRad, float gain,
                 float driftAmt, float sr, int n, float* L, float* R)
    {
        const float* lut = sinLut();
        const float norm = gain / std::sqrt ((float) U), ampA = 0.02f;
        const float dScale = driftAmt * 0.0069f;            // +-1 drift = about +-12 cents
        const float nyq = 0.48f * sr, fadeW = 0.02f * sr;
        for (int i = 0; i < n; ++i)
        {
            if (syncIn != nullptr && syncIn[i] > 0.0f && prevSync <= 0.0f) reset (phsRad, true);
            if (syncIn != nullptr) prevSync = syncIn[i];
            const float fi = f[i], inc0 = fi / sr, pmi = pm != nullptr ? pm[i] : 0.0f;
            float l = 0.0f, r = 0.0f;
            for (int k = 1; k <= K; ++k) amp[k] += (target[k] - amp[k]) * ampA;
            for (int u = 0; u < U; ++u)
                for (int k = 1; k <= K; ++k)
                {
                    const float a = amp[k];
                    float m = mult[u][k];
                    if (dScale != 0.0f) m *= 1.0f + dScale * dr[u][k];
                    const float hz = m * std::abs (fi);
                    const float p = ph[u][k];
                    float pn = p + m * inc0; pn -= std::floor (pn);
                    ph[u][k] = pn;
                    if (a == 0.0f || hz > nyq) continue;
                    float q = p + (float) k * pmi; q -= std::floor (q);
                    const float x = q * kLut; const int j = (int) x; const float fr = x - (float) j;
                    float s = (lut[j] + (lut[j + 1] - lut[j]) * fr) * a;
                    if (hz > nyq - fadeW) s *= (nyq - hz) / fadeW;
                    l += s * gl[u][k]; r += s * gr[u][k];
                }
            L[i] = l * norm; R[i] = r * norm;
        }
    }
};
static_assert(alignof(Bank) >= 32, "SIMD bank alignment must be preserved");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
} // namespace pdet
} // namespace sg
