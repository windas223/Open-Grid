// =============================================================================
//  Spectra Grid - modern animated faces for the v16 modules (Vector Synth,
//  Macro Osc, Tidal Modulator, Random Sampler, Topographic Drums,
//  Meta Modulator, Segment Generator). The same renderer draws the small face
//  on the module and the big display in the full-window editor, and handles
//  direct manipulation (drag the joystick, the map, the segment points, ...).
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "../Core/SGNode.h"
#include <functional>

namespace sgui::modern
{
bool  handles (const std::string& editorId);
float faceHeight (const std::string& editorId);                 // on the module face (172 px wide modules)

// big = full-window editor (more detail, labels, editable path / segment times)
void draw (juce::Graphics& g, sg::Node& node, juce::Rectangle<float> r, bool big);

// direct manipulation. begin() returns false when the point is not on a control (the canvas then moves the module).
struct DragState { int target = -1; juce::Point<float> start; float startA = 0, startB = 0; };
bool begin (sg::Node& node, juce::Rectangle<float> r, juce::Point<float> p, bool big, DragState& st);
void drag  (sg::Node& node, juce::Rectangle<float> r, juce::Point<float> p, bool big, DragState& st, bool fine);
juce::String hint (const std::string& editorId, bool big);      // tooltip / help line

// a cheap signature of the live state, so the canvas repaints only when the face changes
uint64_t liveSignature (sg::Node& node);

// v46: the Mod Matrix asks its host (grid, editor window, panel) to pick ANY knob of the patch for a slot.
// The host sets this right before begin(); see pickModMatrixDestination in ModuleEditors.
std::function<void (sg::Node& matrix, int slot)>& destinationPicker();
} // namespace sgui::modern
