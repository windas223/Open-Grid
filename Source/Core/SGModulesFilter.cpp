// =============================================================================
//  Spectra Grid - filters (SVF, transistor ladder, comb, formant, EQ, lab and character filters)
//  V29.35: rewritten on the shared circuit models in SGAnalogFilters.h
// =============================================================================
#include "SGNode.h"
#include "SGCurve.h"
#include "SGAnalogFilters.h"
#include "SGFilterLab.h"
#include "SGUltimateFilters.h"

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

static NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

using va::D2;

static inline bool isConst (const float* b, int n) noexcept { return n < 2 || std::memcmp (b, b + 1, sizeof (float) * (size_t) (n - 1)) == 0; }
static inline float cutoffHz (float pitch) noexcept { return clampf (pitchToFreq (pitch), 1.0f, 200000.0f); }
// helper: FM slot state for a block
struct FMBlock
{
    bool on = false; float amt = 0; int mode = 1; const float* sig = nullptr;
    // audio-rate FM of a frequency (through-zero folds to |f|)
    float apply (float hz, int i) const noexcept { return on ? std::abs (fmFreq (hz, sig[i], amt, mode)) : hz; }
};
static inline FMBlock fmBlock (const FMSlot& fm, const Node& n, const float* const* in) noexcept
{
    FMBlock b;
    if (! fm.active()) return b;
    b.amt = n.p (fm.amt); b.mode = fm.mode >= 0 ? n.pi (fm.mode) : 1;
    b.on = b.amt != 0.0f; b.sig = in[fm.port * 2];
    return b;
}
static void addFilterFM (NodeSpec& s) { addFMPort (s); s.params.back().defV = 1.0f; s.params[s.params.size() - 2].maxV = 6.0f; }

static inline D2 readIn (const float* const* in, int port, int i) noexcept { return D2 (in[port * 2][i], in[port * 2 + 1][i]); }
static inline void writeOut (float* const* out, int port, int i, D2 y) noexcept { out[port * 2][i] = (float) y.l(); out[port * 2 + 1][i] = (float) y.r(); }
static inline int findParam (const NodeSpec& sp, const char* name) noexcept
{ for (int i = 0; i < (int) sp.params.size(); ++i) if (sp.params[(size_t) i].name == name) return i; return -1; }
static constexpr int kOsFactor[] = { 1, 2, 8 };

//==============================================================================
// State-variable filter. Analog: two OTA integrators with diode-limited resonance, solved implicitly. Clean: linear.
struct SVFNode : Node
{
    explicit SVFNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); pChar = findParam (sp, "Character"); pQual = findParam (sp, "Quality"); }
    FMSlot fm; int pChar = -1, pQual = -1;
    struct S { va::Oversampler os; va::OtaSvf a[2]; va::Svf l[2]; va::DriveStage drive; va::DriveGlide glide; };
    S st[kMaxVoices] {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : st) s = S {}; }

    template <class Stage>
    static inline D2 shape (int mode, D2 x, D2 g, D2 k, Stage&& stage) noexcept
    {
        const D2 two (2.0);
        // the second section of the 24 dB modes keeps a lower Q: one resonance peak, not two on top of each other
        const D2 k2 = va::vmax (k, D2 (1.0));
        D2 lp, bp, hp;
        stage (0, x, g, k, lp, bp, hp);
        switch (mode)
        {
            case 0: return lp;
            case 1: return bp * k;
            case 2: return hp;
            case 3: return lp + hp;
            case 4: return lp - hp;
            case 5: return lp + hp - k * bp;
            case 6: { D2 b, h; const D2 in = lp; stage (1, in, g, k2, lp, b, h); return lp; }
            case 7: { D2 l, b; const D2 in = hp; stage (1, in, g, k2, l, b, hp); return hp; }
            default:{ D2 l, h; const D2 in = bp * k; stage (1, in, g, k, l, bp, h); return bp * k; }
        }
    }
    // params: 0 cutoff 1 res 2 mode 3 keytrack 4 drive
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int mode = pi (2), osf = kOsFactor[std::clamp (pQual >= 0 ? pi (pQual) : 1, 0, 2)];
        const bool analog = pChar < 0 || pi (pChar) == 0;
        const float kt = p (3);
        s.glide.block ({ dbToGain (p (4)), 0.5 }, c.n);
        const va::DriveSet linear (p (4), c.sr);
        const bool cst = isConst (SG_IN (1, 0), c.n) && isConst (SG_IN (2, 0), c.n) && isConst (SG_IN (3, 0), c.n);
        const auto fb = fmBlock (fm, *this, in);
        const double rate = (double) c.sr * osf;
        D2 g, k;
        for (int i = 0; i < c.n; ++i)
        {
            if (i == 0 || ! cst || fb.on)
            {
                const float hz = fb.apply (cutoffHz (SG_IN (1, 0)[i] + (SG_IN (3, 0)[i] - 60.0f) * kt), i);
                g = analog ? va::warp (D2 (std::min (hz, 24000.0f)), rate, 0.4) : va::warp (D2 (std::min (hz, c.sr * 0.46f)), rate);
                k = va::svfDamping (D2 (clampf (SG_IN (2, 0)[i], 0.0f, 1.0f)));
            }
            const D2 x = readIn (in, 0, i);
            const va::CircuitDrive circuit = s.glide.next();
            D2 y;
            if (analog)
                y = circuit.out (s.os.run (osf, x, [&] (D2 v)
                {
                    return shape (mode, circuit.in (v), g, k, [&] (int n, D2 a, D2 gg, D2 kk, D2& lp, D2& bp, D2& hp)
                    { auto& f = s.a[n]; f.tick (a, gg, kk, 0.8, 0.0); lp = f.lp; bp = f.bp; hp = f.hp; });
                }));
            else
                y = s.os.run (osf, linear.tick (s.drive, x), [&] (D2 v)
                {
                    return shape (mode, v, g, k, [&] (int n, D2 a, D2 gg, D2 kk, D2& lp, D2& bp, D2& hp)
                    { auto& f = s.l[n]; f.tick (a, gg, kk); lp = f.lp; bp = f.bp; hp = f.hp; });
                });
            writeOut (out, 0, i, y);
        }
        if (! std::isfinite (SG_OUT (0, 0)[c.n - 1]) || ! std::isfinite (SG_OUT (0, 1)[c.n - 1])) s = S {};
    }
};

//==============================================================================
// Transistor ladder: every differential pair has its own tanh
struct LadderNode : Node
{
    explicit LadderNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); }
    FMSlot fm;
    struct S { va::Oversampler os; va::Ladder f; va::FeedbackGuard guard; va::DriveGlide glide; };
    S st[kMaxVoices] {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : st) s = S {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int osf = kOsFactor[std::clamp (numParams() > 6 ? pi (6) : 1, 0, 2)];
        const double rate = (double) c.sr * osf;
        const int mode = pi (2);
        const float kt = p (3);
        s.glide.block ({ dbToGain (p (4)), 0.6 }, c.n);
        const double comp = pi (5) == 1 ? 0.45 : 0.0;
        const bool cst = isConst (SG_IN (1, 0), c.n) && isConst (SG_IN (2, 0), c.n) && isConst (SG_IN (3, 0), c.n);
        const auto fb = fmBlock (fm, *this, in);
        D2 g, target;
        for (int i = 0; i < c.n; ++i)
        {
            if (i == 0 || ! cst || fb.on)
            {
                const float hz = fb.apply (cutoffHz (SG_IN (1, 0)[i] + (SG_IN (3, 0)[i] - 60.0f) * kt), i);
                g = va::warp (D2 (std::min (hz, 24000.0f)), rate, 0.4);
                target = va::ladderFeedback (D2 (clampf (SG_IN (2, 0)[i], 0.0f, 1.0f)));
            }
            const D2 k = s.guard.run (target, 2.88, c.sr), two (2.0), four (4.0);
            const va::CircuitDrive circuit = s.glide.next();
            const D2 x = readIn (in, 0, i), lift = D2 (1.0) + k * D2 (comp);
            writeOut (out, 0, i, circuit.out (s.os.run (osf, x, [&] (D2 v)
            {
                auto& f = s.f; f.tick (circuit.in (v) * lift, g, k);
                const D2* y = f.y;
                switch (mode)
                {
                    case 0: return y[3];
                    case 1: return y[1];
                    case 2: return (y[1] - two * y[2] + y[3]) * four;
                    case 3: return (y[0] - y[1]) * two;
                    case 4: return f.u - four * (y[0] + y[2]) + D2 (6.0) * y[1] + y[3];
                    default: return f.u - two * y[0] + y[1];
                }
            })));
        }
        if (! std::isfinite (SG_OUT (0, 0)[c.n - 1]) || ! std::isfinite (SG_OUT (0, 1)[c.n - 1])) s = S {};
    }
};

//==============================================================================
// Comb filter (tuned to pitch). The loop runs at twice the rate: the saturation in it does not alias and the delay
// interpolation keeps its highs. The delay of the damping filter is taken off the line, so Damping does not detune it.
struct CombNode : Node
{
    explicit CombNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); }
    FMSlot fm;
    struct S { std::vector<float> buf[2]; int mask = 0, w = 0; D2 lp; va::Oversampler os; va::DriveStage drive; };
    VoiceSlots<S> st;
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override
    {
        const int need = (int) (sr / 5.0f) + 16; int size = 64; while (size < need) size <<= 1;
        st.ensure (n, [size] (S& s, int) { for (auto& b : s.buf) b.assign ((size_t) size, 0.0f); s.mask = size - 1; });
    }
    // six-point Lagrange interpolation, flat to about 0.35 of the (doubled) rate. d >= 3
    static inline double read (const S& s, int ch, int i, const double* h) noexcept
    {
        const float* b = s.buf[ch].data(); double y = 0;
        for (int j = 0; j < 6; ++j) y += h[j] * (double) b[(s.w - (i - 2 + j)) & s.mask];
        return y;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
        auto& s = *sp;
        const float damp = p (2), mix = p (3);
        const va::DriveSet drive (p (5), c.sr);
        const auto fm_ = fmBlock (fm, *this, in);
        const bool neg = pi (4) == 1;
        const double rate = 2.0 * c.sr, pole = std::sqrt ((double) damp * 0.9);          // the same damping as at the normal rate
        float last = -1.0f; int whole = 3; double h[6] {};
        for (int i = 0; i < c.n; ++i)
        {
            const float f = clampf (fm_.apply (pitchToFreq (SG_IN (1, 0)[i] + p (0)), i), 10.5f, c.sr * 0.3f);
            if (f != last)
            {
                last = f;
                const double w = 2.0 * kPiD * f / rate, lag = std::atan2 (pole * std::sin (w), 1.0 - pole * std::cos (w)) / w;
                const double d = std::max (3.0, rate / f - lag);
                whole = (int) d; const double t = d - whole;
                static const double den[6] = { -120, 24, -12, 12, -24, 120 };
                for (int j = 0; j < 6; ++j) { double v = 1; for (int m = 0; m < 6; ++m) if (m != j) v *= t + 2 - m; h[j] = v / den[j]; }
            }
            const float fb = clampf (SG_IN (2, 0)[i], -0.995f, 0.995f) * (neg ? -1.0f : 1.0f);
            const D2 driven = drive.tick (s.drive, readIn (in, 0, i));
            const D2 y = s.os.x2 (driven, [&] (D2 v)
            {
                const D2 del (read (s, 0, whole, h), read (s, 1, whole, h));
                s.lp = del + (s.lp - del) * D2 (pole);
                const D2 o = v + s.lp * D2 (fb), q = va::vtanh (o * D2 (0.4)) * D2 (2.5);
                s.buf[0][(size_t) s.w] = (float) q.l(); s.buf[1][(size_t) s.w] = (float) q.r();
                s.w = (s.w + 1) & s.mask;
                return o;
            });
            writeOut (out, 0, i, driven * D2 (1.0 - mix) + y * D2 (mix * (1.0 - std::abs (fb) * 0.5)));
        }
    }
};

//==============================================================================
// Formant filter: five parallel vocal-tract resonances with their own bandwidths and levels, vowel morph
struct FormantNode : Node
{
    explicit FormantNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); }
    FMSlot fm;
    static constexpr int kF = 5;
    struct S { va::Svf f[kF]; va::SvfCoef c[kF]; D2 gain[kF], step[kF]; va::DriveStage drive; bool init = false; };
    S st[kMaxVoices] {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : st) s = S {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        // A E I O U: centre (Hz), bandwidth (Hz), level (dB)
        static const float freq[5][kF] = { { 800, 1150, 2900, 3900, 4950 }, { 400, 1600, 2700, 3300, 4950 }, { 350, 2300, 3000, 3900, 4950 }, { 450, 800, 2830, 3500, 4950 }, { 325, 700, 2530, 3500, 4950 } };
        static const float band[5][kF] = { { 80, 90, 120, 130, 140 }, { 60, 80, 120, 150, 200 }, { 50, 100, 120, 150, 200 }, { 70, 80, 100, 130, 135 }, { 50, 60, 170, 180, 200 } };
        static const float level[5][kF] = { { 0, -4, -14, -22, -32 }, { 0, -10, -16, -22, -34 }, { 0, -13, -18, -24, -34 }, { 0, -8, -20, -24, -36 }, { 0, -11, -22, -28, -38 } };
        auto& s = st[c.voice];
        const float mix = p (3);
        const double widen = std::exp2 (6.0 * (0.8 - p (2)));                // Resonance 0.8 = the bandwidths of a voice
        const double makeup = 2.4 + 2.0 * p (2);
        const va::DriveSet drive (p (4), c.sr);
        const auto fb = fmBlock (fm, *this, in);
        const bool cst = isConst (SG_IN (1, 0), c.n) && isConst (SG_IN (2, 0), c.n);
        for (int i = 0; i < c.n; ++i)
        {
            if ((i & 7) == 0 ? (i == 0 || ! cst || fb.on) : fb.on)
            {
                const float v = clampf (SG_IN (1, 0)[i], 0.0f, 4.0f);
                const int a = std::min ((int) v, 3); const float t = v - (float) a;
                const float shift = fb.apply (std::exp2 (SG_IN (2, 0)[i] / 12.0f), i);
                for (int j = 0; j < kF; ++j)
                {
                    const double f = freq[a][j] * std::pow ((double) freq[a + 1][j] / freq[a][j], (double) t);
                    const double q = std::max (0.5, f / ((band[a][j] + (band[a + 1][j] - band[a][j]) * t) * widen));
                    const double hz = f * shift;
                    s.c[j].set (va::warp (D2 (std::max (hz, 20.0)), c.sr), D2 (1.0 / q));
                    const double g = hz > c.sr * 0.45 ? 0.0 : std::pow (10.0, (level[a][j] + (level[a + 1][j] - level[a][j]) * t) / 20.0) * makeup * (j & 1 ? -1.0 : 1.0);
                    if (! s.init) s.gain[j] = D2 (g);
                    s.step[j] = (D2 (g) - s.gain[j]) * D2 (1.0 / 64.0);
                }
                s.init = true;
            }
            const D2 dry = readIn (in, 0, i), x = drive.tick (s.drive, dry);
            D2 y;
            // neighbouring formants in opposite phase: no holes between them
            for (int j = 0; j < kF; ++j) { s.f[j].tick (x, s.c[j]); s.gain[j] += s.step[j]; y += s.f[j].bp * s.c[j].k * s.gain[j]; }
            writeOut (out, 0, i, dry * D2 (1.0 - mix) + y * D2 (mix));
        }
        for (auto& d : s.step) d = D2 (0.0);
    }
};

//==============================================================================
struct AllpassNode : Node   // cascade of 2nd-order allpasses
{
    explicit AllpassNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); }
    FMSlot fm;
    struct S { va::Svf f[8]; va::DriveStage drive; };
    S st[kMaxVoices] {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : st) s = S {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int stages = std::clamp (pi (1), 1, 8);
        const D2 k (2.0 - 1.95 * p (2));
        const va::DriveSet drive (p (3), c.sr);
        const auto fb = fmBlock (fm, *this, in);
        const bool cst = isConst (SG_IN (1, 0), c.n) && ! fb.on;
        va::SvfCoef q;
        for (int i = 0; i < c.n; ++i)
        {
            if (i == 0 || ! cst) q.set (va::warp (D2 (fb.apply (cutoffHz (SG_IN (1, 0)[i]), i)), c.sr), k);
            D2 x = drive.tick (s.drive, readIn (in, 0, i));
            for (int j = 0; j < stages; ++j) { s.f[j].tick (x, q); x = x - (k + k) * s.f[j].bp; }
            writeOut (out, 0, i, x);
        }
    }
};

struct OnePoleNode : Node
{
    explicit OnePoleNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); }
    FMSlot fm;
    struct S { va::OnePole f; va::DriveStage drive; };
    S st[kMaxVoices] {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : st) s = S {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const bool hp = pi (1) == 1;
        const va::DriveSet drive (p (2), c.sr);
        const auto fb = fmBlock (fm, *this, in);
        const bool cst = isConst (SG_IN (1, 0), c.n) && ! fb.on;
        D2 G;
        for (int i = 0; i < c.n; ++i)
        {
            if (i == 0 || ! cst) { const D2 g = va::warp (D2 (fb.apply (cutoffHz (SG_IN (1, 0)[i]), i)), c.sr); G = g / (D2 (1.0) + g); }
            const D2 x = drive.tick (s.drive, readIn (in, 0, i)), lp = s.f.lp (x, G);
            writeOut (out, 0, i, hp ? x - lp : lp);
        }
    }
};

struct DCBlockNode : Node
{
    using Node::Node;
    struct S { va::OnePole f; va::DriveStage drive; };
    S st[kMaxVoices] {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : st) s = S {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const double g = std::tan (kPiD * 10.0 / c.sr); const D2 G (g / (1.0 + g));
        const va::DriveSet drive (p (0), c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            const D2 x = drive.tick (s.drive, readIn (in, 0, i));
            writeOut (out, 0, i, x - s.f.lp (x, G));
        }
    }
};

//==============================================================================
// EQ band matched to the analog curve (no cramping towards the top octave)
struct EQBandNode : Node
{
    explicit EQBandNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); }
    FMSlot fm;
    struct S { va::EqBand b; va::DriveStage drive; float last[4] { -1, -1, -1, -1 }; };
    S st[kMaxVoices] {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : st) s = S {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const auto fb = fmBlock (fm, *this, in);
        const va::DriveSet drive (p (4), c.sr);
        const int stride = fb.on ? 4 : 16;
        for (int i = 0; i < c.n; i += stride)
        {
            const int e = std::min (c.n, i + stride);
            const float now[4] = { clampf (fb.apply (SG_IN (1, 0)[e - 1], e - 1), 1.0f, c.sr * 0.49f), p (2), SG_IN (2, 0)[e - 1], (float) pi (0) };
            if (std::memcmp (now, s.last, sizeof (now)) != 0)
            {
                if (now[3] != s.last[3]) s.b.init = false;                   // another curve: no glide through unrelated shapes
                std::memcpy (s.last, now, sizeof (now));
                s.b.target (va::EqCoef::make ((va::EqType) std::clamp (pi (0), 0, 6), now[0], now[1], now[2], c.sr), e - i);
            }
            else s.b.hold();
            for (int j = i; j < e; ++j) writeOut (out, 0, j, s.b.tick (drive.tick (s.drive, readIn (in, 0, j))));
        }
    }
};

//==============================================================================
namespace
{
inline D2 pitchIn (const float* const* in, int i) noexcept { return va::pitchToHz (va::vclamp (readIn (in, 1, i), D2 (-36.0), D2 (136.0))); }

template<filterlab::Model model>
struct LabFilterNode final : Node
{
    using Node::Node;
    std::array<filterlab::Stereo, kMaxVoices> state {};
    void prepare (float sampleRate) override { Node::prepare (sampleRate); for (auto& s : state) s = {}; }
    void noteOn (int voice, const VoiceInfo&) override { state[(size_t) voice] = {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = state[(size_t) c.voice];
        for (int i = 0; i < c.n; ++i)
            writeOut (out, 0, i, s.template process<model> (readIn (in, 0, i), pitchIn (in, i), readIn (in, 2, i), readIn (in, 3, i), c.sr));
    }
};

template<filterlab::Model model>
void addLabFilter (Registry& r, const char* id, const char* name, const char* help,
                   const char* shape = "Response", const char* resonance = "Resonance")
{
    auto s = mk (id, name, Category::Filter, help);
    s.editor = "filter_lab";
    s.params = { prm ("Cutoff", -36, 136, 84, "pitchHz"), prm (resonance, 0, 1, 0.2f),
                 prm (shape, 0, 1, 0) };
    s.ins = { pin ("In", SigType::Audio), pin ("Cutoff", SigType::Pitch, 0),
              pin (resonance, SigType::Mod, 1), pin (shape, SigType::Mod, 2) };
    s.outs = { pout ("Out", SigType::Audio) };
    reg<LabFilterNode<model>> (r, s);
}
}

// The forty character filters. Circuit models take the Drive as level into the circuit, the others through the
// oversampled drive stage.
template <ultimate::Model M> struct UltimateNode final : Node
{
    using Node::Node;
    using Mo = ultimate::Model;
    static constexpr bool kCircuit = M == Mo::diode || M == Mo::ota || M == Mo::transistor || M == Mo::cmos || M == Mo::diodeLadder || M == Mo::otaCascade
                                  || M == Mo::dualSection || M == Mo::sallen || M == Mo::tube || M == Mo::bridged || M == Mo::thermalRC;
    struct S { ultimate::Voice<M> v; va::DriveStage drive; va::DriveGlide glide; double wet = 0; };
    VoiceSlots<S> st;
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }
    void noteOn (int voice, const VoiceInfo&) override { if (S* s = st.get (voice)) { std::destroy_at (s); std::construct_at (s); } }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* s = st.get (c.voice);
        if (s == nullptr) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
        // Drive can be modulated: one value per block and a ramp to it
        const double db = std::clamp ((double) SG_IN (4, 0)[c.n - 1], 0.0, 24.0);
        const va::DriveSet drive (db, c.sr);
        // circuits: a soft ceiling in front, band-limited (4x), and the loudness brought back behind the filter
        s->glide.block ({ std::pow (10.0, db / 20.0), 1.0 }, c.n);
        const bool driven = db > 0.0;
        for (int i = 0; i < c.n; ++i)
        {
            D2 x = readIn (in, 0, i), post (1.0);
            if constexpr (kCircuit)
            {
                if (driven || s->wet > 0.0)
                {
                    s->wet = driven ? std::min (1.0, s->wet + drive.step) : std::max (0.0, s->wet - drive.step);
                    const va::CircuitDrive now = s->glide.next();
                    const D2 y = s->drive.os.x4 (x, [&] (D2 v) { return now.in (v); });
                    x = x + (y - x) * D2 (s->wet);
                    post = D2 (1.0 + (now.post - 1.0) * s->wet);
                }
            }
            else x = drive.tick (s->drive, x);
            writeOut (out, 0, i, s->v.tick (x, pitchIn (in, i), readIn (in, 2, i), readIn (in, 3, i), c.sr, post));
        }
    }
};
template <ultimate::Model M> void addUltimate (Registry& r, const char* id, const char* name, const char* help, const char* a, const char* b)
{
    auto s = mk (id, name, Category::Filter, help);
    s.params = { prm ("Cutoff", -36, 136, 84, "pitchHz"), prm (std::string (a) == "Drive" ? "Circuit Drive" : a, 0, 1, .2f),
                 prm (std::string (b) == "Drive" ? "Circuit Drive" : b, 0, 1, .5f), prm ("Drive", 0, 24, 0, "dB") };
    s.ins = { pin ("In", SigType::Audio), pin ("Cutoff", SigType::Pitch, 0), pin (s.params[1].name, SigType::Mod, 1),
              pin (s.params[2].name, SigType::Mod, 2), pin ("Drive", SigType::Mod, 3) };
    s.outs = { pout ("Out", SigType::Audio) };
    reg<UltimateNode<M>> (r, s);
}
void registerFilterModules (Registry& r)
{
    using filterlab::Model;
    addUltimate<ultimate::Model::fractal>(r,"ultimate_fractal","Fractal Arbor","31-node binary filter tree with a self-similar weighting of its 32 bands.","Weight","Scale");
    addUltimate<ultimate::Model::attractor>(r,"ultimate_attractor","Orbit Fold","State variable filter whose cutoff follows a Henon map.","Morph","Orbit");
    addUltimate<ultimate::Model::diffusion>(r,"ultimate_diffusion","Diffusion Bloom","16 resonant bands whose gains grow and spread by reaction and diffusion.","Reaction","Diffusion");
    addUltimate<ultimate::Model::memory>(r,"ultimate_memory","Memory Weave","16-scale exponential memory bank.","Morph","Memory");
    addUltimate<ultimate::Model::optical>(r,"ultimate_optical","Lumen Gate","Vactrol low-pass gate: 2-pole filter and level opened by a light that rises fast and fades slowly.","Sensitivity","Light");
    addUltimate<ultimate::Model::diode>(r,"ultimate_diode","Junction Flux","RC low-pass with antiparallel diodes across the capacitor, solved per sample, 4x oversampled.","Current","Thermal Scale");
    addUltimate<ultimate::Model::ota>(r,"ultimate_ota","Silk Current","12 dB OTA state variable low-pass with diode-limited resonance, solved per sample, 4x oversampled.","Damping","Drive");
    addUltimate<ultimate::Model::transistor>(r,"ultimate_transistor","WarmCore","24 dB transistor ladder: five saturating transistor pairs, solved per sample, 4x oversampled.","Feedback","Thermal");
    addUltimate<ultimate::Model::cmos>(r,"ultimate_cmos","Logic Venom","12 dB state variable filter built from unbuffered CMOS inverters: dirty, asymmetric saturation. Bias shifts the switching point.","Feedback","Bias");
    addUltimate<ultimate::Model::twin>(r,"ultimate_twin","TwinSpace","Dual independently tuned TPT resonators.","Resonance","Separation");
    addUltimate<ultimate::Model::dispersion>(r,"ultimate_dispersion","Phase Geometry","Eight scattering allpass stages.","Mix","Spread");
    addUltimate<ultimate::Model::mobius>(r,"ultimate_mobius","Mobius Orbit","Complex pole disk automorphism.","Radius","Transform");
    addUltimate<ultimate::Model::cellular>(r,"ultimate_cellular","Cellular Bloom","Elementary cellular automaton filter bank.","Depth","Rule");
    addUltimate<ultimate::Model::interference>(r,"ultimate_interference","Recursive Interference","Recursive coherent allpass branches.","Mix","Scale");
    addUltimate<ultimate::Model::fractional>(r,"ultimate_fractional","Fractional Loom","Fractional slopes: 0.6 to 5.4 dB per octave above the Cutoff, morphing to the matching high-pass.","Morph","Order");
    addUltimate<ultimate::Model::gravity>(r,"ultimate_gravity","Gravity Halo","Energy centroid attracts complex resonators.","Radius","Attraction");
    addUltimate<ultimate::Model::elastic>(r,"ultimate_elastic","Elastic Spectrum","Damped spring chain modulates filter frequencies.","Mix","Coupling");
    addUltimate<ultimate::Model::ecosystem>(r,"ultimate_ecosystem","Spectral Habitat","Competitive normalized band energy allocation.","Competition","Selectivity");
    addUltimate<ultimate::Model::diodeLadder>(r,"ultimate_diodeLadder","Acid Current","Diode ladder: four coupled stages that load each other, resonance kept at the Cutoff.","Feedback","Thermal");
    addUltimate<ultimate::Model::otaCascade>(r,"ultimate_otaCascade","Celestial Current","24 dB cascade of four buffered OTA stages, solved per sample, 4x oversampled.","Feedback","Drive");
    addUltimate<ultimate::Model::dualSection>(r,"ultimate_dualSection","DualSoul","Saturating Sallen-Key high-pass into low-pass; Separation draws the two cutoffs apart.","Resonance","Separation");
    addUltimate<ultimate::Model::topology>(r,"ultimate_topology","Topology Weave","Continuous serial and parallel routing.","Morph","Routing");
    addUltimate<ultimate::Model::organism>(r,"ultimate_organism","Harmonic Organism","Coupled complex resonators.","Decay","Coupling");
    addUltimate<ultimate::Model::morphogenic>(r,"ultimate_morphogenic","Morphogenic Bloom","Local activation and inhibition spectral mask.","Inhibition","Growth");
    addUltimate<ultimate::Model::sallen>(r,"ultimate_sallen","Amber Loop","12 dB Sallen-Key low-pass with a clipped feedback path, solved per sample, 4x oversampled.","Feedback","Drive");
    addUltimate<ultimate::Model::twinT>(r,"ultimate_twinT","Null Bridge","Twin-T notch. Depth 1 is a full notch.","Q","Depth");
    addUltimate<ultimate::Model::tube>(r,"ultimate_tube","Thermal Glass","Triode stage (3/2 power law, grid conduction, cathode capacitor) into a 12 dB plate filter.","Drive","Bias");
    addUltimate<ultimate::Model::zplane>(r,"ultimate_zplane","Prismatic Orbit","Four morphing complex resonators; not a hardware Z-plane emulation.","Radius","Spread");
    addUltimate<ultimate::Model::lattice>(r,"ultimate_lattice","Scattering Silk","Normalized scattering lattice with weighted taps.","Decay","Geometry");
    addUltimate<ultimate::Model::resonantFIR>(r,"ultimate_resonantFIR","Finite Halo","128-tap windowed sinusoid, unity gain at the Cutoff.","Decay","Phase");
    addUltimate<ultimate::Model::bridged>(r,"ultimate_bridged","Copper Bridge","Bridged RC network with a saturating shunt, solved per sample, 4x oversampled.","Bridge","Drive");
    addUltimate<ultimate::Model::ladderTap>(r,"ultimate_ladderTap","Cascade Atlas","Four-stage implicit linear ladder with multimode binomial taps.","Feedback","Morph");
    addUltimate<ultimate::Model::stateMorph>(r,"ultimate_stateMorph","Vector Prism","Two coupled normalized scattering sections with morphing output.","Coupling","Morph");
    addUltimate<ultimate::Model::thermalRC>(r,"ultimate_thermalRC","Thermal Junction","Diode RC filter whose junction heats up with the signal and changes its curve.","Heating","Drive");
    addUltimate<ultimate::Model::cheby>(r,"ultimate_cheby","Ripple Crown","4-pole Chebyshev filter, morphing from low-pass to high-pass.","Ripple","Morph");
    addUltimate<ultimate::Model::median>(r,"ultimate_median","Rank Tide","Rank-order filter on everything above the Cutoff; the part below passes unchanged.","Window","Rank");
    addUltimate<ultimate::Model::wavelet>(r,"ultimate_wavelet","Dyadic Loom","Five octave details around the Cutoff, each put back with its own gain.","Depth","Tilt");
    addUltimate<ultimate::Model::prediction>(r,"ultimate_prediction","Predictive Veil","Adaptive prediction on a frequency-warped delay line: Mix goes from the unpredictable part (noise) to the tonal part.","Adaptation","Mix");
    addUltimate<ultimate::Model::combBank>(r,"ultimate_combBank","Echo Constellation","Four tuned feedback combs; Spread detunes them against each other.","Feedback","Spread");
    addUltimate<ultimate::Model::diffusive>(r,"ultimate_diffusive","Flux Mesh","Implicit passive RC diffusion chain.","Coupling","Position");
    addLabFilter<Model::certifiedSvf> (r, "svf_cqlf", "SVF Next Gen",
        "Linear trapezoidal SVF with a common-Lyapunov stability certificate over its bounded time-varying cutoff and damping range.");
    addLabFilter<Model::rlc> (r, "wdf_rlc", "WDF Circuit Filter",
        "Passive series RLC wave circuit. Morph between capacitor, resistor and inductor voltage taps.");
    addLabFilter<Model::fractal> (r, "fractal_resonance", "Fractal Resonance",
        "Five octave-scaled complex resonators with contractive feedback and a normalized tilt mix.", "Scale Tilt");
    addLabFilter<Model::temporal> (r, "temporal_morph", "Temporal Morph",
        "Fast versus slow envelope novelty bends cutoff on attacks and morphs from low-pass toward band-pass and high-pass.", "Morph");
    addLabFilter<Model::phase> (r, "phase_dimension", "Phase Dimension",
        "Normalized all-pass lattice followed by independent low-pass blend. Phase sets the lattice coefficient.", "Phase", "Low-pass Blend");
    { auto s = mk ("svf", "SVF Filter", Category::Filter, "State variable filter: LP/BP/HP/Notch/Peak/AP and 24 dB cascades. Analog solves two saturating OTA integrators with diode-limited resonance per sample; Clean is the linear filter. Quality sets the oversampling.");
      s.params = { prm ("Cutoff", -36, 136, 96, "pitchHz"), prm ("Resonance", 0, 1, 0.2f),
                   choice ("Mode", { "LP 12", "BP 12", "HP 12", "Notch", "Peak", "Allpass", "LP 24", "HP 24", "BP 24" }),
                   prm ("Key Track", 0, 1, 0), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Cutoff", SigType::Pitch, 0), pin ("Resonance", SigType::Mod, 1),
                pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) };
      s.outs = { pout ("Out", SigType::Audio) }; addFilterFM (s);
      s.params.push_back (choice ("Character", { "Analog", "Clean" })); s.params.push_back (choice ("Quality", { "Normal", "HQ 2x", "Ultra 8x" }, 1));
      reg<SVFNode> (r, s); }
    { auto s = mk ("ladder", "Ladder Filter", Category::Filter, "4-pole transistor ladder circuit model: every transistor pair saturates on its own and the loop is solved per sample. 6 response types; resonance stops just below self-oscillation.");
      s.params = { prm ("Cutoff", -36, 136, 90, "pitchHz"), prm ("Resonance", 0, 1, 0.3f),
                   choice ("Mode", { "LP 24", "LP 12", "BP 24", "BP 12", "HP 24", "HP 12" }),
                   prm ("Key Track", 0, 1, 0), prm ("Drive", -12, 24, 0, "dB"), choice ("Res Comp", { "Off", "On" }, 1), choice ("Quality", { "Normal", "HQ 2x", "Ultra 8x" }, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Cutoff", SigType::Pitch, 0), pin ("Resonance", SigType::Mod, 1),
                pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) };
      s.outs = { pout ("Out", SigType::Audio) }; addFilterFM (s); reg<LadderNode> (r, s); }
    { auto s = mk ("comb", "Comb Filter", Category::Filter, "Pitch-tuned comb with damping (Karplus-style resonator for any input) and compensated input Drive. The loop runs 2x oversampled and stays in tune at every Damping.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Feedback", -0.995f, 0.995f, 0.8f), prm ("Damping", 0, 1, 0.3f), prm ("Mix", 0, 1, 1), choice ("Polarity", { "+", "-" }), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Feedback", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Audio) }; addFilterFM (s); reg<CombNode> (r, s); }
    { auto s = mk ("formant", "Formant Filter", Category::Filter, "Vowel filter: A-E-I-O-U morph with five formants (own bandwidth and level each), formant shift and compensated input Drive.");
      s.params = { prm ("Vowel", 0, 4, 0), prm ("Shift", -24, 24, 0, "st"), prm ("Resonance", 0, 1, 0.7f), prm ("Mix", 0, 1, 1), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Vowel", SigType::Mod, 0), pin ("Shift", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Audio) }; addFilterFM (s); reg<FormantNode> (r, s); }
    { auto s = mk ("allpass", "Allpass", Category::Filter, "Cascade of up to 8 second-order allpass stages (phase shifter core) with compensated input Drive.");
      s.params = { prm ("Freq", -36, 136, 84, "pitchHz"), prmInt ("Stages", 1, 8, 4), prm ("Q", 0, 1, 0.2f), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Freq", SigType::Pitch, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; addFilterFM (s); reg<AllpassNode> (r, s); }
    { auto s = mk ("onepole", "1-Pole", Category::Filter, "Gentle 6 dB/oct low/high pass with compensated input Drive.");
      s.params = { prm ("Cutoff", -36, 136, 100, "pitchHz"), choice ("Mode", { "LP", "HP" }), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Cutoff", SigType::Pitch, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; addFilterFM (s); reg<OnePoleNode> (r, s); }
    { auto s = mk ("dc_block", "DC Blocker", Category::Filter, "Removes DC offset (10 Hz high-pass), with compensated input Drive.");
      s.params = { prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; reg<DCBlockNode> (r, s); }
    { auto s = mk ("eq_band", "EQ Band", Category::Filter, "EQ band matched to the analog curve up to the top octave: peak, shelves, LP/HP/BP/notch with compensated input Drive.");
      s.params = { choice ("Type", { "Peak", "Low Shelf", "High Shelf", "Low Pass", "High Pass", "Band Pass", "Notch" }),
                   prm ("Freq", 1, 22000, 1000, "Hz", 0.25f), prm ("Q", 0.1f, 18, 0.707f, "", 0.4f), prm ("Gain", -24, 24, 0, "dB"), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Freq", SigType::Mod, 1), pin ("Gain", SigType::Mod, 3) };
      s.outs = { pout ("Out", SigType::Audio) }; addFilterFM (s); reg<EQBandNode> (r, s); }
}

} // namespace sg
