// =============================================================================
//  Open Grid - module insights (v33), shown in the full-screen view of modules without a dedicated editor
//    FunctionPlot     - Math modules: y = f(x) measured from a private copy of the module (input X swept, the other
//                       inputs at their current values). Hover = crosshair with x / y, wheel = zoom the input range,
//                       double-click = reset. Follows every knob change.
//    SpectrumPreview  - generators (at A3) and effects (white noise in): the output spectrum of a private copy, with a
//                       ghost of the spectrum before the last parameter change and how level / brightness moved.
//  Both render offline on the message thread from a fresh instance (params + extra data copied), throttled, and
//  only when a parameter actually changed - the audio engine is never touched.
// =============================================================================
#pragma once
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
#include <complex>
#include <cstring>
#include <limits>
#include <functional>

namespace sgui::insight
{
// fresh, private copy of a live module (same parameters and drawn / loaded data)
inline std::unique_ptr<sg::Node> cloneNode (const sg::Node& src, float sr)
{
    auto n = sg::Registry::get().create (src.spec.id);
    if (n == nullptr) return nullptr;
    sg::ExtraData d; src.saveExtra (d);
    if (! d.empty()) n->loadExtra (d);
    n->prepare (sr); n->setVoiceReserve (1);
    for (int i = 0; i < src.numParams() && i < n->numParams(); ++i) n->setParam (i, src.p (i));
    n->snapSmoothing(); n->collectGarbage();
    return n;
}

inline uint64_t paramSignature (const sg::Node& n)
{
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < n.numParams(); ++i) { float v = n.p (i); uint32_t b; std::memcpy (&b, &v, 4); h = (h ^ b) * 1099511628211ull; }
    return h;
}

// runs 'samples' samples through a clone; input(port, sampleIndex) supplies every input (NaN = the port's default)
inline std::vector<float> render (sg::Node& n, int samples, const std::function<float (int, int)>& input, int outPort = 0)
{
    std::vector<float> y; y.reserve ((size_t) samples);
    const int ni = (int) n.spec.ins.size(), no = (int) n.spec.outs.size();
    if (no == 0) return y;
    std::vector<std::vector<float>> ib ((size_t) std::max (1, ni) * 2, std::vector<float> (64)), ob ((size_t) no * 2, std::vector<float> (64));
    std::vector<const float*> ip; std::vector<float*> op;
    for (auto& b : ib) ip.push_back (b.data());
    for (auto& b : ob) op.push_back (b.data());
    sg::GlobalInfo gi; gi.sampleRate = 48000.0; gi.playing = false;
    sg::VoiceInfo vi; vi.active = vi.gate = true; vi.note = 57; vi.pitchStart = vi.pitchEnd = 57.0f; vi.velocity = 0.8f;
    n.noteOn (0, vi);
    for (int o = 0; o < samples; o += 64)
    {
        for (int p = 0; p < ni; ++p)
        {
            const auto& ps = n.spec.ins[(size_t) p];
            const float def = ps.def == sg::DefSrc::NotePitch ? 57.0f : ps.def == sg::DefSrc::NoteGate ? 1.0f : ps.def == sg::DefSrc::Velocity ? 0.8f
                            : ps.param >= 0 ? n.p (ps.param) : (ps.type == sg::SigType::Gate ? 1.0f : ps.defValue);
            for (int i = 0; i < 64; ++i)
            {
                float v = input (p, o + i);
                if (std::isnan (v)) v = def;
                ib[(size_t) p * 2][(size_t) i] = ib[(size_t) p * 2 + 1][(size_t) i] = v;
            }
        }
        sg::Ctx c; c.n = 64; c.sr = 48000.0f; c.voice = 0; c.gi = &gi; c.vi = &vi; c.perVoice = true;
        n.beginBlock (gi); n.process (c, ip.data(), op.data());
        gi.sampleCounter += 64;
        for (int i = 0; i < 64 && (int) y.size() < samples; ++i) y.push_back (ob[(size_t) outPort * 2][(size_t) i]);
    }
    return y;
}

//==============================================================================
class FunctionPlot : public juce::Component
{
public:
    static bool suits (const sg::Node& n)
    {
        return (n.spec.cat == sg::Category::Math || n.spec.cat == sg::Category::Phase)      // v36: Phase modules too
               && ! n.spec.ins.empty() && ! n.spec.outs.empty() && ! n.spec.midiNode;
    }
    void refresh (SpectraGridProcessor& proc, int nodeId)
    {
        std::shared_ptr<sg::Node> live;
        { const juce::ScopedLock sl (proc.patchLock); if (auto* e = proc.patch.find (nodeId)) live = e->node; }
        if (live == nullptr) return;
        const uint64_t sig = paramSignature (*live) ^ (uint64_t) (range * 1000.0f);
        if (sig == lastSig && ! ys.empty()) return;
        lastSig = sig; accent = categoryColour (live->spec.cat); name = live->spec.name;
        auto n = cloneNode (*live, 48000.0f);
        if (n == nullptr) return;
        pitchIn = n->spec.ins[0].type == sg::SigType::Pitch;
        constexpr int hold = 24;                               // samples per point: stateful modules settle
        const float lo = pitchIn ? 60.0f - range * 48.0f : -range, hi = pitchIn ? 60.0f + range * 48.0f : range;
        x0 = lo; x1 = hi;
        auto y = render (*n, kPts * hold, [&] (int port, int i) { return port == 0 ? lo + (hi - lo) * (float) (i / hold) / (float) (kPts - 1) : std::numeric_limits<float>::quiet_NaN(); });
        ys.assign (kPts, 0.0f);
        for (int k = 0; k < kPts; ++k) { const float v = (size_t) ((k + 1) * hold - 1) < y.size() ? y[(size_t) ((k + 1) * hold - 1)] : 0.0f; ys[(size_t) k] = std::isfinite (v) ? v : 0.0f; }
        repaint();
    }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (col::panel); g.fillRoundedRectangle (r, 8.0f);
        g.setColour (col::outline); g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);
        g.setColour (col::textDim); g.setFont (uiFont (10.5f, true));
        g.drawText ("FUNCTION  y = f(x)   " + name.toUpperCase(), r.reduced (12.0f, 6.0f).removeFromTop (14.0f), juce::Justification::centredLeft);
        g.drawText ("wheel: zoom x   double-click: reset", r.reduced (12.0f, 6.0f).removeFromTop (14.0f), juce::Justification::centredRight);
        plot = r.reduced (40.0f, 10.0f).withTrimmedTop (20.0f).withTrimmedBottom (14.0f);
        if (ys.empty()) return;
        float lo = *std::min_element (ys.begin(), ys.end()), hi = *std::max_element (ys.begin(), ys.end());
        if (hi - lo < 1.0e-6f) { lo -= 1.0f; hi += 1.0f; }
        const float pad = (hi - lo) * 0.08f; ylo = lo - pad; yhi = hi + pad;
        auto mapX = [&] (float x) { return plot.getX() + (x - x0) / (x1 - x0) * plot.getWidth(); };
        auto mapY = [&] (float y) { return plot.getBottom() - (y - ylo) / (yhi - ylo) * plot.getHeight(); };
        // grid + axes
        g.setColour (col::grid);
        for (int i = 0; i <= 4; ++i) { g.drawHorizontalLine ((int) (plot.getY() + plot.getHeight() * i / 4.0f), plot.getX(), plot.getRight()); g.drawVerticalLine ((int) (plot.getX() + plot.getWidth() * i / 4.0f), plot.getY(), plot.getBottom()); }
        g.setColour (col::textDim.withAlpha (0.6f));
        if (ylo < 0.0f && yhi > 0.0f) g.drawHorizontalLine ((int) mapY (0.0f), plot.getX(), plot.getRight());
        if (x0 < 0.0f && x1 > 0.0f) g.drawVerticalLine ((int) mapX (0.0f), plot.getY(), plot.getBottom());
        g.setFont (uiFont (10.0f));
        g.drawText (fmt (yhi, 2), juce::Rectangle<float> (r.getX() + 2.0f, plot.getY() - 6.0f, 36.0f, 12.0f), juce::Justification::centredRight);
        g.drawText (fmt (ylo, 2), juce::Rectangle<float> (r.getX() + 2.0f, plot.getBottom() - 6.0f, 36.0f, 12.0f), juce::Justification::centredRight);
        g.drawText (fmt (x0, 2), juce::Rectangle<float> (plot.getX() - 10.0f, plot.getBottom() + 1.0f, 60.0f, 12.0f), juce::Justification::centredLeft);
        g.drawText (fmt (x1, 2), juce::Rectangle<float> (plot.getRight() - 50.0f, plot.getBottom() + 1.0f, 60.0f, 12.0f), juce::Justification::centredRight);
        // curve (glow + line)
        juce::Path p;
        for (int k = 0; k < kPts; ++k)
        {
            const float x = mapX (x0 + (x1 - x0) * (float) k / (float) (kPts - 1)), y = mapY (ys[(size_t) k]);
            if (k == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        g.setColour (accent.withAlpha (0.18f)); g.strokePath (p, juce::PathStrokeType (6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (accent); g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        // hover crosshair
        if (hoverX >= plot.getX() && hoverX <= plot.getRight())
        {
            const float u = (hoverX - plot.getX()) / plot.getWidth();
            const int k = juce::jlimit (0, kPts - 1, (int) std::lround (u * (kPts - 1)));
            const float xv = x0 + (x1 - x0) * (float) k / (float) (kPts - 1), yv = ys[(size_t) k];
            const float px = mapX (xv), py = mapY (yv);
            g.setColour (col::text.withAlpha (0.35f));
            g.drawVerticalLine ((int) px, plot.getY(), plot.getBottom()); g.drawHorizontalLine ((int) py, plot.getX(), plot.getRight());
            g.setColour (accent); g.fillEllipse (px - 4.0f, py - 4.0f, 8.0f, 8.0f);
            g.setColour (col::bg); g.fillEllipse (px - 1.5f, py - 1.5f, 3.0f, 3.0f);
            const juce::String t = "x " + fmt (xv, 3) + (pitchIn ? " st" : "") + "   y " + fmt (yv, 4);
            auto tb = juce::Rectangle<float> (0.0f, 0.0f, 150.0f, 20.0f).withPosition (juce::jmin (px + 10.0f, plot.getRight() - 150.0f), juce::jmax (plot.getY(), py - 26.0f));
            g.setColour (col::panel2.withAlpha (0.95f)); g.fillRoundedRectangle (tb, 5.0f);
            g.setColour (col::outline); g.drawRoundedRectangle (tb, 5.0f, 1.0f);
            g.setColour (col::text); g.setFont (uiFont (11.0f, true)); g.drawText (t, tb, juce::Justification::centred);
        }
    }
    void mouseMove (const juce::MouseEvent& e) override { hoverX = (float) e.x; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hoverX = -1.0f; repaint(); }
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { range = juce::jlimit (0.01f, 1000.0f, range * std::pow (1.25f, -w.deltaY * 4.0f)); lastSig = 0; }
    void mouseDoubleClick (const juce::MouseEvent&) override { range = 1.0f; lastSig = 0; }
private:
    static constexpr int kPts = 256;
    std::vector<float> ys;
    float x0 = -1, x1 = 1, ylo = -1, yhi = 1, range = 1.0f, hoverX = -1.0f;
    bool pitchIn = false;
    uint64_t lastSig = 0;
    juce::Colour accent = col::accent;
    juce::String name;
    juce::Rectangle<float> plot;
};

//==============================================================================
class SpectrumPreview : public juce::Component
{
public:
    static bool suits (const sg::Node& n)
    {
        const auto& s = n.spec;
        if (s.outs.empty() || s.outs[0].type != sg::SigType::Audio || s.midiNode || s.cat == sg::Category::IO || s.cat == sg::Category::Plugin) return false;
        if (s.id.rfind ("fft_", 0) == 0 || dynamic_cast<const sg::PitchReadout*> (&n) != nullptr) return false;   // FFT-domain / analysers                     // spectral-domain modules only run inside a Spectral Macro
        static const char* heavy[] = { "resynthx", "resynth", "sampler", "sample", "granular", "convolver", "wavetable" };
        for (auto* h : heavy) if (s.editor == h) return false;
        return true;
    }
    void refresh (SpectraGridProcessor& proc, int nodeId)
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (now - lastMs < 120.0) return;
        std::shared_ptr<sg::Node> live;
        { const juce::ScopedLock sl (proc.patchLock); if (auto* e = proc.patch.find (nodeId)) live = e->node; }
        if (live == nullptr) return;
        if (live->fxAudio) {
            lastMs = now; isFx = true; liveFx = true; accent = categoryColour(live->spec.cat);
            constexpr int N = 2048; std::array<float,N> samples{}; std::array<std::complex<float>,N> b{};
            live->fxAudio->readLatest(samples.data(),N); double rms=0;
            for(int i=0;i<N;++i) { rms += double(samples[i])*samples[i]; b[i]={samples[i]*(0.5f-0.5f*std::cos(sg::kTwoPi*i/N)),0}; }
            sg::FFT::get(N).perform(b.data(),false); cur.assign(kBins,-120.0f); prev.clear();
            for(int k=0;k<kBins;++k) { int a=juce::jlimit(1,N/2-1,int(20*std::pow(1000.0,double(k)/kBins)*N/live->sr)); int e=juce::jlimit(a,N/2-1,int(20*std::pow(1000.0,double(k+1)/kBins)*N/live->sr)); float m=0; for(int q=a;q<=e;++q)m=std::max(m,std::abs(b[q])); cur[k]=20*std::log10(m*4/N+1e-7f); }
            curRms=float(std::sqrt(rms/N)); curCen=0; repaint(); return;
        }
        liveFx = false;
        const uint64_t sig = paramSignature (*live);
        if (sig == lastSig && ! cur.empty()) return;
        lastSig = sig; lastMs = now; accent = categoryColour (live->spec.cat);
        auto n = cloneNode (*live, 48000.0f);
        if (n == nullptr) return;
        bool fx = false; for (auto& i : n->spec.ins) fx |= i.type == sg::SigType::Audio;
        isFx = fx;
        uint32_t seed = 12345u;
        constexpr int N = 8192, pre = 4096;
        auto y = render (*n, N + pre, [&] (int port, int) -> float
        {
            if (fx && n->spec.ins[(size_t) port].type == sg::SigType::Audio) { seed = seed * 1664525u + 1013904223u; return ((float) (seed >> 8) / 8388608.0f - 1.0f) * 0.25f; }
            return std::numeric_limits<float>::quiet_NaN();
        });
        if ((int) y.size() < N + pre) return;
        std::vector<std::complex<float>> b ((size_t) N);
        double rms = 0;
        for (int i = 0; i < N; ++i) { const float v = std::isfinite (y[(size_t) (pre + i)]) ? y[(size_t) (pre + i)] : 0.0f; rms += (double) v * v; b[(size_t) i] = { v * (0.5f - 0.5f * std::cos (sg::kTwoPi * (float) i / (float) N)), 0.0f }; }
        sg::FFT::get (N).perform (b.data(), false);
        std::vector<float> bins ((size_t) kBins, -120.0f);
        double cen = 0, tot = 0;
        for (int k = 0; k < kBins; ++k)
        {
            const float f0 = 20.0f * std::pow (1000.0f, (float) k / kBins), f1 = 20.0f * std::pow (1000.0f, (float) (k + 1) / kBins);
            const int a = juce::jlimit (1, N / 2 - 1, (int) (f0 / 48000.0f * N)), e = juce::jlimit (a, N / 2 - 1, (int) (f1 / 48000.0f * N));
            float m = 0; for (int q = a; q <= e; ++q) m = std::max (m, std::abs (b[(size_t) q]));
            bins[(size_t) k] = 20.0f * std::log10 (m * 4.0f / N + 1.0e-7f);
        }
        for (int q = 1; q < N / 2; ++q) { const double m2 = std::norm (b[(size_t) q]); cen += m2 * q * 48000.0 / N; tot += m2; }
        if (! cur.empty()) { prev = cur; prevRms = curRms; prevCen = curCen; }
        cur = bins; curRms = (float) std::sqrt (rms / N); curCen = tot > 0 ? (float) (cen / tot) : 0.0f;
        repaint();
    }
    bool liveFx = false;
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (col::panel); g.fillRoundedRectangle (r, 8.0f);
        g.setColour (col::outline); g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);
        g.setColour (col::textDim); g.setFont (uiFont (10.5f, true));
        g.drawText (liveFx ? "LIVE OUTPUT SPECTRUM" : isFx ? "SPECTRUM  (white noise in)" : "SPECTRUM  (A3)", r.reduced (12.0f, 6.0f).removeFromTop (14.0f), juce::Justification::centredLeft);
        auto plot = r.reduced (12.0f, 8.0f).withTrimmedTop (18.0f).withTrimmedBottom (prev.empty() ? 12.0f : 30.0f);
        if (cur.empty()) { g.drawText ("Rendering...", plot, juce::Justification::centred); return; }
        if (curRms < 1.0e-6f) { g.setFont (uiFont (11.5f)); g.drawText ("Silent with its inputs unconnected - patch a signal or control into it", plot, juce::Justification::centred); return; }
        const float top = 6.0f, bottom = -96.0f;
        auto yOf = [&] (float db) { return plot.getY() + (top - juce::jlimit (bottom, top, db)) / (top - bottom) * plot.getHeight(); };
        g.setColour (col::grid);
        for (float f : { 100.0f, 1000.0f, 10000.0f }) { const float x = plot.getX() + plot.getWidth() * std::log (f / 20.0f) / std::log (1000.0f); g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom()); }
        for (float db = 0.0f; db >= bottom; db -= 24.0f) g.drawHorizontalLine ((int) yOf (db), plot.getX(), plot.getRight());
        g.setColour (col::textDim.withAlpha (0.7f)); g.setFont (uiFont (9.5f));
        g.drawText ("100", juce::Rectangle<float> (plot.getX() + plot.getWidth() * std::log (5.0f) / std::log (1000.0f) + 2, plot.getBottom() - 12, 30, 12), juce::Justification::left);
        g.drawText ("1k", juce::Rectangle<float> (plot.getX() + plot.getWidth() * std::log (50.0f) / std::log (1000.0f) + 2, plot.getBottom() - 12, 30, 12), juce::Justification::left);
        g.drawText ("10k", juce::Rectangle<float> (plot.getX() + plot.getWidth() * std::log (500.0f) / std::log (1000.0f) + 2, plot.getBottom() - 12, 30, 12), juce::Justification::left);
        auto pathOf = [&] (const std::vector<float>& v, bool close)
        {
            juce::Path p;
            for (int k = 0; k < kBins; ++k) { const float x = plot.getX() + plot.getWidth() * (float) k / (kBins - 1), y = yOf (v[(size_t) k]); if (k == 0) p.startNewSubPath (x, y); else p.lineTo (x, y); }
            if (close) { p.lineTo (plot.getRight(), plot.getBottom()); p.lineTo (plot.getX(), plot.getBottom()); p.closeSubPath(); }
            return p;
        };
        g.setGradientFill (juce::ColourGradient (accent.withAlpha (0.45f), 0, plot.getY(), accent.withAlpha (0.04f), 0, plot.getBottom(), false));
        g.fillPath (pathOf (cur, true));
        g.setColour (accent); g.strokePath (pathOf (cur, false), juce::PathStrokeType (1.4f));
        if (! prev.empty())
        {
            juce::Path dashed; const float dl[] = { 4.0f, 3.0f };
            juce::PathStrokeType (1.2f).createDashedStroke (dashed, pathOf (prev, false), dl, 2);
            g.setColour (col::text.withAlpha (0.55f)); g.fillPath (dashed);
            const float dLevel = 20.0f * std::log10 ((curRms + 1.0e-9f) / (prevRms + 1.0e-9f)), dCen = curCen - prevCen;
            auto info = r.reduced (12.0f, 6.0f).removeFromBottom (16.0f);
            g.setFont (uiFont (11.0f, true));
            auto chip = [&] (const juce::String& t, juce::Colour c, juce::Rectangle<float> box)
            { g.setColour (c.withAlpha (0.15f)); g.fillRoundedRectangle (box, 4.0f); g.setColour (c); g.drawText (t, box, juce::Justification::centred); };
            chip ((dLevel >= 0 ? "Level +" : "Level ") + fmt (dLevel, 1) + " dB", dLevel >= 0 ? col::accent : col::accent2, info.removeFromLeft (112.0f));
            info.removeFromLeft (6.0f);
            chip ((dCen >= 0 ? "Brighter +" : "Darker ") + fmt (std::abs (dCen) >= 1000.0f ? dCen / 1000.0f : dCen, std::abs (dCen) >= 1000.0f ? 2 : 0) + (std::abs (dCen) >= 1000.0f ? " kHz" : " Hz"),
                  dCen >= 0 ? col::select : col::violet, info.removeFromLeft (128.0f));
            info.removeFromLeft (8.0f);
            g.setColour (col::textDim); g.setFont (uiFont (10.0f)); g.drawText ("dashed = before the last change", info, juce::Justification::centredLeft);
        }
    }
private:
    static constexpr int kBins = 220;
    std::vector<float> cur, prev;
    float curRms = 0, prevRms = 0, curCen = 0, prevCen = 0;
    bool isFx = false;
    uint64_t lastSig = 0; double lastMs = 0.0;
    juce::Colour accent = col::accent;
};
} // namespace sgui::insight
