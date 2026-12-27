// =============================================================================
//  Open Grid - v45 SIGNAL ANALYZER
//  One module, three worlds:
//    * WaveCandy-style live views: oscilloscope (free / edge / pitch-locked), spectrum with peak hold and slope,
//      scrolling spectrogram, stereo vectorscope.
//    * Insight 2-style metering: ITU-R BS.1770-4 / EBU R128 loudness (momentary, short-term, integrated, LRA),
//      true peak (4x oversampled), sample peak, phase correlation, loudness history, streaming targets.
//    * Plugin Doctor-style measuring: the Test output plays a measurement signal into any module, the Return input
//      takes what comes back; the analyzer shows frequency + phase response and latency (live noise), THD and the
//      harmonic spectrum (sine), THD and gain across the spectrum (sweep), the dynamics curve (level ramp) and the
//      impulse response.
//  Audio thread: rings + metering (cheap). UI thread: FFT views (Analysis, below). No JUCE: tests use it directly.
// =============================================================================
#pragma once
#include "SGEngine.h"
#include <array>
#include <atomic>
#include <complex>
#include <memory>
#include <vector>
#include <cmath>
#include <algorithm>

namespace sg
{
#ifndef SG_IN
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#endif
#ifndef SG_OUT
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]
#endif
namespace ana
{
constexpr double kPiA = 3.14159265358979323846;

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    inline double run (double x) noexcept { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

// ITU-R BS.1770-4 K-weighting (shelf + high-pass) for any sample rate (the analog prototype, as in libebur128)
inline void kWeighting (double sr, Biquad& shelf, Biquad& hp)
{
    double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
    double K = std::tan (kPiA * f0 / sr), Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
    double a0 = 1.0 + K / Q + K * K;
    shelf.b0 = (Vh + Vb * K / Q + K * K) / a0; shelf.b1 = 2.0 * (K * K - Vh) / a0; shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
    shelf.a1 = 2.0 * (K * K - 1.0) / a0; shelf.a2 = (1.0 - K / Q + K * K) / a0;
    f0 = 38.13547087602444; Q = 0.5003270373238773; K = std::tan (kPiA * f0 / sr);
    a0 = 1.0 + K / Q + K * K;
    hp.b0 = 1.0; hp.b1 = -2.0; hp.b2 = 1.0; hp.a1 = 2.0 * (K * K - 1.0) / a0; hp.a2 = (1.0 - K / Q + K * K) / a0;
}

inline double lufsOf (double meanSquare) { return meanSquare > 1.0e-20 ? -0.691 + 10.0 * std::log10 (meanSquare) : -200.0; }

// EBU R128 loudness meter (momentary 400 ms, short-term 3 s, integrated with both gates, loudness range)
struct Loudness
{
    static constexpr int kHist = 1000;                 // 0.1 LU bins from -70 to +30 LUFS
    double sr = 48000;
    Biquad sh[2], hp[2];
    double acc = 0; int accN = 0, hop = 4800;
    std::array<double, 30> blocks {}; int bw = 0, nBlocks = 0;   // 100 ms mean squares (sum of channels)
    std::array<uint32_t, kHist> histM {}, histS {};
    double momentary = -200, shortTerm = -200, integrated = -200, lra = 0, maxMomentary = -200, maxShort = -200;
    int sinceStats = 0;

    void prepare (double s) { sr = s; for (int c = 0; c < 2; ++c) kWeighting (sr, sh[c], hp[c]); hop = std::max (1, (int) std::lround (sr * 0.1)); reset(); }
    void reset()
    {
        acc = 0; accN = 0; blocks.fill (0); bw = 0; nBlocks = 0; histM.fill (0); histS.fill (0);
        momentary = shortTerm = integrated = maxMomentary = maxShort = -200; lra = 0;
        for (auto* b : { &sh[0], &sh[1], &hp[0], &hp[1] }) b->z1 = b->z2 = 0;
    }
    static int bin (double l) { return std::clamp ((int) std::floor ((l + 70.0) * 10.0), 0, kHist - 1); }
    static double binLufs (int b) { return -70.0 + ((double) b + 0.5) * 0.1; }
    // integrated (gated mean of the energies) from a histogram, relGate in LU
    static double gated (const std::array<uint32_t, kHist>& h, double relGate, double* lowPct = nullptr, double* highPct = nullptr)
    {
        double e = 0; uint64_t n = 0;
        for (int b = 0; b < kHist; ++b) if (h[(size_t) b]) { e += h[(size_t) b] * std::pow (10.0, (binLufs (b) + 0.691) / 10.0); n += h[(size_t) b]; }
        if (n == 0) return -200;
        const double gate = lufsOf (e / (double) n) + relGate;
        e = 0; n = 0;
        for (int b = bin (gate); b < kHist; ++b) if (h[(size_t) b]) { e += h[(size_t) b] * std::pow (10.0, (binLufs (b) + 0.691) / 10.0); n += h[(size_t) b]; }
        if (lowPct && highPct)
        {
            uint64_t c = 0; *lowPct = *highPct = gate;
            const uint64_t lo = (uint64_t) std::ceil (0.10 * (double) n), hi = (uint64_t) std::ceil (0.95 * (double) n);
            bool gotLo = false;
            for (int b = bin (gate); b < kHist; ++b)
            {
                c += h[(size_t) b];
                if (! gotLo && c >= lo && lo > 0) { *lowPct = binLufs (b); gotLo = true; }
                if (c >= hi) { *highPct = binLufs (b); break; }
            }
        }
        return n ? lufsOf (e / (double) n) : -200;
    }
    // l, r: one sample each; returns true when a new 100 ms block finished
    inline bool push (float l, float r) noexcept
    {
        const double a = hp[0].run (sh[0].run (l)), b = hp[1].run (sh[1].run (r));
        acc += a * a + b * b;
        if (++accN < hop) return false;
        blocks[(size_t) bw] = acc / accN; bw = (bw + 1) % (int) blocks.size(); nBlocks = std::min (nBlocks + 1, (int) blocks.size());
        acc = 0; accN = 0;
        auto meanOf = [this] (int k) { double s = 0; int n = std::min (k, nBlocks); for (int i = 1; i <= n; ++i) s += blocks[(size_t) ((bw - i + (int) blocks.size()) % (int) blocks.size())]; return n ? s / n : 0.0; };
        momentary = nBlocks >= 4 ? lufsOf (meanOf (4)) : -200;
        shortTerm = nBlocks >= 30 ? lufsOf (meanOf (30)) : -200;
        if (momentary > -70) { ++histM[(size_t) bin (momentary)]; maxMomentary = std::max (maxMomentary, momentary); }
        if (shortTerm > -70) { ++histS[(size_t) bin (shortTerm)]; maxShort = std::max (maxShort, shortTerm); }
        if (++sinceStats >= 5)                                 // integrated + LRA twice a second
        {
            sinceStats = 0;
            integrated = gated (histM, -10.0);
            double lo = 0, hi = 0;
            gated (histS, -20.0, &lo, &hi);
            lra = std::max (0.0, hi - lo);
        }
        return true;
    }
};

// true peak: 4x oversampling with a 48-tap windowed-sinc interpolator (BS.1770-4 annex 2 style)
struct TruePeak
{
    static constexpr int kTaps = 12, kPhases = 4;
    float coef[kPhases][kTaps] {};
    float hist[2][kTaps] {};
    int pos = 0;
    TruePeak()
    {
        for (int p = 0; p < kPhases; ++p)
            for (int k = 0; k < kTaps; ++k)
            {
                const double n = (double) (k * kPhases + p) - (kTaps * kPhases - 1) / 2.0;
                const double x = n / kPhases;
                const double s = std::abs (x) < 1e-9 ? 1.0 : std::sin (kPiA * x) / (kPiA * x);
                const double w = 0.5 * (1.0 - std::cos (2.0 * kPiA * (double) (k * kPhases + p + 0.5) / (kTaps * kPhases)));
                coef[p][k] = (float) (s * w);
            }
    }
    inline float push (float l, float r) noexcept
    {
        hist[0][pos] = l; hist[1][pos] = r;
        float m = 0;
        for (int c = 0; c < 2; ++c)
            for (int p = 0; p < kPhases; ++p)
            {
                float s = 0;
                for (int k = 0; k < kTaps; ++k) s += coef[p][k] * hist[c][(pos - k + kTaps) % kTaps];
                m = std::max (m, std::abs (s));
            }
        pos = (pos + 1) % kTaps;
        return m;
    }
    void reset() { for (auto& h : hist) for (auto& v : h) v = 0; pos = 0; }
};
} // namespace ana

//==============================================================================
class SignalAnalyzerNode : public Node
{
public:
    enum P { pView, pSignal, pFreq, pLevel, pSlope, pSpeed, pFreeze, pScopeMs, pSync, pTarget, pReset, pRes, pHold, pNum };
    enum Sig { SigOff, SigNoise, SigSine, SigSweep, SigRamp, SigImpulse };
    enum In { iIn, iReturn };
    static constexpr int kRing = 1 << 17, kMask = kRing - 1;
    static constexpr int kHistory = 600;                  // loudness history: 60 s of 100 ms points

    explicit SignalAnalyzerNode (const NodeSpec& s) : Node (s)
    {
        for (auto* r : { &rL, &rR, &rRetL, &rRetR, &rRef }) r->assign ((size_t) kRing, 0.0f);
    }

    // ---- live data for the UI (relaxed atomics; display only) ----
    std::vector<float> rL, rR, rRetL, rRetR, rRef;          // rings (written by the audio thread)
    std::atomic<int64_t> written { 0 };
    std::atomic<float> mMom { -200 }, mShort { -200 }, mInt { -200 }, mLra { 0 }, mTP { 0 }, mTPmax { 0 }, mPeak { 0 }, mPeakMax { 0 },
                       mCorr { 0 }, mRms { 0 }, mMaxMom { -200 }, mRetEnergy { 0 }, sweepHz { 0 }, rampDb { -60 };
    std::atomic<float> history[kHistory] {};               // short-term loudness every 100 ms
    std::atomic<int> historyW { 0 }, sigNow { 0 };
    float sampleRate() const noexcept { return sr; }
    double targetLufs() const noexcept { const int t = pi (pTarget); return t == 0 ? -23.0 : t == 1 ? -16.0 : t == 2 ? -14.0 : -9.0; }

    void prepare (float s) override
    {
        Node::prepare (s);
        loud.prepare (s); tp.reset();
        corrK = 1.0 / (0.3 * (double) s);
        lastReset = -1;
    }
    void beginBlock (const GlobalInfo&) override
    {
        if (const int r = pi (pReset); r != lastReset) { if (lastReset >= 0) resetMeters(); lastReset = r; }
    }
    void resetMeters() noexcept
    {
        loud.reset(); tp.reset(); tpMax = 0; peakMax = 0;
        mTPmax.store (0); mPeakMax.store (0); mInt.store (-200); mLra.store (0); mMaxMom.store (-200);
        for (auto& h : history) h.store (-200.0f, std::memory_order_relaxed);
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int sig = pi (pSignal);
        sigNow.store (sig, std::memory_order_relaxed);
        const float lvl = std::pow (10.0f, p (pLevel) / 20.0f);
        const double f = p (pFreq);
        int64_t w = written.load (std::memory_order_relaxed);
        const bool freeze = pi (pFreeze) == 1;
        float blockPeak = 0, blockTP = 0; double ret = 0;
        for (int i = 0; i < c.n; ++i)
        {
            const float l = SG_IN (iIn, 0)[i], r = SG_IN (iIn, 1)[i];
            const float rl = SG_IN (iReturn, 0)[i], rr = SG_IN (iReturn, 1)[i];
            SG_OUT (0, 0)[i] = l; SG_OUT (0, 1)[i] = r;
            // test signal
            float t = 0.0f;
            switch (sig)
            {
                case SigNoise: rng = rng * 1664525u + 1013904223u; t = ((float) (rng >> 8) * (1.0f / 8388608.0f) - 1.0f) * lvl; break;
                case SigSine: ph += f / sr; ph -= std::floor (ph); t = lvl * (float) std::sin (2.0 * ana::kPiA * ph); break;
                case SigSweep:
                {
                    // log sweep 20 Hz -> 20 kHz in 8 s, then again
                    sweepT += 1.0 / sr; if (sweepT >= 8.0) sweepT = 0.0;
                    const double fs = 20.0 * std::pow (1000.0, sweepT / 8.0);
                    ph += fs / sr; ph -= std::floor (ph); t = lvl * (float) std::sin (2.0 * ana::kPiA * ph);
                    curSweep = (float) fs;
                    break;
                }
                case SigRamp:
                {
                    // level ramp -60 dB -> the Level knob over 4 s at the test frequency (dynamics curve)
                    sweepT += 1.0 / sr; if (sweepT >= 4.0) sweepT = 0.0;
                    const double top = p (pLevel), db = -60.0 + (top + 60.0) * sweepT / 4.0;
                    curRamp = (float) db;
                    ph += f / sr; ph -= std::floor (ph); t = (float) std::pow (10.0, db / 20.0) * (float) std::sin (2.0 * ana::kPiA * ph);
                    break;
                }
                case SigImpulse: if (++impT >= (int) (sr * 0.5f)) impT = 0; t = impT == 0 ? lvl : 0.0f; break;
                default: break;
            }
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = t;
            // meters
            if (loud.push (l, r))
            {
                const int hw = historyW.load (std::memory_order_relaxed);
                history[hw].store ((float) loud.shortTerm, std::memory_order_relaxed);
                historyW.store ((hw + 1) % kHistory, std::memory_order_release);
            }
            const float tpv = tp.push (l, r);
            blockTP = std::max (blockTP, tpv);
            blockPeak = std::max ({ blockPeak, std::abs (l), std::abs (r) });
            sLL += ((double) l * l - sLL) * corrK; sRR += ((double) r * r - sRR) * corrK; sLR += ((double) l * r - sLR) * corrK;
            ret += (double) rl * rl + (double) rr * rr;
            if (! freeze)
            {
                const size_t k = (size_t) (w & kMask);
                rL[k] = l; rR[k] = r; rRetL[k] = rl; rRetR[k] = rr; rRef[k] = t;
                ++w;
            }
            // modulation outputs: loudness (momentary, -60..0 LUFS -> 0..1) and correlation
            SG_OUT (2, 0)[i] = SG_OUT (2, 1)[i] = (float) std::clamp ((loud.momentary + 60.0) / 60.0, 0.0, 1.0);
            SG_OUT (3, 0)[i] = SG_OUT (3, 1)[i] = corrNow;
        }
        written.store (w, std::memory_order_release);
        corrNow = (float) (sLR / std::sqrt (std::max (1.0e-20, sLL * sRR)));
        if (sLL + sRR < 1.0e-12) corrNow = 0.0f;
        tpMax = std::max (tpMax, blockTP); peakMax = std::max (peakMax, blockPeak);
        mTP.store (blockTP, std::memory_order_relaxed); mTPmax.store (tpMax, std::memory_order_relaxed);
        mPeak.store (blockPeak, std::memory_order_relaxed); mPeakMax.store (peakMax, std::memory_order_relaxed);
        mMom.store ((float) loud.momentary, std::memory_order_relaxed); mShort.store ((float) loud.shortTerm, std::memory_order_relaxed);
        mInt.store ((float) loud.integrated, std::memory_order_relaxed); mLra.store ((float) loud.lra, std::memory_order_relaxed);
        mMaxMom.store ((float) loud.maxMomentary, std::memory_order_relaxed);
        mCorr.store (corrNow, std::memory_order_relaxed);
        mRms.store ((float) std::sqrt (0.5 * (sLL + sRR)), std::memory_order_relaxed);
        mRetEnergy.store ((float) (ret / std::max (1, c.n)), std::memory_order_relaxed);
        sweepHz.store (curSweep, std::memory_order_relaxed); rampDb.store (curRamp, std::memory_order_relaxed);
    }

    // ---- read the newest n samples of a ring (UI thread) ----
    void latest (const std::vector<float>& ring, int n, float* dst, int64_t endPos) const noexcept
    {
        for (int i = 0; i < n; ++i) dst[i] = ring[(size_t) ((endPos - n + i) & kMask)];
    }

private:
    ana::Loudness loud;
    ana::TruePeak tp;
    float tpMax = 0, peakMax = 0, corrNow = 0, curSweep = 0, curRamp = -60;
    double sLL = 0, sRR = 0, sLR = 0, corrK = 1.0 / 14400.0;   // ~300 ms
    double ph = 0, sweepT = 0;
    int impT = 0, lastReset = -1;
    uint32_t rng = 777;
};

//==============================================================================
// UI-thread analysis of a SignalAnalyzerNode (one per open view)
struct AnalyzerAnalysis
{
    // spectrum (dB, log-frequency points)
    static constexpr int kPts = 512, kRows = 192, kDocPts = 400;
    std::vector<float> specDb = std::vector<float> (kPts, -150.0f), peakDb = std::vector<float> (kPts, -150.0f), specSide = std::vector<float> (kPts, -150.0f);
    std::vector<float> column = std::vector<float> (kRows, -150.0f);     // newest spectrogram column (low -> high)
    std::vector<float> scope, scopeR;                                     // oscilloscope (L, R)
    std::vector<std::pair<float, float>> vector;                          // vectorscope points (side, mid)
    float scopeHz = 0;                                                    // detected pitch (scope pitch lock)
    // doctor
    std::vector<float> respDb = std::vector<float> (kDocPts, -150.0f), phaseDeg = std::vector<float> (kDocPts, 0.0f), coherence = std::vector<float> (kDocPts, 0.0f);
    std::vector<float> sweepGain = std::vector<float> (kDocPts, -150.0f), sweepThd = std::vector<float> (kDocPts, -150.0f);
    std::vector<float> dynOut = std::vector<float> (61, -150.0f);         // output dB for input -60..0 dB
    std::vector<float> harm = std::vector<float> (12, -150.0f);           // H1..H12 dB (H1 absolute dBFS)
    std::vector<float> ir;                                                // impulse response (return)
    float thd = 0, thdN = 0, latency = 0, outDb = -150, docGain = -150;
    bool returnLive = false;
    int64_t lastPos = 0, lastDocPos = 0;
    std::vector<std::complex<double>> sxy; std::vector<double> sxx, syy;
    int docSig = -1;

    static float freqAt (int i, int n) { return 20.0f * std::pow (1000.0f, (float) i / (float) (n - 1)); }

    void update (const SignalAnalyzerNode& n)
    {
        const float sr = n.sampleRate();
        const int64_t end = n.written.load (std::memory_order_acquire);
        const int res = 2048 << std::clamp (n.pi (SignalAnalyzerNode::pRes), 0, 3);
        const double speed = n.pi (SignalAnalyzerNode::pSpeed) == 0 ? 0.55 : n.pi (SignalAnalyzerNode::pSpeed) == 1 ? 0.25 : 0.08;
        const double slope = n.pi (SignalAnalyzerNode::pSlope) == 0 ? 0.0 : n.pi (SignalAnalyzerNode::pSlope) == 1 ? 3.0 : 4.5;
        const bool hold = n.pi (SignalAnalyzerNode::pHold) == 1;
        // --- spectrum (mid and side) of the newest 'res' samples
        std::vector<float> L ((size_t) res), R ((size_t) res);
        n.latest (n.rL, res, L.data(), end); n.latest (n.rR, res, R.data(), end);
        std::vector<std::complex<float>> M ((size_t) res), S ((size_t) res);
        double wsum = 0;
        for (int i = 0; i < res; ++i)
        {
            const float w = 0.35875f - 0.48829f * std::cos (6.2831853f * i / (res - 1)) + 0.14128f * std::cos (12.566371f * i / (res - 1)) - 0.01168f * std::cos (18.849556f * i / (res - 1));
            wsum += w;
            M[(size_t) i] = { 0.5f * (L[(size_t) i] + R[(size_t) i]) * w, 0.0f }; S[(size_t) i] = { 0.5f * (L[(size_t) i] - R[(size_t) i]) * w, 0.0f };
        }
        FFT fft (res); fft.perform (M.data(), false); fft.perform (S.data(), false);
        const double norm = 2.0 / wsum;
        auto pointDb = [&] (const std::vector<std::complex<float>>& X, float fLo, float fHi)
        {
            // max power in the bins this point covers (interpolated when below one bin)
            const double bLo = fLo * res / sr, bHi = fHi * res / sr;
            double m = 0;
            if (bHi - bLo < 1.0)
            {
                const double b = 0.5 * (bLo + bHi); const int k = (int) b; const double fr = b - k;
                if (k + 1 < res / 2) m = std::norm ((1.0 - fr) * std::complex<double> (X[(size_t) k]) + fr * std::complex<double> (X[(size_t) k + 1]));
            }
            else for (int k = (int) bLo; k <= (int) bHi && k < res / 2; ++k) m = std::max (m, (double) std::norm (X[(size_t) k]));
            return (float) (10.0 * std::log10 (std::max (1.0e-20, m * norm * norm)));
        };
        for (int i = 0; i < kPts; ++i)
        {
            const float f = freqAt (i, kPts), f0 = freqAt (std::max (0, i - 1), kPts), f1 = freqAt (std::min (kPts - 1, i + 1), kPts);
            const float lo = std::sqrt (f0 * f), hi = std::sqrt (f * f1);
            const float tilt = (float) (slope * std::log2 (f / 1000.0f));
            const float d = pointDb (M, lo, hi) + tilt, ds = pointDb (S, lo, hi) + tilt;
            specDb[(size_t) i] += (float) ((d - specDb[(size_t) i]) * (d > specDb[(size_t) i] ? std::min (1.0, speed * 2.0) : speed));
            specSide[(size_t) i] += (float) ((ds - specSide[(size_t) i]) * speed);
            peakDb[(size_t) i] = hold ? std::max (peakDb[(size_t) i], specDb[(size_t) i]) : std::max (specDb[(size_t) i], peakDb[(size_t) i] - 0.35f);
        }
        for (int r = 0; r < kRows; ++r) column[(size_t) r] = specDb[(size_t) (r * (kPts - 1) / (kRows - 1))];
        // --- oscilloscope
        const int sn = std::clamp ((int) (n.p (SignalAnalyzerNode::pScopeMs) * 0.001f * sr), 16, 32768);
        const int sync = n.pi (SignalAnalyzerNode::pSync);
        int64_t sEnd = end;
        if (sync >= 1)
        {
            // pitch lock: estimate the period of the mid signal (autocorrelation, newest 4096 samples)
            int period = 0;
            if (sync == 2)
            {
                // autocorrelation through the FFT (cheap enough for every frame)
                const int W = 4096; std::vector<float> x ((size_t) W); n.latest (n.rL, W, x.data(), end);
                std::vector<std::complex<float>> X ((size_t) W * 2);
                for (int i = 0; i < W; ++i) X[(size_t) i] = { x[(size_t) i], 0.0f };
                FFT f2 (W * 2); f2.perform (X.data(), false);
                for (auto& v : X) v = { std::norm (v), 0.0f };
                f2.perform (X.data(), true);
                const double e0 = std::max (1.0e-12, (double) X[0].real());
                double best = 0; int bl = 0;
                for (int lag = (int) (sr / 2000.0f); lag < std::min (W / 2, (int) (sr / 30.0f)); ++lag)
                {
                    const double s2 = X[(size_t) lag].real() / e0 * (double) W / (double) (W - lag);   // unbiased
                    if (s2 > best * 1.0001 && s2 > 0.3) { best = s2; bl = lag; }
                    if (bl && s2 < best * 0.5) break;               // the first strong peak
                }
                period = bl; scopeHz = bl ? sr / (float) bl : 0.0f;
            }
            // rising zero crossing (searched back from the end), then whole periods
            const int look = std::min (kRingLook, std::max (2048, period * 4));
            std::vector<float> x ((size_t) look); n.latest (n.rL, look, x.data(), end);
            for (int i = look - 2; i > 0; --i) if (x[(size_t) i] <= 0.0f && x[(size_t) i + 1] > 0.0f) { sEnd = end - (look - 1 - i); break; }
        }
        scope.resize ((size_t) sn); scopeR.resize ((size_t) sn);
        n.latest (n.rL, sn, scope.data(), sEnd); n.latest (n.rR, sn, scopeR.data(), sEnd);
        // --- vectorscope (newest 2048)
        {
            const int V = 2048; std::vector<float> a ((size_t) V), b ((size_t) V);
            n.latest (n.rL, V, a.data(), end); n.latest (n.rR, V, b.data(), end);
            vector.resize ((size_t) V);
            for (int i = 0; i < V; ++i) vector[(size_t) i] = { (a[(size_t) i] - b[(size_t) i]) * 0.7071f, (a[(size_t) i] + b[(size_t) i]) * 0.7071f };
        }
        // --- doctor
        returnLive = n.mRetEnergy.load() > 1.0e-14f;
        const int sig = n.sigNow.load();
        if (sig != docSig) { docSig = sig; resetDoctor(); }
        if (sig != SignalAnalyzerNode::SigOff && returnLive) doctor (n, sig, end, sr);
        lastPos = end;
    }

    void resetDoctor()
    {
        sxy.assign (kDocF / 2 + 1, {}); sxx.assign (kDocF / 2 + 1, 0.0); syy.assign (kDocF / 2 + 1, 0.0);
        std::fill (sweepGain.begin(), sweepGain.end(), -150.0f); std::fill (sweepThd.begin(), sweepThd.end(), -150.0f);
        std::fill (dynOut.begin(), dynOut.end(), -150.0f);
        ir.clear(); latency = 0;
    }

private:
    static constexpr int kDocF = 8192, kRingLook = 16384;

    void doctor (const SignalAnalyzerNode& n, int sig, int64_t end, float sr)
    {
        if (sxy.empty()) resetDoctor();
        std::vector<float> ref ((size_t) kDocF), ret ((size_t) kDocF);
        n.latest (n.rRef, kDocF, ref.data(), end);
        for (int i = 0; i < kDocF; ++i) ret[(size_t) i] = 0.5f * (n.rRetL[(size_t) ((end - kDocF + i) & SignalAnalyzerNode::kMask)] + n.rRetR[(size_t) ((end - kDocF + i) & SignalAnalyzerNode::kMask)]);
        FFT fft (kDocF);
        if (sig == SignalAnalyzerNode::SigNoise)
        {
            if (end - lastDocPos < kDocF / 2) return;               // a new half frame
            lastDocPos = end;
            std::vector<std::complex<float>> X ((size_t) kDocF), Y ((size_t) kDocF);
            for (int i = 0; i < kDocF; ++i) { const float w = 0.5f - 0.5f * std::cos (6.2831853f * i / kDocF); X[(size_t) i] = { ref[(size_t) i] * w, 0 }; Y[(size_t) i] = { ret[(size_t) i] * w, 0 }; }
            fft.perform (X.data(), false); fft.perform (Y.data(), false);
            const double a = 0.15;                                   // running average
            for (int k = 0; k <= kDocF / 2; ++k)
            {
                const std::complex<double> x (X[(size_t) k]), y (Y[(size_t) k]);
                sxy[(size_t) k] += (y * std::conj (x) - sxy[(size_t) k]) * a; sxx[(size_t) k] += (std::norm (x) - sxx[(size_t) k]) * a; syy[(size_t) k] += (std::norm (y) - syy[(size_t) k]) * a;
            }
            // impulse response + latency
            std::vector<std::complex<float>> h ((size_t) kDocF);
            for (int k = 0; k <= kDocF / 2; ++k)
            {
                const auto H = sxx[(size_t) k] > 1e-30 ? sxy[(size_t) k] / sxx[(size_t) k] : std::complex<double> (0);
                h[(size_t) k] = std::complex<float> (H); if (k > 0 && k < kDocF / 2) h[(size_t) (kDocF - k)] = std::conj (h[(size_t) k]);
            }
            fft.perform (h.data(), true);
            int pk = 0; float pv = 0;
            for (int i = 0; i < kDocF / 2; ++i) if (std::abs (h[(size_t) i].real()) > pv) { pv = std::abs (h[(size_t) i].real()); pk = i; }
            latency = (float) pk;
            ir.resize (1024); for (int i = 0; i < 1024; ++i) ir[(size_t) i] = h[(size_t) i].real() / (float) kDocF;
            for (int i = 0; i < kDocPts; ++i)
            {
                const float f = freqAt (i, kDocPts);
                const int k = std::clamp ((int) std::lround (f * kDocF / sr), 1, kDocF / 2);
                const int w = std::max (0, k / 30);
                std::complex<double> Hs (0); double xs = 0, ys = 0;
                for (int j = std::max (1, k - w); j <= std::min (kDocF / 2, k + w); ++j)
                {
                    // the latency's linear phase is removed first, or neighbouring bins cancel
                    Hs += sxy[(size_t) j] * std::polar (1.0, 2.0 * ana::kPiA * (double) j * pk / kDocF);
                    xs += sxx[(size_t) j]; ys += syy[(size_t) j];
                }
                const auto H = xs > 0 ? Hs / xs : std::complex<double> (0);
                respDb[(size_t) i] = (float) (20.0 * std::log10 (std::max (1.0e-9, std::abs (H))));
                phaseDeg[(size_t) i] = (float) (std::arg (H) * 57.29577951308232);
                coherence[(size_t) i] = (float) (xs > 0 && ys > 0 ? std::norm (Hs) / (xs * ys) : 0.0);
            }
            return;
        }
        if (sig == SignalAnalyzerNode::SigImpulse)
        {
            // the newest impulse in the reference and what came back after it
            int at = -1;
            for (int i = kDocF - 1 - 2048; i >= 0; --i) if (ref[(size_t) i] != 0.0f) { at = i; break; }
            if (at < 0) return;
            ir.assign (ret.begin() + at, ret.begin() + at + 2048);
            int pk = 0; float pv = 0; for (int i = 0; i < 2048; ++i) if (std::abs (ir[(size_t) i]) > pv) { pv = std::abs (ir[(size_t) i]); pk = i; }
            latency = (float) pk;
            const float scale = 1.0f / std::max (1.0e-9f, std::abs (ref[(size_t) at]));
            std::vector<std::complex<float>> H ((size_t) 2048);
            for (int i = 0; i < 2048; ++i) H[(size_t) i] = { ir[(size_t) i] * scale, 0 };
            FFT f2 (2048); f2.perform (H.data(), false);
            for (int i = 0; i < kDocPts; ++i)
            {
                const float f = freqAt (i, kDocPts);
                const double b = f * 2048.0 / sr; const int k = std::clamp ((int) b, 1, 1023);
                const auto h = H[(size_t) k];
                respDb[(size_t) i] = (float) (20.0 * std::log10 (std::max (1.0e-9f, std::abs (h))));
                phaseDeg[(size_t) i] = (float) (std::arg (std::complex<double> (h) * std::polar (1.0, 2.0 * ana::kPiA * f * pk / sr)) * 57.29577951308232);
                coherence[(size_t) i] = 1.0f;
            }
            return;
        }
        // tonal signals: harmonic analysis of the return
        const int N = 8192;
        std::vector<std::complex<float>> Y ((size_t) N), X ((size_t) N);
        double wsum = 0;
        for (int i = 0; i < N; ++i)
        {
            const float w = 0.35875f - 0.48829f * std::cos (6.2831853f * i / (N - 1)) + 0.14128f * std::cos (12.566371f * i / (N - 1)) - 0.01168f * std::cos (18.849556f * i / (N - 1));
            wsum += w; Y[(size_t) i] = { ret[(size_t) (kDocF - N + i)] * w, 0 }; X[(size_t) i] = { ref[(size_t) (kDocF - N + i)] * w, 0 };
        }
        FFT f3 (N); f3.perform (Y.data(), false); f3.perform (X.data(), false);
        const double sc = 2.0 / wsum;
        // the test frequency = the strongest reference bin (sweeps move)
        int kb = 1; double bv = 0;
        for (int k = 1; k < N / 2; ++k) if (std::norm (X[(size_t) k]) > bv) { bv = std::norm (X[(size_t) k]); kb = k; }
        if (bv <= 0) return;
        const double f0 = kb * (double) sr / N;
        double h[13] {}, total = 0, refP = 0;
        std::vector<uint8_t> used ((size_t) N / 2 + 1, uint8_t{0});
        for (int k = 0; k < 6; ++k) used[(size_t) k] = 1;
        for (int k = std::max (1, kb - 4); k <= std::min (N / 2, kb + 4); ++k) refP += std::norm (X[(size_t) k]) * sc * sc;
        for (int hn = 1; hn <= 12; ++hn)
        {
            const int c = (int) std::lround (f0 * hn * N / sr);
            if (c + 4 >= N / 2) break;
            for (int k = c - 4; k <= c + 4; ++k) { if (! used[(size_t) k]) h[hn] += std::norm (Y[(size_t) k]) * sc * sc; used[(size_t) k] = 1; }
        }
        for (int k = 6; k <= N / 2; ++k) total += std::norm (Y[(size_t) k]) * sc * sc;
        double hs = 0; for (int hn = 2; hn <= 12; ++hn) hs += h[hn];
        const double thdNow = h[1] > 1e-20 ? std::sqrt (hs / h[1]) * 100.0 : 0.0;
        const double outDbNow = 10.0 * std::log10 (std::max (1.0e-20, h[1]));
        const double gainNow = outDbNow - 10.0 * std::log10 (std::max (1.0e-20, refP));
        if (sig == SignalAnalyzerNode::SigSine)
        {
            thd = (float) thdNow; thdN = h[1] > 1e-20 ? (float) (std::sqrt (std::max (0.0, total - h[1]) / h[1]) * 100.0) : 0.0f;
            outDb = (float) outDbNow; docGain = (float) gainNow;
            for (int hn = 1; hn <= 12; ++hn) harm[(size_t) hn - 1] = (float) (10.0 * std::log10 (std::max (1.0e-20, h[hn])));
        }
        else if (sig == SignalAnalyzerNode::SigSweep)
        {
            const int i = std::clamp ((int) std::lround (std::log (f0 / 20.0) / std::log (1000.0) * (kDocPts - 1)), 0, kDocPts - 1);
            sweepGain[(size_t) i] = (float) gainNow;
            sweepThd[(size_t) i] = (float) (20.0 * std::log10 (std::max (1.0e-7, thdNow / 100.0)));
            thd = (float) thdNow; docGain = (float) gainNow;
        }
        else if (sig == SignalAnalyzerNode::SigRamp)
        {
            const double inDb = 10.0 * std::log10 (std::max (1.0e-20, refP));
            const int i = (int) std::lround (inDb + 60.0);
            if (i >= 0 && i <= 60) dynOut[(size_t) i] = (float) outDbNow;
            outDb = (float) outDbNow;
        }
    }
};
} // namespace sg
