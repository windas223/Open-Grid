// =============================================================================
//  Spectra Grid - v16.9 FFT modules. Original implementations.
//
//  All share one STFT engine: Hann window, 75 % overlap, FFT 1024 / 2048 / 4096,
//  latency = FFT size (reported to the host / the engine's delay compensation).
//    Spectral Denoise    learned / adaptive noise profile, Wiener-style gains
//    Spectral Pitch      phase-vocoder pitch shift + linear frequency shift, formants kept
//    Spectral Delay      every bin its own delay (tilt / spread), feedback, damping, freeze
//    Spectral Morph      two inputs: morph, cross-synthesis, vocode, max, sidechain duck
//    Spectral Dynamics   resonance suppressor / per-bin compressor / expander
//    Spectral Split      tonal / transient / noise separation (three outputs)
//    Spectral Smear      blur, freeze, phase scatter, bin scatter, sparse (crush), shimmer
//    Spectral Features   centroid, flatness, loudness, flux, peak pitch as modulation
// =============================================================================
#include "SGNode.h"
#include "SGCore.h"
#include <complex>
#include <array>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

static NodeSpec mkF (std::string id, std::string name, std::string help)
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = Category::FFT; s.help = std::move (help); return s; }

namespace
{
using cpx = std::complex<float>;
constexpr int kMaxN = 4096, kMaxBins = kMaxN / 2 + 1;
inline int fftSizeOf (int choiceIdx) noexcept { static const int s[] = { 1024, 2048, 4096 }; return s[std::clamp (choiceIdx, 0, 2)]; }
inline float rnd01 (uint32_t& s) noexcept { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float) (s >> 8) * (1.0f / 16777216.0f); }
inline float wrapPi (float x) noexcept { x = std::fmod (x + kPi, kTwoPi); if (x < 0) x += kTwoPi; return x - kPi; }

const std::vector<float>& hann (int N)
{
    static const std::array<std::vector<float>, 3> w = []
    {
        std::array<std::vector<float>, 3> r;
        for (int i = 0; i < 3; ++i)
        {
            const int n = 1024 << i;
            r[(size_t) i].resize ((size_t) n);
            for (int k = 0; k < n; ++k) r[(size_t) i][(size_t) k] = 0.5f - 0.5f * std::cos (kTwoPi * (float) k / (float) n);
        }
        return r;
    }();
    return w[N == 1024 ? 0 : (N == 2048 ? 1 : 2)];
}

// smoothed spectral envelope (log domain moving average whose width grows with frequency)
void envelopeOf (const float* mag, int bins, float widthOct, float* env, float* scratchLog)
{
    for (int k = 0; k < bins; ++k) scratchLog[k] = std::log (mag[k] + 1.0e-9f);
    // prefix sums for O(1) window averages
    static thread_local std::vector<double> pre (kMaxBins + 1);
    pre[0] = 0;
    for (int k = 0; k < bins; ++k) pre[(size_t) k + 1] = pre[(size_t) k] + scratchLog[k];
    const float f = std::exp2 (widthOct * 0.5f) - 1.0f;
    for (int k = 0; k < bins; ++k)
    {
        const int half = std::max (1, (int) ((float) k * f));
        const int a = std::max (0, k - half), b = std::min (bins - 1, k + half);
        env[k] = std::exp ((float) ((pre[(size_t) b + 1] - pre[(size_t) a]) / (double) (b - a + 1)));
    }
}

//------------------------------------------------------------------------------
// STFT engine: up to 2 inputs, 3 outputs, stereo
struct Stft
{
    static constexpr int kIn = 2, kOut = 3;
    std::vector<float> inR[kIn][2], outR[kOut][2];
    int w = 0, hopCnt = 0, N = 0;
    long frames = 0;
    void init()
    {
        for (auto& a : inR) for (auto& b : a) b.assign (kMaxN, 0.0f);
        for (auto& a : outR) for (auto& b : a) b.assign (kMaxN, 0.0f);
        w = hopCnt = 0; N = 0; frames = 0;
    }
    void reset (int n)
    {
        for (auto& a : inR) for (auto& b : a) std::fill (b.begin(), b.end(), 0.0f);
        for (auto& a : outR) for (auto& b : a) std::fill (b.begin(), b.end(), 0.0f);
        w = hopCnt = 0; N = n; frames = 0;
    }
};

struct FrameIO
{
    int N = 2048, bins = 1025, hop = 512, ch = 0, sample = 0;
    cpx* X[Stft::kIn] {};       // analysis spectra (bins 0 .. N/2 valid)
    cpx* Y[Stft::kOut] {};      // synthesis spectra (fill bins 0 .. N/2)
};

// Runs the STFT over one block. in[k][ch] / out[o][ch]; output 0 is mixed with the latency-aligned input 0.
// frame (FrameIO&) is called once per hop and channel; pre (int sample) once per hop before the channels.
template <class Frame, class Pre>
void runStft (Stft& s, int N, int nIn, int nOut, int chans, const float* const ins[][2], float* const outs[][2], int n,
              float mix, float outGain, Frame&& frame, Pre&& pre)
{
    if (s.N != N) s.reset (N);
    const int hop = N / 4, bins = N / 2 + 1;
    const float* wnd = hann (N).data();
    static thread_local std::vector<cpx> bx[Stft::kIn], by[Stft::kOut];
    for (auto& b : bx) if ((int) b.size() < kMaxN) b.resize (kMaxN);
    for (auto& b : by) if ((int) b.size() < kMaxN) b.resize (kMaxN);
    const auto& fft = FFT::get (N);
    const float norm = 1.0f / ((float) N * 1.5f);
    for (int i = 0; i < n; ++i)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            const float dry = s.inR[0][ch][(size_t) s.w];
            for (int k = 0; k < nIn; ++k) s.inR[k][ch][(size_t) s.w] = ins[k][ch][i];
            for (int o = 0; o < nOut; ++o)
            {
                const float wet = s.outR[o][ch][(size_t) s.w];
                s.outR[o][ch][(size_t) s.w] = 0.0f;
                outs[o][ch][i] = (o == 0 ? dry * (1.0f - mix) + wet * mix : wet) * outGain;
            }
        }
        s.w = (s.w + 1) % N;
        if (++s.hopCnt < hop) continue;
        s.hopCnt = 0;
        ++s.frames;
        pre (i);
        for (int ch = 0; ch < chans; ++ch)
        {
            FrameIO io; io.N = N; io.bins = bins; io.hop = hop; io.ch = ch; io.sample = i;
            for (int k = 0; k < nIn; ++k)
            {
                auto* b = bx[k].data();
                const auto& r = s.inR[k][ch];
                for (int t = 0; t < N; ++t) b[t] = { r[(size_t) ((s.w + t) % N)] * wnd[t], 0.0f };
                fft.perform (b, false);
                io.X[k] = b;
            }
            for (int o = 0; o < nOut; ++o) { std::fill (by[o].begin(), by[o].begin() + N, cpx {}); io.Y[o] = by[o].data(); }
            frame (io);
            for (int o = 0; o < nOut; ++o)
            {
                auto* y = by[o].data();
                y[0] = { y[0].real(), 0.0f }; y[N / 2] = { y[N / 2].real(), 0.0f };
                for (int k = 1; k < N / 2; ++k) { if (! std::isfinite (y[k].real()) || ! std::isfinite (y[k].imag())) y[k] = {}; y[N - k] = std::conj (y[k]); }
                fft.perform (y, true);
                auto& r = s.outR[o][ch];
                for (int t = 0; t < N; ++t) r[(size_t) ((s.w + t) % N)] += y[t].real() * wnd[t] * norm;
            }
        }
        if (chans == 1)
            for (int o = 0; o < nOut; ++o)
                for (int t = 0; t < N; ++t) s.outR[o][1][(size_t) t] = s.outR[o][0][(size_t) t];
    }
}

// base: per-voice STFT state + common parameters (FFT size, mix, output) at fixed indices from the node
template <class Extra>
struct FftNodeBase : Node
{
    struct S { Stft st; Extra x; };
    VoiceSlots<S> slots;
    int pSize = 0, pMix = 0, pOut = 0;
    explicit FftNodeBase (const NodeSpec& sp) : Node (sp)
    {
        for (int i = 0; i < (int) sp.params.size(); ++i)
        {
            if (sp.params[(size_t) i].name == "FFT Size") pSize = i;
            if (sp.params[(size_t) i].name == "Mix") pMix = i;
            if (sp.params[(size_t) i].name == "Output") pOut = i;
        }
    }
    void prepare (float s) override { Node::prepare (s); slots.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { slots.ensure (n, [] (S& v, int) { v.st.init(); v.x.init(); }); }
    float latencySamples() const override { return (float) fftSizeOf (pi (pSize)); }
    int N() const noexcept { return fftSizeOf (pi (pSize)); }
    float mixV() const noexcept { return pMix > 0 ? clampf (p (pMix), 0.0f, 1.0f) : 1.0f; }
    float outV() const noexcept { return pOut > 0 ? dbToGain (p (pOut)) : 1.0f; }
    // passes audio through (delayed by nothing) when the voice has no state yet
    bool passThrough (const Ctx& c, const float* const* in, float* const* out, int nOuts)
    {
        if (slots.get (c.voice) != nullptr) return false;
        for (int o = 0; o < nOuts; ++o) for (int ch = 0; ch < 2; ++ch)
            if (o == 0) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (0, ch)); else std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f);
        return true;
    }
};

std::vector<ParamSpec> tailParams (bool withMix = true)
{
    std::vector<ParamSpec> v;
    if (withMix) v.push_back (prm ("Mix", 0, 1, 1));
    v.push_back (choice ("FFT Size", { "1024", "2048", "4096" }, 1));
    v.push_back (prm ("Output", -24, 24, 0, "dB"));
    return v;
}
} // namespace

//==============================================================================
// Spectral Denoise
namespace
{
struct DenoiseX
{
    std::vector<float> prof[2], gain[2], learnSum[2], minTrack[2], smooth[2], pw[2];
    long learnFrames = 0, frames = 0; bool learned = false;
    void init()
    {
        for (int c = 0; c < 2; ++c) { prof[c].assign (kMaxBins, 0.0f); gain[c].assign (kMaxBins, 1.0f); learnSum[c].assign (kMaxBins, 0.0f);
                                      minTrack[c].assign (kMaxBins, -1.0f); smooth[c].assign (kMaxBins, 0.0f); pw[c].assign (kMaxBins, 0.0f); }
        learnFrames = 0; frames = 0; learned = false;
    }
};
// median of mag over k-r .. k+r (narrow peaks - tones - do not lift it, broadband noise does)
inline void medianAcross (const float* mag, int bins, int r, float* out) noexcept
{
    float tmp[64];
    for (int k = 0; k < bins; ++k)
    {
        int m = 0;
        for (int j = k - r; j <= k + r; ++j) tmp[m++] = mag[std::clamp (j, 0, bins - 1)];
        std::nth_element (tmp, tmp + m / 2, tmp + m);
        out[k] = tmp[m / 2];
    }
}
}
struct SpectralDenoiseNode : FftNodeBase<DenoiseX>
{
    enum { pThresh, pReduce, pAdaptive, pSmooth, pFreqSmooth, pLearn, pTilt };
    using FftNodeBase::FftNodeBase;
    int lastN = 0;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (passThrough (c, in, out, 2)) return;
        auto& S = *slots.get (c.voice);
        auto& X = S.x;
        const int N = this->N();
        if (S.st.N != N) X.init();
        const float thr = dbToGain (p (pThresh)), floorG = dbToGain (-p (pReduce));
        const float adapt = clampf (p (pAdaptive), 0.0f, 1.0f), sm = clampf (p (pSmooth), 0.0f, 0.98f), fs = clampf (p (pFreqSmooth), 0.0f, 1.0f);
        const float tilt = p (pTilt);
        const bool learnParam = pi (pLearn) == 1;
        const float* ins[2][2] = { { SG_IN (0, 0), SG_IN (0, 1) }, { SG_IN (1, 0), SG_IN (1, 1) } };
        float* const outs[2][2] = { { SG_OUT (0, 0), SG_OUT (0, 1) }, { SG_OUT (1, 0), SG_OUT (1, 1) } };
        static thread_local std::vector<float> mag (kMaxBins), g (kMaxBins), med (kMaxBins);
        bool learning = false;
        runStft (S.st, N, 1, 2, 2, ins, outs, c.n, mixV(), outV(), [&] (FrameIO& io)
        {
            const int ch = io.ch, bins = io.bins;
            auto* x = io.X[0];
            for (int k = 0; k < bins; ++k) mag[(size_t) k] = std::abs (x[k]);
            auto& prof = X.prof[ch]; auto& mt = X.minTrack[ch];
            if (learning)
            {
                for (int k = 0; k < bins; ++k) X.learnSum[ch][(size_t) k] += mag[(size_t) k];
                if (X.learnFrames >= 4)   // the profile follows while learning
                    for (int k = 0; k < bins; ++k) prof[(size_t) k] = X.learnSum[ch][(size_t) k] / (float) X.learnFrames;
            }
            // adaptive noise floor: median across frequency (ignores tones), smoothed over time,
            // then minimum-tracked (falls at once, rises ~3 dB/s): speech / music peaks do not lift it
            medianAcross (mag.data(), bins, 12, med.data());
            auto& sm2 = X.smooth[ch];
            const float rise = std::exp2 (1.0f * (float) io.hop / c.sr);       // +6 dB / s
            const bool startUp = X.frames < (long) (0.4f * c.sr / (float) io.hop);    // first 0.4 s: follow directly
            for (int k = 0; k < bins; ++k)
            {
                sm2[(size_t) k] = startUp && X.frames < 3 ? med[(size_t) k] * 1.06f : sm2[(size_t) k] * 0.8f + med[(size_t) k] * 1.06f * 0.2f;   // median of |noise| ~ 0.94 x mean
                mt[(size_t) k] = (mt[(size_t) k] < 0.0f || startUp) ? sm2[(size_t) k] : std::min (sm2[(size_t) k], mt[(size_t) k] * rise + 1.0e-12f);
            }
            if (ch == 0) ++X.frames;
            auto& PW = X.pw[ch];
            for (int k = 0; k < bins; ++k)
            {
                const bool haveProfile = X.learned || X.learnFrames >= 4;
                const float pr = haveProfile ? prof[(size_t) k] * (1.0f - adapt) + mt[(size_t) k] * adapt : mt[(size_t) k];
                const float tg = std::exp2 (tilt * std::log2 (std::max (1.0f, (float) k) / (float) bins * 16.0f) / 6.0f);   // dB/oct around 1/16 Nyquist
                const float noise = pr * thr * tg;
                const float m = mag[(size_t) k] + 1.0e-12f;
                PW[(size_t) k] = PW[(size_t) k] * 0.5f + m * m * 0.5f;                // short power smoothing: fewer random noise peaks get through
                const float snr = std::min (m * m, PW[(size_t) k]) / (noise * noise + 1.0e-20f);
                float gg = snr / (1.0f + snr);                                      // Wiener-style gain
                gg = gg * gg * (3.0f - 2.0f * gg);                                  // a softer knee
                g[(size_t) k] = std::max (floorG, gg);
            }
            if (fs > 0.0f)
                for (int k = 1; k + 1 < bins; ++k)
                    g[(size_t) k] = g[(size_t) k] * (1.0f - fs * 0.66f) + (g[(size_t) k - 1] + g[(size_t) k + 1]) * fs * 0.33f;
            auto& gs = X.gain[ch];
            for (int k = 0; k < bins; ++k)
            {
                // fast attack (gain up), smoothed release: avoids "musical noise"
                const float a = g[(size_t) k] > gs[(size_t) k] ? sm * 0.5f : sm;
                gs[(size_t) k] = gs[(size_t) k] * a + g[(size_t) k] * (1.0f - a);
                io.Y[0][k] = x[k] * gs[(size_t) k];
                io.Y[1][k] = x[k] * (1.0f - gs[(size_t) k]);
            }
        },
        [&] (int i)
        {
            const bool want = learnParam || SG_IN (1, 0)[i] > 0.5f;
            if (want) { if (! learning && X.learnFrames == 0) for (int ch = 0; ch < 2; ++ch) std::fill (X.learnSum[ch].begin(), X.learnSum[ch].end(), 0.0f); ++X.learnFrames; }
            else if (X.learnFrames > 0)
            {
                for (int ch = 0; ch < 2; ++ch) for (int k = 0; k < kMaxBins; ++k) X.prof[ch][(size_t) k] = X.learnSum[ch][(size_t) k] / (float) X.learnFrames;
                X.learned = X.learnFrames >= 4; X.learnFrames = 0;
            }
            learning = want;
        });
        displayValue.store (X.learned ? 1.0f : (learning ? 0.5f : 0.0f), std::memory_order_relaxed);
    }
};

//==============================================================================
// Spectral Pitch (phase vocoder)
namespace
{
struct PitchX
{
    std::vector<float> lastPh[2], outPh[2];
    void init() { for (int c = 0; c < 2; ++c) { lastPh[c].assign (kMaxBins, 0.0f); outPh[c].assign (kMaxBins, 0.0f); } }
};
}
// Phase-locked vocoder (peak shifting, after Laroche & Dolson): every spectral peak moves with the bins around it,
// so the window shape and the phase relations inside a peak survive -> clean, un-phasy shifts
struct SpectralPitchNode : FftNodeBase<PitchX>
{
    enum { pPitch, pFine, pShiftHz, pFormant, pFormantShift };
    using FftNodeBase::FftNodeBase;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (passThrough (c, in, out, 1)) return;
        auto& S = *slots.get (c.voice);
        auto& X = S.x;
        const int N = this->N();
        if (S.st.N != N) X.init();
        const float* ins[1][2] = { { SG_IN (0, 0), SG_IN (0, 1) } };
        float* const outs[1][2] = { { SG_OUT (0, 0), SG_OUT (0, 1) } };
        static thread_local std::vector<float> mag (kMaxBins), ph (kMaxBins), freq (kMaxBins), env (kMaxBins), lg (kMaxBins), gainT (kMaxBins);
        static thread_local std::vector<int> peaks (kMaxBins), owner (kMaxBins), shiftQ (kMaxBins), border (kMaxBins);
        static thread_local std::vector<cpx> acc (kMaxBins);
        float ratio = 1.0f, shiftBins = 0.0f;
        const bool preserve = pi (pFormant) == 1;
        const float fShift = std::exp2 (p (pFormantShift) / 12.0f);
        runStft (S.st, N, 1, 1, 2, ins, outs, c.n, mixV(), outV(), [&] (FrameIO& io)
        {
            const int bins = io.bins, ch = io.ch;
            const float expct = kTwoPi * (float) io.hop / (float) N;
            auto* x = io.X[0];
            float mx = 0;
            for (int k = 0; k < bins; ++k)
            {
                mag[(size_t) k] = std::abs (x[k]); mx = std::max (mx, mag[(size_t) k]);
                ph[(size_t) k] = std::arg (x[k]);
                const float d = wrapPi (ph[(size_t) k] - X.lastPh[ch][(size_t) k] - (float) k * expct);
                X.lastPh[ch][(size_t) k] = ph[(size_t) k];
                freq[(size_t) k] = (float) k + d / expct;           // true frequency in bins
            }
            // peaks and their regions (each bin belongs to the nearest peak; borders at the minima)
            int np = 0;
            const float floorM = mx * 1.0e-5f;
            for (int k = 2; k + 2 < bins; ++k)
            {
                const float m = mag[(size_t) k];
                if (m > floorM && m > mag[(size_t) k - 1] && m >= mag[(size_t) k + 1] && m > mag[(size_t) k - 2] && m >= mag[(size_t) k + 2]) peaks[(size_t) np++] = k;
            }
            std::fill (acc.begin(), acc.begin() + bins, cpx {});
            if (np > 0)
            {
                for (int q = 0; q + 1 < np; ++q)
                {
                    // border between a peak and the next: the lowest bin between them
                    int mn = peaks[(size_t) q];
                    for (int j = peaks[(size_t) q]; j <= peaks[(size_t) q + 1]; ++j) if (mag[(size_t) j] < mag[(size_t) mn]) mn = j;
                    border[(size_t) q] = mn;
                }
                int pi_ = 0;
                for (int k = 0; k < bins; ++k)
                {
                    while (pi_ + 1 < np && k > border[(size_t) pi_]) ++pi_;
                    owner[(size_t) k] = pi_;
                }
                // target phase of each peak: the previous output phase at the target + the new frequency's advance
                for (int q = 0; q < np; ++q)
                {
                    const int pk = peaks[(size_t) q];
                    const float nf = freq[(size_t) pk] * ratio + shiftBins;
                    const int tp = (int) std::lround (nf);
                    if (tp <= 0 || tp >= bins - 1) { shiftQ[(size_t) q] = 1 << 20; continue; }
                    const float phT = wrapPi (X.outPh[ch][(size_t) tp] + nf * expct);
                    gainT[(size_t) q] = phT - ph[(size_t) pk];          // rotation applied to the whole peak region
                    shiftQ[(size_t) q] = tp - pk;
                }
                for (int k = 0; k < bins; ++k)
                {
                    const int q = owner[(size_t) k];
                    if (shiftQ[(size_t) q] == (1 << 20)) continue;
                    const int t = k + shiftQ[(size_t) q];
                    if (t <= 0 || t >= bins) continue;
                    acc[(size_t) t] += std::polar (mag[(size_t) k], ph[(size_t) k] + gainT[(size_t) q]);
                }
            }
            if ((preserve || fShift != 1.0f) && np > 0)
            {
                // spectral envelope through the peaks (log-linear between them, flat beyond the ends): follows formants of
                // harmonic sounds and stays flat for a single partial. Correction: preserve = the original envelope at the
                // output frequency, else the shifted one; then the formant shift. Limited to +-18 dB.
                int prev = -1;
                for (int q = 0; q < np; ++q)
                {
                    const int pk = peaks[(size_t) q];
                    if (mag[(size_t) pk] < mx * 1.0e-4f) continue;
                    const float lv = std::log (mag[(size_t) pk] + 1.0e-12f);
                    if (prev < 0) for (int k = 0; k <= pk; ++k) lg[(size_t) k] = lv;
                    else
                    {
                        const float l0 = lg[(size_t) prev];
                        for (int k = prev + 1; k <= pk; ++k) lg[(size_t) k] = l0 + (lv - l0) * (float) (k - prev) / (float) (pk - prev);
                    }
                    prev = pk;
                }
                if (prev < 0) { prev = 0; lg[0] = 0.0f; }
                for (int k = prev + 1; k < bins; ++k) lg[(size_t) k] = lg[(size_t) prev];
                for (int k = 0; k < bins; ++k) env[(size_t) k] = std::exp (lg[(size_t) k]);
                auto at = [&] (float b) { b = clampf (b, 0.0f, (float) (bins - 1)); const int i0 = (int) b; const float f = b - (float) i0; return env[(size_t) i0] * (1.0f - f) + env[(size_t) std::min (bins - 1, i0 + 1)] * f; };
                for (int t = 0; t < bins; ++t)
                {
                    const float srcShifted = ((float) t - shiftBins) / ratio;
                    const float src = (preserve ? (float) t : srcShifted) / fShift;
                    acc[(size_t) t] *= clampf (at (src) / (at (srcShifted) + 1.0e-12f), 0.125f, 8.0f);
                }
            }
            for (int t = 0; t < bins; ++t)
            {
                io.Y[0][t] = acc[(size_t) t];
                X.outPh[ch][(size_t) t] = std::abs (acc[(size_t) t]) > 0.0f ? std::arg (acc[(size_t) t]) : wrapPi (X.outPh[ch][(size_t) t] + (float) t * expct);
            }
        },
        [&] (int i)
        {
            ratio = std::exp2 ((SG_IN (1, 0)[i] + p (pFine) / 100.0f) / 12.0f);
            shiftBins = SG_IN (2, 0)[i] * (float) N / c.sr;
        });
    }
};

//==============================================================================
// Spectral Delay
namespace
{
struct DelayX
{
    int frames = 0, pos = 0;
    std::vector<cpx> line[2];          // [frame * kMaxBins + bin]
    std::vector<uint16_t> spread;
    uint32_t rng = 0x1234567u;
    void init()
    {
        frames = 400; pos = 0;
        for (auto& l : line) l.assign ((size_t) frames * kMaxBins, cpx {});
        spread.resize (kMaxBins);
        for (auto& s : spread) s = (uint16_t) (rnd01 (rng) * 65535.0f);
    }
};
}
struct SpectralDelayNode : FftNodeBase<DelayX>
{
    enum { pTime, pTilt, pSpread, pFeedback, pDamp, pFreeze };
    using FftNodeBase::FftNodeBase;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (passThrough (c, in, out, 1)) return;
        auto& S = *slots.get (c.voice);
        auto& X = S.x;
        const int N = this->N();
        if (S.st.N != N) { for (auto& l : X.line) std::fill (l.begin(), l.end(), cpx {}); X.pos = 0; }
        const float* ins[1][2] = { { SG_IN (0, 0), SG_IN (0, 1) } };
        float* const outs[1][2] = { { SG_OUT (0, 0), SG_OUT (0, 1) } };
        float timeMs = p (pTime);
        bool freeze = false;
        const float tilt = clampf (p (pTilt), -1.0f, 1.0f), spread = clampf (p (pSpread), 0.0f, 1.0f);
        const float fb = clampf (p (pFeedback), 0.0f, 0.98f), damp = clampf (p (pDamp), 0.0f, 1.0f);
        runStft (S.st, N, 1, 1, 2, ins, outs, c.n, mixV(), outV(), [&] (FrameIO& io)
        {
            const int bins = io.bins, ch = io.ch;
            const float hopMs = 1000.0f * (float) io.hop / c.sr;
            auto& L = X.line[ch];
            const int wpos = X.pos;
            for (int k = 0; k < bins; ++k)
            {
                const float rel = (float) k / (float) (bins - 1);
                float d = timeMs * std::exp2 (tilt * 2.0f * (rel - 0.5f) * 2.0f);          // up to 2 octaves of delay spread across the spectrum
                d *= 1.0f + spread * ((float) X.spread[(size_t) k] / 65535.0f * 2.0f - 1.0f) * 0.9f;
                const int df = std::clamp ((int) std::lround (d / hopMs), 1, X.frames - 1);
                const int rpos = (wpos - df + X.frames) % X.frames;
                const cpx delayed = L[(size_t) rpos * kMaxBins + (size_t) k];
                const float dk = 1.0f - damp * rel * 0.9f;
                const cpx w = freeze ? delayed : io.X[0][k] + delayed * (fb * dk);
                L[(size_t) wpos * kMaxBins + (size_t) k] = w;
                io.Y[0][k] = delayed;
            }
        },
        [&] (int i)
        {
            timeMs = clampf (SG_IN (1, 0)[i], 10.0f, 4000.0f);
            freeze = pi (pFreeze) == 1 || SG_IN (2, 0)[i] > 0.5f;
            X.pos = (X.pos + 1) % X.frames;
        });
    }
};

//==============================================================================
// Spectral Morph (two inputs)
namespace
{
struct MorphX
{
    std::vector<float> envA[2], envB[2], lgs;
    void init() { for (int c = 0; c < 2; ++c) { envA[c].assign (kMaxBins, 0.0f); envB[c].assign (kMaxBins, 0.0f); } lgs.assign (kMaxBins, 0.0f); }
};
}
struct SpectralMorphNode : FftNodeBase<MorphX>
{
    enum { pMorph, pMode, pRes, pSmooth };
    using FftNodeBase::FftNodeBase;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (passThrough (c, in, out, 1)) return;
        auto& S = *slots.get (c.voice);
        auto& X = S.x;
        const int N = this->N();
        const float* ins[2][2] = { { SG_IN (0, 0), SG_IN (0, 1) }, { SG_IN (1, 0), SG_IN (1, 1) } };
        float* const outs[1][2] = { { SG_OUT (0, 0), SG_OUT (0, 1) } };
        const int mode = pi (pMode);
        const float res = clampf (p (pRes), 0.05f, 3.0f), sm = clampf (p (pSmooth), 0.0f, 0.95f);
        float t = p (pMorph);
        static thread_local std::vector<float> mA (kMaxBins), mB (kMaxBins), eA (kMaxBins), eB (kMaxBins), lg (kMaxBins), bS (kMaxBins);
        runStft (S.st, N, 2, 1, 2, ins, outs, c.n, mixV(), outV(), [&] (FrameIO& io)
        {
            const int bins = io.bins, ch = io.ch;
            auto* a = io.X[0]; auto* b = io.X[1]; auto* y = io.Y[0];
            for (int k = 0; k < bins; ++k) { mA[(size_t) k] = std::abs (a[k]); mB[(size_t) k] = std::abs (b[k]); }
            const bool needEnv = mode == 1 || mode == 2 || mode == 4;
            if (needEnv)
            {
                envelopeOf (mA.data(), bins, res, eA.data(), lg.data());
                if (mode != 4) envelopeOf (mB.data(), bins, res, eB.data(), lg.data());
                for (int k = 0; k < bins; ++k)
                {
                    X.envA[ch][(size_t) k] = X.envA[ch][(size_t) k] * sm + eA[(size_t) k] * (1.0f - sm);
                    if (mode != 4) X.envB[ch][(size_t) k] = X.envB[ch][(size_t) k] * sm + eB[(size_t) k] * (1.0f - sm);
                }
            }
            const auto& EA = X.envA[ch]; const auto& EB = X.envB[ch];
            if (mode == 4)
            {
                // duck: B's own bins (lightly widened, linear - a single partial must count), held with the Smooth time
                const int r = std::max (1, (int) (res * 4.0f));
                for (int k = 0; k < bins; ++k)
                {
                    float m = 0; for (int j = -r; j <= r; ++j) m = std::max (m, mB[(size_t) std::clamp (k + j, 0, bins - 1)]);
                    X.envB[ch][(size_t) k] = std::max (m, X.envB[ch][(size_t) k] * sm);
                    bS[(size_t) k] = X.envB[ch][(size_t) k];
                }
            }
            for (int k = 0; k < bins; ++k)
            {
                const float ma = mA[(size_t) k], mb = mB[(size_t) k];
                cpx r;
                switch (mode)
                {
                    default:
                    case 0:   // magnitude morph (log), phase from the louder weighted side
                    {
                        const float m = std::exp ((1.0f - t) * std::log (ma + 1.0e-9f) + t * std::log (mb + 1.0e-9f));
                        const cpx dir = a[k] * (1.0f - t) / (ma + 1.0e-9f) + b[k] * t / (mb + 1.0e-9f);
                        const float dm = std::abs (dir);
                        r = dm > 1.0e-6f ? dir * (m / dm) : cpx (m, 0.0f);
                        break;
                    }
                    case 1:   // cross: A's fine structure with B's envelope
                    {
                        const float g = std::min (64.0f, std::pow (EB[(size_t) k] / (EA[(size_t) k] + 1.0e-9f), t));
                        r = a[k] * g;
                        break;
                    }
                    case 2:   // vocode: B (carrier) shaped by A's envelope
                    {
                        const float g = std::min (64.0f, EA[(size_t) k] / (EB[(size_t) k] + 1.0e-9f));
                        r = a[k] * (1.0f - t) + b[k] * g * t;
                        break;
                    }
                    case 3:   // spectral max
                        r = (ma * (1.0f - t) >= mb * t) ? a[k] : b[k];
                        break;
                    case 4:   // sidechain duck: A dips where B is loud (frequency-selective ducking)
                    {
                        const float ratio = bS[(size_t) k] / (EA[(size_t) k] + 1.0e-9f);
                        const float g = 1.0f / (1.0f + t * 4.0f * ratio * ratio);
                        r = a[k] * g;
                        break;
                    }
                    case 5:   // phase swap: A's magnitudes, B's phases
                        r = mb > 1.0e-9f ? b[k] * (ma / mb) : a[k];
                        r = a[k] * (1.0f - t) + r * t;
                        break;
                }
                y[k] = r;
            }
        },
        [&] (int i) { t = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f); });
    }
};

//==============================================================================
// Spectral Dynamics (resonance suppressor / compressor / expander)
namespace
{
struct DynX
{
    std::vector<float> g[2];
    void init() { for (auto& x : g) x.assign (kMaxBins, 1.0f); }
};
}
struct SpectralDynamicsNode : FftNodeBase<DynX>
{
    enum { pMode, pThresh, pDepth, pRatio, pSharp, pAttack, pRelease, pLow, pHigh, pDelta };
    using FftNodeBase::FftNodeBase;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (passThrough (c, in, out, 1)) return;
        auto& S = *slots.get (c.voice);
        auto& X = S.x;
        const int N = this->N();
        const float* ins[2][2] = { { SG_IN (0, 0), SG_IN (0, 1) }, { SG_IN (1, 0), SG_IN (1, 1) } };
        float* const outs[1][2] = { { SG_OUT (0, 0), SG_OUT (0, 1) } };
        const int mode = pi (pMode);
        const bool side = (connectedIns.load (std::memory_order_relaxed) & 2u) != 0;
        const float thrDb = p (pThresh), depth = p (pDepth), ratio = std::max (1.0f, p (pRatio));
        const float sharp = clampf (p (pSharp), 0.0f, 1.0f);
        const float lo = p (pLow), hi = std::max (lo + 1.0f, p (pHigh));
        const bool delta = pi (pDelta) == 1;
        static thread_local std::vector<float> mag (kMaxBins), side_ (kMaxBins), env (kMaxBins), lg (kMaxBins);
        float reduceSum = 0; int reduceCnt = 0;
        runStft (S.st, N, 2, 1, 2, ins, outs, c.n, mixV(), outV(), [&] (FrameIO& io)
        {
            const int bins = io.bins, ch = io.ch;
            const float hopS = (float) io.hop / c.sr;
            const float aC = std::exp (-hopS / std::max (0.0005f, p (pAttack) * 0.001f)), rC = std::exp (-hopS / std::max (0.001f, p (pRelease) * 0.001f));
            auto* x = io.X[0];
            for (int k = 0; k < bins; ++k) { mag[(size_t) k] = std::abs (x[k]); side_[(size_t) k] = side ? std::abs (io.X[1][k]) : mag[(size_t) k]; }
            if (mode == 0) envelopeOf (side_.data(), bins, 0.15f + (1.0f - sharp) * 1.6f, env.data(), lg.data());
            const float maxCut = dbToGain (-depth);
            const float norm = 2.0f / (float) N;
            auto& G = X.g[ch];
            for (int k = 0; k < bins; ++k)
            {
                const float hz = (float) k * c.sr / (float) N;
                float target = 1.0f;
                if (hz >= lo && hz <= hi)
                {
                    const float s = side_[(size_t) k] + 1.0e-12f;
                    if (mode == 0)
                    {
                        // resonance: how far this bin sticks out of the smoothed spectrum
                        const float exDb = 20.0f * std::log10 (s / (env[(size_t) k] + 1.0e-12f)) - thrDb * 0.5f;
                        if (exDb > 0) target = dbToGain (-exDb * (1.0f - 1.0f / ratio));
                    }
                    else
                    {
                        const float lvl = 20.0f * std::log10 (s * norm);
                        if (mode == 1 && lvl > thrDb) target = dbToGain (-(lvl - thrDb) * (1.0f - 1.0f / ratio));
                        if (mode == 2 && lvl < thrDb) target = dbToGain (-(thrDb - lvl) * (ratio - 1.0f));
                    }
                    target = std::max (target, maxCut);
                }
                const float co = target < G[(size_t) k] ? aC : rC;
                G[(size_t) k] = G[(size_t) k] * co + target * (1.0f - co);
                const float gg = G[(size_t) k];
                if (gg < 0.999f) { reduceSum += gg; ++reduceCnt; }
                io.Y[0][k] = delta ? x[k] * (1.0f - gg) : x[k] * gg;
            }
        },
        [] (int) {});
        displayValue.store (reduceCnt > 0 ? gainToDb (reduceSum / (float) reduceCnt) : 0.0f, std::memory_order_relaxed);
    }
};

//==============================================================================
// Spectral Split (tonal / transient / noise)
namespace
{
struct SplitX
{
    static constexpr int kHist = 17;
    std::vector<float> hist[2];         // [frame * kMaxBins + bin]
    int pos = 0;
    void init() { for (auto& h : hist) h.assign ((size_t) kHist * kMaxBins, 0.0f); pos = 0; }
};
}
struct SpectralSplitNode : FftNodeBase<SplitX>
{
    enum { pSep, pTonalW, pTransW, pTonalG, pTransG, pNoiseG };
    using FftNodeBase::FftNodeBase;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (passThrough (c, in, out, 3)) return;
        auto& S = *slots.get (c.voice);
        auto& X = S.x;
        const int N = this->N();
        if (S.st.N != N) X.init();
        const float* ins[1][2] = { { SG_IN (0, 0), SG_IN (0, 1) } };
        float* const outs[3][2] = { { SG_OUT (0, 0), SG_OUT (0, 1) }, { SG_OUT (1, 0), SG_OUT (1, 1) }, { SG_OUT (2, 0), SG_OUT (2, 1) } };
        const float beta = std::max (1.05f, p (pSep));
        const int hw = std::clamp (pi (pTonalW) | 1, 3, SplitX::kHist), vw = std::clamp (pi (pTransW) | 1, 3, 63);
        const float gT = dbToGain (p (pTonalG)), gP = dbToGain (p (pTransG)), gN = dbToGain (p (pNoiseG));
        static thread_local std::vector<float> mag (kMaxBins), H (kMaxBins), P (kMaxBins);
        float tmp[64];
        runStft (S.st, N, 1, 3, 2, ins, outs, c.n, 1.0f, outV(), [&] (FrameIO& io)
        {
            const int bins = io.bins, ch = io.ch;
            auto* x = io.X[0];
            auto& hist = X.hist[ch];
            const int pos = X.pos;
            for (int k = 0; k < bins; ++k) { mag[(size_t) k] = std::abs (x[k]); hist[(size_t) pos * kMaxBins + (size_t) k] = mag[(size_t) k]; }
            // horizontal median (over time) = tonal, vertical median (over frequency) = transient
            for (int k = 0; k < bins; ++k)
            {
                for (int j = 0; j < hw; ++j) tmp[j] = hist[(size_t) ((pos - j + SplitX::kHist) % SplitX::kHist) * kMaxBins + (size_t) k];
                std::nth_element (tmp, tmp + hw / 2, tmp + hw);
                H[(size_t) k] = tmp[hw / 2];
                int m = 0;
                for (int j = -vw / 2; j <= vw / 2; ++j) tmp[m++] = mag[(size_t) std::clamp (k + j, 0, bins - 1)];
                std::nth_element (tmp, tmp + m / 2, tmp + m);
                P[(size_t) k] = tmp[m / 2];
            }
            for (int k = 0; k < bins; ++k)
            {
                const float h = H[(size_t) k] + 1.0e-12f, pp = P[(size_t) k] + 1.0e-12f;
                const float mh = clampf ((h / pp - 1.0f) / (beta - 1.0f), 0.0f, 1.0f);
                const float mp = clampf ((pp / h - 1.0f) / (beta - 1.0f), 0.0f, 1.0f);
                const float mr = std::max (0.0f, 1.0f - mh - mp);
                io.Y[0][k] = x[k] * (mh * gT);
                io.Y[1][k] = x[k] * (mp * gP);
                io.Y[2][k] = x[k] * (mr * gN);
            }
        },
        [&] (int) { X.pos = (X.pos + 1) % SplitX::kHist; });
    }
};

//==============================================================================
// Spectral Smear (blur / freeze / scatter / sparse / shimmer)
namespace
{
struct SmearX
{
    std::vector<float> mag[2], frz[2], ph[2];
    bool frozen = false;
    float fMax[2] {};
    uint32_t rng = 0xbeefu;
    void init() { for (int c = 0; c < 2; ++c) { mag[c].assign (kMaxBins, 0.0f); frz[c].assign (kMaxBins, 0.0f); ph[c].assign (kMaxBins, 0.0f); fMax[c] = 0; } frozen = false; }
};
}
struct SpectralSmearNode : FftNodeBase<SmearX>
{
    enum { pBlur, pFreeze, pPhase, pScatter, pSparse, pShimmer, pTilt };
    using FftNodeBase::FftNodeBase;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (passThrough (c, in, out, 1)) return;
        auto& S = *slots.get (c.voice);
        auto& X = S.x;
        const int N = this->N();
        if (S.st.N != N) X.init();
        const float* ins[1][2] = { { SG_IN (0, 0), SG_IN (0, 1) } };
        float* const outs[1][2] = { { SG_OUT (0, 0), SG_OUT (0, 1) } };
        float blur = 0; bool freeze = false;
        const float phR = clampf (p (pPhase), 0.0f, 1.0f), scat = clampf (p (pScatter), 0.0f, 1.0f), sparse = clampf (p (pSparse), 0.0f, 0.99f);
        const float shim = clampf (p (pShimmer), 0.0f, 1.0f), tilt = p (pTilt);
        static thread_local std::vector<float> m (kMaxBins), m2 (kMaxBins), sorted (kMaxBins);
        runStft (S.st, N, 1, 1, 2, ins, outs, c.n, mixV(), outV(), [&] (FrameIO& io)
        {
            const int bins = io.bins, ch = io.ch;
            const float expct = kTwoPi * (float) io.hop / (float) N;
            auto* x = io.X[0];
            auto& M = X.mag[ch]; auto& F = X.frz[ch]; auto& PH = X.ph[ch];
            // the moment freeze switches on, hold what plays now (and keep catching while nothing was caught yet)
            const bool capture = freeze && (! X.frozen || X.fMax[ch] < 1.0e-4f);
            if (ch == 1) X.frozen = freeze;
            if (capture) X.fMax[ch] = 0.0f;
            for (int k = 0; k < bins; ++k)
            {
                const float a = std::abs (x[k]);
                if (capture) { F[(size_t) k] = std::max (M[(size_t) k], a); X.fMax[ch] = std::max (X.fMax[ch], F[(size_t) k]); }
                M[(size_t) k] = a > M[(size_t) k] ? M[(size_t) k] * blur * 0.6f + a * (1.0f - blur * 0.6f) : M[(size_t) k] * blur + a * (1.0f - blur);
                if (! freeze) F[(size_t) k] = M[(size_t) k];
                m[(size_t) k] = freeze ? F[(size_t) k] : M[(size_t) k];
            }
            if (scat > 0.0f)
            {
                for (int k = 0; k < bins; ++k) m2[(size_t) k] = m[(size_t) std::clamp (k + (int) ((rnd01 (X.rng) * 2.0f - 1.0f) * scat * 12.0f), 0, bins - 1)];
                std::copy (m2.begin(), m2.begin() + bins, m.begin());
            }
            if (sparse > 0.0f)
            {
                std::copy (m.begin(), m.begin() + bins, sorted.begin());
                const int keep = std::max (1, (int) ((float) bins * (1.0f - sparse)));
                std::nth_element (sorted.begin(), sorted.begin() + (bins - keep), sorted.begin() + bins);
                const float thr = sorted[(size_t) (bins - keep)];
                for (int k = 0; k < bins; ++k) if (m[(size_t) k] < thr) m[(size_t) k] = 0.0f;
            }
            if (shim > 0.0f)
                for (int k = bins - 1; k >= 2; --k) m[(size_t) k] += m[(size_t) (k / 2)] * shim * 0.7f;
            for (int k = 0; k < bins; ++k)
            {
                const float tg = tilt != 0.0f ? std::exp2 (tilt / 6.0f * std::log2 (std::max (1.0f, (float) k) / ((float) bins / 16.0f))) : 1.0f;
                float ph;
                if (freeze || phR > 0.0f)
                {
                    PH[(size_t) k] = wrapPi (PH[(size_t) k] + (float) k * expct + (rnd01 (X.rng) * 2.0f - 1.0f) * kPi * (freeze ? std::max (phR, 0.15f) : phR));
                    ph = freeze ? PH[(size_t) k] : (1.0f - phR) * std::arg (x[k]) + phR * PH[(size_t) k];
                }
                else { ph = std::arg (x[k]); PH[(size_t) k] = ph; }
                io.Y[0][k] = std::polar (m[(size_t) k] * tg, ph);
            }
        },
        [&] (int i)
        {
            blur = clampf (SG_IN (1, 0)[i], 0.0f, 0.995f);
            freeze = pi (pFreeze) == 1 || SG_IN (2, 0)[i] > 0.5f;
        });
    }
};

//==============================================================================
// Spectral Features (analysis -> modulation)
namespace
{
struct FeatX
{
    std::vector<float> prev;
    float cen = 60, flat = 0, loud = 0, flux = 0, peak = 60;
    void init() { prev.assign (kMaxBins, 0.0f); cen = 60; flat = loud = flux = 0; peak = 60; }
};
}
struct SpectralFeaturesNode : FftNodeBase<FeatX>
{
    enum { pSmooth };
    using FftNodeBase::FftNodeBase;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto* sp = slots.get (c.voice);
        if (sp == nullptr) { for (int o = 0; o < 6; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f); return; }
        auto& S = *sp; auto& X = S.x;
        const int N = this->N();
        const float* ins[1][2] = { { SG_IN (0, 0), SG_IN (0, 1) } };
        float through[2][kMaxBlock];
        float* const outs[1][2] = { { through[0], through[1] } };
        const float sm = clampf (p (pSmooth), 0.0f, 0.99f);
        float tc = X.cen, tf = X.flat, tl = X.loud, tx = X.flux, tp = X.peak;
        runStft (S.st, N, 1, 1, 1, ins, outs, c.n, 0.0f, 1.0f, [&] (FrameIO& io)
        {
            const int bins = io.bins;
            double sum = 0, wsum = 0, lsum = 0, flux = 0, pk = 0, energy = 0; int pki = 1;
            for (int k = 1; k < bins; ++k)
            {
                const float a = std::abs (io.X[0][k]);
                energy += (double) a * a * (k == bins - 1 ? 1.0 : 2.0);
                sum += a; wsum += a * (double) k; lsum += std::log (a + 1.0e-9);
                const float d = a - X.prev[(size_t) k]; if (d > 0) flux += d;
                X.prev[(size_t) k] = a;
                if (a > pk && k > 2) { pk = a; pki = k; }
            }
            const double mean = sum / (bins - 1);
            const float cenHz = sum > 1.0e-9 ? (float) (wsum / sum) * c.sr / (float) N : 0.0f;
            tc = cenHz > 1.0f ? 69.0f + 12.0f * std::log2 (cenHz / 440.0f) : 0.0f;
            tf = mean > 1.0e-9 ? clampf ((float) (std::exp (lsum / (bins - 1)) / mean), 0.0f, 1.0f) : 0.0f;
            const double ms = energy / ((double) N * (double) N * 0.375);          // Parseval, Hann window power
            tl = clampf ((gainToDb ((float) std::sqrt (ms)) + 72.0f) / 72.0f, 0.0f, 1.0f);
            tx = clampf ((float) (flux / (sum + 1.0e-9)), 0.0f, 1.0f);
            float fine = 0.0f;
            if (pki > 1 && pki + 1 < bins)
            {
                const float a = std::abs (io.X[0][pki - 1]), b = (float) pk, cc = std::abs (io.X[0][pki + 1]);
                const float den = a - 2.0f * b + cc;
                if (std::abs (den) > 1.0e-12f) fine = clampf (0.5f * (a - cc) / den, -0.5f, 0.5f);
            }
            const float pkHz = ((float) pki + fine) * c.sr / (float) N;
            tp = pk > 1.0e-6 ? 69.0f + 12.0f * std::log2 (pkHz / 440.0f) : X.peak;
        },
        [] (int) {});
        X.cen = X.cen * sm + tc * (1.0f - sm); X.flat = X.flat * sm + tf * (1.0f - sm); X.loud = X.loud * sm + tl * (1.0f - sm);
        X.flux = std::max (tx, X.flux * sm); X.peak = X.peak * sm + tp * (1.0f - sm);
        const float v[5] = { X.cen, X.flat, X.loud, X.flux, X.peak };
        for (int o = 0; o < 5; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, v[o]);
        for (int ch = 0; ch < 2; ++ch) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (5, ch));
        displayValue.store (X.cen, std::memory_order_relaxed);
    }
    float latencySamples() const override { return 0.0f; }
};

//==============================================================================
void registerFFTModules (Registry& r)
{
    auto withTail = [] (std::vector<ParamSpec> v, bool mix = true) { for (auto& t : tailParams (mix)) v.push_back (t); return v; };
    { auto s = mkF ("spec_denoise", "Spectral Denoise",
                    "FFT noise reduction. Learn: hold the Learn gate (or switch Learn on) over noise only, release to use that profile. "
                    "Adaptive follows the noise floor by itself (minimum statistics). Wiener-style gains with time / frequency smoothing "
                    "against 'musical noise'. Out = cleaned, Noise = what was removed.");
      s.params = withTail ({ prm ("Threshold", -20, 30, 6, "dB"), prm ("Reduction", 0, 60, 24, "dB"), prm ("Adaptive", 0, 1, 1),
                             prm ("Smooth", 0, 0.98f, 0.6f), prm ("Freq Smooth", 0, 1, 0.4f), choice ("Learn", { "Off", "Learn" }), prm ("Tilt", -6, 6, 0, "dB/oct") });
      s.ins = { pin ("In", SigType::Audio), pin ("Learn", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Noise", SigType::Audio) };
      s.defaultGlobal = true;
      reg<SpectralDenoiseNode> (r, s); }
    { auto s = mkF ("spec_pitch", "Spectral Pitch",
                    "Phase-vocoder pitch shifter (FFT): Pitch / Fine in semitones plus a linear Frequency Shift in Hz (inharmonic, metallic). "
                    "Formants: shift with the pitch, or keep them where they are (no chipmunk voices) and move them separately with Formant Shift.");
      s.params = withTail ({ prm ("Pitch", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Freq Shift", -2000, 2000, 0, "Hz"),
                             choice ("Formants", { "Shift with pitch", "Preserve" }, 1), prm ("Formant Shift", -12, 12, 0, "st") });
      s.ins = { pin ("In", SigType::Audio), pin ("Pitch", SigType::Mod, 0), pin ("Shift", SigType::Mod, 2) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<SpectralPitchNode> (r, s); }
    { auto s = mkF ("spec_delay", "Spectral Delay",
                    "Every frequency bin has its own delay: Tilt makes highs (or lows) come later, Spread scatters the bins in time. "
                    "Feedback with Damp (highs fade faster), Freeze holds the delay line. Up to 4 s.");
      s.params = withTail ({ prm ("Time", 10, 4000, 300, "ms", 0.4f), prm ("Tilt", -1, 1, 0.3f), prm ("Spread", 0, 1, 0.2f),
                             prm ("Feedback", 0, 0.98f, 0.5f), prm ("Damp", 0, 1, 0.3f), choice ("Freeze", { "Off", "On" }) });
      s.params[(size_t) 6].defV = 0.5f;           // Mix
      s.ins = { pin ("In", SigType::Audio), pin ("Time", SigType::Mod, 0), pin ("Freeze", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true; s.forceGlobal = true;
      reg<SpectralDelayNode> (r, s); }
    { auto s = mkF ("spec_morph", "Spectral Morph",
                    "Two signals in the frequency domain: Morph (log magnitudes), Cross (A with B's spectral envelope), Vocode (B carried by A's envelope), "
                    "Max (louder bin wins), Duck (A dips only where B is loud - frequency-selective sidechain) and Phase Swap (A's magnitudes, B's phases).");
      s.params = withTail ({ prm ("Morph", 0, 1, 0.5f), choice ("Mode", { "Morph", "Cross", "Vocode", "Max", "Duck", "Phase Swap" }),
                             prm ("Resolution", 0.05f, 3, 0.6f, "oct", 0.5f), prm ("Smooth", 0, 0.95f, 0.3f) });
      s.ins = { pin ("A", SigType::Audio), pin ("B", SigType::Audio), pin ("Morph", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<SpectralMorphNode> (r, s); }
    { auto s = mkF ("spec_dynamics", "Spectral Dynamics",
                    "Dynamics per FFT bin. Suppress: tames resonances that stick out of the smoothed spectrum (harsh peaks, ringing) - Sharpness sets how narrow. "
                    "Compress / Expand: per-bin compressor or expander against Threshold. Sidechain input optional. Delta = listen to what is removed.");
      s.params = withTail ({ choice ("Mode", { "Suppress", "Compress", "Expand" }), prm ("Threshold", -60, 24, 6, "dB"), prm ("Depth", 0, 48, 12, "dB"),
                             prm ("Ratio", 1, 20, 4, ":1", 0.4f), prm ("Sharpness", 0, 1, 0.6f), prm ("Attack", 0.5f, 200, 5, "ms", 0.4f),
                             prm ("Release", 5, 1000, 80, "ms", 0.4f), prm ("Low", 20, 20000, 80, "Hz", 0.3f), prm ("High", 20, 20000, 18000, "Hz", 0.3f),
                             choice ("Delta", { "Off", "On" }) });
      s.ins = { pin ("In", SigType::Audio), pin ("Side", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<SpectralDynamicsNode> (r, s); }
    { auto s = mkF ("spec_split", "Spectral Split",
                    "Separates a sound into Tonal (sustained partials), Transient (clicks, attacks, drums) and Noise (what is neither) using median "
                    "filtering of the spectrogram. The three outputs sum back to the input. Separation sets how strict the split is.");
      s.params = withTail ({ prm ("Separation", 1.1f, 8, 2, "", 0.5f), prmInt ("Tonal Width", 3, 17, 9), prmInt ("Transient Width", 3, 63, 17),
                             prm ("Tonal Gain", -60, 12, 0, "dB"), prm ("Transient Gain", -60, 12, 0, "dB"), prm ("Noise Gain", -60, 12, 0, "dB") }, false);
      s.ins = { pin ("In", SigType::Audio) };
      s.outs = { pout ("Tonal", SigType::Audio), pout ("Transient", SigType::Audio), pout ("Noise", SigType::Audio) };
      s.defaultGlobal = true;
      reg<SpectralSplitNode> (r, s); }
    { auto s = mkF ("spec_smear", "Spectral Smear",
                    "Creative FFT texture: Blur (magnitudes smeared over time), Freeze (hold the spectrum, phases keep moving), Phase scatter, "
                    "bin Scatter, Sparse (keep only the loudest bins - spectral crush) and Shimmer (octave-up copy of the spectrum).");
      s.params = withTail ({ prm ("Blur", 0, 0.995f, 0.5f), choice ("Freeze", { "Off", "On" }), prm ("Phase", 0, 1, 0), prm ("Scatter", 0, 1, 0),
                             prm ("Sparse", 0, 0.99f, 0), prm ("Shimmer", 0, 1, 0), prm ("Tilt", -6, 6, 0, "dB/oct") });
      s.ins = { pin ("In", SigType::Audio), pin ("Blur", SigType::Mod, 0), pin ("Freeze", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<SpectralSmearNode> (r, s); }
    { auto s = mkF ("spec_features", "Spectral Features",
                    "Analyses its input with an FFT and outputs modulation: Centroid (brightness, as a pitch), Flatness (0 tonal .. 1 noisy), Loudness (0..1), "
                    "Flux (onsets / change) and Peak (pitch of the loudest bin). Audio passes through unchanged.");
      s.params = { prm ("Smooth", 0, 0.99f, 0.7f), choice ("FFT Size", { "1024", "2048", "4096" }, 0) };
      s.ins = { pin ("In", SigType::Audio) };
      s.outs = { pout ("Centroid", SigType::Pitch), pout ("Flatness", SigType::Mod), pout ("Loudness", SigType::Mod), pout ("Flux", SigType::Mod),
                 pout ("Peak", SigType::Pitch), pout ("Thru", SigType::Audio) };
      s.defaultGlobal = true;
      reg<SpectralFeaturesNode> (r, s); }
}
} // namespace sg
