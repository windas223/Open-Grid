#pragma once
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
namespace sgui
{
// Identical drawing code in the graph canvas and the product's panel renderer.
void drawModuleDisplay(SpectraGridProcessor&, juce::Graphics&, const sg::PatchNode&,
                       juce::Rectangle<float>, bool& animatedViews);
}
