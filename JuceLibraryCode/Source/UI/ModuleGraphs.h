// =============================================================================
//  Spectra Grid - graphical module editors, shared by the
//  node faces in the GRID and the "module editor" widgets of the PANEL.
//
//  * Oscillators show one cycle of their real output (rendered offline by an
//    instance of the module), filters their measured frequency response, shapers
//    their transfer curve; envelopes, dynamics, delay, reverb and level are drawn
//    from their parameters.
//  * Every graph has draggable handles mapped to parameters.
//  * Each basic module also has a simplified "face": the few controls that
//    matter; the rest appear when the node is expanded (and in the Inspector).
// =============================================================================
#pragma once
#include "Theme.h"
#include "../Core/SGEngine.h"

namespace sg::vulkan { class PanelWorker; }
namespace sgui::graphs
{
// Keep advanced DSP choices out of automatically generated module faces.
// Parameters remain available in the Inspector and retain their saved values.
inline bool showAutomaticChoice (const sg::NodeSpec& spec, int index)
{
    if (index < 0 || index >= (int) spec.params.size()) return false;
    const auto& p = spec.params[(size_t) index];
    if (! p.isChoice() || p.name == "Unused") return false;
    const auto name = juce::String (p.name).toLowerCase();
    if (name.contains ("anti-alias") || name.contains ("antialias") || name.contains ("anti alias")) return false;
    if (spec.cat == sg::Category::Filter && name == "fm mode") return false;
    return true;
}

enum class Kind { None, Osc, Filter, Shaper, ADSR, AD, Comp, Delay, Level, Reverb, Mod, Spectrum, Vocoder };

// A second display below a graph is part of the same module face in Grid and Panel.
inline bool hasSecondaryDisplay (const std::string& editor, Kind kind)
{
    return ! editor.empty() && editor != "readout_hidden" && editor != "osc"
        && kind != Kind::Vocoder && ! (kind == Kind::Shaper && editor == "curve");
}

enum class Axis { None, Norm, FreqPitch, FreqHz, Harm };      // Harm: harmonic number 1..1024 on a log axis    // how a drag position maps to a parameter

struct GraphDef
{
    Kind kind = Kind::None;
    int px = -1, py = -1;            // parameters driven by the main handle (x / y)
    Axis ax = Axis::Norm, ay = Axis::Norm;
    std::vector<int> owned;          // parameters edited in the graph (hidden from knobs)
};

struct FaceDef
{
    std::vector<int> knobs;          // essential knobs (in order)
    std::vector<int> choices;        // essential choice menus
    bool defined = false;
};

const GraphDef& graphFor (const sg::NodeSpec&);
const FaceDef& faceFor (const sg::NodeSpec&);
float graphHeight (const GraphDef&);
uint64_t vocoderPreviewSignature (const sg::Node&);
// v50: displays follow modulation - the engine's block stamp (set by the grid before drawing) tells which modulated
// knob values are current; liveParamSignature changes when a knob, its modulation or the module's drawn data change
void setBlockStamp (int stamp) noexcept;
uint64_t liveParamSignature (const sg::Node&);

// drawing / editing (r = graph area)
void draw (juce::Graphics&, juce::Rectangle<float> r, const sg::Node&, const GraphDef&, juce::Colour, int hotHandle, float zoom = 1.0f, sg::vulkan::PanelWorker* gpu = nullptr);
int  hitHandle (juce::Rectangle<float> r, const sg::Node&, const GraphDef&, juce::Point<float> p);   // -1 none
void dragHandle (juce::Rectangle<float> r, sg::Node&, const GraphDef&, int handle, juce::Point<float> p, bool fine);
void resetOwned (sg::Node&, const GraphDef&);
// envelope graphs: which parameter (0 attack, 1 decay, 2 sustain, 3 release) the segment under x belongs to
int envelopeParamAt (juce::Rectangle<float> r, const sg::Node&, const GraphDef&, float x);
juce::String handleText (const sg::Node&, const GraphDef&, int handle);

// frequency axis (20 Hz .. 20 kHz, log)
inline float freqToX (float f, juce::Rectangle<float> r) { return r.getX() + r.getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, f) / 20.0f) / std::log (1000.0f); }
inline float xToFreq (float x, juce::Rectangle<float> r) { return 20.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, (x - r.getX()) / r.getWidth())); }
} // namespace sgui::graphs
