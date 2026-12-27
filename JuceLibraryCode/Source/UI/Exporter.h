// =============================================================================
//  Spectra Grid - "compile your patch as a plugin": exports a complete JUCE
//  project (VST3 + Standalone) that embeds the current patch.
// =============================================================================
#pragma once
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"

namespace sgui
{
struct ExportOptions
{
    juce::String name = "MyGridPlugin", company = "Open Grid", code = "Sgp1", version = "1.0.0";
    bool noteFx = false;     // MIDI effect: the patch's MIDI Out modules send notes to the host
    bool isSynth = true, vst3 = true, standalone = true, au = false, lv2 = false;
    bool clap = false;             // v21: CLAP through clap-juce-extensions (CMake builds)
    juce::File clapExtDir;         // clap-juce-extensions folder written into CMakeLists.txt
    bool openGL = true;
    bool vulkanFFT = false;
    juce::File juceDir;            // written into CMakeLists.txt as the default JUCE location
};

class Exporter
{
public:
    // runs the full async flow (options dialog -> folders -> write)
    static void run (SpectraGridProcessor& proc, juce::Component* parent);

    // writes the project; returns error text or empty on success
    static juce::String writeProject (const ExportOptions& o, const juce::File& sourceRoot,
                                      const juce::File& destParent, const juce::String& patchXml, juce::File& outJucer);
    static juce::String makeJucer (const ExportOptions& o, const juce::StringArray& relFiles, const juce::String& resourceFile);
    static juce::String makeCMake (const ExportOptions& o, const juce::String& resourceFile);
    static juce::String targetName (const ExportOptions& o);
    static bool isSourceRoot (const juce::File& f) { return f.getChildFile ("Source/Core/SGEngine.h").existsAsFile(); }
};

} // namespace sgui
