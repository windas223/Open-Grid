// =============================================================================
//  Spectra Grid - patch model, graph compiler, multithreaded engine
// =============================================================================
#include "SGEngine.h"
#include <chrono>
#include <queue>
#include <sstream>
#include <unordered_set>
#include <set>

#if defined(_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif
#if defined(_MSC_VER)
 #include <intrin.h>
#elif SG_X86
 #include <cpuid.h>
#endif
#if defined(__APPLE__)
 #include <sys/sysctl.h>
#endif

namespace sg
{
using Clock = std::chrono::steady_clock;

Registry& Registry::get()
{
    static Registry* r = []
    {
        auto* reg = new Registry();
        registerIOModules (*reg);
        registerMathModules (*reg);
        registerModModules (*reg);
        registerOscModules (*reg);
        registerSpectralModules (*reg);
        registerGranularModules (*reg);
        registerFilterModules (*reg);
        registerFXModules (*reg);
        registerExtModules (*reg);
        registerSeqModules (*reg);
        registerV4Modules (*reg);
        registerV5Modules (*reg);
        registerV8Modules (*reg);
        registerCppModules (*reg);
        registerResonatorModules (*reg);
        registerV16Modules (*reg);
        registerCore6Modules (*reg);
        registerFFTModules (*reg);
        registerResynthXModules (*reg);
        registerV17Modules (*reg);
        registerV18Modules (*reg);
        registerV19Modules (*reg);
        registerV22Modules (*reg);
        registerV23Modules (*reg);
        registerV24Modules (*reg);
        registerV27Modules (*reg);
        registerV33Modules (*reg);
        registerV44Modules (*reg);
        registerMatrix10Modules (*reg);
        registerGraphModules (*reg);       // DSP Lab: oversampled graph regions
        reg->addUniversalFamilies();
        return reg;
    }();
    return *r;
}

//==============================================================================
// Patch
PatchNode* Patch::add (const std::string& type, float x, float y, int forcedId)
{
    auto* t = Registry::get().find (type);
    if (t == nullptr) return nullptr;
    PatchNode pn;
    pn.id = forcedId > 0 ? forcedId : nextId;
    nextId = std::max (nextId, pn.id + 1);
    pn.type = type; pn.x = x; pn.y = y;
    pn.global = t->spec.defaultGlobal || t->spec.forceGlobal;
    pn.node = std::shared_ptr<Node> (t->make (t->spec));
    nodes.push_back (std::move (pn));
    return &nodes.back();
}

bool Patch::remove (int id)
{
    auto it = std::find_if (nodes.begin(), nodes.end(), [id] (const PatchNode& n) { return n.id == id; });
    if (it == nodes.end()) return false;
    const std::string type = it->type;
    const int parentId = it->parent;
    if (type == "group")
    {
        for (int d : descendants (id)) if (d != id) remove (d);
        it = std::find_if (nodes.begin(), nodes.end(), [id] (const PatchNode& n) { return n.id == id; });
        if (it == nodes.end()) return false;
    }
    // removing a Macro port: the Macro's later ports move down by one, keep their outside cables on them
    int portIdx = -1; const bool isIn = type == "group_in";
    if ((type == "group_in" || type == "group_out") && parentId >= 0)
    {
        std::vector<int> ins, outs; groupPorts (parentId, ins, outs);
        const auto& v = isIn ? ins : outs;
        portIdx = (int) (std::find (v.begin(), v.end(), id) - v.begin());
    }
    nodes.erase (it);
    if (portIdx >= 0)
    {
        cables.erase (std::remove_if (cables.begin(), cables.end(), [&] (const Cable& c)
                      { return isIn ? (c.dstNode == parentId && c.dstPort == portIdx) : (c.srcNode == parentId && c.srcPort == portIdx); }), cables.end());
        for (auto& c : cables)
        {
            if (isIn && c.dstNode == parentId && c.dstPort > portIdx) --c.dstPort;
            if (! isIn && c.srcNode == parentId && c.srcPort > portIdx) --c.srcPort;
        }
    }
    cables.erase (std::remove_if (cables.begin(), cables.end(),
                                  [id] (const Cable& c) { return c.srcNode == id || c.dstNode == id; }), cables.end());
    macroMaps.erase (std::remove_if (macroMaps.begin(), macroMaps.end(), [id] (const MacroMap& m) { return m.node == id; }), macroMaps.end());
    ccMaps.erase (std::remove_if (ccMaps.begin(), ccMaps.end(), [id] (const CcMap& m) { return m.node == id; }), ccMaps.end());
    if (portIdx >= 0) refreshGroup (parentId);
    return true;
}

//------------------------------------------------------------------------------
// Macros (groups)
void Patch::groupPorts (int gid, std::vector<int>& ins, std::vector<int>& outs) const
{
    ins.clear(); outs.clear();
    std::vector<const PatchNode*> a, b;
    for (auto& n : nodes)
        if (n.parent == gid) { if (n.type == "group_in") a.push_back (&n); else if (n.type == "group_out") b.push_back (&n); }
    auto order = [] (const PatchNode* x, const PatchNode* y) { return x->id < y->id; };   // creation order: moving a port never rewires
    std::sort (a.begin(), a.end(), order); std::sort (b.begin(), b.end(), order);
    for (auto* n : a) ins.push_back (n->id);
    for (auto* n : b) outs.push_back (n->id);
}

std::vector<int> Patch::descendants (int gid) const
{
    std::vector<int> r, todo { gid };
    while (! todo.empty())
    {
        const int g = todo.back(); todo.pop_back();
        for (auto& n : nodes) if (n.parent == g) { r.push_back (n.id); if (n.type == "group") todo.push_back (n.id); }
    }
    return r;
}

void Patch::refreshGroup (int gid)
{
    auto* g = find (gid);
    if (g == nullptr || g->node == nullptr || g->type != "group") return;
    std::vector<int> ins, outs;
    groupPorts (gid, ins, outs);
    auto portSpec = [this] (int id, bool in)
    {
        const auto* pn = find (id);
        const int t = pn && pn->node ? pn->node->pi (0) : 0;
        const SigType st = t == 1 ? SigType::Mod : t == 2 ? SigType::Pitch : t == 3 ? SigType::Gate : SigType::Audio;
        std::string nm = pn && ! pn->label.empty() ? pn->label : std::string (in ? "In" : "Out");
        // keep the port modules' own port type in sync
        if (pn && pn->node)
        {
            if (in) pn->node->setDynamicPorts ({}, { pout (nm, st) });
            else pn->node->setDynamicPorts ({ pin (nm, st) }, {});
        }
        return in ? pin (nm, st) : pout (nm, st);
    };
    std::vector<PortSpec> pi, po;
    for (int id : ins) pi.push_back (portSpec (id, true));
    for (int id : outs) po.push_back (portSpec (id, false));
    // keep the amounts the user set on the Macro's inputs
    std::vector<float> amt;
    for (int i = 0; i < g->node->numInputStates(); ++i) amt.push_back (g->node->inAmount (i));
    g->node->setDynamicPorts (std::move (pi), std::move (po));
    for (int i = 0; i < (int) amt.size() && i < g->node->numInputStates(); ++i) if (amt[(size_t) i] != 1.0f) g->node->setInAmount (i, amt[(size_t) i]);
    // drop cables to ports that no longer exist
    const int nIn = (int) ins.size(), nOut = (int) outs.size();
    cables.erase (std::remove_if (cables.begin(), cables.end(), [gid, nIn, nOut] (const Cable& c)
                  { return (c.dstNode == gid && c.dstPort >= nIn) || (c.srcNode == gid && c.srcPort >= nOut); }), cables.end());
}

void Patch::refreshAllGroups()
{
    // innermost first, so nested Macros are up to date
    std::vector<std::pair<int, int>> gs;
    for (auto& n : nodes)
        if (n.type == "group")
        {
            int depth = 0; const PatchNode* p = &n;
            while (p && p->parent >= 0 && depth < 64) { p = find (p->parent); ++depth; }
            gs.push_back ({ -depth, n.id });
        }
    std::sort (gs.begin(), gs.end());
    for (auto& g : gs) refreshGroup (g.second);
}

// real (non-port) sources feeding (node, port), seen through Macro boundaries; amounts of Macro ports multiply in
std::vector<std::pair<int, int>> Patch::resolveSources (int node, int port, int depth) const
{
    std::vector<std::pair<int, int>> r;
    const auto* pn = find (node);
    if (pn == nullptr || depth > 48) return r;
    if (pn->type == "group" && isSpectralGroup (*pn) && spectralAncestor (node) < 0) { r.push_back ({ node, port }); return r; }
    if (pn->type == "group")
    {
        std::vector<int> ins, outs; groupPorts (node, ins, outs);
        if (port < 0 || port >= (int) outs.size()) return r;
        for (auto& c : cables) if (c.dstNode == outs[(size_t) port]) { auto s = resolveSources (c.srcNode, c.srcPort, depth + 1); r.insert (r.end(), s.begin(), s.end()); }
        return r;
    }
    if (pn->type == "group_in")
    {
        if (pn->parent < 0) return r;
        std::vector<int> ins, outs; groupPorts (pn->parent, ins, outs);
        const auto it = std::find (ins.begin(), ins.end(), node);
        if (it == ins.end()) return r;
        const int k = (int) (it - ins.begin());
        for (auto& c : cables) if (c.dstNode == pn->parent && c.dstPort == k) { auto s = resolveSources (c.srcNode, c.srcPort, depth + 1); r.insert (r.end(), s.begin(), s.end()); }
        return r;
    }
    if (pn->type == "group_out") return r;
    r.push_back ({ node, port });
    return r;
}

Patch Patch::flattened() const
{
    Patch f;
    f.settings = settings; f.name = name; f.nextId = nextId; f.macroMaps = macroMaps; f.ccMaps = ccMaps;
    for (auto& n : nodes)
    {
        if (spectralAncestor (n.id) >= 0) continue;                  // v18: runs inside its Spectral Macro's own engine
        const bool spectral = isSpectralGroup (n);
        if (spectral || (n.type != "group" && n.type != "group_in" && n.type != "group_out"))
        {
            f.nodes.push_back (n);
            if (spectral) f.nodes.back().global = true;                 // one spectral engine (post-voice)
            // oversampling: the outermost oversampled Macro above this module defines its region,
            // the highest factor on the way up its rate
            auto& fn = f.nodes.back();
            fn.osRegion = -1; fn.osFactor = 1;
            int g = n.parent, guard = 0;
            while (g >= 0 && guard++ < 64)
            {
                const auto* gp = find (g);
                if (gp == nullptr) break;
                const int fac = (gp->node && gp->node->numParams() > 0) ? (1 << std::clamp (gp->node->pi (0), 0, 5)) : 1;
                if (fac > 1) { fn.osRegion = g; fn.osFactor = std::max (fn.osFactor, fac); }
                g = gp->parent;
            }
        }
    }
    for (auto& c : cables)
    {
        const auto* d = find (c.dstNode);
        if (d == nullptr || spectralAncestor (d->id) >= 0) continue;
        const bool spectralDst = isSpectralGroup (*d);
        if (! spectralDst && (d->type == "group" || d->type == "group_in" || d->type == "group_out")) continue;
        for (auto& sp : resolveSources (c.srcNode, c.srcPort))
        {
            Cable fc { sp.first, sp.second, c.dstNode, c.dstPort };
            if (std::find (f.cables.begin(), f.cables.end(), fc) == f.cables.end()) f.cables.push_back (fc);
        }
    }
    return f;
}

PatchNode* Patch::find (int id)
{
    for (auto& n : nodes) if (n.id == id) return &n;
    return nullptr;
}
const PatchNode* Patch::find (int id) const
{
    for (auto& n : nodes) if (n.id == id) return &n;
    return nullptr;
}

bool Patch::connect (int sn, int sp, int dn, int dp)
{
    auto* s = find (sn); auto* d = find (dn);
    if (s == nullptr || d == nullptr || s->node == nullptr || d->node == nullptr) return false;
    if (sp < 0 || sp >= (int) s->node->spec.outs.size() || dp < 0 || dp >= (int) d->node->spec.ins.size()) return false;
    Cable c { sn, sp, dn, dp };
    if (std::find (cables.begin(), cables.end(), c) != cables.end()) return false;
    cables.push_back (c);
    return true;
}

void Patch::disconnect (const Cable& c)
{
    cables.erase (std::remove (cables.begin(), cables.end(), c), cables.end());
}

void Patch::disconnectInput (int dn, int dp)
{
    cables.erase (std::remove_if (cables.begin(), cables.end(),
                                  [=] (const Cable& c) { return c.dstNode == dn && c.dstPort == dp; }), cables.end());
}

//==============================================================================
// Worker pool
void WorkerPool::start (int numWorkers)
{
    stop();
    quit.store (false);
    for (int i = 0; i < numWorkers; ++i)
        threads.emplace_back ([this, i] { workerLoop (i); });
}

void WorkerPool::stop()
{
    if (threads.empty()) return;
    quit.store (true, std::memory_order_seq_cst);
    wakeGen.fetch_add (1, std::memory_order_seq_cst);
    wakeGen.notify_all();
    for (auto& t : threads) if (t.joinable()) t.join();
    threads.clear();
}

bool WorkerPool::claimAndRun (uint32_t g) noexcept
{
    bool didWork = false;
    for (;;)
    {
        uint64_t s = state.load (std::memory_order_acquire);
        if ((uint32_t) (s >> 32) != g) return didWork;
        const uint32_t count = (uint32_t) ((s >> 16) & 0xffff), next = (uint32_t) (s & 0xffff);
        if (next >= count) return didWork;
        if (! state.compare_exchange_weak (s, s + 1, std::memory_order_acq_rel)) continue;
        Job* j = job.load (std::memory_order_acquire);
        j->exec ((int) next);
        remaining.fetch_sub (1, std::memory_order_acq_rel);
        didWork = true;
    }
}

void WorkerPool::workerLoop (int index)
{
    DenormalGuard dg;
   #if defined(_WIN32)
    SetThreadPriority (GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
   #endif
    (void) index;
    uint32_t seenWake = wakeGen.load();
    for (;;)
    {
        if (quit.load (std::memory_order_acquire)) return;
        const uint32_t g = (uint32_t) (state.load (std::memory_order_acquire) >> 32);
        claimAndRun (g);

        // spin a little (more work usually follows within the same audio block)
        bool woke = false;
        for (int i = 0; ; ++i)
        {
            const uint32_t w = wakeGen.load (std::memory_order_acquire);
            if (w != seenWake) { seenWake = w; woke = true; break; }
            cpuPause();
            // short spin always; inside a host block keep spinning (bounded: ~2 M pauses, then sleep anyway)
            if (i >= 4000 && (hotFlag == nullptr || ! hotFlag->load (std::memory_order_relaxed) || i >= 2000000 || quit.load (std::memory_order_relaxed))) break;
        }
        if (woke) continue;

        sleepers.fetch_add (1, std::memory_order_seq_cst);
        if (wakeGen.load (std::memory_order_seq_cst) == seenWake && ! quit.load())
            wakeGen.wait (seenWake, std::memory_order_seq_cst);
        sleepers.fetch_sub (1, std::memory_order_seq_cst);
        seenWake = wakeGen.load();
    }
}

void WorkerPool::run (Job& j, int count) noexcept
{
    if (count <= 0) return;
    if (threads.empty() || count == 1)
    {
        for (int i = 0; i < count; ++i) j.exec (i);
        return;
    }
    count = std::min (count, 0xffff);
    job.store (&j, std::memory_order_release);
    remaining.store (count, std::memory_order_release);
    ++gen;
    state.store (((uint64_t) gen << 32) | ((uint64_t) count << 16), std::memory_order_seq_cst);
    wakeGen.fetch_add (1, std::memory_order_seq_cst);
    if (sleepers.load (std::memory_order_seq_cst) > 0) wakeGen.notify_all();

    claimAndRun (gen);
    while (remaining.load (std::memory_order_acquire) > 0) cpuPause();
}

//==============================================================================
// System detection
SystemInfo SystemInfo::detect()
{
    SystemInfo s;
    s.logicalCores  = std::max (1u, std::thread::hardware_concurrency());
    s.physicalCores = s.logicalCores >= 4 ? s.logicalCores / 2 : s.logicalCores;
#if SG_X86
    unsigned int r[4] {};
    auto cpuid = [&] (unsigned int leaf, unsigned int sub)
    {
       #if defined(_MSC_VER)
        int t[4]; __cpuidex (t, (int) leaf, (int) sub);
        for (int i = 0; i < 4; ++i) r[i] = (unsigned int) t[i];
       #else
        __cpuid_count (leaf, sub, r[0], r[1], r[2], r[3]);
       #endif
    };
    cpuid (0, 0);
    const unsigned int maxLeaf = r[0];
    if (maxLeaf >= 1)
    {
        cpuid (1, 0);
        s.sse2 = (r[3] >> 26) & 1;
        s.avx  = (r[2] >> 28) & 1;
    }
    if (maxLeaf >= 7)
    {
        cpuid (7, 0);
        s.avx2   = (r[1] >> 5) & 1;
        s.avx512 = (r[1] >> 16) & 1;
    }
    cpuid (0x80000000u, 0);
    if (r[0] >= 0x80000004u)
    {
        char name[49] {};
        for (unsigned int i = 0; i < 3; ++i)
        {
            cpuid (0x80000002u + i, 0);
            std::memcpy (name + i * 16, r, 16);
        }
        std::string n (name);
        n.erase (0, n.find_first_not_of (' '));
        s.cpuName = n;
    }
#else
    s.neon = SG_ARM64 != 0;                     // NEON / Advanced SIMD is part of every ARMv8-A core
    s.cpuName = SG_ARM64 ? "ARM64" : "unknown CPU";
   #if defined(_WIN32)
    {
        char name[256] {}; DWORD size = sizeof (name);
        if (RegGetValueA (HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString",
                          RRF_RT_REG_SZ, nullptr, name, &size) == ERROR_SUCCESS && name[0] != 0)
            s.cpuName = name;
    }
   #elif defined(__APPLE__)
    {
        char name[256] {}; size_t size = sizeof (name);
        if (sysctlbyname ("machdep.cpu.brand_string", name, &size, nullptr, 0) == 0 && name[0] != 0) s.cpuName = name;
    }
   #endif
#endif
    return s;
}

//==============================================================================
// Engine
Engine::Engine (int threads)
{
    for (auto& m : macros) m.store (0.0f);
    sysInfo = SystemInfo::detect();
    for (int i = 0; i < kMaxVoices; ++i) voices[i].index = i;
    for (int i = 0; i < 16; ++i) rpnMsb[i] = rpnLsb[i] = 127;
    for (int i = 0; i < 128; ++i) tunePitch[i].store ((float) i);
    mtsClient = mts::registerClient();
    activeList.reserve (kMaxVoices);
    noteStack.reserve (128);
    held.reserve (128);
    (void) FFT::get (4096);   // build shared FFT tables on this (non-audio) thread
    setThreads (threads);
}

Engine::~Engine() { pool.stop(); mts::deregisterClient (mtsClient); }

int Engine::autoThreadCount() const noexcept
{
    // leave one physical core for the host / UI; audio thread participates as well
    return std::clamp (sysInfo.physicalCores - 1, 0, 7);
}

void Engine::setThreads (int n)
{
    requestedThreads = n;
    const int workers = n < 0 ? autoThreadCount() : std::clamp (n - 1, 0, 15);
    if (workers == pool.numWorkers()) return;
    // the audio thread only uses the pool when setMT && pool has workers.
    const bool mt = setMT.load();
    setMT.store (false, std::memory_order_seq_cst);
    // wait for an in-flight block to finish using the pool (instant when the engine is idle; was a fixed 30 ms sleep)
    for (int spin = 0; inBlock.load (std::memory_order_seq_cst) && spin < 20000; ++spin) std::this_thread::sleep_for (std::chrono::microseconds (10));
    pool.hotFlag = &inBlock;
    pool.start (workers);
    setMT.store (mt, std::memory_order_seq_cst);
    stats.threadsUsed.store (workers + 1);
}

void Engine::prepare (double sampleRate, int maxHostBlock)
{
    sr = std::isfinite (sampleRate) && sampleRate >= 1000.0 && sampleRate <= 768000.0 ? sampleRate : 48000.0;
    maxHost = maxHostBlock;
    haveOutput = false; swapRemaining = 0;
    gi.sampleRate = sr;
    for (auto& v : voices) { v.active = v.gate = false; }
    noteStack.clear();
    stats.heldVoices.store (0, std::memory_order_relaxed);
    stats.activeVoices.store (0, std::memory_order_relaxed);
}

void Engine::collectGarbage()
{
    program.collect();
}

//------------------------------------------------------------------------------
// Graph compiler
CompileReport Engine::rebuild (Patch& patch)
{
    // instantiate in the real patch first (the flattened copy shares the module objects)
    auto& R0 = Registry::get();
    for (auto& pn : patch.nodes)
    {
        if (pn.node == nullptr)
            if (auto* t = R0.find (pn.type)) pn.node = std::shared_ptr<Node> (t->make (t->spec));
        if (pn.node && pn.node->spec.forceGlobal) pn.global = true;
    }
    // v18: every outermost Spectral Macro compiles the modules inside it into its own engine
    for (auto& pn : patch.nodes)
        if (Patch::isSpectralGroup (pn) && patch.spectralAncestor (pn.id) < 0)
        {
            Patch sub = patch.spectralSubPatch (pn.id);
            std::string err;
            if (! pn.node->setInnerPatch (sub, sr, err) && ! err.empty()) spectralErrors.push_back (err);
        }
    // v18 wireless: every Send is connected to every Receive on the same channel in the compiled copy
    bool wireless = false;
    for (auto& pn : patch.nodes) wireless |= pn.type == "receive";
    realPatch = &patch;
    if (wireless)
    {
        Patch flat = patch.flattened();
        std::map<int, std::vector<int>> sends;
        for (auto& pn : flat.nodes) if (pn.type == "send" && pn.node) sends[pn.node->pi (0)].push_back (pn.id);
        int links = 0;
        for (auto& pn : flat.nodes)
            if (pn.type == "receive" && pn.node)
                for (int sid : sends[pn.node->pi (0)]) links += flat.connect (sid, 0, pn.id, 0) ? 1 : 0;
        auto rep = rebuildFlat (flat);
        for (auto& e : spectralErrors) rep.warnings.push_back (e);
        spectralErrors.clear();
        realPatch = nullptr;
        rep.log.insert (rep.log.begin(), "[0/7] wireless: " + std::to_string (links) + " send -> receive link(s)");
        return rep;
    }
    if (! patch.hasGroups()) { auto r = rebuildFlat (patch); realPatch = nullptr; return r; }
    Patch flat = patch.flattened();
    auto rep = rebuildFlat (flat);
    for (auto& e : spectralErrors) rep.warnings.push_back (e);
    spectralErrors.clear();
    realPatch = nullptr;
    rep.log.insert (rep.log.begin(), "[0/7] macros: flattened " + std::to_string (patch.nodes.size() - flat.nodes.size()) + " container / port modules");
    return rep;
}

CompileReport Engine::rebuildFlat (Patch& patch)
{
    const auto t0 = Clock::now();
    CompileReport rep;
    auto& R = Registry::get();

    // settings
    setVoices.store (std::clamp (patch.settings.voices, 1, kMaxVoices));
    setMode.store ((int) patch.settings.mode);
    setBlock.store (std::clamp (patch.settings.blockSize, 8, kMaxBlock));
    setGlide.store (boundedGlideMs (patch.settings.glideMs));      // v29.24: global glide max 35 ms (older patches clamp)
    setGlideMode.store (patch.settings.glideMode); setGlideType.store (patch.settings.glideType);
    setBend.store (patch.settings.bendRange);
    {
        // the built-in mod wheel vibrato steps aside as soon as the patch uses the wheel itself (Note In "Mod" output)
        bool wheelPatched = false;
        for (auto& cb : patch.cables)
            if (cb.srcPort == 5) if (auto* sn = patch.find (cb.srcNode)) if (sn->type == "note_in") { wheelPatched = true; break; }
        setVib.store (wheelPatched || patch.settings.gridMode != GridMode::Instrument ? 0.0f : std::max (0.0f, patch.settings.wheelVibrato));
        setVibRate.store (std::clamp (patch.settings.wheelVibRate, 0.1f, 20.0f));
    }
    setMPE.store (patch.settings.mpe);
    setMPERange.store (patch.settings.mpeBendRange);
    setGuard.store (patch.settings.cpuGuard);
    if (patch.settings.threads != requestedThreads) setThreads (patch.settings.threads);
    setMT.store (patch.settings.multiThreaded);
    useMts.store (patch.settings.mtsEsp);
    if (! tuneSetOnce || patch.settings.tuningScl != tuneScl || patch.settings.tuningKbm != tuneKbm)
    {
        std::string terr;
        if (! setTuning (patch.settings.tuningScl, patch.settings.tuningKbm, terr)) rep.warnings.push_back ("Tuning: " + terr + " (12-TET used)");
    }

    // 1. instantiate / prepare
    const int N = (int) patch.nodes.size();
    std::unordered_map<int, int> idx;
    for (int i = 0; i < N; ++i)
    {
        auto& pn = patch.nodes[(size_t) i];
        if (pn.node == nullptr)
        {
            if (auto* t = R.find (pn.type)) pn.node = std::shared_ptr<Node> (t->make (t->spec));
            else { rep.warnings.push_back ("Unknown module type '" + pn.type + "' (node " + std::to_string (pn.id) + ")"); continue; }
        }
        if (pn.node->spec.forceGlobal) pn.global = true;
        idx[pn.id] = i;
    }
    rep.numNodes = N;
    rep.log.push_back ("[1/7] instantiate: " + std::to_string (N) + " modules prepared @ " + std::to_string ((int) sr) + " Hz");

    // 2. validate cables
    struct E { int s, sp, d, dp; bool delayed = false; int cable; };
    std::vector<E> edges;
    for (int ci = 0; ci < (int) patch.cables.size(); ++ci)
    {
        const auto& c = patch.cables[(size_t) ci];
        auto si = idx.find (c.srcNode), di = idx.find (c.dstNode);
        if (si == idx.end() || di == idx.end()) { rep.warnings.push_back ("Dangling cable removed from compile"); continue; }
        auto& sn = patch.nodes[(size_t) si->second]; auto& dn = patch.nodes[(size_t) di->second];
        if (! sn.node || ! dn.node) continue;
        if (c.srcPort >= (int) sn.node->spec.outs.size() || c.dstPort >= (int) dn.node->spec.ins.size())
        { rep.warnings.push_back ("Cable with invalid port ignored"); continue; }
        const auto st = sn.node->spec.outs[(size_t) c.srcPort].type, dt = dn.node->spec.ins[(size_t) c.dstPort].type;
        if (st == SigType::Audio && dt == SigType::Gate)
            rep.warnings.push_back (sn.node->spec.name + " -> " + dn.node->spec.name + "." + dn.node->spec.ins[(size_t) c.dstPort].name
                                    + ": audio into gate input (gate is high while > 0)");
        if (st == SigType::Gate && dt == SigType::Pitch)
            rep.warnings.push_back (sn.node->spec.name + " -> " + dn.node->spec.name + ": gate into pitch input");
        edges.push_back ({ si->second, c.srcPort, di->second, c.dstPort, false, ci });
    }
    rep.log.push_back ("[2/7] validate: " + std::to_string (edges.size()) + " cables, " + std::to_string (rep.warnings.size()) + " warnings");

    // 3. liveness (dead module elimination)
    std::vector<std::vector<int>> inEdges ((size_t) N), outEdges ((size_t) N);
    for (int e = 0; e < (int) edges.size(); ++e) { inEdges[(size_t) edges[(size_t) e].d].push_back (e); outEdges[(size_t) edges[(size_t) e].s].push_back (e); }
    std::vector<char> live ((size_t) N, char{0});
    {
        std::vector<int> stack;
        for (int i = 0; i < N; ++i)
            if (patch.nodes[(size_t) i].node && patch.nodes[(size_t) i].node->spec.isSink) { live[(size_t) i] = 1; stack.push_back (i); }
        while (! stack.empty())
        {
            const int i = stack.back(); stack.pop_back();
            for (int e : inEdges[(size_t) i])
            {
                const int s = edges[(size_t) e].s;
                if (! live[(size_t) s]) { live[(size_t) s] = 1; stack.push_back (s); }
            }
        }
    }
    for (int i = 0; i < N; ++i) { rep.live[patch.nodes[(size_t) i].id] = live[(size_t) i] != 0; if (live[(size_t) i]) ++rep.numLive; }
    rep.numPruned = N - rep.numLive;
    rep.log.push_back ("[3/7] dead-module elimination: " + std::to_string (rep.numLive) + " live, " + std::to_string (rep.numPruned) + " pruned (not reaching an output)");

    // 4. cycle breaking (DFS back edges -> one-block feedback)
    auto isDep = [&] (const E& e) { return ! e.delayed && ! patch.nodes[(size_t) e.d].node->spec.breaksCycle; };
    {
        std::vector<char> color ((size_t) N, char{0});
        for (int root = 0; root < N; ++root)
        {
            if (! live[(size_t) root] || color[(size_t) root]) continue;
            std::vector<std::pair<int, size_t>> st { { root, 0 } };
            color[(size_t) root] = 1;
            while (! st.empty())
            {
                auto& [u, k] = st.back();
                if (k < outEdges[(size_t) u].size())
                {
                    const int e = outEdges[(size_t) u][k++];
                    auto& ed = edges[(size_t) e];
                    if (! live[(size_t) ed.d] || ! isDep (ed)) continue;
                    if (color[(size_t) ed.d] == 1) { ed.delayed = true; continue; }
                    if (color[(size_t) ed.d] == 0) { color[(size_t) ed.d] = 1; st.push_back ({ ed.d, 0 }); }
                }
                else { color[(size_t) u] = 2; st.pop_back(); }
            }
        }
    }

    // 5. topological order + domains
    std::vector<int> topo; topo.reserve ((size_t) N);
    {
        std::vector<int> indeg ((size_t) N, 0);
        for (auto& e : edges) if (live[(size_t) e.s] && live[(size_t) e.d] && isDep (e)) ++indeg[(size_t) e.d];
        std::queue<int> q;
        for (int i = 0; i < N; ++i) if (live[(size_t) i] && indeg[(size_t) i] == 0) q.push (i);
        while (! q.empty())
        {
            const int u = q.front(); q.pop(); topo.push_back (u);
            for (int e : outEdges[(size_t) u])
            {
                auto& ed = edges[(size_t) e];
                if (! live[(size_t) ed.d] || ! isDep (ed)) continue;
                if (--indeg[(size_t) ed.d] == 0) q.push (ed.d);
            }
        }
    }
    std::vector<Domain> dom ((size_t) N, Domain::Voice);
    for (int u : topo)
    {
        auto& pn = patch.nodes[(size_t) u];
        // Audio FX patches run every module once, all the time (no notes needed to hear the effect)
        if (! pn.global && (patch.settings.gridMode != GridMode::AudioFX || patch.settings.audioVoices)) { dom[(size_t) u] = Domain::Voice; continue; }
        Domain d = Domain::Pre;
        for (int e : inEdges[(size_t) u])
        {
            auto& ed = edges[(size_t) e];
            if (! live[(size_t) ed.s] || ! isDep (ed)) continue;
            if (dom[(size_t) ed.s] != Domain::Pre) d = Domain::Post;
        }
        dom[(size_t) u] = d;
    }
    // 5b. voice-invariant hoisting: modulation-only modules that use no note data, whose inputs are
    //     global and whose consumers are all global, are computed once instead of per voice.
    int hoisted = 0;
    {
        std::vector<char> inv ((size_t) N, char{0});
        for (int u : topo)
        {
            auto& pn = patch.nodes[(size_t) u];
            if (dom[(size_t) u] != Domain::Voice) continue;
            const auto& sp = pn.node->spec;
            bool ok = ! sp.outs.empty() && sp.id != "note_in";
            for (auto& o : sp.outs) if (o.type == SigType::Audio) ok = false;
            for (int p = 0; ok && p < (int) sp.ins.size(); ++p)
            {
                bool connected = false;
                for (int e : inEdges[(size_t) u])
                {
                    auto& ed = edges[(size_t) e];
                    if (ed.dp != p || ! live[(size_t) ed.s]) continue;
                    connected = true;
                    if (dom[(size_t) ed.s] == Domain::Voice && ! inv[(size_t) ed.s]) ok = false;
                }
                if (! connected && sp.ins[(size_t) p].def != DefSrc::Constant) ok = false;
            }
            inv[(size_t) u] = ok ? 1 : 0;
        }
        for (bool changed = true; changed;)
        {
            changed = false;
            for (auto it = topo.rbegin(); it != topo.rend(); ++it)
            {
                const int u = *it;
                if (! inv[(size_t) u]) continue;
                bool anyConsumer = false;
                for (int e : outEdges[(size_t) u])
                {
                    auto& ed = edges[(size_t) e];
                    if (! live[(size_t) ed.d]) continue;
                    anyConsumer = true;
                    if (dom[(size_t) ed.d] == Domain::Voice && ! inv[(size_t) ed.d]) { inv[(size_t) u] = 0; changed = true; break; }
                }
                if (! anyConsumer && inv[(size_t) u]) { inv[(size_t) u] = 0; changed = true; }
            }
        }
        for (int u : topo) if (inv[(size_t) u]) { dom[(size_t) u] = Domain::Pre; ++hoisted; }
        // consumers may now be pre-voice as well (e.g. a global node that only read hoisted modules)
        for (int u : topo)
        {
            if (dom[(size_t) u] != Domain::Post) continue;
            bool pre = true;
            for (int e : inEdges[(size_t) u])
            {
                auto& ed = edges[(size_t) e];
                if (live[(size_t) ed.s] && isDep (ed) && dom[(size_t) ed.s] != Domain::Pre) pre = false;
            }
            if (pre) dom[(size_t) u] = Domain::Pre;
        }
    }
    if (hoisted > 0)
        rep.log.push_back ("      voice-invariant hoisting: " + std::to_string (hoisted) + " modulation module(s) moved out of the voice loop");

    // v41: a global module that is fed by the voices AND feeds per-voice modules (e.g. Sampler -> Compressor -> ADSR VCA)
    //      would mix every voice into each voice's input one block late - envelopes then cut the wrong audio and it
    //      crackles. Such a module runs per voice instead (unless it can only run globally), so the chain stays a voice.
    {
        std::set<int> moved;
        for (bool changed = true; changed;)
        {
            changed = false;
            for (auto& ed : edges)
            {
                if (! live[(size_t) ed.s] || ! live[(size_t) ed.d] || ed.delayed || ! isDep (ed)) continue;
                if (dom[(size_t) ed.s] != Domain::Post || dom[(size_t) ed.d] != Domain::Voice) continue;
                if (patch.nodes[(size_t) ed.s].node->spec.forceGlobal) continue;
                dom[(size_t) ed.s] = Domain::Voice;
                moved.insert (ed.s);
                changed = true;
            }
        }
        for (int u : moved)
        {
            std::string to;
            for (int e : outEdges[(size_t) u])
                if (live[(size_t) edges[(size_t) e].d] && dom[(size_t) edges[(size_t) e].d] == Domain::Voice) { to = patch.nodes[(size_t) edges[(size_t) e].d].node->spec.name; break; }
            rep.warnings.push_back ("'" + patch.nodes[(size_t) u].node->spec.name + "' runs per voice: it gets the voices and feeds per-voice '" + to
                                    + "' (as a global module it would mix all voices one block late and crackle). For one shared instance, "
                                      "place it after the per-voice modules.");
        }
    }
    for (auto& ed : edges)
    {
        if (! live[(size_t) ed.s] || ! live[(size_t) ed.d]) continue;
        if (! ed.delayed && isDep (ed) && dom[(size_t) ed.s] == Domain::Post && dom[(size_t) ed.d] == Domain::Voice)
        {
            ed.delayed = true;
            rep.warnings.push_back ("Post-voice signal '" + patch.nodes[(size_t) ed.s].node->spec.name
                                    + "' feeds per-voice '" + patch.nodes[(size_t) ed.d].node->spec.name + "': delayed by one block (can crackle - "
                                      "it mixes every voice; use it after the voices instead)");
        }
    }
    for (auto& ed : edges)
        if (ed.delayed && live[(size_t) ed.d]) { ++rep.numFeedback; rep.feedbackCables.push_back (patch.cables[(size_t) ed.cable]); }
    for (int i = 0; i < N; ++i) rep.domains[patch.nodes[(size_t) i].id] = dom[(size_t) i];
    rep.log.push_back ("[4/7] cycles: " + std::to_string (rep.numFeedback) + " feedback cable(s) resolved with "
                       + std::to_string (setBlock.load()) + "-sample delay");

    // 6. execution units
    //    a) feedback loops (strongly connected modules) run sample by sample: the feedback cable is a 1-sample delay
    //    b) oversampled Macros run their modules at N x the rate (anything between two parts of one is absorbed)
    auto isDepRaw = [&] (const E& e) { return live[(size_t) e.s] && live[(size_t) e.d] && ! patch.nodes[(size_t) e.d].node->spec.breaksCycle && dom[(size_t) e.s] == dom[(size_t) e.d]; };
    std::vector<int> loopOf ((size_t) N, -1);
    std::vector<std::vector<int>> loops;
    if (patch.settings.feedbackMode == 0)
    {
        std::vector<int> index ((size_t) N, -1), low ((size_t) N, 0), stk;
        std::vector<char> onStk ((size_t) N, char{0});
        int counter = 0;
        struct Fr { int u; size_t k; };
        for (int root = 0; root < N; ++root)
        {
            if (! live[(size_t) root] || index[(size_t) root] >= 0) continue;
            std::vector<Fr> cs { { root, 0 } };
            index[(size_t) root] = low[(size_t) root] = counter++; stk.push_back (root); onStk[(size_t) root] = 1;
            while (! cs.empty())
            {
                const int u = cs.back().u;
                if (cs.back().k < outEdges[(size_t) u].size())
                {
                    const auto& ed = edges[(size_t) outEdges[(size_t) u][cs.back().k++]];
                    if (! isDepRaw (ed)) continue;
                    const int w = ed.d;
                    if (index[(size_t) w] < 0)
                    {
                        index[(size_t) w] = low[(size_t) w] = counter++; stk.push_back (w); onStk[(size_t) w] = 1;
                        cs.push_back ({ w, 0 });
                    }
                    else if (onStk[(size_t) w]) low[(size_t) u] = std::min (low[(size_t) u], index[(size_t) w]);
                }
                else
                {
                    if (low[(size_t) u] == index[(size_t) u])
                    {
                        std::vector<int> comp;
                        for (;;) { const int w = stk.back(); stk.pop_back(); onStk[(size_t) w] = 0; comp.push_back (w); if (w == u) break; }
                        bool selfLoop = false;
                        if (comp.size() == 1) for (int e : outEdges[(size_t) u]) if (edges[(size_t) e].d == u && isDepRaw (edges[(size_t) e])) selfLoop = true;
                        if (comp.size() > 1 || selfLoop)
                        {
                            for (int w : comp) loopOf[(size_t) w] = (int) loops.size();
                            loops.push_back (comp);
                        }
                    }
                    cs.pop_back();
                    if (! cs.empty()) low[(size_t) cs.back().u] = std::min (low[(size_t) cs.back().u], low[(size_t) u]);
                }
            }
        }
    }
    // oversampled regions: one per (Macro, domain)
    std::vector<int> regionOf ((size_t) N, -1);
    std::vector<int> regionFactor;
    {
        std::map<std::pair<int, int>, int> key;
        for (int i = 0; i < N; ++i)
        {
            const auto& pn = patch.nodes[(size_t) i];
            if (! live[(size_t) i] || pn.osFactor <= 1 || pn.osRegion < 0) continue;
            const auto k = std::make_pair (pn.osRegion, (int) dom[(size_t) i]);
            auto it = key.find (k);
            if (it == key.end()) { it = key.insert ({ k, (int) regionFactor.size() }).first; regionFactor.push_back (1); }
            regionOf[(size_t) i] = it->second;
            regionFactor[(size_t) it->second] = std::max (regionFactor[(size_t) it->second], pn.osFactor);
        }
        // absorb modules sandwiched between parts of a region (else the region could not run as one unit)
        for (int guard = 0; guard < 8; ++guard)
        {
            bool changed = false;
            for (int r = 0; r < (int) regionFactor.size(); ++r)
            {
                std::vector<char> desc ((size_t) N, char{0}), anc ((size_t) N, char{0});
                std::vector<int> st;
                for (int i = 0; i < N; ++i) if (regionOf[(size_t) i] == r) st.push_back (i);
                auto walk = [&] (std::vector<char>& mark, bool forward)
                {
                    std::vector<int> q = st;
                    while (! q.empty())
                    {
                        const int u = q.back(); q.pop_back();
                        for (int e : (forward ? outEdges : inEdges)[(size_t) u])
                        {
                            const auto& ed = edges[(size_t) e];
                            if (! isDepRaw (ed) || ed.delayed) continue;
                            const int w = forward ? ed.d : ed.s;
                            if (! mark[(size_t) w]) { mark[(size_t) w] = 1; q.push_back (w); }
                        }
                    }
                };
                walk (desc, true); walk (anc, false);
                for (int i = 0; i < N; ++i)
                    if (desc[(size_t) i] && anc[(size_t) i] && regionOf[(size_t) i] != r)
                    {
                        const int other = regionOf[(size_t) i];
                        if (other >= 0)
                        {
                            for (int j = 0; j < N; ++j) if (regionOf[(size_t) j] == other) regionOf[(size_t) j] = r;
                            regionFactor[(size_t) r] = std::max (regionFactor[(size_t) r], regionFactor[(size_t) other]);
                            regionFactor[(size_t) other] = 0;
                        }
                        else regionOf[(size_t) i] = r;
                        changed = true;
                    }
            }
            if (! changed) break;
        }
    }
    // units: regions first, then loops (a loop inside a region runs inside it)
    struct UnitDef { bool region; int factor; int idx; int parentRegion = -1; std::vector<int> members; };
    std::vector<UnitDef> udefs;
    std::vector<int> regionUnit (regionFactor.size(), -1), loopUnit (loops.size(), -1);
    for (int r = 0; r < (int) regionFactor.size(); ++r)
        if (regionFactor[(size_t) r] > 1) { regionUnit[(size_t) r] = (int) udefs.size(); udefs.push_back ({ true, regionFactor[(size_t) r], r }); }
    for (int l = 0; l < (int) loops.size(); ++l)
    {
        loopUnit[(size_t) l] = (int) udefs.size();
        UnitDef d { false, 1, l };
        const int r0 = regionOf[(size_t) loops[(size_t) l][0]];
        d.parentRegion = r0 >= 0 ? regionUnit[(size_t) r0] : -1;
        udefs.push_back (d);
    }
    std::vector<int> unitOf ((size_t) N, -1);          // top-level unit a module belongs to (for scheduling)
    for (int u : topo)
    {
        if (regionOf[(size_t) u] >= 0 && regionUnit[(size_t) regionOf[(size_t) u]] >= 0) unitOf[(size_t) u] = regionUnit[(size_t) regionOf[(size_t) u]];
        else if (loopOf[(size_t) u] >= 0) unitOf[(size_t) u] = loopUnit[(size_t) loopOf[(size_t) u]];
        if (unitOf[(size_t) u] >= 0) udefs[(size_t) unitOf[(size_t) u]].members.push_back (u);
        if (loopOf[(size_t) u] >= 0 && unitOf[(size_t) u] != loopUnit[(size_t) loopOf[(size_t) u]])
            udefs[(size_t) loopUnit[(size_t) loopOf[(size_t) u]]].members.push_back (u);     // loop nested in a region
    }
    int loopMembers = 0; for (auto& l : loops) loopMembers += (int) l.size();

    // levels per domain (for parallel scheduling); a unit counts as one node
    std::vector<int> level ((size_t) N, 0), ulevel (udefs.size(), 0);
    for (int iter = 0; iter < N + 2; ++iter)
    {
        bool changed = false;
        for (int u : topo)
        {
            int l = 0;
            for (int e : inEdges[(size_t) u])
            {
                auto& ed = edges[(size_t) e];
                if (! live[(size_t) ed.s] || ! isDep (ed) || ed.delayed || dom[(size_t) ed.s] != dom[(size_t) u]) continue;
                if (unitOf[(size_t) ed.s] >= 0 && unitOf[(size_t) ed.s] == unitOf[(size_t) u]) continue;
                const int ls = unitOf[(size_t) ed.s] >= 0 ? ulevel[(size_t) unitOf[(size_t) ed.s]] : level[(size_t) ed.s];
                l = std::max (l, ls + 1);
            }
            // a delayed (feedback) cable reads the previous block from the source's buffer: the source must run after
            // its reader, or a parallel level would overwrite the buffer while it is read (data race, torn feedback)
            for (int e : outEdges[(size_t) u])
            {
                auto& ed = edges[(size_t) e];
                if (! ed.delayed || ! live[(size_t) ed.d] || dom[(size_t) ed.d] != dom[(size_t) u] || ed.d == u) continue;
                if (patch.nodes[(size_t) ed.d].node->spec.breaksCycle) continue;
                if (unitOf[(size_t) ed.d] >= 0 && unitOf[(size_t) ed.d] == unitOf[(size_t) u]) continue;
                const int ld = unitOf[(size_t) ed.d] >= 0 ? ulevel[(size_t) unitOf[(size_t) ed.d]] : level[(size_t) ed.d];
                l = std::max (l, ld + 1);
            }
            if (level[(size_t) u] != l) { level[(size_t) u] = l; changed = true; }
        }
        for (size_t k = 0; k < udefs.size(); ++k)
        {
            int ul = 0; for (int m : udefs[k].members) ul = std::max (ul, level[(size_t) m]);
            if (udefs[k].parentRegion < 0 && ulevel[k] != ul) { ulevel[k] = ul; changed = true; }
        }
        if (! changed) break;
    }

    // prepare every module at the rate it will run at (a module whose rate changes is replaced by a fresh copy,
    // so the program still playing keeps its own instance untouched)
    std::vector<float> rateOf ((size_t) N, 1.0f);
    for (int i = 0; i < N; ++i)
        if (regionOf[(size_t) i] >= 0 && regionUnit[(size_t) regionOf[(size_t) i]] >= 0) rateOf[(size_t) i] = (float) regionFactor[(size_t) regionOf[(size_t) i]];
    for (int u : topo)
    {
        const auto& node = *patch.nodes[size_t (u)].node;
        const bool voice = dom[size_t (u)] == Domain::Voice;
        const auto ports = node.spec.ins.size() + node.spec.outs.size();
        const auto scratch = ports * 2 * kMaxBlock * sizeof (float)
            * size_t (voice ? kMaxVoices : 1) * size_t (rateOf[size_t (u)]);
        const auto state = node.safetyMemoryBytes (voice ? patch.settings.voices : 1, float (sr) * rateOf[size_t (u)]);
        const auto remaining = patchMemoryBudget - rep.estimatedSafetyBytes;
        if (scratch > remaining || state > remaining - scratch)
        {
            rep.ok = false;
            rep.warnings.push_back ("Patch memory budget exceeded while planning " + node.spec.name
                + ". The previous DSP graph is still active.");
            rep.log.push_back ("Compilation stopped before allocating the planned audio and Script buffers.");
            return rep;
        }
        rep.estimatedSafetyBytes += scratch + state;
    }
    for (int i = 0; i < N; ++i)
    {
        auto& pn = patch.nodes[(size_t) i];
        if (! pn.node) continue;
        const float want = (float) sr * rateOf[(size_t) i];
        if (pn.node->preparedSr == want) continue;
        if (pn.node->preparedSr != 0.0f)
            if (auto* t = R.find (pn.type))
            {
                std::shared_ptr<Node> fresh (t->make (t->spec));
                ExtraData ex; pn.node->saveExtra (ex);
                if (! ex.empty()) fresh->loadExtra (ex);
                for (int k = 0; k < fresh->numParams() && k < pn.node->numParams(); ++k) fresh->setParam (k, pn.node->p (k));
                for (int k = 0; k < fresh->numInputStates() && k < pn.node->numInputStates(); ++k)
                    if (pn.node->inAmountUsed (k)) fresh->setInAmount (k, pn.node->inAmount (k));
                fresh->voiceReserve = pn.node->voiceReserve;
                if (realPatch != nullptr && realPatch != &patch) if (auto* rp = realPatch->find (pn.id)) rp->node = fresh;
                pn.node = fresh;
            }
        pn.node->prepare (want);
        pn.node->preparedSr = want;
        pn.node->snapSmoothing();
    }
    if (! loops.empty())
        rep.log.push_back ("      1-sample feedback: " + std::to_string (loops.size()) + " loop(s), " + std::to_string (loopMembers) + " module(s) run sample by sample");
    for (auto& d : udefs)
        if (d.region) rep.log.push_back ("      oversampled Macro: " + std::to_string (d.members.size()) + " module(s) at " + std::to_string (d.factor) + "x");

    // 7. build program
    auto prog = std::make_unique<Program>();
    prog->audioVoices = patch.settings.audioVoices && patch.settings.gridMode != GridMode::NoteFX;
    prog->blockSize = setBlock.load();
    for (auto& pn : patch.nodes) if (pn.node) prog->allNodes.push_back (pn.node);
    std::vector<int> cnOf ((size_t) N, -1);
    for (int d = 0; d < 3; ++d)
        for (int u : topo)
            if ((int) dom[(size_t) u] == d)
            {
                auto& pn = patch.nodes[(size_t) u];
                // big per-voice buffers only for the voices this patch can actually play
                pn.node->setVoiceReserve (dom[(size_t) u] == Domain::Voice ? std::clamp (patch.settings.voices, 1, kMaxVoices) : 1);
                pn.node->unisonMaintain();
                Program::CN c;
                c.node = pn.node.get(); c.keep = pn.node; c.patchId = pn.id; c.dom = dom[(size_t) u];
                c.nIn = (int) pn.node->spec.ins.size(); c.nOut = (int) pn.node->spec.outs.size();
                if (! pn.node->spec.keepDC && dcBlockOutputs)
                    for (int p = 0; p < c.nOut; ++p)
                        if (pn.node->spec.outs[(size_t) p].type == SigType::Audio) c.dcPorts.push_back (p);
                c.nV = c.dom == Domain::Voice ? kMaxVoices : 1;
                c.rateMul = rateOf[(size_t) u];
                cnOf[(size_t) u] = (int) prog->nodes.size();
                prog->idToCn[pn.id] = (int) prog->nodes.size();
                prog->nodes.push_back (std::move (c));
            }

    size_t total = 0;
    for (auto& c : prog->nodes)
    {
        c.outOff = total; total += (size_t) c.nV * (size_t) c.nOut * 2 * kMaxBlock;
        c.inOff  = total; total += (size_t) c.nV * (size_t) c.nIn * 2 * kMaxBlock;
    }
    prog->mem.assign (std::max<size_t> (total, 1), 0.0f);
    rep.bufferBytes = total * sizeof (float);

    for (int u : topo)
    {
        auto& c = prog->nodes[(size_t) cnOf[(size_t) u]];
        const auto& spec = c.node->spec;
        c.ins.resize ((size_t) c.nIn);
        for (int p = 0; p < c.nIn; ++p)
        {
            auto& in = c.ins[(size_t) p];
            const auto& ps = spec.ins[(size_t) p];
            in.param = ps.param; in.mode = ps.mode; in.def = ps.def; in.defValue = ps.defValue;
        }
        for (int e : inEdges[(size_t) u])
        {
            auto& ed = edges[(size_t) e];
            if (! live[(size_t) ed.s]) continue;
            const int scn = cnOf[(size_t) ed.s];
            uint8_t kind = 0;
            if (loopOf[(size_t) u] >= 0 && loopOf[(size_t) ed.s] == loopOf[(size_t) u] && dom[(size_t) ed.s] == dom[(size_t) u]) kind = ed.delayed ? 2 : 1;
            else if (regionOf[(size_t) u] >= 0 && regionOf[(size_t) ed.s] == regionOf[(size_t) u] && regionUnit[(size_t) regionOf[(size_t) u]] >= 0) kind = 3;
            Program::Src src { scn, ed.sp, dom[(size_t) ed.s], kind, -1 };
            if (kind == 2) src.z = c.nZ++;
            // audio into a pitch input is pitch FM: 1.0 = one octave (an oscillator at full level is clearly audible)
            if (spec.ins[(size_t) ed.dp].type == SigType::Pitch && prog->nodes[(size_t) scn].node->spec.outs[(size_t) ed.sp].type == SigType::Audio)
                src.gain = 12.0f;
            c.ins[(size_t) ed.dp].srcs.push_back (src);
            if (c.dom != Domain::Voice && dom[(size_t) ed.s] == Domain::Voice)
                prog->voiceTaps.push_back ({ scn, ed.sp, Domain::Voice });
        }
        for (int p = 0; p < c.nIn; ++p)
        {
            auto& in = c.ins[(size_t) p];
            for (auto& sr_ : in.srcs) if (sr_.kind != 0) in.special = true;
            // a note-pitch input fed only by modulation (audio / mod / gate, no pitch signal) keeps the note as its base
            if (in.def == DefSrc::NotePitch && ! in.srcs.empty())
            {
                bool anyPitch = false;
                for (auto& sr_ : in.srcs) anyPitch |= prog->nodes[(size_t) sr_.cn].node->spec.outs[(size_t) sr_.port].type == SigType::Pitch;
                in.keepDef = ! anyPitch;
            }
            bool scaled = false; for (auto& sr_ : in.srcs) scaled |= sr_.gain != 1.0f;
            in.normMod = false;
            if (in.param >= 0 && in.param < c.node->numParams() && ! c.node->spec.params[(size_t) in.param].isChoice())
                for (auto& sr_ : in.srcs) in.normMod |= prog->nodes[(size_t) sr_.cn].node->spec.normModOut;
            const bool inRegion = regionOf[(size_t) u] >= 0 && regionUnit[(size_t) regionOf[(size_t) u]] >= 0;
            in.alias = in.srcs.size() == 1 && (in.param < 0 || in.mode == InMode::Replace)
                       && ! (c.dom != Domain::Voice && in.srcs[0].dom == Domain::Voice)
                       && ! c.node->inAmountUsed (p) && ! in.special && ! inRegion && ! in.keepDef && ! scaled && ! in.normMod;
        }
        {
            uint64_t mask = 0;
            for (int p = 0; p < c.nIn && p < 64; ++p) if (! c.ins[(size_t) p].srcs.empty()) mask |= (uint64_t) 1 << p;
            c.node->connectedIns.store (mask, std::memory_order_release);
        }
        {
            const auto cat = spec.cat;
            const bool effect = cat == Category::FX || cat == Category::Filter || cat == Category::Shaper || cat == Category::Granular
                                || (cat == Category::Spectral && spec.id == "resynth");
            bool audioIn = false;
            for (int p = 0; p < c.nIn; ++p)
            {
                const auto& in = c.ins[(size_t) p];
                if (in.srcs.empty()) continue;
                const auto t = spec.ins[(size_t) p].type;
                if (t == SigType::Audio || t == SigType::Gate) c.sleepIns.push_back (p);
                if (t == SigType::Audio && ! in.special) audioIn = true;
            }
            if (! effect || ! audioIn || loopOf[(size_t) u] >= 0) c.sleepIns.clear();
            c.quiet.assign ((size_t) c.nV, 0);
        }
        if (loopOf[(size_t) u] >= 0)
        {
            c.loopZ.assign ((size_t) c.nV * (size_t) std::max (1, c.nZ) * 2, 0.0f);
            c.tmpIn.assign ((size_t) c.nV * (size_t) std::max (1, c.nIn) * 2, nullptr);
            c.tmpOut.assign ((size_t) c.nV * (size_t) std::max (1, c.nOut) * 2, nullptr);
        }

        c.inPtrs.resize ((size_t) c.nV * (size_t) c.nIn * 2);
        c.inBufs.resize ((size_t) c.nV * (size_t) c.nIn * 2);
        c.outPtrs.resize ((size_t) c.nV * (size_t) c.nOut * 2);
        c.dc.assign ((size_t) c.nV * c.dcPorts.size() * 4, 0.0f);
        for (int v = 0; v < c.nV; ++v)
        {
            for (int p = 0; p < c.nOut; ++p)
                for (int ch = 0; ch < 2; ++ch)
                    c.outPtrs[((size_t) v * (size_t) c.nOut + (size_t) p) * 2 + (size_t) ch]
                        = prog->mem.data() + c.outOff + (((size_t) v * (size_t) c.nOut + (size_t) p) * 2 + (size_t) ch) * kMaxBlock;
            for (int p = 0; p < c.nIn; ++p)
                for (int ch = 0; ch < 2; ++ch)
                {
                    const size_t k = ((size_t) v * (size_t) c.nIn + (size_t) p) * 2 + (size_t) ch;
                    float* own = prog->mem.data() + c.inOff + k * kMaxBlock;
                    c.inBufs[k] = own;
                    const auto& in = c.ins[(size_t) p];
                    if (in.alias)
                    {
                        const auto& s = in.srcs[0];
                        c.inPtrs[k] = prog->outBuf (s.cn, s.dom == Domain::Voice ? v : 0, s.port, ch);
                    }
                    else c.inPtrs[k] = own;
                }
        }
    }

    std::unordered_map<int, int> widthCount;
    // execution units
    for (size_t k = 0; k < udefs.size(); ++k)
    {
        const auto& d = udefs[k];
        Program::Unit U;
        U.region = d.region; U.factor = d.factor;
        for (int m : d.members) U.members.push_back (cnOf[(size_t) m]);
        U.dom = d.members.empty() ? Domain::Voice : dom[(size_t) d.members[0]];
        U.lead = U.members.empty() ? -1 : U.members[0];
        if (d.region)
        {
            std::vector<char> seenLoop (udefs.size(), char{0});
            for (int m : d.members)
            {
                const int lu = loopOf[(size_t) m] >= 0 ? loopUnit[(size_t) loopOf[(size_t) m]] : -1;
                if (lu >= 0) { if (! seenLoop[(size_t) lu]) { seenLoop[(size_t) lu] = 1; U.seq.push_back (-(1 + lu)); } }
                else U.seq.push_back (cnOf[(size_t) m]);
                const auto& c = prog->nodes[(size_t) cnOf[(size_t) m]];
                for (int p = 0; p < c.nIn; ++p)
                {
                    bool filtered = false;
                    for (auto& sr_ : c.ins[(size_t) p].srcs) if (sr_.kind == 0) filtered = true;
                    U.ins.push_back ({ cnOf[(size_t) m], p, filtered });
                }
                for (int p = 0; p < c.nOut; ++p)
                {
                    bool external = false;
                    for (int e : outEdges[(size_t) m])
                    {
                        const auto& ed = edges[(size_t) e];
                        if (ed.sp == p && live[(size_t) ed.d] && regionOf[(size_t) ed.d] != regionOf[(size_t) m]) external = true;
                    }
                    if (external) U.outs.push_back ({ cnOf[(size_t) m], p, true });
                }
            }
            U.nVoices = U.dom == Domain::Voice ? std::clamp (patch.settings.voices, 1, kMaxVoices) : 1;
            for (int f = U.factor; f > 1; f /= 2) ++U.stages;
            const size_t chunk = (size_t) U.factor * kMaxBlock;
            U.upIn.assign ((size_t) U.nVoices * U.ins.size() * 2 * chunk, 0.0f);
            U.upOut.assign ((size_t) U.nVoices * U.outs.size() * 2 * chunk, 0.0f);
            U.fUp.assign ((size_t) U.nVoices * U.ins.size() * 2 * (size_t) U.stages, Program::OsStage {});
            U.fDown.assign ((size_t) U.nVoices * U.outs.size() * 2 * (size_t) U.stages, Program::OsStage {});
        }
        if (d.parentRegion < 0 && U.lead >= 0) prog->nodes[(size_t) U.lead].unit = (int) k;
        prog->units.push_back (std::move (U));
    }

    for (int u : topo)
    {
        const int cn = cnOf[(size_t) u];
        const int d = (int) dom[(size_t) u];
        auto& lv = prog->levels[d];
        const int uu = unitOf[(size_t) u];
        if (uu >= 0 && prog->units[(size_t) uu].lead != cn) { /* runs inside its unit */ }
        else
        {
            const int lvlIdx = uu >= 0 ? ulevel[(size_t) uu] : level[(size_t) u];
            if ((int) lv.size() <= lvlIdx) lv.resize ((size_t) lvlIdx + 1);
            lv[(size_t) lvlIdx].push_back (cn);
        }
        if (patch.nodes[(size_t) u].node->spec.breaksCycle)
            prog->breakers[d == 1 ? 1 : 2].push_back (cn);
        if (patch.nodes[(size_t) u].node->spec.isAudioOut) prog->audioOuts.push_back (cn);
        if (patch.nodes[(size_t) u].node->spec.midiNode) prog->midiNodes.push_back (cn);
    }
    for (auto& pn : patch.nodes)
        if (pn.node && pn.type == "voice_stack") { prog->stackNode = pn.node.get(); break; }
    // v17 MIDI learn maps
    for (auto& m : patch.ccMaps)
        if (auto* pn = patch.find (m.node))
            if (pn->node && m.param >= 0 && m.param < pn->node->numParams() && m.cc >= 0 && m.cc < 128)
                prog->ccMaps.push_back ({ m.cc, m.channel, pn->node.get(), m.param, m.lo, m.hi });
    // v17 shared tables: every Table Rec reserves its table (grows, never shrinks while the patch runs)
    for (int u : topo)
    {
        auto& pn = patch.nodes[(size_t) u];
        if (pn.type != "table_rec" || ! pn.node) continue;
        const int slot = std::clamp (pn.node->pi (0) - 1, 0, kNumTables - 1);
        const int need = std::max (64, (int) std::ceil (std::clamp (pn.node->p (1), 0.01f, 60.0f) * (float) sr)) + 4;
        auto& t = tableBank[(size_t) slot];
        if (t == nullptr || t->frames < need)
        {
            auto nt = std::make_shared<TableData>();
            nt->frames = need;
            for (auto& c : nt->ch) c.assign ((size_t) need, 0.0f);
            if (t != nullptr)
            {
                const int keep = std::min (t->valid.load(), need);
                for (int c = 0; c < 2; ++c) std::copy (t->ch[c].begin(), t->ch[c].begin() + keep, nt->ch[c].begin());
                nt->valid.store (keep); nt->writePos.store (std::min (t->writePos.load(), need - 1));
            }
            t = std::move (nt);
        }
    }
    prog->tables = tableBank;
    for (int i = 0; i < kNumTables; ++i) prog->tablePtrs[i] = tableBank[(size_t) i].get();
    // v17 latency graph (slowest path to an Audio Out): modules in schedule order, upstream links without the
    // delayed feedback edges
    {
        latGraph.clear(); latOuts.clear();
        std::vector<int> pos (prog->nodes.size(), -1);
        // v20: oversampled Macros delay what passes through them - linear-phase half-band FIRs, (taps - 1) / 2 samples at
        // their own rate: up (47 taps at 2x, then 19 taps per further doubling) and down mirror each other
        std::vector<int> nodeRegionFactor (prog->nodes.size(), 0);
        for (auto& U : prog->units) if (U.region && U.factor > 1) for (int m : U.members) if (m >= 0 && m < (int) nodeRegionFactor.size()) nodeRegionFactor[(size_t) m] = U.factor;
        auto oneWay = [] (int factor)
        {
            double d = 0;
            if (factor >= 2) d += 23.0 / 2.0;                                   // sharp stage, next to the base rate
            for (int f = 4; f <= factor; f *= 2) d += 9.0 / (double) f;        // short stages
            return d;
        };
        for (int u : topo)
        {
            const int cn = cnOf[(size_t) u];
            if (cn < 0) continue;
            pos[(size_t) cn] = (int) latGraph.size();
            LatNode ln; ln.node = patch.nodes[(size_t) u].node;
            for (auto& in : prog->nodes[(size_t) cn].ins)
                for (auto& sr_ : in.srcs)
                    if (sr_.kind != 2 && sr_.cn >= 0 && pos[(size_t) sr_.cn] >= 0)
                    {
                        const int fs = nodeRegionFactor[(size_t) sr_.cn], fd = nodeRegionFactor[(size_t) cn];
                        ln.ups.push_back (pos[(size_t) sr_.cn]);
                        ln.upExtra.push_back (fs == fd ? 0.0f : (float) ((fs > 1 ? oneWay (fs) : 0.0) + (fd > 1 ? oneWay (fd) - 0.5 : 0.0)));   // upsampling starts on the even phase: half a sample less
                    }
            latGraph.push_back (std::move (ln));
        }
        for (int cn : prog->audioOuts) if (pos[(size_t) cn] >= 0) latOuts.push_back (pos[(size_t) cn]);
    }
    for (auto& m : patch.macroMaps)
        if (auto* pn = patch.find (m.node))
            if (pn->node && m.param >= 0 && m.param < pn->node->numParams() && m.macro >= 0 && m.macro < kNumMacros)
                prog->macroMaps.push_back ({ m.macro, pn->node.get(), m.param, m.lo, m.hi });
    for (int d = 0; d < 3; ++d)
    {
        rep.levels[d] = (int) prog->levels[d].size();
        for (auto& l : prog->levels[d]) rep.maxWidth = std::max (rep.maxWidth, (int) l.size());
    }
    {
        int nd[3] {};
        for (auto& c : prog->nodes) ++nd[(int) c.dom];
        rep.log.push_back ("[5/7] domains: " + std::to_string (nd[0]) + " pre-voice, " + std::to_string (nd[1])
                           + " per-voice, " + std::to_string (nd[2]) + " post-voice (mono/global)");
    }
    rep.log.push_back ("[6/7] schedule: levels pre/voice/post = " + std::to_string (rep.levels[0]) + "/"
                       + std::to_string (rep.levels[1]) + "/" + std::to_string (rep.levels[2])
                       + ", max parallel width " + std::to_string (rep.maxWidth));
    // v29.23: does anything in the voice react to the note gate? If not (an oscillator wired straight to the output),
    // released notes would sound forever - they now fade out in 30 ms after note-off
    for (const auto& cn : prog->nodes)
    {
        if (cn.node->spec.cat == Category::Envelope) prog->gateAware = true;
        for (const auto& in : cn.node->spec.ins) if (in.def == DefSrc::NoteGate) prog->gateAware = true;
    }
    {   // v41: unique audio voice taps for the steal declicker
        for (const auto& t : prog->voiceTaps)
        {
            const auto& sp = prog->nodes[(size_t) t.cn].node->spec;
            if (t.port < 0 || t.port >= (int) sp.outs.size() || sp.outs[(size_t) t.port].type != SigType::Audio) continue;
            bool dup = false;
            for (const auto& d : prog->declickTaps) dup |= d.cn == t.cn && d.port == t.port;
            if (! dup) prog->declickTaps.push_back (t);
        }
        prog->declickLast.assign (prog->declickTaps.size() * (size_t) kMaxVoices * 2, 0.0f);
        prog->declickOfs.assign (prog->declickLast.size(), 0.0f);
        prog->declickLast2.assign (prog->declickLast.size(), 0.0f);
        prog->declickSlope.assign (prog->declickLast.size(), 0.0f);
        prog->declickAge.assign ((size_t) kMaxVoices, 0);
    }
    {
        std::ostringstream os;
        os << "[7/7] buffers: " << (rep.bufferBytes / 1024) << " KiB, " << prog->voiceTaps.size() << " voice-sum taps, "
           << prog->audioOuts.size() << " audio output(s), threads: " << (pool.numWorkers() + 1);
        rep.log.push_back (os.str());
        rep.log.push_back ("      Planned graph and Script memory: " + std::to_string (rep.estimatedSafetyBytes / 1024)
            + " KiB of " + std::to_string (patchMemoryBudget / 1024) + " KiB");
    }
    if (prog->audioOuts.empty()) rep.warnings.push_back ("No Audio Out module: the patch is silent");

    rep.compileMs = std::chrono::duration<double, std::milli> (Clock::now() - t0).count();
    prog->generation = ++nextGeneration;
    program.publish (std::move (prog));
    return rep;
}

//------------------------------------------------------------------------------
// MIDI / voices
int Engine::allocVoice()
{
    const int limit = std::min ({ setVoices.load(), guardLimit, kMaxVoices });
    for (int i = 0; i < limit; ++i) if (! voices[i].active) return i;
    int best = -1; uint64_t bestAge = ~0ull;
    for (int i = 0; i < limit; ++i) if (! voices[i].gate && voices[i].age < bestAge) { best = i; bestAge = voices[i].age; }
    if (best >= 0) return best;
    for (int i = 0; i < limit; ++i) if (voices[i].age < bestAge) { best = i; bestAge = voices[i].age; }
    return std::max (best, 0);
}

void Engine::noteOn (int note, float vel, Program& prog, int channel, int stackIndex, int stackCount)
{
    if (keyMuted (note, channel)) return;           // v17: key not mapped by the tuning (.kbm 'x' / MTS-ESP filter)
    const float keyP = keyPitch (note, channel);
    const VoiceMode mode = (VoiceMode) setMode.load();
    const float glide = setGlide.load();
    int vIdx = 0;
    bool retrig = true;
    if (mode == VoiceMode::Poly)
    {
        // v29.23 safety: a note-on for a key that is still sounding (hosts like FL repeat notes on a looping pattern /
        // re-sent note-ons without a note-off) retriggers that key's voice instead of stacking a new one on top -
        // otherwise every pass added another copy of the note (sources without an envelope never die) and the level
        // multiplied pass after pass
        vIdx = -1;
        const int limit = std::min ({ setVoices.load(), guardLimit, kMaxVoices });
        for (int i = 0; i < limit; ++i)
            if (voices[i].active && voices[i].note == note && voices[i].channel == channel && voices[i].stackIndex == stackIndex)
            { if (vIdx < 0 || voices[i].gate) vIdx = i; }
        if (vIdx < 0) vIdx = allocVoice();
    }
    else
    {
        noteStack.erase (std::remove (noteStack.begin(), noteStack.end(), note), noteStack.end());
        noteStack.push_back (note);
        if (mode == VoiceMode::Legato && voices[0].gate) retrig = false;
    }
    auto& v = voices[vIdx];
    v.stackIndex = stackIndex; v.stackCount = stackCount;
    const bool wasActive = v.active;
    const float currentPitch = wasActive ? v.pitchEnd : lastPitch;
    v.active = true; v.gate = true; v.released = false; v.sustained = false;
    v.note = note;
    v.channel = channel; v.lift = 0.0f;
    if (channel >= 0)
    {
        // MPE: the member channel's current expression state applies from the start of the note
        v.noteBend = chanBend[channel] * setMPERange.load();
        v.pressure = chanPressure[channel];
        v.timbre = chanTimbre[channel];
    }
    else v.noteBend = 0.0f;
    v.age = ++voiceCounter;
    v.silentSamples = 0; v.relFade = 1.0f;
    if (wasActive && retrig) v.declick = true;      // v41: the restarted voice fades over from where it was
    if (retrig) { v.velocity = vel; v.retrig = wasActive; v.randomPerNote = Rng ((uint32_t) (voiceCounter * 2654435761u)).nextBi(); }
    // v63 glide (Phase Plant / Pigments / Avenger style):
    //  - the slide starts from the pitch the last note is at right now (mid-glide included), never from a pitch that
    //    already contains bend / vibrato (that offset used to make the slide jump)
    //  - Always: every note after the first glides; Legato: only when another key is still held
    //  - constant time (Glide = slide length) or constant rate (Glide = time per octave)
    //  - all voices of a stacked (unison) note share one decision and one source
    (void) currentPitch;
    if (stackIndex <= 0)
    {
        bool heldKey = false;
        if (mode == VoiceMode::Poly) { for (int i = 0; i < kMaxVoices; ++i) if (i != vIdx && voices[i].gate && voices[i].active) { heldKey = true; break; } }
        else heldKey = noteStack.size() > 1 && wasActive && voices[0].gate;
        const float from = (mode != VoiceMode::Poly && wasActive) ? v.glideNow : lastGlideNow;
        stackLegato = heldKey;
        stackGlide = glide > 0.0f && havePlayed && (setGlideMode.load() == 0 || heldKey) && std::abs (from - keyP) > 1.0e-4f;
        stackGlideFrom = from;
    }
    v.legatoNote = stackLegato;
    if (stackGlide)
    {
        v.glideFrom = stackGlideFrom; v.glidePos = 0.0f;
        v.glideDurMs = setGlideType.load() == 1 ? glide * std::abs (keyP - stackGlideFrom) / 12.0f : glide;
        v.glideNow = stackGlideFrom;
        if (! wasActive) v.pitchStart = v.pitchEnd = stackGlideFrom + gi.pitchBend * setBend.load() + curVib + v.noteBend;
    }
    else { v.glideFrom = keyP; v.glideNow = keyP; v.glidePos = 1.0f; v.glideDurMs = 0.0f; v.pitchStart = v.pitchEnd = keyP + gi.pitchBend * setBend.load() + curVib + v.noteBend; }
    lastPitch = keyP;
    if (stackIndex <= 0) lastGlideNow = v.glideNow;
    havePlayed = true;
    lastVoice = v;
    if (retrig)
        for (int i = 0; i < (int) prog.nodes.size(); ++i) prog.nodes[(size_t) i].node->noteOnAll (vIdx, v);
}

void Engine::noteOff (int note, int channel, float releaseVel)
{
    const VoiceMode mode = (VoiceMode) setMode.load();
    if (mode != VoiceMode::Poly)
    {
        noteStack.erase (std::remove (noteStack.begin(), noteStack.end(), note), noteStack.end());
        auto& v = voices[0];
        if (! noteStack.empty())
        {
            if (v.note == note)
            {
                v.note = noteStack.back();
                const float gl = setGlide.load(), back = keyPitch (v.note, v.channel);
                v.glideFrom = v.glideNow;                 // v63: from the current glide pitch (no bend / vibrato in it)
                v.glidePos = gl > 0 ? 0.0f : 1.0f;
                v.glideDurMs = setGlideType.load() == 1 ? gl * std::abs (back - v.glideFrom) / 12.0f : gl;
                if (mode == VoiceMode::Mono) { v.retrig = true; v.declick = true; }   // v41: back to a held note, no click
            }
            return;
        }
        if (v.note == note) { if (sustain) v.sustained = true; else { v.gate = false; v.released = true; } }
        return;
    }
    for (auto& v : voices)
        if (v.active && v.gate && v.note == note && (channel < 0 || v.channel == channel))
        {
            v.lift = releaseVel;
            if (sustain) v.sustained = true;
            else { v.gate = false; v.released = true; }
        }
}

void Engine::handleMidi (const MidiEv& e, Program& prog, bool fromHost)
{
    const int type = e.status & 0xf0;
    if (type >= 0x80 && type < 0xf0 && (e.d1 > 127 || e.d2 > 127)) return;
    const bool isOn = type == 0x90 && e.d2 > 0, isOff = type == 0x80 || (type == 0x90 && e.d2 == 0);
    if (fromHost && (isOn || isOff))
    {
        held.erase (std::remove (held.begin(), held.end(), (int) e.d1), held.end());
        if (isOn) { held.push_back (e.d1); gi.lastKey = e.d1; }
        gi.numHeld = std::min ((int) held.size(), 16);
        for (int i = 0; i < gi.numHeld; ++i) gi.heldNotes[i] = held[held.size() - (size_t) gi.numHeld + (size_t) i];
        ++gi.keyEpoch;
        bool intercept = false;
        for (int cn : prog.midiNodes) if (prog.nodes[(size_t) cn].node->interceptsHostNotes()) intercept = true;
        if (intercept) return;
    }
    const int ch = e.status & 0x0f;
    if (type == 0xB0)
    {
        // v17: every controller is available to modules (MIDI CC In) and to learned parameter maps
        const float v = e.d2 / 127.0f;
        gi.cc[ch][e.d1] = v; ++gi.ccEpoch[ch][e.d1];
        gi.cc[16][e.d1] = v; ++gi.ccEpoch[16][e.d1];
        if (learnNode.load (std::memory_order_relaxed) >= 0 && e.d1 != 6 && e.d1 != 38 && e.d1 != 98 && e.d1 != 99 && e.d1 != 100 && e.d1 != 101 && e.d1 < 120 && (e.flags & 1) == 0)
            if (learnResult.load (std::memory_order_relaxed) < 0) learnResult.store (e.d1 | (ch << 8));
        for (auto& m : prog.ccMaps)
            if (m.cc == e.d1 && (m.channel < 0 || m.channel == ch))
            {
                const auto& ps = m.node->spec.params[(size_t) m.param];
                m.node->setParam (m.param, ps.fromNorm (m.lo + (m.hi - m.lo) * v));
            }
    }
    else if (type == 0xC0)
    {
        gi.program[ch] = e.d1; ++gi.programEpoch[ch];
        gi.program[16] = e.d1; ++gi.programEpoch[16];
        return;
    }
    // MPE (lower zone): channel 1 is the master channel, 2-16 are member channels with per-note expression
    const bool member = setMPE.load() && ch != 0 && (e.flags & 1) == 0;
    if (type == 0xB0 && (e.d1 == 101 || e.d1 == 100 || e.d1 == 6))
    {
        // RPN tracking: MPE Configuration Message (RPN 6) and pitch-bend sensitivity (RPN 0)
        if (e.d1 == 101) rpnMsb[ch] = e.d2;
        else if (e.d1 == 100) rpnLsb[ch] = e.d2;
        else
        {
            const int rpn = rpnMsb[ch] * 128 + rpnLsb[ch];
            if (rpn == 6 && ch == 0) { setMPE.store (e.d2 > 0); mpeDetected.store (e.d2 > 0); }
            else if (rpn == 0 && ch != 0) setMPERange.store ((float) std::max (1, (int) e.d2));
            else if (rpn == 0 && ch == 0) setBend.store ((float) std::max (0, (int) e.d2));
        }
        return;
    }
    if (prog.audioVoices && (isOn || isOff)) return;
    if (isOn)
    {
        // Voice Stack: one note plays several voices (poly mode)
        const int stack = (prog.stackNode != nullptr && (VoiceMode) setMode.load() == VoiceMode::Poly)
                              ? std::clamp (prog.stackNode->pi (0), 1, std::max (1, std::min (setVoices.load(), kMaxVoices))) : 1;
        for (int k = 0; k < stack; ++k) noteOn (e.d1, e.d2 / 127.0f, prog, member ? ch : -1, k, stack);
    }
    else if (isOff) noteOff (e.d1, member ? ch : -1, type == 0x80 ? e.d2 / 127.0f : 0.0f);
    else if (type == 0xE0)
    {
        const float b = ((float) ((e.d2 << 7) | e.d1) - 8192.0f) / 8192.0f;
        if (member) { chanBend[ch] = b; for (auto& v : voices) if (v.active && v.channel == ch) v.noteBend = b * setMPERange.load(); }
        else gi.pitchBend = b;
    }
    else if (type == 0xD0)
    {
        if (member) { chanPressure[ch] = e.d1 / 127.0f; for (auto& v : voices) if (v.active && v.channel == ch) v.pressure = chanPressure[ch]; }
        else { gi.pressure = e.d1 / 127.0f; for (auto& v : voices) if (v.active) v.pressure = gi.pressure; }
    }
    else if (type == 0xA0) { for (auto& v : voices) if (v.active && v.note == e.d1) v.pressure = e.d2 / 127.0f; }
    else if (type == 0xB0 && member && e.d1 == 74)
    {
        chanTimbre[ch] = e.d2 / 127.0f;
        for (auto& v : voices) if (v.active && v.channel == ch) v.timbre = chanTimbre[ch];
    }
    else if (type == 0xB0)
    {
        if (e.d1 == 1) gi.modWheel = e.d2 / 127.0f;
        else if (e.d1 == 74) { gi.timbre = e.d2 / 127.0f; for (auto& v : voices) if (v.active) v.timbre = gi.timbre; }
        else if (e.d1 == 64)
        {
            sustain = e.d2 >= 64;
            if (! sustain) for (auto& v : voices) if (v.sustained) { v.sustained = false; v.gate = false; v.released = true; }
        }
        else if (e.d1 == 123 || e.d1 == 120)
        {
            for (auto& v : voices) { v.gate = false; v.released = true; if (e.d1 == 120) v.active = false; }
            noteStack.clear();
        }
    }
}

//------------------------------------------------------------------------------
// Execution
void Engine::fillInputs (Program& prog, Program::CN& c, int v, int n) noexcept
{
    const VoiceInfo& vi = (c.dom == Domain::Voice) ? voices[v] : lastVoice;
    for (int p = 0; p < c.nIn; ++p)
    {
        const auto& in = c.ins[(size_t) p];
        if (in.alias) continue;
        if (in.srcs.empty() && p < (int) c.node->spec.ins.size() && c.node->spec.ins[(size_t) p].autoMod) continue;   // unused knob input: nobody reads it
        for (int ch = 0; ch < 2; ++ch)
        {
            float* d = c.inBufs[((size_t) v * (size_t) c.nIn + (size_t) p) * 2 + (size_t) ch];
            // base value
            float a = 0.0f, b = 0.0f;
            if (in.srcs.empty() || in.keepDef)
            {
                switch (in.def)
                {
                    case DefSrc::NotePitch: a = vi.pitchStart; b = vi.pitchEnd; break;
                    case DefSrc::NoteGate:  a = b = vi.gate ? 1.0f : 0.0f; break;
                    case DefSrc::Velocity:  a = b = vi.velocity; break;
                    default:                a = b = in.defValue; break;
                }
                if (in.param >= 0 && in.def == DefSrc::Constant) { a = c.node->smoothStart (in.param); b = c.node->smoothEnd (in.param); }
            }
            else if (in.param >= 0 && in.mode == InMode::Add) { a = c.node->smoothStart (in.param); b = c.node->smoothEnd (in.param); }

            const bool rampBase = in.param >= 0 && ((in.srcs.empty() || in.keepDef) ? in.def == DefSrc::Constant : in.mode == InMode::Add);
            if (rampBase) c.node->fillSmoothSamples(in.param,d,n,1);
            else if (a == b) std::fill (d, d + n, a);
            else { const float inc = (b - a) / (float) n; float x = a + inc; for (int i = 0; i < n; ++i, x += inc) d[i] = x; }
            if (in.srcs.empty() && in.def == DefSrc::NoteGate && vi.retrig) d[0] = 0.0f;

            const float amt = in.srcs.empty() ? 1.0f : c.node->inAmount (p);
            for (const auto& s : in.srcs)
            {
                if (s.kind != 0) continue;         // loop / oversampled-Macro sources: added by the unit runner
                const float g = amt * s.gain * ((prog.audioVoices && c.dom != Domain::Voice && s.dom == Domain::Voice) ? 1.0f / std::max (1, (int) activeList.size()) : 1.0f);
                if (c.dom != Domain::Voice && s.dom == Domain::Voice)
                {
                    for (int av : activeList)
                    {
                        const float* src = prog.outBuf (s.cn, av, s.port, ch);
                        if (g == 1.0f) for (int i = 0; i < n; ++i) d[i] += src[i];
                        else for (int i = 0; i < n; ++i) d[i] += src[i] * g;
                    }
                }
                else
                {
                    const float* src = prog.outBuf (s.cn, s.dom == Domain::Voice ? v : 0, s.port, ch);
                    if (g == 1.0f) for (int i = 0; i < n; ++i) d[i] += src[i];
                    else for (int i = 0; i < n; ++i) d[i] += src[i] * g;
                }
            }
            // v46: knob-range modulation (Mod Matrix): the sources move the knob in its own 0..1 range (skew included)
            if (in.normMod && ! in.srcs.empty())
            {
                const auto& ps = c.node->spec.params[(size_t) in.param];
                const bool add = in.mode == InMode::Add;
                const float a0 = add ? a : c.node->smoothEnd (in.param), b0 = add ? b : a0;
                const float inc = (b0 - a0) / (float) n;
                float base = a0 + inc;
                for (int i = 0; i < n; ++i, base += inc)
                {
                    if (add && rampBase) base = c.node->smoothSample(in.param,i+1,n);
                    const float off = d[i] - (add ? base : 0.0f);
                    d[i] = ps.fromNorm (ps.toNorm (base) + off);
                }
            }
            // universal Octave / Semi / Cents (only the controls the module does not process itself): offsets of the
            // note pitch in semitones; the Cents mod input reaches the pitch sample by sample
            if (c.node->spec.tuneEngine != 0 && p == c.node->spec.tunePitchPort)
            {
                const auto& ts = c.node->spec;
                float off = 0.0f;
                if ((ts.tuneEngine & 1) != 0) off += 12.0f * std::round (c.node->p (ts.tuneOct));
                if ((ts.tuneEngine & 2) != 0) off += std::round (c.node->p (ts.tuneSemi));
                if ((ts.tuneEngine & 4) != 0) off += 0.01f * c.node->p (ts.tuneCents);
                if (off != 0.0f) for (int i = 0; i < n; ++i) d[i] += off;
                if ((ts.tuneEngine & 4) != 0 && ts.tuneCentsPort >= 0 && ts.tuneCentsPort < c.nIn)
                {
                    const auto& cin = c.ins[(size_t) ts.tuneCentsPort];
                    const float camt = 0.01f * c.node->inAmount (ts.tuneCentsPort);
                    for (const auto& s : cin.srcs)
                    {
                        if (s.kind != 0 || (c.dom != Domain::Voice && s.dom == Domain::Voice)) continue;
                        const float* src = prog.outBuf (s.cn, s.dom == Domain::Voice ? v : 0, s.port, ch);
                        const float g = camt * s.gain;
                        for (int i = 0; i < n; ++i) d[i] += src[i] * g;
                    }
                }
            }
            if (in.param >= 0 && in.param < c.node->numParams())
            {   // v29.23: safety ceiling (filter resonance) also for modulated values
                const float hm = c.node->spec.params[(size_t) in.param].hardMax;
                if (hm < 1.0e29f) for (int i = 0; i < n; ++i) d[i] = std::min (d[i], hm);
            }
            if (NumericalFaults::scrub (d, n, 1.0e6f)) stats.numericalFaults.report (c.patchId);
            // modulated knob value per voice (UI rings)
            if (ch == 0 && in.param >= 0 && ! in.srcs.empty())
                c.node->recordVoiceMod (p, c.dom == Domain::Voice ? v : 0, d[n - 1], blockStamp.load (std::memory_order_relaxed));
        }
    }
}

void Engine::runNode (Program& prog, int cn, int v, int n, bool timed) noexcept
{
    auto& c = prog.nodes[(size_t) cn];
    if (c.unit >= 0) { runUnit (prog, c.unit, v, n, timed); return; }
    // a cycle breaker (Feedback) plays what it stored last block and reads its inputs only after the voice / domain
    // has finished (postProcess); gathering them here raced with their producers running on other threads
    const bool breaker = c.node->spec.breaksCycle;
    if (! breaker) fillInputs (prog, c, v, n);
    const bool canSleep = ! breaker && ! c.sleepIns.empty() && sleepEnabled;
    bool inQuiet = false;
    if (canSleep)
    {
        constexpr float kQuiet = 1.0e-6f;      // -120 dB
        inQuiet = true;
        const float* const* ip = c.inPtrFor (v);
        for (int p : c.sleepIns)
            for (int ch = 0; ch < 2 && inQuiet; ++ch)
            {
                const float* x = ip[(size_t) p * 2 + (size_t) ch];
                for (int i = 0; i < n; ++i) if (std::abs (x[i]) > kQuiet) { inQuiet = false; break; }
            }
        int& q = c.quiet[(size_t) v];
        if (inQuiet && q >= (int) (sr * (0.05 + (double) c.node->silentTailSeconds())))
        {
            // asleep: silent in, silent out (tails finished)
            float* const* op = c.outPtrFor (v);
            for (int k = 0; k < c.nOut * 2; ++k) std::fill (op[k], op[k] + n, 0.0f);
            ++sleepingNow;
            return;
        }
        if (! inQuiet) q = 0;
    }
    Ctx ctx;
    ctx.n = n; ctx.sr = (float) sr; ctx.voice = v; ctx.gi = &gi;
    ctx.vi = (c.dom == Domain::Voice) ? &voices[v] : &lastVoice;
    ctx.perVoice = c.dom == Domain::Voice;
    ctx.numericalFaults = &stats.numericalFaults;
    ctx.numericalOrigin = c.patchId;
    if (timed)
    {
        const auto t0 = Clock::now();
        c.node->run (ctx, c.inPtrFor (v), c.outPtrFor (v));
        c.node->nsAccum.fetch_add ((int64_t) std::chrono::duration_cast<std::chrono::nanoseconds> (Clock::now() - t0).count(),
                                   std::memory_order_relaxed);
    }
    else c.node->run (ctx, c.inPtrFor (v), c.outPtrFor (v));
    if (! c.dcPorts.empty()) dcBlock (c, v, n);
    if (canSleep && inQuiet)
    {
        // count silence only while the output is silent too (the tail has died away)
        constexpr float kQuiet = 1.0e-6f;
        bool outQuiet = true;
        float* const* op = c.outPtrFor (v);
        for (int k = 0; k < c.nOut * 2 && outQuiet; ++k)
            for (int i = 0; i < n; ++i) if (std::abs (op[k][i]) > kQuiet) { outQuiet = false; break; }
        int& q = c.quiet[(size_t) v];
        q = outQuiet ? std::min (q + n, 1 << 30) : 0;
    }
}

// every audio output is DC-free: one-pole DC blocker (~3 Hz) per voice, port and channel
void Engine::dcBlock (Program::CN& c, int v, int n) noexcept
{
    // double precision: a float one-pole this close to 1 amplifies its own rounding into a sub-audio noise floor (~ -110 dB)
    const double R = 1.0 - 2.0 * kPiD * 3.0 / sr;
    float* const* o = c.outPtrFor (v);
    const size_t k0 = (size_t) v * c.dcPorts.size() * 4;
    for (size_t k = 0; k < c.dcPorts.size(); ++k)
        for (int ch = 0; ch < 2; ++ch)
        {
            double* st = c.dc.data() + k0 + k * 4 + (size_t) ch * 2;
            double x1 = std::isfinite (st[0]) ? st[0] : 0.0;
            double y1 = std::isfinite (st[1]) ? st[1] : 0.0;
            float* d = o[(size_t) c.dcPorts[k] * 2 + (size_t) ch];
            for (int i = 0; i < n; ++i)
            {
                const double x = safeSignal (d[i]);
                y1 = x - x1 + R * y1;
                x1 = x;
                d[i] = (float) y1;
            }
            st[0] = x1; st[1] = std::abs (y1) < 1.0e-30 ? 0.0 : y1;
        }
}


//------------------------------------------------------------------------------
// Execution units: 1-sample feedback loops and oversampled Macros
namespace
{
// half-band low-pass FIRs for 2x up / down sampling (windowed sinc, Kaiser): a sharp one next to the
// base rate, a short one for the higher stages
constexpr int kTapsSharp = 47, kTapsShort = 19;
struct HalfBand { float h[48] {}; int taps = 0; };
HalfBand makeHalfBand (int taps, double beta)
{
    HalfBand b; b.taps = taps;
    const int M = (taps - 1) / 2;
    auto i0 = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 30; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; } return s; };
    double sum = 0;
    for (int k = -M; k <= M; ++k)
    {
        const double x = (double) k * 0.5;
        const double sinc = k == 0 ? 1.0 : std::sin (kPi * x) / (kPi * x);
        const double r = (double) k / (double) M;
        const double w = i0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0 (beta);
        b.h[k + M] = (float) (0.5 * sinc * w);
        sum += b.h[k + M];
    }
    for (int k = 0; k < taps; ++k) b.h[k] = (float) (b.h[k] / sum);    // unity DC gain
    return b;
}
const HalfBand& hbSharp() { static const HalfBand b = makeHalfBand (kTapsSharp, 8.0); return b; }
const HalfBand& hbShort() { static const HalfBand b = makeHalfBand (kTapsShort, 6.0); return b; }

inline float hbPush (Program::OsStage& st, const HalfBand& hb, float v) noexcept
{
    const int K = hb.taps;
    st.pos = st.pos == 0 ? K - 1 : st.pos - 1;
    st.d[st.pos] = st.d[st.pos + K] = v;
    const float* w = st.d + st.pos;
    float y = 0.0f;
    for (int k = 0; k < K; ++k) y += hb.h[k] * w[k];
    return y;
}
inline void hbFeed (Program::OsStage& st, const HalfBand& hb, float v) noexcept
{
    const int K = hb.taps;
    st.pos = st.pos == 0 ? K - 1 : st.pos - 1;
    st.d[st.pos] = st.d[st.pos + K] = v;
}

// n base-rate samples -> n * factor; st: one stage per doubling (stage 0 = sharp, next to the base rate)
void upsample (const float* in, int n, float* out, int factor, Program::OsStage* st) noexcept
{
    float a[32 * kMaxBlock], b[32 * kMaxBlock];
    const float* src = in; int len = n; int stage = 0;
    for (int f = 2; f <= factor; f *= 2, ++stage)
    {
        float* dst = f == factor ? out : (stage % 2 ? a : b);
        const auto& hb = stage == 0 ? hbSharp() : hbShort();
        for (int i = 0; i < len; ++i)
        {
            dst[2 * i]     = hbPush (st[stage], hb, src[i] * 2.0f);
            dst[2 * i + 1] = hbPush (st[stage], hb, 0.0f);
        }
        src = dst; len *= 2;
    }
}

// n * factor samples -> n; the last stage (into the base rate) is the sharp one
void downsample (const float* in, int n, float* out, int factor, Program::OsStage* st) noexcept
{
    float a[32 * kMaxBlock], b[32 * kMaxBlock];
    const float* src = in; int len = n * factor; int stage = 0;
    for (int f = factor; f >= 2; f /= 2, ++stage)
    {
        float* dst = f == 2 ? out : (stage % 2 ? a : b);
        const auto& hb = f == 2 ? hbSharp() : hbShort();
        for (int i = 0; i < len / 2; ++i)
        {
            hbFeed (st[stage], hb, src[2 * i]);
            dst[i] = hbPush (st[stage], hb, src[2 * i + 1]);
        }
        src = dst; len /= 2;
    }
}
} // namespace

void Engine::dcBlockAt (Program::CN& c, int v, int i) noexcept
{
    const double R = 1.0 - 2.0 * kPiD * 3.0 / sr;
    float* const* o = c.outPtrFor (v);
    const size_t k0 = (size_t) v * c.dcPorts.size() * 4;
    for (size_t k = 0; k < c.dcPorts.size(); ++k)
        for (int ch = 0; ch < 2; ++ch)
        {
            double* st = c.dc.data() + k0 + k * 4 + (size_t) ch * 2;
            float* d = o[(size_t) c.dcPorts[k] * 2 + (size_t) ch];
            const double x = d[i];
            const double y = x - st[0] + R * st[1];
            st[0] = x; st[1] = std::abs (y) < 1.0e-30 ? 0.0 : y;
            d[i] = (float) y;
        }
}

void Engine::runUnit (Program& prog, int u, int v, int n, bool timed) noexcept
{
    auto& U = prog.units[(size_t) u];
    const auto t0 = timed ? Clock::now() : Clock::time_point();
    if (U.region) runRegion (prog, u, v, n);
    else
    {
        const VoiceInfo& base = U.dom == Domain::Voice ? voices[v] : lastVoice;
        runLoop (prog, u, v, n, true, 0.0f, 1.0f, base, (float) sr);
    }
    if (timed && U.lead >= 0)
        prog.nodes[(size_t) U.lead].node->nsAccum.fetch_add ((int64_t) std::chrono::duration_cast<std::chrono::nanoseconds> (Clock::now() - t0).count(),
                                                             std::memory_order_relaxed);
}

// a feedback loop, one sample at a time: every module of the loop processes sample i before any of them
// processes sample i + 1, so the feedback cable is exactly one sample late
void Engine::runLoop (Program& prog, int u, int v, int n, bool standalone, float span0, float spanLen, const VoiceInfo& base, float rate) noexcept
{
    auto& U = prog.units[(size_t) u];
    const int vv = U.dom == Domain::Voice ? v : 0;
    if (standalone)
        for (int cn : U.members) { fillInputs (prog, prog.nodes[(size_t) cn], v, n); prog.nodes[(size_t) cn].node->beginSubSpans(); }
    VoiceInfo vi = base;
    Ctx ctx; ctx.sr = rate; ctx.voice = v; ctx.gi = &gi; ctx.vi = &vi; ctx.perVoice = U.dom == Domain::Voice; ctx.n = 1;
    const float invN = 1.0f / (float) n;
    for (int i = 0; i < n; ++i)
    {
        vi.pitchStart = base.pitchStart + (base.pitchEnd - base.pitchStart) * (float) i * invN;
        vi.pitchEnd   = base.pitchStart + (base.pitchEnd - base.pitchStart) * (float) (i + 1) * invN;
        vi.retrig = base.retrig && i == 0;
        for (int cn : U.members)
        {
            auto& c = prog.nodes[(size_t) cn];
            for (int p = 0; p < c.nIn; ++p)
            {
                const auto& in = c.ins[(size_t) p];
                if (! in.special) continue;
                const float amt = c.node->inAmount (p);
                for (int ch = 0; ch < 2; ++ch)
                {
                    float acc = 0.0f; bool any = false;
                    for (const auto& s : in.srcs)
                    {
                        if (s.kind == 1) { acc += prog.outBuf (s.cn, vv, s.port, ch)[i]; any = true; }
                        else if (s.kind == 2)
                        {
                            acc += i > 0 ? prog.outBuf (s.cn, vv, s.port, ch)[i - 1]
                                         : c.loopZ[((size_t) vv * (size_t) c.nZ + (size_t) s.z) * 2 + (size_t) ch];
                            any = true;
                        }
                    }
                    if (any) c.inBufs[((size_t) vv * (size_t) c.nIn + (size_t) p) * 2 + (size_t) ch][i] += acc * amt;
                }
            }
            c.node->setSubSpan (span0 + spanLen * (float) i * invN, span0 + spanLen * (float) (i + 1) * invN);
            const float* const* ip = c.inPtrFor (vv);
            float* const* op = c.outPtrFor (vv);
            const float** ti = c.tmpIn.data() + (size_t) vv * (size_t) std::max (1, c.nIn) * 2;
            float** to = c.tmpOut.data() + (size_t) vv * (size_t) std::max (1, c.nOut) * 2;
            for (int k = 0; k < c.nIn * 2; ++k) ti[k] = ip[k] + i;
            for (int k = 0; k < c.nOut * 2; ++k) to[k] = op[k] + i;
            ctx.numericalFaults = &stats.numericalFaults;
            ctx.numericalOrigin = c.patchId;
            c.node->run (ctx, ti, to);
            if (standalone && ! c.dcPorts.empty()) dcBlockAt (c, vv, i);
        }
    }
    for (int cn : U.members)
    {
        auto& c = prog.nodes[(size_t) cn];
        for (const auto& in : c.ins)
            for (const auto& s : in.srcs)
                if (s.kind == 2)
                    for (int ch = 0; ch < 2; ++ch)
                        c.loopZ[((size_t) vv * (size_t) c.nZ + (size_t) s.z) * 2 + (size_t) ch] = prog.outBuf (s.cn, vv, s.port, ch)[n - 1];
        if (standalone) c.node->endSubSpans();
    }
}

// an oversampled Macro: inputs are upsampled, the modules inside run factor times per block on
// consecutive slices of the high-rate signal, and the outputs leaving the Macro are filtered back down
void Engine::runRegion (Program& prog, int u, int v, int n) noexcept
{
    auto& U = prog.units[(size_t) u];
    const int vv = U.dom == Domain::Voice ? v : 0;
    const int F = U.factor;
    const size_t chunk = (size_t) F * kMaxBlock;
    if (vv >= U.nVoices)
    {
        for (auto& io : U.outs) for (int ch = 0; ch < 2; ++ch) std::fill_n (prog.outBuf (io.cn, vv, io.port, ch), n, 0.0f);
        return;
    }
    // 1. inputs from outside (+ knob values) at the base rate, upsampled
    for (int cn : U.members) { fillInputs (prog, prog.nodes[(size_t) cn], v, n); prog.nodes[(size_t) cn].node->beginSubSpans(); }
    for (size_t k = 0; k < U.ins.size(); ++k)
    {
        const auto& io = U.ins[k];
        auto& c = prog.nodes[(size_t) io.cn];
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* src = c.inBufs[((size_t) vv * (size_t) c.nIn + (size_t) io.port) * 2 + (size_t) ch];
            float* dst = U.upIn.data() + (((size_t) vv * U.ins.size() + k) * 2 + (size_t) ch) * chunk;
            if (io.filtered) upsample (src, n, dst, F, U.fUp.data() + (((size_t) vv * U.ins.size() + k) * 2 + (size_t) ch) * (size_t) U.stages);
            else for (int i = 0; i < n; ++i) for (int r = 0; r < F; ++r) dst[i * F + r] = src[i];    // knob values: hold
        }
    }
    // 2. run the modules on each slice
    const VoiceInfo& base = U.dom == Domain::Voice ? voices[v] : lastVoice;
    VoiceInfo vi = base;
    const float rate = (float) sr * (float) F;
    Ctx ctx; ctx.sr = rate; ctx.voice = v; ctx.gi = &gi; ctx.vi = &vi; ctx.perVoice = U.dom == Domain::Voice; ctx.n = n;
    auto addRegionSources = [&] (Program::CN& c)
    {
        for (int p = 0; p < c.nIn; ++p)
        {
            const auto& in = c.ins[(size_t) p];
            if (! in.special) continue;
            const float amt = c.node->inAmount (p);
            for (int ch = 0; ch < 2; ++ch)
            {
                float* d = c.inBufs[((size_t) vv * (size_t) c.nIn + (size_t) p) * 2 + (size_t) ch];
                for (const auto& s : in.srcs)
                    if (s.kind == 3) { const float* x = prog.outBuf (s.cn, vv, s.port, ch); for (int i = 0; i < n; ++i) d[i] += x[i] * amt; }
            }
        }
    };
    for (int k = 0; k < F; ++k)
    {
        const float t0 = (float) k / (float) F, t1 = (float) (k + 1) / (float) F;
        vi.pitchStart = base.pitchStart + (base.pitchEnd - base.pitchStart) * t0;
        vi.pitchEnd   = base.pitchStart + (base.pitchEnd - base.pitchStart) * t1;
        vi.retrig = base.retrig && k == 0;
        for (size_t q = 0; q < U.ins.size(); ++q)
        {
            const auto& io = U.ins[q];
            auto& c = prog.nodes[(size_t) io.cn];
            for (int ch = 0; ch < 2; ++ch)
                std::copy_n (U.upIn.data() + (((size_t) vv * U.ins.size() + q) * 2 + (size_t) ch) * chunk + (size_t) k * (size_t) n, n,
                             c.inBufs[((size_t) vv * (size_t) c.nIn + (size_t) io.port) * 2 + (size_t) ch]);
        }
        for (int item : U.seq)
        {
            if (item >= 0)
            {
                auto& c = prog.nodes[(size_t) item];
                addRegionSources (c);
                c.node->setSubSpan (t0, t1);
                ctx.numericalFaults = &stats.numericalFaults;
                ctx.numericalOrigin = c.patchId;
                c.node->run (ctx, c.inPtrFor (vv), c.outPtrFor (vv));
            }
            else
            {
                const int lu = -1 - item;
                for (int cn : prog.units[(size_t) lu].members) addRegionSources (prog.nodes[(size_t) cn]);
                runLoop (prog, lu, v, n, false, t0, t1 - t0, vi, rate);
            }
        }
        for (size_t q = 0; q < U.outs.size(); ++q)
        {
            const auto& io = U.outs[q];
            for (int ch = 0; ch < 2; ++ch)
                std::copy_n (prog.outBuf (io.cn, vv, io.port, ch), n,
                             U.upOut.data() + (((size_t) vv * U.outs.size() + q) * 2 + (size_t) ch) * chunk + (size_t) k * (size_t) n);
        }
    }
    // 3. back to the base rate
    for (size_t q = 0; q < U.outs.size(); ++q)
    {
        const auto& io = U.outs[q];
        for (int ch = 0; ch < 2; ++ch)
            downsample (U.upOut.data() + (((size_t) vv * U.outs.size() + q) * 2 + (size_t) ch) * chunk, n, prog.outBuf (io.cn, vv, io.port, ch), F,
                        U.fDown.data() + (((size_t) vv * U.outs.size() + q) * 2 + (size_t) ch) * (size_t) U.stages);
    }
    for (int cn : U.members)
    {
        auto& c = prog.nodes[(size_t) cn];
        c.node->endSubSpans();
        if (! c.dcPorts.empty()) dcBlock (c, vv, n);
    }
}

void Engine::runVoice (Program& prog, int v, int n, bool timed) noexcept
{
    for (auto& lvl : prog.levels[1])
        for (int cn : lvl) runNode (prog, cn, v, n, timed);
    for (int cn : prog.breakers[1])
    {
        auto& c = prog.nodes[(size_t) cn];
        fillInputs (prog, c, v, n);
        Ctx ctx; ctx.n = n; ctx.sr = (float) sr; ctx.voice = v; ctx.vi = &voices[v]; ctx.gi = &gi;
        c.node->postProcess (ctx, c.inPtrFor (v));
    }
}

struct Engine::VoiceJob : WorkerPool::Job
{
    Engine* e; Program* p; int n; bool timed;
    void exec (int i) noexcept override { DenormalGuard dg; e->runVoice (*p, e->activeList[(size_t) i], n, timed); }
};

struct Engine::LevelJob : WorkerPool::Job
{
    Engine* e; Program* p; const std::vector<int>* lvl; int n, v; bool timed;
    void exec (int i) noexcept override { DenormalGuard dg; e->runNode (*p, (*lvl)[(size_t) i], v, n, timed); }
};

void Engine::runLevels (Program& prog, Domain d, int n, bool timed) noexcept
{
    const int v = (d == Domain::Voice && ! activeList.empty()) ? activeList[0] : 0;
    const bool mt = setMT.load (std::memory_order_acquire) && pool.numWorkers() > 0;
    for (auto& lvl : prog.levels[(int) d])
    {
        bool parallel = false;
        if (mt && lvl.size() >= 2)
        {
            float est = 0; for (int cn : lvl) est += prog.nodes[(size_t) cn].node->avgNs.load (std::memory_order_relaxed);
            parallel = est > 12000.0f;   // > 12 us of work in this level
        }
        if (parallel)
        {
            LevelJob j; j.e = this; j.p = &prog; j.lvl = &lvl; j.n = n; j.v = v; j.timed = timed;
            pool.run (j, (int) lvl.size());
            stats.parallelMode.store (2, std::memory_order_relaxed);
        }
        else for (int cn : lvl) runNode (prog, cn, v, n, timed);
    }
}

// v41: a voice that is restarted while it still sounds (voice stealing, mono retrigger, a new note on a releasing voice)
// jumps from its old waveform to the new note. The jump is measured at the restart and added back as an offset that
// fades out in ~3 ms, so the voice output stays continuous - no click, the new note's attack is untouched.
void Engine::declickVoices (Program& prog, int n) noexcept
{
    const size_t nt = prog.declickTaps.size();
    if (nt == 0 || n <= 0) return;
    // correction A * g^i: the new note starts where the old waveform was heading, the difference fades out in ~4 ms
    const double gd = std::exp (-1.0 / (0.004 * sr));
    const float g = (float) gd, lng = (float) std::log (gd);
    for (int av : activeList)
    {
        auto& vi = voices[av];
        const bool start = vi.declick;
        vi.declick = false;
        const bool fresh = prog.declickAge[(size_t) av] != vi.age && ! start;   // a new note on a silent voice
        prog.declickAge[(size_t) av] = vi.age;
        for (size_t t = 0; t < nt; ++t)
            for (int ch = 0; ch < 2; ++ch)
            {
                const size_t k = (t * (size_t) kMaxVoices + (size_t) av) * 2 + (size_t) ch;
                float* b = prog.outBuf (prog.declickTaps[t].cn, av, prog.declickTaps[t].port, ch);
                float& A = prog.declickOfs[k];
                float& S = prog.declickSlope[k];
                if (fresh) A = S = 0.0f;
                // the restart can land on the first or the second sample (a re-triggered gate is 0 for one sample):
                // each of the first two samples is pulled onto the linear continuation of the waveform before it
                float add0 = 0.0f, add1 = 0.0f;
                const bool fix = start && n > 2;
                if (std::abs (A) > 1.0e-7f || fix)
                {
                    float a = A;
                    for (int i = 0; i < n; ++i)
                    {
                        if (fix && i < 2)
                        {
                            const float p1 = i == 0 ? prog.declickLast[k] : b[0];
                            const float p2 = i == 0 ? prog.declickLast2[k] : prog.declickLast[k];
                            const float e = (2.0f * p1 - p2) - (b[i] + a);
                            a += e;
                            (i == 0 ? add0 : add1) = e;
                        }
                        b[i] += a;
                        a *= g;
                    }
                    A = std::abs (a) < 1.0e-7f ? 0.0f : a;
                }
                (void) add0; (void) add1; (void) lng; S = 0.0f;
                prog.declickLast2[k] = b[n - 2 >= 0 ? n - 2 : 0];
                prog.declickLast[k] = b[n - 1];
            }
    }
}

void Engine::releaseFadeVoices (Program& prog, int n) noexcept
{
    if (prog.gateAware || n <= 0) return;
    const float step = (float) n / (0.03f * (float) sr);
    for (int av : activeList)
    {
        auto& v = voices[av];
        if (v.gate || v.sustained) { v.relFade = 1.0f; continue; }
        const float g0 = v.relFade, g1 = std::max (0.0f, g0 - step);
        v.relFade = g1;
        if (g0 >= 1.0f && g1 >= 1.0f) continue;
        for (const auto& t : prog.declickTaps)
            for (int ch = 0; ch < 2; ++ch)
            {
                float* b = prog.outBuf (t.cn, av, t.port, ch);
                for (int i = 0; i < n; ++i) b[i] *= g0 + (g1 - g0) * (float) (i + 1) / (float) n;
            }
    }
}

void Engine::releaseSilentVoices (Program& prog, int n) noexcept
{
    for (int av : activeList)
    {
        auto& v = voices[av];
        if (v.gate) { v.silentSamples = 0; continue; }
        float peak = 0.0f;
        for (const auto& t : prog.voiceTaps)
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* b = prog.outBuf (t.cn, av, t.port, ch);
                for (int i = 0; i < n; ++i) peak = std::max (peak, std::abs (b[i]));
            }
        if (peak < 1.0e-4f) v.silentSamples += n; else v.silentSamples = 0;
        if (v.silentSamples > (int) (sr * 0.03) || prog.voiceTaps.empty()) v.active = false;
    }
}

void Engine::processBlock (Program& prog, int offset, int n, float* const* out, int numOut)
{
    gi.blockSize = n;
    gi.displayFrameCounter = displayFrameCounter.load (std::memory_order_relaxed);
    gi.mpe = setMPE.load(); gi.mpeBendRange = setMPERange.load();
    // voice pitch ramps
    // pitch wheel + mod wheel vibrato (the classic keybed behaviour, applied to every voice's pitch)
    {
        const float depth = setVib.load() * gi.modWheel;
        vibPhase += (double) setVibRate.load() * (double) n / sr;
        vibPhase -= std::floor (vibPhase);
        curVib = depth > 0.0f ? depth * (float) std::sin (2.0 * kPiD * vibPhase) : 0.0f;
    }
    const float bend = gi.pitchBend * setBend.load() + curVib;
    const float glideMs = setGlide.load();
    activeList.clear();
    const VoiceInfo* newest = nullptr;
    // voices outside the current polyphony (patch switched poly -> mono, or the voice count was lowered while
    // notes were held) can never receive their note-off any more: release them so they cannot hang
    const int voiceLimit = (VoiceMode) setMode.load() == VoiceMode::Poly ? setVoices.load() : 1;
    if (prog.audioVoices)
    {
        const int count = prog.levels[1].empty() ? 0 : std::min (voiceLimit, guardLimit);
        for (auto& v : voices)
        {
            if (v.index >= count) { v.active = v.gate = false; continue; }
            if (! v.active || ! v.gate)
            {
                const int idx = v.index; v = VoiceInfo{}; v.index = idx;
                v.active = v.gate = true; v.velocity = 1.0f; v.age = ++voiceCounter;
                v.randomPerNote = Rng ((uint32_t) (v.age * 2654435761u)).nextBi();
                v.stackIndex = idx; v.stackCount = count;
                for (auto& c : prog.nodes) if (c.dom == Domain::Voice || idx == 0) c.node->noteOnAll (idx, v);
            }
            v.stackCount = count;
        }
    }
    for (auto& v : voices)
    {
        if (! v.active) continue;
        if (v.index >= voiceLimit && v.gate) { v.gate = false; v.released = true; v.sustained = false; }
        const float key = keyPitch (v.note, v.channel);
        float target = key;
        if (v.glidePos < 1.0f)
        {
            const float dur = v.glideDurMs > 0.0f ? v.glideDurMs : glideMs;
            v.glidePos = dur > 0.05f ? std::min (1.0f, v.glidePos + (float) n / (dur * 0.001f * (float) sr)) : 1.0f;
            target = v.glideFrom + (key - v.glideFrom) * v.glidePos;
        }
        v.glideNow = target;
        v.pitchStart = v.pitchEnd;
        v.pitchEnd = target + bend + v.noteBend;
        activeList.push_back (v.index);
        if (newest == nullptr || v.age > newest->age) newest = &v;
    }
    if (newest != nullptr) { lastVoice = *newest; lastGlideNow = newest->glideNow; }
    else { lastVoice.pitchStart = lastVoice.pitchEnd; lastVoice.gate = false; lastVoice.retrig = false; }
    gi.numActiveVoices = (int) activeList.size();

    const float coeff = 1.0f - std::exp (-(float) n / ((float) sr * 0.02f));
    for (auto& c : prog.nodes) c.node->blockStart (coeff, gi);

    const int64_t blk = stats.blocks.fetch_add (1, std::memory_order_relaxed);
    const bool timed = profiling.load (std::memory_order_relaxed) && (blk % 8) == 0;
    stats.parallelMode.store (0, std::memory_order_relaxed);

    // --- pre-voice (global) phase
    auto t0 = Clock::now();
    runLevels (prog, Domain::Pre, n, timed);
    auto t1 = Clock::now();

    // --- voice phase
    if (! prog.levels[1].empty() && ! activeList.empty())
    {
        const bool mt = setMT.load (std::memory_order_acquire) && pool.numWorkers() > 0;
        float voiceCost = 0;
        for (auto& lvl : prog.levels[1]) for (int cn : lvl) voiceCost += prog.nodes[(size_t) cn].node->avgNs.load (std::memory_order_relaxed);
        if (mt && activeList.size() >= 2 && voiceCost > 8000.0f)
        {
            VoiceJob j; j.e = this; j.p = &prog; j.n = n; j.timed = timed;
            pool.run (j, (int) activeList.size());
            stats.parallelMode.store (1, std::memory_order_relaxed);
        }
        else if (activeList.size() == 1)
        {
            runLevels (prog, Domain::Voice, n, timed);
            for (int cn : prog.breakers[1])
            {
                auto& c = prog.nodes[(size_t) cn];
                const int v = activeList[0];
                fillInputs (prog, c, v, n);
                Ctx ctx; ctx.n = n; ctx.sr = (float) sr; ctx.voice = v; ctx.vi = &voices[v]; ctx.gi = &gi;
                c.node->postProcess (ctx, c.inPtrFor (v));
            }
        }
        else for (int v : activeList) runVoice (prog, v, n, timed);
    }
    auto t2 = Clock::now();

    declickVoices (prog, n);
    releaseFadeVoices (prog, n);

    // --- post-voice (global) phase
    runLevels (prog, Domain::Post, n, timed);
    for (int cn : prog.breakers[2])
    {
        auto& c = prog.nodes[(size_t) cn];
        fillInputs (prog, c, 0, n);
        Ctx ctx; ctx.n = n; ctx.sr = (float) sr; ctx.voice = 0; ctx.vi = &lastVoice; ctx.gi = &gi;
        c.node->postProcess (ctx, c.inPtrFor (0));
    }
    auto t3 = Clock::now();

    // --- output
    for (int ch = 0; ch < 2; ++ch) std::fill (outAccum[ch], outAccum[ch] + n, 0.0f);
    for (int cn : prog.audioOuts)
    {
        auto& c = prog.nodes[(size_t) cn];
        const float g0 = dbToGain (c.node->smoothStart (0)), g1 = dbToGain (c.node->smoothEnd (0));
        const float inc = (g1 - g0) / (float) n;
        const float* const* ip = c.inPtrFor (0);
        for (int ch = 0; ch < 2; ++ch)
        {
            float g = g0;
            for (int i = 0; i < n; ++i, g += inc) outAccum[ch][i] += ip[ch][i] * g;
        }
    }
    for (auto& channel : outAccum)
        if (NumericalFaults::scrub (channel, n, 8.0f)) stats.numericalFaults.report (NumericalFaults::graphOutput);
    outputRing.write (outAccum[0], n);
    for (int ch = 0; ch < numOut; ++ch)
    {
        const float* src = outAccum[std::min (ch, 1)];
        float* dst = out[ch] + offset;
        std::copy_n (src, n, dst);
    }

    for (auto& v : voices) v.retrig = false;
    releaseSilentVoices (prog, n);

    // --- probe (debugger) and hover tap (cable scope)
    {
        const int pv = newest != nullptr ? newest->index : 0;
        auto tapOne = [&] (int pid, int port, int& cachedCn, int& cachedId, Program*& cachedProg, FloatRing* l, FloatRing* r, std::atomic<float>& value)
        {
            if (pid != cachedId || &prog != cachedProg)
            {
                cachedId = pid; cachedProg = &prog;
                auto it = prog.idToCn.find (pid);
                cachedCn = it != prog.idToCn.end() ? it->second : -1;
            }
            if (cachedCn < 0) return;
            auto& c = prog.nodes[(size_t) cachedCn];
            const int vv = c.dom == Domain::Voice ? pv : 0;
            const float* a = nullptr; const float* b = nullptr;
            if (port >= 0 && port < c.nOut) { a = c.outPtrFor (vv)[port * 2]; b = c.outPtrFor (vv)[port * 2 + 1]; }
            else if (port < 0 && (-1 - port) < c.nIn) { a = c.inPtrFor (vv)[(-1 - port) * 2]; b = c.inPtrFor (vv)[(-1 - port) * 2 + 1]; }
            if (a == nullptr) return;
            l->write (a, n); if (r) r->write (b, n);
            value.store (a[n - 1], std::memory_order_relaxed);
        };
        tapOne (probeNode.load (std::memory_order_relaxed), probePort.load(), cachedProbeCn, cachedProbeId, cachedProbeProg, &probeRingL, &probeRingR, probeValue);
        const int hid = hoverNode.load (std::memory_order_relaxed);
        if (hid >= 0) tapOne (hid, hoverPort.load(), cachedHoverCn, cachedHoverId, cachedHoverProg, &hoverRing, nullptr, hoverValue);
    }
    blockStamp.fetch_add (1, std::memory_order_relaxed);

    // --- cable activity meters (every 4th block)
    if ((blk & 3) == 0)
        for (auto& c : prog.nodes)
        {
            const int np = std::min (c.nOut, 8);
            for (int p = 0; p < np; ++p)
            {
                float pk = 0.0f;
                if (c.dom == Domain::Voice)
                    for (int av : activeList) { const float* b = c.outPtrFor (av)[p * 2]; for (int i = 0; i < n; i += 4) pk = std::max (pk, std::abs (b[i])); }
                else { const float* b = c.outPtrFor (0)[p * 2]; for (int i = 0; i < n; i += 4) pk = std::max (pk, std::abs (b[i])); }
                const float old = c.node->outLevel[p].load (std::memory_order_relaxed);
                c.node->outLevel[p].store (std::max (pk, old * 0.8f), std::memory_order_relaxed);
                if (p == 0) { const float* b = c.outPtrFor (c.dom == Domain::Voice && newest ? newest->index : 0)[0]; c.node->lastOut.store (b[n - 1], std::memory_order_relaxed); }
            }
        }

    if (timed)
    {
        for (auto& c : prog.nodes)
        {
            const float ns = (float) c.node->nsAccum.exchange (0, std::memory_order_relaxed);
            const float a = c.node->avgNs.load (std::memory_order_relaxed);
            c.node->avgNs.store (a * 0.7f + ns * 0.3f, std::memory_order_relaxed);
        }
        auto us = [] (Clock::time_point a, Clock::time_point b) { return (float) std::chrono::duration<double, std::micro> (b - a).count(); };
        stats.preUs.store (stats.preUs.load() * 0.8f + us (t0, t1) * 0.2f);
        stats.voiceUs.store (stats.voiceUs.load() * 0.8f + us (t1, t2) * 0.2f);
        stats.postUs.store (stats.postUs.load() * 0.8f + us (t2, t3) * 0.2f);
    }
}

void Engine::process (float* const* out, int numOut, const float* const* in, int numIn,
                      const float* const* side, int numSide, int n, const MidiEv* ev, int numEv)
{
    DenormalGuard dg;
    inBlock.store (true, std::memory_order_seq_cst);
    struct BlockFlag { std::atomic<bool>& f; ~BlockFlag() { f.store (false, std::memory_order_release); } } blockFlag { inBlock };
    const auto tStart = Clock::now();
    numHostOut = 0;
    Program* prog = program.acquire();
    for (int ch = 0; ch < numOut; ++ch) std::fill (out[ch], out[ch] + n, 0.0f);
    if (prog == nullptr || n <= 0) { haveOutput = false; swapRemaining = 0; stats.heldVoices.store (0, std::memory_order_relaxed); return; }

    if (wasAudioVoices != prog->audioVoices)
    {
        for (auto& v : voices) { const int idx = v.index; v = VoiceInfo{}; v.index = idx; }
        noteStack.clear(); sustain = false; havePlayed = false; wasAudioVoices = prog->audioVoices;
    }
    gi.sampleRate = sr;
    const double tempo = bpm.load (std::memory_order_relaxed);
    gi.bpm = std::isfinite (tempo) && tempo >= 1.0 && tempo <= 1000.0 ? tempo : 120.0;
    gi.playing = playing.load (std::memory_order_relaxed);
    double blockPpq = ppq.load (std::memory_order_relaxed);
    if (!std::isfinite (blockPpq)) blockPpq = 0.0;
    for (int i = 0; i < kNumMacros; ++i) gi.macros[i] = macros[i].load (std::memory_order_relaxed);
    gi.tables = prog->tablePtrs;
    gi.specIn = specIn; gi.specOut = specOut; gi.specNumIn = specNumIn; gi.specNumOut = specNumOut;
    gi.specBins = specBins; gi.specBinHz = specBinHz; gi.specFrame = specFrame;

    static const float zeros[kMaxBlock] {};
    const int bs = std::clamp (setBlock.load(), 8, kMaxBlock);

    if (paused.load (std::memory_order_relaxed))
    {
        haveOutput = false; swapRemaining = 0;
        // debugger single-step: run one internal block per request (output muted)
        if (stepRequests.load() > 0)
        {
            stepRequests.fetch_sub (1);
            gi.audioIn[0] = gi.audioIn[1] = gi.sideIn[0] = gi.sideIn[1] = zeros;
            gi.hostEv = nullptr; gi.numHostEv = 0; gi.genEv = nullptr; gi.numGenEv = 0; gi.midiOut = &midiBus;
            float scratchL[kMaxBlock], scratchR[kMaxBlock];
            float* so[2] { scratchL, scratchR };
            for (int e = 0; e < numEv; ++e) handleMidi (ev[e], *prog);
            processBlock (*prog, 0, bs, so, 2);
        }
        return;
    }

    // host macros mapped onto module parameters (only when the macro moved, so the knobs stay editable)
    for (auto& m : prog->macroMaps)
    {
        const float v = gi.macros[m.macro];
        if (v == m.last) continue;
        m.last = v;
        const auto& ps = m.node->spec.params[(size_t) m.param];
        m.node->setParam (m.param, ps.fromNorm (m.lo + (m.hi - m.lo) * v));
    }

    int e = 0;
    gi.midiOut = &midiBus;
    gi.hostOut = &hostBus;
    // Sample-accurate events: internal blocks are cut exactly at every MIDI event, so notes start / stop on
    // their sample. Module-generated MIDI (sequencers, arps) is queued with its exact sample time and played
    // one internal block later: a constant latency instead of jitter.
    const int64_t hostStart = gi.sampleCounter;
    int off = 0;
    while (off < n)
    {
        // generated MIDI from the previous sub-block -> timed queue
        const int got = std::min (midiBus.count.exchange (0, std::memory_order_acq_rel), MidiBus::N);
        for (int k = 0; k < got; ++k)
        {
            TimedEv t; t.e = midiBus.ev[k];
            t.t = lastSubStart + (int64_t) std::max (0, t.e.pos - lastSubOffset) + (int64_t) bs;
            if (numQueued < kQueue)
            {
                int j = numQueued++;
                while (j > 0 && queued[j - 1].t > t.t) { queued[j] = queued[j - 1]; --j; }   // stable insertion by time
                queued[j] = t;
            }
        }
        const int64_t now = hostStart + off;
        // host events due now
        const int eStart = e;
        while (e < numEv && ev[e].pos <= off) handleMidi (ev[e++], *prog);
        // generated events due now
        numGenPending = 0;
        int done = 0;
        while (done < numQueued && queued[done].t <= now && numGenPending < MidiBus::N)
        {
            MidiEv g = queued[done++].e;
            g.pos = off;
            genPending[numGenPending++] = g;
            if (g.flags & 2) handleMidi (g, *prog, false);
        }
        if (done > 0) { for (int k = done; k < numQueued; ++k) queued[k - done] = queued[k]; numQueued -= done; }
        gi.genEv = genPending; gi.numGenEv = numGenPending;
        gi.hostEv = ev + eStart; gi.numHostEv = e - eStart; gi.blockOffset = off;
        // this sub-block ends at the next event (or after one internal block)
        int len = std::min (bs, n - off);
        if (e < numEv) len = std::min (len, std::max (1, ev[e].pos - off));
        if (numQueued > 0 && queued[0].t > now) len = (int) std::min<int64_t> (len, std::max<int64_t> (1, queued[0].t - now));
        float safeIn[2][kMaxBlock], safeSide[2][kMaxBlock];
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto copyInput = [&](const float* const* channels, int count, float* scratch, int origin) -> const float*
            {
                if (!channels || count <= 0 || !channels[std::min (ch, count - 1)]) return zeros;
                const auto* src = channels[std::min (ch, count - 1)] + off;
                std::copy_n (src, len, scratch);
                if (NumericalFaults::scrub (scratch, len, 8.0f)) stats.numericalFaults.report (origin);
                return scratch;
            };
            gi.audioIn[ch] = copyInput (in, numIn, safeIn[ch], NumericalFaults::mainInput);
            gi.sideIn[ch] = copyInput (side, numSide, safeSide[ch], NumericalFaults::sidechain);
        }
        gi.ppq = blockPpq + (double) off / sr * gi.bpm / 60.0;
        lastSubStart = now; lastSubOffset = off;
        processBlock (*prog, off, len, out, numOut);
        gi.sampleCounter += len;
        off += len;
    }
    while (e < numEv) handleMidi (ev[e++], *prog);

    // MIDI for the host (MIDI Out modules)
    numHostOut = std::min (hostBus.count.exchange (0, std::memory_order_acq_rel), MidiBus::N);
    for (int k = 0; k < numHostOut; ++k) { hostOutEv[k] = hostBus.ev[k]; hostOutEv[k].pos = std::clamp (hostOutEv[k].pos, 0, std::max (0, n - 1)); }
    // At most MidiBus::N entries. Preserve order at equal times without the
    // temporary heap allocation made by std::stable_sort.
    for (int i = 1; i < numHostOut; ++i)
    {
        const auto event = hostOutEv[i];
        int j = i;
        while (j > 0 && hostOutEv[j - 1].pos > event.pos)
        {
            hostOutEv[j] = hostOutEv[j - 1];
            --j;
        }
        hostOutEv[j] = event;
    }

    // Output continuity on graph publication, without running two graphs or allocating.
    // This is a short de-click correction, not a phase-aligned dual-engine crossfade.
    const int fadeSamples = std::max (2, (int) (sr * 0.005));
    const int channels = std::min (2, numOut);
    if (heardGeneration != prog->generation)
    {
        swapRemaining = haveOutput ? fadeSamples : 0;
        for (int ch = 0; ch < channels; ++ch)
            swapCorrection[ch] = previousOutput[ch] - out[ch][0];
        heardGeneration = prog->generation;
    }
    for (int i = 0; i < n && swapRemaining > 0; ++i, --swapRemaining)
    {
        const float w = (float) (swapRemaining - 1) / (float) (fadeSamples - 1);
        for (int ch = 0; ch < channels; ++ch)
            out[ch][i] = std::clamp (out[ch][i] + swapCorrection[ch] * w, -8.0f, 8.0f);
    }
    for (int ch = 0; ch < channels; ++ch) previousOutput[ch] = out[ch][n - 1];
    haveOutput = channels > 0;

    // load + CPU guard
    const double el = std::chrono::duration<double> (Clock::now() - tStart).count();
    const float load = (float) (el / ((double) n / sr));
    const float avg = stats.cpuLoad.load() * 0.9f + load * 0.1f;
    stats.cpuLoad.store (avg);
    // Smooth short scheduling jitter in the live CPU gauge and let the peak
    // indicator recover over roughly two seconds at a 10 ms block cadence.
    // Ignore isolated sub-block scheduling jitter; retain genuine sustained DSP overruns.
    const float peak = stats.cpuPeak.load (std::memory_order_relaxed);
    const float peakCandidate = load > peak ? (load > peak * 1.12f ? load : peak * 0.9f + load * 0.1f) : peak * 0.995f;
    stats.cpuPeak.store (peakCandidate, std::memory_order_relaxed);
    stats.activeVoices.store ((int) activeList.size());
    int heldCount = 0;
    for (const auto& voice : voices)
        if (voice.active && voice.gate && ! voice.sustained) ++heldCount;
    stats.heldVoices.store (heldCount, std::memory_order_relaxed);
    if (setGuard.load())
    {
        if (avg > 0.85f && guardCooldown <= 0) { guardLimit = std::max (1, (int) activeList.size() - 1); guardCooldown = (int) (sr / n * 0.25); }
        else if (avg < 0.55f && guardLimit < kMaxVoices && --guardCooldown <= -(int) (sr / n)) { ++guardLimit; guardCooldown = 0; }
        else if (guardCooldown > 0) --guardCooldown;
    }
    else guardLimit = kMaxVoices;
    stats.voiceLimit.store (std::min (guardLimit, setVoices.load()));
}

void Engine::notifyDisplayRefresh (double timestampSec) noexcept
{
    if (timestampSec <= lastDisplayRefreshSec) return;
    lastDisplayRefreshSec = timestampSec;
    displayFrameCounter.fetch_add (1, std::memory_order_relaxed);
}

} // namespace sg

//==============================================================================
// v17: delay compensation, MIDI learn, tuning
namespace sg
{
int Engine::pathLatency() const
{
    std::vector<float> lat (latGraph.size(), 0.0f);
    for (size_t i = 0; i < latGraph.size(); ++i)
    {
        float up = 0.0f;
        for (size_t k = 0; k < latGraph[i].ups.size(); ++k)
            up = std::max (up, lat[(size_t) latGraph[i].ups[k]] + (k < latGraph[i].upExtra.size() ? latGraph[i].upExtra[k] : 0.0f));
        const float own = latGraph[i].node ? latGraph[i].node->latencySamples() : 0.0f;
        lat[i] = up + std::max (0.0f, own);
    }
    float out = 0.0f;
    for (int o : latOuts) out = std::max (out, lat[(size_t) o]);
    return (int) std::lround (out);
}

bool Engine::takeMidiLearn (int& node, int& param, int& cc, int& channel) noexcept
{
    const int r = learnResult.load();
    if (r < 0 || learnNode.load() < 0) return false;
    node = learnNode.load(); param = learnParam.load(); cc = r & 0x7f; channel = (r >> 8) & 0x0f;
    learnNode.store (-1); learnResult.store (-1);
    return true;
}

bool Engine::setTuning (const std::string& scl, const std::string& kbm, std::string& err)
{
    tuneScl = scl; tuneKbm = kbm; tuneSetOnce = true;
    Tuning t;
    const bool ok = t.set (scl, kbm, err);
    if (! ok) t.reset();
    for (int i = 0; i < 128; ++i) tunePitch[i].store (t.pitch (i), std::memory_order_relaxed);
    tuneOn.store (! t.isDefault());
    tuneDesc = t.name();
    return ok;
}

std::string Engine::tuningStatus() const
{
    if (useMts.load() && mtsConnected())
    {
        const std::string n = mts::scaleName (mtsClient);
        return "MTS-ESP" + (n.empty() ? std::string() : ": " + n);
    }
    return tuneOn.load() ? tuneDesc : std::string ("12-TET");
}

float Engine::keyPitch (int note, int channel) const noexcept
{
    if (mtsClient != nullptr && useMts.load (std::memory_order_relaxed) && mts::hasMaster (mtsClient))
        return mts::notePitch (mtsClient, note, channel);
    if (! tuneOn.load (std::memory_order_relaxed)) return (float) note;
    const float p = tunePitch[note & 127].load (std::memory_order_relaxed);
    return p <= Tuning::kUnmapped + 1.0f ? (float) note : p;
}

bool Engine::keyMuted (int note, int channel) const noexcept
{
    if (mtsClient != nullptr && useMts.load (std::memory_order_relaxed) && mts::hasMaster (mtsClient))
        return mts::shouldFilter (mtsClient, note, channel);
    return tuneOn.load (std::memory_order_relaxed) && tunePitch[note & 127].load (std::memory_order_relaxed) <= Tuning::kUnmapped + 1.0f;
}
} // namespace sg

//==============================================================================
// v18 Spectral Macro (patch side)
namespace sg
{
int Patch::spectralAncestor (int nodeId) const
{
    const auto* n = find (nodeId);
    int found = -1, g = n ? n->parent : -1, guard = 0;
    while (g >= 0 && guard++ < 64)
    {
        const auto* gp = find (g);
        if (gp == nullptr) break;
        if (isSpectralGroup (*gp)) found = g;
        g = gp->parent;
    }
    return found;
}

Patch Patch::spectralSubPatch (int gid) const
{
    Patch sub;
    sub.settings = settings;
    sub.settings.gridMode = GridMode::AudioFX; sub.settings.audioVoices = false; sub.settings.voices = 1; sub.settings.multiThreaded = false;
    sub.settings.mpe = false; sub.settings.cpuGuard = false; sub.settings.feedbackMode = 0;
    sub.name = name + " (spectral)"; sub.nextId = nextId;
    const auto ids = descendants (gid);
    std::vector<char> in ((size_t) nextId + 1, char{0});
    for (int id : ids) if (id >= 0 && id <= nextId) in[(size_t) id] = 1;
    for (int id : ids)
        if (const auto* n = find (id))
        {
            sub.nodes.push_back (*n);
            auto& sn = sub.nodes.back();
            if (sn.parent == gid) sn.parent = -1;                 // the Spectral Macro's own ports become loose (ignored)
            sn.global = true;                                      // bins are one stream, no voices inside
            sn.osRegion = -1; sn.osFactor = 1;
        }
    auto inside = [&] (int id) { return id >= 0 && id <= nextId && in[(size_t) id]; };
    for (auto& c : cables) if (inside (c.srcNode) && inside (c.dstNode)) sub.cables.push_back (c);
    for (auto& m : macroMaps) if (inside (m.node)) sub.macroMaps.push_back (m);
    for (auto& m : ccMaps) if (inside (m.node)) sub.ccMaps.push_back (m);
    return sub;
}

PatchNode* Patch::addSpectralMacro (float x, float y, int parentLevel)
{
    auto* g = add ("group", x, y);
    if (g == nullptr) return nullptr;
    const int id = g->id;
    g->parent = parentLevel; g->label = "Spectral";
    if (g->node && g->node->numParams() > 2) { g->node->setParam (1, 4.0f); g->node->setParam (2, 1.0f); }   // FFT 2048, 4x overlap
    auto* pi = add ("group_in", 120.0f, 240.0f);
    if (pi) { pi->parent = id; pi->label = "In"; }
    auto* po = add ("group_out", 900.0f, 240.0f);
    if (po) { po->parent = id; po->label = "Out"; }
    auto* bi = add ("fft_bins_in", 330.0f, 220.0f); const int biId = bi ? bi->id : -1;
    if (bi) bi->parent = id;
    auto* bo = add ("fft_bins_out", 640.0f, 220.0f); const int boId = bo ? bo->id : -1;
    if (bo) bo->parent = id;
    refreshGroup (id);
    if (biId >= 0 && boId >= 0) { connect (biId, 0, boId, 0); connect (biId, 1, boId, 1); }   // Re -> Re, Im -> Im: identity
    return find (id);
}
} // namespace sg

// v27 modules are compiled here (no new file for the Visual Studio project)
#include "SGModulesV27.cpp"
#include "SGModulesV33.cpp"     // v33: compiled here too (no project re-save needed)
#include "SGModulesV44.cpp"     // v44: Neural Net, XYZH (also no project re-save needed)
#include "SGModulesMatrix10.cpp"   // Matrix 10: ten-operator modulation matrix oscillator
#include "SGModulesGraph.cpp"   // DSP Lab graph regions (compiled here too)
