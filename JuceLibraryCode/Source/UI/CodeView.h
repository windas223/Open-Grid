// =============================================================================
//  Spectra Grid - live displays of Code modules (v16.9)
//  Runs a script's @draw section or a C++ module's draw() and paints the
//  command list it produces. Used by the node face in the grid and by the
//  Module editor widget of the panel. Message thread only.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "../Core/SGNode.h"

namespace codeview
{
// height (pixels) of the module's own display, 0 = it has none
int displayHeight (const sg::Node& n);
// run the draw code and paint it into r; returns false if there is no display
bool paint (juce::Graphics& g, juce::Rectangle<float> r, sg::Node& n, juce::Colour accent);
// mouse over / on the display: pos relative to the display's top left (pixels); inside = false when it leaves
void mouse (const sg::Node& n, juce::Point<float> pos, bool down, bool inside);
// statistics for tests: commands of the last frame, frames drawn, last problem ("" = fine)
struct Stats { int cmds = 0; int frames = 0; int paramSets = 0; juce::String problem; };
Stats stats (const sg::Node& n);
}
