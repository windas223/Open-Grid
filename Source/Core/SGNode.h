// =============================================================================
//  Spectra Grid - node / module API
// =============================================================================
#pragma once
#include "SGParameterRamp.h"
#include "SGRampSimd.h"
#include <cmath>
#include <algorithm>
#include <cctype>
#include "SGCore.h"
#include <array>
#include <atomic>

namespace sg
{
constexpr int kMaxUnisonVoices = 32;
enum class SigType : uint8_t { Audio, Pitch, Gate, Mod, Phase };
enum class InMode  : uint8_t { Add, Replace };
enum class DefSrc  : uint8_t { Constant, NotePitch, NoteGate, Velocity };

enum class Category : uint8_t
{
    IO, Note, Phase, Osc, Spectral, Granular, LFO, Envelope, Filter, Shaper, FX, Mix, Math, Logic, Util, Plugin, FFT, Generative, NumCategories
};

inline const char* categoryName (Category c)
{
    static const char* n[] = { "I/O", "Note", "Phase", "Oscillator", "Spectral", "Granular", "LFO", "Envelope",
                               "Filter", "Shaper", "FX", "Mix", "Math", "Logic", "Utility", "Plugins", "FFT", "Generative" };
    return n[(int) c];
}

struct PortSpec
{
    std::string name;
    SigType type   = SigType::Audio;
    int     param  = -1;               // linked parameter (used when unconnected / as offset)
    InMode  mode   = InMode::Add;
    DefSrc  def    = DefSrc::Constant;
    float   defValue = 0.0f;
    bool    autoMod  = false;              // v16.8: generic mod input of a knob (block rate): moves the parameter while connected
};

struct ParamSpec
{
    std::string name;
    float minV = 0, maxV = 1, defV = 0;
    std::string unit;                  // "Hz","dB","ms","%","st","pitchHz","x","s", ...
    float skew = 1.0f;                 // >1 = more resolution at low end
    std::vector<std::string> choices;  // non-empty => discrete choice
    bool isInt = false;
    bool unrestricted = false; // numeric operand, not a structural or musical control
    float hardMax = 1e30f;     // v29.23: safety ceiling that modulation cannot pass either (filter resonance: 80 %)
    std::string label;                 // optional name shown on the module face / panels (the name stays the id)
    const std::string& shown() const noexcept { return label.empty() ? name : label; }

    bool localSmoothing = false; // DSP owns smoothing; bypass shared ramp explicitly
    bool bypassGlobalSmoothing() const noexcept { return localSmoothing || isInt || isChoice(); }
    bool  isChoice() const noexcept { return ! choices.empty(); }
    float toNorm (float v) const noexcept
    {
        float n = (maxV > minV) ? (v - minV) / (maxV - minV) : 0.0f;
        n = clampf (n, 0.0f, 1.0f);
        return skew == 1.0f ? n : std::pow (n, 1.0f / skew);
    }
    float fromNorm (float n) const noexcept
    {
        n = clampf (n, 0.0f, 1.0f);
        if (skew != 1.0f) n = std::pow (n, skew);
        float v = minV + (maxV - minV) * n;
        if (isInt || isChoice()) v = std::round (v);
        return v;
    }
};

// Builders
inline PortSpec pin (std::string n, SigType t, int param = -1, InMode m = InMode::Add,
                     DefSrc d = DefSrc::Constant, float dv = 0.0f)
{ return PortSpec { std::move (n), t, param, m, d, dv }; }
inline PortSpec pout (std::string n, SigType t) { return PortSpec { std::move (n), t }; }
inline ParamSpec prm (std::string n, float mn, float mx, float df, std::string unit = {}, float skew = 1.0f)
{ ParamSpec p; p.name = std::move (n); p.minV = mn; p.maxV = mx; p.defV = df; p.unit = std::move (unit); p.skew = skew; return p; }
inline ParamSpec prmInt (std::string n, int mn, int mx, int df, std::string unit = {})
{ ParamSpec p = prm (std::move (n), (float) mn, (float) mx, (float) df, std::move (unit)); p.isInt = true; return p; }
inline ParamSpec choice (std::string n, std::vector<std::string> c, int def = 0)
{ ParamSpec p; p.name = std::move (n); p.choices = std::move (c); p.minV = 0; p.maxV = (float) p.choices.size() - 1; p.defV = (float) def; return p; }

struct NodeSpec
{
    std::string id, name;
    Category    cat = Category::Util;
    std::vector<PortSpec>  ins, outs;
    std::vector<ParamSpec> params;
    bool defaultGlobal = false;     // starts in post-voice (global) domain
    bool forceGlobal   = false;     // can never be per-voice
    bool breaksCycle   = false;     // inputs are consumed after the pass (Feedback)
    bool isSink        = false;     // keeps the node alive in pruning (outputs, scopes)
    bool isAudioOut    = false;
    bool keepDC        = false;     // audio outputs are DC-blocked by the engine unless set
    bool normModOut    = false;     // v46: outputs are knob-range modulation (+1 = the full range of the knob they reach)
    bool midiNode      = false;     // reads/generates MIDI (sequencers, hosted plugins)
    int  growFrom      = -1;        // inputs from here on are a growing bank: the grid shows the connected ones + one free
    // universal tuning of pitched generators (Registry::add): Octave / Semi / Cents parameter indices (-1: none),
    // tuneEngine bit 1 / 2 / 4 = the engine applies that control to the note pitch (the module itself does not -
    // reused Tune / Fine parameters are processed by the module as before); pitch input and Cents mod input
    int  tuneOct = -1, tuneSemi = -1, tuneCents = -1, tunePitchPort = -1, tuneCentsPort = -1;
    int  tuneEngine    = 0;
    std::string editor;             // custom editor id ("partials", "wavetable", "sample", "steps")
    bool hidden = false;            // v16.10: replaced module - still loads (old patches), not offered in the browser
    std::string help;
};

//------------------------------------------------------------------------------
struct VoiceInfo
{
    bool     active = false, gate = false, retrig = false, released = false, sustained = false;
    int      note = 60, index = 0;
    float    pitchStart = 60, pitchEnd = 60;    // per block ramp (glide + bend)
    float    glideFrom = 60;
    float    velocity = 0.8f, pressure = 0, timbre = 0, randomPerNote = 0;
    uint64_t age = 0;
    bool     declick = false;               // v41: set when a sounding voice is restarted (steal / mono retrigger)
    int      silentSamples = 0;
    float    relFade = 1.0f;            // v29.23: release fade of patches without any gate-driven envelope
    float    glidePos = 1.0f;
    // v63 glide: current glide pitch (key pitch without bend / vibrato), glide length of this slide, source and legato flag
    float    glideNow = 60.0f, glideDurMs = 0.0f;
    bool     legatoNote = false;          // another key was held when this note started
    // MPE (per-note expression): member channel, per-note bend (semitones), release velocity
    int      channel = -1;
    float    noteBend = 0, lift = 0;
    // voice stacking (unison): one note plays stackCount voices, this one is stackIndex
    int      stackIndex = 0, stackCount = 1;
};

// MIDI event (also used for module-generated notes)
struct MidiEv
{
    int pos = 0; uint8_t status = 0, d1 = 0, d2 = 0;
    uint8_t flags = 0;            // bit0: generated by a module, bit1: also drives the grid's own voices, bit2: sent to the host
};

// lock-free bus modules push generated MIDI into (consumed by the engine at the next internal block)
struct MidiBus
{
    static constexpr int N = 512;
    std::atomic<int> count { 0 };
    MidiEv ev[N];
    void push (const MidiEv& e) noexcept
    {
        const int i = count.fetch_add (1, std::memory_order_relaxed);
        if (i < N) ev[i] = e;
    }
};

// v17: shared audio table (Table Rec writes, Table Read / any number of modules read). Allocated by the engine on the
// message thread at compile time; the audio thread only reads / writes samples and the atomics.
struct TableData
{
    int frames = 0;                          // capacity
    std::vector<float> ch[2];
    std::atomic<int> valid { 0 };            // recorded length (frames)
    std::atomic<int> writePos { 0 };
    std::atomic<uint32_t> epoch { 0 };       // bumps when a new recording starts (readers may restart)
};
constexpr int kNumTables = 32;

struct GlobalInfo
{
    double   sampleRate = 48000.0;
    double   bpm = 120.0, ppq = 0.0;     // ppq at block start
    bool     playing = false;
    float    macros[kNumMacros] {};
    float    modWheel = 0, pitchBend = 0, timbre = 0, pressure = 0;
    const float* audioIn[2] { nullptr, nullptr };
    const float* sideIn[2]  { nullptr, nullptr };
    int64_t  sampleCounter = 0;
    uint64_t displayFrameCounter = 0;          // native display refresh, supplied by the UI when available
    int      numActiveVoices = 0;
    int      blockSize = 32;
    // MIDI for MIDI-aware modules (sequencers, hosted plugins)
    const MidiEv* hostEv = nullptr; int numHostEv = 0; int blockOffset = 0;   // host events of this sub-block (pos relative to host block)
    const MidiEv* genEv = nullptr;  int numGenEv = 0;                          // module-generated events (previous sub-block)
    MidiBus* midiOut = nullptr;
    MidiBus* hostOut = nullptr;                                               // MIDI Out module -> host (pos relative to host block)
    int heldNotes[16] {}; int numHeld = 0; int lastKey = 60; uint32_t keyEpoch = 0;   // host keys currently held (order of press)
    bool mpe = false; float mpeBendRange = 48.0f;
    // v17: every controller of every channel (0..1), [16] = the last value on any channel; program change per channel ([16] = any)
    float cc[17][128] {};
    uint32_t ccEpoch[17][128] {};            // bumps on every received value (change detection / triggers)
    int program[17] {};
    uint32_t programEpoch[17] {};
    TableData* const* tables = nullptr;     // kNumTables entries (may be null)
    // v18 spectral domain (inside a Spectral Macro): one internal sample = one FFT bin of the current frame.
    // specIn[port * 4 + {0 Re L, 1 Re R, 2 Im L, 3 Im R}][bin], specOut the same layout (summed into)
    const float* const* specIn = nullptr; float* const* specOut = nullptr;
    int specNumIn = 0, specNumOut = 0, specBins = 0;
    float specBinHz = 0;                     // bin spacing in Hz
    uint64_t specFrame = 0;                  // frames since start
};

struct NumericalFaults
{
    enum Origin { mainInput = -1, sidechain = -2, graphOutput = -3, masterOutput = -4, oversizedBlock = -5 };
    std::atomic<int> latestOrigin { 0 };
    std::atomic<uint64_t> events { 0 };
    std::atomic<uint64_t> quarantines { 0 };

    void report (int origin, bool quarantined = false) noexcept
    {
        latestOrigin.store (origin, std::memory_order_relaxed);
        if (quarantined) quarantines.fetch_add (1, std::memory_order_relaxed);
        events.fetch_add (1, std::memory_order_release);
    }

    static bool scrub (float* samples, int frames, float limit, bool fadeOnFault = false) noexcept
    {
        bool bad = false;
        for (int i = 0; i < frames; ++i)
        {
            const float sample = samples[i];
            const bool valid = std::isfinite (sample);
            if (!valid && fadeOnFault)
            {
                const int start = std::max (0, i - 16), count = i - start;
                for (int j = start; j < i; ++j) samples[j] *= float (i - j) / float (count + 1);
                std::fill (samples + i, samples + frames, 0.0f);
                return true;
            }
            bad |= !valid;
            samples[i] = valid ? clampf (sample, -limit, limit) : 0.0f;
        }
        return bad;
    }
};

struct Ctx
{
    int   n = 0;
    float sr = 48000.0f;
    int   voice = 0;
    const VoiceInfo*  vi = nullptr;
    const GlobalInfo* gi = nullptr;
    bool perVoice = true;          // false for nodes in the pre / post (global) domain
    NumericalFaults* numericalFaults = nullptr;
    int numericalOrigin = 0;
};

// generic extra data (partials, samples, tables, step values...)
struct ExtraData
{
    std::map<std::string, std::vector<float>> arrays;
    std::map<std::string, std::string>        strings;
    bool empty() const { return arrays.empty() && strings.empty(); }
};

//------------------------------------------------------------------------------
class Node;
class Patch;
// v16.8 generic mod inputs: while a module runs, the offsets of its connected knob inputs (this thread only)
struct ModTls { bool active = false; int count = 0; int param[24] {}; float off[24] {}; };
inline thread_local ModTls tlsMod;
// Sample-by-sample execution (feedback loops, oversampled Macros) runs a module on slices of the block. The slice
// of the parameter ramp is kept per thread (it used to be written into the module, which several voice threads
// share: a data race, and voices could pick up each other's ramp). Only the module named here uses the slice.
struct SubSpanTls { const void* node = nullptr; float t0 = 0.0f, t1 = 1.0f; };
inline thread_local SubSpanTls tlsSpan;
// Opt-in bench instrumentation, scoped to a single node and parameter.
struct ParameterReadProbe { const void* node = nullptr; int param = -1; uint64_t raw = 0, smooth = 0; };
inline thread_local ParameterReadProbe* tlsParameterProbe = nullptr;

struct UniCore;                                   // per-oscillator unison (SGUnison.cpp)
void destroyUnison (UniCore*) noexcept;
bool unisonActive (const UniCore&) noexcept;
void runUnison (UniCore&, const Ctx&, const float* const* in, float* const* out);
void unisonNoteOn (UniCore&, int voice, const VoiceInfo&);
void unisonBlock (UniCore&, float coeff, const GlobalInfo&);

class Node
{
public:
    explicit Node (const NodeSpec& s) : spec (s)
    {
        const size_t np = s.params.size();
        params = std::make_unique<std::atomic<float>[]> (std::max<size_t> (np, 1));
        smPrev.assign (np, 0.0f); smNow.assign (np, 0.0f); smBlockPrev.assign (np, 0.0f); smBlockNow.assign (np, 0.0f); parameterRamps.resize (np);
        for (size_t i = 0; i < np; ++i) { params[i].store (s.params[i].defV); smPrev[i] = smNow[i] = s.params[i].defV; parameterRamps[i].snap (s.params[i].defV); }
        for (auto& o : outLevel) o.store (0.0f);
        if (s.cat == Category::FX && !s.outs.empty() && s.outs[0].type == SigType::Audio) fxAudio = std::make_unique<FloatRing>(2048);
        allocInputState (s.ins.size());
        for (size_t i = 0; i < np; ++i) if (s.params[i].name == "Uni Voices") pUniVoices = (int) i;
        for (size_t i = 0; i < s.ins.size(); ++i) if (s.ins[i].autoMod && s.ins[i].param >= 0) autoModPorts.push_back ((int) i);
    }
    std::vector<int> autoModPorts;                // inputs that move a knob (generic mod inputs)

    // ---- input modulation amounts (attenuverter on each input; scales the cables, not the knob)
    float inAmount (int p) const noexcept { return p >= 0 && p < numInState ? inAmt[(size_t) p].load (std::memory_order_relaxed) : 1.0f; }
    bool  inAmountUsed (int p) const noexcept { return p >= 0 && p < numInState && inAmtUsed[(size_t) p]; }
    void  setInAmount (int p, float a) noexcept
    {
        if (p < 0 || p >= numInState) return;
        inAmt[(size_t) p].store (clampf (a, -4.0f, 4.0f), std::memory_order_relaxed);
        inAmtUsed[(size_t) p] = true;
    }
    // per-voice value of knob-linked inputs (UI draws one dot per playing voice on the knob)
    void recordVoiceMod (int p, int v, float value, int stamp) noexcept
    {
        if (p < 0 || p >= numInState || v < 0 || v >= kMaxVoices) return;
        const size_t k = (size_t) p * kMaxVoices + (size_t) v;
        voiceMod[k].store (value, std::memory_order_relaxed);
        voiceModStamp[k].store (stamp, std::memory_order_relaxed);
    }
    float voiceModValue (int p, int v) const noexcept { return voiceMod[(size_t) p * kMaxVoices + (size_t) v].load (std::memory_order_relaxed); }
    int   voiceModStampOf (int p, int v) const noexcept { return voiceModStamp[(size_t) p * kMaxVoices + (size_t) v].load (std::memory_order_relaxed); }
    int   numInputStates() const noexcept { return numInState; }
    void  allocInputState (size_t nIn)
    {
        numInState = (int) nIn;
        const size_t m = std::max<size_t> (nIn, 1);
        inAmt = std::make_unique<std::atomic<float>[]> (m);
        inAmtUsed.assign (m, false);
        voiceMod = std::make_unique<std::atomic<float>[]> (m * kMaxVoices);
        voiceModStamp = std::make_unique<std::atomic<int>[]> (m * kMaxVoices);
        for (size_t i = 0; i < m; ++i) inAmt[i].store (1.0f);
        for (size_t i = 0; i < m * kMaxVoices; ++i) { voiceMod[i].store (0.0f); voiceModStamp[i].store (-1000); }
    }
    virtual ~Node() { if (UniCore* u = uni.load()) destroyUnison (u); }

    const NodeSpec& spec;

    // ---- parameters (any thread)
    float p (int i) const noexcept
    {
        if (tlsParameterProbe && tlsParameterProbe->node == this && tlsParameterProbe->param == i) ++tlsParameterProbe->raw;
        const float v = params[(size_t) i].load (std::memory_order_relaxed);
        return tlsMod.active ? modApply (i, v) : v;
    }
    float modApply (int i, float v) const noexcept
    {
        for (int k = 0; k < tlsMod.count; ++k)
            if (tlsMod.param[k] == i)
            {
                const auto& ps = spec.params[(size_t) i];
                const float sum = v + tlsMod.off[k];
                if (ps.unrestricted) return std::isfinite (sum) ? sum : v;
                return clampf (sum, std::min (ps.minV, ps.maxV), std::max (ps.minV, ps.maxV));
            }
        return v;
    }
    int   pi (int i) const noexcept { return (int) std::lround (p (i)); }
    void  setParam (int i, float v) noexcept
    {
        if (i < 0 || i >= numParams() || ! std::isfinite (v)) return;
        const auto& ps = spec.params[(size_t) i];
        if (!ps.unrestricted) v = clampf (v, std::min (ps.minV, ps.maxV), std::max (ps.minV, ps.maxV));
        if (ps.isInt || ps.isChoice()) v = std::round (v);
        params[(size_t) i].store (v, std::memory_order_relaxed);
    }
    int numParams() const noexcept { return (int) spec.params.size(); }

    // smoothed parameter ramp (computed once per block by engine)
    float smoothStart (int i) const noexcept
    {
        if (tlsParameterProbe && tlsParameterProbe->node == this && tlsParameterProbe->param == i) ++tlsParameterProbe->smooth;
        float v = smPrev[(size_t) i];
        if (tlsSpan.node == this) v += (smNow[(size_t) i] - v) * tlsSpan.t0;
        return tlsMod.active ? modApply (i, v) : v;
    }
    float smoothEnd (int i) const noexcept
    {
        if (tlsParameterProbe && tlsParameterProbe->node == this && tlsParameterProbe->param == i) ++tlsParameterProbe->smooth;
        float v = smNow[(size_t) i];
        if (tlsSpan.node == this) v = smPrev[(size_t) i] + (v - smPrev[(size_t) i]) * tlsSpan.t1;
        return tlsMod.active ? modApply (i, v) : v;
    }
    void  updateSmoothing (float coeff) noexcept
    {
        for (size_t i = 0; i < smNow.size(); ++i)
        {
            smPrev[i] = smNow[i];
            const float t = p ((int) i);
            if (spec.params[i].bypassGlobalSmoothing()) { smNow[i] = t; continue; }
            float v = smNow[i] + (t - smNow[i]) * coeff;
            if (std::abs (t - v) < 1.0e-5f * (1.0f + std::abs (t))) v = t;
            smNow[i] = v;
        }
    }
    void snapSmoothing() noexcept { for (size_t i = 0; i < smNow.size(); ++i) { smPrev[i] = smNow[i] = params[i].load (std::memory_order_relaxed); parameterRamps[i].snap (smNow[i]); } }
    void advanceParameterRamps (const GlobalInfo& g) noexcept
    {
        rampBlockSize = std::max (1, g.blockSize);
        for (size_t i = 0; i < parameterRamps.size(); ++i) {
            auto& r = parameterRamps[i];
            r.advance (params[i].load (std::memory_order_relaxed), g.sampleRate, rampBlockSize, spec.params[i].bypassGlobalSmoothing());
            smPrev[i] = (float) r.blockStart; smNow[i] = (float) r.current;
        }
    }
    float smoothSample (int i, int sample, int spanSize) const noexcept
    {
        if (tlsParameterProbe && tlsParameterProbe->node == this && tlsParameterProbe->param == i) ++tlsParameterProbe->smooth;
        double pos = sample;
        if (tlsSpan.node == this) pos = (tlsSpan.t0 + (tlsSpan.t1-tlsSpan.t0)*double(sample)/std::max(1,spanSize))*rampBlockSize;
        const float v = (float) parameterRamps[(size_t)i].at(pos);
        return tlsMod.active ? modApply(i,v) : v;
    }
    void fillSmoothSamples (int i, float* dst, int n, double first = 0) const noexcept
    {
        if (tlsParameterProbe && tlsParameterProbe->node == this && tlsParameterProbe->param == i) ++tlsParameterProbe->smooth;
        double stride = 1;
        if (tlsSpan.node == this) { stride = (tlsSpan.t1-tlsSpan.t0)*rampBlockSize/std::max(1,n); first = tlsSpan.t0*rampBlockSize + first*stride; }
        ramp::fill(parameterRamps[(size_t)i], dst, n, first, stride);
        if (tlsMod.active) for (int k=0;k<n;++k) dst[k]=modApply(i,dst[k]);
    }
    // sample-by-sample execution (1-sample feedback loops, oversampled Macros): the block's parameter
    // ramp is split into sub-spans, so a module called with n = 1 still glides smoothly
    void beginSubSpans() noexcept {}
    void setSubSpan (float t0, float t1) noexcept { tlsSpan.node = this; tlsSpan.t0 = t0; tlsSpan.t1 = t1; }
    void endSubSpans() noexcept { if (tlsSpan.node == this) tlsSpan.node = nullptr; }

    // ---- lifecycle
    virtual void prepare (float sampleRate) { sr = sampleRate; faultStrikes.fill (0); }   // UI/message thread
    virtual size_t safetyMemoryBytes (int /*voices*/, float /*sampleRate*/) const noexcept { return 0; }
    virtual void beginBlock (const GlobalInfo&) {}                   // audio thread, single-threaded
    virtual void noteOn (int /*voice*/, const VoiceInfo&) {}         // audio thread, single-threaded
    virtual void process (const Ctx& c, const float* const* in, float* const* out) = 0;

    // ---- per-oscillator unison (modules with the "Uni ..." parameters)
    // N copies of the module, each with its own voices, detuned, spread, blended and phase-offset.
    int pUniVoices = -1;                          // index of "Uni Voices" (-1: no unison section)
    std::atomic<UniCore*> uni { nullptr };        // created on the message thread when first needed
    void unisonMaintain();                        // message thread (compile / UI timer): copies to match the settings
    // v30 fast unison: an oscillator that plays the whole stack itself (one pitch -> frequency per sample, every lane is
    // only a phase + a table read) needs no module copies. 'ratio' = frequency ratio per lane, gains ramp g0 -> g1 over
    // the block, 'phase0' = lane start phases (used when 'reset'). Return false to fall back to the copies.
    virtual bool hasUnisonStack() const noexcept { return false; }
    virtual bool processUnisonStack (const Ctx&, const float* const* /*in*/, float* const* /*out*/, int /*lanes*/, const double* /*ratio*/,
                                     const float* /*g0L*/, const float* /*g0R*/, const float* /*g1L*/, const float* /*g1R*/,
                                     const float* /*phase0*/, bool /*reset*/) { return false; }
    inline void processUni (const Ctx& c, const float* const* in, float* const* out)
    {
        UniCore* u = uni.load (std::memory_order_acquire);
        if (u != nullptr && unisonActive (*u)) runUnison (*u, c, in, out);
        else process (c, in, out);
    }
    void noteOnAll (int v, const VoiceInfo& vi) { noteOn (v, vi); if (UniCore* u = uni.load (std::memory_order_acquire)) unisonNoteOn (*u, v, vi); }
    void blockStart (float coeff, const GlobalInfo& g)
    {
        advanceParameterRamps (g); beginBlock (g);
        if (UniCore* u = uni.load (std::memory_order_acquire)) unisonBlock (*u, coeff, g);
    }

    // ---- bypass (power button on the module): outputs pass the matching inputs through
    // (audio in 1 -> audio out 1 ...), outputs without a matching input are silent.
    // Toggling crossfades over one block, so it never clicks.
    std::atomic<bool> bypassed { false };
    void run (const Ctx& c, const float* const* in, float* const* out)
    {
        if (c.n <= 0) return;
        const bool by = bypassed.load (std::memory_order_relaxed);
        const int v = std::clamp (c.voice, 0, kMaxVoices - 1);
        if (faultStrikes[size_t (v)] >= 3)
        {
            for (size_t port = 0; port < spec.outs.size() * 2; ++port) std::fill_n (out[port], c.n, 0.0f);
            return;
        }
        const bool was = bypassWas[v] != 0;
        bypassWas[v] = by ? 1 : 0;
        if (! by || was != by)
        {
            // generic mod inputs: the knob follows its connected input (value at the end of the block)
            bool mod = false;
            if (! autoModPorts.empty())
            {
                const uint64_t con = connectedIns.load (std::memory_order_relaxed);
                int k = 0;
                for (int pIdx : autoModPorts)
                    if (pIdx < 64 && (con >> pIdx) & 1u && k < 24)
                    {
                        const int prm = spec.ins[(size_t) pIdx].param;
                        tlsMod.param[k] = prm;
                        tlsMod.off[k] = in[(size_t) pIdx * 2][std::max (0, c.n - 1)] - smoothEnd (prm);
                        ++k;
                    }
                if (k > 0) { tlsMod.count = k; tlsMod.active = mod = true; }
            }
            processUni (c, in, out);
            if (mod) { tlsMod.active = false; tlsMod.count = 0; }
        }
        if (! by && ! was) { sanitizeOutputs (c, out); return; }
        const int nIn = (int) spec.ins.size(), nOut = (int) spec.outs.size();
        for (int o = 0; o < nOut; ++o)
        {
            // the o-th output of a type takes the o-th input of the same type
            int src = -1, rank = 0;
            for (int q = 0; q < o; ++q) rank += spec.outs[(size_t) q].type == spec.outs[(size_t) o].type;
            for (int k = 0, seen = 0; k < nIn; ++k)
                if (spec.ins[(size_t) k].type == spec.outs[(size_t) o].type && ! spec.ins[(size_t) k].autoMod) { if (seen++ == rank) { src = k; break; } }
            for (int ch = 0; ch < 2; ++ch)
            {
                float* y = out[o * 2 + ch];
                const float* x = src >= 0 ? in[src * 2 + ch] : nullptr;
                if (was == by)          { if (x) std::copy (x, x + c.n, y); else std::fill (y, y + c.n, 0.0f); continue; }
                const float inv = 1.0f / (float) std::max (1, c.n);
                for (int i = 0; i < c.n; ++i)
                {
                    const float g = (float) (i + 1) * inv, w = by ? g : 1.0f - g;     // weight of the dry input
                    y[i] = y[i] * (1.0f - w) + (x ? x[i] : 0.0f) * w;
                }
            }
        }
        sanitizeOutputs (c, out);
    }
    std::unique_ptr<FloatRing> fxAudio;
    void sanitizeOutputs (const Ctx& c, float* const* out) const noexcept
    {
        bool bad = false;
        for (size_t port = 0; port < spec.outs.size() * 2; ++port)
            bad |= NumericalFaults::scrub (out[port], c.n, 1.0e6f, spec.outs[port / 2].type == SigType::Audio);
        if (bad) reportOutputFault (c);
        if (fxAudio && c.voice == 0) fxAudio->write(out[0], c.n);
    }
    void reportOutputFault (const Ctx& c) const noexcept
    {
        auto& strikes = faultStrikes[size_t (std::clamp (c.voice, 0, kMaxVoices - 1))];
        if (strikes < 3)
        {
            ++strikes;
            if (c.numericalFaults) c.numericalFaults->report (c.numericalOrigin, strikes == 3);
        }
    }
    virtual void postProcess (const Ctx&, const float* const* /*in*/) {}   // for breaksCycle nodes
    virtual void collectGarbage() {}                                  // UI thread
    // v18: a Spectral Macro receives the modules inside it as a sub-patch (message thread, at compile time)
    virtual bool setInnerPatch (Patch&, double /*sampleRate*/, std::string& /*err*/) { return false; }
    virtual float latencySamples() const { return 0.0f; }
    // v18: how long the output may stay silent after the input went silent before the engine may put this
    // effect to sleep (delays: their longest time - otherwise an echo that has not arrived yet is lost)
    virtual float silentTailSeconds() const noexcept { return 0.0f; }
    virtual const FloatRing* displayRing() const { return nullptr; }   // scope-style nodes
    virtual const FloatRing* displayRingN (int i) const { return i == 0 ? displayRing() : nullptr; }   // v19: multi-trace displays
    virtual bool interceptsHostNotes() const { return false; }          // seq/arp: host keys don't trigger voices directly
    virtual bool setDynamicPorts (std::vector<PortSpec>, std::vector<PortSpec>) { return false; }   // Macro containers (UI thread)
    // the compiler tells each module how many voices it will run (message thread, grow only);
    // modules with big per-voice buffers (delays, reverbs, granular) allocate only those
    void setVoiceReserve (int n) { voiceReserve = std::clamp (n, 1, kMaxVoices); reserveVoices (voiceReserve); }
    virtual void reserveVoices (int) {}
    int voiceReserve = 1;

    // ---- extra data (UI thread)
    virtual void saveExtra (ExtraData&) const {}
    virtual void loadExtra (const ExtraData&) {}

    // ---- diagnostics
    std::atomic<float> outLevel[8];
    std::atomic<float> avgNs { 0.0f };
    std::atomic<int64_t> nsAccum { 0 };
    std::atomic<float> displayValue { 0.0f };   // for readout-style nodes (written by the node only)
    struct DynamicsMeter { float input = 0.0f, output = 0.0f, gain = 0.0f; };
    virtual DynamicsMeter dynamicsMeter() const noexcept { return {}; }
    std::atomic<float> lastOut { 0.0f };
    std::atomic<uint64_t> connectedIns { 0 };    // bit i: input i has a cable (set at compile; growing input banks)        // last sample of output 1 (engine, every 4th block: UI change detection)
    float sr = 48000.0f;
    float preparedSr = 0.0f;

protected:
    std::unique_ptr<std::atomic<float>[]> params;
    std::vector<float> smPrev, smNow, smBlockPrev, smBlockNow;
    std::vector<ParameterRamp> parameterRamps;
    int rampBlockSize = 1;
private:
    int numInState = 0;
    std::unique_ptr<std::atomic<float>[]> inAmt;
    std::vector<bool> inAmtUsed;
    std::unique_ptr<std::atomic<float>[]> voiceMod;
    std::unique_ptr<std::atomic<int>[]> voiceModStamp;
    uint8_t bypassWas[kMaxVoices] {};
    mutable std::array<uint8_t, kMaxVoices> faultStrikes {};
};

// Capability used by oscillator editors to send a drawn waveform to compatible nodes.
// v33: modules that detect pitch (Tuner, Pitch Follower) expose their latest reading to the UI
class PitchReadout
{
public:
    virtual ~PitchReadout() = default;
    virtual float uiHz() const noexcept = 0;            // last voiced pitch in Hz (0 = none yet)
    virtual float uiClarity() const noexcept = 0;       // 0..1
    virtual bool uiVoiced() const noexcept = 0;         // currently detecting a pitch
};

class DrawnWaveTarget
{
public:
    virtual ~DrawnWaveTarget() = default;
    virtual void setDrawnCycle (const std::vector<float>& cycle) = 0;
};

// per-voice state allocated on demand: slots never move, so growing is safe while the audio thread runs
template <class S>
struct VoiceSlots
{
    std::array<std::atomic<S*>, kMaxVoices> ptr {};
    std::vector<std::unique_ptr<S>> owned;
    void clear() { for (auto& x : ptr) x.store (nullptr); owned.clear(); }
    template <class Init> void ensure (int n, Init&& init)
    {
        n = std::clamp (n, 1, kMaxVoices);
        for (int v = 0; v < n; ++v)
            if (ptr[(size_t) v].load (std::memory_order_acquire) == nullptr)
            {
                auto u = std::make_unique<S>();
                init (*u, v);
                ptr[(size_t) v].store (u.get(), std::memory_order_release);
                owned.push_back (std::move (u));
            }
    }
    S* get (int v) const noexcept { return v >= 0 && v < kMaxVoices ? ptr[(size_t) v].load (std::memory_order_acquire) : nullptr; }
};

// helper for writing stereo outputs from mono
inline void copyToRight (float* const* out, int port, int n) noexcept
{
    std::memcpy (out[port * 2 + 1], out[port * 2], sizeof (float) * (size_t) n);
}

//------------------------------------------------------------------------------
struct NodeType
{
    std::string universalFamily, nativeEngine;
    NodeSpec spec;
    std::function<std::unique_ptr<Node> (const NodeSpec&)> make;
};

class Registry
{
public:
    static Registry& get();
    void add (NodeSpec s, std::function<std::unique_ptr<Node> (const NodeSpec&)> f)
    {
        // Explicit allowlist: never unlock native FX, oscillators, filters or structural controls.
        if (s.cat == Category::Math || s.cat == Category::Logic)
            for (auto& p : s.params)
            {
                const auto& id = s.id; const auto& n = p.name;
                const bool operand =
                    ((id == "add" || id == "sub" || id == "mul" || id == "div" || id == "min" || id == "max" || id == "pow" || id == "mod" || id == "cmp_gt" || id == "cmp_lt") && n == "B") ||
                    (id == "constant" && n == "Value") ||
                    ((id == "map" || id == "range" || id == "clamp") && (n == "Scale" || n == "Offset" || n == "Min" || n == "Max")) ||
                    ((id == "arith" || id == "tri_math") && (n == "A" || n == "B" || n == "C")) ||
                    (id == "remap" && (n == "In Lo" || n == "In Hi" || n == "Out Lo" || n == "Out Hi")) ||
                    ((id == "integrator" || id == "differentiator") && n == "Gain") ||
                    (id == "edge_detect" && n == "Threshold") ||
                    (id == "schmitt" && (n == "High" || n == "Low")) ||
                    (id == "polynomial" && n.size() == 2 && n[0] == 'c' && n[1] >= '0' && n[1] <= '7');
                p.unrestricted = operand && !p.isInt && !p.isChoice();
            }
        // v29.23 safety: every resonance control (any module: filters, synth filters, FX filters) is limited to 80 % of its
        // old range - knob, automation and modulation alike - so no filter can self-oscillate / run away into a howl
        for (auto& p : s.params)
        {
            if (p.isChoice() || p.isInt) continue;
            std::string n = p.name; for (auto& ch : n) ch = (char) std::tolower ((unsigned char) ch);
            const bool filterQ = s.cat == Category::Filter && (n == "q" || (s.id == "comb" && n == "feedback")) && s.id != "eq_band" && s.id != "dyn_eq";
            if (n.find ("reso") == std::string::npos && n.find ("emphasis") == std::string::npos && ! filterQ) continue;
            if (p.minV < 0.0f && p.maxV > 0.0f && n == "feedback")
            {   // a bipolar feedback: +-80 %
                p.maxV *= 0.8f; p.minV *= 0.8f; p.hardMax = p.maxV; p.defV = std::clamp (p.defV, p.minV, p.maxV); continue;
            }
            const float top = p.minV + 0.8f * (p.maxV - p.minV);
            p.maxV = top; p.hardMax = top; p.defV = std::min (p.defV, top);
        }
        // every oscillator-type pitch control moves in whole semitones (Fine / cents stay continuous)
        const bool sound = s.cat == Category::Osc || s.cat == Category::Spectral || s.cat == Category::Granular || s.id == "meta_mod";
        if (sound)
            for (auto& p : s.params)
            {
                if (p.unit != "st" || p.isInt || p.isChoice()) continue;
                const auto& n = p.name;
                const auto ends = [&n] (const char* suf) { const std::string x (suf); return n.size() >= x.size() && n.compare (n.size() - x.size(), x.size(), x) == 0; };
                if (ends ("Tune") || ends ("Semi") || n == "Pitch") { p.isInt = true; p.defV = std::round (p.defV); }
            }
        // Output level on a sound source is gain, not a normalized blend. Let
        // oscillator and spectral sources go above unity; the downstream signal
        // path is floating point and dedicated Gain / limiter modules remain available.
        // Keep normalized controls (VCA, Mix, modulation depth, etc.) bounded.
        if (s.cat == Category::Osc || s.cat == Category::Spectral || s.cat == Category::Granular)
            for (auto& p : s.params)
                if (p.name == "Level" && ! p.isChoice() && ! p.isInt && p.minV == 0.0f && p.maxV == 1.0f)
                    p.maxV = 4.0f;
        // Every pitched oscillator gets the same unison / detune section,
        // even when its Pitch input is not the first port. Appended so older
        // patches keep their parameter indices.
        bool hasPitchInput = false;
        for (const auto& port : s.ins)
            if (port.type == SigType::Pitch && port.name == "Pitch") { hasPitchInput = true; break; }
        if ((s.cat == Category::Osc || s.cat == Category::Spectral) && hasPitchInput
            && s.id != "melodya" && s.id != "sampler" && s.id != "resynth" && s.id != "resynth_x" && s.id != "granular")
        {
            s.params.push_back (prmInt ("Uni Voices", 1, kMaxUnisonVoices, 1));
            s.params.push_back (prm ("Uni Detune", 0, 200, 25, "ct", 0.6f));
            s.params.push_back (choice ("Uni Mode", { "Linear", "Dense Center", "Supersaw", "Analog Random" }, 0));
            s.params.push_back (prm ("Uni Spread", 0, 1, 0.75f));
            s.params.push_back (prm ("Uni Blend", 0, 1, 0.6f));
            s.params.push_back (prm ("Uni Phase", 0, 1, 1.0f));
            s.params.push_back (prm ("Uni Drift", 0, 1, 0.0f));
        }
        // Universal Octave / Semi / Cents for every pitched generator (an input named Pitch that follows the note and
        // an audio output). Existing tuning parameters are reused (the module keeps processing them); missing ones are
        // appended (older patches keep their indices, default 0 = unchanged sound) and applied by the engine to the
        // note pitch. Custom Script / C++ modules declare their own parameters.
        {
            int pitchPort = -1;
            for (int i = 0; i < (int) s.ins.size(); ++i)
                if (s.ins[(size_t) i].type == SigType::Pitch && s.ins[(size_t) i].name == "Pitch" && s.ins[(size_t) i].def == DefSrc::NotePitch) { pitchPort = i; break; }
            bool audioOut = false; for (const auto& o : s.outs) audioOut |= o.type == SigType::Audio;
            static const char* noTune[] = { "script", "cpp_code", "group", "group_in", "group_out", "vst_plugin", "lab_graph", "lab_oscillator_voice", "graph_region", "equation" };
            // only sound sources (oscillators, spectral / granular / phase generators): filters, FX and shapers also follow the
            // note pitch (key tracking) but must not get oscillator tuning controls
            bool tunable = pitchPort >= 0 && audioOut && ! s.midiNode
                           && (s.cat == Category::Osc || s.cat == Category::Spectral || s.cat == Category::Granular || s.cat == Category::Phase);
            for (auto* id : noTune) if (s.id == id) tunable = false;
            if (tunable)
            {
                // existing tuning controls are matched by name (case-insensitive) and unit; a module that already has
                // any of them keeps only its own controls - nothing is appended, so no control is shown twice
                const auto findParam = [&] (std::initializer_list<const char*> names, std::initializer_list<const char*> units) -> int
                {
                    for (auto* nm : names)
                        for (int i = 0; i < (int) s.params.size(); ++i)
                        {
                            const auto& ps = s.params[(size_t) i];
                            if (ps.isChoice() || ps.minV >= 0.0f) continue;
                            const std::string want (nm);
                            if (ps.name.size() != want.size()
                                || ! std::equal (ps.name.begin(), ps.name.end(), want.begin(), [] (char a, char b) { return std::tolower ((unsigned char) a) == std::tolower ((unsigned char) b); }))
                                continue;
                            for (auto* u : units) if (ps.unit == u) return i;
                        }
                    return -1;
                };
                s.tunePitchPort = pitchPort;
                s.tuneOct  = findParam ({ "Octave", "Oct" }, { "", "oct" });
                s.tuneSemi = findParam ({ "Semi", "Semitones", "Tune", "Coarse", "Coarse Tune", "Osc Tune", "Transpose", "Pitch" }, { "st", "" });
                s.tuneCents = findParam ({ "Cents", "Fine", "Fine Tune" }, { "ct", "cents", "" });
                // every sound source gets the full Octave / Semitones / Cents set: what the module lacks is appended
                // (older patches keep their indices; default 0 = unchanged sound) and applied by the engine
                if (s.tuneOct < 0)   { s.params.push_back (prmInt ("Octave", -4, 4, 0)); s.tuneOct = (int) s.params.size() - 1; s.tuneEngine |= 1; }
                if (s.tuneSemi < 0)  { s.params.push_back (prmInt ("Semi", -12, 12, 0)); s.tuneSemi = (int) s.params.size() - 1; s.tuneEngine |= 2; }
                if (s.tuneCents < 0) { s.params.push_back (prm ("Cents", -100, 100, 0, "ct")); s.tuneCents = (int) s.params.size() - 1; s.tuneEngine |= 4; }
                // one naming everywhere on the faces, whatever the module calls them internally
                s.params[(size_t) s.tuneOct].label = "Octave";
                s.params[(size_t) s.tuneSemi].label = "Semitones";
                s.params[(size_t) s.tuneCents].label = "Cents";
            }
        }
        // v16.8: every continuous knob without an input gets a mod input (hidden on the grid until used or expanded;
        // a cable dropped on the knob connects to it). Appended last: existing cables keep their port numbers.
        static const char* noMod[] = { "script", "cpp_code", "group", "group_in", "group_out", "audio_out", "audio_in", "sidechain_in", "note_in",
                                       "macro", "transport", "scope", "readout", "voice_stack", "midi_out", "mpe", "vst_plugin", "feedback", "constant",
                                       "spectral_macro", "oversample", "fft_bins_in", "fft_bins_out" };
        bool modOk = s.growFrom < 0 && ! s.isAudioOut;
        for (auto* id : noMod) if (s.id == id) modOk = false;
        if (modOk)
            for (int i = 0; i < (int) s.params.size() && s.ins.size() < 64; ++i)
            {
                const auto& ps = s.params[(size_t) i];
                if (ps.isChoice() || ps.isInt || ps.name == "Unused" || ps.name.rfind ("Unused", 0) == 0) continue;
                bool linked = false; for (auto& in : s.ins) linked |= in.param == i;
                if (linked) continue;
                std::string nm = ps.name;
                for (auto& in : s.ins) if (in.name == nm) { nm += " Mod"; break; }
                PortSpec pt; pt.name = nm; pt.type = SigType::Mod; pt.param = i; pt.mode = InMode::Add; pt.autoMod = true;
                s.ins.push_back (pt);
            }
        if ((s.tuneEngine & 4) != 0)
            for (int i = 0; i < (int) s.ins.size(); ++i) if (s.ins[(size_t) i].param == s.tuneCents && s.ins[(size_t) i].autoMod) s.tuneCentsPort = i;
        // Living Curves: append AFTER legacy auto-mod ports to preserve cable indices.
        if (s.id == "lfo" || s.id == "mseg" || s.id == "waveshaper")
            for (int slot = 0; slot < 4; ++slot)
            {
                const auto prefix = std::string ("Curve ") + std::to_string (slot + 1) + " ";
                s.params.push_back (prmInt (prefix + "Point", 0, 72, 0));
                for (const char* axis : { "X", "Y", "Tension" })
                {
                    const int index = (int) s.params.size();
                    s.params.push_back (prm (prefix + axis, -1, 1, 0));
                    s.ins.push_back (pin (prefix + axis, SigType::Mod, index));
                }
            }
        auto t = std::make_unique<NodeType>();
        t->spec = std::move (s); t->make = std::move (f);
        types.push_back (std::move (t));
    }
    // Browser aliases use the original factory AND original spec: native editors,
    // tuning, unison and DSP keep their original identity and parameter indices.
    void addUniversalFamilies()
    {
        struct Family { Category cat; const char* id; const char* name; const char* initial; };
        const Family families[] = {
            { Category::Filter, "universal_filter", "Universal Filter", "svf" },
            { Category::Shaper, "universal_distortion_all", "Universal Distortion", "distortion" },
            { Category::Osc, "universal_osc", "Universal OSC", "saw" },
            { Category::Spectral, "universal_spectra", "Universal Spectra", "spectral_osc" }
        };
        std::vector<const NodeType*> originals;
        for (const auto& t : types) originals.push_back (t.get());
        for (const auto& family : families)
        {
            for (const auto* native : originals)
            {
                if (native->spec.cat != family.cat || native->spec.hidden || native->spec.id == "universal_distortion") continue;
                const bool initial = native->spec.id == family.initial;
                auto alias = std::make_unique<NodeType>();
                alias->universalFamily = family.id;
                alias->nativeEngine = native->spec.id;
                alias->spec = native->spec;
                alias->spec.id = initial ? family.id : std::string (family.id) + "__" + native->spec.id;
                alias->spec.name = initial ? family.name : native->spec.name;
                alias->spec.hidden = !initial;
                alias->spec.help = "Right-click the module > Synthesis / DSP engine to select a native algorithm. " + native->spec.help;
                alias->make = [native] (const NodeSpec&) { return native->make (native->spec); };
                if (initial) types.insert (types.begin(), std::move (alias));
                else types.push_back (std::move (alias));
            }
        }
    }
    const NodeType* find (const std::string& id) const
    {
        for (auto& t : types) if (t->spec.id == id) return t.get();
        return nullptr;
    }
    const std::vector<std::unique_ptr<NodeType>>& all() const { return types; }
    std::unique_ptr<Node> create (const std::string& id) const
    {
        if (auto* t = find (id)) return t->make (t->spec);
        return nullptr;
    }
private:
    std::vector<std::unique_ptr<NodeType>> types;
};

template <class T>
inline void reg (Registry& r, NodeSpec s)
{
    r.add (std::move (s), [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new T (sp)); });
}

// module registration entry points (one per module source file)
void registerIOModules (Registry&);
void registerMathModules (Registry&);
void registerModModules (Registry&);
void registerOscModules (Registry&);
void registerSpectralModules (Registry&);
void registerFFTModules (Registry&);          // v16.9
void registerResynthXModules (Registry&);     // v16.9
void registerGranularModules (Registry&);
void registerFilterModules (Registry&);
void registerFXModules (Registry&);
void registerExtModules (Registry&);
void registerSeqModules (Registry&);
void registerV4Modules (Registry&);
void registerV5Modules (Registry&);
void registerV8Modules (Registry&);
void registerCppModules (Registry&);
void registerResonatorModules (Registry&);
void registerV16Modules (Registry&);
void registerCore6Modules (Registry&);
void registerV27Modules (Registry&);          // v27: ADAA Warp Osc
void registerV33Modules (Registry&);
void registerGraphModules (Registry&);        // DSP Lab: graph_region (SGModulesGraph.cpp, compiled in SGEngine.cpp)
void registerV44Modules (Registry&);          // v44: Neural Net, XYZH (defined in SGModulesV44.cpp, compiled in SGEngine.cpp)          // v33: note tools (arp, chord, strum, humanize), pitch follower, tuner
void registerMatrix10Modules (Registry&);     // Matrix 10 (SGModulesMatrix10.cpp, compiled in SGEngine.cpp)
void registerV24Modules (Registry&);          // v24: Phase Shaper, Feedback FM, Loop Osc, Chaos Osc, Wave Terrain, Scanned, Pulsar
void registerV23Modules (Registry&);          // v23: Pitch Shifter, Formant Shifter, Band Split, Band Merge
void registerV22Modules (Registry&);          // v22: Shape Filter, Reverser, AM / RM, Stutter, Mangler
void registerV17Modules (Registry&);
void registerV18Modules (Registry&);
void registerV19Modules (Registry&);        // v19: linear-phase EQ, swing, allpass delay, displays
int shapeFilterLane (const Node&, int voice);                     // v22: oversampling lane playing (0 = 1x .. 3 = 8x, -1 = none)
int manglerFx (const Node&, int voice);                           // v22: Mangler effect playing (0 = none)
float linearPhaseEqGain (const Node&, float hz, float sampleRate);   // v19: the Linear Phase EQ curve (displays / tests)        // v18: FFT domain, analog filters, delays, rhythm, analysis, wireless        // v17: MIDI CC / program / ctrl out, shared tables


// v29.6 automatic level compensation for processors whose settings change the loudness (frequency / pitch / formant
// shifting): the output's slow RMS follows the input's, so moving a knob in real time keeps the level. Bounded to
// +-12 dB, frozen while the input is near silence (tails and gaps keep their natural decay). Per voice, no allocation.
struct LevelMatch
{
    float inPow = 0.0f, outPow = 0.0f, gain = 1.0f;
    // in / out: stereo pairs of the module's main port. extra: further outputs that get the same gain (may be null)
    void process (const float* inL, const float* inR, float* outL, float* outR, int n, float sr, bool on,
                  float* const* extra = nullptr, int numExtra = 0, float userGain = 1.0f) noexcept
    {
        if (! on || n <= 0) { gain = 1.0f; return; }
        const float a = 1.0f - std::exp (-1.0f / (0.30f * std::max (1000.0f, sr)));   // ~300 ms power average
        const float g0 = gain;
        float gTarget = gain;
        for (int i = 0; i < n; ++i)
        {
            const float xi = 0.5f * (inL[i] * inL[i] + inR[i] * inR[i]);
            const float yo = 0.5f * (outL[i] * outL[i] + outR[i] * outR[i]);
            inPow += (xi - inPow) * a; outPow += (yo - outPow) * a;
        }
        if (inPow > 1.0e-7f && outPow > 1.0e-10f)                                        // above about -70 dBFS
            gTarget = std::clamp (std::sqrt (inPow / outPow) * userGain, 0.25f, 4.0f);   // userGain: a deliberate output gain is kept
        if (! std::isfinite (gTarget)) gTarget = 1.0f;
        // glide to the new gain across the block (no zipper), with a further ~50 ms smoothing between blocks
        const float k = 1.0f - std::exp (-(float) n / (0.05f * std::max (1000.0f, sr)));
        gain = g0 + (gTarget - g0) * k;
        const float inv = 1.0f / (float) n;
        for (int i = 0; i < n; ++i)
        {
            const float g = g0 + (gain - g0) * (float) (i + 1) * inv;
            outL[i] *= g; outR[i] *= g;
            for (int e = 0; e < numExtra; ++e) if (extra[e]) extra[e][i] *= g;
        }
    }
};
} // namespace sg
