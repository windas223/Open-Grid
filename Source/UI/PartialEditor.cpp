// =============================================================================
//  Spectra Grid - additive partial editor
// =============================================================================
#include "PartialEditor.h"
#include "../Core/SGSpectralNodes.h"

namespace sgui
{
static constexpr int kP = sg::kMaxPartials;

PartialEditor::PartialEditor (SpectraGridProcessor& p) : proc (p), scope (p), warpPanel (p)
{
    addAndMakeVisible (scope);
    // v76 tabs: Partials | Warp | Curves
    for (auto* b : { &tabPartials, &tabWarp, &tabCurves }) { addAndMakeVisible (b); b->setClickingTogglesState (false); }
    tabPartials.setToggleState (true, juce::dontSendNotification);
    tabPartials.setConnectedEdges (juce::Button::ConnectedOnRight);
    tabWarp.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    tabCurves.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &tabPartials, &tabWarp, &tabCurves })
    {
        b->setColour (juce::TextButton::buttonOnColourId, categoryColour (sg::Category::Spectral).withAlpha (0.28f));
        b->setColour (juce::TextButton::textColourOnId, col::text);
        b->setColour (juce::TextButton::textColourOffId, col::textDim);
    }
    for (auto* b : { &setA, &setB })
    {
        b->setColour (juce::TextButton::buttonOnColourId, categoryColour (sg::Category::Spectral).withAlpha (0.28f));
        b->setColour (juce::TextButton::textColourOnId, col::text);
    }
    setA.setConnectedEdges (juce::Button::ConnectedOnRight);
    setB.setConnectedEdges (juce::Button::ConnectedOnLeft);
    setA.setTooltip ("Edit the start frame (Morph 0)");
    setB.setTooltip ("Edit the end frame (Morph 1)");
    presetBtn.setTooltip ("Fill the frame with a classic spectrum");
    opsBtn.setTooltip ("Normalize, smooth, tilt, copy and swap frames, shift partials...");
    scaleBtn.setTooltip ("Amplitude axis: linear or decibels");
    otherBtn.setTooltip ("Show the other end frame faintly behind this one");
    frameBtn.setTooltip ("Pick an in-between frame, add or remove frames, frame playback");
    tabPartials.onClick = [this] { setTab (0); };
    tabWarp.onClick = [this] { setTab (1); };
    tabCurves.onClick = [this] { setTab (2); };
    addAndMakeVisible (customWarpBtn);
    customWarpBtn.onClick = [this] { setTab (2); selectCurve (1); };
    tabWarp.setTooltip ("Spectral warps (Warp 1 / 2 incl. the drawn Custom map), mask amount, spectral shape, comb and formant");
    tabCurves.setTooltip ("Draw the spectral mask and the custom spectral warp map");
    addChildComponent (warpPanel);
    warpPanel.onChange = [this] (int) { scope.invalidate(); };
    for (auto* c : std::initializer_list<juce::Component*> { &curveEd, &curveSel, &curveDrawBtn, &curveSmoothBtn, &curveResetBtn }) addChildComponent (c);
    curveEd.colour = categoryColour (sg::Category::Spectral);
    curveEd.onChange = [this] { curveDirty = true; scope.invalidate(); };
    curveSel.onChange = [this] { selectCurve (juce::jmax (0, curveSel.getSelectedId() - 1)); };
    curveDrawBtn.setClickingTogglesState (true);
    curveDrawBtn.setTooltip ("Draw: paint the curve freehand (off = drag points, double-click adds / deletes)");
    curveDrawBtn.onClick = [this] { curveEd.freehand = curveDrawBtn.getToggleState(); };
    curveSmoothBtn.setTooltip ("Smooth a freehand drawing");
    curveSmoothBtn.onClick = [this] { curveEd.smoothDrawing(); };
    curveResetBtn.setTooltip ("Reset this curve (mask: everything open; warp map: straight line)");
    curveResetBtn.onClick = [this]
    {
        proc.pushUndo ("reset curve");
        sg::Curve c; c.pts = { { 0.0f, curveIndex == 0 ? 1.0f : 0.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
        curveEd.setCurve (c); curveDirty = true; scope.invalidate();
    };
    addAndMakeVisible (warpsBtn);
    warpsBtn.setTooltip ("Open the oscillator editor to draw the wave or its harmonics straight on the oscilloscope "
                         "(warps and curves are the Warp and Curves tabs here)");
    warpsBtn.onClick = [this] { publish(); if (onOpenWarps) onOpenWarps (nodeId); };
    addAndMakeVisible (scopeBtn);
    scopeBtn.setClickingTogglesState (true);
    scopeBtn.setToggleState (true, juce::dontSendNotification);
    scopeBtn.setButtonText ("Hide preview");
    scopeBtn.setTooltip ("Show or hide the oscilloscope and harmonic spectrum of the drawn partials");
    scopeBtn.onClick = [this]
    {
        showScope = scopeBtn.getToggleState();
        scopeBtn.setButtonText (showScope ? "Hide preview" : "Show preview");
        scope.setVisible (showScope); bandLabel.setVisible (showScope);
        resized(); repaint();
    };
    scope.colour = categoryColour (sg::Category::Spectral);
    for (int s = 0; s < 2; ++s) { amps[s].assign (kP + 1, 0.0f); phases[s].assign (kP + 1, 0.0f); }
    for (auto* b : { &setA, &setB, &presetBtn, &opsBtn, &scaleBtn, &otherBtn, &closeBtn }) addAndMakeVisible (b);
    setA.setClickingTogglesState (false); setB.setClickingTogglesState (false);
    setA.onClick = [this] { selectFrame (0); };
    setB.onClick = [this] { selectFrame (1); };
    setA.setToggleState (true, juce::dontSendNotification);
    addAndMakeVisible (frameBtn);
    addAndMakeVisible (morph);
    addAndMakeVisible (notePicker);
    addAndMakeVisible (bandLabel);
    frameBtn.onClick = [this] { showFrameMenu(); };
    morph.setRange (0.0, 1.0);
    morph.setNumDecimalPlacesToDisplay (3);
    morph.setTooltip ("Morph position through the harmonic frames");
    morph.onDragStart = [this] { morphDragged = true; proc.pushUndo ("Harmonic morph"); };
    morph.onDragEnd = [this] { morphDragged = false; };
    morph.onValueChange = [this]
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* node = proc.patch.find (nodeId))
        {
            if (! morphDragged) proc.pushUndo ("Harmonic morph");
            node->node->setParam (4, (float) morph.getValue());
            scope.invalidate();
        }
    };
    for (int note = 0; note <= 96; note += 12)
        notePicker.addItem ("Preview " + juce::MidiMessage::getMidiNoteName (note, true, true, 4), note + 1);
    notePicker.setSelectedId (scope.getNote() + 1, juce::dontSendNotification);
    notePicker.onChange = [this] { if (notePicker.getSelectedId() > 0) scope.setNote (notePicker.getSelectedId() - 1); };
    bandLabel.setFont (uiFont (11.0f));
    bandLabel.setColour (juce::Label::textColourId, col::textDim);
    scaleBtn.onClick = [this] { dbScale = ! dbScale; scaleBtn.setButtonText (dbScale ? "dB" : "Linear"); repaint(); };
    otherBtn.setToggleState (true, juce::dontSendNotification);
    otherBtn.setButtonText ("Other frame");
    otherBtn.onClick = [this] { showOther = ! showOther; otherBtn.setToggleState (showOther, juce::dontSendNotification); repaint(); };
    closeBtn.onClick = [this] { publish(); pushCurve(); if (onClose) onClose(); };

    presetBtn.onClick = [this]
    {
        juce::PopupMenu m;
        const char* names[] = { "Saw", "Square", "Triangle", "Sine", "Organ", "Buzz (1/sqrt k)", "Hollow", "Random", "Formant 'A'", "Comb", "Odd Bell", "Clear" };
        for (int i = 0; i < 12; ++i) m.addItem (i + 1, names[i]);
        juce::Component::SafePointer<PartialEditor> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presetBtn), [safe] (int r) { if (safe && r > 0) safe->applyPreset (r); });
    };
    opsBtn.onClick = [this]
    {
        juce::PopupMenu m;
        const char* names[] = { "Normalize", "Smooth", "Invert (view)", "Odd only", "Even only", "Tilt down (x 1/k)", "Tilt up (x sqrt k)",
                                "Randomize phases", "Reset phases", "Copy A > B", "Copy B > A", "Swap A / B", "Shift up", "Shift down",
                                "Keep every 2nd", "Mirror (view)", "Randomize amplitudes" };
        for (int i = 0; i < 17; ++i) { m.addItem (i + 1, names[i]); if (i == 6 || i == 8 || i == 11 || i == 13) m.addSeparator(); }
        juce::Component::SafePointer<PartialEditor> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (opsBtn), [safe] (int r) { if (safe && r > 0) safe->applyOp (r); });
    };

    addAndMakeVisible (zoomSlider);
    zoomSlider.setRange (std::log2 (8.0), std::log2 ((double) kP), 0.0);
    zoomSlider.setValue (std::log2 (64.0), juce::dontSendNotification);
    zoomSlider.onValueChange = [this]
    {
        viewCount = juce::jlimit (8, kP, (int) std::lround (std::exp2 (zoomSlider.getValue())));
        viewStart = juce::jlimit (1, kP - viewCount + 1, viewStart);
        scroll.setCurrentRange (viewStart - 1, viewCount, juce::dontSendNotification);
        zoomLabel.setText ("Partials " + juce::String (viewStart) + "-" + juce::String (viewStart + viewCount - 1) + " of 2048", juce::dontSendNotification);
        repaint();
    };
    addAndMakeVisible (zoomLabel);
    zoomLabel.setFont (uiFont (12.0f));
    addAndMakeVisible (scroll);
    scroll.setRangeLimits (0, kP);
    scroll.setCurrentRange (0, viewCount);
    scroll.addListener (&scrollListener);
    zoomSlider.onValueChange();
    setWantsKeyboardFocus (true);
    startTimerHz (30);
}

PartialEditor::~PartialEditor() { scroll.removeListener (&scrollListener); stopTimer(); }

void PartialEditor::setNode (int id)
{
    dirty = bothEndpointsDirty = false;
    pushCurve();
    nodeId = id;
    pullFromNode();
    scope.setNode (id);
    // Warp tab: the spectral warp / shaping controls; Curves tab: the drawn curves this module uses
    std::vector<ParamPanel::Group> groups;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (id))
        {
            auto idx = [n] (const char* nm) { for (int i = 0; i < n->node->numParams(); ++i) if (n->node->spec.params[(size_t) i].name == nm) return i; return -1; };
            auto grp = [&] (const char* t, std::initializer_list<const char*> names, juce::Colour c)
            { ParamPanel::Group g { t, {}, c }; for (auto* nm : names) if (int i = idx (nm); i >= 0) g.params.push_back (i); if (! g.params.empty()) groups.push_back (g); };
            grp ("Spectral warps", { "Warp 1", "Warp 1 Amt", "Warp 2", "Warp 2 Amt", "Mask Amt" }, juce::Colour (0xffff7b72));
            grp ("Spectral shape", { "Tilt", "Odd/Even", "Cutoff", "Resonance", "Slope" }, juce::Colour (0xfffeca57));
            grp ("Comb & formant", { "Comb Dens", "Comb Depth", "Comb Phase", "Formant", "Formant Amt" }, juce::Colour (0xffb48ead));
            grp ("Partials", { "Partials", "Harm Shift", "Phase Spread" }, juce::Colour (0xff7bdcff));
            ParamPanel::Group hidden { "__hidden__", {}, {} };           // everything else stays on the module face
            for (int i = 0; i < n->node->numParams(); ++i)
            {
                bool used = false;
                for (auto& g : groups) for (int q : g.params) used = used || q == i;
                if (! used) hidden.params.push_back (i);
            }
            groups.push_back (hidden);
            curveSel.clear (juce::dontSendNotification);
            if (auto* h = dynamic_cast<sg::CurveHost*> (n->node.get()))
            {
                const bool hasMutator = idx ("Mutator") >= 0;              // the additive has no mutator: its curve is not offered
                for (int i = 0; i < h->numCurves(); ++i)
                    if (i < 2 || hasMutator) curveSel.addItem (h->curveName (i), i + 1);
            }
        }
    }
    warpPanel.setNode (id, groups, "additive warp");
    curveIndex = -1;
    selectCurve (0);
    setTab (tab);
    repaint();
}

void PartialEditor::setTab (int t)
{
    if (t != tab) { publish(); pushCurve(); }
    tab = juce::jlimit (0, 2, t);
    tabPartials.setToggleState (tab == 0, juce::dontSendNotification);
    tabWarp.setToggleState (tab == 1, juce::dontSendNotification);
    tabCurves.setToggleState (tab == 2, juce::dontSendNotification);
    const bool partials = tab == 0;
    for (auto* c : std::initializer_list<juce::Component*> { &setA, &setB, &frameBtn, &morph, &presetBtn, &opsBtn, &scaleBtn, &otherBtn, &zoomSlider, &zoomLabel, &scroll })
        c->setVisible (partials);
    warpPanel.setVisible (tab == 1);
    for (auto* c : std::initializer_list<juce::Component*> { &curveEd, &curveSel, &curveDrawBtn, &curveSmoothBtn, &curveResetBtn }) c->setVisible (tab == 2);
    hoverK = -1;
    resized();
    repaint();
}

void PartialEditor::selectCurve (int i)
{
    pushCurve();
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* h = n ? dynamic_cast<sg::CurveHost*> (n->node.get()) : nullptr;
    if (h == nullptr || curveSel.getNumItems() == 0) return;
    curveIndex = juce::jlimit (0, curveSel.getNumItems() - 1, i);
    curveSel.setSelectedId (curveIndex + 1, juce::dontSendNotification);
    curveEd.setCurve (h->getCurve (curveIndex));
    curveEd.setXLabel (h->xAxisLabel (curveIndex));
    curveEd.setBipolar (h->bipolarDisplay (curveIndex));
}

void PartialEditor::pushCurve()
{
    if (! curveDirty || curveIndex < 0) return;
    curveDirty = false;
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* h = n ? dynamic_cast<sg::CurveHost*> (n->node.get()) : nullptr;
    if (h == nullptr) return;
    h->setCurve (curveIndex, curveEd.getCurve());
    // drawing switches on what uses the curve (same rule as the oscillator editor)
    auto idx = [n] (const char* nm) { for (int i = 0; i < n->node->numParams(); ++i) if (n->node->spec.params[(size_t) i].name == nm) return i; return -1; };
    if (curveIndex == 1 && idx ("Warp 1") >= 0)
    {
        const int w1 = idx ("Warp 1"), w2 = idx ("Warp 2");
        const bool second = n->node->pi (w1) != sg::spwarp::Custom && w2 >= 0 && n->node->pi (w2) == sg::spwarp::Custom;
        const int slot = second ? w2 : w1;
        const int amount = idx (second ? "Warp 2 Amt" : "Warp 1 Amt");
        const bool activating = n->node->pi (slot) != sg::spwarp::Custom;
        if (activating) n->node->setParam (slot, float (sg::spwarp::Custom));
        if (amount >= 0 && (activating || n->node->p (amount) <= 0.001f)) n->node->setParam (amount, 1.0f);
    }
    else if (curveIndex == 0) { if (int m = idx ("Mask Amt"); m >= 0 && n->node->p (m) < 0.01f) n->node->setParam (m, 1.0f); }
    ++proc.patchVersion;
    scope.invalidate();
}

juce::Rectangle<int> PartialEditor::tabArea() const
{
    return contentR.reduced (10);
}

void PartialEditor::pullFromNode()
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (! n) return;
    if (auto* a = dynamic_cast<sg::AdditiveNode*> (n->node.get()))
    {
        amps.resize ((size_t) a->frameCount());
        phases.resize (amps.size());
        for (int s = 0; s < a->frameCount(); ++s) { amps[s] = a->getAmps (s); phases[s] = a->getPhases (s); }
        selectFrame (std::clamp (set, 0, a->frameCount() - 1));
    }
}

void PartialEditor::selectFrame (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) amps.size())) return;
    if (index != set) publish();
    set = index;
    setA.setToggleState (index == 0, juce::dontSendNotification);
    setB.setToggleState (index == 1, juce::dontSendNotification);
    frameBtn.setButtonText (index < 2 ? juce::String ("Frames - ") + (index == 0 ? "A" : "B")
                                     : "Frames - " + juce::String (index - 1));
    repaint();
}

void PartialEditor::showFrameMenu()
{
    juce::PopupMenu menu;
    menu.addItem (1, "Add frame before B", (int) amps.size() < sg::AdditiveNode::maxFrames);
    menu.addItem (2, "Remove selected frame", set >= 2);
    menu.addItem (3, "Hear selected frame in Manual mode");
    juce::PopupMenu playback;
    const char* modes[] { "Manual", "One Shot", "Loop" };
    for (int i = 0; i < 3; ++i) playback.addItem (4 + i, modes[i]);
    menu.addSubMenu ("Frame playback", playback);
    menu.addSeparator();
    menu.addItem (10, "A - 0%", true, set == 0);
    for (int i = 2; i < (int) amps.size(); ++i)
        menu.addItem (10 + i, "Frame " + juce::String (i - 1) + " - "
            + juce::String (100.0 * (i - 1) / ((double) amps.size() - 1.0), 0) + "%", true, set == i);
    menu.addItem (11, "B - 100%", true, set == 1);
    juce::Component::SafePointer<PartialEditor> safe (this);
    const int id = nodeId;
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (frameBtn), [safe, id] (int action)
    {
        if (! safe || action == 0 || safe->nodeId != id) return;
        if (action >= 10) { safe->selectFrame (action - 10); return; }
        safe->publish();
        const juce::ScopedLock lock (safe->proc.patchLock);
        auto* node = safe->proc.patch.find (id);
        auto* a = node ? dynamic_cast<sg::AdditiveNode*> (node->node.get()) : nullptr;
        if (! a) return;
        if (action >= 3)
        {
            safe->proc.pushUndo (action == 3 ? "Move morph to frame" : "Frame playback");
            for (int i = 0; i < a->numParams(); ++i)
                if (a->spec.params[(size_t) i].name == "Frame Playback")
                    a->setParam (i, action == 3 ? 0.0f : (float) (action - 4));
            if (action == 3)
            {
                const float position = a->framePosition (safe->set);
                a->setParam (4, position);
                safe->morph.setValue (position, juce::dontSendNotification);
            }
            safe->scope.invalidate();
            return;
        }
        safe->proc.pushUndo (action == 1 ? "Add harmonic frame" : "Remove harmonic frame");
        const int target = action == 1 ? a->insertFrame() : 0;
        if (action == 2) a->removeFrame (safe->set);
        safe->pullFromNode();
        safe->selectFrame (std::max (0, target));
        safe->scope.invalidate();
    });
}

void PartialEditor::publish()
{
    if (! dirty) return;
    dirty = false;
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (! n) return;
    if (auto* a = dynamic_cast<sg::AdditiveNode*> (n->node.get()))
    {
        if (bothEndpointsDirty)
            for (int s = 0; s < 2; ++s) a->setPartials (s, amps[s], phases[s]);
        else a->setPartials (set, amps[set], phases[set]);
    }
    bothEndpointsDirty = false;
    scope.invalidate();
}

void PartialEditor::timerCallback()
{
    if (! isShowing()) return;
    publish();
    if (! curveEd.isMouseButtonDown()) pushCurve();
    const juce::ScopedLock sl (proc.patchLock);
    auto* node = proc.patch.find (nodeId);
    if (! node) { if (onClose) onClose(); return; }
    if (! morphDragged) morph.setValue (node->node->p (4), juce::dontSendNotification);
    const float pitch = (float) scope.getNote() + node->node->p (0) + node->node->p (1) * 0.01f;
    const int cap = std::clamp ((int) (23040.0f / std::max (sg::pitchToFreq (pitch), 1.0f)), 1, kP);
    const int limit = std::min (cap, node->node->pi (15));
    if (limit != previewLimit) { previewLimit = limit; repaint(); }
    bandLabel.setText ("48 kHz preview - harmonics 1-" + juce::String (limit), juce::dontSendNotification);
}

//------------------------------------------------------------------------------
juce::Rectangle<int> PartialEditor::scopeArea() const
{
    if (! showScope || previewR.isEmpty()) return {};
    return previewR.reduced (8).withTrimmedTop (40);          // card title + band info above the scope
}

juce::Rectangle<float> PartialEditor::ampArea() const
{
    // inside the content card: room for the lane names (left), the lane header (top) and the partial numbers +
    // scroll bar (bottom)
    auto r = contentR.toFloat().reduced (10.0f);
    r.removeFromTop (30.0f);                                   // lane header: "AMPLITUDE" + visible range + zoom
    r.removeFromLeft (40.0f);
    r.removeFromBottom (34.0f);                                // numbers + scroll bar
    return r.removeFromTop (r.getHeight() * 0.68f).withTrimmedBottom (10.0f);
}

juce::Rectangle<float> PartialEditor::phaseArea() const
{
    auto a = ampArea();
    auto r = contentR.toFloat().reduced (10.0f);
    r.removeFromBottom (34.0f);
    return juce::Rectangle<float> (a.getX(), a.getBottom() + 22.0f, a.getWidth(), juce::jmax (20.0f, r.getBottom() - a.getBottom() - 22.0f));
}

int PartialEditor::partialAt (float x) const
{
    const auto a = ampArea();
    const int k = viewStart + (int) std::floor ((x - a.getX()) / a.getWidth() * (float) viewCount);
    return juce::jlimit (1, kP, k);
}

float PartialEditor::xForPartial (int k) const
{
    const auto a = ampArea();
    return a.getX() + (float) (k - viewStart) / (float) viewCount * a.getWidth();
}

float PartialEditor::ampToY (float v, juce::Rectangle<float> r) const
{
    float t = v;
    if (dbScale) t = v <= 1e-4f ? 0.0f : juce::jlimit (0.0f, 1.0f, 1.0f + sg::gainToDb (v) / 72.0f);
    return r.getBottom() - t * r.getHeight();
}

float PartialEditor::yToAmp (float y, juce::Rectangle<float> r) const
{
    const float t = juce::jlimit (0.0f, 1.0f, (r.getBottom() - y) / r.getHeight());
    if (dbScale) return t <= 0.001f ? 0.0f : sg::dbToGain ((t - 1.0f) * 72.0f);
    return t;
}

void PartialEditor::setValue (bool phaseLane, int k, float v)
{
    if (k < 1 || k > kP) return;
    if (phaseLane) phases[set][(size_t) k] = juce::jlimit (0.0f, 1.0f, v);
    else amps[set][(size_t) k] = juce::jlimit (0.0f, 1.0f, v);
    dirty = true;
}

void PartialEditor::drawLine (bool phaseLane, int k0, float v0, int k1, float v1)
{
    if (k0 > k1) { std::swap (k0, k1); std::swap (v0, v1); }
    for (int k = k0; k <= k1; ++k)
    {
        const float t = k1 == k0 ? 1.0f : (float) (k - k0) / (float) (k1 - k0);
        setValue (phaseLane, k, v0 + (v1 - v0) * t);
    }
}

//------------------------------------------------------------------------------
void PartialEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    const auto accent = categoryColour (sg::Category::Spectral);
    {   // header
        auto h = headerR.withTrimmedRight (310);
        g.setColour (accent); g.setFont (uiFont (19.0f, true));
        g.drawText ("ADDITIVE", h.removeFromLeft (130), juce::Justification::centredLeft);
        g.setColour (col::textDim); g.setFont (uiFont (12.0f));
        g.drawText (tab == 0 ? "Draw up to 2048 partials per frame and morph between the frames"
                  : tab == 1 ? "Spectral warps and shaping applied to the drawn partials"
                             : "Drawn curves: spectral mask and custom warp map", h, juce::Justification::centredLeft, true);
    }
    // tab strip underline
    g.setColour (col::outline); g.fillRect (tabBarR.withTop (tabBarR.getBottom() - 1));
    if (auto* on = tab == 0 ? &tabPartials : tab == 1 ? &tabWarp : &tabCurves)
    { g.setColour (accent); g.fillRect (on->getBounds().withTop (tabBarR.getBottom() - 3).withHeight (3)); }
    // tool bar group labels
    g.setColour (col::textDim); g.setFont (uiFont (10.5f, true));
    const std::pair<juce::Rectangle<int>, const char*> labels[] { { lblFrame, "FRAME" }, { lblMorph, "MORPH" }, { lblEdit, "EDIT" }, { lblView, "VIEW" } };
    for (const auto& l : labels)
        if (! l.first.isEmpty()) g.drawText (l.second, l.first, juce::Justification::centredLeft);
    // cards
    auto card = [&] (juce::Rectangle<int> rc)
    {
        if (rc.isEmpty()) return;
        g.setColour (col::panel.withAlpha (0.55f)); g.fillRoundedRectangle (rc.toFloat(), 6.0f);
        g.setColour (col::outline); g.drawRoundedRectangle (rc.toFloat().reduced (0.5f), 6.0f, 1.0f);
    };
    card (contentR);
    if (showScope)
    {
        card (previewR);
        g.setColour (col::textDim); g.setFont (uiFont (10.5f, true));
        g.drawText ("SOUND PREVIEW", previewR.reduced (10, 8).removeFromTop (16), juce::Justification::centredLeft);
    }
    // status bar: hover read-out (left) and the mouse help (right) never overlap
    {
        auto st = statusR;
        g.setColour (col::outline.withAlpha (0.6f)); g.fillRect (st.withHeight (1));
        auto right = st.removeFromRight (st.getWidth() / 2);
        g.setColour (col::textDim); g.setFont (uiFont (11.0f));
        const juce::String help = tab == 0 ? "Left-drag draw  |  Right-drag erase  |  Shift-drag line  |  Wheel scroll  |  Ctrl+wheel zoom"
                                : tab == 1 ? "Double-click a knob: default  |  right-click: more"
                                           : "Draw: paint freehand  |  points: drag, double-click adds / deletes";
        g.drawFittedText (help, right, juce::Justification::centredRight, 1, 0.85f);
        if (tab == 0 && hoverK > 0)
        {
            g.setColour (col::text); g.setFont (monoFont (12.0f));
            g.drawFittedText ("Partial " + juce::String (hoverK) + "   amp " + juce::String (amps[set][(size_t) hoverK], 3)
                              + " (" + juce::String (sg::gainToDb (amps[set][(size_t) hoverK]), 1) + " dB)   phase "
                              + fmt (phases[set][(size_t) hoverK] * 360.0f, 0) + " deg", st, juce::Justification::centredLeft, 1, 0.85f);
        }
    }

    if (tab != 0) return;
    const auto a = ampArea(), p = phaseArea();
    g.setColour (col::panel); g.fillRect (a); g.fillRect (p);
    g.setColour (col::outline); g.drawRect (a); g.drawRect (p);
    g.setFont (uiFont (10.5f)); g.setColour (col::textDim);
    g.setFont (uiFont (10.5f, true));
    g.drawText (juce::String ("AMPLITUDE  -  ") + (set == 0 ? "frame A" : set == 1 ? "frame B" : "frame " + juce::String (set - 1)) + (showOther && amps.size() > 1 ? "   (faint: the other end frame)" : ""),
                juce::Rectangle<float> (a.getX(), a.getY() - 26.0f, juce::jmax (120.0f, a.getWidth() - 470.0f), 20.0f), juce::Justification::centredLeft);
    g.drawText ("PHASE", juce::Rectangle<float> (p.getX(), p.getY() - 18.0f, 120.0f, 16.0f), juce::Justification::centredLeft);
    g.setFont (uiFont (9.5f));
    g.drawText (dbScale ? "0 dB" : "1.0", juce::Rectangle<float> (a.getX() - 40.0f, a.getY() - 1.0f, 36.0f, 12.0f), juce::Justification::centredRight);
    g.drawText (dbScale ? "-72" : "0", juce::Rectangle<float> (a.getX() - 40.0f, a.getBottom() - 11.0f, 36.0f, 12.0f), juce::Justification::centredRight);
    for (int i = 1; i < 4; ++i)
    {
        const float y = a.getY() + a.getHeight() * (float) i / 4.0f;
        g.setColour (col::grid); g.drawHorizontalLine ((int) y, a.getX(), a.getRight());
    }
    g.setColour (col::grid); g.drawHorizontalLine ((int) p.getCentreY(), p.getX(), p.getRight());
    g.setColour (col::textDim); g.setFont (uiFont (9.0f));
    g.drawText ("360", juce::Rectangle<float> (p.getX() - 40.0f, p.getY() - 1.0f, 36.0f, 12.0f), juce::Justification::centredRight);
    g.drawText ("0", juce::Rectangle<float> (p.getX() - 40.0f, p.getBottom() - 11.0f, 36.0f, 12.0f), juce::Justification::centredRight);

    const float w = a.getWidth() / (float) viewCount;
    const int other = set == 0 ? 1 : 0;
    const auto mainC = set == 0 ? col::accent : col::accent2;
    const auto otherC = set == 0 ? col::accent2 : col::accent;
    const int labelEvery = std::max (1, (int) std::exp2 (std::ceil (std::log2 (std::max (1.0f, 28.0f / w)))));
    for (int i = 0; i < viewCount; ++i)
    {
        const int k = viewStart + i;
        if (k > kP) break;
        const float x = a.getX() + (float) i * w;
        const float bw = std::max (1.0f, w - (w > 4.0f ? 1.5f : 0.0f));
        if (showOther && amps[other][(size_t) k] > 0.0f)
        {
            const float y = ampToY (amps[other][(size_t) k], a);
            g.setColour (otherC.withAlpha (0.28f)); g.fillRect (x, y, bw, a.getBottom() - y);
        }
        const float av = amps[set][(size_t) k];
        if (av > 0.0f)
        {
            const float y = ampToY (av, a);
            g.setColour (k == hoverK && ! hoverPhase ? mainC.brighter (0.4f) : mainC.withAlpha (k > previewLimit ? 0.32f : 0.9f));
            g.fillRect (x, y, bw, a.getBottom() - y);
        }
        // phase lane: bar from centre
        const float ph = phases[set][(size_t) k];
        const float py = p.getBottom() - ph * p.getHeight();
        g.setColour ((k == hoverK && hoverPhase ? mainC.brighter (0.4f) : mainC.withAlpha (av > 0.0f ? 0.8f : 0.25f)));
        g.fillRect (x, py, bw, p.getBottom() - py + 1.0f);
        if (k % labelEvery == 0 || k == 1)
        {
            g.setColour (col::textDim); g.setFont (uiFont (9.5f));
            g.drawText (juce::String (k), juce::Rectangle<float> (x - 10.0f, p.getBottom() + 2.0f, std::max (20.0f, w) + 20.0f, 12.0f), juce::Justification::centredLeft);
        }
    }

    if (lineMode && lineK0 > 0)
    {
        g.setColour (col::select);
        const auto& area = drawPhase ? p : a;
        const float y0 = drawPhase ? area.getBottom() - lineV0 * area.getHeight() : ampToY (lineV0, area);
        g.drawLine (xForPartial (lineK0) + w * 0.5f, y0, lineEnd.x, lineEnd.y, 1.5f);
    }

}

void PartialEditor::resized()
{
    auto r = getLocalBounds().reduced (14, 10);
    // header: title and subtitle (painted) | Audition, Module Presets, Close
    headerR = r.removeFromTop (40);
    {
        auto h = headerR;
        closeBtn.setBounds (h.removeFromRight (74).reduced (0, 6));
        h.removeFromRight (8);
        modulePresetsButton.setBounds (h.removeFromRight (124).reduced (0, 6));
        h.removeFromRight (6);
        auditionButton.setBounds (h.removeFromRight (88).reduced (0, 6));
    }
    r.removeFromTop (6);
    // tab strip: Partials | Warp | Curves (segmented)  ...  preview note, scope toggle, draw on scope
    tabBarR = r.removeFromTop (32);
    {
        auto t = tabBarR;
        tabPartials.setBounds (t.removeFromLeft (96).reduced (0, 2));
        tabWarp.setBounds (t.removeFromLeft (84).reduced (0, 2));
        tabCurves.setBounds (t.removeFromLeft (88).reduced (0, 2));
        customWarpBtn.setBounds (t.removeFromLeft (110).reduced (3, 2));
        warpsBtn.setBounds (t.removeFromRight (132).reduced (0, 3));
        t.removeFromRight (6);
        scopeBtn.setBounds (t.removeFromRight (96).reduced (0, 3));
        t.removeFromRight (6);
        notePicker.setBounds (t.removeFromRight (140).reduced (0, 3));
    }
    r.removeFromTop (8);
    // tool bar (Partials tab): FRAME [A][B][Frames] | MORPH [-----] | EDIT [Presets][Operations] | VIEW [Linear][Other]
    toolR = {};
    lblFrame = lblMorph = lblEdit = lblView = {};
    if (tab == 0)
    {
        const int need = 48 + 52 + 52 + 130 + 16 + 52 + 200 + 16 + 40 + 92 + 104 + 16 + 40 + 70 + 120;
        toolTwoRows = r.getWidth() < need;
        toolR = r.removeFromTop (toolTwoRows ? 64 : 32);
        auto row1 = toolR.withHeight (32), row2 = toolR.withTrimmedTop (32);
        auto place = [] (juce::Rectangle<int>& row, int w) { return row.removeFromLeft (w).reduced (2, 3); };
        lblFrame = row1.removeFromLeft (48);
        setA.setBounds (place (row1, 52)); setB.setBounds (place (row1, 52));
        frameBtn.setBounds (place (row1, 130));
        row1.removeFromLeft (16);
        auto& mrow = toolTwoRows ? row2 : row1;
        lblMorph = mrow.removeFromLeft (52);
        morph.setBounds (mrow.removeFromLeft (toolTwoRows ? juce::jmax (200, mrow.getWidth() / 2) : juce::jmax (200, mrow.getWidth() - 482)).reduced (2, 4));
        mrow.removeFromLeft (16);
        auto& erow = row1;
        lblEdit = erow.removeFromLeft (40);
        presetBtn.setBounds (place (erow, 92)); opsBtn.setBounds (place (erow, 104));
        auto& vrow = toolTwoRows ? row2 : row1;
        vrow.removeFromLeft (16);
        lblView = vrow.removeFromLeft (40);
        scaleBtn.setBounds (place (vrow, 70)); otherBtn.setBounds (place (vrow, 120));
        r.removeFromTop (8);
    }
    // status bar
    statusR = r.removeFromBottom (22);
    r.removeFromBottom (6);
    // content card (left) and preview card (right)
    previewR = showScope ? r.removeFromRight (juce::jlimit (260, 440, r.getWidth() * 30 / 100)) : juce::Rectangle<int>();
    if (showScope) r.removeFromRight (10);
    contentR = r;
    if (showScope)
    {
        auto pc = previewR.reduced (8);
        pc.removeFromTop (20);
        bandLabel.setBounds (pc.removeFromTop (18));
    }
    else bandLabel.setBounds ({});
    scope.setBounds (scopeArea());
    // lane header: visible range + zoom (right side of the content card header)
    {
        auto lh = contentR.reduced (10).removeFromTop (26);
        zoomSlider.setBounds (lh.removeFromRight (juce::jmin (220, lh.getWidth() / 3)).reduced (0, 6));
        lh.removeFromRight (8);
        zoomLabel.setBounds (lh.removeFromRight (230));
    }
    {
        auto t = tabArea();
        warpPanel.cellW = juce::jlimit (64, 90, (t.getWidth() - 12) / 6);
        warpPanel.setBounds (t);
        auto head = t.removeFromTop (30);
        curveSel.setBounds (head.removeFromLeft (juce::jmin (420, head.getWidth() / 2)).reduced (0, 2));
        head.removeFromLeft (10);
        curveDrawBtn.setBounds (head.removeFromLeft (68).reduced (2, 2));
        curveSmoothBtn.setBounds (head.removeFromLeft (76).reduced (2, 2));
        curveResetBtn.setBounds (head.removeFromLeft (68).reduced (2, 2));
        curveEd.setBounds (t.withTrimmedTop (6));
    }
    const auto p = phaseArea();
    scroll.setBounds ((int) p.getX(), (int) p.getBottom() + 20, (int) p.getWidth(), 10);
}

void PartialEditor::mouseDown (const juce::MouseEvent& e)
{
    if (tab != 0) return;
    const auto a = ampArea(), p = phaseArea();
    if (! a.contains (e.position) && ! p.contains (e.position)) return;
    drawPhase = p.contains (e.position);
    erasing = e.mods.isPopupMenu();
    lineMode = e.mods.isShiftDown() && ! erasing;
    proc.pushUndo ("partials");
    const auto& area = drawPhase ? p : a;
    const int k = partialAt (e.position.x);
    const float v = erasing ? 0.0f : (drawPhase ? juce::jlimit (0.0f, 1.0f, (area.getBottom() - e.position.y) / area.getHeight()) : yToAmp (e.position.y, area));
    if (lineMode) { lineK0 = k; lineV0 = v; lineEnd = e.position; }
    else { setValue (drawPhase, k, v); lastK = k; lastV = v; }
    drawing = true;
    repaint();
}

void PartialEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (! drawing) return;
    const auto& area = drawPhase ? phaseArea() : ampArea();
    const int k = partialAt (e.position.x);
    const float v = erasing ? 0.0f : (drawPhase ? juce::jlimit (0.0f, 1.0f, (area.getBottom() - e.position.y) / area.getHeight()) : yToAmp (e.position.y, area));
    if (lineMode) lineEnd = e.position;
    else { drawLine (drawPhase, lastK, lastV, k, v); lastK = k; lastV = v; }
    hoverK = k; hoverPhase = drawPhase;
    repaint();
}

void PartialEditor::mouseUp (const juce::MouseEvent& e)
{
    if (drawing && lineMode && lineK0 > 0)
    {
        const auto& area = drawPhase ? phaseArea() : ampArea();
        const int k = partialAt (e.position.x);
        const float v = drawPhase ? juce::jlimit (0.0f, 1.0f, (area.getBottom() - e.position.y) / area.getHeight()) : yToAmp (e.position.y, area);
        drawLine (drawPhase, lineK0, lineV0, k, v);
    }
    drawing = false; lineMode = false; lineK0 = -1;
    publish();
    repaint();
}

void PartialEditor::mouseMove (const juce::MouseEvent& e)
{
    if (tab != 0) return;
    const auto a = ampArea(), p = phaseArea();
    if (a.contains (e.position) || p.contains (e.position)) { hoverK = partialAt (e.position.x); hoverPhase = p.contains (e.position); }
    else hoverK = -1;
    repaint();
}

void PartialEditor::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    if (tab != 0) return;
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        zoomSlider.setValue (zoomSlider.getValue() - d.deltaY * 1.5, juce::sendNotificationSync);
    else
    {
        viewStart = juce::jlimit (1, kP - viewCount + 1, viewStart - (int) std::lround ((d.deltaY + d.deltaX) * (float) viewCount * 0.5f));
        scroll.setCurrentRange (viewStart - 1, viewCount, juce::dontSendNotification);
        zoomSlider.onValueChange();
    }
}

//------------------------------------------------------------------------------
void PartialEditor::applyPreset (int id)
{
    proc.pushUndo ("partial preset");
    auto& A = amps[set]; auto& P = phases[set];
    std::fill (A.begin(), A.end(), 0.0f); std::fill (P.begin(), P.end(), 0.0f);
    juce::Random rnd;
    for (int k = 1; k <= kP; ++k)
    {
        const float fk = (float) k;
        switch (id)
        {
            case 1: A[(size_t) k] = 1.0f / fk; break;
            case 2: A[(size_t) k] = (k & 1) ? 1.0f / fk : 0.0f; break;
            case 3: A[(size_t) k] = (k & 1) ? 1.0f / (fk * fk) : 0.0f; P[(size_t) k] = (((k - 1) / 2) & 1) ? 0.5f : 0.0f; break;
            case 4: A[(size_t) k] = k == 1 ? 1.0f : 0.0f; break;
            case 5: { static const int bars[] = { 1, 2, 3, 4, 6, 8 }; for (int b : bars) if (k == b) A[(size_t) k] = 1.0f / std::sqrt (fk); break; }
            case 6: A[(size_t) k] = 1.0f / std::sqrt (fk); break;
            case 7: A[(size_t) k] = (k & 1) ? 1.0f / fk : 0.25f / fk; break;
            case 8: A[(size_t) k] = rnd.nextFloat() / std::pow (fk, 0.7f); P[(size_t) k] = rnd.nextFloat(); break;
            case 9:
            {
                const float hz = 110.0f * fk;
                const float f1 = (hz - 800.0f) / 120.0f, f2 = (hz - 1150.0f) / 150.0f, f3 = (hz - 2900.0f) / 300.0f;
                A[(size_t) k] = (std::exp (-f1 * f1) + 0.6f * std::exp (-f2 * f2) + 0.3f * std::exp (-f3 * f3)) + 0.02f / fk;
                break;
            }
            case 10: A[(size_t) k] = std::abs (std::cos (fk * 0.35f)) / fk; break;
            case 11: A[(size_t) k] = (k & 1) ? std::exp (-fk * 0.08f) : 0.0f; break;
            default: break;
        }
    }
    float pk = 0; for (int k = 1; k <= kP; ++k) pk = std::max (pk, A[(size_t) k]);
    if (pk > 0) for (int k = 1; k <= kP; ++k) A[(size_t) k] /= pk;
    dirty = true; publish(); repaint();
}

void PartialEditor::applyOp (int id)
{
    proc.pushUndo ("partial op");
    auto& A = amps[set]; auto& P = phases[set];
    juce::Random rnd;
    const int v0 = viewStart, v1 = std::min (kP, viewStart + viewCount - 1);
    switch (id)
    {
        case 1: { float pk = 0; for (int k = 1; k <= kP; ++k) pk = std::max (pk, A[(size_t) k]); if (pk > 0) for (int k = 1; k <= kP; ++k) A[(size_t) k] /= pk; break; }
        case 2: { auto c = A; for (int k = 2; k < kP; ++k) A[(size_t) k] = 0.25f * c[(size_t) k - 1] + 0.5f * c[(size_t) k] + 0.25f * c[(size_t) k + 1]; break; }
        case 3: for (int k = v0; k <= v1; ++k) A[(size_t) k] = 1.0f - A[(size_t) k]; break;
        case 4: for (int k = 2; k <= kP; k += 2) A[(size_t) k] = 0.0f; break;
        case 5: for (int k = 1; k <= kP; k += 2) A[(size_t) k] = 0.0f; break;
        case 6: for (int k = 1; k <= kP; ++k) A[(size_t) k] /= (float) k; break;
        case 7: { for (int k = 1; k <= kP; ++k) A[(size_t) k] *= std::sqrt ((float) k); float pk = 0; for (int k = 1; k <= kP; ++k) pk = std::max (pk, A[(size_t) k]); if (pk > 1) for (int k = 1; k <= kP; ++k) A[(size_t) k] /= pk; break; }
        case 8: for (int k = 1; k <= kP; ++k) P[(size_t) k] = rnd.nextFloat(); break;
        case 9: std::fill (P.begin(), P.end(), 0.0f); break;
        case 10: amps[1] = amps[0]; phases[1] = phases[0]; break;
        case 11: amps[0] = amps[1]; phases[0] = phases[1]; break;
        case 12: std::swap (amps[0], amps[1]); std::swap (phases[0], phases[1]); break;
        case 13: for (int k = kP; k > 1; --k) { A[(size_t) k] = A[(size_t) k - 1]; P[(size_t) k] = P[(size_t) k - 1]; } A[1] = 0; break;
        case 14: for (int k = 1; k < kP; ++k) { A[(size_t) k] = A[(size_t) k + 1]; P[(size_t) k] = P[(size_t) k + 1]; } A[(size_t) kP] = 0; break;
        case 15: for (int k = 2; k <= kP; k += 2) A[(size_t) k] = 0.0f; for (int k = 1; k <= kP; k += 4) A[(size_t) k] = A[(size_t) k]; break;
        case 16: for (int i = 0; i < (v1 - v0 + 1) / 2; ++i) { std::swap (A[(size_t) (v0 + i)], A[(size_t) (v1 - i)]); std::swap (P[(size_t) (v0 + i)], P[(size_t) (v1 - i)]); } break;
        case 17: for (int k = v0; k <= v1; ++k) A[(size_t) k] = rnd.nextFloat() * (A[(size_t) k] > 0.0f ? 1.0f : 0.5f) / std::sqrt ((float) (k - v0 + 1)); break;
        default: break;
    }
    bothEndpointsDirty = id >= 10 && id <= 12;
    dirty = true; publish(); repaint();
}

} // namespace sgui
