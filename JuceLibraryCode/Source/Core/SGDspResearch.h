#pragma once

#include "SGDspDiscovery.h"
#include "SGDspLab.h"
#include "SGDspGraphGenome.h"

namespace sg::research
{
enum class Objective { dynamics, spectralContrast };

inline const char* name (Objective objective)
{
    return objective == Objective::dynamics ? "Level-dependent processing" : "Spectral contrast";
}

inline unsigned roundSeed (unsigned seed, int round, bool topology)
{
    return seed + 0x9e3779b9u * (2u * static_cast<unsigned> (round) + (topology ? 2u : 1u));
}

struct Behavior
{
    double difference = 0, contrast = 0;
    bool valid = false;
};

inline constexpr int probeFrames = 4096;
inline constexpr int cellCount = 32;

inline Behavior measure (const bench::Factory& factory, float rate, unsigned seed, Objective objective)
{
    if (! std::isfinite (rate) || rate < 8000 || rate > 384000) return {};
    std::array<double, 2> ratio {}, residual {};
    for (int probe = 0; probe < 2; ++probe)
    {
        auto node = factory();
        if (node == nullptr) return {};
        bench::detail::Rig rig (std::move (node), rate);
        const double reportedLatency = rig.n->latencySamples();
        const int latency = std::isfinite (reportedLatency)
            ? static_cast<int> (std::lround (std::clamp (reportedLatency, 0.0, 16384.0))) : 0;
        std::vector<float> excitation (size_t (probeFrames + latency));
        const double phase = (seed % 4093) * (6.283185307179586 / 4093.0);
        const double low = 190.0 + (seed % 271);
        const double fundamental = objective == Objective::spectralContrast && probe == 1
            ? rate * (0.12 + (seed % 97) * 0.00055) : low;
        const double amplitude = objective == Objective::dynamics && probe == 0 ? 0.14 : 0.62;
        for (int i = 0; i < int (excitation.size()); ++i)
        {
            const double t = i / double (rate);
            const double sine = std::sin (6.283185307179586 * fundamental * t + phase);
            const double overtone = std::sin (6.283185307179586 * fundamental * 1.47 * t - phase);
            excitation[i] = static_cast<float> (amplitude * (0.74 * sine + 0.26 * overtone));
        }
        rig.render (int (excitation.size()), [&] (int64_t i) { return excitation[size_t (i)]; });
        double inputEnergy = 0, outputEnergy = 0, cross = 0;
        for (int i = 0; i < probeFrames; ++i)
        {
            const auto left = rig.L[i + latency], right = rig.R[i + latency];
            if (! std::isfinite (left) || ! std::isfinite (right)
                || std::abs (left) > 2.0f || std::abs (right) > 2.0f) return {};
            if (i < probeFrames / 4) continue;
            const double x = excitation[i], y = left;
            inputEnergy += x * x;
            outputEnergy += y * y;
            cross += x * y;
        }
        if (inputEnergy < 1e-8 || outputEnergy < 1e-8) return {};
        ratio[probe] = std::sqrt (outputEnergy / inputEnergy);
        residual[probe] = std::sqrt (std::clamp (1 - cross * cross / (inputEnergy * outputEnergy), 0.0, 1.0));
    }
    return { (residual[0] + residual[1]) * 0.5,
             std::min (24.0, std::abs (20 * std::log10 (ratio[1] / ratio[0]))), true };
}

inline int cellFor (const Behavior& b, bool topology)
{
    const int difference = std::clamp (int (b.difference * 4), 0, 3);
    const int contrast = std::clamp (int (b.contrast / 3), 0, 3);
    return difference * 4 + contrast + (topology ? 16 : 0);
}

inline double score (const Behavior& selection, const Behavior& validation)
{
    return std::min (selection.contrast, validation.contrast);
}

inline bool qualifies (const Behavior& selection, const Behavior& validation)
{
    return selection.valid && validation.valid && score (selection, validation) >= 0.5;
}

inline constexpr int scoutFrames = 128;
using ScoutSignals = std::array<double, 2 * scoutFrames>;

inline ScoutSignals scoutSignals (float rate, unsigned seed, Objective objective)
{
    ScoutSignals signals;
    const double phase = (seed % 4093) * (6.283185307179586 / 4093.0);
    for (int p = 0; p < 2; ++p)
    {
        const double frequency = objective == Objective::spectralContrast && p == 1 ? 0.13 : 320.0 / rate;
        const double level = objective == Objective::dynamics && p == 0 ? 0.14 : 0.62;
        for (int i = 0; i < scoutFrames; ++i)
            signals[p * scoutFrames + i] = level * std::sin (6.283185307179586 * frequency * i + phase);
    }
    return signals;
}

template <class Sample>
double scoreScout (const ScoutSignals& signals, Sample sample, int frames = scoutFrames, double feedback = 0.25)
{
    std::array<double, 2> gain {};
    for (int p = 0; p < 2; ++p)
    {
        double state = 0, inputEnergy = 0, outputEnergy = 0;
        for (int i = p * scoutFrames; i < p * scoutFrames + frames; ++i)
        {
            const double x = signals[i], y = sample (i, state);
            state = y * feedback;
            inputEnergy += x * x;
            outputEnergy += y * y;
        }
        if (! std::isfinite (outputEnergy) || outputEnergy < 1e-5) return 1.0;
        gain[p] = std::sqrt (outputEnergy / inputEnergy);
    }
    return -std::min (24.0, std::abs (20 * std::log10 (gain[1] / gain[0]))) / 24;
}

inline double scoutSample (const discovery::Program& program, double sample, double state, discovery::State* local = nullptr)
{
    return std::clamp (program.scale * discovery::sample (program, sample, state, local), -1.0, 1.0);
}

inline double scoreProgram (const discovery::Program& program, const ScoutSignals& signals)
{
    discovery::State local {};
    return scoreScout (signals, [&] (int i, double memory)
    {
        if (i % scoutFrames == 0) local = {};
        return scoutSample (program, signals[i], memory, &local);
    }, scoutFrames, program.feedback);
}
inline bench::Factory scriptFactory (const std::string& code)
{
    return [code]() -> std::unique_ptr<Node>
    {
        auto node = Registry::get().create ("script");
        auto* script = dynamic_cast<ScriptNode*> (node.get());
        if (script == nullptr || ! script->applySource (code)->ok()) return {};
        return node;
    };
}

struct ExportCheck { bool valid = false; double maxError = 0; };

inline bool verifyVoiceIsolation (const bench::Factory& factory, float rate, const std::function<bool()>& stop)
{
    auto shared = factory(), a = factory(), b = factory();
    if (! shared || ! a || ! b) return false;
    bench::detail::Rig synth (std::move (shared), rate), first (std::move (a), rate), second (std::move (b), rate);
    synth.n->reserveVoices (2);
    std::array<bench::detail::Rig*, 2> reference { &first, &second };
    for (int i = 0; i < 2; ++i)
    {
        const float note = i == 0 ? 57.0f : 76.0f;
        const float velocity = i == 0 ? 0.35f : 0.81f;
        reference[i]->vi.velocity = synth.vi.velocity = velocity;
        synth.voice = i;
        synth.noteOn (note);
        reference[i]->noteOn (note);
    }
    double observed = 0;
    for (int block = 0; block < 128; ++block)
        for (int i = 0; i < 2; ++i)
        {
            if (stop()) return false;
            auto& independent = *reference[i];
            if (block == 64 && i == 0) independent.vi.gate = false;
            synth.vi = independent.vi;
            synth.voice = i;
            synth.t = independent.t;
            synth.render (64, {});
            independent.render (64, {});
            for (int sample = 0; sample < 64; ++sample)
            {
                if (! std::isfinite (synth.L[sample]) || ! std::isfinite (synth.R[sample])
                    || ! std::isfinite (independent.L[sample]) || ! std::isfinite (independent.R[sample])
                    || std::abs (synth.L[sample] - independent.L[sample]) > 0.0005
                    || std::abs (synth.R[sample] - independent.R[sample]) > 0.0005) return false;
                observed += std::abs (synth.L[sample]);
            }
        }
    return observed > 0.01;
}

// Compare the raw Script equation to the FP64 genome separately from the
// production Bench, which also includes its normal output DC filtering.
inline ExportCheck verifyExport (const discovery::Program& program, bool instrument, float rate,
                                 const std::function<bool()>& stop)
{
    ExportCheck result;
    const auto factory = scriptFactory (discovery::source (program, false, instrument, true));
    const auto migrated = discovery::graph::migrate (program);
    if (! migrated.graph.valid()) return result;
    for (const float sr : { rate, rate < 75000 ? 96000.0f : 48000.0f })
        for (const float trim : { 0.0f, 1.0f, 2.0f })
        {
            if (stop()) return result;
            auto node = factory();
            if (! node) return result;
            node->setParam (0, trim);
            bench::detail::Rig rig (std::move (node), sr);
            if (instrument)
            {
                rig.vi.velocity = 0.75f;
                rig.noteOn (69);
            }
            const std::function<float (int64_t)> stimulus = [](int64_t i)
            {
                const double t = double (i);
                return float (0.66 * std::sin (0.071 * t) + 0.39 * std::sin (0.947 * t + 0.7));
            };
            const int trimPort = instrument ? 0 : 1;
            const int drivePort = program.exposeDrive ? trimPort + 1 : -1;
            const int feedbackPort = program.exposeFeedback ? trimPort + 1 + int (program.exposeDrive) : -1;
            std::array<int, 2 * discovery::Program::size> edgePorts;
            edgePorts.fill (-1);
            int nextPort = trimPort + 1 + int (program.exposeDrive) + int (program.exposeFeedback);
            for (size_t edge = 0; edge < edgePorts.size(); ++edge)
                if (program.exposedEdges[edge]) edgePorts[edge] = nextPort++;
            const std::function<float (int64_t, int)> modulation = [=](int64_t i, int port)
            {
                if (port == trimPort) return float (1.2 * std::sin (0.117 * double (i)));
                if (port == drivePort) return float (0.65 * std::sin (0.041 * double (i)));
                if (port == feedbackPort) return float (0.50 * std::cos (0.027 * double (i)));
                if (port > std::max ({ trimPort, drivePort, feedbackPort }))
                    return float (2.1 * std::sin (0.019 * (1 + port) * double (i)));
                return 0.0f;
            };
            double phase = 0, env = 0;
            discovery::graph::Voice evaluator (migrated.graph);
            std::vector<double> coefficients;
            for (const auto& parameter : migrated.graph.parameters) coefficients.push_back (parameter.value);
            const int frames = trim == 1 ? 65536 : 16384;
            for (int offset = 0; offset < frames; offset += 1024)
            {
                if (stop()) return result;
                rig.render (1024, instrument ? std::function<float (int64_t)> {} : stimulus, {},
                            trim == 1 ? modulation : std::function<float (int64_t, int)> {});
                for (int i = 0; i < 1024; ++i)
                {
                    if (instrument)
                    {
                        phase += std::min (0.45, 440.0 / sr);
                        phase -= std::floor (phase);
                        env += std::min (1.0, 150.0 / sr) * (0.75 - env);
                    }
                    const double x = instrument ? std::sin (6.283185307179586 * phase) :
                        double (stimulus (offset + i));
                    auto current = program;
                    if (program.exposeDrive) current.drive = double (float (program.drive));
                    if (program.exposeFeedback) current.feedback = double (float (program.feedback));
                    if (trim == 1 && program.exposeDrive)
                        current.drive = std::clamp (current.drive + modulation (offset + i, drivePort), 0.5, 1.5);
                    if (trim == 1 && program.exposeFeedback)
                        current.feedback = std::clamp (current.feedback + modulation (offset + i, feedbackPort), 0.0, 0.45);
                    for (int edge = 0; edge < int (edgePorts.size()); ++edge)
                        if (edgePorts[edge] >= 0)
                        {
                            auto& weight = discovery::edgeWeight (current, edge);
                            weight = std::clamp (double (float (weight))
                                + (trim == 1 ? modulation (offset + i, edgePorts[edge]) : 0.0), -2.0, 2.0);
                        }
                    coefficients[migrated.parameters[1]] = current.drive;
                    coefficients[migrated.parameters[2]] = current.feedback;
                    for (int edge = 0; edge < int (edgePorts.size()); ++edge)
                        if (edgePorts[edge] >= 0 && migrated.parameters[3 + edge] != size_t (-1))
                            coefficients[migrated.parameters[3 + edge]] = discovery::edgeWeight (current, edge);
                    const std::array input { x };
                    std::array<discovery::Tangent, 1> rendered;
                    if (! evaluator.step (migrated.graph, input, rendered, size_t (-1), coefficients)) return result;
                    const double y = rendered[0].value;
                    const double gain = trim == 1 ? std::clamp (1.0 + modulation (offset + i, trimPort), 0.0, 2.0) : trim;
                    const double expected = y * gain * (instrument ? 0.32 * env : 1);
                    const double actual = rig.L[i], other = rig.R[i];
                    if (! std::isfinite (actual) || ! std::isfinite (other) || ! std::isfinite (expected)) return result;
                    result.maxError = std::max ({ result.maxError, std::abs (actual - expected), std::abs (other - expected) });
                }
            }
        }
    result.valid = result.maxError <= 0.0005 && (! instrument || verifyVoiceIsolation (factory, rate, stop));
    return result;
}

inline Behavior measureInstrument (const bench::Factory& factory, float rate, unsigned seed)
{
    const auto node = [&] { return factory(); };
    std::array<double, 2> level {}, timbre {};
    for (int p = 0; p < 2; ++p)
    {
        auto voice = node();
        if (! voice) return {};
        bench::detail::Rig rig (std::move (voice), rate);
        const int note = (p == 0 ? 52 : 69) + int (seed % 7);
        const double frequency = 440 * std::exp2 ((note - 69) / 12.0);
        rig.vi.velocity = p == 0 ? 0.3f : 0.9f;
        rig.noteOn (float (note));
        const int warmup = int (rate * 0.045);
        const int window = int (std::ceil (24.0 * rate / frequency));
        rig.render (warmup + window, {});
        double energy = 0, real = 0, imag = 0;
        for (int i = 0; i < warmup + window; ++i)
        {
            const double x = rig.L[i], r = rig.R[i];
            if (! std::isfinite (x) || ! std::isfinite (r) || std::max (std::abs (x), std::abs (r)) > 1) return {};
            if (i < warmup) continue;
            const double angle = 6.283185307179586 * frequency * (i - warmup) / rate;
            energy += x * x;
            real += x * std::cos (angle); imag += x * std::sin (angle);
        }
        level[p] = std::sqrt (energy / window);
        const double fraction = 2 * (real * real + imag * imag) / std::max (1e-12, window * energy);
        if (level[p] < 0.002 || fraction < 0.03) return {};
        timbre[p] = std::sqrt (1 - std::clamp (fraction, 0.0, 1.0));
        rig.vi.gate = false;
        rig.render (int (rate * 0.12), {});
        for (size_t i = 0; i < rig.L.size(); ++i)
            if (! std::isfinite (rig.L[i]) || ! std::isfinite (rig.R[i])
                || (i + 128 >= rig.L.size() && std::max (std::abs (rig.L[i]), std::abs (rig.R[i])) > 0.001f)) return {};
    }
    return { (timbre[0] + timbre[1]) * 0.5,
             std::clamp (20 * std::log10 (level[1] / level[0]), 0.0, 24.0), true };
}

template <class Stop, class Equation, class Topology>
void runRound (unsigned seed, int round, float rate, Objective objective,
               const std::vector<lab::Operation>& catalog, Stop stop, Equation equation, Topology topology,
               const std::function<float (const discovery::Program&, const discovery::Metrics&)>& equationPriority = {},
               const std::function<float (const lab::Graph&)>& topologyPriority = {},
               int exploreEvery = 3, const std::function<float (const lab::Graph&)>& topologyInformation = {},
               const std::function<std::vector<double> (std::span<const discovery::Program>, const ScoutSignals&)>& batch = {})
{
    if (! std::isfinite (rate) || rate < 8000 || rate > 384000) return;
    const auto classify = [&] (const auto& candidate, const bench::Factory& factory, const auto& callback)
    {
        Behavior selection, validation;
        if (! stop() && candidate.report.fails == 0 && ! candidate.report.results.empty())
        {
            selection = measure (factory, rate, roundSeed (seed ^ 0x85ebca6bu, 0, false), objective);
            if (selection.valid && ! stop())
                validation = measure (factory, rate, roundSeed (seed ^ 0xc2b2ae35u, round, true), objective);
        }
        if (! stop()) callback (candidate, selection, validation);
    };
    const auto signals = scoutSignals (rate, roundSeed (seed ^ 0x27d4eb2du, round, false), objective);
    const auto selectionSignals = scoutSignals (rate, roundSeed (seed ^ 0xa53c91d1u, round, false), objective);
    const auto rankBatch = [&] (std::span<const discovery::Program> programs)
    {
        auto scores = batch ? batch (programs, selectionSignals) : std::vector<double> {};
        if (scores.size() != programs.size()) scores.assign (programs.size(), std::numeric_limits<double>::quiet_NaN());
        for (size_t j = 0; j < scores.size() && ! stop(); ++j)
            if (! std::isfinite (scores[j]))
                scores[j] = scoreScout (selectionSignals, [&] (int i, double state)
                {
                    return scoutSample (programs[j], selectionSignals[i], state);
                });
        return scores;
    };
    discovery::run (roundSeed (seed, round, false), rate, discovery::Objective::openEnded, stop,
        [&] (const discovery::Candidate& c)
        {
            classify (c, scriptFactory (c.script), equation);
        }, equationPriority, [&] (const auto& program)
        {
            return scoreScout (signals, [&] (int i, double state) { return scoutSample (program, signals[i], state); }, 64);
        }, rankBatch);
    if (stop()) return;
    lab::evolve (catalog, roundSeed (seed, round, true), rate, stop,
        [&] (const lab::Candidate& c)
        {
            classify (c, [&]() -> std::unique_ptr<Node>
            {
                auto patch = lab::lower (c.graph, catalog);
                if (patch.nodes.empty()) return {};
                return std::make_unique<lab::BenchGraph> (std::move (patch));
            }, topology);
        }, topologyPriority, exploreEvery, {}, topologyInformation);
}
}
