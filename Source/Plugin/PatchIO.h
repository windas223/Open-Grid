// =============================================================================
//  Spectra Grid - patch <-> XML serialization
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "../Core/SGEngine.h"

namespace sgio
{
bool addInitSynth (sg::Patch&);
std::unique_ptr<juce::XmlElement> patchToXml (const sg::Patch& p);
bool patchFromXml (const juce::XmlElement& xml, sg::Patch& p, juce::StringArray* errors = nullptr);

// copy / paste a subset of nodes (and the cables between them)
std::unique_ptr<juce::XmlElement> nodesToXml (const sg::Patch& p, const std::vector<int>& ids);
std::vector<int> pasteNodes (const juce::XmlElement& xml, sg::Patch& p, float dx, float dy, int parentLevel = -1);   // returns the top-level pasted modules

juce::String floatsToBase64 (const std::vector<float>& v);
std::vector<float> base64ToFloats (const juce::String& s);
}
