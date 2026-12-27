// =============================================================================
//  Spectra Grid - free, open-source compiler toolchain (see FreeToolchain.h)
// =============================================================================
#include "FreeToolchain.h"
#include "NativeCode.h"
#include "Theme.h"
#include "../Core/SGSha256.h"

namespace sgui::freetc
{
//==============================================================================
// locating
static bool onWindows()
{
   #if JUCE_WINDOWS
    return true;
   #else
    return false;
   #endif
}

juce::String targetArch()
{
   #if defined(_M_ARM64) || defined(__aarch64__)
    return "aarch64";
   #else
    return "x86_64";
   #endif
}

juce::File sharedRoot()
{
   #if JUCE_WINDOWS
    const auto la = juce::SystemStats::getEnvironmentVariable ("LOCALAPPDATA", {});
    const juce::File base = la.isNotEmpty() && juce::File::isAbsolutePath (la) ? juce::File (la)
                                                                               : juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
    return base.getChildFile ("OpenGrid").getChildFile ("Toolchain");
   #elif JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)       // ~/Library
             .getChildFile ("Application Support").getChildFile ("OpenGrid").getChildFile ("Toolchain");
   #else
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory)
             .getChildFile (".local").getChildFile ("share").getChildFile ("OpenGrid").getChildFile ("Toolchain");
   #endif
}

static juce::Array<juce::File> candidateRoots()
{
    juce::Array<juce::File> r;
    const auto env = juce::SystemStats::getEnvironmentVariable ("OPEN_GRID_TOOLCHAIN", {}).trim();
    if (env.isNotEmpty() && juce::File::isAbsolutePath (env)) r.add (juce::File (env));

    // the binary holding this code: the app .exe, or the plugin DLL / bundle when running as a VST3
    const auto bin = juce::File::getSpecialLocation (juce::File::currentApplicationFile);
    if (bin.isDirectory())                                                    // macOS .app / .vst3 bundle
        r.add (bin.getChildFile ("Contents").getChildFile ("Resources").getChildFile ("Toolchain"));
    r.add (bin.getParentDirectory().getChildFile ("Toolchain"));            // next to the standalone .exe
    auto p = bin;
    for (int i = 0; i < 6; ++i)                                               // X.vst3/Contents/x86_64-win/X.vst3
    {
        const auto up = p.getParentDirectory();
        if (up == p) break;
        p = up;
        if (p.getFileName() == "Contents") { r.add (p.getChildFile ("Resources").getChildFile ("Toolchain")); break; }
    }
    r.add (sharedRoot());
   #if JUCE_WINDOWS
    r.add (juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory)
               .getChildFile ("Open Grid/Toolchain"));
   #endif
    return r;
}

static void scanRoot (const juce::File& root, Tools& t)
{
    const juce::String exe = onWindows() ? ".exe" : "";
    if (! t.hasCompiler())
    {
        juce::File cxx, cc, rc;
        if (onWindows())
        {
            const auto bin = root.getChildFile ("llvm-mingw").getChildFile ("bin");
            const auto tri = targetArch() + "-w64-mingw32-";
            cxx = bin.getChildFile (tri + "clang++.exe");
            cc  = bin.getChildFile (tri + "clang.exe");
            rc  = bin.getChildFile (tri + "windres.exe");
            if (! cxx.existsAsFile()) { cxx = bin.getChildFile ("clang++.exe"); cc = bin.getChildFile ("clang.exe"); }
        }
        else
        {
            const auto bin = root.getChildFile ("llvm").getChildFile ("bin");
            cxx = bin.getChildFile ("clang++"); cc = bin.getChildFile ("clang");
        }
        if (cxx.existsAsFile())
        {
            t.root = root; t.clangxx = cxx; t.clang = cc;
            if (rc.existsAsFile()) t.windres = rc;
            const auto man = juce::JSON::parse (root.getChildFile ("toolchain.json"));
            const auto tag = man.getProperty ("llvm-mingw", {}).getProperty ("tag", {}).toString();
            t.version = tag.isNotEmpty() ? "llvm-mingw " + tag : juce::String ("LLVM Clang");
        }
    }
    if (! t.cmake.existsAsFile())
        for (auto c : { root.getChildFile ("cmake/bin/cmake" + exe), root.getChildFile ("cmake/CMake.app/Contents/bin/cmake") })
            if (c.existsAsFile()) { t.cmake = c; break; }
    if (! t.ninja.existsAsFile())
        if (auto n = root.getChildFile ("ninja/ninja" + exe); n.existsAsFile()) t.ninja = n;
    if (! t.hasClapSdk())
        if (auto c = root.getChildFile ("clap-juce-extensions"); Tools::validClapSdk (c)) t.clapExt = c;
}

static juce::CriticalSection& cacheLock() { static juce::CriticalSection c; return c; }
static Tools& cache() { static Tools t; return t; }
static bool& cacheValid() { static bool v = false; return v; }

const Tools& tools()
{
    const juce::ScopedLock sl (cacheLock());
    if (! cacheValid())
    {
        Tools t;
        const auto sdk = juce::SystemStats::getEnvironmentVariable ("SG_CLAP_EXTENSIONS", {}).trim().unquoted();
        if (juce::File::isAbsolutePath (sdk) && Tools::validClapSdk (juce::File (sdk)))
            t.clapExt = juce::File (sdk);
        for (auto& r : candidateRoots()) if (r.isDirectory()) scanRoot (r, t);
       #if JUCE_WINDOWS
        const auto path = juce::SystemStats::getEnvironmentVariable ("PATH", {});
        for (const auto& entry : juce::StringArray::fromTokens (path, ";", "\""))
        {
            const auto directory = entry.trim().unquoted();
            if (! juce::File::isAbsolutePath (directory)) continue;
            const juce::File bin (directory);
            if (! t.hasCompiler())
            {
                const auto prefix = targetArch() + "-w64-mingw32-";
                const auto cc = bin.getChildFile (prefix + "clang.exe");
                const auto cxx = bin.getChildFile (prefix + "clang++.exe");
                if (cc.existsAsFile() && cxx.existsAsFile())
                {
                    t.root = bin.getParentDirectory();
                    t.clang = cc;
                    t.clangxx = cxx;
                    t.windres = bin.getChildFile (prefix + "windres.exe");
                    t.version = "LLVM MinGW";
                }
            }
            if (! t.cmake.existsAsFile())
                if (const auto f = bin.getChildFile ("cmake.exe"); f.existsAsFile()) t.cmake = f;
            if (! t.ninja.existsAsFile())
                if (const auto f = bin.getChildFile ("ninja.exe"); f.existsAsFile()) t.ninja = f;
            if (t.hasBuildTools()) break;
        }
       #endif
        cache() = t;
        cacheValid() = true;
    }
    return cache();
}

void refresh()
{
    { const juce::ScopedLock sl (cacheLock()); cacheValid() = false; }
    NativeCompiler::get().refreshCompiler();
}

juce::String pathWithToolchain (const Tools& t)
{
    const juce::String sep = onWindows() ? ";" : ":";
    juce::StringArray dirs;
    for (auto& f : { t.clangxx, t.cmake, t.ninja })
        if (f.existsAsFile()) dirs.addIfNotAlreadyThere (f.getParentDirectory().getFullPathName());
    dirs.add (juce::SystemStats::getEnvironmentVariable ("PATH", {}));
    return dirs.joinIntoString (sep);
}

juce::StringArray sharedLibraryArgs (const Tools& t, bool userCode)
{
    juce::StringArray a { t.clangxx.getFullPathName() };
    if (userCode) a.addArray ({ "-std=c++20", "-O2", "-fno-math-errno", "-Wall", "-Wno-unused-parameter", "-Wno-unused-function" });
    else          a.addArray ({ "-std=c++17", "-O2", "-ffp-contract=off", "-w" });   // bit-identical to the register VM
    a.add ("-fno-color-diagnostics");
   #if JUCE_WINDOWS
    a.addArray ({ "-shared", "-static" });      // libc++ / libunwind / winpthreads linked in: the DLL needs nothing else
   #elif JUCE_MAC
    a.addArray ({ "-fPIC", "-dynamiclib" });
   #else
    a.addArray ({ "-fPIC", "-shared" });
   #endif
    return a;
}

//==============================================================================
// installer
Installer& Installer::get()
{
    static auto* instance = new Installer();
    return *instance;
}

Installer::Installer() : juce::Thread ("SG toolchain installer")
{
    Component llvm;
    llvm.id = "llvm-mingw"; llvm.title = "C++ compiler: LLVM Clang (llvm-mingw)"; llvm.repo = "mstorsjo/llvm-mingw";
    llvm.licence = "Apache-2.0 WITH LLVM-exception (LLVM, libc++), ZPL / MIT-style (mingw-w64 runtime)";
    Component cmake;
    cmake.id = "cmake"; cmake.title = "BUILD tool: CMake"; cmake.repo = "Kitware/CMake"; cmake.licence = "BSD-3-Clause";
    Component ninja;
    ninja.id = "ninja"; ninja.title = "BUILD tool: Ninja"; ninja.repo = "ninja-build/ninja"; ninja.licence = "Apache-2.0";
    comps.add (llvm); comps.add (cmake); comps.add (ninja);
}

Installer::~Installer()
{
    signalThreadShouldExit();
    stopThread (15000);
}

void Installer::log (const juce::String& s) { const juce::ScopedLock sl (lock); pending.add (s); }
void Installer::setStage (const juce::String& s) { const juce::ScopedLock sl (lock); stage = s; pending.add (s); }
juce::String Installer::getStage() const { const juce::ScopedLock sl (lock); return stage; }
void Installer::drainLog (juce::StringArray& dest) { const juce::ScopedLock sl (lock); dest.addArray (pending); pending.clear(); }
juce::Array<Installer::Component> Installer::getComponents() const { const juce::ScopedLock sl (lock); return comps; }

bool Installer::startJob (const std::function<void()>& setup)
{
    const juce::ScopedLock guard (jobLock);
    if (state.load() == State::Running) return false;
    stopThread (2000);                       // the previous job's thread has returned already
    setup();
    progress = 0;
    state.store (State::Running);
    if (! startThread (juce::Thread::Priority::low)) state.store (State::Failed);
    return true;
}

bool Installer::startClapDownload()
{
    return startJob ([this] { job = Job::Install; wantCompiler = wantBuild = false; wantClap = true; });
}

void Installer::cancelClapDownload()
{
    const juce::ScopedLock guard (jobLock);
    if (job == Job::Install && wantClap && ! wantCompiler && ! wantBuild && isBusy()) cancel();
}

void Installer::checkLatest()                        { startJob ([this] { job = Job::Check; }); }
void Installer::install (bool compiler, bool bt, bool clap) { startJob ([this, compiler, bt, clap] { job = Job::Install; wantCompiler = compiler; wantBuild = bt; wantClap = clap; }); }
void Installer::installFromZip (const juce::File& z) { startJob ([this, z] { job = Job::Zip; zipToInstall = z; }); }
void Installer::remove()                             { startJob ([this] { job = Job::Remove; }); }
void Installer::cancel()                          { signalThreadShouldExit(); }

static std::unique_ptr<juce::InputStream> openUrl (const juce::String& url, bool api, int& status)
{
    juce::String headers = "User-Agent: OpenGrid-Toolchain-Installer";
    if (api) headers << "\r\nAccept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28";
    auto opts = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                    .withExtraHeaders (headers)
                    .withConnectionTimeoutMs (20000)
                    .withNumRedirectsToFollow (10)
                    .withStatusCode (&status);
    return juce::URL (url).createInputStream (opts);
}

static bool assetMatches (const juce::String& id, const juce::String& name)
{
    const auto a = targetArch();
    if (id == "llvm-mingw") return name.startsWith ("llvm-mingw-") && name.endsWith ("-ucrt-" + a + ".zip");
    if (id == "cmake")      return name.startsWith ("cmake-") && name.endsWith (a == "aarch64" ? "-windows-arm64.zip" : "-windows-x86_64.zip");
    if (id == "ninja")      return name == (a == "aarch64" ? "ninja-winarm64.zip" : "ninja-win.zip");
    return false;
}

bool Installer::resolve (Component& c)
{
    int status = 0;
    auto in = openUrl ("https://api.github.com/repos/" + c.repo + "/releases/latest", true, status);
    if (in == nullptr || status >= 400) { log ("error: could not reach GitHub for " + c.repo + " (HTTP " + juce::String (status) + ")"); return false; }
    const auto json = juce::JSON::parse (in->readEntireStreamAsString());
    c.tag = json.getProperty ("tag_name", {}).toString();
    if (auto* assets = json.getProperty ("assets", {}).getArray())
        for (auto& a : *assets)
        {
            const auto name = a.getProperty ("name", {}).toString();
            if (! assetMatches (c.id, name)) continue;
            c.assetName = name;
            c.url = a.getProperty ("browser_download_url", {}).toString();
            c.size = (juce::int64) a.getProperty ("size", 0);
            const auto dg = a.getProperty ("digest", {}).toString();
            c.sha256 = dg.startsWithIgnoreCase ("sha256:") ? dg.substring (7).toLowerCase().trim() : juce::String();
            return c.url.startsWith ("https://");
        }
    log ("error: no " + targetArch() + " Windows package found in " + c.repo + " release " + c.tag);
    return false;
}

bool Installer::download (const Component& c, const juce::File& dest, double p0, double span)
{
    if (c.sha256.length() != 64 && c.pinnedCommit.isEmpty())
    {
        log ("error: GitHub publishes no SHA-256 digest for " + c.assetName + " - refusing to install an unverified archive. "
             "Download it yourself and use 'Install from .zip...' if you trust it.");
        return false;
    }
    int status = 0;
    auto in = openUrl (c.url, false, status);
    if (in == nullptr || status >= 400) { log ("error: download failed for " + c.assetName + " (HTTP " + juce::String (status) + ")"); return false; }
    dest.deleteFile();
    juce::FileOutputStream out (dest);
    if (! out.openedOk()) { log ("error: cannot write " + dest.getFullPathName()); return false; }
    sg::Sha256 sha;
    juce::HeapBlock<char> buf (1 << 16);
    const juce::int64 total = c.size > 0 ? c.size : in->getTotalLength();
    juce::int64 got = 0;
    for (;;)
    {
        if (threadShouldExit()) return false;
        const int n = in->read (buf.get(), 1 << 16);
        if (n <= 0) break;
        sha.update (buf.get(), (size_t) n);
        if (! out.write (buf.get(), (size_t) n)) { log ("error: disk full?"); return false; }
        got += n;
        if (total > 0) progress = p0 + span * (double) got / (double) total;
    }
    out.flush();
    if (total > 0 && got != total) { log ("error: download incomplete (" + juce::String (got) + " of " + juce::String (total) + " bytes)"); return false; }
    const auto h = juce::String (sha.hex());
    if (c.pinnedCommit.isNotEmpty())
    {
        log ("  source snapshot of commit " + c.pinnedCommit.substring (0, 12) + " (GitHub publishes no digest for source archives; SHA-256 " + h.substring (0, 16) + "...)");
        return true;
    }
    if (h != c.sha256) { log ("error: SHA-256 mismatch for " + c.assetName + "\n  expected " + c.sha256 + "\n  got      " + h); return false; }
    log ("  verified SHA-256 " + h);
    return true;
}

bool Installer::unpack (const juce::File& zipFile, const juce::String& folderName, double p0, double span)
{
    const auto root = sharedRoot();
    root.createDirectory();
    const auto staging = root.getChildFile (".staging-" + folderName.replaceCharacters ("/\\", "__"));
    staging.deleteRecursively();
    staging.createDirectory();
    juce::ZipFile zip (zipFile);
    const int n = zip.getNumEntries();
    if (n == 0) { log ("error: " + zipFile.getFileName() + " is not a readable .zip"); return false; }
    for (int i = 0; i < n; ++i)
    {
        if (threadShouldExit()) { staging.deleteRecursively(); return false; }
        const auto r = zip.uncompressEntry (i, staging, juce::ZipFile::OverwriteFiles::yes,
                                            juce::ZipFile::FollowSymlinks::no);
        if (r.failed()) { log ("error: unpacking failed: " + r.getErrorMessage()); staging.deleteRecursively(); return false; }
        if ((i & 255) == 0) progress = p0 + span * (double) i / (double) n;
    }
    // most archives hold one top folder (llvm-mingw-2025xxxx-ucrt-x86_64/...): use its content
    auto src = staging;
    const auto top = staging.findChildFiles (juce::File::findFilesAndDirectories, false);
    if (top.size() == 1 && top[0].isDirectory()) src = top[0];
    const auto target = root.getChildFile (folderName);
    target.getParentDirectory().createDirectory();
    if (target.exists() && ! target.deleteRecursively())
    {
        log ("error: could not replace " + target.getFullPathName() + " (is a build or compile running?)");
        staging.deleteRecursively();
        return false;
    }
    if (! src.moveFileTo (target)) { log ("error: could not move the unpacked files into " + target.getFullPathName()); staging.deleteRecursively(); return false; }
    staging.deleteRecursively();
    log ("  installed to " + target.getFullPathName());
    return true;
}

static juce::String runTool (const juce::StringArray& args, int& exitCode, int timeoutMs = 120000)
{
    juce::ChildProcess cp;
    exitCode = -1;
    if (! cp.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr)) return "could not start " + args[0];
    const auto out = cp.readAllProcessOutput();
    cp.waitForProcessToFinish (timeoutMs);
    exitCode = (int) cp.getExitCode();
    return out;
}

bool Installer::smokeTest()
{
    refresh();
    const auto& t = tools();
    if (! t.hasCompiler()) { log ("error: the compiler was not found after installing"); return false; }
    int ec = 0;
    log ("  " + runTool ({ t.clangxx.getFullPathName(), "--version" }, ec, 20000).upToFirstOccurrenceOf ("\n", false, false).trim());
    const auto dir = sharedRoot().getChildFile (".smoketest");
    dir.deleteRecursively(); dir.createDirectory();
    const auto src = dir.getChildFile ("smoke.cpp");
    src.replaceWithText ("#include <cmath>\n#include <vector>\n"
                         "#if defined(_WIN32)\n#define SGX extern \"C\" __declspec(dllexport)\n#else\n#define SGX extern \"C\" __attribute__((visibility(\"default\")))\n#endif\n"
                         "SGX int sg_smoke (int x) { std::vector<float> v (8, 1.5f); float s = 0; for (float f : v) s += std::sin (f); return x + (int) v.size() + (s > 0 ? 0 : 1000); }\n");
    const auto lib = dir.getChildFile (onWindows() ? "smoke.dll" : "smoke.so");
    auto args = sharedLibraryArgs (t, true);
    args.addArray ({ src.getFullPathName(), "-o", lib.getFullPathName() });
    const auto out = runTool (args, ec);
    if (ec != 0 || ! lib.existsAsFile()) { log ("error: test compile failed:\n" + out.trim()); return false; }
    bool ok = false;
    {
        juce::DynamicLibrary dl;
        if (dl.open (lib.getFullPathName()))
            if (auto fn = (int (*) (int)) dl.getFunction ("sg_smoke")) ok = fn (34) == 42;
        dl.close();
    }
    dir.deleteRecursively();
    if (! ok) { log ("error: the test library was built but did not load / run correctly"); return false; }
    log ("  test module compiled, loaded and ran: OK");
    if (t.cmake.existsAsFile()) log ("  " + runTool ({ t.cmake.getFullPathName(), "--version" }, ec, 20000).upToFirstOccurrenceOf ("\n", false, false).trim());
    if (t.ninja.existsAsFile()) log ("  ninja " + runTool ({ t.ninja.getFullPathName(), "--version" }, ec, 20000).trim());
    return true;
}

// v21: clap-juce-extensions (MIT) + its submodules (clap, clap-helpers), each pinned to the commit the parent records
bool Installer::installClapSdk (double p0, double span)
{
    int status = 0;
    auto api = [&] (const juce::String& path) -> juce::var
    {
        status = 0;
        auto in = openUrl ("https://api.github.com/" + path, true, status);
        return in != nullptr && status < 400 ? juce::JSON::parse (in->readEntireStreamAsString()) : juce::var();
    };
    const auto root = sharedRoot();
    root.createDirectory();
    const auto dl = root.getChildFile (".downloads");
    dl.createDirectory();
    auto fetch = [&] (const juce::String& ownerRepo, const juce::String& commit, const juce::String& rel, double a, double b) -> bool
    {
        Component c;
        c.id = rel; c.pinnedCommit = commit;
        c.assetName = ownerRepo.replaceCharacter ('/', '-') + "-" + commit.substring (0, 10) + ".zip";
        c.url = "https://api.github.com/repos/" + ownerRepo + "/zipball/" + commit;
        const auto zip = dl.getChildFile (c.assetName);
        log ("  " + ownerRepo + " @ " + commit.substring (0, 12));
        if (! download (c, zip, a, b * 0.7)) { zip.deleteFile(); return false; }
        const bool ok = unpack (zip, rel, a + b * 0.7, b * 0.3);
        zip.deleteFile();
        return ok;
    };
    const auto head = api ("repos/free-audio/clap-juce-extensions/commits/main");
    const auto sha = head.getProperty ("sha", {}).toString();
    if (sha.length() != 40) { log ("error: could not reach GitHub for the CLAP SDK (HTTP " + juce::String (status) + ")"); return false; }
    const juce::String incoming = ".clap-incoming";
    const auto staged = root.getChildFile (incoming);
    const auto cleanup = juce::ScopeGuard ([&] { if (staged.exists()) staged.deleteRecursively(); });
    if (! fetch ("free-audio/clap-juce-extensions", sha, incoming, p0, span * 0.4)) return false;

    // submodules: paths and URLs from .gitmodules, the exact commits from the GitHub contents API (two levels deep)
    std::function<bool (const juce::String&, const juce::String&, const juce::String&, int)> subs;
    subs = [&] (const juce::String& ownerRepo, const juce::String& commit, const juce::String& rel, int depth) -> bool
    {
        const auto gm = root.getChildFile (rel).getChildFile (".gitmodules");
        if (! gm.existsAsFile() || depth > 2) return true;
        juce::StringArray paths, urls;
        for (auto line : juce::StringArray::fromLines (gm.loadFileAsString()))
        {
            line = line.trim();
            if (line.startsWith ("path")) paths.add (line.fromFirstOccurrenceOf ("=", false, false).trim());
            if (line.startsWith ("url"))  urls.add (line.fromFirstOccurrenceOf ("=", false, false).trim());
        }
        for (int i = 0; i < paths.size() && i < urls.size(); ++i)
        {
            if (threadShouldExit()) return false;
            if (paths[i].isEmpty() || paths[i].contains ("..") || paths[i].containsChar ('\\')
                || paths[i].containsChar (':') || paths[i].startsWithChar ('/')) return false;
            auto u = urls[i];
            if (u.endsWithIgnoreCase (".git")) u = u.dropLastCharacters (4);
            if (! u.containsIgnoreCase ("github.com")) { log ("  skipped submodule " + paths[i] + " (not on GitHub)"); continue; }
            const auto subRepo = u.fromFirstOccurrenceOf ("github.com", false, true).trimCharactersAtStart ("/:");
            const auto info = api ("repos/" + ownerRepo + "/contents/" + paths[i] + "?ref=" + commit);
            const auto subSha = info.getProperty ("sha", {}).toString();
            if (info.getProperty ("type", {}).toString() != "submodule" || subSha.length() != 40)
            { log ("error: could not resolve submodule " + paths[i]); return false; }
            const auto subRel = rel + "/" + paths[i];
            if (! fetch (subRepo, subSha, subRel, p0 + span * 0.4, span * 0.25)) return false;
            if (! subs (subRepo, subSha, subRel, depth + 1)) return false;
        }
        return true;
    };
    if (! subs ("free-audio/clap-juce-extensions", sha, incoming, 1) || threadShouldExit()) return false;
    if (! Tools::validClapSdk (staged))
    { log ("error: incomplete CLAP SDK or missing submodules"); return false; }
    const auto sdk = root.getChildFile ("clap-juce-extensions");
    const auto previous = root.getNonexistentChildFile (".clap-previous", "", false);
    if (sdk.exists() && ! sdk.moveFileTo (previous)) return false;
    if (! staged.moveFileTo (sdk))
    {
        if (previous.exists()) previous.moveFileTo (sdk);
        return false;
    }
    {
        const juce::ScopedLock sl (lock);
        Component c; c.id = "clap-juce-extensions"; c.title = "CLAP SDK"; c.repo = "free-audio/clap-juce-extensions";
        c.licence = "MIT"; c.tag = sha.substring (0, 12); c.installed = true;
        bool found = false;
        for (auto& x : comps) if (x.id == c.id) { x = c; found = true; }
        if (! found) comps.add (c);
    }
    writeManifest();
    refresh();
    log ("  CLAP SDK ready: " + root.getChildFile ("clap-juce-extensions").getFullPathName());
    return true;
}

void Installer::writeManifest()
{
    const auto f = sharedRoot().getChildFile ("toolchain.json");
    auto man = juce::JSON::parse (f);
    auto* obj = man.getDynamicObject();
    if (obj == nullptr) { man = juce::var (new juce::DynamicObject()); obj = man.getDynamicObject(); }
    const juce::ScopedLock sl (lock);
    for (auto& c : comps)
    {
        if (! c.installed) continue;
        auto* e = new juce::DynamicObject();
        e->setProperty ("tag", c.tag); e->setProperty ("asset", c.assetName); e->setProperty ("sha256", c.sha256);
        e->setProperty ("licence", c.licence); e->setProperty ("source", "https://github.com/" + c.repo);
        e->setProperty ("installed", juce::Time::getCurrentTime().toISO8601 (true));
        obj->setProperty (c.id, juce::var (e));
    }
    f.replaceWithText (juce::JSON::toString (man));
    sharedRoot().getChildFile ("LICENSES.txt").replaceWithText (
        "Open Grid free toolchain - third-party components\n\n"
        "llvm-mingw   https://github.com/mstorsjo/llvm-mingw\n"
        "             LLVM / Clang / LLD / libc++ / libunwind: Apache-2.0 WITH LLVM-exception\n"
        "             mingw-w64 headers and runtime: ZPL 2.1 / MIT-style / public domain (see llvm-mingw/LICENSE*)\n"
        "CMake        https://github.com/Kitware/CMake       BSD-3-Clause (see cmake/doc)\n"
        "Ninja        https://github.com/ninja-build/ninja   Apache-2.0\n\n"
        "Code you compile with these tools is yours. When you distribute binaries built with them, keep the\n"
        "runtime notices (libc++ / libunwind / mingw-w64 / winpthreads) that the licences ask for.\n");
}

void Installer::run()
{
    juce::InterProcessLock ipl ("SpectraGridToolchainInstall");
    const auto fail = [this] { state.store (threadShouldExit() ? State::Cancelled : State::Failed); };
    if (job == Job::Check && ! onWindows())
    {
        setStage ("Automatic download is for Windows - on macOS / Linux the system clang / g++ is used (free)");
        progress = 1.0;
        state.store (State::Done);
        return;
    }
    if (job == Job::Check)
    {
        setStage ("Checking the latest releases on GitHub");
        juce::Array<Component> cs = getComponents();
        bool ok = true;
        for (auto& c : cs) { if (threadShouldExit()) break; if (c.id == "clap-juce-extensions") continue; ok = resolve (c) && ok; }
        { const juce::ScopedLock sl (lock); for (int i = 0; i < cs.size(); ++i) { auto keep = comps[i].installed; comps.set (i, cs[i]); comps.getReference (i).installed = keep; } }
        setStage (ok ? "Ready" : "Could not check every component (offline?) - 'Install from .zip...' works offline");
        progress = 1.0;
        state.store (ok ? State::Done : State::Failed);
        return;
    }
    if (! ipl.enter (200)) { log ("error: another Open Grid window or plugin is installing the toolchain right now"); return fail(); }
    if (job == Job::Install && wantClap && ! wantCompiler && ! wantBuild)
    {
        // the CLAP SDK is plain source: fine on every platform
        setStage ("Installing the CLAP SDK");
        const bool ok = installClapSdk (0.05, 0.9);
        refresh();
        progress = 1.0;
        setStage (ok ? "Done - BUILD can make CLAP plugins" : "CLAP SDK not installed");
        state.store (ok ? State::Done : (threadShouldExit() ? State::Cancelled : State::Failed));
        return;
    }
    if (! onWindows() && job != Job::Remove)
    {
        log ("The automatic download is for Windows. On macOS run 'xcode-select --install' (free Apple clang), on Linux install g++ or clang "
             "from your package manager - Open Grid finds them automatically. You can also unpack an LLVM release into "
             + sharedRoot().getChildFile ("llvm").getFullPathName());
        return fail();
    }

    if (job == Job::Remove)
    {
        setStage ("Removing " + sharedRoot().getFullPathName());
        const bool ok = ! sharedRoot().exists() || sharedRoot().deleteRecursively();
        refresh();
        { const juce::ScopedLock sl (lock); for (auto& c : comps) c.installed = false; }
        log (ok ? "Removed." : "error: some files are in use - close running builds and try again");
        progress = 1.0;
        state.store (ok ? State::Done : State::Failed);
        return;
    }

    if (job == Job::Zip)
    {
        const auto name = zipToInstall.getFileName().toLowerCase();
        const juce::String id = name.contains ("llvm-mingw") ? "llvm-mingw" : name.startsWith ("cmake-") ? "cmake" : name.startsWith ("ninja") ? "ninja" : juce::String();
        if (id.isEmpty()) { log ("error: expected an llvm-mingw-*.zip, cmake-*.zip or ninja-*.zip"); return fail(); }
        setStage ("Unpacking " + zipToInstall.getFileName());
        {
            sg::Sha256 sha;
            juce::FileInputStream in (zipToInstall);
            juce::HeapBlock<char> buf (1 << 16);
            for (int n; (n = in.read (buf.get(), 1 << 16)) > 0;) sha.update (buf.get(), (size_t) n);
            log ("  SHA-256 " + juce::String (sha.hex()) + "  (compare with the release page)");
        }
        if (! unpack (zipToInstall, id, 0.1, 0.7)) return fail();
        { const juce::ScopedLock sl (lock); for (auto& c : comps) if (c.id == id) { c.installed = true; c.assetName = zipToInstall.getFileName(); c.tag = "local"; } }
        writeManifest();
        progress = 0.8;
        if (id == "llvm-mingw") { setStage ("Testing the compiler"); if (! smokeTest()) return fail(); }
        refresh();
        progress = 1.0;
        setStage ("Done");
        state.store (State::Done);
        return;
    }

    // Job::Install
    juce::Array<Component> cs = getComponents();
    for (auto& c : cs) c.wanted = c.id == "clap-juce-extensions" ? false : c.id == "llvm-mingw" ? wantCompiler : wantBuild;
    juce::int64 totalBytes = 0;
    for (auto& c : cs)
    {
        if (! c.wanted) continue;
        setStage ("Looking up " + c.title);
        if (threadShouldExit() || ! resolve (c)) return fail();
        log ("  " + c.assetName + "  (" + c.tag + ", " + juce::File::descriptionOfSizeInBytes (c.size) + ", " + c.licence + ")");
        totalBytes += c.size;
    }
    if (totalBytes == 0 && ! wantClap) { log ("Nothing selected."); return fail(); }
    const auto dl = sharedRoot().getChildFile (".downloads");
    dl.createDirectory();
    double done = 0;
    for (auto& c : cs)
    {
        if (! c.wanted) continue;
        const double share = 0.9 * (double) c.size / (double) totalBytes;     // this component's slice of the bar
        const double base = 0.02 + 0.9 * done;
        progress = base;
        setStage ("Downloading " + c.assetName + " (" + juce::File::descriptionOfSizeInBytes (c.size) + ")");
        const auto zip = dl.getChildFile (c.assetName);
        if (! download (c, zip, base, share * 0.7)) { zip.deleteFile(); return fail(); }
        setStage ("Unpacking " + c.assetName);
        if (! unpack (zip, c.id, base + share * 0.7, share * 0.3)) return fail();
        zip.deleteFile();
        c.installed = true;
        done += (double) c.size / (double) totalBytes;
        { const juce::ScopedLock sl (lock); for (auto& x : comps) if (x.id == c.id) x = c; }
    }
    if (wantClap)
    {
        setStage ("Installing the CLAP SDK");
        if (! installClapSdk (0.9, 0.05)) return fail();
    }
    dl.deleteRecursively();
    writeManifest();
    setStage ("Testing the compiler");
    progress = 0.95;
    if (wantCompiler && ! smokeTest()) return fail();
    refresh();
    progress = 1.0;
    setStage ("Done - Code nodes and BUILD can now use the free compiler");
    state.store (State::Done);
}

//==============================================================================
// dialog
class InstallPanel : public juce::Component, private juce::Timer
{
public:
    InstallPanel (std::function<void()> done) : onFinished (std::move (done)), bar (Installer::get().progress)
    {
        auto& inst = Installer::get();
        for (auto* c : std::initializer_list<juce::Component*> { &info, &compilerTg, &buildTg, &installBtn, &zipBtn, &removeBtn, &cancelBtn, &folderBtn, &bar, &logView })
            addAndMakeVisible (c);
        for (auto* te : { &info, &logView })
        {
            te->setMultiLine (true); te->setReadOnly (true); te->setScrollbarsShown (true); te->setCaretVisible (false);
            te->setColour (juce::TextEditor::backgroundColourId, col::bg);
            te->setColour (juce::TextEditor::outlineColourId, col::outline);
            te->setColour (juce::TextEditor::textColourId, col::text);
        }
        info.setFont (uiFont (14.0f));
        logView.setFont (monoFont (12.5f));
        compilerTg.setToggleState (true, juce::dontSendNotification);
        buildTg.setToggleState (true, juce::dontSendNotification);
        compilerTg.setTooltip ("Clang + LLD + libc++ for Windows (llvm-mingw). Needed for native Code nodes.");
        buildTg.setTooltip ("CMake + Ninja. Needed only by the BUILD tab (exporting plugins / standalones).");
        installBtn.onClick = [this] { Installer::get().install (compilerTg.getToggleState(), buildTg.getToggleState()); wasRunning = true; };
        zipBtn.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Choose a downloaded llvm-mingw / cmake / ninja .zip",
                                                           juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Downloads"), "*.zip");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<InstallPanel> (this)] (const juce::FileChooser& fc)
            {
                if (safe == nullptr || ! fc.getResult().existsAsFile()) return;
                Installer::get().installFromZip (fc.getResult());
                safe->wasRunning = true;
            });
        };
        removeBtn.onClick = [this] { Installer::get().remove(); wasRunning = true; };
        cancelBtn.onClick = [] { Installer::get().cancel(); };
        folderBtn.onClick = [] { auto r = sharedRoot(); r.createDirectory(); r.revealToUser(); };
        bar.setColour (juce::ProgressBar::foregroundColourId, col::accent);
        updateInfo();
        if (! inst.isBusy()) { inst.checkLatest(); checking = true; }
        startTimerHz (10);
    }

    ~InstallPanel() override { stopTimer(); }

    void paint (juce::Graphics& g) override { g.fillAll (col::panel); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        info.setBounds (r.removeFromTop (juce::jmax (150, r.getHeight() / 3)));
        r.removeFromTop (8);
        compilerTg.setBounds (r.removeFromTop (24));
        buildTg.setBounds (r.removeFromTop (24));
        r.removeFromTop (8);
        auto row = r.removeFromTop (30);
        const int w = (row.getWidth() - 4 * 6) / 5;
        for (auto* b : { &installBtn, &zipBtn, &removeBtn, &cancelBtn, &folderBtn }) { b->setBounds (row.removeFromLeft (w)); row.removeFromLeft (6); }
        r.removeFromTop (8);
        bar.setBounds (r.removeFromTop (20));
        r.removeFromTop (8);
        logView.setBounds (r);
    }

private:
    void updateInfo()
    {
        refresh();
        const auto& t = tools();
        juce::String s;
        s << "Open Grid can compile Code nodes and BUILD plugins with a free, open-source toolchain - Visual Studio is not needed.\n\n";
        for (auto& c : Installer::get().getComponents())
        {
            s << "- " << c.title << "   [" << c.licence << "]";
            if (c.tag.isNotEmpty()) s << "   latest " << c.tag;
            if (c.size > 0) s << ", " << juce::File::descriptionOfSizeInBytes (c.size) << " download";
            s << "\n";
        }
        s << "\nDownloaded from the official GitHub releases, checked against GitHub's SHA-256 digest, installed once to\n  "
          << sharedRoot().getFullPathName() << "\nand shared by the app and the VST3.\n\n";
        s << "Now: " << (t.hasCompiler() ? "compiler " + t.version + " at " + t.clangxx.getFullPathName() : juce::String ("no free compiler installed"));
        s << (t.hasBuildTools() ? "  |  BUILD tools ready" : "") << (t.hasClapSdk() ? "  |  CLAP SDK ready" : "") << "\n";
        s << "Code-node compiler in use: " << NativeCompiler::get().compilerName();
        info.setText (s, false);
    }

    void timerCallback() override
    {
        auto& inst = Installer::get();
        juce::StringArray lines;
        inst.drainLog (lines);
        for (auto& l : lines) { logView.moveCaretToEnd(); logView.insertTextAtCaret (l + "\n"); }
        const bool busy = inst.isBusy();
        for (auto* b : std::initializer_list<juce::Component*> { &installBtn, &zipBtn, &removeBtn, &compilerTg, &buildTg }) b->setEnabled (! busy);
        cancelBtn.setEnabled (busy && ! checking);
        installBtn.setButtonText (tools().hasCompiler() ? "Update / reinstall" : "Download and install");
        if (! busy && (wasRunning || checking))
        {
            const bool installed = wasRunning;
            wasRunning = checking = false;
            updateInfo();
            if (installed && onFinished) onFinished();
        }
    }

    std::function<void()> onFinished;
    juce::TextEditor info, logView;
    juce::ToggleButton compilerTg { "C++ compiler: LLVM Clang (llvm-mingw) - for Code nodes" },
                       buildTg    { "BUILD tools: CMake + Ninja - for exporting plugins / standalones" };
    juce::TextButton installBtn { "Download and install" }, zipBtn { "Install from .zip..." }, removeBtn { "Remove" },
                     cancelBtn { "Cancel" }, folderBtn { "Open folder" };
    juce::ProgressBar bar;
    std::unique_ptr<juce::FileChooser> chooser;
    bool wasRunning = false, checking = false;
};

void showInstallDialog (std::function<void()> onFinished)
{
    juce::DialogWindow::LaunchOptions o;
    auto* p = new InstallPanel (std::move (onFinished));
    p->setSize (720, 600);
    o.content.setOwned (p);
    o.dialogTitle = "Free C++ compiler (LLVM Clang)";
    o.dialogBackgroundColour = col::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}
} // namespace sgui::freetc
