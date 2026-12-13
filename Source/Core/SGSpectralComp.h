// =============================================================================
//  Open Grid - v61 adaptive spectral compressor (Compressor Engine = Spectral)
//
//  STFT 2048 points (sqrt-Hann WOLA, 4x overlap) = 1024 independent dynamic bands. Per frame and bin:
//   - level in dB (power smoothed over +-1 bin), per-bin attack / release in dB with a program-dependent release
//     (short while the bin's level falls fast = transients, long while it is steady = sustained material)
//   - material-dependent threshold: Threshold + Adaptive x (the bin's long-term level - the long-term mean level),
//     so the material's own tonal balance is kept and only each band's dynamics are compressed
//   - static curve: the Compressor's gain computer (ratio, knee, style, range)
//   - gain smoothed across +-2 bins (no musical noise), stereo-linked (one gain for both channels)
//  Latency 2048 samples (reported by the Compressor while this engine is on).  Plain C++ (no JUCE).
// =============================================================================
#pragma once
#include "SGCore.h"
#include "SGCompressorCurve.h"
#include <complex>
#include <vector>
#include <cmath>
#include <algorithm>

namespace sg
{
struct SpectralCompressor
{
    static constexpr int N = 2048, K = N / 2, H = N / 4;
    struct Params { float thr = -18, ratio = 4, knee = 6, attackMs = 10, releaseMs = 120, range = 24, adaptive = 0.7f; int style = 0; };
    std::vector<float> ring[2], acc[2], win, lev, levS, gainDb, tmp, ltas, slope, prevPw;
    std::vector<std::complex<float>> X[2];
    int w = 0, outPos = 0, hop = 0;
    bool ready = false;
    float lastGr = 0.0f;

    void prepare()
    {
        for (int c = 0; c < 2; ++c) { ring[c].assign (N, 0.0f); acc[c].assign (N, 0.0f); X[c].assign (N, {}); }
        win.resize (N);
        for (int n = 0; n < N; ++n) win[(size_t) n] = (float) std::sqrt (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979 * n / N));
        lev.assign (K + 1, -120.0f); levS.assign (K + 1, -120.0f); gainDb.assign (K + 1, 0.0f); tmp.assign (K + 1, 0.0f);
        ltas.assign (K + 1, -120.0f); slope.assign (K + 1, 0.0f); prevPw.assign (K + 1, 0.0f);
        (void) FFT::get (N);
        w = outPos = hop = 0; ready = true;
    }

    // one sample in, one sample out (per channel), N samples late
    inline void tick (float& l, float& r, const Params& P, float sr)
    {
        ring[0][(size_t) w] = std::abs (l) < 1e-20f ? 0.0f : l;
        ring[1][(size_t) w] = std::abs (r) < 1e-20f ? 0.0f : r;
        w = (w + 1) % N;
        l = acc[0][(size_t) outPos]; r = acc[1][(size_t) outPos];
        acc[0][(size_t) outPos] = acc[1][(size_t) outPos] = 0.0f;
        outPos = (outPos + 1) % N;
        if (++hop >= H) { hop = 0; frame (P, sr); }
    }

private:
    void frame (const Params& P, float sr)
    {
        const auto& fft = FFT::get (N);
        for (int c = 0; c < 2; ++c)
        {
            for (int n = 0; n < N; ++n) X[c][(size_t) n] = { ring[c][(size_t) ((w + n) % N)] * win[(size_t) n], 0.0f };
            fft.perform (X[c].data(), false);
        }
        const double fs = (double) H / sr;
        const float aAtt = (float) (1.0 - std::exp (-fs / std::max (0.5, (double) P.attackMs) * 1000.0));
        const float aLt = (float) (1.0 - std::exp (-fs / 3.0));             // long-term spectrum: about 3 s
        const float norm = 4.0f / ((float) N * (float) N);
        double ltMean = 0; int ltN = 0;
        for (int k = 0; k <= K; ++k)
        {
            float pw = 0;
            for (int d = -1; d <= 1; ++d)
            {
                const int q = std::clamp (k + d, 0, K);
                pw += (d == 0 ? 0.5f : 0.25f) * 0.5f * (std::norm (X[0][(size_t) q]) + std::norm (X[1][(size_t) q]));
            }
            // average with the previous frame: a steady tone reads steady (no window / hop beating -> no gain ripple = no THD)
            const float pa = 0.5f * (pw + prevPw[(size_t) k]);
            prevPw[(size_t) k] = pw;
            lev[(size_t) k] = 10.0f * std::log10 (std::max (pa, pw * 0.5f) * norm + 1e-14f);
        }
        for (int k = 1; k < K; ++k)
        {
            // program-dependent release: a bin falling fast (transient tail) recovers quickly, a steady one slowly
            const float drop = std::max (0.0f, levS[(size_t) k] - lev[(size_t) k]);
            slope[(size_t) k] += (drop - slope[(size_t) k]) * 0.3f;
            const double relMs = (double) P.releaseMs * (slope[(size_t) k] > 3.0f ? 0.4 : 1.0);
            const float aRel = (float) (1.0 - std::exp (-fs / std::max (1.0, relMs) * 1000.0));
            levS[(size_t) k] += (lev[(size_t) k] - levS[(size_t) k]) * (lev[(size_t) k] > levS[(size_t) k] ? aAtt : aRel);
            if (lev[(size_t) k] > -100.0f) ltas[(size_t) k] += (lev[(size_t) k] - ltas[(size_t) k]) * aLt;
            if (ltas[(size_t) k] > -100.0f) { ltMean += ltas[(size_t) k]; ++ltN; }
        }
        const float mean = ltN > 0 ? (float) (ltMean / ltN) : -60.0f;
        float grSum = 0; int grN = 0;
        for (int k = 1; k < K; ++k)
        {
            const float thr = P.thr + P.adaptive * std::clamp (ltas[(size_t) k] - mean, -30.0f, 30.0f);
            // the whole main lobe of a partial (+-2 bins) takes the gain of its peak: a steady partial is scaled, not reshaped
            float lv = levS[(size_t) k];
            for (int d = -2; d <= 2; ++d) lv = std::max (lv, levS[(size_t) std::clamp (k + d, 1, K - 1)]);
            tmp[(size_t) k] = lv < -100.0f ? 0.0f
                              : dynamics::gainDb (lv - (thr - P.thr), P.thr, P.ratio, P.knee, P.style, dynamics::Compress, P.range);
        }
        tmp[0] = tmp[1]; tmp[(size_t) K] = tmp[(size_t) K - 1];
        for (int k = 0; k <= K; ++k)
        {
            float s = 0, ws = 0;
            for (int d = -2; d <= 2; ++d) { const int q = std::clamp (k + d, 0, K); const float wt = 3.0f - (float) std::abs (d); s += wt * tmp[(size_t) q]; ws += wt; }
            gainDb[(size_t) k] = s / ws;
            if (gainDb[(size_t) k] < -0.05f) { grSum += gainDb[(size_t) k]; ++grN; }
        }
        lastGr = grN > 0 ? grSum / (float) grN : 0.0f;
        for (int c = 0; c < 2; ++c)
        {
            auto& Y = X[c];
            for (int k = 0; k <= K; ++k)
            {
                const float g = dbToGain (gainDb[(size_t) k]);
                Y[(size_t) k] *= g;
                if (k > 0 && k < K) Y[(size_t) (N - k)] *= g;
            }
            fft.perform (Y.data(), true);
            const float on = 1.0f / (2.0f * (float) N);
            for (int n = 0; n < N; ++n) acc[c][(size_t) ((outPos + n) % N)] += Y[(size_t) n].real() * on * win[(size_t) n];
        }
    }
};
} // namespace sg
