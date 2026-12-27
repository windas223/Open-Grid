// =============================================================================
//  Spectra Grid - patch model, graph compiler, multithreaded engine
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGTuning.h"
#include <deque>
#include <thread>
#include <unordered_map>

namespace sg
{
//------------------------------------------------------------------------------
// Patch model (edited on the message thread)
struct PatchNode
{
    int id = 0;
    std::string type;
    float x = 0, y = 0;
    bool  global = false;            // post-voice / mono domain
    std::string label;
    bool  expanded = false;          // UI: show every control on the node face
    float userW = 0.0f, userH = 0.0f;   // v64 UI: user module size on the grid (0 = default layout)
    std::vector<int> shownIns;       // UI: knob mod inputs shown on the grid even without a cable (Mod inputs menu)
    std::vector<int> lockedParams;   // v39: parameters locked against presets / Random (right-click > Lock in the editors)
    bool isLocked (int p) const { for (int i : lockedParams) if (i == p) return true; return false; }
    int   parent = -1;               // id of the Macro (group) containing this module, -1 = top level
    int   osRegion = -1, osFactor = 1;   // transient (compile): oversampled Macro this module runs in
    std::shared_ptr<Node> node;
    std::unordered_map<std::string, std::string> universalStates; // inactive engine snapshots, message thread only
};

struct Cable
{
    int srcNode = 0, srcPort = 0, dstNode = 0, dstPort = 0;
    bool operator== (const Cable& o) const { return srcNode == o.srcNode && srcPort == o.srcPort && dstNode == o.dstNode && dstPort == o.dstPort; }
};

inline constexpr float kMaxGlideMs = 35.0f;
inline float boundedGlideMs (float ms) noexcept
{
    return ms > 0.0f ? (ms < kMaxGlideMs ? ms : kMaxGlideMs) : 0.0f;
}

enum class VoiceMode : int { Poly = 0, Mono = 1, Legato = 2 };
enum class GridMode : int { Instrument = 0, AudioFX = 1, NoteFX = 2 };

// a host macro driving a module parameter over a range (any number of targets per macro)
struct MacroMap
{
    int macro = 0, node = -1, param = 0;
    float lo = 0.0f, hi = 1.0f;       // normalised parameter range
};

// v17: MIDI learn - a controller moving a module parameter directly (any number of maps per CC)
struct CcMap
{
    int cc = 1, channel = -1;          // channel -1 = any
    int node = -1, param = 0;
    float lo = 0.0f, hi = 1.0f;        // normalised parameter range
};

struct PatchSettings
{
    int   voices     = 8;
    bool audioVoices = false; // opt-in continuous audio voice bank
    VoiceMode mode   = VoiceMode::Poly;
    float glideMs    = 0.0f;
    int   glideMode  = 0;       // v63: 0 = Always, 1 = Legato (only while another key is held)
    int   glideType  = 0;       // v63: 0 = constant time, 1 = constant rate (Glide = time per octave)
    float bendRange  = 2.0f;
    float wheelVibrato = 0.3f;  // mod wheel -> built-in vibrato depth at full wheel (semitones, 0 = off); bypassed while Note In "Mod" is patched
    float wheelVibRate = 5.5f;  // Hz
    int   blockSize  = 32;      // internal processing block (feedback latency)
    int   threads    = -1;      // -1 = auto
    bool  cpuGuard   = true;
    bool  multiThreaded = true;
    bool  mpe        = false;   // MPE: member channels 2-16 carry per-note bend / pressure / slide
    float mpeBendRange = 48.0f; // per-note pitch bend range (semitones)
    GridMode gridMode = GridMode::Instrument;   // instrument, audio effect or MIDI (note) effect
    bool  midiThru   = false;   // Note FX: pass incoming MIDI through to the host as well
    int   feedbackMode = 0;     // 0 = feedback loops run sample by sample (1-sample delay), 1 = block delay (cheaper)
    // v17 microtuning: Scala texts (empty = 12-TET / standard mapping), MTS-ESP master wins when present
    std::string tuningScl, tuningKbm, tuningName;
    bool  mtsEsp = true;
};

class Patch
{
public:
    std::deque<PatchNode>  nodes;      // deque: pointers stay valid when adding
    std::vector<Cable>     cables;
    PatchSettings          settings;
    int nextId = 1;
    std::string name = "Init";
    std::string panelData;            // UI front-panel layout (XML, owned by the UI layer)
    std::vector<MacroMap>  macroMaps;
    std::vector<CcMap>     ccMaps;           // v17 MIDI learn

    // ---- Macros (nested module groups). Modules keep living in 'nodes' with a parent id;
    // the engine compiles a flattened copy where Macro ports are wired straight through.
    bool isGroupType (const PatchNode& n) const { return n.type == "group"; }
    bool isPortType (const PatchNode& n) const  { return n.type == "group_in" || n.type == "group_out"; }
    // v18 Spectral Macro: a Macro whose FFT setting is on runs its inside in the bin domain (own engine)
    static bool isSpectralGroup (const PatchNode& n) noexcept
    { return n.type == "group" && n.node != nullptr && n.node->numParams() > 1 && n.node->pi (1) > 0; }
    int spectralAncestor (int nodeId) const;                     // outermost Spectral Macro above a module (-1 = none)
    Patch spectralSubPatch (int groupId) const;                  // the modules inside, as a stand-alone patch
    PatchNode* addSpectralMacro (float x, float y, int parentLevel = -1);   // pre-wired: In -> FFT Bins In -> FFT Bins Out -> Out
    void groupPorts (int groupId, std::vector<int>& ins, std::vector<int>& outs) const;   // port module ids in port order
    std::vector<int> descendants (int groupId) const;
    void refreshGroup (int groupId);    // rebuild a Macro's port list from its Macro In / Out modules
    void refreshAllGroups();
    std::vector<std::pair<int, int>> resolveSources (int node, int port, int depth = 0) const;   // through Macro ports
    Patch flattened() const;
    bool hasGroups() const { for (auto& n : nodes) if (n.type == "group") return true; return false; }

    PatchNode* add (const std::string& type, float x, float y, int forcedId = -1);
    bool remove (int id);
    PatchNode* find (int id);
    const PatchNode* find (int id) const;
    bool connect (int sn, int sp, int dn, int dp);
    void disconnect (const Cable& c);
    void disconnectInput (int dn, int dp);
    void clear() { nodes.clear(); cables.clear(); macroMaps.clear(); ccMaps.clear(); nextId = 1; }
};

//------------------------------------------------------------------------------
enum class Domain : uint8_t { Pre = 0, Voice = 1, Post = 2 };

struct CompileReport
{
    bool ok = true;
    std::vector<std::string> log;
    std::vector<std::string> warnings;
    int numNodes = 0, numLive = 0, numPruned = 0, numFeedback = 0;
    int levels[3] {}, maxWidth = 0;
    size_t bufferBytes = 0;
    size_t estimatedSafetyBytes = 0;
    double compileMs = 0;
    std::vector<Cable> feedbackCables;
    std::map<int, Domain> domains;          // patch node id -> domain
    std::map<int, bool>   live;
};

struct Program
{
    uint64_t generation = 0;
    bool audioVoices = false;
    // kind: 0 normal, 1 feedback-loop forward, 2 feedback-loop delayed (1 sample), 3 inside the same oversampled Macro
    struct Src { int cn; int port; Domain dom; uint8_t kind = 0; int z = -1; float gain = 1.0f; };
    struct MMap { int macro; Node* node; int param; float lo, hi; float last = -1.0f; };
    struct In
    {
        int param = -1; InMode mode = InMode::Add; DefSrc def = DefSrc::Constant; float defValue = 0;
        std::vector<Src> srcs;
        bool alias = false;
        bool special = false;     // has loop / oversampled-Macro sources (composed by the unit runner)
        bool keepDef = false;     // note-pitch input modulated (audio / mod cables): the note stays, the cables add to it
        bool normMod = false;     // v46: a source sends knob-range modulation (Mod Matrix): +1 = the whole knob range
    };
    struct CN
    {
        Node* node = nullptr;
        std::shared_ptr<Node> keep;
        int patchId = 0;
        Domain dom = Domain::Voice;
        int nIn = 0, nOut = 0, nV = 1;
        std::vector<In> ins;
        size_t outOff = 0, inOff = 0;
        std::vector<const float*> inPtrs;   // [v][port*2+ch]
        std::vector<float*>       outPtrs;  // [v][port*2+ch]
        std::vector<float*>       inBufs;   // [v][port*2+ch] own scratch
        std::vector<int>          dcPorts;  // audio outputs that get the automatic DC blocker
        int unit = -1;                      // this node runs a whole execution unit (loop / oversampled Macro)
        float rateMul = 1.0f;               // runs at sampleRate * rateMul (oversampled Macro)
        int nZ = 0;                         // 1-sample feedback memories
        std::vector<float> loopZ;           // [v][z][ch]
        std::vector<const float*> tmpIn;    // [v][port*2+ch] per-sample pointers (loops)
        std::vector<float*>       tmpOut;
        std::vector<double>        dc;       // [v][k][ch] x1, y1
        // sleep: an effect whose audio / gate inputs and outputs have been silent for a while is skipped
        // (outputs zero) until an input wakes it - an idle patch costs (almost) nothing
        std::vector<int>          sleepIns; // connected audio / gate inputs
        std::vector<int>          quiet;    // [v] samples of silence so far
        const float* const* inPtrFor (int v) const noexcept { return inPtrs.data() + (size_t) v * (size_t) nIn * 2; }
        float* const* outPtrFor (int v) const noexcept      { return outPtrs.data() + (size_t) v * (size_t) nOut * 2; }
    };
    std::vector<CN> nodes;
    std::vector<std::vector<int>> levels[3];
    std::vector<int> breakers[3];
    std::vector<int> audioOuts;
    std::vector<int> midiNodes;            // live MIDI-aware nodes (interception check)
    std::vector<Src> voiceTaps;             // voice outputs consumed by global nodes
    bool gateAware = false;                 // v29.23: some module reacts to the note gate (envelopes, samplers, plucks ...)
    std::vector<Src> declickTaps;           // v41: unique audio voice taps, declicked when a voice is stolen / retriggered
    std::vector<float> declickLast, declickLast2, declickOfs, declickSlope;   // [tap][voice][ch]: last output sample / decaying offset
    std::vector<uint64_t> declickAge;             // [voice]: note the offsets belong to (a fresh voice starts clean)
    std::unordered_map<int, int> idToCn;
    std::vector<float> mem;
    std::vector<std::shared_ptr<Node>> allNodes;   // keeps every patch node alive (incl. pruned)
    int blockSize = 32;
    Node* stackNode = nullptr;              // Voice Stack module (unison count), if any

    // execution units: feedback loops run sample by sample, oversampled Macros run at N x the rate
    struct OsStage { float d[96]; int pos = 0; };
    struct Unit
    {
        bool region = false; int factor = 1; Domain dom = Domain::Voice; int lead = -1;
        std::vector<int> members;            // cn, topological order
        std::vector<int> seq;                // region: cn, or -(1 + unit) for a feedback loop inside it
        struct IO { int cn, port; bool filtered; };
        std::vector<IO> ins, outs;           // region inputs (upsampled) / outputs (downsampled)
        int nVoices = 1, stages = 0;
        std::vector<float> upIn, upOut;      // [voice][io][ch][factor * kMaxBlock]
        std::vector<OsStage> fUp, fDown;     // [voice][io][ch][stage]
    };
    std::vector<Unit> units;
    std::vector<MMap> macroMaps;
    struct CMap { int cc, channel; Node* node; int param; float lo, hi; };
    std::vector<CMap> ccMaps;
    std::array<std::shared_ptr<TableData>, kNumTables> tables {};   // keeps the shared tables alive for this program
    TableData* tablePtrs[kNumTables] {};

    float* outBuf (int cn, int v, int port, int ch) noexcept
    {
        auto& c = nodes[(size_t) cn];
        return mem.data() + c.outOff + (((size_t) v * (size_t) c.nOut + (size_t) port) * 2 + (size_t) ch) * kMaxBlock;
    }
};

//------------------------------------------------------------------------------
class WorkerPool
{
public:
    struct Job { virtual ~Job() = default; virtual void exec (int index) noexcept = 0; };
    WorkerPool() = default;
    ~WorkerPool() { stop(); }
    void start (int numWorkers);
    void stop();
    int  numWorkers() const noexcept { return (int) threads.size(); }
    // runs job.exec(0..count-1) on workers + calling thread, returns when all done
    void run (Job& job, int count) noexcept;
    // v29.23: while this flag is set (the audio thread is inside a host block) idle workers keep spinning instead of
    // going to sleep between the engine's sub-blocks; every sleep cost an OS wake-up (often 0.1 .. 1+ ms on Windows)
    // on the next sub-block - with polyphony (parallel voices) these wake-ups were the CPU-meter peaks.
    std::atomic<bool>* hotFlag = nullptr;
private:
    void workerLoop (int index);
    bool claimAndRun (uint32_t gen) noexcept;
    std::vector<std::thread> threads;
    std::atomic<uint64_t> state { 0 };          // gen(32) | count(16) | next(16)
    std::atomic<Job*>     job { nullptr };
    std::atomic<int>      remaining { 0 };
    std::atomic<uint32_t> wakeGen { 0 };
    std::atomic<int>      sleepers { 0 };
    std::atomic<bool>     quit { false };
    uint32_t gen = 0;
};

//------------------------------------------------------------------------------

struct EngineStats
{
    NumericalFaults numericalFaults;
    std::atomic<float> cpuLoad { 0 }, cpuPeak { 0 };
    std::atomic<int>   activeVoices { 0 }, heldVoices { 0 }, threadsUsed { 0 }, voiceLimit { kMaxVoices };
    std::atomic<float> preUs { 0 }, voiceUs { 0 }, postUs { 0 };
    std::atomic<int>   parallelMode { 0 };      // 0 serial, 1 voice-parallel, 2 level-parallel
    std::atomic<int64_t> blocks { 0 };
};

struct SystemInfo
{
    int logicalCores = 1, physicalCores = 1;
    bool sse2 = false, avx = false, avx2 = false, avx512 = false, neon = false;
    std::string cpuName = "Unknown CPU";
    static SystemInfo detect();
};

class Engine
{
public:
    static constexpr size_t defaultPatchMemoryBudget = size_t (512u) * 1024u * 1024u;
    size_t patchMemoryBudget = defaultPatchMemoryBudget;   // control thread only
    std::atomic<bool> inBlock { false };       // the audio thread is inside process() (setThreads waits for it)
    bool sleepEnabled = true;                // idle effects are skipped (see Program::CN::sleepIns)
    bool dcBlockOutputs = true;              // v18: off inside a Spectral Macro (bins are not audio)
    // v18: spectral IO for the inner engine of a Spectral Macro (audio thread, set before each process())
    void setSpectralIO (const float* const* in, float* const* out, int numIn, int numOut, int bins, float binHz, uint64_t frame) noexcept
    { specIn = in; specOut = out; specNumIn = numIn; specNumOut = numOut; specBins = bins; specBinHz = binHz; specFrame = frame; }
    std::atomic<int> sleepingNow { 0 };       // node-runs skipped (for the report / tests)
    explicit Engine (int threads = -1);
    int64_t sampleCounterNow() const noexcept { return gi.sampleCounter; }   // v29.20: absolute sample time (audio thread)       // threads: -1 = auto (one per spare core); previews use 1
    ~Engine();

    // message thread
    void prepare (double sampleRate, int maxHostBlock);
    CompileReport rebuild (Patch& patch);          // compile & publish program
    void collectGarbage();
    void setProbe (int patchNodeId, int port) noexcept { probeNode.store (patchNodeId); probePort.store (port); }
    void setHoverTap (int patchNodeId, int port) noexcept { hoverNode.store (patchNodeId); hoverPort.store (port); }
    void notifyDisplayRefresh (double timestampSec) noexcept;
    // MIDI the patch sends to the host (MIDI Out modules), valid after process() on the audio thread
    int numHostMidi() const noexcept { return numHostOut; }
    const MidiEv* hostMidi() const noexcept { return hostOutEv; }
    void setThreads (int n);                       // -1 auto

    // v17 delay compensation: latency (samples) from the input / note to the Audio Out along the slowest path,
    // summed over the modules' latencySamples(). Message thread; cheap - poll it (FFT sizes can change live).
    int pathLatency() const;
    // v17 MIDI learn: arm a parameter; the next controller that arrives is reported (and the learn is cleared)
    void armMidiLearn (int patchNodeId, int param) noexcept { learnNode.store (patchNodeId); learnParam.store (param); learnResult.store (-1); }
    void cancelMidiLearn() noexcept { learnNode.store (-1); }
    bool midiLearnArmed() const noexcept { return learnNode.load() >= 0; }
    // returns true once: the learned controller (cc, channel 0..15) for node / param
    bool takeMidiLearn (int& node, int& param, int& cc, int& channel) noexcept;
    // v17 tuning (message thread): applies Patch settings; returns false + error text on a bad .scl / .kbm
    bool setTuning (const std::string& scl, const std::string& kbm, std::string& err);
    std::string tuningStatus() const;
    bool mtsConnected() const noexcept { return mtsClient != nullptr && mts::hasMaster (mtsClient); }
    // v17 shared tables: current table (for UI displays), may be null
    std::shared_ptr<TableData> table (int index) const { return index >= 0 && index < kNumTables ? tableBank[(size_t) index] : nullptr; }
    const SystemInfo& systemInfo() const noexcept { return sysInfo; }
    int autoThreadCount() const noexcept;

    // audio thread
    void process (float* const* out, int numOut, const float* const* in, int numIn,
                  const float* const* side, int numSide, int n, const MidiEv* ev, int numEv);

    // live controls (any thread)
    std::atomic<float> macros[kNumMacros];
    std::atomic<double> bpm { 120.0 }, ppq { 0.0 };
    std::atomic<bool>  playing { false };
    std::atomic<bool>  paused { false };          // debugger: freeze engine
    std::atomic<int>   stepRequests { 0 };        // debugger: run N internal blocks while paused
    std::atomic<bool>  profiling { true };
    EngineStats stats;
    FloatRing probeRingL { 1 << 15 }, probeRingR { 1 << 15 };
    FloatRing outputRing { 1 << 14 };          // final output (panel scope / meters)
    std::atomic<float> probeValue { 0 };
    FloatRing hoverRing { 1 << 13 };              // cable hover scope
    std::atomic<float> hoverValue { 0 };
    std::atomic<int> blockStamp { 0 };            // increments every internal block (UI freshness checks)
    std::atomic<uint64_t> displayFrameCounter { 0 };

private:
    struct VoiceJob;  struct LevelJob;
    void processBlock (Program& prog, int offset, int n, float* const* out, int numOut);
    void handleMidi (const MidiEv& e, Program& prog, bool fromHost = true);
    void noteOn (int note, float vel, Program& prog, int channel = -1, int stackIndex = 0, int stackCount = 1);
    CompileReport rebuildFlat (Patch& patch);
    void noteOff (int note, int channel = -1, float releaseVel = 0.0f);
    int  allocVoice();
    void dcBlock (Program::CN& c, int v, int n) noexcept;
    void dcBlockAt (Program::CN& c, int v, int i) noexcept;
    void runUnit (Program& prog, int u, int v, int n, bool timed) noexcept;
    void runLoop (Program& prog, int u, int v, int n, bool standalone, float span0, float spanLen, const VoiceInfo& base, float rate) noexcept;
    void runRegion (Program& prog, int u, int v, int n) noexcept;
    Patch* realPatch = nullptr;              // the user's patch while compiling a flattened copy
    void runNode (Program& prog, int cn, int v, int n, bool timed) noexcept;
    void fillInputs (Program& prog, Program::CN& c, int v, int n) noexcept;
    void runVoice (Program& prog, int v, int n, bool timed) noexcept;
    void runLevels (Program& prog, Domain d, int n, bool timed) noexcept;
    void releaseSilentVoices (Program& prog, int n) noexcept;
    void releaseFadeVoices (Program& prog, int n) noexcept;
    void declickVoices (Program& prog, int n) noexcept;         // v41: stolen / retriggered voices continue smoothly

    RTObject<Program> program;
    uint64_t nextGeneration = 0, heardGeneration = 0;
    float previousOutput[2] {}, swapCorrection[2] {};
    int swapRemaining = 0;
    bool haveOutput = false;
    PatchSettings settings;   // copied on rebuild (read by audio thread via program swap)
    bool wasAudioVoices = false; // audio thread only
    std::atomic<int> setVoices { 8 }, setMode { 0 }, setBlock { 32 };
    std::atomic<float> setGlide { 0 }, setBend { 2 }, setVib { 0 }, setVibRate { 5.5f };
    double vibPhase = 0.0; float curVib = 0.0f;
    std::atomic<bool> setGuard { true }, setMT { true };
    std::atomic<bool> setMPE { false }; std::atomic<float> setMPERange { 48.0f };
    float chanBend[16] {}, chanPressure[16] {}, chanTimbre[16] {};
    int rpnMsb[16], rpnLsb[16];
public:
    // live changes from the UI without a recompile (glide knob drag, wheel vibrato)
    void setGlideLive (float ms) noexcept { setGlide.store (boundedGlideMs (ms)); }
    std::atomic<int> setGlideMode { 0 }, setGlideType { 0 };
    void setGlideModeLive (int mode, int type) noexcept { setGlideMode.store (mode); setGlideType.store (type); }
    void setBendRangeLive (float st) noexcept { setBend.store (st); }
    bool wheelVibratoActive() const noexcept { return setVib.load() > 0.0f; }
    std::atomic<bool> mpeDetected { false };      // set when an MPE Configuration Message arrives
private:

    WorkerPool pool;
    SystemInfo sysInfo;
    int requestedThreads = -1;
    double sr = 48000.0;
    int maxHost = 512;

    VoiceInfo voices[kMaxVoices];
    VoiceInfo lastVoice;
    GlobalInfo gi;
    uint64_t voiceCounter = 0;
    std::vector<int> noteStack;
    std::vector<int> activeList;
    int pendingNoteOns[kMaxVoices] {}; int numPendingNoteOns = 0;
    bool sustain = false;
    float lastPitch = 60.0f;
    float lastGlideNow = 60.0f;            // v63: current glide pitch of the newest note (poly glide source)
    bool  havePlayed = false;               // v63: no glide on the very first note
    float stackGlideFrom = 60.0f; bool stackGlide = false, stackLegato = false;   // v63: one decision per note for all stacked voices
    int guardLimit = kMaxVoices, guardCooldown = 0;
    double lastDisplayRefreshSec = 0.0;             // message thread only
    std::atomic<int> probeNode { -1 }, probePort { 0 };
    std::atomic<int> hoverNode { -1 }, hoverPort { 0 };
    int cachedHoverCn = -1; Program* cachedHoverProg = nullptr; int cachedHoverId = -2;
    MidiBus hostBus;
    MidiEv hostOutEv[MidiBus::N]; int numHostOut = 0;
    int cachedProbeCn = -1; Program* cachedProbeProg = nullptr; int cachedProbeId = -2;
    float outAccum[2][kMaxBlock] {};
    MidiBus midiBus;
    MidiEv genPending[MidiBus::N]; int numGenPending = 0;
    struct TimedEv { int64_t t = 0; MidiEv e; };
    static constexpr int kQueue = 1024;
    TimedEv queued[kQueue]; int numQueued = 0;
    int64_t lastSubStart = 0; int lastSubOffset = 0;
    std::vector<int> held;
    const float* const* specIn = nullptr; float* const* specOut = nullptr;
    int specNumIn = 0, specNumOut = 0, specBins = 0; float specBinHz = 0; uint64_t specFrame = 0;

    // v17
    struct LatNode { std::shared_ptr<Node> node; std::vector<int> ups; std::vector<float> upExtra; };   // upExtra: resampling delay on that edge
    std::vector<LatNode> latGraph; std::vector<int> latOuts;              // message thread
    std::atomic<int> learnNode { -1 }, learnParam { 0 }, learnResult { -1 };
    std::atomic<float> tunePitch[128];
    std::atomic<bool> tuneOn { false }, useMts { true };
    void* mtsClient = nullptr;
    std::string tuneDesc = "12-TET";
    std::string tuneScl, tuneKbm; bool tuneSetOnce = false;
    std::vector<std::string> spectralErrors;
    std::array<std::shared_ptr<TableData>, kNumTables> tableBank {};    // message thread (programs hold copies)
    float keyPitch (int note, int channel) const noexcept;
    bool keyMuted (int note, int channel) const noexcept;
};

} // namespace sg
