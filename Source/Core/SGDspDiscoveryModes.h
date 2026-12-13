#pragma once

#include "SGDspGraphEvolution.h"
#include "SGNodesV5.h"

namespace sg::discovery::graph
{
inline Genome scratchSeed (std::mt19937& rng, const std::function<double(Op)>& prior = {})
{
    Genome graph;
    graph.inputs = { Domain::signal };
    const auto history = append (graph, { Kind::history });
    std::vector<size_t> signal { 0, history }, phase;
    graph.parameters = { { (25 + int (rng() % 101)) * 0.01, 0, 2 } };
    signal.push_back (append (graph, { Kind::parameter, Op::sum, Domain::signal, 0 }));
    const auto pick = [&](const auto& bank) { return bank[rng() % bank.size()]; };
    const auto choose = [&] { return static_cast<Op> (rng() % int (Op::count)); };
    const auto count = 5 + rng() % 20;
    for (size_t i = 0; i < count; ++i)
    {
        auto op = choose();
        if (prior)
        {
            const auto alternate = choose();
            if (prior (alternate) > prior (op)) op = alternate;
        }
        if (op == Op::phaseSine && phase.empty()) op = Op::phaseWrap;
        const auto input = op == Op::phaseSine ? pick (phase) : pick (signal);
        const auto domain = op == Op::phaseWrap ? Domain::phase : Domain::signal;
        const auto node = append (graph, { Kind::operation, op, domain, input, binary (op) ? pick (signal) : 0 });
        (domain == Domain::signal ? signal : phase).push_back (node);
    }
    graph.outputs = { signal.back() };
    const auto bounded = append (graph, { Kind::clamp, Op::sum, Domain::signal, signal.back(), 0, -0.5, 0.5 });
    graph.instructions[history - 1].a = bounded;
    prune (graph);
    return graph;
}

inline bool safeScratch (const Genome& graph, const std::function<bool()>& stop)
{
    if (! graph.valid() || graph.inputs.size() != 1 || graph.outputs.size() != 1
        || graph.domain (graph.outputs[0]) != Domain::signal || graph.instructions.empty()) return false;
    std::array<Tangent, 1> out;
    for (const int mode : { 0, 1, 2 })
    {
        Voice voice (graph);
        double tailEnergy = 0;
        for (int t = 0; t < 4096; ++t)
        {
            const double x = mode == 0 ? (t == 0 ? 1.0 : 0.0)
                : mode == 1 ? (t < 2048 ? 1.0 : -1.0) : (t < 2048 ? (t % 2 ? 1.0 : -1.0) : 0.0);
            if ((t % 64 == 0 && stop()) || !voice.step (graph, std::array { x }, out)
                || std::abs (out[0].value) > 4) return false;
            if (mode != 1 && t >= 3840) tailEnergy += out[0].value * out[0].value;
        }
        if (mode != 1 && tailEnergy / 256 > 0.0025) return false;
    }
    return true;
}

inline std::optional<Genome> guardedScratch (Genome graph)
{
    if (! graph.valid() || graph.outputs.size() != 1 || graph.domain (graph.outputs[0]) != Domain::signal) return {};
    const auto op = [&](Op f, size_t a, size_t b = 0)
    { return append (graph, { Kind::operation, f, Domain::signal, a, b }); };
    const auto c = [&](double value) { return append (graph, { Kind::constant, Op::sum, Domain::signal, 0, 0, value }); };
    const auto x = graph.outputs[0];
    const auto previousInput = append (graph, { Kind::history, Op::sum, Domain::signal, x });
    const auto previousDc = append (graph, { Kind::history, Op::sum, Domain::signal, x });
    const auto highPass = op (Op::sum, op (Op::difference, x, previousInput), op (Op::product, previousDc, c (0.9975)));
    graph.instructions[previousDc - graph.inputs.size()].a = highPass;
    graph.outputs[0] = op (Op::product, op (Op::saturate, highPass), c (0.85));
    if (! graph.valid()) return {};
    return graph;
}

inline Genome neuralSeed (std::mt19937& rng)
{
    Genome g;
    g.inputs = { Domain::signal };
    const auto operation = [&](Op op, size_t a, size_t b = 0)
    { return append (g, { Kind::operation, op, Domain::signal, a, b }); };
    const auto weight = [&]
    {
        const auto id = g.parameters.size();
        g.parameters.push_back ({ (int (rng() % 151) - 75) * 0.01, -2, 2 });
        return append (g, { Kind::parameter, Op::sum, Domain::signal, id });
    };
    const auto history = append (g, { Kind::history });
    const auto slower = append (g, { Kind::history });
    std::vector<size_t> inputs { 0, history, slower };
    const int layers = 1 + int (rng() % 2);
    for (int layer = 0; layer < layers; ++layer)
    {
        std::vector<size_t> outputs;
        const int width = 2 + int (rng() % 3);
        for (int unit = 0; unit < width; ++unit)
        {
            size_t sum = weight();
            for (const auto input : inputs)
                sum = operation (Op::sum, sum, operation (Op::product, input, weight()));
            outputs.push_back (operation (rng() % 3 == 0 ? Op::sine : Op::saturate, sum));
        }
        inputs = std::move (outputs);
    }
    size_t result = 0;
    for (auto v : inputs) result = operation (Op::sum, result, operation (Op::product, v, weight()));
    g.outputs = { append (g, { Kind::clamp, Op::sum, Domain::signal, result, 0, -1, 1 }) };
    const auto p = g.parameters.size();
    g.parameters.push_back ({ 0.25, 0, 0.8 });
    const auto damping = append (g, { Kind::parameter, Op::sum, Domain::signal, p });
    g.instructions[history - 1].a = operation (Op::product, g.outputs[0], damping);
    g.instructions[slower - 1].a = history;
    return g;
}

inline bool refineNeural (Genome& g, const research::ScoutSignals& signal, const std::function<bool()>& stop,
    const std::function<bool(Genome&, std::span<const double>, std::span<const double>)>& accelerator = {})
{
    if (g.inputs.size() != 1 || g.outputs.size() != 1) return false;
    // Fit a gain-normalized response of this candidate to its own excitation,
    // retaining its evolved transfer and temporal behavior as the teacher.
    const auto input = std::span (signal).last (research::scoutFrames);
    Voice voice (g);
    std::array<Tangent, 1> out;
    std::vector<double> target;
    double energy = 0;
    for (const double x : input)
    {
        const std::array frame { x };
        if (stop() || ! voice.step (g, frame, out)) return false;
        target.push_back (out[0].value);
        energy += out[0].value * out[0].value;
    }
    if (energy < 1e-8) return false;
    const double makeup = std::clamp (0.28 / std::sqrt (energy / target.size()), 0.7, 1.4);
    for (auto& sample : target) sample = std::clamp (sample * makeup, -0.9, 0.9);
    if (accelerator && accelerator (g, input, target)) return true;
    return ! stop() && refine (g, input, target, 64, stop);
}

inline Fingerprint spectralFitness (const Genome& response, const research::ScoutSignals&)
{
    if (! response.valid() || response.inputs.size() != 1 || response.outputs.size() != 1) return {};
    Voice voice (response);
    std::array<Tangent, 1> out;
    constexpr int bins = 1025;
    double low = 1.8, high = 0.08, previous = 1, energy = 0, movement = 0;
    double phaseLow = 0, phaseHigh = 0, phaseEnergy = 0, memoryEnergy = 0;
    for (int bin = 0; bin < bins; ++bin)
    {
        const double frequency = bin / double (bins - 1);
        if (! voice.step (response, std::array { frequency }, out)) return {};
        const double value = out[0].value;
        const auto gain = std::clamp (1 + value, 0.08, 1.8);
        const auto phase = std::clamp (value, -1.5, 1.5) * std::sin (3.141592653589793 * frequency);
        const auto memory = std::clamp (value * 0.25, -0.5, 0.5);
        low = std::min (low, gain);
        high = std::max (high, gain);
        energy += (gain - 1) * (gain - 1);
        phaseLow = std::min (phaseLow, phase);
        phaseHigh = std::max (phaseHigh, phase);
        phaseEnergy += phase * phase;
        memoryEnergy += memory * memory;
        if (bin != 0) movement += std::abs (gain - previous);
        previous = gain;
    }
    return { std::sqrt (energy / bins), movement / 8 + std::sqrt (memoryEnergy / bins),
             20 * std::log10 (high / low) + 3 * (phaseHigh - phaseLow) + std::sqrt (phaseEnergy / bins), true };
}

inline std::optional<Genome> spectralMask (const Genome& response, bool phaseMemory = false)
{
    Genome g;
    g.inputs = { Domain::signal, Domain::signal, Domain::signal };
    if (phaseMemory) g.inputs.resize (5, Domain::signal);
    const auto op = [&](Op f, size_t a, size_t b)
    { return append (g, { Kind::operation, f, Domain::signal, a, b }); };
    const auto constant = [&](double value)
    { return append (g, { Kind::constant, Op::sum, Domain::signal, 0, 0, value }); };
    const auto normalized = op (Op::product, 2, constant (1.0 / 1024));
    const auto result = insert (g, response, std::array { normalized });
    if (! result || result->size() != 1) return {};
    const auto shaped = op (Op::sum, constant (1), result->front());
    const auto gain = append (g, { Kind::clamp, Op::sum, Domain::signal, shaped, 0, 0.08, 1.8 });
    if (phaseMemory)
    {
        const auto clamp = [&](size_t input, double low, double high)
        { return append (g, { Kind::clamp, Op::sum, Domain::signal, input, 0, low, high }); };
        const auto center = op (Op::product, normalized, constant (3.141592653589793));
        const auto edgeTaper = op (Op::sine, center, 0);
        const auto angle = op (Op::product, clamp (result->front(), -1.5, 1.5), edgeTaper);
        const auto sinPhase = op (Op::sine, angle, 0);
        const auto cosPhase = op (Op::sine, op (Op::sum, angle, constant (1.5707963267948966)), 0);
        const auto memory = clamp (op (Op::product, result->front(), constant (0.25)), -0.5, 0.5);
        const auto re = op (Op::sum, 0, op (Op::product, 3, memory));
        const auto im = op (Op::sum, 1, op (Op::product, 4, memory));
        g.outputs = { op (Op::product, gain, op (Op::difference, op (Op::product, re, cosPhase), op (Op::product, im, sinPhase))),
                      op (Op::product, gain, op (Op::sum, op (Op::product, re, sinPhase), op (Op::product, im, cosPhase))) };
    }
    else g.outputs = { op (Op::product, 0, gain), op (Op::product, 1, gain) };
    if (! g.valid()) return {};
    return g;
}

inline std::optional<Patch> spectralPatch (const std::string& code, float rate)
{
    Patch patch;
    patch.settings.gridMode = GridMode::AudioFX;
    const auto* in = patch.add ("audio_in", 0, 0);
    const auto* group = patch.addSpectralMacro (260, 0);
    const auto* out = patch.add ("audio_out", 550, 0);
    auto* script = patch.add ("script", 480, 220);
    if (! in || ! group || ! out || ! script) return {};
    script->parent = group->id;
    int binsIn = -1, binsOut = -1;
    for (const auto& n : patch.nodes)
        if (n.parent == group->id)
        {
            if (n.type == "fft_bins_in") binsIn = n.id;
            if (n.type == "fft_bins_out") binsOut = n.id;
        }
    const auto program = ScriptNode::replaceInPatch (patch, script->id, code, rate);
    if (binsIn < 0 || binsOut < 0 || ! program || ! program->ok()) return {};
    std::erase_if (patch.cables, [&](const auto& cable) { return cable.srcNode == binsIn && cable.dstNode == binsOut; });
    if (! patch.connect (in->id, 0, group->id, 0) || ! patch.connect (group->id, 0, out->id, 0)
        || ! patch.connect (binsIn, 0, script->id, 0) || ! patch.connect (binsIn, 1, script->id, 1)
        || ! patch.connect (binsIn, 4, script->id, 2) || ! patch.connect (script->id, 0, binsOut, 0)
        || ! patch.connect (script->id, 1, binsOut, 1)) return {};
    if (script->node->spec.ins.size() == 5)
        for (int component = 0; component < 2; ++component)
        {
            auto* delay = patch.add ("fft_frame_delay", 330.0f + 150.0f * component, 420);
            if (! delay) return {};
            delay->parent = group->id;
            if (! patch.connect (binsIn, component, delay->id, 0)
                || ! patch.connect (delay->id, 0, script->id, 3 + component)) return {};
        }
    return patch;
}
}
