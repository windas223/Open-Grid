// DSP Lab: universal graph compiler, hybrid analysis, whole-graph / region oversampling, aliasing confidence,
// ADHSR voice behavior, cumulative motifs (static regression source; not executed by the generator of this file)
#include "SGOscillatorModules.h"
#include <cstdio>

namespace om = sg::discovery::graph::oscillator::modules;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)
static const char* kEquation = "in pitch Pitch\nin audio FM\nout audio Out\nvar ph;\n@sample\nph = wrap(ph + (mtof(Pitch) + FM) / srate);\nOut = sin(twopi * ph) * 0.4;\n";

static std::vector<float> play (const om::Architecture& a, float rate, int frames, float note = 57.0f)
{
    auto n = om::factory (a, rate)();
    if (! n) return {};
    sg::bench::detail::Rig rig (std::move (n), rate);
    rig.noteOn (note);
    rig.render (frames, {});
    return rig.L;
}
static om::Architecture chain (const om::Ecosystem& eco, const char* processor)
{
    om::Architecture a;
    om::GNode s; s.type = "script"; s.role = om::Role::source; s.script = kEquation; s.origin = "test"; a.nodes.push_back (s); a.output = 0;
    for (const auto& op : eco.processors)
        if (op.type == processor)
        { om::GNode p; p.type = op.type; p.role = om::Role::processor; p.inPort = op.input; p.outPort = op.output; a.nodes.push_back (p); a.edges.push_back ({ 0, 0, 1, op.input, 1.0f }); a.output = 1; break; }
    return a;
}

int main()
{
    const auto eco = om::scan();

    // (3) band-limited resampling: unity passband, deep stopband, exact latency figure
    {
        sg::graphruntime::Oversampler os; os.prepare (8, 64);
        CHECK (os.factor() == 8 && std::abs (os.latency() - 46.0 * (1.0 - 1.0 / 8.0)) < 1e-9, "8x cascade latency %.3f samples", os.latency());
        std::vector<float> x (64), y (64);
        double inE = 0, outE = 0;
        for (int blk = 0; blk < 64; ++blk)
        {
            for (int i = 0; i < 64; ++i) x[(size_t) i] = (float) std::sin (2 * std::numbers::pi * 1000.0 * (blk * 64 + i) / 48000.0);
            const float* u = os.up (x.data(), 64);
            os.down (u, y.data(), 64);
            if (blk > 8) for (int i = 0; i < 64; ++i) { inE += x[(size_t) i] * x[(size_t) i]; outE += y[(size_t) i] * y[(size_t) i]; }
        }
        CHECK (std::abs (outE / inE - 1.0) < 0.01, "1 kHz passes the 8x round trip at unity gain (%.4f)", outE / inE);
    }

    // (3) whole-graph oversampling keeps the oscillator frequency
    {
        auto a = chain (eco, "svf");
        auto b = a; b.oversample = 4;
        const auto y1 = play (a, 48000.0f, 48000), y4 = play (b, 48000.0f, 48000);
        const auto zc = [] (const std::vector<float>& y) { int c = 0; for (size_t i = 24001; i < y.size(); ++i) c += (y[i - 1] < 0) != (y[i] < 0); return c; };
        CHECK (! y4.empty() && std::abs (zc (y1) - zc (y4)) <= 4, "4x whole-graph oversampling keeps the pitch (%d vs %d zero crossings)", zc (y1), zc (y4));
    }

    // (3) region oversampling through graph_region, valid-region rules, persistence of regions
    {
        auto a = chain (eco, "distortion");
        const auto regions = om::candidateRegions (a);
        CHECK (! regions.empty(), "candidate regions found (%d)", (int) regions.size());
        if (! regions.empty())
        {
            a.regions = { om::Region { regions.front(), 4 } };
            auto built = om::build (a, 48000.0f, 1);
            bool hasRegion = false; for (auto& n : built.patch.nodes) hasRegion |= n.type == "graph_region";
            CHECK (built.ok && hasRegion && built.nodeIds[(size_t) regions.front().front()] == -1, "graph_region module replaces the oversampled nodes");
            const auto y = play (a, 48000.0f, 24000);
            double e = 0; for (size_t i = 12000; i < y.size(); ++i) e += y[i] * y[i];
            CHECK (e > 1e-6, "region-oversampled graph plays (energy %.4f)", e);
            const auto back = om::decode (om::encode (a));
            CHECK (back && back->regions.size() == 1 && back->regions[0].factor == 4 && back->envelope == om::Envelope::adhsr, "M3 keeps regions and envelope");
        }
    }

    // (5) voice behavior: ADHSR by default; the simple envelope only as an option; M2 graphs keep their simple envelope
    {
        auto a = chain (eco, "svf");
        CHECK (a.envelope == om::Envelope::adhsr, "default envelope is the full ADHSR module");
        auto b = om::build (a, 48000.0f, 1);
        bool adsr = false; for (auto& n : b.patch.nodes) adsr |= n.type == "adsr";
        CHECK (b.ok && adsr, "the ADHSR module is in the voice");
        auto m2 = om::encode (a); m2.replace (0, 2, "M2");
        m2 = m2.substr (0, m2.rfind (" 0 1 -1 -1 0"));
        const auto old = om::decode (m2);
        CHECK (old && old->envelope == om::Envelope::simple, "M2 discoveries keep the envelope they were measured with");
        // ADHSR composition is faithful: the composed Script matches the live voice
        const auto ex = om::compileScript (a, b.patch, b.nodeIds, {}, "ADHSR export", 1);
        double err = -1;
        CHECK (ex.ok && ex.script.find ("stage") != std::string::npos, "ADHSR composes into the Script (%s)", ex.ok ? "ok" : ex.why.c_str());
        if (ex.ok) CHECK (om::exportMatches (om::factory (a, 48000.0f), ex.script, 48000.0f, &err), "composed Script with ADHSR matches the live voice (max error %.2e)", err);
        om::Ecosystem simple = eco; simple.envelope = om::Envelope::simple;
        std::mt19937 rng (3);
        CHECK (om::random (simple, rng).envelope == om::Envelope::simple, "simple envelope available as a research option");
    }

    // (1) native composition: exact graph through the host services, any module (no Script needed)
    {
        om::Architecture a;
        { om::GNode s; s.type = eco.sources.back(); s.role = om::Role::source; a.nodes.push_back (s); a.output = 0; }
        a.oversample = 2;
        std::string why;
        const auto code = om::nativeModule (a, "Native Test", {}, why);
        CHECK (! code.empty() && code.find ("graphCreate") != std::string::npos && code.find ("noteOnKeep") != std::string::npos, "native C++ composition generated (%s)", code.empty() ? why.c_str() : "ok");
        const auto* host = om::host::table();
        om::host::prepare ("OGARCH " + om::encode (a), 48000.0, 2);       // message thread: instances are prepared, never built in create()
        void* g = host->graphCreate (("OGARCH " + om::encode (a)).c_str(), 48000.0);
        CHECK (g != nullptr && host->graphLatency (g) > 0, "host builds the embedded graph (latency %d samples at 2x)", g ? host->graphLatency (g) : -1);
        if (g)
        {
            host->graphNote (g, 57.0f, 0.8f, 1);
            std::vector<float> fm (512, 0.0f), out (512, 0.0f), ref;
            const float* in[1] { fm.data() }; float* o[1] { out.data() };
            double e = 0;
            for (int k = 0; k < 40; ++k) { host->graphProcess (g, in, 1, o, 1, 512, 0); for (float v : out) e += v * v; }
            CHECK (e > 1e-6, "host-run composition sounds (energy %.4f)", e);
            // identical to the live voice
            auto live = om::factory (a, 48000.0f)();
            sg::bench::detail::Rig rig (std::move (live), 48000.0f); rig.noteOn (57.0f); rig.render (512, {});
            void* g2 = host->graphCreate (("OGARCH " + om::encode (a)).c_str(), 48000.0);
            host->graphNote (g2, 57.0f, rig.vi.velocity, 1);
            host->graphProcess (g2, in, 1, o, 1, 512, 0);
            double d = 0; for (size_t i = 0; i < 512 && i < rig.L.size(); ++i) d = std::max (d, (double) std::abs (rig.L[i] - out[i]));
            CHECK (d < 1e-5, "native composition equals the live graph (max difference %.2e)", d);
            host->graphDestroy (g2);
            host->graphDestroy (g);
        }
    }

    // (2) hybrid analysis: CPU reference path; no GPU claimed without a device
    {
        sg::hybrid::Spectra sp;
        std::vector<float> x (4096); for (size_t i = 0; i < x.size(); ++i) x[i] = (float) std::sin (2 * std::numbers::pi * 32 * i / 256.0);
        const auto p = sp.power (x.data(), 4096);
        size_t peak = 0; for (size_t k = 1; k < p.size(); ++k) if (p[k] > p[peak]) peak = k;
        CHECK (peak == 32 && sp.gpuTransforms == 0 && sp.cpuTransforms == 16, "CPU spectra (peak bin %d, %d CPU / %d GPU transforms)", (int) peak, (int) sp.cpuTransforms, (int) sp.gpuTransforms);
        const auto cap = om::capability (chain (eco, "svf"), &sp);
        CHECK (cap.gpuTransforms == 0 && cap.summary.find ("on CPU") != std::string::npos, "partition report: %s", cap.summary.c_str());
    }

    // (4) aliasing confidence: a clean sine graph is confident and not aliasing
    {
        const auto r = om::aliasing (chain (eco, "svf"), 48000.0f, [] { return false; });
        CHECK (r.ok && r.confidence > 0.5 && r.aliasing < 0.01, "aliasing %.2e, uncertain %.2e, divergence %.2e, confidence %.3f", r.aliasing, r.uncertain, r.divergence, r.confidence);
        om::Architecture fb = chain (eco, "svf"); std::mt19937 rng (1); om::addFeedback (fb, rng);
        CHECK (om::possiblyChaotic (fb), "feedback graphs are evaluated as possibly chaotic");
    }

    // (6) structural distillation: recurring connections become motifs that mutation re-uses
    {
        std::vector<om::Architecture> elites { chain (eco, "svf"), chain (eco, "svf"), chain (eco, "distortion") };
        for (auto& e : elites) e.nodes[0].type = eco.sources.front(), e.nodes[0].script.clear();
        const auto motifs = om::distill (elites);
        CHECK (! motifs.empty() && motifs.front().count >= 2, "%d motifs distilled", (int) motifs.size());
        om::Ecosystem withMotifs = eco; withMotifs.motifs = motifs;
        auto a = elites[2]; const auto before = a.nodes.size();
        std::mt19937 rng (9); om::addMotif (a, withMotifs, rng);
        CHECK (a.nodes.size() > before || motifs.front().fromRole == om::Role::modulator, "a motif is inserted into another graph");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
