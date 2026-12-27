// =============================================================================
//  Spectra Grid - in-app compiler (CMake driver, log / error parser, installer)
// =============================================================================
#include "BuildSystem.h"
#include "FreeToolchain.h"
#include "../Core/SGPanelFFT.h"
#include <regex>
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace sgui
{
namespace toolchain
{
static bool isWindows()
{
   #if JUCE_WINDOWS
    return true;
   #else
    return false;
   #endif
}

static juce::String runAndRead (const juce::StringArray& args, int timeoutMs = 8000)
{
    juce::ChildProcess cp;
    if (! cp.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr)) return {};
    auto out = cp.readAllProcessOutput();
    cp.waitForProcessToFinish (timeoutMs);
    return out;
}

static juce::File findInPath (const juce::String& exe)
{
    const auto path = juce::SystemStats::getEnvironmentVariable ("PATH", {});
    juce::StringArray dirs;
    dirs.addTokens (path, isWindows() ? ";" : ":", "\"");
    for (auto& d : dirs)
    {
        if (d.trim().isEmpty()) continue;
        juce::File f (juce::File::isAbsolutePath (d.trim()) ? d.trim() : juce::File::getCurrentWorkingDirectory().getChildFile (d.trim()).getFullPathName());
        auto c = f.getChildFile (isWindows() ? exe + ".exe" : exe);
        if (c.existsAsFile()) return c;
    }
    return {};
}

static juce::File vswhere()
{
    juce::File f ("C:\\Program Files (x86)\\Microsoft Visual Studio\\Installer\\vswhere.exe");
    return f.existsAsFile() ? f : juce::File();
}

static juce::File visualStudioDir()
{
    static juce::File cached;
    static bool done = false;
    if (done) return cached;
    done = true;
    auto vw = vswhere();
    if (vw == juce::File()) return {};
    const auto p = runAndRead ({ vw.getFullPathName(), "-latest", "-products", "*", "-requires",
                                 "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath" }).trim();
    if (p.isNotEmpty() && juce::File (p).isDirectory()) cached = juce::File (p);
    return cached;
}

bool hasVisualStudio() { return visualStudioDir().isDirectory(); }

bool hasVisualStudioArm64()
{
    const auto msvc = visualStudioDir().getChildFile ("VC").getChildFile ("Tools").getChildFile ("MSVC");
    if (! msvc.isDirectory()) return false;
    for (auto& v : msvc.findChildFiles (juce::File::findDirectories, false, "*"))
        for (auto host : { "Hostx64", "HostARM64" })
            if (v.getChildFile ("bin").getChildFile (host).getChildFile ("arm64").getChildFile ("cl.exe").existsAsFile()) return true;
    return false;
}

juce::File userClapFolder()
{
   #if JUCE_WINDOWS
    return juce::File::getSpecialLocation (juce::File::windowsLocalAppData).getChildFile ("Programs\\Common\\CLAP");
   #elif JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Audio/Plug-Ins/CLAP");
   #else
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".clap");
   #endif
}

juce::File findCMake()
{
   #if JUCE_WINDOWS
    // Visual Studio 2026 Community ships its own CMake (C++ CMake tools, part of the C++ desktop workload):
    // prefer it, it always knows the installed Visual Studio version
    if (auto vs = visualStudioDir(); vs.isDirectory())
    {
        auto c = vs.getChildFile ("Common7\\IDE\\CommonExtensions\\Microsoft\\CMake\\CMake\\bin\\cmake.exe");
        if (c.existsAsFile()) return c;
    }
   #endif
    if (auto& ft = freetc::tools(); ft.cmake.existsAsFile()) return ft.cmake;      // free bundled CMake
    if (auto f = findInPath ("cmake"); f.existsAsFile()) return f;
    juce::Array<juce::File> cands;
   #if JUCE_WINDOWS
    cands.add (juce::File ("C:\\Program Files\\CMake\\bin\\cmake.exe"));
   #elif JUCE_MAC
    cands.add (juce::File ("/opt/homebrew/bin/cmake")); cands.add (juce::File ("/usr/local/bin/cmake"));
    cands.add (juce::File ("/Applications/CMake.app/Contents/bin/cmake"));
   #else
    cands.add (juce::File ("/usr/bin/cmake")); cands.add (juce::File ("/usr/local/bin/cmake"));
   #endif
    for (auto& c : cands) if (c.existsAsFile()) return c;
    return {};
}

juce::File findNinja()
{
   #if JUCE_WINDOWS
    if (auto vs = visualStudioDir(); vs.isDirectory())
    {
        auto n = vs.getChildFile ("Common7\\IDE\\CommonExtensions\\Microsoft\\CMake\\Ninja\\ninja.exe");
        if (n.existsAsFile()) return n;
    }
   #endif
    if (auto& ft = freetc::tools(); ft.ninja.existsAsFile()) return ft.ninja;      // free bundled Ninja
    if (auto f = findInPath ("ninja"); f.existsAsFile()) return f;
    return {};
}

static juce::String windowsBuildArch (int arch)
{
    return arch == 2 ? "aarch64" : arch == 1 ? "x86_64" : freetc::targetArch();
}

bool hasFreeBuildTools (int arch)
{
    const auto& ft = freetc::tools();
    juce::File cc, cxx, rc;
    return ft.hasBuildTools() && ft.compilersFor (windowsBuildArch (arch), cc, cxx, rc) && cc.existsAsFile();
}

int resolveGenerator (int generator, int arch)
{
    if (generator != 0) return generator;
   #if JUCE_WINDOWS
    if (hasFreeBuildTools (arch)) return 5;
    const bool hasMsvc = windowsBuildArch (arch) == "aarch64" ? hasVisualStudioArm64() : hasVisualStudio();
    return hasMsvc && findCMake().existsAsFile() ? 2 : 5;
   #else
    juce::ignoreUnused (arch);
    return findNinja().existsAsFile() ? 1 : 3;
   #endif
}

juce::String cmakeVersion (const juce::File& cmake)
{
    if (! cmake.existsAsFile()) return {};
    return runAndRead ({ cmake.getFullPathName(), "--version" }).upToFirstOccurrenceOf ("\n", false, false).fromLastOccurrenceOf (" ", false, false).trim();
}

juce::String compilerDescription (int generator)
{
    if (generator == 5)
    {
        const auto& ft = freetc::tools();
        return ft.hasBuildTools() ? juce::String ("Free LLVM Clang + Ninja ") + ft.version
                                  : juce::String ("Free build toolchain not found. Use Get free compiler.");
    }
   #if JUCE_WINDOWS
    if (auto vs = visualStudioDir(); vs.isDirectory())
    {
        auto vw = vswhere();
        const auto nameStr = runAndRead ({ vw.getFullPathName(), "-latest", "-products", "*", "-property", "displayName" }).trim();
        return (nameStr.isNotEmpty() ? nameStr : juce::String ("Visual Studio")) + " - MSVC compiler + CMake + Ninja included"
               + (freetc::tools().hasBuildTools() ? juce::String ("  (free LLVM Clang also installed)") : juce::String());
    }
    if (generator == 2) return "Visual Studio C++ build tools not found";
    if (freetc::tools().hasBuildTools())
        return "Clang (free, " + freetc::tools().version + ") + CMake + Ninja - no Visual Studio needed";
    if (freetc::tools().hasCompiler())
        return "Clang (free) installed, but CMake / Ninja not found: 'Get free compiler' > tick BUILD tools";
    return "C++ compiler not found: click 'Get free compiler' (LLVM Clang, no Visual Studio needed) - or install Visual Studio 2026 Community";
   #elif JUCE_MAC
    const auto v = runAndRead ({ "/usr/bin/clang++", "--version" }).upToFirstOccurrenceOf ("\n", false, false).trim();
    return v.isNotEmpty() ? v : juce::String ("Xcode command line tools not found (run: xcode-select --install)");
   #else
    for (auto c : { "g++", "clang++" })
        if (auto f = findInPath (c); f.existsAsFile())
            return runAndRead ({ f.getFullPathName(), "--version" }).upToFirstOccurrenceOf ("\n", false, false).trim();
    return "no C++ compiler found (install g++ or clang++)";
   #endif
}

juce::File findSourceRoot (const juce::String& remembered)
{
    if (remembered.isNotEmpty() && Exporter::isSourceRoot (juce::File (remembered))) return juce::File (remembered);
   #if JUCE_WINDOWS
    // Both the standalone and a hosted VST3 can resolve the installer-managed SDK.
    const auto installed = juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory)
                               .getChildFile ("Open Grid/Build SDK");
    if (Exporter::isSourceRoot (installed)) return installed;
   #endif
    // the app normally lives inside the project: Builds/<IDE>/x64/Release/App/Spectra_grid.exe
    for (auto start : { juce::File::getSpecialLocation (juce::File::currentExecutableFile),
                        juce::File::getSpecialLocation (juce::File::currentApplicationFile),
                        juce::File::getCurrentWorkingDirectory() })
    {
        auto d = start.isDirectory() ? start : start.getParentDirectory();
        for (int i = 0; i < 10 && d != d.getParentDirectory(); ++i, d = d.getParentDirectory())
        {
            if (Exporter::isSourceRoot (d)) return d;
            if (Exporter::isSourceRoot (d.getChildFile ("Build SDK"))) return d.getChildFile ("Build SDK");
            if (Exporter::isSourceRoot (d.getChildFile ("Spectra_grid"))) return d.getChildFile ("Spectra_grid");
        }
    }
    return {};
}

bool isJuceDir (const juce::File& f)
{
    return f.getChildFile ("CMakeLists.txt").existsAsFile() && f.getChildFile ("modules/juce_core/juce_core.h").existsAsFile();
}

// the JUCE folder the Projucer uses (File > Global Paths)
static juce::File juceFromProjucerSettings()
{
    juce::Array<juce::File> files;
   #if JUCE_WINDOWS
    files.add (juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Projucer/Projucer.settings"));
   #elif JUCE_MAC
    files.add (juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support/Projucer/Projucer.settings"));
    files.add (juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Preferences/Projucer.settings"));
   #else
    files.add (juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".config/Projucer/Projucer.settings"));
   #endif
    for (auto& f : files)
    {
        if (! f.existsAsFile()) continue;
        const auto text = f.loadFileAsString();
        for (auto key : { "jucePath=\"", "defaultJuceModulePath=\"" })
        {
            int i = 0;
            while ((i = text.indexOf (i, key)) >= 0)
            {
                // whole-attribute match only (skip e.g. "windowsJucePath")
                if (i > 0 && juce::CharacterFunctions::isLetter (text[i - 1])) { ++i; continue; }
                const auto start = i + (int) std::strlen (key);
                auto path = text.substring (start, text.indexOfChar (start, '"'))
                                .replace ("&amp;", "&").replace ("&apos;", "'").replace ("&quot;", "\"");
                juce::File d (path);
                if (juce::String (key).startsWith ("default")) d = d.getParentDirectory();
                if (d.getChildFile ("modules/juce_core/juce_core.h").existsAsFile()) return d;
                i = start;
            }
        }
    }
    return {};
}

juce::File findJuce (const juce::File& sourceRoot, const juce::String& remembered)
{
    if (Exporter::isSourceRoot (sourceRoot))
    {
        const auto bundled = sourceRoot.getChildFile ("JUCE");
        if (isJuceDir (bundled)) return bundled;
    }
    if (remembered.isNotEmpty() && isJuceDir (juce::File (remembered))) return juce::File (remembered);
    for (auto var : { "JUCE_DIR", "JUCE_PATH", "JUCE_ROOT" })
    {
        const auto env = juce::SystemStats::getEnvironmentVariable (var, {});
        if (env.isNotEmpty() && isJuceDir (juce::File (env))) return juce::File (env);
    }
    if (auto p = juceFromProjucerSettings(); isJuceDir (p)) return p;

    // a folder that looks like JUCE: "JUCE", "juce", "JUCE-9.0.5", "juce/JUCE" ...
    auto check = [] (const juce::File& d) -> juce::File
    {
        if (isJuceDir (d)) return d;
        if (isJuceDir (d.getChildFile ("JUCE"))) return d.getChildFile ("JUCE");
        return {};
    };
    auto scan = [&] (const juce::File& parent) -> juce::File
    {
        if (! parent.isDirectory()) return {};
        for (auto& c : parent.findChildFiles (juce::File::findDirectories, false, "*"))
            if (c.getFileName().containsIgnoreCase ("juce"))
                if (auto r = check (c); r != juce::File()) return r;
        return {};
    };
    // around the project (the original layout is ../../../juce/JUCE)
    if (sourceRoot != juce::File())
    {
        auto d = sourceRoot;
        for (int i = 0; i < 6 && d != d.getParentDirectory(); ++i)
        {
            d = d.getParentDirectory();
            if (auto r = scan (d); r != juce::File()) return r;
        }
    }
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    juce::Array<juce::File> roots { home, home.getChildFile ("Documents"), home.getChildFile ("source/repos"), home.getChildFile ("Desktop"),
                                    home.getChildFile ("Downloads"), home.getChildFile ("dev"), home.getChildFile ("src"), home.getChildFile ("Projects") };
   #if JUCE_WINDOWS
    for (auto drive : { "C:\\", "D:\\", "E:\\", "F:\\" }) { roots.add (juce::File (drive)); roots.add (juce::File (drive).getChildFile ("SDKs")); roots.add (juce::File (drive).getChildFile ("dev")); }
   #else
    roots.add (juce::File ("/opt")); roots.add (juce::File ("/usr/local"));
   #endif
    for (auto& r : roots) if (auto j = scan (r); j != juce::File()) return j;
    return {};
}

juce::File userVST3Folder()
{
   #if JUCE_WINDOWS
    return juce::File::getSpecialLocation (juce::File::windowsLocalAppData).getChildFile ("Programs\\Common\\VST3");
   #elif JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Audio/Plug-Ins/VST3");
   #else
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".vst3");
   #endif
}

bool parseIssue (const juce::String& lineIn, BuildIssue& out)
{
    auto line = lineIn.trim();
    if (line.isEmpty()) return false;
    // MSBuild appends " [C:\...\Project.vcxproj]"
    if (line.endsWithChar (']') && line.contains (" [")) line = line.upToLastOccurrenceOf (" [", false, false);
    const std::string s = line.toStdString();
    std::smatch m;
    static const std::regex msvc (R"(^(.+?)\((\d+)(?:,(\d+))?\)\s*:\s*(fatal error|error|warning)\s+([A-Z]+\d+)\s*:\s*(.*)$)");
    static const std::regex gcc (R"(^(.+?):(\d+):(?:(\d+):)?\s*(fatal error|error|warning):\s*(.*)$)");
    static const std::regex link (R"(^(.*?)\s*:\s*(fatal error|error)\s+(LNK\d+)\s*:\s*(.*)$)");
    static const std::regex cmakeErr (R"(^CMake (Error|Warning)(?: \(dev\))? at (.+?):(\d+))");
    if (std::regex_search (s, m, msvc))
    {
        out = {}; out.file = m[1].str(); out.line = std::stoi (m[2].str()); out.col = m[3].matched ? std::stoi (m[3].str()) : 0;
        out.isError = m[4].str() != "warning"; out.code = m[5].str(); out.message = m[6].str(); return true;
    }
    if (std::regex_search (s, m, gcc) && ! juce::String (m[1].str()).startsWith ("In file included"))
    {
        out = {}; out.file = m[1].str(); out.line = std::stoi (m[2].str()); out.col = m[3].matched ? std::stoi (m[3].str()) : 0;
        out.isError = m[4].str() != "warning"; out.message = m[5].str(); return true;
    }
    if (std::regex_search (s, m, link))
    {
        out = {}; out.file = m[1].str(); out.isError = true; out.code = m[3].str(); out.message = m[4].str(); return true;
    }
    if (std::regex_search (s, m, cmakeErr))
    {
        out = {}; out.file = m[2].str(); out.line = std::stoi (m[3].str()); out.isError = m[1].str() == "Error"; out.code = "CMake";
        out.message = "CMake " + juce::String (m[1].str()).toLowerCase() + " (see log)"; return true;
    }
    if (line.contains ("undefined reference to") || line.contains ("ld: error") || line.contains ("collect2: error") || line.startsWith ("ld: "))
    {
        out = {}; out.isError = ! line.startsWith ("ld: warning"); out.code = "link"; out.message = line; return true;
    }
    return false;
}

juce::PropertiesFile& settings()
{
    static std::unique_ptr<juce::PropertiesFile> pf;
    if (! pf)
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "SpectraGridBuild";
        o.filenameSuffix = ".settings";
        o.folderName = "SpectraGrid";
        o.osxLibrarySubFolder = "Application Support";
        pf = std::make_unique<juce::PropertiesFile> (o);
    }
    return *pf;
}
} // namespace toolchain

//==============================================================================
struct BuildRunner::RunThread : juce::Thread
{
    juce::File exe;
    juce::ChildProcess cp;
    juce::CriticalSection lock;
    juce::StringArray lines;
    std::atomic<bool> stoppedByUser { false };
    RunThread (juce::File e) : juce::Thread ("SG standalone run"), exe (std::move (e)) {}
    ~RunThread() override { cp.kill(); stopThread (3000); }
    void add (const juce::String& l) { const juce::ScopedLock sl (lock); lines.add (l); }
    void run() override
    {
        add ("> " + exe.getFullPathName());
        if (! cp.start (juce::StringArray { exe.getFullPathName() }, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
        { add ("Could not start the standalone."); return; }
        const auto t0 = juce::Time::getMillisecondCounter();
        char buf[2048]; juce::String part;
        while (! threadShouldExit())
        {
            const int n = cp.readProcessOutput (buf, sizeof (buf));
            if (n <= 0) { if (! cp.isRunning()) break; wait (20); continue; }
            part += juce::String::fromUTF8 (buf, n);
            while (part.containsChar ('\n')) { add (part.upToFirstOccurrenceOf ("\n", false, false).trimEnd()); part = part.fromFirstOccurrenceOf ("\n", false, false); }
        }
        if (part.isNotEmpty()) add (part);
        const auto code = cp.getExitCode();
        if (stoppedByUser) { add ("Stopped by user after " + juce::String ((juce::Time::getMillisecondCounter() - t0) / 1000.0, 1) + " s (it was still running)"); return; }
        juce::String why;
        if (code == 0xC0000005u) why = "  -> ACCESS VIOLATION (crash). Build in Debug and attach Visual Studio for a stack trace.";
        else if (code == 0xC0000409u) why = "  -> stack buffer overrun / abort()";
        else if (code == 0xC00000FDu) why = "  -> stack overflow";
        else if (code != 0 && ! threadShouldExit()) why = "  -> non-zero exit";
        add ("Process finished after " + juce::String ((juce::Time::getMillisecondCounter() - t0) / 1000.0, 1) + " s, exit code "
             + juce::String (code) + " (0x" + juce::String::toHexString ((int) code) + ")" + why);
    }
};

BuildRunner::BuildRunner() : juce::Thread ("SG build") {}
BuildRunner::~BuildRunner() { *alive = false; cancel(); stopThread (10000); runner.reset(); }

juce::String BuildRunner::getStage() const { const juce::ScopedLock sl (lock); return stage; }
void BuildRunner::setStage (const juce::String& s) { { const juce::ScopedLock sl (lock); stage = s; } addLine ("==== " + s, false); }
std::vector<BuildIssue> BuildRunner::getIssues() const { const juce::ScopedLock sl (lock); return issues; }
juce::Array<juce::File> BuildRunner::getProducts() const { const juce::ScopedLock sl (lock); return products; }
juce::File BuildRunner::getProjectDir() const { const juce::ScopedLock sl (lock); return projectDir; }
double BuildRunner::getElapsed() const
{
    if (startMs == 0) return 0;
    return ((state.load() == State::Running ? juce::Time::getMillisecondCounter() : endMs) - startMs) / 1000.0;
}
void BuildRunner::drainLines (juce::StringArray& dest) { const juce::ScopedLock sl (lock); dest.addArray (pending); pending.clear(); }

void BuildRunner::addLine (const juce::String& l, bool fromTool)
{
    BuildIssue is;
    const bool isIssue = fromTool && toolchain::parseIssue (l, is);
    const juce::ScopedLock sl (lock);
    pending.add (l);
    if (isIssue)
    {
        bool dup = false;
        for (auto& e : issues) if (e.file == is.file && e.line == is.line && e.message == is.message) { dup = true; break; }
        if (! dup && issues.size() < 2000) issues.push_back (is);
    }
    if (! fromTool) return;
    // progress: Ninja "[12/345]", Make "[ 42%]", MSBuild prints each compiled .cpp on its own line
    const auto t = l.trim();
    if (t.startsWithChar ('[') && t.containsChar ('/') && t.indexOfChar (']') > 0)
    {
        const auto in = t.substring (1, t.indexOfChar (']'));
        const int a = in.upToFirstOccurrenceOf ("/", false, false).getIntValue(), b = in.fromFirstOccurrenceOf ("/", false, false).getIntValue();
        if (b > 0) progress = 0.1f + 0.85f * (float) a / (float) b;
    }
    else if (t.startsWithChar ('[') && t.contains ("%]"))
        progress = 0.1f + 0.85f * (float) t.substring (1, t.indexOfChar ('%')).trim().getIntValue() / 100.0f;
    else if (! t.containsChar (' ') && (t.endsWith (".cpp") || t.endsWith (".mm") || t.endsWith (".c")))
        progress = juce::jmin (0.95f, 0.1f + 0.85f * (float) ++compiledUnits / (float) expectedUnits);
}

void BuildRunner::start (const BuildSettings& s, const juce::String& patchXml)
{
    if (isBusy()) return;
    stopThread (2000);
    {
        const juce::ScopedLock sl (lock);
        cfg = s; patch = patchXml; issues.clear(); products.clear(); pending.clear(); stage = "Starting";
    }
    exportOnlyMode = false;
    progress = 0.0f; compiledUnits = 0;
    startMs = juce::Time::getMillisecondCounter(); endMs = startMs;
    state = State::Running;
    startThread();
}

void BuildRunner::exportOnly (const BuildSettings& s, const juce::String& patchXml)
{
    if (isBusy()) return;
    stopThread (2000);
    { const juce::ScopedLock sl (lock); cfg = s; patch = patchXml; issues.clear(); products.clear(); pending.clear(); }
    exportOnlyMode = true;
    progress = 0.0f;
    startMs = juce::Time::getMillisecondCounter(); endMs = startMs;
    state = State::Running;
    startThread();
}

struct BuildRunner::CommandProcess
{
#if JUCE_WINDOWS
    struct Handle
    {
        HANDLE value = nullptr;
        ~Handle() { if (value != nullptr && value != INVALID_HANDLE_VALUE) CloseHandle (value); }
    };
    Handle job, process, output;

    bool start (const juce::StringArray& args)
    {
        job.value = CreateJobObjectW (nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job.value == nullptr || ! SetInformationJobObject (job.value, JobObjectExtendedLimitInformation, &limits, sizeof (limits)))
            return false;

        SECURITY_ATTRIBUTES inherit { sizeof (SECURITY_ATTRIBUTES), nullptr, TRUE };
        Handle write, input;
        if (! CreatePipe (&output.value, &write.value, &inherit, 0)
            || ! SetHandleInformation (output.value, HANDLE_FLAG_INHERIT, 0))
            return false;
        input.value = CreateFileW (L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (input.value == INVALID_HANDLE_VALUE) return false;

        std::wstring command;
        for (const auto& arg : args)
        {
            if (! command.empty()) command += L' ';
            command += L'"';
            size_t slashes = 0;
            for (const wchar_t c : std::wstring (arg.toWideCharPointer()))
            {
                if (c == L'\\') { ++slashes; continue; }
                command.append (c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
                command += c;
                slashes = 0;
            }
            command.append (2 * slashes, L'\\');
            command += L'"';
        }
        STARTUPINFOW startup {};
        startup.cb = sizeof (startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = input.value;
        startup.hStdOutput = startup.hStdError = write.value;
        PROCESS_INFORMATION pi {};
        if (! CreateProcessW (nullptr, command.data(), nullptr, nullptr, TRUE,
                             CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &pi))
            return false;
        process.value = pi.hProcess;
        Handle thread { pi.hThread };
        if (! AssignProcessToJobObject (job.value, process.value) || ResumeThread (thread.value) == (DWORD) -1)
        {
            TerminateProcess (process.value, 1);
            return false;
        }
        return true;
    }
    void kill() { TerminateJobObject (job.value, 1); }
    bool isRunning() { return WaitForSingleObject (process.value, 0) == WAIT_TIMEOUT; }
    int readProcessOutput (void* dst, int size)
    {
        DWORD available = 0, read = 0;
        if (PeekNamedPipe (output.value, nullptr, 0, nullptr, &available, nullptr) && available > 0)
            ReadFile (output.value, dst, std::min (available, (DWORD) size), &read, nullptr);
        return (int) read;
    }
    void waitForProcessToFinish (int milliseconds) { WaitForSingleObject (process.value, (DWORD) milliseconds); }
    int getExitCode()
    {
        DWORD code = 1;
        GetExitCodeProcess (process.value, &code);
        return (int) code;
    }
#else
    juce::ChildProcess child;
    bool start (const juce::StringArray& args) { return child.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr); }
    void kill() { child.kill(); }
    bool isRunning() { return child.isRunning(); }
    int readProcessOutput (void* dst, int size) { return child.readProcessOutput (dst, size); }
    void waitForProcessToFinish (int milliseconds) { child.waitForProcessToFinish (milliseconds); }
    int getExitCode() { return (int) child.getExitCode(); }
#endif
};

void BuildRunner::cancel()
{
    signalThreadShouldExit();
    const juce::ScopedLock sl (lock);
    if (activeChild != nullptr) activeChild->kill();
}

bool BuildRunner::runCommand (const juce::StringArray& args, const juce::String& what)
{
    if (threadShouldExit()) return false;
    addLine ("> " + args.joinIntoString (" "), false);
    CommandProcess cp;
    if (! cp.start (args))
    {
        addLine ("error: could not start " + args[0], false);
        const juce::ScopedLock sl (lock);
        issues.push_back ({ {}, 0, 0, true, "tool", "Could not start " + what + " (" + args[0] + ")" });
        return false;
    }
    {
        const juce::ScopedLock sl (lock);
        activeChild = &cp;
        if (threadShouldExit()) cp.kill();
    }
    char buf[4096]; juce::String part;
    for (;;)
    {
        const int n = cp.readProcessOutput (buf, sizeof (buf));
        if (n <= 0)
        {
            if (! cp.isRunning()) break;
            if (threadShouldExit()) { cp.kill(); break; }
            wait (15);
            continue;
        }
        part += juce::String::fromUTF8 (buf, n);
        part = part.replace ("\r\n", "\n").replaceCharacter ('\r', '\n');
        while (part.containsChar ('\n'))
        {
            addLine (part.upToFirstOccurrenceOf ("\n", false, false));
            part = part.fromFirstOccurrenceOf ("\n", false, false);
        }
        if (threadShouldExit()) { cp.kill(); break; }
    }
    if (part.isNotEmpty()) addLine (part);
    cp.waitForProcessToFinish (5000);
    { const juce::ScopedLock sl (lock); activeChild = nullptr; }
    const auto code = cp.getExitCode();
    if (threadShouldExit()) return false;
    if (code != 0) addLine (what + " failed (exit code " + juce::String (code) + ")", false);
    return code == 0;
}

static juce::File workRoot (const BuildSettings& s)
{
    const auto key = juce::String::toHexString (s.outputParent.getFullPathName().hashCode64());
    return freetc::sharedRoot().getParentDirectory().getChildFile ("BuildCache").getChildFile (key);
}

// Staged and live products are on the same volume. Never copy over a loaded
// binary or partially remove a bundle when a host holds an open handle.
static bool renameProduct (const juce::File& from, const juce::File& to)
{
   #if JUCE_WINDOWS
    return MoveFileExW (from.getFullPathName().toWideCharPointer(),
                        to.getFullPathName().toWideCharPointer(), 0) != 0;
   #else
    return ! to.exists() && from.moveFileTo (to);
   #endif
}

static juce::Result replaceProduct (const juce::File& staged, const juce::File& dest)
{
    if (dest.isSymbolicLink() || dest.getParentDirectory().isSymbolicLink())
        return juce::Result::fail ("Linked output: " + dest.getFullPathName());
    if (auto result = dest.getParentDirectory().createDirectory(); result.failed()) return result;
    if (! dest.exists())
        return renameProduct (staged, dest) ? juce::Result::ok() : juce::Result::fail ("Cannot publish " + dest.getFullPathName());
    if (staged.existsAsFile() && dest.existsAsFile() && staged.hasIdenticalContentTo (dest))
        return juce::Result::ok();

    const auto previous = dest.getSiblingFile (".og-old-" + juce::Uuid().toString());
    if (! renameProduct (dest, previous))
        return juce::Result::fail ("Cannot replace " + dest.getFullPathName());
    if (! renameProduct (staged, dest))
    {
        if (! renameProduct (previous, dest))
            return juce::Result::fail ("Previous product preserved at " + previous.getFullPathName());
        return juce::Result::fail ("Could not publish " + dest.getFullPathName());
    }
    if (! previous.moveToTrash())
        return juce::Result::fail ("Updated, previous copy retained at " + previous.getFullPathName());
    return juce::Result::ok();
}

juce::Result BuildRunner::publishProducts (const BuildSettings& s)
{
    const auto target = Exporter::targetName (s.opts);
    const auto output = s.outputParent.getChildFile (target);
    const auto art = projectDir.getChildFile ("build").getChildFile (target + "_artefacts")
                               .getChildFile (s.release ? "Release" : "Debug");
    const auto stagingDir = s.outputParent.getNonexistentChildFile (".og-" + juce::Uuid().toString().substring (0, 8), "", false);
    if (auto result = stagingDir.createDirectory(); result.failed()) return result;
    const auto cleanup = juce::ScopeGuard ([&] { if (stagingDir.exists()) stagingDir.deleteRecursively(); });
    juce::Array<juce::File> published;
    struct Format { bool enabled; const char* folder; const char* suffix; };
    const Format formats[] {
        { s.opts.vst3, "VST3", ".vst3" }, { s.opts.clap, "CLAP", ".clap" },
        { s.opts.lv2, "LV2", ".lv2" }, { s.opts.au, "AU", ".component" },
       #if JUCE_WINDOWS
        { s.opts.standalone, "Standalone", ".exe" }
       #elif JUCE_MAC
        { s.opts.standalone, "Standalone", ".app" }
       #else
        { s.opts.standalone, "Standalone", "" }
       #endif
    };
    for (const auto& fmt : formats)
    {
        if (! fmt.enabled) continue;
        const auto dir = art.getChildFile (fmt.folder);
        const auto file = dir.getChildFile (s.opts.name + fmt.suffix);
        if (file.getParentDirectory() != dir || ! file.exists()
            || (file.existsAsFile() && file.getSize() == 0))
            return juce::Result::fail ("Missing product: " + file.getFullPathName());
        if (file.hasFileExtension ("lv2"))
        {
            bool binary = false;
            for (const auto& f : file.findChildFiles (juce::File::findFiles, false, "*.dll;*.so;*.dylib"))
                binary |= f.getSize() > 0;
            if (! binary || file.getChildFile ("manifest.ttl").getSize() == 0)
                return juce::Result::fail ("Incomplete LV2 bundle: " + file.getFullPathName());
        }
        const auto relative = juce::String (fmt.folder) + "/" + file.getFileName();
        const auto copy = stagingDir.getChildFile (relative);
        if (! copy.getParentDirectory().createDirectory()
            || ! (file.isDirectory() ? file.copyDirectoryTo (copy) : file.copyFileTo (copy)))
            return juce::Result::fail ("Cannot copy product: " + file.getFullPathName());
        published.add (output.getChildFile (relative));
    }
    if (published.isEmpty()) return juce::Result::fail ("No output formats selected");
    if (threadShouldExit()) return juce::Result::fail ("Cancelled");

    const auto root = workRoot (s);
    const auto marker = root.getChildFile (target + ".published");
    const auto previousFiles = juce::StringArray::fromLines (marker.loadFileAsString());
    const bool managed = previousFiles[0] == output.getFullPathName();
    juce::StringArray nextFiles;
    nextFiles.add (output.getFullPathName());
    if (output.isSymbolicLink()) return juce::Result::fail ("Linked output folder: " + output.getFullPathName());
    if (auto result = output.createDirectory(); result.failed()) return result;
    auto warn = [this] (const juce::String& message)
    {
        addLine ("warning: " + message, false);
        const juce::ScopedLock sl (lock);
        issues.push_back ({ {}, 0, 0, false, "output", message });
    };

    // Leave the project and format directories in place, even when Explorer
    // has them open. Only replace the specific files/bundles from this build.
    juce::Array<juce::File> ready;
    for (const auto& dest : published)
    {
        const auto relative = dest.getRelativePathFrom (output);
        const auto staged = stagingDir.getChildFile (relative);
        if (dest.exists() && ! managed)
        {
            // A cache reset loses the marker. Never replace arbitrary files of
            // the same name unless this is a recognisable prior product.
            if (dest.isDirectory() != staged.isDirectory() || dest.isSymbolicLink())
                return juce::Result::fail ("Unexpected output type: " + dest.getFullPathName());
        }
        auto result = replaceProduct (staged, dest);
        if (result.wasOk() || ! staged.exists())
        {
            ready.add (dest);
            nextFiles.add (relative);
            if (result.failed()) warn (result.getErrorMessage());
            continue;
        }
        // Keep a complete new copy available without installing a duplicate
        // in a plugin scan path. The original CMake artifact is untouched.
        const auto built = art.getChildFile (relative);
        ready.add (built);
        if (managed && previousFiles.contains (relative)) nextFiles.add (relative);
        warn (result.getErrorMessage() + ". New build: " + built.getFullPathName()
              + ". Close the plugin or standalone and rebuild to retry.");
    }
    published = ready;
    if (managed)
        for (const auto& fmt : formats)
        {
            if (fmt.enabled) continue;
            const auto dir = output.getChildFile (fmt.folder);
            const auto old = dir.getChildFile (s.opts.name + fmt.suffix);
            if (dir.isSymbolicLink() || old.isSymbolicLink() || old.getParentDirectory() != dir || ! old.exists()) continue;
            const auto relative = old.getRelativePathFrom (output);
            if (! previousFiles.contains (relative) && previousFiles.size() != 1) continue;
            if (! old.moveToTrash())
            {
                nextFiles.add (relative);
                warn ("Previous format still in use: " + old.getFullPathName());
            }
            else if (dir.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0) dir.deleteFile();
        }
    if (! marker.replaceWithText (nextFiles.joinIntoString ("\n"))) addLine ("warning: cannot record output path", false);
    { const juce::ScopedLock sl (lock); products = published; }
    return juce::Result::ok();
}

juce::File BuildRunner::getSolutionFile() const
{
    const auto b = getProjectDir().getChildFile ("build");
    const auto slns = b.isDirectory() ? b.findChildFiles (juce::File::findFiles, false, "*.sln;*.slnx") : juce::Array<juce::File>();
    return slns.isEmpty() ? juce::File() : slns.getFirst();
}

juce::File BuildRunner::getStandaloneExecutable() const
{
    for (auto& f : getProducts())
    {
        if (f.getParentDirectory().getFileName() != "Standalone") continue;
        if (f.getFileExtension() == ".app") return f.getChildFile ("Contents/MacOS").getChildFile (f.getFileNameWithoutExtension());
        return f;
    }
    return {};
}

bool BuildRunner::installProducts()
{
    bool ok = true;
    for (auto& f : getProducts())
    {
        const auto ext = f.getFileExtension().toLowerCase();
        if (ext != ".vst3" && ext != ".clap") continue;
        auto destDir = ext == ".clap" ? toolchain::userClapFolder() : toolchain::userVST3Folder();
        destDir.createDirectory();
        auto dest = destDir.getChildFile (f.getFileName());
        if (dest == f) continue;
        const auto staged = destDir.getChildFile (".og-install-" + juce::Uuid().toString());
        const auto cleanup = juce::ScopeGuard ([&] { if (staged.exists()) staged.deleteRecursively(); });
        const bool copied = f.isDirectory() ? f.copyDirectoryTo (staged) : f.copyFileTo (staged);
        const bool r = copied && replaceProduct (staged, dest).wasOk();
        addLine (r ? "Installed " + f.getFileName() + " -> " + dest.getFullPathName()
                   : "warning: could not install " + f.getFileName() + " to " + destDir.getFullPathName() + " (is the plugin open in a host?)", false);
        ok &= r;
    }
    return ok;
}

void BuildRunner::run()
{
    BuildSettings s; juce::String xml;
    { const juce::ScopedLock sl (lock); s = cfg; xml = patch; }
    auto finish = [this] (State st)
    {
        endMs = juce::Time::getMillisecondCounter();
        if (st == State::Succeeded) progress = 1.0f;
        setStage (st == State::Succeeded ? "Done" : st == State::Cancelled ? "Cancelled" : "Failed");
        state = st;
    };

    // 1. export the project (only changed files are rewritten, so rebuilds are incremental)
    setStage ("Exporting project");
    if (! Exporter::isSourceRoot (s.sourceRoot))
    {
        addLine ("error: Open Grid sources not found. Set the 'Sources' folder (the one containing Source/Core).", false);
        { const juce::ScopedLock sl (lock); issues.push_back ({ {}, 0, 0, true, "setup", "Open Grid source folder not set" }); }
        return finish (State::Failed);
    }
    if (s.opts.clap && ! exportOnlyMode)
    {
        if (! freetc::Tools::validClapSdk (s.opts.clapExtDir))
        {
            setStage ("Preparing CLAP SDK");
            auto& installer = freetc::Installer::get();
            const auto installed = freetc::sharedRoot().getChildFile ("clap-juce-extensions");
            while (! freetc::Tools::validClapSdk (installed))
            {
                if (threadShouldExit()) return finish (State::Cancelled);
                if (! installer.startClapDownload()) { wait (100); continue; }
                setStage ("Downloading CLAP SDK");
                addLine ("Downloading CLAP SDK and dependencies from GitHub...", false);
                while (installer.isBusy())
                {
                    if (threadShouldExit()) { installer.cancelClapDownload(); return finish (State::Cancelled); }
                    wait (100);
                }
                juce::StringArray messages;
                installer.drainLog (messages);
                for (const auto& line : messages) addLine (line, false);
                if (threadShouldExit() || installer.getState() == freetc::Installer::State::Cancelled)
                    return finish (State::Cancelled);
                if (! freetc::Tools::validClapSdk (installed))
                {
                    const juce::String message = "Automatic CLAP SDK installation failed. Check the build log and retry.";
                    addLine ("error: " + message, false);
                    { const juce::ScopedLock sl (lock); issues.push_back ({ {}, 0, 0, true, "setup", message }); }
                    return finish (State::Failed);
                }
            }
            s.opts.clapExtDir = installed;
            setStage ("Exporting project");
        }
        addLine ("CLAP SDK ready: " + s.opts.clapExtDir.getFullPathName(), false);
    }
    if (s.opts.vulkanFFT && ! exportOnlyMode && ! s.configureOnly)
    {
        setStage ("Compiling and testing Vulkan FFT");
        try
        {
            sg::vulkan::PanelFFT fft;
            const bool ok = fft.validate ([this] { return threadShouldExit(); });
            addLine (ok ? "Vulkan FFT verified on " + juce::String (fft.context.info().device)
                        : "Vulkan FFT unavailable on build machine. CPU fallback: " + juce::String (fft.context.info().status), false);
        }
        catch (...) { addLine ("Vulkan FFT test failed. CPU fallback enabled.", false); }
        if (threadShouldExit()) return finish (State::Cancelled);
        setStage ("Exporting project");
    }
    if (auto snapshot = juce::parseXML (xml))
    {
        int nodes = 0, widgets = 0;
        for (auto* node : snapshot->getChildWithTagNameIterator ("Node")) { juce::ignoreUnused (node); ++nodes; }
        if (auto* panel = snapshot->getChildByName ("SGPanel"))
            for (auto* widget : panel->getChildWithTagNameIterator ("W")) { juce::ignoreUnused (widget); ++widgets; }
        addLine ("Product snapshot: " + juce::String (nodes) + " DSP modules | " + juce::String (widgets)
                 + " UI widgets | " + juce::String::toHexString (xml.hashCode64()), false);
    }
    juce::File jucer;
    const auto err = Exporter::writeProject (s.opts, s.sourceRoot, exportOnlyMode ? s.outputParent.getChildFile ("Projects") : workRoot (s), xml, jucer);
    if (err.isNotEmpty())
    {
        addLine ("error: " + err, false);
        { const juce::ScopedLock sl (lock); issues.push_back ({ {}, 0, 0, true, "export", err }); }
        return finish (State::Failed);
    }
    { const juce::ScopedLock sl (lock); projectDir = jucer.getParentDirectory(); }
    addLine ("Project: " + projectDir.getFullPathName() + "  (" + jucer.getFileName() + " + CMakeLists.txt)", false);
    expectedUnits = juce::jmax (1, (int) projectDir.getChildFile ("Source").findChildFiles (juce::File::findFiles, true, "*.cpp").size() + 16);
    progress = 0.05f;
    if (exportOnlyMode) return finish (State::Succeeded);
    if (threadShouldExit()) return finish (State::Cancelled);

    // 2. toolchain
    const int gen = toolchain::resolveGenerator (s.generator, s.arch);
    const auto& ft = freetc::tools();
    if (gen == 5 && ! ft.hasBuildTools())
    {
        const juce::String message = "Install LLVM Clang, CMake and Ninja from BUILD > Get free compiler.";
        addLine ("error: " + message, false);
        { const juce::ScopedLock sl (lock); issues.push_back ({ {}, 0, 0, true, "setup", message }); }
        return finish (State::Failed);
    }
    const auto cmake = gen == 5 ? ft.cmake : toolchain::findCMake();
    if (! cmake.existsAsFile())
    {
        addLine ("error: CMake not found. Install CMake (or the Visual Studio 'C++ CMake tools' component) and try again.", false);
        { const juce::ScopedLock sl (lock); issues.push_back ({ {}, 0, 0, true, "setup", "CMake not found" }); }
        return finish (State::Failed);
    }
    if (! toolchain::isJuceDir (s.opts.juceDir))
    {
        addLine ("error: JUCE folder not set or invalid: '" + s.opts.juceDir.getFullPathName() + "'", false);
        { const juce::ScopedLock sl (lock); issues.push_back ({ {}, 0, 0, true, "setup", "JUCE folder not found - set it in PATHS" }); }
        return finish (State::Failed);
    }
    addLine ("CMake " + toolchain::cmakeVersion (cmake) + " | " + toolchain::compilerDescription (gen), false);

    const auto buildDir = projectDir.getChildFile ("build");
    const auto config = s.release ? juce::String ("Release") : juce::String ("Debug");
    // a build folder made with a different generator / config must be wiped
    const auto stamp = buildDir.getChildFile (".sg_build_stamp");
    const auto stampText = juce::String ("og-cache-v5-product-ui|") + juce::String (gen) + (gen == 2 || gen == 4 ? juce::String() : "|" + config)   // 5 = free Clang + Ninja
                         + "|arch" + juce::String (s.arch) + (s.opts.clap ? "|clap" : "")
                         + "|cmake=" + cmake.getFullPathName() + "|juce=" + s.opts.juceDir.getFullPathName()
                         + "|clapSdk=" + s.opts.clapExtDir.getFullPathName();
    if (s.cleanFirst || (buildDir.isDirectory() && stamp.loadFileAsString() != stampText))
    {
        addLine ("Cleaning build folder", false);
        if (buildDir.isSymbolicLink() || ! buildDir.deleteRecursively())
        {
            addLine ("error: Cannot clear build cache. Close any running product or IDE using it.", false);
            return finish (State::Failed);
        }
    }

    else if (buildDir.isDirectory())
        addLine ("Reusing incremental build cache: " + buildDir.getFullPathName(), false);

    // 3. configure
    setStage ("Configuring (CMake)");
    // free LLVM Clang: run CMake with the toolchain's bin folder first on PATH (clang finds lld / its sysroot,
    // CMake's compiler checks find the matching tools) - without touching this process' own environment
    juce::StringArray envPrefix;
    if (gen == 5) envPrefix = { ft.cmake.getFullPathName(), "-E", "env", "PATH=" + freetc::pathWithToolchain (ft), "--" };
    juce::StringArray conf = envPrefix;
    conf.addArray ({ cmake.getFullPathName(), "-S", projectDir.getFullPathName(), "-B", buildDir.getFullPathName() });
    if (gen == 5)
    {
        auto fwd = [] (const juce::File& f) { return f.getFullPathName().replaceCharacter ('\\', '/'); };
        // v21: llvm-mingw has every Windows target - pick the one asked for (ARM64 is a cross build from an x64 PC)
        const juce::String hostArch = freetc::targetArch();
        const auto want = toolchain::windowsBuildArch (s.arch);
        juce::File cc = ft.clang, cxx = ft.clangxx, rc = ft.windres;
        if (! ft.compilersFor (want, cc, cxx, rc))
        {
            addLine ("error: the free toolchain has no " + want + " compiler", false);
            return finish (State::Failed);
        }
        conf.addArray ({ "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + fwd (ft.ninja),
                         "-DCMAKE_C_COMPILER=" + fwd (cc), "-DCMAKE_CXX_COMPILER=" + fwd (cxx) });
        if (rc.existsAsFile()) conf.add ("-DCMAKE_RC_COMPILER=" + fwd (rc));
        if (want != hostArch)
        {
            conf.addArray ({ "-DCMAKE_SYSTEM_NAME=Windows", juce::String ("-DCMAKE_SYSTEM_PROCESSOR=") + (want == "aarch64" ? "ARM64" : "AMD64") });
            addLine ("Cross-compiling for " + juce::String (want == "aarch64" ? "Windows ARM64" : "Windows x64") + " (experimental with the free toolchain)", false);
        }
    }
    else if (gen == 1)
    {
        conf.addArray ({ "-G", "Ninja" });
        if (auto n = toolchain::findNinja(); n.existsAsFile()) conf.add ("-DCMAKE_MAKE_PROGRAM=" + n.getFullPathName());
    }
    else if (gen == 2)                                          // newest Visual Studio generator is CMake's default on Windows
    {
        const bool arm = s.arch == 2 || (s.arch == 0 && freetc::targetArch() == "aarch64");
        conf.addArray ({ "-A", arm ? "ARM64" : "x64" });
        if (arm && ! toolchain::hasVisualStudioArm64())
            addLine ("warning: Visual Studio's 'MSVC ARM64 build tools' component seems missing (Visual Studio Installer > Modify > Individual components)", false);
    }
    else if (gen == 3) conf.addArray ({ "-G", "Unix Makefiles" });
    else if (gen == 4) conf.addArray ({ "-G", "Xcode" });
    if (gen == 1 || gen == 3 || gen == 5) conf.add ("-DCMAKE_BUILD_TYPE=" + config);
    conf.add ("-DSG_JUCE_DIR=" + s.opts.juceDir.getFullPathName().replaceCharacter ('\\', '/'));
    conf.add (juce::String ("-DSG_WITH_OPENGL=") + (s.opts.openGL ? "ON" : "OFF"));
    conf.add (juce::String ("-DSG_LTO=") + (s.lto ? "ON" : "OFF"));
    conf.add ("-DSG_EXTRA_DEFINITIONS=" + s.extraDefinitions.joinIntoString (";"));
   #if JUCE_MAC
    if (s.arch == 3) conf.add ("-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64");
    else if (s.arch == 2) conf.add ("-DCMAKE_OSX_ARCHITECTURES=arm64");
    else if (s.arch == 1) conf.add ("-DCMAKE_OSX_ARCHITECTURES=x86_64");
   #endif
    // v21 CLAP
    conf.add (juce::String ("-DSG_CLAP=") + (s.opts.clap ? "ON" : "OFF"));
    if (s.opts.clap)
    {
        const auto ext = s.opts.clapExtDir;
        conf.add ("-DSG_CLAP_EXTENSIONS=" + ext.getFullPathName().replaceCharacter ('\\', '/'));
    }
    if (! runCommand (conf, "CMake configure"))
    {
        // A failed configuration must not be considered reusable next time.
        stamp.deleteFile();
        return finish (threadShouldExit() ? State::Cancelled : State::Failed);
    }
    if (! stamp.replaceWithText (stampText))
        addLine ("warning: Could not write cache stamp; next build will be clean.", false);
    progress = 0.1f;
    {
        const auto slns = buildDir.findChildFiles (juce::File::findFiles, false, "*.sln;*.slnx");
        if (! slns.isEmpty())
            addLine ("Visual Studio solution: " + slns.getFirst().getFullPathName() + "   (targets " + Exporter::targetName (s.opts) + "_Standalone, "
                     + Exporter::targetName (s.opts) + "_VST3 - open it in Visual Studio, choose Release and build)", false);
    }
    if (s.configureOnly) return finish (State::Succeeded);

    // 4. build
    setStage ("Compiling " + config + " (" + juce::StringArray ([&] { juce::StringArray f; if (s.opts.vst3) f.add ("VST3"); if (s.opts.standalone) f.add ("Standalone");
                                                                           if (s.opts.au) f.add ("AU"); if (s.opts.lv2) f.add ("LV2"); if (s.opts.clap) f.add ("CLAP");
                                                                           return f; }()).joinIntoString (" + ") + ")");
    const int jobs = s.jobs > 0 ? s.jobs : juce::SystemStats::getNumCpus();
    juce::StringArray bld = envPrefix;
    bld.addArray ({ cmake.getFullPathName(), "--build", buildDir.getFullPathName(), "--config", config, "--parallel", juce::String (jobs),
                    "--target", Exporter::targetName (s.opts) + "_All" });
    if (s.opts.clap) bld.add (Exporter::targetName (s.opts) + "_CLAP");
    if (! runCommand (bld, "Build")) return finish (threadShouldExit() ? State::Cancelled : State::Failed);
    if (threadShouldExit()) return finish (State::Cancelled);

    // 5. products
    setStage ("Collecting products");
    if (auto result = publishProducts (s); result.failed())
    {
        if (threadShouldExit()) return finish (State::Cancelled);
        const auto message = result.getErrorMessage();
        addLine ("error: " + message, false);
        { const juce::ScopedLock sl (lock); issues.push_back ({ {}, 0, 0, true, "output", message }); }
        return finish (State::Failed);
    }
    for (const auto& file : getProducts()) addLine ("Built: " + file.getFullPathName(), false);
    if (s.installVST3 && (s.opts.vst3 || s.opts.clap)) installProducts();
    finish (State::Succeeded);
    if (s.runAfter && s.opts.standalone) juce::MessageManager::callAsync ([this, a = alive] { if (*a) runStandalone(); });
}

//==============================================================================
void BuildRunner::runStandalone()
{
    stopStandalone();
    const auto exe = getStandaloneExecutable();
    if (! exe.existsAsFile()) { runner = std::make_unique<RunThread> (juce::File()); runner->add ("No standalone has been built yet."); return; }
    runner = std::make_unique<RunThread> (exe);
    runner->startThread();
}
void BuildRunner::stopStandalone() { if (runner) { if (runner->isThreadRunning()) runner->stoppedByUser = true; runner->cp.kill(); runner->stopThread (3000); } }
bool BuildRunner::isStandaloneRunning() const { return runner && runner->isThreadRunning(); }
void BuildRunner::drainRunLines (juce::StringArray& dest)
{
    if (! runner) return;
    const juce::ScopedLock sl (runner->lock);
    dest.addArray (runner->lines);
    runner->lines.clear();
}

} // namespace sgui
