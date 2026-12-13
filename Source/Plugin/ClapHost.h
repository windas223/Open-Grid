// =============================================================================
//  Open Grid - native CLAP host (no third-party SDK): CLAP plugins become ordinary juce::AudioPluginInstances,
//  so the existing VST3 host machinery handles them too: the plugin list, the crash-proof helper-process scanner,
//  the fault guard around processBlock, state in patches, parameter mapping and the plugin window.
// =============================================================================
#pragma once
#include <JuceHeader.h>

namespace sghost
{
class ClapPluginFormat : public juce::AudioPluginFormat
{
public:
    ClapPluginFormat() = default;
    static juce::String formatName() { return "CLAP"; }
    juce::String getName() const override { return formatName(); }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String& fileOrIdentifier) override;
    bool fileMightContainThisPluginType (const juce::String& fileOrIdentifier) override;
    juce::String getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier) override;
    bool pluginNeedsRescanning (const juce::PluginDescription&) override;
    bool doesPluginStillExist (const juce::PluginDescription&) override;
    bool canScanForPlugins() const override { return true; }
    bool isTrivialToScan() const override { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool recursive, bool allowAsync = false) override;
    juce::FileSearchPath getDefaultLocationsToSearch() override;
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
    // the "CLAP fault guard": crashes inside the plugin's init / activate / state / GUI calls are caught as well
    static uint64_t faultsCaught();
protected:
    void createPluginInstance (const juce::PluginDescription&, double initialSampleRate, int initialBufferSize, PluginCreationCallback) override;
};

// adds the CLAP format next to JUCE's own formats (use everywhere addDefaultFormatsToManager is used)
void addAllFormats (juce::AudioPluginFormatManager&);
} // namespace sghost
