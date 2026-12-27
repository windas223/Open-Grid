#include <cmath>
#include <cstring>
#include <complex>
// =============================================================================
//  Spectra Grid - v16.7: low-level DSP building blocks
//
//  Unit Delay (z^-1), Delay Line (Hermite, modulated), Integrator, Differentiator,
//  Edge Detect, Change Detect, Schmitt Trigger, Compare, Math Fn, Wrap / Fold,
//  Peak Hold, Sample Rate, Biquad (RBJ, 8 types), Router (1 -> 8),
//  Arithmetic (two inputs), Memory (array read / write), Timer,
//  Switch and XFade with a growing input bank (connect as many as you like, up
//  to 62 / 63 - the engine's 64-port limit: the grid always shows one free input), Glide (one-knob portamento).
// =============================================================================
#include "SGAnalogFilters.h"
#include "SGNode.h"
#include "SGCurve.h"

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

template <class S> struct VN : Node { using Node::Node; S st[kMaxVoices] {}; };

//------------------------------------------------------------------------------
struct UnitDelayNode : VN<std::array<float, 2>>
{
    using VN::VN;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i) { const float x = SG_IN (0, ch)[i]; SG_OUT (0, ch)[i] = s[(size_t) ch]; s[(size_t) ch] = x; }
    }
};

//------------------------------------------------------------------------------
struct DelayLineNode : Node
{
    float silentTailSeconds() const noexcept override { return 2.1f; }   // v18: echoes up to 2 s must not be put to sleep
    using Node::Node;
    struct S { std::vector<float> b[2]; int w = 0, mask = 0; };
    VoiceSlots<S> st;
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override
    {
        const int len = (int) (sr * 2.05f) + 8;
        st.ensure (n, [len] (S& v, int) { int z = 4; while (z < len) z <<= 1; for (auto& b : v.b) b.assign ((size_t) z, 0.0f); v.mask = z - 1; });
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto* sp_ = st.get (c.voice);
        if (sp_ == nullptr) { for (int ch = 0; ch < 2; ++ch) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (0, ch)); return; }
        auto& s = *sp_;
        const float fb = p (1), mix = p (2);
        for (int i = 0; i < c.n; ++i)
        {
            const double d = std::clamp ((double) SG_IN (1, 0)[i] * 0.001 * c.sr, 1.0, (double) s.mask - 4.0);
            const int k = (int) d; const double f = d - k;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* b = s.b[ch].data();
                const float xin = SG_IN (0, ch)[i];
                // q samples ago (q = 0: the input now; the line holds the past)
                auto at = [&] (int q) { return q <= 0 ? (double) xin : (double) b[(s.w + 1 - q) & s.mask]; };
                const double x0 = at (k - 1), x1 = at (k), x2 = at (k + 1), x3 = at (k + 2);
                const double c1 = 0.5 * (x2 - x0), c2 = x0 - 2.5 * x1 + 2.0 * x2 - 0.5 * x3, c3 = 0.5 * (x3 - x0) + 1.5 * (x1 - x2);
                const float y = (float) (((c3 * f + c2) * f + c1) * f + x1);
                const float x = SG_IN (0, ch)[i];
                s.b[ch][(size_t) ((s.w + 1) & s.mask)] = x + fb * y;
                SG_OUT (0, ch)[i] = x * (1.0f - mix) + y * mix;
            }
            s.w = (s.w + 1) & s.mask;
        }
    }
};

//------------------------------------------------------------------------------
struct IntegratorNode : VN<std::array<double, 3>>
{
    using VN::VN;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const double gain = p (0) / c.sr;
        const double leak = p (1) > 0.0f ? std::exp (-1.0 / (std::max (0.001f, p (1)) * c.sr)) : 1.0;
        for (int i = 0; i < c.n; ++i)
        {
            const float r = SG_IN (1, 0)[i];
            if (r > 0.0f && s[2] <= 0.0) s[0] = s[1] = 0.0;
            s[2] = r;
            s[0] = s[0] * leak + SG_IN (0, 0)[i] * gain;
            s[1] = s[1] * leak + SG_IN (0, 1)[i] * gain;
            SG_OUT (0, 0)[i] = (float) s[0]; SG_OUT (0, 1)[i] = (float) s[1];
        }
    }
};

struct DifferentiatorNode : VN<std::array<float, 2>>
{
    using VN::VN;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float g = p (0) * c.sr;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i) { const float x = SG_IN (0, ch)[i]; SG_OUT (0, ch)[i] = (x - s[(size_t) ch]) * g; s[(size_t) ch] = x; }
    }
};

//------------------------------------------------------------------------------
// edge / change / schmitt / compare: gate outputs
struct EdgeNode : VN<std::array<float, 2>>
{
    using VN::VN;
    bool change = false;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int mode = pi (0);
        const float thr = p (1), pulse = std::max (1.0f, p (2) * 0.001f * c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            const float x = SG_IN (0, 0)[i];
            bool hit;
            if (change) hit = mode == 0 ? std::abs (x - s[0]) > thr : mode == 1 ? x - s[0] > thr : s[0] - x > thr;
            else
            {
                const bool up = x > thr && s[0] <= thr, down = x <= thr && s[0] > thr;
                hit = mode == 0 ? up : mode == 1 ? down : (up || down);
            }
            if (! change || hit) s[0] = x;
            if (hit) s[1] = pulse;
            SG_OUT (0, 0)[i] = s[1] > 0.0f ? 1.0f : 0.0f;
            s[1] -= 1.0f;
        }
        copyToRight (out, 0, c.n);
    }
};
struct ChangeNode : EdgeNode { explicit ChangeNode (const NodeSpec& s) : EdgeNode (s) { change = true; } };

struct SchmittNode : VN<float>
{
    using VN::VN;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        float& g = st[c.voice];
        const float hi = std::max (p (0), p (1)), lo = std::min (p (0), p (1));
        for (int i = 0; i < c.n; ++i)
        {
            const float x = SG_IN (0, 0)[i];
            if (x >= hi) g = 1.0f; else if (x <= lo) g = 0.0f;
            SG_OUT (0, 0)[i] = g;
        }
        copyToRight (out, 0, c.n);
    }
};

struct CompareNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int mode = pi (0);
        const float tol = p (1);
        for (int i = 0; i < c.n; ++i)
        {
            const float a = SG_IN (0, 0)[i], b = SG_IN (1, 0)[i];
            bool r = false;
            switch (mode)
            {
                case 0: r = a > b; break;   case 1: r = a >= b; break;
                case 2: r = a < b; break;   case 3: r = a <= b; break;
                case 4: r = std::abs (a - b) <= tol; break;
                default: r = std::abs (a - b) > tol; break;
            }
            SG_OUT (0, 0)[i] = r ? 1.0f : 0.0f;
        }
        copyToRight (out, 0, c.n);
    }
};

//------------------------------------------------------------------------------
struct MathFnNode : Node
{
    using Node::Node;
    static float fn (int f, float x) noexcept
    {
        switch (f)
        {
            case 0:  return std::sqrt (std::max (0.0f, x));
            case 1:  return x * x;
            case 2:  return x * x * x;
            case 3:  return std::abs (x) < 1.0e-9f ? 0.0f : 1.0f / x;
            case 4:  return x > 0.0f ? std::log2 (x) : -64.0f;
            case 5:  return x > 0.0f ? std::log (x) : -64.0f;
            case 6:  return std::exp (std::min (x, 80.0f));
            case 7:  return x > 0.0f ? std::log10 (x) : -64.0f;
            case 8:  return std::round (x);
            case 9:  return std::floor (x);
            case 10: return std::ceil (x);
            case 11: return x > 0.0f ? 1.0f : x < 0.0f ? -1.0f : 0.0f;
            case 12: return std::tanh (x);
            case 13: return std::atan (x);
            case 14: return std::sin (x);
            case 15: return std::cos (x);
            case 16: return std::tan (std::clamp (x, -1.5707f, 1.5707f));
            // v16.13
            case 17: return std::asin (std::clamp (x, -1.0f, 1.0f));
            case 18: return std::acos (std::clamp (x, -1.0f, 1.0f));
            case 19: return std::sinh (std::clamp (x, -40.0f, 40.0f));
            case 20: return std::cosh (std::clamp (x, -40.0f, 40.0f));
            case 21: return x / (1.0f + std::abs (x));                                         // soft clip
            case 22: { const float t = std::clamp (x, -1.5f, 1.5f); return t - t * t * t * (4.0f / 27.0f); }   // cubic clip (smooth, +-1 at +-1.5)
            case 23: return std::sin (x * (float) kTwoPi);                                    // sin of cycles (phase 0..1)
            case 24: return std::cos (x * (float) kTwoPi);
            case 25: return x - std::floor (x);                                                // fraction
            case 26: return std::exp2 (std::min (x, 60.0f));
            case 27: { const float a = std::abs (x) * (float) kPi; return a < 1.0e-5f ? 1.0f : std::sin (a) / a; }   // sinc
            case 28: return std::expm1 (std::min (x, 80.0f));
            case 29: return x > -1.0f ? std::log1p (x) : -64.0f;
            case 30: return std::asinh (x);
            case 31: return x >= 1.0f ? std::acosh (x) : 0.0f;
            case 32: return std::atanh (std::clamp (x, -0.999999f, 0.999999f));
            case 33: return x / (1.0f + std::abs (x));                                          // softsign
            case 34: return std::erf (x);
            case 35: { const float t = std::clamp (x, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }                 // smoothstep
            case 36: { const float t = std::clamp (x, 0.0f, 1.0f); return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }   // smootherstep
            // v16.16
            case 37: return std::cbrt (x);
            case 38: { if (x == 0.0f) return 0.0f; const float a = std::abs (x); uint32_t u; std::memcpy (&u, &a, 4); u = u / 3u + 709921077u;      // fast cbrt: bit hack + 1 Newton step
                       float y; std::memcpy (&y, &u, 4); y = y - (y * y * y - a) / (3.0f * y * y); return std::copysign (y, x); }
            case 39: return x > 1.0e-30f ? 1.0f / std::sqrt (x) : 0.0f;                                   // rsqrt
            case 40: return std::trunc (x);
            case 41: return std::nearbyint (x);                                                          // round half to even (default FP mode)
            case 42: return x - std::floor (x);                                                          // fract
            case 43: return std::signbit (x) ? 1.0f : 0.0f;
            case 44: return std::isfinite (x) ? 1.0f : 0.0f;
            case 45: return std::isnan (x) ? 1.0f : 0.0f;
            case 46: return std::isinf (x) ? 1.0f : 0.0f;
            case 47: return std::nextafter (x, HUGE_VALF);                                               // next float up
            case 48: { const float t = x - 2.0f * std::floor (x * 0.5f); return t <= 1.0f ? t : 2.0f - t; }                // ping-pong 0..1..0
            case 49: { const float t = (x + 1.0f) - 4.0f * std::floor ((x + 1.0f) * 0.25f); return (t <= 2.0f ? t : 4.0f - t) - 1.0f; }   // mirror into -1..1
            case 50: return x * 0.5f + 0.5f;                                                             // bipolar -> unipolar
            case 51: return x * 2.0f - 1.0f;                                                             // unipolar -> bipolar
            case 52: return std::pow (10.0f, std::min (x, 400.0f) / 20.0f);                              // dB -> linear
            case 53: return std::abs (x) > 1.0e-10f ? 20.0f * std::log10 (std::abs (x)) : -200.0f;     // linear -> dB
            case 54: return 440.0f * std::exp2 ((std::min (x, 1000.0f) - 69.0f) / 12.0f);                // MIDI -> Hz
            case 55: return x > 1.0e-6f ? 69.0f + 12.0f * std::log2 (x / 440.0f) : -1000.0f;             // Hz -> MIDI
            case 56: return std::exp2 (std::min (x, 120000.0f) / 1200.0f);                               // cents -> ratio
            case 57: return x > 1.0e-12f ? 1200.0f * std::log2 (x) : -100000.0f;                         // ratio -> cents
            case 58: { float ip; (void) std::modf (x, &ip); return ip; }                                  // modf: integer part
            case 59: { float ip; return std::modf (x, &ip); }                                            // modf: fractional part (sign kept)
            case 60: { int e; return std::frexp (x, &e); }                                               // frexp mantissa
            case 61: { int e; (void) std::frexp (x, &e); return (float) e; }                              // frexp exponent
            default: return x;
        }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int f = pi (0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = fn (f, SG_IN (0, ch)[i]);
    }
};

struct WrapFoldNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int mode = pi (0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float lo = std::min (SG_IN (1, 0)[i], SG_IN (2, 0)[i]), hi = std::max (SG_IN (1, 0)[i], SG_IN (2, 0)[i]);
                const float r = std::max (1.0e-9f, hi - lo), x = SG_IN (0, ch)[i];
                float y;
                if (mode == 0) { const float t = (x - lo) / r; y = lo + (t - std::floor (t)) * r; }
                else if (mode == 1) { float t = std::fmod (x - lo, 2.0f * r); if (t < 0.0f) t += 2.0f * r; y = lo + (t <= r ? t : 2.0f * r - t); }
                else y = std::clamp (x, lo, hi);
                SG_OUT (0, ch)[i] = y;
            }
    }
};

struct PeakHoldNode : VN<std::array<float, 2>>
{
    using VN::VN;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float hold = p (0) * 0.001f * c.sr, dec = std::exp (-1.0f / (std::max (1.0f, p (1)) * 0.001f * c.sr));
        for (int i = 0; i < c.n; ++i)
        {
            const float x = std::max (std::abs (SG_IN (0, 0)[i]), std::abs (SG_IN (0, 1)[i]));
            if (x >= s[0]) { s[0] = x; s[1] = hold; }
            else if (s[1] > 0.0f) s[1] -= 1.0f;
            else s[0] *= dec;
            SG_OUT (0, 0)[i] = s[0];
        }
        copyToRight (out, 0, c.n);
    }
};

struct SRInfoNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const float v[3] = { c.sr, c.sr * 0.5f, 1.0f / c.sr };
        for (int o = 0; o < 3; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, v[o]);
    }
};

//------------------------------------------------------------------------------
// Biquad: matched to the analog curves (SGAnalogFilters.h), double precision, glides with Freq / Q / Gain
struct BiquadNode : Node
{
    using Node::Node;
    struct S { va::EqBand b; va::DriveStage drive; float last[4] { -1, -1, -1, -1 }; };
    S st[kMaxVoices] {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : st) s = S {}; }
    void noteOn (int v, const VoiceInfo&) override { st[v].b.init = false; st[v].last[0] = -1; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        static const va::EqType types[] = { va::EqType::LowPass, va::EqType::HighPass, va::EqType::BandPass, va::EqType::Notch,
                                            va::EqType::Peak, va::EqType::LowShelf, va::EqType::HighShelf, va::EqType::AllPass };
        auto& s = st[c.voice];
        const int type = std::clamp (pi (0), 0, 7);
        const va::DriveSet drive (p (4), c.sr);
        for (int i = 0; i < c.n; i += 16)
        {
            const int e = std::min (c.n, i + 16);
            const float now[4] = { clampf (SG_IN (1, 0)[e - 1], 10.0f, c.sr * 0.49f), clampf (SG_IN (2, 0)[e - 1], 0.05f, 200.0f), clampf (SG_IN (3, 0)[e - 1], -60.0f, 60.0f), (float) type };
            if (std::memcmp (now, s.last, sizeof (now)) != 0)
            {
                if (now[3] != s.last[3]) s.b.init = false;
                std::memcpy (s.last, now, sizeof (now));
                s.b.target (va::EqCoef::make (types[type], now[0], now[1], now[2], c.sr), e - i);
            }
            else s.b.hold();
            for (int j = i; j < e; ++j)
            {
                const va::D2 y = s.b.tick (drive.tick (s.drive, va::D2 (SG_IN (0, 0)[j], SG_IN (0, 1)[j])));
                SG_OUT (0, 0)[j] = (float) y.l(); SG_OUT (0, 1)[j] = (float) y.r();
            }
        }
    }
};
//------------------------------------------------------------------------------
// selection helpers for the growing banks: only connected inputs count
struct BankNode : Node
{
    using Node::Node;
    int first = 0;                                       // first input of the bank
    int connected (int* list) const noexcept
    {
        const uint64_t m = connectedIns.load (std::memory_order_relaxed);
        int n = 0;
        for (int i = first; i < (int) spec.ins.size() && i < 64; ++i) if ((m >> i) & 1u) list[n++] = i;
        return n;
    }
};

// Switch: one of N inputs to the output, with an equal-power crossfade on every change (no clicks)
struct GateSwitchState { float mix = 0.0f; bool ready = false; };

struct GateSwitchNode : Node
{
    using Node::Node;
    GateSwitchState st[kMaxVoices] {};
    void prepare (float rate) override { Node::prepare (rate); for (auto& state : st) state = {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& state = st[c.voice];
        const float fade = p (1);
        const float step = fade > 0.0f ? std::min (1.0f, 1000.0f / (fade * c.sr)) : 1.0f;
        for (int i = 0; i < c.n; ++i)
        {
            const float target = SG_IN (2, 0)[i] > 0.5f ? 1.0f : 0.0f;
            if (! state.ready) { state.mix = target; state.ready = true; }
            state.mix += clampf (target - state.mix, -step, step);
            for (int ch = 0; ch < 2; ++ch)
                SG_OUT (0, ch)[i] = lerpf (SG_IN (0, ch)[i], SG_IN (1, ch)[i], state.mix);
        }
    }
};

struct SwitchNode : BankNode
{
    explicit SwitchNode (const NodeSpec& s) : BankNode (s) { first = 2; }
    struct S { int cur = -1, prev = -1; float fade = 1.0f; float prevNext = 0; int step = 0; };
    S st[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        int list[64]; const int n = connected (list);
        if (n == 0) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
        const float fadeInc = 1.0f / std::max (1.0f, p (1) * 0.001f * c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            const float nx = SG_IN (1, 0)[i];
            if (nx > 0.0f && s.prevNext <= 0.0f) ++s.step;
            s.prevNext = nx;
            int k = (int) std::lround (SG_IN (0, 0)[i]) - 1 + s.step;
            k = ((k % n) + n) % n;
            const int want = list[k];
            if (want != s.cur)
            {
                if (s.cur < 0) { s.cur = want; s.fade = 1.0f; }
                else { s.prev = s.cur; s.cur = want; s.fade = 0.0f; }
            }
            if (s.fade < 1.0f) s.fade = std::min (1.0f, s.fade + fadeInc);
            const float a = std::sin (s.fade * kPi * 0.5f), b = std::cos (s.fade * kPi * 0.5f);
            for (int ch = 0; ch < 2; ++ch)
                SG_OUT (0, ch)[i] = SG_IN (s.cur, ch)[i] * a + (s.fade < 1.0f && s.prev >= 0 ? SG_IN (s.prev, ch)[i] * b : 0.0f);
        }
    }
};

// XFade: Position 0..1 moves across all connected inputs (equal power between neighbours)
struct XFadeNode : BankNode
{
    explicit XFadeNode (const NodeSpec& s) : BankNode (s) { first = 1; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        int list[64]; const int n = connected (list);
        if (n == 0) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
        const bool linear = pi (1) == 1;
        for (int i = 0; i < c.n; ++i)
        {
            const float pos = clampf (SG_IN (0, 0)[i], 0.0f, 1.0f) * (float) (n - 1);
            const int a = std::min (n - 1, (int) pos), b = std::min (n - 1, a + 1);
            const float t = pos - (float) a;
            const float ga = linear ? 1.0f - t : std::cos (t * kPi * 0.5f), gb = linear ? t : std::sin (t * kPi * 0.5f);
            for (int ch = 0; ch < 2; ++ch)
                SG_OUT (0, ch)[i] = SG_IN (list[a], ch)[i] * ga + (b != a ? SG_IN (list[b], ch)[i] * gb : 0.0f);
        }
    }
};

// Router: the input goes to one of 8 outputs (crossfaded)
struct RouterNode : Node
{
    using Node::Node;
    struct S { int cur = 0, prev = -1; float fade = 1.0f; };
    S st[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float fadeInc = 1.0f / std::max (1.0f, p (1) * 0.001f * c.sr);
        for (int o = 0; o < 8; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f);
        for (int i = 0; i < c.n; ++i)
        {
            const int want = std::clamp ((int) std::lround (SG_IN (1, 0)[i]) - 1, 0, 7);
            if (want != s.cur) { s.prev = s.cur; s.cur = want; s.fade = 0.0f; }
            if (s.fade < 1.0f) s.fade = std::min (1.0f, s.fade + fadeInc);
            const float a = std::sin (s.fade * kPi * 0.5f), b = std::cos (s.fade * kPi * 0.5f);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = SG_IN (0, ch)[i];
                SG_OUT (s.cur, ch)[i] = x * a;
                if (s.fade < 1.0f && s.prev >= 0) SG_OUT (s.prev, ch)[i] = x * b;
            }
        }
    }
};

//------------------------------------------------------------------------------
// Glide (v63): portamento with one knob that behaves like the keyboard glide of Phase Plant / Pigments / Avenger.
// Every new note slides from the pitch the previous note is at right now (also across voices in poly), not from
// whatever that voice played last. The slide is an offset that fades to zero, so vibrato / bend on the input pass
// through untouched. Mode: Always or Legato (only while another key is held); Type: constant time or constant rate
// (Glide = time per octave); Curve: Linear (classic) or Exponential (analog RC lag).
struct GlideNode : Node
{
    using Node::Node;
    struct S { double off = 0.0, pos = 1.0, durS = 0.0, last = 0.0; bool pending = false, started = false; };
    S st[kMaxVoices] {};
    std::atomic<float> newestPitch { 60.0f };
    std::atomic<bool> any { false };
    void noteOn (int v, const VoiceInfo& vi) override
    {
        auto& s = st[v];
        s.pending = true;
        legato[v] = vi.legatoNote;
    }
    bool legato[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float t = std::max (0.0f, p (0));
        const int mode = pi (1), type = pi (2), curve = pi (3);
        if (s.pending)
        {
            s.pending = false;
            const double x0 = SG_IN (0, 0)[0];
            const double from = any.load (std::memory_order_relaxed) ? (double) newestPitch.load (std::memory_order_relaxed) : x0;
            const bool slide = t > 0.0f && any.load (std::memory_order_relaxed) && (mode == 0 || legato[c.voice]) && std::abs (from - x0) > 1.0e-4;
            s.off = slide ? from - x0 : 0.0;
            s.pos = slide ? 0.0 : 1.0;
            s.durS = (type == 1 ? t * std::abs (from - x0) / 12.0 : t) * 0.001;
            s.started = true;
            any.store (true, std::memory_order_relaxed);
        }
        if (! s.started) { s.started = true; s.pos = 1.0; s.off = 0.0; any.store (true, std::memory_order_relaxed); }
        const double step = s.durS > 1.0e-5 ? 1.0 / (s.durS * c.sr) : 1.0;
        const double k = s.durS > 1.0e-5 ? 1.0 - std::exp (-4.6 / (s.durS * c.sr)) : 1.0;   // 99 % in Glide ms
        for (int i = 0; i < c.n; ++i)
        {
            const double x = SG_IN (0, 0)[i];
            double o = 0.0;
            if (s.pos < 1.0)
            {
                if (curve == 1) { s.pos = 1.0 - (1.0 - s.pos) * (1.0 - k); if (s.pos > 0.9999) s.pos = 1.0; }
                else s.pos = std::min (1.0, s.pos + step);
                o = s.off * (1.0 - s.pos);
            }
            s.last = x + o;
            SG_OUT (0, 0)[i] = (float) s.last;
        }
        if (c.vi != nullptr)
        {   // the newest sounding note is the source of the next slide
            if (c.vi->age >= newestAge.load (std::memory_order_relaxed))
            { newestAge.store (c.vi->age, std::memory_order_relaxed); newestPitch.store ((float) s.last, std::memory_order_relaxed); }
        }
        else newestPitch.store ((float) s.last, std::memory_order_relaxed);
        copyToRight (out, 0, c.n);
    }
    std::atomic<uint64_t> newestAge { 0 };
};
//------------------------------------------------------------------------------
// Arithmetic on two signals (+, -, multiply, divide, modulo, min, max)
//------------------------------------------------------------------------------
// v16.13: three inputs - lerp, multiply-add, clamp, select, sample & hold style picks
struct TriMathNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int o = pi (0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float a = SG_IN (0, ch)[i], b = SG_IN (1, ch)[i], t = SG_IN (2, ch)[i];
                float y;
                switch (o)
                {
                    case 0:  y = a + (b - a) * t; break;                                   // lerp
                    case 1:  y = std::fma (a, b, t); break;                                // fused multiply-add
                    case 2:  y = std::clamp (a, std::min (b, t), std::max (b, t)); break;  // clamp A to B..C
                    case 3:  y = t > 0.0f ? a : b; break;                                  // select
                    case 4:  y = a + (b - a) * (t * t * (3.0f - 2.0f * t)); break;         // smooth lerp
                    case 5:  { const float r = b - a; y = std::abs (r) < 1.0e-9f ? 0.0f : (t - a) / r; break; }   // inverse lerp: where C is between A and B
                    case 6:  { const float w = std::abs (b); y = std::abs (a) <= w ? 0.0f : a - std::copysign (w, a); break; }   // deadband (width B), continuous
                    case 7:  { const float th = std::abs (b), k = std::max (1.0e-6f, std::abs (t));                         // soft threshold: B, knee C
                               const float m = std::abs (a);
                               float g;
                               if (m <= th - k) g = 0.0f;
                               else if (m >= th + k) g = m - th;
                               else { const float u = m - th + k; g = u * u / (4.0f * k); }
                               y = std::copysign (g, a); break; }
                    case 8:  y = std::clamp (a, -std::abs (b), std::abs (t)); break;        // asymmetric clamp: -|B| .. +|C|
                    case 9:  y = std::hypot (a, b); break;                                  // complex abs |A + iB|
                    case 10: y = std::sqrt (a * a + b * b + t * t); break;                 // hypot3
                    case 11: { const float r = t - b; y = std::abs (r) < 1.0e-9f ? 0.0f : (a - b) / r; break; }   // normalize A from B..C -> 0..1
                    case 12: y = b + (t - b) * a; break;                                   // denormalize A (0..1) to B..C
                    default: y = a;
                }
                SG_OUT (0, ch)[i] = std::isfinite (y) ? y : 0.0f;
            }
    }
};

//------------------------------------------------------------------------------
// v16.16: remap In Lo..In Hi -> Out Lo..Out Hi (optional clamp, curve)
struct RemapNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const bool clampIt = pi (4) == 1;
        const float cv = p (5);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float il = SG_IN (1, 0)[i], ih = SG_IN (2, 0)[i], ol = SG_IN (3, 0)[i], oh = SG_IN (4, 0)[i];
                const float r = ih - il;
                float t = std::abs (r) < 1.0e-9f ? 0.0f : (SG_IN (0, ch)[i] - il) / r;
                if (clampIt) t = std::clamp (t, 0.0f, 1.0f);
                if (cv != 0.0f && t >= 0.0f && t <= 1.0f) t = std::pow (t, std::exp2 (-cv * 3.0f));
                SG_OUT (0, ch)[i] = ol + (oh - ol) * t;
            }
    }
};

//------------------------------------------------------------------------------
// v16.15: window functions over a phase 0..1
struct WindowNode : Node
{
    using Node::Node;
    static float bessel0 (float x) noexcept { float s = 1, t = 1; for (int k = 1; k < 20; ++k) { t *= (x * 0.5f / (float) k); s += t * t; } return s; }
    static float win (int type, float x, float a) noexcept
    {
        if (x < 0.0f || x > 1.0f) return 0.0f;
        const float tp = (float) kTwoPi;
        switch (type)
        {
            case 0:  return 0.5f - 0.5f * std::cos (tp * x);                                                   // Hann
            case 1:  return 0.54f - 0.46f * std::cos (tp * x);                                                 // Hamming
            case 2:  return 0.42f - 0.5f * std::cos (tp * x) + 0.08f * std::cos (2 * tp * x);                  // Blackman
            case 3:  return 0.35875f - 0.48829f * std::cos (tp * x) + 0.14128f * std::cos (2 * tp * x) - 0.01168f * std::cos (3 * tp * x);   // Blackman-Harris
            case 4:  return 1.0f - std::abs (2.0f * x - 1.0f);                                                 // Triangle
            case 5:  { const float r = std::clamp (a, 0.001f, 1.0f) * 0.5f; if (x < r) return 0.5f - 0.5f * std::cos ((float) kPi * x / r);
                       if (x > 1.0f - r) return 0.5f - 0.5f * std::cos ((float) kPi * (1.0f - x) / r); return 1.0f; }   // Tukey (Shape = taper)
            case 6:  { const float sg = 0.05f + 0.45f * std::clamp (a, 0.0f, 1.0f); const float d = (x - 0.5f) / sg; return std::exp (-0.5f * d * d); }   // Gaussian
            case 7:  { const float d = 2.0f * x - 1.0f; return 1.0f - d * d; }                                 // Welch
            case 8:  return std::sin ((float) kPi * x);                                                        // Sine
            case 9:  { const float b = 1.0f + 15.0f * std::clamp (a, 0.0f, 1.0f); const float d = 2.0f * x - 1.0f;
                       return bessel0 (b * std::sqrt (std::max (0.0f, 1.0f - d * d))) / bessel0 (b); }           // Kaiser (Shape = beta)
            case 10: return 1.0f;                                                                               // Rectangular
            default: return 0.0f;
        }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int t = pi (0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = win (t, SG_IN (0, ch)[i], SG_IN (1, 0)[i]);
    }
};

//------------------------------------------------------------------------------
// v16.15: polynomial (power series or Chebyshev series, 8 coefficients, Horner / Clenshaw)
struct PolyNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int mode = pi (0);
        float k[8]; for (int j = 0; j < 8; ++j) k[j] = p (2 + j);
        const float lim = std::max (0.01f, p (1));
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                float x = SG_IN (0, ch)[i];
                if (mode == 1) x = std::clamp (x, -1.0f, 1.0f);
                else x = std::clamp (x, -lim, lim);
                float y;
                if (mode == 0) { y = k[7]; for (int j = 6; j >= 0; --j) y = y * x + k[j]; }
                else { float b1 = 0, b2 = 0; for (int j = 7; j >= 1; --j) { const float b0 = 2.0f * x * b1 - b2 + k[j]; b2 = b1; b1 = b0; } y = x * b1 - b2 + k[0]; }
                SG_OUT (0, ch)[i] = std::isfinite (y) ? std::clamp (y, -1.0e6f, 1.0e6f) : 0.0f;
            }
    }
};

//------------------------------------------------------------------------------
// v16.15: complex numbers: (A re, A im) op (B re, B im) -> Re, Im, Abs, Arg
struct ComplexNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int o = pi (0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const std::complex<float> a (SG_IN (0, ch)[i], SG_IN (1, ch)[i]), b (SG_IN (2, ch)[i], SG_IN (3, ch)[i]);
                std::complex<float> z;
                switch (o)
                {
                    case 0:  z = a; break;
                    case 1:  z = a + b; break;
                    case 2:  z = a - b; break;
                    case 3:  z = a * b; break;
                    case 4:  z = std::norm (b) < 1.0e-18f ? std::complex<float>() : a / b; break;
                    case 5:  z = std::conj (a); break;
                    case 6:  z = std::exp (std::complex<float> (std::min (a.real(), 80.0f), a.imag())); break;
                    case 7:  z = std::abs (a) < 1.0e-30f ? std::complex<float> (-64.0f, 0.0f) : std::log (a); break;
                    case 8:  z = std::sqrt (a); break;
                    case 9:  z = std::polar (a.real(), a.imag()); break;                                    // from polar (mag, angle)
                    default: z = a;
                }
                if (! std::isfinite (z.real()) || ! std::isfinite (z.imag())) z = {};
                SG_OUT (0, ch)[i] = z.real(); SG_OUT (1, ch)[i] = z.imag();
                SG_OUT (2, ch)[i] = std::abs (z); SG_OUT (3, ch)[i] = std::arg (z);
            }
    }
};

//------------------------------------------------------------------------------
// v16.13: PolyBLEP correction for oscillators built from maths.
// Give it the naive wave and the phase (0..1) that drives it: at every phase wrap (and at the Edge position,
// e.g. a pulse width) it measures the jump in the wave and the change of slope and smooths them with
// polynomial band-limited steps / ramps. One sample of latency. Works with hard sync (the reset is a wrap).
struct BlepNode : Node
{
    using Node::Node;
    struct S { float y1 = 0, y2 = 0, ph1 = 0, dt = 0.01f, carry = 0; bool init = false; };
    std::array<S, 2> st[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const bool edge = pi (0) == 1;
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& s = st[c.voice][(size_t) ch];
            for (int i = 0; i < c.n; ++i)
            {
                const float x = SG_IN (0, ch)[i];
                const float p = SG_IN (1, ch)[i] - std::floor (SG_IN (1, ch)[i]);
                const float e = std::clamp (SG_IN (2, 0)[i], 0.0f, 1.0f);
                if (! s.init) { s.y1 = s.y2 = x; s.ph1 = p; s.init = true; }
                float inc = p - s.ph1;
                bool wrapped = inc < -0.5f || (inc < 0.0f);                         // wrap or a sync reset
                if (! wrapped && inc > 0.0f && inc < 0.5f) s.dt = inc;
                float t = -1.0f;                                                      // fraction of a sample since the event
                if (wrapped) t = std::clamp (p / std::max (s.dt, 1.0e-6f), 0.0f, 1.0f);
                else if (edge && s.ph1 < e && p >= e) t = std::clamp ((p - e) / std::max (s.dt, 1.0e-6f), 0.0f, 1.0f);
                float out0 = s.y1 + s.carry, carry = 0.0f;
                if (t >= 0.0f)
                {
                    const float slopeBefore = s.y1 - s.y2;
                    const float h = (x - s.y1) - slopeBefore;                          // the jump, slope removed
                    out0 += 0.5f * h * t * t;
                    carry = 0.5f * h * (2.0f * t - t * t - 1.0f);
                }
                SG_OUT (0, ch)[i] = out0;
                s.carry = carry;
                s.y2 = s.y1; s.y1 = x; s.ph1 = p;
            }
        }
    }
};

struct ArithNode : Node
{
    using Node::Node;
    static float op (int o, float a, float b) noexcept
    {
        switch (o)
        {
            case 0:  return a + b;
            case 1:  return a - b;
            case 2:  return a * b;
            case 3:  return std::abs (b) < 1.0e-9f ? 0.0f : a / b;
            case 4:  { if (std::abs (b) < 1.0e-9f) return 0.0f; const float m = std::fmod (a, b); return m < 0.0f ? m + std::abs (b) : m; }
            case 5:  return std::min (a, b);
            case 6:  return std::max (a, b);
            case 7:  { const float r = a < 0.0f && std::floor (b) != b ? 0.0f : std::pow (a, b); return std::isfinite (r) ? clampf (r, -1.0e9f, 1.0e9f) : 0.0f; }
            case 8:  return std::atan2 (a, b);
            case 9:  return std::hypot (a, b);
            case 10: return 0.5f * (a + b);
            case 11: return std::abs (a - b);
            case 12: return std::abs (b) < 1.0e-30f ? 0.0f : std::fmod (a, b);                     // C fmod (sign of A)
            case 13: return std::abs (b) < 1.0e-30f ? 0.0f : std::remainder (a, b);                // IEEE remainder
            case 14: return std::ldexp (a, (int) std::clamp (std::round (b), -126.0f, 127.0f));    // A x 2^B
            case 15: return std::nextafter (a, b);
            case 16: return std::copysign (a, b);
            default: return a;
        }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int o = pi (0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = op (o, SG_IN (0, ch)[i], SG_IN (1, ch)[i]);
    }
};

//------------------------------------------------------------------------------
// Memory: indexed array reads and writes. One table shared by all voices, saved with the patch.
struct MemoryNode : Node
{
    explicit MemoryNode (const NodeSpec& sp) : Node (sp) { table.assign (kMax, 0.0f); }
    static constexpr int kMax = 65536;
    std::vector<float> table;
    float prevW[kMaxVoices] {}, prevClr[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int size = std::clamp (pi (0), 2, kMax);
        const bool phase = pi (1) == 1, trig = pi (3) == 1;
        const int interp = pi (2);
        const int v = std::clamp (c.voice, 0, kMaxVoices - 1);
        auto toPos = [&] (float x) { return phase ? (double) (x - std::floor (x)) * size : (double) x; };
        for (int i = 0; i < c.n; ++i)
        {
            const float clr = SG_IN (4, 0)[i];
            if (clr > 0.0f && prevClr[v] <= 0.0f) std::fill (table.begin(), table.begin() + size, 0.0f);
            prevClr[v] = clr;
            const float w = SG_IN (1, 0)[i];
            if (trig ? (w > 0.0f && prevW[v] <= 0.0f) : w > 0.0f)
            {
                const long wi = (long) std::floor (toPos (SG_IN (2, 0)[i]));
                const long k = ((wi % size) + size) % size;
                table[(size_t) k] = SG_IN (0, 0)[i];
            }
            prevW[v] = w;
            double rp = toPos (SG_IN (3, 0)[i]);
            rp = std::fmod (rp, (double) size); if (rp < 0) rp += size;
            const int i0 = (int) rp; const float f = (float) (rp - i0);
            auto at = [&] (int k) { return table[(size_t) (((k % size) + size) % size)]; };
            float y;
            if (interp == 0) y = at (i0);
            else if (interp == 1) y = at (i0) + (at (i0 + 1) - at (i0)) * f;
            else
            {
                const float x0 = at (i0 - 1), x1 = at (i0), x2 = at (i0 + 1), x3 = at (i0 + 2);
                const float c1 = 0.5f * (x2 - x0), c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3, c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
                y = ((c3 * f + c2) * f + c1) * f + x1;
            }
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = y;
        }
    }
    void saveExtra (ExtraData& e) const override
    {
        const int size = std::clamp (pi (0), 2, kMax);
        bool any = false; for (int k = 0; k < size; ++k) any |= table[(size_t) k] != 0.0f;
        if (any) e.arrays["table"] = std::vector<float> (table.begin(), table.begin() + size);
    }
    void loadExtra (const ExtraData& e) override
    {
        if (auto it = e.arrays.find ("table"); it != e.arrays.end())
            std::copy (it->second.begin(), it->second.begin() + (long) std::min (it->second.size(), (size_t) kMax), table.begin());
    }
};

//------------------------------------------------------------------------------
// Timer: time since the last trigger, a 0..1 ramp over Length and a gate while it runs
struct TimerNode : VN<std::array<double, 3>>          // elapsed s, previous trigger, running
{
    using VN::VN;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[std::clamp (c.voice, 0, kMaxVoices - 1)];
        const double len = std::max (0.001, (double) p (0) * 0.001);
        const bool loop = pi (1) == 1;
        const double dt = 1.0 / c.sr;
        for (int i = 0; i < c.n; ++i)
        {
            const float t = SG_IN (0, 0)[i];
            if (t > 0.0f && s[1] <= 0.0) { s[0] = 0.0; s[2] = 1.0; }
            s[1] = t;
            double r = s[0] / len;
            if (loop) r -= std::floor (r);
            else if (r >= 1.0) { r = 1.0; s[2] = 0.0; }
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = (float) s[0];
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = (float) r;
            SG_OUT (2, 0)[i] = SG_OUT (2, 1)[i] = s[2] > 0.0 ? 1.0f : 0.0f;
            s[0] += dt;
        }
    }
};
} // namespace

//==============================================================================
void registerCore6Modules (Registry& r)
{
    { auto s = mk ("z_delay", "Unit Delay", Category::Util, "z^-1: delays by exactly one sample (stereo). Build your own filters and feedback structures.");
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; s.keepDC = true; reg<UnitDelayNode> (r, s); }
    { auto s = mk ("delay_line", "Delay Line", Category::FX, "Modulatable delay line (Hermite interpolation, up to 2 s) with feedback and mix - the Core delay: "
                                                           "comb filters, flangers, Karplus-Strong, chorus by modulating Time.");
      s.params = { prm ("Time", 0.02f, 2000, 10, "ms", 0.35f), prm ("Feedback", -0.99f, 0.99f, 0), prm ("Mix", 0, 1, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Time", SigType::Mod, 0) }; s.outs = { pout ("Out", SigType::Audio) }; reg<DelayLineNode> (r, s); }
    { auto s = mk ("integrator", "Integrator", Category::Math, "Accumulates the input over time (x Gain per second), optional leak, Reset input. "
                                                           "Ramps from a constant, phase from a frequency, smoothing.");
      s.params = { prm ("Gain", 0.01f, 1000, 1, "/s", 0.3f), prm ("Leak", 0, 10, 0, "s", 0.4f) };
      s.ins = { pin ("In", SigType::Mod), pin ("Reset", SigType::Gate) }; s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true; reg<IntegratorNode> (r, s); }
    { auto s = mk ("differentiator", "Differentiator", Category::Math, "Rate of change of the input (per second x Gain): slope detection, transient extraction.");
      s.params = { prm ("Gain", 0.0001f, 1, 0.001f, "", 0.3f) };
      s.ins = { pin ("In", SigType::Mod) }; s.outs = { pout ("Out", SigType::Mod) }; reg<DifferentiatorNode> (r, s); }
    { auto s = mk ("edge_detect", "Edge Detect", Category::Logic, "A trigger when the input crosses the threshold (rising, falling or both).");
      s.params = { choice ("Mode", { "Rising", "Falling", "Both" }), prm ("Threshold", -1, 1, 0), prm ("Pulse", 0.02f, 100, 1, "ms", 0.4f) };
      s.ins = { pin ("In", SigType::Mod) }; s.outs = { pout ("Trig", SigType::Gate) }; reg<EdgeNode> (r, s); }
    { auto s = mk ("change_detect", "Change Detect", Category::Logic, "A trigger whenever the input changes by more than Tolerance - any change, only up or only down.");
      s.params = { choice ("Direction", { "Any", "Up", "Down" }), prm ("Tolerance", 0, 1, 0.0001f, "", 0.3f), prm ("Pulse", 0.02f, 100, 1, "ms", 0.4f) };
      s.ins = { pin ("In", SigType::Mod) }; s.outs = { pout ("Trig", SigType::Gate) }; reg<ChangeNode> (r, s); }
    { auto s = mk ("schmitt", "Schmitt Trigger", Category::Logic, "Comparator with hysteresis: on above High, off below Low (no chatter on noisy signals).");
      s.params = { prm ("High", -1, 1, 0.5f), prm ("Low", -1, 1, 0.4f) };
      s.ins = { pin ("In", SigType::Mod) }; s.outs = { pout ("Gate", SigType::Gate) }; reg<SchmittNode> (r, s); }
    { auto s = mk ("compare", "Compare", Category::Logic, "A > B, >=, <, <=, = (within Tolerance) or not equal, as a gate.");
      s.params = { choice ("Mode", { "A > B", "A >= B", "A < B", "A <= B", "A = B", "A != B" }), prm ("Tolerance", 0, 1, 0.001f, "", 0.3f) };
      s.ins = { pin ("A", SigType::Mod), pin ("B", SigType::Mod) }; s.outs = { pout ("Out", SigType::Gate) }; reg<CompareNode> (r, s); }
    { auto s = mk ("math_fn", "Math Fn", Category::Math, "sqrt, x^2, x^3, 1/x, log2, ln, exp, log10, round, floor, ceil, sign, tanh, atan, sin, cos, tan, "
                                                     "asin, acos, sinh, cosh, soft / cubic clip, sin / cos of a phase (cycles), fraction, exp2, sinc, expm1, log1p, asinh, acosh, atanh, softsign, erf, "
                                                     "smoothstep, smootherstep, cbrt (+ fast), rsqrt, trunc, round even, fract, signbit, is finite / NaN / inf, nextafter, ping-pong, mirror, "
                                                     "bipolar / unipolar, dB / linear, MIDI / Hz, cents / ratio, modf, frexp (safe at the edges).");
      s.params = { choice ("Function", { "sqrt", "x^2", "x^3", "1/x", "log2", "ln", "exp", "log10", "round", "floor", "ceil", "sign", "tanh", "atan", "sin (rad)", "cos (rad)", "tan (rad)",
                                         "asin", "acos", "sinh", "cosh", "soft clip", "cubic clip", "sin (cycles)", "cos (cycles)", "fraction", "exp2", "sinc",
                                         "expm1", "log1p", "asinh", "acosh", "atanh", "softsign", "erf", "smoothstep", "smootherstep",
                                         "cbrt", "cbrt fast", "rsqrt", "trunc", "round even", "fract", "signbit", "is finite", "is NaN", "is inf", "nextafter (up)",
                                         "ping-pong 0..1", "mirror -1..1", "bipolar -> unipolar", "unipolar -> bipolar", "dB -> linear", "linear -> dB",
                                         "MIDI -> Hz", "Hz -> MIDI", "cents -> ratio", "ratio -> cents", "modf integer", "modf fraction", "frexp mantissa", "frexp exponent" }) };
      s.ins = { pin ("In", SigType::Mod) }; s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true; reg<MathFnNode> (r, s); }
    { auto s = mk ("wrap_fold", "Wrap / Fold", Category::Math, "Keeps a signal inside Low..High by wrapping around, folding back (mirror) or clipping.");
      s.params = { choice ("Mode", { "Wrap", "Fold", "Clip" }), prm ("Low", -10, 10, -1), prm ("High", -10, 10, 1) };
      s.ins = { pin ("In", SigType::Mod), pin ("Low", SigType::Mod, 1), pin ("High", SigType::Mod, 2) }; s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true; reg<WrapFoldNode> (r, s); }
    { auto s = mk ("peak_hold", "Peak Hold", Category::Envelope, "Peak level of the input, held for Hold ms, then falling with Decay (meters, ducking, dynamics).");
      s.params = { prm ("Hold", 0, 600000, 50, "ms", 4.0f), prm ("Decay", 1, 600000, 300, "ms", 4.0f) };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Peak", SigType::Mod) }; reg<PeakHoldNode> (r, s); }
    { auto s = mk ("sr_info", "Sample Rate", Category::Util, "The current sample rate, Nyquist frequency and sample period (for your own DSP maths).");
      s.outs = { pout ("Rate", SigType::Mod), pout ("Nyquist", SigType::Mod), pout ("1 / SR", SigType::Mod) }; s.keepDC = true; reg<SRInfoNode> (r, s); }
    { auto s = mk ("biquad", "Biquad", Category::Filter, "Double precision biquad matched to the analog curves up to the top octave: low / high / band pass, notch, peak, low / high shelf, all pass. Freq, Q and Gain modulatable.");
      s.params = { choice ("Type", { "Low Pass", "High Pass", "Band Pass", "Notch", "Peak", "Low Shelf", "High Shelf", "All Pass" }),
                   prm ("Freq", 20, 20000, 1000, "Hz", 0.3f), prm ("Q", 0.1f, 20, 0.707f, "", 0.4f), prm ("Gain", -24, 24, 0, "dB"), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Freq", SigType::Mod, 1), pin ("Q", SigType::Mod, 2), pin ("Gain", SigType::Mod, 3) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<BiquadNode> (r, s); }
    { auto s = mk ("router", "Router", Category::Mix, "Sends the input to one of 8 outputs (Select 1-8), with a short crossfade when it changes.");
      s.params = { prmInt ("Select", 1, 8, 1), prm ("Fade", 0, 200, 5, "ms", 0.5f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Select", SigType::Mod, 0) };
      for (int o = 1; o <= 8; ++o) s.outs.push_back (pout ("Out " + std::to_string (o), SigType::Audio));
      reg<RouterNode> (r, s); }
    { auto s = mk ("gate_switch", "Gate Switch", Category::Mix,
                   "Switches between two stereo signals. Gate low selects A, gate high selects B. With no gate cable, use Select. Fade prevents clicks.");
      s.params = { choice ("Select", { "A", "B" }), prm ("Fade", 0, 200, 3, "ms", 0.5f) };
      s.ins = { pin ("A", SigType::Audio), pin ("B", SigType::Audio), pin ("Gate", SigType::Gate, 0, InMode::Replace) };
      s.outs = { pout ("Out", SigType::Audio) }; s.keepDC = true; reg<GateSwitchNode> (r, s); }
    { auto s = mk ("switch", "Switch", Category::Mix, "Picks one of its inputs - connect as many as you like (a new input appears for every cable). "
                                                   "Select (1, 2, 3 ... over the connected inputs) or Next steps through them; every change crossfades.");
      s.params = { prmInt ("Select", 1, 62, 1), prm ("Fade", 0, 200, 5, "ms", 0.5f) };
      s.ins = { pin ("Select", SigType::Mod, 0), pin ("Next", SigType::Gate) };
      for (int k = 1; k <= 62; ++k) s.ins.push_back (pin ("In " + std::to_string (k), SigType::Audio));
      s.outs = { pout ("Out", SigType::Audio) }; s.growFrom = 2; s.keepDC = true; reg<SwitchNode> (r, s); }
    { auto s = mk ("xfade", "XFade", Category::Mix, "Crossfades across all connected inputs (as many as you like): Position 0 = the first, 1 = the last, "
                                                  "equal power or linear between neighbours.");
      s.params = { prm ("Position", 0, 1, 0), choice ("Curve", { "Equal Power", "Linear" }) };
      s.ins = { pin ("Position", SigType::Mod, 0) };
      for (int k = 1; k <= 63; ++k) s.ins.push_back (pin ("In " + std::to_string (k), SigType::Audio));
      s.outs = { pout ("Out", SigType::Audio) }; s.growFrom = 1; s.keepDC = true; reg<XFadeNode> (r, s); }
    { auto s = mk ("arith", "Arithmetic", Category::Math, "Two signals: A + B, A - B, A x B, A / B, A mod B, min, max, A ^ B, atan2, hypot, average, |A - B|, "
                                                      "fmod, remainder, ldexp, nextafter, copysign (safe at the edges).");
      s.params = { choice ("Op", { "A + B", "A - B", "A x B", "A / B", "A mod B", "min", "max", "A ^ B", "atan2", "hypot", "average", "|A - B|",
                                 "fmod", "remainder", "ldexp A x 2^B", "nextafter A to B", "copysign" }), prm ("A", -10, 10, 0), prm ("B", -10, 10, 1) };
      s.ins = { pin ("A", SigType::Mod, 1), pin ("B", SigType::Mod, 2) }; s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true; reg<ArithNode> (r, s); }
    { auto s = mk ("tri_math", "3-Input Math", Category::Math, "Three inputs: lerp, FMA (A x B + C), clamp, select (C > 0 ? A : B), smooth lerp, "
                                                              "inverse lerp, deadband, soft threshold, asymmetric clamp, complex abs, hypot3, normalize, denormalize.");
      s.params = { choice ("Op", { "Lerp A..B by C", "FMA: A x B + C", "Clamp A to B..C", "C > 0 ? A : B", "Smooth lerp", "Inverse lerp",
                                 "Deadband A (width B)", "Soft threshold A (thr B, knee C)", "Asymmetric clamp A to -B..+C", "Complex abs |A + iB|",
                                 "Hypot3 sqrt(A2+B2+C2)", "Normalize A from B..C", "Denormalize A to B..C" }),
                   prm ("A", -10, 10, 0), prm ("B", -10, 10, 1), prm ("C", -10, 10, 0.5f) };
      s.ins = { pin ("A", SigType::Mod, 1), pin ("B", SigType::Mod, 2), pin ("C", SigType::Mod, 3) }; s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true;
      reg<TriMathNode> (r, s); }
    { auto s = mk ("remap", "Remap", Category::Math, "Maps In Lo..In Hi to Out Lo..Out Hi (all modulatable), optional clamp and a curve. "
                                                     "Normalize = Out 0..1, Denormalize = In 0..1.");
      s.params = { prm ("In Lo", -100, 100, 0), prm ("In Hi", -100, 100, 1), prm ("Out Lo", -100, 100, -1), prm ("Out Hi", -100, 100, 1),
                   choice ("Clamp", { "Off", "On" }), prm ("Curve", -1, 1, 0) };
      s.ins = { pin ("In", SigType::Mod), pin ("In Lo", SigType::Mod, 0), pin ("In Hi", SigType::Mod, 1), pin ("Out Lo", SigType::Mod, 2), pin ("Out Hi", SigType::Mod, 3) };
      s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true; reg<RemapNode> (r, s); }
    { auto s = mk ("window_fn", "Window Function", Category::Math, "Window functions over a phase 0..1 (0 outside): Hann, Hamming, Blackman, Blackman-Harris, Triangle, "
                                                                "Tukey, Gaussian, Welch, Sine, Kaiser, Rectangular. Shape = Tukey taper / Gaussian width / Kaiser beta. Grain envelopes, FFT frames.");
      s.params = { choice ("Window", { "Hann", "Hamming", "Blackman", "Blackman-Harris", "Triangle", "Tukey", "Gaussian", "Welch", "Sine", "Kaiser", "Rectangular" }),
                   prm ("Shape", 0, 1, 0.5f) };
      s.ins = { pin ("Phase", SigType::Mod), pin ("Shape", SigType::Mod, 1) }; s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true; reg<WindowNode> (r, s); }
    { auto s = mk ("polynomial", "Polynomial", Category::Math, "c0 + c1 x + ... + c7 x^7 (power series, x limited to +-Range) or c0 T0 + ... + c7 T7 (Chebyshev series, x in -1..1: "
                                                                "c_k sets the level of harmonic k for a sine input). Polynomial approximations, waveshapers.");
      s.params = { choice ("Mode", { "Power series", "Chebyshev series" }), prm ("Range", 0.01f, 10, 1) };
      for (int j = 0; j < 8; ++j) s.params.push_back (prm ("c" + std::to_string (j), -4, 4, j == 1 ? 1.0f : 0.0f));
      s.ins = { pin ("In", SigType::Mod) }; s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true; reg<PolyNode> (r, s); }
    { auto s = mk ("complex_math", "Complex", Category::Math, "Complex numbers: A = (Re, Im), B = (Re, Im) -> A, A + B, A - B, A x B, A / B, conj A, exp A, log A, sqrt A, "
                                                               "from polar (A Re = magnitude, A Im = angle). Outputs Re, Im, Abs (complex abs) and Arg.");
      s.params = { choice ("Op", { "A", "A + B", "A - B", "A x B", "A / B", "conj A", "exp A", "log A", "sqrt A", "from polar" }) };
      s.ins = { pin ("A Re", SigType::Mod), pin ("A Im", SigType::Mod), pin ("B Re", SigType::Mod), pin ("B Im", SigType::Mod) };
      s.outs = { pout ("Re", SigType::Mod), pout ("Im", SigType::Mod), pout ("Abs", SigType::Mod), pout ("Arg", SigType::Mod) }; s.keepDC = true;
      reg<ComplexNode> (r, s); }
    { auto s = mk ("blep", "BLEP Correct", Category::Math, "Anti-aliasing for oscillators you build from maths: patch the naive wave into In and its phase (0..1) into Phase. "
                                                       "Every phase wrap (and hard-sync reset), plus the Edge position when on (pulse width), gets a PolyBLEP: "
                                                       "the jump is measured from the wave itself. One sample of latency.");
      s.params = { choice ("Edge", { "Off", "On" }), prm ("Edge Pos", 0, 1, 0.5f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Phase", SigType::Mod), pin ("Edge Pos", SigType::Mod, 1) }; s.outs = { pout ("Out", SigType::Audio) }; s.keepDC = true;
      reg<BlepNode> (r, s); }
    { auto s = mk ("memory", "Memory", Category::Util, "Array memory: Write stores In at Write Pos (while the gate is on, or once per trigger), "
                                                     "Read Pos reads it back (index or 0..1 phase, with interpolation). Shared by all voices, saved with the patch: "
                                                     "step memories, recorded gestures, custom wave tables.");
      s.params = { prmInt ("Size", 2, 65536, 64), choice ("Position", { "Index", "Phase 0..1" }), choice ("Interp", { "Off", "Linear", "Cubic" }, 1),
                   choice ("Write", { "While gate", "On trigger" }) };
      s.ins = { pin ("In", SigType::Mod), pin ("Write", SigType::Gate), pin ("Write Pos", SigType::Mod), pin ("Read Pos", SigType::Mod), pin ("Clear", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Mod) }; s.keepDC = true; s.forceGlobal = true; reg<MemoryNode> (r, s); }
    { auto s = mk ("timer", "Timer", Category::Logic, "Time since the last trigger (seconds), a 0..1 Ramp over Length (one-shot or looping) and a Gate while it runs.");
      s.params = { prm ("Length", 1, 60000, 1000, "ms", 0.3f), choice ("Mode", { "One-shot", "Loop" }) };
      s.ins = { pin ("Trig", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate) };
      s.outs = { pout ("Time", SigType::Mod), pout ("Ramp", SigType::Mod), pout ("Gate", SigType::Gate) }; s.keepDC = true; reg<TimerNode> (r, s); }
    { auto s = mk ("glide", "Glide", Category::Note, "Portamento with one knob, like the keyboard glide of Phase Plant, Pigments or Avenger: put it "
                                                   "between the note pitch and the oscillators. Every note slides from the pitch the last note is at right now "
                                                   "(also across voices in poly); bend and vibrato on the input pass straight through. Mode: Always or Legato "
                                                   "(only while another key is held). Type: constant time or constant rate (Glide = time per octave). "
                                                   "Curve: Linear (classic) or Exponential (analog lag). 0 ms = off.");
      s.params = { prm ("Glide", 0, 5000, 120, "ms", 0.35f), choice ("Mode", { "Always", "Legato" }, 0),
                   choice ("Type", { "Time", "Rate / oct" }, 0), choice ("Curve", { "Linear", "Exponential" }, 0) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) }; s.outs = { pout ("Pitch", SigType::Pitch) }; s.keepDC = true;
      reg<GlideNode> (r, s); }
}
} // namespace sg
