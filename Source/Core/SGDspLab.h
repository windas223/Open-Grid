#pragma once

#include "SGBench.h"
#include "SGEngine.h"
#include <random>

namespace sg::lab
{
// Registry signatures are the authority for ports, parameters and execution semantics.
// A serial candidate is a lowered graph with an explicit audio input and audio output.
struct Operation
{
    std::string type;
    int input = 0, output = 0;
    SigType inputType = SigType::Audio, outputType = SigType::Audio;
    bool locked = false;
    std::vector<std::pair<int, float>> parameters;
    bool operator== (const Operation&) const = default;
};

using Graph = std::vector<Operation>;
inline constexpr std::size_t maximumOperations = 4;

inline std::vector<Operation> discover()
{
    std::vector<Operation> result;
    for (const auto& entry : Registry::get().all())
    {
        const auto& s = entry->spec;
        // Only self-contained built-in processors are evaluated automatically.
        if (s.hidden || s.isSink || s.midiNode || s.breaksCycle || s.cat == Category::Plugin
            || s.id == "cpp_code" || s.id == "script" || s.id == "group")
            continue;
        const auto audio = [] (const PortSpec& p) { return p.type == SigType::Audio; };
        const auto in = std::find_if (s.ins.begin(), s.ins.end(), audio);
        const auto out = std::find_if (s.outs.begin(), s.outs.end(), audio);
        if (in != s.ins.end() && out != s.outs.end())
            result.push_back ({ s.id, int (in - s.ins.begin()), int (out - s.outs.begin()), in->type, out->type, false, {} });
    }
    std::sort (result.begin(), result.end(), [] (const auto& a, const auto& b) { return a.type < b.type; });
    return result;
}

inline Patch lower (const Graph& graph, const std::vector<Operation>& catalog)
{
    Patch patch;
    patch.settings.gridMode = GridMode::AudioFX;
    patch.settings.voices = 1;
    patch.settings.multiThreaded = false;
    patch.name = "DSP Lab candidate";
    if (graph.empty() || graph.size() > maximumOperations) return {};
    const auto* input = patch.add ("audio_in", 0, 0);
    if (input == nullptr) return {};
    int previous = input->id, output = 0;
    float x = 240.0f;
    for (const auto& op : graph)
    {
        const auto known = std::find_if (catalog.begin(), catalog.end(), [&] (const auto& c)
        {
            return c.type == op.type && c.input == op.input && c.output == op.output
                && op.inputType == c.inputType && op.outputType == c.outputType;
        });
        if (known == catalog.end()) return {};
        auto* n = patch.add (op.type, x, 0);
        if (n == nullptr || ! patch.connect (previous, output, n->id, op.input)) return {};
        n->global = true;
        for (const auto& [index, value] : op.parameters)
        {
            if (index < 0 || index >= n->node->numParams() || ! std::isfinite (value)) return {};
            n->node->setParam (index, value);
        }
        previous = n->id;
        output = op.output;
        x += 240.0f;
    }
    const auto* sink = patch.add ("audio_out", x, 0);
    if (sink == nullptr || ! patch.connect (previous, output, sink->id, 0)) return {};
    return patch;
}

inline Graph generate (const std::vector<Operation>& catalog, std::mt19937& rng)
{
    if (catalog.empty()) return {};
    Graph result;
    const auto count = 1 + rng() % 2;
    for (std::mt19937::result_type i = 0; i < count; ++i)
        result.push_back (catalog[rng() % catalog.size()]);
    return result;
}

inline Graph mutate (Graph graph, const std::vector<Operation>& catalog, std::mt19937& rng)
{
    if (graph.empty() || catalog.empty()) return graph;
    const auto index = rng() % graph.size();
    const auto replacement = catalog[rng() % catalog.size()];
    if (graph.size() < maximumOperations && rng() % 3 == 0)
        graph.insert (graph.begin() + index, replacement);
    else if (! graph[index].locked && graph.size() > 1 && rng() % 3 == 0)
        graph.erase (graph.begin() + index);
    else if (! graph[index].locked)
        graph[index] = replacement;
    return graph;
}

inline Graph crossover (const Graph& a, const Graph& b, std::mt19937& rng)
{
    if (a.empty() || b.empty()) return a;
    const auto keep = 1 + rng() % a.size();
    const auto start = rng() % b.size();
    auto result = Graph (a.begin(), a.begin() + keep);
    const auto count = std::min (maximumOperations - result.size(), b.size() - start);
    result.insert (result.end(), b.begin() + start, b.begin() + start + count);
    if (std::any_of (a.begin() + keep, a.end(), [] (const auto& op) { return op.locked; })
        || std::any_of (b.begin(), b.begin() + start, [] (const auto& op) { return op.locked; })
        || std::any_of (b.begin() + start + count, b.end(), [] (const auto& op) { return op.locked; }))
        return a;
    return result;
}

// Bench adapter, used exclusively on workers. It delegates the candidate graph to
// the ordinary patch compiler and DSP engine. No live processor is referenced.
class BenchGraph final : public Node
{
public:
    explicit BenchGraph (Patch p) : Node (description), patch (std::move (p)) {}
    void prepare (float rate) override
    {
        engine.prepare (rate, 64);
        const auto r = engine.rebuild (patch);
        valid = r.warnings.empty();
        delay = engine.pathLatency();
    }
    bool compiled() const noexcept { return valid; }
    float latencySamples() const override { return static_cast<float> (delay); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (valid)
            engine.process (out, 2, in, 2, side, 2, c.n, nullptr, 0);
        else
            for (int ch = 0; ch < 2; ++ch) std::fill_n (out[ch], c.n, 0.0f);
    }
    static NodeSpec describe()
    {
        NodeSpec s;
        s.id = "lab_graph"; s.name = "DSP Lab graph";
        s.ins = { pin ("In", SigType::Audio) };
        s.outs = { pout ("Out", SigType::Audio) };
        s.forceGlobal = true;
        return s;
    }
private:
    inline static const NodeSpec description = describe();
    Patch patch;
    Engine engine { 1 };
    float zero[64] {};
    const float* side[2] { zero, zero };
    int delay = 0;
    bool valid = false;
};

struct Candidate
{
    Graph graph;
    bench::Report report;
    int generation = 0;
    double score = 0.0;
};

template <class Stop, class Complete>
void evolve (const std::vector<Operation>& catalog, unsigned seed, float rate, Stop stop, Complete complete,
             const std::function<float (const Graph&)>& prioritize = {}, int exploreEvery = 3,
             const std::function<bool (const Graph&)>& known = {},
             const std::function<float (const Graph&)>& information = {})
{
    if (catalog.empty()) return;
    std::mt19937 rng (seed);
    std::vector<Candidate> ranked;
    std::vector<Graph> tested;
    constexpr int generations = 2, population = 3;
    const auto duplicate = [&] (const Graph& graph)
    {
        return std::find (tested.begin(), tested.end(), graph) != tested.end() || (known && known (graph));
    };
    for (int generation = 0; generation < generations && ! stop(); ++generation)
    {
        const auto parents = ranked;
        for (int i = 0; i < population && ! stop(); ++i)
        {
            Graph graph;
            for (int attempt = 0; attempt < 8; ++attempt)
            {
                graph = parents.empty() ? generate (catalog, rng)
                    : i == 0 ? mutate (parents.front().graph, catalog, rng)
                    : crossover (parents.front().graph, parents.back().graph, rng);
                if (! duplicate (graph)) break;
                graph = generate (catalog, rng);
            }
            if (graph.empty() || duplicate (graph)) continue;
            const bool explore = (generation * population + i) % std::max (2, exploreEvery) == 0;
            const auto& rank = explore ? information : prioritize;
            if (rank && std::isfinite (rank (graph)))
            {
                float best = rank (graph);
                for (int proposal = 0; proposal < 5; ++proposal)
                {
                    auto alternative = proposal % 2 == 0 ? generate (catalog, rng) : mutate (graph, catalog, rng);
                    if (alternative.empty() || duplicate (alternative)) continue;
                    const auto score = rank (alternative);
                    if (score > best) { graph = std::move (alternative); best = score; }
                }
            }
            tested.push_back (graph);
            auto probePatch = lower (graph, catalog);
            if (probePatch.nodes.empty()) continue;
            BenchGraph probe (std::move (probePatch));
            probe.prepare (rate);
            if (! probe.compiled()) continue;
            auto report = bench::run ([&]() -> std::unique_ptr<Node>
            {
                auto patch = lower (graph, catalog);
                if (patch.nodes.empty()) return {};
                return std::make_unique<BenchGraph> (std::move (patch));
            }, { rate, true });
            const auto audible = std::any_of (report.wave.begin(), report.wave.end(),
                [] (float x) { return std::abs (x) >= 1.0e-5f; });
            if (! audible)
                report.add ("Search", "Audibility", "Silent for the Bench stimulus", bench::Fail);
            if (std::any_of (report.wave.begin(), report.wave.end(), [] (float x) { return ! std::isfinite (x); }))
                report.add ("Search", "Finite output", "Nonfinite response", bench::Fail);
            // Warning/failure counts dominate. Then prefer lower alias residual and cost.
            const double score = report.fails * 100000.0 + report.warns * 1000.0
                + std::clamp (static_cast<double> (report.aliasDb), -160.0, 0.0)
                + 0.01 * report.nsPerSample;
            Candidate c { graph, std::move (report), generation, score };
            complete (c);
            if (c.report.results.empty() || c.report.fails > 0 || ! std::isfinite (score)) continue;
            ranked.push_back (std::move (c));
            std::stable_sort (ranked.begin(), ranked.end(), [] (const auto& a, const auto& b) { return a.score < b.score; });
            if (ranked.size() > population) ranked.resize (population);
        }
    }
}
}
