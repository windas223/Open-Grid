// =============================================================================
//  Spectra Grid - VST3 hosting inside the grid
// =============================================================================
#pragma once
#include "../Core/SGFaultGuard.h"
#include <JuceHeader.h>
#include "../Core/SGEngine.h"

namespace sghost
{
//------------------------------------------------------------------------------
// Process-wide plugin list / scanner (message thread, scanning on a background thread)
class PluginHost : private juce::Thread
{
public:
    static PluginHost& get();
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList known;

    std::unique_ptr<juce::AudioPluginInstance> create (const juce::PluginDescription&, double sr, int block, juce::String& error);
    bool describeFile (const juce::File& f, juce::OwnedArray<juce::PluginDescription>& out);
    const juce::PluginDescription* findByIdentifier (const juce::String& id) const;
    void ensureAutomaticScan();
    void startScan (juce::FileSearchPath paths = {}, bool allowInProcess = false);
    // asks before an unsafe in-process scan (no scanner helper found); use this from buttons / menus
    void scanFromUI (std::function<void (const juce::String&)> status = {});

    // ---- crash-proof scanning: every plugin file is examined by a separate helper process (the Spectra Grid
    // standalone app started with --sg-scan), so a plugin that crashes while being scanned only kills the helper;
    // it is blacklisted and the DAW keeps running
    static int runScannerChild (const juce::StringArray& args);        // helper side
    static bool isScannerCommandLine (const juce::String& cmd) { return cmd.contains ("--sg-scan"); }
    static void recordScannerExecutable (const juce::File& exe);       // the standalone app calls this at start
    juce::File scannerExecutable() const;
    void setScannerExecutableForTests (const juce::File& f) { scannerOverride = f; }
    juce::StringArray failedLastScan() const { const juce::ScopedLock sl (statusLock); return failed; }
    int scanTimeoutMs = 30000;
    bool isScanning() const noexcept { return isThreadRunning(); }
    juce::String getStatus() const { const juce::ScopedLock sl (statusLock); return status; }
    std::atomic<int> listVersion { 0 };
    static bool isPluginFile (const juce::String& path);
    juce::File listFile() const;
    void save();

private:
    PluginHost();
    ~PluginHost() override;
    void run() override;
    bool scanInChild (const juce::File& exe, juce::AudioPluginFormat& fmt, const juce::String& file, juce::OwnedArray<juce::PluginDescription>& out, juce::String& why);
    bool scanInProcess (juce::AudioPluginFormat& fmt, const juce::String& file, juce::OwnedArray<juce::PluginDescription>& out);
    juce::FileSearchPath scanPaths;
    bool inProcessAllowed = false;
    bool automaticScanStarted = false;
    juce::File scannerOverride;
    juce::StringArray failed;
    juce::CriticalSection statusLock;
    juce::String status;
};

//------------------------------------------------------------------------------
class HostedPluginNode : public sg::Node, private juce::ChangeListener
{
public:
    enum P { pMix, pOutput, pBypass, pMidi, pMap1, pMap2, pMap3, pMap4, pMidiOut };
    explicit HostedPluginNode (const sg::NodeSpec& s);
    ~HostedPluginNode() override;

    void prepare (float sr) override;
    void beginBlock (const sg::GlobalInfo&) override { holder = pub.acquire(); }
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override;
    void collectGarbage() override { pub.collect(); }
    void saveExtra (sg::ExtraData&) const override;
    float latencySamples() const override { auto* i = instance(); return i ? (float) i->getLatencySamples() : 0.0f; }
    void loadExtra (const sg::ExtraData&) override;

    // message thread
    bool loadPlugin (const juce::PluginDescription& d, juce::String& error, const juce::MemoryBlock* state = nullptr);
    bool setInstance (std::unique_ptr<juce::AudioPluginInstance> inst, const juce::PluginDescription& d);   // also used by tests
    juce::AudioPluginInstance* instance() const noexcept { return uiHolder ? uiHolder->inst.get() : nullptr; }
    std::atomic<int> pluginFault { 0 };          // the plugin crashed (sg::faultguard code): its output is silenced from then on
    std::shared_ptr<sg::faultguard::Watchdog> faultWatch = sg::faultguard::acquire();
    juce::String pluginName() const { return hasPlugin || pendingLoad ? desc.name : (desc.name.isNotEmpty() ? desc.name + " (missing)" : juce::String ("(no plugin)")); }
    bool isLoaded() const noexcept { return hasPlugin; }
    juce::String getLastError() const { return lastError; }
    const juce::PluginDescription& description() const { return desc; }
    void openEditorWindow (bool expanded = false);
    void closeEditorWindow();
    juce::StringArray parameterNames() const;
    juce::String mapName (int slot) const;

    static void registerModule();

private:
    struct Holder
    {
        std::unique_ptr<juce::AudioPluginInstance> inst;
        juce::AudioBuffer<float> buf;
        juce::MidiBuffer midi;
        std::atomic<int> fault { 0 };
        int numCh = 2, numIn = 0, numOut = 2;
        bool acceptsMidi = false, producesMidi = false;
        // the host's transport as the plugin sees it (tempo, position, playing) - updated every block
        struct Head : juce::AudioPlayHead
        {
            juce::AudioPlayHead::PositionInfo pos;
            juce::Optional<juce::AudioPlayHead::PositionInfo> getPosition() const override { return pos; }
        } head;
    };
    void changeListenerCallback (juce::ChangeBroadcaster*) override {}

    sg::RTObject<Holder> pub;
    Holder* holder = nullptr;      // audio thread
    Holder* uiHolder = nullptr;    // message thread view of the newest holder
    juce::PluginDescription desc;
    bool hasPlugin = false, pendingLoad = false;
    juce::MemoryBlock pendingState;
    juce::String lastError;
    double preparedRate = 0;
    float prevGate = 0; int curNote = -1;
    float lastMap[4] { -1, -1, -1, -1 };
    std::unique_ptr<juce::DocumentWindow> window;
};

} // namespace sghost
