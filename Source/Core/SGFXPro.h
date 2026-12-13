// =============================================================================
//  Spectra Grid - studio-grade Reverb, Vocoder and Frequency Shifter (v16.6)
//
//  Reverb       16-line modulated feedback delay network (Hadamard), true stereo
//               input diffusion, early reflections, seven modes, multiband
//               decay (bass multiplier / high damping per line, decay-accurate),
//               Hermite-interpolated modulated delays, freeze, high cut.
//  Vocoder      8-40 bands, 4th-order band filters, RMS followers, sibilance
//               (unvoiced) pass-through, formant shift, brightness tilt,
//               carrier noise, freeze.
//  Freq Shifter 20-section elliptic allpass Hilbert pair (~-85 dB unwanted
//               sideband from 20 Hz), up / down outputs, anti-alias pre-filter,
//               barber-pole feedback with delay.
//  Parameters are only appended (patches load by name, macros by index).
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGCurve.h"
#include <vector>
#include <cmath>
#include <algorithm>

namespace sg::fxpro
{
#ifndef SG_FXPRO_IO
#define SG_FXPRO_IO
#define FXP_IN(p, ch)  in[(p) * 2 + (ch)]
#define FXP_OUT(p, ch) out[(p) * 2 + (ch)]
#endif

// ---- power-of-two ring buffer (double), Hermite reads
struct Ring
{
    std::vector<double> b; int w = 0, mask = 0;
    void resize (int n) { int s = 4; while (s < n + 4) s <<= 1; b.assign ((size_t) s, 0.0); mask = s - 1; w = 0; }
    void clear() { std::fill (b.begin(), b.end(), 0.0); w = 0; }
    inline void push (double x) noexcept { b[(size_t) w] = x; w = (w + 1) & mask; }
    inline double at (int d) const noexcept { return b[(size_t) ((w - 1 - d) & mask)]; }      // d = 0: newest
    inline double hermite (double d) const noexcept
    {
        const int i = (int) d; const double f = d - i;
        const double x0 = at (i - 1), x1 = at (i), x2 = at (i + 1), x3 = at (i + 2);
        const double c1 = 0.5 * (x2 - x0), c2 = x0 - 2.5 * x1 + 2.0 * x2 - 0.5 * x3, c3 = 0.5 * (x3 - x0) + 1.5 * (x1 - x2);
        return ((c3 * f + c2) * f + c1) * f + x1;
    }
};

// ---- biquad (double, transposed direct form II)
struct BQ
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    inline double tick (double x) noexcept { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    void reset() { z1 = z2 = 0; }
    void lowpass (double f, double q, double sr)
    {
        const double w = 2.0 * kPiD * std::clamp (f, 10.0, sr * 0.49) / sr, al = std::sin (w) / (2.0 * q), cw = std::cos (w), a0 = 1.0 + al;
        b0 = (1.0 - cw) * 0.5 / a0; b1 = (1.0 - cw) / a0; b2 = b0; a1 = -2.0 * cw / a0; a2 = (1.0 - al) / a0;
    }
    void highpass (double f, double q, double sr)
    {
        const double w = 2.0 * kPiD * std::clamp (f, 10.0, sr * 0.49) / sr, al = std::sin (w) / (2.0 * q), cw = std::cos (w), a0 = 1.0 + al;
        b0 = (1.0 + cw) * 0.5 / a0; b1 = -(1.0 + cw) / a0; b2 = b0; a1 = -2.0 * cw / a0; a2 = (1.0 - al) / a0;
    }
};

// ---- first-order shelves (bilinear), used as per-line absorption filters
struct Shelf1
{
    double b0 = 1, b1 = 0, a1 = 0, z = 0;
    inline double tick (double x) noexcept { const double y = b0 * x + z; z = b1 * x - a1 * y; return y; }
    // DC gain g, high-frequency gain 1, corner fc
    void low (double g, double fc, double sr)
    {
        const double wc = std::tan (kPiD * std::clamp (fc, 5.0, sr * 0.45) / sr), a0 = wc + 1.0;
        b0 = (wc * g + 1.0) / a0; b1 = (wc * g - 1.0) / a0; a1 = (wc - 1.0) / a0;
    }
    // DC gain 1, high-frequency gain g, corner fc
    void high (double g, double fc, double sr)
    {
        const double wc = std::tan (kPiD * std::clamp (fc, 5.0, sr * 0.45) / sr), a0 = wc + 1.0;
        b0 = (g + wc) / a0; b1 = (wc - g) / a0; a1 = (wc - 1.0) / a0;
    }
};

//==============================================================================
// Reverb
struct ReverbNode : Node
{
    using Node::Node;
    static constexpr int N = 16;
    enum { pPre, pSize, pDecay, pDamp, pEarly, pMix, pWidth, pMod, pLowCut, pType, pDiff, pBassMult, pBassFreq, pDampFreq, pHighCut, pFreeze, pShimmer, pShimPitch };
    struct TypeDef { float minMs, maxMs, erMs, erGain, diffMs, modRate; };
    static const TypeDef& typeDef (int t)
    {
        static const TypeDef d[8] = {
            { 11.0f,  48.0f, 18.0f, 1.00f, 1.0f, 0.55f },     // Room
            { 21.0f, 112.0f, 42.0f, 0.80f, 1.6f, 0.35f },     // Hall
            {  7.0f,  57.0f,  0.0f, 0.00f, 0.8f, 0.64f },     // Plate
            { 18.0f,  71.0f, 28.0f, 0.90f, 1.2f, 0.45f },     // Chamber
            { 47.0f, 163.0f, 70.0f, 0.70f, 2.2f, 0.22f },     // Cathedral
            {  5.0f,  23.0f,  9.0f, 1.10f, 0.6f, 0.70f },     // Ambience
            { 16.0f,  82.0f, 24.0f, 0.32f, 0.48f, 0.37f },    // Spring
            { 37.0f, 151.0f,  0.0f, 0.00f, 2.6f, 0.11f } };   // Cloud (v66): diffuse, slowly drifting, no early reflections
        return d[std::clamp (t, 0, 7)];
    }
    static constexpr float kMaxLineMs = 163.0f * 2.5f * 1.08f + 20.0f;
    static constexpr int kDiff = 6;
    static constexpr float kDiffMs[2][kDiff] = { { 4.771f, 3.595f, 12.73f, 9.307f, 22.91f, 17.33f }, { 4.993f, 3.383f, 13.41f, 8.937f, 21.67f, 18.21f } };
    struct S
    {
        Ring pre[2], diff[2][kDiff], line[N], er[2], erAp[2];
        Ring cloudAp[N];                       // v66 Cloud: a modulated allpass inside every line (nested diffusion)
        double cloudLfo[N] {};
        double shPh[N] {};                     // v29.14 shimmer: pitch-shifter phase per line
        double shPin[N] {}, shPout[N] {};       // shimmer: power in / out of the shifter (kept power-neutral)
        Shelf1 lowS[N], highS[N];
        double lfoC[N] {}, lfoS[N] {};
        double hpz[2] {};
        BQ hc[2][2];
        BQ springLow[2], springHigh[2];
        double dispersion[N][5] {};
        double predelay = 0.0;
        float lastHighCut = -1.0f, mix = 0.0f, width = 1.0f;
        float lenNow[N] {};
        bool init = false;
        uint32_t seed = 1;
    };
    VoiceSlots<S> st;
    float silentTailSeconds() const noexcept override { return 1.0f; }

    void prepare (float s) override
    {
        Node::prepare (s);
        st.clear();
        reserveVoices (voiceReserve);
    }
    void reserveVoices (int n) override
    {
        const float rate = sr;
        st.ensure (n, [rate] (S& v, int vi)
        {
            for (auto& p_ : v.pre) p_.resize ((int) (rate * 0.42f) + 8);
            for (int c = 0; c < 2; ++c) for (int a = 0; a < kDiff; ++a) v.diff[c][a].resize ((int) (kDiffMs[c][a] * 2.3f * 0.001f * rate) + 8);
            for (int k = 0; k < N; ++k) v.line[k].resize ((int) (kMaxLineMs * 0.001f * rate) + 64);
            for (int c = 0; c < 2; ++c) { v.er[c].resize ((int) (0.25f * rate)); v.erAp[c].resize ((int) (0.012f * rate) + 8); }
            for (int k = 0; k < N; ++k) { v.cloudAp[k].resize ((int) (0.040f * rate) + 16); v.cloudLfo[k] = 0.37 * k; }
            for (int k = 0; k < N; ++k) { const double a = kTwoPi * (0.137 * k + 0.05 * vi); v.lfoC[k] = std::cos (a); v.lfoS[k] = std::sin (a); }
            for (int ch = 0; ch < 2; ++ch)
            {
                v.springLow[ch].highpass (155.0, 0.65, rate);
                v.springHigh[ch].lowpass (ch == 0 ? 4900.0 : 5300.0, 0.8, rate);
            }
            v.seed = 0x9e3779b9u * (uint32_t) (vi + 1);
        });
    }

    // fast in-place Walsh-Hadamard (orthonormal: x 1/4)
    static inline void hadamard (double* x) noexcept
    {
        for (int h = 1; h < N; h <<= 1)
            for (int i = 0; i < N; i += h * 2)
                for (int j = i; j < i + h; ++j) { const double a = x[j], b = x[j + h]; x[j] = a + b; x[j + h] = a - b; }
        for (int i = 0; i < N; ++i) x[i] *= 0.25;
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto* sp_ = st.get (c.voice);
        if (sp_ == nullptr) { for (int ch = 0; ch < 2; ++ch) std::copy (FXP_IN (0, ch), FXP_IN (0, ch) + c.n, FXP_OUT (0, ch)); return; }
        auto& s = *sp_;
        const double fs = c.sr;
        const int type = pi (pType);
        const auto& T = typeDef (type);
        const bool plate = type == 2, spring = type == 6, cloud = type == 7;
        const bool freeze = pi (pFreeze) == 1;
        // v29.14 shimmer: amount and interval (the window and the tap speed for the pitch ratio)
        const float shimmer = numParams() > pShimmer ? clampf (p (pShimmer), 0.0f, 1.0f) : 0.0f;
        static const double shimSemis[5] = { 12.0, 7.0, 19.0, 24.0, -12.0 };
        const double shimRatio = std::exp2 (shimSemis[std::clamp (numParams() > pShimPitch ? pi (pShimPitch) : 0, 0, 4)] / 12.0);
        const double shimWin = 0.03 * (double) sr;
        const double shimStep = (shimRatio - 1.0) / shimWin;
        // at most 35 % of a line's power is shifted per pass (Shimmer = 1): every pass climbs, so a larger share pushes the
        // tail into the damping within a few passes and it dies instead of rising
        const double shimSin = std::sqrt (0.35 * shimmer), shimCos = std::sqrt (1.0 - 0.35 * shimmer);
        const double shimPow = 1.0 - std::exp (-1.0 / (0.05 * (double) sr));
        const float size = p (pSize);
        const float decay = std::max (0.1f, FXP_IN (1, 0)[0]);
        const double preD = p (pPre) * 0.001 * fs;
        const float mix = p (pMix), width = p (pWidth);
        const float early = p (pEarly) * T.erGain;
        const double diffG = (plate ? 0.84 : spring ? 0.48 : 0.72) * std::clamp ((double) p (pDiff), 0.0, 1.0);
        const double lowCut = 1.0 - std::exp (-kTwoPi * p (pLowCut) / fs);
        const double bassMult = std::max (0.1f, p (pBassMult)), hfRatio = std::max (0.05, 1.0 - 0.9 * (double) p (pDamp));
        // line lengths: exponential spread between the type's limits, irrational jitter (no common periods)
        float target[N];
        for (int k = 0; k < N; ++k)
        {
            const double t = (double) k / (N - 1);
            const double ms = T.minMs * std::pow ((double) T.maxMs / T.minMs, t) * (1.0 + 0.071 * std::sin (k * 2.39996 + 0.7)) * size;
            target[k] = (float) std::clamp (ms * 0.001 * fs, 8.0, (double) s.line[k].mask - 40.0);
        }
        if (! s.init)
        {
            std::copy (target, target + N, s.lenNow);
            s.predelay = preD; s.mix = mix; s.width = width;
            s.init = true;
        }
        // per-line absorption: mid gain + bass / treble shelves -> exact T60 per band
        double g[N], gT1[N], gT2[N];
        for (int k = 0; k < N; ++k)
        {
            const double len = 0.5 * (s.lenNow[k] + target[k]) + (type == 7 ? (0.007 + 0.0016 * k) * size * fs * (1.0 + 1.05 * std::clamp ((double) p (pDiff), 0.0, 1.0)) : 0.0);   // Cloud: + its allpass (energy storage grows with the coefficient)
            const double gm = freeze ? 1.0 : std::pow (10.0, -3.0 * len / (decay * fs));
            const double gb = freeze ? 1.0 : std::pow (10.0, -3.0 * len / (decay * bassMult * fs));
            const double gh = freeze ? 1.0 : std::pow (10.0, -3.0 * len / (decay * hfRatio * fs));
            g[k] = gm;
            gT1[k] = std::pow (gm, 0.37) * 0.62; gT2[k] = std::pow (gm, 0.71) * 0.62;
            s.lowS[k].low (gb / gm, p (pBassFreq), fs);
            s.highS[k].high (gh / gm, p (pDampFreq), fs);
        }
        if (std::abs (p (pHighCut) - s.lastHighCut) > 0.5f)
        {
            s.lastHighCut = p (pHighCut);
            for (int ch = 0; ch < 2; ++ch) { s.hc[ch][0].lowpass (s.lastHighCut, 0.5412, fs); s.hc[ch][1].lowpass (s.lastHighCut, 1.3066, fs); }
        }
        // modulation: per-line sine LFOs (rotating phasors), a few hundredths of a ms
        const double modDepth = freeze ? 0.0 : (double) p (pMod) * (plate ? 0.00026 : spring ? 0.00009 : cloud ? 0.0016 : 0.00042) * fs;
        // v66 Cloud: per-line allpass (7 .. 31 ms, slowly wandering) with a diffusion-scaled coefficient
        const double cloudG = 0.62 * std::clamp ((double) p (pDiff), 0.0, 1.0);
        const double cloudRate = kTwoPi * 0.07 / fs;
        double rotC[N], rotS[N];
        for (int k = 0; k < N; ++k)
        {
            const double rate = T.modRate * (0.62 + 0.76 * std::fmod (k * 0.6180339887, 1.0)) * (freeze ? 0.5 : 1.0);
            rotC[k] = std::cos (kTwoPi * rate / fs); rotS[k] = std::sin (kTwoPi * rate / fs);
        }
        const float glide = (float) (1.0 - std::exp (-1.0 / (0.060 * fs)));
        const float mixSmoothing = (float) (1.0 - std::exp (-1.0 / (0.018 * fs)));
        int dLen[2][kDiff];
        for (int ch = 0; ch < 2; ++ch) for (int a = 0; a < kDiff; ++a) dLen[ch][a] = std::clamp ((int) (kDiffMs[ch][a] * T.diffMs * 0.001 * fs), 1, s.diff[ch][a].mask - 4);
        // early reflections: 12 taps per side
        static constexpr float erT[2][12] = { { 0.043f, 0.089f, 0.151f, 0.197f, 0.262f, 0.331f, 0.397f, 0.468f, 0.541f, 0.631f, 0.733f, 0.857f },
                                              { 0.057f, 0.101f, 0.139f, 0.223f, 0.281f, 0.349f, 0.421f, 0.491f, 0.577f, 0.659f, 0.769f, 0.911f } };
        int erD[2][12]; float erG[2][12];
        for (int ch = 0; ch < 2; ++ch)
            for (int t = 0; t < 12; ++t)
            {
                erD[ch][t] = std::clamp ((int) (erT[ch][t] * T.erMs * size * 0.001f * c.sr), 1, s.er[ch].mask - 4);
                erG[ch][t] = (t & 1 ? -1.0f : 1.0f) * std::pow (0.82f, (float) t) * 0.42f;
            }
        const int erApLen = std::clamp ((int) (0.0047f * c.sr), 2, s.erAp[0].mask - 4);
        static constexpr double outSgnL[8] = { 1, -1, 1, 1, -1, 1, -1, -1 }, outSgnR[8] = { 1, 1, -1, 1, 1, -1, -1, 1 };
        const double inj = freeze ? 0.0 : 0.6;
        for (int i = 0; i < c.n; ++i)
        {
            const double xl = FXP_IN (0, 0)[i], xr = FXP_IN (0, 1)[i];
            s.pre[0].push (xl); s.pre[1].push (xr);
            s.predelay += (preD - s.predelay) * glide;
            const int delay = (int) s.predelay;
            const double fraction = s.predelay - delay;
            double in2[2];
            for (int ch = 0; ch < 2; ++ch)
                in2[ch] = s.pre[ch].at (delay) * (1.0 - fraction) + s.pre[ch].at (delay + 1) * fraction;
            double erOut[2] = { 0, 0 };
            for (int ch = 0; ch < 2; ++ch)
            {
                s.hpz[ch] += (in2[ch] - s.hpz[ch]) * lowCut; in2[ch] -= s.hpz[ch];
                // early reflections from the pre-delayed, low-cut input
                s.er[ch].push (in2[ch]);
                if (early > 0.0f)
                {
                    double e = 0;
                    for (int t = 0; t < 12; ++t) e += s.er[ch].at (erD[ch][t]) * erG[ch][t] + s.er[1 - ch].at (erD[1 - ch][t] + 3) * erG[1 - ch][t] * 0.35;
                    const double del = s.erAp[ch].at (erApLen);
                    const double v = e + del * 0.6;
                    s.erAp[ch].push (v);
                    erOut[ch] = (del - v * 0.6) * early;
                }
                // input diffusion: 6 allpasses per side
                double d = in2[ch];
                for (int a = 0; a < kDiff; ++a)
                {
                    const double del = s.diff[ch][a].at (dLen[ch][a]);
                    const double coefficient = plate && ((a + ch) & 1) ? -diffG : diffG;
                    const double v = d + del * coefficient;
                    s.diff[ch][a].push (v);
                    d = del - v * coefficient;
                }
                in2[ch] = d;
            }
            // the network
            double y[N];
            for (int k = 0; k < N; ++k)
            {
                s.lenNow[k] += (target[k] - s.lenNow[k]) * glide;
                const double c0 = s.lfoC[k], s0 = s.lfoS[k];
                s.lfoC[k] = c0 * rotC[k] - s0 * rotS[k]; s.lfoS[k] = c0 * rotS[k] + s0 * rotC[k];
                const double m = s0 * modDepth * (0.55 + 0.45 * (k & 1));
                const double readTime = std::clamp ((double) s.lenNow[k] + m, 2.0, (double) s.line[k].mask - 4.0);
                double v = freeze ? s.line[k].at ((int) std::round (readTime)) : s.line[k].hermite (readTime);
                // v29.14 shimmer (after Dal Santo, Pi, Prawda, Schlecht & Valimaki, "Shimmer Reverberation with Nonlinear
                // Feedback Delay Networks", DAFx 2026): a pitch shifter inside the feedback loop of every second line, so
                // each pass through the network climbs another interval - the tail rises in octaves / fifths while it
                // decays. Two read taps sliding through a 30 ms window (Hann crossfade); the loop gain stays below one.
                if (shimmer > 0.0f && (k & 1) == 0 && ! freeze)
                {
                    double& ph = s.shPh[k];
                    ph += shimStep; ph -= std::floor (ph);
                    const double ph2 = ph + 0.5 - std::floor (ph + 0.5);
                    const double lim = (double) s.line[k].mask - 4.0;
                    const double d1 = std::min (lim, readTime + shimWin * (1.0 - ph)), d2 = std::min (lim, readTime + shimWin * (1.0 - ph2));
                    // equal-power crossfades: the two taps (and the shifted vs the plain line) are uncorrelated, so an
                    // amplitude crossfade would lose a few dB on every pass and the tail would die early
                    const double g1 = std::sin (0.5 * kTwoPi * ph), g2 = std::sin (0.5 * kTwoPi * ph2);
                    double shifted = s.line[k].hermite (d1) * g1 + s.line[k].hermite (d2) * g2;
                    // power-neutral: when the taps are correlated (low frequencies) the weights would add up to +3 dB a
                    // pass and the tail would run away at long decays - the shifted path never exceeds its input's power
                    // Power-neutral stage: the shifted read is a slightly delayed copy of the same line, so at low
                    // frequencies it is correlated with the plain line (and its taps with each other) and the weighted
                    // sum can exceed the input by ~3 dB a pass - the tail ran away at long decays. The stage's output
                    // power is held at or below its input power (50 ms), so the loop gain never exceeds the plain
                    // reverb's (whose stability does not change).
                    const double mixed = v * shimCos + shifted * shimSin;
                    s.shPin[k] += shimPow * (v * v - s.shPin[k]); s.shPout[k] += shimPow * (mixed * mixed - s.shPout[k]);
                    v = s.shPout[k] > s.shPin[k] && s.shPout[k] > 1e-30 ? mixed * std::sqrt (s.shPin[k] / s.shPout[k]) : mixed;
                }
                if (spring)
                {
                    // Cascaded, staggered allpasses spread high and low frequencies in time.
                    for (int stage = 0; stage < 5; ++stage)
                    {
                        const double a = -0.72 - 0.044 * stage - 0.006 * (k % 5);
                        const double ap = a * v + s.dispersion[k][stage];
                        s.dispersion[k][stage] = v - a * ap;
                        v = ap;
                    }
                }
                if (cloud)
                {
                    s.cloudLfo[k] += cloudRate * (0.7 + 0.6 * std::fmod (k * 0.6180339887, 1.0));
                    if (s.cloudLfo[k] > kTwoPi) s.cloudLfo[k] -= kTwoPi;
                    const double apLen = std::clamp ((0.007 + 0.0016 * k) * size * fs * (1.0 + (freeze ? 0.0 : 0.04 * (double) p (pMod)) * std::sin (s.cloudLfo[k])),
                                                     2.0, (double) s.cloudAp[k].mask - 4.0);
                    const double del = s.cloudAp[k].hermite (apLen);
                    const double w = v + del * cloudG;
                    s.cloudAp[k].push (w);
                    v = del - w * cloudG;
                }
                v = s.highS[k].tick (s.lowS[k].tick (v)) * g[k];
                y[k] = v;
            }
            double wl = 0, wr = 0;
            for (int k = 0; k < 8; ++k) { wl += y[2 * k] * outSgnL[k]; wr += y[2 * k + 1] * outSgnR[k]; }
            // extra output taps inside the lines: the tail becomes dense right away (Dattorro-style multi-tap output)
            for (int k = 0; k < 8; ++k)
            {
                const int a = 2 * k + 1, b = 2 * k;
                const float t1 = plate ? 0.22f + 0.034f * k : 0.37f;
                const float t2 = plate ? 0.64f + 0.027f * k : 0.71f;
                const double rawTapGain = spring ? 0.24 : 1.0;
                wl += rawTapGain * (s.line[a].at ((int) (s.lenNow[a] * t1)) * gT1[a] * outSgnR[k] - s.line[(a + 4) & 15].at ((int) (s.lenNow[(a + 4) & 15] * t2)) * gT2[(a + 4) & 15] * outSgnL[k]);
                wr += rawTapGain * (s.line[b].at ((int) (s.lenNow[b] * t1)) * gT1[b] * outSgnL[k] - s.line[(b + 4) & 15].at ((int) (s.lenNow[(b + 4) & 15] * t2)) * gT2[(b + 4) & 15] * outSgnR[k]);
            }
            hadamard (y);
            s.seed = s.seed * 1664525u + 1013904223u;
            const double dn = ((double) (s.seed >> 9) * (1.0 / 8388608.0) - 1.0) * 1.0e-18;    // keeps denormals away
            for (int k = 0; k < N; ++k) s.line[k].push (y[k] + ((k & 1) ? in2[1] : in2[0]) * inj * ((k & 2) ? -1.0 : 1.0) + dn);
            wl *= 0.4; wr *= 0.4;
            wl = s.hc[0][1].tick (s.hc[0][0].tick (wl + erOut[0]));
            wr = s.hc[1][1].tick (s.hc[1][0].tick (wr + erOut[1]));
            if (spring)
            {
                wl = s.springHigh[0].tick (s.springLow[0].tick (wl));
                wr = s.springHigh[1].tick (s.springLow[1].tick (wr));
            }
            s.mix += (mix - s.mix) * mixSmoothing;
            s.width += (width - s.width) * mixSmoothing;
            const double mid = (wl + wr) * 0.5, side = (wl - wr) * 0.5 * s.width;
            FXP_OUT (0, 0)[i] = (float) (xl * (1.0 - s.mix) + (mid + side) * s.mix);
            FXP_OUT (0, 1)[i] = (float) (xr * (1.0 - s.mix) + (mid - side) * s.mix);
        }
        // keep the LFO phasors on the unit circle
        for (int k = 0; k < N; ++k) { const double r = 1.0 / std::sqrt (s.lfoC[k] * s.lfoC[k] + s.lfoS[k] * s.lfoS[k]); s.lfoC[k] *= r; s.lfoS[k] *= r; }
    }
};

//==============================================================================
// Frequency shifter
struct FreqShiftNode : Node
{
    enum { pShift, pMix, pStereo, pFmAmt, pFmMode, pFeedback, pFbDelay, pAntiAlias, pLevelComp };
    LevelMatch lm[kMaxVoices];
    static constexpr int kSec = 20;                   // allpass sections (10 per path)
    struct Path { double c[kSec / 2] {}; double x1[kSec / 2] {}, x2[kSec / 2] {}, y1[kSec / 2] {}, y2[kSec / 2] {}; };
    static constexpr int kTaps = 95, kHalf = kTaps / 2;     // linear-phase anti-alias FIR (latency 47 samples, dry is delayed to match)
    struct S
    {
        Path a[2], b[2];
        double bdel[2] {};
        double ph = 0;
        float ring[2][256] {}, dryRing[2][128] {}; int rw = 0;
        float aaFc = -1.0f;
        float h[kTaps] {};
        std::vector<float> fb[2]; int fbW = 0;
    };
    std::vector<S> st;
    double coef[kSec] {};
    float kaiser[kTaps] {};
    void designFir (S& s, float fc, float fs) const
    {
        const double w = 2.0 * fc / fs;
        double sum = 0;
        for (int n = 0; n < kTaps; ++n)
        {
            const double x = (double) (n - kHalf);
            const double sinc = x == 0 ? w : std::sin (kPiD * w * x) / (kPiD * x);
            s.h[n] = (float) (sinc * kaiser[n]); sum += s.h[n];
        }
        for (auto& v : s.h) v = (float) (v / sum);
        s.aaFc = fc;
    }
    FMSlot fm;
    explicit FreqShiftNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); }

    // elliptic half-band allpass coefficients (polyphase IIR design), turned into a Hilbert pair
    static void design (double* out, int n, double transition)
    {
        auto ipow = [] (double x, int e) { double r = 1; while (e) { if (e & 1) r *= x; x *= x; e >>= 1; } return r; };
        double k = std::tan ((1.0 - transition * 2.0) * kPiD / 4.0); k *= k;
        const double kk = std::pow (1.0 - k * k, 0.25), e = 0.5 * (1.0 - kk) / (1.0 + kk), e2 = e * e, e4 = e2 * e2;
        const double q = e * (1.0 + e4 * (2.0 + e4 * (15.0 + 150.0 * e4)));
        const int order = n * 2 + 1;
        for (int i = 0; i < n; ++i)
        {
            const int cc = i + 1;
            double num = 0, den = 0, t;
            int j = 1, m = 0;
            do { t = ipow (q, m * (m + 1)) * std::sin ((m * 2 + 1) * cc * kPiD / order) * j; num += t; j = -j; ++m; } while (std::abs (t) > 1e-100 && m < 200);
            j = -1; m = 1;
            do { t = ipow (q, m * m) * std::cos (m * 2 * cc * kPiD / order) * j; den += t; j = -j; ++m; } while (std::abs (t) > 1e-100 && m < 200);
            num *= std::pow (q, 0.25); den += 0.5;
            const double ww = num / den, w2 = ww * ww;
            const double x = std::sqrt ((1.0 - w2 * k) * (1.0 - w2 / k)) / (1.0 + w2);
            out[i] = (1.0 - x) / (1.0 + x);
        }
    }
    void prepare (float s) override
    {
        Node::prepare (s);
        design (coef, kSec, std::max (0.0002, 19.2 / (double) s));
        {
            auto i0 = [] (double x) { double sum = 1, t = 1; for (int k = 1; k < 40; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); sum += t; } return sum; };
            const double beta = 6.5;
            for (int n = 0; n < kTaps; ++n) { const double r = (double) (n - kHalf) / kHalf; kaiser[n] = (float) (i0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0 (beta)); }
        }
        st.assign (kMaxVoices, S {});
        for (auto& v : st)
            for (int ch = 0; ch < 2; ++ch)
            {
                for (int i = 0; i < kSec / 2; ++i) { v.a[ch].c[i] = coef[2 * i]; v.b[ch].c[i] = coef[2 * i + 1]; }
            }
        reserveVoices (voiceReserve);
    }
    // section in -z^2: y = c x - x[n-2] + c y[n-2]
    static inline double runPath (Path& p, double x) noexcept
    {
        for (int i = 0; i < kSec / 2; ++i)
        {
            const double y = p.c[i] * (x + p.y2[i]) - p.x2[i];
            p.x2[i] = p.x1[i]; p.x1[i] = x; p.y2[i] = p.y1[i]; p.y1[i] = y;
            x = y;
        }
        return x;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        processCore (c, in, out);
        // v29.6: shifting moves energy across the anti-alias filter and the sidebands - keep the level
        float* extra[4] { out[2], out[3], out[4], out[5] };
        const int v = std::clamp (c.voice, 0, kMaxVoices - 1);
        lm[v].process (in[0], in[1], out[0], out[1], c.n, c.sr, numParams() > pLevelComp && pi (pLevelComp) == 1, extra, (int) spec.outs.size() >= 3 ? 4 : 0);
    }
    void processCore (const Ctx& c, const float* const* in, float* const* out)
    {
        auto& s = st[(size_t) std::clamp (c.voice, 0, kMaxVoices - 1)];
        const double fs = c.sr;
        const float mix = p (pMix), stereo = p (pStereo);
        const float fbAmt = p (pFeedback);
        const bool aaOn = pi (pAntiAlias) == 1;
        const int nOut = (int) spec.outs.size();
        const int fbLen = (int) s.fb[0].size();
        const int fbD = fbLen > 0 ? std::clamp ((int) (p (pFbDelay) * 0.001f * c.sr), 1, fbLen - 1) : 1;
        // anti-alias pre-filter: content that the shift would push past Nyquist is removed first
        // (linear-phase FIR, so the dry signal can be delayed to match exactly)
        float maxShift = 0.0f;
        for (int i = 0; i < c.n; i += 16) maxShift = std::max (maxShift, std::abs (FXP_IN (1, 0)[i]));
        maxShift = std::max (maxShift, std::abs (FXP_IN (1, 0)[c.n - 1]));
        if (fm.active()) maxShift += 250.0f * p (fm.amt);
        const float trans = 2.6f * c.sr / 48000.0f * 1000.0f;                          // transition band of the FIR
        const float fc = clampf (0.5f * c.sr - maxShift - trans * 0.5f, 40.0f, 0.5f * c.sr - trans * 0.5f);
        if (aaOn && std::abs (fc - s.aaFc) > 0.0025f * c.sr) designFir (s, fc, c.sr);
        const double stereoOff = (double) stereo * 0.25 * kTwoPi;
        const double cso = std::cos (stereoOff), sno = std::sin (stereoOff);
        for (int i = 0; i < c.n; ++i)
        {
            double shift = FXP_IN (1, 0)[i];
            if (fm.active()) shift += FXP_IN (fm.port, 0)[i] * p (fm.amt) * 250.0f;
            s.ph += shift / fs; s.ph -= std::floor (s.ph);
            const double co = std::cos (s.ph * kTwoPi), si = std::sin (s.ph * kTwoPi);
            for (int ch = 0; ch < 2; ++ch)
            {
                double x = FXP_IN (0, ch)[i];
                if (fbLen > 0 && fbAmt != 0.0f) x += fbAmt * s.fb[ch][(size_t) ((s.fbW - fbD + fbLen) % fbLen)];
                double dry = FXP_IN (0, ch)[i];
                if (aaOn)
                {
                    // ring of 128 written twice: the newest kTaps samples are contiguous
                    float* rg = s.ring[ch];
                    rg[s.rw] = rg[s.rw + 128] = (float) x;
                    const float* r0 = rg + s.rw + 128 - (kTaps - 1);
                    double acc = 0;
                    for (int t = 0; t < kTaps; ++t) acc += (double) r0[t] * s.h[kTaps - 1 - t];
                    x = acc;
                    s.dryRing[ch][s.rw] = (float) dry;
                    dry = s.dryRing[ch][(s.rw - kHalf + 128) & 127];   // the dry path, delayed like the filter
                }
                const double re = runPath (s.a[ch], x);
                const double im = s.bdel[ch]; s.bdel[ch] = runPath (s.b[ch], x);
                double cc = co, ss = si;
                if (ch == 1) { cc = co * cso - si * sno; ss = si * cso + co * sno; }
                const double up = re * cc - im * ss, down = re * cc + im * ss;
                if (fbLen > 0) s.fb[ch][(size_t) s.fbW] = (float) std::clamp (up, -8.0, 8.0);
                FXP_OUT (0, ch)[i] = (float) (dry * (1.0 - mix) + up * mix);
                if (nOut > 1) FXP_OUT (1, ch)[i] = (float) up;
                if (nOut > 2) FXP_OUT (2, ch)[i] = (float) down;
            }
            if (fbLen > 0) s.fbW = (s.fbW + 1) % fbLen;
            s.rw = (s.rw + 1) & 127;
        }
    }
    void reserveVoices (int n) override
    {
        // feedback delay lines (1 s) only for the voices that run
        for (int v = 0; v < std::min ((int) st.size(), std::clamp (n, 1, kMaxVoices)); ++v)
            for (int ch = 0; ch < 2; ++ch)
                if (st[(size_t) v].fb[ch].empty()) st[(size_t) v].fb[ch].assign ((size_t) std::max (64.0f, sr * 1.0f + 8.0f), 0.0f);
    }
};

//==============================================================================
// Vocoder
struct VocoderNode : Node
{
    using Node::Node;
    enum { pRes, pFormant, pAttack, pRelease, pMix, pOutput, pBands, pLow, pHigh, pSib, pBright, pCarNoise, pFreeze,
           pFlatten, pSmooth };   // v51: carrier whitening, envelope ripple filter
    static constexpr int kMaxB = 256;
    static constexpr std::array<int, 9> kBandChoices { 8, 12, 16, 24, 32, 40, 64, 128, 256 };
    static constexpr float muteDb = -60.0f, maxBandDb = 12.0f;
    static constexpr double kAnalysisComp = 1.0;      // v51 level match of the 3-stage analysis (set from the test bench)
    std::array<std::atomic<float>, kMaxB> bandGainDb {}, bandModDepth {};
    int bandCount() const noexcept
    {
        return kBandChoices[(size_t) std::clamp (pi (pBands), 0, (int) kBandChoices.size() - 1)];
    }
    void saveExtra (ExtraData& extra) const override
    {
        const auto save = [&extra] (const char* key, const auto& settings)
        {
            std::vector<float> values;
            values.reserve (kMaxB);
            for (const auto& value : settings) values.push_back (value.load (std::memory_order_relaxed));
            while (! values.empty() && values.back() == 0.0f) values.pop_back();
            if (values.empty()) extra.arrays.erase (key);
            else extra.arrays[key] = std::move (values);
        };
        save ("vocoderBandGainDb", bandGainDb);
        save ("vocoderBandModDepth", bandModDepth);
    }
    void loadExtra (const ExtraData& extra) override
    {
        const auto load = [&extra] (const char* key, auto& settings, float low, float high)
        {
            const auto it = extra.arrays.find (key);
            for (size_t i = 0; i < settings.size(); ++i)
            {
                const float value = it != extra.arrays.end() && i < it->second.size() ? it->second[i] : 0.0f;
                settings[i].store (std::isfinite (value) ? std::clamp (value, low, high) : 0.0f, std::memory_order_relaxed);
            }
        };
        load ("vocoderBandGainDb", bandGainDb, muteDb, maxBandDb);
        load ("vocoderBandModDepth", bandModDepth, -1.0f, 1.0f);
    }
    struct Coefficients
    {
        double a1 = 1.0, a2 = 0.0, a3 = 0.0, k = 1.0;
        static Coefficients make (double g, double damping) noexcept
        {
            const double a = 1.0 / (1.0 + g * (g + damping));
            return { a, g * a, g * g * a, damping };
        }
    };
    struct SVF
    {
        double ic1 = 0, ic2 = 0;
        inline double bp (double v0, const Coefficients& c) noexcept
        {
            const double v3 = v0 - ic2, v1 = c.a1 * ic1 + c.a2 * v3, v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
            ic1 = 2.0 * v1 - ic1; ic2 = 2.0 * v2 - ic2;
            return v1 * c.k;
        }
    };
    struct S
    {
        SVF mod[2][kMaxB][3], car[2][kMaxB][3];       // v51: 3-stage (6th-order) analysis: far less bleed between bands
        Coefficients analysis[kMaxB], synthesis[kMaxB];
        double gain[kMaxB] {};
        float editGain[kMaxB] {}, editDepth[kMaxB] {};
        bool editedBandsReady = false;
        std::array<double, 7> design { -1.0 };
        double env2[kMaxB] {}, env[kMaxB] {};
        // v51: smoothed envelope (ripple filter), carrier band energy for whitening, per-band smoothing coefficient
        double envS[kMaxB] {}, car2[kMaxB] {}, flatG[kMaxB] {}, smoothA[kMaxB] {};
        int flatTick = 0;
        BQ sib[2][2], carrierHigh[2];
        double sibEnergy = 0.0, voiceEnergy = 0.0, carrierEnergy = 0.0, mix = -1.0;
        double guardGain = 1.0, outputGain = -1.0;
        uint32_t seed = 22222;
    };
    VoiceSlots<S> st;
    std::array<std::atomic<float>, kMaxB> bandLevels {};
    std::atomic<int> activeBands { 0 };
    std::atomic_flag meterWrite = ATOMIC_FLAG_INIT;
    int64_t meterSample = -1; // accessed only by the current meter writer
    uint64_t meterAge = 0;
    void prepare (float s) override
    {
        Node::prepare (s);
        st.clear();
        reserveVoices (voiceReserve);
        meterSample = -1;
        meterAge = 0;
        activeBands.store (0, std::memory_order_relaxed);
        for (auto& level : bandLevels) level.store (0.0f, std::memory_order_relaxed);
    }
    void reserveVoices (int count) override
    {
        const auto rate = sr;
        st.ensure (count, [rate] (S& voice, int index)
        {
            voice.seed += 7919u * (uint32_t) index;
            for (auto& channel : voice.sib)
                for (auto& filter : channel) filter.highpass (5200.0, 0.7071, rate);
            for (auto& filter : voice.carrierHigh) filter.highpass (3500.0, 0.7071, rate);
        });
    }
    // v66: modulator (port 1) and output feeds for the editor's spectrum analyser behind the bands
    FloatRing ringIn { 1 << 13 }, ringOut { 1 << 13 };
    const FloatRing* displayRingN (int i) const override { return i == 0 ? &ringIn : i == 1 ? &ringOut : nullptr; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        processVocoder (c, in, out);
        if (c.voice == 0 && c.n > 0 && c.n <= kMaxBlock)
        {
            float mi[kMaxBlock], mo[kMaxBlock];
            for (int i = 0; i < c.n; ++i) { mi[i] = 0.5f * (in[2][i] + in[3][i]); mo[i] = 0.5f * (out[0][i] + out[1][i]); }
            ringIn.write (mi, c.n); ringOut.write (mo, c.n);
        }
    }
    void processVocoder (const Ctx& c, const float* const* in, float* const* out)
    {
        auto* state = st.get (c.voice);
        if (state == nullptr)
        {
            const float dry = 1.0f - p (pMix);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < c.n; ++i) FXP_OUT (0, ch)[i] = FXP_IN (0, ch)[i] * dry;
            return;
        }
        auto& s = *state;
        const double fs = c.sr;
        const int B = bandCount();
        const double lo = std::max (20.0f, p (pLow)), hi = std::max (lo * 2.0, std::min ((double) p (pHigh), fs * 0.45));
        const std::array<double, 7> design { (double) B, lo, hi, p (pRes), p (pFormant), p (pBright), fs };
        if (design != s.design)
        {
            const double ratio = std::pow (hi / lo, 1.0 / (B - 1));
            // Overlap adjacent analysis bands even at high band counts. This
            // preserves the spectral envelope between their center frequencies.
            const double bandwidth = std::exp2 (std::log2 (ratio) * (1.45 - 0.72 * design[3]) * 0.5);
            const double relativeWidth = bandwidth - 1.0 / bandwidth;
            const double damping = relativeWidth / 0.78;
            const double shift = std::exp2 (design[4] / 12.0);
            double frequency = lo;
            for (int b = 0; b < B; ++b, frequency *= ratio)
            {
                const double shifted = frequency * shift;
                // Keep detection usable as the center frequencies get closer.
                // The tighter synthesis filters still give each band a distinct control.
                const double analysisWidth = std::max ({ damping * 1.3, 0.058, 14.0 / frequency });   // v51: wider per stage, 3 stages
                const double carrierWidth = std::max ({ damping * 1.22, 0.031, 7.0 / shifted });
                const auto coefficient = [fs] (double f, double k)
                {
                    return Coefficients::make (std::tan (kPiD * std::clamp (f, 15.0, fs * 0.46) / fs), k);
                };
                s.analysis[b] = coefficient (frequency, analysisWidth);
                s.synthesis[b] = coefficient (shifted, carrierWidth);
                const double edge = std::clamp ((0.46 * fs - shifted) / (0.06 * fs), 0.0, 1.0);
                const double tilt = std::pow (10.0, design[5] / 20.0 * (2.0 * b / (B - 1) - 1.0));
                // The bandpass is already unity at its center. A bounded tilt
                // compensates narrow bass bands without boosting by bandwidth
                // measured as a fraction of Nyquist.
                const double balance = 1.0;
                const double overlapGain = (damping * 1.22) / carrierWidth;
                s.gain[b] = edge * tilt * balance * overlapGain;
                // ripple filter: a 2nd smoothing pole well below the band's own frequency removes the AM sidebands
                // (grit / buzz) the rectified band would otherwise add, without slowing the high bands
                s.smoothA[b] = 1.0 - std::exp (-2.0 * kPiD * std::clamp (frequency * 0.22, 12.0, 600.0) / fs);
            }
            const int oldBands = (int) s.design[0];
            if (B != oldBands)
            {
                std::array<double, kMaxB> oldEnergy {};
                if (oldBands > 1) std::copy_n (s.env2, oldBands, oldEnergy.begin());
                const double oldSpan = oldBands > 1 ? std::log (s.design[2] / s.design[1]) : 1.0;
                const double position0 = oldBands > 1 ? std::log (lo / s.design[1]) * (oldBands - 1) / oldSpan : -1.0;
                const double delta = oldBands > 1 ? std::log (ratio) * (oldBands - 1) / oldSpan : 0.0;
                for (int b = 0; b < B; ++b)
                {
                    // Preserve the envelope by frequency. The same index can refer
                    // to a completely different frequency after a band-count change.
                    const double position = position0 + b * delta;
                    s.env2[b] = 0.0;
                    if (position >= 0.0 && position <= oldBands - 1 + 1.0e-9)
                    {
                        const double index = std::min (position, (double) (oldBands - 1));
                        const int left = (int) index, right = std::min (left + 1, oldBands - 1);
                        s.env2[b] = oldEnergy[(size_t) left] + (oldEnergy[(size_t) right] - oldEnergy[(size_t) left]) * (index - left);
                    }
                    s.env[b] = std::sqrt (s.env2[b]);
                    for (int ch = 0; ch < 2; ++ch)
                        for (int stage = 0; stage < 3; ++stage)
                        {
                            s.mod[ch][b][stage] = SVF {};
                            s.car[ch][b][stage] = SVF {};
                        }
                }
                s.editedBandsReady = false;
            }
            s.design = design;
        }
        const double att = 1.0 - std::exp (-1.0 / (std::max (0.1f, p (pAttack)) * 0.001 * fs));
        const double rel = 1.0 - std::exp (-1.0 / (std::max (1.0f, p (pRelease)) * 0.001 * fs));
        const float mix = p (pMix);
        const double outG = dbToGain (p (pOutput));
        const double sibAmt = p (pSib) * 0.55, carNoise = p (pCarNoise) * 0.35;
        const bool freeze = pi (pFreeze) == 1;
        if (s.mix < 0.0) s.mix = mix;
        if (s.outputGain < 0.0) s.outputGain = outG;
        const double mixStep = 1.0 - std::exp (-1.0 / (0.010 * fs));
        const double sibStep = 1.0 - std::exp (-1.0 / (0.009 * fs));
        const double guardRelease = 1.0 - std::exp (-1.0 / (0.050 * fs));
        const double bandScale = 4.4 * 1.6 * std::sqrt (32.0 / std::min (B, 64));   // v51: x1.6 = the level of the tighter v51 synthesis bands   // v29: +2.8 dB for the tighter, more defined bands
        const float blockBlend = (float) (1.0 - std::exp (-(double) c.n / (0.008 * fs)));
        const float inverseBlock = 1.0f / (float) std::max (1, c.n);
        std::array<float, kMaxB> gainStep, depthStep;
        bool modulated = false;
        for (int b = 0; b < B; ++b)
        {
            const float db = bandGainDb[(size_t) b].load (std::memory_order_relaxed);
            const float gain = db <= muteDb ? 0.0f : db == 0.0f ? 1.0f : dbToGain (db);
            const float depth = bandModDepth[(size_t) b].load (std::memory_order_relaxed);
            if (! s.editedBandsReady) { s.editGain[b] = gain; s.editDepth[b] = depth; }
            gainStep[(size_t) b] = (gain - s.editGain[b]) * blockBlend * inverseBlock;
            depthStep[(size_t) b] = (depth - s.editDepth[b]) * blockBlend * inverseBlock;
            modulated |= std::abs (depth) > 1.0e-5f || std::abs (s.editDepth[b]) > 1.0e-5f;
        }
        s.editedBandsReady = true;
        float lastCv = 0.0f;
        const double flatten = std::clamp ((double) p (pFlatten), 0.0, 1.0);
        const double smoothAmt = std::clamp ((double) p (pSmooth), 0.0, 1.0);
        const double carA = 1.0 - std::exp (-1.0 / (0.012 * fs));
        for (int i = 0; i < c.n; ++i)
        {
            const double modulator[2] { FXP_IN (1, 0)[i], FXP_IN (1, 1)[i] };
            const float cv = modulated ? clampf (0.5f * (FXP_IN (2, 0)[i] + FXP_IN (2, 1)[i]), -1.0f, 1.0f) : 0.0f;
            lastCv = cv;
            double cl = FXP_IN (0, 0)[i], cr = FXP_IN (0, 1)[i];
            if (carNoise > 0)
            {
                const auto noise = [&s, carNoise]
                {
                    s.seed = s.seed * 1664525u + 1013904223u;
                    return ((double) (s.seed >> 9) * (1.0 / 4194304.0) - 1.0) * carNoise;
                };
                cl += noise(); cr += noise();
            }
            double yl = 0, yr = 0;
            for (int b = 0; b < B; ++b)
            {
                if (! freeze)
                {
                    const auto& a = s.analysis[b];
                    const double ml = s.mod[0][b][2].bp (s.mod[0][b][1].bp (s.mod[0][b][0].bp (modulator[0], a), a), a);
                    const double mr = s.mod[1][b][2].bp (s.mod[1][b][1].bp (s.mod[1][b][0].bp (modulator[1], a), a), a);
                    const double e2 = 0.5 * (ml * ml + mr * mr) * kAnalysisComp;
                    s.env2[b] += (e2 - s.env2[b]) * (e2 > s.env2[b] ? att : rel);
                    s.env[b] = std::sqrt (s.env2[b]);           // RMS follower
                }
                s.editGain[b] += gainStep[(size_t) b];
                s.editDepth[b] += depthStep[(size_t) b];
                const float bandGain = s.editGain[b] * (1.0f + cv * s.editDepth[b]);
                s.envS[b] += (s.env[b] - s.envS[b]) * s.smoothA[b];
                const double envUsed = s.env[b] + (s.envS[b] - s.env[b]) * smoothAmt;
                const auto& filter = s.synthesis[b];
                const double left = s.car[0][b][0].bp (cl, filter);
                const double right = s.car[1][b][0].bp (cr, filter);
                const double narrowL = s.car[0][b][1].bp (left, filter);
                const double narrowR = s.car[1][b][1].bp (right, filter);
                // v51: the body now comes from the 4th- and 6th-order carrier bands (the 2nd-order part let loud low
                // bands leak carrier treble 20-30 dB above what the voice asked for: hiss and mush)
                const double tightL = s.car[0][b][2].bp (narrowL, filter);
                const double tightR = s.car[1][b][2].bp (narrowR, filter);
                // carrier whitening: bands where the carrier is weak (a saw's top, gaps between harmonics) are lifted
                // and dominant ones tamed, so the voice's spectrum - not the carrier's - shapes the output
                s.car2[b] += (0.5 * (left * left + right * right) - s.car2[b]) * carA;
                if (s.flatG[b] <= 0.0) s.flatG[b] = 1.0;
                const double env = envUsed * s.gain[b] * bandGain * (flatten > 0.0 ? s.flatG[b] : 1.0);
                yl += (0.12 * left + 0.48 * narrowL + 0.62 * tightL) * env;
                yr += (0.12 * right + 0.48 * narrowR + 0.62 * tightR) * env;
            }
            if (flatten > 0.0 && ++s.flatTick >= 16)
            {
                s.flatTick = 0;
                double mean = 0.0; for (int b = 0; b < B; ++b) mean += s.car2[b];
                mean = mean / B + 1.0e-12;
                for (int b = 0; b < B; ++b)
                {
                    // gain = (band / mean)^(-flatten / 2) on power, limited to +-12 dB, never lifting silence
                    const double carRel = (s.car2[b] + 1.0e-9 * mean) / mean;
                    const double target = std::clamp (std::pow (carRel, -0.5 * flatten), 0.25, 4.0) * std::min (1.0, mean / 1.0e-7);
                    s.flatG[b] += (std::max (target, 0.0) - s.flatG[b]) * 0.25;
                }
            }
            // Unvoiced details shape the upper carrier band. The modulator
            // waveform never leaks into the wet output.
            const double hl = s.sib[0][1].tick (s.sib[0][0].tick (modulator[0]));
            const double hr = s.sib[1][1].tick (s.sib[1][0].tick (modulator[1]));
            s.sibEnergy += (0.5 * (hl * hl + hr * hr) - s.sibEnergy) * sibStep;
            s.voiceEnergy += (0.5 * (modulator[0] * modulator[0] + modulator[1] * modulator[1]) - s.voiceEnergy) * sibStep;
            s.carrierEnergy += (0.5 * (cl * cl + cr * cr) - s.carrierEnergy) * sibStep;
            const double voicedCarrier = s.carrierEnergy / (s.carrierEnergy + 1.0e-4);
            const double unvoiced = freeze ? 0.0 : sibAmt * voicedCarrier
                * std::clamp (4.0 * s.sibEnergy / (s.voiceEnergy + 1.0e-9) - 0.08, 0.0, 1.0)
                * std::min (1.0, 5.0 * std::sqrt (s.sibEnergy));
            const double highL = s.carrierHigh[0].tick (cl), highR = s.carrierHigh[1].tick (cr);
            s.outputGain += (outG - s.outputGain) * mixStep;
            const double topShape = s.editGain[B - 1] * (1.0f + cv * s.editDepth[B - 1]);
            const double wl = (yl * bandScale + highL * unvoiced * topShape) * s.outputGain;
            const double wr = (yr * bandScale + highR * unvoiced * topShape) * s.outputGain;
            // Wet-only stereo peak guard. Both channels share gain so a hot
            // carrier or modulator cannot pull the image to either side.
            const double peak = std::max (std::abs (wl), std::abs (wr));
            double safeGain = 1.0;
            if (peak > 0.80)
            {
                const double over = (peak - 0.80) / 0.15;
                safeGain = (0.80 + 0.15 * (over / (1.0 + over))) / peak;
            }
            s.guardGain = std::min (safeGain, s.guardGain + (1.0 - s.guardGain) * guardRelease);
            s.mix += (mix - s.mix) * mixStep;
            FXP_OUT (0, 0)[i] = (float) (FXP_IN (0, 0)[i] * (1.0 - s.mix) + wl * s.guardGain * s.mix);
            FXP_OUT (0, 1)[i] = (float) (FXP_IN (0, 1)[i] * (1.0 - s.mix) + wr * s.guardGain * s.mix);
        }
        // v51: flush decayed filter / envelope state so silent tails never run on denormals
        for (int b = 0; b < B; ++b)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int stage = 0; stage < 3; ++stage)
                {
                    auto& m = s.mod[ch][b][stage]; auto& cr = s.car[ch][b][stage];
                    if (std::abs (m.ic1) < 1.0e-30) m.ic1 = 0.0; if (std::abs (m.ic2) < 1.0e-30) m.ic2 = 0.0;
                    if (std::abs (cr.ic1) < 1.0e-30) cr.ic1 = 0.0; if (std::abs (cr.ic2) < 1.0e-30) cr.ic2 = 0.0;
                }
            if (s.env2[b] < 1.0e-30) { s.env2[b] = 0.0; s.env[b] = 0.0; }
            if (s.envS[b] < 1.0e-30) s.envS[b] = 0.0;
            if (s.car2[b] < 1.0e-30) s.car2[b] = 0.0;
        }
        if (! meterWrite.test_and_set (std::memory_order_acquire))
        {
            const int64_t sample = c.gi ? c.gi->sampleCounter : 0;
            const uint64_t age = c.vi ? c.vi->age : 0;
            if (sample != meterSample || age >= meterAge)
            {
                for (int b = 0; b < B; ++b)
                    bandLevels[(size_t) b].store ((float) s.env[b] * s.editGain[b] * (1.0f + lastCv * s.editDepth[b]), std::memory_order_relaxed);
                activeBands.store (B, std::memory_order_release);
                meterSample = sample;
                meterAge = age;
            }
            meterWrite.clear (std::memory_order_release);
        }
    }
};
} // namespace sg::fxpro
