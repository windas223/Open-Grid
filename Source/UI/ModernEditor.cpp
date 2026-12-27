// =============================================================================
//  Spectra Grid - full-window editor for the v16 modules (see ModernEditor.h)
// =============================================================================
#include "ModernEditor.h"
#include "ProductLayout.h"
#include "ModuleEditors.h"
#include "../Core/SGModMatrix.h"
#include "../Core/SGModulesV16.h"
#include <array>

namespace sgui
{
ModernEditor::ModernEditor (SpectraGridProcessor& p) : proc (p), panel (p), scope (p)
{
    addAndMakeVisible (display);
    addAndMakeVisible (panel);
    addChildComponent (scope);
    addAndMakeVisible (closeBtn);
    addChildComponent (auditionBtn);
    scope.onDrawWave = [this] (const std::vector<float>& cycle) { applyDrawnCycle (cycle); };
    scope.onDrawHarmonics = [this] (const std::vector<float>& db)
    {
        std::vector<float> cycle (512, 0.0f);
        for (size_t k = 0; k < db.size(); ++k)
        {
            if (db[k] <= -70.0f) continue;
            const float gain = sg::dbToGain (db[k]);
            const double phaseStep = sg::kTwoPi * (double) (k + 1) / (double) cycle.size();
            for (size_t i = 0; i < cycle.size(); ++i)
                cycle[i] += gain * (float) std::sin (phaseStep * (double) i);
        }
        float peak = 1.0f;
        for (float sample : cycle) peak = std::max (peak, std::abs (sample));
        for (float& sample : cycle) sample /= peak;
        applyDrawnCycle (cycle);
    };
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    auditionBtn.setTooltip ("Click: play C3 through the whole patch for 2 s - hold to keep playing");
    auditionBtn.onStateChange = [this]
    {
        const bool down = auditionBtn.isDown();
        if (down && auditionNote < 0)
        {
            auditionNote = scope.getNote();
            proc.keyboardState.noteOn (1, auditionNote, 0.8f);
            auditionStartMs (&auditionBtn) = juce::Time::getMillisecondCounter();
            const auto press = ++auditionPress;
            juce::Component::SafePointer<ModernEditor> safe (this);
            juce::Timer::callAfterDelay ((int) kAuditionMs, [safe, press]
            {
                if (safe == nullptr || safe->auditionPress != press || safe->auditionNote < 0) return;
                if (safe->auditionBtn.isDown()) return;          // still held: plays until release
                safe->proc.keyboardState.noteOff (1, safe->auditionNote, 0.0f);
                safe->auditionNote = -1;
            });
        }
        else if (! down && auditionNote >= 0 && auditionMayStop (&auditionBtn)) { proc.keyboardState.noteOff (1, auditionNote, 0.0f); auditionNote = -1; }   // a short click keeps playing to 2 s
    };
}

ModernEditor::~ModernEditor() { if (auditionNote >= 0) proc.keyboardState.noteOff (1, auditionNote, 0.0f); }

std::shared_ptr<sg::Node> ModernEditor::node() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return n->node;
    return nullptr;
}

bool ModernEditor::open (int id)
{
    std::vector<ParamPanel::Group> groups;
    bool isOsc = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (id);
        if (n == nullptr || ! handles (n->node->spec)) return false;
        nodeId = id; keep = n->node;
        const auto& spec = n->node->spec;
        accent = categoryColour (spec.cat);
        auto idx = [&spec] (const std::string& nm) { for (int i = 0; i < (int) spec.params.size(); ++i) if (spec.params[(size_t) i].name == nm) return i; return -1; };
        auto grp = [&] (const juce::String& t, std::vector<std::string> names, juce::Colour c)
        {
            ParamPanel::Group g { t, {}, c };
            for (auto& nm : names) if (int i = idx (nm); i >= 0) g.params.push_back (i);
            if (! g.params.empty()) groups.push_back (g);
        };
        const juce::Colour c1 (0xff5ee8d2), c2 (0xfffeca57), c3 (0xffb48ead), c4 (0xffff7b72), c5 (0xff7bdcff);
        const auto& e = spec.editor;
        if (e == "vector")
        {
            isOsc = true;
            title = "VECTOR SYNTH"; subtitle = "Four wavetable sources mixed by a joystick on a diamond, with a looping vector envelope";
            grp ("Oscillator", { "Tune", "Fine", "Level", "Note Reset" }, c1);
            for (int k = 0; k < 4; ++k)
            {
                const std::string s (1, (char) ('A' + k));
                grp ("Source " + juce::String (s), { s + " Wave", s + " Position", s + " Semi" }, k == 0 ? c1 : k == 1 ? c2 : k == 2 ? c4 : c3);
            }
            grp ("Joystick & vector envelope", { "X", "Y", "Vector Env", "Env Time", "Env Amount" }, c5);
            std::vector<std::string> path;
            for (int k = 0; k < 5; ++k) { path.push_back ("P" + std::to_string (k) + " X"); path.push_back ("P" + std::to_string (k) + " Y"); }
            grp ("Path points (drag them in the display)", path, c3);
        }
        else if (e == "macro")
        {
            isOsc = true;
            title = "MACRO OSC"; subtitle = "16 synthesis engines behind three macro controls, with a low-pass gate";
            grp ("Engine", { "Engine", "Tune", "Fine", "Level" }, c1);
            grp ("Macros", { "Harmonics", "Timbre", "Morph", "Aux to Out" }, c2);
            grp ("Low-pass gate", { "LPG", "LPG Decay", "LPG Color" }, c3);
        }
        else if (e == "tides")
        {
            title = "TIDAL MODULATOR"; subtitle = "Envelope / LFO / oscillator with shape, slope and smoothness - four related outputs";
            grp ("Mode", { "Mode", "Range", "Frequency", "Polarity" }, c1);
            grp ("Waveshape", { "Shape", "Slope", "Smoothness" }, c2);
            grp ("Outputs", { "Outputs", "Shift" }, c3);
        }
        else if (e == "marbles")
        {
            title = "RANDOM SAMPLER"; subtitle = "Random gates and voltages with a deja vu memory and scale quantisation";
            grp ("T - gates", { "Rate (0 = clock in)", "T Bias", "T Jitter" }, c1);
            grp ("Deja vu", { "Deja Vu", "Loop Length" }, c3);
            grp ("X - voltages", { "X Spread", "X Bias", "X Steps", "Scale", "X Range" }, c2);
        }
        else if (e == "grids")
        {
            title = "TOPOGRAPHIC DRUMS"; subtitle = "Nine rhythms on a map - move around it and set how much of each part plays";
            grp ("Map", { "Map X", "Map Y", "Chaos" }, c1);
            grp ("Density", { "BD Density", "SD Density", "HH Density" }, c4);
            grp ("Clock", { "Clock", "Tempo", "Swing" }, c2);
        }
        else if (e == "warps")
        {
            title = "META MODULATOR"; subtitle = "Carrier x modulator through eight morphing algorithms";
            grp ("Algorithm", { "Algorithm", "Timbre" }, c1);
            grp ("Levels", { "Level 1", "Level 2" }, c2);
            grp ("Internal carrier", { "Internal Osc", "Osc Shape", "Osc Tune" }, c3);
        }
        else if (e == "stages")
        {
            title = "SEGMENT GENERATOR"; subtitle = "Six ramp / step / end segments - envelopes, LFOs and step shapes";
            grp ("Behaviour", { "Sustain", "Loop", "Time Scale" }, c1);
            const juce::Colour sc[6] = { c1, c2, c4, c3, c5, c2 };
            for (int k = 0; k < sg::SegmentGenNode::kSeg; ++k)
            {
                const std::string s = "S" + std::to_string (k + 1) + " ";
                grp ("Segment " + juce::String (k + 1), { s + "Type", s + "Level", s + "Time", s + "Shape" }, sc[k]);
            }
        }
        else if (e == "neuralnet")
        {
            title = "NEURAL NET"; subtitle = "A real neural network that turns 4 inputs into 4 outputs - teach it by example, morph a random one, or load a model";
            grp ("Brain", { "Mode", "Size", "Rate", "Range" }, c1);
            grp ("Learn", { "Teach", "Train", "Clear" }, c4);
            grp ("Chaos", { "Seed A", "Seed B", "Morph" }, c3);
            grp ("Response", { "Drive", "Smooth" }, c2);
        }
        else if (e == "modmatrix")
        {
            title = "MOD MATRIX"; subtitle = "16 slots: source -> curve -> amount x via -> any knob of the patch (VPS Avenger 2 style, grouped by source)";
            // the matrix itself is the editor: the knob panel shows the first slots for fine control and automation
            grp ("Slot 1", { "S1 Amount", "S1 Curve", "S1 Lag" }, c1);
            grp ("Slot 2", { "S2 Amount", "S2 Curve", "S2 Lag" }, c2);
            grp ("Slot 3", { "S3 Amount", "S3 Curve", "S3 Lag" }, c3);
            grp ("Slot 4", { "S4 Amount", "S4 Curve", "S4 Lag" }, c4);
        }
        else if (e == "analyzer")
        {
            title = "SIGNAL ANALYZER"; subtitle = "Scope, spectrum, spectrogram, stereo, EBU R128 loudness and a measuring lab (Test -> module -> Return)";
            grp ("View", { "View", "Resolution", "Slope", "Speed", "Peak Hold", "Freeze" }, c1);
            grp ("Scope", { "Scope Time", "Sync" }, c5);
            grp ("Loudness", { "Target", "Reset" }, c2);
            grp ("Doctor (test signal)", { "Signal", "Test Freq", "Test Level" }, c4);
        }
        else if (e == "xyzh")
        {
            title = "XYZH"; subtitle = "Eight sources on the corners of a 3D cube - move the puck to blend them, H sets each source's halo";
            grp ("Position", { "X", "Y", "Z", "H" }, c5);
            grp ("Motion", { "Motion", "Speed", "Depth" }, c3);
            grp ("Output", { "Sources", "Level" }, c1);
        }
    }
    panel.setNode (id, std::move (groups), title.toLowerCase());
    scope.setVisible (isOsc);
    auditionBtn.setVisible (isOsc);
    scope.setDrawEnabled (isOsc && dynamic_cast<sg::DrawnWaveTarget*> (keep.get()) != nullptr);
    if (isOsc) { scope.colour = accent; scope.setNode (id); }
    else scope.setNode (-1);
    display.setTooltip (modern::hint (keep->spec.editor, true));
    startTimerHz (30);
    resized();
    repaint();
    return true;
}

void ModernEditor::timerCallback()
{
    if (! isShowing()) return;
    auto n = node();
    if (n == nullptr || n != keep) { if (onClose) onClose(); stopTimer(); return; }
    uint64_t s = modern::liveSignature (*n);
    for (int i = 0; i < n->numParams(); ++i) { const float v = n->p (i); uint32_t u; std::memcpy (&u, &v, 4); s ^= u + 0x9e3779b97f4a7c15ull + (s << 6) + (s >> 2); }
    if (s != lastSig) { lastSig = s; display.repaint(); }
}

void ModernEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    auto t = topArea.reduced (16, 0);
    t.setRight(juce::jmax(t.getX(),(auditionBtn.isVisible()?auditionBtn.getX():modulePresetsButton.getX())-6));
    g.setColour (accent); g.fillRect (t.getX(), t.getY() + 12, 4, t.getHeight() - 24);
    g.setColour (col::text); g.setFont (uiFont (19.0f, true));
    g.drawText (title, t.withTrimmedLeft (14).removeFromTop (t.getHeight() / 2 + 6).withTrimmedTop (6), juce::Justification::bottomLeft);
    g.setColour (col::textDim); g.setFont (uiFont (12.5f));
    g.drawFittedText(subtitle,t.withTrimmedLeft(14).removeFromBottom(t.getHeight()/2-4),juce::Justification::topLeft,1,.65f);
}

void ModernEditor::resized()
{
    auto r = getLocalBounds();
    topArea = r.removeFromTop (54);
    auto t = topArea.reduced (16, 12);
    closeBtn.setBounds (t.removeFromRight (80));
    t.removeFromRight (8);
    modulePresetsButton.setBounds (t.removeFromRight (120));
    t.removeFromRight (6);
    auditionBtn.setBounds (t.removeFromRight (90));
    r.reduce (16, 0); r.removeFromBottom (12);
    const int panelH = productlayout::fittedPanelHeight(r.getHeight(), panel.idealHeight(r.getWidth()));
    panel.setBounds (r.removeFromBottom (panelH));
    r.removeFromBottom (10);
    if (scope.isVisible()) { scope.setBounds (r.removeFromRight (juce::jmin (480, r.getWidth() * 2 / 5))); r.removeFromRight (12); }
    display.setBounds (r);
}

//==============================================================================
//==============================================================================
void ModernEditor::applyDrawnCycle (const std::vector<float>& cycle)
{
    auto target = node();
    auto* drawable = dynamic_cast<sg::DrawnWaveTarget*> (target.get());
    if (drawable == nullptr) return;
    proc.pushUndo ("draw wave");
    drawable->setDrawnCycle (cycle);
    ++proc.patchVersion;
    scope.invalidate();
    scope.renderNow();
    panel.repaint();
    display.repaint();
}

void ModernEditor::Display::paint (juce::Graphics& g)
{
    if (auto n = owner.node()) modern::draw (g, *n, getLocalBounds().toFloat(), true);
}

void ModernEditor::Display::mouseDown (const juce::MouseEvent& e)
{
    auto n = owner.node();
    if (n == nullptr) return;
    owner.proc.pushUndo (owner.title.toLowerCase());
    auto& pr = owner.proc;
    modern::destinationPicker() = [&pr] (sg::Node& m, int slot) { pickModMatrixDestination (pr, m, slot); };
    if (! modern::begin (*n, getLocalBounds().toFloat(), e.position, true, st)) st.target = -1;
    repaint();
}

void ModernEditor::Display::mouseDrag (const juce::MouseEvent& e)
{
    if (st.target < 0 || st.target == 100) return;
    if (auto n = owner.node()) { modern::drag (*n, getLocalBounds().toFloat(), e.position, true, st, e.mods.isShiftDown()); repaint(); }
}

void ModernEditor::Display::mouseUp (const juce::MouseEvent&) { st = modern::DragState(); }
} // namespace sgui
