// =============================================================================
//  Spectra Grid - free, open-source compiler toolchain (no Visual Studio needed)
//
//  Code nodes (Spectra Script native path + C++ Code module) and BUILD can use a
//  bundled toolchain instead of MSVC:
//      llvm-mingw  (Clang/LLD/libc++, Apache-2.0 WITH LLVM-exception; mingw-w64 runtime, ZPL/MIT-style)
//      CMake       (BSD-3-Clause)          - only needed by BUILD
//      Ninja       (Apache-2.0)            - only needed by BUILD
//
//  Where it is looked for (first hit wins):
//      1. %OPEN_GRID_TOOLCHAIN%                                (developer override)
//      2. <folder of the app .exe>/Toolchain                      (standalone: ship it in the installer)
//      3. <plugin>.vst3/Contents/Resources/Toolchain              (VST3 bundle: ship it inside the bundle)
//      4. shared per-user folder (one copy for app + VST3):
//           Windows  %LOCALAPPDATA%\OpenGrid\Toolchain
//           macOS    ~/Library/Application Support/OpenGrid/Toolchain
//           Linux    ~/.local/share/OpenGrid/Toolchain
//
//  Layout inside a toolchain root:
//      llvm-mingw/bin/<arch>-w64-mingw32-clang++.exe    (Windows)
//      llvm/bin/clang++                                  (macOS / Linux, optional - system compilers are free there)
//      cmake/bin/cmake(.exe)
//      ninja/ninja(.exe)
//
//  The Installer downloads the latest releases from GitHub, verifies each archive
//  against the SHA-256 digest GitHub publishes for the asset, unpacks it, and runs
//  a smoke test (builds and loads a tiny DLL with the exact flags the Code nodes use).
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include <atomic>

namespace sgui::freetc
{
struct Tools
{
    juce::File root;
    juce::File clang, clangxx, windres;     // compiler (windres: Windows resource compiler for BUILD)
    juce::File cmake, ninja;
    juce::File clapExt;                     // v21: clap-juce-extensions (+ clap, clap-helpers) for CLAP builds
    juce::String version;                   // e.g. "llvm-mingw 20251104"
    bool hasCompiler() const { return clangxx.existsAsFile(); }
    bool hasBuildTools() const { return hasCompiler() && cmake.existsAsFile() && ninja.existsAsFile(); }
    juce::File binDir() const { return clangxx.getParentDirectory(); }
    static bool validClapSdk (const juce::File& dir)
    {
        return dir != juce::File() && dir.getChildFile ("CMakeLists.txt").existsAsFile()
            && dir.getChildFile ("clap-libs/clap/include/clap/clap.h").existsAsFile()
            && dir.getChildFile ("clap-libs/clap-helpers/include/clap/helpers/plugin.hh").existsAsFile();
    }
    bool hasClapSdk() const { return validClapSdk (clapExt); }
    // v21: llvm-mingw ships every Windows target (x86_64, aarch64...) - the compilers for one ("x86_64" / "aarch64")
    bool compilersFor (const juce::String& arch, juce::File& cc, juce::File& cxx, juce::File& rc) const
    {
        const auto bin = binDir();
        const auto tri = arch + "-w64-mingw32-";
        cc = bin.getChildFile (tri + "clang.exe"); cxx = bin.getChildFile (tri + "clang++.exe"); rc = bin.getChildFile (tri + "windres.exe");
        return cxx.existsAsFile();
    }
};

// cached lookup; refresh() after an install / removal
const Tools& tools();
void refresh();

juce::File sharedRoot();                    // where the Installer puts it
juce::String targetArch();                  // "x86_64" / "aarch64" (matches this binary)

// PATH value with the toolchain's bin folders in front (for child processes)
juce::String pathWithToolchain (const Tools& t);

// compiler + flags that build one .cpp into a shared library loadable by this binary
// (append: source file, "-o", output). userCode: C++ Code module (C++20, fast maths) vs generated script (C++17, strict FP).
juce::StringArray sharedLibraryArgs (const Tools& t, bool userCode);

//------------------------------------------------------------------------------
class Installer : private juce::Thread, public juce::DeletedAtShutdown
{
public:
    enum class State { Idle, Running, Done, Failed, Cancelled };
    struct Component
    {
        juce::String id, title, repo, licence;
        juce::String assetName, tag, url, sha256;   // resolved from the GitHub release
        juce::String pinnedCommit;                  // v21: source snapshots are pinned to a commit instead of a digest
        juce::int64 size = 0;
        bool wanted = true, installed = false;
    };

    static Installer& get();
    ~Installer() override;

    // query GitHub for the newest assets (sizes / versions for the dialog); runs on the worker thread
    void checkLatest();
    // download + verify + unpack the wanted components, then smoke-test the compiler
    void install (bool compiler, bool buildTools, bool clapSdk = false);
    bool startClapDownload();
    void cancelClapDownload();
    // offline: unpack an llvm-mingw / cmake / ninja .zip the user downloaded themselves
    void installFromZip (const juce::File& zip);
    void remove();
    void cancel();

    State getState() const noexcept { return state.load(); }
    bool isBusy() const noexcept { return state.load() == State::Running; }
    double progress = 0.0;                     // 0..1 (read by a ProgressBar)
    juce::String getStage() const;
    void drainLog (juce::StringArray& dest);
    juce::Array<Component> getComponents() const;

private:
    Installer();
    void run() override;
    enum class Job { None, Check, Install, Zip, Remove };
    Job job = Job::None;
    bool wantCompiler = true, wantBuild = true, wantClap = false;
    bool installClapSdk (double p0, double span);
    juce::File zipToInstall;

    bool resolve (Component& c);
    juce::CriticalSection jobLock;
    bool startJob (const std::function<void()>& setup);
    bool download (const Component& c, const juce::File& dest, double p0, double span);
    bool unpack (const juce::File& zip, const juce::String& folderName, double p0, double span);
    bool smokeTest();
    void log (const juce::String& s);
    void setStage (const juce::String& s);
    void writeManifest();

    mutable juce::CriticalSection lock;
    juce::Array<Component> comps;
    juce::StringArray pending;
    juce::String stage;
    std::atomic<State> state { State::Idle };
};

// dialog: licences, sizes, install / update / remove, progress and log
void showInstallDialog (std::function<void()> onFinished = {});
} // namespace sgui::freetc
