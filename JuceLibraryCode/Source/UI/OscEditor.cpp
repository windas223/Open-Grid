// =============================================================================
//  Spectra Grid - full-window oscillator editor (see OscEditor.h)
// =============================================================================
#include "OscEditor.h"
#include "UserPresetTrash.h"
#include "../Core/SGSpectralNodes.h"
#include <complex>

namespace sgui
{
OscEditor::OscEditor (SpectraGridProcessor& p) : proc (p), scope (p), panel (p)
{
    addAndMakeVisible (scope);
    addAndMakeVisible (panel);
    for (auto* b : { &closeBtn, &auditionBtn, &layoutBtn }) addAndMakeVisible (*b);
    addAndMakeVisible (noteBox);
    closeBtn.onClick = [this] { pushCurve(); if (onClose) onClose(); };
    for (int o = 1; o <= 7; ++o) noteBox.addItem ("Preview note C" + juce::String (o), o);
    noteBox.setSelectedId (3, juce::dontSendNotification);
    noteBox.onChange = [this] { scope.setNote (12 + 12 * noteBox.getSelectedId()); sweepSig = 0; };
    noteBox.setTooltip ("Note used for the oscilloscope, the spectrum and the sweep strip");
    layoutBtn.setClickingTogglesState (true);
    layoutBtn.onClick = [this] { scope.setLayout (layoutBtn.getToggleState() ? OscScope::Layout::SideBySide : OscScope::Layout::Stacked); };
    auditionBtn.setTooltip ("Click: audition through the patch for 2 s - hold to keep playing");
    auditionBtn.onStateChange = [this]
    {
        const bool down = auditionBtn.isDown();
        if (down && auditionNote < 0)
        {
            auditionNote = scope.getNote();
            proc.keyboardState.noteOn (1, auditionNote, 0.8f);
            auditionStartMs (&auditionBtn) = juce::Time::getMillisecondCounter();
            const auto press = ++auditionPress;
            juce::Component::SafePointer<OscEditor> safe (this);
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
    panel.onChange = [this] (int)
    {
        scope.invalidate();
        refreshPartials();
        const juce::ScopedLock lock (proc.patchLock);
        const auto* entry = proc.patch.find (nodeId);
        if (auto* host = entry ? dynamic_cast<sg::CurveHost*> (entry->node.get()) : nullptr)
        {
            curveEd.setXLabel (host->xAxisLabel (curveIndex));
            curveEd.setBipolar (host->bipolarDisplay (curveIndex));
        }
        if (! routingArea.isEmpty()) repaint (routingArea);
    };
    addChildComponent (curveEd);
    addChildComponent (curveSel);
    for (auto* control : { static_cast<juce::Component*> (&partialTab), static_cast<juce::Component*> (&curvesTab),
                           static_cast<juce::Component*> (&phaseTab), static_cast<juce::Component*> (&partialPage) })
        addChildComponent (control);
    constexpr int pageSize = 128;
    for (int first = 1; first <= sg::kMaxPartials; first += pageSize)
        partialPage.addItem (juce::String (first) + "–" + juce::String (first + pageSize - 1), 1 + (first - 1) / pageSize);
    partialPage.setTitle ("Harmonic range");
    partialPage.setSelectedId (1, juce::dontSendNotification);
    partialPage.onChange = [this] { repaint (partialArea); };
    partialTab.onClick = [this] { showPartials = true; resized(); repaint(); };
    curvesTab.onClick = [this] { showPartials = false; resized(); repaint(); };
    phaseTab.setClickingTogglesState (true);
    phaseTab.onClick = [this] { repaint (partialArea); };
    for (auto* button : { &warpCurveBtn, &mutatorCurveBtn }) addChildComponent (*button);
    warpCurveBtn.onClick = [this]
    {
        showPartials = false;
        selectCurve (nodeType == "phase_dist" ? 2 : nodeType == "adaa_warp_osc" ? 0 : 1);
        resized(); repaint();
    };
    mutatorCurveBtn.onClick = [this]
    {
        showPartials = false;
        selectCurve (nodeType == "phase_dist" ? 3 : nodeType == "adaa_warp_osc" ? 1 : 2);
        resized(); repaint();
    };
    for (auto* b : { &drawBtn, &smoothBtn, &flatBtn, &libBtn }) addChildComponent (*b);
    libBtn.setTooltip ("Your own mutators: save this drawn curve to a library, or load a saved one");
    libBtn.onClick = [this] { showCurveLibrary(); };
    drawBtn.setClickingTogglesState (true);
    drawBtn.setTooltip ("Draw: paint the curve freehand with the mouse (off = drag points, double-click adds / deletes)");
    drawBtn.onClick = [this] { curveEd.freehand = drawBtn.getToggleState(); repaint (curveArea); };
    smoothBtn.setTooltip ("Smooth a freehand drawing (64 points, softened)");
    smoothBtn.onClick = [this] { curveEd.smoothDrawing(); };
    flatBtn.setTooltip ("Reset this curve (spectral mask: everything open; phase / warp maps: straight line)");
    flatBtn.onClick = [this]
    {
        sg::Curve c;
        const bool mask = curveSel.getText().containsIgnoreCase ("mask");
        c.pts = { { 0.0f, mask ? 1.0f : 0.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
        curveEd.setCurve (c);
        curveDirty = true; scope.invalidate();
    };
    curveEd.onChange = [this] { curveDirty = true; scope.invalidate(); };
    curveSel.onChange = [this] { selectCurve (juce::jmax (0, curveSel.getSelectedId() - 1)); };
    scope.onDrawWave = [this] (const std::vector<float>& c) { applyDrawnWave (c); };
    addAndMakeVisible (animBtn);
    animBtn.setClickingTogglesState (true);
    animBtn.setTooltip ("Animate: plays the sweep control through its whole range as a morph in the oscilloscope");
    animBtn.onClick = [this] { setAnimate (animBtn.getToggleState()); };
    startTimerHz (30);
}

OscEditor::~OscEditor()
{
    setAnimate (false);
    if (auditionNote >= 0) proc.keyboardState.noteOff (1, auditionNote, 0.0f);
}

void OscEditor::visibilityChanged()
{
    if (isShowing()) return;
    pushCurve();
    if (animating) setAnimate (false);
    if (auditionNote >= 0)
    {
        proc.keyboardState.noteOff (1, auditionNote, 0.0f);
        auditionNote = -1;
    }
}

void OscEditor::selectCurve (int i)
{
    pushCurve();
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* h = n ? dynamic_cast<sg::CurveHost*> (n->node.get()) : nullptr;
    if (h == nullptr) return;
    curveIndex = juce::jlimit (0, h->numCurves() - 1, i);
    curveSel.setSelectedId (curveIndex + 1, juce::dontSendNotification);
    curveEd.setCurve (h->getCurve (curveIndex));
    curveEd.setXLabel (h->xAxisLabel (curveIndex));
    curveEd.setBipolar (h->bipolarDisplay (curveIndex));
    curveEd.repaint();
}

void OscEditor::setDrawOnScope (bool on)
{
    on = on && drawable;
    if (on && animating) setAnimate (false);
    scope.setDrawEnabled (on);
}

sg::Curve OscEditor::cycleToPhaseMap (const std::vector<float>& cyc, int points)
{
    // PD reads a sine through the phase map: out = -cos (2 pi c(x)). For each x pick c with -cos (2 pi c) = y,
    // on the rising half (0 .. 0.5) while the drawn wave rises and the falling half (0.5 .. 1) while it falls.
    sg::Curve c;
    const int N = (int) cyc.size();
    if (N < 4) { c.pts = { { 0, 0, 0 }, { 1, 1, 0 } }; return c; }
    float mx = 1.0e-6f; for (float v : cyc) mx = std::max (mx, std::abs (v));
    auto at = [&] (float x) { const float p = x * (float) N; const int i = (int) std::floor (p); const float t = p - (float) i;
                              return (cyc[(size_t) (((i % N) + N) % N)] * (1.0f - t) + cyc[(size_t) (((i + 1) % N + N) % N)] * t) / mx; };
    bool rising = true;
    for (int i = 0; i <= points; ++i)
    {
        const float x = (float) i / (float) points;
        const float y = juce::jlimit (-1.0f, 1.0f, at (std::min (x, 0.9999f)));
        const float dy = at (std::min (x + 0.01f, 1.0f)) - at (std::max (x - 0.01f, 0.0f));
        if (dy > 1.0e-3f) rising = true; else if (dy < -1.0e-3f) rising = false;
        const float cr = std::acos (-y) / juce::MathConstants<float>::twoPi;
        c.pts.push_back ({ x, rising ? cr : 1.0f - cr, 0.0f });
    }
    c.sanitize();
    return c;
}

bool OscEditor::applyDrawnWave (const std::vector<float>& cycle)
{
    if (! drawable || cycle.size() < 8) return false;
    if (animating) setAnimate (false);
    proc.pushUndo ("draw on display");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return false;
        auto idx = [n] (const char* nm) { for (int i = 0; i < n->node->numParams(); ++i) if (n->node->spec.params[(size_t) i].name == nm) return i; return -1; };
        if (auto* so = dynamic_cast<sg::SpectralOscNode*> (n->node.get()))
        {
            so->setDrawnCycle (cycle);
            if (int s = idx ("Source"); s >= 0) n->node->setParam (s, 1.0f);
        }
        else if (auto* ad = dynamic_cast<sg::AdditiveNode*> (n->node.get()))
        {
            // v77: the stroke edits the frame nearest the current morph position (all 2048 partials kept)
            const int m0 = idx ("Morph A/B");
            const int set0 = ad->nearestFrame (m0 >= 0 ? n->node->p (m0) : 0.0f);
            std::vector<float> a = ad->getAmps (set0), ph = ad->getPhases (set0);
            if (scope.seedCycle && scope.drawnSeed().size() == cycle.size()) applyCycleEdit (scope.drawnSeed(), cycle, drawSeedPeak, a, ph);
            else cycleToPartials (cycle, a, ph);
            const int m = idx ("Morph A/B");
            const int set = ad->nearestFrame (m >= 0 ? n->node->p (m) : 0.0f);
            ad->setPartials (set, a, ph);
        }
        else if (auto* drawn = dynamic_cast<sg::DrawnWaveTarget*> (n->node.get()))
        {
            drawn->setDrawnCycle (cycle);
            if (int s = idx ("Wave Source"); s >= 0) n->node->setParam (s, 1.0f);
        }
        else if (nodeType == "phase_dist" && curveHost)
        {
            auto* h = dynamic_cast<sg::CurveHost*> (n->node.get());
            h->setCurve (0, cycleToPhaseMap (cycle));
            for (auto* nm : { "Wave 1", "Wave 2" }) if (int w = idx (nm); w >= 0) n->node->setParam (w, 8.0f);
            if (int d = idx ("DCW"); d >= 0) n->node->setParam (d, 1.0f);
        }
        else return false;
        ++proc.patchVersion;
    }
    // show the new curve in the custom editor when it is the one that changed
    if (nodeType == "phase_dist") { curveDirty = false; selectCurve (0); }
    scope.invalidate();
    scope.renderNow();
    refreshPartials();
    sweepSig = 0;
    return true;
}

bool OscEditor::applyDrawnHarmonics (const std::vector<float>& dB, bool fromScope)
{
    if (! drawable) return false;
    if (animating) setAnimate (false);
    std::vector<float> lv (64, 0.0f);
    for (size_t k = 0; k < 64 && k < dB.size(); ++k) lv[k] = dB[k] <= -70.0f ? 0.0f : std::pow (10.0f, dB[k] / 20.0f);
    bool spectral = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return false;
        if (auto* so = dynamic_cast<sg::SpectralOscNode*> (n->node.get()))
        {
            std::vector<float> amps, phases;
            so->editorPartials (amps, phases);
            const auto& seed = scope.drawnHarmonicSeed();
            bool edited = false;
            for (size_t k = 0; k < lv.size() && k < dB.size(); ++k)
            {
                if (fromScope && k < seed.size() && dB[k] == seed[k]) continue;
                amps[k + 1] = lv[k];
                edited = true;
            }
            if (!edited) return false;
            proc.pushUndo ("draw harmonics");
            so->setDrawnPartials (std::move (amps), std::move (phases));
            so->setParam (so->sourceParam, 1.0f);
            ++proc.patchVersion;
            spectral = true;
        }
        else if (auto* ad = dynamic_cast<sg::AdditiveNode*> (n->node.get()))
        {
            proc.pushUndo ("draw harmonics");
            int m = -1; for (int i = 0; i < n->node->numParams(); ++i) if (n->node->spec.params[(size_t) i].name == "Morph A/B") m = i;
            const int set = ad->nearestFrame (m >= 0 ? n->node->p (m) : 0.0f);
            auto a = ad->getAmps (set), ph = ad->getPhases (set);
            a.resize ((size_t) sg::kMaxPartials + 1, 0.0f); ph.resize ((size_t) sg::kMaxPartials + 1, 0.0f);
            for (int k = 1; k <= 64; ++k) a[(size_t) k] = lv[(size_t) k - 1];
            ad->setPartials (set, a, ph);
            ++proc.patchVersion;
            spectral = true;
        }
    }
    if (spectral) { refreshPartials(); scope.invalidate(); scope.renderNow(); sweepSig = 0; return true; }
    // Phase Distortion: the cycle these harmonics make (sine phases) becomes the custom wave
    std::vector<float> cyc (1024, 0.0f);
    for (int i = 0; i < 1024; ++i)
    {
        double v = 0; for (int k = 1; k <= 64; ++k) if (lv[(size_t) k - 1] > 0) v += lv[(size_t) k - 1] * std::sin (2.0 * juce::MathConstants<double>::pi * k * i / 1024.0);
        cyc[(size_t) i] = (float) v;
    }
    return applyDrawnWave (cyc);
}

void OscEditor::pushCurve()
{
    if (! curveDirty) return;
    curveDirty = false;
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* h = n ? dynamic_cast<sg::CurveHost*> (n->node.get()) : nullptr;
    if (h == nullptr) return;
    h->setCurve (curveIndex, curveEd.getCurve());
    // drawing switches on what uses the curve
    auto idx = [n] (const char* nm) { for (int i = 0; i < n->node->numParams(); ++i) if (n->node->spec.params[(size_t) i].name == nm) return i; return -1; };
    if (nodeType == "phase_dist" && curveIndex == 0)
    {
        if (int w = idx ("Wave 1"); w >= 0 && n->node->pi (w) != 8) n->node->setParam (w, 8.0f);
    }
    else if (nodeType == "phase_dist" && curveIndex == 1)
    {
        const int t1 = idx ("M1 Type"), t2 = idx ("M2 Type");
        if (t1 >= 0 && n->node->pi (t1) != 5 && (t2 < 0 || n->node->pi (t2) != 5)) n->node->setParam (t1, 5.0f);
        const bool second = t1 >= 0 && n->node->pi (t1) != 5;
        for (const auto* name : { second ? "M2 Depth" : "M1 Depth", second ? "M2 Mix" : "M1 Mix" })
            if (const int p = idx (name); p >= 0 && n->node->p (p) <= 0.001f) n->node->setParam (p, 1.0f);
    }
    else if (nodeType == "phase_dist" && curveIndex >= 2)
    {
        // drawing your own mutator turns its slot to Custom Phase (unless it is already a custom one)
        const int t = idx (curveIndex == 2 ? "M1 Type" : "M2 Type");
        if (t >= 0 && n->node->pi (t) != 9 && n->node->pi (t) != 10) n->node->setParam (t, 9.0f);
        const int depth = idx (curveIndex == 2 ? "M1 Depth" : "M2 Depth");
        const int mix = idx (curveIndex == 2 ? "M1 Mix" : "M2 Mix");
        if (depth >= 0 && n->node->p (depth) <= 0.001f) n->node->setParam (depth, 1.0f);
        if (mix >= 0 && n->node->p (mix) <= 0.001f) n->node->setParam (mix, 1.0f);
    }
    else if (nodeType == "adaa_warp_osc")
    {
        if (const int mode = idx ("Mode"); mode >= 0) n->node->setParam (mode, float (curveIndex));
        if (const int amount = idx ("Amount"); amount >= 0 && n->node->p (amount) <= 0.001f)
            n->node->setParam (amount, 1.0f);
    }
    else if (curveIndex == 1 && idx ("Warp 1") >= 0)
    {
        // drawing the warp map turns a warp slot to Custom (drawn map) unless one already is
        const int w1 = idx ("Warp 1"), w2 = idx ("Warp 2");
        const bool second = n->node->pi (w1) != sg::spwarp::Custom && w2 >= 0 && n->node->pi (w2) == sg::spwarp::Custom;
        const int slot = second ? w2 : w1;
        const int amount = idx (second ? "Warp 2 Amt" : "Warp 1 Amt");
        const bool activating = n->node->pi (slot) != sg::spwarp::Custom;
        if (activating) n->node->setParam (slot, float (sg::spwarp::Custom));
        if (amount >= 0 && (activating || n->node->p (amount) <= 0.001f)) n->node->setParam (amount, 1.0f);
    }
    else if (nodeType == "spectral_osc" && curveIndex == 2)
    {
        const int mode = idx ("Mutator"), amount = idx ("Mutator Amt");
        if (mode >= 0 && n->node->pi (mode) == 0) n->node->setParam (mode, 1.0f);
        if (amount >= 0 && n->node->p (amount) <= 0.001f) n->node->setParam (amount, 1.0f);
    }
    else if (curveIndex == 0)
        if (int m = idx ("Mask Amt"); m >= 0 && n->node->p (m) < 0.01f) n->node->setParam (m, 1.0f);
    curveEd.setXLabel (h->xAxisLabel (curveIndex));
    curveEd.setBipolar (h->bipolarDisplay (curveIndex));
    ++proc.patchVersion;
}

// ---- your own mutators / curves: text files of points (x y bend per line)
juce::File OscEditor::curveFolder() { return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Spectra Grid").getChildFile ("Mutators"); }

bool OscEditor::saveCurveFile (const juce::String& name, const sg::Curve& c)
{
    auto dir = curveFolder();
    if (! dir.createDirectory()) return false;
    juce::String t ("# Spectra Grid curve: x y bend\n");
    for (auto& p : c.pts) t << juce::String (p.x, 5) << " " << juce::String (p.y, 5) << " " << juce::String (p.curve, 4) << "\n";
    return dir.getChildFile (juce::File::createLegalFileName (name.trim().isEmpty() ? juce::String ("My Mutator") : name.trim()) + ".sgcurve").replaceWithText (t, false, false, nullptr);
}

bool OscEditor::loadCurveFile (const juce::File& f, sg::Curve& c)
{
    juce::StringArray lines; lines.addLines (f.loadFileAsString());
    c.pts.clear();
    for (auto& l : lines)
    {
        const auto t = l.trim();
        if (t.isEmpty() || t.startsWith ("#")) continue;
        juce::StringArray v; v.addTokens (t, " \t", ""); v.removeEmptyStrings();
        if (v.size() >= 2) c.pts.push_back ({ v[0].getFloatValue(), v[1].getFloatValue(), v.size() > 2 ? v[2].getFloatValue() : 0.0f });
    }
    if (c.pts.size() < 2) return false;
    c.sanitize();
    return true;
}

void OscEditor::showCurveLibrary()
{
    juce::PopupMenu m, load, remove;
    m.addItem (1, "Save this curve as a mutator...");
    auto files = curveFolder().findChildFiles (juce::File::findFiles, false, "*.sgcurve");
    files.sort();
    for (int i = 0; i < files.size(); ++i)
    {
        load.addItem (100 + 2 * i, files[i].getFileNameWithoutExtension());
        remove.addItem (101 + 2 * i, files[i].getFileNameWithoutExtension());
    }
    if (files.isEmpty()) load.addItem (99, "(nothing saved yet)", false);
    m.addSubMenu ("Load into this curve", load);
    if (! files.isEmpty()) m.addSubMenu ("Delete saved curve", remove);
    m.addItem (2, "Show the Mutators folder");
    juce::Component::SafePointer<OscEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (libBtn), [safe, files] (int r)
    {
        if (! safe || r <= 0) return;
        if (r == 2) { auto d = curveFolder(); d.createDirectory(); d.revealToUser(); return; }
        if (r >= 100 && (r - 100) / 2 < files.size())
        {
            const auto file = files[(r - 100) / 2];
            if ((r & 1) != 0) { trashUserPreset (*safe.getComponent(), file); return; }
            sg::Curve c;
            if (loadCurveFile (file, c)) { safe->proc.pushUndo ("load curve"); safe->curveEd.setCurve (c); safe->curveDirty = true; safe->pushCurve(); safe->scope.invalidate(); }
            return;
        }
        if (r == 1)
        {
            auto* aw = new juce::AlertWindow ("Save mutator", "Saved in Documents/Spectra Grid/Mutators - load it into any drawn curve (custom mutators, PW-Warp, custom wave, Remap).",
                                              juce::MessageBoxIconType::NoIcon);
            aw->addTextEditor ("name", "My Mutator", "Name:");
            aw->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
            aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            aw->enterModalState (true, juce::ModalCallbackFunction::create ([safe, aw] (int res)
            {
                if (safe == nullptr || res != 1) return;
                saveCurveFile (aw->getTextEditorContents ("name"), safe->curveEd.getCurve());
            }), true);
        }
    });
}

void OscEditor::chooseSweep()
{
    // the sweep (and Animate) follow what is active: Warp 1 / Warp 2 amount, Mutator 1 / 2 depth, else the timbre control
    std::vector<std::pair<int, juce::String>> cands;
    int newP = -1;
    juce::String label;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return;
        const auto& spec = n->node->spec;
        auto idx = [&spec] (const char* nm) { for (int i = 0; i < (int) spec.params.size(); ++i) if (spec.params[(size_t) i].name == nm) return i; return -1; };
        uint64_t sig = 0;
        for (auto [sel, amt] : { std::pair<const char*, const char*> { "Warp 1", "Warp 1 Amt" }, { "Warp 2", "Warp 2 Amt" }, { "M1 Type", "M1 Depth" }, { "M2 Type", "M2 Depth" } })
        {
            const int si = idx (sel), ai = idx (amt);
            if (si >= 0 && ai >= 0) { sig = sig * 31 + (uint64_t) n->node->pi (si) + 1; if (newP < 0 && n->node->pi (si) > 0) newP = ai; }
        }
        if (sig == sweepChoiceSig && ! sweep.empty()) return;
        sweepChoiceSig = sig;
        if (newP < 0)
        {
            if (nodeType == "spectral_osc") newP = idx ("Shape");
            else if (nodeType == "additive") newP = idx ("Morph A/B");
            else if (nodeType == "phase_dist") newP = idx ("DCW");
            else if (nodeType == "complex_osc") newP = idx ("Timbre");
            else if (nodeType == "crossmod") newP = idx ("Amount");
            else
                for (auto* nm : { "Shape", "Timbre", "DCW", "Morph A/B", "Detune", "Feedback", "PM Index", "Mix", "Brightness", "Damping" })
                    if (int i = idx (nm); i >= 0 && ! spec.params[(size_t) i].isChoice()) { newP = i; break; }
        }
        if (newP == sweepP && ! sweep.empty()) return;
        sweepP = newP;
        sweep.clear();
        if (sweepP < 0) { resized(); return; }
        const auto& ps = spec.params[(size_t) sweepP];
        sweepName = juce::String (ps.name);
        highlightedSweep = -1;
        if (nodeType == "spectral_osc" && ps.name == "Shape")
            for (auto [v, l] : { std::pair<float, const char*> { 0.0f, "Saw" }, { 1.0f, "Square" }, { 2.0f, "Triangle" }, { 3.0f, "Buzz" }, { 4.0f, "Sine" } })
                sweep.push_back ({ {}, v, 0, l });
        else
            for (int k = 0; k < 5; ++k)
            {
                const float v = ps.fromNorm ((float) k / 4.0f);
                sweep.push_back ({ {}, v, 0, juce::String (ps.name) + " " + formatParam (ps, v) });
            }
    }
    sweepSig = 0;
    resized();
    renderSweep();                          // thumbnails right away for the new control
    if (animating) setAnimate (true);       // re-render the animation for the new control
}

void OscEditor::setAnimate (bool on)
{
    if (auto node = animatedNode.lock())
        if (animatedParam >= 0 && node->p (animatedParam) == lastSweepValue)
            node->setParam (animatedParam, originalSweepValue);
    animatedNode.reset();
    animatedParam = -1;
    animating = on;
    animBtn.setToggleState (on, juce::dontSendNotification);
    anim.clear();
    if (! on || sweepP < 0) { animating = false; animBtn.setToggleState (false, juce::dontSendNotification); scope.endFrames(); return; }
    // pre-render 24 frames across the sweep control's range, then play them back and forth
    std::string type; std::vector<float> params; sg::ExtraData extra; float tune = 0; juce::String name;
    sg::ParamSpec ps;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) { setAnimate (false); return; }
        type = n->type; ps = n->node->spec.params[(size_t) sweepP]; name = juce::String (ps.name);
        animatedNode = n->node;
        animatedParam = sweepP;
        originalSweepValue = lastSweepValue = n->node->p (sweepP);
        for (int i = 0; i < n->node->numParams(); ++i)
        {
            params.push_back (n->node->p (i));
            const auto& nm = n->node->spec.params[(size_t) i].name;
            if (nm == "Tune") tune += n->node->p (i);
            if (nm == "Fine") tune += n->node->p (i) * 0.01f;
        }
        n->node->saveExtra (extra);
    }
    const int F = 24;
    for (int f = 0; f < F; ++f)
    {
        AnimFrame fr;
        fr.value = ps.fromNorm ((float) f / (float) (F - 1));
        auto pr = params; pr[(size_t) sweepP] = fr.value;
        float peak = 0;
        if (! renderCycles (sweepRenderer, type, pr, extra, scope.getNote(), tune, fr.wave, peak)
            || fr.wave.size() < 512)
        {
            anim.push_back (std::move (fr));
            continue;
        }
        // harmonics from the two rendered cycles (harmonic k = bin 2k of the 512 points)
        fr.harm.assign (64, -120.0f);
        float mx = 1.0e-9f; std::vector<float> a (64, 0.0f);
        for (int k = 1; k <= 64; ++k)
        {
            double re = 0, im = 0;
            for (int i = 0; i < 512; ++i) { const double ph = 2.0 * juce::MathConstants<double>::pi * 2.0 * k * i / 512.0; re += fr.wave[(size_t) i] * std::cos (ph); im += fr.wave[(size_t) i] * std::sin (ph); }
            a[(size_t) k - 1] = (float) std::sqrt (re * re + im * im); mx = std::max (mx, a[(size_t) k - 1]);
        }
        for (int k = 0; k < 64; ++k) fr.harm[(size_t) k] = 20.0f * std::log10 (std::max (1.0e-9f, a[(size_t) k] / mx));
        anim.push_back (std::move (fr));
    }
    animationStartMs = juce::Time::getMillisecondCounterHiRes();
}

bool OscEditor::handles (const sg::NodeSpec& s)
{
    if (s.editor == "osc") return true;
    // Modal already has a meaningful mini view, but lacked a full-size editor.
    // Reuse the shared oscilloscope and complete parameter panel for it.
    if (s.id == "modal" && s.cat == sg::Category::Osc && ! s.outs.empty()
        && s.outs[0].type == sg::SigType::Audio)
        return true;
    // every oscillator that has no editor of its own (and produces audio)
    return s.editor.empty() && (s.cat == sg::Category::Osc || s.cat == sg::Category::Spectral)
           && ! s.outs.empty() && s.outs[0].type == sg::SigType::Audio;
}

juce::Rectangle<int> OscEditor::sweepCell (int i) const
{
    const int n = juce::jmax (1, (int) sweep.size());
    auto a = sweepArea.withTrimmedTop (20);
    const int w = a.getWidth() / n;
    return juce::Rectangle<int> (a.getX() + i * w, a.getY(), w, a.getHeight()).reduced (3, 0);
}

bool OscEditor::open (int id)
{
    std::vector<ParamPanel::Group> groups;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (id);
        if (n == nullptr || ! (handles (n->node->spec) || n->node->spec.editor == "partials")) return false;
        nodeId = id;
        nodeType = juce::String (n->type);
        const auto& spec = n->node->spec;
        accent = categoryColour (spec.cat);
        auto idx = [&spec] (const char* nm) { for (int i = 0; i < (int) spec.params.size(); ++i) if (spec.params[(size_t) i].name == nm) return i; return -1; };
        auto grp = [&] (const char* t, std::initializer_list<const char*> names, juce::Colour c)
        {
            ParamPanel::Group g { t, {}, c };
            for (auto* nm : names) if (int i = idx (nm); i >= 0) g.params.push_back (i);
            if (! g.params.empty()) groups.push_back (g);
        };
        const juce::Colour cOsc (0xff5ee8d2), cShape (0xfffeca57), cMod (0xffb48ead), cAmp (0xffff7b72), cMisc (0xff7bdcff);
        const auto& t = n->type;
        sweepP = -1;
        sweep.clear();
        if (t == "spectral_osc")
        {
            title = "SPECTRAL OSC"; subtitle = "2048 partials, shaped in the spectrum and resynthesised band-limited";
            grp ("Oscillator", { "Tune", "Fine", "Level", "Note Reset", "Shape" }, cOsc);
            grp ("Spectral shape", { "Tilt", "Odd/Even", "Cutoff", "Resonance", "Slope" }, cShape);
            grp ("Comb & formant", { "Comb Dens", "Comb Depth", "Comb Phase", "Formant", "Formant Amt" }, cMod);
            grp ("Spectral warps", { "Warp 1", "Warp 1 Amt", "Warp 2", "Warp 2 Amt", "Mask Amt" }, cAmp);
            grp ("Mutator", { "Mutator", "Mutator Amt" }, cMod);
            grp ("Partials", { "Partials", "Harm Shift", "Phase Spread", "Update", "Source" }, cMisc);
        }
        else if (t == "additive")
        {
            title = "ADDITIVE"; subtitle = "Up to 2048 partials per frame with morphing, warps and direct drawing";
            grp ("Oscillator", { "Tune", "Fine", "Level", "Note Reset", "Morph A/B" }, cOsc);
            grp ("Spectral shape", { "Tilt", "Odd/Even", "Cutoff", "Resonance", "Slope" }, cShape);
            grp ("Comb & formant", { "Comb Dens", "Comb Depth", "Comb Phase", "Formant", "Formant Amt" }, cMod);
            grp ("Spectral warps", { "Warp 1", "Warp 1 Amt", "Warp 2", "Warp 2 Amt", "Mask Amt" }, cAmp);
            grp ("Partials", { "Partials", "Harm Shift", "Phase Spread", "Update" }, cMisc);
            grp ("Frame playback", { "Frame Playback", "Frame Time" }, cOsc);
        }
        else if (t == "phase_dist")
        {
            title = "PHASE DISTORTION"; subtitle = "A sine read through a bent phase curve. DCW sets the amount of bending.";
            grp ("Oscillator", { "Tune", "Fine", "Level", "Note Reset", "Wave Source" }, cOsc);
            grp ("Phase distortion", { "Wave 1", "Wave 2", "DCW", "Quality" }, cShape);
            grp ("Mutator 1", { "M1 Type", "M1 Ratio", "M1 Depth", "M1 Feedback", "M1 Window", "M1 Mix" }, cMod);
            grp ("Mutator 2", { "M2 Type", "M2 Ratio", "M2 Depth", "M2 Feedback", "M2 Window", "M2 Mix" }, cAmp);
        }
        else if (t == "complex_osc")
        {
            title = "COMPLEX OSC"; subtitle = "West-coast: wavefolding timbre, a modulation oscillator and a low-pass gate";
            grp ("Oscillator", { "Tune", "Fine", "Level", "Drift" }, cOsc);
            grp ("Timbre (wavefolder)", { "Shape", "Timbre", "Symmetry", "Order" }, cShape);
            grp ("Modulation oscillator", { "Mod Wave", "Mod Range", "Mod Ratio", "Mod Freq" }, cMod);
            grp ("Modulation", { "FM Index", "FM Type", "AM", "Timbre Mod", "Sync" }, cMod);
            grp ("Low-pass gate", { "LPG", "LPG Decay", "LPG Res" }, cAmp);
        }
        else if (t == "crossmod")
        {
            title = "CROSS MOD";
            subtitle = "Two oscillators with through-zero FM and phase modulation";
            grp ("Oscillator A", { "Wave A", "Tune", "Fine", "FM Amt", "FM Mode" }, cOsc);
            grp ("Oscillator B", { "Wave B", "Ratio B", "Detune B" }, cShape);
            grp ("Modulation routing", { "Mode", "Amount", "A to B", "B to A" }, cMod);
            grp ("Output and drawing", { "Mix A/B", "Level", "Draw Target" }, cMisc);
        }
        else if (t == "wavefolder_osc")
        {
            title = "WAVEFOLDER OSC"; subtitle = "2x / 4x oversampled sine core with voltage-controlled fold, symmetry and bias";
            grp ("Oscillator", { "Tune", "Fine", "Level", "Note Reset" }, cOsc);
            grp ("Wavefolder", { "Fold", "Symmetry", "Bias", "Mix", "Quality" }, cShape);
        }
        else
        {
            title = juce::String (spec.name).toUpperCase(); subtitle = juce::String (spec.help).upToFirstOccurrenceOf (".", false, false);
            grp ("Oscillator", { "Tune", "Fine", "Level", "Note Reset" }, cOsc);
        }
        // custom curve editor for modules with drawn curves
        auto* h = dynamic_cast<sg::CurveHost*> (n->node.get());
        curveHost = h != nullptr;
        curveSel.clear (juce::dontSendNotification);
        if (h)
        {
            for (int i = 0; i < h->numCurves(); ++i) curveSel.addItem (h->curveName (i), i + 1);
            curveIndex = 0;
            curveSel.setSelectedId (1, juce::dontSendNotification);
            curveEd.setCurve (h->getCurve (0));
            curveEd.setXLabel (h->xAxisLabel (0));
            curveEd.setBipolar (h->bipolarDisplay (0));
            curveEd.colour = accent;
        }
        // live harmonics of the playing voice (spectral oscillators report them)
        drawable = t == "spectral_osc" || t == "phase_dist" || t == "additive"
                || dynamic_cast<sg::DrawnWaveTarget*> (n->node.get()) != nullptr;
        if (auto* so = dynamic_cast<sg::SpectralOscBase*> (n->node.get()))
        {
            std::shared_ptr<sg::Node> keepAlive = n->node;
            scope.liveHarmonic = [keepAlive, so] (int k) { return so->uiHarmonic (k); };
        }
        else scope.liveHarmonic = nullptr;
        // v77 additive: draw at 4096 points (2047 partials) starting from the frame's own partials, so a stroke only
        // changes what it touches - the other partials (up to 2048) keep their exact values
        if (t == "additive")
        {
            scope.drawResolution = 4096;
            scope.seedCycle = [this]
            {
                const juce::ScopedLock sl2 (proc.patchLock);
                auto* nn = proc.patch.find (nodeId);
                auto* ad = nn ? dynamic_cast<sg::AdditiveNode*> (nn->node.get()) : nullptr;
                if (ad == nullptr) return std::vector<float>();
                int m = -1; for (int i = 0; i < nn->node->numParams(); ++i) if (nn->node->spec.params[(size_t) i].name == "Morph A/B") m = i;
                const int set = ad->nearestFrame (m >= 0 ? nn->node->p (m) : 0.0f);
                float pk = 1.0f;
                auto cyc = partialsToCycle (ad->getAmps (set), ad->getPhases (set), 4096, pk);
                if (pk < 1.0e-6f) { drawSeedPeak = 1.0f; return std::vector<float> (4096, 0.0f); }
                drawSeedPeak = pk;
                for (auto& v : cyc) v /= pk;
                return cyc;
            };
        }
        else { scope.drawResolution = 512; scope.seedCycle = nullptr; }
        if (auto* spectral = dynamic_cast<sg::SpectralOscNode*> (n->node.get()))
        {
            showPartials = true;
            lastPartial = -1;
            spectral->editorPartials (partialAmps, partialPhases);
            phaseTab.setToggleState (false, juce::dontSendNotification);
            partialPage.setSelectedId (1, juce::dontSendNotification);
            scope.drawResolution = 8192;
            scope.seedCycle = [this]
            {
                const juce::ScopedLock lock (proc.patchLock);
                const auto* entry = proc.patch.find (nodeId);
                auto* osc = entry ? dynamic_cast<sg::SpectralOscNode*> (entry->node.get()) : nullptr;
                if (!osc) return std::vector<float>();
                std::vector<float> amps, phases, cycle (8192);
                std::vector<std::complex<float>> scratch (cycle.size());
                osc->editorPartials (amps, phases);
                sg::FFT::get (8192).synthHarmonics (amps.data(), phases.data(), sg::kMaxPartials, cycle.data(), scratch.data());
                float peak = 1e-6f;
                for (const auto sample : cycle) peak = std::max (peak, std::abs (sample));
                for (auto& sample : cycle) sample /= peak;
                return cycle;
            };
        }
    }
    curveEd.setVisible (curveHost);
    scope.onDrawHarmonics = [this] (const std::vector<float>& h) { applyDrawnHarmonics (h, true); };
    curveSel.setVisible (curveHost);
    for (auto* b : { &drawBtn, &smoothBtn, &flatBtn, &libBtn }) b->setVisible (curveHost);
    sweepChoiceSig = ~0ull;
    sweep.clear();
    if (animating) setAnimate (false);
    setDrawOnScope (true);
    panel.setNode (id, groups, "osc edit");
    scope.colour = accent;
    scope.setNode (id);
    chooseSweep();
    sweepSig = 0;
    resized();
    scope.renderNow();
    renderSweep();
    repaint();
    return true;
}

bool OscEditor::renderSweep()
{
    if (sweepP < 0 || sweep.empty()) return false;
    std::string type; std::vector<float> params; sg::ExtraData extra; float tune = 0;
    uint64_t sig = 1469598103934665603ull;
    const int note = scope.getNote();
    {
        const juce::ScopedTryLock sl (proc.patchLock);
        if (! sl.isLocked()) return false;
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return false;
        type = n->type;
        int highlight = -1;
        const float current = n->node->p (sweepP);
        float nearest = 1.0e9f;
        for (int i = 0; i < (int) sweep.size(); ++i)
        {
            const float value = sweep[(size_t) i].value;
            const float distance = std::abs (value - current);
            if (distance < nearest && distance < 1.0e-3f + 0.02f * std::abs (value))
            {
                nearest = distance;
                highlight = i;
            }
        }
        if (highlight != highlightedSweep)
        {
            highlightedSweep = highlight;
            repaint (sweepArea);
        }
        if (animating || panel.isDragging()) return true;
        for (int i = 0; i < n->node->numParams(); ++i)
        {
            params.push_back (n->node->p (i));
            const auto& nm = n->node->spec.params[(size_t) i].name;
            if (nm == "Tune") tune += n->node->p (i);
            if (nm == "Fine") tune += n->node->p (i) * 0.01f;
            if (i == sweepP) continue;            // the swept control itself does not invalidate the strip
            float v = n->node->p (i); uint32_t u; std::memcpy (&u, &v, 4); sig = (sig ^ u) * 1099511628211ull;
        }
        sig ^= (uint64_t) note * 7919u;
        sig ^= (uint64_t) proc.patchVersion * 0x9e3779b97f4a7c15ull;
        if (sweepJob.valid())
        {
            if (sweepJob.wait_for (std::chrono::seconds (0)) != std::future_status::ready) return true;
            auto result = sweepJob.get();
            if (result.node == nodeId && result.param == sweepP && result.signature == sig)
            {
                sweep = std::move (result.frames);
                sweepSig = sig;
                repaint (sweepArea);
            }
        }
        if (sig == sweepSig) return true;
        n->node->saveExtra (extra);
    }
    sweepJob = std::async (std::launch::async,
        [result = SweepResult { sig, nodeId, sweepP, sweep }, type = std::move (type),
         params = std::move (params), extra = std::move (extra), note, tune]() mutable
        {
            OscRenderer renderer;
            for (auto& frame : result.frames)
            {
                params[(size_t) result.param] = frame.value;
                renderCycles (renderer, type, params, extra, note, tune, frame.wave, frame.peak);
            }
            return result;
        });
    return true;
}

void OscEditor::timerCallback()
{
    if (! isShowing()) return;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (proc.patch.find (nodeId) == nullptr) { if (onClose) onClose(); return; }
    }
    pushCurve();
    chooseSweep();
    if (animating && ! anim.empty())
    {
        if (auto node = animatedNode.lock())
        {
            const auto& spec = node->spec.params[(size_t) animatedParam];
            const double phase = std::fmod ((juce::Time::getMillisecondCounterHiRes() - animationStartMs) / 1600.0, 2.0);
            const float position = (float) (1.0 - std::abs (phase - 1.0));
            const auto& frame = anim[(size_t) std::round (position * (float) (anim.size() - 1))];
            const float current = node->p (animatedParam);
            if (current != lastSweepValue) originalSweepValue = current;
            node->setParam (animatedParam, spec.fromNorm (position));
            lastSweepValue = node->p (animatedParam);
            if (! frame.wave.empty() && ! frame.harm.empty())
                scope.showFrame (frame.wave, frame.harm, juce::String (spec.name) + " " + formatParam (spec, lastSweepValue));
        }
    }
    renderSweep();
}

void OscEditor::resized()
{
    auto r = getLocalBounds().reduced (12);
    topArea = r.removeFromTop (40);
    auto t = topArea;
    closeBtn.setBounds (t.removeFromRight (74).reduced (0, 6));
    t.removeFromRight (8);
    modulePresetsButton.setBounds (t.removeFromRight (120).reduced (0, 6));
    t.removeFromRight (6);
    auditionBtn.setBounds (t.removeFromRight (86).reduced (0, 6));
    t.removeFromRight (6);
    noteBox.setBounds (t.removeFromRight (150).reduced (0, 7));
    t.removeFromRight (6);
    layoutBtn.setBounds (t.removeFromRight (100).reduced (0, 6));
    t.removeFromRight (6);
    animBtn.setBounds (t.removeFromRight (84).reduced (0, 6));
    r.removeFromTop (6);
    routingArea = {};
    if (nodeType == "crossmod")
    {
        routingArea = r.removeFromTop (32);
        r.removeFromTop (8);
    }
    // parameters on the right (wide enough for 5 knobs per row) - or, for modules with only a few
    // parameters, in a strip across the bottom so the right side is not left empty
    const int pw = juce::jlimit (300, 520, r.getWidth() * 38 / 100);
    panel.cellW = juce::jmax (64, (pw - 12) / 5);
    if (panel.idealHeight (pw) < r.getHeight() * 45 / 100)
    {
        panel.cellW = 80;
        panel.setBounds (r.removeFromBottom (juce::jmin (r.getHeight() / 3, panel.idealHeight (r.getWidth()))));
        r.removeFromBottom (10);
    }
    else
    {
        panel.setBounds (r.removeFromRight (pw));
        r.removeFromRight (10);
    }
    sweepArea = sweep.empty() ? juce::Rectangle<int>() : r.removeFromBottom (juce::jlimit (90, 140, r.getHeight() / 5));
    if (! sweepArea.isEmpty()) r.removeFromBottom (8);
    const bool spectral = nodeType == "spectral_osc";
    const bool phaseDistortion = nodeType == "phase_dist";
    const bool adaaWarp = nodeType == "adaa_warp_osc";
    const bool partialMode = spectral && showPartials;
    warpCurveBtn.setVisible (spectral || phaseDistortion || adaaWarp);
    mutatorCurveBtn.setVisible (spectral || phaseDistortion || adaaWarp);
    warpCurveBtn.setButtonText (phaseDistortion ? "Mutator 1 Curve" : adaaWarp ? "Phase Warp" : "Custom Warp");
    mutatorCurveBtn.setButtonText (phaseDistortion ? "Mutator 2 Curve" : adaaWarp ? "Fold Shape" : "Mutator Curve");
    partialTab.setVisible (spectral);
    curvesTab.setVisible (spectral);
    partialTab.setToggleState (partialMode, juce::dontSendNotification);
    curvesTab.setToggleState (spectral && !partialMode, juce::dontSendNotification);
    phaseTab.setVisible (partialMode);
    partialPage.setVisible (partialMode);
    for (auto* control : { static_cast<juce::Component*> (&curveEd), static_cast<juce::Component*> (&curveSel),
                           static_cast<juce::Component*> (&drawBtn), static_cast<juce::Component*> (&smoothBtn),
                           static_cast<juce::Component*> (&flatBtn), static_cast<juce::Component*> (&libBtn) })
        control->setVisible (curveHost && !partialMode);
    if (spectral)
    {
        auto tabs = r.removeFromTop (30);
        partialTab.setBounds (tabs.removeFromLeft (82).reduced (1));
        curvesTab.setBounds (tabs.removeFromLeft (82).reduced (1));
        if (partialMode)
        {
            phaseTab.setBounds (tabs.removeFromRight (98).reduced (1));
            partialPage.setBounds (tabs.removeFromRight (128).reduced (1));
        }
        r.removeFromTop (4);
    }
    if (spectral || phaseDistortion || adaaWarp)
    {
        auto shortcuts = r.removeFromTop (27);
        warpCurveBtn.setBounds (shortcuts.removeFromLeft (122).reduced (1));
        mutatorCurveBtn.setBounds (shortcuts.removeFromLeft (122).reduced (1));
    }
    partialArea = partialPlot = {};
    if (partialMode)
    {
        partialArea = r.removeFromBottom (std::min (240, r.getHeight() * 55 / 100));
        partialPlot = partialArea.reduced (12, 8).withTrimmedTop (25).withTrimmedBottom (22);
        r.removeFromBottom (6);
    }
    if (curveHost && !partialMode)
    {
        curveArea = r.removeFromBottom (juce::jlimit (150, 280, r.getHeight() * 36 / 100));
        r.removeFromBottom (8);
        auto ca = curveArea;
        auto head = ca.removeFromTop (26);
        curveSel.setBounds (head.removeFromRight (juce::jmin (330, head.getWidth() / 3)).reduced (0, 1));
        head.removeFromRight (8);
        libBtn.setBounds (head.removeFromRight (70).reduced (0, 1));
        head.removeFromRight (4);
        flatBtn.setBounds (head.removeFromRight (64).reduced (0, 1));
        head.removeFromRight (4);
        smoothBtn.setBounds (head.removeFromRight (70).reduced (0, 1));
        head.removeFromRight (4);
        drawBtn.setBounds (head.removeFromRight (64).reduced (0, 1));
        ca.removeFromTop (2);
        curveEd.setBounds (ca);
    }
    else curveArea = {};
    scope.setBounds (r);
}

void OscEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    if (!partialPlot.isEmpty())
    {
        constexpr int perPage = 128;
        const int first = std::max (0, partialPage.getSelectedId() - 1) * perPage + 1;
        const bool phase = phaseTab.getToggleState();
        const auto bounds = partialPlot.toFloat();
        const float bar = bounds.getWidth() / perPage;
        const float baseline = phase ? bounds.getCentreY() : bounds.getBottom();
        g.setColour (col::panel);
        g.fillRoundedRectangle (partialArea.toFloat(), 8.0f);
        g.setColour (col::outline);
        for (int step = 0; step <= 4; ++step)
            g.drawHorizontalLine (partialPlot.getY() + partialPlot.getHeight() * step / 4, bounds.getX(), bounds.getRight());
        const auto& values = phase ? partialPhases : partialAmps;
        for (int k = 0; k < perPage && size_t (first + k) < values.size(); ++k)
        {
            const float value = values[size_t (first + k)];
            const float y = baseline - value * bounds.getHeight() / (phase ? 2 * sg::kPi : 1);
            g.setColour (first + k == lastPartial ? col::text : accent.withAlpha (0.78f));
            if (std::abs (baseline - y) > 0.2f)
                g.fillRect (bounds.getX() + k * bar, std::min (baseline, y), std::max (0.5f, bar * 0.78f), std::abs (baseline - y));
        }
        g.setFont (uiFont (13, true));
        g.setColour (col::text);
        g.drawText (phase ? "PARTIAL PHASE  ±180°" : "PARTIAL LEVEL  0–100%",
                    partialArea.reduced (12, 5).removeFromTop (20), juce::Justification::centredLeft);
        g.setFont (uiFont (11));
        g.setColour (col::textDim);
        auto footer = partialArea.reduced (12, 4).removeFromBottom (18);
        g.drawText ("H" + juce::String (first), footer, juce::Justification::centredLeft);
        g.drawText ("H" + juce::String (first + perPage - 1), footer, juce::Justification::centredRight);
        if (lastPartial >= first && lastPartial < first + perPage && size_t (lastPartial) < values.size())
            g.drawText ("H" + juce::String (lastPartial) + "  " + (phase ? juce::String (values[size_t (lastPartial)] * 180.0f / sg::kPi, 1) + "°"
                : juce::String (values[size_t (lastPartial)] * 100.0f, 1) + "%"), footer, juce::Justification::centred);
    }
    auto t = topArea;
    g.setColour (accent); g.setFont (uiFont (19.0f, true));
    g.drawText (title, t.removeFromLeft (260), juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (12.0f));
    g.drawText (subtitle, t.withTrimmedRight (460), juce::Justification::centredLeft, true);
    if (! routingArea.isEmpty() && g.getClipBounds().intersects (routingArea))
    {
        int mode = 0;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (const auto* n = proc.patch.find (nodeId); n != nullptr && n->type == "crossmod")
                mode = n->node->pi (7);
        }
        static constexpr const char* routes[] {
            "A > B   |   Through-zero FM", "A < B   |   Through-zero FM",
            "A <> B   |   Through-zero FM", "A <> B   |   Phase modulation",
            "A x B   |   Ring modulation", "A x B   |   Unipolar AM",
            "A > B   |   Hard sync", "A > B   |   Hard sync + through-zero FM"
        };
        g.setColour (col::panel);
        g.fillRoundedRectangle (routingArea.toFloat(), 6.0f);
        auto row = routingArea.reduced (10, 0);
        g.setFont (uiFont (12.0f, true));
        g.setColour (juce::Colour (0xff5ee8d2));
        g.drawText ("OSCILLATOR A", row.removeFromLeft (110), juce::Justification::centredLeft);
        g.setColour (juce::Colour (0xfffeca57));
        g.drawText ("OSCILLATOR B", row.removeFromRight (110), juce::Justification::centredRight);
        g.setColour (accent);
        g.drawText (routes[juce::jlimit (0, 7, mode)], row, juce::Justification::centred, true);
    }
    if (! curveArea.isEmpty())
    {
        g.setColour (accent); g.setFont (uiFont (11.0f, true));
        g.drawText (curveEd.freehand ? "CUSTOM EDITOR  -  DRAW: paint the curve with the mouse"
                                     : "CUSTOM EDITOR  -  drag points, double-click adds / deletes, or press Draw",
                    curveArea.withHeight (26).withTrimmedRight (curveArea.getWidth() / 3 + 230), juce::Justification::centredLeft, true);
    }
    if (sweepArea.isEmpty() || ! g.getClipBounds().intersects (sweepArea)) return;
    g.setColour (col::panel); g.fillRoundedRectangle (sweepArea.toFloat(), 6.0f);
    g.setColour (accent); g.setFont (uiFont (11.0f, true));
    g.drawText ("SWEEP  -  " + sweepName + " at five settings (click one to use it, Animate plays it as a morph)", sweepArea.reduced (10, 3).removeFromTop (16), juce::Justification::centredLeft);
    for (int i = 0; i < (int) sweep.size(); ++i)
    {
        const auto& th = sweep[(size_t) i];
        auto c = sweepCell (i).toFloat();
        const bool on = i == highlightedSweep;
        g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (c, 4.0f);
        g.setColour (on ? accent : col::outline); g.drawRoundedRectangle (c.reduced (0.5f), 4.0f, on ? 2.0f : 1.0f);
        auto wr = c.reduced (6.0f, 4.0f);
        auto lab = wr.removeFromBottom (13.0f);
        g.setColour (on ? accent : col::textDim); g.setFont (uiFont (10.0f, on));
        g.drawText (th.label, lab, juce::Justification::centred, true);
        if (th.wave.empty() || th.peak <= 1.0e-6f) continue;
        juce::Path p;
        for (int k = 0; k < (int) th.wave.size(); k += 2)
        {
            const float x = wr.getX() + wr.getWidth() * (float) k / (float) (th.wave.size() - 1);
            const float y = wr.getCentreY() - th.wave[(size_t) k] * wr.getHeight() * 0.44f;
            if (k == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        g.setColour (accent.withAlpha (0.85f)); g.strokePath (p, juce::PathStrokeType (1.4f));
    }
}

void OscEditor::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isLeftButtonDown() && partialPlot.contains (e.getPosition()))
    {
        if (animating) setAnimate (false);
        const juce::ScopedLock lock (proc.patchLock);
        const auto* entry = proc.patch.find (nodeId);
        auto* osc = entry ? dynamic_cast<sg::SpectralOscNode*> (entry->node.get()) : nullptr;
        if (!osc) return;
        osc->editorPartials (partialAmps, partialPhases);
        proc.pushUndo ("Edit spectral partials");
        drawingPartials = true;
        lastPartial = -1;
        editPartialAt (e.getPosition());
        return;
    }
    for (int i = 0; i < (int) sweep.size(); ++i)
        if (sweepCell (i).contains (e.getPosition()))
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId))
            {
                proc.pushUndo ("osc edit");
                n->node->setParam (sweepP, sweep[(size_t) i].value);
                ++proc.patchVersion;
            }
            scope.invalidate();
            repaint();
            return;
        }
}
void OscEditor::editPartialAt (juce::Point<int> point)
{
    constexpr int perPage = 128;
    const int first = std::max (0, partialPage.getSelectedId() - 1) * perPage + 1;
    const int harmonic = first + juce::jlimit (0, perPage - 1, (point.x - partialPlot.getX()) * perPage / partialPlot.getWidth());
    const float y = juce::jlimit (0.0f, 1.0f, float (partialPlot.getBottom() - point.y) / float (partialPlot.getHeight()));
    const bool phase = phaseTab.getToggleState();
    const float value = phase ? (2.0f * y - 1.0f) * sg::kPi : y;
    auto& target = phase ? partialPhases : partialAmps;
    if (lastPartial >= first && lastPartial != harmonic)
    {
        const int steps = std::abs (harmonic - lastPartial);
        const int direction = harmonic > lastPartial ? 1 : -1;
        for (int i = 1; i < steps; ++i)
            target[size_t (lastPartial + i * direction)] = lastPartialValue + (value - lastPartialValue) * float (i) / float (steps);
    }
    target[size_t (harmonic)] = value;
    lastPartial = harmonic;
    lastPartialValue = value;
    repaint (partialArea);
}

void OscEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (drawingPartials && !partialPlot.isEmpty()) editPartialAt (e.getPosition());
}

void OscEditor::mouseUp (const juce::MouseEvent&)
{
    if (!drawingPartials) return;
    drawingPartials = false;
    {
        const juce::ScopedLock lock (proc.patchLock);
        const auto* entry = proc.patch.find (nodeId);
        if (auto* osc = entry ? dynamic_cast<sg::SpectralOscNode*> (entry->node.get()) : nullptr)
        {
            osc->setDrawnPartials (partialAmps, partialPhases);
            osc->setParam (osc->sourceParam, 1.0f);
            ++proc.patchVersion;
        }
    }
    proc.finishUndoEdit();
    scope.invalidate();
    sweepSig = 0;
    repaint (partialArea);
}

void OscEditor::refreshPartials()
{
    if (nodeType != "spectral_osc" || drawingPartials) return;
    const juce::ScopedLock lock (proc.patchLock);
    const auto* entry = proc.patch.find (nodeId);
    if (auto* osc = entry ? dynamic_cast<sg::SpectralOscNode*> (entry->node.get()) : nullptr)
    {
        osc->editorPartials (partialAmps, partialPhases);
        repaint (partialArea);
    }
}
} // namespace sgui
