// =============================================================================
//  Open Grid - v51 Spectral Suppressor: adaptive, signal-dependent resonance suppression (soothe / Ozone Stabilizer class)
//
//  STFT (sqrt-Hann WOLA, 4x overlap) at 1024 / 2048 / 4096 points = 512 / 1024 / 2048 dynamic bands.
//  Per frame and bin:
//   1. level L(k) in dB of the detector (linked, per channel or mid / side)
//   2. a smooth spectral envelope E(k): the mean of L over an ERB-scaled window around k with the centre bins left out
//      (a resonance cannot raise its own reference). Sharpness sets the window (6 ERB .. 0.75 ERB): sharper = only
//      narrower resonances stand out
//   3. excess = L - E - threshold; Selectivity sets the threshold (12 dB .. 2 dB above the envelope)
//   4. reduction = MaxCut * Depth * curve(excess) (Soft: gentle tanh, Hard: steep), weighted by
//      - psychoacoustic sensitivity (an equal-loudness / A-weighting curve: the ear's 1-5 kHz harshness zone gets
//        the most, low bass and the top octave the least),
//      - the Focus range (soft 1/3-octave edges),
//      - masking: bins more than 70 dB below the frame's loudest bin are left alone
//   5. reduction smoothed across +-2 bins (no musical noise) and in time per bin (attack / release in dB)
//   6. gain applied to the complex spectrum (zero-phase), Delta outputs only what was removed
//  Latency: the FFT size (reported to the host).  Plain C++ (no JUCE).
// =============================================================================
#pragma once
#include "SGNode.h"
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>
#include <algorithm>

namespace sg
{
struct SpectralSuppressorNode : Node
{
    using Node::Node;
    enum { pDepth, pSharp, pSelect, pAttack, pRelease, pFocusLo, pFocusHi, pPsycho, pMode, pStereo, pRes, pDelta, pMix, pOutput, pMaxCut, pThreshold };
    static constexpr int kMaxN = 4096, kDisp = 256;
    // display (UI thread reads): input level and reduction on 256 log-spaced bins from 20 Hz to 20 kHz
    std::array<std::atomic<float>, kDisp> dispLevel {}, dispCut {};
    std::atomic<float> dispMaxCut { 0.0f };

    int fftSize() const noexcept { const int r = std::clamp (pi (pRes), 0, 2); return 1024 << r; }
    float latencySamples() const override { return (float) fftSize(); }

    void prepare (float s) override
    {
        Node::prepare (s);
        for (int n = 1024; n <= kMaxN; n *= 2) (void) FFT::get (n);
        for (auto& ch : ring) ch.assign ((size_t) kMaxN, 0.0f);
        for (auto& ch : acc) ch.assign ((size_t) kMaxN, 0.0f);
        for (auto& ch : spec) ch.assign ((size_t) kMaxN, {});
        for (auto& ch : red) ch.assign ((size_t) kMaxN / 2 + 1, 0.0f);
        level.assign ((size_t) kMaxN / 2 + 1, 0.0f); prefix.assign ((size_t) kMaxN / 2 + 2, 0.0);
        target.assign ((size_t) kMaxN / 2 + 1, 0.0f); tmp.assign ((size_t) kMaxN / 2 + 1, 0.0f);
        win.assign ((size_t) kMaxN, 0.0f); weight.assign ((size_t) kMaxN / 2 + 1, 0.0f); halfW.assign ((size_t) kMaxN / 2 + 1, 1);
        for (auto& d : dispLevel) d.store (-120.0f); for (auto& d : dispCut) d.store (0.0f);
        curN = 0; designKey = -1.0f;
    }

    void process (const Ctx& c, const float* const* inp, float* const* out) override
    {
        const int N = fftSize();
        if (N != curN) reset (N);
        const int hop = N / 4;
        const float mixT = clampf (p (pMix), 0.0f, 1.0f), outT = dbToGain (p (pOutput));
        const float sm = 1.0f - std::exp (-1.0f / (0.01f * c.sr));
        if (mixS < 0.0f) { mixS = mixT; outS = outT; }
        const bool delta = pi (pDelta) == 1;
        const int stereo = std::clamp (pi (pStereo), 0, 4);
        design (c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            mixS += (mixT - mixS) * sm; outS += (outT - outS) * sm;
            const float mix = mixS, outG = outS;
            float xl = inp[0][i], xr = inp[1][i];
            // mid / side modes run the STFT on M and S
            float a = xl, b = xr;
            if (stereo >= 2) { a = 0.5f * (xl + xr); b = 0.5f * (xl - xr); }
            if (std::abs (a) < 1.0e-15f) a = 0.0f;              // no denormals into the FFT
            if (std::abs (b) < 1.0e-15f) b = 0.0f;
            ring[0][(size_t) w] = a; ring[1][(size_t) w] = b;
            // dry, delayed by the latency (for Mix / Delta)
            const int dIdx = (w - (N - 1) + 2 * kMaxN) % N;
            float da = ring[0][(size_t) dIdx], db = ring[1][(size_t) dIdx];
            w = (w + 1) % N;
            float ya = acc[0][(size_t) outPos], yb = acc[1][(size_t) outPos];
            acc[0][(size_t) outPos] = 0.0f; acc[1][(size_t) outPos] = 0.0f;
            outPos = (outPos + 1) % N;
            if (++hopCount >= hop) { hopCount = 0; frame (N, c.sr, stereo); }
            if (delta) { ya = da - ya; yb = db - yb; }
            float wl = ya, wr = yb, dl = da, dr = db;
            if (stereo >= 2) { wl = ya + yb; wr = ya - yb; dl = da + db; dr = da - db; }
            // delta: what was removed (the dry path is not mixed in)
            out[0][i] = (delta ? wl : dl + (wl - dl) * mix) * outG;
            out[1][i] = (delta ? wr : dr + (wr - dr) * mix) * outG;
            out[2][i] = out[3][i] = cutNow;
        }
    }

private:
    std::vector<float> ring[2], acc[2], red[2], level, target, tmp, win, weight;
    std::vector<std::complex<float>> spec[2];
    std::vector<double> prefix;
    std::vector<int> halfW;
    int curN = 0, w = 0, outPos = 0, hopCount = 0;
    float cutNow = 0.0f, mixS = -1.0f, outS = 1.0f;
    float designKey = -1.0f;
    std::array<int, kDisp> displayLo {}, displayHi {};
    float thresholdSmooth = -96.0f;
    double frameNorm = 1.0;

    void reset (int N)
    {
        curN = N; w = 0; outPos = 0; hopCount = 0;
        for (auto& ch : ring) std::fill (ch.begin(), ch.end(), 0.0f);
        for (auto& ch : acc) std::fill (ch.begin(), ch.end(), 0.0f);
        for (auto& ch : red) std::fill (ch.begin(), ch.end(), 0.0f);
        // sqrt-Hann analysis and synthesis: their product is a Hann window, which sums to 2 at 75 % overlap
        for (int n = 0; n < N; ++n) win[(size_t) n] = (float) std::sqrt (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979 * n / N));
        frameNorm = 1.0 / (2.0 * (double) N);
        designKey = -1.0f;
    }

    static double erb (double f) { return 24.7 * (4.37e-3 * f + 1.0); }
    // A-weighting in dB (IEC 61672) - a compact stand-in for the equal-loudness sensitivity of the ear
    static double aWeightDb (double f)
    {
        const double f2 = f * f;
        const double ra = (148693636.0 * f2 * f2) / ((f2 + 424.36) * std::sqrt ((f2 + 11599.29) * (f2 + 544496.41)) * (f2 + 148693636.0));
        return 20.0 * std::log10 (std::max (1.0e-9, ra)) + 2.0;
    }

    void design (float sRate)
    {
        const float key = p (pSharp) * 7.0f + p (pFocusLo) * 0.013f + p (pFocusHi) * 0.0017f + p (pPsycho) * 0.31f + (float) curN + sRate * 1.0e-5f;
        if (key == designKey) return;
        designKey = key;
        const int N = curN, K = N / 2;
        const double binHz = sRate / (double) N;
        for (int d = 0; d < kDisp; ++d) {
            displayLo[d] = std::clamp ((int)(20.0 * std::pow(1000.0, double(d)/kDisp)/binHz), 1, K);
            displayHi[d] = std::clamp ((int)std::ceil(20.0 * std::pow(1000.0, double(d+1)/kDisp)/binHz), displayLo[d], K);
        }
        const double widthErb = 6.0 - 5.25 * clampf (p (pSharp) * 0.01f, 0.0f, 1.0f);   // 6 .. 0.75 ERB
        const double lo = std::min (p (pFocusLo), p (pFocusHi)), hi = std::max (p (pFocusLo), p (pFocusHi));
        const double psy = clampf (p (pPsycho) * 0.01f, 0.0f, 1.0f);
        for (int k = 0; k <= K; ++k)
        {
            const double f = std::max (1.0, k * binHz);
            halfW[(size_t) k] = std::clamp ((int) std::lround (0.5 * erb (f) * widthErb / binHz), 2, K / 4);
            // focus: soft 1/3-octave edges
            const double oLo = std::log2 (f / lo), oHi = std::log2 (hi / f);
            const double focus = std::clamp (std::min (oLo, oHi) * 3.0 + 0.5, 0.0, 1.0);
            const double sens = std::clamp ((aWeightDb (f) + 30.0) / 32.0, 0.15, 1.0);
            weight[(size_t) k] = (float) (focus * ((1.0 - psy) + psy * sens));
        }
    }

    void frame (int N, float sRate, int stereo)
    {
        const int K = N / 2;
        const auto& fft = FFT::get (N);
        // 1. spectra of the last N samples (oldest first)
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& X = spec[ch];
            for (int n = 0; n < N; ++n) X[(size_t) n] = { ring[ch][(size_t) ((w + n) % N)] * win[(size_t) n], 0.0f };
            fft.perform (X.data(), false);
        }
        const float depth = clampf (p (pDepth) * 0.01f, 0.0f, 1.0f) * clampf (p (pMaxCut), 0.0f, 48.0f);
        const float thr = 12.0f - 10.0f * clampf (p (pSelect) * 0.01f, 0.0f, 1.0f);
        thresholdSmooth += (p(pThreshold) - thresholdSmooth) * (1.0f - std::exp(-float(N/4)/(0.02f*sRate)));
        const bool hard = pi (pMode) == 1;
        const double frameSec = (double) (N / 4) / sRate;
        const float aAtt = (float) (1.0 - std::exp (-frameSec / (std::max (0.5f, p (pAttack)) * 0.001)));
        const float aRel = (float) (1.0 - std::exp (-frameSec / (std::max (5.0f, p (pRelease)) * 0.001)));
        // channels analysed: linked (one detector, both channels), stereo (each), mid / side / both
        const int passes = stereo == 1 || stereo == 4 ? 2 : 1;
        for (int pass = 0; pass < passes; ++pass)
        {
            const int det = stereo == 1 || stereo == 4 ? pass : stereo == 3 ? 1 : stereo == 2 ? 0 : -1;   // -1 = linked
            // 2. detector level in dB
            float mx = -200.0f;
            for (int k = 0; k <= K; ++k)
            {
                const float pw = det < 0 ? 0.5f * (std::norm (spec[0][(size_t) k]) + std::norm (spec[1][(size_t) k])) : std::norm (spec[det][(size_t) k]);
                level[(size_t) k] = 10.0f * std::log10 (pw * (float) (4.0 / ((double) N * N)) + 1.0e-14f);
                mx = std::max (mx, level[(size_t) k]);
            }
            prefix[0] = 0.0;
            for (int k = 0; k <= K; ++k) prefix[(size_t) k + 1] = prefix[(size_t) k] + level[(size_t) k];
            // 3. envelope (centre excluded) and target reduction
            for (int k = 0; k <= K; ++k)
            {
                const int h = halfW[(size_t) k], cx = std::max (1, h / 4);
                const int a0 = std::max (0, k - h), a1 = std::min (K, k + h);
                const int c0 = std::max (0, k - cx), c1 = std::min (K, k + cx);
                const double sum = (prefix[(size_t) a1 + 1] - prefix[(size_t) a0]) - (prefix[(size_t) c1 + 1] - prefix[(size_t) c0]);
                const int cnt = (a1 - a0 + 1) - (c1 - c0 + 1);
                const float env = cnt > 0 ? (float) (sum / cnt) : level[(size_t) k];
                const float ex = level[(size_t) k] - env - thr;
                float r = 0.0f;
                if (ex > 0.0f && level[(size_t) k] > mx - 70.0f && weight[(size_t) k] > 0.0f)
                    r = depth * weight[(size_t) k] * std::tanh (ex / (hard ? 3.0f : 9.0f)) * (thresholdSmooth <= -95.99f ? 1.0f : clampf ((level[(size_t) k] - thresholdSmooth) / 6.0f, 0.0f, 1.0f));
                target[(size_t) k] = r;
            }
            // 4. smoothing across bins (+-2, triangular) and in time (attack / release per bin, in dB)
            for (int k = 0; k <= K; ++k)
            {
                float s = 0.0f, ws = 0.0f;
                for (int d = -2; d <= 2; ++d)
                {
                    const int q = k + d; if (q < 0 || q > K) continue;
                    const float wt = 3.0f - (float) std::abs (d);
                    s += wt * target[(size_t) q]; ws += wt;
                }
                tmp[(size_t) k] = s / ws;
            }
            auto& R = red[pass];
            for (int k = 0; k <= K; ++k)
            {
                const float t = tmp[(size_t) k];
                float v = R[(size_t) k] + (t - R[(size_t) k]) * (t > R[(size_t) k] ? aAtt : aRel);
                R[(size_t) k] = v < 1.0e-6f ? 0.0f : v;
            }
            // display: from the first pass (linked / left / mid)
            if (pass == 0) publish (N, sRate);
        }
        // 5. apply and resynthesise
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* R = nullptr;
            if (stereo == 0) R = red[0].data();
            else if (stereo == 1 || stereo == 4) R = red[ch].data();
            else if (stereo == 2) R = ch == 0 ? red[0].data() : nullptr;      // mid only
            else R = ch == 1 ? red[0].data() : nullptr;                       // side only
            auto& X = spec[ch];
            if (R != nullptr)
                for (int k = 0; k <= K; ++k)
                {
                    const float g = R[k] > 1.0e-4f ? std::exp (-0.11512925f * R[k]) : 1.0f;
                    X[(size_t) k] *= g;
                    if (k > 0 && k < K) X[(size_t) (N - k)] *= g;
                }
            fft.perform (X.data(), true);
            for (int n = 0; n < N; ++n)
                acc[ch][(size_t) ((outPos + n) % N)] += (float) (X[(size_t) n].real() * frameNorm) * win[(size_t) n];
        }
    }

    void publish (int N, float sRate)
    {
        const int K = N / 2;
        const double binHz = sRate / (double) N;
        float mc = 0.0f;
        const auto& R = red[0];
        for (int d = 0; d < kDisp; ++d)
        {
            const int k0 = displayLo[d], k1 = displayHi[d];
            float lv = -200.0f, cut = 0.0f;
            for (int k = k0; k <= k1; ++k) { lv = std::max (lv, level[(size_t) k]); cut = std::max (cut, R[(size_t) k]); }
            const float old = dispLevel[(size_t) d].load (std::memory_order_relaxed);
            dispLevel[(size_t) d].store (lv > old ? lv : old + (lv - old) * 0.25f, std::memory_order_relaxed);
            dispCut[(size_t) d].store (cut, std::memory_order_relaxed);
            mc = std::max (mc, cut);
        }
        dispMaxCut.store (mc, std::memory_order_relaxed);
        cutNow = mc;
        displayValue.store (mc, std::memory_order_relaxed);
    }
};

inline void registerSpectralSuppressor (Registry& r)
{
    NodeSpec s;
    s.id = "spectral_suppressor"; s.name = "Spectral Suppressor"; s.cat = Category::FX;
    s.help = "Adaptive resonance suppressor (soothe / Ozone Stabilizer class): up to 2048 dynamic bands that find and tame harsh, "
             "ringing or boomy resonances only while they happen. Each band is compared with the smooth spectral envelope around it "
             "(ERB-scaled, psychoacoustically weighted to the ear's sensitivity), and only what sticks out is cut, with per-band attack "
             "and release. Depth and Max Cut set how much, Sharpness how narrow a resonance must be, Selectivity how far above the "
             "envelope it must rise. Focus limits the range, Stereo picks Linked, Stereo, Mid, Side or Mid + Side, Delta lets you hear "
             "only what is removed. Latency = the FFT size (1024 / 2048 / 4096 samples).";
    s.params = { prm ("Depth", 0, 100, 50, "%"), prm ("Sharpness", 0, 100, 50, "%"), prm ("Selectivity", 0, 100, 50, "%"),
                 prm ("Attack", 0.5f, 100, 5, "ms", 0.4f), prm ("Release", 5, 500, 60, "ms", 0.4f),
                 prm ("Focus Low", 20, 20000, 150, "Hz", 0.3f), prm ("Focus High", 20, 20000, 14000, "Hz", 0.3f),
                 prm ("Psychoacoustic", 0, 100, 70, "%"), choice ("Mode", { "Soft", "Hard" }),
                 choice ("Stereo", { "Linked", "Stereo", "Mid", "Side", "Mid + Side" }),
                 choice ("Resolution", { "1024 (512 bands)", "2048 (1024 bands)", "4096 (2048 bands)" }, 2),
                 choice ("Delta", { "Off", "On" }), prm ("Mix", 0, 1, 1), prm ("Output", -12, 12, 0, "dB"), prm ("Max Cut", 3, 36, 18, "dB"), prm ("Threshold", -96, 0, -96, "dB") };
    s.ins = { pin ("In", SigType::Audio) };                // every knob also gets its own modulation input
    s.outs = { pout ("Out", SigType::Audio), pout ("Cut dB", SigType::Mod) };
    s.defaultGlobal = true; s.forceGlobal = true;
    s.editor = "suppressor";
    reg<SpectralSuppressorNode> (r, s);
}
} // namespace sg
