// =============================================================================
//  Spectra Grid - v5 nodes shared with the UI: Code (script) node, Trance Gate
// =============================================================================
#pragma once
#include "SGCurve.h"
#include "SGEngine.h"
#include "SGScript.h"
#include "SGFaultGuard.h"
#include "SGDcBlock.h"

namespace sg
{
// The Code node owns its NodeSpec: ports and parameters come from the script.
struct OwnedSpec { std::unique_ptr<NodeSpec> own; explicit OwnedSpec (const NodeSpec& s) : own (std::make_unique<NodeSpec> (s)) {} };

class ScriptNode : private OwnedSpec, public Node
{
public:
    explicit ScriptNode (const NodeSpec& reg);

    // Only on a node that is not running in the engine yet (fresh instance / patch load).
    // Returns the compiled program (check ok() / diags).
    std::shared_ptr<const script::Program> applySource (const std::string& src);

    const std::string& getSource() const noexcept { return source; }
    std::shared_ptr<const script::Program> getProgram() const noexcept { return prog; }
    bool runtimeTrouble() const noexcept { return runaway.load() || voiceMemoryLimited.load(); }

    void prepare (float sampleRate) override;
    void noteOn (int v, const VoiceInfo&) override;
    void beginBlock (const GlobalInfo& g) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;
    const FloatRing* displayRing() const override { return &scope; }

    // UI readouts: values of the watched names of 'ui meter / led' widgets
    static constexpr int kMaxWatch = 8;
    std::atomic<float> watch[kMaxWatch];
    std::vector<std::string> watchNames;
    FloatRing scope { 4096 };
    // v16.9: snapshot of the newest voice for the @draw code (UI thread reads)
    static constexpr int kSnapVars = 256;
    std::atomic<float> snapVars[kSnapVars] {};
    std::atomic<float> snapIns[16] {}, snapOuts[16] {};
    // v16.17: drawn wave tables ('ui wavedraw NAME'): 256 points -1..1, drawn on the Panel / read in the code as buffer NAME
    int numWaveDraws() const noexcept { return (int) tableNames.size(); }
    const std::string& waveDrawName (int i) const { return tableNames[(size_t) i]; }
    const std::vector<float>& getWaveDraw (int i) const { return uiTables[(size_t) i]; }
    void setWaveDraw (int i, const std::vector<float>& t);       // UI thread
    void collectGarbage() override { tables.collect(); }

    // Compile a new instance from source and swap it into the patch (message thread, patch locked by caller).
    // Parameter values and cables are carried over by name. Returns the program (diagnostics) or nullptr if the node is missing.
    static std::shared_ptr<const script::Program> replaceInPatch (Patch& patch, int nodeId, const std::string& src, float sampleRate);
    // fork any module into a Code node with equivalent ports / parameters (+ a DSP template when one exists)
    static std::string templateFor (const Node& n);

private:
    void rebuildSpec();
    std::string source;
    std::shared_ptr<const script::Program> prog;
    std::vector<script::State> states;           // [voice * 2 + ch]
    std::vector<uint8_t> needInit;
    DcBlockBank dcBank;                          // v45: native DC blocking of the audio outputs
    double paramVals[65] {};
    script::Env env;
    std::vector<int> watchKind, watchIdx;        // 0 var 1 in 2 out 3 param
    int scopeKind = -1, scopeIdx = 0;
    std::atomic<uint64_t> scopeAge { 0 };
    std::atomic<bool> runaway { false };
    std::atomic<bool> voiceMemoryLimited { false };
    std::shared_ptr<faultguard::Watchdog> faultWatch;  // crash guard for the natively compiled code
    double noteTime[kMaxVoices] {};
    std::unique_ptr<std::atomic<uint8_t>[]> ready;
    struct Tables { std::vector<std::vector<float>> t; uint32_t version = 0; };
    RTObject<Tables> tables;
    Tables* curTables = nullptr;
    std::vector<std::string> tableNames;
    std::vector<int> tableBuf;                    // buffer index of every table
    std::vector<std::vector<float>> uiTables;
    uint32_t tableVer = 0;
    void publishTables();
public:
    void reserveVoices (int n) override;
    size_t safetyMemoryBytes (int voices, float sampleRate) const noexcept override;
    bool useFast = true;            // register fast path (tests switch it off to compare)
private:
};

// Trance gate step parameters start here (Step 1 .. Step 32)
constexpr int kTranceFirstStep = 10;
constexpr int kTranceMaxSteps = 32;
} // namespace sg
