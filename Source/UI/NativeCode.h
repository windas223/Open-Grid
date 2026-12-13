// =============================================================================
//  Spectra Grid - native Code nodes
//  Each Code node's register code is turned into C++ (script::generateCpp), built into a small
//  shared library in the background - with the free bundled Clang (FreeToolchain.h) when installed,
//  otherwise the system compiler (MSVC on Windows, clang on macOS, g++ / clang++ on Linux) - loaded and swapped in. Until it is ready, or without a
//  compiler, the node keeps running on the register VM - the results are identical either way.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include <deque>
#include <map>
#include <memory>
#include <vector>
#include "../Core/SGScript.h"
#include "../Core/SGCppNode.h"

namespace sgui
{
class NativeCompiler : private juce::Thread
{
public:
    static NativeCompiler& get();
    static void install();                         // sets script::nativeHook()

    void request (std::shared_ptr<const sg::script::Program> p);
    void requestCpp (std::shared_ptr<sg::cpp::Module> m);        // C++ Code modules (instant when cached)
    // Offline discovery probe; never loads the candidate into the application.
    bool validateDiscovery (const std::string& source, std::vector<sg::cpp::Diag>& diagnostics);
    juce::String compilerName() const;
    bool compilerAvailable() const;
    juce::String lastError() const;
    juce::File cacheFolder() const;
    void refreshCompiler() noexcept { haveCompiler = -1; }       // after installing / removing the free toolchain
    int builtCount() const noexcept { return built.load(); }

    ~NativeCompiler() override;

private:
    NativeCompiler();
    void run() override;
    sg::script::NativeSampleFn buildOrLoad (const std::string& cpp, juce::String& err);
    bool compile (const juce::File& cpp, const juce::File& lib, juce::String& err, juce::String* fullLog = nullptr,
                  bool userCode = false, bool executable = false);
    juce::File libFor (uint64_t key, const juce::String& prefix) const;
    void buildCpp (std::shared_ptr<sg::cpp::Module> m, bool probeOnly = false);
    std::deque<std::shared_ptr<sg::cpp::Module>> cppQueue;
    std::map<uint64_t, const sg::cpp::Abi*> cppLoaded;             // generated-source hash -> module

    juce::CriticalSection lock;
    std::deque<std::shared_ptr<const sg::script::Program>> queue;
    std::map<size_t, sg::script::NativeSampleFn> loaded;            // source hash -> function
    std::vector<std::unique_ptr<juce::DynamicLibrary>> libs;        // kept open for the app's lifetime
    juce::WaitableEvent wake;
    juce::String error;
    std::atomic<int> built { 0 };
    mutable std::atomic<int> haveCompiler { -1 };
};
}
