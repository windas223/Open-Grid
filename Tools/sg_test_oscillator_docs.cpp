// DSP Lab Oscillator: generated name + English documentation come from the genome, code and measurements only
#include "SGOscillatorDocs.h"
#include <cstdio>

using namespace sg::discovery::graph;
using sg::discovery::Op;
using sg::discovery::Domain;
namespace osc = sg::discovery::graph::oscillator;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

int main()
{
    // phase -> sin(2 pi phase * 3) * (1 - fold) : stateless
    Genome g; g.inputs = { Domain::signal };
    const auto k = append (g, { Kind::constant, Op::sum, Domain::signal, 0, 0, 18.85 });
    const auto x = append (g, { Kind::operation, Op::product, Domain::signal, 0, k });
    const auto y = append (g, { Kind::operation, Op::sine, Domain::signal, x, 0 });
    const auto z = append (g, { Kind::operation, Op::fold, Domain::signal, y, 0 });
    g.outputs = { z };
    osc::Product p; p.title = "Harmonic Phase Lattice abcdef1234"; p.documentation = "A phase equation is distilled into partials.";
    p.script = "@name \"Harmonic Phase Lattice abcdef1234\"\nparam Trim 0 2 1\nparam Harmonics 0 1 0.8\nparam Morph 0 1 0\n";
    osc::DocInputs d; d.genome = &g; d.product = &p; d.live = false; d.fingerprint = "abcdef1234";
    d.a.dc = 1e-4; d.a.peak = 0.5; d.a.aliasFraction = 2e-6; d.a.pitchCents = 0.3; d.a.behavior.contrast = 14;
    d.lineage = { "Strategy: hybrid", "Module: lfo" };
    const auto name = osc::inventName (d);
    const auto text = osc::document (d, name);
    CHECK (name.find ("abcdef") != std::string::npos && name.find ("module hybrid") != std::string::npos, "unique, structure-based name: %s", name.c_str());
    for (const char* sec : { "Synthesis principle", "Mathematical architecture", "Signal flow", "Internal state and feedback", "Parameters",
                             "Modulation", "Suggested musical applications", "Known limitations", "Measured technical characteristics" })
        CHECK (text.find (sec) != std::string::npos, "section: %s", sec);
    CHECK (text.find ("No feedback") != std::string::npos, "stateless graph is described as having no feedback");
    CHECK (text.find ("Trim (0 to 2, default 1)") != std::string::npos && text.find ("Morph") != std::string::npos, "knobs from the generated code");
    CHECK (text.find ("wavefolding") != std::string::npos && text.find ("sine shaping") != std::string::npos, "operations named from the genome");
    CHECK (text.find ("lfo") != std::string::npos, "module lineage listed");
    bool comments = true; size_t at = 0;
    while ((at = text.find ('\n', at)) != std::string::npos) { comments &= text.compare (at + 1, 2, "//") == 0; ++at; }
    CHECK (comments, "every continuation line is a comment (safe inside Script / C++ source)");
    // a recurrent genome is described with its state
    Genome r = g; const auto h = append (r, { Kind::history }); r.instructions[h - r.inputs.size()].a = z;
    r.outputs = { append (r, { Kind::operation, Op::sum, Domain::signal, z, h }) };
    d.genome = &r; d.live = true; d.folding = 1e-6;
    const auto t2 = osc::document (d, osc::inventName (d));
    CHECK (t2.find ("1 history register") != std::string::npos && t2.find ("folding power") != std::string::npos, "feedback state and folding reported");
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
