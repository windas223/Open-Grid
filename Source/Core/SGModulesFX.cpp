// =============================================================================
//  Spectra Grid - shapers and studio effects
// =============================================================================
#include "SGAnalogShapers.h"
#include "SGNode.h"
#include "SGCurve.h"
#include "SGFXPro.h"
#include "SGCompressorCurve.h"
#include "SGSuppressor.h"
#include "SGSpectralComp.h"
#include "SGTransient.h"

namespace sg
{
namespace
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

const float kBeats[] = { 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f, 1.0f / 12.0f, 0.75f, 0.375f, 0.1875f, 0.0625f };
const std::vector<std::string> kBeatNames = { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32", "1/4T", "1/8T", "1/16T", "1/4.", "1/8.", "1/16.", "1/64" };

struct OnePoleLP
{
    float z = 0;
    inline float tick (float x, float a) noexcept { z += (x - z) * a; return z; }
};

//==============================================================================
// Shapers (V29.36: all of them run on SGAnalogShapers.h)
inline void passThrough (const Ctx& c, const float* const* in, float* const* out) noexcept
{
    for (int ch = 0; ch < 2; ++ch) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (0, ch));
}
// Quality lists of the older modules: 0 Normal, 1 HQ 2x, 2 Ultra 8x, 3 ADAA (1x)  ->  oversampling lane
inline int qualityLane (int q) noexcept { return q == 1 ? 1 : q == 2 ? 3 : 0; }
inline float qualityLatency (int q) noexcept { return q == 3 ? 1.0f : shp::kLaneLatency[qualityLane (q)]; }
inline double dbGain (double db) noexcept { return db <= -120.0 ? 0.0 : std::pow (10.0, db * 0.05); }
// a knob that arrives in dB once per sample: the power function only runs when the value moves
struct DbCache
{
    float db = 1.0e9f; double g = 1.0;
    inline double get (float v) noexcept { if (v != db) { db = v; g = dbGain (clampf (v, -120.0f, 120.0f)); } return g; }
};

inline double shape (int type, double x) noexcept
{
    switch (type)
    {
        case 0: case 28: default: return std::tanh (x);
        case 1: { const double y = std::clamp (x, -1.5, 1.5); return y - y * y * y * (4.0 / 27.0); }                      // soft cubic
        case 2: return x >= 0 ? std::tanh (x) : std::tanh (x * 0.6) / 0.6 * 0.8;                                               // tube (asym)
        case 3: return x > 0 ? 1.0 - std::exp (-x) : -0.6 * (1.0 - std::exp (x / 0.6));                                       // diode
        case 4: return std::sin (x);                                                                                          // sine fold
        case 5: return std::clamp (x, -1.0, 1.0);                                                                             // hard clip
        case 6: { const double y = x * 0.25 + 0.25; return 4.0 * std::abs (y - std::floor (y + 0.5)) - 1.0; }                 // triangle fold
        case 8: return std::atan (x * 1.4) / 1.57079632679;
        case 9: return x / std::sqrt (1.0 + x * x);
        case 10: return std::tanh (x + 0.18) - std::tanh (0.18);
        case 11: return std::tanh (x + 0.45) - std::tanh (0.45);
        case 12: return std::erf (x);
        case 13: return x / (1.0 + std::abs (x));
        case 14: return std::tanh (x * 2.8);
        case 15: return std::tanh (x + 0.22 * std::tanh (3.0 * x));
        case 16: return std::tanh (x - 0.28 * std::tanh (2.0 * x));
        case 17: return std::tanh (x + 0.3 * x * x / (1.0 + x * x));
        case 18: return std::tanh (x - 0.3 * x * x / (1.0 + x * x));
        case 19: return std::abs (std::tanh (x));
        case 20: return std::max (0.0, std::tanh (x));
        case 21: return std::round (std::tanh (x) * 16.0) / 16.0;
        case 22: return std::sin (x * 2.0);
        case 23: return 2.0 / 3.14159265359 * std::asin (std::sin (x * 1.57079632679));
        case 24: return std::tanh (x + 0.5 * std::sin (3.0 * x));
        case 25: return std::tanh (x) * std::cos (x * 0.7);
        case 26: return std::tanh (x * 0.7) + 0.15 * std::sin (2.0 * x) * std::exp (-std::abs (x));
        case 27: return std::clamp (x, -0.55, 1.0);
        case 29: return std::tanh (x + 0.2) - std::tanh (0.2);
        case 30: return std::atan (x * 1.3) / 1.3;
    }
}

struct DistortionNode : Node, CurveHost
{
    // Type 7 = Custom: the curve drawn in the shape editor (double-click the module)
    explicit DistortionNode (const NodeSpec& sp) : Node (sp), fixedModel (sp.id.compare (0, 17, "distortion_model_") == 0 ? std::stoi (sp.id.substr (17)) : -1) { curves.ui[0] = sampled (0); curves.publish (0); }
    struct Channel
    {
        shp::FirLane os; shp::Segment2 seg; shp::ThreePoint fine; shp::Wire2 wire; shp::DcBlock dc; DbCache db;
        double drive = -1, memory = 0, envelope = 0, dry = 0;
    };
    struct S { Channel ch[2]; int quality = -1; };
    VoiceSlots<S> st;
    CurveSet<1> curves;
    bool drawn = false;

    // the built-in models: one table each, shared by every Distortion in the patch
    struct Model { shp::CurveTable2 line; shp::PeriodicTable2 ring; bool periodic = false; };
    static const Model& model (int type)
    {
        static const std::vector<Model> all = []
        {
            std::vector<Model> m (31);
            for (int k = 0; k < 31; ++k)
            {
                const double period = k == 4 ? 2.0 * kPiD : k == 22 ? kPiD : k == 6 || k == 23 ? 4.0 : 0.0;
                auto f = [k] (double v) { return shape (k, v); };
                m[(size_t) k].periodic = period > 0.0;
                if (k == 7) continue;
                if (period > 0.0) m[(size_t) k].ring.build (f, period);
                else m[(size_t) k].line.build (f, 16.0, 128, k == 8 || k == 9 || k == 13 || k == 25 || k == 30);
            }
            return m;
        }();
        return all[(size_t) std::clamp (type, 0, 30)];
    }
    RTObject<shp::CurveTable2> custom;
    shp::CurveTable2* customCur = nullptr;
    void publishCustom()
    {
        auto tab = std::make_unique<shp::CurveTable2>();
        auto ct = std::make_unique<CurveTable>(); ct->bake (curves.ui[0]);
        tab->build ([&ct] (double v) { return (double) (ct->read (clampf ((float) (v * 0.25 + 0.5), 0.0f, 1.0f)) * 2.0f - 1.0f); }, 2.0, 1024);
        custom.publish (std::move (tab));
    }
    void prepare (float s) override
    {
        Node::prepare (s); (void) model (0);
        st.clear(); reserveVoices (voiceReserve);
        if (customCur == nullptr) publishCustom();
    }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }
    float latencySamples() const override { return qualityLatency (pi (5)); }
    void beginBlock (const GlobalInfo&) override { curves.acquireAll(); customCur = custom.acquire(); }
    void collectGarbage() override { curves.collect(); custom.collect(); }
    static Curve sampled (int type)
    {
        Curve c;
        for (int i = 0; i <= 32; ++i)
        {
            const float x = (float) i / 32.0f;
            c.pts.push_back ({ x, clampf (0.5f + 0.5f * (float) shape (type, (x * 2.0 - 1.0) * 2.0), 0.0f, 1.0f), 0.0f });
        }
        c.sanitize();
        return c;
    }
    // how far the Bias knob moves the input of each model (Diode: half, as always)
    static double biasScale (int type) noexcept { return type == 3 ? 0.5 : 1.0; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* s = st.get (c.voice);
        const int type = modelIndex();
        if (s == nullptr || (type == 7 && customCur == nullptr)) { passThrough (c, in, out); return; }
        const Model& m = model (type);
        if (m.periodic) run (c, in, out, *s, m.ring, type);
        else run (c, in, out, *s, type == 7 ? *customCur : m.line, type);
    }
    template <class Curve>
    void run (const Ctx& c, const float* const* in, float* const* out, S& s, const Curve& t, int type)
    {
        const int q = pi (5), lane = qualityLane (q), m = 1 << lane;
        if (q != s.quality) { for (auto& ch : s.ch) { const double d = ch.drive; ch = Channel {}; ch.drive = d; } s.quality = q; }
        const double inv = 1.0 / std::max (1, c.n), sub = 1.0 / m, bs = biasScale (type);
        const double bi0 = smoothStart (2) * bs, bi1 = smoothEnd (2) * bs, mx0 = smoothStart (4), mx1 = smoothEnd (4);
        const double og0 = dbGain (smoothStart (3)), og1 = dbGain (smoothEnd (3));
        // the level of the resting point, so that a bias does not put DC on the output
        const bool centred = type != 3 && type != 7;
        const double p0 = centred ? t.at (bi0).f + t.mean : 0.0, p1 = centred ? t.at (bi1).f + t.mean : 0.0;
        const double pole = shp::DcBlock::pole (c.sr), rate = std::max (1.0, (double) c.sr) * m;
        const double slow = -std::expm1 (-1.0 / (rate * 0.025)), fast = -std::expm1 (-1.0 / (rate * 0.002));
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& k = s.ch[ch];
            for (int i = 0; i < c.n; ++i)
            {
                const double at = (i + 1) * inv, bias = bi0 + (bi1 - bi0) * at, rest = p0 + (p1 - p0) * at, mix = mx0 + (mx1 - mx0) * at;
                const double g1 = k.db.get (SG_IN (1, ch)[i]), g0 = k.drive < 0 ? g1 : k.drive;
                k.drive = g1;
                // the input of the curve; the last three models move it with their own slow states
                auto point = [&] (double u, int j) noexcept
                {
                    double v = u * (g0 + (g1 - g0) * (j + 1) * sub) + bias;
                    if (type < 28) return v;
                    v = std::clamp (v, -64.0, 64.0);
                    auto& e = k.envelope; auto& h = k.memory;
                    e += slow * (std::abs (v) - e);
                    h += fast * (std::tanh (v) - h);
                    if (type == 28) return (v + 0.18 * h) / (1.0 + 0.35 * e);
                    if (type == 29) return v / (1.0 + 0.18 * e) + 0.12 * h;
                    return (v + 0.3 * h) / (1.0 + 0.12 * e);
                };
                // Ember Sag: the bias memory itself must not reach the output
                auto sag = [&] (double w) noexcept { if (type == 29) { const double o = t.at (0.12 * k.memory).f; w -= o; } return w; };
                const float x = shp::finiteOr0 (SG_IN (0, ch)[i]);
                double y;
                if (lane > 0)
                    y = k.os.run<true> (lane, x, [&] (double u, int j) noexcept
                    {
                        const double w = sag (k.seg.step (t, point (u, j))) - rest;
                        return k.wire.step (u) * (1.0 - mix) + w * mix;
                    });
                else if (q == 3)
                {
                    const double w = sag (k.fine.step (t, point (x, 0))) - rest, d = k.dry;
                    k.dry = x;
                    y = d * (1.0 - mix) + w * mix;
                }
                else y = x * (1.0 - mix) + (sag (t.at (point (x, 0)).f + t.mean) - rest) * mix;
                SG_OUT (0, ch)[i] = (float) (k.dc.run (y, pole) * (og0 + (og1 - og0) * at));
            }
        }
    }
    const int fixedModel;
    int modelIndex() const { return fixedModel >= 0 ? fixedModel : pi (0); }
    // CurveHost: shows the drawn curve; until something is drawn it shows the selected built-in curve
    int numCurves() const override { return 1; }
    std::string curveName (int) const override { return "Distortion curve (input -2 ... +2)"; }
    Curve getCurve (int) const override { return (modelIndex() == 7) ? curves.ui[0] : sampled (modelIndex()); }
    void setCurve (int, const Curve& cv) override { if (spec.id.compare (0, 17, "distortion_model_") == 0) return; curves.ui[0] = cv; curves.ui[0].sanitize(); curves.publish (0); drawn = true; setParam (0, 7.0f); publishCustom(); }
    std::string xAxisLabel (int) const override { return "input"; }
    bool bipolarDisplay (int) const override { return true; }
    void saveExtra (ExtraData& d) const override { if (drawn || pi (0) == 7) curves.save (d, "curve"); }
    void loadExtra (const ExtraData& d) override { if (d.arrays.count ("curve0")) { curves.load (d, "curve"); drawn = true; publishCustom(); } }
};

//==============================================================================
// Wavefolders. All of them are memoryless, so a whole chain of folding cells becomes one curve
struct WavefolderNode : Node
{
    using Node::Node;
    struct Channel { shp::FirLane os; shp::Segment2 seg; shp::ThreePoint fine; shp::Wire2 wire; double gain = -1, dry = 0; };
    struct S { Channel ch[2]; int quality = -1; };
    VoiceSlots<S> st;
    struct Tables { shp::PeriodicTable2 sine, triangle; shp::CurveTable2 buchla, lockhart; };
    static double buchla (double v) noexcept
    {
        // five parallel cells, each silent until its threshold (Esqueda et al. 2017); volts, first fold at 0.6 V
        static constexpr double k[5][4] = { { 0.8333, 0.5000, 0.6000, -12.000 }, { 0.3768, 1.1281, 2.9940, -27.777 }, { 0.2829, 1.5446, 5.4600, -21.428 },
                                            { 0.5743, 1.0338, 1.8000, 17.647 }, { 0.2673, 1.0907, 4.0800, 36.363 } };
        const double a = std::abs (v); double y = 5.0 * a;
        for (const auto& c : k) if (a > c[2]) y += c[3] * (c[0] * a - c[1]);
        return (v < 0.0 ? -y : y) / 3.0;
    }
    static double lockhartCell (double v) noexcept
    {
        // transistor pair, 15 k / 7.5 k: out = 2 Vt W (D e^(b |v|)) - |v|, Lambert W solved in the logarithmic domain
        constexpr double vt = 0.026, b = 1.0 / vt, lnD = -26.6;
        const double a = std::abs (v), z = lnD + 2.0 * b * a;
        double w = z > 1.0 ? z - std::log (z) : std::exp (z) / (1.0 + std::exp (std::min (z, 0.0)));
        for (int i = 0; i < 8; ++i) { w = std::max (w, 1.0e-300); w *= (1.0 + z - std::log (w)) / (1.0 + w); }
        return v < 0.0 ? a - vt * w : vt * w - a;
    }
    static double lockhart (double v) noexcept
    {
        for (int i = 0; i < 4; ++i) v = lockhartCell (v);
        return 1.1 * std::tanh (v / 0.33);
    }
    static const Tables& tables()
    {
        static const Tables t = []
        {
            Tables r;
            r.sine.build ([] (double v) { return std::sin (v); }, 2.0 * kPiD);
            r.triangle.build ([] (double v) { const double y = v * 0.25 + 0.25; return 4.0 * std::abs (y - std::floor (y + 0.5)) - 1.0; }, 4.0);
            r.buchla.build ([] (double v) { return buchla (v); }, 8.0, 500);            // the supply ends at 8 V
            r.lockhart.build ([] (double v) { return lockhart (v); }, 8.0, 512);
            return r;
        }();
        return t;
    }
    void prepare (float s) override { Node::prepare (s); (void) tables(); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }
    float latencySamples() const override { return qualityLatency (pi (3)); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* s = st.get (c.voice);
        if (s == nullptr) { passThrough (c, in, out); return; }
        const auto& t = tables();
        // the first fold of every model sits at the same input level
        switch (pi (4))
        {
            case 1:  run (c, in, out, *s, t.buchla, 0.6); break;
            case 2:  run (c, in, out, *s, t.lockhart, 0.36); break;
            case 3:  run (c, in, out, *s, t.triangle, 1.0); break;
            default: run (c, in, out, *s, t.sine, kPiD * 0.5); break;
        }
    }
    template <class Curve>
    void run (const Ctx& c, const float* const* in, float* const* out, S& s, const Curve& t, double scale)
    {
        const int q = pi (3), lane = qualityLane (q), m = 1 << lane;
        if (q != s.quality) { for (auto& ch : s.ch) { const double g = ch.gain; ch = Channel {}; ch.gain = g; } s.quality = q; }
        const double inv = 1.0 / std::max (1, c.n), sub = 1.0 / m;
        const double sy0 = smoothStart (1), sy1 = smoothEnd (1), mx0 = smoothStart (2), mx1 = smoothEnd (2);
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& k = s.ch[ch];
            for (int i = 0; i < c.n; ++i)
            {
                const double at = (i + 1) * inv, sym = sy0 + (sy1 - sy0) * at, mix = mx0 + (mx1 - mx0) * at;
                const double g1 = (1.0 + (double) clampf (SG_IN (1, ch)[i], 0.0f, 100.0f) * 10.0) * scale, g0 = k.gain < 0 ? g1 : k.gain;
                k.gain = g1;
                const float x = shp::finiteOr0 (SG_IN (0, ch)[i]);
                double y;
                if (lane > 0)
                    y = k.os.run<true> (lane, x, [&] (double u, int j) noexcept
                    {
                        const double w = k.seg.step (t, (u + sym) * (g0 + (g1 - g0) * (j + 1) * sub));
                        return k.wire.step (u) * (1.0 - mix) + w * mix;
                    });
                else if (q == 3)
                {
                    const double w = k.fine.step (t, (x + sym) * g1), d = k.dry;
                    k.dry = x;
                    y = d * (1.0 - mix) + w * mix;
                }
                else y = x * (1.0 - mix) + (t.at ((x + sym) * g1).f + t.mean) * mix;
                SG_OUT (0, ch)[i] = (float) y;
            }
        }
    }
};

//==============================================================================
// Bit and rate reduction. Band-limited: the moments of the sample clock fall between the samples, the input is read there
// with a 16-point kernel and every step of the held signal is drawn band-limited. The images of the low rate stay (they are the
// sound of the effect), their reflections at the rate of the host are gone.
struct BitcrushNode : Node
{
    using Node::Node;
    static constexpr int kH = shp::BlepTable::kHalf, kT = shp::BlepTable::kTaps;
    struct S
    {
        double acc = 0; int mode = -1;
        float held[2] {}; float x[2][64] {}, tail[2][64] {}; int w = 0;
    };
    VoiceSlots<S> st;
    void prepare (float s) override { Node::prepare (s); (void) shp::BlepTable::get(); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }
    float latencySamples() const override { return pi (3) == 0 ? (float) kT : 0.0f; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { passThrough (c, in, out); return; }
        auto& s = *sp;
        const float mx0 = smoothStart (2), mx1 = smoothEnd (2), inv = 1.0f / (float) std::max (1, c.n);
        const int mode = pi (3);
        if (mode != s.mode) { s = S {}; s.mode = mode; }
        const auto& bl = shp::BlepTable::get();
        float lastBits = -1.0f, q = 1.0f;
        for (int i = 0; i < c.n; ++i)
        {
            const float mix = mx0 + (mx1 - mx0) * (float) (i + 1) * inv;
            const float bits = clampf (shp::finiteOr0 (SG_IN (1, 0)[i]), 1.0f, 24.0f);
            if (bits != lastBits) { lastBits = bits; q = std::exp2 (bits - 1.0f); }
            const double step = std::min (1.0, (double) clampf (shp::finiteOr0 (SG_IN (2, 0)[i]), 50.0f, c.sr) / c.sr);
            if (mode == 1)
            {   // Classic: whole samples
                s.acc += step;
                if (s.acc >= 1.0)
                {
                    s.acc -= std::floor (s.acc);
                    for (int ch = 0; ch < 2; ++ch) s.held[ch] = std::round (shp::finiteOr0 (SG_IN (0, ch)[i]) * q) / q;
                }
                for (int ch = 0; ch < 2; ++ch) SG_OUT (0, ch)[i] = shp::finiteOr0 (SG_IN (0, ch)[i]) * (1.0f - mix) + s.held[ch] * mix;
                continue;
            }
            s.w = (s.w + 1) & 63;
            for (int ch = 0; ch < 2; ++ch) s.x[ch][s.w] = shp::finiteOr0 (SG_IN (0, ch)[i]);
            s.acc += step;
            if (s.acc >= 1.0)
            {
                s.acc -= 1.0;
                const bool full = step >= 0.99999;                      // the full rate: only the bits are reduced
                const double ago = full ? 0.0 : std::min (0.999999, s.acc / step) * shp::BlepTable::kPhases;
                const int p = (int) ago; const float f = (float) (ago - p);
                for (int ch = 0; ch < 2; ++ch)
                {
                    float v = 0;
                    if (full) v = s.x[ch][(s.w - kH) & 63];
                    else for (int j = 0; j < kT; ++j) v += (bl.sinc[p][j] + (bl.sinc[p + 1][j] - bl.sinc[p][j]) * f) * s.x[ch][(s.w - kT + j) & 63];
                    v = std::round (v * q) / q;
                    const float d = v - s.held[ch]; s.held[ch] = v;
                    if (d != 0.0f)
                        for (int j = 0; j < kT; ++j)
                            s.tail[ch][(s.w + j) & 63] += d * (full ? (j < kH ? -1.0f : 0.0f) : bl.step[p][j] + (bl.step[p + 1][j] - bl.step[p][j]) * f);
                }
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                const float wet = s.held[ch] + s.tail[ch][s.w], dry = s.x[ch][(s.w - kT) & 63];
                s.tail[ch][s.w] = 0.0f;
                SG_OUT (0, ch)[i] = dry * (1.0f - mix) + wet * mix;
            }
        }
    }
};

//==============================================================================
struct RectifierNode : Node
{
    using Node::Node;
    // exact antiderivatives of the three curves
    struct Curve
    {
        int mode; static constexpr double mean = 0.0;
        inline shp::Val at (double x) const noexcept
        {
            const double a = std::abs (x), h = 0.5 * x * a, c = x * x * a * (1.0 / 6.0);
            if (mode == 0) return x > 0.0 ? shp::Val { x, h, x * x * x * (1.0 / 6.0) } : shp::Val {};
            if (mode == 1) return { a, h, c };
            return { 2.0 * a - 2.0 / kPiD, 2.0 * h - 2.0 / kPiD * x, 2.0 * c - x * x / kPiD };                   // no DC for a full-scale sine
        }
    };
    struct Channel { shp::FirLane os; shp::Segment2 seg; double prev = 0; };
    struct S { Channel ch[2]; int quality = -1, mode = -1; };
    VoiceSlots<S> st;
    const Curve tab[3] { { 0 }, { 1 }, { 2 } };
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }
    float latencySamples() const override { return qualityLatency (std::min (pi (1), 2)); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* s = st.get (c.voice);
        if (s == nullptr) { passThrough (c, in, out); return; }
        const Curve& t = tab[std::clamp (pi (0), 0, 2)];
        const int q = pi (1), lane = qualityLane (q);
        if (q != s->quality) { *s = S {}; s->quality = q; }
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& k = s->ch[ch];
            for (int i = 0; i < c.n; ++i)
            {
                const float x = shp::finiteOr0 (SG_IN (0, ch)[i]);
                if (lane > 0) { SG_OUT (0, ch)[i] = k.os.run<true> (lane, x, [&] (double u, int) noexcept { return k.seg.step (t, u); }); continue; }
                // Normal: first-order ADAA, half a sample of delay
                const double d = x - k.prev;
                SG_OUT (0, ch)[i] = (float) (std::abs (d) < 1.0e-6 ? t.at (0.5 * (x + k.prev)).f : (t.at (x).F - t.at (k.prev).F) / d);
                k.prev = x;
            }
        }
    }
};

//==============================================================================
// Chebyshev harmonics: T2 .. T6 of the input, clipped at full scale. Sixth order needs 4x; the short all-pass oversampler
// adds only about four samples, so the module still lines up with parallel paths in older patches
struct ChebyNode : Node
{
    using Node::Node;
    struct Curve
    {   // a polynomial between -1 and 1, constant outside
        static constexpr double mean = 0.0;
        double c[7] {}; shp::Val lo, hi;
        inline shp::Val poly (double x) const noexcept
        {
            double f = 0, F = 0, G = 0;
            for (int k = 6; k >= 0; --k) { f = f * x + c[k]; F = F * x + c[k] * kI[k + 1]; G = G * x + c[k] * kI[k + 1] * kI[k + 2]; }
            return { f, F * x, G * x * x };
        }
        void ends() noexcept { lo = poly (-1.0); hi = poly (1.0); }
        inline shp::Val at (double x) const noexcept
        {
            if (x > -1.0 && x < 1.0) return poly (x);
            const auto& e = x < 0 ? lo : hi; const double d = x < 0 ? x + 1.0 : x - 1.0;
            return { e.f, e.F + d * e.f, e.G + d * (e.F + 0.5 * d * e.f) };
        }
        static constexpr double kI[9] { 0, 1.0, 1.0 / 2, 1.0 / 3, 1.0 / 4, 1.0 / 5, 1.0 / 6, 1.0 / 7, 1.0 / 8 };
    };
    struct S { va::Oversampler os; shp::Segment2 seg[2]; shp::Wire2 wire[2]; shp::Lift3 lift[2]; int quality = -1; };
    VoiceSlots<S> st;
    float latencySamples() const override { return pi (6) == 0 ? 0.0f : 5.0f; }        // the filters around the 4x curve
    void prepare (float s) override { Node::prepare (s); va::Oversampler o; (void) o.x8 (va::D2 (0.0), [] (va::D2 v) { return v; }); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* s = st.get (c.voice);
        if (s == nullptr) { passThrough (c, in, out); return; }
        const int q = pi (6);
        if (q != s->quality) { *s = S {}; s->quality = q; }
        double h0[5], h1[5]; bool moving = false;
        for (int k = 0; k < 5; ++k) { h0[k] = smoothStart (k); h1[k] = smoothEnd (k); moving |= h0[k] != h1[k]; }
        const double mx0 = smoothStart (5), mx1 = smoothEnd (5), inv = 1.0 / std::max (1, c.n);
        Curve t;
        for (int i = 0; i < c.n; ++i)
        {
            const double at = (i + 1) * inv, mix = mx0 + (mx1 - mx0) * at;
            if (i == 0 || moving)
            {
                double h[5]; for (int k = 0; k < 5; ++k) h[k] = h0[k] + (h1[k] - h0[k]) * at;
                // x + h2 T2 + h3 T3 + h4 T4 + h5 T5 + h6 T6 in powers of x
                t.c[0] = -h[0] + h[2] - h[4];
                t.c[1] = 1.0 - 3.0 * h[1] + 5.0 * h[3];
                t.c[2] = 2.0 * h[0] - 8.0 * h[2] + 18.0 * h[4];
                t.c[3] = 4.0 * h[1] - 20.0 * h[3];
                t.c[4] = 8.0 * h[2] - 48.0 * h[4];
                t.c[5] = 16.0 * h[3];
                t.c[6] = 32.0 * h[4];
                t.ends();
            }
            const bool fresh = i == 0 || moving;
            const va::D2 x (shp::finiteOr0 (SG_IN (0, 0)[i]), shp::finiteOr0 (SG_IN (0, 1)[i]));
            int j = 0;
            auto one = [&] (double u, int ch) noexcept
            {
                const double w = fresh && j == 0 ? s->seg[ch].stepFresh (t, u) : s->seg[ch].step (t, u);
                return s->lift[ch].step (s->wire[ch].step (u) * (1.0 - mix) + w * mix);
            };
            va::D2 y;
            if (q == 0) y = x * va::D2 (1.0 - mix) + va::D2 (t.at (x.l()).f, t.at (x.r()).f) * va::D2 (mix);
            else y = s->os.x4 (x, [&] (va::D2 u) noexcept { const va::D2 r (one (u.l(), 0), one (u.r(), 1)); ++j; return r; });
            SG_OUT (0, 0)[i] = (float) y.l(); SG_OUT (0, 1)[i] = (float) y.r();
        }
    }
};

//==============================================================================
// Circuit Distortion: small circuits solved per sample, all with the same level at the same Drive
struct CircuitDistNode : Node
{
    using Node::Node;
    enum { pCircuit, pDrive, pTone, pBias, pOut, pMix, pQuality };
    struct S
    {
        shp::FirLane os[2];
        va::DiodeShunt diode; shp::MosClipper mos; va::D2 hp, zc, tone; shp::Triode tube[2]; shp::TapeCore tape; shp::DcBlock dc[2];
        double drive = -1, post = 1, bias = 0; int quality = -1, circuit = -1;
    };
    VoiceSlots<S> st;
    void prepare (float s) override { Node::prepare (s); (void) shp::triodeTable(); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }
    static int laneOf (int q) noexcept { return std::clamp (q, 0, 2) + 1; }
    float latencySamples() const override { return shp::kLaneLatency[laneOf (pi (pQuality))]; }

    // volts (or field strength) at the input for 0 dBFS at Drive 0, and the gain behind the circuit. The gains were measured with sines of
    // 220 Hz to 1 kHz at -6 dBFS: the loudness stays at the input level for Drive 0 and rises by 3.5 dB towards 24 dB for every circuit
    static void levels (int circuit, double db, double& pre, double& post) noexcept
    {
        static constexpr double in[6] { 0.35, 0.03, 0.90, 0.60, 0.12, 0.15 };
        static constexpr double gain[6][9] = {      // Drive 0, 6 .. 48 dB
            { 9.13, 4.18, 1.06, 0.15, -0.10, -0.84, -1.41, -1.90, -2.34 }, { 14.49, 9.95, 6.46, 4.12, 2.13, 0.71, 0.00, -0.55, -1.02 },
            { 0.92, -4.15, -9.25, -12.98, -13.75, -14.74, -15.64, -16.63, -17.78 }, { 8.71, 3.68, -1.14, -3.73, -3.98, -4.49, -5.05, -5.91, -6.99 },
            { 24.08, 18.05, 11.32, 4.98, 0.60, -2.27, -3.72, -4.50, -4.94 }, { 16.54, 11.50, 6.55, 1.98, -1.61, -3.98, -4.73, -4.69, -4.33 } };
        pre = in[circuit] * std::pow (10.0, db / 20.0);
        const double x = std::clamp (db / 6.0, 0.0, 8.0); const int i = std::min ((int) x, 7);
        post = std::pow (10.0, (gain[circuit][i] + (gain[circuit][i + 1] - gain[circuit][i]) * (x - i)) / 20.0);
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { passThrough (c, in, out); return; }
        auto& s = *sp;
        using va::D2;
        const int circuit = std::clamp (pi (pCircuit), 0, 5), q = pi (pQuality), lane = laneOf (q), m = 1 << lane;
        if (q != s.quality || circuit != s.circuit) { s = S {}; s.quality = q; s.circuit = circuit; }
        const double fs = (double) c.sr * m, T = 1.0 / fs, inv = 1.0 / std::max (1, c.n), sub = 1.0 / m;
        const double mx0 = smoothStart (pMix), mx1 = smoothEnd (pMix), og0 = dbGain (smoothStart (pOut)), og1 = dbGain (smoothEnd (pOut));
        const double bias1 = smoothEnd (pBias); if (s.drive < 0) s.bias = bias1;
        const double bias0 = s.bias; s.bias = bias1;
        // Tone: a low-pass behind the circuit, 700 Hz .. 20 kHz, open at the top
        const double tone = smoothEnd (pTone), fc = 700.0 * std::pow (30.0, tone);
        const D2 gt (1.0 - std::exp (-2.0 * kPiD * std::min (fc, fs * 0.3) * T));
        const bool open = tone >= 0.999;
        const double pole = shp::DcBlock::pole (c.sr);
        auto tanG = [&] (double hz) { return D2 (std::tan (kPiD * std::min (hz, fs * 0.4) / fs)); };
        const D2 gDiode = tanG (12000.0), gOd = tanG (6200.0), gMos = tanG (16000.0), gCore = tanG (9.0), gIn (1.0 - std::exp (-2.0 * kPiD * 720.0 * T));
        const double steps = sub * inv;
        float lastDb = 1.0e9f; double pre1 = 0, post1 = 1;
        for (int i = 0; i < c.n; ++i)
        {
            const double at = (i + 1) * inv, mix = mx0 + (mx1 - mx0) * at, og = og0 + (og1 - og0) * at;
            const float db = SG_IN (1, 0)[i];
            if (db != lastDb) { lastDb = db; levels (circuit, clampf (db, -24.0f, 72.0f), pre1, post1); }
            const double pre0 = s.drive < 0 ? pre1 : s.drive, post0 = s.drive < 0 ? post1 : s.post;
            s.drive = pre1; s.post = post1;
            float a[2][8]; D2 w[8];
            for (int ch = 0; ch < 2; ++ch) s.os[ch].up (lane, shp::finiteOr0 (SG_IN (0, ch)[i]), a[ch]);
            for (int j = 0; j < m; ++j)
            {
                const double tt = (j + 1) * sub, b = bias0 + (bias1 - bias0) * (i * m + j + 1) * steps;
                const D2 dry (a[0][j], a[1][j]), x = dry * D2 (pre0 + (pre1 - pre0) * tt);
                D2 y;
                switch (circuit)
                {
                    case 0:     // 2.2 k, 6 nF and two silicon diodes to ground; Bias makes the diodes unequal
                        y = s.diode.tick (va::vclamp (x, D2 (-200.0), D2 (200.0)) + D2 (b * 0.3), gDiode, D2 (2.0 * 2.52e-9 * 2200.0), D2 (0.0459)); break;
                    case 1:     // diodes in the feedback of an op-amp: the bass below 720 Hz gets less gain, the clean signal is added
                    {
                        s.hp += (x - s.hp) * gIn;
                        const D2 i1 = va::vclamp ((x - s.hp) * D2 (12.0), D2 (-400.0), D2 (400.0));
                        y = s.diode.tick (i1 + D2 (b * 2.0), gOd, D2 (2.0 * 2.52e-9 * 220.0e3), D2 (0.0459)) + va::vclamp (x, D2 (-0.25), D2 (0.25)); break;
                    }
                    case 2:     // MOSFET pair, one side with a germanium diode in series: 2.7 V against 2.3 V
                        y = s.mos.tick (va::vclamp (x, D2 (-200.0), D2 (200.0)), gMos, D2 (25.0), D2 (2.7 + 1.2 * std::max (0.0, b)), D2 (2.35 - 1.2 * std::min (0.0, b))); break;
                    case 3:
                    {
                        const double rk = 1.5 * std::exp2 (b * 1.2);
                        y = D2 (s.tube[0].tick (std::clamp (x.l(), -60.0, 60.0), T, rk), s.tube[1].tick (std::clamp (x.r(), -60.0, 60.0), T, rk)); break;
                    }
                    case 4:     // tape: the field has to overcome the coercivity before the magnetisation follows
                        y = s.tape.tick (va::vclamp (x, D2 (-60.0), D2 (60.0)) + D2 (b * 0.4), 0.32, 0.16, 0.45); break;
                    default:    // transformer: the core holds the integral of the voltage, so low notes saturate first
                    {
                        const D2 v = va::vclamp (x, D2 (-60.0), D2 (60.0)) + D2 (b * 0.05), phi = s.diode.tick (v, gCore, D2 (0.02), D2 (0.028));
                        const D2 e = va::vexp (va::vclamp (phi * D2 (1.0 / 0.028), D2 (-60.0), D2 (60.0)));
                        y = va::vtanh (v - phi - D2 (0.02) * (e - D2 (1.0) / e) * D2 (0.5)); break;      // and the amplifier that drives it
                    }
                }
                y *= D2 (post0 + (post1 - post0) * tt);
                s.tone += (y - s.tone) * gt;
                w[j] = open ? y : s.tone;
                if (! va::finite2 (w[j])) { const int q0 = s.quality; s = S {}; s.quality = q0; s.circuit = circuit; w[j] = D2(); }
                if (mix < 1.0) w[j] = dry * D2 (1.0 - mix) + w[j] * D2 (mix);
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                for (int j = 0; j < m; ++j) a[ch][j] = (float) w[j][ch];
                SG_OUT (0, ch)[i] = (float) (s.dc[ch].run (s.os[ch].down<false> (lane, a[ch]), pole) * og);
            }
        }
    }
};

//==============================================================================
// Delay
// transparent safety limiter: exactly linear up to full scale (no harmonics, so no aliasing at normal levels), smooth above
static inline float kneeLimit (float x) noexcept
{
    const float a = std::abs (x);
    if (a <= 1.0f) return x;                                   // exactly linear up to full scale
    const float y = 1.0f + 0.25f * std::tanh ((a - 1.0f) * 4.0f);   // smooth, bounded at +2 dB
    return x < 0.0f ? -y : y;
}

struct DelayNode : Node
{
    enum { stereoTiming = 14, rightTime, rightSync, rightDivision, rightFeedback };
    static constexpr float maxDelaySeconds = 6.0f;
    size_t safetyMemoryBytes (int voices, float rate) const noexcept override
    {
        size_t length = 1;
        while (length < size_t (rate * maxDelaySeconds) + 16) length <<= 1;
        return length * 2 * sizeof (float) * size_t (std::clamp (voices, 1, kMaxVoices));
    }
    float silentTailSeconds() const noexcept override { return maxDelaySeconds + 0.1f; }
    explicit DelayNode (const NodeSpec& sp) : Node (sp) { fm.bind (sp); }
    FMSlot fm;
    struct S
    {
        struct Tap { float time = 0, previous = 0, fade = 1; };
        DelayLine dl[2];
        fxpro::BQ lp[2], hp[2];
        Tap taps[2];
        float damping = -1.0f, lowCut = -1.0f;
        float lfo = 0, mix = 0, width = 1, offset = 0, cross = 0;
    };
    VoiceSlots<S> st;
    void prepare (float s) override
    {
        Node::prepare (s);
        st.clear();
        reserveVoices (voiceReserve);
    }
    void reserveVoices (int n) override
    {
        const float rate = sr;
        st.ensure (n, [rate] (S& v, int) { for (auto& d : v.dl) d.resize ((int) (rate * maxDelaySeconds) + 8); });
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto* sp_ = st.get (c.voice);
        if (sp_ == nullptr) { for (int ch = 0; ch < 2; ++ch) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (0, ch)); return; }
        auto& s = *sp_;
        const bool sync = pi (1) == 1;
        const double bpm = c.gi != nullptr && c.gi->bpm > 0.0 ? c.gi->bpm : 120.0;
        const float syncMs = (float) (60000.0 / bpm * kBeats[std::clamp (pi (2), 0, 12)]);
        const bool pingPong = pi (4) == 1;
        const bool split = pi (stereoTiming) == 1;
        const bool syncRight = pi (rightSync) == 1;
        const float rightSyncMs = (float) (60000.0 / bpm * kBeats[std::clamp (pi (rightDivision), 0, 12)]);
        const float rightFb = p (rightFeedback);
        const float damping = p (5), lowCut = p (6);
        if (s.damping != damping || s.lowCut != lowCut)
        {
            s.damping = damping;
            s.lowCut = lowCut;
            for (int ch = 0; ch < 2; ++ch)
            {
                s.lp[ch].lowpass (pitchToFreq (damping), 0.70710678, c.sr);
                s.hp[ch].highpass (pitchToFreq (lowCut), 0.70710678, c.sr);
            }
        }
        const float modRate = p (7), modDepth = p (8) * 0.001f * c.sr, mix = p (9), width = p (10);
        const float offsetR = p (11);
        const float maxD = std::min (c.sr * maxDelaySeconds, (float) s.dl[0].capacity() - 8.0f);
        const float smoothing = 1.0f - std::exp (-1.0f / (0.022f * c.sr));
        const float fadeStep = 1.0f / (0.035f * c.sr);
        const auto* timeInput = SG_IN (1, 0);
        const float fmAmount = fm.active() ? p (fm.amt) * 0.25f : 0.0f;
        const int fmMode = fm.active() ? pi (fm.mode) : 0;
        const bool timeModulated = fmAmount != 0.0f || timeInput[0] != timeInput[c.n / 2] || timeInput[0] != timeInput[c.n - 1];
        const float rightFreeMs = p (rightTime);
        for (int i = 0; i < c.n; ++i)
        {
            float targetMs = sync ? syncMs : SG_IN (1, 0)[i];
            if (fmAmount != 0.0f) targetMs = std::abs (fmFreq (targetMs, SG_IN (fm.port, 0)[i], fmAmount, fmMode));
            const float targetD = clampf (targetMs * 0.001f * c.sr, 2.0f, maxD);
            if (s.taps[0].time == 0.0f)
            {
                s.mix = mix; s.width = width; s.offset = offsetR; s.cross = pingPong ? 1.0f : 0.0f;
            }
            const float targetRight = split ? clampf ((syncRight ? rightSyncMs : rightFreeMs) * 0.001f * c.sr, 2.0f, maxD)
                                            : clampf (targetD * (1.0f + s.offset), 2.0f, maxD);
            s.mix += (mix - s.mix) * smoothing;
            s.width += (width - s.width) * smoothing;
            s.offset += (offsetR - s.offset) * smoothing;
            s.cross += ((pingPong ? 1.0f : 0.0f) - s.cross) * smoothing;
            s.lfo += modRate / c.sr; if (s.lfo >= 1.0f) s.lfo -= 1.0f;
            const float m = modDepth != 0.0f ? std::sin (s.lfo * kTwoPi) * modDepth : 0.0f;
            const float fb = clampf (SG_IN (2, 0)[i], 0.0f, 1.1f);
            const auto read = [&] (int ch, float target, bool crossfade)
            {
                auto& tap = s.taps[ch];
                if (tap.time == 0.0f) tap.time = tap.previous = target;
                if (crossfade && tap.fade >= 1.0f && std::abs (target - tap.time) > 0.020f * c.sr)
                {
                    tap.previous = tap.time;
                    tap.time = target;
                    tap.fade = 0.0f;
                }
                else tap.time += (target - tap.time) * smoothing;
                const float modulation = ch == 0 ? m : -m;
                const float now = s.dl[ch].readCubic (clampf (tap.time + modulation, 2.0f, maxD));
                if (tap.fade >= 1.0f) return now;
                const float blend = tap.fade * tap.fade * (3.0f - 2.0f * tap.fade);
                tap.fade = std::min (1.0f, tap.fade + fadeStep);
                const float old = s.dl[ch].readCubic (clampf (tap.previous + modulation, 2.0f, maxD));
                return old + (now - old) * blend;
            };
            const float wl = read (0, targetD, sync || ! timeModulated);
            const float wr = read (1, targetRight, split || sync || ! timeModulated);
            const float loopL = (float) s.hp[0].tick (s.lp[0].tick (wl));
            const float loopR = (float) s.hp[1].tick (s.lp[1].tick (wr));
            const float xl = SG_IN (0, 0)[i], xr = SG_IN (0, 1)[i];
            const float fbR = split ? rightFb : fb;
            const float mono = (xl + xr) * 0.5f;
            s.dl[0].push (kneeLimit (xl + (mono - xl) * s.cross + loopL * fb * (1.0f - s.cross) + loopR * fbR * s.cross));
            s.dl[1].push (kneeLimit (xr * (1.0f - s.cross) + loopR * fbR * (1.0f - s.cross) + loopL * fb * s.cross));
            const float mid = (wl + wr) * 0.5f, side = (wl - wr) * 0.5f * s.width;
            SG_OUT (0, 0)[i] = xl * (1.0f - s.mix) + (mid + side) * s.mix;
            SG_OUT (0, 1)[i] = xr * (1.0f - s.mix) + (mid - side) * s.mix;
        }
    }
};

//==============================================================================
// Chorus / Flanger
struct ModDelayNode : Node
{
    using Node::Node;
    bool flanger = false;
    struct S { DelayLine dl[2]; float ph = 0; float fbs[2] {}; };
    std::vector<S> st;
    void prepare (float s) override
    {
        Node::prepare (s);
        st.assign (kMaxVoices, S {});
        for (auto& v : st) for (auto& d : v.dl) d.resize ((int) (s * 0.06f));
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) c.voice];
        const float rate = p (0), depth = p (1), mix = p (3), fb = flanger ? p (4) : p (4) * 0.5f;
        const float baseMs = flanger ? p (2) : p (2);
        const int nv = flanger ? 1 : 3;
        for (int i = 0; i < c.n; ++i)
        {
            s.ph += clampf (SG_IN (1, 0)[i], 0.0f, 20000.0f) / c.sr; s.ph -= std::floor (s.ph);
            float wet[2] = { 0, 0 };
            for (int ch = 0; ch < 2; ++ch)
            {
                float acc = 0;
                for (int v = 0; v < nv; ++v)
                {
                    const float phase = s.ph + (float) v / (float) nv + (ch ? 0.25f : 0.0f);
                    const float lfo = 0.5f + 0.5f * std::sin (phase * kTwoPi);
                    const float ms = flanger ? baseMs * (0.05f + lfo * depth * 0.95f) + 0.1f : baseMs + lfo * depth * 6.0f;
                    acc += s.dl[ch].readCubic (ms * 0.001f * c.sr);
                }
                wet[ch] = acc / (float) nv;
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = SG_IN (0, ch)[i];
                s.dl[ch].push (x + wet[ch] * fb);
                SG_OUT (0, ch)[i] = x * (1.0f - mix) + wet[ch] * mix;
            }
            (void) rate;
        }
    }
};
struct ChorusNode : ModDelayNode { ChorusNode (const NodeSpec& s) : ModDelayNode (s) { flanger = false; } };
struct FlangerNode : ModDelayNode { FlangerNode (const NodeSpec& s) : ModDelayNode (s) { flanger = true; } };

//==============================================================================
// Phaser (first-order allpass cascade)
struct PhaserNode : Node
{
    using Node::Node;
    struct S { float z[2][12] {}; float ph = 0; float last[2] {}; };
    S st[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int stages = std::clamp (pi (1) * 2, 2, 12);
        const float lo = p (3), hi = p (4), fb = p (5), mix = p (6), spread = p (7);
        for (int i = 0; i < c.n; ++i)
        {
            s.ph += clampf (SG_IN (1, 0)[i], 0.0f, 20000.0f) / c.sr; s.ph -= std::floor (s.ph);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float lfo = 0.5f + 0.5f * std::sin ((s.ph + (ch ? spread : 0.0f)) * kTwoPi);
                const float f = pitchToFreq (lo + (hi - lo) * lfo);
                const float t = fastTan (kPi * clampf (f, 1.0f, c.sr * 0.45f) / c.sr);
                const float a = (t - 1.0f) / (t + 1.0f);
                float x = SG_IN (0, ch)[i] + s.last[ch] * fb;
                for (int k = 0; k < stages; ++k)
                {
                    const float y = a * x + s.z[ch][k];
                    s.z[ch][k] = x - a * y;
                    x = y;
                }
                s.last[ch] = x;
                SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * (1.0f - mix) + x * mix;
            }
        }
    }
};

//==============================================================================
// FDN reverb
//==============================================================================
// Dynamics
struct CompressorNode : Node
{
    using Node::Node;
    enum { detectorHighPass = 12, deltaMonitor, softClip, lookaheadParam = 18, linkParam = 19, engineParam = 20 };
    static constexpr int kLook = 1024;                 // v51 look-ahead line (10 ms up to ~100 kHz)
    struct S
    {
        float env = 0.0f, grDb = 0.0f;
        int previousDetector = -1;
        double g1 = 1.0, g2 = 1.0;
        float fb[2] {}, hpIn[2] {}, hpOut[2] {}, hfIn[2] {}, hfOut[2] {};
        float curvePrev[2] {}, dcX[2] {}, dcY[2] {};
        float detectorLow[2] {}, clipPrevious[2] {};
        float highPassBlend = 0.0f, deltaBlend = 0.0f, clipAmount = 0.0f;
        float inputEnergy = 0.0f, reducedEnergy = 0.0f, autoGainDb = 0.0f, autoGainTargetDb = 0.0f;
        float programEnergy = 0.0f, peakMemory = 0.0f, loudnessPower = 0.0f, ratio = 0.0f;
        // v51 modern engine: per-channel log-domain gain smoothing (smooth decoupled branching), stereo link, look-ahead
        float yDb[3] {}, pw[2] {};
        float mixS = -1.0f, makeupS = -1.0f;              // v51: smoothed Mix / Makeup (no zipper clicks)
        double gm1[2] { 1.0, 1.0 }, gm2[2] { 1.0, 1.0 };
        float look[2][kLook] {};
        int lookPos = 0;
    };
    S st[kMaxVoices] {};
    std::atomic<float> meterIn { 0.0f }, meterOut { 0.0f }, meterGain { 0.0f };
    // v61 Engine = Spectral: 1024 independent, program- and material-dependent bands (Core/SGSpectralComp.h)
    SpectralCompressor spec;
    float specMix = -1.0f, specMakeup = 1.0f;
    void prepare (float s2) override { Node::prepare (s2); spec.prepare(); }
    float latencySamples() const override
    {
        if (pi (engineParam) == 2) return (float) SpectralCompressor::N;
        return std::round (clampf (p (lookaheadParam), 0.0f, 10.0f) * 0.001f * (float) sr);
    }
    void processSpectral (const Ctx& c, const float* const* in, float* const* out)
    {
        if (! spec.ready) spec.prepare();
        SpectralCompressor::Params P;
        P.thr = p (0); P.ratio = std::max (1.0f, p (1)); P.attackMs = p (2); P.releaseMs = p (3); P.knee = p (4);
        P.range = p (dynamics::rangeParam); P.style = pi (9); P.adaptive = clampf (p (21) * 0.01f, 0.0f, 1.0f);
        const float mixT = p (6), mkT = dbToGain (p (5));
        if (specMix < 0.0f) { specMix = mixT; specMakeup = mkT; }
        const float sm = 1.0f - std::exp (-1.0f / (0.01f * c.sr));
        const bool delta = pi (deltaMonitor) == 1;
        float inPk = 0, outPk = 0;
        for (int i = 0; i < c.n; ++i)
        {
            specMix += (mixT - specMix) * sm; specMakeup += (mkT - specMakeup) * sm;
            float l = in[0][i], r = in[1][i];
            const float dl = spec.ring[0][(size_t) spec.w], dr = spec.ring[1][(size_t) spec.w];   // the input N samples ago (aligned dry)
            inPk = std::max ({ inPk, std::abs (l), std::abs (r) });
            spec.tick (l, r, P, c.sr);
            const float wl = l * specMakeup, wr = r * specMakeup;
            float yl = dl + (wl - dl) * specMix, yr = dr + (wr - dr) * specMix;
            if (delta) { yl = (dl - l) * specMix; yr = (dr - r) * specMix; }
            out[0][i] = yl; out[1][i] = yr;
            outPk = std::max ({ outPk, std::abs (yl), std::abs (yr) });
            if (out[2] != nullptr) out[2][i] = out[3][i] = -spec.lastGr;
        }
        meterIn.store (inPk); meterOut.store (outPk); meterGain.store (spec.lastGr);
        displayValue.store (-spec.lastGr, std::memory_order_relaxed);
    }
    DynamicsMeter dynamicsMeter() const noexcept override
    {
        return { meterIn.load (std::memory_order_relaxed), meterOut.load (std::memory_order_relaxed),
                 meterGain.load (std::memory_order_relaxed) };
    }
    static float clipOutput (float sample, float& previous, float amount) noexcept
    {
        const double x = sample, old = previous;
        previous = sample;
        if (amount <= 1.0e-5f) return sample;
        const double ceiling = 1.0 - 0.5 * amount;
        const double knee = 0.25 * ceiling;
        const double lower = ceiling - knee, upper = ceiling + knee;
        if (std::max (std::abs (x), std::abs (old)) <= lower) return sample;
        const auto integral = [=] (double v)
        {
            const double a = std::abs (v);
            const double b = std::min (a, upper);
            const double t = std::max (0.0, b - lower);
            return 0.5 * b * b - t * t * t / (12.0 * knee) + ceiling * std::max (0.0, a - upper);
        };
        const double step = x - old;
        double clipped;
        if (std::abs (step) > 1.0e-5) clipped = (integral (x) - integral (old)) / step;
        else
        {
            const double mid = (x + old) * 0.5, magnitude = std::abs (mid);
            const double t = std::max (0.0, magnitude - lower);
            clipped = std::copysign (magnitude >= upper ? ceiling : magnitude - t * t / (4.0 * knee), mid);
        }
        // Apply only the antialiased nonlinear part, preserving the linear path's phase.
        return (float) (x + amount * (clipped - 0.5 * (x + old)));
    }
    static double logCosh (double x) noexcept
    {
        const double a = std::abs (x);
        return a + std::log1p (std::exp (-2.0 * a)) - 0.6931471805599453;
    }
    static float antiAliasedCircuit (float x, float& previous, float drive, float norm, float even) noexcept
    {
        const double k = (double) drive, a = (double) even;
        auto primitive = [k, norm, a] (double v) noexcept
        {
            const double t = std::tanh (k * v);
            return (double) norm * logCosh (k * v) / k + a * (v - t / k);
        };
        const double delta = (double) x - (double) previous;
        double y;
        if (std::abs (delta) < 1.0e-5)
        {
            const double t = std::tanh (k * ((double) x + previous) * 0.5);
            y = (double) norm * t + a * t * t;
        }
        else y = (primitive (x) - primitive (previous)) / delta;
        previous = x;
        return (float) y;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (pi (engineParam) == 2) { processSpectral (c, in, out); return; }
        auto& s = st[c.voice];
        const float thr = p (0), ratio = std::max (1.0f, p (1));
        const double gs = 1.0 - std::exp (-2.0 * kPiD * 1200.0 / c.sr);
        const int mode = pi (dynamics::modeParam);
        const float range = p (dynamics::rangeParam);
        const int style = pi (9), topology = pi (10), detector = mode == dynamics::Limit ? 0 : pi (8);
        const bool grip = style == dynamics::ironGrip, summit = style == dynamics::clearSummit;
        const int gripHarmonics = grip ? pi (dynamics::gripHarmonicsParam) : 0;
        if (s.previousDetector >= 0 && (s.previousDetector == 0) != (detector == 0))
            s.env = detector == 0 ? std::sqrt (std::max (s.env, 0.0f)) : s.env * s.env;
        if (detector == 2 && s.previousDetector != 2) s.loudnessPower = s.env;
        s.previousDetector = detector;
        const bool autoGain = pi (11) != 0 && (mode == dynamics::Compress || mode == dynamics::Limit);
        const float knee = p (4), makeupTarget = dbToGain (p (5)), mixTarget = p (6);
        const bool side = pi (7) == 1;
        const float sampleRate = std::max (1.0f, c.sr);
        const float detectorHz = clampf (p (detectorHighPass), 0.0f, 200.0f);
        const float detectorFilter = 1.0f - std::exp (-kTwoPi * std::max (detectorHz, 5.0f) / sampleRate);
        const float hpTarget = detectorHz > 0.0f ? 1.0f : 0.0f;
        const float deltaTarget = pi (deltaMonitor) != 0 ? 1.0f : 0.0f;
        const float clipTarget = clampf (p (softClip) * 0.01f, 0.0f, 1.0f);
        const float controlSmoothing = 1.0f - std::exp (-1.0f / (0.008f * sampleRate));
        const float hpA = std::exp (-2.0f * (float) kPiD * 38.0f / sampleRate);
        const float hfA = std::exp (-2.0f * (float) kPiD * 1681.0f / sampleRate);
        const float energyA = 1.0f - std::exp (-1.0f / (0.4f * sampleRate));
        const float agAttack = 1.0f - std::exp (-1.0f / (0.08f * sampleRate));
        const float agRelease = 1.0f - std::exp (-1.0f / (0.045f * sampleRate));
        float attackMs = p (2), releaseMs = p (3);
        if (style == 1) { attackMs *= 0.72f; releaseMs *= 0.82f; }
        else if (style == 2) { attackMs *= 0.55f; releaseMs *= 0.7f; }
        else if (style == 3) { attackMs *= 1.8f; releaseMs *= 1.9f; }
        else if (style == 4) { attackMs *= 2.2f; releaseMs *= 2.8f; }
        else if (style == 5) { attackMs *= 1.35f; releaseMs *= 1.5f; }
        else if (grip)
        {
            const float crush = clampf ((ratio - 8.0f) / 12.0f, 0.0f, 1.0f);
            attackMs *= 0.68f - 0.33f * crush;
            releaseMs *= 1.0f + 0.8f * crush;
        }
        else if (summit)
        {
            attackMs *= 1.25f;
            releaseMs *= 1.35f;
        }
        const auto step = [sampleRate] (float ms)
        {
            return 1.0f - std::exp (-1.0f / (ms * 0.001f * sampleRate));
        };
        const float fastAttack = step (std::max (0.25f, attackMs * 0.65f));
        const float slowAttack = step (std::max (0.6f, attackMs * 1.6f));
        // Slow the fast path enough to reduce bass-cycle tracking, and recover
        // more gradually after sustained or deep gain reduction.
        const float fastRelease = step (std::max (30.0f, releaseMs));
        const float slowRelease = step (std::max (125.0f, releaseMs * 2.8f));
        const float programStep = step (75.0f), peakDecay = step (18.0f);
        const float summitFastAttack = step (std::max (0.18f, attackMs * 0.22f));
        const float circuitDrive = gripHarmonics == 2 ? 1.45f : gripHarmonics == 1 ? 0.72f
            : style == 2 ? 1.24f : style == 5 ? 1.12f : style == 3 ? 1.04f : 1.08f;
        const float circuitNorm = grip ? 1.0f / circuitDrive : 1.0f / std::tanh (circuitDrive);
        const float circuitEven = gripHarmonics == 1 ? 0.075f
            : style == 1 ? 0.025f : style == 3 ? 0.018f : style == 5 ? 0.045f : 0.0f;
        const bool colour = gripHarmonics != 0 || style == 1 || style == 2 || style == 3 || style == 5;
        if (s.ratio == 0.0f) s.ratio = ratio;
        // v51 modern engine (default): log-domain smooth decoupled branching per channel (Giannoulis, Massberg & Reiss,
        // JAES 2012) with the adaptive attack / program-dependent release above, stereo link and look-ahead.
        // Feedforward Compress / Peak Limit only; the other modes and Feedback keep the classic detector.
        const bool modern = pi (engineParam) == 1 && topology == 0 && (mode == dynamics::Compress || mode == dynamics::Limit);
        const float link = clampf (p (linkParam) * 0.01f, 0.0f, 1.0f);
        const int look = std::clamp ((int) std::round (clampf (p (lookaheadParam), 0.0f, 10.0f) * 0.001f * sampleRate), 0, kLook - 1);
        const float rmsA = 1.0f - std::exp (-1.0f / (0.010f * sampleRate));
        float inputPeak = 0.0f, outputPeak = 0.0f;
        if (s.mixS < 0.0f) s.mixS = mixTarget;
        if (s.makeupS < 0.0f) s.makeupS = makeupTarget;
        for (int i = 0; i < c.n; ++i)
        {
            s.mixS += (mixTarget - s.mixS) * controlSmoothing;
            s.makeupS += (makeupTarget - s.makeupS) * controlSmoothing;
            const float mix = s.mixS, makeup = s.makeupS;
            const float xl0 = SG_IN (0, 0)[i], xr0 = SG_IN (0, 1)[i];
            // look-ahead: the detector hears the input now, the audio path a few ms later
            s.look[0][s.lookPos] = xl0; s.look[1][s.lookPos] = xr0;
            const int rd = (s.lookPos - look + kLook) % kLook;
            const float xl = look > 0 ? s.look[0][rd] : xl0, xr = look > 0 ? s.look[1][rd] : xr0;
            s.lookPos = (s.lookPos + 1) % kLook;
            inputPeak = std::max ({ inputPeak, std::abs (xl), std::abs (xr) });
            float dl = topology == 1 ? s.fb[0] : (side ? SG_IN (1, 0)[i] : xl0);
            float dr = topology == 1 ? s.fb[1] : (side ? SG_IN (1, 1)[i] : xr0);
            s.highPassBlend += (hpTarget - s.highPassBlend) * controlSmoothing;
            s.detectorLow[0] += (dl - s.detectorLow[0]) * detectorFilter;
            s.detectorLow[1] += (dr - s.detectorLow[1]) * detectorFilter;
            dl -= s.detectorLow[0] * s.highPassBlend;
            dr -= s.detectorLow[1] * s.highPassBlend;
            float detectorPower = 0.5f * (dl * dl + dr * dr);
            const float peak = std::max (std::abs (dl), std::abs (dr));
            s.programEnergy += (detectorPower - s.programEnergy) * programStep;
            s.peakMemory = std::max (peak, s.peakMemory * (1.0f - peakDecay));
            const float transient = clampf ((detectorPower - 1.5f * s.programEnergy)
                                           / (detectorPower + s.programEnergy + 1.0e-12f), 0.0f, 1.0f);
            const float sustained = clampf (s.programEnergy / (s.peakMemory * s.peakMemory + 1.0e-12f), 0.0f, 1.0f);
            const float recovery = clampf (sustained + std::max (0.0f, -s.grDb) * (1.0f / 30.0f), 0.0f, 1.0f);
            float att = slowAttack + (fastAttack - slowAttack) * transient;
            if (summit)
            {
                const float fastBlend = clampf ((transient - 0.28f) * 1.8f, 0.0f, 1.0f);
                att += (summitFastAttack - att) * fastBlend * fastBlend;
            }
            const float rel = fastRelease + (slowRelease - fastRelease) * recovery;
            if (detector == 0)
            {
                const float level = std::max (peak, s.peakMemory);
                s.env += (level - s.env) * (level > s.env ? att : rel);
            }
            else
            {
                if (detector == 2)
                {
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        const float x = ch == 0 ? dl : dr;
                        float& hpX = s.hpIn[ch]; float& hpY = s.hpOut[ch];
                        const float hp = hpA * (hpY + x - hpX); hpX = x; hpY = hp;
                        float& hfX = s.hfIn[ch]; float& hfY = s.hfOut[ch];
                        const float low = (1.0f - hfA) * hp + hfA * hfY; hfY = low; hfX = hp;
                        const float weighted = hp + 0.5f * (hp - low); // lightweight K-weighting presence shelf
                        if (ch == 0) dl = weighted; else dr = weighted;
                    }
                    detectorPower = 0.5f * (dl * dl + dr * dr);
                }
                if (detector == 2)
                {
                    s.loudnessPower += (detectorPower - s.loudnessPower) * energyA;
                    detectorPower = s.loudnessPower;
                }
                s.env += (detectorPower - s.env) * (detectorPower > s.env ? att : rel);
            }
            const float detectorLevel = detector == 0 ? s.env : std::sqrt (std::max (s.env, 0.0f));
            // LUFS mode uses a K-weighted 400 ms short-term energy estimate (not gated integrated loudness).
            const float levDb = detector == 2 ? (10.0f * std::log10 (std::max (s.env, 1.0e-12f)) - 0.691f)
                                                : gainToDb (detectorLevel);
            s.ratio += (ratio - s.ratio) * controlSmoothing;
            const float gainDb = dynamics::gainDb (levDb, thr, s.ratio, knee, style, mode, range);
            float gnL, gnR;                                  // dynamics gain per channel (no makeup)
            if (modern)
            {
                float lv[3];
                if (detector == 2) lv[0] = lv[1] = lv[2] = levDb;
                else if (detector == 1)
                {
                    s.pw[0] += (dl * dl - s.pw[0]) * rmsA; s.pw[1] += (dr * dr - s.pw[1]) * rmsA;
                    lv[0] = 10.0f * std::log10 (std::max (s.pw[0], 1.0e-12f)); lv[1] = 10.0f * std::log10 (std::max (s.pw[1], 1.0e-12f));
                    lv[2] = 10.0f * std::log10 (std::max (0.5f * (s.pw[0] + s.pw[1]), 1.0e-12f));
                }
                else { lv[0] = gainToDb (std::abs (dl)); lv[1] = gainToDb (std::abs (dr)); lv[2] = std::max (lv[0], lv[1]); }
                for (int k = 0; k < 3; ++k)
                {
                    const float gc = k == 2 ? gainDb : dynamics::gainDb (lv[k], thr, s.ratio, knee, style, mode, range);
                    // more reduction: attack; recovering: (program-dependent) release - in dB, so the release is
                    // equally smooth for 1 dB and 20 dB of gain reduction
                    s.yDb[k] += (gc - s.yDb[k]) * (gc < s.yDb[k] ? att : rel);
                }
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float dbv = link * s.yDb[2] + (1.0f - link) * s.yDb[ch];
                    s.gm1[ch] += ((double) dbToGain (dbv) - s.gm1[ch]) * gs; s.gm2[ch] += (s.gm1[ch] - s.gm2[ch]) * gs;
                }
                gnL = (float) s.gm2[0]; gnR = (float) s.gm2[1];
                s.g1 = s.g2 = 0.5 * (s.gm2[0] + s.gm2[1]);
            }
            else
            {
                s.g1 += ((double) dbToGain (gainDb) - s.g1) * gs; s.g2 += (s.g1 - s.g2) * gs;
                gnL = gnR = (float) s.g2;
                s.gm1[0] = s.gm1[1] = s.gm2[0] = s.gm2[1] = s.g2;
                s.yDb[0] = s.yDb[1] = s.yDb[2] = gainToDb ((float) s.g2);
            }
            s.grDb = gainToDb (std::min (gnL, gnR) > 0.0f && std::max (gnL, gnR) <= 1.0f ? std::min (gnL, gnR) : (float) s.g2);
            float wetL = xl * gnL * makeup, wetR = xr * gnR * makeup;
            if (colour)
            {
                for (int ch = 0; ch < 2; ++ch)
                {
                    float& wet = ch == 0 ? wetL : wetR;
                    const float linearAverage = 0.5f * (wet + s.curvePrev[ch]);
                    const float shaped = antiAliasedCircuit (wet, s.curvePrev[ch], circuitDrive, circuitNorm, circuitEven);
                    // Keep the linear part aligned with the dry path in parallel mode.
                    wet = grip ? wet + (shaped - linearAverage) : shaped;
                }
                // The even-order circuit curves create a small DC component.
                // Remove it from the processed branch before the dry/wet mix.
                if (circuitEven > 0.0f)
                for (int ch = 0; ch < 2; ++ch)
                {
                    float& wet = ch == 0 ? wetL : wetR;
                    const float dc = wet - s.dcX[ch] + 0.9995f * s.dcY[ch];
                    s.dcX[ch] = wet; s.dcY[ch] = dc; wet = dc;
                }
            }
            else
            {
                // Keep the ADAA history current so switching into a nonlinear
                // circuit does not start from an artificial zero sample.
                s.curvePrev[0] = wetL; s.curvePrev[1] = wetR;
            }
            const float mixedL = xl * (1.0f - mix) + wetL * mix;
            const float mixedR = xr * (1.0f - mix) + wetR * mix;
            const float dryPower = 0.5f * (xl * xl + xr * xr);
            const float mixedDynamicsGain = (1.0f - mix) + mix * (float) s.g2;
            s.inputEnergy += (dryPower - s.inputEnergy) * energyA;
            s.reducedEnergy += (dryPower * mixedDynamicsGain * mixedDynamicsGain - s.reducedEnergy) * energyA;
            if ((i & 15) == 0)
                s.autoGainTargetDb = autoGain && s.inputEnergy > 1.0e-10f && s.reducedEnergy > 1.0e-10f
                                   ? std::clamp (10.0f * std::log10 (s.inputEnergy / s.reducedEnergy), 0.0f, 18.0f) : 0.0f;
            // Stale RMS history must never boost more than the gain currently being removed.
            const float compensationLimit = autoGain ? std::max (0.0f, -gainToDb (mixedDynamicsGain)) : 0.0f;
            s.autoGainTargetDb = std::min (s.autoGainTargetDb, compensationLimit);
            s.autoGainDb += (s.autoGainTargetDb - s.autoGainDb) * (s.autoGainTargetDb > s.autoGainDb ? agAttack : agRelease);
            s.autoGainDb = std::min (s.autoGainDb, compensationLimit);
            const float autoG = dbToGain (s.autoGainDb);
            const float outL = mixedL * autoG, outR = mixedR * autoG;
            s.fb[0] = xl * gnL; s.fb[1] = xr * gnR;
            s.deltaBlend += (deltaTarget - s.deltaBlend) * controlSmoothing;
            s.clipAmount += (clipTarget - s.clipAmount) * controlSmoothing;
            const float removedL = (1.0f - gnL) * mix, removedR = (1.0f - gnR) * mix;
            const float clippedL = clipOutput (outL, s.clipPrevious[0], s.clipAmount);
            const float clippedR = clipOutput (outR, s.clipPrevious[1], s.clipAmount);
            SG_OUT (0, 0)[i] = clippedL + (xl * removedL - clippedL) * s.deltaBlend;
            SG_OUT (0, 1)[i] = clippedR + (xr * removedR - clippedR) * s.deltaBlend;
            outputPeak = std::max ({ outputPeak, std::abs (SG_OUT (0, 0)[i]), std::abs (SG_OUT (0, 1)[i]) });
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = std::max (0.0f, -s.grDb);
        }
        displayValue.store (std::max (0.0f, -s.grDb), std::memory_order_relaxed);
        if (c.voice == 0)
        {
            meterIn.store (inputPeak, std::memory_order_relaxed);
            meterOut.store (outputPeak, std::memory_order_relaxed);
            meterGain.store (s.grDb, std::memory_order_relaxed);
        }
    }
};

//==============================================================================
// Three-band upward/downward compressor. Crossover bands are complementary
// one-pole splits, so they sum exactly to the input before dynamics gain.
struct MultibandCompressorNode : Node
{
    using Node::Node;
    struct S
    {
        OnePoleLP low[2], belowHigh[2];
        double env[3] {}, gain[3] { 1.0, 1.0, 1.0 };
    };
    S st[kMaxVoices] {};

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (c.n <= 0) return;
        auto& s = st[std::clamp (c.voice, 0, kMaxVoices - 1)];
        const float time = std::clamp (SG_IN (2, 0)[c.n - 1], 0.05f, 10.0f);
        const float inGain = dbToGain (p (2)), outGain = dbToGain (p (3));
        const float bandDepth[3] { p (4), p (5), p (6) };
        const float aLow = 1.0f - std::exp (-kTwoPi * 180.0f / c.sr);
        const float aHigh = 1.0f - std::exp (-kTwoPi * 2800.0f / c.sr);
        const double attack = 1.0 - std::exp (-1.0 / (0.001 * time * c.sr));
        const double release = 1.0 - std::exp (-1.0 / (0.08 * time * c.sr));
        const double gainSmooth = 1.0 - std::exp (-(2.0 * kPiD) * 1300.0 / c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            const float amount = clampf (SG_IN (1, 0)[i], 0.0f, 1.0f);
            float bands[2][3];
            float detector[3] {};
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = SG_IN (0, ch)[i] * inGain;
                const float low = s.low[ch].tick (x, aLow);
                const float lowAndMid = s.belowHigh[ch].tick (x, aHigh);
                bands[ch][0] = low;
                bands[ch][1] = lowAndMid - low;
                bands[ch][2] = x - lowAndMid;
                for (int b = 0; b < 3; ++b) detector[b] = std::max (detector[b], bands[ch][b] * bands[ch][b]);
            }
            float gdb[3];
            for (int b = 0; b < 3; ++b)
            {
                s.env[b] += (detector[b] - s.env[b]) * (detector[b] > s.env[b] ? attack : release);
                const float levelDb = 10.0f * std::log10 ((float) s.env[b] + 1.0e-12f);
                // Parallel upward and downward compression around -24 dB.
                const float curveDb = levelDb < -24.0f ? std::min (12.0f, (-24.0f - levelDb) * 0.75f)
                                                        : std::max (-24.0f, (-24.0f - levelDb) * 0.75f);
                gdb[b] = clampf (curveDb * bandDepth[b], -24.0f, 12.0f);
                const double target = dbToGain (gdb[b]);
                s.gain[b] += (target - s.gain[b]) * gainSmooth;
            }
            const float gr = amount * (gdb[0] + gdb[1] + gdb[2]) / 3.0f;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float wet = bands[ch][0] * (float) s.gain[0] + bands[ch][1] * (float) s.gain[1] + bands[ch][2] * (float) s.gain[2];
                SG_OUT (0, ch)[i] = (SG_IN (0, ch)[i] * (1.0f - amount) + wet * amount) * outGain;
                SG_OUT (1, ch)[i] = gr;
            }
        }
        const double minGain = std::min ({ s.gain[0], s.gain[1], s.gain[2] });
        displayValue.store (minGain < 1.0 ? -gainToDb ((float) minGain) : 0.0f, std::memory_order_relaxed);
    }
};

//==============================================================================
// Tempo-locked volume envelope with an editable, safely published curve table.
struct VolumeShaperNode : Node, CurveHost
{
    using Node::Node;
    struct V { double phase = 0.0, g1 = 0.0, g2 = 0.0; bool init = false; };
    V st[kMaxVoices] {};
    CurveSet<1> curves;
    std::atomic<float> head { 0.0f };

    explicit VolumeShaperNode (const NodeSpec& sp) : Node (sp)
    {
        curves.ui[0].pts = { { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
        curves.ui[0].sanitize(); curves.publish (0);
    }
    void beginBlock (const GlobalInfo&) override { curves.acquireAll(); }
    void collectGarbage() override { curves.collect(); }
    void noteOn (int voice, const VoiceInfo&) override
    {
        if (pi (3) == 1 && voice >= 0 && voice < kMaxVoices) st[voice].phase = 0.0;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (c.n <= 0) return;
        auto& v = st[std::clamp (c.voice, 0, kMaxVoices - 1)];
        const bool tempo = pi (1) != 0, noteReset = pi (3) != 0;
        const int division = std::clamp (pi (2), 0, (int) (sizeof (kBeats) / sizeof (kBeats[0])) - 1);
        const double beats = kBeats[division];
        const double bpm = std::max (1.0, c.gi->bpm);
        const double step = tempo ? bpm / (60.0 * beats * c.sr) : 0.0;
        const float offset = p (4);
        const double gain0 = dbGain (smoothStart (6)), gain1 = dbGain (smoothEnd (6));
        // Smooth: two equal low-passes round off the jumps of a drawn curve (they clicked before V29.36)
        const double ms = p (7), k = ms < 0.01 ? 1.0 : -std::expm1 (-1.0 / (ms * 0.001 * 0.3 * c.sr));
        const auto* table = curves.cur[0];
        double phase = v.phase;
        for (int i = 0; i < c.n; ++i)
        {
            double ph = tempo && ! noteReset
                      ? (c.gi->ppq + bpm / (60.0 * c.sr) * (double) i) / beats + offset
                      : phase + offset;
            ph -= std::floor (ph);
            const float env = table != nullptr ? table->read ((float) ph) : 1.0f;
            const float depth = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f);
            const double target = 1.0 - depth + (double) depth * env;
            if (! v.init) { v.init = true; v.g1 = v.g2 = target; }
            v.g1 += (target - v.g1) * k; v.g2 += (v.g1 - v.g2) * k;
            const double amp = v.g2 * (gain0 + (gain1 - gain0) * (i + 1) / c.n);
            for (int ch = 0; ch < 2; ++ch)
            {
                SG_OUT (0, ch)[i] = (float) (SG_IN (0, ch)[i] * amp);
                SG_OUT (1, ch)[i] = env;
            }
            phase += tempo ? step : std::max (0.001f, SG_IN (1, 0)[i]) / c.sr;
            if (phase >= 1.0) phase -= std::floor (phase);
        }
        v.phase = phase;
        if (tempo && ! noteReset)
        {
            const double songPhase = (c.gi->ppq + bpm / (60.0 * c.sr) * (double) c.n) / beats + offset;
            head.store ((float) (songPhase - std::floor (songPhase)), std::memory_order_relaxed);
        }
        else
        {
            const double displayPhase = phase + offset;
            head.store ((float) (displayPhase - std::floor (displayPhase)), std::memory_order_relaxed);
        }
    }
    int numCurves() const override { return 1; }
    std::string curveName (int) const override { return "Volume shape"; }
    Curve getCurve (int) const override { return curves.ui[0]; }
    void setCurve (int, const Curve& curve) override { curves.ui[0] = curve; curves.ui[0].sanitize(); curves.publish (0); }
    float playhead (int) const override { return head.load (std::memory_order_relaxed); }
    std::string xAxisLabel (int) const override { return "cycle"; }
    void saveExtra (ExtraData& d) const override { curves.save (d, "curve"); }
    void loadExtra (const ExtraData& d) override { curves.load (d, "curve"); }
};

// v61 Limiter: transparent look-ahead brickwall limiting with true-peak detection.
//  - true peak: the input is interpolated 2x / 4x (32-tap Kaiser-windowed sinc polyphase) and the largest of the
//    sample and inter-sample peaks is measured (ITU-R BS.1770-4 style), so the D/A converter never clips either
//  - required gain per sample (ceiling / peak), stereo-linked by Link
//  - look-ahead: sliding minimum over the window, then a boxcar of the same length: the gain is already down when
//    the peak arrives and the ramp has no corners (no distortion), with a mathematical guarantee of no overshoot
//  - release: manual, or Auto (program dependent: short for transients, long for sustained limiting)
struct LimiterNode : Node
{
    using Node::Node;
    enum { pIn, pCeil, pRel, pLook, pTP, pOS, pLink, pAuto, pOut };
    static constexpr int kMaxW = 2048, kTaps = 32;
    struct S
    {
        float hist[2][kTaps] {}; int hp = 0;
        float req[kMaxW] {}; int rp = 0;                       // required gains (ring, for the box sum)
        int dqIdx[kMaxW] {}; float dqVal[kMaxW] {}; int dqHead = 0, dqTail = 0; int64_t t = 0;   // monotonic deque (window min)
        float box[kMaxW] {}; int bp = 0; double boxSum = 0;
        float env = 1.0f, slowGr = 0.0f;
        float dl[2][kMaxW + kTaps] {}; int dp = 0;
        float inPk = 0, outPk = 0, tpOut = 0;
    };
    std::vector<S> st;
    float poly[4][kTaps] {};
    int W = 72;
    void prepare (float s) override
    {
        Node::prepare (s);
        st.assign (kMaxVoices > 16 ? 16 : kMaxVoices, S {});      // FX: global (voice 0); a few spares
        // polyphase interpolator: phase k of 4 at offset k/4 between samples (centred, 16 taps each side)
        for (int k = 0; k < 4; ++k)
        {
            double sum = 0;
            for (int i = 0; i < kTaps; ++i)
            {
                const double x = (i - (kTaps / 2 - 1)) - k / 4.0;      // distance from the interpolation point
                const double sx = std::abs (x) < 1e-9 ? 1.0 : std::sin (kPiD * x) / (kPiD * x);
                const double r = x / (kTaps / 2.0 + 0.5);
                const double w = std::abs (r) >= 1 ? 0 : 0.42 + 0.5 * std::cos (kPiD * r) + 0.08 * std::cos (2 * kPiD * r);
                poly[k][i] = (float) (sx * w); sum += sx * w;
            }
            for (int i = 0; i < kTaps; ++i) poly[k][i] = (float) (poly[k][i] / sum);
        }
    }
    int lookSamples (float sRate) const { return std::clamp ((int) std::lround (clampf (p (pLook), 0.5f, 10.0f) * 0.001f * sRate), 4, kMaxW - 1); }
    float latencySamples() const override { return (float) (lookSamples (sr) - 1 + kTaps / 2); }
    DynamicsMeter dynamicsMeter() const noexcept override
    {
        if (st.empty()) return {};
        const auto& s = st[0];
        return { s.inPk, s.outPk, gainToDb (std::max (1e-6f, (float) (s.boxSum / std::max (1, W)))) };
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) std::min (c.voice, (int) st.size() - 1)];
        const float inG = dbToGain (smoothEnd (pIn)), ceil_ = dbToGain (p (pCeil)), outG = dbToGain (smoothEnd (pOut));
        const int w = lookSamples (c.sr);
        if (w != W) { W = w; s.dqHead = s.dqTail = 0; s.bp = 0; for (auto& v : s.box) v = s.env; s.boxSum = (double) s.env * W; }
        if (s.boxSum == 0) { for (auto& v : s.box) v = 1.0f; s.boxSum = W; }
        const bool tp = pi (pTP) == 1;
        const int os = tp ? (pi (pOS) == 0 ? 1 : pi (pOS) == 1 ? 2 : 4) : 1;
        const float link = clampf (p (pLink) * 0.01f, 0.0f, 1.0f);
        const bool autoRel = pi (pAuto) == 1;
        const float relMs = std::max (1.0f, p (pRel));
        const float slowA = 1.0f - std::exp (-1.0f / (0.3f * c.sr));
        float inPk = 0, outPk = 0;
        for (int i = 0; i < c.n; ++i)
        {
            float x[2] = { in[0][i] * inG, in[1][i] * inG };
            for (auto& v : x) if (std::abs (v) < 1.0e-20f) v = 0.0f;          // no denormals in the interpolator
            float pk[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                s.hist[ch][s.hp] = x[ch];
                // the true peak around the centre of the history (kTaps / 2 samples ago)
                float m = std::abs (s.hist[ch][(s.hp - kTaps / 2 + 1 + 2 * kTaps) % kTaps]);
                for (int k = 1; k < 4; k += (os == 2 ? 2 : 1))
                {
                    if (os == 1) break;
                    float acc = 0;
                    for (int t = 0; t < kTaps; ++t) acc += poly[k][t] * s.hist[ch][(s.hp - (kTaps - 1) + t + 2 * kTaps) % kTaps];
                    m = std::max (m, std::abs (acc));
                }
                pk[ch] = m;
            }
            s.hp = (s.hp + 1) % kTaps;
            inPk = std::max ({ inPk, pk[0], pk[1] });
            const float rL = pk[0] > ceil_ ? ceil_ / pk[0] : 1.0f, rR = pk[1] > ceil_ ? ceil_ / pk[1] : 1.0f;
            const float r = std::min (rL, rR) * link + 0.5f * (rL + rR) * (1.0f - link);
            const float rq = std::min ({ r, std::max (rL, rR) });        // never less safe than the louder channel needs
            // sliding minimum over the last W samples (monotonic deque)
            const int64_t t = s.t++;
            while (s.dqTail != s.dqHead && s.dqVal[(s.dqTail - 1 + kMaxW) % kMaxW] >= rq) s.dqTail = (s.dqTail - 1 + kMaxW) % kMaxW;
            s.dqVal[s.dqTail] = rq; s.dqIdx[s.dqTail] = (int) (t & 0x7fffffff); s.dqTail = (s.dqTail + 1) % kMaxW;
            while (s.dqHead != s.dqTail && ((int) (t & 0x7fffffff) - s.dqIdx[s.dqHead]) >= W) s.dqHead = (s.dqHead + 1) % kMaxW;
            const float wmin = s.dqVal[s.dqHead];
            // release (instant attack here - the box below makes the attack smooth)
            const float gr = 1.0f - s.env;
            s.slowGr += (gr - s.slowGr) * slowA;
            const float relT = autoRel ? relMs * (0.25f + 3.0f * std::min (1.0f, s.slowGr * 8.0f)) : relMs;
            const float rel = 1.0f - std::exp (-1.0f / (relT * 0.001f * c.sr));
            s.env = wmin < s.env ? wmin : s.env + (wmin - s.env) * rel;
            // boxcar of length W
            s.boxSum += s.env - s.box[s.bp]; s.box[s.bp] = s.env; s.bp = (s.bp + 1) % W;
            const float g = (float) std::min (1.0, s.boxSum / W);
            // audio delayed by W - 1 + the true-peak centre offset
            const int D = W - 1 + kTaps / 2 - 1;
            for (int ch = 0; ch < 2; ++ch) s.dl[ch][s.dp] = x[ch];
            const int rdI = (s.dp - D + 2 * (kMaxW + kTaps)) % (kMaxW + kTaps);
            s.dp = (s.dp + 1) % (kMaxW + kTaps);
            for (int ch = 0; ch < 2; ++ch)
            {
                float y = s.dl[ch][rdI] * g;
                y = clampf (y, -ceil_, ceil_);                   // safety only: the gain already keeps it below
                out[ch][i] = y * outG;
                outPk = std::max (outPk, std::abs (y));
            }
            out[2][i] = out[3][i] = -gainToDb (std::max (1e-6f, g));
        }
        s.inPk = inPk; s.outPk = outPk;
        displayValue.store (-gainToDb (std::max (1e-6f, (float) (s.boxSum / W))), std::memory_order_relaxed);
    }
};

// v62: the Transient Shaper is TransientShaperNode (Core/SGTransient.h)

//==============================================================================
// Stereo / modulation FX
struct WidthNode : Node
{
    using Node::Node;
    struct S { OnePoleLP lp[2]; };
    S st[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float bassA = 1.0f - std::exp (-kTwoPi * p (1) / c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            const float w = clampf (SG_IN (1, 0)[i], 0.0f, 2.0f);
            const float l = SG_IN (0, 0)[i], r = SG_IN (0, 1)[i];
            float m = (l + r) * 0.5f, sd = (l - r) * 0.5f;
            const float sLow = s.lp[0].tick (sd, bassA);
            sd = (sd - sLow) * w + sLow * (p (1) > 21.0f ? 0.0f : w);
            SG_OUT (0, 0)[i] = m + sd; SG_OUT (0, 1)[i] = m - sd;
        }
    }
};

struct TremoloNode : Node
{
    using Node::Node;
    float ph[kMaxVoices] {};
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        float& phs = ph[c.voice];
        const bool pan = pi (2) == 1, sync = pi (3) == 1;
        const int shp = pi (5);
        const float syncHz = (float) (c.gi->bpm / 60.0 / kBeats[std::clamp (pi (4), 0, 12)]);
        for (int i = 0; i < c.n; ++i)
        {
            const float rate = sync ? syncHz : SG_IN (1, 0)[i];
            phs += rate / c.sr; if (phs >= 1.0f) phs -= std::floor (phs);
            float lfo = shp == 0 ? std::sin (phs * kTwoPi) : (shp == 1 ? 1.0f - 4.0f * std::abs (phs - 0.5f) : (phs < 0.5f ? 1.0f : -1.0f));
            const float depth = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f);
            if (pan)
            {
                const float a = (lfo * depth + 1.0f) * kPi * 0.25f;
                SG_OUT (0, 0)[i] = SG_IN (0, 0)[i] * std::cos (a) * 1.4142f; SG_OUT (0, 1)[i] = SG_IN (0, 1)[i] * std::sin (a) * 1.4142f;
            }
            else
            {
                const float g = 1.0f - depth * (0.5f - 0.5f * lfo);
                SG_OUT (0, 0)[i] = SG_IN (0, 0)[i] * g; SG_OUT (0, 1)[i] = SG_IN (0, 1)[i] * g;
            }
        }
    }
};

// 3-band channel EQ
struct EQ3Node : Node
{
    using Node::Node;
    // FX nodes are global, so this ring has one real-time writer and can be
    // sampled safely by the UI for the scrolling spectrogram.
    FloatRing spectrogram { 1 << 15 };
    const FloatRing* displayRing() const override { return &spectrogram; }
    // double precision: float biquads leave a rounding-noise floor near -95 dB (low shelf at 120 Hz)
    struct BQ { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1[2] {}, z2[2] {};
        inline float tick (float xi, int ch) noexcept { const double x = xi; const double y = b0 * x + z1[ch]; z1[ch] = b1 * x - a1 * y + z2[ch]; z2[ch] = b2 * x - a2 * y; return (float) y; } };
    struct S { BQ b[3]; };
    S st[kMaxVoices] {};
    static void setShelf (BQ& q, bool high, float f, float gdb, float sr)
    {
        const double A = std::pow (10.0, gdb / 40.0), w = 2.0 * kPiD * std::clamp ((double) f, 1.0, sr * 0.45) / sr, cw = std::cos (w), sw = std::sin (w);
        const double alpha = sw / 2.0 * std::sqrt (2.0), sa = 2 * std::sqrt (A) * alpha;
        double B0, B1, B2, A0, A1, A2;
        if (! high) { B0 = A * ((A + 1) - (A - 1) * cw + sa); B1 = 2 * A * ((A - 1) - (A + 1) * cw); B2 = A * ((A + 1) - (A - 1) * cw - sa);
                      A0 = (A + 1) + (A - 1) * cw + sa; A1 = -2 * ((A - 1) + (A + 1) * cw); A2 = (A + 1) + (A - 1) * cw - sa; }
        else        { B0 = A * ((A + 1) + (A - 1) * cw + sa); B1 = -2 * A * ((A - 1) + (A + 1) * cw); B2 = A * ((A + 1) + (A - 1) * cw - sa);
                      A0 = (A + 1) - (A - 1) * cw + sa; A1 = 2 * ((A - 1) - (A + 1) * cw); A2 = (A + 1) - (A - 1) * cw - sa; }
        q.b0 = B0 / A0; q.b1 = B1 / A0; q.b2 = B2 / A0; q.a1 = A1 / A0; q.a2 = A2 / A0;
    }
    static void setPeak (BQ& q, float f, float gdb, float Q, float sr)
    {
        const double A = std::pow (10.0, gdb / 40.0), w = 2.0 * kPiD * std::clamp ((double) f, 1.0, sr * 0.45) / sr, cw = std::cos (w), sw = std::sin (w);
        const double alpha = sw / (2.0 * Q);
        const double A0 = 1 + alpha / A;
        q.b0 = (1 + alpha * A) / A0; q.b1 = -2 * cw / A0; q.b2 = (1 - alpha * A) / A0; q.a1 = -2 * cw / A0; q.a2 = (1 - alpha / A) / A0;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        setShelf (s.b[0], false, p (1), smoothEnd (0), c.sr);
        setPeak (s.b[1], p (3), smoothEnd (2), p (4), c.sr);
        setShelf (s.b[2], true, p (6), smoothEnd (5), c.sr);
        const float og = dbToGain (smoothEnd (7));
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
                SG_OUT (0, ch)[i] = s.b[2].tick (s.b[1].tick (s.b[0].tick (SG_IN (0, ch)[i], ch), ch), ch) * og;
        if (c.voice == 0) spectrogram.write (SG_OUT (0, 0), c.n);
    }
};

} // namespace

//==============================================================================
void registerFXModules (Registry& r)
{
    registerSpectralSuppressor (r);            // v51
    // ---- shapers (per voice by default)
    { auto s = mk ("distortion", "Distortion", Category::Shaper, "30 saturation models including three with a memory, or your own drawn curve (double-click to edit). The curves are integrated exactly between the samples (second-order ADAA) inside 2x or 8x linear-phase oversampling, so even hard clipping stays clean. Bias works with every model.");
      s.params = { choice ("Type", { "Tanh", "Soft Clip", "Tube", "Diode", "Sine Fold", "Hard Clip", "Tri Fold", "Custom (drawn)", "Arc Velvet", "Magnetic Soft", "Amber Bias", "Broken Ember", "Silk Knee", "Round Limit", "Hot Core", "Iron Bloom", "Hollow Core", "Copper Even", "Reverse Copper", "Full Mirror", "Half Mirror", "Digital Steps", "Double Sine", "Linear Reflect", "Ripple Drive", "Phase Crush", "Soft Ripple", "Offset Ceiling", "Flux Memory", "Ember Sag", "Iron Inertia" }), prm ("Drive", -12, 48, 12, "dB"),
                   prm ("Bias", -1, 1, 0), prm ("Output", -48, 12, -6, "dB"), prm ("Mix", 0, 1, 1), choice ("Quality", { "Normal", "HQ 2x", "Ultra 8x", "ADAA (1x)" }, 2) };
      s.ins = { pin ("In", SigType::Audio), pin ("Drive", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Audio) }; s.editor = "curve"; reg<DistortionNode> (r, s);
      auto universal = s; universal.id = "universal_distortion"; universal.name = "Universal Distortion (Models)"; reg<DistortionNode> (r, universal);
      for (int i = 8; i < (int) s.params[0].choices.size(); ++i) {
          auto d = s; d.id = "distortion_model_" + std::to_string (i); d.name = s.params[0].choices[(size_t)i];
          d.params[0] = choice ("Model", { d.name }); d.editor = ""; reg<DistortionNode> (r, d);
      } }
    { auto s = mk ("wavefolder", "Wavefolder", Category::Shaper, "West-coast wavefolder. Model: a pure sine folder, the five-cell Buchla 259 circuit, a chain of four Lockhart transistor folders with soft corners, or a triangle. Second-order ADAA inside 2x or 8x oversampling.");
      s.params = { prm ("Folds", 0, 1, 0.3f), prm ("Symmetry", -1, 1, 0), prm ("Mix", 0, 1, 1), choice ("Quality", { "Normal", "HQ 2x", "Ultra 8x", "ADAA (1x)" }, 1),
                   choice ("Model", { "Sine", "Buchla 259", "Lockhart x4", "Triangle" }) };
      s.ins = { pin ("In", SigType::Audio), pin ("Folds", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<WavefolderNode> (r, s); }
    { auto s = mk ("bitcrush", "Bit Crusher", Category::Shaper, "Bit depth and sample rate reduction. Steps: Band-limited keeps the images of the low rate but not their reflections at the rate of the project; Classic switches on whole samples like the older versions.");
      s.params = { prm ("Bits", 1, 24, 8), prm ("Rate", 50, 48000, 12000, "Hz", 0.35f), prm ("Mix", 0, 1, 1), choice ("Steps", { "Band-limited", "Classic" }) };
      s.ins = { pin ("In", SigType::Audio), pin ("Bits", SigType::Mod, 0), pin ("Rate", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<BitcrushNode> (r, s); }
    { auto s = mk ("rectifier", "Rectifier", Category::Shaper, "Half / full wave rectification (octave-up effects).");
      s.params = { choice ("Mode", { "Half", "Full", "Full (centered)" }, 2), choice ("Quality", { "Normal", "HQ 2x", "Ultra 8x" }, 2) };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; reg<RectifierNode> (r, s); }
    { auto s = mk ("chebyshev", "Harmonics", Category::Shaper, "Chebyshev waveshaper: adds harmonics 2-6 individually, 4x oversampled.");
      s.params = { prm ("H2", -1, 1, 0.3f), prm ("H3", -1, 1, 0.2f), prm ("H4", -1, 1, 0), prm ("H5", -1, 1, 0), prm ("H6", -1, 1, 0), prm ("Mix", 0, 1, 1), choice ("Quality", { "Normal", "HQ 4x" }, 1) };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; reg<ChebyNode> (r, s); }
    { auto s = mk ("circuit_dist", "Circuit Distortion", Category::Shaper, "Six distortion circuits solved sample by sample: Diode Clipper (two diodes to ground), Overdrive (diodes in the feedback of an op-amp, tight bass), MOSFET / Germanium (hard and uneven), Tube Stage (12AX7 with grid current and a bias that sags), Tape (magnetic hysteresis) and Transformer (low notes saturate first). Bias makes the two half waves unequal.");
      s.params = { choice ("Circuit", { "Diode Clipper", "Overdrive", "MOSFET / Germanium", "Tube Stage", "Tape", "Transformer" }), prm ("Drive", 0, 48, 18, "dB"), prm ("Tone", 0, 1, 0.8f),
                   prm ("Bias", -1, 1, 0), prm ("Output", -48, 12, 0, "dB"), prm ("Mix", 0, 1, 1), choice ("Quality", { "HQ 2x", "HQ 4x", "Ultra 8x" }, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Drive", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Audio) }; reg<CircuitDistNode> (r, s); }
    { auto s = mk ("ott", "Multiband Compressor", Category::FX, "Three-band upward and downward compression for a loud, upfront sound. Amount blends the effect; Time scales attack and release; Low/Mid/High adjust band intensity.");
      s.params = { prm ("Amount", 0, 1, 0.5f), prm ("Time", 0.05f, 10, 1, "x", 0.4f), prm ("Input", -24, 24, 0, "dB"), prm ("Output", -24, 12, 0, "dB"),
                   prm ("Low", 0, 2, 1), prm ("Mid", 0, 2, 1), prm ("High", 0, 2, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Amount", SigType::Mod, 0), pin ("Time", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Gain dB", SigType::Mod) }; s.editor = "juce_dsp"; s.defaultGlobal = true; reg<MultibandCompressorNode> (r, s); }
    { auto s = mk ("volume_shaper", "Rhythmic Gain", Category::Shaper, "Editable rhythmic gain envelope: draw the gain curve, use tempo divisions, retrigger, phase offset and depth.");
      s.params = { prm ("Rate", 0.05f, 40, 2, "Hz", 0.35f), choice ("Sync", { "Free", "Tempo" }, 1), choice ("Division", kBeatNames, 2),
                   choice ("Retrigger", { "Free Run", "On Note" }, 0), prm ("Phase", 0, 1, 0), prm ("Depth", 0, 1, 1), prm ("Output", -24, 12, 0, "dB"), prm ("Smooth", 0, 50, 1, "ms", 0.4f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Rate", SigType::Mod, 0), pin ("Depth", SigType::Mod, 5) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Envelope", SigType::Mod) }; s.editor = "curve"; s.defaultGlobal = true; reg<VolumeShaperNode> (r, s); }

    // ---- studio FX (post-voice by default)
    auto fx = [] (NodeSpec& s) { s.defaultGlobal = true; };
    { auto s = mk ("delay", "Delay", Category::FX, "Stereo or ping-pong delay. Linked timing follows Time / Sync and Right Offset. Independent L/R gives each delay its own free time, tempo division and feedback.");
      s.params = { prm ("Time", 1, 2000, 375, "ms", 0.4f), choice ("Sync", { "Free", "Tempo" }, 1), choice ("Sync Time", kBeatNames, 10),
                   prm ("Feedback", 0, 1.1f, 0.45f), choice ("Mode", { "Stereo", "Ping-Pong" }, 1), prm ("Damping", 40, 136, 112, "pitchHz"),
                   prm ("Low Cut", -36, 100, 30, "pitchHz"), prm ("Mod Rate", 0.01f, 10, 0.4f, "Hz", 0.4f), prm ("Mod Depth", 0, 10, 0.6f, "ms"),
                   prm ("Mix", 0, 1, 0.3f), prm ("Width", 0, 2, 1), prm ("R Offset", -0.5f, 0.5f, 0) };
      s.ins = { pin ("In", SigType::Audio), pin ("Time", SigType::Mod, 0), pin ("Feedback", SigType::Mod, 3) };
      s.outs = { pout ("Out", SigType::Audio) }; fx (s); addFMPort (s);
      s.params.push_back (choice ("Timing", { "Linked", "Independent L/R" }));
      s.params.push_back (prm ("Right Time", 1, 2000, 500, "ms", 0.4f));
      s.params.push_back (choice ("Right Sync", { "Free", "Tempo" }, 1));
      s.params.push_back (choice ("Right Division", kBeatNames, 3));
      s.params.push_back (prm ("Right Feedback", 0, 1.1f, 0.45f));
      for (auto& param : s.params) if (param.name == "Time" || param.name == "Right Time" || param.name == "Mix" || param.name == "Width" || param.name == "R Offset") param.localSmoothing = true;
      s.editor = "delay"; reg<DelayNode> (r, s); }
    { auto s = mk ("chorus", "Chorus", Category::FX, "3-voice stereo chorus.");
      s.params = { prm ("Rate", 0, 20000, 0.8f, "Hz", 0.18f), prm ("Depth", 0, 1, 0.5f), prm ("Delay", 2, 30, 8, "ms"), prm ("Mix", 0, 1, 0.5f), prm ("Feedback", 0, 0.9f, 0) };
      s.ins = { pin ("In", SigType::Audio), pin ("Rate", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; fx (s); reg<ChorusNode> (r, s); }
    { auto s = mk ("flanger", "Flanger", Category::FX, "Through-zero style flanger with feedback.");
      s.params = { prm ("Rate", 0, 20000, 0.2f, "Hz", 0.18f), prm ("Depth", 0, 1, 0.8f), prm ("Delay", 0.2f, 15, 3, "ms"), prm ("Mix", 0, 1, 0.5f), prm ("Feedback", -0.95f, 0.95f, 0.6f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Rate", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; fx (s); reg<FlangerNode> (r, s); }
    { auto s = mk ("phaser", "Phaser", Category::FX, "4-24 pole stereo phaser with feedback.");
      s.params = { prm ("Rate", 0, 20000, 0.3f, "Hz", 0.18f), prmInt ("Poles/2", 1, 6, 3), prm ("Unused", 0, 1, 0), prm ("Low", -36, 100, 55, "pitchHz"),
                   prm ("High", 60, 136, 108, "pitchHz"), prm ("Feedback", -0.95f, 0.95f, 0.5f), prm ("Mix", 0, 1, 0.6f), prm ("Stereo", 0, 0.5f, 0.25f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Rate", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) }; fx (s); reg<PhaserNode> (r, s); }
    { auto s = mk ("reverb", "Reverb", Category::FX, "Studio reverb: 16-line feedback network, eight types including a dense Plate, a dispersive Spring and Cloud (v66: a modulated "
                                                     "allpass inside every line - a diffuse, slowly drifting cloud with no early reflections; Diffusion = density, Modulation = drift), "
                                                     "early reflections, input diffusion, multiband decay (bass multiplier, high damping), high cut and freeze.");
      s.params = { prm ("Predelay", 0, 400, 15, "ms", 0.5f), prm ("Size", 0.3f, 2.5f, 1.0f), prm ("Decay", 0.1f, 30, 2.5f, "s", 0.4f), prm ("Damping", 0, 1, 0.45f),
                   prm ("Early", 0, 1, 0.5f), prm ("Mix", 0, 1, 0.3f), prm ("Width", 0, 2, 1), prm ("Modulation", 0, 1, 0.3f), prm ("Low Cut", 10, 1000, 80, "Hz", 0.4f),
                   choice ("Type", { "Room", "Hall", "Plate", "Chamber", "Cathedral", "Ambience", "Spring", "Cloud" }, 1), prm ("Diffusion", 0, 1, 0.8f),
                   prm ("Bass Mult", 0.25f, 3, 1.2f, "x", 0.6f), prm ("Bass Freq", 40, 1000, 220, "Hz", 0.4f), prm ("Damp Freq", 1000, 18000, 5000, "Hz", 0.4f),
                   prm ("High Cut", 1000, 20000, 16000, "Hz", 0.4f), choice ("Freeze", { "Off", "On" }),
                   prm ("Shimmer", 0, 1, 0), choice ("Shimmer Pitch", { "+12 (octave)", "+7 (fifth)", "+19 (octave + fifth)", "+24 (two octaves)", "-12 (octave down)" }, 0) };
      s.ins = { pin ("In", SigType::Audio), pin ("Decay", SigType::Mod, 2), pin ("Shimmer", SigType::Mod, 16) };
      s.outs = { pout ("Out", SigType::Audio) }; fx (s); reg<fxpro::ReverbNode> (r, s); }
    { auto s = mk ("compressor", "Compressor", Category::FX, "Diode, transistor, VCA, optical and tube-style compressor with feedback/feedforward topology, peak/RMS/LUFS detection, sidechain, soft knee, auto gain and gain-reduction output. "
                                                          "Modern engine (default): per-channel log-domain smooth branching detector with adaptive attack and program-dependent release, Stereo Link and up to 10 ms Lookahead (reported as latency). "
                                                          "Spectral engine (v61): 1024 independent bands (STFT 2048), each with its own program-dependent release; Adaptive sets every band's "
                                                          "threshold relative to the material's long-term spectrum (tonal balance kept, only band dynamics tamed). Latency 2048 samples.");
      s.params = { prm ("Threshold", -60, 0, -18, "dB"), prm ("Ratio", 1, 30, 4, ":1", 0.4f), prm ("Attack", 0.01f, 200, 10, "ms", 0.4f), prm ("Release", 1, 2000, 120, "ms", 0.4f),
                   prm ("Knee", 0, 24, 6, "dB"), prm ("Makeup", -12, 24, 0, "dB"), prm ("Mix", 0, 1, 1), choice ("Detector", { "Input", "Sidechain" }), choice ("Mode", { "Peak", "RMS", "LUFS" }),
                   choice ("Circuit", { "VCA", "Diode", "Transistor", "Vari-Mu", "Optical", "Tube", "Iron Grip", "Clear Summit" }), choice ("Topology", { "Feedforward", "Feedback" }), choice ("Auto Gain", { "Off", "On" }),
                   prm ("Detector HP", 0, 200, 0, "Hz"), choice ("Delta", { "Off", "On" }),
                   prm ("Soft Clip", 0, 100, 0, "%"),
                   choice ("Dynamics Mode", { "Compress", "Up Comp", "Peak Limit", "Expand", "Gate", "Up Expand", "Dual Comp" }),
                   prm ("Range", 0, 60, 18, "dB"), choice ("Grip Harmonics", { "Clean", "Even", "Odd" }),
                   prm ("Lookahead", 0, 10, 0, "ms"), prm ("Stereo Link", 0, 100, 100, "%"), choice ("Engine", { "Classic", "Modern", "Spectral (1024 bands)" }, 1),   // v51 / v61
                   prm ("Adaptive", 0, 100, 70, "%") };
      s.ins = { pin ("In", SigType::Audio), pin ("Sidechain", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Audio), pout ("GR dB", SigType::Mod) }; fx (s); s.editor = "compressor"; reg<CompressorNode> (r, s); }
    { auto s = mk ("limiter", "Limiter", Category::FX, "Transparent look-ahead brickwall limiter with true-peak detection (2x / 4x interpolated, "
                   "BS.1770 style), a corner-free look-ahead gain ramp (sliding minimum + boxcar: no overshoot, no distortion), stereo Link and "
                   "Auto (program dependent) release. Latency = Lookahead (reported to the host).");
      s.params = { prm ("Input", -12, 24, 0, "dB"), prm ("Ceiling", -24, 0, -0.3f, "dB"), prm ("Release", 1, 1000, 80, "ms", 0.4f),
                   prm ("Lookahead", 0.5f, 10, 1.5f, "ms", 0.6f), choice ("True Peak", { "Off", "On" }, 1), choice ("Oversampling", { "1x", "2x", "4x" }, 2),
                   prm ("Link", 0, 100, 100, "%"), choice ("Release Mode", { "Manual", "Auto" }, 1), prm ("Output", -12, 12, 0, "dB") };   // v61
      s.ins = { pin ("In", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Audio), pout ("GR dB", SigType::Mod) }; fx (s); s.editor = "limiter"; reg<LimiterNode> (r, s); }
    { auto s = mk ("transient", "Transient Shaper", Category::FX,
                   "Premium transient designer: Attack, Body and Sustain shaped separately. A level-independent onset detector (fast peak vs slow "
                   "power, stereo Link, optional detector Focus high-pass) restarts a smooth envelope clock on every hit: Attack shapes the first "
                   "Attack Time ms, Body the following Body Time ms (the drum tone, the note bloom), Sustain the tail and every steady part. "
                   "Lookahead (reported as latency) puts the attack gain on the very first cycle; Clip Guard tames boosted peaks; Mix for parallel use.");
      s.params = { prm ("Attack", -24, 24, 6, "dB"), prm ("Sustain", -24, 24, 0, "dB"), prm ("Output", -24, 12, 0, "dB"),
                   prm ("Body", -24, 24, 0, "dB"), prm ("Attack Time", 1, 60, 12, "ms", 0.5f), prm ("Body Time", 10, 500, 90, "ms", 0.4f),
                   prm ("Sensitivity", 1, 24, 6, "dB"), prm ("Lookahead", 0, 5, 1, "ms"), prm ("Link", 0, 100, 100, "%"),
                   prm ("Focus", 20, 2000, 20, "Hz", 0.4f), choice ("Clip Guard", { "Off", "On" }, 0), prm ("Mix", 0, 100, 100, "%") };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; fx (s); s.editor = "transient"; reg<TransientShaperNode> (r, s); }
    { auto s = mk ("width", "Stereo Width", Category::FX, "Mid/side width with mono bass below a frequency.");
      s.params = { prm ("Width", 0, 2, 1.2f), prm ("Mono Bass", 20, 500, 120, "Hz", 0.5f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Width", SigType::Mod, 0) }; s.outs = { pout ("Out", SigType::Audio) }; fx (s); reg<WidthNode> (r, s); }
    { auto s = mk ("tremolo", "Tremolo / Pan", Category::FX, "Amplitude tremolo or auto-pan, tempo-syncable.");
      s.params = { prm ("Rate", 0, 20000, 4, "Hz", 0.18f), prm ("Depth", 0, 1, 0.6f), choice ("Mode", { "Tremolo", "Auto-Pan" }), choice ("Sync", { "Free", "Tempo" }),
                   choice ("Sync Rate", kBeatNames, 3), choice ("Shape", { "Sine", "Triangle", "Square" }) };
      s.ins = { pin ("In", SigType::Audio), pin ("Rate", SigType::Mod, 0), pin ("Depth", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Audio) }; fx (s); reg<TremoloNode> (r, s); }
    { auto s = mk ("freq_shift", "Freq Shifter", Category::FX, "Bode frequency shifter: precision Hilbert pair (about -85 dB unwanted sideband), Up / Down outputs, "
                                                               "anti-alias filter and barber-pole feedback.");
      s.params = { prm ("Shift", -20000, 20000, 50, "Hz"), prm ("Mix", 0, 1, 1), prm ("Stereo", -1, 1, 0) };
      s.ins = { pin ("In", SigType::Audio), pin ("Shift", SigType::Mod, 0) }; s.outs = { pout ("Out", SigType::Audio) }; fx (s); addFMPort (s);
      s.params.push_back (prm ("Feedback", -0.95f, 0.95f, 0));
      s.params.push_back (prm ("FB Delay", 0.1f, 1000, 20, "ms", 0.35f));
      s.params.push_back (choice ("Anti-Alias", { "Off", "On" }, 1));
      s.outs.push_back (pout ("Up", SigType::Audio)); s.outs.push_back (pout ("Down", SigType::Audio));
      s.params.push_back (choice ("Level Comp", { "Off", "On" }, 1));     // v29.6 (appended: old patches keep their indices)
      reg<fxpro::FreqShiftNode> (r, s); }
    { auto s = mk ("vocoder", "Vocoder", Category::FX, "Stereo vocoder with 8-256 independent bands. Connect a synth to Carrier and voice or percussion to Modulator. "
                                                       "Draw each band's gain and bipolar Band Mod depth in the full editor. Freeze holds the detected band envelope.");
      s.params = { prm ("Resonance", 0, 1, 0.6f), prm ("Formant", -12, 12, 0, "st"), prm ("Attack", 0.1f, 100, 2, "ms", 0.5f), prm ("Release", 1, 500, 20, "ms", 0.5f),
                   prm ("Mix", 0, 1, 1), prm ("Output", -24, 24, 6, "dB"),
                   choice ("Bands", { "8", "12", "16", "24", "32", "40", "64", "128", "256" }, 4), prm ("Low", 40, 500, 90, "Hz", 0.5f), prm ("High", 2000, 16000, 11000, "Hz", 0.5f),
                   prm ("Sibilance", 0, 1, 0.4f), prm ("Brightness", -12, 12, 0, "dB"), prm ("Carrier Noise", 0, 1, 0), choice ("Freeze", { "Off", "On" }),
                   prm ("Flatten", 0, 1, 0.5f), prm ("Smooth", 0, 1, 0.7f) };   // v51 carrier whitening + envelope ripple filter
      s.ins = { pin ("Carrier", SigType::Audio), pin ("Modulator", SigType::Audio), pin ("Band Mod", SigType::Mod) };
      s.outs = { pout ("Out", SigType::Audio) }; fx (s); s.editor = "vocoder"; reg<fxpro::VocoderNode> (r, s); }
    { auto s = mk ("eq3", "Channel EQ", Category::FX, "Low shelf / mid peak / high shelf mastering-style EQ.");
      s.params = { prm ("Low Gain", -18, 18, 0, "dB"), prm ("Low Freq", 1, 1000, 120, "Hz", 0.4f), prm ("Mid Gain", -18, 18, 0, "dB"),
                   prm ("Mid Freq", 100, 10000, 1200, "Hz", 0.4f), prm ("Mid Q", 0.1f, 10, 0.8f, "", 0.4f), prm ("High Gain", -18, 18, 0, "dB"),
                   prm ("High Freq", 1000, 20000, 7000, "Hz", 0.4f), prm ("Output", -24, 12, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; s.editor = "eq_spectrogram"; fx (s); s.hidden = true; /* v61: replaced by Pro EQ */ reg<EQ3Node> (r, s); }
}

} // namespace sg
