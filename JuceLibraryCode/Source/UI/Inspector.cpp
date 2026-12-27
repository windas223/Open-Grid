// =============================================================================
//  Spectra Grid - inspector
// =============================================================================
#include "Inspector.h"
#include "../Plugin/FileModules.h"
#include <set>
#include "../Core/SGSpectralNodes.h"
#include "../Core/SGGranular.h"

namespace sgui
{
Inspector::Inspector (SpectraGridProcessor& p) : proc (p)
{
    addAndMakeVisible (viewport);
    viewport.addMouseListener (&wheelForwarder, true);
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    content.addAndMakeVisible (domainBtn);
    content.addAndMakeVisible (editorBtn);
    content.addAndMakeVisible (quickBrowseBtn);
    content.addAndMakeVisible (clearBtn);
    quickBrowseBtn.setTooltip ("Save this module's settings as a preset, or preview and load a saved one");
    quickBrowseBtn.onClick = [this] { if (nodeId >= 0 && onQuickBrowse) onQuickBrowse (nodeId); };

    // v19: 1024 macros - their knobs are created only when a patch uses them (see ensureMacroControl)
    for (int i = 0; i < sg::kNumMacros; ++i) { macroSliders.add (nullptr); macroAttachments.add (nullptr); macroLabels.add (nullptr); macroRemoveButtons.add (nullptr); }

    domainBtn.onClick = [this]
    {
        proc.pushUndo ("domain");
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId)) if (! n->node->spec.forceGlobal) n->global = ! n->global;
        }
        proc.requestCompile();
        rebuild();
        if (onStructureChanged) onStructureChanged();
    };
    editorBtn.onClick = [this]
    {
        juce::String ed;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId)) ed = n->node->spec.editor;
        }
        if (ed == "partials" || ed == "curve" || ed == "specfilter" || ed == "sampler" || ed == "resynth" || ed == "resynthx" || ed == "sample" || ed == "compressor" || ed == "suppressor" || ed == "vocoder" || ed == "limiter" || ed == "proeq" || ed == "transient") { if (onOpenEditor) onOpenEditor (nodeId); }
        else if (ed == "wavetable") loadWavetable();
        else if (ed == "fileplayer" || ed == "filerec")
        {
            const bool player = ed == "fileplayer";
            juce::File start;
            { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (nodeId)) if (! player) start = sgfile::recorderFolder (*n->node); }
            chooser = std::make_unique<juce::FileChooser> (player ? "Choose an audio file to stream" : "Choose the recording folder", start,
                                                           player ? "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3" : "");
            const int nid = nodeId;
            chooser->launchAsync (juce::FileBrowserComponent::openMode | (player ? juce::FileBrowserComponent::canSelectFiles : juce::FileBrowserComponent::canSelectDirectories),
                                  [this, nid, player] (const juce::FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (f == juce::File()) return;
                proc.pushUndo (player ? "file" : "folder");
                {
                    const juce::ScopedLock sl (proc.patchLock);
                    if (auto* n = proc.patch.find (nid)) { if (player) sgfile::setPlayerFile (*n->node, f); else sgfile::setRecorderFolder (*n->node, f); }
                    ++proc.patchVersion;
                }
                rebuild(); repaint();
            });
        }
    };
    clearBtn.onClick = [this]
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
        {
            proc.pushUndo ("Reset " + juce::String (n->node->spec.name) + " parameters");
            for (int i = 0; i < n->node->numParams(); ++i) n->node->setParam (i, n->node->spec.params[(size_t) i].defV);
        }
    };
    clearBtn.setButtonText ("Reset params");
    rebuild();
    startTimerHz (15);
}

Inspector::~Inspector() { stopTimer(); }

void Inspector::ensureMacroControl (int i)
{
    if (i < 0 || i >= sg::kNumMacros || macroSliders[i] != nullptr) return;
    auto* s = new juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox);
    macroSliders.set (i, s);
    content.addAndMakeVisible (s);
    macroAttachments.set (i, new juce::AudioProcessorValueTreeState::SliderAttachment (proc.apvts, "macro" + juce::String (i + 1), *s));
    auto* l = new juce::Label ({}, "M" + juce::String (i + 1));
    macroLabels.set (i, l);
    l->setJustificationType (juce::Justification::centred);
    l->setFont (uiFont (11.0f * textScale));
    content.addAndMakeVisible (l);
    auto* x = new juce::TextButton ("x");
    macroRemoveButtons.set (i, x);
    x->setTooltip ("Remove this macro and its assignments");
    x->setColour (juce::TextButton::textColourOffId, col::textDim);
    content.addAndMakeVisible (x);
    x->onClick = [this, i] { removeMacro (i); };
}

void Inspector::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    if (e.mods.isCtrlDown() || e.mods.isCommandDown())
    {
        const float dy = d.deltaY != 0.0f ? d.deltaY : d.deltaX;
        if (dy != 0.0f) { scaleText (dy); return; }
    }
    viewport.mouseWheelMove (e, d);
}

void Inspector::WheelForwarder::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && (d.deltaY != 0.0f || d.deltaX != 0.0f))
        owner.scaleText (std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX);
}

void Inspector::scaleText (float delta)
{
    textScale = juce::jlimit (0.75f, 2.0f, textScale * (delta > 0.0f ? 1.1f : 1.0f / 1.1f));
    for (auto* r : rows)
    {
        r->name.setFont (uiFont ((r->header ? 11.0f : 12.0f) * textScale, r->header));
        if (! r->header) r->slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, (int) (72 * textScale), (int) (20 * textScale));
    }
    for (auto* r : mapRows) r->name.setFont (uiFont (11.0f * textScale));
    for (auto* l : macroLabels) if (l != nullptr) l->setFont (uiFont (11.0f * textScale));
    resized();                                                          // the description area follows the text size at once
    repaint();
}

void Inspector::removeMacro (int macroIndex)
{
    if (macroIndex < 0 || macroIndex >= sg::kNumMacros) return;
    proc.pushUndo ("remove macro");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto& patch = proc.patch;
        patch.macroMaps.erase (std::remove_if (patch.macroMaps.begin(), patch.macroMaps.end(),
            [macroIndex] (const sg::MacroMap& m) { return m.macro == macroIndex; }), patch.macroMaps.end());

        std::set<int> removeIds;
        for (auto& n : patch.nodes)
            if (n.node && n.type == "macro" && n.node->pi (0) == macroIndex) removeIds.insert (n.id);
        if (! removeIds.empty())
        {
            patch.cables.erase (std::remove_if (patch.cables.begin(), patch.cables.end(), [&] (const sg::Cable& c)
                { return removeIds.count (c.srcNode) != 0 || removeIds.count (c.dstNode) != 0; }), patch.cables.end());
            patch.nodes.erase (std::remove_if (patch.nodes.begin(), patch.nodes.end(), [&] (const sg::PatchNode& n)
                { return removeIds.count (n.id) != 0; }), patch.nodes.end());
        }

        if (! patch.panelData.empty())
            if (auto panel = juce::parseXML (juce::String (patch.panelData)))
            {
                for (auto* w : panel->getChildWithTagNameIterator ("W"))
                    for (int b = 0; b < 2; ++b)
                    {
                        const juce::String prefix = "b" + juce::String (b);
                        if (w->getIntAttribute (prefix + "k") == 1 && w->getIntAttribute (prefix + "m") == macroIndex)
                        {
                            w->setAttribute (prefix + "k", 0);
                            w->setAttribute (prefix + "m", 0);
                        }
                    }
                patch.panelData = panel->toString().toStdString();
            }
    }
    if (auto* parameter = proc.apvts.getParameter ("macro" + juce::String (macroIndex + 1)))
        parameter->setValueNotifyingHost (0.0f);
    ++proc.patchVersion;
    proc.requestCompile();
    rebuild(); resized(); repaint();
    if (onStructureChanged) onStructureChanged();
}

void Inspector::setNode (int id)
{
    if (id == nodeId) { rebuild(); return; }
    nodeId = id;
    rebuild();
}

// macros referenced by Macro modules or by front-panel widgets
static std::vector<int> macrosInUse (const sg::Patch& patch)
{
    std::set<int> used;
    for (auto& n : patch.nodes) if (n.node && n.node->spec.id == "macro") used.insert (n.node->pi (0));
    for (auto& m : patch.macroMaps) used.insert (m.macro);
    if (! patch.panelData.empty())
        if (auto x = juce::parseXML (juce::String (patch.panelData)))
            for (auto* e : x->getChildWithTagNameIterator ("W"))
                for (int i = 0; i < 2; ++i)
                    if (e->getIntAttribute ("b" + juce::String (i) + "k") == 1) used.insert (e->getIntAttribute ("b" + juce::String (i) + "m"));
    std::vector<int> v;
    for (int m : used) if (m >= 0 && m < sg::kNumMacros) v.push_back (m);
    return v;
}

void Inspector::rebuild()
{
    rows.clear();
    mapRows.clear();
    const juce::ScopedLock sl (proc.patchLock);
    lastMapCount = (int) proc.patch.macroMaps.size();
    auto* n = proc.patch.find (nodeId);
    const bool showMacros = n == nullptr;
    // only the macros the patch actually uses get a control; none in use = no macro area at all
    visibleMacros = showMacros ? macrosInUse (proc.patch) : std::vector<int>();
    for (int i = 0; i < sg::kNumMacros; ++i)
    {
        const bool vis = std::find (visibleMacros.begin(), visibleMacros.end(), i) != visibleMacros.end();
        if (vis) ensureMacroControl (i);
        if (macroSliders[i] == nullptr) continue;
        macroSliders[i]->setVisible (vis);
        macroLabels[i]->setVisible (vis);
        macroRemoveButtons[i]->setVisible (vis);
    }
    domainBtn.setVisible (! showMacros);
    quickBrowseBtn.setVisible (! showMacros);
    clearBtn.setVisible (! showMacros);
    editorBtn.setVisible (false);

    if (showMacros)
    {
        title = visibleMacros.empty() ? "Inspector" : "Macros";
        titleColour = col::accent;
        subtitle = visibleMacros.empty() ? "Nothing selected." : "Macros used by this patch (host-automatable).";
        help = visibleMacros.empty() ? "Select a module to edit its parameters. Macros appear here once a knob is mapped to one (right-click a knob), "
                                       "a Macro Control module or a panel control uses one."
                                     : "Right-click any knob > Map to macro. Each target below has its own range (drag either end; reversed works too).";
        // macro mappings, grouped by macro
        for (int mi : visibleMacros)
            for (int k = 0; k < (int) proc.patch.macroMaps.size(); ++k)
            {
                const auto& mm = proc.patch.macroMaps[(size_t) k];
                if (mm.macro != mi) continue;
                auto* targetNode = proc.patch.find (mm.node);
                if (targetNode == nullptr || mm.param >= targetNode->node->numParams()) continue;
                auto* row = mapRows.add (new MapRow());
                row->index = k;
                row->name.setText ("M" + juce::String (mi + 1) + "  >  " + juce::String (targetNode->label.empty() ? targetNode->node->spec.name : targetNode->label) + " : "
                                   + juce::String (targetNode->node->spec.params[(size_t) mm.param].name), juce::dontSendNotification);
                row->name.setFont (uiFont (11.0f));
                row->name.setColour (juce::Label::textColourId, col::text);
                row->range.setRange (0.0, 1.0, 0.0);
                row->range.setMinAndMaxValues (std::min (mm.lo, mm.hi), std::max (mm.lo, mm.hi), juce::dontSendNotification);
                row->range.setColour (juce::Slider::trackColourId, col::accent);
                const int idx = k;
                row->range.onDragStart = [this] { proc.pushUndo ("macro range"); };
                row->range.onValueChange = [this, idx, row]
                {
                    const juce::ScopedLock sl2 (proc.patchLock);
                    if (idx < (int) proc.patch.macroMaps.size())
                    {
                        auto& m = proc.patch.macroMaps[(size_t) idx];
                        const bool reversed = m.lo > m.hi;
                        const float a = (float) row->range.getMinValue(), b = (float) row->range.getMaxValue();
                        m.lo = reversed ? b : a; m.hi = reversed ? a : b;
                    }
                    proc.requestCompile();
                };
                row->remove.setTooltip ("Remove this mapping");
                row->remove.onClick = [this, idx]
                {
                    proc.pushUndo ("unmap");
                    {
                        const juce::ScopedLock sl2 (proc.patchLock);
                        if (idx < (int) proc.patch.macroMaps.size()) proc.patch.macroMaps.erase (proc.patch.macroMaps.begin() + idx);
                    }
                    proc.requestCompile(); ++proc.patchVersion;
                    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<Inspector> (this)] { if (safe != nullptr) { safe->rebuild(); safe->resized(); safe->repaint(); } });
                };
                for (auto* c : { (juce::Component*) &row->name, (juce::Component*) &row->range, (juce::Component*) &row->remove }) row->addAndMakeVisible (c);
                content.addAndMakeVisible (row);
            }
    }
    else
    {
        const auto& sp = n->node->spec;
        title = n->label.empty() ? juce::String (sp.name) : juce::String (n->label);
        titleColour = categoryColour (sp.cat);
        const auto& rep = proc.getReport();
        const auto dom = rep.domains.count (nodeId) ? rep.domains.at (nodeId) : sg::Domain::Voice;
        subtitle = juce::String (sg::categoryName (sp.cat)) + "  |  " + (dom == sg::Domain::Voice ? "per-voice (poly)" : (dom == sg::Domain::Pre ? "pre-voice (global)" : "post-voice (mono)"));
        if (rep.live.count (nodeId) && ! rep.live.at (nodeId)) subtitle << "  |  PRUNED (not connected to an output)";
        help = sp.help;
        domainBtn.setButtonText (n->global ? "Make per-voice (poly)" : "Make post-voice (mono)");
        if (sp.id == "group" || sp.id == "group_in" || sp.id == "group_out")
        {
            domainBtn.setVisible (false); clearBtn.setVisible (sp.id != "group");
            if (sp.id == "group") subtitle = juce::String (n != nullptr && sg::Patch::isSpectralGroup (*n) ? "Spectral Macro (FFT " + juce::String ((int) n->node->latencySamples()) + ", runs on the bins)" : "Macro")
                                             + "  |  " + juce::String ((int) proc.patch.descendants (nodeId).size()) + " modules inside - double-click to open, Ctrl+Shift+G to ungroup";
        }
        domainBtn.setEnabled (! sp.forceGlobal);
        domainBtn.setTooltip (sp.forceGlobal ? "This module requires a shared global instance" : "Change requested DSP domain; compiler may resolve dependencies differently");
        if (sp.editor == "partials")  { editorBtn.setButtonText ("Open partial editor"); editorBtn.setVisible (true); }
        if (sp.editor == "wavetable") { editorBtn.setButtonText ("Load wavetable (.wav, 2048/frame)..."); editorBtn.setVisible (true); }
        if (sp.editor == "fileplayer") { editorBtn.setButtonText ("Choose audio file..."); editorBtn.setVisible (true); }
        if (sp.editor == "filerec")    { editorBtn.setButtonText ("Choose recording folder..."); editorBtn.setVisible (true); }
        if (sp.editor == "sample")    { editorBtn.setButtonText ("Open Granular editor / load sample..."); editorBtn.setVisible (true); }
        if (sp.editor == "curve" || sp.editor == "specfilter") { editorBtn.setButtonText ("Open shape editor"); editorBtn.setVisible (true); }
        if (sp.editor == "sampler" || sp.editor == "resynth")  { editorBtn.setButtonText ("Open editor / load audio"); editorBtn.setVisible (true); }
        if (sp.editor == "resynthx")  { editorBtn.setButtonText ("Open editor / load sound or image"); editorBtn.setVisible (true); }
        if (sp.editor == "compressor") { editorBtn.setButtonText ("Open compressor editor"); editorBtn.setVisible (true); }
        if (sp.editor == "suppressor") { editorBtn.setButtonText ("Open Spectral Suppressor"); editorBtn.setVisible (true); }
        if (sp.editor == "transient")  { editorBtn.setButtonText ("Open Transient Shaper (attack / body / sustain)"); editorBtn.setVisible (true); }
        if (sp.editor == "limiter")    { editorBtn.setButtonText ("Open limiter editor"); editorBtn.setVisible (true); }
        if (sp.editor == "proeq")      { editorBtn.setButtonText ("Open Pro EQ (analyser, bands, listen)"); editorBtn.setVisible (true); }

        std::vector<int> paramOrder;
        paramOrder.reserve ((size_t) n->node->numParams());
        int driveParam = -1, driveInsert = -1;
        for (int i = 0; i < n->node->numParams(); ++i)
        {
            const auto& name = sp.params[(size_t) i].name;
            if (sp.cat == sg::Category::Filter && name == "Drive") { driveParam = i; continue; }
            paramOrder.push_back (i);
            const bool driveAnchor = name == "Cutoff" || name == "Freq" || name == "Tune" || name == "Resonance"
                                  || name == "Res" || name == "Q" || name == "Feedback" || name == "Rez Amount"
                                  || name == "Rez Freq" || name == "Center" || name == "Low Cut" || name == "High Cut"
                                  || name == "Vowel" || name.rfind ("Cross ", 0) == 0;
            if (driveAnchor) driveInsert = (int) paramOrder.size();
        }
        if (driveParam >= 0)
            paramOrder.insert (paramOrder.begin() + (driveInsert >= 0 ? driveInsert : (int) paramOrder.size()), driveParam);

        auto addSectionHeader = [&] (const juce::String& text)
        {
            auto* h = rows.add (new ParamRow());
            h->header = true;
            h->name.setText (text, juce::dontSendNotification);
            h->name.setFont (uiFont (11.0f * textScale, true));
            h->name.setColour (juce::Label::textColourId, titleColour);
            h->addAndMakeVisible (h->name);
            content.addAndMakeVisible (h);
        };

        for (int i : paramOrder)
        {
            const auto& ps = sp.params[(size_t) i];
            if (ps.name == "Unused") continue;
            const bool pitchTune = ps.name == "Tune"
                                || (ps.name.size() > 5 && ps.name.compare (ps.name.size() - 5, 5, " Tune") == 0);
            if ((sp.cat == sg::Category::Osc || sp.cat == sg::Category::Spectral) && pitchTune)
            {
                juce::String section = "PITCH - SEMITONES / CENTS";
                if (ps.name.size() > 5 && ps.name.compare (ps.name.size() - 5, 5, " Tune") == 0)
                    section = juce::String (ps.name.substr (0, ps.name.size() - 5)) + " PITCH - SEMITONES / CENTS";
                addSectionHeader (section);
            }
            if (ps.name == "Uni Voices")
            {
                // every oscillator's dedicated detune / unison section
                addSectionHeader ("UNISON / DETUNE");
            }
            auto* row = rows.add (new ParamRow());
            row->param = i;
            row->isChoice = ps.isChoice();
            row->name.setText (ps.name, juce::dontSendNotification);
            row->name.setFont (uiFont (12.0f * textScale));
            row->name.setColour (juce::Label::textColourId, col::textDim);
            row->addAndMakeVisible (row->name);
            if (row->isChoice)
            {
                for (int c = 0; c < (int) ps.choices.size(); ++c) row->combo.addItem (ps.choices[(size_t) c], c + 1);
                row->combo.setSelectedId (n->node->pi (i) + 1, juce::dontSendNotification);
                const int nid = nodeId;
                row->combo.onChange = [this, nid, i, row]
                {
                    proc.pushUndo ("param");
                    const juce::ScopedLock sl2 (proc.patchLock);
                    if (auto* nn = proc.patch.find (nid)) nn->node->setParam (i, (float) (row->combo.getSelectedId() - 1));
                };
                row->addAndMakeVisible (row->combo);
            }
            else
            {
                auto& s = row->slider;
                s.setRange (0.0, 1.0, 0.0);
                s.setValue (ps.toNorm (n->node->p (i)), juce::dontSendNotification);
                s.setColour (juce::Slider::trackColourId, titleColour.withAlpha (0.55f));
                s.setColour (juce::Slider::backgroundColourId, col::bg);
                const sg::ParamSpec spec = ps;
                s.textFromValueFunction = [spec] (double v) { return formatParam (spec, spec.fromNorm ((float) v)); };
                s.valueFromTextFunction = [spec] (const juce::String& t) { return (double) spec.toNorm (t.getFloatValue()); };
                s.setDoubleClickReturnValue (true, ps.toNorm (ps.defV));
                const int nid = nodeId;
                const auto label = juce::String (n->node->spec.name) + " - " + juce::String (spec.name);
                s.onDragStart = [this, label] { proc.pushUndo (label); };
                s.onValueChange = [this, nid, i, &s, spec, label]
                {
                    const juce::ScopedLock sl2 (proc.patchLock);
                    if (auto* nn = proc.patch.find (nid))
                    {
                        if (s.getThumbBeingDragged() < 0) proc.pushUndo (label);
                        nn->node->setParam (i, spec.fromNorm ((float) s.getValue()));
                    }
                };
                s.updateText();
                row->addAndMakeVisible (s);
            }
            content.addAndMakeVisible (row);
        }
    }
    resized();
    repaint();
}

void Inspector::timerCallback()
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (n == nullptr)
    {
        if (nodeId != -1) { nodeId = -1; rebuild(); }
        else if ((int) proc.patchVersion != lastPatchVersion)
        {
            lastPatchVersion = (int) proc.patchVersion;
            if (macrosInUse (proc.patch) != visibleMacros || (int) proc.patch.macroMaps.size() != lastMapCount) { rebuild(); resized(); repaint(); }
        }
        return;
    }
    for (auto* r : rows)
    {
        if (r->header || r->param < 0) continue;
        if (r->isChoice)
        {
            const int id = n->node->pi (r->param) + 1;
            if (r->combo.getSelectedId() != id) r->combo.setSelectedId (id, juce::dontSendNotification);
        }
        else if (! r->slider.isMouseButtonDown())
        {
            const auto& ps = n->node->spec.params[(size_t) r->param];
            const double v = ps.toNorm (n->node->p (r->param));
            if (std::abs (r->slider.getValue() - v) > 1e-6) { r->slider.setValue (v, juce::dontSendNotification); r->slider.updateText(); }
        }
    }
}

int Inspector::headerHeight() const noexcept
{
    return juce::jlimit (138, juce::jmax (138, getHeight() / 2), juce::roundToInt (138.0f * textScale));
}

void Inspector::paint (juce::Graphics& g)
{
    g.fillAll (col::panel);
    auto r = getLocalBounds().reduced (10, 8);
    g.setColour (titleColour); g.fillRoundedRectangle (r.removeFromTop (4).toFloat(), 2.0f);
    r.removeFromTop (6);
    g.setColour (col::text); g.setFont (uiFont (16.0f * textScale, true));
    g.drawText (title, r.removeFromTop (juce::roundToInt (22.0f * textScale)), juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (11.5f * textScale));
    g.drawFittedText (subtitle, r.removeFromTop (juce::roundToInt (30.0f * textScale)), juce::Justification::topLeft, 2, 1.0f);
    g.setColour (col::text.withAlpha (0.8f)); g.setFont (uiFont (11.5f * textScale));
    g.drawFittedText (help, r.removeFromTop (juce::jmax (64, headerHeight() - juce::roundToInt (66.0f * textScale) - 26)), juce::Justification::topLeft, juce::jmax (5, (int) (64.0f * textScale / 12.5f)), 1.0f);
}

void Inspector::resized()
{
    auto r = getLocalBounds();
    r.removeFromTop (headerHeight());
    viewport.setBounds (r);
    const int w = r.getWidth() - viewport.getScrollBarThickness() - 4;
    int y = 4;
    if (nodeId < 0)
    {
        const int cell = juce::jmax (40, w / 4);
        int k = 0;
        for (int i : visibleMacros)
        {
            const int cx = 8 + (k % 4) * cell, cy = y + (k / 4) * (cell + 16);
            macroSliders[i]->setBounds (cx, cy, cell - 8, cell - 8);
            macroRemoveButtons[i]->setBounds (cx + cell - 31, cy + 2, 19, 19);
            macroLabels[i]->setBounds (cx, cy + cell - 8, cell - 8, 16);
            ++k;
        }
        y += ((k + 3) / 4) * (cell + 16);
        if (! mapRows.isEmpty()) y += 6;
        for (auto* mr : mapRows) { mr->setBounds (8, y, w - 12, 40); y += 44; }
    }
    else
    {
        domainBtn.setBounds (8, y, w - 16, 24); y += 28;
        if (editorBtn.isVisible()) { editorBtn.setBounds (8, y, w - 16, 24); y += 28; }
        quickBrowseBtn.setBounds (8, y, w - 16, 24); y += 28;
        y += 4;
        for (auto* row : rows) { row->setBounds (8, y, w - 12, 24); y += 26; }
        y += 6;
        clearBtn.setBounds (8, y, w - 16, 22); y += 30;
    }
    content.setSize (w, y);
}

//------------------------------------------------------------------------------
void Inspector::loadWavetable()
{
    chooser = std::make_unique<juce::FileChooser> ("Load wavetable", juce::File(), "*.wav;*.aif;*.aiff;*.flac");
    const int nid = nodeId;
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, nid] (const juce::FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (! f.existsAsFile()) return;
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
        if (rd == nullptr) return;
        const int len = (int) std::min<juce::int64> (rd->lengthInSamples, 2048 * 256);
        juce::AudioBuffer<float> buf (1, std::max (len, 1));
        rd->read (&buf, 0, len, 0, true, false);
        std::vector<std::vector<float>> frames;
        if (len >= 2048)
        {
            for (int s = 0; s + 2048 <= len; s += 2048)
                frames.emplace_back (buf.getReadPointer (0) + s, buf.getReadPointer (0) + s + 2048);
        }
        else if (len > 8)
        {
            std::vector<float> fr (2048);
            for (int i = 0; i < 2048; ++i) fr[(size_t) i] = buf.getSample (0, i * len / 2048);
            frames.push_back (std::move (fr));
        }
        if (frames.empty()) return;
        proc.pushUndo ("wavetable");
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nid))
            if (auto* wt = dynamic_cast<sg::WavetableNode*> (n->node.get()))
            {
                wt->setUserTable (frames, f.getFileNameWithoutExtension().toStdString());
                wt->setParam (4, (float) sg::builtinWaveBankNames().size());   // "User"
            }
    });
}

void Inspector::loadSample()
{
    chooser = std::make_unique<juce::FileChooser> ("Load sample", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    const int nid = nodeId;
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, nid] (const juce::FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (! f.existsAsFile()) return;
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
        if (rd == nullptr) return;
        const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 60.0));
        juce::AudioBuffer<float> buf (2, std::max (len, 1));
        rd->read (&buf, 0, len, 0, true, true);
        std::vector<float> l (buf.getReadPointer (0), buf.getReadPointer (0) + len);
        std::vector<float> r (buf.getReadPointer (rd->numChannels > 1 ? 1 : 0), buf.getReadPointer (rd->numChannels > 1 ? 1 : 0) + len);
        proc.pushUndo ("sample");
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nid))
            if (auto* g = dynamic_cast<sg::GranularNode*> (n->node.get()))
            {
                g->setSample (std::move (l), std::move (r), (float) rd->sampleRate, f.getFileNameWithoutExtension().toStdString());
                g->setParam (0, 1.0f);
            }
    });
}

} // namespace sgui
