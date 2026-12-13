// DSP Lab: neural architecture evolution, sample-accurate control modulation through generated modules, selective
// GPU verification path (CPU without a device), typed discovery metadata, range evaluation, preset validation,
// research progress (static regression source; written without being executed)
#include "SGGraphUniversal.h"
#include <cstdio>

namespace om = sg::discovery::graph::oscillator::modules;
namespace typedg = sg::discovery::graph;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

static om::Architecture filterOf (const om::Ecosystem& eco, const char* type)
{
    om::Architecture a; a.domain = 1; a.envelope = om::Envelope::none; a.kind = (int) om::DiscoveryKind::filter;
    for (const auto& op : eco.processors) if (op.type == type) { om::GNode n; n.type = op.type; n.role = om::Role::processor; n.inPort = op.input; n.outPort = op.output; a.nodes.push_back (n); break; }
    a.output = 0; a.entryNode = 0; a.entryPort = a.nodes.empty() ? 0 : a.nodes[0].inPort;
    return a;
}

int main()
{
    const auto eco = om::scan();
    std::mt19937 rng (23);

    // (1) neural architecture evolution: topology, activations, recurrence and trainable weights
    auto net = om::randomNeural (rng, false);
    CHECK (net.weights.size() == net.weightCount() && om::compileNeural (net).valid(), "neural network compiles to a typed equation (%d neurons)", (int) net.neurons.size());
    bool grew = false, changedActivation = false, toggledRecurrence = false;
    for (int k = 0; k < 200; ++k)
    {
        const auto m = om::mutateNeural (net, rng);
        CHECK (m.weights.size() == m.weightCount() && om::compileNeural (m).valid(), "mutation %d keeps a valid network", k);
        grew |= m.neurons.size() > net.neurons.size();
        for (size_t j = 0; j < std::min (m.neurons.size(), net.neurons.size()); ++j) { changedActivation |= m.neurons[j].activation != net.neurons[j].activation; toggledRecurrence |= m.neurons[j].recurrent != net.neurons[j].recurrent; }
        if (k > 20 && grew && changedActivation && toggledRecurrence) break;
    }
    CHECK (grew && changedActivation && toggledRecurrence, "topology growth, activation and recurrence mutations occur");
    const auto back = om::NeuralSpec::decode (net.encode());
    CHECK (back && back->encode() == net.encode() && om::originText (net.encode()).find ("neural network") == 0, "neural specs persist and are described");
    sg::research::ScoutSignals noise {}; for (size_t i = 0; i < noise.size(); ++i) noise[i] = 0.5 * om::noiseSample ((int64_t) i);
    const auto objective = [] (const typedg::Fingerprint& f) { return f.energy > 2.0 ? -1.0 : std::min (f.contrast, 2.0) + f.movement; };
    const auto score = [&] (const om::NeuralSpec& s)
    {
        typedg::Individual ind; ind.id = 1; ind.graph = om::compileNeural (s);
        const auto r = om::scorePopulation ({ ind }, noise, nullptr, {}, [] { return false; });
        return r.scores[0] && r.scores[0]->valid ? objective (*r.scores[0]) : -1e9;
    };
    size_t gpuRows = 0;
    const auto trained = om::optimizeWeights (net, noise, nullptr, {}, objective, rng, [] { return false; }, 6, 15, &gpuRows);
    CHECK (score (trained) >= score (net) - 1e-9 && gpuRows == 0, "weight optimization never makes the network worse (%.3f -> %.3f), no GPU claimed without a device", score (net), score (trained));
    om::GNode node; node.type = "equation"; node.origin = net.encode(); node.script = om::encodeGenome (om::compileNeural (net));
    om::mutateEquation (node, rng);
    CHECK (om::NeuralSpec::decode (node.origin).has_value(), "neural equations evolve their architecture inside graphs");

    // (2) sample-accurate control modulation through the host
    {
        auto a = filterOf (eco, "svf");
        std::vector<om::Control> controls { { 0, 0, "Frequency", 1.0 } };
        std::string why;
        const auto code = om::nativeModule (a, "Modulated", controls, why);
        const auto description = om::host::embedded (code);
        CHECK (description.find ("\nCONTROLS 1 0 0") != std::string::npos, "controls are declared in the embedded graph");
        CHECK (om::host::prepare (description, 48000.0, 1), "graph with control inputs prepares");
        void* g = om::host::create (description.c_str(), 48000.0);
        CHECK (g != nullptr, "acquired");
        if (g)
        {
            std::vector<float> l (512), r (512), ol (512), orr (512), mod (512), zero (512, 0.0f);
            for (size_t i = 0; i < 512; ++i) { l[i] = r[i] = 0.3f * om::noiseSample ((int64_t) i); mod[i] = i % 2 ? 0.8f : -0.8f; }   // changes every sample
            const float* in[2] { l.data(), r.data() }; float* out[2] { ol.data(), orr.data() };
            const float* m1[1] { zero.data() }; const float* m2[1] { mod.data() };
            om::host::processModulated (g, in, 2, out, 2, 512, -1, m1, 1);
            const auto a1 = ol;
            om::host::destroy (g);
            om::host::prepare (description, 48000.0, 1);
            void* g2 = om::host::create (description.c_str(), 48000.0);
            om::host::processModulated (g2, in, 2, out, 2, 512, -1, m2, 1);
            double d = 0; for (size_t i = 0; i < 512; ++i) d += std::abs (a1[i] - ol[i]);
            CHECK (d > 1e-3, "per-sample modulation reaches the module knob (difference %.3f)", d);
            om::host::destroy (g2);
        }
    }

    // (3) typed metadata and migration
    {
        auto a = filterOf (eco, "svf");
        const auto d = om::decode (om::encode (a));
        CHECK (d && d->kind == (int) om::DiscoveryKind::filter, "discovery kind persists (K token)");
        CHECK (om::migrateKind (1, -1, "Smooth Equation Band Filter abc123 ") == om::DiscoveryKind::filter
               && om::migrateKind (1, -1, "Moving Feedback Processor abc ") == om::DiscoveryKind::effect && om::migrateKind (0, -1, "") == om::DiscoveryKind::voice,
               "archives without typed metadata are migrated");
        CHECK (om::experimentForChoice (7) == om::Experiment::filter && om::experimentForChoice (1) == om::Experiment::dspAlgorithm
               && om::experimentForChoice (2) == om::Experiment::freeExploration && om::instrumentChoice (2) && om::instrumentChoice (6) && ! om::instrumentChoice (7),
               "selector ids map to typed experiments");
        CHECK (om::graphKindFor (om::Experiment::freeExploration, true) == om::DiscoveryKind::voice && om::graphKindFor (om::Experiment::dspAlgorithm, false) == om::DiscoveryKind::effect
               && om::graphKindFor (om::Experiment::filter, false) == om::DiscoveryKind::filter, "experiments dispatch to the right graph research");
    }

    // (3) ranges and presets
    {
        const auto svf = filterOf (eco, "svf");
        const auto controls = om::discoverFilterControls (svf, 48000.0f, [] { return false; });
        CHECK (om::filterRanges (svf, controls, 48000.0f, [] { return false; }).empty(), "SVF stays bounded over the control / level grid and modulation rates");
        const auto presets = om::presetsFor (svf, controls);
        int valid = 0; for (const auto& p : presets) valid += om::validPreset (svf, controls, p, 48000.0f);
        CHECK (presets.size() == 4 && valid >= 1, "%d of %d generated presets validated", valid, (int) presets.size());
        om::Architecture v; om::GNode s; s.type = eco.sources.front(); s.role = om::Role::source; v.nodes.push_back (s); v.output = 0;
        const auto vr = om::voiceRanges (v, {}, 48000.0f, true, [] { return false; });
        CHECK (vr.empty(), "voice over its pitch range and audio-rate FM (%s)", vr.c_str());
    }

    // (1) research progress persists (comparable budgets: acceptance per measured candidate)
    {
        om::Knowledge k;
        for (int g = 0; g < 20; ++g) k.recordProgress (2, 10, g < 10 ? 1 : 3);
        om::Knowledge r; CHECK (r.load (k.save()) && r.progress[2].size() == 20, "progress saved");
        CHECK (r.trend (2).find ("10.0 %") != std::string::npos && r.trend (2).find ("30.0 %") != std::string::npos, "%s", r.trend (2).c_str());
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
