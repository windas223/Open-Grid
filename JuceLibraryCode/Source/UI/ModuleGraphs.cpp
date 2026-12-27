// =============================================================================
//  Spectra Grid - graphical module editors
// =============================================================================
#include "ModuleGraphs.h"
#include "../Core/SGPanelFFT.h"
#include "../Core/SGCore.h"
#include "../Core/SGBeyondPhysics.h"
#include "../Core/SGCurve.h"
#include "../Core/SGPolyADAA.h"
#include "../Core/SGFXPro.h"
#include <bit>
#include <atomic>
#include <unordered_map>
#include <complex>
#include <functional>
#include <cstring>

namespace sgui::graphs
{
//==============================================================================
// Module tables: graph + simplified face
namespace
{
struct Entry { GraphDef g; FaceDef f; };

GraphDef G (Kind k, int px, int py, std::vector<int> owned, Axis ax = Axis::Norm, Axis ay = Axis::Norm)
{ GraphDef g; g.kind = k; g.px = px; g.py = py; g.owned = std::move (owned); g.ax = ax; g.ay = ay; return g; }
FaceDef F (std::vector<int> knobs, std::vector<int> choices = {}) { FaceDef f; f.knobs = std::move (knobs); f.choices = std::move (choices); f.defined = true; return f; }

const std::unordered_map<std::string, Entry>& table()
{
    static const std::unordered_map<std::string, Entry> t = {
        // oscillators: one cycle of the real output; essentials = Tune + Level
        { "beyond_physics", { G (Kind::Osc, -1, -1, {}), F ({ 3, 4, 5, 7, 10, 18, 22, 2 }, { 23, 24, 25 }) } },
        { "true_black_box", { G (Kind::Osc, -1, -1, {}), F ({ 0, 1, 2, 3, 4, 5, 6, 7 }, { 8 }) } },
        { "sine",        { G (Kind::Osc, -1, -1, {}),                      F ({ 0, 2 }) } },
        { "saw",         { G (Kind::Osc, -1, -1, {}),                      F ({ 0, 2 }) } },
        { "triangle",    { G (Kind::Osc, -1, -1, {}),                      F ({ 0, 2 }) } },
        { "pulse",       { G (Kind::Osc, 4, -1, { 4 }),                    F ({ 0, 2 }) } },
        { "supersaw",    { G (Kind::Osc, 4, 5, { 4, 5 }),                  F ({ 0, 2, 6 }) } },
        { "phase_dist",  { G (Kind::Osc, 6, -1, { 6 }),                    F ({ 0, 2 }, { 4, 5 }) } },
        { "fm_op",       { G (Kind::Osc, 5, 8, { 5, 8 }),                  F ({ 4, 0, 2 }) } },
        { "complex_osc", { G (Kind::Osc, 4, 5, { 4, 5 }),                  F ({ 3, 6, 11, 2 }, { 16 }) } },
        { "wavefolder_osc", { G (Kind::Osc, 4, -1, { 4 }),                F ({ 0, 2, 4, 7 }, { 8 }) } },
        { "noise",       { G (Kind::None, -1, -1, {}),                     F ({ 1 }, { 0 }) } },
        // matrix 10: the face shows the matrix; depth, morph, feedback tame, seed life, level; oversampling + alias guard
        { "matrix10",    { G (Kind::None, -1, -1, {}),                     F ({ 6, 8, 7, 14, 2 }, { 4, 5 }) } },
        // resonator: mallet, stiffness, A decay / damping / hit / tone, coupling, mix; A model + structure
        { "resonator",   { G (Kind::None, -1, -1, {}),                     F ({ 0, 1, 15, 16, 18, 17, 40, 41 }, { 13, 39 }) } },
        // spectral oscillator: its real harmonic spectrum; drag = spectral cutoff (x) and resonance (y)
        { "spectral_osc", { G (Kind::Osc, -1, -1, {}), F ({ 4, 5, 6, 7, 8, 2 }, { 3 }) } },
        // envelopes
        { "adsr",        { G (Kind::ADSR, -1, -1, { 0, 1, 2, 3, 4 }),      F ({}) } },
        { "ad",          { G (Kind::AD, -1, -1, { 0, 1 }),                 F ({}, { 3 }) } },
        { "lfo",         { G (Kind::None, -1, -1, {}),                     F ({ 4, 8 }, { 0, 1 }) } },
        // filters: measured response, drag = cutoff (x) / resonance (y)
        { "svf_cqlf",          { G (Kind::Filter, 0, 1, { 0, 1 }), F ({ 2 }) } },
        { "wdf_rlc",           { G (Kind::Filter, 0, 1, { 0, 1 }), F ({ 2 }) } },
        { "fractal_resonance", { G (Kind::Filter, 0, 1, { 0, 1 }), F ({ 2 }) } },
        { "temporal_morph",    { G (Kind::Filter, 0, 1, { 0, 1 }), F ({ 2 }) } },
        { "phase_dimension",   { G (Kind::Filter, 0, 1, { 0, 1 }), F ({ 2 }) } },
        { "svf",         { G (Kind::Filter, 0, 1, { 0, 1 }, Axis::FreqPitch), F ({ 4, 3 }, { 2 }) } },
        { "ladder",      { G (Kind::Filter, 0, 1, { 0, 1 }, Axis::FreqPitch), F ({ 4 }, { 2 }) } },
        { "onepole",     { G (Kind::Filter, 0, -1, { 0 }, Axis::FreqPitch),   F ({}, { 1 }) } },
        { "comb",        { G (Kind::Filter, -1, 1, { 1 }),                 F ({ 0, 2, 3 }) } },
        { "formant",     { G (Kind::Filter, 0, 2, { 0, 2 }),               F ({ 1, 3 }) } },
        { "eq_band",     { G (Kind::Filter, 1, 3, { 1, 3 }, Axis::FreqHz), F ({ 2 }, { 0 }) } },
        { "allpass",     { G (Kind::None, -1, -1, {}),                     F ({ 0, 1, 2 }) } },
        // shapers: transfer curve
        { "polyadaa",     { G (Kind::Shaper, -1, -1, { 0, 1, 2 }),          F ({}, { 3, 4 }) } },
        { "band_split", { {}, F ({ 1, 2, 3, 4 }, { 0, 5, 9 }) } },
        { "ms_band_split", { {}, F ({ 1, 2, 3 }, { 0, 5, 9 }) } },
        { "universal_distortion", { G (Kind::Shaper, -1, 1, { 1 }), F ({ 4, 3, 2 }, { 0, 5 }) } },
        { "distortion",  { G (Kind::Shaper, -1, 1, { 1 }),                 F ({ 4, 3 }, { 0 }) } },
        { "wavefolder",  { G (Kind::Shaper, 1, 0, { 0, 1 }),               F ({ 2 }, { 4, 3 }) } },
        { "circuit_dist", { G (Kind::Shaper, -1, 1, { 1 }),                F ({ 2, 3, 5, 4 }, { 0, 6 }) } },
        { "bitcrush",    { G (Kind::Shaper, 1, 0, { 0, 1 }),               F ({ 2 }) } },
        { "rectifier",   { G (Kind::Shaper, -1, -1, {}),                   F ({}, { 0, 1 }) } },
        // level
        { "vca",         { G (Kind::Level, 0, -1, { 0 }),                  F ({}) } },
        { "gain",        { G (Kind::Level, 0, -1, { 0 }),                  F ({}) } },
        // effects
        { "delay",       { G (Kind::Delay, 0, 3, { 0, 3 }),                F ({ 9, 5, 15, 18 }, { 4, 14, 17 }) } },
        { "reverb",      { G (Kind::Reverb, 1, 2, { 1, 2 }),               F ({ 5, 3, 0 }) } },
        { "compressor",  { {}, F ({ 0, 1, 2, 3, 5, 12, 14 }, { 13 }) } },
        { "vocoder",     { G (Kind::Vocoder, -1, -1, {}), F ({ 0, 1, 2, 3 }, { 6, 12 }) } },
        { "chorus",      { G (Kind::None, -1, -1, {}),                     F ({ 0, 1, 3 }) } },
        { "flanger",     { G (Kind::None, -1, -1, {}),                     F ({ 0, 1, 4, 3 }) } },
        { "phaser",      { G (Kind::None, -1, -1, {}),                     F ({ 0, 5, 6 }) } },
        { "tremolo",     { G (Kind::None, -1, -1, {}),                     F ({ 0, 1 }, { 2 }) } },
        { "limiter",     { G (Kind::None, -1, -1, {}),                     F ({ 0, 1 }) } },
        { "transient",   { G (Kind::None, -1, -1, {}),                     F ({ 0, 3, 1 }) } },   // v62: Attack, Body, Sustain on the face
        { "pro_eq",      { G (Kind::None, -1, -1, {}),                     F ({ 68 }) } },   // v61 Pro EQ face: Output knob (the curve is the display)
    };
    return t;
}

// drag anchor for relative handles
struct DragAnchor { const sg::Node* n = nullptr; int handle = -1; juce::Point<float> p0; float v0 = 0; juce::Point<float> off; };
DragAnchor anchor;

//------------------------------------------------------------------------------
// v50: knob values as the module hears them - a knob-linked input with a cable replaces the knob by its current
// (most recent voice's) modulated value, quantised to 1/512 of the range so a slow LFO does not re-render every frame
std::atomic<int> gBlockStamp { -1000000 };

std::vector<float> effectiveParams (const sg::Node& n)
{
    std::vector<float> v ((size_t) n.numParams());
    for (int i = 0; i < n.numParams(); ++i) v[(size_t) i] = n.p (i);
    const int now = gBlockStamp.load (std::memory_order_relaxed);
    for (int q = 0; q < (int) n.spec.ins.size() && q < n.numInputStates(); ++q)
    {
        const auto& ps = n.spec.ins[(size_t) q];
        if (ps.param < 0 || ps.param >= n.numParams() || ps.mode != sg::InMode::Add) continue;
        int best = -1, bestStamp = -1000000;
        for (int vo = 0; vo < sg::kMaxVoices; ++vo)
        {
            const int st = n.voiceModStampOf (q, vo);
            if (st >= 0 && st <= now && now - st <= 24 && st > bestStamp) { bestStamp = st; best = vo; }
        }
        if (best < 0) continue;
        const auto& pp = n.spec.params[(size_t) ps.param];
        const float lo = std::min (pp.minV, pp.maxV), hi = std::max (pp.minV, pp.maxV);
        float val = juce::jlimit (lo, hi, n.voiceModValue (q, best));
        if (pp.isChoice() || pp.isInt) val = std::round (val);
        else if (hi > lo) val = lo + std::round ((val - lo) / (hi - lo) * 512.0f) / 512.0f * (hi - lo);
        v[(size_t) ps.param] = val;
    }
    return v;
}

// modules whose drawn data is small and safe to copy into a preview instance: curve hosts and oscillators /
// spectral generators (drawn cycles, partials) - never code, plugins, groups or sample players
bool smallDrawnData (const sg::Node& n)
{
    const auto& id = n.spec.id;
    if (id == "wavetable" || id == "resynth" || id == "resynth_x" || id == "sampler" || id == "granular" || id == "script" || id == "cpp_code"
        || id == "vst_plugin" || id == "group") return false;
    return dynamic_cast<const sg::CurveHost*> (&n) != nullptr || n.spec.cat == sg::Category::Osc || n.spec.cat == sg::Category::Spectral;
}

// drawn data (partials, drawn cycles, curves) of small modules, hashed at most 5x / s per module
uint64_t extraHash (const sg::Node& n)
{
    struct E { uint64_t h = 0; juce::uint32 at = 0; bool valid = false; };
    static std::unordered_map<const sg::Node*, E> m;
    auto& e = m[&n];
    const auto now = juce::Time::getMillisecondCounter();
    if (e.valid && now - e.at < 200) return e.h;
    e.at = now; e.valid = true; e.h = 0;
    if (! smallDrawnData (n)) return e.h;
    sg::ExtraData ex; n.saveExtra (ex);
    size_t total = 0; for (auto& [k, v] : ex.arrays) total += v.size();
    if (total >= 50000) return e.h;
    uint64_t h = 88172645463325252ull;
    for (auto& [k, arr] : ex.arrays) for (float f : arr) { uint32_t b; std::memcpy (&b, &f, 4); h = (h ^ b) * 1099511628211ull; }
    for (auto& [k, str] : ex.strings) h ^= std::hash<std::string>() (str) + 0x9e3779b97f4a7c15ull + (h << 6);
    e.h = h;
    return h;
}

// offline render of a module (the exact DSP the user hears)
uint64_t paramHash (const sg::Node& n, int salt)
{
    uint64_t h = 1469598103934665603ull ^ (uint64_t) salt ^ std::hash<std::string>{} (n.spec.id);
    for (float v : effectiveParams (n))
    {
        uint32_t b; std::memcpy (&b, &v, 4);
        h = (h ^ b) * 1099511628211ull;
    }
    h = (h ^ extraHash (n)) * 1099511628211ull;
    // drawn curves change the picture too
    if (auto* ch = dynamic_cast<const sg::CurveHost*> (&n))
        for (int c = 0; c < ch->numCurves(); ++c)
            for (auto& pt : ch->getCurve (c).pts)
            {
                float v = pt.x * 3.1f + pt.y * 7.3f + pt.curve * 11.7f; uint32_t b; std::memcpy (&b, &v, 4);
                h = (h ^ b) * 1099511628211ull;
            }
    return h;
}

struct CacheEntry { uint64_t key = 0; std::vector<float> a, b; };
std::unordered_map<const sg::Node*, CacheEntry>& cache() { static std::unordered_map<const sg::Node*, CacheEntry> c; return c; }

// Renders output port 0 (left) for N samples with the engine's input rules: unconnected inputs get the
// note pitch / gate / their linked knob / their default; 'driven' (if >= 0) additionally receives signal(i).
std::vector<float> renderOffline (const sg::Node& live, int N, float pitch, int driven, const std::function<float (int)>& signal,
                                  bool neutralPitch)
{
    std::vector<float> out ((size_t) N, 0.0f);
    std::unique_ptr<sg::Node> inst;
    try { inst = sg::Registry::get().create (live.spec.id); } catch (...) { return out; }
    if (! inst || inst->spec.outs.empty()) return out;
    const auto eff = effectiveParams (live);
    for (int i = 0; i < live.numParams() && i < inst->numParams(); ++i)
    {
        const auto& nm = live.spec.params[(size_t) i].name;
        const bool neutral = neutralPitch && (nm == "Tune" || nm == "Fine" || nm == "FM Amt");
        inst->setParam (i, neutral ? 0.0f : eff[(size_t) i]);
    }
    // drawn data (curves, partials, drawn cycles) of small modules: the preview follows it; big data (samples, tables) is skipped
    if (smallDrawnData (live))
    {
        sg::ExtraData ex; live.saveExtra (ex);
        size_t total = 0; for (auto& [k, v] : ex.arrays) total += v.size();
        if (total < 50000) inst->loadExtra (ex);
    }
    const float sr = 48000.0f;
    inst->prepare (sr);
    inst->snapSmoothing();
    sg::VoiceInfo vi; vi.active = vi.gate = true; vi.note = (int) pitch; vi.pitchStart = vi.pitchEnd = pitch; vi.velocity = 0.8f; vi.age = 1;
    sg::GlobalInfo gi; gi.sampleRate = sr; gi.bpm = 120.0; gi.playing = false;
    inst->noteOn (0, vi);
    constexpr int B = 64;
    const int nIn = (int) inst->spec.ins.size(), nOut = (int) inst->spec.outs.size();
    std::vector<float> inBuf ((size_t) std::max (1, nIn) * 2 * B, 0.0f), outBuf ((size_t) nOut * 2 * B, 0.0f);
    std::vector<const float*> ip ((size_t) std::max (1, nIn) * 2);
    std::vector<float*> op ((size_t) nOut * 2);
    for (size_t i = 0; i < ip.size(); ++i) ip[i] = inBuf.data() + i * B;
    for (size_t i = 0; i < op.size(); ++i) op[i] = outBuf.data() + i * B;
    for (int pos = 0; pos < N; pos += B)
    {
        const int n = std::min (B, N - pos);
        for (int p = 0; p < nIn; ++p)
        {
            const auto& ps = inst->spec.ins[(size_t) p];
            float base = ps.defValue;
            if (ps.def == sg::DefSrc::NotePitch) base = pitch;
            else if (ps.def == sg::DefSrc::NoteGate) base = 1.0f;
            else if (ps.def == sg::DefSrc::Velocity) base = 0.8f;
            if (ps.param >= 0 && ps.def == sg::DefSrc::Constant) base = inst->p (ps.param);
            if (p == driven) base = (ps.param >= 0 && ps.mode == sg::InMode::Add) ? inst->p (ps.param) : 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < n; ++i)
                    inBuf[((size_t) p * 2 + (size_t) ch) * B + (size_t) i] = base + (p == driven ? signal (pos + i) : 0.0f);
        }
        sg::Ctx c; c.n = n; c.sr = sr; c.voice = 0; c.vi = &vi; c.gi = &gi; c.perVoice = true;
        inst->beginBlock (gi);
        inst->updateSmoothing (1.0f);
        inst->process (c, ip.data(), op.data());
        for (int i = 0; i < n; ++i) out[(size_t) (pos + i)] = std::isfinite (outBuf[(size_t) i]) ? outBuf[(size_t) i] : 0.0f;
    }
    return out;
}

int firstAudioInput (const sg::NodeSpec& s)
{
    for (size_t i = 0; i < s.ins.size(); ++i)
        if (s.ins[i].type == sg::SigType::Audio && s.ins[i].name != "FM" && s.ins[i].name != "PM" && s.ins[i].name != "Sidechain") return (int) i;
    return -1;
}

const std::vector<float>& oscCycle (const sg::Node& n)
{
    auto& e = cache()[&n];
    const auto key = paramHash (n, 1);
    if (e.key != key || e.a.empty())
    {
        // The spectral preview uses a longer cycle to retain its partials during synthesis.
        const bool spectral = n.spec.id == "spectral_osc";
        const int cycle = spectral ? 4096 : 256;
        const float pitch = 69.0f + 12.0f * std::log2 (48000.0f / (440.0f * (float) cycle));
        const auto y = renderOffline (n, spectral ? 2 * cycle : 8 * cycle, pitch, -1, [] (int) { return 0.0f; }, spectral);
        if (spectral)
        {
            constexpr int points = 512;
            e.a.resize (points + 1);
            for (int i = 0; i < points; ++i)
                e.a[(size_t) i] = y[(size_t) (cycle + i * (cycle / points))];
            e.a.back() = e.a.front();
        }
        else
            e.a.assign (y.end() - 512, y.end());
        e.key = key;
    }
    return e.a;
}

// harmonic spectrum (dB, harmonics 1..1023) + one cycle of the wave, rendered at 23.4375 Hz (2048 samples per cycle)
struct SpecEntry { uint64_t key = 0; std::vector<float> db, wave; };
const SpecEntry& harmonicSpectrum (const sg::Node& n)
{
    static std::unordered_map<const sg::Node*, SpecEntry> c;
    auto& e = c[&n];
    const auto key = paramHash (n, 7);
    if (e.key != key || e.db.empty())
    {
        constexpr int N = 2048;
        const float pitch = 69.0f + 12.0f * std::log2 (23.4375f / 440.0f);
        auto y = renderOffline (n, N * 3, pitch, -1, [] (int) { return 0.0f; }, true);
        std::vector<std::complex<float>> f ((size_t) N);
        for (int i = 0; i < N; ++i) f[(size_t) i] = { y[(size_t) (N * 2 + i)], 0.0f };
        sg::FFT::get (N).perform (f.data(), false);
        e.db.assign (N / 2, -120.0f);
        float mx = 1.0e-9f;
        for (int k = 1; k < N / 2; ++k) mx = std::max (mx, std::abs (f[(size_t) k]));
        for (int k = 1; k < N / 2; ++k) e.db[(size_t) k] = 20.0f * std::log10 (std::max (1.0e-9f, std::abs (f[(size_t) k]) / mx));
        e.wave.assign (y.begin() + N * 2, y.begin() + N * 3);
        e.key = key;
    }
    return e;
}
static float harmToX (float h, juce::Rectangle<float> r) { return r.getX() + r.getWidth() * std::log (juce::jlimit (1.0f, 1024.0f, h)) / std::log (1024.0f); }
static float xToHarm (float x, juce::Rectangle<float> r) { return std::pow (1024.0f, juce::jlimit (0.0f, 1.0f, (x - r.getX()) / r.getWidth())); }

const std::vector<float>& filterResponse (const sg::Node& n, sg::vulkan::PanelWorker* gpu)
{
    auto& e = cache()[&n];
    const auto key = paramHash (n, 2);
    if (e.key != key || e.a.empty())
    {
        constexpr int N = 4096;
        const int audioIdx = firstAudioInput (n.spec);
        auto y = renderOffline (n, N, 60.0f, audioIdx, [] (int i) { return i == 64 ? 0.25f : 0.0f; }, false);
        if (audioIdx >= 0)
        {
            std::vector<std::complex<float>> f (N);
            for (int i = 0; i < N - 64; ++i) f[(size_t) i] = { y[(size_t) (i + 64)] * 4.0f, 0.0f };
            using Status = sg::vulkan::PanelWorker::Status;
            const auto state = gpu ? gpu->submit (&n, key, f) : Status::fallback;
            if (state == Status::waiting && e.a.size() == N / 2) return e.a;
            if (state == Status::fallback || state == Status::waiting) sg::FFT::get (N).perform (f.data(), false);
            e.a.resize (N / 2);
            for (int k = 0; k < N / 2; ++k) e.a[(size_t) k] = 20.0f * std::log10 (std::max (1.0e-6f, std::abs (f[(size_t) k])));
            if (state == Status::previous || state == Status::waiting) { e.key = ~key; return e.a; }
        }
        else e.a.assign (N / 2, 0.0f);
        e.key = key;
    }
    return e.a;
}

const CacheEntry& shaperCurve (const sg::Node& n)
{
    auto& e = cache()[&n];
    const bool poly = n.spec.id == "polyadaa";
    const auto key = paramHash (n, poly ? 5 : 3);
    if (e.key != key || e.a.empty())
    {
        if (poly)
        {
            e.a.clear(); e.b.clear();
            const auto mode = static_cast<sg::polyadaa::Mode> (n.pi (4));
            const double gain = std::exp2 (n.p (0) / 6.020599913279624);
            const double shape = n.p (1), mix = n.p (2);
            for (int i = 0; i <= 256; ++i)
            {
                const double x = i / 128.0 - 1.0;
                e.a.push_back (static_cast<float> (x));
                e.b.push_back (static_cast<float> (std::lerp (x, sg::polyadaa::transfer (x * gain, shape, mode), mix)));
            }
            e.key = key;
            return e;
        }
        // two cycles of a full-scale 40 Hz sine after one cycle of warm-up: plot output against input
        const int per = 1200, N = per * 3;
        auto y = renderOffline (n, N, 60.0f, firstAudioInput (n.spec),
                                [per] (int i) { return (float) std::sin (2.0 * juce::MathConstants<double>::pi * (double) i / per); }, false);
        e.a.clear(); e.b.clear();
        const int late = std::clamp ((int) std::lround (n.latencySamples()), 0, per - 1);      // V29.36: the shapers report their delay
        for (int i = per; i + late < N; i += 4)
        {
            e.a.push_back ((float) std::sin (2.0 * juce::MathConstants<double>::pi * (double) i / per));
            e.b.push_back (y[(size_t) (i + late)]);
        }
        e.key = key;
    }
    return e;
}

float pitchToHz (float p) { return 440.0f * std::exp2 ((p - 69.0f) / 12.0f); }
float hzToPitch (float f) { return 69.0f + 12.0f * std::log2 (std::max (f, 1.0f) / 440.0f); }

//------------------------------------------------------------------------------
// handle positions
float axisToNorm (const sg::Node& n, int p, Axis a)
{
    if (p < 0) return 0.5f;
    const auto& ps = n.spec.params[(size_t) p];
    return ps.toNorm (n.p (p)) * (a == Axis::None ? 0.0f : 1.0f);
}

juce::Point<float> mainHandlePos (juce::Rectangle<float> r, const sg::Node& n, const GraphDef& g)
{
    float x = r.getCentreX(), y = r.getCentreY();
    if (g.px >= 0)
    {
        if (g.ax == Axis::Harm) x = harmToX (n.p (g.px), r);
        else if (g.ax == Axis::FreqPitch) x = freqToX (pitchToHz (n.p (g.px)), r);
        else if (g.ax == Axis::FreqHz) x = freqToX (n.p (g.px), r);
        else x = r.getX() + r.getWidth() * axisToNorm (n, g.px, g.ax);
    }
    if (g.py >= 0) y = r.getBottom() - r.getHeight() * axisToNorm (n, g.py, g.ay);
    return { x, y };
}

// ADSR geometry: segment widths follow log time
float timeUnit (float ms, float maxMs) { return std::log1p (std::max (0.0f, ms) / 4.0f) / std::log1p (maxMs / 4.0f); }
float unitToTime (float u, float maxMs) { return 4.0f * std::expm1 (juce::jlimit (0.0f, 1.0f, u) * std::log1p (maxMs / 4.0f)); }

struct EnvGeo { juce::Point<float> start, peak, sus, holdEnd, susEnd, end; };
EnvGeo adsrGeo (juce::Rectangle<float> r, const sg::Node& n, bool ad)
{
    const float W = r.getWidth();
    const float seg = ad ? W * 0.46f : W * 0.19f;
    EnvGeo g;
    g.start = { r.getX(), r.getBottom() };
    const float a = timeUnit (n.p (0), 600000.0f) * seg;
    g.peak = { r.getX() + a, r.getY() };
    if (ad)
    {
        const float d = timeUnit (n.p (1), 600000.0f) * seg;
        g.sus = g.susEnd = { g.peak.x, r.getY() };
        g.end = { g.peak.x + d, r.getBottom() };
        return g;
    }
    const float d = timeUnit (n.p (1), 600000.0f) * seg;
    const float s = juce::jlimit (0.0f, 1.0f, n.p (2));
    g.sus = { g.peak.x + d, r.getBottom() - s * r.getHeight() };
    g.holdEnd = { g.sus.x + W * 0.025f + timeUnit (n.p (4), 600000.0f) * seg, g.sus.y };
    g.susEnd = { g.holdEnd.x + W * 0.16f, g.sus.y };
    const float rl = timeUnit (n.p (3), 600000.0f) * seg;
    g.end = { g.susEnd.x + rl, r.getBottom() };
    return g;
}
} // namespace

//==============================================================================
const GraphDef& graphFor (const sg::NodeSpec& s)
{
    static const GraphDef none;
    static const GraphDef ultimatePreview = G (Kind::Filter, 0, -1, {}, Axis::FreqPitch);
    if (s.id.rfind ("ultimate_", 0) == 0) return ultimatePreview;
    // All audio oscillators get the same live cycle preview by default. Keep
    // the per-module table for richer graphs and editable handles, but don't
    // make newly added oscillator types look unfinished just because they
    // weren't added to that table yet.
    static const GraphDef oscillatorPreview = G (Kind::Osc, -1, -1, {});
    auto it = table().find (s.id);
    if (it != table().end() && it->second.g.kind != Kind::None) return it->second.g;
    // Some oscillator engines already provide a purpose-built mini view
    // (for example Modal and Sampler). The generic cycle view fills the gap
    // only for oscillator types without a custom embedded display.
    if (s.cat == sg::Category::Osc && (s.editor.empty() || s.editor == "osc")
        && ! s.outs.empty() && s.outs[0].type == sg::SigType::Audio)
        return oscillatorPreview;
    return none;
}

const FaceDef& faceFor (const sg::NodeSpec& s)
{
    static const FaceDef none;
    static const FaceDef ultimateFace = F ({ 0, 3, 1, 2 });
    if (s.id.rfind ("ultimate_", 0) == 0) return ultimateFace;
    auto it = table().find (s.id);
    return it == table().end() ? none : it->second.f;
}

float graphHeight (const GraphDef& g)
{
    switch (g.kind)
    {
        case Kind::Osc: return 46.0f;
        case Kind::Filter: case Kind::Shaper: case Kind::ADSR: case Kind::Comp: return 58.0f;
        case Kind::AD: case Kind::Delay: case Kind::Reverb: return 44.0f;
        case Kind::Level: return 16.0f;
        case Kind::Spectrum: case Kind::Vocoder: return 58.0f;
        default: return 0.0f;
    }
}

uint64_t vocoderPreviewSignature (const sg::Node& node)
{
    const auto* vocoder = dynamic_cast<const sg::fxpro::VocoderNode*> (&node);
    if (! vocoder) return 0;
    const int active = vocoder->activeBands.load (std::memory_order_acquire);
    uint64_t sig = (uint64_t) active;
    const int count = vocoder->bandCount();
    for (int i = 0; i < count; ++i)
    {
        const auto index = (size_t) i;
        if (i < active)
            sig = (sig ^ std::bit_cast<uint32_t> (vocoder->bandLevels[index].load (std::memory_order_relaxed))) * 1099511628211ull;
        sig = (sig ^ std::bit_cast<uint32_t> (vocoder->bandGainDb[index].load (std::memory_order_relaxed))) * 1099511628211ull;
    }
    return sig;
}

//------------------------------------------------------------------------------
static void handleDot (juce::Graphics& g, juce::Point<float> p, juce::Colour c, bool hot, float z)
{
    juce::ignoreUnused (z);
    const float rr = hot ? 5.0f : 4.0f;
    if (hot) { g.setColour (c.withAlpha (0.3f)); g.fillEllipse (juce::Rectangle<float> (rr * 4.0f, rr * 4.0f).withCentre (p)); }
    g.setColour (juce::Colours::white); g.fillEllipse (juce::Rectangle<float> (rr * 2.0f, rr * 2.0f).withCentre (p));
    g.setColour (c); g.drawEllipse (juce::Rectangle<float> (rr * 2.0f, rr * 2.0f).withCentre (p), 1.4f);
}

void draw (juce::Graphics& g, juce::Rectangle<float> r, const sg::Node& n, const GraphDef& d, juce::Colour c, int hot, float zoom, sg::vulkan::PanelWorker* gpu)
{
    g.setColour (col::bg.withAlpha (0.9f));
    g.fillRoundedRectangle (r, 3.0f);
    auto gr = r.reduced (3.0f, 3.0f);
    juce::Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (r.toNearestInt());
    switch (d.kind)
    {
        case Kind::Vocoder:
        {
            const auto* vocoder = dynamic_cast<const sg::fxpro::VocoderNode*> (&n);
            if (! vocoder || gr.isEmpty()) return;
            auto header = gr.removeFromTop (14.0f);
            const int count = vocoder->bandCount();
            const int active = vocoder->activeBands.load (std::memory_order_acquire);
            g.setFont (uiFont (9.0f, true));
            g.setColour (col::textDim);
            g.drawText (juce::String (count) + " bands", header, juce::Justification::centredLeft);
            g.drawText (vocoder->pi (sg::fxpro::VocoderNode::pFreeze) != 0 ? "Frozen" : "Band levels", header, juce::Justification::centredRight);
            if (gr.isEmpty()) return;
            constexpr int maxColumns = 64;
            const int columns = std::min (count, maxColumns);
            const float width = gr.getWidth() / (float) columns;
            juce::Path gains;
            for (int colIndex = 0; colIndex < columns; ++colIndex)
            {
                float level = 0.0f, gain = 0.0f;
                // Each display column aggregates all of its bands, including at 256 bands.
                for (int i = colIndex * count / columns; i < (colIndex + 1) * count / columns; ++i)
                {
                    const auto index = (size_t) i;
                    if (i < active) level = std::max (level, vocoder->bandLevels[index].load (std::memory_order_relaxed));
                    const float configured = vocoder->bandGainDb[index].load (std::memory_order_relaxed);
                    if (std::abs (configured) > std::abs (gain)) gain = configured;
                }
                const float x = gr.getX() + (float) colIndex * width;
                const float h = gr.getHeight() * juce::jlimit (0.0f, 1.0f, (sg::gainToDb (level) + 72.0f) / 72.0f);
                g.setColour (c.withMultipliedAlpha (0.65f));
                g.fillRect (x, gr.getBottom() - h, width * 0.8f, h);
                constexpr float floor = sg::fxpro::VocoderNode::muteDb;
                constexpr float range = sg::fxpro::VocoderNode::maxBandDb - floor;
                const float y = gr.getBottom() - gr.getHeight() * (gain - floor) / range;
                if (colIndex == 0) gains.startNewSubPath (x, y); else gains.lineTo (x, y);
                gains.lineTo (x + width, y);
            }
            g.setColour (col::select);
            g.strokePath (gains, juce::PathStrokeType (1.0f));
            return;
        }
        case Kind::Osc:
        {
            if (n.spec.id == "beyond_physics")
            {
                sg::beyond::Matter m;
                double* fields[]={&m.mass,&m.size,&m.shape,&m.density,&m.elasticity,&m.tension,&m.friction,&m.damping,&m.pressure,&m.temperature,&m.viscosity,&m.gravity,&m.porosity,&m.anisotropy,&m.nonlinear,&m.coupling,&m.deformation,&m.position,&m.spread,&m.excitation};
                for(int j=0;j<20;++j) *fields[j]=n.p(j+3);
                m.lock=n.pi(23)==0;
                const int modes=16*(1+std::clamp(n.pi(24),0,3));
                const double maxRatio=std::max(1.,sg::beyond::mode(m,modes-1).ratio);
                for(int j=0;j<modes;++j){const auto q=sg::beyond::mode(m,j);
                    const float x=gr.getX()+gr.getWidth()*(float)(std::log1p(q.ratio)/std::log1p(maxRatio));
                    const float h=gr.getHeight()*(float)std::clamp(std::abs(q.gain)*std::sqrt(m.mass),0.,1.);
                    g.setColour(c.withAlpha((float)std::clamp(1./(1.+q.decay*.08),.2,1.)));
                    g.drawVerticalLine((int)x,gr.getBottom()-h,gr.getBottom());
                }
                break;
            }
            const auto& y = oscCycle (n);
            float pk = 1.0f; for (float v : y) pk = std::max (pk, std::abs (v));
            g.setColour (col::outline.withAlpha (0.6f)); g.drawHorizontalLine ((int) gr.getCentreY(), gr.getX(), gr.getRight());
            juce::Path p;
            for (size_t i = 0; i < y.size(); ++i)
            {
                const float px = gr.getX() + gr.getWidth() * (float) i / (float) (y.size() - 1);
                const float py = gr.getCentreY() - y[i] / pk * gr.getHeight() * 0.46f;
                if (i == 0) p.startNewSubPath (px, py); else p.lineTo (px, py);
            }
            juce::Path fill (p); fill.lineTo (gr.getRight(), gr.getCentreY()); fill.lineTo (gr.getX(), gr.getCentreY()); fill.closeSubPath();
            g.setColour (c.withAlpha (0.14f)); g.fillPath (fill);
            g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.4f));
            break;
        }
        case Kind::Spectrum:
        {
            const auto& sp = harmonicSpectrum (n);
            // octave grid
            g.setColour (col::outline.withAlpha (0.35f));
            for (int h = 2; h <= 512; h *= 2) g.drawVerticalLine ((int) harmToX ((float) h, gr), gr.getY(), gr.getBottom());
            // one cycle of the wave, faint, behind the spectrum
            if (! sp.wave.empty())
            {
                float pk = 0.05f; for (float v : sp.wave) pk = std::max (pk, std::abs (v));
                juce::Path w;
                const int step = 8;
                for (int i = 0; i < (int) sp.wave.size(); i += step)
                {
                    const float px = gr.getX() + gr.getWidth() * (float) i / (float) sp.wave.size();
                    const float py = gr.getCentreY() - sp.wave[(size_t) i] / pk * gr.getHeight() * 0.42f;
                    if (i == 0) w.startNewSubPath (px, py); else w.lineTo (px, py);
                }
                g.setColour (col::text.withAlpha (0.18f)); g.strokePath (w, juce::PathStrokeType (1.0f));
            }
            // harmonics: the loudest one per pixel column, -72..0 dB
            const int W = std::max (1, (int) gr.getWidth());
            std::vector<float> col ((size_t) W, -200.0f);
            for (int k = 1; k < (int) sp.db.size(); ++k)
            {
                const int x = juce::jlimit (0, W - 1, (int) (harmToX ((float) k, gr) - gr.getX()));
                col[(size_t) x] = std::max (col[(size_t) x], sp.db[(size_t) k]);
            }
            juce::Path env; bool started = false;
            for (int x = 0; x < W; ++x)
            {
                if (col[(size_t) x] < -150.0f) continue;
                const float hgt = juce::jlimit (0.0f, 1.0f, (col[(size_t) x] + 72.0f) / 72.0f);
                const float px = gr.getX() + (float) x + 0.5f, top = gr.getBottom() - hgt * gr.getHeight();
                g.setColour (c.withAlpha (0.55f));
                g.drawVerticalLine ((int) px, top, gr.getBottom());
                if (! started) { env.startNewSubPath (px, top); started = true; } else env.lineTo (px, top);
            }
            g.setColour (c); g.strokePath (env, juce::PathStrokeType (1.2f));
            // cutoff marker
            if (d.px >= 0)
            {
                const float cx = harmToX (n.p (d.px), gr);
                g.setColour (c.withAlpha (0.5f)); g.drawVerticalLine ((int) cx, gr.getY(), gr.getBottom());
            }
            if (d.px >= 0 || d.py >= 0) handleDot (g, mainHandlePos (gr, n, d), c, hot == 0, zoom);
            break;
        }
        case Kind::Filter:
        {
            const auto& m = filterResponse (n, gpu);
            for (float f : { 100.0f, 1000.0f, 10000.0f })
            { g.setColour (col::outline.withAlpha (0.5f)); g.drawVerticalLine ((int) freqToX (f, gr), gr.getY(), gr.getBottom()); }
            const float top = 18.0f, bot = -42.0f;
            juce::Path p;
            const int N2 = (int) m.size();
            for (int x = 0; x <= (int) gr.getWidth(); ++x)
            {
                const float f = xToFreq (gr.getX() + (float) x, gr);
                const float bin = f / 24000.0f * (float) N2;
                const int b0 = juce::jlimit (1, N2 - 2, (int) bin);
                const float t = bin - (float) b0;
                const float db = m[(size_t) b0] * (1.0f - t) + m[(size_t) b0 + 1] * t;
                const float py = gr.getY() + (top - juce::jlimit (bot, top, db)) / (top - bot) * gr.getHeight();
                if (x == 0) p.startNewSubPath (gr.getX(), py); else p.lineTo (gr.getX() + (float) x, py);
            }
            const float zeroY = gr.getY() + top / (top - bot) * gr.getHeight();
            g.setColour (col::outline.withAlpha (0.8f)); g.drawHorizontalLine ((int) zeroY, gr.getX(), gr.getRight());
            juce::Path fill (p); fill.lineTo (gr.getRight(), gr.getBottom()); fill.lineTo (gr.getX(), gr.getBottom()); fill.closeSubPath();
            g.setColour (c.withAlpha (0.16f)); g.fillPath (fill);
            g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.5f));
            if (d.px >= 0 || d.py >= 0) handleDot (g, mainHandlePos (gr, n, d), c, hot == 0, zoom);
            if (n.spec.id.rfind ("ultimate_", 0) == 0) { g.setColour (c.withAlpha (0.8f)); g.drawText ("Impulse / -12 dBFS / 48 kHz", gr.toNearestInt().reduced (3), juce::Justification::topRight, false); }
            return;
        }
        case Kind::Shaper:
        {
            const auto& e = shaperCurve (n);
            g.setColour (col::outline.withAlpha (0.6f));
            g.drawHorizontalLine ((int) gr.getCentreY(), gr.getX(), gr.getRight());
            g.drawVerticalLine ((int) gr.getCentreX(), gr.getY(), gr.getBottom());
            float pk = 1.0f; for (float v : e.b) pk = std::max (pk, std::abs (v));
            const float sq = std::min (gr.getWidth(), gr.getHeight());
            auto box = gr.withSizeKeepingCentre (gr.getWidth(), sq);
            for (size_t i = 0; i < e.a.size(); ++i)
            {
                const float px = box.getCentreX() + e.a[i] * box.getWidth() * 0.48f;
                const float py = box.getCentreY() - e.b[i] / pk * box.getHeight() * 0.48f;
                g.setColour (c); g.fillRect (px - 0.8f, py - 0.8f, 1.6f, 1.6f);
            }
            break;
        }
        case Kind::ADSR: case Kind::AD:
        {
            const bool ad = d.kind == Kind::AD;
            const auto e = adsrGeo (gr, n, ad);
            juce::Path p;
            p.startNewSubPath (e.start);
            const bool analog = ! ad && n.numParams() > 5 && n.pi (5) == 1;
            if (analog) p.quadraticTo ({ e.start.x + (e.peak.x - e.start.x) * 0.25f, e.peak.y }, e.peak);
            else p.lineTo (e.peak);
            p.quadraticTo ({ e.peak.x + (e.sus.x - e.peak.x) * 0.15f, e.sus.y }, e.sus);
            if (! ad) p.lineTo (e.susEnd);
            p.quadraticTo ({ e.susEnd.x + (e.end.x - e.susEnd.x) * 0.15f, e.end.y }, e.end);
            juce::Path fill (p); fill.lineTo (e.start); fill.closeSubPath();
            g.setColour (c.withAlpha (0.16f)); g.fillPath (fill);
            g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.6f));
            if (! ad)
            {
                g.setColour (col::outline);
                const float dashes[] = { 3.0f, 3.0f };
                g.drawDashedLine (juce::Line<float> (e.sus.x, gr.getY(), e.sus.x, gr.getBottom()), dashes, 2, 0.8f);
                g.drawDashedLine (juce::Line<float> (e.susEnd.x, gr.getY(), e.susEnd.x, gr.getBottom()), dashes, 2, 0.8f);
            }
            handleDot (g, e.peak, c, hot == 0, zoom);
            handleDot (g, ad ? e.end : e.sus, c, hot == 1, zoom);
            if (! ad)
            {
                handleDot (g, e.holdEnd, c, hot == 3, zoom);
                handleDot (g, e.end, c, hot == 2, zoom);
            }
            return;
        }
        case Kind::Comp:
        {
            const float T = n.p (0), R = std::max (1.0f, n.p (1)), K = n.numParams() > 4 ? n.p (4) : 0.0f;
            auto xy = [&] (float inDb)
            {
                float o;
                if (2.0f * (inDb - T) < -K) o = inDb;
                else if (2.0f * std::abs (inDb - T) <= K && K > 0) { const float q = inDb - T + K * 0.5f; o = inDb + (1.0f / R - 1.0f) * q * q / (2.0f * K); }
                else o = T + (inDb - T) / R;
                return juce::Point<float> (gr.getX() + (inDb + 60.0f) / 60.0f * gr.getWidth(), gr.getBottom() - (o + 60.0f) / 60.0f * gr.getHeight());
            };
            g.setColour (col::outline.withAlpha (0.6f)); g.drawLine (gr.getX(), gr.getBottom(), gr.getRight(), gr.getY(), 0.8f);
            juce::Path p; p.startNewSubPath (xy (-60.0f));
            for (float db = -59.0f; db <= 0.0f; db += 1.0f) p.lineTo (xy (db));
            g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.6f));
            handleDot (g, xy (T), c, hot == 0, zoom);
            return;
        }
        case Kind::Delay:
        {
            const float tNorm = n.spec.params[0].toNorm (n.p (0));
            const float fb = juce::jlimit (0.0f, 1.1f, n.p (3));
            const float step = 6.0f + tNorm * gr.getWidth() * 0.45f;
            float amp = 1.0f;
            for (float x = gr.getX() + 4.0f; x < gr.getRight() && amp > 0.02f; x += step, amp *= std::max (fb, 0.0f))
            {
                const float h = gr.getHeight() * std::min (1.0f, amp);
                g.setColour (x == gr.getX() + 4.0f ? col::textDim : c.withAlpha (0.35f + 0.65f * std::min (1.0f, amp)));
                g.fillRoundedRectangle (x - 1.5f, gr.getBottom() - h, 3.0f, h, 1.0f);
                if (fb <= 0.0f && x > gr.getX() + 4.0f) break;
            }
            handleDot (g, mainHandlePos (gr, n, d), c, hot == 0, zoom);
            return;
        }
        case Kind::Reverb:
        {
            const float pre = n.numParams() > 0 ? n.p (0) : 0.0f, dec = n.p (2), size = n.p (1);
            const float x0 = gr.getX() + std::min (0.3f, pre / 400.0f * 0.3f) * gr.getWidth();
            juce::Path p; p.startNewSubPath (gr.getX(), gr.getBottom()); p.lineTo (x0, gr.getBottom());
            p.lineTo (x0, gr.getY() + gr.getHeight() * (0.15f + 0.2f * (1.0f - size / 2.5f)));
            const float tl = juce::jlimit (0.05f, 1.0f, dec / 12.0f);
            for (float x = x0; x <= gr.getRight(); x += 2.0f)
            {
                const float t = (x - x0) / (gr.getWidth() * tl);
                p.lineTo (x, gr.getBottom() - (gr.getBottom() - (gr.getY() + gr.getHeight() * 0.2f)) * std::exp (-4.0f * t));
            }
            p.lineTo (gr.getRight(), gr.getBottom()); p.closeSubPath();
            g.setColour (c.withAlpha (0.3f)); g.fillPath (p);
            g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.0f));
            handleDot (g, mainHandlePos (gr, n, d), c, hot == 0, zoom);
            return;
        }
        case Kind::Level:
        {
            const float v = n.spec.params[(size_t) d.px].toNorm (n.p (d.px));
            auto bar = gr.withSizeKeepingCentre (gr.getWidth(), 6.0f);
            g.setColour (col::outline); g.fillRoundedRectangle (bar, 3.0f);
            g.setColour (c); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * v), 3.0f);
            handleDot (g, { bar.getX() + bar.getWidth() * v, bar.getCentreY() }, c, hot == 0, zoom);
            return;
        }
        default: break;
    }
    if (d.px >= 0 || d.py >= 0) handleDot (g, mainHandlePos (gr, n, d), c, hot == 0, zoom);
}

int hitHandle (juce::Rectangle<float> r, const sg::Node& n, const GraphDef& d, juce::Point<float> p)
{
    auto gr = r.reduced (3.0f, 3.0f);
    if (d.kind == Kind::ADSR || d.kind == Kind::AD)
    {
        const auto e = adsrGeo (gr, n, d.kind == Kind::AD);
        juce::Point<float> hs[4] = { e.peak, d.kind == Kind::AD ? e.end : e.sus, e.end, e.holdEnd };
        const int nh = d.kind == Kind::AD ? 2 : 4;
        int best = -1; float bd = 1.0e9f;
        for (int i = 0; i < nh; ++i) { const float dd = hs[i].getDistanceFrom (p); if (dd < bd) { bd = dd; best = i; } }
        // grabbing near a handle keeps it under the mouse (no jump); elsewhere the nearest handle jumps to the click
        if (bd > 12.0f) return -1;          // empty envelope area: the node can be dragged from there
        anchor = { &n, best, p, 0.0f, p - hs[best] };
        return best;
    }
    if (d.kind == Kind::Comp) { anchor = { &n, 0, p, n.p (1), {} }; return 0; }
    if (d.px >= 0 || d.py >= 0)
    {
        const auto hp = d.kind == Kind::Level ? juce::Point<float> (gr.getX() + gr.getWidth() * n.spec.params[(size_t) d.px].toNorm (n.p (d.px)), gr.getCentreY())
                                              : mainHandlePos (gr, n, d);
        const bool closeToHandle = hp.getDistanceFrom (p) < 12.0f;
        anchor = { &n, 0, p, 0.0f, closeToHandle ? p - hp : juce::Point<float>() };
        return 0;
    }
    return -1;
}

static void setFromPos (sg::Node& n, int prm, Axis a, float pos01, juce::Rectangle<float> gr, float x)
{
    if (prm < 0) return;
    const auto& ps = n.spec.params[(size_t) prm];
    if (a == Axis::Harm) n.setParam (prm, xToHarm (x, gr));
    else if (a == Axis::FreqPitch) n.setParam (prm, hzToPitch (xToFreq (x, gr)));
    else if (a == Axis::FreqHz) n.setParam (prm, xToFreq (x, gr));
    else n.setParam (prm, ps.fromNorm (juce::jlimit (0.0f, 1.0f, pos01)));
}

void dragHandle (juce::Rectangle<float> r, sg::Node& n, const GraphDef& d, int h, juce::Point<float> p, bool fine)
{
    auto gr = r.reduced (3.0f, 3.0f);
    if (fine && anchor.n == &n)
        p = anchor.p0 + (p - anchor.p0) * 0.2f;
    if (anchor.n == &n && d.kind != Kind::Comp) p -= anchor.off;
    if (d.kind == Kind::ADSR || d.kind == Kind::AD)
    {
        const bool ad = d.kind == Kind::AD;
        const float seg = ad ? gr.getWidth() * 0.46f : gr.getWidth() * 0.19f;
        const auto e = adsrGeo (gr, n, ad);
        if (h == 0) n.setParam (0, unitToTime ((p.x - gr.getX()) / seg, 600000.0f));
        else if (h == 1)
        {
            n.setParam (1, unitToTime ((p.x - e.peak.x) / seg, 600000.0f));
            if (! ad) n.setParam (2, juce::jlimit (0.0f, 1.0f, (gr.getBottom() - p.y) / gr.getHeight()));
        }
        else if (h == 2 && ! ad) n.setParam (3, unitToTime ((p.x - e.susEnd.x) / seg, 600000.0f));
        else if (h == 3 && ! ad) n.setParam (4, unitToTime ((p.x - e.sus.x - gr.getWidth() * 0.025f) / seg, 600000.0f));
        return;
    }
    if (d.kind == Kind::Comp)
    {
        n.setParam (0, -60.0f + 60.0f * juce::jlimit (0.0f, 1.0f, (p.x - gr.getX()) / gr.getWidth()));
        // vertical drag changes the ratio relative to where the drag started
        const auto& ps = n.spec.params[1];
        const float nrm = ps.toNorm (anchor.v0) + (anchor.p0.y - p.y) / gr.getHeight();
        n.setParam (1, ps.fromNorm (juce::jlimit (0.0f, 1.0f, nrm)));
        return;
    }
    setFromPos (n, d.px, d.ax, (p.x - gr.getX()) / gr.getWidth(), gr, p.x);
    if (d.py >= 0) setFromPos (n, d.py, d.ay, (gr.getBottom() - p.y) / gr.getHeight(), gr, p.x);
}

int envelopeParamAt (juce::Rectangle<float> r, const sg::Node& n, const GraphDef& d, float x)
{
    if (d.kind != Kind::ADSR && d.kind != Kind::AD) return -1;
    const auto gr = r.reduced (3.0f, 3.0f);
    const auto e = adsrGeo (gr, n, d.kind == Kind::AD);
    if (d.kind == Kind::AD) return x < e.peak.x ? 0 : 1;
    return x < e.peak.x ? 0 : x < e.sus.x ? 1 : x < e.holdEnd.x ? 4 : x < e.susEnd.x ? 2 : 3;
}

void resetOwned (sg::Node& n, const GraphDef& d)
{
    for (int i : d.owned) if (i >= 0 && i < n.numParams()) n.setParam (i, n.spec.params[(size_t) i].defV);
}

juce::String handleText (const sg::Node& n, const GraphDef& d, int h)
{
    auto pt = [&] (int i) { return i >= 0 && i < n.numParams() ? juce::String (n.spec.params[(size_t) i].name) + " " + formatParam (n.spec.params[(size_t) i], n.p (i)) : juce::String(); };
    if (d.kind == Kind::ADSR) return h == 0 ? pt (0) : h == 1 ? pt (1) + "   " + pt (2) : h == 3 ? pt (4) : pt (3);
    if (d.kind == Kind::AD) return h == 0 ? pt (0) : pt (1);
    juce::String s = pt (d.px);
    if (d.py >= 0) s += (s.isEmpty() ? "" : "   ") + pt (d.py);
    if (d.ax == Axis::FreqPitch && d.px >= 0) s = juce::String (n.spec.params[(size_t) d.px].name) + " " + fmt (pitchToHz (n.p (d.px)), 0) + " Hz" + (d.py >= 0 ? "   " + pt (d.py) : juce::String());
    return s;
}
void setBlockStamp (int stamp) noexcept { gBlockStamp.store (stamp, std::memory_order_relaxed); }
uint64_t liveParamSignature (const sg::Node& n) { return paramHash (n, 31); }

} // namespace sgui::graphs
