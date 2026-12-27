#pragma once

#include "SGDspGraphSource.h"
#include "SGDspResearch.h"
#include <numeric>
#include <set>
#include <iomanip>

namespace sg::discovery::graph
{
struct Individual { Genome graph; int id = 0, parentA = 0, parentB = 0; std::set<std::string> dependencies; };

inline std::string encode (const Individual& item)
{
    const auto& g = item.graph;
    std::ostringstream s;
    s.imbue (std::locale::classic());
    s.precision (17);
    s << (item.dependencies.empty() ? "G1 " : "G2 ") << item.id << ' ' << item.parentA << ' ' << item.parentB << ' ' << g.inputs.size()
      << ' ' << g.parameters.size() << ' ' << g.instructions.size() << ' ' << g.outputs.size();
    for (auto v : g.inputs) s << ' ' << int (v);
    for (const auto& p : g.parameters) s << ' ' << p.value << ' ' << p.minimum << ' ' << p.maximum;
    for (const auto& n : g.instructions)
        s << ' ' << int (n.kind) << ' ' << int (n.op) << ' ' << int (n.domain)
          << ' ' << n.a << ' ' << n.b << ' ' << n.value << ' ' << n.upper;
    for (auto v : g.outputs) s << ' ' << v;
    if (!item.dependencies.empty()) { s << ' ' << item.dependencies.size(); for (const auto& name : item.dependencies) s << ' ' << std::quoted(name); }
    return s.str();
}

inline bool decode (const std::string& value, Individual& item)
{
    std::istringstream s (value);
    s.imbue (std::locale::classic());
    size_t ports, params, count, outputs;
    std::string version;
    Individual parsed;
    if (!(s >> version >> parsed.id >> parsed.parentA >> parsed.parentB >> ports >> params >> count >> outputs)
        || (version != "G1" && version != "G2") || parsed.id < 1 || parsed.parentA < 0 || parsed.parentB < 0
        || parsed.parentA >= parsed.id || parsed.parentB >= parsed.id
        || ports > 32 || params > 1024 || count > 4096 || outputs > 32) return false;
    auto& g = parsed.graph;
    g.inputs.resize (ports); g.parameters.resize (params); g.instructions.resize (count); g.outputs.resize (outputs);
    for (auto& d : g.inputs) { int k; if (!(s >> k)) return false; d = static_cast<Domain> (k); }
    for (auto& p : g.parameters) if (!(s >> p.value >> p.minimum >> p.maximum)) return false;
    for (auto& op : g.instructions)
    {
        int k, code, d;
        if (!(s >> k >> code >> d >> op.a >> op.b >> op.value >> op.upper)
            || k < 0 || k > int (Kind::clamp) || code < 0 || code >= int (Op::count)) return false;
        op.kind = static_cast<Kind> (k); op.op = static_cast<Op> (code); op.domain = static_cast<Domain> (d);
    }
    for (auto& v : g.outputs) if (!(s >> v)) return false;
    if (version == "G2")
    {
        size_t dependencyCount = 0;
        if (!(s >> dependencyCount) || dependencyCount > value.size()/3) return false;
        for (size_t i=0; i<dependencyCount; ++i)
        {
            std::string name;
            if (!(s >> std::quoted(name)) || name.empty() || !parsed.dependencies.insert(name).second) return false;
        }
    }
    s >> std::ws;
    if (! s.eof() || ! g.valid()) return false;
    item = std::move (parsed);
    return true;
}

inline void prune (Genome& g)
{
    std::vector<bool> live (g.inputs.size() + g.instructions.size()), used (g.parameters.size());
    auto pending = g.outputs;
    while (! pending.empty())
    {
        const auto reg = pending.back();
        pending.pop_back();
        if (live[reg]) continue;
        live[reg] = true;
        if (reg < g.inputs.size()) continue;
        const auto& n = g.instructions[reg - g.inputs.size()];
        if (n.kind == Kind::parameter) used[n.a] = true;
        if (n.kind == Kind::history || n.kind == Kind::clamp || n.kind == Kind::operation) pending.push_back (n.a);
        if (n.kind == Kind::operation && binary (n.op)) pending.push_back (n.b);
    }
    std::vector<size_t> regs (live.size()), params (used.size());
    Genome compact;
    compact.inputs = g.inputs;
    for (size_t i = 0; i < g.inputs.size(); ++i) regs[i] = i;
    for (size_t i = 0; i < used.size(); ++i)
        if (used[i]) { params[i] = compact.parameters.size(); compact.parameters.push_back (g.parameters[i]); }
    for (size_t i = 0; i < g.instructions.size(); ++i)
        if (live[g.inputs.size() + i]) regs[g.inputs.size() + i] = append (compact, g.instructions[i]);
    for (auto& n : compact.instructions)
    {
        if (n.kind == Kind::parameter) n.a = params[n.a];
        if (n.kind == Kind::history || n.kind == Kind::clamp || n.kind == Kind::operation) n.a = regs[n.a];
        if (n.kind == Kind::operation && binary (n.op)) n.b = regs[n.b];
    }
    for (auto v : g.outputs) compact.outputs.push_back (regs[v]);
    g = std::move (compact);
}

inline void mutate (Genome& g, std::mt19937& rng)
{
    if (g.instructions.empty()) return;
    const auto original = g;
    auto& n = g.instructions[rng() % g.instructions.size()];
    const auto index = g.inputs.size() + size_t (&n - g.instructions.data());
    const auto pick = [&](size_t limit, Domain type, size_t fallback)
    {
        std::vector<size_t> refs;
        for (size_t i = 0; i < limit; ++i) if (g.domain (i) == type) refs.push_back (i);
        return refs.empty() ? fallback : refs[rng() % refs.size()];
    };
    switch (rng() % 12)
    {
        case 10:
            if (n.kind == Kind::operation && binary(n.op))
                n.b = pick(index, Domain::signal, n.b);
            break;
        case 11:
            if (n.kind == Kind::operation && n.op == Op::phaseSine)
            {
                // Explore phase-shaped branches without changing the typed interface.
                const auto prior = g.outputs[0];
                const auto phaseInput = n.a;
                const auto weight = append(g,{Kind::parameter,Op::sum,Domain::signal,g.parameters.size()});
                g.parameters.push_back({0.25,-1,1});
                const auto wave = append(g,{Kind::operation,Op::phaseSine,Domain::signal,phaseInput});
                const auto mix = append(g,{Kind::operation,Op::product,Domain::signal,wave,weight});
                g.outputs[0] = append(g,{Kind::operation,Op::sum,Domain::signal,prior,mix});
            }
            break;
        case 0:
            if (! g.parameters.empty())
            {
                auto& p = g.parameters[rng() % g.parameters.size()];
                p.value = std::clamp (p.value + (p.maximum - p.minimum) * (int (rng() % 21) - 10) * 0.015,
                                      p.minimum, p.maximum);
            }
            break;
        case 1:
            if (n.kind == Kind::operation || n.kind == Kind::clamp || n.kind == Kind::history)
                n.a = pick (n.kind == Kind::history ? g.inputs.size() + g.instructions.size() : index, *g.domain (n.a), n.a);
            break;
        case 2:
            if (n.kind == Kind::operation)
            {
                n.op = static_cast<Op> (rng() % int (Op::count));
                if (binary (n.op)) n.b = pick (index, Domain::signal, 0);
            }
            break;
        case 3: g.outputs[0] = pick (g.inputs.size() + g.instructions.size(), Domain::signal, g.outputs[0]); break;
        case 6:
        {
            // A trainable dense neuron over independently selected signal registers.
            const auto prior = g.outputs[0];
            size_t sum = append(g,{Kind::constant,Op::sum,Domain::signal,0,0,0});
            const size_t width = 2 + rng()%3;
            for(size_t j=0;j<width;++j)
            {
                const auto input=pick(prior+1,Domain::signal,prior);
                const auto weight=append(g,{Kind::parameter,Op::sum,Domain::signal,g.parameters.size()});
                g.parameters.push_back({double(int(rng()%101)-50)/100,-2,2});
                const auto product=append(g,{Kind::operation,Op::product,Domain::signal,input,weight});
                sum=append(g,{Kind::operation,Op::sum,Domain::signal,sum,product});
            }
            const auto bias=append(g,{Kind::parameter,Op::sum,Domain::signal,g.parameters.size()});
            g.parameters.push_back({0,-1,1});
            sum=append(g,{Kind::operation,Op::sum,Domain::signal,sum,bias});
            g.outputs[0]=append(g,{Kind::operation,rng()%2?Op::sine:Op::saturate,Domain::signal,sum});
            break;
        }
        case 8:
        {
            // Residual dense layer: preserve the parent path while exploring a new branch.
            const auto prior = g.outputs[0];
            size_t sum = append (g, {Kind::constant, Op::sum, Domain::signal, 0, 0, 0});
            for (size_t j = 0; j < 3; ++j)
            {
                const auto input = pick (prior + 1, Domain::signal, prior);
                const auto w = append (g, {Kind::parameter, Op::sum, Domain::signal, g.parameters.size()});
                g.parameters.push_back ({double(int(rng()%101)-50)/100, -2, 2});
                const auto v = append (g, {Kind::operation, Op::product, Domain::signal, input, w});
                sum = append (g, {Kind::operation, Op::sum, Domain::signal, sum, v});
            }
            const auto activation = append (g, {Kind::operation, Op::saturate, Domain::signal, sum});
            g.outputs[0] = append (g, {Kind::operation, Op::sum, Domain::signal, prior, activation});
            break;
        }
        case 9:
        {
            // Topology contraction, including removal of a redundant neural branch.
            if (n.kind == Kind::operation && g.domain(n.a) == n.domain)
            {
                const auto replacement = n.a;
                for (auto& op : g.instructions)
                {
                    if ((op.kind == Kind::operation || op.kind == Kind::history || op.kind == Kind::clamp) && op.a == index) op.a = replacement;
                    if (op.kind == Kind::operation && binary(op.op) && op.b == index) op.b = replacement;
                }
                for (auto& out : g.outputs) if (out == index) out = replacement;
            }
            break;
        }
        case 7:
            if(g.inputs.size()>1) g.outputs[0]=append(g,{Kind::operation,Op::sum,Domain::signal,g.outputs[0],size_t(rng()%g.inputs.size())});
            break;
        case 4:
        case 5:
        {
            const auto prior = g.outputs[0];
            const bool recurrent = rng() % 3 == 0;
            const auto input = recurrent ? append (g, { Kind::history, Op::sum, Domain::signal, prior }) : prior;
            const auto parameter = append (g, { Kind::parameter, Op::sum, Domain::signal, g.parameters.size() });
            g.parameters.push_back ({ 0.65, -1.5, 1.5 });
            const auto weighted = append (g, { Kind::operation, Op::product, Domain::signal, input, parameter });
            const auto activated = append (g, { Kind::operation, rng() % 2 ? Op::sine : Op::saturate, Domain::signal, weighted });
            g.outputs[0] = append (g, { Kind::operation, Op::sum, Domain::signal, prior, activated });
            if (recurrent) g.instructions[input - g.inputs.size()].a = g.outputs[0];
            break;
        }
    }
    if (g.valid()) prune (g);
    if (g.instructions.empty() || g.instructions.size() > 256 || g.parameters.size() > 63 || ! g.valid()) g = original;
}

inline bool crossover (Genome& g, const Genome& other)
{
    if (g.inputs != other.inputs || g.outputs.size() != 1 || other.outputs.size() != 1
        || g.instructions.size() + other.instructions.size() > 255
        || g.parameters.size() + other.parameters.size() > 63) return false;
    std::vector<size_t> ports (g.inputs.size());
    std::iota (ports.begin(), ports.end(), size_t (0));
    const auto inserted = insert (g, other, ports);
    if (! inserted) return false;
    g.outputs[0] = append (g, { Kind::operation, Op::product, Domain::signal, g.outputs[0], inserted->front() });
    prune (g);
    return true;
}

struct Fingerprint { double energy = 0, movement = 0, contrast = 0; bool valid = false; };

inline Fingerprint probe (const Genome& g, const research::ScoutSignals& signal)
{
    Fingerprint m;
    if (! g.valid() || g.outputs.size() != 1) return m;
    Voice voice (g);
    std::vector<double> input (g.inputs.size());
    std::array<Tangent, 1> y;
    std::array<double, 2> inEnergy {}, outEnergy {};
    double prior = 0;
    for (size_t i = 0; i < signal.size(); ++i)
    {
        for (size_t p = 0; p < input.size(); ++p)
            input[p] = signal[(i + 19 * p) % signal.size()];
        if (! voice.step (g, input, y) || std::abs (y[0].value) > 2) return {};
        const size_t window = i / research::scoutFrames;
        inEnergy[window] += input[0] * input[0];
        outEnergy[window] += y[0].value * y[0].value;
        m.movement += std::abs (y[0].value - prior);
        prior = y[0].value;
    }
    m.energy = (outEnergy[0] + outEnergy[1]) / signal.size();
    m.movement /= signal.size();
    if (std::min (outEnergy[0], outEnergy[1]) < 0.002) return m;
    m.contrast = std::min (24.0, std::abs (10 * std::log10 ((outEnergy[0] * inEnergy[1]) / (outEnergy[1] * inEnergy[0]))));
    m.valid = true;
    return m;
}

// Auditory-inspired spectral descriptor for research selection, not a listening model.
// Computed only on the elite pool so GPU population scoring remains intact.
using TimbreDescriptor = std::array<double, 12>;
inline std::optional<TimbreDescriptor> timbreDescriptor (const Genome& g, const research::ScoutSignals& signal)
{
    if (!g.valid() || g.outputs.size() != 1) return {};
    Voice voice(g);
    std::vector<double> input(g.inputs.size());
    std::array<Tangent,1> out;
    std::array<double, research::scoutFrames> samples {};
    for (size_t t=0; t<signal.size(); ++t)
    {
        for (size_t p=0; p<input.size(); ++p) input[p]=signal[(t+19*p)%signal.size()];
        if (!voice.step(g,input,out) || !std::isfinite(out[0].value) || std::abs(out[0].value)>2) return {};
        if (t>=samples.size()) samples[t-samples.size()]=out[0].value;
    }
    TimbreDescriptor bands {};
    constexpr double pi=3.14159265358979323846;
    for (size_t k=1; k<=samples.size()/2; ++k)
    {
        double re=0, im=0;
        for (size_t t=0; t<samples.size(); ++t)
        {
            const double w=0.5-0.5*std::cos(2*pi*t/(samples.size()-1));
            const double angle=2*pi*k*t/samples.size();
            re+=w*samples[t]*std::cos(angle); im+=w*samples[t]*std::sin(angle);
        }
        const size_t band=std::min<size_t>(7, size_t(std::log2(double(k))*1.25));
        bands[band]+=re*re+im*im;
    }
    double total=0;
    for(size_t i=0;i<8;++i) { bands[i]=std::sqrt(bands[i]); total+=bands[i]; }
    if (!(total>1e-12)) return {};
    for(size_t i=0;i<8;++i) bands[i]/=total;
    double energy=0, peak=0, delta=0, mean=0;
    for(size_t i=0;i<samples.size();++i)
    {
        const auto v=samples[i]; energy+=v*v; peak=std::max(peak,std::abs(v)); mean+=v;
        if(i) delta+=std::abs(v-samples[i-1]);
    }
    const auto rms=std::sqrt(energy/samples.size());
    bands[8]=std::min(1.0,rms);
    bands[9]=std::min(1.0,peak/std::max(1e-9,rms)/8.0);
    bands[10]=std::min(1.0,delta/samples.size());
    bands[11]=std::min(1.0,std::abs(mean/samples.size()));
    return bands;
}
inline double timbreDistance(const TimbreDescriptor& a,const TimbreDescriptor& b)
{
    double d=0; for(size_t i=0;i<a.size();++i) d+=std::abs(a[i]-b[i]); return d/6.0;
}

inline std::vector<int> salientParameters (const Genome& g, const research::ScoutSignals& a,
                                           const research::ScoutSignals& b)
{
    const auto distance = [](const Fingerprint& x, const Fingerprint& y)
    {
        if (! x.valid || ! y.valid) return 0.0;
        return std::abs (x.movement - y.movement) + std::abs (x.contrast - y.contrast) / 24;
    };
    std::vector<std::pair<double, int>> ranked;
    auto low = g, high = g;
    for (size_t i = 0; i < g.parameters.size(); ++i)
    {
        low.parameters[i].value = g.parameters[i].minimum;
        high.parameters[i].value = g.parameters[i].maximum;
        const double change = std::min (distance (probe (low, a), probe (high, a)),
                                        distance (probe (low, b), probe (high, b)));
        bool safe = true;
        for (double fraction : {0.0,0.25,0.5,0.75,1.0})
        {
            auto trial=g;
            trial.parameters[i].value=g.parameters[i].minimum+fraction*(g.parameters[i].maximum-g.parameters[i].minimum);
            safe = safe && probe(trial,a).valid && probe(trial,b).valid;
        }
        if (safe && change >= 0.06) ranked.emplace_back (change, int (i));
        low.parameters[i] = high.parameters[i] = g.parameters[i];
    }
    std::sort (ranked.rbegin(), ranked.rend());
    std::vector<int> result;
    if (! ranked.empty()) result.push_back (ranked[0].second);
    for (size_t i = 1; i < ranked.size(); ++i)
    {
        const auto second = size_t (ranked[i].second);
        bool safe = true;
        for (const auto selected : result)
          for (const double x : { g.parameters[size_t(selected)].minimum, g.parameters[size_t(selected)].maximum })
            for (const double y : { g.parameters[second].minimum, g.parameters[second].maximum })
            {
                low = g;
                low.parameters[size_t(selected)].value = x;
                low.parameters[second].value = y;
                safe &= probe (low, a).valid && probe (low, b).valid;
            }
        low = g;
        if (safe)
        {
            // Joint corner checks, bounded by the eight-control publication budget.
            auto indices = result; indices.push_back(int(second));
            for (size_t mask=0; safe && mask < (size_t(1)<<indices.size()); ++mask)
            {
                low=g;
                for(size_t j=0;j<indices.size();++j)
                {
                    auto& p=low.parameters[size_t(indices[j])];
                    p.value=(mask & (size_t(1)<<j)) ? p.maximum : p.minimum;
                }
                safe=probe(low,a).valid && probe(low,b).valid;
            }
        }
        if (safe) { result.push_back (int (second)); if (result.size() >= 8) break; }
    }
    return result;
}

inline Genome seedGraph (const Program& old, bool instrument, size_t sources = 2, bool mixSources = false, std::mt19937* random = nullptr)
{
    auto lowered = migrate (old).graph;
    if (! instrument) return lowered;
    Genome host;
    host.inputs.assign (std::clamp<size_t>(sources,2,8), Domain::signal);
    if (random) for (size_t i = 1; i < host.inputs.size(); ++i)
        if ((*random)() % 2) host.inputs[i] = Domain::phase;
    const std::array<size_t, 1> first { 0 };
    if (const auto outputs = insert (host, lowered, first))
    {
        host.outputs = *outputs;
        for (size_t i = 1; mixSources && i < host.inputs.size(); ++i)
        {
            const auto p = append(host, {Kind::parameter, Op::sum, Domain::signal, host.parameters.size()});
            host.parameters.push_back({0.15, -0.5, 0.5});
            size_t wave = i;
            if (host.inputs[i] == Domain::phase)
            {
                const auto harmonic = append(host,{Kind::parameter,Op::sum,Domain::signal,host.parameters.size()});
                host.parameters.push_back({double(1+(*random)()%4), 0.5, 8.0});
                const auto phase = append(host,{Kind::operation,Op::product,Domain::phase,i,harmonic});
                wave = append(host,{Kind::operation,Op::phaseSine,Domain::signal,phase});
                if ((*random)()%3 == 0)
                    wave = append(host,{Kind::operation,Op::magnitude,Domain::signal,wave});
            }
            if (random && (*random)()%2)
            {
                const auto drive = append(host,{Kind::parameter,Op::sum,Domain::signal,host.parameters.size()});
                host.parameters.push_back({1.0,0.25,4.0});
                wave = append(host,{Kind::operation,Op::product,Domain::signal,wave,drive});
                wave = append(host,{Kind::operation,(*random)()%2 ? Op::fold : Op::saturate,Domain::signal,wave});
            }
            const auto weighted = append(host,{Kind::operation,Op::product,Domain::signal,wave,p});
            host.outputs[0] = append(host,{Kind::operation,Op::sum,Domain::signal,host.outputs[0],weighted});
        }
        return host;
    }
    return lowered;
}

struct Generation { std::vector<Individual> population, shortlist; int cells = 0, measured = 0, gpuMeasured = 0; };

inline std::optional<Genome> distill (const Genome& original, const research::ScoutSignals& train,
    const research::ScoutSignals& validate, const std::function<bool()>& stop)
{
    const auto render = [&](const research::ScoutSignals& signal)
    {
        std::vector<double> input, target;
        Voice voice (original);
        std::array<Tangent, 1> out;
        for (size_t i = 0; i < signal.size(); ++i)
        {
            std::vector<double> frame;
            for (size_t p = 0; p < original.inputs.size(); ++p) frame.push_back (signal[(i + 19 * p) % signal.size()]);
            if (! voice.step (original, frame, out)) return std::pair<std::vector<double>, std::vector<double>> {};
            input.insert (input.end(), frame.begin(), frame.end());
            target.push_back (out[0].value);
        }
        return std::pair { std::move (input), std::move (target) };
    };
    if (original.outputs.size() != 1) return {};
    const auto training = render (train);
    if (training.first.empty()) return {};
    const auto held = render (validate);
    if (held.first.empty()) return {};
    std::optional<Genome> best;
    double fitness = 1e9;
    for (size_t trial = 0; trial < original.instructions.size() * 2 && ! stop(); ++trial)
    {
        auto candidate = original;
        const auto nodeIndex = trial / 2;
        const auto reg = original.inputs.size() + nodeIndex;
        const auto& n = original.instructions[nodeIndex];
        if (n.kind != Kind::operation || (trial % 2 && !binary(n.op))) continue;
        const auto replacement = trial % 2 ? n.b : n.a;
        if (original.domain(replacement) != n.domain) continue;
        for (auto& op : candidate.instructions)
        {
            if ((op.kind == Kind::operation || op.kind == Kind::clamp || op.kind == Kind::history) && op.a == reg) op.a = replacement;
            if (op.kind == Kind::operation && binary (op.op) && op.b == reg) op.b = replacement;
        }
        if (candidate.outputs[0] == reg) candidate.outputs[0] = replacement;
        if (! candidate.valid()) continue;
        prune (candidate);
        if (candidate.instructions.empty() || candidate.instructions.size() >= original.instructions.size()) continue;
        for (int iteration=0; iteration<6 && !stop(); ++iteration)
            if (!refine(candidate, training.first, training.second, 64, stop)) break;
        const auto error = differentiate (candidate, training.first, training.second, 64, stop);
        if (! error || error->mse > 0.0004) continue;
        const auto validationError = differentiate (candidate, held.first, held.second, 64, stop);
        if (! validationError || validationError->mse > 0.0001) continue;
        const double score = validationError->mse + candidate.instructions.size() * 0.00002;
        if (score < fitness) { fitness = score; best = std::move (candidate); }
    }
    if (! best || stop()) return {};
    // Keep the already validated parameters; another training step could invalidate them.
    const auto error = differentiate (*best, held.first, held.second, 64, stop);
    return error && error->mse <= 0.0001 ? best : std::nullopt;
}

inline bool verifyGenerated (const Genome& g, const bench::Factory& factory, float rate, bool instrument,
                             const std::function<bool()>& stop)
{
    auto node = factory();
    if (! node || g.outputs.size() != 1 || (! instrument && g.inputs.size() != 1)) return false;
    bench::detail::Rig rig (std::move (node), rate);
    rig.noteOn (69);
    rig.vi.velocity = 0.73f;
    Voice voice (g);
    std::vector<double> input (g.inputs.size()), phase (g.inputs.size()), params;
    for (const auto& p : g.parameters) params.push_back (float (p.value));
    double envelope = 0;
    const auto test = [](int64_t t) { return float (0.65 * std::sin (0.17 * double (t))); };
    for (int block = 0; block < 64; ++block)
    {
        if (stop()) return false;
        rig.vi.gate = block < 32;
        rig.render (64, instrument ? std::function<float (int64_t)> {} : std::function<float (int64_t)> (test));
        for (int i = 0; i < 64; ++i)
        {
            if (instrument)
            {
                for (size_t s = 0; s < input.size(); ++s)
                {
                    phase[s] += std::min (0.45, (1.0 + double (s) * 0.5) * 440.0 / rate);
                    phase[s] -= std::floor (phase[s]);
                    input[s] = g.inputs[s] == Domain::phase ? phase[s] : std::sin (6.283185307179586 * phase[s]);
                }
                envelope += std::min (1.0, 150.0 / rate) * ((rig.vi.gate ? rig.vi.velocity : 0.0f) - envelope);
            }
            else input[0] = test (block * 64 + i);
            std::array<Tangent, 1> out;
            if (! voice.step (g, input, out, size_t (-1), params)) return false;
            const double expected = out[0].value * (instrument ? 0.32 * envelope : 1);
            if (! std::isfinite (rig.L[i]) || ! std::isfinite (rig.R[i]) || std::abs (expected) > 2
                || std::abs (rig.L[i] - expected) > 0.0005 || std::abs (rig.R[i] - expected) > 0.0005) return false;
        }
    }
    return true;
}

template <class Stop, class Guide>
Generation evolve (std::span<const Individual> previous, int count, unsigned seed, int index, float rate,
                   research::Objective objective, bool instrument, Stop stop, Guide guide,
                   const std::function<std::vector<std::optional<Fingerprint>>(std::span<const Individual>, const research::ScoutSignals&)>& accelerator = {},
                   const std::function<bool(const Genome&)>& untested = {}, double complexityPenalty = 0.015,
                   const std::function<Genome(std::mt19937&)>& seedOverride = {},
                   const std::function<Fingerprint(const Genome&, const research::ScoutSignals&)>& scoreOverride = {},
                   const std::function<Individual(std::mt19937&, int)>& individualSeed = {})
{
    Generation result;
    std::mt19937 rng (research::roundSeed (seed, index, false));
    const auto fresh = [&](int id)
    {
        if (individualSeed) return individualSeed (rng,id);
        return Individual { seedOverride ? seedOverride (rng) : seedGraph (generate (rng), instrument, 2 + rng()%7, true, &rng), id };
    };
    std::vector<Individual> initial;
    if (previous.empty() || std::any_of (previous.begin(), previous.end(), [](const auto& member) { return ! member.graph.valid(); }))
    {
        for (int i = 0; int (initial.size()) < count && i < count && ! stop(); ++i)
        {
            auto candidate = fresh (i + 1);
            if (candidate.graph.valid()) initial.push_back (std::move (candidate));
        }
        if (int (initial.size()) != count) return {};
        previous = initial;
    }
    const auto signal = research::scoutSignals (rate, seed ^ 0x87938b31u, objective);
    const auto accelerated = accelerator && (!scoreOverride || individualSeed)
        ? accelerator(previous, signal) : std::vector<std::optional<Fingerprint>>{};
    const auto measureCandidate = [&](const Genome& g) { return scoreOverride ? scoreOverride (g, signal) : probe (g, signal); };
    struct Cell { int row = -1; double score = -1e9; };
    std::array<Cell, 32> map {};
    for (size_t i = 0; i < previous.size() && ! stop(); ++i)
    {
        const auto& g = previous[i].graph;
        const bool onGpu = i < accelerated.size() && accelerated[i].has_value();
        const auto m = onGpu ? *accelerated[i] : measureCandidate (g);
        result.gpuMeasured += onGpu;
        ++result.measured;
        if (! m.valid || m.contrast < 0.1) continue;
        const int time = std::clamp (int (m.movement * 8), 0, 3);
        const int contrast = std::clamp (int (m.contrast / 3), 0, 3);
        const bool recursive = std::any_of (g.instructions.begin(), g.instructions.end(), [](const auto& n)
        { return n.kind == Kind::history || (n.kind == Kind::operation && stateful (n.op)); });
        const int cell = time * 4 + contrast + (recursive ? 16 : 0);
        const double score = m.contrast - complexityPenalty * g.instructions.size() + 0.2 * guide (g, m);
        if (score > map[cell].score) map[cell] = { int (i), score };
    }
    if (stop()) return {};
    std::vector<Cell> elites;
    for (const auto& cell : map) if (cell.row >= 0) elites.push_back (cell);
    result.cells = int (elites.size());
    std::stable_sort (elites.begin(), elites.end(), [](const auto& a, const auto& b) { return a.score > b.score; });
    // Greedy diversity selection among valid elites, anchored by the highest fitness.
    std::vector<std::optional<TimbreDescriptor>> descriptors;
    for (const auto& elite : elites)
    {
        if (stop()) return {};
        descriptors.push_back(timbreDescriptor(previous[size_t(elite.row)].graph,signal));
    }
    for (size_t i=1; i<elites.size(); ++i)
    {
        size_t best=i; double bestValue=-1e30;
        for(size_t j=i;j<elites.size();++j)
        {
            double novelty=0;
            if(descriptors[j])
            {
                novelty=1;
                for(size_t k=0;k<i;++k) if(descriptors[k]) novelty=std::min(novelty,timbreDistance(*descriptors[j],*descriptors[k]));
            }
            const double value=elites[j].score+6.0*novelty;
            if(value>bestValue) { bestValue=value; best=j; }
        }
        std::swap(elites[i],elites[best]); std::swap(descriptors[i],descriptors[best]);
    }
    for (size_t i = 0; i < elites.size() && i < size_t (count / 4); ++i)
    {
        const auto& champion = previous[size_t (elites[i].row)];
        result.population.push_back (champion);
    }
    // Keep an elite for breeding even after it has exhausted its Bench slot.
    // Do not let it block newer members of the same behavior cell.
    for (const auto& elite : elites)
    {
        const auto& member = previous[size_t (elite.row)];
        if (! untested || untested (member.graph)) result.shortlist.push_back (member);
        if (result.shortlist.size() == 4) break;
    }
    if (untested && result.shortlist.size() < 4)
        for (const auto& member : previous)
        {
            if (stop()) return {};
            if (! untested (member.graph) || std::any_of (result.shortlist.begin(), result.shortlist.end(),
                [&](const auto& prior) { return prior.id == member.id; })) continue;
            const auto response = measureCandidate (member.graph);
            if (response.valid && response.contrast >= 0.1) result.shortlist.push_back (member);
            if (result.shortlist.size() == 4) break;
        }
    while (int (result.population.size()) < count && ! stop())
    {
        const int id = (index + 1) * count + int (result.population.size()) + 1;
        if (elites.empty() || rng() % 5 == 0) { auto candidate = fresh (id); if (! candidate.graph.valid()) return {}; result.population.push_back (std::move (candidate)); continue; }
        const auto& a = previous[size_t (elites[rng() % elites.size()].row)];
        const auto& b = previous[size_t (elites[rng() % elites.size()].row)];
        Individual child { a.graph, id, a.id, 0, a.dependencies };
        if (a.id != b.id && rng() % 3 == 0 && crossover (child.graph, b.graph))
        {
            child.parentB = b.id;
            child.dependencies.insert(b.dependencies.begin(),b.dependencies.end());
        }
        mutate (child.graph, rng);
        if (elites.size() < 5) mutate (child.graph, rng);
        if (! child.graph.valid()) child = fresh (id);
        if (! child.graph.valid()) return {};
        result.population.push_back (std::move (child));
    }
    return stop() ? Generation {} : result;
}
}
