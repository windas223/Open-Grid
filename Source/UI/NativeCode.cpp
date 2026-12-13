// =============================================================================
//  Spectra Grid - native Code nodes (see NativeCode.h)
// =============================================================================
#include "NativeCode.h"
#include "FreeToolchain.h"

namespace sgui
{
using namespace sg;

#if JUCE_WINDOWS
static juce::File vcvars()
{
    juce::File vw ("C:\\Program Files (x86)\\Microsoft Visual Studio\\Installer\\vswhere.exe");
    if (! vw.existsAsFile()) return {};
    juce::ChildProcess cp;
   #if defined(_M_ARM64) && ! defined(_M_ARM64EC)
    // v21: an ARM64 build of Open Grid loads ARM64 code modules: the MSVC ARM64 tools (native, or the x64-hosted cross tools)
    const char* component = "Microsoft.VisualStudio.Component.VC.Tools.ARM64";
    const char* scripts[] = { "vcvarsarm64.bat", "vcvarsamd64_arm64.bat" };
   #else
    const char* component = "Microsoft.VisualStudio.Component.VC.Tools.x86.x64";
    const char* scripts[] = { "vcvars64.bat", "vcvars64.bat" };
   #endif
    if (! cp.start (juce::StringArray { vw.getFullPathName(), "-latest", "-products", "*", "-requires",
                                        component, "-property", "installationPath" })) return {};
    const auto p = cp.readAllProcessOutput().trim();
    cp.waitForProcessToFinish (8000);
    if (p.isEmpty()) return {};
    for (auto* sc : scripts)
        if (auto f = juce::File (p).getChildFile ("VC\\Auxiliary\\Build").getChildFile (sc); f.existsAsFile()) return f;
    return {};
}
#else
static juce::File unixCompiler()
{
   #if JUCE_MAC
    for (auto c : { "/usr/bin/clang++", "/opt/homebrew/opt/llvm/bin/clang++" }) if (juce::File (c).existsAsFile()) return juce::File (c);
   #endif
    juce::StringArray dirs; dirs.addTokens (juce::SystemStats::getEnvironmentVariable ("PATH", "/usr/bin:/usr/local/bin"), ":", "");
    dirs.add ("/usr/bin"); dirs.add ("/usr/local/bin");
    for (auto name : { "c++", "g++", "clang++" })
        for (auto& d : dirs)
            if (auto f = juce::File (d).getChildFile (name); d.isNotEmpty() && f.existsAsFile()) return f;
    return {};
}
#endif

NativeCompiler& NativeCompiler::get() { static NativeCompiler c; return c; }

// which compiler the Code nodes use: the free bundled Clang first (no Visual Studio needed, and it starts
// faster than MSVC's vcvars), then MSVC (Windows) or the system compiler (macOS / Linux)
enum class Cc { None, Free, Msvc, System };
static Cc pickCompiler()
{
    if (freetc::tools().hasCompiler()) return Cc::Free;
   #if JUCE_WINDOWS
    return vcvars().existsAsFile() ? Cc::Msvc : Cc::None;
   #else
    return unixCompiler().existsAsFile() ? Cc::System : Cc::None;
   #endif
}

void NativeCompiler::install()
{
    script::nativeHook() = [] (std::shared_ptr<const script::Program> p) { NativeCompiler::get().request (std::move (p)); };
    cpp::buildHook() = [] (std::shared_ptr<cpp::Module> m) { NativeCompiler::get().requestCpp (std::move (m)); };
    // v72 trust store for native code from patches (one source hash per line, per user, never shared)
    static const juce::File trustFile = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                                            .getChildFile ("Open Grid").getChildFile ("trusted_native_code.txt");
    cpp::isTrustedHook() = [] (uint64_t h)
    {
        static juce::CriticalSection cs; const juce::ScopedLock sl (cs);
        return trustFile.loadFileAsString().contains (juce::String::toHexString ((juce::int64) h));
    };
    cpp::trustHook() = [] (uint64_t h)
    {
        static juce::CriticalSection cs; const juce::ScopedLock sl (cs);
        const auto hex = juce::String::toHexString ((juce::int64) h);
        if (trustFile.loadFileAsString().contains (hex)) return;
        trustFile.getParentDirectory().createDirectory();
        trustFile.appendText (hex + "\n");
    };
}

juce::String NativeCompiler::compilerName() const
{
    switch (pickCompiler())
    {
        case Cc::Free:   return "Clang (free, " + freetc::tools().version + ")";
        case Cc::Msvc:   return "MSVC (Visual Studio)";
       #if ! JUCE_WINDOWS
        case Cc::System: return unixCompiler().getFileName();
       #else
        case Cc::System: break;
       #endif
        case Cc::None:   break;
    }
    return "no compiler - Options > Free C++ compiler... installs one";
}

static uint64_t fnv (const std::string& s) { return cpp::sourceHash (s); }

juce::File NativeCompiler::libFor (uint64_t key, const juce::String& prefix) const
{
   #if JUCE_WINDOWS
    const juce::String ext = ".dll";
   #elif JUCE_MAC
    const juce::String ext = ".dylib";
   #else
    const juce::String ext = ".so";
   #endif
    return cacheFolder().getChildFile (prefix + juce::String::toHexString ((juce::int64) key) + ext);
}

void NativeCompiler::requestCpp (std::shared_ptr<cpp::Module> m)
{
    if (m == nullptr || ! m->decl.ok()) return;
    const uint64_t key = fnv (cpp::generate (m->source, m->decl, false) + "|cppabi2-probed-v11");
    {
        const juce::ScopedLock sl (lock);
        if (auto it = cppLoaded.find (key); it != cppLoaded.end()) { m->setAbi (it->second); return; }   // instant
    }
    m->state.store (1);
    { const juce::ScopedLock sl (lock); cppQueue.push_back (std::move (m)); }
    wake.signal();
}

// compiler messages on the user's lines (the generated file says #line 1 "module.cpp" before the user's code)
static std::vector<cpp::Diag> parseCompilerOutput (const juce::String& out)
{
    std::vector<cpp::Diag> r;
    juce::StringArray lines; lines.addLines (out);
    for (auto& raw : lines)
    {
        const auto ln = raw.trim();
        cpp::Diag d;
        bool wrapper = false;
        juce::String file, rest;
        // GCC / clang:  module.cpp:12:5: error: message
        const int gi = ln.indexOf (".cpp:");
        // MSVC:  ...module.cpp(12,5): error C2065: message   or  module.cpp(12): error ...
        const int mi = ln.indexOf (".cpp(");
        if (gi > 0 && (mi < 0 || gi < mi))
        {
            file = ln.substring (0, gi + 4);
            auto t = ln.substring (gi + 5);
            d.line = t.getIntValue(); t = t.fromFirstOccurrenceOf (":", false, false);
            if (t.trimStart().containsOnly ("0123456789") == false && juce::CharacterFunctions::isDigit (t.trimStart()[0])) { d.col = t.getIntValue(); t = t.fromFirstOccurrenceOf (":", false, false); }
            rest = t.trim();
        }
        else if (mi > 0)
        {
            file = ln.substring (0, mi + 4);
            auto t = ln.substring (mi + 5);
            d.line = t.getIntValue();
            if (t.upToFirstOccurrenceOf (")", false, false).contains (",")) d.col = t.fromFirstOccurrenceOf (",", false, false).getIntValue();
            rest = t.fromFirstOccurrenceOf ("):", false, false).trim();
        }
        else continue;
        if (! (rest.startsWithIgnoreCase ("error") || rest.startsWithIgnoreCase ("fatal error") || rest.startsWithIgnoreCase ("warning"))) continue;
        d.error = ! rest.startsWithIgnoreCase ("warning");
        // drop "error:" / "error C2065:"
        d.message = rest.fromFirstOccurrenceOf (":", false, false).trim().toStdString();
        wrapper = ! file.endsWith ("module.cpp");
        if (wrapper)
        {
            if (! d.error) continue;
            d.message = "your code needs 'struct Voice' and 'void process (Voice&, const Context&, const Inputs&, Outputs&, const Params&, int n)'  ("
                        + d.message + ")";
            d.line = 1; d.col = 1;
        }
        if (d.line <= 0) d.line = 1;
        r.push_back (d);
        if (r.size() >= 40) break;
    }
    // errors first
    std::stable_sort (r.begin(), r.end(), [] (const cpp::Diag& a, const cpp::Diag& b) { return a.error && ! b.error; });
    return r;
}

bool NativeCompiler::validateDiscovery (const std::string& source, std::vector<cpp::Diag>& diagnostics)
{
    auto decl = cpp::parse (source);
    if (!decl.ok()) { diagnostics = decl.diags; return false; }
    auto module = std::make_shared<cpp::Module> (source, std::move (decl));
    buildCpp (module, true);
    diagnostics = module->errors();
    return module->state.load() == 2;
}

void NativeCompiler::buildCpp (std::shared_ptr<cpp::Module> m, bool probeOnly)
{
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    const std::string code = cpp::generate (m->source, m->decl, false);
    const uint64_t key = fnv (code + "|cppabi2-probed-v11");
    {
        const juce::ScopedLock sl (lock);
        if (!probeOnly) if (auto it = cppLoaded.find (key); it != cppLoaded.end()) { m->setAbi (it->second); return; }
    }
    if (! compilerAvailable())
    {
        cpp::Diag d; d.line = 1; d.message = "No C++ compiler found. Use Options > 'Free C++ compiler (LLVM Clang)...' to install a free one "
                                             "(Windows), or install the Xcode command line tools (macOS) / g++ (Linux).";
        m->setFailed ({ d }, d.message);
        return;
    }
    cacheFolder().createDirectory();
    auto lib = libFor (key, "sgc_");
    if (probeOnly || ! lib.existsAsFile())
    {
        auto src = lib.withFileExtension (".cpp");
        auto probeSource = juce::TemporaryFile (lib.withFileExtension (".probe.cpp"));
        auto probeBinary = juce::TemporaryFile (lib.withFileExtension (".probe.exe"));
        juce::String probe (code);
        probe += R"cpp(
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#endif
#include <initializer_list>

int main()
{
#if defined(_WIN32)
    const auto job = CreateJobObjectW (nullptr, nullptr);
    if (!job) return 4;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION cap {};
    cap.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    cap.ProcessMemoryLimit = 512u * 1024u * 1024u;
    if (!SetInformationJobObject (job, JobObjectExtendedLimitInformation, &cap, sizeof (cap))
        || !AssignProcessToJobObject (job, GetCurrentProcess())) return 4;
#else
    rlimit cap {};
    if (getrlimit (RLIMIT_AS, &cap) != 0) return 4;
    const rlim_t maximum = 512u * 1024u * 1024u;
    if (cap.rlim_cur > maximum) cap.rlim_cur = maximum;
    if (setrlimit (RLIMIT_AS, &cap) != 0) return 4;
#endif
    const auto* abi = sg_cpp_module();
    if (!abi) return 1;
    float data[32][64] {}, result[32][64] {};
    const float* in[32] {};
    float* out[32] {};
    float params[128] {};
    for (int p = 0; p < 32; ++p) { in[p] = data[p]; out[p] = result[p]; }
)cpp";
        for (size_t i = 0; i < m->decl.params.size() && i < 128; ++i)
            probe << "    params[" << juce::String (int (i)) << "] = " << juce::String (m->decl.params[i].defV, 16) << ";\n";
        probe += R"cpp(
    float defaults[128] {};
    for (int j=0;j<128;++j) defaults[j]=params[j];
    for (double rate : {44100.0, 48000.0, 96000.0})
    for (int scenario=0;scenario<4;++scenario)
    {
        auto* state = abi->create();
        if (!state) return 2;
        sg_cpp_context context {};
        context.sampleRate = rate;
        context.bpm = 120.0;
        context.note = 60.0f;
        context.freq = 261.6256f;
        context.gate = context.velocity = 1.0f;
        context.stackCount = 1;
)cpp";
        probe << "    context.channel = " << (m->decl.stereo && !m->decl.mono ? "-1" : "0") << ";\n";
        probe += R"cpp(
        for (int j=0;j<128;++j) params[j]=defaults[j];
)cpp";
        for (size_t j=0;j<m->decl.params.size() && j<128;++j)
        {
            const auto& p=m->decl.params[j];
            probe << "    if (scenario==1) params[" << juce::String(int(j)) << "]=" << juce::String(p.minV,16) << ";\n"
                  << "    if (scenario==2) params[" << juce::String(int(j)) << "]=" << juce::String(p.maxV,16) << ";\n";
        }
        probe += R"cpp(
        abi->noteOn (state, &context);
        for (int block = 0; block < 128; ++block)
        {
            for (auto& port : data)
                for (int i = 0; i < 64; ++i) port[i] = block < 64 ? (scenario==3 ? ((i==0 && block==0)?1.0f:0.0f) : 0.5f * std::sin (0.193f * (block * 64 + i))) : 0.0f;
            abi->process (state, &context, in, out, params, 64);
            for (const auto& port : result)
                for (float sample : port) if (!std::isfinite (sample) || std::abs(sample)>64.0f) return 3;
            context.sampleTime += 64;
        }
        abi->destroy (state);
    }
    return 0;
}
)cpp";
        juce::String probeError, probeLog;
        juce::ChildProcess child;
        if (!probeSource.getFile().replaceWithText (probe)
            || !compile (probeSource.getFile(), probeBinary.getFile(), probeError, &probeLog, true, true)
            || !child.start (juce::StringArray { probeBinary.getFile().getFullPathName() }, 0)
            || !child.waitForProcessToFinish (10000) || child.getExitCode() != 0)
        {
            if (child.isRunning()) child.kill();
            cpp::Diag d; d.line = 1;
            d.message = "Isolated native validation failed: " + (probeError.isNotEmpty()
                ? probeError.toStdString() : child.getExitCode() == 4 ? std::string ("could not establish the probe memory limit")
                : std::string ("the module crashed, timed out, or produced nonfinite or excessive output"));
            auto diagnostics = parseCompilerOutput (probeLog);
            if (diagnostics.empty()) diagnostics.push_back (d);
            m->setFailed (diagnostics, d.message);
            return;
        }
        if (probeOnly) { m->state.store (2); return; }
        src.replaceWithText (juce::String (code));
        auto tmp = lib.getSiblingFile (lib.getFileNameWithoutExtension() + "_tmp" + juce::String (juce::Random::getSystemRandom().nextInt (1 << 20)) + lib.getFileExtension());
        juce::String err, log;
        if (! compile (src, tmp, err, &log, true))
        {
            tmp.deleteFile();
            auto diags = parseCompilerOutput (log);
            if (diags.empty()) { cpp::Diag d; d.line = 1; d.message = err.toStdString(); diags.push_back (d); }
            m->setFailed (diags, log.toStdString());
            return;
        }
        if (! tmp.moveFileTo (lib)) lib = tmp;
        src.deleteFile();
    }
    auto dl = std::make_unique<juce::DynamicLibrary>();
    auto fail = [&] (const juce::String& msg) { cpp::Diag d; d.line = 1; d.message = msg.toStdString(); m->setFailed ({ d }, d.message); };
    if (! dl->open (lib.getFullPathName())) { lib.deleteFile(); fail ("could not load the compiled module"); return; }
    auto ver = (int (*)()) dl->getFunction ("sg_cpp_version");
    auto get = (const cpp::Abi* (*)()) dl->getFunction ("sg_cpp_module");
    const cpp::Abi* abi = (ver && get && ver() == 1) ? get() : nullptr;
    if (! cpp::abiOk (abi)) { dl->close(); lib.deleteFile(); fail ("stale compiled module - edit and try again"); return; }
    {
        const juce::ScopedLock sl (lock);
        libs.push_back (std::move (dl));
        cppLoaded[key] = abi;
        ++built;
    }
    m->buildSeconds = (juce::Time::getMillisecondCounterHiRes() - t0) * 0.001;
    m->setAbi (abi);
}

NativeCompiler::NativeCompiler() : juce::Thread ("SG native code") { startThread (juce::Thread::Priority::low); }

NativeCompiler::~NativeCompiler()
{
    script::nativeHook() = nullptr;
    cpp::buildHook() = nullptr;
    cpp::isTrustedHook() = nullptr; cpp::trustHook() = nullptr;
    signalThreadShouldExit(); wake.signal();
    stopThread (60000);          // a compile in flight finishes (a few seconds at most)
    // the libraries stay loaded: running programs may still point into them until the process exits
    for (auto& l : libs) l.release();
}

bool NativeCompiler::compilerAvailable() const
{
    if (haveCompiler < 0)
        haveCompiler = pickCompiler() != Cc::None ? 1 : 0;
    return haveCompiler == 1;
}

juce::String NativeCompiler::lastError() const { const juce::ScopedLock sl (lock); return error; }

juce::File NativeCompiler::cacheFolder() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
             .getChildFile ("Spectra Grid").getChildFile ("NativeCode");
}

void NativeCompiler::request (std::shared_ptr<const script::Program> p)
{
    if (p == nullptr || ! p->fastSample.ok) return;
    p->nativeState.store (1);
    {
        const juce::ScopedLock sl (lock);
        queue.push_back (std::move (p));
        while (queue.size() > 256) { queue.front()->nativeState.store (0); queue.pop_front(); }
    }
    wake.signal();
}

void NativeCompiler::run()
{
    while (! threadShouldExit())
    {
        std::shared_ptr<const script::Program> p;
        std::shared_ptr<cpp::Module> cm;
        {
            const juce::ScopedLock sl (lock);
            if (! cppQueue.empty()) { cm = cppQueue.front(); cppQueue.pop_front(); }
            else if (! queue.empty()) { p = queue.front(); queue.pop_front(); }
        }
        if (cm != nullptr)
        {
            // only the newest version of the same code matters: skip modules nobody holds any more
            if (cm.use_count() > 1) buildCpp (cm); else cm->state.store (0);
            continue;
        }
        if (p == nullptr) { wake.wait (500); continue; }
        if (p.use_count() <= 1) { continue; }                     // nobody uses it any more
        juce::String err;
        auto fn = buildOrLoad (script::generateCpp (p->fastSample), err);
        if (fn != nullptr) { p->native.store (fn, std::memory_order_release); p->nativeState.store (2); }
        else
        {
            p->nativeState.store (3);
            const juce::ScopedLock sl (lock);
            error = err;
        }
    }
}

script::NativeSampleFn NativeCompiler::buildOrLoad (const std::string& cpp, juce::String& err)
{
    const size_t h = std::hash<std::string>() (cpp + "|abi1");
    {
        const juce::ScopedLock sl (lock);
        if (auto it = loaded.find (h); it != loaded.end()) return it->second;
    }
    if (! compilerAvailable()) { err = "no C++ compiler found - Code nodes run on the register VM"; return nullptr; }
    auto dir = cacheFolder();
    dir.createDirectory();
   #if JUCE_WINDOWS
    const juce::String ext = ".dll";
   #elif JUCE_MAC
    const juce::String ext = ".dylib";
   #else
    const juce::String ext = ".so";
   #endif
    const auto stem = "sg_" + juce::String::toHexString ((juce::int64) h);
    auto lib = dir.getChildFile (stem + ext);
    if (! lib.existsAsFile())
    {
        auto src = dir.getChildFile (stem + ".cpp");
        src.replaceWithText (juce::String (cpp));
        auto tmp = dir.getChildFile (stem + "_tmp" + juce::String (juce::Random::getSystemRandom().nextInt (1 << 20)) + ext);
        if (! compile (src, tmp, err)) { tmp.deleteFile(); return nullptr; }
        if (! tmp.moveFileTo (lib)) lib = tmp;
        src.deleteFile();
    }
    auto dl = std::make_unique<juce::DynamicLibrary>();
    if (! dl->open (lib.getFullPathName())) { err = "could not load " + lib.getFileName(); lib.deleteFile(); return nullptr; }
    auto abi = (int (*)()) dl->getFunction ("sg_abi");
    auto fn = (script::NativeSampleFn) dl->getFunction ("sg_sample");
    if (abi == nullptr || fn == nullptr || abi() != 1) { err = "stale native library " + lib.getFileName(); dl->close(); lib.deleteFile(); return nullptr; }
    const juce::ScopedLock sl (lock);
    libs.push_back (std::move (dl));
    loaded[h] = fn;
    ++built;
    return fn;
}

bool NativeCompiler::compile (const juce::File& cpp, const juce::File& lib, juce::String& err, juce::String* fullLog,
                              bool userCode, bool executable)
{
    juce::ChildProcess cp;
    const bool useFree = pickCompiler() == Cc::Free;
   #if JUCE_WINDOWS
    juce::File bat;
    bool started = false;
    if (useFree)
    {
        auto args = freetc::sharedLibraryArgs (freetc::tools(), userCode);
        if (executable) args.removeString ("-shared");
        args.addArray ({ cpp.getFullPathName(), "-o", lib.getFullPathName() });
        started = cp.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr);
    }
    else
    {
    // MSVC: precise floating point (no contraction) so the results match the register VM bit for bit
    bat = cpp.getSiblingFile (cpp.getFileNameWithoutExtension() + ".bat");
    bat.replaceWithText ("@echo off\r\ncall \"" + vcvars().getFullPathName() + "\" >nul\r\ncd /d \"" + cpp.getParentDirectory().getFullPathName() + "\"\r\n"
                         "cl /nologo " + juce::String (userCode ? "/std:c++20 /O2 /fp:precise /W1" : "/std:c++17 /O2 /fp:precise")
                         + (executable ? " /EHsc" : " /LD /EHsc") + " /diagnostics:column \"" + cpp.getFileName() + "\" /Fe\"" + lib.getFullPathName()
                         + "\" /Fo\"" + cpp.getFileNameWithoutExtension() + ".obj\" /link /NOLOGO\r\n");
    started = cp.start (juce::StringArray { "cmd.exe", "/c", bat.getFullPathName() }, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr);
    }
   #else
    juce::StringArray args { (useFree ? freetc::tools().clangxx : unixCompiler()).getFullPathName() };
    if (userCode) args.addArray (juce::StringArray { "-std=c++20", "-O2", "-fPIC", "-Wall", "-Wno-unused-parameter", "-Wno-unused-function", "-fno-math-errno" });
    else args.addArray (juce::StringArray { "-std=c++17", "-O2", "-ffp-contract=off", "-fPIC", "-w" });
   #if JUCE_MAC
    if (!executable) args.add ("-dynamiclib");
   #else
    if (!executable) args.add ("-shared");
   #endif
    args.addArray (juce::StringArray { cpp.getFullPathName(), "-o", lib.getFullPathName() });
    const bool started = cp.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr);
   #endif
    if (! started) { err = "could not start the C++ compiler"; return false; }
    const auto out = cp.readAllProcessOutput();
    cp.waitForProcessToFinish (120000);
   #if JUCE_WINDOWS
    if (bat != juce::File()) bat.deleteFile();
    for (auto x : { ".obj", ".lib", ".exp" }) cpp.getSiblingFile (cpp.getFileNameWithoutExtension() + x).deleteFile();
    lib.getSiblingFile (lib.getFileNameWithoutExtension() + ".lib").deleteFile();
    lib.getSiblingFile (lib.getFileNameWithoutExtension() + ".exp").deleteFile();
   #endif
    if (fullLog != nullptr) *fullLog = out;
    if (cp.getExitCode() != 0 || ! lib.existsAsFile()) { err = "native build failed: " + out.trim().substring (0, 300); return false; }
    return true;
}
}
