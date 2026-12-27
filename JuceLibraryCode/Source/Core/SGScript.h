// =============================================================================
//  Spectra Grid - Spectra Script: a small DSP language for the Code node.
//  Compiled to bytecode for a stack VM (double precision), runs per sample,
//  per voice and per channel. Errors carry line / column and suggestions.
//
//      in  audio In            in  pitch Pitch      in gate Gate     in mod Amount
//      out audio Out           out mod  Env
//      param Drive 0 10 1 "x"  choice Mode "Soft" "Hard"   toggle Bypass 0
//      var phase, env = 0;     buf line[48000];
//      ui knob Drive  | ui meter env | ui scope Out | ui led Gate | ui xy Drive Mix | ui label "text"
//      @mono  @global  @name "My Module"  @dc off (v45: audio outputs are DC-blocked unless this is set)
//      @init   ... statements (prepare + note-on)
//      @block  ... statements (once per block)
//      @sample ... statements (every sample)
// =============================================================================
#pragma once
#include <string>
#include <vector>
#include <memory>
#include <cstdint>
#include <atomic>
#include <functional>
#include <memory>
#include "SGDraw.h"

namespace sg::script
{
enum class PortKind : uint8_t { Audio, Mod, Pitch, Gate };

struct PortDecl  { std::string name; PortKind kind = PortKind::Audio; double def = 0; int line = 0; };
struct ParamDecl { std::string name; double minV = 0, maxV = 1, defV = 0; std::string unit; std::vector<std::string> choices; int line = 0; };
struct UiDecl    { std::string kind, a, b, text; int line = 0; };   // every Panel widget kind (v16.17), see the ui keyword

struct Diagnostic { int line = 0, col = 0; bool error = true; std::string message; };

enum Op : uint8_t
{
    OP_CONST, LVAR, SVAR, LIN, LOUT, SOUT, LPAR, LBI, LBUF, SBUF, LENBUF,
    ADD, SUB, MUL, DIV, MOD, POW, NEG, NOT, LT, GT, LE, GE, EQ, NE, AND, OR,
    CALL, RBUF, JMP, JZ, POP, DUP, SWAP, HALT
};

struct Instr { Op op; int32_t a = 0; double k = 0; };

// Fast path: the @sample code translated from the stack bytecode into register code (operands are fixed
// slots, constants folded, no stack traffic); runs 3-6x faster than the stack VM with identical results.
enum ROp : uint8_t
{
    R_MOV, R_ADD, R_SUB, R_MUL, R_DIV, R_MOD, R_POW, R_NEG, R_NOT, R_LT, R_GT, R_LE, R_GE, R_EQ, R_NE, R_AND, R_OR,
    R_CALL, R_LBUF, R_RBUF, R_SBUF, R_LEN, R_JMP, R_JZ, R_HALT
};
struct RIns { ROp op = R_HALT; int32_t d = 0, a = 0, b = 0, c = 0, x = 0; };
// native code (the register code compiled to a DLL by the system C++ compiler, see UI/NativeCode)
struct NativeCtx
{
    float* const* bufs; const int* bufLen; uint32_t* rng;
    double (*fn) (int id, const double* args, uint32_t* rng);
};
using NativeSampleFn = int (*) (double* R, const NativeCtx* ctx);
double nativeCallFn (int id, const double* args, uint32_t* rng);       // built-ins for native code

struct FastCode
{
    bool ok = false;
    std::vector<RIns> code;
    std::vector<double> consts;                 // R[0 .. consts.size())
    int varBase = 0, outBase = 0, parBase = 0, biBase = 0, inBase = 0, tmpBase = 0, nRegs = 0;
    // v46 optimizer: work hoisted out of the sample loop - runs once per block (runPre) before the samples
    std::vector<RIns> pre;                      // pure operations on block-constant values (knobs, note, srate ...)
    std::vector<std::pair<int, double>> preInit;// extra constants (e.g. reciprocals) loaded with them
};
// v46: what the live optimizer did (shown in the code editor)
struct OptReport
{
    bool tried = false, applied = false, verified = false;
    int before = 0, after = 0, hoisted = 0, reduced = 0, removed = 0;
    double costBefore = 0, costAfter = 0, nsBefore = 0, nsAfter = 0;   // weighted op cost, measured ns / sample
    std::string note;
};

// built-in variables and functions (shared by compiler, VM and editor autocomplete)
struct BuiltinInfo { const char* name; int args; const char* help; };
const std::vector<BuiltinInfo>& builtinVars();
const std::vector<BuiltinInfo>& builtinFuncs();
const std::vector<std::string>& keywords();
// v16.9 drawing (only inside @draw): functions get ids kDrawFnBase + index; the 0-argument ones can be used like
// variables (W, H, mousex ...). Not reserved names elsewhere, so old scripts keep their variable names.
constexpr int kDrawFnBase = 100;
const std::vector<BuiltinInfo>& drawFuncs();
int drawFnIndex (const std::string& name);

struct Program
{
    std::string name = "Code";
    bool mono = false, global = false;
    bool dcBlock = true;                       // v45: audio outputs pass a DC blocker unless "@dc off"
    bool optimize = true;                      // v46: live optimizer (verified) unless "@optimize off"
    OptReport opt;
    std::vector<PortDecl> ins, outs;
    std::vector<ParamDecl> params;
    std::vector<UiDecl> ui;
    std::vector<std::string> vars;            // persistent state slots
    std::vector<double> varInit;
    struct Buf { std::string name; int size = 0; };
    std::vector<Buf> bufs;
    std::vector<Instr> initCode, blockCode, sampleCode;
    std::vector<int> initLines, blockLines, sampleLines;
    // v16.9: @draw section - runs on the UI thread 30-60 times a second and paints the module's own display
    std::vector<Instr> drawCode;
    std::vector<int> drawLines;
    int drawHeight = 0;                        // 0 = no @draw section
    std::vector<uint8_t> varDraw;              // 1 = variable belongs to @draw (kept between frames, not copied from the sound)      // source line of every instruction (runtime diagnostics)
    FastCode fastSample;
    mutable std::atomic<NativeSampleFn> native { nullptr };   // set when the native build is loaded
    mutable std::atomic<int> nativeState { 0 };               // 0 none, 1 compiling, 2 native, 3 failed / no compiler, 4 crashed (back to the interpreter)
    mutable std::atomic<int> nativeFault { 0 };               // sg::faultguard code of the crash (state 4)
    std::vector<Diagnostic> diags;
    bool ok() const { for (auto& d : diags) if (d.error) return false; return true; }
    int varIndex (const std::string& n) const { for (size_t i = 0; i < vars.size(); ++i) if (vars[i] == n) return (int) i; return -1; }
    int opCount() const { return (int) (initCode.size() + blockCode.size() + sampleCode.size()); }
};

std::shared_ptr<Program> compile (const std::string& source);

// one running instance (one voice x channel)
struct State
{
    std::vector<double> vars;
    std::vector<std::vector<float>> bufs;
    double out[16] {};
    uint32_t rng = 22222u;
    std::vector<double> R;           // fast-path register file
    std::vector<float*> bufPtr; std::vector<int> bufLen;     // for native code
    uint32_t tableVersion = 0xffffffffu;                         // v16.17: which drawn wave tables (ui wavedraw) were copied in
    void reset (const Program& p);
};

// v38: built-in slots - the named built-ins, then host macros (macro1..macro16), then MIDI CC 0..127 (read with cc(n))
constexpr int kBiMacro = 22, kBiNumMacros = 16, kBiCC = kBiMacro + kBiNumMacros, kBiSlots = kBiCC + 128;

// per-call context (shared by the instances of a block)
struct Env
{
    const double* in = nullptr;      // input port values (this sample, this channel)
    const double* params = nullptr;
    double bi[kBiSlots] {};          // built-in variable values (see builtinVars order; v38: + macros + cc)
};

// v16.9: run the @draw code into a draw target (UI thread). The caller fills s.vars of the non-draw variables
// from the sound engine (snapshot) and env.params / env.bi; returns false on a runaway loop.
bool runDraw (const Program& p, State& s, const Env& env, draw::Target& t) noexcept;

// runs code; returns false if the instruction budget was exceeded (runaway loop)
inline constexpr int realtimeLoopBudget = 256;
bool run (const std::vector<Instr>& code, State& s, const Env& env, int loopBudget = 200000) noexcept;

// Runtime check (UI thread, never on the audio thread): runs the code like run() but watches every operation and
// reports, with the source line, what the real-time VM silently repairs - division by zero, log / sqrt / asin
// outside their range, values exploding or turning into Inf / NaN, endless loops.
struct RuntimeIssue { int line = 0; std::string message; };
struct CheckReport
{
    std::vector<RuntimeIssue> issues;         // first occurrence of each kind per line
    void add (int line, const std::string& m);
};
bool runChecked (const std::vector<Instr>& code, const std::vector<int>& lines, const Program& prog, State& s, const Env& env, CheckReport& rep);
// render a few thousand samples with test signals and collect the runtime issues (init, block and sample code)
CheckReport checkRuntime (const Program& prog, double sampleRate = 48000.0, int samples = 4800);
// fast path: R holds the program's register file (see FastCode); false = runaway loop
bool runFast (const FastCode& f, double* R, State& s) noexcept;
// v46: once per block, after consts / params / built-ins are in R and before the sample loop
void runPre (const FastCode& f, double* R, State& s) noexcept;
// v46 live optimizer: loop-invariant code motion (per-sample work that only depends on knobs / note / srate moves to
// once per block), common subexpressions, strength reduction, copy propagation, dead code. The result is checked
// against the original on random signals and knob settings and only used when it matches (else the report says why).
FastCode optimizeFast (const Program& p, const FastCode& f, OptReport& rep);
FastCode translateFast (const Program& p, const std::vector<Instr>& code);
std::string generateCpp (const FastCode& f);
// set by the app: asked to build native code for each new program (the core works without it)
inline std::function<void (std::shared_ptr<const Program>)>& nativeHook() { static std::function<void (std::shared_ptr<const Program>)> h; return h; }
inline std::atomic<bool>& nativeEnabled() { static std::atomic<bool> e { true }; return e; }          // C++ source of sg_sample() for the native build

// helpers for the editor
int editDistance (const std::string& a, const std::string& b);
std::string defaultSource();
} // namespace sg::script
