// =============================================================================
//  Spectra Grid - audio processor (VST3 / Standalone)
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "../Core/SGEngine.h"
#include <map>
#include <optional>

namespace sgui { struct RandomState { float amount = 1.0f; bool smart = true; uint32_t seed = 0; std::vector<uint8_t> locked; std::vector<float> before, after; }; }

class SpectraGridProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    SpectraGridProcessor();
    ~SpectraGridProcessor() override;

    // AudioProcessor
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool supportsMPE() const override { return true; }
    bool producesMidi() const override { return true; }    // MIDI Out modules (Note FX mode)
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 8.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return juce::String (patch.name); }
    void changeProgramName (int, const juce::String& n) override { patch.name = n.toStdString(); }
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---- patch editing API (message thread). Lock patchLock around direct patch access.
    std::map<int, sgui::RandomState> moduleRandomStates;
    sg::Engine engine;
    sg::Patch patch;
    mutable juce::CriticalSection patchLock;
    juce::AudioProcessorValueTreeState apvts;
    std::atomic<double> samplerPreviewBpm { 0.0 };
    juce::MidiKeyboardState keyboardState;     // panel keyboard -> engine
    // v16.4 panel keybed wheels: the UI posts pitch bend (0..16383) / mod wheel (0..127); -1 = nothing pending.
    // shownBend (-1..1) / shownMod (0..1) follow the last value from the UI or the host MIDI, for the wheels to display.
    std::atomic<int> uiBendOut { -1 }, uiModOut { -1 };
    std::atomic<float> shownBend { 0.0f }, shownMod { 0.0f };

    void requestCompile() noexcept { compilePending = true; }
    // v17: short messages for the editor's status line (latency changes, MIDI learn results)
    void postNotice (const juce::String& s) { const juce::ScopedLock sl (noticeLock); notice = s; ++noticeSerial; }
    juce::String getNotice (int& serial) const { const juce::ScopedLock sl (noticeLock); serial = noticeSerial; return notice; }
    int noticeCount() const noexcept { return noticeSerial; }
    // v17: tuning from Scala files (message thread)
    bool loadTuningFile (const juce::File& f, bool keyboardMap, juce::String& err);
    void resetTuning();
    // a Macro's Oversample factor changes the compiled program: recompile when one changes (any source: knob, menu, preset)
    void checkOversampleChanges()
    {
        const juce::ScopedTryLock sl (patchLock);
        if (! sl.isLocked()) return;
        bool changed = false;
        std::map<int, int> now;
        for (auto& n : patch.nodes)
            if (n.type == "group" && n.node && n.node->numParams() > 0)
            {
                const int f = (int) std::lround (n.node->p (0));
                now[n.id] = f;
                if (auto it = lastOversample.find (n.id); it != lastOversample.end() && it->second != f) changed = true;
            }
        lastOversample.swap (now);
        if (changed) { requestCompile(); ++patchVersion; }
    }
    std::map<int, int> lastOversample;
    void compileNow();
    const sg::CompileReport& getReport() const noexcept { return report; }
    int getReportVersion() const noexcept { return reportVersion.load(); }

    void pushUndo (const juce::String& what);
    void finishUndoEdit();
    bool restoreHistory (int steps);
    bool undo();
    bool redo();
    bool canUndo() const { const juce::ScopedLock lock (patchLock); return pendingUndo.has_value() || ! undoStack.empty(); }
    bool canRedo() const { const juce::ScopedLock lock (patchLock); return ! pendingUndo && ! redoStack.empty(); }
    struct HistoryRow { int steps; juce::String label; juce::Time time {}; };
    juce::String undoContext;                  // v36: name of the selected module, added to history labels (message thread)
    std::vector<HistoryRow> historyRows() const;
    int getHistoryVersion() const { return historyVersion.load(); }
    int getHistoryRestoreVersion() const { return historyRestoreVersion.load(); }

    juce::String patchToString();
    juce::String productPatchToString (const juce::String& panelXml = {});
    bool patchFromString (const juce::String& xml);
    bool savePatchFile (const juce::File& f);
    bool loadPatchFile (const juce::File& f);
    void loadTemplate (int index);
    static juce::StringArray templateNames();

    static constexpr int preferredEditorWidth = 1792;
    static constexpr int preferredEditorHeight = 840;
    int editorW = preferredEditorWidth, editorH = preferredEditorHeight;
    int openModuleEditorId = -1;   // v55: the module full-screen editor reopens when the window is recreated (minimise / reopen)
    bool useOpenGL = true;
    juce::File lastPatchFile;
    juce::String sourceFolderForExport;
    juce::String mutatorDiagnostics; // message-thread-only, latest successful search

    std::atomic<int> patchVersion { 0 };   // bumped on structural change (UI refresh)
    void readOutputScope (float* left, float* right, int count) const noexcept;
    std::atomic<bool> outputScopeEnabled { false };

    // ---- emergency controls: master volume (host parameter "master") and play / pause
    // Pausing fades the output out, stops the engine and, once the audio thread has acknowledged,
    // resets every module (kills feedback runaways, delay / reverb tails and hung notes).
    void setPaused (bool p);
    bool isPausedNow() const noexcept { return pausedFlag.load(); }
    std::atomic<float> productOutputPeak { 0.0f };
    float getMasterDb() const noexcept { return masterParam ? masterParam->load() : 0.0f; }
    std::atomic<bool> needsArrange { false };   // set by templates: editor tidies the layout

private:
    void timerCallback() override;
    int reportedLatency = 0;
    juce::CriticalSection noticeLock; juce::String notice; std::atomic<int> noticeSerial { 0 };
    void applySampleRate();

    sg::CompileReport report;
    std::atomic<int> reportVersion { 0 };
    std::atomic<bool> compilePending { false };
    // v76: undo snapshots are kept gzip-compressed (patch XML compresses 5-20x; samples / wavetables in the patch made
    // the history the biggest memory user). hash + size compare states without unpacking them.
    struct Snapshot
    {
        juce::MemoryBlock z; int64_t hash = 0; size_t raw = 0;
        static Snapshot pack (const juce::String& s);
        juce::String unpack() const;
        bool same (const juce::String& s) const { return (size_t) s.getNumBytesAsUTF8() == raw && s.hashCode64() == hash; }
    };
    struct HistoryEntry { Snapshot snapshot; juce::String label; size_t bytes = 0; juce::Time time {}; };
    std::vector<HistoryEntry> undoStack, redoStack;
    std::optional<HistoryEntry> pendingUndo;
    std::atomic<int> historyVersion { 0 };
    std::atomic<int> historyRestoreVersion { 0 };
    bool historyTrimmed = false;
    void finishUndoEdit (const juce::String& current);
    std::vector<sg::MidiEv> midiEvents;
    static constexpr unsigned scopeSize = 2048;
    std::array<std::atomic<float>, scopeSize> scopeL {}, scopeR {};
    std::atomic<unsigned> scopeWrite { 0 };
    juce::AudioBuffer<float> inScratch;
    std::array<std::atomic<float>*, sg::kNumMacros> macroParams {};
    std::atomic<float>* masterParam = nullptr;
    std::atomic<bool> pausedFlag { false }, pausedAck { false }, resetPending { false };
    std::atomic<int>  gridModeNow { 0 };
    std::atomic<bool> midiThruNow { false };
    float masterGainNow = 1.0f;
    std::atomic<float>* metroEnabled = nullptr; std::atomic<float>* metroVolume = nullptr;
    double metroPpq = 0.0; int metroAge = -1; bool metroWasOn = false;
    uint32_t metroSyncSeen = 0;                       // v29.20
    uint32_t metroBeatSeen = 0; int metroFollowBlocks = 0; bool metroAccent = false;   // v29.25
    bool wasPaused = false;
    double currentSr = 0;
    int maxBlock = 512;
    bool recoverDroppedMidi = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpectraGridProcessor)
};
