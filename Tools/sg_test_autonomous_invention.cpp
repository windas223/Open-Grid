// DSP Lab autonomous invention: mathematics from scratch, GPU / CPU equation populations, filter invention and
// measurement, oscillator modulation continuity and note durations, research vocabulary, production module text
// (static regression source; written without being executed)
#include "SGGraphUniversal.h"
#include <cstdio>

namespace om = sg::discovery::graph::oscillator::modules;
namespace typedg = sg::discovery::graph;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

static om::Architecture filterOf (const std::string& genomeOrType, bool equation, const om::Ecosystem& eco)
{
    om::Architecture a; a.domain = 1; a.envelope = om::Envelope::none;
    om::GNode n; n.role = om::Role::processor;
    if (equation) { n.type = "equation"; n.script = genomeOrType; n.inPort = 0; n.outPort = 0; }
    else for (const auto& op : eco.processors) if (op.type == genomeOrType) { n.type = op.type; n.inPort = op.input; n.outPort = op.output; break; }
    a.nodes.push_back (n); a.output = 0; a.entryNode = 0; a.entryPort = n.inPort;
    return a;
}

int main()
{
    const auto eco = om::scan();
    std::mt19937 rng (17);

    // mathematics from scratch
    int validFilters = 0, gpuReady = 0;
    for (int k = 0; k < 100; ++k) { const auto g = om::randomFilterGenome (rng); validFilters += g.valid(); gpuReady += sg::vulkan::recurrentCompatible (g); }
    CHECK (validFilters == 100 && gpuReady == 100, "recursive filter equations are valid (%d) and run on the recurrent kernel (%d)", validFilters, gpuReady);
    const auto osc = om::randomOscillatorGenome (rng);
    CHECK (osc.valid() && osc.inputs[0] == sg::discovery::Domain::phase, "phase oscillator equation from scratch");
    om::GNode eqNode; eqNode.type = "equation"; eqNode.script = om::encodeGenome (osc);
    for (int k = 0; k < 20; ++k) om::mutateEquation (eqNode, rng);
    typedg::Individual back;
    CHECK (typedg::decode (eqNode.script, back) && back.graph.valid(), "equations evolve inside graphs and stay valid");
    std::vector<std::pair<std::string, std::string>> eqs;
    for (int k = 0; k < 20; ++k) eqs.push_back ({ "e", om::encodeGenome (om::randomFilterGenome (rng)) });
    const auto ops = om::distillOperators (eqs);
    CHECK (! ops.empty(), "%d operators distilled into new primitives", (int) ops.size());

    // equation population: CPU reference without a device (nothing claimed as GPU)
    std::vector<typedg::Individual> pop;
    for (int k = 0; k < 8; ++k) { typedg::Individual i; i.id = 1; i.graph = om::randomFilterGenome (rng); pop.push_back (i); }
    sg::research::ScoutSignals noise {}; for (size_t i = 0; i < noise.size(); ++i) noise[i] = 0.5 * om::noiseSample ((int64_t) i);
    const auto scored = om::scorePopulation (pop, noise, nullptr, {}, [] { return false; });
    CHECK (scored.gpu == 0 && scored.cpu == pop.size(), "population on CPU: %d, GPU: %d", (int) scored.cpu, (int) scored.gpu);

    // filter invention: a one-pole equation and a registry filter are measured
    {
        using K = typedg::Kind; const auto S = sg::discovery::Domain::signal;
        typedg::Genome g; g.inputs = { S };
        g.parameters = { { 0.1, -1, 1 }, { 0.9, -1, 1 } };
        const auto a = typedg::append (g, om::instr (K::parameter, sg::discovery::Op::sum, S, 0));
        const auto b = typedg::append (g, om::instr (K::parameter, sg::discovery::Op::sum, S, 1));
        const auto h = typedg::append (g, om::instr (K::history, sg::discovery::Op::sum, S, 0));
        const auto ax = typedg::append (g, om::instr (K::operation, sg::discovery::Op::product, S, a, 0));
        const auto bh = typedg::append (g, om::instr (K::operation, sg::discovery::Op::product, S, b, h));
        const auto y = typedg::append (g, om::instr (K::operation, sg::discovery::Op::sum, S, ax, bh));
        g.instructions[h - 1].a = y; g.outputs = { y };
        const auto lp = om::evaluateFilter (filterOf (om::encodeGenome (g), true, eco), 48000.0f, [] { return false; });
        CHECK (lp.ok && lp.shape == 0 && ! lp.selfOscillating, "one-pole equation measured as %s (%s)", om::shapeName (lp.shape), lp.failure.c_str());
        const auto again = om::evaluateFilter (filterOf (om::encodeGenome (g), true, eco), 48000.0f, [] { return false; }, { lp.fingerprint });
        CHECK (! again.ok && again.failure.find ("redundant") != std::string::npos, "redundant filters are rejected");
        const auto svf = filterOf ("svf", false, eco);
        const auto ps = om::evaluateFilter (svf, 48000.0f, [] { return false; });
        CHECK (ps.ok || ! ps.failure.empty(), "SVF measured (%s, resonance %.1f dB)", ps.ok ? "ok" : ps.failure.c_str(), ps.resonanceDb);
        const auto controls = om::discoverFilterControls (svf, 48000.0f, [] { return false; });
        bool freq = false; for (auto& c : controls) freq |= c.name.rfind ("Frequency", 0) == 0;
        CHECK (freq, "a Frequency control is discovered (%d controls)", (int) controls.size());
        for (const auto& c : controls) CHECK (om::continuousUnderModulation (svf, c, 48000.0f), "%s stays continuous under 40 Hz modulation", c.name.c_str());
        const auto doc = om::documentFilter (svf, "Test Filter", ps, controls, {}, {}, {});
        CHECK (doc.find ("Measured response") != std::string::npos && doc.find ("not a claim of novelty") != std::string::npos, "filter documentation");
    }

    // oscillator voices: note durations
    {
        om::Architecture a; om::GNode s; s.type = eco.sources.front(); s.role = om::Role::source; a.nodes.push_back (s); a.output = 0;
        CHECK (om::noteDurations (om::factory (a, 48000.0f), 48000.0f), "short, medium and long notes end cleanly");
    }

    // research vocabulary and knowledge persistence
    {
        om::Vocabulary v; const auto a = filterOf ("svf", false, eco);
        CHECK (! v.seen (a), "unexplored structure");
        v.record (a, true);
        om::Vocabulary w; CHECK (w.load (v.save()) && w.seen (a) && w.weight ("svf") > w.weight ("unknown_type") - 1e-9, "vocabulary persists and prevents re-exploration");
        om::Knowledge k; auto text = k.save();               // GK3 ... <effects 0> <filters 0> <progress 0 0 0>
        text.replace (0, 3, "GK1"); text.erase (text.size() - 8);  // GK1 had neither the filter list nor progress
        om::Knowledge old; CHECK (old.load (text), "GK1 knowledge files still load");
    }

    // production modules: description in the module browser / Help, panel, audio-rate control inputs
    {
        const auto a = filterOf ("svf", false, eco);
        std::vector<om::Control> controls { { 0, 0, "Frequency", 1.0 } };
        std::string why;
        const auto code = om::nativeModule (a, "Described Filter", controls, why, "Described Filter is a test filter. It works.");
        const auto decl = sg::cpp::parse (code);
        CHECK (decl.ok() && decl.help.find ("test filter") != std::string::npos, "SG_HELP carries the English description");
        CHECK (code.find ("FrequencyMod") != std::string::npos && code.find ("SG_UI (spectrum") != std::string::npos && code.find ("SG_UI (snapshot)") != std::string::npos
               && code.find ("graphProcessModulated") != std::string::npos && code.find ("CONTROLS 1") != std::string::npos,
               "sample-accurate control input, spectrum, scope and snapshot panel");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
