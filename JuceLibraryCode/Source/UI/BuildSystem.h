// =============================================================================
//  Spectra Grid - in-app compiler: exports the current patch as a plugin project
//  and builds it with CMake (MSVC / clang / gcc) into VST3, Standalone, AU, LV2.
//  Streams the build log, parses errors and warnings, installs the VST3 and can
//  run the built standalone with its output captured (run-time debugging).
// =============================================================================
#pragma once
#include "Exporter.h"

namespace sgui
{
struct BuildSettings
{
    ExportOptions opts;
    bool release = true;
    int generator = 0;                 // 0 auto, 1 Ninja, 2 Visual Studio, 3 Unix Makefiles, 4 Xcode, 5 free LLVM Clang + Ninja
    int jobs = 0;                      // 0 = all cores
    bool installVST3 = true, runAfter = false, cleanFirst = false, lto = false;
    bool configureOnly = false;          // create the project / Visual Studio solution without building
    int arch = 0;                        // v21: 0 this machine, 1 x64, 2 ARM64, 3 macOS universal (arm64 + x86_64)
    static juce::StringArray archNames() { return { "Arch: this PC", "x64", "ARM64", "macOS Universal" }; }
    juce::File sourceRoot, outputParent;
    juce::StringArray extraDefinitions;   // forwarded as SG_EXTRA_DEFINITIONS
    static juce::StringArray generatorNames() { return { "Auto", "Ninja", "Visual Studio", "Unix Makefiles", "Xcode", "Free LLVM Clang + Ninja" }; }
};

struct BuildIssue
{
    juce::String file;
    int line = 0, col = 0;
    bool isError = true;
    juce::String code, message;
};

namespace toolchain
{
    juce::File findCMake();
    juce::File findNinja();
    int resolveGenerator (int generator, int arch);
    bool hasFreeBuildTools (int arch);
    bool hasVisualStudio();                                  // Windows: Visual Studio with the C++ workload
    bool hasVisualStudioArm64();                             // v21: ... with the MSVC ARM64 build tools
    juce::File userClapFolder();                             // v21: per-user CLAP folder
    juce::String cmakeVersion (const juce::File& cmake);
    juce::String compilerDescription (int generator);
    juce::File findSourceRoot (const juce::String& remembered);
    juce::File findJuce (const juce::File& sourceRoot, const juce::String& remembered);
    bool isJuceDir (const juce::File&);
    juce::File userVST3Folder();
    bool parseIssue (const juce::String& line, BuildIssue& out);
    juce::PropertiesFile& settings();
}

class BuildRunner : private juce::Thread
{
public:
    enum class State { Idle, Running, Succeeded, Failed, Cancelled };
    BuildRunner();
    ~BuildRunner() override;

    void start (const BuildSettings& s, const juce::String& patchXml);
    void exportOnly (const BuildSettings& s, const juce::String& patchXml);
    void cancel();

    State getState() const noexcept { return state.load(); }
    bool isBusy() const noexcept { return state.load() == State::Running; }
    float getProgress() const noexcept { return progress.load(); }
    juce::String getStage() const;
    double getElapsed() const;
    void drainLines (juce::StringArray& dest);
    std::vector<BuildIssue> getIssues() const;
    juce::Array<juce::File> getProducts() const;
    juce::File getProjectDir() const;
    juce::File getStandaloneExecutable() const;
    juce::File getSolutionFile() const;     // Visual Studio .sln made by the last configure (Windows)

    // run the built standalone with stdout / stderr captured
    void runStandalone();
    void stopStandalone();
    bool isStandaloneRunning() const;
    void drainRunLines (juce::StringArray& dest);

private:
    void run() override;
    bool runCommand (const juce::StringArray& args, const juce::String& what);
    void addLine (const juce::String& l, bool fromTool = true);
    void setStage (const juce::String& s);
    juce::Result publishProducts (const BuildSettings&);
    bool installProducts();

    mutable juce::CriticalSection lock;
    juce::StringArray pending;
    std::vector<BuildIssue> issues;
    juce::Array<juce::File> products;
    juce::String stage, patch;
    BuildSettings cfg;
    juce::File projectDir;
    std::atomic<State> state { State::Idle };
    std::atomic<float> progress { 0.0f };
    std::atomic<bool> exportOnlyMode { false };
    juce::uint32 startMs = 0, endMs = 0;
    int compiledUnits = 0, expectedUnits = 1;
    struct CommandProcess;
    CommandProcess* activeChild = nullptr;   // guarded by lock

    // standalone run (separate thread)
    struct RunThread;
    std::unique_ptr<RunThread> runner;
    std::shared_ptr<bool> alive { std::make_shared<bool> (true) };   // message-thread callbacks check it (the panel may close first)
};

} // namespace sgui
