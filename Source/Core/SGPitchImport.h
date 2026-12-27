// =============================================================================
//  Open Grid - v43: sample -> wavetable import with high-precision pitch detection
//  Combines what the best wavetable importers do:
//    * a pitch CONTOUR over the whole sound, not one guess: YIN per hop, then octave errors removed by a
//      Viterbi path over octave candidates (continuity + agreement with the sound's median pitch), median
//      smoothing, unvoiced gaps bridged
//    * frequency ESTIMATION (Serum 2 style): every frame's f0 is refined to a fraction of a cent by maximising the
//      harmonic energy sum, so each extracted cycle is exactly one period (no drift, no smeared high harmonics)
//    * import MODES (Serum / Vital / Phase Plant):
//        Dynamic   - pitch-follow: each frame one true period at the local pitch (Serum "Dynamic Pitch Follow")
//        Average   - one pitch for the whole sound (Serum "Constant Framesize, Pitch Avg"), best for steady notes
//        ZeroSnap  - the raw waveform, one period cut at a rising zero crossing (Serum "Dynamic Pitch Zero Snap")
//        Vocode    - harmonic magnitudes only with fixed phases: smooth, formant-like morphing (Vital "Vocode")
//      plus a ROOT override (Phase Plant: you give the root pitch) and a cents offset ("pitch bend")
//  Header-only, no JUCE; unit-tested in Core.
// =============================================================================
#pragma once
#include "SGSingleCycle.h"
#include <string>

namespace sg
{
namespace pitchimport
{
using cycle::kTwoPiD;
enum class Mode { Dynamic = 0, Average, ZeroSnap, Vocode };

struct Track
{
    int hop = 512, window = 4096;
    std::vector<float> f0, clarity, rms;     // per hop; f0 already octave-corrected and smoothed (0 = no pitch anywhere)
    std::vector<uint8_t> voiced;
    float median = 0.0f;                     // median pitch of the confident, loud frames
};

inline float medianOf (std::vector<float> v)
{
    if (v.empty()) return 0.0f;
    std::nth_element (v.begin(), v.begin() + (long) (v.size() / 2), v.end());
    return v[v.size() / 2];
}

// windowed segment of ~6 periods of 'f' centred on 'centre' (fixed for all candidate frequencies, so the energy
// comparison is unbiased)
struct Segment { std::vector<double> xw; double t0 = 0.0; };
inline bool makeSegment (const std::vector<float>& x, double centre, float f, float sr, Segment& s)
{
    const double L = std::min (6.0 * sr / f, 6000.0);
    const int a0 = (int) std::floor (centre - L * 0.5), a1 = (int) std::ceil (centre + L * 0.5);
    if (a0 < 0 || a1 >= (int) x.size() || f <= 0.0f) return false;
    s.xw.resize ((size_t) (a1 - a0 + 1));
    for (int n = a0; n <= a1; ++n)
    {
        const double u = ((double) n - (centre - L * 0.5)) / L;
        const double w = (u <= 0.0 || u >= 1.0) ? 0.0 : 0.5 - 0.5 * std::cos (kTwoPiD * u);
        s.xw[(size_t) (n - a0)] = (double) x[(size_t) n] * w;
    }
    return true;
}

// harmonic energy sum at fundamental f (up to 24 harmonics)
inline double harmonicEnergy (const Segment& s, double f, float sr)
{
    const int nh = std::max (1, std::min (24, (int) (0.45 * sr / f)));
    double e = 0.0;
    for (int h = 1; h <= nh; ++h)
    {
        const double dw = -kTwoPiD * h * f / sr;
        const std::complex<double> rot (std::cos (dw), std::sin (dw));
        std::complex<double> z (1.0, 0.0), acc (0.0, 0.0);
        for (double v : s.xw) { acc += v * z; z *= rot; }
        e += std::norm (acc);
    }
    return e;
}

// frequency estimation: refine f0 around 'f' (+-35 cents) to the harmonic-energy maximum (grid, then parabolic zooms)
inline float refineF0 (const std::vector<float>& x, double centre, float f, float sr)
{
    Segment seg;
    if (f <= 0.0f || ! makeSegment (x, centre, f, sr, seg)) return f;
    double best = f, span = 35.0;                                   // cents
    for (int pass = 0; pass < 3; ++pass)
    {
        const int K = pass == 0 ? 7 : 5;
        std::vector<double> c ((size_t) K), e ((size_t) K);
        int bi = 0;
        for (int k = 0; k < K; ++k)
        {
            c[(size_t) k] = -span + 2.0 * span * k / (K - 1);
            e[(size_t) k] = harmonicEnergy (seg, best * std::exp2 (c[(size_t) k] / 1200.0), sr);
            if (e[(size_t) k] > e[(size_t) bi]) bi = k;
        }
        double shift = c[(size_t) bi];
        if (bi > 0 && bi < K - 1)
        {
            const double a = e[(size_t) bi - 1], b = e[(size_t) bi], d = e[(size_t) bi + 1], den = a - 2.0 * b + d;
            if (std::abs (den) > 1e-30) shift += std::clamp (0.5 * (a - d) / den, -0.5, 0.5) * (c[1] - c[0]);
        }
        best *= std::exp2 (shift / 1200.0);
        span = (c[1] - c[0]) * 0.75;
    }
    return (float) best;
}

inline Track trackPitch (const std::vector<float>& x, float sr, int hop = 512)
{
    Track t; t.hop = hop;
    const int W = t.window;
    if ((int) x.size() < W + hop) return t;
    const int nf = ((int) x.size() - W) / hop + 1;
    t.f0.assign ((size_t) nf, 0.0f); t.clarity.assign ((size_t) nf, 0.0f); t.rms.assign ((size_t) nf, 0.0f); t.voiced.assign ((size_t) nf, uint8_t{0});
    float maxRms = 0.0f;
    for (int i = 0; i < nf; ++i)
    {
        const auto p = cycle::yin (x, i * hop, sr);
        t.f0[(size_t) i] = p.f0; t.clarity[(size_t) i] = p.clarity; t.rms[(size_t) i] = p.rms;
        maxRms = std::max (maxRms, p.rms);
    }
    std::vector<float> conf;
    for (int i = 0; i < nf; ++i)
    {
        const bool v = t.f0[(size_t) i] > 0.0f && t.clarity[(size_t) i] > 0.55f && t.rms[(size_t) i] > maxRms * 0.03f;
        t.voiced[(size_t) i] = v ? 1 : 0;
        if (v && t.clarity[(size_t) i] > 0.8f && t.rms[(size_t) i] > maxRms * 0.1f) conf.push_back (t.f0[(size_t) i]);
    }
    if (conf.empty()) for (int i = 0; i < nf; ++i) if (t.voiced[(size_t) i]) conf.push_back (t.f0[(size_t) i]);
    t.median = medianOf (conf);
    if (t.median <= 0.0f) { std::fill (t.f0.begin(), t.f0.end(), 0.0f); return t; }

    // Viterbi over octave candidates {f/3, f/2, f, 2f, 3f}: emission prefers the measured value and the sound's
    // median register; transition prefers continuity. Removes the octave jumps every single-frame detector makes.
    static const float mult[5] = { 1.0f / 3.0f, 0.5f, 1.0f, 2.0f, 3.0f };
    static const float multCost[5] = { 0.9f, 0.5f, 0.0f, 0.5f, 0.9f };
    std::vector<std::array<float, 5>> cost ((size_t) nf);
    std::vector<std::array<uint8_t, 5>> from ((size_t) nf);
    auto cand = [&] (int i, int k) { return t.f0[(size_t) i] * mult[k]; };
    for (int i = 0; i < nf; ++i)
        for (int k = 0; k < 5; ++k)
        {
            const float c = cand (i, k);
            float em = multCost[k] + 0.6f * std::abs (std::log2 (std::max (1.0f, c) / t.median));
            if (! t.voiced[(size_t) i]) em = 0.6f * std::abs (std::log2 (std::max (1.0f, c) / t.median)) * 0.2f;
            if (c < 20.0f || c > 5000.0f) em += 10.0f;
            if (i == 0) { cost[0][(size_t) k] = em; from[0][(size_t) k] = 0; continue; }
            float bestC = 1e30f; uint8_t bk = 0;
            for (int j = 0; j < 5; ++j)
            {
                const float pc = cand (i - 1, j);
                const float tr = (t.voiced[(size_t) i] && t.voiced[(size_t) i - 1]) ? 4.0f * std::abs (std::log2 (std::max (1.0f, c) / std::max (1.0f, pc))) : 0.0f;
                const float v = cost[(size_t) i - 1][(size_t) j] + tr;
                if (v < bestC) { bestC = v; bk = (uint8_t) j; }
            }
            cost[(size_t) i][(size_t) k] = bestC + em;
            from[(size_t) i][(size_t) k] = bk;
        }
    int k = 0;
    for (int j = 1; j < 5; ++j) if (cost[(size_t) nf - 1][(size_t) j] < cost[(size_t) nf - 1][(size_t) k]) k = j;
    std::vector<float> path ((size_t) nf);
    for (int i = nf - 1; i >= 0; --i) { path[(size_t) i] = cand (i, k); k = from[(size_t) i][(size_t) k]; }
    // unvoiced frames: bridge from the voiced neighbours; then a 5-point median on the voiced path
    int lastV = -1;
    for (int i = 0; i < nf; ++i)
    {
        if (! t.voiced[(size_t) i]) continue;
        if (lastV < 0) for (int j = 0; j < i; ++j) path[(size_t) j] = path[(size_t) i];
        else for (int j = lastV + 1; j < i; ++j)
        {
            const float u = (float) (j - lastV) / (float) (i - lastV);
            path[(size_t) j] = path[(size_t) lastV] * std::exp2 (u * std::log2 (path[(size_t) i] / path[(size_t) lastV]));
        }
        lastV = i;
    }
    if (lastV < 0) { std::fill (path.begin(), path.end(), t.median); }
    else for (int j = lastV + 1; j < nf; ++j) path[(size_t) j] = path[(size_t) lastV];
    t.f0 = path;
    for (int i = 2; i + 2 < nf; ++i)
    {
        std::array<float, 5> w { path[(size_t) i - 2], path[(size_t) i - 1], path[(size_t) i], path[(size_t) i + 1], path[(size_t) i + 2] };
        std::nth_element (w.begin(), w.begin() + 2, w.end());
        t.f0[(size_t) i] = w[2];
    }
    return t;
}

struct Options
{
    Mode mode = Mode::Dynamic;
    int maxFrames = 256, size = 2048;
    float rootHz = 0.0f;                     // > 0: use this root pitch instead of detecting (Phase Plant)
    float centsOffset = 0.0f;                // shifts the analysis pitch (Phase Plant "pitch bend") - formant-like effects
    bool refine = true;                      // frequency estimation per frame
};

struct Result
{
    std::vector<std::vector<float>> frames;
    float f0 = 0.0f;                         // median detected pitch (Hz)
    float voicedFraction = 0.0f;
    double startSec = 0.0, endSec = 0.0;     // span of the sound the frames cover (for Scan Time)
    bool pitched = false;
    std::string info;
};

// one period starting at a rising zero crossing near 'centre', resampled (cubic) to 'size' samples
inline std::vector<float> zeroSnapCycle (const std::vector<float>& x, double centre, double period, int size)
{
    std::vector<float> y;
    const int n = (int) x.size();
    const int c = (int) centre;
    double z = -1.0;
    for (int d = 0; d <= (int) (period * 0.5) && z < 0.0; ++d)
        for (int s : { c + d, c - d })
            if (s > 1 && s + (int) period + 3 < n && x[(size_t) s - 1] < 0.0f && x[(size_t) s] >= 0.0f)
            { z = (double) (s - 1) + (double) (-x[(size_t) s - 1]) / (double) (x[(size_t) s] - x[(size_t) s - 1] + 1e-20f); break; }
    if (z < 0.0) z = centre;
    if (z < 2.0 || z + period + 3.0 >= (double) n) return y;
    y.resize ((size_t) size);
    for (int i = 0; i < size; ++i)
    {
        const double p = z + period * i / size;
        const int i0 = (int) p; const float fr = (float) (p - i0);
        const float xm = x[(size_t) i0 - 1], x0 = x[(size_t) i0], x1 = x[(size_t) i0 + 1], x2 = x[(size_t) i0 + 2];
        const float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
        y[(size_t) i] = ((c3 * fr + c2) * fr + c1) * fr + x0;
    }
    // remove DC and the tiny loop mismatch (the sample one period later vs the first), then normalise
    double m = 0; for (float v : y) m += v; m /= size;
    double endErr = 0.0;
    {
        const double p = z + period;
        const int i0 = (int) p; const float fr = (float) (p - i0);
        if (i0 + 2 < n)
        {
            const float xm = x[(size_t) i0 - 1], x0 = x[(size_t) i0], x1 = x[(size_t) i0 + 1], x2 = x[(size_t) i0 + 2];
            const float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
            endErr = (double) (((c3 * fr + c2) * fr + c1) * fr + x0) - y[0];
        }
    }
    float pk = 1e-9f;
    for (int i = 0; i < size; ++i) { y[(size_t) i] = (float) (y[(size_t) i] - m - endErr * ((double) i / size - 0.5)); pk = std::max (pk, std::abs (y[(size_t) i])); }
    for (auto& v : y) v *= 0.95f / pk;
    return y;
}

inline Result importFrames (const std::vector<float>& x, float sr, const Options& o = {})
{
    Result r;
    if ((int) x.size() < 8192) return r;
    const auto t = trackPitch (x, sr);
    if (t.f0.empty() || t.median <= 0.0f) { r.info = "no stable pitch"; return r; }
    int nv = 0; for (auto v : t.voiced) nv += v;
    r.voicedFraction = (float) nv / (float) t.voiced.size();
    r.f0 = t.median;
    r.pitched = r.voicedFraction > 0.15f || o.rootHz > 0.0f;
    if (! r.pitched) { r.info = "no stable pitch"; return r; }
    // span: first to last voiced frame (attack's first 20 ms skipped)
    int first = 0, last = (int) t.voiced.size() - 1;
    while (first < last && ! t.voiced[(size_t) first]) ++first;
    while (last > first && ! t.voiced[(size_t) last]) --last;
    const double c0 = std::max ((double) first * t.hop + t.window * 0.5, 0.02 * sr + t.window * 0.25);
    const double c1 = std::max (c0, (double) last * t.hop + t.window * 0.5);
    r.startSec = c0 / sr; r.endSec = c1 / sr;
    const int n = std::clamp ((int) ((c1 - c0) / 1024.0) + 1, 1, std::max (1, o.maxFrames));
    const float bend = std::exp2 (o.centsOffset / 1200.0f);
    // the whole-sound pitch for Average mode: refined at the loudest confident frame
    float avg = o.rootHz > 0.0f ? o.rootHz : t.median;
    if (o.rootHz <= 0.0f && o.refine)
    {
        int bi = -1; float br = 0;
        for (size_t i = 0; i < t.f0.size(); ++i) if (t.voiced[i] && t.clarity[i] > 0.8f && t.rms[i] > br && std::abs (std::log2 (t.f0[i] / t.median)) < 0.05f) { br = t.rms[i]; bi = (int) i; }
        if (bi >= 0) avg = refineF0 (x, (double) bi * t.hop + t.window * 0.5, t.median, sr);
    }
    std::vector<float> amp, ph, refined;
    for (int i = 0; i < n; ++i)
    {
        const double centre = n == 1 ? c0 : c0 + (c1 - c0) * i / (n - 1);
        const int ti = std::clamp ((int) std::lround ((centre - t.window * 0.5) / t.hop), 0, (int) t.f0.size() - 1);
        float f = o.rootHz > 0.0f ? o.rootHz : (o.mode == Mode::Average ? avg : t.f0[(size_t) ti]);
        if (o.refine && o.rootHz <= 0.0f && o.mode != Mode::Average && t.voiced[(size_t) ti]) f = refineF0 (x, centre, f, sr);
        f *= bend;
        refined.push_back (f);
        if (o.mode == Mode::ZeroSnap)
        {
            auto y = zeroSnapCycle (x, centre, sr / f, o.size);
            if (! y.empty()) r.frames.push_back (std::move (y));
            continue;
        }
        int periods = std::clamp ((int) (0.05f * f), 3, 12);
        bool ok = false;
        while (periods >= 2 && ! (ok = cycle::harmonics (x, centre, f, sr, periods, amp, ph))) --periods;
        if (! ok) continue;
        if (o.mode == Mode::Vocode) for (size_t h = 1; h < ph.size(); ++h) ph[h] = -0.5f * (float) kPiD;   // magnitudes only: all sines
        r.frames.push_back (cycle::synthCycle (amp, ph, o.size, o.mode != Mode::Vocode));
    }
    if (r.frames.empty()) { r.pitched = false; r.info = "no usable cycles"; return r; }
    if (o.rootHz <= 0.0f && ! refined.empty()) r.f0 = medianOf (refined) / bend;
    static const char* names[] = { "dynamic pitch", "pitch average", "zero snap", "vocode" };
    r.info = std::to_string (r.frames.size()) + " cycles, " + names[(int) o.mode] + ", " + std::to_string ((int) std::lround (r.f0 * 10.0f) / 10) + "."
           + std::to_string ((int) std::lround (r.f0 * 10.0f) % 10) + " Hz" + (o.rootHz > 0.0f ? " (root set)" : "");
    return r;
}
} // namespace pitchimport
} // namespace sg
