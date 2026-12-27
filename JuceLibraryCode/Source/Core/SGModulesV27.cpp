// =============================================================================
//  Open Grid - v27: ADAA Warp Osc (original implementation)
//    A base wave (sine, triangle, saw, square or a drawn cycle) through a drawn PHASE WARP curve or a drawn
//    FOLD curve. Anti-aliased by second-order antiderivative anti-aliasing applied to the phase: every output
//    sample is the exact triangle-weighted average of the continuous waveform along the true phase path - no
//    oversampling, and a hard-sync reset is integrated at its exact sub-sample time (clean sync sweeps).
//    Amount morphs the warp / fold depth: 17 pre-integrated levels, interpolated (ADAA is linear in the shape,
//    so mixing two levels' outputs is exact for the mixed shape).
//  NOTE: not a separate compile unit - SGEngine.cpp includes this file at its end (compile="0" in the .jucer).
// =============================================================================
#pragma once
#include "SGEngine.h"
#include "SGCurve.h"
#include "SGOscTools.h"
#include <cmath>
#include <algorithm>
#include <array>

namespace sg
{
#ifndef SG_IN
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#endif
#ifndef SG_OUT
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]
#endif

namespace v27impl          // named: this file is compiled inside SGEngine.cpp (no project re-save needed)
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

class AdaaWarpOscNode : public Node, public CurveHost, public DrawnWaveTarget
{
public:
    enum { pTune, pFine, pLevel, pReset, pMode, pWave, pAmount };
    enum { Warp, Fold };
    enum { Sine, Triangle, Saw, Square, Drawn };
    static constexpr int kLevels = 17, kGrid = 1024;

    explicit AdaaWarpOscNode (const NodeSpec& s) : Node (s)
    {
        fm.bind (s);
        for (int i = 0; i < (int) s.params.size(); ++i) if (s.params[(size_t) i].name == "Quality") qIdx = i;
        curve[0].pts = { { 0.0f, 0.0f, 0.0f }, { 0.25f, 0.75f, 0.0f }, { 1.0f, 1.0f, 0.0f } };   // phase warp: a Casio-like bend
        curve[1].pts = { { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } };                          // fold: a line = classic triangle folder
        rebuild();
    }

    // ---- CurveHost (message thread)
    int numCurves() const override { return 2; }
    std::string curveName (int i) const override { return i == 0 ? "Phase Warp" : "Fold Shape"; }
    Curve getCurve (int i) const override { return curve[std::clamp (i, 0, 1)]; }
    void setCurve (int i, const Curve& c) override { curve[std::clamp (i, 0, 1)] = c; curve[std::clamp (i, 0, 1)].sanitize(); rebuild(); }
    std::string xAxisLabel (int i) const override { return i == 0 ? "phase" : "input"; }
    bool bipolarDisplay (int i) const override { return i == 1; }
    // ---- DrawnWaveTarget (message thread): the drawn cycle becomes the base wave
    void setDrawnCycle (const std::vector<float>& cycle) override
    {
        if (cycle.size() < 8) return;
        drawnCycle = cycle;
        setParam (pWave, (float) Drawn);
        rebuild();
    }
    void saveExtra (ExtraData& d) const override
    {
        d.arrays["adaaWarp"] = curve[0].flatten(); d.arrays["adaaFold"] = curve[1].flatten();
        if (! drawnCycle.empty()) d.arrays["adaaDrawn"] = drawnCycle;
    }
    void loadExtra (const ExtraData& d) override
    {
        if (auto it = d.arrays.find ("adaaWarp"); it != d.arrays.end()) curve[0] = Curve::fromFlat (it->second);
        if (auto it = d.arrays.find ("adaaFold"); it != d.arrays.end()) curve[1] = Curve::fromFlat (it->second);
        if (auto it = d.arrays.find ("adaaDrawn"); it != d.arrays.end() && it->second.size() >= 8) drawnCycle = it->second;
        rebuild();
    }
    // message thread (the processor's timer): rebuild when Mode / Wave changed, free retired tables
    void collectGarbage() override
    {
        tables.collect();
        if (pi (pMode) != builtMode || pi (pWave) != builtWave) rebuild();
    }
    void beginBlock (const GlobalInfo&) override { cur = tables.acquire(); }
    void noteOn (int v, const VoiceInfo&) override
    {
        if (pi (pReset) == 0) return;
        auto& s = st[(size_t) std::clamp (v, 0, kMaxVoices - 1)];
        s = V {};
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) std::clamp (c.voice, 0, kMaxVoices - 1)];
        const Tables* t = cur;
        if (t == nullptr) { std::fill (SG_OUT (0, 0), SG_OUT (0, 0) + c.n, 0.0f); copyToRight (out, 0, c.n); return; }
        const float tune = p (pTune) + p (pFine) * 0.01f;
        const float fmAmt = fm.active() ? p (fm.amt) : 0.0f;
        const int fmMode = fm.mode >= 0 ? pi (fm.mode) : 0;
        const float a0 = smoothStart (pAmount), a1 = smoothEnd (pAmount), l0 = smoothStart (pLevel), l1 = smoothEnd (pLevel);
        const float inv = 1.0f / (float) std::max (1, c.n);
        const int m = qIdx >= 0 ? 1 << std::clamp (pi (qIdx), 0, 5) : 1;
        for (int i = 0; i < c.n; ++i)
        {
            const float tt = (float) (i + 1) * inv;
            double hz = pitchToFreq (SG_IN (0, 0)[i] + tune);
            if (! std::isfinite (hz)) hz = 0.0;
            if (fmAmt != 0.0f) hz = fmFreq ((float) hz, SG_IN (fm.port, 0)[i], fmAmt, fmMode);
            const double inc = std::clamp (hz / ((double) c.sr * m), -0.45, 0.45);
            double pmNew = SG_IN (1, 0)[i];
            if (! std::isfinite (pmNew)) pmNew = 0.0;
            pmNew = std::clamp (pmNew, -1.0e4, 1.0e4);                         // a wild input cannot overflow the table index
            float synNew = SG_IN (2, 0)[i];
            if (! std::isfinite (synNew)) synNew = 0.0f;
            const double pmOld = s.pm; const float synOld = s.prevSync;
            // amount -> two neighbouring levels
            const float amt = std::clamp (a0 + (a1 - a0) * tt, 0.0f, 1.0f) * (float) (kLevels - 1);
            const int j0 = std::min ((int) amt, kLevels - 2);
            const float fr = amt - (float) j0;
            float yb[32];
            for (int k = 0; k < m; ++k)
            {
            // m sub-steps per output sample (PM and Sync interpolated), decimated below
            const double fk = (double) (k + 1) / (double) m;
            const double pm = pmOld + (pmNew - pmOld) * fk;
            const float syn = synOld + (synNew - synOld) * (float) fk;
            // this sample interval [n-1, n]: one segment, or two when a sync edge resets the phase inside it
            s.a = s.b; s.na = s.nb;
            const double xStart = s.x;                                         // phase + PM at the start of the interval
            if (syn > 0.0f && s.prevSync <= 0.0f)
            {
                const double f = std::clamp ((double) -s.prevSync / ((double) syn - (double) s.prevSync), 0.0, 1.0);
                const double pmAt = s.pm + (pm - s.pm) * f;
                s.b[0] = { xStart, s.ph + inc * f + pmAt, f, 0.0 };
                s.b[1] = { pmAt, inc * (1.0 - f) + pm, 1.0 - f, f };
                s.nb = 2;
                s.ph = inc * (1.0 - f);
            }
            else
            {
                s.b[0] = { xStart, s.ph + inc + pm, 1.0, 0.0 };
                s.nb = 1;
                s.ph += inc;
            }
            s.prevSync = syn; s.pm = pm;
            s.ph -= std::floor (s.ph);
            s.x = s.ph + pm;
            float y = (1.0f - fr) * eval (t->lv[(size_t) j0], s) + fr * eval (t->lv[(size_t) j0 + 1], s);
            if (! std::isfinite (y)) { y = 0.0f; s = V {}; }
            yb[k] = y;
            }
            SG_OUT (0, 0)[i] = s.dec.run (yb, m) * (l0 + (l1 - l0) * tt);
        }
        copyToRight (out, 0, c.n);
    }

private:
    struct Tables { std::array<Pwl1, kLevels> lv; };
    struct Seg { double x0 = 0, x1 = 0, d = 0, t0 = 0; };                    // path x0 -> x1 over d samples, starting t0 into the interval
    struct V { double ph = 0, x = 0, pm = 0; float prevSync = 0; std::array<Seg, 2> a {}, b {}; int na = 0, nb = 0; OsDecimHQ dec; };
    int qIdx = -1;

    // triangle-weighted average of the shape over the last two intervals (weights rise over the older one, fall over the newer)
    static float eval (const Pwl1& f, const V& s) noexcept
    {
        if (f.n == 0) return 0.0f;
        double acc = 0.0;
        for (int k = 0; k < s.na; ++k) { const auto& g = s.a[k]; acc += f.segment (g.x0, g.x1, g.d, g.t0, g.t0 + g.d); }
        for (int k = 0; k < s.nb; ++k) { const auto& g = s.b[k]; acc += f.segment (g.x0, g.x1, g.d, 1.0 - g.t0, 1.0 - g.t0 - g.d); }
        return (float) acc + f.mean;
    }

    // base waves, one cycle, phase u in 0..1
    float base (int wave, double u) const noexcept
    {
        u -= std::floor (u);
        switch (wave)
        {
            case Triangle: { double q = u + 0.25; q -= std::floor (q); return (float) (4.0 * std::abs (q - 0.5) - 1.0); }
            case Saw:      return (float) (2.0 * u - 1.0);
            case Square:   return u < 0.5 ? 1.0f : -1.0f;
            case Drawn:
                if (! drawnNorm.empty())
                {
                    const double p = u * (double) drawnNorm.size();
                    const int i = (int) p; const float f = (float) (p - (double) i);
                    return drawnNorm[(size_t) i % drawnNorm.size()] * (1.0f - f) + drawnNorm[(size_t) (i + 1) % drawnNorm.size()] * f;
                }
                return (float) std::sin (2.0 * kPiD * u);
            default:       return (float) std::sin (2.0 * kPiD * u);
        }
    }
    // the fold curve extended beyond -1..1 by mirroring (period 4): a line gives the classic triangle folder
    float foldShape (double x) const noexcept
    {
        double m = std::fmod (x + 1.0, 4.0);
        if (m < 0.0) m += 4.0;
        const double u = m <= 2.0 ? m : 4.0 - m;                     // 0..2
        return curve[1].eval ((float) (u * 0.5)) * 2.0f - 1.0f;
    }
    // message thread: integrate the composite shape for every Amount level and publish
    void rebuild()
    {
        builtMode = std::clamp (pi (pMode), 0, 1);
        builtWave = std::clamp (pi (pWave), 0, 4);
        drawnNorm.clear();
        if (! drawnCycle.empty())
        {
            float mx = 1.0e-6f; for (float v : drawnCycle) mx = std::max (mx, std::abs (v));
            drawnNorm.resize (drawnCycle.size());
            for (size_t i = 0; i < drawnCycle.size(); ++i) drawnNorm[i] = drawnCycle[i] / mx;
        }
        auto tb = std::make_unique<Tables>();
        std::vector<float> v ((size_t) kGrid);
        for (int j = 0; j < kLevels; ++j)
        {
            const double amt = (double) j / (kLevels - 1);
            for (int k = 0; k < kGrid; ++k)
            {
                const double ph = (double) k / kGrid;
                float y;
                if (builtMode == Warp)
                {
                    const double warped = curve[0].eval ((float) ph);
                    y = base (builtWave, ph + (warped - ph) * amt);
                }
                else
                {
                    const double gain = 1.0 + 7.0 * amt * amt;            // up to 8x into the fold
                    y = foldShape (gain * base (builtWave, ph));
                }
                v[(size_t) k] = y;
            }
            tb->lv[(size_t) j].build (v);
        }
        tables.publish (std::move (tb));
    }

    FMSlot fm;
    Curve curve[2];
    std::vector<float> drawnCycle, drawnNorm;
    RTObject<Tables> tables;
    Tables* cur = nullptr;
    int builtMode = -1, builtWave = -1;
    std::array<V, kMaxVoices> st {};
};
} // namespace v27impl

void registerV27Modules (Registry& r)
{
    using v27impl::mk;
    auto s = mk ("adaa_warp_osc", "ADAA Warp Osc", Category::Osc,
                 "A base wave through a drawn Phase Warp curve (Mode Warp: x = phase in, y = phase out) or a drawn Fold "
                 "Shape (Mode Fold: the curve is folded back past the edges - a straight line is the classic triangle folder). "
                 "Amount morphs from the plain wave to the full warp / fold (up to 8x into the folder). Draw on the display "
                 "to make your own base wave. Alias-free without oversampling: second-order antiderivative anti-aliasing "
                 "on the phase, and hard sync is integrated at its exact sub-sample time (clean sync sweeps).");
    s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("PM", SigType::Audio), pin ("Sync", SigType::Gate) };
    s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.8f), choice ("Note Reset", { "Free", "Reset" }, 1),
                 choice ("Mode", { "Warp", "Fold" }, 0), choice ("Wave", { "Sine", "Triangle", "Saw", "Square", "Drawn" }, 0),
                 prm ("Amount", 0, 1, 0.5f) };
    s.outs = { pout ("Out", SigType::Audio) };
    addFMPort (s);
    s.params.push_back (choice ("Quality", { "1x (ADAA only)", "2x", "4x", "8x", "16x", "32x" }, 3));   // ADAA + oversampling
    reg<v27impl::AdaaWarpOscNode> (r, s);
}
} // namespace sg
