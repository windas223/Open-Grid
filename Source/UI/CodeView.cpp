// =============================================================================
//  Spectra Grid - live displays of Code modules (v16.9), see CodeView.h
// =============================================================================
#include "CodeView.h"
#include "Theme.h"
#include "../Core/SGNodesV5.h"
#include "../Core/SGCppNode.h"
#include <unordered_map>

namespace codeview
{
using namespace sgui;
namespace
{
constexpr int kMaxCmds = 6000, kTextMax = 16384, kWave = 512, kSpec = 160, kState = 64;

struct View
{
    const void* codeKey = nullptr;           // program / module the state belongs to
    sg::script::State st;                    // script: variables of the @draw code
    float state[kState] {};                  // C++: Draw::state()
    std::vector<sg::draw::Cmd> cmds = std::vector<sg::draw::Cmd> ((size_t) kMaxCmds);
    std::vector<char> text = std::vector<char> ((size_t) kTextMax);
    float wave[kWave] {}, spec[kSpec] {};
    double t0 = 0, lastT = 0;
    juce::Point<float> mousePos { -1.0f, -1.0f };
    bool down = false, clickPending = false;
    Stats stats;
    uint32_t lastUse = 0;
};

std::unordered_map<const sg::Node*, View>& views() { static std::unordered_map<const sg::Node*, View> v; return v; }
uint32_t& frameCounter() { static uint32_t f = 0; return f; }

View& viewFor (const sg::Node& n, const void* key)
{
    auto& v = views()[&n];
    if (v.codeKey != key)
    {
        v = View {};
        v.codeKey = key;
        v.t0 = v.lastT = juce::Time::getMillisecondCounterHiRes() * 0.001;
    }
    v.lastUse = frameCounter();
    return v;
}

void spectrumOf (const float* x, int n, float sampleRate, float* out, int bins)
{
    static sg::FFT fft (1024);
    std::complex<float> buf[1024];
    for (int i = 0; i < 1024; ++i)
    {
        const float w = 0.5f - 0.5f * std::cos (sg::kTwoPi * (float) i / 1024.0f);
        buf[i] = { (i < n ? x[n - 1024 + i] : 0.0f) * w, 0.0f };
    }
    fft.perform (buf, false);
    for (int b = 0; b < bins; ++b)
    {
        const float f0 = 20.0f * std::pow (1000.0f, (float) b / (float) bins), f1 = 20.0f * std::pow (1000.0f, (float) (b + 1) / (float) bins);
        int k0 = (int) (f0 / sampleRate * 1024.0f), k1 = (int) (f1 / sampleRate * 1024.0f);
        k0 = juce::jlimit (1, 511, k0); k1 = juce::jlimit (k0, 511, k1);
        float m = 0;
        for (int k = k0; k <= k1; ++k) m = std::max (m, std::abs (buf[k]));
        const float db = 20.0f * std::log10 (std::max (m / 256.0f, 1.0e-7f));
        out[b] = juce::jlimit (0.0f, 1.0f, (db + 72.0f) / 72.0f);
    }
}

void prepareTarget (View& v, sg::draw::Target& t, const sg::Node& n, float w, float h)
{
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    t = sg::draw::Target {};
    t.width = w; t.height = h;
    t.time = (float) (now - v.t0); t.dt = (float) juce::jlimit (0.0, 0.25, now - v.lastT);
    v.lastT = now;
    t.mouseX = v.mousePos.x; t.mouseY = v.mousePos.y; t.mouseDown = v.down ? 1 : 0; t.mouseClicked = v.clickPending ? 1 : 0;
    v.clickPending = false;
    t.state = v.state; t.numState = kState;
    if (const auto* ring = n.displayRing())
    {
        float tmp[1024];
        ring->readLatest (tmp, 1024);
        std::copy (tmp + 1024 - kWave, tmp + 1024, v.wave);
        spectrumOf (tmp, 1024, n.sr > 0 ? n.sr : 48000.0f, v.spec, kSpec);
    }
    t.wave = v.wave; t.waveSize = kWave; t.spectrum = v.spec; t.spectrumSize = kSpec;
    t.cmds = v.cmds.data(); t.maxCmds = kMaxCmds; t.numCmds = 0;
    t.text = v.text.data(); t.textMax = kTextMax; t.textUsed = 0;
}

void render (juce::Graphics& g, juce::Rectangle<float> r, const sg::draw::Target& t, juce::Colour accent)
{
    juce::Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (r.toNearestInt());
    g.setColour (juce::Colour (0xff0b0d11)); g.fillRect (r);
    const float ox = r.getX(), oy = r.getY();
    juce::Path path;
    bool pathOpen = false;          // (juce::Path::isEmpty() is true for a path of only move-tos)
    float th = 1.0f;
    juce::ignoreUnused (accent);
    for (int i = 0; i < t.numCmds; ++i)
    {
        const auto& c = t.cmds[i];
        const auto col = juce::Colour ((juce::uint32) c.rgba);
        auto fin = [] (float v) { return std::isfinite (v) ? juce::jlimit (-1.0e5f, 1.0e5f, v) : 0.0f; };
        const float a0 = fin (c.a[0]), a1 = fin (c.a[1]), a2 = fin (c.a[2]), a3 = fin (c.a[3]), a4 = fin (c.a[4]);
        g.setColour (col);
        switch (c.op)
        {
            case sg::draw::Clear:         g.fillRect (r); break;
            case sg::draw::Line:          g.drawLine (ox + a0, oy + a1, ox + a2, oy + a3, th); break;
            case sg::draw::Rect:          g.drawRect (juce::Rectangle<float> (ox + a0, oy + a1, std::abs (a2), std::abs (a3)), th); break;
            case sg::draw::FillRect:      g.fillRect (juce::Rectangle<float> (ox + a0, oy + a1, std::abs (a2), std::abs (a3))); break;
            case sg::draw::FillRoundRect: g.fillRoundedRectangle (juce::Rectangle<float> (ox + a0, oy + a1, std::abs (a2), std::abs (a3)), std::max (0.0f, a4)); break;
            case sg::draw::Ellipse:       g.drawEllipse (juce::Rectangle<float> (ox + a0, oy + a1, std::abs (a2), std::abs (a3)), th); break;
            case sg::draw::FillEllipse:   g.fillEllipse (juce::Rectangle<float> (ox + a0, oy + a1, std::abs (a2), std::abs (a3))); break;
            case sg::draw::Thickness:     th = juce::jlimit (0.1f, 40.0f, a0); break;
            case sg::draw::MoveTo:        path.startNewSubPath (ox + a0, oy + a1); pathOpen = true; break;
            case sg::draw::LineTo:        if (! pathOpen) { path.startNewSubPath (ox + a0, oy + a1); pathOpen = true; } else path.lineTo (ox + a0, oy + a1); break;
            case sg::draw::ClosePath:     if (pathOpen) path.closeSubPath(); break;
            case sg::draw::StrokePath:    g.strokePath (path, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)); path.clear(); pathOpen = false; break;
            case sg::draw::FillPath:      g.fillPath (path); path.clear(); pathOpen = false; break;
            case sg::draw::Text:
                if (c.textOff >= 0 && c.textOff < t.textUsed)
                {
                    g.setFont (uiFont (juce::jlimit (5.0f, 96.0f, a2)));
                    g.drawSingleLineText (juce::String::fromUTF8 (t.text + c.textOff), juce::roundToInt (ox + a0), juce::roundToInt (oy + a1));
                }
                break;
            case sg::draw::Number:
            {
                const float v = a3;
                const float av = std::abs (v);
                const juce::String s = av >= 1000.0f || av == std::floor (av) ? juce::String (juce::roundToInt (v)) : juce::String (v, av >= 100.0f ? 1 : (av >= 10.0f ? 2 : 3));
                g.setFont (monoFont (juce::jlimit (5.0f, 96.0f, a2)));
                g.drawSingleLineText (s, juce::roundToInt (ox + a0), juce::roundToInt (oy + a1));
                break;
            }
            default: break;
        }
    }
}

void applyParamRequests (sg::Node& n, const sg::draw::Target& t, View& v)
{
    for (int i = 0; i < t.numSet && i < 8; ++i)
    {
        const int idx = t.setIndex[i];
        if (idx < 0 || idx >= n.numParams()) continue;
        const auto& ps = n.spec.params[(size_t) idx];
        const float val = std::isfinite (t.setValue[i]) ? juce::jlimit (ps.minV, ps.maxV, t.setValue[i]) : ps.defV;
        if (val != n.p (idx)) { n.setParam (idx, val); ++v.stats.paramSets; }
    }
}
} // namespace

int displayHeight (const sg::Node& n)
{
    if (auto* sn = dynamic_cast<const sg::ScriptNode*> (&n))
    {
        auto pr = sn->getProgram();
        return pr && pr->ok() && pr->drawHeight > 0 ? pr->drawHeight : 0;
    }
    if (auto* cn = dynamic_cast<const sg::CppCodeNode*> (&n))
        return cn->hasDisplay() ? cn->displayHeight() : 0;
    return 0;
}

bool paint (juce::Graphics& g, juce::Rectangle<float> r, sg::Node& n, juce::Colour accent)
{
    ++frameCounter();
    // forget views of nodes that have not been painted for a while (deleted nodes)
    if ((frameCounter() & 1023) == 0)
        for (auto it = views().begin(); it != views().end();)
            if (frameCounter() - it->second.lastUse > 4096) it = views().erase (it); else ++it;
    if (r.getWidth() < 4.0f || r.getHeight() < 4.0f) return false;
    sg::draw::Target t;
    if (auto* sn = dynamic_cast<sg::ScriptNode*> (&n))
    {
        auto pr = sn->getProgram();
        if (pr == nullptr || ! pr->ok() || pr->drawHeight <= 0) return false;
        auto& v = viewFor (n, pr.get());
        if (v.st.vars.size() != pr->vars.size()) v.st.reset (*pr);
        // the sound's variables / ports from the newest voice; @draw's own variables stay
        for (size_t k = 0; k < pr->vars.size(); ++k)
            if (k < pr->varDraw.size() && pr->varDraw[k] == 0 && k < (size_t) sg::ScriptNode::kSnapVars)
                v.st.vars[k] = (double) sn->snapVars[k].load (std::memory_order_relaxed);
        for (int k = 0; k < 16; ++k) v.st.out[k] = (double) sn->snapOuts[k].load (std::memory_order_relaxed);
        double ins[16], pars[65] {};
        for (int k = 0; k < 16; ++k) ins[k] = (double) sn->snapIns[k].load (std::memory_order_relaxed);
        for (int k = 0; k < n.numParams() && k < 65; ++k) pars[k] = (double) n.p (k);
        prepareTarget (v, t, n, r.getWidth(), r.getHeight());
        sg::script::Env env;
        env.in = ins; env.params = pars;
        const double srate = n.sr > 0 ? n.sr : 48000.0;
        const double bi[] = { srate, juce::MathConstants<double>::pi, juce::MathConstants<double>::twoPi, 0, 0, 60, 261.6256, 0, 0, 0, 0, 0, 0,
                              120, 0, (double) t.time, 0, srate * 0.5, std::exp (1.0), 64, 0, 0 };
        for (size_t k = 0; k < std::size (bi) && k < 24; ++k) env.bi[k] = bi[k];
        const bool ok = sg::script::runDraw (*pr, v.st, env, t);
        v.stats.problem = ok ? juce::String() : juce::String ("@draw: loop limit hit - check while / for");
        applyParamRequests (n, t, v);
        render (g, r, t, accent);
        v.stats.cmds = t.numCmds; ++v.stats.frames;
        if (! ok) { g.setColour (col::warn); g.setFont (uiFont (10.0f, true)); g.drawText (v.stats.problem, r.reduced (4.0f, 2.0f), juce::Justification::bottomLeft, true); }
        return true;
    }
    if (auto* cn = dynamic_cast<sg::CppCodeNode*> (&n))
    {
        auto m = cn->getModule();
        if (m == nullptr || ! cn->hasDisplay()) return false;
        auto& v = viewFor (n, m.get());
        float pars[64] {};
        for (int k = 0; k < n.numParams() && k < 64; ++k) pars[k] = n.p (k);
        prepareTarget (v, t, n, r.getWidth(), r.getHeight());
        t.params = pars; t.numParams = std::min (64, n.numParams());
        const int rc = m->crashed() ? 1 : cn->runDraw (t);
        if (rc == 0)
        {
            applyParamRequests (n, t, v);
            render (g, r, t, accent);
            v.stats.cmds = t.numCmds; ++v.stats.frames; v.stats.problem = {};
        }
        else
        {
            g.setColour (juce::Colour (0xff0b0d11)); g.fillRect (r);
            v.stats.problem = m->crashed() ? juce::String (m->faultText()) : juce::String (m->state.load() == 2 ? "draw() not in the compiled code yet" : "display appears when the code is compiled");
            g.setColour (m->crashed() ? col::error : col::textDim); g.setFont (uiFont (10.0f, true));
            g.drawFittedText (v.stats.problem, r.reduced (6.0f, 4.0f).toNearestInt(), juce::Justification::centred, 3);
        }
        return true;
    }
    return false;
}

void mouse (const sg::Node& n, juce::Point<float> pos, bool down, bool inside)
{
    auto it = views().find (&n);
    if (it == views().end()) return;
    auto& v = it->second;
    if (down && ! v.down) v.clickPending = true;
    v.down = down;
    v.mousePos = inside || down ? pos : juce::Point<float> (-1.0f, -1.0f);
}

Stats stats (const sg::Node& n)
{
    auto it = views().find (&n);
    return it == views().end() ? Stats {} : it->second.stats;
}
} // namespace codeview
