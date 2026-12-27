// =============================================================================
//  Spectra Grid - high-precision band-limited table reading (v16.3)
//
//  Every periodic table in Spectra Grid (wavetables, spectral / additive
//  oscillators, the classic saw / pulse / triangle) is band-limited when it is
//  built, so the only remaining error is in reading it between samples.
//  Linear interpolation of a table with ~2 samples per partial costs 35-90 dB;
//  here tables hold >= 4 samples per partial and are read with a 16-tap
//  Kaiser-windowed sinc (beta 14) from a 2048-phase polyphase kernel with
//  linear interpolation between phases, at a double-precision position:
//  measured >= 138 dB below the signal (see Tools/sg_test_nsr.cpp).
// =============================================================================
#pragma once
#include "SGCore.h"
#include <vector>
#include <cmath>
#include <complex>

namespace sg::hq
{
constexpr int kTaps = 16, kHalf = kTaps / 2, kPhases = 2048;

struct Kernel
{
    // h[p * kTaps + t]: tap t (offset t - kHalf + 1 from the base sample) for fractional position p / kPhases
    std::vector<float> h;
    Kernel()
    {
        h.assign ((size_t) (kPhases + 1) * kTaps, 0.0f);
        const double beta = 14.0;
        auto i0 = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 300; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-21 * s) break; } return s; };
        const double ib = i0 (beta);
        for (int p = 0; p <= kPhases; ++p)
        {
            const double frac = (double) p / kPhases;
            double sum = 0;
            for (int t = 0; t < kTaps; ++t)
            {
                const double d = (double) (t - kHalf + 1) - frac;
                const double r = d / (double) kHalf;
                const double w = std::abs (r) < 1.0 ? i0 (beta * std::sqrt (1.0 - r * r)) / ib : 0.0;
                const double s = std::abs (d) < 1e-12 ? 1.0 : std::sin (kPiD * d) / (kPiD * d);
                h[(size_t) p * kTaps + (size_t) t] = (float) (s * w);
                sum += s * w;
            }
            (void) sum;
        }
    }
    static const Kernel& get() { static const Kernel k; return k; }
};

// coefficients for one read position (shared by every table read at the same position and size)
struct Coeffs
{
    float c[kTaps];
    long base = 0;
    inline void set (double x) noexcept         // x = position in samples (table units)
    {
        if (! (std::abs (x) < 1.0e15)) x = 0.0;     // v22: NaN / inf (runaway modulation) would index outside the kernel
        const double fl = std::floor (x);
        base = (long) fl;
        const double fp = (x - fl) * (double) kPhases;
        const int p = std::min (kPhases - 1, (int) fp);
        const float a = (float) (fp - (double) p);
        const float* h0 = &Kernel::get().h[(size_t) p * kTaps];
        const float* h1 = h0 + kTaps;
        for (int t = 0; t < kTaps; ++t) c[t] = h0[t] + (h1[t] - h0[t]) * a;
    }
    // Shared by direct stretch playback and both resynthesis attack paths.
    inline float applyFinite (const float* d, int len) const noexcept
    {
        const long first = base - kHalf + 1;
        float acc = 0;
        if (first >= 0 && first + kTaps <= len)
            for (int t = 0; t < kTaps; ++t) acc += d[first + t] * c[t];
        else
            for (int t = 0; t < kTaps; ++t)
                if (first + t >= 0 && first + t < len) acc += d[first + t] * c[t];
        return acc;
    }

    // periodic table of power-of-two size n (mask = n - 1)
    inline float apply (const float* d, int mask) const noexcept
    {
        float acc = 0.0f;
        const long b = base - kHalf + 1;
        for (int t = 0; t < kTaps; ++t) acc += d[(size_t) ((b + t) & mask)] * c[t];
        return acc;
    }
};

inline float readPeriodic (const float* d, int n, double phase) noexcept
{
    double f = phase - std::floor (phase);
    if (! (f >= 0.0 && f < 1.0)) f = 0.0;          // v22: a NaN / inf phase (runaway modulation) indexed outside the kernel
    Coeffs k; k.set (f * (double) n);
    return k.apply (d, n - 1);
}

// table size for a band-limited table holding numPartials partials (>= 4 samples per partial)
inline int tableSizeFor (int numPartials) noexcept
{
    int n = 64;
    while (n < 4 * numPartials + 4) n <<= 1;
    return n;
}

// v65: partial counts for mip-mapped tables, quarter-octave spaced (maxP, maxP * 2^-1/4, ... 1). With octave spacing
// the chosen table could stop at half of Nyquist: whole notes (about every octave, a few semitones each) lost their top
// octave of harmonics and sounded darker than their neighbours. Quarter-octave levels keep the top partial within 16 %
// of Nyquist for every note.
inline std::vector<int> mipPartialCounts (int maxP, int perOctave = 4)
{
    std::vector<int> pcs;
    maxP = std::max (1, maxP);
    for (int l = 0; ; ++l)
    {
        const int pc = std::max (1, (int) std::floor ((double) maxP * std::pow (2.0, -(double) l / (double) perOctave) + 1.0e-9));
        if (pcs.empty() || pc < pcs.back()) pcs.push_back (pc);
        if (pc == 1) break;
    }
    return pcs;
}

//------------------------------------------------------------------------------
// classic waveforms as band-limited tables, semitone spaced (v65; the top partial is always within 6 % of Nyquist)
class ClassicTables
{
public:
    enum Wave { Saw = 0, Triangle = 1 };
    static const ClassicTables& get() { static const ClassicTables t; return t; }

    struct Level { int partials = 1, size = 64; std::vector<float> data; };
    // the level whose partials all stay below Nyquist at |freq|
    const Level& levelFor (int wave, double freq, double sr) const noexcept
    {
        const auto& L = levels[(size_t) wave];
        const double allowed = 0.5 * sr / std::max (std::abs (freq), 1.0);
        size_t l = 0;
        while (l + 1 < L.size() && (double) L[l].partials > allowed) ++l;
        return L[l];
    }
    static float read (const Level& lv, double phase) noexcept { return readPeriodic (lv.data.data(), lv.size, phase); }

private:
    std::vector<Level> levels[2];
    static void inverseFFT (std::vector<std::complex<double>>& a)
    {
        const size_t n = a.size();
        for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (a[i], a[j]); }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const double ang = 2.0 * kPiD / (double) len;
            for (size_t i = 0; i < n; i += len)
                for (size_t k = 0; k < len / 2; ++k)
                {
                    const std::complex<double> w = std::polar (1.0, ang * (double) k);
                    const auto u = a[i + k], v = a[i + k + len / 2] * w;
                    a[i + k] = u + v; a[i + k + len / 2] = u - v;
                }
        }
    }
    ClassicTables()
    {
        const int maxP = 2048;
        for (int w = 0; w < 2; ++w)
        {
            int last = -1;
            for (int q = 0; ; ++q)
            {
                const int P = std::max (1, (int) std::floor ((double) maxP / std::pow (2.0, q / 12.0)));   // v65: semitone levels (top partial within 6 % of Nyquist)
                if (P == last) { if (P == 1) break; continue; }
                last = P;
                Level lv; lv.partials = P; lv.size = tableSizeFor (P); lv.data.assign ((size_t) lv.size, 0.0f);
                // spectrum -> one cycle by a double-precision inverse FFT (exact to float resolution)
                std::vector<std::complex<double>> X ((size_t) lv.size);
                for (int k = 1; k <= P; ++k)
                {
                    std::complex<double> c;
                    if (w == Saw) c = std::complex<double> (0.0, 1.0 / (kPiD * k));                       // -2/(pi k) sin  ->  coefficient j/(pi k)
                    else if (k & 1) c = std::complex<double> (-4.0 / (kPiD * kPiD * (double) k * k), 0.0);   // -8/(pi^2 k^2) cos
                    X[(size_t) k] = c; X[(size_t) (lv.size - k)] = std::conj (c);
                }
                inverseFFT (X);
                for (int i = 0; i < lv.size; ++i) lv.data[(size_t) i] = (float) X[(size_t) i].real();
                levels[w].push_back (std::move (lv));
                if (P == 1) break;
            }
        }
    }
};
} // namespace sg::hq
