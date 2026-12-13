#pragma once

#include "SGDspResearch.h"
#include "SGDspScaleGradient.h"
#include <limits>

namespace sg::neuroevolution
{
struct Genome
{
    discovery::Program program {};
    int id = 0, parentA = 0, parentB = 0;
};

struct Policy
{
    struct Evidence { int trials = 0, accepted = 0; };
    std::array<Evidence, 2> hypothesis {};
    std::array<double,2> cost {1,1};
    void observeCost(bool spectralMode, double units)
    { auto& c=cost[spectralMode?1:0]; c=0.9*c+0.1*std::clamp(units,1.0,10000.0); }
    std::array<Evidence, int (discovery::Op::count)> operators {};

    static double estimate (Evidence value) { return (1.0 + value.accepted) / (2.0 + value.trials); }
    void observeHypothesis (bool spectralMode, bool accepted)
    {
        auto& e = hypothesis[spectralMode ? 1 : 0];
        if (e.trials >= 4096) { e.trials /= 2; e.accepted /= 2; }
        ++e.trials;
        if (accepted) ++e.accepted;
    }
    bool spectral (int round) const
    {
        if (round % 4 < 2) return round % 2 != 0;
        const double total = 2.0 + hypothesis[0].trials + hypothesis[1].trials;
        const auto rank = [total] (Evidence e)
        {
            return estimate (e) + 0.4 * std::sqrt (std::log (total) / (1.0 + e.trials));
        };
        return rank (hypothesis[1])/std::sqrt(cost[1]) > rank (hypothesis[0])/std::sqrt(cost[0]);
    }

    void observe (const discovery::Program& p, bool spectralMode, bool accepted)
    {
        const auto update = [accepted] (Evidence& e)
        {
            if (e.trials >= 4096) { e.trials /= 2; e.accepted /= 2; }
            ++e.trials;
            if (accepted) ++e.accepted;
        };
        update (hypothesis[spectralMode ? 1 : 0]);
        const auto active = discovery::active (p);
        std::array<bool, int (discovery::Op::count)> seen {};
        for (int i = 0; i < discovery::Program::size; ++i)
            if (active[i + 4]) seen[int (p.graph[i].op)] = true;
        for (size_t i = 0; i < seen.size(); ++i)
            if (seen[i]) update (operators[i]);
    }

    void observeTypedOperators(std::span<const bool> seen, bool accepted)
    {
        for(size_t i=0;i<operators.size() && i<seen.size();++i)
            if(seen[i])
            {
                auto& e=operators[i];
                if(e.trials>=4096) {e.trials/=2; e.accepted/=2;}
                ++e.trials; if(accepted) ++e.accepted;
            }
    }
    discovery::Op chooseOperator (std::mt19937& rng) const
    {
        std::array<double, int (discovery::Op::count)> weights;
        for (size_t i = 0; i < weights.size(); ++i)
            weights[i] = 0.25 + estimate (operators[i]);
        std::discrete_distribution<int> pick (weights.begin(), weights.end());
        return static_cast<discovery::Op> (pick (rng));
    }

    // 0 equations, 1 module cycles, 2 hybrid, 3 live module architectures (v2: executable modules with their state)
    std::array<Evidence,4> oscillatorStrategies {};
    int oscillatorStrategy(std::mt19937& rng) const
    {
        std::array<double,4> weights{};
        for(size_t i=0;i<weights.size();++i)
            weights[i]=0.15+estimate(oscillatorStrategies[i])+0.35/std::sqrt(1.0+oscillatorStrategies[i].trials);
        return std::discrete_distribution<int>(weights.begin(),weights.end())(rng);
    }
    void observeOscillatorStrategy(size_t strategy,bool accepted)
    {
        auto& e=oscillatorStrategies.at(strategy);
        if(e.trials>=4096){e.trials/=2;e.accepted/=2;}
        ++e.trials;
        if(accepted) ++e.accepted;
    }

    std::string encode() const
    {
        std::ostringstream out;
        for (const auto& items : { std::span<const Evidence> (hypothesis), std::span<const Evidence> (operators) })
            for (const auto e : items) out << e.trials << ' ' << e.accepted << ' ';
        out << cost[0] << ' ' << cost[1];
        for(const auto e:oscillatorStrategies) out << ' ' << e.trials << ' ' << e.accepted;
        return out.str();
    }
    bool decode (const std::string& value)
    {
        std::istringstream in (value);
        for (const auto items : { std::span<Evidence> (hypothesis), std::span<Evidence> (operators) })
            for (auto& e : items)
                if (!(in >> e.trials >> e.accepted) || e.trials < 0 || e.trials > 4096
                    || e.accepted < 0 || e.accepted > e.trials) return false;
        in >> std::ws;
        if(in.eof()) {cost={1,1}; oscillatorStrategies={}; return true;}
        if(!(in>>cost[0]>>cost[1]) || !std::isfinite(cost[0]) || !std::isfinite(cost[1]) || cost[0]<1 || cost[1]<1) return false;
        in >> std::ws;
        if(in.eof()) {oscillatorStrategies={}; return true;}
        // older checkpoints store fewer strategies: the missing ones start without evidence
        for(auto& e:oscillatorStrategies)
        {
            in>>std::ws;
            if(in.eof()) { e={}; continue; }
            if(!(in>>e.trials>>e.accepted) || e.trials<0 || e.trials>4096 || e.accepted<0 || e.accepted>e.trials) return false;
        }
        in>>std::ws;
        return in.eof();
    }
};

inline bool supportedPopulation (int size) { return size >= 16 && size <= 4096 && (size & (size - 1)) == 0; }

inline std::string encode (const Genome& g)
{
    std::ostringstream out;
    out.imbue (std::locale::classic());
    out.precision (std::numeric_limits<double>::max_digits10);
    out << g.id << ' ' << g.parentA << ' ' << g.parentB << ' ' << g.program.scale << ' ' << g.program.output;
    for (const auto& op : g.program.graph) out << ' ' << int (op.op) << ' ' << op.a << ' ' << op.b;
    out << ' ' << g.program.drive << ' ' << g.program.feedback;
    for (const auto& op : g.program.graph) out << ' ' << op.weightA << ' ' << op.weightB;
    return out.str();
}

inline bool decode (const std::string& encoded, Genome& genome)
{
    std::istringstream in (encoded);
    in.imbue (std::locale::classic());
    auto& p = genome.program;
    if (!(in >> genome.id >> genome.parentA >> genome.parentB >> p.scale >> p.output)
        || genome.id < 1 || genome.parentA < 0 || genome.parentB < 0
        || genome.parentA >= genome.id || genome.parentB >= genome.id
        || ! std::isfinite (p.scale) || p.scale < 0.125 || p.scale > 2
        || p.output < 0 || p.output >= discovery::Program::size + 4) return false;
    for (int i = 0; i < discovery::Program::size; ++i)
    {
        int op;
        auto& gene = p.graph[i];
        if (!(in >> op >> gene.a >> gene.b) || op < 0 || op >= int (discovery::Op::count)
            || gene.a < 0 || gene.b < 0 || gene.a >= i + 4 || gene.b >= i + 4) return false;
        gene.op = static_cast<discovery::Op> (op);
        gene.weightA = gene.weightB = 1;
    }
    in >> std::ws;
    p.drive = 1; p.feedback = 0.25;
    p.exposeDrive = p.exposeFeedback = false;
    if (! in.eof())
    {
        if (!(in >> p.drive >> p.feedback) || ! std::isfinite (p.drive) || ! std::isfinite (p.feedback)
            || p.drive < 0.5 || p.drive > 1.5 || p.feedback < 0 || p.feedback > 0.45) return false;
        in >> std::ws;
        if (! in.eof())
        {
            for (auto& gene : p.graph)
                if (!(in >> gene.weightA >> gene.weightB) || ! std::isfinite (gene.weightA)
                    || ! std::isfinite (gene.weightB) || std::abs (gene.weightA) > 2 || std::abs (gene.weightB) > 2) return false;
            in >> std::ws;
            if (! in.eof()) return false;
        }
    }
    auto repaired = p;
    discovery::repair (repaired);
    if (repaired.output != p.output) return false;
    for (int i = 0; i < discovery::Program::size; ++i)
        if (repaired.graph[i].op != p.graph[i].op || repaired.graph[i].a != p.graph[i].a
            || repaired.graph[i].b != p.graph[i].b) return false;
    return true;
}

inline discovery::Program generate (std::mt19937& rng)
{
    auto p = discovery::generate (rng);
    for (auto& node : p.graph)
        if (rng() % 3 == 0) node.op = static_cast<discovery::Op> (rng() % int (discovery::Op::count));
    discovery::repair (p);
    return p;
}

inline void mutate (discovery::Program& p, std::mt19937& rng, const Policy* policy = nullptr)
{
    if (rng() % 2 == 0)
        p.graph[rng() % discovery::Program::size].op = policy ? policy->chooseOperator (rng)
            : static_cast<discovery::Op> (rng() % int (discovery::Op::count));
    else discovery::mutate (p, rng);
}

// Splice a variable activation subgraph around an existing signal, keeping
// register order valid. Its operators remain part of the same typed genome.
inline void spliceNeural (discovery::Program& p, std::mt19937& rng)
{
    using discovery::Op;
    const int width = 1 + int (rng() % 3), depth = 1 + int (rng() % 2);
    const bool residual = (rng() % 2) != 0;
    const int required = depth * width + (width - 1) + int (residual);
    const int start = std::max (0, p.output - 3);
    if (start + required > discovery::Program::size) return;
    const int input = p.output;
    std::array<int, 3> heads {};
    int next = start;
    for (int j = 0; j < width; ++j)
    {
        // Keep the first branch driven by the existing signal. The other
        // branches may take the bounded recurrent tap or external input.
        heads[j] = j == 0 || rng() % 3 == 0 ? input : int (rng() % 2);
        for (int k = 0; k < depth; ++k)
        {
            p.graph[next] = { rng() % 2 == 0 ? Op::saturate : Op::sine, heads[j], 0 };
            heads[j] = 4 + next++;
        }
    }
    int output = heads[0];
    for (int j = 1; j < width; ++j)
    {
        p.graph[next] = { rng() % 2 == 0 ? Op::sum : Op::product, output, heads[j] };
        output = 4 + next++;
    }
    if (residual)
    {
        p.graph[next] = { Op::sum, output, input };
        output = next + 4;
    }
    p.output = output;
    discovery::repair (p);
}

struct Generation
{
    std::vector<Genome> next, shortlist;
    int unique = 0, occupied = 0;
};

template <class Stop, class Batch, class Guide>
Generation advance (std::span<const Genome> population, int size, unsigned seed, int generation, float rate,
                    research::Objective objective, Stop stop, Batch batch, Guide guide, const Policy* policy = nullptr)
{
    Generation result;
    if (! supportedPopulation (size) || stop() || (! population.empty() && population.size() != size)) return result;
    std::mt19937 rng (research::roundSeed (seed, generation, false));
    std::vector<Genome> initial;
    if (population.empty())
    {
        for (int i = 0; i < size; ++i) initial.push_back ({ generate (rng), i + 1 });
        population = initial;
    }
    const auto signals = research::scoutSignals (rate, seed ^ 0xc07fa67u, objective);
    std::vector<discovery::Program> genomes;
    std::vector<size_t> indices;
    std::set<std::string> seen;
    for (size_t i = 0; i < population.size() && ! stop(); ++i)
    {
        const auto& g = population[i];
        auto p = g.program;
        discovery::simplify (p);
        const auto used = discovery::active (p);
        if (! used[0] || std::count (used.begin() + 4, used.end(), true) < 2
            || ! seen.insert (discovery::source (p)).second) continue;
        genomes.push_back (p);
        indices.push_back (i);
    }
    if (stop()) return {};
    result.unique = int (genomes.size());
    const auto scores = batch (std::span<const discovery::Program> (genomes), signals);
    struct Cell { int row = -1; double score = -1e9; };
    std::array<Cell, 64> cells {};
    std::array<int, 64> counts {};
    using Metric = discovery::Metrics;
    std::vector<Metric> metrics;
    for (size_t i = 0; i < genomes.size(); ++i)
    {
        if (stop()) return {};
        auto& p = genomes[i];
        const auto m = discovery::measure (p, discovery::Objective::openEnded);
        metrics.push_back (m);
        if (m.energy < 0.002 || ! std::isfinite (m.energy)) continue;
        double score = scores.size() == genomes.size() ? scores[i] : std::numeric_limits<double>::quiet_NaN();
        if (! std::isfinite (score))
            score = research::scoreProgram (p, signals);
        if (score >= 0.0) continue;
        const auto used = discovery::active (p);
        bool periodic = false;
        for (int j = 0; j < discovery::Program::size; ++j)
            periodic |= used[j + 4] && (p.graph[j].op == discovery::Op::sine || p.graph[j].op == discovery::Op::phaseSine);
        const int species = int (m.recursive) * 2 + int (periodic);
        const int variation = std::clamp (int (m.change * 6), 0, 3);
        const int contrast = std::clamp (int (-score * 4), 0, 3);
        const int cell = species * 16 + variation * 4 + contrast;
        ++counts[cell];
        const double merit = -score - 0.003 * m.operations;
        if (merit > cells[cell].score) cells[cell] = { int (i), merit };
    }
    std::vector<int> elites;
    for (int i = 0; i < int (cells.size()); ++i) if (cells[i].row >= 0) elites.push_back (i);
    result.occupied = int (elites.size());
    std::stable_sort (elites.begin(), elites.end(), [&] (int a, int b)
    {
        return cells[a].score + 0.15 / counts[a] > cells[b].score + 0.15 / counts[b];
    });
    const auto member = [&] (int cell) -> const Genome& { return population[indices[size_t (cells[cell].row)]]; };
    for (size_t i = 0; i < elites.size() && i < size_t (std::max (2, size / 8)); ++i)
        result.next.push_back (member (elites[i]));
    std::array<bool, 4> selectedSpecies {};
    for (int cell : elites)
        if (! selectedSpecies[cell / 16])
        {
            auto candidate = member (cell);
            candidate.program = genomes[size_t (cells[cell].row)];
            result.shortlist.push_back (candidate);
            selectedSpecies[cell / 16] = true;
        }
    const int mutations = result.occupied < 6 ? 4 : result.occupied < 12 ? 2 : 1;
    while (int (result.next.size()) < size)
    {
        if (stop()) return {};
        const int id = (generation + 1) * size + int (result.next.size()) + 1;
        Genome child { generate (rng), id };
        if (! elites.empty() && rng() % 5 != 0)
        {
            auto parent = elites[rng() % elites.size()];
            const auto alternative = elites[rng() % elites.size()];
            const auto priority = [&](int cell)
            {
                const auto row = size_t (cells[cell].row);
                return guide (genomes[row], metrics[row]);
            };
            if (priority (alternative) > priority (parent) && rng() % 3 != 0) parent = alternative;
            child.program = member (parent).program;
            child.parentA = member (parent).id;
            const auto other = elites[rng() % elites.size()];
            if (other != parent && rng() % 2 == 0)
            {
                const auto cut = rng() % discovery::Program::size;
                const auto& p = member (other);
                std::copy (p.program.graph.begin() + cut, p.program.graph.end(), child.program.graph.begin() + cut);
                child.parentB = p.id;
            }
            for (int j = 0; j < mutations; ++j) neuroevolution::mutate (child.program, rng, policy);
            discovery::repair (child.program);
            if (rng() % 4 == 0) spliceNeural (child.program, rng);
            if (rng() % 3 == 0)
            {
                auto& node = child.program.graph[rng() % discovery::Program::size];
                auto& weight = discovery::binary (node.op) && rng() % 2 == 0 ? node.weightB : node.weightA;
                weight = std::clamp (weight + (int (rng() % 31) - 15) * 0.02, -2.0, 2.0);
            }
            if (rng() % 4 == 0)
                child.program.scale = std::clamp (child.program.scale * (0.8 + (rng() % 41) / 100.0), 0.125, 2.0);
            if (rng() % 4 == 0)
                child.program.drive = std::clamp (child.program.drive + (int (rng() % 21) - 10) * 0.01, 0.5, 1.5);
            if (rng() % 4 == 0)
                child.program.feedback = std::clamp (child.program.feedback + (int (rng() % 17) - 8) * 0.01, 0.0, 0.45);
        }
        result.next.push_back (child);
    }
    return result;
}
}
