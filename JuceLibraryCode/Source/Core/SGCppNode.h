// =============================================================================
//  Spectra Grid - C++ Code module
//  Real C++ DSP inside the grid: ports and knobs are declared with SG_ lines,
//  per-voice state is a struct, the sample loop is a normal C++ function.
//  The app compiles it with the system C++ compiler in the background and swaps
//  it in (see UI/NativeCode); an exported plugin compiles it in statically.
// =============================================================================
#pragma once
#include "SGNodesV5.h"
#include "SGCppAbi.h"
#include "SGFaultGuard.h"
#include <functional>
#include <mutex>

namespace sg
{
namespace cpp
{
struct Diag { int line = 0, col = 0; bool error = true; std::string message; };
struct PortDecl { std::string name, kind; float def = 0; int line = 0; };
struct ParamDecl
{
    std::string name, unit;
    float minV = 0, maxV = 1, defV = 0, skew = 1;
    std::vector<std::string> choices;       // SG_CHOICE / SG_TOGGLE -> int in Params
    int line = 0;
};
struct Decl
{
    std::string name = "C++";
    std::string help;                       // SG_HELP ("..."): description for the module browser and Help
    std::vector<PortDecl> ins, outs;
    std::vector<ParamDecl> params;
    bool mono = false, global = false;
    bool stereo = false;                    // SG_STEREO: one instance per voice gets left and right of every port (X, X_R)
    bool dcBlock = true;                  // v45: SG_DC_OFF turns the native DC blocking of the audio outputs off
    bool hasDraw = false;                   // v16.9: the code has a draw (const Voice&, Draw&) function
    int displayHeight = 0;                  // SG_DISPLAY (height); 110 when draw() exists without it
    struct UiItem
    {
        std::string kind, a, b, text, tooltip;
        int line = 0, style = -1, value = -1, page = 0;
    };
    std::vector<UiItem> ui;                 // v16.17: SG_UI (kind, name [, name2] [, "label"]) - Panel widgets of this module
    std::vector<Diag> diags;
    bool ok() const { for (auto& d : diags) if (d.error) return false; return true; }
};

Decl parse (const std::string& src);                                        // reads the SG_ lines
std::string generate (const std::string& src, const Decl& d, bool forStatic); // complete translation unit
uint64_t sourceHash (const std::string& src);                               // FNV-1a, same on every platform
std::string defaultSource();
struct Example { std::string name, source; };
const std::vector<Example>& examples();
std::string apiHelp();                                                      // short reference for the editor

// The compiled code of one node and its instances (one per voice and channel).
class Module
{
public:
    Module (std::string src, Decl d);
    ~Module();
    const std::string source;
    const Decl decl;
    const uint64_t hash;
    std::atomic<int> state { 0 };               // 0 waiting, 1 building, 2 running, 3 failed (errors())
    const Abi* getAbi() const noexcept { return abi.load (std::memory_order_acquire); }
    void* instance (int slot) const noexcept { return slots[(size_t) slot].load (std::memory_order_acquire); }
    void setAbi (const Abi* a);                 // builder thread or message thread
    void setFailed (std::vector<Diag> errors, std::string log);
    std::vector<Diag> errors() const;
    std::string buildLog() const;
    void want (int voices);                     // message thread: instances for this many voices
    double buildSeconds = 0;
    // crash isolation: after a crash / hang in the user's code the module is switched off for good
    // (its memory can not be trusted any more); the rest of the patch and the host keep running
    std::atomic<int> fault { 0 };               // sg::faultguard code, 0 = healthy
    std::atomic<int> faultWhere { 0 };          // 1 process, 2 note on, 3 create, 4 destroy
    void markFault (int code, int where) noexcept { int z = 0; if (fault.compare_exchange_strong (z, code)) faultWhere.store (where); }
    bool crashed() const noexcept { return fault.load (std::memory_order_relaxed) != 0; }
    std::string faultText() const;              // "crashed in process(): access violation ..."
private:
    std::shared_ptr<faultguard::Watchdog> watch;
    void fill();
    std::atomic<const Abi*> abi { nullptr };
    std::unique_ptr<std::atomic<void*>[]> slots;
    mutable std::mutex lock;
    std::vector<Diag> errs;
    std::string log;
    int wanted = 1;
};

// set by the app: build (or load from the cache) the native code of a module
std::function<void (std::shared_ptr<Module>)>& buildHook();
// security (v72): native code that arrives inside a patch / preset is compiled and run only after the user trusted it
// on this computer (by its source hash). Code the user writes in the editor is trusted automatically.
std::function<bool (uint64_t)>& isTrustedHook();
std::function<void (uint64_t)>& trustHook();
} // namespace cpp

class CppCodeNode : private OwnedSpec, public Node
{
public:
    explicit CppCodeNode (const NodeSpec& reg);
    // Only on a node that is not running yet. Makes a module (asks the builder) unless one is given.
    const cpp::Decl& applySource (const std::string& src, std::shared_ptr<cpp::Module> ready = nullptr);
    const std::string& getSource() const noexcept { return source; }
    std::shared_ptr<cpp::Module> getModule() const noexcept { return mod; }

    void prepare (float sampleRate) override;
    static inline int hangLimitMs = 1500;       // a process() call that runs longer is treated as an endless loop
    void reserveVoices (int n) override;
    void prepareEmbeddedGraph();              // DSP Lab native compositions: prepared instances (message thread)
    void noteOn (int v, const VoiceInfo&) override;
    void beginBlock (const GlobalInfo& g) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;
    bool blocked = false, fromPatch = false;
    bool untrusted() const noexcept { return blocked; }          // v72: loaded code waiting for the user's approval
    void trustAndBuild();                                         // v72: the user approved it
    const FloatRing* displayRing() const override { return &scope; }
    FloatRing scope { 4096 };
    static constexpr int kMaxWatch = 8;
    std::array<std::atomic<float>, kMaxWatch> watch {};
    std::vector<std::string> watchNames;
    // v16.9: run the module's draw() for the newest voice (message thread, under the crash guard).
    // Returns 0 = drawn, -1 = no draw() / not running, > 0 = sg::faultguard code (the module is switched off)
    int runDraw (sg_cpp_draw& t);
    bool hasDisplay() const noexcept { return mod != nullptr && mod->decl.hasDraw; }
    int displayHeight() const noexcept { return mod != nullptr ? mod->decl.displayHeight : 0; }
    float watchedValue (int i) const noexcept { return i >= 0 && i < kMaxWatch ? watch[(size_t) i].load (std::memory_order_relaxed) : 0.0f; }

    // swap a module that has finished building into the patch (message thread, patch locked by caller):
    // parameter values and cables carried over by name
    // after a crash: new instances of the same compiled code (no rebuild)
    static bool restart (Patch& patch, int nodeId, float sampleRate);
    static bool replaceInPatch (Patch& patch, int nodeId, std::shared_ptr<cpp::Module> m, float sampleRate);

private:
    void rebuildSpec (const cpp::Decl& d);
    std::string source;
    std::shared_ptr<cpp::Module> mod;
    float paramVals[64] {};
    uint8_t needInit[kMaxVoices] {};
    DcBlockBank dcBank;
    std::atomic<uint64_t> scopeAge { 0 };
    std::atomic<int> drawSlot { 0 };
};
} // namespace sg
