// =============================================================================
//  Open Grid - MATRIX 10: ten operators, every one can modulate every other one
//  (and itself) through a 10 x 10 matrix. Each operator chooses how it RECEIVES
//  modulation: phase (PM), linear through-zero FM, AM, ring or phase distortion.
//
//  Sound quality, in order of importance:
//   1. The whole operator network runs oversampled (1x .. 8x, default 4x) and is
//      decimated by a double-precision half-band cascade (Kaiser beta 15, about -145 dB stopband).
//   2. Alias Guard: per operator, the top of its spectrum is estimated every block
//      with Carson's rule, propagated through the network (a modulator that is
//      itself modulated is wider than its frequency). When an operator would put
//      energy where it folds back into the audio band (above osr - 0.45 fs), its
//      PM / FM depth is eased down just enough. Off / Soft / Strict.
//   3. Feedback and backward links (a lower-numbered operator modulating a higher
//      one, or itself) use the average of the last two outputs (as the classic
//      FM chips did, it stops the hiss of 1-sample feedback) plus an optional
//      low-pass (Feedback Tame). Forward links (higher number -> lower) are
//      computed in the same sample, no delay.
//   4. Saw / square / triangle operators read band-limited tables chosen by the
//      INSTANTANEOUS frequency (the derivative of the modulated phase), so they
//      stay band-limited while being modulated.
//   5. The whole signal path is double (phases, modulation sums, sine, decimation): measured alias + noise below
//      20 kHz under -130 dB at 4x for deep PM. Parameters ramped per sample, DC blocker on the output.
//
//  SEED: one number grows a whole sound (ratios, network, envelopes, waves) in a
//  chosen style; Grow makes mutated offspring of the current sound; Seed Life
//  gives every note its own small, repeatable variation of the same sound.
//  Matrix B + Morph: a second matrix to glide to (algorithm morphing).
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGCurve.h"
#include "SGBandLimited.h"
#include <array>
#include <atomic>
#include <vector>

namespace sg
{
namespace m10
{
constexpr int kOps = 10;
constexpr int kPerOp = 14;
constexpr int kOpBase = 16;
constexpr int kMatBase = kOpBase + kOps * kPerOp;     // 156
constexpr int kCoreParams = kMatBase + kOps * kOps;   // 256

enum Glob { gTune, gFine, gLevel, gReset, gOS, gGuard, gDepth, gTame, gMorph, gSpread, gDrift, gKeyScale, gSeed, gStyle, gLife, gMutation };
enum OpP  { oRatio, oFine, oLevel, oOut, oPan, oWave, oMode, oFreqMode, oFixed, oA, oD, oS, oR, oVel };
enum Wave { wSine, wTri, wSaw, wSquare, wHalf, wAbs, wNoise, kNumWaves };
enum Mode { mPM, mFM, mAM, mRing, mPD, kNumModes };

inline int opParam (int op, int k) noexcept   { return kOpBase + op * kPerOp + k; }
inline int cellParam (int src, int dst) noexcept { return kMatBase + src * kOps + dst; }   // row = source (modulator), column = destination

inline const std::vector<std::string>& waveNames() { static const std::vector<std::string> w { "Sine", "Triangle", "Saw", "Square", "Half Sine", "Abs Sine", "Noise" }; return w; }
inline const std::vector<std::string>& modeNames() { static const std::vector<std::string> m { "PM", "FM (TZ)", "AM", "Ring", "Phase Dist" }; return m; }
inline const std::vector<std::string>& styleNames() { static const std::vector<std::string> s { "Harmonic", "Bell", "Metal", "Pad", "Bass", "Pluck", "Chaos" }; return s; }

// sin (2 pi x), x in cycles, all in double. Range-reduced odd Taylor to z^15: max error ~6e-12 (-224 dB).
// (A float version jittered the phase by ~3e-8 cycles = a -134 dB noise floor.)
inline double sin2pi (double x) noexcept
{
    x -= std::floor (x + 0.5);
    if (x > 0.25) x = 0.5 - x; else if (x < -0.25) x = -0.5 - x;
    const double z = x * 6.283185307179586, z2 = z * z;
    return z * (1.0 - z2 / 6.0 * (1.0 - z2 / 20.0 * (1.0 - z2 / 42.0 * (1.0 - z2 / 72.0 * (1.0 - z2 / 110.0 * (1.0 - z2 / 156.0 * (1.0 - z2 / 210.0)))))));
}

// Half-band 2:1 decimator in double precision, Kaiser beta 15 (stopband about -145 dB; the shared HalfbandStage is
// float with beta 12.3, about -120 dB). Polyphase: odd taps are zero except the centre. Length 4M - 1.
template <int M>
class HalfbandDown
{
public:
    static constexpr int kTaps = 4 * M - 1, kC = 2 * M - 1, kNE = 2 * M, kV = kTaps + 1;
    void reset() noexcept { std::fill (std::begin (vh), std::end (vh), 0.0); vp = 0; }
    inline double down (double o0, double o1) noexcept
    {
        vp = (vp < 2 ? vp + kV : vp) - 2;
        vh[vp + 1] = o0; vh[vp] = o1; vh[vp + 1 + kV] = o0; vh[vp + kV] = o1;
        const double* v = vh + vp;
        const auto& c = coeffs();
        double z = c.hc * v[kC];
        for (int j = 0; j < kNE; ++j) z += c.he[j] * v[2 * j];
        return z;
    }
private:
    struct C { double he[kNE] {}; double hc = 0.5; };
    static const C& coeffs()
    {
        static const C c = []
        {
            C r; double h[kTaps]; double sum = 0;
            const double beta = 15.0;
            auto i0 = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 500; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-24 * s) break; } return s; };
            for (int i = 0; i < kTaps; ++i)
            {
                const int k = i - kC;
                const double sinc = k == 0 ? 0.5 : std::sin (kPiD * 0.5 * k) / (kPiD * k);
                const double rr = (double) k / (double) kC;
                h[i] = sinc * i0 (beta * std::sqrt (std::max (0.0, 1.0 - rr * rr))) / i0 (beta);
                sum += h[i];
            }
            for (int j = 0; j < kNE; ++j) r.he[j] = h[2 * j] / sum;
            r.hc = h[kC] / sum;
            return r;
        }();
        return c;
    }
    double vh[2 * kV] {};
    int vp = 0;
};

// how one cell value (-1..1) becomes a modulation amount
constexpr float kStrictMargin = 1.8f;                 // Alias Guard Strict: bandwidth estimate x this
constexpr float kMaxCycles = 2.0f;                   // PM: |v| = 1 -> +-2 cycles (12.6 rad, like the deepest classic FM)
inline float pmAmount (float v) noexcept { return (v < 0.0f ? -v * v : v * v) * kMaxCycles; }

//------------------------------------------------------------------------------ algorithms (templates)
struct Algorithm { const char* name; std::vector<std::pair<int, int>> links; std::vector<int> fb; std::vector<int> outs; };   // 1-based, link = { src, dst }
inline const std::vector<Algorithm>& algorithms()
{
    static const std::vector<Algorithm> a = {
        { "Simple pair  2>1",            { { 2, 1 } }, {}, { 1 } },
        { "Cascade  10>9>...>1",         { { 10, 9 }, { 9, 8 }, { 8, 7 }, { 7, 6 }, { 6, 5 }, { 5, 4 }, { 4, 3 }, { 3, 2 }, { 2, 1 } }, { 10 }, { 1 } },
        { "Five pairs",                  { { 2, 1 }, { 4, 3 }, { 6, 5 }, { 8, 7 }, { 10, 9 } }, { 2 }, { 1, 3, 5, 7, 9 } },
        { "Two stacks of five",          { { 5, 4 }, { 4, 3 }, { 3, 2 }, { 2, 1 }, { 10, 9 }, { 9, 8 }, { 8, 7 }, { 7, 6 } }, { 5, 10 }, { 1, 6 } },
        { "Star  2..10 > 1",             { { 2, 1 }, { 3, 1 }, { 4, 1 }, { 5, 1 }, { 6, 1 }, { 7, 1 }, { 8, 1 }, { 9, 1 }, { 10, 1 } }, {}, { 1 } },
        { "Additive  10 carriers",       {}, {}, { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 } },
        { "Three bells",                 { { 3, 2 }, { 2, 1 }, { 6, 5 }, { 5, 4 }, { 9, 8 }, { 8, 7 }, { 10, 7 } }, { 3 }, { 1, 4, 7 } },
        { "Branches",                    { { 2, 1 }, { 3, 1 }, { 5, 4 }, { 6, 4 }, { 8, 7 }, { 9, 7 }, { 10, 1 }, { 10, 4 }, { 10, 7 } }, { 10 }, { 1, 4, 7 } },
        { "Shared modulators",           { { 3, 1 }, { 3, 2 }, { 4, 1 }, { 4, 2 }, { 5, 3 }, { 6, 4 }, { 7, 1 }, { 8, 2 }, { 9, 5 }, { 10, 6 } }, { 9 }, { 1, 2 } },
        { "Ring cycle (feedback loop)",  { { 2, 1 }, { 3, 2 }, { 4, 3 }, { 5, 4 }, { 1, 5 } }, {}, { 1, 3 } },
        { "Ladder",                      { { 2, 1 }, { 3, 1 }, { 4, 3 }, { 5, 3 }, { 6, 5 }, { 7, 5 }, { 8, 7 }, { 9, 7 }, { 10, 9 } }, { 10 }, { 1, 3, 5 } },
        { "Self feedback choir",         {}, { 1, 2, 3, 4, 5 }, { 1, 2, 3, 4, 5 } },
        { "Organ + bell",                { { 8, 7 }, { 9, 7 }, { 10, 9 } }, {}, { 1, 2, 3, 4, 5, 6, 7 } },
        { "Chaos web",                   { { 2, 1 }, { 1, 3 }, { 3, 2 }, { 4, 1 }, { 5, 4 }, { 4, 6 }, { 6, 5 }, { 7, 2 }, { 8, 7 }, { 9, 8 }, { 7, 9 }, { 10, 1 } }, { 6, 9 }, { 1, 2 } },
    };
    return a;
}

//------------------------------------------------------------------------------ seed synthesis
struct SeedRng
{
    uint32_t s;
    explicit SeedRng (uint32_t seed) : s (seed * 2654435761u + 0x9e3779b9u) { if (s == 0) s = 1; for (int i = 0; i < 4; ++i) next(); }
    uint32_t next() noexcept { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float u() noexcept { return (float) (next() >> 8) * (1.0f / 16777216.0f); }
    float bi() noexcept { return u() * 2.0f - 1.0f; }
    int range (int n) noexcept { return n <= 1 ? 0 : (int) (next() % (uint32_t) n); }
    bool chance (float p) noexcept { return u() < p; }
};

// grows a whole sound from (seed, style) into v (indexed like the module's params; size >= kCoreParams)
inline void plantSeed (std::vector<float>& v, uint32_t seed, int style)
{
    if ((int) v.size() < kCoreParams) return;
    SeedRng r (seed ^ (0x51ed27u * (uint32_t) (style + 1)));
    for (int c = 0; c < kOps * kOps; ++c) v[(size_t) (kMatBase + c)] = 0.0f;
    static const float harm[] = { 0.5f, 1, 1, 1, 2, 2, 3, 4, 5, 6, 7, 8 };
    static const float bell[] = { 1.0f, 1.41f, 2.0f, 2.76f, 3.5f, 4.07f, 5.19f, 6.25f, 7.07f, 8.93f };
    static const float bass[] = { 0.5f, 1, 1, 1, 2, 2, 3 };
    const int carriers = style == 5 || style == 4 ? 1 + r.range (2) : 1 + r.range (3);
    for (int o = 0; o < kOps; ++o)
    {
        auto P = [&] (int k) -> float& { return v[(size_t) opParam (o, k)]; };
        float ratio = 1.0f;
        switch (style)
        {
            case 0: ratio = harm[r.range (12)]; break;
            case 1: ratio = bell[r.range (10)] * (r.chance (0.3f) ? 0.5f : 1.0f); break;
            case 2: ratio = 0.5f + 11.5f * r.u() * r.u(); break;
            case 3: ratio = harm[r.range (8)]; break;
            case 4: ratio = bass[r.range (7)]; break;
            case 5: ratio = harm[r.range (12)] * (r.chance (0.25f) ? 1.5f : 1.0f); break;
            default: ratio = 0.25f + 15.0f * r.u() * r.u(); break;
        }
        if (o < carriers && style != 2 && style != 6) ratio = o == 0 ? 1.0f : (style == 1 ? bell[r.range (4)] : (float) (1 + r.range (3)));
        P (oRatio) = ratio;
        P (oFine) = style == 3 ? r.bi() * 9.0f : (style == 2 || style == 6) ? r.bi() * 25.0f : r.bi() * 2.0f;
        P (oLevel) = 0.6f + 0.4f * r.u();
        P (oOut) = o < carriers ? (o == 0 ? 1.0f : 0.5f + 0.4f * r.u()) : 0.0f;
        P (oPan) = o < carriers && carriers > 1 ? (o == 0 ? 0.0f : (o & 1 ? -0.5f : 0.5f)) : r.bi() * 0.3f;
        int wave = wSine;
        if (style == 4 && r.chance (0.3f)) wave = r.chance (0.5f) ? wSaw : wSquare;
        else if (style == 6 && r.chance (0.35f)) wave = 1 + r.range (kNumWaves - 1);
        else if (r.chance (0.12f)) wave = r.chance (0.5f) ? wHalf : wTri;
        if ((style == 2 || style == 6) && o >= carriers && r.chance (0.08f)) wave = wNoise;
        P (oWave) = (float) wave;
        int mode = mPM;
        if (style == 6 && r.chance (0.4f)) mode = 1 + r.range (kNumModes - 1);
        else if ((style == 2 || style == 3) && r.chance (0.15f)) mode = r.chance (0.5f) ? mRing : mFM;
        else if (style == 4 && o < carriers && r.chance (0.3f)) mode = mPD;
        P (oMode) = (float) mode;
        P (oFreqMode) = (style == 2 && o >= carriers && r.chance (0.15f)) ? 1.0f : 0.0f;
        P (oFixed) = 60.0f + 2000.0f * r.u() * r.u();
        // envelopes: carriers shape the note, modulators shape the timbre
        const bool car = o < carriers;
        switch (style)
        {
            case 1:  P (oA) = 1.0f; P (oD) = car ? 1500.0f + 4000.0f * r.u() : 300.0f + 2500.0f * r.u(); P (oS) = car ? 0.0f : 0.05f * r.u(); P (oR) = 1500.0f + 2000.0f * r.u(); break;
            case 3:  P (oA) = 300.0f + 1800.0f * r.u(); P (oD) = 1500.0f + 3000.0f * r.u(); P (oS) = 0.5f + 0.5f * r.u(); P (oR) = 800.0f + 2500.0f * r.u(); break;
            case 4:  P (oA) = 1.0f; P (oD) = car ? 600.0f : 80.0f + 400.0f * r.u(); P (oS) = car ? 0.8f : 0.1f + 0.4f * r.u(); P (oR) = 120.0f; break;
            case 5:  P (oA) = 0.5f; P (oD) = car ? 500.0f + 1500.0f * r.u() : 40.0f + 300.0f * r.u(); P (oS) = 0.0f; P (oR) = 250.0f + 400.0f * r.u(); break;
            default: P (oA) = 2.0f + 30.0f * r.u() * r.u(); P (oD) = 300.0f + 2500.0f * r.u(); P (oS) = car ? 0.7f + 0.3f * r.u() : 0.2f + 0.8f * r.u(); P (oR) = 200.0f + 800.0f * r.u(); break;
        }
        P (oVel) = car ? 0.3f : 0.4f + 0.5f * r.u();
    }
    // network: every modulator feeds one or two lower-numbered operators (forward, no delay); some feedback
    const float depth = style == 2 || style == 6 ? 0.7f : style == 3 ? 0.35f : 0.5f;
    for (int o = carriers; o < kOps; ++o)
    {
        if (r.chance (style == 4 || style == 5 ? 0.45f : 0.25f)) continue;    // a few operators stay unused
        const int targets = r.chance (0.3f) ? 2 : 1;
        for (int t = 0; t < targets; ++t)
        {
            const int dst = r.range (o);
            v[(size_t) cellParam (o, dst)] = depth * (0.35f + 0.65f * r.u()) * (r.chance (0.1f) ? -1.0f : 1.0f);
        }
    }
    const int nfb = style == 6 ? 2 + r.range (3) : r.range (2);
    for (int k = 0; k < nfb; ++k) { const int o = r.range (kOps); v[(size_t) cellParam (o, o)] = 0.15f + 0.45f * r.u(); }
    if (style == 6)
        for (int k = 0; k < 3; ++k) { const int a = r.range (kOps), b = r.range (kOps); if (a < b) v[(size_t) cellParam (a, b)] = 0.2f + 0.5f * r.u(); }
}

// offspring of v: small moves of ratios, depths, envelopes; sometimes a link appears or disappears
inline void mutate (std::vector<float>& v, uint32_t seed, float amount)
{
    if ((int) v.size() < kCoreParams) return;
    SeedRng r (seed);
    amount = clampf (amount, 0.0f, 1.0f);
    static const float nice[] = { 0.5f, 1, 1.5f, 2, 2.5f, 3, 3.5f, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    for (int o = 0; o < kOps; ++o)
    {
        auto P = [&] (int k) -> float& { return v[(size_t) opParam (o, k)]; };
        if (r.chance (0.35f * amount))
        {
            float x = P (oRatio) * std::exp2 (r.bi() * 1.5f * amount);
            if (r.chance (0.7f)) { float best = nice[0]; for (float n : nice) if (std::abs (std::log (n / x)) < std::abs (std::log (best / x))) best = n; x = best; }
            P (oRatio) = clampf (x, 0.125f, 32.0f);
        }
        if (r.chance (0.3f * amount)) P (oFine) = clampf (P (oFine) + r.bi() * 12.0f * amount, -100.0f, 100.0f);
        if (r.chance (0.4f * amount)) P (oLevel) = clampf (P (oLevel) + r.bi() * 0.3f * amount, 0.0f, 1.0f);
        for (int k : { (int) oA, (int) oD, (int) oR })
            if (r.chance (0.3f * amount)) P (k) = clampf (P (k) * std::exp2 (r.bi() * 1.5f * amount), 0.0f, 10000.0f);
        if (r.chance (0.25f * amount)) P (oS) = clampf (P (oS) + r.bi() * 0.4f * amount, 0.0f, 1.0f);
        if (r.chance (0.06f * amount)) P (oWave) = (float) r.range (kNumWaves - 1);
        if (r.chance (0.04f * amount)) P (oMode) = (float) r.range (kNumModes);
    }
    for (int c = 0; c < kOps * kOps; ++c)
    {
        float& x = v[(size_t) (kMatBase + c)];
        if (x != 0.0f) { if (r.chance (0.5f * amount)) x = clampf (x + r.bi() * 0.35f * amount, -1.0f, 1.0f); if (r.chance (0.05f * amount)) x = 0.0f; }
        else if (r.chance (0.025f * amount)) { const int src = c / kOps, dst = c % kOps; x = (src > dst ? 0.3f : 0.15f) + 0.3f * r.u(); }
    }
}

//==============================================================================
class Matrix10Node : public Node
{
public:
    explicit Matrix10Node (const NodeSpec& sp) : Node (sp)
    {
        fm.bind (sp);
        for (auto& b : matB) b.store (0.0f);
        for (auto& l : uiLevel) l.store (0.0f);
        for (auto& g : uiGuard) g.store (1.0f);
        (void) hq::ClassicTables::get();
    }

    // ---- matrix B (algorithm morph target), saved with the patch
    std::array<std::atomic<float>, kOps * kOps> matB;
    float cellB (int src, int dst) const noexcept { return matB[(size_t) (src * kOps + dst)].load (std::memory_order_relaxed); }
    void setCellB (int src, int dst, float v) noexcept { matB[(size_t) (src * kOps + dst)].store (clampf (v, -1.0f, 1.0f), std::memory_order_relaxed); }
    void saveExtra (ExtraData& d) const override
    {
        std::vector<float> b ((size_t) (kOps * kOps));
        bool any = false;
        for (int i = 0; i < kOps * kOps; ++i) { b[(size_t) i] = matB[(size_t) i].load(); any |= b[(size_t) i] != 0.0f; }
        if (any) d.arrays["m10B"] = std::move (b);
    }
    void loadExtra (const ExtraData& d) override
    {
        auto it = d.arrays.find ("m10B");
        for (int i = 0; i < kOps * kOps; ++i) matB[(size_t) i].store (it != d.arrays.end() && i < (int) it->second.size() ? it->second[(size_t) i] : 0.0f);
    }

    // ---- live view for the editor: envelope x level of each operator in the newest voice, guard per operator
    std::array<std::atomic<float>, kOps> uiLevel;
    std::array<std::atomic<float>, kOps> uiGuard;
    std::atomic<int> uiVoice { 0 };

    void prepare (float s) override
    {
        Node::prepare (s);
        vs.assign ((size_t) kMaxVoices, V {});
        for (int i = 0; i < kMaxVoices; ++i) { vs[(size_t) i].rng = Rng (0x1234567u + 7919u * (uint32_t) i); for (auto& g : vs[(size_t) i].guard) g = 1.0f; }
        for (auto& g : uiGuard) g.store (1.0f);
    }

    void noteOn (int v, const VoiceInfo& vi) override
    {
        if (v < 0 || v >= (int) vs.size()) return;
        auto& s = vs[(size_t) v];
        if (pi (gReset)) for (int o = 0; o < kOps; ++o) { s.ph[o] = 0.0; s.prevRead[o] = 0.0; s.y1[o] = s.y2[o] = s.fb[o] = 0.0; }
        s.vel = vi.velocity;
        s.prevGate = 0.0f;                                   // a stolen voice whose gate never fell still starts its envelopes
        // Seed Life: this note's own variation, repeatable for the same seed / key / order
        SeedRng r ((uint32_t) pi (gSeed) * 7919u + (uint32_t) vi.note * 131u + (uint32_t) (noteCounter++ & 7u));
        for (int o = 0; o < kOps; ++o) { s.lifeCents[o] = r.bi(); s.lifeLevel[o] = r.bi(); s.lifeTime[o] = r.bi(); }
        uiVoice.store (v, std::memory_order_relaxed);
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (c.voice < 0 || c.voice >= (int) vs.size()) return;
        auto& s = vs[(size_t) c.voice];
        const int osSel = std::clamp (pi (gOS), 0, 3);
        const int os = 1 << osSel;
        const float osr = c.sr * (float) os;
        const int n = c.n;
        const float* pitchIn = in[0];
        const float* gateIn = in[2];
        const float* morphIn = in[4];
        const float* depthIn = in[6];
        const float fmAmt = fm.active() ? p (fm.amt) : 0.0f;
        const int fmMode = fm.mode >= 0 ? pi (fm.mode) : 0;
        const float life = clampf (p (gLife), 0.0f, 1.0f);
        const float driftAmt = clampf (p (gDrift), 0.0f, 1.0f);
        const float keyScale = p (gKeyScale);
        const float spread = clampf (p (gSpread), 0.0f, 1.0f);
        const int guardMode = std::clamp (pi (gGuard), 0, 2);

        // ---- per block: operator settings
        float ratio[kOps], fixedHz[kOps], lv0[kOps], lv1[kOps], ga0L[kOps], ga0R[kOps], ga1L[kOps], ga1R[kOps], velF[kOps];
        int wave[kOps], mode[kOps]; bool fixed[kOps];
        float outSum = 0.0f;
        for (int o = 0; o < kOps; ++o)
        {
            const float cents = p (opParam (o, oFine)) + life * 9.0f * s.lifeCents[o] + driftAmt * 7.0f * s.drift[o];
            ratio[o] = p (opParam (o, oRatio)) * std::exp2 (cents / 1200.0f);
            fixed[o] = pi (opParam (o, oFreqMode)) == 1;
            fixedHz[o] = p (opParam (o, oFixed)) * std::exp2 (cents / 1200.0f);
            const float lifeL = 1.0f + 0.25f * life * s.lifeLevel[o];
            lv0[o] = smoothStart (opParam (o, oLevel)) * lifeL; lv1[o] = smoothEnd (opParam (o, oLevel)) * lifeL;
            wave[o] = std::clamp (pi (opParam (o, oWave)), 0, kNumWaves - 1);
            mode[o] = std::clamp (pi (opParam (o, oMode)), 0, kNumModes - 1);
            velF[o] = 1.0f - clampf (p (opParam (o, oVel)), 0.0f, 1.0f) * (1.0f - clampf (s.vel, 0.0f, 1.0f));
            const float o0 = smoothStart (opParam (o, oOut)), o1 = smoothEnd (opParam (o, oOut));
            outSum += std::max (o0, o1);
            const float alt = (o & 1) ? 1.0f : -1.0f;
            const float pan = clampf (p (opParam (o, oPan)) + spread * alt * (0.25f + 0.75f * (float) o / 9.0f), -1.0f, 1.0f);
            const float a = (pan + 1.0f) * 0.25f * kPi;
            const float gl = std::cos (a) * 1.41421356f, gr = std::sin (a) * 1.41421356f;
            ga0L[o] = o0 * gl; ga0R[o] = o0 * gr; ga1L[o] = o1 * gl; ga1R[o] = o1 * gr;
            // envelope rates (Seed Life also stretches the times a little)
            const float tScale = std::exp2 (0.6f * life * s.lifeTime[o]);
            const float aMs = std::max (0.0f, p (opParam (o, oA))) * tScale, dMs = std::max (1.0f, p (opParam (o, oD))) * tScale, rMs = std::max (1.0f, p (opParam (o, oR))) * tScale;
            s.ka[o] = aMs <= 0.05f ? 1.0f : 1.0f - std::exp (-1.7917595f / (aMs * 0.001f * c.sr));
            s.kd[o] = 1.0f - std::exp (-6.9077553f / (dMs * 0.001f * c.sr));
            s.kr[o] = 1.0f - std::exp (-6.9077553f / (rMs * 0.001f * c.sr));
            s.sus[o] = clampf (p (opParam (o, oS)), 0.0f, 1.0f);
        }
        const float outNorm = 1.0f / std::sqrt (std::max (1.0f, outSum));

        // ---- per block: the active cells of the matrix (A <-> B morph, depth, key scaling), start and end of the block
        const float pitch0 = pitchIn[0] + p (gTune) + p (gFine) * 0.01f;
        const float ks = clampf (std::exp2 (-keyScale * (pitch0 - 60.0f) / 12.0f), 0.0625f, 4.0f);
        const float mo0 = clampf (morphIn[0], 0.0f, 1.0f), mo1 = clampf (morphIn[n - 1], 0.0f, 1.0f);
        const float de0 = clampf (depthIn[0], 0.0f, 2.0f), de1 = clampf (depthIn[n - 1], 0.0f, 2.0f);
        struct Cell { int src; float a0, a1; };
        Cell cells[kOps][kOps]; int numCells[kOps] {};
        bool modulates[kOps][kOps] {};
        for (int src = 0; src < kOps; ++src)
            for (int dst = 0; dst < kOps; ++dst)
            {
                const int ip = cellParam (src, dst);
                const float b = cellB (src, dst);
                const float va = smoothStart (ip), vb = smoothEnd (ip);
                const float v0 = va + (b - va) * mo0, v1 = vb + (b - vb) * mo1;
                if (v0 == 0.0f && v1 == 0.0f) continue;
                float a0, a1;
                if (mode[dst] == mPM || mode[dst] == mFM) { a0 = pmAmount (v0) * de0 * ks; a1 = pmAmount (v1) * de1 * ks; }
                else { a0 = v0 * std::min (de0, 1.0f); a1 = v1 * std::min (de1, 1.0f); }
                cells[dst][numCells[dst]++] = { src, a0, a1 };
                modulates[src][dst] = true;
            }
        // which operators are heard (directly or through what they modulate)
        bool needed[kOps];
        for (int o = 0; o < kOps; ++o) needed[o] = std::max (ga0L[o] + ga0R[o], ga1L[o] + ga1R[o]) > 0.0f;
        for (int it = 0; it < kOps; ++it)
            for (int src = 0; src < kOps; ++src)
                if (! needed[src]) for (int dst = 0; dst < kOps; ++dst) if (modulates[src][dst] && needed[dst]) { needed[src] = true; break; }

        int act[kOps], numAct = 0;                            // heard operators, in evaluation order (10 .. 1)
        for (int o = kOps - 1; o >= 0; --o) if (needed[o]) act[numAct++] = o;
        for (int o = 0; o < kOps; ++o) if (! needed[o]) { s.y1[o] = s.y2[o] = s.fb[o] = 0.0; }

        // ---- Alias Guard: Carson bandwidth per operator, propagated through the network
        const float base0 = pitchToFreq (pitch0);
        float g1[kOps];
        {
            const float strict = osr - 0.45f * c.sr;
            const float limit = guardMode == 2 ? strict : strict * 1.5f;
            float top[kOps];
            for (int o = 0; o < kOps; ++o) top[o] = std::abs (fixed[o] ? fixedHz[o] : base0 * ratio[o]);
            for (int j = kOps - 1; j >= 0; --j)
            {
                const float fj = std::abs (fixed[j] ? fixedHz[j] : base0 * ratio[j]);
                float dev = 0.0f, spreadTop = 0.0f;
                for (int k = 0; k < numCells[j]; ++k)
                {
                    const auto& ce = cells[j][k];
                    // a modulator in its attack is judged by where it is going, so the guard is ready before it arrives
                    const float eSrc = s.stage[ce.src] == 1 ? 1.0f : std::max ((float) s.env[ce.src], 0.02f);
                    const float aSrc = std::max (std::abs (ce.a0), std::abs (ce.a1)) * lv1[ce.src] * velF[ce.src] * eSrc;
                    // forward links: the modulator's own (already widened) top. Self feedback and backward links: its
                    // frequency only - using the widened top there feeds the estimate back into itself and it runs away
                    const float fSrc = std::abs (fixed[ce.src] ? fixedHz[ce.src] : base0 * ratio[ce.src]);
                    const float tSrc = ce.src > j ? top[ce.src] : fSrc;
                    if (mode[j] == mPM) dev += 6.2831853f * aSrc * tSrc;
                    else if (mode[j] == mFM) dev += 2.0f * aSrc * fj;
                    spreadTop = std::max (spreadTop, tSrc);
                }
                float g = 1.0f;
                if (guardMode > 0 && (mode[j] == mPM || mode[j] == mFM) && dev > 0.0f)
                {
                    const float room = limit - fj;
                    // Carson covers ~98 % of the power; Strict also keeps the sideband tail out (measured margin)
                    const float want = (dev + spreadTop) * (guardMode == 2 ? kStrictMargin : 1.0f);
                    if (want > room) g = clampf (room / want, 0.0f, 1.0f);
                }
                g1[j] = g;
                float t = fj;
                if (mode[j] == mPM || mode[j] == mFM) t = fj + g * (dev + (dev > 0.0f ? spreadTop : 0.0f));
                else if (numCells[j] > 0) t = fj + spreadTop * (mode[j] == mPD ? 2.0f : 1.0f);
                top[j] = std::min (t, 8.0f * osr);
            }
        }
        float gs0[kOps], gs1[kOps];
        for (int o = 0; o < kOps; ++o)
        {
            gs0[o] = s.guard[o];
            // fast attack (protect at once), slow release (no audible pumping)
            s.guard[o] = g1[o] < s.guard[o] ? g1[o] : s.guard[o] + (g1[o] - s.guard[o]) * 0.08f;
            gs1[o] = s.guard[o];
        }

        // feedback low-pass (Feedback Tame): 0 = only the two-sample average
        const float tame = clampf (p (gTame), 0.0f, 1.0f);
        const float fbCoef = tame <= 0.0f ? 1.0f : 1.0f - std::exp (-kTwoPi * (0.5f * osr * std::pow (1500.0f / (0.5f * osr), tame)) / osr);

        // drift: slow random walk per operator
        if (driftAmt > 0.0f)
            for (int o = 0; o < kOps; ++o)
            {
                s.driftT[o] = clampf (s.driftT[o] + s.rng.nextBi() * 0.08f, -1.0f, 1.0f);
                s.drift[o] += (s.driftT[o] - s.drift[o]) * 0.02f;
            }

        const auto& T = hq::ClassicTables::get();
        // the whole signal path below is double: float rounding of the modulator alone (x up to 2 cycles of PM) put
        // phase noise at about -118 dB, float sine / sums / decimation kept the floor near -130 dB
        const double invN = 1.0 / (double) n;
        const double invOs = 1.0 / (double) os;
        float* outL = out[0]; float* outR = out[1];
        const double lvlOut0 = smoothStart (gLevel), lvlOut1 = smoothEnd (gLevel);
        const double dcR = std::exp (-2.0 * kPiD * 4.0 / (double) c.sr);
        const double fbC = fbCoef;

        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i * invN;
            // ---- gate -> envelopes (base rate)
            const float gt = gateIn[i];
            if (gt > 0.0f && s.prevGate <= 0.0f) for (int o = 0; o < kOps; ++o) s.stage[o] = 1;
            else if (gt <= 0.0f && s.prevGate > 0.0f) for (int o = 0; o < kOps; ++o) if (s.stage[o] != 0) s.stage[o] = 4;
            s.prevGate = gt;
            double ampPrev[kOps], ampNow[kOps];
            for (int o = 0; o < kOps; ++o)
            {
                double& e = s.env[o];
                switch (s.stage[o])
                {
                    case 1: e += (1.2 - e) * (double) s.ka[o]; if (e >= 1.0) { e = 1.0; s.stage[o] = 2; } break;
                    case 2: e += ((double) s.sus[o] - e) * (double) s.kd[o]; break;
                    case 4: e -= e * (double) s.kr[o]; if (e < 1.0e-7) { e = 0.0; s.stage[o] = 0; } break;
                    default: break;
                }
                ampPrev[o] = s.amp[o];
                s.amp[o] = e * ((double) lv0[o] + (double) (lv1[o] - lv0[o]) * t) * (double) velF[o];
                ampNow[o] = s.amp[o];
            }
            // ---- frequencies
            float base = pitchToFreq (pitchIn[i] + p (gTune) + p (gFine) * 0.01f);
            if (fmAmt != 0.0f) base = fmFreq (base, in[(size_t) fm.port * 2][i], fmAmt, fmMode);
            double inc[kOps];
            for (int o = 0; o < kOps; ++o)
            {
                inc[o] = (fixed[o] ? (double) fixedHz[o] : (double) base * (double) ratio[o]) / (double) osr;
                if (! needed[o]) advancePhase (s.ph[o], inc[o] * (double) os);     // silent operators keep their phase moving
            }
            // ---- cell amounts for this sample (guard applied)
            double amt[kOps][kOps];
            for (int a = 0; a < numAct; ++a)
            {
                const int j = act[a];
                const double g = (double) gs0[j] + (double) (gs1[j] - gs0[j]) * t;
                const bool guarded = mode[j] == mPM || mode[j] == mFM;
                for (int k = 0; k < numCells[j]; ++k)
                    amt[j][k] = ((double) cells[j][k].a0 + (double) (cells[j][k].a1 - cells[j][k].a0) * t) * (guarded ? g : 1.0);
            }
            double gl[kOps], gr[kOps];
            for (int a = 0; a < numAct; ++a)
            {
                const int j = act[a];
                gl[j] = ((double) ga0L[j] + (double) (ga1L[j] - ga0L[j]) * t) * (double) outNorm;
                gr[j] = ((double) ga0R[j] + (double) (ga1R[j] - ga0R[j]) * t) * (double) outNorm;
            }
            double sub[2][8];
            for (int k = 0; k < os; ++k)
            {
                const double tk = (double) (k + 1) * invOs;
                double cur[kOps] {};
                double sumL = 0.0, sumR = 0.0;
                for (int ai = 0; ai < numAct; ++ai)
                {
                    const int j = act[ai];
                    const double a = ampPrev[j] + (ampNow[j] - ampPrev[j]) * tk;
                    double m = 0.0, w = 0.0;
                    for (int q = 0; q < numCells[j]; ++q)
                    {
                        const int src = cells[j][q].src;
                        const double sig = src > j ? cur[src] : s.fb[src];
                        m += amt[j][q] * sig;
                        w += std::abs (amt[j][q]) * ampNow[src];
                    }
                    double phRead = s.ph[j];
                    double incEff = inc[j];
                    const int md = mode[j];
                    if (md == mPM) phRead += m;
                    else if (md == mFM) incEff = inc[j] * (1.0 + 2.0 * m);
                    else if (md == mPD)
                    {
                        const double knee = 0.5 - 0.49 * std::tanh (1.5 * m);
                        const double f = phRead - std::floor (phRead);
                        phRead = f < knee ? 0.5 * f / knee : 0.5 + 0.5 * (f - knee) / (1.0 - knee);
                    }
                    incEff = std::clamp (incEff, -0.45, 0.45);
                    // instantaneous frequency (cycles per oversampled sample) for the band-limited tables
                    double dI = phRead - s.prevRead[j];
                    dI -= std::floor (dI + 0.5);
                    s.prevRead[j] = phRead;
                    double y;
                    switch (wave[j])
                    {
                        case wSine: y = sin2pi (phRead); break;
                        case wTri: y = hq::ClassicTables::read (T.levelFor (hq::ClassicTables::Triangle, std::max (std::abs (dI), 1.0e-6), 1.0), phRead); break;
                        case wSaw: y = hq::ClassicTables::read (T.levelFor (hq::ClassicTables::Saw, std::max (std::abs (dI), 1.0e-6), 1.0), phRead); break;
                        case wSquare:
                        {
                            const auto& L = T.levelFor (hq::ClassicTables::Saw, std::max (std::abs (dI), 1.0e-6), 1.0);
                            y = (double) hq::ClassicTables::read (L, phRead) - (double) hq::ClassicTables::read (L, phRead + 0.5);
                            break;
                        }
                        case wHalf: { const double sn = sin2pi (phRead); y = (sn > 0.0 ? 2.0 * sn : 0.0) - 0.6366197723675814; break; }
                        case wAbs: y = 2.0 * std::abs (sin2pi (phRead)) - 1.2732395447351628; break;
                        default:
                        {
                            // pitched noise: new random value every cycle, smooth (cosine) glide between them
                            const double f = phRead - std::floor (phRead);
                            const double sm = 0.5 - 0.5 * sin2pi (0.25 + 0.5 * f);
                            y = (double) s.nA[j] + (double) (s.nB[j] - s.nA[j]) * sm;
                            break;
                        }
                    }
                    if (md == mAM) { const double ww = std::clamp (w, 0.0, 1.0); y *= (1.0 - 0.5 * ww) + 0.5 * m / std::max (1.0, w); }
                    else if (md == mRing) { const double ww = std::clamp (w, 0.0, 1.0); y *= (1.0 - ww) + m / std::max (1.0, w); }
                    cur[j] = a * y;
                    const double before = s.ph[j];
                    advancePhase (s.ph[j], incEff);
                    if (wave[j] == wNoise && ((incEff > 0.0 && s.ph[j] < before) || (incEff < 0.0 && s.ph[j] > before))) { s.nA[j] = s.nB[j]; s.nB[j] = s.rng.nextBi(); }
                    sumL += cur[j] * gl[j]; sumR += cur[j] * gr[j];
                }
                // feedback memory: two-sample average, optional low-pass
                for (int ai = 0; ai < numAct; ++ai)
                {
                    const int o = act[ai];
                    s.y2[o] = s.y1[o]; s.y1[o] = cur[o];
                    s.fb[o] += (0.5 * (s.y1[o] + s.y2[o]) - s.fb[o]) * fbC;
                }
                sub[0][k] = sumL; sub[1][k] = sumR;
            }
            double yo[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                if (os == 1) yo[ch] = sub[ch][0];
                else if (os == 2) yo[ch] = s.d1[ch].down (sub[ch][0], sub[ch][1]);
                else if (os == 4) { const double a = s.d2[ch].down (sub[ch][0], sub[ch][1]), b = s.d2[ch].down (sub[ch][2], sub[ch][3]); yo[ch] = s.d1[ch].down (a, b); }
                else
                {
                    double q[4]; for (int k = 0; k < 4; ++k) q[k] = s.d3[ch].down (sub[ch][2 * k], sub[ch][2 * k + 1]);
                    const double a = s.d2[ch].down (q[0], q[1]), b = s.d2[ch].down (q[2], q[3]);
                    yo[ch] = s.d1[ch].down (a, b);
                }
                // DC blocker (AM / ring / FM can leave an offset)
                const double x = yo[ch];
                s.dcy[ch] = x - s.dcx[ch] + dcR * s.dcy[ch]; s.dcx[ch] = x;
                yo[ch] = s.dcy[ch];
            }
            const double lvl = lvlOut0 + (lvlOut1 - lvlOut0) * t;
            outL[i] = (float) (yo[0] * lvl); outR[i] = (float) (yo[1] * lvl);
        }
        // keep the state finite (runaway modulation from outside must not kill the voice)
        for (int o = 0; o < kOps; ++o) if (! std::isfinite (s.fb[o]) || ! std::isfinite (s.y1[o])) { s.fb[o] = s.y1[o] = s.y2[o] = 0.0; s.ph[o] = 0.0; }
        if (c.voice == uiVoice.load (std::memory_order_relaxed))
            for (int o = 0; o < kOps; ++o) { uiLevel[(size_t) o].store (needed[o] ? (float) s.amp[o] : 0.0f, std::memory_order_relaxed); uiGuard[(size_t) o].store (s.guard[o], std::memory_order_relaxed); }
    }

private:
    struct V
    {
        double ph[kOps] {}, prevRead[kOps] {};
        double y1[kOps] {}, y2[kOps] {}, fb[kOps] {};
        double env[kOps] {}, amp[kOps] {};
        float ka[kOps] {}, kd[kOps] {}, kr[kOps] {}, sus[kOps] {};
        int stage[kOps] {};
        float guard[kOps] {}, top[kOps] {};
        float drift[kOps] {}, driftT[kOps] {};
        float lifeCents[kOps] {}, lifeLevel[kOps] {}, lifeTime[kOps] {};
        float nA[kOps] {}, nB[kOps] {};
        float prevGate = 0.0f, vel = 0.8f;
        double dcx[2] {}, dcy[2] {};
        Rng rng;
        // decimators sized for -130 dB below 20 kHz: 191 / 47 / 31 taps, double, Kaiser beta 15
        HalfbandDown<48> d1[2]; HalfbandDown<12> d2[2]; HalfbandDown<8> d3[2];
    };
    std::vector<V> vs;
    FMSlot fm;
    uint32_t noteCounter = 0;
};

//------------------------------------------------------------------------------ spec
inline NodeSpec matrix10Spec()
{
    NodeSpec s; s.id = "matrix10"; s.name = "Matrix 10"; s.cat = Category::Osc;
    s.help = "Ten operators in a 10 x 10 modulation matrix: any operator modulates any other one or itself. Each operator picks how it is "
             "modulated (PM, through-zero FM, AM, ring, phase distortion), its wave (sine, band-limited triangle / saw / square, half / abs sine, "
             "pitched noise), ratio or fixed frequency and its own envelope. Runs up to 8x oversampled with Alias Guard (Carson-rule depth "
             "limiting) and tamed feedback. SEED grows a whole sound from one number in a style, Grow makes offspring, Seed Life varies every "
             "note. Matrix B + Morph glides between two networks. Double-click for the full-screen editor.";
    s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f), choice ("Note Reset", { "Free", "Reset" }, 1),
                 choice ("Oversampling", { "1x", "2x", "4x", "8x" }, 2), choice ("Alias Guard", { "Off", "Soft", "Strict" }, 1),
                 prm ("Depth", 0, 2, 1), prm ("Feedback Tame", 0, 1, 0.3f), prm ("Morph", 0, 1, 0), prm ("Spread", 0, 1, 0.2f),
                 prm ("Drift", 0, 1, 0), prm ("Key Scale", -1, 1, 0), prmInt ("Seed", 0, 9999, 1), choice ("Seed Style", styleNames(), 0),
                 prm ("Seed Life", 0, 1, 0), prm ("Mutation", 0, 1, 0.35f) };
    const float defRatio[kOps] = { 1, 1, 2, 3, 4, 5, 6, 7, 0.5f, 1.5f };
    for (int o = 0; o < kOps; ++o)
    {
        const std::string op = "Op" + std::to_string (o + 1) + " ";
        s.params.push_back (prm (op + "Ratio", 0.125f, 32, defRatio[o], "x", 3.0f));
        s.params.push_back (prm (op + "Fine", -100, 100, 0, "ct"));
        s.params.push_back (prm (op + "Level", 0, 1, 1));
        s.params.push_back (prm (op + "Out", 0, 1, o == 0 ? 1.0f : 0.0f));
        s.params.push_back (prm (op + "Pan", -1, 1, 0));
        s.params.push_back (choice (op + "Wave", waveNames(), 0));
        s.params.push_back (choice (op + "Mode", modeNames(), 0));
        s.params.push_back (choice (op + "Freq", { "Ratio", "Fixed" }, 0));
        s.params.push_back (prm (op + "Fixed Hz", 1, 8000, 440, "Hz", 3.0f));
        s.params.push_back (prm (op + "Attack", 0, 10000, 2, "ms", 3.0f));
        s.params.push_back (prm (op + "Decay", 1, 20000, 600, "ms", 3.0f));
        s.params.push_back (prm (op + "Sustain", 0, 1, 1));
        s.params.push_back (prm (op + "Release", 1, 20000, 300, "ms", 3.0f));
        s.params.push_back (prm (op + "Vel", 0, 1, 0));
    }
    for (int src = 0; src < kOps; ++src)
        for (int dst = 0; dst < kOps; ++dst)
            s.params.push_back (prm ("Mod " + std::to_string (src + 1) + ">" + std::to_string (dst + 1), -1, 1, (src == 1 && dst == 0) ? 0.35f : 0.0f));
    s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate),
              pin ("Morph", SigType::Mod, gMorph), pin ("Depth", SigType::Mod, gDepth) };
    s.outs = { pout ("Out", SigType::Audio) };
    addFMPort (s);
    s.editor = "matrix10";
    return s;
}
} // namespace m10
using m10::Matrix10Node;
} // namespace sg
