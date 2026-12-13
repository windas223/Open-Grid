// =============================================================================
//  Spectra Grid - I/O, note, math, logic and mixing modules
// =============================================================================
#include "SGNode.h"
#include "SGPolyADAA.h"

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

template <class S>
struct VNode : Node
{
    using Node::Node;
    S st[kMaxVoices] {};
};

//==============================================================================
// I/O
struct AudioInNode : Node
{
    using Node::Node;
    bool side = false;
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const float g = dbToGain (p (0));
        const bool sc = spec.id == "sidechain_in";
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* s = sc ? c.gi->sideIn[ch] : c.gi->audioIn[ch];
            for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = s[i] * g;
        }
    }
};

struct AudioOutNode : Node
{
    using Node::Node;
    void process (const Ctx&, const float* const*, float* const*) override {}
};

struct NoteInNode : VNode<int>
{
    using VNode::VNode;
    void noteOn (int v, const VoiceInfo&) override { st[v] = 1; }
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const auto& vi = *c.vi; const auto& g = *c.gi;
        const int n = c.n;
        const float inc = (vi.pitchEnd - vi.pitchStart) / (float) n;
        float pch = vi.pitchStart + inc;
        const float gate = vi.gate ? 1.0f : 0.0f;
        int& trig = st[c.voice];
        for (int i = 0; i < n; ++i, pch += inc)
        {
            SG_OUT (0, 0)[i] = pch;
            SG_OUT (1, 0)[i] = gate;
            SG_OUT (2, 0)[i] = vi.velocity;
            SG_OUT (3, 0)[i] = vi.pressure;
            SG_OUT (4, 0)[i] = vi.timbre;
            SG_OUT (5, 0)[i] = g.modWheel;
            SG_OUT (6, 0)[i] = g.pitchBend;
            SG_OUT (7, 0)[i] = vi.randomPerNote;
            SG_OUT (8, 0)[i] = (float) c.voice;
            SG_OUT (9, 0)[i] = 0.0f;
        }
        if (vi.retrig) SG_OUT (1, 0)[0] = 0.0f;
        if (trig) { SG_OUT (9, 0)[vi.retrig ? 1 : 0] = 1.0f; trig = 0; }
        for (int p = 0; p < 10; ++p) copyToRight (out, p, n);
    }
};

struct MacroNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const float v = c.gi->macros[std::clamp (pi (0), 0, kNumMacros - 1)];
        const float y = lerpf (p (1), p (2), v);
        for (int i = 0; i < c.n; ++i) SG_OUT (0, 0)[i] = y;
        copyToRight (out, 0, c.n);
    }
};

struct TransportNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const auto& g = *c.gi;
        const double ppqPerSample = g.bpm / 60.0 / (double) c.sr;
        for (int i = 0; i < c.n; ++i)
        {
            const double q = g.ppq + ppqPerSample * i;
            SG_OUT (0, 0)[i] = (float) g.bpm;
            SG_OUT (1, 0)[i] = (float) (q - std::floor (q));
            SG_OUT (2, 0)[i] = (float) (q / 4.0 - std::floor (q / 4.0));
            SG_OUT (3, 0)[i] = g.playing ? 1.0f : 0.0f;
        }
        for (int p = 0; p < 4; ++p) copyToRight (out, p, c.n);
    }
};

struct ScopeNode : Node
{
    using Node::Node;
    FloatRing ring { 1 << 14 };
    const FloatRing* displayRing() const override { return &ring; }
    void process (const Ctx& c, const float* const* in, float* const*) override
    {
        ring.write (SG_IN (0, 0), c.n);
        displayValue.store (SG_IN (0, 0)[c.n - 1], std::memory_order_relaxed);
    }
};

struct ReadoutNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const*) override
    {
        displayValue.store (SG_IN (0, 0)[c.n - 1], std::memory_order_relaxed);
    }
};

// Explicit feedback: outputs what it received during the previous block (+ optional extra delay)
struct FeedbackNode : VNode<std::array<float, 2 * kMaxBlock>>
{
    using VNode::VNode;
    struct D { DelayLine dl[2]; };
    VoiceSlots<D> lines;
    void prepare (float s) override
    {
        Node::prepare (s);
        lines.clear();
        reserveVoices (voiceReserve);
        for (auto& a : st) a.fill (0.0f);
    }
    void reserveVoices (int n) override
    {
        const float rate = sr;
        lines.ensure (n, [rate] (D& d, int) { for (auto& l : d.dl) l.resize ((int) (rate * 2.0f)); });
    }
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const float extraMs = p (0), g = p (1);
        auto& last = st[c.voice];
        auto* dp_ = lines.get (c.voice);
        if (dp_ == nullptr) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
        auto& d = *dp_;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                float x = last[(size_t) (ch * kMaxBlock + i)];
                if (extraMs > 0.01f)
                {
                    d.dl[ch].push (x);
                    x = d.dl[ch].readLinear (std::max (1.0f, extraMs * 0.001f * c.sr));
                }
                SG_OUT (0, ch)[i] = x * g;
            }
    }
    void postProcess (const Ctx& c, const float* const* in) override
    {
        auto& last = st[c.voice];
        for (int ch = 0; ch < 2; ++ch)
            std::memcpy (last.data() + ch * kMaxBlock, SG_IN (0, ch), sizeof (float) * (size_t) c.n);
    }
};

//==============================================================================
// Math
struct OpAdd { float operator() (float a, float b) const noexcept { return a + b; } };
struct OpSub { float operator() (float a, float b) const noexcept { return a - b; } };
struct OpMul { float operator() (float a, float b) const noexcept { return a * b; } };
struct OpDiv { float operator() (float a, float b) const noexcept { return std::abs (b) < 1e-9f ? 0.0f : a / b; } };
struct OpMin { float operator() (float a, float b) const noexcept { return std::min (a, b); } };
struct OpMax { float operator() (float a, float b) const noexcept { return std::max (a, b); } };
struct OpGt  { float operator() (float a, float b) const noexcept { return a > b ? 1.0f : 0.0f; } };
struct OpLt  { float operator() (float a, float b) const noexcept { return a < b ? 1.0f : 0.0f; } };
struct OpAnd { float operator() (float a, float b) const noexcept { return (a > 0.0f && b > 0.0f) ? 1.0f : 0.0f; } };
struct OpOr  { float operator() (float a, float b) const noexcept { return (a > 0.0f || b > 0.0f) ? 1.0f : 0.0f; } };
struct OpXor { float operator() (float a, float b) const noexcept { return ((a > 0.0f) != (b > 0.0f)) ? 1.0f : 0.0f; } };
struct OpPow { float operator() (float a, float b) const noexcept { return std::pow (std::abs (a), b) * (a < 0 ? -1.0f : 1.0f); } };
struct OpMod { float operator() (float a, float b) const noexcept { return std::abs (b) < 1e-9f ? 0.0f : a - b * std::floor (a / b); } };

template <class F>
struct BinNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        F f;
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* a = SG_IN (0, ch); const float* b = SG_IN (1, ch); float* o = SG_OUT (0, ch);
            for (int i = 0; i < c.n; ++i) o[i] = f (a[i], b[i]);
        }
    }
};

struct UAbs  { float operator() (float x, const Node&) const noexcept { return std::abs (x); } };
struct UNeg  { float operator() (float x, const Node&) const noexcept { return -x; } };
struct UInv  { float operator() (float x, const Node&) const noexcept { return 1.0f - x; } };
struct USin  { float operator() (float x, const Node&) const noexcept { return std::sin (x * kTwoPi); } };
struct UBi   { float operator() (float x, const Node&) const noexcept { return x * 2.0f - 1.0f; } };
struct UUni  { float operator() (float x, const Node&) const noexcept { return x * 0.5f + 0.5f; } };
struct UP2H  { float operator() (float x, const Node&) const noexcept { return pitchToFreq (x); } };
struct UH2P  { float operator() (float x, const Node&) const noexcept { return freqToPitch (x); } };
struct UNot  { float operator() (float x, const Node&) const noexcept { return x > 0.0f ? 0.0f : 1.0f; } };
struct UExp  { float operator() (float x, const Node&) const noexcept { return std::exp2 (clampf (x, -30.0f, 30.0f)); } };
struct UFrac { float operator() (float x, const Node&) const noexcept { return x - std::floor (x); } };

template <class F>
struct UnNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        F f;
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* a = SG_IN (0, ch); float* o = SG_OUT (0, ch);
            for (int i = 0; i < c.n; ++i) o[i] = f (a[i], *this);
        }
    }
};

struct ConstNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const float a = smoothStart (0), b = smoothEnd (0), inc = (b - a) / (float) c.n;
        float v = a;
        for (int i = 0; i < c.n; ++i) SG_OUT (0, 0)[i] = (v += inc);
        copyToRight (out, 0, c.n);
    }
};

struct MapNode : Node   // out = in * scale + offset, then clamp
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const float lo = p (2), hi = p (3);
        const bool doClamp = pi (4) != 0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                float y = SG_IN (0, ch)[i] * SG_IN (1, ch)[i] + SG_IN (2, ch)[i];
                if (doClamp) y = clampf (y, std::min (lo, hi), std::max (lo, hi));
                SG_OUT (0, ch)[i] = y;
            }
    }
};

struct RangeNode : Node  // maps 0..1 (or -1..1) to [min,max]
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const bool bip = pi (2) == 1;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                float t = SG_IN (0, ch)[i]; if (bip) t = t * 0.5f + 0.5f;
                SG_OUT (0, ch)[i] = lerpf (SG_IN (1, ch)[i], SG_IN (2, ch)[i], t);
            }
    }
};

struct ClampNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float lo = SG_IN (1, ch)[i], hi = SG_IN (2, ch)[i];
                SG_OUT (0, ch)[i] = clampf (SG_IN (0, ch)[i], std::min (lo, hi), std::max (lo, hi));
            }
    }
};

struct QuantizeNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float s = std::max (1.0e-6f, SG_IN (1, ch)[i]);
                SG_OUT (0, ch)[i] = std::round (SG_IN (0, ch)[i] / s) * s;
            }
    }
};

struct CurveNode : Node  // bipolar power curve on 0..1 input
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float x = SG_IN (0, ch)[i], k = clampf (SG_IN (1, ch)[i], -0.99f, 0.99f);
                const float e = k >= 0 ? 1.0f + k * 8.0f : 1.0f / (1.0f - k * 8.0f);
                SG_OUT (0, ch)[i] = std::pow (clampf (std::abs (x), 0.0f, 64.0f), e) * (x < 0 ? -1.0f : 1.0f);
            }
    }
};

struct TransposeNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const float add = p (0) * 12.0f + p (1) + p (2) * 0.01f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] + SG_IN (1, ch)[i] + add;
    }
};

struct ScaleQuantNode : Node  // pitch quantizer to a musical scale
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        static const uint16_t masks[] = { 0xFFF, 0xAB5, 0x5AD, 0x295, 0x4A9, 0x6AD, 0x5B5, 0x9AD, 0x6B5, 0x555 };
        const uint16_t m = masks[std::clamp (pi (0), 0, 9)];
        const int root = pi (1);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float x = SG_IN (0, ch)[i];
                int note = (int) std::lround (x);
                int best = note; int bestD = 99;
                for (int d = -6; d <= 6; ++d)
                {
                    const int cand = note + d;
                    const int deg = ((cand - root) % 12 + 12) % 12;
                    if ((m >> (11 - deg)) & 1)
                        if (std::abs (d) < bestD || (std::abs (d) == bestD && cand > best)) { bestD = std::abs (d); best = cand; }
                }
                SG_OUT (0, ch)[i] = (float) best;
            }
    }
};

//==============================================================================
// Logic
struct TriggerNode : VNode<std::array<float, 3>>   // rising-edge -> pulse
{
    using VNode::VNode;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];   // [prev, remaining]
        const float len = std::max (1.0f, p (0) * 0.001f * c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            const float x = SG_IN (0, 0)[i];
            if (x > 0.0f && s[0] <= 0.0f) s[1] = len;
            s[0] = x;
            SG_OUT (0, 0)[i] = s[1] > 0.0f ? 1.0f : 0.0f;
            s[1] -= 1.0f;
        }
        copyToRight (out, 0, c.n);
    }
};

struct LatchNode : VNode<std::array<float, 3>>  // sample & hold of input on trigger
{
    using VNode::VNode;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        for (int i = 0; i < c.n; ++i)
        {
            const float t = SG_IN (1, 0)[i];
            if (t > 0.0f && s[0] <= 0.0f) { s[1] = SG_IN (0, 0)[i]; s[2] = SG_IN (0, 1)[i]; }
            s[0] = t;
            SG_OUT (0, 0)[i] = s[1]; SG_OUT (0, 1)[i] = s[2];
        }
    }
};

struct ToggleNode : VNode<std::array<float, 2>>
{
    using VNode::VNode;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        for (int i = 0; i < c.n; ++i)
        {
            const float t = SG_IN (0, 0)[i];
            if (t > 0.0f && s[0] <= 0.0f) s[1] = 1.0f - s[1];
            if (SG_IN (1, 0)[i] > 0.0f) s[1] = 0.0f;
            s[0] = t;
            SG_OUT (0, 0)[i] = s[1];
        }
        copyToRight (out, 0, c.n);
    }
};

struct CounterNode : VNode<std::array<float, 3>>
{
    using VNode::VNode;
    void noteOn (int v, const VoiceInfo&) override { if (pi (2)) st[v][1] = 0; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];   // prevTrig, count, prevReset
        const int steps = std::max (1, pi (0));
        const bool norm = pi (1) != 0;
        for (int i = 0; i < c.n; ++i)
        {
            const float t = SG_IN (0, 0)[i], r = SG_IN (1, 0)[i];
            if (r > 0.0f && s[2] <= 0.0f) s[1] = 0;
            else if (t > 0.0f && s[0] <= 0.0f) s[1] = (float) (((int) s[1] + 1) % steps);
            s[0] = t; s[2] = r;
            SG_OUT (0, 0)[i] = norm ? s[1] / (float) std::max (1, steps - 1) : s[1];
            SG_OUT (1, 0)[i] = (s[1] == 0.0f && t > 0.0f) ? 1.0f : 0.0f;
        }
        copyToRight (out, 0, c.n); copyToRight (out, 1, c.n);
    }
};

static const float kSyncBeats[] = { 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f, 1.0f / 12.0f, 0.75f, 0.375f, 0.1875f, 0.0625f };
static const std::vector<std::string> kSyncNames = { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32", "1/4T", "1/8T", "1/16T", "1/4.", "1/8.", "1/16.", "1/64" };

struct ClockNode : Node   // tempo synced gate, free-running from host ppq
{
    using Node::Node;
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const float beats = kSyncBeats[std::clamp (pi (0), 0, 12)];
        const float gateLen = p (1), swing = p (2);
        const double ppqPerSample = c.gi->bpm / 60.0 / (double) c.sr;
        for (int i = 0; i < c.n; ++i)
        {
            const double q = c.gi->ppq + ppqPerSample * i;
            const double stepPos = q / beats;
            const long long step = (long long) std::floor (stepPos);
            double ph = stepPos - (double) step;
            if (step & 1) ph -= swing * 0.5;
            SG_OUT (0, 0)[i] = (ph >= 0.0 && ph < gateLen) ? 1.0f : 0.0f;
            SG_OUT (1, 0)[i] = (float) (stepPos - std::floor (stepPos));
        }
        copyToRight (out, 0, c.n); copyToRight (out, 1, c.n);
    }
};

struct ClockDivNode : VNode<std::array<int, 3>>
{
    using VNode::VNode;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];   // prev, count, state
        const int div = std::max (1, pi (0));
        for (int i = 0; i < c.n; ++i)
        {
            const int t = SG_IN (0, 0)[i] > 0.0f;
            if (t && ! s[0]) { if (s[1] % div == 0) s[2] = 1; s[1]++; }
            if (! t && s[0]) s[2] = 0;
            s[0] = t;
            SG_OUT (0, 0)[i] = (float) s[2];
        }
        copyToRight (out, 0, c.n);
    }
};

struct SelectNode : Node   // A/B switch by gate
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = SG_IN (2, 0)[i] > 0.0f ? SG_IN (1, ch)[i] : SG_IN (0, ch)[i];
    }
};

//==============================================================================
// Mix
struct Mixer4Node : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        float g[4], gs[4];
        for (int k = 0; k < 4; ++k) { g[k] = dbToGain (smoothStart (k)); gs[k] = (dbToGain (smoothEnd (k)) - g[k]) / (float) c.n; }
        const float m0 = dbToGain (smoothStart (4)), ms = (dbToGain (smoothEnd (4)) - m0) / (float) c.n;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                float y = 0;
                for (int k = 0; k < 4; ++k) y += SG_IN (k, ch)[i] * (g[k] + gs[k] * (float) i);
                SG_OUT (0, ch)[i] = y * (m0 + ms * (float) i);
            }
    }
};

struct BlendNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const bool eqp = pi (1) == 1;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float t = clampf (SG_IN (2, ch)[i], 0.0f, 1.0f);
                float ga = 1.0f - t, gb = t;
                if (eqp) { ga = std::cos (t * kPi * 0.5f); gb = std::sin (t * kPi * 0.5f); }
                SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * ga + SG_IN (1, ch)[i] * gb;
            }
    }
};

struct ModularCrossfadeNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const float mix = p (0), mode = p (1);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float x = clampf (mix + SG_IN (2, ch)[i], 0.0f, 1.0f);
                const int law = (int) clampf (mode + 2.0f * SG_IN (3, ch)[i] + 0.5f, 0.0f, 2.0f);
                float a = 1.0f - x, b = x;
                if (law == 0) { a = std::cos (x * kPi * 0.5f); b = std::sin (x * kPi * 0.5f); }
                else if (law == 2)
                {
                    const float sum = a * a + b * b;
                    a = a * a / sum;
                    b = b * b / sum;
                }
                SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * a + SG_IN (1, ch)[i] * b;
            }
    }
};

struct AudioGateNode : VNode<std::array<float, 2>>
{
    using VNode::VNode;
    void noteOn (int voice, const VoiceInfo&) override { st[(size_t) voice] = {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const float threshold = p (0), ms = p (1);
        const float decay = ms <= 0.001f ? 0.0f : std::exp (-1000.0f / (c.sr * ms));
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& envelope = st[(size_t) c.voice][(size_t) ch];
            for (int i = 0; i < c.n; ++i)
            {
                const float target = SG_IN (1, ch)[i] >= threshold ? 1.0f : 0.0f;
                envelope = target + decay * (envelope - target);
                SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * envelope;
            }
        }
    }
};

struct PitchUtilityNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const float offset = p (0) + p (1) * 0.01f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
                SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] + offset;
    }
};

struct PanNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int i = 0; i < c.n; ++i)
        {
            const float pn = clampf (SG_IN (1, 0)[i], -1.0f, 1.0f);
            const float a = (pn + 1.0f) * kPi * 0.25f;
            const float gl = std::cos (a) * 1.41421356f, gr = std::sin (a) * 1.41421356f;
            SG_OUT (0, 0)[i] = SG_IN (0, 0)[i] * gl;
            SG_OUT (0, 1)[i] = SG_IN (0, 1)[i] * gr;
        }
    }
};

struct GainNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const bool lin = pi (1) == 1;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
                SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * (lin ? SG_IN (1, ch)[i] : dbToGain (SG_IN (1, ch)[i]));
    }
};

struct VCANode : Node   // amplitude * modulation (0..1)
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * SG_IN (1, ch)[i];
    }
};

struct StereoSplitNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            std::memcpy (SG_OUT (0, ch), SG_IN (0, 0), sizeof (float) * (size_t) c.n);
            std::memcpy (SG_OUT (1, ch), SG_IN (0, 1), sizeof (float) * (size_t) c.n);
        }
    }
};

struct StereoMergeNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        std::memcpy (SG_OUT (0, 0), SG_IN (0, 0), sizeof (float) * (size_t) c.n);
        std::memcpy (SG_OUT (0, 1), SG_IN (1, 0), sizeof (float) * (size_t) c.n);
    }
};

struct MSEncodeNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int i = 0; i < c.n; ++i)
        {
            const float l = SG_IN (0, 0)[i], r = SG_IN (0, 1)[i];
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = (l + r) * 0.5f;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = (l - r) * 0.5f;
        }
    }
};

struct MSDecodeNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int i = 0; i < c.n; ++i)
        {
            const float m = SG_IN (0, 0)[i], s = SG_IN (1, 0)[i];
            SG_OUT (0, 0)[i] = m + s; SG_OUT (0, 1)[i] = m - s;
        }
    }
};

//==============================================================================
static NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{
    NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s;
}

void registerIOModules (Registry& r)
{
    {
        auto s = mk ("pitch_utility", "Pitch", Category::Note,
                     "Passes through the incoming pitch. With no cable, follows the played note, including glide. Semi and Fine offset the output.");
        s.params = { prmInt ("Semi", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct") };
        s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Replace, DefSrc::NotePitch) };
        s.outs = { pout ("Pitch", SigType::Pitch) };
        reg<PitchUtilityNode> (r, s);
    }
    {
        auto s = mk ("audio_gate", "Gate", Category::IO,
                     "Opens the audio path when the gate reaches Threshold. Smoothing controls both opening and closing, or set it to zero for a hard gate.");
        s.params = { prm ("Threshold", 0, 5, 1, "V"), prm ("Smoothing", 0, 20, 1, "ms") };
        s.ins = { pin ("In", SigType::Audio), pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate) };
        s.outs = { pout ("Out", SigType::Audio) };
        reg<AudioGateNode> (r, s);
    }
    {
        auto s = mk ("modular_crossfade", "Modular Crossfade", Category::Mix,
                     "Stereo A/B crossfade with Equal Power, Linear and Logarithmic curves. MixMod offsets Mix. MixModeMod changes the curve.");
        s.params = { prm ("Mix", 0, 1, 0.5f, "", 0.1f), choice ("MixMode", { "Equal Power", "Linear", "Logarithmic" }) };
        s.ins = { pin ("A", SigType::Audio), pin ("B", SigType::Audio), pin ("MixMod", SigType::Mod), pin ("MixModeMod", SigType::Mod) };
        s.outs = { pout ("Out", SigType::Audio) };
        reg<ModularCrossfadeNode> (r, s);
    }
    {
        auto s = mk ("audio_in", "Audio In", Category::IO, "Host audio input (stereo). Use for effect patches.");
        s.outs = { pout ("Out", SigType::Audio) }; s.params = { prm ("Gain", -60, 12, 0, "dB") }; s.forceGlobal = true;
        reg<AudioInNode> (r, s);
        s.id = "sidechain_in"; s.name = "Sidechain In"; s.help = "Host sidechain bus input.";
        reg<AudioInNode> (r, s);
    }
    {
        auto s = mk ("audio_out", "Audio Out", Category::IO, "Final stereo output. Per-voice signals are summed.");
        s.ins = { pin ("In", SigType::Audio) }; s.params = { prm ("Gain", -60, 12, 0, "dB") };
        s.forceGlobal = true; s.isSink = true; s.isAudioOut = true;
        reg<AudioOutNode> (r, s);
    }
    {
        auto s = mk ("note_in", "Note In", Category::Note, "Per-voice note data: pitch, gate, velocity, expression.");
        s.outs = { pout ("Pitch", SigType::Pitch), pout ("Gate", SigType::Gate), pout ("Velocity", SigType::Mod),
                   pout ("Pressure", SigType::Mod), pout ("Timbre", SigType::Mod), pout ("ModWheel", SigType::Mod),
                   pout ("Bend", SigType::Mod), pout ("Random", SigType::Mod), pout ("Voice#", SigType::Mod), pout ("Trigger", SigType::Gate) };
        reg<NoteInNode> (r, s);
    }
    {
        auto s = mk ("macro", "Macro Control", Category::IO, "Reads one of the 1024 host-automatable macros (tip: right-click any knob > Map to macro is quicker).");
        std::vector<std::string> names; for (int i = 1; i <= kNumMacros; ++i) names.push_back ("M" + std::to_string (i));
        s.params = { choice ("Macro", names), prm ("Min", -10, 10, 0), prm ("Max", -10, 10, 1) };
        s.outs = { pout ("Value", SigType::Mod) };
        reg<MacroNode> (r, s);
    }
    {
        auto s = mk ("transport", "Transport", Category::IO, "Host tempo and song position.");
        s.outs = { pout ("BPM", SigType::Mod), pout ("Beat", SigType::Phase), pout ("Bar", SigType::Phase), pout ("Playing", SigType::Gate) };
        reg<TransportNode> (r, s);
    }
    {
        auto s = mk ("scope", "Scope", Category::Util, "Oscilloscope display (voices summed).");
        s.ins = { pin ("In", SigType::Audio) }; s.isSink = true; s.forceGlobal = true; s.editor = "scope";
        reg<ScopeNode> (r, s);
    }
    {
        auto s = mk ("readout", "Value", Category::Util, "Shows the current value of a signal.");
        s.ins = { pin ("In", SigType::Mod) }; s.isSink = true; s.editor = "readout";
        reg<ReadoutNode> (r, s);
    }
    {
        auto s = mk ("feedback", "Feedback", Category::Util,
                     "Explicit feedback point: breaks cycles with one internal block of delay (+ optional extra delay).");
        s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) };
        s.params = { prm ("Extra Delay", 0, 2000, 0, "ms", 0.35f), prm ("Gain", -1.5f, 1.5f, 1.0f, "x") };
        s.breaksCycle = true;
        reg<FeedbackNode> (r, s);
    }
}

namespace
{
struct PolyADAANode final : VNode<std::array<polyadaa::State, 2>>
{
    using VNode::VNode;
    const polyadaa::Kernel kernel;

    float latencySamples() const override { return static_cast<float> (polyadaa::latency); }

    void prepare (float sampleRate) override
    {
        Node::prepare (sampleRate);
        for (auto& voice : st) voice = {};
    }

    void noteOn (int voice, const VoiceInfo&) override { st[voice] = {}; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const auto quality = static_cast<polyadaa::Quality> (pi (3));
        const auto mode = static_cast<polyadaa::Mode> (pi (4));
        const double d = smoothStart (0), s = smoothStart (1), m = smoothStart (2);
        const double invN = 1.0 / std::max (1, c.n);
        const double dd = (smoothEnd (0) - d) * invN;
        const double ds = (smoothEnd (1) - s) * invN;
        const double dm = (smoothEnd (2) - m) * invN;
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& state = st[c.voice][ch];
            for (int i = 0; i < c.n; ++i)
            {
                const double driveDb = polyadaa::bounded (d + i * dd + SG_IN (1, ch)[i], -24.0, 36.0);
                SG_OUT (0, ch)[i] = static_cast<float> (state.process (kernel, SG_IN (0, ch)[i],
                    std::exp2 (driveDb / 6.020599913279624), s + i * ds + SG_IN (2, ch)[i],
                    m + i * dm + SG_IN (3, ch)[i], mode, quality));
            }
        }
    }
};
}

namespace
{
struct MorphMatrix4D final : Node
{
    using Node::Node;

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int channel = 0; channel < 2; ++channel)
            for (int i = 0; i < c.n; ++i)
            {
                std::array<float, 16> cell;
                for (int v = 0; v < 16; ++v) cell[v] = SG_IN (v, channel)[i];
                for (int axis = 0, count = 8; axis < 4; ++axis, count /= 2)
                {
                    const float value = SG_IN (16 + axis, channel)[i];
                    const float t = std::isfinite (value) ? std::clamp (value, 0.0f, 1.0f) : 0.0f;
                    for (int j = 0; j < count; ++j) cell[j] = std::lerp (cell[j * 2], cell[j * 2 + 1], t);
                }
                SG_OUT (0, channel)[i] = cell[0];
            }
    }
};
}

void registerMathModules (Registry& r)
{
    {
        auto spec = mk ("morph_matrix_4d", "4D Morph Matrix", Category::Mix,
                        "True four-axis multilinear interpolation across 16 stereo corners. Corner digits are W Z Y X. Each axis accepts audio-rate modulation.");
        for (int corner = 0; corner < 16; ++corner)
        {
            std::string label = "In ";
            for (int bit = 3; bit >= 0; --bit) label += (corner & (1 << bit)) ? '1' : '0';
            spec.ins.push_back (pin (label, SigType::Audio));
        }
        for (const auto* name : { "X", "Y", "Z", "W" })
        {
            const int index = static_cast<int> (spec.params.size());
            spec.params.push_back (prm (name, 0, 1, 0));
            spec.ins.push_back (pin (name, SigType::Mod, index));
        }
        spec.outs = { pout ("Out", SigType::Audio) };
        reg<MorphMatrix4D> (r, spec);
    }
    {
        auto s = mk ("polyadaa", "PolyADAA", Category::Math,
                     "Experimental polynomial antialiasing with quadratic or cubic reconstruction. Two samples of delay.");
        s.editor = "polyadaa";
        s.params = { prm ("Drive", -24, 36, 0, "dB"), prm ("Shape", 0, 1, 0.25f), prm ("Mix", 0, 1, 1),
                     choice ("Quality", { "Quadratic Box", "Cubic Box", "Cubic Triangle" }, 1),
                     choice ("Mode", { "Soft Clip", "Saturation", "Wavefold", "Polynomial" }) };
        s.ins = { pin ("In", SigType::Audio), pin ("Drive Mod", SigType::Mod), pin ("Shape Mod", SigType::Mod),
                  pin ("Mix Mod", SigType::Mod) };
        s.outs = { pout ("Out", SigType::Audio) };
        reg<PolyADAANode> (r, s);
    }
    auto bin = [&r] (auto tag, std::string id, std::string name, Category cat, float bDef, std::string help)
    {
        using T = decltype (tag);
        auto s = mk (std::move (id), std::move (name), cat, std::move (help));
        s.ins = { pin ("A", SigType::Mod), pin ("B", SigType::Mod, 0) };
        s.params = { prm ("B", -100, 100, bDef) };
        s.outs = { pout ("Out", SigType::Mod) };
        reg<BinNode<T>> (r, s);
    };
    bin (OpAdd {}, "add", "Add", Category::Math, 0, "A + B");
    bin (OpSub {}, "sub", "Subtract", Category::Math, 0, "A - B");
    bin (OpMul {}, "mul", "Multiply", Category::Math, 1, "A x B (ring modulation for audio)");
    bin (OpDiv {}, "div", "Divide", Category::Math, 1, "A / B");
    bin (OpMin {}, "min", "Min", Category::Math, 0, "min(A, B)");
    bin (OpMax {}, "max", "Max", Category::Math, 0, "max(A, B)");
    bin (OpPow {}, "pow", "Power", Category::Math, 2, "sign(A)|A|^B");
    bin (OpMod {}, "mod", "Modulo", Category::Math, 1, "A mod B");
    bin (OpGt {},  "cmp_gt", "Greater", Category::Logic, 0, "Gate high while A > B");
    bin (OpLt {},  "cmp_lt", "Less", Category::Logic, 0, "Gate high while A < B");
    bin (OpAnd {}, "and", "AND", Category::Logic, 1, "Logical AND of gates");
    bin (OpOr {},  "or", "OR", Category::Logic, 0, "Logical OR of gates");
    bin (OpXor {}, "xor", "XOR", Category::Logic, 0, "Logical XOR of gates");

    auto un = [&r] (auto tag, std::string id, std::string name, Category cat, std::string help, SigType ot = SigType::Mod)
    {
        using T = decltype (tag);
        auto s = mk (std::move (id), std::move (name), cat, std::move (help));
        s.ins = { pin ("In", SigType::Mod) }; s.outs = { pout ("Out", ot) };
        reg<UnNode<T>> (r, s);
    };
    un (UAbs {}, "abs", "Abs", Category::Math, "|x|");
    un (UNeg {}, "negate", "Negate", Category::Math, "-x");
    un (UInv {}, "invert", "Invert", Category::Math, "1 - x");
    un (USin {}, "sine_fn", "Sine Fn", Category::Math, "sin(2 pi x): phase to sine");
    un (UBi {},  "to_bipolar", "Uni>Bi", Category::Math, "0..1 -> -1..1");
    un (UUni {}, "to_unipolar", "Bi>Uni", Category::Math, "-1..1 -> 0..1");
    un (UP2H {}, "pitch_to_hz", "Pitch>Hz", Category::Math, "MIDI pitch to frequency");
    un (UH2P {}, "hz_to_pitch", "Hz>Pitch", Category::Math, "Frequency to MIDI pitch", SigType::Pitch);
    un (UExp {}, "exp2", "Exp2", Category::Math, "2^x");
    un (UFrac {}, "frac", "Fraction", Category::Math, "x - floor(x) (wraps phase)", SigType::Phase);
    un (UNot {}, "not", "NOT", Category::Logic, "Inverts a gate", SigType::Gate);

    { auto s = mk ("constant", "Constant", Category::Math, "Constant value (smoothed).");
      s.params = { prm ("Value", -100, 100, 1) }; s.outs = { pout ("Out", SigType::Mod) }; reg<ConstNode> (r, s); }
    { auto s = mk ("map", "Scale/Offset", Category::Math, "in x scale + offset, optional clamp.");
      s.params = { prm ("Scale", -100, 100, 1), prm ("Offset", -100, 100, 0), prm ("Min", -100, 100, -1), prm ("Max", -100, 100, 1), choice ("Clamp", { "Off", "On" }) };
      s.ins = { pin ("In", SigType::Mod), pin ("Scale", SigType::Mod, 0), pin ("Offset", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Mod) }; reg<MapNode> (r, s); }
    { auto s = mk ("range", "Range", Category::Math, "Maps 0..1 (or -1..1) into [Min, Max].");
      s.params = { prm ("Min", -100, 100, 0), prm ("Max", -100, 100, 1), choice ("Input", { "Unipolar", "Bipolar" }) };
      s.ins = { pin ("In", SigType::Mod), pin ("Min", SigType::Mod, 0), pin ("Max", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Mod) }; reg<RangeNode> (r, s); }
    { auto s = mk ("clamp", "Clamp", Category::Math, "Limits a signal to [Min, Max].");
      s.params = { prm ("Min", -100, 100, -1), prm ("Max", -100, 100, 1) };
      s.ins = { pin ("In", SigType::Mod), pin ("Min", SigType::Mod, 0), pin ("Max", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Mod) }; reg<ClampNode> (r, s); }
    { auto s = mk ("quantize", "Quantize", Category::Math, "Rounds to multiples of Step.");
      s.params = { prm ("Step", 0.001f, 12, 1, "", 0.4f) };
      s.ins = { pin ("In", SigType::Mod), pin ("Step", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Mod) }; reg<QuantizeNode> (r, s); }
    { auto s = mk ("curve", "Curve", Category::Math, "Exponential / logarithmic bend.");
      s.params = { prm ("Curve", -0.99f, 0.99f, 0.5f) };
      s.ins = { pin ("In", SigType::Mod), pin ("Curve", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Mod) }; reg<CurveNode> (r, s); }
    { auto s = mk ("transpose", "Transpose", Category::Note, "Shifts pitch by octave / semitone / cents.");
      s.params = { prmInt ("Octave", -5, 5, 0), prmInt ("Semi", -24, 24, 0, "st"), prm ("Cents", -100, 100, 0, "ct") };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Offset", SigType::Pitch) };
      s.outs = { pout ("Pitch", SigType::Pitch) }; reg<TransposeNode> (r, s); }
    { auto s = mk ("scale_quant", "Scale Quantize", Category::Note, "Snaps pitch to a scale.");
      s.params = { choice ("Scale", { "Chromatic", "Major", "Minor", "Pent. Maj", "Pent. Min", "Dorian", "Mixolydian", "Harm. Minor", "Lydian", "Whole Tone" }, 1),
                   choice ("Root", { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) };
      s.outs = { pout ("Pitch", SigType::Pitch) }; reg<ScaleQuantNode> (r, s); }

    // logic
    { auto s = mk ("trigger", "Trigger", Category::Logic, "Rising edge -> short pulse.");
      s.params = { prm ("Length", 0.02f, 100, 1, "ms", 0.4f) };
      s.ins = { pin ("Gate", SigType::Gate) }; s.outs = { pout ("Trig", SigType::Gate) }; reg<TriggerNode> (r, s); }
    { auto s = mk ("latch", "Sample&Hold", Category::Logic, "Samples the input on each trigger.");
      s.ins = { pin ("In", SigType::Mod), pin ("Trig", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate) };
      s.outs = { pout ("Out", SigType::Mod) }; reg<LatchNode> (r, s); }
    { auto s = mk ("toggle", "Toggle", Category::Logic, "Flip-flop: each trigger toggles the output.");
      s.ins = { pin ("Trig", SigType::Gate), pin ("Reset", SigType::Gate) }; s.outs = { pout ("Out", SigType::Gate) }; reg<ToggleNode> (r, s); }
    { auto s = mk ("counter", "Counter", Category::Logic, "Counts triggers modulo Steps.");
      s.params = { prmInt ("Steps", 1, 64, 8), choice ("Output", { "Integer", "Normalized" }, 1), choice ("Note Reset", { "Off", "On" }, 1) };
      s.ins = { pin ("Trig", SigType::Gate), pin ("Reset", SigType::Gate) };
      s.outs = { pout ("Value", SigType::Mod), pout ("Wrap", SigType::Gate) }; reg<CounterNode> (r, s); }
    { auto s = mk ("clock", "Clock", Category::Logic, "Tempo-synced gate and step phase.");
      s.params = { choice ("Rate", kSyncNames, 4), prm ("Gate Len", 0.01f, 0.99f, 0.5f), prm ("Swing", 0, 0.75f, 0) };
      s.outs = { pout ("Gate", SigType::Gate), pout ("Phase", SigType::Phase) }; reg<ClockNode> (r, s); }
    { auto s = mk ("clock_div", "Clock Divide", Category::Logic, "Passes every Nth trigger.");
      s.params = { prmInt ("Divide", 1, 64, 2) };
      s.ins = { pin ("Clock", SigType::Gate) }; s.outs = { pout ("Out", SigType::Gate) }; reg<ClockDivNode> (r, s); }
    { auto s = mk ("select", "Select", Category::Logic, "Outputs A, or B while Sel gate is high.");
      s.ins = { pin ("A", SigType::Audio), pin ("B", SigType::Audio), pin ("Sel", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<SelectNode> (r, s); }

    // mix
    { auto s = mk ("mixer4", "Mixer", Category::Mix, "4-channel mixer.");
      s.params = { prm ("Level 1", -60, 12, 0, "dB"), prm ("Level 2", -60, 12, 0, "dB"), prm ("Level 3", -60, 12, 0, "dB"),
                   prm ("Level 4", -60, 12, 0, "dB"), prm ("Master", -60, 12, 0, "dB") };
      s.ins = { pin ("In 1", SigType::Audio), pin ("In 2", SigType::Audio), pin ("In 3", SigType::Audio), pin ("In 4", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<Mixer4Node> (r, s); }
    { auto s = mk ("blend", "Blend", Category::Mix, "Crossfade between A and B.");
      s.params = { prm ("Mix", 0, 1, 0.5f), choice ("Law", { "Linear", "Equal Power" }, 1) };
      s.ins = { pin ("A", SigType::Audio), pin ("B", SigType::Audio), pin ("Mix", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<BlendNode> (r, s); }
    { auto s = mk ("pan", "Pan", Category::Mix, "Equal-power stereo panner.");
      s.params = { prm ("Pan", -1, 1, 0) };
      s.ins = { pin ("In", SigType::Audio), pin ("Pan", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<PanNode> (r, s); }
    { auto s = mk ("gain", "Gain", Category::Mix, "Gain in dB (or linear).");
      s.params = { prm ("Gain", -60, 24, 0, "dB"), choice ("Units", { "dB", "Linear" }) };
      s.ins = { pin ("In", SigType::Audio), pin ("Gain", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<GainNode> (r, s); }
    { auto s = mk ("vca", "VCA", Category::Mix, "Multiplies audio by a 0..1 envelope.");
      s.params = { prm ("Level", 0, 1, 0) };
      s.ins = { pin ("In", SigType::Audio), pin ("Level", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<VCANode> (r, s); }
    { auto s = mk ("stereo_split", "Stereo Split", Category::Mix, "Splits a stereo signal into L and R.");
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("L", SigType::Audio), pout ("R", SigType::Audio) }; reg<StereoSplitNode> (r, s); }
    { auto s = mk ("stereo_merge", "Stereo Merge", Category::Mix, "Builds a stereo signal from L and R.");
      s.ins = { pin ("L", SigType::Audio), pin ("R", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; reg<StereoMergeNode> (r, s); }
    { auto s = mk ("ms_encode", "M/S Encode", Category::Mix, "Stereo to Mid/Side.");
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Mid", SigType::Audio), pout ("Side", SigType::Audio) }; reg<MSEncodeNode> (r, s); }
    { auto s = mk ("ms_decode", "M/S Decode", Category::Mix, "Mid/Side to stereo.");
      s.ins = { pin ("Mid", SigType::Audio), pin ("Side", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; reg<MSDecodeNode> (r, s); }
}

} // namespace sg
