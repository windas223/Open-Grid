// =============================================================================
//  v29.19: rebuilt after Tablas de Paula et al., "Sound Matching with a Differentiable Karplus-Strong Algorithm" (DAFx26):
//   - extended KS model in the Pluck (pick-position comb, strike filter, exact tuning); fitted here
//   - RT60 parameterisation: decay + damping fitted to the measured RT60 of the first 10 harmonics (paper Eq. 16, log(1+RT60) L1)
//   - revisited multi-scale spectral loss (log magnitude, L2, prime flat-top windows 67 .. 2053) for the excitation
//   - external f0 (YIN) and onset (spectral flux + backtracking) detectors, as the paper's Audio-Only variant
//  (Their spectral optimal-transport loss is not used: the paper found it weak and blind to f0.)
//  Older header text below describes v29.15.
// =============================================================================
//  Open Grid - "Match this sample" for the Pluck (Karplus-Strong) module (v29.15)
//  Analysis by synthesis (the idea behind differentiable sound matching, e.g. "Sound Matching with a Differentiable
//  Karplus-Strong Algorithm", DAFx 2026 - here with a derivative-free search, so the real engine module is matched):
//   1. pitch: autocorrelation of 40..240 ms after the attack -> MIDI note + cents
//   2. features: log energy in 32 log-spaced bands (50 Hz .. 16 kHz), 2048-sample frames every 1024, first 2 s,
//      normalised to the loudest frame (level independent); floor -70 dB
//   3. Pluck renders through the engine (same note, same cents) compared by mean squared band difference (dB);
//      a coarse grid over Decay x Damping x Brightness, then coordinate refinement of all four (incl. Burst)
//  Offline (message / worker thread); ~100 short renders, about a second.
// =============================================================================
#pragma once
#include "SGEngine.h"
#include <vector>
#include <cmath>
#include <complex>
#include <algorithm>
#include <string>
#ifndef M_PI
#define M_PI 3.14159265358979323846     // MSVC: not defined without _USE_MATH_DEFINES
#endif

namespace sg
{
namespace pluckmatch
{
struct Result
{
    bool ok = false;
    int note = 60; float cents = 0;
    float damping = 0.4f, burstMs = 4, decayS = 3, brightness = 0.7f;
    float pick = 0, strike = 1;                    // v29.19
    double loss = 1e9, lossStart = 1e9;            // multi-scale spectral loss (MSS) of the final / first candidate
    double rtErr = 0;                              // mean |log(1+RT60)| error of the first harmonics after the RT60 stage
    int harmonicsMeasured = 0;
    float rt60Target[10] {}, rt60Fit[10] {};
    int renders = 0;
};

// ---- f0: YIN (cumulative mean normalised difference, absolute threshold, parabolic refinement)
inline double estimateF0 (const float* x, int n, float sr, int onset)
{
    const int a = onset + (int) (0.03 * sr), W = (int) (0.05 * sr);
    const int maxLag = std::min ((int) (sr / 40.0), (n - a - W) - 2), minLag = (int) (sr / 2000.0);
    if (maxLag <= minLag + 2 || a < 0) return 0.0;
    std::vector<double> d ((size_t) maxLag + 2, 0.0), cm ((size_t) maxLag + 2, 1.0);
    for (int L = 1; L <= maxLag + 1; ++L) { double s = 0; for (int i = a; i < a + W; ++i) { const double e = (double) x[i] - x[i + L]; s += e * e; } d[(size_t) L] = s; }
    double run = 0;
    for (int L = 1; L <= maxLag + 1; ++L) { run += d[(size_t) L]; cm[(size_t) L] = run > 0 ? d[(size_t) L] * L / run : 1.0; }
    int best = -1;
    for (int L = minLag; L <= maxLag; ++L) if (cm[(size_t) L] < 0.15) { while (L + 1 <= maxLag && cm[(size_t) L + 1] < cm[(size_t) L]) ++L; best = L; break; }
    if (best < 0) { double mn = 1e9; for (int L = minLag; L <= maxLag; ++L) if (cm[(size_t) L] < mn) { mn = cm[(size_t) L]; best = L; } }
    const double y0 = cm[(size_t) best - 1], y1 = cm[(size_t) best], y2 = cm[(size_t) best + 1], den = y0 - 2 * y1 + y2;
    return sr / (best + (std::abs (den) > 1e-12 ? 0.5 * (y0 - y2) / den : 0.0));
}

// ---- small helpers: in-place radix-2 FFT (complex)
inline void fft (std::vector<std::complex<double>>& b)
{
    const int N = (int) b.size();
    for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (b[(size_t) i], b[(size_t) j]); }
    for (int len = 2; len <= N; len <<= 1) { const auto w = std::polar (1.0, -2 * M_PI / len); for (int i = 0; i < N; i += len) { std::complex<double> wn = 1; for (int j = 0; j < len / 2; ++j) { auto u = b[(size_t) (i + j)], v = b[(size_t) (i + j + len / 2)] * wn; b[(size_t) (i + j)] = u + v; b[(size_t) (i + j + len / 2)] = u - v; wn *= w; } } }
}

// ---- onset: spectral flux (1024 / 256) peak, backtracked to the preceding energy minimum
inline int detectOnset (const float* x, int n)
{
    const int W = 1024, Hp = 256, F = std::max (0, (n - W) / Hp);
    if (F < 3) return 0;
    std::vector<double> flux ((size_t) F, 0.0), en ((size_t) F, 0.0), prev (W / 2, 0.0);
    std::vector<std::complex<double>> b (W);
    for (int f = 0; f < F; ++f)
    {
        for (int i = 0; i < W; ++i) b[(size_t) i] = x[f * Hp + i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / W));
        fft (b);
        double fl = 0, e = 0;
        for (int k = 1; k < W / 2; ++k) { const double m = std::log1p (100.0 * std::abs (b[(size_t) k])); fl += std::max (0.0, m - prev[(size_t) k]); prev[(size_t) k] = m; e += std::norm (b[(size_t) k]); }
        flux[(size_t) f] = fl; en[(size_t) f] = e;
    }
    int pk = 0; for (int f = 1; f < F; ++f) if (flux[(size_t) f] > flux[(size_t) pk]) pk = f;
    int f = pk; while (f > 0 && en[(size_t) f - 1] < en[(size_t) f]) --f;          // backtrack
    return f * Hp;
}

// ---- revisited multi-scale spectral loss (DAFx26): log magnitude, L2, prime windows {67 .. 2053}, flat-top, hop = window / 2
inline std::vector<std::vector<float>> mssFeatures (const float* x, int n)
{
    static const int wins[6] = { 67, 127, 257, 509, 1021, 2053 };
    std::vector<std::vector<float>> out;
    for (int W : wins)
    {
        int N = 1; while (N < W) N <<= 1;
        const int Hp = W / 2, F = std::max (1, (n - W) / Hp);
        std::vector<float> m; m.reserve ((size_t) F * (N / 2));
        std::vector<std::complex<double>> b ((size_t) N);
        for (int f = 0; f < F; ++f)
        {
            std::fill (b.begin(), b.end(), 0.0);
            for (int i = 0; i < W; ++i)
            {
                const double t = 2 * M_PI * i / (W - 1);
                const double ft = 0.21557895 - 0.41663158 * std::cos (t) + 0.277263158 * std::cos (2 * t) - 0.083578947 * std::cos (3 * t) + 0.006947368 * std::cos (4 * t);
                const int s = f * Hp + i; b[(size_t) i] = s < n ? x[s] * ft : 0.0;
            }
            fft (b);
            for (int k = 0; k < N / 2; ++k) m.push_back ((float) std::log1p (std::abs (b[(size_t) k])));
        }
        out.push_back (std::move (m));
    }
    return out;
}
inline double mssLoss (const std::vector<std::vector<float>>& a, const std::vector<std::vector<float>>& b)
{
    double s = 0;
    for (size_t q = 0; q < a.size(); ++q) { double e = 0; const size_t N = std::min (a[q].size(), b[q].size()); for (size_t i = 0; i < N; ++i) { const double d = a[q][i] - b[q][i]; e += d * d; } s += std::sqrt (e); }
    return s;
}

// ---- RT60 of the first harmonics, measured (dB slope of each harmonic's STFT magnitude after its peak)
inline int measureRt60 (const float* x, int n, float sr, double f0, float* rt)
{
    const int W = 2048, Hp = 512, F = std::min ((n - W) / Hp, (int) (4.0 * sr / Hp));
    if (F < 8) return 0;
    std::vector<std::vector<double>> db (10, std::vector<double> ((size_t) F, -200.0));
    std::vector<std::complex<double>> b (W);
    for (int f = 0; f < F; ++f)
    {
        for (int i = 0; i < W; ++i) b[(size_t) i] = x[f * Hp + i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / W));
        fft (b);
        for (int k = 1; k <= 10; ++k)
        {
            const int c = (int) std::lround (k * f0 * W / sr), wq = std::max (2, (int) (0.03 * c));
            if (c + wq >= W / 2) continue;
            double mx = 0; for (int q = c - wq; q <= c + wq; ++q) mx = std::max (mx, std::abs (b[(size_t) q]));
            db[(size_t) k - 1][(size_t) f] = 20 * std::log10 (mx + 1e-12);
        }
    }
    double top = -200; for (auto& v : db) for (double d : v) top = std::max (top, d);
    int ok = 0;
    for (int k = 0; k < 10; ++k)
    {
        auto& v = db[(size_t) k];
        int p = 0; for (int f = 1; f < F; ++f) if (v[(size_t) f] > v[(size_t) p]) p = f;
        if (v[(size_t) p] < top - 50) { rt[k] = 0; continue; }                   // too weak to measure
        // fit from 2 frames after the peak while above (peak - 45 dB) and above the floor (top - 80 dB)
        double sx = 0, sy = 0, sxx = 0, sxy = 0; int m = 0;
        for (int f = p + 2; f < F; ++f) { if (v[(size_t) f] < v[(size_t) p] - 45 || v[(size_t) f] < top - 80) break; const double t = f * (double) Hp / sr; sx += t; sy += v[(size_t) f]; sxx += t * t; sxy += t * v[(size_t) f]; ++m; }
        if (m < 4) { rt[k] = 0; continue; }
        const double slope = (m * sxy - sx * sy) / (m * sxx - sx * sx);           // dB / s
        rt[k] = (float) (slope < -0.5 ? std::min (60.0, -60.0 / slope) : 60.0);
        ++ok;
    }
    return ok;
}
// RT60 of harmonic k (1-based) for the Pluck loop: per round trip gain fbGain * |H_lp(w_k)| (paper Eq. 16)
inline double pluckRt60 (double decayS, double damping, double f0, float sr, int k)
{
    const double fb = std::pow (0.001, 1.0 / (decayS * f0)), a = damping * 0.95, w = 2 * M_PI * k * f0 / sr;
    const double hl = (1 - a) / std::sqrt (1 - 2 * a * std::cos (w) + a * a);
    return -3.0 / (f0 * std::log10 (std::max (1e-9, fb * hl)));
}

// ---- pick position from the early harmonic levels: the comb 1 - z^-(pL) gives |2 sin (pi k p)|; fit p after removing a
// smooth spectral trend (linear in log k), and keep p = 0 unless the comb explains the levels clearly better
inline float estimatePick (const float* x, int n, float sr, double f0)
{
    const int N = 8192; if (n < N) return 0.0f;
    std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = x[i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    fft (b);
    std::vector<double> lk, la;
    for (int k = 1; k <= 24; ++k)
    {
        const int c = (int) std::lround (k * f0 * N / sr), wq = std::max (3, (int) (0.03 * c));     // +-3 %: stiff strings run sharp
        if (c + wq >= N / 2) break;
        double m = 0; for (int q = c - wq; q <= c + wq; ++q) m = std::max (m, std::abs (b[(size_t) q]));
        lk.push_back (std::log ((double) k)); la.push_back (std::log (m + 1e-9));
    }
    if (lk.size() < 8) return 0.0f;
    { double top = -1e9; for (double v : la) top = std::max (top, v); for (double& v : la) v = std::max (v, top - 4.6); }   // floor -40 dB
    auto resid = [&] (double p)
    {
        // y = la - log|sin(pi k p)| (floored), fit a + b log k, return the robust residual (Huber-like clamp at 1.5 nepers)
        std::vector<double> y (lk.size());
        for (size_t i = 0; i < lk.size(); ++i) y[i] = la[i] - (p > 0 ? std::log (std::max (0.01, std::abs (std::sin (M_PI * std::exp (lk[i]) * p)))) : 0.0);
        double sx = 0, sy = 0, sxx = 0, sxy = 0; const double m = (double) y.size();
        for (size_t i = 0; i < y.size(); ++i) { sx += lk[i]; sy += y[i]; sxx += lk[i] * lk[i]; sxy += lk[i] * y[i]; }
        const double bb = (m * sxy - sx * sy) / (m * sxx - sx * sx), aa = (sy - bb * sx) / m;
        double e = 0; for (size_t i = 0; i < y.size(); ++i) { const double r = std::min (1.5, std::abs (y[i] - aa - bb * lk[i])); e += r * r; }
        return e / m;
    };
    const double e0 = resid (0.0);
    double best = 1e9, bp = 0;
    for (int i = 0; i <= 480; ++i) { const double p = 0.02 + 0.48 * i / 480.0; const double e = resid (p); if (e < best) { best = e; bp = p; } }
    return best < 0.5 * e0 ? (float) bp : 0.0f;
}

inline Result match (const float* x, int n, float sr)
{
    Result res;
    float pk = 0; for (int i = 0; i < n; ++i) pk = std::max (pk, std::abs (x[i]));
    if (pk <= 1e-6f) return res;
    const int onset = detectOnset (x, n);
    const double f0 = estimateF0 (x, n, sr, onset);
    if (f0 < 30.0 || f0 > 2000.0) return res;
    const double midi = 69.0 + 12.0 * std::log2 (f0 / 440.0);
    res.note = std::clamp ((int) std::lround (midi), 0, 127); res.cents = (float) ((midi - res.note) * 100.0);
    // 1. decay + damping from the measured RT60 of the first 10 harmonics (no rendering: the loop's RT60 is analytic)
    res.harmonicsMeasured = measureRt60 (x + onset, n - onset, sr, f0, res.rt60Target);
    double bestRt = 1e18;
    if (res.harmonicsMeasured >= 2)
        for (int di = 0; di <= 240; ++di)
            for (int mi = 0; mi <= 100; ++mi)
            {
                const double dec = 0.05 * std::pow (600.0, di / 240.0), dmp = mi / 100.0;
                double e = 0; int c = 0;
                for (int k = 1; k <= 10; ++k) if (res.rt60Target[k - 1] > 0) { e += std::abs (std::log1p (res.rt60Target[k - 1]) - std::log1p (std::min (60.0, pluckRt60 (dec, dmp, f0, sr, k)))); ++c; }
                if (c && e / c < bestRt) { bestRt = e / c; res.decayS = (float) dec; res.damping = (float) dmp; }
            }
    res.rtErr = bestRt < 1e17 ? bestRt : 0;
    res.pick = estimatePick (x + onset, n - onset, sr, f0);
    // 1b. the real loop decays a little differently from the analytic model (interpolation, saturation): render the fit,
    // measure its RT60s, and correct the targets by the model's bias (3 rounds)
    const float rtSecs = std::min (4.0f, (float) (n - onset) / sr);
    auto renderPluck = [&] (const float* q, float seconds) -> std::vector<float>
    {
        Engine e; e.prepare (sr, 256); Patch p;
        const int id = p.add ("karplus", 0, 0)->id, out = p.add ("audio_out", 200, 0)->id; p.connect (id, 0, out, 0);
        Node* nd = p.find (id)->node.get();
        auto set = [&] (const char* nm, float v) { for (int i = 0; i < nd->numParams(); ++i) if (nd->spec.params[(size_t) i].name == nm) nd->setParam (i, v); };
        set ("Fine", res.cents); set ("Damping", q[0]); set ("Burst", q[1]); set ("Decay", q[2]); set ("Brightness", q[3]);
        set ("Pick Position", q[4]); set ("Strike", q[5]); set ("Exact Tuning", 1); set ("Level", 0.8f);
        e.rebuild (p);
        std::vector<float> l (256), r (256), z (256, 0.0f), y; float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        const int blocks = (int) ((seconds + 0.1f) * sr / 256);
        for (int b = 0; b < blocks; ++b) { MidiEv ev { 0, 0x90, (uint8_t) res.note, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), l.begin(), l.end()); }
        ++res.renders;
        return y;
    };
    if (res.harmonicsMeasured >= 2)
    {
        float corr[10]; for (int k = 0; k < 10; ++k) corr[k] = res.rt60Target[k];
        for (int round = 0; round < 3; ++round)
        {
            const float q[6] = { res.damping, 4.0f, res.decayS, 0.7f, res.pick, 1.0f };
            auto y = renderPluck (q, rtSecs);
            const int on = detectOnset (y.data(), (int) y.size());
            float got[10] {};
            measureRt60 (y.data() + on, (int) y.size() - on, sr, f0, got);
            for (int k = 0; k < 10; ++k)
                if (res.rt60Target[k] > 0 && got[k] > 0 && got[k] < 59.0f)
                    corr[k] *= (float) std::clamp (pluckRt60 (res.decayS, res.damping, f0, sr, k + 1) / got[k] * res.rt60Target[k] / corr[k] * corr[k] / res.rt60Target[k], 0.5, 2.0);
            double b2 = 1e18; float dBest = res.decayS, mBest = res.damping;
            for (int di = 0; di <= 240; ++di)
                for (int mi = 0; mi <= 100; ++mi)
                {
                    const double dec = 0.05 * std::pow (600.0, di / 240.0), dmp = mi / 100.0;
                    double e = 0; int c = 0;
                    for (int k = 1; k <= 10; ++k) if (corr[k - 1] > 0) { e += std::abs (std::log1p (corr[k - 1]) - std::log1p (std::min (60.0, pluckRt60 (dec, dmp, f0, sr, k)))); ++c; }
                    if (c && e / c < b2) { b2 = e / c; dBest = (float) dec; mBest = (float) dmp; }
                }
            res.decayS = dBest; res.damping = mBest;
        }
        // final check of the rendered RT60 against the target
        const float q[6] = { res.damping, 4.0f, res.decayS, 0.7f, res.pick, 1.0f };
        auto y = renderPluck (q, rtSecs); const int on = detectOnset (y.data(), (int) y.size());
        float got[10] {}; measureRt60 (y.data() + on, (int) y.size() - on, sr, f0, got);
        double e = 0; int c = 0;
        for (int k = 0; k < 10; ++k) { res.rt60Fit[k] = got[k]; if (res.rt60Target[k] > 0 && got[k] > 0) { e += std::abs (std::log1p (res.rt60Target[k]) - std::log1p (got[k])); ++c; } }
        res.rtErr = c ? e / c : 0;
    }
    // 2. excitation (burst, brightness, pick position, strike) by analysis-by-synthesis with the multi-scale spectral loss
    const float secs = std::min (1.0f, (float) (n - onset) / sr);
    const int len = (int) (secs * sr);
    const auto target = mssFeatures (x + onset, len);
    auto render = [&] (const float* q) -> double      // q: damping, burst, decay, brightness, pick, strike
    {
        Engine e; e.prepare (sr, 256); Patch p;
        const int id = p.add ("karplus", 0, 0)->id, out = p.add ("audio_out", 200, 0)->id; p.connect (id, 0, out, 0);
        Node* nd = p.find (id)->node.get();
        auto set = [&] (const char* nm, float v) { for (int i = 0; i < nd->numParams(); ++i) if (nd->spec.params[(size_t) i].name == nm) nd->setParam (i, v); };
        set ("Fine", res.cents); set ("Damping", q[0]); set ("Burst", q[1]); set ("Decay", q[2]); set ("Brightness", q[3]);
        set ("Pick Position", q[4]); set ("Strike", q[5]); set ("Exact Tuning", 1); set ("Level", 0.8f);
        e.rebuild (p);
        std::vector<float> l (256), r (256), z (256, 0.0f), y; float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        const int blocks = (int) ((secs + 0.1f) * sr / 256);
        for (int b = 0; b < blocks; ++b) { MidiEv ev { 0, 0x90, (uint8_t) res.note, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), l.begin(), l.end()); }
        ++res.renders;
        const int on = detectOnset (y.data(), (int) y.size());
        // level-independent: scale the candidate to the target's RMS
        double et = 0, ey = 0; for (int i = 0; i < len && onset + i < n; ++i) et += (double) x[onset + i] * x[onset + i];
        for (int i = 0; i < len && on + i < (int) y.size(); ++i) ey += (double) y[(size_t) (on + i)] * y[(size_t) (on + i)];
        const float g = ey > 0 ? (float) std::sqrt (et / ey) : 1.0f;
        std::vector<float> yy ((size_t) len, 0.0f); for (int i = 0; i < len && on + i < (int) y.size(); ++i) yy[(size_t) i] = y[(size_t) (on + i)] * g;
        return mssLoss (mssFeatures (yy.data(), len), target);
    };
    float best[6] = { res.damping, 4.0f, res.decayS, 0.7f, res.pick, 1.0f };
    double bl = render (best); res.lossStart = bl;
    for (float burst : { 1.0f, 4.0f, 12.0f })
        for (float strk : { 1.0f, 0.6f, 0.3f })
            for (float br : { 0.3f, 1.0f })
            {
                float c[6] = { best[0], burst, best[2], br, best[4], strk };
                const double l = render (c);
                if (l < bl) { bl = l; std::copy (c, c + 6, best); }
            }
    // coordinate refinement of all six (decay / damping only nudged: the RT60 stage set them)
    float step[6] = { 0.02f, 0.6f, 0.08f, 0.15f, 0.01f, 0.15f };     // decay / damping / pick: fine nudges only
    const float lo[6] = { 0, 0.1f, 0.05f, 0, 0, 0 }, hi[6] = { 1, 50, 30, 1, 0.5f, 1 };
    for (int round = 0; round < 4; ++round)
    {
        for (int k = 0; k < 6; ++k)
            for (int sgn : { -1, 1 })
            {
                float c[6]; std::copy (best, best + 6, c);
                if (k == 1 || k == 2) c[k] *= std::exp2 (sgn * step[k]); else c[k] += sgn * step[k];
                c[k] = std::clamp (c[k], lo[k], hi[k]);
                const double l = render (c);
                if (l < bl) { bl = l; std::copy (c, c + 6, best); }
            }
        for (float& s : step) s *= 0.5f;
    }
    res.damping = best[0]; res.burstMs = best[1]; res.decayS = best[2]; res.brightness = best[3]; res.pick = best[4]; res.strike = best[5];
    res.loss = bl; res.ok = true;
    return res;
}
} // namespace pluckmatch
} // namespace sg
