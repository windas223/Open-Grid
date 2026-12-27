// =============================================================================
//  Open Grid - key and pitch detection (global key + one estimate per transient segment)
//
//  Method (offline, runs on the analysis thread, never on the audio thread):
//   1. Spectral peaks: Hann-windowed FFT frames (~170 ms at 48 kHz, 50 % overlap), local maxima above
//      -70 dB of the frame peak, frequency refined by parabolic interpolation of the log magnitude.
//   2. Tuning: the circular mean of every peak's deviation from 12-TET (A = 440 Hz), weighted by its
//      magnitude - so a sample tuned to 432 Hz or 446 Hz still maps onto the right pitch classes.
//   3. HPCP (harmonic pitch class profile, Gomez 2006): 36 bins (1/3 semitone), every peak spreads a cos^2
//      window of 4/3 semitone, and also adds to the pitch classes of its possible fundamentals f/2, f/3, f/4
//      (weights 0.6^(h-1)) so harmonics vote for their root. Peaks 80 Hz .. 5 kHz (the bass note: 30 .. 260 Hz).
//   4. Key: correlation of the folded 12-bin profile with 24 rotated major / minor key profiles (a blend of
//      Temperley's corpus profiles and the EDMA electronic-music profiles - robust for pop, EDM and loops).
//      Confidence = (best - second best) / best correlation gap, 0..1.
//   5. Per transient: the same for the segment from each attack to the next one (at least 60 ms, at most
//      1 s, skipping the first 8 ms of the attack noise): the strongest pitch class (the "note" of the hit)
//      and the key that segment implies. Silent or noisy segments get -1.
// =============================================================================
#pragma once
#include "SGCore.h"
#include <vector>
#include <array>
#include <cmath>
#include <complex>
#include <algorithm>
#include <string>

namespace sg::keydetect
{
struct Result
{
    int key = -1;                 // 0..11 major C..B, 12..23 minor C..B, -1 unknown
    float confidence = 0.0f;      // 0..1
    float tuningCents = 0.0f;     // deviation of the material from A = 440 Hz (-50..50)
    std::vector<int8_t> segKey;   // per onset: key 0..23 or -1
    std::vector<int8_t> segNote;  // per onset: strongest pitch class 0..11 or -1
    std::vector<float> segConf;   // per onset: 0..1
};

inline const char* pitchName (int pc)
{
    static const char* n[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return pc >= 0 && pc < 12 ? n[pc] : "-";
}
inline std::string keyName (int key)
{
    if (key < 0 || key > 23) return "-";
    return std::string (pitchName (key % 12)) + (key < 12 ? " maj" : " min");
}

namespace detail
{
    // profiles (C major / C minor), Temperley 2005 and EDMA (Faraldo 2016), blended 50/50
    inline const std::array<float, 12>& majorProfile()
    {
        static const std::array<float, 12> p = []
        {
            const float t[12] { 5.0f, 2.0f, 3.5f, 2.0f, 4.5f, 4.0f, 2.0f, 4.5f, 2.0f, 3.5f, 1.5f, 4.0f };
            const float e[12] { 7.0f, 2.0f, 3.7f, 2.2f, 4.5f, 4.1f, 2.5f, 5.2f, 2.2f, 3.7f, 2.2f, 3.4f };
            std::array<float, 12> r {};
            for (int i = 0; i < 12; ++i) r[(size_t) i] = 0.5f * t[i] / 5.0f + 0.5f * e[i] / 7.0f;
            return r;
        }();
        return p;
    }
    inline const std::array<float, 12>& minorProfile()
    {
        static const std::array<float, 12> p = []
        {
            const float t[12] { 5.0f, 2.0f, 3.5f, 4.5f, 2.0f, 4.0f, 2.0f, 4.5f, 3.5f, 2.0f, 1.5f, 4.0f };
            const float e[12] { 7.0f, 2.2f, 3.6f, 5.3f, 2.4f, 4.2f, 2.3f, 5.0f, 4.0f, 2.3f, 3.6f, 2.5f };
            std::array<float, 12> r {};
            for (int i = 0; i < 12; ++i) r[(size_t) i] = 0.5f * t[i] / 5.0f + 0.5f * e[i] / 7.0f;
            return r;
        }();
        return p;
    }

    inline float correlate (const std::array<float, 12>& x, const std::array<float, 12>& prof, int shift)
    {
        float mx = 0, mp = 0;
        for (int i = 0; i < 12; ++i) { mx += x[(size_t) i]; mp += prof[(size_t) i]; }
        mx /= 12.0f; mp /= 12.0f;
        float num = 0, dx = 0, dp = 0;
        for (int i = 0; i < 12; ++i)
        {
            const float a = x[(size_t) ((i + shift) % 12)] - mx, b = prof[(size_t) i] - mp;
            num += a * b; dx += a * a; dp += b * b;
        }
        return dx > 1e-12f && dp > 1e-12f ? num / std::sqrt (dx * dp) : 0.0f;
    }

    // key from a 12-bin profile: (key, confidence). tonic (optional): bass evidence per pitch class, 0..1 - a key
    // whose tonic is in the bass gains a little (separates relative keys such as E minor / G major)
    inline std::pair<int, float> keyOf (const std::array<float, 12>& pcp, const std::array<float, 12>* tonic = nullptr)
    {
        float best = -2.0f, second = -2.0f; int bk = -1;
        for (int k = 0; k < 24; ++k)
        {
            const float c = correlate (pcp, k < 12 ? majorProfile() : minorProfile(), k % 12) + (tonic != nullptr ? 0.35f * (*tonic)[(size_t) (k % 12)] : 0.0f);
            if (c > best) { second = best; best = c; bk = k; }
            else if (c > second) second = c;
        }
        if (bk < 0 || best <= 0.05f) return { -1, 0.0f };
        const float conf = std::clamp ((best - second) * 6.0f + (best - 0.5f) * 0.6f, 0.0f, 1.0f);
        return { bk, conf };
    }

    struct Peak { float hz, mag; };

    // spectral peaks of one frame (Hann window), parabolic interpolation on the log magnitude
    inline void framePeaks (const float* x, int n, float sr, FFT& fft, std::vector<std::complex<float>>& buf,
                            const std::vector<float>& win, std::vector<Peak>& out)
    {
        const int N = fft.size();
        std::fill (buf.begin(), buf.end(), std::complex<float> (0.0f, 0.0f));
        for (int i = 0; i < std::min (n, N); ++i) buf[(size_t) i] = { x[i] * win[(size_t) i], 0.0f };
        fft.perform (buf.data(), false);
        const int kMin = std::max (2, (int) (30.0f * N / sr)), kMax = std::min (N / 2 - 2, (int) (5000.0f * N / sr));
        float peak = 1e-12f;
        for (int k = kMin; k <= kMax; ++k) peak = std::max (peak, std::abs (buf[(size_t) k]));
        const float floorMag = peak * 3.16e-4f;                     // -70 dB
        for (int k = kMin; k <= kMax; ++k)
        {
            const float m0 = std::abs (buf[(size_t) k - 1]), m1 = std::abs (buf[(size_t) k]), m2 = std::abs (buf[(size_t) k + 1]);
            if (m1 < floorMag || m1 <= m0 || m1 < m2) continue;
            const float a = std::log (m0 + 1e-12f), b = std::log (m1 + 1e-12f), c = std::log (m2 + 1e-12f);
            const float den = a - 2.0f * b + c;
            const float d = std::abs (den) > 1e-9f ? std::clamp (0.5f * (a - c) / den, -0.5f, 0.5f) : 0.0f;
            out.push_back ({ ((float) k + d) * sr / (float) N, std::exp (b - 0.25f * (a - c) * d) });
        }
    }

    // 36-bin HPCP (harmonic summation) of a set of peaks, folded to 12 bins
    inline std::array<float, 12> hpcp (const std::vector<Peak>& peaks, float tuningCents)
    {
        std::array<float, 36> h {};
        const float ref = 440.0f * std::exp2 (tuningCents / 1200.0f);
        for (const auto& p : peaks)
            for (int harm = 1; harm <= 4 && p.hz >= 80.0f; ++harm)
            {
                const float f = p.hz / (float) harm;
                if (f < 55.0f) break;
                const float w = std::pow (0.6f, (float) (harm - 1)) * p.mag * p.mag;      // energy
                const float semis = 12.0f * std::log2 (f / ref) + 9.0f;                    // 0 = C
                const float pos = std::fmod (std::fmod (semis * 3.0f, 36.0f) + 36.0f, 36.0f);
                for (int b = 0; b < 36; ++b)
                {
                    float d = std::abs ((float) b - pos); d = std::min (d, 36.0f - d);
                    if (d < 2.0f) { const float c = std::cos (d / 2.0f * 1.5707963f); h[(size_t) b] += w * c * c; }   // 4/3 semitone window
                }
            }
        std::array<float, 12> f {};
        for (int b = 0; b < 36; ++b) f[(size_t) (((b + 1) / 3) % 12)] += h[(size_t) b];
        float mx = 0; for (float v : f) mx = std::max (mx, v);
        if (mx > 0) for (auto& v : f) v /= mx;
        return f;
    }
}

namespace detail
{
    // bass note per frame: the lowest clear peak (at least 25 % of the frame's loudest, below 260 Hz); its pitch
    // class gets the frame's vote. Normalised to 0..1.
    inline std::array<float, 12> bassProfile (const std::vector<const std::vector<Peak>*>& frames, float tuningCents)
    {
        std::array<float, 12> b {};
        const float ref = 440.0f * std::exp2 (tuningCents / 1200.0f);
        for (auto* fr : frames)
        {
            float mx = 0; for (auto& p : *fr) mx = std::max (mx, p.mag);
            const Peak* low = nullptr;
            for (auto& p : *fr) if (p.hz > 30.0f && p.hz < 260.0f && p.mag >= 0.25f * mx && (low == nullptr || p.hz < low->hz)) low = &p;
            if (low == nullptr) continue;
            const int pc = ((int) std::lround (12.0f * std::log2 (low->hz / ref) + 9.0f) % 12 + 12) % 12;
            b[(size_t) pc] += 1.0f;
        }
        float m = 0; for (float v : b) m = std::max (m, v);
        if (m > 0) for (auto& v : b) v /= m;
        return b;
    }
}

// mono: the whole sample (at sr); onsets: attack positions in samples (ascending)
inline Result analyse (const float* mono, int len, float sr, const std::vector<double>& onsets)
{
    using namespace detail;
    Result r;
    if (mono == nullptr || len < (int) (0.1f * sr) || sr <= 0.0f) return r;
    int N = 1; while (N < (int) (0.17f * sr)) N <<= 1;                          // 8192 at 48 kHz
    FFT fft (N);
    std::vector<std::complex<float>> buf ((size_t) N);
    std::vector<float> win ((size_t) N);
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (6.2831853f * (float) i / (float) (N - 1));
    // 1. peaks of every frame (global) - very long files use a stride so the cost stays bounded (max ~20000 frames)
    const int hop = N / 2;
    const int frames = std::max (1, (len - N) / hop + 1);
    const int stride = std::max (1, frames / 20000);
    std::vector<std::vector<Peak>> perFrame;
    std::vector<int> frameAt;
    for (int f = 0; f < frames; f += stride)
    {
        const int s0 = f * hop;
        std::vector<Peak> pk;
        framePeaks (mono + s0, std::min (N, len - s0), sr, fft, buf, win, pk);
        perFrame.push_back (std::move (pk)); frameAt.push_back (s0);
    }
    // 2. tuning: circular mean of the deviations from 12-TET
    {
        double sx = 0, sy = 0;
        for (auto& fr : perFrame)
            for (auto& p : fr)
            {
                const double dev = 12.0 * std::log2 (p.hz / 440.0);
                const double frac = dev - std::round (dev);                  // -0.5..0.5 semitone
                const double w = (double) p.mag;
                sx += w * std::cos (frac * 6.283185307); sy += w * std::sin (frac * 6.283185307);
            }
        if (sx * sx + sy * sy > 0) r.tuningCents = (float) (std::atan2 (sy, sx) / 6.283185307 * 100.0);
    }
    // 3. global key
    {
        std::array<float, 12> sum {}, tonic {};
        for (auto& fr : perFrame) { const auto h = hpcp (fr, r.tuningCents); for (int i = 0; i < 12; ++i) sum[(size_t) i] += h[(size_t) i]; }
        // tonic evidence: the bass of the first and the last 0.6 s (music tends to start / resolve on the tonic)
        {
            const size_t F = perFrame.size(), edge = std::max<size_t> (1, std::min<size_t> (F / 4, (size_t) (0.6f * sr / (float) (hop * stride)) + 1));
            std::vector<const std::vector<Peak>*> opening, closing;
            for (size_t f = 0; f < F; ++f)
            {
                if (f < edge) opening.push_back (&perFrame[f]);
                else if (f + edge >= F) closing.push_back (&perFrame[f]);
            }
            const auto o = bassProfile (opening, r.tuningCents), c = bassProfile (closing, r.tuningCents);
            for (int i = 0; i < 12; ++i) tonic[(size_t) i] = 0.7f * o[(size_t) i] + 0.3f * c[(size_t) i];     // the opening counts more
        }
        const auto kc = keyOf (sum, &tonic);
        r.key = kc.first; r.confidence = kc.second;
    }
    // 4. per transient segment
    r.segKey.assign (onsets.size(), int8_t{-1}); r.segNote.assign (onsets.size(), int8_t{-1}); r.segConf.assign (onsets.size(), 0.0f);
    for (size_t i = 0; i < onsets.size(); ++i)
    {
        const int s0 = (int) onsets[i] + (int) (0.008f * sr);
        int s1 = i + 1 < onsets.size() ? (int) onsets[i + 1] : len;
        s1 = std::min ({ s1, len, s0 + (int) (1.0f * sr) });
        if (s1 - s0 < (int) (0.06f * sr)) continue;
        std::vector<Peak> pk;
        for (int p = s0; p < s1; p += hop)
            framePeaks (mono + p, std::min (N, s1 - p), sr, fft, buf, win, pk);   // shorter tail frames are zero-padded
        if (pk.empty()) continue;
        const auto h = hpcp (pk, r.tuningCents);
        int note = 0; for (int k = 1; k < 12; ++k) if (h[(size_t) k] > h[(size_t) note]) note = k;
        // a clear pitch: the strongest class stands out from the mean
        float mean = 0; for (float v : h) mean += v; mean /= 12.0f;
        if (h[(size_t) note] < 1.6f * mean) continue;
        const auto kc = keyOf (h);
        r.segNote[i] = (int8_t) note;
        r.segKey[i] = (int8_t) kc.first;
        r.segConf[i] = kc.second;
    }
    return r;
}
} // namespace sg::keydetect
