// =============================================================================
//  Spectra Grid - Resonator (see SGResonator.h)
//  Each mode is a complex one-pole resonator  z <- p z + x,  p = R e^{iw}: exactly stable, glides
//  without clicks when the pitch moves, and its sine-phase output starts at zero. The modes are
//  processed eight at a time (independent lanes the compiler turns into SIMD).
// =============================================================================
#include "SGResonator.h"
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <cstring>
#include <algorithm>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace reso
{
const char* const* modelNames()
{
    static const char* const n[kNumModels] = { "String", "Beam", "Squared", "Bell", "Membrane", "Plate", "Drumhead", "Djembe",
                                               "Vibraphone", "Marimba", "Open Tube", "Closed Tube", "Manual" };
    return n;
}
bool modelIs2D (int m) { return m == 2 || m == 4 || m == 5 || m == 6 || m == 7; }

namespace
{
// zeros of the Bessel function J_m (McMahon's expansion, a few 0.1 % at worst for the modes that matter)
double besselZero (int m, int k)
{
    const double mu = 4.0 * m * m, b = (k + 0.5 * m - 0.25) * kPi;
    const double e = 8.0 * b;
    return b - (mu - 1) / e - 4 * (mu - 1) * (7 * mu - 31) / (3 * e * e * e)
             - 32 * (mu - 1) * (83 * mu * mu - 982 * mu + 3779) / (15 * std::pow (e, 5));
}
struct Table { std::vector<float> r; std::vector<ModeIndex> idx; };
Table build (int model)
{
    Table t;
    struct E { double r; int a, b; };
    std::vector<E> e;
    auto beam = [] (int n) -> double   // free-free bar, n >= 1
    {
        static const double first[5] = { 1.0, 2.7565, 5.4039, 8.9330, 13.3443 };
        if (n <= 5) return first[n - 1];
        const double x = (2.0 * n + 1.0) / 3.0;
        return x * x * (4.7300407 * 4.7300407) / (4.712388980 * 4.712388980) / (4.7300407 * 4.7300407 / (4.712388980 * 4.712388980));
    };
    switch (model)
    {
        case 0: case 10: for (int n = 1; n <= kMaxModes; ++n) e.push_back ({ (double) n, n, 0 }); break;                // string, open tube
        case 11: for (int n = 1; n <= kMaxModes; ++n) e.push_back ({ (double) (2 * n - 1), 2 * n - 1, 0 }); break;      // closed tube: odd
        case 1: for (int n = 1; n <= kMaxModes; ++n) e.push_back ({ beam (n), n, 0 }); break;
        case 8: case 9:
        {
            const double t3[3] = { 1.0, model == 8 ? 4.0 : 3.92, model == 8 ? 10.0 : 9.2 };
            for (int n = 1; n <= kMaxModes; ++n) e.push_back ({ n <= 3 ? t3[n - 1] : beam (n) * t3[2] / beam (3), n, 0 });
            break;
        }
        case 3:   // minor-third church bell: hum, prime, tierce, quint, nominal ... then a stretched series
        {
            const double b[16] = { 0.5, 1.0, 1.2, 1.5, 2.0, 2.5, 2.667, 3.0, 4.0, 4.5, 5.333, 6.0, 6.667, 8.0, 9.0, 10.67 };
            for (int n = 0; n < kMaxModes; ++n) e.push_back ({ n < 16 ? b[n] : 10.67 * std::pow (1.075, n - 15) * (1.0 + 0.013 * std::sin (n * 2.3)), n + 1, 0 });
            break;
        }
        case 2: case 5:   // square membrane (sqrt(m^2 + k^2)) / simply supported square plate (m^2 + k^2)
            for (int m = 1; m <= 40; ++m) for (int k = m; k <= 40; ++k)
                e.push_back ({ model == 2 ? std::sqrt ((double) (m * m + k * k)) / std::sqrt (2.0) : (double) (m * m + k * k) / 2.0, m, k });
            break;
        case 4: case 6: case 7:   // circular membrane / drumhead (air loading) / djembe (+ the body's Helmholtz mode)
        {
            const double j01 = besselZero (0, 1);
            for (int m = 0; m < 48; ++m) for (int k = 1; k <= 24; ++k)
            {
                double r = besselZero (m, k) / j01;
                if (model == 6) r = std::pow (r, 0.82) * (m == 0 ? 1.12 : 1.0);
                if (model == 7) r = std::pow (r, 0.9);
                e.push_back ({ r, m, k });
            }
            if (model == 7) e.push_back ({ 0.42, 0, 0 });
            break;
        }
        default: for (int n = 1; n <= kManual; ++n) e.push_back ({ (double) n, n, 0 }); break;      // manual: harmonic
    }
    std::stable_sort (e.begin(), e.end(), [] (const E& a, const E& b) { return a.r < b.r; });
    for (auto& x : e)
    {
        if ((int) t.r.size() >= kMaxModes) break;
        if (! t.r.empty() && std::abs (x.r - t.r.back()) < 1.0e-4) continue;   // degenerate pairs ring as one mode
        t.r.push_back ((float) x.r); t.idx.push_back ({ (uint16_t) x.a, (uint16_t) x.b });
    }
    while ((int) t.r.size() < kMaxModes) { t.r.push_back (t.r.back() * 1.01f); t.idx.push_back ({ 1, 0 }); }
    return t;
}
const Table& table (int model)
{
    static const std::vector<Table> all = [] { std::vector<Table> v; for (int m = 0; m < kNumModels; ++m) v.push_back (build (m)); return v; }();
    return all[(size_t) std::clamp (model, 0, kNumModels - 1)];
}
} // namespace
const std::vector<float>& modelRatios (int model) { return table (model).r; }
const std::vector<ModeIndex>& modelIndices (int model) { return table (model).idx; }
} // namespace reso

using namespace reso;

// sin / cos for w in [0, pi]: polynomials around pi/2, renormalised by the caller
static inline void sinCos0Pi (float w, float& s, float& c) noexcept
{
    const float y = w - 1.5707963267948966f, y2 = y * y;
    const float sy = y * (1.0f + y2 * (-1.0f / 6 + y2 * (1.0f / 120 + y2 * (-1.0f / 5040 + y2 * (1.0f / 362880)))));
    const float cy = 1.0f + y2 * (-0.5f + y2 * (1.0f / 24 + y2 * (-1.0f / 720 + y2 * (1.0f / 40320 + y2 * (-1.0f / 3628800)))));
    s = cy; c = -sy;     // sin(w) = cos(y), cos(w) = -sin(y)
}

ResonatorNode::ResonatorNode (const NodeSpec& s) : Node (s)
{
    for (int b = 0; b < 2; ++b)
    {
        for (auto& x : live[b]) x.store (0.0f);
        for (int k = 0; k < kManual; ++k) manual[b][k].store (1.0f / std::sqrt ((float) (k + 1)));
        for (auto& x : edit[b]) x.store (1.0f);
    }
}

void ResonatorNode::prepare (float sampleRate)
{
    Node::prepare (sampleRate);
    reserveVoices (voiceReserve);
}

void ResonatorNode::reserveVoices (int n)
{
    slots.ensure (n, [] (Voice& v, int i) { v.rng = 0x9E3779B9u ^ (uint32_t) (i * 7919 + 17); });
}

void ResonatorNode::setManualGain (int body, int k, float g) noexcept
{
    if (body < 0 || body > 1 || k < 0 || k >= kManual) return;
    manual[body][k].store (clampf (g, 0.0f, 1.0f), std::memory_order_relaxed);
    manualVersion.fetch_add (1, std::memory_order_relaxed);
}

void ResonatorNode::setModeEdit (int body, int k, float g) noexcept
{
    if (body < 0 || body > 1 || k < 0 || k >= kMaxModes) return;
    edit[body][(size_t) k].store (clampf (g, 0.0f, 8.0f), std::memory_order_relaxed);
    manualVersion.fetch_add (1, std::memory_order_relaxed);
}

void ResonatorNode::resetModeEdits (int body) noexcept
{
    if (body < 0 || body > 1) return;
    for (auto& x : edit[body]) x.store (1.0f, std::memory_order_relaxed);
    manualVersion.fetch_add (1, std::memory_order_relaxed);
}

bool ResonatorNode::hasModeEdits (int body) const noexcept
{
    if (body < 0 || body > 1) return false;
    for (auto& x : edit[body]) if (x.load (std::memory_order_relaxed) != 1.0f) return true;
    return false;
}

void ResonatorNode::noteOn (int v, const VoiceInfo& vi)
{
    auto* s = slots.get (v);
    if (s == nullptr) return;
    for (auto& b : s->b)
    {
        std::memset (b.re, 0, sizeof (b.re)); std::memset (b.im, 0, sizeof (b.im));
        b.released = false; b.asleep = true; b.yPrev = 0; b.key = 0; b.f0 = -1.0f;
    }
    s->nEnv = 0; s->nStage = 0; s->svfIc1 = s->svfIc2 = 0; s->pulsePos = -1;
    s->prevGate = 0; s->prevTrig = 0; s->vel = vi.velocity; s->fresh = true;
}

void ResonatorNode::strike (Voice& v, float vel) const
{
    const float stiff = clampf (p (1), 0.0f, 1.0f);
    const float lenSec = 0.008f * std::pow (0.00625f, std::sqrt (stiff));      // 8 ms (soft felt) .. 0.05 ms (hard)
    v.pulseLen = std::max (1, (int) (lenSec * sr));
    v.pulsePos = 0;
    const float velGain = 1.0f - p (2) + p (2) * vel;
    v.pulseAmp = velGain * 2.0f / (float) v.pulseLen;                          // unit-area pulse x velocity
    v.vel = vel;
    v.nStage = 1;
    v.b[0].asleep = v.b[1].asleep = false;
}

// gains, decays and stereo placement of the modes (only when the parameters move)
void ResonatorNode::buildBody (Body& b, int body, float decay, float damping, float tone, float hit, float inharm, bool released) const
{
    const int model = std::clamp ((int) std::lround (bodyParam (body, Model)), 0, kNumModels - 1);
    const int want = std::clamp ((int) std::lround (bodyParam (body, Partials)), 1, kMaxModes);
    const auto& tb = modelRatios (model);
    const auto& ix = modelIndices (model);
    const float inh = clampf (inharm, -1.0f, 1.0f);
    const float rel = clampf (bodyParam (body, Release), 0.0f, 1.0f);
    const float width = clampf (p (kWidth), 0.0f, 1.0f);
    const bool twoD = modelIs2D (model);
    const int n = model == 12 ? std::min (want, kManual) : want;
    const float h = 0.02f + 0.48f * clampf (hit, 0.0f, 1.0f);
    double sum2 = 0;
    for (int k = 0; k < n; ++k)
    {
        float r = tb[(size_t) k];
        if (inh != 0.0f) r *= std::pow (r, inh * 0.12f);      // stretch / compress the series
        b.w1[k] = r;
        // amplitude: body family, strike position, brightness tilt
        float g = model == 0 || model == 10 || model == 11 ? 1.0f / std::pow ((float) (k + 1), 0.6f) : 1.0f / std::sqrt (std::max (0.5f, r));
        if (model == 12) g = manual[body][(size_t) k].load (std::memory_order_relaxed);
        else g *= edit[body][(size_t) k].load (std::memory_order_relaxed);
        if (twoD)
        {
            const int m = ix[(size_t) k].a;      // angular order: a hit in the centre only excites m = 0
            if (model == 2 || model == 5) g *= std::abs (std::sin (kPi * (float) ix[(size_t) k].a * h)) * std::abs (std::sin (kPi * (float) ix[(size_t) k].b * h * 0.93f + 0.3f));
            else g *= m == 0 ? 1.0f - 0.7f * h : std::pow (std::min (1.0f, h * 2.1f), 0.6f * (float) m);
        }
        else if (model != 12 && model != 3) g *= std::abs (std::sin (kPi * (float) ix[(size_t) k].a * h));
        g *= std::pow (std::max (0.1f, r), tone * 1.2f);
        // decay: higher modes die faster with damping (material)
        float t60 = std::max (0.004f, decay * std::pow (std::max (0.1f, r), -damping * 1.6f));
        if (released) t60 = std::max (0.004f, t60 * (0.015f + 0.985f * rel * rel));
        b.R[k] = std::exp (-6.9078f / (t60 * sr));
        // stereo: a fixed scatter per mode
        const float pan = width * (((k * 2654435761u) >> 16 & 0xff) / 127.5f - 1.0f) * (k == 0 ? 0.0f : 1.0f);
        b.gl[k] = g * std::sqrt (0.5f * (1.0f - pan)); b.gr[k] = g * std::sqrt (0.5f * (1.0f + pan));
        sum2 += (double) g * g;
    }
    // constant loudness whatever the number of modes
    const float norm = sum2 > 0 ? 0.35f / (float) std::sqrt (sum2) : 0.0f;
    for (int k = 0; k < n; ++k) { b.bgl[k] = b.gl[k] *= norm; b.bgr[k] = b.gr[k] *= norm; }
    const int padded = (n + 7) & ~7;
    for (int k = n; k < padded; ++k) { b.gl[k] = b.gr[k] = b.bgl[k] = b.bgr[k] = b.gm[k] = 0; b.w1[k] = 0; b.R[k] = 0; b.re[k] = b.im[k] = 0; }
    b.n = padded;
    b.f0 = -1.0f;      // poles must be rebuilt
}

void ResonatorNode::setPoles (Body& b, int body, float f0) const
{
    const float lim = 0.97f * kPi;
    const float wf = kTwoPi * f0 / sr;
    // the body's high cut / low cut follow the pitch: applied to the mode gains (smoothly, -48 / -24 dB per octave)
    const float hc = clampf (bodyParam (body, Cutoff), 20.0f, 20000.0f), lc = clampf (bodyParam (body, LowCut), 1.0f, 20000.0f);
    const bool band = hc < 19999.0f || lc > 1.5f;
    for (int k = 0; k < b.n; ++k)
    {
        const float w = wf * b.w1[k];
        if (w <= 0.0f || w >= lim) { b.pr[k] = 0; b.pi[k] = 0; b.gl[k] = b.gr[k] = b.gm[k] = 0; continue; }     // above Nyquist: silent
        float s, c; sinCos0Pi (w, s, c);
        const float m = b.R[k] / std::sqrt (s * s + c * c);
        b.pr[k] = c * m; b.pi[k] = s * m;
        float att = 1.0f;
        if (band)
        {
            const float f = f0 * b.w1[k];
            const float u = f / hc, u2 = u * u, u4 = u2 * u2;
            att = 1.0f / std::sqrt (1.0f + u4 * u4);
            if (lc > 1.5f) { const float l = f / lc, l2 = l * l, l4 = l2 * l2; att *= l4 / (1.0f + l4); }
        }
        b.gl[k] = b.bgl[k] * att; b.gr[k] = b.bgr[k] * att;
        b.gm[k] = 0.5f * (b.gl[k] + b.gr[k]);
    }
    double n2 = 0; for (int k = 0; k < b.n; ++k) n2 += (double) b.gm[k] * b.gm[k];
    b.gmNorm = (float) std::sqrt (n2);
    b.f0 = f0;
}

// one sample of a body: update independent resonant modes in JUCE SIMD lanes
static inline void runBody (float* __restrict re, float* __restrict im, const float* __restrict pr, const float* __restrict pi,
                            const float* __restrict gl, const float* __restrict gr, int n, float x, float& yl, float& yr) noexcept
{
    using V = juce::dsp::SIMDRegister<float>;
    constexpr int width = (int) V::size();

    if constexpr (width <= 8 && (8 % width) == 0)
    {
        // Keep eight independent accumulation lanes, matching the scalar path's
        // reduction order while vectorising the complex resonator recurrence.
        V sumL[8] {}, sumR[8] {};
        for (int k0 = 0; k0 < n; k0 += 8)
            for (int lane = 0; lane < 8; lane += width)
            {
                const int k = k0 + lane;
                const V a = V::fromRawArray (re + k), b = V::fromRawArray (im + k);
                const V realPole = V::fromRawArray (pr + k), imagPole = V::fromRawArray (pi + k);
                const V nr = realPole * a - imagPole * b + x;
                const V ni = realPole * b + imagPole * a;
                nr.copyToRawArray (re + k);
                ni.copyToRawArray (im + k);
                const int bucket = lane / width;
                sumL[bucket] += V::fromRawArray (gl + k) * ni;
                sumR[bucket] += V::fromRawArray (gr + k) * ni;
            }

        float al[8], ar[8];
        for (int j = 0; j < 8; ++j)
        {
            const int bucket = j / width, element = j % width;
            al[j] = sumL[bucket][(size_t) element];
            ar[j] = sumR[bucket][(size_t) element];
        }
        yl = ((al[0] + al[1]) + (al[2] + al[3])) + ((al[4] + al[5]) + (al[6] + al[7]));
        yr = ((ar[0] + ar[1]) + (ar[2] + ar[3])) + ((ar[4] + ar[5]) + (ar[6] + ar[7]));
    }
    else
    {
        float al[8] = {}, ar[8] = {};
        for (int k0 = 0; k0 < n; k0 += 8)
            for (int j = 0; j < 8; ++j)
            {
                const int k = k0 + j;
                const float a = re[k], b = im[k];
                const float nr = pr[k] * a - pi[k] * b + x;
                const float ni = pr[k] * b + pi[k] * a;
                re[k] = nr; im[k] = ni;
                al[j] += gl[k] * ni; ar[j] += gr[k] * ni;
            }
        yl = ((al[0] + al[1]) + (al[2] + al[3])) + ((al[4] + al[5]) + (al[6] + al[7]));
        yr = ((ar[0] + ar[1]) + (ar[2] + ar[3])) + ((ar[4] + ar[5]) + (ar[6] + ar[7]));
    }
}

void ResonatorNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto* vp = slots.get (c.perVoice ? c.voice : 0);
    if (vp == nullptr) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
    auto& v = *vp;
    const VoiceInfo* vi = c.vi;
    if (v.fresh) { v.vel = vi ? vi->velocity : 0.8f; v.fresh = false; }
    const int structure = std::clamp ((int) std::lround (p (kStructure)), 0, 4);   // A only, Parallel, Serial, Coupled, B only
    const bool useA = structure != 4;
    const bool useB = structure != 0;
    const bool bOnly = structure == 4;
    const float gain = std::pow (10.0f, p (kGain) / 20.0f);
    // noise exciter
    const int nType = std::clamp ((int) std::lround (p (4)), 0, 2), nTo = std::clamp ((int) std::lround (p (11)), 0, 2);
    const float nCut = clampf (p (5), 20.0f, c.sr * 0.45f);
    const float ng = std::tan (kPi * nCut / c.sr), nk = 2.0f - 1.9f * clampf (p (6), 0.0f, 1.0f);
    const float na1 = 1.0f / (1.0f + ng * (ng + nk)), na2 = ng * na1, na3 = ng * na2;
    auto msToCoef = [&c] (float ms) { return 1.0f - std::exp (-1.0f / (std::max (0.05f, ms) * 0.001f * c.sr)); };
    const float nAtt = msToCoef (p (7)), nDec = msToCoef (p (8)), nSus = clampf (p (9), 0.0f, 1.0f), nRel = msToCoef (p (10));
    const float inLvl = clampf (p (12), 0.0f, 2.0f);
    const bool newest = vi == nullptr || ! c.perVoice || vi->age >= newestAge.load (std::memory_order_relaxed);
    if (newest && vi) newestAge.store (vi->age, std::memory_order_relaxed);
    float* outL = SG_OUT (0, 0); float* outR = SG_OUT (0, 1);
    const int mv = manualVersion.load (std::memory_order_relaxed);

    constexpr int kSub = 16;      // pitch / modulation is applied every 16 samples (0.33 ms)
    for (int i0 = 0; i0 < c.n; i0 += kSub)
    {
        const int i1 = std::min (c.n, i0 + kSub);
        // ---- per sub-block: modulation -> gains / decays / poles
        const float pitch = SG_IN (0, 0)[i0];
        for (int bi = 0; bi < 2; ++bi)
        {
            if ((bi == 0 && ! useA) || (bi == 1 && ! useB)) continue;
            auto& b = v.b[bi];
            const float decay = std::max (0.005f, bi == 0 ? SG_IN (6, 0)[i0] : SG_IN (11, 0)[i0]);
            const float damping = clampf (bi == 0 ? SG_IN (7, 0)[i0] : bodyParam (1, Damping), 0.0f, 1.0f);
            const float tone = clampf (bi == 0 ? SG_IN (8, 0)[i0] : bodyParam (1, Tone), -1.0f, 1.0f);
            const float hit = clampf (bi == 0 ? SG_IN (9, 0)[i0] : SG_IN (13, 0)[i0], 0.0f, 1.0f);
            const float inhIn = bi == 0 ? SG_IN (10, 0)[i0] : bodyParam (1, Inharm);
            // key: quantised values that shape the modes
            uint64_t key = 1469598103934665603ull;
            auto mix = [&key] (float x, float q) { key ^= (uint64_t) (int64_t) std::lround (x * q); key *= 1099511628211ull; };
            mix (decay, 2000.0f); mix (damping, 500.0f); mix (tone, 500.0f); mix (hit, 500.0f); mix (inhIn, 500.0f);
            for (int q : { Model, Partials, Release, Cutoff, LowCut }) mix (bodyParam (bi, q), 10.0f);
            mix (p (kWidth), 200.0f); mix ((float) mv, 1.0f); mix (b.released ? 1.0f : 0.0f, 1.0f); mix (c.sr, 1.0f);
            if (key != b.key)
            {
                buildBody (b, bi, decay, damping, tone, hit, inhIn, b.released);
                b.key = key;
            }
            const float tune = bi == 0 ? bodyParam (0, Tune) : SG_IN (12, 0)[i0];
            const float f0 = 440.0f * std::exp2 ((pitch + tune + bodyParam (bi, Fine) * 0.01f - 69.0f) / 12.0f);
            if (b.f0 < 0 || std::abs (f0 - b.f0) > b.f0 * 2.0e-5f) setPoles (b, bi, f0);
        }
        const float couple = clampf (SG_IN (14, 0)[i0], 0.0f, 1.0f), mixAB = clampf (SG_IN (15, 0)[i0], 0.0f, 1.0f);
        const float mallet = clampf (SG_IN (4, 0)[i0], 0.0f, 2.0f), noiseLvl = clampf (SG_IN (5, 0)[i0], 0.0f, 2.0f);

        // ---- per sample
        bool excited = false;
        for (int i = i0; i < i1; ++i)
        {
            const float gate = SG_IN (1, 0)[i], trig = SG_IN (2, 0)[i];
            if (gate > 0.0f && v.prevGate <= 0.0f) { strike (v, vi ? vi->velocity : 0.8f); v.b[0].released = v.b[1].released = false; }
            if (gate <= 0.0f && v.prevGate > 0.0f) { v.b[0].released = v.b[1].released = true; v.nStage = v.nStage ? 4 : 0; }
            if (trig > 0.0f && v.prevTrig <= 0.0f) strike (v, v.vel);
            v.prevGate = gate; v.prevTrig = trig;
            // mallet pulse (raised cosine of unit area)
            float x = 0.0f;
            if (v.pulsePos >= 0)
            {
                x = v.pulseAmp * mallet * 0.5f * (1.0f - std::cos (kTwoPi * ((float) v.pulsePos + 0.5f) / (float) v.pulseLen));
                if (++v.pulsePos >= v.pulseLen) v.pulsePos = -1;
            }
            // filtered noise with its own envelope
            float nz = 0.0f;
            if (v.nStage != 0 && noiseLvl > 0.0f)
            {
                switch (v.nStage)
                {
                    case 1: v.nEnv += (1.05f - v.nEnv) * nAtt; if (v.nEnv >= 1.0f) { v.nEnv = 1.0f; v.nStage = 2; } break;
                    case 2: v.nEnv += (nSus - v.nEnv) * nDec; if (std::abs (v.nEnv - nSus) < 1.0e-4f) v.nStage = 3; break;
                    case 3: v.nEnv = nSus; if (nSus <= 0.0f) v.nStage = 0; break;
                    default: v.nEnv += (0.0f - v.nEnv) * nRel; if (v.nEnv < 1.0e-5f) { v.nEnv = 0; v.nStage = 0; } break;
                }
                v.rng = v.rng * 1664525u + 1013904223u;
                const float w = (float) (int32_t) v.rng * (1.0f / 2147483648.0f);
                const float v3 = w - v.svfIc2, v1 = na1 * v.svfIc1 + na2 * v3, v2 = v.svfIc2 + na2 * v.svfIc1 + na3 * v3;
                v.svfIc1 = 2.0f * v1 - v.svfIc1; v.svfIc2 = 2.0f * v2 - v.svfIc2;
                const float f = nType == 0 ? v2 : nType == 1 ? v1 * nk : w - nk * v1 - v2;
                nz = f * v.nEnv * noiseLvl * (1.0f - p (2) + p (2) * v.vel) * 0.25f;
            }
            else if (v.nStage != 0 && noiseLvl <= 0.0f && v.nStage == 4) v.nStage = 0;
            const float ext = (SG_IN (3, 0)[i] + SG_IN (3, 1)[i]) * 0.5f * inLvl;
            const float exc = x + (nTo != 1 ? nz : 0.0f) + ext;
            if (exc != 0.0f) excited = true;
            if (exc != 0.0f && useA) v.b[0].asleep = false;

            // ---- bodies
            float al = 0, ar = 0, bl = 0, br = 0;
            auto& A = v.b[0]; auto& B = v.b[1];
            float inA = exc;
            if (useA && (! A.asleep || inA != 0.0f)) { A.asleep = false; runBody (A.re, A.im, A.pr, A.pi, A.gl, A.gr, A.n, inA, al, ar); }
            if (useB)
            {
                const float aMono = 0.5f * (al + ar);
                float inB = 0.0f;
                if (structure == 1 || bOnly) inB = exc;                                    // parallel or standalone B
                else if (structure == 2) inB = aMono * (0.02f + 0.18f * couple);            // serial: A drives B, one way
                if (inB != 0.0f) B.asleep = false;
                if (structure == 3 && ! A.asleep) B.asleep = false;
                if (! B.asleep) runBody (B.re, B.im, B.pr, B.pi, B.gl, B.gr, B.n, inB, bl, br);
                if (structure == 3 && ! B.asleep && A.gmNorm > 0 && B.gmNorm > 0)
                {
                    // coupled: an exact rotation between the two bodies' contact coordinates (lossless, so it can't run
                    // away; energy only leaves through each body's damping). The sums come from runBody: y = gm . Im(z)
                    const float th = 0.15f * couple * couple;
                    const float ca = std::cos (th), sa = std::sin (th);
                    const float xa = 0.5f * (al + ar) / A.gmNorm, xb = 0.5f * (bl + br) / B.gmNorm;
                    const float na = xa * ca - xb * sa, nb = xa * sa + xb * ca;
                    const float da = (na - xa) / A.gmNorm, db = (nb - xb) / B.gmNorm;
                    for (int k = 0; k < A.n; ++k) A.im[k] += da * A.gm[k];
                    for (int k = 0; k < B.n; ++k) B.im[k] += db * B.gm[k];
                    // the outputs follow the rotated state
                    al += (na - xa) * A.gmNorm; ar += (na - xa) * A.gmNorm;
                    bl += (nb - xb) * B.gmNorm; br += (nb - xb) * B.gmNorm;
                }
            }
            const float lvA = bodyParam (0, Level), lvB = bodyParam (1, Level);
            al *= lvA; ar *= lvA; bl *= lvB; br *= lvB;
            float yl, yr;
            if (bOnly) { yl = bl; yr = br; }
            else if (! useB) { yl = al; yr = ar; }
            else if (structure == 1) { yl = al * (1.0f - mixAB) + bl * mixAB; yr = ar * (1.0f - mixAB) + br * mixAB; }
            else { const float bb = structure == 2 ? 2.0f : 1.0f; yl = al * (1.0f - mixAB) + bl * mixAB * bb; yr = ar * (1.0f - mixAB) + br * mixAB * bb; }

            if (nTo != 0) { yl += nz * 0.5f; yr += nz * 0.5f; }
            yl *= gain; yr *= gain;
            if (! std::isfinite (yl) || ! std::isfinite (yr))
            {   // never let a blow-up through: silence the bodies
                for (auto& b : v.b) { std::memset (b.re, 0, sizeof (b.re)); std::memset (b.im, 0, sizeof (b.im)); b.asleep = true; }
                yl = yr = 0.0f;
            }
            outL[i] = yl; outR[i] = yr;
        }
        // ---- sleep: no excitation and the bodies have rung out
        if (! excited)
            for (int bi = 0; bi < 2; ++bi)
            {
                auto& b = v.b[bi];
                if (b.asleep) continue;
                float e = 0; for (int k = 0; k < b.n; ++k) e += b.re[k] * b.re[k] + b.im[k] * b.im[k];
                if (e < 1.0e-14f) { std::memset (b.re, 0, sizeof (float) * (size_t) b.n); std::memset (b.im, 0, sizeof (float) * (size_t) b.n); b.asleep = true; }
            }
    }
    if (newest)
    {
        scope.write (outL, c.n);
        // Publish meter data once per native display frame. A sample-clock
        // fallback keeps the view alive when no UI/display peer is attached.
        const int64_t displaySamples = std::max<int64_t> (1, (int64_t) std::llround (sr / 30.0));
        const uint64_t displayStamp = c.gi != nullptr && c.gi->displayFrameCounter != 0
                                    ? c.gi->displayFrameCounter
                                    : ((uint64_t) (c.gi != nullptr ? c.gi->sampleCounter / displaySamples : 0) | (uint64_t (1) << 63));
        const bool refreshModes = c.gi == nullptr || displayStamp != liveStamp.load (std::memory_order_relaxed);
        if (refreshModes)
        {
            if (c.gi != nullptr) liveStamp.store (displayStamp, std::memory_order_relaxed);
            for (int bi = 0; bi < 2; ++bi)
            {
                const auto& b = v.b[bi];
                const int n = (bi == 0 && ! useA) || (bi == 1 && ! useB) ? 0 : b.n;
                liveN[bi].store (n, std::memory_order_relaxed);
                for (int k = 0; k < n; ++k)
                    live[bi][(size_t) k].store (std::sqrt (b.re[k] * b.re[k] + b.im[k] * b.im[k]) * (std::abs (b.gl[k]) + std::abs (b.gr[k])), std::memory_order_relaxed);
            }
        }
    }
}

ResonatorNode::ModeView ResonatorNode::describe (int body, float notePitch) const
{
    ModeView mv;
    Body b;
    buildBody (b, body, bodyParam (body, Decay), bodyParam (body, Damping), bodyParam (body, Tone), bodyParam (body, Hit), bodyParam (body, Inharm), false);
    mv.model = (int) std::lround (bodyParam (body, Model));
    mv.f0 = 440.0f * std::exp2 ((notePitch + bodyParam (body, Tune) + bodyParam (body, Fine) * 0.01f - 69.0f) / 12.0f);
    for (int k = 0; k < b.n; ++k)
    {
        if (b.w1[k] <= 0) continue;
        mv.ratio.push_back (b.w1[k]);
        mv.index.push_back (k);
        mv.edit.push_back (mv.model == kNumModels - 1 ? manual[body][(size_t) k].load() : edit[body][(size_t) k].load());
        mv.gain.push_back (0.5f * (std::abs (b.gl[k]) + std::abs (b.gr[k])));
        mv.t60.push_back (b.R[k] > 0 ? -6.9078f / (std::log (b.R[k]) * sr) : 0.0f);
    }
    return mv;
}

void ResonatorNode::saveExtra (ExtraData& d) const
{
    for (int b = 0; b < 2; ++b)
    {
        std::vector<float> g (kManual);
        for (int k = 0; k < kManual; ++k) g[(size_t) k] = manual[b][(size_t) k].load();
        d.arrays[b == 0 ? "manualA" : "manualB"] = g;
        if (hasModeEdits (b))
        {
            std::vector<float> e (kMaxModes);
            for (int k = 0; k < kMaxModes; ++k) e[(size_t) k] = edit[b][(size_t) k].load();
            d.arrays[b == 0 ? "editA" : "editB"] = e;
        }
    }
}

void ResonatorNode::loadExtra (const ExtraData& d)
{
    for (int b = 0; b < 2; ++b)
    {
        auto it = d.arrays.find (b == 0 ? "manualA" : "manualB");
        if (it == d.arrays.end()) continue;
        for (int k = 0; k < kManual && k < (int) it->second.size(); ++k) manual[b][(size_t) k].store (clampf (it->second[(size_t) k], 0.0f, 1.0f));
    }
    for (int b = 0; b < 2; ++b)
    {
        for (auto& x : edit[b]) x.store (1.0f);
        auto it = d.arrays.find (b == 0 ? "editA" : "editB");
        if (it == d.arrays.end()) continue;
        for (int k = 0; k < kMaxModes && k < (int) it->second.size(); ++k) edit[b][(size_t) k].store (clampf (it->second[(size_t) k], 0.0f, 8.0f));
    }
    manualVersion.fetch_add (1);
}

//==============================================================================
void registerResonatorModules (Registry& r)
{
    NodeSpec s; s.id = "resonator"; s.name = "Resonator"; s.cat = Category::Osc;
    s.help = "Modal synthesis with up to 512 modes per body (Chromaphone / Rippler style). A mallet, filtered noise and the audio input "
             "excite resonating bodies - String, Beam, Squared, Bell, Membrane, Plate, Drumhead, Djembe, Vibraphone, Marimba, "
             "open / closed Tube or a hand-drawn Manual body. Run A or B by itself, in parallel, in series or coupled (energy flows both ways). "
             "Double-click for the body editor: see every mode ring, paint the Manual partials.";
    std::vector<std::string> models; for (int m = 0; m < kNumModels; ++m) models.push_back (modelNames()[m]);
    s.params = { prm ("Mallet", 0, 2, 1), prm ("Stiffness", 0, 1, 0.55f), prm ("Vel Sens", 0, 1, 0.7f),
                 prm ("Noise", 0, 2, 0), choice ("Noise Filter", { "LP", "BP", "HP" }, 1), prm ("Noise Cutoff", 20, 20000, 3000, "Hz", 0.25f),
                 prm ("Noise Q", 0, 1, 0.3f), prm ("Noise Attack", 0, 5000, 1, "ms", 0.3f), prm ("Noise Decay", 1, 20000, 80, "ms", 0.3f),
                 prm ("Noise Sustain", 0, 1, 0), prm ("Noise Release", 1, 20000, 120, "ms", 0.3f), choice ("Noise To", { "Bodies", "Output", "Both" }),
                 prm ("Input", 0, 2, 0) };
    for (int b = 0; b < 2; ++b)
    {
        const std::string P = b == 0 ? "A " : "B ";
        s.params.push_back (choice (P + "Model", models, b == 0 ? 9 : 4));
        s.params.push_back (prmInt (P + "Partials", 1, kMaxModes, kMaxModes));        // v16.5.1: all 512 modes by default
        s.params.push_back (prm (P + "Decay", 0.01f, 30, b == 0 ? 1.2f : 0.8f, "s", 0.3f));
        s.params.push_back (prm (P + "Damping", 0, 1, 0.45f));
        s.params.push_back (prm (P + "Tone", -1, 1, 0));
        s.params.push_back (prm (P + "Hit", 0, 1, 0.3f));
        s.params.push_back (prm (P + "Inharm", -1, 1, 0));
        s.params.push_back (prm (P + "Release", 0, 1, 1));
        s.params.push_back (prm (P + "Tune", -24, 24, b == 0 ? 0.0f : 12.0f, "st"));
        s.params.push_back (prm (P + "Fine", -100, 100, 0, "ct"));
        s.params.push_back (prm (P + "High Cut", 20, 20000, 20000, "Hz", 0.25f));
        s.params.push_back (prm (P + "Low Cut", 1, 20000, 1, "Hz", 0.25f));
        s.params.push_back (prm (P + "Level", 0, 2, 1));
    }
    s.params.push_back (choice ("Structure", { "A only", "Parallel", "Serial A > B", "Coupled", "B only" }, 0));
    s.params.push_back (prm ("Coupling", 0, 1, 0.5f));
    s.params.push_back (prm ("Mix A/B", 0, 1, 0.5f));
    s.params.push_back (prm ("Width", 0, 1, 0.5f));
    s.params.push_back (prm ("Gain", -24, 24, 0, "dB"));
    s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate),
              pin ("Trig", SigType::Gate), pin ("In", SigType::Audio),
              pin ("Mallet", SigType::Mod, 0), pin ("Noise", SigType::Mod, 3),
              pin ("A Decay", SigType::Mod, kA + Decay), pin ("A Damping", SigType::Mod, kA + Damping), pin ("A Tone", SigType::Mod, kA + Tone),
              pin ("A Hit", SigType::Mod, kA + Hit), pin ("A Inharm", SigType::Mod, kA + Inharm),
              pin ("B Decay", SigType::Mod, kB + Decay), pin ("B Tune", SigType::Mod, kB + Tune), pin ("B Hit", SigType::Mod, kB + Hit),
              pin ("Coupling", SigType::Mod, kCoupling), pin ("Mix", SigType::Mod, kMix) };
    s.outs = { pout ("Out", SigType::Audio) };
    s.editor = "resonator";
    reg<ResonatorNode> (r, s);
}
} // namespace sg
