// =============================================================================
//  Open Grid - SGBeatNet (v29.8): neural beat + downbeat tracking
//
//  1. Features: 100 frames/s, log-filtered magnitude spectrum (6 bands/octave, 30 Hz .. 16 kHz) of a 46 ms Hann
//     window plus its positive difference (spectral flux per band), normalised with the training statistics.
//  2. Network: a non-causal dilated temporal convolutional network (TCN; Davies & Boeck 2019, the family behind
//     madmom / Beat This!) - 1x1 input projection, residual blocks (kernel 3, dilation 1..512 frames: 10 s receptive
//     field), two sigmoid outputs per frame: P(beat), P(downbeat). Trained offline on generated music with exact labels
//     (Tools/beatnet/), weights in SGBeatNetWeights.inc.
//  3. Decoding: a bar-pointer hidden Markov model (Whiteley 2006, Krebs, Boeck & Widmer 2015): state = (tempo, position
//     in the bar); tempo may change at every bar line; run for 3 and 4 beats per bar, the likelier meter wins (Viterbi).
//     Follows tempo changes, finds downbeats.
//  4. Sample accuracy: each beat is refined to a sub-frame position on the activation, then snapped to the nearest
//     sample-accurate onset (SGStretch's waveform refinement) when one lies within 25 ms.
//  Offline only (analysis thread), never on the audio thread. No dependencies.
// =============================================================================
#pragma once
#include <vector>
#include <complex>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <limits>

namespace sg
{
namespace beatnet
{
constexpr double kFps = 100.0;
constexpr int kBandsPerOct = 6;
constexpr double kFLo = 30.0, kFHi = 16000.0;
inline int numBands() { return (int) std::floor (kBandsPerOct * std::log2 (kFHi / kFLo)) + 1; }
inline int numFeatures() { return 2 * numBands(); }

// ---- small radix-2 FFT (in place)
inline void fft (std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * 3.14159265358979323846 / (double) len;
        const std::complex<double> wl (std::cos (ang), std::sin (ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) { const auto u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; }
        }
    }
}

// the networks were trained at 44.1 kHz: other rates are resampled first (features must not depend on the rate).
// Above 44.1 kHz an 8th-order Butterworth low-pass at 19 kHz (4 biquads) prevents aliasing; cubic interpolation.
inline std::vector<float> to44k (const float* x, int len, double sr)
{
    std::vector<float> src (x, x + len);
    if (sr > 44100.0 * 1.0001)
    {
        const double fc = 19000.0, w0 = 2.0 * 3.14159265358979323846 * fc / sr, cw = std::cos (w0), sw = std::sin (w0);
        for (double Q : { 0.50979558, 0.60134489, 0.89997622, 2.5629154 })
        {
            const double al = sw / (2 * Q), a0 = 1 + al;
            const double b0 = (1 - cw) / 2 / a0, b1 = (1 - cw) / a0, b2 = b0, a1 = -2 * cw / a0, a2 = (1 - al) / a0;
            double z1 = 0, z2 = 0;
            for (auto& v : src) { const double y = b0 * v + z1; z1 = b1 * v - a1 * y + z2; z2 = b2 * v - a2 * y; v = (float) y; }
        }
    }
    const double step = sr / 44100.0;
    const int n = (int) std::floor ((len - 1) / step);
    std::vector<float> out ((size_t) std::max (0, n));
    for (int i = 0; i < n; ++i)
    {
        const double p = i * step; const int k = (int) p; const float f = (float) (p - k);
        const float y0 = src[(size_t) std::max (0, k - 1)], y1 = src[(size_t) k], y2 = src[(size_t) std::min (len - 1, k + 1)], y3 = src[(size_t) std::min (len - 1, k + 2)];
        out[(size_t) i] = y1 + 0.5f * f * (y2 - y0 + f * (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3 + f * (3.0f * (y1 - y2) + y3 - y0)));
    }
    return out;
}

// frames x numBands linear band magnitudes (sum of |X| per band, 46 ms Hann, 100 fps)
inline std::vector<float> bandMags (const float* monoIn, int lenIn, double srIn, int& frames)
{
    std::vector<float> rs;
    const float* mono = monoIn; int len = lenIn; double sr = srIn;
    if (std::abs (srIn - 44100.0) > 0.5) { rs = to44k (monoIn, lenIn, srIn); mono = rs.data(); len = (int) rs.size(); sr = 44100.0; }
    const int B = numBands();
    size_t N = 1; while ((double) N < 2048.0 * sr / 44100.0) N <<= 1;
    frames = std::max (0, (int) std::floor (len / sr * kFps));
    std::vector<float> out ((size_t) frames * (size_t) B, 0.0f);
    std::vector<double> win (N);
    for (size_t i = 0; i < N; ++i) win[i] = 0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * ((double) i + 0.5) / (double) N);
    std::vector<int> bandOf (N / 2, -1);
    for (size_t b = 1; b < N / 2; ++b)
    {
        const double f = (double) b * sr / (double) N;
        if (f >= kFLo && f < std::min (kFHi, 0.5 * sr)) bandOf[b] = std::min (B - 1, (int) std::floor (kBandsPerOct * std::log2 (f / kFLo)));
    }
    std::vector<std::complex<double>> buf (N);
    for (int k = 0; k < frames; ++k)
    {
        const long c = std::lround ((double) k * sr / kFps);
        for (size_t i = 0; i < N; ++i)
        {
            const long n = c - (long) N / 2 + (long) i;
            buf[i] = std::complex<double> (n >= 0 && n < len ? mono[n] * win[i] : 0.0, 0.0);
        }
        fft (buf);
        float* row = out.data() + (size_t) k * (size_t) B;
        for (size_t b = 1; b < N / 2; ++b) if (bandOf[b] >= 0) row[bandOf[b]] += (float) std::abs (buf[b]);
        for (int q = 1; q < B; ++q) if (row[q] == 0.0f) row[q] = row[q - 1];     // empty low bands
        for (int q = 0; q < B; ++q) row[q] /= (float) N;
    }
    return out;
}

// frames x numFeatures (row major), un-normalised: log band magnitude + its positive difference
inline std::vector<float> features (const float* mono, int len, double sr, int& frames)
{
    const int B = numBands(), D = 2 * B;
    const auto m = bandMags (mono, len, sr, frames);
    std::vector<float> out ((size_t) frames * (size_t) D, 0.0f);
    for (int k = 0; k < frames; ++k)
        for (int q = 0; q < B; ++q)
        {
            const float v = (float) std::log1p (100.0 * m[(size_t) k * B + q]);
            out[(size_t) k * D + q] = v;
            out[(size_t) k * D + B + q] = std::max (0.0f, v - (k > 0 ? out[(size_t) (k - 1) * D + q] : 0.0f));
        }
    return out;
}

#ifndef SG_BEATNET_FEATURES_ONLY
// ---- network (weights from SGBeatNetWeights.inc; the arrays are defined there)
namespace w
{
#include "SGBeatNetWeights.inc"
}

inline float elu (float x) { return x > 0.0f ? x : std::expm1 (x); }

// generic dilated TCN (the layout written by Tools/beatnet/train.py): returns frames x O sigmoid outputs
struct Tcn { int D, C, L, O; const int* dil; const float *mu, *isd, *wIn, *bIn, *wDil, *bDil, *wRes, *bRes, *wOut, *bOut; };
inline std::vector<float> tcnForward (const Tcn& n, const std::vector<float>& feat, int T)
{
    const int D = n.D, C = n.C;
    std::vector<float> out;
    if (T <= 0 || D != numFeatures()) return out;
    std::vector<float> x ((size_t) C * T), h ((size_t) C * T);
    std::vector<float> fn ((size_t) D);
    for (int t = 0; t < T; ++t)
    {
        const float* f = feat.data() + (size_t) t * D;
        for (int d = 0; d < D; ++d) fn[(size_t) d] = (f[d] - n.mu[d]) * n.isd[d];
        for (int c = 0; c < C; ++c)
        {
            float s = n.bIn[c];
            const float* wr = n.wIn + (size_t) c * D;
            for (int d = 0; d < D; ++d) s += wr[d] * fn[(size_t) d];
            x[(size_t) c * T + t] = elu (s);
        }
    }
    for (int l = 0; l < n.L; ++l)
    {
        const int dl = n.dil[l];
        const float* Wd = n.wDil + (size_t) l * C * C * 3;
        const float* bd = n.bDil + (size_t) l * C;
        const float* Wr = n.wRes + (size_t) l * C * C;
        const float* br = n.bRes + (size_t) l * C;
        for (int co = 0; co < C; ++co)
        {
            float* hr = h.data() + (size_t) co * T;
            for (int t = 0; t < T; ++t) hr[t] = bd[co];
            for (int ci = 0; ci < C; ++ci)
            {
                const float* xr = x.data() + (size_t) ci * T;
                const float* wk = Wd + ((size_t) co * C + ci) * 3;
                for (int k = 0; k < 3; ++k)
                {
                    const int sh = (k - 1) * dl; const float wv = wk[k];
                    const int t0 = std::max (0, -sh), t1 = std::min (T, T - sh);
                    for (int t = t0; t < t1; ++t) hr[t] += wv * xr[t + sh];
                }
            }
            for (int t = 0; t < T; ++t) hr[t] = elu (hr[t]);
        }
        for (int co = 0; co < C; ++co)
        {
            float* xr = x.data() + (size_t) co * T;
            for (int t = 0; t < T; ++t) xr[t] += br[co];
            for (int ci = 0; ci < C; ++ci) { const float wv = Wr[co * C + ci]; const float* hr = h.data() + (size_t) ci * T; for (int t = 0; t < T; ++t) xr[t] += wv * hr[t]; }
        }
    }
    out.assign ((size_t) T * n.O, 0.0f);
    for (int o = 0; o < n.O; ++o)
    {
        std::vector<float> acc ((size_t) T, n.bOut[o]);
        for (int c = 0; c < C; ++c) { const float wv = n.wOut[o * C + c]; const float* xr = x.data() + (size_t) c * T; for (int t = 0; t < T; ++t) acc[(size_t) t] += wv * xr[t]; }
        for (int t = 0; t < T; ++t) out[(size_t) t * n.O + o] = 1.0f / (1.0f + std::exp (-acc[(size_t) t]));
    }
    return out;
}

namespace sepw
{
#include "SGSepNetWeights.inc"
}
inline Tcn beatNet() { return { w::kD, w::kC, w::kL, w::kO, w::dil, w::mu, w::isd, w::wIn, w::bIn, w::wDil, w::bDil, w::wRes, w::bRes, w::wOut, w::bOut }; }
inline Tcn sepNet() { return { sepw::kD, sepw::kC, sepw::kL, sepw::kO, sepw::dil, sepw::mu, sepw::isd, sepw::wIn, sepw::bIn, sepw::wDil, sepw::bDil, sepw::wRes, sepw::bRes, sepw::wOut, sepw::bOut }; }

// returns P(beat), P(downbeat) per frame
inline void activations (const std::vector<float>& feat, int frames, std::vector<float>& pb, std::vector<float>& pd)
{
    const auto o = tcnForward (beatNet(), feat, frames);
    pb.assign ((size_t) frames, 0.0f); pd.assign ((size_t) frames, 0.0f);
    if (o.empty()) return;
    for (int t = 0; t < frames; ++t) { pb[(size_t) t] = o[(size_t) t * 2]; pd[(size_t) t] = o[(size_t) t * 2 + 1]; }
}

// v29.9 percussive / tonal separation: frames (100 fps) x numBands() percussive share 0..1 of the magnitude
// energy (optional): frames x numBands() log band magnitudes, to weight the mask where something sounds
inline std::vector<float> percussiveMask (const float* mono, int len, double sr, int& frames, std::vector<float>* energy = nullptr)
{
    const auto feat = features (mono, len, sr, frames);
    if (energy != nullptr)
    {
        const int B = numBands(), D = numFeatures();
        energy->assign ((size_t) frames * B, 0.0f);
        for (int t = 0; t < frames; ++t) for (int q = 0; q < B; ++q) (*energy)[(size_t) t * B + q] = feat[(size_t) t * D + q];
    }
    return tcnForward (sepNet(), feat, frames);
}

// ---- bar-pointer HMM (Viterbi)
struct Decoded
{
    std::vector<double> beats;        // frames (fractional)
    std::vector<int> beatInBar;       // 1 = downbeat
    int beatsPerBar = 4;
    double logProb = -1e300;
};

inline Decoded decode (const std::vector<float>& pb, const std::vector<float>& pd, int M, double minBpm = 55.0, double maxBpm = 215.0)
{
    Decoded out; out.beatsPerBar = M;
    const int T = (int) pb.size();
    if (T < 8) return out;
    // tempo states: beat intervals (frames), log spaced, at most 60
    std::vector<int> tau;
    {
        const int lo = (int) std::floor (60.0 * kFps / maxBpm), hi = (int) std::ceil (60.0 * kFps / minBpm);
        const int n = std::min (hi - lo + 1, 60);
        for (int i = 0; i < n; ++i)
        {
            const int v = (int) std::lround (std::exp (std::log ((double) lo) + (std::log ((double) hi) - std::log ((double) lo)) * i / std::max (1, n - 1)));
            if (tau.empty() || v != tau.back()) tau.push_back (v);
        }
    }
    const int NT = (int) tau.size();
    std::vector<int> len (NT), off (NT + 1, 0);
    for (int i = 0; i < NT; ++i) { len[(size_t) i] = M * tau[(size_t) i]; off[(size_t) i + 1] = off[(size_t) i] + len[(size_t) i]; }
    const int S = off[(size_t) NT];
    // tempo transition at the bar line: exp (-lambda |tau_j / tau_i - 1|)
    const double lambda = 100.0;
    std::vector<double> logTr ((size_t) NT * NT);
    for (int i = 0; i < NT; ++i)
    {
        double z = 0; for (int j = 0; j < NT; ++j) z += std::exp (-lambda * std::abs ((double) tau[(size_t) j] / tau[(size_t) i] - 1.0));
        for (int j = 0; j < NT; ++j) logTr[(size_t) i * NT + j] = -lambda * std::abs ((double) tau[(size_t) j] / tau[(size_t) i] - 1.0) - std::log (z);
    }
    // observation: the first 1/16 of each beat is the beat region
    constexpr double regionDiv = 16.0;
    std::vector<double> v ((size_t) S, -std::log ((double) S)), nv ((size_t) S);
    std::vector<int16_t> bp ((size_t) T * NT, -1);   // previous tempo at each bar start
    auto obsLog = [&] (int t, int i, int p, double lb, double ld, double ln)
    {
        const int tt = tau[(size_t) i];
        const int beat = p / tt, ph = p - beat * tt;
        if (ph < std::max (1.0, tt / regionDiv)) return beat == 0 ? ld : lb;
        (void) t; return ln;
    };
    for (int t = 0; t < T; ++t)
    {
        const double b = std::clamp ((double) pb[(size_t) t], 1e-6, 1.0 - 1e-6), d = std::clamp ((double) pd[(size_t) t], 1e-6, 1.0 - 1e-6);
        const double ld = std::log (std::max (1e-6, d)), lb = std::log (std::max (1e-6, b - d * 0.5) ), ln = std::log ((1.0 - b) / (regionDiv - 1.0));
        if (t > 0)
        {
            for (int i = 0; i < NT; ++i)
            {
                // shift positions by one
                for (int p = len[(size_t) i] - 1; p >= 1; --p) nv[(size_t) (off[(size_t) i] + p)] = v[(size_t) (off[(size_t) i] + p - 1)];
                // bar start: from any tempo's last position
                double best = -1e300; int arg = 0;
                for (int j = 0; j < NT; ++j)
                {
                    const double c = v[(size_t) (off[(size_t) j] + len[(size_t) j] - 1)] + logTr[(size_t) j * NT + i];
                    if (c > best) { best = c; arg = j; }
                }
                nv[(size_t) off[(size_t) i]] = best;
                bp[(size_t) t * NT + i] = (int16_t) arg;
            }
            std::swap (v, nv);
        }
        for (int i = 0; i < NT; ++i)
            for (int p = 0; p < len[(size_t) i]; ++p) v[(size_t) (off[(size_t) i] + p)] += obsLog (t, i, p, lb, ld, ln);
    }
    // backtrack
    int bi = 0, bpp = 0; double best = -1e300;
    for (int i = 0; i < NT; ++i) for (int p = 0; p < len[(size_t) i]; ++p) if (v[(size_t) (off[(size_t) i] + p)] > best) { best = v[(size_t) (off[(size_t) i] + p)]; bi = i; bpp = p; }
    out.logProb = best;
    std::vector<std::pair<int, int>> path ((size_t) T);
    int i = bi, p = bpp;
    for (int t = T - 1; t >= 0; --t)
    {
        path[(size_t) t] = { i, p };
        if (t == 0) break;
        if (p > 0) --p;
        else { const int j = bp[(size_t) t * NT + i]; i = j; p = len[(size_t) j] - 1; }
    }
    for (int t = 0; t < T; ++t)
    {
        const auto [ti, pp] = path[(size_t) t];
        const int tt = tau[(size_t) ti];
        if (pp % tt == 0) { out.beats.push_back ((double) t); out.beatInBar.push_back (pp / tt + 1); }
    }
    return out;
}

// ---- the whole thing
struct Result
{
    std::vector<double> beats;        // samples (fractional)
    std::vector<int> beatInBar;       // 1 = downbeat
    int beatsPerBar = 4;
    double meanActivation = 0;        // mean P(beat) at the beats (confidence)
    bool ok = false;
    std::vector<float> pb, pd;        // the activations, kFps per second
};

// onsets: sample-accurate onset positions (ascending) for the final snap (may be empty)
// how well a decoded beat sequence explains the activation: precision = mean peak activation near the decoded beats,
// recall = share of the activation's peak mass (local maxima >= 0.2) that has a decoded beat within 2 frames
inline double explainScore (const std::vector<float>& pb, const Decoded& d)
{
    const int F = (int) pb.size();
    if (d.beats.size() < 3) return 0.0;
    std::vector<uint8_t> near ((size_t) F, uint8_t{0});
    double P = 0;
    for (double b : d.beats)
    {
        const int c = (int) b; float m = 0;
        for (int j = std::max (0, c - 2); j <= std::min (F - 1, c + 2); ++j) { m = std::max (m, pb[(size_t) j]); near[(size_t) j] = 1; }
        P += m;
    }
    P /= (double) d.beats.size();
    double tot = 0, hit = 0;
    for (int t = 2; t + 2 < F; ++t)
    {
        const float v = pb[(size_t) t];
        if (v < 0.2f || v < pb[(size_t) t - 1] || v < pb[(size_t) t + 1] || v < pb[(size_t) t - 2] || v < pb[(size_t) t + 2]) continue;
        tot += v; if (near[(size_t) t]) hit += v;
    }
    const double R = tot > 0 ? hit / tot : 0.0;
    return P + R > 0 ? 2 * P * R / (P + R) : 0.0;
}

inline double medianBpm (const Decoded& d)
{
    std::vector<double> iv; for (size_t i = 1; i < d.beats.size(); ++i) iv.push_back (d.beats[i] - d.beats[i - 1]);
    if (iv.empty()) return 0.0;
    std::nth_element (iv.begin(), iv.begin() + (long) iv.size() / 2, iv.end());
    return 60.0 * kFps / std::max (1.0, iv[iv.size() / 2]);
}

inline double kHybridMargin = 0.15;
// hintBpm: another tracker's tempo (0 = none), tried as one more metrical-level candidate
inline Result track (const float* mono, int len, double sr, const std::vector<double>& onsets, double hintBpm = 0.0)
{
    Result r;
    if (len < (int) (2.0 * sr)) return r;
    int F = 0;
    const auto feat = features (mono, len, sr, F);
    std::vector<float> pb, pd;
    activations (feat, F, pb, pd);
    r.pb = pb; r.pd = pd;
    auto decodeBoth = [&] (double lo, double hi)
    {
        Decoded best;
        for (int M : { 3, 4 })
        {
            auto d = decode (pb, pd, M, lo, hi);
            if (M == 4) d.logProb += 2.0;          // a small prior for 4/4 (by far the most common meter in loops)
            if (d.logProb > best.logProb) best = std::move (d);
        }
        return best;
    };
    Decoded best = decodeBoth (55.0, 215.0);
    if (best.beats.size() < 3) return r;
    // metrical level: the HMM's likelihood alone often prefers half time or a 3:2 relative (every other beat is a weaker
    // activation, or a dotted grid fits a swung pattern). Re-decode around the related tempi and keep what explains the
    // activation peaks best (an explicitly different level must win by a clear margin).
    {
        const double b0 = medianBpm (best);
        double bestScore = explainScore (pb, best);
        std::vector<double> cands = { b0 * 2.0, b0 * 0.5, b0 * 1.5, b0 * 2.0 / 3.0 };
        for (double c : cands)
        {
            if (c < 55.0 || c > 215.0) continue;
            auto d = decodeBoth (c * 0.92, c * 1.08);
            const double sc = explainScore (pb, d);
            if (sc > bestScore + 0.03) { bestScore = sc; best = std::move (d); }
        }
        // hybrid: the DSP tracker (loop-length prior, strong / weak beat alternation) decides the metrical level when its
        // tempo is a 2:1 or 3:2 relative of ours - unless its grid explains the activation much worse
        const double b1 = medianBpm (best);
        if (hintBpm >= 55.0 && hintBpm <= 215.0 && b1 > 0)
        {
            const double q = hintBpm / b1;
            bool related = false;
            for (double m : { 2.0, 0.5, 1.5, 2.0 / 3.0, 3.0, 1.0 / 3.0 }) related = related || std::abs (q / m - 1.0) < 0.04;
            if (related)
            {
                auto d = decodeBoth (hintBpm * 0.95, hintBpm * 1.05);
                if (d.beats.size() >= 3 && explainScore (pb, d) >= bestScore - kHybridMargin) best = std::move (d);
            }
        }
    }
    double act = 0;
    for (size_t k = 0; k < best.beats.size(); ++k)
    {
        // sub-frame: the activation peak within +-3 frames, parabolic
        const int c = (int) best.beats[k];
        int m = c;
        for (int j = std::max (0, c - 3); j <= std::min (F - 1, c + 3); ++j) if (pb[(size_t) j] > pb[(size_t) m]) m = j;
        double fr = m;
        if (m > 0 && m + 1 < F)
        {
            const double a0 = pb[(size_t) m - 1], a1 = pb[(size_t) m], a2 = pb[(size_t) m + 1], den = a0 - 2 * a1 + a2;
            if (std::abs (den) > 1e-9) fr = m + std::clamp (0.5 * (a0 - a2) / den, -0.5, 0.5);
        }
        act += pb[(size_t) m];
        double s = fr / kFps * sr;
        // sample-accurate onset within 25 ms
        if (! onsets.empty())
        {
            const auto it = std::lower_bound (onsets.begin(), onsets.end(), s);
            double bestD = 0.025 * sr, snap = s;
            if (it != onsets.end() && std::abs (*it - s) < bestD) { bestD = std::abs (*it - s); snap = *it; }
            if (it != onsets.begin() && std::abs (*(it - 1) - s) < bestD) { snap = *(it - 1); }
            s = snap;
        }
        r.beats.push_back (std::max (0.0, s));
        r.beatInBar.push_back (best.beatInBar[k]);
    }
    r.meanActivation = act / (double) best.beats.size();
    r.beatsPerBar = best.beatsPerBar;
    r.ok = true;
    return r;
}

#endif // SG_BEATNET_FEATURES_ONLY
} // namespace beatnet
} // namespace sg
