#pragma once
// =============================================================================
//  Open Grid - DSP Lab universal graph research
//  * EquationNode        : registry module "equation" running a discovered typed genome (mathematical primitive)
//  * gpu::                : capability-driven GPU primitive registry, CPU / GPU partition of graphs, batched
//                           Vulkan pre-screening of the GPU regions of a whole candidate population
//  * effect evaluation    : internally generated stimuli (impulse, bursts, multitone, sweep, synthetic material)
//  * knowledge            : graph embeddings, structural similarity, learned architecture ranking, adaptive mutation
//                           policy, Pareto / quality-diversity test, persistent knowledge across sessions
//  * standalone export    : a C++ project that runs the graph WITHOUT the Open Grid host (links the Open Grid engine
//                           sources), separate from the host-dependent C++ Code module
// =============================================================================
#include "SGOscillatorModules.h"
#include "SGVulkanTypedGraph.h"
#include "SGDspGraphEvolution.h"

namespace sg::discovery::graph::oscillator::modules
{
namespace typedg = sg::discovery::graph;

//------------------------------------------------------------------------------ equation module (typed genome)
// One input / one output genomes. A phase-domain input is driven by an internal phase (note pitch + FM in Hz); a
// signal-domain input reads In. State (history registers) belongs to each voice and channel and is allocated when
// the module is prepared, never on the audio thread; equation voices run freely across notes like oscillators.
class EquationNode final : public Node
{
public:
    using Node::Node;
    void loadExtra (const ExtraData& d) override
    {
        if (auto it = d.strings.find ("genome"); it != d.strings.end())
        {
            typedg::Individual ind;
            if (typedg::decode (it->second, ind) && ind.graph.inputs.size() == 1 && ind.graph.outputs.size() == 1)
            {
                genome = ind.graph; text = it->second; ready = true;
                // the first four genome coefficients become knobs A..D (normalized to their own ranges)
                for (int k = 0; k < 4 && k < (int) genome.parameters.size(); ++k)
                {
                    const auto& q = genome.parameters[(size_t) k];
                    setParam (1 + k, q.maximum > q.minimum ? (float) ((q.value - q.minimum) / (q.maximum - q.minimum)) : 0.5f);
                }
            }
        }
    }
    void saveExtra (ExtraData& d) const override { if (ready) d.strings["genome"] = text; }
    void reserveVoices (int n) override { wanted = std::max (wanted, n); }      // allocation happens in prepare()
    void prepare (float rate) override { Node::prepare (rate); allocate(); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int v = c.perVoice ? std::clamp (c.voice, 0, std::max (0, wanted - 1)) : 0;
        if (! ready || (size_t) (v * 2 + 1) >= voices.size()) { for (int ch = 0; ch < 2; ++ch) std::fill_n (out[ch], c.n, 0.0f); return; }
        const bool phaseInput = genome.inputs[0] == Domain::phase;
        const double f0 = 440.0 * std::exp2 (((c.vi ? c.vi->pitchEnd : 60.0f) - 69.0) / 12.0);
        const float gain = p (0);
        const int coefficients = std::min (4, (int) genome.parameters.size());
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& voice = voices[(size_t) (v * 2 + ch)];
            double& ph = phase[(size_t) (v * 2 + ch)];
            for (int i = 0; i < c.n; ++i)
            {
                double x;
                if (phaseInput) { ph += (f0 + in[2 + ch][i]) / sr; ph -= std::floor (ph); x = ph; }
                else x = in[ch][i];
                std::array<double, 1> input { x };
                std::array<Tangent, 1> y {};
                // coefficient knobs A..D: their linked inputs carry knob + modulation per sample (audio-rate)
                for (int k = 0; k < coefficients; ++k)
                {
                    const auto& q = genome.parameters[(size_t) k];
                    overrides[(size_t) k] = q.minimum + std::clamp ((double) in[2 * (2 + k) + ch][i], 0.0, 1.0) * (q.maximum - q.minimum);
                }
                const bool ok = voice.step (genome, input, y, size_t (-1), overrides);
                const double v0 = ok && std::isfinite (y[0].value) ? std::clamp (y[0].value, -4.0, 4.0) : 0.0;
                out[ch][i] = (float) (v0 * gain);
            }
        }
    }
    static NodeSpec describe()
    {
        NodeSpec s; s.id = "equation"; s.name = "Equation"; s.cat = Category::Math; s.hidden = true;   // created by DSP Lab with its genome
        s.help = "A mathematical oscillator or processor discovered by DSP Lab (typed graph). Phase-domain equations run from the note pitch plus FM; signal-domain equations process In.";
        s.params = { prm ("Gain", 0, 2, 1), prm ("A", 0, 1, 0.5f), prm ("B", 0, 1, 0.5f), prm ("C", 0, 1, 0.5f), prm ("D", 0, 1, 0.5f) };
        s.ins = { pin ("In", SigType::Audio), pin ("FM", SigType::Audio), pin ("A", SigType::Mod, 1), pin ("B", SigType::Mod, 2),
                  pin ("C", SigType::Mod, 3), pin ("D", SigType::Mod, 4) };
        s.outs = { pout ("Out", SigType::Audio) };
        return s;
    }
    const typedg::Genome& graph() const noexcept { return genome; }
private:
    void allocate()
    {
        if (! ready) return;
        const size_t need = (size_t) std::max (1, wanted) * 2;
        if (voices.size() >= need) return;
        voices.clear(); voices.reserve (need);
        for (size_t k = 0; k < need; ++k) voices.emplace_back (genome);
        phase.assign (need, 0.0);
        overrides.assign (genome.parameters.size(), 0.0);
        for (size_t k = 0; k < overrides.size(); ++k) overrides[k] = genome.parameters[k].value;
    }
    typedg::Genome genome;
    std::string text;
    bool ready = false;
    int wanted = 8;
    std::vector<typedg::Voice> voices;
    std::vector<double> phase, overrides;
};
// an equation from the archive joins a graph: phase equations are sources, signal equations are processors
inline int addEquation (Architecture& a, const Ecosystem& e, std::mt19937& rng)
{
    if (e.equations.empty()) return -1;
    const auto& pick = e.equations[rng() % e.equations.size()];
    typedg::Individual ind;
    if (! typedg::decode (pick.second, ind) || ind.graph.inputs.size() != 1) return -1;
    GNode n; n.type = "equation"; n.script = pick.second; n.origin = pick.first;
    n.role = ind.graph.inputs[0] == Domain::phase ? Role::source : Role::processor;
    n.inPort = 0; n.outPort = 0;
    a.nodes.push_back (n);
    const int k = (int) a.nodes.size() - 1;
    if (n.role == Role::processor)
    {
        // inserted after the current output (serial), signal-domain equations shape what arrives
        a.edges.push_back ({ a.output, audioOut (a.nodes[(size_t) a.output]), k, 0, 1.0f });
        a.output = k;
    }
    else if (a.nodes[(size_t) a.output].role == Role::processor) a.edges.push_back ({ k, 0, a.output, a.nodes[(size_t) a.output].inPort, 0.5f });
    else { a.nodes.pop_back(); return -1; }
    return k;
}

//------------------------------------------------------------------------------ GPU backend registry and partition
namespace gpu
{
enum class Primitive { equation, recurrentEquation, neuralInference, neuralGradient, fft, parameterRefinement, candidateBatch };
struct Capability { Primitive primitive; const char* name; const char* kernel; const char* usedFor; };
// what the existing Vulkan infrastructure can execute (each result is checked against the CPU reference)
inline const std::vector<Capability>& registry()
{
    static const std::vector<Capability> r {
        { Primitive::equation, "Stateless mathematical operators and oscillator equations", "typed graph kernel", "equation populations, equation nodes of graph candidates" },
        { Primitive::recurrentEquation, "Stateful equations (history registers, filters, leaky integrators, delays)", "recurrent typed kernel", "recurrent equation nodes, parameter refinement" },
        { Primitive::neuralInference, "Neural network inference", "neural inference kernel", "neural discovery" },
        { Primitive::neuralGradient, "Neural network training gradients", "neural gradient kernel", "neural discovery training" },
        { Primitive::fft, "FFT / spectral analysis", "radix-2 FFT stage kernel", "spectral analysis of graph renders (hybrid::Spectra)" },
        { Primitive::parameterRefinement, "Parameter optimization", "recurrent typed kernel (batched variants)", "recurrent refinement" },
        { Primitive::candidateBatch, "Parallel candidate evaluation / independent voice batches", "typed kernels, one row per candidate", "population scoring, graph pre-screening" } };
    return r;
}
struct Partition { std::vector<int> gpu, cpu; std::vector<std::string> reasons; };
inline std::optional<Primitive> primitiveFor (const GNode& n)
{
    if (n.type != "equation") return std::nullopt;
    typedg::Individual ind;
    if (! typedg::decode (n.script, ind)) return std::nullopt;
    if (vulkan::typedCompatible (ind.graph)) return Primitive::equation;
    if (vulkan::recurrentCompatible (ind.graph)) return Primitive::recurrentEquation;
    return std::nullopt;
}
// research partition: GPU regions are evaluated in batches across candidates; real-time voices stay on CPU
inline Partition partition (const Architecture& a)
{
    Partition p;
    for (int k = 0; k < (int) a.nodes.size(); ++k)
    {
        if (primitiveFor (a.nodes[(size_t) k])) { p.gpu.push_back (k); continue; }
        p.cpu.push_back (k);
        p.reasons.push_back (moduleName (a.nodes[(size_t) k].type) + ": no GPU primitive (native module)");
    }
    return p;
}
struct Prescreen { std::vector<bool> keep; size_t gpuNodes = 0, cpuNodes = 0; bool usedGpu = false; };
// one batched Vulkan pass over the GPU regions (equation nodes) of every candidate; candidates whose GPU region is
// silent or unstable are dropped before any CPU rendering. Nodes the kernel cannot verify count as CPU work.
inline Prescreen prescreen (const std::vector<Architecture>& candidates, vulkan::Context* context, vulkan::Budget budget,
                            const std::function<bool()>& stop)
{
    Prescreen r; r.keep.assign (candidates.size(), true);
    std::vector<typedg::Individual> population;
    std::vector<size_t> owner;
    for (size_t c = 0; c < candidates.size(); ++c)
        for (const auto& n : candidates[c].nodes)
            if (primitiveFor (n)) { typedg::Individual ind; typedg::decode (n.script, ind); population.push_back (ind); owner.push_back (c); }
            else ++r.cpuNodes;
    if (population.empty() || context == nullptr || budget.backend == vulkan::Backend::cpu) { r.cpuNodes += population.size(); return r; }
    research::ScoutSignals signal {};
    for (size_t i = 0; i < signal.size(); ++i) signal[i] = std::fmod (i * 220.0 / 48000.0, 1.0);     // phase ramp; signal equations see a sawtooth
    const auto scores = vulkan::scoreTyped (*context, population, signal, budget, stop);
    for (size_t k = 0; k < scores.size(); ++k)
    {
        if (! scores[k]) { ++r.cpuNodes; continue; }
        ++r.gpuNodes; r.usedGpu = true;
        if (scores[k]->energy < 1.0e-8 || ! std::isfinite (scores[k]->energy)) r.keep[owner[k]] = false;
    }
    return r;
}
} // namespace gpu

//------------------------------------------------------------------------------ effect architectures
inline Architecture randomEffect (const Ecosystem& e, std::mt19937& rng, int maxNodes = 8)
{
    Architecture a; a.domain = 1; a.envelope = Envelope::none;
    if (addProcessor (a, e, rng) < 0) return {};
    a.output = 0; a.entryNode = 0; a.entryPort = a.nodes[0].inPort;
    const int grow = 1 + (int) (rng() % (unsigned) std::max (1, maxNodes / 2));
    for (int k = 0; k < grow && (int) a.nodes.size() < maxNodes; ++k)
        switch (rng() % 8)
        {
            case 0: case 1: addStage (a, e, rng, false); break;
            case 2: addStage (a, e, rng, true); break;
            case 3: case 4: addModulation (a, e, rng); break;
            case 5: addFeedback (a, rng); break;
            case 6: addCondition (a, e, rng); break;
            default: if (! e.equations.empty() && rng() % 2) addEquation (a, e, rng); else embed (a, e, rng); break;
        }
    return a;
}
struct EffectProfile
{
    bool ok = false;
    double brightnessShift = 0, decay = 0, nonlinearity = 0, motion = 0, wet = 0, novelty = 1, quality = 0, nsPerSample = 0;
    std::vector<double> fingerprint;
    int cell = 0;
    std::string failure;
};
// stimuli generated here (no recordings): 0 impulse, 1 decaying noise bursts, 2 inharmonic multitone, 3 log sweep,
// 4 synthetic material (additive saw chord with tremolo)
inline double stimulus (int kind, int64_t t, float rate)
{
    const double s = (double) t / rate;
    switch (kind)
    {
        case 0: return t == 0 ? 1.0 : 0.0;
        case 1:
        {
            const int64_t period = (int64_t) (rate * 0.125), k = t % period;
            uint32_t x = (uint32_t) (t * 2654435761u + 12345u); x ^= x >> 13; x *= 0x5bd1e995; x ^= x >> 15;
            return (double (x & 0xffff) / 32768.0 - 1.0) * std::exp (-(double) k / (rate * 0.01)) * 0.5;
        }
        case 2: { double y = 0; for (double f : { 220.0, 347.0, 590.0, 1130.0, 2710.0 }) y += 0.15 * std::sin (2 * std::numbers::pi * f * s); return y; }
        case 3: { const double f0 = 40, f1 = 16000, T = 0.5, k = std::log (f1 / f0); return 0.3 * std::sin (2 * std::numbers::pi * f0 * T / k * (std::exp (k * s / T) - 1.0)); }
        default:
        {
            double y = 0;
            for (double f : { 130.81, 164.81, 196.0 }) for (int h = 1; h <= 10; ++h) y += 0.06 / h * std::sin (2 * std::numbers::pi * f * h * s);
            return y * (0.75 + 0.25 * std::sin (2 * std::numbers::pi * 4.0 * s));
        }
    }
}
inline double centroid (const std::vector<float>& x, int off, int n)
{
    const auto p = bench::detail::power (x, off, n);
    double t = 0, c = 0; for (size_t j = 1; j < p.size(); ++j) { t += p[j]; c += p[j] * std::log2 ((double) j); }
    return t > 1e-14 ? c / t : 0.0;
}
inline EffectProfile evaluateEffect (const Architecture& a, float rate, const std::function<bool()>& stop, const std::vector<std::vector<double>>& known = {})
{
    EffectProfile r;
    const int len = (int) (rate * 0.5f), tail = (int) (rate * 0.5f);
    std::array<std::vector<float>, 5> outs, ins;
    const auto t0 = std::chrono::steady_clock::now();
    for (int kind = 0; kind < 5; ++kind)
    {
        if (stop()) { r.failure = "stopped"; return r; }
        auto n = factory (a, rate)();
        if (! n) { r.failure = "does not compile"; return r; }
        bench::detail::Rig rig (std::move (n), rate);
        int64_t start = -1;
        rig.render (len + tail, [&] (int64_t t) { if (start < 0) start = t; const int64_t u = t - start; return u < len ? (float) stimulus (kind, u, rate) : 0.0f; });
        outs[(size_t) kind] = rig.L;
        ins[(size_t) kind].resize ((size_t) (len + tail));
        for (int i = 0; i < len + tail; ++i) ins[(size_t) kind][(size_t) i] = i < len ? (float) stimulus (kind, i, rate) : 0.0f;
        double eIn = 0, eOut = 0, eTail = 0;
        for (int i = 0; i < len + tail; ++i)
        {
            const float y = rig.L[(size_t) i];
            if (! std::isfinite (y) || std::abs (y) > 4.0f) { r.failure = "unbounded output"; return r; }
            if (i < len) { eIn += ins[(size_t) kind][(size_t) i] * ins[(size_t) kind][(size_t) i]; eOut += y * y; }
            else if (i >= len + tail - (int) (rate * 0.1f)) eTail += y * y;
        }
        if (kind != 0 && eOut < 1e-4 * eIn) { r.failure = "silent"; return r; }
        if (eTail / (rate * 0.1) > 4.0 * std::max (eOut / len, 1e-9)) { r.failure = "runaway tail"; return r; }
    }
    r.nsPerSample = std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - t0).count() / (5.0 * (len + tail));
    // wet: 1 - |correlation| with the dry synthetic material
    {
        const auto& x = ins[4]; const auto& y = outs[4];
        double xy = 0, xx = 0, yy = 0; for (int i = 0; i < len; ++i) { xy += x[(size_t) i] * y[(size_t) i]; xx += x[(size_t) i] * x[(size_t) i]; yy += y[(size_t) i] * y[(size_t) i]; }
        r.wet = 1.0 - std::abs (xy) / std::sqrt (std::max (xx * yy, 1e-18));
    }
    r.brightnessShift = centroid (outs[4], 4096, 8192) - centroid (ins[4], 4096, 8192);
    // impulse response length to -40 dB
    {
        const auto& y = outs[0]; double peak = 0; for (float v : y) peak = std::max (peak, (double) std::abs (v));
        int last = 0; for (int i = 0; i < (int) y.size(); ++i) if (std::abs (y[(size_t) i]) > peak * 0.01) last = i;
        r.decay = (double) last / rate;
    }
    // nonlinearity: multitone output power away from the stimulus partials
    {
        const int N = 16384; const auto p = bench::detail::power (outs[2], 2048, N);
        double tot = 0, off = 0;
        for (size_t j = 1; j < p.size(); ++j)
        {
            const double hz = (double) j * rate / N; bool onTone = false;
            for (double f : { 220.0, 347.0, 590.0, 1130.0, 2710.0 }) onTone |= std::abs (hz - f) < 3.0 * rate / N;
            tot += p[j]; if (! onTone) off += p[j];
        }
        r.nonlinearity = tot > 0 ? off / tot : 0;
    }
    // motion: change of the transfer over time (synthetic material, first vs second quarter)
    {
        const auto a1 = bench::detail::power (outs[4], 0, 4096), a2 = bench::detail::power (outs[4], 8192, 4096);
        double t1 = 0, t2 = 0, d = 0; for (size_t j = 1; j < a1.size(); ++j) { t1 += a1[j]; t2 += a2[j]; }
        if (t1 > 0 && t2 > 0) for (size_t j = 1; j < a1.size(); ++j) d += std::abs (a1[j] / t1 - a2[j] / t2);
        r.motion = d * 0.5;
    }
    // fingerprint: behaviour + 16 log bands of the impulse response
    r.fingerprint = { r.brightnessShift / 4, std::min (1.0, r.decay * 2), r.nonlinearity, r.motion, r.wet };
    {
        const auto p = bench::detail::power (outs[0], 0, 8192);
        std::array<double, 16> bands {}; double t = 0;
        for (size_t j = 1; j < p.size(); ++j) { bands[(size_t) std::min (15, (int) (1.3 * std::log2 ((double) j)))] += p[j]; t += p[j]; }
        for (double b : bands) r.fingerprint.push_back (t > 0 ? b / t : 0);
    }
    for (const auto& k : known)
    {
        double d = 0; for (size_t i = 0; i < std::min (k.size(), r.fingerprint.size()); ++i) d += std::abs (k[i] - r.fingerprint[i]);
        r.novelty = std::min (r.novelty, d / 3.0);
    }
    if (r.wet < 0.02) { r.failure = "indistinguishable from the dry signal"; return r; }
    const auto bucket = [] (double v, double lo, double hi) { return v < lo ? 0 : v < hi ? 1 : 2; };
    r.cell = bucket (r.brightnessShift, -0.3, 0.3) * 9 + bucket (r.decay, 0.02, 0.2) * 3 + bucket (r.nonlinearity, 0.01, 0.1);
    r.quality = r.novelty + 0.3 * r.wet + 0.2 * std::min (1.0, r.motion * 5) - 0.05 * std::log10 (std::max (1.0, r.nsPerSample));
    r.ok = true;
    return r;
}

inline std::string equationText (const std::string& genome);                            // SGGraphInvention.h
inline std::string inventEffectName (const Architecture& a, const EffectProfile& p, const std::string& tag)
{
    const std::string adj = p.motion > 0.15 ? "Moving" : p.nonlinearity > 0.1 ? "Harmonic" : p.decay > 0.2 ? "Resonant" : p.brightnessShift > 0.3 ? "Bright" : p.brightnessShift < -0.3 ? "Dark" : "Subtle";
    const std::string core = a.count (Role::feedback) ? "Feedback" : std::any_of (a.nodes.begin(), a.nodes.end(), [] (const GNode& n) { return n.type == "equation"; }) ? "Equation"
                           : a.count (Role::gate) ? "Gated" : a.count (Role::modulator) ? "Modulated" : "Shaping";
    const std::string noun = a.subsystems.empty() ? (a.nodes.size() > 4 ? "Network" : "Processor") : "System";
    return adj + " " + core + " " + noun + " " + tag;
}
inline std::string documentEffect (const Architecture& a, const std::string& name, const EffectProfile& p, const std::string& nativeWhy, const std::string& standaloneWhy)
{
    std::ostringstream o;
    const auto line = [&] (const std::string& s) { o << "\n// " << s; };
    const auto section = [&] (const std::string& s) { o << "\n//\n// " << s << ":"; };
    o << name << " is an effect graph of " << a.nodes.size() << " executing Open Grid nodes discovered by DSP Lab from internally generated stimuli; it processes the input in stereo.";
    section ("Signal flow");
    for (int i = 0; i < (int) a.nodes.size(); ++i)
    {
        std::string feeds; for (const auto& e : a.edges) if (e.from == i) feeds += (feeds.empty() ? "" : ", ") + std::string ("node ") + std::to_string (e.to + 1);
        line ("Node " + std::to_string (i + 1) + ": " + moduleName (a.nodes[(size_t) i].type) + (i == a.entryNode ? " (input)" : "") + (feeds.empty() ? "" : " -> " + feeds) + (i == a.output ? " -> Out" : ""));
    }
    section ("Mathematical and DSP principles");
    bool anyEq = false;
    for (const auto& n : a.nodes)
        if (n.type == "equation") { anyEq = true; line (originText (n.origin) + ": " + equationText (n.script)); }
    if (! anyEq) line ("The processing comes from the participating modules' own algorithms.");
    if (a.count (Role::feedback)) line (std::to_string (a.count (Role::feedback)) + " Feedback path(s) recirculate signal one internal block later (recursion without algebraic loops).");
    if (a.count (Role::modulator)) line (std::to_string (a.count (Role::modulator)) + " modulator(s) make the transfer time-varying.");
    if (a.count (Role::gate)) line ("Gated stages switch branches under modulation (conditional routing).");
    section ("Distinctive behavior");
    line (p.motion > 0.15 ? "Strongly time-varying transfer." : p.nonlinearity > 0.1 ? "Level-dependent: it creates new partials." : p.decay > 0.2 ? "Long resonant or reverberant tail."
          : "Mostly static spectral shaping.");
    section ("Measured behavior");
    line ("Impulse response length to -40 dB " + number (p.decay) + " s; brightness shift " + number (p.brightnessShift) + " octaves; nonlinear (new partial) power "
          + number (p.nonlinearity) + "; time variance " + number (p.motion) + "; difference from the dry signal " + number (p.wet) + "; novelty " + number (p.novelty) + ".");
    line ("Stimuli: impulse, decaying noise bursts, inharmonic multitone, logarithmic sweep and a synthetic chord with tremolo, each followed by silence (tails are checked for runaway).");
    section ("Generated code");
    line (nativeWhy.empty() ? "Native C++ composition (stereo, runs the registered modules through the Open Grid host)." : "Native C++ composition: " + nativeWhy + ".");
    line (standaloneWhy.empty() ? "Standalone C++ project (Open Grid engine sources, no host) written with C++ output." : "Standalone C++ project: " + standaloneWhy + ".");
    section ("Musical applications");
    line (p.motion > 0.15 ? "Modulation effects, evolving textures and movement on static sources." : p.nonlinearity > 0.1 ? "Saturation, harmonic enrichment and aggressive coloration."
          : p.decay > 0.2 ? "Ambience, resonant tails and pinged textures." : "Tone shaping and coloration.");
    section ("Measured quality and computational cost");
    line ("Bounded for every stimulus, tails decay, " + number (p.nsPerSample) + " ns/sample in the test rig.");
    section ("Known limitations");
    line ("CPU is the sum of the participating modules; registry modules run on CPU. Controls are the modules' own knobs on the grid. Behavior labels classify measurements and are not claims of novelty.");
    section ("Research lineage");
    line (a.subsystems.empty() ? "Found in this session." : "Reuses earlier discoveries: " + [&] { std::string l; for (const auto& s : a.subsystems) l += (l.empty() ? "" : ", ") + s; return l; }() + ".");
    return o.str();
}

//------------------------------------------------------------------------------ cumulative knowledge
constexpr int kEmbed = 64;
using Embedding = std::array<double, kEmbed>;
inline Embedding embedding (const Architecture& a)
{
    Embedding v {};
    const auto h = [] (const std::string& s) { return (size_t) (std::hash<std::string>{} (s) % (kEmbed - 12)); };
    for (const auto& n : a.nodes) v[h ("n" + n.type)] += 1.0;
    for (const auto& e : a.edges) v[h ("e" + a.nodes[(size_t) e.from].type + ">" + a.nodes[(size_t) e.to].type)] += 0.7;
    const int base = kEmbed - 12;
    for (int r = 0; r < 5; ++r) v[(size_t) (base + r)] = a.count ((Role) r);
    v[base + 5] = (double) a.nodes.size() / 8.0; v[base + 6] = (double) a.edges.size() / 8.0;
    v[base + 7] = (double) a.subsystems.size(); v[base + 8] = std::log2 ((double) a.oversample) + (double) a.regions.size();
    v[base + 9] = a.domain; v[base + 10] = (double) a.envelope;
    double nrm = 0; for (double x : v) nrm += x * x; nrm = std::sqrt (nrm);
    if (nrm > 0) for (auto& x : v) x /= nrm;
    return v;
}
inline double similarity (const Embedding& a, const Embedding& b) { double s = 0; for (int i = 0; i < kEmbed; ++i) s += a[(size_t) i] * b[(size_t) i]; return s; }
// learned architecture ranking: an online logistic model of "this graph will be accepted"
struct Ranker
{
    std::array<double, kEmbed + 1> w {};
    int samples = 0;
    double predict (const Embedding& x) const { double z = w[kEmbed]; for (int i = 0; i < kEmbed; ++i) z += w[(size_t) i] * x[(size_t) i]; return 1.0 / (1.0 + std::exp (-z)); }
    void learn (const Embedding& x, double target, double rate = 0.1)
    {
        const double g = target - predict (x);
        for (int i = 0; i < kEmbed; ++i) w[(size_t) i] += rate * g * x[(size_t) i];
        w[kEmbed] += rate * g; ++samples;
    }
};
// adaptive mutation policy: per-operation value estimates with an exploration bonus (UCB1)
struct MutationPolicy
{
    std::array<double, mutationOps> value {}, count {};
    int choose (std::mt19937& rng) const
    {
        double total = 1; for (double c : count) total += c;
        int best = (int) (rng() % mutationOps); double score = -1e9;
        for (int k = 0; k < mutationOps; ++k)
        {
            const double s = count[(size_t) k] < 1 ? 1e6 + unit (rng) : value[(size_t) k] + std::sqrt (2.0 * std::log (total) / count[(size_t) k]);
            if (s > score) { score = s; best = k; }
        }
        return best;
    }
    void reward (int op, double r) { if (op < 0 || op >= mutationOps) return; count[(size_t) op] += 1; value[(size_t) op] += (r - value[(size_t) op]) / count[(size_t) op]; }
};
// multi-objective quality-diversity: quality, novelty, cost (lower is better) - non-dominated candidates survive
struct Objectives { double quality = 0, novelty = 0, cost = 0; };
inline bool dominates (const Objectives& a, const Objectives& b)
{
    return a.quality >= b.quality && a.novelty >= b.novelty && a.cost <= b.cost && (a.quality > b.quality || a.novelty > b.novelty || a.cost < b.cost);
}
// persistent research knowledge shared by every experiment (voice graphs and effect graphs)
struct Knowledge
{
    Ranker ranker[2];
    MutationPolicy policy[2];
    std::vector<std::vector<double>> effectFingerprints, filterFingerprints;
    // research progress per discovery kind (voice, effect, filter): (measured, accepted) per generation, so the
    // acceptance rate per measured candidate - a comparable budget - can be compared across sessions
    std::array<std::vector<std::pair<int, int>>, 3> progress;
    void recordProgress (int kind, int measured, int accepted)
    {
        if (kind < 0 || kind > 2 || measured <= 0) return;
        auto& p = progress[(size_t) kind]; p.push_back ({ measured, accepted });
        if (p.size() > 4096) p.erase (p.begin());
    }
    std::string trend (int kind) const
    {
        if (kind < 0 || kind > 2) return {};
        const auto& p = progress[(size_t) kind];
        if (p.size() < 4) return "research progress: " + std::to_string (p.size()) + " generations recorded";
        const size_t w = std::min<size_t> (10, p.size() / 2);
        const auto rate = [&] (size_t from, size_t to) { double m = 0, a = 0; for (size_t i = from; i < to; ++i) { m += p[i].first; a += p[i].second; } return m > 0 ? a / m : 0.0; };
        const double early = rate (0, w), late = rate (p.size() - w, p.size());
        std::ostringstream o; o << std::fixed << std::setprecision (1);
        o << "acceptance per measured candidate: first " << w << " generations " << early * 100.0 << " %, last " << w << " " << late * 100.0 << " % (" << p.size() << " generations)";
        return o.str();
    }
    std::string save() const
    {
        std::ostringstream o; o << std::setprecision (9) << "GK3";
        for (int d = 0; d < 2; ++d)
        {
            o << ' ' << ranker[d].samples; for (double x : ranker[d].w) o << ' ' << x;
            for (int k = 0; k < mutationOps; ++k) o << ' ' << policy[d].value[(size_t) k] << ' ' << policy[d].count[(size_t) k];
        }
        for (const auto* list : { &effectFingerprints, &filterFingerprints })
        {
            o << ' ' << list->size();
            for (const auto& f : *list) { o << ' ' << f.size(); for (double x : f) o << ' ' << x; }
        }
        for (const auto& p : progress) { o << ' ' << p.size(); for (const auto& [m, a] : p) o << ' ' << m << ' ' << a; }
        return o.str();
    }
    bool load (const std::string& text)
    {
        std::istringstream in (text); std::string tag;
        if (! (in >> tag) || (tag != "GK1" && tag != "GK2" && tag != "GK3")) return false;
        Knowledge k;
        for (int d = 0; d < 2; ++d)
        {
            if (! (in >> k.ranker[d].samples)) return false;
            for (auto& x : k.ranker[d].w) if (! (in >> x)) return false;
            for (int j = 0; j < mutationOps; ++j) if (! (in >> k.policy[d].value[(size_t) j] >> k.policy[d].count[(size_t) j])) return false;
        }
        for (auto* list : { &k.effectFingerprints, &k.filterFingerprints })
        {
            if (list == &k.filterFingerprints && tag == "GK1") break;
            size_t n = 0; if (! (in >> n) || n > 4096) return false;
            for (size_t i = 0; i < n; ++i) { size_t m = 0; if (! (in >> m) || m > 256) return false; std::vector<double> f (m); for (auto& x : f) if (! (in >> x)) return false; list->push_back (std::move (f)); }
        }
        if (tag == "GK3")
            for (auto& p : k.progress)
            {
                size_t n = 0; if (! (in >> n) || n > 4096) return false;
                for (size_t i = 0; i < n; ++i) { int m = 0, a = 0; if (! (in >> m >> a)) return false; p.push_back ({ m, a }); }
            }
        *this = std::move (k);
        return true;
    }
};
// proposals ranked before anything is rendered: policy-chosen mutations, learned ranking, structural novelty
struct Proposal { Architecture arch; int op = -1; double rank = 0; };
inline std::vector<Proposal> propose (const std::vector<Architecture>& elites, const Ecosystem& e, std::mt19937& rng, int count, int maxNodes,
                                      Knowledge& knowledge, int domain)
{
    std::vector<Proposal> out;
    std::vector<Embedding> known; for (const auto& el : elites) known.push_back (embedding (el));
    for (int k = 0; k < count * 3 && (int) out.size() < count * 3; ++k)
    {
        Proposal p;
        if (elites.empty() || rng() % 4 == 0) p.arch = domain == 1 ? randomEffect (e, rng, maxNodes) : random (e, rng, maxNodes);
        else if (rng() % 3 == 0) p.arch = crossover (elites[rng() % elites.size()], elites[rng() % elites.size()], rng);
        else
        {
            const int op = knowledge.policy[domain].choose (rng);
            p.arch = mutate (elites[rng() % elites.size()], e, rng, maxNodes, op, &p.op);
            if (rng() % 3 == 0) p.arch = mutate (p.arch, e, rng, maxNodes);           // hierarchical / compound steps
        }
        if (! p.arch.valid()) continue;
        const auto x = embedding (p.arch);
        double nearest = 0; for (const auto& kx : known) nearest = std::max (nearest, similarity (x, kx));
        p.rank = knowledge.ranker[domain].predict (x) + 0.5 * (1.0 - nearest);         // learned ranking + structural novelty
        out.push_back (std::move (p));
    }
    std::sort (out.begin(), out.end(), [] (const Proposal& a, const Proposal& b) { return a.rank > b.rank; });
    if ((int) out.size() > count) out.resize ((size_t) count);
    return out;
}

//------------------------------------------------------------------------------ standalone C++ export (no Open Grid host)
// The project contains the graph and a small C++ API; it builds the Open Grid engine from its sources (pass
// OPEN_GRID_SOURCE to CMake), so every module runs its real implementation. Modules whose implementation needs the
// plug-in layer (JUCE: hosted plug-ins, file players, JUCE dsp modules, Resonator) or a runtime C++ compiler are
// refused with the reason - nothing is approximated.
inline const std::set<std::string>& hostOnlyModules()
{
    static const std::set<std::string> s { "resonator", "file_player", "file_recorder", "vst_plugin", "convolver", "noise_gate", "band_split",
                                           "juce_compressor", "juce_limiter", "juce_reverb", "juce_tpt_filter", "cpp_code" };
    return s;
}
inline std::vector<std::pair<std::string, std::string>> standaloneProject (const Architecture& a, const std::string& title, const std::vector<Control>& controls, std::string& why)
{
    for (const auto& n : a.nodes)
        if (hostOnlyModules().count (n.type)) { why = "the " + moduleName (n.type) + " module needs the Open Grid plug-in layer (JUCE / runtime compiler)"; return {}; }
    auto description = "OGARCH " + encode (a);
    if (description.find (")SGG\"") != std::string::npos) { why = "the graph description cannot be embedded"; return {}; }
    {
        std::string list; int count = 0;
        for (const auto& c : controls)
        {
            auto n = c.node >= 0 && c.node < (int) a.nodes.size() ? Registry::get().create (a.nodes[(size_t) c.node].type) : nullptr;
            if (! n || c.param >= n->numParams()) continue;                       // same filter as the control table below
            list += " " + std::to_string (c.node) + " " + std::to_string (c.param); ++count;
        }
        if (count) description += "\nCONTROLS " + std::to_string (count) + list;      // sample-accurate control modulation
    }
    std::string names, nodes, params, mins, maxs, defs;
    for (size_t k = 0; k < controls.size(); ++k)
    {
        auto n = Registry::get().create (a.nodes[(size_t) controls[k].node].type);
        if (! n || controls[k].param >= n->numParams()) continue;
        const auto& ps = n->spec.params[(size_t) controls[k].param];
        const std::string sep = names.empty() ? "" : ", ";
        names += sep + "\"" + controls[k].name + "\""; nodes += sep + std::to_string (controls[k].node); params += sep + std::to_string (controls[k].param);
        mins += sep + num (ps.minV); maxs += sep + num (ps.maxV);
        float def = ps.defV; for (const auto& [i, v] : a.nodes[(size_t) controls[k].node].params) if (i == controls[k].param) def = v;
        defs += sep + num (def);
    }
    const bool any = ! names.empty();
    std::vector<std::pair<std::string, std::string>> files;
    files.push_back ({ "OpenGridGraph.h",
        "#pragma once\n// " + title + " - generated by Open Grid DSP Lab. Runs without the Open Grid host.\n"
        "// Real-time use: call prepare() outside the audio callback; process() / noteOn() / noteOff() / setControl() do not allocate.\n"
        "class OpenGridGraph\n{\npublic:\n    OpenGridGraph();\n    ~OpenGridGraph();\n"
        "    bool prepare (double sampleRate);                       // builds and compiles the graph (not real-time)\n"
        "    void noteOn (float midiPitch, float velocity);          // voices: start a note (effects ignore notes)\n"
        "    void noteOff();\n"
        "    int numControls() const;\n    const char* controlName (int index) const;\n    float controlMin (int index) const;\n    float controlMax (int index) const;\n    float controlDefault (int index) const;\n"
        "    void setControl (int index, float value);\n"
        "    void process (const float* const* input, float* const* output, int numSamples);   // stereo in / out\n"
        "    // modulation[k]: sample-accurate modulation of control k (-1..1 = its full range), nullptr entries allowed\n"
        "    void process (const float* const* input, float* const* output, int numSamples, const float* const* modulation);\n"
        "    int latencySamples() const;\nprivate:\n    void* graph = nullptr;\n    double rate = 0;\n};\n" });
    std::string cpp = "// " + title + " - generated by Open Grid DSP Lab (standalone graph, Open Grid engine sources)\n"
        "#include \"OpenGridGraph.h\"\n#include \"SGGraphUniversal.h\"\n\nnamespace\n{\n"
        "const char* const kGraph = R\"SGG(" + description + ")SGG\";\n";
    cpp += any ? "const char* const kNames[] = { " + names + " };\nconst int kNode[] = { " + nodes + " }, kParam[] = { " + params + " };\n"
               "const float kMin[] = { " + mins + " }, kMax[] = { " + maxs + " }, kDef[] = { " + defs + " };\n"
               : "const char* const kNames[] = { \"\" };\nconst int kNode[] = { -1 }, kParam[] = { -1 };\nconst float kMin[] = { 0 }, kMax[] = { 1 }, kDef[] = { 0 };\n";
    cpp += "constexpr int kCount = " + std::to_string (any ? controls.size() : 0) + ";\n"
           "namespace host = sg::discovery::graph::oscillator::modules::host;\n}\n\n"
           "OpenGridGraph::OpenGridGraph() = default;\nOpenGridGraph::~OpenGridGraph() { if (graph != nullptr) host::destroy (graph); }\n"
           "bool OpenGridGraph::prepare (double sampleRate)\n{\n    if (graph != nullptr) { host::destroy (graph); graph = nullptr; }\n"
           "    rate = sampleRate;\n    if (! host::prepare (kGraph, sampleRate, 1)) return false;\n    graph = host::create (kGraph, sampleRate);\n"
           "    for (int k = 0; graph != nullptr && k < kCount; ++k) host::setParam (graph, kNode[k], kParam[k], kDef[k]);\n    return graph != nullptr;\n}\n"
           "void OpenGridGraph::noteOn (float midiPitch, float velocity) { if (graph != nullptr) host::note (graph, midiPitch, velocity, 1); }\n"
           "void OpenGridGraph::noteOff() { if (graph != nullptr) host::note (graph, 0.0f, 0.0f, 0); }\n"
           "int OpenGridGraph::numControls() const { return kCount; }\n"
           "const char* OpenGridGraph::controlName (int i) const { return i >= 0 && i < kCount ? kNames[i] : \"\"; }\n"
           "float OpenGridGraph::controlMin (int i) const { return i >= 0 && i < kCount ? kMin[i] : 0.0f; }\n"
           "float OpenGridGraph::controlMax (int i) const { return i >= 0 && i < kCount ? kMax[i] : 0.0f; }\n"
           "float OpenGridGraph::controlDefault (int i) const { return i >= 0 && i < kCount ? kDef[i] : 0.0f; }\n"
           "void OpenGridGraph::setControl (int i, float v) { if (graph != nullptr && i >= 0 && i < kCount) host::setParam (graph, kNode[i], kParam[i], v); }\n"
           "void OpenGridGraph::process (const float* const* in, float* const* out, int n)\n{\n"
           "    if (graph == nullptr) { for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < n; ++i) out[ch][i] = 0.0f; return; }\n"
           "    host::process (graph, in, in != nullptr ? 2 : 0, out, 2, n, -1);\n}\n"
           "void OpenGridGraph::process (const float* const* in, float* const* out, int n, const float* const* modulation)\n{\n"
           "    if (graph == nullptr) { for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < n; ++i) out[ch][i] = 0.0f; return; }\n"
           "    host::processModulated (graph, in, in != nullptr ? 2 : 0, out, 2, n, -1, modulation, kCount);\n}\n"
           "int OpenGridGraph::latencySamples() const { return graph != nullptr ? host::latency (graph) : 0; }\n";
    files.push_back ({ "OpenGridGraph.cpp", cpp });
    files.push_back ({ "CMakeLists.txt",
        "# " + title + " - standalone Open Grid graph (generated by DSP Lab)\n"
        "#   cmake -S . -B build -DOPEN_GRID_SOURCE=/path/to/OpenGrid && cmake --build build --config Release\n"
        "cmake_minimum_required(VERSION 3.20)\nproject(OpenGridGraph LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 20)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\n"
        "if(NOT OPEN_GRID_SOURCE)\n  message(FATAL_ERROR \"Set OPEN_GRID_SOURCE to the Open Grid source folder (it contains Source/Core).\")\nendif()\n"
        "file(GLOB OG_CORE ${OPEN_GRID_SOURCE}/Source/Core/*.cpp)\n"
        "list(FILTER OG_CORE EXCLUDE REGEX \"SGModules(V27|V33|V44|Graph)\\\\.cpp$\")   # compiled inside SGEngine.cpp\n"
        "list(FILTER OG_CORE EXCLUDE REGEX \"SGResonator\\\\.cpp$\")                   # JUCE module, not used by this graph\n"
        "add_library(open_grid_graph STATIC OpenGridGraph.cpp ${OG_CORE} ${OPEN_GRID_SOURCE}/Tools/test_stub_resonator.cpp)\n"
        "target_include_directories(open_grid_graph PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${OPEN_GRID_SOURCE}/Source/Core)\n"
        "target_compile_definitions(open_grid_graph PUBLIC _USE_MATH_DEFINES NOMINMAX)\nfind_package(Threads REQUIRED)\n"
        "target_link_libraries(open_grid_graph PUBLIC Threads::Threads ${CMAKE_DL_LIBS})\n"
        "if(MSVC)\n  target_compile_options(open_grid_graph PRIVATE /bigobj /utf-8 /EHsc)\nendif()\n" });
    files.push_back ({ "README.md",
        "# " + title + "\n\nGenerated by Open Grid DSP Lab. This folder runs the discovered graph **without the Open Grid host**: `OpenGridGraph` "
        "builds the graph with the Open Grid engine compiled from its own sources (set `OPEN_GRID_SOURCE`). Every module runs its real "
        "implementation; nothing is approximated. The graph includes " + std::to_string (a.nodes.size()) + " nodes"
        + (a.oversample > 1 ? ", whole-graph " + std::to_string (a.oversample) + "x oversampling" : std::string())
        + (a.regions.empty() ? std::string() : ", " + std::to_string (a.regions.size()) + " oversampled region(s)") + ".\n\n"
        "Call `prepare()` outside the audio callback. `process()` takes and returns stereo buffers.\n\n"
        "Dependency: the Open Grid engine sources (same licence as Open Grid). JUCE is not needed for this graph.\n" });
    return files;
}
} // namespace sg::discovery::graph::oscillator::modules
#include "SGGraphInvention.h"     // math / filter invention, oscillator continuity, research vocabulary
