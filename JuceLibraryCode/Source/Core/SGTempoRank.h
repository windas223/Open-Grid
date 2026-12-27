// =============================================================================
//  Open Grid - SGTempoRank: the last step of the BPM detector, trained on loops with a known tempo
//
//  The trackers (SGStretch trackBeats, SGBeatNet) find a pulse; which multiple of it is "the tempo" is ambiguous on a
//  short loop. Here every plausible tempo is a candidate - the trackers' tempi and their 2:1, 3:2, 4:3 relatives, and
//  every tempo for which the sample holds a whole number of beats - and a small model scores each one by how its grid
//  fits the onsets, the network's beat activation and the sample length. The best score wins.
//  Weights: SGTempoRankWeights.inc (public, trained on generated loops / songs with a known tempo, see there), or a
//  local SGTempoRankWeights.private.inc (see below).
//  Offline only (analysis thread). No dependencies.
// =============================================================================
#pragma once
#include <vector>
#include <cmath>
#include <algorithm>
#include <array>

namespace sg
{
namespace temporank
{
constexpr double kMinBpm = 60.0, kMaxBpm = 190.0;
constexpr int kNumFeatures = 34;
using Features = std::array<float, kNumFeatures>;

struct Candidate { double bpm = 0; int beats = 0; /* > 0: the sample is exactly this many beats long */ Features f {}; double score = 0; };

struct Input
{
    const std::vector<float>* odf = nullptr;     // onset function, one value per hop
    int hop = 256;
    const std::vector<double>* onsets = nullptr; // samples
    const std::vector<float>* strength = nullptr;
    const std::vector<float>* pb = nullptr;      // network P(beat), 100 frames/s (may be empty)
    const std::vector<float>* pd = nullptr;      // network P(downbeat)
    int length = 0; double sr = 44100.0;
    double dspBpm = 0;                           // the classic tracker
    double curBpm = 0;                           // the tracker the detector would report without this step
    bool loudEnd = false;                        // sound right up to the end
};

// mean of v (linear interpolation) on the grid ph + k T
inline double gridMean (const std::vector<float>& v, double T, double ph)
{
    double s = 0; int c = 0; const int F = (int) v.size();
    for (double t = ph; t < F - 1; t += T) { const int i = (int) t; const double f = t - i; s += v[(size_t) i] * (1 - f) + v[(size_t) i + 1] * f; ++c; }
    return c > 0 ? s / c : 0.0;
}
inline double gridBest (const std::vector<float>& v, double T, double& bestPh)
{
    double b = -1; const double step = std::max (1.0, T / 48.0);
    for (double ph = 0; ph < T; ph += step) { const double g = gridMean (v, T, ph); if (g > b) { b = g; bestPh = ph; } }
    return std::max (0.0, b);
}
inline std::vector<float> dilate (const std::vector<float>& v, int w)
{
    std::vector<float> o (v.size());
    const int F = (int) v.size();
    for (int i = 0; i < F; ++i) { float m = 0; for (int j = std::max (0, i - w); j <= std::min (F - 1, i + w); ++j) m = std::max (m, v[(size_t) j]); o[(size_t) i] = m; }
    return o;
}

inline std::vector<Candidate> candidates (const Input& in)
{
    std::vector<Candidate> out;
    const double secs = in.length / in.sr;
    auto add = [&] (double bpm, int beats)
    {
        if (! (bpm >= kMinBpm && bpm <= kMaxBpm)) return;
        for (auto& c : out) if (std::abs (c.bpm / bpm - 1.0) < 0.006) return;
        Candidate c; c.bpm = bpm; c.beats = beats; out.push_back (c);
    };
    // whole numbers of beats first: they give the exact tempo
    for (int nb = 1; nb <= 512; nb += nb < 4 ? 1 : nb < 8 ? 2 : nb < 64 ? 4 : nb < 128 ? 8 : 16)
        add (60.0 * nb / secs, nb);
    for (double b : { in.curBpm, in.dspBpm })
        if (b > 0) for (double m : { 1.0, 2.0, 0.5, 1.5, 2.0 / 3.0, 4.0 / 3.0, 0.75 }) add (b * m, 0);
    if (out.empty()) return out;

    const auto& on = *in.onsets; const auto& st = *in.strength;
    const double fr = in.sr / in.hop;
    const auto sm = dilate (*in.odf, std::max (1, (int) std::lround (0.012 * fr)));
    double meanSm = 1e-9; for (float v : sm) meanSm += v; meanSm /= std::max<size_t> (1, sm.size());
    const bool net = in.pb != nullptr && ! in.pb->empty();
    std::vector<float> pb, pd;
    if (net) { pb = dilate (*in.pb, 2); pd = dilate (*in.pd, 2); }
    double mpb = 1e-3, mpd = 1e-3; for (float v : pb) mpb += v / pb.size(); for (float v : pd) mpd += v / pd.size();
    const double firstOn = on.empty() ? 1e9 : on.front() / in.sr;
    const bool atStart = firstOn < 0.03;
    double sumSt = 1e-9; for (float v : st) sumSt += 0.1 + v;
    // share of the onsets on a grid of period P (seconds) from ph, above what chance would give, 0 .. 1
    auto onsetFit = [&] (double P, double ph)
    {
        double s = 0; const double sg = 0.012;
        for (size_t i = 0; i < on.size(); ++i) { const double d = std::remainder (on[i] / in.sr - ph, P); s += (0.1 + st[i]) * std::exp (-0.5 * d * d / (sg * sg)); }
        const double chance = std::min (0.95, sg * 2.5066 / P);
        return (s / sumSt - chance) / (1.0 - chance);
    };
    for (auto& c : out)
    {
        const double P = 60.0 / c.bpm, T = P * fr, Tn = P * 100.0;
        double ph = 0, phN = 0, dum = 0;
        const double g = gridBest (sm, T, ph), g0 = gridMean (sm, T, 0.0);
        const double gHalf = gridMean (sm, T, std::fmod (ph + 0.5 * T, T));
        const double g2 = gridBest (sm, 2.0 * T, dum), g4 = gridBest (sm, 4.0 * T, dum), gE = gridBest (sm, 0.5 * T, dum), gT = gridBest (sm, T / 3.0, dum);
        const double lm = std::log (meanSm + 1e-9);
        auto lg = [&] (double v) { return (float) std::clamp (std::log (v + 1e-3 * meanSm) - lm, -3.0, 3.0); };
        const double phS = c.beats > 0 && atStart ? 0.0 : ph / fr;
        auto& f = c.f; int k = 0;
        // tempo prior: hat functions over log tempo
        static const double knots[9] = { 60, 75, 88, 100, 115, 128, 145, 165, 190 };
        for (int q = 0; q < 9; ++q)
        {
            const double x = std::log (c.bpm), a = std::log (knots[q]);
            double h = 0;
            if (x <= a && q > 0) h = 1.0 - (a - x) / (a - std::log (knots[q - 1])); else if (x >= a && q < 8) h = 1.0 - (x - a) / (std::log (knots[q + 1]) - a); else h = 1.0;
            f[(size_t) k++] = (float) std::clamp (h, 0.0, 1.0);
        }
        // length
        const double nb = secs / P; const int rn = (int) std::lround (nb);
        const bool whole = rn >= 1 && std::abs (nb - rn) < 0.05;
        const bool pow2 = rn > 0 && (rn & (rn - 1)) == 0;
        f[(size_t) k++] = whole ? 1.0f : 0.0f;
        f[(size_t) k++] = whole && rn % 4 == 0 ? 1.0f : 0.0f;
        f[(size_t) k++] = whole && rn % 8 == 0 ? 1.0f : 0.0f;
        f[(size_t) k++] = whole && rn % 16 == 0 ? 1.0f : 0.0f;
        f[(size_t) k++] = whole && pow2 ? 1.0f : 0.0f;
        f[(size_t) k++] = whole && pow2 && atStart ? 1.0f : 0.0f;
        f[(size_t) k++] = whole && pow2 && in.loudEnd ? 1.0f : 0.0f;
        // onset function on the grid
        f[(size_t) k++] = lg (g); f[(size_t) k++] = lg (g0); f[(size_t) k++] = lg (gHalf);
        f[(size_t) k++] = lg (g2); f[(size_t) k++] = lg (g4); f[(size_t) k++] = lg (gE); f[(size_t) k++] = lg (gT);
        // onsets on sixteenths / eighths / triplets
        f[(size_t) k++] = (float) onsetFit (P / 4.0, phS); f[(size_t) k++] = (float) onsetFit (P / 2.0, phS);
        f[(size_t) k++] = (float) onsetFit (P / 3.0, phS); f[(size_t) k++] = (float) onsetFit (P, phS);
        // network
        if (net)
        {
            const double a = gridBest (pb, Tn, phN);
            f[(size_t) k++] = (float) a; f[(size_t) k++] = (float) std::clamp (std::log ((a + 1e-3) / mpb), -3.0, 3.0);
            f[(size_t) k++] = (float) gridMean (pb, Tn, std::fmod (phN + 0.5 * Tn, Tn));
            f[(size_t) k++] = (float) std::clamp (std::log ((gridBest (pd, 4.0 * Tn, dum) + 1e-3) / mpd), -3.0, 3.0);
        }
        else k += 4;
        // the trackers' own answers
        auto near = [&] (double b) { return b > 0 && std::abs (b / c.bpm - 1.0) < 0.02; };
        f[(size_t) k++] = near (in.curBpm) ? 1.0f : 0.0f;
        f[(size_t) k++] = near (in.dspBpm) ? 1.0f : 0.0f;
        f[(size_t) k++] = near (in.curBpm) && near (in.dspBpm) ? 1.0f : 0.0f;
    }
    return out;
}
// Weights: the repository ships SGTempoRankWeights.inc, trained on generated material only. A local build uses
// SGTempoRankWeights.private.inc instead when that file exists (git-ignored, never published); define
// SG_TEMPO_RANK_PUBLIC to build with the public weights anyway.
#if ! defined (SG_TEMPO_RANK_PUBLIC) && __has_include ("SGTempoRankWeights.private.inc")
#include "SGTempoRankWeights.private.inc"
constexpr bool kPrivateWeights = true;
#else
#include "SGTempoRankWeights.inc"
constexpr bool kPrivateWeights = false;
#endif
// the network heard a changing tempo: a steady one only wins when at least this share of the onsets sits on its grid
constexpr double steadyFit = 0.3;
inline double gridFit (const Candidate& c) { return std::max (c.f[23], c.f[25]); }     // onsets on sixteenths / triplets

// the best tempo, or bpm 0 when there is no candidate
inline Candidate choose (const Input& in)
{
    Candidate best; best.score = -1e300;
    for (auto& c : candidates (in))
    {
        double s = 0; for (int i = 0; i < kNumFeatures; ++i) s += (double) kWeights[i] * c.f[(size_t) i];
        if (s > best.score) { best = c; best.score = s; }
    }
    return best;
}
} // namespace temporank
} // namespace sg
