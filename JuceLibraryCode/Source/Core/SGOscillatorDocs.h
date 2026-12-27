#pragma once
// =============================================================================
//  Open Grid - DSP Lab: English documentation for discovered oscillators
//  Written only from what exists: the evolved genome (operations, state, feedback), the generated code (ports,
//  knobs, anti-aliasing), the research lineage (modules, strategy) and the Bench / oscillator measurements.
//  Nothing is invented: a section without data says so. The first sentence is the short description (the module
//  browser shows it); the text is emitted as comment lines so it can live inside the Script / C++ source.
// =============================================================================
#include "SGOscillatorDiscovery.h"
#include <set>
#include <sstream>

namespace sg::discovery::graph::oscillator
{
struct DocInputs
{
    const Genome* genome = nullptr;
    const Product* product = nullptr;
    bool live = false;                                    // recurrent (oversampled) vs harmonic lattice
    Measurement a, b;                                     // two sample rates
    float rateA = 48000, rateB = 96000;
    std::optional<double> folding;
    double nsPerSample = 0;
    std::set<std::string> lineage;                        // "Module: x", "Strategy: y", "Genome: z"
    std::string fingerprint;
};

inline const char* opWord (Op op)
{
    switch (op)
    {
        case Op::sum: return "addition"; case Op::difference: return "subtraction"; case Op::product: return "multiplication";
        case Op::saturate: return "soft saturation"; case Op::sine: return "sine shaping"; case Op::magnitude: return "rectification";
        case Op::divide: return "protected division"; case Op::logarithm: return "logarithm"; case Op::exponential: return "exponential";
        case Op::fold: return "wavefolding"; case Op::phaseWrap: return "phase wrapping"; case Op::phaseSine: return "phase-sine mapping";
        case Op::delay: return "one-sample delay"; case Op::differenceTime: return "time difference"; case Op::leaky: return "leaky integration";
        default: return "operation";
    }
}

// a name from the structure: what dominates the graph, how it moves, plus a short unique tag
inline std::string inventName (const DocInputs& d)
{
    const auto& g = *d.genome;
    std::map<Op, int> ops; int history = 0;
    for (const auto& n : g.instructions)
    {
        if (n.kind == Kind::operation) ++ops[n.op];
        if (n.kind == Kind::history) ++history;
    }
    auto has = [&] (Op o) { return ops.count (o) > 0; };
    const double change = std::max (d.a.spectralChange, d.b.spectralChange);
    std::string adjective = change > 0.25 ? "Drifting" : change > 0.08 ? "Breathing" : d.live ? "Coupled" : "Fixed";
    if (d.a.behavior.contrast > 12) adjective = change > 0.08 ? "Restless Bright" : "Bright";
    std::string core = has (Op::fold) ? "Fold" : has (Op::phaseWrap) || has (Op::phaseSine) ? "Phase" : has (Op::saturate) ? "Saturation"
                     : has (Op::exponential) || has (Op::logarithm) ? "Exponent" : has (Op::sine) ? "Sine" : "Lattice";
    std::string noun = history > 1 ? "Resonator" : history == 1 || has (Op::leaky) || has (Op::delay) ? "Loop" : "Lattice";
    if (core == noun) core = "Harmonic";
    bool modules = false; for (const auto& l : d.lineage) modules |= l.rfind ("Module: ", 0) == 0;
    const std::string tag = d.fingerprint.substr (0, std::min<size_t> (6, d.fingerprint.size()));
    return adjective + " " + core + " " + noun + (modules ? " (module hybrid) " : " ") + tag;
}

inline std::vector<std::string> scriptParams (const std::string& script)
{
    std::vector<std::string> out;
    std::istringstream in (script);
    for (std::string line; std::getline (in, line);)
        if (line.rfind ("param ", 0) == 0) out.push_back (line.substr (6));
    return out;
}

// the full English documentation; every line is prefixed "// " except the first (it follows a marker)
inline std::string document (const DocInputs& d, const std::string& name)
{
    const auto& g = *d.genome;
    const auto& p = *d.product;
    int ops = 0, stateOps = 0, history = 0, params = (int) g.parameters.size();
    std::map<std::string, int> words;
    for (const auto& n : g.instructions)
    {
        if (n.kind == Kind::history) ++history;
        if (n.kind != Kind::operation) continue;
        ++ops; ++words[opWord (n.op)];
        if (stateful (n.op)) ++stateOps;
    }
    std::string opList;
    for (const auto& [w, c] : words) opList += (opList.empty() ? "" : ", ") + w + (c > 1 ? " x" + std::to_string (c) : "");
    std::vector<std::string> modules, strategy;
    for (const auto& l : d.lineage)
    {
        if (l.rfind ("Module: ", 0) == 0) modules.push_back (l.substr (8));
        if (l.rfind ("Strategy: ", 0) == 0) strategy.push_back (l.substr (10));
    }
    const double change = std::max (d.a.spectralChange, d.b.spectralChange);
    const double brightness = std::max (d.a.behavior.contrast, d.b.behavior.contrast);
    const bool periodic = ! d.live;
    std::ostringstream o;
    const auto line = [&] (const std::string& s) { o << "\n// " << s; };
    const auto section = [&] (const std::string& s) { o << "\n//\n// " << s << ":"; };

    // short description (first sentence: the browser shows it)
    o << name << " is a " << (d.live ? "recurrent, internally oversampled" : "band-limited harmonic") << " oscillator discovered by DSP Lab"
      << (strategy.empty() ? "" : " (" + strategy.front() + " strategy)") << ". "
      << "It uses " << ops << " evolved operation" << (ops == 1 ? "" : "s") << (stateOps + history > 0 ? " with " + std::to_string (stateOps + history) + " state element" + (stateOps + history == 1 ? "" : "s") : "") << ".";
    section ("Synthesis principle");
    line (p.documentation);
    section ("Mathematical architecture");
    line ("Operations used: " + (opList.empty() ? std::string ("none (constant graph)") : opList) + ".");
    line (architecture (g));
    section ("Signal flow");
    if (d.live)
        line ("Pitch and FM set a phase increment; PM offsets the phase in turns; a rising Sync edge resets it. The phase drives the evolved "
              "register graph at " + std::to_string (substeps (g)) + "x the host rate, a windowed-sinc decimator returns to the host rate, "
              "a DC tracker removes offset, and a gate/velocity envelope scales the output.");
    else
        line ("Pitch and FM set a phase increment; PM offsets the phase in turns; a rising Sync edge resets it. The phase feeds a sum of the "
              "distilled Fourier partials, each faded as it approaches Nyquist; reset discontinuities are corrected with BLEP and BLAMP "
              "terms; a gate/velocity envelope scales Out, and PhaseOut exposes the phase.");
    section ("Internal state and feedback");
    if (stateOps + history == 0) line ("No feedback: the waveform is a pure function of phase, so each cycle is identical.");
    else
    {
        line (std::to_string (history) + " history register" + (history == 1 ? "" : "s") + " and " + std::to_string (stateOps)
              + " stateful operation" + (stateOps == 1 ? "" : "s") + " carry values between samples; each voice keeps its own copy. "
              "Feedback state survives a phase reset, so Sync changes the excitation but not the memory.");
    }
    section ("Parameters");
    const auto knobs = scriptParams (p.script);
    if (knobs.empty()) line ("None.");
    for (const auto& k : knobs)
    {
        std::istringstream s (k); std::string nm; double lo = 0, hi = 0, def = 0; s >> nm >> lo >> hi >> def;
        std::string what = nm == "Trim" ? "output level" : nm == "Harmonics" ? "tilt of the upper partials (lower = darker)"
                         : nm == "Morph" ? "interpolation between the default spectrum and the most different measured coefficient setting"
                         : nm.rfind ("Brightness", 0) == 0 ? "evolved coefficient whose increase was measured to brighten the spectrum"
                         : nm.rfind ("Darken", 0) == 0 ? "evolved coefficient whose increase was measured to darken the spectrum"
                         : nm.rfind ("Shape", 0) == 0 ? "evolved coefficient measured to change the harmonic shape" : "parameter";
        line (nm + " (" + number (lo) + " to " + number (hi) + ", default " + number (def) + "): " + what + ".");
    }
    if ((int) knobs.size() - 1 < params)
        line ("Evolved coefficients that showed no audible effect in sensitivity tests are fixed constants, not knobs.");
    section ("Modulation");
    line ("Pitch (note), FM (audio rate, hertz), PM (audio rate, turns) and Sync (rising edge) all work per sample and per voice."
          + std::string (d.live ? "" : " PhaseOut can drive other oscillators or modulators.")
          + " The knobs have mod inputs like every Open Grid module.");
    section ("Suggested musical applications");
    if (! periodic && change > 0.08) line ("Evolving pads, drones and textures: the spectrum keeps moving on a held note (measured).");
    else if (! periodic) line ("Sustained basses and leads with a living, feedback-coloured tone.");
    else if (brightness > 12) line ("Bright leads, plucks and layers that need many upper partials.");
    else line ("Warm basses, keys and pads with a stable harmonic spectrum.");
    if (modules.size() > 0) line ("Lineage includes the Open Grid modules: " + [&] { std::string s; for (auto& m : modules) s += (s.empty() ? "" : ", ") + m; return s; }() + ".");
    section ("Known limitations");
    if (d.live) line ("Coefficients are discrete-time, so the timbre can shift slightly between sample rates. Strong PM or fast Sync adds sidebands.");
    else line ("The partial count is fixed at publication; very fast PM and hard Sync add sidebands.");
    line ("CPU grows with the number of operations" + std::string (d.live ? " times the oversampling factor." : " and partials."));
    section ("Measured technical characteristics");
    line ("Tested at " + number (d.rateA) + " Hz and " + number (d.rateB) + " Hz over four pitches, an 8-second held note, FM/PM/Sync probes, "
          "voice isolation and every knob at its extremes.");
    line ("Maximum DC " + number (std::max (d.a.dc, d.b.dc)) + ", peak " + number (std::max (d.a.peak, d.b.peak))
          + ", off-harmonic power fraction " + number (std::max (d.a.aliasFraction, d.b.aliasFraction))
          + (periodic ? ", largest partial detuning " + number (std::max (d.a.pitchCents, d.b.pitchCents)) + " cents" : "")
          + (d.folding ? ", folding power after decimation " + number (*d.folding) : "")
          + ", spectral change on a held note " + number (change)
          + ", CPU " + number (d.nsPerSample) + " ns/sample (test rig).");
    return o.str();
}
} // namespace sg::discovery::graph::oscillator
