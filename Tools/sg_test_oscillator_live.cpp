// DSP Lab Oscillator: live module GRAPHS (adaptive graph evolution, Graph -> Script / C++ export, aliasing classifier,
// automatic anti-aliasing, capability reporting, persistence incl. v1 linear architectures)
#include "SGOscillatorModules.h"
#include "SGOscillatorDocs.h"
#include <cstdio>

namespace om = sg::discovery::graph::oscillator::modules;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

static bool hasNode (const sg::Patch& p, const std::string& type) { for (auto& n : p.nodes) if (n.type == type) return true; return false; }
static std::vector<float> play (const om::Architecture& a, float rate, int frames)
{
    auto n = om::factory (a, rate)();
    if (! n) return {};
    sg::bench::detail::Rig rig (std::move (n), rate);
    rig.noteOn (57.0f);
    rig.render (frames, {});
    return rig.L;
}
static const char* kEquation = "in pitch Pitch\nin audio FM\nout audio Out\nvar ph;\n@sample\nph = wrap(ph + (mtof(Pitch) + FM) / srate);\nOut = sin(twopi * ph + 0.7 * sin(twopi * ph * 2)) * 0.4;\n";

int main()
{
    const auto eco = om::scan();
    CHECK (! eco.sources.empty() && ! eco.processors.empty() && ! eco.modulators.empty(),
           "registry ecosystem: %d sources, %d processors, %d modulators, %d gates (no whitelist)", (int) eco.sources.size(), (int) eco.processors.size(), (int) eco.modulators.size(), (int) eco.gates.size());

    // a hand-made graph: source -> filter, through the real modules
    om::Architecture a;
    { om::GNode s; s.type = eco.sources.front(); s.role = om::Role::source; a.nodes.push_back (s); a.output = 0; }
    for (const auto& op : eco.processors)
        if (op.type.find ("svf") != std::string::npos || op.type.find ("filter") != std::string::npos)
        { om::GNode p; p.type = op.type; p.role = om::Role::processor; p.inPort = op.input; p.outPort = op.output; a.nodes.push_back (p); a.edges.push_back ({ 0, om::audioOut (a.nodes[0]), 1, op.input, 1.0f }); a.output = 1; break; }
    auto built = om::build (a, 48000.0f);
    CHECK (built.ok && hasNode (built.patch, a.nodes[0].type) && built.nodeIds.size() == a.nodes.size(), "graph lowers to a patch of the real modules");
    const auto y = play (a, 48000.0f, 24000);
    double e2 = 0; for (size_t i = 12000; i < y.size(); ++i) e2 += y[i] * y[i];
    CHECK (y.size() == 24000 && e2 > 1e-6, "PatchVoice plays the live graph (energy %.4f)", e2);

    // (1) no fixed operation limit: graphs grow past 4 processors and contain several sources / branches / feedback paths
    std::mt19937 rng (7);
    size_t largest = 0; int multiSource = 0, merges = 0, feedbacks = 0, modNets = 0, valid = 0;
    for (int k = 0; k < 400; ++k)
    {
        auto g = om::random (eco, rng, 24);
        for (int m = 0; m < 6; ++m) g = om::mutate (g, eco, rng, 24);
        if (! g.valid()) continue;
        ++valid;
        largest = std::max (largest, g.nodes.size());
        multiSource += g.count (om::Role::source) > 1;
        feedbacks += g.count (om::Role::feedback) > 1;
        modNets += g.count (om::Role::modulator) > 1;
        for (int i = 0; i < (int) g.nodes.size(); ++i) if (om::signalInputs (g, i).size() > 1) { ++merges; break; }
    }
    CHECK (valid > 300 && largest > 6, "adaptive graphs: %d valid, largest %d nodes (beyond the old 4-operation chain)", valid, (int) largest);
    CHECK (multiSource > 0 && merges > 0 && feedbacks > 0 && modNets > 0, "multiple sources (%d), merges (%d), several feedback paths (%d), modulation networks (%d)", multiSource, merges, feedbacks, modNets);

    // hierarchical: an earlier architecture embedded as a subsystem
    om::Ecosystem withSub = eco; withSub.subsystems.push_back ({ "Earlier Circuit", om::encode (a) });
    bool embedded = false;
    for (int k = 0; k < 200 && ! embedded; ++k) { auto g = om::mutate (a, withSub, rng, 32); embedded = ! g.subsystems.empty() && g.nodes.size() >= 2 * a.nodes.size(); }
    CHECK (embedded, "an earlier discovery becomes a hierarchical subsystem");

    // hybrid: an equation Script as a source among modules
    om::Architecture h = a; h.nodes[0].type = "script"; h.nodes[0].script = kEquation; h.nodes[0].origin = "test equation";
    CHECK (om::build (h, 48000.0f).ok && hasNode (om::build (h, 48000.0f).patch, "script"), "hybrid: equation Script + modules in one executable patch");

    // persistence: M2 round trip, v1 (M1) linear architectures still load
    om::Architecture f = a;
    om::addFeedback (f, rng); om::addModulation (f, eco, rng);
    const auto back = om::decode (om::encode (f));
    CHECK (back && om::shape (*back) == om::shape (f) && om::build (*back, 48000.0f).ok, "graph round-trips (M2) and rebuilds");
    const auto hb = om::decode (om::encode (h));
    CHECK (hb && hb->nodes[0].script == h.nodes[0].script, "the equation source travels with the graph");
    const std::string m1 = "M1 " + eco.sources.front() + " - 0 0.3 0 -1 -1 - - 0 - - - - - -";
    const auto old = om::decode (m1);
    CHECK (old && old->nodes.size() >= 1 && old->count (om::Role::feedback) == 1, "earlier linear (M1) architectures are converted to graphs");

    // (2) Graph -> Script: a graph made of modules with faithful Script forms compiles and reproduces the live render
    om::Architecture sc;
    { om::GNode s; s.type = "script"; s.role = om::Role::source; s.script = kEquation; s.origin = "eq"; sc.nodes.push_back (s); sc.output = 0; }
    for (const auto& op : eco.processors)
        if (op.type == "svf" || op.type == "onepole")
        { om::GNode p; p.type = op.type; p.role = om::Role::processor; p.inPort = op.input; p.outPort = op.output; sc.nodes.push_back (p); sc.edges.push_back ({ 0, 0, 1, op.input, 1.0f }); sc.output = 1; break; }
    auto sb = om::build (sc, 48000.0f);
    const auto ex = om::compileScript (sc, sb.patch, sb.nodeIds, {}, "Export Test", 1);
    CHECK (ex.ok, "graph compiles into one Script module (%s)", ex.ok ? "ok" : ex.why.c_str());
    double err = -1;
    if (ex.ok) CHECK (om::exportMatches (om::factory (sc, 48000.0f), ex.script, 48000.0f, &err), "composed Script matches the live graph (max error %.2e)", err);
    std::string why;
    const auto cpp = ex.ok ? om::toCpp (ex.script, "Export Test", why) : std::string();
    CHECK (! cpp.empty() && cpp.find ("sgGraphSample") != std::string::npos && cpp.find ("SG_OUTPUT") != std::string::npos, "C++ Code module generated from the verified Script (%s)", cpp.empty() ? why.c_str() : "ok");

    // feedback is compiled as a block delay, not dropped
    om::Architecture fs = sc;
    { om::GNode fb; fb.type = "feedback"; fb.role = om::Role::feedback; fb.params = { { 1, 0.3f } }; fs.nodes.push_back (fb); }
    fs.edges.push_back ({ fs.output, 0, 2, 0, 1.0f }); fs.edges.push_back ({ 2, 0, 0, 1, 1.0f });     // -> the equation's FM input
    auto fsb = om::build (fs, 48000.0f);
    const auto fex = om::compileScript (fs, fsb.patch, fsb.nodeIds, {}, "Feedback Export", fsb.patch.settings.blockSize);
    CHECK (fex.ok && fex.script.find ("buf n2_d") != std::string::npos, "Feedback modules compile to explicit block delays");

    // an unsupported module is reported, never approximated
    om::Architecture un; bool found = false;
    for (const auto& id : eco.sources)
    {
        auto n = sg::Registry::get().create (id);
        if (n && sg::ScriptNode::templateFor (*n).find ("TODO:") != std::string::npos) { om::GNode s; s.type = id; s.role = om::Role::source; un.nodes.push_back (s); un.output = 0; found = true; break; }
    }
    if (found)
    {
        auto ub = om::build (un, 48000.0f);
        const auto uex = om::compileScript (un, ub.patch, ub.nodeIds, {}, "Unsupported", 1);
        CHECK (! uex.ok && uex.why.find ("faithful") != std::string::npos && uex.script.empty(), "a module without a faithful Script form is reported: %s", uex.why.c_str());
    }

    // (4) aliasing vs divergence; automatic anti-aliasing never makes a clean graph worse
    auto alias = om::aliasing (om::factory (a, 48000.0f), 48000.0f, [] { return false; });
    CHECK (alias.ok && alias.aliasing >= 0 && alias.divergence >= 0, "aliasing %.2e and divergence %.2e are measured separately", alias.aliasing, alias.divergence);
    std::string strategy; auto aa = a;
    const bool passed = om::antiAlias (aa, 48000.0f, std::max (0.002, alias.aliasing), [] { return false; }, alias, strategy);
    CHECK (passed && ! strategy.empty(), "anti-aliasing strategy: %s", strategy.c_str());

    // (3) truthful capability report
    const auto cap = om::capability (h);
    CHECK (cap.cpuNodes + cap.gpuEligible == (int) h.nodes.size() && cap.summary.find ("CPU") != std::string::npos, "backend report: %s", cap.summary.c_str());

    // controls + documentation (graph, backends, generated code)
    const auto controls = om::discoverControls (f, 48000.0f, [] { return false; });
    bool named = true; for (const auto& c : controls) named &= ! c.name.empty() && c.node >= 0 && c.node < (int) f.nodes.size();
    CHECK (named, "discovered controls point at graph nodes (%d found)", (int) controls.size());
    sg::discovery::graph::oscillator::Measurement m; m.spectralChange = 0.1;
    const auto doc = om::document (f, "Test Feedback Network", m, m, 48000, 96000, alias, strategy, 0.01, controls, 1000, ex, why);
    CHECK (doc.find ("Execution backends") != std::string::npos && doc.find ("Generated code") != std::string::npos && doc.find ("Anti-aliasing strategy") != std::string::npos
           && doc.find ("wavetable") == std::string::npos, "documentation: graph, backends, generated code, anti-aliasing, no wavetable claim");
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
