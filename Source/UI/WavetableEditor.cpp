// =============================================================================
//  Spectra Grid - wavetable editor
// =============================================================================
#include "WavetableEditor.h"
#include "ModuleEditors.h"
#include "../Core/SGSpectralNodes.h"

namespace sgui
{
using sg::wt::kFrame;
static constexpr float kTwoPi = 6.283185307179586f;

//------------------------------------------------------------------------------
// formula support: x = phase -1..1, p = phase 0..1, w = table position 0..1, pi
struct WTScope : public juce::Expression::Scope
{
    double x = 0, p = 0, w = 0;
    mutable juce::Random rnd { 1234 };
    juce::Expression getSymbolValue (const juce::String& s) const override
    {
        if (s == "x") return juce::Expression (x);
        if (s == "p") return juce::Expression (p);
        if (s == "w" || s == "y") return juce::Expression (w);
        if (s == "pi") return juce::Expression (juce::MathConstants<double>::pi);
        if (s == "e") return juce::Expression (juce::MathConstants<double>::euler);
        return juce::Expression::Scope::getSymbolValue (s);
    }
    double evaluateFunction (const juce::String& f, const double* a, int n) const override
    {
        const double v = n > 0 ? a[0] : 0.0;
        if (f == "sqrt") return std::sqrt (std::abs (v));
        if (f == "exp") return std::exp (juce::jlimit (-50.0, 50.0, v));
        if (f == "log") return std::log (std::max (1.0e-9, std::abs (v)));
        if (f == "pow" && n > 1) return std::pow (std::abs (v), a[1]);
        if (f == "floor") return std::floor (v);
        if (f == "ceil") return std::ceil (v);
        if (f == "round") return std::round (v);
        if (f == "sign" || f == "sgn") return v > 0 ? 1.0 : (v < 0 ? -1.0 : 0.0);
        if (f == "tanh") return std::tanh (v);
        if (f == "atan") return std::atan (v);
        if (f == "fmod" && n > 1) return std::fmod (v, a[1] == 0 ? 1.0 : a[1]);
        if (f == "frac") return v - std::floor (v);
        if (f == "clip") return juce::jlimit (-1.0, 1.0, v);
        if (f == "saw") { const double t = v / (2.0 * juce::MathConstants<double>::pi); return 2.0 * (t - std::floor (t + 0.5)); }
        if (f == "sqr" || f == "square") return std::sin (v) >= 0 ? 1.0 : -1.0;
        if (f == "tri") { const double t = v / (2.0 * juce::MathConstants<double>::pi); return 1.0 - 4.0 * std::abs (t - std::floor (t + 0.5)); }
        if (f == "rand") return rnd.nextDouble() * 2.0 - 1.0;
        if (f == "lerp" && n > 2) return a[0] + (a[1] - a[0]) * a[2];
        return juce::Expression::Scope::evaluateFunction (f, a, n);
    }
};

bool WavetableEditor::applyFormula (const juce::String& text, sg::wt::Frames& fr, juce::String& error)
{
    juce::String parseError;
    juce::Expression ex (text, parseError);
    if (parseError.isNotEmpty()) { error = parseError; return false; }
    WTScope sc;
    const int N = (int) fr.size();
    try
    {
        for (int f = 0; f < N; ++f)
        {
            sc.w = N > 1 ? (double) f / (N - 1) : 0.0;
            fr[(size_t) f].resize ((size_t) kFrame);
            for (int i = 0; i < kFrame; ++i)
            {
                sc.p = (double) i / kFrame; sc.x = sc.p * 2.0 - 1.0;
                const double v = ex.evaluate (sc);
                fr[(size_t) f][(size_t) i] = std::isfinite (v) ? (float) juce::jlimit (-4.0, 4.0, v) : 0.0f;
            }
        }
    }
    catch (...) { error = "evaluation failed"; return false; }
    for (auto& f : fr) { sg::wt::removeDC (f); }
    float pk = 0; for (auto& f : fr) for (float v : f) pk = std::max (pk, std::abs (v));
    if (pk > 1.0f) for (auto& f : fr) for (auto& v : f) v /= pk;
    return true;
}

// keep only the harmonics for which keep(h) is true, preserving the frame's peak level
static void filterHarmonics (std::vector<float>& f, const std::function<bool (int)>& keep)
{
    constexpr int H = 256;
    std::vector<float> mg, ph;
    sg::wt::analyzeFrame (f, mg, ph, H);
    float pk = 0;
    for (float v : f) pk = std::max (pk, std::abs (v));
    for (int h = 1; h <= H; ++h) if (! keep (h)) mg[(size_t) h] = 0.0f;
    f = sg::wt::synthFrame (mg, ph, H);
    float npk = 0;
    for (float v : f) npk = std::max (npk, std::abs (v));
    if (npk > 0) for (auto& v : f) v *= pk / npk;
}

//------------------------------------------------------------------------------
sg::wt::Frames WavetableEditor::generate (int which, int numFrames)
{
    numFrames = juce::jlimit (1, 256, numFrames);
    sg::wt::Frames out ((size_t) numFrames, std::vector<float> ((size_t) kFrame, 0.0f));
    juce::Random rnd (777);
    std::vector<float> mag (kHarm + 1), ph (kHarm + 1);
    for (int f = 0; f < numFrames; ++f)
    {
        const float w = numFrames > 1 ? (float) f / (float) (numFrames - 1) : 0.0f;
        auto& fr = out[(size_t) f];
        std::fill (mag.begin(), mag.end(), 0.0f); std::fill (ph.begin(), ph.end(), 0.0f);
        bool spectral = true;
        switch (which)
        {
            case 1: // sine -> triangle -> saw -> square
                spectral = false;
                for (int i = 0; i < kFrame; ++i)
                {
                    const float p = (float) i / kFrame;
                    const float s = std::sin (kTwoPi * p), t = 1.0f - 4.0f * std::abs (p - std::floor (p + 0.5f)), sw = 2.0f * (p - std::floor (p + 0.5f)), sq = p < 0.5f ? 1.0f : -1.0f;
                    const float seg = w * 3.0f; const int k = std::min (2, (int) seg); const float fr2 = seg - (float) k;
                    const float a[] = { s, t, sw, sq };
                    fr[(size_t) i] = a[k] + (a[k + 1] - a[k]) * fr2;
                }
                break;
            case 2: // PWM 50% -> 2%
                spectral = false;
                for (int i = 0; i < kFrame; ++i) fr[(size_t) i] = ((float) i / kFrame) < (0.5f - 0.48f * w) ? 1.0f : -1.0f;
                break;
            case 3: // saw harmonic sweep (low-pass opening)
                for (int h = 1; h <= kHarm; ++h) mag[(size_t) h] = (1.0f / (float) h) * std::exp (-(float) h / (1.0f + 120.0f * w * w));
                break;
            case 4: // hard sync sweep
                spectral = false;
                for (int i = 0; i < kFrame; ++i) { const float p = (float) i / kFrame * (1.0f + 7.0f * w); fr[(size_t) i] = 2.0f * (p - std::floor (p)) - 1.0f; }
                break;
            case 5: // formant sweep (vowel A -> I)
            {
                const float f1 = 700.0f + (300.0f - 700.0f) * w, f2 = 1200.0f + (2300.0f - 1200.0f) * w;
                for (int h = 1; h <= kHarm; ++h)
                {
                    const float hz = 110.0f * (float) h;
                    mag[(size_t) h] = (std::exp (-std::pow ((hz - f1) / 120.0f, 2.0f)) + 0.7f * std::exp (-std::pow ((hz - f2) / 160.0f, 2.0f)) + 0.02f / (float) h);
                }
                break;
            }
            case 6: // odd harmonics fade in (square-ish build)
                for (int h = 1; h <= kHarm; h += 2) mag[(size_t) h] = (1.0f / (float) h) * juce::jlimit (0.0f, 1.0f, w * 40.0f - (float) h * 0.25f + 1.0f);
                break;
            case 7: // random harmonic spectra (smoothly evolving)
            {
                juce::Random r1 (11), r2 (29);
                for (int h = 1; h <= 48; ++h) { const float a = r1.nextFloat(), b = r2.nextFloat(); mag[(size_t) h] = (a + (b - a) * w) / std::sqrt ((float) h); }
                break;
            }
            case 8: // phase-distortion (Casio CZ) resonance sweep
                spectral = false;
                for (int i = 0; i < kFrame; ++i)
                {
                    const float p = (float) i / kFrame;
                    const float win = 1.0f - p;
                    fr[(size_t) i] = std::sin (kTwoPi * p * (1.0f + 15.0f * w)) * win;
                }
                break;
            case 9: // FM sweep (index 0 -> 6)
                spectral = false;
                for (int i = 0; i < kFrame; ++i) { const float p = (float) i / kFrame; fr[(size_t) i] = std::sin (kTwoPi * p + 6.0f * w * std::sin (kTwoPi * 2.0f * p)); }
                break;
            case 10: // drawbar organ registrations
            {
                const int bars[] = { 1, 2, 3, 4, 6, 8, 10, 12, 16 };
                for (int k = 0; k < 9; ++k) mag[(size_t) bars[k]] = 0.5f + 0.5f * std::sin ((float) k * 1.3f + w * 6.0f);
                break;
            }
            case 11: // bitcrushed sine (digital steps)
                spectral = false;
                for (int i = 0; i < kFrame; ++i) { const float steps = 2.0f + 62.0f * (1.0f - w); fr[(size_t) i] = std::round (std::sin (kTwoPi * (float) i / kFrame) * steps) / steps; }
                break;
            default:
                spectral = false;
                for (int i = 0; i < kFrame; ++i) fr[(size_t) i] = std::sin (kTwoPi * (float) i / kFrame);
                break;
        }
        if (spectral) fr = sg::wt::synthFrame (mag, ph, kHarm);
        sg::wt::removeDC (fr);
        sg::wt::normalize (fr);
    }
    return out;
}

//==============================================================================
WavetableEditor::WavetableEditor (SpectraGridProcessor& p) : proc (p)
{
    setWantsKeyboardFocus (true);
    for (auto* b : { &drawBtn, &lineBtn, &smoothBtn, &magBtn, &phaseBtn, &genBtn, &procBtn, &morphBtn, &formulaBtn, &importBtn, &exportBtn, &frameBtn, &closeBtn })
        addAndMakeVisible (b);
    for (auto* c : { &bankBox, &modeBox, &countBox, &gridBox }) addAndMakeVisible (c);
    for (auto* b : { &drawBtn, &lineBtn, &smoothBtn }) { b->setClickingTogglesState (true); b->setRadioGroupId (921); }
    for (auto* b : { &magBtn, &phaseBtn }) { b->setClickingTogglesState (true); b->setRadioGroupId (922); }
    drawBtn.setToggleState (true, juce::dontSendNotification);
    magBtn.setToggleState (true, juce::dontSendNotification);
    addAndMakeVisible (warpBtn);
    warpBtn.setClickingTogglesState (true);
    warpBtn.setTooltip ("Warp view: warp modes, a drawn Remap curve and a live preview (replaces the harmonic strip)");
    warpBtn.onClick = [this] { setWarpView (warpBtn.getToggleState()); };
    addChildComponent (warpBox); addChildComponent (warpAmt); addChildComponent (remapEd);
    insertParams = std::make_unique<ParamPanel> (proc);
    addChildComponent (*insertParams);
    for (int i = 0; i < (int) sg::wtwarp::names().size(); ++i) warpBox.addItem (sg::wtwarp::names()[(size_t) i], i + 1);
    warpBox.onChange = [this]
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) { proc.pushUndo ("warp mode"); n->node->setParam (6, (float) (warpBox.getSelectedId() - 1)); ++proc.patchVersion; }
        repaint (warpPreview.getSmallestIntegerContainer().expanded (2));
    };
    warpAmt.setRange (0.0, 1.0, 0.0);
    warpAmt.setTextBoxStyle (juce::Slider::TextBoxRight, false, 44, 18);
    warpAmt.onDragStart = [this] { warpDragging = true; proc.pushUndo ("warp"); };
    warpAmt.onDragEnd = [this] { warpDragging = false; };
    warpAmt.onValueChange = [this]
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) n->node->setParam (7, (float) warpAmt.getValue());
        repaint (warpPreview.getSmallestIntegerContainer().expanded (2));
    };
    remapEd.setXLabel ("phase in  ->  phase out (Remap)");
    remapEd.onChange = [this]
    {
        const auto c = remapEd.getCurve();
        remapTab.bake (c);
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            if (auto* wn = dynamic_cast<sg::WavetableNode*> (n->node.get()))
            {
                wn->setCurve (0, c);
                if (wn->pi (6) != 11) { wn->setParam (6, 11.0f); warpBox.setSelectedId (12, juce::dontSendNotification); }   // drawing selects Remap
                if (wn->p (7) <= 0.001f)
                {
                    wn->setParam (7, 1.0f);
                    warpAmt.setValue (1.0, juce::dontSendNotification);
                }
                ++proc.patchVersion;
            }
        repaint (warpPreview.getSmallestIntegerContainer().expanded (2));
    };
    drawBtn.onClick = [this] { tool = Tool::Draw; };
    lineBtn.onClick = [this] { tool = Tool::Line; };
    smoothBtn.onClick = [this] { tool = Tool::Smooth; };
    magBtn.onClick = [this] { showPhase = false; repaint(); };
    phaseBtn.onClick = [this] { showPhase = true; repaint(); };

    bankBox.setTextWhenNothingSelected ("Load factory table...");
    const auto names = sg::builtinWaveBankNames();
    for (int i = 0; i < (int) names.size(); ++i) bankBox.addItem (names[(size_t) i], i + 1);
    bankBox.onChange = [this]
    {
        const int b = bankBox.getSelectedId() - 1;
        if (b < 0) return;
        beginEdit ("factory table");
        frames = sg::wt::fromBuiltin (b);
        tableName = bankBox.getText() + " (edit)";
        selectFrame (0, true);
        commit (true);
        bankBox.setSelectedId (0, juce::dontSendNotification);
    };
    modeBox.addItem ("Import: Fixed frames (.wav tables)", 1);
    modeBox.addItem ("Import: Pitch-sync (single cycles)", 2);
    modeBox.addItem ("Import: Harmonic resynthesis", 3);
    modeBox.addItem ("Import: Formant / vocal", 4);
    modeBox.setSelectedId (2, juce::dontSendNotification);
    for (int n : { 8, 16, 32, 64, 128, 256 }) countBox.addItem (juce::String (n) + " frames", n);
    countBox.setSelectedId (64, juce::dontSendNotification);
    gridBox.addItem ("Grid off", 1); for (int g : { 4, 8, 16, 32, 64 }) gridBox.addItem ("Grid " + juce::String (g), g);
    gridBox.setSelectedId (1, juce::dontSendNotification);
    gridBox.onChange = [this] { gridDiv = gridBox.getSelectedId() > 1 ? gridBox.getSelectedId() : 0; repaint(); };

    genBtn.onClick = [this] { showGenerateMenu(); };
    procBtn.onClick = [this] { showProcessMenu(); };
    morphBtn.onClick = [this] { showMorphMenu(); };
    formulaBtn.onClick = [this] { showFormula(); };
    importBtn.onClick = [this] { importAudio(); };
    exportBtn.onClick = [this] { exportWav(); };
    frameBtn.onClick = [this] { showFrameMenu(); };
    closeBtn.onClick = [this] { commit (true); if (onClose) onClose(); };
    importBtn.setTooltip ("Turn any audio into a wavetable. Pitch-sync extracts single cycles; Harmonic resynthesis rebuilds each frame "
                          "from tracked harmonics (clean, alias-free, phase-aligned); Formant keeps the spectral envelope over a fixed pitch.");
    startTimerHz (20);
}

WavetableEditor::~WavetableEditor() { stopTimer(); }

bool WavetableEditor::open (int id)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (id);
    if (! n || n->node->spec.id != "wavetable") return false;
    auto* wn = dynamic_cast<sg::WavetableNode*> (n->node.get());
    if (! wn) return false;
    tool = Tool::Draw;
    drawBtn.setToggleState (true, juce::dontSendNotification);
    nodeId = id;
    title = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
    frames = wn->getUserFrames();
    tableName = wn->getUserName().empty() ? juce::String ("User") : juce::String (wn->getUserName());
    const int table = n->node->pi (4);
    const int nBuiltin = (int) sg::builtinWaveBanks().size();
    if (frames.empty() || table < nBuiltin)
    {
        // start with the table that is currently playing
        frames = sg::wt::fromBuiltin (juce::jlimit (0, nBuiltin - 1, table));
        tableName = juce::String (sg::builtinWaveBankNames()[(size_t) juce::jlimit (0, nBuiltin - 1, table)]) + " (edit)";
    }
    for (auto& f : frames) f.resize ((size_t) kFrame);
    const float pos = n->node->p (5);
    cur = juce::jlimit (0, (int) frames.size() - 1, (int) std::round (pos * (float) ((int) frames.size() - 1)));
    listScroll = std::max (0, cur - 4);
    {   // v42: insert / morph / scan controls next to the warp
        std::vector<int> ps;
        for (auto* nm : { "Ratio", "Start Phase", "Fade", "Scan", "Scan Time" })
            for (int i = 0; i < n->node->numParams(); ++i) if (n->node->spec.params[(size_t) i].name == nm) { ps.push_back (i); break; }
        insertParams->setNode (id, { ParamPanel::Group { "Insert, morph & scan", ps, juce::Colour (0xff5ee8d2) } }, "wavetable");
    }
    refreshHarmonics();
    resized();
    repaint();
    return true;
}

void WavetableEditor::beginEdit (const juce::String& what) { proc.pushUndo ("wavetable " + what); }

void WavetableEditor::commit (bool now)
{
    if (! now) { dirty = true; dirtyTicks = 0; return; }
    dirty = false;
    if (frames.empty()) return;
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId))
        if (auto* wn = dynamic_cast<sg::WavetableNode*> (n->node.get()))
        {
            wn->setUserTable (frames, tableName.toStdString());
            n->node->setParam (4, (float) sg::builtinWaveBanks().size());   // "User" table
        }
}

void WavetableEditor::syncWarpFromNode()
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (n == nullptr) return;
    if (warpBox.getSelectedId() != n->node->pi (6) + 1 && ! warpBox.isPopupActive()) warpBox.setSelectedId (n->node->pi (6) + 1, juce::dontSendNotification);
    if (! warpDragging && std::abs (warpAmt.getValue() - n->node->p (7)) > 1.0e-4) warpAmt.setValue (n->node->p (7), juce::dontSendNotification);
}

void WavetableEditor::setWarpView (bool on)
{
    warpView = on;
    warpBtn.setToggleState (on, juce::dontSendNotification);
    warpBox.setVisible (on); warpAmt.setVisible (on); remapEd.setVisible (on);
    if (insertParams) insertParams->setVisible (on);
    if (on)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            if (auto* wn = dynamic_cast<sg::WavetableNode*> (n->node.get())) { remapEd.setCurve (wn->getCurve (0)); remapTab.bake (wn->getCurve (0)); }
    }
    syncWarpFromNode();
    resized();
    repaint();
}

void WavetableEditor::drawWarp (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (r, 6.0f);
    g.setColour (col::outline); g.drawRoundedRectangle (r, 6.0f, 1.0f);
    if (frames.empty() || warpPreview.isEmpty()) return;
    int mode = 0; float amt = 0;
    {
        const juce::ScopedTryLock sl (proc.patchLock);
        if (sl.isLocked()) if (auto* n = proc.patch.find (nodeId)) { mode = n->node->pi (6); amt = n->node->p (7); }
    }
    const auto& fr = frames[(size_t) juce::jlimit (0, (int) frames.size() - 1, cur)];
    const int N = (int) fr.size();
    auto read = [&fr, N] (float ph) { const float x = ph * (float) N; const int i = juce::jlimit (0, N - 1, (int) x); const float f = x - (float) i; return fr[(size_t) i] + (fr[(size_t) ((i + 1) % N)] - fr[(size_t) i]) * f; };
    auto a = warpedPlot();
    g.setColour (col::textDim); g.setFont (uiFont (10.5f, true));
    g.drawText ("WARPED FRAME (draw on it)  -  " + juce::String (sg::wtwarp::names()[(size_t) juce::jlimit (0, (int) sg::wtwarp::names().size() - 1, mode)]) + "  " + juce::String (juce::roundToInt (amt * 100)) + "%",
                warpPreview.reduced (8.0f, 2.0f).removeFromTop (14.0f), juce::Justification::centredLeft);
    juce::Path orig, warped;
    const int W = (int) a.getWidth();
    for (int x = 0; x <= W; ++x)
    {
        const float ph = juce::jmin (0.99999f, (float) x / (float) W);
        float gain = 1.0f;
        const float wp = sg::wtwarp::phase (mode, ph, amt, &remapTab, gain);
        const float yo = a.getCentreY() - read (ph) * a.getHeight() * 0.45f;
        const float yw = a.getCentreY() - read (wp) * gain * a.getHeight() * 0.45f;
        if (x == 0) { orig.startNewSubPath (a.getX(), yo); warped.startNewSubPath (a.getX(), yw); }
        else { orig.lineTo (a.getX() + (float) x, yo); warped.lineTo (a.getX() + (float) x, yw); }
    }
    g.setColour (juce::Colours::white.withAlpha (0.18f)); g.strokePath (orig, juce::PathStrokeType (1.0f));
    const auto c = categoryColour (sg::Category::Spectral);
    g.setColour (c.withAlpha (0.35f)); g.strokePath (warped, juce::PathStrokeType (4.0f));
    g.setColour (c.brighter (0.3f)); g.strokePath (warped, juce::PathStrokeType (1.6f));
}

void WavetableEditor::drawOnWarped (juce::Point<float> p, bool begin)
{
    if (frames.empty()) return;
    int mode = 0; float amt = 0;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) { mode = n->node->pi (6); amt = n->node->p (7); }
    }
    auto& fr = frames[(size_t) cur];
    const auto a = warpedPlot();
    const int N = (int) fr.size();
    const auto q = begin ? p : prevPos;
    const float x0 = juce::jlimit (a.getX(), a.getRight(), juce::jmin (q.x, p.x)), x1 = juce::jlimit (a.getX(), a.getRight(), juce::jmax (q.x, p.x));
    const float yA = q.x <= p.x ? q.y : p.y, yB = q.x <= p.x ? p.y : q.y;
    // fine steps so every source sample under the stroke is written, even where the warp stretches
    const int steps = juce::jmax (1, (int) ((x1 - x0) * 8.0f));
    for (int k = 0; k <= steps; ++k)
    {
        const float t = (float) k / (float) steps, x = x0 + (x1 - x0) * t;
        const float y = yA + (yB - yA) * t;
        const float ph = juce::jlimit (0.0f, 0.99999f, (x - a.getX()) / a.getWidth());
        float gain = 1.0f;
        const float wp = sg::wtwarp::phase (mode, ph, amt, &remapTab, gain);
        const float want = (a.getCentreY() - y) / (a.getHeight() * 0.45f);
        const float v = std::abs (gain) > 0.05f ? want / gain : want;
        fr[(size_t) juce::jlimit (0, N - 1, (int) std::lround (wp * (float) N) % N)] = juce::jlimit (-1.0f, 1.0f, v);
    }
    prevPos = p;
    commit (false);
    repaint();
}

void WavetableEditor::timerCallback()
{
    if (warpView && isShowing()) { syncWarpFromNode(); repaint (warpPreview.expanded (2.0f).toNearestInt()); }
    if (dirty && ++dirtyTicks >= 2 && drag == Drag::None) commit (true);
    if (dirty && drag != Drag::None && ++dirtyTicks >= 4) commit (true);   // live audition while drawing
}

void WavetableEditor::selectFrame (int f, bool setPosition)
{
    if (frames.empty()) return;
    cur = juce::jlimit (0, (int) frames.size() - 1, f);
    const int rows = std::max (1, (int) (listArea.getHeight() / frameRowH()));
    if (cur < listScroll) listScroll = cur;
    if (cur >= listScroll + rows) listScroll = cur - rows + 1;
    refreshHarmonics();
    if (setPosition)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) n->node->setParam (5, frames.size() > 1 ? (float) cur / (float) (frames.size() - 1) : 0.0f);
    }
    repaint();
}

void WavetableEditor::refreshHarmonics()
{
    if (frames.empty()) return;
    sg::wt::analyzeFrame (frames[(size_t) cur], mags, phases, kHarm);
}

void WavetableEditor::applyHarmonics()
{
    if (frames.empty()) return;
    auto f = sg::wt::synthFrame (mags, phases, kHarm);
    float pk = 0; for (float v : f) pk = std::max (pk, std::abs (v));
    float oldPk = 0; for (float v : frames[(size_t) cur]) oldPk = std::max (oldPk, std::abs (v));
    if (pk > 1.0e-6f) for (auto& v : f) v *= std::max (0.25f, oldPk) / pk;
    frames[(size_t) cur] = f;
}

//------------------------------------------------------------------------------
void WavetableEditor::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (44).reduced (8, 8);
    top.removeFromLeft (170);
    closeBtn.setBounds (top.removeFromRight (62)); top.removeFromRight (8);
    modulePresetsButton.setBounds (top.removeFromRight (120)); top.removeFromRight (8);
    auditionButton.setBounds (top.removeFromRight (80)); top.removeFromRight (8);
    exportBtn.setBounds (top.removeFromRight (86)); top.removeFromRight (10);
    importBtn.setBounds (top.removeFromRight (104)); top.removeFromRight (4);
    if (top.getWidth() < 514) top = r.removeFromTop(34).reduced(8,2);
    countBox.setBounds (top.removeFromRight (100)); top.removeFromRight (4);
    modeBox.setBounds (top.removeFromRight (230)); top.removeFromRight (10);
    bankBox.setBounds (top.removeFromLeft (170));
    auto tools = r.removeFromTop (32).reduced (8, 2);
    frameBtn.setBounds (tools.removeFromLeft (110)); tools.removeFromLeft (16);
    drawBtn.setBounds (tools.removeFromLeft (54)); lineBtn.setBounds (tools.removeFromLeft (50)); smoothBtn.setBounds (tools.removeFromLeft (64));
    tools.removeFromLeft (6); gridBox.setBounds (tools.removeFromLeft (90)); tools.removeFromLeft (16);
    genBtn.setBounds (tools.removeFromLeft (84)); tools.removeFromLeft (4);
    procBtn.setBounds (tools.removeFromLeft (78)); tools.removeFromLeft (4);
    morphBtn.setBounds (tools.removeFromLeft (70)); tools.removeFromLeft (4);
    formulaBtn.setBounds (tools.removeFromLeft (76));
    phaseBtn.setBounds (tools.removeFromRight (60)); magBtn.setBounds (tools.removeFromRight (84));
    tools.removeFromRight (10); warpBtn.setBounds (tools.removeFromRight (64));

    auto body = r.reduced (8, 6).toFloat();
    listArea = body.removeFromLeft (120.0f);
    body.removeFromLeft (8.0f);
    harmArea = body.removeFromBottom (std::max (110.0f, body.getHeight() * 0.24f));
    body.removeFromBottom (8.0f);
    fallArea = body.removeFromLeft (body.getWidth() * 0.46f);
    body.removeFromLeft (8.0f);
    waveArea = body;
    if (warpView)
    {
        // warp panel in place of the harmonics: mode + amount | Remap curve | preview
        auto w = harmArea.reduced (6.0f);
        auto ctl = w.removeFromLeft (190.0f);
        warpBox.setBounds (ctl.removeFromTop (26.0f).toNearestInt());
        ctl.removeFromTop (6.0f);
        warpAmt.setBounds (ctl.removeFromTop (24.0f).toNearestInt());
        w.removeFromLeft (8.0f);
        if (insertParams) insertParams->setBounds (w.removeFromLeft (std::min (330.0f, w.getWidth() * 0.4f)).toNearestInt());
        w.removeFromLeft (8.0f);
        remapEd.setBounds (w.removeFromLeft (w.getWidth() * 0.45f).toNearestInt());
        w.removeFromLeft (8.0f);
        warpPreview = w;
    }
    else warpPreview = {};
}

void WavetableEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::panel);
    g.setColour (col::text); g.setFont (uiFont (15.0f, true));
    g.drawText (title, 12, 4, 160, 22, juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (11.0f));
    g.drawText (tableName + "  -  " + juce::String ((int) frames.size()) + " frames", 12, 22, 160, 16, juce::Justification::centredLeft, true);
    const auto clip = g.getClipBounds();
    if (clip.intersects (listArea.getSmallestIntegerContainer())) drawFrameList (g, listArea);
    if (clip.intersects (fallArea.getSmallestIntegerContainer())) drawWaterfall (g, fallArea);
    if (clip.intersects (waveArea.getSmallestIntegerContainer())) drawWave (g, waveArea);
    if (warpView && clip.intersects (harmArea.getSmallestIntegerContainer()))
    {
        g.setColour (juce::Colour (0xff141820)); g.fillRoundedRectangle (harmArea, 6.0f);
        g.setColour (col::textDim); g.setFont (uiFont (10.0f));
        g.drawText ("Warp Mode / Amount (same as the module knobs). Draw the Remap curve in the middle.",
                    harmArea.reduced (8.0f, 4.0f).withTrimmedTop (62.0f).withWidth (190.0f).toNearestInt(), juce::Justification::topLeft, true);
        drawWarp (g, warpPreview);
    }
    else if (! warpView && clip.intersects (harmArea.getSmallestIntegerContainer())) drawHarmonics (g, harmArea);
    if (status.isNotEmpty())
    {
        g.setColour (col::textDim); g.setFont (uiFont (11.0f));
        g.drawText (status, waveArea.withTop (waveArea.getBottom() - 18.0f).reduced (8.0f, 0.0f), juce::Justification::centredRight);
    }
}

void WavetableEditor::drawFrameList (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (col::bg); g.fillRoundedRectangle (r, 4.0f);
    juce::Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (r.toNearestInt());
    const int rows = (int) (r.getHeight() / frameRowH()) + 1;
    for (int k = 0; k < rows; ++k)
    {
        const int f = listScroll + k;
        if (f >= (int) frames.size()) break;
        auto row = juce::Rectangle<float> (r.getX() + 2.0f, r.getY() + (float) k * frameRowH() + 2.0f, r.getWidth() - 4.0f, frameRowH() - 3.0f);
        g.setColour (f == cur ? col::accent.withAlpha (0.25f) : col::panel2); g.fillRoundedRectangle (row, 3.0f);
        g.setColour (col::textDim); g.setFont (uiFont (9.5f));
        g.drawText (juce::String (f + 1), row.removeFromLeft (22.0f), juce::Justification::centred);
        juce::Path p;
        const auto& fr = frames[(size_t) f];
        for (int i = 0; i <= 64; ++i)
        {
            const float v = fr[(size_t) std::min (kFrame - 1, i * kFrame / 64)];
            const float x = row.getX() + row.getWidth() * (float) i / 64.0f, y = row.getCentreY() - v * row.getHeight() * 0.42f;
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        g.setColour (f == cur ? col::accent : col::text.withAlpha (0.6f)); g.strokePath (p, juce::PathStrokeType (1.0f));
    }
}

void WavetableEditor::drawWaterfall (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (col::bg); g.fillRoundedRectangle (r, 4.0f);
    if (frames.empty()) return;
    const int N = (int) frames.size();
    const int stride = std::max (1, N / 48);
    const float depthX = r.getWidth() * 0.28f, depthY = r.getHeight() * 0.42f;
    const float w = r.getWidth() - depthX - 20.0f, h = (r.getHeight() - depthY) * 0.42f;
    const float x0 = r.getX() + 10.0f, y0 = r.getBottom() - h - 14.0f;
    auto framePath = [&] (int f)
    {
        const float t = N > 1 ? (float) f / (float) (N - 1) : 0.0f;
        const float ox = x0 + depthX * t, oy = y0 - depthY * t;
        juce::Path p;
        const auto& fr = frames[(size_t) f];
        for (int i = 0; i <= 200; ++i)
        {
            const float v = fr[(size_t) std::min (kFrame - 1, i * kFrame / 200)];
            const float x = ox + w * (float) i / 200.0f, y = oy - v * h;
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        return p;
    };
    for (int f = N - 1; f >= 0; f -= stride)
    {
        const float t = N > 1 ? (float) f / (float) (N - 1) : 0.0f;
        g.setColour (col::accent.withAlpha (0.12f + 0.3f * (1.0f - t)).interpolatedWith (juce::Colour (0xff9c88ff), t * 0.6f));
        g.strokePath (framePath (f), juce::PathStrokeType (1.0f));
    }
    g.setColour (col::accent2);
    g.strokePath (framePath (cur), juce::PathStrokeType (2.2f));
    g.setColour (col::textDim); g.setFont (uiFont (10.5f));
    g.drawText ("frame " + juce::String (cur + 1) + " / " + juce::String (N) + "   (wheel to scroll frames)", r.reduced (8.0f, 4.0f), juce::Justification::topLeft);
}

void WavetableEditor::drawWave (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (col::bg); g.fillRoundedRectangle (r, 4.0f);
    g.setColour (col::outline); g.drawHorizontalLine ((int) r.getCentreY(), r.getX(), r.getRight());
    for (int k = 1; k < 4; ++k) { g.setColour (col::grid.brighter (0.1f)); g.drawVerticalLine ((int) (r.getX() + r.getWidth() * (float) k / 4.0f), r.getY(), r.getBottom()); }
    if (gridDiv > 0)
        for (int k = 1; k < gridDiv; ++k) { g.setColour (col::grid.brighter (0.03f)); g.drawVerticalLine ((int) (r.getX() + r.getWidth() * (float) k / (float) gridDiv), r.getY(), r.getBottom()); }
    if (frames.empty()) return;
    const auto& fr = frames[(size_t) cur];
    juce::Path p, fill;
    const int W = std::max (2, (int) r.getWidth());
    for (int i = 0; i <= W; ++i)
    {
        const float v = fr[(size_t) std::min (kFrame - 1, i * kFrame / W)];
        const float x = r.getX() + (float) i, y = r.getCentreY() - v * r.getHeight() * 0.45f;
        if (i == 0) { p.startNewSubPath (x, y); fill.startNewSubPath (x, r.getCentreY()); }
        p.lineTo (x, y); fill.lineTo (x, y);
    }
    fill.lineTo (r.getRight(), r.getCentreY()); fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (col::accent.withAlpha (0.28f), r.getX(), r.getY(), col::accent.withAlpha (0.02f), r.getX(), r.getCentreY(), false));
    g.fillPath (fill);
    g.setColour (col::accent); g.strokePath (p, juce::PathStrokeType (1.8f));
    if (drag == Drag::Wave && tool == Tool::Line)
    {
        g.setColour (col::accent2); g.drawLine ({ downPos, prevPos }, 1.2f);
    }
    g.setColour (col::textDim); g.setFont (uiFont (10.5f));
    g.drawText (tool == Tool::Draw ? "Draw: drag to paint the waveform  |  Ctrl+wheel: text size" : tool == Tool::Line ? "Line: drag a straight segment" : "Smooth: brush to soften",
                r.reduced (8.0f, 4.0f), juce::Justification::topLeft);
}

void WavetableEditor::drawHarmonics (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (col::bg); g.fillRoundedRectangle (r, 4.0f);
    if (mags.size() < (size_t) kHarmShown + 1) return;
    const float bw = r.getWidth() / (float) kHarmShown;
    for (int h = 1; h <= kHarmShown; ++h)
    {
        auto bar = juce::Rectangle<float> (r.getX() + (float) (h - 1) * bw + 1.0f, r.getY() + 14.0f, bw - 2.0f, r.getHeight() - 18.0f);
        g.setColour (col::panel2); g.fillRect (bar);
        if (showPhase)
        {
            const float ph = phases[(size_t) h] - std::floor (phases[(size_t) h]);
            g.setColour (juce::Colour (0xff9c88ff).withAlpha (0.4f + 0.6f * std::sqrt (mags[(size_t) h])));
            g.fillRect (bar.withTop (bar.getBottom() - bar.getHeight() * ph));
        }
        else
        {
            // dB-ish display so quiet harmonics are visible
            const float m = mags[(size_t) h];
            const float d = m > 1.0e-5f ? juce::jlimit (0.0f, 1.0f, 1.0f + std::log10 (m) / 3.0f) : 0.0f;
            g.setColour ((h % 2 ? col::accent : col::accent2).withAlpha (0.85f));
            g.fillRect (bar.withTop (bar.getBottom() - bar.getHeight() * d));
        }
    }
    g.setColour (col::textDim); g.setFont (uiFont (10.5f));
    g.drawText (showPhase ? "Harmonic phases (drag to edit)" : "Harmonics 1-64 (drag to draw, right-drag to erase; 60 dB scale)", r.reduced (6.0f, 1.0f).withHeight (13.0f), juce::Justification::topLeft);
}

//------------------------------------------------------------------------------
int WavetableEditor::frameAt (juce::Point<float> p) const
{
    if (! listArea.contains (p)) return -1;
    const int f = listScroll + (int) ((p.y - listArea.getY()) / frameRowH());
    return f < (int) frames.size() ? f : -1;
}

void WavetableEditor::drawAt (juce::Point<float> p, bool begin)
{
    auto& fr = frames[(size_t) cur];
    const auto r = waveArea;
    auto idxOf = [&] (float x) { return juce::jlimit (0, kFrame - 1, (int) ((x - r.getX()) / r.getWidth() * kFrame)); };
    auto valOf = [&] (float y) { return juce::jlimit (-1.0f, 1.0f, (r.getCentreY() - y) / (r.getHeight() * 0.45f)); };
    if (tool == Tool::Line)
    {
        fr = backup;
        int a = idxOf (downPos.x), b = idxOf (p.x);
        float va = valOf (downPos.y), vb = valOf (p.y);
        if (a > b) { std::swap (a, b); std::swap (va, vb); }
        for (int i = a; i <= b; ++i) fr[(size_t) i] = b > a ? va + (vb - va) * (float) (i - a) / (float) (b - a) : vb;
    }
    else if (tool == Tool::Smooth)
    {
        const int c = idxOf (p.x), rad = kFrame / 40;
        std::vector<float> src = fr;
        for (int i = c - rad; i <= c + rad; ++i)
        {
            const int k = (i + kFrame) % kFrame;
            float s = 0; for (int j = -12; j <= 12; ++j) s += src[(size_t) ((k + j + kFrame) % kFrame)];
            const float wgt = 1.0f - std::abs ((float) (i - c)) / (float) rad;
            fr[(size_t) k] += (s / 25.0f - fr[(size_t) k]) * wgt * 0.6f;
        }
    }
    else
    {
        const auto q = begin ? p : prevPos;
        int a = idxOf (q.x), b = idxOf (p.x);
        float va = valOf (q.y), vb = valOf (p.y);
        if (gridDiv > 0)
        {
            // stepped drawing: fill whole grid cells
            const int cell = kFrame / gridDiv;
            const int ca = (a / cell) * cell, cb = (b / cell) * cell;
            for (int c = std::min (ca, cb); c <= std::max (ca, cb); c += cell)
                for (int i = c; i < std::min (kFrame, c + cell); ++i) fr[(size_t) i] = vb;
        }
        else
        {
            if (a > b) { std::swap (a, b); std::swap (va, vb); }
            for (int i = a; i <= b; ++i) fr[(size_t) i] = b > a ? va + (vb - va) * (float) (i - a) / (float) (b - a) : vb;
        }
    }
    prevPos = p;
    refreshHarmonics();
    commit (false);
    repaint();
}

void WavetableEditor::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    downPos = prevPos = e.position;
    if (frames.empty()) return;
    if (const int f = frameAt (e.position); f >= 0)
    {
        selectFrame (f, true);
        if (e.mods.isPopupMenu()) showFrameMenu();
        drag = Drag::List;
        return;
    }
    if (waveArea.contains (e.position))
    {
        beginEdit ("draw");
        backup = frames[(size_t) cur];
        drag = Drag::Wave;
        drawAt (e.position, true);
        return;
    }
    if (warpView && warpedPlot().contains (e.position))
    {
        beginEdit ("draw warped");
        backup = frames[(size_t) cur];
        drag = Drag::Warped;
        drawOnWarped (e.position, true);
        return;
    }
    if (harmArea.contains (e.position) && ! warpView) { beginEdit ("harmonics"); drag = Drag::Harm; mouseDrag (e); return; }
    if (fallArea.contains (e.position))
    {
        // click in the 3D view picks the nearest frame by depth
        const float t = juce::jlimit (0.0f, 1.0f, (fallArea.getBottom() - 14.0f - e.position.y) / (fallArea.getHeight() * 0.6f));
        selectFrame ((int) std::round (t * (float) ((int) frames.size() - 1)), true);
    }
}

void WavetableEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (drag == Drag::Wave) { drawAt (e.position, false); return; }
    if (drag == Drag::Warped) { drawOnWarped (e.position, false); return; }
    if (drag == Drag::List)
    {
        const int f = frameAt (e.position);
        if (f >= 0 && f != cur) selectFrame (f, true);
        return;
    }
    if (drag == Drag::Harm)
    {
        const auto r = harmArea;
        const float bw = r.getWidth() / (float) kHarmShown;
        const auto a = e.position, b = prevPos;
        const int h0 = juce::jlimit (1, kHarmShown, 1 + (int) ((std::min (a.x, b.x) - r.getX()) / bw));
        const int h1 = juce::jlimit (1, kHarmShown, 1 + (int) ((std::max (a.x, b.x) - r.getX()) / bw));
        const float v = juce::jlimit (0.0f, 1.0f, (r.getBottom() - 4.0f - e.position.y) / (r.getHeight() - 18.0f));
        for (int h = h0; h <= h1; ++h)
        {
            if (showPhase) phases[(size_t) h] = v;
            else mags[(size_t) h] = e.mods.isPopupMenu() ? 0.0f : (v <= 0.001f ? 0.0f : std::pow (10.0f, (v - 1.0f) * 3.0f));
        }
        prevPos = e.position;
        applyHarmonics();
        commit (false);
        repaint();
    }
}

void WavetableEditor::mouseUp (const juce::MouseEvent&)
{
    if (drag == Drag::Wave || drag == Drag::Harm || drag == Drag::Warped) commit (true);
    drag = Drag::None;
    repaint();
}

void WavetableEditor::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (waveArea.contains (e.position) || (harmArea.contains (e.position) && ! warpView) || (warpView && warpedPlot().contains (e.position))
                    ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::NormalCursor);
}

void WavetableEditor::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    if (listArea.contains (e.position))
    {
        const int rows = std::max (1, (int) (listArea.getHeight() / frameRowH()));
        listScroll = juce::jlimit (0, std::max (0, (int) frames.size() - rows), listScroll - (int) std::round (d.deltaY * 10.0f));
        repaint();
        return;
    }
    const int step = d.deltaY > 0 ? 1 : -1;
    selectFrame (cur + step, true);
}

bool WavetableEditor::keyPressed (const juce::KeyPress& k)
{
    if (k.isKeyCode (juce::KeyPress::upKey) || k.isKeyCode (juce::KeyPress::leftKey)) { selectFrame (cur - 1, true); return true; }
    if (k.isKeyCode (juce::KeyPress::downKey) || k.isKeyCode (juce::KeyPress::rightKey)) { selectFrame (cur + 1, true); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey)) { commit (true); if (onClose) onClose(); return true; }
    if (k.getModifiers().isCommandDown() && k.getKeyCode() == 'D')
    {
        if (frames.size() < 256) { beginEdit ("duplicate"); frames.insert (frames.begin() + cur + 1, frames[(size_t) cur]); selectFrame (cur + 1, true); commit (true); }
        return true;
    }
    if (k.isKeyCode (juce::KeyPress::deleteKey) && frames.size() > 1)
    {
        beginEdit ("delete frame"); frames.erase (frames.begin() + cur); selectFrame (cur, true); commit (true); return true;
    }
    return false;
}

//------------------------------------------------------------------------------
void WavetableEditor::showFrameMenu()
{
    juce::PopupMenu m;
    m.addSectionHeader ("Frame " + juce::String (cur + 1));
    m.addItem (1, "Duplicate (Ctrl+D)", frames.size() < 256);
    m.addItem (2, "Insert blank (sine) after", frames.size() < 256);
    m.addItem (3, "Delete (Del)", frames.size() > 1);
    m.addItem (4, "Move up", cur > 0);
    m.addItem (5, "Move down", cur + 1 < (int) frames.size());
    m.addSeparator();
    m.addItem (6, "Copy frame to all frames");
    m.addItem (7, "Keep only this frame");
    m.addItem (8, "Interpolate to the next keyframe (fill between)", cur + 1 < (int) frames.size());
    m.addItem (9, "Reverse frame order", frames.size() > 1);
    m.addItem (10, "Resample table to 64 frames (spectral)", frames.size() > 1);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (frameBtn), [safe = juce::Component::SafePointer<WavetableEditor> (this)] (int r)
    {
        if (! safe || r <= 0) return;
        auto& fr = safe->frames; int& c = safe->cur;
        safe->beginEdit ("frames");
        std::vector<float> sine ((size_t) kFrame); for (int i = 0; i < kFrame; ++i) sine[(size_t) i] = std::sin (kTwoPi * (float) i / kFrame);
        switch (r)
        {
            case 1: fr.insert (fr.begin() + c + 1, fr[(size_t) c]); ++c; break;
            case 2: fr.insert (fr.begin() + c + 1, sine); ++c; break;
            case 3: fr.erase (fr.begin() + c); c = std::min (c, (int) fr.size() - 1); break;
            case 4: std::swap (fr[(size_t) c], fr[(size_t) c - 1]); --c; break;
            case 5: std::swap (fr[(size_t) c], fr[(size_t) c + 1]); ++c; break;
            case 6: for (auto& f : fr) f = fr[(size_t) c]; break;
            case 7: { auto keep = fr[(size_t) c]; fr = { keep }; c = 0; break; }
            case 8:
            {
                // morph from this frame to the last frame, overwriting everything between
                const auto a = fr[(size_t) c], b = fr.back();
                const int n = (int) fr.size() - c;
                auto m2 = sg::wt::morph (a, b, n, true);
                for (int i = 0; i < n; ++i) fr[(size_t) (c + i)] = m2[(size_t) i];
                break;
            }
            case 9: std::reverse (fr.begin(), fr.end()); c = (int) fr.size() - 1 - c; break;
            case 10:
            {
                sg::wt::Frames out;
                const int n = (int) fr.size();
                for (int k = 0; k < 64; ++k)
                {
                    const float pos = (float) k / 63.0f * (float) (n - 1);
                    const int a = (int) pos, b = std::min (n - 1, a + 1);
                    auto mm = sg::wt::morph (fr[(size_t) a], fr[(size_t) b], 3, true);
                    out.push_back (pos - (float) a < 0.33f ? fr[(size_t) a] : (pos - (float) a < 0.66f ? mm[1] : fr[(size_t) b]));
                }
                fr = out; c = std::min (c, 63);
                break;
            }
            default: break;
        }
        safe->selectFrame (c, true);
        safe->commit (true);
    });
}

void WavetableEditor::showGenerateMenu()
{
    juce::PopupMenu m;
    const char* names[] = { "Basic shapes (sine > tri > saw > square)", "PWM sweep", "Saw harmonic sweep (filter)", "Hard sync sweep",
                            "Formant sweep (A > I)", "Odd harmonics build", "Evolving random spectra", "Phase-distortion resonance",
                            "FM index sweep", "Drawbar organ", "Digital steps (bit reduce)" };
    for (int i = 0; i < 11; ++i) m.addItem (i + 1, names[i]);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (genBtn), [safe = juce::Component::SafePointer<WavetableEditor> (this)] (int r)
    {
        if (! safe || r <= 0) return;
        safe->beginEdit ("generate");
        safe->frames = generate (r, safe->countBox.getSelectedId() > 0 ? safe->countBox.getSelectedId() : 64);
        safe->tableName = "Generated";
        safe->selectFrame (0, true);
        safe->commit (true);
    });
}

void WavetableEditor::showProcessMenu()
{
    juce::PopupMenu m;
    m.addSectionHeader ("Current frame");
    m.addItem (1, "Normalize"); m.addItem (2, "Remove DC"); m.addItem (3, "Invert"); m.addItem (4, "Reverse");
    m.addItem (5, "Smooth"); m.addItem (6, "Phase align (fundamental at 0)"); m.addItem (7, "Make symmetric (odd harmonics only)");
    m.addItem (8, "Low-pass (keep 16 harmonics)"); m.addItem (9, "Clear to sine");
    m.addSectionHeader ("Whole table");
    m.addItem (11, "Normalize all (per frame)"); m.addItem (12, "Normalize all (global)"); m.addItem (13, "Remove DC (all)");
    m.addItem (14, "Phase align all (no phase cancellation when morphing)"); m.addItem (15, "Reverse every frame");
    m.addItem (16, "Fade to sine at the end"); m.addItem (17, "Spectral smooth across frames");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (procBtn), [safe = juce::Component::SafePointer<WavetableEditor> (this)] (int r)
    {
        if (! safe || r <= 0 || safe->frames.empty()) return;
        safe->beginEdit ("process");
        auto& fr = safe->frames;
        auto one = [&] (std::vector<float>& f, int op)
        {
            switch (op)
            {
                case 1: sg::wt::normalize (f); break;
                case 2: sg::wt::removeDC (f); break;
                case 3: for (auto& v : f) v = -v; break;
                case 4: std::reverse (f.begin(), f.end()); break;
                case 5: { auto s = f; for (int i = 0; i < kFrame; ++i) { float a = 0; for (int j = -16; j <= 16; ++j) a += s[(size_t) ((i + j + kFrame) % kFrame)]; f[(size_t) i] = a / 33.0f; } break; }
                case 6: sg::wt::phaseAlign (f); break;
                case 7: filterHarmonics (f, [] (int h) { return h % 2 == 1; }); break;
                case 8: filterHarmonics (f, [] (int h) { return h <= 16; }); break;
                case 9: for (int i = 0; i < kFrame; ++i) f[(size_t) i] = std::sin (kTwoPi * (float) i / kFrame); break;
                default: break;
            }
        };
        if (r < 10) one (fr[(size_t) safe->cur], r);
        else switch (r)
        {
            case 11: for (auto& f : fr) sg::wt::normalize (f); break;
            case 12: { float pk = 0; for (auto& f : fr) for (float v : f) pk = std::max (pk, std::abs (v)); if (pk > 0) for (auto& f : fr) for (auto& v : f) v /= pk; break; }
            case 13: for (auto& f : fr) sg::wt::removeDC (f); break;
            case 14: for (auto& f : fr) sg::wt::phaseAlign (f); break;
            case 15: for (auto& f : fr) std::reverse (f.begin(), f.end()); break;
            case 16: { const int n = (int) fr.size(); std::vector<float> sine ((size_t) kFrame); for (int i = 0; i < kFrame; ++i) sine[(size_t) i] = std::sin (kTwoPi * (float) i / kFrame);
                       for (int k = 0; k < n; ++k) { const float t = n > 1 ? (float) k / (float) (n - 1) : 0.0f; for (int i = 0; i < kFrame; ++i) fr[(size_t) k][(size_t) i] += (sine[(size_t) i] - fr[(size_t) k][(size_t) i]) * t * t; } break; }
            case 17:
            {
                const int n = (int) fr.size();
                std::vector<std::vector<float>> M ((size_t) n), P ((size_t) n);
                for (int k = 0; k < n; ++k) sg::wt::analyzeFrame (fr[(size_t) k], M[(size_t) k], P[(size_t) k], kHarm);
                for (int k = 0; k < n; ++k)
                {
                    std::vector<float> mg ((size_t) kHarm + 1, 0.0f);
                    for (int h = 1; h <= kHarm; ++h)
                    {
                        float s = 0, wsum = 0;
                        for (int j = -2; j <= 2; ++j) { const int kk = juce::jlimit (0, n - 1, k + j); const float wt = 3.0f - (float) std::abs (j); s += M[(size_t) kk][(size_t) h] * wt; wsum += wt; }
                        mg[(size_t) h] = s / wsum;
                    }
                    fr[(size_t) k] = sg::wt::synthFrame (mg, P[(size_t) k], kHarm);
                }
                float pk = 0; for (auto& f : fr) for (float v : f) pk = std::max (pk, std::abs (v));
                if (pk > 0) for (auto& f : fr) for (auto& v : f) v /= pk;
                break;
            }
            default: break;
        }
        safe->refreshHarmonics();
        safe->commit (true);
        safe->repaint();
    });
}

void WavetableEditor::showMorphMenu()
{
    juce::PopupMenu m;
    m.addSectionHeader ("Morph first frame > last frame");
    for (int n : { 16, 32, 64, 128, 256 })
    {
        m.addItem (n, "Spectral morph, " + juce::String (n) + " frames");
        m.addItem (1000 + n, "Crossfade morph, " + juce::String (n) + " frames");
    }
    m.addSeparator();
    m.addItem (2, "Morph current frame > sine (64)");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (morphBtn), [safe = juce::Component::SafePointer<WavetableEditor> (this)] (int r)
    {
        if (! safe || r <= 0 || safe->frames.empty()) return;
        safe->beginEdit ("morph");
        auto& fr = safe->frames;
        if (r == 2)
        {
            std::vector<float> sine ((size_t) kFrame); for (int i = 0; i < kFrame; ++i) sine[(size_t) i] = std::sin (kTwoPi * (float) i / kFrame);
            fr = sg::wt::morph (fr[(size_t) safe->cur], sine, 64, true);
        }
        else
        {
            const bool spectral = r < 1000;
            const int n = spectral ? r : r - 1000;
            fr = sg::wt::morph (fr.front(), fr.back(), n, spectral);
        }
        safe->selectFrame (0, true);
        safe->commit (true);
    });
}

void WavetableEditor::showFormula()
{
    auto* aw = new juce::AlertWindow ("Wavetable formula",
                                      "x = phase -1..1,  p = phase 0..1,  w = table position 0..1\n"
                                      "functions: sin cos tan abs min max sqrt exp log pow floor frac sign tanh saw sqr tri clip rand lerp",
                                      juce::MessageBoxIconType::NoIcon);
    aw->addTextEditor ("expr", "sin(pi*x*(1+w*7)) * (1-abs(x)*w*0.5)", "y =");
    aw->addComboBox ("target", { "Whole table (uses w)", "Current frame only" });
    aw->addComboBox ("frames", { "64 frames", "32 frames", "128 frames", "256 frames", "Keep frame count" });
    aw->addButton ("Apply", 1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<WavetableEditor> safe (this);
    aw->enterModalState (true, juce::ModalCallbackFunction::create ([safe, aw] (int res)
    {
        if (! safe || res != 1) return;
        const auto expr = aw->getTextEditorContents ("expr");
        const bool whole = aw->getComboBoxComponent ("target")->getSelectedItemIndex() == 0;
        const int fsel = aw->getComboBoxComponent ("frames")->getSelectedItemIndex();
        const int counts[] = { 64, 32, 128, 256, -1 };
        safe->beginEdit ("formula");
        juce::String err;
        if (whole)
        {
            sg::wt::Frames fr ((size_t) (counts[fsel] > 0 ? counts[fsel] : std::max (1, (int) safe->frames.size())));
            if (! applyFormula (expr, fr, err)) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Formula", err); return; }
            safe->frames = fr; safe->tableName = "Formula";
            safe->selectFrame (0, true);
        }
        else
        {
            sg::wt::Frames one (1);
            if (! applyFormula (expr.replace ("w", juce::String ((float) safe->cur / std::max (1.0f, (float) safe->frames.size() - 1.0f))), one, err))
            { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Formula", err); return; }
            safe->frames[(size_t) safe->cur] = one[0];
            safe->refreshHarmonics();
        }
        safe->commit (true);
        safe->repaint();
    }), true);
}

void WavetableEditor::importAudio()
{
    chooser = std::make_unique<juce::FileChooser> ("Import audio as wavetable", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (! f.existsAsFile()) return;
        auto a = loadAudioFile (f, 30.0);
        if (! a.ok) { status = "Could not read " + f.getFileName(); repaint(); return; }
        std::vector<float> mono (a.l.size());
        for (size_t i = 0; i < mono.size(); ++i) mono[i] = a.r.empty() ? a.l[i] : 0.5f * (a.l[i] + a.r[i]);
        const auto mode = (sg::wt::Import) juce::jlimit (0, 3, modeBox.getSelectedId() - 1);
        beginEdit ("import");
        const juce::int64 t0 = juce::Time::getMillisecondCounter();
        auto fr = sg::wt::fromAudio (mono, a.sampleRate, mode, countBox.getSelectedId() > 0 ? countBox.getSelectedId() : 64);
        if (fr.empty()) { status = "No usable audio found in " + f.getFileName(); repaint(); return; }
        frames = fr;
        tableName = f.getFileNameWithoutExtension();
        status = "Imported " + juce::String ((int) frames.size()) + " frames from " + f.getFileName() + " in " + juce::String ((int) (juce::Time::getMillisecondCounter() - t0)) + " ms";
        selectFrame (0, true);
        commit (true);
    });
}

void WavetableEditor::exportWav()
{
    chooser = std::make_unique<juce::FileChooser> ("Export wavetable (.wav, 2048 samples per frame)",
                                                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (juce::File::createLegalFileName (tableName) + ".wav"), "*.wav");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f == juce::File() || frames.empty()) return;
        f = f.withFileExtension ("wav");
        f.deleteFile();
        juce::AudioBuffer<float> buf (1, (int) frames.size() * kFrame);
        for (int k = 0; k < (int) frames.size(); ++k) buf.copyFrom (0, k * kFrame, frames[(size_t) k].data(), kFrame);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
        if (os == nullptr) return;
        const auto opts = juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (32)
                              .withMetadataValues ({ { "clm ", "<!>2048 00000000 wavetable (Open Grid)" } });   // WAV wavetable frame marker
        if (auto w = wav.createWriterFor (os, opts))
        {
            w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
            status = "Exported " + f.getFileName();
        }
        repaint();
    });
}

} // namespace sgui
