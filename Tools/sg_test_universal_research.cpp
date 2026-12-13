// DSP Lab universal research: real-time safe graph pools, stereo compositions, standalone export, GPU partition,
// equation primitives, effect evolution, cumulative knowledge, frame-scaled spectral oversampling
// (static regression source; written without being executed)
#include "SGGraphUniversal.h"
#include <cstdio>

namespace om = sg::discovery::graph::oscillator::modules;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

static om::Architecture effect (const om::Ecosystem& eco, const char* type)
{
    om::Architecture a; a.domain = 1; a.envelope = om::Envelope::none;
    for (const auto& op : eco.processors)
        if (op.type == type) { om::GNode p; p.type = op.type; p.role = om::Role::processor; p.inPort = op.input; p.outPort = op.output; a.nodes.push_back (p); break; }
    a.output = 0; a.entryNode = 0; a.entryPort = a.nodes.empty() ? 0 : a.nodes[0].inPort;
    return a;
}

int main()
{
    const auto eco = om::scan();
    namespace host = om::host;

    // (1) real-time safety: nothing is built on the audio-thread entry points
    {
        om::Architecture a; om::GNode s; s.type = eco.sources.front(); s.role = om::Role::source; a.nodes.push_back (s); a.output = 0;
        const auto d = "OGARCH " + om::encode (a);
        CHECK (host::create (d.c_str(), 44100.0) == nullptr, "an unprepared graph is never constructed by create()");
        CHECK (host::prepare (d, 44100.0, 2), "message-thread preparation of 2 instances");
        void* g1 = host::create (d.c_str(), 44100.0); void* g2 = host::create (d.c_str(), 44100.0); void* g3 = host::create (d.c_str(), 44100.0);
        CHECK (g1 && g2 && ! g3, "pool hands out exactly the prepared instances (predictable memory)");
        host::destroy (g2);
        void* g4 = host::create (d.c_str(), 44100.0);
        CHECK (g4 == g2, "a released instance is reused without construction");
        host::destroy (g1); host::destroy (g4);
        CHECK (host::prepare (d, 44100.0, 4), "a larger pool replaces the old one (old one retired, destroyed later)");
        host::collect();
    }

    // (2) stereo: the composition runs the graph once for both channels; channel differences survive
    {
        auto a = effect (eco, "svf");
        const auto d = "OGARCH " + om::encode (a);
        host::prepare (d, 48000.0, 1);
        void* g = host::create (d.c_str(), 48000.0);
        CHECK (g != nullptr, "effect graph acquired");
        if (g)
        {
            std::vector<float> l (1024), r (1024, 0.0f), ol (1024), orr (1024);
            for (size_t i = 0; i < l.size(); ++i) l[i] = (float) std::sin (0.05 * i);
            const float* in[2] { l.data(), r.data() }; float* out[2] { ol.data(), orr.data() };
            host::process (g, in, 2, out, 2, 1024, -1);
            double el = 0, er = 0; for (size_t i = 0; i < 1024; ++i) { el += ol[i] * ol[i]; er += orr[i] * orr[i]; }
            CHECK (el > 1e-3 && er < 1e-9, "left input stays left, silent right stays silent (L %.3f, R %.2e)", el, er);
            host::destroy (g);
        }
        std::string why;
        const auto code = om::nativeModule (a, "Stereo Effect", {}, why);
        CHECK (code.find ("SG_STEREO") != std::string::npos && code.find ("In_R") != std::string::npos, "native composition declares SG_STEREO and uses both channels");
        const auto decl = sg::cpp::parse (code);
        CHECK (decl.ok() && decl.stereo, "SG_STEREO is parsed");
        const auto unit = sg::cpp::generate (code, decl, false);
        CHECK (unit.find ("const float* In_R;") != std::string::npos && unit.find ("noteOnKeep") != std::string::npos, "stereo wrapper passes left and right in one call");
    }

    // (3) standalone export: project files; host-only modules are refused, never approximated
    {
        auto a = effect (eco, "svf");
        std::string why;
        const auto files = om::standaloneProject (a, "Standalone Test", {}, why);
        bool header = false, cmake = false;
        for (auto& [n, t] : files) { header |= n == "OpenGridGraph.h"; cmake |= n == "CMakeLists.txt" && t.find ("OPEN_GRID_SOURCE") != std::string::npos; }
        CHECK (header && cmake, "standalone project generated (%d files)", (int) files.size());
        om::Architecture r = a; r.nodes[0].type = "resonator";
        CHECK (om::standaloneProject (r, "Refused", {}, why).empty() && ! why.empty(), "JUCE-dependent module refused: %s", why.c_str());
    }

    // (4) equation primitive + GPU partition and pre-screen (CPU when no device)
    {
        sg::discovery::graph::Individual ind; ind.id = 1;
        ind.graph.inputs = { sg::discovery::Domain::phase };
        sg::discovery::graph::Instruction op; op.kind = sg::discovery::graph::Kind::operation; op.op = sg::discovery::Op::phaseSine; op.a = 0;
        ind.graph.instructions = { op };
        ind.graph.outputs = { 1 };
        om::Ecosystem withEq = eco; withEq.equations.push_back ({ "sine primitive", sg::discovery::graph::encode (ind) });
        om::Architecture a; std::mt19937 rng (4);
        { om::GNode s; s.type = eco.sources.front(); s.role = om::Role::source; a.nodes.push_back (s); a.output = 0; }
        const auto e = effect (eco, "svf"); (void) e;
        om::Architecture eq; eq.output = -1;
        { om::GNode n; n.type = "equation"; n.role = om::Role::source; n.script = withEq.equations[0].second; eq.nodes.push_back (n); eq.output = 0; }
        auto built = om::build (eq, 48000.0f, 1);
        CHECK (built.ok, "equation node builds into a voice");
        const auto part = om::gpu::partition (eq);
        CHECK (part.gpu.size() == 1 && part.cpu.empty(), "equation node is a GPU region, native modules CPU");
        const auto screen = om::gpu::prescreen ({ eq, a }, nullptr, {}, [] { return false; });
        CHECK (screen.keep.size() == 2 && screen.keep[0] && screen.keep[1] && ! screen.usedGpu, "no device: nothing claimed as GPU (%d CPU nodes)", (int) screen.cpuNodes);
        CHECK (om::gpu::registry().size() >= 7, "GPU primitive registry lists %d primitives", (int) om::gpu::registry().size());
    }

    // (5) effect evolution with generated stimuli
    {
        const auto shaped = om::evaluateEffect (effect (eco, "distortion"), 48000.0f, [] { return false; });
        CHECK (shaped.ok && shaped.nonlinearity > 0.0 && shaped.fingerprint.size() == 21, "distortion: nonlinearity %.3f, wet %.3f (%s)", shaped.nonlinearity, shaped.wet, shaped.failure.c_str());
        std::mt19937 rng (11);
        int valid = 0; for (int k = 0; k < 50; ++k) valid += om::randomEffect (eco, rng).valid();
        CHECK (valid > 40, "random effect graphs are valid (%d / 50)", valid);
        const auto back = om::decode (om::encode (effect (eco, "svf")));
        CHECK (back && back->domain == 1 && back->entryNode == 0, "effect domain persists in M3");
    }

    // (6) cumulative knowledge
    {
        om::Knowledge k;
        std::mt19937 rng (2);
        const auto x = om::embedding (effect (eco, "svf"));
        for (int i = 0; i < 50; ++i) k.ranker[1].learn (x, 1.0);
        CHECK (k.ranker[1].predict (x) > 0.8, "learned ranking (%.2f)", k.ranker[1].predict (x));
        k.policy[0].reward (3, 1.0);
        om::Knowledge back;
        CHECK (back.load (k.save()) && back.ranker[1].samples == 50 && back.policy[0].count[3] == 1, "knowledge persists across sessions");
        CHECK (std::abs (om::similarity (x, x) - 1.0) < 1e-9, "structural similarity of identical graphs is 1");
        const auto p = om::propose ({ effect (eco, "svf") }, eco, rng, 3, 8, k, 1);
        bool ok = ! p.empty(); for (auto& q : p) ok &= q.arch.valid() && q.arch.domain == 1;
        CHECK (ok, "ranked effect proposals (%d)", (int) p.size());
        CHECK (om::dominates ({ 1, 1, 1 }, { 0.5, 1, 2 }) && ! om::dominates ({ 1, 0, 1 }, { 0.5, 1, 1 }), "Pareto dominance");
    }

    // (7) spectral modules: oversampling only with proportionally larger frames
    {
        bool tested = false;
        for (const auto& op : eco.processors)
        {
            om::GNode n; n.type = op.type;
            const auto* s = om::specOf (n);
            if (! s || (s->cat != sg::Category::Spectral && s->cat != sg::Category::FFT)) continue;
            auto copy = n;
            const bool ok = om::frameScale (copy, 2);
            CHECK (! ok || ! copy.params.empty(), "%s: %s", s->name.c_str(), ok ? "frame doubled for 2x" : "not oversampled (frame size not scalable)");
            tested = true; break;
        }
        CHECK (tested, "a spectral module was checked");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
