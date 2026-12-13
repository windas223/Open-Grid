// =============================================================================
//  Spectra Grid - main editor
// =============================================================================
#include "PluginEditor.h"
#include <complex>
#include "../UI/NativeCode.h"
#include "../UI/BuildSystem.h"
#include "../Core/SGLocalML.h"
#include "../UI/AudioToMidi.h"
#include "../UI/FreeToolchain.h"
#include "../UI/Exporter.h"
#include "HostedPlugin.h"
#include "../Core/SGSysMem.h"
#include <algorithm>

using namespace sgui;

void SpectraGridEditor::OutputScope::paint (juce::Graphics& g)
{
    auto box = getLocalBounds().toFloat().reduced (0.5f);
    g.fillAll (col::panel);                                  // opaque (the top bar colour behind the rounded corners)
    g.setColour (col::panel);
    g.fillRoundedRectangle (box, 6.0f);
    g.setColour (col::outline);
    g.drawRoundedRectangle (box, 6.0f, 1.0f);
    const bool compact = getHeight() < 60;               // v35: the inline top-bar version: no caption, L and R overlaid
    auto body = compact ? box.reduced (4.0f, 2.0f) : box.reduced (9.0f, 5.0f);
    if (! compact)
    {
        g.setColour (col::textDim);
        g.setFont (uiFont (11.0f, true));
        g.drawText ("Main output - L / R", body.removeFromTop (17.0f), juce::Justification::centredLeft);
    }
    std::array<float, 1536> left {}, right {};
    if (frozen) { left = fl; right = fr; }
    else proc.readOutputScope (left.data(), right.data(), (int) left.size());
    if (frozen) { g.setColour (col::warn.withAlpha (0.9f)); g.setFont (uiFont (9.0f, true)); g.drawText ("II", box.reduced (3.0f, 1.0f), juce::Justification::topRight); }
    if (mode == 1)                                     // spectrum (log frequency, dB)
    {
        constexpr int N = 1024;
        std::vector<std::complex<float>> b ((size_t) N);
        for (int i = 0; i < N; ++i) b[(size_t) i] = { 0.5f * (left[(size_t) (1536 - N + i)] + right[(size_t) (1536 - N + i)]) * (0.5f - 0.5f * std::cos (sg::kTwoPi * (float) i / N)), 0.0f };
        sg::FFT::get (N).perform (b.data(), false);
        juce::Path p; const int cols = juce::jmax (8, (int) body.getWidth());
        for (int x = 0; x < cols; ++x)
        {
            const float f = 30.0f * std::pow (600.0f, (float) x / (float) (cols - 1));
            const int k = juce::jlimit (1, N / 2 - 1, (int) (f / (float) proc.getSampleRate() * N));
            const float db = 20.0f * std::log10 (std::abs (b[(size_t) k]) * 4.0f / N + 1.0e-6f);
            const float y = body.getBottom() - juce::jlimit (0.0f, 1.0f, (db + 84.0f) / 84.0f) * body.getHeight();
            if (x == 0) p.startNewSubPath (body.getX(), y); else p.lineTo (body.getX() + (float) x, y);
        }
        g.setColour (col::accent); g.strokePath (p, juce::PathStrokeType (1.2f));
        return;
    }
    if (mode == 2)                                     // stereo phase: side horizontal, mid vertical
    {
        const auto c = body.getCentre(); const float rr = juce::jmin (body.getWidth(), body.getHeight()) * 0.48f;
        g.setColour (col::grid); g.drawLine (c.x - rr, c.y, c.x + rr, c.y, 1.0f); g.drawLine (c.x, c.y - rr, c.x, c.y + rr, 1.0f);
        g.setColour (col::accent.withAlpha (0.55f));
        for (int i = 1536 - 512; i < 1536; i += 2)
        {
            const float m = 0.7071f * (left[(size_t) i] + right[(size_t) i]), sd = 0.7071f * (left[(size_t) i] - right[(size_t) i]);
            g.fillRect (c.x + juce::jlimit (-1.0f, 1.0f, sd) * rr, c.y - juce::jlimit (-1.0f, 1.0f, m) * rr, 1.2f, 1.2f);
        }
        return;
    }
    constexpr int samples = 512;
    int start = (int) left.size() - samples;
    for (int i = start; i >= start - samples && i > 0; --i)
        if (left[(size_t) i - 1] <= 0.0f && left[(size_t) i] > 0.001f) { start = i; break; }
    const auto draw = [&] (const auto& data, juce::Rectangle<float> r, juce::Colour colour)
    {
        g.setColour (col::grid);
        g.drawHorizontalLine ((int) r.getCentreY(), r.getX(), r.getRight());
        juce::Path path;
        for (int i = 0; i < samples; ++i)
        {
            const float x = r.getX() + r.getWidth() * (float) i / (float) (samples - 1);
            const float y = r.getCentreY() - juce::jlimit (-1.0f, 1.0f, data[(size_t) (start + i)]) * r.getHeight() * 0.45f;
            if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
        }
        g.setColour (colour);
        g.strokePath (path, juce::PathStrokeType (1.25f));
    };
    if (compact) { draw (right, body, col::accent2.withAlpha (0.8f)); draw (left, body, col::accent); return; }
    const auto upper = body.removeFromTop (body.getHeight() * 0.5f);
    draw (left, upper, col::accent);
    draw (right, body, col::accent2);
}

SpectraGridEditor::HistoryView::HistoryView()
{
    setOpaque (true);
    addAndMakeVisible (list);
    addAndMakeVisible (close);
    addAndMakeVisible (restore);
    list.setRowHeight (38);
    list.onZoomWheel = [this] (float d) { zoomText (d); };
    // borderless list on the card surface (no dark frame around the area)
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
    list.setOutlineThickness (0);
    restore.setButtonText ("Restore state");
    restore.setTooltip ("Restore the selected state (double-click a row does the same)");
    close.setTooltip ("Close the history (Esc)");
    restore.setColour (juce::TextButton::buttonColourId, sgui::col::accent.withAlpha (0.28f));
    restore.onClick = [this] { activate (list.getSelectedRow()); };
    restore.setEnabled (false);
}

void SpectraGridEditor::HistoryView::refresh (SpectraGridProcessor& proc)
{
    if (version == proc.getHistoryVersion()) return;
    version = proc.getHistoryVersion();
    rows = proc.historyRows();
    list.updateContent();
    const auto current = std::find_if (rows.begin(), rows.end(), [] (const auto& row) { return row.steps == 0; });
    list.selectRow ((int) std::distance (rows.begin(), current));
    selectedRowsChanged (list.getSelectedRow());
    list.repaint();
    repaint();
}

static juce::Rectangle<int> historyCard (juce::Rectangle<int> bounds)
{
    auto r = bounds.reduced (24, 18);
    return r.withSizeKeepingCentre (juce::jmin (r.getWidth(), 820), r.getHeight());
}

void SpectraGridEditor::HistoryView::paint (juce::Graphics& g)
{
    const sgui::ScopedTextScale sts (textScale);
    g.fillAll (col::bg);
    auto card = historyCard (getLocalBounds()).toFloat();
    g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (card, 10.0f);
    g.setColour (juce::Colour (0xff303a45)); g.drawRoundedRectangle (card.reduced (0.5f), 10.0f, 1.0f);
    auto area = card.reduced (20.0f, 16.0f);
    auto head = area.removeFromTop (44.0f);
    g.setColour (col::text); g.setFont (uiFont (19.0f, true));
    g.drawText ("Edit History", head.removeFromTop (26.0f), juce::Justification::centredLeft);
    int earlier = 0, redo = 0;
    for (auto& r : rows) { earlier += r.steps < 0 ? 1 : 0; redo += r.steps > 0 ? 1 : 0; }
    g.setColour (col::textDim); g.setFont (uiFont (12.0f));
    g.drawText (juce::String (earlier) + " earlier  " + juce::String::fromUTF8 ("\xc2\xb7") + "  " + juce::String (redo) + " redo  "
                + juce::String::fromUTF8 ("\xc2\xb7") + "  double-click a row to restore it", head, juce::Justification::centredLeft, true);
    g.setColour (juce::Colour (0xff303a45));
    g.fillRect (juce::Rectangle<float> (area.getX(), area.getY() + 6.0f, area.getWidth(), 1.0f));
}

void SpectraGridEditor::HistoryView::resized()
{
    auto area = historyCard (getLocalBounds()).reduced (20, 16);
    auto bar = area.removeFromTop (44).removeFromTop (30);
    close.setBounds (bar.removeFromRight (72));
    bar.removeFromRight (8);
    restore.setBounds (bar.removeFromRight (130));
    area.removeFromTop (14);
    list.setBounds (area);
}

juce::String SpectraGridEditor::HistoryView::getNameForRow (int index)
{
    if (! juce::isPositiveAndBelow (index, getNumRows())) return {};
    const auto& row = rows[(size_t) index];
    return (row.steps == 0 ? "Current: " : row.steps > 0 ? "Redo: " : "Earlier: ") + row.label;
}

void SpectraGridEditor::HistoryView::paintListBoxItem (int index, juce::Graphics& g, int w, int h, bool selected)
{
    const sgui::ScopedTextScale sts (textScale);
    if (! juce::isPositiveAndBelow (index, getNumRows())) return;
    const auto& row = rows[(size_t) index];
    const bool current = row.steps == 0, isRedo = row.steps > 0;
    auto rr = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h).reduced (2.0f, 2.0f);
    if (selected || current)
    {
        g.setColour (col::accent.withAlpha (selected ? 0.14f : 0.07f)); g.fillRoundedRectangle (rr, 6.0f);
        if (selected) { g.setColour (col::accent.withAlpha (0.35f)); g.drawRoundedRectangle (rr.reduced (0.5f), 6.0f, 1.0f); }
    }
    // timeline: a line through every row, a dot per state (filled = current, hollow = redo)
    const float lx = 18.0f, cy = (float) h * 0.5f;
    g.setColour (juce::Colour (0xff303a45));
    g.fillRect (lx - 0.75f, index == 0 ? cy : 0.0f, 1.5f, index == getNumRows() - 1 ? cy : (float) h - (index == 0 ? cy : 0.0f));
    const auto dot = juce::Rectangle<float> (lx - 5.0f, cy - 5.0f, 10.0f, 10.0f);
    g.setColour (col::bg); g.fillEllipse (dot);
    if (current) { g.setColour (col::accent); g.fillEllipse (dot); g.setColour (col::accent.withAlpha (0.25f)); g.drawEllipse (dot.expanded (3.0f), 2.0f); }
    else { g.setColour (isRedo ? col::textDim.withAlpha (0.6f) : juce::Colour (0xff9ba9b9)); g.drawEllipse (dot.reduced (1.0f), 1.6f); }
    auto area = juce::Rectangle<int> (w, h).withTrimmedLeft (36).withTrimmedRight (12);
    // state chip
    const juce::String chip = current ? "CURRENT" : isRedo ? "REDO" : "EARLIER";
    g.setFont (uiFont (10.0f, true));
    const int cw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), chip) + 16;
    auto chipR = area.removeFromLeft (juce::jmax (cw, juce::roundToInt (70.0f * textScale))).withSizeKeepingCentre (cw, juce::roundToInt (18.0f * textScale)).toFloat();
    const auto cc = current ? col::accent : isRedo ? col::textDim : juce::Colour (0xff9ba9b9);
    g.setColour (cc.withAlpha (0.14f)); g.fillRoundedRectangle (chipR, chipR.getHeight() * 0.5f);
    g.setColour (cc); g.drawText (chip, chipR, juce::Justification::centred);
    area.removeFromLeft (10);
    if (row.time.toMilliseconds() > 0)
    {
        g.setColour (col::textDim); g.setFont (uiFont (11.5f));
        g.drawText (row.time.formatted ("%H:%M:%S"), area.removeFromRight (juce::roundToInt (70.0f * textScale)), juce::Justification::centredRight);
    }
    g.setFont (uiFont (13.0f, current));
    g.setColour (current ? col::text : isRedo ? col::textDim : juce::Colour (0xffc5cdd7));
    g.drawText (row.label, area, juce::Justification::centredLeft, true);
}

void SpectraGridEditor::HistoryView::selectedRowsChanged (int row)
{
    restore.setEnabled (juce::isPositiveAndBelow (row, getNumRows()) && rows[(size_t) row].steps != 0);
}

void SpectraGridEditor::HistoryView::activate (int row)
{
    if (onRestore && juce::isPositiveAndBelow (row, getNumRows()) && rows[(size_t) row].steps != 0)
        onRestore (rows[(size_t) row].steps);
}

SpectraGridEditor::SpectraGridEditor (SpectraGridProcessor& p)
    : AudioProcessorEditor (&p), proc (p), canvas (p), inspector (p), debug (p), partialEditor (p), moduleEditor (p), quickModuleBrowser (p), seqEditor (p), chronoEditor (p), wtEditor (p), resoEditor (p), oscEditor (p), modernEditor (p), msegEditor (p), resynthEditor (p), resynthXEditor (p), m10Editor (p), presetBrowser (p), panel (p), build (p), codePanel (p)
{
    setOpaque (true);
    setLookAndFeel (&lnf);
    juce::LookAndFeel::setDefaultLookAndFeel (&lnf);

    addAndMakeVisible (canvas);
    addAndMakeVisible (browser);
    addAndMakeVisible (inspector);
    addAndMakeVisible (debug);
    showDebug = sgui::toolchain::settings().getBoolValue ("uiDebuggerVisible", false);
    debug.setVisible (showDebug);
    refreshTooltips();
    addChildComponent (history);
    addAndMakeVisible (outputScope);                    // v35: inline mini scope next to the master knob (always on)
    proc.outputScopeEnabled.store (true, std::memory_order_relaxed);
    addAndMakeVisible (divider);
    divider.setVisible (showDebug);
    addChildComponent (partialEditor);
    addChildComponent (moduleEditor);
    addChildComponent (quickModuleBrowser);
    addChildComponent (seqEditor);
    addChildComponent (chronoEditor);
    addChildComponent (wtEditor);
    addChildComponent (resoEditor);
    addChildComponent (oscEditor);
    addChildComponent (modernEditor);
    addChildComponent (msegEditor);
    for (auto* c : { (juce::Component*) &partialEditor, (juce::Component*) &moduleEditor, (juce::Component*) &seqEditor, (juce::Component*) &chronoEditor, (juce::Component*) &wtEditor,
                     (juce::Component*) &resoEditor, (juce::Component*) &oscEditor, (juce::Component*) &modernEditor, (juce::Component*) &resynthEditor, (juce::Component*) &resynthXEditor,
                     (juce::Component*) &presetBrowser, (juce::Component*) &msegEditor, (juce::Component*) &m10Editor })
        c->setOpaque (true);            // the canvas below must not show through (ghosting) or be repainted behind it
    addChildComponent (resynthEditor);
    addChildComponent (resynthXEditor);
    addChildComponent (m10Editor);
    addChildComponent (presetBrowser);
    addChildComponent (presetBar);                  // kept for its badge state; the toolbar shows the Preset Browser button
    addAndMakeVisible (presetBtn);
    presetBtn.setTooltip ("Open the Preset Browser: search, categories, favourites, previous / next  (Ctrl+P)");
    presetBtn.onClick = [this] { if (presetBrowser.isVisible()) { presetBrowser.setVisible (false); canvas.grabKeyboardFocus(); } else openPresetBrowser(); };
    presetBar.onOpenBrowser = [this] { if (presetBrowser.isVisible()) presetBrowser.setVisible (false); else openPresetBrowser(); };
    presetBar.setTooltip ("Preset: click to browse, arrows for previous / next, heart to add to Favourites");
    presetBrowser.onClose = [this] { presetBrowser.setVisible (false); canvas.grabKeyboardFocus(); };
    presetBrowser.onLoaded = [this]
    {
        presetBrowser.setVisible (false);
        canvas.clearSelection();
        if (canvas.hasOverlaps()) canvas.autoArrange (false); else canvas.frameAll();
        syncTopBar();
        presetBar.repaint();
        canvas.grabKeyboardFocus();
    };
    addChildComponent (panel);
    addChildComponent (build);
    addChildComponent (codePanel);
    auto connectModulePresets = [this] (auto& editor)
    {
        editor.addAndMakeVisible (editor.modulePresetsButton);
        editor.modulePresetsButton.setTooltip ("Save, preview or load presets for this module");
        editor.modulePresetsButton.onClick = [this, target = &editor]
        {
            const int id = target->getNode();
            if (id >= 0) openQuickBrowser (id);
        };
    };
    // v35: Random in the full-screen editors where random settings make sense (not Sequencer / MSEG: their content is the pattern)
    auto connectRandom = [this] (auto& editor)
    {
        auto slot = std::make_unique<RandomSlot>();
        slot->anchor = &editor.modulePresetsButton;
        editor.addAndMakeVisible (slot->button);
        slot->button.setTooltip ("Random settings for this module (oscillator shape, filter, envelope...). Level and tuning stay. Undo = Ctrl+Z. "
                                 "Right-click: amount, smart ranges, repeat seed, morph, lock parameters");
        slot->button.onPress = [this, target = &editor, btn = &slot->button] (bool menu)
        {
            const int id = target->getNode();
            if (id < 0) return;
            auto done = [this, target, id]
            {
                inspector.setNode (id);
                canvas.repaint(); target->repaint();
                status = "Random settings - Undo (Ctrl+Z) to go back"; repaint (0, getHeight() - 22, getWidth(), 22);
            };
            if (menu) sgui::showRandomMenu (proc, id, btn, done);
            else if (sgui::randomizeModuleParams (proc, id)) done();
        };
        editor.modulePresetsButton.addComponentListener (slot.get());
        slot->button.setVisible (editor.modulePresetsButton.isVisible());
        randomSlots.push_back (std::move (slot));
    };
    connectRandom (partialEditor);
    connectRandom (moduleEditor);
    connectRandom (wtEditor);
    connectRandom (resoEditor);
    connectRandom (oscEditor);
    connectRandom (modernEditor);
    connectRandom (resynthEditor);
    connectRandom (resynthXEditor);
    connectRandom (m10Editor);
    connectModulePresets (partialEditor);
    connectModulePresets (moduleEditor);
    connectModulePresets (seqEditor);
    connectModulePresets (wtEditor);
    connectModulePresets (resoEditor);
    connectModulePresets (oscEditor);
    connectModulePresets (modernEditor);
    connectModulePresets (msegEditor);
    connectModulePresets (resynthEditor);
    connectModulePresets (resynthXEditor);
    connectModulePresets (m10Editor);
    connectModulePresets (codePanel);
    auto connectAudition = [this] (auto& editor, auto noteForEditor)
    {
        auto& button = editor.auditionButton;
        editor.addAndMakeVisible (button);
        button.setTooltip ("Click: audition through the current patch for 2 s - hold to keep playing");
        button.onStateChange = [this, target = &button, noteForEditor]
        {
            if (target->isDown() && target->isShowing())
            {
                if (editorAuditionNote >= 0) return;
                editorAuditionNote = noteForEditor();
                proc.keyboardState.noteOn (1, editorAuditionNote, 0.8f);
                auditionStartMs (target) = juce::Time::getMillisecondCounter();
                const auto press = ++editorAuditionPress;
                juce::Component::SafePointer<SpectraGridEditor> safe (this);
                juce::Component::SafePointer<juce::Button> btn (target);
                juce::Timer::callAfterDelay ((int) kAuditionMs, [safe, press, btn]
                {
                    if (safe != nullptr && safe->editorAuditionPress == press && ! (btn != nullptr && btn->isDown()))
                        safe->stopEditorAudition();
                });
            }
            // v41: a short click keeps playing to 2 s; hover changes no longer cut the note
            else if (! target->isDown() && auditionMayStop (target)) stopEditorAudition();
        };
    };
    connectAudition (wtEditor, [] { return 60; });
    connectAudition (resoEditor, [] { return 60; });
    connectAudition (m10Editor, [] { return 60; });
    connectAudition (partialEditor, [this] { return partialEditor.getScope().getNote(); });
    addChildComponent (helpPanel);
    helpPanel.onClose = [this] { helpPanel.setVisible (false); resized(); canvas.grabKeyboardFocus(); };
    codePanel.onClose = [this] { codePanel.setVisible (false); resized(); restorePlaybackFocus(); };
    codePanel.onBuild = [this] { codePanel.setVisible (false); showBuild(); };
    codePanel.onStatus = [this] (const juce::String& s) { status = s; repaint (0, getHeight() - 22, getWidth(), 22); };
    auto showCode = [this]
    {
        hideOverlays();
        codePanel.setVisible (true);
        codePanel.toFront (true);
        resized();
    };
    addChildComponent (backToCodeBtn);
    backToCodeBtn.onClick = showCode;
    codePanel.onOpenModuleUi = [this] (int id) { openEditorFor (id, true); };
    codePanel.onScriptForked = [this] (int id)
    {
        canvas.structureChanged();
        canvas.select (id);
        canvas.centreOn (id);
    };
    canvas.onEditCode = [this, showCode] (int id, int mode)
    {
        if (mode == 0 ? codePanel.openScript (id) : codePanel.openCpp (id))
        {
            showCode();
            canvas.centreOn (id);
        }
    };

    // emergency controls + meters
    addAndMakeVisible (pauseBtn);
    pauseBtn.setTooltip ("Emergency stop: silences the output immediately and resets every module (hung notes, feedback, delay tails). Click again to play.  Ctrl+. or F12");
    pauseBtn.onClick = [this] { proc.setPaused (! proc.isPausedNow()); pauseBtn.paused = proc.isPausedNow(); pauseBtn.repaint(); };
    addAndMakeVisible (masterKnob);
    masterAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "master", masterKnob);
    masterKnob.setDoubleClickReturnValue (true, 0.0);
    masterKnob.setTextValueSuffix (" dB");
    masterKnob.setPopupDisplayEnabled (true, true, this);
    masterKnob.setTooltip ("Master volume (double-click = 0 dB)");
    qwertyOn = sgui::toolchain::settings().getBoolValue ("computerKeyboardNotes", true);
    setWantsKeyboardFocus (true);
    addKeyListener (this); canvas.addKeyListener (this);
    for (auto* b : { &panTg, &mapTg }) { addAndMakeVisible (b); b->setClickingTogglesState (true); }
    panTg.setToggleState (canvas.leftDragPans, juce::dontSendNotification);
    mapTg.setToggleState (canvas.showMinimap, juce::dontSendNotification);
    panTg.setTooltip ("Left-drag on empty canvas: ON = pan the view (Shift / Ctrl + drag = selection box), OFF = selection box");
    mapTg.setTooltip ("Show the minimap (M)");
    panTg.onClick = [this] { canvas.leftDragPans = panTg.getToggleState(); };
    canvas.showMinimap = sgui::toolchain::settings().getBoolValue ("uiShowMinimap", true);
    mapTg.setToggleState (canvas.showMinimap, juce::dontSendNotification);
    canvas.onMinimapToggled = [this]
    {
        mapTg.setToggleState (canvas.showMinimap, juce::dontSendNotification);
        sgui::toolchain::settings().setValue ("uiShowMinimap", canvas.showMinimap);
        sgui::toolchain::settings().saveIfNeeded();
    };
    mapTg.onClick = [this] { canvas.showMinimap = mapTg.getToggleState(); canvas.onMinimapToggled(); canvas.repaint(); };
    sysRamBytes = sg::systemMemoryBytes();
    ramBytes = sg::processMemoryBytes();
    for (auto* t : { &gridTab, &panelTab, &buildTab, &labTab })
    {
        addAndMakeVisible (t);
        t->setClickingTogglesState (true);
        t->setRadioGroupId (4711);
    }
    addAndMakeVisible (quickUpdateBtn);
    quickUpdateBtn.setClickingTogglesState (false);
    gridTab.setToggleState (true, juce::dontSendNotification);
    gridTab.onClick = [this] { showPanel (false); };
    panelTab.onClick = [this] { showPanel (true); };
    buildTab.onClick = [this] { showBuild(); };
    labTab.setTooltip ("Open DSP Lab checkpoints and module testing");
    // DSP Lab is a dock beside the grid, not a page: the button toggles it and always mirrors its real state
    labTab.setRadioGroupId (0);
    labTab.onClick = [this]
    {
        const bool open = ! labMode;
        showPanel (false);                         // back to the grid (closes Panel / Build), labMode = false
        labMode = open;
        if (open)
        {
            if (! dspLab)
            {
                dspLab = std::make_unique<sgui::DspLab> (proc);
                addChildComponent (*dspLab);
                dspLab->onPatchMutator = [this] { presetBrowser.showMutator(); };
                dspLab->selectedNode = [this] { return canvas.getPrimarySelection(); };
                dspLab->onCheckout = [this]
                {
                    canvas.clearSelection();
                    canvas.structureChanged();
                    syncTopBar();
                };
            }
            dspLab->reload();
        }
        resized();
    };
    buildTab.setTooltip ("Compile this patch as a VST3 / Standalone / AU / LV2 plugin (Ctrl+B builds)");
    quickUpdateBtn.onClick = [this] { showBuild(); build.updateVST3AndStandalone(); };
    quickUpdateBtn.setTooltip ("Build and install the latest patch as a VST3 and standalone app");
   #if SG_EMBEDDED_PATCH
    buildTab.setVisible (false);      // exported products do not ship the compiler
    labTab.setVisible (false);
   #endif
    gridTab.setTooltip ("Modular patching grid");
    panelTab.setTooltip ("Design / play the front panel of your instrument");

    for (auto* b : { &patchBtn, &helpBtn, &undoBtn, &redoBtn, &historyBtn, &zoomOut, &zoomIn, &tidyBtn, &browserBtn, &inspectorBtn, &debugBtn, &glBtn })
        addAndMakeVisible (b);
    for (auto* b : { &browserBtn, &inspectorBtn, &debugBtn, &glBtn }) b->setClickingTogglesState (true);
    browserBtn.setToggleState (true, juce::dontSendNotification);
    inspectorBtn.setToggleState (true, juce::dontSendNotification);
    debugBtn.setToggleState (showDebug, juce::dontSendNotification);
    glBtn.setToggleState (proc.useOpenGL, juce::dontSendNotification);
    glBtn.setTooltip ("GPU (OpenGL) accelerated rendering");

    addAndMakeVisible (voicesBox); addAndMakeVisible (modeBox); addAndMakeVisible (glide);
    addAndMakeVisible (voicesL); addAndMakeVisible (glideL);
    for (int i : { 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 16, 20, 24, 32, 48, 64, 96, 128 }) voicesBox.addItem (juce::String (i), i);
    voicesBox.setTooltip ("Polyphony: up to 128 voices (the CPU guard sheds voices if the CPU runs out)");
    modeBox.addItem ("Poly", 1); modeBox.addItem ("Mono", 2); modeBox.addItem ("Legato", 3);
    glide.setRange (0.0, 35.0, 0.1); glide.setSkewFactorFromMidPoint (10.0);     // v29.24: global glide 0 .. 35 ms
    glide.setTextValueSuffix (" ms");
    glide.setTooltip ("Keyboard glide (portamento). Right-click the GLIDE knob on the keybed: Always / Legato and constant time / constant rate.");
    voicesBox.onChange = [this] { applySettingsFromTopBar(); };
    modeBox.onChange = [this] { applySettingsFromTopBar(); };
    glide.onDragStart = [this] { glideUndoPushed = false; };
    glide.onDragEnd = [this] { glideUndoPushed = false; };
    glide.onValueChange = [this]
    {
        const float ms = (float) glide.getValue();
        if (std::abs (ms - proc.patch.settings.glideMs) <= 0.01f) return;
        if (! glideUndoPushed)
        {
            proc.pushUndo ("Glide time");
            glideUndoPushed = glide.getThumbBeingDragged() >= 0;
        }
        {
            const juce::ScopedLock sl (proc.patchLock);
            proc.patch.settings.glideMs = ms;
        }
        proc.engine.setGlideLive (ms);
        // Glide is a live engine setting; recompiling the graph on every slider
        // movement made the control lag and could interrupt note transitions.
    };

    // v70: a click that only closes the open Options menu must not reopen it at once (fast clicks flickered)
    patchBtn.onClick = [this] { if (juce::Time::getMillisecondCounterHiRes() - patchMenuClosedAt > 250.0) showPatchMenu(); };
    helpBtn.onClick = [this] { showHelp(); };
    helpBtn.setTooltip ("Search the in-app manual and module reference (F1)");
    undoBtn.onClick = [this] { navigateHistory (-1, history.isVisible()); };
    redoBtn.onClick = [this] { navigateHistory (1, history.isVisible()); };
    historyBtn.onClick = [this] { setHistoryOpen (! history.isVisible()); };
    historyBtn.setTooltip ("Browse undo and redo states");
    history.close.onClick = [this] { setHistoryOpen (false); historyBtn.grabKeyboardFocus(); };
    // v70: refresh the list right after a restore, so a fast second click uses the new (relative) steps, not stale ones
    history.onRestore = [this] (int steps) { navigateHistory (steps, true); history.version = -1; history.refresh (proc); };
    zoomOut.onClick = [this] { canvas.setZoom (canvas.getZoom() / 1.2f); };
    zoomIn.onClick = [this] { canvas.setZoom (canvas.getZoom() * 1.2f); };
    zoomFit.onClick = [this] { canvas.frameAll(); };
    zoomFit.setVisible (false);
    zoomOut.setTooltip ("Zoom out (-, Ctrl+mouse wheel)");
    zoomIn.setTooltip ("Zoom in (+, Ctrl+mouse wheel)");
    tidyBtn.onClick = [this] { canvas.autoArrange (true); };
    tidyBtn.setTooltip ("Auto-arrange modules by signal flow");
    browserBtn.onClick = [this] { showBrowser = browserBtn.getToggleState(); browser.setVisible (showBrowser); resized(); };
    inspectorBtn.onClick = [this] { showInspector = inspectorBtn.getToggleState(); inspector.setVisible (showInspector); resized(); };
    debugBtn.onClick = [this] { showDebug = debugBtn.getToggleState(); sgui::toolchain::settings().setValue ("uiDebuggerVisible", showDebug); sgui::toolchain::settings().saveIfNeeded(); debug.setVisible (showDebug); divider.setVisible (showDebug); resized(); };
    glBtn.onClick = [this] { setGL (glBtn.getToggleState()); };
    scopeBtn.setVisible (false);                        // v35: replaced by the inline scope in the top bar

    canvas.onSelectionChanged = [this] (int id)
    {
        inspector.setNode (id);
        // v36: history entries name the module being edited
        juce::String nm;
        { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (id)) nm = juce::String (n->node->spec.name) + " " + juce::String (n->id); }
        proc.undoContext = nm;
        browser.selectionChanged();                    // v37: "Fits selected" follows the selection
    };
    browser.selectionOutputs = [this]
    {
        std::vector<sg::SigType> t;
        const int id = canvas.primarySelection();
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (id)) for (auto& o : n->node->spec.outs) t.push_back (o.type);
        return t;
    };
    canvas.onOpenEditor = [this] (int id) { openEditorFor (id); };
    panel.onOpenModuleEditor = [this] (int id) { openEditorFor (id); };
    build.setOnOpenModuleEditor (panel.onOpenModuleEditor);
    panel.onOpenCode = [this] (int id) { canvas.openCodeFor (id); };   // v40: "</>" on PANEL components = the grid's code action
    canvas.onProbe = [this] (int node, int port) { debug.setProbe (node, port); if (! showDebug) debugBtn.triggerClick(); };
    canvas.onStatus = [this] (const juce::String& s) { status = s; repaint (0, getHeight() - 22, getWidth(), 22); };
    browser.onAdd = [this] (const std::string& type) { canvas.addModule (type, canvas.viewCentreWorld()); };
    browser.onAddPlugin = [this] (const juce::PluginDescription& d) { canvas.addPluginDescription (d, canvas.viewCentreWorld()); };
    browser.onAddMacroFile = [this] (const juce::File& f) { canvas.insertMacroFile (f, canvas.viewCentreWorld()); };
    browser.onAddCodeFile = [this] (const juce::File& f) { canvas.insertCodeFile (f, canvas.viewCentreWorld()); };
    browser.onAddPluginFile = [this]
    {
        pluginFileChooser = std::make_unique<juce::FileChooser> ("Add a plugin", juce::File(), "*.vst3");
        pluginFileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectDirectories,
                                        [this] (const juce::FileChooser& fc)
                                        {
                                            const auto f = fc.getResult();
                                            if (f != juce::File()) canvas.addPluginFile (f, canvas.viewCentreWorld());
                                        });
    };
    inspector.onOpenEditor = [this] (int id) { openEditorFor (id); };
    inspector.onQuickBrowse = [this] (int id) { openQuickBrowser (id); };
    canvas.onQuickBrowse = [this] (int id) { openQuickBrowser (id); };
    inspector.onStructureChanged = [this] { canvas.repaint(); };
    quickModuleBrowser.onClose = [this] { canvas.grabKeyboardFocus(); };
    quickModuleBrowser.onApplied = [this] { canvas.repaint(); inspector.repaint(); repaint(); };   // full editors redraw with the new settings
    quickModuleBrowser.onAdd = [this] (const std::string& type)
    {
        auto position = canvas.viewCentreWorld();
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (const auto* source = proc.patch.find (quickModuleBrowser.contextNode()))
                position = { source->x + 300.0f, source->y };
        }
        const int added = canvas.addModule (type, position);
        if (added >= 0) { canvas.select (added); canvas.centreOn (added); }
    };
    partialEditor.onClose = [this] { stopEditorAudition(); partialEditor.setVisible (false); restorePlaybackFocus(); };
    partialEditor.onOpenWarps = [this] (int id)
    {
        if (! oscEditor.open (id)) return;
        hideOverlays(); oscEditor.setVisible (true); oscEditor.toFront (true); resized();
    };
    moduleEditor.onClose = [this] { moduleEditor.setVisible (false); proc.openModuleEditorId = -1; restorePlaybackFocus(); };
    chronoEditor.onClose = [this] { chronoEditor.setVisible (false); restorePlaybackFocus(); };
    seqEditor.onClose = [this] { seqEditor.setVisible (false); restorePlaybackFocus(); };
    wtEditor.onClose = [this] { stopEditorAudition(); wtEditor.setVisible (false); restorePlaybackFocus(); };
    resoEditor.onClose = [this] { stopEditorAudition(); resoEditor.setVisible (false); restorePlaybackFocus(); };
    oscEditor.onClose = [this] { oscEditor.setVisible (false); restorePlaybackFocus(); };
    modernEditor.onClose = [this] { modernEditor.setVisible (false); restorePlaybackFocus(); };
    msegEditor.onClose = [this] { msegEditor.setVisible (false); restorePlaybackFocus(); };
    resynthEditor.onClose = [this] { resynthEditor.setVisible (false); restorePlaybackFocus(); };
    resynthXEditor.onClose = [this] { resynthXEditor.setVisible (false); restorePlaybackFocus(); };
    m10Editor.onClose = [this] { stopEditorAudition(); m10Editor.setVisible (false); restorePlaybackFocus(); };
    debug.onHeatToggled = [this] (bool b) { canvas.showHeat = b; };
    browserW = sgui::toolchain::settings().getIntValue ("uiBrowserWidth", 230);
    inspectorW = sgui::toolchain::settings().getIntValue ("uiInspectorWidth", 300);
    {   // just above the grid canvas, below every overlay (module editors, history, help)
        const int z = getIndexOfChildComponent (&canvas) + 1;
        addChildComponent (browserSplit, z); addChildComponent (inspectorSplit, z);
    }
    browserSplit.ghost = inspectorSplit.ghost = true;
    browserSplit.onDrag = [this] (int dx) { browserW = browser.getWidth() + dx; resized(); };
    inspectorSplit.onDrag = [this] (int dx) { inspectorW = inspector.getWidth() - dx; resized(); };
    browserSplit.onEnd = inspectorSplit.onEnd = [this] { savePanelLayout(); };
    browserSplit.onDoubleClick = inspectorSplit.onDoubleClick = [this] { resetPanelLayout(); };
    browserSplit.setTooltip ("Drag to resize the Modules panel (double-click resets)");
    inspectorSplit.setTooltip ("Drag to resize the Inspector (double-click resets)");
    divider.onDrag = [this] (int dy) { debugH = juce::jlimit (120, getHeight() - 260, debugH - dy); resized(); };

    setResizable (true, true);
    const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    const auto workBounds = display != nullptr ? display->userBounds.toNearestInt() : juce::Rectangle<int>();
    const int availableWidth = display != nullptr ? juce::jmax (1, workBounds.getWidth()) : proc.preferredEditorWidth;
    // Leave room for the standalone window frame or the host's plugin title bar.
    const int availableHeight = display != nullptr ? juce::jmax (1, workBounds.getHeight() - 48) : proc.preferredEditorHeight;
    const int minWidth = juce::jmin (proc.preferredEditorWidth, availableWidth);
    const int minHeight = juce::jmin (proc.preferredEditorHeight, availableHeight);
    // the editor may grow to any window size (maximised windows and large or multiple displays): a smaller maximum
    // left the window's own background visible as a coloured border around the editor while resizing
    juce::ignoreUnused (availableWidth);
    const int maxWidth = 8192;
    const int maxHeight = 8192;
    setResizeLimits (minWidth, minHeight, maxWidth, maxHeight);
    if (auto* c = getConstrainer()) c->setMinimumOnscreenAmounts (200, 200, 200, 200);
    setSize (juce::jlimit (minWidth, maxWidth, proc.editorW), juce::jlimit (minHeight, maxHeight, proc.editorH));
    // v55: a module editor that was open when the window closed (DAW minimise / hide) opens again
    if (proc.openModuleEditorId >= 0)
    {
        juce::Component::SafePointer<SpectraGridEditor> safe (this);
        const int reopen = proc.openModuleEditorId;
        juce::MessageManager::callAsync ([safe, reopen]
        {
            if (safe == nullptr) return;
            bool exists = false;
            { const juce::ScopedLock sl (safe->proc.patchLock); exists = safe->proc.patch.find (reopen) != nullptr; }
            if (exists) safe->openEditorFor (reopen); else safe->proc.openModuleEditorId = -1;
        });
    }
    setGL (proc.useOpenGL);
    syncTopBar();
    lastPatchVersion = proc.patchVersion.load();
    startTimerHz (10);
    displayFrameSync = juce::VBlankAttachment (this, [this] (double timestampSec)
    {
        proc.engine.notifyDisplayRefresh (timestampSec);
        canvas.refreshAtDisplayRate();
        if (moduleEditor.isShowing()) moduleEditor.refreshAtDisplayRate();
        if (resoEditor.isShowing()) resoEditor.refreshAtDisplayRate();
        if (m10Editor.isShowing()) m10Editor.refreshAtDisplayRate();
        for (auto* c : { (juce::Component*) &partialEditor, (juce::Component*) &seqEditor, (juce::Component*) &chronoEditor, (juce::Component*) &wtEditor,
                         (juce::Component*) &oscEditor,
                         (juce::Component*) &modernEditor, (juce::Component*) &msegEditor, (juce::Component*) &resynthEditor,
                         (juce::Component*) &resynthXEditor })
            if (c->isShowing()) c->repaint();
        if (panel.isShowing() && proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0) panel.repaint();
    });
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<SpectraGridEditor> (this)]
    {
        if (!safe) return;
        safe->canvas.frameAll();
        if (safe->canvas.isShowing()) safe->canvas.grabKeyboardFocus();
        else if (safe->isShowing()) safe->grabKeyboardFocus();
    });
   #if SG_EMBEDDED_PATCH
    // exported product: open on the designed panel, in play mode
    if (! panel.isEmpty()) { panel.setEditMode (false); panelTab.setToggleState (true, juce::dontSendNotification); showPanel (true); }
   #endif
}

SpectraGridEditor::~SpectraGridEditor()
{
    proc.outputScopeEnabled.store (false, std::memory_order_relaxed);
    qwertyAllOff();
    canvas.removeKeyListener (this); removeKeyListener (this);
    for (auto& rs : randomSlots) if (rs->anchor) rs->anchor->removeComponentListener (rs.get());
    stopEditorAudition();
    stopTimer();
   #if ! SG_NO_OPENGL
    gl.detach();
   #endif
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

void SpectraGridEditor::PauseButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    const bool blink = paused && (juce::Time::getMillisecondCounter() / 450) % 2 == 0;
    g.setColour (paused ? sgui::col::error.withAlpha (blink ? 0.95f : 0.6f) : (over ? sgui::col::nodeHi : sgui::col::panel2));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (paused ? sgui::col::error : sgui::col::outline); g.drawRoundedRectangle (r, 4.0f, 1.0f);
    auto c = r.reduced (r.getWidth() * 0.3f, r.getHeight() * 0.28f);
    g.setColour (paused ? juce::Colours::white : (down ? sgui::col::accent : sgui::col::text));
    if (paused)
    {
        juce::Path tri; tri.addTriangle (c.getX() + 1.0f, c.getY(), c.getX() + 1.0f, c.getBottom(), c.getRight() + 1.0f, c.getCentreY());
        g.fillPath (tri);
    }
    else
    {
        const float w = c.getWidth() * 0.36f;
        g.fillRect (c.withWidth (w)); g.fillRect (c.withX (c.getRight() - w).withWidth (w));
    }
}

void SpectraGridEditor::showBuild()
{
    showPanel (false);
    buildMode = true;
    glBtn.setVisible (false);
    hideOverlays();
    for (auto* c : { (juce::Component*) &canvas, (juce::Component*) &browser, (juce::Component*) &inspector, (juce::Component*) &debug,
                     (juce::Component*) &divider, (juce::Component*) &zoomOut, (juce::Component*) &zoomIn,
                     (juce::Component*) &tidyBtn, (juce::Component*) &inspectorBtn, (juce::Component*) &debugBtn,
                     (juce::Component*) &panTg, (juce::Component*) &mapTg })
        c->setVisible (false);
    build.setVisible (true);
    build.toFront (false);
    gridTab.setToggleState (false, juce::dontSendNotification);
    panelTab.setToggleState (false, juce::dontSendNotification);
    buildTab.setToggleState (true, juce::dontSendNotification);
    resized();
}

void SpectraGridEditor::showHelp()
{
    hideOverlays();
    helpPanel.setVisible (true);
    helpPanel.toFront (true);
    resized();
    // F1 with one module selected opens its live module reference; otherwise the search field gets focus
    bool opened = false;
    if (const auto ids = canvas.getSelectedModuleIds(); ids.size() == 1)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (ids.front()); n != nullptr && n->node != nullptr)
            opened = helpPanel.showModule (juce::String (n->node->spec.name));
    }
    if (! opened) helpPanel.focusSearch();
}

void SpectraGridEditor::showPanel (bool p)
{
    labMode = false;
    if (dspLab) dspLab->setVisible (false);
    labTab.setToggleState (false, juce::dontSendNotification);
    hideOverlays();
    buildMode = false;
    build.setVisible (false);
    buildTab.setToggleState (false, juce::dontSendNotification);
    panelMode = p;
    glBtn.setVisible (false);                       // GPU rendering toggle: Options > View
    panel.setVisible (p);
    if (p)
    {
        panel.loadFromPatch();
        bool hasSavedLayout = false;
        {
            const juce::ScopedLock lock (proc.patchLock);
            hasSavedLayout = ! proc.patch.panelData.empty();
        }
        if (panel.isEmpty() && ! hasSavedLayout)
        {
            proc.pushUndo ("Start panel layout");
            panel.startLayout();
        }
        if (!panelOpened)
        {
            panel.setEditMode (false);
            panelOpened = true;
        }
        panel.toFront (false);
    }
    for (auto* c : { (juce::Component*) &canvas, (juce::Component*) &browser, (juce::Component*) &inspector, (juce::Component*) &debug,
                     (juce::Component*) &divider, (juce::Component*) &zoomOut, (juce::Component*) &zoomIn,
                     (juce::Component*) &tidyBtn, (juce::Component*) &inspectorBtn, (juce::Component*) &debugBtn,
                     (juce::Component*) &panTg, (juce::Component*) &mapTg })
        c->setVisible (! p);
    if (! p)
    {
        browser.setVisible (showBrowser); inspector.setVisible (showInspector);
        debug.setVisible (showDebug); divider.setVisible (showDebug);
    }
    gridTab.setToggleState (! p, juce::dontSendNotification);
    panelTab.setToggleState (p, juce::dontSendNotification);
    resized();
    if (p && isShowing()) grabKeyboardFocus();
}

void SpectraGridEditor::setGL (bool on)
{
    proc.useOpenGL = on;
   #if ! SG_NO_OPENGL
    if (on && ! gl.isAttached())
    {
        gl.setRenderer (&glBackground);
        gl.setComponentPaintingEnabled (true);
        gl.attachTo (*this);
    }
    else if (! on && gl.isAttached()) gl.detach();
   #endif
}

void SpectraGridEditor::syncTopBar()
{
    const juce::ScopedLock sl (proc.patchLock);
    if (voicesBox.indexOfItemId (proc.patch.settings.voices) < 0) voicesBox.addItem (juce::String (proc.patch.settings.voices), proc.patch.settings.voices);
    voicesBox.setSelectedId (proc.patch.settings.voices, juce::dontSendNotification);
    modeBox.setSelectedId ((int) proc.patch.settings.mode + 1, juce::dontSendNotification);
    glide.setValue (proc.patch.settings.glideMs, juce::dontSendNotification);
}

void SpectraGridEditor::applySettingsFromTopBar()
{
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto& s = proc.patch.settings;
        const auto voices = juce::jmax (1, voicesBox.getSelectedId());
        const auto mode = (sg::VoiceMode) juce::jmax (0, modeBox.getSelectedId() - 1);
        if (s.voices == voices && s.mode == mode) return;
        proc.pushUndo (s.voices != voices ? "Voice count" : "Voice mode");
        s.voices = voices;
        s.mode = mode;
    }
    proc.requestCompile();
}

void SpectraGridEditor::refreshTooltips()
{
    const bool enabled = sgui::toolchain::settings().getBoolValue ("uiTooltips", true);
    if (enabled && ! tooltipWindow) tooltipWindow = std::make_unique<juce::TooltipWindow> (this, 600);
    else if (! enabled && tooltipWindow) tooltipWindow.reset();
}

void SpectraGridEditor::timerCallback()
{
    if (!qwertyDown.empty())
    {
        auto* focused = juce::Component::getCurrentlyFocusedComponent();
        if (focused == nullptr || (focused != this && !isParentOf (focused))) qwertyAllOff();
        else keyStateChanged (false, focused);
    }
    refreshTooltips();
    proc.checkOversampleChanges();                             // (the output scope refreshes itself at 60 fps)
    if (proc.noticeCount() != lastNotice)                     // v17: latency / MIDI learn / tuning messages
    {
        status = proc.getNotice (lastNotice);
        repaint();
    }
    if (voicesBox.getSelectedId() != proc.patch.settings.voices || modeBox.getSelectedId() != (int) proc.patch.settings.mode + 1
        || std::abs ((float) glide.getValue() - proc.patch.settings.glideMs) > 0.01f) syncTopBar();      // e.g. set from the panel keybed
    if (proc.needsArrange.exchange (false))
    {
        canvas.structureChanged();
        canvas.autoArrange (false);
        lastPatchVersion = -1;
    }
    if (proc.patchVersion.load() != lastPatchVersion)
    {
        lastPatchVersion = proc.patchVersion.load();
        canvas.structureChanged();
        inspector.setNode (canvas.getPrimarySelection());
        if (partialEditor.isVisible()) partialEditor.setNode (partialEditor.getNode());
        syncTopBar();
        presetBar.repaint();
    }
    {
        auto& host = sghost::PluginHost::get();
        host.ensureAutomaticScan();
        static int lastList = -1;
        if (host.isScanning()) { status = host.getStatus(); repaint (0, getHeight() - 22, getWidth(), 22); }
        else if (host.listVersion.load() != lastList && lastList >= 0) { status = host.getStatus(); repaint (0, getHeight() - 22, getWidth(), 22); }
        lastList = host.listVersion.load();
    }
    if (! panel.isRecallingSnapshot() && ! juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown())
        proc.finishUndoEdit();
    if (history.isVisible()) history.refresh (proc);
    undoBtn.setEnabled (proc.canUndo());
    redoBtn.setEnabled (proc.canRedo());
    if (++ramTick >= 5) { ramTick = 0; ramBytes = sg::processMemoryBytes(); }
    {
        // the floating view toolbar belongs to the bare grid
        const bool overlay = history.isVisible() || partialEditor.isVisible() || moduleEditor.isVisible() || chronoEditor.isVisible() || seqEditor.isVisible() || wtEditor.isVisible() || resoEditor.isVisible() || oscEditor.isVisible() || modernEditor.isVisible() || msegEditor.isVisible() || resynthEditor.isVisible() || resynthXEditor.isVisible() || m10Editor.isVisible() || presetBrowser.isVisible() || helpPanel.isVisible();
        // v38: the code editor is docked beside the grid (script, C++ module and native module source alike), so the
        // grid stays live: module UIs and visualisations keep running while you edit code
        const bool showTools = ! panelMode && ! buildMode && ! overlay;
        canvas.setCovered (overlay || panelMode || buildMode);         // no canvas animation behind a full-window editor
        for (auto* b : { (juce::Component*) &zoomOut, (juce::Component*) &zoomIn, (juce::Component*) &tidyBtn,
                         (juce::Component*) &panTg, (juce::Component*) &mapTg })
            if (b->isVisible() != showTools) b->setVisible (showTools);
    }
    if (pauseBtn.paused != proc.isPausedNow()) { pauseBtn.paused = proc.isPausedNow(); }
    if (pauseBtn.paused) pauseBtn.repaint();
    {   // v41: a new warning (e.g. a module that would crackle where it is) is announced in the status bar
        const auto& rp = proc.getReport();
        std::string all; for (auto& w : rp.warnings) all += w + "\n";
        if (all != lastWarnings)
        {
            const bool added = rp.warnings.size() > 0 && all.size() > lastWarnings.size();
            lastWarnings = all;
            if (added)
            {
                status = "Warning: " + juce::String (rp.warnings.back()) + "   (click the warnings counter, bottom right, to see all)";
                repaint (0, getHeight() - 22, getWidth(), 22);
            }
        }
    }
    const auto& faults = proc.engine.stats.numericalFaults;
    const auto faultCount = faults.events.load (std::memory_order_acquire);
    if (faultCount != lastNumericalFault)
    {
        lastNumericalFault = faultCount;
        const auto origin = faults.latestOrigin.load (std::memory_order_relaxed);
        juce::String source;
        switch (origin)
        {
            case sg::NumericalFaults::mainInput: source = "main audio input"; break;
            case sg::NumericalFaults::sidechain: source = "sidechain input"; break;
            case sg::NumericalFaults::graphOutput: source = "graph output"; break;
            case sg::NumericalFaults::masterOutput: source = "master output"; break;
            case sg::NumericalFaults::oversizedBlock: source = "host block larger than the prepared audio buffer"; break;
            default:
            {
                const juce::ScopedTryLock lock (proc.patchLock);
                const auto* node = lock.isLocked() ? proc.patch.find (origin) : nullptr;
                source = node && node->node ? juce::String (node->node->spec.name) + " #" + juce::String (origin)
                                            : "module #" + juce::String (origin);
                break;
            }
        }
        status = (origin == sg::NumericalFaults::oversizedBlock ? juce::String ("Audio protection muted a ")
            : juce::String ("Numerical protection muted NaN / Inf at ")) + source
            + " (" + juce::String (faultCount) + " events)";
        repaint (0, getHeight() - 22, getWidth(), 22);
    }
    repaint (cpuMeterArea.getUnion (voiceMeterArea).getUnion (titleArea).getUnion (ramArea));
}

void SpectraGridEditor::openQuickBrowser (int id)
{
    // the related-module browser floats over the grid; place it before showing (it may never have been laid out)
    auto area = getLocalBounds().withTrimmedTop (topH).withTrimmedBottom (22);
    const int w = juce::jmin (680, juce::jmax (460, area.getWidth() * 2 / 3)), h = juce::jmin (460, juce::jmax (320, area.getHeight() * 3 / 4));
    quickModuleBrowser.setBounds (area.withSizeKeepingCentre (juce::jmin (w, area.getWidth()), juce::jmin (h, area.getHeight())));
    quickModuleBrowser.openFor (id);
    quickModuleBrowser.toFront (true);
}

void SpectraGridEditor::stopEditorAudition()
{
    if (editorAuditionNote < 0) return;
    proc.keyboardState.noteOff (1, editorAuditionNote, 0.0f);
    editorAuditionNote = -1;
}

void SpectraGridEditor::hideOverlays()
{
    juce::PopupMenu::dismissAllActiveMenus();
    backToCodeBtn.setVisible (false);
    setHistoryOpen (false);
    stopEditorAudition();
    for (auto* c : { (juce::Component*) &partialEditor, (juce::Component*) &moduleEditor, (juce::Component*) &quickModuleBrowser, (juce::Component*) &seqEditor, (juce::Component*) &chronoEditor, (juce::Component*) &wtEditor, (juce::Component*) &resoEditor, (juce::Component*) &oscEditor, (juce::Component*) &modernEditor, (juce::Component*) &msegEditor,
                      (juce::Component*) &resynthEditor, (juce::Component*) &resynthXEditor, (juce::Component*) &m10Editor, (juce::Component*) &presetBrowser, (juce::Component*) &codePanel, (juce::Component*) &helpPanel })
        c->setVisible (false);
}

void SpectraGridEditor::setHistoryOpen (bool open)
{
    historyBtn.setToggleState (open, juce::dontSendNotification);
    history.setVisible (open);
    if (open)
    {
        proc.finishUndoEdit();
        history.refresh (proc);
        history.toFront (false);
        history.list.grabKeyboardFocus();
    }
}

void SpectraGridEditor::navigateHistory (int steps, bool keepHistory)
{
    if (! proc.restoreHistory (steps)) return;
    hideOverlays();
    canvas.structureChanged();
    inspector.setNode (canvas.getPrimarySelection());
    if (panelMode) panel.loadFromPatch();
    syncTopBar();
    resized();
    if (keepHistory) setHistoryOpen (true);
}

void SpectraGridEditor::openPresetBrowser()
{
    hideOverlays();
    presetBrowser.setVisible (true);
    presetBrowser.toFront (true);
    resized();
}

void SpectraGridEditor::openEditorFor (int nodeId, bool fromCode)
{
    juce::String ed;
    std::shared_ptr<sg::Node> keep;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId); n && n->node) { ed = n->node->spec.editor; keep = n->node; }
    }
    auto show = [this, fromCode] (juce::Component& c)
    {
        hideOverlays();
        c.setVisible (true);
        c.toFront (true);
        backToCodeBtn.setVisible (fromCode);
        resized();
        if (&c == &moduleEditor) c.grabKeyboardFocus();
    };
    if (ed == "partials") { partialEditor.setNode (nodeId); show (partialEditor); }
    else if (ed == "chronoflow") { if (chronoEditor.open (nodeId)) show (chronoEditor); }
    else if (ed == "sequencer") { if (seqEditor.open (nodeId)) show (seqEditor); }
    else if (ed == "wavetable") { if (wtEditor.open (nodeId)) show (wtEditor); }
    else if (ed == "resonator") { if (resoEditor.open (nodeId)) show (resoEditor); }
    else if (ed == "resynth") { if (resynthEditor.open (nodeId)) show (resynthEditor); }
    else if (ed == "resynthx") { if (resynthXEditor.open (nodeId)) show (resynthXEditor); }
    else if (ed == "matrix10") { if (m10Editor.open (nodeId)) show (m10Editor); }
    else if (ed == "convolver" && ! fromCode)
    {
        // double-click: load an impulse response (any audio file)
        irChooser = std::make_unique<juce::FileChooser> ("Load an impulse response", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
        irChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                [this, nodeId] (const juce::FileChooser& fc) { if (fc.getResult().existsAsFile() && sgui::loadFileIntoNode (proc, nodeId, fc.getResult())) canvas.repaint(); });
    }
    else if (keep != nullptr && sgui::MsegEditor::handles (keep->spec)) { if (msegEditor.open (nodeId)) show (msegEditor); }
    else if (keep != nullptr && sgui::ModernEditor::handles (keep->spec)) { if (modernEditor.open (nodeId)) show (modernEditor); }
    else if (keep != nullptr && sgui::OscEditor::handles (keep->spec)) { if (oscEditor.open (nodeId)) show (oscEditor); }
    else if (ed == "script" || ed == "cppcode") { if (codePanel.openScript (nodeId)) { show (codePanel); canvas.centreOn (nodeId); } }
    else if (ed == "plugin")
    {
        if (auto* hp = dynamic_cast<sghost::HostedPluginNode*> (keep.get()))
        {
            if (hp->isLoaded()) hp->openEditorWindow();
            else canvas.showPluginMenu (nodeId);
        }
    }
    else if (moduleEditor.open (nodeId)) { show (moduleEditor); proc.openModuleEditorId = nodeId; }
    else if (ed == "sample") { canvas.select (nodeId); inspector.setNode (nodeId); inspector.loadSample(); }
}

void SpectraGridEditor::showPatchMenu()
{
    juce::PopupMenu m, templates, moduleEditors;
    std::vector<int> editorNodes;
    if (panelMode || buildMode)
    {
        const juce::ScopedLock lock (proc.patchLock);
        for (const auto& entry : proc.patch.nodes)
        {
            if (!entry.node) continue;
            const auto& spec = entry.node->spec;
            if (spec.editor.empty() && !sgui::OscEditor::handles (spec)
                && !sgui::ModernEditor::handles (spec) && !sgui::MsegEditor::handles (spec)) continue;
            editorNodes.push_back (entry.id);
            const auto title = entry.label.empty() ? spec.name : entry.label;
            moduleEditors.addItem (10000 + int (editorNodes.size()), juce::String (title) + " #" + juce::String (entry.id));
        }
        m.addSubMenu ("Open module editor", moduleEditors, !editorNodes.empty());
    }
    const auto names = SpectraGridProcessor::templateNames();
    m.addSectionHeader ("Create");
    m.addItem (4, "New plugin from current patch...  (Build tab)");
    for (int i = 0; i < names.size(); ++i)
    {
        auto label = names[i].startsWith ("Start: ") ? names[i].fromFirstOccurrenceOf ("Start: ", false, false) : names[i];
        templates.addItem (100 + i, label);
    }
    m.addSubMenu ("New patch from template...", templates);
    m.addSeparator();
    m.addSectionHeader ("Patch");
    m.addItem (9, "Preset browser...");
    m.addItem (1, "Open patch...");
    m.addItem (2, "Save");
    m.addItem (3, "Save as...");
    juce::PopupMenu mpe, mode, eng, settings;
    mpe.addItem (20, "MPE mode (per-note bend / pressure / slide)", true, proc.patch.settings.mpe);
    for (int i = 0; i < 4; ++i) { const int rng[] = { 12, 24, 48, 96 }; mpe.addItem (21 + i, "Per-note bend range " + juce::String (rng[i]) + " st", true, (int) proc.patch.settings.mpeBendRange == rng[i]); }
    settings.addSubMenu ("MPE", mpe);
    const auto gm = proc.patch.settings.gridMode;
    mode.addItem (30, "Instrument", true, gm == sg::GridMode::Instrument);
    mode.addItem (31, "Audio FX (process the audio input)", true, gm == sg::GridMode::AudioFX);
    mode.addItem (32, "Note FX (MIDI Out modules send notes to the host)", true, gm == sg::GridMode::NoteFX);
    mode.addSeparator();
    mode.addItem (33, "Note FX: pass incoming MIDI through", gm == sg::GridMode::NoteFX, proc.patch.settings.midiThru);

    settings.addSubMenu ("Mode", mode);
    eng.addItem (40, "Feedback loops: 1 sample (per-sample, like a DSP core)", true, proc.patch.settings.feedbackMode == 0);
    eng.addItem (41, "Feedback loops: 1 block (cheaper, 8-64 samples late)", true, proc.patch.settings.feedbackMode == 1);
    eng.addSeparator();
    // one name everywhere: "C++ compiler" (+ the detected compiler, or "not found")
    const juce::String cxxName = sgui::NativeCompiler::get().compilerAvailable() ? sgui::NativeCompiler::get().compilerName() : juce::String ("not found - safe VM");
    eng.addItem (42, "Code modules: compile to native code  (C++ compiler: " + cxxName + ")",
                 true, sg::script::nativeEnabled().load());
    settings.addSubMenu ("Engine", eng);
    {
        juce::PopupMenu tun;
        tun.addSectionHeader ("Now: " + juce::String (proc.engine.tuningStatus()));
        tun.addItem (50, "Load Scala scale (.scl)...");
        tun.addItem (51, "Load keyboard mapping (.kbm)...", ! proc.patch.settings.tuningScl.empty());
        tun.addItem (52, "12-TET (reset)", ! proc.patch.settings.tuningScl.empty() || ! proc.patch.settings.tuningKbm.empty());
        tun.addSeparator();
        tun.addItem (53, sg::mts::available() ? juce::String ("Follow an MTS-ESP master (") + (proc.engine.mtsConnected() ? "connected)" : "no master loaded)")
                                              : juce::String ("MTS-ESP (not compiled in - see the manual)"),
                     sg::mts::available(), proc.patch.settings.mtsEsp);
        settings.addSubMenu ("Tuning", tun);
    }
    // Shared Options menu: available in every wrapper, not just Standalone.
    juce::PopupMenu processing;
    processing.addItem (35, "Instrument (MIDI)", true, gm == sg::GridMode::Instrument && ! proc.patch.settings.audioVoices);
    processing.addItem (36, "Audio FX (Polyphonic)", true, gm == sg::GridMode::AudioFX && proc.patch.settings.audioVoices);
    processing.addItem (37, "Audio FX (Global)", true, gm == sg::GridMode::AudioFX && ! proc.patch.settings.audioVoices);
    processing.addItem (38, "Note FX", true, gm == sg::GridMode::NoteFX);
    processing.addSeparator();
    processing.addSectionHeader ("Audio voices: " + juce::String (proc.patch.settings.voices) + " (adjust in Voices toolbar)");
    processing.addSectionHeader ("Polyphonic audio: automatic voice-sum normalization");
    m.addSubMenu ("Audio Processing Mode", processing);
    m.addSubMenu ("Settings", settings);
    juce::PopupMenu appearance;
    appearance.addItem (70, "Enable Tooltips", true, sgui::toolchain::settings().getBoolValue ("uiTooltips", true));
    appearance.addSeparator();
    appearance.addItem (71, "Modules panel", true, showBrowser);
    appearance.addItem (72, "GPU (OpenGL) accelerated rendering", true, proc.useOpenGL);
    m.addSubMenu ("Appearance", appearance);
    juce::PopupMenu gridMenu;
    gridMenu.addItem (73, "Show Minimap", true, canvas.showMinimap);
    gridMenu.addItem (74, "Reset Layout (panel widths)");
    m.addSubMenu ("Grid", gridMenu);
    juce::PopupMenu mlMenu;                               // v67 local ML analysis (experimental)
    mlMenu.addItem (75, "Neural onset analysis (experimental)", true, sg::ml::enabled().load());
    mlMenu.addItem (79, "Audio to MIDI (polyphonic notes)...");
    m.addSubMenu ("Analysis", mlMenu);
    m.addItem (61, "Play with the computer keyboard  (A-K notes, W E T Y U sharps, Z/X octave, C/V velocity)", true, qwertyOn);
    if (isStandalone())
    {
        m.addSeparator();
        m.addSectionHeader ("Standalone");
        m.addItem (60, "Clear canvas");
        m.addSeparator();
    }
    m.addItem (11, "C++ compiler setup (free LLVM Clang)...  (C++ compiler: " + sgui::NativeCompiler::get().compilerName() + ")");
    m.addItem (10, "Help and module reference...  (F1)");
    m.addItem (6, "Keyboard shortcuts");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (patchBtn),
        [this, editorNodes, safe = juce::Component::SafePointer<SpectraGridEditor> (this)] (int r)
    {
        if (!safe) return;
        patchMenuClosedAt = juce::Time::getMillisecondCounterHiRes();
        if (r > 10000)
        {
            const auto index = size_t (r - 10001);
            if (index < editorNodes.size()) openEditorFor (editorNodes[index]);
            return;
        }
        if (r >= 100) { proc.pushUndo ("template"); proc.loadTemplate (r - 100); presetBrowser.library.currentKey = "factory:" + SpectraGridProcessor::templateNames()[r - 100]; canvas.clearSelection(); return; }
        if (r == 70)
        {
            auto& prefs = sgui::toolchain::settings();
            prefs.setValue ("uiTooltips", ! prefs.getBoolValue ("uiTooltips", true));
            prefs.saveIfNeeded(); refreshTooltips(); return;
        }
        if (r == 71) { showBrowser = ! showBrowser; browserBtn.setToggleState (showBrowser, juce::dontSendNotification); browser.setVisible (showBrowser && ! panelMode && ! buildMode); resized(); return; }
        if (r == 79) { sgui::runAudioToMidi (120.0); return; }
        if (r == 75)
        {
            const bool on = ! sg::ml::enabled().load();
            sg::ml::enabled().store (on);
            sgui::toolchain::settings().setValue ("neuralOnsets", on);
            return;
        }
        if (r == 73) { canvas.showMinimap = ! canvas.showMinimap; canvas.onMinimapToggled(); canvas.repaint(); return; }
        if (r == 74) { resetPanelLayout(); return; }
        if (r == 72) { glBtn.setToggleState (! proc.useOpenGL, juce::dontSendNotification); setGL (! proc.useOpenGL); return; }
        if (r == 1)
        {
            chooser = std::make_unique<juce::FileChooser> ("Open patch", proc.lastPatchFile, "*.sgpatch");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
            {
                if (fc.getResult().existsAsFile() && proc.loadPatchFile (fc.getResult())) { presetBrowser.library.currentKey = fc.getResult().getFullPathName(); canvas.clearSelection(); if (canvas.hasOverlaps()) canvas.autoArrange (false); else canvas.frameAll(); }
            });
        }
        else if (r == 2 && proc.lastPatchFile != juce::File()) proc.savePatchFile (proc.lastPatchFile);
        else if (r == 2 || r == 3)
        {
            chooser = std::make_unique<juce::FileChooser> ("Save patch", proc.lastPatchFile == juce::File()
                          ? juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (juce::String (proc.patch.name) + ".sgpatch")
                          : proc.lastPatchFile, "*.sgpatch");
            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& fc)
            {
                auto f = fc.getResult();
                if (f == juce::File()) return;
                proc.patch.name = f.getFileNameWithoutExtension().toStdString();
                proc.savePatchFile (f.withFileExtension ("sgpatch"));
            });
        }
        else if (r == 9) openPresetBrowser();
        else if (r == 60) clearCanvas();
        else if (r == 61)
        {
            qwertyOn = ! qwertyOn;
            auto& preferences = sgui::toolchain::settings();
            preferences.setValue ("computerKeyboardNotes", qwertyOn);
            preferences.saveIfNeeded();
            if (! qwertyOn) qwertyAllOff();
            status = qwertyOn ? "Computer keyboard plays notes: A-K = C" + juce::String (qwertyOct - 1) + "..., Z / X = octave, C / V = velocity" : "Computer keyboard: off";
            repaint (0, getHeight() - 22, getWidth(), 22);
            if (canvas.isShowing()) canvas.grabKeyboardFocus();
            else if (isShowing()) grabKeyboardFocus();
        }
        else if (r == 10) showHelp();
        else if (r == 50 || r == 51)
        {
            const bool kbm = r == 51;
            chooser = std::make_unique<juce::FileChooser> (kbm ? "Load a Scala keyboard mapping" : "Load a Scala scale", proc.lastPatchFile.getParentDirectory(), kbm ? "*.kbm" : "*.scl");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, kbm] (const juce::FileChooser& fc)
            {
                if (! fc.getResult().existsAsFile()) return;
                juce::String err;
                if (! proc.loadTuningFile (fc.getResult(), kbm, err)) { status = "Tuning not loaded: " + err; repaint(); }
            });
        }
        else if (r == 52) proc.resetTuning();
        else if (r == 53)
        {
            proc.pushUndo ("MTS-ESP");
            { const juce::ScopedLock sl (proc.patchLock); proc.patch.settings.mtsEsp = ! proc.patch.settings.mtsEsp; }
            proc.requestCompile();
        }
        else if (r == 11)
        {
            juce::Component::SafePointer<SpectraGridEditor> se (this);
            sgui::freetc::showInstallDialog ([se]
            {
                if (se == nullptr) return;
                se->status = "C++ compiler: " + sgui::NativeCompiler::get().compilerName();
                se->repaint();
            });
        }
        else if (r == 4) showBuild();
        else if (r == 8) Exporter::run (proc, this);
        else if (r == 5) proc.compileNow();
        else if (r == 7) { juce::Component::SafePointer<SpectraGridEditor> se (this); sghost::PluginHost::get().scanFromUI ([se] (const juce::String& t) { if (se) { se->status = t; se->repaint(); } }); }
        else if (r == 40 || r == 41)
        {
            proc.pushUndo ("feedback mode");
            { const juce::ScopedLock sl (proc.patchLock); proc.patch.settings.feedbackMode = r - 40; }
            proc.requestCompile();
            status = r == 40 ? "Feedback loops run sample by sample (1-sample delay)" : "Feedback loops are delayed by one internal block";
            repaint();
        }
        else if (r == 42)
        {
            const bool on = ! sg::script::nativeEnabled().load();
            sg::script::nativeEnabled().store (on);
            status = on ? "Code nodes run as native code (built in the background)" : "Code nodes run on the register VM";
            repaint();
        }
        else if (r >= 35 && r <= 38)
        {
            proc.pushUndo ("audio processing mode");
            {
                const juce::ScopedLock sl (proc.patchLock);
                proc.patch.settings.gridMode = r == 35 ? sg::GridMode::Instrument : r == 38 ? sg::GridMode::NoteFX : sg::GridMode::AudioFX;
                proc.patch.settings.audioVoices = r == 36;
            }
            proc.requestCompile();
            status = r == 36 ? "Polyphonic Audio FX: continuous voices, connect Audio In"
                   : r == 37 ? "Global Audio FX: connect Audio In"
                   : r == 38 ? "Note FX" : "Instrument: MIDI voices";
            repaint();
        }
        else if (r >= 30 && r <= 33)
        {
            proc.pushUndo ("mode");
            {
                const juce::ScopedLock sl (proc.patchLock);
                if (r == 33) proc.patch.settings.midiThru = ! proc.patch.settings.midiThru;
                else { proc.patch.settings.gridMode = (sg::GridMode) (r - 30); proc.patch.settings.audioVoices = false; }
            }
            proc.requestCompile();
            const auto gm2 = proc.patch.settings.gridMode;
            status = gm2 == sg::GridMode::NoteFX ? "Note FX: add a MIDI Out module; the BUILD tab now exports a MIDI-out plugin"
                   : gm2 == sg::GridMode::AudioFX ? "Audio FX: use Audio In; the BUILD tab now exports an effect plugin" : "Instrument mode";
            repaint();
        }
        else if (r >= 20 && r <= 24)
        {
            proc.pushUndo ("mpe");
            const juce::ScopedLock sl (proc.patchLock);
            if (r == 20) proc.patch.settings.mpe = ! proc.patch.settings.mpe;
            else { const float rng[] = { 12, 24, 48, 96 }; proc.patch.settings.mpeBendRange = rng[r - 21]; proc.patch.settings.mpe = true; }
            proc.requestCompile();
            status = proc.patch.settings.mpe ? "MPE on: MIDI channel 1 = global, 2-16 = per-note expression (add the MPE module to use pressure / slide)" : "MPE off";
        }
        else if (r == 6)
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Shortcuts",
                "Grid:\n  Right-click / double-click empty, Tab or Space: quick-add search (type, arrows, Enter)\n"
                "  Drag on empty space: marquee select (Shift adds, Ctrl toggles)   X on a module header: delete\n"
                "  Drop .vst3 files: load plugins   Drop .mid on a sequencer: import   Drop audio: sampler / wavetable\n  Drag output > empty space: add connected module\n"
                "  Drag from input: re-wire existing cable (shift: add a 2nd cable, inputs sum)\n  Right-click port / cable: probe in debugger\n"
                "  Double-click / Alt-click cable: delete\n  Wheel: pan, Ctrl+wheel / pinch: zoom, middle or Alt-drag: pan\n"
                "  Del: delete   Ctrl+D: duplicate   Ctrl+C / V: copy / paste   Ctrl+A: select all\n  Ctrl+Z / Ctrl+Y: undo / redo   F: frame all   + / -: zoom\n\n"
                "Knobs: drag (shift = fine), double-click or Ctrl-click = reset\nStep Sequencer display: drag to draw values. Ctrl-drag enables gates, Ctrl+Shift-drag mutes them. Double-click for the full editor.\n\n"
                "Editor: Ctrl+S save, Ctrl+O open");
    });
}

bool SpectraGridEditor::keyPressed (const juce::KeyPress& k)
{
    if (history.isVisible() && k.isKeyCode (juce::KeyPress::escapeKey))
    {
        setHistoryOpen (false);
        historyBtn.grabKeyboardFocus();
        return true;
    }
    if (k.isKeyCode (juce::KeyPress::F1Key)) { if (helpPanel.isVisible()) helpPanel.focusSearch(); else showHelp(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && helpPanel.isVisible()) { helpPanel.setVisible (false); resized(); canvas.grabKeyboardFocus(); return true; }
    if (k.getModifiers().isCommandDown() && k.getKeyCode() == 'S') { if (proc.lastPatchFile != juce::File()) proc.savePatchFile (proc.lastPatchFile); else showPatchMenu(); return true; }
    if (k.getModifiers().isCommandDown() && k.getKeyCode() == 'O') { showPatchMenu(); return true; }
    if (k.getModifiers().isCommandDown() && (k.getKeyCode() == 'N' || k.getKeyCode() == 'n')) { showPatchMenu(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && partialEditor.isVisible()) { partialEditor.setVisible (false); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && moduleEditor.isVisible()) { moduleEditor.setVisible (false); proc.openModuleEditorId = -1; return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && chronoEditor.isVisible()) { chronoEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && seqEditor.isVisible()) { seqEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && wtEditor.isVisible()) { wtEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && resoEditor.isVisible()) { resoEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.getModifiers().isCommandDown() && (k.getKeyCode() == 'P' || k.getKeyCode() == 'p')) { if (presetBrowser.isVisible()) presetBrowser.setVisible (false); else openPresetBrowser(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && presetBrowser.isVisible()) { presetBrowser.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && msegEditor.isVisible()) { msegEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && modernEditor.isVisible()) { modernEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && oscEditor.isVisible()) { oscEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && resynthEditor.isVisible()) { resynthEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && resynthXEditor.isVisible()) { resynthXEditor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && m10Editor.isVisible()) { stopEditorAudition(); m10Editor.setVisible (false); canvas.grabKeyboardFocus(); return true; }
    if (k.getModifiers().isCommandDown() && (k.isKeyCode ('Z') || k.isKeyCode ('Y')))
    {
        navigateHistory (k.isKeyCode ('Y') || k.getModifiers().isShiftDown() ? 1 : -1, history.isVisible());
        return true;
    }
    if (chronoEditor.isVisible() || seqEditor.isVisible() || wtEditor.isVisible() || history.isVisible()) return false;
    if (k.isKeyCode (juce::KeyPress::tabKey) && k.getModifiers().isCommandDown()) { showPanel (! panelMode); return true; }
    if ((k.getModifiers().isCommandDown() && k.getKeyCode() == '.') || k.getKeyCode() == juce::KeyPress::F12Key)
    { pauseBtn.triggerClick(); return true; }
   #if ! SG_EMBEDDED_PATCH
    if (k.getModifiers().isCommandDown() && (k.getKeyCode() == 'B' || k.getKeyCode() == 'b')) { showBuild(); build.startBuild(); return true; }
   #endif
    if (buildMode) return false;
    if (panelMode) return false;
    return canvas.keyPressed (k);
}

//------------------------------------------------------------------------------
void SpectraGridEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    auto top = getLocalBounds().removeFromTop (topH);
    // frosted header: vertical gradient, accent sheen on the left, hairline highlight + divider
    g.setGradientFill (juce::ColourGradient (col::panel2, 0.0f, 0.0f, col::panel, 0.0f, (float) topH, false));
    g.fillRect (top);
    {
        juce::ColourGradient sheen (col::accent.withAlpha (0.07f), 0.0f, 0.0f, col::accent.withAlpha (0.0f), (float) getWidth() * 0.45f, 0.0f, false);
        g.setGradientFill (sheen); g.fillRect (top);
    }
    g.setColour (juce::Colours::white.withAlpha (0.05f)); g.drawHorizontalLine (0, 0.0f, (float) getWidth());
    g.setColour (juce::Colours::black.withAlpha (0.5f)); g.drawHorizontalLine (topH - 1, 0.0f, (float) getWidth());
    g.setColour (col::outline.withAlpha (0.8f)); g.drawHorizontalLine (topH - 2, 0.0f, (float) getWidth());
    if (topH > 44) { g.setColour (col::outline.withAlpha (0.45f)); g.drawHorizontalLine (44, 12.0f, (float) getWidth() - 12.0f); }
    top = top.removeFromTop (44);

    // logo
    auto logo = top.removeFromTop (44).removeFromLeft (logoW + 8).reduced (12, 8);   // row 1 only
    // Open grid mark: a connected 3x3 node field with its upper-right cell open.
    const float gx = (float) logo.getX() + 3.0f, gy = (float) logo.getY() + 4.0f;
    const float step = logoW > 60 ? 9.0f : 5.0f;
    const float nodeSize = logoW > 60 ? 4.4f : 3.0f;
    const float centre = nodeSize * 0.5f;
    g.setColour (juce::Colour (0xff8e9cff).withAlpha (0.72f));
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 2; ++col)
            if (! (row == 0 && col == 1))
                g.drawLine (gx + (float) col * step + centre, gy + (float) row * step + centre,
                            gx + (float) (col + 1) * step + centre, gy + (float) row * step + centre, 1.3f);
    for (int row = 0; row < 2; ++row)
        for (int col = 0; col < 3; ++col)
            if (! (row == 0 && col == 2))
                g.drawLine (gx + (float) col * step + centre, gy + (float) row * step + centre,
                            gx + (float) col * step + centre, gy + (float) (row + 1) * step + centre, 1.3f);
    g.setColour (juce::Colour (0xff5ee8d2).withAlpha (0.72f));
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
        {
            if (row == 0 && col == 2) continue;
            const float x = gx + (float) col * step, y = gy + (float) row * step;
            g.setColour (juce::Colour::fromHSV (0.50f + 0.08f * (float) (row + col), 0.72f, 0.98f, 1.0f));
            g.fillEllipse (x, y, nodeSize, nodeSize);
        }
    if (logoW > 60)
    {
        g.setColour (col::text); g.setFont (uiFont (17.0f, true));
        g.drawText ("OPEN", logo.withTrimmedLeft (36), juce::Justification::topLeft);
        g.setColour (col::accent); g.setFont (uiFont (11.0f, true));
        g.drawText ("GRID", logo.withTrimmedLeft (36), juce::Justification::bottomLeft);
    }

    // title: drawn by the preset bar (badge for the FX modes, heart, previous / next, preset name)
    {
        const auto gm = proc.patch.settings.gridMode;
        const juce::String badge = gm == sg::GridMode::NoteFX ? "NOTE FX" : gm == sg::GridMode::AudioFX ? "AUDIO FX" : "";
        if (badge != presetBar.badge)
        {
            presetBar.badge = badge;
            presetBar.badgeColour = gm == sg::GridMode::NoteFX ? sgui::col::accent : sgui::col::accent2;
            presetBar.repaint();
        }
    }

    // meters
    const float load = proc.engine.stats.cpuLoad.load();
    {
        auto meter = [&] (juce::Rectangle<float> m, float frac, juce::Colour c, const juce::String& txt)
        {
            const float mr = m.getHeight() * 0.5f;
            g.setColour (col::bg); g.fillRoundedRectangle (m, mr);
            g.setColour (col::outline.withAlpha (0.7f)); g.drawRoundedRectangle (m.reduced (0.5f), mr, 1.0f);
            const auto fm = m.withWidth (juce::jmax (frac > 0.0f ? m.getHeight() : 0.0f, m.getWidth() * juce::jlimit (0.0f, 1.0f, frac)));
            g.setGradientFill (juce::ColourGradient (c.withAlpha (0.55f), fm.getX(), 0.0f, c.withAlpha (0.95f), fm.getRight(), 0.0f, false));
            g.fillRoundedRectangle (fm, mr);
            g.setColour (col::text); g.setFont (uiFont (9.5f, true));
            g.drawText (txt, m.reduced (4.0f, 0.0f), juce::Justification::centredLeft);
        };
        if (cpuMeterArea.isEmpty()) {} else {
        auto meterBounds = cpuMeterArea.toFloat();
        auto cpuMeter = meterBounds.removeFromTop (meterBounds.getHeight() * 0.5f - 1.0f); meterBounds.removeFromTop (2.0f);
        meter (cpuMeter, load, load > 0.8f ? col::error : (load > 0.5f ? col::warn : col::accent),
               "CPU " + sgui::fmt (load * 100.0f, 0) + "%  x" + juce::String (proc.engine.stats.threadsUsed.load()));
        const double mb = (double) ramBytes / (1024.0 * 1024.0);
        const float rf = sysRamBytes > 0 ? (float) ((double) ramBytes / (double) sysRamBytes) : 0.0f;
        meter (meterBounds, juce::jmax (0.02f, rf * 8.0f), rf > 0.08f ? col::warn : juce::Colour (0xff74b9ff),
               "RAM " + (mb >= 1024.0 ? sgui::fmt (mb / 1024.0, 2) + " GB" : sgui::fmt (mb, 0) + " MB")
               + (sysRamBytes > 0 ? " / " + sgui::fmt ((double) sysRamBytes / (1024.0 * 1024.0 * 1024.0), 0) + " GB" : juce::String()));
        }
    }
    const int av = proc.engine.stats.activeVoices.load(), lim = proc.engine.stats.voiceLimit.load();
    auto vm = voiceMeterArea.toFloat();
    if (! vm.isEmpty())
    {
    g.setColour (col::bg); g.fillRoundedRectangle (vm, 3.0f);
    const float cw = vm.getWidth() / (float) sg::kMaxVoices;
    for (int i = 0; i < sg::kMaxVoices; ++i)
    {
        g.setColour (i < av ? col::accent : (i < lim ? col::outline.brighter (0.2f) : col::outline.darker (0.3f)));
        g.fillRoundedRectangle (vm.getX() + (float) i * cw + 1.0f, vm.getY() + 3.0f, juce::jmax (1.0f, cw - 2.0f), vm.getHeight() - 6.0f, 1.2f);
    }
    }

    // status bar
    auto sb = getLocalBounds().removeFromBottom (22);
    g.setColour (col::panel); g.fillRect (sb);
    g.setColour (col::outline.withAlpha (0.7f)); g.drawHorizontalLine (sb.getY(), 0.0f, (float) getWidth());
    {   // live status dot: green when clean, amber with warnings
        const auto& rp = proc.getReport();
        const auto dc = ! rp.ok ? col::error : rp.warnings.empty() ? col::accent : col::warn;
        const auto dr = juce::Rectangle<float> (6.0f, 6.0f).withCentre ({ (float) sb.getX() + 12.0f, (float) sb.getCentreY() });
        g.setColour (dc.withAlpha (0.25f)); g.fillEllipse (dr.expanded (3.0f));
        g.setColour (dc); g.fillEllipse (dr);
        sb.removeFromLeft (14);
    }
    const auto& rep = proc.getReport();
    juce::String right;
    right << (! rep.ok ? "DSP compile failed | " : "DSP ready | ") << rep.numLive << " live / " << rep.numNodes << " modules  |  " << rep.numFeedback << " feedback  |  "
          << (int) rep.warnings.size() << " warnings  |  compiled in " << juce::String (rep.compileMs, 2) << " ms";
    g.setFont (uiFont (11.5f));
    g.setColour (! rep.ok ? col::error : rep.warnings.empty() ? col::textDim : col::warn);
    g.drawText (right, sb.reduced (10, 0), juce::Justification::centredRight);
    g.setColour (col::text);
    g.drawText (status, sb.reduced (10, 0).withTrimmedLeft (backToCodeBtn.isVisible() ? 106 : 0).withTrimmedRight (420), juce::Justification::centredLeft, true);
}

void SpectraGridEditor::paintOverChildren (juce::Graphics&) {}

// v41: the warnings counter in the status bar opens the list of warnings (standalone and VST3 alike)
void SpectraGridEditor::mouseDown (const juce::MouseEvent& e)
{
    const auto sb = getLocalBounds().removeFromBottom (22);
    if (sb.contains (e.getPosition()) && (e.x > getWidth() - 440 || e.x < 30)) showWarnings();
}

void SpectraGridEditor::showWarnings()
{
    const auto& rp = proc.getReport();
    juce::PopupMenu m;
    if (! rp.ok) m.addSectionHeader ("DSP compilation failed - open the full report");
    if (rp.warnings.empty() && rp.ok) m.addSectionHeader ("No warnings - the patch compiles cleanly");
    else
    {
        m.addSectionHeader (juce::String ((int) rp.warnings.size()) + " warning" + (rp.warnings.size() == 1 ? "" : "s"));
        int k = 0;
        for (auto& w : rp.warnings)
        {
            if (++k > 40) { m.addItem (-1, "...", false); break; }
            m.addItem (1000 + k, juce::String (w), true, false);
        }
    }
    m.addSeparator();
    m.addItem (1, "Copy all warnings", ! rp.warnings.empty());
    m.addItem (2, showDebug ? "Hide the Debugger" : "Open the Debugger (full compile report)");
    juce::Component::SafePointer<SpectraGridEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition().withMaximumNumColumns (1), [safe] (int r)
    {
        if (safe == nullptr || r == 0) return;
        const auto& rep = safe->proc.getReport();
        if (r == 1 || r > 1000)
        {
            juce::String txt;
            if (r == 1) { for (auto& w : rep.warnings) txt << w << "\n"; }
            else if ((size_t) (r - 1001) < rep.warnings.size()) txt = rep.warnings[(size_t) (r - 1001)];
            juce::SystemClipboard::copyTextToClipboard (txt);
            safe->status = r == 1 ? "Warnings copied to the clipboard" : "Warning copied to the clipboard";
            safe->repaint (0, safe->getHeight() - 22, safe->getWidth(), 22);
        }
        else if (r == 2) safe->debugBtn.triggerClick();
    });
}

//------------------------------------------------------------------------------
// v35 standalone tools
bool SpectraGridEditor::isStandalone() const noexcept
{
    return proc.wrapperType == juce::AudioProcessor::wrapperType_Standalone;
}

void SpectraGridEditor::clearCanvas()
{
    if (! isStandalone()) return;
    proc.pushUndo ("clear canvas");
    {
        const juce::ScopedLock sl (proc.patchLock);
        std::vector<int> ids;
        bool haveOut = false;
        for (auto& n : proc.patch.nodes)
        {
            if (n.node && n.node->spec.isAudioOut && n.parent < 0 && ! haveOut) { haveOut = true; continue; }   // keep one Audio Out
            ids.push_back (n.id);
        }
        for (int id : ids) proc.patch.remove (id);
        if (! haveOut) proc.patch.add ("audio_out", 400.0f, 200.0f);
    }
    proc.requestCompile();
    ++proc.patchVersion;
    canvas.clearSelection();
    inspector.setNode (-1);
    canvas.frameAll();
    canvas.repaint();
    status = "Canvas cleared (Undo brings it back)";
    repaint (0, getHeight() - 22, getWidth(), 22);
}

static int qwertyIndex (int ch) noexcept
{
    static const char* row = "awsedftgyhujkolp;'";     // C C# D D# E F F# G G# A A# B C C# D D# E F
    for (int i = 0; row[i] != 0; ++i) if (row[i] == ch) return i;
    return -1;
}

void SpectraGridEditor::qwertyAllOff()
{
    for (auto& kv : qwertyDown) proc.keyboardState.noteOff (1, kv.second, 0.0f);
    qwertyDown.clear();
}

void SpectraGridEditor::restorePlaybackFocus()
{
    if (canvas.isShowing()) canvas.grabKeyboardFocus();
    else if (isShowing()) grabKeyboardFocus();
}

bool SpectraGridEditor::keyPressed (const juce::KeyPress& k, juce::Component*)
{
    if (!qwertyOn || codePanel.isShowing()) return false;
    const auto mods = k.getModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown()) return false;
    if (dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr) return false;   // typing in a field
    const int ch = (int) juce::CharacterFunctions::toLowerCase (k.getTextCharacter() != 0
        ? k.getTextCharacter() : juce::juce_wchar (k.getKeyCode()));
    auto info = [this] (const juce::String& t) { status = t; repaint (0, getHeight() - 22, getWidth(), 22); };
    if (ch == 'z') { qwertyAllOff(); qwertyOct = juce::jmax (0, qwertyOct - 1); info ("Keyboard octave: C" + juce::String (qwertyOct - 1)); return true; }
    if (ch == 'x') { qwertyAllOff(); qwertyOct = juce::jmin (9, qwertyOct + 1); info ("Keyboard octave: C" + juce::String (qwertyOct - 1)); return true; }
    if (ch == 'c') { qwertyVel = juce::jmax (1, qwertyVel - 20); info ("Keyboard velocity: " + juce::String (qwertyVel)); return true; }
    if (ch == 'v') { qwertyVel = juce::jmin (127, qwertyVel + 20); info ("Keyboard velocity: " + juce::String (qwertyVel)); return true; }
    const int idx = qwertyIndex (ch);
    if (idx < 0) return false;
    const int code = k.getKeyCode();
    if (qwertyDown.count (code) == 0)                  // key repeat: ignore
    {
        const int note = juce::jlimit (0, 127, 12 * qwertyOct + idx);
        qwertyDown[code] = note;
        proc.keyboardState.noteOn (1, note, (float) qwertyVel / 127.0f);
    }
    return true;
}

bool SpectraGridEditor::keyStateChanged (bool, juce::Component*)
{
    if (qwertyDown.empty()) return false;
    bool any = false;
    for (auto it = qwertyDown.begin(); it != qwertyDown.end();)
    {
        if (! juce::KeyPress::isKeyCurrentlyDown (it->first)) { proc.keyboardState.noteOff (1, it->second, 0.0f); it = qwertyDown.erase (it); any = true; }
        else ++it;
    }
    return any;
}

void SpectraGridEditor::resized()
{
    proc.editorW = getWidth(); proc.editorH = getHeight();
    auto r = getLocalBounds();
    // The top bar shows everything: when the window is too narrow for one row it wraps onto two rows
    // (row 1: logo, tabs, Patch / Help / Undo / Redo and the preset name; row 2: the play settings, meters
    // and panel toggles). Items only shrink (labels first) when even two rows are too narrow.
    // Top bar: row 1 = logo, tabs, Options / Help / Undo / Redo / History, Preset Browser and (when it fits) the
    // meters, scope, master and panel toggles; row 2 = the Voices section, left-aligned under the Grid tab (and the
    // meters / toggles on its right when row 1 is too narrow). Items only shrink when even that does not fit.
    // The GPU (OpenGL) and Modules toggles live in Options (View) - their toolbar space is reclaimed.
    glBtn.setVisible (false); browserBtn.setVisible (false); presetBar.setVisible (false);
    auto layoutTop = [&] (int level, bool clusterOnRow2, juce::Rectangle<int> row1, juce::Rectangle<int> row2) -> bool
    {
        auto top = row1;
        auto voicesRow = row2;
        const bool compact = level >= 1;
        logoW = level >= 2 ? 36 : 182;
        top.removeFromLeft (logoW);
        const int tabW = level >= 4 ? 52 : 64;
        gridTab.setBounds (top.removeFromLeft (tabW)); panelTab.setBounds (top.removeFromLeft (tabW + 4));
        if (buildTab.isVisible()) buildTab.setBounds (top.removeFromLeft (tabW + 2));
        if (labTab.isVisible()) labTab.setBounds (top.removeFromLeft (tabW + 12));
        const bool showQuickUpdate = false;           // Update lives in the Build tab only (same action)
        quickUpdateBtn.setVisible (showQuickUpdate);
        if (showQuickUpdate) { quickUpdateBtn.setBounds (top.removeFromLeft (62)); top.removeFromLeft (4); }
        top.removeFromLeft (level >= 3 ? 6 : 12);
        patchBtn.setBounds (top.removeFromLeft (level >= 4 ? 68 : 78)); top.removeFromLeft (6);
        helpBtn.setButtonText (level >= 4 ? "?" : "Help");
        helpBtn.setBounds (top.removeFromLeft (level >= 4 ? 32 : 48)); top.removeFromLeft (4);
        const int urW = level >= 3 ? 40 : 52;
        historyBtn.setBounds (top.removeFromLeft (level >= 3 ? 54 : 68)); top.removeFromLeft (2);
        undoBtn.setBounds (top.removeFromLeft (urW)); top.removeFromLeft (2);
        redoBtn.setBounds (top.removeFromLeft (urW)); top.removeFromLeft (level >= 3 ? 6 : 10);
        presetBtn.setBounds (top.removeFromLeft (level >= 3 ? 104 : 120)); top.removeFromLeft (8);
        // Voices section, then (left to right, right after Glide) the meters, scope, master, pause and the
        // Inspector / Debugger toggles - all on row 2, under the Grid tab
        // one row: right after Preset Browser; only a window too narrow for that uses row 2 (under the Grid tab)
        auto v = clusterOnRow2 ? voicesRow.withTrimmedLeft (gridTab.getX() - voicesRow.getX()) : top;
        glBtn.setBounds ({}); browserBtn.setBounds ({});
        voicesL.setVisible (! compact); voicesBox.setVisible (true); modeBox.setVisible (true); glide.setVisible (true); glideL.setVisible (! compact);
        if (! compact) voicesL.setBounds (v.removeFromLeft (46));
        voicesBox.setBounds (v.removeFromLeft (56)); v.removeFromLeft (6);
        modeBox.setBounds (v.removeFromLeft (80)); v.removeFromLeft (12);
        if (! compact) glideL.setBounds (v.removeFromLeft (40));
        glide.setBounds (v.removeFromLeft (compact ? 84 : 110)); v.removeFromLeft (level >= 3 ? 10 : 16);
        if (level < 5) { cpuMeterArea = v.removeFromLeft (level >= 3 ? 76 : 128); v.removeFromLeft (level >= 3 ? 6 : 10); }
        else cpuMeterArea = {};
        ramArea = cpuMeterArea;
        voiceMeterArea = {};                          // the CPU meter already shows the active voices (x N)
        outputScope.setBounds (v.removeFromLeft (level >= 3 ? 70 : 104).reduced (0, 1)); v.removeFromLeft (8);
        pauseBtn.setBounds (v.removeFromLeft (30).reduced (0, 1)); v.removeFromLeft (4);       // Panic, right before the volume
        masterKnob.setBounds (v.removeFromLeft (30)); v.removeFromLeft (level >= 3 ? 6 : 12);
        const int sideW = level >= 3 ? 60 : 78;
        inspectorBtn.setBounds (v.removeFromLeft (sideW)); v.removeFromLeft (4);
        debugBtn.setBounds (v.removeFromLeft (sideW));
        titleArea = {};
        return v.getWidth() > 0;      // removeFrom* clamps: leftover space means everything fitted
    };
    {
        topH = 44;
        const auto single = getLocalBounds().removeFromTop (44).reduced (8, 8);
        bool placed = false;
        for (int level = 0; level <= 2 && ! placed; ++level) placed = layoutTop (level, false, single, {});
        if (! placed)
        {
            topH = 74;
            auto bar = getLocalBounds().removeFromTop (topH);
            const auto row1 = bar.removeFromTop (44).reduced (8, 8), row2 = bar.reduced (8, 2).withTrimmedBottom (2);
            for (int level = 0; level <= 6 && ! placed; ++level) placed = layoutTop (level, true, row1, row2);
        }
    }
    r.removeFromTop (topH);


    backToCodeBtn.setBounds (r.removeFromBottom (22).removeFromLeft (106).reduced (3, 1));
    const auto workArea = r;
    history.setBounds (workArea);
    panel.setBounds (r);
    build.setBounds (r);
    // full-window module editors and the preset browser cover the whole work area (modules list, inspector and debugger included)
    for (auto* c : { (juce::Component*) &partialEditor, (juce::Component*) &moduleEditor, (juce::Component*) &seqEditor, (juce::Component*) &chronoEditor, (juce::Component*) &wtEditor,
                     (juce::Component*) &resoEditor, (juce::Component*) &oscEditor, (juce::Component*) &modernEditor, (juce::Component*) &msegEditor, (juce::Component*) &resynthEditor, (juce::Component*) &resynthXEditor, (juce::Component*) &m10Editor, (juce::Component*) &presetBrowser, (juce::Component*) &helpPanel })
        c->setBounds (r);
    const int quickW = juce::jmin (workArea.getWidth(), juce::jmin (680, juce::jmax (460, workArea.getWidth() * 2 / 3)));
    const int quickH = juce::jmin (workArea.getHeight(), juce::jmin (460, juce::jmax (320, workArea.getHeight() * 3 / 4)));
    quickModuleBrowser.setBounds (workArea.withSizeKeepingCentre (quickW, quickH));
    if (helpPanel.isVisible()) return;
    if (buildMode && codePanel.isVisible())
    {
        codePanel.setBounds (workArea);
        codePanel.toFront (false);
    }
    // v40: the code editor opened from PANEL (the </> icon) docks on the right of the panel exactly like beside the grid:
    // same editor, test bench, live apply, diagnostics - the panel stays live and playable next to it
    if (panelMode && ! buildMode && codePanel.isVisible())
    {
        auto pr = r;
        const auto ca = pr.removeFromRight (juce::jmin (juce::jmax (620, pr.getWidth() * 55 / 100), pr.getWidth() * 7 / 10));
        panel.setBounds (pr);
        codePanel.setBounds (ca);
        codePanel.toFront (false);
        return;
    }
    // splitters change visibility only when it actually changes (toggling them on every layout pass made the
    // grid flicker while a panel was dragged)
    auto setSplitVisible = [] (juce::Component& c, bool v) { if (c.isVisible() != v) c.setVisible (v); };
    if (panelMode || buildMode) { setSplitVisible (browserSplit, false); setSplitVisible (inspectorSplit, false); return; }
    if (showDebug)
    {
        debugH = juce::jlimit (120, juce::jmax (120, r.getHeight() - 200), debugH);
        const int visibleDebugH = codePanel.isVisible() ? juce::jmin (debugH, juce::jmax (120, r.getHeight() - 480)) : debugH;
        debug.setBounds (r.removeFromBottom (visibleDebugH));
        divider.setBounds (r.removeFromBottom (6));
    }
    // resizable side panels: widths follow text scaling for their minimum and always leave a usable grid
    const float uiScale = juce::jmax (1.0f, sgui::textScaleRef());
    const int minBrowser = juce::roundToInt (170 * uiScale), minInspector = juce::roundToInt (240 * uiScale), minGrid = 320;
    {
        const int room = juce::jmax (0, r.getWidth() - minGrid - 12);
        browserW = juce::jlimit (minBrowser, juce::jmax (minBrowser, juce::jmin (room / 2, 520)), browserW);
        inspectorW = juce::jlimit (minInspector, juce::jmax (minInspector, juce::jmin (room - (showBrowser ? browserW : 0), 640)), inspectorW);
    }
    if (showBrowser)
    {
        browser.setBounds (r.removeFromLeft (browserW));
        browserSplit.setBounds (r.removeFromLeft (6));
    }
    setSplitVisible (browserSplit, showBrowser);
    // the code editor docks on the right of the grid (in place of the inspector), so the module being coded stays visible and playable
    juce::Rectangle<int> codeArea;
    const bool codeDocked = codePanel.isVisible();                 // v38: every code mode docks (was: Spectra Script only)
    const bool labDocked = labMode && ! codeDocked;
    labTab.setToggleState (labMode, juce::dontSendNotification);
    if (dspLab) dspLab->setVisible (labDocked);
    if (labDocked && dspLab) dspLab->setBounds (r.removeFromRight (juce::jmin (420, r.getWidth() * 2 / 5)));
    const bool inspectorDocked = showInspector && ! codeDocked && (! labDocked || r.getWidth() >= 650);
    if (inspectorDocked)
    {
        inspector.setBounds (r.removeFromRight (inspectorW));
        inspectorSplit.setBounds (r.removeFromRight (6));
    }
    setSplitVisible (inspectorSplit, inspectorDocked);
    inspector.setVisible (inspectorDocked);
    if (codeDocked) codeArea = r.removeFromRight (juce::jmin (juce::jmax (620, r.getWidth() * 62 / 100), r.getWidth() * 2 / 3));
    canvas.setBounds (r);
    {
        // floating view toolbar (bottom-left of the canvas)
        auto tb = juce::Rectangle<int> (r.getX() + 10, r.getBottom() - 36, 290, 26);
        zoomOut.setBounds (tb.removeFromLeft (28)); zoomIn.setBounds (tb.removeFromLeft (28));   // Fit removed: F frames all modules
        tb.removeFromLeft (6); tidyBtn.setBounds (tb.removeFromLeft (46));
        tb.removeFromLeft (6); panTg.setBounds (tb.removeFromLeft (40)); mapTg.setBounds (tb.removeFromLeft (42));
        for (auto* b : { (juce::Component*) &zoomOut, (juce::Component*) &zoomIn, (juce::Component*) &tidyBtn,
                         (juce::Component*) &panTg, (juce::Component*) &mapTg })
            if (! history.isVisible()) b->toFront (false);
    }
    codePanel.setBounds (codeArea.isEmpty() ? r : codeArea);
}

void SpectraGridEditor::savePanelLayout()
{
    auto& prefs = sgui::toolchain::settings();
    prefs.setValue ("uiBrowserWidth", browserW);
    prefs.setValue ("uiInspectorWidth", inspectorW);
    prefs.saveIfNeeded();
}

void SpectraGridEditor::resetPanelLayout()
{
    browserW = 230; inspectorW = 300;
    savePanelLayout();
    resized();
}

void SpectraGridEditor::parentHierarchyChanged()
{
    // every window around the editor (the standalone window, a host's resizable container) uses the app background,
    // so no default blue-grey frame shows while the window is being resized
    for (auto* c = getParentComponent(); c != nullptr; c = c->getParentComponent())
    {
        if (auto* rw = dynamic_cast<juce::ResizableWindow*> (c)) rw->setBackgroundColour (sgui::col::bg);
        c->setColour (juce::ResizableWindow::backgroundColourId, sgui::col::bg);
    }
    if (auto* top = getTopLevelComponent(); top != nullptr && top != this)
        if (auto* rw = dynamic_cast<juce::ResizableWindow*> (top)) rw->setBackgroundColour (sgui::col::bg);
}

// Matrix 10 full-screen editor (kept out of the project file list: compiled here)
#include "../UI/Matrix10Editor.inc"
