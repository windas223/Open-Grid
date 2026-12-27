// =============================================================================
//  Spectra Grid - Resonator editor (see ResonatorEditor.h)
// =============================================================================
#include <cstring>
#include "ResonatorEditor.h"
#include "UserPresetTrash.h"

namespace sgui
{
using namespace sg::reso;

namespace
{
constexpr float kDbRange = 60.0f;
inline float logX (juce::Rectangle<float> gr, float hz) { return gr.getX() + gr.getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f); }
}

//------------------------------------------------------------------------------
// modes view. Frequency: x = frequency (log, 20 Hz .. 20 kHz) of each mode at C4. Modes: one bar per mode (all of them,
// up to 512). Height = level (dB), brightness = how long it rings, live energy of the newest voice glows on top.
void drawResonatorModes (juce::Graphics& g, juce::Rectangle<float> r, const sg::ResonatorNode& n, int body, juce::Colour c, bool labels, bool bars)
{
    g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (r, 4.0f);
    auto gr = r.reduced (4.0f, 3.0f);
    if (labels) gr.removeFromTop (14.0f);
    juce::Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (r.toNearestInt());
    const auto mv = n.describe (body, 60.0f);
    if (mv.ratio.empty()) return;
    const int N = (int) mv.ratio.size();
    float gmax = 1.0e-9f; for (float x : mv.gain) gmax = std::max (gmax, x);
    auto yOf = [&] (float lin) { const float db = 20.0f * std::log10 (std::max (1.0e-9f, lin / gmax)); return gr.getBottom() - gr.getHeight() * juce::jlimit (0.0f, 1.0f, (db + kDbRange) / kDbRange); };
    float tmax = 0.01f; for (float t : mv.t60) tmax = std::max (tmax, t);
    const int liveN = n.liveCount (body);
    float lmax = 1.0e-9f; for (int k = 0; k < liveN && k < N; ++k) lmax = std::max (lmax, n.liveAmp (body, k));
    // grid
    g.setColour (juce::Colours::white.withAlpha (0.06f));
    for (int d = 1; d < 6; ++d) g.drawHorizontalLine ((int) (gr.getY() + gr.getHeight() * d / 6.0f), gr.getX(), gr.getRight());
    if (! bars) for (float f : { 100.0f, 1000.0f, 10000.0f }) g.drawVerticalLine ((int) logX (gr, f), gr.getY(), gr.getBottom());
    else for (int k = 64; k < N; k += 64) g.drawVerticalLine ((int) (gr.getX() + gr.getWidth() * k / (float) N), gr.getY(), gr.getBottom());
    const bool manual = mv.model == kNumModels - 1;
    int above = 0;
    for (int k = 0; k < N; ++k)
    {
        const float hz = mv.f0 * mv.ratio[(size_t) k];
        float x0, x1;
        if (bars) { x0 = gr.getX() + gr.getWidth() * k / (float) N; x1 = gr.getX() + gr.getWidth() * (k + 1) / (float) N; }
        else { if (hz > 20000.0f) { ++above; continue; } x0 = logX (gr, hz); x1 = x0 + 1.0f; }
        const float ring = juce::jlimit (0.15f, 1.0f, std::sqrt (mv.t60[(size_t) k] / tmax));
        const float y = yOf (mv.gain[(size_t) k]);
        const bool silent = hz > 22000.0f;                    // above the audio band at C4 (plays on lower notes)
        g.setColour (c.withAlpha ((silent ? 0.12f : 0.25f) + (silent ? 0.2f : 0.55f) * ring));
        if (bars) g.fillRect (juce::Rectangle<float> (x0, y, std::max (1.0f, x1 - x0 - (x1 - x0 > 3.0f ? 1.0f : 0.0f)), gr.getBottom() - y));
        else g.drawVerticalLine ((int) x0, y, gr.getBottom());
        // edited modes get a dot on top
        const float e = k < (int) mv.edit.size() ? mv.edit[(size_t) k] : 1.0f;
        if (! manual && std::abs (e - 1.0f) > 1.0e-3f) { g.setColour (juce::Colour (0xfffeca57)); g.fillEllipse (0.5f * (x0 + x1) - 2.0f, y - 5.0f, 4.0f, 4.0f); }
        if (k < liveN)
        {
            const float a = n.liveAmp (body, k);
            if (a > lmax * 1.0e-3f)
            {
                const float ly = gr.getBottom() - gr.getHeight() * juce::jlimit (0.0f, 1.0f, (20.0f * std::log10 (a / lmax) + 48.0f) / 48.0f);
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.fillRect (0.5f * (x0 + x1) - 1.0f, ly, 2.0f, gr.getBottom() - ly);
            }
        }
    }
    if (labels)
    {
        g.setColour (juce::Colours::white.withAlpha (0.45f)); g.setFont (uiFont (9.5f));
        if (! bars)
            for (auto [f, t] : { std::pair<float, const char*> { 100.0f, "100" }, { 1000.0f, "1k" }, { 10000.0f, "10k" } })
                g.drawText (t, juce::Rectangle<float> (logX (gr, f) + 2.0f, gr.getY(), 30.0f, 11.0f), juce::Justification::left);
        else
            for (int k = 64; k < N; k += 64)
                g.drawText (juce::String (k), juce::Rectangle<float> (gr.getX() + gr.getWidth() * k / (float) N + 2.0f, gr.getY(), 30.0f, 11.0f), juce::Justification::left);
        const int model = juce::jlimit (0, kNumModels - 1, mv.model);
        g.setColour (c.brighter (0.3f)); g.setFont (uiFont (10.5f, true));
        juce::String t = juce::String (body == 0 ? "A  " : "B  ") + modelNames()[model] + "  -  " + juce::String (N) + " modes";
        if (! bars && above > 0) t << "  (" << above << " above 20 kHz at C4 - see Modes view)";
        t << "  -  drag to edit levels, right-click for more";
        g.drawText (t, r.reduced (6.0f, 2.0f).withHeight (13.0f), juce::Justification::topRight);
    }
}

//------------------------------------------------------------------------------
ResonatorEditor::ResonatorEditor (SpectraGridProcessor& p) : proc (p)
{
    for (auto* b : { &closeBtn, &presetBtn, &freqBtn, &barsBtn, &bodyBSoloBtn }) addAndMakeVisible (*b);
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    presetBtn.onClick = [this] { showPresetMenu(); };
    presetBtn.setTooltip ("Resonator presets: factory bodies and your own (save / load / delete)");
    freqBtn.setClickingTogglesState (false); barsBtn.setClickingTogglesState (false);
    freqBtn.onClick = [this] { barsView = false; repaint(); };
    barsBtn.onClick = [this] { barsView = true; repaint(); };
    freqBtn.setTooltip ("Modes on a frequency axis (at C4)");
    barsBtn.setTooltip ("One bar per mode - every mode visible and editable");
    bodyBSoloBtn.setClickingTogglesState (true);
    bodyBSoloBtn.setTooltip ("Run Body B by itself. Click again to restore the previous mode.");
    bodyBSoloBtn.onClick = [this]
    {
        auto keep = node();
        if (auto* rn = dynamic_cast<sg::ResonatorNode*> (keep.get()))
        {
            const int current = rn->pi (kStructure);
            if (bodyBSoloBtn.getToggleState())
            {
                if (current != 4) structureBeforeSolo = current;
                proc.pushUndo ("resonator B solo");
                rn->setParam (kStructure, 4.0f);
            }
            else
            {
                proc.pushUndo ("resonator B solo");
                rn->setParam (kStructure, (float) structureBeforeSolo);
            }
            ++proc.patchVersion;
            resized(); repaint();
        }
    };
    for (int b = 0; b < 2; ++b)
    {
        addAndMakeVisible (maxBtn[b]); addAndMakeVisible (resetBtn[b]);
        maxBtn[b].onClick = [this, b] { setMaximized (maximized == b ? -1 : b); };
        maxBtn[b].setTooltip ("Show this body's modes over the whole editor (click again to go back)");
        resetBtn[b].onClick = [this, b]
        {
            if (auto* rn = reso()) { proc.pushUndo ("reset mode edits"); rn->resetModeEdits (b); ++proc.patchVersion; repaint(); }
        };
        resetBtn[b].setTooltip ("All modes back to the material's own levels");
    }
    for (auto [i, nm] : std::vector<std::pair<int, const char*>> { { 0, "Mallet" }, { 1, "Stiffness" }, { 2, "Vel Sens" }, { 3, "Noise" }, { 4, "Filter" },
                                                                    { 5, "Cutoff" }, { 6, "Q" }, { 7, "Attack" }, { 8, "Decay" }, { 9, "Sustain" },
                                                                    { 10, "Release" }, { 11, "Noise To" }, { 12, "Input" } })
        add (i, nm);
    const char* bodyNames[kBodyParams] = { "Model", "Partials", "Decay", "Damping", "Tone", "Hit", "Inharm", "Release", "Tune", "Fine", "High Cut", "Low Cut", "Level" };
    for (int b = 0; b < 2; ++b)
        for (int q = 0; q < kBodyParams; ++q) add ((b == 0 ? kA : kB) + q, bodyNames[q]);
    add (kStructure, "Mode"); add (kCoupling, "Coupling"); add (kMix, "Mix A/B"); add (kWidth, "Width"); add (kGain, "Gain");
    startTimerHz (30);
}

ResonatorEditor::~ResonatorEditor() = default;

std::shared_ptr<sg::Node> ResonatorEditor::node() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return n->node;
    return nullptr;
}
sg::ResonatorNode* ResonatorEditor::reso() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return dynamic_cast<sg::ResonatorNode*> (n->node.get());
    return nullptr;
}

ResonatorEditor::Control& ResonatorEditor::add (int param, const juce::String& shortName)
{
    auto c = std::make_unique<Control>();
    c->param = param; c->name = shortName;
    controls.push_back (std::move (c));
    return *controls.back();
}

bool ResonatorEditor::open (int id)
{
    nodeId = id;
    auto n = node();
    if (dynamic_cast<sg::ResonatorNode*> (n.get()) == nullptr) return false;
    const int structure = n->pi (kStructure);
    if (structure != 4) structureBeforeSolo = structure;
    bodyBSoloBtn.setToggleState (structure == 4, juce::dontSendNotification);
    for (auto& c : controls)
    {
        const auto& ps = n->spec.params[(size_t) c->param];
        c->slider.reset(); c->combo.reset();
        if (ps.isChoice())
        {
            c->combo = std::make_unique<juce::ComboBox>();
            for (int k = 0; k < (int) ps.choices.size(); ++k) c->combo->addItem (ps.choices[(size_t) k], k + 1);
            c->combo->setSelectedId ((int) std::lround (n->p (c->param)) + 1, juce::dontSendNotification);
            auto* cc = c.get();
            c->combo->onChange = [this, cc]
            {
                if (auto nn = node())
                {
                    proc.pushUndo ("resonator");
                    nn->setParam (cc->param, (float) (cc->combo->getSelectedId() - 1));
                    if (cc->param == kStructure) bodyBSoloBtn.setToggleState (cc->combo->getSelectedId() == 5, juce::dontSendNotification);
                    ++proc.patchVersion;
                    if (cc->param == kStructure) resized();
                    repaint();
                }
            };
            addAndMakeVisible (*c->combo);
        }
        else
        {
            c->slider = std::make_unique<juce::Slider> (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
            auto& s = *c->slider;
            s.setRange (0.0, 1.0, 0.0);
            s.setDoubleClickReturnValue (true, (double) ps.toNorm (ps.defV));
            s.setTextBoxStyle (juce::Slider::TextBoxBelow, true, 64, 14);
            s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            s.setColour (juce::Slider::rotarySliderFillColourId, col::accent);
            auto psCopy = ps;
            s.textFromValueFunction = [psCopy] (double v) { return formatParam (psCopy, psCopy.fromNorm ((float) v)); };
            s.setValue ((double) ps.toNorm (n->p (c->param)), juce::dontSendNotification);
            s.updateText();
            auto* cc = c.get();
            s.onDragStart = [this, cc] { cc->dragging = true; proc.pushUndo ("resonator"); };
            s.onDragEnd = [cc] { cc->dragging = false; };
            s.onValueChange = [this, cc]
            {
                if (auto nn = node())
                {
                    const auto& p2 = nn->spec.params[(size_t) cc->param];
                    nn->setParam (cc->param, p2.fromNorm ((float) cc->slider->getValue()));
                }
            };
            addAndMakeVisible (s);
        }
    }
    resized();
    repaint();
    return true;
}

void ResonatorEditor::layoutRow (std::vector<int> params, juce::Rectangle<int> area, int cellW)
{
    for (int p : params)
        for (auto& c : controls)
            if (c->param == p)
            {
                auto cell = area.removeFromLeft (cellW).reduced (2, 0);
                c->labelArea = cell.removeFromTop (14);
                if (c->combo) { c->combo->setBounds (cell.withSizeKeepingCentre (cell.getWidth(), 24)); c->combo->setVisible (true); }
                if (c->slider) { c->slider->setBounds (cell); c->slider->setVisible (true); }
            }
}

void ResonatorEditor::setControlsVisible (int group, bool visible)
{
    // group: 0 = exciter, 1 = body A, 2 = body B
    for (auto& c : controls)
    {
        const int g = c->param < kA ? 0 : c->param < kB ? 1 : c->param < kStructure ? 2 : 3;
        if (g != group) continue;
        if (c->slider) c->slider->setVisible (visible);
        if (c->combo) c->combo->setVisible (visible);
        if (! visible) c->labelArea = {};
    }
}

void ResonatorEditor::resized()
{
    auto r = getLocalBounds().reduced (12);
    topArea = r.removeFromTop (44);
    {
        auto t = topArea;
        closeBtn.setBounds (t.removeFromRight (80).reduced (0, 8));
        t.removeFromRight (8);
        modulePresetsButton.setBounds (t.removeFromRight (120).reduced (0, 8));
        t.removeFromRight (6);
        auditionButton.setBounds (t.removeFromRight (80).reduced (0, 8));
        if (t.getWidth() < 919) t = r.removeFromTop (46);
        else t.removeFromLeft (150);
        presetBtn.setBounds (t.removeFromLeft (96).reduced (2, 8));
        t.removeFromLeft (6);
        freqBtn.setBounds (t.removeFromLeft (82).reduced (2, 8));
        barsBtn.setBounds (t.removeFromLeft (70).reduced (2, 8));
        t.removeFromLeft (12);
        layoutRow ({ kStructure }, t.removeFromLeft (118), 118);
        t.removeFromLeft (5);
        bodyBSoloBtn.setBounds (t.removeFromLeft (68).reduced (2, 8));
        t.removeFromLeft (6);
        layoutRow ({ kCoupling, kMix, kWidth, kGain }, t.removeFromLeft (4 * 64), 64);
    }
    r.removeFromTop (6);
    auto n = node();
    const int structure = n != nullptr ? n->pi (kStructure) : 0;
    const bool bOn = structure != 0;
    const bool bOnly = structure == 4;
    if (bOnly && maximized == 0) maximized = 1;
    if (maximized == 1 && ! bOn) maximized = -1;
    auto layoutBody = [&] (int b, juce::Rectangle<int> area, bool showView)
    {
        auto a = area.reduced (6);
        auto head = a.removeFromTop (22);
        resetBtn[b].setBounds (head.removeFromRight (92).reduced (2, 1));
        maxBtn[b].setBounds (head.removeFromRight (56).reduced (2, 1));
        maxBtn[b].setButtonText (maximized == b ? "Back" : "Full");
        resetBtn[b].setVisible (true); maxBtn[b].setVisible (showView);
        auto row = a.removeFromBottom (78);
        (b == 0 ? viewA : viewB) = showView ? a.toFloat() : juce::Rectangle<float>();
        const int base = b == 0 ? kA : kB;
        std::vector<int> ps; for (int q = 0; q < kBodyParams; ++q) ps.push_back (base + q);
        layoutRow (ps, row, row.getWidth() / kBodyParams);
    };
    if (maximized >= 0)
    {
        // one body over the whole editor
        exciterArea = {};
        setControlsVisible (0, false);
        setControlsVisible (maximized == 0 ? 2 : 1, false);
        resetBtn[1 - maximized].setVisible (false); maxBtn[1 - maximized].setVisible (false);
        (maximized == 0 ? bodyBArea : bodyAArea) = {};
        (maximized == 0 ? viewB : viewA) = {};
        auto& area = maximized == 0 ? bodyAArea : bodyBArea;
        area = r;
        layoutBody (maximized, r, true);
        return;
    }
    exciterArea = r.removeFromLeft (232);
    {
        auto e = exciterArea.reduced (6).withTrimmedTop (22);
        const int rowH = (e.getHeight()) / 5;
        layoutRow ({ 0, 1, 2 }, e.removeFromTop (rowH), 74);
        layoutRow ({ 3, 4, 11 }, e.removeFromTop (rowH), 74);
        layoutRow ({ 5, 6, 12 }, e.removeFromTop (rowH), 74);
        layoutRow ({ 7, 8 }, e.removeFromTop (rowH), 74);
        layoutRow ({ 9, 10 }, e.removeFromTop (rowH), 74);
    }
    r.removeFromLeft (10);
    if (bOnly)
    {
        setControlsVisible (1, false);
        bodyAArea = {};
        bodyBArea = r;
        layoutBody (1, bodyBArea, true);
        return;
    }
    if (bOn)
    {
        const int half = (r.getHeight() - 8) / 2;
        bodyAArea = r.removeFromTop (half); r.removeFromTop (8); bodyBArea = r;
        layoutBody (0, bodyAArea, true);
        layoutBody (1, bodyBArea, true);
    }
    else
    {
        // B is off: it shrinks to its controls, A takes the room
        bodyBArea = r.removeFromBottom (6 + 22 + 78 + 6); r.removeFromBottom (8); bodyAArea = r;
        layoutBody (0, bodyAArea, true);
        layoutBody (1, bodyBArea, false);
    }
}

void ResonatorEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    auto* rn = reso();
    g.setColour (col::text); g.setFont (uiFont (18.0f, true));
    g.drawText ("RESONATOR", topArea.withWidth (150).reduced (4, 0), juce::Justification::centredLeft);
    if (currentPreset.isNotEmpty())
    {
        g.setColour (col::textDim); g.setFont (uiFont (10.5f));
        g.drawText (currentPreset, topArea.withWidth (150).reduced (4, 0).translated (0, 15), juce::Justification::centredLeft);
    }
    // view toggles
    for (auto* b : { &freqBtn, &barsBtn })
    {
        const bool on = (b == &barsBtn) == barsView;
        b->setColour (juce::TextButton::buttonColourId, on ? col::accent.withAlpha (0.35f) : col::panel2);
    }
    auto panel = [&] (juce::Rectangle<int> a, const juce::String& t, juce::Colour c)
    {
        if (a.isEmpty()) return;
        g.setColour (col::panel); g.fillRoundedRectangle (a.toFloat(), 6.0f);
        g.setColour (c.withAlpha (0.6f)); g.drawRoundedRectangle (a.toFloat().reduced (0.5f), 6.0f, 1.0f);
        g.setColour (c); g.setFont (uiFont (11.5f, true));
        g.drawText (t, a.reduced (10, 4).removeFromTop (16), juce::Justification::centredLeft);
    };
    const auto ca = juce::Colour (0xff5ee8d2), cb = juce::Colour (0xffb48ead), ce = juce::Colour (0xfffeca57);
    const int structure = rn != nullptr ? rn->pi (kStructure) : 0;
    const bool bOn = structure != 0;
    const bool bOnly = structure == 4;
    panel (exciterArea, "EXCITER  -  mallet, noise, audio input", ce);
    panel (bodyAArea, "BODY A", ca);
    panel (bodyBArea, bOnly ? "BODY B  -  STANDALONE" : (bOn ? "BODY B" : "BODY B  -  off (Mode: A only)"), cb);
    if (rn)
    {
        if (! viewA.isEmpty()) drawResonatorModes (g, viewA, *rn, 0, ca, true, barsView);
        if (! viewB.isEmpty()) drawResonatorModes (g, viewB, *rn, 1, bOn ? cb : cb.withSaturation (0.0f).withAlpha (0.5f), true, barsView);
    }
    g.setFont (uiFont (10.0f)); g.setColour (col::textDim);
    for (auto& c : controls) if (! c->labelArea.isEmpty() && ((c->slider && c->slider->isVisible()) || (c->combo && c->combo->isVisible()))) g.drawText (c->name, c->labelArea, juce::Justification::centred);
}

void ResonatorEditor::timerCallback()
{
    if (! isShowing()) return;
    auto n = node();
    if (! n) return;
    for (auto& c : controls)
    {
        const auto& ps = n->spec.params[(size_t) c->param];
        if (c->slider && ! c->dragging)
        {
            const double v = (double) ps.toNorm (n->p (c->param));
            if (std::abs (v - c->slider->getValue()) > 1.0e-6) { c->slider->setValue (v, juce::dontSendNotification); c->slider->updateText(); }
        }
        if (c->combo)
        {
            const int id = (int) std::lround (n->p (c->param)) + 1;
            if (id != c->combo->getSelectedId()) { c->combo->setSelectedId (id, juce::dontSendNotification); if (c->param == kStructure) { resized(); repaint(); } }
            if (c->param == kStructure)
            {
                const int current = id - 1;
                if (current != 4) structureBeforeSolo = current;
                bodyBSoloBtn.setToggleState (current == 4, juce::dontSendNotification);
            }
        }
    }
    // v26: the mode views repaint only while sound plays or when a parameter changed
    uint64_t sig = 1469598103934665603ull;
    for (int i = 0; i < n->numParams(); ++i) { const float v = n->p (i); uint32_t u; std::memcpy (&u, &v, 4); sig = (sig ^ u) * 1099511628211ull; }
    if (proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0 || sig != liveSig)
    {
        liveSig = sig;
        repaint (viewA.toNearestInt().expanded (2));
        repaint (viewB.toNearestInt().expanded (2));
    }
}

//------------------------------------------------------------------------------ editing modes
int ResonatorEditor::modeAt (int body, float x) const
{
    auto* rn = reso();
    if (rn == nullptr) return -1;
    auto gr = (body == 0 ? viewA : viewB).reduced (4.0f, 3.0f); gr.removeFromTop (14.0f);
    const auto mv = rn->describe (body, 60.0f);
    const int N = (int) mv.ratio.size();
    if (N == 0) return -1;
    if (barsView) return juce::jlimit (0, N - 1, (int) std::floor ((x - gr.getX()) / gr.getWidth() * N));
    int best = -1; float bd = 1.0e9f;
    for (int k = 0; k < N; ++k)
    {
        const float hz = mv.f0 * mv.ratio[(size_t) k];
        if (hz > 20000.0f) continue;
        const float d = std::abs (logX (gr, hz) - x);
        if (d < bd) { bd = d; best = k; }
    }
    return best;
}

juce::Point<float> ResonatorEditor::barPoint (int body, int k, float levelDb) const
{
    auto gr = (body == 0 ? viewA : viewB).reduced (4.0f, 3.0f); gr.removeFromTop (14.0f);
    auto* rn = reso();
    const int N = rn ? (int) rn->describe (body, 60.0f).ratio.size() : 1;
    return { gr.getX() + gr.getWidth() * (k + 0.5f) / (float) std::max (1, N), gr.getBottom() - gr.getHeight() * juce::jlimit (0.0f, 1.0f, (levelDb + kDbRange) / kDbRange) };
}

void ResonatorEditor::paintMode (int body, int k, float levelDb)
{
    auto* rn = reso();
    if (rn == nullptr) return;
    auto mv = rn->describe (body, 60.0f);
    if (k < 0 || k >= (int) mv.gain.size()) return;
    if (mv.gain[(size_t) k] <= 1.0e-9f && levelDb > -kDbRange + 0.5f)
    {
        // a silenced mode: give it back its material level first, then scale from there
        if (mv.model == kNumModels - 1) rn->setManualGain (body, mv.index[(size_t) k], 1.0f / std::sqrt ((float) (mv.index[(size_t) k] + 1)));
        else rn->setModeEdit (body, mv.index[(size_t) k], 1.0f);
        mv = rn->describe (body, 60.0f);
    }
    float gmax = 1.0e-9f; for (float x : mv.gain) gmax = std::max (gmax, x);
    const bool manual = mv.model == kNumModels - 1;
    const float cur = std::max (1.0e-9f, mv.gain[(size_t) k]);
    const float target = levelDb <= -kDbRange + 0.5f ? 0.0f : gmax * std::pow (10.0f, levelDb / 20.0f);
    const float old = manual ? rn->manualGain (body, mv.index[(size_t) k]) : rn->modeEdit (body, mv.index[(size_t) k]);
    if (manual) rn->setManualGain (body, mv.index[(size_t) k], target <= 0.0f ? 0.0f : juce::jlimit (0.0f, 1.0f, std::max (old, 1.0e-4f) * target / cur));
    else rn->setModeEdit (body, mv.index[(size_t) k], target <= 0.0f ? 0.0f : juce::jlimit (0.001f, 8.0f, std::max (old, 1.0e-3f) * target / cur));
}

void ResonatorEditor::paintAt (juce::Point<float> p, bool start)
{
    auto* rn = reso();
    if (rn == nullptr || paintBody < 0) return;
    auto gr = (paintBody == 0 ? viewA : viewB).reduced (4.0f, 3.0f); gr.removeFromTop (14.0f);
    if (start && ! undoPushed) { proc.pushUndo ("edit modes"); undoPushed = true; }
    const auto from = start ? p : lastPaint;
    const int k0 = modeAt (paintBody, from.x), k1 = modeAt (paintBody, p.x);
    if (k0 < 0 || k1 < 0) return;
    auto dbAt = [&] (float y) { return y >= gr.getBottom() - 2.0f ? -kDbRange : -kDbRange + kDbRange * juce::jlimit (0.0f, 1.0f, (gr.getBottom() - y) / gr.getHeight()); };
    const int lo = std::min (k0, k1), hi = std::max (k0, k1);
    for (int k = lo; k <= hi; ++k)
    {
        const float t = hi == lo ? 1.0f : (float) (k - k0) / (float) (k1 - k0);
        paintMode (paintBody, k, dbAt (from.y + (p.y - from.y) * juce::jlimit (0.0f, 1.0f, t)));
    }
    lastPaint = p;
    repaint ((paintBody == 0 ? viewA : viewB).toNearestInt().expanded (4));
}

void ResonatorEditor::showModeMenu (int body)
{
    auto* rn = reso();
    if (rn == nullptr) return;
    juce::PopupMenu m;
    m.addSectionHeader (juce::String ("Body ") + (body == 0 ? "A" : "B") + " modes");
    m.addItem (1, "Reset all edits");
    m.addItem (2, "Odd modes only");
    m.addItem (3, "Even modes only");
    m.addItem (4, "Darker (tilt -3 dB per octave of modes)");
    m.addItem (5, "Brighter (tilt +3 dB per octave of modes)");
    m.addItem (6, "Only the first 64 modes");
    m.addSeparator();
    m.addItem (10, barsView ? "Show on a frequency axis" : "Show one bar per mode");
    m.addItem (11, maximized == body ? "Back to both bodies" : "Fill the editor with this body");
    juce::Component::SafePointer<ResonatorEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe, body] (int r)
    {
        if (! safe || r <= 0) return;
        auto* rn = safe->reso();
        if (rn == nullptr) return;
        if (r == 10) { safe->barsView = ! safe->barsView; safe->repaint(); return; }
        if (r == 11) { safe->setMaximized (safe->maximized == body ? -1 : body); return; }
        safe->proc.pushUndo ("edit modes");
        const bool manual = (int) std::lround (rn->p ((body == 0 ? kA : kB) + Model)) == kNumModels - 1;
        auto setK = [&] (int k, float mul) { if (manual) rn->setManualGain (body, k, juce::jlimit (0.0f, 1.0f, rn->manualGain (body, k) * mul)); else rn->setModeEdit (body, k, juce::jlimit (0.0f, 8.0f, rn->modeEdit (body, k) * mul)); };
        if (r == 1)
        {
            rn->resetModeEdits (body);
            if (manual) for (int k = 0; k < kManual; ++k) rn->setManualGain (body, k, 1.0f / std::sqrt ((float) (k + 1)));
        }
        for (int k = 0; k < kMaxModes; ++k)
        {
            if (r == 2 && (k % 2) == 1) setK (k, 0.0f);
            if (r == 3 && (k % 2) == 0 && k > 0) setK (k, 0.0f);
            if (r == 4) setK (k, std::pow (2.0f, -0.5f * std::log2 ((float) (k + 1))));
            if (r == 5) setK (k, std::pow (2.0f, 0.5f * std::log2 ((float) (k + 1))));
            if (r == 6 && k >= 64) setK (k, 0.0f);
        }
        ++safe->proc.patchVersion;
        safe->repaint();
    });
}

void ResonatorEditor::mouseDown (const juce::MouseEvent& e)
{
    undoPushed = false;
    paintBody = viewA.contains (e.position) ? 0 : viewB.contains (e.position) ? 1 : -1;
    if (paintBody >= 0 && e.mods.isPopupMenu()) { const int b = paintBody; paintBody = -1; showModeMenu (b); return; }
    paintAt (e.position, true);
}
void ResonatorEditor::mouseDrag (const juce::MouseEvent& e) { paintAt (e.position, false); }
void ResonatorEditor::mouseUp (const juce::MouseEvent&)
{
    if (paintBody >= 0 && undoPushed) { ++proc.patchVersion; }
    paintBody = -1;
}

//------------------------------------------------------------------------------ presets
const std::vector<ResonatorEditor::Factory>& ResonatorEditor::factoryPresets()
{
    static const std::vector<Factory> f = {
        { "Marimba",            { { "A Model", 9.0f }, { "A Decay", 1.4f }, { "A Damping", 0.5f }, { "A Hit", 0.3f }, { "Stiffness", 0.45f } } },
        { "Vibraphone",         { { "A Model", 8.0f }, { "A Decay", 4.5f }, { "A Damping", 0.25f }, { "A Tone", 0.1f }, { "Stiffness", 0.65f } } },
        { "Kalimba",            { { "A Model", 1.0f }, { "A Decay", 2.0f }, { "A Damping", 0.55f }, { "A Hit", 0.15f }, { "Stiffness", 0.75f } } },
        { "Wood Block",         { { "A Model", 1.0f }, { "A Decay", 0.25f }, { "A Damping", 0.8f }, { "A Tune", 12.0f }, { "Stiffness", 0.95f } } },
        { "Glass Bowl",         { { "A Model", 3.0f }, { "A Decay", 8.0f }, { "A Damping", 0.15f }, { "A Inharm", 0.05f }, { "Stiffness", 0.8f },
                                  { "Structure", 3.0f }, { "B Model", 3.0f }, { "B Tune", 12.0f }, { "B Fine", 7.0f }, { "B Decay", 7.0f }, { "B Damping", 0.15f }, { "Coupling", 0.3f } } },
        { "Church Bell",        { { "A Model", 3.0f }, { "A Decay", 12.0f }, { "A Damping", 0.3f }, { "A Tune", -12.0f }, { "Stiffness", 0.9f },
                                  { "Structure", 1.0f }, { "B Model", 5.0f }, { "B Decay", 6.0f }, { "B Tune", 0.0f }, { "Mix A/B", 0.3f } } },
        { "Steel Drum",         { { "A Model", 3.0f }, { "A Inharm", -0.3f }, { "A Decay", 2.5f }, { "A Damping", 0.4f }, { "A Hit", 0.4f }, { "Stiffness", 0.6f } } },
        { "Gong",               { { "A Model", 5.0f }, { "A Decay", 10.0f }, { "A Damping", 0.2f }, { "A Tune", -24.0f }, { "A Inharm", 0.2f }, { "Stiffness", 0.3f } } },
        { "Tabla",              { { "A Model", 7.0f }, { "A Decay", 0.9f }, { "A Damping", 0.4f }, { "A Hit", 0.2f }, { "A Inharm", 0.1f }, { "Stiffness", 0.6f } } },
        { "Floor Tom",          { { "A Model", 4.0f }, { "A Tune", -12.0f }, { "A Decay", 0.7f }, { "A Damping", 0.6f }, { "Noise", 0.3f }, { "Noise Filter", 0.0f },
                                  { "Noise Cutoff", 800.0f }, { "Noise Decay", 40.0f } } },
        { "Hand Drum",          { { "A Model", 6.0f }, { "A Decay", 0.6f }, { "A Damping", 0.55f }, { "A Hit", 0.35f }, { "Stiffness", 0.5f } } },
        { "Plucked String",     { { "A Model", 0.0f }, { "A Decay", 3.0f }, { "A Damping", 0.6f }, { "A Hit", 0.12f }, { "Stiffness", 0.85f } } },
        { "Bowed String",       { { "A Model", 0.0f }, { "A Decay", 3.0f }, { "A Damping", 0.5f }, { "Mallet", 0.0f }, { "Noise", 1.0f }, { "Noise Filter", 1.0f },
                                  { "Noise Cutoff", 2000.0f }, { "Noise Attack", 120.0f }, { "Noise Sustain", 0.8f }, { "Noise Release", 300.0f } } },
        { "Breathy Flute",      { { "A Model", 10.0f }, { "A Decay", 1.5f }, { "A Damping", 0.5f }, { "Mallet", 0.0f }, { "Noise", 1.2f }, { "Noise Filter", 1.0f },
                                  { "Noise Cutoff", 2500.0f }, { "Noise Attack", 60.0f }, { "Noise Sustain", 0.7f }, { "Noise Release", 200.0f }, { "Noise To", 2.0f } } },
        { "Clarinet Tube",      { { "A Model", 11.0f }, { "A Decay", 2.0f }, { "A Damping", 0.4f }, { "Mallet", 0.0f }, { "Noise", 1.0f }, { "Noise Filter", 0.0f },
                                  { "Noise Cutoff", 3000.0f }, { "Noise Attack", 40.0f }, { "Noise Sustain", 0.8f }, { "Noise Release", 150.0f } } },
        { "Crystal (Manual)",   { { "A Model", 12.0f }, { "A Decay", 6.0f }, { "A Damping", 0.1f }, { "Stiffness", 0.9f } } },
        { "Plate Reverb (audio input)", { { "Mallet", 0.0f }, { "Input", 1.0f }, { "A Model", 5.0f }, { "A Decay", 3.0f }, { "A Damping", 0.35f },
                                  { "Structure", 1.0f }, { "B Model", 5.0f }, { "B Tune", 7.0f }, { "B Decay", 3.5f }, { "Width", 1.0f } } },
        { "Coupled Bells (512 modes)", { { "A Model", 3.0f }, { "A Decay", 6.0f }, { "A Damping", 0.2f }, { "Structure", 3.0f }, { "B Model", 5.0f }, { "B Tune", 7.0f },
                                  { "B Decay", 5.0f }, { "Coupling", 0.45f }, { "Stiffness", 0.75f } } } };
    return f;
}

juce::File ResonatorEditor::presetDir()
{
    auto d = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Spectra Grid").getChildFile ("Resonator");
    d.createDirectory();
    return d;
}

bool ResonatorEditor::applyFactory (int index)
{
    const auto& all = factoryPresets();
    auto* rn = reso();
    if (rn == nullptr || index < 0 || index >= (int) all.size()) return false;
    proc.pushUndo ("resonator preset");
    {
        const juce::ScopedLock sl (proc.patchLock);
        // start from the defaults (all 512 modes, no edits), then the preset's values
        for (int i = 0; i < rn->numParams(); ++i) rn->setParam (i, rn->spec.params[(size_t) i].defV);
        for (auto& [name, v] : all[(size_t) index].values)
            for (int i = 0; i < rn->numParams(); ++i)
                if (rn->spec.params[(size_t) i].name == name) rn->setParam (i, v);
        rn->resetModeEdits (0); rn->resetModeEdits (1);
        for (int b = 0; b < 2; ++b) for (int k = 0; k < kManual; ++k) rn->setManualGain (b, k, 1.0f / std::sqrt ((float) (k + 1)));
        rn->snapSmoothing();
    }
    currentPreset = all[(size_t) index].name;
    ++proc.patchVersion;
    resized(); repaint();
    return true;
}

bool ResonatorEditor::savePreset (const juce::String& name)
{
    auto* rn = reso();
    if (rn == nullptr || name.trim().isEmpty()) return false;
    juce::XmlElement x ("SGRESO");
    x.setAttribute ("version", 1);
    {
        const juce::ScopedLock sl (proc.patchLock);
        for (int i = 0; i < rn->numParams(); ++i)
        {
            auto* p = x.createNewChildElement ("P");
            p->setAttribute ("n", juce::String (rn->spec.params[(size_t) i].name));
            p->setAttribute ("v", (double) rn->p (i));
        }
        sg::ExtraData d; rn->saveExtra (d);
        for (auto& [k, arr] : d.arrays)
        {
            juce::StringArray sa; for (float v : arr) sa.add (juce::String (v, 6));
            auto* a = x.createNewChildElement ("ARR");
            a->setAttribute ("k", juce::String (k)); a->setAttribute ("v", sa.joinIntoString (","));
        }
    }
    const auto f = presetDir().getChildFile (juce::File::createLegalFileName (name.trim()) + ".sgreso");
    const bool ok = x.writeTo (f);
    if (ok) { currentPreset = name.trim(); repaint(); }
    return ok;
}

bool ResonatorEditor::loadPreset (const juce::File& f)
{
    auto* rn = reso();
    auto x = juce::XmlDocument::parse (f);
    if (rn == nullptr || x == nullptr || ! x->hasTagName ("SGRESO")) return false;
    proc.pushUndo ("resonator preset");
    {
        const juce::ScopedLock sl (proc.patchLock);
        for (int i = 0; i < rn->numParams(); ++i) rn->setParam (i, rn->spec.params[(size_t) i].defV);
        for (auto* p : x->getChildWithTagNameIterator ("P"))
        {
            const auto nm = p->getStringAttribute ("n").toStdString();
            for (int i = 0; i < rn->numParams(); ++i) if (rn->spec.params[(size_t) i].name == nm) rn->setParam (i, (float) p->getDoubleAttribute ("v"));
        }
        sg::ExtraData d;
        for (auto* a : x->getChildWithTagNameIterator ("ARR"))
        {
            juce::StringArray sa; sa.addTokens (a->getStringAttribute ("v"), ",", "");
            std::vector<float> v; for (auto& s : sa) v.push_back (s.getFloatValue());
            d.arrays[a->getStringAttribute ("k").toStdString()] = v;
        }
        rn->loadExtra (d);
        rn->snapSmoothing();
    }
    currentPreset = f.getFileNameWithoutExtension();
    ++proc.patchVersion;
    resized(); repaint();
    return true;
}

void ResonatorEditor::showPresetMenu()
{
    juce::PopupMenu m, fac, user, del;
    const auto& all = factoryPresets();
    const auto hidden = hiddenfactory::load ("ResonatorPresets");    // v29.27: factory bodies can be deleted (hidden) too
    for (int i = 0; i < (int) all.size(); ++i)
        if (! hidden.contains (juce::String (all[(size_t) i].name)))
        {
            fac.addItem (100 + i, all[(size_t) i].name, true, currentPreset == all[(size_t) i].name);
            del.addItem (5000 + i, juce::String (all[(size_t) i].name) + "  (factory)");
        }
    auto files = presetDir().findChildFiles (juce::File::findFiles, false, "*.sgreso");
    files.sort();
    if (del.getNumItems() > 0 && ! files.isEmpty()) del.addSeparator();
    for (int i = 0; i < files.size(); ++i)
    {
        user.addItem (1000 + i, files[i].getFileNameWithoutExtension(), true, currentPreset == files[i].getFileNameWithoutExtension());
        del.addItem (3000 + i, files[i].getFileNameWithoutExtension());
    }
    m.addSectionHeader ("Resonator presets");
    m.addSubMenu ("Factory", fac);
    m.addSubMenu ("User", user, files.size() > 0);
    m.addSeparator();
    m.addItem (2, "Save as...");
    m.addSubMenu ("Delete", del, del.getNumItems() > 0);
    if (! hidden.isEmpty()) m.addItem (4, "Restore factory presets (" + juce::String (hidden.size()) + " hidden)");
    m.addItem (3, "Show the preset folder");
    juce::Component::SafePointer<ResonatorEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetBtn), [safe, files] (int r)
    {
        if (! safe || r <= 0) return;
        if (r >= 5000) hiddenfactory::confirmHide (*safe.getComponent(), "ResonatorPresets", juce::StringArray (juce::String (factoryPresets()[(size_t) (r - 5000)].name)));
        else if (r == 4) hiddenfactory::restore ("ResonatorPresets");
        else if (r >= 100 && r < 1000) safe->applyFactory (r - 100);
        else if (r >= 1000 && r < 3000) safe->loadPreset (files[r - 1000]);
        else if (r >= 3000) trashUserPreset (*safe.getComponent(), files[r - 3000]);
        else if (r == 3) presetDir().revealToUser();
        else if (r == 2)
        {
            auto* w = new juce::AlertWindow ("Save resonator preset", "Name:", juce::MessageBoxIconType::NoIcon);
            w->addTextEditor ("name", safe->currentPreset.isNotEmpty() ? safe->currentPreset : juce::String ("My Resonator"));
            w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
            w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int res)
            {
                if (safe && res == 1) safe->savePreset (w->getTextEditorContents ("name"));
            }), true);
        }
    });
}
} // namespace sgui
