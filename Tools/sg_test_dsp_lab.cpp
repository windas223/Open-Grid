#include "SGDspLab.h"
#include <cstdio>

int main()
{
    const auto catalog = sg::lab::discover();
    const auto gain = std::find_if (catalog.begin(), catalog.end(), [] (const auto& op) { return op.type == "gain"; });
    if (gain == catalog.end()) return 1;

    std::mt19937 a (31), b (31);
    if (sg::lab::generate (catalog, a) != sg::lab::generate (catalog, b)) return 2;
    auto locked = *gain;
    locked.locked = true;
    sg::lab::Graph graph { locked, *gain };
    bool changed = false;
    for (int i = 0; i < 20; ++i)
    {
        const auto next = sg::lab::mutate (graph, catalog, a);
        if (std::find (next.begin(), next.end(), locked) == next.end()) return 3;
        changed |= next != graph;
    }
    if (! changed || sg::lab::crossover ({ locked }, { *gain }, a).size() != 2) return 4;

    auto valid = sg::lab::lower (graph, catalog);
    if (valid.nodes.size() != 4 || valid.cables.size() != 3) return 5;
    graph[0].inputType = sg::SigType::Gate;
    if (! sg::lab::lower (graph, catalog).nodes.empty()) return 6;

    sg::lab::BenchGraph probe (std::move (valid));
    probe.prepare (48000);
    if (! probe.compiled()) return 7;
    int measured = 0, accepted = 0;
    const std::vector<sg::lab::Operation> pool { *gain };
    sg::lab::evolve (pool, 31, 48000, [&] { return measured >= 2; }, [&] (const auto& candidate)
    {
        ++measured;
        if (candidate.report.fails != 0) std::puts (candidate.report.text().c_str());
        if (candidate.report.fails == 0 && ! candidate.report.results.empty()
            && std::isfinite (candidate.score)) ++accepted;
    });
    std::printf ("Catalog: %zu typed stages, %d measured, %d accepted\n", catalog.size(), measured, accepted);
    if (measured != 2 || accepted != 2) return 8;
    int full = 0, viable = 0, secondGeneration = 0;
    sg::lab::evolve (catalog, 31, 48000, [] { return false; }, [&] (const auto& c)
    {
        ++full;
        viable += c.report.fails == 0 && ! c.report.results.empty();
        secondGeneration += c.generation == 1;
        std::printf ("Generation %d, score %.2f, failures %d:", c.generation + 1, c.score, c.report.fails);
        for (const auto& op : c.graph) std::printf (" %s", op.type.c_str());
        std::puts ("");
    });
    std::printf ("Full catalog: %d measured, %d viable, %d second generation\n", full, viable, secondGeneration);
    return viable > 0 && secondGeneration > 0 ? 0 : 9;
}
