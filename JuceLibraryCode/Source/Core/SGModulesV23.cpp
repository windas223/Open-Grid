// =============================================================================
//  Open Grid - v23 modules (original implementations)
//    Pitch Shifter   : phase-locked vocoder with peak shifting (Laroche / Dolson style: every spectral peak
//                      moves with its region of influence, phases advance coherently), stereo-linked analysis,
//                      transient phase reset, cepstral formant keeper + formant shift; zero-latency granular mode
//    Formant Shifter : moves the spectral envelope (formants) up / down, pitch untouched; exact pass at 0
//    Band Split      : 2- to 5-band crossover splitter. Minimum phase = Linkwitz-Riley 12 / 24 / 48 / 96 dB with
//                      allpass compensation (the bands sum to a flat allpass); Linear phase = FFT bands that sum
//                      to the exactly delayed input
//    Band Merge      : sums up to 5 bands with gain, mute and solo per band (the other half of a multiband lane)
// =============================================================================
#include "SGAnalogFilters.h"
#include "SGEngine.h"
#include "SGNeuralVoice.h"
#include "SGProEQ.h"
#include <cmath>
#include <complex>
#include <algorithm>
#include <array>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }
using cpx = std::complex<float>;
inline float princarg (float x) noexcept { return x - kTwoPi * std::round (x / kTwoPi); }
inline void passThrough (const Ctx& c, const float* const* in, float* const* out) noexcept
{
    for (int ch = 0; ch < 2; ++ch) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (0, ch));
}

//==============================================================================
// PITCH SHIFTER / FORMANT SHIFTER (one spectral engine)
constexpr int kMaxN = 4096;

class PitchFormantNode : public Node
{
public:
    explicit PitchFormantNode (const NodeSpec& s) : Node (s), formantOnly (s.id == "formant_shifter") {}
    enum { pPitch, pFine, pFormant, pKeep, pTrans, pMode, pWindow, pTrack, pMix };          // Pitch Shifter
    enum { fFormant, fDetail, fWindow, fMix, fOut };                                        // Formant Shifter

    int windowN() const noexcept { return 1024 << std::clamp (pi (formantOnly ? (int) fWindow : (int) pWindow), 0, 2); }
    bool granular() const noexcept { return ! formantOnly && pi (pMode) == 1; }
    // v44: Neural Voice engine (pitch shifter Mode 3, formant shifter Engine 2)
    bool neuralMode() const noexcept
    {
        if (formantOnly) { const int e = paramIndex ("Engine"); return e >= 0 && pi (e) == 1; }
        return pi (pMode) == 2;
    }
    int paramIndex (const char* nm) const noexcept { for (int i = 0; i < numParams(); ++i) if (spec.params[(size_t) i].name == nm) return i; return -1; }
    float latencySamples() const override { return neuralMode() ? (float) (sg::neural::Voice::kW / 2 + sg::neural::Voice::kHop) : granular() ? 0.0f : (float) windowN(); }
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { const float rate = sr; st.ensure (n, [rate] (S& v, int) { v.allocate(); v.nv.prepare (rate); }); }
    void beginBlock (const GlobalInfo& g) override { Node::beginBlock (g); bank = bankPub.acquire(); }
    void collectGarbage() override { bankPub.collect(); }
    // UI thread: load / clear a neural voice model (.ognn bytes)
    bool loadNeuralModel (const std::vector<uint8_t>& bytes, const std::string& name, std::string& err)
    {
        if (bytes.empty()) { modelBytes.clear(); modelName.clear(); bankPub.publish (std::make_unique<sg::neural::Bank> (nullptr, 0)); return true; }
        auto w = sg::neural::load (bytes.data(), bytes.size(), err);
        if (! w) return false;
        modelBytes = bytes; modelName = name;
        bankPub.publish (std::make_unique<sg::neural::Bank> (w, kMaxVoices));
        return true;
    }
    const std::string& neuralModelName() const { return modelName; }
    void saveExtra (ExtraData& d) const override
    {
        if (modelBytes.empty()) return;
        d.strings["neuralModel"] = sg::neural::toBase64 (modelBytes);
        d.strings["neuralModelName"] = modelName;
    }
    void loadExtra (const ExtraData& d) override
    {
        auto it = d.strings.find ("neuralModel");
        if (it == d.strings.end()) return;
        std::string err; auto nm = d.strings.find ("neuralModelName");
        loadNeuralModel (sg::neural::fromBase64 (it->second), nm != d.strings.end() ? nm->second : std::string ("model"), err);
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        processCore (c, in, out);
        // v29.6 level compensation: pitch / formant moves change the loudness (bins crossing the band limit, envelope
        // gain, formant peaks) - the output follows the input level. The spectral modes are latent: the dry signal they
        // compare against is the same delayed copy the mix uses, so the slow RMS needs no extra alignment.
        const int lc = levelCompParam();
        lm[std::clamp (c.voice, 0, kMaxVoices - 1)].process (in[0], in[1], out[0], out[1], c.n, c.sr, lc >= 0 && pi (lc) == 1, nullptr, 0,
                                                             formantOnly ? dbToGain (p (fOut)) : 1.0f);
    }
    LevelMatch lm[kMaxVoices];
    int levelCompParam() const noexcept { for (int i = numParams() - 1; i >= 0; --i) if (spec.params[(size_t) i].name == "Level Comp") return i; return -1; }
    void processCore (const Ctx& c, const float* const* in, float* const* out)
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { passThrough (c, in, out); return; }
        S& s = *sp;
        float ratio = 1.0f, fr, mix0, mix1, outG = 1.0f, detail = 1.0f, trans = 0.0f;
        bool keep = false;
        if (formantOnly)
        {
            fr = std::exp2 (p (fFormant) / 12.0f); detail = p (fDetail);
            mix0 = smoothStart (fMix); mix1 = smoothEnd (fMix); outG = dbToGain (p (fOut));
        }
        else
        {
            float semis = p (pPitch) + p (pFine) * 0.01f;
            if (pi (pTrack) == 1) semis += SG_IN (1, 0)[0] - 60.0f;
            ratio = std::clamp (std::exp2 (semis / 12.0f), 0.25f, 4.0f);
            fr = std::exp2 (p (pFormant) / 12.0f); keep = pi (pKeep) == 1; trans = p (pTrans);
            mix0 = smoothStart (pMix); mix1 = smoothEnd (pMix);
        }
        const float inv = 1.0f / (float) std::max (1, c.n);

        if (neuralMode())
        {
            // v44 Neural Voice: DDSP-style harmonic + noise resynthesis driven by a model (or by analysis without one)
            const int bi = paramIndex ("Breath");
            const float breath = bi >= 0 ? p (bi) : 1.0f;
            const float formantF = formantOnly ? fr : (keep ? fr : fr * ratio);
            s.nv.setRunner (bank != nullptr && c.voice < (int) bank->runners.size() ? &bank->runners[(size_t) c.voice] : nullptr);
            s.nv.process (SG_IN (0, 0), SG_IN (0, 1), SG_OUT (0, 0), SG_OUT (0, 1), c.n, ratio, formantF, 1.0f, breath, mix1, true);
            if (outG != 1.0f) for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] *= outG;
            return;
        }

        if (granular())
        {
            // Hann grains of G samples, a new one every G / 2. Each grain reads the past at the new rate; it starts at
            // the delay (within one search span) whose waveform best matches the grain that is playing, so grains join
            // in phase (WSOLA-style) instead of beating.
            const int G = windowN() / 2;                                // 10 / 21 / 43 ms at 48 kHz
            const double drift = 1.0 - (double) ratio;                  // delay change per sample
            const double base = ratio > 1.0f ? (ratio - 1.0) * G + 4.0 : 4.0;
            const int span = std::min (G, (int) (0.02f * c.sr));        // search: up to one 50 Hz period
            for (int i = 0; i < c.n; ++i)
            {
                const float mix = mix0 + (mix1 - mix0) * (float) (i + 1) * inv;
                for (int ch = 0; ch < 2; ++ch) s.gbuf[ch][(size_t) s.gw] = SG_IN (0, ch)[i];
                if (--s.toNext <= 0)
                {
                    s.toNext = G / 2;
                    auto& ng = s.gr[s.nextGr]; const auto& og = s.gr[s.nextGr ^ 1];
                    int best = 0;
                    if (og.on)
                    {
                        const double po = (double) s.gw - og.d;
                        float bc = -1e30f;
                        const int C = std::min (256, G / 2);
                        for (int dl = 0; dl <= span; ++dl)
                        {
                            const double pn = (double) s.gw - (base + dl);
                            float xy = 0, yy = 1e-12f;
                            for (int j = 0; j < C; j += 2)
                            {
                                const int a = (int) po - j, b = (int) pn - j;
                                const float va = s.gbuf[0][(size_t) (a & (kG - 1))] + s.gbuf[1][(size_t) (a & (kG - 1))];
                                const float vb = s.gbuf[0][(size_t) (b & (kG - 1))] + s.gbuf[1][(size_t) (b & (kG - 1))];
                                xy += va * vb; yy += vb * vb;
                            }
                            const float sc = xy / std::sqrt (yy);
                            if (sc > bc) { bc = sc; best = dl; }
                        }
                    }
                    ng = { base + best, 0, true };
                    s.nextGr ^= 1;
                }
                float y[2] { 0, 0 };
                for (auto& g : s.gr)
                {
                    if (! g.on) continue;
                    const float w = (float) std::sin (kPiD * (double) g.age / (double) G);
                    const double pos = (double) s.gw - g.d;
                    for (int ch = 0; ch < 2; ++ch) y[ch] += w * w * readG (s.gbuf[ch], pos);
                    g.d = std::max (1.0, g.d + drift);
                    if (++g.age >= G) g.on = false;
                }
                for (int ch = 0; ch < 2; ++ch) { const float x = SG_IN (0, ch)[i]; SG_OUT (0, ch)[i] = x + (y[ch] - x) * mix; }
                s.gw = (s.gw + 1) & (kG - 1);
            }
            return;
        }

        const int N = windowN();
        if (N != s.N) s.reset (N);
        const int H = N / 4;
        for (int i = 0; i < c.n; ++i)
        {
            const float mix = mix0 + (mix1 - mix0) * (float) (i + 1) * inv;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = SG_IN (0, ch)[i];
                const float dry = s.ring[ch][(size_t) s.w];                // the input N samples ago = aligned with the wet
                s.ring[ch][(size_t) s.w] = x;
                const float wet = s.ola[ch][(size_t) s.w] * outG;
                s.ola[ch][(size_t) s.w] = 0.0f;
                SG_OUT (0, ch)[i] = dry + (wet - dry) * mix;
            }
            s.w = (s.w + 1) % N;
            if (++s.hc >= H) { s.hc = 0; frame (s, ratio, fr, keep, trans, detail, c.sr); }
        }
    }

private:
    static constexpr int kG = 1 << 15;
    struct S
    {
        int N = 0, w = 0, hc = 0; bool havePrev = false;
        std::vector<float> ring[2], ola[2], win, mag, prevMag, phS, phD, env, lgPrev, gbuf[2]; bool lgValid = false;
        std::vector<cpx> X[2], Z[2], cep;
        std::vector<int> peaks, prevPeaks, shift; std::vector<float> theta, prevTheta;
        struct Grain { double d = 4; int age = 0; bool on = false; };
        Grain gr[2]; int gw = 0, toNext = 0, nextGr = 0;
        sg::neural::Voice nv;                                   // v44
        void allocate()
        {
            for (int ch = 0; ch < 2; ++ch) { ring[ch].assign (kMaxN, 0.0f); ola[ch].assign (kMaxN, 0.0f); X[ch].assign (2 * kMaxN, {}); Z[ch].assign (2 * kMaxN, {}); gbuf[ch].assign (kG, 0.0f); }
            win.assign (kMaxN, 0.0f); mag.assign (kMaxN + 1, 0.0f); prevMag = mag; phS = mag; phD = mag; env = mag; lgPrev = mag;
            cep.assign (2 * kMaxN, {});
            peaks.reserve (kMaxN); prevPeaks.reserve (kMaxN); shift.reserve (kMaxN); theta.reserve (kMaxN); prevTheta.reserve (kMaxN);
        }
        void reset (int n)
        {
            N = n; w = 0; hc = 0; havePrev = false;
            for (int ch = 0; ch < 2; ++ch) { std::fill (ring[ch].begin(), ring[ch].end(), 0.0f); std::fill (ola[ch].begin(), ola[ch].end(), 0.0f); }
            for (int t = 0; t < N; ++t) win[(size_t) t] = 0.5f - 0.5f * std::cos (kTwoPi * (float) t / (float) N);   // periodic Hann
            std::fill (prevMag.begin(), prevMag.end(), 0.0f); lgValid = false;
            peaks.clear(); prevPeaks.clear(); theta.clear(); prevTheta.clear(); shift.clear();
        }
    };
    VoiceSlots<S> st;
    const bool formantOnly;
    RTObject<sg::neural::Bank> bankPub;
    sg::neural::Bank* bank = nullptr;
    std::vector<uint8_t> modelBytes;
    std::string modelName;

    static float readG (const std::vector<float>& b, double pos) noexcept
    {
        const double fl = std::floor (pos);
        const int i = (int) fl; const float f = (float) (pos - fl);
        auto at = [&] (int k) { return b[(size_t) (k & (kG - 1))]; };
        const float xm = at (i - 1), x0 = at (i), x1 = at (i + 1), x2 = at (i + 2);
        const float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }

    // smoothed log-magnitude envelope (real cepstrum of the 2x zero-padded spectrum, liftered below the pitch period)
    void envelope (S& s, float maxM, float detail, float sampleRate)
    {
        const int N = s.N, N2 = 2 * N, B2 = N;
        const auto& fft = FFT::get (N2);
        const float floorM = std::max (1.0e-12f, maxM * 1.0e-6f);
        for (int k = 0; k <= B2; ++k) s.cep[(size_t) k] = { std::log (s.mag[(size_t) k] + floorM), 0.0f };
        for (int k = 1; k < B2; ++k) s.cep[(size_t) (N2 - k)] = s.cep[(size_t) k];
        fft.perform (s.cep.data(), true);
        const float invN = 1.0f / (float) N2;
        const int qmin = std::max (2, (int) (sampleRate / 1000.0f)), qmax = std::min (N / 2 - 1, (int) (sampleRate / 60.0f));
        int q0 = qmin; float best = -1e9f;
        for (int q = qmin; q <= qmax; ++q) { const float v = s.cep[(size_t) q].real() * invN; if (v > best) { best = v; q0 = q; } }
        float order = best > 0.08f ? 0.7f * (float) q0 : 0.0012f * sampleRate;      // voiced: below the period; otherwise ~1.2 ms
        order = std::clamp (order * detail, 6.0f, (float) N * 0.5f);
        for (int q = 0; q < N2; ++q)
        {
            const int qq = std::min (q, N2 - q);
            const float w = (float) qq < order ? 0.5f + 0.5f * std::cos (kPi * (float) qq / order) : 0.0f;
            s.cep[(size_t) q] *= w * invN;
        }
        fft.perform (s.cep.data(), false);
        for (int k = 0; k <= B2; ++k) s.env[(size_t) k] = s.cep[(size_t) k].real();
    }
    static float envAt (const S& s, float x) noexcept
    {
        const int B2 = s.N;
        x = std::clamp (x, 0.0f, (float) B2);
        const int i = std::min ((int) x, B2 - 1); const float f = x - (float) i;
        return s.env[(size_t) i] + (s.env[(size_t) i + 1] - s.env[(size_t) i]) * f;
    }

    // one analysis / resynthesis frame. The N-sample Hann frame is zero-padded to 2N: half-bin resolution, so a moved
    // peak lands within a quarter of an original bin of its exact frequency (no level loss), and the formant filter
    // has room for its impulse response.
    void frame (S& s, float ratio, float fr, bool keep, float trans, float detail, float sampleRate)
    {
        const int N = s.N, N2 = 2 * N, B2 = N, H = N / 4;
        const auto& fft = FFT::get (N2);
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& x = s.X[ch];
            for (int t = 0; t < N; ++t) x[(size_t) t] = { s.ring[ch][(size_t) ((s.w + t) % N)] * s.win[(size_t) t], 0.0f };
            std::fill (x.begin() + N, x.begin() + N2, cpx {});
            fft.perform (x.data(), false);
        }
        float maxM = 0.0f;
        for (int k = 0; k <= B2; ++k)
        {
            const float m = std::abs (s.X[0][(size_t) k]) + std::abs (s.X[1][(size_t) k]);
            s.mag[(size_t) k] = m; maxM = std::max (maxM, m);
        }
        const bool shifting = ! formantOnly && std::abs (ratio - 1.0f) > 1.0e-6f;
        // onset peaks (energy jumped by more than the Transients threshold) restart their phase: crisp attacks,
        // while sustained partials keep their phase continuity
        const float onset = trans > 0.0f ? std::pow (10.0f, (3.0f + 15.0f * (1.0f - trans)) / 20.0f) : 1.0e30f;

        if (shifting)
        {
            s.peaks.clear();
            const float thr = maxM * 1.0e-5f;
            for (int k = 3; k <= B2 - 3; ++k)
            {
                const float m = s.mag[(size_t) k];
                if (m > thr && m > s.mag[(size_t) k - 1] && m >= s.mag[(size_t) k + 1] && m > s.mag[(size_t) k - 2] && m >= s.mag[(size_t) k + 2]) s.peaks.push_back (k);
            }
            s.theta.clear(); s.shift.clear();
            size_t pp = 0;
            for (int k0 : s.peaks)
            {
                const cpx a = s.X[0][(size_t) k0], b = s.X[1][(size_t) k0], sum = a + b, dif = a - b;
                const bool useS = std::abs (sum) >= 0.25f * (std::abs (a) + std::abs (b));
                const float ph = std::arg (useS ? sum : dif), php = useS ? s.phS[(size_t) k0] : s.phD[(size_t) k0];
                const float binW = kTwoPi * (float) k0 / (float) N2;
                const float w0 = s.havePrev ? binW + princarg (ph - php - binW * (float) H) / (float) H : binW;
                const float w1 = w0 * ratio;
                const int sh = (int) std::lround ((w1 - w0) * (float) N2 / kTwoPi);
                while (pp + 1 < s.prevPeaks.size() && std::abs (s.prevPeaks[pp + 1] - k0) <= std::abs (s.prevPeaks[pp] - k0)) ++pp;
                float th = 0.0f;
                const bool isOnset = s.havePrev && s.mag[(size_t) k0] > s.prevMag[(size_t) k0] * onset;
                if (! isOnset && pp < s.prevPeaks.size() && std::abs (s.prevPeaks[pp] - k0) <= 6)
                    th = princarg (s.prevTheta[pp] + (w1 - w0) * (float) H);
                s.theta.push_back (th); s.shift.push_back (sh);
            }
            for (int ch = 0; ch < 2; ++ch) std::fill (s.Z[ch].begin(), s.Z[ch].begin() + B2 + 1, cpx {});
            const int np = (int) s.peaks.size();
            int lo = 0;
            for (int i = 0; i < np; ++i)
            {
                int hi = B2;
                if (i + 1 < np)
                {
                    hi = s.peaks[(size_t) i] + 1;
                    for (int k = s.peaks[(size_t) i] + 1; k <= s.peaks[(size_t) i + 1]; ++k) if (s.mag[(size_t) k] < s.mag[(size_t) hi]) hi = k;
                    --hi;
                }
                const cpx rot = std::polar (1.0f, s.theta[(size_t) i]);
                const int sh = s.shift[(size_t) i];
                for (int k = std::max (lo, -sh); k <= hi && k + sh <= B2; ++k)
                    for (int ch = 0; ch < 2; ++ch) s.Z[ch][(size_t) (k + sh)] += s.X[ch][(size_t) k] * rot;
                lo = hi + 1;
            }
            s.prevPeaks = s.peaks; s.prevTheta = s.theta;
        }
        else
        {
            for (int ch = 0; ch < 2; ++ch) std::copy (s.X[ch].begin(), s.X[ch].begin() + B2 + 1, s.Z[ch].begin());
            s.prevPeaks.clear(); s.prevTheta.clear();
        }
        for (int k = 0; k <= B2; ++k)
        {
            const cpx a = s.X[0][(size_t) k], b = s.X[1][(size_t) k];
            s.phS[(size_t) k] = std::arg (a + b); s.phD[(size_t) k] = std::arg (a - b);
        }

        // formants: keep the original envelope (or move it by Formant) instead of the one the shift dragged along.
        // The correction is smoothed over two frames in the log domain (less frame-to-frame flutter).
        const bool fshift = std::abs (fr - 1.0f) > 1.0e-6f;
        if ((formantOnly && fshift) || (! formantOnly && ((keep && shifting) || fshift)))
        {
            envelope (s, maxM, detail, sampleRate);
            const float invR = 1.0f / ratio, invF = 1.0f / fr;
            for (int k = 0; k <= B2; ++k)
            {
                const float x = (float) k;
                float lg;
                if (formantOnly)  lg = envAt (s, x * invF) - envAt (s, x);
                else if (keep)    lg = envAt (s, x * invF) - envAt (s, x * invR);
                else              lg = envAt (s, x * invR * invF) - envAt (s, x * invR);
                lg = std::clamp (lg, -4.6f, 2.77f);                               // -40 .. +24 dB
                if (s.lgValid) lg = 0.5f * (lg + s.lgPrev[(size_t) k]);
                s.lgPrev[(size_t) k] = lg;
                const float g = std::exp (lg);
                s.Z[0][(size_t) k] *= g; s.Z[1][(size_t) k] *= g;
            }
            s.lgValid = true;
        }
        else s.lgValid = false;

        // resynthesis: Hann in / out, 4x overlap (sum of w^2 = 1.5); the 2N inverse holds the frame in its first N samples
        const float norm = 1.0f / (1.5f * (float) N2);
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& z = s.Z[ch];
            z[0] = { z[0].real(), 0.0f }; z[(size_t) B2] = { z[(size_t) B2].real(), 0.0f };
            for (int k = 1; k < B2; ++k) z[(size_t) (N2 - k)] = std::conj (z[(size_t) k]);
            fft.perform (z.data(), true);
            for (int t = 0; t < N; ++t) s.ola[ch][(size_t) ((s.w + t) % N)] += z[(size_t) t].real() * s.win[(size_t) t] * norm;
        }
        std::copy (s.mag.begin(), s.mag.begin() + B2 + 1, s.prevMag.begin());
        s.havePrev = true;
    }
};

//==============================================================================
// BAND SPLIT
using va::D2;
// sections of the crossovers, stereo in double precision (the 96 dB slopes at low frequencies need it)
inline D2 secLp (va::Svf& f, const va::SvfCoef& c, D2 x) noexcept { f.tick (x, c); return f.lp; }
inline D2 secHp (va::Svf& f, const va::SvfCoef& c, D2 x) noexcept { f.tick (x, c); return f.hp; }
inline D2 secAp (va::Svf& f, const va::SvfCoef& c, D2 x) noexcept { f.tick (x, c); return x - D2 (2.0) * c.k * f.bp; }
inline va::SvfCoef section (float fc, double k, float fs) noexcept
{
    va::SvfCoef c; c.set (D2 (std::tan (kPiD * std::clamp ((double) fc, 5.0, fs * 0.45) / fs)), D2 (k)); return c;
}
class BandSplitNode : public Node
{
public:
    using Node::Node;
    FloatRing spectrum { 2048 };
    const FloatRing* displayRing() const override { return &spectrum; }
    enum { pBands, pX1, pX2, pX3, pX4, pSlope, pMode, pFFT, pDrive, pSolo };
    int fftN() const noexcept { return 2048 << std::clamp (pi (pFFT), 0, 2); }
    bool linear() const noexcept { return pi (pMode) == 1; }
    float latencySamples() const override { return linear() ? (float) fftN() : 0.0f; }
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S& v, int) { v.allocate(); }); }

    // crossover frequencies, rising (each at least 5 % above the previous one)
    int crossovers (float sampleRate, float* fc) const noexcept
    {
        const int nb = std::clamp (pi (pBands), 2, spec.id == "ms_band_split" ? 4 : 5);
        for (int i = 0; i < nb - 1; ++i)
        {
            const float ceiling = sampleRate * 0.45f / std::pow (1.05f, float(nb - 2 - i));
            float f = std::clamp (p (pX1 + i), 20.0f, std::max (20.0f, ceiling));
            if (i > 0) f = std::max (f, fc[i - 1] * 1.05f);
            fc[i] = std::min (f, sampleRate * 0.45f);
        }
        return nb - 1;
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (c.voice == 0) spectrum.write (in[0], c.n);
        S* sp = st.get (c.voice);
        if (sp == nullptr) { for (int o = 0; o < 5; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f);
                             passThrough (c, in, out); return; }
        S& s = *sp;
        float fc[4] {};
        const int nx = crossovers (c.sr, fc);
        const int slope = std::clamp (pi (pSlope), 0, 3);
        const va::DriveSet drive (p (pDrive), c.sr);
        for (int o = nx + 1; o < 5; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f);
        auto applySolo = [&] {
            const int solo = pi (pSolo);
            const float a = 1.0f - std::exp (-1.0f / (0.005f * std::max (1.0f, c.sr)));
            for (int o = 0; o <= nx; ++o) {
                const float target = (solo <= 0 || solo > nx + 1 || o == solo - 1) ? 1.0f : 0.0f;
                float g = s.soloGain[o];
                for (int n = 0; n < c.n; ++n) {
                    g += a * (target - g);
                    if (std::abs (target - g) < 1.0e-5f) g = target;
                    for (int ch = 0; ch < 2; ++ch) SG_OUT (o,ch)[n] *= g;
                }
                s.soloGain[o] = g;
            }
        };
        if (linear()) { processLinear (c, s, in, out, fc, nx, slope); applySolo(); return; }
        if (s.mode != 0) { s.clearIir(); s.mode = 0; }

        // Linkwitz-Riley: every slope is a Butterworth filter run twice
        const int order = slope == 1 ? 1 : slope == 2 ? 2 : 4;
        va::SvfCoef q[4][4]; D2 G[4];
        for (int i = 0; i < nx; ++i)
        {
            if (slope == 0) { const double g = std::tan (kPiD * fc[i] / c.sr); G[i] = D2 (g / (1.0 + g)); }
            else for (int j = 0; j < order; ++j) q[i][j] = section (fc[i], 2.0 * std::cos (kPiD * (2 * j + 1) / (4.0 * order)), c.sr);
        }
        auto& z = s.iir;
        for (int n = 0; n < c.n; ++n)
        {
            D2 sig = drive.tick (s.drive, D2 (SG_IN (0, 0)[n], SG_IN (0, 1)[n])), band[5];
            for (int i = 0; i < nx; ++i)
            {
                D2 lo = sig, hi = sig;
                if (slope == 0)
                {
                    lo = z.p[i][1].lp (z.p[i][0].lp (sig, G[i]), G[i]);
                    const D2 h1 = sig - z.p[i][2].lp (sig, G[i]);
                    hi = z.p[i][3].lp (h1, G[i]) - h1;                          // LR2: inverted high side -> LP + HP = allpass
                }
                else
                    for (int j = 0; j < 2 * order; ++j) { lo = secLp (z.lp[i][j], q[i][j % order], lo); hi = secHp (z.hp[i][j], q[i][j % order], hi); }
                // lower bands get this crossover's allpass, so every band has the same phase when summed
                for (int j = 0; j < i; ++j)
                {
                    if (slope == 0) { const D2 l = z.pa[i][j].lp (band[j], G[i]); band[j] = l + l - band[j]; }
                    else for (int k = 0; k < order; ++k) band[j] = secAp (z.ap[i][j][k], q[i][k], band[j]);
                }
                band[i] = lo; sig = hi;
            }
            band[nx] = sig;
            for (int o = 0; o <= nx; ++o) { SG_OUT (o, 0)[n] = (float) band[o].l(); SG_OUT (o, 1)[n] = (float) band[o].r(); }
        }        applySolo();
    }

private:
    static constexpr int kMaxFFT = 8192;
    struct Iir { va::Svf lp[4][8], hp[4][8], ap[4][4][4]; va::OnePole p[4][4], pa[4][4]; };
    struct S
    {
        Iir iir; va::DriveStage drive; int mode = 0;
        float soloGain[5] { 1, 1, 1, 1, 1 };
        int N = 0, w = 0, hc = 0; double key = -1;
        std::vector<float> ring[2], ola[5][2], win, mask[5];
        std::vector<cpx> X[2], work;
        void allocate()
        {
            for (int ch = 0; ch < 2; ++ch) { ring[ch].assign (kMaxFFT, 0.0f); X[ch].assign (kMaxFFT, {}); for (auto& o : ola) o[ch].assign (kMaxFFT, 0.0f); }
            win.assign (kMaxFFT, 0.0f); work.assign (kMaxFFT, {});
            for (auto& m : mask) m.assign (kMaxFFT / 2 + 1, 0.0f);
        }
        void clearIir() { iir = Iir {}; }
        void reset (int n)
        {
            N = n; w = 0; hc = 0; key = -1;
            for (int ch = 0; ch < 2; ++ch) { std::fill (ring[ch].begin(), ring[ch].end(), 0.0f); for (auto& o : ola) std::fill (o[ch].begin(), o[ch].end(), 0.0f); }
            for (int t = 0; t < N; ++t) win[(size_t) t] = std::sin (kPi * ((float) t + 0.5f) / (float) N);
        }
    };
    VoiceSlots<S> st;

    // linear phase: zero-phase masks that sum to exactly 1 (Linkwitz-Riley magnitudes 1 / (1 + (f / fc)^2n) nest)
    void processLinear (const Ctx& c, S& s, const float* const* in, float* const* out, const float* fc, int nx, int slope)
    {
        const int N = fftN(), hop = N / 4, bins = N / 2 + 1;
        const va::DriveSet drive (p (pDrive), c.sr);
        if (s.mode != 1 || N != s.N) { s.reset (N); s.mode = 1; }
        double key = (double) c.sr + nx * 7.0 + slope * 1000.0;
        for (int i = 0; i < nx; ++i) key = key * 1.0001 + fc[i] * (1.0 + i);
        if (key != s.key)
        {
            s.key = key;
            const float order = slope == 0 ? 2.0f : slope == 1 ? 4.0f : slope == 2 ? 8.0f : 16.0f;
            for (int k = 0; k < bins; ++k)
            {
                const float f = std::max (0.5f, (float) k * c.sr / (float) N);
                float rem = 1.0f;
                for (int i = 0; i < nx; ++i)
                {
                    const float l = 1.0f / (1.0f + std::pow (f / fc[i], order));
                    s.mask[i][(size_t) k] = rem * l; rem *= 1.0f - l;
                }
                s.mask[nx][(size_t) k] = rem;
            }
        }
        const auto& fft = FFT::get (N);
        const float norm = 0.5f / (float) N;                        // sine windows in and out, 4x overlap
        for (int n = 0; n < c.n; ++n)
        {
            const D2 driven = drive.tick (s.drive, D2 (SG_IN (0, 0)[n], SG_IN (0, 1)[n]));
            for (int ch = 0; ch < 2; ++ch)
            {
                s.ring[ch][(size_t) s.w] = (float) driven[ch];
                for (int b = 0; b <= nx; ++b) { SG_OUT (b, ch)[n] = s.ola[b][ch][(size_t) s.w]; s.ola[b][ch][(size_t) s.w] = 0.0f; }
            }
            s.w = (s.w + 1) % N;
            if (++s.hc < hop) continue;
            s.hc = 0;
            for (int ch = 0; ch < 2; ++ch)
            {
                for (int t = 0; t < N; ++t) s.X[ch][(size_t) t] = { s.ring[ch][(size_t) ((s.w + t) % N)] * s.win[(size_t) t], 0.0f };
                fft.perform (s.X[ch].data(), false);
                for (int b = 0; b <= nx; ++b)
                {
                    for (int k = 0; k < bins; ++k) s.work[(size_t) k] = s.X[ch][(size_t) k] * s.mask[b][(size_t) k];
                    s.work[0] = { s.work[0].real(), 0.0f }; s.work[(size_t) N / 2] = { s.work[(size_t) N / 2].real(), 0.0f };
                    for (int k = 1; k < N / 2; ++k) s.work[(size_t) (N - k)] = std::conj (s.work[(size_t) k]);
                    fft.perform (s.work.data(), true);
                    for (int t = 0; t < N; ++t) s.ola[b][ch][(size_t) ((s.w + t) % N)] += s.work[(size_t) t].real() * s.win[(size_t) t] * norm;
                }
            }
        }
    }
};

//==============================================================================
// BAND MERGE
class BandMergeNode : public Node
{
public:
    using Node::Node;
    // 0..4 Gain, 5..9 Mute, 10..14 Solo, 15 Output
    void process (const Ctx& c, const float* const*in, float* const* out) override
    {
        bool anySolo = false;
        for (int b = 0; b < 5; ++b) anySolo |= pi (10 + b) == 1;
        float g0[5], g1[5];
        for (int b = 0; b < 5; ++b)
        {
            const bool on = pi (5 + b) == 0 && (! anySolo || pi (10 + b) == 1);
            const float o0 = dbToGain (smoothStart (15)), o1 = dbToGain (smoothEnd (15));
            const auto lin = [] (float db) { return db <= -59.9f ? 0.0f : dbToGain (db); };
            g0[b] = on ? lin (smoothStart (b)) * o0 : 0.0f; g1[b] = on ? lin (smoothEnd (b)) * o1 : 0.0f;
            if (! on) { g0[b] = g1[b] = 0.0f; }
        }
        const float inv = 1.0f / (float) std::max (1, c.n);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float t = (float) (i + 1) * inv;
                float y = 0.0f;
                for (int b = 0; b < 5; ++b) y += SG_IN (b, ch)[i] * (g0[b] + (g1[b] - g0[b]) * t);
                SG_OUT (0, ch)[i] = y;
            }
    }
};
} // namespace

//==============================================================================

//==============================================================================
// v61 Mid / Side tools
//------------------------------------------------------------------------------
// M/S Band Split: the Band Split crossover (minimum or linear phase) run in the Mid / Side domain - every band has a
// Mid and a Side output (mono, on both channels), so the low end, the presence and the air can each get their own
// mid and side processing. M/S Band Merge joins them again (with a gain per part) and decodes to L / R.
class MSBandSplitNode : public BandSplitNode
{
public:
    using BandSplitNode::BandSplitNode;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        float msIn[2][kMaxBlock], tmp[10][kMaxBlock];
        const float* ip[2] = { msIn[0], msIn[1] };
        float* op[10]; for (int k = 0; k < 10; ++k) op[k] = tmp[k];
        for (int o = 0; o < c.n; o += kMaxBlock)
        {
            const int n = std::min (kMaxBlock, c.n - o);
            for (int i = 0; i < n; ++i)
            {
                const float l = in[0][o + i], r = in[1][o + i];
                msIn[0][i] = 0.5f * (l + r); msIn[1][i] = 0.5f * (l - r);
            }
            Ctx cc = c; cc.n = n;
            BandSplitNode::process (cc, ip, op);
            for (int b = 0; b < 4; ++b)
                for (int i = 0; i < n; ++i)
                {
                    const float m = tmp[b * 2][i], sd = tmp[b * 2 + 1][i];
                    out[(b * 2) * 2][o + i] = out[(b * 2) * 2 + 1][o + i] = m;               // Mid b
                    out[(b * 2 + 1) * 2][o + i] = out[(b * 2 + 1) * 2 + 1][o + i] = sd;      // Side b
                }
        }
    }
};

class MSBandMergeNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        float gm[4], gs[4];
        for (int b = 0; b < 4; ++b) { gm[b] = dbToGain (smoothEnd (b)); gs[b] = dbToGain (smoothEnd (4 + b)) * p (8); }
        const float og = dbToGain (smoothEnd (9));
        for (int i = 0; i < c.n; ++i)
        {
            float m = 0.0f, sd = 0.0f;
            for (int b = 0; b < 4; ++b)
            {
                m += 0.5f * (in[(b * 2) * 2][i] + in[(b * 2) * 2 + 1][i]) * gm[b];
                sd += 0.5f * (in[(b * 2 + 1) * 2][i] + in[(b * 2 + 1) * 2 + 1][i]) * gs[b];
            }
            out[0][i] = (m + sd) * og; out[1][i] = (m - sd) * og;
        }
    }
};

// M/S Tool: mid and side gain, width, bass mono (the side below a frequency is removed - 24 dB/oct Linkwitz-Riley
// high-pass on the side only), mid / side solo, balance and output. Exact pass-through at the defaults.
class MSToolNode : public Node
{
public:
    using Node::Node;
    struct S { double z[4] {}; };
    S st[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float gm = dbToGain (smoothEnd (0)), gsd = dbToGain (smoothEnd (1)) * smoothEnd (2);
        const float bassHz = p (3);
        const int solo = pi (4);
        const float bal = clampf (smoothEnd (5), -1.0f, 1.0f), og = dbToGain (smoothEnd (6));
        const bool mono = bassHz > 20.5f;
        // 2-pole Butterworth high-pass twice (LR4) as TPT state variable filters
        const double g = std::tan (kPiD * std::min ((double) bassHz, 0.45 * c.sr) / c.sr), k = std::sqrt (2.0);
        const double a1 = 1.0 / (1.0 + g * (g + k)), a2 = g * a1, a3 = g * a2;
        auto hp = [&] (double x, double& ic1, double& ic2)
        {
            const double v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0 * v1 - ic1; ic2 = 2.0 * v2 - ic2;
            return x - k * v1 - v2;
        };
        for (int i = 0; i < c.n; ++i)
        {
            const float l = in[0][i], r = in[1][i];
            double m = 0.5 * (l + r) * gm, sd = 0.5 * (l - r) * gsd;
            if (mono) sd = hp (hp (sd, s.z[0], s.z[1]), s.z[2], s.z[3]);
            if (solo == 1) sd = 0.0; else if (solo == 2) m = 0.0;
            float yl = (float) (m + sd), yr = (float) (m - sd);
            if (solo == 2) { yl = yr = (float) sd; }     // side solo: heard in the middle
            yl *= std::min (1.0f, 1.0f - bal); yr *= std::min (1.0f, 1.0f + bal);
            out[0][i] = yl * og; out[1][i] = yr * og;
        }
    }
};

inline void registerMidSideTools (Registry& r)
{
    { NodeSpec s; s.id = "ms_band_split"; s.name = "M/S Band Split"; s.cat = Category::Filter;
      s.help = "Mid / Side multiband splitter: the Band Split crossovers (2 - 4 bands, Linkwitz-Riley 12 / 24 / 48 / 96 dB or linear phase) run on the "
               "Mid and the Side signal - every band has a Mid and a Side output. Process each part on its own and join them with M/S Band Merge. "
               "Unused bands are silent; the parts sum back to the input.";
      s.params = { prmInt ("Bands", 2, 4, 3), prm ("Cross 1", 20, 20000, 150, "Hz", 0.3f), prm ("Cross 2", 20, 20000, 1500, "Hz", 0.3f),
                   prm ("Cross 3", 20, 20000, 5000, "Hz", 0.3f), prm ("Cross 4", 20, 20000, 10000, "Hz", 0.3f),
                   choice ("Slope", { "12 dB", "24 dB", "48 dB", "96 dB" }, 1), choice ("Mode", { "Minimum Phase", "Linear Phase" }, 0),
                   choice ("FFT", { "2048", "4096", "8192" }, 1), prm ("Drive", 0, 24, 0, "dB"), choice ("Band Solo", { "Off", "1", "2", "3", "4" }) };
      s.ins = { pin ("In", SigType::Audio) };
      for (int b = 1; b <= 4; ++b) { s.outs.push_back (pout ("Mid " + std::to_string (b), SigType::Audio)); s.outs.push_back (pout ("Side " + std::to_string (b), SigType::Audio)); }
      s.keepDC = true; s.editor = "splitter";
      reg<MSBandSplitNode> (r, s); }
    { NodeSpec s; s.id = "ms_band_merge"; s.name = "M/S Band Merge"; s.cat = Category::Mix;
      s.help = "Joins the Mid and Side bands of M/S Band Split (gain per part, Width scales every side) and decodes them back to L / R.";
      for (int b = 1; b <= 4; ++b) s.params.push_back (prm ("Mid " + std::to_string (b), -60, 12, 0, "dB"));
      for (int b = 1; b <= 4; ++b) s.params.push_back (prm ("Side " + std::to_string (b), -60, 12, 0, "dB"));
      s.params.push_back (prm ("Width", 0, 2, 1));
      s.params.push_back (prm ("Output", -24, 24, 0, "dB"));
      for (int b = 1; b <= 4; ++b) { s.ins.push_back (pin ("Mid " + std::to_string (b), SigType::Audio)); s.ins.push_back (pin ("Side " + std::to_string (b), SigType::Audio)); }
      s.outs = { pout ("Out", SigType::Audio) };
      s.keepDC = true;
      reg<MSBandMergeNode> (r, s); }
    { NodeSpec s; s.id = "ms_tool"; s.name = "M/S Tool"; s.cat = Category::Mix;
      s.help = "Mid / Side processor: Mid and Side gain, Width (0 = mono, 1 = as is, 2 = twice as wide), Bass Mono (removes the side below the "
               "frequency, 24 dB/oct; 20 Hz = off), Solo Mid / Side, Balance and Output. Exact pass-through at the defaults.";
      s.params = { prm ("Mid", -24, 12, 0, "dB"), prm ("Side", -24, 12, 0, "dB"), prm ("Width", 0, 2, 1), prm ("Bass Mono", 20, 500, 20, "Hz", 0.4f),
                   choice ("Solo", { "Off", "Mid", "Side" }), prm ("Balance", -1, 1, 0), prm ("Output", -24, 12, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Audio) };
      reg<MSToolNode> (r, s); }
    { NodeSpec s; s.id = "pro_eq"; s.name = "Pro EQ"; s.cat = Category::Filter;
      s.help = "30 band parametric and dynamic EQ. Every band: Bell, Low / High Shelf, Low / High Cut (24 dB/oct), Notch, Band Pass or Tilt, "
               "processed on Stereo, Mid, Side, Left or Right. Dyn Range moves the band's gain up to that amount once the band's own "
               "level passes Dyn Threshold (dynamic EQ). Listen solos one band. Full-screen editor: live pre / post spectrum analyser, "
               "drag the band nodes (wheel = Q), double-click empty space to add a band, right-click a node to remove it. Zero latency. "
               "Target (v62): a band can act only on the Transients (attacks) or only on the Sustain (tails, steady tone) of its own frequency "
               "region - e.g. brighten only the snare crack, or cut only the boom of a kick's tail.";
      static const char* types[] = { "Bell", "Low Shelf", "High Shelf", "Low Cut", "High Cut", "Notch", "Band Pass", "Tilt" };
      const float defF[] = { 80, 200, 500, 1000, 2500, 5000, 10000, 16000 };
      auto addBand = [&](int b)
      {
          const std::string n = "B" + std::to_string (b) + " ";
          s.params.push_back (choice (n + "On", { "Off", "On" }, 0));
          s.params.push_back (choice (n + "Type", { types[0], types[1], types[2], types[3], types[4], types[5], types[6], types[7] }, 0));
          s.params.push_back (prm (n + "Freq", 10, 22000, b <= 8 ? defF[b - 1] : 1000.0f, "Hz", 0.25f));
          s.params.push_back (prm (n + "Gain", -30, 30, 0, "dB"));
          s.params.push_back (prm (n + "Q", 0.1f, 30, 1, "", 0.35f));
          s.params.push_back (choice (n + "Channel", { "Stereo", "Mid", "Side", "Left", "Right" }, 0));
          s.params.push_back (prm (n + "Dyn Range", -24, 24, 0, "dB"));
          s.params.push_back (prm (n + "Dyn Thr", -60, 0, -24, "dB"));
      };
      for(int b=1;b<=proeq::kLegacyBands;++b) addBand(b);
      std::vector<std::string> listenChoices {"Off"};
      for(int b=1;b<=proeq::kBands;++b) listenChoices.push_back(std::to_string(b));
      s.params.push_back (choice ("Listen", listenChoices, 0));
      s.params.push_back (choice ("Analyzer", { "Off", "Pre", "Post", "Pre + Post" }, 3));
      s.params.push_back (prm ("Attack", 0.1f, 200, 10, "ms", 0.4f));
      s.params.push_back (prm ("Release", 5, 2000, 150, "ms", 0.4f));
      s.params.push_back (prm ("Output", -24, 24, 0, "dB"));
      s.params.push_back (choice ("Auto Gain", { "Off", "On" }, 0));
      for (int b = 1; b <= proeq::kLegacyBands; ++b) s.params.push_back (choice ("B" + std::to_string (b) + " Target", { "All", "Transient", "Sustain" }, 0));   // v62
      s.params.push_back (prm ("T/S Sensitivity", 1, 24, 6, "dB"));
      s.params.push_back (prm ("T/S Release", 5, 500, 60, "ms", 0.4f));
      for (int b = 1; b <= proeq::kLegacyBands; ++b) s.params.push_back (choice ("B" + std::to_string(b) + " Detector", { "Band", "Sidechain", "Hybrid" }, 0));
      for (int b = 1; b <= proeq::kLegacyBands; ++b) s.params.push_back (prm ("B" + std::to_string(b) + " Ratio", 1, 20, 2));
      for (int b = 1; b <= proeq::kLegacyBands; ++b) s.params.push_back (choice ("B" + std::to_string(b) + " Slope", { "12", "24", "36", "48", "60", "72", "84", "96" }, 1));
      s.params.push_back (prm ("Drive", 0, 24, 0, "dB"));
      for(int b=proeq::kLegacyBands+1;b<=proeq::kBands;++b) {
          addBand(b); const auto n = "B"+std::to_string(b)+" ";
          s.params.push_back(choice(n+"Target", {"All","Transient","Sustain"},0));
          s.params.push_back(choice(n+"Detector", {"Band","Sidechain","Hybrid"},0));
          s.params.push_back(prm(n+"Ratio",1,20,2));
          s.params.push_back(choice(n+"Slope", {"12","24","36","48","60","72","84","96"},1));
      }
      for(int b=1;b<=proeq::kBands;++b) s.params.push_back(choice("B"+std::to_string(b)+" Spectral", {"Off","On"},0));
      s.ins = { pin ("In", SigType::Audio), pin ("Sidechain", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      s.editor = "proeq";
      reg<ProEQNode> (r, s); }
}

void registerV23Modules (Registry& r)
{
    registerMidSideTools (r);         // v61
    { auto s = mk ("pitch_shifter", "Pitch Shifter", Category::FX,
                   "High-quality pitch shifter. Spectral mode: a phase-locked vocoder that moves every harmonic peak with its "
                   "surrounding bins and keeps their phases coherent (no phasiness), analyses left and right together (stable "
                   "stereo image) and resets phases on transients (Transients = sensitivity). Keep Formants holds the vocal "
                   "tract / body resonances in place (natural voices, no chipmunk); Formant moves them on top. Window: 1024 = "
                   "tighter timing, 4096 = smoother tone on low or dense material (latency = window, reported to the host). "
                   "Granular mode: zero latency for live use (no formant control). Neural Voice: DDSP-style neural resynthesis for a "
                   "single voice - pitch and loudness drive a harmonic oscillator bank plus filtered noise; with an .ognn model "
                   "(drop it on the module; train one with Tools/neural) the network supplies the timbre, without one the "
                   "harmonics and breath are measured from the input. Breath sets the noise part. Track adds the note above C4 "
                   "to Pitch (harmonizer).");
      s.params = { prm ("Pitch", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Formant", -24, 24, 0, "st"),
                   choice ("Keep Formants", { "Off", "On" }, 1), prm ("Transients", 0, 1, 0.5f),
                   choice ("Mode", { "Spectral", "Granular", "Neural Voice" }, 0), choice ("Window", { "1024", "2048", "4096" }, 1),
                   choice ("Track", { "Off", "Note" }, 0), prm ("Mix", 0, 1, 1), prm ("Breath", 0, 2, 1),
                   choice ("Level Comp", { "Off", "On" }, 1) };                   // v29.6 appended
      s.ins = { pin ("In", SigType::Audio), pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<PitchFormantNode> (r, s); }

    { auto s = mk ("formant_shifter", "Formant Shifter", Category::FX,
                   "Moves the formants (the spectral envelope: vowel, voice size, body) up or down while the pitch stays. "
                   "+ = smaller / brighter / younger, - = bigger / darker. Detail sets how fine the envelope is (higher = follows "
                   "more detail). Exact pass-through at 0. Latency = Window (reported to the host). Engine = Neural Voice: harmonic + "
                   "noise resynthesis for a single voice (model optional, drop an .ognn file on it); Breath sets the noise part.");
      s.params = { prm ("Formant", -24, 24, 0, "st"), prm ("Detail", 0.5f, 2, 1, "x", 0.5f), choice ("Window", { "1024", "2048", "4096" }, 1),
                   prm ("Mix", 0, 1, 1), prm ("Output", -24, 24, 0, "dB"), choice ("Engine", { "Spectral", "Neural Voice" }, 0), prm ("Breath", 0, 2, 1),
                   choice ("Level Comp", { "Off", "On" }, 1) };                   // v29.6 appended
      s.ins = { pin ("In", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<PitchFormantNode> (r, s); }

    { auto s = mk ("band_split", "Band Split", Category::Filter,
                   "Multiband crossover splitter: 2 to 5 bands at up to 4 crossovers, one output per band - "
                   "patch any effects into each band and join them with Band Merge (or any mixer). Minimum phase: Linkwitz-Riley "
                   "12 / 24 / 48 / 96 dB crossovers with allpass compensation, zero latency, the bands sum back to a flat response. "
                   "Linear phase: FFT bands with no phase shift that sum back to the exact input (latency = FFT size).");
      s.params = { prmInt ("Bands", 2, 5, 3), prm ("Cross 1", 20, 20000, 150, "Hz", 0.3f), prm ("Cross 2", 20, 20000, 1500, "Hz", 0.3f),
            prm ("Cross 3", 20, 20000, 5000, "Hz", 0.3f), prm ("Cross 4", 20, 20000, 10000, "Hz", 0.3f),
                   choice ("Slope", { "12 dB", "24 dB", "48 dB", "96 dB" }, 1), choice ("Mode", { "Minimum Phase", "Linear Phase" }, 0),
                   choice ("FFT", { "2048", "4096", "8192" }, 1), prm ("Drive", 0, 24, 0, "dB"), choice ("Band Solo", { "Off", "1", "2", "3", "4", "5" }) };
      s.ins = { pin ("In", SigType::Audio) };
      s.outs = { pout ("Band 1", SigType::Audio), pout ("Band 2", SigType::Audio), pout ("Band 3", SigType::Audio),
                 pout ("Band 4", SigType::Audio), pout ("Band 5", SigType::Audio) };
      s.keepDC = true; s.editor = "splitter";
      reg<BandSplitNode> (r, s); }

    { auto s = mk ("band_merge", "Band Merge", Category::Mix,
                   "Joins up to 5 bands (from Band Split) with a gain, mute and solo per band - solo several to hear them together.");
      for (int b = 1; b <= 5; ++b) s.params.push_back (prm ("Gain " + std::to_string (b), -60, 12, 0, "dB"));
      for (int b = 1; b <= 5; ++b) s.params.push_back (choice ("Mute " + std::to_string (b), { "Off", "On" }, 0));
      for (int b = 1; b <= 5; ++b) s.params.push_back (choice ("Solo " + std::to_string (b), { "Off", "On" }, 0));
      s.params.push_back (prm ("Output", -24, 24, 0, "dB"));
      for (int b = 1; b <= 5; ++b) s.ins.push_back (pin ("Band " + std::to_string (b), SigType::Audio));
      s.outs = { pout ("Out", SigType::Audio) };
      s.keepDC = true;
      reg<BandMergeNode> (r, s); }
}
#undef SG_IN
#undef SG_OUT
} // namespace sg
