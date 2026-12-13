#include "SGEngine.h"
#include "SGModulesV16.h"
#include <cstdio>
#include <chrono>
#include <set>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf ("  FAIL: " __VA_ARGS__); std::printf ("\n"); } } while (0)
static int pidx (Node& n, const char* nm) { for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == nm) return i; return -1; }
struct Run { std::vector<std::vector<float>> outs; Node* node = nullptr; double secs = 0; };
// render a module, every output port captured (left), with an optional gate-off after 'gateOff' samples
static Run render (const char* type, std::function<void (Node&)> setup, int N, int note = 57, int gateOff = -1, std::function<void (Engine&, Patch&, int)> wire = nullptr)
{
    static std::vector<std::unique_ptr<Engine>> keep; static std::vector<std::unique_ptr<Patch>> keepP;
    keep.push_back (std::make_unique<Engine>()); keepP.push_back (std::make_unique<Patch>());
    Engine& e = *keep.back(); Patch& p = *keepP.back();
    e.prepare (48000, 256); e.setThreads (1);
    auto* m = p.add (type, 0, 0);
    setup (*m->node); m->node->snapSmoothing();
    const int nOut = (int) m->node->spec.outs.size();
    // one Audio Out per output so every output stays alive; capture through probes: use scope-less approach -> wire outs to audio outs in turn
    Run r; r.node = m->node.get(); r.outs.resize ((size_t) nOut);
    for (int o = 0; o < nOut; ++o)
    {
        Patch q; auto* mm = q.add (type, 0, 0); setup (*mm->node); mm->node->snapSmoothing();
        auto* ao = q.add ("audio_out", 300, 0);
        q.connect (mm->id, o, ao->id, 0);
        if (wire) wire (e, q, mm->id);
        Engine eng; eng.prepare (48000, 256); eng.setThreads (1); eng.rebuild (q);
        float L[256], R[256], Z[256] = {}; float* out[2] = { L, R }; const float* in[2] = { Z, Z };
        MidiEv on { 0, 0x90, (uint8_t) note, 100 }, off { 0, 0x80, (uint8_t) note, 0 };
        const auto t0 = std::chrono::steady_clock::now();
        for (int b = 0; b < N / 256; ++b)
        {
            const bool doOff = gateOff >= 0 && b == gateOff / 256;
            eng.process (out, 2, in, 2, in, 2, 256, b == 0 ? &on : (doOff ? &off : nullptr), (b == 0 || doOff) ? 1 : 0);
            r.outs[(size_t) o].insert (r.outs[(size_t) o].end(), L, L + 256);
        }
        if (o == 0) r.secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        if (o == 0) { auto* lm = q.find (mm->id); r.node = lm->node.get(); keepP.push_back (std::make_unique<Patch> (std::move (q))); }
    }
    (void) m;
    return r;
}
static bool finite (const std::vector<float>& y) { for (float v : y) if (! std::isfinite (v)) return false; return true; }
static float rms (const std::vector<float>& y, size_t a = 0, size_t b = 0) { if (b == 0 || b > y.size()) b = y.size(); if (a > b) a = b; double s = 0; for (size_t i = a; i < b; ++i) s += y[i] * y[i]; return (float) std::sqrt (s / std::max<size_t> (1, b - a)); }
static int rises (const std::vector<float>& y) { int n = 0; for (size_t i = 1; i < y.size(); ++i) if (y[i] > 0.5f && y[i - 1] <= 0.5f) ++n; return n; }

int main()
{
    std::printf ("--- Vector Synth\n");
    {
        float w[4];
        VectorSynthNode::weights (-1, 0, w); CHECK (std::abs (w[0] - 1) < 1e-6f && w[1] + w[2] + w[3] < 1e-6f, "corner A");
        VectorSynthNode::weights (0, 1, w); CHECK (std::abs (w[1] - 1) < 1e-6f, "corner B");
        VectorSynthNode::weights (0, 0, w); CHECK (std::abs (w[0] - 0.25f) < 1e-6f && std::abs (w[2] - 0.25f) < 1e-6f, "centre = equal mix");
        auto r = render ("vector_synth", [] (Node&) {}, 48000 * 3);
        float xmin = 9, xmax = -9; for (float x : r.outs[1]) { xmin = std::min (xmin, x); xmax = std::max (xmax, x); }
        std::printf ("  out rms %.3f, vector env X over 3 s: %.2f .. %.2f\n", rms (r.outs[0]), xmin, xmax);
        CHECK (finite (r.outs[0]) && rms (r.outs[0]) > 0.05f && xmax - xmin > 1.5f, "vector synth plays and the envelope moves");
    }
    std::printf ("--- Macro Osc engines\n");
    {
        for (int e = 0; e < 16; ++e)
        {
            auto r = render ("macro_osc", [e] (Node& n) { n.setParam (0, (float) e); }, 48000, e >= 13 ? 45 : 57);
            const float early = rms (r.outs[0], 0, 4800), late = rms (r.outs[0], 38400, 48000);
            std::printf ("  %-15s rms %.3f (first 0.1 s) %.3f (last 0.2 s)  aux %.3f\n", MacroOscNode::engineNames()[(size_t) e].c_str(), early, late, rms (r.outs[1]));
            CHECK (finite (r.outs[0]) && finite (r.outs[1]) && early > 0.03f && early < 0.9f, "engine %d level", e);
            if (e >= 11 && e != 11) CHECK (late < early * 0.5f, "percussive engine %d decays", e);
        }
        auto lpg = render ("macro_osc", [] (Node& n) { n.setParam (MacroOscNode::pLPG, 1); n.setParam (MacroOscNode::pDecay, 0.2f); }, 48000);
        CHECK (rms (lpg.outs[0], 38400, 48000) < rms (lpg.outs[0], 0, 4800) * 0.2f, "LPG decays");
        double t = 0; { auto r = render ("macro_osc", [] (Node& n) { n.setParam (0, 8.0f); }, 48000); t = r.secs; }
        std::printf ("  CPU: Swarm (8 saws), one voice: %.2f %% of one core\n", t * 100.0);
    }
    std::printf ("--- Tidal Modulator\n");
    {
        auto r = render ("tidal_mod", [] (Node& n) { n.setParam (TidalModNode::pFreq, 2.0f); }, 48000 * 3);
        const int cycles = rises (r.outs[4]);
        std::printf ("  Cycle 2 Hz for 3 s: %d end-of-cycle gates, out 1 range %.2f .. %.2f\n", cycles,
                     *std::min_element (r.outs[0].begin(), r.outs[0].end()), *std::max_element (r.outs[0].begin(), r.outs[0].end()));
        CHECK (cycles >= 5 && cycles <= 7, "tides cycle rate");
        auto ad = render ("tidal_mod", [] (Node& n) { n.setParam (TidalModNode::pMode, 0); n.setParam (TidalModNode::pFreq, 4.0f); }, 48000);
        CHECK (rms (ad.outs[0], 0, 9000) > 0.1f && rms (ad.outs[0], 24000, 48000) < 1e-3f, "AD fires once and returns to 0");
        CHECK (std::abs (TidalModNode::shapeAt (0.5f, 0.5f, 0.5f, 0.5f) - 1.0f) < 1e-4f && TidalModNode::shapeAt (0.0f, 0.5f, 0.5f, 0.5f) < 1e-4f, "shape: peak at the slope point");
    }
    std::printf ("--- Random Sampler\n");
    {
        auto r = render ("random_sampler", [] (Node& n) { n.setParam (RandomSamplerNode::pRate, 8.0f); }, 48000 * 2);
        const int t1 = rises (r.outs[0]), t2 = rises (r.outs[1]), ck = rises (r.outs[2]);
        std::printf ("  8 Hz for 2 s: clock %d, T1 %d + T2 %d\n", ck, t1, t2);
        CHECK (ck >= 15 && ck <= 17 && t1 + t2 == ck, "complementary T gates");
        auto fixedX = render ("random_sampler", [] (Node& n) { n.setParam (RandomSamplerNode::pXSpread, 0.0f); n.setParam (RandomSamplerNode::pXBias, 0.8f); n.setParam (RandomSamplerNode::pXRange, 0.0f); n.setParam (RandomSamplerNode::pXSteps, 0.5f); }, 48000);
        CHECK (std::abs (fixedX.outs[3].back() - 0.8f) < 1e-3f, "spread 0 -> X = bias");
        // deja vu 100 %, loop of 4: the X sequence repeats with period 4
        auto loop = render ("random_sampler", [] (Node& n) { n.setParam (RandomSamplerNode::pDejaVu, 1.0f); n.setParam (RandomSamplerNode::pLength, 4); n.setParam (RandomSamplerNode::pRate, 10.0f); n.setParam (RandomSamplerNode::pXSteps, 0.5f); }, 48000 * 2);
        std::vector<float> seq; for (size_t i = 1; i + 10 < loop.outs[2].size(); ++i) if (loop.outs[2][i] > 0.5f && loop.outs[2][i - 1] <= 0.5f) seq.push_back (loop.outs[3][i + 10]);
        bool repeats = seq.size() >= 12; for (size_t i = 4; i < seq.size(); ++i) repeats &= std::abs (seq[i] - seq[i - 4]) < 1e-4f;
        std::printf ("  deja vu 100 %%, length 4: %zu steps, repeating: %s  [", seq.size(), repeats ? "yes" : "NO");
        for (float v : seq) std::printf (" %.3f", v); std::printf (" ]\n");
        CHECK (repeats, "deja vu loop");
        // quantised pitch lies on the major pentatonic scale
        // the Audio Out clamps at +-8, so bring the pitch (around 60) down through a Scale/Offset first
        std::vector<float> pitch;
        {
            Patch q; auto* m = q.add ("random_sampler", 0, 0); m->node->setParam (RandomSamplerNode::pXSteps, 0.7f); m->node->setParam (RandomSamplerNode::pRate, 20.0f); m->node->snapSmoothing();
            auto* mp = q.add ("map", 200, 0); mp->node->setParam (1, -60.0f); mp->node->snapSmoothing();
            auto* ao = q.add ("audio_out", 400, 0);
            q.connect (m->id, 6, mp->id, 0); q.connect (mp->id, 0, ao->id, 0);
            Engine eng; eng.prepare (48000, 256); eng.setThreads (1); eng.rebuild (q);
            float L[256], R[256], Z[256] = {}; float* out[2] = { L, R }; const float* in[2] = { Z, Z }; MidiEv on { 0, 0x90, 57, 100 };
            for (int b = 0; b < 187; ++b) { eng.process (out, 2, in, 2, in, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0); pitch.insert (pitch.end(), L, L + 256); }
        }
        std::set<int> seen;
        bool onScale = true; for (float v0 : pitch) { const float v = v0 + 60.0f; seen.insert ((int) std::lround (v)); const int pc = (((int) std::lround (v) - 60) % 12 + 12) % 12; onScale &= (pc == 0 || pc == 2 || pc == 4 || pc == 7 || pc == 9); }
        std::printf ("  quantised pitch: %zu distinct notes, all on the pentatonic scale: %s\n", seen.size(), onScale ? "yes" : "NO");
        CHECK (onScale && seen.size() >= 3, "pitch quantised to the scale");
    }
    std::printf ("--- Topographic Drums\n");
    {
        auto r = render ("topo_drums", [] (Node& n) { n.setParam (TopoDrumsNode::pMapX, 0); n.setParam (TopoDrumsNode::pMapY, 0); n.setParam (TopoDrumsNode::pDensBD, 1.0f);
                                                    n.setParam (TopoDrumsNode::pClockSrc, 1); n.setParam (TopoDrumsNode::pRate, 120); }, 48000 * 4);
        const int bd = rises (r.outs[0]), sd = rises (r.outs[1]), hh = rises (r.outs[2]);
        std::printf ("  120 bpm internal, four-on-the-floor corner, 4 s: BD %d, SD %d, HH %d\n", bd, sd, hh);
        CHECK (bd >= 7 && bd <= 9, "BD on every beat (8 in 4 s)");
        auto none = render ("topo_drums", [] (Node& n) { for (int k = 0; k < 3; ++k) n.setParam (TopoDrumsNode::pDensBD + k, 0.0f); n.setParam (TopoDrumsNode::pClockSrc, 1); }, 48000 * 2);
        CHECK (rises (none.outs[0]) + rises (none.outs[1]) + rises (none.outs[2]) == 0, "density 0 = silence");
        CHECK (TopoDrumsNode::intensity (0, 0, 0, 0) == 252 && TopoDrumsNode::intensity (0, 1, 0, 0) == 0, "map node values");
    }
    std::printf ("--- Meta Modulator\n");
    {
        auto wireSines = [] (Engine&, Patch& q, int id)
        {
            auto* a = q.add ("sine", 0, 200); auto* b = q.add ("sine", 0, 300);
            if (a && b) { b->node->setParam (0, 7.0f); q.connect (a->id, 0, id, 0); q.connect (b->id, 0, id, 1); }
        };
        for (int al = 0; al < 8; ++al)
        {
            auto r = render ("meta_mod", [al] (Node& n) { n.setParam (MetaModNode::pAlgo, (float) al); }, 24000, 57, -1, wireSines);
            std::printf ("  %-12s rms %.3f\n", MetaModNode::algoNames()[(size_t) al].c_str(), rms (r.outs[0]));
            CHECK (finite (r.outs[0]) && rms (r.outs[0]) > 0.05f && rms (r.outs[0]) < 1.0f, "algorithm %d level", al);
        }
    }
    std::printf ("--- Segment Generator\n");
    {
        // keep Out patched (to the right channel) so the voice lives through its release, like a real VCA patch would
        auto keepAlive = [] (Engine&, Patch& q, int id) { auto* a = q.add ("audio_out", 300, 300); a->node->setParam (0, -60.0f); q.connect (id, 0, a->id, 0); };
        auto r = render ("segment_gen", [] (Node&) {}, 48000, 60, 24000, keepAlive);
        const auto& y = r.outs[0];
        const float atk = y[(size_t) (0.012 * 48000)], sus = y[20000], rel = y[47000];
        std::printf ("  default ADSR-like: after attack %.2f, sustain %.2f, after release %.3f, EOC gates %d\n", atk, sus, rel, rises (r.outs[1]));
        CHECK (atk > 0.9f && std::abs (sus - 0.55f) < 0.02f && rel < 0.02f, "segment envelope");
        CHECK (rises (r.outs[1]) == 1, "one EOC after the release");
        const float mid = r.outs[0][24064 + 480 + 9600];
        std::printf ("  half-way through the 400 ms release: %.3f\n", mid);
        CHECK (mid > 0.1f && mid < 0.45f, "release ramps down");
        auto lfo = render ("segment_gen", [] (Node& n) { n.setParam (SegmentGenNode::pLoop, 1); n.setParam (SegmentGenNode::pSustain, 0); }, 48000 * 2);
        CHECK (rises (lfo.outs[1]) >= 2, "loop mode repeats");
    }
    std::printf ("\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails;
}
