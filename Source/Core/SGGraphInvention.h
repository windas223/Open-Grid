#pragma once
// =============================================================================
//  Open Grid - DSP Lab autonomous invention
//  * mathematics from scratch : random typed equations (filters with recursive state, phase oscillators with
//                               feedback), evolution inside graphs, operator distillation (recurring sub-expressions
//                               become new primitives of the research vocabulary)
//  * GPU populations          : whole equation populations evaluated by the Vulkan typed kernels (stateless and
//                               recursive), verified on CPU, CPU fallback with identical results
//  * filter invention         : measured frequency / phase response, group delay, latency, resonance, impulse
//                               response, level dependence, stability under extreme and modulated parameters, DC,
//                               aliasing, cost; redundancy and ineffectiveness rejection; behavior-named controls
//  * oscillator checks        : audio-rate modulation continuity of every exposed control, note durations
//  * research vocabulary      : per-module success statistics and a persistent explored-structure filter
// =============================================================================
#include "SGGraphUniversal.h"

namespace sg::discovery::graph::oscillator::modules
{
//------------------------------------------------------------------------------ mathematics from scratch
inline typedg::Instruction instr (typedg::Kind k, Op op, Domain d, size_t a = 0, size_t b = 0, double value = 0, double upper = 0)
{
    typedg::Instruction n; n.kind = k; n.op = op; n.domain = d; n.a = a; n.b = b; n.value = value; n.upper = upper;
    return n;
}
inline std::string encodeGenome (const typedg::Genome& g)
{
    typedg::Individual ind; ind.id = 1; ind.graph = g;
    return typedg::encode (ind);
}
// a recursive signal equation: a one-pole core y = a x + b h(y) plus random stateless operations; every recursion
// goes through history registers (so the Vulkan recurrent kernel can run it), the output is clamped to +-4
inline typedg::Genome randomFilterGenome (std::mt19937& rng)
{
    using K = typedg::Kind; const auto S = Domain::signal;
    typedg::Genome g; g.inputs = { S };
    const int np = 2 + (int) (rng() % 3);
    std::vector<size_t> pars;
    for (int k = 0; k < np; ++k)
    {
        g.parameters.push_back ({ (unit (rng) * 1.9 - 0.95) * (k == 1 ? 0.99 : 1.0), -1.0, 1.0 });
        pars.push_back (typedg::append (g, instr (K::parameter, Op::sum, S, (size_t) k)));
    }
    std::vector<size_t> hist;
    const int nh = 1 + (int) (rng() % 2);
    for (int k = 0; k < nh; ++k) hist.push_back (typedg::append (g, instr (K::history, Op::sum, S, 0)));
    const auto ax = typedg::append (g, instr (K::operation, Op::product, S, pars[0], 0));
    const auto bh = typedg::append (g, instr (K::operation, Op::product, S, pars[1], hist[0]));
    const auto core = typedg::append (g, instr (K::operation, Op::sum, S, ax, bh));
    std::vector<size_t> pool { 0, core, hist[0] };
    if (nh > 1) pool.push_back (hist[1]);
    static constexpr Op ops[] { Op::sum, Op::difference, Op::product, Op::saturate, Op::fold, Op::sine };
    const int extra = 1 + (int) (rng() % 5);
    for (int k = 0; k < extra; ++k)
    {
        const Op op = ops[rng() % std::size (ops)];
        const size_t a = pool[rng() % pool.size()];
        const size_t b = rng() % 3 == 0 ? pars[rng() % pars.size()] : pool[rng() % pool.size()];
        pool.push_back (typedg::append (g, instr (K::operation, op, S, a, b)));
    }
    const auto out = typedg::append (g, instr (K::clamp, Op::sum, S, pool.back(), 0, -4.0, 4.0));
    g.outputs = { out };
    // recursion: the first history follows the core (filter memory), others follow random later results
    g.instructions[hist[0] - 1].a = core;
    for (size_t k = 1; k < hist.size(); ++k) g.instructions[hist[k] - 1].a = pool[2 + rng() % (pool.size() - 2)];
    return g;
}
// a phase oscillator: harmonic phase products into sines, recursive (feedback) state and nonlinear shaping
inline typedg::Genome randomOscillatorGenome (std::mt19937& rng)
{
    using K = typedg::Kind; const auto S = Domain::signal, P = Domain::phase;
    typedg::Genome g; g.inputs = { P };
    std::vector<size_t> pars;
    for (int k = 0; k < 3; ++k) { g.parameters.push_back ({ unit (rng) * 2.0 - 1.0, -1.0, 1.0 }); pars.push_back (typedg::append (g, instr (K::parameter, Op::sum, S, (size_t) k))); }
    const auto h = typedg::append (g, instr (K::history, Op::sum, S, 0));
    const auto ratio = typedg::append (g, instr (K::constant, Op::sum, S, 0, 0, (double) (1 + rng() % 4)));
    const auto ph2 = typedg::append (g, instr (K::operation, Op::product, P, 0, ratio));            // harmonic phase
    const auto s1 = typedg::append (g, instr (K::operation, Op::phaseSine, S, 0));
    const auto s2 = typedg::append (g, instr (K::operation, Op::phaseSine, S, ph2));
    const auto mix = typedg::append (g, instr (K::operation, Op::product, S, pars[0], s2));
    const auto fb = typedg::append (g, instr (K::operation, Op::product, S, pars[1], h));
    auto y = typedg::append (g, instr (K::operation, Op::sum, S, s1, mix));
    y = typedg::append (g, instr (K::operation, Op::sum, S, y, fb));
    static constexpr Op shapes[] { Op::saturate, Op::fold, Op::sine };
    y = typedg::append (g, instr (K::operation, shapes[rng() % std::size (shapes)], S, y));
    const auto out = typedg::append (g, instr (K::clamp, Op::sum, S, y, 0, -4.0, 4.0));
    g.instructions[h - 1].a = y;                                                                     // recursive state
    g.outputs = { out };
    return g;
}
//------------------------------------------------------------------------------ neural architecture evolution
// A small recurrent network compiled into a typed equation (so it runs in the Equation module and on the Vulkan
// typed kernels). Topology: neurons in order, each reads the input features and any earlier neurons; activation per
// neuron (tanh-like saturate, sine, fold, magnitude, linear); optional recurrent self-connection through a history
// register (state). Weights, biases and recurrent weights are trainable genome coefficients.
struct NeuralSpec
{
    struct Neuron { int activation = 0; bool recurrent = false; std::vector<int> from; };   // from: 0..features-1 = features, then earlier neurons
    bool phaseInput = false;                 // phase input: features sin(2 pi p), sin(4 pi p); signal input: feature x
    std::vector<Neuron> neurons;
    std::vector<double> weights;             // per neuron: one per input, bias, recurrent weight (always stored)
    int features() const { return phaseInput ? 2 : 1; }
    size_t weightCount() const { size_t n = 0; for (const auto& u : neurons) n += u.from.size() + 2; return n; }
    std::string encode() const
    {
        std::ostringstream o; o << std::setprecision (9) << "neural " << (phaseInput ? 1 : 0) << ' ' << neurons.size();
        for (const auto& u : neurons) { o << ' ' << u.activation << ' ' << (u.recurrent ? 1 : 0) << ' ' << u.from.size(); for (int f : u.from) o << ' ' << f; }
        o << ' ' << weights.size(); for (double w : weights) o << ' ' << w;
        return o.str();
    }
    static std::optional<NeuralSpec> decode (const std::string& text)
    {
        std::istringstream in (text); std::string tag; NeuralSpec s; int ph = 0; size_t n = 0;
        if (! (in >> tag >> ph >> n) || tag != "neural" || n > 64) return std::nullopt;
        s.phaseInput = ph != 0;
        for (size_t k = 0; k < n; ++k)
        {
            Neuron u; int r = 0; size_t m = 0;
            if (! (in >> u.activation >> r >> m) || m > 80) return std::nullopt;
            u.recurrent = r != 0; u.activation = std::clamp (u.activation, 0, 4);
            for (size_t j = 0; j < m; ++j) { int f = 0; if (! (in >> f) || f < 0 || f >= s.features() + (int) k) return std::nullopt; u.from.push_back (f); }
            s.neurons.push_back (u);
        }
        size_t w = 0; if (! (in >> w) || w != s.weightCount()) return std::nullopt;
        s.weights.resize (w); for (auto& x : s.weights) if (! (in >> x)) return std::nullopt;
        return s;
    }
    std::string describe() const
    {
        static const char* act[] { "tanh-like", "sine", "fold", "magnitude", "linear" };
        std::string d = std::to_string (neurons.size()) + " neurons (" + (phaseInput ? "phase features" : "signal input") + "): ";
        for (size_t k = 0; k < neurons.size(); ++k)
            d += (k ? "; " : "") + std::string ("n") + std::to_string (k + 1) + " " + act[neurons[k].activation] + " of " + std::to_string (neurons[k].from.size()) + " inputs"
                 + (neurons[k].recurrent ? " + its own previous output" : "");
        return d;
    }
};
inline typedg::Genome compileNeural (const NeuralSpec& s)
{
    using K = typedg::Kind; const auto S = Domain::signal, P = Domain::phase;
    typedg::Genome g; g.inputs = { s.phaseInput ? P : S };
    std::vector<size_t> src;
    if (s.phaseInput)
    {
        src.push_back (typedg::append (g, instr (K::operation, Op::phaseSine, S, 0)));
        const auto two = typedg::append (g, instr (K::constant, Op::sum, S, 0, 0, 2.0));
        const auto ph2 = typedg::append (g, instr (K::operation, Op::product, P, 0, two));
        src.push_back (typedg::append (g, instr (K::operation, Op::phaseSine, S, ph2)));
    }
    else src.push_back (0);
    size_t w = 0;
    const auto weight = [&] { const size_t idx = g.parameters.size(); g.parameters.push_back ({ std::clamp (s.weights[w++], -2.0, 2.0), -2.0, 2.0 }); return typedg::append (g, instr (K::parameter, Op::sum, S, idx)); };
    static constexpr Op acts[] { Op::saturate, Op::sine, Op::fold, Op::magnitude };
    size_t last = src.front();
    for (const auto& u : s.neurons)
    {
        std::vector<size_t> history;
        size_t acc = 0; bool any = false;
        for (int f : u.from)
        {
            const auto wi = weight();
            const auto term = typedg::append (g, instr (K::operation, Op::product, S, wi, src[(size_t) f]));
            acc = any ? typedg::append (g, instr (K::operation, Op::sum, S, acc, term)) : term; any = true;
        }
        const auto bias = weight();
        acc = any ? typedg::append (g, instr (K::operation, Op::sum, S, acc, bias)) : bias;
        const auto rw = weight();
        size_t h = 0;
        if (u.recurrent)
        {
            h = typedg::append (g, instr (K::history, Op::sum, S, 0));
            const auto rec = typedg::append (g, instr (K::operation, Op::product, S, rw, h));
            acc = typedg::append (g, instr (K::operation, Op::sum, S, acc, rec));
        }
        const auto out = u.activation == 4 ? acc : typedg::append (g, instr (K::operation, acts[std::clamp (u.activation, 0, 3)], S, acc));
        if (u.recurrent) g.instructions[h - 1].a = out;                     // state: the neuron's previous output
        src.push_back (out); last = out;
    }
    g.outputs = { typedg::append (g, instr (K::clamp, Op::sum, S, last, 0, -4.0, 4.0)) };
    return g;
}
inline NeuralSpec randomNeural (std::mt19937& rng, bool phaseInput)
{
    NeuralSpec s; s.phaseInput = phaseInput;
    const int count = 2 + (int) (rng() % 4);
    for (int k = 0; k < count; ++k)
    {
        NeuralSpec::Neuron u; u.activation = (int) (rng() % 5); u.recurrent = rng() % 2 == 0;
        const int available = s.features() + k;
        for (int f = 0; f < available; ++f) if (f == available - 1 || rng() % 2) u.from.push_back (f);
        s.neurons.push_back (u);
    }
    for (size_t k = 0; k < s.weightCount(); ++k) s.weights.push_back (unit (rng) * 2.0 - 1.0);
    return s;
}
// topology / activation / recurrence / weight mutations; weights of untouched neurons are kept
inline NeuralSpec mutateNeural (NeuralSpec s, std::mt19937& rng)
{
    // weights are laid out per neuron: inputs, bias, recurrent
    std::vector<std::vector<double>> per;
    { size_t w = 0; for (const auto& u : s.neurons) { per.emplace_back (s.weights.begin() + (long) w, s.weights.begin() + (long) (w + u.from.size() + 2)); w += u.from.size() + 2; } }
    const int k = (int) (rng() % s.neurons.size());
    auto& u = s.neurons[(size_t) k]; auto& wk = per[(size_t) k];
    switch (rng() % 6)
    {
        case 0: u.activation = (int) (rng() % 5); break;                                   // activation function
        case 1: u.recurrent = ! u.recurrent; break;                                        // recurrent connection / state
        case 2:                                                                            // add a connection
        {
            const int f = (int) (rng() % (unsigned) (s.features() + k));
            if (std::find (u.from.begin(), u.from.end(), f) == u.from.end()) { u.from.push_back (f); wk.insert (wk.begin() + (long) (u.from.size() - 1), unit (rng) - 0.5); }
            break;
        }
        case 3:                                                                            // remove a connection
            if (u.from.size() > 1) { const size_t j = rng() % u.from.size(); u.from.erase (u.from.begin() + (long) j); wk.erase (wk.begin() + (long) j); }
            break;
        case 4:                                                                            // add a neuron (topology growth)
            if (s.neurons.size() < 12)
            {
                NeuralSpec::Neuron n; n.activation = (int) (rng() % 5); n.from = { s.features() + (int) s.neurons.size() - 1 };
                if (rng() % 2) n.from.push_back (0);
                s.neurons.push_back (n);
                per.push_back (std::vector<double> (n.from.size() + 2, 0.0));
                per.back()[0] = 1.0;
            }
            break;
        default: for (auto& w : wk) w += (unit (rng) - 0.5) * 0.4; break;                 // weight perturbation
    }
    s.weights.clear(); for (const auto& p : per) s.weights.insert (s.weights.end(), p.begin(), p.end());
    return s;
}
// weight optimization: (1 + lambda) evolution strategy whose whole offspring population is scored in one batch
// (Vulkan typed kernels when available). 'objective' turns a fingerprint into a score to maximize.
inline NeuralSpec optimizeWeights (NeuralSpec s, const research::ScoutSignals& input, vulkan::Context* context, vulkan::Budget budget,
                                   const std::function<double (const typedg::Fingerprint&)>& objective, std::mt19937& rng,
                                   const std::function<bool()>& stop, int iterations = 4, int lambda = 15, size_t* gpuRows = nullptr);

inline std::string originText (const std::string& origin)
{
    if (const auto net = NeuralSpec::decode (origin)) return "neural network, " + net->describe();
    return origin;
}
inline void mutateEquation (GNode& n, std::mt19937& rng)
{
    if (n.origin.rfind ("neural ", 0) == 0)
        if (auto spec = NeuralSpec::decode (n.origin))
        {
            const auto m = mutateNeural (*spec, rng);
            const auto g = compileNeural (m);
            if (g.valid()) { n.origin = m.encode(); n.script = encodeGenome (g); }
            return;
        }
    typedg::Individual ind;
    if (! typedg::decode (n.script, ind)) return;
    auto g = ind.graph;
    typedg::mutate (g, rng);
    if (g.valid() && g.inputs.size() == 1 && g.outputs.size() == 1) n.script = encodeGenome (g);
}
// operator distillation: (op1 -> op2) chains that recur across accepted equations become new primitives of the
// vocabulary (one input, their own coefficient), usable by every experiment as Equation modules
inline std::vector<std::pair<std::string, std::string>> distillOperators (const std::vector<std::pair<std::string, std::string>>& equations, int minCount = 2)
{
    std::map<std::pair<int, int>, int> count;
    for (const auto& [name, text] : equations)
    {
        typedg::Individual ind;
        if (! typedg::decode (text, ind)) continue;
        const auto& g = ind.graph; std::set<std::pair<int, int>> seen;
        for (const auto& n : g.instructions)
            if (n.kind == typedg::Kind::operation && n.a >= g.inputs.size())
            {
                const auto& src = g.instructions[n.a - g.inputs.size()];
                if (src.kind == typedg::Kind::operation && ! stateful (src.op) && ! stateful (n.op) && src.domain == Domain::signal && n.domain == Domain::signal
                    && src.op != Op::phaseSine && n.op != Op::phaseSine)
                    seen.insert ({ (int) src.op, (int) n.op });
            }
        for (const auto& k : seen) ++count[k];
    }
    static const char* names[] { "sum", "difference", "product", "saturate", "sine", "magnitude", "divide", "log", "exp", "fold", "wrap", "phase-sine", "delay", "slope", "leaky" };
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& [k, c] : count)
    {
        if (c < minCount) continue;
        using K = typedg::Kind; const auto S = Domain::signal;
        typedg::Genome g; g.inputs = { S };
        g.parameters.push_back ({ 0.5, -1.0, 1.0 });
        const auto p = typedg::append (g, instr (K::parameter, Op::sum, S, 0));
        const auto a = typedg::append (g, instr (K::operation, (Op) k.first, S, 0, p));
        const auto b = typedg::append (g, instr (K::operation, (Op) k.second, S, a, p));
        g.outputs = { typedg::append (g, instr (K::clamp, Op::sum, S, b, 0, -4.0, 4.0)) };
        if (! g.valid()) continue;
        out.push_back ({ std::string ("operator ") + names[std::clamp (k.first, 0, 14)] + " -> " + names[std::clamp (k.second, 0, 14)], encodeGenome (g) });
    }
    return out;
}

//------------------------------------------------------------------------------ GPU population evaluation of equations
struct PopulationScore { std::vector<std::optional<typedg::Fingerprint>> scores; size_t gpu = 0, cpu = 0; };
// every individual is evaluated on the given 256-sample input; recursive (history) equations run on the Vulkan
// recurrent kernel, stateless ones on the typed kernel; scoreTyped compares GPU samples with the CPU reference.
// Without a device (or for rows the kernels refuse) the same fingerprint is computed on the CPU.
inline PopulationScore scorePopulation (const std::vector<typedg::Individual>& population, const research::ScoutSignals& input,
                                        vulkan::Context* context, vulkan::Budget budget, const std::function<bool()>& stop)
{
    PopulationScore r; r.scores.assign (population.size(), std::nullopt);
    const auto fitness = [&input] (std::vector<double> y) -> typedg::Fingerprint
    {
        typedg::Fingerprint f; double prior = 0, diff = 0, inE = 0;
        for (size_t i = 0; i < y.size(); ++i) { f.energy += y[i] * y[i]; f.movement += std::abs (y[i] - prior); prior = y[i]; diff += (y[i] - input[i]) * (y[i] - input[i]); inE += input[i] * input[i]; }
        f.energy /= std::max<size_t> (1, y.size()); f.movement /= std::max<size_t> (1, y.size());
        f.contrast = diff / std::max (inE, 1e-12);                              // difference from the input
        f.valid = std::isfinite (f.energy) && f.energy > 1e-8;
        return f;
    };
    if (context != nullptr && budget.backend != vulkan::Backend::cpu)
    {
        // initial validation: the first batches of a session compare every row with the CPU; once the device has
        // matched, one row in eight is compared (a mismatch discards the batch's unverified rows -> CPU fallback)
        const size_t verifyEvery = 1;
        auto gpu = vulkan::scoreTyped (*context, population, input, budget, stop, fitness, verifyEvery);
        if (! population.empty() && ! stop() && context->info().status.find ("VkResult") != std::string::npos
            && std::none_of (gpu.begin(), gpu.end(), [] (const auto& row) { return row.has_value(); }))
            if (context->recoverResearchDevice() && ! stop())
                gpu = vulkan::scoreTyped (*context, population, input, budget, stop, fitness, verifyEvery);
        for (size_t k = 0; k < gpu.size(); ++k) if (gpu[k]) { r.scores[k] = gpu[k]; ++r.gpu; }

    }
    for (size_t k = 0; k < population.size() && ! stop(); ++k)
    {
        if (r.scores[k]) continue;
        const auto& g = population[k].graph;
        typedg::Voice voice (g);
        std::vector<double> y; y.reserve (input.size());
        std::array<Tangent, 1> out {};
        bool ok = g.inputs.size() == 1 && g.outputs.size() == 1;
        for (size_t i = 0; ok && i < input.size(); ++i)
        {
            std::array<double, 1> x { input[i] };
            ok = voice.step (g, x, out) && std::isfinite (out[0].value) && std::abs (out[0].value) <= 8;
            y.push_back (out[0].value);
        }
        if (ok) r.scores[k] = fitness (std::move (y));
        ++r.cpu;
    }
    return r;
}

inline NeuralSpec optimizeWeights (NeuralSpec s, const research::ScoutSignals& input, vulkan::Context* context, vulkan::Budget budget,
                                   const std::function<double (const typedg::Fingerprint&)>& objective, std::mt19937& rng,
                                   const std::function<bool()>& stop, int iterations, int lambda, size_t* gpuRows)
{
    std::normal_distribution<double> gauss (0.0, 1.0);
    if (s.weights.size() != s.weightCount()) return s;
    for (auto& w : s.weights) w = std::isfinite (w) ? std::clamp (w, -2.0, 2.0) : 0.0;
    const NeuralSpec original = s;
    double sigma = 0.25;
    double best = -1e18;
    {
        typedg::Individual ind; ind.id = 1; ind.graph = compileNeural (s);
        const auto r = scorePopulation ({ ind }, input, context, budget, stop);
        if (r.scores[0] && r.scores[0]->valid) best = objective (*r.scores[0]);
        if (gpuRows) *gpuRows += r.gpu;
    }
    for (int it = 0; it < iterations && ! stop(); ++it)
    {
        std::vector<NeuralSpec> children; std::vector<typedg::Individual> batch;
        for (int k = 0; k < lambda; ++k)
        {
            auto c = s;
            for (auto& w : c.weights) w = std::clamp (w + sigma * gauss (rng), -2.0, 2.0);
            typedg::Individual ind; ind.id = 1; ind.graph = compileNeural (c);
            if (! ind.graph.valid()) continue;
            children.push_back (std::move (c)); batch.push_back (std::move (ind));
        }
        const auto r = scorePopulation (batch, input, context, budget, stop);          // one batch per iteration
        if (gpuRows) *gpuRows += r.gpu;
        int winner = -1;
        for (size_t k = 0; k < r.scores.size(); ++k)
            if (r.scores[k] && r.scores[k]->valid) { const double v = objective (*r.scores[k]); if (v > best) { best = v; winner = (int) k; } }
        if (winner >= 0) { s = children[(size_t) winner]; sigma *= 1.2; } else sigma *= 0.7;        // 1/5th-success-style step control
    }
    // accepted-candidate confirmation on the CPU reference (rows of the GPU batches were only sampled)
    typedg::Individual ind; ind.id = 1; ind.graph = compileNeural (s);
    const auto confirm = scorePopulation ({ ind }, input, nullptr, budget, stop);
    const auto cpuScore = [&] (const NeuralSpec& candidate)
    {
        typedg::Individual row; row.id = 1; row.graph = compileNeural (candidate);
        if (! row.graph.valid() || stop()) return -1e18;
        const auto result = scorePopulation ({ row }, input, nullptr, budget, stop);
        if (! result.scores[0] || ! result.scores[0]->valid) return -1e18;
        const double value = objective (*result.scores[0]);
        return std::isfinite (value) ? value : -1e18;
    };
    double accepted = cpuScore (original);
    NeuralSpec result = original;
    const double finalScore = confirm.scores[0] && confirm.scores[0]->valid ? objective (*confirm.scores[0]) : -1e18;
    if (std::isfinite (finalScore) && finalScore > accepted) { accepted = finalScore; result = s; }
    for (int strategy = 0; strategy < 3 && ! stop(); ++strategy)
    {
        auto repaired = s;
        size_t offset = 0;
        for (auto& neuron : repaired.neurons)
        {
            for (size_t j = 0; j < neuron.from.size() + 2; ++j)
            {
                auto& w = repaired.weights[offset + j];
                w = std::isfinite (w) ? std::clamp (w, -2.0, 2.0) : 0.0;
                if (strategy == 2) w *= 0.5;
            }
            repaired.weights[offset + neuron.from.size() + 1] *= 0.25;
            if (strategy == 1 && neuron.recurrent) neuron.activation = 0;
            offset += neuron.from.size() + 2;
        }
        const auto value = cpuScore (repaired);
        if (value > accepted) { accepted = value; result = std::move (repaired); }
    }
    return result;
}

//------------------------------------------------------------------------------ filter invention
struct FilterProfile
{
    bool ok = false, selfOscillating = false;
    std::string failure;
    std::array<double, 48> magnitudeDb {}, groupDelayMs {};
    double latencySamples = 0, resonanceDb = 0, q = 0, decay = 0, levelDependence = 0, newPartials = 0, dc = 0, nsPerSample = 0, novelty = 1, quality = 0;
    AliasReport alias;
    int shape = 5, cell = 0;
    std::vector<double> fingerprint;
};
inline double responseHz (int k) { return 20.0 * std::pow (1000.0, k / 47.0); }
inline const char* shapeName (int s)
{
    static const char* n[] { "low-pass-like", "high-pass-like", "band-pass-like", "notch-like", "multi-resonant", "phase / all-pass-like" };
    return n[std::clamp (s, 0, 5)];
}
inline std::vector<float> renderInput (const Architecture& a, float rate, int frames, const std::function<float (int64_t)>& x)
{
    auto n = factory (a, rate)();
    if (! n) return {};
    bench::detail::Rig rig (std::move (n), rate);
    int64_t start = -1;
    rig.render (frames, [&] (int64_t t) { if (start < 0) start = t; return x (t - start); });
    return rig.L;
}
inline bool bounded (const std::vector<float>& y) { if (y.empty()) return false; for (float v : y) if (! std::isfinite (v) || std::abs (v) > 4.0f) return false; return true; }
inline float noiseSample (int64_t t) { uint32_t x = (uint32_t) (t * 747796405u + 2891336453u); x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; return (float) ((x & 0xffff) / 32768.0 - 1.0); }
// a variant whose knob at (node, port) is modulated by an LFO at 'hz' (audio-rate modulation through the module's mod input)
inline std::optional<Architecture> withLfo (Architecture a, int node, int port, float hz, float depth)
{
    auto probe = Registry::get().create ("lfo");
    if (! probe) return std::nullopt;
    GNode l; l.type = "lfo"; l.role = Role::modulator;
    for (int i = 0; i < probe->numParams(); ++i) if (probe->spec.params[(size_t) i].name == "Rate") l.params.push_back ({ i, hz });
    const int mo = firstOut (probe->spec, SigType::Mod);
    if (mo < 0) return std::nullopt;
    a.nodes.push_back (l);
    a.edges.push_back ({ (int) a.nodes.size() - 1, mo, node, port, depth * knobScale (a.nodes[(size_t) node], port) });
    return a;
}
inline FilterProfile evaluateFilter (const Architecture& arch, float rate, const std::function<bool()>& stop, const std::vector<std::vector<double>>& known = {})
{
    FilterProfile r;
    const int N = 8192;
    const auto t0 = std::chrono::steady_clock::now();
    // impulse response (1 s; the last part tells self-oscillation from growth)
    const auto ir = renderInput (arch, rate, (int) rate, [] (int64_t t) { return t == 0 ? 0.25f : 0.0f; });
    if (! bounded (ir)) { r.failure = "unstable (unbounded impulse response)"; return r; }
    const auto windowEnergy = [&] (double from, double to) { double e = 0; for (int i = (int) (from * rate); i < (int) (to * rate) && i < (int) ir.size(); ++i) e += ir[(size_t) i] * ir[(size_t) i]; return e; };
    const double e1 = windowEnergy (0.6, 0.8), e2 = windowEnergy (0.8, 1.0);
    if (e2 > 1e-6) { if (e2 > 2.0 * e1 + 1e-9) { r.failure = "unstable (growing oscillation)"; return r; } r.selfOscillating = true; }
    double irE = 0; for (int i = 0; i < N; ++i) irE += ir[(size_t) i] * ir[(size_t) i];
    if (irE < 1e-10) { r.failure = "silent"; return r; }
    // frequency and phase response, group delay, latency
    std::vector<double> x ((size_t) N); std::vector<std::complex<double>> H ((size_t) N);
    for (int i = 0; i < N; ++i) x[(size_t) i] = ir[(size_t) i] / 0.25;
    hybrid::Spectra::cpuFft (x, H);
    int peak = 0; for (int i = 0; i < N; ++i) if (std::abs (ir[(size_t) i]) > std::abs (ir[(size_t) peak])) peak = i;
    r.latencySamples = peak;
    for (int k = 0; k < 48; ++k)
    {
        const double bin = responseHz (k) * N / rate;
        const int b0 = std::clamp ((int) bin, 1, N / 2 - 2);
        r.magnitudeDb[(size_t) k] = 20 * std::log10 (std::max (1e-9, std::abs (H[(size_t) b0])));
        const double dphi = std::arg (H[(size_t) b0 + 1] / H[(size_t) b0]);
        r.groupDelayMs[(size_t) k] = -dphi / (2 * std::numbers::pi / N) / rate * 1000.0;
    }
    auto sorted = std::vector<double> (r.magnitudeDb.begin(), r.magnitudeDb.end()); std::sort (sorted.begin(), sorted.end());
    const double median = sorted[24], maxDb = sorted.back(), minDb = sorted.front();
    r.resonanceDb = maxDb - median;
    int pk = (int) (std::max_element (r.magnitudeDb.begin(), r.magnitudeDb.end()) - r.magnitudeDb.begin());
    { int lo = pk, hi = pk; while (lo > 0 && r.magnitudeDb[(size_t) lo] > maxDb - 3) --lo; while (hi < 47 && r.magnitudeDb[(size_t) hi] > maxDb - 3) ++hi;
      const double bw = std::log2 (responseHz (hi) / responseHz (lo)); r.q = bw > 0 ? 1.0 / bw : 48.0; }
    { int last = 0; double pv = 0; for (float v : ir) pv = std::max (pv, (double) std::abs (v)); for (int i = 0; i < (int) ir.size(); ++i) if (std::abs (ir[(size_t) i]) > pv * 0.01) last = i; r.decay = last / rate; }
    // shape
    double low = 0, high = 0; for (int k = 0; k < 16; ++k) { low += r.magnitudeDb[(size_t) k]; high += r.magnitudeDb[(size_t) (32 + k)]; }
    const double tilt = (low - high) / 16;
    int peaks = 0; for (int k = 1; k < 47; ++k) if (r.magnitudeDb[(size_t) k] > r.magnitudeDb[(size_t) k - 1] && r.magnitudeDb[(size_t) k] >= r.magnitudeDb[(size_t) k + 1] && r.magnitudeDb[(size_t) k] > median + 6) ++peaks;
    double gdMin = 1e9, gdMax = -1e9; for (double g : r.groupDelayMs) { gdMin = std::min (gdMin, g); gdMax = std::max (gdMax, g); }
    r.shape = peaks >= 2 ? 4 : minDb < median - 12 && maxDb - median < 6 ? 3 : peaks == 1 && pk > 4 && pk < 43 && r.resonanceDb > 6 ? 2 : tilt > 6 ? 0 : tilt < -6 ? 1 : 5;
    if (maxDb - minDb < 3.0 && gdMax - gdMin < 0.5) { r.failure = "ineffective (flat magnitude and phase)"; }
    // level dependence and new partials (multitone quiet vs loud)
    {
        const auto tones = [] (double amp) { return [amp] (int64_t t) { double y = 0; for (double f : { 220.0, 347.0, 590.0, 1130.0, 2710.0 }) y += amp * std::sin (2 * std::numbers::pi * f * t / 48000.0); return (float) y; }; };
        const auto quiet = renderInput (arch, 48000.0f, 24576, tones (0.006)), loud = renderInput (arch, 48000.0f, 24576, tones (0.1));
        if (! bounded (loud)) { r.failure = "unstable at high level"; return r; }
        const auto pq = bench::detail::power (quiet, 8192, 16384), pl = bench::detail::power (loud, 8192, 16384);
        double tq = 0, tl = 0, dep = 0, off = 0;
        for (size_t j = 1; j < pq.size(); ++j) { tq += pq[j]; tl += pl[j]; }
        for (size_t j = 1; j < pq.size() && tq > 0 && tl > 0; ++j)
        {
            dep += std::abs (pq[j] / tq - pl[j] / tl);
            const double hz = j * 48000.0 / 16384; bool onTone = false;
            for (double f : { 220.0, 347.0, 590.0, 1130.0, 2710.0 }) onTone |= std::abs (hz - f) < 9;
            if (! onTone) off += pl[j];
        }
        r.levelDependence = dep * 0.5; r.newPartials = tl > 0 ? off / tl : 0;
    }
    // stability across parameter extremes and under audio-rate modulation; DC with silence
    {
        int probes = 0;
        for (int k = 0; k < (int) arch.nodes.size() && probes < 3; ++k)
        {
            const auto* s = specOf (arch.nodes[(size_t) k]);
            if (! s || arch.nodes[(size_t) k].role == Role::modulator) continue;
            for (int port : knobPorts (*s))
            {
                if (probes >= 3 || stop()) break;
                const int prm = s->ins[(size_t) port].param;
                for (const float norm : { 0.02f, 0.98f })
                {
                    auto v = arch; auto& ps = v.nodes[(size_t) k].params;
                    ps.erase (std::remove_if (ps.begin(), ps.end(), [&] (auto& q) { return q.first == prm; }), ps.end());
                    ps.push_back ({ prm, s->params[(size_t) prm].fromNorm (norm) });
                    if (! bounded (renderInput (v, rate, (int) (rate * 0.25f), [] (int64_t t) { return 0.25f * noiseSample (t); }))) { r.failure = "unstable at a parameter extreme"; return r; }
                }
                if (const auto m = withLfo (arch, k, port, 7.0f, 0.8f))
                    if (! bounded (renderInput (*m, rate, (int) (rate * 0.5f), [] (int64_t t) { return 0.25f * noiseSample (t); }))) { r.failure = "unstable under modulation"; return r; }
                ++probes;
            }
        }
        const auto silent = renderInput (arch, rate, (int) (rate * 0.3f), [] (int64_t) { return 0.0f; });
        double m = 0; for (float v : silent) m += v; r.dc = silent.empty() ? 0 : std::abs (m / silent.size());
        if (r.dc > 0.01 && ! r.selfOscillating) { r.failure = "unintended DC"; return r; }
    }
    // aliasing of the nonlinear parts (sine drive at three pitches, host vs 4x / 8x references)
    r.alias = aliasing (factory (arch, rate), rate, stop, false, possiblyChaotic (arch), [] (int64_t t, float rr, float hz) { return 0.4f * (float) std::sin (2 * std::numbers::pi * hz * t / rr); });
    if (r.alias.ok && r.alias.aliasing > 0.01) { r.failure = "aliasing"; return r; }
    r.nsPerSample = std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - t0).count() / (rate * 3.5);
    if (! r.failure.empty()) return r;
    // fingerprint, novelty, redundancy
    for (int k = 0; k < 48; k += 2) r.fingerprint.push_back (std::clamp ((r.magnitudeDb[(size_t) k] - median) / 24.0, -1.0, 1.0));
    r.fingerprint.push_back (std::min (1.0, r.resonanceDb / 24)); r.fingerprint.push_back (std::min (1.0, r.levelDependence * 4));
    r.fingerprint.push_back (std::min (1.0, (gdMax - gdMin) / 5)); r.fingerprint.push_back (r.selfOscillating ? 1.0 : 0.0);
    for (const auto& k : known)
    {
        double d = 0; for (size_t i = 0; i < std::min (k.size(), r.fingerprint.size()); ++i) d += std::abs (k[i] - r.fingerprint[i]);
        r.novelty = std::min (r.novelty, d / (double) r.fingerprint.size() * 4.0);
    }
    if (r.novelty < 0.04) { r.failure = "redundant (matches an earlier filter)"; return r; }
    const int res = r.resonanceDb < 3 ? 0 : r.resonanceDb < 12 ? 1 : 2;
    r.cell = r.shape * 3 + res;
    r.quality = r.novelty + 0.02 * std::min (24.0, r.resonanceDb) + 0.2 * std::min (1.0, r.levelDependence * 4) - 0.05 * std::log10 (std::max (1.0, r.nsPerSample));
    r.ok = true;
    return r;
}
// filter controls: what each knob does to the measured response
inline std::vector<Control> discoverFilterControls (const Architecture& a, float rate, const std::function<bool()>& stop, int maxControls = 6)
{
    struct Feat { double centre = 0, peak = 0, decay = 0; std::vector<double> mag; bool ok = false; };
    const auto feat = [&] (const Architecture& v)
    {
        Feat f; const auto ir = renderInput (v, rate, 8192, [] (int64_t t) { return t == 0 ? 0.25f : 0.0f; });
        if (! bounded (ir)) return f;
        std::vector<double> x (8192); for (int i = 0; i < 8192; ++i) x[(size_t) i] = ir[(size_t) i];
        std::vector<std::complex<double>> H (8192); hybrid::Spectra::cpuFft (x, H);
        double w = 0, c = 0, mx = -1e9; std::vector<double> m;
        for (int k = 0; k < 48; ++k) { const int b = std::clamp ((int) (responseHz (k) * 8192 / rate), 1, 4094); const double mag = std::abs (H[(size_t) b]); m.push_back (20 * std::log10 (std::max (1e-9, mag))); w += mag; c += mag * k; mx = std::max (mx, m.back()); }
        auto s = m; std::sort (s.begin(), s.end());
        f.centre = w > 0 ? c / w / 8.0 : 0; f.peak = mx - s[24]; f.mag = m;
        double pv = 0; int last = 0; for (float sample : ir) pv = std::max (pv, (double) std::abs (sample)); for (int i = 0; i < 8192; ++i) if (std::abs (ir[(size_t) i]) > pv * 0.01) last = i;
        f.decay = last / rate; f.ok = true; return f;
    };
    std::vector<Control> found; std::map<std::string, int> used;
    for (int k = 0; k < (int) a.nodes.size(); ++k)
    {
        const auto* s = specOf (a.nodes[(size_t) k]);
        if (! s || a.nodes[(size_t) k].type == "feedback") continue;
        int tested = 0;
        for (int i = 0; i < (int) s->params.size() && tested < 4 && ! stop(); ++i)
        {
            const auto& ps = s->params[(size_t) i];
            if (ps.isChoice() || ps.isInt) continue;
            ++tested;
            auto lo = a, hi = a;
            const auto set = [&] (Architecture& x, float v) { auto& q = x.nodes[(size_t) k].params; q.erase (std::remove_if (q.begin(), q.end(), [&] (auto& e) { return e.first == i; }), q.end()); q.push_back ({ i, v }); };
            set (lo, ps.fromNorm (0.15f)); set (hi, ps.fromNorm (0.85f));
            const auto fl = feat (lo), fh = feat (hi);
            if (! fl.ok || ! fh.ok) continue;
            double shapeD = 0; for (size_t j = 0; j < fl.mag.size(); ++j) shapeD += std::abs (fl.mag[j] - fh.mag[j]);
            shapeD /= 48.0;
            if (shapeD < 1.0) continue;                                                   // under 1 dB on average: not a control
            const double dc = fh.centre - fl.centre, dp = fh.peak - fl.peak, dd = std::log ((fh.decay + 1e-4) / (fl.decay + 1e-4));
            std::string name = std::abs (dc) > 0.3 ? "Frequency" : std::abs (dp) > 3 ? "Resonance" : std::abs (dd) > 0.4 ? "Damping"
                             : ps.name == "Drive" || ps.name == "Gain" ? "Drive" : "Morph";
            const int c = ++used[name]; if (c > 1) name += " " + std::to_string (c);
            found.push_back ({ k, i, name, shapeD });
        }
    }
    std::sort (found.begin(), found.end(), [] (const Control& x, const Control& y) { return x.effect > y.effect; });
    if ((int) found.size() > maxControls) found.resize ((size_t) maxControls);
    return found;
}
inline std::string inventFilterName (const Architecture& a, const FilterProfile& p, const std::string& tag)
{
    const std::string adj = p.selfOscillating ? "Singing" : p.levelDependence > 0.15 ? "Reactive" : p.resonanceDb > 12 ? "Resonant" : p.shape == 5 ? "Dispersive" : "Smooth";
    const bool eq = std::any_of (a.nodes.begin(), a.nodes.end(), [] (const GNode& n) { return n.type == "equation"; });
    const std::string core = eq ? "Equation" : a.count (Role::feedback) ? "Feedback" : a.count (Role::modulator) ? "Moving" : "Network";
    const char* noun[] { "Low Filter", "High Filter", "Band Filter", "Notch", "Multi-Resonator", "Phase Filter" };
    return adj + " " + core + " " + noun[std::clamp (p.shape, 0, 5)] + " " + tag;
}
inline std::string equationText (const std::string& genome)
{
    typedg::Individual ind;
    if (! typedg::decode (genome, ind)) return {};
    static const char* names[] { "sum", "difference", "product", "saturate", "sine", "magnitude", "divide", "log", "exp", "fold", "phase wrap", "phase sine", "delay", "slope", "leaky" };
    const auto& g = ind.graph; std::string s;
    const auto ref = [&] (size_t r) { return r < g.inputs.size() ? std::string ("x") : "r" + std::to_string (r); };
    for (size_t i = 0; i < g.instructions.size(); ++i)
    {
        const auto& n = g.instructions[i]; const auto reg = "r" + std::to_string (g.inputs.size() + i);
        switch (n.kind)
        {
            case typedg::Kind::constant: s += reg + " = " + number (n.value) + "; "; break;
            case typedg::Kind::parameter: s += reg + " = c" + std::to_string (n.a) + "; "; break;
            case typedg::Kind::history: s += reg + " = previous " + ref (n.a) + "; "; break;
            case typedg::Kind::clamp: s += reg + " = clamp(" + ref (n.a) + "); "; break;
            case typedg::Kind::operation: s += reg + " = " + names[std::clamp ((int) n.op, 0, 14)] + "(" + ref (n.a) + (binary (n.op) ? ", " + ref (n.b) : std::string()) + "); "; break;
        }
    }
    return s + "out = " + ref (g.outputs[0]);
}
inline std::string documentFilter (const Architecture& a, const std::string& name, const FilterProfile& p, const std::vector<Control>& controls,
                                   const std::string& nativeWhy, const std::string& standaloneWhy, const std::string& lineage)
{
    std::ostringstream o;
    const auto line = [&] (const std::string& s) { o << "\n// " << s; };
    const auto section = [&] (const std::string& s) { o << "\n//\n// " << s << ":"; };
    o << name << " is a " << shapeName (p.shape) << " filter graph of " << a.nodes.size() << " executing nodes, invented by DSP Lab from generated test signals"
      << (p.selfOscillating ? "; it self-oscillates in a bounded way" : "") << ".";
    section ("What was discovered");
    line ("A measured " + std::string (shapeName (p.shape)) + " response with " + number (p.resonanceDb) + " dB of resonance above the median level (bandwidth-derived Q "
          + number (p.q) + "), impulse response length " + number (p.decay) + " s, level dependence " + number (p.levelDependence) + ". The shape label is a classification of the measurement, not a claim of novelty.");
    section ("How it works (signal flow)");
    for (int i = 0; i < (int) a.nodes.size(); ++i)
    {
        std::string feeds; for (const auto& e : a.edges) if (e.from == i) feeds += (feeds.empty() ? "" : ", ") + std::string ("node ") + std::to_string (e.to + 1);
        line ("Node " + std::to_string (i + 1) + ": " + moduleName (a.nodes[(size_t) i].type) + (i == a.entryNode ? " (input)" : "") + (feeds.empty() ? "" : " -> " + feeds) + (i == a.output ? " -> Out" : ""));
    }
    section ("Mathematical principles");
    bool anyEq = false;
    for (const auto& n : a.nodes)
        if (n.type == "equation")
        {
            anyEq = true;
            if (n.origin.rfind ("neural ", 0) == 0) line ("Neural architecture (weights trained by an evolution strategy): " + originText (n.origin) + ".");
            line ("Equation (x = input, c = coefficients A..D, previous = one-sample memory): " + equationText (n.script));
        }
    if (! anyEq) line ("The response comes from the participating modules' own algorithms; recursion appears through Feedback modules and module state.");
    if (a.count (Role::feedback)) line (std::to_string (a.count (Role::feedback)) + " explicit Feedback path(s) recirculate the output one internal block later.");
    section ("Parameters and modulation");
    if (controls.empty()) line ("No knob changed the measured response by 1 dB on average; every module knob stays editable on the grid.");
    for (const auto& c : controls) line (c.name + ": node " + std::to_string (c.node + 1) + " " + moduleName (a.nodes[(size_t) c.node].type) + " (mean response change " + number (c.effect) + " dB); audio-rate modulatable through its mod input.");
    section ("Measured response");
    std::string mag, gd;
    for (int k = 0; k < 48; k += 6) { mag += number (responseHz (k)) + " Hz " + number (p.magnitudeDb[(size_t) k]) + " dB, "; gd += number (p.groupDelayMs[(size_t) k]) + " ms, "; }
    line ("Magnitude: " + mag); line ("Group delay at the same points: " + gd);
    line ("Latency (impulse response peak) " + number (p.latencySamples) + " samples; DC with silent input " + number (p.dc) + "; new partials under load " + number (p.newPartials)
          + "; aliasing " + number (p.alias.aliasing) + " (uncertain " + number (p.alias.uncertain) + "); CPU " + number (p.nsPerSample) + " ns/sample (test rig).");
    line ("Stability: bounded at knob extremes, under 7 Hz knob modulation and at high input level.");
    section ("Musical applications");
    line (p.selfOscillating ? "Tuned resonant tones, drones, pinged percussion." : p.shape == 4 ? "Formant-like and vocal colorations, resonant textures."
          : p.shape == 5 ? "Phase coloration, stereo widening in combination, transient smearing." : "Tone shaping, sweeps and resonant movement under modulation.");
    section ("Generated code");
    line (nativeWhy.empty() ? "Native C++ composition (stereo, runs the registered modules through the Open Grid host)." : "Native C++ composition: " + nativeWhy + ".");
    line (standaloneWhy.empty() ? "Standalone C++ project (Open Grid engine sources, no host) written with C++ output." : "Standalone C++ project: " + standaloneWhy + ".");
    section ("Research lineage");
    line (lineage.empty() ? "Found from scratch in this session." : lineage);
    return o.str();
}

//------------------------------------------------------------------------------ oscillator: audio-rate modulation continuity, note durations
inline double clickRatio (const std::vector<float>& y)
{
    if (y.size() < 3) return 0;
    double peak = 0, sum = 0;
    for (size_t i = 2; i < y.size(); ++i) { const double d = std::abs (y[i] - 2 * y[i - 1] + y[i - 2]); peak = std::max (peak, d); sum += d * d; }
    const double rms = std::sqrt (sum / (y.size() - 2));
    return rms > 1e-12 ? peak / rms : 0;
}
// a control is kept only when a 40 Hz modulation of it does not create discontinuities beyond the unmodulated sound
inline bool continuousUnderModulation (const Architecture& a, const Control& c, float rate)
{
    const auto* s = specOf (a.nodes[(size_t) c.node]);
    if (! s) return false;
    int port = -1;
    for (int p = 0; p < (int) s->ins.size(); ++p) if (s->ins[(size_t) p].param == c.param && s->ins[(size_t) p].autoMod) port = p;
    if (port < 0) for (int p = 0; p < (int) s->ins.size(); ++p) if (s->ins[(size_t) p].param == c.param) port = p;
    if (port < 0) return false;
    const auto play = [&] (const Architecture& v)
    {
        auto n = factory (v, rate)();
        if (! n) return std::vector<float> {};
        bench::detail::Rig rig (std::move (n), rate);
        rig.noteOn (57.0f); rig.render ((int) (rate * 0.05f), {});
        rig.render ((int) (rate * 0.4f), a.domain == 1 ? std::function<float (int64_t)> ([] (int64_t t) { return 0.25f * noiseSample (t); }) : std::function<float (int64_t)> {});
        return rig.L;
    };
    const auto ref = play (a);
    if (ref.empty()) return false;
    const double reference = clickRatio (ref);
    // slow, medium and audio-rate modulation at moderate and deep depth
    for (const float hz : { 5.0f, 40.0f, 440.0f })
        for (const float depth : { 0.2f, 0.8f })
        {
            const auto m = withLfo (a, c.node, port, hz, depth);
            if (! m) return false;
            const auto mod = play (*m);
            if (! bounded (mod) || clickRatio (mod) > 3.0 * reference + 2.0) return false;
        }
    return true;
}
// autocorrelation pitch (Hz) of a steady segment, 0 when not periodic
inline double pitchOf (const std::vector<float>& y, float rate)
{
    if (y.size() < 4096) return 0;
    const size_t off = y.size() - 4096; const int maxLag = (int) (rate / 25.0f), minLag = (int) (rate / 5000.0f);
    double e0 = 0; for (size_t i = 0; i < 2048; ++i) e0 += (double) y[off + i] * y[off + i];
    if (e0 < 1e-9) return 0;
    int best = 0; double bestV = 0;
    for (int lag = std::max (2, minLag); lag < std::min (maxLag, 2048); ++lag)
    {
        double c = 0; for (size_t i = 0; i < 2048; ++i) c += (double) y[off + i] * y[off + i + (size_t) lag];
        if (c / e0 > bestV + 1e-9) { bestV = c / e0; best = lag; }
        if (bestV > 0.9 && c / e0 < bestV * 0.8) break;                // first strong peak
    }
    return bestV > 0.6 && best > 0 ? rate / best : 0;
}
// voices across their pitch range, audio-rate FM / PM and parameter modulation (bounded chaos allowed)
inline std::string voiceRanges (const Architecture& a, const std::vector<Control>& controls, float rate, bool periodic, const std::function<bool()>& stop)
{
    const auto render = [&] (const Architecture& v, float note, const std::function<float (int64_t)>& fm)
    {
        auto n = factory (v, rate)();
        if (! n) return std::vector<float> {};
        bench::detail::Rig rig (std::move (n), rate);
        rig.noteOn (note); rig.render ((int) (rate * 0.35f), fm);
        return rig.L;
    };
    for (const float note : { 24.0f, 36.0f, 48.0f, 60.0f, 72.0f, 84.0f, 96.0f, 108.0f })
    {
        if (stop()) return "stopped";
        const auto y = render (a, note, {});
        if (! bounded (y)) return "unbounded at note " + std::to_string ((int) note);
        double e = 0; for (float v : y) e += v * v;
        if (e / y.size() < 1e-8) return "silent at note " + std::to_string ((int) note);
        if (periodic && note >= 36 && note <= 96)
        {
            const double expect = 440.0 * std::exp2 ((note - 69.0) / 12.0), got = pitchOf (y, rate);
            if (got > 0)
            {
                double cents = 1200.0 * std::log2 (got / expect);
                for (int oct = -3; oct <= 3; ++oct) cents = std::min (std::abs (cents), std::abs (1200.0 * std::log2 (got / (expect * std::exp2 (oct)))));
                if (cents > 50) return "pitch off by " + std::to_string ((int) cents) + " cents at note " + std::to_string ((int) note);
            }
        }
    }
    // audio-rate FM through the voice input at several ratios and depths
    for (const double ratio : { 0.5, 1.0, 3.7 })
        for (const double depth : { 0.1, 1.0 })
        {
            const double f = 440.0 * std::exp2 ((57.0 - 69.0) / 12.0);
            const auto y = render (a, 57.0f, [=] (int64_t t) { return (float) (depth * f * std::sin (2 * std::numbers::pi * f * ratio * t / rate)); });
            if (! bounded (y)) return "unbounded under audio-rate FM";
        }
    // PM / phase inputs of the sources, driven at audio rate
    for (int k = 0; k < (int) a.nodes.size(); ++k)
        if (a.nodes[(size_t) k].role == Role::source)
            if (const auto* s = specOf (a.nodes[(size_t) k]))
                for (int p = 0; p < (int) s->ins.size(); ++p)
                    if (s->ins[(size_t) p].type == SigType::Phase || s->ins[(size_t) p].name == "PM")
                        if (const auto m = withLfo (a, k, p, 220.0f, 0.5f)) if (! bounded (render (*m, 57.0f, {}))) return "unbounded under audio-rate phase modulation";
    for (const auto& c : controls) if (! continuousUnderModulation (a, c, rate)) return "control " + c.name + " is discontinuous under modulation";
    return {};
}
// filters across control grids, input levels, feedback amounts and modulation rates (bounded self-oscillation allowed)
inline std::string filterRanges (const Architecture& a, const std::vector<Control>& controls, float rate, const std::function<bool()>& stop)
{
    const auto noise = [] (float level) { return [level] (int64_t t) { return level * noiseSample (t); }; };
    const auto setNorm = [] (Architecture& v, const Control& c, float norm)
    {
        const auto* s = specOf (v.nodes[(size_t) c.node]); if (! s) return;
        auto& ps = v.nodes[(size_t) c.node].params;
        ps.erase (std::remove_if (ps.begin(), ps.end(), [&] (auto& q) { return q.first == c.param; }), ps.end());
        ps.push_back ({ c.param, s->params[(size_t) c.param].fromNorm (norm) });
    };
    const size_t dims = std::min<size_t> (2, controls.size());
    for (const float x : { 0.05f, 0.5f, 0.95f })
        for (const float y : { 0.05f, 0.5f, 0.95f })
            for (const float level : { 0.05f, 0.5f, 1.0f })
            {
                if (stop()) return "stopped";
                if (dims < 2 && y != 0.5f) continue;
                auto v = a;
                if (dims >= 1) setNorm (v, controls[0], x);
                if (dims >= 2) setNorm (v, controls[1], y);
                if (! bounded (renderInput (v, rate, (int) (rate * 0.2f), noise (level)))) return "unbounded in the control / level grid";
            }
    for (int k = 0; k < (int) a.nodes.size(); ++k)
        if (a.nodes[(size_t) k].role == Role::feedback)
            for (const float g : { -0.95f, 0.95f })
            {
                auto v = a; v.nodes[(size_t) k].params = { { 1, g } };
                if (! bounded (renderInput (v, rate, (int) (rate * 0.3f), noise (0.5f)))) return "unbounded at feedback " + std::to_string (g);
            }
    for (const auto& c : controls) if (! continuousUnderModulation (a, c, rate)) return "control " + c.name + " is discontinuous under modulation";
    return {};
}

//------------------------------------------------------------------------------ presets: generated, then validated
inline std::vector<std::vector<float>> presetsFor (const Architecture& a, const std::vector<Control>& controls)
{
    std::vector<float> published;
    for (const auto& c : controls)
    {
        const auto* s = specOf (a.nodes[(size_t) c.node]);
        float v = s ? s->params[(size_t) c.param].defV : 0.0f;
        for (const auto& [i, x] : a.nodes[(size_t) c.node].params) if (i == c.param) v = x;
        published.push_back (s ? s->params[(size_t) c.param].toNorm (v) : 0.5f);
    }
    std::vector<std::vector<float>> out { published };
    static constexpr float spans[3][2] { { 0.2f, 0.8f }, { 0.8f, 0.2f }, { 0.5f, 0.95f } };
    for (const auto& sp : spans) { auto p = published; for (size_t k = 0; k < p.size() && k < 2; ++k) p[k] = sp[k]; out.push_back (p); }
    return out;
}
// a preset is published only when it sounds: bounded, not silent, no DC (voices: a note; effects / filters: noise)
inline bool validPreset (Architecture a, const std::vector<Control>& controls, const std::vector<float>& values, float rate)
{
    for (size_t k = 0; k < controls.size() && k < values.size(); ++k)
    {
        const auto& c = controls[k]; const auto* s = specOf (a.nodes[(size_t) c.node]); if (! s) return false;
        auto& ps = a.nodes[(size_t) c.node].params;
        ps.erase (std::remove_if (ps.begin(), ps.end(), [&] (auto& q) { return q.first == c.param; }), ps.end());
        ps.push_back ({ c.param, s->params[(size_t) c.param].fromNorm (values[k]) });
    }
    std::vector<float> y;
    if (a.domain == 1) y = renderInput (a, rate, (int) (rate * 0.5f), [] (int64_t t) { return 0.3f * noiseSample (t); });
    else { auto n = factory (a, rate)(); if (! n) return false; bench::detail::Rig rig (std::move (n), rate); rig.noteOn (60.0f); rig.render ((int) (rate * 0.5f), {}); y = rig.L; }
    if (! bounded (y)) return false;
    double e = 0, m = 0; for (float v : y) { e += v * v; m += v; }
    const double rms = std::sqrt (e / y.size());
    return rms > 1e-4 && std::abs (m / y.size()) < 0.25 * rms + 0.005;
}
// short, medium and long notes start, sustain and end cleanly (bounded, released voices fall silent)
inline bool noteDurations (const bench::Factory& f, float rate)
{
    for (const float seconds : { 0.03f, 0.2f, 1.0f })
    {
        auto n = f();
        if (! n) return false;
        bench::detail::Rig rig (std::move (n), rate);
        rig.noteOn (60.0f);
        rig.render ((int) (rate * seconds), {});
        if (! bounded (rig.L)) return false;
        rig.vi.gate = false;
        rig.render ((int) (rate * 0.6f), {});
        if (! bounded (rig.L)) return false;
        double tail = 0; for (size_t i = rig.L.size() - (size_t) (rate * 0.1f); i < rig.L.size(); ++i) tail = std::max (tail, (double) std::abs (rig.L[i]));
        if (tail > 0.003) return false;
    }
    return true;
}

//------------------------------------------------------------------------------ research vocabulary statistics (persistent)
struct Vocabulary
{
    std::map<std::string, std::pair<double, double>> modules;          // type -> (trials, accepted)
    std::vector<uint64_t> explored = std::vector<uint64_t> (1024, 0);   // 65536-bit filter of explored structures
    void record (const Architecture& a, bool accepted)
    {
        for (const auto& n : a.nodes) { auto& s = modules[n.type]; s.first += 1; s.second += accepted ? 1 : 0; }
        const auto h = std::hash<std::string>{} (shape (a));
        for (int k = 0; k < 3; ++k) { const auto bit = (h >> (k * 16)) & 0xffff; explored[bit >> 6] |= 1ull << (bit & 63); }
    }
    bool seen (const Architecture& a) const
    {
        const auto h = std::hash<std::string>{} (shape (a));
        for (int k = 0; k < 3; ++k) { const auto bit = (h >> (k * 16)) & 0xffff; if (! (explored[bit >> 6] & (1ull << (bit & 63)))) return false; }
        return true;
    }
    // Laplace-smoothed success rate of a module type (1 = no evidence yet)
    double weight (const std::string& type) const
    {
        const auto it = modules.find (type);
        if (it == modules.end()) return 1.0;
        return 0.25 + 1.5 * (it->second.second + 1.0) / (it->second.first + 2.0);
    }
    std::string save() const
    {
        std::ostringstream o; o << std::setprecision (9) << "VOC1 " << modules.size();
        for (const auto& [t, s] : modules) o << ' ' << t << ' ' << s.first << ' ' << s.second;
        for (auto w : explored) o << ' ' << w;
        return o.str();
    }
    bool load (const std::string& text)
    {
        std::istringstream in (text); std::string tag; size_t n = 0;
        if (! (in >> tag >> n) || tag != "VOC1" || n > 100000) return false;
        Vocabulary v;
        for (size_t k = 0; k < n; ++k) { std::string t; double a = 0, b = 0; if (! (in >> t >> a >> b)) return false; v.modules[t] = { a, b }; }
        for (auto& w : v.explored) if (! (in >> w)) return false;
        *this = std::move (v);
        return true;
    }
};
} // namespace sg::discovery::graph::oscillator::modules
