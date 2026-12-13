// =============================================================================
//  Open Grid - v24 oscillator pack (original implementations)
//    Phase Shaper  : vector phase shaping (Kleimola et al.): a movable bend point (D, V) in the phase of a sine
//                    -> formant-like, vocal and resonant tones from one oscillator; oversampled
//    Feedback FM   : self-feedback phase modulation (sine -> saw / square -> noise) with the two-sample
//                    averaged feedback that keeps it from hunting, plus a second operator with its own feedback
//    Loop Osc      : tuned feedback waveguide: fractional delay + damping + dispersion + saturation in the loop,
//                    pitch-corrected for the loop filters. Pluck, Bow (friction), Breath (noise), Self (screaming
//                    self-oscillation)
//    Chaos Osc     : Van der Pol, Rossler, Lorenz, Chua and Duffing systems solved per sample (RK4) and time-scaled
//                    to the note; from clean limit cycles to chaos with one knob
//    Wave Terrain  : an orbit traced over a 2D surface (6 terrains); radius, centre, ellipse and rotation morph the tone
//    Scanned       : a ring of masses and springs struck on the note and left to move; its shape is scanned as
//                    the waveform (band-limited additive playback, the timbre evolves physically)
//    Pulsar        : pulsar synthesis (Roads): a windowed formant burst per period, two formants, stochastic masking
//  All take Pitch (note), PM (phase, in cycles) and FM like the other oscillators, so unison / drift work on them.
// =============================================================================
#include "SGEngine.h"
#include "SGCurve.h"
#include "SGOscTools.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <complex>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

inline float lerpf (float a, float b, float t) noexcept { return a + (b - a) * t; }
// sin (2 pi x), x in cycles (any range): 9th-order odd polynomial on a quarter wave, error ~4e-6 (-108 dB)
inline float sin2pi (double xd) noexcept
{
    float x = (float) (xd - std::floor (xd + 0.5));        // -0.5 .. 0.5
    if (x > 0.25f) x = 0.5f - x; else if (x < -0.25f) x = -0.5f - x;
    const float t = x * 6.28318530718f, t2 = t * t;
    return t * (1.0f + t2 * (-1.0f / 6.0f + t2 * (1.0f / 120.0f + t2 * (-1.0f / 5040.0f + t2 * (1.0f / 362880.0f)))));
}
inline float cos2pi (double x) noexcept { return sin2pi (x + 0.25); }
inline double frac (double x) noexcept { return x - std::floor (x); }
inline uint32_t xorshift (uint32_t& s) noexcept { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
inline float rnd01 (uint32_t& s) noexcept { return (float) (xorshift (s) >> 8) * (1.0f / 16777216.0f); }

// common ports / params: ins 0 Pitch, 1 PM ; params 0 Tune, 1 Fine, 2 Level, 3 Note Reset (then the module's own)
void oscSpec (NodeSpec& s)
{
    s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("PM", SigType::Audio) };
    s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.8f), choice ("Note Reset", { "Free", "Reset" }, 1) };
    s.outs = { pout ("Out", SigType::Audio) };
}

// per-call oscillator inputs (locals: voices may run on several threads at once)
struct OscIn
{
    float tune = 0, fmAmt = 0; int fmMode = 0, fmPort = -1;
    double hz (const float* const* in, int i) const noexcept
    {
        float pitch = in[0][i];
        if (! std::isfinite (pitch)) pitch = 60.0f;
        double f = 440.0 * std::exp2 ((double) (pitch + tune - 69.0f) / 12.0);
        if (fmAmt != 0.0f && fmPort >= 0) f = (double) fmFreq ((float) f, in[fmPort * 2][i], fmAmt, fmMode);
        return f;
    }
};

// oversampled generation: m = 1 / 2 / 4 samples per output sample, half-band decimation (~-120 dB)
struct Decim
{
    HalfbandStage<40> d1; HalfbandStage<8> d2;
    void reset() noexcept { d1.reset(); d2.reset(); }
    float run (const float* y, int m) noexcept
    {
        if (m == 1) return y[0];
        if (m == 2) return d1.down (y[0], y[1]);
        const float a = d2.down (y[0], y[1]), b = d2.down (y[2], y[3]);
        return d1.down (a, b);
    }
};

class OscBase : public Node, public DrawnSource
{
public:
    explicit OscBase (const NodeSpec& s) : Node (s) { fm.bind (s); bindDrawn (*this); }
    // v27: every oscillator here takes a drawn wave ("Wave Source" = Drawn); what it replaces depends on the module
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "v24Drawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "v24Drawn"); }
protected:
    FMSlot fm;
    OscIn oscIn() const noexcept
    {
        OscIn o; o.tune = p (0) + p (1) * 0.01f;
        if (fm.active()) { o.fmAmt = p (fm.amt); o.fmMode = pi (fm.mode); o.fmPort = fm.port; }
        return o;
    }
    static void finish (float* const* out, int n) noexcept { std::copy (out[0], out[0] + n, out[1]); }
};

template <class S>
class OscT : public OscBase
{
public:
    using OscBase::OscBase;
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { const float r = sr; st.ensure (n, [this, r] (S& v, int i) { initVoice (v, i, r); }); }
    void noteOn (int v, const VoiceInfo& vi) override { if (S* s = st.get (v)) onNote (*s, vi, pi (3) != 0); }
protected:
    VoiceSlots<S> st;
    virtual void initVoice (S&, int, float) {}
    virtual void onNote (S&, const VoiceInfo&, bool /*reset*/) {}
    S* voice (const Ctx& c, float* const* out) noexcept
    {
        S* s = st.get (c.voice);
        if (s == nullptr) { std::fill (out[0], out[0] + c.n, 0.0f); std::fill (out[1], out[1] + c.n, 0.0f); }
        return s;
    }
};

//==============================================================================
// PHASE SHAPER (vector phase shaping): P(phi) = V phi / D below the bend point, V + (1 - V)(phi - D)/(1 - D) above;
// out = sin (2 pi P). V > 1 squeezes extra cycles into the first part (a formant), D moves it in time.
struct VpsS { double ph = 0, lastPh = 0, pend = 0; OsDecimHQ dec; };   // pend: one sub-sample held back for the polyBLAMP
class PhaseShaperNode : public OscT<VpsS>
{
public:
    using OscT::OscT;
    enum { pD = 4, pV, pQuality };
    void onNote (VpsS& s, const VoiceInfo&, bool reset) override { if (reset) { s.ph = 0; s.lastPh = 0; } }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        VpsS* sp = voice (c, out); if (! sp) return; VpsS& s = *sp;
        const OscIn o = oscIn();
        const int m = 1 << std::clamp (pi (pQuality), 0, 5);
        const float d0 = smoothStart (pD), d1 = smoothEnd (pD), v0 = smoothStart (pV), v1 = smoothEnd (pV);
        const float l0 = smoothStart (2), l1 = smoothEnd (2), inv = 1.0f / (float) std::max (1, c.n);
        const bool dr = useDrawn();
        for (int i = 0; i < c.n; ++i)
        {
            const float t = (float) (i + 1) * inv;
            const double d = std::clamp ((double) lerpf (d0, d1, t), 0.005, 0.995), v = lerpf (v0, v1, t);
            const double fWarp = o.hz (in, i) * std::max (1.0, std::max (std::abs (v) / d, std::abs (1.0 - v) / (1.0 - d)));   // steepest slope
            const double dt = o.hz (in, i) / ((double) c.sr * m), pm = SG_IN (1, 0)[i];
            float y[32];
            const double sA = v / d, sB = (1.0 - v) / (1.0 - d);              // dP/dphase before / after the bend
            for (int k = 0; k < m; ++k)
            {
                const double ph = frac (s.ph + pm);
                const double P = ph < d ? v * ph / d : v + (1.0 - v) * (ph - d) / (1.0 - d);
                double cur = dr ? (double) drawn.read (frac (P), fWarp, (double) c.sr * m) : sin2piHQ (P);
                // polyBLAMP (triangle kernel): the bend (phase = D) and the wrap (phase = 1) are slope breaks of the output;
                // residual (1 - tau)^3 / 6 on the sample before, tau^3 / 6 on the sample after, scaled by the slope jump.
                const double adv = frac (ph - s.lastPh);                          // the phase really moved by ~dt (no PM jump)?
                if (! dr && dt > 0.0 && dt < 0.25 && std::abs (adv - dt) <= 0.25 * dt + 1.0e-12)
                {
                    const double l = s.lastPh;
                    auto blamp = [&] (double edge, double dSlope)
                    {
                        const double tau = std::clamp ((edge - l) / dt, 0.0, 1.0);
                        const double jump = std::clamp (dSlope * dt, -2.0, 2.0); // slope jump per sub-sample (bounded: past this
                                                                                  // the bend is far above Nyquist anyway)
                        s.pend += jump * (1.0 - tau) * (1.0 - tau) * (1.0 - tau) * (1.0 / 6.0);
                        cur    += jump * tau * tau * tau * (1.0 / 6.0);
                    };
                    if (l < d && l + dt >= d) blamp (d, 2.0 * kPiD * std::cos (2.0 * kPiD * v) * (sB - sA));
                    if (l + dt >= 1.0)        blamp (1.0, 2.0 * kPiD * (sA - sB));
                }
                y[k] = (float) s.pend;                                            // the held-back sample is final now
                s.pend = cur;
                s.lastPh = ph;
                s.ph = frac (s.ph + dt);
            }
            SG_OUT (0, 0)[i] = s.dec.run (y, m) * lerpf (l0, l1, t);
        }
        finish (out, c.n);
    }
};

//==============================================================================
// FEEDBACK FM: y = sin (2 pi (phi + beta * fb + I * op2)), fb = mean of the last two outputs (two-sample feedback averaging),
// Square feeds back fb * |fb| (even harmonics -> square-like). Op 2 (Ratio) has its own feedback.
struct FbS { double p1 = 0, p2 = 0; float a1 = 0, b1 = 0, a2 = 0, b2 = 0; Decim dec; };
class FeedbackFmNode : public OscT<FbS>
{
public:
    using OscT::OscT;
    enum { pFb = 4, pShape, pRatio, pIndex, pFb2, pQuality };
    void onNote (FbS& s, const VoiceInfo&, bool reset) override { if (reset) { s.p1 = s.p2 = 0; s.a1 = s.b1 = s.a2 = s.b2 = 0; } }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        FbS* sp = voice (c, out); if (! sp) return; FbS& s = *sp;
        const OscIn o = oscIn();
        const int m = 1 << std::clamp (pi (pQuality), 0, 2);
        const bool square = pi (pShape) == 1;
        const float f0 = smoothStart (pFb), f1 = smoothEnd (pFb), i0 = smoothStart (pIndex), i1 = smoothEnd (pIndex);
        const float g0 = smoothStart (pFb2), g1 = smoothEnd (pFb2), r0 = smoothStart (pRatio), r1 = smoothEnd (pRatio);
        const float l0 = smoothStart (2), l1 = smoothEnd (2), inv = 1.0f / (float) std::max (1, c.n);
        const bool dr = useDrawn();
        for (int i = 0; i < c.n; ++i)
        {
            const float t = (float) (i + 1) * inv;
            const float beta = lerpf (f0, f1, t) * 0.159155f, idx = lerpf (i0, i1, t) * 0.159155f, beta2 = lerpf (g0, g1, t) * 0.159155f, ratio = lerpf (r0, r1, t);
            const double dt = o.hz (in, i) / ((double) c.sr * m), pm = SG_IN (1, 0)[i];
            float y[4];
            for (int k = 0; k < m; ++k)
            {
                float mod = 0.0f;
                if (idx > 0.0f)
                {
                    const float m2 = sin2pi (s.p2 + beta2 * 0.5f * (s.a2 + s.b2));
                    s.b2 = s.a2; s.a2 = m2; mod = idx * m2;
                }
                float fb = 0.5f * (s.a1 + s.b1);
                if (square) fb *= std::abs (fb) * 1.5f;
                const double cph = s.p1 + pm + beta * fb + mod;
                const float v = dr ? drawn.read (frac (cph), dt * (double) c.sr * m * (1.0 + 4.0 * (double) (beta + idx)), (double) c.sr * m) : sin2pi (cph);
                s.b1 = s.a1; s.a1 = v;
                y[k] = v;
                s.p1 = frac (s.p1 + dt); s.p2 = frac (s.p2 + dt * ratio);
            }
            SG_OUT (0, 0)[i] = s.dec.run (y, m) * lerpf (l0, l1, t);
        }
        finish (out, c.n);
    }
};

//==============================================================================
// LOOP OSC: tuned feedback waveguide. Loop = fractional delay (4-point Lagrange) -> one-pole damping -> 4 first-order
// allpasses (stiffness / dispersion) -> gain -> saturation; the delay is shortened by the filters' phase delay at the
// note frequency so the pitch stays exact. Exciters: Pluck (noise burst through a pick-position comb), Bow (friction
// curve on the bow / string velocity difference), Breath (gated noise), Self (loop gain > 1, saturation sets the level).
struct LoopS
{
    std::vector<float> buf, cmb; int mask = 0, cmask = 0; int64_t w = 0, cw = 0;
    float lp = 0, ap[4] {}, pk1 = 0, pk2 = 0; int burst = 0; uint32_t rng = 1; float last = 0, prevGate = 0;
    double bph = 0;                                                   // v27: drawn pluck phase
};
class LoopOscNode : public OscT<LoopS>
{
public:
    using OscT::OscT;
    enum { pMode = 4, pDecay, pDamp, pStiff, pDrive, pExcite, pPos, pNoise };
    enum { Pluck, Bow, Breath, Self };
    void initVoice (LoopS& v, int i, float r) override
    {
        int n = 1024; while (n < (int) (r / 12.0f) + 16) n <<= 1;
        v.buf.assign ((size_t) n, 0.0f); v.mask = n - 1;
        v.cmb.assign ((size_t) n, 0.0f); v.cmask = n - 1;
        v.rng = 0x9E3779B9U * (uint32_t) (i + 1);
    }
    // the pluck fires on the gate's rising edge (every voice and unison copy sees it); Note Reset clears the loop
    void onNote (LoopS& s, const VoiceInfo&, bool reset) override
    {
        if (reset) { std::fill (s.buf.begin(), s.buf.end(), 0.0f); s.lp = 0; s.pk1 = s.pk2 = 0; std::fill (std::begin (s.ap), std::end (s.ap), 0.0f); }
    }
    static float wall (float x) noexcept { return std::abs (x) > 2.0f ? 3.0f * fastTanh (x / 3.0f) : x; }   // only at extreme levels
    // x[n - D] from a ring (write index w = next sample), 4-point Lagrange; D >= 2
    static float lagrange (const std::vector<float>& b, int mask, int64_t w, float D) noexcept
    {
        const double rp = (double) w - (double) D;
        const double fl = std::floor (rp); const int64_t i0 = (int64_t) fl; const float d = (float) (rp - fl);
        auto at = [&] (int64_t q) { return b[(size_t) (q & mask)]; };
        const float xm = at (i0 - 1), x0 = at (i0), x1 = at (i0 + 1), x2 = at (i0 + 2);
        return -d * (d - 1) * (d - 2) / 6.0f * xm + (d + 1) * (d - 1) * (d - 2) / 2.0f * x0
               - (d + 1) * d * (d - 2) / 2.0f * x1 + (d + 1) * d * (d - 1) / 6.0f * x2;
    }
    // focus peak (Self): RBJ peaking biquad at the note. Only the fundamental gets loop gain above 1, so the loop
    // locks to the note (no octave jumps, no DC latch); zero phase at the note, so the tuning is unaffected
    struct Peak { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    static Peak peakAt (double w, float gainLin, float q) noexcept
    {
        const double A = std::sqrt ((double) gainLin), al = std::sin (w) / (2.0 * q), cw = std::cos (w), a0 = 1.0 + al / A;
        Peak p; p.b0 = (float) ((1.0 + al * A) / a0); p.b1 = (float) (-2.0 * cw / a0); p.b2 = (float) ((1.0 - al * A) / a0);
        p.a1 = (float) (-2.0 * cw / a0); p.a2 = (float) ((1.0 - al / A) / a0);
        return p;
    }
    // phase delay (samples) of everything in the loop besides the delay line, at w (rad / sample)
    static float loopFilterDelay (float a, float apc, int nap, const Peak* pk, double w) noexcept
    {
        const std::complex<double> z1 = std::polar (1.0, -w), z2 = z1 * z1;
        std::complex<double> h = (1.0 - (double) a) / (1.0 - (double) a * z1);                     // damping one-pole
        for (int q = 0; q < nap; ++q) h *= ((double) apc + z1) / (1.0 + (double) apc * z1);      // dispersion allpasses
        if (pk) h *= ((double) pk->b0 + (double) pk->b1 * z1 + (double) pk->b2 * z2) / (1.0 + (double) pk->a1 * z1 + (double) pk->a2 * z2);
        const double ph = std::arg (h);                              // the allpasses can wrap: take the branch nearest their low-frequency delay
        double best = ph;
        for (int k = -3; k <= 3; ++k) { const double c = ph + 2.0 * kPiD * k; if (std::abs (-c / w - (double) nap * (1.0 - apc) / (1.0 + apc)) < std::abs (-best / w - (double) nap * (1.0 - apc) / (1.0 + apc))) best = c; }
        return (float) (-best / w);
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        LoopS* sp = voice (c, out); if (! sp) return; LoopS& s = *sp;
        const OscIn o = oscIn();
        const int mode = std::clamp (pi (pMode), 0, 3);
        const float damp = p (pDamp), stiff = p (pStiff), drive = p (pDrive), excite = p (pExcite), pos = p (pPos), noise = p (pNoise);
        const float a = 0.92f * damp;                                 // damping one-pole
        const float apc = -0.85f * stiff;                             // dispersion (negative: highs arrive early = stretched partials)
        const int nap = stiff > 0.001f ? 4 : 0;
        const double fBlock = std::max (1.0, std::abs (o.hz (in, 0)));
        const double wb = 2.0 * kPiD * std::min (fBlock, 0.45 * c.sr) / c.sr;
        const bool focus = mode == Self;
        const float boost = 2.0f;
        const Peak pk = peakAt (wb, boost, 2.0f);
        const float corr = loopFilterDelay (a, apc, nap, focus ? &pk : nullptr, wb);
        const float decay = std::max (0.01f, p (pDecay));
        const float k = 1.0f + 3.0f * drive;
        const float l0 = smoothStart (2), l1 = smoothEnd (2), inv = 1.0f / (float) std::max (1, c.n);
        const float maxD = (float) (s.mask - 8);
        const bool dr = useDrawn();
        for (int i = 0; i < c.n; ++i)
        {
            const double f = std::max (1.0, std::abs (o.hz (in, i)));
            const float D = std::clamp ((float) (c.sr / f) - corr, 4.0f, maxD);
            const float gIn = SG_IN (2, 0)[i];
            const bool gate = gIn > 0.5f;
            if (mode == Bow)
            {
                // bowed string (two delay lines, Smith / STK topology): bow -> nut -> bow and bow -> bridge -> bow,
                // inverting reflections at both ends, the damping / dispersion filter at the bridge, friction junction at the bow
                const float Db = std::clamp (pos * D, 2.0f, D - 2.0f), Dn = D - Db;
                float y = (1.0f - a) * lagrange (s.buf, s.mask, s.w, Db) + a * s.lp; s.lp = y;
                for (int q = 0; q < nap; ++q) { const float yy = apc * y + s.ap[q]; s.ap[q] = y - apc * yy; y = yy; }
                y *= std::pow (10.0f, -3.0f / (decay * (float) f));
                const float bridge = -y, nut = -lagrange (s.cmb, s.cmask, s.cw, Dn);
                float nv = SG_IN (3, 0)[i];
                if (gate)
                {
                    const float vb = (0.03f + 0.22f * excite) * (1.0f + noise * 0.15f * (rnd01 (s.rng) * 2.0f - 1.0f));
                    const float dv = vb - (bridge + nut);
                    const float slope = 5.0f - 4.0f * drive;                  // Drive = bow pressure
                    nv += dv * std::clamp (std::pow (std::abs (dv * slope) + 0.75f, -4.0f), 0.01f, 0.98f);
                }
                float toNeck = bridge + nv, toBridge = nut + nv;
                if (std::abs (toNeck) > 2.0f) toNeck = 3.0f * fastTanh (toNeck / 3.0f);       // soft wall: only at extreme levels
                if (std::abs (toBridge) > 2.0f) toBridge = 3.0f * fastTanh (toBridge / 3.0f);
                if (! std::isfinite (toNeck + toBridge)) { toNeck = toBridge = 0.0f; s.lp = 0; std::fill (std::begin (s.ap), std::end (s.ap), 0.0f); }
                s.cmb[(size_t) (s.cw & s.cmask)] = toNeck; ++s.cw;
                s.buf[(size_t) (s.w & s.mask)] = toBridge; ++s.w;
                s.prevGate = gIn;
                SG_OUT (0, 0)[i] = wall (y * 3.0f) * lerpf (l0, l1, (float) (i + 1) * inv);
                continue;
            }
            const float r = lagrange (s.buf, s.mask, s.w, D);
            s.lp = (1.0f - a) * r + a * s.lp;
            float y = s.lp;
            if (focus)
            {
                const float o2 = pk.b0 * y + s.pk1;                         // transposed direct form II
                s.pk1 = pk.b1 * y - pk.a1 * o2 + s.pk2; s.pk2 = pk.b2 * y - pk.a2 * o2;
                y = o2;
            }
            for (int q = 0; q < nap; ++q) { const float yy = apc * y + s.ap[q]; s.ap[q] = y - apc * yy; y = yy; }
            // loop gain: T60 = Decay for Pluck / Breath / Bow; above 1 for Self
            float g = std::pow (10.0f, -3.0f / (decay * (float) f));
            if (mode == Self) g = 1.03f + 0.25f * drive;
            if (focus) g /= boost;                                           // the peak supplies the rest at the note
            float loop = g * y, e = SG_IN (3, 0)[i];
            if (gate && s.prevGate <= 0.5f)
            {
                s.burst = (int) (std::max (0.1f, 2.0f + 18.0f * (1.0f - damp)) * 0.001f * c.sr);     // ~2..20 ms burst
                s.last = c.vi ? c.vi->velocity : 0.8f;
                s.bph = 0.0;
                if (dr) s.burst = std::max (2, (int) (c.sr / f));            // drawn: exactly one cycle of the shape
            }
            s.prevGate = gIn;
            switch (mode)
            {
                case Pluck:
                    if (s.burst > 0)
                    {
                        --s.burst;
                        const float src = dr ? drawn.shape (s.bph) : rnd01 (s.rng) * 2.0f - 1.0f;
                        s.bph += f / c.sr;
                        const float nz = src * excite * (0.4f + 0.6f * s.last);
                        // pick position: x - x[n - pos * D] (comb notches the harmonics at that point)
                        s.cmb[(size_t) (s.cw & s.cmask)] = nz;
                        const int pd = std::clamp ((int) (pos * D), 1, s.cmask - 1);
                        e += nz - s.cmb[(size_t) ((s.cw - pd) & s.cmask)];
                        ++s.cw;
                    }
                    break;
                case Breath:
                    if (gate) e += (rnd01 (s.rng) * 2.0f - 1.0f) * excite * (0.06f + 0.3f * noise);
                    break;
                default:
                    e += (rnd01 (s.rng) * 2.0f - 1.0f) * 1.0e-4f;    // seed: the loop grows from the noise floor
                    break;
            }
            float v = loop + e;
            if (mode == Self || drive > 0.0f) v = fastTanh (v * k) / k;
            else if (std::abs (v) > 2.0f) v = 3.0f * fastTanh (v / 3.0f);   // soft wall: a resonant exciter cannot run away
            if (! std::isfinite (v)) { v = 0.0f; s.lp = 0; s.pk1 = s.pk2 = 0; std::fill (std::begin (s.ap), std::end (s.ap), 0.0f); }
            s.buf[(size_t) (s.w & s.mask)] = v; ++s.w;
            SG_OUT (0, 0)[i] = wall (v * (mode == Self ? 0.8f * k : 1.0f)) * lerpf (l0, l1, (float) (i + 1) * inv);
        }
        finish (out, c.n);
    }
};

//==============================================================================
// CHAOS OSC: five dynamical systems, RK4, time-scaled so one characteristic cycle = one note period
struct ChS { double x = 0.1, y = 0, z = 0, t = 0; Decim dec; uint32_t salt = 1; };
class ChaosOscNode : public OscT<ChS>
{
public:
    using OscT::OscT;
    enum { pSystem = 4, pChaos, pChar, pOut, pQuality };
    enum { VdP, Rossler, Lorenz, Chua, Duffing };
    static void init (ChS& s, int sys, float jitter) noexcept
    {
        s.t = 0;
        switch (sys)
        {
            case Lorenz: s.x = 1.0 + jitter; s.y = 1.0; s.z = 20.0; break;
            case Chua:   s.x = 0.15 + jitter; s.y = 0.0; s.z = 0.0; break;
            case Rossler: s.x = 1.0 + jitter; s.y = 0.0; s.z = 0.0; break;
            default:     s.x = 0.5 + jitter; s.y = 0.0; s.z = 0.0; break;
        }
    }
    void initVoice (ChS& v, int i, float) override { v.salt = 0x2545F491U * (uint32_t) (i + 3); init (v, std::clamp (pi (pSystem), 0, 4), 0.0f); }
    void onNote (ChS& s, const VoiceInfo&, bool reset) override { if (reset) init (s, std::clamp (pi (pSystem), 0, 4), (rnd01 (s.salt) - 0.5f) * 1.0e-3f); }

    // derivative of the system; t = time (Duffing forcing)
    static void deriv (int sys, double a, double b, double x, double y, double z, double t, double& dx, double& dy, double& dz) noexcept
    {
        switch (sys)
        {
            case VdP:     dx = y; dy = a * (1.0 - x * x) * y - x + b; dz = 0; break;
            case Rossler: dx = -y - z; dy = x + 0.2 * y; dz = 0.2 + z * (x - a); break;
            case Lorenz:  dx = 10.0 * (y - x); dy = x * (a - z) - y; dz = x * y - b * z; break;
            case Chua:
            {
                const double m0 = -1.143, m1 = -0.714;
                const double gx = m1 * x + 0.5 * (m0 - m1) * (std::abs (x + 1.0) - std::abs (x - 1.0));
                dx = a * (y - x - gx); dy = x - y + z; dz = -b * y; break;
            }
            default:      dx = y; dy = -b * y + x - x * x * x + a * std::cos (1.2 * t); dz = 0; break;
        }
    }
    // system time per note cycle, system parameters, output scale
    static void setup (int sys, float chaos, float chr, double& T, double& a, double& b, double& hmax) noexcept
    {
        switch (sys)
        {
            case VdP:
            {
                a = 0.1 + 5.9 * chaos; b = 0.6 * chr;                     // mu: sine -> relaxation; b: asymmetry
                T = a < 2.5 ? 2.0 * kPiD * (1.0 + a * a / 16.0) : 1.614 * a + 7.014 * std::pow (a, -1.0 / 3.0);
                hmax = 0.05; break;
            }
            case Rossler: a = 2.5 + 3.8 * chaos; b = 0; T = 5.74 + 0.13 * chaos; hmax = 0.05; break;   // c: period 1 -> chaos
            case Lorenz:  a = 28.0 + 36.0 * chaos * chaos; b = 8.0 / 3.0 * (0.6 + 0.8 * chr); T = 0.762 * std::pow (28.0 / a, 0.6); hmax = 0.006; break;   // pitch = rotation (Out Z)
            case Chua:    a = 9.7 + 6.0 * chaos; b = 28.0 - 6.0 * chr; T = 1.49 + 0.3 * std::min (chaos, 0.5f); hmax = 0.02; break;
            default:      a = 0.2 + 0.4 * chaos; b = 0.3 - 0.25 * chr; T = 2.0 * kPiD / 1.2; hmax = 0.05; break;   // gamma, delta
        }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        ChS* sp = voice (c, out); if (! sp) return; ChS& s = *sp;
        const OscIn o = oscIn();
        const int sys = std::clamp (pi (pSystem), 0, 4), outSel = std::clamp (pi (pOut), 0, 2);
        const int m = 1 << std::clamp (pi (pQuality), 0, 2);
        double T, a, b, hmax;
        setup (sys, p (pChaos), p (pChar), T, a, b, hmax);
        static const double scale[5][3] = { { 0.5, 0.25, 1 }, { 0.09, 0.09, 0.05 }, { 0.05, 0.035, 0.04 }, { 0.4, 2.5, 0.3 }, { 0.65, 0.5, 1 } };
        static const double offs[5][3] = { { 0, 0, 0 }, { 0, 0, 4 }, { 0, 0, 24 }, { 0, 0, 0 }, { 0, 0, 0 } };
        const bool dr = useDrawn();
        const float l0 = smoothStart (2), l1 = smoothEnd (2), inv = 1.0f / (float) std::max (1, c.n);
        for (int i = 0; i < c.n; ++i)
        {
            const double f = std::abs (o.hz (in, i));
            const double h = T * f / ((double) c.sr * m);
            const int sub = std::clamp ((int) std::ceil (h / hmax), 1, 8);
            const double hs = h / sub;
            float y[4];
            for (int k = 0; k < m; ++k)
            {
                for (int q = 0; q < sub; ++q)
                {
                    double k1x, k1y, k1z, k2x, k2y, k2z, k3x, k3y, k3z, k4x, k4y, k4z;
                    deriv (sys, a, b, s.x, s.y, s.z, s.t, k1x, k1y, k1z);
                    deriv (sys, a, b, s.x + 0.5 * hs * k1x, s.y + 0.5 * hs * k1y, s.z + 0.5 * hs * k1z, s.t + 0.5 * hs, k2x, k2y, k2z);
                    deriv (sys, a, b, s.x + 0.5 * hs * k2x, s.y + 0.5 * hs * k2y, s.z + 0.5 * hs * k2z, s.t + 0.5 * hs, k3x, k3y, k3z);
                    deriv (sys, a, b, s.x + hs * k3x, s.y + hs * k3y, s.z + hs * k3z, s.t + hs, k4x, k4y, k4z);
                    s.x += hs / 6.0 * (k1x + 2 * k2x + 2 * k3x + k4x);
                    s.y += hs / 6.0 * (k1y + 2 * k2y + 2 * k3y + k4y);
                    s.z += hs / 6.0 * (k1z + 2 * k2z + 2 * k3z + k4z);
                    s.t += hs; if (s.t > 2.0e4 * kPiD / 1.2) s.t -= 2.0e4 * kPiD / 1.2;     // keep the forcing phase precise
                }
                if (! std::isfinite (s.x + s.y + s.z) || std::abs (s.x) + std::abs (s.y) + std::abs (s.z) > 1.0e4) init (s, sys, 0.0f);
                const double v = outSel == 0 ? s.x : outSel == 1 ? s.y : s.z;
                y[k] = (float) ((v - offs[sys][outSel]) * scale[sys][outSel]);
            }
            float v = s.dec.run (y, m);
            v = fastTanh (v * 0.9f) / 0.9f;                               // gentle ceiling for the wilder settings
            if (dr) v = drawn.shape (0.5 + 0.25 * (double) std::clamp (v, -2.0f, 2.0f));   // v27: drawn transfer curve
            SG_OUT (0, 0)[i] = v * lerpf (l0, l1, (float) (i + 1) * inv);
        }
        finish (out, c.n);
    }
};

//==============================================================================
// WAVE TERRAIN: an elliptical orbit (centre, radius, ellipse, rotation) traced once per period over a surface
struct TerS { double ph = 0; Decim dec; };
class TerrainOscNode : public OscT<TerS>
{
public:
    using OscT::OscT;
    enum { pTerrain = 4, pRadius, pCx, pCy, pEllipse, pRot, pWarp, pQuality };
    void onNote (TerS& s, const VoiceInfo&, bool reset) override { if (reset) s.ph = 0; }
    static float terrain (int t, float x, float y, float k) noexcept
    {
        switch (t)
        {
            case 0:  return sin2pi (0.5 * k * (x * x + y * y));                                  // Ripple
            case 1:  return sin2pi (0.5 * k * x) * sin2pi (0.5 * k * y);                         // Egg Crate
            case 2:  return fastTanh (k * (x * x - y * y));                                       // Saddle
            case 3:  { const float r = std::sqrt (x * x + y * y); return sin2pi (0.5 * k * r + 3.0 * std::atan2 (y, x) / (2.0 * kPiD)); }   // Spiral
            case 4:                                                                                    // Peaks
            {
                const float X = x * 1.5f * (0.5f + 0.25f * k), Y = y * 1.5f * (0.5f + 0.25f * k);
                const float v = 3.0f * (1 - X) * (1 - X) * std::exp (-X * X - (Y + 1) * (Y + 1))
                              - 10.0f * (X / 5 - X * X * X - Y * Y * Y * Y * Y) * std::exp (-X * X - Y * Y)
                              - std::exp (-(X + 1) * (X + 1) - Y * Y) / 3.0f;
                return v * 0.125f;
            }
            default:                                                                                   // Chebyshev
            {
                const float cx = std::clamp (x, -0.999f, 0.999f), cy = std::clamp (y, -0.999f, 0.999f);
                return std::cos (k * std::acos (cx)) * std::cos ((k + 1.0f) * std::acos (cy));
            }
        }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        TerS* sp = voice (c, out); if (! sp) return; TerS& s = *sp;
        const OscIn o = oscIn();
        const int ter = std::clamp (pi (pTerrain), 0, 5), m = 1 << std::clamp (pi (pQuality), 0, 2);
        const bool dr = useDrawn();
        const float R0 = smoothStart (pRadius), R1 = smoothEnd (pRadius), cx0 = smoothStart (pCx), cx1 = smoothEnd (pCx);
        const float cy0 = smoothStart (pCy), cy1 = smoothEnd (pCy), e0 = smoothStart (pEllipse), e1 = smoothEnd (pEllipse);
        const float r0 = smoothStart (pRot), r1 = smoothEnd (pRot), w0 = smoothStart (pWarp), w1 = smoothEnd (pWarp);
        const float l0 = smoothStart (2), l1 = smoothEnd (2), inv = 1.0f / (float) std::max (1, c.n);
        for (int i = 0; i < c.n; ++i)
        {
            const float t = (float) (i + 1) * inv;
            const float R = lerpf (R0, R1, t), cx = lerpf (cx0, cx1, t), cy = lerpf (cy0, cy1, t), E = lerpf (e0, e1, t), k = lerpf (w0, w1, t);
            const float rot = lerpf (r0, r1, t), cr = cos2pi (rot), sr_ = sin2pi (rot);
            const double dt = o.hz (in, i) / ((double) c.sr * m), pm = SG_IN (1, 0)[i];
            float y[4];
            for (int q = 0; q < m; ++q)
            {
                const double ph = s.ph + pm;
                const float u = cos2pi (ph), v = sin2pi (ph) * E;
                const float x = cx + R * (u * cr - v * sr_), yy = cy + R * (u * sr_ + v * cr);
                y[q] = dr ? 0.5f * (drawn.shape (0.25 * k * x) + drawn.shape (0.25 * k * yy)) : terrain (ter, x, yy, k);
                s.ph = frac (s.ph + dt);
            }
            SG_OUT (0, 0)[i] = s.dec.run (y, m) * lerpf (l0, l1, t);
        }
        finish (out, c.n);
    }
};

//==============================================================================
// SCANNED: a ring of 64 masses joined by springs (stiffness), tied to rest (centering), damped; struck on the note
// with a shape, optionally driven while the gate is held (Excite) or by the Force input. The physics runs at Speed
// (updates per second, independent of the pitch); after each update the ring's shape is analysed into harmonics and
// played additively up to Nyquist -> no aliasing at any pitch.
constexpr int kMasses = 64, kHarm = 31;
struct ScanS
{
    float x[kMasses] {}, v[kMasses] {}, tgt[kMasses] {};
    float ca[kHarm + 1] {}, sa[kHarm + 1] {}, pa[kHarm + 1] {}, pb[kHarm + 1] {};   // current / previous coefficients
    double ph = 0, upd = 0; uint32_t rng = 7; float prevGate = 0; bool reset = true;
};
class ScannedOscNode : public OscT<ScanS>
{
public:
    using OscT::OscT;
    enum { pShape = 4, pStiff, pDamp, pCenter, pSpeed, pExcite, pWidth, pHarm };
    static const float* costab() { static const auto t = [] { std::array<float, kMasses * (kHarm + 1)> a {}; for (int k = 0; k <= kHarm; ++k) for (int i = 0; i < kMasses; ++i) a[(size_t) (k * kMasses + i)] = (float) std::cos (2.0 * kPiD * k * i / kMasses); return a; }(); return t.data(); }
    static const float* sintab() { static const auto t = [] { std::array<float, kMasses * (kHarm + 1)> a {}; for (int k = 0; k <= kHarm; ++k) for (int i = 0; i < kMasses; ++i) a[(size_t) (k * kMasses + i)] = (float) std::sin (2.0 * kPiD * k * i / kMasses); return a; }(); return t.data(); }
    void strikeShape (ScanS& s) noexcept
    {
        const int shape = std::clamp (pi (pShape), 0, 4);
        const float w = std::clamp (p (pWidth), 0.02f, 1.0f);
        for (int i = 0; i < kMasses; ++i)
        {
            const float u = (float) i / kMasses;
            float v;
            switch (shape)
            {
                case 0:  { const float d = std::abs (u - 0.5f) / (0.5f * w); v = d < 1.0f ? 0.5f + 0.5f * std::cos (kPi * d) : 0.0f; break; }   // Bump
                case 1:  v = rnd01 (s.rng) * 2.0f - 1.0f; break;                                                                                 // Noise
                case 2:  v = 2.0f * u - 1.0f; break;                                                                                             // Saw
                case 3:  v = u < 0.5f * w + 0.25f ? 1.0f : -1.0f; break;                                                                         // Square
                default: v = std::sin (2.0f * kPi * u); break;                                                                                   // Sine
            }
            if (useDrawn()) v = drawn.shape (u);                                                                                          // v27: drawn
            s.tgt[i] = v;
        }
    }
    void analyse (ScanS& s) noexcept
    {
        std::copy (std::begin (s.ca), std::end (s.ca), std::begin (s.pa)); std::copy (std::begin (s.sa), std::end (s.sa), std::begin (s.pb));
        const float* C = costab(); const float* S = sintab();
        for (int k = 1; k <= kHarm; ++k)
        {
            float a = 0, b = 0;
            for (int i = 0; i < kMasses; ++i) { a += s.x[i] * C[k * kMasses + i]; b += s.x[i] * S[k * kMasses + i]; }
            s.ca[k] = a * (2.0f / kMasses); s.sa[k] = b * (2.0f / kMasses);
        }
    }
    // the strike fires on the gate's rising edge (every voice and unison copy sees it)
    void strike (ScanS& s, float velocity) noexcept
    {
        strikeShape (s);
        const float g = 0.5f + 0.5f * velocity;
        for (int i = 0; i < kMasses; ++i)
        {
            s.x[i] = (s.reset ? 0.0f : s.x[i]) + s.tgt[i] * g;
            if (std::abs (s.x[i]) > 2.0f) s.x[i] = 3.0f * fastTanh (s.x[i] / 3.0f);       // repeated strikes cannot pile up
            if (s.reset) s.v[i] = 0.0f;
        }
        analyse (s); std::copy (std::begin (s.ca), std::end (s.ca), std::begin (s.pa)); std::copy (std::begin (s.sa), std::end (s.sa), std::begin (s.pb));
        s.upd = 0;
    }
    void onNote (ScanS& s, const VoiceInfo&, bool reset) override { s.reset = reset; if (reset) s.ph = 0; }
    void initVoice (ScanS& v, int i, float) override { v.rng = 0x9E3779B9U * (uint32_t) (i + 5); costab(); sintab(); }   // tables built here, not on the audio thread
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        ScanS* sp = voice (c, out); if (! sp) return; ScanS& s = *sp;
        const OscIn o = oscIn();
        const float stf = p (pStiff), dm = p (pDamp), ce = p (pCenter), ex = p (pExcite);
        const float k = 0.0005f + 0.6f * stf * stf, d = 0.00002f + 0.08f * dm * dm, cen = 0.00005f + 0.05f * ce * ce;
        const double interval = std::max (1.0, (double) c.sr / std::max (1.0f, p (pSpeed)));
        const int hmax = std::clamp (pi (pHarm), 1, kHarm);
        const float l0 = smoothStart (2), l1 = smoothEnd (2), inv = 1.0f / (float) std::max (1, c.n);
        if (ex > 0.0f && pi (pShape) == 1) strikeShape (s);                // Noise keeps changing while driven
        for (int i = 0; i < c.n; ++i)
        {
            const float gIn = SG_IN (2, 0)[i];
            if (gIn > 0.5f && s.prevGate <= 0.5f) strike (s, c.vi ? c.vi->velocity : 0.8f);
            s.prevGate = gIn;
            if (++s.upd >= interval)
            {
                s.upd -= interval;
                const bool gate = gIn > 0.5f;
                const float force = SG_IN (3, 0)[i];
                float acc[kMasses];
                for (int q = 0; q < kMasses; ++q)
                {
                    const float l = s.x[(q + kMasses - 1) & (kMasses - 1)], r = s.x[(q + 1) & (kMasses - 1)];
                    acc[q] = k * (l + r - 2.0f * s.x[q]) - cen * s.x[q] - d * s.v[q];
                    if (gate && ex > 0.0f) acc[q] += 0.02f * ex * (s.tgt[q] - s.x[q]);
                    if (force != 0.0f) acc[q] += 0.05f * force * (q == kMasses / 2 ? 1.0f : 0.0f);
                }
                for (int q = 0; q < kMasses; ++q)
                {
                    s.v[q] += acc[q]; s.x[q] += s.v[q];
                    if (std::abs (s.x[q]) > 2.0f) { s.x[q] = 3.0f * fastTanh (s.x[q] / 3.0f); s.v[q] *= 0.5f; }   // driven hard: soft wall
                    if (! std::isfinite (s.x[q] + s.v[q])) { s.x[q] = 0; s.v[q] = 0; }
                }
                analyse (s);
            }
            const double f = o.hz (in, i);
            const int K = std::min (hmax, (int) std::floor (0.45 * c.sr / std::max (1.0, std::abs (f))));
            const float t = (float) (s.upd / interval);
            const double ph = s.ph + SG_IN (1, 0)[i];
            const float c1 = cos2pi (ph), s1 = sin2pi (ph);
            float cr = c1, si = s1, y = 0.0f;
            for (int h = 1; h <= K; ++h)
            {
                y += lerpf (s.pa[h], s.ca[h], t) * cr + lerpf (s.pb[h], s.sa[h], t) * si;
                const float nc = cr * c1 - si * s1; si = si * c1 + cr * s1; cr = nc;      // next harmonic: rotate
            }
            s.ph = frac (s.ph + f / c.sr);
            SG_OUT (0, 0)[i] = y * lerpf (l0, l1, (float) (i + 1) * inv);
        }
        finish (out, c.n);
    }
};

//==============================================================================
// PULSAR: each period starts a pulsaret = Cycles periods of the formant frequency under a window; the rest of the
// period is silent. Formant in Hz (fixed: vocal / resonant) or as a ratio of the pitch. A second formant, and
// stochastic masking (each pulse is skipped with probability Mask: rhythms at low rates, rough textures at audio rates).
struct PulS { double ph = 0; bool on = true; uint32_t rng = 11; Decim dec; };
class PulsarOscNode : public OscT<PulS>
{
public:
    using OscT::OscT;
    enum { pFormant = 4, pFMode, pRatio, pCycles, pWindow, pF2, pF2Mix, pMask, pQuality };
    void initVoice (PulS& v, int i, float) override { v.rng = 0x85EBCA77U * (uint32_t) (i + 9); }
    void onNote (PulS& s, const VoiceInfo&, bool reset) override { if (reset) { s.ph = 0; s.on = true; } }
    static float window (int w, float u) noexcept
    {
        switch (w)
        {
            case 0:  return 0.5f - 0.5f * cos2pi (u);                                     // Hann
            case 1:  { const float d = (u - 0.5f) * 5.0f; return std::exp (-0.5f * d * d) * (0.5f - 0.5f * cos2pi (u)); }   // Gauss (tapered)
            case 2:  return (1.0f - u) * std::exp (-4.0f * u) * (1.0f - std::exp (-60.0f * u));            // Expodec
            case 3:  return u * std::exp (-4.0f * (1.0f - u)) * (1.0f - std::exp (-60.0f * (1.0f - u)));  // Rexpodec
            default: return u < 0.15f ? 0.5f - 0.5f * cos2pi (u / 0.3f) : u > 0.85f ? 0.5f - 0.5f * cos2pi ((1.0f - u) / 0.3f) : 1.0f;   // Tukey
        }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        PulS* sp = voice (c, out); if (! sp) return; PulS& s = *sp;
        const OscIn o = oscIn();
        const int m = 1 << std::clamp (pi (pQuality), 0, 2), win = std::clamp (pi (pWindow), 0, 4);
        const bool ratioMode = pi (pFMode) == 1;
        const float cyc = std::max (0.25f, p (pCycles)), mask = p (pMask);
        const float fo0 = smoothStart (pFormant), fo1 = smoothEnd (pFormant), ra0 = smoothStart (pRatio), ra1 = smoothEnd (pRatio);
        const float f20 = smoothStart (pF2), f21 = smoothEnd (pF2), mx0 = smoothStart (pF2Mix), mx1 = smoothEnd (pF2Mix);
        const float l0 = smoothStart (2), l1 = smoothEnd (2), inv = 1.0f / (float) std::max (1, c.n);
        const double nyq = 0.45 * c.sr;
        const bool dr = useDrawn();
        auto car = [&] (double x, double fr) noexcept { return dr ? drawn.read (frac (x), fr, (double) c.sr * m) : sin2pi (x); };
        for (int i = 0; i < c.n; ++i)
        {
            const float t = (float) (i + 1) * inv;
            const double f = std::max (0.01, std::abs (o.hz (in, i)));
            const double F1 = std::min (nyq, ratioMode ? f * lerpf (ra0, ra1, t) : (double) lerpf (fo0, fo1, t));
            const double F2 = std::min (nyq, F1 * lerpf (f20, f21, t));
            const float mix = lerpf (mx0, mx1, t);
            const double d1 = std::min (1.0, cyc * f / F1), d2 = std::min (1.0, cyc * f / F2);
            const double dt = f / ((double) c.sr * m), pm = SG_IN (1, 0)[i];
            float y[4];
            for (int q = 0; q < m; ++q)
            {
                const double ph = frac (s.ph + pm);
                float v = 0.0f;
                if (s.on)
                {
                    if (ph < d1) { const double u = ph / d1; v += (1.0f - mix) * car (cyc * u * (F1 * d1 / (cyc * f)), F1) * window (win, (float) u); }
                    if (mix > 0.0f && ph < d2) { const double u = ph / d2; v += mix * car (cyc * u * (F2 * d2 / (cyc * f)), F2) * window (win, (float) u); }
                }
                y[q] = v;
                const double nx = s.ph + dt;
                if (nx >= 1.0) s.on = rnd01 (s.rng) >= mask;                 // a new period: keep or mask this pulse
                s.ph = frac (nx);
            }
            SG_OUT (0, 0)[i] = s.dec.run (y, m) * lerpf (l0, l1, t);
        }
        finish (out, c.n);
    }
};
} // namespace

//==============================================================================
void registerV24Modules (Registry& r)
{
    const std::vector<std::string> q3 = { "1x", "2x", "4x" };
    { auto s = mk ("phase_shaper", "Phase Shaper", Category::Osc,
                   "Vector phase shaping: a sine whose phase is bent at a movable point. D = where in the cycle the bend sits, "
                   "V = how many cycles are squeezed in before it. V = 0.5, D = 0.5: pure sine; V above 1 grows a "
                   "formant-like resonance (vocal, nasal, sync-like sweeps without sync); D near the edges = buzzy pulses. "
                   "Both are smooth to modulate. Quality = internal oversampling.");
      oscSpec (s);
      s.params.push_back (prm ("D", 0.01f, 0.99f, 0.5f)); s.params.push_back (prm ("V", 0, 8, 1.5f));
      s.params.push_back (choice ("Quality", { "1x", "2x", "4x", "8x", "16x", "32x" }, 4));
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0)); addFMPort (s); reg<PhaseShaperNode> (r, s); }

    { auto s = mk ("feedback_fm", "Feedback FM", Category::Osc,
                   "Self-feedback FM oscillator: the sine modulates its own phase. Feedback 0 = sine, 1 = bright saw (1 radian), above = "
                   "growl, then noise. Shape Square feeds back the rectified output for a hollow square. A second operator (Ratio, "
                   "Index) with its own feedback modulates it for metallic, bell and bass tones. 4x oversampled by default.");
      oscSpec (s);
      s.params.push_back (prm ("Feedback", 0, 1.5f, 0.6f)); s.params.push_back (choice ("Shape", { "Saw", "Square" }, 0));
      s.params.push_back (prm ("Ratio", 0.25f, 16, 2, "x", 0.4f)); s.params.push_back (prm ("Index", 0, 8, 0));
      s.params.push_back (prm ("Op2 Feedback", 0, 1.5f, 0)); s.params.push_back (choice ("Quality", q3, 2));
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0)); addFMPort (s); reg<FeedbackFmNode> (r, s); }

    { auto s = mk ("loop_osc", "Loop Osc", Category::Osc,
                   "Feedback waveguide oscillator: a delay loop tuned to the note (exact pitch: the loop filters are compensated). "
                   "Pluck = noise burst through a pick-position comb (strings, harps), Bow = friction against the bow while the gate "
                   "is held (cello-like sustain), Breath = gated noise exciting the loop (whistles, flutes, wind), Self = the loop "
                   "feeds back above unity and saturates (screaming, singing feedback; Drive = harder). Decay = ring time, "
                   "Damping = darker loop, Stiffness = dispersion (piano / bell-like stretched partials). Exciter input = any audio.");
      oscSpec (s);
      s.ins.push_back (pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate)); s.ins.push_back (pin ("Exciter", SigType::Audio));
      s.params.push_back (choice ("Mode", { "Pluck", "Bow", "Breath", "Self" }, 0));
      s.params.push_back (prm ("Decay", 0.05f, 30, 3, "s", 0.4f)); s.params.push_back (prm ("Damping", 0, 1, 0.3f));
      s.params.push_back (prm ("Stiffness", 0, 1, 0)); s.params.push_back (prm ("Drive", 0, 1, 0.2f));
      s.params.push_back (prm ("Excite", 0, 1, 0.7f)); s.params.push_back (prm ("Position", 0.02f, 0.5f, 0.13f));
      s.params.push_back (prm ("Noise", 0, 1, 0.3f));
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0)); addFMPort (s); reg<LoopOscNode> (r, s); }

    { auto s = mk ("chaos_osc", "Chaos Osc", Category::Osc,
                   "Chaotic oscillator: a dynamical system solved every sample and time-scaled to the note. Van der Pol: sine -> "
                   "relaxation buzz (pitched). Rossler: clean at low Chaos, period doubling, then chaos. Lorenz: the butterfly - "
                   "rough, unstable (Out Z = the pitched rotation). Chua: double scroll circuit. Duffing: a driven double well that locks to the note, then "
                   "breaks into chaos. Character = the system's second parameter, Out = which variable you hear.");
      oscSpec (s);
      s.params.push_back (choice ("System", { "Van der Pol", "Rossler", "Lorenz", "Chua", "Duffing" }, 0));
      s.params.push_back (prm ("Chaos", 0, 1, 0.3f)); s.params.push_back (prm ("Character", 0, 1, 0.5f));
      s.params.push_back (choice ("Out", { "X", "Y", "Z" }, 0)); s.params.push_back (choice ("Quality", q3, 1));
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0)); addFMPort (s); reg<ChaosOscNode> (r, s); }

    { auto s = mk ("wave_terrain", "Wave Terrain", Category::Osc,
                   "Wave terrain synthesis: an elliptical orbit is traced over a 2D surface once per period and the height is the "
                   "waveform. Terrains: Ripple, Egg Crate, Saddle, Spiral, Peaks, Chebyshev. Radius = brightness, Centre X / Y = "
                   "where on the surface, Ellipse and Rotation = orbit shape, Warp = surface detail. Every knob morphs smoothly - "
                   "modulate them for evolving tones.");
      oscSpec (s);
      s.params.push_back (choice ("Terrain", { "Ripple", "Egg Crate", "Saddle", "Spiral", "Peaks", "Chebyshev" }, 1));
      s.params.push_back (prm ("Radius", 0, 1, 0.5f)); s.params.push_back (prm ("Centre X", -1, 1, 0.1f)); s.params.push_back (prm ("Centre Y", -1, 1, 0.2f));
      s.params.push_back (prm ("Ellipse", 0.05f, 1, 1)); s.params.push_back (prm ("Rotation", 0, 1, 0)); s.params.push_back (prm ("Warp", 0.5f, 8, 2));
      s.params.push_back (choice ("Quality", q3, 1));
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0)); addFMPort (s); reg<TerrainOscNode> (r, s); }

    { auto s = mk ("scanned", "Scanned", Category::Osc,
                   "Scanned synthesis: a ring of 64 masses and springs is struck on each note (Shape, Width) and left to vibrate "
                   "slowly; its shape is the waveform, so the timbre moves physically. Stiffness = how fast waves travel round the "
                   "ring, Damping = how fast it settles, Centering = pull back to rest, Speed = physics rate (evolution speed), "
                   "Excite = keeps pushing toward the shape while the gate is held, Force input = push it with any signal. "
                   "Played additively up to Nyquist: no aliasing at any pitch.");
      oscSpec (s);
      s.ins.push_back (pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate)); s.ins.push_back (pin ("Force", SigType::Audio));
      s.params.push_back (choice ("Shape", { "Bump", "Noise", "Saw", "Square", "Sine" }, 0));
      s.params.push_back (prm ("Stiffness", 0, 1, 0.3f)); s.params.push_back (prm ("Damping", 0, 1, 0.2f)); s.params.push_back (prm ("Centering", 0, 1, 0.1f));
      s.params.push_back (prm ("Speed", 20, 4000, 400, "Hz", 0.4f)); s.params.push_back (prm ("Excite", 0, 1, 0.2f));
      s.params.push_back (prm ("Width", 0.02f, 1, 0.3f)); s.params.push_back (prmInt ("Harmonics", 1, 31, 31));
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0)); addFMPort (s); reg<ScannedOscNode> (r, s); }

    { auto s = mk ("pulsar", "Pulsar", Category::Osc,
                   "Pulsar synthesis: every period fires a short pulsaret - Cycles periods of the formant frequency under a "
                   "window - followed by silence. The pitch sets the pulse rate, the formant sets the resonance (fixed Hz = "
                   "vocal / talking, Ratio = follows the note). Formant 2 adds a second resonance. Mask skips pulses at random: "
                   "rhythms at low rates, rough and breathy at audio rates.");
      oscSpec (s);
      s.params.push_back (prm ("Formant", 50, 8000, 800, "Hz", 0.3f)); s.params.push_back (choice ("Formant Mode", { "Hz", "Ratio" }, 0));
      s.params.push_back (prm ("Ratio", 0.5f, 32, 4, "x", 0.4f)); s.params.push_back (prm ("Cycles", 0.5f, 8, 1));
      s.params.push_back (choice ("Window", { "Hann", "Gauss", "Expodec", "Rexpodec", "Tukey" }, 0));
      s.params.push_back (prm ("Formant 2", 1, 4, 1.5f, "x")); s.params.push_back (prm ("F2 Mix", 0, 1, 0));
      s.params.push_back (prm ("Mask", 0, 1, 0)); s.params.push_back (choice ("Quality", q3, 1));
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0)); addFMPort (s); reg<PulsarOscNode> (r, s); }
}
#undef SG_IN
#undef SG_OUT
} // namespace sg
