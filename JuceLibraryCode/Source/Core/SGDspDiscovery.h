#pragma once

#include "SGNodesV5.h"
#include "SGBench.h"
#include <array>
#include <map>
#include <random>
#include <set>
#include <locale>
#include <sstream>
#include <span>

namespace sg::discovery
{
// Scalar FP64 grammar. Register 0 is audio input; 1 is a bounded previous
// output; registers 2 and 3 are constants. All other references point backward.
enum class Op { sum, difference, product, saturate, sine, magnitude, divide, logarithm, exponential,
                fold, phaseWrap, phaseSine, delay, differenceTime, leaky, count };
enum class Domain { signal, phase };
inline constexpr int legacyOps = int (Op::divide), statelessOps = int (Op::delay);
inline bool stateful (Op op) { return op >= Op::delay && op < Op::count; }
struct Gene { Op op; int a, b; double weightA = 1, weightB = 1; };
struct Program
{
    static constexpr int size = 10;
    std::array<Gene, size> graph;
    int output = 0;
    double scale = 1;
    double drive = 1, feedback = 0.25;
    bool exposeDrive = false, exposeFeedback = false;
    std::array<bool, 2 * size> exposedEdges {};
};
inline std::string edgeName (int edge) { return "Edge" + std::to_string (edge + 1); }
inline double& edgeWeight (Program& p, int edge)
{
    return edge % 2 == 0 ? p.graph[edge / 2].weightA : p.graph[edge / 2].weightB;
}
inline double edgeWeight (const Program& p, int edge)
{
    return edge % 2 == 0 ? p.graph[edge / 2].weightA : p.graph[edge / 2].weightB;
}

inline bool binary (Op op) { return op <= Op::product || op == Op::divide || op == Op::leaky; }

inline Program generate (std::mt19937& rng)
{
    Program p;
    for (int i = 0; i < Program::size; ++i)
        p.graph[i] = { static_cast<Op> (rng() % legacyOps),
                       int (rng() % (i + 4)), int (rng() % (i + 4)) };
    p.output = 4 + int (rng() % Program::size);
    return p;
}

inline void mutate (Program& p, std::mt19937& rng)
{
    const int i = int (rng() % (Program::size + 1));
    if (i == Program::size) { p.output = int (rng() % (Program::size + 4)); return; }
    auto& g = p.graph[i];
    switch (rng() % 3)
    {
        case 0: g.op = static_cast<Op> (rng() % legacyOps); break;
        case 1: g.a = int (rng() % (i + 4)); break;
        case 2: g.b = int (rng() % (i + 4)); break;
    }
}

// Repair after crossover or mutation. Phase has one explicit consumer and
// cannot feed signal arithmetic or become an audio output by accident.
inline void repair (Program& p)
{
    std::array<Domain, Program::size + 4> domains {};
    for (int i = 0; i < Program::size; ++i)
    {
        auto& g = p.graph[i];
        if (g.op == Op::phaseSine && domains[g.a] != Domain::phase)
        {
            const auto prior = std::find (domains.begin(), domains.begin() + i + 4, Domain::phase);
            if (prior == domains.begin() + i + 4) g.op = Op::sine;
            else g.a = int (prior - domains.begin());
        }
        if (g.op != Op::phaseSine && domains[g.a] == Domain::phase) g.a = 0;
        if (binary (g.op) && domains[g.b] == Domain::phase) g.b = 2;
        if (g.op == Op::phaseWrap) domains[i + 4] = Domain::phase;
    }
    if (domains[p.output] == Domain::phase) p.output = p.graph[p.output - 4].a;
}

inline double apply (Op op, double a, double b, double old = 0)
{
    switch (op)
    {
        case Op::sum: return a + b;
        case Op::difference: return a - b;
        case Op::product: return a * b;
        case Op::saturate: return std::tanh (a);
        case Op::sine: return std::sin (a);
        case Op::magnitude: return std::abs (a);
        case Op::divide: return a * b / (0.25 + b * b);
        case Op::logarithm: return std::log (1 + std::abs (a));
        case Op::exponential: return std::exp (std::clamp (a, -4.0, 4.0)) - 1;
        case Op::fold: { const auto x = (a + 1) * 0.25; return 1 - 4 * std::abs (x - std::floor (x) - 0.5); }
        case Op::phaseWrap: return a - std::floor (a);
        case Op::phaseSine: return std::sin (6.283185307179586 * a);
        case Op::delay: return old;
        case Op::differenceTime: return a - old;
        case Op::leaky: return old + (0.02 + 0.90 * std::clamp (std::abs (b), 0.0, 1.0)) * (a - old);
        case Op::count: return 0;
    }
    return 0;
}

inline std::array<bool, Program::size + 4> active (const Program& p)
{
    std::array<bool, Program::size + 4> used {};
    used[p.output] = true;
    for (int i = Program::size - 1; i >= 0; --i)
        if (used[i + 4])
        {
            used[p.graph[i].a] = true;
            if (binary (p.graph[i].op)) used[p.graph[i].b] = true;
        }
    return used;
}

// Exact rewrites only. Independently evolving state is never merged.
inline void simplify (Program& p)
{
    std::array<int, Program::size + 4> canonical {};
    for (int i = 0; i < int (canonical.size()); ++i) canonical[i] = i;
    for (int i = 0; i < Program::size; ++i)
    {
        auto& g = p.graph[i];
        g.a = canonical[g.a];
        if (binary (g.op)) g.b = canonical[g.b];
        if (stateful (g.op)) continue;
        if (g.op == Op::magnitude && g.weightA == 1 && g.a >= 4 && p.graph[g.a - 4].op == Op::magnitude)
        {
            canonical[i + 4] = g.a;
            continue;
        }
        if (g.op != Op::phaseWrap && g.op != Op::phaseSine && (g.a == 2 || g.a == 3)
            && (! binary (g.op) || g.b == 2 || g.b == 3))
        {
            const double value = apply (g.op, (g.a == 2 ? 0.5 : -0.5) * g.weightA,
                                        (g.b == 2 ? 0.5 : -0.5) * g.weightB);
            if (value == 0.5 || value == -0.5)
            {
                canonical[i + 4] = value > 0 ? 2 : 3;
                continue;
            }
        }
        for (int j = 0; j < i; ++j)
        {
            const auto& prior = p.graph[j];
            if (g.op == prior.op && g.a == prior.a && g.weightA == prior.weightA
                && (! binary (g.op) || (g.b == prior.b && g.weightB == prior.weightB)))
            {
                canonical[i + 4] = canonical[j + 4];
                break;
            }
        }
    }
    p.output = canonical[p.output];
}

inline std::string expression (Op op, const std::string& a, const std::string& b, bool cpp, const std::string& old = {})
{
    switch (op)
    {
        case Op::sum: return "(" + a + "+" + b + ")";
        case Op::difference: return "(" + a + "-" + b + ")";
        case Op::product: return "(" + a + "*" + b + ")";
        case Op::saturate: return (cpp ? "std::tanh(" : "tanh(") + a + ")";
        case Op::sine: return (cpp ? "std::sin(" : "sin(") + a + ")";
        case Op::magnitude: return (cpp ? "std::abs(" : "abs(") + a + ")";
        case Op::divide: return "(" + a + "*" + b + "/(0.25+" + b + "*" + b + "))";
        case Op::logarithm: return (cpp ? "std::log(1+std::abs(" : "log(1+abs(") + a + "))";
        case Op::exponential: return (cpp ? "(std::exp(std::clamp(" : "(exp(clamp(") + a + ",-4.0,4.0))-1)";
        case Op::fold:
        {
            const auto x = "((" + a + "+1)*0.25)";
            return (cpp ? "(1-4*std::abs(" : "(1-4*abs(") + x + "-" + (cpp ? "std::floor(" : "floor(") + x + ")-0.5))";
        }
        case Op::phaseWrap: return "(" + a + "-" + (cpp ? "std::floor(" : "floor(") + a + "))";
        case Op::phaseSine: return (cpp ? "std::sin(" : "sin(") + std::string ("6.283185307179586*") + a + ")";
        case Op::delay: return old;
        case Op::differenceTime: return "(" + a + "-" + old + ")";
        case Op::leaky: return "(" + old + (cpp ? "+(0.02+0.90*std::clamp(std::abs(" : "+(0.02+0.90*clamp(abs(")
            + b + "),0.0,1.0))*(" + a + "-" + old + "))";
        case Op::count: return "0";
    }
    return "0";
}

inline std::string number (double x)
{
    std::ostringstream s;
    s.imbue (std::locale::classic());
    s.precision (12);
    s << x;
    return s.str();
}

inline std::string source (const Program& p, bool cpp = false, bool instrument = false, bool raw = false)
{
    const auto used = active (p);
    const auto ref = [](int i) { return i == 0 ? std::string ("x") : i == 1 ? std::string ("memory")
                             : i == 2 ? std::string ("0.5") : i == 3 ? std::string ("(-0.5)") : "z" + std::to_string (i); };
    const auto state = [cpp] (int i) { return (cpp ? "v.state" : "state") + std::to_string (i); };
    std::string result = cpp ? "SG_NAME (\"Lab Discovery\")\n" : "@name \"Lab Discovery\"\n";
    if (raw) result += cpp ? "SG_DC_OFF\n" : "@dc off\n";
    if (! instrument) result += cpp ? "SG_INPUT (audio, In)\n" : "in audio In\n";
    result += cpp ? "SG_INPUT (mod, TrimMod)\n" : "in mod TrimMod\n";
    if (p.exposeDrive) result += cpp ? "SG_INPUT (mod, DriveMod)\n" : "in mod DriveMod\n";
    if (p.exposeFeedback) result += cpp ? "SG_INPUT (mod, FeedbackMod)\n" : "in mod FeedbackMod\n";
    for (int j = 0; j < 2 * Program::size; ++j)
        if (p.exposedEdges[j])
            result += cpp ? "SG_INPUT (mod, " + edgeName (j) + "Mod)\n" : "in mod " + edgeName (j) + "Mod\n";
    result += cpp ? "SG_OUTPUT (audio, Out)\nSG_PARAM (Trim, 0, 2, 1)\nstruct Voice { double memory = 0;\n"
                  : "out audio Out\nparam Trim 0 2 1\nui scope Out\nvar memory;\n";
    const auto parameter = [&] (const std::string& name, const char* low, const char* high, double value)
    {
        const auto definition = cpp
            ? "SG_PARAM (" + name + ", " + low + ", " + high + ", " + number (value) + ")\n"
            : "param " + name + " " + low + " " + high + " " + number (value) + "\n";
        const auto where = result.find (cpp ? "struct Voice" : "var memory");
        result.insert (where, definition);
    };
    if (p.exposeDrive) parameter ("Drive", "0.5", "1.5", p.drive);
    if (p.exposeFeedback) parameter ("Feedback", "0.0", "0.45", p.feedback);
    for (int j = 0; j < 2 * Program::size; ++j)
        if (p.exposedEdges[j]) parameter (edgeName (j), "-2.0", "2.0", edgeWeight (p, j));
    if (instrument)
        result += cpp ? "double phase = 0, env = 0;\n" : "var oscPhase;\nvar env;\n";
    for (int i = 0; i < Program::size; ++i)
        if (used[i + 4] && stateful (p.graph[i].op))
            result += cpp ? "double state" + std::to_string (i) + " = 0;\n" : "var " + state (i) + ";\n";
    result += cpp ? "};\nvoid process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)\n"
                    "{\nfor (int i = 0; i < n; ++i) {\nconst double memory = v.memory;\n"
                  : "@sample\n";
    if (instrument)
        result += cpp ? "v.phase += std::min(0.45, double(ctx.freq)/ctx.sampleRate);\nv.phase -= std::floor(v.phase);\n"
                        "const double excitation = std::sin(6.283185307179586*v.phase);\n"
                        "v.env += std::min(1.0,150.0/ctx.sampleRate)*(ctx.gate*ctx.velocity-v.env);\n"
                      : "oscPhase = oscPhase + min(0.45,freq/srate);\noscPhase = oscPhase-floor(oscPhase);\n"
                        "excitation = sin(6.283185307179586*oscPhase);\nenv = env+min(1,150/srate)*(gate*vel-env);\n";
    else result += cpp ? "(void)ctx;\nconst double excitation = in.In[i];\n" : "excitation = In;\n";
    const std::string drive = ! p.exposeDrive ? number (p.drive)
        : cpp ? "std::clamp(double(p.Drive)+in.DriveMod[i],0.5,1.5)" : "clamp(Drive+DriveMod,0.5,1.5)";
    const std::string feedback = ! p.exposeFeedback ? number (p.feedback)
        : cpp ? "std::clamp(double(p.Feedback)+in.FeedbackMod[i],0.0,0.45)" : "clamp(Feedback+FeedbackMod,0,0.45)";
    result += std::string (cpp ? "const double x = std::clamp(" : "x = clamp(")
        + "excitation*" + drive + ",-1.0,1.0);\n";
    for (int i = 0; i < Program::size; ++i)
        if (used[i + 4])
        {
            const auto& g = p.graph[i];
            const auto weighted = [&] (int reg, int index)
            {
                if (p.exposedEdges[index])
                {
                    const auto name = edgeName (index);
                    return "(" + ref (reg) + "*" + (cpp ? "std::clamp(double(p." : "clamp(")
                        + name + (cpp ? ")+in." + name + "Mod[i]" : "+" + name + "Mod") + ",-2.0,2.0))";
                }
                const double weight = edgeWeight (p, index);
                return weight == 1 ? ref (reg) : "(" + ref (reg) + "*(" + number (weight) + "))";
            };
            const auto a = weighted (g.a, i * 2);
            const auto b = weighted (g.b, i * 2 + 1);
            result += (cpp ? "        const double " : "") + ref (i + 4) + " = "
                    + expression (g.op, a, b, cpp, state (i)) + ";\n";
            if (stateful (g.op))
                result += state (i) + " = " + (cpp ? "std::clamp(" : "clamp(")
                    + (g.op == Op::leaky ? ref (i + 4) : a) + ",-4.0,4.0);\n";
        }
    const auto value = number (p.scale) + "*" + ref (p.output);
    return result + (cpp ? "        const double y = std::clamp(" + value + ", -1.0, 1.0);\n"
                            "v.memory = y * " + feedback + ";\nout.Out[i] = float(y * std::clamp(double(p.Trim)+in.TrimMod[i],0.0,2.0)"
                                + (instrument ? " * (0.32*v.env)" : "") + ");\n}\n}\n"
                          : "y = clamp(" + value + ", -1, 1);\nmemory = y * " + feedback + ";\nOut = y * clamp(Trim+TrimMod,0,2)"
                                + (instrument ? " * (0.32*env)" : "") + ";\n");
}

using State = std::array<double, Program::size>;

inline double sample (const Program& p, double x, double memory, State* state = nullptr)
{
    std::array<double, Program::size + 4> r { std::clamp (x * p.drive, -1.0, 1.0), memory, 0.5, -0.5 };
    for (int i = 0; i < Program::size; ++i)
    {
        const auto& g = p.graph[i];
        const double a = r[g.a] * g.weightA;
        r[i + 4] = apply (g.op, a, r[g.b] * g.weightB, state ? (*state)[i] : 0);
        if (state != nullptr && stateful (g.op))
            (*state)[i] = std::clamp (g.op == Op::leaky ? r[i + 4] : a, -4.0, 4.0);
    }
    return r[p.output];
}

enum class Objective { openEnded, softResponse };

struct Metrics { double residual, change, energy; int operations; bool recursive; };

inline Metrics measure (Program& p, Objective objective)
{
    // Least-squares coefficient solve on training pairs. Report error on a
    // separate grid. Stateful genomes use a fixed feedback attenuation and bounded state.
    const auto target = [] (double x) { return 0.82 * x - 0.23 * x * x * x; };
    double cross = 0, norm = 0;
    for (int i = 0; i <= 64; ++i)
    {
        const double x = i / 32.0 - 1.0;
        const double y = sample (p, x, 0.0);
        cross += y * target (x); norm += y * y;
    }
    if (objective == Objective::softResponse && norm > 1e-12)
        p.scale = std::clamp (cross / norm, -2.0, 2.0);
    double error = 0, delta = 0, energy = 0, memory = 0, last = 0;
    State state {};
    for (int i = 0; i < 128; ++i)
    {
        const double x = ((i * 53) % 128 + 0.5) / 64.0 - 1.0;
        const double y = std::clamp (p.scale * sample (p, x, memory, &state), -1.0, 1.0);
        const double e = y - target (x);
        error += e * e; energy += y * y; delta += std::abs (y - last);
        last = y; memory = y * p.feedback;
    }
    const auto used = active (p);
    bool recurrent = used[1];
    for (int i = 0; i < Program::size; ++i) recurrent |= used[i + 4] && stateful (p.graph[i].op);
    return { std::sqrt (error / 128), delta / 128, energy / 128,
             int (std::count (used.begin() + 4, used.end(), true)), recurrent };
}

struct Candidate
{
    Program program;
    Metrics metrics;
    bench::Report report;
    std::string script, cpp;
};

template <class Stop, class Result>
void run (unsigned seed, float sampleRate, Objective objective, Stop stop, Result result,
          const std::function<float (const Program&, const Metrics&)>& priority = {},
          const std::function<double (const Program&)>& behaviorScore = {},
          const std::function<std::vector<double> (std::span<const Program>)>& batchScore = {})
{
    struct Elite { Program p; Metrics metrics; double score; };
    std::map<std::array<int, 3>, Elite> archive;
    std::set<std::string> fingerprints;
    std::mt19937 rng (seed);
    for (int i = 0; i < 1024 && ! stop(); ++i)
    {
        Program p = generate (rng);
        if (! archive.empty() && rng() % 4 != 0)
        {
            auto parent = archive.begin();
            std::advance (parent, rng() % archive.size());
            p = parent->second.p;
            if (rng() % 4 == 0)
            {
                auto other = archive.begin();
                std::advance (other, rng() % archive.size());
                const auto splice = rng() % Program::size;
                std::copy (other->second.p.graph.begin() + splice, other->second.p.graph.end(), p.graph.begin() + splice);
            }
            mutate (p, rng);
            p.scale = 1.0;
        }
        simplify (p);
        const auto m = measure (p, objective);
        if (m.operations < 2 || m.energy < 0.002 || ! active (p)[0]) continue;
        if (! fingerprints.insert (source (p)).second) continue;
        const std::array key { std::min (m.operations / 2, 4), int (m.change * 5), int (m.recursive) };
        const double score = behaviorScore ? behaviorScore (p) + 0.004 * m.operations
            : objective == Objective::softResponse ? m.residual + 0.0005 * m.operations
            : std::abs (std::sqrt (m.energy) - 0.38) + 0.004 * m.operations;
        const auto found = archive.find (key);
        if (found == archive.end() || score < found->second.score)
            archive.insert_or_assign (key, Elite { p, m, score });
    }
    std::vector<Elite> shortlist;
    for (const auto& cell : archive) shortlist.push_back (cell.second);
    if (batchScore && ! shortlist.empty() && ! stop())
    {
        std::vector<Program> batch;
        batch.reserve (shortlist.size());
        for (const auto& elite : shortlist) batch.push_back (elite.p);
        const auto scores = batchScore (batch);
        if (scores.size() == shortlist.size())
            for (size_t i = 0; i < shortlist.size(); ++i)
                if (std::isfinite (scores[i]))
                    shortlist[i].score = scores[i] + 0.004 * shortlist[i].metrics.operations;
    }
    std::stable_sort (shortlist.begin(), shortlist.end(), [] (const auto& a, const auto& b) { return a.score < b.score; });
    if (priority && shortlist.size() > 2)
    {
        // Retain the best analytical match and prioritize complementary Bench slots.
        std::stable_sort (shortlist.begin() + 1, shortlist.end(), [&] (const auto& a, const auto& b)
        {
            return priority (a.p, a.metrics) > priority (b.p, b.metrics);
        });
    }
    // Reserve one slot for a stateful elite when such a cell was discovered.
    if (shortlist.size() > 5)
    {
        const auto stateful = std::find_if (shortlist.begin(), shortlist.end(), [](const auto& e) { return e.metrics.recursive; });
        if (stateful != shortlist.end() && stateful >= shortlist.begin() + 5) shortlist[4] = *stateful;
        shortlist.resize (5);
    }
    for (const auto& e : shortlist)
    {
        if (stop()) break;
        const auto scriptSource = source (e.p);
        auto make = [&]() -> std::unique_ptr<Node>
        {
            auto node = Registry::get().create ("script");
            auto* sn = dynamic_cast<ScriptNode*> (node.get());
            if (sn == nullptr || ! sn->applySource (scriptSource)->ok()) return {};
            return node;
        };
        auto compiled = script::compile (scriptSource);
        if (! compiled->ok() || ! script::checkRuntime (*compiled, sampleRate).issues.empty()) continue;
        auto report = bench::run (make, { sampleRate, true });
        if (! std::any_of (report.wave.begin(), report.wave.end(), [](float x) { return std::abs (x) > 1e-5f; }))
            report.add ("Discovery", "Audibility", "Silent on the Bench stimulus", bench::Fail);
        result (Candidate { e.p, e.metrics, std::move (report), scriptSource, source (e.p, true) });
    }
}
}
