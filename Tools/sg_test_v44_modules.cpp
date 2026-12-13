// v44 modules: Neural Net (learn / chaos / save-load / sizes) and XYZH (weights, motion, mix, outputs)
#include "SGModulesV44.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <chrono>
#include <fstream>
#include <iterator>

using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

// drives one node directly: constant inputs per port (both channels), returns the outputs of the last block
struct Rig
{
    std::unique_ptr<Node> node; int nIn, nOut, n = 256; float sr = 48000.0f;
    std::vector<std::vector<float>> ib, ob; std::vector<const float*> ip; std::vector<float*> op;
    explicit Rig (const char* id)
    {
        node = Registry::get().create (id);
        nIn = (int) node->spec.ins.size(); nOut = (int) node->spec.outs.size();
        ib.assign ((size_t) nIn * 2, std::vector<float> ((size_t) n, 0.0f)); ob.assign ((size_t) nOut * 2, std::vector<float> ((size_t) n, 0.0f));
        for (auto& b : ib) ip.push_back (b.data()); for (auto& b : ob) op.push_back (b.data());
        node->prepare (sr);
    }
    int idx (const char* nm) const { for (int i = 0; i < node->numParams(); ++i) if (node->spec.params[(size_t) i].name == nm) return i; return -1; }
    void set (const char* nm, float v) { node->setParam (idx (nm), v); }
    void in (int port, float v) { for (int ch = 0; ch < 2; ++ch) std::fill (ib[(size_t) (port * 2 + ch)].begin(), ib[(size_t) (port * 2 + ch)].end(), v); }
    void block (int count = 1)
    {
        for (int b = 0; b < count; ++b)
        {
            GlobalInfo gi {}; node->beginBlock (gi);
            Ctx c; c.n = n; c.sr = sr; c.perVoice = false;
            node->process (c, ip.data(), op.data());
        }
    }
    float out (int port, int ch = 0) const { return ob[(size_t) (port * 2 + ch)][(size_t) n - 1]; }
};

int main()
{
    // ---------------------------------------------------------------- Neural Net
    CHECK (Registry::get().create ("neural_net") != nullptr && Registry::get().create ("xyzh") != nullptr, "both modules are registered");
    {
        // Learn: teach XOR-ish mapping on In1/In2 -> Out1, plus Out2 = In1
        Rig r ("neural_net");
        r.set ("Mode", 0); r.set ("Size", 1); r.set ("Train", 1); r.set ("Smooth", 0);
        const float pts[4][2] = { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
        const float xr[4] = { 0.1f, 0.9f, 0.9f, 0.1f };
        r.in (8, 1.0f);                                          // Teach gate high
        for (int rep = 0; rep < 6; ++rep)
            for (int k = 0; k < 4; ++k)
            {
                r.in (0, pts[k][0]); r.in (1, pts[k][1]); r.in (4, xr[k]); r.in (5, pts[k][0] > 0 ? 0.8f : 0.2f);
                r.block (8);
            }
        r.in (8, 0.0f);
        auto* nn = dynamic_cast<NeuralNetNode*> (r.node.get());
        const int ex = nn->examples();
        CHECK (ex > 40 && ex <= NeuralNetNode::kMaxEx, "Teach records examples while held (%d)", ex);
        const auto t0 = std::chrono::steady_clock::now();
        r.block (3000);                                          // ~16 s of play time: keeps training
        const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
        float maxErr = 0;
        for (int k = 0; k < 4; ++k)
        {
            const float x[4] = { pts[k][0], pts[k][1], 0, 0 }; float y[4]; nn->evaluate (x, y);
            maxErr = std::max ({ maxErr, std::abs (y[0] - xr[k]), std::abs (y[1] - (pts[k][0] > 0 ? 0.8f : 0.2f)) });
        }
        CHECK (maxErr < 0.08f, "Learn mode learns a non-linear (XOR) mapping (max error %.3f, loss %.5f)", maxErr, nn->loss());
        // the output port follows when playing
        r.in (0, 1); r.in (1, -1); r.block (20);
        CHECK (std::abs (r.out (0) - 0.9f) < 0.1f && std::abs (r.out (0, 1) - r.out (0)) < 1e-6f, "Out 1 plays the learned value (%.3f)", r.out (0));
        const double cpu = ms / (3000.0 * 256.0 / 48000.0 * 1000.0) * 100.0;
        CHECK (cpu < 15.0, "Medium net training + running costs %.2f%% of one core", cpu);
        // save / load into a fresh module
        ExtraData d; nn->saveExtra (d);
        Rig r2 ("neural_net"); r2.set ("Mode", 0); r2.set ("Size", 1); r2.set ("Train", 0);
        r2.node->loadExtra (d); r2.block();
        auto* n2 = dynamic_cast<NeuralNetNode*> (r2.node.get());
        float y1[4], y2[4]; const float x[4] = { -1, 1, 0, 0 }; nn->evaluate (x, y1); n2->evaluate (x, y2);
        CHECK (n2->examples() == ex && std::abs (y1[0] - y2[0]) < 1e-5f, "weights and examples are saved with the patch (%d examples, %.4f == %.4f)", n2->examples(), y1[0], y2[0]);
        // Clear gate
        r.in (9, 1.0f); r.block(); r.in (9, 0.0f); r.block();
        CHECK (nn->examples() == 0, "Clear forgets the examples");
    }
    {
        // Large size learns too
        Rig r ("neural_net"); r.set ("Mode", 0); r.set ("Size", 2); r.set ("Train", 1); r.set ("Range", 1);
        auto* nn = dynamic_cast<NeuralNetNode*> (r.node.get());
        for (int k = 0; k < 64; ++k) { const float a = -1.0f + 2.0f * (float) k / 63.0f; const float x[4] = { std::tanh (a), 0, 0, 0 }, y[4] = { std::sin (3.0f * a) * 0.9f, 0, 0, 0 }; nn->addExample (x, y); }
        r.block (4000);
        float e = 0; for (int k = 0; k < 16; ++k) { const float a = -1.0f + 2.0f * (float) k / 15.0f; const float x[4] = { a, 0, 0, 0 }; float y[4]; nn->evaluate (x, y); e = std::max (e, std::abs (y[0] - std::sin (3.0f * a) * 0.9f)); }
        CHECK (e < 0.12f, "Large net (3 x 32, -1..1) fits a sine curve (max error %.3f)", e);
    }
    {
        // Chaos: deterministic per seed, Morph moves smoothly, all outputs in range
        Rig a ("neural_net"), b ("neural_net");
        for (auto* r : { &a, &b }) { r->set ("Mode", 1); r->set ("Seed A", 5); r->set ("Seed B", 9); r->set ("Smooth", 0); }
        a.in (0, 0.3f); a.in (1, -0.5f); b.in (0, 0.3f); b.in (1, -0.5f);
        a.block (4); b.block (4);
        CHECK (a.out (0) == b.out (0) && a.out (3) == b.out (3), "Chaos is repeatable for the same seeds");
        float prev = a.out (0), maxJump = 0, lo = 1, hi = 0, span = 0;
        for (int s = 0; s <= 100; ++s)
        {
            a.in (10, (float) s / 100.0f); a.block (2);
            maxJump = std::max (maxJump, std::abs (a.out (0) - prev)); prev = a.out (0);
            for (int k = 0; k < 4; ++k) { lo = std::min (lo, a.out (k)); hi = std::max (hi, a.out (k)); }
        }
        span = hi - lo;
        CHECK (lo >= 0.0f && hi <= 1.0f && span > 0.2f && maxJump < 0.1f, "Morph sweeps smoothly (range %.2f..%.2f, biggest step %.3f)", lo, hi, maxJump);
        // sizes change the network
        Rig s ("neural_net"); s.set ("Mode", 1); s.set ("Seed A", 5); s.set ("Size", 0); s.set ("Smooth", 0); s.in (0, 0.3f); s.in (1, -0.5f); s.block (4);
        CHECK (s.out (0) != b.out (0), "Small / Medium give different networks (%.3f vs %.3f)", s.out (0), b.out (0));
    }
    {
        // Model mode: an .ognn file drives the outputs
        Rig r ("neural_net"); r.set ("Mode", 2);
        std::ifstream f (std::string (OG_TOOLS_DIR) + "/neural/testdata/random.ognn", std::ios::binary);
        std::vector<uint8_t> bytes ((std::istreambuf_iterator<char> (f)), {});
        std::string err;
        auto* nn = dynamic_cast<NeuralNetNode*> (r.node.get());
        const bool ok = nn->loadModel (bytes, err);
        r.in (0, 0.4f); r.in (1, -0.2f); r.block (20);
        bool fin = true; for (int k = 0; k < 4; ++k) fin &= std::isfinite (r.out (k));
        ExtraData d; nn->saveExtra (d);
        CHECK (ok && fin && r.out (0) != 0.0f && ! d.strings["nnModel"].empty(), "Model mode runs an .ognn file and stores it in the patch (%s)", err.c_str());
    }
    // ---------------------------------------------------------------- XYZH
    {
        float w[8];
        XyzhNode::weights (0, 0, 0, 0.0f, 8, w);
        CHECK (w[0] > 0.99f, "small halo at a corner = only that source (%.3f)", w[0]);
        XyzhNode::weights (0.5f, 0.5f, 0.5f, 1.0f, 8, w);
        float mn = 1, mx = 0, sum = 0; for (float v : w) { mn = std::min (mn, v); mx = std::max (mx, v); sum += v; }
        CHECK (std::abs (mx - mn) < 1e-5f && std::abs (sum - 1) < 1e-5f, "centre = equal blend of all 8 (sum %.4f)", sum);
        XyzhNode::weights (1, 1, 0, 0.4f, 4, w);
        CHECK (w[3] > w[0] && w[4] == 0.0f && w[7] == 0.0f, "Sources = 4 uses only the first four corners");
    }
    {
        Rig r ("xyzh");
        for (int k = 0; k < 8; ++k) r.in (k, (float) (k + 1));       // source k = constant k+1
        r.in (8, 1.0f); r.in (9, 0.0f); r.in (10, 0.0f); r.in (11, 0.0f); // puck at corner 1 (X=1), tiny halo
        r.block (3);
        CHECK (std::abs (r.out (0) - 2.0f) < 0.02f && std::abs (r.out (0, 1) - 2.0f) < 0.02f, "Mix at X=1 corner plays source 2 (%.3f)", r.out (0));
        CHECK (std::abs (r.out (1) - 1.0f) < 1e-5f && r.out (5) > 0.99f, "X output and W2 output follow the puck");
        // glide: weights are interpolated inside the block (no zipper)
        r.in (8, 0.0f); r.block();
        float maxStep = 0; for (int i = 1; i < r.n; ++i) maxStep = std::max (maxStep, std::abs (r.ob[0][(size_t) i] - r.ob[0][(size_t) i - 1]));
        CHECK (maxStep < 0.02f, "jumps are smoothed across the block (largest step %.4f)", maxStep);
        // Orbit motion moves the puck in a circle around the knob
        r.in (8, 0.5f); r.in (9, 0.5f); r.set ("Motion", 1); r.set ("Speed", 2); r.set ("Depth", 0.8f);
        float xMin = 1, xMax = 0, yMin = 1, yMax = 0;
        for (int b = 0; b < 200; ++b) { r.block(); xMin = std::min (xMin, r.out (1)); xMax = std::max (xMax, r.out (1)); yMin = std::min (yMin, r.out (2)); yMax = std::max (yMax, r.out (2)); }
        CHECK (xMax - xMin > 0.7f && yMax - yMin > 0.7f, "Orbit moves X and Y (%.2f, %.2f)", xMax - xMin, yMax - yMin);
        r.set ("Motion", 3); float zMin = 1, zMax = 0;
        for (int b = 0; b < 400; ++b) { r.block(); zMin = std::min (zMin, r.out (3)); zMax = std::max (zMax, r.out (3)); }
        CHECK (zMax - zMin > 0.1f, "Wander drifts in 3D (Z range %.2f)", zMax - zMin);
        auto* xn = dynamic_cast<XyzhNode*> (r.node.get());
        CHECK (xn->trailW.load() >= 0 && xn->uiW[0].load() >= 0.0f, "face state is published");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
