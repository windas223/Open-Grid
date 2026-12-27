// =============================================================================
//  Spectra Grid - v4 modules
//   * Complex Osc : West-coast complex oscillator (principal + modulation
//                   oscillator, 5-cell wavefolder, FM / AM / timbre mod, sync)
//                   with a 292-style vactrol low-pass gate
//   * Waveshaper  : transfer curve drawn in the shape editor
// =============================================================================
#include "SGCurve.h"
#include "SGOscTools.h"
#include "SGAnalogShapers.h"

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

inline float softplus (float x, float k) noexcept
{
    const float z = x * k;
    return z > 20.0f ? x : std::log1p (std::exp (z)) / k;
}
}

//==============================================================================
// Cascaded diode-style folder: five folding cells (thresholds 1, 3, 5, 7, 9) with soft
// corners. "order" moves from round (analog, few harmonics) to sharp corners.
inline float cascadeFold (float x, float order) noexcept
{
    // Exactly odd and smooth everywhere: each cell is softplus (x - t) - softplus (-x - t) (an odd pair), so there is no
    // |x| / copysign corner at zero (that corner left a 2nd-derivative break -> slowly decaying aliasing). Identical to
    // the old curve within ~1e-5.
    const float k = 2.0f + order * 22.0f;
    float y = x;
    static const float th[5] = { 1.0f, 3.0f, 5.0f, 7.0f, 9.0f };
    float sgn = -2.0f;
    for (float t : th)
    {
        y += sgn * (softplus (x - t, k) - softplus (-x - t, k));
        sgn = -sgn;
    }
    return std::tanh (y * 1.1f) / std::tanh (1.1f);
}

// principal waveform: sine -> triangle -> square (259 "harmonics" style morph)
inline float principalWave (float ph, float shape, float dt) noexcept
{
    const float si = std::sin (ph * kTwoPi);
    if (shape <= 0.0f) return si;
    const float tri = 1.0f - 4.0f * std::abs (wrap01 (ph + 0.25f) - 0.5f);
    if (shape <= 0.5f) { const float t = shape * 2.0f; return si * (1.0f - t) + tri * t; }
    const float sq = (ph < 0.5f ? 1.0f : -1.0f) + polyBlep (ph, dt) - polyBlep (wrap01 (ph + 0.5f), dt);
    const float t = (shape - 0.5f) * 2.0f;
    return tri * (1.0f - t) + sq * t * 0.85f;
}

inline float modWave (int w, float ph, float dt) noexcept
{
    switch (w)
    {
        case 0: return std::sin (ph * kTwoPi);
        case 1: return 1.0f - 4.0f * std::abs (wrap01 (ph + 0.25f) - 0.5f);
        case 2: return 2.0f * ph - 1.0f - polyBlep (ph, dt);
        default: return (ph < 0.5f ? 1.0f : -1.0f) + polyBlep (ph, dt) - polyBlep (wrap01 (ph + 0.5f), dt);
    }
}

struct ComplexOscNode : Node, DrawnSource
{
    // params: 0 Tune 1 Fine 2 Level 3 Shape 4 Timbre 5 Symmetry 6 Order 7 Mod Wave 8 Mod Range
    //         9 Mod Ratio 10 Mod Freq 11 FM Index 12 FM Type 13 AM 14 Timbre Mod 15 Sync
    //         16 LPG Mode 17 LPG Decay 18 LPG Res 19 Drift (+ FM Amt, FM Mode)
    enum { pTune, pFine, pLevel, pShape, pTimbre, pSym, pOrder, pModWave, pModRange, pModRatio, pModFreq,
           pIndex, pFMType, pAM, pTimbreMod, pSync, pLPG, pDecay, pRes, pDrift };
    struct V
    {
        double pp = 0, pm = 0;
        float ym = 0, env = 0, prevGate = 0, ic1 = 0, ic2 = 0, drift = 0, driftTarget = 0;
        int driftCount = 0;
        OsDecimHQ dec;                                                    // 8x / 16x / 32x -> 1x
        Rng rng;
    };
    V st[kMaxVoices];
    FMSlot fm;
    int qIdx = -1;
    std::atomic<float> envOut { 0.0f };
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "complexDrawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "complexDrawn"); }
    explicit ComplexOscNode (const NodeSpec& s) : Node (s)
    {
        fm.bind (s);
        bindDrawn (*this);
        for (int i = 0; i < (int) s.params.size(); ++i) if (s.params[(size_t) i].name == "Quality") qIdx = i;
        for (int v = 0; v < kMaxVoices; ++v) st[v].rng = Rng (9001u + 77u * (uint32_t) v);
    }
    void noteOn (int v, const VoiceInfo&) override
    {
        auto& s = st[v];
        s.pp = 0.0; s.pm = 0.0;
        if (pi (pLPG) == 0) s.env = 1.0f;
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int m = qIdx >= 0 ? 8 << std::clamp (pi (qIdx), 0, 2) : 8;
        const float osr = c.sr * (float) m;
        const float shape = p (pShape), sym = p (pSym), order = p (pOrder);
        const int mw = pi (pModWave), range = pi (pModRange), fmType = pi (pFMType), lpg = pi (pLPG);
        const float am = p (pAM), tmod = p (pTimbreMod), drift = p (pDrift);
        const bool sync = pi (pSync) == 1;
        const bool dr = useDrawn();                                       // v27: the principal oscillator plays the drawn wave
        const float extAmt = fm.active() ? p (fm.amt) : 0.0f;
        const int extMode = fm.mode >= 0 ? pi (fm.mode) : 0;
        // vactrol: fast attack (~3 ms), decay that slows down as the cell darkens
        const float atk = 1.0f - std::exp (-1.0f / (0.003f * c.sr));
        const float dec = 1.0f - std::exp (-1.0f / (std::max (0.01f, p (pDecay) * 0.001f) * c.sr * 0.35f));
        const float res = p (pRes);
        for (int i = 0; i < c.n; ++i)
        {
            // slow analog drift (random walk towards a new target every ~50 ms)
            if (drift > 0.0f && --s.driftCount <= 0) { s.driftCount = (int) (c.sr * 0.05f); s.driftTarget = s.rng.nextBi(); }
            s.drift += (s.driftTarget - s.drift) * 0.0005f;
            const float pitch = SG_IN (0, 0)[i] + p (pTune) + p (pFine) * 0.01f + s.drift * drift * 0.15f;
            float fp = pitchToFreq (pitch);
            if (extAmt != 0.0f) fp = fmFreq (fp, SG_IN (fm.port, 0)[i], extAmt, extMode);
            float fmo = range == 0 ? fp * std::max (0.01f, p (pModRatio))
                      : range == 1 ? p (pModFreq) : p (pModFreq) * 0.01f;      // ratio / free Hz / LFO range
            const float timbre = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f);
            const float index = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f);
            const float g = SG_IN (1, 0)[i];

            float y8[32];
            {
                for (int j = 0; j < m; ++j)
                {
                    const double im = fmo / osr;
                    const float ym = modWave (mw, (float) s.pm, (float) std::abs (im));
                    s.ym = ym;
                    double ip = fp / osr;
                    if (fmType == 0) ip *= std::exp2 (ym * index * 4.0f);                  // exponential FM (up to +-4 oct)
                    else ip *= 1.0 + ym * index * 8.0f;                                     // linear through-zero FM
                    const float pw = dr ? drawn.read (s.pp, ip * osr, osr) : principalWave ((float) s.pp, shape, (float) std::abs (ip));
                    const float tim = clampf (timbre + tmod * ym * 0.5f, 0.0f, 1.0f);
                    const float gain = 1.0f + tim * tim * 9.0f;
                    float y = tim > 0.0f ? cascadeFold ((pw + sym * 0.6f) * gain, order) : pw;
                    if (tim > 0.0f && sym != 0.0f) y -= cascadeFold (sym * 0.6f * gain, order);   // keep it centred
                    y *= 1.0f - am + am * (0.5f + 0.5f * ym);                                 // AM
                    y8[j] = y;
                    const double before = s.pm;
                    advancePhase (s.pm, im);
                    if (sync && im > 0.0 && s.pm < before) s.pp = s.pm * std::abs (ip / im);
                    else advancePhase (s.pp, ip);
                }
            }
            float y = s.dec.run (y8, m);

            // low-pass gate (292 style): VCA, LPF or both, driven by the Gate input
            if (lpg > 0)
            {
                const float tgt = g > 0.0f ? clampf (g, 0.0f, 1.0f) : 0.0f;
                if (g > 0.0f && s.prevGate <= 0.0f) s.env = std::max (s.env, 0.98f);       // strike
                s.env += (tgt - s.env) * (tgt > s.env ? atk : dec * (0.25f + s.env));
                const float e = s.env;
                if (lpg >= 2)
                {
                    const float fc = std::min (30.0f * std::pow (600.0f, e), 0.45f * c.sr);
                    const float gg = fastTan (kPi * fc / c.sr), kk = 2.0f - 1.9f * res;
                    const float a1 = 1.0f / (1.0f + gg * (gg + kk)), a2 = gg * a1, a3 = gg * a2;
                    const float v3 = y - s.ic2, v1 = a1 * s.ic1 + a2 * v3, v2 = s.ic2 + a2 * s.ic1 + a3 * v3;
                    s.ic1 = 2.0f * v1 - s.ic1; s.ic2 = 2.0f * v2 - s.ic2;
                    y = v2;
                }
                if (lpg == 1 || lpg == 3) y *= lpg == 3 ? e * std::sqrt (e) : e;
            }
            else s.env = 1.0f;
            s.prevGate = g;

            SG_OUT (0, 0)[i] = y * p (pLevel);
            SG_OUT (1, 0)[i] = s.ym;                         // modulation oscillator output
            SG_OUT (2, 0)[i] = s.env;
        }
        for (int j = 0; j < 3; ++j) copyToRight (out, j, c.n);
        envOut.store (s.env, std::memory_order_relaxed);
    }
};

//==============================================================================
// Waveshaper with a drawn transfer curve (x = input -1..1, y = output -1..1)
struct WaveshaperNode : Node, CurveHost
{
    // params: 0 Drive 1 Bias 2 Output 3 Mix 4 Symmetry 5 Quality 6 Overload 7 DC Block
    struct Channel { shp::FirLane os; shp::Segment2 seg; shp::Wire2 wire, direct; shp::DcBlock dc; double gain = -1, bias = 0; float db = 1.0e9f; double dbGain = 1; };
    struct S { Channel ch[2]; int quality = -1; };
    VoiceSlots<S> st;
    CurveSet<1> curves;
    LivingCurve living { spec };
    std::atomic<float> level { -1.0f };
    // V29.36: the drawing together with Symmetry and Overload is one static curve; its integrals are built whenever it is drawn
    struct Tables { shp::CurveTable2 clamp[2]; shp::PeriodicTable2 wrap[2], fold[2]; };
    RTObject<Tables> tabs;
    Tables* cur = nullptr;
    explicit WaveshaperNode (const NodeSpec& s) : Node (s)
    {
        curves.ui[0] = defaultCurve();
        publish();
    }
    void publish()
    {
        curves.publish (0);
        auto t = std::make_unique<Tables>();
        auto ct = std::make_unique<CurveTable>(); ct->bake (curves.ui[0]);
        const LivingCurve::Frame still;
        for (int sym = 0; sym < 2; ++sym)
        {
            auto f = [&] (int over) { return [&, over] (double v) { return (double) shapeOne (*ct, (float) v, sym, over, still); }; };
            t->clamp[sym].build (f (0), 1.0, 1024);
            t->wrap[sym].build ([g = f (1)] (double v) { return g (v); }, 2.0, 11);
            t->fold[sym].build ([g = f (2)] (double v) { return g (v); }, 4.0, 12);
        }
        tabs.publish (std::move (t));
    }    static Curve defaultCurve()
    {
        Curve c;
        for (int i = 0; i <= 16; ++i)
        {
            const float x = (float) i / 16.0f;
            c.pts.push_back ({ x, 0.5f + 0.5f * std::tanh (2.2f * (x * 2.0f - 1.0f)) / std::tanh (2.2f), 0.0f });
        }
        c.sanitize();
        return c;
    }
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }
    static int laneOf (int q) noexcept { return q == 1 ? 1 : q == 2 ? 3 : 0; }
    float latencySamples() const override { return shp::kLaneLatency[laneOf (pi (5))]; }
    void beginBlock (const GlobalInfo&) override { curves.acquireAll(); cur = tabs.acquire(); }
    void collectGarbage() override { curves.collect(); tabs.collect(); }
    inline float shapeOne (const CurveTable& t, float u, int sym, int overload, const LivingCurve::Frame& frame) const noexcept
    {
        switch (overload)
        {
            case 1: u = u - 2.0f * std::floor ((u + 1.0f) * 0.5f); break;                                   // wrap
            case 2: { const float z = u * 0.25f + 0.25f; u = 4.0f * std::abs (z - std::floor (z + 0.5f)) - 1.0f; break; } // fold
            default: u = clampf (u, -1.0f, 1.0f); break;                                                    // clamp
        }
        if (sym == 1)   // odd symmetry: only the right half of the drawing is used
        {
            const float a = frame.read (t, 0.5f + 0.5f * std::abs (u)) * 2.0f - 1.0f;
            const float z = frame.read (t, 0.5f) * 2.0f - 1.0f;
            return std::copysign (a - z, u);
        }
        return frame.read (t, u * 0.5f + 0.5f) * 2.0f - 1.0f;
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* s = st.get (c.voice);
        const CurveTable* t = curves.cur[0];
        if (s == nullptr || t == nullptr || cur == nullptr) { for (int ch = 0; ch < 2; ++ch) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (0, ch)); return; }
        const int sym = std::clamp (pi (4), 0, 1), overload = pi (6);
        if (overload == 1) run (c, in, out, *s, *t, cur->wrap[sym], sym, overload);
        else if (overload == 2) run (c, in, out, *s, *t, cur->fold[sym], sym, overload);
        else run (c, in, out, *s, *t, cur->clamp[sym], sym, overload);
    }
    template <class Table>
    void run (const Ctx& c, const float* const* in, float* const* out, S& s, const CurveTable& t, const Table& tab, int sym, int overload)
    {
        int selected[4] {}; bool moving = false;
        for (int k = 0; k < 4; ++k) if (living.selectors[k] >= 0) { selected[k] = pi (living.selectors[k]); moving |= selected[k] > 0; }
        const int q = pi (5), lane = laneOf (q), m = 1 << lane;
        if (q != s.quality) { for (auto& ch : s.ch) { const double g = ch.gain, b = ch.bias; ch = Channel {}; ch.gain = g; ch.bias = b; } s.quality = q; }
        const bool dcb = pi (7) == 1;
        const double inv = 1.0 / std::max (1, c.n), sub = 1.0 / m, rdc = 1.0 - 2.0 * kPiD * 10.0 / c.sr;
        const double og0 = dbToGain (smoothStart (2)), og1 = dbToGain (smoothEnd (2)), mx0 = smoothStart (3), mx1 = smoothEnd (3);
        float peak = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& k = s.ch[ch];
            for (int i = 0; i < c.n; ++i)
            {
                const double at = (i + 1) * inv, mix = mx0 + (mx1 - mx0) * at, wetG = (og0 + (og1 - og0) * at) * mix;
                if (const float db = SG_IN (1, ch)[i]; db != k.db) { k.db = db; k.dbGain = dbToGain (clampf (db, -120.0f, 120.0f)); }
                const double g1 = k.dbGain, b1 = shp::finiteOr0 (SG_IN (2, ch)[i]), g0 = k.gain < 0 ? g1 : k.gain, b0 = k.gain < 0 ? b1 : k.bias;
                k.gain = g1; k.bias = b1;
                const float x = shp::finiteOr0 (SG_IN (0, ch)[i]);
                peak = std::max (peak, (float) std::abs (x * g1 + b1));
                auto point = [&] (double u, int j) noexcept { const double tt = (j + 1) * sub; return u * (g0 + (g1 - g0) * tt) + b0 + (b1 - b0) * tt; };
                LivingCurve::Frame frame;
                if (moving) frame = living.frame (selected, in, i, ch);
                double y;
                if (lane == 0) y = x * (1.0 - mix) + shapeOne (t, (float) point (x, 0), sym, overload, frame) * wetG;
                else
                    y = k.os.run<true> (lane, x, [&] (double u, int j) noexcept
                    {
                        const double v = point (u, j);
                        // while a point of the curve is modulated the curve is read directly, through the same short filter
                        double w = k.seg.step (tab, v);
                        if (moving) { const double d = k.direct.step (shapeOne (t, (float) v, sym, overload, frame)); if (frame.active) w = d; }
                        return k.wire.step (u) * (1.0 - mix) + w * wetG;
                    });
                if (dcb) y = k.dc.run (y, rdc);
                SG_OUT (0, ch)[i] = (float) y;
            }
        }
        if (c.voice == 0 || peak > 0.0f) level.store (std::min (peak, 1.0f), std::memory_order_relaxed);
    }
    // CurveHost
    int numCurves() const override { return 1; }
    std::string curveName (int) const override { return "Transfer curve"; }
    Curve getCurve (int) const override { return curves.ui[0]; }
    void setCurve (int, const Curve& cv) override { curves.ui[0] = cv; curves.ui[0].sanitize(); publish(); }
    float playhead (int) const override { const float l = level.load (std::memory_order_relaxed); return l < 0.0f ? -1.0f : 0.5f + 0.5f * l; }
    std::string xAxisLabel (int) const override { return "input  (-1 ... +1)"; }
    bool bipolarDisplay (int) const override { return true; }
    void saveExtra (ExtraData& d) const override { curves.save (d, "curve"); }
    void loadExtra (const ExtraData& d) override { curves.load (d, "curve"); publish(); }
};

//==============================================================================
void registerV4Modules (Registry& r)
{
    { auto s = mk ("complex_osc", "Complex Osc", Category::Osc,
                   "West-coast complex oscillator: a principal oscillator (sine > triangle > square) through a 5-cell west-coast "
                   "wavefolder (Timbre / Symmetry / Order), modulated by a second oscillator (ratio, free or LFO range) via exponential or "
                   "linear through-zero FM, AM, timbre modulation and hard sync. Built-in 292-style vactrol low-pass gate (VCA / LPF / combo) "
                   "driven by the Gate input. 4x oversampled.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f),
                   prm ("Shape", 0, 1, 0), prm ("Timbre", 0, 1, 0.35f), prm ("Symmetry", -1, 1, 0), prm ("Order", 0, 1, 0.3f),
                   choice ("Mod Wave", { "Sine", "Triangle", "Saw", "Square" }), choice ("Mod Range", { "Ratio (tracks pitch)", "Free (Hz)", "LFO (Hz / 100)" }),
                   prm ("Mod Ratio", 0.125f, 16, 1.0f, "x", 0.4f), prm ("Mod Freq", 0, 20000, 110, "Hz", 0.25f),
                   prm ("FM Index", 0, 1, 0.2f), choice ("FM Type", { "Exponential", "Linear (through-zero)" }, 1),
                   prm ("AM", 0, 1, 0), prm ("Timbre Mod", 0, 1, 0.2f), choice ("Sync", { "Off", "On" }),
                   choice ("LPG", { "Off", "VCA", "Low-pass", "Combo" }, 3), prm ("LPG Decay", 20, 4000, 700, "ms", 0.35f),
                   prm ("LPG Res", 0, 1, 0.15f), prm ("Drift", 0, 1, 0.15f), choice ("Wave Source", { "Built-in", "Drawn" }, 0) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate),
                pin ("Timbre", SigType::Mod, ComplexOscNode::pTimbre), pin ("Index", SigType::Mod, ComplexOscNode::pIndex) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Mod Osc", SigType::Audio), pout ("LPG Env", SigType::Mod) };
      addFMPort (s);
      s.params.push_back (choice ("Quality", { "8x", "16x", "32x" }, 2));
      s.editor = "osc";
      reg<ComplexOscNode> (r, s); }

    { auto s = mk ("waveshaper", "Waveshaper", Category::Shaper,
                   "Waveshaper with a drawable transfer curve: double-click to open the shape editor (drag points, bend segments, pencil, presets). "
                   "Drive, bias, odd-symmetry mode, clamp / wrap / fold overload and DC blocking. The drawing is integrated exactly between the samples (second-order ADAA) inside 2x or 8x oversampling. The editor shows the input level live.");
      s.params = { prm ("Drive", -12, 36, 6, "dB"), prm ("Bias", -1, 1, 0), prm ("Output", -36, 12, -3, "dB"), prm ("Mix", 0, 1, 1),
                   choice ("Symmetry", { "Free (whole curve)", "Odd (mirror right half)" }), choice ("Quality", { "Normal", "HQ 2x", "Ultra 8x" }, 2),
                   choice ("Overload", { "Clamp", "Wrap", "Fold" }), choice ("DC Block", { "Off", "On" }, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Drive", SigType::Mod, 0), pin ("Bias", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.editor = "curve";
      reg<WaveshaperNode> (r, s); }
}

} // namespace sg
