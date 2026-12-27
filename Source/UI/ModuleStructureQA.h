#pragma once
#include <JuceHeader.h>
class SpectraGridProcessor;

namespace sgui::structureqa
{
// Run exclusively inside the isolated standalone QA helper, on its UI thread.
struct Result
{
    juce::String status = "SKIP";
    juce::String summary;
    juce::XmlElement details { "details" };
};
void run(SpectraGridProcessor&, const std::string& moduleId, Result&);
}
