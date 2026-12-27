// =============================================================================
//  Spectra Grid - node graph canvas
// =============================================================================
#include "GridCanvas.h"
#include "../Core/SGProEQ.h"
#include "../Core/SGTransient.h"
#include "../Core/SGSuppressor.h"
#include "../Core/SGCompressorCurve.h"
#include "ModuleIcons.h"
#include "../Core/SGCompat.h"
#include "../Plugin/FileModules.h"
#include <complex>
#include <map>
#include "CodeLibrary.h"
#include "../Plugin/JuceDspModules.h"
#include "../Core/SGCppNode.h"
#include "ResonatorEditor.h"
#include "Matrix10Editor.h"
#include "../Plugin/PatchIO.h"
#include "../Core/SGSpectralNodes.h"
#include "../Core/SGGranular.h"
#include "../Core/SGNodesExt.h"
#include "ModuleEditors.h"
#include "SequencerEditor.h"
#include "../Core/SGPluckMatch.h"
#include "../Core/SGMorphEngine.h"
#include <thread>
#include "../Core/SGChronoflow.h"
#include "../Core/SGSequencer.h"
#include "../Plugin/HostedPlugin.h"
#include "../Core/SGNodesV5.h"
#include "ModuleGraphs.h"
#include "ModernFaces.h"
#include "CodeView.h"
#include "../Core/SGResynthX.h"

namespace sgui
{
static constexpr float kMinNodeWidth = 184.0f, kHeaderH = 22.0f, kRowH = 16.0f, kKnobW = 43.0f, kKnobH = 46.0f, kDisplayH = 58.0f;
static constexpr int kMaxKnobs = 8, kMaxChoices = 3;
// ports sit outside the module edge by 75 % of their radius (4.5 px): they still touch the edge. Cable anchors,
// hit tests and labels all derive from inPos / outPos, so they follow; the canvas zoom scales it with everything else
static constexpr float kPortOffset = 0.75f * 4.5f;

GridCanvas::GridCanvas (SpectraGridProcessor& p) : proc (p)
{
    setWantsKeyboardFocus (true);
    setOpaque (true);
    addChildComponent (quick);
    quick.onDismiss = [this] { grabKeyboardFocus(); };
    startTimerHz (30);
}

GridCanvas::~GridCanvas() { stopTimer(); }

//------------------------------------------------------------------------------
static juce::String moduleTitle (const sg::PatchNode& n)
{
    juce::String title = n.label.empty() ? juce::String (n.node->spec.name) : juce::String (n.label);
    if (n.label.empty())
        if (const auto* t = sg::Registry::get().find (n.type); t && !t->universalFamily.empty())
            if (const auto* family = sg::Registry::get().find (t->universalFamily))
                title = juce::String (family->spec.name) + " / " + n.node->spec.name;
    if (n.label.empty())
        if (auto* hosted = dynamic_cast<sghost::HostedPluginNode*> (n.node.get())) title = hosted->pluginName() + (hosted->pluginFault.load() != 0 ? " - CRASHED (off)" : "");
    return title;
}

static float titleRightInset (bool expandable, bool codeable, bool bypassable, bool browsable)
{
    return (expandable ? 94.0f : 60.0f) + (codeable ? 22.0f : 0.0f)
         + (bypassable ? 18.0f : 0.0f) + (browsable ? 18.0f : 0.0f);
}

GridCanvas::Layout GridCanvas::layoutFor (const sg::PatchNode& n) const
{
    Layout L;
    const auto& sp = n.node->spec;
    // envelopes: inputs that only mirror a knob (Attack, Decay ...) stay hidden until they are connected or the
    // module is expanded - the face shows the signal flow (Gate, In -> Out, Env) and the knobs
    L.inVisible.assign (sp.ins.size(), true);
    int hiddenPorts = 0, hiddenAuto = 0;      // hiddenAuto: knob mod inputs (not counted in the "+N" badge)
    if (sp.cat == sg::Category::Envelope && ! n.expanded)
        for (int i = 0; i < (int) sp.ins.size(); ++i)
            if (sp.ins[(size_t) i].param >= 0
                && std::none_of (proc.patch.cables.begin(), proc.patch.cables.end(), [&] (const sg::Cable& c) { return c.dstNode == n.id && c.dstPort == i; }))
            { L.inVisible[(size_t) i] = false; ++hiddenPorts; }
    // knob mod inputs (v16.8): hidden until a cable uses them or the module is expanded; drop a cable on a knob to connect
    if (! n.expanded)
        for (int i = 0; i < (int) sp.ins.size(); ++i)
            if (sp.ins[(size_t) i].autoMod && L.inVisible[(size_t) i]
                && std::find (n.shownIns.begin(), n.shownIns.end(), i) == n.shownIns.end()
                && std::none_of (proc.patch.cables.begin(), proc.patch.cables.end(), [&] (const sg::Cable& c) { return c.dstNode == n.id && c.dstPort == i; }))
            { L.inVisible[(size_t) i] = false; ++hiddenAuto; }
    // growing input banks (Switch, XFade ...): the connected inputs plus one free one (at least two)
    if (sp.growFrom >= 0)
    {
        int highest = sp.growFrom - 1;
        for (auto& c : proc.patch.cables) if (c.dstNode == n.id) highest = std::max (highest, c.dstPort);
        const int lastVisible = std::max (sp.growFrom + 1, highest + 1);
        for (int i = sp.growFrom; i < (int) sp.ins.size(); ++i)
            if (i > lastVisible) { L.inVisible[(size_t) i] = false; ++hiddenPorts; }
    }
    const int visIns = (int) sp.ins.size() - hiddenPorts - hiddenAuto;
    const int rows = (int) std::max ((size_t) visIns, sp.outs.size());
    // the first port row starts just below the title bar (the empty 15 px reserve row is gone)
    float y = kHeaderH + 4.0f;
    int row = 0;
    for (int i = 0; i < (int) sp.ins.size(); ++i)
    {
        const bool vis = L.inVisible[(size_t) i];
        L.inPos.push_back (vis ? juce::Point<float> { n.x - kPortOffset, n.y + y + kRowH * ((float) row + 0.5f) } : juce::Point<float> { n.x, n.y + kHeaderH * 0.5f });
        if (sp.id != "group" && sp.id != "group_out")      // Macro ports are wiring, not engine inputs
            L.amt.push_back (vis ? juce::Rectangle<float> { n.x + 9.0f, n.y + y + kRowH * (float) row + 2.5f, 11.0f, 11.0f } : juce::Rectangle<float>());
        if (vis) ++row;
    }
    y += kRowH * (float) rows + 4.0f;

    const bool isSteps = sp.editor == "steps" || sp.editor == "trancegate";
    const auto& gd = graphs::graphFor (sp);
    const auto& fd = graphs::faceFor (sp);
    const bool full = n.expanded;
    auto ownedByGraph = [&] (int i) { return std::find (gd.owned.begin(), gd.owned.end(), i) != gd.owned.end(); };
    // every control the module could show on its face
    std::vector<int> allChoices, allKnobs;
    for (int i = 0; i < (int) sp.params.size(); ++i)
    {
        const auto& ps = sp.params[(size_t) i];
        if (ps.name == "Unused") continue;
        if (ps.isChoice()) { if (ps.name.rfind ("Gate ", 0) != 0 && graphs::showAutomaticChoice (sp, i)) allChoices.push_back (i); continue; }
        if (isSteps && ps.name.rfind ("Step ", 0) == 0) continue;
        if (sp.id == "vst_plugin" && ps.name.rfind ("Map ", 0) == 0) continue;     // mapped from the plugin menu instead
        if (sp.id == "hosted_plugin" && ps.name.rfind ("Map ", 0) == 0) continue;
        if (ownedByGraph (i)) continue;                                            // edited in the graph
        allKnobs.push_back (i);
    }
    std::vector<int> faceChoices, faceKnobs;
    if (full) { faceChoices = allChoices; faceKnobs = allKnobs; }
    else if (fd.defined) { faceChoices = fd.choices; faceKnobs = fd.knobs; }
    else
    {
        // generic simplification: the first few controls, the rest behind the expand toggle
        for (int i : allChoices) if ((int) faceChoices.size() < 2) faceChoices.push_back (i);
        for (int i : allKnobs)   if ((int) faceKnobs.size() < 4)   faceKnobs.push_back (i);
    }
    faceChoices.erase (std::remove_if (faceChoices.begin(), faceChoices.end(), [&] (int i) { return ! graphs::showAutomaticChoice (sp, i); }), faceChoices.end());
    // v59 / v60: oscillators show their unison (Voices, Detune, stereo Spread) on the normal face too
    if (! full && (sp.cat == sg::Category::Osc || sp.cat == sg::Category::Spectral))
        for (int i = 0; i < (int) sp.params.size(); ++i)
            if ((sp.params[(size_t) i].name == "Uni Voices" || sp.params[(size_t) i].name == "Uni Detune" || sp.params[(size_t) i].name == "Uni Spread")
                && std::find (faceKnobs.begin(), faceKnobs.end(), i) == faceKnobs.end())
                faceKnobs.push_back (i);
    if (! full)
    {
        if ((int) faceChoices.size() > kMaxChoices) faceChoices.resize ((size_t) kMaxChoices);
        if ((int) faceKnobs.size() > kMaxKnobs) faceKnobs.resize ((size_t) kMaxKnobs);
        // pitched generators: Octave / Semi / Cents always sit on the compact face (they replace the last knobs
        // when the face is full; the rest stays behind the expand toggle)
        const int tune[3] { sp.tuneOct, sp.tuneSemi, sp.tuneCents };
        int nTune = 0;
        for (int t : tune) if (t >= 0 && t < (int) sp.params.size() && ! ownedByGraph (t)) ++nTune;
        if (nTune > 0)
        {
            // each tuning control appears exactly once (not again as a regular knob, not when a graph edits it)
            std::vector<int> others;
            for (int i : faceKnobs) if (i != tune[0] && i != tune[1] && i != tune[2]) others.push_back (i);
            if ((int) others.size() > kMaxKnobs - nTune) others.resize ((size_t) (kMaxKnobs - nTune));
            faceKnobs = others;
            for (int t : tune)
                if (t >= 0 && t < (int) sp.params.size() && ! ownedByGraph (t) && std::find (faceKnobs.begin(), faceKnobs.end(), t) == faceKnobs.end())
                    faceKnobs.push_back (t);
        }
    }
    L.hiddenControls = std::max (0, (int) (allChoices.size() + allKnobs.size()) - (int) (faceChoices.size() + faceKnobs.size()) + (sp.growFrom >= 0 ? 0 : hiddenPorts));
    const bool codeable = sp.id != "group" && sp.id != "group_in" && sp.id != "group_out" && sp.id != "vst_plugin" && ! sp.isAudioOut;
    const bool bypassable = sp.id != "group" && sp.id != "group_in" && sp.id != "group_out" && ! sp.isAudioOut;
    const bool browsable = sp.id != "group_in" && sp.id != "group_out";
    const bool expandable = L.hiddenControls > 0 || n.expanded;
    const float titleInsets = 14.0f + titleRightInset (expandable, codeable, bypassable, browsable);
    const float nameWidth = juce::GlyphArrangement::getStringWidth (uiFont (12.5f, true), moduleTitle (n));
    // ---- v64 Smart Module Resize: one central responsive layout for every module ----------------------------
    // userW / userH = 0: the classic default layout, unchanged (4 knob columns, default visual heights).
    // A user size reflows the face: knob columns follow the width (knobs keep their size, spacing spreads evenly),
    // choices go side by side when there is room, and all extra height goes to the graph / display. Minimums keep
    // the title, the header buttons and every control readable; modules without a visual never grow empty space.
    const float defaultWidth = std::max (kMinNodeWidth, std::ceil (nameWidth + titleInsets + (showHeat ? 60.0f : 4.0f)));
    const bool sized = n.userW > 0.0f || n.userH > 0.0f;
    const float minWidth = std::max ({ 132.0f, std::ceil (nameWidth + titleInsets + 8.0f), faceKnobs.empty() ? 0.0f : kKnobW * std::min (2.0f, (float) faceKnobs.size()) + 8.0f });
    const float nodeWidth = n.userW > 0.0f ? std::clamp (n.userW, std::min (minWidth, defaultWidth), 1600.0f) : defaultWidth;
    L.minSize.x = std::min (minWidth, defaultWidth);
    for (int i = 0; i < (int) sp.outs.size(); ++i) L.outPos.push_back ({ n.x + nodeWidth + kPortOffset, n.y + kHeaderH + 4.0f + kRowH * ((float) i + 0.5f) });
    const int knobCols = ! sized ? 4 : std::clamp ((int) std::floor ((nodeWidth - 8.0f) / kKnobW), 1, 12);
    const int choiceCols = (sized && nodeWidth >= 300.0f && faceChoices.size() >= 2) ? std::min (3, std::max (1, (int) (nodeWidth / 150.0f))) : 1;
    // visual heights at their defaults
    const bool hasGraph = gd.kind != graphs::Kind::None;
    const float graphH0 = hasGraph ? graphs::graphHeight (gd) : 0.0f;
    float dh = 0.0f;
    const bool fxFallback = n.node->fxAudio && !hasGraph && (sp.editor.empty() || sp.editor == "juce_dsp");
    const bool hasDisplay = fxFallback || graphs::hasSecondaryDisplay (sp.editor, gd.kind);
    if (hasDisplay)
    {
        dh = fxFallback ? 64.0f : modern::handles (sp.editor) ? modern::faceHeight (sp.editor) : sp.editor == "readout" ? 26.0f : sp.editor == "groupview" ? 30.0f : sp.editor == "cppcode" ? 24.0f : sp.editor == "resonator" ? 66.0f : sp.editor == "matrix10" ? 84.0f
                 : sp.editor == "suppressor" ? 72.0f : sp.editor == "compressor" ? 58.0f : sp.editor == "limiter" ? 44.0f : sp.editor == "transient" ? 46.0f : sp.editor == "proeq" ? 84.0f
                 : sp.editor == "spectrum_view" || sp.editor == "eq_spectrogram" ? 110.0f : sp.editor == "xy_view" ? 150.0f : sp.editor == "scope4" ? 110.0f
                 : (sp.editor == "fileplayer" || sp.editor == "filerec") ? 34.0f : kDisplayH;
        if (sp.editor == "script")
            if (auto* sn = dynamic_cast<const sg::ScriptNode*> (n.node.get()))
            {
                auto pr = sn->getProgram();
                bool big = false, any = false;
                if (pr) for (auto& u : pr->ui) { any |= u.kind != "knob" && u.kind != "slider" && u.kind != "toggle"; big |= u.kind == "scope" || u.kind == "xy"; }
                dh = (pr && ! pr->ok()) ? 30.0f : big ? 74.0f : any ? 40.0f : 22.0f;
                if (pr && pr->ok() && pr->drawHeight > 0) dh = (float) pr->drawHeight;      // v16.9: the code's own display
            }
        if (sp.editor == "cppcode")
            if (const int h = codeview::displayHeight (*n.node); h > 0) dh = 22.0f + (float) h;
    }
    // content height at the default visual sizes (= the minimum height for this width)
    const int nKnobs = (int) faceKnobs.size(), nChoiceRows = ((int) faceChoices.size() + choiceCols - 1) / choiceCols;
    const float contentH = y + kRowH * (float) nChoiceRows + (nChoiceRows > 0 ? 3.0f : 0.0f) + (hasGraph ? graphH0 + 4.0f : 0.0f)
                         + (hasDisplay ? dh + 4.0f : 0.0f) + (nKnobs > 0 ? kKnobH * (float) ((nKnobs + knobCols - 1) / knobCols) : 0.0f) + 4.0f;
    L.minSize.y = contentH;
    float extra = (n.userH > contentH && (hasGraph || hasDisplay)) ? std::min (n.userH, 2400.0f) - contentH : 0.0f;
    // extra height: shared by graph and display in proportion to their default size
    const float visTot = (hasGraph ? graphH0 : 0.0f) + (hasDisplay ? dh : 0.0f);
    const float graphExtra = visTot > 0.0f && hasGraph ? extra * graphH0 / visTot : 0.0f;
    const float displayExtra = extra - graphExtra;
    for (int ci = 0; ci < (int) faceChoices.size(); ++ci)
    {
        const int col = ci % choiceCols, crow = ci / choiceCols;
        const float cw = (nodeWidth - 12.0f - 4.0f * (float) (choiceCols - 1)) / (float) choiceCols;
        L.choiceParam.push_back (faceChoices[(size_t) ci]);
        L.choices.push_back ({ n.x + 6.0f + (float) col * (cw + 4.0f), n.y + y + kRowH * (float) crow, cw, kRowH - 1.0f });
    }
    y += kRowH * (float) nChoiceRows;
    if (nChoiceRows > 0) y += 3.0f;
    if (hasGraph)
    {
        L.graph = { n.x + 6.0f, n.y + y, nodeWidth - 12.0f, graphH0 + graphExtra };
        y += L.graph.getHeight() + 4.0f;
    }
    if (hasDisplay)
    {
        L.display = { n.x + 6.0f, n.y + y, nodeWidth - 12.0f, dh + displayExtra };
        y += L.display.getHeight() + 4.0f;
    }
    {
        const int cols = std::max (1, std::min (knobCols, std::max (1, nKnobs)));
        const float gap = sized ? std::max (0.0f, (nodeWidth - 8.0f - (float) cols * kKnobW) / (float) cols) : 0.0f;
        int k = 0;
        for (int i : faceKnobs)
        {
            const int col = k % knobCols, knobRow = k / knobCols;
            L.knobParam.push_back (i);
            L.knobs.push_back ({ n.x + 4.0f + gap * 0.5f + (float) col * (kKnobW + gap), n.y + y + (float) knobRow * kKnobH, kKnobW, kKnobH });
            ++k;
        }
        if (k > 0) y += kKnobH * (float) ((k + knobCols - 1) / knobCols);
    }
    y += 4.0f;
    L.bounds = { n.x, n.y, nodeWidth, y };
    L.resize = { n.x + nodeWidth - 13.0f, n.y + y - 13.0f, 13.0f, 13.0f };     // v64 bottom-right resize handle
    L.header = { n.x, n.y, nodeWidth, kHeaderH };
    L.close  = { n.x + nodeWidth - 20.0f, n.y + 3.0f, 16.0f, 16.0f };
    if (const auto* t = sg::Registry::get().find (n.type); t != nullptr && ! t->universalFamily.empty())
    {   // v29.24: engine arrows right after the module icon
        const float ax = n.x + 7.0f + (kHeaderH >= 16.0f ? 17.0f : 0.0f);
        L.engPrev = { ax, n.y + 4.0f, 12.0f, 14.0f };
        L.engNext = { ax + 13.0f, n.y + 4.0f, 12.0f, 14.0f };
    }
    // v46: the code icon sits right after the module name (the name area keeps room for it)
    if (codeable)
    {
        const float nameX = n.x + 7.0f + (kHeaderH >= 16.0f ? 17.0f : 0.0f);
        const float maxX = n.x + nodeWidth - 7.0f - titleRightInset (expandable, false, bypassable, browsable) - 20.0f;
        L.code = { std::min (nameX + nameWidth + 5.0f, maxX), n.y + 4.0f, 20.0f, 14.0f };
    }
    // power button: bypass the module
    if (bypassable) L.power = { n.x + nodeWidth - 20.0f - 18.0f, n.y + 4.0f, 15.0f, 14.0f };
    // browse button: find a related module and add it beside this one
    if (browsable) L.browse = { n.x + nodeWidth - 20.0f - (bypassable ? 18.0f : 0.0f) - 18.0f, n.y + 4.0f, 15.0f, 14.0f };
    if (expandable)
        L.expand = { n.x + nodeWidth - 20.0f - (bypassable ? 18.0f : 0.0f) - (browsable ? 18.0f : 0.0f) - 38.0f - 32.0f, n.y + 4.0f, 30.0f, 14.0f };   // v69: wider for "MF n"
    return L;
}

juce::Path GridCanvas::cablePath (juce::Point<float> a, juce::Point<float> b) const
{
    juce::Path p;
    const float dx = std::max (40.0f, std::abs (b.x - a.x) * 0.5f);
    p.startNewSubPath (a);
    p.cubicTo (a.x + dx, a.y, b.x - dx, b.y, b.x, b.y);
    return p;
}

//------------------------------------------------------------------------------
void GridCanvas::timerCallback()
{
    if (proc.getReportVersion() != lastReport)
    {
        lastReport = proc.getReportVersion();
        feedbackSet.clear();
        for (auto& c : proc.getReport().feedbackCables) feedbackSet.insert ({ c.dstNode * 4096 + c.dstPort, c.srcNode * 4096 + c.srcPort });
    }
    autoScrollEdges();
    if (! isShowing() || covered) return;
    // structural change (or a slow safety refresh every 2 s): everything; otherwise only what changed
    const uint64_t structure = (uint64_t) proc.patchVersion * 1000003ull ^ (uint64_t) proc.getReportVersion();
    if (structure != lastStructure || ++idleFrames >= 60)
    {
        lastStructure = structure; idleFrames = 0;
        liveSig.clear(); cableLvl.clear();
        repaint();
        return;
    }
    updateLive();
}

juce::Rectangle<int> GridCanvas::nodeScreenRect (int nodeId) const
{
    auto it = layoutCache.find (nodeId);
    if (it == layoutCache.end()) return {};
    const auto& b = it->second.bounds;
    const float z = std::max (1.0f, zoom);
    return juce::Rectangle<float> (toScreen (b.getTopLeft()), toScreen (b.getBottomRight())).expanded (16.0f * z, 24.0f * z).getSmallestIntegerContainer();
}

// v26: repaint only the modules whose live state changed and the cables whose level changed (at most ~60 x / s),
// instead of the whole canvas at the display rate. Wide operations (pan, move, rubber band, new cable) repaint all.
void GridCanvas::updateLive()
{
    if (! isShowing() || covered) return;
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now - lastLiveMs < 15.0) return;
    lastLiveMs = now;
    if (drag == Drag::Move || drag == Drag::Pan || drag == Drag::Rubber || drag == Drag::Cable || drag == Drag::Minimap || hoverTapNode >= 0)
    {
        repaint();
        return;
    }
    const juce::ScopedTryLock sl (proc.patchLock);
    if (! sl.isLocked()) return;
    graphs::setBlockStamp (proc.engine.blockStamp.load (std::memory_order_relaxed));
    auto L_hasGraph = [this] (int id) { auto it = layoutCache.find (id); return it != layoutCache.end() && ! it->second.graph.isEmpty(); };
    float tail[16];
    const bool cpuTick = showHeat && now - lastCpuMs >= 250.0;
    if (cpuTick) lastCpuMs = now;
    // sound generators (oscillators, spectral, granular) redraw their face ~30x / s while they make sound: their
    // displays follow the live output / harmonics, which no parameter or display value reports
    if (now - lastGenMs >= 33.0) { lastGenMs = now; ++genFrame; }
    for (auto& n : proc.patch.nodes)
    {
        if (! n.node || n.parent != level) continue;
        uint64_t sig = 1469598103934665603ull;
        auto mix = [&sig] (uint64_t v) { sig ^= v + 0x9e3779b97f4a7c15ull + (sig << 6) + (sig >> 2); };
        auto mixf = [&mix] (float f) { uint32_t u; std::memcpy (&u, &f, 4); mix (u); };
        auto* nd = n.node.get();
        for (int i = 0; i < nd->numParams(); ++i) mixf (nd->p (i));
        mixf (nd->displayValue.load (std::memory_order_relaxed)); mixf (nd->lastOut.load (std::memory_order_relaxed));
        if (auto* r = nd->displayRing()) { r->readLatest (tail, 16); mix(r->sequence()); for (float v : tail) mixf (v); }
        if (auto* h = dynamic_cast<sg::CurveHost*> (nd)) for (int k = 0; k < h->numCurves(); ++k) mixf (h->playhead (k));
        if (nd->fxAudio && (nd->spec.editor.empty() || nd->spec.editor == "juce_dsp")) mix(genFrame);
        if (modern::handles (nd->spec.editor)) mix (modern::liveSignature (*nd));
        if (nd->spec.editor == "vocoder") mix (graphs::vocoderPreviewSignature (*nd));
        if (L_hasGraph (n.id)) mix (graphs::liveParamSignature (*nd));       // v50: modulated knobs / drawn data move the display
        if (nd->spec.cat == sg::Category::Osc || nd->spec.cat == sg::Category::Spectral || nd->spec.cat == sg::Category::Granular)
        {
            float lv = 0.0f;
            for (int o = 0; o < std::min (8, (int) nd->spec.outs.size()); ++o) lv = std::max (lv, nd->outLevel[o].load (std::memory_order_relaxed));
            mix (lv > 1.0e-4f ? (uint64_t) genFrame : 0x51u);
        }
        if (showHeat)
        {
            auto& q = cpuQ[n.id];
            if (cpuTick) q = (int) (nd->avgNs.load (std::memory_order_relaxed) / 200.0f);   // header readout: refresh 4x / s
            mix ((uint64_t) (uint32_t) q);
        }
        auto& old = liveSig[n.id];
        if (sig != old || animatedIds.count (n.id) > 0) { old = sig; repaint (nodeScreenRect (n.id)); }
    }
    // cables get brighter / wider with the signal: repaint one only when its level visibly changes
    const float z = std::max (1.0f, zoom);
    for (int ci = 0; ci < (int) proc.patch.cables.size(); ++ci)
    {
        const auto& c = proc.patch.cables[(size_t) ci];
        auto si = layoutCache.find (c.srcNode), di = layoutCache.find (c.dstNode);
        if (si == layoutCache.end() || di == layoutCache.end()) continue;
        const auto* sn = proc.patch.find (c.srcNode);
        if (sn == nullptr || ! sn->node) continue;
        if (c.srcPort >= (int) si->second.outPos.size() || c.dstPort >= (int) di->second.inPos.size()) continue;
        const float lvl = c.srcPort < 8 ? juce::jlimit (0.0f, 1.0f, sn->node->outLevel[c.srcPort].load()) : 0.0f;
        const int q = (int) std::lround (std::sqrt (lvl) * 12.0f);
        auto it = cableLvl.find (ci);
        if (it != cableLvl.end() && it->second == q) continue;
        cableLvl[ci] = q;
        const auto wb = cablePath (si->second.outPos[(size_t) c.srcPort], di->second.inPos[(size_t) c.dstPort]).getBounds();
        repaint (juce::Rectangle<float> (toScreen (wb.getTopLeft()), toScreen (wb.getBottomRight())).expanded (6.0f * z).getSmallestIntegerContainer());
    }
}

void GridCanvas::structureChanged()
{
    const juce::ScopedLock sl (proc.patchLock);
    for (auto it = selected.begin(); it != selected.end();)
        it = proc.patch.find (*it) ? std::next (it) : selected.erase (it);
    if (primary >= 0 && proc.patch.find (primary) == nullptr) primary = -1;
    if (level >= 0 && proc.patch.find (level) == nullptr) level = -1;     // the Macro we were in was undone / replaced
    if (onSelectionChanged) onSelectionChanged (primary);
    repaint();
}

void GridCanvas::refreshAtDisplayRate()
{
    updateLive();                       // v26: dirty regions only, at most ~60 x / s (was: the whole canvas every display frame)
}

void GridCanvas::edited (bool structural)
{
    if (structural)
    {
        { const juce::ScopedLock sl (proc.patchLock); proc.patch.refreshAllGroups(); }
        proc.requestCompile(); ++proc.patchVersion;
    }
    repaint();
}

//------------------------------------------------------------------------------
void GridCanvas::drawGrid (juce::Graphics& g)
{
    // 2026 canvas: soft radial wash + dot lattice (major dots every 5 cells) instead of a line grid
    const auto b = getLocalBounds().toFloat();
    g.fillAll (col::bg);
    {
        juce::ColourGradient wash (col::panel.withAlpha (0.9f), b.getCentreX(), b.getCentreY() * 0.8f,
                                   col::bg, b.getRight(), b.getBottom(), true);
        g.setGradientFill (wash); g.fillRect (b);
    }
    const float step = 24.0f * zoom;
    if (step < 6.0f) return;
    const float ox = std::fmod (offset.x, step), oy = std::fmod (offset.y, step);
    const int majorEvery = 5;
    const int ix0 = (int) std::floor (-offset.x / step), iy0 = (int) std::floor (-offset.y / step);
    const auto clip = g.getClipBounds().toFloat().expanded (step);
    const float dMinor = juce::jlimit (1.0f, 2.0f, 1.4f * zoom), dMajor = juce::jlimit (1.6f, 3.2f, 2.4f * zoom);
    const auto cMinor = col::gridMajor.withAlpha (step < 12.0f ? 0.5f : 0.9f), cMajor = col::textDim.withAlpha (0.28f);
    for (int i = 0; ; ++i)
    {
        const float x = ox + (float) i * step; if (x > b.getRight()) break;
        if (x < clip.getX() || x > clip.getRight()) continue;
        const bool mx = (ix0 + i) % majorEvery == 0;
        for (int j = 0; ; ++j)
        {
            const float y = oy + (float) j * step; if (y > b.getBottom()) break;
            if (y < clip.getY() || y > clip.getBottom()) continue;
            const bool major = mx && (iy0 + j) % majorEvery == 0;
            if (! major && step < 10.0f) continue;                       // zoomed far out: only the major lattice
            const float d = major ? dMajor : dMinor;
            g.setColour (major ? cMajor : cMinor);
            g.fillRect (x - d * 0.5f, y - d * 0.5f, d, d);
        }
    }
}

void GridCanvas::drawKnob (juce::Graphics& g, juce::Rectangle<float> r, const sg::ParamSpec& ps, float v, bool hot)
{
    const auto face = r.withTrimmedBottom (16.0f).reduced (6.0f, 2.0f);
    const bool bipolar = ps.minV < 0.0f && ps.maxV > 0.0f;
    drawRotaryControl (g, face, ps.toNorm (v), bipolar ? ps.toNorm (0.0f) : 0.0f,
                       -2.35f, 2.35f, hot ? col::select : col::accent, hot);
    g.setFont (uiFont (9.5f));
    g.setColour (hot ? col::text : col::textDim);
    auto lab = r.removeFromBottom (15.0f);
    g.drawFittedText (hot ? formatParam (ps, v) : juce::String (ps.shown()), lab.toNearestInt(), juce::Justification::centred, 1, 0.7f);
}

void GridCanvas::drawDisplay (juce::Graphics& g, const sg::PatchNode& n, juce::Rectangle<float> r)
{
    if (modern::handles (n.node->spec.editor)) { modern::draw (g, *n.node, r, false); return; }
    g.setColour (col::bg.withAlpha (0.85f));
    g.fillRoundedRectangle (r, 3.0f);
    const auto& ed = n.node->spec.editor;
    const auto cc = categoryColour (n.node->spec.cat);
    if (n.node->fxAudio && (ed.empty() || ed == "juce_dsp")) {
        constexpr int N=2048; std::array<float,N> samples{}; std::array<std::complex<float>,N> b{};
        n.node->fxAudio->readLatest(samples.data(),N);
        for(int i=0;i<N;++i)b[i]={samples[i]*(0.5f-0.5f*std::cos(sg::kTwoPi*i/N)),0};
        sg::FFT::get(N).perform(b.data(),false); juce::Path p; p.startNewSubPath(r.getX(),r.getBottom());
        for(int i=0;i<96;++i){int k=juce::jlimit(1,N/2-1,int(20*std::pow(1000.0,double(i)/95)*N/n.node->sr)); float db=20*std::log10(std::abs(b[k])*4/N+1e-7f); p.lineTo(r.getX()+r.getWidth()*i/95,r.getBottom()-r.getHeight()*juce::jlimit(0.0f,1.0f,(db+96)/96));}
        p.lineTo(r.getRight(),r.getBottom());p.closeSubPath();g.setColour(cc.withAlpha(0.55f));g.fillPath(p); return;
    }
    if (ed == "groupview")
    {
        int count = 0; for (auto& m : proc.patch.nodes) if (m.parent == n.id && m.type != "group_in" && m.type != "group_out") ++count;
        g.setColour (col::text); g.setFont (uiFont (11.0f, true));
        g.drawText (juce::String (count) + (count == 1 ? " module  (double-click)" : " modules  (double-click)"), r.reduced (6.0f, 0.0f), juce::Justification::centred, true);
        return;
    }
    if (ed == "trancegate")
    {
        const int steps = juce::jlimit (1, sg::kTranceMaxSteps, n.node->pi (0));
        const float w = r.getWidth() / (float) steps;
        float ph = -1.0f;
        if (auto* tg = n.node.get()) ph = tg->displayValue.load();
        for (int i = 0; i < steps; ++i)
        {
            const float v = n.node->p (sg::kTranceFirstStep + i);
            auto cell = juce::Rectangle<float> (r.getX() + (float) i * w + 0.75f, r.getY() + 2.0f, w - 1.5f, r.getHeight() - 4.0f);
            g.setColour (col::outline.withAlpha ((i / 4) % 2 ? 0.55f : 0.85f)); g.fillRect (cell);
            g.setColour (cc.withAlpha (0.35f + 0.65f * v));
            g.fillRect (cell.withTrimmedTop (cell.getHeight() * (1.0f - v)));
        }
        if (ph >= 0.0f)
        {
            const float x = r.getX() + ph * r.getWidth();
            g.setColour (col::select); g.drawLine (x, r.getY(), x, r.getBottom(), 1.5f);
        }
        return;
    }
    if (ed == "matrix10")
    {
        drawMatrix10Mini (g, r.reduced (3.0f), n.node.get());
        return;
    }
    if (ed == "resonator")
    {
        if (auto* rn = dynamic_cast<const sg::ResonatorNode*> (n.node.get()))
        {
            const bool bOn = rn->p (sg::reso::kStructure) >= 0.5f;
            if (! bOn) drawResonatorModes (g, r, *rn, 0, juce::Colour (0xff5ee8d2), false);
            else
            {
                auto a = r; auto b = a.removeFromBottom (r.getHeight() * 0.5f);
                drawResonatorModes (g, a.withTrimmedBottom (1.0f), *rn, 0, juce::Colour (0xff5ee8d2), false);
                drawResonatorModes (g, b.withTrimmedTop (1.0f), *rn, 1, juce::Colour (0xffb48ead), false);
            }
        }
        return;
    }
    if (ed == "cppcode")
    {
        if (codeview::displayHeight (*n.node) > 0 && r.getHeight() > 30.0f)
        {
            // v16.9: the module's draw() below the status line
            codeview::paint (g, r.withTrimmedTop (22.0f).reduced (2.0f, 1.0f), *n.node, cc);
            animatedViews = true;
            r = r.withHeight (22.0f);
        }
        // C++ module status: building / running / errors
        auto* cn = dynamic_cast<const sg::CppCodeNode*> (n.node.get());
        if (cn != nullptr && cn->untrusted())
        {   // v72: native code from a file waits for the user's approval (silent until then)
            g.setColour (juce::Colour (0xffffbd6d)); g.setFont (uiFont (10.0f, true));
            g.drawText ("Code from a file - open to review and trust", r.reduced (4.0f, 0.0f), juce::Justification::centredLeft, true);
            return;
        }
        auto m = cn ? cn->getModule() : nullptr;
        const int st = m ? m->state.load() : 0;
        juce::String txt; juce::Colour c = col::textDim;
        if (m && m->crashed()) { txt = "CRASHED - off (right-click: Restart)"; c = col::error; }
        else if (m && ! m->decl.ok()) { txt = "declaration error - open the editor"; c = col::error; }
        else if (st == 2) { txt = "C++  |  compiled, running"; c = juce::Colour (0xff7bdcff); }
        else if (st == 3) { const auto e = m->errors(); txt = juce::String ((int) e.size()) + " compile error" + (e.size() == 1 ? "" : "s") + " - open the editor"; c = col::error; }
        else if (st == 1) { txt = "C++  |  compiling..."; c = col::warn; }
        else txt = "C++  |  waiting for the compiler";
        g.setColour (juce::Colours::black.withAlpha (0.25f)); g.fillRoundedRectangle (r.reduced (3.0f, 2.0f), 3.0f);
        g.setColour (c); g.setFont (uiFont (10.5f, true));
        g.drawText (txt, r.reduced (8.0f, 2.0f), juce::Justification::centredLeft, true);
        return;
    }
    if (ed == "script")
    {
        auto* sn = dynamic_cast<const sg::ScriptNode*> (n.node.get());
        auto pr = sn ? sn->getProgram() : nullptr;
        auto rr = r.reduced (4.0f, 3.0f);
        if (pr == nullptr) return;
        if (! pr->ok())
        {
            for (auto& d : pr->diags) if (d.error)
            {
                g.setColour (col::error); g.setFont (uiFont (10.5f, true));
                g.drawFittedText ("line " + juce::String (d.line) + ": " + juce::String (d.message), rr.toNearestInt(), juce::Justification::centredLeft, 2);
                break;
            }
            return;
        }
        if (pr->drawHeight > 0)
        {
            // v16.9: @draw - the script paints its own animated display
            codeview::paint (g, r.reduced (2.0f, 2.0f), *n.node, cc);
            animatedViews = true;
            if (pr->nativeState.load() == 4 || sn->runtimeTrouble())
            {
                g.setColour (col::warn); g.setFont (uiFont (9.5f, true));
                g.drawText (pr->nativeState.load() == 4 ? "native code crashed - safe interpreter now" : "loop limit hit - check while / for", rr.removeFromBottom (12.0f), juce::Justification::centredLeft);
            }
            return;
        }
        if (pr->nativeState.load() == 4)
        {
            g.setColour (col::warn); g.setFont (uiFont (10.0f, true));
            g.drawText ("native code crashed - safe interpreter now", rr.removeFromBottom (12.0f), juce::Justification::centredLeft);
        }
        else if (sn->runtimeTrouble())
        {
            g.setColour (col::warn); g.setFont (uiFont (10.0f, true));
            g.drawText ("loop limit hit - check while / for", rr.removeFromBottom (12.0f), juce::Justification::centredLeft);
        }
        // scope / xy on the right, meters / leds / labels on the left
        int wi = 0;
        bool hasScope = false, hasXY = false;
        for (auto& u : pr->ui) { hasScope |= u.kind == "scope"; hasXY |= u.kind == "xy"; }
        juce::Rectangle<float> big;
        if (hasScope || hasXY) big = rr.removeFromRight (hasXY && ! hasScope ? rr.getHeight() : rr.getWidth() * 0.55f);
        float x = rr.getX();
        g.setFont (uiFont (9.5f));
        for (auto& u : pr->ui)
        {
            if (u.kind == "meter" && wi < (int) sn->watchNames.size())
            {
                const float v = juce::jlimit (0.0f, 1.0f, std::abs (sn->watch[wi++].load()));
                auto m = juce::Rectangle<float> (x, rr.getY(), 9.0f, rr.getHeight() - 11.0f);
                g.setColour (col::outline); g.fillRect (m);
                g.setColour (cc); g.fillRect (m.withTrimmedTop (m.getHeight() * (1.0f - v)));
                g.setColour (col::textDim); g.drawText (juce::String (u.a).substring (0, 4), juce::Rectangle<float> (x - 6.0f, rr.getBottom() - 10.0f, 21.0f, 10.0f), juce::Justification::centred);
                x += 22.0f;
            }
            else if (u.kind == "led" && wi < (int) sn->watchNames.size())
            {
                const bool on = sn->watch[wi++].load() > 0.5f;
                auto c2 = juce::Rectangle<float> (x + 1.0f, rr.getY() + 2.0f, 10.0f, 10.0f);
                g.setColour (on ? cc : col::outline); g.fillEllipse (c2);
                if (on) { g.setColour (cc.withAlpha (0.3f)); g.fillEllipse (c2.expanded (3.0f)); }
                g.setColour (col::textDim); g.drawText (juce::String (u.a).substring (0, 4), juce::Rectangle<float> (x - 6.0f, rr.getBottom() - 10.0f, 21.0f, 10.0f), juce::Justification::centred);
                x += 22.0f;
            }
            else if (u.kind == "label")
            {
                g.setColour (col::text); g.setFont (uiFont (10.5f, true));
                g.drawText (juce::String (u.text), juce::Rectangle<float> (x, rr.getY(), rr.getRight() - x, 14.0f), juce::Justification::centredLeft, true);
                g.setFont (uiFont (9.5f));
                x += 4.0f + (float) juce::GlyphArrangement::getStringWidthInt (uiFont (10.5f, true), u.text);
            }
        }
        if (! big.isEmpty() && hasScope)
        {
            auto sc = hasXY ? big.removeFromLeft (big.getWidth() - big.getHeight() - 4.0f) : big;
            g.setColour (col::bg); g.fillRect (sc);
            float buf[256];
            sn->scope.readLatest (buf, 256);
            float pk = 0.05f; for (float v : buf) pk = std::max (pk, std::abs (v));
            juce::Path pth;
            for (int i = 0; i < 256; ++i)
            {
                const float px = sc.getX() + sc.getWidth() * (float) i / 255.0f, py = sc.getCentreY() - buf[i] / pk * sc.getHeight() * 0.45f;
                if (i == 0) pth.startNewSubPath (px, py); else pth.lineTo (px, py);
            }
            g.setColour (cc); g.strokePath (pth, juce::PathStrokeType (1.2f));
            if (hasXY) big = big.removeFromRight (big.getHeight());
        }
        if (! big.isEmpty() && hasXY)
            for (auto& u : pr->ui) if (u.kind == "xy")
            {
                int ia = -1, ib = -1;
                for (int i = 0; i < n.node->numParams(); ++i) { if (n.node->spec.params[(size_t) i].name == u.a) ia = i; if (n.node->spec.params[(size_t) i].name == u.b) ib = i; }
                auto pad = big.withSizeKeepingCentre (big.getHeight(), big.getHeight());
                g.setColour (col::bg); g.fillRect (pad);
                g.setColour (col::outline); g.drawRect (pad, 1.0f);
                if (ia >= 0 && ib >= 0)
                {
                    const float nx = n.node->spec.params[(size_t) ia].toNorm (n.node->p (ia)), ny = n.node->spec.params[(size_t) ib].toNorm (n.node->p (ib));
                    const juce::Point<float> pt (pad.getX() + nx * pad.getWidth(), pad.getBottom() - ny * pad.getHeight());
                    g.setColour (cc.withAlpha (0.25f)); g.fillEllipse (juce::Rectangle<float> (14.0f, 14.0f).withCentre (pt));
                    g.setColour (cc); g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (pt));
                }
                break;
            }
        if (pr->ui.empty() || (! hasScope && ! hasXY && x == rr.getX()))
        {
            g.setColour (col::textDim); g.setFont (uiFont (10.0f));
            g.drawText ("code - double-click to edit", rr, juce::Justification::centredLeft, true);
        }
        return;
    }
    if (ed == "plugin")
    {
        if (auto* hp = dynamic_cast<sghost::HostedPluginNode*> (n.node.get()))
        {
            auto rr = r.reduced (6.0f, 4.0f);
            const auto& d = hp->description();
            g.setFont (uiFont (12.0f, true)); g.setColour (hp->isLoaded() ? cc : col::warn);
            g.drawText (hp->isLoaded() ? d.name : juce::String (hp->pluginName()), rr.removeFromTop (15.0f), juce::Justification::centredLeft, true);
            g.setFont (uiFont (10.0f)); g.setColour (col::textDim);
            if (hp->isLoaded())
            {
                g.drawText (d.manufacturerName + "  -  " + (d.isInstrument ? "instr. " : "effect ") + juce::String (d.numInputChannels) + "/" + juce::String (d.numOutputChannels) + " ch",
                            rr.removeFromTop (13.0f), juce::Justification::centredLeft, true);
                juce::String maps;
                for (int i = 0; i < 4; ++i) if (hp->pi (sghost::HostedPluginNode::pMap1 + i) >= 0) maps << "M" << (i + 1) << ":" << hp->mapName (i).substring (0, 9) << " ";
                g.drawText (maps.isEmpty() ? juce::String ("double-click: plugin window") : maps, rr.removeFromTop (13.0f), juce::Justification::centredLeft, true);
            }
            else g.drawFittedText ("Drop a .vst3 here, or right-click > Plugin: load", rr.toNearestInt(), juce::Justification::topLeft, 2);
        }
        return;
    }
    if (ed == "chronoflow")
    {
        if (auto* cf = dynamic_cast<sg::ChronoflowNode*> (n.node.get()))
        {
            float h=r.getHeight()/std::max(1,cf->laneCount());
            for(int l=0;l<cf->laneCount();++l){int count=cf->laneSteps(l);float w=r.getWidth()/count;for(int k=0;k<count;++k){auto cell=cf->pattern()[l].cells[k];g.setColour(cc.withAlpha(0.08f+0.85f*cell.amount));g.fillRect(juce::Rectangle<float>(r.getX()+k*w,r.getY()+l*h,w,h).reduced(0.5f));}if(cf->playhead(l)>=0){g.setColour(col::text);g.drawVerticalLine((int)(r.getX()+cf->playhead(l)*w),r.getY()+l*h,r.getY()+(l+1)*h);}}

        }
        return;
    }
    if (ed == "sequencer")
    {
        if (auto* sq = dynamic_cast<sg::SequencerNode*> (n.node.get()))
        {
            const auto& pat = sq->getPattern();
            int lo = 127, hi = 0;
            for (auto& nt : pat.notes) { lo = std::min (lo, nt.pitch); hi = std::max (hi, nt.pitch); }
            if (lo > hi) { lo = 48; hi = 72; }
            lo -= 1; hi += 1;
            const float len = std::max (0.25f, pat.lengthBeats);
            const float rowH = r.getHeight() / (float) std::max (1, hi - lo + 1);
            for (int b = 1; b < (int) len; ++b)
            {
                const float x = r.getX() + r.getWidth() * (float) b / len;
                g.setColour (col::outline.withAlpha (b % 4 == 0 ? 0.9f : 0.4f)); g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
            }
            for (auto& nt : pat.notes)
            {
                const float x = r.getX() + r.getWidth() * nt.start / len, wN = std::max (2.0f, r.getWidth() * nt.len / len);
                const float y = r.getBottom() - (float) (nt.pitch - lo + 1) * rowH;
                g.setColour (cc.withAlpha (0.35f + 0.65f * nt.vel * nt.prob));
                g.fillRoundedRectangle (x, y, wN - 1.0f, std::max (2.0f, rowH - 0.5f), 1.0f);
            }
            const float ph = sq->uiPlayhead();
            if (ph >= 0.0f)
            {
                g.setColour (col::text.withAlpha (0.8f));
                g.drawVerticalLine ((int) (r.getX() + r.getWidth() * ph / len), r.getY(), r.getBottom());
            }
        }
        return;
    }
    // v19 displays
    if (ed == "spectrum_view")
    {
        if (auto* ring = n.node->displayRing())
        {
            constexpr int N = 2048;
            static std::map<const sg::Node*, std::vector<float>> smooth;           // per module, UI thread only
            auto& sm = smooth[n.node.get()];
            if (sm.size() != N / 2) sm.assign (N / 2, -140.0f);
            std::vector<float> buf (N); ring->readLatest (buf.data(), N);
            std::vector<std::complex<float>> X (N);
            for (int i = 0; i < N; ++i) X[(size_t) i] = { buf[(size_t) i] * (0.5f - 0.5f * std::cos (2.0f * sg::kPi * i / N)), 0.0f };
            sg::FFT::get (N).perform (X.data(), false);
            const float sr = (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0);
            const float range = n.node->p (0), tilt = n.node->p (1), a = n.node->p (2);
            for (int k = 1; k < N / 2; ++k)
            {
                const float db = 20.0f * std::log10 (std::abs (X[(size_t) k]) * 4.0f / N + 1e-9f) + tilt * std::log2 (std::max (1.0f, k * sr / N) / 1000.0f);
                sm[(size_t) k] = db > sm[(size_t) k] ? db : sm[(size_t) k] * a + db * (1.0f - a);
            }
            g.setColour (col::outline.withAlpha (0.6f));
            for (float f : { 100.0f, 1000.0f, 10000.0f })
            {
                const float x = r.getX() + r.getWidth() * std::log (f / 20.0f) / std::log (1000.0f);
                g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
            }
            juce::Path p; bool started = false;
            for (int px = 0; px < (int) r.getWidth(); ++px)
            {
                const float f = 20.0f * std::pow (1000.0f, (float) px / r.getWidth());
                const int k = juce::jlimit (1, N / 2 - 1, (int) (f * N / sr));
                const int k2 = juce::jlimit (k, N / 2 - 1, (int) (20.0f * std::pow (1000.0f, (float) (px + 1) / r.getWidth()) * N / sr));
                float v = -200.0f; for (int q = k; q <= k2; ++q) v = std::max (v, sm[(size_t) q]);
                const float y = r.getBottom() - juce::jlimit (0.0f, 1.0f, (v + range) / range) * r.getHeight();
                if (! started) { p.startNewSubPath (r.getX() + px, y); started = true; } else p.lineTo (r.getX() + px, y);
            }
            g.setColour (cc); g.strokePath (p, juce::PathStrokeType (1.2f));
            animatedViews = true;
        }
        return;
    }
    if (ed == "eq_spectrogram")
    {
        if (auto* ring = n.node->displayRing())
        {
            const float displaySr = (float) juce::jmax (8000.0, proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0);
            const float maxHz = displaySr * 0.48f;
            constexpr int fftSize = 1024, columns = 32, rows = 64, hop = 512;
            constexpr int historySize = (columns - 1) * hop + fftSize;
            struct Cache { juce::Image image; juce::uint32 updated = 0; };
            static std::map<const sg::Node*, Cache> caches;
            auto& cache = caches[n.node.get()];
            const auto now = juce::Time::getMillisecondCounter();
            if (cache.image.isNull() || now - cache.updated >= 180)
            {
                std::vector<float> samples (historySize);
                ring->readLatest (samples.data(), historySize);
                juce::Image image (juce::Image::RGB, columns, rows, true);
                std::vector<std::complex<float>> spectrum (fftSize);
                for (int x = 0; x < columns; ++x)
                {
                    std::fill (spectrum.begin(), spectrum.end(), std::complex<float> {});
                    const int start = x * hop;
                    for (int i = 0; i < fftSize; ++i)
                    {
                        const float hann = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (fftSize - 1));
                        spectrum[(size_t) i] = { samples[(size_t) (start + i)] * hann, 0.0f };
                    }
                    sg::FFT::get (fftSize).perform (spectrum.data(), false);
                    for (int y = 0; y < rows; ++y)
                    {
                        const float fTop = maxHz * std::pow (30.0f / maxHz, (float) y / (float) rows);
                        const float fBottom = maxHz * std::pow (30.0f / maxHz, (float) (y + 1) / (float) rows);
                        const int k0 = juce::jlimit (1, fftSize / 2 - 1, (int) std::floor (fBottom * fftSize / displaySr));
                        const int k1 = juce::jlimit (k0, fftSize / 2 - 1, (int) std::ceil (fTop * fftSize / displaySr));
                        float mag = 0.0f;
                        for (int k = k0; k <= k1; ++k) mag = juce::jmax (mag, std::abs (spectrum[(size_t) k]) * (2.0f / (float) fftSize));
                        const float db = 20.0f * std::log10 (mag + 1.0e-6f);
                        const float spectralLevel = juce::jlimit (0.0f, 1.0f, (db + 84.0f) / 78.0f);
                        image.setPixelAt (x, y, juce::Colour::fromHSV (0.68f - 0.64f * spectralLevel, 0.86f, 0.12f + 0.88f * spectralLevel, 1.0f));
                    }
                }
                cache.image = std::move (image);
                cache.updated = now;
            }
            g.drawImage (cache.image, r);
            g.setColour (col::outline.withAlpha (0.6f));
            for (float hz : { 100.0f, 1000.0f, 10000.0f })
            {
                const float y = r.getY() + r.getHeight() * std::log (maxHz / hz) / std::log (maxHz / 30.0f);
                g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
            }
            g.setColour (col::text.withAlpha (0.82f)); g.setFont (uiFont (8.5f, true));
            g.drawText ("10k", r.withTrimmedTop (2.0f).removeFromTop (10.0f).withTrimmedLeft (4.0f), juce::Justification::centredLeft);
            g.drawText ("1k", juce::Rectangle<float> (r.getX() + 4.0f, r.getCentreY() - 5.0f, 22.0f, 10.0f), juce::Justification::centredLeft);
            g.drawText ("100", juce::Rectangle<float> (r.getX() + 4.0f, r.getBottom() - 12.0f, 24.0f, 10.0f), juce::Justification::centredLeft);
            animatedViews = true;
        }
        return;
    }
    if (ed == "xy_view")
    {
        auto* rx = n.node->displayRingN (0); auto* ry = n.node->displayRingN (1);
        if (rx != nullptr && ry != nullptr)
        {
            constexpr int M = 1024;
            float xs[M], ys[M]; rx->readLatest (xs, M); ry->readLatest (ys, M);
            const bool gonio = n.node->pi (0) == 0;
            const float displayZoom = n.node->p (1);
            auto sq = r.withSizeKeepingCentre (std::min (r.getWidth(), r.getHeight()), std::min (r.getWidth(), r.getHeight())).reduced (3.0f);
            g.setColour (col::outline.withAlpha (0.6f));
            g.drawLine (sq.getCentreX(), sq.getY(), sq.getCentreX(), sq.getBottom()); g.drawLine (sq.getX(), sq.getCentreY(), sq.getRight(), sq.getCentreY());
            g.setColour (cc.withAlpha (0.55f));
            for (int i = 0; i < M; ++i)
            {
                float x = xs[i], y = ys[i];
                if (gonio) { const float m = (x + y) * 0.7071f, s = (x - y) * 0.7071f; x = s; y = m; }
                const float px = sq.getCentreX() + juce::jlimit (-1.0f, 1.0f, x * displayZoom) * sq.getWidth() * 0.5f;
                const float py = sq.getCentreY() - juce::jlimit (-1.0f, 1.0f, y * displayZoom) * sq.getHeight() * 0.5f;
                g.fillRect (px, py, 1.3f, 1.3f);
            }
            if (gonio)
            {
                g.setColour (col::textDim); g.setFont (uiFont (10.0f));
                g.drawText ("corr " + juce::String (n.node->displayValue.load(), 2), r.reduced (3.0f), juce::Justification::bottomLeft);
            }
            animatedViews = true;
        }
        return;
    }
    if (ed == "scope4")
    {
        const float sr = (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0);
        const int win = juce::jlimit (32, 8192, (int) (n.node->p (0) * 0.001f * sr));
        const float range = std::max (1e-4f, n.node->p (1));
        const bool trig = n.node->pi (2) == 0;
        std::vector<float> b0 (win * 2);
        if (auto* r0 = n.node->displayRingN (0)) r0->readLatest (b0.data(), win * 2);
        int start = win;                                                   // newest full window
        if (trig) for (int i = win - 1; i > 0; --i) if (b0[(size_t) i - 1] <= 0.0f && b0[(size_t) i] > 0.0f) { start = i; break; }
        const juce::Colour cols[4] { cc, col::accent2, col::select, col::warn };
        for (int k = 0; k < 4; ++k)
        {
            auto* ring = n.node->displayRingN (k);
            if (ring == nullptr) continue;
            std::vector<float> b (win * 2); ring->readLatest (b.data(), win * 2);
            juce::Path p;
            const int pts = std::min (win, (int) r.getWidth() * 2);
            for (int j = 0; j < pts; ++j)
            {
                const int i = start + (int) ((int64_t) j * win / pts);
                const float x = r.getX() + r.getWidth() * (float) j / (float) (pts - 1);
                const float y = r.getCentreY() - juce::jlimit (-1.2f, 1.2f, b[(size_t) juce::jmin (i, win * 2 - 1)] / range) * r.getHeight() * 0.42f;
                if (j == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (cols[k].withAlpha (0.9f)); g.strokePath (p, juce::PathStrokeType (1.1f));
        }
        animatedViews = true;
        return;
    }
    if (ed == "fileplayer" || ed == "filerec")
    {
        const float pr = sgfile::progress (*n.node);
        if (pr >= 0.0f)
        {
            g.setColour (cc.withAlpha (0.35f));
            g.fillRect (r.withWidth (r.getWidth() * juce::jlimit (0.0f, 1.0f, pr)).reduced (0.0f, 2.0f));
        }
        g.setColour (col::text); g.setFont (uiFont (11.0f));
        g.drawFittedText (sgfile::statusText (*n.node), r.reduced (4.0f, 1.0f).toNearestInt(), juce::Justification::centredLeft, 2);
        animatedViews = true;
        return;
    }
    if (ed == "scope")
    {
        if (auto* ring = n.node->displayRing())
        {
            float buf[512]; ring->readLatest (buf, 512);
            int start = 0;
            for (int i = 1; i < 256; ++i) if (buf[i - 1] <= 0.0f && buf[i] > 0.0f) { start = i; break; }
            float pk = 0.05f; for (int i = 0; i < 256; ++i) pk = std::max (pk, std::abs (buf[start + i]));
            juce::Path p;
            for (int i = 0; i < 256; ++i)
            {
                const float x = r.getX() + r.getWidth() * (float) i / 255.0f;
                const float y = r.getCentreY() - buf[start + i] / pk * r.getHeight() * 0.45f;
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (col::accent); g.strokePath (p, juce::PathStrokeType (1.2f));
        }
    }
    else if (ed == "readout")
    {
        g.setColour (col::text); g.setFont (monoFont (14.0f));
        g.drawText (juce::String (n.node->displayValue.load(), 3), r, juce::Justification::centred);
    }
    else if (ed == "compressor")
    {
        // v51 face: transfer curve with the live input level on it (left) + gain-reduction meter (right)
        const float gr = juce::jlimit (0.0f, 36.0f, n.node->displayValue.load (std::memory_order_relaxed));
        auto area = r.reduced (3.0f, 3.0f);
        auto tc = area.removeFromLeft (std::min (area.getHeight() * 1.25f, area.getWidth() * 0.45f));
        area.removeFromLeft (5.0f);
        g.setColour (col::grid); g.fillRoundedRectangle (tc, 3.0f);
        auto& nd = *n.node;
        const float thr = nd.p (0), ratio = nd.p (1), knee = nd.p (4), range = nd.p (sg::dynamics::rangeParam);
        const int style = nd.pi (9), mode = nd.pi (sg::dynamics::modeParam);
        auto xOf = [&tc] (float db) { return tc.getX() + tc.getWidth() * (db + 60.0f) / 60.0f; };
        auto yOf = [&tc] (float db) { return tc.getBottom() - tc.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f); };
        g.setColour (col::outline.withAlpha (0.5f)); g.drawLine (xOf (-60.0f), yOf (-60.0f), xOf (0.0f), yOf (0.0f), 0.8f);
        juce::Path tp;
        for (int i = 0; i <= 48; ++i)
        {
            const float in = -60.0f + 60.0f * (float) i / 48.0f;
            const float o = in + sg::dynamics::gainDb (in, thr, ratio, knee, style, mode, range);
            if (i == 0) tp.startNewSubPath (xOf (in), yOf (o)); else tp.lineTo (xOf (in), yOf (o));
        }
        g.setColour (cc); g.strokePath (tp, juce::PathStrokeType (1.5f));
        const auto dm = nd.dynamicsMeter();
        const float inDb = juce::jlimit (-60.0f, 0.0f, sg::gainToDb (std::max (1.0e-6f, dm.input)));
        if (inDb > -59.0f)
        {
            const float o = inDb + sg::dynamics::gainDb (inDb, thr, ratio, knee, style, mode, range);
            g.setColour (juce::Colours::white); g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre ({ xOf (inDb), yOf (o) }));
        }
        const auto meter = area.withSizeKeepingCentre (area.getWidth(), std::min (14.0f, area.getHeight()));
        g.setColour (col::grid); g.fillRoundedRectangle (meter, 3.0f);
        g.setColour (juce::Colour (0xffffbd6d));
        g.fillRoundedRectangle (meter.withWidth (meter.getWidth() * gr / 36.0f), 3.0f);
        g.setColour (col::text); g.setFont (monoFont (10.0f));
        g.drawText (juce::String (gr, 1) + " dB", meter.reduced (4.0f, 0.0f), juce::Justification::centredRight);
        g.setColour (col::textDim); g.setFont (uiFont (9.0f, true));
        g.drawText ("GR", area.withTrimmedBottom (area.getHeight() * 0.5f + 8.0f), juce::Justification::bottomLeft);
        animatedViews = true;
    }
    else if (ed == "limiter")
    {
        // v61 face: output peak against the ceiling (top) and gain reduction (bottom)
        const auto dm = n.node->dynamicsMeter();
        const float ceiling = n.node->p (1);
        auto area = r.reduced (4.0f, 4.0f);
        auto row = [&] (juce::Rectangle<float> m, float frac, juce::Colour c, const juce::String& txt, const juce::String& tag)
        {
            g.setColour (col::grid); g.fillRoundedRectangle (m, 3.0f);
            g.setColour (c); g.fillRoundedRectangle (m.withWidth (m.getWidth() * juce::jlimit (0.0f, 1.0f, frac)), 3.0f);
            g.setColour (col::text); g.setFont (monoFont (9.5f));
            g.drawText (txt, m.reduced (4.0f, 0.0f), juce::Justification::centredRight);
            g.setColour (col::bg); g.setFont (uiFont (9.0f, true));
            g.drawText (tag, m.reduced (4.0f, 0.0f), juce::Justification::centredLeft);
        };
        const float outDb = sg::gainToDb (std::max (1.0e-6f, dm.output));
        auto top = area.removeFromTop (area.getHeight() * 0.5f).reduced (0.0f, 1.5f);
        row (top, (outDb + 48.0f) / 48.0f, cc, juce::String (outDb, 1) + " dB", "OUT");
        const float cx = top.getX() + top.getWidth() * juce::jlimit (0.0f, 1.0f, (ceiling + 48.0f) / 48.0f);
        g.setColour (juce::Colour (0xffff6b6b)); g.drawLine (cx, top.getY() - 1.0f, cx, top.getBottom() + 1.0f, 1.5f);
        row (area.reduced (0.0f, 1.5f), -dm.gain / 18.0f, juce::Colour (0xffff6b6b), juce::String (-dm.gain, 1) + " dB", "GR");
        animatedViews = true;
    }
    else if (ed == "transient")
    {
        // v62 face: the Attack / Body / Sustain gain bars (centre = 0 dB) and the live gain needle
        using T = sg::TransientShaperNode;
        auto& nd = *n.node;
        auto area = r.reduced (4.0f, 3.0f);
        const float vals[3] = { nd.p (T::pAttack), nd.p (T::pBody), nd.p (T::pSustain) };
        const juce::Colour cols[3] = { juce::Colour (0xffff6b6b), juce::Colour (0xfffeca57), cc };
        const char* tags[3] = { "A", "B", "S" };
        const float w = area.getWidth() / 3.0f;
        for (int k = 0; k < 3; ++k)
        {
            auto col3 = juce::Rectangle<float> (area.getX() + w * (float) k, area.getY(), w, area.getHeight()).reduced (3.0f, 0.0f);
            g.setColour (col::grid); g.fillRoundedRectangle (col3, 3.0f);
            const float mid = col3.getCentreY(), h = col3.getHeight() * 0.5f * juce::jlimit (-1.0f, 1.0f, vals[k] / 24.0f);
            g.setColour (cols[k].withAlpha (0.85f));
            g.fillRect (h >= 0 ? juce::Rectangle<float> (col3.getX() + 1.0f, mid - h, col3.getWidth() - 2.0f, h)
                               : juce::Rectangle<float> (col3.getX() + 1.0f, mid, col3.getWidth() - 2.0f, -h));
            g.setColour (col::text); g.setFont (uiFont (9.0f, true));
            g.drawText (juce::String (tags[k]) + " " + juce::String (vals[k], 1), col3.reduced (3.0f, 1.0f), h >= 0 ? juce::Justification::centredBottom : juce::Justification::centredTop);
        }
        const float gnow = juce::jlimit (-24.0f, 24.0f, nd.displayValue.load (std::memory_order_relaxed));
        const float y = area.getCentreY() - area.getHeight() * 0.5f * gnow / 24.0f;
        g.setColour (juce::Colours::white.withAlpha (0.8f)); g.drawHorizontalLine ((int) y, area.getX(), area.getRight());
        animatedViews = true;
    }
    else if (ed == "proeq")
    {
        // v61 face: summed EQ curve with the numbered band dots (dynamic bands move live)
        if (auto* eq = dynamic_cast<sg::ProEQNode*> (n.node.get()))
        {
            using namespace sg::proeq;
            const auto pr = r.reduced (3.0f, 3.0f);
            g.setColour (col::grid); g.fillRoundedRectangle (pr, 3.0f);
            auto xOf = [&pr] (float hz) { return pr.getX() + pr.getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f); };
            auto yOf = [&pr] (float db) { return juce::jlimit (pr.getY(), pr.getBottom(), pr.getCentreY() - db / 24.0f * pr.getHeight() * 0.5f); };
            g.setColour (col::outline.withAlpha (0.5f)); g.drawHorizontalLine ((int) pr.getCentreY(), pr.getX(), pr.getRight());
            // Same pre/post analyzer selection and pink-noise tilt as the full editor.
            const int analyzer=eq->pi(pAnalyzer);
            for(int which=0;which<2;++which){
                if(!(which==0?(analyzer==2||analyzer==3):(analyzer==1||analyzer==3))) continue;
                const auto* ring=eq->displayRingN(which); if(!ring) continue;
                constexpr int N=4096;
                std::array<float,N> samples{}; std::array<std::complex<float>,N> bins{};
                ring->readLatest(samples.data(),N);
                for(int i=0;i<N;++i) bins[i]={samples[i]*(.5f-.5f*std::cos(sg::kTwoPi*i/N)),0};
                sg::FFT::get(N).perform(bins.data(),false);
                juce::Path spectrum; spectrum.startNewSubPath(pr.getX(),pr.getBottom());
                for(int x=0;x<=int(pr.getWidth());++x){
                    const float hz=20.f*std::pow(1000.f,x/std::max(1.f,pr.getWidth()));
                    const int k=std::clamp(int(hz*N/std::max(8000.,proc.getSampleRate())),1,N/2-1);
                    const float db=juce::Decibels::gainToDecibels(std::abs(bins[k])*4.f/N,-120.f)+3.f*std::log2(hz/1000.f);
                    spectrum.lineTo(pr.getX()+x,pr.getBottom()-pr.getHeight()*juce::jlimit(0.f,1.f,(db+90.f)/90.f));
                }
                spectrum.lineTo(pr.getRight(),pr.getBottom()); spectrum.closeSubPath();
                g.setColour((which==0?cc:col::textDim).withAlpha(.15f)); g.fillPath(spectrum);
            }
            Coef st[kBands][8]; int ns[kBands] {}; bool on[kBands] {};
            const double sr = std::max(8000.0, proc.getSampleRate());
            for (int b = 0; b < kBands; ++b)
            {
                const int o = bandBase(b);
                on[b] = eq->p (o + pOn) > 0.5f;
                if (on[b]) ns[b] = design (eq->pi (o + pType), eq->p (o + pFreq), eq->p (o + pGain) + eq->dynGainDb[b].load (std::memory_order_relaxed), eq->p (o + pQ), sr, st[b], 1 + std::clamp(eq->pi(slopeParam(b)),0,7));
            }
            juce::Path curve;
            const int W = std::max (2, (int) pr.getWidth());
            for (int i = 0; i <= W; i += 2)
            {
                const float x = pr.getX() + (float) i;
                const float hz = 20.0f * std::pow (1000.0f, (float) i / (float) W);
                double db = 0;
                for (int b = 0; b < kBands; ++b) if (on[b]) db += magDb (st[b], ns[b], hz, sr);
                if (i == 0) curve.startNewSubPath (x, yOf ((float) db)); else curve.lineTo (x, yOf ((float) db));
            }
            g.setColour (cc); g.strokePath (curve, juce::PathStrokeType (1.6f));
            g.setFont (uiFont (8.5f, true));
            for (int b = 0; b < kBands; ++b)
            {
                if (! on[b]) continue;
                const int o = bandBase(b), t = eq->pi (o + pType);
                const bool flat = t == LowCut || t == HighCut || t == Notch || t == BandPass;
                const juce::Point<float> c (xOf (eq->p (o + pFreq)), yOf (flat ? 0.0f : eq->p (o + pGain) + eq->dynGainDb[b].load (std::memory_order_relaxed)));
                g.setColour (cc.withAlpha (0.9f)); g.fillEllipse (juce::Rectangle<float> (11.0f, 11.0f).withCentre (c));
                g.setColour (col::bg); g.drawText (juce::String (b + 1), juce::Rectangle<float> (11.0f, 11.0f).withCentre (c), juce::Justification::centred);
            }
            if (eq->pi (pListen) > 0)
            {
                g.setColour (juce::Colours::white); g.setFont (uiFont (9.0f, true));
                g.drawText ("LISTEN " + juce::String (eq->pi (pListen)), pr.reduced (4.0f, 2.0f), juce::Justification::topRight);
            }
            animatedViews = true;
        }
    }
    else if (ed == "suppressor")
    {
        // v51 Spectral Suppressor face: live spectrum (fill) and the per-band cut (red, hanging from the top)
        if (auto* su = dynamic_cast<sg::SpectralSuppressorNode*> (n.node.get()))
        {
            const auto pr = r.reduced (3.0f, 3.0f);
            g.setColour (col::grid); g.fillRoundedRectangle (pr, 3.0f);
            const int D = sg::SpectralSuppressorNode::kDisp;
            juce::Path lvl, cut;
            lvl.startNewSubPath (pr.getX(), pr.getBottom());
            cut.startNewSubPath (pr.getX(), pr.getY());
            for (int x = 0; x <= (int) pr.getWidth(); ++x)
            {
                const int d = juce::jlimit (0, D - 1, (int) ((float) x / pr.getWidth() * (float) D));
                const float lv = su->dispLevel[(size_t) d].load (std::memory_order_relaxed);
                const float cdb = su->dispCut[(size_t) d].load (std::memory_order_relaxed);
                lvl.lineTo (pr.getX() + (float) x, pr.getBottom() - pr.getHeight() * juce::jlimit (0.0f, 1.0f, (lv + 90.0f) / 90.0f));
                cut.lineTo (pr.getX() + (float) x, pr.getY() + pr.getHeight() * juce::jlimit (0.0f, 1.0f, cdb / 24.0f));
            }
            lvl.lineTo (pr.getRight(), pr.getBottom()); lvl.closeSubPath();
            cut.lineTo (pr.getRight(), pr.getY()); cut.closeSubPath();
            g.setColour (cc.withAlpha (0.28f)); g.fillPath (lvl);
            g.setColour (juce::Colour (0xffff6b6b).withAlpha (0.75f)); g.fillPath (cut);
            g.setColour (col::text); g.setFont (monoFont (9.5f));
            g.drawText ("-" + juce::String (su->dispMaxCut.load(), 1) + " dB", pr.reduced (4.0f, 2.0f), juce::Justification::bottomRight);
            animatedViews = true;
        }
    }
    else if (ed == "steps")
    {
        const int steps = n.node->pi (0);
        const float w = r.getWidth() / 16.0f;
        for (int i = 0; i < 16; ++i)
        {
            const float v = n.node->p (5 + i);
            const bool on = n.node->p (21 + i) > 0.5f;
            auto bar = juce::Rectangle<float> (r.getX() + (float) i * w + 1.0f, r.getY(), w - 2.0f, r.getHeight());
            g.setColour (col::outline.withAlpha (i < steps ? 0.8f : 0.3f)); g.fillRect (bar);
            const float cy = bar.getCentreY(), h = v * bar.getHeight() * 0.5f;
            g.setColour ((on ? cc : col::textDim).withAlpha (i < steps ? 1.0f : 0.35f));
            g.fillRect (juce::Rectangle<float> (bar.getX(), std::min (cy, cy - h), bar.getWidth(), std::abs (h) + 1.0f));
        }
    }
    else if (ed == "partials")
    {
        if (auto* a = dynamic_cast<sg::AdditiveNode*> (n.node.get()))
        {
            const int N = 48;
            const float w = r.getWidth() / (float) N;
            const auto& amps = a->getAmps (a->nearestFrame (a->p (4)));
            g.setColour (col::accent.withAlpha (0.9f));
            for (int k = 1; k <= N; ++k)
            {
                const float h = juce::jlimit (0.0f, 1.0f, amps[(size_t) k]) * (r.getHeight() - 2.0f);
                g.fillRect (r.getX() + (float) (k - 1) * w, r.getBottom() - 1.0f - h, w * 0.75f, h);
            }
        }
    }
    else if (ed == "wavetable")
    {
        if (auto* wtn = dynamic_cast<sg::WavetableNode*> (n.node.get()))
        {
            const auto& banks = sg::builtinWaveBanks();
            const int t = wtn->pi (4);
            const float pos = wtn->p (5);
            std::vector<float> pts (128, 0.0f);
            if (t < (int) banks.size())
            {
                const auto& b = *banks[(size_t) t];
                const int f = juce::jlimit (0, b.numFrames() - 1, (int) std::lround (pos * (float) (b.numFrames() - 1)));
                for (int i = 0; i < 128; ++i) pts[(size_t) i] = b.frames[(size_t) f].read ((float) i / 128.0f, 0);
            }
            else if (! wtn->getUserFrames().empty())
            {
                const auto& fr = wtn->getUserFrames();
                const auto& w = fr[(size_t) juce::jlimit (0, (int) fr.size() - 1, (int) std::lround (pos * (float) (fr.size() - 1)))];
                for (int i = 0; i < 128; ++i) pts[(size_t) i] = w[(size_t) (i * (int) w.size() / 128)];
            }
            juce::Path p;
            for (int i = 0; i < 128; ++i)
            {
                const float x = r.getX() + r.getWidth() * (float) i / 127.0f, y = r.getCentreY() - pts[(size_t) i] * r.getHeight() * 0.42f;
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (cc); g.strokePath (p, juce::PathStrokeType (1.5f));
        }
    }
    else if (ed == "curve")
    {
        if (auto* h = dynamic_cast<sg::CurveHost*> (n.node.get()))
        {
            const auto cv = h->getCurve (0);
            juce::Path p;
            for (int i = 0; i <= 64; ++i)
            {
                const float x = (float) i / 64.0f;
                const auto pt = juce::Point<float> (r.getX() + x * r.getWidth(), r.getBottom() - 3.0f - cv.eval (x) * (r.getHeight() - 6.0f));
                if (i == 0) p.startNewSubPath (pt); else p.lineTo (pt);
            }
            if (h->loopStartParam (0) >= 0 && n.node->pi (4) > 0)
            {
                const float a = n.node->p (h->loopStartParam (0)), b = n.node->p (h->loopEndParam (0));
                g.setColour (col::accent2.withAlpha (0.12f)); g.fillRect (r.getX() + a * r.getWidth(), r.getY(), (b - a) * r.getWidth(), r.getHeight());
            }
            const bool custom = n.type != "lfo" || n.node->pi (0) == 8;
            g.setColour (cc.withAlpha (custom ? 1.0f : 0.35f)); g.strokePath (p, juce::PathStrokeType (1.5f));
            const float ph = h->playhead (0);
            if (ph >= 0.0f && custom) { const float x = r.getX() + ph * r.getWidth(); g.setColour (col::text); g.fillEllipse (x - 2.5f, r.getBottom() - 3.0f - cv.eval (ph) * (r.getHeight() - 6.0f) - 2.5f, 5.0f, 5.0f); }
            if (! custom) { g.setColour (col::textDim); g.setFont (uiFont (10.0f)); g.drawText ("double-click to draw a shape", r, juce::Justification::centred); }
        }
    }
    else if (ed == "specfilter")
    {
        if (auto* sf = dynamic_cast<sg::SpectralFilterNode*> (n.node.get()))
        {
            juce::Path p;
            for (int i = 0; i <= 80; ++i)
            {
                const float hz = 20.0f * std::pow (1000.0f, (float) i / 80.0f);
                const float db = juce::jlimit (-48.0f, 24.0f, sg::gainToDb (sf->responseGain (hz, 60.0f)));
                const float x = r.getX() + r.getWidth() * (float) i / 80.0f, y = r.getY() + (24.0f - db) / 72.0f * r.getHeight();
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (col::outline); g.drawHorizontalLine ((int) (r.getY() + r.getHeight() / 3.0f), r.getX(), r.getRight());
            g.setColour (cc); g.strokePath (p, juce::PathStrokeType (1.5f));
        }
    }
    else if (ed == "modal")
    {
        const int nm = n.node->pi (4);
        g.setColour (cc.withAlpha (0.8f));
        for (int k = 0; k < std::min (nm, 32); ++k)
        {
            const float x = r.getX() + 3.0f + (r.getWidth() - 6.0f) * (float) k / 32.0f;
            const float h = (r.getHeight() - 6.0f) * std::pow (0.88f, (float) k) * (0.3f + 0.7f * std::abs (std::sin (sg::kPi * (k + 1) * (0.07f + n.node->p (9) * 0.86f))));
            g.fillRect (x, r.getBottom() - 3.0f - h, std::max (1.5f, (r.getWidth() - 6.0f) / 40.0f), h);
        }
        g.setColour (col::textDim); g.setFont (uiFont (10.0f));
        g.drawText (formatParam (n.node->spec.params[3], n.node->p (3)).toUpperCase(), r.reduced (4.0f), juce::Justification::topRight);
    }
    else if (ed == "sampler")
    {
        if (auto* sm = dynamic_cast<sg::SamplerNode*> (n.node.get()))
        {
            const auto* sd = sm->uiSample();
            if (sd != nullptr && sd->length() > 0)
            {
                const int cols = (int) r.getWidth(), len = sd->length();
                for (int x = 0; x < cols; ++x)
                {
                    const int a = (int) ((int64_t) x * len / cols), b = std::max (a + 1, (int) ((int64_t) (x + 1) * len / cols));
                    float mn = 0, mx = 0;
                    for (int i = a; i < b; i += std::max (1, (b - a) / 24)) { mn = std::min (mn, sd->ch[0][(size_t) i]); mx = std::max (mx, sd->ch[0][(size_t) i]); }
                    g.setColour (juce::Colour::fromHSV (0.55f + 0.28f * std::sin ((float) x / (float) juce::jmax (1, cols) * juce::MathConstants<float>::twoPi), 0.72f, 0.96f, 0.95f));
                    g.drawVerticalLine ((int) r.getX() + x, r.getCentreY() - mx * r.getHeight() * 0.48f, r.getCentreY() - mn * r.getHeight() * 0.48f + 1.0f);
                }
                if (sm->pi (sg::SamplerNode::pLoop) > 0)
                {
                    const float a = sm->p (sg::SamplerNode::pLoopStart), b = sm->p (sg::SamplerNode::pLoopEnd);
                    g.setColour (col::accent2.withAlpha (0.18f)); g.fillRect (r.getX() + a * r.getWidth(), r.getY(), (b - a) * r.getWidth(), r.getHeight());
                }
                // slices
                if (const auto* tb = sm->uiSlices(); tb != nullptr && tb->count > 0 && tb->sampleId == sd->id)
                {
                    g.setColour (juce::Colour (0xffff9f43).withAlpha (0.85f));
                    for (int k = 0; k < tb->count; ++k)
                        g.drawVerticalLine ((int) (r.getX() + (float) (tb->starts[(size_t) k] / std::max (1, len - 1)) * r.getWidth()), r.getY() + r.getHeight() * 0.55f, r.getBottom());
                }
                // one playhead per sounding voice
                const float hv = sm->uiPlayhead();
                if (hv >= 0.0f)
                {
                    g.setColour (juce::Colour (0xff8fd9ff));
                    g.drawVerticalLine ((int) (r.getX() + hv * r.getWidth()), r.getY(), r.getBottom());
                }
                const int eng = sm->pi (sg::SamplerNode::pEngine), slc = sm->pi (sg::SamplerNode::pSliceMode), chr = sm->pi (sg::SamplerNode::pCharacter);
                juce::String tag = eng == 1 ? "FRAGMENTS" : eng == 2 ? "CYCLES" : sm->pi (sg::SamplerNode::pWarp) == 2 && slc == 0 ? "GRANULAR" : sm->pi (sg::SamplerNode::pWarp) == 1 && slc == 0 ? "STRETCH" : "";
                if (slc != 0) tag << (tag.isEmpty() ? "" : " ") << "SLICED";
                if (chr != 0 && eng == 0) tag << (tag.isEmpty() ? "" : " ") << (chr == 1 ? "SP12" : chr == 2 ? "8-BIT" : "TAPE");
                if (tag.isNotEmpty()) { g.setColour (col::textDim); g.setFont (uiFont (9.0f, true)); g.drawText (tag, r.reduced (3.0f, 1.0f), juce::Justification::topRight); }
            }
            else { g.setColour (col::textDim); g.setFont (uiFont (10.5f)); g.drawText ("drop audio here / double-click", r, juce::Justification::centred); }
        }
    }
    else if (ed == "convolver")
    {
        if (auto* cvn = dynamic_cast<sgdsp::ConvolverNode*> (n.node.get()))
        {
            const auto env = cvn->irPreview ((int) r.getWidth());
            g.setColour (cc.withAlpha (0.75f));
            for (int x = 0; x < (int) env.size(); ++x)
                g.drawVerticalLine ((int) r.getX() + x, r.getBottom() - env[(size_t) x] * (r.getHeight() - 12.0f), r.getBottom());
            g.setColour (col::text); g.setFont (uiFont (9.5f, true));
            g.drawText (cvn->irName() + "  " + juce::String (cvn->irSeconds(), 2) + " s", r.reduced (3.0f, 1.0f), juce::Justification::topLeft, true);
        }
    }
    else if (ed == "resynth")
    {
        if (auto* rs = dynamic_cast<sg::ResynthNode*> (n.node.get()))
            if (const auto* d = rs->uiData())
            {
                const int cols = std::min ((int) r.getWidth(), d->numFrames), rows = 24;
                const float cw = r.getWidth() / (float) cols, rh = r.getHeight() / (float) rows;
                for (int x = 0; x < cols; ++x)
                {
                    const int f = x * d->numFrames / cols;
                    for (int y = 0; y < rows; ++y)
                    {
                        const float v = d->spec[(size_t) f * sg::ResynthData::S + (size_t) (y * sg::ResynthData::S / rows)];
                        if (v < 0.15f) continue;
                        g.setColour (juce::Colour::fromHSV (0.72f - 0.62f * v, 0.85f, v, 1.0f));
                        g.fillRect (r.getX() + (float) x * cw, r.getBottom() - (float) (y + 1) * rh, cw + 0.5f, rh + 0.5f);
                    }
                }
                const float ph = rs->uiPlayhead();
                if (ph >= 0.0f) { g.setColour (col::select); g.drawVerticalLine ((int) (r.getX() + ph * r.getWidth()), r.getY(), r.getBottom()); }
            }
    }
    else if (ed == "resynthx")
    {
        // v16.9 Resynth X: the sound's spectrogram (or the image), playhead, and what the analysis / the net are doing
        if (auto* rxn = dynamic_cast<sg::ResynthXNode*> (n.node.get()))
        {
            auto m = rxn->modelA();
            if (m && m->frames > 0)
            {
                const int cols = std::min ((int) r.getWidth(), m->frames), rows = 20;
                const float cw = r.getWidth() / (float) cols, rh = (r.getHeight() - 12.0f) / (float) rows;
                for (int x = 0; x < cols; ++x)
                {
                    const int f = x * m->frames / cols;
                    for (int y = 0; y < rows; ++y)
                    {
                        const float v = m->spec[(size_t) f * sg::rx::S + (size_t) (y * sg::rx::S / rows)];
                        if (v < 0.15f) continue;
                        g.setColour (m->fromImage ? juce::Colour::fromHSV (0.12f, 0.15f, v, 1.0f) : juce::Colour::fromHSV (0.72f - 0.62f * v, 0.85f, v, 1.0f));
                        g.fillRect (r.getX() + (float) x * cw, r.getBottom() - 12.0f - (float) (y + 1) * rh, cw + 0.5f, rh + 0.5f);
                    }
                }
                const float ph = rxn->uiPlayhead();
                if (ph >= 0.0f && proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0)
                { g.setColour (col::select); g.drawVerticalLine ((int) (r.getX() + ph / (float) std::max (1, m->frames - 1) * r.getWidth()), r.getY(), r.getBottom() - 12.0f); }
            }
            const int st = rxn->stage();
            auto net = rxn->net();
            g.setFont (uiFont (9.5f, true));
            g.setColour (st != 0 ? col::warn : col::textDim);
            const juce::String status = st == 1 ? juce::String ("analysing...")
                                      : st == 2 ? "net learning " + juce::String ((int) std::lround (rxn->progress() * 100.0f)) + "%"
                                      : m == nullptr ? juce::String ("drop a sound or an image")
                                      : juce::String (m->name) + (net && net->trained ? "  |  net ready" : "");
            g.drawText (status, r.withTop (r.getBottom() - 12.0f).reduced (3.0f, 0.0f), juce::Justification::centredLeft, true);
            if (st != 0) animatedViews = true;
        }
    }
    else if (ed == "sample")
    {
        if (auto* gr = dynamic_cast<sg::GranularNode*> (n.node.get()))
        {
            const auto* sd = gr->uiSample();
            if (gr->pi (0) == 1 && sd != nullptr && sd->length() > 0)
            {
                const int cols = (int) r.getWidth();
                const int len = sd->length();
                g.setColour (cc.withAlpha (0.8f));
                for (int x = 0; x < cols; ++x)
                {
                    const int a = (int) ((int64_t) x * len / cols), b = std::max (a + 1, (int) ((int64_t) (x + 1) * len / cols));
                    float mn = 0, mx = 0;
                    for (int i = a; i < b; i += std::max (1, (b - a) / 32)) { mn = std::min (mn, sd->ch[0][(size_t) i]); mx = std::max (mx, sd->ch[0][(size_t) i]); }
                    g.drawVerticalLine ((int) r.getX() + x, r.getCentreY() - mx * r.getHeight() * 0.48f, r.getCentreY() - mn * r.getHeight() * 0.48f + 1.0f);
                }
                const float ph = gr->uiPlayhead();
                g.setColour (col::text); g.drawVerticalLine ((int) (r.getX() + ph * r.getWidth()), r.getY(), r.getBottom());
            }
            else
            {
                g.setColour (col::textDim); g.setFont (uiFont (11.0f));
                g.drawText (gr->pi (0) == 1 ? "double-click to load a sample" : "LIVE INPUT BUFFER", r, juce::Justification::centred);
                const float pos = gr->p (1);
                g.setColour (cc); g.drawVerticalLine ((int) (r.getRight() - pos * r.getWidth()), r.getY(), r.getBottom());
            }
        }
    }
}

static int directParameterPort (const sg::PatchNode& n, int param);

void GridCanvas::drawNode (juce::Graphics& g, const sg::PatchNode& n, const Layout& L)
{
    const auto& sp = n.node->spec;
    const auto& rep = proc.getReport();
    const bool live = rep.live.count (n.id) ? rep.live.at (n.id) : true;
    const auto dom = rep.domains.count (n.id) ? rep.domains.at (n.id) : sg::Domain::Voice;
    const bool sel = selected.count (n.id) > 0;
    const auto cc = categoryColour (sp.cat);
    // Keep node faces fully opaque so overlapping modules remain readable. Bypass
    // state is already shown by the OFF badge and power button; dead-code status
    // is available in the compiler/debugger views.
    constexpr float alpha = 1.0f;

    auto b = L.bounds;
    // soft two-layer shadow, gradient face, 1 px top highlight
    g.setColour (juce::Colours::black.withAlpha (sel ? 0.5f : 0.28f));
    g.fillRoundedRectangle (b.translated (0.0f, 4.0f).expanded (2.0f), 10.0f);
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillRoundedRectangle (b.translated (0.0f, 1.5f), 8.0f);
    if (sel) { g.setColour (col::select.withAlpha (0.14f)); g.fillRoundedRectangle (b.expanded (5.0f), 12.0f); }
    {
        const auto face = hover.node == n.id ? col::nodeHi : col::node;
        g.setGradientFill (juce::ColourGradient (face.brighter (0.12f), b.getX(), b.getY(), face.darker (0.15f), b.getX(), b.getBottom(), false));
        g.fillRoundedRectangle (b, 8.0f);
        g.setColour (juce::Colours::white.withAlpha (0.06f)); g.drawRoundedRectangle (b.reduced (0.5f), 8.0f, 1.0f);
    }
    if (n.id == fileDropNode)
    {
        g.setColour (col::accent.withAlpha (0.9f)); g.drawRoundedRectangle (b.expanded (3.0f), 8.0f, 2.5f);
    }

    // header
    auto h = L.header;
    juce::Path hp; hp.addRoundedRectangle (h.getX(), h.getY(), h.getWidth(), h.getHeight(), 8.0f, 8.0f, true, true, false, false);
    g.setGradientFill (juce::ColourGradient (cc.brighter (0.12f), h.getX(), h.getY(), cc.darker (0.12f), h.getRight(), h.getBottom(), false));
    g.fillPath (hp);
    g.setColour (juce::Colours::white.withAlpha (0.18f));
    g.drawHorizontalLine ((int) h.getY() + 1, h.getX() + 6.0f, h.getRight() - 6.0f);
    if (h.getHeight() >= 16.0f)          // v33: module icon at the left of the header
        icons::drawModuleIcon (g, juce::Rectangle<float> (h.getX() + 5.0f, h.getCentreY() - 7.0f, 14.0f, 14.0f), sp, juce::Colours::black.withAlpha (0.78f));
    for (int k = 0; k < 2; ++k)
    {   // v29.24 engine arrows (Universal modules)
        const auto r = k == 0 ? L.engPrev : L.engNext;
        if (r.isEmpty()) continue;
        const bool hot = hover.node == n.id && hover.what == (k == 0 ? Hit::EngPrev : Hit::EngNext);
        g.setColour (juce::Colours::black.withAlpha (hot ? 0.35f : 0.18f)); g.fillRoundedRectangle (r, 3.0f);
        juce::Path tri; const float cx = r.getCentreX(), cy = r.getCentreY();
        if (k == 0) tri.addTriangle (cx + 2.5f, cy - 4.0f, cx + 2.5f, cy + 4.0f, cx - 3.0f, cy);
        else tri.addTriangle (cx - 2.5f, cy - 4.0f, cx - 2.5f, cy + 4.0f, cx + 3.0f, cy);
        g.setColour (juce::Colours::black.withAlpha (hot ? 0.95f : 0.75f)); g.fillPath (tri);
    }
    g.setColour (juce::Colours::black.withAlpha (0.85f));
    g.setFont (uiFont (12.5f, true));
    const auto title = moduleTitle (n);
    {
        // module name, then the per-module CPU readout right after it (avgNs is sampled and smoothed by the engine,
        // so the readout adds no work to the audio callback)
        auto tr = titleRect (L);
        juce::String cpuText; float cpuFrac = 0.0f; float cpuW = 0.0f;
        if (showHeat)
        {
            const bool profiling = proc.engine.profiling.load (std::memory_order_relaxed);
            const double budgetNs = (double) proc.patch.settings.blockSize / std::max (1.0, proc.getSampleRate()) * 1.0e9;
            const double usage = profiling && live ? 100.0 * (double) n.node->avgNs.load (std::memory_order_relaxed) / std::max (1.0, budgetNs) : 0.0;
            cpuFrac = (float) juce::jlimit (0.0, 1.0, usage * 0.01);
            cpuText = profiling ? juce::String (usage, usage < 10.0 ? 1 : 0) + "%" : juce::String ("-");
            // v29.23: a fixed width (the widest reading) - the pill and the module name next to it no longer grow and
            // shrink with the signal activity / CPU number
            cpuW = juce::GlyphArrangement::getStringWidth (uiFont (8.5f, true), "100%") + 8.0f;
        }
        const float nameW = juce::GlyphArrangement::getStringWidth (uiFont (12.5f, true), title);
        const bool showCpu = cpuW > 0.0f && tr.getWidth() > cpuW + 6.0f;         // the readout has priority over the name's length
        auto nameR = tr.withWidth (showCpu ? juce::jmin (nameW + 1.0f, tr.getWidth() - cpuW - 5.0f) : tr.getWidth());
        if (! L.code.isEmpty()) nameR = nameR.withRight (juce::jmin (nameR.getRight(), L.code.getX() - 2.0f));   // v46: the code icon follows the name
        if (n.id != renameNode)
            g.drawFittedText (title, nameR.toNearestInt(), juce::Justification::centredLeft, 1, 0.58f);
        if (showCpu)
        {
            auto pill = juce::Rectangle<float> ((L.code.isEmpty() ? nameR.getRight() : L.code.getRight()) + 5.0f, h.getCentreY() - 7.0f, cpuW, 14.0f);
            g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRoundedRectangle (pill, 3.0f);
            const float hue = 0.33f - 0.33f * std::min (1.0f, cpuFrac * 4.0f);
            if (cpuFrac > 0.0f)
            {
                g.setColour (juce::Colour::fromHSV (hue, 0.9f, 0.9f, 0.55f));
                g.fillRoundedRectangle (pill.withWidth (juce::jmax (3.0f, pill.getWidth() * juce::jmin (1.0f, cpuFrac * 4.0f))), 3.0f);
            }
            g.setColour (juce::Colours::white.withAlpha (0.92f)); g.setFont (uiFont (8.5f, true));
            g.drawText (cpuText, pill, juce::Justification::centred, false);
            g.setColour (juce::Colours::black.withAlpha (0.85f)); g.setFont (uiFont (12.5f, true));
        }
    }
    // close (X) button - one click deletes the module
    {
        const bool hotX = hover.node == n.id && hover.what == Hit::Close;
        auto xr = L.close;
        if (hotX) { g.setColour (col::error); g.fillEllipse (xr); }
        else if (hover.node == n.id || sel) { g.setColour (juce::Colours::black.withAlpha (0.28f)); g.fillEllipse (xr); }
        const float k = 4.0f;
        juce::Path xp;
        xp.startNewSubPath (xr.getCentreX() - k, xr.getCentreY() - k); xp.lineTo (xr.getCentreX() + k, xr.getCentreY() + k);
        xp.startNewSubPath (xr.getCentreX() + k, xr.getCentreY() - k); xp.lineTo (xr.getCentreX() - k, xr.getCentreY() + k);
        g.setColour (hotX ? juce::Colours::white : juce::Colours::black.withAlpha ((hover.node == n.id || sel ? 0.85f : 0.45f) * alpha));
        g.strokePath (xp, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        h.removeFromRight (22.0f);
    }
    // code icon: open the code editor (Code nodes) or fork / view the C++ (built-in modules)
    if (! L.code.isEmpty())
    {
        const bool hotC = hover.node == n.id && hover.what == Hit::Code;
        auto cr = L.code;
        g.setColour (juce::Colours::black.withAlpha (hotC ? 0.6f : 0.28f)); g.fillRoundedRectangle (cr, 3.0f);
        g.setColour ((hotC ? juce::Colours::white : juce::Colours::white.withAlpha (0.85f)).withMultipliedAlpha (alpha));
        g.setFont (monoFont (9.5f));
        g.drawText ("</>", cr, juce::Justification::centred);
    }
    // power (bypass) button
    const bool byp = n.node != nullptr && n.node->bypassed.load();
    if (! L.power.isEmpty())
    {
        h.removeFromRight (18.0f);
        const bool hotP = hover.node == n.id && hover.what == Hit::Power;
        auto pr = L.power;
        g.setColour (byp ? juce::Colour (0xffe0533d).withAlpha (hotP ? 1.0f : 0.85f) : juce::Colours::black.withAlpha (hotP ? 0.6f : 0.28f));
        g.fillRoundedRectangle (pr, 3.0f);
        const auto c0 = pr.getCentre().translated (0.0f, 0.5f);
        const float rad = 4.2f;
        juce::Path pw;
        pw.addCentredArc (c0.x, c0.y, rad, rad, 0.0f, 0.75f, juce::MathConstants<float>::twoPi - 0.75f, true);
        pw.startNewSubPath (c0.x, c0.y - rad - 1.2f); pw.lineTo (c0.x, c0.y - 0.6f);
        g.setColour ((byp ? juce::Colours::white : (hotP ? juce::Colours::white : juce::Colour (0xff9df29d))).withMultipliedAlpha (alpha));
        g.strokePath (pw, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    // module presets button (list icon): save / load this module's settings
    if (! L.browse.isEmpty())
    {
        h.removeFromRight (18.0f);
        const bool hotB = hover.node == n.id && hover.what == Hit::Browse;
        auto br = L.browse;
        g.setColour (juce::Colours::black.withAlpha (hotB ? 0.6f : 0.28f)); g.fillRoundedRectangle (br, 3.0f);
        g.setColour ((hotB ? juce::Colours::white : juce::Colours::white.withAlpha (0.85f)).withMultipliedAlpha (alpha));
        for (int k = 0; k < 3; ++k)
        {
            const float yy = br.getY() + 3.5f + 3.5f * (float) k;
            g.fillRect (br.getX() + 3.0f, yy, 1.6f, 1.6f);
            g.fillRect (br.getX() + 5.6f, yy, br.getWidth() - 8.6f, 1.6f);
        }
    }
    if (! L.dice.isEmpty())
    {
        h.removeFromRight (18.0f);
        const bool hotD = hover.node == n.id && hover.what == Hit::Dice;
        auto dr = L.dice;
        g.setColour (juce::Colours::black.withAlpha (hotD ? 0.6f : 0.28f)); g.fillRoundedRectangle (dr, 3.0f);
        g.setColour ((hotD ? juce::Colours::white : juce::Colours::white.withAlpha (0.85f)).withMultipliedAlpha (alpha));
        const auto c0 = dr.getCentre();
        for (auto d : { juce::Point<float> (-3.2f, -3.0f), juce::Point<float> (3.2f, 3.0f), juce::Point<float> (0.0f, 0.0f), juce::Point<float> (3.2f, -3.0f), juce::Point<float> (-3.2f, 3.0f) })
            g.fillEllipse (c0.x + d.x - 1.1f, c0.y + d.y - 1.1f, 2.2f, 2.2f);
    }
    // domain badge
    auto badge = h.removeFromRight (38.0f).reduced (3.0f, 4.0f);
    g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRoundedRectangle (badge, 3.0f);
    g.setColour (juce::Colours::white.withAlpha (0.9f * alpha)); g.setFont (uiFont (9.0f, true));
    const bool isGroup = sp.id == "group", isPort = sp.id == "group_in" || sp.id == "group_out";
    int osIdx = 0;
    if (isGroup && n.node && n.node->numParams() > 0) osIdx = juce::jlimit (0, 5, (int) std::lround (n.node->p (0)));
    if (osIdx > 0)
    {
        g.setColour (juce::Colour (0xff7bdcff).withAlpha (alpha));
        g.drawText ("OS " + juce::String (1 << osIdx) + "x", badge, juce::Justification::centred);
    }
    else if (byp)
    {
        g.setColour (juce::Colour (0xffff8a75).withAlpha (alpha));
        g.drawText ("OFF", badge, juce::Justification::centred);
    }
    else
        g.drawText (isGroup ? "MACRO" : isPort ? "PORT" : dom == sg::Domain::Voice ? "POLY" : (dom == sg::Domain::Pre ? "PRE" : "MONO"), badge, juce::Justification::centred);

    // expand / simplify toggle: "+N" hidden controls, or "-" when expanded
    if (! L.expand.isEmpty())
    {
        const bool hotE = hover.node == n.id && hover.what == Hit::Expand;
        g.setColour (juce::Colours::black.withAlpha (hotE ? 0.55f : 0.3f)); g.fillRoundedRectangle (L.expand, 3.0f);
        g.setColour (juce::Colours::white.withAlpha (0.9f * alpha)); g.setFont (uiFont (9.0f, true));
        g.drawText (n.expanded ? juce::String ("MF -") : juce::String ("MF ") + juce::String (L.hiddenControls), L.expand, juce::Justification::centred);   // v69: "MF" = more functions
    }

    // ports
    g.setFont (uiFont (10.5f));
    for (int i = 0; i < (int) sp.ins.size(); ++i)
    {
        if (i < (int) L.inVisible.size() && ! L.inVisible[(size_t) i]) continue;
        const auto pnt = L.inPos[(size_t) i];
        const auto& ps = sp.ins[(size_t) i];
        const int numCables = (int) std::count_if (proc.patch.cables.begin(), proc.patch.cables.end(), [&] (const sg::Cable& c) { return c.dstNode == n.id && c.dstPort == i; });
        const bool connected = numCables > 0;
        if (numCables > 1)
        {
            // several cables into one input are summed
            auto br = juce::Rectangle<float> (pnt.x - 30.0f, pnt.y - 7.0f, 21.0f, 14.0f);
            g.setColour (col::accent2.withAlpha (0.9f * alpha)); g.fillRoundedRectangle (br, 4.0f);
            g.setColour (juce::Colours::black); g.setFont (uiFont (9.5f, true));
            g.drawText (juce::String::charToString ((juce::juce_wchar) 0x03A3) + juce::String (numCables), br, juce::Justification::centred);
            g.setFont (uiFont (10.5f));
        }
        const bool hot = hover.node == n.id && hover.what == Hit::Input && hover.index == i;
        const float r = hot ? 5.5f : 4.5f;
        g.setColour (signalColour (ps.type).withAlpha (alpha));
        if (connected) g.fillEllipse (pnt.x - r, pnt.y - r, r * 2, r * 2);
        else g.drawEllipse (pnt.x - r, pnt.y - r, r * 2, r * 2, 1.4f);
        if (probeNode == n.id && probePort == -1 - i) { g.setColour (col::select); g.drawEllipse (pnt.x - 8, pnt.y - 8, 16, 16, 1.2f); }
        // Modulation amount ring on connected inputs (drag it; double-click = 100%)
        float labelX = pnt.x + kPortOffset + 9.0f;           // labels keep their place inside the module
        if (connected && i < (int) L.amt.size())
        {
            const float amt = n.node->inAmount (i);
            const auto ar = L.amt[(size_t) i];
            const bool hotA = (hover.node == n.id && hover.what == Hit::InAmount && hover.index == i) || (drag == Drag::Amount && amountNode == n.id && amountPort == i);
            const auto ctr = ar.getCentre();
            const float rad = ar.getWidth() * 0.5f;
            juce::Path bgA; bgA.addCentredArc (ctr.x, ctr.y, rad, rad, 0.0f, -2.4f, 2.4f, true);
            g.setColour (col::outline.brighter (0.2f).withAlpha (alpha)); g.strokePath (bgA, juce::PathStrokeType (2.0f));
            const float t = juce::jlimit (-1.0f, 1.0f, amt);
            juce::Path va; va.addCentredArc (ctr.x, ctr.y, rad, rad, 0.0f, std::min (0.0f, 2.4f * t), std::max (0.0f, 2.4f * t), true);
            g.setColour ((amt < 0 ? col::accent2 : signalColour (ps.type)).withAlpha (alpha * (hotA ? 1.0f : 0.9f)));
            g.strokePath (va, juce::PathStrokeType (hotA ? 2.6f : 2.0f));
            if (std::abs (amt) > 1.0f) { g.setColour (col::warn); g.fillEllipse (juce::Rectangle<float> (3.0f, 3.0f).withCentre (ctr)); }
            if (hotA)
            {
                g.setColour (juce::Colours::black.withAlpha (0.75f));
                auto tr = juce::Rectangle<float> (ar.getRight() + 2.0f, ar.getY() - 1.0f, 38.0f, 13.0f);
                g.fillRoundedRectangle (tr, 2.0f);
                g.setColour (col::text); g.setFont (uiFont (9.5f, true));
                g.drawText (juce::String (juce::roundToInt (amt * 100.0f)) + "%", tr, juce::Justification::centred);
                g.setFont (uiFont (10.5f));
            }
            labelX += 13.0f;
        }
        g.setColour (col::textDim.withAlpha (alpha));
        juce::String label (ps.name);
        if (! connected && ps.def == sg::DefSrc::NotePitch) label << " (note)";
        if (! connected && ps.def == sg::DefSrc::NoteGate)  label << " (gate)";
        g.drawText (label, juce::Rectangle<float> (labelX, pnt.y - 7.0f, L.bounds.getWidth() * 0.62f - (labelX - pnt.x - kPortOffset - 9.0f), 14.0f), juce::Justification::centredLeft, true);
    }
    for (int i = 0; i < (int) sp.outs.size(); ++i)
    {
        const auto pnt = L.outPos[(size_t) i];
        const auto& ps = sp.outs[(size_t) i];
        const bool hot = hover.node == n.id && hover.what == Hit::Output && hover.index == i;
        const float lvl = i < 8 ? juce::jlimit (0.0f, 1.0f, n.node->outLevel[i].load()) : 0.0f;
        const float r = hot ? 5.5f : 4.5f;
        g.setColour (signalColour (ps.type).withAlpha (alpha));
        g.fillEllipse (pnt.x - r, pnt.y - r, r * 2, r * 2);
        if (lvl > 0.001f) { g.setColour (signalColour (ps.type).withAlpha (0.25f * lvl)); g.fillEllipse (pnt.x - 9, pnt.y - 9, 18, 18); }
        if (probeNode == n.id && probePort == i) { g.setColour (col::select); g.drawEllipse (pnt.x - 8, pnt.y - 8, 16, 16, 1.2f); }
        g.setColour (col::text.withAlpha (alpha));
        g.drawText (ps.name, juce::Rectangle<float> (pnt.x - kPortOffset - L.bounds.getWidth() * 0.5f - 9.0f, pnt.y - 7.0f, L.bounds.getWidth() * 0.5f, 14.0f), juce::Justification::centredRight, true);
    }

    // choices
    for (size_t i = 0; i < L.choices.size(); ++i)
    {
        const auto r = L.choices[i];
        const auto& ps = sp.params[(size_t) L.choiceParam[i]];
        const bool hot = hover.node == n.id && hover.what == Hit::Choice && hover.index == (int) i;
        g.setColour ((hot ? col::panel2.brighter (0.15f) : col::panel2).withAlpha (alpha)); g.fillRoundedRectangle (r, 3.0f);
        g.setFont (uiFont (10.5f));
        g.setColour (col::textDim.withAlpha (alpha)); g.drawText (ps.name, r.reduced (5.0f, 0.0f), juce::Justification::centredLeft);
        g.setColour (col::text.withAlpha (alpha)); g.drawText (formatParam (ps, n.node->p (L.choiceParam[i])) + juce::String (" v"), r.reduced (5.0f, 0.0f), juce::Justification::centredRight);
    }

    if (! L.graph.isEmpty())
    {
        const auto& gd = graphs::graphFor (sp);
        const int hotH = (drag == Drag::Graph && graphNode == n.id) ? graphHandle
                       : (hover.node == n.id && hover.what == Hit::Graph) ? hover.index : -1;
        graphs::draw (g, L.graph, *n.node, gd, cc.withAlpha (alpha), hotH, zoom);
        if (hotH >= 0)
        {
            const auto txt = graphs::handleText (*n.node, gd, hotH);
            if (txt.isNotEmpty())
            {
                g.setFont (uiFont (9.5f));
                auto tr = L.graph.withHeight (13.0f).reduced (2.0f, 0.0f);
                g.setColour (juce::Colours::black.withAlpha (0.6f)); g.fillRoundedRectangle (tr, 2.0f);
                g.setColour (col::text); g.drawText (txt, tr, juce::Justification::centred, true);
            }
        }
    }
    // v36 semantic zoom: far out, details give way to a name that stays readable on screen
    const bool detail = zoom >= 0.5f;
    if (! L.display.isEmpty() && zoom >= 0.35f) drawDisplay (g, n, L.display);
    if (! detail && ! L.knobs.empty())
    {
        auto body = L.bounds.withTrimmedTop (L.header.getHeight()).reduced (6.0f);
        if (! L.display.isEmpty() && zoom >= 0.35f) body = body.withTop (L.display.getBottom() + 4.0f);
        if (body.getHeight() > 8.0f)
        {
            g.setColour (col::text.withAlpha (0.85f));
            g.setFont (uiFont (juce::jlimit (12.0f, 60.0f, 15.0f / juce::jmax (0.05f, zoom)), true));
            g.drawFittedText (moduleTitle (n), body.toNearestInt(), juce::Justification::centred, 2, 0.6f);
        }
    }

    for (size_t i = 0; i < (detail ? L.knobs.size() : (size_t) 0); ++i)
    {
        const int pi = L.knobParam[i];
        const bool hot = (hover.node == n.id && hover.what == Hit::Knob && hover.index == (int) i) || (drag == Drag::Knob && knobNode == n.id && knobParam == pi);
        drawKnob (g, L.knobs[i], sp.params[(size_t) pi], n.node->p (pi), hot);
        if (drag == Drag::Cable && cableFromOutput && n.id != cableFromNode
            && directParameterPort (n, pi) >= 0)
        {
            const bool over = L.knobs[i].contains (lastWorld);
            g.setColour (col::select.withAlpha (over ? 0.95f : 0.35f));
            g.drawRoundedRectangle (L.knobs[i].reduced (1.0f), 4.0f, over ? 1.8f : 0.8f);
        }

        // per-voice modulated values: one dot per playing voice on the knob's ring
        int port = -1;
        for (int q = 0; q < (int) sp.ins.size(); ++q) if (sp.ins[(size_t) q].param == pi && sp.ins[(size_t) q].mode == sg::InMode::Add) { port = q; break; }
        if (port >= 0 && port < n.node->numInputStates())
        {
            const int now = proc.engine.blockStamp.load (std::memory_order_relaxed);
            auto kr = L.knobs[i].withTrimmedBottom (16.0f).reduced (6.0f, 2.0f);
            const float d = std::min (kr.getWidth(), kr.getHeight());
            kr = kr.withSizeKeepingCentre (d, d);
            const auto c0 = kr.getCentre();
            const float rad = d * 0.5f + 3.5f;
            float lo = 2.0f, hi = -1.0f; int count = 0;
            const auto& ps = sp.params[(size_t) pi];
            for (int v = 0; v < sg::kMaxVoices; ++v)
            {
                if (now - n.node->voiceModStampOf (port, v) > 24) continue;
                const float nv = ps.toNorm (n.node->voiceModValue (port, v));
                lo = std::min (lo, nv); hi = std::max (hi, nv); ++count;
                const float ang = -2.35f + 4.7f * nv;
                g.setColour (signalColour (sp.ins[(size_t) port].type).brighter (0.3f));
                g.fillEllipse (juce::Rectangle<float> (3.6f, 3.6f).withCentre ({ c0.x + std::sin (ang) * rad, c0.y - std::cos (ang) * rad }));
            }
            if (count > 1 && hi > lo)
            {
                juce::Path range; range.addCentredArc (c0.x, c0.y, rad, rad, 0.0f, -2.35f + 4.7f * lo, -2.35f + 4.7f * hi, true);
                g.setColour (signalColour (sp.ins[(size_t) port].type).withAlpha (0.45f)); g.strokePath (range, juce::PathStrokeType (1.2f));
            }
        }
        // macro mapping badge
        for (auto& mm : proc.patch.macroMaps)
            if (mm.node == n.id && mm.param == pi)
            {
                auto br = juce::Rectangle<float> (L.knobs[i].getRight() - 15.0f, L.knobs[i].getY(), 15.0f, 10.0f);
                g.setColour (col::accent.withAlpha (0.85f)); g.fillRoundedRectangle (br, 2.0f);
                g.setColour (juce::Colours::black); g.setFont (uiFont (8.0f, true));
                g.drawText ("M" + juce::String (mm.macro + 1), br, juce::Justification::centred);
                break;
            }
    }

    // Macros get a stacked-card look
    if (sp.id == "group")
    {
        g.setColour (cc.withAlpha (0.5f * alpha));
        g.drawRoundedRectangle (b.expanded (3.0f), 8.0f, 1.0f);
        g.drawRoundedRectangle (b.expanded (6.0f).withTrimmedTop (3.0f).withTrimmedLeft (3.0f), 9.0f, 0.8f);
    }
    // outline
    if (sel) { g.setColour (col::select); g.drawRoundedRectangle (b.expanded (1.0f), 9.0f, 1.6f); }
    else if (! live)
    {
        // v59: no dashed border any more - only the quiet note under the module
        g.setColour (col::textDim);
        // under the module, not over the last knob's name
        g.setFont (uiFont (9.5f)); g.drawText ("not connected - pruned", juce::Rectangle<float> (b.getX(), b.getBottom() + 2.0f, b.getWidth(), 12.0f).reduced (6.0f, 0.0f), juce::Justification::centredRight);
    }
    else { g.setColour (col::outline); g.drawRoundedRectangle (b, 6.0f, 1.0f); }
    // v64 Smart Module Resize: a quiet three-line grip, only while the module is hovered or selected
    if (! L.resize.isEmpty() && (sel || hover.node == n.id || (drag == Drag::Resize && resizeNode == n.id)))
    {
        const bool hot = (hover.what == Hit::Resize && hover.node == n.id) || (drag == Drag::Resize && resizeNode == n.id);
        g.setColour ((hot ? col::accent : col::textDim).withAlpha (hot ? 0.95f : 0.55f));
        const float rx = L.resize.getRight() - 3.0f, ry = L.resize.getBottom() - 3.0f;
        for (int k = 1; k <= 3; ++k)
            g.drawLine (rx - 3.0f * (float) k, ry, rx, ry - 3.0f * (float) k, hot ? 1.3f : 1.0f);
    }
}

void GridCanvas::paint (juce::Graphics& g)
{
    graphs::setBlockStamp (proc.engine.blockStamp.load (std::memory_order_relaxed));
    animatedViews = false;
    drawGrid (g);
    const juce::ScopedLock sl (proc.patchLock);
    auto& patch = proc.patch;
    layoutCache.clear();
    for (auto& n : patch.nodes) if (n.node && n.parent == level) layoutCache[n.id] = layoutFor (n);

    {
    juce::Graphics::ScopedSaveState ss (g);
    g.addTransform (juce::AffineTransform::scale (zoom).translated (offset));

    // v26: only what lies in the area being repainted (world coordinates after the transform)
    const auto clipW = g.getClipBounds().toFloat().expanded (24.0f);
    // cables
    for (int ci = 0; ci < (int) patch.cables.size(); ++ci)
    {
        const auto& c = patch.cables[(size_t) ci];
        auto si = layoutCache.find (c.srcNode), di = layoutCache.find (c.dstNode);
        if (si == layoutCache.end() || di == layoutCache.end()) continue;
        const auto* sn = patch.find (c.srcNode);
        if (c.srcPort >= (int) si->second.outPos.size() || c.dstPort >= (int) di->second.inPos.size()) continue;
        const auto a = si->second.outPos[(size_t) c.srcPort], b = di->second.inPos[(size_t) c.dstPort];
        if (! cablePath (a, b).getBounds().expanded (6.0f).intersects (clipW)) continue;
        const auto type = sn->node->spec.outs[(size_t) c.srcPort].type;
        const float lvl = c.srcPort < 8 ? juce::jlimit (0.0f, 1.0f, sn->node->outLevel[c.srcPort].load()) : 0.0f;
        const bool fb = feedbackSet.count ({ c.dstNode * 4096 + c.dstPort, c.srcNode * 4096 + c.srcPort }) > 0;
        const bool hot = hover.what == Hit::Cable && hover.cable == ci;
        auto path = cablePath (a, b);
        auto colr = signalColour (type);
        const juce::PathStrokeType::JointStyle js = juce::PathStrokeType::curved;
        const juce::PathStrokeType::EndCapStyle ec = juce::PathStrokeType::rounded;
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.strokePath (path, juce::PathStrokeType (4.5f, js, ec), juce::AffineTransform::translation (0.0f, 1.5f));
        if (! fb && (hot || lvl > 0.02f))
        {
            g.setColour (colr.withAlpha (hot ? 0.28f : 0.18f * std::sqrt (lvl)));
            g.strokePath (path, juce::PathStrokeType (hot ? 9.0f : 6.0f + 3.0f * lvl, js, ec));
        }
        if (fb)
        {
            juce::Path dashed; const float dl[] = { 7.0f, 5.0f };
            juce::PathStrokeType (2.2f).createDashedStroke (dashed, path, dl, 2);
            g.setColour (col::accent2); g.fillPath (dashed);
        }
        else
        {
            g.setColour (colr.withAlpha (hot ? 1.0f : 0.55f + 0.45f * std::sqrt (lvl)));
            g.strokePath (path, juce::PathStrokeType (hot ? 3.0f : 1.9f + 1.1f * lvl, js, ec));
        }
    }
    // cable being dragged
    if (drag == Drag::Cable)
    {
        auto li = layoutCache.find (cableFromNode);
        if (li != layoutCache.end())
        {
            const auto from = cableFromOutput ? li->second.outPos[(size_t) cableFromPort] : li->second.inPos[(size_t) cableFromPort];
            auto path = cableFromOutput ? cablePath (from, lastWorld) : cablePath (lastWorld, from);
            g.setColour (col::select.withAlpha (0.22f));
            g.strokePath (path, juce::PathStrokeType (8.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (col::select.withAlpha (0.95f));
            g.strokePath (path, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        }
    }

    for (auto& n : patch.nodes)
    {
        if (! n.node || n.parent != level) continue;
        const auto& L = layoutCache[n.id];
        if (! L.bounds.expanded (16.0f, 24.0f).intersects (clipW)) continue;
        const bool wasAnimated = animatedViews;
        animatedViews = false;
        drawNode (g, n, L);
        if (animatedViews) animatedIds.insert (n.id); else animatedIds.erase (n.id);
        animatedViews = animatedViews || wasAnimated;
    }
    if (drag == Drag::Cable)
        {
            // where the cable will go if released here
            const auto t = dropTarget (lastWorld);
            auto lt = layoutCache.find (t.first);
            if (t.second >= 0 && lt != layoutCache.end())
            {
                const auto* tn = proc.patch.find (t.first);
                juce::Point<float> at;
                juce::String nm;
                if (cableFromOutput && t.second < (int) lt->second.inPos.size())
                {
                    at = lt->second.inVisible.empty() || lt->second.inVisible[(size_t) t.second] ? lt->second.inPos[(size_t) t.second] : lastWorld;   // hidden input: show it at the mouse
                    if (tn) nm = tn->node->spec.ins[(size_t) t.second].name;
                }
                else if (! cableFromOutput && t.second < (int) lt->second.outPos.size())
                {
                    at = lt->second.outPos[(size_t) t.second];
                    if (tn) nm = tn->node->spec.outs[(size_t) t.second].name;
                }
                g.setColour (col::select); g.drawEllipse (juce::Rectangle<float> (16.0f, 16.0f).withCentre (at), 2.0f);
                g.setFont (uiFont (11.0f, true));
                auto lab = juce::Rectangle<float> (at.x + (cableFromOutput ? -110.0f : 12.0f), at.y - 20.0f, 98.0f, 15.0f);
                g.setColour (juce::Colours::black.withAlpha (0.7f)); g.fillRoundedRectangle (lab, 3.0f);
                g.setColour (col::select); g.drawText (nm, lab, juce::Justification::centred);
            }
        }

    if (drag == Drag::Rubber)
    {
        const juce::Colour winBlue (0xff3399ff);
        g.setColour (winBlue.withAlpha (0.16f)); g.fillRect (rubber);
        g.setColour (winBlue.withAlpha (0.95f)); g.drawRect (rubber, 1.0f / zoom);
    }
    }
    if (showMinimap) drawMinimap (g);
    else if (! miniRect.isEmpty()) { miniRect = {}; miniImg = {}; miniImgVersion = -1; }     // hidden: no hit area, no cached render
    drawBreadcrumbs (g);
    drawHoverScope (g);
}

//------------------------------------------------------------------------------
// Minimap: all modules + the visible area; click / drag to navigate
void GridCanvas::drawMinimap (juce::Graphics& g)
{
    auto& patch = proc.patch;
    miniRect = {};
    // Keep the map present even when the compiler/debug pane leaves a short
    // canvas. Only hide it when there is genuinely no room for a useful map.
    if (getWidth() < 210 || getHeight() < 120) return;
    juce::Rectangle<float> wb;
    for (auto& [id, L] : layoutCache) wb = wb.isEmpty() ? L.bounds : wb.getUnion (L.bounds);
    const auto view = juce::Rectangle<float> (toWorld ({ 0, 0 }), toWorld ({ (float) getWidth(), (float) getHeight() }));
    // Keep the navigation map available on a new/cleared patch as well. The fixed
    // empty-world frame gives the viewport indicator a stable place to move in.
    if (wb.isEmpty()) wb = { -600.0f, -350.0f, 1200.0f, 700.0f };
    // the map covers the modules only (a margin around them). It used to grow with the visible area, so dragging the
    // view up / down stretched the map, flipped its scale back and forth (flicker) and rebuilt the thumbnail every frame.
    // While the map itself is being dragged, its mapping is frozen so the drag cannot feed back into it.
    wb = wb.expanded (60.0f);
    if (drag == Drag::Minimap && ! miniWorld.isEmpty()) wb = miniWorld;
    const float availW = juce::jmax (1.0f, (float) getWidth() - 28.0f);
    const float availH = juce::jmax (1.0f, (float) getHeight() - 28.0f);
    const float mw = juce::jmin (availW, juce::jlimit (180.0f, 340.0f, (float) getWidth() * 0.22f));
    const float mh = juce::jmin (availH, juce::jlimit (90.0f, 220.0f, mw * wb.getHeight() / juce::jmax (1.0f, wb.getWidth())));
    miniRect = { (float) getWidth() - mw - 14.0f, (float) getHeight() - mh - 14.0f, mw, mh };
    const float sc = juce::jmin ((mw - 10.0f) / wb.getWidth(), (mh - 10.0f) / wb.getHeight());
    const float ox = miniRect.getCentreX() - wb.getCentreX() * sc, oy = miniRect.getCentreY() - wb.getCentreY() * sc;
    miniWorld = wb;
    auto map = [&] (juce::Rectangle<float> r) { return juce::Rectangle<float> (ox + r.getX() * sc, oy + r.getY() * sc, r.getWidth() * sc, r.getHeight() * sc); };
    g.setColour (col::bg.withAlpha (0.92f)); g.fillRoundedRectangle (miniRect, 6.0f);
    // the real modules, drawn small: rendered into an image a few times a second (more often while dragging)
    const auto now = juce::Time::getMillisecondCounter();
    const bool stale = miniImg.isNull() || miniImgWorld != wb || miniImgVersion != proc.patchVersion
                       || (int) miniImg.getWidth() != (int) (mw * 2.0f) || (int) miniImg.getHeight() != (int) (mh * 2.0f)
                       || now - miniImgTime > (juce::uint32) (drag == Drag::Move ? 60 : 400);
    if (stale)
    {
        miniImg = juce::Image (juce::Image::ARGB, (int) (mw * 2.0f), (int) (mh * 2.0f), true);
        juce::Graphics ig (miniImg);
        ig.addTransform (juce::AffineTransform::scale (2.0f));
        ig.addTransform (juce::AffineTransform::scale (sc).translated (ox - miniRect.getX(), oy - miniRect.getY()));
        for (auto& c : patch.cables)
        {
            auto si = layoutCache.find (c.srcNode), di = layoutCache.find (c.dstNode);
            if (si == layoutCache.end() || di == layoutCache.end()) continue;
            if (c.srcPort >= (int) si->second.outPos.size() || c.dstPort >= (int) di->second.inPos.size()) continue;
            const auto* sn = patch.find (c.srcNode);
            ig.setColour (signalColour (sn->node->spec.outs[(size_t) c.srcPort].type).withAlpha (0.8f));
            ig.strokePath (cablePath (si->second.outPos[(size_t) c.srcPort], di->second.inPos[(size_t) c.dstPort]), juce::PathStrokeType (1.4f / sc));
        }
        for (auto& n : patch.nodes)
        {
            auto it = layoutCache.find (n.id);
            if (it == layoutCache.end() || ! n.node) continue;
            drawNode (ig, n, it->second);
        }
        miniImgWorld = wb; miniImgTime = now; miniImgVersion = proc.patchVersion;
        ++minimapRenders;
    }
    g.drawImage (miniImg, miniRect, juce::RectanglePlacement::stretchToFit);
    if (patch.nodes.empty())
    {
        g.setColour (col::textDim);
        g.setFont (uiFont (11.0f));
        g.drawText ("EMPTY GRID", miniRect.reduced (8.0f), juce::Justification::centred);
    }
    g.setColour (col::outline); g.drawRoundedRectangle (miniRect, 6.0f, 1.0f);
    juce::Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (miniRect.toNearestInt());
    // selection outline and the visible area
    for (int id : selected)
        if (auto it = layoutCache.find (id); it != layoutCache.end())
        { g.setColour (col::select); g.drawRoundedRectangle (map (it->second.bounds).expanded (1.5f), 2.0f, 1.2f); }
    auto v = map (view);
    const auto inner = miniRect.reduced (2.0f);
    const auto vc = v.getIntersection (inner);
    if (! vc.isEmpty())
    {
        g.setColour (col::select.withAlpha (0.10f)); g.fillRect (vc);
        g.setColour (col::select.withAlpha (0.9f)); g.drawRect (vc, 1.2f);
    }
    else
    {
        // the view is away from the modules: a marker on the map edge points to it
        const auto c = v.getCentre();
        const juce::Point<float> e { juce::jlimit (inner.getX() + 4.0f, inner.getRight() - 4.0f, c.x), juce::jlimit (inner.getY() + 4.0f, inner.getBottom() - 4.0f, c.y) };
        g.setColour (col::select); g.fillEllipse (e.x - 4.0f, e.y - 4.0f, 8.0f, 8.0f);
    }
}

void GridCanvas::minimapJump (juce::Point<float> sp)
{
    if (miniRect.isEmpty() || miniWorld.isEmpty()) return;
    const float sc = juce::jmin ((miniRect.getWidth() - 10.0f) / miniWorld.getWidth(), (miniRect.getHeight() - 10.0f) / miniWorld.getHeight());
    const float ox = miniRect.getCentreX() - miniWorld.getCentreX() * sc, oy = miniRect.getCentreY() - miniWorld.getCentreY() * sc;
    // keep the view on the map: fast drags past the edge no longer throw the view far away
    const juce::Point<float> world (juce::jlimit (miniWorld.getX(), miniWorld.getRight(), (sp.x - ox) / sc),
                                    juce::jlimit (miniWorld.getY(), miniWorld.getBottom(), (sp.y - oy) / sc));
    offset = juce::Point<float> ((float) getWidth() * 0.5f, (float) getHeight() * 0.5f) - world * zoom;
    repaint();
}

//------------------------------------------------------------------------------
// how well a signal type fits a port type (higher = better, 0 = not at all)
static int typeFit (sg::SigType from, sg::SigType to)
{
    using T = sg::SigType;
    if (from == to) return 10;
    auto isCtl = [] (T t) { return t == T::Mod || t == T::Pitch || t == T::Phase; };
    if (isCtl (from) && isCtl (to)) return 10;          // any control signal fits any control input
    if (from == T::Audio && to == T::Mod) return 2;
    if (from == T::Mod && to == T::Audio) return 2;
    if (from == T::Gate && to == T::Mod) return 3;
    return 1;
}

int GridCanvas::smartInput (const sg::PatchNode& n, sg::SigType from) const
{
    const auto& sp = n.node->spec;
    int best = -1, bestScore = 0;
    for (int i = 0; i < (int) sp.ins.size(); ++i)
    {
        const auto& ps = sp.ins[(size_t) i];
        if (ps.autoMod) continue;                             // knob mod inputs: drop on the knob itself
        int score = typeFit (from, ps.type) * 10;
        const bool used = std::any_of (proc.patch.cables.begin(), proc.patch.cables.end(), [&] (const sg::Cable& c) { return c.dstNode == n.id && c.dstPort == i; });
        if (! used) score += 6;
        if (ps.param < 0) score += 3;                         // a main input before a knob's modulation input
        score -= i;                                           // ... and the first one that fits
        if (ps.def == sg::DefSrc::NotePitch || ps.def == sg::DefSrc::NoteGate) score -= from == ps.type ? 0 : 20;   // keep note pitch / gate unless it's the same kind
        if (score > bestScore) { bestScore = score; best = i; }
    }
    return bestScore >= 40 ? best : -1;
}

int GridCanvas::smartOutput (const sg::PatchNode& n, sg::SigType to) const
{
    const auto& sp = n.node->spec;
    int best = -1, bestScore = 0;
    for (int i = 0; i < (int) sp.outs.size(); ++i)
    {
        const int score = typeFit (sp.outs[(size_t) i].type, to) * 10 - i;
        if (score > bestScore) { bestScore = score; best = i; }
    }
    return bestScore >= 30 ? best : -1;
}

// Direct parameter patching uses the existing linked input, never a new DSP route.
static int directParameterPort (const sg::PatchNode& n, int param)
{
    if (! n.node || param < 0 || param >= (int) n.node->spec.params.size() || n.isLocked (param)) return -1;
    const auto& ins = n.node->spec.ins;
    for (int i = 0; i < (int) ins.size(); ++i)
        if (ins[(size_t) i].param == param) return i;
    return -1;
}

std::pair<int, int> GridCanvas::dropTarget (juce::Point<float> w)
{
    if (drag != Drag::Cable) return { -1, -1 };
    const auto h = hitTest (w);
    if (h.node < 0 || h.node == cableFromNode) return { -1, -1 };
    const auto* tn = proc.patch.find (h.node);
    const auto* fn = proc.patch.find (cableFromNode);
    if (tn == nullptr || fn == nullptr || ! tn->node || ! fn->node) return { -1, -1 };
    if (cableFromOutput)
    {
        if (h.what == Hit::Input) return { h.node, h.index };
        // on a graph: modulate what it edits (filter cutoff, envelope segment under the mouse ...)
        const auto Lg = layoutFor (*tn);
        if (h.what == Hit::Graph || (! Lg.graph.isEmpty() && Lg.graph.contains (w)))
        {
            const auto& L = Lg;
            const auto& gd = graphs::graphFor (tn->node->spec);
            int prm = gd.px >= 0 ? gd.px : gd.py;
            if (gd.kind == graphs::Kind::ADSR || gd.kind == graphs::Kind::AD) prm = graphs::envelopeParamAt (L.graph, *tn->node, gd, w.x);
            for (int i = 0; i < (int) tn->node->spec.ins.size(); ++i)
                if (prm >= 0 && tn->node->spec.ins[(size_t) i].param == prm) return { h.node, i };
            return { h.node, smartInput (*tn, fn->node->spec.outs[(size_t) cableFromPort].type) };
        }
        // on a knob: modulate that knob (its modulation input)
        if (h.what == Hit::Knob)
        {
            const auto L = layoutFor (*tn);
            if (h.index >= 0 && h.index < (int) L.knobParam.size())
                return { h.node, directParameterPort (*tn, L.knobParam[(size_t) h.index]) };
            return { -1, -1 };
        }
        if (cableFromPort >= (int) fn->node->spec.outs.size()) return { -1, -1 };
        return { h.node, smartInput (*tn, fn->node->spec.outs[(size_t) cableFromPort].type) };
    }
    if (h.what == Hit::Output) return { h.node, h.index };
    if (cableFromPort >= (int) fn->node->spec.ins.size()) return { -1, -1 };
    return { h.node, smartOutput (*tn, fn->node->spec.ins[(size_t) cableFromPort].type) };
}

GridCanvas::HitInfo GridCanvas::hitTest (juce::Point<float> w)
{
    HitInfo h;
    const juce::ScopedLock sl (proc.patchLock);
    // topmost first
    for (auto it = proc.patch.nodes.rbegin(); it != proc.patch.nodes.rend(); ++it)
    {
        auto& n = *it;
        if (! n.node || n.parent != level) continue;
        const auto L = layoutFor (n);
        for (int i = 0; i < (int) L.outPos.size(); ++i) if (L.outPos[(size_t) i].getDistanceFrom (w) < 9.0f) return { Hit::Output, n.id, i, -1 };
        for (int i = 0; i < (int) L.inPos.size(); ++i)
            if ((i >= (int) L.inVisible.size() || L.inVisible[(size_t) i]) && L.inPos[(size_t) i].getDistanceFrom (w) < 9.0f) return { Hit::Input, n.id, i, -1 };
        if (! L.bounds.contains (w)) continue;
        // v64: the resize handle answers only where it is visible (module hovered or selected)
        if (! L.resize.isEmpty() && L.resize.expanded (2.0f).contains (w) && (hover.node == n.id || selected.count (n.id) > 0))
            return { Hit::Resize, n.id, 0, -1 };
        if (L.close.expanded (2.0f).contains (w)) return { Hit::Close, n.id, 0, -1 };
        if (! L.expand.isEmpty() && L.expand.expanded (2.0f).contains (w)) return { Hit::Expand, n.id, 0, -1 };
        if (! L.code.isEmpty() && L.code.expanded (1.0f).contains (w)) return { Hit::Code, n.id, 0, -1 };
        if (! L.power.isEmpty() && L.power.expanded (1.0f).contains (w)) return { Hit::Power, n.id, 0, -1 };
        if (! L.browse.isEmpty() && L.browse.expanded (1.0f).contains (w)) return { Hit::Browse, n.id, 0, -1 };
        if (! L.dice.isEmpty() && L.dice.expanded (1.0f).contains (w)) return { Hit::Dice, n.id, 0, -1 };
        if (! L.engPrev.isEmpty() && L.engPrev.contains (w)) return { Hit::EngPrev, n.id, 0, -1 };
        if (! L.engNext.isEmpty() && L.engNext.contains (w)) return { Hit::EngNext, n.id, 0, -1 };
        for (int i = 0; i < (int) L.amt.size(); ++i)
            if (L.amt[(size_t) i].expanded (2.0f).contains (w)
                && std::any_of (proc.patch.cables.begin(), proc.patch.cables.end(), [&] (const sg::Cable& c) { return c.dstNode == n.id && c.dstPort == i; }))
                return { Hit::InAmount, n.id, i, -1 };
        if (L.graph.contains (w))
        {
            const int hh = graphs::hitHandle (L.graph, *n.node, graphs::graphFor (n.node->spec), w);
            return { hh >= 0 ? Hit::Graph : Hit::Node, n.id, hh, -1 };
        }
        if (zoom >= 0.5f) for (int i = 0; i < (int) L.knobs.size(); ++i) if (L.knobs[(size_t) i].contains (w)) return { Hit::Knob, n.id, i, -1 };   // v36: hidden when zoomed far out
        for (int i = 0; i < (int) L.choices.size(); ++i) if (L.choices[(size_t) i].contains (w)) return { Hit::Choice, n.id, i, -1 };
        if (L.display.contains (w)) return { Hit::Display, n.id, 0, -1 };
        if (L.header.contains (w)) return { Hit::Header, n.id, 0, -1 };
        return { Hit::Node, n.id, 0, -1 };
    }
    const int c = hitCable (w);
    if (c >= 0) { h.what = Hit::Cable; h.cable = c; }
    return h;
}

int GridCanvas::hitCable (juce::Point<float> w)
{
    auto& patch = proc.patch;
    for (int ci = (int) patch.cables.size() - 1; ci >= 0; --ci)
    {
        const auto& c = patch.cables[(size_t) ci];
        auto* sn = patch.find (c.srcNode); auto* dn = patch.find (c.dstNode);
        if (! sn || ! dn || sn->parent != level || dn->parent != level) continue;
        const auto ls = layoutFor (*sn), ld = layoutFor (*dn);
        if (c.srcPort >= (int) ls.outPos.size() || c.dstPort >= (int) ld.inPos.size()) continue;
        auto path = cablePath (ls.outPos[(size_t) c.srcPort], ld.inPos[(size_t) c.dstPort]);
        juce::Point<float> nearest;
        path.getNearestPoint (w, nearest);
        if (nearest.getDistanceFrom (w) < 5.0f / std::max (zoom, 0.3f)) return ci;
    }
    return -1;
}

//------------------------------------------------------------------------------
int GridCanvas::addModule (const std::string& type, juce::Point<float> world, bool undoable)
{
    auto* t = sg::Registry::get().find (type);
    if (t == nullptr) return -1;
    if (undoable) proc.pushUndo ("add");
    int id = -1;
    if (type == "oversample")
    {
        // an oversampled Macro: In -> Out wired inside, 4x
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto& p = proc.patch;
            auto* g = p.add ("group", std::round (world.x / 12.0f) * 12.0f, std::round (world.y / 12.0f) * 12.0f);
            if (g == nullptr) return -1;
            id = g->id; g->parent = level; g->label = "Oversample";
            if (g->node && g->node->numParams() > 0) g->node->setParam (0, 2.0f);
            auto* pi = p.add ("group_in", 120.0f, 240.0f);  const int inId = pi ? pi->id : -1;
            if (pi) { pi->parent = id; pi->label = "In"; }
            auto* po = p.add ("group_out", 600.0f, 240.0f); const int outId = po ? po->id : -1;
            if (po) { po->parent = id; po->label = "Out"; }
            p.refreshGroup (id);
            if (inId >= 0 && outId >= 0) p.connect (inId, 0, outId, 0);
            p.refreshGroup (id);
        }
        select (id);
        edited (true);
        return id;
    }
    if (type == "spectral_macro")
    {
        // v18: a Macro with FFT on, pre-wired In -> FFT Bins In -> FFT Bins Out -> Out (identity until you patch inside)
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* g = proc.patch.addSpectralMacro (std::round (world.x / 12.0f) * 12.0f, std::round (world.y / 12.0f) * 12.0f, level);
            if (g == nullptr) return -1;
            id = g->id;
        }
        if (onStatus) onStatus ("Spectral Macro: double-click to go inside - patch between FFT Bins In and FFT Bins Out (one sample = one bin)");
        select (id);
        edited (true);
        return id;
    }
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (t->spec.isAudioOut)
            for (auto& n : proc.patch.nodes) if (n.node && n.node->spec.isAudioOut) { select (n.id); return n.id; }
        auto* n = proc.patch.add (type, std::round (world.x / 12.0f) * 12.0f, std::round (world.y / 12.0f) * 12.0f);
        if (n) { id = n->id; n->parent = level; }
        if (n && level >= 0 && (type == "group_in" || type == "group_out")) proc.patch.refreshGroup (level);
    }
    select (id);
    edited (true);
    return id;
}

void GridCanvas::connectNew (int newNode, int fromNode, int fromPort, bool fromOutput)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* nn = proc.patch.find (newNode);
    auto* fn = proc.patch.find (fromNode);
    if (! nn || ! fn) return;
    if (fromOutput)
    {
        const auto t = fn->node->spec.outs[(size_t) fromPort].type;
        int best = sg::compat::bestPort (nn->node->spec, t, true);      // v37: same rules as the browser's filter
        if (best < 0 && ! nn->node->spec.ins.empty()) best = 0;
        if (best >= 0) proc.patch.connect (fromNode, fromPort, newNode, best);
    }
    else
    {
        const auto t = fn->node->spec.ins[(size_t) fromPort].type;
        int best = sg::compat::bestPort (nn->node->spec, t, false);
        if (best < 0 && ! nn->node->spec.outs.empty()) best = 0;
        if (best >= 0) { proc.patch.disconnectInput (fromNode, fromPort); proc.patch.connect (newNode, best, fromNode, fromPort); }
    }
}

void GridCanvas::select (int id, bool add)
{
    if (! add) selected.clear();
    if (id >= 0) selected.insert (id);
    primary = id;
    if (onSelectionChanged) onSelectionChanged (primary);
    repaint();
}

void GridCanvas::showLoadedPatch()
{
    // Node IDs can be reused by the new patch. Leave the old macro before framing it.
    level = -1;
    layoutCache.clear();
    clearSelection();
    if (proc.needsArrange.exchange (false) || hasOverlaps()) autoArrange (false);
    else frameAll();
}

void GridCanvas::clearSelection()
{
    selected.clear(); primary = -1;
    if (onSelectionChanged) onSelectionChanged (-1);
    repaint();
}

void GridCanvas::deleteSelection()
{
    if (selected.empty()) return;
    proc.pushUndo ("delete");
    {
        const juce::ScopedLock sl (proc.patchLock);
        for (int id : selected) proc.patch.remove (id);
    }
    clearSelection();
    edited (true);
}

void GridCanvas::deleteNode (int id)
{
    proc.pushUndo ("delete");
    {
        const juce::ScopedLock sl (proc.patchLock);
        proc.patch.remove (id);
    }
    selected.erase (id);
    if (primary == id) { primary = selected.empty() ? -1 : *selected.begin(); if (onSelectionChanged) onSelectionChanged (primary); }
    hover = {};
    edited (true);
    if (onStatus) onStatus ("Module deleted (Ctrl+Z to undo)");
}

void GridCanvas::updateRubber (juce::ModifierKeys mods)
{
    // Windows Explorer semantics: plain drag = new selection, Shift = add, Ctrl = toggle
    const bool toggle = mods.isCommandDown() || mods.isCtrlDown();
    std::set<int> next = rubberBase;
    {
        const juce::ScopedLock sl (proc.patchLock);
        for (auto& n : proc.patch.nodes)
            if (n.node && n.parent == level && rubber.intersects (layoutFor (n).bounds))
            {
                if (toggle && rubberBase.count (n.id)) next.erase (n.id);
                else next.insert (n.id);
            }
    }
    if (next != selected)
    {
        selected = std::move (next);
        if (onStatus) onStatus (juce::String ((int) selected.size()) + " module" + (selected.size() == 1 ? "" : "s") + " selected");
    }
}

void GridCanvas::moveDraggedTo (juce::Point<float> w, juce::ModifierKeys mods)
{
    const juce::ScopedLock sl (proc.patchLock);
    const auto d = w - dragStartWorld;
    for (auto& [id, start] : moveStart)
        if (auto* n = proc.patch.find (id))
        {
            n->x = start.x + d.x; n->y = start.y + d.y;
            if (! mods.isShiftDown()) { n->x = std::round (n->x / 12.0f) * 12.0f; n->y = std::round (n->y / 12.0f) * 12.0f; }
        }
}

void GridCanvas::autoScrollEdges()
{
    // while dragging a module (or a cable / selection box) to the edge or beyond it, the view follows:
    // the further past the edge, the faster it scrolls, and the dragged module stays under the mouse
    const bool moving = drag == Drag::Move && movedSinceDown && moveUndoPushed;
    if (drag != Drag::Rubber && drag != Drag::Cable && ! moving) return;
    const float edge = 36.0f, speed = 14.0f, maxFactor = 4.0f;
    auto factor = [&] (float distInside) { return juce::jlimit (0.0f, maxFactor, (edge - distInside) / edge); };   // > 1 outside the canvas
    juce::Point<float> d;
    if (lastMouse.x < edge) d.x = speed * factor (lastMouse.x);
    else if (lastMouse.x > (float) getWidth() - edge) d.x = -speed * factor ((float) getWidth() - lastMouse.x);
    if (lastMouse.y < edge) d.y = speed * factor (lastMouse.y);
    else if (lastMouse.y > (float) getHeight() - edge) d.y = -speed * factor ((float) getHeight() - lastMouse.y);
    if (d.isOrigin()) return;
    offset += d;
    lastWorld = toWorld (lastMouse);
    if (drag == Drag::Rubber) { rubber = juce::Rectangle<float> (dragStartWorld, lastWorld); updateRubber (lastMods); }
    if (moving) moveDraggedTo (lastWorld, lastMods);
    repaint();
}

void GridCanvas::copySelection()
{
    if (selected.empty()) return;
    const juce::ScopedLock sl (proc.patchLock);
    juce::SystemClipboard::copyTextToClipboard (sgio::nodesToXml (proc.patch, selectedIds())->toString());
}

void GridCanvas::paste()
{
    auto xml = juce::parseXML (juce::SystemClipboard::getTextFromClipboard());
    if (xml == nullptr || ! xml->hasTagName ("SpectraGridClip")) return;
    proc.pushUndo ("paste");
    std::vector<int> ids;
    {
        const juce::ScopedLock sl (proc.patchLock);
        ids = sgio::pasteNodes (*xml, proc.patch, 36.0f, 36.0f, level);
    }
    selected.clear();
    for (int id : ids) selected.insert (id);
    primary = ids.empty() ? -1 : ids.front();
    if (onSelectionChanged) onSelectionChanged (primary);
    edited (true);
}

void GridCanvas::duplicateSelection()
{
    copySelection();
    paste();
}

void GridCanvas::selectAll()
{
    const juce::ScopedLock sl (proc.patchLock);
    selected.clear();
    for (auto& n : proc.patch.nodes) if (n.parent == level) selected.insert (n.id);
    repaint();
}

void GridCanvas::frameAll()
{
    const juce::ScopedLock sl (proc.patchLock);
    if (proc.patch.nodes.empty()) return;
    juce::Rectangle<float> r;
    bool first = true;
    for (auto& n : proc.patch.nodes)
    {
        if (! n.node || n.parent != level) continue;
        auto b = layoutFor (n).bounds;
        r = first ? b : r.getUnion (b); first = false;
    }
    if (first) return;
    r = r.expanded (40.0f);
    const auto view = getLocalBounds().toFloat();
    zoom = juce::jlimit (0.25f, 1.6f, std::min (view.getWidth() / r.getWidth(), view.getHeight() / r.getHeight()));
    offset = view.getCentre() - r.getCentre() * zoom;
    repaint();
}

bool GridCanvas::hasOverlaps()
{
    const juce::ScopedLock sl (proc.patchLock);
    std::vector<juce::Rectangle<float>> r;
    for (auto& n : proc.patch.nodes) if (n.node && n.parent == level) r.push_back (layoutFor (n).bounds.reduced (4.0f));
    for (size_t i = 0; i < r.size(); ++i)
        for (size_t j = i + 1; j < r.size(); ++j)
            if (r[i].intersects (r[j])) return true;
    return false;
}

void GridCanvas::autoArrange (bool undoable)
{
    if (undoable) proc.pushUndo ("tidy");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto& patch = proc.patch;
        const auto& rep = proc.getReport();
        std::map<int, int> depth;
        for (auto& n : patch.nodes) depth[n.id] = 0;
        auto isFeedback = [&] (const sg::Cable& c)
        {
            for (auto& f : rep.feedbackCables) if (f == c) return true;
            if (auto* d = patch.find (c.dstNode)) if (d->node && d->node->spec.breaksCycle) return true;
            return false;
        };
        // longest path layering (bounded relaxation handles any remaining cycles)
        for (size_t it = 0; it < patch.nodes.size() + 1; ++it)
        {
            bool changed = false;
            for (auto& c : patch.cables)
            {
                if (isFeedback (c)) continue;
                const int d = depth[c.srcNode] + 1;
                if (d > depth[c.dstNode] && d < 64) { depth[c.dstNode] = d; changed = true; }
            }
            if (! changed) break;
        }
        // pull sources right next to their first consumer
        for (auto& n : patch.nodes)
        {
            int minChild = 1 << 20;
            bool hasIn = false;
            for (auto& c : patch.cables) { if (c.srcNode == n.id && ! isFeedback (c)) minChild = std::min (minChild, depth[c.dstNode]); if (c.dstNode == n.id) hasIn = true; }
            if (! hasIn && minChild < (1 << 20)) depth[n.id] = std::max (0, minChild - 1);
        }
        std::map<int, std::vector<sg::PatchNode*>> cols;
        for (auto& n : patch.nodes) if (n.parent == level) cols[depth[n.id]].push_back (&n);
        std::map<int, float> ypos;
        float tallest = 0;
        float columnX = 0.0f;
        std::map<int, float> colH;
        for (auto& [d, list] : cols)
        {
            // barycentre ordering using already placed predecessors
            for (auto* n : list)
            {
                float sum = 0; int cnt = 0;
                for (auto& c : patch.cables) if (c.dstNode == n->id && ypos.count (c.srcNode)) { sum += ypos[c.srcNode]; ++cnt; }
                n->y = cnt ? sum / (float) cnt : n->y;
            }
            std::stable_sort (list.begin(), list.end(), [] (auto* a, auto* b) { return a->y < b->y; });
            float y = 0;
            float columnWidth = 0.0f;
            for (auto* n : list)
            {
                n->x = columnX;
                n->y = y;
                ypos[n->id] = y + 40.0f;
                const auto bounds = layoutFor (*n).bounds;
                y += bounds.getHeight() + 26.0f;
                columnWidth = std::max (columnWidth, bounds.getWidth());
            }
            columnX += columnWidth + 64.0f;
            colH[d] = y;
            tallest = std::max (tallest, y);
        }
        for (auto& [d, list] : cols)
            for (auto* n : list) n->y = std::round ((n->y + (tallest - colH[d]) * 0.5f) / 12.0f) * 12.0f;
    }
    frameAll();
    edited (false);
}

void GridCanvas::zoomAround (juce::Point<float> s, float factor)
{
    const auto w = toWorld (s);
    zoom = juce::jlimit (0.2f, 2.5f, zoom * factor);
    offset = s - w * zoom;
    repaint();
}

//------------------------------------------------------------------------------
void GridCanvas::mouseDown (const juce::MouseEvent& e)
{
    if (renameEd != nullptr) commitRename (true);
    if (quick.isVisible()) { quick.dismiss(); if (! e.mods.isPopupMenu()) return; }
    grabKeyboardFocus();
    const auto w = toWorld (e.position);
    dragStartWorld = lastWorld = w; dragStartScreen = e.position;
    lastMouse = e.position; lastMods = e.mods;
    movedSinceDown = false;
    if (showMinimap && miniRect.contains (e.position) && ! e.mods.isPopupMenu())
    { drag = Drag::Minimap; minimapJump (e.position); return; }
    for (auto& [r, lv] : crumbs)
        if (r.contains (e.position))
        {
            if (lv == -2) exitGroup();
            else if (lv != level) { level = lv; selected.clear(); primary = -1; if (onSelectionChanged) onSelectionChanged (-1); frameAll(); }
            return;
        }
    const auto h = hitTest (w);

    if (e.mods.isMiddleButtonDown() || (e.mods.isLeftButtonDown() && e.mods.isAltDown() && h.what == Hit::None))
    { drag = Drag::Pan; setMouseCursor (juce::MouseCursor::DraggingHandCursor); return; }

    if (e.mods.isPopupMenu())
    {
        switch (h.what)
        {
            case Hit::None:  showAddMenu (w); break;
            case Hit::Cable: showCableMenu (h.cable); break;
            case Hit::Output: if (onProbe) onProbe (h.node, h.index); probeNode = h.node; probePort = h.index; break;
            case Hit::Input:  if (onProbe) onProbe (h.node, -1 - h.index); probeNode = h.node; probePort = -1 - h.index; break;
            case Hit::Knob:
            {
                if (! selected.count (h.node)) select (h.node);
                int prm = -1;
                { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (h.node)) prm = layoutFor (*n).knobParam[(size_t) h.index]; }
                showKnobMenu (h.node, prm);
                break;
            }
            default: if (! selected.count (h.node)) select (h.node); showNodeMenu (h.node); break;
        }
        return;
    }

    if (h.what == Hit::Header && e.mods.isLeftButtonDown())
    {
        bool open = false, mono = false;
        { const juce::ScopedLock sl(proc.patchLock);
          if (auto* n = proc.patch.find(h.node)) {
            auto L = layoutFor(*n); auto b = L.header;
            b.removeFromRight(22.0f + 18.0f * ((!L.power.isEmpty()) + (!L.browse.isEmpty()) + (!L.dice.isEmpty())));
            open = b.removeFromRight(38.0f).contains(w) && !n->node->spec.forceGlobal && n->type != "group" && n->type != "group_in" && n->type != "group_out";
            mono = n->global;
          }
        }
        if (open) {
            juce::PopupMenu m; m.addItem(1,"MONO",true,mono); m.addItem(2,"POLY",true,!mono);
            juce::Component::SafePointer<GridCanvas> safe(this);
            m.showMenuAsync(juce::PopupMenu::Options().withMousePosition(), [safe,id=h.node](int choice) {
                if (safe == nullptr || choice == 0) return;
                safe->proc.pushUndo("domain");
                { const juce::ScopedLock sl(safe->proc.patchLock); if(auto* n=safe->proc.patch.find(id)) if(!n->node->spec.forceGlobal) n->global = choice==1; }
                safe->edited(true);
            });
            return;
        }
    }
    if (h.what == Hit::Resize)
    {   // v64: start a module resize (one undo step per drag)
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (h.node))
        {
            const auto L = layoutFor (*n);
            proc.pushUndo ("resize module");
            resizeNode = h.node;
            resizeStartSize = { L.bounds.getWidth(), L.bounds.getHeight() };
            drag = Drag::Resize;
        }
        return;
    }
    switch (h.what)
    {
        case Hit::Close:
            deleteNode (h.node);
            break;
        case Hit::InAmount:
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* n = proc.patch.find (h.node);
            if (n == nullptr) break;
            proc.pushUndo ("amount");
            const bool first = ! n->node->inAmountUsed (h.index);
            if (e.getNumberOfClicks() > 1 || e.mods.isCommandDown()) { n->node->setInAmount (h.index, 1.0f); drag = Drag::None; repaint(); break; }
            amountNode = h.node; amountPort = h.index; amountStart = n->node->inAmount (h.index);
            n->node->setInAmount (h.index, amountStart);
            if (first) proc.requestCompile();      // the input stops sharing its source buffer
            drag = Drag::Amount;
            break;
        }
        case Hit::Code:
            showCodeMenu (h.node);
            break;
        case Hit::Power:
            toggleBypass (h.node);
            break;
        case Hit::EngPrev:
        case Hit::EngNext:
        {   // v29.24: step through the Universal module's engines
            const int id = h.node, dir = h.what == Hit::EngNext ? 1 : -1;
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<GridCanvas> (this), id, dir] { if (safe != nullptr) safe->stepUniversalEngine (id, dir); });
            break;
        }
        case Hit::Dice:
            select (h.node);
            if (onRandomize) onRandomize (h.node);
            repaint();
            break;
        case Hit::Browse:
            select (h.node);
            if (onQuickBrowse) { const int id = h.node; juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<GridCanvas> (this), id] { if (safe != nullptr && safe->onQuickBrowse) safe->onQuickBrowse (id); }); }
            break;
        case Hit::Expand:
        {
            // v70: the second click of a quick double click must not toggle back (MF opened and closed again)
            if (e.getNumberOfClicks() > 1) break;
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (h.node)) { proc.pushUndo ("expand"); n->expanded = ! n->expanded; ++proc.patchVersion; }
            repaint();
            break;
        }
        case Hit::Graph:
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* n = proc.patch.find (h.node);
            if (n == nullptr) break;
            const auto& gd = graphs::graphFor (n->node->spec);
            if (e.mods.isCommandDown() || e.getNumberOfClicks() > 1) { proc.pushUndo ("reset"); graphs::resetOwned (*n->node, gd); drag = Drag::None; repaint(); break; }
            proc.pushUndo ("param");
            graphNode = h.node; graphHandle = h.index;
            graphs::hitHandle (layoutFor (*n).graph, *n->node, gd, w);      // anchor the drag
            drag = Drag::Graph;
            if (! selected.count (h.node)) select (h.node);
            break;
        }
        case Hit::Output:
            drag = Drag::Cable; cableFromNode = h.node; cableFromPort = h.index; cableFromOutput = true;
            break;
        case Hit::Input:
        {
            // pick up an existing cable from this input
            const juce::ScopedLock sl (proc.patchLock);
            // newest cable on this input (the one on top)
            auto rit = std::find_if (proc.patch.cables.rbegin(), proc.patch.cables.rend(),
                                     [&] (const sg::Cable& c) { return c.dstNode == h.node && c.dstPort == h.index; });
            auto it = rit == proc.patch.cables.rend() ? proc.patch.cables.end() : std::next (rit).base();
            if (it != proc.patch.cables.end() && ! e.mods.isShiftDown())
            {
                proc.pushUndo ("rewire");
                cableFromNode = it->srcNode; cableFromPort = it->srcPort; cableFromOutput = true;
                proc.patch.cables.erase (it);
                edited (true);
            }
            else { cableFromNode = h.node; cableFromPort = h.index; cableFromOutput = false; }
            drag = Drag::Cable;
            break;
        }
        case Hit::Knob:
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* n = proc.patch.find (h.node);
            auto L = layoutFor (*n);
            knobNode = h.node; knobParam = L.knobParam[(size_t) h.index];
            const auto& ps = n->node->spec.params[(size_t) knobParam];
            if (e.mods.isCommandDown() || e.getNumberOfClicks() > 1) { proc.pushUndo ("reset"); n->node->setParam (knobParam, ps.defV); drag = Drag::None; break; }
            proc.pushUndo ("param");
            knobStartNorm = ps.toNorm (n->node->p (knobParam));
            drag = Drag::Knob;
            if (! selected.count (h.node)) select (h.node);
            break;
        }
        case Hit::Choice:
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* n = proc.patch.find (h.node);
            showChoiceMenu (h.node, layoutFor (*n).choiceParam[(size_t) h.index]);
            break;
        }
        case Hit::Display:
        case Hit::Node:
        case Hit::Header:
        {
            if (h.what == Hit::Display && e.mods.isLeftButtonDown() && ! e.mods.isShiftDown() && ! e.mods.isCommandDown())
            {
                // v16.9: clicks on a Code module's own display go to its @draw / draw() code
                const juce::ScopedLock sl (proc.patchLock);
                if (auto* n = proc.patch.find (h.node))
                    if (codeview::displayHeight (*n->node) > 0)
                    {
                        auto d = layoutFor (*n).display;
                        if (n->node->spec.editor == "cppcode") d = d.withTrimmedTop (22.0f).reduced (2.0f, 1.0f); else d = d.reduced (2.0f, 2.0f);
                        if (d.contains (w))
                        {
                            codeview::mouse (*n->node, w - d.getTopLeft(), true, true);
                            drag = Drag::CodeView; knobNode = h.node; codeViewRect = d;
                            repaint();
                            break;
                        }
                    }
            }
            // Direct compact Pro EQ editing; Expand still opens the full editor.
            if (h.what == Hit::Display && e.mods.isLeftButtonDown()) {
                const juce::ScopedLock sl(proc.patchLock);
                if(auto* n=proc.patch.find(h.node)) if(auto* eq=dynamic_cast<sg::ProEQNode*>(n->node.get())) {
                    using namespace sg::proeq;
                    auto r=layoutFor(*n).display.reduced(3.f,3.f);
                    int best=-1; float distance=12.f;
                    for(int i=0;i<kBands;++i) if(eq->bandParam(i,pOn)>.5f) {
                        const float x=r.getX()+r.getWidth()*std::log(std::clamp(eq->bandParam(i,pFreq),20.f,20000.f)/20.f)/std::log(1000.f);
                        const int t=eq->pi(bandBase(i)+pType);
                        const float gain=(t==LowCut||t==HighCut||t==Notch||t==BandPass)?0.f:eq->bandParam(i,pGain);
                        const float y=r.getCentreY()-gain*r.getHeight()/48.f;
                        const float d=w.getDistanceFrom({x,y}); if(d<distance){distance=d;best=i;}
                    }
                    if(best>=0){proc.pushUndo("Pro EQ band");knobNode=h.node;knobParam=best;drag=Drag::ProEqBand;return;}
                    return;
                }
            }
            if (h.what == Hit::Display)
            {
                bool steps = false;
                {
                    const juce::ScopedLock sl (proc.patchLock);
                    auto* n = proc.patch.find (h.node);
                    steps = n && (n->node->spec.editor == "steps" || n->node->spec.editor == "trancegate" || n->node->spec.editor == "script");
                }
                if (steps) { proc.pushUndo ("steps"); drag = Drag::Steps; knobNode = h.node; mouseDrag (e); break; }
                // the modern faces (v16 modules): joystick, map, segment points ... dragged right on the module
                bool modernHit = false;
                {
                    const juce::ScopedLock sl (proc.patchLock);
                    if (auto* n = proc.patch.find (h.node))
                        if (modern::handles (n->node->spec.editor))
                        {
                            proc.pushUndo (juce::String (n->node->spec.name).toLowerCase());
                            modern::destinationPicker() = [this] (sg::Node& m, int slot) { pickModMatrixDestination (proc, m, slot); };
                            modernHit = modern::begin (*n->node, layoutFor (*n).display, w, false, modernDrag);
                        }
                }
                if (modernHit) { drag = Drag::Steps; knobNode = h.node; repaint(); break; }
            }
            if (e.mods.isShiftDown() || e.mods.isCommandDown())
            {
                if (selected.count (h.node)) { selected.erase (h.node); repaint(); }
                else select (h.node, true);
            }
            else if (! selected.count (h.node)) select (h.node);
            else { primary = h.node; if (onSelectionChanged) onSelectionChanged (primary); }
            drag = Drag::Move;
            moveUndoPushed = false;
            moveStart.clear();
            const juce::ScopedLock sl (proc.patchLock);
            for (int id : selected) if (auto* n = proc.patch.find (id)) moveStart[id] = { n->x, n->y };
            break;
        }
        case Hit::Cable:
        {
            if (e.mods.isAltDown() || e.getNumberOfClicks() > 1)
            {
                proc.pushUndo ("delete cable");
                const juce::ScopedLock sl (proc.patchLock);
                proc.patch.cables.erase (proc.patch.cables.begin() + h.cable);
                edited (true);
            }
            break;
        }
        case Hit::None:
        {
            const bool modifier = e.mods.isShiftDown() || e.mods.isCommandDown() || e.mods.isCtrlDown();
            if (leftDragPans && ! modifier)
            {
                // left-drag pans the canvas; a plain click (no movement) clears the selection on mouse-up
                drag = Drag::Pan;
                setMouseCursor (juce::MouseCursor::DraggingHandCursor);
                break;
            }
            const bool additive = leftDragPans ? (e.mods.isCommandDown() || e.mods.isCtrlDown()) : modifier;
            if (! additive) clearSelection();
            rubberBase = additive ? selected : std::set<int>();
            drag = Drag::Rubber; rubber = { w, w };
            break;
        }
    }
}

void GridCanvas::mouseDrag (const juce::MouseEvent& e)
{
    const auto w = toWorld (e.position);
    lastMouse = e.position; lastMods = e.mods;
    if (e.position.getDistanceFrom (dragStartScreen) > 3.0f) movedSinceDown = true;
    if(drag==Drag::ProEqBand) {
        const juce::ScopedLock sl(proc.patchLock);
        if(auto* n=proc.patch.find(knobNode)) if(auto* eq=dynamic_cast<sg::ProEQNode*>(n->node.get())) {
            using namespace sg::proeq; auto r=layoutFor(*n).display.reduced(3.f,3.f);
            const int o=bandBase(knobParam);
            eq->setParam(o+pFreq,20.f*std::pow(1000.f,std::clamp((w.x-r.getX())/std::max(1.f,r.getWidth()),0.f,1.f)));
            eq->setParam(o+pGain,std::clamp((r.getCentreY()-w.y)*48.f/std::max(1.f,r.getHeight()),-30.f,30.f));
        }
        repaint();return;
    }
    if (drag == Drag::Resize)
    {
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (resizeNode))
            {
                // follow the pointer, snapped to 4 px (Shift = free); the layout clamps to the module's minimum
                const juce::Point<float> d = w - dragStartWorld;
                float nw = resizeStartSize.x + d.x, nh = resizeStartSize.y + d.y;
                if (! e.mods.isShiftDown()) { nw = std::round (nw / 4.0f) * 4.0f; nh = std::round (nh / 4.0f) * 4.0f; }
                n->userW = std::max (60.0f, nw);
                n->userH = std::max (40.0f, nh);
                const auto L = layoutFor (*n);
                n->userW = L.bounds.getWidth();                     // store what is really shown (minimums applied)
                n->userH = std::max (L.minSize.y, nh);
                layoutCache[n->id] = L;
            }
        }
        lastWorld = w;
        repaint();
        return;
    }
    switch (drag)
    {
        case Drag::Pan: offset += e.position - (lastWorld * zoom + offset); break;
        case Drag::Minimap: minimapJump (e.position); break;
        case Drag::Move:
        {
            if (! movedSinceDown) break;
            if (! moveUndoPushed)
            {
                // undo point captured before the first movement
                const juce::ScopedLock sl0 (proc.patchLock);
                std::map<int, juce::Point<float>> now;
                for (auto& [id, start] : moveStart) if (auto* n = proc.patch.find (id)) { now[id] = { n->x, n->y }; n->x = start.x; n->y = start.y; }
                proc.pushUndo ("move");
                for (auto& [id, pos] : now) if (auto* n = proc.patch.find (id)) { n->x = pos.x; n->y = pos.y; }
                moveUndoPushed = true;
            }
            moveDraggedTo (w, e.mods);
            break;
        }
        case Drag::Rubber:
        {
            rubber = juce::Rectangle<float> (dragStartWorld, w);
            updateRubber (e.mods);
            break;
        }
        case Drag::Knob:
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (knobNode))
            {
                const auto& ps = n->node->spec.params[(size_t) knobParam];
                const float sens = e.mods.isShiftDown() ? 900.0f : 180.0f;
                const float dy = (dragStartScreen.y - e.position.y) + (e.position.x - dragStartScreen.x) * 0.25f;
                n->node->setParam (knobParam, ps.fromNorm (juce::jlimit (0.0f, 1.0f, knobStartNorm + dy / sens)));
                tooltip = juce::String (ps.shown()) + ": " + formatParam (ps, n->node->p (knobParam));
                if (onStatus) onStatus (tooltip);
            }
            break;
        }
        case Drag::Amount:
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (amountNode))
            {
                const float sens = e.mods.isShiftDown() ? 800.0f : 160.0f;
                float v = amountStart + ((dragStartScreen.y - e.position.y) + (e.position.x - dragStartScreen.x) * 0.3f) / sens;
                v = juce::jlimit (-2.0f, 2.0f, v);
                for (float snap : { -1.0f, 0.0f, 1.0f }) if (! e.mods.isShiftDown() && std::abs (v - snap) < 0.03f) v = snap;
                n->node->setInAmount (amountPort, v);
                tooltip = juce::String (n->node->spec.ins[(size_t) amountPort].name) + " modulation amount: " + juce::String (juce::roundToInt (v * 100.0f)) + "%";
                if (onStatus) onStatus (tooltip);
            }
            break;
        }
        case Drag::CodeView:
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (knobNode)) codeview::mouse (*n->node, w - codeViewRect.getTopLeft(), true, true);
            repaint();
            break;
        }
        case Drag::Graph:
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (graphNode))
            {
                const auto& gd = graphs::graphFor (n->node->spec);
                graphs::dragHandle (layoutFor (*n).graph, *n->node, gd, graphHandle, w, e.mods.isShiftDown());
                tooltip = graphs::handleText (*n->node, gd, graphHandle);
                if (onStatus) onStatus (tooltip);
            }
            break;
        }
        case Drag::Steps:
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (knobNode))
            {
                const auto r = layoutFor (*n).display;
                if (modern::handles (n->node->spec.editor))
                {
                    if (modernDrag.target >= 0 && modernDrag.target != 100) modern::drag (*n->node, r, w, false, modernDrag, e.mods.isShiftDown());
                    repaint();
                    break;
                }
                if (n->node->spec.editor == "trancegate")
                {
                    const int steps = juce::jlimit (1, sg::kTranceMaxSteps, n->node->pi (0));
                    const int i = juce::jlimit (0, steps - 1, (int) ((w.x - r.getX()) / r.getWidth() * (float) steps));
                    float v = juce::jlimit (0.0f, 1.0f, (r.getBottom() - 2.0f - w.y) / (r.getHeight() - 4.0f));
                    if (e.mods.isCommandDown()) v = e.mods.isShiftDown() ? 0.0f : 1.0f;
                    else if (! e.mods.isAltDown()) v = std::round (v * 8.0f) / 8.0f;       // Alt = fine
                    n->node->setParam (sg::kTranceFirstStep + i, v);
                }
                else if (n->node->spec.editor == "script")
                {
                    auto* sn = dynamic_cast<sg::ScriptNode*> (n->node.get());
                    auto pr = sn ? sn->getProgram() : nullptr;
                    if (pr) for (auto& u : pr->ui) if (u.kind == "xy")
                    {
                        int ia = -1, ib = -1;
                        for (int i = 0; i < n->node->numParams(); ++i) { if (n->node->spec.params[(size_t) i].name == u.a) ia = i; if (n->node->spec.params[(size_t) i].name == u.b) ib = i; }
                        auto rr = r.reduced (4.0f, 3.0f);
                        auto pad = rr.removeFromRight (rr.getHeight()).withSizeKeepingCentre (rr.getHeight(), rr.getHeight());
                        if (ia >= 0 && ib >= 0)
                        {
                            n->node->setParam (ia, n->node->spec.params[(size_t) ia].fromNorm ((w.x - pad.getX()) / pad.getWidth()));
                            n->node->setParam (ib, n->node->spec.params[(size_t) ib].fromNorm ((pad.getBottom() - w.y) / pad.getHeight()));
                        }
                        break;
                    }
                }
                else
                {
                    const int i = juce::jlimit (0, 15, (int) ((w.x - r.getX()) / r.getWidth() * 16.0f));
                    if (e.mods.isCommandDown()) n->node->setParam (21 + i, e.mods.isShiftDown() ? 0.0f : 1.0f);
                    else n->node->setParam (5 + i, juce::jlimit (-1.0f, 1.0f, (r.getCentreY() - w.y) / (r.getHeight() * 0.5f)));
                }
            }
            break;
        }
        default: break;
    }
    lastWorld = toWorld (e.position);
    if (drag == Drag::Pan) lastWorld = toWorld (e.position);
    // v26: editing inside one module (knob, modulation amount, graph handle) repaints only that module
    const int editNode = drag == Drag::Knob ? knobNode : drag == Drag::Amount ? amountNode : drag == Drag::Graph ? graphNode : -1;
    if (editNode >= 0) { const auto r = nodeScreenRect (editNode); if (! r.isEmpty()) repaint (r); else repaint(); }
    else repaint();
}

void GridCanvas::mouseUp (const juce::MouseEvent& e)
{
    const auto w = toWorld (e.position);
    if(drag==Drag::ProEqBand){drag=Drag::None;++proc.patchVersion;edited(false);repaint();return;}
    if (drag == Drag::Resize)
    {
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (resizeNode))
            {
                const auto L = layoutFor (*n);
                if (n->userH <= L.minSize.y + 0.5f) n->userH = 0.0f;       // no extra height: keep only the width
            }
        }
        drag = Drag::None; resizeNode = -1;
        ++proc.patchVersion;
        edited (false);
        repaint();
        return;
    }
    if (drag == Drag::CodeView)
    {
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (knobNode)) codeview::mouse (*n->node, w - codeViewRect.getTopLeft(), false, codeViewRect.contains (w));
        }
        drag = Drag::None;
        repaint();
        return;
    }
    if (drag == Drag::Cable)
    {
        const auto h = hitTest (w);
        bool done = false;
        if (cableFromOutput && h.what == Hit::Input && h.node != cableFromNode)
        {
            proc.pushUndo ("connect");
            const juce::ScopedLock sl (proc.patchLock);
            if (e.mods.isAltDown()) proc.patch.disconnectInput (h.node, h.index);   // cables into one input are summed; Alt-drop replaces
            proc.patch.connect (cableFromNode, cableFromPort, h.node, h.index);
            done = true;
        }
        else if (! cableFromOutput && h.what == Hit::Output && h.node != cableFromNode)
        {
            proc.pushUndo ("connect");
            const juce::ScopedLock sl (proc.patchLock);
            if (e.mods.isAltDown()) proc.patch.disconnectInput (cableFromNode, cableFromPort);
            proc.patch.connect (h.node, h.index, cableFromNode, cableFromPort);
            done = true;
        }
        else if (cableFromOutput && h.what == Hit::Knob && h.node != cableFromNode)
        {
            const auto t = dropTarget (w);
            if (t.first >= 0 && t.second >= 0)
            {
                const juce::ScopedLock sl (proc.patchLock);
                const sg::Cable c { cableFromNode, cableFromPort, t.first, t.second };
                const auto* src = proc.patch.find (cableFromNode);
                const bool valid = src && src->node && cableFromPort >= 0 && cableFromPort < (int) src->node->spec.outs.size();
                const bool duplicate = std::find (proc.patch.cables.begin(), proc.patch.cables.end(), c) != proc.patch.cables.end();
                if (valid && ! duplicate)
                {
                    proc.pushUndo ("connect parameter");
                    done = proc.patch.connect (cableFromNode, cableFromPort, t.first, t.second);
                }
            }
        }
        else if (! done && h.node >= 0 && h.node != cableFromNode)
        {
            // dropped on a module (body, header, display, a knob ...): connect to the port that fits
            const auto t = dropTarget (w);
            if (t.first >= 0 && t.second >= 0)
            {
                proc.pushUndo ("connect");
                const juce::ScopedLock sl (proc.patchLock);
                if (cableFromOutput) proc.patch.connect (cableFromNode, cableFromPort, t.first, t.second);
                else proc.patch.connect (t.first, t.second, cableFromNode, cableFromPort);
                done = true;
            }
        }
        if (done) edited (true);
    }
    else if (drag == Drag::Rubber)
    {
        if (! selected.count (primary)) primary = selected.empty() ? -1 : *selected.rbegin();
        if (onSelectionChanged) onSelectionChanged (primary);
    }
    else if (drag == Drag::Move && movedSinceDown)
    {
        // record an undo point for the move (state before the move is restored from moveStart)
        edited (false);
    }
    else if (drag == Drag::Pan && ! movedSinceDown)
    {
        if (hitTest (w).what == Hit::None) clearSelection();
    }
    if (drag == Drag::Pan) setMouseCursor (juce::MouseCursor::NormalCursor);
    drag = Drag::None;
    knobNode = -1;
    repaint();
}

void GridCanvas::updateHover (HitInfo next)
{
    const auto previous = hover;
    hover = next;
    if (previous.what == next.what && previous.node == next.node && previous.index == next.index)
        return;

    if (previous.node >= 0) repaint (nodeScreenRect (previous.node));
    if (next.node >= 0 && next.node != previous.node) repaint (nodeScreenRect (next.node));
}

void GridCanvas::mouseMove (const juce::MouseEvent& e)
{
    auto h = hitTest (toWorld (e.position));
    updateHover (h);
    if (h.what == Hit::Node) { h = hitTest (toWorld (e.position)); updateHover (h); }   // v64: the handle appears with the hover
    {
        // v16.9: mouse position for Code module displays (hover effects)
        const juce::ScopedLock sl (proc.patchLock);
        const int over = h.what == Hit::Display ? h.node : -1;
        if (codeHoverNode >= 0 && codeHoverNode != over)
            if (auto* n = proc.patch.find (codeHoverNode)) codeview::mouse (*n->node, {}, false, false);
        codeHoverNode = -1;
        if (over >= 0)
            if (auto* n = proc.patch.find (over))
                if (codeview::displayHeight (*n->node) > 0)
                {
                    auto d = layoutFor (*n).display;
                    d = n->node->spec.editor == "cppcode" ? d.withTrimmedTop (22.0f).reduced (2.0f, 1.0f) : d.reduced (2.0f, 2.0f);
                    codeview::mouse (*n->node, toWorld (e.position) - d.getTopLeft(), false, d.contains (toWorld (e.position)));
                    codeHoverNode = over;
                }
    }
    juce::String tip;
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (h.node))
    {
        const auto& sp = n->node->spec;
        if (h.what == Hit::Input)
        {
            const auto& ps = sp.ins[(size_t) h.index];
            tip << ps.name << " (input";
            if (ps.param >= 0) tip << ", " << (ps.mode == sg::InMode::Add ? "adds to " : "replaces ") << sp.params[(size_t) ps.param].name;
            tip << ") - right-click to probe";
        }
        else if (h.what == Hit::Output)
            tip << sp.outs[(size_t) h.index].name << " (output) level " << juce::String (n->node->outLevel[juce::jmin (h.index, 7)].load(), 3) << " - right-click to probe";
        else if (h.what == Hit::Knob)
        {
            const int pi = layoutFor (*n).knobParam[(size_t) h.index];
            tip << sp.params[(size_t) pi].shown() << ": " << formatParam (sp.params[(size_t) pi], n->node->p (pi)) << "  (drag, shift=fine, dbl-click=reset)";
        }
        else if (h.what == Hit::Graph)
            tip << graphs::handleText (*n->node, graphs::graphFor (sp), h.index) << "  (drag to edit, shift=fine, dbl-click=reset)";
        else if (h.what == Hit::Expand)
            tip << (n->expanded ? "More functions: shown - click to show the essential controls only"
                               : "More functions: " + juce::String (layoutFor (*n).hiddenControls) + " more controls - click to show them");
        else if (h.what == Hit::InAmount)
            tip << sp.ins[(size_t) h.index].name << " modulation amount " << juce::roundToInt (n->node->inAmount (h.index) * 100.0f)
                << "%  (drag up / down, shift = fine, double-click = 100%, below 0 inverts)";
        else if (h.what == Hit::Display && modern::handles (sp.editor))
            tip << modern::hint (sp.editor, false) << "  (double-click for the full editor)";
        else if (h.what == Hit::Browse)
            tip << "Module presets: save this module's settings, or preview and load a saved one";
        else if (h.what == Hit::Dice)
            tip << "Random: new random settings for this module (oscillator shape, filter, envelope...). Level and tuning stay. Undo = Ctrl+Z";
        else if (h.what == Hit::Power)
            tip << (n->node->bypassed.load() ? "Bypassed - click to switch the module back on" : "Bypass: the module's inputs go straight to its outputs (click again to switch it back on)");
        else if (h.what == Hit::Code)
            tip << (sp.id == "script" || sp.id == "cpp_code" ? "Open the code editor (live: the module's UI and sound update as you type)"
                                      : "Code: fork this module into an editable Code node, or view its C++ source");
        else
        {
            tip << sp.name << " - " << sp.help;
            const float us = n->node->avgNs.load() / 1000.0f;
            if (us > 0.0f) tip << "  [" << juce::String (us, 1) << " us/block]";
        }
    }
    else if (h.what == Hit::Cable) tip = "Cable - double-click or alt-click to delete, right-click for menu";
    // hover scope: the signal on the cable / output under the mouse
    {
        int tn = -1, tp = 0; juce::String nm; juce::Colour cl;
        if (h.what == Hit::Cable && h.cable >= 0 && h.cable < (int) proc.patch.cables.size())
        {
            const auto c = proc.patch.cables[(size_t) h.cable];
            const auto srcs = proc.patch.resolveSources (c.srcNode, c.srcPort);
            if (! srcs.empty()) { tn = srcs.front().first; tp = srcs.front().second; }
            if (auto* sn = proc.patch.find (c.srcNode)) if (sn->node && c.srcPort < (int) sn->node->spec.outs.size())
            { nm = juce::String (sn->label.empty() ? sn->node->spec.name : sn->label) + " > " + juce::String (sn->node->spec.outs[(size_t) c.srcPort].name);
              cl = signalColour (sn->node->spec.outs[(size_t) c.srcPort].type); }
        }
        else if (h.what == Hit::Output)
            if (auto* on = proc.patch.find (h.node))
            {
                const auto srcs = proc.patch.resolveSources (h.node, h.index);
                if (! srcs.empty()) { tn = srcs.front().first; tp = srcs.front().second; }
                nm = juce::String (on->label.empty() ? on->node->spec.name : on->label) + " > " + juce::String (on->node->spec.outs[(size_t) h.index].name);
                cl = signalColour (on->node->spec.outs[(size_t) h.index].type);
            }
        hoverTapAt = e.position;
        setHoverTap (tn, tp, nm, cl);
    }
    if (h.what == Hit::Close) tip = "Delete this module (Ctrl+Z to undo)";
    if (h.what == Hit::Header)
        if (auto* hn = proc.patch.find (h.node))
            if (toWorld (e.position).x < hn->x + 26.0f)
            {   // v69: the module icon explains the module
                const auto& hs = hn->node->spec;
                juce::String help (hs.help);
                const int dot = help.indexOf (". ");
                tip = juce::String (hs.name) + ": " + (dot > 0 ? help.substring (0, dot + 1) : help);
            }
    if (h.what == Hit::Resize) tip = "Drag to resize the module (Shift = no snap). Double-click: default size";
    tooltip = tip;
    if (onStatus) onStatus (tip);
    setMouseCursor (h.what == Hit::Resize ? juce::MouseCursor::BottomRightCornerResizeCursor
                    : (h.what == Hit::Close || h.what == Hit::Expand || h.what == Hit::Code || h.what == Hit::Power || h.what == Hit::Browse || h.what == Hit::Dice || h.what == Hit::EngPrev || h.what == Hit::EngNext) ? juce::MouseCursor::PointingHandCursor
                    : h.what == Hit::InAmount ? juce::MouseCursor::UpDownResizeCursor
                    : h.what == Hit::Graph ? juce::MouseCursor::DraggingHandCursor
                    : h.what == Hit::Knob ? juce::MouseCursor::UpDownResizeCursor
                    : (h.what == Hit::Input || h.what == Hit::Output) ? juce::MouseCursor::CrosshairCursor
                    : juce::MouseCursor::NormalCursor);
}

juce::Rectangle<float> GridCanvas::graphRectOnScreen (int nodeId) const
{
    const auto* n = proc.patch.find (nodeId);
    if (n == nullptr) return {};
    const auto g = layoutFor (*n).graph;
    if (g.isEmpty()) return {};
    return { toScreen (g.getTopLeft()), toScreen (g.getBottomRight()) };
}

juce::Rectangle<float> GridCanvas::titleRect (const Layout& L) const
{
    return L.header.reduced (7.0f, 0.0f).withTrimmedLeft ((L.header.getHeight() >= 16.0f ? 17.0f : 0.0f) + (L.engPrev.isEmpty() ? 0.0f : 28.0f)).withTrimmedRight (     // v33: room for the module icon (v29.24: + engine arrows)
        titleRightInset (! L.expand.isEmpty(), ! L.code.isEmpty(), ! L.power.isEmpty(), ! L.browse.isEmpty()));
}

void GridCanvas::startRename (int nodeId)
{
    commitRename (true);
    juce::Rectangle<float> r; juce::String text;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr || n->node == nullptr) return;
        r = titleRect (layoutFor (*n));
        text = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
    }
    renameNode = nodeId;
    renameEd = std::make_unique<juce::TextEditor>();
    auto& te = *renameEd;
    const auto sr = juce::Rectangle<float> (r.getX() * zoom + offset.x - 3.0f, r.getY() * zoom + offset.y + 1.0f,
                                            juce::jmax (90.0f, r.getWidth() * zoom + 6.0f), juce::jmax (18.0f, r.getHeight() * zoom - 2.0f));
    te.setFont (uiFont (juce::jlimit (9.0f, 40.0f, 12.5f * zoom), true));
    te.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff0b0d11));
    te.setColour (juce::TextEditor::textColourId, juce::Colours::white);
    te.setColour (juce::TextEditor::outlineColourId, col::select);
    te.setColour (juce::TextEditor::focusedOutlineColourId, col::select);
    te.setColour (juce::TextEditor::highlightColourId, col::select.withAlpha (0.35f));
    te.setIndents (4, 0);
    te.setText (text, false);
    te.selectAll();
    te.setBounds (sr.toNearestInt());
    juce::Component::SafePointer<GridCanvas> safe (this);
    te.onReturnKey = [safe] { if (safe) juce::MessageManager::callAsync ([safe] { if (safe) safe->commitRename (true); }); };
    te.onEscapeKey = [safe] { if (safe) juce::MessageManager::callAsync ([safe] { if (safe) safe->commitRename (false); }); };
    te.onFocusLost = [safe] { if (safe) juce::MessageManager::callAsync ([safe] { if (safe) safe->commitRename (true); }); };
    addAndMakeVisible (te);
    te.grabKeyboardFocus();
    repaint();
}

void GridCanvas::commitRename (bool keep)
{
    if (renameEd == nullptr) return;
    auto ed = std::move (renameEd);
    const auto text = ed->getText().trim();
    removeChildComponent (ed.get());
    const int id = renameNode;
    renameNode = -1;
    if (keep)
    {
        bool changed = false;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (id); n != nullptr && n->node != nullptr)
            {
                // empty or the module's own name = back to the default name
                const std::string lbl = (text.isEmpty() || text == juce::String (n->node->spec.name)) ? std::string() : text.toStdString();
                if (lbl != n->label) { changed = true; }
            }
        }
        if (changed)
        {
            proc.pushUndo ("rename");
            {
                const juce::ScopedLock sl (proc.patchLock);
                if (auto* n = proc.patch.find (id); n != nullptr && n->node != nullptr)
                    n->label = (text.isEmpty() || text == juce::String (n->node->spec.name)) ? std::string() : text.toStdString();
            }
            edited (true);
        }
    }
    grabKeyboardFocus();
    repaint();
}

void GridCanvas::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto w = toWorld (e.position);
    const auto h = hitTest (w);
    if(h.what==Hit::Display) {
        const juce::ScopedLock sl(proc.patchLock);
        if(auto* n=proc.patch.find(h.node)) if(auto* eq=dynamic_cast<sg::ProEQNode*>(n->node.get())) {
            using namespace sg::proeq; auto r=layoutFor(*n).display.reduced(3.f,3.f);
            for(int i=0;i<kBands;++i) if(eq->bandParam(i,pOn)<.5f) {
                proc.pushUndo("Add Pro EQ band");const int o=bandBase(i);
                eq->setParam(o+pType,Bell);eq->setParam(o+pFreq,20.f*std::pow(1000.f,std::clamp((w.x-r.getX())/std::max(1.f,r.getWidth()),0.f,1.f)));
                eq->setParam(o+pGain,std::clamp((r.getCentreY()-w.y)*48.f/std::max(1.f,r.getHeight()),-30.f,30.f));eq->setParam(o+pQ,1);eq->setParam(o+pDynRange,0);eq->setParam(spectralParam(i),0);eq->setParam(targetParam(i),0);eq->setParam(o+pOn,1);repaint();break;
            }return;
        }
    }
    if (h.what == Hit::Expand || h.what == Hit::Close || h.what == Hit::Power) return;   // v70: buttons ignore double clicks
    if (h.what == Hit::None) { showAddMenu (w); return; }
    if (h.what == Hit::Resize)
    {   // v64: double-click the handle = default size
        proc.pushUndo ("default module size");
        { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (h.node)) { n->userW = n->userH = 0.0f; } }
        ++proc.patchVersion;
        edited (false);
        repaint();
        return;
    }
    if (h.what == Hit::Header)
    {
        // v16.10: double-click on the module's name renames it (the rest of the header still opens the editor)
        bool onTitle = false;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (h.node)) onTitle = titleRect (layoutFor (*n)).contains (w);
        }
        if (onTitle) { startRename (h.node); return; }
    }
    bool isGroup = false;
    { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (h.node)) isGroup = n->type == "group"; }
    if (isGroup && (h.what == Hit::Header || h.what == Hit::Node || h.what == Hit::Display)) { enterGroup (h.node); return; }
    if ((h.what == Hit::Header || h.what == Hit::Node || h.what == Hit::Display || h.what == Hit::Graph) && onOpenEditor) onOpenEditor (h.node);
}

void GridCanvas::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    if (renameEd != nullptr) commitRename (true);
    // mouse wheel zooms around the cursor; Shift + wheel pans horizontally, Alt + wheel pans vertically
    if (e.mods.isShiftDown() || e.mods.isAltDown())
    {
        const float dv = (std::abs (d.deltaX) > std::abs (d.deltaY) ? d.deltaX : d.deltaY) * 500.0f;
        offset += e.mods.isShiftDown() ? juce::Point<float> (dv, 0.0f) : juce::Point<float> (0.0f, dv);
        repaint();
        return;
    }
    const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
    zoomAround (e.position, std::pow (1.15f, dy * (d.isSmooth ? 6.0f : 4.0f)));
}

void GridCanvas::mouseMagnify (const juce::MouseEvent& e, float s) { zoomAround (e.position, s); }

bool GridCanvas::keyPressed (const juce::KeyPress& k)
{
    const auto m = k.getModifiers();
    if (! m.isAnyModifierKeyDown() && (k.getKeyCode() == 'M' || k.getKeyCode() == 'm')) { showMinimap = ! showMinimap; if (onMinimapToggled) onMinimapToggled(); repaint(); return true; }
    if (k.isKeyCode (juce::KeyPress::deleteKey) || k.isKeyCode (juce::KeyPress::backspaceKey)) { deleteSelection(); return true; }
    if (m.isCommandDown() && k.getKeyCode() == 'D') { duplicateSelection(); return true; }
    if (m.isCommandDown() && k.getKeyCode() == 'G')
    {
        if (m.isShiftDown()) { for (int id : selectedIds()) { const auto* n = proc.patch.find (id); if (n && n->type == "group") ungroup (id); } }
        else groupSelection();
        return true;
    }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && level >= 0) { exitGroup(); return true; }
    if (m.isCommandDown() && k.getKeyCode() == 'C') { copySelection(); return true; }
    if (m.isCommandDown() && k.getKeyCode() == 'V') { paste(); return true; }
    if (m.isCommandDown() && k.getKeyCode() == 'A') { selectAll(); return true; }
    if (m.isCommandDown() && k.getKeyCode() == 'Z') { if (m.isShiftDown() ? proc.redo() : proc.undo()) structureChanged(); return true; }
    if (m.isCommandDown() && k.getKeyCode() == 'Y') { if (proc.redo()) structureChanged(); return true; }
    if (k.getKeyCode() == 'F' && ! m.isAnyModifierKeyDown()) { frameAll(); return true; }
    if (k.isKeyCode (juce::KeyPress::tabKey) || k.isKeyCode (juce::KeyPress::spaceKey) || (m.isCommandDown() && k.getKeyCode() == 'F'))
    {
        auto mp = getMouseXYRelative().toFloat();
        if (! getLocalBounds().toFloat().contains (mp)) mp = getLocalBounds().getCentre().toFloat();
        showAddMenu (toWorld (mp));
        return true;
    }
    if (k.getTextCharacter() == '+' || k.getTextCharacter() == '=') { zoomAround (getLocalBounds().getCentre().toFloat(), 1.15f); return true; }
    if (k.getTextCharacter() == '-') { zoomAround (getLocalBounds().getCentre().toFloat(), 1.0f / 1.15f); return true; }
    return false;
}

//------------------------------------------------------------------------------
void GridCanvas::showAddMenu (juce::Point<float> world, int fromNode, int fromPort, bool fromOutput)
{
    std::vector<QuickAdd::Item> items;
    sg::SigType want = sg::SigType::Audio;
    juce::String title = "Add module";
    bool filter = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* fn = proc.patch.find (fromNode))
        {
            filter = true;
            const auto& ps = fromOutput ? fn->node->spec.outs[(size_t) fromPort] : fn->node->spec.ins[(size_t) fromPort];
            want = ps.type;
            title = "Add & connect to " + juce::String (fn->node->spec.name) + " / " + juce::String (ps.name);
        }
    }
    for (auto& t : sg::Registry::get().all())
    {
        const auto& sp = t->spec;
        if (sp.hidden) continue;
        QuickAdd::Item it;
        it.name = sp.name; it.id = sp.id; it.cat = (int) sp.cat;
        it.help = sp.help;
        it.sub = sg::categoryName (sp.cat);
        if (filter)
        {
            const auto& ports = fromOutput ? sp.ins : sp.outs;
            if (ports.empty()) continue;
            it.fit = sg::compat::moduleFit (sp, want, fromOutput);          // v37: graded fit (native / audio-rate mod / possible)
            it.compatible = it.fit >= sg::compat::kCompatible;
        }
        items.push_back (it);
    }
    for (auto& d : sghost::PluginHost::get().known.getTypes())
    {
        QuickAdd::Item it;
        it.name = d.name; it.id = "plugin:" + d.createIdentifierString(); it.cat = (int) sg::Category::Plugin; it.plugin = true;
        it.sub = d.manufacturerName + (d.isInstrument ? "  -  instrument" : "  -  effect") + "  -  " + d.pluginFormatName;
        it.help = d.descriptiveName.isNotEmpty() ? d.descriptiveName : (d.name + " by " + d.manufacturerName + "  (" + d.fileOrIdentifier + ")");
        items.push_back (it);
    }
    // v16.13: your saved scripts / C++ modules (in their categories) and Macros
    quick.userCats.clear();
    {
        std::map<juce::String, int> userIds;
        auto userCat = [&] (const juce::String& name)
        {
            for (int c = 0; c < (int) sg::Category::NumCategories; ++c) if (name.equalsIgnoreCase (sg::categoryName ((sg::Category) c))) return c;
            auto it = userIds.find (name);
            if (it != userIds.end()) return it->second;
            const int id = QuickAdd::kUserCat + (int) userIds.size();
            userIds[name] = id; quick.userCats[id] = name;
            return id;
        };
        userCat ("My Code");
        for (auto& f : codelib::list())
        {
            const bool cpp = codelib::isCppFile (f);
            QuickAdd::Item it;
            it.name = f.getFileNameWithoutExtension(); it.id = "sgcode:" + f.getFullPathName();
            it.cat = userCat (codelib::categoryOf (f));
            it.sub = juce::String (cpp ? "your C++ module" : "your script") + "  -  " + codelib::categoryOf (f);
            it.help = (cpp ? "Your C++ module, saved in " : "Your script, saved in ") + f.getFullPathName();
            if (filter) it.compatible = true;
            items.push_back (it);
        }
        if (! filter)
            for (auto& f : juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid").getChildFile ("Macros").findChildFiles (juce::File::findFiles, false, "*.sgmacro"))
            {
                QuickAdd::Item it;
                it.name = f.getFileNameWithoutExtension(); it.id = "sgmacro:" + f.getFullPathName();
                it.cat = userCat ("My Macros"); it.sub = "your Macro"; it.help = "Saved Macro: " + f.getFullPathName();
                items.push_back (it);
            }
        if (userIds.count ("My Code") && ! std::any_of (items.begin(), items.end(), [&] (const QuickAdd::Item& i) { return i.cat == userIds["My Code"]; }))
            quick.userCats.erase (userIds["My Code"]);
    }
    juce::Component::SafePointer<GridCanvas> safe (this);
    quick.onPick = [safe, world, fromNode, fromPort, fromOutput] (const QuickAdd::Item& it)
    {
        if (safe == nullptr) return;
        safe->grabKeyboardFocus();
        int id = -1;
        if (it.id.startsWith ("sgcode:")) id = safe->insertCodeFile (juce::File (it.id.fromFirstOccurrenceOf ("sgcode:", false, false)), world);
        else if (it.id.startsWith ("sgmacro:")) id = safe->insertMacroFile (juce::File (it.id.fromFirstOccurrenceOf ("sgmacro:", false, false)), world);
        else if (it.plugin)
        {
            if (auto* d = sghost::PluginHost::get().findByIdentifier (it.id.fromFirstOccurrenceOf ("plugin:", false, false)))
                id = safe->addPluginDescription (*d, world);
        }
        else id = safe->addModule (it.id.toStdString(), world);
        if (id >= 0 && fromNode >= 0) { safe->connectNew (id, fromNode, fromPort, fromOutput); safe->edited (true); }
    };
    quick.open (std::move (items), toScreen (world).toInt(), title);
}

void GridCanvas::showCableMenu (int ci)
{
    juce::PopupMenu m;
    m.addItem (1, "Delete cable");
    m.addItem (2, "Probe this signal");
    juce::Component::SafePointer<GridCanvas> safe (this);
    sg::Cable c;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (ci < 0 || ci >= (int) proc.patch.cables.size()) return;
        c = proc.patch.cables[(size_t) ci];
    }
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, c] (int r)
    {
        if (safe == nullptr) return;
        if (r == 1)
        {
            safe->proc.pushUndo ("delete cable");
            const juce::ScopedLock sl (safe->proc.patchLock);
            safe->proc.patch.disconnect (c);
            safe->edited (true);
        }
        else if (r == 2) { safe->probeNode = c.srcNode; safe->probePort = c.srcPort; if (safe->onProbe) safe->onProbe (c.srcNode, c.srcPort); }
    });
}

// v29.23: switching a Universal module's engine (was inline in the node menu; now also used by the face's mode menu)
void GridCanvas::switchUniversalEngine (int nodeId, const std::string& target)
{
    GridCanvas* safe = this;
    auto& pr = proc;
            const juce::ScopedLock lock (pr.patchLock);
            auto* nn = pr.patch.find (nodeId);
            if (!nn) return;
            if (nn->type == target) return;
            const auto* from = sg::Registry::get().find (nn->type);
            const auto* to = sg::Registry::get().find (target);
            if (!from || !to || from->universalFamily.empty() || from->universalFamily != to->universalFamily) return;
            // Custom panel bindings are index-based; keep their existing safety guard.
            if (!pr.patch.panelData.empty())
            {
                if (safe->onStatus) safe->onStatus ("Engine change requires removing custom panel bindings first.");
                return;
            }
            auto fresh = sg::Registry::get().create (target);
            if (!fresh) return;
            const auto& oldSpec = nn->node->spec;
            const auto& newSpec = fresh->spec;
            auto portIndex = [] (const auto& oldPorts, const auto& newPorts, int i)
            {
                if (i < 0 || i >= (int) oldPorts.size()) return -1;
                const auto& old = oldPorts[(size_t) i];
                for (int j = 0; j < (int) newPorts.size(); ++j)
                    if (newPorts[(size_t) j].name == old.name && newPorts[(size_t) j].type == old.type) return j;
                return -1;
            };
            // Store dormant connections in the existing per-engine XML snapshot.
            sg::Patch snapshot;
            snapshot.nodes.push_back (*nn);
            snapshot.nodes.back().universalStates.clear();
            auto state = sgio::nodesToXml (snapshot, {nodeId});
            auto cables = pr.patch.cables;
            cables.clear();
            for (auto c : pr.patch.cables)
            {
                const auto original = c;
                if (c.srcNode == nodeId) c.srcPort = portIndex (oldSpec.outs, newSpec.outs, c.srcPort);
                if (c.dstNode == nodeId) c.dstPort = portIndex (oldSpec.ins, newSpec.ins, c.dstPort);
                if (c.srcPort >= 0 && c.dstPort >= 0) { cables.push_back (c); continue; }
                const auto* src = pr.patch.find (original.srcNode);
                const auto* dst = pr.patch.find (original.dstNode);
                if (!src || !dst || !src->node || !dst->node) continue;
                if (original.srcPort < 0 || original.dstPort < 0 || original.srcPort >= (int) src->node->spec.outs.size() || original.dstPort >= (int) dst->node->spec.ins.size()) continue;
                auto* e = state->createNewChildElement ("DormantCable");
                e->setAttribute ("owner", nodeId);
                e->setAttribute ("sn", juce::String (src->node->spec.outs[(size_t) original.srcPort].name));
                e->setAttribute ("dn", juce::String (dst->node->spec.ins[(size_t) original.dstPort].name));
                e->setAttribute ("s", original.srcNode); e->setAttribute ("d", original.dstNode);
                e->setAttribute ("sp", original.srcPort); e->setAttribute ("dp", original.dstPort);
                e->setAttribute ("st", juce::String (src->type)); e->setAttribute ("dt", juce::String (dst->type));
            }
            auto macros = pr.patch.macroMaps;
            auto ccs = pr.patch.ccMaps;
            macros.erase (std::remove_if (macros.begin(), macros.end(), [&] (const auto& m) {
                if (m.node != nodeId) return false;
                auto* e = state->createNewChildElement ("DormantMacro");
                e->setAttribute ("macro", m.macro); e->setAttribute ("param", m.param);
                e->setAttribute ("lo", m.lo); e->setAttribute ("hi", m.hi); return true;
            }), macros.end());
            ccs.erase (std::remove_if (ccs.begin(), ccs.end(), [&] (const auto& m) {
                if (m.node != nodeId) return false;
                auto* e = state->createNewChildElement ("DormantCC");
                e->setAttribute ("cc", m.cc); e->setAttribute ("channel", m.channel); e->setAttribute ("param", m.param);
                e->setAttribute ("lo", m.lo); e->setAttribute ("hi", m.hi); return true;
            }), ccs.end());
            auto saved = state->toString().toStdString();
            std::vector<int> restoredIns, restoredLocks;
            if (auto it = nn->universalStates.find (target); it != nn->universalStates.end())
            {
                auto xml = juce::parseXML (juce::String (it->second));
                if (!xml) return;
                sg::Patch temp;
                auto ids = sgio::pasteNodes (*xml, temp, 0, 0);
                if (ids.size() != 1) return;
                auto* restored = temp.find (ids.front());
                if (!restored || restored->type != target || !restored->node) return;
                for (int i = 0; i < fresh->numParams(); ++i) fresh->setParam (i, restored->node->p (i));
                for (int i = 0; i < restored->node->numInputStates(); ++i)
                    if (restored->node->inAmountUsed (i)) fresh->setInAmount (i, restored->node->inAmount (i));
                sg::ExtraData extra;
                restored->node->saveExtra (extra);
                fresh->loadExtra (extra);
                fresh->snapSmoothing();
                restoredIns = restored->shownIns;
                restoredLocks = restored->lockedParams;
                for (auto* e : xml->getChildWithTagNameIterator ("DormantCable"))
                {
                    sg::Cable c { e->getIntAttribute ("s"), e->getIntAttribute ("sp", -1), e->getIntAttribute ("d"), e->getIntAttribute ("dp", -1) };
                    if (e->getIntAttribute ("owner", -1) != nodeId || (c.srcNode != nodeId && c.dstNode != nodeId)) continue;
                    const auto* src = pr.patch.find (c.srcNode); const auto* dst = pr.patch.find (c.dstNode);
                    if (!src || !dst || !src->node || !dst->node) continue;
                    if ((c.srcNode == nodeId ? target : src->type) != e->getStringAttribute ("st").toStdString() ||
                        (c.dstNode == nodeId ? target : dst->type) != e->getStringAttribute ("dt").toStdString()) continue;
                    const auto& outs = c.srcNode == nodeId ? newSpec.outs : src->node->spec.outs;
                    const auto& ins = c.dstNode == nodeId ? newSpec.ins : dst->node->spec.ins;
                    if (c.srcPort < 0 || c.dstPort < 0 || c.srcPort >= (int) outs.size() || c.dstPort >= (int) ins.size()) continue;
                    if (outs[(size_t) c.srcPort].name != e->getStringAttribute ("sn").toStdString() || ins[(size_t) c.dstPort].name != e->getStringAttribute ("dn").toStdString()) continue;
                    if (std::find (cables.begin(), cables.end(), c) == cables.end()) cables.push_back (c);
                }
                for (auto* e : xml->getChildWithTagNameIterator ("DormantMacro"))
                {
                    sg::MacroMap m { e->getIntAttribute ("macro", -1), nodeId, e->getIntAttribute ("param", -1), (float) e->getDoubleAttribute ("lo"), (float) e->getDoubleAttribute ("hi", 1) };
                    if (m.macro >= 0 && m.macro < sg::kNumMacros && m.param >= 0 && m.param < fresh->numParams() && std::isfinite (m.lo) && std::isfinite (m.hi)) macros.push_back (m);
                }
                for (auto* e : xml->getChildWithTagNameIterator ("DormantCC"))
                {
                    sg::CcMap m { e->getIntAttribute ("cc", -1), e->getIntAttribute ("channel", -1), nodeId, e->getIntAttribute ("param", -1), (float) e->getDoubleAttribute ("lo"), (float) e->getDoubleAttribute ("hi", 1) };
                    if (m.cc >= 0 && m.cc < 128 && m.channel >= -1 && m.channel < 16 && m.param >= 0 && m.param < fresh->numParams() && std::isfinite (m.lo) && std::isfinite (m.hi)) ccs.push_back (m);
                }

            }
            pr.pushUndo ("change universal engine");
            pr.engine.cancelMidiLearn();
            nn->universalStates[nn->type] = std::move (saved);
            nn->universalStates.erase (target);
            pr.patch.cables = std::move (cables);
            pr.patch.macroMaps = std::move (macros);
            pr.patch.ccMaps = std::move (ccs);
            fresh->bypassed.store (nn->node->bypassed.load());
            nn->type = target;
            nn->global = fresh->spec.forceGlobal || nn->global;
            nn->shownIns = std::move (restoredIns); nn->lockedParams = std::move (restoredLocks);
            nn->userW = nn->userH = 0;
            nn->node = std::shared_ptr<sg::Node> (std::move (fresh));
            safe->edited (true);
            safe->structureChanged();
            return;
        }

// V29.35: the engines of a Universal module as a menu. The filter and shaper families are long, so they are grouped by what the engines do.
// Fills ids with the engine of every item; item k has the menu id base + k.
static juce::PopupMenu universalEngineMenu (const std::string& family, const std::string& currentId, int base, std::vector<std::string>& ids)
{
    static const char* titles[] = { "Analog circuits", "Clean and EQ", "Resonators, combs and formants", "Phase", "Adaptive and experimental", "More" };
    static const std::map<std::string, int> groups = {
        { "svf", 0 }, { "ladder", 0 }, { "analog_filter", 0 }, { "ultimate_transistor", 0 }, { "ultimate_diodeLadder", 0 }, { "ultimate_otaCascade", 0 },
        { "ultimate_ota", 0 }, { "ultimate_cmos", 0 }, { "ultimate_sallen", 0 }, { "ultimate_dualSection", 0 }, { "ultimate_diode", 0 }, { "ultimate_thermalRC", 0 },
        { "ultimate_tube", 0 }, { "ultimate_optical", 0 }, { "ultimate_bridged", 0 }, { "wdf_rlc", 0 }, { "temporal_morph", 0 },
        { "svf_cqlf", 1 }, { "juce_tpt_filter", 1 }, { "onepole", 1 }, { "dc_block", 1 }, { "eq_band", 1 }, { "biquad", 1 }, { "pro_eq", 1 }, { "band_split", 1 },
        { "ms_band_split", 1 }, { "spectral_filter", 1 }, { "ultimate_twinT", 1 }, { "ultimate_ladderTap", 1 }, { "ultimate_cheby", 1 }, { "ultimate_fractional", 1 },
        { "ultimate_diffusive", 1 }, { "ultimate_memory", 1 }, { "ultimate_topology", 1 },
        { "comb", 2 }, { "formant", 2 }, { "fractal_resonance", 2 }, { "ultimate_twin", 2 }, { "ultimate_zplane", 2 }, { "ultimate_mobius", 2 }, { "ultimate_gravity", 2 },
        { "ultimate_organism", 2 }, { "ultimate_elastic", 2 }, { "ultimate_combBank", 2 }, { "ultimate_resonantFIR", 2 },
        { "allpass", 3 }, { "phase_dimension", 3 }, { "ultimate_dispersion", 3 }, { "ultimate_interference", 3 }, { "ultimate_stateMorph", 3 }, { "ultimate_lattice", 3 },
        { "ultimate_fractal", 4 }, { "ultimate_attractor", 4 }, { "ultimate_diffusion", 4 }, { "ultimate_cellular", 4 }, { "ultimate_ecosystem", 4 },
        { "ultimate_morphogenic", 4 }, { "ultimate_median", 4 }, { "ultimate_wavelet", 4 }, { "ultimate_prediction", 4 } };
    // V29.36: the shapers
    static const char* shaperTitles[] = { "Distortion and circuits", "Saturation models", "Folding", "Rectify, harmonics and digital", "Rhythm", "More" };
    static const std::map<std::string, int> shapers = {
        { "distortion", 0 }, { "circuit_dist", 0 }, { "waveshaper", 0 }, { "shape_filter", 0 }, { "wavefolder", 2 }, { "distortion_model_22", 2 }, { "distortion_model_23", 2 },
        { "distortion_model_24", 2 }, { "distortion_model_25", 2 }, { "distortion_model_26", 2 }, { "rectifier", 3 }, { "chebyshev", 3 }, { "bitcrush", 3 }, { "distortion_model_19", 3 },
        { "distortion_model_20", 3 }, { "distortion_model_21", 3 }, { "volume_shaper", 4 } };
    const bool shaper = family == "universal_distortion_all", grouped = shaper || family == "universal_filter";
    juce::PopupMenu menu, sub[6]; bool ticked[6] {};
    for (const auto& t : sg::Registry::get().all())
    {
        if (t->universalFamily != family) continue;
        const auto* native = sg::Registry::get().find (t->nativeEngine);
        if (native == nullptr) continue;
        ids.push_back (t->spec.id);
        const bool on = t->spec.id == currentId;
        const auto& map = shaper ? shapers : groups;
        const auto g = map.find (t->nativeEngine);
        const int k = g != map.end() ? g->second : shaper && t->nativeEngine.rfind ("distortion_model_", 0) == 0 ? 1 : 5;
        (grouped ? sub[k] : menu).addItem (base + (int) ids.size() - 1, native->spec.name, true, on);
        ticked[k] |= on;
    }
    if (grouped)
        for (int k = 0; k < 6; ++k) if (sub[k].getNumItems() > 0) menu.addSubMenu (shaper ? shaperTitles[k] : titles[k], sub[k], true, nullptr, ticked[k]);
    return menu;
}

void GridCanvas::stepUniversalEngine (int nodeId, int dir)
{
    std::string target;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return;
        const auto* cur = sg::Registry::get().find (n->type);
        if (cur == nullptr || cur->universalFamily.empty()) return;
        std::vector<std::string> fam;
        for (const auto& t : sg::Registry::get().all()) if (t->universalFamily == cur->universalFamily && sg::Registry::get().find (t->nativeEngine)) fam.push_back (t->spec.id);
        if (fam.size() < 2) return;
        int at = 0; for (int i = 0; i < (int) fam.size(); ++i) if (fam[(size_t) i] == n->type) at = i;
        target = fam[(size_t) ((at + dir + (int) fam.size()) % (int) fam.size())];
    }
    switchUniversalEngine (nodeId, target);
    repaint();
}

void GridCanvas::showChoiceMenu (int nodeId, int param)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (! n) return;
    const auto& ps = n->node->spec.params[(size_t) param];
    juce::PopupMenu m;
    const int cur = n->node->pi (param);
    for (int i = 0; i < (int) ps.choices.size(); ++i) m.addItem (i + 1, ps.choices[(size_t) i], true, i == cur);
    // v29.23: Universal modules list every engine of their family right here (before: only in the right-click menu)
    std::vector<std::string> engines;
    if (const auto* current = sg::Registry::get().find (n->type); current && ! current->universalFamily.empty())
    {
        const auto em = universalEngineMenu (current->universalFamily, n->type, 50000, engines);
        m.addSeparator();
        m.addSubMenu ("Engine (" + juce::String ((int) engines.size()) + ")", em);
    }
    juce::Component::SafePointer<GridCanvas> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, nodeId, param, engines] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        if (r >= 50000 && r - 50000 < (int) engines.size()) { safe->switchUniversalEngine (nodeId, engines[(size_t) (r - 50000)]); return; }
        safe->proc.pushUndo ("choice");
        const juce::ScopedLock sl2 (safe->proc.patchLock);
        if (auto* nn = safe->proc.patch.find (nodeId)) nn->node->setParam (param, (float) (r - 1));
        safe->repaint();
        if (safe->onSelectionChanged) safe->onSelectionChanged (safe->primary);
    });
}

void GridCanvas::showNodeMenu (int nodeId)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (! n) return;
    const auto& sp = n->node->spec;
    juce::PopupMenu m;
    m.addSectionHeader (sp.name);
    std::vector<std::string> universalChoices;
    if (const auto* current = sg::Registry::get().find (n->type); current && !current->universalFamily.empty())
    {
        m.addSubMenu ("Synthesis / DSP engine", universalEngineMenu (current->universalFamily, n->type, 60000, universalChoices));
    }
    m.addItem (1, "Per-voice (poly)", ! sp.forceGlobal, ! n->global);
    m.addItem (2, "Post-voice (mono / global)", true, n->global);
    m.addSeparator();
    juce::PopupMenu probeOut, probeIn;
    for (int i = 0; i < (int) sp.outs.size(); ++i) probeOut.addItem (100 + i, sp.outs[(size_t) i].name);
    for (int i = 0; i < (int) sp.ins.size(); ++i)
    {
        const bool used = std::any_of (proc.patch.cables.begin(), proc.patch.cables.end(), [&] (const sg::Cable& c) { return c.dstNode == n->id && c.dstPort == i; });
        if (sp.ins[(size_t) i].autoMod && ! used) continue;          // unused knob inputs: nothing to probe
        probeIn.addItem (200 + i, sp.ins[(size_t) i].name);
    }
    if (probeOut.getNumItems()) m.addSubMenu ("Probe output", probeOut);
    if (probeIn.getNumItems()) m.addSubMenu ("Probe input", probeIn);
    const bool isPlugin = sp.id == "vst_plugin";
    if (isPlugin) { m.addItem (9, "Plugin: load / map parameters..."); m.addItem (3, "Open plugin window"); }
    else if (! sp.editor.empty()) m.addItem (3, sp.id == "script" || sp.id == "cpp_code" ? "Edit code..." : "Open editor...");
    if (sp.id != "script" && sp.id != "cpp_code" && ! isPlugin && ! sp.isAudioOut)
    {
        m.addItem (20, "Open as Script draft...");
        m.addItem (21, "View / edit C++ source...");
    }
    if (sp.id == "trance_gate")
    {
        juce::PopupMenu pats;
        const char* names[] = { "Classic trance", "Offbeat pump", "Straight 16ths", "Dotted", "Half-time", "Stutter", "Euclid 5 / 16", "Euclid 7 / 16",
                                "Random", "All on", "Invert", "Shift left", "Shift right" };
        for (int i = 0; i < 13; ++i) pats.addItem (300 + i, names[i]);
        m.addSubMenu ("Pattern", pats);
    }
    if (sp.id != "group" && sp.id != "group_in" && sp.id != "group_out" && ! sp.isAudioOut)
        m.addItem (60, "Bypass", true, n->node->bypassed.load());
    {
        // every knob can take a modulation cable: pick which inputs the module shows (or drop a cable on a knob)
        juce::PopupMenu mods;
        int count = 0;
        for (int i = 0; i < (int) sp.ins.size(); ++i)
        {
            if (! sp.ins[(size_t) i].autoMod) continue;
            const bool used = std::any_of (proc.patch.cables.begin(), proc.patch.cables.end(), [&] (const sg::Cable& c) { return c.dstNode == n->id && c.dstPort == i; });
            const bool shown = used || std::find (n->shownIns.begin(), n->shownIns.end(), i) != n->shownIns.end();
            mods.addItem (400 + i, sp.ins[(size_t) i].name + (used ? "  (connected)" : ""), ! used, shown);
            ++count;
        }
        if (count > 0)
        {
            mods.addSeparator();
            mods.addItem (398, "Show all");
            mods.addItem (399, "Hide the unused ones");
            m.addSubMenu ("Mod inputs (" + juce::String (count) + " knobs)", mods);
        }
    }
    if (sp.id == "cpp_code")
        if (auto* cn = dynamic_cast<sg::CppCodeNode*> (n->node.get()))
            if (auto mod = cn->getModule(); mod && mod->crashed())
                m.addItem (61, "Restart crashed C++ module");
    m.addItem (4, "Rename...");
    m.addSeparator();
    m.addItem (40, "Group into Macro\tCtrl+G");
    if (sp.id == "group")
    {
        m.addItem (41, "Open Macro\tdouble-click");
        m.addItem (42, "Ungroup Macro\tCtrl+Shift+G");
        m.addItem (43, "Save Macro to library...");
    }
    if (sp.id == "karplus") m.addItem (77, "Match sample...");
    if (sp.id == "morph_engine")                                         // v29.17 Morph Engine sources
    {
        juce::PopupMenu w;
        const char* wn[8] = { "Saw", "Square", "Triangle", "Sine", "Organ", "Bell (inharmonic)", "Vowel A", "Vowel O" };
        for (int q = 0; q < 8; ++q) w.addItem (80 + q, wn[q]);
        m.addItem (78, "Add source from audio (resynthesis)...");
        m.addSubMenu ("Add waveform source", w);
        juce::PopupMenu rm;
        if (auto* me = dynamic_cast<sg::MorphEngineNode*> (n->node.get()))
        {
            const auto names = me->sourceNames();
            for (int q = 0; q < (int) names.size() && q < 100; ++q) rm.addItem (100 + q, juce::String (q + 1) + ": " + juce::String (names[(size_t) q]));
        }
        m.addSubMenu ("Remove source", rm);
    }          // v29.15: fit Damping / Burst / Decay / Brightness to a recording
    m.addItem (5, "Duplicate", true);
    m.addItem (6, "Disconnect all");
    m.addItem (7, "Delete");
    m.addSeparator();
    m.addItem (8, "Help");
    juce::Component::SafePointer<GridCanvas> safe (this);
    const juce::String help = juce::String (sp.name) + "\n\n" + juce::String (sp.help);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, nodeId, help, universalChoices] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        auto& pr = safe->proc;
        if (r >= 60000 && r - 60000 < (int) universalChoices.size())
        {
            safe->switchUniversalEngine (nodeId, universalChoices[(size_t) (r - 60000)]);
            return;
        }
        if (r == 1 || r == 2)
        {
            pr.pushUndo ("domain");
            const juce::ScopedLock sl2 (pr.patchLock);
            for (int id : safe->selected) if (auto* nn = pr.patch.find (id)) if (! nn->node->spec.forceGlobal) nn->global = (r == 2);
            safe->edited (true);
        }
        else if (r == 60) safe->toggleBypass (nodeId);
        else if (r >= 398 && r < 400 + 64)
        {
            safe->proc.pushUndo ("mod inputs");
            {
                const juce::ScopedLock sl (safe->proc.patchLock);
                if (auto* nn = safe->proc.patch.find (nodeId))
                {
                    auto& v = nn->shownIns;
                    if (r == 398) { v.clear(); for (int i = 0; i < (int) nn->node->spec.ins.size(); ++i) if (nn->node->spec.ins[(size_t) i].autoMod) v.push_back (i); }
                    else if (r == 399) v.clear();
                    else
                    {
                        const int port = r - 400;
                        auto it = std::find (v.begin(), v.end(), port);
                        if (it != v.end()) v.erase (it); else v.push_back (port);
                    }
                }
            }
            ++safe->proc.patchVersion;
            safe->structureChanged();
        }
        else if (r == 61) safe->restartCrashedCpp (nodeId);
        else if (r >= 100 && r < 200) { safe->probeNode = nodeId; safe->probePort = r - 100; if (safe->onProbe) safe->onProbe (nodeId, r - 100); }
        else if (r >= 200 && r < 300) { safe->probeNode = nodeId; safe->probePort = -1 - (r - 200); if (safe->onProbe) safe->onProbe (nodeId, -1 - (r - 200)); }
        else if (r == 3) { if (safe->onOpenEditor) safe->onOpenEditor (nodeId); }
        else if (r == 4) safe->startRename (nodeId);       // v16.10: inline, prefilled with the current name
        else if (r == 4000)
        {
            auto* aw = new juce::AlertWindow ("Rename module", "Label shown in the node header:", juce::MessageBoxIconType::NoIcon);
            aw->addTextEditor ("label", "");
            aw->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
            aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            aw->enterModalState (true, juce::ModalCallbackFunction::create ([safe, nodeId, aw] (int res)
            {
                if (safe == nullptr || res != 1) return;
                const juce::ScopedLock sl3 (safe->proc.patchLock);
                if (auto* nn = safe->proc.patch.find (nodeId)) nn->label = aw->getTextEditorContents ("label").toStdString();
                safe->edited (true);      // renaming a Macro port renames the Macro's port
            }), true);
        }
        else if (r == 5) safe->duplicateSelection();
        else if (r == 78 || (r >= 80 && r < 88) || (r >= 100 && r < 200))
        {   // v29.17 Morph Engine sources
            sg::MorphEngineNode* me = nullptr;
            { const juce::ScopedLock sl (safe->proc.patchLock); if (auto* nn = safe->proc.patch.find (nodeId)) me = dynamic_cast<sg::MorphEngineNode*> (nn->node.get()); }
            if (me == nullptr) return;
            if (r >= 80 && r < 88) { static const char* wn[8] = { "Saw", "Square", "Triangle", "Sine", "Organ", "Bell", "Vowel A", "Vowel O" }; me->addSource (sg::morph::waveSource (r - 80, wn[r - 80])); safe->edited (false); }
            else if (r >= 100) { me->removeSource (r - 100); safe->edited (false); }
            else
            {
                safe->pluginChooser = std::make_unique<juce::FileChooser> ("Add a Morph Engine source", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
                safe->pluginChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe, me] (const juce::FileChooser& fc)
                {
                    const auto f = fc.getResult();
                    if (safe == nullptr || ! f.existsAsFile()) return;
                    auto a = sgui::loadAudioFile (f, 30.0);
                    if (! a.ok || a.l.empty()) return;
                    std::vector<float> mono (a.l);
                    if (a.r.size() == a.l.size()) for (size_t i = 0; i < mono.size(); ++i) mono[i] = 0.5f * (a.l[i] + a.r[i]);
                    me->addAudioSourceAsync (std::move (mono), a.sampleRate, f.getFileNameWithoutExtension().toStdString());
                });
            }
        }
        else if (r == 77)
        {   // v29.15 Pluck: "Match sample..." - analysis by synthesis on a worker thread, applied as one undo step
            safe->pluginChooser = std::make_unique<juce::FileChooser> ("Match the Pluck to a recording", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
            safe->pluginChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe, nodeId] (const juce::FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (safe == nullptr || ! f.existsAsFile()) return;
                auto a = sgui::loadAudioFile (f, 10.0);
                if (! a.ok || a.l.empty()) return;
                std::vector<float> mono (a.l);
                if (a.r.size() == a.l.size()) for (size_t i = 0; i < mono.size(); ++i) mono[i] = 0.5f * (a.l[i] + a.r[i]);
                const float rate = a.sampleRate;
                std::thread ([safe, nodeId, mono = std::move (mono), rate]
                {
                    const auto res = sg::pluckmatch::match (mono.data(), (int) mono.size(), rate);
                    juce::MessageManager::callAsync ([safe, nodeId, res]
                    {
                        if (safe == nullptr) return;
                        if (! res.ok) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Match sample", "No clear pitched pluck found in this recording."); return; }
                        safe->proc.pushUndo ("match sample");
                        {
                            const juce::ScopedLock sl (safe->proc.patchLock);
                            if (auto* nn = safe->proc.patch.find (nodeId))
                            {
                                auto* nd = nn->node.get();
                                auto set = [nd] (const char* nm, float v) { for (int i = 0; i < nd->numParams(); ++i) if (nd->spec.params[(size_t) i].name == nm) nd->setParam (i, v); };
                                set ("Damping", res.damping); set ("Burst", res.burstMs); set ("Decay", res.decayS); set ("Brightness", res.brightness); set ("Fine", res.cents);
                                set ("Pick Position", res.pick); set ("Strike", res.strike); set ("Exact Tuning", 1.0f);
                            }
                        }
                        safe->edited (true);
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Match sample",
                            "Matched: note " + juce::MidiMessage::getMidiNoteName (res.note, true, true, 4) + juce::String::formatted (" %+.0f ct", res.cents)
                            + juce::String::formatted ("\nDamping %.2f, Burst %.1f ms, Decay %.2f s, Brightness %.2f, Pick %.2f, Strike %.2f\n"
                                                         "Decay / Damping fitted to the RT60 of %d harmonics (error %.2f). Fine is set to the recording's cents; play the shown note for its pitch.",
                                                       res.damping, res.burstMs, res.decayS, res.brightness, res.pick, res.strike, res.harmonicsMeasured, res.rtErr));
                    });
                }).detach();
            });
        }
        else if (r == 6)
        {
            pr.pushUndo ("disconnect");
            const juce::ScopedLock sl2 (pr.patchLock);
            auto& cs = pr.patch.cables;
            cs.erase (std::remove_if (cs.begin(), cs.end(), [nodeId] (const sg::Cable& c) { return c.srcNode == nodeId || c.dstNode == nodeId; }), cs.end());
            safe->edited (true);
        }
        else if (r == 7) safe->deleteSelection();
        else if (r == 40) safe->groupSelection();
        else if (r == 41) safe->enterGroup (nodeId);
        else if (r == 42) safe->ungroup (nodeId);
        else if (r == 43)
        {
            juce::String nm;
            { const juce::ScopedLock sl3 (pr.patchLock); if (auto* nn = pr.patch.find (nodeId)) nm = nn->label.empty() ? juce::String ("Macro") : juce::String (nn->label); }
            if (safe->saveMacroToLibrary (nodeId, nm) && safe->onStatus) safe->onStatus ("Saved '" + nm + "' to My Macros (module browser)");
        }
        else if (r == 9) safe->showPluginMenu (nodeId);
        else if (r == 8) juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Module help", help);
        else if (r == 20 || r == 21) { if (safe->onEditCode) safe->onEditCode (nodeId, r - 20); }
        else if (r >= 300 && r < 320)
        {
            pr.pushUndo ("pattern");
            const juce::ScopedLock sl2 (pr.patchLock);
            auto* nn = pr.patch.find (nodeId);
            if (nn == nullptr) return;
            auto* nd = nn->node.get();
            const int steps = juce::jlimit (1, sg::kTranceMaxSteps, nd->pi (0));
            float v[sg::kTranceMaxSteps];
            for (int k = 0; k < sg::kTranceMaxSteps; ++k) v[k] = nd->p (sg::kTranceFirstStep + k);
            juce::Random rnd;
            auto euclid = [&] (int hits) { for (int k = 0; k < sg::kTranceMaxSteps; ++k) v[k] = ((k % 16) * hits) % 16 < hits ? 1.0f : 0.0f; };
            static const float classic[16] = { 1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1 };
            switch (r - 300)
            {
                case 0: for (int k = 0; k < sg::kTranceMaxSteps; ++k) v[k] = classic[k % 16]; break;
                case 1: for (int k = 0; k < sg::kTranceMaxSteps; ++k) v[k] = (k % 4 == 0) ? 0.0f : (k % 4 == 2 ? 1.0f : 0.6f); break;
                case 2: for (int k = 0; k < sg::kTranceMaxSteps; ++k) v[k] = 1.0f; nd->setParam (3, 0.5f); break;
                case 3: for (int k = 0; k < sg::kTranceMaxSteps; ++k) v[k] = (k % 3 == 0) ? 1.0f : 0.0f; break;
                case 4: for (int k = 0; k < sg::kTranceMaxSteps; ++k) v[k] = (k % 8 < 3) ? 1.0f : (k % 8 == 6 ? 0.7f : 0.0f); break;
                case 5: for (int k = 0; k < sg::kTranceMaxSteps; ++k) v[k] = (k % 16 >= 12) ? (k % 2 ? 0.0f : 1.0f) : (k % 4 == 0 ? 1.0f : 0.0f); break;
                case 6: euclid (5); break;
                case 7: euclid (7); break;
                case 8: for (auto& x : v) x = rnd.nextFloat() < 0.6f ? (rnd.nextFloat() < 0.3f ? 0.6f : 1.0f) : 0.0f; break;
                case 9: for (auto& x : v) x = 1.0f; break;
                case 10: for (auto& x : v) x = 1.0f - x; break;
                case 11: { const float f = v[0]; for (int k = 0; k < steps - 1; ++k) v[k] = v[k + 1]; v[steps - 1] = f; break; }
                case 12: { const float l = v[steps - 1]; for (int k = steps - 1; k > 0; --k) v[k] = v[k - 1]; v[0] = l; break; }
                default: break;
            }
            for (int k = 0; k < sg::kTranceMaxSteps; ++k) nd->setParam (sg::kTranceFirstStep + k, v[k]);
            safe->repaint();
        }
    });
}

//------------------------------------------------------------------------------
bool GridCanvas::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (isAudioFile (f) || isImageFile (f) || sghost::PluginHost::isPluginFile (f) || isMidiFile (f) || isNeuralModelFile (f)) return true;
    return false;
}

void GridCanvas::fileDragMove (const juce::StringArray& files, int x, int y)
{
    int target = -1;
    bool audio = false, image = false; for (auto& f : files) { audio |= isAudioFile (f); image |= isImageFile (f); }
    if (audio || image)
    {
        const auto h = hitTest (toWorld ({ (float) x, (float) y }));
        bool rxTarget = false;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (h.node)) rxTarget = n->node->spec.id == "resynth_x" || n->node->spec.id == "ml_osc";
        }
        if (h.node >= 0 && (rxTarget || (audio && nodeAcceptsAudio (proc, h.node)))) target = h.node;
    }
    if (target != fileDropNode) { fileDropNode = target; repaint(); }
}

void GridCanvas::filesDropped (const juce::StringArray& files, int x, int y)
{
    fileDropNode = -1;
    auto w = toWorld ({ (float) x, (float) y });
    auto h = hitTest (w);
    std::string targetType;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (h.node)) targetType = n->node->spec.id;
    }
    int last = -1;
    for (auto& path : files)
    {
        const juce::File f (path);
        if (sghost::PluginHost::isPluginFile (path))
        {
            // Drop a plugin onto the grid (or onto an existing plugin slot to replace it)
            last = targetType == "vst_plugin" && last < 0 ? h.node : -1;
            if (last >= 0)
            {
                juce::OwnedArray<juce::PluginDescription> found;
                if (sghost::PluginHost::get().describeFile (f, found)) addPluginDescription (*found[0], w, last);
            }
            else last = addPluginFile (f, w);
            w.y += 160.0f;
        }
        else if (isMidiFile (path))
        {
            int target = targetType == "sequencer" ? h.node : addModule ("sequencer", w);
            importMidiFileIntoNode (proc, target, f);
            last = target;
        }
        else if (isImageFile (path))
        {
            // v16.9: an image becomes a sound - onto a Resynth X, or a new one
            const bool isMlOsc = targetType == "ml_osc";
            int target = targetType == "resynth_x" || isMlOsc ? h.node : addModule ("resynth_x", w);
            loadIntoResynthX (proc, target, f, juce::ModifierKeys::getCurrentModifiers().isShiftDown() && (targetType == "resynth_x" || isMlOsc));
            last = target;
            if (onStatus) onStatus (juce::String (isMlOsc ? "Image loaded into ML Osc" : "Image loaded into Spectra X")
                                   + ": x = time, y = pitch, brightness = level, red / green = left / right");
            break;
        }
        else if (isNeuralModelFile (path))
        {
            // v44: a Neural Voice model -> the Pitch / Formant Shifter under the mouse, or a new Pitch Shifter
            int target = h.node;
            bool ok = false;
            { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (target)) ok = n->node->spec.id == "pitch_shifter" || n->node->spec.id == "formant_shifter" || n->node->spec.id == "neural_net"; }
            if (! ok) target = addModule ("pitch_shifter", w);
            const bool loaded = loadFileIntoNode (proc, target, f);
            if (onStatus) onStatus (lastAudioLoadInfo());
            (void) loaded;
            last = target;
            break;
        }
        else if (isAudioFile (path))
        {
            int target = h.node;
            bool isModelTarget = false;
            { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (target)) isModelTarget = n->node->spec.id == "resynth_x" || n->node->spec.id == "ml_osc"; }
            if (isModelTarget) loadIntoResynthX (proc, target, f, juce::ModifierKeys::getCurrentModifiers().isShiftDown());
            else
            {
                if (target < 0 || ! nodeAcceptsAudio (proc, target)) target = addModule ("sampler", w);
                if (loadFileIntoNode (proc, target, f) && onStatus) onStatus (lastAudioLoadInfo());
            }
            last = target;
            break;
        }
    }
    if (last >= 0) select (last);
    repaint();
}

//------------------------------------------------------------------------------
int GridCanvas::addPluginFile (const juce::File& f, juce::Point<float> world)
{
    juce::OwnedArray<juce::PluginDescription> found;
    if (! sghost::PluginHost::get().describeFile (f, found))
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Open Grid",
                                                "No VST3 plugin could be read from\n" + f.getFullPathName());
        return -1;
    }
    // prefer the first instrument if the bundle contains several
    const juce::PluginDescription* d = found[0];
    for (auto* x : found) if (x->isInstrument) { d = x; break; }
    return addPluginDescription (*d, world);
}

int GridCanvas::addPluginDescription (const juce::PluginDescription& d, juce::Point<float> world, int existingNode)
{
    int id = existingNode;
    if (id < 0) id = addModule ("vst_plugin", world);
    else proc.pushUndo ("replace plugin");
    std::shared_ptr<sg::Node> keep;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (id)) keep = n->node;
    }
    auto* hp = dynamic_cast<sghost::HostedPluginNode*> (keep.get());
    if (hp == nullptr) return id;
    juce::String err;
    if (! hp->loadPlugin (d, err))
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Open Grid", "Could not load " + d.name + ":\n" + err);
    else if (onStatus) onStatus ("Loaded " + d.name + " (" + d.manufacturerName + ") - double-click the module to open its window");
    edited (true);
    return id;
}

void GridCanvas::showPluginMenu (int nodeId)
{
    std::shared_ptr<sg::Node> keep;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) keep = n->node;
    }
    auto* hp = dynamic_cast<sghost::HostedPluginNode*> (keep.get());
    if (hp == nullptr) return;
    auto& host = sghost::PluginHost::get();
    juce::PopupMenu m, load;
    const auto types = host.known.getTypes();
    std::map<juce::String, juce::PopupMenu> byVendor;
    for (int i = 0; i < types.size(); ++i)
        byVendor[types[i].manufacturerName.isEmpty() ? juce::String ("Unknown") : types[i].manufacturerName]
            .addItem (1000 + i, types[i].name + (types[i].isInstrument ? "  (instrument)" : ""));
    for (auto& [v, sub] : byVendor) load.addSubMenu (v, sub);
    if (types.isEmpty()) load.addItem (-1, "No plugins scanned yet", false);
    m.addSectionHeader (hp->pluginName());
    m.addSubMenu ("Load plugin", load);
    m.addItem (2, "Browse for a .vst3 file...");
    m.addItem (3, host.isScanning() ? "Scanning... (" + host.getStatus() + ")" : juce::String ("Scan VST3 folders"), ! host.isScanning());
    m.addSeparator();
    m.addItem (4, "Open plugin window", hp->isLoaded());
    const auto names = hp->parameterNames();
    for (int slot = 0; slot < 4; ++slot)
    {
        juce::PopupMenu map;
        map.addItem (90000 + slot, "Not mapped", true, hp->pi (sghost::HostedPluginNode::pMap1 + slot) < 0);
        juce::PopupMenu* chunk = nullptr; juce::PopupMenu chunkMenu; int chunkStart = 0;
        for (int i = 0; i < names.size() && i < 4096; ++i)
        {
            if (names.size() > 64)
            {
                if (i % 64 == 0) { if (chunk) map.addSubMenu ("Params " + juce::String (chunkStart + 1) + "-" + juce::String (i), chunkMenu); chunkMenu = {}; chunk = &chunkMenu; chunkStart = i; }
                chunk->addItem (20000 + slot * 5000 + i, names[i], true, hp->pi (sghost::HostedPluginNode::pMap1 + slot) == i);
            }
            else map.addItem (20000 + slot * 5000 + i, names[i], true, hp->pi (sghost::HostedPluginNode::pMap1 + slot) == i);
        }
        if (chunk) map.addSubMenu ("Params " + juce::String (chunkStart + 1) + "-" + juce::String (names.size()), chunkMenu);
        m.addSubMenu ("Mod " + juce::String (slot + 1) + " > " + hp->mapName (slot), map, hp->isLoaded());
    }
    juce::Component::SafePointer<GridCanvas> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, nodeId, keep, types] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        auto* hp2 = dynamic_cast<sghost::HostedPluginNode*> (keep.get());
        if (r >= 1000 && r < 1000 + types.size()) { safe->addPluginDescription (types[r - 1000], {}, nodeId); return; }
        if (r == 2)
        {
            safe->pluginChooser = std::make_unique<juce::FileChooser> ("Load VST3 plugin", juce::File(), "*.vst3");
            safe->pluginChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectDirectories,
                                             [safe, nodeId] (const juce::FileChooser& fc)
            {
                if (safe == nullptr || fc.getResult() == juce::File()) return;
                juce::OwnedArray<juce::PluginDescription> found;
                if (sghost::PluginHost::get().describeFile (fc.getResult(), found)) safe->addPluginDescription (*found[0], {}, nodeId);
            });
            return;
        }
        if (r == 3) { sghost::PluginHost::get().scanFromUI ([safe] (const juce::String& t) { if (safe && safe->onStatus) safe->onStatus (t); }); return; }
        if (r == 4) { if (hp2) hp2->openEditorWindow(); return; }
        if (r >= 90000 && hp2) { hp2->setParam (sghost::HostedPluginNode::pMap1 + (r - 90000), -1.0f); return; }
        if (r >= 20000 && hp2)
        {
            const int slot = (r - 20000) / 5000, idx = (r - 20000) % 5000;
            safe->proc.pushUndo ("map");
            hp2->setParam (sghost::HostedPluginNode::pMap1 + slot, (float) idx);
            return;
        }

    });
}

bool GridCanvas::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString().startsWith ("sgmod:") || d.description.toString().startsWith ("sgplug:") || d.description.toString().startsWith ("sgmacro:")
        || d.description.toString().startsWith ("sgcode:");
}

void GridCanvas::itemDropped (const SourceDetails& d)
{
    const auto desc = d.description.toString();
    if (desc.startsWith ("sgcode:"))
    {
        insertCodeFile (juce::File (desc.fromFirstOccurrenceOf ("sgcode:", false, false)), toWorld (d.localPosition.toFloat()));
        return;
    }
    if (desc.startsWith ("sgmacro:"))
    {
        insertMacroFile (juce::File (desc.fromFirstOccurrenceOf ("sgmacro:", false, false)), toWorld (d.localPosition.toFloat()));
        return;
    }
    if (desc.startsWith ("sgplug:"))
    {
        // an installed plugin dragged from the browser becomes its own module
        if (auto* pd = sghost::PluginHost::get().findByIdentifier (desc.fromFirstOccurrenceOf ("sgplug:", false, false)))
        {
            const auto copy = *pd;
            addPluginDescription (copy, toWorld (d.localPosition.toFloat()));
        }
        return;
    }
    const auto type = desc.fromFirstOccurrenceOf ("sgmod:", false, false).toStdString();
    addModule (type, toWorld (d.localPosition.toFloat()));
}


//==============================================================================
// Macros (nested module groups)
void GridCanvas::enterGroup (int gid)
{
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* g = proc.patch.find (gid);
        if (g == nullptr || g->type != "group") return;
    }
    level = gid;
    selected.clear(); primary = -1;
    if (onSelectionChanged) onSelectionChanged (-1);
    setHoverTap (-1, 0, {}, {});
    frameAll();
    if (onStatus) onStatus ("Inside a Macro: add Macro In / Macro Out modules for its ports. Esc or the breadcrumb goes back up.");
}

void GridCanvas::exitGroup()
{
    if (level < 0) return;
    int up = -1;
    const int was = level;
    { const juce::ScopedLock sl (proc.patchLock); if (auto* g = proc.patch.find (level)) up = g->parent; }
    level = up;
    selected.clear(); selected.insert (was); primary = was;
    if (onSelectionChanged) onSelectionChanged (primary);
    frameAll();
}

int GridCanvas::groupSelection()
{
    std::vector<int> ids;
    {
        const juce::ScopedLock sl (proc.patchLock);
        for (int id : selected)
            if (auto* n = proc.patch.find (id))
                if (n->parent == level && ! (n->node && n->node->spec.isAudioOut)) ids.push_back (id);
    }
    if (ids.empty()) { if (onStatus) onStatus ("Select the modules to put into a Macro first"); return -1; }
    proc.pushUndo ("group");
    int gid = -1;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto& p = proc.patch;
        std::set<int> S (ids.begin(), ids.end());
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (int id : ids) { auto* n = p.find (id); minX = std::min (minX, n->x); minY = std::min (minY, n->y); maxX = std::max (maxX, n->x); maxY = std::max (maxY, n->y); }
        auto* g = p.add ("group", std::round ((minX + maxX) * 0.5f / 12.0f) * 12.0f, std::round ((minY + maxY) * 0.5f / 12.0f) * 12.0f);
        gid = g->id; g->parent = level; g->label = "Macro";
        for (int id : ids) p.find (id)->parent = gid;
        // crossing cables become Macro ports (one per distinct outside source / inside source)
        std::vector<sg::Cable> inbound, outbound;
        for (auto& c : p.cables)
        {
            const bool sIn = S.count (c.srcNode) > 0, dIn = S.count (c.dstNode) > 0;
            if (! sIn && dIn) inbound.push_back (c);
            if (sIn && ! dIn) outbound.push_back (c);
        }
        auto portName = [&] (int node, int port, bool out)
        {
            auto* n = p.find (node);
            if (! n || ! n->node) return std::string ("Port");
            const auto& v = out ? n->node->spec.outs : n->node->spec.ins;
            return port < (int) v.size() ? v[(size_t) port].name : std::string ("Port");
        };
        auto typeIdx = [&] (int node, int port)
        {
            auto* n = p.find (node);
            if (! n || ! n->node || port >= (int) n->node->spec.outs.size()) return 0;
            const auto t = n->node->spec.outs[(size_t) port].type;
            return t == sg::SigType::Mod ? 1 : t == sg::SigType::Pitch ? 2 : t == sg::SigType::Gate ? 3 : 0;
        };
        std::map<std::pair<int, int>, int> inPort, outPort;     // source -> port module id
        float iy = minY, oy = minY;
        for (auto& c : inbound)
        {
            const auto key = std::make_pair (c.srcNode, c.srcPort);
            if (! inPort.count (key))
            {
                auto* pn = p.add ("group_in", minX - 240.0f, iy); iy += 96.0f;
                pn->parent = gid; pn->label = portName (c.dstNode, c.dstPort, false);
                pn->node->setParam (0, (float) typeIdx (c.srcNode, c.srcPort));
                inPort[key] = pn->id;
            }
        }
        for (auto& c : outbound)
        {
            const auto key = std::make_pair (c.srcNode, c.srcPort);
            if (! outPort.count (key))
            {
                auto* pn = p.add ("group_out", maxX + 260.0f, oy); oy += 96.0f;
                pn->parent = gid; pn->label = portName (c.srcNode, c.srcPort, true);
                pn->node->setParam (0, (float) typeIdx (c.srcNode, c.srcPort));
                outPort[key] = pn->id;
            }
        }
        p.refreshGroup (gid);
        std::vector<int> ins, outs; p.groupPorts (gid, ins, outs);
        auto idxOf = [] (const std::vector<int>& v, int id) { return (int) (std::find (v.begin(), v.end(), id) - v.begin()); };
        for (auto& c : inbound)
        {
            const int pid = inPort[{ c.srcNode, c.srcPort }];
            p.disconnect (c);
            p.connect (c.srcNode, c.srcPort, gid, idxOf (ins, pid));
            p.connect (pid, 0, c.dstNode, c.dstPort);
        }
        for (auto& c : outbound)
        {
            const int pid = outPort[{ c.srcNode, c.srcPort }];
            p.disconnect (c);
            p.connect (c.srcNode, c.srcPort, pid, 0);
            p.connect (gid, idxOf (outs, pid), c.dstNode, c.dstPort);
        }
    }
    selected.clear(); selected.insert (gid); primary = gid;
    if (onSelectionChanged) onSelectionChanged (gid);
    edited (true);
    if (onStatus) onStatus ("Macro created - double-click it to go inside, Ctrl+Shift+G to ungroup");
    return gid;
}

void GridCanvas::ungroup (int gid)
{
    proc.pushUndo ("ungroup");
    std::vector<int> moved;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto& p = proc.patch;
        auto* g = p.find (gid);
        if (g == nullptr || g->type != "group") return;
        const int up = g->parent;
        const float gx = g->x, gy = g->y;
        std::vector<int> ins, outs; p.groupPorts (gid, ins, outs);
        // direct cables replacing the ports
        std::vector<sg::Cable> direct;
        for (auto& c : p.cables)
        {
            if (c.dstNode == gid && c.dstPort < (int) ins.size())
                for (auto& d : p.cables) if (d.srcNode == ins[(size_t) c.dstPort]) direct.push_back ({ c.srcNode, c.srcPort, d.dstNode, d.dstPort });
            if (c.srcNode == gid && c.srcPort < (int) outs.size())
                for (auto& d : p.cables) if (d.dstNode == outs[(size_t) c.srcPort]) direct.push_back ({ d.srcNode, d.srcPort, c.dstNode, c.dstPort });
        }
        // pass-through ports inside (in -> out directly) are handled by the two rules above combined
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (auto& n : p.nodes)
            if (n.parent == gid && n.type != "group_in" && n.type != "group_out")
            { minX = std::min (minX, n.x); minY = std::min (minY, n.y); maxX = std::max (maxX, n.x); maxY = std::max (maxY, n.y); moved.push_back (n.id); }
        const float dx = moved.empty() ? 0.0f : gx - (minX + maxX) * 0.5f, dy = moved.empty() ? 0.0f : gy - (minY + maxY) * 0.5f;
        for (int id : moved) { auto* n = p.find (id); n->parent = up; n->x += dx; n->y += dy; }
        for (int id : ins) p.remove (id);
        for (int id : outs) p.remove (id);
        p.remove (gid);
        for (auto& c : direct) p.connect (c.srcNode, c.srcPort, c.dstNode, c.dstPort);
    }
    selected.clear(); for (int id : moved) selected.insert (id);
    primary = moved.empty() ? -1 : moved.front();
    if (onSelectionChanged) onSelectionChanged (primary);
    edited (true);
}

juce::File GridCanvas::macroLibraryFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid").getChildFile ("Macros");
}

void GridCanvas::toggleBypass (int nodeId)
{
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr || n->node == nullptr) return;
        proc.pushUndo ("bypass");
        const bool on = ! n->node->bypassed.load();
        // a selection bypasses together
        if (selected.count (nodeId) > 0 && selected.size() > 1)
        {
            for (int id : selected)
                if (auto* o = proc.patch.find (id); o && o->node && ! o->node->spec.isAudioOut && o->type != "group" && o->type != "group_in" && o->type != "group_out")
                    o->node->bypassed.store (on);
        }
        else n->node->bypassed.store (on);
        ++proc.patchVersion;
        if (onStatus) onStatus (on ? "Bypassed: inputs go straight through (click the power button again to switch back on)" : "Module switched back on");
    }
    repaint();
}

bool GridCanvas::restartCrashedCpp (int nodeId)
{
    bool ok = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        ok = sg::CppCodeNode::restart (proc.patch, nodeId, (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0));
    }
    if (ok) { proc.requestCompile(); ++proc.patchVersion; if (onStatus) onStatus ("C++ module restarted with fresh state - fix the bug in the code editor if it crashes again"); }
    repaint();
    return ok;
}

bool GridCanvas::saveMacroToLibrary (int gid, juce::String name)
{
    std::unique_ptr<juce::XmlElement> xml;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* g = proc.patch.find (gid);
        if (g == nullptr || g->type != "group") return false;
        xml = sgio::nodesToXml (proc.patch, { gid });
    }
    if (name.isEmpty()) name = "Macro";
    auto dir = macroLibraryFolder();
    dir.createDirectory();
    auto f = dir.getChildFile (juce::File::createLegalFileName (name) + ".sgmacro");
    xml->setAttribute ("name", name);
    const bool ok = xml->writeTo (f);
    ++proc.patchVersion;      // module browser refreshes its "My Macros" list
    return ok;
}

int GridCanvas::insertCodeFile (const juce::File& f, juce::Point<float> world)
{
    const auto text = f.loadFileAsString();
    if (text.isEmpty()) return -1;
    const bool cpp = codelib::isCppFile (f);
    if (cpp)
        if (const auto* replacement = sgio::nativeReplacementForCpp (text))
            return addModule (replacement, world);
    const auto src = text.toStdString();
    const int id = addModule (cpp ? "cpp_code" : "script", world);
    if (id < 0) return -1;
    const float sr = (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0);
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (cpp)
        {
            auto decl = sg::cpp::parse (src);
            if (decl.ok())
            {
                auto m = std::make_shared<sg::cpp::Module> (src, decl);
                if (auto* a = sg::cpp::findStatic (m->hash)) m->setAbi (a);
                else if (auto& h = sg::cpp::buildHook()) h (m);
                sg::CppCodeNode::replaceInPatch (proc.patch, id, m, sr);
            }
        }
        else sg::ScriptNode::replaceInPatch (proc.patch, id, src, sr);
        if (auto* n = proc.patch.find (id); n && n->label.empty() && f.getFileNameWithoutExtension() != juce::String (n->node->spec.name))
            n->label = f.getFileNameWithoutExtension().toStdString();
    }
    proc.requestCompile();
    edited (true);
    if (onStatus) onStatus ("Added " + f.getFileName() + " from My Code" + (cpp ? " (compiling the C++...)" : ""));
    return id;
}

int GridCanvas::insertMacroFile (const juce::File& f, juce::Point<float> world)
{
    auto xml = juce::parseXML (f);
    if (xml == nullptr || ! xml->hasTagName ("SpectraGridClip")) return -1;
    // place the Macro (the clip's top-level module) at the drop point
    float x0 = 0, y0 = 0;
    for (auto* e : xml->getChildWithTagNameIterator ("Node"))
        if (e->getIntAttribute ("parent", -1) < 0 || xml->getChildByAttribute ("id", e->getStringAttribute ("parent")) == nullptr)
        { x0 = (float) e->getDoubleAttribute ("x"); y0 = (float) e->getDoubleAttribute ("y"); break; }
    proc.pushUndo ("insert macro");
    std::vector<int> ids;
    {
        const juce::ScopedLock sl (proc.patchLock);
        ids = sgio::pasteNodes (*xml, proc.patch, std::round ((world.x - x0) / 12.0f) * 12.0f, std::round ((world.y - y0) / 12.0f) * 12.0f, level);
    }
    selected.clear(); for (int id : ids) selected.insert (id);
    primary = ids.empty() ? -1 : ids.front();
    if (onSelectionChanged) onSelectionChanged (primary);
    edited (true);
    return primary;
}

void GridCanvas::centreOn (int id)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (id);
    if (n == nullptr) return;
    if (n->parent != level) level = n->parent;
    offset = getLocalBounds().getCentre().toFloat() - layoutFor (*n).bounds.getCentre() * zoom;
    repaint();
}

void GridCanvas::drawBreadcrumbs (juce::Graphics& g)
{
    crumbs.clear();
    if (level < 0) return;
    // path from the top level to the current Macro
    std::vector<std::pair<int, juce::String>> path;
    {
        int id = level, guard = 0;
        while (id >= 0 && guard++ < 64)
        {
            auto* n = proc.patch.find (id);
            if (n == nullptr) break;
            path.insert (path.begin(), { id, n->label.empty() ? juce::String ("Macro") : juce::String (n->label) });
            id = n->parent;
        }
    }
    path.insert (path.begin(), { -1, juce::String ("Patch") });
    auto cc = categoryColour (sg::Category::Util);
    g.setColour (cc.withAlpha (0.8f)); g.drawRect (getLocalBounds().toFloat().reduced (1.0f), 2.0f);
    float x = 10.0f;
    const float y = 8.0f, h = 24.0f;
    g.setFont (uiFont (12.0f, true));
    {
        auto up = juce::Rectangle<float> (x, y, 34.0f, h);
        g.setColour (col::panel2); g.fillRoundedRectangle (up, 5.0f);
        g.setColour (col::text); g.drawText (juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x91 Up")), up, juce::Justification::centred);
        crumbs.push_back ({ up, -2 });
        x += 40.0f;
    }
    for (size_t i = 0; i < path.size(); ++i)
    {
        const bool last = i + 1 == path.size();
        const float w = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), path[i].second) + 18.0f;
        auto r = juce::Rectangle<float> (x, y, w, h);
        g.setColour (last ? cc.withAlpha (0.9f) : col::panel2); g.fillRoundedRectangle (r, 5.0f);
        g.setColour (last ? juce::Colours::black : col::text); g.drawText (path[i].second, r, juce::Justification::centred);
        if (! last) crumbs.push_back ({ r, path[i].first });
        x += w;
        if (! last) { g.setColour (col::textDim); g.drawText (">", juce::Rectangle<float> (x, y, 14.0f, h), juce::Justification::centred); x += 14.0f; }
    }
}

//==============================================================================
// hover scope
void GridCanvas::setHoverTap (int node, int port, const juce::String& name, juce::Colour c)
{
    if (node == hoverTapNode && port == hoverTapPort) { hoverTapName = name; return; }
    hoverTapNode = node; hoverTapPort = port; hoverTapName = name; hoverTapColour = c;
    proc.engine.setHoverTap (node, port);
    repaint();
}

void GridCanvas::mouseExit (const juce::MouseEvent&)
{
    updateHover ({});
    setHoverTap (-1, 0, {}, {});
}

void GridCanvas::drawHoverScope (juce::Graphics& g)
{
    if (hoverTapNode < 0 || drag != Drag::None) return;
    constexpr int N = 512;
    float buf[N]; proc.engine.hoverRing.readLatest (buf, N);
    // trigger on a rising zero crossing so periodic signals stand still
    int start = N / 2;
    for (int i = N / 2 - 1; i > 1; --i) if (buf[i - 1] <= 0.0f && buf[i] > 0.0f) { start = i; break; }
    const int len = N / 2;
    start = std::min (start, N - len);
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < len; ++i) { lo = std::min (lo, buf[start + i]); hi = std::max (hi, buf[start + i]); }
    auto r = juce::Rectangle<float> (hoverTapAt.x + 16.0f, hoverTapAt.y + 14.0f, 200.0f, 84.0f);
    if (r.getRight() > (float) getWidth() - 4.0f) r.setX (hoverTapAt.x - 16.0f - r.getWidth());
    if (r.getBottom() > (float) getHeight() - 4.0f) r.setY (hoverTapAt.y - 14.0f - r.getHeight());
    g.setColour (juce::Colours::black.withAlpha (0.45f)); g.fillRoundedRectangle (r.translated (2.0f, 3.0f), 6.0f);
    g.setColour (col::panel.withAlpha (0.97f)); g.fillRoundedRectangle (r, 6.0f);
    g.setColour (hoverTapColour.withAlpha (0.8f)); g.drawRoundedRectangle (r, 6.0f, 1.0f);
    auto head = r.reduced (8.0f, 4.0f).removeFromTop (14.0f);
    g.setColour (col::text); g.setFont (uiFont (10.5f, true));
    g.drawText (hoverTapName, head, juce::Justification::centredLeft, true);
    g.setColour (hoverTapColour); g.setFont (monoFont (10.0f));
    g.drawText (juce::String (proc.engine.hoverValue.load(), 3), head, juce::Justification::centredRight);
    auto sc = r.reduced (8.0f, 6.0f).withTrimmedTop (16.0f);
    g.setColour (col::bg); g.fillRoundedRectangle (sc, 3.0f);
    const float span = std::max (0.02f, std::max (std::abs (lo), std::abs (hi)));
    const bool flat = hi - lo < 1.0e-5f;
    g.setColour (col::outline); g.drawHorizontalLine ((int) sc.getCentreY(), sc.getX(), sc.getRight());
    juce::Path p;
    for (int i = 0; i < len; ++i)
    {
        const float x = sc.getX() + sc.getWidth() * (float) i / (float) (len - 1);
        const float y = flat ? sc.getCentreY() - juce::jlimit (-1.0f, 1.0f, buf[start + i] / std::max (1.0f, span)) * sc.getHeight() * 0.42f
                             : sc.getCentreY() - buf[start + i] / span * sc.getHeight() * 0.44f;
        if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
    }
    g.setColour (hoverTapColour); g.strokePath (p, juce::PathStrokeType (1.3f));
    g.setColour (col::textDim); g.setFont (uiFont (9.0f));
    g.drawText ("min " + juce::String (lo, 2) + "  max " + juce::String (hi, 2), sc.reduced (3.0f, 1.0f), juce::Justification::bottomLeft);
}

//==============================================================================
// knob context menu: macro mappings
void GridCanvas::showKnobMenu (int nodeId, int param)
{
    if (param < 0) { showNodeMenu (nodeId); return; }
    juce::PopupMenu m, mapTo;
    juce::String pname;
    int mapped = -1, learnedCc = -1;
    int counts[sg::kNumMacros] {};
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return;
        pname = n->node->spec.params[(size_t) param].name;
        for (auto& mm : proc.patch.macroMaps) { if (mm.node == nodeId && mm.param == param) mapped = mm.macro; if (mm.macro >= 0 && mm.macro < sg::kNumMacros) ++counts[mm.macro]; }
        for (auto& cm : proc.patch.ccMaps) if (cm.node == nodeId && cm.param == param) learnedCc = cm.cc;
    }
    m.addSectionHeader (pname);
    // 1024 macros: grouped by 64 so the menu stays short
    int nextFree = -1;
    for (int i = 0; i < sg::kNumMacros && nextFree < 0; ++i) if (counts[i] == 0) nextFree = i;
    if (nextFree >= 0) mapTo.addItem (100 + nextFree, "Next free macro (M" + juce::String (nextFree + 1) + ")");
    mapTo.addSeparator();
    for (int g = 0; g < sg::kNumMacros / 64; ++g)
    {
        juce::PopupMenu grp;
        bool any = false;
        for (int i = g * 64; i < g * 64 + 64; ++i)
        {
            const int count = counts[i];
            any |= count > 0 || mapped == i;
            grp.addItem (100 + i, "Macro " + juce::String (i + 1) + (count ? "  (" + juce::String (count) + " target" + (count > 1 ? "s)" : ")") : juce::String()), true, mapped == i);
        }
        mapTo.addSubMenu ("Macros " + juce::String (g * 64 + 1) + "-" + juce::String (g * 64 + 64), grp, true, juce::Image(), any);
    }
    m.addSubMenu ("Map to macro", mapTo);
    if (mapped >= 0) m.addItem (2, "Remove macro mapping");
    m.addItem (5, proc.engine.midiLearnArmed() ? juce::String ("MIDI Learn - waiting... (click to cancel)") : juce::String ("MIDI Learn (then move a controller)"));
    if (learnedCc >= 0) m.addItem (6, "Remove MIDI CC " + juce::String (learnedCc));
    m.addItem (3, "Reset to default");
    m.addSeparator();
    m.addItem (4, "Module menu...");
    juce::Component::SafePointer<GridCanvas> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, nodeId, param] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        auto& pr = safe->proc;
        if (r == 4) { safe->showNodeMenu (nodeId); return; }
        if (r == 5)
        {
            if (pr.engine.midiLearnArmed()) { pr.engine.cancelMidiLearn(); if (safe->onStatus) safe->onStatus ("MIDI Learn cancelled"); }
            else { pr.engine.armMidiLearn (nodeId, param); if (safe->onStatus) safe->onStatus ("MIDI Learn: move a knob, fader or wheel on your controller..."); }
            return;
        }
        if (r == 6)
        {
            pr.pushUndo ("MIDI CC map");
            {
                const juce::ScopedLock sl (pr.patchLock);
                auto& cms = pr.patch.ccMaps;
                cms.erase (std::remove_if (cms.begin(), cms.end(), [&] (const sg::CcMap& cm) { return cm.node == nodeId && cm.param == param; }), cms.end());
            }
            safe->edited (true);
            return;
        }
        pr.pushUndo ("macro map");
        {
            const juce::ScopedLock sl (pr.patchLock);
            auto& maps = pr.patch.macroMaps;
            maps.erase (std::remove_if (maps.begin(), maps.end(), [&] (const sg::MacroMap& mm) { return mm.node == nodeId && mm.param == param && r != 3; }), maps.end());
            if (r == 3) { if (auto* n = pr.patch.find (nodeId)) n->node->setParam (param, n->node->spec.params[(size_t) param].defV); }
            if (r >= 100)
            {
                // the range starts at the knob's current position .. maximum
                float lo = 0.0f;
                if (auto* n = pr.patch.find (nodeId)) lo = n->node->spec.params[(size_t) param].toNorm (n->node->p (param));
                maps.push_back ({ r - 100, nodeId, param, lo >= 0.99f ? 0.0f : lo, 1.0f });
                if (safe->onStatus) safe->onStatus ("Mapped to Macro " + juce::String (r - 99) + " - set its range in the Inspector (click empty canvas)");
            }
        }
        safe->edited (true);
    });
}

void GridCanvas::showCodeMenu (int nodeId)
{
    juce::String id;
    { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (nodeId)) id = n->node->spec.id; }
    if (id == "script" || id == "cpp_code") { if (onOpenEditor) onOpenEditor (nodeId); return; }
    juce::PopupMenu m;
    m.addSectionHeader ("Code");
    m.addItem (1, "Open as Script draft");
    m.addItem (2, "View / edit the C++ source");
    juce::Component::SafePointer<GridCanvas> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, nodeId] (int r)
    {
        if (safe && r > 0 && safe->onEditCode) safe->onEditCode (nodeId, r - 1);
    });
}

} // namespace sgui
