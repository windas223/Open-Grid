// =============================================================================
//  Spectra Grid - modern faces for the v16 modules (see ModernFaces.h)
// =============================================================================
#include "ModernFaces.h"
#include "../Core/SGModulesV16.h"
#include "../Core/SGSpectral.h"
#include "../Core/SGModulesV44.h"
#include "../Core/SGAnalyzer.h"
#include "../Core/SGModMatrix.h"
#include <unordered_map>
#include <array>
#include <complex>

namespace sgui::modern
{
using R = juce::Rectangle<float>;
using P = juce::Point<float>;

bool handles (const std::string& e)
{
    return e == "vector" || e == "macro" || e == "tides" || e == "marbles" || e == "grids" || e == "warps" || e == "stages"
        || e == "neuralnet" || e == "xyzh" || e == "analyzer" || e == "modmatrix" || e == "splitter";
}

float faceHeight (const std::string& e)
{
    if (e == "splitter") return 110.0f;
    if (e == "vector") return 92.0f;
    if (e == "grids") return 76.0f;
    if (e == "stages") return 70.0f;
    if (e == "neuralnet") return 100.0f;
    if (e == "xyzh") return 118.0f;
    if (e == "analyzer") return 96.0f;
    if (e == "modmatrix") return 118.0f;
    return 64.0f;
}

//==============================================================================
// shared look
namespace
{
const juce::Colour cGlass { 0xff12151b }, cLine { 0xff2c323d }, cDim { 0xff6f7885 };

float pn (const sg::Node& n, int i)                     // normalised parameter 0..1
{
    const auto& s = n.spec.params[(size_t) i];
    return s.maxV > s.minV ? (n.p (i) - s.minV) / (s.maxV - s.minV) : 0.0f;
}
void setN (sg::Node& n, int i, float v01)
{
    const auto& s = n.spec.params[(size_t) i];
    n.setParam (i, s.minV + juce::jlimit (0.0f, 1.0f, v01) * (s.maxV - s.minV));
}
void setV (sg::Node& n, int i, float v)
{
    const auto& s = n.spec.params[(size_t) i];
    n.setParam (i, juce::jlimit (s.minV, s.maxV, v));
}

void panel (juce::Graphics& g, R r, juce::Colour acc)
{
    juce::ColourGradient grad (cGlass.brighter (0.06f), r.getX(), r.getY(), cGlass.darker (0.3f), r.getX(), r.getBottom(), false);
    g.setGradientFill (grad);
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour (acc.withAlpha (0.18f));
    g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
}

void glowPath (juce::Graphics& g, const juce::Path& p, juce::Colour c, float w)
{
    g.setColour (c.withAlpha (0.12f)); g.strokePath (p, juce::PathStrokeType (w * 4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (c.withAlpha (0.28f)); g.strokePath (p, juce::PathStrokeType (w * 2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (c);                   g.strokePath (p, juce::PathStrokeType (w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void glowDot (juce::Graphics& g, P c, float rad, juce::Colour col)
{
    for (int k = 3; k >= 1; --k)
    {
        g.setColour (col.withAlpha (0.10f * (float) (4 - k)));
        g.fillEllipse (c.x - rad * (float) k, c.y - rad * (float) k, rad * 2.0f * (float) k, rad * 2.0f * (float) k);
    }
    g.setColour (col.brighter (0.4f)); g.fillEllipse (c.x - rad, c.y - rad, rad * 2.0f, rad * 2.0f);
}

void label (juce::Graphics& g, const juce::String& s, R r, float h, juce::Colour c, juce::Justification j = juce::Justification::centredLeft, bool bold = false)
{
    g.setColour (c); g.setFont (uiFont (h, bold)); g.drawText (s, r, j, true);
}

void bar (juce::Graphics& g, R r, float v, juce::Colour c, const juce::String& name, bool big)
{
    g.setColour (cLine); g.fillRoundedRectangle (r, 2.0f);
    g.setColour (c.withAlpha (0.85f)); g.fillRoundedRectangle (r.withWidth (r.getWidth() * juce::jlimit (0.0f, 1.0f, v)), 2.0f);
    if (name.isNotEmpty()) label (g, name, r.reduced (3.0f, 0.0f), big ? 11.0f : 8.5f, juce::Colours::white.withAlpha (0.85f));
}

double nowSec() { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

//==============================================================================
// Vector Synth: diamond with A (left) B (top) C (right) D (bottom)
struct VecGeom { R pad; P centre; float rad; };
VecGeom vecGeom (R r, bool big)
{
    auto rr = r.reduced (big ? 16.0f : 5.0f);
    const float side = big ? std::min (rr.getHeight(), rr.getWidth() * 0.62f) : rr.getHeight();
    auto pad = rr.removeFromLeft (side).withSizeKeepingCentre (side, side);
    return { pad, pad.getCentre(), side * 0.5f - (big ? 14.0f : 8.0f) };
}
P vecToScreen (const VecGeom& G, float x, float y) { return { G.centre.x + x * G.rad, G.centre.y - y * G.rad }; }

void drawVector (juce::Graphics& g, sg::VectorSynthNode& n, R r, bool big, juce::Colour acc)
{
    const auto G = vecGeom (r, big);
    // diamond and the cross
    juce::Path dia;
    dia.startNewSubPath (vecToScreen (G, -1, 0)); dia.lineTo (vecToScreen (G, 0, 1)); dia.lineTo (vecToScreen (G, 1, 0)); dia.lineTo (vecToScreen (G, 0, -1)); dia.closeSubPath();
    g.setColour (acc.withAlpha (0.06f)); g.fillPath (dia);
    g.setColour (cLine); g.strokePath (dia, juce::PathStrokeType (1.2f));
    g.setColour (cLine.withAlpha (0.6f));
    g.drawLine ({ vecToScreen (G, -1, 0), vecToScreen (G, 1, 0) }, 0.8f); g.drawLine ({ vecToScreen (G, 0, -1), vecToScreen (G, 0, 1) }, 0.8f);

    // live weights tint the corners
    const float lx = n.uiActive.load() ? n.uiX.load() : n.p (sg::VectorSynthNode::pX), ly = n.uiActive.load() ? n.uiY.load() : n.p (sg::VectorSynthNode::pY);
    float w[4]; sg::VectorSynthNode::weights (lx, ly, w);
    const juce::Colour cc[4] = { juce::Colour (0xff5ee8d2), juce::Colour (0xfffeca57), juce::Colour (0xffff7b72), juce::Colour (0xffb48ead) };
    const P corner[4] = { vecToScreen (G, -1, 0), vecToScreen (G, 0, 1), vecToScreen (G, 1, 0), vecToScreen (G, 0, -1) };
    const char* nm[4] = { "A", "B", "C", "D" };
    const auto bankNames = sg::builtinWaveBankNames();
    for (int k = 0; k < 4; ++k)
    {
        const float rad = (big ? 9.0f : 5.0f) + w[k] * (big ? 9.0f : 4.0f);
        g.setColour (cc[k].withAlpha (0.25f + 0.6f * w[k])); g.fillEllipse (corner[k].x - rad, corner[k].y - rad, rad * 2, rad * 2);
        label (g, nm[k], R (corner[k].x - 10, corner[k].y - 7, 20, 14), big ? 12.0f : 8.5f, juce::Colours::white, juce::Justification::centred, true);
    }
    // vector envelope path P0 -> P4
    const int mode = n.pi (sg::VectorSynthNode::pEnvMode);
    juce::Path path;
    for (int k = 0; k < 5; ++k)
    {
        const P pt = vecToScreen (G, n.p (sg::VectorSynthNode::pP0x + k * 2), n.p (sg::VectorSynthNode::pP0y + k * 2));
        if (k == 0) path.startNewSubPath (pt); else path.lineTo (pt);
    }
    if (mode == 2 || mode == 3) path.lineTo (vecToScreen (G, n.p (sg::VectorSynthNode::pP1x), n.p (sg::VectorSynthNode::pP1y)));
    const float dash[] = { 3.0f, 3.0f };
    juce::Path dashed; juce::PathStrokeType (1.0f).createDashedStroke (dashed, path, dash, 2);
    g.setColour (acc.withAlpha (mode == 0 ? 0.15f : 0.55f)); g.fillPath (dashed);
    if (big)
        for (int k = 0; k < 5; ++k)
        {
            const P pt = vecToScreen (G, n.p (sg::VectorSynthNode::pP0x + k * 2), n.p (sg::VectorSynthNode::pP0y + k * 2));
            g.setColour (cGlass); g.fillEllipse (pt.x - 8, pt.y - 8, 16, 16);
            g.setColour (acc.withAlpha (mode == 0 ? 0.35f : 0.9f)); g.drawEllipse (pt.x - 8, pt.y - 8, 16, 16, 1.5f);
            label (g, juce::String (k), R (pt.x - 8, pt.y - 8, 16, 16), 10.0f, juce::Colours::white, juce::Justification::centred, true);
        }
    // the joystick (static) and the live position
    const P js = vecToScreen (G, n.p (sg::VectorSynthNode::pX), n.p (sg::VectorSynthNode::pY));
    g.setColour (juce::Colours::white.withAlpha (0.5f)); g.drawEllipse (js.x - 5, js.y - 5, 10, 10, 1.2f);
    glowDot (g, vecToScreen (G, lx, ly), big ? 5.0f : 3.2f, acc);

    // right side: the four sources with their weights
    auto side = r.reduced (big ? 16.0f : 5.0f).withTrimmedLeft (G.pad.getWidth() + (big ? 24.0f : 8.0f));
    const float rowH = side.getHeight() / 4.0f;
    for (int k = 0; k < 4; ++k)
    {
        auto row = side.removeFromTop (rowH).reduced (0, big ? 6.0f : 2.0f);
        const int b = juce::jlimit (0, (int) bankNames.size() - 1, n.pi (sg::VectorSynthNode::pBankA + k * 3));
        juce::String s = juce::String (nm[k]) + "  " + (bankNames.empty() ? juce::String() : juce::String (bankNames[(size_t) b]));
        if (big)
        {
            label (g, s, row.removeFromTop (row.getHeight() * 0.5f), 13.0f, cc[k], juce::Justification::centredLeft, true);
            bar (g, row.reduced (0, 3.0f), w[k], cc[k], juce::String (juce::roundToInt (w[k] * 100.0f)) + " %", true);
        }
        else bar (g, row, w[k], cc[k], s, false);
    }
    if (big)
    {
        static const char* modes[] = { "Vector env off", "One-shot", "Looping", "Loop until release" };
        label (g, modes[juce::jlimit (0, 3, mode)], R (G.pad.getX(), G.pad.getBottom() - 4, G.pad.getWidth(), 18), 12.0f, cDim, juce::Justification::centred);
    }
}

//==============================================================================
// Macro Osc: engine name, 4 x 4 engine grid, live scope, macro bars
struct MacroGeom { R grid, scope, bars, name; };
MacroGeom macroGeom (R r, bool big)
{
    auto rr = r.reduced (big ? 16.0f : 5.0f);
    MacroGeom G;
    G.grid = rr.removeFromLeft (big ? std::min (rr.getHeight(), 260.0f) : rr.getHeight()).withSizeKeepingCentre (big ? std::min (rr.getHeight(), 260.0f) : rr.getHeight(), big ? std::min (rr.getHeight(), 260.0f) : rr.getHeight());
    rr.removeFromLeft (big ? 20.0f : 6.0f);
    G.name = rr.removeFromTop (big ? 30.0f : 13.0f);
    G.bars = rr.removeFromBottom (big ? 3 * 26.0f : 3 * 7.0f + 2.0f);
    G.scope = rr.reduced (0, big ? 8.0f : 2.0f);
    return G;
}

void drawMacro (juce::Graphics& g, sg::MacroOscNode& n, R r, bool big, juce::Colour acc)
{
    const auto G = macroGeom (r, big);
    const int eng = juce::jlimit (0, 15, n.pi (sg::MacroOscNode::pModel));
    const auto& names = sg::MacroOscNode::engineNames();
    const float cw = G.grid.getWidth() / 4.0f;
    for (int i = 0; i < 16; ++i)
    {
        auto cell = R (G.grid.getX() + (float) (i % 4) * cw, G.grid.getY() + (float) (i / 4) * cw, cw, cw).reduced (big ? 3.0f : 1.2f);
        const juce::Colour c = i >= 13 ? juce::Colour (0xffff7b72) : i >= 9 ? juce::Colour (0xffb48ead) : i >= 5 ? juce::Colour (0xfffeca57) : acc;
        g.setColour (i == eng ? c : c.withAlpha (0.16f)); g.fillRoundedRectangle (cell, big ? 4.0f : 2.0f);
        if (big) label (g, names[(size_t) i], cell.reduced (3.0f), 10.0f, i == eng ? juce::Colours::black : juce::Colours::white.withAlpha (0.7f), juce::Justification::centred);
    }
    label (g, names[(size_t) eng], G.name, big ? 22.0f : 10.5f, juce::Colours::white, juce::Justification::centredLeft, true);
    if (big) label (g, "engine " + juce::String (eng + 1) + " / 16", G.name, 12.0f, cDim, juce::Justification::centredRight);
    // scope
    float buf[128]; const int w = n.scopeW.load (std::memory_order_relaxed);
    float pk = 1.0e-3f;
    for (int i = 0; i < 128; ++i) { buf[i] = n.scopeBuf[(w + i) & 127]; pk = std::max (pk, std::abs (buf[i])); }
    juce::Path sp;
    for (int i = 0; i < 128; ++i)
    {
        const float x = G.scope.getX() + G.scope.getWidth() * (float) i / 127.0f, y = G.scope.getCentreY() - buf[i] / pk * G.scope.getHeight() * 0.45f;
        if (i == 0) sp.startNewSubPath (x, y); else sp.lineTo (x, y);
    }
    g.setColour (cLine); g.drawHorizontalLine ((int) G.scope.getCentreY(), G.scope.getX(), G.scope.getRight());
    if (pk > 2.0e-3f) glowPath (g, sp, acc, big ? 1.8f : 1.1f);
    else if (big)
    {
        // nothing playing: describe the engine instead of a flat line
        static const char* what[16] = {
            "Two oscillators, saw to square (Morph), pulse width (Timbre), detune up to two octaves (Harmonics), sub on Aux",
            "Triangle / saw (Harmonics) through a wavefolder (Timbre) with asymmetry (Morph)",
            "Two-operator FM: ratio (Harmonics), index (Timbre), modulator feedback (Morph)",
            "Windowed formant bursts: formant (Timbre), second formant (Harmonics), width (Morph)",
            "24 partials with a spectral bump: centre (Timbre), width (Morph), odd / even (Harmonics)",
            "The built-in wavetables: bank (Harmonics), position (Timbre), lo-fi phase steps (Morph)",
            "Four-voice chords: chord type (Harmonics), inversion (Timbre), saw to square (Morph)",
            "A voice through three formant filters: vowel (Timbre), formant shift (Harmonics), breath (Morph)",
            "Eight drifting saws: spread (Harmonics), drift (Timbre), saw to soft (Morph)",
            "Noise through a resonant filter around the note: cutoff (Timbre), resonance (Harmonics), LP / BP / HP (Morph)",
            "Random impulses ringing near the note: density (Timbre), spread (Harmonics), diffusion (Morph)",
            "Plucked string (Karplus-Strong): pluck position (Harmonics), brightness (Timbre), decay (Morph)",
            "Eight struck modes: material (Harmonics: string, bar, bell), mallet (Timbre), decay (Morph)",
            "Bass drum: pitch punch (Harmonics), click + drive (Timbre), decay (Morph) - struck by the gate",
            "Snare: snappy noise (Harmonics), tone (Timbre), decay (Morph) - struck by the gate",
            "Hi-hat: metal to noise (Harmonics), brightness (Timbre), decay (Morph) - struck by the gate" };
        label (g, what[eng], G.scope.reduced (10.0f, 0).withTrimmedBottom (G.scope.getHeight() * 0.5f + 6.0f).withTrimmedTop (G.scope.getHeight() * 0.5f - 40.0f),
               14.0f, juce::Colours::white.withAlpha (0.8f), juce::Justification::centred);
        label (g, "live output - hold Audition or play a note to see it here", G.scope.withTrimmedTop (G.scope.getHeight() * 0.5f + 8.0f).withHeight (18.0f),
               11.0f, cDim, juce::Justification::centred);
    }
    // envelope (LPG / percussion) as a side meter
    const float env = juce::jlimit (0.0f, 1.0f, n.uiEnv.load());
    g.setColour (acc.withAlpha (0.7f)); g.fillRect (R (G.scope.getRight() - 3.0f, G.scope.getBottom() - G.scope.getHeight() * env, 3.0f, G.scope.getHeight() * env));
    // macro bars
    const char* bn[3] = { "Harmonics", "Timbre", "Morph" };
    const int bp[3] = { sg::MacroOscNode::pHarm, sg::MacroOscNode::pTimbre, sg::MacroOscNode::pMorph };
    const juce::Colour bc[3] = { juce::Colour (0xfffeca57), acc, juce::Colour (0xffb48ead) };
    auto bars = G.bars;
    for (int k = 0; k < 3; ++k)
    {
        auto b = bars.removeFromTop (bars.getHeight() / (float) (3 - k)).reduced (0, big ? 3.0f : 0.8f);
        bar (g, b, pn (n, bp[k]), bc[k], big ? juce::String (bn[k]) : juce::String(), big);
    }
}

//==============================================================================
// Tidal Modulator: the shape with the four output phases
void drawTides (juce::Graphics& g, sg::TidalModNode& n, R r, bool big, juce::Colour acc)
{
    auto rr = r.reduced (big ? 16.0f : 5.0f);
    auto meters = rr.removeFromRight (big ? 90.0f : 22.0f);
    rr.removeFromRight (big ? 14.0f : 4.0f);
    const float shape = pn (n, sg::TidalModNode::pShape), slope = pn (n, sg::TidalModNode::pSlope), smooth = pn (n, sg::TidalModNode::pSmooth);
    juce::Path sp;
    const int N = big ? 240 : 80;
    for (int i = 0; i <= N; ++i)
    {
        const float ph = (float) i / (float) N;
        float y = sg::TidalModNode::shapeAt (ph, shape, slope, smooth);
        const float x = rr.getX() + rr.getWidth() * ph, yy = rr.getBottom() - y * rr.getHeight();
        if (i == 0) sp.startNewSubPath (x, yy); else sp.lineTo (x, yy);
    }
    juce::Path fill (sp); fill.lineTo (rr.getRight(), rr.getBottom()); fill.lineTo (rr.getX(), rr.getBottom()); fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (acc.withAlpha (0.25f), rr.getX(), rr.getY(), acc.withAlpha (0.0f), rr.getX(), rr.getBottom(), false));
    g.fillPath (fill);
    glowPath (g, sp, acc, big ? 2.0f : 1.2f);
    // slope marker
    g.setColour (juce::Colours::white.withAlpha (0.25f));
    g.drawVerticalLine ((int) (rr.getX() + rr.getWidth() * slope), rr.getY(), rr.getBottom());
    const juce::Colour oc[4] = { acc, juce::Colour (0xfffeca57), juce::Colour (0xffff7b72), juce::Colour (0xffb48ead) };
    for (int k = 0; k < 4; ++k)
    {
        const float ph = n.uiPhase[k].load(), v = n.uiOut[k].load();
        glowDot (g, { rr.getX() + rr.getWidth() * ph, rr.getBottom() - juce::jlimit (0.0f, 1.0f, v) * rr.getHeight() }, big ? 4.5f : 2.5f, oc[k]);
        const float mw = meters.getWidth() / 4.0f;
        auto m = R (meters.getX() + mw * (float) k, meters.getY(), mw, meters.getHeight()).reduced (big ? 4.0f : 0.8f, 0);
        g.setColour (cLine); g.fillRoundedRectangle (m, 1.5f);
        const float h = m.getHeight() * juce::jlimit (0.0f, 1.0f, std::abs (v));
        g.setColour (oc[k]); g.fillRoundedRectangle (m.withTop (m.getBottom() - h), 1.5f);
        if (big) label (g, juce::String (k + 1), m.withTop (m.getBottom() - 16), 10.0f, juce::Colours::black, juce::Justification::centred, true);
    }
    if (big)
    {
        static const char* modes[] = { "AD envelope", "Cycle", "AR envelope" };
        static const char* outs[] = { "phase shifted", "amplitude", "frequency ratios", "slopes" };
        label (g, juce::String (modes[juce::jlimit (0, 2, n.pi (sg::TidalModNode::pMode))]) + "  -  outputs: " + outs[juce::jlimit (0, 3, n.pi (sg::TidalModNode::pOutMode))]
               + "    drag: left/right = slope, up/down = shape", R (rr.getX(), r.getY() + 2, rr.getWidth(), 14), 11.0f, cDim);
    }
}

//==============================================================================
// Random Sampler: distribution, recent values, deja vu loop
void drawMarbles (juce::Graphics& g, sg::RandomSamplerNode& n, R r, bool big, juce::Colour acc)
{
    auto rr = r.reduced (big ? 16.0f : 5.0f);
    auto dist = rr.removeFromLeft (rr.getWidth() * (big ? 0.28f : 0.3f));
    rr.removeFromLeft (big ? 14.0f : 4.0f);
    auto ring = rr.removeFromRight (rr.getHeight());
    rr.removeFromRight (big ? 14.0f : 4.0f);
    // distribution of the X values (Spread / Bias), estimated with the module's own function
    const float spread = pn (n, sg::RandomSamplerNode::pXSpread), bias = pn (n, sg::RandomSamplerNode::pXBias);
    float hist[48] {}; float mx = 1e-6f;
    for (int i = 0; i < 2000; ++i)
    {
        const float u = ((float) i + 0.5f) / 2000.0f;
        const float x = sg::RandomSamplerNode::distribute (u, spread, bias);
        float& h = hist[juce::jlimit (0, 47, (int) (x * 47.99f))]; h += 1.0f; mx = std::max (mx, h);
    }
    for (int i = 0; i < 48; ++i)
    {
        const float h = dist.getHeight() * std::sqrt (hist[i] / mx);
        const float y = dist.getBottom() - dist.getHeight() * (float) i / 48.0f - dist.getHeight() / 48.0f;
        g.setColour (acc.withAlpha (0.25f + 0.5f * hist[i] / mx));
        g.fillRect (R (dist.getX(), y, h * dist.getWidth() / dist.getHeight(), dist.getHeight() / 48.0f - 0.3f));
    }
    g.setColour (cLine); g.drawVerticalLine ((int) dist.getX(), dist.getY(), dist.getBottom());
    // recent X1 values, newest on the right
    const int w = n.uiHistW.load();
    juce::Path tr;
    for (int i = 0; i < 32; ++i)
    {
        const float v = juce::jlimit (0.0f, 1.0f, n.uiHist[(w + i) & 31].load());
        const float x = rr.getX() + rr.getWidth() * (float) i / 31.0f, y = rr.getBottom() - v * rr.getHeight();
        if (i == 0) tr.startNewSubPath (x, y); else { tr.lineTo (x, tr.getCurrentPosition().y); tr.lineTo (x, y); }
        g.setColour ((i == 31 ? juce::Colours::white : acc).withAlpha (0.25f + 0.75f * (float) i / 31.0f));
        g.fillEllipse (x - 2, y - 2, 4, 4);
    }
    g.setColour (acc.withAlpha (0.35f)); g.strokePath (tr, juce::PathStrokeType (1.0f));
    // deja vu loop ring
    const int len = juce::jlimit (1, 16, n.pi (sg::RandomSamplerNode::pLength)), pos = n.uiLoopPos.load();
    const float deja = pn (n, sg::RandomSamplerNode::pDejaVu);
    const auto c = ring.getCentre(); const float rad = ring.getWidth() * 0.38f;
    for (int i = 0; i < len; ++i)
    {
        const float a = juce::MathConstants<float>::twoPi * (float) i / (float) len - juce::MathConstants<float>::halfPi;
        const P q { c.x + std::cos (a) * rad, c.y + std::sin (a) * rad };
        const bool cur = i == ((pos - 1 + len) % len);
        const float dr = big ? 5.0f : 2.2f;
        if (cur) glowDot (g, q, dr, juce::Colour (0xfffeca57));
        else { g.setColour (acc.withAlpha (0.25f + 0.6f * deja)); g.fillEllipse (q.x - dr, q.y - dr, dr * 2, dr * 2); }
    }
    label (g, juce::String (juce::roundToInt (deja * 100.0f)) + (big ? "% deja vu" : "%"), ring.withSizeKeepingCentre (ring.getWidth(), 16), big ? 12.0f : 7.5f,
           juce::Colours::white.withAlpha (0.85f), juce::Justification::centred);
    if (big) label (g, "drag the distribution: up/down = bias, left/right = spread", R (rr.getX(), r.getY() + 2, rr.getWidth(), 14), 11.0f, cDim);
}

//==============================================================================
// Topographic Drums: 3 lanes x 32 steps at the current map position + the map
struct GridsGeom { R lanes, map; };
GridsGeom gridsGeom (R r, bool big)
{
    auto rr = r.reduced (big ? 16.0f : 5.0f);
    GridsGeom G;
    const float ms = big ? std::min (rr.getHeight(), 240.0f) : rr.getHeight();
    G.map = rr.removeFromRight (ms).withSizeKeepingCentre (ms, ms);
    rr.removeFromRight (big ? 18.0f : 5.0f);
    G.lanes = rr;
    return G;
}

void drawGrids (juce::Graphics& g, sg::TopoDrumsNode& n, R r, bool big, juce::Colour acc)
{
    const auto G = gridsGeom (r, big);
    const float mx = pn (n, sg::TopoDrumsNode::pMapX), my = pn (n, sg::TopoDrumsNode::pMapY);
    const int cur = n.uiStep.load(), hits = n.uiHits.load();
    const juce::Colour lc[3] = { juce::Colour (0xffff7b72), juce::Colour (0xfffeca57), acc };
    const char* ln[3] = { "BD", "SD", "HH" };
    auto lanes = G.lanes;
    if (big) lanes.removeFromTop (18.0f);
    const float lh = lanes.getHeight() / 3.0f;
    const float labW = big ? 30.0f : 0.0f;
    const float sw = (lanes.getWidth() - labW) / 32.0f;
    for (int k = 0; k < 3; ++k)
    {
        const float dens = pn (n, sg::TopoDrumsNode::pDensBD + k);
        const float thr = (1.0f - dens) * 255.0f;
        auto lane = R (lanes.getX(), lanes.getY() + lh * (float) k, lanes.getWidth(), lh).reduced (0, big ? 4.0f : 1.0f);
        if (big) label (g, ln[k], lane.removeFromLeft (labW), 12.0f, lc[k], juce::Justification::centredLeft, true);
        for (int s = 0; s < 32; ++s)
        {
            const float inten = (float) sg::TopoDrumsNode::intensity (k, s, mx, my);
            auto cell = R (lane.getX() + sw * (float) s, lane.getY(), sw, lane.getHeight()).reduced (big ? 1.2f : 0.35f, 0);
            const bool plays = dens > 0.0f && inten > thr;
            const float h = cell.getHeight() * (0.15f + 0.85f * inten / 252.0f);
            g.setColour ((s % 4 == 0 ? cLine.brighter (0.15f) : cLine).withAlpha (0.7f)); g.fillRect (cell);
            g.setColour (plays ? lc[k].withAlpha (0.95f) : lc[k].withAlpha (0.18f));
            g.fillRect (cell.withTop (cell.getBottom() - h));
            if (s == cur && (hits >> k & 1)) { g.setColour (juce::Colours::white); g.fillRect (cell.withTop (cell.getBottom() - h)); }
        }
    }
    // playhead
    g.setColour (juce::Colours::white.withAlpha (0.55f));
    const float px = lanes.getX() + labW + sw * ((float) cur + 0.5f);
    g.drawVerticalLine ((int) px, lanes.getY(), lanes.getBottom());
    // the map: 3 x 3 nodes, position dot
    static const char* nodeNames[9] = { "4/4", "House", "Techno", "Break", "Hip-hop", "DnB", "Shuffle", "Sparse", "Electro" };
    g.setColour (cLine); g.drawRoundedRectangle (G.map, 3.0f, 1.0f);
    for (int i = 0; i < 9; ++i)
    {
        const P q { G.map.getX() + G.map.getWidth() * (float) (i % 3) * 0.5f, G.map.getY() + G.map.getHeight() * (float) (i / 3) * 0.5f };
        const P qq { juce::jlimit (G.map.getX() + 3, G.map.getRight() - 3, q.x), juce::jlimit (G.map.getY() + 3, G.map.getBottom() - 3, q.y) };
        g.setColour (acc.withAlpha (0.35f)); g.fillEllipse (qq.x - 2, qq.y - 2, 4, 4);
        if (big) label (g, nodeNames[i], R (qq.x - 30, qq.y + (i / 3 == 2 ? -18.0f : 3.0f), 60, 14), 10.0f, cDim, juce::Justification::centred);
    }
    const P dot { G.map.getX() + G.map.getWidth() * mx, G.map.getY() + G.map.getHeight() * my };
    g.setColour (acc.withAlpha (0.25f)); g.drawHorizontalLine ((int) dot.y, G.map.getX(), G.map.getRight()); g.drawVerticalLine ((int) dot.x, G.map.getY(), G.map.getBottom());
    glowDot (g, dot, big ? 6.0f : 3.0f, acc);
    if (big) label (g, "map: drag to blend the nine rhythms    lanes: density sets how much of each part plays (bright = plays)", R (G.lanes.getX(), r.getY() + 4, G.lanes.getWidth() + G.map.getWidth(), 14), 11.0f, cDim);
}

//==============================================================================
// Meta Modulator: carrier + modulator traces and the algorithm wheel
void drawWarps (juce::Graphics& g, sg::MetaModNode& n, R r, bool big, juce::Colour acc)
{
    auto rr = r.reduced (big ? 16.0f : 5.0f);
    auto wheel = rr.removeFromRight (rr.getHeight());
    rr.removeFromRight (big ? 16.0f : 5.0f);
    float a[64], b[64]; float pk = 1.0e-3f; const int w = n.scopeW.load();
    for (int i = 0; i < 64; ++i) { a[i] = n.scopeA[(w + i) & 63]; b[i] = n.scopeB[(w + i) & 63]; pk = std::max ({ pk, std::abs (a[i]), std::abs (b[i]) }); }
    auto trace = [&] (const float* d, R area, juce::Colour c)
    {
        juce::Path p;
        for (int i = 0; i < 64; ++i)
        {
            const float x = area.getX() + area.getWidth() * (float) i / 63.0f, y = area.getCentreY() - d[i] / pk * area.getHeight() * 0.45f;
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        g.setColour (cLine); g.drawHorizontalLine ((int) area.getCentreY(), area.getX(), area.getRight());
        glowPath (g, p, c, big ? 1.6f : 1.0f);
    };
    auto top = rr.removeFromTop (rr.getHeight() * 0.5f);
    trace (a, top.reduced (0, 1.0f), acc);
    trace (b, rr.reduced (0, 1.0f), juce::Colour (0xfffeca57));
    if (big) { label (g, "Carrier", top.removeFromTop (14), 11.0f, acc); label (g, "Modulator", rr.removeFromTop (14), 11.0f, juce::Colour (0xfffeca57)); }
    // algorithm wheel
    const auto& names = sg::MetaModNode::algoNames();
    const float algo = n.p (sg::MetaModNode::pAlgo), timbre = pn (n, sg::MetaModNode::pTimbre);
    const auto c = wheel.getCentre(); const float rad = wheel.getWidth() * (big ? 0.36f : 0.4f);
    juce::Path arc; arc.addCentredArc (c.x, c.y, rad, rad, 0.0f, 0.0f, juce::MathConstants<float>::twoPi * timbre, true);
    g.setColour (cLine); g.drawEllipse (c.x - rad, c.y - rad, rad * 2, rad * 2, big ? 3.0f : 2.0f);
    g.setColour (juce::Colour (0xfffeca57).withAlpha (0.8f)); g.strokePath (arc, juce::PathStrokeType (big ? 3.0f : 2.0f));
    for (int i = 0; i < 8; ++i)
    {
        const float an = juce::MathConstants<float>::twoPi * (float) i / 8.0f - juce::MathConstants<float>::halfPi;
        const P q { c.x + std::cos (an) * rad, c.y + std::sin (an) * rad };
        const float prox = std::max (0.0f, 1.0f - std::abs (algo - (float) i));
        g.setColour (acc.withAlpha (0.25f + 0.75f * prox)); g.fillEllipse (q.x - 2.5f, q.y - 2.5f, 5, 5);
        if (big)
        {
            const P t { c.x + std::cos (an) * (rad + 30.0f), c.y + std::sin (an) * (rad + 18.0f) };
            label (g, names[(size_t) i], R (t.x - 45, t.y - 7, 90, 14), 10.0f, prox > 0.5f ? juce::Colours::white : cDim, juce::Justification::centred);
        }
    }
    const float an = juce::MathConstants<float>::twoPi * algo / 8.0f - juce::MathConstants<float>::halfPi;
    glowDot (g, { c.x + std::cos (an) * rad, c.y + std::sin (an) * rad }, big ? 5.0f : 2.8f, acc);
    const int ai = juce::jlimit (0, 7, juce::roundToInt (algo));
    label (g, big ? juce::String (names[(size_t) ai]) : juce::String (names[(size_t) ai]).substring (0, 7), R (c.x - rad, c.y - 8, rad * 2, 16), big ? 13.0f : 7.5f,
           juce::Colours::white, juce::Justification::centred, big);
}

//==============================================================================
// Segment Generator: the segments as a curve with draggable points
struct StagePts { std::vector<P> pts; std::vector<int> seg; int count = 0; float total = 0; };
StagePts stagePoints (sg::SegmentGenNode& n, R area)
{
    using S = sg::SegmentGenNode;
    StagePts sp;
    float tot = 0; int cnt = 0;
    for (int s = 0; s < S::kSeg; ++s) { if (n.pi (S::typ (s)) == 2) break; tot += std::log1p (n.p (S::tim (s)) / 10.0f) + 0.2f; ++cnt; }
    sp.count = cnt; sp.total = std::max (0.001f, tot);
    float t = 0;
    sp.pts.push_back ({ area.getX(), area.getBottom() }); sp.seg.push_back (-1);
    for (int s = 0; s < cnt; ++s)
    {
        t += std::log1p (n.p (S::tim (s)) / 10.0f) + 0.2f;
        sp.pts.push_back ({ area.getX() + area.getWidth() * t / sp.total, area.getBottom() - n.p (S::lvl (s)) * area.getHeight() });
        sp.seg.push_back (s);
    }
    return sp;
}

void drawStages (juce::Graphics& g, sg::SegmentGenNode& n, R r, bool big, juce::Colour acc)
{
    using S = sg::SegmentGenNode;
    auto area = r.reduced (big ? 24.0f : 7.0f, big ? 24.0f : 7.0f);
    const auto sp = stagePoints (n, area);
    const int sus = n.pi (S::pSustain) - 1, loop = n.pi (S::pLoop), cur = n.uiSeg.load();
    // segment bands
    for (int k = 1; k < (int) sp.pts.size(); ++k)
    {
        const int s = sp.seg[(size_t) k];
        auto band = R (sp.pts[(size_t) k - 1].x, area.getY(), sp.pts[(size_t) k].x - sp.pts[(size_t) k - 1].x, area.getHeight());
        g.setColour (s == cur ? acc.withAlpha (0.14f) : (k % 2 ? cLine.withAlpha (0.25f) : cLine.withAlpha (0.1f)));
        g.fillRect (band);
        if (s == sus) { g.setColour (juce::Colour (0xfffeca57).withAlpha (0.6f)); g.drawVerticalLine ((int) band.getRight(), area.getY(), area.getBottom()); }
        if (big) label (g, "S" + juce::String (s + 1) + (n.pi (S::typ (s)) == 1 ? " step" : ""), band.withHeight (14).translated (0, -16), 10.0f, s == cur ? acc : cDim, juce::Justification::centred);
    }
    // the curve
    juce::Path path; path.startNewSubPath (sp.pts[0]);
    for (int k = 1; k < (int) sp.pts.size(); ++k)
    {
        const int s = sp.seg[(size_t) k];
        const P a = sp.pts[(size_t) k - 1], b = sp.pts[(size_t) k];
        if (n.pi (S::typ (s)) == 1) { path.lineTo (a.x, b.y); path.lineTo (b); continue; }
        const float sh = n.p (S::shp (s));
        for (int i = 1; i <= 16; ++i)
        {
            const float x = (float) i / 16.0f;
            const float e = std::abs (sh) < 1e-4f ? x : (std::exp (sh * 5.0f * x) - 1.0f) / (std::exp (sh * 5.0f) - 1.0f);
            path.lineTo (a.x + (b.x - a.x) * x, a.y + (b.y - a.y) * e);
        }
    }
    juce::Path fill (path); fill.lineTo (sp.pts.back().x, area.getBottom()); fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (acc.withAlpha (0.22f), area.getX(), area.getY(), acc.withAlpha (0.0f), area.getX(), area.getBottom(), false));
    g.fillPath (fill);
    glowPath (g, path, acc, big ? 2.0f : 1.2f);
    for (int k = 1; k < (int) sp.pts.size(); ++k)
    {
        const P q = sp.pts[(size_t) k];
        const float rd = big ? 6.0f : 2.6f;
        g.setColour (cGlass); g.fillEllipse (q.x - rd, q.y - rd, rd * 2, rd * 2);
        g.setColour (acc); g.drawEllipse (q.x - rd, q.y - rd, rd * 2, rd * 2, big ? 1.8f : 1.0f);
    }
    if (loop != 0 && sp.count > 0)
    {
        g.setColour (juce::Colour (0xffb48ead));
        juce::Path lp; lp.addArrow ({ sp.pts.back().x, area.getBottom() + (big ? 10.0f : 4.0f), area.getX(), area.getBottom() + (big ? 10.0f : 4.0f) }, 1.0f, big ? 8.0f : 4.0f, big ? 8.0f : 4.0f);
        g.fillPath (lp);
    }
    // live value
    const float v = juce::jlimit (0.0f, 1.0f, n.uiValue.load());
    if (cur >= 0 && cur < sp.count)
    {
        const P a = sp.pts[(size_t) cur], b = sp.pts[(size_t) cur + 1];
        const float dur = std::max (1.0e-4f, n.p (S::tim (cur)) * 0.001f * n.p (S::pTimeScale));
        const float t = juce::jlimit (0.0f, 1.0f, n.uiPos.load() / dur);
        glowDot (g, { a.x + (b.x - a.x) * t, area.getBottom() - v * area.getHeight() }, big ? 5.0f : 2.8f, juce::Colours::white);
    }
    g.setColour (acc.withAlpha (0.8f)); g.fillRect (R (r.getRight() - (big ? 10.0f : 4.0f), area.getBottom() - v * area.getHeight(), big ? 6.0f : 2.5f, v * area.getHeight()));
    if (big) label (g, "drag a point: up/down = level, left/right = time, Alt + drag = curve", R (area.getX(), r.getBottom() - 18, area.getWidth(), 14), 11.0f, cDim);
}

//==============================================================================
// v44 NEURAL NET: the network itself - neurons glow with their activation, wires are coloured by weight
// (warm = positive, cool = negative). Chips on top: Mode, Size, Teach, Clear. Chaos mode: drag = Morph.
const juce::Colour cWarm { 0xffffa94d }, cCool { 0xff4dabf7 }, cTeach { 0xffff6b9a };
struct NnGeom { R chips, net, status; R mode[3], size[3], teach, clear; };
NnGeom nnGeom (R r, bool big)
{
    NnGeom G;
    auto rr = r.reduced (big ? 14.0f : 4.0f, big ? 12.0f : 3.0f);
    G.chips = rr.removeFromTop (big ? 26.0f : 13.0f);
    G.status = rr.removeFromBottom (big ? 22.0f : 11.0f);
    G.net = rr.reduced (big ? 30.0f : 6.0f, big ? 8.0f : 2.0f);
    auto c = G.chips;
    const float gap = big ? 6.0f : 2.0f;
    const float unit = (c.getWidth() - gap * 4.0f) / 10.0f;     // 3 mode + 3 size + 2 teach + 2 clear
    for (int k = 0; k < 3; ++k) G.mode[k] = c.removeFromLeft (unit).reduced (0.5f, 0);
    c.removeFromLeft (gap);
    for (int k = 0; k < 3; ++k) G.size[k] = c.removeFromLeft (unit * 0.66f).reduced (0.5f, 0);
    c.removeFromLeft (gap);
    G.teach = c.removeFromLeft (unit * 2.4f).reduced (0.5f, 0);
    c.removeFromLeft (gap);
    G.clear = c.reduced (0.5f, 0);
    return G;
}
void chip (juce::Graphics& g, R r, const juce::String& t, bool on, juce::Colour c, bool big)
{
    g.setColour (on ? c.withAlpha (0.85f) : cLine.withAlpha (0.7f)); g.fillRoundedRectangle (r, big ? 5.0f : 2.5f);
    label (g, t, r, big ? 12.0f : 7.5f, on ? juce::Colours::black : cDim.brighter (0.4f), juce::Justification::centred, on);
}

void drawNeural (juce::Graphics& g, sg::NeuralNetNode& n, R r, bool big, juce::Colour acc)
{
    using N = sg::NeuralNetNode;
    const auto G = nnGeom (r, big);
    const int mode = n.pi (N::pMode), size = n.pi (N::pSize);
    const bool teaching = n.uiTeaching.load() != 0;
    const char* modes[3] = { "LEARN", "CHAOS", "MODEL" }; const char* sizes[3] = { "S", "M", "L" };
    for (int k = 0; k < 3; ++k) chip (g, G.mode[k], big ? modes[k] : juce::String (modes[k]).substring (0, 1) + juce::String (modes[k]).substring (1).toLowerCase(), mode == k, acc, big);
    for (int k = 0; k < 3; ++k) chip (g, G.size[k], sizes[k], size == k, juce::Colour (0xfffeca57), big);
    const float pulse = 0.5f + 0.5f * (float) std::sin (nowSec() * 9.0);
    chip (g, G.teach, n.pi (N::pTeach) == 1 ? "TEACHING" : "TEACH", teaching, cTeach.withAlpha (teaching ? 0.6f + 0.4f * pulse : 1.0f), big);
    chip (g, G.clear, "CLEAR", false, acc, big);

    // the network (weight snapshot)
    const auto& W = n.uiNet;
    const int L = W.layers + 2;
    auto widthOf = [&W] (int l) { return l == 0 ? sg::Mlp::kIn : l == W.layers + 1 ? sg::Mlp::kOut : W.hidden; };
    const int shownMax = big ? 32 : 10;
    auto shown = [&] (int l) { return std::min (widthOf (l), shownMax); };
    auto pos = [&] (int l, int k) -> P
    {
        const int m = shown (l);
        const float x = G.net.getX() + G.net.getWidth() * (float) l / (float) (L - 1);
        const float y = G.net.getY() + G.net.getHeight() * ((float) k + 0.5f) / (float) m;
        return { x, y };
    };
    auto unitOf = [&] (int l, int k) { const int w = widthOf (l), m = shown (l); return m == w ? k : (int) ((float) k * (float) w / (float) m); };
    // wires
    for (int l = 0; l + 1 < L; ++l)
    {
        const int I = widthOf (l);
        const float* w = W.W[(size_t) l].data();
        for (int o = 0; o < shown (l + 1); ++o)
            for (int i = 0; i < shown (l); ++i)
            {
                const float wt = w[unitOf (l + 1, o) * I + unitOf (l, i)];
                const float a = juce::jlimit (0.0f, 1.0f, std::abs (wt) * 0.45f);
                if (a < 0.04f) continue;
                g.setColour ((wt > 0 ? cWarm : cCool).withAlpha (a * (big ? 0.55f : 0.45f)));
                g.drawLine ({ pos (l, i), pos (l + 1, o) }, big ? 0.6f + a * 1.6f : 0.5f + a * 0.6f);
            }
    }
    // neurons
    for (int l = 0; l < L; ++l)
        for (int k = 0; k < shown (l); ++k)
        {
            float act = n.uiActs[l][unitOf (l, k)];
            if (l == L - 1) act = n.uiOut[k].load() * 2.0f - 1.0f;
            const float v = juce::jlimit (-1.0f, 1.0f, act);
            const auto col = (v >= 0 ? cWarm : cCool).withMultipliedBrightness (0.45f + 0.55f * std::abs (v));
            const float rad = (big ? 3.0f : 1.7f) + (l == 0 || l == L - 1 ? (big ? 2.5f : 0.8f) : 0.0f);
            if (l == 0 || l == L - 1) glowDot (g, pos (l, k), rad * (0.7f + 0.3f * std::abs (v)), col);
            else { g.setColour (col); g.fillEllipse (pos (l, k).x - rad, pos (l, k).y - rad, rad * 2, rad * 2); }
        }
    if (big)
    {
        for (int k = 0; k < 4; ++k)
        {
            label (g, "In " + juce::String (k + 1), R (G.net.getX() - 46, pos (0, k).y - 7, 38, 14), 10.0f, cDim, juce::Justification::centredRight);
            label (g, juce::String (n.uiOut[k].load(), 2), R (G.net.getRight() + 10, pos (L - 1, k).y - 7, 40, 14), 11.0f, juce::Colours::white.withAlpha (0.85f));
        }
        if (W.hidden > shownMax) label (g, "showing " + juce::String (shownMax) + " of " + juce::String (W.hidden) + " per layer", G.net.withHeight (12).translated (0, -12), 9.5f, cDim, juce::Justification::centred);
    }
    // status line: learn = examples + loss meter, chaos = morph bar, model = file state
    auto st = G.status;
    if (mode == 0)
    {
        const float loss = n.uiLoss.load();
        const float q = juce::jlimit (0.0f, 1.0f, 1.0f + std::log10 (std::max (1.0e-5f, loss)) / 4.0f);   // 1e-4..1 -> 0..1
        label (g, juce::String (n.uiExamples.load()) + (big ? " examples" : " ex"), st.removeFromLeft (st.getWidth() * 0.32f), big ? 11.0f : 7.5f, cDim.brighter (0.3f));
        bar (g, st.reduced (0, big ? 4.0f : 2.0f), 1.0f - q, juce::Colour::fromHSV (0.33f * (1.0f - q), 0.7f, 0.9f, 1.0f),
             n.uiExamples.load() == 0 ? juce::String (big ? "hold TEACH while you play" : "hold Teach") : big ? "fit: " + juce::String (loss, 4) : "fit", big);
    }
    else if (mode == 1) bar (g, st.reduced (0, big ? 4.0f : 2.0f), n.p (N::pMorph), acc, big ? "drag the network: Morph  A -> B" : "Morph", big);
    else label (g, n.hasModel() ? "model loaded" : (big ? "drop an .ognn file on the module" : "drop .ognn"), st, big ? 11.0f : 7.5f, cDim, juce::Justification::centred);
}

//==============================================================================
// v44 XYZH: a turning 3D cube, a glowing orb per source (size = weight, flicker = signal), the puck with its halo
// sphere and a fading trail. Drag the puck (Alt = height); in the big editor drag empty space to turn the cube.
const juce::Colour srcCol[8] = { juce::Colour (0xffff6b6b), juce::Colour (0xffffa94d), juce::Colour (0xffffe066), juce::Colour (0xff69db7c),
                                 juce::Colour (0xff38d9a9), juce::Colour (0xff4dabf7), juce::Colour (0xff9775fa), juce::Colour (0xfff783ac) };
std::unordered_map<const void*, float>& xyzhZ() { static std::unordered_map<const void*, float> m; return m; }
float& xyzhZStart (const sg::Node& n) { return xyzhZ()[&n]; }
std::unordered_map<const void*, float>& xyzhYaw() { static std::unordered_map<const void*, float> m; return m; }
struct Cam { P c; float s, yaw, pitch; };
Cam xyzhCam (const sg::Node& n, R r, bool big)
{
    auto rr = big ? r.reduced (20.0f).withTrimmedBottom (40.0f) : r.reduced (4.0f);
    auto it = xyzhYaw().find (&n);
    const float yaw = it != xyzhYaw().end() ? it->second : 0.62f;
    return { rr.getCentre().translated (0, big ? 0.0f : 2.0f), std::min (rr.getWidth(), rr.getHeight() * 1.2f) * (big ? 0.42f : 0.40f), yaw, 0.42f };
}
// world: x right, y depth, z up, all 0..1 -> screen point + depth (bigger = nearer)
P project (const Cam& C, float x, float y, float z, float* depth = nullptr)
{
    const float px = x - 0.5f, py = y - 0.5f, pz = z - 0.5f;
    const float cy = std::cos (C.yaw), sy = std::sin (C.yaw);
    const float rx = px * cy - py * sy, ry = px * sy + py * cy;           // turn around the up axis
    const float cp = std::cos (C.pitch), sp = std::sin (C.pitch);
    const float up = pz * cp + ry * sp, dz = ry * cp - pz * sp;          // tilt toward the viewer
    const float persp = 2.6f / (2.6f + dz);
    if (depth) *depth = -dz;
    return { C.c.x + rx * C.s * persp, C.c.y - up * C.s * persp };
}

void drawXyzh (juce::Graphics& g, sg::XyzhNode& n, R r, bool big, juce::Colour acc)
{
    using X = sg::XyzhNode;
    const auto C = xyzhCam (n, r, big);
    const int nSrc = juce::jlimit (2, 8, n.pi (X::pSources));
    // floor grid + cube edges
    g.setColour (cLine.withAlpha (0.55f));
    for (int k = 1; k < 4; ++k)
    {
        const float t = (float) k / 4.0f;
        g.drawLine ({ project (C, t, 0, 0), project (C, t, 1, 0) }, 0.5f);
        g.drawLine ({ project (C, 0, t, 0), project (C, 1, t, 0) }, 0.5f);
    }
    for (int a = 0; a < 8; ++a)
        for (int b = a + 1; b < 8; ++b)
            if (const int d = a ^ b; d == 1 || d == 2 || d == 4)
            {
                float ax, ay, az, bx, by, bz; X::corner (a, ax, ay, az); X::corner (b, bx, by, bz);
                g.setColour (acc.withAlpha (0.22f)); g.drawLine ({ project (C, ax, ay, az), project (C, bx, by, bz) }, big ? 1.2f : 0.8f);
            }
    const float px = n.uiX.load(), py = n.uiY.load(), pz = n.uiZ.load();
    // shadow + height stem of the puck
    const P floorP = project (C, px, py, 0), puck = project (C, px, py, pz);
    g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillEllipse (floorP.x - (big ? 8 : 4), floorP.y - (big ? 3 : 1.5f), big ? 16.0f : 8.0f, big ? 6.0f : 3.0f);
    g.setColour (juce::Colours::white.withAlpha (0.25f)); g.drawLine ({ floorP, puck }, 0.8f);
    // trail
    {
        const int w = n.trailW.load();
        juce::Path tp; bool first = true;
        for (int k = 0; k < X::kTrail; ++k)
        {
            const int i = (w + k) % X::kTrail;
            const P q = project (C, n.trail[i][0].load(), n.trail[i][1].load(), n.trail[i][2].load());
            if (first) { tp.startNewSubPath (q); first = false; } else tp.lineTo (q);
        }
        g.setColour (juce::Colours::white.withAlpha (0.18f)); g.strokePath (tp, juce::PathStrokeType (big ? 1.5f : 0.8f, juce::PathStrokeType::curved));
    }
    // source orbs, far ones first; puck drawn at its depth
    struct Item { float depth; int k; };
    std::vector<Item> items;
    for (int k = 0; k < 8; ++k) { float x, y, z, d; X::corner (k, x, y, z); project (C, x, y, z, &d); items.push_back ({ d, k }); }
    float puckDepth; project (C, px, py, pz, &puckDepth);
    items.push_back ({ puckDepth, -1 });
    std::sort (items.begin(), items.end(), [] (const Item& a, const Item& b) { return a.depth < b.depth; });
    const float t = (float) nowSec();
    for (const auto& it : items)
    {
        if (it.k < 0)
        {
            const float h = n.p (X::pH);
            const float haloR = C.s * (0.08f + 0.9f * h) * 0.9f;
            g.setColour (juce::Colours::white.withAlpha (0.05f)); g.fillEllipse (puck.x - haloR, puck.y - haloR, haloR * 2, haloR * 2);
            g.setColour (juce::Colours::white.withAlpha (0.22f)); g.drawEllipse (puck.x - haloR, puck.y - haloR, haloR * 2, haloR * 2, 0.8f);
            // the puck takes the colour of the blend
            float rr = 0, gg = 0, bb = 0;
            for (int k = 0; k < 8; ++k) { const float w = n.uiW[k].load(); rr += w * srcCol[k].getFloatRed(); gg += w * srcCol[k].getFloatGreen(); bb += w * srcCol[k].getFloatBlue(); }
            glowDot (g, puck, big ? 6.5f : 3.2f, juce::Colour::fromFloatRGBA (rr, gg, bb, 1.0f).brighter (0.3f));
            continue;
        }
        float x, y, z; X::corner (it.k, x, y, z);
        const P q = project (C, x, y, z);
        const bool on = it.k < nSrc;
        const float w = n.uiW[it.k].load(), lvl = juce::jlimit (0.0f, 1.0f, n.uiLevel[it.k].load());
        const float depthScale = 0.8f + 0.25f * (it.depth + 0.6f);
        const float rad = ((big ? 4.0f : 2.0f) + (big ? 14.0f : 6.5f) * std::sqrt (w)) * depthScale;
        if (! on) { g.setColour (cLine); g.drawEllipse (q.x - 2, q.y - 2, 4, 4, 0.8f); continue; }
        if (w > 0.02f) { g.setColour (srcCol[it.k].withAlpha (0.25f * w)); g.drawLine ({ q, puck }, big ? 2.0f * w + 0.5f : w + 0.4f); }
        const float flick = 1.0f + 0.25f * lvl * (0.6f + 0.4f * std::sin (t * 23.0f + (float) it.k));
        glowDot (g, q, rad * flick * 0.6f, srcCol[it.k].withAlpha (0.4f + 0.6f * std::min (1.0f, w * 2.0f + 0.15f)));
        if (big || w > 0.3f) label (g, juce::String (it.k + 1), R (q.x - 8, q.y - 6, 16, 12), big ? 10.0f : 7.0f, juce::Colours::black.withAlpha (0.8f), juce::Justification::centred, true);
    }
    // corner tags
    label (g, "H " + juce::String (n.p (X::pH), 2), r.reduced (big ? 14.0f : 4.0f, big ? 10.0f : 2.0f).removeFromBottom (big ? 14.0f : 9.0f), big ? 10.5f : 7.0f, cDim, juce::Justification::bottomRight);
    if (n.pi (X::pMotion) > 0)
    {
        const char* mot[4] = { "", "ORBIT", "FIGURE-8", "WANDER" };
        label (g, mot[n.pi (X::pMotion)], r.reduced (big ? 14.0f : 4.0f, big ? 10.0f : 2.0f).removeFromTop (big ? 14.0f : 9.0f), big ? 10.5f : 7.0f, acc, juce::Justification::topRight, true);
    }
    if (big)
    {
        // weight meters along the bottom
        auto b = r.reduced (20.0f).removeFromBottom (28.0f);
        const float cw = b.getWidth() / 8.0f;
        for (int k = 0; k < 8; ++k)
        {
            auto c = b.removeFromLeft (cw).reduced (3.0f, 0);
            bar (g, c.removeFromTop (12), n.uiW[k].load(), srcCol[k].withAlpha (k < nSrc ? 1.0f : 0.25f), "W" + juce::String (k + 1), true);
            label (g, juce::String (n.uiW[k].load() * 100.0f, 0) + "%", c, 9.5f, cDim, juce::Justification::centred);
        }
        label (g, "drag the puck: X / Y     Alt + drag: height (Z)     drag empty space: turn the cube", r.reduced (20.0f).removeFromTop (14), 10.5f, cDim);
    }
}

//==============================================================================
// v45 SIGNAL ANALYZER (WaveCandy views + Insight metering + Plugin Doctor measuring)
struct AnaUi { sg::AnalyzerAnalysis a; juce::Image spectro; double last = 0; int64_t lastWritten = -1; int lastSig = -1; };
std::unordered_map<const void*, std::unique_ptr<AnaUi>>& anaMap() { static std::unordered_map<const void*, std::unique_ptr<AnaUi>> m; return m; }
AnaUi& anaFor (sg::SignalAnalyzerNode& n)
{
    auto& u = anaMap()[&n];
    if (! u) u = std::make_unique<AnaUi>();
    const double t = nowSec();
    const int64_t w = n.written.load();
    if (t - u->last > 1.0 / 40.0 && w != u->lastWritten)
    {
        u->last = t; u->lastWritten = w;
        u->a.update (n);
        // scroll the spectrogram one column
        const int H = sg::AnalyzerAnalysis::kRows, W = 400;
        if (! u->spectro.isValid()) { u->spectro = juce::Image (juce::Image::RGB, W, H, true); }
        u->spectro.moveImageSection (0, 0, 1, 0, W - 1, H);
        for (int y = 0; y < H; ++y)
        {
            const float db = u->a.column[(size_t) (H - 1 - y)];
            const float v = juce::jlimit (0.0f, 1.0f, (db + 110.0f) / 100.0f);
            const auto c = juce::Colour::fromHSV (0.72f - 0.72f * v, 0.85f, std::pow (v, 0.8f), 1.0f);
            u->spectro.setPixelAt (W - 1, y, v < 0.04f ? juce::Colours::black : c);
        }
    }
    return *u;
}
const char* anaTabs[7] = { "INSIGHT", "SPECTRUM", "SCOPE", "SPECTROGRAM", "STEREO", "LOUDNESS", "DOCTOR" };
const char* anaSigs[6] = { "Off", "Noise", "Sine", "Sweep", "Level Ramp", "Impulse" };
struct AnaGeom { R tabs, body, freeze, reset; R tab[7]; R sig[6]; };
AnaGeom anaGeom (R r)
{
    AnaGeom G;
    auto rr = r.reduced (12.0f, 10.0f);
    G.tabs = rr.removeFromTop (24.0f);
    rr.removeFromTop (8.0f);
    G.body = rr;
    auto t = G.tabs;
    G.reset = t.removeFromRight (56.0f); t.removeFromRight (4.0f);
    G.freeze = t.removeFromRight (60.0f); t.removeFromRight (10.0f);
    const float w = t.getWidth() / 7.0f;
    for (int k = 0; k < 7; ++k) G.tab[k] = t.removeFromLeft (w).reduced (1.5f, 0.0f);
    auto sr = G.body.withHeight (22.0f);
    const float sw = std::min (96.0f, sr.getWidth() / 6.0f);
    for (int k = 0; k < 6; ++k) G.sig[k] = sr.removeFromLeft (sw).reduced (1.5f, 0.0f);
    return G;
}
juce::String lufsText (float v) { return v < -99.0f ? juce::String ("-inf") : juce::String (v, 1); }
float xOfHz (R a, float hz) { return a.getX() + a.getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f); }
void freqGrid (juce::Graphics& g, R a, bool labels)
{
    g.setFont (uiFont (9.0f));
    for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
    {
        const float x = xOfHz (a, f);
        g.setColour (cLine.withAlpha (0.6f)); g.drawVerticalLine ((int) x, a.getY(), a.getBottom());
        if (labels) { g.setColour (cDim); g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f), R (x + 2, a.getBottom() - 12, 30, 11), juce::Justification::left); }
    }
}
void curve (juce::Graphics& g, R a, const std::vector<float>& v, float lo, float hi, juce::Colour c, float w, bool fill = false, bool skipEmpty = false)
{
    juce::Path p; bool started = false;
    const int n = (int) v.size();
    for (int i = 0; i < n; ++i)
    {
        if (skipEmpty && v[(size_t) i] <= -149.0f) continue;
        const float x = a.getX() + a.getWidth() * (float) i / (float) (n - 1);
        const float y = a.getBottom() - a.getHeight() * juce::jlimit (0.0f, 1.0f, (v[(size_t) i] - lo) / (hi - lo));
        if (! started) { p.startNewSubPath (x, y); started = true; } else p.lineTo (x, y);
    }
    if (! started) return;
    if (fill)
    {
        juce::Path f (p); f.lineTo (a.getRight(), a.getBottom()); f.lineTo (a.getX(), a.getBottom()); f.closeSubPath();
        g.setGradientFill (juce::ColourGradient (c.withAlpha (0.35f), a.getX(), a.getY(), c.withAlpha (0.02f), a.getX(), a.getBottom(), false));
        g.fillPath (f);
    }
    g.setColour (c); g.strokePath (p, juce::PathStrokeType (w, juce::PathStrokeType::curved));
}
void anaSpectrum (juce::Graphics& g, sg::AnalyzerAnalysis& A, R a, bool labels, juce::Colour acc)
{
    g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRoundedRectangle (a, 3.0f);
    freqGrid (g, a, labels);
    if (labels)
    {
        g.setFont (uiFont (9.0f));
        for (int d = -12; d >= -84; d -= 12) { const float y = a.getY() + a.getHeight() * (float) -d / 96.0f; g.setColour (cLine.withAlpha (0.4f)); g.drawHorizontalLine ((int) y, a.getX(), a.getRight()); g.setColour (cDim); g.drawText (juce::String (d), R (a.getX() + 2, y - 11, 30, 10), juce::Justification::left); }
    }
    curve (g, a, A.specSide, -96.0f, 0.0f, juce::Colour (0xffb48ead).withAlpha (0.6f), 1.0f);
    curve (g, a, A.specDb, -96.0f, 0.0f, acc, labels ? 1.6f : 1.1f, true);
    curve (g, a, A.peakDb, -96.0f, 0.0f, juce::Colours::white.withAlpha (0.35f), 0.8f);
    if (labels) label (g, "mid (fill)  side (violet)  peak (white)", a.reduced (4.0f), 9.5f, cDim, juce::Justification::topRight);
}
void anaScope (juce::Graphics& g, sg::AnalyzerAnalysis& A, R a, bool labels, juce::Colour acc)
{
    g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRoundedRectangle (a, 3.0f);
    g.setColour (cLine); g.drawHorizontalLine ((int) a.getCentreY(), a.getX(), a.getRight());
    auto draw = [&] (const std::vector<float>& x, juce::Colour c)
    {
        if (x.size() < 2) return;
        juce::Path p; const int n = (int) x.size(); const int W = std::max (2, (int) a.getWidth());
        for (int px = 0; px < W; ++px)
        {
            const int i = px * (n - 1) / (W - 1);
            const float y = a.getCentreY() - juce::jlimit (-1.0f, 1.0f, x[(size_t) i]) * a.getHeight() * 0.48f;
            if (px == 0) p.startNewSubPath (a.getX(), y); else p.lineTo (a.getX() + (float) px, y);
        }
        glowPath (g, p, c, labels ? 1.2f : 0.8f);
    };
    draw (A.scopeR, juce::Colour (0xffb48ead).withAlpha (0.7f));
    draw (A.scope, acc);
    if (labels && A.scopeHz > 0) label (g, juce::String (A.scopeHz, 1) + " Hz  (pitch lock)", a.reduced (5.0f), 10.0f, cDim, juce::Justification::topRight);
}
void anaVector (juce::Graphics& g, sg::SignalAnalyzerNode& n, sg::AnalyzerAnalysis& A, R a, bool labels, juce::Colour acc)
{
    const float side = std::min (a.getWidth(), a.getHeight() - (labels ? 22.0f : 8.0f));
    auto sq = a.withSizeKeepingCentre (side, side).withY (a.getY());
    g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillEllipse (sq);
    g.setColour (cLine); g.drawLine (sq.getCentreX(), sq.getY(), sq.getCentreX(), sq.getBottom(), 0.6f); g.drawLine (sq.getX(), sq.getCentreY(), sq.getRight(), sq.getCentreY(), 0.6f);
    g.setColour (acc.withAlpha (0.28f));
    for (size_t i = 0; i < A.vector.size(); i += labels ? 1 : 3)
    {
        const float x = sq.getCentreX() + juce::jlimit (-1.0f, 1.0f, A.vector[i].first) * side * 0.48f, y = sq.getCentreY() - juce::jlimit (-1.0f, 1.0f, A.vector[i].second) * side * 0.48f;
        g.fillRect (x, y, 1.2f, 1.2f);
    }
    // correlation bar
    auto cb = R (a.getX(), sq.getBottom() + 6.0f, a.getWidth(), labels ? 10.0f : 4.0f);
    if (cb.getBottom() > a.getBottom()) return;
    const float c = n.mCorr.load();
    g.setColour (cLine); g.fillRoundedRectangle (cb, 2.0f);
    const float cx = cb.getCentreX(), px = cb.getCentreX() + c * cb.getWidth() * 0.5f;
    g.setColour (c < 0 ? juce::Colour (0xffff6b6b) : juce::Colour (0xff51cf66)); g.fillRect (R (std::min (cx, px), cb.getY(), std::abs (px - cx), cb.getHeight()));
    if (labels) label (g, "correlation " + juce::String (c, 2), cb.translated (0, 11.0f).withHeight (11.0f), 9.5f, cDim, juce::Justification::centred);
}
void anaLoudnessPanel (juce::Graphics& g, sg::SignalAnalyzerNode& n, R a, bool large, juce::Colour acc)
{
    const float target = (float) n.targetLufs();
    const float I = n.mInt.load(), S = n.mShort.load(), M = n.mMom.load();
    const float tpm = 20.0f * std::log10 (std::max (1.0e-6f, n.mTPmax.load()));
    auto big = a.removeFromTop (large ? 70.0f : 46.0f);
    const float dev = I - target;
    const juce::Colour ic = I < -99 ? cDim : std::abs (dev) < 1.0f ? juce::Colour (0xff51cf66) : std::abs (dev) < 3.0f ? juce::Colour (0xffffc145) : juce::Colour (0xffff6b6b);
    label (g, lufsText (I), big.removeFromTop (big.getHeight() * 0.7f), large ? 44.0f : 28.0f, ic, juce::Justification::centred, true);
    label (g, "INTEGRATED LUFS   target " + juce::String ((int) target), big, large ? 10.5f : 9.0f, cDim, juce::Justification::centred);
    a.removeFromTop (6.0f);
    auto row = [&] (const juce::String& k, const juce::String& v, juce::Colour c)
    {
        auto r = a.removeFromTop (large ? 20.0f : 15.0f);
        label (g, k, r, large ? 11.0f : 9.5f, cDim);
        label (g, v, r, large ? 13.0f : 10.5f, c, juce::Justification::centredRight, true);
    };
    row ("Momentary", lufsText (M) + " LUFS", juce::Colours::white);
    row ("Short-term", lufsText (S) + " LUFS", juce::Colours::white);
    row ("Range (LRA)", juce::String (n.mLra.load(), 1) + " LU", juce::Colours::white);
    row ("True peak max", juce::String (tpm, 1) + " dBTP", tpm > -1.0f ? juce::Colour (0xffff6b6b) : juce::Colours::white);
    row ("Max momentary", lufsText (n.mMaxMom.load()) + " LUFS", cDim.brighter (0.4f));
    // momentary bar against the target
    auto bb = a.removeFromTop (large ? 14.0f : 8.0f).reduced (0, 2);
    g.setColour (cLine); g.fillRoundedRectangle (bb, 3.0f);
    const float v = juce::jlimit (0.0f, 1.0f, (M + 60.0f) / 60.0f), tx = bb.getX() + bb.getWidth() * (target + 60.0f) / 60.0f;
    g.setColour (acc); g.fillRoundedRectangle (bb.withWidth (bb.getWidth() * v), 3.0f);
    g.setColour (juce::Colours::white); g.drawVerticalLine ((int) tx, bb.getY() - 2, bb.getBottom() + 2);
}
void anaHistory (juce::Graphics& g, sg::SignalAnalyzerNode& n, R a, juce::Colour acc)
{
    g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRoundedRectangle (a, 3.0f);
    const float target = (float) n.targetLufs();
    auto yOf = [&a] (float l) { return a.getBottom() - a.getHeight() * juce::jlimit (0.0f, 1.0f, (l + 48.0f) / 48.0f); };
    g.setFont (uiFont (9.0f));
    for (int l = -6; l >= -42; l -= 6) { g.setColour (cLine.withAlpha (0.5f)); g.drawHorizontalLine ((int) yOf ((float) l), a.getX(), a.getRight()); g.setColour (cDim); g.drawText (juce::String (l), R (a.getX() + 2, yOf ((float) l) - 11, 28, 10), juce::Justification::left); }
    g.setColour (juce::Colours::white.withAlpha (0.6f)); g.drawHorizontalLine ((int) yOf (target), a.getX(), a.getRight());
    const int w = n.historyW.load(), K = sg::SignalAnalyzerNode::kHistory;
    juce::Path p; bool st = false;
    for (int k = 0; k < K; ++k)
    {
        const float l = n.history[(w + k) % K].load();
        if (l < -99.0f) { st = false; continue; }
        const float x = a.getX() + a.getWidth() * (float) k / (float) (K - 1);
        if (! st) { p.startNewSubPath (x, yOf (l)); st = true; } else p.lineTo (x, yOf (l));
    }
    glowPath (g, p, acc, 1.3f);
    label (g, "short-term loudness, last 60 s  (white = target)", a.reduced (5.0f), 9.5f, cDim, juce::Justification::topLeft);
}
void anaDoctor (juce::Graphics& g, sg::SignalAnalyzerNode& n, AnaUi& U, R a, const AnaGeom& G, juce::Colour acc)
{
    auto& A = U.a;
    const int sig = n.pi (sg::SignalAnalyzerNode::pSignal);
    for (int k = 0; k < 6; ++k) chip (g, G.sig[k], anaSigs[k], sig == k, acc, true);
    a.removeFromTop (30.0f);
    if (sig == 0 || ! A.returnLive)
    {
        g.setColour (cDim); g.setFont (uiFont (14.0f));
        g.drawFittedText (sig == 0 ? "Choose a test signal above, then patch:\n\nTest  ->  the module you want to measure  ->  Return"
                                   : "Waiting for the Return input...\n\nPatch:  Test  ->  the module you want to measure  ->  Return",
                          a.toNearestInt(), juce::Justification::centred, 6);
        return;
    }
    g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRoundedRectangle (a, 3.0f);
    auto info = a.removeFromBottom (20.0f);
    if (sig == 1 || sig == 5)
    {
        auto plot = a.reduced (2.0f);
        freqGrid (g, plot, true);
        // coherence shading (dark where the measurement can not be trusted)
        for (int i = 0; i + 1 < (int) A.coherence.size(); ++i)
        {
            const float c = A.coherence[(size_t) i];
            if (c > 0.8f) continue;
            const float x0 = plot.getX() + plot.getWidth() * (float) i / (float) (A.coherence.size() - 1);
            g.setColour (juce::Colours::black.withAlpha (0.35f * (1.0f - c))); g.fillRect (R (x0, plot.getY(), plot.getWidth() / (float) A.coherence.size() + 1.0f, plot.getHeight()));
        }
        // 0 dB line, magnitude (-30..+12), phase (-180..180)
        const float y0 = plot.getBottom() - plot.getHeight() * 30.0f / 42.0f;
        g.setColour (cLine); g.drawHorizontalLine ((int) y0, plot.getX(), plot.getRight());
        std::vector<float> ph (A.phaseDeg); for (auto& v : ph) v = v / 180.0f;
        curve (g, plot, ph, -1.0f, 1.0f, juce::Colour (0xffb48ead).withAlpha (0.55f), 1.0f);
        curve (g, plot, A.respDb, -30.0f, 12.0f, acc, 1.8f);
        label (g, "frequency response (dB)   phase (violet, latency removed)   dark = low coherence", plot.reduced (5.0f), 9.5f, cDim, juce::Justification::topLeft);
        label (g, "latency " + juce::String (A.latency, 0) + " samples (" + juce::String (A.latency / n.sampleRate() * 1000.0f, 2) + " ms)", info, 11.0f, juce::Colours::white, juce::Justification::centredLeft, true);
        // impulse response inset
        if (! A.ir.empty())
        {
            auto in = plot.removeFromRight (plot.getWidth() * 0.28f).removeFromBottom (plot.getHeight() * 0.38f).reduced (6.0f);
            g.setColour (juce::Colours::black.withAlpha (0.6f)); g.fillRoundedRectangle (in, 3.0f);
            float pk = 1e-9f; for (float v : A.ir) pk = std::max (pk, std::abs (v));
            std::vector<float> ir (A.ir.begin(), A.ir.begin() + (long) std::min<size_t> (A.ir.size(), 512)); for (auto& v : ir) v /= pk;
            curve (g, in, ir, -1.0f, 1.0f, juce::Colour (0xffffc145), 1.0f);
            label (g, "impulse response", in.reduced (3.0f), 9.0f, cDim, juce::Justification::topLeft);
        }
    }
    else if (sig == 2)
    {
        // harmonic bars, H1 absolute, the rest relative
        auto bars = a.reduced (16.0f, 10.0f);
        const float bw = bars.getWidth() / 12.0f;
        for (int h = 0; h < 12; ++h)
        {
            const float rel = A.harm[(size_t) h] - (h == 0 ? 0.0f : A.harm[0]);
            const float v = h == 0 ? juce::jlimit (0.0f, 1.0f, (A.harm[0] + 120.0f) / 120.0f) : juce::jlimit (0.0f, 1.0f, (rel + 140.0f) / 140.0f);
            auto b = R (bars.getX() + bw * (float) h + 3.0f, bars.getBottom() - 14.0f - v * (bars.getHeight() - 30.0f), bw - 6.0f, v * (bars.getHeight() - 30.0f));
            g.setColour ((h == 0 ? acc : h % 2 == 0 ? juce::Colour (0xffffc145) : juce::Colour (0xff4dabf7)).withAlpha (0.9f)); g.fillRoundedRectangle (b, 2.0f);
            label (g, "H" + juce::String (h + 1), R (b.getX(), bars.getBottom() - 13.0f, b.getWidth(), 12.0f), 9.5f, cDim, juce::Justification::centred);
            label (g, h == 0 ? juce::String (A.harm[0], 1) : juce::String (rel, 0), R (b.getX() - 4, b.getY() - 13.0f, b.getWidth() + 8, 12.0f), 9.0f, juce::Colours::white.withAlpha (0.8f), juce::Justification::centred);
        }
        label (g, "THD " + juce::String (A.thd, A.thd < 1 ? 4 : 2) + " %     THD+N " + juce::String (A.thdN, A.thdN < 1 ? 4 : 2) + " %     gain " + juce::String (A.docGain, 2) + " dB     (odd = blue, even = amber)",
               info, 11.0f, juce::Colours::white, juce::Justification::centredLeft, true);
    }
    else if (sig == 3)
    {
        auto plot = a.reduced (2.0f);
        freqGrid (g, plot, true);
        curve (g, plot, A.sweepThd, -120.0f, 0.0f, juce::Colour (0xffffc145), 1.4f, false, true);
        curve (g, plot, A.sweepGain, -30.0f, 12.0f, acc, 1.8f, false, true);
        const float sx = xOfHz (plot, n.sweepHz.load());
        g.setColour (juce::Colours::white.withAlpha (0.5f)); g.drawVerticalLine ((int) sx, plot.getY(), plot.getBottom());
        label (g, "gain (accent, -30..+12 dB)   THD (amber, -120..0 dB)   - the sweep repeats every 8 s", plot.reduced (5.0f), 9.5f, cDim, juce::Justification::topLeft);
        label (g, juce::String (n.sweepHz.load(), 0) + " Hz   THD " + juce::String (A.thd, 3) + " %   gain " + juce::String (A.docGain, 2) + " dB", info, 11.0f, juce::Colours::white, juce::Justification::centredLeft, true);
    }
    else if (sig == 4)
    {
        // dynamics: input dB (x) against output dB (y), -60..0 / -60..+6
        auto plot = a.reduced (8.0f).withSizeKeepingCentre (std::min (a.getWidth() - 16.0f, a.getHeight() - 16.0f) * 1.3f, a.getHeight() - 16.0f);
        g.setColour (cLine); g.drawRect (plot);
        auto px = [&plot] (float db) { return plot.getX() + plot.getWidth() * (db + 60.0f) / 60.0f; };
        auto py = [&plot] (float db) { return plot.getBottom() - plot.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f); };
        g.setFont (uiFont (9.0f));
        for (int d = -50; d <= 0; d += 10) { g.setColour (cLine.withAlpha (0.5f)); g.drawVerticalLine ((int) px ((float) d), plot.getY(), plot.getBottom()); g.drawHorizontalLine ((int) py ((float) d), plot.getX(), plot.getRight()); g.setColour (cDim); g.drawText (juce::String (d), R (px ((float) d) - 12, plot.getBottom() + 1, 24, 10), juce::Justification::centred); }
        g.setColour (juce::Colours::white.withAlpha (0.3f)); g.drawLine (px (-60), py (-60), px (0), py (0), 1.0f);
        juce::Path p; bool st = false;
        for (int i = 0; i <= 60; ++i)
        {
            const float o = A.dynOut[(size_t) i];
            if (o <= -149.0f) continue;
            const float x = px ((float) i - 60.0f), y = py (o);
            if (! st) { p.startNewSubPath (x, y); st = true; } else p.lineTo (x, y);
        }
        glowPath (g, p, acc, 2.0f);
        const float now = n.rampDb.load();
        g.setColour (juce::Colours::white.withAlpha (0.6f)); g.drawVerticalLine ((int) px (now), plot.getY(), plot.getBottom());
        label (g, "input level (x) -> output level (y), 1:1 = white diagonal", plot.reduced (5.0f), 9.5f, cDim, juce::Justification::topLeft);
        label (g, "in " + juce::String (now, 1) + " dB  ->  out " + juce::String (A.outDb, 1) + " dB", info, 11.0f, juce::Colours::white, juce::Justification::centredLeft, true);
    }
}

void drawAnalyzer (juce::Graphics& g, sg::SignalAnalyzerNode& n, R r, bool big, juce::Colour acc)
{
    auto& U = anaFor (n);
    auto& A = U.a;
    if (! big)
    {
        auto rr = r.reduced (4.0f, 3.0f);
        auto right = rr.removeFromRight (58.0f);
        rr.removeFromRight (3.0f);
        auto top = rr.removeFromTop (rr.getHeight() * 0.62f);
        anaSpectrum (g, A, top, false, acc);
        rr.removeFromTop (2.0f);
        anaScope (g, A, rr, false, acc);
        const float I = n.mInt.load(), M = n.mMom.load();
        label (g, lufsText (M), right.removeFromTop (22.0f), 17.0f, juce::Colours::white, juce::Justification::centredRight, true);
        label (g, "LUFS M", right.removeFromTop (10.0f), 7.5f, cDim, juce::Justification::centredRight);
        label (g, lufsText (I) + " I", right.removeFromTop (13.0f), 9.0f, cDim.brighter (0.4f), juce::Justification::centredRight);
        label (g, juce::String (20.0f * std::log10 (std::max (1.0e-6f, n.mTPmax.load())), 1) + " dBTP", right.removeFromTop (12.0f), 8.0f, cDim, juce::Justification::centredRight);
        auto cb = right.removeFromBottom (6.0f);
        const float c = n.mCorr.load();
        g.setColour (cLine); g.fillRoundedRectangle (cb, 2.0f);
        g.setColour (c < 0 ? juce::Colour (0xffff6b6b) : juce::Colour (0xff51cf66));
        g.fillRect (R (std::min (cb.getCentreX(), cb.getCentreX() + c * cb.getWidth() * 0.5f), cb.getY(), std::abs (c) * cb.getWidth() * 0.5f, cb.getHeight()));
        if (n.pi (sg::SignalAnalyzerNode::pSignal) > 0) label (g, juce::String ("TEST ") + anaSigs[n.pi (sg::SignalAnalyzerNode::pSignal)], right.removeFromBottom (11.0f), 7.5f, acc, juce::Justification::centredRight, true);
        return;
    }
    const auto G = anaGeom (r);
    const int view = n.pi (sg::SignalAnalyzerNode::pView);
    for (int k = 0; k < 7; ++k) chip (g, G.tab[k], anaTabs[k], view == k, acc, true);
    chip (g, G.freeze, "FREEZE", n.pi (sg::SignalAnalyzerNode::pFreeze) == 1, juce::Colour (0xff4dabf7), true);
    chip (g, G.reset, "RESET", false, acc, true);
    auto b = G.body;
    switch (view)
    {
        case 0:
        {
            auto left = b.removeFromLeft (std::min (230.0f, b.getWidth() * 0.3f));
            b.removeFromLeft (10.0f);
            auto lp = left.removeFromTop (left.getHeight() * 0.62f);
            anaLoudnessPanel (g, n, lp, false, acc);
            left.removeFromTop (6.0f);
            anaVector (g, n, A, left, true, acc);
            auto top = b.removeFromTop (b.getHeight() * 0.55f);
            anaSpectrum (g, A, top, true, acc);
            b.removeFromTop (8.0f);
            auto sc = b.removeFromRight (b.getWidth() * 0.45f);
            b.removeFromRight (8.0f);
            g.drawImage (U.spectro, b, juce::RectanglePlacement::stretchToFit);
            anaScope (g, A, sc, true, acc);
            break;
        }
        case 1: anaSpectrum (g, A, b, true, acc); break;
        case 2: anaScope (g, A, b, true, acc); break;
        case 3:
        {
            g.drawImage (U.spectro, b, juce::RectanglePlacement::stretchToFit);
            g.setFont (uiFont (9.5f));
            for (float f : { 100.0f, 1000.0f, 10000.0f })
            {
                const float y = b.getBottom() - b.getHeight() * std::log (f / 20.0f) / std::log (1000.0f);
                g.setColour (juce::Colours::white.withAlpha (0.35f)); g.drawHorizontalLine ((int) y, b.getX(), b.getX() + 20);
                g.setColour (juce::Colours::white.withAlpha (0.7f)); g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + " kHz" : juce::String ((int) f) + " Hz", R (b.getX() + 22, y - 6, 60, 12), juce::Justification::left);
            }
            break;
        }
        case 4:
        {
            auto vs = b.removeFromLeft (b.getWidth() * 0.5f);
            anaVector (g, n, A, vs.reduced (10.0f), true, acc);
            b.removeFromLeft (10.0f);
            auto top = b.removeFromTop (b.getHeight() * 0.5f);
            anaSpectrum (g, A, top, true, acc);
            label (g, "side spectrum (violet) shows the stereo width per frequency", b.removeFromTop (18.0f), 10.0f, cDim);
            break;
        }
        case 5:
        {
            auto left = b.removeFromLeft (std::min (300.0f, b.getWidth() * 0.36f));
            anaLoudnessPanel (g, n, left, true, acc);
            b.removeFromLeft (12.0f);
            anaHistory (g, n, b, acc);
            break;
        }
        case 6: anaDoctor (g, n, U, b, G, acc); break;
        default: break;
    }
}

//==============================================================================
// v46 MOD MATRIX (after VPS Avenger 2): slots grouped by source, drag the amount bars, click to pick sources /
// destinations (any knob of the patch), curve + lag per slot, live meters everywhere.
using MM = sg::ModMatrixNode;
juce::Colour srcColour (int s)
{
    if (s <= 0) return cDim;
    return juce::Colour::fromHSV (std::fmod ((float) s * 0.137f + 0.48f, 1.0f), 0.62f, 0.95f, 1.0f);
}
juce::String srcName (int s) { const auto& v = MM::sourceNames(); return s >= 0 && s < (int) v.size() ? juce::String (v[(size_t) s]) : juce::String ("?"); }
juce::String destText (const MM& m, int d)
{
    if (d <= 0) return "click: choose a destination";
    if (d <= MM::kDest) { const auto& l = m.destLabel[(size_t) d - 1]; return l.empty() ? "Dest " + juce::String (d) + " (output)" : juce::String (l); }
    return "Slot " + juce::String (d - MM::kDest) + " amount";
}
// the rows of the matrix: group headers (by source) and slots
struct MMRow { bool header = false; int src = 0, slot = -1, count = 0; R r; };
struct MMGeom { R head, add, body; std::vector<MMRow> rows; int hidden = 0; float rowH = 18.0f; R colDest, colAmt, colCurve, colVia, colLag, colLive, colDel; };
MMGeom mmGeom (const MM& m, R r, bool big)
{
    MMGeom G;
    auto rr = r.reduced (big ? 14.0f : 4.0f, big ? 10.0f : 3.0f);
    G.head = rr.removeFromTop (big ? 26.0f : 0.0f);
    G.add = (big ? G.head.removeFromRight (170.0f) : rr.removeFromBottom (13.0f)).reduced (big ? 2.0f : 0.0f, big ? 2.0f : 0.5f);
    if (big) { rr.removeFromTop (20.0f); }                    // column titles
    G.body = rr;
    G.rowH = big ? 26.0f : 17.0f;
    // group by source (in source order), slots inside in slot order
    std::vector<std::vector<int>> bySrc ((size_t) MM::kNumSrc);
    for (int k = 0; k < MM::kSlots; ++k) { const int s = m.pi (MM::prm (k, MM::fSrc)); if (s > 0 && s < MM::kNumSrc) bySrc[(size_t) s].push_back (k); }
    float y = rr.getY();
    for (int s = 1; s < MM::kNumSrc; ++s)
    {
        if (bySrc[(size_t) s].empty()) continue;
        if (big)
        {
            MMRow h; h.header = true; h.src = s; h.count = (int) bySrc[(size_t) s].size(); h.r = R (rr.getX(), y, rr.getWidth(), 22.0f);
            if (h.r.getBottom() > rr.getBottom()) { G.hidden += h.count; continue; }
            G.rows.push_back (h); y += 24.0f;
            if (m.collapsedGroup[(size_t) s]) continue;
        }
        for (int k : bySrc[(size_t) s])
        {
            MMRow row; row.src = s; row.slot = k; row.r = R (rr.getX(), y, rr.getWidth(), G.rowH - 2.0f);
            if (row.r.getBottom() > rr.getBottom()) { ++G.hidden; continue; }
            G.rows.push_back (row); y += G.rowH;
        }
    }
    // big columns (x ranges, used for every slot row)
    if (big)
    {
        auto c = R (rr.getX(), 0, rr.getWidth(), 1);
        c.removeFromLeft (150.0f);                                       // source / indent
        G.colDel = c.removeFromRight (26.0f);
        G.colLive = c.removeFromRight (70.0f);
        G.colLag = c.removeFromRight (64.0f);
        G.colVia = c.removeFromRight (110.0f);
        G.colCurve = c.removeFromRight (56.0f);
        G.colAmt = c.removeFromRight (std::max (120.0f, c.getWidth() * 0.45f));
        G.colDest = c;
    }
    return G;
}
R colIn (const R& col, const R& row) { return R (col.getX(), row.getY(), col.getWidth(), row.getHeight()).reduced (3.0f, 2.0f); }
void bipolarBar (juce::Graphics& g, R b, float amount, float live, juce::Colour c, bool big)
{
    g.setColour (cLine); g.fillRoundedRectangle (b, 3.0f);
    const float cx = b.getCentreX();
    const float ax = cx + amount * b.getWidth() * 0.5f;
    g.setColour (c.withAlpha (0.75f)); g.fillRoundedRectangle (R (std::min (cx, ax), b.getY(), std::abs (ax - cx), b.getHeight()), 3.0f);
    g.setColour (juce::Colours::white.withAlpha (0.35f)); g.drawVerticalLine ((int) cx, b.getY(), b.getBottom());
    // the live value of the slot (a bright tick)
    const float lx = cx + juce::jlimit (-1.0f, 1.0f, live) * b.getWidth() * 0.5f;
    g.setColour (juce::Colours::white); g.fillRect (R (lx - 1.0f, b.getY() - 1.0f, 2.0f, b.getHeight() + 2.0f));
    if (big) label (g, juce::String ((int) std::lround (amount * 100.0f)) + "%", b.reduced (4.0f, 0.0f), 10.0f, juce::Colours::white.withAlpha (0.9f), amount >= 0 ? juce::Justification::centredLeft : juce::Justification::centredRight, true);
}
void curveIcon (juce::Graphics& g, R b, float curve, juce::Colour c)
{
    g.setColour (cLine.withAlpha (0.6f)); g.fillRoundedRectangle (b, 3.0f);
    juce::Path p;
    for (int i = 0; i <= 16; ++i)
    {
        const float x = (float) i / 16.0f, y = MM::shape (x, curve);
        const P q (b.getX() + 3.0f + x * (b.getWidth() - 6.0f), b.getBottom() - 3.0f - juce::jlimit (0.0f, 1.0f, y) * (b.getHeight() - 6.0f));
        if (i == 0) p.startNewSubPath (q); else p.lineTo (q);
    }
    g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.3f));
}

void drawModMatrix (juce::Graphics& g, MM& m, R r, bool big, juce::Colour acc)
{
    const auto G = mmGeom (m, r, big);
    int used = 0; for (int k = 0; k < MM::kSlots; ++k) used += m.pi (MM::prm (k, MM::fSrc)) > 0;
    if (big)
    {
        label (g, "MOD MATRIX", G.head, 15.0f, juce::Colours::white, juce::Justification::centredLeft, true);
        label (g, juce::String (used) + " / 16 slots   -   groups by source, click a source to swap it for the whole group", G.head.withTrimmedLeft (130.0f), 11.0f, cDim);
        g.setColour (acc.withAlpha (used < MM::kSlots ? 0.85f : 0.25f)); g.fillRoundedRectangle (G.add, 5.0f);
        label (g, "+  ADD MODULATION", G.add, 12.0f, juce::Colours::black, juce::Justification::centred, true);
        auto titles = R (G.body.getX(), G.body.getY() - 18.0f, G.body.getWidth(), 14.0f);
        auto t = [&] (const R& col, const char* s) { label (g, s, R (col.getX() + 3, titles.getY(), col.getWidth(), 14.0f), 10.0f, cDim, juce::Justification::centredLeft, true); };
        label (g, "SOURCE", R (titles.getX() + 3, titles.getY(), 140, 14), 10.0f, cDim, juce::Justification::centredLeft, true);
        t (G.colDest, "DESTINATION"); t (G.colAmt, "AMOUNT"); t (G.colCurve, "CURVE"); t (G.colVia, "VIA"); t (G.colLag, "LAG"); t (G.colLive, "LIVE");
    }
    if (G.rows.empty())
    {
        label (g, big ? "No modulation yet - click  + ADD MODULATION,  pick a source, then click its destination and choose any knob of the patch."
                      : "+ click below to add a modulation", G.body, big ? 13.0f : 8.5f, cDim, juce::Justification::centred);
    }
    for (const auto& row : G.rows)
    {
        const auto sc = srcColour (row.src);
        if (row.header)
        {
            const bool col = m.collapsedGroup[(size_t) row.src] != 0;
            auto h = row.r;
            g.setColour (sc.withAlpha (0.12f)); g.fillRoundedRectangle (h, 4.0f);
            label (g, col ? juce::String::fromUTF8 ("\xe2\x96\xb8") : juce::String::fromUTF8 ("\xe2\x96\xbe"), h.removeFromLeft (18.0f), 12.0f, sc, juce::Justification::centred);
            auto chipR = h.removeFromLeft (130.0f).reduced (0, 2.0f);
            g.setColour (sc); g.fillRoundedRectangle (chipR, 4.0f);
            label (g, srcName (row.src), chipR, 11.0f, juce::Colours::black, juce::Justification::centred, true);
            // live value of the source
            float sv = 0; for (int k = 0; k < MM::kSlots; ++k) if (m.pi (MM::prm (k, MM::fSrc)) == row.src) { sv = m.uiSrc[k].load(); break; }
            auto meter = h.removeFromLeft (90.0f).reduced (8.0f, 7.0f);
            g.setColour (cLine); g.fillRoundedRectangle (meter, 2.0f);
            const bool bip = MM::bipolarSource (row.src);
            if (bip) { const float cx = meter.getCentreX(), x = cx + juce::jlimit (-1.0f, 1.0f, sv) * meter.getWidth() * 0.5f; g.setColour (sc); g.fillRect (R (std::min (cx, x), meter.getY(), std::abs (x - cx), meter.getHeight())); }
            else { g.setColour (sc); g.fillRect (meter.withWidth (meter.getWidth() * juce::jlimit (0.0f, 1.0f, sv))); }
            label (g, juce::String (row.count) + (row.count == 1 ? " destination" : " destinations"), h, 10.5f, cDim);
            continue;
        }
        const int k = row.slot;
        const float amt = m.p (MM::prm (k, MM::fAmount)), live = m.uiSlot[k].load();
        const int dest = m.pi (MM::prm (k, MM::fDest)), via = m.pi (MM::prm (k, MM::fVia));
        if (! big)
        {
            auto rr = row.r;
            auto dot = rr.removeFromLeft (8.0f);
            g.setColour (sc); g.fillEllipse (dot.withSizeKeepingCentre (6.0f, 6.0f));
            auto nameR = rr.removeFromLeft (rr.getWidth() * 0.30f);
            label (g, srcName (row.src), nameR, 8.0f, juce::Colours::white.withAlpha (0.9f), juce::Justification::centredLeft, true);
            auto bar = rr.removeFromLeft (rr.getWidth() * 0.38f).reduced (2.0f, 4.0f);
            bipolarBar (g, bar, amt, live, sc, false);
            label (g, dest <= 0 ? juce::String ("+ dest") : destText (m, dest), rr.reduced (2.0f, 0.0f), 7.5f, dest <= 0 ? acc : cDim.brighter (0.4f), juce::Justification::centredLeft, false);
            continue;
        }
        g.setColour (juce::Colours::white.withAlpha (k % 2 ? 0.02f : 0.04f)); g.fillRoundedRectangle (row.r, 3.0f);
        label (g, "slot " + juce::String (k + 1), R (row.r.getX() + 24, row.r.getY(), 100, row.r.getHeight()), 10.0f, cDim);
        auto dR = colIn (G.colDest, row.r);
        g.setColour (dest > 0 ? cLine.brighter (0.15f) : acc.withAlpha (0.25f)); g.fillRoundedRectangle (dR, 4.0f);
        label (g, destText (m, dest), dR.reduced (6.0f, 0.0f), 11.0f, dest > 0 ? juce::Colours::white : acc, juce::Justification::centredLeft, dest > 0);
        bipolarBar (g, colIn (G.colAmt, row.r).reduced (0.0f, 3.0f), amt, live, sc, true);
        curveIcon (g, colIn (G.colCurve, row.r), m.p (MM::prm (k, MM::fCurve)), sc);
        auto vR = colIn (G.colVia, row.r);
        g.setColour (via > 0 ? srcColour (via).withAlpha (0.8f) : cLine); g.fillRoundedRectangle (vR, 4.0f);
        label (g, via > 0 ? srcName (via) : juce::String ("via -"), vR, 10.5f, via > 0 ? juce::Colours::black : cDim, juce::Justification::centred, via > 0);
        const float lag = m.p (MM::prm (k, MM::fLag));
        label (g, lag <= 0.5f ? juce::String ("-") : juce::String ((int) lag) + " ms", colIn (G.colLag, row.r), 10.5f, juce::Colours::white.withAlpha (0.8f), juce::Justification::centred);
        // live: a mini meter of the slot's output
        auto lR = colIn (G.colLive, row.r).reduced (4.0f, 5.0f);
        g.setColour (cLine); g.fillRoundedRectangle (lR, 2.0f);
        const float cx = lR.getCentreX(), x = cx + juce::jlimit (-1.0f, 1.0f, live) * lR.getWidth() * 0.5f;
        g.setColour (sc); g.fillRect (R (std::min (cx, x), lR.getY(), std::abs (x - cx), lR.getHeight()));
        auto xR = colIn (G.colDel, row.r);
        label (g, juce::String::fromUTF8 ("\xc3\x97"), xR, 14.0f, cDim, juce::Justification::centred);
    }
    if (G.hidden > 0) label (g, "+" + juce::String (G.hidden) + " more (open the editor)",
                             G.body.withY (G.body.getBottom() - 12.0f).withHeight (12.0f),
                             big ? 10.0f : 7.5f, cDim, juce::Justification::centredRight);
    if (! big)
    {
        g.setColour (acc.withAlpha (used < MM::kSlots ? 0.25f : 0.08f)); g.fillRoundedRectangle (G.add, 3.0f);
        label (g, "+ add   (" + juce::String (used) + "/16)", G.add, 8.0f, acc.brighter (0.3f), juce::Justification::centred, true);
    }
}

// menus (async; the node lives in the patch for the menu's life time)
void mmSourceMenu (MM& m, bool includeNone, std::function<void (int)> done)
{
    juce::PopupMenu menu;
    const auto& v = MM::sourceNames();
    juce::PopupMenu ins, notes, ctl, mac;
    for (int s = 1; s < (int) v.size(); ++s)
    {
        auto& sub = s <= MM::sIn8 ? ins : s <= MM::sGate || s == MM::sRandom ? notes : s >= MM::sMacro1 && s <= MM::sMacro8 ? mac : ctl;
        sub.addItem (s + 1, v[(size_t) s]);
    }
    menu.addSubMenu ("Inputs (patch LFOs, envelopes ...)", ins);
    menu.addSubMenu ("Note: velocity, key, gate, random", notes);
    menu.addSubMenu ("Controllers: wheel, bend, aftertouch ...", ctl);
    menu.addSubMenu ("Macros", mac);
    if (includeNone) { menu.addSeparator(); menu.addItem (1, "None"); }
    (void) m;
    menu.showMenuAsync (juce::PopupMenu::Options(), [done] (int r) { if (r > 0) done (r - 1); });
}
void mmDestMenu (MM& m, int slot)
{
    juce::PopupMenu menu;
    menu.addItem (1, "Any knob of the patch...");
    juce::PopupMenu outs, slots;
    for (int d = 1; d <= MM::kDest; ++d) outs.addItem (100 + d, destText (m, d));
    for (int j = 0; j < MM::kSlots; ++j) if (j != slot && m.pi (MM::prm (j, MM::fSrc)) > 0) slots.addItem (200 + j, "Slot " + juce::String (j + 1) + " amount (" + srcName (m.pi (MM::prm (j, MM::fSrc))) + ")");
    menu.addSubMenu ("Dest output (cable it yourself)", outs);
    menu.addSubMenu ("Amount of another slot", slots, slots.getNumItems() > 0);
    menu.addSeparator();
    menu.addItem (2, "No destination");
    auto* mp = &m;
    auto picker = destinationPicker();
    menu.showMenuAsync (juce::PopupMenu::Options(), [mp, slot, picker] (int r)
    {
        if (r == 1) { if (picker) picker (*mp, slot); }
        else if (r == 2) mp->setParam (MM::prm (slot, MM::fDest), 0.0f);
        else if (r > 100 && r <= 100 + MM::kDest) mp->setParam (MM::prm (slot, MM::fDest), (float) (r - 100));
        else if (r >= 200) mp->setParam (MM::prm (slot, MM::fDest), (float) (MM::kDest + 1 + (r - 200)));
    });
}
} // namespace

std::function<void (sg::Node&, int)>& destinationPicker() { static std::function<void (sg::Node&, int)> f; return f; }

//==============================================================================
static float splitMax (const sg::Node& n) { return std::max (21.0f, std::min (20000.0f, n.sr * 0.45f)); }
static int splitCount (const sg::Node& n) { return std::clamp (n.pi (0), 2, n.spec.id == "ms_band_split" ? 4 : 5) - 1; }
static R splitPlot (R r) { return r.reduced (8.0f, 6.0f).withTrimmedBottom (16.0f); }
static float splitFreq (const sg::Node& n, int i) {
    float f = 20.0f; const int count = splitCount(n);
    for (int j=0; j<=i; ++j) f = std::min(splitMax(n), std::max(j ? f*1.05f : 20.0f, std::min(n.p(1+j), splitMax(n)/std::pow(1.05f,float(count-1-j)))));
    return f;
}
static float splitX (const sg::Node& n, R r, float f) { return r.getX()+r.getWidth()*std::log(std::max(20.0f,f)/20.0f)/std::log(splitMax(n)/20.0f); }
static void drawSplit (juce::Graphics& g, sg::Node& n, R r, juce::Colour acc) {
    auto a=splitPlot(r); if(a.getWidth()<1 || a.getHeight()<1) return;
    constexpr int N=2048; std::array<float,N> x{}; std::array<std::complex<float>,N> b{};
    if(auto* ring=n.displayRing()) ring->readLatest(x.data(),N);
    for(int i=0;i<N;++i) b[i]={x[i]*(0.5f-0.5f*std::cos(sg::kTwoPi*i/N)),0};
    sg::FFT::get(N).perform(b.data(),false);
    juce::Path path; path.startNewSubPath(a.getX(),a.getBottom());
    for(int i=0;i<160;++i) { float f=20.0f*std::pow(splitMax(n)/20.0f,float(i)/159); int k=std::clamp(int(f*N/std::max(1.0f,n.sr)),1,N/2-1); float db=20*std::log10(std::abs(b[k])*4/N+1e-8f); path.lineTo(splitX(n,a,f),a.getBottom()-a.getHeight()*std::clamp((db+96)/96,0.0f,1.0f)); }
    path.lineTo(a.getRight(),a.getBottom()); path.closeSubPath(); g.setColour(acc.withAlpha(0.35f)); g.fillPath(path);
    for(int i=0;i<splitCount(n);++i) { float f=splitFreq(n,i), x0=splitX(n,a,f); g.setColour(acc); g.drawVerticalLine(int(x0),a.getY(),a.getBottom()); g.fillEllipse(x0-4,a.getCentreY()-4,8,8); g.setFont(uiFont(10.0f)); g.drawFittedText(juce::String(f,0)+" Hz",R(x0-34,a.getBottom(),68,16).getIntersection(r).toNearestInt(),juce::Justification::centred,1); }
}
void draw (juce::Graphics& g, sg::Node& node, R r, bool big)
{
    const auto acc = categoryColour (node.spec.cat);
    panel (g, r, acc);
    juce::Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (r.toNearestInt());
    if (node.spec.editor == "splitter") drawSplit(g,node,r,acc);
    else if (auto* v = dynamic_cast<sg::VectorSynthNode*> (&node)) drawVector (g, *v, r, big, acc);
    else if (auto* m = dynamic_cast<sg::MacroOscNode*> (&node)) drawMacro (g, *m, r, big, acc);
    else if (auto* t = dynamic_cast<sg::TidalModNode*> (&node)) drawTides (g, *t, r, big, acc);
    else if (auto* s = dynamic_cast<sg::RandomSamplerNode*> (&node)) drawMarbles (g, *s, r, big, acc);
    else if (auto* d = dynamic_cast<sg::TopoDrumsNode*> (&node)) drawGrids (g, *d, r, big, acc);
    else if (auto* w = dynamic_cast<sg::MetaModNode*> (&node)) drawWarps (g, *w, r, big, acc);
    else if (auto* e = dynamic_cast<sg::SegmentGenNode*> (&node)) drawStages (g, *e, r, big, acc);
    else if (auto* nn = dynamic_cast<sg::NeuralNetNode*> (&node)) drawNeural (g, *nn, r, big, acc);
    else if (auto* xz = dynamic_cast<sg::XyzhNode*> (&node)) drawXyzh (g, *xz, r, big, acc);
    else if (auto* an = dynamic_cast<sg::SignalAnalyzerNode*> (&node)) drawAnalyzer (g, *an, r, big, acc);
    else if (auto* mm = dynamic_cast<sg::ModMatrixNode*> (&node)) drawModMatrix (g, *mm, r, big, acc);
}

//==============================================================================
bool begin (sg::Node& node, R r, P p, bool big, DragState& st)
{
    st = DragState(); st.start = p;
    if (node.spec.editor == "splitter") { auto a=splitPlot(r); if(!a.contains(p)) return false; float best=14.0f; for(int i=0;i<splitCount(node);++i) { float d=std::abs(p.x-splitX(node,a,splitFreq(node,i))); if(d<best){best=d;st.target=i;} } return st.target>=0; }
    if (! r.contains (p)) return false;
    if (auto* v = dynamic_cast<sg::VectorSynthNode*> (&node))
    {
        const auto G = vecGeom (r, big);
        if (big)
            for (int k = 0; k < 5; ++k)
                if (vecToScreen (G, v->p (sg::VectorSynthNode::pP0x + k * 2), v->p (sg::VectorSynthNode::pP0y + k * 2)).getDistanceFrom (p) < 11.0f) { st.target = 1 + k; return true; }
        if (G.pad.expanded (6.0f).contains (p)) { st.target = 0; drag (node, r, p, big, st, false); return true; }
        return false;
    }
    if (auto* m = dynamic_cast<sg::MacroOscNode*> (&node))
    {
        const auto G = macroGeom (r, big);
        if (G.grid.contains (p))
        {
            const float cw = G.grid.getWidth() / 4.0f;
            const int i = juce::jlimit (0, 3, (int) ((p.y - G.grid.getY()) / cw)) * 4 + juce::jlimit (0, 3, (int) ((p.x - G.grid.getX()) / cw));
            m->setParam (sg::MacroOscNode::pModel, (float) i);
            st.target = 100;                    // a click, nothing to drag
            return true;
        }
        if (G.bars.expanded (0, 2.0f).contains (p))
        {
            const int k = juce::jlimit (0, 2, (int) ((p.y - G.bars.getY()) / (G.bars.getHeight() / 3.0f)));
            st.target = k;
            drag (node, r, p, big, st, false);
            return true;
        }
        return false;
    }
    if (dynamic_cast<sg::TidalModNode*> (&node))
    {
        st.target = 0; st.startA = pn (node, sg::TidalModNode::pSlope); st.startB = pn (node, sg::TidalModNode::pShape);
        return true;
    }
    if (dynamic_cast<sg::RandomSamplerNode*> (&node))
    {
        st.target = 0; st.startA = pn (node, sg::RandomSamplerNode::pXSpread); st.startB = pn (node, sg::RandomSamplerNode::pXBias);
        return true;
    }
    if (dynamic_cast<sg::TopoDrumsNode*> (&node))
    {
        const auto G = gridsGeom (r, big);
        if (G.map.expanded (4.0f).contains (p)) { st.target = 0; drag (node, r, p, big, st, false); return true; }
        if (big && G.lanes.contains (p))
        {
            auto lanes = G.lanes; lanes.removeFromTop (18.0f);
            st.target = 1 + juce::jlimit (0, 2, (int) ((p.y - lanes.getY()) / (lanes.getHeight() / 3.0f)));     // density of that lane
            st.startA = pn (node, sg::TopoDrumsNode::pDensBD + st.target - 1);
            return true;
        }
        return false;
    }
    if (dynamic_cast<sg::MetaModNode*> (&node))
    {
        st.target = 0; st.startA = node.p (sg::MetaModNode::pAlgo); st.startB = pn (node, sg::MetaModNode::pTimbre);
        return true;
    }
    if (auto* e = dynamic_cast<sg::SegmentGenNode*> (&node))
    {
        using S = sg::SegmentGenNode;
        auto area = r.reduced (big ? 24.0f : 7.0f, big ? 24.0f : 7.0f);
        const auto sp = stagePoints (*e, area);
        float best = big ? 18.0f : 12.0f;
        for (int k = 1; k < (int) sp.pts.size(); ++k)
        {
            const float d = std::abs (sp.pts[(size_t) k].x - p.x) + 0.3f * std::abs (sp.pts[(size_t) k].y - p.y);
            if (d < best) { best = d; st.target = sp.seg[(size_t) k]; }
        }
        if (st.target < 0) return false;
        st.startA = e->p (S::tim (st.target)); st.startB = e->p (S::shp (st.target));
        return true;
    }
    if (auto* nn = dynamic_cast<sg::NeuralNetNode*> (&node))
    {
        using N = sg::NeuralNetNode;
        const auto G = nnGeom (r, big);
        for (int k = 0; k < 3; ++k)
        {
            if (G.mode[k].expanded (1.0f).contains (p)) { nn->setParam (N::pMode, (float) k); st.target = 100; return true; }
            if (G.size[k].expanded (1.0f).contains (p)) { nn->setParam (N::pSize, (float) k); st.target = 100; return true; }
        }
        if (G.teach.expanded (1.0f).contains (p)) { nn->setParam (N::pTeach, nn->pi (N::pTeach) == 1 ? 0.0f : 1.0f); st.target = 100; return true; }
        if (G.clear.expanded (1.0f).contains (p))
        {
            nn->setParam (N::pClear, nn->pi (N::pClear) == 1 ? 0.0f : 1.0f);      // any change of Clear forgets the examples
            st.target = 100; return true;
        }
        if (nn->pi (N::pMode) == 1 && (G.net.contains (p) || G.status.contains (p))) { st.target = 0; st.startA = pn (node, N::pMorph); return true; }
        return false;
    }
    if (auto* mm = dynamic_cast<sg::ModMatrixNode*> (&node))
    {
        const auto G = mmGeom (*mm, r, big);
        auto* mp = mm;
        if (G.add.contains (p))
        {
            const int slot = mm->freeSlot();
            if (slot >= 0)
                mmSourceMenu (*mm, false, [mp, slot] (int s)
                {
                    mp->setParam (MM::prm (slot, MM::fSrc), (float) s);
                    mp->setParam (MM::prm (slot, MM::fAmount), 0.5f);
                    mmDestMenu (*mp, slot);                        // straight on to the destination
                });
            st.target = 100; return true;
        }
        for (const auto& row : G.rows)
        {
            if (! row.r.contains (p)) continue;
            if (row.header)
            {
                if (p.x < row.r.getX() + 18.0f) { mm->collapsedGroup[(size_t) row.src] ^= 1; st.target = 100; return true; }
                const int from = row.src;
                mmSourceMenu (*mm, true, [mp, from] (int s)                // swap the source of the whole group
                {
                    for (int k = 0; k < MM::kSlots; ++k)
                        if (mp->pi (MM::prm (k, MM::fSrc)) == from) mp->setParam (MM::prm (k, MM::fSrc), (float) s);
                });
                st.target = 100; return true;
            }
            const int k = row.slot;
            if (! big)
            {
                // small face: the right part opens the destination menu, the rest drags the amount
                if (p.x > row.r.getX() + 8.0f + (row.r.getWidth() - 8.0f) * 0.30f + (row.r.getWidth() - 8.0f) * 0.70f * 0.38f) { mmDestMenu (*mm, k); st.target = 100; return true; }
                st.target = 1000 + k * 4; st.startA = mm->p (MM::prm (k, MM::fAmount)); return true;
            }
            if (colIn (G.colDest, row.r).contains (p)) { mmDestMenu (*mm, k); st.target = 100; return true; }
            if (colIn (G.colAmt, row.r).contains (p))
            {
                st.target = 1000 + k * 4;
                const auto b = colIn (G.colAmt, row.r);
                mm->setParam (MM::prm (k, MM::fAmount), juce::jlimit (-1.0f, 1.0f, (p.x - b.getCentreX()) / (b.getWidth() * 0.5f)));
                st.startA = mm->p (MM::prm (k, MM::fAmount)); st.start = p; return true;
            }
            if (colIn (G.colCurve, row.r).contains (p)) { st.target = 1000 + k * 4 + 1; st.startA = mm->p (MM::prm (k, MM::fCurve)); return true; }
            if (colIn (G.colVia, row.r).contains (p))
            {
                mmSourceMenu (*mm, true, [mp, k] (int s) { mp->setParam (MM::prm (k, MM::fVia), (float) s); });
                st.target = 100; return true;
            }
            if (colIn (G.colLag, row.r).contains (p)) { st.target = 1000 + k * 4 + 2; st.startA = pn (node, MM::prm (k, MM::fLag)); return true; }
            if (colIn (G.colDel, row.r).contains (p))
            {
                for (auto f : { MM::fSrc, MM::fVia, MM::fDest, MM::fCurve, MM::fLag }) mm->setParam (MM::prm (k, f), 0.0f);
                mm->setParam (MM::prm (k, MM::fAmount), 0.5f);
                st.target = 100; return true;
            }
            // the source cell of a slot: change only this slot's source
            mmSourceMenu (*mm, true, [mp, k] (int s) { mp->setParam (MM::prm (k, MM::fSrc), (float) s); });
            st.target = 100; return true;
        }
        return big;                                                   // the small face's empty area moves the module
    }
    if (auto* an = dynamic_cast<sg::SignalAnalyzerNode*> (&node))
    {
        using A = sg::SignalAnalyzerNode;
        if (! big) return false;                                 // the small face: drag moves the module
        const auto G = anaGeom (r);
        for (int k = 0; k < 7; ++k) if (G.tab[k].contains (p)) { an->setParam (A::pView, (float) k); st.target = 100; return true; }
        if (G.freeze.contains (p)) { an->setParam (A::pFreeze, an->pi (A::pFreeze) == 1 ? 0.0f : 1.0f); st.target = 100; return true; }
        if (G.reset.contains (p))
        {
            an->setParam (A::pReset, an->pi (A::pReset) == 1 ? 0.0f : 1.0f);     // any change resets the meters
            if (auto it = anaMap().find (&node); it != anaMap().end()) { it->second->a.resetDoctor(); std::fill (it->second->a.peakDb.begin(), it->second->a.peakDb.end(), -150.0f); }
            st.target = 100; return true;
        }
        if (an->pi (A::pView) == 6)
        {
            for (int k = 0; k < 6; ++k) if (G.sig[k].contains (p)) { an->setParam (A::pSignal, (float) k); st.target = 100; return true; }
            // drag left / right in the sine / ramp views: test frequency; up / down: test level
            st.target = 0; st.startA = pn (node, A::pFreq); st.startB = an->p (A::pLevel); return true;
        }
        return false;
    }
    if (auto* xz = dynamic_cast<sg::XyzhNode*> (&node))
    {
        using X = sg::XyzhNode;
        const auto C = xyzhCam (node, r, big);
        const P puck = project (C, xz->p (X::pX), xz->p (X::pY), xz->p (X::pZ));
        st.startA = xz->p (X::pX); st.startB = xz->p (X::pY);
        if (puck.getDistanceFrom (p) < (big ? 22.0f : 14.0f) || ! big) { st.target = 0; xyzhZStart (node) = xz->p (X::pZ); return true; }
        st.target = 1; st.startA = C.yaw; return true;          // big editor: drag the space to turn it
    }
    return false;
}

void drag (sg::Node& node, R r, P p, bool big, DragState& st, bool fine)
{
    if (node.spec.editor == "splitter") { int i=st.target; auto a=splitPlot(r); if(i<0 || i>=splitCount(node) || a.getWidth()<1) return; float f=20.0f*std::pow(splitMax(node)/20.0f,std::clamp((p.x-a.getX())/a.getWidth(),0.0f,1.0f)); float lo=i?splitFreq(node,i-1)*1.05f:20.0f; float hi=i+1<splitCount(node)?splitFreq(node,i+1)/1.05f:splitMax(node); node.setParam(1+i,std::clamp(f,lo,std::max(lo,hi))); return; }
    const float k = fine ? 0.25f : 1.0f;
    const P d = (p - st.start) * k;
    if (auto* v = dynamic_cast<sg::VectorSynthNode*> (&node))
    {
        const auto G = vecGeom (r, big);
        float x = juce::jlimit (-1.0f, 1.0f, (p.x - G.centre.x) / G.rad), y = juce::jlimit (-1.0f, 1.0f, (G.centre.y - p.y) / G.rad);
        // stay inside the diamond
        const float s = std::abs (x) + std::abs (y);
        if (s > 1.0f) { x /= s; y /= s; }
        if (st.target == 0) { v->setParam (sg::VectorSynthNode::pX, x); v->setParam (sg::VectorSynthNode::pY, y); }
        else if (st.target >= 1 && st.target <= 5) { v->setParam (sg::VectorSynthNode::pP0x + (st.target - 1) * 2, x); v->setParam (sg::VectorSynthNode::pP0y + (st.target - 1) * 2, y); }
        return;
    }
    if (dynamic_cast<sg::MacroOscNode*> (&node))
    {
        if (st.target < 0 || st.target > 2) return;
        const auto G = macroGeom (r, big);
        const int prm[3] = { sg::MacroOscNode::pHarm, sg::MacroOscNode::pTimbre, sg::MacroOscNode::pMorph };
        setN (node, prm[st.target], (p.x - G.bars.getX()) / G.bars.getWidth());
        return;
    }
    const float sx = d.x / std::max (40.0f, r.getWidth() * 0.6f), sy = -d.y / std::max (30.0f, r.getHeight() * 0.8f);
    if (dynamic_cast<sg::TidalModNode*> (&node)) { setN (node, sg::TidalModNode::pSlope, st.startA + sx); setN (node, sg::TidalModNode::pShape, st.startB + sy); return; }
    if (dynamic_cast<sg::RandomSamplerNode*> (&node)) { setN (node, sg::RandomSamplerNode::pXSpread, st.startA + sx); setN (node, sg::RandomSamplerNode::pXBias, st.startB + sy); return; }
    if (dynamic_cast<sg::TopoDrumsNode*> (&node))
    {
        const auto G = gridsGeom (r, big);
        if (st.target == 0)
        {
            setN (node, sg::TopoDrumsNode::pMapX, (p.x - G.map.getX()) / G.map.getWidth());
            setN (node, sg::TopoDrumsNode::pMapY, (p.y - G.map.getY()) / G.map.getHeight());
        }
        else if (st.target >= 1 && st.target <= 3) setN (node, sg::TopoDrumsNode::pDensBD + st.target - 1, st.startA + sy);
        return;
    }
    if (dynamic_cast<sg::MetaModNode*> (&node)) { setV (node, sg::MetaModNode::pAlgo, st.startA + sx * 7.0f); setN (node, sg::MetaModNode::pTimbre, st.startB + sy); return; }
    if (auto* e = dynamic_cast<sg::SegmentGenNode*> (&node))
    {
        using S = sg::SegmentGenNode;
        if (st.target < 0) return;
        auto area = r.reduced (big ? 24.0f : 7.0f, big ? 24.0f : 7.0f);
        const bool alt = juce::ModifierKeys::currentModifiers.isAltDown();
        if (alt) { setV (node, S::shp (st.target), st.startB + sy * 2.0f); return; }
        setN (node, S::lvl (st.target), (area.getBottom() - p.y) / area.getHeight());
        if (big) setV (node, S::tim (st.target), st.startA * std::exp2 (d.x / 40.0f));       // 40 px = double / half the time
        (void) e;
        return;
    }
    if (auto* mm = dynamic_cast<sg::ModMatrixNode*> (&node))
    {
        if (st.target < 1000) return;
        const int slot = (st.target - 1000) / 4, f = (st.target - 1000) % 4;
        if (f == 0) setV (node, MM::prm (slot, MM::fAmount), st.startA + d.x / std::max (60.0f, big ? 180.0f : r.getWidth() * 0.4f) * 1.0f);
        else if (f == 1) setV (node, MM::prm (slot, MM::fCurve), st.startA - d.y / 60.0f);
        else if (f == 2) setN (node, MM::prm (slot, MM::fLag), st.startA - d.y / 120.0f);
        (void) mm;
        return;
    }
    if (dynamic_cast<sg::SignalAnalyzerNode*> (&node))
    {
        using A = sg::SignalAnalyzerNode;
        if (st.target != 0) return;
        setN (node, A::pFreq, st.startA + d.x / std::max (200.0f, r.getWidth()));
        setV (node, A::pLevel, st.startB - d.y * 0.1f);
        return;
    }
    if (dynamic_cast<sg::NeuralNetNode*> (&node))
    {
        if (st.target == 0) setN (node, sg::NeuralNetNode::pMorph, st.startA + d.x / std::max (60.0f, r.getWidth() * 0.7f));
        return;
    }
    if (dynamic_cast<sg::XyzhNode*> (&node))
    {
        using X = sg::XyzhNode;
        const auto C = xyzhCam (node, r, big);
        if (st.target == 1) { xyzhYaw()[&node] = st.startA + d.x * 0.012f; return; }
        if (st.target != 0) return;
        if (juce::ModifierKeys::currentModifiers.isAltDown())
        {
            const float unitUp = std::max (10.0f, project (C, 0.5f, 0.5f, 0.0f).y - project (C, 0.5f, 0.5f, 1.0f).y);
            setV (node, X::pZ, xyzhZStart (node) - d.y / unitUp);
            return;
        }
        // move in the floor plane: solve the screen delta against the projected X and Y axes
        const float z = node.p (X::pZ);
        const P o = project (C, st.startA, st.startB, z);
        const P ax = project (C, st.startA + 0.1f, st.startB, z) - o, ay = project (C, st.startA, st.startB + 0.1f, z) - o;
        const float det = ax.x * ay.y - ax.y * ay.x;
        if (std::abs (det) < 1.0e-4f) return;
        const float a = (d.x * ay.y - d.y * ay.x) / det, b = (ax.x * d.y - ax.y * d.x) / det;
        setV (node, X::pX, st.startA + a * 0.1f);
        setV (node, X::pY, st.startB + b * 0.1f);
    }
}

juce::String hint (const std::string& e, bool big)
{
    if (e == "splitter") return "Drag crossover handles; spectrum shows the first input channel (voice 1).";
    if (e == "vector") return big ? "Drag the dot to move the joystick, drag the numbered points to shape the vector envelope path" : "Drag the dot: vector position (double-click for the path editor)";
    if (e == "macro") return "Click an engine in the grid; drag the bars: Harmonics / Timbre / Morph";
    if (e == "tides") return "Drag: left/right = Slope, up/down = Shape";
    if (e == "marbles") return "Drag: left/right = Spread, up/down = Bias";
    if (e == "grids") return big ? "Drag on the map to blend rhythms; drag a lane up/down to set its density" : "Drag on the map square to blend the rhythms";
    if (e == "warps") return "Drag: left/right = algorithm, up/down = timbre";
    if (e == "stages") return big ? "Drag a point: up/down = level, left/right = time, Alt = curve" : "Drag a point up/down to set its level (Alt = curve)";
    if (e == "modmatrix") return big ? "+ ADD MODULATION: pick a source, then any knob. Drag Amount left / right, Curve and Lag up / down, click Via, x deletes. Click a group's source to swap it for all its slots, the arrow folds the group"
                                     : "Drag a row: amount. Click a row's destination: choose any knob. + add: new modulation. Double-click: full matrix";
    if (e == "analyzer") return big ? "Click the tabs. DOCTOR: patch Test -> a module -> Return and pick a signal; drag in the doctor view: left / right = test frequency, up / down = test level"
                                    : "Spectrum, scope and loudness - double-click for the full analyzer (Insight, Loudness, Doctor ...)";
    if (e == "neuralnet") return big ? "Click Learn / Chaos / Model and S / M / L. Learn: patch Targets, click TEACH (or gate Teach), play, click TEACH again. Chaos: drag the network to morph"
                                     : "Click the chips: mode, size, Teach, Clear. Chaos: drag to morph";
    if (e == "xyzh") return big ? "Drag the puck to move X / Y, Alt + drag = height Z, drag empty space to turn the cube" : "Drag: move the puck X / Y (Alt = height Z). Double-click for the 3D editor";
    return {};
}

uint64_t liveSignature (sg::Node& node)
{
    if (node.spec.editor == "splitter") { if(auto* ring=node.displayRing()) return ring->sequence(); }
    uint64_t s = 1469598103934665603ull;
    auto mix = [&s] (float f) { uint32_t u; std::memcpy (&u, &f, 4); s ^= u + 0x9e3779b97f4a7c15ull + (s << 6) + (s >> 2); };
    if (auto* v = dynamic_cast<sg::VectorSynthNode*> (&node)) { mix (v->uiX.load()); mix (v->uiY.load()); }
    else if (auto* m = dynamic_cast<sg::MacroOscNode*> (&node)) { mix ((float) m->scopeW.load()); mix (m->uiEnv.load()); }
    else if (auto* t = dynamic_cast<sg::TidalModNode*> (&node)) for (int k = 0; k < 4; ++k) mix (t->uiPhase[k].load());
    else if (auto* r = dynamic_cast<sg::RandomSamplerNode*> (&node)) { mix ((float) r->uiHistW.load()); }
    else if (auto* d = dynamic_cast<sg::TopoDrumsNode*> (&node)) { mix ((float) d->uiStep.load()); mix ((float) d->uiHits.load()); }
    else if (auto* w = dynamic_cast<sg::MetaModNode*> (&node)) { mix ((float) w->scopeW.load()); }
    else if (auto* e = dynamic_cast<sg::SegmentGenNode*> (&node)) { mix ((float) e->uiSeg.load()); mix (e->uiValue.load()); }
    else if (auto* nn = dynamic_cast<sg::NeuralNetNode*> (&node))
    {
        for (int k = 0; k < 4; ++k) { mix (nn->uiOut[k].load()); mix (nn->uiIn[k].load()); }
        mix (nn->uiLoss.load()); mix ((float) nn->uiExamples.load()); mix ((float) nn->uiVersion.load()); mix ((float) nn->uiTeaching.load());
        if (nn->uiTeaching.load()) mix ((float) (int) (nowSec() * 15.0));      // keeps the Teach chip pulsing
    }
    else if (auto* mm = dynamic_cast<sg::ModMatrixNode*> (&node))
    {
        for (int k = 0; k < sg::ModMatrixNode::kSlots; ++k) mix (mm->uiSlot[k].load());
        for (auto& l : mm->destLabel) mix ((float) l.size());
    }
    else if (auto* an = dynamic_cast<sg::SignalAnalyzerNode*> (&node))
    {
        mix ((float) (an->written.load() >> 10)); mix (an->mMom.load()); mix ((float) (int) (nowSec() * 30.0));
    }
    else if (auto* xz = dynamic_cast<sg::XyzhNode*> (&node))
    {
        mix (xz->uiX.load()); mix (xz->uiY.load()); mix (xz->uiZ.load()); mix ((float) xz->trailW.load());
        for (int k = 0; k < 8; ++k) mix (xz->uiLevel[k].load());
        auto it = xyzhYaw().find (&node); if (it != xyzhYaw().end()) mix (it->second);
    }
    return s;
}
} // namespace sgui::modern
